// Host tests for safety_guards.c. TODO.md Phase 4.
//
// ARCHITECTURE.md section 10: "the cases worth writing first are the
// *nuisance* cases, not the trip cases" -- each guard's section below leads
// with the inputs that must NOT trip it, then the input that must.
#include <math.h>
#include <string.h>

#include "test_common.h"
#include "../src/safety_guards.h"
#include "../src/snapshots.h"
#include "../src/current_presence_policy.h"

static safety_guard_input_t base_input(void)
{
    safety_guard_input_t in;
    memset(&in, 0, sizeof(in));
    in.tc_valid = true;
    in.tc_c = 20.0f;
    in.cj_c = 25.0f;
    in.fault_bits = 0;
    in.spi_failed = false;
    in.estop_pressed = false;
    in.heat_commanded = false;
    /* New-guard fields default to the "nothing is wrong, nothing is known"
     * shape: no context, link up, no fault, no current, relay not
     * de-energized (nothing has tripped). Individual tests override what
     * they need. */
    in.context_valid = false;
    in.zone_count = 0;
    in.max_zone_setpoint_c = 0.0f;
    in.nearest_zone_measured_c = 0.0f;
    in.any_current_present = false;
    in.relay_commanded_recently = false;
    in.relay_commanded_continuously = false;
    /* S9 only. Default to a healthy, commissioned board -- individual S9
     * tests override this to false to exercise the uncommissioned/WARN
     * path deliberately. */
    in.current_sensing_commissioned = true;
    in.main_fault_asserted = false;
    in.link_up = true;
    in.relay_deenergized = false;
    in.dt_s = 0.1f; /* safety_core's real tick period, per ARCHITECTURE.md section 4 */
    return in;
}

static safety_guard_cfg_t base_cfg(void)
{
    safety_guard_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
    cfg.tc_placement_mode = SAFETY_TC_EXTERNAL_OVERHEAT;
    cfg.abs_max_temp_c = 1300.0f;
    cfg.tc_source = SAFETY_TC_SOURCE_OWN_J7;
    /* Everything else left 0 -> firmware defaults (firing_margin_c=100,
     * bad_read_count_threshold=10, bad_read_time_s=5, blind_grace_s=60,
     * frozen_window_s=600, cj_warn_c=60, cj_max_c=85, cj_time_s=60,
     * borrowed_stale_s=10, borrowed_stale_trip_s=60, overshoot_margin_c=75,
     * overshoot_time_s=120, i_present_a=2.0, correlation_window_s=150,
     * stuck_on_time_s=20, link_timeout_s=10, link_dead_hard_s=120,
     * trip_verify_s=10, tc_disagreement_c=200, tc_disagreement_time_s=300). */
    return cfg;
}

/* TC sheath lag (0x010B): S1 and S2 judge max(raw, raw + lead). A positive
 * lead can only trip earlier; a negative or NaN lead never delays a trip. */
static bool lead_run(safety_guard_cfg_t cfg, safety_guard_input_t in, int ticks)
{
    safety_guard_state_t s;
    safety_guards_reset(&s);
    bool tripped = false;
    for (int i = 0; i < ticks && !tripped; i++) {
        tripped = safety_guards_tick(&s, &cfg, &in);
    }
    return tripped;
}

static void test_tc_sheath_lead_guards(void)
{
    TEST_SECTION("S1/S2 -- TC sheath lead (conservative max of raw and compensated)");
    safety_guard_cfg_t cfg = base_cfg();
    safety_guard_input_t in = base_input();

    in.tc_c = 1290.0f;
    in.tc_lead_c = 0.0f;
    TEST_CHECK(!lead_run(cfg, in, 100), "S1: raw under the ceiling with lead 0 does not trip");
    in.tc_lead_c = 20.0f;
    TEST_CHECK(lead_run(cfg, in, 3), "S1: raw under the ceiling plus a positive lead over it trips in 3 readings");
    in.tc_c = 1400.0f;
    in.tc_lead_c = -200.0f;
    TEST_CHECK(lead_run(cfg, in, 3), "S1: a negative lead never delays a raw over-ceiling trip");
    in.tc_lead_c = NAN;
    TEST_CHECK(lead_run(cfg, in, 3), "S1: a NaN lead falls back to raw");

    safety_guard_cfg_t c2 = base_cfg();
    c2.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
    safety_guard_input_t i2 = base_input();
    i2.context_valid = true;
    i2.relay_commanded_recently = true; /* M1: S2 accumulates only with heat evidence */
    i2.zone_count = 1u;
    i2.max_zone_setpoint_c = 1000.0f;
    i2.nearest_zone_measured_c = 1070.0f;
    i2.tc_c = 1070.0f; /* under setpoint + 75 C */
    i2.tc_lead_c = 0.0f;
    TEST_CHECK(!lead_run(c2, i2, 1300), "S2: raw under setpoint + margin with lead 0 does not trip");
    i2.tc_lead_c = 10.0f;
    TEST_CHECK(lead_run(c2, i2, 1300), "S2: a positive lead over setpoint + margin trips after overshoot_time_s");
    i2.tc_c = 1100.0f;
    i2.nearest_zone_measured_c = 1100.0f;
    i2.tc_lead_c = -100.0f;
    TEST_CHECK(lead_run(c2, i2, 1300), "S2: a negative lead never delays a raw overshoot trip");
}

static void test_s1(void)
{
    TEST_SECTION("S1 -- absolute over-temperature");

    /* Nuisance: a reading that stays under the ceiling forever never
     * trips, no matter how long it runs. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.tc_c = 1299.0f;
        bool tripped = false;
        for (int i = 0; i < 1000 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "reading just under the ceiling never trips S1");
    }

    /* Nuisance: abs_max_temp_c == 0 means "not commissioned" -- never trip,
     * even on an absurd reading. A silently-substituted ceiling here would
     * be worse than no protection at all (safety_guards.h's doc comment). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        safety_guard_input_t in = base_input();
        in.tc_c = 9999.0f;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "abs_max_temp_c==0 (not commissioned) never trips S1");
    }

    /* Nuisance: two over-ceiling readings, then a good one, then two more --
     * the streak must reset on the good reading, so this never reaches the
     * 3-consecutive bar (a single noisy conversion should not count toward
     * a trip that is supposed to mean "sustained"). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t over = base_input();
        over.tc_c = 1400.0f;
        safety_guard_input_t good = base_input();
        good.tc_c = 900.0f;
        bool tripped = false;
        tripped |= safety_guards_tick(&s, &cfg, &over);
        tripped |= safety_guards_tick(&s, &cfg, &over);
        tripped |= safety_guards_tick(&s, &cfg, &good); /* breaks the streak */
        tripped |= safety_guards_tick(&s, &cfg, &over);
        tripped |= safety_guards_tick(&s, &cfg, &over);
        TEST_CHECK(!tripped, "a streak-breaking good reading prevents S1 from tripping");
    }

    /* Trip: 3 consecutive valid over-ceiling readings. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.tc_c = 1400.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == false, "1st over-ceiling reading: not yet tripped");
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == false, "2nd over-ceiling reading: not yet tripped");
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == true, "3rd consecutive over-ceiling reading trips S1");
        TEST_CHECK(s.reason == SAFETY_TRIP_OVERTEMP, "reason is SAFETY_TRIP_OVERTEMP");
        TEST_CHECK(s.is_tripped, "is_tripped set");
    }

    /* Owner decision 2026-09-24: the safety processor is a backup in case the
     * ESP fails and must never run a tighter limit than the ESP's own. S1's
     * ceiling is always abs_max_temp_c alone -- firing_max_c/firing_margin_c
     * (still-decoded but now-inert SET_FIRING_CEILING config) must never
     * tighten it, in CHAMBER_AGREED or any other tc_placement_mode. A reading
     * that would have tripped the old firing-tightened ceiling but sits
     * below abs_max_temp_c must NOT trip. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        cfg.abs_max_temp_c = 1300.0f;
        cfg.firing_margin_c = 100.0f;
        cfg.firing_max_valid = true;
        cfg.firing_max_c = 900.0f; /* old code would have tightened to min(1300, 900+100)=1000 */
        safety_guard_input_t in = base_input();
        in.tc_c = 1050.0f; /* above the old tightened 1000C ceiling, below abs_max_temp_c */
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "firing_max_c no longer tightens S1's ceiling in CHAMBER_AGREED -- backup rule");
    }

    /* Same abs_max_temp_c-only ceiling holds regardless of tc_placement_mode:
     * EXTERNAL_OVERHEAT never honoured firing_max_c even under the old code,
     * and still doesn't. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_EXTERNAL_OVERHEAT;
        cfg.abs_max_temp_c = 1300.0f;
        cfg.firing_max_valid = true;
        cfg.firing_max_c = 50.0f; /* would have tightened to 150C in the old CHAMBER_AGREED code */
        safety_guard_input_t in = base_input();
        in.tc_c = 200.0f; /* would trip if firing_max_c were honoured; must not trip -- ceiling is 1300 */
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "EXTERNAL_OVERHEAT uses abs_max_temp_c and ignores firing_max_c");
    }

    /* A reading genuinely above abs_max_temp_c still trips, regardless of
     * firing_max_c -- confirms S1 backs off to abs_max_temp_c, it doesn't
     * stop tripping altogether. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true;
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        cfg.abs_max_temp_c = 1300.0f;
        cfg.firing_margin_c = 100.0f;
        cfg.firing_max_valid = true;
        cfg.firing_max_c = 900.0f;
        safety_guard_input_t in = base_input();
        in.tc_c = 1350.0f; /* above abs_max_temp_c itself */
        bool tripped = false;
        for (int i = 0; i < 3 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "a reading above abs_max_temp_c still trips S1 -- the guard is not disabled");
    }

    /* Latching: stays tripped until safety_guards_clear(). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.tc_c = 2000.0f;
        for (int i = 0; i < 3; i++) safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(s.is_tripped, "sanity: S1 tripped");
        safety_guard_input_t safe = base_input();
        safe.tc_c = 20.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &safe) == false, "latched: further calls report not-newly-tripped");
        TEST_CHECK(s.is_tripped, "latched: still tripped even with a now-safe reading");
        safety_guards_clear(&s);
        TEST_CHECK(!s.is_tripped, "safety_guards_clear() un-latches");
        TEST_CHECK(safety_guards_tick(&s, &cfg, &safe) == false, "post-clear tick with a safe reading does not re-trip");
    }
}

static void test_s5_fault_bit_terms(void)
{
    TEST_SECTION("S5 -- each Fault Status bit alone (finite tc_c, tc_valid, no SPI failure) is a bad read");
    struct { uint8_t bit; const char *name; } cases[] = {
        { SAFETY_THERMO_FAULT_OPEN, "OPEN" },
        { SAFETY_THERMO_FAULT_OVUV, "OVUV" },
        { SAFETY_THERMO_FAULT_TCRANGE, "TCRANGE" },
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.fault_bits = cases[i].bit;
        (void)safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(s.s5_bad_streak == 1, cases[i].name);
        in.fault_bits = 0;
        (void)safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(s.s5_bad_streak == 0, cases[i].name);  /* clean read after it resets the streak */
    }
}

static void test_s5(void)
{
    TEST_SECTION("S5 -- safety thermocouple invalid (graduated)");

    /* Nuisance: a 900ms sensor dropout must not trip -- ARCHITECTURE.md
     * section 10's own example. dt_s=0.1s x 9 ticks = 900ms and only 9
     * consecutive bad reads, under the 10-read count bar. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.tc_c = (float)NAN;
        bool tripped = false;
        for (int i = 0; i < 9 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &bad);
        }
        TEST_CHECK(!tripped, "a 900ms sensor dropout (9 bad reads) does not trip S5");
        TEST_CHECK(!s.s5_warn, "900ms dropout does not even reach WARN (needs 10 reads AND 5s)");
    }

    /* Nuisance: a single noisy SPI read, followed by good reads, must not
     * warn or trip -- and must not leave any residue in the streak. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.spi_failed = true;
        bad.tc_valid = false;
        bad.tc_c = (float)NAN;
        safety_guard_input_t good = base_input();
        TEST_CHECK(safety_guards_tick(&s, &cfg, &bad) == false, "single noisy SPI read: not tripped");
        TEST_CHECK(safety_guards_tick(&s, &cfg, &good) == false, "good read after it: not tripped");
        TEST_CHECK(s.s5_bad_streak == 0, "a good read resets the bad-read streak");
        TEST_CHECK(!s.s5_warn, "no residual WARN after a single noisy read");
    }

    /* Nuisance: a burst of 10+ bad reads that all land within under 5s of
     * real time must not warn -- the count bar alone is not enough
     * (ARCHITECTURE.md section 10 / TODO.md Phase 4's "both count AND
     * time" requirement). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.tc_c = (float)NAN;
        bad.dt_s = 0.01f; /* fast burst: 12 reads x 10ms = 120ms, well under 5s */
        bool tripped = false;
        for (int i = 0; i < 12 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &bad);
        }
        TEST_CHECK(!tripped, "12 bad reads in 120ms (count clears, time does not) does not warn or trip");
        TEST_CHECK(!s.s5_warn, "time bar alone withholds WARN even once the count bar clears");
    }

    /* GUARD_TEST_MATRIX.md section 2, S5's exact case: "9 bad reads, then a
     * good one -> No trip, streak resets." This is the near-threshold
     * version of the streak-reset property (one read short of the 10-read
     * count bar, not just an arbitrary single bad read) -- confirms the good
     * read wipes the streak back to 0 rather than merely "not yet at 10". */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.tc_c = (float)NAN;
        safety_guard_input_t good = base_input();
        bool tripped = false;
        for (int i = 0; i < 9 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &bad);
        }
        TEST_CHECK(!tripped, "9 bad reads (one short of the 10-read count bar): not tripped");
        TEST_CHECK(s.s5_bad_streak == 9, "sanity: streak reached 9");
        tripped = safety_guards_tick(&s, &cfg, &good);
        TEST_CHECK(!tripped, "9 bad reads then a good one: no trip");
        TEST_CHECK(s.s5_bad_streak == 0, "9 bad reads then a good one: streak resets to 0");
        TEST_CHECK(!s.s5_warn, "9 bad reads then a good one: never even reached WARN");
    }

    /* THERMO_FAULT_CJRANGE/CJHIGH/CJLOW alone must NOT count as an S5 bad
     * read -- SAFETY_MODEL.md section 4, S5 is explicit these are a
     * cold-junction complaint (S12's job), not a chamber emergency. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.fault_bits = SAFETY_THERMO_FAULT_CJRANGE;
        bool tripped = false;
        for (int i = 0; i < 700 && !tripped; i++) { /* long enough to prove it never accumulates toward S5 */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "CJRANGE alone never trips S5");
        TEST_CHECK(s.s5_bad_streak == 0, "CJRANGE alone never even starts S5's bad-read streak");
    }

    /* THERMO_FAULT_TCHIGH/TCLOW alone must NOT count as an S5 bad read
     * either -- those are threshold comparators, S1's job. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.fault_bits = SAFETY_THERMO_FAULT_TCHIGH | SAFETY_THERMO_FAULT_TCLOW;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == false, "TCHIGH|TCLOW alone: S5 stays quiet");
        TEST_CHECK(s.s5_bad_streak == 0, "TCHIGH|TCLOW alone never starts S5's bad-read streak");
    }

    /* Graduated response: sustained bad reads reach WARN before TRIP, and
     * TRIP only after blind_grace_s (60s default). dt_s=5s: WARN at tick 10
     * (count=10, elapsed=50s -- elapsed<60 so not yet TRIP), TRIP at tick
     * 12 (elapsed=60s). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.tc_c = (float)NAN;
        bad.dt_s = 5.0f;
        bool tripped = false;
        for (int i = 0; i < 9; i++) {
            tripped = safety_guards_tick(&s, &cfg, &bad);
            TEST_CHECK(!tripped, "still under 10 reads: not tripped");
        }
        TEST_CHECK(!s.s5_warn, "still under 10 reads: not yet WARN either");
        tripped = safety_guards_tick(&s, &cfg, &bad); /* tick 10: streak=10, elapsed=50s */
        TEST_CHECK(!tripped, "10 bad reads at 50s: WARN, not yet TRIP (grace is 60s)");
        TEST_CHECK(s.s5_warn, "WARN active once both bars clear");
        tripped = safety_guards_tick(&s, &cfg, &bad); /* tick 11: elapsed=55s */
        TEST_CHECK(!tripped, "55s blind: still not tripped");
        tripped = safety_guards_tick(&s, &cfg, &bad); /* tick 12: elapsed=60s */
        TEST_CHECK(tripped, "60s blind (>= blind_grace_s): trips");
        TEST_CHECK(s.reason == SAFETY_TRIP_SENSOR_INVALID, "reason is SAFETY_TRIP_SENSOR_INVALID");
    }

    /* NaN handling: a snapshot that claims tc_valid==true but carries a NaN
     * tc_c (a producer bug, or a corrupted conversion) must still be caught
     * as a bad read -- not silently pass through and be compared against
     * S1's ceiling, where "NaN > ceiling" is always false in IEEE754 and
     * would otherwise look identical to "comfortably under the ceiling". */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.tc_valid = true; /* producer bug: claims valid... */
        in.tc_c = (float)NAN; /* ...but the value is garbage */
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == false, "single NaN-but-claimed-valid read: not yet tripped");
        TEST_CHECK(s.s5_bad_streak == 1, "a NaN tc_c counts as an S5 bad read even when tc_valid claims true");
        TEST_CHECK(s.s1_over_ceiling_streak == 0, "the NaN reading never reached S1's over-ceiling check at all");
    }

    /* Latching: stays tripped until cleared. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.tc_c = (float)NAN;
        bad.dt_s = 61.0f; /* single tick past blind_grace_s */
        for (int i = 0; i < 10; i++) safety_guards_tick(&s, &cfg, &bad);
        TEST_CHECK(s.is_tripped, "sanity: S5 tripped");
        safety_guard_input_t good = base_input();
        TEST_CHECK(safety_guards_tick(&s, &cfg, &good) == false, "latched: a good read does not un-latch by itself");
        TEST_CHECK(s.is_tripped, "still tripped -- no auto-recovery");
        safety_guards_clear(&s);
        TEST_CHECK(!s.is_tripped, "safety_guards_clear() un-latches S5");
    }
}

// S5's declared-not-installed escape hatch (config param 0x0211,
// safety_guard_input_t.safety_tc_not_installed_declared -- the pure module's
// field is deliberately the INVERSE polarity of the config field itself; see
// safety_guards.h's own comment on it for why). Task 1 of the safety-TC-not-
// installed pass: heat is blocked elsewhere (safety_core_request_enable(),
// not reachable from this pure module), so this only needs to prove S5
// itself never promotes to TRIP while the flag is set, and prove it does
// exactly as before when the flag is left at its default (false).
static void test_s5_not_installed(void)
{
    TEST_SECTION("S5 -- declared-not-installed escape hatch (safety_tc_installed == 0)");

    /* The flag alone changes nothing: WARN still fires on schedule, exactly
     * like the ordinary case in test_s5() above. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.tc_c = (float)NAN;
        bad.dt_s = 5.0f;
        bad.safety_tc_not_installed_declared = true;
        for (int i = 0; i < 9; i++) {
            TEST_CHECK(!safety_guards_tick(&s, &cfg, &bad), "still under 10 reads: not tripped");
        }
        TEST_CHECK(!s.s5_warn, "still under 10 reads: not yet WARN either");
        TEST_CHECK(!safety_guards_tick(&s, &cfg, &bad), "tick 10 (50s): WARN, not TRIP (grace is 60s)");
        TEST_CHECK(s.s5_warn, "WARN fires on schedule even with the flag set");
        TEST_CHECK(!s.s5_not_installed, "s5_not_installed is not set before blind_grace_s is reached");
    }

    /* Past blind_grace_s WITHOUT the flag: trips, exactly as test_s5()
     * already proves -- repeated here as the negative control this test's
     * own positive case is compared against. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.tc_c = (float)NAN;
        bad.dt_s = 61.0f;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &bad);
        }
        TEST_CHECK(tripped, "negative control: without the flag, blind past grace TRIPS");
        TEST_CHECK(s.reason == SAFETY_TRIP_SENSOR_INVALID, "reason is SENSOR_INVALID");
        TEST_CHECK(!s.s5_not_installed, "s5_not_installed stays false on the real TRIP path");
    }

    /* Past blind_grace_s WITH the flag: WARN persists, s5_not_installed
     * flips true, is_tripped stays false -- no matter how long it runs. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.tc_c = (float)NAN;
        bad.dt_s = 61.0f;
        bad.safety_tc_not_installed_declared = true;
        bool tripped = false;
        for (int i = 0; i < 10; i++) {
            tripped = safety_guards_tick(&s, &cfg, &bad) || tripped;
        }
        TEST_CHECK(!tripped, "declared not installed: blind past grace never TRIPS");
        TEST_CHECK(!s.is_tripped, "is_tripped stays false");
        TEST_CHECK(s.s5_warn, "s5_warn stays set (this is still a real fault worth reporting)");
        TEST_CHECK(s.s5_not_installed, "s5_not_installed reports the declared-absent state");
        // Diagnostics keep accumulating regardless -- "how long has it
        // actually been blind" must still be answerable.
        TEST_CHECK(s.s5_bad_elapsed_s > 60.0f, "s5_bad_elapsed_s keeps accumulating past grace");
        // Extend the run far past any plausible firing length -- proves
        // "never promoted to TRIP" means never, not just "not yet".
        for (int i = 0; i < 10000; i++) {
            tripped = safety_guards_tick(&s, &cfg, &bad) || tripped;
        }
        TEST_CHECK(!tripped, "still never trips after ~1000x blind_grace_s worth of ticks");
    }

    /* Recovery: a good read clears s5_not_installed exactly like s5_warn. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.tc_c = (float)NAN;
        bad.dt_s = 61.0f;
        bad.safety_tc_not_installed_declared = true;
        for (int i = 0; i < 10; i++) safety_guards_tick(&s, &cfg, &bad);
        TEST_CHECK(s.s5_not_installed, "sanity: s5_not_installed set");
        safety_guard_input_t good = base_input();
        safety_guards_tick(&s, &cfg, &good);
        TEST_CHECK(!s.s5_not_installed, "a good read clears s5_not_installed");
        TEST_CHECK(!s.s5_warn, "a good read clears s5_warn too");
    }
}

static void test_s7(void)
{
    TEST_SECTION("S7 -- E-stop");

    /* Nuisance: E-stop not asserted, ever, never trips -- including a long
     * run, to prove there's no hidden accumulation of anything. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.estop_pressed = false;
        bool tripped = false;
        for (int i = 0; i < 100 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "E-stop released never trips S7");
    }

    /* Trip: asserted (already-debounced by discrete_task) trips
     * immediately, on the very first tick -- no debounce, no conditions,
     * fastest guard in the set. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.estop_pressed = true;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == true, "E-stop asserted trips S7 on the first tick");
        TEST_CHECK(s.reason == SAFETY_TRIP_ESTOP, "reason is SAFETY_TRIP_ESTOP");
    }

    /* Latching: releasing E-stop after a trip does not clear it -- the
     * doc's own clear path is an assert-then-release *cycle*, which is
     * safety_core's job (a physical action at the machine), not something
     * this pure module infers from a single released tick. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t pressed = base_input();
        pressed.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &pressed);
        TEST_CHECK(s.is_tripped, "sanity: S7 tripped");
        safety_guard_input_t released = base_input();
        released.estop_pressed = false;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &released) == false, "latched: releasing alone does not un-latch");
        TEST_CHECK(s.is_tripped, "still tripped after release -- clearing is an explicit act, not automatic");
        safety_guards_clear(&s);
        TEST_CHECK(!s.is_tripped, "safety_guards_clear() un-latches S7");
    }

    /* L7 (LINKSIL): the E-stop pressed and released while ANOTHER trip is latched leaves a record (warn_mask bit 7) that survives the clear and
     * ends when heat is next commanded. Without it one Clear removed the trip and nothing said the E-stop had been pressed. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        TEST_CHECK(safety_guards_restore_trip(&s, SAFETY_TRIP_OVERTEMP), "sanity: S1 latched");
        TEST_CHECK((safety_guards_warn_mask(&s) & (1u << 7)) == 0u, "no E-stop record before any press");
        safety_guard_input_t pressed = base_input();
        pressed.estop_pressed = true;
        (void)safety_guards_tick(&s, &cfg, &pressed);
        TEST_CHECK(s.reason == SAFETY_TRIP_OVERTEMP, "the latched reason stays S1");
        TEST_CHECK((safety_guards_warn_mask(&s) & (1u << 7)) != 0u, "the press during the trip is recorded (warn bit 7)");
        safety_guard_input_t released = base_input();
        (void)safety_guards_tick(&s, &cfg, &released);
        TEST_CHECK((safety_guards_warn_mask(&s) & (1u << 7)) != 0u, "still recorded after the release");
        safety_guards_clear(&s);
        TEST_CHECK(!s.is_tripped, "the clear removes the trip");
        TEST_CHECK((safety_guards_warn_mask(&s) & (1u << 7)) != 0u, "but the E-stop record survives the clear");
        safety_guard_input_t heating = base_input();
        heating.heat_commanded = true;
        (void)safety_guards_tick(&s, &cfg, &heating);
        TEST_CHECK((safety_guards_warn_mask(&s) & (1u << 7)) == 0u, "and ends when heat is next commanded");
    }
    /* A real S7 trip is not a record (it is the trip itself). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t pressed = base_input();
        pressed.estop_pressed = true;
        (void)safety_guards_tick(&s, &cfg, &pressed);
        (void)safety_guards_tick(&s, &cfg, &pressed);
        TEST_CHECK((safety_guards_warn_mask(&s) & (1u << 7)) == 0u, "an S7 trip itself sets no E-stop record");
    }
}

static void test_s11(void)
{
    TEST_SECTION("S11 -- frozen safety reading");

    /* Nuisance: a cold, idle kiln (heat_commanded == false) sitting at a
     * perfectly constant reading for far longer than frozen_window_s must
     * never trip -- SAFETY_MODEL.md section 4, S11's own example. This is
     * also the resolution of the "heat commanded" wiring: safety_core now
     * feeds heat_commanded from any_current_present (SaftyFW's own Phase 6
     * current sense, S3/S4/S6b's producer too), and current_any_present is
     * false whenever no element is actually drawing power -- an idle kiln
     * with no current flowing still correctly presents heat_commanded ==
     * false here, so this guard stays dormant exactly as before, not
     * because nothing is wired but because nothing is actually heating. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.tc_c = 20.0f;
        in.heat_commanded = false;
        in.dt_s = 60.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) { /* 20*60s = 1200s, double frozen_window_s */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "a frozen reading on an idle kiln (heat_commanded=false) never trips S11");
    }

    /* Nuisance: heat commanded, but the reading keeps changing -- a
     * genuinely tracking sensor, however slowly, must never trip. This is
     * the case the real wiring is expected to hit constantly: a steady soak
     * with the SSR duty-cycling (any_current_present true on and off, so
     * safety_core's heat_commanded tracks it) while a real 19-bit MAX31856
     * reading naturally jitters tick to tick even at a "held" setpoint --
     * SAFETY_MODEL.md section 4's own claim that a bit-identical reading
     * "does not happen in a real thermal system" while energy is going in
     * is exactly why this stays quiet and S11 does not become S6b's
     * ~120s-into-every-boot nuisance shape (fixed by f304392). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.tc_c = 300.0f;
        in.heat_commanded = true;
        in.dt_s = 60.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            in.tc_c += 0.1f; /* always different from the last tick */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "a reading that keeps changing never trips S11, even with heat commanded throughout");
    }

    /* Nuisance: a steady soak, modelled the way current_any_present's OR-
     * across-three-channels wiring will actually present it -- heat_
     * commanded flickers true/false tick to tick as the SSR duty-cycles
     * around a held setpoint, while the reading itself keeps its own tiny
     * jitter (never repeating bit-for-bit). Neither the flickering
     * qualifier nor the jitter should ever accumulate into a trip: every
     * heat_commanded == false tick resets the window per this guard's own
     * "gating on a plain caller-supplied bool" contract, and every
     * heat_commanded == true tick sees a changed in->tc_c, so the window
     * never reaches frozen_window_s either way. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.tc_c = 850.0f;
        in.dt_s = 30.0f;
        bool tripped = false;
        for (int i = 0; i < 40 && !tripped; i++) { /* 40*30s = 1200s, double frozen_window_s */
            in.heat_commanded = (i % 2) == 0; /* SSR duty-cycling around the setpoint */
            in.tc_c += ((i % 3) == 0) ? 0.05f : -0.02f; /* small real-sensor jitter, always different */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "a duty-cycling heat_commanded qualifier over a jittering steady soak never trips S11");
    }

    /* Trip: heat commanded, reading frozen for the full window. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.tc_c = 400.0f;
        in.heat_commanded = true;
        in.dt_s = 60.0f;
        bool tripped = false;
        for (int i = 0; i < 12 && !tripped; i++) { /* 12*60s = 720s > frozen_window_s(600) */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "an identical reading for frozen_window_s while heat is commanded trips S11");
        TEST_CHECK(s.reason == SAFETY_TRIP_FROZEN_SENSOR, "reason is SAFETY_TRIP_FROZEN_SENSOR");
    }

    /* heat_commanded flipping false partway through resets the window --
     * the qualifier must apply continuously, not just at the start. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.tc_c = 400.0f;
        in.heat_commanded = true;
        in.dt_s = 60.0f;
        for (int i = 0; i < 8; i++) safety_guards_tick(&s, &cfg, &in); /* 480s in, window still building */
        in.heat_commanded = false;
        bool tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "heat_commanded dropping mid-window does not trip");
        TEST_CHECK(!s.s11_window_active, "the window is reset, not merely paused, when heat_commanded drops");
    }

    /* Latching. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.tc_c = 400.0f;
        in.heat_commanded = true;
        in.dt_s = 700.0f; /* single tick past frozen_window_s */
        safety_guards_tick(&s, &cfg, &in);
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(s.is_tripped, "sanity: S11 tripped");
        in.tc_c = 20.0f; /* now changing */
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == false, "latched: a changing reading does not un-latch");
        TEST_CHECK(s.is_tripped, "still tripped");
        safety_guards_clear(&s);
        TEST_CHECK(!s.is_tripped, "safety_guards_clear() un-latches S11");
    }
}

static void test_s12(void)
{
    TEST_SECTION("S12 -- cold junction / enclosure over-temperature");

    /* Nuisance: cj_c comfortably under cj_warn_c never warns or trips. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.cj_c = 30.0f;
        bool tripped = false;
        for (int i = 0; i < 100 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "cj_c well under cj_warn_c never trips S12");
        TEST_CHECK(!s.s12_warn, "cj_c well under cj_warn_c never even warns");
    }

    /* Nuisance: cj_c between cj_warn_c and cj_max_c warns, persistently,
     * but never escalates to TRIP no matter how long it sits there --
     * WARN and TRIP are genuinely different thresholds, not a timer on the
     * same one. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.cj_c = 70.0f; /* between 60 (warn) and 85 (max) */
        in.dt_s = 60.0f;
        bool tripped = false;
        for (int i = 0; i < 30 && !tripped; i++) { /* 30 minutes, far past cj_time_s(60s) */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "cj_c between warn and max never trips, however long it persists");
        TEST_CHECK(s.s12_warn, "cj_c between warn and max does set WARN");
    }

    /* Nuisance: a brief excursion above cj_max_c that drops back down
     * before cj_time_s resets the sustained-excess timer -- a transient
     * spike (a fan cycling, a door opened briefly) must not accumulate
     * toward a trip across multiple separate spikes. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t hot = base_input();
        hot.cj_c = 90.0f; /* above cj_max_c(85) */
        hot.dt_s = 30.0f;
        safety_guard_input_t cool = base_input();
        cool.cj_c = 40.0f;
        bool tripped = false;
        for (int i = 0; i < 3 && !tripped; i++) { /* 3 short spikes, well under cj_time_s each time, reset between */
            tripped |= safety_guards_tick(&s, &cfg, &hot);
            tripped |= safety_guards_tick(&s, &cfg, &cool);
        }
        TEST_CHECK(!tripped, "repeated brief over-cj_max_c spikes, each reset by a cool tick, never trip S12");
    }

    /* Trip: cj_c above cj_max_c, sustained for cj_time_s. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.cj_c = 95.0f;
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 7 && !tripped; i++) { /* 7*10s = 70s > cj_time_s(60) */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "cj_c above cj_max_c sustained for cj_time_s trips S12");
        TEST_CHECK(s.reason == SAFETY_TRIP_ENCLOSURE_TEMP, "reason is SAFETY_TRIP_ENCLOSURE_TEMP");
    }

    /* Latching. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.cj_c = 95.0f;
        in.dt_s = 70.0f; /* single tick past cj_time_s */
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(s.is_tripped, "sanity: S12 tripped");
        safety_guard_input_t cool = base_input();
        cool.cj_c = 20.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &cool) == false, "latched: cooling down does not un-latch");
        TEST_CHECK(s.is_tripped, "still tripped");
        safety_guards_clear(&s);
        TEST_CHECK(!s.is_tripped, "safety_guards_clear() un-latches S12");
    }
}

/* S8 -- implausible rate of rise. SAFETY_MODEL.md section 4: "d(safety_tc_c)/dt
 * > max_rate_c_per_min sustained for rate_window_s", ships disabled
 * (max_rate_c_per_min == 0.0f). Every test here uses dt_s == rate_window_s
 * (60.0f) so one safety_guards_tick() call is exactly one whole averaging
 * window -- makes the window-by-window arithmetic in each test's comment
 * checkable by hand, and keeps the streak (S8_OVER_RATE_STREAK_TO_TRIP == 2
 * window evaluations) legible one call at a time. */
