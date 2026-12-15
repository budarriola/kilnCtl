// sim_autotune_m1 -- E3k of docs/AUTOTUNE_ALL_ZONES_PLAN.md (sec 7.5, case M1): the REAL all-zones engine (autotune_engine*.c
// #included into this translation unit like sim_autotune_engine.c does) run end to end against the E3j FAKE EXECUTOR
// (sim_autotune_fake_exec.c over the E3c stepwise S3 session) on the S1 plants. The engine builds its own bring-up
// schedule, starts it through profile_executor_run_autotune() (the fake's version builds the S3 session from it, with the
// bootstrap PI the engine asked for), and every tick drives autotune_az_task_tick() the way task_entry() does.
//
// Known limits of the E3j fake that this harness inherits (hand to E3o / E3q, do not work around in production code):
//   * hold_now checks ONE global max_temp (the real executor checks per driving zone);
//   * no load cap and no per-segment max_temp / zone-limit model; the segment index is the S3 phase's segment.
//
// The plant is the S1 preset with the element power scaled by 1/Ct(T_test) like sim_autotune_ab.c (the S3 plant has no R(T)).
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
#include "sim_autotune_fake_exec.h"

#define AT_HOST_STUBS_OWN_THERMO_READ
#define AT_HOST_STUBS_OWN_RELAY_WRITE
#define AT_HOST_STUBS_OWN_AT_EXEC
#define AT_HOST_STUBS_OWN_ZONE_MODEL

#include "../drivers/control/autotune_engine.c"
#include "../drivers/control/autotune_engine_guard.c"
#include "../drivers/control/autotune_engine_step_identify.c"
#include "../drivers/control/autotune_engine_relay.c"
#include "../drivers/control/autotune_engine_coupling.c"
#include "../drivers/control/autotune_engine_allzones.c"
#include "../drivers/control/autotune_engine_allzones_fit.c"

static float s_amb_c = 25.0f;
static uint8_t s_nz = 3;
static float s_max_ramp = 600.0f; /* the zones' max ramp (C/h) the engine reads */
static float s_pwr_top = 1.0f; /* extra power multiplier on the top zone (a weaker element) */

esp_err_t MAX31856_read_all(MAX31856BusClass *bus, MAX31856Reading *out, size_t max_readings, size_t *out_count)
{
    (void)bus;
    size_t n = 0;
    for (int z = 0; z < s_nz && n < max_readings; z++) { /* before the run starts every zone reads ambient */
        memset(&out[n], 0, sizeof(out[n]));
        out[n].channel = (uint8_t)z;
        out[n].tc_temperature_c = s_amb_c;
        out[n].cj_temperature_c = s_amb_c;
        n++;
    }
    if (out_count) *out_count = n;
    return ESP_OK;
}

esp_err_t kiln_io_owner_command_set_relay_mask_authorized(uint8_t mask, uint8_t value)
{
    (void)mask;
    (void)value;
    return ESP_OK;
}

#include "autotune_engine_host_stubs.h"

#define M1_T_TEST_C SIM_KILN_BIG_T_TEST_C
#define M1_MAX_TEMP_C SIM_KILN_BIG_MAX_TEMP_C
#define M1_CT_RISE 0.05
static double m1_ct_of_t(double t)
{
    double ct = 1.0 + M1_CT_RISE * (t - 20.0) / 1280.0;
    return ct < 1.0 ? 1.0 : ct;
}

typedef struct {
    int ticks;
    bool ended;
    autotune_engine_state_t state;
    uint8_t flags;
    char reason[96];
    int seg_cp_done;     /* tick the checkpoint decision was made (hold ended) */
    bool relays_off;
    bool board_free;
    float t_peak_c;
    float tau_climb_s;
    float u_cp[3];
    int cp_s;
    bool bootstrap_ok;
} m1_out_t;

typedef struct {
    int inject_fault_at;  /* tick, -1 none */
    int inject_pause_at;
    int abort_at;
} m1_inject_t;

static void m1_setup(const char *preset, sim_kiln_cfg_t *plant)
{
    TEST_CHECK(sim_kiln_preset_by_name(preset, plant), "preset exists");
    for (int z = 0; z < plant->zone_count; z++) plant->zone[z].plant.heater_power_w /= (float)m1_ct_of_t(M1_T_TEST_C);
    if (plant->zone_count == 3) plant->zone[2].plant.heater_power_w *= s_pwr_top;
    plant->sensor_noise_c = 0.0f;
    s_nz = (uint8_t)plant->zone_count;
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
    s_stub_max_temp_c = M1_MAX_TEMP_C;
    s_stub_min_temp_c = 0.0f;
    s_stub_get_max_ramp_value = s_max_ramp;
    s_stub_thermo_count = (uint8_t)plant->zone_count;
    s_stub_set_pid_result = true;
    reset_readiness_facts_to_ready();
    g_test_stub_tick = 0;
    fx_reset_lock_violations();

    sfe_cfg_t tmpl;
    sfe_cfg_default(&tmpl);
    tmpl.plant = *plant;
    tmpl.ramp_assist = true;
    tmpl.dwell_lock = true;
    tmpl.plant.supply_walk_amp = 0.0f;
    fx_set_template(&tmpl, M1_MAX_TEMP_C, 600.0f);
}

