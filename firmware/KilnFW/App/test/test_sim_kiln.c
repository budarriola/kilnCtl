// Multi-zone plant + fault-injection tests. TODO.md 6A.8 ("N coupled zones,
// inter-zone conductance, a radiative loss term, injectable faults").
//
// Two things are being checked here, and they are worth keeping apart:
//   1. the *model* behaves like a coupled kiln (a neighbor's elements really
//      do heat this zone, radiative loss really does flatten the plant gain
//      at temperature) -- without that, nothing downstream of it means
//      anything;
//   2. each thermal_guard check in TODO.md 6A.3 can be *provoked on purpose*
//      by a physically-stated failure, rather than by hand-fed numbers.
//      That is the difference between "the guard's arithmetic works" (which
//      test_thermal_guard.c already covers) and "this failure mode trips
//      that guard", which is what docs/GUARD_TEST_MATRIX.md tabulates and
//      what makes 'robust' checkable instead of asserted.
#include <math.h>
#include <stdlib.h>
#include <time.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/control/pid_autotune.h"
#include "../drivers/control/thermal_guard.h"
#include "sim_plant.h"
#include "sim_kiln_presets.h"

#define DT_S 10.0f
#define SIM_PIN_WANT 0x43d4147eu, 0x437d09dau, 0x43a06319u, 0x43d424fcu, 0x437cf313u, 0x4382fa21u

/* Equilibrium at duty 1 for an isolated zone: ambient + power/loss = 420C.
 * tau = mass/loss = 10000s, so a full firing simulates in a few thousand
 * steps -- slow enough to be kiln-like, fast enough for a unit test. */
static sim_plant_cfg_t base_plant(void)
{
    sim_plant_cfg_t p = {
        .ambient_c = 20.0f,
        .thermal_mass_j_per_c = 50000.0f,
        .heater_power_w = 2000.0f,
        .loss_coeff_w_per_c = 5.0f,
        .sensor_delay_s = 5.0f,
        .sensor_lag_tau_s = 8.0f,
    };
    return p;
}

static sim_kiln_cfg_t two_zone_cfg(float coupling_w_per_c)
{
    sim_kiln_cfg_t c = {0};
    c.zone_count = 2;
    c.zone[0].plant = base_plant();
    c.zone[1].plant = base_plant();
    c.coupling_w_per_c[0][1] = coupling_w_per_c;
    c.coupling_w_per_c[1][0] = coupling_w_per_c;
    return c;
}

static thermal_guard_cfg_t base_guard_cfg(void)
{
    thermal_guard_cfg_t g = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    return g;
}

/* Runs one zone of a kiln against thermal_guard for up to max_steps,
 * commanding a fixed duty, and reports which guard (if any) tripped. The
 * *commanded* duty is what both the plant and the guard are told -- fault
 * injection is what makes the hardware disagree with it, which is the whole
 * point. */
static thermal_guard_trip_t run_until_trip(sim_kiln_state_t *st, const sim_kiln_cfg_t *cfg,
                                           const thermal_guard_cfg_t *gcfg, int zone, float setpoint_c,
                                           float commanded_duty, int max_steps, int *out_steps)
{
    thermal_guard_state_t g;
    thermal_guard_reset(&g);

    float duty[SIM_KILN_MAX_ZONES] = {0};
    duty[zone] = commanded_duty;

    for (int i = 0; i < max_steps; i++) {
        float reading = sim_kiln_reading_c(st, cfg, zone);
        thermal_guard_input_t in = {
            .sensor_ok = !isnan(reading),
            .measurement_c = isnan(reading) ? 0.0f : reading,
            .setpoint_c = setpoint_c,
            .commanded_duty = commanded_duty,
            .dt_s = DT_S,
        };
        if (thermal_guard_tick(&g, gcfg, &in)) {
            if (out_steps) *out_steps = i;
            return g.reason;
        }
        sim_kiln_step(st, cfg, duty, DT_S);
    }
    if (out_steps) *out_steps = max_steps;
    return THERMAL_GUARD_TRIP_NONE;
}

static void test_coupling(void)
{
    /* Coupled: zone 0 at full duty must visibly heat zone 1, which is idle.
     * ADDITIVE source-gain coupling (matches the firmware's
     * zone_coupling_solve.c model class -- see sim_kiln_step()'s own
     * comment): coupling_w_per_c[i][j] is W delivered to zone i per unit of
     * zone j's commanded duty, not a (T_j - T_i) conductance, so 250 W/duty
     * here is a power term, not a small conductance -- steady rise =
     * coupling_w_per_c / loss_coeff_w_per_c = 250/5 = 50C, comfortably
     * above both this check's 40C floor and below the driven zone's own
     * 400C rise. */
    sim_kiln_cfg_t cfg = two_zone_cfg(250.0f);
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &cfg);

    float duty[SIM_KILN_MAX_ZONES] = {1.0f, 0.0f};
    for (int i = 0; i < 2 * 3600 / (int)DT_S; i++) {
        sim_kiln_step(&st, &cfg, duty, DT_S);
    }
    float driven_c = sim_kiln_element_c(&st, 0);
    float neighbor_c = sim_kiln_element_c(&st, 1);

    TEST_CHECK(neighbor_c > 40.0f, "an idle zone is heated by its neighbor's elements through the coupling matrix");
    TEST_CHECK(neighbor_c < driven_c,
               "the coupled neighbor stays cooler than the driven zone (cross gain < direct gain)");

    /* Uncoupled control: the same run with zero conductance must leave the
     * idle zone at ambient, or the rise above is coming from somewhere else. */
    sim_kiln_cfg_t iso = two_zone_cfg(0.0f);
    sim_kiln_state_t iso_st;
    sim_kiln_reset(&iso_st, &iso);
    for (int i = 0; i < 2 * 3600 / (int)DT_S; i++) {
        sim_kiln_step(&iso_st, &iso, duty, DT_S);
    }
    TEST_CHECK_NEAR(sim_kiln_element_c(&iso_st, 1), 20.0f, 0.01,
                    "with zero conductance the idle zone stays at ambient");
}

static void test_radiative_loss(void)
{
    /* The linear-loss model reaches ambient + power/loss = 420C at duty 1.
     * Adding a radiative term must land the same zone materially lower --
     * this is the temperature-dependent plant gain that makes one PID tuning
     * wrong across a firing (TODO.md 6A.4's gain-scheduling rationale). */
    sim_kiln_cfg_t linear = two_zone_cfg(0.0f);
    linear.zone_count = 1;
    sim_kiln_cfg_t radiative = linear;
    radiative.zone[0].radiative_coeff_w_per_k4 = 2.0e-9f;

    sim_kiln_state_t a, b;
    sim_kiln_reset(&a, &linear);
    sim_kiln_reset(&b, &radiative);

    float duty[SIM_KILN_MAX_ZONES] = {1.0f, 0.0f};
    for (int i = 0; i < 12 * 3600 / (int)DT_S; i++) {
        sim_kiln_step(&a, &linear, duty, DT_S);
        sim_kiln_step(&b, &radiative, duty, DT_S);
    }
    /* tau = mass/loss = 10000s, so 12h is ~4.3 time constants -- within ~1.5%
     * of the analytic ceiling, not exactly on it. */
    TEST_CHECK_NEAR(sim_kiln_element_c(&a, 0), 420.0f, 10.0,
                    "linear-loss zone approaches ambient + power/loss after 12 simulated hours");
    TEST_CHECK(sim_kiln_element_c(&b, 0) < sim_kiln_element_c(&a, 0) - 20.0f,
               "the radiative loss term costs real ceiling temperature at the same duty");
}

static void test_guard_provocations(void)
{
    const int steps_1h = 3600 / (int)DT_S;
    thermal_guard_cfg_t gcfg = base_guard_cfg();

    /* Guard 1, cause A: dead element. Relay closes, nothing heats. */
    {
        sim_kiln_cfg_t cfg = two_zone_cfg(0.0f);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);
        sim_kiln_inject_fault(&st, &cfg, 0, SIM_ZONE_FAULT_ELEMENT_DEAD);
        int steps = 0;
        thermal_guard_trip_t r = run_until_trip(&st, &cfg, &gcfg, 0, 300.0f, 1.0f, steps_1h, &steps);
        TEST_CHECK(r == THERMAL_GUARD_TRIP_HEATING_FAILED, "dead element trips guard 1 (heating failed)");
        TEST_CHECK(steps * (int)DT_S <= 600, "guard 1 catches a dead element within 10 simulated minutes");
    }

    /* Guard 1, cause B: thermocouple physically out of the kiln body but
     * electrically fine -- the case TODO.md 6A.3 names as the one no fault
     * bit can catch. */
    {
        sim_kiln_cfg_t cfg = two_zone_cfg(0.0f);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);
        sim_kiln_inject_fault(&st, &cfg, 0, SIM_ZONE_FAULT_TC_DETACHED);
        int steps = 0;
        thermal_guard_trip_t r = run_until_trip(&st, &cfg, &gcfg, 0, 300.0f, 1.0f, steps_1h, &steps);
        TEST_CHECK(r == THERMAL_GUARD_TRIP_HEATING_FAILED,
                   "a detached (but electrically intact) thermocouple trips guard 1");
        TEST_CHECK(sim_kiln_element_c(&st, 0) > sim_kiln_reading_c(&st, &cfg, 0) + 10.0f,
                   "...and it trips while the element really was heating, i.e. the sensor is what lied");
    }

    /* Guard 2: swapped connectors. Zone 0's loop drives zone 0's relay but
     * reads physical zone 1's thermocouple, which is hot and cooling. The
     * duty is forced here rather than PID-derived, since the point is what
     * the guard does when heat is commanded against a falling reading. */
    {
        sim_kiln_cfg_t cfg = two_zone_cfg(0.0f);
        cfg.sensor_map[0] = 1;
        cfg.sensor_map[1] = 0;
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);
        st.zone[1].element_c = st.zone[1].sensor_c = 500.0f;
        for (int i = 0; i < SIM_PLANT_DELAY_MAX_STEPS; i++) st.zone[1].delay_ring[i] = 500.0f;

        int steps = 0;
        /* 2026-12-14 owner rule: this forced-duty swap starts at 500 C against a 300 C setpoint, i.e. ABOVE
         * setpoint, where guard 2 no longer trips (overshoot recovery exemption). It is only caught once the
         * cooling reading falls below setpoint, and then by guard 1 (error leaves the band), not guard 2. */
        thermal_guard_trip_t r = run_until_trip(&st, &cfg, &gcfg, 0, 300.0f, 1.0f, 2 * steps_1h, &steps);
        TEST_CHECK(r == THERMAL_GUARD_TRIP_HEATING_FAILED,
                   "swap above setpoint: no guard 2 trip; caught later by guard 1 once below setpoint");
        TEST_CHECK(steps * (int)DT_S <= 6000, "...within the pinned 6000 s bound (measured ~5700 s)");
        TEST_CHECK(sim_kiln_reading_c(&st, &cfg, 0) <= 300.0f - 3.0f, "...and not while the reading is still above setpoint");
    }

    /* Realistic swap: the swapped thermocouple reads BELOW setpoint (zone 1 at 300 C, setpoint 600 C), so
     * guard 1 must catch it quickly. This pins the dead-element/swap detection time against a regression. */
    {
        sim_kiln_cfg_t cfg = two_zone_cfg(0.0f);
        cfg.sensor_map[0] = 1;
        cfg.sensor_map[1] = 0;
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);
        st.zone[1].element_c = st.zone[1].sensor_c = 300.0f;
        for (int i = 0; i < SIM_PLANT_DELAY_MAX_STEPS; i++) st.zone[1].delay_ring[i] = 300.0f;
        int steps = 0;
        thermal_guard_trip_t r = run_until_trip(&st, &cfg, &gcfg, 0, 600.0f, 1.0f, steps_1h, &steps);
        TEST_CHECK(r == THERMAL_GUARD_TRIP_HEATING_FAILED, "swap with the reading below setpoint trips guard 1");
        TEST_CHECK(steps * (int)DT_S <= 600, "...within 600 s");
    }

    /* Guard 3: welded contact -- duty 0 commanded, full power delivered. */
    {
        sim_kiln_cfg_t cfg = two_zone_cfg(0.0f);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);
        st.zone[0].element_c = st.zone[0].sensor_c = 200.0f;
        for (int i = 0; i < SIM_PLANT_DELAY_MAX_STEPS; i++) st.zone[0].delay_ring[i] = 200.0f;
        sim_kiln_inject_fault(&st, &cfg, 0, SIM_ZONE_FAULT_RELAY_WELDED);
        int steps = 0;
        thermal_guard_trip_t r = run_until_trip(&st, &cfg, &gcfg, 0, 300.0f, 0.0f, steps_1h, &steps);
        TEST_CHECK(r == THERMAL_GUARD_TRIP_RUNAWAY, "a welded relay trips guard 3 (runaway with heat off)");
    }

    /* Guard 4: drift at setpoint. The zone settles, then its element dies
     * while the loop is only trickling duty (below the guard-1 threshold),
     * so nothing but the drift check can see it. */
    {
        sim_kiln_cfg_t cfg = two_zone_cfg(0.0f);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);
        st.zone[0].element_c = st.zone[0].sensor_c = 300.0f;
        for (int i = 0; i < SIM_PLANT_DELAY_MAX_STEPS; i++) st.zone[0].delay_ring[i] = 300.0f;
        sim_kiln_inject_fault(&st, &cfg, 0, SIM_ZONE_FAULT_ELEMENT_DEAD);
        int steps = 0;
        thermal_guard_trip_t r = run_until_trip(&st, &cfg, &gcfg, 0, 300.0f, 0.2f, 4 * steps_1h, &steps);
        TEST_CHECK(r == THERMAL_GUARD_TRIP_DRIFT,
                   "a settled zone whose element dies at low duty trips guard 4 (drift)");
    }

    /* Guard 5: absolute ceiling. */
    {
        sim_kiln_cfg_t cfg = two_zone_cfg(0.0f);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);
        thermal_guard_cfg_t low_ceiling = base_guard_cfg();
        low_ceiling.max_temp_c = 200.0f;
        int steps = 0;
        thermal_guard_trip_t r = run_until_trip(&st, &cfg, &low_ceiling, 0, 400.0f, 1.0f, 4 * steps_1h, &steps);
        TEST_CHECK(r == THERMAL_GUARD_TRIP_MAX_TEMP, "crossing max_temp_c trips guard 5 immediately");
    }

    /* Guard 6: open thermocouple -- NaN readings, debounced. */
    {
        sim_kiln_cfg_t cfg = two_zone_cfg(0.0f);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);
        sim_kiln_inject_fault(&st, &cfg, 0, SIM_ZONE_FAULT_TC_OPEN);
        int steps = 0;
        thermal_guard_trip_t r = run_until_trip(&st, &cfg, &gcfg, 0, 300.0f, 1.0f, steps_1h, &steps);
        TEST_CHECK(r == THERMAL_GUARD_TRIP_SENSOR_INVALID, "an open thermocouple trips guard 6");
        TEST_CHECK(steps == 2, "...after exactly 3 consecutive bad reads (0-indexed step 2)");
    }

    /* Guard 7: a sensor that answers but stopped converting. */
    {
        sim_kiln_cfg_t cfg = two_zone_cfg(0.0f);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);
        sim_kiln_inject_fault(&st, &cfg, 0, SIM_ZONE_FAULT_TC_FROZEN);
        int steps = 0;
        /* Duty below PROGRESS_DUTY_MIN so guard 1 can't claim this first --
         * guard 7 is the one that must see a bit-identical reading. */
        thermal_guard_trip_t r = run_until_trip(&st, &cfg, &gcfg, 0, 300.0f, 0.2f, steps_1h, &steps);
        TEST_CHECK(r == THERMAL_GUARD_TRIP_FROZEN, "a frozen (non-converting) sensor trips guard 7");
        TEST_CHECK(steps * (int)DT_S <= 620, "guard 7 trips at its 600s window, not later");
    }

    /* Guard 8: cross-zone plausibility. Zone 0's thermocouple falls out of
     * the kiln body while both zones' elements keep heating a strongly
     * coupled chamber, so zone 1 climbs and zone 0 reads near-ambient. This
     * is the case guards 1 and 2 can miss when the zone's own elements
     * really are working -- and the guard only exists to be armed with a
     * threshold the operator (or a measured K matrix) supplies, so the test
     * has to supply one too. */
    {
        sim_kiln_cfg_t cfg = two_zone_cfg(3.0f);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);
        sim_kiln_inject_fault(&st, &cfg, 0, SIM_ZONE_FAULT_TC_DETACHED);

        thermal_guard_cfg_t cross_cfg = base_guard_cfg();
        cross_cfg.sanity_rate_c_per_min = 0.001f; /* keep guard 1 out of the way -- it is not what's under test */
        cross_cfg.cross_zone_max_delta_c = 100.0f;
        cross_cfg.cross_zone_period_s = 600.0f;

        thermal_guard_state_t g;
        thermal_guard_reset(&g);
        float duty[SIM_KILN_MAX_ZONES] = {1.0f, 1.0f};
        thermal_guard_trip_t reason = THERMAL_GUARD_TRIP_NONE;

        for (int i = 0; i < 4 * steps_1h && reason == THERMAL_GUARD_TRIP_NONE; i++) {
            float peer_c[SIM_KILN_MAX_ZONES];
            bool peer_ok[SIM_KILN_MAX_ZONES] = {0};
            for (int z = 0; z < 2; z++) {
                peer_c[z] = sim_kiln_reading_c(&st, &cfg, z);
                peer_ok[z] = !isnan(peer_c[z]);
            }
            thermal_guard_input_t in = {
                .sensor_ok = peer_ok[0],
                .measurement_c = peer_c[0],
                .setpoint_c = 800.0f,
                .commanded_duty = 1.0f,
                .dt_s = DT_S,
                .peer_c = peer_c,
                .peer_ok = peer_ok,
                .peer_count = 2,
                .peer_index_self = 0,
            };
            if (thermal_guard_tick(&g, &cross_cfg, &in)) {
                reason = g.reason;
            }
            sim_kiln_step(&st, &cfg, duty, DT_S);
        }
        TEST_CHECK(reason == THERMAL_GUARD_TRIP_CROSS_ZONE,
                   "a detached thermocouple in a coupled chamber trips guard 8 against its neighbour");
    }

    /* ...and guard 8 must stay silent on a healthy coupled kiln, where both
     * zones track each other. Without this, "it trips" proves nothing.
     *
     * Note what a first version of this check found: driving the two zones
     * at 1.0 and 0.6 duty *does* exceed a 100C band in steady state in this
     * model, with nothing wrong at all. That is not a bug in the guard -- it
     * is the reason TODO.md 6A.5 insists the threshold come from a measured
     * cross-gain matrix rather than a hand-picked number, and it is why the
     * firmware ships this guard disabled. Equal duty is the honest
     * "healthy" case for a fixed threshold this tight. */
    {
        sim_kiln_cfg_t cfg = two_zone_cfg(3.0f);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);

        thermal_guard_cfg_t cross_cfg = base_guard_cfg();
        cross_cfg.cross_zone_max_delta_c = 100.0f;

        thermal_guard_state_t g;
        thermal_guard_reset(&g);
        float duty[SIM_KILN_MAX_ZONES] = {1.0f, 1.0f};
        bool tripped = false;

        for (int i = 0; i < 4 * steps_1h && !tripped; i++) {
            float peer_c[SIM_KILN_MAX_ZONES];
            bool peer_ok[SIM_KILN_MAX_ZONES] = {0};
            for (int z = 0; z < 2; z++) {
                peer_c[z] = sim_kiln_reading_c(&st, &cfg, z);
                peer_ok[z] = !isnan(peer_c[z]);
            }
            thermal_guard_input_t in = {
                .sensor_ok = true, .measurement_c = peer_c[0], .setpoint_c = 400.0f,
                .commanded_duty = 1.0f, .dt_s = DT_S,
                .peer_c = peer_c, .peer_ok = peer_ok, .peer_count = 2, .peer_index_self = 0,
            };
            tripped = thermal_guard_tick(&g, &cross_cfg, &in);
            sim_kiln_step(&st, &cfg, duty, DT_S);
        }
        TEST_CHECK(!tripped, "guard 8 does not fire on a healthy coupled kiln with both zones at equal duty");
    }

    /* Sensor noise must not, by itself, trip anything: a healthy zone with a
     * noisy thermocouple is not a fault. */
    {
        sim_kiln_cfg_t cfg = two_zone_cfg(0.0f);
        cfg.sensor_noise_c = 1.0f;
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);
        int steps = 0;
        thermal_guard_trip_t r = run_until_trip(&st, &cfg, &gcfg, 0, 400.0f, 1.0f, 2 * steps_1h, &steps);
        TEST_CHECK(r == THERMAL_GUARD_TRIP_NONE, "1C of sensor noise on a healthy heating zone trips nothing");
    }
}