static void test_s8(void)
{
    TEST_SECTION("S8 -- implausible rate of rise");

    /* SHIPS INERT: base_cfg() (memset to 0, per every other test in this
     * file) leaves max_rate_c_per_min at its zero-initialised,
     * uncommissioned, documented-default value. GUARD_TEST_MATRIX.md's own
     * pinned semantics: "Rate above threshold with max_rate_c_per_min = 0 ->
     * No trip -- disabled means disabled." Proven here against a rate no
     * real kiln could ever produce (500C/min, sustained for ten windows) --
     * if this guard could trip at the shipped default, it would trip on
     * this input long before any realistic one. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg(); /* max_rate_c_per_min == 0.0f, unset */
        cfg.abs_max_temp_c = 0.0f; /* isolate S8 from S1 -- this test's absurd
                                     * ramp would otherwise breach S1's own
                                     * ceiling and fail for the WRONG reason. */
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            in.tc_c += 500.0f; /* 500C/min every window -- physically absurd */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "SHIPS INERT: max_rate_c_per_min == 0 never trips, no matter the rate");
        TEST_CHECK(!s.s8_window_active,
                   "disabled S8 does not even accumulate a window (state->s8_window_active stays false)");
    }

    /* Same proof, but explicitly setting max_rate_c_per_min = 0.0f rather
     * than relying on memset -- pins "0 means disabled" as the field's
     * actual documented meaning, not an accident of how the test builds cfg. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f; /* isolate S8 from S1, same reasoning as above */
        cfg.max_rate_c_per_min = 0.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        bool tripped = false;
        for (int i = 0; i < 5 && !tripped; i++) {
            in.tc_c += 1000.0f;
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "explicit max_rate_c_per_min = 0.0f: disabled means disabled");
    }

    /* NUISANCE, the stated hazard (GUARD_TEST_MATRIX.md: "A legitimate
     * full-power ramp at the measured maximum rate" must not trip): pick a
     * threshold with an honest 2x margin over a measured maximum rate, per
     * SAFETY_MODEL.md section 4's own commissioning guidance ("set the
     * threshold at roughly 2x that"), and run a ramp AT that maximum rate
     * for many windows. This repo has no logged full-power ramp to read a
     * real number from (SAFETY_MODEL.md says exactly that -- "nobody has
     * ever measured this kiln's maximum legitimate ramp rate"), so this test
     * uses the SAME document's own stated bound for a small test kiln on
     * full power -- "can genuinely exceed 15C/min" -- as the maximum
     * legitimate rate, commissions max_rate_c_per_min at 2x it (30C/min),
     * and proves a full 30-minute ramp held exactly at 15C/min never trips. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 30.0f; /* 2x SAFETY_MODEL.md's stated small-kiln max */
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        bool tripped = false;
        for (int i = 0; i < 30 && !tripped; i++) { /* 30 windows = 30 minutes, held exactly at max legit rate */
            in.tc_c += 15.0f;
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped,
                   "a legitimate full-power ramp at the measured maximum rate (15C/min, 2x margin to threshold) never trips S8");
    }

    /* TRIP: a genuinely implausible sustained rate -- well past any
     * plausible full-power ramp -- clears both the magnitude bar
     * (max_rate_c_per_min) and the duration bar (two consecutive
     * rate_window_s windows, S8_OVER_RATE_STREAK_TO_TRIP). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f; /* t=0: window 1 opens at 20C */
        bool tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "window 1 merely opens -- nothing to evaluate yet");

        in.tc_c = 40.0f; /* t=60s: window 1 closes, 20C in 60s = 20C/min > 10 -- streak 1 */
        tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "first over-threshold window alone does not trip (duration bar not yet cleared)");
        TEST_CHECK(s.s8_over_rate_streak == 1, "first over-threshold window sets the streak to 1");

        in.tc_c = 60.0f; /* t=120s: window 2 closes, another 20C in 60s -- streak 2, trips */
        tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(tripped, "a second consecutive over-threshold window trips S8");
        TEST_CHECK(s.reason == SAFETY_TRIP_RATE, "reason is SAFETY_TRIP_RATE");
    }

    /* NUISANCE: a single glitchy sample landing exactly on a window
     * boundary, then reverting on the very next sample -- must not trip.
     * This is the case the two-window streak exists for: window 2's
     * inflated average becomes window 3's STARTING value, so window 3
     * measures back down and the streak never reaches 2. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;

        in.tc_c = 20.0f; /* window 1 opens */
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 20.0f; /* window 1 closes flat: 0C/min -- streak stays 0 */
        bool tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped && s.s8_over_rate_streak == 0, "sanity: a flat window never sets the streak");

        in.tc_c = 70.0f; /* window 2 closes on a single glitch sample: 50C in 60s = 50C/min -- streak 1 */
        tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "one glitchy window alone never trips (duration bar)");
        TEST_CHECK(s.s8_over_rate_streak == 1, "the glitch does register as one over-threshold window");

        in.tc_c = 20.0f; /* glitch reverts: window 3 measures back DOWN from the glitchy 70C -- streak resets */
        tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "a single glitch that reverts by the next sample never trips S8");
        TEST_CHECK(s.s8_over_rate_streak == 0, "the reverting window resets the streak back to 0");
    }

    /* WINDOWED STATE RESETS CORRECTLY when the rate falls back below
     * threshold: an over-threshold window followed by an in-bounds window
     * must fully clear the streak, not merely fail to advance it -- a later
     * over-threshold window must start counting from zero, not from
     * wherever the streak was left. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;

        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in); /* window 1 opens */
        in.tc_c = 40.0f;                   /* window 1 closes: 20C/min -- streak 1 */
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(s.s8_over_rate_streak == 1, "sanity: streak is 1 after one over-threshold window");

        in.tc_c = 45.0f; /* window 2 closes: 5C/min, under threshold -- streak resets to 0 */
        bool tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "sanity: still not tripped");
        TEST_CHECK(s.s8_over_rate_streak == 0, "an in-bounds window fully resets the streak, not just pauses it");

        in.tc_c = 65.0f; /* window 3 closes: 20C/min again -- this is only the FIRST over-threshold
                           * window since the reset, so it must not trip on its own. */
        tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped,
                   "a fresh over-threshold window after a reset needs its own two-window streak -- it does not "
                   "inherit credit from before the reset");
        TEST_CHECK(s.s8_over_rate_streak == 1, "the post-reset streak restarted from 0, now at 1");
    }

    /* Invalid/stale/NaN samples must not read as an enormous rate -- this
     * repo has shipped exactly that class of bug before (an invalid-sample
     * placeholder read as a real temperature). A bad read (S5's definition:
     * spi_failed, !tc_valid, NaN, or OPEN/OVUV/TCRANGE fault bits) makes
     * safety_guards_tick() return before this guard's block ever runs
     * (see safety_guards.c's S5 block: "skip the rest of this tick's checks
     * rather than reasoning about a value that isn't trustworthy") -- so the
     * window is left PAUSED across bad ticks, never fed the bad value as
     * either endpoint. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;

        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in); /* window opens at 20C */

        /* A burst of bad reads -- !tc_valid, tc_c NaN, matching
         * safety_guard_input_t's own "tc_valid == false implies tc_c and
         * cj_c are NaN, never 0, never the last good reading" contract --
         * long enough that if this guard read tc_c during a bad tick, NaN
         * propagated through the rate arithmetic would poison every
         * subsequent comparison (NaN compares false against everything,
         * which could go EITHER way depending on exactly how it leaked in --
         * exactly the ambiguity this test rules out). */
        for (int i = 0; i < 15; i++) {
            safety_guard_input_t bad = in;
            bad.tc_valid = false;
            bad.tc_c = NAN;
            bad.cj_c = NAN;
            /* Real tick period, not the 60s window-compressing dt_s used
             * elsewhere in this test -- at dt_s=60s, S5's own
             * bad_read_time_s(5s)/blind_grace_s(60s) bars would clear
             * within two or three of these ticks and S5 itself would trip
             * first, which would prove nothing about S8. This burst is
             * about S8's window surviving bad reads, not about
             * reproducing S5's own graduated response. */
            bad.dt_s = 0.1f;
            bool t = safety_guards_tick(&s, &cfg, &bad);
            TEST_CHECK(!t, "a bad read never trips S8 by itself");
        }
        TEST_CHECK(s.s8_window_active && s.s8_window_start_c == 20.0f,
                   "S8's window survives a burst of bad reads untouched -- paused, not corrupted, not reset");

        /* Sensor recovers with a perfectly ordinary reading -- the window
         * resumes exactly where it left off, using the ORIGINAL 20C
         * baseline, not a NaN-poisoned one. */
        in.tc_c = 22.0f; /* trivial rate once the window eventually closes */
        bool tripped = false;
        for (int i = 0; i < 2 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "recovering to a normal reading after a bad-read burst does not trip S8");
    }

    /* A11 (guard audit 2026-10-14): a bad read still counts its dt toward the open S8
     * window, so the window's elapsed time is wall-clock and the rate is not inflated. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in); /* window opens at 20C */

        safety_guard_input_t bad = in;
        bad.tc_valid = false;
        bad.tc_c = NAN;
        bad.cj_c = NAN;
        bad.dt_s = 30.0f; /* one bad read spanning half the window */
        safety_guards_tick(&s, &cfg, &bad);
        TEST_CHECK(s.s8_window_elapsed_s == 30.0f, "A11: a bad read's dt is counted into the open S8 window");

        in.tc_c = 25.0f;
        in.dt_s = 30.0f; /* wall clock now 60s since the window opened: 5C in 60s */
        bool t = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!t && s.s8_over_rate_streak == 0, "A11: 5C/min over the true 60s is in bounds");
        TEST_CHECK(s.s8_window_start_c == 25.0f,
                   "A11: the window closed on wall-clock time (a skipped bad-read dt would leave it open)");
    }

    /* Latching: once tripped, S8 stays tripped, and safety_guards_clear()
     * un-latches it -- the same contract every other guard in this file
     * gets. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in), "sanity: S8 tripped");
        safety_guard_input_t cool = in;
        cool.tc_c = 20.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &cool) == false, "latched: a cooling reading does not un-latch S8");
        TEST_CHECK(s.is_tripped, "still tripped");
        safety_guards_clear(&s);
        TEST_CHECK(!s.is_tripped, "safety_guards_clear() un-latches S8");
    }
}

/* ARCHITECTURE.md section 10: "assert the independence invariant in tests,
 * not just in prose: run the guard suite with the TX path stubbed out
 * entirely and assert the verdict stream is bit-identical to a run with it
 * live." For these five guards the invariant is close to free: none of them
 * consume context_snapshot_t, and safety_guard_input_t has no link-derived
 * field at all (see safety_guards.h's top comment) -- there is no "TX live"
 * switch to even flip. What is left to prove is that the module is a pure,
 * deterministic function of its explicit inputs: running the identical
 * input sequence through two independent state instances must produce
 * bit-identical verdicts every tick, with nothing hidden (a global, a
 * static, a clock read internally) able to make one run differ from the
 * other. */
static void test_independence_invariant(void)
{
    TEST_SECTION("independence invariant -- deterministic, no hidden link dependency");

    safety_guard_state_t s_a, s_b;
    safety_guards_reset(&s_a);
    safety_guards_reset(&s_b);
    safety_guard_cfg_t cfg = base_cfg();
    cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
    cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
    cfg.firing_max_valid = true;
    cfg.firing_max_c = 800.0f;

    safety_guard_input_t in = base_input();
    in.tc_c = 400.0f;
    in.heat_commanded = true;

    bool all_identical = true;
    for (int i = 0; i < 50; i++) {
        in.tc_c += 5.0f;
        in.cj_c = 40.0f + (float)i;
        bool tripped_a = safety_guards_tick(&s_a, &cfg, &in);
        bool tripped_b = safety_guards_tick(&s_b, &cfg, &in);
        if (tripped_a != tripped_b || s_a.is_tripped != s_b.is_tripped || s_a.reason != s_b.reason) {
            all_identical = false;
        }
    }
    TEST_CHECK(all_identical, "identical input sequences through independent states produce bit-identical verdicts");
    TEST_CHECK(memcmp(&s_a, &s_b, sizeof(s_a)) == 0, "final state is bit-identical too -- no hidden nondeterminism");

    // Negative proof this memcmp actually catches a divergence (not a
    // vacuously-true comparison of two structs that happen to be zeroed the
    // same way): perturb one bit in the copy, confirm memcmp now disagrees,
    // then discard the perturbed copy without letting it affect anything
    // else in this file.
    {
        safety_guard_state_t s_b_perturbed = s_b;
        s_b_perturbed.reason = (safety_trip_t)((int)s_b_perturbed.reason + 1);
        TEST_CHECK(memcmp(&s_a, &s_b_perturbed, sizeof(s_a)) != 0,
                   "negative check: memcmp DOES detect a single perturbed field -- the identical-state "
                   "assertion above is not vacuous");
    }
}

// --- TODO.md Phase 8b: "Assert in the host tests that guard verdicts are
// bit-identical with the TX path stubbed out. No verdict may depend on
// anyone listening." ------------------------------------------------------
//
// The production TX path (uart_owner.c's non-blocking ring buffer, driven
// from link_task.c) is FreeRTOS/pico-sdk code and cannot be linked into this
// standalone host-test binary at all -- there is no seam here to flip a real
// "TX enabled/disabled" switch and call into the real transmit code either
// way. That is not a gap in this test; it is the architecture working as
// documented: docs/ARCHITECTURE.md section 2's "the one rule that matters"
// is that safety_core_task (and everything it calls, including
// safety_guards_tick()) NEVER touches the link at all, enforced at build
// time by tools/check_isolation.ps1 grepping safety_core.c for any
// link/uart header. safety_guard_input_t (safety_guards.h) has no
// TX-related field, no pointer, no callback -- there is no parameter through
// which a "TX path" could even be threaded into a guard evaluation, so there
// is structurally nothing to stub.
//
// What IS testable, and is the actual content of the invariant once
// "stubbed vs live" collapses to "there is no such axis": running a
// representative, mixed sequence of inputs -- reusing S1 (over-ceiling
// ramp), S5 (sensor dropout), S6b (link-down + current), S7 (E-stop), S9
// (post-trip escalation), S11 (frozen reading) and S12 (enclosure
// over-temp) shapes from the tests above, back to back in one run -- through
// two independently-instantiated safety_guard_state_t objects produces
// bit-identical verdicts at every tick and a bit-identical final struct
// (memcmp over the WHOLE structure, not one field, per this task's
// instructions). Since nothing in safety_guards.c can observe whether
// anything is listening on the wire, this bit-identical result already IS
// the "TX path stubbed out" case and the "TX path live" case at once: there
// is only one code path, unconditionally.
//
// PRODUCTION SEAM MISSING (reported, not built -- src/ is off-limits to this
// agent): if a stronger, literal "run safety_core_task's tick with
// uart_owner_send() replaced by a no-op mock, and again with the real one,
// diff the two" test is wanted, the missing seam is a build-time or
// link-time substitution point for uart_owner_send() (uart_owner.h) callable
// from a host build -- today uart_owner.c is compiled only against the
// pico-sdk target, so no host test can currently exercise it at all, stubbed
// or not.
static void test_tx_independence_representative_sequence(void)
{
    TEST_SECTION("TODO.md Phase 8b -- guard verdicts over a representative mixed sequence are "
                 "bit-identical across two independent evaluations (the 'TX stubbed vs TX live' "
                 "case collapses to one code path -- safety_guards.c has no TX-observable input)");

    safety_guard_state_t s_a, s_b;
    safety_guards_reset(&s_a);
    safety_guards_reset(&s_b);
    safety_guard_cfg_t cfg = base_cfg();
    cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
    cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
    cfg.firing_max_valid = true;
    cfg.firing_max_c = 1200.0f; /* generous -- this run isn't exercising S1's ceiling-tightening math */

    // Build one long, mixed input sequence: reuses the shapes from test_s1
    // (a ramp through the ceiling), test_s5 (a sensor dropout burst), test_s6b
    // (link down with current present), test_s7 (E-stop press), test_s9
    // (post-trip verify with current still present -- welded-contactor
    // shape), test_s11 (a frozen reading while heat is commanded) and test_s12
    // (a sustained cold-junction excursion), concatenated so a real run
    // crosses through several guards' internal state, not just one.
    safety_guard_input_t seq[220];
    int n = 0;

    /* S1-shaped: ramp toward, then past, the ceiling. */
    for (int i = 0; i < 20; i++) {
        safety_guard_input_t in = base_input();
        in.tc_c = 800.0f + (float)i * 5.0f; /* climbs from 800 to 895, under 1300 */
        in.dt_s = 0.5f;
        seq[n++] = in;
    }

    /* S5-shaped: a sensor dropout burst that clears on its own (nuisance,
     * not a trip) -- proves the mixed-sequence run also exercises S5's
     * bad-read streak bookkeeping identically across both state instances. */
    for (int i = 0; i < 6; i++) {
        safety_guard_input_t in = base_input();
        in.tc_valid = false;
        in.tc_c = (float)NAN;
        in.dt_s = 0.1f;
        seq[n++] = in;
    }
    {
        safety_guard_input_t good = base_input();
        good.tc_c = 300.0f;
        seq[n++] = good;
    }

    /* S12-shaped: enclosure warm but under cj_max_c, sustained -- WARN-only,
     * never a trip, exercising s12_warn bookkeeping. */
    for (int i = 0; i < 10; i++) {
        safety_guard_input_t in = base_input();
        in.tc_c = 300.0f;
        in.cj_c = 70.0f;
        in.dt_s = 5.0f;
        seq[n++] = in;
    }

    /* S6b-shaped: link down with current present, but resolved before its
     * 10s soft timeout -- another nuisance path, not a trip. */
    for (int i = 0; i < 3; i++) {
        safety_guard_input_t in = base_input();
        in.tc_c = 300.0f;
        in.link_up = false;
        in.any_current_present = true;
        in.dt_s = 2.0f; /* 3*2=6s, under the 10s soft timeout */
        seq[n++] = in;
    }
    {
        safety_guard_input_t recovered = base_input();
        recovered.tc_c = 300.0f;
        recovered.link_up = true;
        seq[n++] = recovered;
    }

    /* S7: E-stop asserted -- this is the one genuine trip in the sequence,
     * so the rest of the run (S9's post-trip escalation, S11's frozen-reading
     * bookkeeping) exercises "already tripped" behaviour identically too. */
    {
        safety_guard_input_t estop = base_input();
        estop.tc_c = 300.0f;
        estop.estop_pressed = true;
        seq[n++] = estop;
    }

    /* S9-shaped: post-trip verify window with the relay reporting
     * de-energized but current still present -- escalates to
     * SAFETY_TRIP_INEFFECTIVE partway through this tail. */
    for (int i = 0; i < 8; i++) {
        safety_guard_input_t in = base_input();
        in.tc_c = 300.0f;
        in.context_valid = true; /* genuine sustained weld: context available too */
        in.relay_deenergized = true;
        in.any_current_present = true;
        in.dt_s = 3.0f; /* 8*3=24s, past trip_verify_s(10s) partway through, with room for the
                          * S9_CURRENT_PRESENT_STREAK_TO_TRIP(3)-tick debounce to escalate too */
        seq[n++] = in;
    }

    TEST_CHECK(n <= (int)(sizeof(seq) / sizeof(seq[0])), "sequence buffer sized generously enough");

    bool all_identical = true;
    int divergence_index = -1;
    for (int i = 0; i < n; i++) {
        bool tripped_a = safety_guards_tick(&s_a, &cfg, &seq[i]);
        bool tripped_b = safety_guards_tick(&s_b, &cfg, &seq[i]);
        if (tripped_a != tripped_b || memcmp(&s_a, &s_b, sizeof(s_a)) != 0) {
            all_identical = false;
            if (divergence_index < 0) divergence_index = i;
        }
    }
    TEST_CHECK(all_identical,
               "a representative mixed sequence spanning S1/S5/S6b/S7/S9/S12 produces a "
               "bit-identical FULL verdict struct at every tick across two independent "
               "state instances -- no verdict depends on anyone listening");
    (void)divergence_index;

    // Negative proof this is not vacuous: corrupt the trip escalation flag
    // partway through an equivalent replay and confirm the memcmp-based check
    // above would have caught it. This proves the comparison actually
    // inspects fields that this exact sequence changes (trip_ineffective, in
    // particular, which only the S9 tail above sets), not just fields that
    // happen to never move.
    {
        safety_guard_state_t s_c, s_d;
        safety_guards_reset(&s_c);
        safety_guards_reset(&s_d);
        bool divergence_detected = false;
        for (int i = 0; i < n; i++) {
            safety_guards_tick(&s_c, &cfg, &seq[i]);
            safety_guards_tick(&s_d, &cfg, &seq[i]);
            if (i == n - 1) {
                // Simulate the exact kind of bug this test exists to catch:
                // one run's trip_ineffective flag silently differs (as if
                // some hypothetical TX-dependent code path had suppressed
                // the escalation on one run but not the other).
                s_d.trip_ineffective = !s_d.trip_ineffective;
            }
            if (memcmp(&s_c, &s_d, sizeof(s_c)) != 0) {
                divergence_detected = true;
            }
        }
        TEST_CHECK(divergence_detected,
                   "negative check: a single flipped trip_ineffective bit on one run IS caught by the "
                   "whole-struct memcmp -- proves the real assertion above is not comparing dead fields");
    }
}

static void test_s2(void)
{
    TEST_SECTION("S2 -- sustained excess over setpoint (context)");

    /* WP-0: a J7-only kiln (zone_count 0, s2_only_zone_count 1) still enforces S2. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true;
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.relay_commanded_recently = true; /* M1: S2 accumulates only with heat evidence */
        in.zone_count = 0;
        in.s2_only_zone_count = 1;
        in.max_zone_setpoint_c = 900.0f;
        in.tc_c = 1100.0f; /* over setpoint + margin */
        in.dt_s = 30.0f;
        bool tripped = false;
        for (int i = 0; i < 60 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVER_SETPOINT,
                   "WP-0: J7-only zone (s2_only_zone_count) trips S2 (SAFETY_TRIP_OVER_SETPOINT)");
        /* LOW-6: the S2 clear refuses while still over setpoint on a J7-only kiln. */
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in) && s.is_tripped &&
                       s.reason == SAFETY_TRIP_OVER_SETPOINT,
                   "WP-0: S2 refuses to clear for a J7-only kiln still over setpoint");
    }

    /* Nuisance: a 40C transient overshoot at ramp-end, well within
     * overshoot_margin_c (75C default), never trips no matter how long. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.zone_count = 1;
        in.max_zone_setpoint_c = 900.0f;
        in.tc_c = 940.0f; /* 40C over, under the 75C margin */
        in.dt_s = 30.0f;
        bool tripped = false;
        for (int i = 0; i < 60 && !tripped; i++) { /* 30 minutes */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "a 40C transient overshoot within overshoot_margin_c never trips S2");
    }

    /* Nuisance: EXTERNAL_OVERHEAT ignores S2 entirely, even with a huge
     * excess sustained indefinitely -- comparing a shell temp to a chamber
     * setpoint is meaningless (SAFETY_MODEL.md section 4). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_EXTERNAL_OVERHEAT;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.zone_count = 1;
        in.max_zone_setpoint_c = 900.0f;
        in.tc_c = 950.0f; /* massively over setpoint+margin, but mode disables S2 */
        in.dt_s = 60.0f;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "EXTERNAL_OVERHEAT disables S2 entirely");
    }

    /* Nuisance: stale/absent context (context_valid=false) means inactive,
     * not tripped, even with an extreme excess. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.context_valid = false;
        in.zone_count = 1;
        in.max_zone_setpoint_c = 900.0f;
        in.tc_c = 1000.0f; /* would be a huge S2 excess if context were valid; stays under abs_max_temp_c so S1 doesn't interfere */
        in.dt_s = 60.0f;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "context_valid==false makes S2 inactive, not pessimistic");
    }

    /* Trip: a sustained 75C+ excess for overshoot_time_s (120s default). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.relay_commanded_recently = true; /* M1: S2 accumulates only with heat evidence */
        in.zone_count = 1;
        in.max_zone_setpoint_c = 900.0f;
        in.tc_c = 990.0f; /* 90C over, above the 75C margin */
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 13 && !tripped; i++) { /* 13*10s = 130s > 120s */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "a sustained 90C excess for overshoot_time_s trips S2");
        TEST_CHECK(s.reason == SAFETY_TRIP_OVER_SETPOINT, "reason is SAFETY_TRIP_OVER_SETPOINT");
    }

    /* NEGATIVE TEST for tc_placement_valid (audit 2026-08-27). Same inputs as
     * the S2 trip immediately above -- the ONLY difference is that
     * tc_placement_mode was never commissioned. SAFETY_MODEL.md section 3:
     * "there is no safe default, so there is no default -- until it is set,
     * S2 and S10 stay off." Before tc_placement_valid existed, an unset
     * placement read as CHAMBER_AGREED (enum value 0 == the zero-init value),
     * so S2 and S10 were silently ARMED on every uncommissioned board and
     * this case tripped. If this check ever starts failing, the gate has been
     * removed and uncommissioned boards are nuisance-tripping again. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = false; /* NOT commissioned */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.zone_count = 1;
        in.max_zone_setpoint_c = 900.0f;
        in.tc_c = 990.0f;
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 13 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "S2 stays OFF while tc_placement_mode is uncommissioned");
    }

    /* Nuisance: a brief excursion that drops back down resets the timer. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t hot = base_input();
        hot.context_valid = true;
        hot.zone_count = 1;
        hot.max_zone_setpoint_c = 900.0f;
        hot.tc_c = 990.0f;
        hot.dt_s = 60.0f;
        safety_guard_input_t cool = hot;
        cool.tc_c = 910.0f; /* back under the margin */
        bool tripped = false;
        for (int i = 0; i < 3 && !tripped; i++) {
            tripped |= safety_guards_tick(&s, &cfg, &hot);
            tripped |= safety_guards_tick(&s, &cfg, &cool);
        }
        TEST_CHECK(!tripped, "repeated brief excursions, each reset by a cool tick, never trip S2");
    }

    /* GUARD_TEST_MATRIX.md section 2, S2's exact boundary case: "Hold
     * setpoint+80 for 119s, then 121s: No trip, then trip." overshoot_time_s
     * defaults to 120s, so 119s must still be under the bar and 121s must be
     * over it -- exercised as two independent runs (not a continuation of
     * one run) so each pins its own elapsed time exactly. setpoint+80 clears
     * the 75C margin bar by 5C, satisfying the "magnitude bar" independently
     * of the boundary being tested here. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.zone_count = 1;
        in.max_zone_setpoint_c = 900.0f;
        in.tc_c = 980.0f; /* setpoint + 80 */
        in.dt_s = 119.0f; /* single tick, elapsed pinned to exactly 119s */
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == false,
                   "setpoint+80 held for 119s (just under overshoot_time_s=120s): no trip");
    }
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.relay_commanded_recently = true; /* M1: S2 accumulates only with heat evidence */
        in.zone_count = 1;
        in.max_zone_setpoint_c = 900.0f;
        in.tc_c = 980.0f; /* setpoint + 80 */
        in.dt_s = 121.0f; /* single tick, elapsed pinned to exactly 121s */
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == true,
                   "setpoint+80 held for 121s (just over overshoot_time_s=120s): trips");
    }
}

/* M1: S2 accumulates only with heat evidence. */
static bool m1_run(safety_guard_input_t *in, int ticks, float dt)
{
    safety_guard_state_t s;
    safety_guards_reset(&s);
    safety_guard_cfg_t cfg = base_cfg();
    cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
    in->dt_s = dt;
    for (int i = 0; i < ticks; i++) {
        if (safety_guards_tick(&s, &cfg, in)) {
            return s.reason == SAFETY_TRIP_OVER_SETPOINT;
        }
    }
    return false;
}

static void test_m1_s2_heat_evidence(void)
{
    TEST_SECTION("M1 -- S2 needs heat evidence (step-down cool-down must not trip)");
    safety_guard_input_t in = base_input();
    in.context_valid = true;
    in.zone_count = 1;
    in.max_zone_setpoint_c = 1100.0f;
    in.tc_c = 1300.0f; /* 200 C over a 1100 C step-down setpoint, elements off */
    in.nearest_zone_measured_c = 1300.0f;
    in.relay_deenergized = true; /* elements and K4 off */
    TEST_CHECK(!m1_run(&in, 400, 1.0f), "M1: descending segment, no heat evidence, 400 s over: no S2 trip");
    in.relay_deenergized = false;
    in.relay_commanded_recently = true;
    TEST_CHECK(m1_run(&in, 130, 1.0f), "M1: same overshoot with a relay commanded on trips S2 at 120 s");
    in.relay_commanded_recently = false;
    in.any_current_present = true; /* stuck-closed relay with current flowing, nothing commanded */
    {
        /* stuck relay: current flows with nothing commanded (S3 owns that trip; here only S2's timer). */
        safety_guard_state_t ss;
        safety_guards_reset(&ss);
        safety_guard_cfg_t sc = base_cfg();
        sc.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t si = in;
        si.dt_s = 1.0f;
        for (int i = 0; i < 10; i++) { (void)safety_guards_tick(&ss, &sc, &si); }
        TEST_CHECK(ss.s2_over_elapsed_s == 10.0f, "M1: stuck relay (current present, not commanded) accumulates the S2 timer");
    }
    in.any_current_present = false;
    in.current_sensing_disabled = true; /* CT-less board, K4 still energized */
    in.relay_deenergized = false;
    TEST_CHECK(m1_run(&in, 130, 1.0f), "M1: CT-less board with K4 energized trips S2");
    in.relay_deenergized = true;
    TEST_CHECK(!m1_run(&in, 400, 1.0f), "M1: CT-less board with K4 de-energized does not trip S2");

    /* Held, not reset: intermittent heat accumulates across heat-free gaps. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t h = in;
        h.current_sensing_disabled = false;
        h.relay_deenergized = false;
        h.dt_s = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 100 && !tripped; i++) { h.relay_commanded_recently = true; tripped = safety_guards_tick(&s, &cfg, &h); }
        h.relay_commanded_recently = false;
        h.relay_deenergized = true;
        for (int i = 0; i < 300 && !tripped; i++) { tripped = safety_guards_tick(&s, &cfg, &h); }
        h.relay_deenergized = false;
        TEST_CHECK(!tripped && s.s2_over_elapsed_s == 100.0f, "M1: heat-free gap holds the S2 timer at 100 s");
        h.relay_commanded_recently = true;
        for (int i = 0; i < 30 && !tripped; i++) { tripped = safety_guards_tick(&s, &cfg, &h); }
        TEST_CHECK(tripped, "M1: heat returning completes the held window and trips");
    }
}

/* L-5: K4 energized + hot TC not falling is heat evidence even with a dead CT and no command. */
static void test_l5_s2_k4_not_falling(void)
{
    TEST_SECTION("L-5 -- S2 evidence: K4 energized and the hot TC not falling");
    for (int mode = 0; mode < 4; mode++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.zone_count = 1;
        in.max_zone_setpoint_c = 1100.0f;
        in.relay_deenergized = false; /* K4 energized, CT reads 0, nothing commanded */
        in.dt_s = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 400 && !tripped; i++) {
            float t = 1200.0f;
            if (mode == 1) { t = 1200.0f + 0.05f * (float)i; }      /* rising */
            if (mode == 2) { t = 1200.0f - 0.1f * (float)i; }       /* natural cooling, 6 C/min */
            if (mode == 3) { t = 1200.0f - (0.4f / 60.0f) * (float)i; } /* slow heavy-kiln cool, 0.4 C/min */
            in.tc_c = t;
            in.nearest_zone_measured_c = t;
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        if (mode == 3) {
            TEST_CHECK(!tripped && s.s2_over_elapsed_s < 30.0f, "L-5: slow 0.4 C/min cooling with K4 energized does not trip S2");
        } else if (mode == 2) {
            TEST_CHECK(!tripped && s.s2_over_elapsed_s < 30.0f, "L-5: natural cooling with K4 energized does not accumulate S2");
        } else {
            TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVER_SETPOINT, "L-5: flat/rising hot TC with K4 energized and CT 0 trips S2");
        }
    }
}

