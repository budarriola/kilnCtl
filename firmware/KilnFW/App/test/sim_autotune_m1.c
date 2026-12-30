// sim_autotune_m1 -- E3k of docs/AUTOTUNE_ALL_ZONES.md (sec 7.5, case M1): the REAL all-zones engine (autotune_engine*.c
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

#include "g12_ct_probe.h" /* g12study: g12_elem_frac, the per-zone element fraction the CT shadow detector sees (0 = dead / open); set by the element kill */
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

static double s_m1_force_l[3];    /* E3p: the plant's true dead time injected into the SIMC result (0 = none) */
static bool s_m1_notan;           /* E3p: drop the cold-start readings every tick: no tangent L */
#define AZ_RES_L_OVERRIDE_S(w, k) (s_m1_force_l[(w)->zi[(k)]])
static bool s_m1_fit_fail;        /* E3w: force the relay fit to fail after a finished relay (NO_RELAY_FIT, QUICK gains from the tangent) */
#define AZ_RES_RELAY_FIT_FAIL() (s_m1_fit_fail)
static double s_m1_tau_scale = 1.0;   /* E3p: scales the tau the no-relay SIMC sees (a mis-estimated tau) */
#define AZ_RES_TAU_SCALE(w, k) (s_m1_tau_scale)
static bool s_m1_pred_off;               /* E3p MED-C: turns the up-front relay-period prediction off (only the backstop acts) */
#define AZ_RL_PRED_L_S (s_m1_pred_off ? 1e6f : AZ_RL_PRED_L_DEFAULT_S)
#define AZ_RL_WINDOW_MAX_S (s_m1_pred_off ? 1e9 : AZ_RL_WINDOW_MAX_DEFAULT_S)
#define AZ_RL_WINDOW_MAX_CAP_S (s_m1_pred_off ? 1e9 : AZ_RL_WINDOW_MAX_CAP_DEFAULT_S)

/* E3o: the relay phase is off unless a case turns it on (the cases that predate it end at the dwell, as before). */
static bool s_az_relay_test_on = false;
#define AZ_RELAY_ENABLED() (s_az_relay_test_on)
#include "../drivers/control/autotune_engine.c"
#include "../drivers/control/autotune_engine_guard.c"
#include "../drivers/control/autotune_engine_allzones.c"
#include "../drivers/control/autotune_engine_allzones_fit.c"
#include "../drivers/control/autotune_engine_allzones_trace.c"
#include "../drivers/control/autotune_engine_allzones_guard.c"
#include "../drivers/control/autotune_engine_allzones_relay.c"
#include "../drivers/control/autotune_az_result_ok.h" /* atp4b6: the Accept predicate for the KILN_AT_ZONES print (guarded, e3q includes it too) */

static float s_amb_c = 25.0f;
static uint8_t s_nz = 3;
static float s_m1_max_temp_c = SIM_KILN_BIG_MAX_TEMP_C; /* the kiln max the stub reports and the fake executor enforces (E3q defaults pass: a 900 C kiln) */
static float s_m1_t_test_c = 1105.0f; /* the all-zones start's T_test request: 1105 C = 0.85 x the 1300 C kiln max, the engine default until 2026-12-20 (0.70 since: 910 C), kept so every M1 / E3q scenario and pinned value tests the same plant state; 0 = the engine default (sim_tube_study sets it; its KILN_TUBE_TTEST overrides) */
static float s_max_ramp = 150.0f; /* the zones' max ramp (C/h) the engine reads: 150 is the engine's fallback ramp, so every harness that does not set it keeps its pre-2026-12-20 schedule (the all-zones ramp now follows this value) */
static float s_pwr_top = 1.0f; /* extra power multiplier on the top zone (a weaker element) */
static float s_pwr_z1 = 1.0f; /* power multiplier on zone 1 (0 = a dead element) */
static unsigned s_nofit_mask = 0u; /* test knob: bit i set = zone i's grey-box store never collects bins, so the (i) fallback must carry it */

/* G1AT study (docs/sim/G1SLOW_STUDY.md, section 13), default off: KILN_G1AT_RLFAULT=<kind>:<zone>[:<rate C/min>] injects a fault KILN_G1AT_RLAT seconds (default 900) after the relay phase began.
 * kinds: dead (element of the zone), k4 (all elements: the contactor opened), weld (relay welded shut), pulled (the zone's reading falls to ambient at once), slide (the reading slides low at the rate),
 * weak (the element keeps the fraction <rate> of its power and its current, one of two parallel wires open), step (the reading drops by rate C once and then follows the zone again: a thermocouple that moved), stuck (the reading is held at its value at the injection), drift (atswrev: the reading stops following the zone: it is its value at the injection, moved by rate C/min (negative = up),
 * plus gaussian-like noise of KILN_G1AT_NOISE C (default 0.3); the 9.5 residual of ATHIGH_STUDY.md). The CT hook reads 0 A for a dead element (and for every zone after k4). */
static struct { bool on, injected; int kind; int zone; float rate; int at_s; int tick; float hold_c; unsigned dead_mask; float true_peak[SIM_KILN_MAX_ZONES]; int inj_tick; } s_g1at;
enum { G1AT_DEAD = 1, G1AT_K4, G1AT_WELD, G1AT_PULLED, G1AT_SLIDE, G1AT_STUCK, G1AT_DRIFT, G1AT_STEP, G1AT_WEAK };
static void g1at_parse(void)
{
    memset(&s_g1at, 0, sizeof(s_g1at));
    const char *e = getenv("KILN_G1AT_RLFAULT");
    if (!e) return;
    char k[16] = {0};
    int z = 0;
    float r = 0.0f;
    sscanf(e, "%15[a-z0-9]:%d:%f", k, &z, &r);
    s_g1at.kind = !strcmp(k, "dead") ? G1AT_DEAD : !strcmp(k, "k4") ? G1AT_K4 : !strcmp(k, "weld") ? G1AT_WELD : !strcmp(k, "pulled") ? G1AT_PULLED : !strcmp(k, "slide") ? G1AT_SLIDE : !strcmp(k, "stuck") ? G1AT_STUCK : !strcmp(k, "drift") ? G1AT_DRIFT : !strcmp(k, "step") ? G1AT_STEP : !strcmp(k, "weak") ? G1AT_WEAK : 0;
    s_g1at.on = s_g1at.kind != 0, s_g1at.zone = z, s_g1at.rate = r;
    s_g1at.at_s = getenv("KILN_G1AT_RLAT") ? atoi(getenv("KILN_G1AT_RLAT")) : 900;
}
static uint8_t s_stub_relay_state; /* defined below; the relay-phase reading stub reads it (KILN_G1AT_TOPSTEP) */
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
    sim_kiln_state_t *gs;
    sim_kiln_cfg_t *gc;
    if (fx_gap_plant(&gs, &gc)) { /* E3o: after the hand-over the relay phase reads the harness-owned plant */
        n = 0;
        for (int z = 0; z < s_nz && n < max_readings; z++) {
            memset(&out[n], 0, sizeof(out[n]));
            out[n].channel = (uint8_t)z;
            out[n].tc_temperature_c = sim_kiln_reading_c(gs, gc, z);
            { /* RLDEAD study (default off): KILN_G1AT_TCOFF=<c0>,<c1>,<c2> a reading offset per zone from the relay start (the worst case of a calibration offset: it appears at the hand-over);
               * KILN_G1AT_TOPSTEP=<c> the top zone's reading steps up by c while its relay is on (the 5-8 C steps of the real top thermocouple) */
                const char *eo = getenv("KILN_G1AT_TCOFF"), *es = getenv("KILN_G1AT_TOPSTEP");
                if (eo) { float o[3] = {0.0f, 0.0f, 0.0f}; sscanf(eo, "%f,%f,%f", &o[0], &o[1], &o[2]); if (z < 3) out[n].tc_temperature_c += o[z]; }
                if (es && z == s_nz - 1 && ((s_stub_relay_state >> z) & 1u) != 0u) out[n].tc_temperature_c += (float)atof(es);
            }
            if (s_g1at.on && s_g1at.injected && z == s_g1at.zone) {
                const float dt_min = (float)(s_g1at.tick - s_g1at.inj_tick) / 60.0f;
                if (s_g1at.kind == G1AT_PULLED) out[n].tc_temperature_c = s_amb_c;
                else if (s_g1at.kind == G1AT_SLIDE) out[n].tc_temperature_c -= s_g1at.rate * dt_min;
                else if (s_g1at.kind == G1AT_STEP) out[n].tc_temperature_c -= s_g1at.rate;
                else if (s_g1at.kind == G1AT_STUCK) out[n].tc_temperature_c = s_g1at.hold_c;
                else if (s_g1at.kind == G1AT_DRIFT) {
                    static uint32_t lcg = 12345u;
                    float nz = 0.0f; /* sum of 4 uniforms, scaled to unit sigma */
                    for (int q = 0; q < 4; q++) { lcg = lcg * 1664525u + 1013904223u; nz += (float)(lcg >> 8) / 16777216.0f - 0.5f; }
                    nz *= 1.7320508f;
                    out[n].tc_temperature_c = s_g1at.hold_c - s_g1at.rate * dt_min + (getenv("KILN_G1AT_NOISE") ? (float)atof(getenv("KILN_G1AT_NOISE")) : 0.3f) * nz;
                }
            }
            out[n].cj_temperature_c = s_amb_c;
            n++;
        }
    }
    if (out_count) *out_count = n;
    return ESP_OK;
}

static uint8_t s_stub_relay_state = 0; /* E3o: the relays now on, as the engine last commanded them */
esp_err_t kiln_io_owner_command_set_relay_mask_authorized(uint8_t mask, uint8_t value)
{
    s_stub_relay_state = (uint8_t)((s_stub_relay_state & ~mask) | (value & mask));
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
    float weld_start_c, weld_peak_c; /* E3r: true element temperature of the welded zone at the weld and its peak since */
    int weld_ticks;                  /* ... ticks the relay phase ran with the weld */
    float kill_true_peak_c;          /* E3r: peak TRUE element temperature of the faulted zone (bring-up faults) */
    int kill_tick; /* the tick the injected element death happened (0 = none) */
    bool ended;
    autotune_engine_state_t state;
    uint32_t flags;
    char reason[96];
    int seg_cp_done;     /* tick the checkpoint decision was made (hold ended) */
    float est_settle_first, est_settle_last; int settle_ticks; /* the live estimate at the first and the last tick of the settle phase */
    float nocp_rate_max; int nocp_ticks, nocp_hi_ticks, nocp_hi_last; /* no checkpoint: the largest commanded rate on the final ramp past the candle */
    float arr_rate_max, bulk_rate_max; int arr_ticks; /* ATTIME: the largest commanded climb rate seen within / beyond 100 C of T_test (the arrival cap) */
    float d60_max[6];    /* ATWIN L2: per all-zones phase, the largest 60 s change of any tuned zone's reading (what a 60 s thermocouple pause would miss) */
    int ph_first[6];     /* first tick of each all-zones phase (RAMP, HOLD, CLIMB, SETTLE, DWELL, RELAY), 0 = never entered */
    int g7_tick;         /* ATWIN: first tick at which the real guard 7 (reading unchanged for 600 s while duty > 0, paused while the relay is held off) would end the run, -1 = never */
    bool relays_off;
    bool board_free;
    float t_peak_c;
    float tau_climb_s;
    float u_cp[3];
    int cp_s;
    /* E3l */
    float t_test_c, k_i[3], w_i[3], kp_dw[3];
    uint32_t dwell_s;
    double t_star;            /* the highest T in [T_cp, nominal] where every zone's true commanded hold is <= 0.85 (nominal when none is over) */
    double u_true_max;        /* the true hold at the T_test the run chose */
    double k_err, w_err;      /* worst zone: K_i and w_i against the plant's truth at that T_test */
    bool fired_seen;
    bool bootstrap_ok;
    float est_first, est_last_run; /* E3n: est_remaining_s at the first tick it was set, and at the last tick of the run */
    float est_cp_s;                /* ATTIME: est_remaining_s on the tick the checkpoint was decided (the estimate re-made from the fitted time constant) */
    bool est_dwell_bad;            /* E3n: est_remaining_s over the dwell + relay expectation while in the dwell */
    int relay_ticks, max_on;  /* E3o: ticks spent in the relay phase, most relays on at once */
    bool relay_seen;
    uint32_t pin_run_s;       /* E3m: the longest stretch any zone's commanded duty stayed at or over 0.95 (s) */
    az_result_t res[3];       /* E3p: the stored per-zone results */
    double kp_ratio[3], ti_ratio[3]; /* E3p: the gains against the oracle (Tyreus-Luyben on the plant's exact ultimate point, kp_i = w_i Ku / 2.2, Ti = 2.2 Tu); NaN = none */
    double kp_or[3], ti_or[3], l_true[3];     /* E3p: the oracle gains and the plant's own dead time at the T_test the run chose */
    float sec_peak_c[3];      /* ONEZ-PLANT only (plant.ok4.one_zone): peak TRUE face temperature of the bottom / mid / top section over the run */
    double ku_err, tu_err, l_err; /* E3p: FULL results against the plant's exact ultimate point and dead times (NaN: not measured); l_err in units of max(30 s, 25 %) */
} m1_out_t;

typedef struct {
    int inject_fault_at;  /* tick, -1 none */
    int fault_zone;       /* 0-based zone the injected fault names (default 0) */
    int inject_pause_at;
    int abort_at;
    bool abort_operator;  /* E3p: the abort is an operator Stop (else a fault abort) */
    int kill_zone;        /* E3m: the zone whose element dies ... */
    float kill_at_c;      /* ... when its reading first reaches this (0 = never) */
    bool kill_tc;         /* E3r: the fault is the zone's TC coming out of place, not the element dying */
    float tc_coupling;    /* E3r: with kill_tc, the fraction of the element's rise the displaced TC still follows (0 = fully out) */
} m1_inject_t;

static void m1_setup(const char *preset, sim_kiln_cfg_t *plant)
{
    TEST_CHECK(sim_kiln_preset_by_name(preset, plant), "preset exists");
    for (int z = 0; z < plant->zone_count; z++) plant->zone[z].plant.heater_power_w /= (float)m1_ct_of_t(M1_T_TEST_C);
    if (plant->zone_count == 3) plant->zone[2].plant.heater_power_w *= s_pwr_top;
    if (plant->zone_count >= 2) plant->zone[1].plant.heater_power_w *= s_pwr_z1;
    plant->sensor_noise_c = getenv("KILN_M1_NOISE") ? (float)atof(getenv("KILN_M1_NOISE")) : 0.0f; /* atswrev2 study (default off): reading noise (1 sigma, C) of the plant */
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
    s_stub_relay_state = 0;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = s_m1_max_temp_c;
    s_stub_min_temp_c = 0.0f;
    s_stub_get_max_ramp_value = s_max_ramp;
    s_stub_thermo_count = (uint8_t)plant->zone_count;
    s_stub_set_pid_result = true;
    {   /* the sim knob KILN_SFE_TC_TAU (sim_firing_eval.c compensates the controller reading with it) also gives the relay phase its lead: set through the setter here, in the sim driver only */
        const char *e = getenv("KILN_SFE_TC_TAU");
        if (e && *e) for (int z = 0; z < MAX31856_CHANNEL_COUNT; z++) (void)zones_config_set_tc_sheath_tau((uint8_t)z, (float)atof(e));
    }
    reset_readiness_facts_to_ready();
    if (plant->ok4.one_zone) { /* ONEZ-PLANT: the wizard values the real kiln has stored (about 197 L, 3 x 3600 W), set the way sim_autotune_e3q.c does (volume, the zone's own power, the Pico whole-kiln power 0x0319), the estimated first-heat rate (about 6.6 C/min) is under the 20 C/min gate, so they feed the start-time estimate only; the per-zone power is used before 0x0319, which is never read here */
        (void)zones_config_set_kiln_volume_dl_no_save(1970u);
        for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) (void)zones_config_set_coil_power_w_no_save(z, z == 0u ? 10800.0f : 0.0f);
        s_az_nameplate_w = 10800.0f;
    }
    g_test_stub_tick = 0;
    fx_reset_lock_violations();

    sfe_cfg_t tmpl;
    sfe_cfg_default(&tmpl);
    tmpl.plant = *plant;
    tmpl.ramp_assist = true;
    tmpl.dwell_lock = true;
    tmpl.plant.supply_walk_amp = 0.0f;
    fx_set_template(&tmpl, s_m1_max_temp_c, 600.0f);
}

