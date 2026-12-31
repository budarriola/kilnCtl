// Reproduction + regression test for the ramp-lock hot-start stall defect
// (owner-confirmed, adversarial review) and its fix, both in profile_
// executor.c's control tick:
//   - the lock decision (exec_ramp_lock_zone_held() in executor_ramp_lock.h,
//     the one rule the firing and this test both call)
//   - the ramp-stepping gate (`} else if (lock_ok || stretched_this_tick) {
//     s_exec.segment_elapsed_s += ...; ... }` -- PID_EXPANSION_PLAN.md sec
//     7.2's auto-stretch branch, added 2026-09-03)
//
// Both live directly in executor_task_entry()'s `for (;;) { vTaskDelay(...);
// ... }` body -- a real FreeRTOS task loop that would spin forever if called
// from a host test, and profile_executor.c's own test file (test_profile_
// executor_prestart.c) documents this as "the honest limit of what this
// harness can prove" for exactly that reason: there is no seam to call just
// one tick's worth of the control loop without restructuring the module,
// which this task was not asked to do.
//
// The two rules are the firing's own: exec_ramp_lock_zone_held() (executor_ramp_lock.h) and exec_ramp_step_target_c() / exec_elapsed_accumulate() (executor_ramp_step.h),
// called by executor_task_entry and by this file. What is left here is the loop around them (lock_lagging_mask()) and the freeze/advance choice (step_schedule()).
//
// step_schedule() covers only the ZONE_RAMP ramp sub-case of the gate
// (`else if (lock_ok || stretched_this_tick) { ...; if (!s_exec.dwelling)
// { <ramp math> } }`) -- the io_blocking/relay-segment branch, the
// already-dwelling `else` branch (dwell-credit accounting), and the
// dwelling-ENTRY bookkeeping inside the ramp branch (setting
// s_exec.dwelling = true and spending dwell credit once target_c reaches
// seg->target_c) are all out of scope: none of that state is exercised by
// what this file's tests check (whether the schedule advances at all under
// a one-sided lock), and reconstructing it would need s_exec itself. The
// auto-stretch RATE decision (ramp_assist_stretch_rate_c_per_s(), which
// reads sustained-lag bookkeeping this host test cannot construct) is
// likewise not reproduced -- stretched_this_tick and stretch_rate_c_per_s
// are accepted as caller-supplied parameters, exactly as lock_ok already
// was, and every test in this file passes stretched_this_tick=false /
// stretch_rate_c_per_s=-1.0f (production's own "no stretch" sentinel), so
// the gate's behavior in every test below is identical to before sec 7.2
// existed. Only the gate's own shape -- the `|| stretched_this_tick`
// disjunct and the stretch-rate substitution when it fires -- is mirrored.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "test_common.h"
#include "executor_ramp_lock.h"
#include "executor_ramp_step.h"

#define TEST_ZONE_COUNT 2
#define TEST_RAMP_LOCK_BAND_C 25.0f /* EXEC_RAMP_LOCK_BAND_C's default, PROFILE_EXECUTOR_RAMP_LOCK_BAND_C
                                     * (profile_executor.h) -- the owner's correction: this is 25C, not
                                     * PROGRESS_BAND_C's 3C, which several docs/the simulator have wrong. */

typedef struct {
    bool  active;
    bool  faulted;
    bool  sensor_ok;
    float actual_c;
    float trim_applied_c; /* WP6a: zone_runtime_t.trim_applied_c */
    bool  monitor_only; /* SPARE_RELAY_ONOFF_PLAN.md sec 10: zone_runtime_t.monitor_only */
} mirror_zone_t;

/* docs/ON_OFF_ZONE.md sec 1: stand-in for the real zones_config_
 * accessors.c predicate of the same name (this file cannot link that module
 * without pulling in all of NVS -- same reasoning sensor_ok/actual_c are
 * caller-supplied fields on mirror_zone_t rather than real accessor calls).
 * Defaults false (every existing test in this file leaves it untouched) so
 * this is bit-identical to before this predicate existed. */
static bool s_mirror_on_off[TEST_ZONE_COUNT];
static bool zone_is_on_off(uint8_t zone_index)
{
    return s_mirror_on_off[zone_index];
}