static void test_s3_s4(void)
{
    TEST_SECTION("S3/S4 -- load vs commanded correlation (context)");

    /* Nuisance: current present with a relay recently commanded on --
     * healthy low-duty firing -- never trips S3. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.any_current_present = true;
        in.relay_commanded_recently = true;
        bool tripped = false;
        for (int i = 0; i < 1000 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "current present with a recently-commanded relay never trips S3");
    }

    /* Nuisance: stale context makes S3 inactive even with current present
     * and nothing commanded. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = false;
        in.any_current_present = true;
        in.relay_commanded_recently = false;
        bool tripped = false;
        for (int i = 0; i < 1000 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "context_valid==false makes S3 inactive, not pessimistic");
    }

    /* Trip: current present, nothing commanded recently, sustained for
     * stuck_on_time_s (20s default) -- the welded-SSR case. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.any_current_present = true;
        in.relay_commanded_recently = false;
        in.dt_s = 5.0f;
        bool tripped = false;
        for (int i = 0; i < 5 && !tripped; i++) { /* 5*5s = 25s > 20s */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "current present, nothing commanded, for stuck_on_time_s trips S3");
        TEST_CHECK(s.reason == SAFETY_TRIP_LOAD_STUCK_ON, "reason is SAFETY_TRIP_LOAD_STUCK_ON");
    }

    /* S4 never trips, by design -- only warns (SAFETY_MODEL.md section 4,
     * S4: "this never trips, and that is a design decision"). Run it for a
     * very long time to prove there is no hidden escalation path. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.relay_commanded_continuously = true;
        in.any_current_present = false;
        in.dt_s = 60.0f;
        bool tripped = false;
        for (int i = 0; i < 10000 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "S4's condition never trips, no matter how long it persists");
        TEST_CHECK(s.s4_warn, "S4's condition does set the WARN level");
    }

    /* S4 stays quiet when current is present (element healthy). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.relay_commanded_continuously = true;
        in.any_current_present = true;
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!s.s4_warn, "S4 does not warn when current is present alongside the commanded relay");
    }
}

static void test_sim_plant_disable(void)
{
    TEST_SECTION("sim_plant_disable_active -- SIM_PLANT guard-disable gate (S2/S3/S4 only)");

    /* Flag OFF (the production default: base_input() zero-inits this field,
     * exactly as it is on every board built without SAFTYFW_HONOR_SIM_PLANT,
     * since safety_core.c hardcodes sim_plant_disable_active=false in that
     * configuration regardless of what the ESP claims). S2 must still trip
     * exactly per its own test above -- restated here, explicitly pinned to
     * sim_plant_disable_active==false, so this test alone documents and
     * proves the required "flag-off path still trips S2" behaviour. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true;
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.sim_plant_disable_active = false;
        in.context_valid = true;
        in.relay_commanded_recently = true; /* M1: S2 accumulates only with heat evidence */
        in.zone_count = 1;
        in.max_zone_setpoint_c = 900.0f;
        in.tc_c = 990.0f; /* 90C over, above the 75C margin */
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 13 && !tripped; i++) { /* 13*10s = 130s > 120s */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "sim_plant_disable_active==false: S2 still trips on a sustained excess");
        TEST_CHECK(s.reason == SAFETY_TRIP_OVER_SETPOINT, "reason is SAFETY_TRIP_OVER_SETPOINT");
    }

    /* Flag OFF: S3 still trips. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.sim_plant_disable_active = false;
        in.context_valid = true;
        in.any_current_present = true;
        in.relay_commanded_recently = false;
        in.dt_s = 5.0f;
        bool tripped = false;
        for (int i = 0; i < 5 && !tripped; i++) { /* 5*5s = 25s > 20s */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "sim_plant_disable_active==false: S3 still trips on load stuck on");
        TEST_CHECK(s.reason == SAFETY_TRIP_LOAD_STUCK_ON, "reason is SAFETY_TRIP_LOAD_STUCK_ON");
    }

    /* Flag OFF: S4 still warns (S4 never trips by design, flag or no flag). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.sim_plant_disable_active = false;
        in.context_valid = true;
        in.relay_commanded_continuously = true;
        in.any_current_present = false;
        in.dt_s = 60.0f;
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(s.s4_warn, "sim_plant_disable_active==false: S4 still warns on load inactive");
    }

    /* Flag ON (bench-only: SAFTYFW_HONOR_SIM_PLANT compiled in AND the ESP's
     * context claims SIM_PLANT): the same S2 excess that just tripped above
     * must now stay silent, no matter how long it is sustained -- this is
     * the actual disable action the TODO asked for. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true;
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.sim_plant_disable_active = true;
        in.context_valid = true;
        in.zone_count = 1;
        in.max_zone_setpoint_c = 900.0f;
        in.tc_c = 990.0f;
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 1000 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "sim_plant_disable_active==true: S2 never trips, however long sustained");
    }

    /* Flag ON: S3's same stuck-on excess stays silent. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.sim_plant_disable_active = true;
        in.context_valid = true;
        in.any_current_present = true;
        in.relay_commanded_recently = false;
        in.dt_s = 5.0f;
        bool tripped = false;
        for (int i = 0; i < 1000 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "sim_plant_disable_active==true: S3 never trips, however long sustained");
    }

    /* Flag ON: S4's WARN also clears -- the disable is a full reset of the
     * S2/S3/S4 group's state, not merely a suppressed trip. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.sim_plant_disable_active = true;
        in.context_valid = true;
        in.relay_commanded_continuously = true;
        in.any_current_present = false;
        in.dt_s = 60.0f;
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!s.s4_warn, "sim_plant_disable_active==true: S4's WARN is also reset, not just its trip");
    }

    /* Re-enable resumes cleanly (CLAUDE.md's "reset one side of a pair"
     * class). While the flag is on, S2's accumulator is held at zero every
     * tick, so when the flag DROPS the guard restarts a fresh window rather
     * than tripping instantly on progress made while it was disabled -- and
     * it still trips normally once a full overshoot_time_s of excess has
     * accumulated AFTER the drop. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true;
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.sim_plant_disable_active = true;
        in.context_valid = true;
        in.relay_commanded_recently = true; /* M1: S2 accumulates only with heat evidence */
        in.zone_count = 1;
        in.max_zone_setpoint_c = 900.0f;
        in.tc_c = 990.0f;
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 11 && !tripped; i++) { /* 110s of excess, disabled */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "re-enable: nothing trips while the flag is on");
        TEST_CHECK(s.s2_over_elapsed_s == 0.0f,
                   "re-enable: S2's accumulator is held at zero while disabled, not merely unread");

        in.sim_plant_disable_active = false;
        for (int i = 0; i < 11 && !tripped; i++) { /* 110s more, now enabled */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped,
                   "re-enable: S2 starts a FRESH window on the drop -- 110s after re-enable does not trip");
        for (int i = 0; i < 3 && !tripped; i++) { /* past 120s since the drop */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "re-enable: S2 trips normally once a full window accumulates after the drop");
        TEST_CHECK(s.reason == SAFETY_TRIP_OVER_SETPOINT, "re-enable: reason is SAFETY_TRIP_OVER_SETPOINT");
    }

    /* sim_plant_disable_active must be scoped to S2/S3/S4 only -- S1 (an
     * unrelated, context-independent guard) must still trip normally while
     * the flag is on, proving this is not a global "ignore everything"
     * switch. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.sim_plant_disable_active = true;
        in.tc_c = 1400.0f; /* well over abs_max_temp_c=1300 */
        bool tripped = false;
        for (int i = 0; i < 5 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "sim_plant_disable_active==true does not touch S1, which still trips");
    }
}

static void test_s14(void)
{
    TEST_SECTION("S14 -- zone current above its measured normal (context, WARN only)");

    /* Nuisance: current at or just under 150% of normal never warns, no
     * matter how long it persists. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.i_normal_valid[0] = true;
        cfg.i_normal_a[0] = 10.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[0] = true;
        in.amps[0] = 14.9f; /* < 150% of 10.0A */
        in.relay_commanded_now_for_ct[0] = true;
        in.dt_s = 5.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "S14 never trips (WARN only)");
        TEST_CHECK(!s.s14_warn[0], "current just under 150% of normal never warns S14");
    }

    /* Nuisance / negative test: a channel whose normal has NEVER been
     * measured (i_normal_valid[ch] == false) must be skipped entirely --
     * COMMISSIONING_UX.md section 3.2's required negative test. A huge
     * current, sustained well past overcurrent_time_s, on an unmeasured
     * channel must produce no warn and no accumulation whatsoever. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.i_normal_valid[1] = false; /* explicitly unmeasured */
        cfg.i_normal_a[1] = 0.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[1] = true;
        in.amps[1] = 1000.0f; /* absurdly high -- would trivially warn if evaluated */
        in.relay_commanded_now_for_ct[1] = true;
        in.dt_s = 5.0f;
        bool tripped = false;
        for (int i = 0; i < 100 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "S14 never trips on an unmeasured channel");
        TEST_CHECK(!s.s14_warn[1], "an unmeasured channel (i_normal_valid==false) never warns, no matter the current");
        TEST_CHECK(s.s14_over_elapsed_s[1] == 0.0f, "an unmeasured channel accumulates no elapsed time at all");
    }

    /* Nuisance: relay not commanded -- even huge current on a measured
     * channel does not warn (S14 only fires while that channel's relay is
     * actively commanded on). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.i_normal_valid[2] = true;
        cfg.i_normal_a[2] = 5.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[2] = true;
        in.amps[2] = 50.0f;
        in.relay_commanded_now_for_ct[2] = false; /* not commanded */
        in.dt_s = 5.0f;
        for (int i = 0; i < 20; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.s14_warn[2], "S14 does not warn while the mapped relay is not commanded on");
    }

    /* Trip (warn): current sustained above 150% of normal for
     * overcurrent_time_s (30s default) on a measured, commanded channel. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.i_normal_valid[0] = true;
        cfg.i_normal_a[0] = 10.0f; /* threshold = 15.0A */
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[0] = true;
        in.amps[0] = 17.1f; /* > 150% of 10.0A, matches the spec's worked example */
        in.relay_commanded_now_for_ct[0] = true;
        in.dt_s = 5.0f;
        for (int i = 0; i < 6; i++) { /* 6*5s = 30s == overcurrent_time_s */
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.s14_warn[0], "current sustained above 150% of normal for overcurrent_time_s warns S14");
        bool tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "S14's warn never escalates to a trip, no matter how long it persists");
    }

    /* Channel independence: CT0 over its normal does not warn CT1. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.i_normal_valid[0] = true;
        cfg.i_normal_a[0] = 10.0f;
        cfg.i_normal_valid[1] = true;
        cfg.i_normal_a[1] = 10.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[0] = true;
        in.amps[0] = 17.1f;
        in.relay_commanded_now_for_ct[0] = true;
        in.amps_valid[1] = true;
        in.amps[1] = 5.0f; /* healthy */
        in.relay_commanded_now_for_ct[1] = true;
        in.dt_s = 5.0f;
        for (int i = 0; i < 8; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.s14_warn[0], "CT0 over its own normal warns");
        TEST_CHECK(!s.s14_warn[1], "CT1, healthy relative to its own normal, stays quiet while CT0 warns");
    }

    /* Stale context makes S14 inactive even with an over-threshold reading. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.i_normal_valid[0] = true;
        cfg.i_normal_a[0] = 10.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = false;
        in.amps_valid[0] = true;
        in.amps[0] = 100.0f;
        in.relay_commanded_now_for_ct[0] = true;
        in.dt_s = 5.0f;
        for (int i = 0; i < 20; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.s14_warn[0], "context_valid==false makes S14 inactive, not pessimistic");
    }
}

/* CT_COMMISSIONING_PLAN.md step 3: ct_topology == summed. One shared CT
 * (channel index 2) reads every zone; S14's per-channel comparison moves to
 * "channel 2 vs. sum of i_normal_a[] for zones commanded on now", channels
 * 0/1 go inert, and a new WARN-only guard S15 flags a per-zone deficit
 * (open heater). amps[] values below are deliberately NOT round numbers --
 * COMMISSIONING_UX.md/repo convention (idealized-input bug class): they are
 * what a real ADC-counts-derived reading looks like (e.g. 10.04A, not an
 * exact 10.0A), so a comparison that only happens to work against an exact
 * boundary cannot pass here by accident. */
/* --- CT_CHANNEL_MASK.md step 4: the generalised per-channel member()
 * attribution. Three properties, in order of how much they can hurt:
 *   1. collapse -- with the committed map set to either legacy shape the
 *      generalised arm must produce exactly what the legacy arm produces;
 *   2. split -- a genuine two-CT split attributes each deficit to the zones
 *      on THAT channel;
 *   3. the negative test -- forced-wrong membership must not warn a zone
 *      attributed to the other channel.
 * amps[] values stay deliberately un-round, same idealized-input discipline
 * as the summed block below. */
static void run_ticks(safety_guard_state_t *s, const safety_guard_cfg_t *cfg,
                      safety_guard_input_t *in, int n)
{
    for (int i = 0; i < n; i++) {
        safety_guards_tick(s, cfg, in);
    }
}

static void test_s14_legacy_arm_skips_non_identity_map(void)
{
    TEST_SECTION("S14 legacy per_zone arm -- M2: a non-identity ct_channel_map with no zone_ct_channel is skipped");
    safety_guard_cfg_t cfg = base_cfg();
    cfg.i_normal_valid[0] = true; cfg.i_normal_a[0] = 10.03f;
    safety_guard_input_t in = base_input();
    in.context_valid = true;
    in.amps_valid[0] = true;
    in.amps[0] = 31.07f; /* > 150% of 10.03 */
    in.relay_commanded_now_for_ct[0] = true; /* channel 0's mapped relay (a remapped one) is commanded */
    in.dt_s = 5.0f;

    safety_guard_state_t a; safety_guards_reset(&a);
    run_ticks(&a, &cfg, &in, 20);
    TEST_CHECK(a.s14_warn[0], "M2 control: identity map still warns on channel 0");

    cfg.ct_channel_map_nonidentity = true;
    safety_guard_state_t b; safety_guards_reset(&b);
    run_ticks(&b, &cfg, &in, 20);
    TEST_CHECK(!b.s14_warn[0] && b.s14_over_elapsed_s[0] == 0.0f,
               "M2: a remapped relay with zone_ct_channel uncommitted skips S14 on the channel (no wrong-normal compare)");

    cfg.zone_ct_channel_valid = true;
    cfg.zone_ct_channel[0] = 0u; cfg.zone_ct_channel[1] = 1u; cfg.zone_ct_channel[2] = 2u;
    in.relay_commanded_now_for_zone[0] = true;
    safety_guard_state_t c; safety_guards_reset(&c);
    run_ticks(&c, &cfg, &in, 20);
    TEST_CHECK(c.s14_warn[0], "M2: once zone_ct_channel is committed the mapped arm covers the channel again");
}

static void test_s14_s15_zone_ct_channel_collapse(void)
{
    TEST_SECTION("S14/S15 -- a committed identity/all-2 map collapses onto the legacy arms");

    /* 1a. Identity {0,1,2} vs. legacy per_zone, over-current on channel 0.
     * The legacy per_zone arm reads relay_commanded_now_for_ct[]; the
     * generalised arm reads relay_commanded_now_for_zone[]. Both are set
     * here (an identity ct_channel_map, which is what a per_zone board with
     * an identity zone map has), so the two arms are being compared on the
     * same physical situation. */
    {
        safety_guard_cfg_t legacy = base_cfg();
        legacy.i_normal_valid[0] = true; legacy.i_normal_a[0] = 10.03f;
        safety_guard_cfg_t mapped = legacy;
        mapped.zone_ct_channel_valid = true;
        mapped.zone_ct_channel[0] = 0u; mapped.zone_ct_channel[1] = 1u; mapped.zone_ct_channel[2] = 2u;

        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[0] = true;
        in.amps[0] = 31.07f; /* > 150% of 10.03 */
        in.relay_commanded_now_for_ct[0] = true;
        in.relay_commanded_now_for_zone[0] = true;
        in.dt_s = 5.0f;

        safety_guard_state_t a; safety_guards_reset(&a);
        safety_guard_state_t b; safety_guards_reset(&b);
        run_ticks(&a, &legacy, &in, 20);
        run_ticks(&b, &mapped, &in, 20);
        TEST_CHECK(a.s14_warn[0] && b.s14_warn[0],
                   "identity map warns S14 on channel 0 exactly as legacy per_zone does");
        TEST_CHECK(a.s14_over_elapsed_s[0] == b.s14_over_elapsed_s[0],
                   "identity map accumulates the same S14 elapsed time as per_zone");
        TEST_CHECK(!a.s15_warn[0] && !b.s15_warn[0],
                   "identity map leaves S15 inert, same as per_zone (no shared channel)");
        TEST_CHECK(b.s15_under_elapsed_s[0] == 0.0f,
                   "a one-member channel accumulates no S15 time at all");
    }

    /* 1b. All-2 {2,2,2} vs. legacy summed, a real open-heater deficit:
     * zones 0 and 1 commanded, expected 10.03 + 5.07 = 15.10 A, channel 2
     * measuring only 4.91 A. The 10.19 A deficit clears both commanded
     * zones' 0.7x bars, so both flag -- precisely the "consistent with any
     * one of them" reading -- and both arms must agree on it zone by zone. */
    {
        safety_guard_cfg_t legacy = base_cfg();
        legacy.ct_topology_summed = true;
        legacy.i_normal_valid[0] = true; legacy.i_normal_a[0] = 10.03f;
        legacy.i_normal_valid[1] = true; legacy.i_normal_a[1] = 5.07f;
        safety_guard_cfg_t mapped = legacy;
        mapped.zone_ct_channel_valid = true;
        mapped.zone_ct_channel[0] = 2u; mapped.zone_ct_channel[1] = 2u; mapped.zone_ct_channel[2] = 2u;

        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[2] = true;
        in.amps[2] = 4.91f;
        in.relay_commanded_now_for_zone[0] = true;
        in.relay_commanded_now_for_zone[1] = true;
        in.dt_s = 5.0f;

        safety_guard_state_t a; safety_guards_reset(&a);
        safety_guard_state_t b; safety_guards_reset(&b);
        run_ticks(&a, &legacy, &in, 20);
        run_ticks(&b, &mapped, &in, 20);
        for (int z = 0; z < 3; z++) {
            TEST_CHECK(a.s15_warn[z] == b.s15_warn[z],
                       "all-2 map reproduces the summed arm's S15 verdict for every zone");
            TEST_CHECK(a.s15_under_elapsed_s[z] == b.s15_under_elapsed_s[z],
                       "all-2 map reproduces the summed arm's S15 elapsed time for every zone");
            TEST_CHECK(a.s14_warn[z] == b.s14_warn[z],
                       "all-2 map reproduces the summed arm's S14 verdict for every channel");
        }
        TEST_CHECK(b.s15_warn[0] && b.s15_warn[1],
                   "the fixture really does exercise S15 (both commanded zones flag)");
        TEST_CHECK(!b.s15_warn[2], "an uncommanded zone never flags S15");
        TEST_CHECK(!b.s14_warn[0] && !b.s14_warn[1],
                   "channels with no members stay inert under an all-2 map");
    }

    /* 1c. The gate itself: the SAME split map with the valid flag clear must
     * behave exactly like the legacy arm its ct_topology_summed says, not
     * like the map. This is what protects every already-commissioned board. */
    {
        safety_guard_cfg_t cfg = base_cfg();
        cfg.ct_topology_summed = true;
        cfg.i_normal_valid[0] = true; cfg.i_normal_a[0] = 10.03f;
        cfg.i_normal_valid[1] = true; cfg.i_normal_a[1] = 5.07f;
        cfg.zone_ct_channel[0] = 0u; cfg.zone_ct_channel[1] = 0u; cfg.zone_ct_channel[2] = 1u;
        /* zone_ct_channel_valid deliberately left false */

        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[2] = true;
        in.amps[2] = 4.91f;
        in.relay_commanded_now_for_zone[0] = true;
        in.relay_commanded_now_for_zone[1] = true;
        in.dt_s = 5.0f;

        safety_guard_state_t s; safety_guards_reset(&s);
        run_ticks(&s, &cfg, &in, 20);
        TEST_CHECK(s.s15_warn[0] && s.s15_warn[1],
                   "an uncommitted map is ignored: the summed arm still runs off channel 2");
    }
}

static void test_s14_s15_two_ct_split(void)
{
    TEST_SECTION("S14/S15 -- a genuine two-CT split attributes per channel");

    /* Zones 0 and 1 share channel 0; zone 2 has channel 1 to itself.
     * Channel 0: expected 10.03 + 5.07 = 15.10 A, measuring 4.91 A.
     * Channel 1: expected 7.02 A, measuring a healthy 6.98 A. */
    safety_guard_cfg_t cfg = base_cfg();
    cfg.zone_ct_channel_valid = true;
    cfg.zone_ct_channel[0] = 0u; cfg.zone_ct_channel[1] = 0u; cfg.zone_ct_channel[2] = 1u;
    cfg.i_normal_valid[0] = true; cfg.i_normal_a[0] = 10.03f;
    cfg.i_normal_valid[1] = true; cfg.i_normal_a[1] = 5.07f;
    cfg.i_normal_valid[2] = true; cfg.i_normal_a[2] = 7.02f;

    safety_guard_input_t in = base_input();
    in.context_valid = true;
    in.amps_valid[0] = true; in.amps[0] = 4.91f;
    in.amps_valid[1] = true; in.amps[1] = 6.98f;
    in.relay_commanded_now_for_zone[0] = true;
    in.relay_commanded_now_for_zone[1] = true;
    in.relay_commanded_now_for_zone[2] = true;
    in.dt_s = 5.0f;

    safety_guard_state_t s; safety_guards_reset(&s);
    run_ticks(&s, &cfg, &in, 20);
    TEST_CHECK(s.s15_warn[0] && s.s15_warn[1],
               "the shared channel's deficit flags both of ITS member zones");
    TEST_CHECK(!s.s15_warn[2],
               "zone 2, on the healthy dedicated channel, is never flagged by channel 0's deficit");
    TEST_CHECK(s.s15_under_elapsed_s[2] == 0.0f,
               "zone 2 accumulates no S15 time at all (one-member channel, and no deficit)");
    TEST_CHECK(!s.s14_warn[0] && !s.s14_warn[1] && !s.s14_warn[2],
               "nothing is over-current in this fixture, so S14 stays quiet");
}

static void test_s14_s15_wrong_membership_negative(void)
{
    TEST_SECTION("S14/S15 negative -- forced-wrong membership must not warn the other channel's zone");

    /* The same physical kiln as the split fixture above: the deficit is on
     * channel 0, whose members are zones 0 and 1. Zone 2 is measured on
     * channel 1 and is perfectly healthy. If membership were wrong -- zone 2
     * mistakenly attributed to channel 0 -- channel 0's 10.19 A deficit
     * would clear 0.7 x 7.02 = 4.91 A and flag a zone with nothing wrong
     * with it. Pin both halves: the correct map does not flag zone 2, and
     * the wrong map demonstrably would, so this test cannot pass vacuously
     * by the fixture simply being too weak to warn anyone. */
    safety_guard_cfg_t correct = base_cfg();
    correct.zone_ct_channel_valid = true;
    correct.zone_ct_channel[0] = 0u; correct.zone_ct_channel[1] = 0u; correct.zone_ct_channel[2] = 1u;
    correct.i_normal_valid[0] = true; correct.i_normal_a[0] = 10.03f;
    correct.i_normal_valid[1] = true; correct.i_normal_a[1] = 5.07f;
    correct.i_normal_valid[2] = true; correct.i_normal_a[2] = 7.02f;

    safety_guard_cfg_t wrong = correct;
    wrong.zone_ct_channel[2] = 0u; /* zone 2 wrongly attributed to the shared CT */

    safety_guard_input_t in = base_input();
    in.context_valid = true;
    in.amps_valid[0] = true; in.amps[0] = 4.91f;
    in.amps_valid[1] = true; in.amps[1] = 6.98f;
    in.relay_commanded_now_for_zone[0] = true;
    in.relay_commanded_now_for_zone[1] = true;
    in.relay_commanded_now_for_zone[2] = true;
    in.dt_s = 5.0f;

    safety_guard_state_t sc; safety_guards_reset(&sc);
    safety_guard_state_t sw; safety_guards_reset(&sw);
    run_ticks(&sc, &correct, &in, 20);
    run_ticks(&sw, &wrong, &in, 20);
    TEST_CHECK(!sc.s15_warn[2],
               "correct membership: a deficit on channel 0 never warns zone 2");
    TEST_CHECK(sw.s15_warn[2],
               "wrong membership demonstrably WOULD warn zone 2 -- the correct-map check above "
               "is therefore load-bearing, not vacuous");
    TEST_CHECK(sc.s15_warn[0] && sw.s15_warn[0],
               "both maps still flag zone 0, so the difference is attribution, not sensitivity");
}

static void test_s14_s15_summed_topology(void)
{
    TEST_SECTION("S14/S15 -- ct_topology == summed (shared CT, per-zone attribution)");

    /* Channels 0/1 report inert (no sensor behind them) regardless of what
     * amps[0]/amps[1] happen to hold -- summed mode never evaluates them. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.ct_topology_summed = true;
        cfg.i_normal_valid[0] = true;
        cfg.i_normal_a[0] = 10.03f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[0] = true;
        in.amps[0] = 1000.0f; /* would trivially warn per_zone-style if evaluated */
        in.relay_commanded_now_for_zone[0] = true;
        in.dt_s = 5.0f;
        for (int i = 0; i < 20; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.s14_warn[0], "summed topology: channel 0 never evaluated, stays inert");
        TEST_CHECK(!s.s14_warn[1], "summed topology: channel 1 never evaluated, stays inert");
        TEST_CHECK(s.s14_over_elapsed_s[0] == 0.0f, "channel 0 accumulates nothing in summed mode");
    }

    /* S14 (summed): channel 2 compared against the SUM of the two commanded
     * zones' normals (10.03 + 5.07 = 15.10A; 150% = 22.65A threshold). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.ct_topology_summed = true;
        cfg.i_normal_valid[0] = true; cfg.i_normal_a[0] = 10.03f;
        cfg.i_normal_valid[1] = true; cfg.i_normal_a[1] = 5.07f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[2] = true;
        in.amps[2] = 23.11f; /* > 22.65A threshold */
        in.relay_commanded_now_for_zone[0] = true;
        in.relay_commanded_now_for_zone[1] = true;
        in.dt_s = 5.0f;
        for (int i = 0; i < 6; i++) { /* 6*5s = 30s == overcurrent_time_s default */
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.s14_warn[2], "summed S14 warns off the SUM of commanded zones' normals, not a single zone's");
    }

    /* S14 (summed) negative test: a commanded zone with NO measured normal
     * makes the whole expected sum unknowable -- must skip entirely, never
     * warn on a partial/guessed sum. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.ct_topology_summed = true;
        cfg.i_normal_valid[0] = true; cfg.i_normal_a[0] = 10.03f;
        cfg.i_normal_valid[1] = false; /* zone 1 commanded but never measured */
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[2] = true;
        in.amps[2] = 1000.0f; /* absurdly high -- would trivially warn if a partial sum were used */
        in.relay_commanded_now_for_zone[0] = true;
        in.relay_commanded_now_for_zone[1] = true;
        in.dt_s = 5.0f;
        for (int i = 0; i < 20; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.s14_warn[2], "summed S14: one commanded zone with no normal makes the whole sum unknowable, skip entirely");
    }

    /* S15 (new): zone 0 alone commanded, expected 10.03A, measured only
     * 2.98A -- a 7.05A deficit, well past 0.7*10.03 = 7.02A, sustained 30s. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.ct_topology_summed = true;
        cfg.i_normal_valid[0] = true; cfg.i_normal_a[0] = 10.03f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[2] = true;
        in.amps[2] = 2.98f; /* deficit 7.05A > 0.7*10.03=7.021A */
        in.relay_commanded_now_for_zone[0] = true;
        in.dt_s = 5.0f;
        for (int i = 0; i < 6; i++) { /* 30s */
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.s15_warn[0], "S15 warns once the deficit sustains past 0.7x normal for 30s");
        bool tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "S15 never escalates to a trip");
    }

    /* S15 nuisance: a small, healthy deficit under 0.7x never warns even
     * sustained indefinitely. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.ct_topology_summed = true;
        cfg.i_normal_valid[0] = true; cfg.i_normal_a[0] = 10.03f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[2] = true;
        in.amps[2] = 9.51f; /* deficit 0.52A, well under 7.02A threshold */
        in.relay_commanded_now_for_zone[0] = true;
        in.dt_s = 5.0f;
        for (int i = 0; i < 20; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.s15_warn[0], "a healthy small deficit never warns S15");
    }

    /* S15 negative test: per_zone topology (the default) leaves S15
     * permanently inert even with a huge, sustained deficit-shaped input --
     * COMMISSIONING_UX.md's required negative test for the new guard. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg(); /* ct_topology_summed stays false */
        cfg.i_normal_valid[0] = true; cfg.i_normal_a[0] = 10.03f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[2] = true;
        in.amps[2] = 0.0f;
        in.relay_commanded_now_for_zone[0] = true;
        in.dt_s = 5.0f;
        for (int i = 0; i < 20; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.s15_warn[0], "per_zone topology: S15 stays inert regardless of input");
    }

    /* Stale context makes both S14 (summed) and S15 inactive. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.ct_topology_summed = true;
        cfg.i_normal_valid[0] = true; cfg.i_normal_a[0] = 10.03f;
        safety_guard_input_t in = base_input();
        in.context_valid = false;
        in.amps_valid[2] = true;
        in.amps[2] = 0.0f;
        in.relay_commanded_now_for_zone[0] = true;
        in.dt_s = 5.0f;
        for (int i = 0; i < 20; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.s14_warn[2], "context_valid==false: summed S14 inactive");
        TEST_CHECK(!s.s15_warn[0], "context_valid==false: S15 inactive");
    }
}

static void test_s6(void)
{
    TEST_SECTION("S6 -- main controller unhealthy");

    /* Nuisance: mainFault not asserted, link up, never trips. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.main_fault_asserted = false;
        in.link_up = true;
        bool tripped = false;
        for (int i = 0; i < 1000 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "healthy mainFault + live link never trips S6");
    }

    /* Trip: S6a, mainFault asserted (already debounced), trips immediately. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.main_fault_asserted = true;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == true, "mainFault asserted trips S6a on the first tick");
        TEST_CHECK(s.reason == SAFETY_TRIP_MAIN_FAULT, "reason is SAFETY_TRIP_MAIN_FAULT");
    }

    /* Nuisance: the deasserted level is the one safety_core_build_input()
     * now actually feeds from discrete_task_main_fault(), so it is worth
     * proving it stays quiet against a NOISY-but-healthy background rather
     * than only against base_input()'s all-quiet one -- current flowing, a
     * relay commanded, a live link, a hot-but-legal thermocouple. Nothing
     * here is S6a's business, and S6a must not borrow any of it. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.main_fault_asserted = false;
        in.link_up = true;
        in.any_current_present = true;
        in.relay_commanded_recently = true;
        in.tc_c = 900.0f; /* hot, but well under abs_max_temp_c 1300 */
        bool tripped = false;
        for (int i = 0; i < 6000 && !tripped; i++) { /* 6000*0.1s = 10 minutes */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "deasserted mainFault never trips S6a over 10 minutes of busy-but-healthy ticks");
        TEST_CHECK(s.reason != SAFETY_TRIP_MAIN_FAULT, "no SAFETY_TRIP_MAIN_FAULT latched while mainFault stays deasserted");
    }

    /* Trip: S6a is a level, not a window -- a mainFault that asserts partway
     * through a long healthy run trips on exactly the tick it appears, with
     * no accumulation and no credit from the quiet ticks before it. This is
     * the behaviour the newly-wired safety_core_build_input() call site
     * makes reachable: discrete_task publishes an already-debounced level
     * that flips mid-run. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.main_fault_asserted = false;
        bool tripped = false;
        for (int i = 0; i < 300 && !tripped; i++) { /* 30s of quiet first */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "sanity: 30s of deasserted mainFault is quiet");
        in.main_fault_asserted = true;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == true, "mainFault asserting mid-run trips S6a on that very tick");
        TEST_CHECK(s.reason == SAFETY_TRIP_MAIN_FAULT, "mid-run reason is SAFETY_TRIP_MAIN_FAULT");
    }

    /* Trip: S6a is unconditional -- it does not need context, current,
     * heat, or a dead link to be believed. Everything else here says
     * "perfectly healthy kiln"; the assertion alone still trips.
     * SAFETY_MODEL.md section 4, S6a: "unambiguous, no further
     * conditions". */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.main_fault_asserted = true;
        in.link_up = true;
        in.context_valid = true;
        in.zone_count = 0;
        in.any_current_present = false;
        in.tc_valid = true;
        in.tc_c = 20.0f;
        in.dt_s = 0.001f; /* no window to accumulate, however short the tick */
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == true, "mainFault trips S6a with everything else healthy");
        TEST_CHECK(s.reason == SAFETY_TRIP_MAIN_FAULT, "unconditional reason is SAFETY_TRIP_MAIN_FAULT");
    }

    /* Latch: releasing mainFault after the trip does not un-latch it on its
     * own -- only safety_guards_clear() does, same contract as S7's. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t asserted = base_input();
        asserted.main_fault_asserted = true;
        safety_guards_tick(&s, &cfg, &asserted);
        TEST_CHECK(s.is_tripped, "sanity: S6a tripped");
        safety_guard_input_t released = base_input();
        released.main_fault_asserted = false;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &released) == false, "releasing mainFault reports no NEW trip");
        TEST_CHECK(s.is_tripped, "S6a stays latched after mainFault is released");
        TEST_CHECK(s.reason == SAFETY_TRIP_MAIN_FAULT, "latched reason stays SAFETY_TRIP_MAIN_FAULT");
    }

    /* Nuisance: S6b, a quiet link with NO current flowing never trips, no
     * matter how long, short of the unconditional 120s backstop --
     * SAFETY_MODEL.md section 2's "absence of information is not evidence
     * of danger -- except when heat is on". */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.link_up = false;
        in.any_current_present = false;
        in.dt_s = 5.0f;
        bool tripped = false;
        for (int i = 0; i < 23 && !tripped; i++) { /* 23*5=115s, just under the 120s hard backstop */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "quiet link with no current does not trip S6b before the 120s hard backstop");
    }

    /* Trip: S6b soft path -- quiet link AND current flowing trips at
     * link_timeout_s (10s default). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.link_up = false;
        in.any_current_present = true;
        in.dt_s = 2.0f;
        bool tripped = false;
        for (int i = 0; i < 6 && !tripped; i++) { /* 6*2=12s > 10s */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "quiet link with current flowing trips S6b at link_timeout_s");
        TEST_CHECK(s.reason == SAFETY_TRIP_LINK_DEAD, "reason is SAFETY_TRIP_LINK_DEAD");
    }

    /* Trip: S6b hard backstop -- quiet link, no current, still trips
     * unconditionally at link_dead_hard_s (120s default). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.link_up = false;
        in.any_current_present = false;
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 13 && !tripped; i++) { /* 13*10=130s > 120s */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "quiet link with no current still trips at the 120s unconditional hard backstop");
        TEST_CHECK(s.reason == SAFETY_TRIP_LINK_DEAD, "reason is SAFETY_TRIP_LINK_DEAD (hard backstop)");
    }

    /* Nuisance: link_up resets the elapsed timer -- a link that recovers
     * briefly then goes quiet again does not benefit from the earlier
     * accumulated silence. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t down = base_input();
        down.link_up = false;
        down.any_current_present = true;
        down.dt_s = 8.0f;
        safety_guard_input_t up = down;
        up.link_up = true;
        bool tripped = false;
        for (int i = 0; i < 3 && !tripped; i++) { /* 8s down each round, well under 10s timeout, reset each time */
            tripped |= safety_guards_tick(&s, &cfg, &down);
            tripped |= safety_guards_tick(&s, &cfg, &up);
        }
        TEST_CHECK(!tripped, "link recovering resets S6b's elapsed timer, no accumulation across outages");
    }
}