static void m1_run(const char *preset, const m1_inject_t *inj, int max_ticks, m1_out_t *o)
{
    sim_kiln_cfg_t plant;
    memset(o, 0, sizeof(*o));
    m1_setup(preset, &plant);
    char err[160] = {0};
    TEST_CHECK(autotune_engine_run_all(0.0f, err, sizeof(err)), "the all-zones start is accepted");
    if (s_at.state != AUTOTUNE_ENGINE_ALLZONES) { printf("  start refused: %s\n", err); return; }
    {
        const profile_exec_at_cfg_t *c = fx_last_cfg();
        o->bootstrap_ok = true;
        for (int z = 0; z < plant.zone_count; z++) o->bootstrap_ok = o->bootstrap_ok && c->zone[z].bootstrap;
    }
    int i = 0;
    for (; i < max_ticks && s_at.state == AUTOTUNE_ENGINE_ALLZONES; i++) {
        g_test_stub_tick += 1000u;
        if (inj && i == inj->inject_fault_at) fx_inject_fault(0);
        if (inj && i == inj->inject_pause_at) fx_inject_pause();
        if (inj && i == inj->abort_at) autotune_engine_abort("m1 user abort");
        (void)fx_tick();
        (void)autotune_az_task_tick();
        if (s_at.az_ws && o->seg_cp_done == 0 && s_at.az_ws->cp_done) o->seg_cp_done = i;
        if (s_at.az_ws) {
            for (int z = 0; z < plant.zone_count; z++) {
                const float t = s_at.az_ws->s_t[z];
                if (t > o->t_peak_c) o->t_peak_c = t;
            }
            o->tau_climb_s = s_at.az_ws->tau_climb_s;
        }
    }
    o->ticks = i;
    o->ended = s_at.state != AUTOTUNE_ENGINE_ALLZONES;
    o->state = s_at.state;
    o->flags = s_at.az_flags;
    for (int z = 0; z < 3; z++) o->u_cp[z] = s_at.az_u_cp[z];
    o->cp_s = (int)s_at.az_cp_s;
    snprintf(o->reason, sizeof(o->reason), "%s", s_at.abort_reason);
    o->relays_off = fx_relays_off();
    o->board_free = !profile_executor_at_board_lock();
    printf("  u_cp = %.3f %.3f %.3f at %d s\n", (double)o->u_cp[0], (double)o->u_cp[1], (double)o->u_cp[2], o->cp_s);
    printf("  %s: ticks=%d (%.1f h) state=%d flags=0x%02X cp_tick=%d peak=%.0f tau_climb=%.0f s reason=\"%s\"\n", preset, o->ticks,
           (double)o->ticks / 3600.0, (int)o->state, (unsigned)o->flags, o->seg_cp_done, (double)o->t_peak_c, (double)o->tau_climb_s, o->reason);
}

static void m1_common(const m1_out_t *o, const char *what)
{
    char m[160];
    snprintf(m, sizeof(m), "%s: the run ended inside the 16 h whole-run cap", what);
    TEST_CHECK(o->ended && o->ticks < (int)AUTOTUNE_AZ_RUN_CAP_S, m);
    snprintf(m, sizeof(m), "%s: relays off, board lock cleared, workspace freed", what);
    TEST_CHECK(o->relays_off && o->board_free && s_at.az_ws == NULL && !autotune_engine_allzones_active(), m);
    snprintf(m, sizeof(m), "%s: no executor call was made with the engine lock held (E3h rule)", what);
    TEST_CHECK(fx_lock_violations() == 0, m);
    snprintf(m, sizeof(m), "%s: every tuned zone was started as a bootstrap zone", what);
    TEST_CHECK(o->bootstrap_ok, m);
    snprintf(m, sizeof(m), "%s: a finished run offers no model to accept (E3l builds it)", what);
    TEST_CHECK(!autotune_engine_accept(NULL, NULL), m);
}

static void case_big_uncoupled(void)
{
    TEST_SECTION("M1 big_uncoupled: ramp 1, checkpoint hold converges with headroom, the climb runs to the nominal T_test");
    m1_out_t o;
    m1_run("big_uncoupled", NULL, 16 * 3600, &o);
    m1_common(&o, "big_uncoupled");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE && (o.flags & AUTOTUNE_AZ_FLAG_CLIMB_DONE) != 0 && (o.flags & AUTOTUNE_AZ_FLAG_CP_STOP) == 0,
               "headroom at the checkpoint: no stop, the schedule reaches T_test");
    TEST_CHECK(o.seg_cp_done > 0 && o.tau_climb_s > 0.0f, "the checkpoint was decided and tau_climb_s reported");
}