/* TODO.md 6A.5(b): during zone i's step test, every zone's response is
 * logged and fitted, giving the cross-gain matrix K[i][j]. That code path
 * exists on-target but has never been exercised against a real cross-gain
 * (no thermocouple hardware). This is that check, off-target, against a
 * plant whose coupling is known by construction. */
static void test_cross_gain_matrix(void)
{
    const int steps = 4 * 3600 / (int)DT_S;
    const float duty_step = 0.5f;

    /* 250 W/duty (see test_coupling()'s comment on units): steady cross
     * rise = coupling_w_per_c * duty_step / loss_coeff_w_per_c = 250*0.5/5 =
     * 25C, giving K[1][0] = 25/0.5 = 50 -- a comfortably measurable fraction
     * of K[0][0] = 200 (steady direct rise 1000/5=200C at duty_step=0.5). */
    sim_kiln_cfg_t cfg = two_zone_cfg(250.0f);
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &cfg);

    static autotune_sample_t trace[2][4 * 3600 / (int)DT_S];
    float baseline_c[2];
    for (int z = 0; z < 2; z++) baseline_c[z] = sim_kiln_reading_c(&st, &cfg, z);

    float duty[SIM_KILN_MAX_ZONES] = {duty_step, 0.0f};
    for (int i = 0; i < steps; i++) {
        sim_kiln_step(&st, &cfg, duty, DT_S);
        for (int z = 0; z < 2; z++) {
            trace[z][i].t_s = (float)(i + 1) * DT_S;
            trace[z][i].measurement_c = sim_kiln_reading_c(&st, &cfg, z);
        }
    }

    fopdt_model_t direct = pid_autotune_fit_fopdt(trace[0], steps, baseline_c[0], duty_step);
    fopdt_model_t cross = pid_autotune_fit_fopdt(trace[1], steps, baseline_c[1], duty_step);

    TEST_CHECK(direct.valid, direct.valid ? "direct-gain fit valid" : direct.invalid_reason);
    TEST_CHECK(cross.valid, cross.valid ? "cross-gain fit valid" : cross.invalid_reason);
    if (!direct.valid || !cross.valid) return;

    TEST_CHECK(cross.k_gain_c_per_duty > 0.0f, "the cross gain K[1][0] is positive -- zone 0's duty heats zone 1");
    TEST_CHECK(cross.k_gain_c_per_duty < direct.k_gain_c_per_duty,
               "the cross gain is smaller than the direct gain K[0][0]");
    /* ADDITIVE source-gain coupling (unlike the retired temperature-
     * difference exchange model) injects power into zone 1 directly from
     * zone 0's DUTY, not from zone 0's own temperature rise -- there is no
     * extra "heat arrives through the neighbor's mass" propagation step.
     * Both zones share identical plant/sensor parameters (two_zone_cfg()),
     * so the cross path's dynamics should match the direct path's, not lag
     * behind it. */
    float direct_span = direct.dead_time_s + direct.tau_s;
    float cross_span = cross.dead_time_s + cross.tau_s;
    char span_detail[160];
    snprintf(span_detail, sizeof(span_detail),
             "cross path span %.1fs matches direct path span %.1fs (additive coupling adds no extra propagation delay)",
             (double)cross_span, (double)direct_span);
    TEST_CHECK(fabsf(cross_span - direct_span) < 0.25f * direct_span, span_detail);

    char detail[160];
    snprintf(detail, sizeof(detail), "cross/direct gain ratio %.2f is a real coupling, not numerical noise",
             (double)(cross.k_gain_c_per_duty / direct.k_gain_c_per_duty));
    TEST_CHECK(cross.k_gain_c_per_duty / direct.k_gain_c_per_duty > 0.1f, detail);
}

/* TODO.md 6A.5(c): the Relative Gain Array over the matrix 6A.5(b) builds.
 *
 * These are hand-computable cases on purpose. The RGA is the one number on
 * the Zones page that tells an operator "your zones are independent, one PID
 * each is correct" -- if it is wrong it is confidently, silently wrong, so
 * every case below either has an exactly-known answer or is one the function
 * must REFUSE. Nothing here touches hardware or the sim plant; it is pure
 * arithmetic over a matrix literal, which is the only way this can be
 * checked at all right now: no cross-gain cell has ever been filled on the
 * real board (every on-target autotune aborts on guard 6, no thermocouples
 * attached), so the RGA has never seen measured data. */

/* Rows and columns of an RGA sum to 1 for any invertible K. It is a property
 * of the definition, not of any particular kiln, so it is the cheapest
 * available check that the inverse and -- crucially -- the TRANSPOSE in
 * Lambda = K .* (K^-1)^T were both applied. Drop the transpose and a
 * non-symmetric K's rows stop summing to 1. */
static void check_rga_sums_to_one(const autotune_rga_t *r, const char *what)
{
    char msg[120];
    for (int i = 0; i < r->n; i++) {
        float row = 0.0f, col = 0.0f;
        for (int j = 0; j < r->n; j++) {
            row += r->lambda[i][j];
            col += r->lambda[j][i];
        }
        snprintf(msg, sizeof(msg), "%s: RGA row %d sums to 1", what, i);
        TEST_CHECK_NEAR(row, 1.0f, 1e-3f, msg);
        snprintf(msg, sizeof(msg), "%s: RGA column %d sums to 1", what, i);
        TEST_CHECK_NEAR(col, 1.0f, 1e-3f, msg);
    }
}