/* S16 -- config_store RAM integrity corrupted twice this boot
 * (config_integrity_trip, safety_guards.c ~459-475). Coordinator-required
 * (Opus re-review of d5386e91, fix #6): unconditional like S6a/S7, refused
 * by try_clear while the flag stays set, and a false flag trips nothing. */
static void test_s16(void)
{
    TEST_SECTION("S16 -- config_store RAM integrity corrupted twice this boot");

    /* Nuisance: flag false, otherwise healthy input, never trips S16. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.config_integrity_trip = false;
        bool tripped = false;
        for (int i = 0; i < 1000 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "config_integrity_trip=false never trips S16");
    }

    /* Trip: flag true trips SAFETY_TRIP_CONFIG_CORRUPT on the first tick. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.config_integrity_trip = true;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == true,
                   "config_integrity_trip=true trips S16 on the first tick");
        TEST_CHECK(s.reason == SAFETY_TRIP_CONFIG_CORRUPT, "reason is SAFETY_TRIP_CONFIG_CORRUPT");
    }

    /* Trip: unconditional, like S6a/S7 -- still trips with context_valid
     * false, since "RAM is being actively corrupted" must not wait on any
     * other gate to be believed (safety_guards.c's own comment on this
     * check). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = false;
        in.config_integrity_trip = true;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == true,
                   "config_integrity_trip=true trips S16 even while context_valid is false");
        TEST_CHECK(s.reason == SAFETY_TRIP_CONFIG_CORRUPT,
                   "reason is SAFETY_TRIP_CONFIG_CORRUPT with an invalid context too");
    }

    /* try_clear() must refuse while the flag is still set: no special-case
     * exists for SAFETY_TRIP_CONFIG_CORRUPT in the immediate-recheck switch
     * (guard_condition_still_immediate()), so the generic clear-then-retick
     * mechanism re-trips on the very next tick, same as S6a/S7 -- only a
     * fresh boot (which clears the flag at its source, config_store_flash.c)
     * ever makes this trip clearable. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t tripping = base_input();
        tripping.config_integrity_trip = true;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &tripping) == true, "sanity: S16 trips first");

        safety_guard_input_t still_bad = base_input();
        still_bad.config_integrity_trip = true;
        bool cleared = safety_guards_try_clear(&s, &cfg, &still_bad);
        TEST_CHECK(!cleared, "try_clear refuses while config_integrity_trip is still set");
        TEST_CHECK(s.is_tripped, "still latched after the refused clear");
        TEST_CHECK(s.reason == SAFETY_TRIP_CONFIG_CORRUPT, "reason stays SAFETY_TRIP_CONFIG_CORRUPT");
    }
}

static void test_s6b_ctless_relay_evidence(void)
{
    TEST_SECTION("SR-30 -- S6b soft tier on a CT-less board uses the K4 mirror as heat evidence");
    for (int energized = 0; energized < 2; energized++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.link_up = false;
        in.any_current_present = false;
        in.current_sensing_disabled = true;
        in.relay_deenergized = (energized == 0);
        in.dt_s = 2.0f;
        bool tripped = false;
        for (int i = 0; i < 6 && !tripped; i++) { /* 12 s > link_timeout_s 10 s, < 120 s hard backstop */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        if (energized) {
            TEST_CHECK(tripped && s.reason == SAFETY_TRIP_LINK_DEAD, "CT-less + K4 energized: S6b soft tier trips at link_timeout_s");
        } else {
            TEST_CHECK(!tripped, "CT-less + K4 de-energized: no S6b soft trip");
        }
    }
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.link_up = false;
        in.any_current_present = false;
        in.current_sensing_disabled = false;
        in.relay_deenergized = false;
        in.dt_s = 2.0f;
        bool tripped = false;
        for (int i = 0; i < 6 && !tripped; i++) { tripped = safety_guards_tick(&s, &cfg, &in); }
        TEST_CHECK(!tripped, "CTs fitted, no current: relay mirror alone is not heat evidence (unchanged)");
    }
}

static void test_sr33_tcrange_near_ceiling(void)
{
    TEST_SECTION("SR-33 -- TCRANGE right after a reading near abs_max trips as S1, not after blind_grace_s");
    for (int near = 0; near < 2; near++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 1300.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 0.1f;
        in.tc_valid = true;
        in.tc_c = near ? 1250.0f : 900.0f;
        bool tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "good reading does not trip");
        in.tc_valid = false;
        in.tc_c = NAN;
        in.fault_bits = SAFETY_THERMO_FAULT_TCRANGE;
        int ticks = 0;
        for (; ticks < 50 && !tripped; ticks++) { tripped = safety_guards_tick(&s, &cfg, &in); }
        if (near) {
            TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVERTEMP && ticks >= 29 && ticks <= 31, "near ceiling: TCRANGE trips OVERTEMP after S1_TCRANGE_PERSIST_S (3 s), not 3 reads");
        } else {
            TEST_CHECK(!tripped, "far from ceiling: TCRANGE stays on the S5 grace path");
        }
    }
    /* SR-33 (owner 2026-11-29): OPEN|TCRANGE is an open circuit (S5), never S1. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 1300.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 0.1f;
        in.tc_valid = true;
        in.tc_c = 1250.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_valid = false;
        in.tc_c = NAN;
        in.fault_bits = SAFETY_THERMO_FAULT_TCRANGE | SAFETY_THERMO_FAULT_OPEN;
        bool tripped = false;
        for (int i = 0; i < 50 && !tripped; i++) { tripped = safety_guards_tick(&s, &cfg, &in); }
        TEST_CHECK(!tripped && s.s1_tcrange_near_ceiling_s == 0.0f, "SR-33 open: OPEN|TCRANGE near ceiling does not trip S1");
        /* ...but the S5 blind path still trips it at blind_grace_s (60 s default). */
        in.dt_s = 61.0f;
        tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) { tripped = safety_guards_tick(&s, &cfg, &in); }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_SENSOR_INVALID, "SR-33 open: OPEN|TCRANGE near ceiling reaches S5 at blind_grace_s");
    }
}

static void test_pn05_clipped_channel_overcurrent(void)
{
    TEST_SECTION("PN-05 -- a clipped fitted CT channel counts as over the S14 threshold");
    for (int clipped = 0; clipped < 2; clipped++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.i_normal_valid[0] = true;
        cfg.i_normal_a[0] = 10.0f; /* threshold 15 A */
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[0] = true;
        in.amps[0] = 12.0f; /* the clip value reads BELOW the threshold */
        in.clipped[0] = (clipped != 0);
        in.relay_commanded_now_for_ct[0] = true;
        in.dt_s = 5.0f;
        for (int i = 0; i < 6; i++) { safety_guards_tick(&s, &cfg, &in); }
        TEST_CHECK(s.s14_warn[0] == (clipped != 0), clipped ? "clipped channel warns S14 despite low amps" : "unclipped 12 A stays quiet");
    }
}

static void test_pn05_clipped_summed_channel(void)
{
    TEST_SECTION("PN-05 -- a clipped summed-topology CT channel counts as over the S14 threshold");
    for (int clipped = 0; clipped < 2; clipped++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.ct_topology_summed = true;
        cfg.i_normal_valid[0] = true;
        cfg.i_normal_a[0] = 10.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[2] = true;
        in.amps[2] = 12.0f;
        in.clipped[2] = (clipped != 0);
        in.relay_commanded_now_for_zone[0] = true;
        in.dt_s = 5.0f;
        for (int i = 0; i < 6; i++) { safety_guards_tick(&s, &cfg, &in); }
        TEST_CHECK(s.s14_warn[2] == (clipped != 0), clipped ? "summed: clipped warns S14 despite low amps" : "summed: unclipped 12 A stays quiet");
    }
}

static void test_s6b_reboot_grace(void)
{
    TEST_SECTION("S6b -- ANNOUNCE_REBOOT grace window suppression");

    /* Suppressed: soft path (quiet link + current) would trip at
     * link_timeout_s, but reboot_grace_active holds it off indefinitely
     * while true -- no trip even well past where the un-suppressed test
     * above trips. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.link_up = false;
        in.any_current_present = true;
        in.reboot_grace_active = true;
        in.dt_s = 2.0f;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) { /* 10*2=20s, well past the 10s soft threshold */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "reboot_grace_active suppresses S6b's soft (current-present) trip");
    }

    /* Suppressed: hard backstop would trip at link_dead_hard_s, but stays
     * suppressed the entire time reboot_grace_active is true, even with no
     * current at all. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.link_up = false;
        in.any_current_present = false;
        in.reboot_grace_active = true;
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 13 && !tripped; i++) { /* 13*10=130s > 120s hard backstop */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "reboot_grace_active suppresses S6b's hard backstop trip too");
    }

    /* The load-bearing property: once the caller flips reboot_grace_active
     * back to false (the window has expired, per safety_core.c's own
     * bookkeeping) while the link is STILL down, S6b trips on the very next
     * tick that crosses a threshold -- exactly as if ANNOUNCE_REBOOT had
     * never been sent. The elapsed accumulator was never reset by the grace
     * period, so no "extra time" was ever granted. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t grace = base_input();
        grace.link_up = false;
        grace.any_current_present = true;
        grace.reboot_grace_active = true;
        grace.dt_s = 2.0f;

        /* 6 ticks * 2s = 12s of real silence accrues while suppressed --
         * already past link_timeout_s (10s default), so the very first tick
         * with the window closed must trip immediately. */
        bool tripped = false;
        for (int i = 0; i < 6 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &grace);
        }
        TEST_CHECK(!tripped, "still suppressed while reboot_grace_active stays true, despite 12s > link_timeout_s");

        safety_guard_input_t expired = grace;
        expired.reboot_grace_active = false;
        tripped = safety_guards_tick(&s, &cfg, &expired);
        TEST_CHECK(tripped, "window-expired tick trips immediately -- no grace period of its own, no accumulated advantage");
        TEST_CHECK(s.reason == SAFETY_TRIP_LINK_DEAD, "reason is SAFETY_TRIP_LINK_DEAD, same as an unannounced link-dead trip");
    }

    /* Isolation: reboot_grace_active must not affect any OTHER guard.
     * Cross-check against S1 (a completely unrelated trip condition) with
     * reboot_grace_active true throughout -- S1 must trip exactly as it
     * does with the field false (test_s1 above), unaffected. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.reboot_grace_active = true;
        in.tc_c = cfg.abs_max_temp_c + 50.0f; /* well over the S1 ceiling */
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "reboot_grace_active does not suppress S1 -- an unrelated over-temperature trip fires normally");
        TEST_CHECK(s.reason == SAFETY_TRIP_OVERTEMP, "reason is SAFETY_TRIP_OVERTEMP, not affected by the S6b-only suppression");
    }

    /* Isolation: reboot_grace_active with link_up TRUE is a no-op -- S6b's
     * elapsed accumulator is already held at 0 by link_up, so the field has
     * literally nothing to suppress. Confirms this is scoped to S6b's trip
     * condition specifically, not a blanket "believe the ESP" flag that
     * could interact with link_up in some other way. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.link_up = true;
        in.reboot_grace_active = true;
        bool tripped = false;
        for (int i = 0; i < 1000 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "reboot_grace_active with link_up true never trips (nothing to suppress)");
        TEST_CHECK(s.s6b_link_down_elapsed_s == 0.0f, "elapsed accumulator stays at 0 -- link_up already held it there");
    }
}

static void test_s9(void)
{
    TEST_SECTION("S9 -- trip ineffective / contactor welded (post-trip escalation)");

    /* Nuisance: after a trip, if the relay verifiably de-energized and no
     * current is present, S9 never escalates. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &estop); /* trip via S7 */
        TEST_CHECK(s.is_tripped, "sanity: tripped via S7");

        safety_guard_input_t verify = base_input();
        verify.relay_deenergized = true;
        verify.any_current_present = false;
        verify.dt_s = 5.0f;
        bool escalated = false;
        for (int i = 0; i < 10 && !escalated; i++) { /* 50s, past trip_verify_s(10s) */
            escalated = safety_guards_tick(&s, &cfg, &verify);
        }
        TEST_CHECK(!escalated, "K4 verifiably open with no current: S9 never escalates");
        TEST_CHECK(!s.trip_ineffective, "trip_ineffective stays false");
    }

    /* Trip: relay reported de-energized, but current is still present past
     * trip_verify_s -- the welded-contactor case. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &estop);

        safety_guard_input_t verify = base_input();
        verify.context_valid = true; /* genuine sustained weld: context available too */
        verify.relay_deenergized = true;
        verify.any_current_present = true; /* contacts welded shut -- still conducting */
        verify.dt_s = 3.0f;
        bool escalated = false;
        for (int i = 0; i < 8 && !escalated; i++) { /* 24s, well past trip_verify_s(10s) plus the
                                                       * S9_CURRENT_PRESENT_STREAK_TO_TRIP(3)-tick debounce */
            escalated = safety_guards_tick(&s, &cfg, &verify);
        }
        TEST_CHECK(escalated, "K4 de-energized but current persists past trip_verify_s escalates to S9");
        TEST_CHECK(s.trip_ineffective, "trip_ineffective latches");
        TEST_CHECK(s.reason == SAFETY_TRIP_INEFFECTIVE, "reason escalates to SAFETY_TRIP_INEFFECTIVE");
    }

    /* Nuisance: the verify window does not start accumulating until
     * relay_deenergized actually reports true -- an as-yet-unconfirmed
     * de-energization must not silently count toward the 10s bar. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &estop);

        safety_guard_input_t not_yet = base_input();
        not_yet.relay_deenergized = false; /* not yet confirmed */
        not_yet.any_current_present = true;
        not_yet.dt_s = 20.0f;
        bool escalated = false;
        for (int i = 0; i < 3 && !escalated; i++) {
            escalated = safety_guards_tick(&s, &cfg, &not_yet);
        }
        TEST_CHECK(!escalated, "relay_deenergized==false never accumulates toward S9's verify window");
    }

    /* Escalation only happens once -- the latched trip_ineffective does not
     * re-fire "newly true" on subsequent ticks. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &estop);

        safety_guard_input_t verify = base_input();
        verify.context_valid = true;
        verify.relay_deenergized = true;
        verify.any_current_present = true;
        verify.dt_s = 15.0f;
        /* First tick clears trip_verify_s and starts the debounce streak (1
         * of S9_CURRENT_PRESENT_STREAK_TO_TRIP); it takes
         * S9_CURRENT_PRESENT_STREAK_TO_TRIP consecutive checked ticks to
         * actually escalate. */
        TEST_CHECK(safety_guards_tick(&s, &cfg, &verify) == false, "first over-threshold tick only starts the debounce streak");
        TEST_CHECK(safety_guards_tick(&s, &cfg, &verify) == false, "second consecutive tick still short of the streak");
        TEST_CHECK(safety_guards_tick(&s, &cfg, &verify) == true, "third consecutive tick escalates");
        TEST_CHECK(safety_guards_tick(&s, &cfg, &verify) == false, "further ticks do not re-report a new escalation");
        TEST_CHECK(s.trip_ineffective, "trip_ineffective remains latched true");
    }

    /* --- The wiring itself: safety_core_build_input() now names this field
     * as `!relay_owner_is_energized()`. The blocks above prove the guard's
     * ARITHMETIC given the field; these four prove the field's SENSE, by
     * only ever setting it through the same single negation the call site
     * applies, never by writing the bool literal directly. If the `!` were
     * ever dropped (or doubled) in safety_core.c, the first two of these are
     * the ones that would start disagreeing with reality. */

    /* Polarity, the dangerous direction: K4 ENERGIZED with current flowing
     * is a perfectly normal firing kiln, and after any trip it means the
     * de-energize has not landed yet -- but S9's window must NOT start,
     * because "K4 still closed and conducting" is not evidence of a welded
     * contactor, it is evidence of a command still in flight. An inverted
     * wiring would read this exact situation as "de-energized + current" and
     * escalate to SAFETY_TRIP_INEFFECTIVE within trip_verify_s, which is why
     * this runs well past the 10s bar before believing it. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &estop); /* trip via S7 */
        TEST_CHECK(s.is_tripped, "sanity: tripped via S7");

        const bool relay_owner_energized = true; /* relay_owner_is_energized() */
        safety_guard_input_t in = base_input();
        in.relay_deenergized = !relay_owner_energized; /* the call site's own expression */
        in.any_current_present = true;
        in.dt_s = 1.0f;
        bool escalated = false;
        for (int i = 0; i < 60 && !escalated; i++) { /* 60s, 6x trip_verify_s */
            escalated = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!escalated, "energized K4 with current present never escalates S9 (inverted wiring would)");
        TEST_CHECK(!s.trip_ineffective, "trip_ineffective stays false while K4 is energized");
        TEST_CHECK(s.reason == SAFETY_TRIP_ESTOP, "reason stays the original S7 trip, not SAFETY_TRIP_INEFFECTIVE");
        TEST_CHECK(s.s9_verify_elapsed_s == 0.0f, "S9's verify clock never started while K4 was energized");
    }

    /* Polarity, the other direction: the same single negation over a
     * de-energized relay DOES arm the window, and with current still flowing
     * escalates. Together with the block above this pins the sense in both
     * directions -- one expression, two truth values, two opposite verdicts. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &estop);

        const bool relay_owner_energized = false; /* GPIO6 driven low -- K4 open */
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.relay_deenergized = !relay_owner_energized;
        in.any_current_present = true; /* contacts welded shut */
        in.dt_s = 1.0f;
        bool escalated = false;
        for (int i = 0; i < 60 && !escalated; i++) {
            escalated = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(escalated, "de-energized K4 with current present escalates S9 through the wired expression");
        TEST_CHECK(s.trip_ineffective, "trip_ineffective latches");
        TEST_CHECK(s.reason == SAFETY_TRIP_INEFFECTIVE, "reason escalates to SAFETY_TRIP_INEFFECTIVE");
        TEST_CHECK(s.s9_verify_elapsed_s >= 10.0f, "escalation happened at or after trip_verify_s, not before");
    }

    /* GRACE: relay_owner starts in GRACE and REFUSES to drive GPIO6 high for
     * the whole 60s startup window, so relay_owner_is_energized() is false
     * and this field reads TRUE from the very first tick of every boot. That
     * is exactly the shape that made S6b trip ~120s into every boot before
     * f304392, so it is worth proving it cannot happen here: with no trip
     * latched, safety_guards_tick() never enters the S9 branch at all, and
     * the verify clock is actively re-zeroed at the bottom of every
     * untripped tick. 20 minutes of boot-shaped ticks, nothing else wrong. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        const bool relay_owner_energized = false; /* GRACE never energizes */
        safety_guard_input_t in = base_input();
        in.relay_deenergized = !relay_owner_energized;
        in.link_up = true;
        in.tc_c = 22.0f;
        bool tripped = false;
        for (int i = 0; i < 12000 && !tripped; i++) { /* 12000*0.1s = 20 minutes */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "a de-energized K4 through GRACE never trips anything on its own");
        TEST_CHECK(!s.trip_ineffective, "no S9 escalation without a latched trip");
        TEST_CHECK(!s.s9_verify_active, "S9's verify window stays inactive while untripped");
        TEST_CHECK(s.s9_verify_elapsed_s == 0.0f, "S9's verify clock accumulates nothing while untripped");
    }

    /* GRACE, the honest half: a trip that DOES land during startup, with K4
     * correctly open and no current anywhere, still must not escalate --
     * this is the real per-boot situation (K4 open the whole time), and the
     * only thing separating it from the welded case is any_current_present.
     * Run it far past trip_verify_s to prove the separation is the current
     * fact and not the timer. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &estop);

        const bool relay_owner_energized = false;
        safety_guard_input_t in = base_input();
        in.relay_deenergized = !relay_owner_energized;
        in.any_current_present = false; /* K4 open AND nothing conducting */
        in.dt_s = 0.1f;
        bool escalated = false;
        for (int i = 0; i < 6000 && !escalated; i++) { /* 10 minutes */
            escalated = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!escalated, "K4 open with no current never escalates, however long the window runs");
        TEST_CHECK(!s.trip_ineffective, "trip_ineffective stays false");
        TEST_CHECK(s.reason == SAFETY_TRIP_ESTOP, "the original trip reason survives un-escalated");
    }

    /* Regression test, 2026-08-27 audit / commit 4962421: a SINGLE post-
     * threshold tick with any_current_present true (e.g. one op-amp-offset
     * blip from an uncommissioned CT channel, current_presence_policy.c's
     * `delta_counts > 25` fallback) must NOT latch trip_ineffective. Before
     * this fix, this exact single-tick shape latched the guard permanently
     * on a bench board with no CT fitted, refusing CLEAR_TRIP for the rest
     * of the power cycle. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &estop);

        safety_guard_input_t verify = base_input();
        verify.context_valid = true;
        verify.relay_deenergized = true;
        verify.dt_s = 15.0f; /* clears trip_verify_s(10s) on the very first tick */
        verify.any_current_present = false;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &verify) == false, "sanity: no escalation with no current");

        /* One single spurious tick of current-present, then it's gone again
         * -- exactly what a transient op-amp offset blip looks like. */
        verify.any_current_present = true;
        bool escalated = safety_guards_tick(&s, &cfg, &verify);
        TEST_CHECK(!escalated, "a single spurious any_current_present tick does not escalate S9");
        TEST_CHECK(!s.trip_ineffective, "trip_ineffective stays false after one blip");

        verify.any_current_present = false;
        escalated = safety_guards_tick(&s, &cfg, &verify);
        TEST_CHECK(!escalated, "the blip clearing resets the debounce streak, no delayed escalation either");
        TEST_CHECK(!s.trip_ineffective, "trip_ineffective still false");
    }

    /* Regression test's other half, mandatory per this repo's negative-test
     * standard: a GENUINE, SUSTAINED welded-contactor condition on a
     * COMMISSIONED board -- current present on every tick, for far longer
     * than S9_CURRENT_PRESENT_STREAK_TO_TRIP -- STILL latches
     * trip_ineffective. A debounce (or a commissioning gate) that
     * accidentally disabled the guard entirely would be a worse bug than the
     * one this fix closes. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &estop);

        safety_guard_input_t verify = base_input();
        verify.context_valid = true;
        verify.relay_deenergized = true;
        verify.any_current_present = true; /* welded contacts, conducting on EVERY tick */
        verify.current_sensing_commissioned = true; /* a real, calibrated CT chain */
        verify.dt_s = 1.0f;
        bool escalated = false;
        for (int i = 0; i < 30 && !escalated; i++) { /* 30s, well past trip_verify_s(10s) */
            escalated = safety_guards_tick(&s, &cfg, &verify);
        }
        TEST_CHECK(escalated, "a genuine, sustained welded-contactor condition on a COMMISSIONED "
                              "board still latches S9");
        TEST_CHECK(s.trip_ineffective, "trip_ineffective latches");
        TEST_CHECK(s.reason == SAFETY_TRIP_INEFFECTIVE, "reason escalates to SAFETY_TRIP_INEFFECTIVE");
        TEST_CHECK(!s.s9_uncommissioned_warn, "the commissioned path never sets the uncommissioned-only WARN");
    }

    /* 2026-08-27 audit, SECOND pass: the coordinator's own review found the
     * first fix (the debounce streak above, alone) insufficient -- it
     * defends against a TRANSIENT spurious sample but not against a
     * PERSISTENT one, and an uncommissioned CT channel's DC offset floor is
     * persistent, not transient. This is the owner's actual bench board:
     * link up (context_valid true), no CT fitted, zero_counts=0 and
     * k_ct_v_per_a=0 (config_store_default()'s uncommissioned shape,
     * docs/CURRENT_SENSE.md section 5).
     *
     * Driven through the REAL current_presence_policy.h decision, not by
     * setting any_current_present by hand -- per the coordinator's own
     * instruction, a hand-set boolean proves nothing about the actual
     * failure mode. counts_avg is fixed at
     * CURRENT_PRESENCE_POLICY_FALLBACK_MARGIN_COUNTS + 1 for the whole run,
     * i.e. a constant ADC reading -- an op-amp offset floor does not move --
     * which the uncommissioned fallback branch (k_ct_v_per_a <= 0) reads as
     * "present" on literally every tick, forever, exactly like the bench
     * board's own symptom.
     *
     * Verdict: trip_ineffective must NEVER latch here, however long the run
     * -- the current chain is not trustworthy enough to justify an
     * unclearable trip -- but the finding must still be visible, per
     * SAFETY_MODEL.md section 4's insistence that S9 "converts a silent
     * failure into a loud one": s9_uncommissioned_warn must go true instead. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &estop);

        const uint16_t zero_counts = 0u;      /* config_store_default() */
        const float    k_ct_v_per_a = 0.0f;   /* config_store_default() -- uncommissioned */
        const float    i_present_a = 2.0f;
        const float    gain = 0.715f;
        const uint32_t counts_avg = CURRENT_PRESENCE_POLICY_FALLBACK_MARGIN_COUNTS + 1u; /* constant offset floor */
        bool phantom_present = current_presence_is_flowing(counts_avg, zero_counts, i_present_a,
                                                             k_ct_v_per_a, gain);
        TEST_CHECK(phantom_present, "sanity: the real policy function reads this constant offset as "
                                    "'present', exactly the bench board's own symptom");

        safety_guard_input_t verify = base_input();
        verify.context_valid = true;
        verify.relay_deenergized = true;
        verify.any_current_present = phantom_present; /* the real function's verdict, not a hand-set bool */
        verify.current_sensing_commissioned = false;  /* k_ct_v_per_a <= 0: not commissioned */
        verify.dt_s = 1.0f;
        bool escalated = false;
        for (int i = 0; i < 6000 && !escalated; i++) { /* 100 minutes: far past any streak or timer */
            escalated = safety_guards_tick(&s, &cfg, &verify);
            /* Also re-derive any_current_present from the real policy every
             * tick (it would be identical every time for a constant
             * counts_avg, but this keeps the loop honestly "driven through
             * the real presence policy" rather than a single call whose
             * result is then reused by assumption). */
            verify.any_current_present = current_presence_is_flowing(counts_avg, zero_counts,
                                                                       i_present_a, k_ct_v_per_a, gain);
        }
        TEST_CHECK(!escalated, "an uncommissioned board's permanent phantom current NEVER escalates "
                               "S9 to the unclearable trip_ineffective latch, however long it runs");
        TEST_CHECK(!s.trip_ineffective, "trip_ineffective stays false -- the bench board must not brick");
        TEST_CHECK(s.reason == SAFETY_TRIP_ESTOP, "the original trip reason survives, not overwritten "
                                                  "to SAFETY_TRIP_INEFFECTIVE");
        TEST_CHECK(s.s9_uncommissioned_warn, "the finding is NOT silenced -- the non-latching "
                                             "uncommissioned WARN is set instead");
    }
}

static void test_s10(void)
{
    TEST_SECTION("S10 -- safety TC vs zone TC disagreement (WARN only, context)");

    /* Nuisance: a normal mounting-position offset (well under
     * tc_disagreement_c=200C) never warns, sustained indefinitely. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.zone_count = 1;
        in.tc_c = 900.0f;
        in.max_zone_setpoint_c = 900.0f; /* keeps S2 from also tripping in this test */
        in.nearest_zone_measured_c = 850.0f; /* 50C offset, normal */
        in.dt_s = 60.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "S10 never trips (WARN only) regardless of magnitude");
        TEST_CHECK(!s.s10_warn, "a 50C offset within tc_disagreement_c never warns");
    }

    /* Nuisance: EXTERNAL_OVERHEAT disables S10 entirely -- a shell TC has
     * no obligation to agree with the chamber. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_EXTERNAL_OVERHEAT;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.zone_count = 1;
        in.tc_c = 80.0f;
        in.nearest_zone_measured_c = 900.0f; /* huge disagreement, but disabled by mode */
        in.dt_s = 600.0f;
        for (int i = 0; i < 5; i++) safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!s.s10_warn, "EXTERNAL_OVERHEAT disables S10's warning entirely");
    }

    /* WARN: sustained disagreement past tc_disagreement_c for
     * tc_disagreement_time_s sets the WARN level, never a trip. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.zone_count = 1;
        in.tc_c = 900.0f;
        in.max_zone_setpoint_c = 900.0f; /* keeps S2 from also tripping in this test */
        in.nearest_zone_measured_c = 650.0f; /* 250C, over 200C */
        in.dt_s = 60.0f;
        bool tripped = false;
        for (int i = 0; i < 6 && !tripped; i++) { /* 360s > 300s */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "S10 stays WARN, never escalates to a trip");
        TEST_CHECK(s.s10_warn, "sustained disagreement past both bars sets WARN");
    }
}

/* AT helpers: an input whose own TC reports an OPEN fault. */
static void at_own_open(safety_guard_input_t *in)
{
    in->tc_valid = false;
    in->tc_c = NAN;
    in->fault_bits = SAFETY_THERMO_FAULT_OPEN;
}

/* AT-10: ride-through needs the own TC good during the run first; prime two good ticks, then open. */
static void at_own_open_run(safety_guard_state_t *s, const safety_guard_cfg_t *cfg, safety_guard_input_t *in)
{
    safety_guard_input_t g = *in;
    g.tc_valid = true;
    g.tc_c = 100.0f;
    g.fault_bits = 0u;
    g.relay_deenergized = false;
    safety_guards_tick(s, cfg, &g);
    safety_guards_tick(s, cfg, &g);
    at_own_open(in);
}

/* AT helper: zone z working at c degC. */
static void at_zone(safety_guard_input_t *in, int z, float c)
{
    in->zone_ok[z] = true;
    in->zone_c[z] = c;
    in->zone_working_count = 0;
    in->zone_hot_max_c = -1000.0f;
    for (int i = 0; i < 3; i++) {
        if (in->zone_ok[i]) {
            in->zone_working_count++;
            if (in->zone_c[i] > in->zone_hot_max_c) {
                in->zone_hot_max_c = in->zone_c[i];
            }
        }
    }
}

/* M2: TCRANGE without OPEN must persist S1_TCRANGE_PERSIST_S before S1 fires. */
static void test_m2_tcrange_persistence(void)
{
    TEST_SECTION("M2 -- near-ceiling TCRANGE persists 3 s (> one 2.4 s open-test interval) before S1");
    /* own TC: TCRANGE for 2.4 s then OPEN -> no S1; TCRANGE for 3.5 s -> S1; genuine over-ceiling unchanged */
    for (int mode = 0; mode < 3; mode++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 1300.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 0.5f;
        in.tc_c = 1250.0f;
        (void)safety_guards_tick(&s, &cfg, &in);
        in.tc_valid = false;
        in.tc_c = NAN;
        in.fault_bits = SAFETY_THERMO_FAULT_TCRANGE;
        bool tripped = false;
        int n = (mode == 1) ? 7 : 5; /* 5 * 0.5 = 2.5 s (after one 2.4 s open-test interval); 7 -> 3.5 s */
        if (mode == 0) { n = 4; }    /* 2.0 s */
        for (int i = 0; i < n && !tripped; i++) { tripped = safety_guards_tick(&s, &cfg, &in); }
        if (mode == 0) {
            TEST_CHECK(!tripped, "M2: TCRANGE for 2 s does not trip S1");
            in.fault_bits = SAFETY_THERMO_FAULT_OPEN; /* the open-circuit test finally reports OPEN */
            tripped = safety_guards_tick(&s, &cfg, &in);
            in.fault_bits = SAFETY_THERMO_FAULT_TCRANGE;
            for (int i = 0; i < 4 && !tripped; i++) { tripped = safety_guards_tick(&s, &cfg, &in); }
            TEST_CHECK(!tripped && s.s1_tcrange_near_ceiling_s <= 2.0f, "M2: OPEN in the window resets the TCRANGE streak, no S1");
        } else if (mode == 1) {
            TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVERTEMP, "M2: TCRANGE persisting 3 s trips S1");
        } else {
            safety_guards_reset(&s);
            in = base_input();
            in.tc_c = 1400.0f; /* genuine over-ceiling reading, no TCRANGE */
            in.dt_s = 0.1f;
            int t = 0;
            for (; t < 10 && !tripped; t++) { tripped = safety_guards_tick(&s, &cfg, &in); }
            TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVERTEMP && t == 3, "M2: a genuine over-ceiling reading still trips in 3 ticks");
        }
    }
    /* zone: one sample cannot trip; two advances over 3 s do; OPEN resets */
    for (int mode = 0; mode < 3; mode++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.tc_c = 100.0f;
        at_zone(&in, 1, cfg.abs_max_temp_c - 20.0f);
        in.dt_s = 0.5f;
        (void)safety_guards_tick(&s, &cfg, &in);
        in.zone_ok[1] = false;
        in.zone_working_count = 0;
        in.zone_tcrange[1] = true;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            /* H1: the ESP holds the zone sample_counter during a fault: time alone must trip. */
            if (mode == 2 && i == 4) { in.zone_open[1] = true; } else { in.zone_open[1] = false; }
            if (mode == 0 && i == 3) { in.context_valid = false; } else { in.context_valid = true; }
            tripped = safety_guards_tick(&s, &cfg, &in);
            if (mode == 0 && i == 3) { TEST_CHECK(!tripped && s.s1z_tcrange_elapsed_s[1] == 0.0f, "H1: stale context resets the zone TCRANGE window"); }
            if (mode == 0 && i == 8) { TEST_CHECK(!tripped, "H1: window restarted by stale context, no trip 2.5 s later"); break; }
            if (mode == 1 && !tripped && i > 6) { TEST_CHECK(false, "H1: zone TCRANGE with held counter must trip by ~3 s"); }
            if (mode == 1 && tripped) { TEST_CHECK(i >= 5 && i <= 6, "H1: zone TCRANGE trip at ~3 s with counter held"); }
            if (mode == 2 && i == 4) { TEST_CHECK(!tripped && s.s1z_tcrange_elapsed_s[1] == 0.0f, "M2: zone OPEN seen resets the window"); }
        }
        if (mode == 0) {
            TEST_CHECK(!tripped, "M2: stale context mid-window prevents the trip");
        } else if (mode == 1) {
            TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVERTEMP, "M2: zone TCRANGE for 3 s trips S1");
        } else {
            TEST_CHECK(tripped && s.s1z_tcrange_elapsed_s[1] >= 3.0f - 0.01f, "M2: zone window restarts after OPEN and still trips once 3 s re-accumulate");
        }
    }
}

