// sim_autotune_engine -- E2 of docs/AUTOTUNE_ALL_ZONES_PLAN.md (sec 7.5): the engine-in-the-loop harness.
//
// The REAL autotune_engine*.c (all five files, #included into this one translation unit like
// test_autotune_engine_prestart.c does) runs against the S1 plant (sim_kiln, sim_kiln_presets.c) at 1 s ticks:
//   - MAX31856_read_all() is replaced by the plant's quantised readings (every plant zone is a channel);
//   - the relay-mask write is replaced by a recorder; the delivered duty of a 1 s tick is the relay state the
//     engine's real heater_output.c left at the end of that tick, fed back into sim_kiln_step();
//   - the clock (g_test_stub_tick) advances 1 s per tick; the executor is faked at its start/zone-active API by
//     the shared stubs (autotune_engine_host_stubs.h, extracted from the prestart test).
// E3 adds the M1 orchestrator cases (plan 7.5 cases 2-20) on top of this harness; E2 pins case 1's core: a
// single-zone STEP run reaches DONE on a small kiln and the fit matches the plant, and every big preset is stopped
// by A0a while the small ones are not. Target and relay runs are left to E3 (see the plan E2 row). GOLDEN (below) is checked with a tolerance far above float
// noise; the harness is deterministic and prints the observed values so a drift is visible.
//
// Own executable (build_host_tests.ps1 "sim_autotune_engine"): defines the real zones_config_* fakes and s_at.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "test_common.h"

#include "esp_err.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "sim_plant.h"
#include "sim_kiln_presets.h"

/* E3o: the relay phase is off unless a case turns it on (the cases that predate it end at the dwell, as before). */
static bool s_az_relay_test_on = false;
#define AZ_RELAY_ENABLED() (s_az_relay_test_on)
#include "../drivers/control/autotune_engine.c"
#include "../drivers/control/autotune_engine_guard.c"
#include "../drivers/control/autotune_engine_step_identify.c"
#include "../drivers/control/autotune_engine_relay.c"
#include "../drivers/control/autotune_engine_coupling.c"
#include "../drivers/control/autotune_engine_allzones.c"
#include "../drivers/control/autotune_engine_allzones_fit.c"
#include "../drivers/control/autotune_engine_allzones_trace.c"
#include "../drivers/control/autotune_engine_allzones_guard.c"
#include "../drivers/control/autotune_engine_allzones_relay.c"

// ---- plant glue ------------------------------------------------------------------------------------------
static sim_kiln_cfg_t s_kcfg;
static sim_kiln_state_t s_kst;
static int s_spike_from = -1, s_spike_to = -1; /* E3b: reading spike window (ticks), +s_spike_c on zone 0 */
static float s_spike_c = 0.0f;
static uint8_t s_relay_state = 0; /* bit z = zone z's relay closed */

#define AT_HOST_STUBS_OWN_THERMO_READ
#define AT_HOST_STUBS_OWN_RELAY_WRITE

static float quantise_c(float c)
{
    return roundf(c / MAX31856_TC_TEMP_C_PER_LSB) * MAX31856_TC_TEMP_C_PER_LSB;
}

esp_err_t MAX31856_read_all(MAX31856BusClass *bus, MAX31856Reading *out, size_t max_readings, size_t *out_count)
{
    (void)bus;
    TEST_CHECK(g_test_stub_lock_depth == 0, "thermo read happens outside any lock");
    size_t n = 0;
    for (int z = 0; z < s_kcfg.zone_count && n < max_readings; z++) {
        memset(&out[n], 0, sizeof(out[n]));
        out[n].channel = (uint8_t)z;
        out[n].tc_temperature_c = quantise_c(sim_kiln_reading_c(&s_kst, &s_kcfg, z) +
                                             ((z == 0 && s_spike_from >= 0 && g_test_stub_tick >= pdMS_TO_TICKS((uint32_t)s_spike_from * 1000u) &&
                                               g_test_stub_tick <= pdMS_TO_TICKS((uint32_t)s_spike_to * 1000u)) ? s_spike_c : 0.0f));
        out[n].cj_temperature_c = 25.0f;
        n++;
    }
    if (out_count) *out_count = n;
    return ESP_OK;
}

esp_err_t kiln_io_owner_command_set_relay_mask_authorized(uint8_t mask, uint8_t value)
{
    s_relay_state = (uint8_t)((s_relay_state & ~mask) | (value & mask));
    return ESP_OK;
}