static void test_rga(void)
{
    /* --- Known 2x2, worked by hand ------------------------------------
     * K = [[2,1],[1,2]], det = 3, K^-1 = (1/3)[[2,-1],[-1,2]].
     * Lambda[0][0] = 2 * (2/3) = 4/3; Lambda[0][1] = 1 * (-1/3) = -1/3.
     * Physically: a mildly coupled pair where each loop must push about 33%
     * harder than its own open-loop gain suggests. */
    {
        float k[4] = {2.0f, 1.0f, 1.0f, 2.0f};
        bool v[4] = {true, true, true, true};
        autotune_rga_t r = pid_autotune_rga(k, v, 2);
        TEST_CHECK(r.valid, r.valid ? "2x2 RGA computes" : r.invalid_reason);
        TEST_CHECK(r.n == 2, "2x2 RGA uses both zones");
        TEST_CHECK_NEAR(r.lambda[0][0], 4.0f / 3.0f, 1e-4f, "K=[[2,1],[1,2]] gives Lambda[0][0] = 4/3");
        TEST_CHECK_NEAR(r.lambda[0][1], -1.0f / 3.0f, 1e-4f, "K=[[2,1],[1,2]] gives Lambda[0][1] = -1/3");
        TEST_CHECK_NEAR(r.lambda[1][1], 4.0f / 3.0f, 1e-4f, "K=[[2,1],[1,2]] gives Lambda[1][1] = 4/3");
        TEST_CHECK_NEAR(r.determinant, 3.0f, 1e-4f, "determinant of [[2,1],[1,2]] is 3");
        check_rga_sums_to_one(&r, "[[2,1],[1,2]]");
    }

    /* --- Non-symmetric 2x2: the transpose actually matters -------------
     * K = [[2,1],[4,3]], det = 2, K^-1 = (1/2)[[3,-1],[-4,2]].
     * Lambda[0][0] = 2*(3/2) = 3, Lambda[0][1] = 1*(-4/2) = -2. Computing
     * K .* K^-1 without the transpose would give Lambda[0][1] = -0.5 and a
     * row summing to 2.5, which is why the sum check is not decoration. */
    {
        float k[4] = {2.0f, 1.0f, 4.0f, 3.0f};
        bool v[4] = {true, true, true, true};
        autotune_rga_t r = pid_autotune_rga(k, v, 2);
        TEST_CHECK(r.valid, r.valid ? "non-symmetric 2x2 RGA computes" : r.invalid_reason);
        TEST_CHECK_NEAR(r.lambda[0][0], 3.0f, 1e-4f, "K=[[2,1],[4,3]] gives Lambda[0][0] = 3");
        TEST_CHECK_NEAR(r.lambda[0][1], -2.0f, 1e-4f, "K=[[2,1],[4,3]] gives Lambda[0][1] = -2 (transpose applied)");
        check_rga_sums_to_one(&r, "[[2,1],[4,3]]");
    }

    /* --- Decoupled kiln: the answer the page calls "independent" -------
     * Zero cross-gains give exactly the identity, whatever the diagonal
     * gains are. This is what a potter should see if their zones really are
     * thermally separate. */
    {
        float k[4] = {5.0f, 0.0f, 0.0f, 7.0f};
        bool v[4] = {true, true, true, true};
        autotune_rga_t r = pid_autotune_rga(k, v, 2);
        TEST_CHECK(r.valid, r.valid ? "decoupled 2x2 RGA computes" : r.invalid_reason);
        TEST_CHECK_NEAR(r.lambda[0][0], 1.0f, 1e-5f, "zero cross-gain gives Lambda[0][0] = 1 exactly");
        TEST_CHECK_NEAR(r.lambda[0][1], 0.0f, 1e-5f, "zero cross-gain gives Lambda[0][1] = 0");
    }

    /* --- Strong coupling, still computable ----------------------------
     * K = [[1,0.9],[0.9,1]] -> det 0.19, Lambda[0][0] = 1/0.19 = 5.263.
     * Well outside the page's 0.5-2.0 band: the zones nearly duplicate each
     * other and each loop's real authority is a fraction of what its own
     * step test measured. Must be REPORTED, not refused -- it is a genuine
     * measurement of a badly coupled kiln, not a numerical failure. */
    {
        float k[4] = {1.0f, 0.9f, 0.9f, 1.0f};
        bool v[4] = {true, true, true, true};
        autotune_rga_t r = pid_autotune_rga(k, v, 2);
        TEST_CHECK(r.valid, r.valid ? "strongly-coupled 2x2 is computed, not refused" : r.invalid_reason);
        TEST_CHECK_NEAR(r.lambda[0][0], 1.0f / 0.19f, 1e-2f, "K=[[1,.9],[.9,1]] gives Lambda[0][0] = 5.26");
        TEST_CHECK(r.lambda[0][0] > 2.0f, "strong coupling lands outside the page's 0.5-2.0 tolerable band");
        check_rga_sums_to_one(&r, "strongly coupled");
    }

    /* --- Negative diagonal: the pathological pairing -------------------
     * K = [[1,2],[2,1]] -- each zone affects its neighbour MORE than
     * itself. det = -3, Lambda[0][0] = -1/3. Negative means closing the
     * other loop reverses this loop's own sign, i.e. per-zone PID would
     * fight itself. The page must be able to say so, so this must compute. */
    {
        float k[4] = {1.0f, 2.0f, 2.0f, 1.0f};
        bool v[4] = {true, true, true, true};
        autotune_rga_t r = pid_autotune_rga(k, v, 2);
        TEST_CHECK(r.valid, r.valid ? "cross-dominant 2x2 is computed" : r.invalid_reason);
        TEST_CHECK_NEAR(r.lambda[0][0], -1.0f / 3.0f, 1e-4f, "K=[[1,2],[2,1]] gives a NEGATIVE Lambda[0][0]");
        check_rga_sums_to_one(&r, "cross-dominant");
    }

    /* --- Known 3x3 (block diagonal), worked by hand --------------------
     * Zone 0 isolated, zones 1 and 2 coupled as [[2,1],[1,2]]. The RGA of a
     * block-diagonal K is the block diagonal of the blocks' RGAs, so this
     * reuses the first case's 4/3 and -1/3 and additionally proves the 3x3
     * cofactor path agrees with the 2x2 one. */
    {
        float k[9] = {1.0f, 0.0f, 0.0f,
                      0.0f, 2.0f, 1.0f,
                      0.0f, 1.0f, 2.0f};
        bool v[9] = {true, true, true, true, true, true, true, true, true};
        autotune_rga_t r = pid_autotune_rga(k, v, 3);
        TEST_CHECK(r.valid, r.valid ? "3x3 RGA computes" : r.invalid_reason);
        TEST_CHECK(r.n == 3, "3x3 RGA uses all three zones");
        TEST_CHECK_NEAR(r.lambda[0][0], 1.0f, 1e-4f, "isolated zone 0 has Lambda = 1 in a 3x3");
        TEST_CHECK_NEAR(r.lambda[1][1], 4.0f / 3.0f, 1e-4f, "coupled zone 1 has Lambda = 4/3 in the 3x3");
        TEST_CHECK_NEAR(r.lambda[1][2], -1.0f / 3.0f, 1e-4f, "3x3 off-diagonal matches the 2x2 block's -1/3");
        TEST_CHECK_NEAR(r.determinant, 3.0f, 1e-3f, "determinant of the block-diagonal 3x3 is 3");
        check_rga_sums_to_one(&r, "3x3 block diagonal");
    }

    /* --- Exactly singular: must refuse --------------------------------
     * K = [[1,2],[2,4]] -- row 2 is twice row 1, so the two zones respond
     * identically to any duty and no controller can move them
     * independently. The RGA is undefined (division by zero), and a
     * fabricated large number would read as "extremely coupled" rather than
     * "not independently controllable at all". */
    {
        float k[4] = {1.0f, 2.0f, 2.0f, 4.0f};
        bool v[4] = {true, true, true, true};
        autotune_rga_t r = pid_autotune_rga(k, v, 2);
        TEST_CHECK(!r.valid, "an exactly singular K is refused");
        TEST_CHECK(r.status == AUTOTUNE_RGA_ERR_SINGULAR, "singular K reports the SINGULAR status specifically");
        TEST_CHECK(r.invalid_reason[0] != '\0', "a refused RGA carries a reason string for the page to show");
    }

    /* --- Near-singular at scale: must also refuse ----------------------
     * det here is 0.1 -- comfortably nonzero, so a bare `det == 0` test
     * would sail straight through and return Lambda around 1.6e6. But the
     * entries are ~400 degC/duty and the scale-aware floor is
     * 1e-4 * 400^2 = 16, so this is correctly rejected. This case is the
     * whole reason the threshold is relative: the same matrix expressed in
     * tenths of a degree would have a determinant 100x larger and must get
     * the same verdict. */
    {
        float k[4] = {100.0f, 200.0f, 200.0f, 400.001f};
        bool v[4] = {true, true, true, true};
        autotune_rga_t r = pid_autotune_rga(k, v, 2);
        TEST_CHECK(!r.valid, "a near-singular K (det nonzero but tiny for its scale) is refused");
        TEST_CHECK(r.status == AUTOTUNE_RGA_ERR_SINGULAR, "near-singular K reports SINGULAR");
    }

    /* --- Incomplete matrix: must refuse, not zero-pad ------------------
     * Only zone 0 has been autotuned, so only row 0 exists. Zero-padding
     * rows 1 and 2 would produce a singular matrix at best and a fictional
     * "your zones are independent" at worst. */
    {
        float k[9] = {10.0f, 2.0f, 1.0f,
                      0.0f, 0.0f, 0.0f,
                      0.0f, 0.0f, 0.0f};
        bool v[9] = {true, true, true, false, false, false, false, false, false};
        autotune_rga_t r = pid_autotune_rga(k, v, 3);
        TEST_CHECK(!r.valid, "a matrix with only one measured row is refused");
        TEST_CHECK(r.status == AUTOTUNE_RGA_ERR_INCOMPLETE, "one measured row reports INCOMPLETE, not SINGULAR");
    }

    /* A hole INSIDE an otherwise-complete pair is just as fatal: zone 1's
     * response to zone 0 never fitted, so the 2x2 over {0,1} contains an
     * unknown even though both zones have been run. */
    {
        float k[4] = {10.0f, 2.0f, 3.0f, 12.0f};
        bool v[4] = {true, true, false, true};
        autotune_rga_t r = pid_autotune_rga(k, v, 2);
        TEST_CHECK(!r.valid, "a single missing cell in a 2x2 is refused");
        TEST_CHECK(r.status == AUTOTUNE_RGA_ERR_INCOMPLETE, "one missing cell reports INCOMPLETE");
    }

    /* --- Partial 3x3: fall back to the complete 2x2 sub-block ----------
     * Zones 0 and 2 have been autotuned, zone 1 has not. The honest answer
     * is the RGA over {0,2} -- labelled as such -- rather than a 3x3 padded
     * with zeros for the zone nobody has measured. */
    {
        float k[9] = {10.0f, 0.0f, 2.0f,
                      0.0f,  0.0f, 0.0f,
                      2.0f,  0.0f, 10.0f};
        bool v[9] = {true, false, true,
                     false, false, false,
                     true, false, true};
        autotune_rga_t r = pid_autotune_rga(k, v, 3);
        TEST_CHECK(r.valid, r.valid ? "a complete 2x2 sub-block inside a partial 3x3 is used" : r.invalid_reason);
        TEST_CHECK(r.n == 2, "the sub-block is 2x2, not a zero-padded 3x3");
        TEST_CHECK(r.zone_index[0] == 0 && r.zone_index[1] == 2,
                   "the sub-block is labelled with the real zone numbers 0 and 2, not 0 and 1");
        TEST_CHECK_NEAR(r.lambda[0][0], 100.0f / 96.0f, 1e-4f, "sub-block RGA comes from zones 0 and 2's gains");
    }

    /* --- Fewer than two zones -----------------------------------------
     * A single loop cannot interact with itself; its "RGA" is the vacuous
     * scalar 1, and showing that would imply an independence measurement
     * that was never made. */
    {
        float k[1] = {10.0f};
        bool v[1] = {true};
        autotune_rga_t r = pid_autotune_rga(k, v, 1);
        TEST_CHECK(!r.valid, "a 1x1 matrix is refused");
        TEST_CHECK(r.status == AUTOTUNE_RGA_ERR_TOO_FEW_ZONES, "1x1 reports TOO_FEW_ZONES");
    }

    /* A NaN gain (a fit that blew up) must not propagate into Lambda, where
     * it would render as a display bug rather than a data problem. */
    {
        float k[4] = {10.0f, 2.0f, 2.0f, (float)NAN};
        bool v[4] = {true, true, true, true};
        autotune_rga_t r = pid_autotune_rga(k, v, 2);
        TEST_CHECK(!r.valid, "a NaN gain is refused rather than propagated into Lambda");
    }
}


/* S1 pin: SOURCE-mode output must stay bit-identical to the pre-S1 plant.
 * Scenario touches legacy + three-node zones, radiative loss, coupling,
 * noise and a welded relay. Expected bits captured before any S1 change. */
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static void source_pin_run(uint32_t out[6])
{
    sim_kiln_cfg_t c = {0};
    c.zone_count = 3;
    for (int i = 0; i < 3; i++) c.zone[i].plant = base_plant();
    c.zone[1].radiative_coeff_w_per_k4 = 2.0e-9f;
    c.zone[2].plant.node_model = SIM_NODE_THREE;
    c.zone[2].plant.c_e_j_per_c = 20000.0f; c.zone[2].plant.c_l_j_per_c = 40000.0f;
    c.zone[2].plant.c_s_j_per_c = 500.0f;
    c.zone[2].plant.g_el_w_per_c = 6.0f; c.zone[2].plant.g_ea_w_per_c = 2.0f;
    c.zone[2].plant.g_la_w_per_c = 3.0f; c.zone[2].plant.sensor_tau_s = 40.0f;
    c.zone[2].plant.sensor_bias_p = 0.5f; c.zone[2].plant.load_mass_mult = 1.5f;
    c.coupling_w_per_c[0][1] = 300.0f; c.coupling_w_per_c[1][0] = 200.0f;
    c.coupling_w_per_c[2][0] = 150.0f; c.coupling_w_per_c[1][2] = 100.0f;
    c.sensor_noise_c = 0.4f;
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &c);
    sim_kiln_inject_fault(&st, &c, 1, SIM_ZONE_FAULT_NONE);
    for (int k = 0; k < 3000; k++) {
        float d[3] = {0.9f, (k % 7) < 3 ? 1.0f : 0.2f, 0.6f};
        if (k == 1500) sim_kiln_inject_fault(&st, &c, 0, SIM_ZONE_FAULT_RELAY_WELDED);
        sim_kiln_step(&st, &c, d, DT_S);
    }
    for (int i = 0; i < 3; i++) {
        out[i] = fbits(sim_kiln_element_c(&st, i));
        out[3 + i] = fbits(sim_kiln_reading_c(&st, &c, i));
    }
}

static void test_source_pin(void)
{
    uint32_t got[6];
    source_pin_run(got);
#ifdef SIM_PIN_CAPTURE
    printf("PIN_CAPTURE %08x %08x %08x %08x %08x %08x\n", got[0], got[1], got[2], got[3], got[4], got[5]);
#endif
    static const uint32_t want[6] = {SIM_PIN_WANT};
    for (int i = 0; i < 6; i++) {
        TEST_CHECK(got[i] == want[i], "SOURCE mode output is bit-identical to the pre-S1 plant");
    }
}

/* ---------------------------- S1 tests ---------------------------------- */

static void run_to_steady(sim_kiln_state_t *st, sim_kiln_cfg_t *cfg, const float *duty, float dt, int steps)
{
    for (int k = 0; k < steps; k++) sim_kiln_step(st, cfg, duty, dt);
}

/* Exchange conserves energy: with no ambient loss, symmetric exchange moves
 * heat between equal-mass zones without creating or destroying it, so the
 * mean temperature is invariant and the zones converge to it. */
static void test_exchange_conservation(void)
{
    sim_kiln_cfg_t c = {0};
    c.zone_count = 3;
    for (int i = 0; i < 3; i++) {
        c.zone[i].plant = base_plant();
        c.zone[i].plant.loss_coeff_w_per_c = 0.0f;
    }
    c.coupling_mode = SIM_COUPLING_EXCHANGE;
    c.exchange_w_per_c[0][1] = c.exchange_w_per_c[1][0] = 8.0f;
    c.exchange_w_per_c[1][2] = c.exchange_w_per_c[2][1] = 5.0f;
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &c);
    st.zone[0].element_c = 300.0f; st.zone[1].element_c = 100.0f; st.zone[2].element_c = 200.0f;
    float duty[3] = {0, 0, 0};
    for (int k = 0; k < 20000; k++) sim_kiln_step(&st, &c, duty, DT_S);
    float mean = (sim_kiln_element_c(&st, 0) + sim_kiln_element_c(&st, 1) + sim_kiln_element_c(&st, 2)) / 3.0f;
    TEST_CHECK_NEAR(mean, 200.0f, 0.05f, "exchange conserves total heat (mean temperature invariant)");
    for (int i = 0; i < 3; i++)
        TEST_CHECK_NEAR(sim_kiln_element_c(&st, i), 200.0f, 0.5f, "exchange equalises zone temperatures");

    /* Equilibrium with drive and losses: delivered power == lost power (the
     * exchange term itself must sum to zero across zones). */
    sim_kiln_cfg_t d = {0};
    d.zone_count = 3;
    for (int i = 0; i < 3; i++) d.zone[i].plant = base_plant();
    d.zone[1].radiative_coeff_w_per_k4 = 1.0e-9f;
    d.zone[2].extra_loss_w_per_c = 2.0f;
    d.coupling_mode = SIM_COUPLING_EXCHANGE;
    d.exchange_w_per_c[0][1] = d.exchange_w_per_c[1][0] = 12.0f;
    d.exchange_w_per_c[1][2] = d.exchange_w_per_c[2][1] = 7.0f;
    float u[3] = {0.8f, 0.3f, 0.6f}, el[3];
    TEST_CHECK(sim_kiln_steady_state(&d, NULL, u, el, NULL), "steady state converges");
    sim_kiln_state_t sd;
    sim_kiln_reset(&sd, &d);
    run_to_steady(&sd, &d, u, DT_S, 14000);
    double p_in = 0.0, p_out = 0.0;
    for (int i = 0; i < 3; i++) {
        double t = sim_kiln_element_c(&sd, i), tk = t + 273.15, ak = 293.15;
        TEST_CHECK_NEAR((float)t, el[i], 0.1f, "plant long-run element temperature matches Newton (exchange equilibrium)");
        p_in += (double)u[i] * 2000.0;
        p_out += 5.0 * (t - 20.0) + (double)d.zone[i].extra_loss_w_per_c * (t - 20.0) +
                 (double)d.zone[i].radiative_coeff_w_per_k4 * (tk * tk * tk * tk - ak * ak * ak * ak);
    }
    TEST_CHECK_NEAR((float)(p_in / p_out), 1.0f, 2e-3f, "exchange equilibrium: total power in equals total loss");
}

static float rel_err(float a, float b) { return fabsf(a - b) / fmaxf(fabsf(b), 1e-6f); }

/* Ground truth vs a long-run finite difference of the plant itself. */
static void test_ground_truth(void)
{
    /* (a) legacy zones, exchange + radiation + lid loss. */
    sim_kiln_cfg_t c = {0};
    c.zone_count = 2;
    c.zone[0].plant = base_plant();
    c.zone[1].plant = base_plant();
    c.zone[1].plant.thermal_mass_j_per_c = 90000.0f;
    c.zone[0].radiative_coeff_w_per_k4 = 3.0e-9f;
    c.zone[1].extra_loss_w_per_c = 1.5f;
    c.coupling_mode = SIM_COUPLING_EXCHANGE;
    c.exchange_w_per_c[0][1] = c.exchange_w_per_c[1][0] = 4.0f;
    float hold[2] = {0.5f, 0.4f};
    sim_kiln_linearisation_t lin;
    TEST_CHECK(sim_kiln_linearise(&c, NULL, hold, &lin), "linearise converges (legacy exchange)");
    float fd[2][2];
    for (int j = 0; j < 2; j++) {
        float rd[2][2];
        for (int s = 0; s < 2; s++) {
            float d[2] = {hold[0], hold[1]};
            d[j] += s ? 0.025f : -0.025f;
            sim_kiln_state_t st;
            sim_kiln_reset(&st, &c);
            run_to_steady(&st, &c, d, DT_S, 12000);
            for (int i = 0; i < 2; i++) rd[s][i] = sim_kiln_reading_c(&st, &c, i);
        }
        for (int i = 0; i < 2; i++) fd[i][j] = (rd[1][i] - rd[0][i]) / 0.05f;
    }
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 2; j++)
            TEST_CHECK(rel_err(lin.g_inc[i][j], fd[i][j]) < 0.01f, "incremental G matches long-run finite difference within 1% (legacy)");
    /* the sim's own steady state matches Newton */
    {
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &c);
        run_to_steady(&st, &c, hold, DT_S, 12000);
        for (int i = 0; i < 2; i++)
            TEST_CHECK_NEAR(sim_kiln_reading_c(&st, &c, i), lin.t_reading_c[i], 0.1f, "Newton steady state matches the long-run plant");
    }
    /* secant from zero drive differs from incremental under radiation but both are finite */
    TEST_CHECK(lin.g_sec[0][0] > 0.0f && lin.g_sec[0][0] > lin.g_inc[0][0] * 0.9f, "secant gain is at least about the incremental gain under radiation");
}

static int near_rel(float a, float b, float rel) { return fabsf(a - b) <= rel * fabsf(b); }

static const char *k_big_names[] = {"big_uncoupled", "big_rad30", "big_rad60", "big_coupling_weak", "big_coupling_medium",
    "big_coupling_strong", "big_coupling_vstrong", "big_underpowered_top", "big_uneven_power70",
    "big_top_loss_x1p5", "big_dead_time_x2", "big_load_1x", "big_load_1p5x", "big_load_3x"};
#define N_BIG ((int)(sizeof(k_big_names) / sizeof(k_big_names[0])))