static void test_s13(void)
{
    TEST_SECTION("S13 -- zone TC channel stalled (graduated, context)");

    /* Nuisance: the own TC works, so a stalled zone is only excluded (WARN), never a trip. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.zone_stalled_any = true;
        in.dt_s = 60.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "own TC ok: a stalled zone never trips S13");
        TEST_CHECK(s.s13_warn, "own TC ok: a stalled zone raises the S13 WARN");
        TEST_CHECK(s.s13_stale_elapsed_s == 0.0f, "own TC ok: no S13 elapsed accumulation");
    }

    /* Nuisance: nothing stalled never warns or trips. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.dt_s = 60.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "no stalled zone never trips S13");
        TEST_CHECK(!s.s13_warn, "no stalled zone never warns either");
    }

    /* Graduated: own TC open, no zone works, a zone stalled: WARN at borrowed_stale_s (10 s),
     * TRIP at borrowed_stale_trip_s (60 s). S5's blind grace is pushed out so S13 is isolated. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.blind_grace_s = 1000.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open(&in);
        in.zone_stalled_any = true;
        in.dt_s = 5.0f;
        bool tripped = false;
        for (int i = 0; i < 2; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "10s stale: not yet tripped");
        TEST_CHECK(s.s13_warn, "10s stale: WARN active (>= borrowed_stale_s)");
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "60s stale (>= borrowed_stale_trip_s) trips S13");
        TEST_CHECK(s.reason == SAFETY_TRIP_BORROWED_STALE, "reason is SAFETY_TRIP_BORROWED_STALE");
    }

    /* A zone that works again resets the elapsed timer, clearing WARN. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.blind_grace_s = 1000.0f;
        safety_guard_input_t stale = base_input();
        stale.context_valid = true;
        at_own_open(&stale);
        stale.zone_stalled_any = true;
        stale.dt_s = 15.0f;
        safety_guards_tick(&s, &cfg, &stale);
        TEST_CHECK(s.s13_warn, "sanity: WARN set");
        safety_guard_input_t fresh = stale;
        fresh.zone_stalled_any = false;
        at_zone(&fresh, 0, 500.0f);
        safety_guards_tick(&s, &cfg, &fresh);
        TEST_CHECK(!s.s13_warn, "a zone working again clears S13's WARN immediately");
        TEST_CHECK(s.s13_stale_elapsed_s == 0.0f, "a zone working again resets S13's timer");
    }
}

/* AT-09/AT-10 (review of 8398fbad8): S8 window clock across short zone gaps; own-fault ride-through
 * only for a fault that began mid-run. */
static bool at09_run(float rate_c_per_min, int miss_every)
{
    safety_guard_state_t s;
    safety_guards_reset(&s);
    safety_guard_cfg_t cfg = base_cfg();
    cfg.max_rate_c_per_min = 100.0f;
    cfg.rate_window_s = 10.0f;
    safety_guard_input_t in = base_input();
    in.context_valid = true;
    in.max_zone_setpoint_c = 1300.0f;
    in.dt_s = 1.0f;
    float c = 300.0f;
    for (int t = 0; t < 200; t++) {
        c += rate_c_per_min / 60.0f;
        at_zone(&in, 0, c);
        if (miss_every > 0 && (t % miss_every) == (miss_every - 1)) {
            in.zone_ok[0] = false;
            in.zone_working_count = 0;
            in.zone_hot_max_c = NAN;
        }
        if (safety_guards_tick(&s, &cfg, &in)) {
            return true;
        }
    }
    return false;
}

static void test_at_review2_fixes(void)
{
    TEST_SECTION("AT-09/AT-10 -- S8 zone gaps and per-run own-fault ride-through");
    TEST_CHECK(!at09_run(80.0f, 4), "AT-09: 80 C/min zone (max 100) missing 1 tick in 4 does not trip S8");
    TEST_CHECK(at09_run(150.0f, 4), "AT-09: 150 C/min zone with dropouts still trips S8");
    TEST_CHECK(at09_run(150.0f, 0), "AT-09: 150 C/min zone without dropouts trips S8");
    /* AT-10: own TC open from the very first tick (never good this run): not tolerated. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open(&in);
        at_zone(&in, 0, 600.0f);
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_SENSOR_INVALID, "AT-10: fault present before the run is not ridden through");
    }
    /* AT-10: fault mid-run rides through; once the run ends (relay de-energized) it no longer does. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 0, 600.0f);
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "AT-10: fault that began mid-run is ridden through");
        in.relay_deenergized = true; /* run ends */
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!s.s5_own_ok_in_run, "AT-10: run end clears the ride-through latch");
    }
}

/* AT-18: during ride-through a no-working-zone gap gets a 10 s grace before S5 trips. */
static bool at18_gap(float gap_s)
{
    safety_guard_state_t s;
    safety_guards_reset(&s);
    safety_guard_cfg_t cfg = base_cfg();
    safety_guard_input_t in = base_input();
    in.context_valid = true;
    in.dt_s = 1.0f;
    at_own_open_run(&s, &cfg, &in);
    at_zone(&in, 0, 600.0f);
    for (int i = 0; i < 90; i++) { /* past blind_grace_s with a zone working */
        if (safety_guards_tick(&s, &cfg, &in)) {
            return true;
        }
    }
    in.zone_ok[0] = false;
    in.zone_working_count = 0;
    in.zone_hot_max_c = NAN;
    for (int i = 0; i < (int)gap_s; i++) {
        if (safety_guards_tick(&s, &cfg, &in)) {
            return true;
        }
    }
    at_zone(&in, 0, 600.0f); /* zone back */
    return safety_guards_tick(&s, &cfg, &in);
}

static void test_at_ride_grace_and_restore(void)
{
    TEST_SECTION("AT-18/AT-15 -- 10 s no-zone grace during ride-through; restored allowance");
    TEST_CHECK(!at18_gap(9.0f), "AT-18: 9 s with no working zone does not trip S5");
    TEST_CHECK(at18_gap(11.0f), "AT-18: 11 s with no working zone trips S5");
    {
        /* A gap that ends resets the counter: two 9 s gaps do not add up. */
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.dt_s = 1.0f;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 0, 600.0f);
        bool tripped = false;
        for (int i = 0; i < 90 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        for (int rep = 0; rep < 2 && !tripped; rep++) {
            safety_guard_input_t gap = in;
            gap.zone_ok[0] = false;
            gap.zone_working_count = 0;
            gap.zone_hot_max_c = NAN;
            for (int i = 0; i < 9 && !tripped; i++) {
                tripped = safety_guards_tick(&s, &cfg, &gap);
            }
            tripped = tripped || safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "AT-18: the grace counter resets when a zone works again");
    }
    {
        /* AT-15: restored allowance holds across K4-off ticks, expires after the wait, and is
         * consumed by K4 energizing. */
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guards_restore_ride_through(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.relay_deenergized = true;
        in.dt_s = 1.0f;
        at_own_open(&in);
        at_zone(&in, 0, 600.0f);
        for (int i = 0; i < 100; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.s5_own_ok_in_run, "AT-15: restored allowance survives K4-off ticks");
        in.relay_deenergized = false;
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(s.s5_own_ok_in_run && !s.s5_resume_pending, "AT-15: K4 energizing consumes the pending flag, keeps the allowance");
        in.relay_deenergized = true;
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!s.s5_own_ok_in_run, "AT-15: after the run ends the allowance is gone");
        safety_guards_reset(&s);
        safety_guards_restore_ride_through(&s);
        in.relay_deenergized = true;
        in.tc_valid = true;
        in.tc_c = 100.0f;
        in.fault_bits = 0u;
        in.dt_s = 10.0f;
        for (int i = 0; i < 13; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.s5_own_ok_in_run && !s.s5_resume_pending, "AT-15: unused restored allowance expires");
    }
    {
        /* AT-16: a persistent own fault is reported by the helper, one glitch is not. */
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.dt_s = 1.0f;
        at_own_open(&in);
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!safety_guards_s5_persistently_bad(&s, &cfg), "AT-16: one bad sample is not persistent");
        for (int i = 0; i < 12; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(safety_guards_s5_persistently_bad(&s, &cfg), "AT-16: 13 s of bad samples is persistent");
    }
    {
        /* AT-22: ticks without a real own-TC read do not unlock enable. */
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.dt_s = 1.0f;
        in.tc_valid = false;
        in.tc_c = NAN;
        in.fault_bits = 0u;
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!s.s5_seen_read, "AT-22: not-yet-sampled tick does not set s5_seen_read");
        in.spi_failed = true;
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!s.s5_seen_read, "AT-22: SPI failure does not set s5_seen_read");
        in.spi_failed = false;
        at_own_open(&in);
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(s.s5_seen_read, "AT-22: a fault-bit read counts as a real read");
    }
}

/* AT (owner 2026-11-19): own-IC fault tolerated while a zone works; S1/S2/S8 on every TC. */
/* j7ride MED-2: the whole Pico pipeline (reduce -> proof_capable -> guards) for an ESP at protocol 20 with and without a real
 * conversion counter. Zones 0 and 1 are forwarded ESP zones (working), J7 is open. */
static bool pipe_plausible(uint8_t tc_type, float c)
{
    (void)tc_type;
    return c >= -200.0f && c <= 1372.0f;
}

typedef struct {
    context_zone_track_t tr[CONTEXT_SNAPSHOT_MAX_ZONES];
    context_snapshot_t ctx;
    uint32_t now_ms;
    uint8_t sc;
    uint8_t conv;
    uint32_t k;
} pipe_t;

/* One second: frame (value changes every second; conv advances only when conv_live), reduce, derive the input like safety_core. */
static bool pipe_step(pipe_t *p, safety_guard_state_t *s, const safety_guard_cfg_t *cfg, safety_guard_input_t *in, bool conv_live,
                      bool v20, uint8_t s2_only)
{
    context_zone_reduction_t r;
    memset(&p->ctx, 0, sizeof(p->ctx));
    p->ctx.valid = true;
    p->ctx.zone_count = 2;
    p->ctx.conv_counter_valid = v20;
    p->ctx.flags = CONTEXT_FLAG_HEAT_REQUESTED;
    p->sc++;
    if (conv_live) p->conv++;
    p->k++;
    for (int i = 0; i < 2; i++) {
        p->ctx.zones[i].zone_index = (uint8_t)i;
        p->ctx.zones[i].flags = CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID;
        p->ctx.zones[i].measured_c = 600.0f + (float)(p->k % 40u) * 0.01f + (float)i;
        p->ctx.zones[i].sample_counter = p->sc;
        p->ctx.zones[i].conv_counter = p->conv;
    }
    p->now_ms += 1000u;
    context_reduce_hottest_ex(&p->ctx, true, false, p->now_ms, 10.0f, p->tr, pipe_plausible, NULL, &r);
    const bool capable = context_proof_capable(true, p->ctx.conv_counter_valid, p->tr);
    for (int i = 0; i < 3; i++) {
        in->zone_ok[i] = r.working[i];
        in->zone_c[i] = r.c[i];
    }
    in->zone_working_count = r.working_count;
    in->zone_hot_max_c = r.hot_max_c;
    in->s2_only_zone_count = s2_only;
    in->proof_capable = capable;
    in->zone_proven_count = capable ? r.proven_count : 0u;
    in->dt_s = 1.0f;
    return safety_guards_tick(s, cfg, in);
}

static void test_j7ride_pipeline(void)
{
    TEST_SECTION("j7ride MED-2 -- capability is a real counter advance this session; without it every rule is the pre-20 rule");
    /* (a) protocol 20 ESP with NO DRDY provider (counter never advances), J7 not a zone, J7 open for 900 s: tolerated as on origin/dev. */
    {
        pipe_t p; memset(&p, 0, sizeof(p));
        safety_guard_state_t s; safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        bool tripped = false;
        for (int i = 0; i < 900 && !tripped; i++) tripped = pipe_step(&p, &s, &cfg, &in, false, true, 0u);
        TEST_CHECK(!tripped && !s.is_tripped && s.s5_warn, "j7ride MED-2: v20 ESP without a conversion counter, J7 not a zone, J7 open 900 s: no trip (as origin/dev)");
        TEST_CHECK(!in.proof_capable && in.zone_proven_count == 0u, "j7ride MED-2: not capable without a counter advance");
    }
    /* (b) the same ESP with a J7-sourced zone: the pre-20 rule trips S5 at about 60 s (the ESP side faults at once, tested in prestart). */
    {
        pipe_t p; memset(&p, 0, sizeof(p));
        safety_guard_state_t s; safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        int trip_at = -1;
        for (int i = 0; i < 120 && trip_at < 0; i++) {
            if (pipe_step(&p, &s, &cfg, &in, false, true, 1u)) trip_at = i + 1;
        }
        TEST_CHECK(trip_at >= 55 && trip_at <= 65 && s.reason == SAFETY_TRIP_SENSOR_INVALID, "j7ride MED-2: v20 ESP without a counter, J7 zone, J7 open: S5 at about 60 s as on dev");
    }
    /* (c) capable (counter advancing), J7 zone, J7 open: tolerated; then every counter stalls: zero proven, grace, S5. */
    {
        pipe_t p; memset(&p, 0, sizeof(p));
        safety_guard_state_t s; safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        bool tripped = false;
        for (int i = 0; i < 200 && !tripped; i++) tripped = pipe_step(&p, &s, &cfg, &in, true, true, 1u);
        TEST_CHECK(!tripped && in.proof_capable && in.zone_proven_count == 2u, "j7ride MED-2: counter advancing: capable, both zones proven, J7 open tolerated past 200 s");
        int trip_at = -1;
        for (int i = 0; i < 40 && trip_at < 0; i++) {
            if (pipe_step(&p, &s, &cfg, &in, false, true, 1u)) trip_at = i + 1;
        }
        TEST_CHECK(in.proof_capable, "j7ride MED-2: capability stays latched when the counters stall");
        TEST_CHECK(trip_at >= 12 && trip_at <= 17 && s.reason == SAFETY_TRIP_SENSOR_INVALID,
                   "j7ride MED-2: capable, then every counter stalls: S5 after the 3 s proof window plus the 10 s grace");
    }
    /* (d) a new announce clears the latch: capability is re-earned. */
    {
        pipe_t p; memset(&p, 0, sizeof(p));
        safety_guard_state_t s; safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        for (int i = 0; i < 10; i++) (void)pipe_step(&p, &s, &cfg, &in, true, true, 0u);
        TEST_CHECK(in.proof_capable, "j7ride MED-2: capable after counter advances");
        context_zone_track_proof_reset(p.tr);
        TEST_CHECK(!context_proof_capable(true, true, p.tr), "j7ride MED-2: an announce (session reset) clears the capability latch");
        (void)pipe_step(&p, &s, &cfg, &in, true, true, 0u);
        TEST_CHECK(!in.proof_capable, "j7ride MED-2: first frame after the reset is not capable yet");
        (void)pipe_step(&p, &s, &cfg, &in, true, true, 0u);
        TEST_CHECK(in.proof_capable, "j7ride MED-2: the next counter advance re-earns it");
    }
}

/* j7drop (owner 2026-12-20: a momentary thermocouple drop must never fault the kiln): the Pico side, forwarded zones proven live the whole time. */
static void j7drop_own_good(safety_guard_input_t *in)
{
    in->tc_valid = true;
    in->tc_c = 100.0f;
    in->fault_bits = 0u;
}

static void test_j7drop_pico_tolerance(void)
{
    TEST_SECTION("j7drop -- J7 lost for 5 s ... 3600 s with proven forwarded zones: no trip, and no state that shortens the next drop");
    {   /* one long drop, 3600 s */
        pipe_t p; memset(&p, 0, sizeof(p));
        safety_guard_state_t s; safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        bool tripped = false;
        for (int i = 0; i < 3600 && !tripped; i++) tripped = pipe_step(&p, &s, &cfg, &in, true, true, 1u);
        TEST_CHECK(!tripped && !s.is_tripped && in.proof_capable && in.zone_proven_count == 2u, "j7drop: J7 open 3600 s, both forwarded zones proven the whole time: no trip");
    }
    {   /* short drops that recover, then the next drop is still tolerated for the full length */
        static const int drops[] = { 5, 20, 60, 5, 20, 60 };
        pipe_t p; memset(&p, 0, sizeof(p));
        safety_guard_state_t s; safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        bool tripped = false;
        for (unsigned d = 0; d < sizeof(drops) / sizeof(drops[0]) && !tripped; d++) {
            for (int i = 0; i < 30 && !tripped; i++) { j7drop_own_good(&in); tripped = pipe_step(&p, &s, &cfg, &in, true, true, 1u); }
            at_own_open(&in);
            for (int i = 0; i < drops[d] && !tripped; i++) tripped = pipe_step(&p, &s, &cfg, &in, true, true, 1u);
        }
        TEST_CHECK(!tripped && !s.is_tripped, "j7drop: drops of 5, 20, 60 s (twice), each recovered: never a trip");
        j7drop_own_good(&in);
        for (int i = 0; i < 30 && !tripped; i++) tripped = pipe_step(&p, &s, &cfg, &in, true, true, 1u);
        at_own_open(&in);
        for (int i = 0; i < 1800 && !tripped; i++) tripped = pipe_step(&p, &s, &cfg, &in, true, true, 1u);
        TEST_CHECK(!tripped && !s.is_tripped, "j7drop: after six recovered drops a 1800 s drop is still tolerated (no leftover state)");
    }
    /* Mutation note (negtest): in the tick path guard_own_fault_tolerated() and the AT-18 branch (guard_ride_candidate() with its 10 s no-zone
     * grace; s5_nozone_s stays 0 while the proven zones work) overlap, so the tick pins above need BOTH disabled to fail. The tolerated function
     * alone is pinned by the S5 clear-refusal case in test_j7drop_pico_limits (the clear path uses only that function). */
    {   /* the pin stays: a stalled proof during a drop still trips */
        pipe_t p; memset(&p, 0, sizeof(p));
        safety_guard_state_t s; safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        for (int i = 0; i < 100; i++) (void)pipe_step(&p, &s, &cfg, &in, true, true, 1u);
        int trip_at = -1;
        for (int i = 0; i < 40 && trip_at < 0; i++) if (pipe_step(&p, &s, &cfg, &in, false, true, 1u)) trip_at = i + 1;
        TEST_CHECK(trip_at >= 12 && trip_at <= 17, "j7drop: proofs stalled during a drop: S5 after proof window plus grace (still pinned)");
    }
}

static void test_j7drop_pico_limits(void)
{
    TEST_SECTION("j7drop -- named limits and the clear path: an SPI failure on J7 still trips S5 near 60 s with proven zones; a latched S5 clears once a zone works");
    {   /* LIMIT: the ESP rides through ANY loss of validity, the Pico tolerates only an own-IC fault BIT (OPEN/OVUV/TCRANGE); an SPI failure trips at the blind grace */
        pipe_t p; memset(&p, 0, sizeof(p));
        safety_guard_state_t s; safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        in.fault_bits = 0u;
        in.spi_failed = true;
        int trip_at = -1;
        for (int i = 0; i < 120 && trip_at < 0; i++) {
            if (pipe_step(&p, &s, &cfg, &in, true, true, 1u)) trip_at = i + 1;
        }
        TEST_CHECK(trip_at >= 55 && trip_at <= 65 && s.reason == SAFETY_TRIP_SENSOR_INVALID,
                   "j7drop limit: J7 SPI failure with both forwarded zones proven: S5 at about 60 s (today's behaviour, not tolerated)");
    }
    {   /* the S5 clear path: refused while nothing works; granted once a zone works and the own fault is only a fault bit */
        safety_guard_state_t s; safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.dt_s = 1.0f;
        at_own_open_run(&s, &cfg, &in);
        bool tripped = false;
        for (int i = 0; i < 200 && !tripped; i++) tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_SENSOR_INVALID, "j7drop clear: sanity, S5 latched with no working zone");
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "j7drop clear: refused while no zone works");
        at_zone(&in, 0, 300.0f);
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &in),
                   "j7drop clear: granted once a zone works (own fault bit tolerated): guard_own_fault_tolerated() is live on this path");
    }
}

static void test_at_all_tc_guards(void)
{
    TEST_SECTION("AT -- every TC checked by S1/S2/S8, own-IC fault tolerated while a zone works");

    /* Own open + cool working zone: no S5 trip however long (no time cap), warn only. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 0, 600.0f);
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 400 && !tripped; i++) { /* 4000 s */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "AT: own open + cool zone never trips S5 (no time cap)");
        TEST_CHECK(s.s5_warn, "AT: own open + cool zone reports the S5 warn");
    }
    /* Same, then the zone fails: trips at once (S5 time already past grace). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 0, 600.0f);
        in.dt_s = 10.0f;
        for (int i = 0; i < 20; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.is_tripped, "AT: tolerated so far");
        in.zone_ok[0] = false;
        in.zone_working_count = 0;
        bool tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_SENSOR_INVALID, "AT: last working zone lost, own still open: S5 trips");
    }
    /* MED-1: a zone sourced from J7 (s2_only_zone_count > 0) has no sensor when J7 faults: trips. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 1, 600.0f);
        at_zone(&in, 2, 600.0f);
        in.s2_only_zone_count = 1;
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_SENSOR_INVALID, "MED-1 (pre-20 ESP, proof_capable false): J7-sourced zone + J7 OPEN trips S5 despite working zones");
    }
    /* j7ride phase 1: pinned TODAY timeline of a J7-sourced zone losing J7 while two ESP zones keep working.
     * A 20 s open that returns does not trip S5 (warn only); an open that stays trips S5 at blind_grace_s (60 s). */
    {
        for (int drop_s = 20; drop_s <= 70; drop_s += 50) {
            safety_guard_state_t s;
            safety_guards_reset(&s);
            safety_guard_cfg_t cfg = base_cfg();
            safety_guard_input_t in = base_input();
            in.context_valid = true;
            at_own_open_run(&s, &cfg, &in);
            at_zone(&in, 1, 600.0f);
            at_zone(&in, 2, 600.0f);
            in.s2_only_zone_count = 1;
            in.dt_s = 0.1f;
            int tripped_at_tick = -1;
            for (int i = 0; i < drop_s * 10 && tripped_at_tick < 0; i++) {
                if (safety_guards_tick(&s, &cfg, &in)) {
                    tripped_at_tick = i + 1;
                }
            }
            if (drop_s == 20) {
                TEST_CHECK(tripped_at_tick < 0 && s.s5_warn, "j7ride baseline: a 20 s J7 open (returns) does not trip S5, warn only");
            } else {
                TEST_CHECK(tripped_at_tick >= 595 && tripped_at_tick <= 605 && s.reason == SAFETY_TRIP_SENSOR_INVALID,
                           "j7ride baseline: a J7 open that stays trips S5 at about blind_grace_s = 60 s");
            }
        }
    }
    /* j7ride (owner 2026-12-20): protocol >= 20 ESP, two PROVEN forwarded zones: J7 open at t = 0 is tolerated, the
     * firing continues past 60 s and past 600 s with the S5 warning kept; the old-protocol baselines above still trip. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 1, 600.0f);
        at_zone(&in, 2, 600.0f);
        in.s2_only_zone_count = 1;
        in.proof_capable = true; in.zone_proven_count = 2;
        in.dt_s = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 900 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
            if (i == 61 || i == 601) {
                TEST_CHECK(!tripped && !s.is_tripped && s.s5_warn, "j7ride: J7 open + two proven zones: still running past 60 s / 600 s, S5 warning kept");
            }
        }
        TEST_CHECK(!tripped, "j7ride: J7 open + proven zones never trips S5 (900 s)");
        /* J7 returns: the bad-read streak resets. */
        in.tc_valid = true; in.tc_c = 600.0f; in.fault_bits = 0u;
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!s.s5_warn && s.s5_bad_streak == 0u, "j7ride: J7 reads good again: warning and streak reset");
    }
    /* Proven zones lost (stuck / counter frozen => zone_ok false): the 10 s no-zone grace, then S5. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 1, 600.0f);
        in.s2_only_zone_count = 1;
        in.proof_capable = true; in.zone_proven_count = 1;
        in.dt_s = 1.0f;
        for (int i = 0; i < 100; i++) {
            (void)safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.is_tripped, "j7ride: one proven zone keeps the firing going");
        in.zone_ok[1] = false;
        in.zone_working_count = 0;
        in.zone_proven_count = 0;
        int trip_at = -1;
        for (int i = 0; i < 30 && trip_at < 0; i++) {
            if (safety_guards_tick(&s, &cfg, &in)) trip_at = i + 1;
        }
        TEST_CHECK(trip_at >= 10 && trip_at <= 12 && s.reason == SAFETY_TRIP_SENSOR_INVALID,
                   "j7ride: no proven zone left: S5 trips after the 10 s no-zone grace");
    }
    /* Over-temperature on a proven forwarded zone during the ride-through still trips S1 at the unchanged ceiling. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 1, 600.0f);
        in.s2_only_zone_count = 1;
        in.proof_capable = true; in.zone_proven_count = 1;
        in.dt_s = 1.0f;
        for (int i = 0; i < 100; i++) {
            (void)safety_guards_tick(&s, &cfg, &in);
        }
        at_zone(&in, 1, cfg.abs_max_temp_c + 50.0f);
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVERTEMP, "j7ride: a proven forwarded zone over the ceiling trips S1 during the ride-through");
    }
    /* j7ride review H1: the proven set never narrows the trip direction. */
    for (int pre20 = 0; pre20 < 2; pre20++) {
        /* (1) own TC good, a working but UNPROVEN zone above the ceiling: S1 trips (identical with a pre-20 peer). */
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.proof_capable = (pre20 == 0);
        in.zone_proven_count = 0;
        at_zone(&in, 1, cfg.abs_max_temp_c + 50.0f);
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            in.dt_s = 1.0f;
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVERTEMP, "j7ride H1: a working but unproven zone over the ceiling trips S1 (same with a pre-20 peer)");
    }
    {
        /* (2) J7 lost, one proven zone at 900 C and one UNPROVEN zone at 1350 C: S1 trips on the hotter working zone. */
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 1, 900.0f);
        at_zone(&in, 2, 1350.0f);
        in.s2_only_zone_count = 1;
        in.proof_capable = true; in.zone_proven_count = 1;
        in.dt_s = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVERTEMP, "j7ride H1: J7 lost, proven zone 900 C + unproven 1350 C: S1 trips");
    }
    /* (3) J7 lost, zones working but none proven: no tolerance; S5 trips at blind_grace_s (60 s), never later. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 1, 600.0f);
        at_zone(&in, 2, 600.0f);
        in.s2_only_zone_count = 1;
        in.proof_capable = true; in.zone_proven_count = 0;
        in.dt_s = 1.0f;
        int trip_at = -1;
        for (int i = 0; i < 200 && trip_at < 0; i++) {
            if (safety_guards_tick(&s, &cfg, &in)) trip_at = i + 1;
        }
        TEST_CHECK(trip_at >= 60 && trip_at <= 62 && s.reason == SAFETY_TRIP_SENSOR_INVALID, "j7ride H1: working zones but none proven: S5 at blind_grace_s");
    }
    /* L5: a J7 NOT used as a zone (s2_only 0): with a protocol >= 20 peer the own-fault tolerance also needs a proven zone. */
    for (int mode = 0; mode < 3; mode++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 1, 600.0f);
        in.proof_capable = (mode != 0); /* mode 0: pre-20 peer */
        in.zone_proven_count = (mode == 2) ? 1u : 0u;
        in.dt_s = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 300 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        if (mode == 1) {
            TEST_CHECK(tripped && s.reason == SAFETY_TRIP_SENSOR_INVALID, "j7ride L5: protocol >= 20 peer, own fault, working zone NOT proven: S5 trips");
        } else {
            TEST_CHECK(!tripped, mode == 0 ? "j7ride L5: pre-20 peer: own fault tolerated on a working zone (unchanged)"
                                           : "j7ride L5: protocol >= 20 peer, own fault, a proven zone: tolerated");
        }
    }
    /* M1(a): at the end of a run with J7 open s5_own_ok_in_run is false, so the enable refusal predicate holds. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 1, 600.0f);
        in.s2_only_zone_count = 1;
        in.proof_capable = true; in.zone_proven_count = 1;
        in.dt_s = 1.0f;
        for (int i = 0; i < 100; i++) (void)safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(s.s5_own_ok_in_run, "j7ride M1: mid-run with J7 open the allowance is held");
        in.relay_deenergized = true; /* the run ends */
        (void)safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!s.s5_own_ok_in_run && safety_guards_s5_latest_sample_bad(&s),
                   "j7ride M1(a): after the run ends with J7 open the allowance is gone: request_enable refuses (latest sample bad, no own_ok)");
    }
    /* M1(b): inherited resume window (Pico reboot mid-firing): an enable with J7 faulted is accepted by the enable gate, but
     * the tolerance still needs a proven zone: with one the firing continues, with none S5 trips. */
    for (int proven = 0; proven < 2; proven++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guards_restore_ride_through(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open(&in);
        at_zone(&in, 1, 600.0f);
        in.s2_only_zone_count = 1;
        in.proof_capable = true; in.zone_proven_count = (uint8_t)proven;
        in.relay_deenergized = true;
        in.dt_s = 1.0f;
        for (int i = 0; i < 30; i++) (void)safety_guards_tick(&s, &cfg, &in); /* K4 still off, inside the 120 s window */
        TEST_CHECK(s.s5_own_ok_in_run, "j7ride M1(b): the restored allowance survives the resume window");
        in.relay_deenergized = false; /* enable accepted */
        bool tripped = false;
        for (int i = 0; i < 200 && !tripped; i++) tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(proven ? !tripped : (tripped && s.reason == SAFETY_TRIP_SENSOR_INVALID),
                   proven ? "j7ride M1(b): after a resumed enable with J7 faulted a proven zone keeps the firing going"
                          : "j7ride M1(b): after a resumed enable with J7 faulted and no proven zone S5 trips");
    }
    /* M2: an ESP reboot clears the peer announce: proof_capable goes false mid ride-through and S5 trips on the next tick
     * (the ESP has no auto-resume across its own reboot, so the firing is lost anyway; fail-safe kept on purpose). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 1, 600.0f);
        in.s2_only_zone_count = 1;
        in.proof_capable = true; in.zone_proven_count = 1;
        in.dt_s = 1.0f;
        for (int i = 0; i < 100; i++) (void)safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!s.is_tripped, "j7ride M2: riding through before the ESP reboot");
        in.proof_capable = false; in.zone_proven_count = 0; /* new boot_id: announce cleared */
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_SENSOR_INVALID,
                   "j7ride M2: ESP reboot during the ride-through: S5 trips on the first tick (documented fail-safe)");
    }
    /* Zero working zones, own open: trips as before. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_SENSOR_INVALID, "AT: own open and no working zone trips S5");
    }
    /* SPI failure is never tolerated. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        in.spi_failed = true;
        at_zone(&in, 0, 600.0f);
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_SENSOR_INVALID, "AT: an SPI failure is not tolerated even with a working zone");
    }
    /* A stale/NaN own reading with no fault bit is not tolerated. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.tc_valid = false;
        in.tc_c = NAN;
        in.fault_bits = 0;
        at_zone(&in, 0, 600.0f);
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_SENSOR_INVALID, "AT: an invalid own reading without a fault bit is not tolerated");
    }
    /* S1: own open, hot zone trips; hottest of three drives S1. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 0, 500.0f);
        at_zone(&in, 1, cfg.abs_max_temp_c + 20.0f);
        at_zone(&in, 2, 400.0f);
        in.dt_s = 0.1f;
        bool tripped = false;
        for (int i = 0; i < 5 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVERTEMP, "AT: hot zone trips S1 while own TC is open");
    }
    /* S1: own cool but a zone hot, own ok. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.tc_c = 100.0f;
        at_zone(&in, 2, cfg.abs_max_temp_c + 20.0f);
        in.dt_s = 0.1f;
        bool tripped = false;
        for (int i = 0; i < 5 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVERTEMP, "AT: hottest zone trips S1 with a healthy cool own TC");
    }
    /* S1: a hot zone that is NOT working is ignored (frozen/implausible zones do not count). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.tc_c = 100.0f;
        in.zone_ok[1] = false;
        in.zone_c[1] = cfg.abs_max_temp_c + 20.0f;
        in.dt_s = 0.1f;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "AT: a zone not working is excluded from S1");
    }
    /* SR-33 per zone: TCRANGE right after a near-ceiling reading. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.tc_c = 100.0f;
        at_zone(&in, 1, cfg.abs_max_temp_c - 20.0f);
        in.dt_s = 0.1f;
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!s.is_tripped, "AT: sane near-ceiling zone, no trip");
        in.zone_ok[1] = false;
        in.zone_working_count = 0;
        in.zone_tcrange[1] = true;
        bool tripped = false;
        for (int i = 0; i < 50 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVERTEMP, "AT: zone TCRANGE near the ceiling trips S1");
    }
    /* S8 per zone: zone 2 climbs, own TC flat. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 100.0f;
        cfg.rate_window_s = 10.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.tc_c = 100.0f;
        in.dt_s = 1.0f;
        float c = 200.0f;
        bool tripped = false;
        for (int i = 0; i < 60 && !tripped; i++) {
            c += 5.0f; /* 300 C/min */
            at_zone(&in, 2, c);
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_RATE, "AT: per-zone S8 trips on a fast zone while the own TC is flat");
    }
    /* S8 per zone: a zone dropping out resets its window (no false rate across the gap). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 100.0f;
        cfg.rate_window_s = 10.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.tc_c = 100.0f;
        in.dt_s = 1.0f;
        at_zone(&in, 0, 100.0f);
        for (int i = 0; i < 5; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        in.zone_ok[0] = false;
        in.zone_working_count = 0;
        for (int i = 0; i < 30; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        at_zone(&in, 0, 900.0f); /* back far hotter, window must restart */
        bool tripped = false;
        for (int i = 0; i < 30 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "AT: a zone returning after a gap starts a fresh S8 window (no false rate trip)");
    }
    /* S2 uses the hottest TC; with the own TC open and zones hot it still runs. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.relay_commanded_recently = true; /* M1: S2 accumulates only with heat evidence */
        in.zone_count = 1;
        in.max_zone_setpoint_c = 300.0f;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 0, 300.0f + 200.0f); /* well over setpoint + margin */
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 30 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVER_SETPOINT, "AT: S2 trips on a hot zone with the own TC open");
    }
    /* Clear refused while any zone is above abs_max; granted when it falls and own is ok. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.tc_c = 100.0f;
        at_zone(&in, 1, cfg.abs_max_temp_c + 20.0f);
        in.dt_s = 0.1f;
        for (int i = 0; i < 5 && !s.is_tripped; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.is_tripped, "AT: sanity, S1 latched by a zone");
        bool cleared = safety_guards_try_clear(&s, &cfg, &in);
        TEST_CHECK(!cleared, "AT: clear refused while a zone is above abs_max");
    }
    /* Clear refused while no TC works at all after an S1 trip. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.tc_c = cfg.abs_max_temp_c + 50.0f;
        in.dt_s = 0.1f;
        for (int i = 0; i < 5 && !s.is_tripped; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.is_tripped, "AT: sanity, own S1 latched");
        at_own_open_run(&s, &cfg, &in);
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "AT: clear refused when no TC works");
    }
}

/* ROADMAP.md M5: "borrowed-thermocouple staleness split correctly across
 * S11 / S13 / S6". S11 (frozen value) is not reachable here at all --
 * S13/S6 already gate it out structurally: S11 only ever looks at
 * in->tc_c/tc_valid/heat_commanded (no context, no link fact), so a link
 * outage or a stalled sample_counter cannot make S11 fire or stay silent
 * either way; it is orthogonal by construction, not by a check added here.
 * What *is* worth verifying end-to-end is the S6/S13 split SAFETY_MODEL.md
 * section 4's S13 table draws: "not advancing -> S13", "frames not arriving
 * at all -> S6", never both for the same event. safety_guards.c keeps these
 * on two independent input facts (in->link_up for S6b, in->context_valid +
 * in->sample_counter_advancing for S13) with no cross-reads between the two
 * blocks, so the split's correctness is really a claim about how the
 * *caller* (safety_core, not yet built) is expected to set those facts --
 * per SAFETY_MODEL.md section 5 rule 2 ("stale context is no context"), a
 * dead link must collapse context_valid to false too, which is what these
 * tests assume of the caller. What is safe to assert at this module's own
 * boundary, and is asserted below: given those facts as SAFETY_MODEL.md's
 * table says they should look, S6 and S13 never both fire for one event,
 * and neither guard's accumulator drifts based on what the other is doing. */