#include "autotune_engine_host_stubs.h"

// ---- run driver ------------------------------------------------------------------------------------------
typedef struct {
    int      ticks;            /* ticks run */
    bool     plant_ok;         /* no delay-ring truncation, no sub-step cap */
} at_run_t;

static void at_setup(const char *preset, float max_temp_c, bool dist)
{
    TEST_CHECK(sim_kiln_preset_by_name(preset, &s_kcfg), "preset exists");
    for (int z = 0; z < s_kcfg.zone_count; z++) {
        if (dist) s_kcfg.zone[z].plant.sensor_dist_stages = 4; /* distributed sensor lag: no 60 s PWM ripple at the TC */
    }
    s_kcfg.sensor_noise_c = 0.1f;
    sim_kiln_reset(&s_kst, &s_kcfg);
    s_relay_state = 0;
    g_test_stub_tick = 0;
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    static int io_dummy;
    s_at.io = (kiln_io_t *)&io_dummy;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = max_temp_c;
    s_stub_min_temp_c = 0.0f;
    s_stub_thermo_count = (uint8_t)s_kcfg.zone_count;
    s_stub_set_pid_result = true;
}

// One engine tick exactly as task_entry() does it (pre-lock thermo read, then the locked body), then one plant
// second with the relay state the engine left. Returns false once the engine is no longer running.
static bool s_stuck_after_probe = false; /* E3b: a welded relay: the plant keeps full heat once the probe is done */
static int s_kill_tick = -1; /* element-death injection: from this tick on the plant gets no heat */

static bool at_tick(int i)
{
    g_test_stub_tick = pdMS_TO_TICKS((uint32_t)(i + 1) * 1000u);
    bool hint = any_other_zone_profile_active(s_at.zone_index);
    bool peek = state_is_running(s_at.state);
    if (!peek) return false;
    ThermoChannelSnapshot snap;
    thermo_channels_read(s_at.thermo_bus, &snap);
    bool not_running = autotune_engine_tick_under_lock(hint, peek, &snap);
    float duty[SIM_KILN_MAX_ZONES] = {0};
    for (int z = 0; z < s_kcfg.zone_count; z++) duty[z] = (s_relay_state & (1u << z)) ? 1.0f : 0.0f;
    if (s_kill_tick >= 0 && i >= s_kill_tick) duty[0] = 0.0f;
    if (s_stuck_after_probe && s_at.target_mode && !s_at.probe_phase && s_at.state == AUTOTUNE_ENGINE_SETTLING) duty[0] = 1.0f;
    sim_kiln_step(&s_kst, &s_kcfg, duty, 1.0f);
    return !not_running;
}

static int at_run_until_stopped(int max_ticks)
{
    int i = 0;
    while (i < max_ticks && at_tick(i)) i++;
    g_test_stub_tick = 0;
    return i;
}

static bool plant_trustworthy(void)
{
    for (int z = 0; z < s_kcfg.zone_count; z++) {
        if (s_kst.zone[z].delay_truncated) return false;
    }
    return !s_kst.substep_capped;
}

// ---- GOLDEN -----------------------------------------------------------------------------------------------
// Pinned from this harness's own deterministic output (float, single thread, no RNG: stable across runs; the
// printed lines show every observed value). Tolerances are far above float noise and far below any change a
// fit-input, trace-sampling or guard edit makes. Re-pin only after a deliberate engine change (the plan's E3
// moves the numbers when bring-up changes).
typedef struct {
    const char *preset;
    float step_duty;
    float k, tau_s, l_s;     /* golden fit */
    int   ticks;             /* golden run length (1 s ticks) */
    bool  settled;
    bool  dist;              /* false = the pure-delay sensor (known gap, see GOLDEN_STEP) */
} golden_step_t;
static const golden_step_t GOLDEN_STEP[] = {
    {"small_tau15_b20", 0.25f, 2468.6189f, 806.148f, 120.928f, 5880, true, true},
    /* E3a review LOW-6 re-pin: the boxcar sigma now carries sqrt(k) (it under-reported the noise of the k-sample means), so the
     * settle test is stricter and the tau30 run settles one heater window later (10920 -> 10980 ticks); the longer trace moves
     * K -0.03 %, tau -0.06 %. The tau15 rows are unchanged (they settle on the same tick). */
    {"small_tau30_b50", 0.25f, 1726.2512f, 1481.566f, 105.768f, 10980, true, true},
    /* E3a re-pin of the dist row: the settle slope now reads one heater window of means, so the dist run settles 60 s
     * later (5820 -> 5880 ticks; K/tau move <0.02 %). The pure-delay sensor carries the 60 s heater-window ripple; the settle slope is now taken on window means,
     * so the run settles (it used to run to the 4 h backstop with settled=false). */
    {"small_tau15_b20", 0.25f, 2462.2808f, 805.214f, 129.301f, 5820, true, false},
};
#define GOLDEN_TOL_REL 0.0002f /* float-deterministic harness; tight enough that a fit-window or 63% target edit moves it */