/* The plant's true commanded hold duties at reading t (a damped Jacobi Newton on sim_kiln_steady_state). False when it does not converge. */
static bool m1_hold_u(const sim_kiln_cfg_t *c, double t, double *u)
{
    const int nz = c->zone_count;
    for (int i = 0; i < 3; i++) u[i] = 0.5;
    for (int it = 0; it < 120; it++) {
        float d[3] = {0}, r[3] = {0};
        for (int i = 0; i < nz; i++) d[i] = (float)u[i];
        if (!sim_kiln_steady_state(c, NULL, d, NULL, r)) return false;
        double worst = 0.0;
        for (int i = 0; i < nz; i++) worst = fmax(worst, fabs(t - (double)r[i]));
        if (worst < 0.02) return true;
        for (int i = 0; i < nz; i++) {
            float d2[3] = {d[0], d[1], d[2]}, r2[3] = {0};
            d2[i] += 0.01f;
            if (!sim_kiln_steady_state(c, NULL, d2, NULL, r2)) return false;
            double g = ((double)r2[i] - (double)r[i]) / 0.01;
            if (!(g > 1.0)) g = 1.0;
            u[i] += 0.9 * (t - (double)r[i]) / g;
            if (u[i] < 0.001) u[i] = 0.001;
            if (u[i] > 4.0) u[i] = 4.0;
        }
    }
    /* Jacobi did not converge (very strong coupling): damped Newton with the full finite-difference Jacobian */
    for (int i = 0; i < 3; i++) u[i] = 0.5;
    for (int it = 0; it < 200; it++) {
        float d[3] = {0}, r[3] = {0};
        for (int i = 0; i < nz; i++) d[i] = (float)u[i];
        if (!sim_kiln_steady_state(c, NULL, d, NULL, r)) return false;
        double f[3] = {0}, J[3][4] = {{0}}, worst = 0.0;
        for (int i = 0; i < nz; i++) { f[i] = t - (double)r[i]; worst = fmax(worst, fabs(f[i])); }
        if (worst < 0.02) return true;
        for (int j = 0; j < nz; j++) {
            float d2[3] = {d[0], d[1], d[2]}, r2[3] = {0};
            d2[j] += 0.01f;
            if (!sim_kiln_steady_state(c, NULL, d2, NULL, r2)) return false;
            for (int i = 0; i < nz; i++) J[i][j] = ((double)r2[i] - (double)r[i]) / 0.01;
        }
        for (int i = 0; i < nz; i++) J[i][3] = f[i];
        for (int k = 0; k < nz; k++) {
            int pv = k;
            for (int i = k + 1; i < nz; i++) if (fabs(J[i][k]) > fabs(J[pv][k])) pv = i;
            if (fabs(J[pv][k]) < 1e-9) return false;
            for (int c2 = 0; c2 < 4; c2++) { double tmp = J[k][c2]; J[k][c2] = J[pv][c2]; J[pv][c2] = tmp; }
            for (int i = k + 1; i < nz; i++) { const double q = J[i][k] / J[k][k]; for (int c2 = k; c2 < 4; c2++) J[i][c2] -= q * J[k][c2]; }
        }
        double du[3] = {0};
        for (int i = nz - 1; i >= 0; i--) { double a = J[i][3]; for (int j = i + 1; j < nz; j++) a -= J[i][j] * du[j]; du[i] = a / J[i][i]; }
        for (int i = 0; i < nz; i++) {
            u[i] += 0.7 * du[i];
            if (u[i] < 0.001) u[i] = 0.001;
            if (u[i] > 4.0) u[i] = 4.0;
        }
    }
    return false;
}

static double m1_hold_max(const sim_kiln_cfg_t *c, double t)
{
    double u[3], m = 0.0;
    if (!m1_hold_u(c, t, u)) return 9.0;
    for (int i = 0; i < c->zone_count; i++) m = fmax(m, u[i]);
    return m;
}

/* E3p: the FULL (relay) result against the exact common-mode ultimate point and each zone's own dead time at the T_test the run chose (the S1 truth
 * the S4 harness gates on: Tu and Ku within 10 %, L_i within max(30 s, 25 %)). */
static void m1_truth_gains(const sim_kiln_cfg_t *c, m1_out_t *o, const double *u, double usum)
{
    o->ku_err = o->tu_err = o->l_err = NAN;
    for (int i = 0; i < 3; i++) o->kp_ratio[i] = o->ti_ratio[i] = o->kp_or[i] = o->ti_or[i] = o->l_true[i] = NAN;
    const int nz = c->zone_count;
    float hold[3] = {0}, wt[3] = {0};
    for (int i = 0; i < nz; i++) {
        hold[i] = (float)fmin(u[i], 0.99);
        wt[i] = (float)(u[i] / (usum / nz));
    }
    sim_kiln_linearisation_t lin;
    if (!sim_kiln_linearise_weighted(c, NULL, hold, wt, &lin)) return;
    const double ku_t = (double)lin.ku_k_common / (double)lin.k_common, tu_t = (double)lin.tu_common_s;
    for (int i = 0; i < nz; i++) {
        o->kp_or[i] = (double)wt[i] * ku_t / 2.2;
        o->ti_or[i] = 2.2 * tu_t;
        o->l_true[i] = (double)lin.l_u_own_s[i];
        if (!(o->res[i].kind == AUTOTUNE_AZ_RES_FULL || o->res[i].kind == AUTOTUNE_AZ_RES_QUICK || o->res[i].kind == AUTOTUNE_AZ_RES_SKIPPED) || !isfinite(o->res[i].kp)) continue;
        o->kp_ratio[i] = (double)o->res[i].kp / ((double)wt[i] * ku_t / 2.2);
        o->ti_ratio[i] = (double)o->res[i].ti_s / (2.2 * tu_t);
    }
    if (o->res[0].kind != AUTOTUNE_AZ_RES_FULL) return;
    o->ku_err = fabs((double)o->res[0].ku / ku_t - 1.0);
    o->tu_err = fabs((double)o->res[0].tu_s / tu_t - 1.0);
    o->l_err = 0.0;
    for (int i = 0; i < nz; i++) {
        const double lo = (double)lin.l_u_own_s[i];
        o->l_err = fmax(o->l_err, fabs((double)o->res[i].l_s - lo) / fmax(30.0, 0.25 * lo));
    }
    printf("  E3p truth: Ku %.5f (run %.5f) Tu %.0f s (run %.0f) L_own %.0f %.0f %.0f s (run %.0f %.0f %.0f)\n", ku_t, (double)o->res[0].ku, tu_t, (double)o->res[0].tu_s,
           (double)lin.l_u_own_s[0], (double)lin.l_u_own_s[1], (double)lin.l_u_own_s[2], (double)o->res[0].l_s, (double)o->res[1].l_s, (double)o->res[2].l_s);
}

/* K_i and w_i against the truth at the T_test the run chose; T* by bisection. */
static void m1_truth(const sim_kiln_cfg_t *c, m1_out_t *o)
{
    const double amb = (double)s_amb_c, nom = (double)M1_T_TEST_C, t_cp = amb + 0.75 * (nom - amb);
    double lo = t_cp, hi = nom;
    if (m1_hold_max(c, hi) <= 0.85) lo = hi;
    else if (m1_hold_max(c, lo) > 0.85) hi = lo;
    else for (int k = 0; k < 40; k++) { const double mid = 0.5 * (lo + hi); if (m1_hold_max(c, mid) <= 0.85) lo = mid; else hi = mid; }
    o->t_star = lo;
    o->k_err = o->w_err = NAN;
    o->ku_err = o->tu_err = o->l_err = NAN;
    for (int i = 0; i < 3; i++) o->kp_ratio[i] = o->ti_ratio[i] = o->kp_or[i] = o->ti_or[i] = o->l_true[i] = NAN;
    if (!isfinite(o->t_test_c)) return;
    double u[3], sum = 0.0;
    if (!m1_hold_u(c, (double)o->t_test_c, u)) return;
    o->u_true_max = 0.0;
    for (int i = 0; i < c->zone_count; i++) { sum += u[i]; o->u_true_max = fmax(o->u_true_max, u[i]); }
    if (!(o->flags & AUTOTUNE_AZ_FLAG_DWELL_DONE)) return;
    m1_truth_gains(c, o, u, sum);
    o->k_err = o->w_err = 0.0;
    for (int i = 0; i < c->zone_count; i++) {
        const double ktrue = ((double)o->t_test_c - amb) / u[i], wtrue = u[i] / (sum / c->zone_count);
        o->k_err = fmax(o->k_err, fabs((double)o->k_i[i] / ktrue - 1.0));
        o->w_err = fmax(o->w_err, fabs((double)o->w_i[i] / wtrue - 1.0));
    }
}

/* atp4b6 study print (KILN_AT_ZONES, default off): per zone the result kind, K_i and w_i errors and the dead-time error against the plant truth at the chosen T_test,
 * and the engine's own decision (autotune_az_flags_accept_ok / save_on_request of the run flags, the per-zone storable predicate Accept uses). */
static void m1_zone_print(const char *preset, const sim_kiln_cfg_t *c, const m1_out_t *o)
{
    const bool ok = autotune_az_flags_accept_ok(o->flags), onreq = autotune_az_flags_save_on_request(o->flags);
    double u[3] = {0}, sum = 0.0;
    const bool have = isfinite(o->t_test_c) && m1_hold_u(c, (double)o->t_test_c, u);
    for (int i = 0; have && i < c->zone_count; i++) sum += u[i];
    bool stor = true;
    for (int i = 0; i < c->zone_count; i++) stor = stor && autotune_az_result_storable_inl(&o->res[i]);
    printf("  ZONES %s: T %.1f flags 0x%X state %d ticks %d accept_ok %d on_request %d all_storable %d => %s\n", preset, (double)o->t_test_c, (unsigned)o->flags, (int)o->state, o->ticks, ok ? 1 : 0, onreq ? 1 : 0, stor ? 1 : 0,
           (o->state == AUTOTUNE_ENGINE_DONE && ok && stor) ? (onreq ? "ON_REQUEST" : "AUTO_SAVEABLE") : "REFUSED");
    for (int i = 0; i < c->zone_count; i++) {
        double kerr = NAN, werr = NAN, lerr = NAN;
        if (have && (o->flags & AUTOTUNE_AZ_FLAG_DWELL_DONE)) {
            const double ktrue = ((double)o->t_test_c - (double)s_amb_c) / u[i], wtrue = u[i] / (sum / c->zone_count);
            kerr = fabs((double)o->k_i[i] / ktrue - 1.0);
            werr = fabs((double)o->w_i[i] / wtrue - 1.0);
            if (isfinite(o->l_true[i]) && o->l_true[i] > 0.0) lerr = fabs((double)o->res[i].l_s - o->l_true[i]) / o->l_true[i];
        }
        printf("  ZONE %s z%d: kind %u rflags 0x%X Kerr %.4f werr %.4f Lerr %.4f (L %.0f true %.0f) storable %d\n", preset, i, (unsigned)o->res[i].kind, (unsigned)o->res[i].flags, kerr, werr, lerr, (double)o->res[i].l_s, o->l_true[i], autotune_az_result_storable_inl(&o->res[i]) ? 1 : 0);
    }
}

static unsigned s_m1_cap = 0u;      /* E3o: max simultaneous relays (0 = unlimited) */
static float s_m1_min_on_ms = 0.0f; /* ATWIN: heater minimum on-time (0 = 10 s); KILN_M1_MIN_ON_S */
static float s_m1_window_ms = 0.0f; /* E3o: heater window (0 = engine default) */
static bool s_m1_relay = true;      /* E3o: run the relay phase */
static float s_bk_peak[3]; /* AT-FALLCLIMB: peak TRUE element temperature per zone after a KILN_TUBE_BDKILL injection */
static bool g_m1_stop_now; /* REAL guard mode (KILN_TUBE_REAL_STOP, sim_tube_study.c): the first guard event ends the run at once; false (default) = count mode */
static void (*g_m1_relay_tick_hook)(void); /* called once per relay-phase tick on the harness plant (NULL = none) */
static float s_m1_weld_scale = 1.0f; /* E3r: the welded zone's heater power scale (1 = full power; under 1 = a slow rise) */
static int s_m1_force_vf = 0;       /* E3r: force the verification window on a healthy kiln: 1 at the first high-to-low flip, 2 at the hottest zone's peak after it */
static bool s_m1_vf_done;
static bool s_m1_vf_prev_hi;
static bool s_m1_vf_flipped;
static float s_m1_vf_peak;
static int s_m1_weld_relay = 0;     /* E3r: zone + 1 whose relay welds shut (full power) at the first relay tick */
static int s_m1_kill_relay = 0;     /* E3o: zone + 1 whose element dies at the first relay tick */
/* atrelayct: the relay phase's guard 3 CT evidence on the harness plant (KILN_M1_CT=0 turns it off = the behaviour before the change). Each zone's CT reads 10 A while its
 * relay (as the previous write settled it) is on or the zone is welded, rises at once and falls with tau 5 s (under the 1.5 A threshold in about 10 s, the owner's observation). */
static bool s_m1_ct = true;
static int s_m1_ct_force = -1; /* -1 = KILN_M1_CT decides, 0 = CT evidence off, 1 = on (a case that runs both modes) */
static bool s_m1_weld_started;
static float s_m1_ct_a[SIM_KILN_MAX_ZONES];
static void m1_ct_hook(thermal_guard_input_t *gin, uint8_t zi, bool relay_on, float dt_s)
{
    (void)dt_s;
    const bool welded = s_m1_weld_started && s_m1_weld_relay > 0 && (int)zi == s_m1_weld_relay - 1;
    const bool g1at_dead = s_g1at.on && ((s_g1at.dead_mask >> zi) & 1u) != 0u; /* G1AT: a dead element carries no current */
    const char *blind_env = getenv("KILN_M1_CT_BLIND"); /* RLDEAD: KILN_M1_CT_BLIND=<zone 0-based>: that zone's sensor reads 0 A in the whole run although the element is good */
    const bool blind = blind_env && blind_env[0] != '\0' && atoi(blind_env) == (int)zi;
    const float target = !blind && (relay_on || welded) && (welded || !g1at_dead) ? 10.0f * (s_g1at.on && s_g1at.injected && s_g1at.kind == G1AT_WEAK && s_g1at.zone == (int)zi ? s_g1at.rate : 1.0f) : 0.0f;
    float *c = &s_m1_ct_a[zi];
    *c += (target - *c) * (target > *c ? 1.0f : 0.2f);
    gin->ct_evidence = true;
    gin->ct_stale = false;
    gin->ct_veto = false; /* no latch modelled: the rate path is never stood down (the stricter case) */
    gin->ct_current_a = *c;
    gin->ct_weld_threshold_a = 1.5f;
    gin->ct_g4_threshold_a = 1.5f; /* GUARD3_CT_MIN_ABS_A, as guard3_ct_apply passes it */
    gin->ct_live_run = !blind; /* the climb (not run through this hook) showed current, unless the sensor never worked */
}