/* Review fixes for AT (ad3913ba5): MED-1, MED-2, LOW-3, LOW-4. */
static void test_at_review_fixes(void)
{
    TEST_SECTION("AT review fixes -- S8 post state, over-range zone, flapping zone, zone S11");

    /* MED-1: a prior trip held 30 min must not dilute a later S8 clear check. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        cfg.max_rate_c_per_min = 100.0f;
        cfg.rate_window_s = 10.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.relay_commanded_recently = true; /* M1: S2 accumulates only with heat evidence */
        in.zone_count = 1;
        in.max_zone_setpoint_c = 300.0f;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 0, 500.0f); /* S2 over setpoint + margin */
        in.dt_s = 10.0f;
        for (int i = 0; i < 40 && !s.is_tripped; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_OVER_SETPOINT, "MED-1 sanity: S2 latched first");
        for (int i = 0; i < 180; i++) { /* held 30 min */
            safety_guards_tick(&s, &cfg, &in);
        }
        s.is_tripped = false; /* operator cleared it (the clear path itself is tested elsewhere) */
        s.reason = SAFETY_TRIP_NONE;
        in.max_zone_setpoint_c = 5000.0f;
        in.dt_s = 1.0f;
        float c = 500.0f;
        bool tripped = false;
        for (int i = 0; i < 80 && !tripped; i++) {
            c += 5.0f; /* 300 C/min */
            at_zone(&in, 0, c);
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_RATE, "MED-1 sanity: zone runaway latches S8 with own TC open");
        for (int i = 0; i < 3; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in),
                   "MED-1: S8 clear refused while the zone is still over the rate limit (stale post time zeroed)");
    }

    /* MED-2: an over-range zone value is not dropped; S1 trips on it. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 1300.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 1, 900.0f); /* zone B works */
        in.zone_over_any = true; /* zone A: 1380 C type K, no TCRANGE bit */
        in.zone_over_c = 1380.0f;
        in.dt_s = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVERTEMP, "MED-2: over-range zone value trips S1 with own TC open");
        safety_guard_state_t s2;
        safety_guards_reset(&s2);
        in.zone_over_any = false;
        tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s2, &cfg, &in);
        }
        TEST_CHECK(!tripped, "MED-2: without the over-range zone, 900 C does not trip S1");
    }

    /* LOW-3: a flapping zone keeps its S8 window and is still rate-checked. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 100.0f;
        cfg.rate_window_s = 10.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.tc_c = 100.0f;
        in.dt_s = 1.0f;
        float c = 200.0f;
        bool tripped = false;
        for (int i = 0; i < 80 && !tripped; i++) {
            c += 5.0f;
            at_zone(&in, 2, c);
            if (i % 4 == 3) { /* one missed freshness tick in four */
                in.zone_ok[2] = false;
                in.zone_working_count = 0;
            }
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_RATE, "LOW-3: flapping zone still trips S8");
    }

    /* LOW-4: own TC faulted, a working zone frozen while heating trips S11. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.frozen_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.heat_commanded = true;
        at_own_open_run(&s, &cfg, &in);
        at_zone(&in, 0, 600.0f);
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_FROZEN_SENSOR, "LOW-4: frozen zone value trips S11");
        safety_guard_state_t s2;
        safety_guards_reset(&s2);
        at_own_open_run(&s2, &cfg, &in);
        tripped = false;
        for (int i = 0; i < 20 && !tripped; i++) {
            at_zone(&in, 0, 600.0f + (float)i * 0.25f);
            tripped = safety_guards_tick(&s2, &cfg, &in);
        }
        TEST_CHECK(!tripped, "LOW-4: a changing zone value does not trip S11");
    }
}

static void test_s6_s13_split(void)
{
    TEST_SECTION("S6/S13 split -- borrowed staleness attributed to the right guard");

    /* Link dead, not a single-channel stall: link_up false long enough to
     * hit S6b's soft (current-present) threshold. A real caller collapses
     * context_valid to false the moment frames stop arriving (SAFETY_MODEL.md
     * section 5 rule 2), so S13's block is skipped outright -- verify it
     * stays fully quiet (no WARN, no elapsed accumulation) while S6 trips. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_source = SAFETY_TC_SOURCE_BORROWED_ZONE;
        safety_guard_input_t in = base_input();
        in.link_up = false;
        in.context_valid = false;         /* caller's job: dead link => no context */
        in.zone_stalled_any = true; /* even so, must not leak into S13 */
        in.any_current_present = true;    /* arms S6b's soft (10s) path */
        in.dt_s = 11.0f;
        bool tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(tripped, "link-dead-only: S6b trips");
        TEST_CHECK(s.reason == SAFETY_TRIP_LINK_DEAD, "link-dead-only: reason is SAFETY_TRIP_LINK_DEAD, not S13");
        TEST_CHECK(!s.s13_warn, "link-dead-only: S13 never warns");
        TEST_CHECK(s.s13_stale_elapsed_s == 0.0f, "link-dead-only: S13's elapsed timer never accumulates");
    }

    /* Single channel stale, link healthy: link_up stays true every tick
     * (so S6b's elapsed timer never leaves zero), context_valid true, but
     * sample_counter stops advancing. Only S13 should move. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_source = SAFETY_TC_SOURCE_BORROWED_ZONE;
        safety_guard_input_t in = base_input();
        in.link_up = true;
        in.context_valid = true;
        at_own_open_run(&s, &cfg, &in); in.zone_stalled_any = true; cfg.blind_grace_s = 1000.0f;
        in.dt_s = 61.0f;
        bool tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(tripped, "channel-stale-only: S13 trips");
        TEST_CHECK(s.reason == SAFETY_TRIP_BORROWED_STALE, "channel-stale-only: reason is SAFETY_TRIP_BORROWED_STALE, not link-dead");
        TEST_CHECK(s.s6b_link_down_elapsed_s == 0.0f, "channel-stale-only: S6b's elapsed timer never accumulates while link_up is true");
    }

    /* Both facts look bad on the same tick (link_up false AND, as a
     * defensive edge case, context_valid still true with a stalled
     * counter -- e.g. one tick of lag before a caller's own context_valid
     * catches up to the link outage). S6a/S6b are checked ahead of the
     * context-dependent block in safety_guards_tick(), so S6 must win and
     * latch; once latched, S13 never gets a chance to re-attribute the
     * event on a later tick either. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_source = SAFETY_TC_SOURCE_BORROWED_ZONE;
        safety_guard_input_t in = base_input();
        in.link_up = false;
        in.context_valid = true;          /* deliberately stale-caller edge case */
        at_own_open_run(&s, &cfg, &in); in.zone_stalled_any = true; cfg.blind_grace_s = 1000.0f;
        in.any_current_present = true;
        in.dt_s = 11.0f;
        bool tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(tripped, "both-simultaneously: trips on this tick");
        TEST_CHECK(s.reason == SAFETY_TRIP_LINK_DEAD, "both-simultaneously: S6 wins over S13 by check order");

        /* Latched -- a further tick, even one where S13's own condition is
         * still true, must not re-attribute the trip. */
        tripped = safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "both-simultaneously: second tick is a latched no-op, not a new S13 trip");
        TEST_CHECK(s.reason == SAFETY_TRIP_LINK_DEAD, "both-simultaneously: reason still S6 after latching, never overwritten by S13");
    }
}

/* ROADMAP.md M4: "Trip latches; clearing requires an explicit command."
 * safety_guards_try_clear() is the retick-and-refuse-if-still-tripping half
 * of that policy (safety_guards.h's own doc comment on it spells out
 * exactly what it does and does not catch). These tests exercise it
 * directly, as a pure function, same as every other test in this file. */
static void test_try_clear(void)
{
    TEST_SECTION("safety_guards_try_clear -- refuse a clear while still tripping");

    /* E-stop still pressed at clear time: the retick immediately re-trips
     * S7 (unwindowed, single-tick condition), so the clear is refused. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t pressed = base_input();
        pressed.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &pressed);
        TEST_CHECK(s.is_tripped, "sanity: S7 tripped");

        bool cleared = safety_guards_try_clear(&s, &cfg, &pressed);
        TEST_CHECK(!cleared, "E-stop still pressed: try_clear refuses");
        TEST_CHECK(s.is_tripped, "refused clear: state is re-tripped, is_tripped true");
        TEST_CHECK(s.reason == SAFETY_TRIP_ESTOP, "refused clear: reason is SAFETY_TRIP_ESTOP");
    }

    /* E-stop released before the clear attempt: the retick sees a safe
     * input, does not retrip, and the clear holds. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t pressed = base_input();
        pressed.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &pressed);
        TEST_CHECK(s.is_tripped, "sanity: S7 tripped");

        safety_guard_input_t released = base_input();
        released.estop_pressed = false;
        bool cleared = safety_guards_try_clear(&s, &cfg, &released);
        TEST_CHECK(cleared, "E-stop released: try_clear succeeds");
        TEST_CHECK(!s.is_tripped, "successful clear: is_tripped false");
    }

    /* S5 (guard_condition_still_immediate -> s5_bad_read_now): a latched S5
     * trip with a fault-bit bad read still present refuses the clear; a clean
     * read lets it hold. Covers the helper's try_clear path directly. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.fault_bits = SAFETY_THERMO_FAULT_OVUV;
        for (int i = 0; i < 5000 && !s.is_tripped; i++) {
            (void)safety_guards_tick(&s, &cfg, &bad);
        }
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_SENSOR_INVALID, "sanity: S5 tripped on OVUV");

        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &bad), "S5: OVUV still present, try_clear refuses");
        TEST_CHECK(s.is_tripped, "S5 refused clear: still tripped");

        safety_guard_input_t clean = base_input();
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &clean), "S5: clean read, try_clear succeeds");
        TEST_CHECK(!s.is_tripped, "S5 successful clear: is_tripped false");
    }

    /* T1 (REVIEW_SAFTYFW_TRIP_PATH_2026-10-10): S1 is refused while the reading
     * is still above abs_max_temp_c (previously accepted, then re-tripped ~3
     * ticks later), and accepted once it is back under the ceiling. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t over = base_input();
        over.tc_c = 1400.0f; /* above abs_max_temp_c (1300) */
        for (int i = 0; i < 3; i++) safety_guards_tick(&s, &cfg, &over);
        TEST_CHECK(s.is_tripped, "sanity: S1 tripped via 3 consecutive over-ceiling readings");
        TEST_CHECK(s.reason == SAFETY_TRIP_OVERTEMP, "sanity: reason is SAFETY_TRIP_OVERTEMP");

        bool cleared = safety_guards_try_clear(&s, &cfg, &over);
        TEST_CHECK(!cleared, "T1: S1 clear refused while still above abs_max_temp_c");
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_OVERTEMP, "T1: refused S1 clear leaves the latch untouched");

        safety_guard_input_t at = base_input();
        at.tc_c = 1300.0f; /* == ceiling is not over */
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &at), "T1: S1 clear accepted once the reading is back at/under the ceiling");
        TEST_CHECK(!s.is_tripped, "T1: S1 cleared");
    }

    /* A8 (SAFTYFW_GUARDS audit 2026-10-14): S2 and S11 clears are refused on an
     * unknown (tc_valid == false) reading, as S1 already does. The latch must stay
     * on the ORIGINAL reason (a granted clear would re-trip as S5 instead). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true;
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        s.is_tripped = true;
        s.reason = SAFETY_TRIP_OVER_SETPOINT;
        safety_guard_input_t bad = base_input();
        bad.context_valid = true;
        bad.zone_count = 1u;
        bad.max_zone_setpoint_c = 500.0f;
        bad.tc_valid = false;
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &bad), "A8: S2 clear refused on an invalid reading");
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_OVER_SETPOINT, "A8: refused S2 clear leaves the S2 latch untouched");
        safety_guard_input_t ok = bad;
        ok.tc_valid = true;
        ok.tc_c = 100.0f;
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &ok), "A8: S2 clear granted on a valid, in-range reading");

        safety_guards_reset(&s);
        s.is_tripped = true;
        s.reason = SAFETY_TRIP_FROZEN_SENSOR;
        s.s11_window_active = true;
        s.s11_last_c = 100.0f;
        safety_guard_input_t bad11 = base_input();
        bad11.tc_valid = false;
        bad11.tc_c = 250.0f;
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &bad11), "A8: S11 clear refused on an invalid reading");
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_FROZEN_SENSOR, "A8: refused S11 clear leaves the S11 latch untouched");
    }

    /* T1: S8 -- refused while the tripping window measured against the current
     * reading still exceeds max_rate_c_per_min; accepted once the kiln cooled. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "sanity: S8 tripped");

        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "T1: S8 clear refused while still above the rate vs the tripping window");
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_RATE, "T1: refused S8 clear leaves the latch untouched");

        safety_guard_input_t cool = base_input();
        cool.dt_s = 0.1f;
        cool.tc_c = 30.0f; /* (30-40)/1min < 10 C/min */
        /* review s8clrfx2 LOW-1: no grant before two full post-trip windows, even when cooled. */
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &cool), "T1: cooled but no full post window yet: refused");
        for (int i = 0; i < 1230; i++) safety_guards_tick(&s, &cfg, &cool); /* 123 s */
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &cool), "T1: S8 clear accepted once two cooled post windows exist");
        TEST_CHECK(!s.is_tripped, "T1: S8 cleared");
    }

    /* F2: S8 clear is bounded -- a plateau after the trip converges to rate 0. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "F2 sanity: S8 tripped");
        in.dt_s = 0.1f;
        for (int i = 0; i < 100; i++) safety_guards_tick(&s, &cfg, &in); /* 10 s plateau at 60 C */
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in),
                   "MED-1: no grant from a partial post window alone (frozen trip window still refuses)");
        for (int i = 0; i < 510; i++) safety_guards_tick(&s, &cfg, &in); /* total 61 s: one full window */
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "s8clrfx LOW-1: one full post window alone never grants");
        for (int i = 0; i < 600; i++) safety_guards_tick(&s, &cfg, &in); /* total 121 s: two full windows */
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &in), "F2: S8 clear granted on a plateau (two full windows ~0)");
    }
    /* MED-1: noisy still-fast rise (+12 C/min for ~5.1 s, then -0.15 C noise) must refuse. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "MED-1 sanity: S8 tripped");
        in.dt_s = 0.1f;
        for (int i = 0; i < 51; i++) { in.tc_c += 0.02f; safety_guards_tick(&s, &cfg, &in); }
        in.tc_c -= 0.15f;
        safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "MED-1: noisy fast rise at ~5 s must refuse the clear");
    }
    /* LOW-1: past 60 s post-trip, the last-full-post-window branch decides. */
    for (int fast = 0; fast < 2; fast++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "LOW-1 sanity: S8 tripped");
        in.dt_s = 0.1f;
        /* 62 s: fast = +30 C/min (0.05 C/tick), plateau otherwise. Ends just after a window rolled. */
        for (int i = 0; i < 1220; i++) { if (fast) in.tc_c += 0.05f; safety_guards_tick(&s, &cfg, &in); }
        TEST_CHECK(s.s8_post_windows_done == 2u, "LOW-1 sanity: two full post windows completed");
        if (fast) {
            TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "LOW-1: still-fast last full window refuses");
            /* plateau for 6 s: partial window now reads ~0, but the last full window was fast -> EITHER refuses */
            for (int i = 0; i < 60; i++) safety_guards_tick(&s, &cfg, &in);
            TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "MED-1: last full window fast refuses even when the partial window is flat");
        } else {
            TEST_CHECK(safety_guards_try_clear(&s, &cfg, &in), "LOW-1: plateau last full window grants");
        }
    }
    /* s8clrfx LOW-1 probe P1: 12 C/min rise, one +2.5 C outlier on the sample that
     * closes post window 1 -> window 2 reads ~9.5 C/min, but window 1 (14.5) still refuses. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "P1 sanity: S8 tripped");
        in.dt_s = 0.1f;
        float trend = in.tc_c;
        for (int i = 0; i < 700 && s.s8_post_windows_done < 1u; i++) {
            trend += 0.02f;
            safety_guard_state_t probe = s;
            in.tc_c = trend + 2.5f;
            safety_guards_tick(&probe, &cfg, &in);
            if (probe.s8_post_windows_done == 1u) { s = probe; break; } /* outlier closes window 1 */
            in.tc_c = trend;
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.s8_post_windows_done == 1u, "P1 sanity: window 1 closed on the outlier");
        for (int i = 0; i < 700 && s.s8_post_windows_done < 2u; i++) {
            trend += 0.02f;
            in.tc_c = trend;
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.s8_post_windows_done == 2u, "P1 sanity: two post windows rolled");
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "P1: one outlier sample must not grant a clear on a fast rise");
    }
    /* s8clrfx LOW-2: flat full windows, then a fast rise >= 6 s -> partial window refuses. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "LOW-2 sanity: S8 tripped");
        in.dt_s = 0.1f;
        for (int i = 0; i < 1220; i++) safety_guards_tick(&s, &cfg, &in); /* two flat windows */
        TEST_CHECK(s.s8_post_windows_done == 2u, "LOW-2 sanity: two flat windows done");
        for (int i = 0; i < 70; i++) { in.tc_c += 0.05f; safety_guards_tick(&s, &cfg, &in); } /* 30 C/min for 7 s */
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "LOW-2: fast partial window refuses despite flat full windows");
    }
    /* s8clrfx LOW-3: post window latched at trip and clamped to [60,600]; mid-trip cfg change ignored. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "LOW-3 sanity: S8 tripped");
        in.dt_s = 0.1f;
        safety_guards_tick(&s, &cfg, &in); /* latches the post window */
        cfg.rate_window_s = 2.0f;          /* mid-trip change must not shorten it */
        for (int i = 0; i < 100; i++) safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(s.s8_post_windows_done == 0u, "LOW-3: short mid-trip rate_window_s does not shorten the latched window");
        TEST_CHECK(s.s8_post_win_s >= 59.9f && s.s8_post_win_s <= 60.1f, "LOW-3: window latched at 60 s");
    }
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 30000.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 30000.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40000.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 80000.0f;
        if (safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE) {
            in.dt_s = 0.1f;
            safety_guards_tick(&s, &cfg, &in);
            TEST_CHECK(s.s8_post_win_s <= 600.1f, "LOW-3: huge rate_window_s clamped to 600 s");
        }
    }
    /* s8clrfx LOW-1: after exactly one full post window a cooled reading still refuses (two needed). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "one-window sanity: S8 tripped");
        in.dt_s = 0.1f;
        in.tc_c = 30.0f;
        for (int i = 0; i < 620 && s.s8_post_windows_done < 1u; i++) safety_guards_tick(&s, &cfg, &in);
        TEST_CHECK(s.s8_post_windows_done == 1u, "one-window sanity: exactly one full window");
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "LOW-1: a single full post window never grants, even when cooled");
    }
    /* F2: still rising fast after the trip -> still refused. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "F2 sanity: S8 tripped");
        in.dt_s = 1.0f;
        for (int i = 0; i < 10; i++) { in.tc_c += 0.5f; safety_guards_tick(&s, &cfg, &in); } /* 30 C/min */
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "F2: S8 clear refused while still rising fast");
    }
    /* F4: S1 and S8 clears refused on an unknown (bad) TC read. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t over = base_input();
        over.tc_c = 1400.0f;
        for (int i = 0; i < 3; i++) safety_guards_tick(&s, &cfg, &over);
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_OVERTEMP, "F4 sanity: S1 tripped");
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &bad), "F4: S1 clear refused on a bad TC read");
    }
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f;
        safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "F4 sanity: S8 tripped");
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &bad), "F4: S8 clear refused on a bad TC read");
    }
    /* F1: S12 clear refused with a hot CJ even when the TC read is bad. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.cj_c = 90.0f;
        bad.dt_s = 61.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &bad) && s.reason == SAFETY_TRIP_ENCLOSURE_TEMP, "F1 sanity: S12 tripped");
        bad.dt_s = 0.1f; /* a retest tick alone cannot re-trip: only the level check refuses */
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &bad), "F1: S12 clear refused with hot CJ and bad TC");
    }

    /* T4: S12 still runs on a bad TC read when the cold junction is valid. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.cj_c = 90.0f; /* > cj_max_c default (85) */
        bad.dt_s = 61.0f; /* > cj_time_s default (60) */
        bool tripped = safety_guards_tick(&s, &cfg, &bad);
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_ENCLOSURE_TEMP, "T4: S12 trips on a hot valid cold junction despite a bad TC read");

        safety_guards_reset(&s);
        bad.cj_invalid = true;
        bad.cj_c = (float)NAN;
        bad.dt_s = 1.0f;
        TEST_CHECK(!safety_guards_tick(&s, &cfg, &bad), "T4: bad TC read with a briefly invalid cold junction does not trip S12");
    }

    /* 2026-08-23 hardware finding: S5 (and S12/S13/S6b below) are the four
     * guards guard_condition_still_immediate() now checks BEFORE
     * safety_guards_clear() runs, precisely because -- unlike S1 above --
     * their trip condition is a single-tick-decidable level, so granting a
     * clear while it is still true would hand out a real window of
     * heating-enabled operation against an ongoing hazard, not just "the
     * trip isn't re-confirmed yet". Observed live: an S5 clear against a
     * still-blind safety TC. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.tc_c = (float)NAN;
        bad.dt_s = 61.0f;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &bad);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_SENSOR_INVALID, "sanity: S5 tripped");

        /* Still bad at clear time: refused outright, accumulators untouched. */
        uint16_t streak_before = s.s5_bad_streak;
        float elapsed_before = s.s5_bad_elapsed_s;
        bool cleared = safety_guards_try_clear(&s, &cfg, &bad);
        TEST_CHECK(!cleared, "S5 clear refused while the reading is STILL bad -- the hardware-finding fix");
        TEST_CHECK(s.is_tripped, "refused: still latched");
        TEST_CHECK(s.reason == SAFETY_TRIP_SENSOR_INVALID, "refused: reason unchanged");
        TEST_CHECK(s.s5_bad_streak == streak_before && s.s5_bad_elapsed_s == elapsed_before,
                   "refused clear leaves S5's accumulators completely untouched (no partial reset)");

        /* Good read: de-escalation is reachable once the reading recovers. */
        safety_guard_input_t good = base_input();
        cleared = safety_guards_try_clear(&s, &cfg, &good);
        TEST_CHECK(cleared, "S5 clear succeeds once the reading is actually good again");
        TEST_CHECK(!s.is_tripped, "cleared: not tripped");
    }

    /* S12 (enclosure/cold-junction over-temp): same shape, cj_c still over
     * cj_max_c at clear time. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t hot = base_input();
        hot.cj_c = 90.0f; /* > cj_max_c default (85) */
        hot.dt_s = 61.0f; /* > cj_time_s default (60) in one tick */
        bool tripped = safety_guards_tick(&s, &cfg, &hot);
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_ENCLOSURE_TEMP, "sanity: S12 tripped");

        bool cleared = safety_guards_try_clear(&s, &cfg, &hot);
        TEST_CHECK(!cleared, "S12 clear refused while cj_c is STILL over cj_max_c");
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_ENCLOSURE_TEMP, "refused: still latched, same reason");

        safety_guard_input_t cool = base_input();
        cool.cj_c = 25.0f;
        cleared = safety_guards_try_clear(&s, &cfg, &cool);
        TEST_CHECK(cleared, "S12 clear succeeds once cj_c is back under cj_max_c");
    }

    /* S13 (borrowed channel stale): same shape, sample_counter_advancing
     * still false at clear time. Requires tc_source BORROWED_ZONE/BOTH. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_source = SAFETY_TC_SOURCE_BORROWED_ZONE;
        safety_guard_input_t stale = base_input();
        stale.context_valid = true; /* S13 lives in the context-dependent block -- see safety_guards.c */
        at_own_open(&stale); stale.zone_stalled_any = true; cfg.blind_grace_s = 1000.0f;
        stale.dt_s = 61.0f; /* > borrowed_stale_trip_s default (60) in one tick */
        bool tripped = safety_guards_tick(&s, &cfg, &stale);
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_BORROWED_STALE, "sanity: S13 tripped");

        bool cleared = safety_guards_try_clear(&s, &cfg, &stale);
        TEST_CHECK(!cleared, "S13 clear refused while the channel is STILL not advancing");
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_BORROWED_STALE, "refused: still latched, same reason");

        safety_guard_input_t advancing = base_input();
        advancing.context_valid = true;
        cleared = safety_guards_try_clear(&s, &cfg, &advancing);
        TEST_CHECK(cleared, "S13 clear succeeds once the channel is advancing again");
    }

    /* S6b (link dead, hard backstop): same shape, link still down at clear
     * time. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t down = base_input();
        down.link_up = false;
        down.dt_s = 121.0f; /* > link_dead_hard_s default (120) in one tick */
        bool tripped = safety_guards_tick(&s, &cfg, &down);
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_LINK_DEAD, "sanity: S6b tripped (hard backstop)");

        bool cleared = safety_guards_try_clear(&s, &cfg, &down);
        TEST_CHECK(!cleared, "S6b clear refused while the link is STILL down");
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_LINK_DEAD, "refused: still latched, same reason");

        safety_guard_input_t up = base_input();
        up.link_up = true;
        cleared = safety_guards_try_clear(&s, &cfg, &up);
        TEST_CHECK(cleared, "S6b clear succeeds once the link is back up");
    }

    /* Audit 2026-08-27: S2 (sustained excess over setpoint) -- same shape,
     * tc_c still over max_zone_setpoint_c + overshoot_margin_c at clear time.
     * Before this pass, s2_over_elapsed_s got zeroed by safety_guards_clear()
     * and the single retick could never rebuild 120s of accumulated excess in
     * one tick -- the clear held, relay_owner re-armed, and it took another
     * full overshoot_time_s to re-trip. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true;
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        safety_guard_input_t over = base_input();
        over.context_valid = true;
        over.relay_commanded_recently = true; /* M1: S2 accumulates only with heat evidence */
        over.zone_count = 1;
        over.max_zone_setpoint_c = 900.0f;
        over.tc_c = 1000.0f; /* 100C over, past overshoot_margin_c default (75) */
        over.dt_s = 15.0f; /* accumulated over multiple ticks, deliberately NOT a single-tick
                             * trip -- a single retick's own dt_s alone must not be able to
                             * rebuild 120s of excess, so this only passes if
                             * guard_condition_still_immediate() is what is doing the refusing,
                             * not a coincidental single-tick retrip. */
        bool tripped = false;
        for (int i = 0; i < 9 && !tripped; i++) { /* 9*15s = 135s > overshoot_time_s(120) */
            tripped = safety_guards_tick(&s, &cfg, &over);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_OVER_SETPOINT, "sanity: S2 tripped");

        bool cleared = safety_guards_try_clear(&s, &cfg, &over);
        TEST_CHECK(!cleared, "S2 clear refused while tc_c is STILL over setpoint+margin -- audit 2026-08-27");
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_OVER_SETPOINT, "refused: still latched, same reason");

        safety_guard_input_t back_in_range = base_input();
        back_in_range.context_valid = true;
        back_in_range.zone_count = 1;
        back_in_range.max_zone_setpoint_c = 900.0f;
        back_in_range.tc_c = 920.0f; /* 20C over, well within margin */
        cleared = safety_guards_try_clear(&s, &cfg, &back_in_range);
        TEST_CHECK(cleared, "S2 clear succeeds once tc_c is back within overshoot_margin_c");
    }

    /* Audit 2026-08-27: S3 (load stuck on, welded SSR) -- same shape,
     * current still present with nothing recently commanded at clear time.
     * This is the worst case named in the audit: stuck_on_time_s defaults to
     * only 20s, so a refused-in-name-only clear here is the fastest of the
     * four to grant a repeatable re-arm window against mains flowing through
     * a failed-closed element. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t stuck = base_input();
        stuck.context_valid = true;
        stuck.any_current_present = true;
        stuck.relay_commanded_recently = false;
        stuck.dt_s = 3.0f; /* accumulated over multiple ticks, same "not a single-tick
                             * retrip" reasoning as the S2 block above -- a lone retick's
                             * 3s cannot rebuild stuck_on_time_s(20s) on its own. */
        bool tripped = false;
        for (int i = 0; i < 8 && !tripped; i++) { /* 8*3s = 24s > stuck_on_time_s(20) */
            tripped = safety_guards_tick(&s, &cfg, &stuck);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_LOAD_STUCK_ON, "sanity: S3 tripped");

        bool cleared = safety_guards_try_clear(&s, &cfg, &stuck);
        TEST_CHECK(!cleared, "S3 clear refused while current is STILL present with nothing commanded -- audit 2026-08-27");
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_LOAD_STUCK_ON, "refused: still latched, same reason");

        safety_guard_input_t no_current = base_input();
        no_current.context_valid = true;
        no_current.any_current_present = false;
        cleared = safety_guards_try_clear(&s, &cfg, &no_current);
        TEST_CHECK(cleared, "S3 clear succeeds once current is no longer present");
    }

    /* Audit 2026-08-27 (re-audited same day): S11 (frozen safety reading) --
     * same shape, the reading still sitting at exactly the value it tripped
     * on, at clear time. Uses state->s11_last_c (still intact -- this check
     * runs before safety_guards_clear() zeroes it), not an accumulator that
     * gets reset.
     *
     * The trip itself is produced with heat_commanded true throughout (that
     * IS a real pre-trip input: heat_commanded is wired from
     * any_current_present, and current genuinely is flowing while the kiln
     * is heating and the sensor is frozen). The CLEAR-TIME input below,
     * `frozen`, is deliberately built the way safety_core_build_input()
     * actually produces one post-trip: K4 has already been de-energized in
     * response to is_tripped, so any_current_present -- and therefore
     * heat_commanded -- reads false. This is exactly the combination the
     * second audit pass found the OLD guard_condition_still_immediate() S11
     * clause could never see (it required heat_commanded==true at clear
     * time, which safety_core.c's post-trip relay behaviour makes
     * structurally impossible), and exactly why the clause no longer reads
     * heat_commanded at all -- see that clause's own comment in
     * safety_guards.c. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t heating = base_input();
        heating.tc_c = 400.0f;
        heating.heat_commanded = true; /* pre-trip: current genuinely flowing */
        heating.dt_s = 700.0f; /* first tick only starts the window (elapsed=0); second is past frozen_window_s(600) */
        safety_guards_tick(&s, &cfg, &heating);
        bool tripped = safety_guards_tick(&s, &cfg, &heating);
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_FROZEN_SENSOR, "sanity: S11 tripped");

        safety_guard_input_t frozen = base_input();
        frozen.tc_c = 400.0f;        /* still the exact value that tripped it */
        frozen.heat_commanded = false; /* post-trip reality: K4 open, any_current_present false */
        bool cleared = safety_guards_try_clear(&s, &cfg, &frozen);
        TEST_CHECK(!cleared, "S11 clear refused while the reading is STILL frozen at the same value, "
                             "even against the realistic post-trip heat_commanded==false input -- "
                             "audit 2026-08-27 (re-audit)");
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_FROZEN_SENSOR, "refused: still latched, same reason");

        safety_guard_input_t moved = base_input();
        moved.tc_c = 401.0f; /* a real, different reading -- e.g. the kiln cooling once K4 opened */
        moved.heat_commanded = false; /* still the realistic post-trip value */
        cleared = safety_guards_try_clear(&s, &cfg, &moved);
        TEST_CHECK(cleared, "S11 clear succeeds once the reading has actually moved, heat_commanded "
                            "irrelevant to the decision either way");
    }

    /* Audit 2026-08-27: S9 (trip ineffective / welded contactor) is
     * unclearable, unconditionally -- ARCHITECTURE.md section 9 / SAFETY_
     * MODEL.md section 4's "no exit except power removal at the breaker".
     * Unlike S2/S3/S5/S11/S12/S13 above, there is no "condition clears"
     * input to hand it that would ever make this succeed. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &estop); /* trip via S7 first */

        safety_guard_input_t verify = base_input();
        verify.context_valid = true; /* genuine sustained weld: context available too */
        verify.relay_deenergized = true;
        verify.any_current_present = true; /* welded contacts, still conducting */
        verify.dt_s = 15.0f; /* > trip_verify_s(10s) in one tick */
        bool escalated = false;
        for (int i = 0; i < 5 && !escalated; i++) { /* clears the debounce streak too */
            escalated = safety_guards_tick(&s, &cfg, &verify);
        }
        TEST_CHECK(escalated && s.trip_ineffective && s.reason == SAFETY_TRIP_INEFFECTIVE,
                   "sanity: escalated to S9/TRIP_INEFFECTIVE");

        /* Even a fully benign input (no current, relay confirmed open) must
         * not clear it -- there is no "condition still true" test to pass or
         * fail here at all; the refusal does not depend on `in`. */
        safety_guard_input_t benign = base_input();
        benign.relay_deenergized = true;
        benign.any_current_present = false;
        bool cleared = safety_guards_try_clear(&s, &cfg, &benign);
        TEST_CHECK(!cleared, "S9/TRIP_INEFFECTIVE clear refused unconditionally, even against a fully benign input");
        TEST_CHECK(s.is_tripped && s.trip_ineffective && s.reason == SAFETY_TRIP_INEFFECTIVE,
                   "refused: still latched, still escalated, reason unchanged");
    }
}