static void case_step_small(const golden_step_t *g)
{
    TEST_SECTION("STEP run on a small preset: reaches DONE, the fit is the golden one, A0a does not stop it");
    printf("  preset %s\n", g->preset);
    at_setup(g->preset, 1300.0f, g->dist);
    char err[96] = {0};
    TEST_CHECK(autotune_engine_run(0, g->step_duty, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "start accepted");
    int n = at_run_until_stopped(6 * 3600);
    float final_c = sim_kiln_reading_c(&s_kst, &s_kcfg, 0);
    printf("  step %s: ticks=%d state=%d K=%.4f tau=%.3f L=%.3f settled=%d final=%.1f\n", g->preset, n,
           (int)s_at.state, (double)s_at.model.k_gain_c_per_duty, (double)s_at.model.tau_s,
           (double)s_at.model.dead_time_s, (int)s_at.model.settled, (double)final_c);
    TEST_CHECK(plant_trustworthy(), "plant ring/sub-step not truncated");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the run ends DONE (not ABORTED)");
    TEST_CHECK(s_relay_state == 0, "relays off at the end");
    /* The fit gain is the plant's: the end reading rise over the step duty (the trace ends near steady state). */
    float duty_v[SIM_KILN_MAX_ZONES] = {g->step_duty, 0, 0};
    float ss_c = 0.0f;
    TEST_CHECK(sim_kiln_steady_state(&s_kcfg, NULL, duty_v, NULL, &ss_c), "plant steady state converges");
    float k_plant = (ss_c - s_kcfg.zone[0].plant.ambient_c) / g->step_duty;
    printf("  plant steady-state K=%.2f\n", (double)k_plant);
    TEST_CHECK(fabsf(s_at.model.k_gain_c_per_duty - k_plant) <= 0.02f * k_plant, "fit K within 2% of the plant's steady-state rise / duty");
    TEST_CHECK(fabsf(s_at.model.k_gain_c_per_duty - g->k) <= GOLDEN_TOL_REL * g->k, "golden K");
    TEST_CHECK(fabsf(s_at.model.tau_s - g->tau_s) <= GOLDEN_TOL_REL * g->tau_s, "golden tau");
    TEST_CHECK(fabsf(s_at.model.dead_time_s - g->l_s) <= GOLDEN_TOL_REL * g->l_s + 0.05f, "golden L");
    TEST_CHECK(n == g->ticks, "golden run length");
    TEST_CHECK(s_at.model.settled == g->settled, "golden settled flag");
}

// A fit on a trace cut off at about 3 tau (the asymptote-extrapolation and 63% crossing paths of pid_autotune.c: a
// settled trace barely exercises them). Same finish the engine uses on the max-duration backstop.
#define GOLDEN_TRUNC_TICKS 3180
#define GOLDEN_TRUNC_K 2478.2307f
#define GOLDEN_TRUNC_TAU 811.869f
#define GOLDEN_TRUNC_L 120.928f
static void case_step_truncated_fit(void)
{
    TEST_SECTION("STEP trace cut at ~3 tau: the extrapolated fit is the golden one");
    at_setup("small_tau15_b20", 1300.0f, true);
    char err[96] = {0};
    TEST_CHECK(autotune_engine_run(0, 0.25f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "start accepted");
    for (int i = 0; i < GOLDEN_TRUNC_TICKS && at_tick(i); i++) {}
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_STEPPING, "still stepping at the cut");
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    autotune_finalize_fit();
    xSemaphoreGive(s_at.lock);
    printf("  truncated: state=%d K=%.4f tau=%.3f L=%.3f settled=%d\n", (int)s_at.state,
           (double)s_at.model.k_gain_c_per_duty, (double)s_at.model.tau_s, (double)s_at.model.dead_time_s,
           (int)s_at.model.settled);
    TEST_CHECK(s_at.model.valid, "a valid model");
    TEST_CHECK(!s_at.model.settled, "not settled");
    TEST_CHECK(fabsf(s_at.model.k_gain_c_per_duty - GOLDEN_TRUNC_K) <= GOLDEN_TOL_REL * GOLDEN_TRUNC_K, "golden K");
    TEST_CHECK(fabsf(s_at.model.tau_s - GOLDEN_TRUNC_TAU) <= GOLDEN_TOL_REL * GOLDEN_TRUNC_TAU, "golden tau");
    TEST_CHECK(fabsf(s_at.model.dead_time_s - GOLDEN_TRUNC_L) <= GOLDEN_TOL_REL * GOLDEN_TRUNC_L + 0.05f, "golden L");
    g_test_stub_tick = 0;
}

static void case_big_stopped_by_a0a(const char *preset)
{
    TEST_SECTION("STEP run on a big preset: A0a slow-kiln stop, relays off, nothing to accept");
    printf("  preset %s\n", preset);
    at_setup(preset, 1300.0f, true);
    char err[96] = {0};
    TEST_CHECK(autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "start accepted");
    int n = at_run_until_stopped(6 * 3600);
    printf("  step %s: ticks=%d state=%d reason=[%s]\n", preset, n, (int)s_at.state, s_at.abort_reason);
    TEST_CHECK(plant_trustworthy(), "plant ring/sub-step not truncated");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "a big kiln's STEP run is stopped (ABORTED)");
    TEST_CHECK(strstr(s_at.abort_reason, "too slow") != NULL, "the stop names the slow kiln");
    TEST_CHECK(s_relay_state == 0, "relays off");
    TEST_CHECK(n < 3 * 3600, "stopped before the budget");
}