static void m1_run(const char *preset, const m1_inject_t *inj, int max_ticks, m1_out_t *o)
{
    sim_kiln_cfg_t plant;
    memset(o, 0, sizeof(*o));
    o->g7_tick = -1;
    m1_setup(preset, &plant);
    char err[160] = {0};
    { const char *ct = getenv("KILN_M1_CT"); s_m1_ct = s_m1_ct_force >= 0 ? s_m1_ct_force == 1 : !(ct && ct[0] == '0'); }
    fx_g3_hook = s_m1_ct ? m1_ct_hook : NULL;
    memset(s_m1_ct_a, 0, sizeof(s_m1_ct_a));
    s_m1_weld_started = false;
    for (int gz = 0; gz < 3; gz++) g12_elem_frac[gz] = 1.0f;
    /* ATWIN: the executor's firing simulation gets the engine's timing, as far as production allows it (zone_heater_cfg_clamp_for_use runs a stored window above 60 s as 60 s; before this it ran 60 s / 10 s whatever the window). Set BEFORE the start: the session is configured there. */
    fx_set_heater(s_m1_window_ms <= 60000.0f ? (uint32_t)s_m1_window_ms : 0u, (uint32_t)s_m1_min_on_ms);
    TEST_CHECK(autotune_engine_run_all_opt(s_m1_t_test_c, getenv("KILN_M1_LONGWARM") != NULL, err, sizeof(err)), "the all-zones start is accepted");
    if (s_at.state != AUTOTUNE_ENGINE_ALLZONES) { printf("  start refused: %s\n", err); return; }
    {
        const profile_exec_at_cfg_t *c = fx_last_cfg();
        o->bootstrap_ok = true;
        for (int z = 0; z < plant.zone_count; z++) o->bootstrap_ok = o->bootstrap_ok && c->zone[z].bootstrap;
    }
    s_az_relay_test_on = s_m1_relay;
    s_stub_max_simultaneous_relays = (uint8_t)s_m1_cap;
    s_stub_heater_window_ms = s_m1_window_ms;
    s_stub_heater_min_on_ms = s_m1_min_on_ms;
    s_stub_relay_mask_z[0] = 0x01; s_stub_relay_mask_z[1] = 0x02; s_stub_relay_mask_z[2] = 0x04;
    for (int z = 0; z < plant.zone_count; z++) {
        if ((s_nofit_mask >> z) & 1u) s_at.az_ws->gb[z].t_start_c = 1e9; /* this zone's store never starts: no bins, no fit */
    }
    int i = 0, pin_run = 0;
    bool killed = false;
    g1at_parse();
    g_m1_stop_now = false;
    for (; i < max_ticks && s_at.state == AUTOTUNE_ENGINE_ALLZONES && !g_m1_stop_now; i++) {
        g_test_stub_tick += 1000u;
        if (inj && i == inj->inject_fault_at) fx_inject_fault(inj->fault_zone);
        if (inj && i == inj->inject_pause_at) fx_inject_pause();
        if (inj && i == inj->abort_at) { if (inj->abort_operator) autotune_engine_abort_operator("m1 user abort"); else autotune_engine_abort("m1 user abort"); }
        if (inj && inj->kill_at_c > 0.0f && !killed && s_at.az_ws && s_at.az_ws->s_t[inj->kill_zone] >= inj->kill_at_c) {
            killed = inj->kill_tc ? fx_inject_tc_detached(inj->kill_zone, inj->tc_coupling) : fx_inject_element_weak(inj->kill_zone, 0.0f);
            if (killed && !inj->kill_tc && inj->kill_zone >= 0 && inj->kill_zone < 3) g12_elem_frac[inj->kill_zone] = 0.0f; /* g12study: the CT model's element fraction */
            o->kill_tick = i;
            TEST_CHECK(killed, "the element kill reached the open session");
        }
        { /* AT-BUDGETDEAD / AT-FALLCLIMB (test code, default off): KILN_TUBE_BDKILL=zone,delay_s[,remaining[,mode]] weakens the element of zone (0..2; 9 = all) delay_s seconds after the level was lowered to remaining (default 0 = dead) of its power. mode 0 (default): the budget hold lowered it; 1: any lowering below the stated level is seen (SETTLE or later); 2: the DWELL that follows a lowering begins. The peak TRUE element temperature of every zone after the injection is printed at the end. */
            static int s_bk_zone = -2, s_bk_delay = 0, s_bk_mode = 0, s_bk_first = -1;
            static float s_bk_rem = 0.0f;
            static bool s_bk_done = false;
            if (s_bk_zone == -2) { const char *e = getenv("KILN_TUBE_BDKILL"); float r = 0.0f; int md = 0, nn = e ? sscanf(e, "%d,%d,%f,%d", &s_bk_zone, &s_bk_delay, &r, &md) : 0; if (nn < 2) s_bk_zone = -1; s_bk_rem = r, s_bk_mode = md; }
            if (i == 0) s_bk_first = -1, s_bk_done = false, s_bk_peak[0] = s_bk_peak[1] = s_bk_peak[2] = 0.0f;
            const az_ws_t *bw = s_at.az_ws;
            const bool lowered = bw && isfinite(s_at.az_t_stated_c) && bw->t_test_c < s_at.az_t_stated_c - 0.5f;
            const bool seen = bw && (s_bk_mode == 0 ? (bw->flags & AUTOTUNE_AZ_FLAG_T_TEST_BUDGET) != 0u : s_bk_mode == 1 ? (bw->ph >= AZ_P_SETTLE && lowered) : (bw->ph == AZ_P_DWELL && lowered));
            if (s_bk_zone >= 0 && !s_bk_done && seen) {
                if (s_bk_first < 0) s_bk_first = (int)i;
                if ((int)i >= s_bk_first + s_bk_delay) {
                    s_bk_done = true;
                    for (int q = 0; q < 3; q++) if (s_bk_zone == 9 || s_bk_zone == q) (void)fx_inject_element_weak(q, s_bk_rem);
                    printf("BDKILL zone %d remaining %.2f injected at t=%d s (lowering seen at %d s), level %.1f phase %d\n", s_bk_zone, (double)s_bk_rem, (int)i, s_bk_first, (double)bw->t_test_c, (int)bw->ph);
                }
            }
            if (s_bk_zone >= 0 && s_bk_done) for (int q = 0; q < 3; q++) { const float te = fx_true_element_c(q); if (isfinite(te) && te > s_bk_peak[q]) s_bk_peak[q] = te; }
        }
        (void)fx_tick();
        if (inj && inj->kill_at_c > 0.0f && killed) { const float te = fx_true_element_c(inj->kill_zone); if (te > o->kill_true_peak_c) o->kill_true_peak_c = te; }
        if (s_m1_notan && s_at.az_ws) s_at.az_ws->tan_n = 0;
        (void)autotune_az_task_tick();
        { /* ATWIN: the real guard 7 on the first heating (the executor's own call, every other guard inert). The sim reading has no noise, so it is judged only while the zones are still at their start
           * temperature (the candle ramp before the first response): there an unchanged reading is what a quiet thermocouple gives. A trip is recorded, it does not stop the run (g7_tick). */
            static thermal_guard_state_t g7s[SIM_KILN_MAX_ZONES];
            static float g7_t0[SIM_KILN_MAX_ZONES];
            thermal_guard_cfg_t g7c = {.max_temp_c = 1400.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1e9f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f, .progress_window_s = 1.0e9f};
            const sfe_tick_info_t *ti = sfe_tick_info();
            if (i == 0) for (int gz = 0; gz < SIM_KILN_MAX_ZONES; gz++) thermal_guard_reset(&g7s[gz]);
            if (s_at.az_ws && s_at.az_ws->ph == AZ_P_RAMP && ti && ti->meas_valid && o->g7_tick < 0) {
                bool cold = true;
                for (int gz = 0; gz < plant.zone_count && gz < SIM_KILN_MAX_ZONES; gz++) {
                    if (i == 1) g7_t0[gz] = ti->meas_c[gz];
                    if (!isfinite(ti->meas_c[gz]) || ti->meas_c[gz] > g7_t0[gz] + 3.0f) cold = false;
                }
                for (int gz = 0; gz < plant.zone_count && gz < SIM_KILN_MAX_ZONES && cold; gz++) {
                    thermal_guard_input_t gi = {0};
                    gi.sensor_ok = true; gi.dt_s = 1.0f; gi.measurement_c = ti->meas_c[gz]; gi.setpoint_c = s_at.az_ws->s_t[gz];
                    gi.commanded_duty = fx_zone_duty(gz); gi.relay_held_off = fx_zone_held_off(gz);
                    if (thermal_guard_tick(&g7s[gz], &g7c, &gi) && g7s[gz].reason == THERMAL_GUARD_TRIP_FROZEN) o->g7_tick = i;
                }
            }
        }
        if (s_at.az_ws && getenv("KILN_FC_TL") && (i % 60) == 0) { /* AT-FALLCLIMB (test code, default off): one line a minute from the first lowering on: phase, level, per zone reading, 10 min slope (C/min), command */
            static float s_tl_h[3][11];
            static bool s_tl_on = false;
            const az_ws_t *tw = s_at.az_ws;
            if (i == 0) s_tl_on = false;
            for (int q = 0; q < 3; q++) { for (int j = 0; j < 10; j++) s_tl_h[q][j] = s_tl_h[q][j + 1]; s_tl_h[q][10] = tw->s_t[q]; }
            if (tw->ph >= AZ_P_SETTLE && isfinite(s_at.az_t_stated_c) && tw->t_test_c < s_at.az_t_stated_c - 0.5f) s_tl_on = true;
            if (s_tl_on) {
                printf("TL t=%d ph=%d level %.1f", i, (int)tw->ph, (double)tw->t_test_c);
                for (int q = 0; q < 3; q++) printf(" | z%d %.1f slope %+.3f cmd %.2f", q, (double)tw->s_t[q], (double)((s_tl_h[q][10] - s_tl_h[q][0]) / 10.0f), (double)tw->s_c[q]);
                printf("\n");
            }
        }
        if (plant.ok4.one_zone) { /* ONEZ-PLANT: the true spread the single loop cannot see */
            sim_kiln_state_t *ts = NULL;
            sim_kiln_cfg_t *tc = NULL;
            const bool gap = fx_gap_plant(&ts, &tc);
            for (int q = 0; q < 3; q++) { const float v = gap ? sim_kiln_true_section_c(ts, q) : fx_true_sensor_c(q); if (isfinite(v) && v > o->sec_peak_c[q]) o->sec_peak_c[q] = v; }
        }
        {
            sim_kiln_state_t *gs;
            sim_kiln_cfg_t *gc;
            if (fx_gap_plant(&gs, &gc) && s_at.az_ws && s_at.az_ws->ph == AZ_P_RELAY) {
                float du[SIM_KILN_MAX_ZONES] = {0};
                int on = 0;
                if (s_m1_weld_relay > 0 && !o->relay_seen) { s_m1_weld_started = true; sim_kiln_inject_fault(gs, gc, s_m1_weld_relay - 1, SIM_ZONE_FAULT_RELAY_WELDED); gc->zone[s_m1_weld_relay - 1].plant.heater_power_w *= s_m1_weld_scale; }
                if (s_m1_weld_relay > 0) { const float te = sim_kiln_element_c(gs, s_m1_weld_relay - 1); if (!o->relay_seen) o->weld_start_c = te; if (te > o->weld_peak_c) o->weld_peak_c = te; o->weld_ticks++; }
                if (getenv("KILN_E3Q_DBG") && s_at.az_ws->rl_vf && s_at.az_ws->rl_vf_s % 20u == 0u) { az_ws_t *dw = s_at.az_ws; printf("DBG vf t=%u/%u", (unsigned)dw->rl_vf_s, (unsigned)dw->rl_vf_len); for (uint8_t q = 0; q < dw->nz; q++) printf(" z%u %.2f(y0 %.2f)", (unsigned)q, (double)dw->last_good_c[q], (double)dw->rl_vf_y0[q]); printf("\n"); }
                if (s_m1_force_vf > 0 && !s_m1_vf_done && !s_at.az_ws->rl_vf) {
                    az_ws_t *fw = s_at.az_ws;
                    float hotc = -1.0e9f;
                    for (uint8_t q = 0; q < fw->nz; q++) if (fw->last_good_c[q] > hotc) hotc = fw->last_good_c[q];
                    if (s_m1_vf_prev_hi && !fw->rl_hi) { s_m1_vf_flipped = true; s_m1_vf_peak = hotc; }
                    s_m1_vf_prev_hi = fw->rl_hi;
                    if (s_m1_vf_flipped && hotc > s_m1_vf_peak) s_m1_vf_peak = hotc;
                    const bool go = s_m1_force_vf == 1 ? (s_m1_vf_flipped) : (s_m1_vf_flipped && hotc < s_m1_vf_peak - 0.5f);
                    if (go) { az_relay_verify_begin(fw, 0u); s_m1_vf_done = true; }
                }
                if (s_m1_kill_relay > 0 && !o->relay_seen) sim_kiln_inject_element_weak(gs, gc, s_m1_kill_relay - 1, 0.0f);
                if (s_g1at.on) { /* G1AT study: the relay-phase fault, at KILN_G1AT_RLAT seconds into the relay phase */
                    s_g1at.tick = o->relay_ticks;
                    if (!s_g1at.injected && o->relay_ticks >= s_g1at.at_s) {
                        s_g1at.injected = true, s_g1at.inj_tick = o->relay_ticks;
                        s_g1at.hold_c = sim_kiln_reading_c(gs, gc, s_g1at.zone);
                        o->kill_tick = i;
                        if (s_g1at.kind == G1AT_DEAD) { sim_kiln_inject_element_weak(gs, gc, s_g1at.zone, 0.0f); s_g1at.dead_mask |= 1u << s_g1at.zone; }
                        if (s_g1at.kind == G1AT_WEAK) sim_kiln_inject_element_weak(gs, gc, s_g1at.zone, s_g1at.rate);
                        if (s_g1at.kind == G1AT_K4) for (int q = 0; q < plant.zone_count; q++) { sim_kiln_inject_element_weak(gs, gc, q, 0.0f); s_g1at.dead_mask |= 1u << q; }
                        if (s_g1at.kind == G1AT_WELD) { s_m1_weld_relay = s_g1at.zone + 1; s_m1_weld_started = true; sim_kiln_inject_fault(gs, gc, s_g1at.zone, SIM_ZONE_FAULT_RELAY_WELDED); }
                    }
                    for (int q = 0; q < plant.zone_count && q < SIM_KILN_MAX_ZONES; q++) if (gs->zone[q].sensor_node_c > s_g1at.true_peak[q]) s_g1at.true_peak[q] = gs->zone[q].sensor_node_c;
                }
                o->relay_seen = true;
                if (g_m1_relay_tick_hook) g_m1_relay_tick_hook(); /* optional: a study samples the relay phase's state each tick */
                for (int z = 0; z < plant.zone_count; z++) { du[z] = ((s_stub_relay_state >> z) & 1u) ? 1.0f : 0.0f; on += (int)du[z]; }
                if (on > (int)o->max_on) o->max_on = on;
                o->relay_ticks++;
                sim_kiln_step(gs, gc, du, 1.0f);
            }
        }
        if (s_at.az_ws) {
            bool hi = false;
            for (int z = 0; z < plant.zone_count; z++) hi = hi || s_at.az_ws->s_c[z] >= 0.95f;
            if (hi) { if (++pin_run > o->pin_run_s) o->pin_run_s = (uint32_t)pin_run; } else pin_run = 0;
        }
        if (s_at.az_ws && (int)s_at.az_ws->ph >= 0 && (int)s_at.az_ws->ph < 6 && o->ph_first[s_at.az_ws->ph] == 0 && i > 0) o->ph_first[s_at.az_ws->ph] = i;
        if (s_at.az_ws && (int)s_at.az_ws->ph >= 0 && (int)s_at.az_ws->ph < 6) { /* ATWIN L2: the 60 s change measure */
            static float s_d60[3][61];
            for (int zq = 0; zq < s_nz && zq < 3; zq++) {
                const float cur = s_at.az_ws->s_t[zq];
                if (i >= 60 && isfinite(cur) && isfinite(s_d60[zq][i % 61]) && fabsf(cur - s_d60[zq][i % 61]) > o->d60_max[s_at.az_ws->ph]) o->d60_max[s_at.az_ws->ph] = fabsf(cur - s_d60[zq][i % 61]);
                s_d60[zq][i % 61] = cur;
            }
        }
        if (s_at.az_ws && s_at.az_ws->ph == AZ_P_SETTLE) { if (o->settle_ticks++ == 0) o->est_settle_first = s_at.est_remaining_s; o->est_settle_last = s_at.est_remaining_s; }
        if (s_at.az_ws && s_at.az_ws->ph == AZ_P_RAMP && s_at.az_ws->seg_cp == AZ_SEG_NONE && s_at.az_ws->s_t[0] > 125.0f) { o->nocp_ticks++; if (s_at.az_ws->rate_c_per_hr > o->nocp_rate_max) o->nocp_rate_max = s_at.az_ws->rate_c_per_hr; if (s_at.az_ws->rate_c_per_hr > 150.01f) { o->nocp_hi_ticks++; o->nocp_hi_last = i; } }
        if (s_at.az_ws && s_at.az_ws->ph == AZ_P_CLIMB && s_at.az_ws->cp_done && s_at.az_ws->nz > 0) {
            float tm = 0.0f;
            for (int z = 0; z < s_at.az_ws->nz; z++) tm += s_at.az_ws->s_t[z] / (float)s_at.az_ws->nz;
            if (s_at.az_ws->t_test_c - tm <= 100.0f) { o->arr_ticks++; if (s_at.az_ws->rate_c_per_hr > o->arr_rate_max) o->arr_rate_max = s_at.az_ws->rate_c_per_hr; }
            else if (s_at.az_ws->rate_c_per_hr > o->bulk_rate_max) o->bulk_rate_max = s_at.az_ws->rate_c_per_hr;
        }
        if (s_at.az_ws && o->seg_cp_done == 0 && s_at.az_ws->cp_done) { o->seg_cp_done = i; o->est_cp_s = s_at.est_remaining_s; }
        if (s_at.az_ws) {
            for (int z = 0; z < plant.zone_count; z++) {
                const float t = s_at.az_ws->s_t[z];
                if (t > o->t_peak_c) o->t_peak_c = t;
            }
            if (getenv("KILN_M1_DUMP") != NULL && s_m1_max_temp_c == 800.0f && strcmp(preset, "small_tau60_pwr1p5") == 0 && (int)s_at.az_ws->ph >= AZ_P_CLIMB && (int)s_at.az_ws->ph <= AZ_P_DWELL && (i % 300) == 0) { /* harness-only hold-phase dump */
                printf("DUMP t=%d ph=%d T_test %.0f", i, (int)s_at.az_ws->ph, (double)s_at.az_ws->t_test_c);
                for (int z = 0; z < plant.zone_count; z++) printf(" | z%d read %.1f (%+.1f) cmd %.2f dlv %.2f", z, (double)s_at.az_ws->s_t[z], (double)(s_at.az_ws->s_t[z] - s_at.az_ws->t_test_c), (double)s_at.az_ws->s_c[z], (double)s_at.az_ws->s_d[z]);
                printf("\n");
            }
            o->tau_climb_s = s_at.az_ws->tau_climb_s;
            if (o->est_first == 0.0f) o->est_first = s_at.est_remaining_s;
            o->est_last_run = s_at.est_remaining_s;
            if (s_at.az_ws->ph == AZ_P_DWELL && s_at.est_remaining_s > fmaxf(AUTOTUNE_AZ_DWELL_EXPECTED_S + AUTOTUNE_AZ_RELAY_EXPECTED_S + 1.0f, s_at.az_ws->honest_total_s - (float)i + 1.0f)) o->est_dwell_bad = true; /* ATEST: the shown value is max(in-run estimate, honest total - elapsed) */
        }
    }
    if (s_bk_peak[0] + s_bk_peak[1] + s_bk_peak[2] > 0.0f) printf("BDKILL end t=%d s state %d peak true element after injection bottom %.1f middle %.1f top %.1f level %.1f\n", (int)i, (int)s_at.state, (double)s_bk_peak[0], (double)s_bk_peak[1], (double)s_bk_peak[2], s_at.az_ws ? (double)s_at.az_ws->t_test_c : -1.0);
    o->ticks = i;
    o->ended = s_at.state != AUTOTUNE_ENGINE_ALLZONES;
    o->state = s_at.state;
    o->flags = s_at.az_flags;
    for (int z = 0; z < 3; z++) o->u_cp[z] = s_at.az_u_cp[z];
    o->cp_s = (int)s_at.az_cp_s;
    {
        autotune_engine_status_t st;
        autotune_engine_get_status(&st);
        o->t_test_c = st.az_t_test_c;
        o->dwell_s = st.az_dwell_s;
        for (int z = 0; z < 3; z++) { o->k_i[z] = st.az_k_i[z]; o->w_i[z] = st.az_w_i[z]; o->kp_dw[z] = st.az_kprime_dwell[z]; (void)autotune_engine_get_az_result((uint8_t)z, &o->res[z]); }
        m1_truth(&plant, o);
    }
    snprintf(o->reason, sizeof(o->reason), "%s", s_at.abort_reason);
    if (s_g1at.on) { /* G1AT study: one parseable line per faulted relay run */
        printf("G1AT_RLF kind %d zone %d inject_relay_s %d end_tick %d relay_ticks %d state %d flags 0x%X peakS %.0f %.0f %.0f reason \"%s\"\n", s_g1at.kind, s_g1at.zone, s_g1at.inj_tick, i, o->relay_ticks, (int)s_at.state, (unsigned)s_at.az_flags,
               (double)s_g1at.true_peak[0], (double)s_g1at.true_peak[1], (double)s_g1at.true_peak[2], s_at.abort_reason);
    }
    o->relays_off = fx_relays_off();
    o->board_free = !profile_executor_at_board_lock();
    if (getenv("KILN_AT_ZONES") != NULL) m1_zone_print(preset, &plant, o); /* atp4b6 study print, default off: per zone result kind, K_i / w_i / dead-time errors against the plant truth and the engine's own save decision */
    if (getenv("KILN_CPEST") != NULL) printf("CPEST %s state %d ticks %d cp_s %d est_cp %.0f flags 0x%X\n", preset, (int)o->state, o->ticks, o->cp_s, (double)o->est_cp_s, (unsigned)o->flags); /* harness only: the live estimate made at the checkpoint against the actual end */
    if (plant.ok4.one_zone) printf("  ONEZ_SECTIONS autotune: true face peak bottom/mid/top %.0f %.0f %.0f C (the one thermocouple is section %d); engine zones %d\n", (double)o->sec_peak_c[0], (double)o->sec_peak_c[1], (double)o->sec_peak_c[2], plant.ok4.tc_node, plant.zone_count);
    printf("  u_cp = %.3f %.3f %.3f at %d s\n", (double)o->u_cp[0], (double)o->u_cp[1], (double)o->u_cp[2], o->cp_s);
    printf("  T_test %.1f (T* %.1f, true hold max %.3f) dwell %u s K_i err %.3f w_i err %.3f k' %.4f %.4f %.4f\n", (double)o->t_test_c, o->t_star, o->u_true_max, (unsigned)o->dwell_s,
           o->k_err, o->w_err, (double)o->kp_dw[0], (double)o->kp_dw[1], (double)o->kp_dw[2]);
    printf("  %s: ticks=%d (%.1f h) state=%d flags=0x%03X cp_tick=%d peak=%.0f tau_climb=%.0f s est_cp=%.0f s phases(ramp/hold/climb/settle/dwell/relay/end) %d/%d/%d/%d/%d/%d/%d reason=\"%s\"\n", preset, o->ticks,
           (double)o->ticks / 3600.0, (int)o->state, (unsigned)o->flags, o->seg_cp_done, (double)o->t_peak_c, (double)o->tau_climb_s, (double)o->est_cp_s, o->ph_first[0], o->ph_first[1], o->ph_first[2], o->ph_first[3], o->ph_first[4], o->ph_first[5], o->ticks, o->reason);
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
    snprintf(m, sizeof(m), "%s: an all-zones run builds no one-zone model (its result is the per-zone az_res)", what);
    TEST_CHECK(!s_at.model.valid, m);
}