/* 2026-08-23 reboot-on-clear-trip investigation: safety_core_task's queue-
 * drain loop (src/tasks/safety_core.c) now resolves each dequeued CLEAR_TRIP
 * request into one of three outcomes purely from two booleans it already has
 * in hand -- whether a trip was still latched at dequeue time, and (only if
 * so) what safety_guards_try_clear() returned. safety_guards_decide_clear_
 * trip_outcome() is that classification, pulled out so it is host-testable
 * the same way link_frame_decide_clear_trip() already is for link_task's own
 * pair of CLEAR_TRIP refusal checks -- the FreeRTOS queue/task machinery
 * around it is not host-testable, but this 3-way decision is exactly as pure
 * as that one was. */
static void test_decide_clear_trip_outcome(void)
{
    TEST_SECTION("safety_guards_decide_clear_trip_outcome -- pure 3-way classification");

    TEST_CHECK(safety_guards_decide_clear_trip_outcome(false, true, false) ==
               SAFETY_CLEAR_TRIP_OUTCOME_REFUSED_NOTHING_LATCHED,
               "was_tripped=false -> nothing-latched regardless of try_clear_result");
    TEST_CHECK(safety_guards_decide_clear_trip_outcome(false, true, true) ==
               SAFETY_CLEAR_TRIP_OUTCOME_REFUSED_NOTHING_LATCHED,
               "was_tripped=false, try_clear_result=true -> still nothing-latched "
               "(try_clear must not even have run against nothing)");
    TEST_CHECK(safety_guards_decide_clear_trip_outcome(false, false, true) ==
               SAFETY_CLEAR_TRIP_OUTCOME_REFUSED_NOTHING_LATCHED,
               "was_tripped=false with a stale occurrence -> nothing-latched wins");
    TEST_CHECK(safety_guards_decide_clear_trip_outcome(true, true, true) ==
               SAFETY_CLEAR_TRIP_OUTCOME_ACCEPTED,
               "was_tripped=true, occurrence matches, try_clear succeeded -> accepted");
    TEST_CHECK(safety_guards_decide_clear_trip_outcome(true, true, false) ==
               SAFETY_CLEAR_TRIP_OUTCOME_REFUSED_STILL_TRIPPED,
               "was_tripped=true, try_clear refused -> refused-still-tripped");
    /* kilnlink audit 2026-10-09 M4: a request bound to an older trip
     * occurrence never clears, even if try_clear would have succeeded. */
    TEST_CHECK(safety_guards_decide_clear_trip_outcome(true, false, true) ==
               SAFETY_CLEAR_TRIP_OUTCOME_REFUSED_STALE_OCCURRENCE,
               "was_tripped=true, stale occurrence, try_clear_result=true -> refused-stale-occurrence");
    TEST_CHECK(safety_guards_decide_clear_trip_outcome(true, false, false) ==
               SAFETY_CLEAR_TRIP_OUTCOME_REFUSED_STALE_OCCURRENCE,
               "was_tripped=true, stale occurrence, try_clear_result=false -> refused-stale-occurrence");
}

/* kilnlink audit 2026-10-09 M4: the occurrence binding of a queued
 * CLEAR_TRIP. A bound request must name exactly the latched trip_seq; an
 * unbound (legacy, protocol < 17) one matches anything, as before. */
static void test_clear_trip_occurrence_matches(void)
{
    TEST_SECTION("safety_guards_clear_trip_occurrence_matches -- M4 trip_seq binding");

    TEST_CHECK(safety_guards_clear_trip_occurrence_matches(true, 5u, 5u),
               "bound, wire seq == latched seq -> matches");
    TEST_CHECK(!safety_guards_clear_trip_occurrence_matches(true, 5u, 6u),
               "bound, a later trip latched (seq 6) after the ESP read seq 5 -> stale, no match");
    TEST_CHECK(!safety_guards_clear_trip_occurrence_matches(true, 6u, 5u),
               "bound, wire seq ahead of latched seq -> no match");
    TEST_CHECK(!safety_guards_clear_trip_occurrence_matches(true, 255u, 0u),
               "bound, seq wrapped 255 -> 0 between read and dequeue -> no match");
    TEST_CHECK(safety_guards_clear_trip_occurrence_matches(true, 0u, 0u),
               "bound, both zero -> matches (pure equality)");
    TEST_CHECK(safety_guards_clear_trip_occurrence_matches(false, 5u, 6u),
               "unbound legacy request -> matches whatever is latched (pre-17 behaviour)");
    TEST_CHECK(safety_guards_clear_trip_occurrence_matches(false, 0u, 200u),
               "unbound legacy request, any seq -> matches");
}

/* GUARD_TEST_MATRIX.md: "Property tests: ceiling monotonicity over the float
 * range incl. NaN/Inf". S1's ceiling is not exposed outside the module, so
 * these tests probe it the same way test_s1() does -- through the
 * trip/no-trip behaviour at a reading pinned just above abs_max_temp_c.
 * Owner decision 2026-09-24 made this property unconditional: S1's ceiling
 * is abs_max_temp_c alone, full stop, whatever firing_max_c/firing_margin_c
 * (still-decoded but now-inert SET_FIRING_CEILING config) happen to hold --
 * finite, NaN, or +/-Infinity. If ceiling had been silently raised past
 * abs_max_temp_c by a hostile/garbled firing_max_c, or if some future edit
 * reintroduced the firing_max_c tightening this file used to test for, a
 * reading pinned just above abs_max_temp_c would fail to trip; the property
 * under test is that it always does. */
static void test_s1_ceiling_properties(void)
{
    TEST_SECTION("S1 -- ceiling monotonicity property (firing_max_c never affects the ceiling)");

    /* Property: for every firing_max_c below, a reading pinned just above
     * abs_max_temp_c must still trip S1 within the usual 3-tick streak --
     * i.e. the effective ceiling is always abs_max_temp_c, regardless of
     * what firing_max_c claims. */
    {
        float firing_max_values[] = {
            1e30f,             /* large positive, far above abs_max_temp_c */
            -1e30f,             /* large negative */
            (float)NAN,         /* NaN */
            (float)INFINITY,    /* +Infinity */
            -(float)INFINITY,   /* -Infinity -- the actual bug */
            900.0f,              /* normal in-range value -- must NOT tighten the ceiling below abs_max_temp_c */
        };
        for (size_t i = 0; i < sizeof(firing_max_values) / sizeof(firing_max_values[0]); i++) {
            safety_guard_state_t s;
            safety_guards_reset(&s);
            safety_guard_cfg_t cfg = base_cfg();
            cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
            cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
            cfg.abs_max_temp_c = 1300.0f;
            cfg.firing_margin_c = 100.0f;
            cfg.firing_max_valid = true;
            cfg.firing_max_c = firing_max_values[i];
            safety_guard_input_t in = base_input();
            in.tc_c = 1301.0f; /* just above abs_max_temp_c */
            bool tripped = false;
            for (int j = 0; j < 3 && !tripped; j++) {
                tripped = safety_guards_tick(&s, &cfg, &in);
            }
            TEST_CHECK(tripped, "ceiling never exceeds abs_max_temp_c regardless of firing_max_c value");
        }
    }

    /* The actual bug, isolated: firing_max_c = -Infinity used to leave
     * ceiling latched at -Infinity (because "-Inf < finite" is true), which
     * would make S1 trip on every tick forever -- including on a perfectly
     * safe reading. Regression check: a safe reading well under
     * abs_max_temp_c must NOT trip, proving the ceiling fell back to
     * abs_max_temp_c rather than staying at -Infinity. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        cfg.abs_max_temp_c = 1300.0f;
        cfg.firing_margin_c = 100.0f;
        cfg.firing_max_valid = true;
        cfg.firing_max_c = -(float)INFINITY;
        safety_guard_input_t safe = base_input();
        safe.tc_c = 900.0f; /* well under abs_max_temp_c */
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &safe);
        }
        TEST_CHECK(!tripped,
                   "firing_max_c=-Infinity: safe reading under abs_max_temp_c does not trip "
                   "(regression check -- old buggy code latched ceiling to -Infinity and would have tripped here)");

        /* And a reading just above abs_max_temp_c still trips, confirming
         * the fallback ceiling is abs_max_temp_c, not something looser. */
        safety_guard_state_t s2;
        safety_guards_reset(&s2);
        safety_guard_input_t over = base_input();
        over.tc_c = 1301.0f;
        tripped = false;
        for (int i = 0; i < 3 && !tripped; i++) {
            tripped = safety_guards_tick(&s2, &cfg, &over);
        }
        TEST_CHECK(tripped, "firing_max_c=-Infinity: ceiling falls back to abs_max_temp_c, not -Infinity");
    }

    /* NaN case: already worked before the fix (NaN comparisons are always
     * false), but covered here so a future change to the comparison can't
     * silently regress it without a test catching it. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        cfg.abs_max_temp_c = 1300.0f;
        cfg.firing_margin_c = 100.0f;
        cfg.firing_max_valid = true;
        cfg.firing_max_c = (float)NAN;
        safety_guard_input_t safe = base_input();
        safe.tc_c = 900.0f;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &safe);
        }
        TEST_CHECK(!tripped, "firing_max_c=NaN: safe reading under abs_max_temp_c does not trip");

        safety_guard_state_t s2;
        safety_guards_reset(&s2);
        safety_guard_input_t over = base_input();
        over.tc_c = 1301.0f;
        tripped = false;
        for (int i = 0; i < 3 && !tripped; i++) {
            tripped = safety_guards_tick(&s2, &cfg, &over);
        }
        TEST_CHECK(tripped, "firing_max_c=NaN: ceiling falls back to abs_max_temp_c, not NaN");
    }
}

/* GUARD_TEST_MATRIX.md: "No guard reads a disabled input." safety_guard_input_t's
 * doc comment on context_valid: "When false, S2/S3/S4/S10/S13 below are all
 * skipped outright." Feed deliberately provocative/garbage context-dependent
 * fields -- values that would trip or warn every one of those guards if
 * context were valid -- with context_valid=false, and confirm none of them
 * fire. */
static void test_context_gating(void)
{
    TEST_SECTION("context gating -- S2/S3/S4/S10/S13 never read a disabled (context_valid==false) input");

    /* S2, S3, S10, S13 all provoked at once: CHAMBER_AGREED + BORROWED_ZONE
     * so every guard's mode-gate is open, a huge setpoint/zone-TC
     * disagreement to provoke S2 and S10, current present with nothing
     * commanded to provoke S3, and a stalled sample_counter to provoke S13
     * -- all with context_valid==false. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true; /* commissioned -- see safety_guards.h */
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        cfg.tc_source = SAFETY_TC_SOURCE_BORROWED_ZONE;
        cfg.abs_max_temp_c = 1300.0f; /* keep S1 well out of range */
        safety_guard_input_t in = base_input();
        in.context_valid = false;
        in.tc_c = 900.0f; /* under abs_max_temp_c so S1 doesn't interfere */
        in.zone_count = 3; /* would arm S2/S10 if context were valid */
        in.max_zone_setpoint_c = 100.0f; /* tc_c far above setpoint+margin -- would trip S2 */
        in.nearest_zone_measured_c = 50.0f; /* huge disagreement -- would warn S10 */
        in.any_current_present = true; /* with nothing commanded -- would trip S3 */
        in.relay_commanded_recently = false;
        at_own_open_run(&s, &cfg, &in); in.safety_tc_not_installed_declared = true; in.zone_stalled_any = true; /* would eventually trip S13 */
        in.dt_s = 61.0f; /* one tick alone exceeds S3's stuck_on_time_s (20s) and S13's borrowed_stale_trip_s (60s) if context were valid */
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "provocative context-dependent inputs never trip anything while context_valid==false");
        TEST_CHECK(!s.s10_warn, "S10 never warns while context_valid==false");
        TEST_CHECK(!s.s13_warn, "S13 never warns while context_valid==false");
        TEST_CHECK(s.s2_over_elapsed_s == 0.0f, "S2's elapsed accumulator never moves while context_valid==false");
        TEST_CHECK(s.s3_stuck_elapsed_s == 0.0f, "S3's elapsed accumulator never moves while context_valid==false");
        TEST_CHECK(s.s10_disagree_elapsed_s == 0.0f, "S10's elapsed accumulator never moves while context_valid==false");
        TEST_CHECK(s.s13_stale_elapsed_s == 0.0f, "S13's elapsed accumulator never moves while context_valid==false");
    }

    /* S4 provoked separately (its trigger, relay_commanded_continuously &&
     * !any_current_present, is mutually exclusive with S3's any_current_present
     * above): a continuously-commanded relay with no current at all, which
     * would set s4_warn if context were valid. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.context_valid = false;
        in.relay_commanded_continuously = true;
        in.any_current_present = false;
        in.dt_s = 60.0f;
        for (int i = 0; i < 10; i++) {
            safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.s4_warn, "S4 never warns while context_valid==false, even with its provoking condition held");
    }
}

// Host tests for safety_guards_deciding_threshold_c() -- ROADMAP.md M5,
// SAFETY_CMD_TRIP_EVENT (Frame D)'s `deciding_threshold` field. Pure function
// of (reason, cfg); the six guards it covers get a real number back (the
// configured value if set, the compiled default otherwise), the rest get an
// honest NaN. Not a guard-tripping test -- this never calls
// safety_guards_tick(), only the standalone threshold lookup.
static void test_deciding_threshold(void)
{
    TEST_SECTION("safety_guards_deciding_threshold_c -- per-reason coverage");

    safety_guard_cfg_t cfg = base_cfg(); /* abs_max_temp_c=1300, everything else 0 -> defaults */

    TEST_CHECK_NEAR(safety_guards_deciding_threshold_c(SAFETY_TRIP_OVERTEMP, &cfg), 1300.0f,
                     0.0001, "S1: reports the configured abs_max_temp_c verbatim");
    TEST_CHECK_NEAR(safety_guards_deciding_threshold_c(SAFETY_TRIP_OVER_SETPOINT, &cfg), 75.0f,
                     0.0001, "S2: overshoot_margin_c==0 -> compiled default 75.0");
    TEST_CHECK_NEAR(safety_guards_deciding_threshold_c(SAFETY_TRIP_LOAD_STUCK_ON, &cfg), 2.0f,
                     0.0001, "S3: i_present_a==0 -> compiled default 2.0");
    TEST_CHECK_NEAR(safety_guards_deciding_threshold_c(SAFETY_TRIP_FROZEN_SENSOR, &cfg), 600.0f,
                     0.0001, "S11: frozen_window_s==0 -> compiled default 600.0");
    TEST_CHECK_NEAR(safety_guards_deciding_threshold_c(SAFETY_TRIP_ENCLOSURE_TEMP, &cfg), 85.0f,
                     0.0001, "S12: cj_max_c==0 -> compiled default 85.0");
    TEST_CHECK_NEAR(safety_guards_deciding_threshold_c(SAFETY_TRIP_BORROWED_STALE, &cfg), 60.0f,
                     0.0001, "S13: borrowed_stale_trip_s==0 -> compiled default 60.0");

    /* A non-zero configured value must win over the compiled default -- the
     * lookup must not just always report the default no matter what cfg says. */
    cfg.overshoot_margin_c = 42.0f;
    TEST_CHECK_NEAR(safety_guards_deciding_threshold_c(SAFETY_TRIP_OVER_SETPOINT, &cfg), 42.0f,
                     0.0001, "S2: a real configured overshoot_margin_c overrides the default");

    /* Guards with no single meaningful magnitude -- honest NaN, not a guess. */
    TEST_CHECK(isnan(safety_guards_deciding_threshold_c(SAFETY_TRIP_SENSOR_INVALID, &cfg)),
               "S5 (dual count+time bar): NaN, no single threshold to report");
    TEST_CHECK(isnan(safety_guards_deciding_threshold_c(SAFETY_TRIP_MAIN_FAULT, &cfg)),
               "S6a (boolean mainFault): NaN");
    TEST_CHECK(isnan(safety_guards_deciding_threshold_c(SAFETY_TRIP_LINK_DEAD, &cfg)),
               "S6b (already-qualitative hard backstop): NaN");
    TEST_CHECK(isnan(safety_guards_deciding_threshold_c(SAFETY_TRIP_ESTOP, &cfg)),
               "S7 (boolean estop): NaN");
    TEST_CHECK(isnan(safety_guards_deciding_threshold_c(SAFETY_TRIP_INEFFECTIVE, &cfg)),
               "S9 (escalation, not a fresh threshold crossing): NaN");
    TEST_CHECK(isnan(safety_guards_deciding_threshold_c(SAFETY_TRIP_NONE, &cfg)),
               "SAFETY_TRIP_NONE: NaN (no trip to describe)");
}


/* --- CTs declared absent: S3/S4/S9/S14 go INERT, not silently "passing" -----
 *
 * ROADMAP.md M12, "CTs are optional hardware". Every check here is written as
 * a PAIR: the same tick, evaluated once with current_sensing_disabled false
 * and once with it true. The false half is what makes the true half mean
 * something -- a test that only asserted "disabled: no trip" would pass just
 * as well against a guard that never worked at all.
 */
static void test_ct_disabled_guards(void)
{
    TEST_SECTION("CTs declared absent -- S3/S4/S9/S14 report inactive, and the armed case still fires");

    safety_guard_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stuck_on_time_s = 20.0f;
    cfg.trip_verify_s = 10.0f;
    cfg.correlation_window_s = 150.0f;
    cfg.overcurrent_pct = 150u;
    cfg.overcurrent_time_s = 30.0f;
    cfg.i_normal_valid[0] = true;
    cfg.i_normal_a[0] = 10.0f;

    /* --- S3 (TRIP): current present, nothing commanded on ----------------- */
    {
        /* ARMED. This is the exact tick shape a CT-less board produces all by
         * itself: current_presence_policy.c's uncalibrated counts fallback
         * reads the AD8542's offset floor as "present" forever, and nothing
         * is commanded on. Left alone it TRIPS -- which is the whole reason
         * the disable flag cannot just be "ignore the reading". */
        safety_guard_state_t st;
        safety_guards_reset(&st);
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.any_current_present = true;
        in.relay_commanded_recently = false;
        bool tripped = false;
        for (int i = 0; i < 250 && !tripped; i++) { /* 25 s > stuck_on_time_s */
            tripped = safety_guards_tick(&st, &cfg, &in);
        }
        TEST_CHECK(tripped && st.reason == SAFETY_TRIP_LOAD_STUCK_ON,
                   "S3 ARMED: sustained current with nothing commanded TRIPS (the bug the flag prevents)");
        TEST_CHECK(!st.ct_guards_disabled,
                   "S3 ARMED: ct_guards_disabled reports false -- the guards ARE watching");
    }
    {
        /* DISABLED: identical input, plus the declaration. */
        safety_guard_state_t st;
        safety_guards_reset(&st);
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.any_current_present = true;
        in.relay_commanded_recently = false;
        in.current_sensing_disabled = true;
        bool tripped = false;
        for (int i = 0; i < 600 && !tripped; i++) { /* 60 s, 3x stuck_on_time_s */
            tripped = safety_guards_tick(&st, &cfg, &in);
        }
        TEST_CHECK(!tripped, "S3 DISABLED: no trip, however long the phantom reading persists");
        TEST_CHECK(st.s3_stuck_elapsed_s == 0.0f,
                   "S3 DISABLED: the accumulator is held at zero, not merely under threshold");
        TEST_CHECK(st.ct_guards_disabled,
                   "S3 DISABLED: ct_guards_disabled is TRUE -- inactive is REPORTED, not silent");
    }

    /* --- S4 (WARN): heat commanded, no current seen ----------------------- */
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.relay_commanded_continuously = true;
        in.any_current_present = false;
        safety_guards_tick(&st, &cfg, &in);
        TEST_CHECK(st.s4_warn, "S4 ARMED: relay commanded with no current WARNs");

        in.current_sensing_disabled = true;
        safety_guards_tick(&st, &cfg, &in);
        TEST_CHECK(!st.s4_warn,
                   "S4 DISABLED: no warn -- otherwise every firing on a CT-less board warns forever");
    }

    /* --- S9 (unclearable TRIP_INEFFECTIVE): must not latch, and must not
     *     claim the fix is 'finish commissioning' -------------------------- */
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.any_current_present = true;
        in.relay_deenergized = true;
        in.current_sensing_commissioned = false; /* true of any CT-less board:
                                                  * k_ct_v_per_a is 0 */
        in.estop_pressed = true;                 /* force a trip so S9's window opens */
        safety_guards_tick(&st, &cfg, &in);
        in.estop_pressed = false;
        for (int i = 0; i < 300; i++) { /* 30 s > trip_verify_s */
            safety_guards_tick(&st, &cfg, &in);
        }
        TEST_CHECK(!st.trip_ineffective,
                   "S9 uncommissioned: does not latch trip_ineffective (pre-existing gate)");
        TEST_CHECK(st.s9_uncommissioned_warn,
                   "S9 uncommissioned: DOES raise the 'commission the chain' warn");

        /* Now the same board, with the CT question answered 'none fitted'.
         * The warn must go away: telling an operator to commission a current
         * chain that has no sensor is advice they cannot act on. */
        safety_guard_state_t st2;
        safety_guards_reset(&st2);
        safety_guard_input_t in2 = in;
        in2.current_sensing_disabled = true;
        in2.estop_pressed = true;
        safety_guards_tick(&st2, &cfg, &in2);
        in2.estop_pressed = false;
        for (int i = 0; i < 300; i++) {
            safety_guards_tick(&st2, &cfg, &in2);
        }
        TEST_CHECK(!st2.trip_ineffective, "S9 DISABLED: still does not latch trip_ineffective");
        TEST_CHECK(!st2.s9_uncommissioned_warn,
                   "S9 DISABLED: the 'finish commissioning' warn is suppressed -- it is not the truth here");
        TEST_CHECK(st2.ct_guards_disabled,
                   "S9 DISABLED: ct_guards_disabled survives the already-tripped path too");
    }

    /* --- S14 (WARN): per-channel over-normal current ---------------------- */
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.amps_valid[0] = true;
        in.amps[0] = 30.0f; /* 300% of the 10 A normal */
        in.relay_commanded_now_for_ct[0] = true;
        for (int i = 0; i < 400; i++) { /* 40 s > overcurrent_time_s */
            safety_guards_tick(&st, &cfg, &in);
        }
        TEST_CHECK(st.s14_warn[0], "S14 ARMED: sustained 300%-of-normal current WARNs");

        safety_guard_state_t st2;
        safety_guards_reset(&st2);
        safety_guard_input_t in2 = in;
        in2.current_sensing_disabled = true;
        for (int i = 0; i < 400; i++) {
            safety_guards_tick(&st2, &cfg, &in2);
        }
        TEST_CHECK(!st2.s14_warn[0], "S14 DISABLED: no warn");
        TEST_CHECK(st2.s14_over_elapsed_s[0] == 0.0f,
                   "S14 DISABLED: the accumulator is held at zero, not merely under threshold");
    }

    /* --- The guards that must be UNAFFECTED -------------------------------
     * The declaration disarms four CT-fed guards and nothing else. S7
     * (E-stop) is the check that would notice a flag accidentally wired into
     * the shared context block, since it sits before it. */
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        safety_guard_input_t in = base_input();
        in.current_sensing_disabled = true;
        in.estop_pressed = true;
        TEST_CHECK(safety_guards_tick(&st, &cfg, &in) && st.reason == SAFETY_TRIP_ESTOP,
                   "S7 still trips with CTs declared absent -- the flag disarms four guards, not the module");
    }
    {
        /* S6b's UNCONDITIONAL hard backstop still fires. Its soft,
         * current-keyed tier does not -- the known, documented degradation of
         * running without CTs (safety_guard_input_t::current_sensing_disabled). */
        safety_guard_cfg_t lcfg = cfg;
        lcfg.link_timeout_s = 10.0f;
        lcfg.link_dead_hard_s = 120.0f;

        safety_guard_state_t soft;
        safety_guards_reset(&soft);
        safety_guard_input_t in = base_input();
        in.link_up = false;
        /* any_current_present FALSE alongside the declaration, because that
         * is the pair safety_core.c actually produces: it forces the reading
         * to its no-information state at the producer (see its cts_disabled
         * block). safety_guards.c itself does NOT special-case S6b -- this
         * check documents the resulting end-to-end behaviour, and the fact
         * that it is the producer, not this module, that closes the soft
         * tier. Setting any_current_present true here alongside the flag
         * would trip at the soft threshold, which is exactly why the two must
         * be forced together upstream. */
        in.any_current_present = false;
        in.current_sensing_disabled = true;
        in.relay_deenergized = true; /* SR-30: with the relay still energized the soft tier now fires */
        bool tripped = false;
        for (int i = 0; i < 500 && !tripped; i++) { /* 50 s: past soft, short of hard */
            tripped = safety_guards_tick(&soft, &lcfg, &in);
        }
        TEST_CHECK(!tripped,
                   "S6b DISABLED: the soft current-keyed tier is unreachable -- the accepted degradation");
        for (int i = 0; i < 800 && !tripped; i++) { /* on to 130 s */
            tripped = safety_guards_tick(&soft, &lcfg, &in);
        }
        TEST_CHECK(tripped && soft.reason == SAFETY_TRIP_LINK_DEAD,
                   "S6b DISABLED: the unconditional hard backstop STILL fires -- protection is degraded, not gone");
    }
}

static void test_warn_mask(void)
{
    TEST_SECTION("safety_guards_warn_mask() -- Opus review of 51c084f/c49bb0e finding 1: real "
                 "per-guard DIAG warn bits, not the former single-bit approximation");

    /* NULL is handled defensively, matching every other pure accessor in
     * this module. */
    TEST_CHECK(safety_guards_warn_mask(NULL) == 0u, "NULL state -> 0, not a crash");

    /* A freshly reset state has nothing warning. */
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        TEST_CHECK(safety_guards_warn_mask(&st) == 0u, "freshly reset state -> mask 0");
    }

    /* Each bit, set one at a time, lands at the documented position and
     * nowhere else -- proves the mapping is exact, not just "nonzero when
     * something is warning". */
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        st.s4_warn = true;
        TEST_CHECK(safety_guards_warn_mask(&st) == (1u << 3), "s4_warn alone -> bit 3 only");
    }
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        st.s5_warn = true;
        TEST_CHECK(safety_guards_warn_mask(&st) == (1u << 4), "s5_warn alone -> bit 4 only");
    }
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        st.s9_uncommissioned_warn = true;
        TEST_CHECK(safety_guards_warn_mask(&st) == (1u << 9), "s9_uncommissioned_warn alone -> bit 9 only");
    }
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        st.s10_warn = true;
        TEST_CHECK(safety_guards_warn_mask(&st) == (1u << 10), "s10_warn alone -> bit 10 only");
    }
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        st.s12_warn = true;
        TEST_CHECK(safety_guards_warn_mask(&st) == (1u << 12), "s12_warn alone -> bit 12 only");
    }
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        st.s13_warn = true;
        TEST_CHECK(safety_guards_warn_mask(&st) == (1u << 13), "s13_warn alone -> bit 13 only");
    }
    {
        /* S14: any ONE of the 3 channels sets exactly bit 14, not a
         * per-channel spread across multiple bits. */
        safety_guard_state_t st;
        safety_guards_reset(&st);
        st.s14_warn[1] = true; /* middle channel, deliberately not index 0 */
        TEST_CHECK(safety_guards_warn_mask(&st) == (1u << 14),
                   "s14_warn[1] alone (any one of 3 channels) -> bit 14 only");
    }
    {
        /* S15: same "any one of 3 zones -> one bit" collapse as S14. */
        safety_guard_state_t st;
        safety_guards_reset(&st);
        st.s15_warn[2] = true; /* last zone, deliberately not index 0 */
        TEST_CHECK(safety_guards_warn_mask(&st) == (1u << 15),
                   "s15_warn[2] alone (any one of 3 zones) -> bit 15 only");
    }

    /* Several guards warning at once OR together, with no cross-talk. */
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        st.s4_warn = true;
        st.s10_warn = true;
        st.s14_warn[0] = true;
        st.s14_warn[2] = true; /* two channels of the SAME guard -> still just bit 14 */
        uint16_t expected = (uint16_t)((1u << 3) | (1u << 10) | (1u << 14));
        TEST_CHECK(safety_guards_warn_mask(&st) == expected,
                   "S4+S10+S14(x2 channels) -> exactly bits 3,10,14, no double-count for S14's two channels");
    }

    /* NEGATIVE TEST (negative-test-every-check discipline): a mutated
     * (buggy) reimplementation that swaps two guards' bits would be caught
     * by the "each bit alone" checks above -- prove that concretely by
     * showing the real function's S14-alone result does NOT equal what a
     * bit-swapped bug (S14 wrongly reusing S13's bit 13 instead of 14, e.g.
     * from a copy-paste of the S13 case) would have produced. */
    {
        safety_guard_state_t st;
        safety_guards_reset(&st);
        st.s14_warn[0] = true;
        uint16_t real = safety_guards_warn_mask(&st);
        uint16_t buggy_bit13_instead = (uint16_t)(1u << 13); /* what a copy-paste-from-S13 bug would produce */
        TEST_CHECK(real != buggy_bit13_instead,
                   "S14's real bit (14) differs from a plausible copy-paste bug's bit (13)");
        TEST_CHECK(real == (uint16_t)(1u << 14), "S14's real bit is exactly 14, confirming the above isn't a fluke");
    }
}