// E3a: target mode. The probe duty is floored at the effective min-on so it actually renders (0.15 x 60 s = 9 s < 10 s
// min-on rendered OFF -> "rose only 0.00C" on every kiln). A weak element (x0.2) keeps the probe's coast small.
// KNOWN GAP (E3): once the probe heats, the post-probe re-settle (heat off, the zone coasts up) trips guard 3
// ("heat commanded off ... rose", 1 C/min over the 0.5 C/min-class runaway rate) -- the target flow was never
// exercised past the probe because the probe never heated. Pinned so the E3 fix is a visible change; the target
// run does NOT reach the target today.
static void case_target_probe_heats(void)
{
    TEST_SECTION("target-mode run: the probe renders ON and heats the zone, post-probe re-settle (E3b guard-3 floor)");
    at_setup("small_tau15_b20", 1300.0f, true);
    s_kcfg.zone[0].plant.heater_power_w *= 0.2f;
    sim_kiln_reset(&s_kst, &s_kcfg);
    char err[96] = {0};
    TEST_CHECK(autotune_engine_run_to_target(0, 150.0f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "start accepted");
    float probe_duty = s_at.step_duty;
    TEST_CHECK(probe_duty * 60000.0f >= 10000.0f, "probe on-time per 60 s window reaches the 10 s min-on");
    float t0 = sim_kiln_reading_c(&s_kst, &s_kcfg, 0), max_in_probe = t0;
    int n = 0;
    while (n < 6 * 3600 && at_tick(n)) {
        if (s_at.probe_phase) {
            float t = sim_kiln_reading_c(&s_kst, &s_kcfg, 0);
            if (t > max_in_probe) max_in_probe = t;
        }
        n++;
    }
    g_test_stub_tick = 0;
    printf("  target: probe duty %.4f, ticks=%d state=%d reason=[%s] probe max rise=%.1f\n", (double)probe_duty, n,
           (int)s_at.state, s_at.abort_reason, (double)(max_in_probe - t0));
    TEST_CHECK(plant_trustworthy(), "plant ring/sub-step not truncated");
    {
        float duty_v[SIM_KILN_MAX_ZONES] = {probe_duty, 0, 0};
        float ss_c = 0.0f;
        TEST_CHECK(sim_kiln_steady_state(&s_kcfg, NULL, duty_v, NULL, &ss_c), "plant steady state converges");
        float k_plant = (ss_c - s_kcfg.zone[0].plant.ambient_c) / probe_duty;
        printf("  probe_k_rough=%.1f plant K=%.1f\n", (double)s_at.probe_k_rough, (double)k_plant);
        /* The probe is cut at ~0.04 tau, so its K is biased low (about half the plant's) -- pinned, not compared to the
         * plant: the fit divides by the duty it was given, so the 0.15 constant would read 1.39x higher (364). */
        TEST_CHECK(fabsf(s_at.probe_k_rough - 261.8f) <= 0.03f * 261.8f, "probe K fit (at the floored duty) matches its pin");
        TEST_CHECK(s_at.probe_k_rough < 0.6f * k_plant && s_at.probe_k_rough > 0.35f * k_plant, "and sits in the plant-K band the short probe is known to give");
    }
    TEST_CHECK(max_in_probe - t0 > 20.0f, "the probe heated the zone (was 0.00 C: it rendered off)");
    TEST_CHECK(!(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "heat commanded off") != NULL),
               "E3b: the post-probe re-settle does not trip guard 3");
    printf("  probe fit tau=%.1f L=%.1f\n", (double)AT_ZR().probe_tau_s, (double)AT_ZR().probe_dead_time_s);
    /* Next gap (not E3b): the 180 s re-settle after a 33 C probe is too short for the readiness drift limit. */
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "still drifting") != NULL,
               "KNOWN GAP pinned: the re-settle ends on the readiness drift refusal, past the old 160 s guard-3 trip");
    TEST_CHECK(n > 400, "ran well past the old guard-3 trip tick (160 s after the probe)");
    TEST_CHECK(s_relay_state == 0, "relays off at the end");
}