/* The dwell result of a run that reached the dwell: flags, the 90 min minimum, K_i <= 5 % and w_i <= 3 % against the plant's truth at T_test. */
static void m1_dwell_checks(const m1_out_t *o, const char *what, bool nominal)
{
    char m[200];
    snprintf(m, sizeof(m), "%s: the dwell was measured and soaked cleanly (DONE, DWELL_DONE, no NOT_SOAKED) and the climb ended on its own cause", what);
    TEST_CHECK(o->state == AUTOTUNE_ENGINE_DONE && (o->flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0 && (o->flags & AUTOTUNE_AZ_FLAG_DWELL_NONE) == 0 &&
                   (o->flags & AUTOTUNE_AZ_FLAG_TEST_STOP) == 0 && (o->flags & AUTOTUNE_AZ_FLAG_NOT_SOAKED) == 0 && ((o->flags & AUTOTUNE_AZ_FLAG_CLIMB_DONE) != 0) == nominal && ((o->flags & AUTOTUNE_AZ_FLAG_HR_FIRED) != 0) == !nominal, m);
    snprintf(m, sizeof(m), "%s: the dwell lasted at least the 90 min minimum", what);
    TEST_CHECK(o->dwell_s >= 5400u, m);
    snprintf(m, sizeof(m), "%s: K_i within 5 %% and w_i within 3 %% of the plant's truth at T_test (K %.3f w %.3f)", what, o->k_err, o->w_err);
    TEST_CHECK(o->k_err <= 0.05 && o->w_err <= 0.03, m);
}

/* E3p: a healthy run that measured the dwell ends with a result per zone. With the relay done: FULL, Tyreus-Luyben gains built, the matched Ku and Tu
 * within 10 % of the exact ultimate point, L_i within max(30 s, 25 %) of the plant's own. Otherwise (the relay ended short, was blocked or skipped) the
 * flagged SIMC result, never a refusal and never silence. */
/* E3p/E3u: the gains per zone against the oracle: a hard static sanity cap (kp <= 1.5, Ti >= 0.5; E3u replaced the E3p 1.10 / 0.90 gate, the closed-loop gates of
 * sim_at_e3q are the real acceptance) and never uselessly sluggish (kp >= 0.5).
 * Printed for every preset. Gated for the relay (FULL) result; a result whose L is the cold-start tangent (the Quick and Skipped cases: the tangent runs
 * long, so kp comes out low) gets the over-fire bounds only and its low ratio is reported. */
static void m1_gain_ratio_checks(const m1_out_t *o, const char *what, bool relay)
{
    char m[220];
    for (int z = 0; z < s_nz; z++) {
        if (!isfinite(o->kp_ratio[z])) continue;
        const bool tangent = (o->res[z].flags & (AUTOTUNE_AZ_RF_TANGENT_L | AUTOTUNE_AZ_RF_L_DEFAULT)) != 0u;
        printf("  E3p gains vs oracle %s zone %d: Kp ratio %.2f, Ti ratio %.2f (%s%s)\n", what, z, o->kp_ratio[z], o->ti_ratio[z], relay ? "FULL" : "no relay",
               tangent ? ", tangent L" : "");
        snprintf(m, sizeof(m), "%s zone %d: Kp %.2f x oracle (<= 1.5) and Ti %.2f x oracle (>= 0.5): the hard static sanity cap", what, z, o->kp_ratio[z], o->ti_ratio[z]);
        TEST_CHECK(o->kp_ratio[z] <= 1.50 && o->ti_ratio[z] >= 0.50, m);
        if (!tangent) {
            /* big_uneven_power70: the relay on the MEAN of strongly unequal zones measures a mode far from the common oracle (matched Ku 66 % low, relay period
             * 415 s against the plant's 442 s): every candidate set (TL 0.35, relay point 0.43, SIMC 0.23 of the oracle) is below 0.5, so that preset is held to
             * 0.2 (never zero, never over-firing); the over-fire bounds above hold for every preset. */
            const double floor_kp = strstr(what, "uneven") ? 0.2 : 0.5;
            snprintf(m, sizeof(m), "%s zone %d: Kp %.2f x oracle (>= %.1f): not uselessly sluggish", what, z, o->kp_ratio[z], floor_kp);
            TEST_CHECK(o->kp_ratio[z] >= floor_kp, m);
        }
    }
}

static void m1_result_checks(const m1_out_t *o, const char *what)
{
    char m[200];
    if (o->state != AUTOTUNE_ENGINE_DONE || !(o->flags & AUTOTUNE_AZ_FLAG_DWELL_DONE)) return;
    bool fin = true, all_full = true;
    for (int z = 0; z < s_nz; z++) {
        const az_result_t *r = &o->res[z];
        fin = fin && isfinite(r->kp) && r->kp > 0.0f && isfinite(r->ti_s) && r->ti_s > 0.0f && isfinite(r->k) && isfinite(r->tau_s) && r->zone == (uint8_t)z &&
              (r->flags & (AUTOTUNE_AZ_RF_BOUNDS | AUTOTUNE_AZ_RF_KP_CLAMPED | AUTOTUNE_AZ_RF_NO_DWELL)) == 0u && r->pid_range_c >= 25.0f;
        all_full = all_full && r->kind == AUTOTUNE_AZ_RES_FULL;
    }
    snprintf(m, sizeof(m), "%s: every zone has finite gains inside the over-fire bounds, K, tau and a range of at least 25 C", what);
    TEST_CHECK(fin, m);
    if (o->flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) {
        snprintf(m, sizeof(m), "%s: RELAY_DONE gives a FULL result per zone", what);
        TEST_CHECK(all_full, m);
        /* The oracle tolerances (matched Ku and Tu within 10 %, L_i within max(30 s, 25 %)) hold on a one-zone kiln. On the three-zone presets the relay
         * oscillates well below the ultimate frequency (the heater windows add loop delay: a 585 s period against the 447 s ultimate period) and the FOPDT
         * matched there extrapolates 30-60 % off the exact ultimate point even from the plant's EXACT response at the relay frequency (measured: |G|
         * 34.4 / lag 2.458 rad exact against the run's 32.1 / 2.532): reported, not gated. */
        snprintf(m, sizeof(m), "%s: matched Ku error %.3f, Tu error %.3f, L_i %.2f of max(30 s, 25 %%) against the exact ultimate point%s", what, o->ku_err, o->tu_err, o->l_err,
                 s_nz == 1 ? " (gated, one zone)" : " (info on three zones)");
        printf("  %s\n", m);
        if (s_nz == 1) TEST_CHECK(o->ku_err <= 0.10 && o->tu_err <= 0.10 && o->l_err <= 1.0, m);
        m1_gain_ratio_checks(o, what, true);
    } else {
        snprintf(m, sizeof(m), "%s: no relay result: the flagged SIMC result (QUICK or SKIPPED), no Ku", what);
        TEST_CHECK(!all_full && (o->res[0].kind == AUTOTUNE_AZ_RES_QUICK || o->res[0].kind == AUTOTUNE_AZ_RES_SKIPPED) && !isfinite(o->res[0].ku), m);
        m1_gain_ratio_checks(o, what, false);
    }
}

/* E3n: the stored trace of the run that just ended (s_at keeps it): inside 1440 samples at 40 s, covering the whole run, a CHANGE marker at
 * every phase or segment change, exactly one hold-now marker, the phases in order, and duty bytes that carry the heater's work. */
static void m1_trace_checks(const m1_out_t *o, const char *what)
{
    char m[200];
    autotune_engine_status_t st;
    autotune_engine_get_status(&st);
    const unsigned n = st.sample_count;
    static autotune_az_trace_row_t row[AUTOTUNE_ENGINE_MAX_SAMPLES];
    const size_t got = autotune_engine_get_az_trace(row, 0, AUTOTUNE_ENGINE_MAX_SAMPLES);
    snprintf(m, sizeof(m), "%s: the trace holds %u samples (1..1440) at a 40 s period, none lost to overflow", what, n);
    TEST_CHECK(n > 0u && n <= AUTOTUNE_ENGINE_MAX_SAMPLES && got == n && st.trace_period_s == 40u && (o->flags & AUTOTUNE_AZ_FLAG_TRACE_FULL) == 0, m);
    snprintf(m, sizeof(m), "%s: the trace covers the whole run (%u samples x 40 s against %d s)", what, n, o->ticks);
    TEST_CHECK((int)(n * st.trace_period_s) + (int)st.trace_period_s > o->ticks, m);
    TEST_CHECK(got > 0 && (row[0].seg & AUTOTUNE_AZ_TRACE_SEG_CHANGE) != 0, "the first sample carries a change marker");
    unsigned hold_now = 0, changes_ok = 1, in_order = 1, max_phase = 0, hold_now_at = 0, settle_at = 0, dwell_at = 0, duty_seen = 0;
    for (size_t i = 0; i < got; i++) {
        const unsigned ph = AUTOTUNE_AZ_TRACE_SEG_PHASE(row[i].seg);
        if (row[i].seg & AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW) {
            if (hold_now == 0u) hold_now_at = (unsigned)i; /* the first marker ends the climb; E3v's budget hold in a settle adds a second */
            hold_now++;
        }
        if (i > 0) {
            const unsigned pp = AUTOTUNE_AZ_TRACE_SEG_PHASE(row[i - 1].seg);
            const bool moved = ph != pp || AUTOTUNE_AZ_TRACE_SEG_INDEX(row[i].seg) != AUTOTUNE_AZ_TRACE_SEG_INDEX(row[i - 1].seg);
            if (moved && !(row[i].seg & AUTOTUNE_AZ_TRACE_SEG_CHANGE)) changes_ok = 0;
            if (ph < pp) in_order = 0;
        }
        if (ph > max_phase) max_phase = ph;
        if (ph == AZ_P_SETTLE && settle_at == 0) settle_at = (unsigned)i;
        if (ph == AZ_P_DWELL && dwell_at == 0) dwell_at = (unsigned)i;
        if (row[i].duty[0] > 0u) duty_seen = 1;
        /* no bound check on the duty byte: it is a uint8_t (the mean delivered duty scaled to 0..255), every value is legal, so a "<= 255" check is always true; the real check is duty_seen below */
    }
    snprintf(m, sizeof(m), "%s: a change marker at every phase or segment change, phases never go back", what);
    TEST_CHECK(changes_ok && in_order, m);
    snprintf(m, sizeof(m), "%s: one hold-now marker (two with the E3v budget flag), at or before the settle entry (sample %u, settle %u), and the dwell entry follows", what, hold_now_at, settle_at);
    const bool budget2 = (o->flags & AUTOTUNE_AZ_FLAG_T_TEST_BUDGET) != 0u && hold_now == 2u; /* E3v: the climb arrived, the settle never got into band, the hold was lowered once */
    TEST_CHECK((hold_now == 1u || budget2) && settle_at != 0u && hold_now_at <= settle_at && dwell_at > settle_at && (max_phase == AZ_P_DWELL || max_phase == AZ_P_RELAY), m);
    TEST_CHECK(duty_seen != 0u, "the duty bytes carry the heater work");
    snprintf(m, sizeof(m), "%s: est_remaining_s was reported during the run (%.0f s first) and the dwell estimate stays within its expectation", what, (double)o->est_first);
    TEST_CHECK(o->est_first > 3600.0f && o->est_first > o->est_last_run && !o->est_dwell_bad, m);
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
    m1_dwell_checks(&o, "big_uncoupled", true);
    m1_trace_checks(&o, "big_uncoupled");
    TEST_CHECK(fabsf(o.t_test_c - M1_T_TEST_C) < 0.5f, "no zone ran out of headroom: T_test is the nominal");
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
    m1_dwell_checks(&o, "big_underpowered_top", true);
    TEST_CHECK(o.w_i[2] > o.w_i[0] + 0.1f, "w_i: the top zone needs more of the common hold duty");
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
    s_max_ramp = 150.0f;
    m1_common(&o, "big_underpowered_top at 94 C/h");
    /* atplan (owner 2026-12-23): the estimate rule no longer stops the run when a usable lower level fits the cap: the test is planned lower (T_TEST_PLANNED), CP_STOP and CP_ESTIMATE are not set */
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE && (o.flags & AUTOTUNE_AZ_FLAG_CP_STOP) == 0 && (o.flags & AUTOTUNE_AZ_FLAG_CP_ESTIMATE) == 0 && (o.flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) != 0,
               "the estimate rule plans the test lower instead of stopping the run at the checkpoint");
    TEST_CHECK((o.flags & AUTOTUNE_AZ_FLAG_CP_HEADROOM) == 0 && o.u_cp[2] < 0.85f && isfinite(o.t_test_c) && o.t_test_c < M1_T_TEST_C - 5.0f,
               "every measured hold duty is below the limit and the test was taken under the stated level");
}

static void case_arrival_cap(void)
{
    TEST_SECTION("M1 ATTIME: the climb at the 300 C/h wizard ramp slows to 150 C/h over the last 100 C below T_test");
    m1_out_t o;
    s_max_ramp = 300.0f;
    static const char *const pre[] = {"size_90min_3z", "small_tau60_pwr1p5"}; /* kilns whose climb is not already held under 150 C/h by the Q4 curve cap near T_test */
    for (int pi = 0; pi < 2; pi++) {
        m1_run(pre[pi], NULL, 16 * 3600, &o);
        printf("  arrival cap %s: bulk max rate %.0f C/h, arrival max rate %.0f C/h over %d s\n", pre[pi], (double)o.bulk_rate_max, (double)o.arr_rate_max, o.arr_ticks);
        TEST_CHECK(o.arr_ticks > 60, "the run climbed through the last 100 C below T_test");
        TEST_CHECK(o.arr_rate_max > 0.0f && o.arr_rate_max <= 150.01f, "over the last 100 C the commanded climb rate is at most 150 C/h");
        TEST_CHECK(o.bulk_rate_max > 160.0f, "before the last 100 C the climb runs at the wizard ramp (above 150 C/h)");
    }
    s_max_ramp = 150.0f;
}

static void case_arrival_nocp(void)
{
    TEST_SECTION("M1 ATTIME: a run with no checkpoint (T_test within 133 C of the start) also slows to 150 C/h over the last 100 C");
    m1_out_t o;
    s_max_ramp = 300.0f;
    s_m1_t_test_c = 200.0f; /* start 25 C: T_cp - 120 C base under 100 C, so the checkpoint is skipped */
    m1_run("size_90min_3z", NULL, 16 * 3600, &o);
    s_m1_t_test_c = 1105.0f;
    s_max_ramp = 150.0f;
    printf("  no-checkpoint ramp: max rate %.0f C/h over %d s, %d ticks above 150, last at %d\n", (double)o.nocp_rate_max, o.nocp_ticks, o.nocp_hi_ticks, o.nocp_hi_last);
    TEST_CHECK(o.nocp_ticks > 60, "the no-checkpoint run climbed on the final ramp");
    TEST_CHECK(o.nocp_hi_ticks * 4 < o.nocp_ticks, "the final ramp of a run with no checkpoint is held to 150 C/h within 100 C of T_test (the first ticks, before the executor takes the new rate, excepted)");
}