/* All 9 G cells of every big preset against a long-run finite difference of
 * the plant, at dt=1 and dt=5. Starts from the exact hold steady state. */
static void test_big_all_cells(void)
{
    for (int n = 0; n < N_BIG; n++) {
        sim_kiln_cfg_t c;
        sim_kiln_preset_by_name(k_big_names[n], &c);
        float hold[3] = {0.55f, 0.55f, 0.55f};
        sim_kiln_linearisation_t lin;
        if (!sim_kiln_linearise(&c, NULL, hold, &lin)) {
            TEST_CHECK(false, k_big_names[n]);
            continue;
        }
        for (int dti = 0; dti < 2; dti++) {
            float dt = dti ? 5.0f : 1.0f;
            int steps = (int)(9.0f * lin.tau_dom_s / dt);
            for (int j = 0; j < 3; j++) {
                float rd[2][3];
                for (int sgn = 0; sgn < 2; sgn++) {
                    float d[3] = {hold[0], hold[1], hold[2]};
                    d[j] += sgn ? 0.025f : -0.025f;
                    sim_kiln_state_t st;
                    sim_kiln_reset(&st, &c);
                    sim_kiln_set_steady(&st, &c, hold);
                    run_to_steady(&st, &c, d, dt, steps);
                    for (int i = 0; i < 3; i++) {
                        rd[sgn][i] = st.zone[i].sensor_c;
                        TEST_CHECK(!st.zone[i].delay_truncated, "no preset truncates the delay ring at dt 1 or 5 (incl. x3 dead time at dt=1)");
                    }
                }
                for (int i = 0; i < 3; i++) {
                    float fd = (rd[1][i] - rd[0][i]) / 0.05f;
                    TEST_CHECK(rel_err(lin.g_inc[i][j], fd) < 0.01f,
                               "big-kiln incremental G cell matches long-run finite difference within 1% (all 9 cells, dt 1 and 5)");
                }
            }
        }
    }
}

/* Plant approaches its Newton steady state to within 0.05 C from below and
 * from above (float32 Euler used to stick 0.1-0.6 C short). */
static void test_big_approach(void)
{
    sim_kiln_cfg_t c;
    sim_kiln_preset_by_name("big_coupling_medium", &c);
    float hold[3] = {0.55f, 0.55f, 0.55f}, ref[3];
    sim_kiln_linearisation_t lin;
    TEST_CHECK(sim_kiln_linearise(&c, NULL, hold, &lin), "linearise (approach test)");
    TEST_CHECK(sim_kiln_steady_state(&c, NULL, hold, NULL, ref), "newton (approach test)");
    for (int dti = 0; dti < 2; dti++) {
        float dt = dti ? 5.0f : 1.0f;
        int steps = (int)(13.0f * lin.tau_dom_s / dt);
        for (int from_above = 0; from_above < 2; from_above++) {
            sim_kiln_state_t st;
            sim_kiln_reset(&st, &c);
            if (from_above) {
                float hi[3] = {1.0f, 1.0f, 1.0f};
                sim_kiln_set_steady(&st, &c, hi);
            }
            run_to_steady(&st, &c, hold, dt, steps);
            for (int i = 0; i < 3; i++)
                TEST_CHECK_NEAR(st.zone[i].sensor_c, ref[i], 0.05f, "steady state approached within 0.05 C of Newton (below and above, dt 1 and 5)");
        }
    }
}

/* Simulated-step two-point fit, written independently of the library's. */
static bool test_two_point_fit(const sim_kiln_cfg_t *cfg, const float *hold, int j, float *l, float *tau)
{
    sim_kiln_cfg_t c = *cfg;
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &c);
    sim_kiln_set_steady(&st, &c, hold);
    float d[3] = {hold[0], hold[1], hold[2]};
    d[j] += 0.03f;
    float r0 = st.zone[j].sensor_c;
    enum { N = 30000 };
    static float y[N];
    for (int k = 0; k < N; k++) { sim_kiln_step(&st, &c, d, 5.0f); y[k] = st.zone[j].sensor_c - r0; }
    float rise = y[N - 1];
    float t28 = -1, t63 = -1;
    for (int k = 1; k < N; k++) {
        if (t28 < 0 && y[k] >= 0.283f * rise) t28 = 5.0f * (float)(k + 1);
        if (t63 < 0 && y[k] >= 0.632f * rise) { t63 = 5.0f * (float)(k + 1); break; }
    }
    if (t28 < 0 || t63 < 0) return false;
    *tau = 1.5f * (t63 - t28);
    *l = t63 - *tau;
    return true;
}

/* DIAGNOSTIC only: the two-point fit is not a truth for this plant (see sim_kiln_linearisation_t). */
static void test_apparent_fopdt(void)
{
    const char *names[] = {"big_rad30", "big_rad60", "big_coupling_medium"};
    for (int n = 0; n < 3; n++) {
        sim_kiln_cfg_t c;
        sim_kiln_preset_by_name(names[n], &c);
        float hold[3] = {0.55f, 0.55f, 0.55f};
        sim_kiln_linearisation_t lin;
        TEST_CHECK(sim_kiln_linearise(&c, NULL, hold, &lin), "linearise (apparent FOPDT)");
        TEST_CHECK_NEAR(lin.transport_s[0], 180.0f, 0.5f, "transport dead time = delay + TC sheath lag, reported separately");
        float l, tau;
        TEST_CHECK(test_two_point_fit(&c, hold, 0, &l, &tau), "independent two-point fit of a long simulated step");
        TEST_CHECK(fabsf(lin.l_raw_s[0] - l) < 0.05f * tau + 5.0f, "ground-truth apparent L (raw t63 - tau) matches a fit of a long simulated step");
        TEST_CHECK(fabsf(lin.l_apparent_s[0] - fmaxf(l, 0.0f)) < 0.05f * tau + 5.0f, "clamped apparent L matches the fit, not the 180 s transport");
        TEST_CHECK(fabsf(lin.tau_iso_s[0] - tau) < 0.05f * tau + 10.0f && lin.tau_iso_s[0] < lin.tau_dom_s, "ground-truth apparent tau matches a fit of a long simulated step");
    }
}

/* Solve per-zone duties that put every reading at T_test (damped Newton, any zone count). */
static bool solve_hold(const sim_kiln_cfg_t *c, float *d, float *rd_out)
{
    const int n = c->zone_count;
    const float t = SIM_KILN_BIG_T_TEST_C;
    for (int i = 0; i < 3; i++) d[i] = 0.55f; /* all three, whatever n: dd[] below copies d[0..2] */
    for (int it = 0; it < 60; it++) {
        float r[3];
        if (!sim_kiln_steady_state(c, NULL, d, NULL, r)) return false;
        double e[3], sum = 0.0;
        for (int i = 0; i < n; i++) { e[i] = (double)t - r[i]; sum += fabs(e[i]); }
        if (sum < 0.01) { memcpy(rd_out, r, sizeof(float) * (size_t)n); return true; }
        double J[3][4];
        for (int j = 0; j < n; j++) {
            float dd[3] = {d[0], d[1], d[2]}, rr[3];
            dd[j] += 0.005f;
            if (!sim_kiln_steady_state(c, NULL, dd, NULL, rr)) return false;
            for (int i = 0; i < n; i++) J[i][j] = (rr[i] - r[i]) / 0.005;
        }
        for (int i = 0; i < n; i++) J[i][n] = e[i];
        for (int col = 0; col < n; col++) { /* Gaussian elimination, partial pivoting */
            int piv = col;
            for (int r2 = col + 1; r2 < n; r2++) if (fabs(J[r2][col]) > fabs(J[piv][col])) piv = r2;
            if (fabs(J[piv][col]) < 1e-9) return false;
            for (int k = 0; k <= n; k++) { double tmp = J[col][k]; J[col][k] = J[piv][k]; J[piv][k] = tmp; }
            for (int r2 = col + 1; r2 < n; r2++) {
                double f = J[r2][col] / J[col][col];
                for (int k = col; k <= n; k++) J[r2][k] -= f * J[col][k];
            }
        }
        double dx[3];
        for (int r2 = n - 1; r2 >= 0; r2--) {
            double v = J[r2][n];
            for (int k = r2 + 1; k < n; k++) v -= J[r2][k] * dx[k];
            dx[r2] = v / J[r2][r2];
        }
        for (int k = 0; k < n; k++) d[k] += (float)dx[k];
    }
    return false;
}

/* Every variant is coupled (medium or stronger), T_test is reachable below
 * saturation with margin, and G has real off-diagonals. */
static void test_big_variants(void)
{
    for (int n = 0; n < N_BIG; n++) {
        sim_kiln_cfg_t c;
        sim_kiln_preset_by_name(k_big_names[n], &c);
        float d[3], r[3];
        bool ok = solve_hold(&c, d, r);
        TEST_CHECK(ok, "T_test reachable on every big preset (hold duties solved)");
        if (ok) {
            for (int i = 0; i < 3; i++)
                TEST_CHECK(d[i] > 0.2f && d[i] < 0.98f, "hold duty at T_test within (0.2, 0.98) on every zone of every big preset");
#ifdef SIM_PRESET_TABLE
            printf("PRESET_TABLE %-24s duty %.3f %.3f %.3f\n", k_big_names[n], d[0], d[1], d[2]);
#endif
        }
        float hold[3] = {0.55f, 0.55f, 0.55f};
        sim_kiln_linearisation_t lin;
        TEST_CHECK(sim_kiln_linearise(&c, NULL, hold, &lin), "linearise (variant coupling)");
        if (strstr(k_big_names[n], "load") == NULL) {
            TEST_CHECK(fabsf(lin.tau_dom_s - 10800.0f) < 216.0f, "tau_dom is 3 h within 2% on every non-load big preset");
        }
        {
            /* the soak mass (refractory + ware) settles below, but not far below, the reading at a hold */
            sim_kiln_state_t st;
            sim_kiln_reset(&st, &c);
            sim_kiln_set_steady(&st, &c, hold);
            float off = st.zone[1].sensor_node_c - st.zone[1].load_c;
            TEST_CHECK(off > 0.0f && off < 40.0f, "at a hold the soak-mass node sits within 40 C below the reading");
        }
        if (strcmp(k_big_names[n], "big_uncoupled") != 0) {
            TEST_CHECK(lin.g_inc[0][1] > 0.02f * lin.g_inc[0][0] && lin.g_inc[2][1] > 0.02f * lin.g_inc[2][2],
                       "every preset except the uncoupled control has nonzero off-diagonal G (adjacent zones coupled)");
        } else {
            TEST_CHECK(fabsf(lin.g_inc[0][1]) < 1e-3f * lin.g_inc[0][0], "the uncoupled control preset has zero off-diagonal G");
        }
#ifdef SIM_PRESET_TABLE
        printf("PRESET_F %-22s own0 KuK %.1f Tu %.0f tau %.0f L %.0f | common KuK %.1f Tu %.0f tau %.0f L %.0f | tauclimb own %.0f com %.0f\n", k_big_names[n],
               lin.ku_k_own[0], lin.tu_own_s[0], lin.tau_u_own_s[0], lin.l_u_own_s[0], lin.ku_k_common, lin.tu_common_s,
               lin.tau_u_common_s, lin.l_u_common_s, lin.tau_climb_own_s[0], lin.tau_climb_common_s);
#endif
#ifdef SIM_PRESET_TABLE
        printf("PRESET_G %-24s tau_dom %.0f L_raw %.0f %.0f %.0f tau_iso %.0f cond-ish offdiag01/diag %.3f 02/diag %.3f\n", k_big_names[n],
               lin.tau_dom_s, lin.l_raw_s[0], lin.l_raw_s[1], lin.l_raw_s[2], lin.tau_iso_s[0],
               lin.g_inc[0][1] / lin.g_inc[0][0], lin.g_inc[0][2] / lin.g_inc[0][0]);
#endif
    }
}

static void test_load_scaling(void)
{
    sim_kiln_cfg_t a, b, f;
    sim_kiln_preset_by_name("big_load_1x", &a);
    sim_kiln_preset_by_name("big_load_3x", &b);
    sim_kiln_preset_by_name("big_load_1p5x", &f);
    const sim_plant_cfg_t *pa = &a.zone[0].plant, *pb = &b.zone[0].plant, *pf = &f.zone[0].plant;
    float ma = pa->c_e_j_per_c + pa->c_l_fixed_j_per_c + pa->c_l_j_per_c * pa->load_mass_mult;
    float mb = pb->c_e_j_per_c + pb->c_l_fixed_j_per_c + pb->c_l_j_per_c * pb->load_mass_mult;
    float mf = pf->c_e_j_per_c + pf->c_l_fixed_j_per_c + pf->c_l_j_per_c * pf->load_mass_mult;
    TEST_CHECK(mb / ma > 1.3f && mb / ma < 1.6f, "a full load (3x) adds 30-60% to total mass, not 200%");
    TEST_CHECK(mf / ma > 1.05f && mf / ma < mb / ma, "furniture (1.5x) adds a smaller share");
    float hold[3] = {0.55f, 0.55f, 0.55f}, ta, tb;
    TEST_CHECK(sim_kiln_slowest_tau(&a, NULL, hold, &ta) && sim_kiln_slowest_tau(&b, NULL, hold, &tb), "tau for load presets");
    TEST_CHECK(tb / ta > 1.3f && tb / ta < 1.6f, "load multiplier scales tau_dom by the added mass share");
}

/* Weak element is independent of the fault slot; TC_DETACHED ground truth;
 * three-node weak/supply paths. */
static void test_weak_independent_and_threenode(void)
{
    sim_kiln_cfg_t c = two_zone_cfg(0.0f);
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &c);
    sim_kiln_inject_element_weak(&st, &c, 0, 0.5f);
    sim_kiln_inject_fault(&st, &c, 0, SIM_ZONE_FAULT_TC_FROZEN);
    TEST_CHECK(st.weak_fraction[0] == 0.5f && st.fault[0] == SIM_ZONE_FAULT_TC_FROZEN, "a TC fault does not clear a weak element");
    sim_kiln_inject_fault(&st, &c, 0, SIM_ZONE_FAULT_NONE);
    TEST_CHECK(st.weak_fraction[0] == 0.5f, "clearing the fault slot does not heal a weak element");

    /* TC_DETACHED ground truth equals the plant */
    sim_kiln_state_t sd;
    sim_kiln_reset(&sd, &c);
    sim_kiln_inject_fault(&sd, &c, 0, SIM_ZONE_FAULT_TC_DETACHED);
    float duty[2] = {1.0f, 0.5f}, rd[2];
    run_to_steady(&sd, &c, duty, DT_S, 12000);
    TEST_CHECK(sim_kiln_steady_state(&c, &sd, duty, NULL, rd), "steady state with a detached TC");
    TEST_CHECK_NEAR(rd[0], sim_kiln_reading_c(&sd, &c, 0), 0.1f, "ground truth honours TC_DETACHED");

    /* three-node weak + supply walk: arm b is driven with the power arm a's
     * weak element and walking supply deliver (P * weak * m_k, m_k read from
     * a's state each step), so dropping the (m-1) term of the own-power
     * adjustment in the three-node path makes the arms diverge. */
    sim_kiln_cfg_t a, b;
    sim_kiln_preset_by_name("big_rad30", &a);
    b = a;
    a.zone_count = b.zone_count = 1;
    a.supply_walk_amp = 0.02f;
    a.supply_walk_seed = 9u;
    b.supply_walk_amp = 0.0f;
    const float p0 = a.zone[0].plant.heater_power_w;
    sim_kiln_state_t sa, sb;
    sim_kiln_reset(&sa, &a);
    sim_kiln_reset(&sb, &b);
    sim_kiln_inject_element_weak(&sa, &a, 0, 0.5f);
    float u1[1] = {0.8f};
    for (int k = 0; k < 20000; k++) {
        b.zone[0].plant.heater_power_w = p0 * 0.5f * sa.supply_mult;
        sim_kiln_step(&sa, &a, u1, 3.0f);
        sim_kiln_step(&sb, &b, u1, 3.0f);
    }
    TEST_CHECK_NEAR(sim_kiln_element_c(&sa, 0), sim_kiln_element_c(&sb, 0), 0.05f, "three-node weak and supply walk equal the same zone driven at P*weak*m_k");
    TEST_CHECK(sim_kiln_element_c(&sa, 0) > 100.0f, "the three-node weak path actually heated (non-vacuous)");
}