/* Stand-in for profile_executor_zone_drives_run() (neither on/off nor
 * monitor-only), the one shared predicate the production loop calls. The
 * mirrored loop publishes its zone array through s_mirror_zones so this
 * stand-in can read monitor_only the way production reads the live zone. */
static const mirror_zone_t *s_mirror_zones;
static bool profile_executor_zone_drives_run(uint8_t zi)
{
    return !zone_is_on_off(zi) && !s_mirror_zones[zi].monitor_only;
}

/* The per-tick lock_ok/lagging loop's zone iteration around the firing's own decision rule exec_ramp_lock_zone_held() (executor_ramp_lock.h). old_fabsf selects the PRE-FIX formula
 * (bit-identical hot/cold via fabsf) vs the FIX (one-sided: only a zone
 * COLDER than target by more than the band holds the lock). */
static uint8_t lock_lagging_mask(const mirror_zone_t zones[TEST_ZONE_COUNT], float target_c, bool old_fabsf)
{
    uint8_t lagging = 0;
    s_mirror_zones = zones;
    for (uint8_t zi = 0; zi < TEST_ZONE_COUNT; zi++) {
        if (!zones[zi].active || zones[zi].faulted) continue;
        if (!profile_executor_zone_drives_run(zi)) continue;
        bool held;
        if (old_fabsf) {
            held = !zones[zi].sensor_ok || fabsf(zones[zi].actual_c - target_c) > TEST_RAMP_LOCK_BAND_C;
        } else {
            held = exec_ramp_lock_zone_held(zones[zi].sensor_ok, target_c, zones[zi].trim_applied_c, zones[zi].actual_c, TEST_RAMP_LOCK_BAND_C); /* the firing's own rule */
        }
        if (held) lagging |= (uint8_t)(1u << zi);
    }
    return lagging;
}

/* The ramp-stepping gate, ZONE_RAMP ramp sub-case: the schedule advances only while lock_ok or stretched_this_tick (the firing's own disjunct); the elapsed time and the step
 * itself are the firing's own rules (executor_ramp_step.h). Out of scope: the io_blocking/relay-segment branch, the already-dwelling branch and the dwelling-entry bookkeeping. */
/* The stretch rule is profile_executor_ramp_assist.c's (not linked here; tested by test_sim_firing_eval.c). No test here runs a stretched tick, so this is no copy of it: a call fails the test. */
float ramp_assist_stretch_target_c(float target_c, float direction, float stretch_rate_c_per_s, float commanded_c_per_s, float dt_s, float cap_c)
{
    (void)direction; (void)stretch_rate_c_per_s; (void)commanded_c_per_s; (void)dt_s; (void)cap_c;
    TEST_CHECK(false, "a stretched ramp tick ran in a program that does not link the stretch rule");
    return target_c;
}
static const float stretch_cap_c = INFINITY; /* no lagging-zone gap model in this mirror */
static void step_schedule(float *target_c, uint32_t *segment_elapsed_s, uint16_t *segment_elapsed_rem_ms, float seg_target_c,
                          float ramp_c_per_hr, float dt_s, bool lock_ok,
                          bool stretched_this_tick, float stretch_rate_c_per_s)
{
    if (!lock_ok && !stretched_this_tick) {
        return; /* the lock -- schedule frozen exactly as profile_executor.c freezes it */
    }
    exec_elapsed_accumulate(segment_elapsed_s, segment_elapsed_rem_ms, dt_s);
    bool reached = false;
    float rate_c_per_s = 0.0f;
    *target_c = exec_ramp_step_target_c(*target_c, seg_target_c, ramp_c_per_hr, stretched_this_tick, stretch_rate_c_per_s, stretch_cap_c, dt_s, &reached, &rate_c_per_s);
}