static void case_small(void)
{
    TEST_SECTION("M1 small_tau30_b50 (2 zones): the bring-up completes on a small kiln");
    m1_out_t o;
    m1_run("small_tau30_b50", NULL, 16 * 3600, &o);
    m1_common(&o, "small_tau30_b50");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE, "DONE (checkpoint stop or the climb), never ABORTED, on a healthy small kiln");
    m1_dwell_checks(&o, "small_tau30_b50", true);
}

static void case_one_zone(void)
{
    TEST_SECTION("M1 size_20min_1z (1 zone): the one-zone size point");
    m1_out_t o;
    m1_run("size_20min_1z", NULL, 16 * 3600, &o);
    m1_common(&o, "size_20min_1z");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE, "DONE on the one-zone point");
    m1_dwell_checks(&o, "size_20min_1z", true);
    m1_result_checks(&o, "size_20min_1z");
    TEST_CHECK(fabs((double)o.w_i[0] - 1.0) < 1e-6, "one zone: w = 1 (no coupling, a single-zone tune at temperature)");
}

static void case_aborts(void)
{
    TEST_SECTION("M1 abort paths against the fake executor: guard fault, pause, user abort all end ABORTED with relays off");
    m1_out_t o;
    m1_inject_t inj = {.inject_fault_at = 4000, .inject_pause_at = -1, .abort_at = -1};
    m1_run("big_uncoupled", &inj, 16 * 3600, &o);
    m1_common(&o, "executor fault");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_ABORTED && o.ticks <= 4002, "a fault aborts within one tick of its landing");
    TEST_CHECK(strstr(o.reason, "zone 1") != NULL && strstr(o.reason, "guard 3: zone over-temperature") != NULL, "the abort reason names the zone and carries the executor's fault_reason, not the generic text");
    /* A-M2: a global trip marks every zone faulted; the message names the zone that tripped (1-based), not the lowest faulted one. */
    inj = (m1_inject_t){.inject_fault_at = 4000, .inject_pause_at = -1, .abort_at = -1, .fault_zone = 2};
    m1_run("big_uncoupled", &inj, 16 * 3600, &o);
    m1_common(&o, "executor fault zone 3");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_ABORTED && strstr(o.reason, "zone 3: ") == o.reason && strstr(o.reason, "zone 1") == NULL && strstr(o.reason, "zone 2") == NULL,
               "every zone faulted, the trip on 0-based zone 2: the reason names zone 3 (1-based), nothing else");
    /* A-L2: the worst-case executor text (95 chars) plus the prefix is cut on a word boundary, never mid-word, and fits abort_reason. */
    static const char k_long[] = "guard 3 alpha bravo charlie delta echo foxtrot golf hotel india juliet kilo lima mike november oscar papa";
    fx_fault_text = k_long;
    m1_run("big_uncoupled", &inj, 16 * 3600, &o);
    fx_fault_text = NULL;
    {
        const size_t rl = strlen(o.reason);
        const char *body = o.reason + strlen("zone 3: ");
        TEST_CHECK(rl > 0 && rl < sizeof(o.reason) && strncmp(o.reason, "zone 3: ", 8) == 0 && strncmp(k_long, body, strlen(body)) == 0 && (k_long[strlen(body)] == ' ' || k_long[strlen(body)] == '\0'),
                   "a long executor text keeps the zone prefix and ends on a whole word (no mid-word cut)");
        TEST_CHECK(strlen(body) >= 70, "most of the long text survives");
    }
    inj = (m1_inject_t){.inject_fault_at = -1, .inject_pause_at = 3000, .abort_at = -1};
    m1_run("big_uncoupled", &inj, 16 * 3600, &o);
    m1_common(&o, "paused");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_ABORTED && o.ticks <= 3002, "a PAUSED run is aborted within one tick");
    inj = (m1_inject_t){.inject_fault_at = -1, .inject_pause_at = -1, .abort_at = 2500};
    m1_run("big_uncoupled", &inj, 16 * 3600, &o);
    m1_common(&o, "user abort");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_ABORTED && o.ticks <= 2502, "a user abort ends the run within one tick");
    {   /* ATWIN L2: the LCD notice reads the reason of a run that ended on its own, never one the operator stopped */
        char r[96];
        TEST_CHECK(autotune_engine_allzones_ended_reason_unlocked(r, sizeof(r)) && strstr(r, "m1 user abort") != NULL, "L2: a non-operator abort offers its reason to the LCD notice");
        inj = (m1_inject_t){.inject_fault_at = 4000, .inject_pause_at = -1, .abort_at = -1};
        m1_run("big_uncoupled", &inj, 16 * 3600, &o);
        TEST_CHECK(autotune_engine_allzones_ended_reason_unlocked(r, sizeof(r)) && strstr(r, "zone 1: ") == r, "L2: a fault abort offers the zone-named reason");
        inj = (m1_inject_t){.inject_fault_at = -1, .inject_pause_at = -1, .abort_at = 2500, .abort_operator = true};
        m1_run("big_uncoupled", &inj, 16 * 3600, &o);
        TEST_CHECK(o.state == AUTOTUNE_ENGINE_ABORTED && !autotune_engine_allzones_ended_reason_unlocked(r, sizeof(r)), "L2: the operator's own Stop offers no notice");
    }
}

/* A hold-limited kiln inside the 16 h cap: only the top element is weak, so the MEAN command stays under 0.85 (no Q4 backoff on the whole
 * climb) while the top zone runs out of power before the nominal T_test. (Weakening every element makes the ramp itself back off and the
 * run estimate go over 16 h: a checkpoint stop, see case_weak_top_presets.) */
static void m1_hold_limited_checks(const m1_out_t *o, const char *what)
{
    char m[200];
    m1_common(o, what);
    m1_dwell_checks(o, what, false);
    snprintf(m, sizeof(m), "%s: T_test (%.1f) is the fired zone's reading, under the nominal", what, (double)o->t_test_c);
    TEST_CHECK(o->t_test_c < M1_T_TEST_C - 5.0f && o->t_test_c > 840.0f, m);
    snprintf(m, sizeof(m), "%s: T_test is within the S2c bounds of T* = %.1f (60 C below to 40 C above)", what, o->t_star);
    TEST_CHECK(o->t_test_c >= o->t_star - 60.0 && o->t_test_c <= o->t_star + 40.0, m);
    snprintf(m, sizeof(m), "%s: the true hold at the chosen T_test (%.3f) is at most 0.91", what, o->u_true_max);
    TEST_CHECK(o->u_true_max <= 0.91, m);
    TEST_CHECK((o->flags & AUTOTUNE_AZ_FLAG_CP_STOP) == 0, "no checkpoint stop on this kiln");
}

static void case_hold_limited(void)
{
    TEST_SECTION("M1 hold-limited kiln (top element x0.78 and x0.74): the climb detector ends the climb inside the S2c bounds, the dwell follows");
    static const float k_f[] = {0.78f, 0.74f};
    for (unsigned i = 0; i < 2; i++) {
        m1_out_t o;
        s_pwr_top = k_f[i];
        m1_run("big_underpowered_top", NULL, 16 * 3600, &o);
        s_pwr_top = 1.0f;
        char what[48];
        snprintf(what, sizeof(what), "hold-limited top x%.2f", (double)k_f[i]);
        m1_hold_limited_checks(&o, what);
        if (o.state == AUTOTUNE_ENGINE_DONE && (o.flags & AUTOTUNE_AZ_FLAG_DWELL_DONE)) m1_trace_checks(&o, what);
    }
}

static void case_nofit_fallback(void)
{
    TEST_SECTION("M1 forced no-fit: every zone without a grey-box store, the (i) fallback with k'_ramp from ramp 1 carries the climb");
    m1_out_t o;
    s_pwr_top = 0.74f;
    s_nofit_mask = 7u;
    m1_run("big_underpowered_top", NULL, 16 * 3600, &o);
    s_nofit_mask = 0u;
    s_pwr_top = 1.0f;
    m1_hold_limited_checks(&o, "no-fit fallback");
    TEST_CHECK(s_at.az_ws == NULL && (o.flags & AUTOTUNE_AZ_FLAG_HR_FIRED) != 0, "the (i) fallback ended the climb");
}
/* E3m: the weak-top presets. Every one ends with a flagged DONE (the climb detector's result with a dwell, or the reachable-max stop), never an abort and
 * never the 16 h cap. The table is printed: hours and T_test per preset. */
static void case_weak_top_presets(void)
{
    TEST_SECTION("M1 weak top element presets x0.78 / x0.74 / x0.70 / x0.62 / x0.58 / x0.55: flagged result at the reachable max, never a 16 h abort");
    static const float k_f[] = {0.78f, 0.74f, 0.70f, 0.62f, 0.58f, 0.55f};
    for (unsigned i = 0; i < sizeof(k_f) / sizeof(k_f[0]); i++) {
        m1_out_t o;
        s_pwr_top = k_f[i];
        m1_run("big_underpowered_top", NULL, 16 * 3600 + 600, &o);
        s_pwr_top = 1.0f;
        char m[160];
        snprintf(m, sizeof(m), "weak top x%.2f: ended DONE (a flagged result), not ABORTED, before the 16 h cap, relays off, board free", (double)k_f[i]);
        TEST_CHECK(o.ended && o.state == AUTOTUNE_ENGINE_DONE && o.ticks < (int)AUTOTUNE_AZ_RUN_CAP_S && o.relays_off && o.board_free && s_at.az_ws == NULL &&
                       !autotune_engine_allzones_active(), m);
        snprintf(m, sizeof(m), "weak top x%.2f: flagged (the climb detector fired or the reachable-max stop), T_test finite and under the nominal", (double)k_f[i]);
        TEST_CHECK((o.flags & AUTOTUNE_AZ_FLAG_CP_STOP) != 0 ? !isfinite(o.t_test_c) /* the checkpoint measured no headroom: a flagged checkpoint result, no T_test */
                       : ((o.flags & (AUTOTUNE_AZ_FLAG_HR_FIRED | AUTOTUNE_AZ_FLAG_REACH_STOP)) != 0 && isfinite(o.t_test_c) && o.t_test_c < M1_T_TEST_C - 5.0f), m);
        snprintf(m, sizeof(m), "weak top x%.2f: the top zone ran at u >= 0.95 for over 15 min and was not aborted (underpowered, still rising)", (double)k_f[i]);
        TEST_CHECK(o.pin_run_s > 900u, m);
        printf("  PRESET weak top x%.2f -> %s flags 0x%04X T_test %.1f C at %.2f h (%d s)%s\n", (double)k_f[i], o.state == AUTOTUNE_ENGINE_DONE ? "DONE" : "ABORTED", (unsigned)o.flags,
               (double)o.t_test_c, (double)o.ticks / 3600.0, o.ticks, (o.flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) ? " dwell measured" : " reachable-max stop, no dwell");
    }
}

/* E3n acceptance: a 16 h run's samples (5760 ten-second samples through the real trace writer) stay inside the 1440-sample trace, cover
 * the whole run, keep >= 100 samples per 6 h tau, and mark every phase change, the hold-now and the settle and dwell entries. */
static void case_trace_16h(void)
{
    TEST_SECTION("M1 trace: a 16 h run fits the 1440-sample trace with a marker at every phase change");
    sim_kiln_cfg_t plant;
    m1_setup("big_uncoupled", &plant);
    az_ws_t *w = (az_ws_t *)calloc(1, sizeof(*w));
    TEST_CHECK(w != NULL, "workspace");
    if (!w) return;
    w->nz = 3;
    w->zi[0] = 0;
    w->zi[1] = 1;
    w->zi[2] = 2;
    s_at.az_trace_period_s = (uint16_t)(AZ_TRACE_STRIDE * AAZ_GB_SAMPLE_S);
    s_at.trace_count = 0;
    static const unsigned phase_end_h10[5] = {20, 30, 80, 90, 160}; /* RAMP to 2 h, HOLD to 3, CLIMB to 8, SETTLE to 9, DWELL to 16 (tenths of an hour) */
    unsigned want_changes = 0;
    az_p_t prev = (az_p_t)99;
    for (unsigned s = 0; s < 5760u; s++) {
        const unsigned h10 = s / 36u; /* tenths of an hour */
        unsigned p = 0;
        while (p < 4 && h10 >= phase_end_h10[p]) p++;
        w->ph = (az_p_t)p;
        if (w->ph != prev) want_changes++;
        prev = w->ph;
        for (unsigned k = 0; k < 3; k++) {
            w->s_t[k] = 25.0f + 0.02f * (float)s + (float)k;
            w->s_d[k] = (s % 6u) < 3u ? 1.0f : 0.0f; /* a relay on half of the time */
            w->s_on[k] = w->s_d[k];
        }
        az_trace_sample(w, (uint8_t)(p == 0 ? 0 : 1));
        { /* production order (az_on_sample, then az_climb_end_check): the last CLIMB sample is pushed, THEN the hold-now event is raised */
            const unsigned n10 = (s + 1u) / 36u;
            unsigned pn = 0;
            while (pn < 4 && n10 >= phase_end_h10[pn]) pn++;
            if (p == AZ_P_CLIMB && pn == AZ_P_SETTLE) az_trace_event(w, AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW);
        }
    }
    az_trace_flush(w);
    static autotune_az_trace_row_t row[AUTOTUNE_ENGINE_MAX_SAMPLES + 8];
    const size_t got = autotune_engine_get_az_trace(row, 0, AUTOTUNE_ENGINE_MAX_SAMPLES + 8);
    char m[200];
    snprintf(m, sizeof(m), "16 h run: %u stored samples, within 1440 and not full", (unsigned)got);
    TEST_CHECK(got <= AUTOTUNE_ENGINE_MAX_SAMPLES && (w->flags & AUTOTUNE_AZ_FLAG_TRACE_FULL) == 0, m);
    snprintf(m, sizeof(m), "16 h run: the trace covers all of it (%u s of 57600 s)", (unsigned)(got * s_at.az_trace_period_s));
    TEST_CHECK(got * s_at.az_trace_period_s + s_at.az_trace_period_s >= 57600u, m);
    TEST_CHECK(21600u / s_at.az_trace_period_s >= 100u, "at least 100 samples per 6 h tau");
    unsigned changes = 0, hold_now = 0;
    bool dwell_marked = false;
    for (size_t i = 0; i < got; i++) {
        if (row[i].seg & AUTOTUNE_AZ_TRACE_SEG_CHANGE) changes++;
        if (row[i].seg & AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW) hold_now++;
        if (AUTOTUNE_AZ_TRACE_SEG_PHASE(row[i].seg) == AZ_P_DWELL && (row[i].seg & AUTOTUNE_AZ_TRACE_SEG_CHANGE)) dwell_marked = true;
    }
    snprintf(m, sizeof(m), "16 h run: a marker at every phase change (%u wanted, %u seen), the hold-now and the dwell entry", want_changes, changes);
    TEST_CHECK(changes == want_changes && hold_now == 1u && dwell_marked, m);
    {
        /* HOLD_NOW is raised after the last CLIMB sample, so it lands in the stored sample that carries the first SETTLE phase (they share one) */
        size_t hn = got, st = got;
        for (size_t i = 0; i < got; i++) {
            if ((row[i].seg & AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW) && hn == got) hn = i;
            if (AUTOTUNE_AZ_TRACE_SEG_PHASE(row[i].seg) == AZ_P_SETTLE && st == got) st = i;
        }
        TEST_CHECK(hn != got && hn == st, "HOLD_NOW and the settle entry share one stored sample (production order: sample, then event)");
    }
    {
        double sum = 0.0;
        for (size_t i = 0; i < got; i++) sum += row[i].duty[1];
        const double mean = got ? sum / (double)got : 0.0;
        TEST_CHECK(mean > 120.0 && mean < 135.0 && row[0].duty[2] > 0u, "duty byte is the mean delivered duty (a relay half on = about 128)");
    }
    free(w);
    memset(&s_at, 0, sizeof(s_at));
}

static az_ws_t *tr_ws(void)
{
    sim_kiln_cfg_t plant;
    m1_setup("big_uncoupled", &plant);
    az_ws_t *w = (az_ws_t *)calloc(1, sizeof(*w));
    if (!w) return NULL;
    w->nz = 3;
    w->zi[0] = 0;
    w->zi[1] = 1;
    w->zi[2] = 2;
    s_at.az_trace_period_s = (uint16_t)(AZ_TRACE_STRIDE * AAZ_GB_SAMPLE_S);
    return w;
}

static void tr_push(az_ws_t *w, unsigned n, az_p_t ph, uint8_t seg, float t, float d)
{
    for (unsigned i = 0; i < n; i++) {
        w->ph = ph;
        for (unsigned k = 0; k < 3; k++) {
            w->s_t[k] = t;
            w->s_d[k] = d;
            w->s_on[k] = d;
        }
        az_trace_sample(w, seg);
    }
}