// E3b: high-gain plant (default element, K ~2470 C/duty), target 150 C: the floored probe heats fast.
static void case_target_high_gain(void)
{
    TEST_SECTION("target-mode run on a high-gain small preset stays inside the overrun bound");
    at_setup("small_tau15_b20", 1300.0f, true);
    char err[96] = {0};
    TEST_CHECK(autotune_engine_run_to_target(0, 150.0f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "start accepted");
    float t0 = sim_kiln_reading_c(&s_kst, &s_kcfg, 0), tmax = t0;
    int n = 0;
    while (n < 6 * 3600 && at_tick(n)) {
        float t = sim_kiln_reading_c(&s_kst, &s_kcfg, 0);
        if (t > tmax) tmax = t;
        n++;
    }
    g_test_stub_tick = 0;
    printf("  highgain: ticks=%d state=%d reason=[%s] max=%.1f t0=%.1f\n", n, (int)s_at.state, s_at.abort_reason,
           (double)tmax, (double)t0);
    TEST_CHECK(plant_trustworthy(), "plant ring/sub-step not truncated");
    TEST_CHECK(tmax <= 150.0f + autotune_target_margin_c(150.0f - t0) + 5.0f, "never above target + margin (+5 C sensor lag)");
    TEST_CHECK(strstr(s_at.abort_reason, "target overrun") == NULL, "no A0a overrun abort (was: aborted at 80 C at tick 432)");
    TEST_CHECK(tmax < 150.0f, "the zone never reaches the target during the probe + coast");
    /* KNOWN GAP (E3 designs the high-gain probe): the probe ended on the 25 % rise bound with an unconverged fit (K ~25x low),
     * so the run now refuses before guard 3's 20 C margin (which would have tripped on the 2.3x coast at ~335 s). */
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "too strong for target mode") != NULL,
               "KNOWN GAP pinned: high-gain probe ends on the rise bound, refused as too strong for target mode");
    TEST_CHECK(s_relay_state == 0, "relays off at the end");
}

// E3b: a real runaway (heat stuck on after the probe) still trips guard 3 inside the capped floor window.
static void case_target_stuck_heat(void)
{
    TEST_SECTION("target re-settle with the heat stuck on still trips guard 3 within the capped settle");
    at_setup("small_tau15_b20", 1300.0f, true);
    s_kcfg.zone[0].plant.heater_power_w *= 0.2f;
    sim_kiln_reset(&s_kst, &s_kcfg);
    s_stuck_after_probe = true;
    char err[96] = {0};
    TEST_CHECK(autotune_engine_run_to_target(0, 150.0f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "start accepted");
    int n = 0, probe_end = -1;
    float t_probe_end = 0.0f;
    while (n < 6 * 3600 && at_tick(n)) {
        if (probe_end < 0 && !s_at.probe_phase) { probe_end = n; t_probe_end = sim_kiln_reading_c(&s_kst, &s_kcfg, 0); }
        n++;
    }
    float stuck_rise_c = sim_kiln_reading_c(&s_kst, &s_kcfg, 0) - t_probe_end;
    s_stuck_after_probe = false;
    g_test_stub_tick = 0;
    printf("  stuck: probe_end=%d trip_tick=%d state=%d reason=[%s]\n", probe_end, n, (int)s_at.state, s_at.abort_reason);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "heat commanded off") != NULL,
               "guard 3 trips on the stuck heat");
    TEST_CHECK(probe_end > 0 && (float)(n - probe_end) <= AUTOTUNE_OFF_SETTLE_CAP_S + 60.0f,
               "inside the capped settle window (plus the heat-off ramp-in)");
    printf("  stuck: window %d s, rise at trip %.1f C\n", n - probe_end, (double)stuck_rise_c);
    TEST_CHECK(stuck_rise_c < 85.0f, "stuck-heat rise at the trip stays small (about 75 C at cap 300 on this plant; 190 C at cap 600)");
    TEST_CHECK(s_relay_state == 0, "relays off");
}