static void case_big_underpowered_top(void)
{
    TEST_SECTION("M1 big_underpowered_top: the stock preset has headroom at T_cp (flagged climb, no stop); a weaker top element stops the run at the checkpoint");
    m1_out_t o;
    m1_run("big_underpowered_top", NULL, 16 * 3600, &o);
    m1_common(&o, "big_underpowered_top");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE && (o.flags & AUTOTUNE_AZ_FLAG_CP_STOP) == 0 && (o.flags & AUTOTUNE_AZ_FLAG_CLIMB_DONE) != 0,
               "the stock preset's top zone holds T_cp below the duty limit: no stop");
    TEST_CHECK(o.u_cp[2] > o.u_cp[0] + 0.1f, "and the checkpoint measured the top zone's higher hold duty");
    /* headroom only: a weaker top element (x0.66) measures a converged hold duty over the limit; the run estimate is fine */
    s_pwr_top = 0.66f;
    m1_run("big_underpowered_top", NULL, 16 * 3600, &o);
    s_pwr_top = 1.0f;
    m1_common(&o, "big_underpowered_top x0.66");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE && (o.flags & AUTOTUNE_AZ_FLAG_CP_STOP) != 0 && (o.flags & AUTOTUNE_AZ_FLAG_CLIMB_DONE) == 0,
               "a top zone with no headroom at T_cp: the run stops at the checkpoint, flagged, never aborted");
    TEST_CHECK((o.flags & AUTOTUNE_AZ_FLAG_CP_HEADROOM) != 0 && (o.flags & AUTOTUNE_AZ_FLAG_CP_ESTIMATE) == 0, "the headroom flag alone names the cause");
    TEST_CHECK(o.u_cp[2] >= 0.85f && o.u_cp[0] < 0.85f && o.u_cp[1] < 0.85f && o.cp_s > 0, "the top zone's recorded hold duty is over the limit, the others are not");
    TEST_CHECK(o.t_peak_c < 900.0f, "the stop came at T_cp (835 C), before any climb");
    /* estimate only: a 94 C/h max ramp passes the start check (15.9 h) but the checkpoint's estimate is over 16 h; the duty has room */
    s_max_ramp = 94.0f;
    m1_run("big_underpowered_top", NULL, 16 * 3600, &o);
    s_max_ramp = 600.0f;
    m1_common(&o, "big_underpowered_top at 94 C/h");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE && (o.flags & AUTOTUNE_AZ_FLAG_CP_STOP) != 0, "the estimate rule stops the run at the checkpoint");
    TEST_CHECK((o.flags & AUTOTUNE_AZ_FLAG_CP_ESTIMATE) != 0 && (o.flags & AUTOTUNE_AZ_FLAG_CP_HEADROOM) == 0 && o.u_cp[2] < 0.85f,
               "the estimate flag alone names the cause: every measured hold duty is below the limit");
}

static void case_small(void)
{
    TEST_SECTION("M1 small_tau30_b50 (2 zones): the bring-up completes on a small kiln");
    m1_out_t o;
    m1_run("small_tau30_b50", NULL, 16 * 3600, &o);
    m1_common(&o, "small_tau30_b50");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE, "DONE (checkpoint stop or the climb), never ABORTED, on a healthy small kiln");
}

static void case_one_zone(void)
{
    TEST_SECTION("M1 size_20min_1z (1 zone): the one-zone size point");
    m1_out_t o;
    m1_run("size_20min_1z", NULL, 16 * 3600, &o);
    m1_common(&o, "size_20min_1z");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE, "DONE on the one-zone point");
}

static void case_aborts(void)
{
    TEST_SECTION("M1 abort paths against the fake executor: guard fault, pause, user abort all end ABORTED with relays off");
    m1_out_t o;
    m1_inject_t inj = {.inject_fault_at = 4000, .inject_pause_at = -1, .abort_at = -1};
    m1_run("big_uncoupled", &inj, 16 * 3600, &o);
    m1_common(&o, "executor fault");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_ABORTED && o.ticks <= 4002, "a fault aborts within one tick of its landing");
    inj = (m1_inject_t){.inject_fault_at = -1, .inject_pause_at = 3000, .abort_at = -1};
    m1_run("big_uncoupled", &inj, 16 * 3600, &o);
    m1_common(&o, "paused");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_ABORTED && o.ticks <= 3002, "a PAUSED run is aborted within one tick");
    inj = (m1_inject_t){.inject_fault_at = -1, .inject_pause_at = -1, .abort_at = 2500};
    m1_run("big_uncoupled", &inj, 16 * 3600, &o);
    m1_common(&o, "user abort");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_ABORTED && o.ticks <= 2502, "a user abort ends the run within one tick");
}

int main(void)
{
    case_big_uncoupled();
    case_big_underpowered_top();
    case_small();
    case_one_zone();
    case_aborts();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