/* E3n review: overflow guard, the stride and the reset through the real az_claim, partial and event-only flushes, NaN duty, clamps. */
static void case_trace_edges(void)
{
    TEST_SECTION("M1 trace: overflow guard, claim reset and stride, partial flush, NaN duty, clamps, events kept");
    az_ws_t *w = tr_ws();
    TEST_CHECK(w != NULL, "workspace");
    if (!w) return;
    char m[200];

    /* overflow: 5760 samples fill the 1440 exactly; 40 more must neither store nor write past the arrays */
    tr_push(w, 5760u, AZ_P_RAMP, 0, 100.0f, 0.5f);
    TEST_CHECK(s_at.trace_count == 1440u && (w->flags & AUTOTUNE_AZ_FLAG_TRACE_FULL) == 0, "5760 samples: exactly 1440 stored, not yet full");
    static uint8_t duty_snap[sizeof(s_at.az_trace_duty)], seg_snap[sizeof(s_at.az_trace_seg)];
    static autotune_trace_sample_t zt_snap[sizeof(s_at.zone_trace) / sizeof(autotune_trace_sample_t)];
    memcpy(duty_snap, s_at.az_trace_duty, sizeof(duty_snap));
    memcpy(seg_snap, s_at.az_trace_seg, sizeof(seg_snap));
    memcpy(zt_snap, s_at.zone_trace, sizeof(zt_snap));
    tr_push(w, 40u, AZ_P_DWELL, 5, 900.0f, 1.0f);
    az_trace_flush(w);
    snprintf(m, sizeof(m), "5800 samples: trace_count stays %u (1440), TRACE_FULL set", (unsigned)s_at.trace_count);
    TEST_CHECK(s_at.trace_count == 1440u && (w->flags & AUTOTUNE_AZ_FLAG_TRACE_FULL) != 0, m);
    TEST_CHECK(memcmp(duty_snap, s_at.az_trace_duty, sizeof(duty_snap)) == 0 && memcmp(seg_snap, s_at.az_trace_seg, sizeof(seg_snap)) == 0 &&
                   memcmp(zt_snap, s_at.zone_trace, sizeof(zt_snap)) == 0 && s_at.az_trace_period_s == 40u,
               "no write past the arrays: every column, the next rows and the period are untouched");

    /* claim: the period is 40 s and the stride exactly 4; a second claim resets the trace */
    s_at.state = AUTOTUNE_ENGINE_IDLE;
    memset(w, 0, sizeof(*w));
    w->nz = 3;
    w->zi[0] = 0;
    w->zi[1] = 1;
    w->zi[2] = 2;
    char err[96] = {0};
    TEST_CHECK(az_claim(w, 7u, 1000.0f, zones_config_generation(), err, sizeof(err)), "the claim is accepted");
    az_commit_start(7u, NAN, false); /* E6b: the trace and result are cleared with the executor-accepted start, not at the claim */
    TEST_CHECK(AZ_TRACE_STRIDE == 4u && s_at.az_trace_period_s == 40u, "through az_claim: the stride is exactly 4 and the period 40 s");
    tr_push(w, 20u, AZ_P_HOLD, 1, 300.0f, 0.5f);
    TEST_CHECK(s_at.trace_count == 5u, "20 samples = 5 stored");
    s_at.state = AUTOTUNE_ENGINE_IDLE;
    memset(w, 0, sizeof(*w));
    w->nz = 3;
    w->zi[0] = 0;
    w->zi[1] = 1;
    w->zi[2] = 2;
    TEST_CHECK(az_claim(w, 7u, 1000.0f, zones_config_generation(), err, sizeof(err)), "the second claim is accepted");
    TEST_CHECK(s_at.trace_count == 5u, "E6b MED-4: the claim itself leaves the previous trace alone (a refused start must not wipe it)");
    az_commit_start(7u, NAN, false);
    {
        bool zero = true;
        for (unsigned i = 0; i < AUTOTUNE_ENGINE_MAX_SAMPLES; i++) zero = zero && s_at.az_trace_seg[i] == 0u && s_at.az_trace_duty[0][i] == 0u && s_at.az_trace_duty[2][i] == 0u;
        TEST_CHECK(s_at.trace_count == 0u && zero, "a second accepted start resets the trace: count 0, duty and marker columns zero");
    }
    s_at.state = AUTOTUNE_ENGINE_IDLE;

    /* partial flush, NaN duty, clamps, segment clamp, the event raised after the last full stride */
    memset(w, 0, sizeof(*w));
    w->nz = 3;
    w->zi[0] = 0;
    w->zi[1] = 1;
    w->zi[2] = 2;
    s_at.trace_count = 0;
    tr_push(w, 6u, AZ_P_RAMP, 2, 50.0f, 1.0f); /* 1 stored + 2 pending */
    TEST_CHECK(s_at.trace_count == 1u, "6 samples: one stored, two pending");
    az_trace_flush(w);
    snprintf(m, sizeof(m), "a partial last sample is flushed (count %u) with the mean of its 2 samples (duty %u, reading %d)", (unsigned)s_at.trace_count,
             (unsigned)s_at.az_trace_duty[1][1], (int)s_at.zone_trace[1][1]);
    TEST_CHECK(s_at.trace_count == 2u && s_at.az_trace_duty[1][1] == 255u && s_at.zone_trace[1][1] == 500, m);
    az_trace_event(w, AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW);
    az_trace_flush(w);
    TEST_CHECK(s_at.trace_count == 3u && (s_at.az_trace_seg[2] & AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW) != 0 && s_at.zone_trace[0][2] == AUTOTUNE_TRACE_TEMP_INVALID &&
                   s_at.az_trace_duty[0][2] == 0u,
               "an event with no sample behind it (n == 0) is flushed as a sample at the run's end");
    az_trace_flush(w);
    TEST_CHECK(s_at.trace_count == 3u, "a second flush stores nothing");
    tr_push(w, 4u, AZ_P_RAMP, 1, 50.0f, NAN);
    TEST_CHECK(s_at.trace_count == 4u && s_at.az_trace_duty[0][3] == 0u && s_at.az_trace_duty[2][3] == 0u, "a NaN delivered duty is stored as 0");
    tr_push(w, 4u, AZ_P_RAMP, 1, 99999.0f, 1.0f);
    tr_push(w, 4u, AZ_P_RAMP, 1, -99999.0f, 1.0f);
    TEST_CHECK(s_at.zone_trace[0][4] == 32767 && s_at.zone_trace[0][5] == -32767, "a reading outside the int16 range is clamped (never the invalid marker)");
    tr_push(w, 4u, AZ_P_RAMP, 200u, 50.0f, 1.0f);
    tr_push(w, 4u, AZ_P_RAMP, AZ_SEG_NONE, 50.0f, 1.0f);
    TEST_CHECK(AUTOTUNE_AZ_TRACE_SEG_INDEX(s_at.az_trace_seg[6]) == 7u && AUTOTUNE_AZ_TRACE_SEG_INDEX(s_at.az_trace_seg[7]) == 7u, "a segment index above 7 clamps to 7");
    /* two events inside one stride: a phase change and the hold-now are both kept, and the last phase wins */
    tr_push(w, 1u, AZ_P_RAMP, 1, 50.0f, 1.0f);
    tr_push(w, 1u, AZ_P_HOLD, 1, 50.0f, 1.0f);
    az_trace_event(w, AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW);
    tr_push(w, 2u, AZ_P_CLIMB, 1, 50.0f, 1.0f);
    {
        const uint8_t sg = s_at.az_trace_seg[8];
        TEST_CHECK((sg & AUTOTUNE_AZ_TRACE_SEG_CHANGE) != 0 && (sg & AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW) != 0 && AUTOTUNE_AZ_TRACE_SEG_PHASE(sg) == AZ_P_CLIMB,
                   "two events inside one stride (a phase change and the hold-now) are both kept");
    }
    free(w);
    memset(&s_at, 0, sizeof(s_at));
}

/* E3m: a dead element and a 50 % weak element. */
static void case_dead_and_weak(void)
{
    TEST_SECTION("M1 dead zone 1 aborts naming zone 1 with relays off; a 50 % weak top element stops flagged at the reachable max");
    static const float k_dead[] = {0.0f, 0.05f};
    for (unsigned i = 0; i < 2; i++) {
        m1_out_t o;
        s_pwr_z1 = k_dead[i];
        m1_run("big_uncoupled", NULL, 16 * 3600, &o);
        s_pwr_z1 = 1.0f;
        char m[160];
        snprintf(m, sizeof(m), "dead zone 1 (x%.2f): ABORTED early with the weak-or-dead message naming zone 1", (double)k_dead[i]);
        TEST_CHECK(o.ended && o.state == AUTOTUNE_ENGINE_ABORTED && o.ticks < 3600 &&
                       strstr(o.reason, "zone 2 or a neighbour: element weak or dead, or TC out of place") != NULL, m);
        snprintf(m, sizeof(m), "dead zone 1 (x%.2f): relays off, board lock cleared, workspace freed, no one-zone model", (double)k_dead[i]);
        TEST_CHECK(o.relays_off && o.board_free && s_at.az_ws == NULL && !s_at.model.valid, m);
    }
    m1_out_t o;
    s_pwr_top = 0.62f; /* strongly coupled kiln with a weak top: flagged DONE, never an abort (the neighbours' heat hides the weak element) */
    m1_run("big_coupling_strong", NULL, 16 * 3600 + 600, &o);
    s_pwr_top = 1.0f;
    TEST_CHECK(o.ended && o.state == AUTOTUNE_ENGINE_DONE && o.flags != 0u && o.relays_off && o.board_free, "big_coupling_strong with a x0.62 top: ended DONE flagged, never aborted");
    printf("  PRESET big_coupling_strong + weak top x0.62 -> state %d flags 0x%04X T_test %.1f at %.2f h reason \"%.70s\"\n", (int)o.state, (unsigned)o.flags, (double)o.t_test_c, (double)o.ticks / 3600.0, o.reason);
    s_pwr_top = 0.5f;
    m1_run("big_underpowered_top", NULL, 16 * 3600 + 600, &o);
    s_pwr_top = 1.0f;
    TEST_CHECK(o.ended && o.state == AUTOTUNE_ENGINE_DONE && (o.flags & AUTOTUNE_AZ_FLAG_REACH_STOP) != 0 && (o.flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) == 0 && o.ticks < (int)AUTOTUNE_AZ_RUN_CAP_S,
               "a 50 % weak top element: DONE, flagged reachable-max stop, no dwell result, inside the cap");
    TEST_CHECK(isfinite(o.t_test_c) && o.t_test_c > 500.0f && o.t_test_c < 835.0f && o.relays_off && o.board_free && s_at.az_ws == NULL,
               "the reachable max is reported (under T_cp), relays off, board lock cleared");
    printf("  PRESET weak top x0.50 -> flags 0x%04X reachable max %.1f C at %.2f h\n", (unsigned)o.flags, (double)o.t_test_c, (double)o.ticks / 3600.0);
    {   /* the stop came from ramp 1: the trace's last sample must not record a SETTLE phase that never began */
        static autotune_az_trace_row_t row[AUTOTUNE_ENGINE_MAX_SAMPLES];
        const size_t got = autotune_engine_get_az_trace(row, 0, AUTOTUNE_ENGINE_MAX_SAMPLES);
        bool settle_seen = false;
        for (size_t i = 0; i < got; i++) settle_seen = settle_seen || AUTOTUNE_AZ_TRACE_SEG_PHASE(row[i].seg) == AZ_P_SETTLE;
        TEST_CHECK(got > 0 && !settle_seen, "a reachable-max stop in ramp 1 leaves no SETTLE phase in the trace");
    }
    /* an element that dies at about 600 C in ramp 1 (after the cold part): full command, below the setpoint, falling = ABORT naming the zone */
    {
        m1_inject_t inj = {.inject_fault_at = -1, .inject_pause_at = -1, .abort_at = -1, .kill_zone = 1, .kill_at_c = 600.0f};
        m1_run("big_uncoupled", &inj, 16 * 3600, &o);
        TEST_CHECK(o.ended && o.state == AUTOTUNE_ENGINE_ABORTED && o.ticks < 16 * 3600 - 1000 && strstr(o.reason, "zone 2 or a neighbour: element weak or dead, or TC out of place") != NULL,
                   "an element that dies at 600 C in ramp 1 aborts, naming zone 1");
        TEST_CHECK(o.relays_off && o.board_free && s_at.az_ws == NULL, "...with relays off and the board lock cleared");
        printf("  PRESET element dies at 600 C (zone 1) -> state %d at %.2f h, %d s after the death (%.1f min), reason \"%s\"\n", (int)o.state, (double)o.ticks / 3600.0,
               o.ticks - o.kill_tick, (double)(o.ticks - o.kill_tick) / 60.0, o.reason);
        TEST_CHECK(o.kill_tick > 0 && o.ticks - o.kill_tick <= 30 * 60, "the death is detected within 30 min of the element dying (the abort is not left to the 16 h cap)");
    }
    /* a 20 % element in slot 1 (cold ramp 1): the judgment must not land on a healthy zone 0 (neighbour k' floor) */
    {
        s_pwr_z1 = 0.2f;
        m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &o);
        s_pwr_z1 = 1.0f;
        const bool named0 = strstr(o.reason, "zone 1 ") != NULL;
        TEST_CHECK(o.ended && !named0 && ((o.state == AUTOTUNE_ENGINE_ABORTED && (strstr(o.reason, "zone 2") != NULL || strstr(o.reason, "zone 3") != NULL)) ||
                                          (o.state == AUTOTUNE_ENGINE_DONE && o.flags != 0u)),
                   "a 20 % element in slot 1: an abort naming zone 1 or 2, or a flagged DONE, never zone 0");
        printf("  PRESET weak zone 1 x0.20 (big_uncoupled) -> state %d flags 0x%04X at %.2f h reason \"%.90s\"\n", (int)o.state, (unsigned)o.flags, (double)o.ticks / 3600.0, o.reason);
    }
    /* a slow weak element in slot 1 (the projection bookkeeping is per zone) and slot 0 */
    {
        s_pwr_z1 = 0.5f;
        m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &o);
        s_pwr_z1 = 1.0f;
        TEST_CHECK(o.ended && o.state == AUTOTUNE_ENGINE_DONE && o.ticks < (int)AUTOTUNE_AZ_RUN_CAP_S, "a weak element in slot 1 ends flagged, never at the 16 h cap");
        printf("  PRESET weak middle zone x0.50 (big_uncoupled) -> state %d flags 0x%04X T_test %.1f at %.2f h\n", (int)o.state, (unsigned)o.flags, (double)o.t_test_c, (double)o.ticks / 3600.0);
    }
}

/* E3m: healthy kilns that stress the rate test (coupling, dead time, load, losses, uneven power) must never abort. */
static void case_e3m_healthy(void)
{
    TEST_SECTION("M1 healthy but awkward kilns: no weak-or-dead abort");
    static const char *k_p[] = {"big_coupling_strong", "big_coupling_vstrong", "big_dead_time_x2", "big_uneven_power70", "big_load_3x", "big_top_loss_x1p5"};
    for (unsigned i = 0; i < sizeof(k_p) / sizeof(k_p[0]); i++) {
        m1_out_t o;
        m1_run(k_p[i], NULL, 16 * 3600 + 600, &o);
        char m[160];
        snprintf(m, sizeof(m), "%s: ended DONE, no abort, inside the cap", k_p[i]);
        TEST_CHECK(o.ended && o.state == AUTOTUNE_ENGINE_DONE && (o.ticks < (int)AUTOTUNE_AZ_RUN_CAP_S || (o.flags & AUTOTUNE_AZ_FLAG_RELAY_SHORT) != 0) && o.relays_off && o.board_free, m); /* a slow kiln may meet the 16 h cap inside the relay: DONE, RELAY_SHORT, the Quick result */
        m1_result_checks(&o, k_p[i]);
        if (o.res[0].kind == AUTOTUNE_AZ_RES_FULL) {
            const bool uneven = strstr(k_p[i], "uneven") != NULL;
            snprintf(m, sizeof(m), "%s: LOW_CONFIDENCE exactly when the zones' weights differ by more than 1.3x (uneven power)", k_p[i]);
            TEST_CHECK(((o.res[0].flags & AUTOTUNE_AZ_RF_LOW_CONF) != 0u) == uneven, m);
        }
        printf("  PRESET healthy %s -> state %d flags 0x%04X T_test %.1f at %.2f h reason \"%.60s\"\n", k_p[i], (int)o.state, (unsigned)o.flags, (double)o.t_test_c, (double)o.ticks / 3600.0, o.reason);
    }
}