// E3b MED-3: a single-sample reading spike over the rise bound must not end the probe early.
static void case_probe_rise_spike(void)
{
    TEST_SECTION("target probe: a one-sample spike over the rise bound does not end the probe");
    at_setup("small_tau15_b20", 1300.0f, true);
    s_kcfg.zone[0].plant.heater_power_w *= 0.2f;
    sim_kiln_reset(&s_kst, &s_kcfg);
    char err[96] = {0};
    TEST_CHECK(autotune_engine_run_to_target(0, 150.0f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "start accepted");
    s_spike_from = 300; s_spike_to = 308; s_spike_c = 100.0f; /* 9 ticks: covers exactly one 10 s sample */
    unsigned max_over = 0u;
    bool ended_early = false;
    for (int n = 0; n < 340 && at_tick(n); n++) {
        if (s_at.probe_rise_over_count > max_over) max_over = s_at.probe_rise_over_count;
        if (!s_at.probe_phase || s_at.probe_ended_on_rise_bound) ended_early = true;
    }
    s_spike_from = s_spike_to = -1; s_spike_c = 0.0f;
    g_test_stub_tick = 0;
    printf("  spike: max over-count %u ended_early=%d\n", max_over, (int)ended_early);
    TEST_CHECK(max_over == 1u, "the spike was counted once");
    TEST_CHECK(!ended_early, "one sample over the bound does not end the probe");
}

static void case_step_duty_half(void)
{
    TEST_SECTION("STEP at duty 0.5 on small_tau15 completes");
    at_setup("small_tau15_b20", 1300.0f, true);
    char err[96] = {0};
    TEST_CHECK(autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "start accepted");
    int n = at_run_until_stopped(6 * 3600);
    printf("  duty0.5: ticks=%d state=%d reason=[%s] K=%.1f settled=%d\n", n, (int)s_at.state, s_at.abort_reason,
           (double)s_at.model.k_gain_c_per_duty, (int)s_at.model.settled);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the 0.5 duty run ends DONE");
    TEST_CHECK(s_relay_state == 0, "relays off");
}

// E3a: real element death (plant gets no heat from tick 1500 on) is still detected, at most one heater window after
// the drop first reaches DEATH_DROP_C -- and NOT on that first tick (the persistence requirement: that is what keeps
// 5.5C of PWM ripple from tripping it).
static void case_element_death_timing(void)
{
    TEST_SECTION("element death mid-step: detected after the drop persists one heater window, not before");
    at_setup("small_tau15_b20", 1300.0f, true);
    s_kill_tick = 1500;
    char err[96] = {0};
    TEST_CHECK(autotune_engine_run(0, 0.25f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "start accepted");
    int first_drop = -1, n = 0;
    for (; n < 6 * 3600; n++) {
        bool run = at_tick(n);
        if (first_drop < 0 && AT_ZR().step_death_drop_ticks > 0u) first_drop = n;
        if (!run) break;
    }
    s_kill_tick = -1;
    g_test_stub_tick = 0;
    int win = (int)(AT_ZR().heater_cfg.window_ms / 1000u);
    printf("  death: first_drop_tick=%d abort_tick=%d window=%d state=%d reason=[%s]\n", first_drop, n, win,
           (int)s_at.state, s_at.abort_reason);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "a dead element aborts the run");
    TEST_CHECK(strstr(s_at.abort_reason, "element died") != NULL, "the abort names the dead element");
    TEST_CHECK(first_drop > 0, "the drop was seen");
    TEST_CHECK(n - first_drop >= win - 1, "not tripped before the drop persisted a full window");
    TEST_CHECK(n - first_drop <= win + 2, "detection delayed by at most one window vs the old single-tick check");
    TEST_CHECK(s_relay_state == 0, "relays off");
}

static void case_probe_duty_floor_unit(void)
{
    TEST_SECTION("autotune_probe_duty_for_cfg: floor, margin, refusal");
    heater_output_cfg_t c = {.window_ms = 60000u, .min_on_ms = 10000u, .min_off_ms = 10000u};
    float d = autotune_probe_duty_for_cfg(&c);
    TEST_CHECK(d * 60000.0f >= 10000.0f && d > AUTOTUNE_ENGINE_PROBE_DUTY, "default 60 s / 10 s renders on");
    c.min_on_ms = 2000u; /* below the 10 s hard floor: the floor governs */
    TEST_CHECK(autotune_probe_duty_for_cfg(&c) * 60000.0f >= 10000.0f, "min_on below the floor still floored");
    c.window_ms = 300000u; c.min_on_ms = 10000u;
    TEST_CHECK(fabsf(autotune_probe_duty_for_cfg(&c) - AUTOTUNE_ENGINE_PROBE_DUTY) < 1e-6f, "long window keeps 0.15");
    c.window_ms = 12000u;
    TEST_CHECK(autotune_probe_duty_for_cfg(&c) == 0.0f, "refused: the floored pulse does not fit a 12 s window");
    c.window_ms = 60000u; c.min_off_ms = 50000u;
    TEST_CHECK(autotune_probe_duty_for_cfg(&c) == 0.0f, "refused: min_off leaves no room (would render full ON)");
}

// E3b: guard-3 settle floor and identify-duty floor units.
static void case_e3b_units(void)
{
    TEST_SECTION("E3b: off-settle floor is capped, needs a usable fit; identify duty floor and refusal");
    TEST_CHECK(autotune_target_off_settle_floor_s(100.0f, 0.0f, 10.0f, 1.0f) == 0.0f, "no tau: no floor");
    TEST_CHECK(autotune_target_off_settle_floor_s(100.0f, 100.0f, 10.0f, 0.0f) == 0.0f, "no rate: no floor");
    TEST_CHECK(fabsf(autotune_target_off_settle_floor_s(50.0f, 100.0f, 1.0f, 1.0f) - 50.0f) < 1e-3f,
               "rise below tau*rate: no decay term, just L");
    TEST_CHECK(fabsf(autotune_target_off_settle_floor_s(50.0f, 100.0f, 10.0f, 1.0f) - (50.0f + 100.0f * logf(6.0f))) < 1e-2f,
               "L + tau ln(A/(tau r)) = 229.2 s");
    TEST_CHECK(autotune_target_off_settle_floor_s(100.0f, 1000.0f, 500.0f, 1.0f) == AUTOTUNE_OFF_SETTLE_CAP_S, "capped");
    TEST_CHECK(AUTOTUNE_OFF_SETTLE_CAP_S == 300.0f, "cap is 300 s");
    {
        thermal_guard_cfg_t g = {0};
        s_at.zone_index = 1; /* E3f: the probe fields are per zone, read through AT_ZR(), not zr[0] */
        s_at.zr[0].probe_dead_time_s = 0.0f; s_at.zr[0].probe_tau_s = 0.0f; s_at.zr[0].probe_rise_c = 0.0f;
        AT_ZR().probe_dead_time_s = 50.0f; AT_ZR().probe_tau_s = 100.0f; AT_ZR().probe_rise_c = 10.0f;
        s_at.target_mode = true; s_at.probe_phase = false; s_at.state = AUTOTUNE_ENGINE_SETTLING;
        autotune_apply_target_off_settle_floor(&g);
        TEST_CHECK(fabsf(g.off_settle_s - (50.0f + 100.0f * logf(6.0f))) < 1e-2f, "floor applies in the target re-settle (default rate 1 C/min)");
        g.off_settle_s = 500.0f; autotune_apply_target_off_settle_floor(&g);
        TEST_CHECK(g.off_settle_s == 500.0f, "a longer configured settle is never lowered");
        AT_ZR().probe_tau_s = 1000.0f; AT_ZR().probe_rise_c = 500.0f; g.off_settle_s = 0.0f; autotune_apply_target_off_settle_floor(&g);
        TEST_CHECK(g.off_settle_s == AUTOTUNE_OFF_SETTLE_CAP_S, "capped in the state");
        AT_ZR().probe_tau_s = 100.0f; AT_ZR().probe_rise_c = 10.0f;
        s_at.state = AUTOTUNE_ENGINE_STEPPING; g.off_settle_s = 0.0f; autotune_apply_target_off_settle_floor(&g);
        TEST_CHECK(g.off_settle_s == 0.0f, "STEPPING: default settle untouched");
        s_at.state = AUTOTUNE_ENGINE_SETTLING; s_at.probe_phase = true; autotune_apply_target_off_settle_floor(&g);
        TEST_CHECK(g.off_settle_s == 0.0f, "probe phase: untouched");
        s_at.probe_phase = false; s_at.target_mode = false; autotune_apply_target_off_settle_floor(&g);
        TEST_CHECK(g.off_settle_s == 0.0f, "plain (non-target) run: untouched");
        s_at.zone_index = 0;
    }
    heater_output_cfg_t c = {.window_ms = 60000u, .min_on_ms = 20000u, .min_off_ms = 10000u};
    float d = autotune_identify_duty_for_cfg(AUTOTUNE_STEP_MIN_DUTY, &c, false);
    TEST_CHECK(d * 60000.0f >= 20000.0f, "0.2 at min_on 20 s / 60 s window is floored up to render");
    TEST_CHECK(autotune_identify_duty_for_cfg(0.8f, &c, false) == 0.8f, "a higher duty is kept");
    c.min_off_ms = 10000u;
    TEST_CHECK(autotune_identify_duty_for_cfg(0.95f, &c, false) == 0.0f, "target: 0.95 leaves 3 s off < min_off: refused");
    {
        float dc = autotune_identify_duty_for_cfg(0.95f, &c, true);
        TEST_CHECK(dc > 0.0f && dc < 0.95f && (60000.0f - dc * 60000.0f) >= 10000.0f, "plain: clamped to a duty with min_off room");
    }
    TEST_CHECK(autotune_identify_duty_for_cfg(1.0f, &c, true) == 1.0f && autotune_identify_duty_for_cfg(1.0f, &c, false) == 1.0f,
               "1.0 is deliberate full ON, kept");
    c.min_off_ms = 50000u;
    TEST_CHECK(autotune_identify_duty_for_cfg(0.5f, &c, false) == 0.0f, "unrenderable window: refused (0)");
    at_setup("small_tau15_b20", 1300.0f, true);
    char err[96] = {0};
    TEST_CHECK(autotune_engine_run(0, 0.2f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "plain run accepted");
    TEST_CHECK(s_at.step_duty * 60000.0f >= 10000.0f, "plain run step duty rendered on");
    printf("  plain run step duty %.3f (asked 0.2)\n", (double)s_at.step_duty);
    s_stub_heater_window_ms = 60000.0f; s_stub_heater_min_on_ms = 20000.0f; s_stub_heater_min_off_ms = 10000.0f;
    at_setup("small_tau15_b20", 1300.0f, true);
    TEST_CHECK(autotune_engine_run(0, 0.2f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "min_on 20 s: run accepted");
    TEST_CHECK(s_at.step_duty * 60000.0f >= 20000.0f, "min_on 20 s: 0.2 floored up to a renderable duty");
    printf("  min_on 20 s: step duty %.3f\n", (double)s_at.step_duty);
    s_stub_heater_min_off_ms = 50000.0f;
    at_setup("small_tau15_b20", 1300.0f, true);
    TEST_CHECK(!autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err)) && strstr(err, "cannot render") != NULL,
               "unrenderable cfg: run refused with a reason");
    s_stub_heater_window_ms = s_stub_heater_min_on_ms = s_stub_heater_min_off_ms = 0.0f;
}

int main(void)
{
    for (size_t i = 0; i < sizeof(GOLDEN_STEP) / sizeof(GOLDEN_STEP[0]); i++) case_step_small(&GOLDEN_STEP[i]);
    case_step_truncated_fit();
    case_probe_duty_floor_unit();
    case_target_probe_heats();
    case_target_high_gain();
    case_target_stuck_heat();
    case_probe_rise_spike();
    case_e3b_units();
    case_step_duty_half();
    case_element_death_timing();
    static const char *const big[] = {"big_uncoupled", "big_rad30", "big_rad60", "big_coupling_medium",
                                      "big_underpowered_top", "big_load_3x", "big_dead_time_x2"};
    for (size_t i = 0; i < sizeof(big) / sizeof(big[0]); i++) case_big_stopped_by_a0a(big[i]);
    printf("\n%d checks, %d failures\n", g_test_count, g_test_failures);
    return g_test_failures ? 1 : 0;
}