/* Reviewer's reference model (big_coupling_medium before the g_el rework):
 * 3 zones, three-node, exchange-coupled, hold 55%. Values from an independent
 * Python (scipy) frequency-response analysis. */
static sim_kiln_cfg_t reference_medium(void)
{
    sim_kiln_cfg_t c = {0};
    c.zone_count = 3;
    c.coupling_mode = SIM_COUPLING_EXCHANGE;
    c.compensated_accumulation = true;
    for (int i = 0; i < 3; i++) {
        sim_plant_cfg_t *z = &c.zone[i].plant;
        z->ambient_c = 20.0f; z->node_model = SIM_NODE_THREE; z->heater_power_w = 9000.0f;
        z->c_e_j_per_c = 6651.4f; z->c_l_j_per_c = 59862.9f; z->load_mass_mult = 1.0f;
        z->g_el_w_per_c = 25.4952f; z->g_ea_w_per_c = 2.8682f; z->g_la_w_per_c = 0.3227f;
        z->c_s_j_per_c = 200.0f; z->sensor_tau_s = 60.0f; z->sensor_bias_p = 0.8333333f;
        z->sensor_delay_s = 120.0f;
        c.zone[i].radiative_coeff_w_per_k4 = 4.097999e-10f;
    }
    c.exchange_w_per_c[0][1] = c.exchange_w_per_c[1][0] = c.exchange_w_per_c[1][2] = c.exchange_w_per_c[2][1] = 3.7494f;
    return c;
}


static void test_frequency_truth(void)
{
    sim_kiln_cfg_t c = reference_medium();
    float hold[3] = {0.55f, 0.55f, 0.55f};
    sim_kiln_linearisation_t lin;
    TEST_CHECK(sim_kiln_linearise(&c, NULL, hold, &lin), "linearise (reference medium)");
    TEST_CHECK(near_rel(lin.ku_k_own[0], 12.3f, 0.02f), "own loop Ku*K matches the independent analysis (12.3)");
    TEST_CHECK(near_rel(lin.tu_own_s[0], 542.0f, 0.02f), "own loop ultimate period matches (542 s)");
    TEST_CHECK(near_rel(lin.tau_u_own_s[0], 1057.0f, 0.02f), "own loop matched tau matches (1057 s)");
    TEST_CHECK(near_rel(lin.l_u_own_s[0], 143.0f, 0.02f), "own loop matched L matches (143 s)");
    TEST_CHECK(near_rel(lin.ku_k_common, 16.1f, 0.02f), "common-mode Ku*K matches (16.1)");
    TEST_CHECK(near_rel(lin.tu_common_s, 552.0f, 0.02f), "common-mode ultimate period matches (552 s)");
    TEST_CHECK(near_rel(lin.tau_u_common_s, 1412.0f, 0.02f), "common-mode matched tau matches (1412 s)");
    TEST_CHECK(near_rel(lin.l_u_common_s, 143.0f, 0.02f), "common-mode matched L matches (143 s)");
    TEST_CHECK(near_rel(lin.k_climb_c_per_s[0], 0.1353f, 0.01f), "climb rate k' matches (0.1353 C/s per duty)");
    TEST_CHECK(near_rel(lin.tau_climb_common_s, 8852.0f, 0.02f), "common climb tau matches (8852 s)");
    TEST_CHECK(near_rel(lin.tau_climb_own_s[0], 6491.0f, 0.02f), "own climb tau matches (6491 s)");
    TEST_CHECK(near_rel(lin.k_own[0], lin.g_inc[0][0], 0.005f), "frequency-response DC gain equals the Newton finite-difference gain");
    /* per-zone phase at wc: checked against a sine sweep of the nonlinear sim in test_sine_sweep_vs_truth */

    /* the x3 dead-time zone has the larger L */
    sim_kiln_cfg_t x3;
    sim_kiln_preset_by_name("big_dead_time_x2", &x3);
    {
        sim_kiln_cfg_t alias;
        TEST_CHECK(sim_kiln_preset_by_name("big_dead_time_x3", &alias) && alias.zone[1].plant.sensor_delay_s == x3.zone[1].plant.sensor_delay_s, "old name big_dead_time_x3 stays an alias of big_dead_time_x2");
    }
    TEST_CHECK(sim_kiln_linearise(&x3, NULL, hold, &lin), "linearise (x3 dead time)");
    if (getenv("KILN_SIM_TABLE")) printf("X3 L_u_own %.1f %.1f %.1f Tu_own %.0f %.0f %.0f Tu_c %.0f L_c %.0f margin %.2f\n", lin.l_u_own_s[0], lin.l_u_own_s[1], lin.l_u_own_s[2], lin.tu_own_s[0], lin.tu_own_s[1], lin.tu_own_s[2], lin.tu_common_s, lin.l_u_common_s, lin.phase_margin_common_rad);
    TEST_CHECK(lin.l_u_own_s[1] > lin.l_u_own_s[0] + 60.0f, "the long dead-time zone has a larger matched L");
    /* the preset sits off a phase fold: common-mode Tu ~538 s, L ~139 s, no earlier dip toward -pi */
    TEST_CHECK(near_rel(lin.tu_common_s, 538.0f, 0.03f), "dead-time preset common-mode Tu ~538 s");
    TEST_CHECK(near_rel(lin.l_u_common_s, 139.0f, 0.05f), "dead-time preset common-mode L ~139 s");
    TEST_CHECK(lin.phase_margin_common_rad >= 0.2f, "dead-time preset common-mode phase never dips within 0.2 rad of -pi before wc");
    /* a 3-4% delay change must not move Tu_c by tens of percent (the old x3 preset sat on the fold) */
    sim_kiln_cfg_t x3b = x3;
    x3b.zone[1].plant.sensor_delay_s *= 1.04f;
    sim_kiln_linearisation_t lb;
    TEST_CHECK(sim_kiln_linearise(&x3b, NULL, hold, &lb), "linearise (delay +4%)");
    TEST_CHECK(fabsf(lb.tu_common_s - lin.tu_common_s) < 0.05f * lin.tu_common_s, "Tu_c moves < 5% for a 4% delay change (well conditioned)");
    {
        /* non-vacuous: the previous x3 (middle zone x3 = 360 s) is on the fold and the field says so */
        sim_kiln_big_params_t bp;
        sim_kiln_big_params_default(&bp);
        bp.coupling_ratio = 0.5f;
        bp.dead_time_mult[1] = 3.0f;
        sim_kiln_cfg_t old;
        sim_kiln_linearisation_t lo;
        TEST_CHECK(sim_kiln_preset_big(&bp, &old) && sim_kiln_linearise(&old, NULL, hold, &lo), "linearise (old x3 delays)");
        TEST_CHECK(lo.phase_margin_common_rad < 0.2f, "the old x3 preset is flagged ill-conditioned (phase dip within 0.2 rad of -pi)");
    }
}

/* ---- S1 GT: independent checks of the frequency-response truth ---- */

/* Hand-computable FOPDT (+ optional sensor lag): one-node plant, K = P/loss, tau = C/loss, delay L, no radiation.
 * Ultimate point solved here by bisection: atan(w tau) + atan(w lag) + w L = pi, Ku K = sqrt(1+(w tau)^2) sqrt(1+(w lag)^2). */
static sim_kiln_cfg_t fopdt_cfg(float lag_s)
{
    sim_kiln_cfg_t c = {0};
    c.zone_count = 1;
    c.zone[0].plant.ambient_c = 20.0f;
    c.zone[0].plant.thermal_mass_j_per_c = 5000.0f;
    c.zone[0].plant.heater_power_w = 2000.0f;
    c.zone[0].plant.loss_coeff_w_per_c = 5.0f;
    c.zone[0].plant.sensor_delay_s = 100.0f;
    c.zone[0].plant.sensor_lag_tau_s = lag_s;
    return c;
}

static void fopdt_hand_solution(double lag, double *tu, double *kuk)
{
    const double tau = 1000.0, L = 100.0, pi = 3.14159265358979323846;
    double lo = 1e-6, hi = pi / L;
    for (int i = 0; i < 100; i++) {
        double w = 0.5 * (lo + hi);
        if (atan(w * tau) + atan(w * lag) + w * L < pi) lo = w; else hi = w;
    }
    const double wu = 0.5 * (lo + hi);
    *tu = 2.0 * pi / wu;
    *kuk = sqrt(1.0 + wu * tau * wu * tau) * sqrt(1.0 + wu * lag * wu * lag);
}

static void test_fopdt_analytic_truth(void)
{
    const double K = 400.0, tau = 1000.0, L = 100.0;
    float hold[1] = {0.5f};
    for (int with_lag = 0; with_lag < 2; with_lag++) {
        const double lag = with_lag ? 30.0 : 0.0;
        sim_kiln_cfg_t c = fopdt_cfg((float)lag);
        double tu, kuk;
        fopdt_hand_solution(lag, &tu, &kuk);
        sim_kiln_linearisation_t lin;
        TEST_CHECK(sim_kiln_linearise(&c, NULL, hold, &lin), "linearise (FOPDT)");
        if (getenv("KILN_SIM_TABLE")) printf("FOPDT lag %.0f analytic Tu %.2f KuK %.4f; sim Tu %.2f KuK %.4f K %.3f tau_u %.1f L_u %.1f\n", lag, tu, kuk, (double)lin.tu_own_s[0], (double)lin.ku_k_own[0], (double)lin.k_own[0], (double)lin.tau_u_own_s[0], (double)lin.l_u_own_s[0]);
        TEST_CHECK(fabs(lin.k_own[0] - K) < 0.01 * K, "FOPDT DC gain = P/loss (400 C/duty)");
        if (!with_lag) {
            TEST_CHECK(fabs(lin.tu_own_s[0] - tu) < 0.01 * tu, "FOPDT Tu matches the hand solution of atan(w tau) + w L = pi");
            TEST_CHECK(fabs(lin.ku_k_own[0] - kuk) < 0.01 * kuk, "FOPDT Ku*K = sqrt(1 + (wu tau)^2)");
            TEST_CHECK(fabs(lin.tau_u_own_s[0] - tau) < 0.02 * tau, "matched tau recovers the true tau of a pure FOPDT");
            TEST_CHECK(fabs(lin.l_u_own_s[0] - L) < 0.02 * L, "matched L recovers the true delay of a pure FOPDT");
        } else {
            TEST_CHECK(fabs(lin.tu_own_s[0] - tu) < 0.01 * tu, "lagged FOPDT Tu matches the hand solution of atan(w tau) + atan(w lag) + w L = pi");
            TEST_CHECK(fabs(lin.ku_k_own[0] - kuk) < 0.01 * kuk, "lagged FOPDT Ku*K matches the hand product of magnitudes");
        }
    }
}

/* Drives every zone j at hold[j] + wts[j]*amp*sin(w t) from the exact steady state (dt 1 s, input sampled at the step midpoint),
 * fits mean + drift + sin + cos to each zone's reading and to their mean over the last periods-2 periods.
 * Outputs index 0..n-1 per zone and index n for the mean reading: gain (C per unit of the common input) and phase (rad,
 * response relative to the input sine). */
static void sine_fit(const sim_kiln_cfg_t *c, const float *hold, const float *wts, float amp, float w, int periods, float *gain, float *phase)
{
    sim_kiln_state_t st;
    sim_kiln_reset(&st, (sim_kiln_cfg_t *)c);
    sim_kiln_set_steady(&st, c, hold);
    const float dt = 1.0f;
    const int n = c->zone_count;
    const double period = 6.28318530717958647692 / (double)w;
    const int steps = (int)(period * periods / dt);
    const int n0 = (int)(period * 2.0 / dt);
    double ata[4][4] = {{0}}, atb[SIM_KILN_MAX_ZONES + 1][4] = {{0}};
    float d[SIM_KILN_MAX_ZONES];
    for (int k = 0; k < steps; k++) {
        double t = (double)k * dt;
        for (int j = 0; j < n; j++) d[j] = hold[j] + (wts ? wts[j] : 1.0f) * amp * (float)sin((double)w * (t + 0.5 * dt));
        sim_kiln_step(&st, c, d, dt);
        if (k >= n0) {
            double tt = (double)(k + 1) * dt;
            double r[4] = {1.0, tt / period, sin((double)w * tt), cos((double)w * tt)};
            double y[SIM_KILN_MAX_ZONES + 1], sum = 0.0;
            for (int j = 0; j < n; j++) { y[j] = (double)sim_kiln_reading_c(&st, c, j); sum += y[j]; }
            y[n] = sum / n;
            for (int a = 0; a < 4; a++) {
                for (int ch = 0; ch <= n; ch++) atb[ch][a] += r[a] * y[ch];
                for (int b = 0; b < 4; b++) ata[a][b] += r[a] * r[b];
            }
        }
    }
    for (int ch = 0; ch <= n; ch++) {
        double m[4][5];
        for (int a = 0; a < 4; a++) { for (int b = 0; b < 4; b++) m[a][b] = ata[a][b]; m[a][4] = atb[ch][a]; }
        for (int a = 0; a < 4; a++) {   /* Gauss-Jordan, no pivoting needed on this well-conditioned system */
            for (int r = 0; r < 4; r++) {
                if (r == a) continue;
                double f = m[r][a] / m[a][a];
                for (int b = a; b < 5; b++) m[r][b] -= f * m[a][b];
            }
        }
        double A = m[2][4] / m[2][2], B = m[3][4] / m[3][3];
        gain[ch] = (float)(sqrt(A * A + B * B) / (double)amp);
        phase[ch] = (float)atan2(B, A);
    }
}

static float wrap_diff(float a, float b)
{
    const float tp = 6.28318531f;
    float d = fmodf(a - b, tp);
    if (d > 3.14159265f) d -= tp;
    if (d < -3.14159265f) d += tp;
    return fabsf(d);
}

/* The exact own-loop point (|G(j wu)| = K/(Ku K), phase -pi) against a small-amplitude sine in the NONLINEAR sim. */
static void check_sine_vs_truth(const char *name, const sim_kiln_cfg_t *c, const float *hold, int zone, int periods)
{
    sim_kiln_linearisation_t lin;
    if (!sim_kiln_linearise(c, NULL, hold, &lin)) { TEST_CHECK(0, "linearise for the sine sweep"); return; }
    const float w = 6.28318530717958647692f / lin.tu_own_s[zone];
    float e[SIM_KILN_MAX_ZONES] = {0}, g[SIM_KILN_MAX_ZONES + 1], ph[SIM_KILN_MAX_ZONES + 1];
    e[zone] = 1.0f;
    sine_fit(c, hold, e, 0.01f, w, periods, g, ph);
    const float g_true = lin.k_own[zone] / lin.ku_k_own[zone];
    const float dph = wrap_diff(ph[zone], -3.14159265f);
    if (getenv("KILN_SIM_TABLE") || getenv("KILN_SIM_FULL")) printf("SINE %s z%d Tu %.0f gain %.3f vs %.3f  phase err %.4f rad\n", name, zone, (double)lin.tu_own_s[zone], (double)g[zone], (double)g_true, (double)dph);
    char msg[128];
    snprintf(msg, sizeof msg, "%s zone %d: sine gain at the truth Tu within 1.5%% of K/(Ku K)", name, zone);
    TEST_CHECK(near_rel(g[zone], g_true, 0.015f), msg);
    snprintf(msg, sizeof msg, "%s zone %d: sine phase at the truth Tu within 0.02 rad of -pi", name, zone);
    TEST_CHECK(dph < 0.02f, msg);
}

/* Common mode: every zone driven at hold_i + w_i*u_c at the common-mode ultimate frequency wc. Each zone's phase must match
 * phase_wc_rad[i] (mod 2 pi), the mean reading must show gain k_common/ku_k_common and phase -pi. */