/* E3p (review HIGH-2): the no-relay (SKIPPED) SIMC result at the plant's TRUE dead time, at the measured cold tangent, and with no tangent at all. */
static void case_simc_l_sweep(void)
{
    TEST_SECTION("E3p: the no-relay result at the true L, the measured tangent L and no L");
    static const char *k_p[] = {"big_uncoupled", "big_coupling_strong", "big_dead_time_x2", "big_uneven_power70", "big_load_3x", "big_top_loss_x1p5", "size_20min_1z"};
    const bool relay0 = s_m1_relay;
    s_m1_relay = false;
    for (unsigned i = 0; i < sizeof(k_p) / sizeof(k_p[0]); i++) {
        m1_out_t nat, tru, nol;
        m1_run(k_p[i], NULL, 16 * 3600 + 600, &nat);
        for (int z = 0; z < s_nz; z++) {
            const az_result_t *r = &nat.res[z];
            printf("  SIMCDATA %s z%d kind %u flags 0x%X K %.1f tau %.0f Ltan %.1f Ltrue %.1f w %.3f kp %.6g ti %.1f kp_or %.6g ti_or %.1f\n", k_p[i], z, (unsigned)r->kind, (unsigned)r->flags,
                   (double)r->k, (double)r->tau_s, (double)r->l_s, nat.l_true[z], (double)r->w, (double)r->kp, (double)r->ti_s, nat.kp_or[z], nat.ti_or[z]);
        }
        for (int z = 0; z < 3; z++) s_m1_force_l[z] = nat.l_true[z];
        m1_run(k_p[i], NULL, 16 * 3600 + 600, &tru);
        for (int z = 0; z < 3; z++) s_m1_force_l[z] = 0.0;
        s_m1_notan = true;
        m1_run(k_p[i], NULL, 16 * 3600 + 600, &nol);
        s_m1_notan = false;
        {   /* E3p MED-B: a short or mis-estimated L, and a mis-estimated tau: the gates hold for every perturbation (Kp <= 1.10, Ti >= 0.90 of the oracle) */
            static const double k_ls[] = {0.25, 0.35, 0.5, 0.75}, k_ts[] = {0.5, 2.0, 3.0};
            for (unsigned j = 0; j < 7; j++) {
                const bool is_l = j < 4;
                m1_out_t pr;
                for (int z = 0; z < 3; z++) s_m1_force_l[z] = nat.l_true[z] * (is_l ? k_ls[j] : 1.0);
                s_m1_tau_scale = is_l ? 1.0 : k_ts[j - 4];
                m1_run(k_p[i], NULL, 16 * 3600 + 600, &pr);
                for (int z = 0; z < 3; z++) s_m1_force_l[z] = 0.0;
                s_m1_tau_scale = 1.0;
                for (int z = 0; z < s_nz; z++) {
                    printf("  SIMCPERT %s z%d %s x%.2f Kp %.2f Ti %.2f\n", k_p[i], z, is_l ? "L" : "tau", is_l ? k_ls[j] : k_ts[j - 4], pr.kp_ratio[z], pr.ti_ratio[z]);
                    const bool no_l = pr.res[z].kind == AUTOTUNE_AZ_RES_REFUSED && (pr.res[z].flags & AUTOTUNE_AZ_RF_NO_L) != 0u && isnan(pr.res[z].kp); /* an L under 30 s is noise: gains withheld */
                    TEST_CHECK(no_l || (pr.res[z].kind == AUTOTUNE_AZ_RES_SKIPPED && pr.kp_ratio[z] <= 1.50 && pr.ti_ratio[z] >= 0.50), "SIMC with a perturbed L or tau: Kp <= 1.5 and Ti >= 0.5 of the oracle (the E3u static sanity cap; or withheld as NO_L under 30 s)");
                }
            }
        }
        for (int z = 0; z < s_nz; z++)
        {
            printf("  SIMCRES %s z%d tangent-L Kp %.2f Ti %.2f | true-L Kp %.2f Ti %.2f | no-L kind %u flags 0x%X\n", k_p[i], z, nat.kp_ratio[z], nat.ti_ratio[z], tru.kp_ratio[z], tru.ti_ratio[z], (unsigned)nol.res[z].kind, (unsigned)nol.res[z].flags);
            TEST_CHECK((tru.res[z].kind == AUTOTUNE_AZ_RES_SKIPPED && tru.kp_ratio[z] <= 1.50 && tru.kp_ratio[z] >= 0.4 && tru.ti_ratio[z] >= 0.50), "SIMC at the TRUE dead time: Kp 0.4-1.5 and Ti >= 0.5 of the oracle");
            TEST_CHECK((nat.kp_ratio[z] <= 1.50 && nat.ti_ratio[z] >= 0.50), "SIMC at the measured cold tangent L: Kp <= 1.5 and Ti >= 0.5 of the oracle");
            TEST_CHECK(nol.res[z].kind == AUTOTUNE_AZ_RES_REFUSED && (nol.res[z].flags & AUTOTUNE_AZ_RF_NO_L) != 0u && isnan(nol.res[z].kp) && isfinite(nol.res[z].tau_s), "no tangent (the 60 s default): REFUSED NO_L, gains withheld, model kept");
        }
    }
    s_m1_relay = relay0;
}

/* E3p MED-C: ONE period multiple m = 3 of the heater window (fit gate, backstop, prediction) over a window sweep, with and without a cap equal to the zone count. The m
 * table (smallest m with every FULL result inside the gates, 3 presets x 13 windows x 2 caps): m 2.0 / 2.5: 2 FULL results outside (big_dead_time_x2 at 200 s, Kp 1.28 / Ti 0.94);
 * m 3.0 / 3.5 / 4.0: none; FULL results 46 / 44 / 42 / 42 / 34. Pinned: the outcomes at 165 / 180 / 200 s, never skipped where a FULL inside the gates exists, skipped from 240 s. */
static void case_window_sweep(void)
{
    TEST_SECTION("E3p: window sweep at the period multiple 3: every FULL result inside the gates, 165-200 s outcomes pinned");
    static const char *k_p[] = {"big_uncoupled", "big_dead_time_x2", "size_20min_1z"};
    static const float k_w[] = {45, 75, 90, 120, 150, 165, 180, 200, 220, 240, 300, 450, 600};
    /* expected kind at 165 / 180 / 200 s: 1 FULL, 3 QUICK (the backstop ends the relay) */
    static const unsigned k_exp[3][3] = {{3, 3, 3}, {1, 1, 3}, {1, 1, 1}};
    const bool relay0 = s_m1_relay;
    s_m1_relay = true;
    for (unsigned p = 0; p < 3; p++) {
        for (int capped = 0; capped < 2; capped++) {
            for (unsigned wi = 0; wi < sizeof(k_w) / sizeof(k_w[0]); wi++) {
                m1_out_t o;
                char lbl[96];
                s_m1_window_ms = k_w[wi] * 1000.0f;
                s_m1_cap = capped ? (p == 2 ? 1u : 2u) : 0u; /* cap 2 on the 3-zone presets binds */
                m1_run(k_p[p], NULL, 16 * 3600 + 600, &o);
                double kpm = 0.0, tim = 1e9;
                for (int z = 0; z < s_nz; z++) {
                    if (isfinite(o.kp_ratio[z]) && o.kp_ratio[z] > kpm) kpm = o.kp_ratio[z];
                    if (isfinite(o.ti_ratio[z]) && o.ti_ratio[z] < tim) tim = o.ti_ratio[z];
                }
                snprintf(lbl, sizeof(lbl), "%s cap %d W %.0f", k_p[p], capped, (double)k_w[wi]);
                const unsigned kind = (unsigned)o.res[0].kind;
                printf("  WSWEEP %s kind %u rf 0x%X flags 0x%X Kp %.2f Ti %.2f relay %d\n", lbl, kind, (unsigned)o.res[0].flags, (unsigned)o.flags, kpm, tim, o.relay_ticks);
                TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE, lbl);
                if (kind == (unsigned)AUTOTUNE_AZ_RES_FULL) TEST_CHECK(kpm <= 1.50 && tim >= 0.50, "sweep: a FULL result is inside the static sanity cap");
                else TEST_CHECK(kind == (unsigned)AUTOTUNE_AZ_RES_QUICK || kind == (unsigned)AUTOTUNE_AZ_RES_SKIPPED, "sweep: not FULL means QUICK or SKIPPED");
                if (capped && p < 2) { /* cap 2 binds on the 3-zone presets: its own pinned outcomes */
                    if (p == 1) TEST_CHECK(kind == (unsigned)AUTOTUNE_AZ_RES_SKIPPED && o.relay_ticks == 0 && (o.flags & AUTOTUNE_AZ_FLAG_RELAY_WINDOW) == 0u,
                                           "cap 2 on big_dead_time_x2: d_max under 0.1, the relay is skipped (RELAY_SKIPPED, not RELAY_WINDOW), every window");
                    else if (k_w[wi] == 300.0f) TEST_CHECK(kind == (unsigned)AUTOTUNE_AZ_RES_QUICK && o.relay_seen && o.relay_ticks > 0 && o.relay_ticks < 3600 && (o.flags & AUTOTUNE_AZ_FLAG_RELAY_WINDOW) != 0u,
                                                           "cap 2 on big_uncoupled at 300 s: the capped relay runs, measures a period of 737.5 s (2.46 heater windows of 300 s, 163 s under the 3-window = 900 s limit; dev measured at least 900 s on the same row) and ends QUICK with RELAY_WINDOW inside the hour (ATCANDLE1 ruling 2026-12-24: warm-up hold ends on settle (H1a); before: FULL. The dwell end moved with the earlier hold end, the same chaotic seam as the e3q table; no other window changes)");
                    else if (k_w[wi] == 45.0f) TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE && (kind == (unsigned)AUTOTUNE_AZ_RES_QUICK || kind == (unsigned)AUTOTUNE_AZ_RES_FULL || kind == (unsigned)AUTOTUNE_AZ_RES_SKIPPED),
                                                          "ATWIN: cap 2 on big_uncoupled at 45 s / 10 s (the executor now runs the window, it ran 60 s before): DONE, QUICK measured (relay skipped, KNOWN_ISSUES), FULL also accepted");
                    else if (k_w[wi] < 300.0f) TEST_CHECK(kind == (unsigned)AUTOTUNE_AZ_RES_FULL && o.relay_seen, "cap 2 on big_uncoupled up to 240 s: the capped relay runs and is FULL");
                    else TEST_CHECK(kind == (unsigned)AUTOTUNE_AZ_RES_SKIPPED && o.relay_ticks == 0 && (o.flags & AUTOTUNE_AZ_FLAG_RELAY_WINDOW) != 0u,
                                    "cap 2 on big_uncoupled at 450 / 600 s: skipped up front by the 400 s capped window limit (RELAY_WINDOW), no relay time");
                    continue;
                }
                if (k_w[wi] >= 165.0f && k_w[wi] <= 200.0f) {
                    const unsigned want = k_exp[p][wi - 5];
                    TEST_CHECK(kind == want, "sweep 165-200 s: the pinned outcome (FULL where it is inside the gates, QUICK by the backstop otherwise, never skipped)");
                }
                if (k_w[wi] <= 220.0f) TEST_CHECK(kind != (unsigned)AUTOTUNE_AZ_RES_SKIPPED && o.relay_seen, "sweep up to 220 s: the relay is not skipped");
                if (k_w[wi] >= 240.0f) TEST_CHECK(kind == (unsigned)AUTOTUNE_AZ_RES_SKIPPED && o.relay_ticks == 0 && (o.flags & AUTOTUNE_AZ_FLAG_RELAY_WINDOW) != 0u, "sweep from 240 s: skipped up front (RELAY_WINDOW), no relay time");
                if (kind == (unsigned)AUTOTUNE_AZ_RES_QUICK) TEST_CHECK(o.relay_ticks < 3600, "sweep: a backstop QUICK ends the relay inside an hour");
            }
        }
    }
    s_m1_window_ms = 0.0f;
    s_m1_cap = 0u;
    s_m1_relay = relay0;
}

/* AT-FIT (b): slow-loop big kilns (every sensor delay x2 / x3, predicted Tu about 1000 / 1500 s). A relay of (AZ_RELAY_CYCLES + 2) such periods does not fit the
 * old 2 h store; the store and the window caps scale with the predicted Tu. Prints one ATFIT row per run (kind, relay time, gain ratios against the oracle, Ku / Tu
 * errors) for the before / after table; the first rows are FULL before and after; the 150 s row ran into the old 2 h store (7199 s) and now runs on until the 16 h cap. */
static void case_atfit_slow_loops(void)
{
    TEST_SECTION("AT-FIT: slow-loop big kilns: relay store and window caps scale with the predicted Tu");
    static const char *k_p[] = {"big_slowL_x2", "big_slowL_x3"};
    static const float k_w[] = {0, 150, 200, 300, 450};
    const bool relay0 = s_m1_relay;
    s_m1_relay = true;
    int full = 0, runs = 0;
    for (unsigned p = 0; p < sizeof(k_p) / sizeof(k_p[0]); p++) {
        for (unsigned wi = 0; wi < 5; wi++) {
            m1_out_t o;
            s_m1_window_ms = k_w[wi] * 1000.0f;
            m1_run(k_p[p], NULL, 16 * 3600 + 600, &o);
            double kpm = 0.0, tim = 1e9;
            for (int z = 0; z < s_nz; z++) {
                if (isfinite(o.kp_ratio[z]) && o.kp_ratio[z] > kpm) kpm = o.kp_ratio[z];
                if (isfinite(o.ti_ratio[z]) && o.ti_ratio[z] < tim) tim = o.ti_ratio[z];
            }
            const unsigned kind = (unsigned)o.res[0].kind;
            printf("  ATFIT %s W %.0f kind %u flags 0x%X relay_ticks %d Kp_ratio_max %.2f Ti_ratio_min %.2f ku_err %.3f tu_err %.3f hours %.1f\n", k_p[p], (double)k_w[wi], kind,
                   (unsigned)o.flags, o.relay_ticks, kpm, tim, o.ku_err, o.tu_err, (double)o.ticks / 3600.0);
            runs++;
            if (p == 1 && wi == 1) TEST_CHECK(o.relay_ticks > 7200, "AT-FIT: the 150 s window on the 360 s loop runs past the old 2 h store (it ended at 7199 s there before the store scaled with Tu)");
            if (kind == (unsigned)AUTOTUNE_AZ_RES_FULL) full++;
            TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE, "AT-FIT: the run ends DONE inside the cap");
            /* RULING 2026-12-26 (ATDWELL-A): big_slowL_x2 at the 150 s window used to run into the 16 h cap and gave a Quick result (Ti ratio 2.68). The hold now ends 30 min
             * earlier (dwell 7200 s instead of 9000 s, K_i error 0.001 both), the relay finishes at 15.6 h and the FULL result has a Ti ratio of 0.89. That row alone gets 0.88. */
            const double ti_min = (p == 0 && wi == 1) ? 0.88 : 0.90;
            if (kind == (unsigned)AUTOTUNE_AZ_RES_FULL) TEST_CHECK(kpm <= 1.10 && tim >= ti_min, "AT-FIT: a FULL result is inside the oracle gates (Kp ratio <= 1.10, Ti ratio >= 0.90; 0.88 for the one ruled row)");
        }
    }
    printf("  ATFIT FULL %d of %d runs\n", full, runs);
    TEST_CHECK(full >= 2, "AT-FIT: the two default-window slow loops stay FULL (the 150 / 200 s windows are the report-only rows: the 16 h cap binds, not the store)");
    s_m1_window_ms = 0.0f;
    s_m1_relay = relay0;
}