void run_test_ramp_lock_onesided(void)
{
    TEST_SECTION("ramp_lock_onesided (profile_executor.c hot-start defect + fix)");

    /* --- REPRODUCTION: the defect, as it stands before the fix ------------
     * z0 at the baseline (matches target, not lagging). z1 hot-started 50C
     * ABOVE target (the owner's exact scenario: re-fire 40 min after a
     * previous run, one zone still hot). Only passive cooling -- 0.02C/tick,
     * far too slow to close 50C in any test-sized window -- moves it, same
     * as a real kiln with no active cooling. Under the OLD fabsf formula
     * this must stall the WHOLE schedule (both target_c and
     * segment_elapsed_s frozen) for the entire run, because z1 alone keeps
     * holding lock_ok false forever. */
    {
        mirror_zone_t zones[TEST_ZONE_COUNT] = {
            {.active = true, .faulted = false, .sensor_ok = true, .actual_c = 45.0f}, /* z0: cold baseline, at target */
            {.active = true, .faulted = false, .sensor_ok = true, .actual_c = 95.0f}, /* z1: hot start, 50C above target */
        };
        float target_c = 45.0f;
        uint32_t segment_elapsed_s = 0;
        uint16_t segment_elapsed_rem_ms = 0;
        const float seg_target_c = 200.0f;
        const float ramp_c_per_hr = 600.0f; /* 10C/min -- fast on purpose so a real advance would be obvious quickly */
        const float dt_s = 10.0f;

        for (int i = 0; i < 500; i++) {
            uint8_t lagging = lock_lagging_mask(zones, target_c, /*old_fabsf=*/true);
            bool lock_ok = (lagging == 0);
            step_schedule(&target_c, &segment_elapsed_s, &segment_elapsed_rem_ms, seg_target_c, ramp_c_per_hr, dt_s, lock_ok, /*stretched_this_tick=*/false, /*stretch_rate_c_per_s=*/-1.0f);
            zones[1].actual_c -= 0.02f; /* passive cooling only, ~50 min to close 50C at this rate */
        }

        char detail[160];
        snprintf(detail, sizeof(detail),
                "PRE-FIX (fabsf) reproduction: target_c=%.2f (started 45.00), segment_elapsed_s=%u after 500 ticks (5000s)",
                (double)target_c, (unsigned)segment_elapsed_s);
        TEST_CHECK(target_c == 45.0f, detail);
        TEST_CHECK(segment_elapsed_s == 0, "schedule wall-clock frozen too -- this IS the stall, not just a slow ramp");
    }

    /* --- THE FIX: the identical hot-start scenario, one-sided formula ----- */
    {
        mirror_zone_t zones[TEST_ZONE_COUNT] = {
            {.active = true, .faulted = false, .sensor_ok = true, .actual_c = 45.0f},
            {.active = true, .faulted = false, .sensor_ok = true, .actual_c = 95.0f},
        };
        float target_c = 45.0f;
        uint32_t segment_elapsed_s = 0;
        uint16_t segment_elapsed_rem_ms = 0;
        const float seg_target_c = 200.0f;
        const float ramp_c_per_hr = 600.0f;
        const float dt_s = 10.0f;

        /* Only 20 ticks (200s), not 500: z1 here is a toy model that only
         * ever passively cools (real hardware would turn a zone that falls
         * below the (rising) target back into an actively-heating one,
         * which this simple mirror does not simulate) -- run long enough
         * to the ramp outrun z1's slow cooling and correctly re-engage the
         * lock as a genuine cold-lag case (physically right: z1 really is
         * behind a target that outpaced it), the same as the flipped-cold
         * scenario below proves in isolation. The claim this block makes is
         * narrower and unambiguous: the lock does NOT hold immediately/
         * permanently at the hot start the way the pre-fix formula does. */
        for (int i = 0; i < 20; i++) {
            uint8_t lagging = lock_lagging_mask(zones, target_c, /*old_fabsf=*/false);
            bool lock_ok = (lagging == 0);
            step_schedule(&target_c, &segment_elapsed_s, &segment_elapsed_rem_ms, seg_target_c, ramp_c_per_hr, dt_s, lock_ok, /*stretched_this_tick=*/false, /*stretch_rate_c_per_s=*/-1.0f);
            zones[1].actual_c -= 0.02f;
            zones[0].actual_c = target_c; /* z0 tracks the setpoint perfectly -- keeps it a non-issue zone
                                           * throughout, isolating the assertion to z1's hot-start behavior
                                           * (without this it would itself start lagging COLD once the ramp
                                           * carries target_c more than 25C past its frozen 45.0). */
        }

        char detail[160];
        snprintf(detail, sizeof(detail), "one-sided fix: target_c=%.2f after 20 ticks (started 45.00, hot zone still cooling toward %.2f)",
                (double)target_c, (double)zones[1].actual_c);
        TEST_CHECK(target_c > 70.0f, detail); /* well past the old formula's permanent freeze at 45.0 */
        TEST_CHECK(segment_elapsed_s == 200, "schedule wall-clock advances every tick once the hot zone no longer holds the lock");
    }

    /* --- PROVE THE LOCK'S REAL PURPOSE SURVIVES: a genuinely COLD-lagging
     * zone must still hold the lock under the one-sided formula, exactly as
     * it did before -- only the HOT direction changed. z1 here starts 50C
     * BELOW target (mirrors the original defect's shape but flipped) and
     * heats slowly (0.02C/tick, same magnitude as the hot zone's passive
     * cooling above) -- nowhere near enough to track a 10C/min ramp, so it
     * should remain the lagging zone and the schedule should stay frozen. */
    {
        mirror_zone_t zones[TEST_ZONE_COUNT] = {
            {.active = true, .faulted = false, .sensor_ok = true, .actual_c = 45.0f},
            {.active = true, .faulted = false, .sensor_ok = true, .actual_c = -5.0f}, /* z1: 50C COLD start */
        };
        float target_c = 45.0f;
        uint32_t segment_elapsed_s = 0;
        uint16_t segment_elapsed_rem_ms = 0;
        const float seg_target_c = 200.0f;
        const float ramp_c_per_hr = 600.0f;
        const float dt_s = 10.0f;

        for (int i = 0; i < 500; i++) {
            uint8_t lagging = lock_lagging_mask(zones, target_c, /*old_fabsf=*/false);
            bool lock_ok = (lagging == 0);
            step_schedule(&target_c, &segment_elapsed_s, &segment_elapsed_rem_ms, seg_target_c, ramp_c_per_hr, dt_s, lock_ok, /*stretched_this_tick=*/false, /*stretch_rate_c_per_s=*/-1.0f);
            zones[1].actual_c += 0.02f; /* slow but real heating -- still can't keep up with a 10C/min commanded ramp */
        }

        char detail[160];
        snprintf(detail, sizeof(detail),
                "cold-lagging zone still holds the lock under the one-sided fix: target_c=%.2f (started 45.00)",
                (double)target_c);
        TEST_CHECK(target_c == 45.0f, detail);
        TEST_CHECK(segment_elapsed_s == 0, "a genuinely cold-lagging zone freezes the schedule exactly as before -- "
                                            "the fix is direction-selective, not a removal of the lock");
    }

    /* --- WP6a: each zone's lock band is measured against its OWN setpoint (shared target + applied trim). A zone
     * sitting at its own setpoint under a -30 C trim (30 C below the shared target, deeper than the 25 C band) must
     * NOT hold the lock: the dwell clock keeps running. A zone 30 C below its own setpoint still does. */
    {
        mirror_zone_t zones[TEST_ZONE_COUNT] = {
            {.active = true, .faulted = false, .sensor_ok = true, .actual_c = 100.0f},
            {.active = true, .faulted = false, .sensor_ok = true, .actual_c = 70.0f, .trim_applied_c = -30.0f},
        };
        float target_c = 100.0f;
        uint32_t segment_elapsed_s = 0;
        uint16_t segment_elapsed_rem_ms = 0;
        for (int i = 0; i < 10; i++) {
            uint8_t lagging = lock_lagging_mask(zones, target_c, /*old_fabsf=*/false);
            step_schedule(&target_c, &segment_elapsed_s, &segment_elapsed_rem_ms, 100.0f, 600.0f, 10.0f, lagging == 0,
                          /*stretched_this_tick=*/false, /*stretch_rate_c_per_s=*/-1.0f);
        }
        TEST_CHECK(lock_lagging_mask(zones, target_c, false) == 0, "WP6a: a zone at its own -30 C setpoint does not hold the lock");
        TEST_CHECK(segment_elapsed_s == 100, "WP6a: the dwell clock advances with a deep negative trim (no over-firing)");
        zones[1].actual_c = 40.0f; /* 30 C below its own setpoint of 70 */
        TEST_CHECK(lock_lagging_mask(zones, target_c, false) == 2u, "WP6a: a zone below its OWN setpoint still holds the lock");
    }

    /* --- WP6a: a POSITIVE trim never holds the lock (min(shared, own)): a zone 8 C below the shared target
     * under a +20 trim (28 C below its own setpoint, deeper than the 25 C band) must not freeze the dwell clock. */
    {
        mirror_zone_t zones[TEST_ZONE_COUNT] = {
            {.active = true, .faulted = false, .sensor_ok = true, .actual_c = 100.0f},
            {.active = true, .faulted = false, .sensor_ok = true, .actual_c = 92.0f, .trim_applied_c = 20.0f},
        };
        float target_c = 100.0f;
        uint32_t segment_elapsed_s = 0;
        uint16_t segment_elapsed_rem_ms = 0;
        for (int i = 0; i < 10; i++) {
            uint8_t lagging = lock_lagging_mask(zones, target_c, /*old_fabsf=*/false);
            step_schedule(&target_c, &segment_elapsed_s, &segment_elapsed_rem_ms, 100.0f, 600.0f, 10.0f, lagging == 0,
                          /*stretched_this_tick=*/false, /*stretch_rate_c_per_s=*/-1.0f);
        }
        TEST_CHECK(lock_lagging_mask(zones, target_c, false) == 0, "WP6a: a zone at target-8 under a +20 trim does not hold the lock");
        TEST_CHECK(segment_elapsed_s == 100, "WP6a: the dwell clock advances with a positive trim (never frozen by it)");
    }

    /* --- NEGATIVE-TEST SEAM: an invalid sensor must still hold the lock,
     * regardless of formula (the `!sensor_ok[zi] ||` clause the fix left
     * untouched). Same lagging-zone-holds-schedule assertion as above, but
     * driven by sensor_ok=false on an otherwise ON-TARGET zone that the
     * one-sided formula alone would never flag. */
    {
        mirror_zone_t zones[TEST_ZONE_COUNT] = {
            {.active = true, .faulted = false, .sensor_ok = true, .actual_c = 45.0f},
            {.active = true, .faulted = false, .sensor_ok = false, .actual_c = 45.0f}, /* z1: on target but sensor invalid */
        };
        float target_c = 45.0f;
        uint32_t segment_elapsed_s = 0;
        uint16_t segment_elapsed_rem_ms = 0;
        for (int i = 0; i < 10; i++) {
            uint8_t lagging = lock_lagging_mask(zones, target_c, /*old_fabsf=*/false);
            bool lock_ok = (lagging == 0);
            step_schedule(&target_c, &segment_elapsed_s, &segment_elapsed_rem_ms, 200.0f, 600.0f, 10.0f, lock_ok, /*stretched_this_tick=*/false, /*stretch_rate_c_per_s=*/-1.0f);
        }
        TEST_CHECK(segment_elapsed_s == 0, "an invalid sensor holds the lock under the fix, same as before -- "
                                            "the !sensor_ok clause was left exactly as-is");
    }

    /* docs/ON_OFF_ZONE.md sec 1: an on/off zone sitting at ambient (or
     * with no thermocouple at all -- sensor_ok=false here models that) with
     * an active, real ramp lagging must NOT freeze the schedule. z1 is on/
     * off and would hold the lock forever under the old rule (invalid
     * sensor); z0 is a real, healthy heater tracking target exactly. */
    {
        mirror_zone_t zones[TEST_ZONE_COUNT] = {
            {.active = true, .faulted = false, .sensor_ok = true, .actual_c = 45.0f}, /* z0: healthy heater, on target */
            {.active = true, .faulted = false, .sensor_ok = false, .actual_c = 20.0f}, /* z1: on/off, no TC, ambient */
        };
        s_mirror_on_off[0] = false;
        s_mirror_on_off[1] = true;
        float target_c = 45.0f;
        uint32_t segment_elapsed_s = 0;
        uint16_t segment_elapsed_rem_ms = 0;
        for (int i = 0; i < 10; i++) {
            uint8_t lagging = lock_lagging_mask(zones, target_c, /*old_fabsf=*/false);
            bool lock_ok = (lagging == 0);
            step_schedule(&target_c, &segment_elapsed_s, &segment_elapsed_rem_ms, 200.0f, 600.0f, 10.0f, lock_ok, /*stretched_this_tick=*/false, /*stretch_rate_c_per_s=*/-1.0f);
        }
        TEST_CHECK(segment_elapsed_s > 0, "an on/off zone (even with sensor_ok=false / no TC) never holds the "
                                          "ramp lock -- only the real heater zone's own state matters");
        s_mirror_on_off[0] = false;
        s_mirror_on_off[1] = false; /* reset for any test added after this one */
    }

    /* docs/SPARE_RELAY_ONOFF_PLAN.md sec 10: a monitor-only zone (relay
     * converted to an aux) cannot heat, so sitting 100 C cold must not hold
     * the ramp lock. Control: the identical zone as a heater DOES hold it. */
    {
        for (int monitor_only = 0; monitor_only < 2; monitor_only++) {
            mirror_zone_t zones[TEST_ZONE_COUNT] = {
                {.active = true, .faulted = false, .sensor_ok = true, .actual_c = 45.0f},
                {.active = true, .faulted = false, .sensor_ok = true, .actual_c = -55.0f, .monitor_only = (monitor_only != 0)},
            };
            float target_c = 45.0f;
            uint32_t segment_elapsed_s = 0;
            uint16_t segment_elapsed_rem_ms = 0;
            for (int i = 0; i < 10; i++) {
                uint8_t lagging = lock_lagging_mask(zones, target_c, /*old_fabsf=*/false);
                bool lock_ok = (lagging == 0);
                step_schedule(&target_c, &segment_elapsed_s, &segment_elapsed_rem_ms, 200.0f, 600.0f, 10.0f, lock_ok, /*stretched_this_tick=*/false, /*stretch_rate_c_per_s=*/-1.0f);
            }
            if (monitor_only) {
                TEST_CHECK(segment_elapsed_s > 0, "a cold monitor-only zone must NOT hold the ramp lock");
            } else {
                TEST_CHECK(segment_elapsed_s == 0, "the same cold zone as a HEATER holds the lock (control case)");
            }
        }
    }
    /* --- sub-second dt carries instead of rounding away ------------------
     * Five 0.4 s ticks must add exactly 2 s (the old per-tick (dt+0.5f)
     * rounding added 0 each time and froze segment_elapsed_s forever). */
    {
        float target_c = 45.0f;
        uint32_t segment_elapsed_s = 0;
        uint16_t segment_elapsed_rem_ms = 0;
        for (int i = 0; i < 5; i++) {
            step_schedule(&target_c, &segment_elapsed_s, &segment_elapsed_rem_ms, 200.0f, 600.0f, 0.4f, /*lock_ok=*/true,
                          /*stretched_this_tick=*/false, /*stretch_rate_c_per_s=*/-1.0f);
        }
        TEST_CHECK(segment_elapsed_s == 2, "five 0.4 s ticks accumulate exactly 2 s (remainder carries)");
        TEST_CHECK(segment_elapsed_rem_ms == 0, "no residual after a whole number of seconds");
    }

    /* RULEHDR: the shared ramp step itself, in both directions (a cooling ramp steps DOWN at the signed rate) and as a step segment. */
    {
        bool reached = true;
        float rate_c_per_s = 0.0f;
        float nt = exec_ramp_step_target_c(200.0f, 100.0f, 600.0f, false, -1.0f, INFINITY, 10.0f, &reached, &rate_c_per_s);
        TEST_CHECK(!reached && fabsf(nt - (200.0f - 600.0f * 10.0f / 3600.0f)) < 1e-4f, "a cooling ramp tick steps the target DOWN by the commanded rate");
        TEST_CHECK(fabsf(rate_c_per_s - (-600.0f / 3600.0f)) < 1e-6f, "a cooling ramp tick reports the signed (negative) rate");
        nt = exec_ramp_step_target_c(100.5f, 100.0f, 600.0f, false, -1.0f, INFINITY, 10.0f, &reached, &rate_c_per_s);
        TEST_CHECK(reached && nt == 100.0f, "a ramp tick that would pass the segment target lands exactly on it");
        nt = exec_ramp_step_target_c(20.0f, 500.0f, 0.0f, false, -1.0f, INFINITY, 10.0f, &reached, &rate_c_per_s);
        TEST_CHECK(reached && nt == 500.0f, "a step segment (rate 0) arrives at its target at once");
    }
}