static void check_common_vs_truth(const char *name, const sim_kiln_cfg_t *c, const float *hold, const float *wts, int periods)
{
    sim_kiln_linearisation_t lin;
    if (!sim_kiln_linearise_weighted(c, NULL, hold, wts, &lin)) { TEST_CHECK(0, "linearise_weighted for the common sine sweep"); return; }
    float g[SIM_KILN_MAX_ZONES + 1], ph[SIM_KILN_MAX_ZONES + 1];
    sine_fit(c, hold, wts, 0.01f, lin.wc_common_rad_s, periods, g, ph);
    const int n = c->zone_count;
    char msg[128];
    for (int i = 0; i < n; i++) {
        const float dp = wrap_diff(ph[i], lin.phase_wc_rad[i]);
        if (getenv("KILN_SIM_TABLE") || getenv("KILN_SIM_FULL")) printf("COMMON %s z%d phase %.4f vs %.4f err %.4f\n", name, i, (double)ph[i], (double)lin.phase_wc_rad[i], (double)dp);
        snprintf(msg, sizeof msg, "%s common mode zone %d: sine phase at wc within 0.02 rad of phase_wc_rad", name, i);
        TEST_CHECK(dp < 0.02f, msg);
    }
    const float g_true = lin.k_common / lin.ku_k_common;
    if (getenv("KILN_SIM_TABLE") || getenv("KILN_SIM_FULL")) printf("COMMON %s mean gain %.3f vs %.3f phase err %.4f\n", name, (double)g[n], (double)g_true, (double)wrap_diff(ph[n], -3.14159265f));
    snprintf(msg, sizeof msg, "%s common mode: mean-reading gain within 1.5%% of k_common/ku_k_common", name);
    TEST_CHECK(near_rel(g[n], g_true, 0.015f), msg);
    snprintf(msg, sizeof msg, "%s common mode: mean-reading phase within 0.02 rad of -pi", name);
    TEST_CHECK(wrap_diff(ph[n], -3.14159265f) < 0.02f, msg);
}

static void test_sine_sweep_vs_truth(void)
{
    float hold[3] = {0.55f, 0.55f, 0.55f};
    sim_kiln_cfg_t c = reference_medium();
    check_sine_vs_truth("reference_medium", &c, hold, 0, 8);
    check_common_vs_truth("reference_medium", &c, hold, NULL, 8);
    sim_kiln_cfg_t x2;
    TEST_CHECK(sim_kiln_preset_by_name("big_dead_time_x2", &x2), "preset big_dead_time_x2");
    for (int z = 0; z < 3; z++) check_sine_vs_truth("big_dead_time_x2", &x2, hold, z, 8);
    check_common_vs_truth("big_dead_time_x2", &x2, hold, NULL, 8);
    {
        const float wts[3] = {1.0f, 0.8f, 1.2f};
        check_common_vs_truth("big_dead_time_x2 weighted", &x2, hold, wts, 8);
    }
    /* analytic one-node plants (exact linear sim), with and without sensor lag */
    float h1[1] = {0.5f};
    sim_kiln_cfg_t f = fopdt_cfg(0.0f), fl = fopdt_cfg(30.0f);
    check_sine_vs_truth("fopdt", &f, h1, 0, 8);
    check_sine_vs_truth("fopdt lag 30 s", &fl, h1, 0, 8);
    {
        /* distributed sensor lag (sensor_dist_stages): a chain of N equal lags of total mean delay sensor_delay_s, the truth follows the chain */
        sim_kiln_cfg_t fd = fopdt_cfg(0.0f), fdl = fopdt_cfg(30.0f), x2d = x2;
        fd.zone[0].plant.sensor_dist_stages = 4;
        fdl.zone[0].plant.sensor_dist_stages = 3;
        for (int z = 0; z < 3; z++) x2d.zone[z].plant.sensor_dist_stages = 4;
        check_sine_vs_truth("fopdt dist 4", &fd, h1, 0, 8);
        check_sine_vs_truth("fopdt lag 30 s dist 3", &fdl, h1, 0, 8);
        for (int z = 0; z < 3; z++) check_sine_vs_truth("big_dead_time_x2 dist 4", &x2d, hold, z, 8);
        check_common_vs_truth("big_dead_time_x2 dist 4", &x2d, hold, NULL, 8);
        /* the chain is a real change of the plant: the common-mode ultimate period differs from the pure delay's */
        sim_kiln_linearisation_t l0, l1;
        TEST_CHECK(sim_kiln_linearise(&x2, NULL, hold, &l0) && sim_kiln_linearise(&x2d, NULL, hold, &l1), "linearise with and without the lag chain");
        TEST_CHECK(fabsf(l1.tu_common_s - l0.tu_common_s) > 0.03f * l0.tu_common_s, "a 4-pole sensor lag changes the ultimate period by more than 3 % (the option is live)");
        /* Erlang step response: after one mean delay a chain of N=4 lags has reached 1 - e^-4 (1 + 4 + 8 + 32/3) = 0.5665 of a step */
        sim_plant_cfg_t pc = {0};
        pc.ambient_c = 20.0f, pc.thermal_mass_j_per_c = 1.0e12f, pc.heater_power_w = 0.0f, pc.loss_coeff_w_per_c = 0.0f, pc.sensor_delay_s = 120.0f, pc.sensor_dist_stages = 4;
        sim_plant_state_t ps;
        sim_plant_reset(&ps, &pc);
        ps.element_c = 100.0f;
        for (int k = 0; k < 120; k++) sim_plant_step(&ps, &pc, 0.0f, 1.0f);
        TEST_CHECK(fabsf((ps.sensor_c - 20.0f) / 80.0f - 0.5665f) < 0.01f, "4-pole lag chain: step response at one mean delay = Erlang(4) value 0.5665");
        pc.sensor_dist_stages = 0;
        sim_plant_reset(&ps, &pc);
        ps.element_c = 100.0f;
        for (int k = 0; k < 119; k++) sim_plant_step(&ps, &pc, 0.0f, 1.0f);
        TEST_CHECK(ps.sensor_c == 20.0f, "dist stages 0: the pure transport delay is unchanged (nothing arrives before the delay has passed)");
    }
    if (getenv("KILN_SIM_FULL")) {
        static const char *names[] = {"big_coupling_medium", "big_rad60", "big_load_3x", "big_coupling_vstrong"};
        for (size_t n = 0; n < sizeof names / sizeof names[0]; n++) {
            sim_kiln_cfg_t p;
            if (!sim_kiln_preset_by_name(names[n], &p)) { TEST_CHECK(0, "preset exists for the sine sweep"); continue; }
            for (int z = 0; z < p.zone_count; z++) check_sine_vs_truth(names[n], &p, hold, z, 10);
            check_common_vs_truth(names[n], &p, hold, NULL, 10);
        }
    }
}

/* Zone whose own step does nothing: NaN fit for that zone, not a failed call. */
static void test_dead_zone_linearise(void)
{
    sim_kiln_cfg_t c;
    sim_kiln_preset_by_name("big_coupling_medium", &c);
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &c);
    sim_kiln_inject_element_weak(&st, &c, 1, 0.0f);
    float hold[3] = {0.55f, 0.55f, 0.55f};
    sim_kiln_linearisation_t lin;
    TEST_CHECK(sim_kiln_linearise(&c, &st, hold, &lin), "linearise survives a dead zone");
    TEST_CHECK(isnan(lin.tau_iso_s[1]) && !isnan(lin.tau_iso_s[0]), "the dead zone's own-step fit is NaN, the others are not");
    sim_kiln_reset(&st, &c);
    sim_kiln_inject_fault(&st, &c, 2, SIM_ZONE_FAULT_ELEMENT_DEAD);
    TEST_CHECK(sim_kiln_linearise(&c, &st, hold, &lin) && isnan(lin.tau_iso_s[2]) && !isnan(lin.tau_iso_s[1]),
               "a dead element has no own-step fit (NaN), the live zones do");
    /* a LIVE zone whose step cannot be fitted is a failure, not a NaN: delay beyond the plant's ring */
    sim_kiln_cfg_t t;
    sim_kiln_preset_by_name("big_rad30", &t);
    t.zone_count = 1;
    t.zone[0].plant.sensor_delay_s = 4000.0f;
    float h1[1] = {0.55f};
    TEST_CHECK(!sim_kiln_linearise(&t, NULL, h1, &lin), "a truncated delay ring on a live zone fails the linearisation");
}

/* set_steady with a detached TC: the pipeline is fed the detached reading, the
 * tip node keeps the undetached formula, and nothing drifts. */
static void test_set_steady_detached(void)
{
    sim_kiln_cfg_t c;
    sim_kiln_preset_by_name("big_coupling_medium", &c);
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &c);
    sim_kiln_inject_fault(&st, &c, 1, SIM_ZONE_FAULT_TC_DETACHED);
    float hold[3] = {0.55f, 0.55f, 0.55f};
    TEST_CHECK(sim_kiln_set_steady(&st, &c, hold), "set_steady with a detached TC");
    float r0 = sim_kiln_reading_c(&st, &c, 1);
    float tip = st.zone[1].sensor_node_c, el = st.zone[1].element_c;
    TEST_CHECK_NEAR(r0, 20.0f + 0.05f * (el - 20.0f), 0.05f, "detached zone reading is the detached formula");
    TEST_CHECK(tip > 0.9f * el, "tip node keeps the undetached steady value");
    run_to_steady(&st, &c, hold, 5.0f, 2000);
    TEST_CHECK_NEAR(sim_kiln_reading_c(&st, &c, 1), r0, 0.05f, "detached reading does not drift after set_steady");

    /* single-node arm (bench_source: node_model legacy) */
    sim_kiln_cfg_t b;
    sim_kiln_preset_by_name("bench_source", &b);
    sim_kiln_state_t sb;
    sim_kiln_reset(&sb, &b);
    sim_kiln_inject_fault(&sb, &b, 0, SIM_ZONE_FAULT_TC_DETACHED);
    float hb[3] = {0.5f, 0.5f, 0.5f};
    TEST_CHECK(sim_kiln_set_steady(&sb, &b, hb), "set_steady with a detached TC (single node)");
    float rb0 = sim_kiln_reading_c(&sb, &b, 0), elb = sb.zone[0].element_c;
    TEST_CHECK(elb > 40.0f, "single-node detached arm is on a real steady state");
    TEST_CHECK_NEAR(rb0, 20.0f + 0.05f * (elb - 20.0f), 0.05f, "single-node detached reading is the detached formula");
    run_to_steady(&sb, &b, hb, 5.0f, 2000);
    TEST_CHECK_NEAR(sim_kiln_reading_c(&sb, &b, 0), rb0, 0.05f, "single-node detached reading does not drift");
    TEST_CHECK_NEAR(sim_kiln_element_c(&sb, 0), elb, 0.05f, "single-node detached element does not drift");
}

/* Source-text guards for two review fixes that have no runtime signature on
 * the host: the uninitialised sim_plant_cfg_t in the credibility gates (garbage
 * c_l_fixed_j_per_c in three-node mode) and the ring-size gate. */
static void test_source_guards(void)
{
    static const char *files[] = {"sim_credibility_gate.c", "sim_credibility_gate_closedloop.c"};
    for (int i = 0; i < 2; i++) {
        char *t = test_read_source_anchored(__FILE__, files[i], NULL, 0);
        TEST_CHECK(t != NULL, "credibility gate source readable");
        if (!t) continue;
        TEST_CHECK(strstr(t, "sim_plant_cfg_t pcfg = {0};") != NULL && strstr(t, "sim_plant_cfg_t pcfg;") == NULL,
                   "credibility gate zero-initialises its sim_plant_cfg_t");
        free(t);
    }
    char *h = test_read_source_anchored(__FILE__, "sim_plant.h", NULL, 0);
    TEST_CHECK(h != NULL && strstr(h, "#if !defined(ESP_PLATFORM)") != NULL, "delay ring gate is ESP_PLATFORM, not _WIN32");
    free(h);
}

static void test_s1_faults_and_walk(void)
{
    sim_kiln_cfg_t c = two_zone_cfg(0.0f);
    float duty[2] = {1.0f, 1.0f};
    sim_kiln_state_t a, w;
    sim_kiln_reset(&a, &c);
    sim_kiln_reset(&w, &c);
    sim_kiln_inject_element_weak(&w, &c, 0, 0.5f);
    run_to_steady(&a, &c, duty, DT_S, 6000);
    run_to_steady(&w, &c, duty, DT_S, 6000);
    float rise_a = sim_kiln_element_c(&a, 0) - 20.0f, rise_w = sim_kiln_element_c(&w, 0) - 20.0f;
    TEST_CHECK_NEAR(rise_w / rise_a, 0.5f, 0.01f, "ELEMENT_WEAK(0.5) halves the zone's rise");
    TEST_CHECK_NEAR(sim_kiln_element_c(&w, 1), sim_kiln_element_c(&a, 1), 1e-3f, "ELEMENT_WEAK leaves the other zone alone");
    float sw[2];
    TEST_CHECK(sim_kiln_steady_state(&c, &w, duty, sw, NULL), "steady state with a weak element converges");
    TEST_CHECK_NEAR(sw[0] - 20.0f, rise_w, 0.5f, "ground truth honours ELEMENT_WEAK");

    /* supply walk: seeded determinism, bounded, actually moves */
    sim_kiln_cfg_t s1 = two_zone_cfg(0.0f), s2 = two_zone_cfg(0.0f), s3 = two_zone_cfg(0.0f);
    s1.supply_walk_amp = s2.supply_walk_amp = s3.supply_walk_amp = 0.02f;
    s1.supply_walk_seed = s2.supply_walk_seed = 77u;
    s3.supply_walk_seed = 78u;
    sim_kiln_state_t x1, x2, x3;
    sim_kiln_reset(&x1, &s1); sim_kiln_reset(&x2, &s2); sim_kiln_reset(&x3, &s3);
    float lo = 9.0f, hi = 0.0f;
    for (int k = 0; k < 3600; k++) {
        sim_kiln_step(&x1, &s1, duty, 1.0f); sim_kiln_step(&x2, &s2, duty, 1.0f); sim_kiln_step(&x3, &s3, duty, 1.0f);
        if (x1.supply_mult < lo) lo = x1.supply_mult;
        if (x1.supply_mult > hi) hi = x1.supply_mult;
    }
    TEST_CHECK(x1.supply_mult == x2.supply_mult && sim_kiln_element_c(&x1, 0) == sim_kiln_element_c(&x2, 0), "supply walk is deterministic for a seed");
    TEST_CHECK(x1.supply_mult != x3.supply_mult, "a different seed gives a different walk");
    TEST_CHECK(lo >= 0.96f - 1e-6f && hi <= 1.04f + 1e-6f && hi > lo, "supply walk moves and stays within +-2*amp");
    {
        double sum = 0.0, sum2 = 0.0;
        const int seeds = 60;
        for (int sd = 1; sd <= seeds; sd++) {
            sim_kiln_cfg_t w = two_zone_cfg(0.0f);
            w.zone_count = 1;
            w.supply_walk_amp = 0.02f;
            w.supply_walk_seed = (uint32_t)(1000 + 7919 * sd);
            sim_kiln_state_t ws;
            sim_kiln_reset(&ws, &w);
            float d1[1] = {0.5f};
            for (int k = 0; k < 3600; k++) sim_kiln_step(&ws, &w, d1, 1.0f);
            double dv = (double)ws.supply_mult - 1.0;
            sum += dv; sum2 += dv * dv;
        }
        double mean = sum / seeds, sd1 = sqrt(sum2 / seeds - mean * mean);
        TEST_CHECK(sd1 > 0.016 && sd1 < 0.024, "supply walk std at 1 h is 1.6-2.4% across seeds");
    }
}

