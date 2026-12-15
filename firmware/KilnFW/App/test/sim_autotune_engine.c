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

#include "test_common.h"

#include "esp_err.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "sim_plant.h"
#include "sim_kiln_presets.h"

#include "../drivers/control/autotune_engine.c"
#include "../drivers/control/autotune_engine_guard.c"
#include "../drivers/control/autotune_engine_step_identify.c"
#include "../drivers/control/autotune_engine_relay.c"
#include "../drivers/control/autotune_engine_coupling.c"

// ---- plant glue ------------------------------------------------------------------------------------------
static sim_kiln_cfg_t s_kcfg;
static sim_kiln_state_t s_kst;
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
        out[n].tc_temperature_c = quantise_c(sim_kiln_reading_c(&s_kst, &s_kcfg, z));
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
    {"small_tau15_b20", 0.25f, 2468.4009f, 806.014f, 120.928f, 5820, true, true},
    {"small_tau30_b50", 0.25f, 1726.7466f, 1482.511f, 105.768f, 10920, true, true},
    /* KNOWN GAP (E3 hardening): the pure-delay sensor carries the 60 s heater-window ripple, the settle slope reads
     * it, and the run only ends at the 4 h backstop with settled=false. Pinned so a fix is a visible change. */
    {"small_tau15_b20", 0.25f, 2469.8015f, 807.492f, 129.301f, 14580, false, false},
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

int main(void)
{
    for (size_t i = 0; i < sizeof(GOLDEN_STEP) / sizeof(GOLDEN_STEP[0]); i++) case_step_small(&GOLDEN_STEP[i]);
    case_step_truncated_fit();
    static const char *const big[] = {"big_uncoupled", "big_rad30", "big_rad60", "big_coupling_medium",
                                      "big_underpowered_top", "big_load_3x", "big_dead_time_x2"};
    for (size_t i = 0; i < sizeof(big) / sizeof(big[0]); i++) case_big_stopped_by_a0a(big[i]);
    printf("\n%d checks, %d failures\n", g_test_count, g_test_failures);
    return g_test_failures ? 1 : 0;
}