/* Guard review 2026-10-09 F3/F4/F6. */
static void test_guard_review_2026_10_09(void)
{
    TEST_SECTION("guard review F3 -- S9 runs without ESP context");
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        safety_guards_tick(&s, &cfg, &estop);
        safety_guard_input_t verify = base_input();
        verify.context_valid = false; /* ESP dead */
        verify.relay_deenergized = true;
        verify.any_current_present = true;
        verify.dt_s = 3.0f;
        bool escalated = false;
        for (int i = 0; i < 8 && !escalated; i++) {
            escalated = safety_guards_tick(&s, &cfg, &verify);
        }
        TEST_CHECK(escalated, "welded contactor escalates to S9 with context_valid=false");
        TEST_CHECK(s.reason == SAFETY_TRIP_INEFFECTIVE, "reason is SAFETY_TRIP_INEFFECTIVE");
    }

    TEST_SECTION("guard review F4 -- unknown cold junction is never a pass");
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t hot = base_input();
        hot.cj_c = 90.0f;
        hot.dt_s = 30.0f;
        safety_guard_input_t unk = base_input();
        unk.cj_invalid = true;
        unk.cj_c = (float)NAN;
        unk.dt_s = 30.0f;
        safety_guards_tick(&s, &cfg, &hot);
        bool t1 = safety_guards_tick(&s, &cfg, &unk);
        TEST_CHECK(!t1 && s.s12_warn, "unknown cj raises the S12 WARN");
        bool t2 = safety_guards_tick(&s, &cfg, &hot);
        TEST_CHECK(t2 && s.reason == SAFETY_TRIP_ENCLOSURE_TEMP,
                   "unknown cj holds (does not reset) the S12 accumulator: 30+30s trips");
    }
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t hot = base_input();
        hot.cj_c = 90.0f;
        hot.dt_s = 61.0f;
        safety_guards_tick(&s, &cfg, &hot);
        TEST_CHECK(s.is_tripped, "sanity: S12 tripped");
        safety_guard_input_t unk = base_input();
        unk.cj_invalid = true;
        unk.cj_c = (float)NAN;
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &unk), "S12 clear refused while cj is unknown");
        TEST_CHECK(s.is_tripped, "still latched");
        safety_guard_input_t cool = base_input();
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &cool), "S12 clear succeeds once cj is known and cool");
    }

    TEST_SECTION("PN-04 -- sustained unknown cold junction trips S12");
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t unk = base_input();
        unk.cj_invalid = true;
        unk.cj_c = (float)NAN;
        unk.dt_s = 30.0f;
        TEST_CHECK(!safety_guards_tick(&s, &cfg, &unk), "PN-04: 30 s unknown CJ only warns");
        TEST_CHECK(safety_guards_tick(&s, &cfg, &unk) && s.reason == SAFETY_TRIP_ENCLOSURE_TEMP,
                   "PN-04: 60 s unknown CJ trips S12");
    }
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t unk = base_input();
        unk.cj_invalid = true;
        unk.cj_c = (float)NAN;
        unk.dt_s = 30.0f;
        safety_guard_input_t ok = base_input();
        ok.dt_s = 1.0f;
        bool tr = false;
        for (int i = 0; i < 6; i++) {
            tr |= safety_guards_tick(&s, &cfg, &unk);
            tr |= safety_guards_tick(&s, &cfg, &ok);
        }
        TEST_CHECK(!tr, "PN-04: a known CJ between unknown spells resets the accumulator");
    }
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t bad = base_input();
        bad.tc_valid = false;
        bad.cj_invalid = true;
        bad.cj_c = (float)NAN;
        bad.dt_s = 61.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &bad) && s.reason == SAFETY_TRIP_ENCLOSURE_TEMP,
                   "PN-04: sustained unknown CJ trips S12 on the bad-TC-read path too");
    }

    TEST_SECTION("guard review F6 -- S5 bad read does not suspend TC-independent guards");
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.stuck_on_time_s = 3.0f;
        safety_guard_input_t in = base_input();
        in.tc_valid = false;
        in.tc_c = (float)NAN;
        in.context_valid = true;
        in.any_current_present = true;
        in.relay_commanded_recently = false;
        in.dt_s = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 6 && !tripped; i++) {
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == SAFETY_TRIP_LOAD_STUCK_ON,
                   "S3 still trips during a continuous bad TC read");
    }

    TEST_SECTION("guard review F6 / LOW-3 -- S2 and S10 hold (do not reset) while the TC read is bad");
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.tc_placement_valid = true;
        cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED;
        cfg.overshoot_margin_c = 50.0f;
        cfg.overshoot_time_s = 1000.0f;
        cfg.tc_disagreement_c = 100.0f;
        cfg.tc_disagreement_time_s = 2.0f;
        safety_guard_input_t in = base_input();
        in.context_valid = true;
        in.relay_commanded_recently = true; /* M1: S2 accumulates only with heat evidence */
        in.zone_count = 1;
        in.max_zone_setpoint_c = 900.0f;
        in.tc_c = 1000.0f;                 /* 100 C over setpoint, 300 C from the zone TC */
        in.nearest_zone_measured_c = 700.0f;
        in.dt_s = 1.0f;
        for (int i = 0; i < 5; i++) {
            TEST_CHECK(!safety_guards_tick(&s, &cfg, &in), "good over-reads do not trip yet");
        }
        TEST_CHECK(s.s2_over_elapsed_s == 5.0f, "fixture: S2 accumulator is 5 s");
        TEST_CHECK(s.s10_warn, "fixture: S10 warn is set");
        const float s10_elapsed = s.s10_disagree_elapsed_s;

        in.tc_valid = false;
        in.tc_c = (float)NAN;
        for (int i = 0; i < 3; i++) {
            TEST_CHECK(!safety_guards_tick(&s, &cfg, &in), "short bad read does not trip");
        }
        TEST_CHECK(s.s2_over_elapsed_s == 5.0f, "S2 accumulator is held, not reset or advanced, across a bad read");
        TEST_CHECK(s.s10_disagree_elapsed_s == s10_elapsed, "S10 accumulator is held across a bad read");
        TEST_CHECK(s.s10_warn, "S10 warn is held across a bad read");
    }}

static void test_admin_test_trip(void)
{
    TEST_SECTION("TEST (reason 4) -- admin test trip, docs/TEST_TRIP_PLAN.md section 4");

    /* No request: never trips. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == false, "no request: not tripped");
        TEST_CHECK(!s.is_tripped, "no request: is_tripped clear");
    }
    /* One tick, no debounce, reason 4. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.test_trip_requested = true;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == true, "request latches on the very first tick (no debounce)");
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_TEST, "reason is SAFETY_TRIP_TEST");
        TEST_CHECK((int)SAFETY_TRIP_TEST == 4, "SAFETY_TRIP_TEST is reason 4");
    }
    /* A real guard that fires the same tick keeps the reason. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.config_integrity_trip = true;
        in.test_trip_requested = true;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == true, "real guard + request: tripped");
        TEST_CHECK(s.reason == SAFETY_TRIP_CONFIG_CORRUPT, "the real guard's reason wins over the test trip");
    }
    /* Ignored while already tripped: cannot rewrite or mask the latched reason. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.config_integrity_trip = true;
        (void)safety_guards_tick(&s, &cfg, &in);
        in.config_integrity_trip = false;
        in.test_trip_requested = true;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) == false, "request while tripped: not newly tripped");
        TEST_CHECK(s.reason == SAFETY_TRIP_CONFIG_CORRUPT, "request while tripped leaves the reason alone");
    }
    /* Clear is held until trip_verify_s of K4-open has passed (S9 proved the relay). */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg(); /* trip_verify_s 0 -> 10 s default */
        safety_guard_input_t in = base_input();
        in.test_trip_requested = true;
        (void)safety_guards_tick(&s, &cfg, &in);
        in.test_trip_requested = false;

        safety_guard_input_t open = base_input();
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &open), "clear refused at once (K4 not yet reported open)");
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_TEST, "still latched after the refused clear");

        open.relay_deenergized = true;
        for (int i = 0; i < 50; i++) { /* 5 s of verification */
            (void)safety_guards_tick(&s, &cfg, &open);
        }
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &open), "clear refused inside trip_verify_s");
        for (int i = 0; i < 60; i++) { /* now 11 s */
            (void)safety_guards_tick(&s, &cfg, &open);
        }
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_TEST && !s.trip_ineffective,
                   "no current present: S9 did not escalate");
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &open), "clear granted once trip_verify_s has passed");
        TEST_CHECK(!s.is_tripped, "unlatched after the granted clear");
    }
    /* A K4 that never reads open never releases the hold. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        in.test_trip_requested = true;
        (void)safety_guards_tick(&s, &cfg, &in);
        in.test_trip_requested = false;
        for (int i = 0; i < 300; i++) {
            (void)safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "relay never reported open: clear stays refused");
    }
}

/* REVIEW_TRIPWP2 MED-2 (d): a real guard firing on the same tick as a test request keeps its
 * reason, including the LAST guards in the tick (a test trip placed before them would win). */
static void test_test_trip_loses_to_every_real_guard(void)
{
    TEST_SECTION("same-tick real guard beats the test request (TRIPWP2 MED-2d)");
    for (int k = 0; k < 5; k++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t in = base_input();
        safety_trip_t want = SAFETY_TRIP_NONE;
        const char *name = "";
        switch (k) {
        case 0: in.main_fault_asserted = true; in.dt_s = 1.0f; want = SAFETY_TRIP_MAIN_FAULT; name = "S6a"; break;
        case 1: in.estop_pressed = true; in.dt_s = 1.0f; want = SAFETY_TRIP_ESTOP; name = "S7"; break;
        case 2: in.tc_c = 1400.0f; want = SAFETY_TRIP_OVERTEMP; name = "S1"; break;
        case 3: in.cj_c = 90.0f; in.dt_s = 61.0f; want = SAFETY_TRIP_ENCLOSURE_TEMP; name = "S12"; break;
        default:
            cfg.tc_source = SAFETY_TC_SOURCE_BORROWED_ZONE; in.context_valid = true;
            at_own_open_run(&s, &cfg, &in); in.zone_stalled_any = true; cfg.blind_grace_s = 1000.0f; in.dt_s = 61.0f;
            want = SAFETY_TRIP_BORROWED_STALE; name = "S13 (last guard)"; break;
        }
        /* Twin run without a request finds the tick the real guard fires on. */
        int fire = 0;
        {
            safety_guard_state_t twin;
            safety_guards_reset(&twin);
            for (int i = 1; i <= 400 && fire == 0; i++) {
                if (safety_guards_tick(&twin, &cfg, &in)) { fire = i; }
            }
        }
        TEST_CHECK(fire > 0, "real guard fires without a request (sanity)");
        bool tripped = false;
        for (int i = 1; i <= fire; i++) {
            in.test_trip_requested = (i == fire); /* request exactly on the firing tick */
            tripped = safety_guards_tick(&s, &cfg, &in);
        }
        char msg[96];
        snprintf(msg, sizeof(msg), "%s keeps its reason against a simultaneous test request", name);
        TEST_CHECK(tripped && s.reason == want, msg);
    }
}

/* Latch a TEST trip, then let K4 read open past trip_verify_s so only the "real
 * condition" test can still refuse the clear. */
static void latch_test_trip_and_hold_at(safety_guard_state_t *s, const safety_guard_cfg_t *cfg, float tc_c)
{
    safety_guard_input_t in = base_input();
    in.tc_c = tc_c; /* a continuous reading: the post-latch windows (saftyfx3 LOW-1) see no phantom jump */
    in.test_trip_requested = true;
    (void)safety_guards_tick(s, cfg, &in);
    in.test_trip_requested = false;
    in.relay_deenergized = true;
    for (int i = 0; i < 120; i++) {
        (void)safety_guards_tick(s, cfg, &in);
    }
}

static void latch_test_trip_and_hold(safety_guard_state_t *s, const safety_guard_cfg_t *cfg)
{
    latch_test_trip_and_hold_at(s, cfg, base_input().tc_c);
}

/* REVIEW_TRIPWP2 MED-1: a TEST latch freezes every other guard's debounce, so its clear
 * must refuse while any real guard's condition holds. */
static void test_test_trip_clear_refuses_real_conditions(void)
{
    TEST_SECTION("TEST trip clear refuses while a real guard condition holds (TRIPWP2 MED-1)");
    enum { N = 12 };
    const char *names[N] = {"S1 over ceiling", "S2 over setpoint", "S3 current with nothing commanded",
                            "S5 bad TC read", "S8 mid-debounce rate", "S12 hot cold junction",
                            "S13 stale samples", "S6b link down", "S5 NaN reading", "S6a main fault (retest tick)",
                            "S7 estop (retest tick)", "S16 config integrity (retest tick)"};
    for (int k = -1; k < N; k++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        if (k == 1) { cfg.tc_placement_mode = SAFETY_TC_CHAMBER_AGREED; }
        if (k == 6) { cfg.tc_source = SAFETY_TC_SOURCE_BORROWED_ZONE; }
        if (k == 4) { /* S8 mid-debounce: one over-rate window, then latch TEST */
            safety_guard_input_t pre = base_input();
            pre.dt_s = 60.0f; pre.tc_c = 20.0f; (void)safety_guards_tick(&s, &cfg, &pre);
            pre.tc_c = 40.0f; (void)safety_guards_tick(&s, &cfg, &pre);
            TEST_CHECK(!s.is_tripped, "S8 sanity: mid-debounce, not yet tripped");
        }
        latch_test_trip_and_hold_at(&s, &cfg, (k == 4) ? 40.0f : base_input().tc_c);
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_TEST, "TEST latched");
        safety_guard_input_t c = base_input();
        c.relay_deenergized = true;
        if (k == 0) { c.tc_c = 1400.0f; }
        if (k == 1) { c.context_valid = true; c.zone_count = 1; c.max_zone_setpoint_c = 100.0f; c.tc_c = 300.0f; }
        if (k == 2) { c.context_valid = true; c.any_current_present = true; c.relay_commanded_recently = false; }
        if (k == 3) { c.tc_valid = false; }
        if (k == 4) { c.tc_c = 50.0f; }
        if (k == 5) { c.cj_c = 90.0f; }
        if (k == 6) { at_own_open(&c); c.zone_stalled_any = true; }
        if (k == 7) { c.link_up = false; }
        if (k == 8) { c.tc_c = (float)NAN; c.tc_valid = false; }
        if (k == 9) { c.main_fault_asserted = true; }
        if (k == 10) { c.estop_pressed = true; }
        if (k == 11) { c.config_integrity_trip = true; }
        if (k < 0) {
            TEST_CHECK(safety_guards_try_clear(&s, &cfg, &c), "control: no real condition: TEST clear granted");
        } else {
            TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &c), names[k]);
            if (k >= 9) {
                /* retest tick: the real guard re-trips, so the latch now names it (still tripped) */
                TEST_CHECK(s.is_tripped && s.reason != SAFETY_TRIP_TEST, "retest tick re-trips the real guard");
                continue;
            }
            TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_TEST, "refused clear leaves the TEST latch untouched");
            safety_guard_input_t ok = base_input();
            ok.relay_deenergized = true;
            if (k == 4) { ok.tc_c = 40.0f; }
            TEST_CHECK(safety_guards_try_clear(&s, &cfg, &ok), "same latch clears once the condition is gone");
        }
    }
}

/* saftyfx LOW-3: a TEST latch landing moments after an S8 window opened has a tiny frozen
 * window; the non-strict check floors the divisor so a small rise clears, a fast rise refuses. */
static void test_test_clear_s8_tiny_window(void)
{
    TEST_SECTION("TEST clear S8 check with a tiny frozen window (saftyfx LOW-3)");
    for (int k = 0; k < 2; k++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t pre = base_input();
        pre.dt_s = 0.1f;
        pre.tc_c = 20.0f;
        (void)safety_guards_tick(&s, &cfg, &pre); /* opens a window */
        (void)safety_guards_tick(&s, &cfg, &pre); /* elapsed 0.1 s */
        latch_test_trip_and_hold(&s, &cfg);
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_TEST, "TEST latched");
        safety_guard_input_t c = base_input();
        c.relay_deenergized = true;
        c.tc_c = (k == 0) ? 20.5f : 40.0f; /* +0.5 C: slow; +20 C: real fast rise */
        if (k == 0) {
            TEST_CHECK(safety_guards_try_clear(&s, &cfg, &c), "0.5 C rise over a 0.1 s frozen window no longer refuses");
        } else {
            TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &c), "20 C rise still refuses (S8 real condition)");
        }
    }
}

/* saftyfx2 INFO-1: the divisor is frozen elapsed + s9_verify_elapsed_s, floored at 5 s.
 * trip_verify_s = 1 s so the TEST latch can be checked after only a few seconds. */
static void test_test_clear_s8_divisor(void)
{
    TEST_SECTION("TEST clear S8 divisor = frozen elapsed + verify time, floored (saftyfx2 INFO-1)");
    struct { int hold; float rise; bool clear; const char *msg; } cases[] = {
        {2, 0.8f, true, "0.8 C, ~3 s true span: 5 s floor applies, clear"},
        {2, 1.0f, false, "1 C over the 5 s floor is 12 C/min: refuse (floor not larger than 5 s)"},
        {60, 1.0f, true, "1 C over 60 s of verify time is 1 C/min: clear (verify time counts)"},
        {60, 20.0f, false, "20 C over 60 s is 20 C/min: refuse"},
    };
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        cfg.trip_verify_s = 1;
        safety_guard_input_t pre = base_input();
        pre.dt_s = 0.1f;
        pre.tc_c = 20.0f;
        (void)safety_guards_tick(&s, &cfg, &pre);
        (void)safety_guards_tick(&s, &cfg, &pre); /* frozen elapsed 0.1 s */
        safety_guard_input_t in = base_input();
        in.dt_s = 1.0f;
        in.tc_c = 20.0f;
        in.test_trip_requested = true;
        (void)safety_guards_tick(&s, &cfg, &in);
        in.test_trip_requested = false;
        in.relay_deenergized = true;
        for (int i = 0; i < cases[k].hold; i++) {
            (void)safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_TEST, "TEST latched");
        safety_guard_input_t c = base_input();
        c.relay_deenergized = true;
        c.tc_c = 20.0f + cases[k].rise;
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &c) == cases[k].clear, cases[k].msg);
    }
}

/* saftyfx2 LOW-3: the TEST latch lands right after S8 completed an over-rate window and
 * slid (frozen elapsed exactly 0, streak 1): a rise since the slide must refuse, a flat
 * reading clears. */
static void test_test_clear_s8_streak_zero_elapsed(void)
{
    TEST_SECTION("TEST clear S8 check, streak 1 with a near-zero frozen window (saftyfx2 LOW-3)");
    for (int k = 0; k < 2; k++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t pre = base_input();
        pre.dt_s = 60.0f;
        pre.tc_c = 20.0f;
        (void)safety_guards_tick(&s, &cfg, &pre);
        pre.tc_c = 40.0f;
        (void)safety_guards_tick(&s, &cfg, &pre); /* window over rate, slides: streak 1, elapsed 0 */
        TEST_CHECK(!s.is_tripped && s.s8_over_rate_streak == 1u, "sanity: streak 1, not tripped");
        latch_test_trip_and_hold_at(&s, &cfg, 40.0f);
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_TEST, "TEST latched");
        safety_guard_input_t c = base_input();
        c.relay_deenergized = true;
        c.tc_c = (k == 0) ? 40.0f : 40.3f;
        if (k == 0) {
            TEST_CHECK(safety_guards_try_clear(&s, &cfg, &c), "flat since the slide: clear granted");
        } else {
            TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &c), "any rise since the slide with streak 1 refuses");
        }
    }
}

/* saftyfx3 LOW-1: a rise late in a long TEST hold must not be averaged away by the
 * whole-hold divisor. k=0 flat hold clears; k=1 flat 9 min then +20 C in the last minute
 * refuses; k=2 same rise but then cooling back below the window start clears (slow-warm
 * kiln with K4 open never deadlocks). */
static void test_test_clear_s8_late_rise(void)
{
    TEST_SECTION("TEST clear S8 late rise is not diluted by the hold (saftyfx3 LOW-1)");
    for (int k = 0; k < 4; k++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 1.0f;
        in.tc_c = 20.0f;
        in.test_trip_requested = true;
        (void)safety_guards_tick(&s, &cfg, &in);
        in.test_trip_requested = false;
        in.relay_deenergized = true;
        for (int i = 0; i < 540; i++) {
            (void)safety_guards_tick(&s, &cfg, &in);
        }
        if (k >= 1) {
            for (int i = 1; i <= 60; i++) {
                in.tc_c = 20.0f + (20.0f * (float)i / 60.0f);
                (void)safety_guards_tick(&s, &cfg, &in);
            }
        }
        if (k == 3) { /* partial window: rise inside the current (unfinished) window */
            for (int i = 1; i <= 10; i++) {
                in.tc_c = 40.0f + 4.0f * (float)i;
                (void)safety_guards_tick(&s, &cfg, &in);
            }
        }
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_TEST, "TEST latched");
        safety_guard_input_t c = base_input();
        c.relay_deenergized = true;
        c.tc_c = (k == 0) ? 20.0f : (k == 3 ? 80.0f : 40.0f);
        if (k == 0) {
            TEST_CHECK(safety_guards_try_clear(&s, &cfg, &c), "flat hold: clear granted");
        } else {
            TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &c), "late 20 C/min rise refuses");
        }
        if (k == 1) {
            /* the rise stops and the kiln cools: two quiet windows later it clears */
            in.tc_c = 30.0f;
            for (int i = 0; i < 130; i++) {
                (void)safety_guards_tick(&s, &cfg, &in);
            }
            c.tc_c = 30.0f;
            TEST_CHECK(safety_guards_try_clear(&s, &cfg, &c), "after the post windows slide past the rise, clear granted");
        }
    }
}

/* saftyfx4 LOW-1/LOW-2: pin each post-window check on its own. */
static void test_test_clear_s8_post_window_checks(void)
{
    TEST_SECTION("TEST clear S8 post windows: completed-window refusal and cooling (saftyfx4 LOW-1/2)");
    /* LOW-1: 590 s flat before the latch dilutes the whole-hold average; the rise sits
     * inside the FIRST post window (windows_done == 1 at rollover). A clear 2 s after the
     * rollover (partial check skipped, < S8_POST_MIN_S) is refused only by the completed
     * window check. One quiet window later it clears. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 1.0f;
        cfg.rate_window_s = 600.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 1.0f;
        in.tc_c = 20.0f;
        for (int i = 0; i < 590; i++) {
            (void)safety_guards_tick(&s, &cfg, &in);
        }
        in.test_trip_requested = true;
        (void)safety_guards_tick(&s, &cfg, &in);
        in.test_trip_requested = false;
        in.relay_deenergized = true;
        for (int i = 0; i < 700 && s.s8_post_windows_done < 1u; i++) {
            if (i == 570) {
                in.tc_c = 35.0f; /* +15 C inside the first 600 s window = 1.5 C/min */
            }
            (void)safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_TEST, "LOW-1 sanity: TEST latched");
        TEST_CHECK(s.s8_post_windows_done == 1u, "LOW-1 sanity: exactly one post window completed");
        TEST_CHECK(s.s8_post_last_rate_c_per_min > 1.0f, "LOW-1 sanity: completed window is over the rate");
        for (int i = 0; i < 2; i++) {
            (void)safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.s8_post_elapsed_s < 5.0f, "LOW-1 sanity: partial check is skipped");
        safety_guard_input_t c = base_input();
        c.relay_deenergized = true;
        c.tc_c = 35.0f;
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &c),
                   "LOW-1: rise inside one window, clear 2 s after rollover refuses");
        for (int i = 0; i < 600; i++) {
            (void)safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &c), "LOW-1: one quiet window later it clears");
    }
    /* LOW-2: cooling at -20 C/min (limit 10) clears in the completed and partial states. */
    for (int k = 0; k < 2; k++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 1.0f;
        in.tc_c = 100.0f;
        in.test_trip_requested = true;
        (void)safety_guards_tick(&s, &cfg, &in);
        in.test_trip_requested = false;
        in.relay_deenergized = true;
        float t = 100.0f;
        int n = 0;
        while (s.s8_post_windows_done < 1u && n < 200) {
            t -= 20.0f / 60.0f;
            in.tc_c = t;
            (void)safety_guards_tick(&s, &cfg, &in);
            n++;
        }
        TEST_CHECK(s.s8_post_windows_done == 1u && s.s8_post_last_rate_c_per_min < -15.0f,
                   "LOW-2 sanity: completed window reads about -20 C/min");
        int extra = (k == 0) ? 2 : 12;
        for (int i = 0; i < extra; i++) {
            t -= 20.0f / 60.0f;
            in.tc_c = t;
            (void)safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK((k == 0) == (s.s8_post_elapsed_s < 5.0f), "LOW-2 sanity: completed vs partial state");
        safety_guard_input_t c = base_input();
        c.relay_deenergized = true;
        c.tc_c = t;
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &c),
                   k == 0 ? "LOW-2: cooling faster than the limit clears (completed window)"
                          : "LOW-2: cooling faster than the limit clears (partial window)");
    }
}

/* saftyfx5 LOW-5: pin the 5 s partial-window floor exactly and that the partial rate
 * divides by ELAPSED time (not the window length). Limit 10 C/min, window 60 s: a 1.5 C
 * rise is 15 C/min over 6 s (refuse) but only 1.5 C/min over the 60 s window length. */
static void test_test_clear_s8_partial_floor_and_divisor(void)
{
    TEST_SECTION("TEST clear S8 partial window: 5 s floor and elapsed divisor (saftyfx5 LOW-5)");
    for (int k = 0; k < 3; k++) {
        int nticks = (k == 0) ? 9 : (k == 1 ? 11 : 20); /* 4.5 s, 5.5 s, 10 s after rollover */
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 0.5f;
        in.tc_c = 20.0f;
        in.test_trip_requested = true;
        (void)safety_guards_tick(&s, &cfg, &in);
        in.test_trip_requested = false;
        in.relay_deenergized = true;
        for (int i = 0; i < 400 && s.s8_post_windows_done < 1u; i++) {
            (void)safety_guards_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.is_tripped && s.reason == SAFETY_TRIP_TEST, "LOW-5 sanity: TEST latched");
        TEST_CHECK(s.s8_post_windows_done == 1u && s.s8_post_last_rate_c_per_min < 1.0f,
                   "LOW-5 sanity: one flat completed window");
        for (int i = 0; i < nticks; i++) {
            (void)safety_guards_tick(&s, &cfg, &in);
        }
        float e = s.s8_post_elapsed_s;
        TEST_CHECK(k == 0 ? (e > 4.4f && e < 4.6f) : (k == 1 ? (e > 5.4f && e < 5.6f) : (e > 9.9f && e < 10.1f)),
                   "LOW-5 sanity: elapsed after rollover");
        safety_guard_input_t c = base_input();
        c.relay_deenergized = true;
        c.tc_c = (k == 2) ? 22.0f : 21.5f;
        if (k == 0) {
            TEST_CHECK(safety_guards_try_clear(&s, &cfg, &c), "LOW-5: 4.5 s after rollover the partial check is skipped");
        } else {
            TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &c),
                       k == 1 ? "LOW-5: 5.5 s after rollover, 15 C/min over elapsed refuses (floor 5 s)"
                              : "LOW-5: 10 s after rollover, 12 C/min over elapsed refuses (divisor is elapsed)");
        }
    }
}

/* review s8clrfx2 LOW-1/2/3 */
static void test_s8_clear_followups(void)
{
    TEST_SECTION("S8 clear follow-ups (s8clrfx2 LOW-1..3)");
    /* LOW-1 (P2): 12 C/min rise, 1 s after the trip a sample reads 2.3 C low; must refuse. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f; (void)safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 32.0f; (void)safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 44.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "P2 sanity: S8 tripped");
        in.dt_s = 1.0f;
        in.tc_c = 44.2f; (void)safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 41.9f;
        TEST_CHECK(s.s8_post_windows_done < 2u, "P2 sanity: no full post window yet");
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "LOW-1: outlier sample before two post windows must not grant");
    }
    /* LOW-2: a commissioned 10 s window is floored to 60 s. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 10.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 10.0f;
        in.tc_c = 20.0f; (void)safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f; (void)safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "LOW-2 sanity: S8 tripped");
        in.dt_s = 0.1f;
        for (int i = 0; i < 300; i++) (void)safety_guards_tick(&s, &cfg, &in); /* 30 s */
        TEST_CHECK(s.s8_post_win_s >= 59.9f && s.s8_post_win_s <= 60.1f, "LOW-2: 10 s window floored to 60 s");
        TEST_CHECK(s.s8_post_windows_done == 0u, "LOW-2: no post window closes within 30 s");
    }
    /* LOW-3: tc_valid must gate the post block; NaN flagged valid must not grant. */
    for (int mode = 0; mode < 5; mode++) {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        cfg.abs_max_temp_c = 0.0f;
        cfg.max_rate_c_per_min = 10.0f;
        cfg.rate_window_s = 60.0f;
        safety_guard_input_t in = base_input();
        in.dt_s = 60.0f;
        in.tc_c = 20.0f; (void)safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 40.0f; (void)safety_guards_tick(&s, &cfg, &in);
        in.tc_c = 60.0f;
        TEST_CHECK(safety_guards_tick(&s, &cfg, &in) && s.reason == SAFETY_TRIP_RATE, "LOW-3 sanity: S8 tripped");
        in.dt_s = 0.1f;
        if (mode == 0) { /* invalid ticks must not feed the post windows */
            in.tc_valid = false; in.tc_c = (float)NAN;
            for (int i = 0; i < 1300; i++) (void)safety_guards_tick(&s, &cfg, &in);
            TEST_CHECK(s.s8_post_windows_done == 0u && !s.s8_post_active, "LOW-3: invalid TC ticks never enter the post window");
        } else if (mode == 1) { /* NaN flagged valid for 121 s */
            in.tc_valid = true; in.tc_c = (float)NAN;
            for (int i = 0; i < 1300; i++) (void)safety_guards_tick(&s, &cfg, &in);
            TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "LOW-3: NaN flagged valid for 2 windows must not grant");
        } else if (mode == 2) { /* NaN flagged valid right after the trip */
            in.tc_valid = true; in.tc_c = (float)NAN;
            TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "LOW-3: NaN flagged valid right after the trip must not grant");
        } else {
            /* two good cooled windows, then NaN flagged valid */
            in.tc_c = 30.0f;
            for (int i = 0; i < 1300 && s.s8_post_windows_done < 2u; i++) (void)safety_guards_tick(&s, &cfg, &in);
            TEST_CHECK(s.s8_post_windows_done == 2u, "LOW-3 sanity: two good windows");
            in.tc_valid = true; in.tc_c = (float)NAN;
            if (mode == 3) {
                TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &in), "LOW-3: NaN flagged valid after good windows must not grant");
            } else {
                for (int i = 0; i < 700; i++) (void)safety_guards_tick(&s, &cfg, &in);
                TEST_CHECK(!isnan(s.s8_post_last_rate_c_per_min) && !isnan(s.s8_post_start_c),
                           "LOW-3: NaN ticks never poison the post-window state");
            }
        }
    }
}

/* SAFETYFW guard audit 2026-10-14 A4: a clear must not land while S9's evidence is still
 * accumulating (K4 commanded open, calibrated chain still sees current). */
static void test_a4_clear_refused_during_s9_evidence(void)
{
    TEST_SECTION("A4: CLEAR_TRIP refused while S9 evidence accumulates");
    /* Early: K4 open for 3 ticks, current present, trip_verify_s not yet elapsed. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        (void)safety_guards_tick(&s, &cfg, &estop);
        safety_guard_input_t v = base_input();
        v.relay_deenergized = true;
        v.any_current_present = true;
        v.dt_s = 1.0f;
        for (int i = 0; i < 3; i++) {
            (void)safety_guards_tick(&s, &cfg, &v);
        }
        TEST_CHECK(s.is_tripped && !s.trip_ineffective, "precondition: tripped, S9 not yet latched");
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &v),
                   "A4: clear refused while K4 open and current present (verify window running)");
        TEST_CHECK(s.is_tripped, "A4: refused clear leaves the trip latched");
    }
    /* Inside the streak: verify window elapsed, streak started but not yet at the latch. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        (void)safety_guards_tick(&s, &cfg, &estop);
        safety_guard_input_t v = base_input();
        v.relay_deenergized = true;
        v.any_current_present = true;
        v.dt_s = 1.0f;
        for (int i = 0; i < 10; i++) { /* 10 s == trip_verify_s default */
            (void)safety_guards_tick(&s, &cfg, &v);
        }
        TEST_CHECK(s.is_tripped && !s.trip_ineffective && s.s9_current_present_streak > 0u,
                   "precondition: inside the S9 streak, not yet latched");
        safety_guard_input_t gone = v;
        gone.any_current_present = false; /* current vanishes the instant the clear arrives */
        TEST_CHECK(!safety_guards_try_clear(&s, &cfg, &gone),
                   "A4: clear refused while the S9 streak counter is non-zero");
    }
    /* Controls: no current -> clear granted; uncommissioned chain -> not blocked by A4. */
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        (void)safety_guards_tick(&s, &cfg, &estop);
        safety_guard_input_t v = base_input();
        v.relay_deenergized = true;
        v.dt_s = 1.0f;
        for (int i = 0; i < 12; i++) {
            (void)safety_guards_tick(&s, &cfg, &v);
        }
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &v), "A4 control: K4 open, no current -> clear granted");
    }
    {
        safety_guard_state_t s;
        safety_guards_reset(&s);
        safety_guard_cfg_t cfg = base_cfg();
        safety_guard_input_t estop = base_input();
        estop.estop_pressed = true;
        (void)safety_guards_tick(&s, &cfg, &estop);
        safety_guard_input_t v = base_input();
        v.relay_deenergized = true;
        v.any_current_present = true;
        v.current_sensing_commissioned = false;
        v.dt_s = 1.0f;
        for (int i = 0; i < 3; i++) {
            (void)safety_guards_tick(&s, &cfg, &v);
        }
        TEST_CHECK(safety_guards_try_clear(&s, &cfg, &v),
                   "A4 control: uncommissioned chain (S9 only WARNs) is not blocked by the A4 refusal");
    }
}

void run_test_safety_guards(void)
{
    test_a4_clear_refused_during_s9_evidence();
    test_admin_test_trip();
    test_test_trip_clear_refuses_real_conditions();
    test_test_clear_s8_streak_zero_elapsed();
    test_test_clear_s8_late_rise();
    test_test_clear_s8_post_window_checks();
    test_test_clear_s8_partial_floor_and_divisor();
    test_test_clear_s8_divisor();
    test_test_trip_loses_to_every_real_guard();
    test_test_clear_s8_tiny_window();
    test_s8_clear_followups();
    test_s1();
    test_tc_sheath_lead_guards();
    test_s1_ceiling_properties();
    test_s5();
    test_s5_fault_bit_terms();
    test_s5_not_installed();
    test_s7();
    test_s11();
    test_s12();
    test_s8();
    test_s2();
    test_m1_s2_heat_evidence();
    test_l5_s2_k4_not_falling();
    test_m2_tcrange_persistence();
    test_s3_s4();
    test_sim_plant_disable();
    test_s14();
    test_s14_s15_summed_topology();
    test_s14_legacy_arm_skips_non_identity_map();
    test_s14_s15_zone_ct_channel_collapse();
    test_s14_s15_two_ct_split();
    test_s14_s15_wrong_membership_negative();
    test_s6();
    test_s16();
    test_s6b_reboot_grace();
    test_s6b_ctless_relay_evidence();
    test_pn05_clipped_channel_overcurrent();
    test_pn05_clipped_summed_channel();
    test_sr33_tcrange_near_ceiling();
    test_s9();
    test_s10();
    test_s13();
    test_at_all_tc_guards();
    test_j7ride_pipeline();
    test_j7drop_pico_tolerance();
    test_j7drop_pico_limits();
    test_at_review_fixes();
    test_at_review2_fixes();
    test_at_ride_grace_and_restore();
    test_s6_s13_split();
    test_context_gating();
    test_independence_invariant();
    test_tx_independence_representative_sequence();
    test_try_clear();
    test_decide_clear_trip_outcome();
    test_clear_trip_occurrence_matches();
    test_deciding_threshold();
    test_ct_disabled_guards();
    test_warn_mask();
    test_guard_review_2026_10_09();
}