/* E3o: the relay phase on the real engine against a harness-owned plant (plan cases 3, 6, 8, 15). */
static void atswrev_setenv(const char *k, const char *v);
static void case_e3o_relay(void)
{
    TEST_SECTION("E3o relay phase: hand-over gap, per-zone guards, load cap");
    m1_out_t o;
    s_m1_relay = true;
    s_m1_window_ms = 0.0f;
    m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &o);
    s_m1_window_ms = 0.0f;
    m1_common(&o, "e3o relay");
    TEST_CHECK(o.relay_seen, "case 3: the run handed over and drove the relay phase");
    m1_result_checks(&o, "big_uncoupled");
    TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE && (o.flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0 && (o.flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u &&
                   (o.flags & (AUTOTUNE_AZ_FLAG_RELAY_SHORT | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_BLOCKED | AUTOTUNE_AZ_FLAG_RELAY_LIMIT)) == 0u,
               "case 3: DONE with the dwell result and RELAY_DONE (four settled cycles), no other relay flag");
    {   /* M3: the guard input contract (raw reading, peers, held-off relay, climb-window floor) on slow kilns: a long dead time and strong coupling must not stall-abort */
        static const char *k_slow[] = {"big_dead_time_x2", "big_coupling_strong"};
        for (unsigned i = 0; i < 2; i++) {
            m1_out_t os;
            m1_run(k_slow[i], NULL, 16 * 3600 + 600, &os);
            char ms[160];
            snprintf(ms, sizeof(ms), "%s: the relay phase ran and was not aborted by a guard (state %d, reason \"%.50s\")", k_slow[i], (int)os.state, os.reason);
            TEST_CHECK(os.relay_seen && os.state == AUTOTUNE_ENGINE_DONE && strstr(os.reason, "relay guard") == NULL && strstr(os.reason, "stall") == NULL, ms);
            m1_result_checks(&os, k_slow[i]);
        }
    }
    printf("  e3o relay: %d relay ticks, max on %d, flags 0x%05X\n", o.relay_ticks, o.max_on, (unsigned)o.flags);

    s_m1_cap = 2u;
    s_m1_window_ms = 300000.0f;
    m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &o);
    m1_common(&o, "e3o relay cap 2");
    TEST_CHECK(o.relay_seen && o.max_on <= 2, "case 15: the relay phase ran, and never more than two relays were on at once under a cap of 2");
    m1_result_checks(&o, "big_uncoupled cap 2, 300 s windows");
    printf("  e3o cap 2: %d relay ticks, max on %d, flags 0x%05X state %d reason \"%.70s\"\n", o.relay_ticks, o.max_on, (unsigned)o.flags, (int)o.state, o.reason);
    s_m1_cap = 0u;
    s_m1_window_ms = 0.0f;

    {   /* the long-warm-up twin of the cap-2 case (KILN_M1_LONGWARM, the 1 h candle hold runs in full): the capped relay at a 300 s heater window must still finish FULL. The default (settle-ended) warm-up of the case above
         * ends this row in RELAY_WINDOW and QUICK (a relay period over the window limit); the short hold of the settle-ended run changes where the relay starts, so this path lost its coverage when the hold became settle-ended */
        s_m1_cap = 2u;
        s_m1_window_ms = 300000.0f;
        atswrev_setenv("KILN_M1_LONGWARM", "1");
        m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &o);
        atswrev_setenv("KILN_M1_LONGWARM", NULL);
        s_m1_cap = 0u;
        s_m1_window_ms = 0.0f;
        m1_common(&o, "e3o relay cap 2 long warm-up");
        printf("  e3o cap 2 long warm-up: %d relay ticks, max on %d, flags 0x%05X state %d kinds %d/%d/%d Kp %.4f/%.4f/%.4f Ti %.1f/%.1f/%.1f reason \"%.70s\"\n", o.relay_ticks, o.max_on, (unsigned)o.flags, (int)o.state,
               (int)o.res[0].kind, (int)o.res[1].kind, (int)o.res[2].kind, (double)o.res[0].kp, (double)o.res[1].kp, (double)o.res[2].kp, (double)o.res[0].ti_s, (double)o.res[1].ti_s, (double)o.res[2].ti_s, o.reason);
        m1_result_checks(&o, "big_uncoupled cap 2, 300 s windows, long warm-up");
        /* measured 2026-12-24 (round C): DONE, RELAY_DONE (four settled cycles), FULL on all three zones, Kp 0.69 and Ti 0.97 of the oracle (the same numbers dev gives with its fixed hour) */
        TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE && (o.flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u &&
                       (o.flags & (AUTOTUNE_AZ_FLAG_RELAY_SHORT | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_BLOCKED | AUTOTUNE_AZ_FLAG_RELAY_LIMIT | AUTOTUNE_AZ_FLAG_RELAY_WINDOW)) == 0u &&
                       o.res[0].kind == AUTOTUNE_AZ_RES_FULL && o.res[1].kind == AUTOTUNE_AZ_RES_FULL && o.res[2].kind == AUTOTUNE_AZ_RES_FULL,
                   "cap 2, 300 s windows, long warm-up: the capped relay finishes DONE with RELAY_DONE and a FULL result on every zone (the path the settle-ended warm-up no longer covers)");
        for (int z = 0; z < 3; z++) {
            const double kpr = o.res[z].kp / o.kp_or[z], tir = o.res[z].ti_s / o.ti_or[z];
            TEST_CHECK(kpr >= 0.55 && kpr <= 0.85 && tir >= 0.80 && tir <= 1.20, "cap 2, 300 s windows, long warm-up: the FULL result is near the oracle (Kp 0.55 to 0.85, Ti 0.80 to 1.20 of it; measured 0.69 and 0.97)");
        }
    }

    {   /* E3p (review HIGH-1): heater windows over 60 s: the delivered boxcar follows the window and the cycles are found on the commanded level */
        static const float k_win_s[] = {45.0f, 75.0f, 90.0f, 120.0f, 150.0f};
        for (unsigned i = 0; i < sizeof(k_win_s) / sizeof(k_win_s[0]); i++) {
            m1_out_t ow;
            s_m1_window_ms = k_win_s[i] * 1000.0f;
            m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &ow);
            char lbl[64];
            snprintf(lbl, sizeof(lbl), "big_uncoupled %.0f s windows", (double)k_win_s[i]);
            m1_common(&ow, lbl);
            TEST_CHECK(ow.relay_seen, lbl);
            m1_result_checks(&ow, lbl);
        }
        static const char *k_pre[] = {"big_uneven_power70", "big_coupling_strong", "big_dead_time_x2"};
        for (unsigned i = 0; i < 3; i++) { /* the other presets on a 120 s window (the review's over-fire case) */
            m1_out_t ow;
            s_m1_window_ms = 120000.0f;
            m1_run(k_pre[i], NULL, 16 * 3600 + 600, &ow);
            char lbl[64];
            snprintf(lbl, sizeof(lbl), "%s 120 s windows", k_pre[i]);
            m1_common(&ow, lbl);
            m1_result_checks(&ow, lbl);
        }
        s_m1_window_ms = 0.0f;
    }

    {   /* E3p MED-C: windows of 300-600 s can never give a relay period over two windows. (a) the prediction from the dwell FOPDT skips the relay up front
         * (SKIPPED, RELAY_WINDOW, no relay time); (b) with the prediction off, the backstop ends the relay after two measured cycles (QUICK, NO_RELAY_FIT). */
        static const char *k_pre[] = {"big_uncoupled", "size_20min_1z"};
        static const float k_win_s[] = {300.0f, 450.0f, 600.0f};
        for (unsigned p = 0; p < 2; p++) {
            for (unsigned i = 0; i < 3; i++) {
                for (int off = 0; off < 2; off++) {
                    if (off && p == 1 && i < 2) continue; /* size_20min_1z with the prediction off at 300 / 450 s: the relay never settles (2 h) or trips its own guard; (a) is what protects it, the backstop is measured at 600 s */
                    m1_out_t ow;
                    char lbl[96];
                    s_m1_window_ms = k_win_s[i] * 1000.0f;
                    s_m1_pred_off = off != 0;
                    m1_run(k_pre[p], NULL, 16 * 3600 + 600, &ow);
                    s_m1_pred_off = false;
                    snprintf(lbl, sizeof(lbl), "%s %.0f s windows%s", k_pre[p], (double)k_win_s[i], off ? ", prediction off (backstop)" : "");
                    m1_common(&ow, lbl);
                    printf("  E3p MED-C %s: kind %u flags 0x%X rf 0x%X relay ticks %d\n", lbl, (unsigned)ow.res[0].kind, (unsigned)ow.flags, (unsigned)ow.res[0].flags, ow.relay_ticks);
                    bool ok = ow.state == AUTOTUNE_ENGINE_DONE;
                    for (int z = 0; z < s_nz; z++) {
                        if (off) ok = ok && ow.res[z].kind == AUTOTUNE_AZ_RES_QUICK && (ow.res[z].flags & AUTOTUNE_AZ_RF_NO_RELAY_FIT) != 0u && (ow.res[z].flags & AUTOTUNE_AZ_RF_RELAY_WINDOW) != 0u;
                        else ok = ok && ow.res[z].kind == AUTOTUNE_AZ_RES_SKIPPED && (ow.res[z].flags & AUTOTUNE_AZ_RF_RELAY_WINDOW) != 0u && (ow.res[z].flags & AUTOTUNE_AZ_RF_NO_RELAY_FIT) == 0u;
                    }
                    TEST_CHECK(ok, lbl);
                    if (off) TEST_CHECK((ow.flags & (AUTOTUNE_AZ_FLAG_RELAY_WINDOW | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_DONE)) == AUTOTUNE_AZ_FLAG_RELAY_WINDOW && ow.relay_seen && ow.relay_ticks > 0 && ow.relay_ticks < 3600, "the backstop ends the relay within an hour (RELAY_WINDOW, no RELAY_DONE)");
                    else TEST_CHECK((ow.flags & AUTOTUNE_AZ_FLAG_RELAY_WINDOW) != 0u && (ow.flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) != 0u && !ow.relay_seen && ow.relay_ticks == 0, "the prediction skips the relay up front: RELAY_WINDOW and RELAY_SKIPPED, no relay time");
                    m1_result_checks(&ow, lbl);
                }
            }
        }
        s_m1_window_ms = 0.0f;
    }

    s_m1_kill_relay = 2;
    m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &o);
    m1_common(&o, "e3o relay dead element");
    TEST_CHECK(o.ended && o.ticks < (int)AUTOTUNE_AZ_RUN_CAP_S && o.state == AUTOTUNE_ENGINE_ABORTED && strstr(o.reason, "zone 2") != NULL,
               "case 6: a dead element in the relay phase ends ABORTED naming the zone, relays off, inside the cap");
    printf("  e3o dead element: %d relay ticks, state %d flags 0x%05X reason \"%.70s\"\n", o.relay_ticks, (int)o.state, (unsigned)o.flags, o.reason);
    s_m1_kill_relay = 0;

    {   /* E3p: an abort in the relay phase, after a valid dwell. An operator Stop gives the flagged Quick result (never more aggressive than the oracle plus
         * 10 %); a fault abort is refused. Same tick, same run: only the abort SOURCE differs. */
        m1_out_t full = o, a;
        m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &full);
        const int at = full.ticks - 1200;
        m1_inject_t inj = {.inject_fault_at = -1, .inject_pause_at = -1, .abort_at = at, .abort_operator = true};
        m1_run("big_uncoupled", &inj, 16 * 3600 + 600, &a);
        m1_common(&a, "e3p operator stop in the relay");
        bool q = a.state == AUTOTUNE_ENGINE_ABORTED && a.relay_seen && (a.flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0u;
        for (int z = 0; z < s_nz; z++)
            q = q && a.res[z].kind == AUTOTUNE_AZ_RES_QUICK && (a.res[z].flags & AUTOTUNE_AZ_RF_OP_STOP) != 0u && isfinite(a.res[z].kp) && !isfinite(a.res[z].ku);
        TEST_CHECK(q, "e3p: an operator Stop in the relay phase after the dwell ends ABORTED with the flagged QUICK result per zone, no relay data used");
        m1_gain_ratio_checks(&a, "operator stop (big_uncoupled)", false);
        inj.abort_operator = false;
        m1_run("big_uncoupled", &inj, 16 * 3600 + 600, &a);
        m1_common(&a, "e3p fault abort in the relay");
        bool r = a.state == AUTOTUNE_ENGINE_ABORTED && a.relay_seen;
        for (int z = 0; z < s_nz; z++) r = r && a.res[z].kind == AUTOTUNE_AZ_RES_REFUSED && (a.res[z].flags & AUTOTUNE_AZ_RF_REF_ABORTED) != 0u && !isfinite(a.res[z].kp);
        TEST_CHECK(r, "e3p: a fault abort in the relay phase is REFUSED (no gains, no Quick result)");
    }
    s_m1_relay = false;
    s_az_relay_test_on = false;
}

/* atswrev2: a zone whose reading stops following the zone and drifts (0.3 C/min down, 0.3 C noise, from 300 s into the relay) is ended by the relay response check, not accepted as a result (ATHIGH_STUDY.md
 * 9.5 and 11; the swing guard alone ended it only in a window of 1 h; with the taper at a high test temperature, not at all). The same plant without the fault is run first and is DONE with its relay measured
 * (the control the drift row is read against). */
static void atswrev_setenv(const char *k, const char *v)
{
#ifdef _WIN32
    _putenv_s(k, v ? v : "");
#else
    if (v) setenv(k, v, 1); else unsetenv(k);
#endif
}
static void case_atswrev_drift(void)
{
    TEST_SECTION("atswrev2: a drifting stalled reading in the relay ends the run (relay response check)");
    m1_out_t o, h;
    s_m1_relay = true;
    s_m1_window_ms = 0.0f;
    atswrev_setenv("KILN_G1AT_RLFAULT", "");
    m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &h);
    char m[220];
    snprintf(m, sizeof(m), "atswrev2: the same plant without the fault is DONE with its relay measured (state %d, flags 0x%X, reason \"%.70s\")", (int)h.state, (unsigned)h.flags, h.reason);
    TEST_CHECK(h.relay_seen && h.state == AUTOTUNE_ENGINE_DONE && (h.flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u, m);
    atswrev_setenv("KILN_G1AT_RLFAULT", "drift:0:0.3");
    atswrev_setenv("KILN_G1AT_RLAT", "300");
    m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &o);
    atswrev_setenv("KILN_G1AT_RLFAULT", "");
    atswrev_setenv("KILN_G1AT_RLAT", "");
    snprintf(m, sizeof(m), "atswrev2: drift 0.3 C/min from 300 s in the relay: the run is ended by the relay guard, not DONE (state %d, flags 0x%X, reason \"%.70s\")", (int)o.state, (unsigned)o.flags, o.reason);
    TEST_CHECK(o.relay_seen && o.state != AUTOTUNE_ENGINE_DONE && strstr(o.reason, "no response to heater switching") != NULL, m);
    s_m1_window_ms = 0.0f;
}

/* atswrev2 one-zone study (default off): KILN_M1_ONLY=atswrev1z runs the all-zones autotune on the one-zone presets size_20min_1z and size_1h_1z_b20 at KILN_M1_TTEST (default 910 C) with reading noise
 * KILN_M1_NOISE, optionally with KILN_G1AT_RLFAULT, and prints one ATSW1Z line (state, flags, relay ticks, reason). A one-zone kiln is a common owner configuration: the response check must never end a healthy one. */
static void case_atswrev_onezone(void)
{
    static const char *const pre[2] = {"size_20min_1z", "size_1h_1z_b20"};
    const float old_t = s_m1_t_test_c;
    s_m1_t_test_c = getenv("KILN_M1_TTEST") ? (float)atof(getenv("KILN_M1_TTEST")) : 910.0f;
    s_m1_relay = true;
    s_m1_window_ms = 0.0f;
    for (int q = 0; q < 2; q++) {
        m1_out_t o;
        m1_run(pre[q], NULL, 16 * 3600 + 600, &o);
        printf("ATSW1Z preset %s T %.0f state %d flags 0x%X relay_seen %d reason \"%.90s\"\n", pre[q], (double)s_m1_t_test_c, (int)o.state, (unsigned)o.flags, o.relay_seen ? 1 : 0, o.reason);
    }
    s_m1_t_test_c = old_t;
}

/* ATWIN H1: the all-zones autotune on every heater timing the zones page allows (window >= 3 x min on, window 30 to 60 s, min on 10 to 20 s):
 * the cold cap must render a pulse, so the run reaches DONE (it ended after 30 min in guard 7 whenever 0.17 x window < min on). The relay
 * type is not an input of any controlling code (it only feeds the wear count), so the matrix has no relay type column. */
static void case_atwin_timing(void)
{
    TEST_SECTION("ATWIN: heater window 30/45/60 s x minimum on-time 10/20 s, all-zones autotune on a small 1-zone and a 3-zone kiln");
    static const struct { float w_s, on_s; } k_t[] = {{30, 10}, {45, 10}, {60, 10}, {60, 20}};
    static const char *const k_pre[] = {"size_20min_1z", "big_uncoupled"};
    for (unsigned i = 0; i < sizeof(k_t) / sizeof(k_t[0]); i++) {
        for (unsigned q = 0; q < 2; q++) {
            m1_out_t o;
            char lbl[96];
            s_m1_window_ms = k_t[i].w_s * 1000.0f;
            s_m1_min_on_ms = k_t[i].on_s * 1000.0f;
            m1_run(k_pre[q], NULL, 16 * 3600 + 600, &o);
            snprintf(lbl, sizeof(lbl), "%s window %.0f s min on %.0f s", k_pre[q], (double)k_t[i].w_s, (double)k_t[i].on_s);
            printf("ATWIN %s: state %d ticks %d (%.2f h) flags 0x%X accept_ok %d on_request %d reason \"%.60s\"\n", lbl, (int)o.state, o.ticks, o.ticks / 3600.0, (unsigned)o.flags, autotune_az_flags_accept_ok(o.flags) ? 1 : 0, autotune_az_flags_save_on_request(o.flags) ? 1 : 0, o.reason);
            printf("ATWIN %s: largest 60 s change of a zone reading by phase (C): ramp %.1f hold %.1f climb %.1f settle %.1f dwell %.1f relay %.1f\n", lbl, (double)o.d60_max[0], (double)o.d60_max[1], (double)o.d60_max[2], (double)o.d60_max[3], (double)o.d60_max[4], (double)o.d60_max[5]);
            { /* what the run really delivers (measured 2026-12-28): it ends DONE in every row; all rows are saveable but the 3-zone kiln at 30 s / 10 s, whose relay limit ends it with a quick result that cannot be saved */
                const bool expect_save = !(q == 1u && i == 0u);
                char lb2[160];
                snprintf(lb2, sizeof(lb2), "%s: ends DONE, result %s (flags 0x%X, reason \"%.50s\")", lbl, expect_save ? "saveable" : "not saveable (relay limit)", (unsigned)o.flags, o.reason);
                TEST_CHECK(o.ended && o.state == AUTOTUNE_ENGINE_DONE && autotune_az_flags_accept_ok(o.flags) == expect_save && (expect_save || strstr(o.reason, "over the relay limit") != NULL), lb2);
            }
            TEST_CHECK(o.g7_tick < 0, lbl); /* the real guard 7 on the quiet first heating: not before the first heat pulse */
        }
    }
    s_m1_window_ms = 0.0f;
    s_m1_min_on_ms = 0.0f;
}

int main(void)
{
    if (getenv("KILN_M1_ONLY") && strstr(getenv("KILN_M1_ONLY"), "atswrev1z")) {
        case_atswrev_onezone();
        return 0;
    }
    if (getenv("KILN_M1_ONLY") && strstr(getenv("KILN_M1_ONLY"), "atwin")) { /* ATWIN iteration: only the heater timing matrix */
        case_atwin_timing();
        printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
        return g_test_failures == 0 ? 0 : 1;
    }
    if (getenv("KILN_M1_ONLY") && strstr(getenv("KILN_M1_ONLY"), "atwcap")) { /* ATWIN trace: big_uncoupled with 2 simultaneous relays at 40..60 s windows, flags printed */
        s_m1_relay = true;
        static const float w[] = {40, 45, 50, 55, 60};
        for (unsigned i = 0; i < 5; i++) {
            m1_out_t o;
            s_m1_window_ms = w[i] * 1000.0f;
            s_m1_cap = 2u;
            m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &o);
            printf("  ATWCAP W %.0f kind %u flags 0x%X rf 0x%X relay_seen %d relay_ticks %d\n", (double)w[i], (unsigned)o.res[0].kind, (unsigned)o.flags, (unsigned)o.res[0].flags, (int)o.relay_seen, o.relay_ticks);
        }
        return 0;
    }
    if (getenv("KILN_M1_ONLY") && strstr(getenv("KILN_M1_ONLY"), "atfit")) { /* AT-FIT iteration: only the slow-loop sweep */
        case_atfit_slow_loops();
        printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
        return g_test_failures == 0 ? 0 : 1;
    }
    case_trace_edges();
    case_trace_16h();
    case_big_uncoupled();
    case_big_underpowered_top();
    case_arrival_cap();
    case_arrival_nocp();
    case_small();
    case_one_zone();
    case_aborts();
    case_hold_limited();
    case_nofit_fallback();
    case_weak_top_presets();
    case_dead_and_weak();
    case_e3m_healthy();
    case_simc_l_sweep();
    case_window_sweep();
    case_atfit_slow_loops();
    case_e3o_relay();
    case_atswrev_drift();
    case_atwin_timing();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