static void test_presets(void)
{
    static const char *names[] = {"big_uncoupled", "big_rad30", "big_rad60", "big_coupling_weak", "big_coupling_medium",
        "big_coupling_strong", "big_coupling_vstrong", "big_underpowered_top", "big_uneven_power70", "big_top_loss_x1p5",
        "big_dead_time_x2", "big_load_1x", "big_load_1p5x", "big_load_3x", "bench_source"};
    for (size_t n = 0; n < sizeof(names) / sizeof(names[0]); n++) {
        sim_kiln_cfg_t c;
        TEST_CHECK(sim_kiln_preset_by_name(names[n], &c), "every named preset builds");
        float hold[3] = {0.5f, 0.5f, 0.5f};
        float r[3];
        TEST_CHECK(sim_kiln_steady_state(&c, NULL, hold, NULL, r), "every preset has a steady state at 50% duty");
    }
    sim_kiln_cfg_t c;
    TEST_CHECK(!sim_kiln_preset_by_name("nope", &c), "unknown preset name is refused");

    /* radiation share: at T_test the radiative loss share matches the request */
    for (int k = 0; k < 2; k++) {
        float share = k ? 0.60f : 0.30f;
        sim_kiln_cfg_t b;
        sim_kiln_preset_by_name(k ? "big_rad60" : "big_rad30", &b);
        float hd[3] = {0.55f, 0.55f, 0.55f}, eh[3];
        TEST_CHECK(sim_kiln_steady_state(&b, NULL, hd, eh, NULL), "big preset steady state at hold duty");
        double tk = eh[0] + 273.15, ak = 293.15;
        double rad = (double)b.zone[0].radiative_coeff_w_per_k4 * (tk * tk * tk * tk - ak * ak * ak * ak);
        TEST_CHECK_NEAR((float)(rad / 4950.0), share, 0.002f, "radiation share at T_test matches the preset");
    }

    for (int k = 0; k < 2; k++) {
        /* internal conductance is 20x the TOTAL incremental loss at T_test (linear + radiative slope at the element temperature) */
        sim_kiln_cfg_t r;
        sim_kiln_preset_by_name(k ? "big_rad60" : "big_rad30", &r);
        float hd[3] = {0.55f, 0.55f, 0.55f}, eh[3];
        sim_kiln_steady_state(&r, NULL, hd, eh, NULL);
        const sim_plant_cfg_t *z = &r.zone[0].plant;
        double tk = eh[0] + 273.15;
        double g_inc = (double)z->g_ea_w_per_c + (double)z->g_el_w_per_c * z->g_la_w_per_c / (z->g_el_w_per_c + z->g_la_w_per_c) +
                       4.0 * (double)r.zone[0].radiative_coeff_w_per_k4 * tk * tk * tk;
        TEST_CHECK(near_rel(z->g_el_w_per_c, (float)(20.0 * g_inc), 0.01f),
                   "internal conductance is tied to the total incremental loss, not the linear loss alone");
    }

    /* uneven power / top loss / dead time visible in the config */
    sim_kiln_cfg_t base, u, t, d;
    sim_kiln_preset_by_name("big_rad30", &base);
    sim_kiln_preset_by_name("big_uneven_power70", &u);
    sim_kiln_preset_by_name("big_top_loss_x1p5", &t);
    sim_kiln_preset_by_name("big_dead_time_x2", &d);
    TEST_CHECK_NEAR(u.zone[0].plant.heater_power_w / base.zone[0].plant.heater_power_w, 0.7f, 1e-4f, "uneven preset: zone 0 at 70% power");
    TEST_CHECK(t.zone[2].extra_loss_w_per_c > 0.0f && t.zone[0].extra_loss_w_per_c == 0.0f, "top-loss preset adds lid loss to the top only");
    TEST_CHECK_NEAR(d.zone[1].plant.sensor_delay_s, 2.0f * base.zone[1].plant.sensor_delay_s, 1e-3f, "dead-time preset (name kept): zone delays 120/240/120 s");
    TEST_CHECK(d.zone[0].plant.sensor_delay_s == base.zone[0].plant.sensor_delay_s && d.zone[2].plant.sensor_delay_s == base.zone[2].plant.sensor_delay_s, "dead-time preset: outer zones unchanged");

    /* underpowered top: from a hold at 1000 C, full power gains < 150 C/h; the base kiln gains more. */
    for (int k = 0; k < 2; k++) {
        sim_kiln_cfg_t c1;
        sim_kiln_preset_by_name(k ? "big_underpowered_top" : "big_rad30", &c1);
        sim_kiln_cfg_t z = {0};
        z.zone_count = 1;
        z.zone[0] = c1.zone[2];
        /* find the duty that holds 1000 C, then start there and slam to full power */
        float lo_d = 0.0f, hi_d = 1.0f, el = 0.0f;
        for (int it = 0; it < 40; it++) {
            float m = 0.5f * (lo_d + hi_d);
            sim_kiln_steady_state(&z, NULL, &m, &el, NULL);
            if (el < 1000.0f) lo_d = m; else hi_d = m;
        }
        float hold_d = 0.5f * (lo_d + hi_d);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &z);
        sim_kiln_steady_state(&z, NULL, &hold_d, &el, NULL);
        const sim_plant_cfg_t *p = &z.zone[0].plant;
        double l = (p->g_el_w_per_c * el + p->g_la_w_per_c * p->ambient_c) / (p->g_el_w_per_c + p->g_la_w_per_c);
        st.zone[0].element_c = el;
        st.zone[0].load_c = (float)l;
        st.zone[0].sensor_node_c = (float)(p->sensor_bias_p * el + (1.0 - p->sensor_bias_p) * l);
        float full = 1.0f;
        float s0 = st.zone[0].sensor_node_c;
        for (int s = 0; s < 720; s++) sim_kiln_step(&st, &z, &full, 5.0f);
        float rate_per_h = st.zone[0].sensor_node_c - s0; /* 1 h */
        if (k) TEST_CHECK(rate_per_h < 150.0f, "underpowered top cannot ramp 150 C/h at 1000 C at full power");
        else TEST_CHECK(rate_per_h > 150.0f, "the base kiln can ramp 150 C/h at 1000 C");
    }
}


/* ---- S1b + S1-review fixes ---- */

/* Conditioning of the ultimate period against the delay: max over the own loops and the common
 * mode of |d ln Tu / d ln L| from a +2% change to every zone's delay. A delay-dominated loop has
 * about 1 (Tu follows the lag), lag-dominated less; the fold that sat under the old x3 preset gave
 * about 8 (3.5% delay moved Tu ~30%). Bound: 3. */
#define COND_BOUND 3.0f
/* zone < 0: every zone's delay x factor; else only that zone's (delay MISMATCH is what moves a fold) */
static float tu_sens_vs(const sim_kiln_linearisation_t *a, const sim_kiln_cfg_t *c, const float *hold, float factor, int zone)
{
    sim_kiln_cfg_t c2 = *c;
    for (int i = 0; i < c->zone_count; i++) if (zone < 0 || zone == i) c2.zone[i].plant.sensor_delay_s *= factor;
    sim_kiln_linearisation_t b;
    if (!sim_kiln_linearise_truth(&c2, NULL, hold, NULL, &b)) return INFINITY;
    float worst = fabsf(logf(b.tu_common_s / a->tu_common_s));
    if (isnan(worst)) return INFINITY; /* a NaN must never be masked by a later finite value */
    for (int i = 0; i < c->zone_count; i++) {
        float v = fabsf(logf(b.tu_own_s[i] / a->tu_own_s[i]));
        if (isnan(v)) return INFINITY;
        if (v > worst) worst = v;
    }
    return worst / fabsf(logf(factor));
}

/* +-2% on all delays, then each zone alone at -8/-4/+4/+8% (all of +-2/4/6/8% with KILN_SIM_FULL): the worst of them. The fold
 * under the old x3 preset moved Tu only when the middle delay dropped 4% or more (sens 8.7; 0.9 for
 * drops of 1-3.5%), so a +-2% probe would pass it: the scan must reach +-8%. */
static float tu_delay_sensitivity(const sim_kiln_cfg_t *c, const float *hold)
{
    /* the first four (-8, -4, +4, +8%) by default, all eight with KILN_SIM_FULL */
    static const float k_scan[8] = {0.92f, 0.96f, 1.04f, 1.08f, 0.94f, 0.98f, 1.02f, 1.06f};
    const int nscan = getenv("KILN_SIM_FULL") ? 8 : 4;
    sim_kiln_linearisation_t a;
    if (!sim_kiln_linearise_truth(c, NULL, hold, NULL, &a)) return INFINITY;
    float worst = tu_sens_vs(&a, c, hold, 0.98f, -1);
    float up = tu_sens_vs(&a, c, hold, 1.02f, -1);
    if (isnan(worst) || isnan(up)) return INFINITY;
    if (up > worst) worst = up;
    for (int z = 0; z < c->zone_count; z++)
        for (int k = 0; k < nscan; k++) {
            float v = tu_sens_vs(&a, c, hold, k_scan[k], z);
            if (isnan(v)) return INFINITY;
            if (v > worst) worst = v;
        }
    return worst;
}

/* Every preset's own and common-mode truth is well conditioned (no earlier phase dip toward -pi,
 * Tu insensitive to the delay). */
static void test_phase_margin_all(void)
{
    clock_t t0 = clock();
    float hold[3] = {0.55f, 0.55f, 0.55f};
    for (int n = 0; n < N_BIG; n++) {
        sim_kiln_cfg_t c;
        sim_kiln_linearisation_t lin;
        sim_kiln_preset_by_name(k_big_names[n], &c);
        TEST_CHECK(sim_kiln_linearise(&c, NULL, hold, &lin), "linearise (phase margin)");
        TEST_CHECK(isfinite(lin.phase_margin_common_rad) && lin.phase_margin_common_rad >= 0.2f,
                   "big preset: common-mode phase margin to -pi before wc >= 0.2 rad");
        for (int i = 0; i < 3; i++)
            TEST_CHECK(isfinite(lin.phase_margin_own_rad[i]) && lin.phase_margin_own_rad[i] >= 0.2f,
                       "big preset: own-loop phase margin to -pi before wu >= 0.2 rad");
        float sens = tu_delay_sensitivity(&c, hold);
        if (getenv("KILN_SIM_TABLE")) printf("COND %-24s dlnTu/dlnL %.2f\n", k_big_names[n], sens);
        TEST_CHECK(sens <= COND_BOUND, "big preset: |dln Tu / dln L| <= 3 for +-2% on all delays and +-2..8% on each zone alone (well conditioned)");
    }
    {
        sim_kiln_big_params_t bp;
        sim_kiln_big_params_default(&bp);
        bp.coupling_ratio = 0.5f;
        bp.dead_time_mult[1] = 3.0f;
        sim_kiln_cfg_t old;
        TEST_CHECK(sim_kiln_preset_big(&bp, &old), "old x3 builds");
        TEST_CHECK(tu_delay_sensitivity(&old, hold) > COND_BOUND, "the old x3 delays (on the fold) fail the production sensitivity check (non-vacuous)");
    }
    if (getenv("KILN_SIM_TABLE")) printf("SECTION phase_margin_all %.1f s\n", (double)(clock() - t0) / CLOCKS_PER_SEC);
}

/* Item 2: common mode with per-zone input weights u_j = w_j u_c. */
static void test_weighted_common_mode(void)
{
    static const char *names[] = {"big_uneven_power70", "big_underpowered_top", "big_top_loss_x1p5"};
    for (int n = 0; n < 3; n++) {
        sim_kiln_cfg_t c;
        sim_kiln_preset_by_name(names[n], &c);
        float d[3], r[3];
        TEST_CHECK(solve_hold(&c, d, r), "weighted common: hold duties solved");
        float mean = (d[0] + d[1] + d[2]) / 3.0f, w[3];
        for (int i = 0; i < 3; i++) w[i] = d[i] / mean;
        sim_kiln_linearisation_t lu, lw;
        TEST_CHECK(sim_kiln_linearise(&c, NULL, d, &lu) && sim_kiln_linearise_weighted(&c, NULL, d, w, &lw), "linearise weighted and unweighted at the hold");
        double ks = 0.0;
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) ks += (double)w[j] * lw.g_inc[i][j];
        TEST_CHECK(near_rel(lw.k_common, (float)(ks / 3.0), 0.015f), "weighted common DC gain = mean_i sum_j w_j G_ij (finite-difference Newton gain)");
        TEST_CHECK(isfinite(lw.ku_k_common) && isfinite(lw.tu_common_s) && isfinite(lw.tau_u_common_s) && lw.phase_margin_common_rad >= 0.2f,
                   "weighted common-mode truth is finite and well conditioned");
        TEST_CHECK(fabsf(lw.k_common - lu.k_common) > 0.005f * fabsf(lu.k_common) || fabsf(lw.tu_common_s - lu.tu_common_s) > 0.005f * lu.tu_common_s,
                   "weights change the common-mode truth (non-vacuous)");
        TEST_CHECK(lw.k_own[0] == lu.k_own[0] && lw.tu_own_s[1] == lu.tu_own_s[1], "weights leave the own loops alone");
        /* unit weights reproduce the unweighted call exactly */
        float one[3] = {1.0f, 1.0f, 1.0f};
        sim_kiln_linearisation_t l1;
        TEST_CHECK(sim_kiln_linearise_weighted(&c, NULL, d, one, &l1) && l1.tu_common_s == lu.tu_common_s && l1.k_common == lu.k_common, "unit weights = unweighted");
    }
}

/* Item 3: a detached TC on a three-node zone reads amb + 0.05 (E - amb) through the delay only
 * (no tip node, no load-node term); equivalent to an attached zone with bias 1 and a ~0 tip,
 * scaled by 0.05. */
static void test_detached_frequency_truth(void)
{
    sim_kiln_cfg_t c;
    sim_kiln_preset_by_name("big_coupling_medium", &c);
    sim_kiln_cfg_t eq = c;
    eq.zone[1].plant.sensor_bias_p = 1.0f;
    eq.zone[1].plant.sensor_tau_s = 5.0f; /* stand-in for "no tip" that the dt 5 s step fit can integrate */
    float hold[3] = {0.55f, 0.55f, 0.55f};
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &c);
    sim_kiln_inject_fault(&st, &c, 1, SIM_ZONE_FAULT_TC_DETACHED);
    sim_kiln_linearisation_t ld, le;
    TEST_CHECK(sim_kiln_linearise(&c, &st, hold, &ld) && sim_kiln_linearise(&eq, NULL, hold, &le), "linearise detached and equivalent");
    TEST_CHECK(near_rel(ld.k_own[1], 0.05f * le.k_own[1], 0.01f), "detached own gain = 0.05 x the element-reading gain");
    TEST_CHECK(near_rel(ld.k_own[1], ld.g_inc[1][1], 0.01f), "detached frequency-response gain equals the Newton finite-difference gain");
    if (getenv("KILN_SIM_TABLE")) printf("DET Tu %.1f vs %.1f  K %.3f vs %.3f  KuK %.2f vs %.2f\n", ld.tu_own_s[1], le.tu_own_s[1], ld.k_own[1], le.k_own[1], ld.ku_k_own[1], le.ku_k_own[1]);
    TEST_CHECK(near_rel(ld.tu_own_s[1], le.tu_own_s[1], 0.05f), "detached zone has no 60 s tip lag in its own-loop Tu (a tip row would move Tu ~30%)");
    TEST_CHECK(near_rel(ld.ku_k_own[1], le.ku_k_own[1], 0.04f), "detached own-loop Ku*K equals the no-tip equivalent (gain scale cancels)");
    TEST_CHECK(near_rel(ld.tau_climb_own_s[1], le.tau_climb_own_s[1], 0.03f), "detached tau_climb_own is consistent (K and k' both x0.05)");
    TEST_CHECK(near_rel(ld.k_climb_c_per_s[1], 0.05f * le.k_climb_c_per_s[1], 0.01f), "detached climb rate is the detached reading's");
    TEST_CHECK(near_rel(ld.tu_own_s[0], le.tu_own_s[0], 0.01f), "undetached neighbours unaffected");
}

/* Item 4: common-mode climb includes the additive neighbour power (bench_source). */
static void test_common_climb_additive(void)
{
    sim_kiln_cfg_t c;
    sim_kiln_preset_by_name("bench_source", &c);
    float hold[3] = {0.5f, 0.5f, 0.5f};
    sim_kiln_linearisation_t lin;
    TEST_CHECK(sim_kiln_linearise(&c, NULL, hold, &lin), "linearise bench_source");
    /* single node, loss 1 W/C, C = tau_s: G_ij = P_i d_ij + coupling_ij, k'_i = (sum_j G_ij)/tau_i */
    double ksum = 0.0, kcs = 0.0;
    for (int i = 0; i < 3; i++) {
        double row = 0.0;
        for (int j = 0; j < 3; j++)
            row += (double)c.zone[i].plant.heater_power_w * (i == j) + (double)c.coupling_w_per_c[i][j];
        ksum += row;
        kcs += row / (double)c.zone[i].plant.thermal_mass_j_per_c;
    }
    float expect = (float)(ksum / kcs);
    TEST_CHECK(near_rel(lin.tau_climb_common_s, expect, 0.01f), "common climb tau includes the additive coupling power");
    TEST_CHECK(lin.tau_climb_common_s > 255.0f && lin.tau_climb_common_s < 285.0f, "bench_source common climb tau is ~264-271 s (physical)");
    /* weights move it: weight zone 0 only */
    float w[3] = {1.0f, 0.0f, 0.0f};
    sim_kiln_linearisation_t lw;
    TEST_CHECK(sim_kiln_linearise_weighted(&c, NULL, hold, w, &lw) && isfinite(lw.tau_climb_common_s) &&
               fabsf(lw.tau_climb_common_s - lin.tau_climb_common_s) > 1.0f, "weights enter the common climb");
}

/* S1b: the size generator. */
static int size_point_index(const char *name)
{
    for (int k = 0; k < sim_kiln_size_point_count(); k++) {
        const char *nm = "";
        sim_kiln_size_point(k, &nm, NULL);
        if (strcmp(nm, name) == 0) return k;
    }
    return -1;
}

static void test_size_generator(void)
{
    clock_t t0 = clock();
    const int np = sim_kiln_size_point_count();
    TEST_CHECK(np == 25, "size generator has exactly 25 points (sweep, knob variations, A0 presets and their variants)");
    for (int k = 0; k < np; k++) {
        const char *name = "?";
        sim_kiln_size_params_t sp;
        TEST_CHECK(sim_kiln_size_point(k, &name, &sp), "size point exists");
        sim_kiln_cfg_t c, c2;
        TEST_CHECK(sim_kiln_preset_sized(&sp, &c) && sim_kiln_preset_by_name(name, &c2), "size point builds (direct and by name)");
        TEST_CHECK(c.zone_count == sp.zones && c2.zone_count == sp.zones, "size point zone count");
        float d[3] = {0, 0, 0}, r[3] = {0, 0, 0};
        bool ok = solve_hold(&c, d, r);
        TEST_CHECK(ok, "T_test reachable on every size point");
        if (!ok) continue;
        for (int i = 0; i < sp.zones; i++) {
            TEST_CHECK(d[i] > 0.2f && d[i] < 0.98f, "size point hold duty within (0.2, 0.98) on every zone");
            TEST_CHECK(near_rel(d[i], 0.55f / sp.power_to_mass_mult, 0.01f), "hold duty is 0.55 / power-to-mass multiplier within 1% (exact by construction)");
        }
        sim_kiln_linearisation_t lin;
        TEST_CHECK(sim_kiln_linearise(&c, NULL, d, &lin), "linearise a size point at its hold");
        float target = sim_kiln_size_tau_target_s(&sp);
        if (sp.load_mass_mult == 1.0f && sp.tau300_target_s == 0.0f) {
            TEST_CHECK(fabsf(lin.tau_dom_s - target) < 0.10f * target, "tau_dom hits size x 3 h within 10%");
            TEST_CHECK(fabsf(lin.tau_dom_s - target) < 0.02f * target, "tau_dom hits size x 3 h within 2% at every size (calibration at the hold duty 0.55/mult)");
        } else if (sp.load_mass_mult != 1.0f) {
            TEST_CHECK(lin.tau_dom_s > 1.2f * target && lin.tau_dom_s < 1.7f * target, "a full load grows tau_dom by its added mass share");
        }
        const bool full = getenv("KILN_SIM_FULL") != NULL;
        const bool deep = full || (strncmp(name, "small_tau", 9) == 0 && strlen(name) <= 11) || strcmp(name, "size_20min_1z") == 0 || strcmp(name, "size_6h_3z") == 0;
        float t300 = 0.0f, t600 = 0.0f;
        TEST_CHECK(sim_kiln_size_tau_at_s(&sp, 300.0f, &t300), "local tau at 300 C");
        TEST_CHECK(isfinite(t300) && t300 > lin.tau_dom_s, "cold plant is slower: tau(300 C) > tau at T_test");
        if (full) {
            TEST_CHECK(sim_kiln_size_tau_at_s(&sp, 600.0f, &t600), "local tau at 600 C");
            TEST_CHECK(isfinite(t600) && t300 > t600 && t600 > lin.tau_dom_s, "tau(300 C) > tau(600 C) > tau at T_test");
        }
        if (sp.tau300_target_s > 0.0f)
            TEST_CHECK(fabsf(t300 - sp.tau300_target_s) < 0.02f * sp.tau300_target_s, "A0 preset: local tau at 300 C equals its label within 2%");
        bool fin = isfinite(lin.ku_k_common) && isfinite(lin.tu_common_s) && isfinite(lin.tau_u_common_s) &&
                   isfinite(lin.l_u_common_s) && isfinite(lin.tau_climb_common_s) && isfinite(lin.phase_margin_common_rad);
        for (int i = 0; i < sp.zones; i++)
            fin = fin && isfinite(lin.ku_k_own[i]) && isfinite(lin.tu_own_s[i]) && isfinite(lin.tau_u_own_s[i]) &&
                  isfinite(lin.l_u_own_s[i]) && isfinite(lin.tau_climb_own_s[i]) && isfinite(lin.k_own[i]);
        TEST_CHECK(fin, "exact frequency-response truth is finite on every size point");
        TEST_CHECK(lin.phase_margin_common_rad >= 0.2f, "size point common-mode truth is well conditioned (margin >= 0.2 rad)");
        for (int i = 0; i < sp.zones; i++)
            TEST_CHECK(lin.phase_margin_own_rad[i] >= 0.2f, "size point own-loop truth is well conditioned (margin >= 0.2 rad)");
        float sens = deep ? tu_delay_sensitivity(&c, d) : 0.0f;
        if (deep) TEST_CHECK(sens <= COND_BOUND, "size point: |dln Tu / dln L| <= 3 (own and common, +-2..8% scan)");
        /* the soak mass sits within 40 C below the reading at the hold (g_el follows the loss, not the element mass) */
        float gap = 0.0f;
        {
            sim_kiln_state_t sg;
            sim_kiln_reset(&sg, &c);
            TEST_CHECK(sim_kiln_set_steady(&sg, &c, d), "set_steady at the size point hold");
            for (int i = 0; i < sp.zones; i++) {
                float gi = sim_kiln_reading_c(&sg, &c, i) - sg.zone[i].load_c;
                if (gi > gap) gap = gi;
                TEST_CHECK(gi > 0.0f && gi < 40.0f, "at the hold the soak-mass node sits within 40 C below the reading (every size point zone)");
            }
        }
        float pole = c.zone[0].plant.c_e_j_per_c / c.zone[0].plant.g_el_w_per_c;
        if (getenv("KILN_SIM_TABLE"))
            printf("SIZE_TABLE %-20s size %.3f zones %d tau_dom %6.0f (label %6.0f) tau300 %6.0f tau600 %6.0f own KuK %.1f common KuK %.1f Tu_own %.0f Tu_c %.0f L_u_own %.0f L_u_c %.0f margin %.2f/%.2f dlnTu/dlnL %.2f e-pole %.1f s hold-gap %.1f C duty %.3f %.3f %.3f\n",
                   name, sp.size, sp.zones, lin.tau_dom_s, target, t300, t600, lin.ku_k_own[0], lin.ku_k_common, lin.tu_own_s[0],
                   lin.tu_common_s, lin.l_u_own_s[0], lin.l_u_common_s, lin.phase_margin_common_rad, lin.phase_margin_own_rad[0], sens, pole, gap, d[0], d[1], d[2]);
    }
    /* A0 presets by name, labels 15 / 30 / 60 min at 300 C */
    static const char *a0[3] = {"small_tau15", "small_tau30", "small_tau60"};
    for (int k = 0; k < 3; k++) {
        int idx = size_point_index(a0[k]);
        TEST_CHECK(idx >= 0, "A0 preset exists by name");
        sim_kiln_size_params_t sp;
        float t300 = 0.0f;
        if (idx >= 0 && sim_kiln_size_point(idx, NULL, &sp) && sim_kiln_size_tau_at_s(&sp, 300.0f, &t300))
            TEST_CHECK(near_rel(t300, 900.0f * (float)(1 << k), 0.02f), "A0 preset tau at 300 C is 15 / 30 / 60 min");
    }
    /* size scaling is linear in tau, independent of the zone count */
    sim_kiln_size_params_t a, b;
    sim_kiln_size_params_default(&a);
    b = a;
    a.size = 0.5f; b.size = 2.0f;
    sim_kiln_cfg_t ca, cb;
    float tha, thb, h3[3] = {0.55f, 0.55f, 0.55f};
    TEST_CHECK(sim_kiln_preset_sized(&a, &ca) && sim_kiln_preset_sized(&b, &cb) &&
               sim_kiln_slowest_tau(&ca, NULL, h3, &tha) && sim_kiln_slowest_tau(&cb, NULL, h3, &thb), "size 0.5 and 2 build");
    TEST_CHECK(near_rel(thb / tha, 4.0f, 0.03f), "tau scales linearly with the size factor (capacity ~ size^3, loss ~ size^2)");
    TEST_CHECK(near_rel(cb.zone[0].plant.c_e_j_per_c / ca.zone[0].plant.c_e_j_per_c, 64.0f, 0.01f), "capacity scales as size^3");
    TEST_CHECK(near_rel(cb.zone[0].plant.g_ea_w_per_c / ca.zone[0].plant.g_ea_w_per_c, 16.0f, 0.01f), "loss conductance scales as size^2");
    TEST_CHECK(cb.zone[0].plant.sensor_delay_s == ca.zone[0].plant.sensor_delay_s && cb.zone[0].plant.sensor_tau_s == ca.zone[0].plant.sensor_tau_s,
               "sensor delay and tip lag stay fixed across sizes");
    /* exchange conductance is relative to the zone's own loss: a 2-zone kiln's zones own 1.5x the walls of a 3-zone kiln's */
    sim_kiln_size_params_t two = a, three = a;
    two.zones = 2;
    three.zones = 3;
    sim_kiln_cfg_t c2z, c3z;
    TEST_CHECK(sim_kiln_preset_sized(&two, &c2z) && sim_kiln_preset_sized(&three, &c3z), "2 and 3 zone twins build");
    TEST_CHECK(near_rel(c2z.exchange_w_per_c[0][1] / c3z.exchange_w_per_c[0][1], 1.5f, 0.01f) &&
               near_rel(c2z.zone[0].plant.g_ea_w_per_c / c3z.zone[0].plant.g_ea_w_per_c, 1.5f, 0.01f),
               "exchange conductance follows the zone's loss share (r is relative to the zone's own loss)");
    if (getenv("KILN_SIM_TABLE")) printf("SECTION size_generator %.1f s\n", (double)(clock() - t0) / CLOCKS_PER_SEC);
    sim_kiln_size_params_t bad = a;
    bad.zones = 4;
    TEST_CHECK(!sim_kiln_preset_sized(&bad, &ca), "more than 3 zones is refused");
    sim_kiln_linearisation_t lw;
    sim_kiln_cfg_t cw;
    float hw[3] = {0.55f, 0.55f, 0.55f}, wn[3] = {1.0f, NAN, 1.0f};
    sim_kiln_preset_by_name("big_rad30", &cw);
    TEST_CHECK(!sim_kiln_linearise_weighted(&cw, NULL, hw, wn, &lw), "non-finite weights are rejected");
}

/* The integrator sub-steps when dt exceeds half the element pole: a 15 min kiln has a ~2 s pole and the
 * 5 s step fit would sit past the Euler stability limit (dt/tau > 2) without it. A perturbed element
 * must decay under dt = 5 s steps instead of blowing up. */
static void test_substepping(void)
{
    sim_kiln_cfg_t c;
    TEST_CHECK(sim_kiln_preset_by_name("small_tau15", &c), "small_tau15 builds");
    const sim_plant_cfg_t *p = &c.zone[0].plant;
    float pole = p->c_e_j_per_c / p->g_el_w_per_c;
    if (getenv("KILN_SIM_TABLE")) printf("SUBSTEP pole %.2f s\n", pole);
    TEST_CHECK(pole < 2.5f, "small_tau15 has an element pole below half the 5 s step (the case sub-stepping exists for)");
    float hold[3] = {0.55f, 0.55f, 0.55f};
    sim_kiln_state_t a;
    sim_kiln_reset(&a, &c);
    TEST_CHECK(sim_kiln_set_steady(&a, &c, hold), "set_steady (small_tau15)");
    float e0 = a.zone[0].element_c;
    a.zone[0].element_c += 50.0f;
    for (int k = 0; k < 20; k++) sim_kiln_step(&a, &c, hold, 5.0f);
    if (getenv("KILN_SIM_TABLE")) printf("SUBSTEP dev after 100 s %.3f\n", a.zone[0].element_c - e0);
    TEST_CHECK(isfinite(a.zone[0].element_c) && fabsf(a.zone[0].element_c - e0) < 10.0f,
               "a 50 C element perturbation decays under 5 s steps on a ~2 s pole (no Euler blow-up)");
}

/* Sub-stepping changes n as the element heats (the 4kT^3 term grows): the sensor pipeline must not
 * notice. Heat a small kiln from cold at full power across several n changes; the reading must never
 * step backwards (no noise configured, so any drop is a replayed delay-ring history). */
static void test_substep_ring_continuity(void)
{
    sim_kiln_cfg_t c;
    TEST_CHECK(sim_kiln_preset_by_name("small_tau15", &c), "small_tau15 builds (ring continuity)");
    c.zone_count = 1;
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &c);
    float full_duty[1] = {1.0f};
    float prev = sim_kiln_reading_c(&st, &c, 0), worst_drop = 0.0f, peak = prev;
    bool one_sample_per_tick = true;
    for (int k = 0; k < 4000; k++) {
        int len0 = st.zone[0].delay_len;
        sim_kiln_step(&st, &c, full_duty, 5.0f);
        if (len0 < SIM_PLANT_DELAY_MAX_STEPS && st.zone[0].delay_len != len0 + 1) one_sample_per_tick = false;
        float r = sim_kiln_reading_c(&st, &c, 0);
        if (prev - r > worst_drop) worst_drop = prev - r;
        if (r > peak) peak = r;
        prev = r;
        if (r > 1100.0f) break;
    }
    if (getenv("KILN_SIM_TABLE")) printf("RING peak %.1f worst backward step %.4f\n", peak, worst_drop);
    TEST_CHECK(peak > 1000.0f, "the cold heat-up crosses the n changes (reaches 1000 C+)");
    TEST_CHECK(worst_drop < 0.05f, "no backward reading step across sub-step count changes (delay ring is not re-spaced)");
    TEST_CHECK(one_sample_per_tick, "the delay ring takes exactly one sample per outer tick however many thermal sub-steps ran");
    TEST_CHECK(!st.substep_capped, "the sub-step cap is never hit on a small kiln");
}

void run_test_sim_kiln(void)
{
    clock_t t_start = clock();
    TEST_SECTION("sim_kiln (coupled multi-zone plant + injected faults)");
    test_coupling();
    test_radiative_loss();
    test_guard_provocations();
    test_cross_gain_matrix();
    test_rga();
    test_source_pin();
    test_exchange_conservation();
    test_ground_truth();
    test_big_all_cells();
    test_big_approach();
    test_apparent_fopdt();
    test_big_variants();
    test_frequency_truth();
    test_fopdt_analytic_truth();
    test_sine_sweep_vs_truth();
    test_dead_zone_linearise();
    test_set_steady_detached();
    test_source_guards();
    test_load_scaling();
    test_weak_independent_and_threenode();
    test_s1_faults_and_walk();
    test_presets();
    test_phase_margin_all();
    test_weighted_common_mode();
    test_detached_frequency_truth();
    test_common_climb_additive();
    test_size_generator();
    test_substepping();
    test_substep_ring_continuity();
    if (getenv("KILN_SIM_TABLE") || getenv("KILN_SIM_FULL")) printf("SIM_KILN_SECTION_RUNTIME %.1f s\n", (double)(clock() - t_start) / CLOCKS_PER_SEC);
}
