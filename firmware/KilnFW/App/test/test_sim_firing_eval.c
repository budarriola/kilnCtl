// test_sim_firing_eval.c -- S3 (docs/AUTOTUNE_ALL_ZONES.md sec 7.3 / 9): the closed-loop firing evaluator.
//
// Own executable (build_host_tests.ps1 "sim_firing_eval"): sim_firing_eval.c defines s_exec and the zones_config_*
// fakes the production feedforward code needs, which would multiply-define against the main test executable.
//
// What is checked:
//   1. Reproduction of sim_wide_temp_sweep.c: three of its run_firing2() scenarios (BASELINE, the 90 C
//      infeasible extrapolation, the 110 C power_scale 5 radiative run with bench gains) through the evaluator
//      with sfe_cfg_sweep_compat(). The golden numbers are the sweep exe's own printed output (2 decimals), so
//      the tolerance is the print rounding (0.006), i.e. float noise.
//   2. Feedforward path vs the provenance gate (zone_coupling_matrix_provenance_ok, via the production
//      zone_feedforward()): measured diagonal -> coupled matrix path, and the hold duty equals an independent
//      3x3 solve; diagonal never measured -> MIXED_PROVENANCE refusal and the uncoupled (sp-amb)/K diagonal.
//      One zone -> NO_NEIGHBORS 1x1.
//   3. Metrics recomputed independently from the per-tick trace (ramp RMS, spread, relay cycles, energy,
//      over/undershoot): the evaluator's numbers equal the recomputation.
//   4. Checkpoint gain switch on a one-node plant with a hand-computed model.
//   5. Bootstrap PI (plan sec 2.1) on the big presets.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "sim_firing_eval.h"
#include "../drivers/control/autotune_boot_pi.h"
#include "../drivers/control/autotune_boot_pi_wire.h"
#include "../drivers/control/heater_output.h"
#include "../drivers/control/pid.h"
#include "at_bp_parity.h"
#include "../drivers/control/pid_range_model.h"
#include "../drivers/control/profile_executor_internal.h" /* s_exec (the real one sim_firing_eval.c defines) */
#include "sim_kiln_presets.h"
#include "sim_measured_zone_constants.h"
#include "../drivers/control/zone_coupling_solve.h"
#include "sim_boot_table.h"
#include "sim_loss_truth.h"
#include "../drivers/persist/zones_config_json.h"

/* exec_guard_climb_floor_s() (profile_executor_ramp_assist.c) reads the declared thermocouple tube; this executable has no tube (bare thermocouple, tau 0), so no tube floor. */
bool zones_config_get_tc_sheath_tau(uint8_t zone_index, float *out_tau_s)
{
    (void)zone_index;
    if (out_tau_s) *out_tau_s = 0.0f;
    return false;
}


int g_test_failures = 0;
int g_test_count = 0;

// ---- sim_wide_temp_sweep.c's own configuration (G1 mapping), rebuilt for the evaluator -------------------------
static const float k_sw_kp[3] = { 0.0318f, 0.0361f, 0.0355f };
static const float k_sw_ki[3] = { 0.0002f, 0.0003f, 0.0003f };
static const float k_sw_kd[3] = { 0.6526f, 0.6874f, 0.6598f };
static const float k_sw_own_diag[3] = { 38.13f, 35.90f, 35.32f };

static void sweep_cfg(sfe_cfg_t *cfg, float target_c, float ramp_c_per_hr, float dwell_s, float rad, float lag_s,
                      float power_scale, bool diag_measured)
{
    sfe_cfg_default(cfg);
    sfe_cfg_sweep_compat(cfg);
    cfg->relay_lag_s = lag_s;
    sim_kiln_cfg_t *k = &cfg->plant;
    memset(k, 0, sizeof(*k));
    k->zone_count = 3;
    for (int i = 0; i < 3; i++) {
        sim_plant_cfg_t *p = &k->zone[i].plant;
        p->ambient_c = 20.0f;
        p->heater_power_w = g_k_dc[i] * power_scale;
        p->thermal_mass_j_per_c = g_tau_s[i];
        p->loss_coeff_w_per_c = 1.0f;
        p->sensor_delay_s = g_dead_time_s[i];
        p->sensor_lag_tau_s = 0.0f;
        k->zone[i].radiative_coeff_w_per_k4 = rad;
        for (int j = 0; j < 3; j++) if (i != j) k->coupling_w_per_c[i][j] = g_coupling_coeff[i][j];
    }
    k->sensor_noise_c = 0.05f;
    float cc = 1.0f / power_scale;
    for (int i = 0; i < 3; i++) {
        sfe_zone_t *z = &cfg->zone[i];
        z->pid = (pid_cfg_t){ .kp = k_sw_kp[i] * cc, .ki = k_sw_ki[i] * cc, .kd = k_sw_kd[i] * cc,
                              .d_filter_tau_s = 30.0f, .b = 1.0f, .pid_range_c = 100.0f };
        z->ff_enabled = true;
        z->ff_k_dc = g_k_dc[i] * power_scale;
        z->ff_tau_s = g_tau_s[i];
        z->ff_dead_time_s = g_dead_time_s[i];
        for (int j = 0; j < 3; j++) z->coupling_row[j] = g_coupling_coeff[i][j];
        z->diag_measured = diag_measured;
        z->diag_k_dc = k_sw_own_diag[i] * power_scale;
    }
    cfg->n_seg = 1;
    cfg->seg[0] = (sfe_seg_t){ .rate_c_per_hr = ramp_c_per_hr, .target_c = target_c, .hold_s = dwell_s };
}

typedef struct {
    const char *name;
    float target, ramp, dwell, rad, power_scale;
    long ticks;
    float max_err[3], offset[3], low_t[3], ff_hold[3];
    float max_rate;
    long infeasible_ticks, first_infeasible;
} sweep_golden_t;

// Numbers printed by kilnctl_sim_wide_temp_sweep.exe at the commit this was written on (2 decimals / 4 decimals).
static const sweep_golden_t k_golden[] = {
    { "BASELINE 60C", 60.0f, 100.0f, 1800.0f, 0.0f, 1.0f, 3240,
      { 3.27f, 3.01f, 2.90f }, { 0.57f, -0.01f, 0.93f }, { 3.00f, 1.85f, 0.68f }, { 0.1861f, 0.4705f, 0.9232f },
      20.62f, 0, -1 },
    { "EXTRAPOLATION 90C (ff infeasible)", 90.0f, 150.0f, 1800.0f, 0.0f, 1.0f, 3480,
      { 5.21f, 11.01f, 22.68f }, { 0.70f, 8.25f, 21.31f }, { 3.16f, 1.77f, 0.00f }, { 0.3256f, 0.8234f, 1.0000f },
      20.62f, 2440, 1040 },
    { "ILLUSTRATIVE 110C power_scale 5, bench gains", 110.0f, 150.0f, 3600.0f, 2.5e-10f, 5.0f, 5760,
      { 10.47f, 9.34f, 8.90f }, { 2.95f, -0.77f, -2.81f }, { 9.11f, 6.87f, 6.26f }, { 0.3597f, 0.4155f, 0.4634f },
      54.84f, 0, -1 },
};

static void test_reproduces_wide_temp_sweep(void)
{
    TEST_SECTION("sim_wide_temp_sweep scenarios through the evaluator (golden = the sweep exe's own output)");
    for (size_t g = 0; g < sizeof(k_golden) / sizeof(k_golden[0]); g++) {
        const sweep_golden_t *G = &k_golden[g];
        sfe_cfg_t cfg;
        sweep_cfg(&cfg, G->target, G->ramp, G->dwell, G->rad, 0.5f, G->power_scale, true);
        sfe_result_t r;
        TEST_CHECK(sfe_run(&cfg, &r), "run ok");
        printf("  %s: ticks %ld rate %.2f infeasible %ld first %ld\n", G->name, r.ticks, (double)r.max_rate_c_per_min,
               r.infeasible_ticks, r.first_infeasible_tick);
        TEST_CHECK(r.ticks == G->ticks, "same tick count as the sweep");
        TEST_CHECK_NEAR(r.max_rate_c_per_min, G->max_rate, 0.006, "max rate matches");
        TEST_CHECK(r.infeasible_ticks == G->infeasible_ticks, "infeasible tick count matches");
        TEST_CHECK(r.first_infeasible_tick == G->first_infeasible, "first infeasible tick matches");
        for (int z = 0; z < 3; z++) {
            TEST_CHECK_NEAR(r.ramp_max_err_c[z], G->max_err[z], 0.006, "ramp_max_err matches");
            TEST_CHECK_NEAR(r.dwell_offset_c[z], G->offset[z], 0.006, "dwell_offset matches");
            TEST_CHECK_NEAR(r.low_t_overshoot_c[z], G->low_t[z], 0.006, "low_T_overshoot matches");
            TEST_CHECK_NEAR(r.last_ff_hold[z], G->ff_hold[z], 0.00006, "ff_hold matches");
        }
    }
}

// ---- independent 3x3 solve for the coupled hold duty ---------------------------------------------------------
static void solve3(double A[3][3], const double b[3], double x[3])
{
    double M[3][4];
    for (int i = 0; i < 3; i++) { for (int j = 0; j < 3; j++) M[i][j] = A[i][j]; M[i][3] = b[i]; }
    for (int c = 0; c < 3; c++) {
        int pv = c;
        for (int r = c + 1; r < 3; r++) if (fabs(M[r][c]) > fabs(M[pv][c])) pv = r;
        for (int j = 0; j < 4; j++) { double t = M[c][j]; M[c][j] = M[pv][j]; M[pv][j] = t; }
        for (int r = c + 1; r < 3; r++) {
            double f = M[r][c] / M[c][c];
            for (int j = c; j < 4; j++) M[r][j] -= f * M[c][j];
        }
    }
    for (int i = 2; i >= 0; i--) {
        double s = M[i][3];
        for (int j = i + 1; j < 3; j++) s -= M[i][j] * x[j];
        x[i] = s / M[i][i];
    }
}

static void test_ff_path_selection_and_provenance(void)
{
    TEST_SECTION("FF path: coupled matrix when the diagonal is measured, MIXED_PROVENANCE refusal when not");
    sfe_result_t r;
    sfe_cfg_t cfg;

    // measured diagonal -> the column-consistent matrix, hold = G^-1 (T - Tamb) with G = own_diag + off-diagonals
    sweep_cfg(&cfg, 60.0f, 150.0f, 900.0f, 0.0f, 0.5f, 1.0f, true);
    TEST_CHECK(sfe_run(&cfg, &r), "run (diag measured)");
    double G[3][3], b[3] = { 40.0, 40.0, 40.0 }, u[3];
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) G[i][j] = (i == j) ? k_sw_own_diag[i] : g_coupling_coeff[i][j];
    solve3(G, b, u);
    for (int z = 0; z < 3; z++) {
        TEST_CHECK(r.ff_used_matrix[z], "coupled matrix path used on the final tick");
        TEST_CHECK(r.ff_hold_reason[z] == COUPLING_SOLVE_OK, "reason OK");
        TEST_CHECK(r.matrix_ticks[z] > r.ticks - 5, "matrix path on essentially every tick");
        TEST_CHECK_NEAR(r.last_ff_hold[z], u[z], 2e-4, "hold duty equals the independent coupled solve");
    }

    // diagonal never persisted -> the provenance gate refuses; each zone falls back to (T-Tamb)/ff_k_dc
    sweep_cfg(&cfg, 60.0f, 150.0f, 900.0f, 0.0f, 0.5f, 1.0f, false);
    TEST_CHECK(sfe_run(&cfg, &r), "run (diag unmeasured)");
    for (int z = 0; z < 3; z++) {
        TEST_CHECK(!r.ff_used_matrix[z], "matrix path NOT used");
        TEST_CHECK(r.ff_hold_reason[z] == COUPLING_SOLVE_FALLBACK_MIXED_PROVENANCE, "refused for mixed provenance");
        TEST_CHECK(r.matrix_ticks[z] == 0, "never the matrix path");
        TEST_CHECK_NEAR(r.last_ff_hold[z], 40.0f / g_k_dc[z], 2e-4, "uncoupled diagonal feedforward");
    }

    // one zone -> the 1x1 system, NO_NEIGHBORS
    sweep_cfg(&cfg, 60.0f, 150.0f, 900.0f, 0.0f, 0.5f, 1.0f, true);
    cfg.plant.zone_count = 1;
    TEST_CHECK(sfe_run(&cfg, &r), "run (1 zone)");
    TEST_CHECK(!r.ff_used_matrix[0] && r.ff_hold_reason[0] == COUPLING_SOLVE_FALLBACK_NO_NEIGHBORS, "1x1 fallback");
    TEST_CHECK_NEAR(r.last_ff_hold[0], 40.0f / k_sw_own_diag[0], 2e-4, "1x1 uses the measured diagonal (same helper as the matrix)");
}

// ---- metrics recomputed from the trace -----------------------------------------------------------------------
#define TRACE_MAX 120000
typedef struct {
    long n;
    bool overflow;
    float sp[TRACE_MAX], rd[TRACE_MAX][3], rel[TRACE_MAX][3];
    float t[TRACE_MAX];
} trace_t;
static trace_t g_tr;

static void trace_cb(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES],
                     const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    (void)ctx; (void)duty;
    if (g_tr.n >= TRACE_MAX) { g_tr.overflow = true; return; }
    g_tr.t[g_tr.n] = t_s;
    g_tr.sp[g_tr.n] = sp[0];
    for (int i = 0; i < 3; i++) { g_tr.rd[g_tr.n][i] = rd[i]; g_tr.rel[g_tr.n][i] = relay[i] ? 1.0f : 0.0f; }
    g_tr.n++;
}

static void test_metrics_match_trace(void)
{
    TEST_SECTION("metrics equal an independent recomputation from the per-tick trace");
    sfe_cfg_t cfg;
    sweep_cfg(&cfg, 55.0f, 150.0f, 1200.0f, 0.0f, 0.5f, 1.0f, true);
    cfg.use_taper = true; cfg.use_phase3b = true; cfg.seed_on_membership = true; // firmware fidelity
    cfg.trace = trace_cb;
    memset(&g_tr, 0, sizeof(g_tr));
    sfe_result_t r;
    TEST_CHECK(sfe_run(&cfg, &r), "run");
    TEST_CHECK(g_tr.n == r.ticks && !g_tr.overflow, "one trace row per tick");
    double sumsq[3] = { 0 }, energy = 0;
    long rn = 0;
    float over = -1e9f, spread = 0.0f;
    uint32_t cyc_edges[3] = { 0 };
    float ramp_end_s = (55.0f - 20.0f) / (150.0f / 3600.0f);
    for (long k = 0; k < g_tr.n; k++) {
        bool ramp = (g_tr.t[k] - 1.0f) < ramp_end_s;
        float mx = -1e9f, mn = 1e9f;
        for (int z = 0; z < 3; z++) {
            float e = g_tr.rd[k][z] - g_tr.sp[k];
            if (e > over) over = e;
            if (ramp) sumsq[z] += (double)e * e;
            if (g_tr.rd[k][z] > mx) mx = g_tr.rd[k][z];
            if (g_tr.rd[k][z] < mn) mn = g_tr.rd[k][z];
            energy += (double)g_tr.rel[k][z] * cfg.plant.zone[z].plant.heater_power_w / 3.6e6;
        }
        if (ramp) { rn++; if (mx - mn > spread) spread = mx - mn; }
    }
    (void)cyc_edges;
    for (int z = 0; z < 3; z++) {
        TEST_CHECK_NEAR(r.ramp_rms_c[z], (float)sqrt(sumsq[z] / (double)rn), 1e-3, "ramp RMS = trace RMS");
    }
    TEST_CHECK_NEAR(r.max_over_setpoint_c, over, 1e-4, "max over setpoint = trace");
    TEST_CHECK_NEAR(r.ramp_spread_max_c, spread, 1e-4, "ramp spread = trace");
    TEST_CHECK_NEAR((float)r.energy_kwh, (float)energy, 1e-6, "energy = sum of relay-on x power");
    TEST_CHECK(r.energy_kwh > 0.0 && r.relay_cycles > 0, "the relay moved");
    TEST_CHECK(r.score.count > 0, "firing_score produced entries");
    bool have_lag = false, have_entry = false;
    for (int k = 0; k < r.score.count; k++) {
        if (r.score.entry[k].has[FIRING_SUBSCORE_LAG_S]) have_lag = true;
        if (r.score.entry[k].has[FIRING_SUBSCORE_ENTRY_PEAK_C]) have_entry = true;
    }
    TEST_CHECK(have_lag && have_entry, "ramp lag and dwell entry peak scored");
    TEST_CHECK(r.reached_peak && r.time_to_peak_s > 0.9f * ramp_end_s, "reached the peak, not before the ramp ends");
}

// ---- checkpoint gain switch, hand-computed model ---------------------------------------------------------------
// One-node plant, no radiation: P = 3000 W, h = 2.5 W/C -> K = P/h = 1200 C per unit duty, C = 3750 J/C ->
// tau = C/h = 1500 s, sensor delay L = 30 s. Hold duty at T: (T - 20)/1200; climb duty at 150 C/h:
// rate*tau/K = (150/3600)*1500/1200 = 0.052083. After the checkpoint the zone gets SIMC PI with lambda = L:
// Kp = tau/(K (lambda + L)) = 1500/(1200*60) = 0.0208333, Ti = 4 (lambda + L) = 240 s, Ki = Kp/Ti = 8.6806e-5.
static void onenode_cfg(sfe_cfg_t *cfg, float target_c, float hold_s)
{
    sfe_cfg_default(cfg);
    cfg->use_taper = false;
    memset(&cfg->plant, 0, sizeof(cfg->plant));
    cfg->plant.zone_count = 1;
    sim_plant_cfg_t *p = &cfg->plant.zone[0].plant;
    p->ambient_c = 20.0f;
    p->heater_power_w = 3000.0f;
    p->thermal_mass_j_per_c = 3750.0f;
    p->loss_coeff_w_per_c = 2.5f;
    p->sensor_delay_s = 30.0f;
    p->sensor_lag_tau_s = 0.0f;
    sfe_bootstrap_zone(1300.0f, &cfg->zone[0]);
    cfg->n_seg = 1;
    cfg->seg[0] = (sfe_seg_t){ .rate_c_per_hr = 150.0f, .target_c = target_c, .hold_s = hold_s };
}

static void simc_after(sfe_zone_t *z)
{
    memset(z, 0, sizeof(*z));
    z->pid = (pid_cfg_t){ .kp = 1500.0f / (1200.0f * 60.0f), .ki = (1500.0f / (1200.0f * 60.0f)) / 240.0f, .kd = 0.0f,
                          .d_filter_tau_s = 30.0f, .b = 1.0f, .pid_range_c = 25.0f };
    z->ff_enabled = true;
    z->ff_k_dc = 1200.0f;
    z->ff_tau_s = 1500.0f;
    z->ff_dead_time_s = 30.0f;
}

static int g_cb_calls;
static float g_cb_reading;
static void cp_cb(void *ctx, const sfe_cp_info_t *info, sfe_zone_t zones[SFE_MAX_ZONES])
{
    (void)ctx;
    g_cb_calls++;
    g_cb_reading = info->reading_c[0];
    simc_after(&zones[0]);
}

static void test_checkpoint_gain_switch(void)
{
    TEST_SECTION("checkpoint gain switch (one-node plant, hand-computed SIMC model)");
    sfe_result_t base, sw, swcb;
    sfe_cfg_t cfg;

    // trace of the no-switch run
    onenode_cfg(&cfg, 400.0f, 0.0f);
    cfg.trace = trace_cb;
    memset(&g_tr, 0, sizeof(g_tr));
    TEST_CHECK(sfe_run(&cfg, &base), "baseline run");
    static trace_t base_tr;
    base_tr = g_tr;
    TEST_CHECK(!base.cp_triggered, "no checkpoint when not enabled");
    TEST_CHECK(base.last_ff_hold[0] == 0.0f, "bootstrap zone has no feedforward");
    long first_cp = -1;
    for (long k = 0; k < base_tr.n; k++) if (base_tr.rd[k][0] >= 300.0f) { first_cp = k; break; }
    TEST_CHECK(first_cp > 0, "the reading reaches T_cp = 300 C");

    // second set via have_after
    onenode_cfg(&cfg, 400.0f, 0.0f);
    cfg.cp.enabled = true;
    cfg.cp.t_cp_c = 300.0f;
    cfg.cp.have_after = true;
    simc_after(&cfg.cp.after[0]);
    cfg.trace = trace_cb;
    memset(&g_tr, 0, sizeof(g_tr));
    TEST_CHECK(sfe_run(&cfg, &sw), "switched run");
    TEST_CHECK(sw.cp_triggered, "checkpoint fired");
    TEST_CHECK(g_tr.n == base_tr.n, "same length");
    TEST_CHECK_NEAR(sw.cp_time_s, g_tr.t[first_cp], 1e-3, "fired on the first tick the reading reached T_cp");
    TEST_CHECK(sw.cp_reading_c[0] >= 300.0f && sw.cp_reading_c[0] < 301.0f, "reading at the switch is T_cp to within one tick (plant slews up to 0.8 C/s)");
    bool same_before = true;
    for (long k = 0; k < first_cp; k++) if (g_tr.rd[k][0] != base_tr.rd[k][0]) same_before = false;
    TEST_CHECK(same_before, "identical to the bootstrap run until the switch (no leakage before T_cp)");
    // After: hold duty is the hand-computed (T_sp - 20)/1200 and the climb duty rate*tau/K.
    float sp_last = g_tr.sp[g_tr.n - 1];
    TEST_CHECK_NEAR(sw.last_ff_hold[0], (sp_last - 20.0f) / 1200.0f, 1e-4, "ff_hold = (T - Tamb)/K after the switch");
    TEST_CHECK_NEAR(sw.last_ff_climb[0], (150.0f / 3600.0f) * 1500.0f / 1200.0f, 1e-4, "ff_climb = rate tau / K = 0.052083");
    TEST_CHECK(!sw.ff_used_matrix[0] && sw.ff_hold_reason[0] == COUPLING_SOLVE_FALLBACK_NO_NEIGHBORS, "single zone -> 1x1 FF");
    // Tracking after the switch must be better than staying on bootstrap PI over the same stretch.
    double s_base = 0, s_sw = 0;
    for (long k = first_cp; k < g_tr.n; k++) {
        double eb = base_tr.rd[k][0] - base_tr.sp[k], es = g_tr.rd[k][0] - g_tr.sp[k];
        s_base += eb * eb; s_sw += es * es;
    }
    printf("  post-switch tracking RMS: bootstrap %.2f C, switched %.2f C\n", sqrt(s_base / (double)(g_tr.n - first_cp)),
           sqrt(s_sw / (double)(g_tr.n - first_cp)));
    TEST_CHECK(s_sw < 0.25 * s_base, "FF + SIMC gains cut the post-checkpoint tracking error by more than 4x");

    // same switch through the callback only
    onenode_cfg(&cfg, 400.0f, 0.0f);
    cfg.cp.enabled = true;
    cfg.cp.t_cp_c = 300.0f;
    cfg.cp.cb = cp_cb;
    g_cb_calls = 0;
    TEST_CHECK(sfe_run(&cfg, &swcb), "callback run");
    TEST_CHECK(g_cb_calls == 1, "callback fired exactly once");
    TEST_CHECK(g_cb_reading >= 300.0f && g_cb_reading < 301.0f, "callback saw the T_cp reading");
    TEST_CHECK(swcb.ramp_rms_c[0] == sw.ramp_rms_c[0] && swcb.last_ff_climb[0] == sw.last_ff_climb[0],
               "callback path equals the second-gain-set path");
    TEST_CHECK(cfg.zone[0].ff_enabled == false, "the caller's cfg is not modified by the run");
}

// ---- checkpoint at the END of the checkpoint hold (plan sec 2.1: gains switch after the hold fit) -------------
typedef struct { int calls; long n; long hold_begin; float t0, t_hold0; double mean_duty_last10min; float setpoint; } eoh_t;
static eoh_t g_eoh;
static void eoh_cb(void *ctx, const sfe_cp_info_t *info, sfe_zone_t zones[SFE_MAX_ZONES])
{
    (void)ctx;
    g_eoh.calls++;
    g_eoh.n = info->trace.n;
    g_eoh.hold_begin = info->trace.hold_begin;
    g_eoh.setpoint = info->setpoint_c;
    if (info->trace.hold_begin >= 0) {
        g_eoh.t_hold0 = info->trace.t_s[info->trace.hold_begin];
        double sum = 0; long c = 0;
        for (long k = info->trace.n - 600; k < info->trace.n; k++) { sum += info->trace.duty[0][k]; c++; }
        g_eoh.mean_duty_last10min = sum / (double)c;
    }
    simc_after(&zones[0]);
}

static void test_checkpoint_end_of_hold(void)
{
    TEST_SECTION("checkpoint trigger at the end of the checkpoint hold, with the hold trace");
    sfe_cfg_t cfg;
    onenode_cfg(&cfg, 300.0f, 1800.0f);          // 150 C/h to 300 C (6720 s), 30 min checkpoint hold
    cfg.n_seg = 2;
    cfg.seg[1] = (sfe_seg_t){ .rate_c_per_hr = 150.0f, .target_c = 400.0f, .hold_s = 600.0f };
    cfg.cp.enabled = true;
    cfg.cp.trigger = SFE_CP_END_OF_HOLD;
    cfg.cp.hold_seg = 0;
    cfg.cp.cb = eoh_cb;
    memset(&g_eoh, 0, sizeof(g_eoh));
    sfe_result_t r;
    TEST_CHECK(sfe_run(&cfg, &r), "run");
    TEST_CHECK(r.cp_triggered && g_eoh.calls == 1, "callback fired exactly once");
    TEST_CHECK_NEAR(r.cp_time_s, 6720.0f + 1800.0f, 2.0, "fired at the end of the 30 min hold");
    TEST_CHECK(g_eoh.n >= 8518 && g_eoh.n <= 8522, "the callback saw the trace up to the end of the hold");
    TEST_CHECK_NEAR((float)g_eoh.hold_begin, 6720.0f, 2.0, "hold_begin marks where the checkpoint hold starts");
    TEST_CHECK_NEAR(g_eoh.setpoint, 300.0f, 1e-3, "setpoint at the hold is T_cp");
    // bootstrap PI is still climbing towards the hold duty (300-20)/1200 = 0.2333 within 5 hold-minutes of the ramp; the
    // hold-trace mean duty is a real hold quantity, not zero or full
    TEST_CHECK(g_eoh.mean_duty_last10min > 0.15 && g_eoh.mean_duty_last10min < 0.45, "hold trace carries the duty (0.15-0.45)");
    TEST_CHECK_NEAR(r.last_ff_hold[0], (400.0f - 20.0f) / 1200.0f, 5e-3, "FF enabled by the switch (hold at the end ~ (T-20)/K)");
}

// ---- firmware paths are live: A/B and counters (a path that is silently off must fail here) -------------------
static float k_cmp(float a, float b) { return fabsf(a - b); }
static void test_firmware_paths_live(void)
{
    TEST_SECTION("taper, Phase-3b correction, membership re-seed and ramp-lock FF-zeroing are each live");
    sfe_cfg_t cfg;
    sweep_cfg(&cfg, 60.0f, 150.0f, 900.0f, 0.0f, 0.5f, 1.0f, true);
    cfg.use_taper = true; cfg.use_phase3b = true; cfg.seed_on_membership = true;
    sfe_result_t full;
    TEST_CHECK(sfe_run(&cfg, &full), "firmware-fidelity run");

    sfe_cfg_t c2 = cfg; c2.use_taper = false;
    sfe_result_t nt;
    TEST_CHECK(sfe_run(&c2, &nt), "no-taper run");
    TEST_CHECK(full.taper_ticks > 0 && nt.taper_ticks == 0, "taper ran only when enabled");
    float d = 0;
    for (int z = 0; z < 3; z++) d += k_cmp(full.ramp_rms_c[z], nt.ramp_rms_c[z]) + k_cmp(full.final_entry_overshoot_c[z], nt.final_entry_overshoot_c[z]);
    TEST_CHECK(d > 1e-3f, "the taper changes the result");

    c2 = cfg; c2.use_phase3b = false;
    sfe_result_t n3;
    TEST_CHECK(sfe_run(&c2, &n3), "no-3b run");
    TEST_CHECK(full.phase3b_ticks > 0 && n3.phase3b_ticks == 0, "Phase-3b correction ran only when enabled");
    d = 0;
    for (int z = 0; z < 3; z++) d += k_cmp(full.ramp_rms_c[z], n3.ramp_rms_c[z]) + k_cmp(full.final_entry_overshoot_c[z], n3.final_entry_overshoot_c[z]);
    TEST_CHECK(d > 1e-3f, "Phase-3b changes the result");

    c2 = cfg; c2.seed_on_membership = false;
    sfe_result_t ns;
    TEST_CHECK(sfe_run(&c2, &ns), "no-reseed run");
    TEST_CHECK(full.membership_reseeds > 0 && ns.membership_reseeds == 0, "membership re-seed ran only when enabled");
    d = 0;
    for (int z = 0; z < 3; z++) d += k_cmp(full.ramp_rms_c[z], ns.ramp_rms_c[z]) + k_cmp(full.final_entry_overshoot_c[z], ns.final_entry_overshoot_c[z]) +
                                     k_cmp(full.ramp_max_err_c[z], ns.ramp_max_err_c[z]) + k_cmp(full.dwell_offset_c[z], ns.dwell_offset_c[z]);
    d += (float)fabs(full.energy_kwh - ns.energy_kwh);
    // The only membership edge in a standard profile is tick 0 (neighbour set empty -> full) where sp == ambient, so u_ff == 0 and
    // the bumpless seed is a no-op: the result is identical. A differing result needs a mid-run membership change (a zone dropping
    // out), which this evaluator does not script; plan sec 7.4 lists it for S4.
    TEST_CHECK(d < 1e-4f, "the tick-0 membership re-seed is bumpless (u_ff = 0 there): identical result with and without it");

    // ramp lock zeroes the FF climb term: an under-modelled plant (FF K 3x too high, zero PID gains) falls behind
    onenode_cfg(&cfg, 300.0f, 0.0f);
    cfg.zone[0].pid.kp = 0.0f; cfg.zone[0].pid.ki = 0.0f;
    cfg.zone[0].ff_enabled = true; cfg.zone[0].ff_k_dc = 3600.0f; cfg.zone[0].ff_tau_s = 1500.0f; cfg.zone[0].ff_dead_time_s = 30.0f;
    cfg.ramp_lock_band_c = 25.0f;
    sfe_result_t lk;
    TEST_CHECK(sfe_run(&cfg, &lk), "ramp-lock run");
    TEST_CHECK(lk.ramp_lock_s > 600.0f, "the ramp lock engaged");
    TEST_CHECK(lk.locked_ff_climb_ticks == 0, "no FF climb on ramp-locked ticks (firmware zeroes target_rate)");
}

// ---- ramp_assist (auto-stretch, arrival gate, dwell lock) through the real profile_executor_ramp_assist.c -----------------
static int g_ra_info_ticks, g_ra_stretch_ticks, g_ra_arrival_ticks;
static void ra_info_trace_cb(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES],
                             const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    (void)ctx; (void)t_s; (void)sp; (void)rd; (void)duty; (void)relay;
    const sfe_tick_info_t *ti = sfe_tick_info();
    if (ti->valid) g_ra_info_ticks++;
    if (ti->stretched) g_ra_stretch_ticks++;
    if (ti->arrival_waiting) g_ra_arrival_ticks++;
}
static void test_ramp_assist(void)
{
    TEST_SECTION("ramp_assist: auto-stretch and the arrival gate are live and bounded; off = the old freeze-only run");
    sfe_cfg_t cfg;
    onenode_cfg(&cfg, 300.0f, 1200.0f);
    cfg.zone[0].pid.kp = 0.0015f; cfg.zone[0].pid.ki = 0.000004f; /* weak feedback: the zone climbs, but slower than the schedule */
    cfg.zone[0].ff_enabled = true; cfg.zone[0].ff_k_dc = 1500.0f; cfg.zone[0].ff_tau_s = 1500.0f; cfg.zone[0].ff_dead_time_s = 30.0f; /* K 1.25x too high (true 1200), no feedback: the zone lags and never catches up */
    cfg.ramp_lock_band_c = 25.0f;
    sfe_cfg_t off = cfg;
    TEST_CHECK(!off.ramp_assist, "sfe_cfg_default leaves ramp_assist off (the S3 pins are freeze-only)");
    sfe_result_t r_off;
    TEST_CHECK(sfe_run(&off, &r_off), "freeze-only run");
    TEST_CHECK(r_off.stretch_s == 0.0f && r_off.arrival_wait_s == 0.0f && r_off.dwell_lock_s == 0.0f, "no ramp_assist counters move with ramp_assist off");
    TEST_CHECK(!sfe_tick_info()->valid, "no tick info with ramp_assist off");

    sfe_cfg_t on = cfg;
    on.ramp_assist = true;
    on.trace = ra_info_trace_cb;
    g_ra_info_ticks = g_ra_stretch_ticks = g_ra_arrival_ticks = 0;
    sfe_result_t r_on;
    TEST_CHECK(sfe_run(&on, &r_on), "ramp_assist run");
    printf("  ramp_assist on: total %.0f s (freeze-only %.0f s), ramp lock %.0f s, stretch %.0f s, dwell lock %.0f s, arrival wait %.0f s, timed_out %d/%d\n",
           r_on.total_s, r_off.total_s, r_on.ramp_lock_s, r_on.stretch_s, r_on.dwell_lock_s, r_on.arrival_wait_s, r_on.timed_out, r_off.timed_out);
    TEST_CHECK(g_ra_info_ticks > 0, "tick info is published every tick of a ramp_assist run");
    TEST_CHECK(r_on.stretch_s > 0.0f && g_ra_stretch_ticks > 0, "a lagging zone is stretched (the real ramp_assist_stretch_rate_c_per_s ran)");
    TEST_CHECK(r_on.stretch_s <= r_on.ramp_lock_s + 1.0f, "a stretch happens only while the lock is held");
    TEST_CHECK(r_on.total_s - r_on.arrival_wait_s <= r_off.total_s + 1.0f, "without the arrival wait, stretching never makes the run longer than freezing");
    TEST_CHECK(r_on.locked_ff_climb_ticks == 0, "no FF climb on locked ticks that are not stretched");
    TEST_CHECK(r_on.arrival_wait_s > 0.0f && g_ra_arrival_ticks > 0, "the arrival gate holds the dwell timer while the zone is short of the target (real arrival_gate_tick)");

    /* the firmware's dwell lock is unconditional (not part of ramp_assist): cfg.dwell_lock switches it on for a freeze-only run */
    sfe_cfg_t dl = cfg, dn = cfg;
    dl.ramp_lock_band_c = dn.ramp_lock_band_c = 3.0f; /* a tight band: the zone dips below it again during the dwell */
    dl.dwell_lock = true;
    sfe_result_t r_dl, r_dn;
    TEST_CHECK(sfe_run(&dl, &r_dl) && sfe_run(&dn, &r_dn), "dwell-lock runs (freeze-only)");
    printf("  dwell lock (band 3 C, freeze-only): on: total %.0f s, dwell lock %.0f s, ramp lock %.0f s; off: total %.0f s, dwell lock %.0f s\n", r_dl.total_s, r_dl.dwell_lock_s, r_dl.ramp_lock_s, r_dn.total_s, r_dn.dwell_lock_s);
    TEST_CHECK(r_dn.dwell_lock_s == 0.0f, "dwell_lock off: a dwell is never frozen (S3 pins)");
    TEST_CHECK(r_dl.dwell_lock_s > 0.0f, "dwell_lock on: the dwell timer freezes while a zone reads more than the band below the target");
    TEST_CHECK(r_dl.total_s > r_dn.total_s, "the frozen dwell makes the firing longer");
}

// ---- stretch cap (owner 2026-12-14): never faster than commanded, gap kept inside guard 4's limit, and it still advances ----
static float g_cap_max_rate;
static int g_cap_zero_ticks;
static void cap_trace_cb(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES],
                         const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    (void)ctx; (void)t_s; (void)sp; (void)rd; (void)duty; (void)relay;
    const sfe_tick_info_t *ti = sfe_tick_info();
    if (ti->stretched && ti->stretch_rate_c_per_s > g_cap_max_rate) g_cap_max_rate = ti->stretch_rate_c_per_s;
    if (ti->stretched && ti->stretch_rate_c_per_s == 0.0f) g_cap_zero_ticks++;
}
static void test_stretch_cap(void)
{
    TEST_SECTION("stretch cap: rate <= commanded, gap <= guard-4 limit - 2 C, target still advances (falling-rate plant)");
    /* ramp_assist_stretch_target_c, the executor's and the sim's one advance rule */
    TEST_CHECK_NEAR(ramp_assist_stretch_target_c(500.0f, 1.0f, 0.2f, 0.1f, 1.0f, INFINITY), 500.1f, 1e-4f, "rate clamp: a stretch rate above the commanded rate advances at the commanded rate");
    TEST_CHECK_NEAR(ramp_assist_stretch_target_c(500.0f, 1.0f, 0.05f, 0.1f, 1.0f, INFINITY), 500.05f, 1e-4f, "a slower stretch rate is kept");
    TEST_CHECK_NEAR(ramp_assist_stretch_target_c(500.0f, 1.0f, 0.1f, 0.1f, 1.0f, 500.04f), 500.04f, 1e-4f, "heating: the target is held at the gap cap");
    TEST_CHECK_NEAR(ramp_assist_stretch_target_c(500.0f, 1.0f, 0.1f, 0.1f, 1.0f, 480.0f), 500.0f, 1e-4f, "heating: a cap below the target never moves it back");
    TEST_CHECK_NEAR(ramp_assist_stretch_target_c(500.0f, -1.0f, 0.1f, 0.1f, 1.0f, 480.0f), 499.9f, 1e-4f, "cooling: the cap does not apply");
    TEST_CHECK_NEAR(ramp_assist_stretch_gap_cap_c(900.0f, 0.0f, 25.0f, 0.0f), 928.0f, 1e-4f, "gap cap = actual + (lock band + 5) - 2 = actual + 28");
    TEST_CHECK_NEAR(ramp_assist_stretch_gap_cap_c(900.0f, 40.0f, 25.0f, 0.0f), 938.0f, 1e-4f, "a wider configured guard-4 band raises the cap");
    TEST_CHECK_NEAR(ramp_assist_stretch_gap_cap_c(900.0f, 0.0f, 25.0f, 30.0f), 928.0f, 1e-4f, "an offset up to 30 C is already in guard 4's band: no change");
    TEST_CHECK_NEAR(ramp_assist_stretch_gap_cap_c(900.0f, 0.0f, 25.0f, 40.0f), 918.0f, 1e-4f, "an offset of 40 C (guard 4 adds at most 30) lowers the cap by the 10 C excess");
    TEST_CHECK_NEAR(ramp_assist_stretch_gap_cap_c(900.0f, 0.0f, 25.0f, -5.0f), 928.0f, 1e-4f, "a negative offset counts 0");
    TEST_CHECK_NEAR(ramp_assist_stretch_gap_cap_c(900.0f, 0.0f, 25.0f, NAN), 928.0f, 1e-4f, "a NaN offset counts 0");
    {   /* ramp_assist_stretch_cap_c: the min over lagging zones with a valid reading (the executor's and the sim's one loop) */
        const float act[3] = {900.0f, 800.0f, 700.0f}, cfg0[3] = {0, 0, 0}, bnd[3] = {25, 25, 25}, off[3] = {0, 0, 0};
        TEST_CHECK_NEAR(ramp_assist_stretch_cap_c(0x7, 0x7, 3, act, cfg0, bnd, off), 728.0f, 1e-4f, "cap = the lowest lagging zone (the last one here)");
        const float act2[3] = {700.0f, 800.0f, 900.0f};
        TEST_CHECK_NEAR(ramp_assist_stretch_cap_c(0x7, 0x7, 3, act2, cfg0, bnd, off), 728.0f, 1e-4f, "cap = the lowest lagging zone (the first one here)");
        TEST_CHECK_NEAR(ramp_assist_stretch_cap_c(0x6, 0x7, 3, act2, cfg0, bnd, off), 828.0f, 1e-4f, "a zone that is not lagging does not set the cap");
        TEST_CHECK_NEAR(ramp_assist_stretch_cap_c(0x7, 0x6, 3, act2, cfg0, bnd, off), 828.0f, 1e-4f, "a zone without a valid reading does not set the cap");
        TEST_CHECK(isinf(ramp_assist_stretch_cap_c(0x1, 0x6, 3, act2, cfg0, bnd, off)), "no lagging zone with a valid reading: no cap (INFINITY)");
        const float off40[3] = {0, 40.0f, 0};
        TEST_CHECK_NEAR(ramp_assist_stretch_cap_c(0x7, 0x7, 3, act2, cfg0, bnd, off40), 728.0f, 1e-4f, "per-zone offset 40 on the second zone: 800 + 28 - 10 = 818 against 728, min stays 728");
        const float act3[3] = {800.0f, 800.0f, 800.0f}, off41[3] = {0, 0, 40.0f};
        TEST_CHECK_NEAR(ramp_assist_stretch_cap_c(0x7, 0x7, 3, act3, cfg0, bnd, off41), 818.0f, 1e-4f, "the zone with offset 40 sets the cap: 800 + 28 - 10");
    }

    sfe_cfg_t cfg;
    onenode_cfg(&cfg, 1100.0f, 600.0f);
    cfg.plant.zone[0].plant.thermal_mass_j_per_c = 7500.0f;
    cfg.seg[0].rate_c_per_hr = 300.0f; /* the plant's achievable rate falls from 1440 C/h cold to 300 C/h at about 970 C, then to zero at 1220 C */
    cfg.ramp_lock_band_c = 25.0f;
    cfg.ramp_assist = true;
    cfg.trace = cap_trace_cb;
    g_cap_max_rate = 0.0f;
    g_cap_zero_ticks = 0;
    sfe_result_t r;
    TEST_CHECK(sfe_run(&cfg, &r), "power-limited stretch run");
    printf("  stretch %.0f s, advance %.1f C, max gap %.2f C, max stretch rate %.1f C/h, reached_peak %d, timed_out %d\n", r.stretch_s, r.stretch_adv_c, r.stretch_max_gap_c,
           g_cap_max_rate * 3600.0f, r.reached_peak, r.timed_out);
    TEST_CHECK(r.stretch_s > 0.0f, "the kiln lags and the stretch engages");
    TEST_CHECK(r.stretch_adv_c > 1.0f, "the stretch advances the target (it is not a freeze)");
    TEST_CHECK(r.stretch_max_gap_c <= 28.0f + 0.05f, "the setpoint-to-slowest-zone gap during a stretch stays within guard 4's limit - 2 C");
    {   /* a kiln that stalls short of the target: the gap reaches the cap, the target holds, and the reported target rate is 0 on those ticks */
        sfe_cfg_t st = cfg;
        st.zone[0].pid.kp = cfg.zone[0].pid.kp;
        st.plant.zone[0].plant.heater_power_w = 2300.0f; /* equilibrium 940 C, target 1100 C */
        g_cap_zero_ticks = 0;
        sfe_result_t r2;
        TEST_CHECK(sfe_run(&st, &r2), "stalling-kiln stretch run");
        printf("  stalling kiln: stretch %.0f s, advance %.1f C, max gap %.2f C, capped zero-rate ticks %d\n", r2.stretch_s, r2.stretch_adv_c, r2.stretch_max_gap_c, g_cap_zero_ticks);
        TEST_CHECK(g_cap_zero_ticks > 0, "a capped stretch tick (zero advance) reports a target rate of 0 (feedforward and guard 1 see the real rise)");
        TEST_CHECK(r2.stretch_max_gap_c <= 28.0f + 0.05f, "the stalling kiln's stretch gap stays within guard 4's limit - 2 C too");
    }
    TEST_CHECK(g_cap_max_rate * 3600.0f <= 300.5f /* float noise of (new - old) at 1000 C */, "the stretch rate never exceeds the commanded ramp rate");
}

// ---- small guards ----------------------------------------------------------------------------------------------
static bool g_nested_ran, g_nested_ok;
static void nested_trace_cb(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES],
                            const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    (void)t_s; (void)sp; (void)rd; (void)duty; (void)relay;
    if (g_nested_ran) return;
    g_nested_ran = true;
    sfe_result_t inner;
    g_nested_ok = sfe_run((const sfe_cfg_t *)ctx, &inner);
}

// ---- CL-03 no-progress bound in the closed loop -------------------------------------------------------------------
static void cool_cfg(sfe_cfg_t *cfg, float hold_target_c, bool wait)
{
    onenode_cfg(cfg, 800.0f, 0.0f);
    cfg->plant.zone[0].plant.thermal_mass_j_per_c = 1000.0f; /* tau 400 s: the kiln settles in the sim's time budget */
    cfg->ramp_lock_band_c = 25.0f;
    cfg->ramp_assist = true;
    cfg->cool_hold_wait = wait;
    cfg->n_seg = 2;
    cfg->seg[0] = (sfe_seg_t){ .rate_c_per_hr = 600.0f, .target_c = 800.0f, .hold_s = 0.0f };
    cfg->seg[1] = (sfe_seg_t){ .rate_c_per_hr = 200000.0f, .target_c = hold_target_c, .hold_s = 1200.0f }; /* a step down (2 s ramp) to the hold target: the kiln free-cools to it */
}

static void test_cool_hold_wait(void)
{
    TEST_SECTION("CL-03 bound closed loop: a hold target the kiln reaches waits only until it is there, one it cannot reach starts after the kiln stops cooling");
    sfe_cfg_t a, b;
    sfe_result_t ra, rb, rc;
    cool_cfg(&a, 600.0f, false);
    cool_cfg(&b, 600.0f, true);
    TEST_CHECK(sfe_run(&a, &ra) && sfe_run(&b, &rb), "reachable target: both runs complete");
    printf("  reachable 600 C hold: without the wait %.0f s (timed_out %d), with it %.0f s (timed_out %d), cool wait %.0f s\n", ra.total_s, ra.timed_out, rb.total_s, rb.timed_out, rb.cool_wait_s);
    TEST_CHECK(!ra.timed_out && !rb.timed_out, "neither run hits the run cap");
    TEST_CHECK(rb.cool_wait_s > 60.0f && rb.cool_wait_s < 1800.0f, "the descending dwell waits for the kiln to cool (CL-03), and the bound does not cut it: the kiln was still falling");
    TEST_CHECK(rb.total_s - ra.total_s > 0.9f * rb.cool_wait_s, "the wait delays the schedule by at least itself (the hold is timed at temperature); the run without the bound modelled never waited at all");
    cool_cfg(&b, -30.0f, true); /* below ambient (20 C): the kiln flattens at ambient, 50 C above the target and 25 C outside the band */
    TEST_CHECK(sfe_run(&b, &rc), "unreachable target: the run completes");
    printf("  unreachable -30 C hold: total %.0f s (timed_out %d), cool wait %.0f s\n", rc.total_s, rc.timed_out, rc.cool_wait_s);
    TEST_CHECK(!rc.timed_out, "the run ends by its schedule, not at the run cap");
    TEST_CHECK(rc.cool_wait_s > 1800.0f, "the wait lasted at least the 30 min window after the kiln flattened");
    TEST_CHECK(rc.total_s > rc.cool_wait_s + 1190.0f, "after the bound ended the wait the 20 min hold was timed in full");
}

static void test_guards_and_defaults(void)
{
    TEST_SECTION("re-entry guard, degenerate bootstrap, firmware defaults");
    sfe_cfg_t cfg;
    onenode_cfg(&cfg, 60.0f, 0.0f);
    cfg.trace = nested_trace_cb;
    cfg.trace_ctx = &cfg;
    g_nested_ran = false; g_nested_ok = true;
    sfe_result_t r;
    TEST_CHECK(sfe_run(&cfg, &r), "outer run ok");
    TEST_CHECK(g_nested_ran && !g_nested_ok, "a nested sfe_run is refused (not re-entrant)");
    sfe_zone_t z;
    sfe_bootstrap_zone(20.0f, &z);
    TEST_CHECK(isfinite(z.pid.kp) && z.pid.kp > 0.0f && isfinite(z.pid.ki), "bootstrap gains finite at max_temp = 20 C");
    sfe_cfg_default(&cfg);
    TEST_CHECK(cfg.ramp_lock_band_c == 25.0f, "ramp lock defaults to the firmware's 25 C");
    sfe_cfg_sweep_compat(&cfg);
    TEST_CHECK(cfg.ramp_lock_band_c == 0.0f, "sweep-compat turns it off");
}

// ---- bootstrap PI --------------------------------------------------------------------------------------------
// Plan sec 2.1: zones that were never tuned run bootstrap PI (Kp = 1/(0.1 (Tmax-20)), Ti = 1 h) through the normal
// firing machinery (ramp lock, guards, load cap apply) up to the checkpoint T_cp = T_amb + 0.75 (T_test - T_amb)
// = 834 C on the 1300 C kiln, where gains from the checkpoint model take over. Checked here on the M1 bring-up
// schedule up to T_cp (candle 80 C/h to 120 C, 60 min, 150 C/h to 834 C, 45 min checkpoint hold), ramp lock 25 C.
//
// FINDING (first S3 pass blamed "plant ripple"; that was wrong): with pid_range_c = 25 C and Kp = 0.0078 the duty at
// the range edge is 0.195, BELOW the hold duty (0.5-0.8), and pid.c clears the integral outside the range (CL-04),
// so the integral never builds: the loop limit-cycles (42 C peak-to-peak at the 834 C hold, 34% of ticks out of
// band, -19 C mean offset). The same gains with a wide range show 2.4 C p-p and no offset. Three fixes were
// measured (printed below); (d), a widened pid_range_c AND Kp = 1/(0.04 span).
//
// MEASURED on the default set (big_uncoupled, big_dead_time_x2, big_top_loss_x1p5, big_uneven_power70; the last two are
// asymmetric), T_cp 834 C; lag = worst smoothed lag, over = worst smoothed overshoot, p-p = reading swing in the last
// 30 min of the hold:
//   plan (25 C range, Kp 0.0078)  lag 38 C, p-p 44 C, 17% of ticks out of band          -> limit cycle
//   (a) wide range                lag <= 25 C, overshoot up to 27 C (integral windup: Ti 1 h vs a 5 h ramp at a P-only
//                                 lag of 22 C; 32 C on rad60/load_3x), p-p 12-16 C
//   (b) re-seed on re-entry       same as (a) wherever the error never leaves the range; 28 C lag and -23 C short on
//                                 the uneven-power preset; p-p up to 30 C
//   (c) Kp 1/25, range 25 C       lag <= 25 C, no windup, but p-p 33-48 C (too much gain for a 60 s window + delay)
//   (e) wide range + Kp 1/25      p-p 37-52 C (same too-high-gain limit cycle)
//   (d) wide range + Kp 1/(0.04 span) = 1/51 per C: lag <= 14 C, overshoot <= 15 C, p-p <= 7 C, end error <= 15 C.
// (d) is RECOMMENDED (decision pending coordinator, plan sec 10): two constants changed (range, Kp), nothing in pid.c.
//
// "Safely" for the default (provisional) bootstrap: smoothed lag inside the 25 C band, no run-away (smoothed overshoot <= 20 C, no raw
// reading more than 20 C over T_cp), tick-to-tick rate below the S8 guard default (33.3 C/min), finishes inside the
// 16 h cap, ends within 20 C of T_cp (smoothed), hold peak-to-peak <= 10 C. Thermal guards are not linked here (S4
// links thermal_guard.c, plan sec 7.4).
typedef struct {
    float s8_win; int s8_trips;
    float raw_lag, raw_over, under_sm, over_sm, over_peak, rate, total_h, lock_h, end_err[SFE_MAX_ZONES], hold_pp, hold_out_frac, hold_mean_err;
    bool ok, timed_out;
    int nz;
} boot_res_t;

static boot_res_t bootstrap_run(const char *name, sfe_boot_variant_t v, float t_cp)
{
    boot_res_t b;
    memset(&b, 0, sizeof(b));
    sfe_cfg_t cfg;
    sfe_cfg_default(&cfg);
    TEST_CHECK(sim_kiln_preset_by_name(name, &cfg.plant), "preset exists");
    sfe_bootstrap_apply(&cfg, SIM_KILN_BIG_MAX_TEMP_C, v);
    cfg.n_seg = 2;
    cfg.seg[0] = (sfe_seg_t){ .rate_c_per_hr = 80.0f, .target_c = 120.0f, .hold_s = 3600.0f };
    cfg.seg[1] = (sfe_seg_t){ .rate_c_per_hr = 150.0f, .target_c = t_cp, .hold_s = 2700.0f };
    cfg.trace = trace_cb;
    memset(&g_tr, 0, sizeof(g_tr));
    sfe_result_t r;
    b.ok = sfe_run(&cfg, &r);
    TEST_CHECK(b.ok, "run");
    TEST_CHECK(!g_tr.overflow, "trace buffer large enough (TRACE_MAX)");
    b.nz = r.zone_count;
    b.under_sm = r.max_under_smoothed_c;
    b.raw_lag = r.max_under_setpoint_c;
    b.raw_over = r.max_over_setpoint_c;
    b.over_sm = r.max_over_smoothed_c;
    b.over_peak = -1e9f;
    for (int i = 0; i < r.zone_count; i++) if (r.max_reading_c[i] - t_cp > b.over_peak) b.over_peak = r.max_reading_c[i] - t_cp;
    b.rate = r.max_rate_c_per_min;
    b.s8_win = r.s8_window_max_c_per_min; b.s8_trips = r.s8_trips;
    b.total_h = r.total_s / 3600.0f;
    b.lock_h = r.ramp_lock_s / 3600.0f;
    b.timed_out = r.timed_out || r.plant_substep_capped;
    for (int i = 0; i < r.zone_count; i++) b.end_err[i] = r.final_smoothed_err_c[i];
    // the checkpoint hold = the last 2700 s of the run; zone 0 and the worst zone
    long n0 = g_tr.n - 2700;
    if (n0 < 0) n0 = 0;
    long out_n = 0; double sum = 0; long cnt = 0;
    for (int z = 0; z < r.zone_count; z++) {
        float mx = -1e9f, mn = 1e9f;
        for (long k = n0 + 900; k < g_tr.n; k++) {   // skip the first 15 min of the hold
            float rd = g_tr.rd[k][z];
            if (rd > mx) mx = rd;
            if (rd < mn) mn = rd;
            if (fabsf(rd - g_tr.sp[k]) > 25.0f) out_n++;
            sum += rd - g_tr.sp[k]; cnt++;
        }
        if (mx - mn > b.hold_pp) b.hold_pp = mx - mn;
    }
    b.hold_out_frac = cnt ? (float)out_n / (float)cnt : 0.0f;
    b.hold_mean_err = cnt ? (float)(sum / (double)cnt) : 0.0f;
    return b;
}

static void bootstrap_print(const char *name, const char *vn, const boot_res_t *b)
{
    printf("  %-20s %-10s total %.1f h lock %.1f h | lag %.1f/raw %.1f over %.1f/raw %.1f above T_cp %.1f | rate %.1f (S8 win %.1f trips %d) | hold p-p %.1f out-of-band %.0f%% mean err %.1f | end err %.1f\n",
           name, vn, (double)b->total_h, (double)b->lock_h, (double)b->under_sm, (double)b->raw_lag, (double)b->over_sm, (double)b->raw_over, (double)b->over_peak,
           (double)b->rate, (double)b->s8_win, b->s8_trips, (double)b->hold_pp, (double)(100.0f * b->hold_out_frac), (double)b->hold_mean_err, (double)b->end_err[0]);
}

static void bootstrap_check(const char *name, const boot_res_t *b, float pp_max)
{
    (void)name;
    TEST_CHECK(!b->timed_out && b->total_h <= 16.0f, "finishes inside the 16 h cap");
    TEST_CHECK(b->under_sm <= 25.0f, "smoothed lag inside the 25 C band");
    TEST_CHECK(b->over_sm <= 20.0f, "no run-away: smoothed overshoot <= 20 C");
    TEST_CHECK(b->over_peak <= 20.0f, "no raw reading more than 20 C over T_cp");
    TEST_CHECK(b->s8_trips == 0, "S8 as SaftyFW runs it (60 s window average, rising only, 2 consecutive windows over 33.3 C/min) does not trip");
    for (int i = 0; i < b->nz; i++) TEST_CHECK(fabsf(b->end_err[i]) <= 20.0f, "within 20 C of T_cp (smoothed) at the end of the hold");
    TEST_CHECK(b->hold_pp <= pp_max, "no limit cycle in the checkpoint hold (p-p bound per variant)");
}

static void test_bootstrap_pi(void)
{
    TEST_SECTION("bootstrap PI up to T_cp = 834 C: options a..f for the pid_range_c limit cycle, then decision A (adaptive) and the S3 recommendation");
    static const char *k_vn[] = { "plan(25C)", "a:wide", "b:reseed", "c:Kp1/25", "d:wide+50", "e:wide+25", "f:reseed+50", "A:adapt", "A_rec" };
    static const char *k_default_set[] = { "big_uncoupled", "big_dead_time_x2", "big_top_loss_x1p5", "big_uneven_power70" };
    static const char *k_full_set[] = { "big_coupling_medium", "big_rad60", "big_load_3x", "big_coupling_vstrong", "big_underpowered_top" };
    boot_res_t plan_res = bootstrap_run("big_top_loss_x1p5", SFE_BOOT_PLAN, 834.0f);
    bootstrap_print("big_top_loss_x1p5", k_vn[0], &plan_res);
    TEST_CHECK(plan_res.hold_pp > 25.0f && plan_res.hold_out_frac > 0.1f, "the plan's 25 C range limit-cycles (this is why a fix is needed)");
    for (size_t c = 0; c < sizeof(k_default_set) / sizeof(k_default_set[0]); c++) {
        for (int v = SFE_BOOT_WIDE_RANGE; v <= SFE_BOOT_RESEED_KP50; v++) {   // options a..f (the table in plan sec 10)
            boot_res_t b = bootstrap_run(k_default_set[c], (sfe_boot_variant_t)v, 834.0f);
            bootstrap_print(k_default_set[c], k_vn[v], &b);
        }
        boot_res_t d = bootstrap_run(k_default_set[c], SFE_BOOT_DEFAULT, 834.0f);   // what sfe_bootstrap_zone() builds
        bootstrap_print(k_default_set[c], "DEFAULT", &d);
        bootstrap_check(k_default_set[c], &d, 10.0f);   // the decided default: hold p-p back at 10 C (the 30 C loosening for A hid a decaying ring on dead_time_x2)
        boot_res_t ra = bootstrap_run(k_default_set[c], SFE_BOOT_ADAPT, 834.0f);   // A and REC: measurements only
        bootstrap_print(k_default_set[c], "A", &ra);
        boot_res_t rec = bootstrap_run(k_default_set[c], SFE_BOOT_ADAPT_REC, 834.0f);
        bootstrap_print(k_default_set[c], "ADAPT_REC", &rec);

    }
    if (getenv("KILN_SIM_FULL")) {
        for (size_t c = 0; c < sizeof(k_full_set) / sizeof(k_full_set[0]); c++) {
            boot_res_t b = bootstrap_run(k_full_set[c], SFE_BOOT_DEFAULT, 834.0f);
            bootstrap_print(k_full_set[c], "default", &b);
            bootstrap_check(k_full_set[c], &b, 10.0f);
        }
    }
}

// ---- online gain adaptation (sfe_adapt_t): mechanics, not tuning quality ---------------------------------------------------
static void adapt_cfg(sfe_cfg_t *cfg, const char *preset)
{
    sfe_cfg_default(cfg);
    TEST_CHECK(sim_kiln_preset_by_name(preset, &cfg->plant), "preset exists");
    sfe_bootstrap_apply(cfg, SIM_KILN_BIG_MAX_TEMP_C, SFE_BOOT_ADAPT);
    cfg->n_seg = 2;
    cfg->seg[0] = (sfe_seg_t){ .rate_c_per_hr = 80.0f, .target_c = 120.0f, .hold_s = 3600.0f };
    cfg->seg[1] = (sfe_seg_t){ .rate_c_per_hr = 150.0f, .target_c = 400.0f, .hold_s = 600.0f };
}

typedef struct { long n; unsigned hash; } par_trace_t;
static void par_trace_cb(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES], const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    par_trace_t *t = (par_trace_t *)ctx;
    unsigned b;
    (void)t_s; (void)sp; (void)rd; (void)relay;
    memcpy(&b, &duty[0], sizeof(b));
    t->hash = (t->hash ^ b) * 16777619u;
    t->n++;
}

static void test_adaptation(void)
{
    TEST_SECTION("online gain adaptation: warm-up tangent, cold-start kick, same code on every kiln");
    const float kp_d = BT_KP_D;
    // 1. a big kiln: the tangent estimate lands within a factor of the true k' and Kp stays at the common start value
    sfe_cfg_t cfg; sfe_result_t r;
    adapt_cfg(&cfg, "big_uncoupled");
    float full = 0.0f, k_true = bt_k_truth(&cfg.plant, &full);
    TEST_CHECK(sfe_run(&cfg, &r), "adaptive run (big)");
    TEST_CHECK(r.adapt_k_est[0] > 0.4f * k_true && r.adapt_k_est[0] < 1.6f * k_true, "k' tangent estimate within 0.4..1.6 of the plant's k' (big kiln)");
    TEST_CHECK_NEAR(r.adapt_kp_final[0], kp_d, 1e-6, "big kiln keeps the common start Kp (1/(k' 300) is above it)");
    // 2. the fastest small kiln: the SAME code lowers Kp well below the start value, after the warm-up
    sfe_cfg_t cs; sfe_result_t rs;
    adapt_cfg(&cs, "small_tau15");
    float k_small = bt_k_truth(&cs.plant, &full);
    TEST_CHECK(k_small > 5.0f * k_true, "small_tau15 has a much larger k' than the big kiln");
    TEST_CHECK(sfe_run(&cs, &rs), "adaptive run (small_tau15)");
    TEST_CHECK(rs.adapt_k_est[0] > 0.4f * k_small && rs.adapt_k_est[0] < 1.6f * k_small, "k' tangent estimate within 0.4..1.6 of the plant's k' (small kiln)");
    TEST_CHECK(rs.adapt_kp_final[0] < 0.3f * kp_d, "small kiln: Kp cut to under 0.3 x the start value");
    TEST_CHECK(rs.adapt_kp_changes >= 1, "a Kp change happened (bumpless re-seed)");
    // 3. adaptation off = fixed gains: no estimate, Kp unchanged, and a different closed-loop result than with it
    sfe_cfg_t co = cs; memset(&co.adapt, 0, sizeof(co.adapt));
    sfe_result_t ro;
    TEST_CHECK(sfe_run(&co, &ro), "fixed-gain run (small_tau15)");
    TEST_CHECK(ro.adapt_k_est[0] == 0.0f && ro.adapt_kp_changes == 0, "no estimate and no Kp change without the adapt flags");
    TEST_CHECK(fabsf(ro.max_over_setpoint_c - rs.max_over_setpoint_c) > 2.0f, "the adaptation changes the result on the fast kiln");
    TEST_CHECK(ro.s8_trips > 0 && ro.s8_window_max_c_per_min > SFE_S8_LIMIT_C_PER_MIN, "fixed gains limit-cycle on the fast kiln and the S8 window metric sees it");
    // 4. cold-start kick from a deliberately low fixed start gain raises Kp early on a slow kiln
    sfe_cfg_t ck; sfe_result_t rk;
    adapt_cfg(&ck, "big_uncoupled");
    for (int i = 0; i < ck.plant.zone_count; i++) { ck.zone[i].pid.kp = 0.002f; ck.zone[i].pid.ki = 0.002f / 3600.0f; }
    ck.adapt.flags = SFE_AD_TANGENT | SFE_AD_KICK | SFE_AD_UNWIND | SFE_AD_EST_IN_LOCK;
    ck.adapt.kp_start = 0.002f; ck.adapt.kp_min = 0.0007f; ck.adapt.kp_max = 0.0195f; ck.adapt.horizon_s = 450.0f; ck.adapt.unwind_frac = 0.5f;
    TEST_CHECK(sfe_run(&ck, &rk), "kick run");
    TEST_CHECK(rk.adapt_kp_first_up_s[0] > 0.0f && rk.adapt_kp_first_up_s[0] < 600.0f, "first upward Kp change within 10 min of the start");
    TEST_CHECK(rk.adapt_kp_final[0] > 2.0f * 0.002f, "Kp raised to at least twice the start value");
    TEST_CHECK(rk.adapt_kp_final[0] <= 0.0195f + 1e-6f, "Kp never above the cap");
    // 4b. the decided default is the adaptive bootstrap with the full unwind; unwinding changes the dwell entry
    sfe_cfg_t cd; sfe_cfg_default(&cd);
    TEST_CHECK(sim_kiln_preset_by_name("big_uncoupled", &cd.plant), "preset");
    sfe_bootstrap_apply(&cd, SIM_KILN_BIG_MAX_TEMP_C, SFE_BOOT_DEFAULT);
    // The cfg fields must equal the module's compiled constants: that equality is what routes the DEC config through
    // autotune_boot_pi.c (sim_firing_eval.c adapt_init); the module, not these fields, then drives the gains.
    TEST_CHECK(cd.adapt.flags == (SFE_AD_TANGENT | SFE_AD_UNWIND | SFE_AD_TI_SCALE | SFE_AD_COLD_CAP) && cd.adapt.horizon_s == BOOT_PI_HORIZON_S &&
               cd.adapt.unwind_frac == BOOT_PI_UNWIND_FRAC && cd.adapt.ti_ref_k == BOOT_PI_TI_REF_K && cd.adapt.ti_floor_s == BOOT_PI_TI_FLOOR_S &&
               cd.adapt.cold_cap == BOOT_PI_COLD_CAP && cd.adapt.ti_s == BOOT_PI_TI_S && cd.adapt.up_step_max == BOOT_PI_UP_STEP,
               "SFE_BOOT_DEFAULT = tangent + 0.3 unwind + Ti scaling + cold cap, horizon 450 s (plan sec 10), equal to the module constants");
    sfe_cfg_t cu = cfg; cu.adapt.flags = SFE_AD_TANGENT;   // no unwind
    sfe_result_t ru;
    TEST_CHECK(sfe_run(&cu, &ru), "no-unwind run");
    TEST_CHECK(fabsf(ru.final_entry_overshoot_c[0] - r.final_entry_overshoot_c[0]) > 1.0f || fabsf(ru.dwell_offset_c[0] - r.dwell_offset_c[0]) > 1.0f,
               "the ramp-to-hold unwind changes the dwell entry");
    // 4c. add-ons: each one acts through its own counter (and only when its flag is set)
    sfe_cfg_t cr; sfe_result_t rr;
    adapt_cfg(&cr, "small_tau30");
    cr.adapt.flags |= SFE_AD_RATE;
    TEST_CHECK(sfe_run(&cr, &rr), "rate-limiter run");
    TEST_CHECK(rr.adapt_rate_clamp_ticks > 0, "the rate clamp engaged on a kiln whose pulses exceed the margin");
    sfe_cfg_t cn; sfe_result_t rn;
    adapt_cfg(&cn, "small_tau30");
    TEST_CHECK(sfe_run(&cn, &rn), "no-limiter run");
    TEST_CHECK(rn.adapt_rate_clamp_ticks == 0, "no clamp without the RATE flag");
    sfe_cfg_t cl = ck; cl.adapt.flags |= SFE_AD_LAGBOOST;
    sfe_result_t rl;
    TEST_CHECK(sfe_run(&cl, &rl), "lag-boost run");
    TEST_CHECK(rl.adapt_lag_boosts > 0 && rl.adapt_kp_final[0] > rk.adapt_kp_final[0] && rl.adapt_kp_final[0] <= 0.0195f + 1e-6f,
               "lag boost raised Kp above the plain tangent mapping, still under the cap");
    // 4d. the decided default's own pieces
    {
        sfe_cfg_t cx; sfe_result_t rx;
        sfe_cfg_default(&cx);
        TEST_CHECK(sim_kiln_preset_by_name("small_tau15", &cx.plant), "preset");
        sfe_bootstrap_apply(&cx, SIM_KILN_BIG_MAX_TEMP_C, SFE_BOOT_DEFAULT);
        cx.n_seg = 2;
        cx.seg[0] = (sfe_seg_t){ .rate_c_per_hr = 80.0f, .target_c = 120.0f, .hold_s = 3600.0f };
        cx.seg[1] = (sfe_seg_t){ .rate_c_per_hr = 150.0f, .target_c = 400.0f, .hold_s = 600.0f };
        TEST_CHECK(sfe_run(&cx, &rx), "default run (small_tau15)");
        // Ti scaling: Ti = 3600 s x min(1, 0.15/k') floored at 600 s; k' of small_tau15 is ~1 C/s so it sits at the floor
        TEST_CHECK_NEAR(rx.adapt_ti_final[0], fmaxf(600.0f, 3600.0f * fminf(1.0f, 0.15f / rx.adapt_k_est[0])), 1.0, "Ti = 3600 x min(1, 0.15/k') with a 600 s floor");
        TEST_CHECK(rx.adapt_ti_final[0] < 3600.0f, "small kiln: Ti scaled below the start value");
        // cold cap: no commanded duty above 0.17 before the first k' estimate, and it did bind (the PI wants more than that)
        TEST_CHECK(rx.adapt_cold_max_duty <= 0.17f + 1e-6f && rx.adapt_cold_max_duty > 0.0f, "cold start duty capped at 0.17");
        sfe_cfg_t cy = cx; cy.adapt.flags &= ~SFE_AD_COLD_CAP;
        sfe_result_t ry;
        TEST_CHECK(sfe_run(&cy, &ry), "no-cold-cap run");
        TEST_CHECK(ry.adapt_cold_max_duty == 0.0f, "no cold-cap bookkeeping without the flag");
        sfe_cfg_t cz = cx; cz.adapt.flags &= ~SFE_AD_TI_SCALE;
        sfe_result_t rz;
        TEST_CHECK(sfe_run(&cz, &rz), "no-Ti-scaling run");
        TEST_CHECK_NEAR(rz.adapt_ti_final[0], 3600.0f, 1e-3, "Ti stays 3600 s without the flag");
    }
    // 4d2. the production module's pins (autotune_boot_pi.c, E3e) through the evaluator
    {
        TEST_CHECK(BOOT_PI_HORIZON_S == 450.0f && BOOT_PI_UP_STEP == 1.5f && BOOT_PI_KP_FLOOR_DIV == 30.0f, "module constants: horizon 450, up-step 1.5, floor Kp_d/30");
        static const struct { const char *preset; float max_temp_c; bool floor_binds; } pin[] = {
            { "small_tau30", SIM_KILN_BIG_MAX_TEMP_C, false },   // Kp = 1/(450 k') strictly between the floor and Kp_d
            { "small_tau15", 100.0f, true },                      // 1/(450 k') below Kp_d/30: the floor binds
        };
        for (size_t pi = 0; pi < sizeof(pin) / sizeof(pin[0]); pi++) {
            sfe_cfg_t cq; sfe_result_t rq;
            sfe_cfg_default(&cq);
            TEST_CHECK(sim_kiln_preset_by_name(pin[pi].preset, &cq.plant), "preset");
            sfe_bootstrap_apply(&cq, pin[pi].max_temp_c, SFE_BOOT_DEFAULT);
            cq.n_seg = 2;
            cq.seg[0] = (sfe_seg_t){ .rate_c_per_hr = 80.0f, .target_c = 120.0f, .hold_s = 3600.0f };
            cq.seg[1] = (sfe_seg_t){ .rate_c_per_hr = 150.0f, .target_c = 400.0f, .hold_s = 600.0f };
            TEST_CHECK(sfe_run(&cq, &rq), "module pin run");
            const float kd = cq.zone[0].pid.kp, kest = rq.adapt_k_est[0];
            const float want = fminf(kd, fmaxf(kd / 30.0f, 1.0f / (450.0f * kest)));
            const bool binds = 1.0f / (450.0f * kest) < kd / 30.0f;
            TEST_CHECK(binds == pin[pi].floor_binds, "the preset sits on the intended side of the Kp_d/30 floor");
            TEST_CHECK_NEAR(rq.adapt_kp_final[0], want, want * 0.05, "adapt_kp_final == clamp(1/(450 k'), Kp_d/30, Kp_d) (5% change hysteresis)");
            if (pin[pi].floor_binds) TEST_CHECK_NEAR(rq.adapt_kp_final[0], kd / 30.0f, 1e-6, "floor: Kp sits exactly on Kp_d/30");
            TEST_CHECK(rq.adapt_max_kp_up_ratio <= 1.5f + 1e-4f, "no Kp step above 1.5x");
        }
        sfe_cfg_t cu; sfe_result_t ru;
        adapt_cfg(&cu, "big_uncoupled");
        sfe_bootstrap_apply(&cu, SIM_KILN_BIG_MAX_TEMP_C, SFE_BOOT_DEFAULT);
        cu.seg[1].target_c = 400.0f;
        TEST_CHECK(sfe_run(&cu, &ru), "up-step run");
        TEST_CHECK(ru.adapt_max_kp_up_ratio > 1.499f && ru.adapt_max_kp_up_ratio <= 1.5f + 1e-4f, "the 1.5x up-step bound binds and holds (big_uncoupled)");
    }
    // 4d3. parity: the legacy evaluator path and autotune_boot_pi.c give identical gains, k' and duty traces on the DEC config
    {
        static const struct { const char *preset; float max_temp_c; } par[] = { { "big_uncoupled", SIM_KILN_BIG_MAX_TEMP_C }, { "small_tau30", SIM_KILN_BIG_MAX_TEMP_C }, { "small_tau15", 100.0f } };
        for (size_t pi = 0; pi < sizeof(par) / sizeof(par[0]); pi++) {
            par_trace_t tm = { 0 }, tl = { 0 };
            sfe_result_t rm, rl;
            sfe_cfg_t cm; sfe_cfg_default(&cm);
            TEST_CHECK(sim_kiln_preset_by_name(par[pi].preset, &cm.plant), "preset");
            sfe_bootstrap_apply(&cm, par[pi].max_temp_c, SFE_BOOT_DEFAULT);
            cm.n_seg = 2;
            cm.seg[0] = (sfe_seg_t){ .rate_c_per_hr = 80.0f, .target_c = 120.0f, .hold_s = 3600.0f };
            cm.seg[1] = (sfe_seg_t){ .rate_c_per_hr = 150.0f, .target_c = 400.0f, .hold_s = 600.0f };
            sfe_cfg_t cl = cm;
            cl.adapt.force_legacy = true;
            cm.trace = par_trace_cb; cm.trace_ctx = &tm;
            cl.trace = par_trace_cb; cl.trace_ctx = &tl;
            TEST_CHECK(sfe_run(&cm, &rm) && sfe_run(&cl, &rl), "parity runs");
            TEST_CHECK(rm.adapt_kp_final[0] == rl.adapt_kp_final[0] && rm.adapt_ti_final[0] == rl.adapt_ti_final[0] && rm.adapt_k_est[0] == rl.adapt_k_est[0] &&
                       rm.adapt_kp_changes == rl.adapt_kp_changes, "module and legacy path: identical Kp, Ti, k', change count");
            TEST_CHECK(tm.n == tl.n && tm.hash == tl.hash && tm.n > 1000, "module and legacy path: identical duty trace");
            TEST_CHECK(rm.adapt_l_meas_s[0] == rl.adapt_l_meas_s[0], "module and legacy path: identical first-response time");
            if (pi == 2) TEST_CHECK(rm.adapt_l_meas_s[0] > 0.0f && rl.adapt_l_meas_s[0] > 0.0f, "E3z: small_tau15 measures its first-response time on both paths");
            printf("  parity %s: Kp %.5f Ti %.0f k' %.4f, %ld ticks, duty hash %08x\n", par[pi].preset, (double)rm.adapt_kp_final[0], (double)rm.adapt_ti_final[0], (double)rm.adapt_k_est[0], tm.n, (unsigned)tm.hash);
        }
        // a cfg that departs from the module's compiled constants must take the legacy path (it honours the field): horizon 300 s
        sfe_cfg_t ch; sfe_result_t rh0, rh1;
        adapt_cfg(&ch, "small_tau30");
        sfe_bootstrap_apply(&ch, SIM_KILN_BIG_MAX_TEMP_C, SFE_BOOT_DEFAULT);
        TEST_CHECK(sfe_run(&ch, &rh0), "horizon 450 run");
        ch.adapt.horizon_s = 300.0f;
        TEST_CHECK(sfe_run(&ch, &rh1), "horizon 300 run");
        TEST_CHECK(rh1.adapt_kp_final[0] > 1.2f * rh0.adapt_kp_final[0], "a cfg horizon other than the module's drives the legacy path (Kp = 1/(k' 300))");
    }
    // 4e. a Kp change is bumpless: the first tick after the re-seed moves the duty by < 0.02 even on a kiln whose Kp cut lands at a
    // positive error (size_3h_3z_pwr1p5 absorbed a 0.09..0.14 jump when the re-seed was missing)
    {
        sim_kiln_cfg_t pc;
        sim_kiln_size_params_t sp;
        const char *nm;
        bool found = false;
        for (int p = 0; p < sim_kiln_size_point_count() && !found; p++) {
            sim_kiln_size_point(p, &nm, &sp);
            if (strcmp(nm, "size_3h_3z_pwr1p5") == 0) found = sim_kiln_preset_sized(&sp, &pc);
        }
        TEST_CHECK(found, "size_3h_3z_pwr1p5 exists");
        if (found) {
            sfe_cfg_t cj; sfe_result_t rj;
            sfe_cfg_default(&cj);
            cj.plant = pc;
            sfe_bootstrap_apply(&cj, SIM_KILN_BIG_MAX_TEMP_C, SFE_BOOT_DEFAULT);
            cj.n_seg = 2;
            cj.seg[0] = (sfe_seg_t){ .rate_c_per_hr = 80.0f, .target_c = 120.0f, .hold_s = 3600.0f };
            cj.seg[1] = (sfe_seg_t){ .rate_c_per_hr = 150.0f, .target_c = 834.0f, .hold_s = 2700.0f };
            TEST_CHECK(sfe_run(&cj, &rj), "default run (size_3h_3z_pwr1p5)");
            TEST_CHECK(rj.adapt_kp_changes >= 1, "Kp changed at least once");
            TEST_CHECK(rj.adapt_max_reseed_jump < 0.02f, "first-tick duty jump after every Kp change < 0.02 (bumpless re-seed)");
            printf("  size_3h_3z_pwr1p5: %ld Kp changes, max first-tick duty jump %.4f\n", rj.adapt_kp_changes, (double)rj.adapt_max_reseed_jump);
        }
    }
    // 4f. ramp feedforward (measured option, not the default): lowers the gain-limited ramp lag on size_6h_3z, same code
    {
        sim_kiln_cfg_t pc;
        sim_kiln_size_params_t sp;
        const char *nm;
        bool found = false;
        for (int p = 0; p < sim_kiln_size_point_count() && !found; p++) {
            sim_kiln_size_point(p, &nm, &sp);
            if (strcmp(nm, "size_6h_3z") == 0) found = sim_kiln_preset_sized(&sp, &pc);
        }
        TEST_CHECK(found, "size_6h_3z exists");
        if (found) {
            sfe_result_t rf[2];
            for (int v = 0; v < 2; v++) {
                sfe_cfg_t cf;
                sfe_cfg_default(&cf);
                cf.plant = pc;
                sfe_bootstrap_apply(&cf, SIM_KILN_BIG_MAX_TEMP_C, v ? SFE_BOOT_ADAPT_DEC_FF : SFE_BOOT_ADAPT_DEC);
                cf.n_seg = 2;
                cf.seg[0] = (sfe_seg_t){ .rate_c_per_hr = 80.0f, .target_c = 120.0f, .hold_s = 3600.0f };
                cf.seg[1] = (sfe_seg_t){ .rate_c_per_hr = 150.0f, .target_c = 834.0f, .hold_s = 2700.0f };
                TEST_CHECK(sfe_run(&cf, &rf[v]), "ramp-FF A/B run");
            }
            printf("  size_6h_3z ramp FF: lag %.1f -> %.1f C (smoothed), gain-limited lag %.0f -> %.0f min, overshoot %.1f -> %.1f C\n",
                   (double)rf[0].max_under_smoothed_c, (double)rf[1].max_under_smoothed_c, (double)rf[0].gain_lag_min, (double)rf[1].gain_lag_min,
                   (double)rf[0].max_over_smoothed_c, (double)rf[1].max_over_smoothed_c);
            TEST_CHECK(rf[1].max_under_smoothed_c < rf[0].max_under_smoothed_c - 2.0f, "ramp FF lowers the ramp lag on size_6h_3z");
            TEST_CHECK(rf[1].gain_lag_min < 0.5f * rf[0].gain_lag_min, "ramp FF at least halves the gain-limited lag time");
            printf("  ramp FF max first-tick jump (includes the FF turning on at the first k estimate, by design) %.4f (plain %.4f)\n", (double)rf[1].adapt_max_reseed_jump, (double)rf[0].adapt_max_reseed_jump);
        }
    }
    // 5. bad adapt config is refused
    sfe_cfg_t cb = cfg; cb.adapt.horizon_s = 0.0f;
    TEST_CHECK(!sfe_run(&cb, &r), "zero horizon refused");
}

// Candidate table (plan sec 10/11), only with KILN_SIM_BOOT_TABLE=<set>. A measurement, not a pass/fail check.
static void bt_run_set(int set, int dry)
{
    int rows = getenv("KILN_SIM_BOOT_ROWS") ? 1 : 0;
    static const bt_cand_t set1[] = {
        { "d",        0u,                                              BT_KP_D, 0, 0, 0 },
        { "A",        SFE_AD_TANGENT | SFE_AD_UNWIND,                  BT_KP_D, 0, 0, 0 },
        { "B_run",    SFE_AD_RUNNING | SFE_AD_UNWIND,                  0.004f, 0, BT_KP_D, 0 },
        { "B_run_lb", SFE_AD_RUNNING | SFE_AD_UNWIND | SFE_AD_LAGBOOST, 0.004f, 0, BT_KP_D, 0 },
    };
    static const bt_cand_t set2[] = {   // fixed gains: where does each kiln stay stable?
        { "f0.0003", 0u, 0.0003f, 0, 0, 0 },
        { "f0.0006", 0u, 0.0006f, 0, 0, 0 },
        { "f0.0012", 0u, 0.0012f, 0, 0, 0 },
        { "f0.0024", 0u, 0.0024f, 0, 0, 0 },
        { "f0.0048", 0u, 0.0048f, 0, 0, 0 },
        { "f0.0097", 0u, 0.0097f, 0, 0, 0 },
    };
    const bt_cand_t *cs = NULL; /* an unknown set must not fall back silently to set 1 */
    int nc = 0;
    if (set == 1) { cs = set1; nc = (int)(sizeof(set1) / sizeof(set1[0])); }
    if (set == 2) { cs = set2; nc = (int)(sizeof(set2) / sizeof(set2[0])); }
    // Set 3: fixed start Kp 0.002 (stable on the fastest kiln, see set 2), cap 0.02, Kp = 1/(k' T).
#define BT_U (SFE_AD_UNWIND | SFE_AD_EST_IN_LOCK)
    static const bt_cand_t set3[] = {
        { "A_T300",   SFE_AD_TANGENT | SFE_AD_UNWIND,         BT_KP_D, 0, 0, 300.0f },
        { "A_T600",   SFE_AD_TANGENT | SFE_AD_UNWIND,         BT_KP_D, 0, 0, 600.0f },
        { "T_S",      SFE_AD_TANGENT | BT_U,                     0.002f, 0.0007f, 0.02f, 450.0f },
        { "B1_450",   SFE_AD_RUNNING | BT_U,                     0.002f, 0.0007f, 0.02f, 450.0f },
        { "B1_600",   SFE_AD_RUNNING | BT_U,                     0.002f, 0.0007f, 0.02f, 600.0f },
        { "B1_nolck", SFE_AD_RUNNING | SFE_AD_UNWIND,         0.002f, 0.0007f, 0.02f, 450.0f },
        { "B1_lb",    SFE_AD_RUNNING | SFE_AD_LAGBOOST | BT_U,   0.002f, 0.0007f, 0.02f, 450.0f },
        { "B1_osc",   SFE_AD_RUNNING | SFE_AD_OSC | BT_U,        0.002f, 0.0007f, 0.02f, 450.0f },
        { "B1_rate",  SFE_AD_RUNNING | SFE_AD_RATE | BT_U,       0.002f, 0.0007f, 0.02f, 450.0f },
        { "B1_or",    SFE_AD_RUNNING | SFE_AD_OSC | SFE_AD_RATE | BT_U, 0.002f, 0.0007f, 0.02f, 450.0f },
    };
    if (set == 3) { cs = set3; nc = (int)(sizeof(set3) / sizeof(set3[0])); }
    // Set 4: same start gain, cold-start kick supplies the first k'.
#define BT_K (SFE_AD_KICK | BT_U)
    static const bt_cand_t set4[] = {
        { "d",        0u,                                        BT_KP_D, 0, 0, 0 },
        { "A_T300",   SFE_AD_TANGENT | SFE_AD_UNWIND,            BT_KP_D, 0, 0, 300.0f },
        { "K_T450",   SFE_AD_TANGENT | BT_K,                     0.002f, 0.0007f, 0.02f, 450.0f },
        { "K_B450",   SFE_AD_RUNNING | BT_K,                     0.002f, 0.0007f, 0.02f, 450.0f },
        { "K_B300",   SFE_AD_RUNNING | BT_K,                     0.002f, 0.0007f, 0.02f, 300.0f },
        { "K_B600",   SFE_AD_RUNNING | BT_K,                     0.002f, 0.0007f, 0.02f, 600.0f },
        { "K_B_lb",   SFE_AD_RUNNING | SFE_AD_LAGBOOST | BT_K,   0.002f, 0.0007f, 0.02f, 450.0f },
        { "K_B_osc",  SFE_AD_RUNNING | SFE_AD_OSC | BT_K,        0.002f, 0.0007f, 0.02f, 450.0f },
        { "K_B_rate", SFE_AD_RUNNING | SFE_AD_RATE | BT_K,       0.002f, 0.0007f, 0.02f, 450.0f },
    };
    if (set == 4) { cs = set4; nc = (int)(sizeof(set4) / sizeof(set4[0])); }
    // Set 5: the same fixed start gain on every kiln (option d's), one-shot tangent vs running estimate, add-ons.
#define BT_R (SFE_AD_RUNNING | SFE_AD_UNWIND)
    static const bt_cand_t set5[] = {
        { "d",        0u,                                      BT_KP_D, 0, 0, 0 },
        { "A300",     SFE_AD_TANGENT | SFE_AD_UNWIND,          BT_KP_D, 0, 0, 300.0f },
        { "A300_up",  SFE_AD_TANGENT | SFE_AD_UNWIND,          BT_KP_D, 0, 0.04f, 300.0f },
        { "R300",     BT_R,                                    BT_KP_D, 0, 0.04f, 300.0f },
        { "R300_lk",  BT_R | SFE_AD_EST_IN_LOCK,               BT_KP_D, 0, 0.04f, 300.0f },
        { "R300_lb",  BT_R | SFE_AD_LAGBOOST,                  BT_KP_D, 0, 0.04f, 300.0f },
        { "R300_osc", BT_R | SFE_AD_OSC,                       BT_KP_D, 0, 0.04f, 300.0f },
        { "R300_rt",  BT_R | SFE_AD_RATE,                      BT_KP_D, 0, 0.04f, 300.0f },
        { "R300_all", BT_R | SFE_AD_OSC | SFE_AD_RATE | SFE_AD_LAGBOOST | SFE_AD_EST_IN_LOCK, BT_KP_D, 0, 0.04f, 300.0f },
    };
    if (set == 5) { cs = set5; nc = (int)(sizeof(set5) / sizeof(set5[0])); }
    // Set 6: Kp never above the common start value (Kp_d); T chosen from the stability limit Kp k' ~ 0.003; kick variants start low.
    static const bt_cand_t set6[] = {
        { "A300",     SFE_AD_TANGENT | SFE_AD_UNWIND,          BT_KP_D, 0, 0, 300.0f },
        { "A450",     SFE_AD_TANGENT | SFE_AD_UNWIND,          BT_KP_D, 0, 0, 450.0f },
        { "A600",     SFE_AD_TANGENT | SFE_AD_UNWIND,          BT_KP_D, 0, 0, 600.0f },
        { "R450",     BT_R,                                    BT_KP_D, 0, 0, 450.0f },
        { "R450_osc", BT_R | SFE_AD_OSC,                       BT_KP_D, 0, 0, 450.0f },
        { "R450_rt",  BT_R | SFE_AD_RATE,                      BT_KP_D, 0, 0, 450.0f },
        { "R450_oc",  BT_R | SFE_AD_OSC | SFE_AD_RATE,         BT_KP_D, 0, 0, 450.0f },
        { "K_T300",   SFE_AD_TANGENT | SFE_AD_KICK | BT_U,     0.002f, 0.0007f, 0.0195f, 300.0f },
        { "K_R300",   SFE_AD_RUNNING | SFE_AD_KICK | BT_U,     0.002f, 0.0007f, 0.0195f, 300.0f },
        { "K_R300_lb", SFE_AD_RUNNING | SFE_AD_KICK | SFE_AD_LAGBOOST | BT_U, 0.002f, 0.0007f, 0.0195f, 300.0f },
    };
    if (set == 6) { cs = set6; nc = (int)(sizeof(set6) / sizeof(set6[0])); }
    // Set 7: how much of the integral to unwind at ramp -> hold (the estimated k' is biased low, so r/k' over-subtracts).
    static const bt_cand_t set7[] = {
        { "d",        0u,                                      BT_KP_D, 0, 0, 0, 0 },
        { "A450_u1",  SFE_AD_TANGENT | SFE_AD_UNWIND,          BT_KP_D, 0, 0, 450.0f, 1.0f },
        { "A450_u.5", SFE_AD_TANGENT | SFE_AD_UNWIND,          BT_KP_D, 0, 0, 450.0f, 0.5f },
        { "A450_u.3", SFE_AD_TANGENT | SFE_AD_UNWIND,          BT_KP_D, 0, 0, 450.0f, 0.3f },
        { "A450_nu",  SFE_AD_TANGENT,                          BT_KP_D, 0, 0, 450.0f, 0 },
        { "A600_u.5", SFE_AD_TANGENT | SFE_AD_UNWIND,          BT_KP_D, 0, 0, 600.0f, 0.5f },
        { "K_T300_u.5", SFE_AD_TANGENT | SFE_AD_KICK | BT_U,    0.002f, 0.0007f, 0.0195f, 300.0f, 0.5f },
    };
    if (set == 7) { cs = set7; nc = (int)(sizeof(set7) / sizeof(set7[0])); }
    // Set 8 (round 4): the decided default and its ramp-FF variant against A, REC and the oracle (ORACLE is added by bt_table).
    static const bt_cand_t set8[] = {
        { "d",        0u,                                              BT_KP_D, 0, 0, 0 },
        { "A",        SFE_AD_TANGENT | SFE_AD_UNWIND,                  BT_KP_D, 0, 0, 300.0f, 1.0f },
        { "REC",      SFE_AD_TANGENT | SFE_AD_UNWIND,                  BT_KP_D, 0, 0, 450.0f, 0.3f },
        { "REC_Ti",   SFE_AD_TANGENT | SFE_AD_UNWIND | SFE_AD_TI_SCALE, BT_KP_D, 0, 0, 450.0f, 0.3f },
        { "DEC",      SFE_AD_TANGENT | SFE_AD_UNWIND | SFE_AD_TI_SCALE | SFE_AD_COLD_CAP, BT_KP_D, 0, 0, 450.0f, 0.3f },
        { "DEC_FF",   SFE_AD_TANGENT | SFE_AD_UNWIND | SFE_AD_TI_SCALE | SFE_AD_COLD_CAP | SFE_AD_RAMP_FF, BT_KP_D, 0, 0, 450.0f, 0.3f },
    };
    if (set == 8) { cs = set8; nc = (int)(sizeof(set8) / sizeof(set8[0])); }
    TEST_CHECK(set >= 1 && set <= 8, "KILN_SIM_BOOT_TABLE names a defined candidate set (1..8)");
    TEST_CHECK(cs != NULL && nc > 0, "the selected candidate set has at least one candidate");
    if (cs == NULL) return; /* the TEST_CHECKs above already failed */
    if (dry) return; /* selection checked above; the table itself is a long measurement */
    printf("== bootstrap candidate table, set %d\n", set);
    bt_table(cs, nc, rows);
}

static void test_boot_table(void)
{
    bt_run_set(atoi(getenv("KILN_SIM_BOOT_TABLE")), 0);
}

// Always-on cheap case: every set 1..8 resolves to a non-empty candidate table (no simulation run).
static void test_boot_table_sets_resolve(void)
{
    TEST_SECTION("boot table -- every candidate set 1..8 selects a non-empty table");
    for (int set = 1; set <= 8; set++) bt_run_set(set, 1);
}


// ---- C3: two-term loss model, feedforward hold duty at 600 C vs the plant's own truth ---------------------------
// alpha/beta fitted from two plant hold points (~75% of the test temperature and the test temperature), stored with
// model_k_dc = gain at the fit temperature, served through the production zone_cfg_model_at() and
// zone_refresh_ff_model_at(); the hold duty the production zone_feedforward() emits at 600 C must be within 5% of the
// duty the plant needs there. The single effective K (what C1 keeps today) is shown for comparison.
static void c3_ff_case(const char *preset)
{
    sfe_cfg_t cfg;
    sfe_cfg_default(&cfg);
    TEST_CHECK(sim_kiln_preset_by_name(preset, &cfg.plant), "preset exists");
    cfg.plant.zone_count = 1;
    const float amb = cfg.plant.zone[0].plant.ambient_c;
    const float t_fit = SIM_KILN_BIG_T_TEST_C, t_cp = 0.75f * SIM_KILN_BIG_T_TEST_C, t_eval = 600.0f;
    double alpha = 0, beta = 0;
    TEST_CHECK(slt_fit(&cfg.plant, t_cp, t_fit, &alpha, &beta) && alpha >= 0.0 && beta >= 0.0, "two-point fit from the plant");
    const float u_true = slt_truth_u_hold(&cfg.plant, t_eval);
    const float u_fit = slt_truth_u_hold(&cfg.plant, t_fit);
    TEST_CHECK(u_true > 0.0f && u_fit > 0.0f, "plant truth available");
    const float k_fit = (t_fit - amb) / u_fit; /* the single effective K, measured at the checkpoint */

    zone_cfg_t zc;
    memset(&zc, 0, sizeof(zc));
    zc.model_k_dc = k_fit; zc.model_tau_s = 3000.0f; zc.model_dead_time_s = 60.0f;
    zc.model_fit_temp_c = t_fit; zc.model_fit_ambient_c = amb;
    zc.loss_source = 1; zc.loss_alpha = (float)alpha; zc.loss_beta = (float)beta;
    zc.loss_t_amb_c = amb; zc.loss_t_lo_c = t_cp; zc.loss_t_hi_c = t_fit;
    sfe_fake_zone_cfg_set(0, &zc);

    cfg.n_seg = 1;
    cfg.seg[0] = (sfe_seg_t){ .rate_c_per_hr = 600.0f, .target_c = t_eval, .hold_s = 600.0f };
    cfg.zone[0].ff_enabled = true;
    cfg.zone[0].ff_k_dc = k_fit; cfg.zone[0].ff_tau_s = 3000.0f; cfg.zone[0].ff_dead_time_s = 60.0f;
    sfe_result_t r;
    TEST_CHECK(sfe_run(&cfg, &r), "run with the loss model");
    const float err_loss = (r.last_ff_hold[0] - u_true) / u_true;
    sfe_fake_zone_cfg_clear();
    sfe_result_t r1;
    TEST_CHECK(sfe_run(&cfg, &r1), "run with the single K");
    const float err_single = (r1.last_ff_hold[0] - u_true) / u_true;
    printf("  C3 %s: plant hold duty at 600 C = %.4f; loss model %.4f (%+.1f%%); single K %.4f (%+.1f%%)\n", preset,
           (double)u_true, (double)r.last_ff_hold[0], (double)(100.0f * err_loss), (double)r1.last_ff_hold[0],
           (double)(100.0f * err_single));
    TEST_CHECK(fabsf(err_loss) < 0.05f, "FF hold duty at 600 C within 5% of the plant truth with the loss model");
    TEST_CHECK(fabsf(err_single) > 0.15f, "the single effective K is far off (the problem C3 removes)");
}

static void test_c3_loss_model_ff_at_600(void)
{
    TEST_SECTION("C3: loss model feedforward hold duty at 600 C within 5% of the plant (big_rad30, big_rad60)");
    c3_ff_case("big_rad30");
    c3_ff_case("big_rad60");
}

// ---- C3 review fix 3: non-circular accuracy ------------------------------------------------------------------------
// The plumbing test above fits the loss model from the plant's own two-term law, so it can only prove wiring. These
// tests fit alpha/beta from NOISY hold duties at two temperatures and evaluate the production zone_cfg_model_at() at
// other temperatures (including above the fitted range, up to max_temp_c), and against a plant whose loss law is NOT
// two-term (an added T^3 term). Errors are in the hold duty (T - amb) / K the model implies vs the truth.
typedef struct {
    const sim_kiln_cfg_t *plant;
    double amb;
    double cubic_g; /* 0: the plant's own law; else add g * (T_K^3 - amb_K^3) (non two-term) */
} c3_truth_t;

static double c3_truth_u(const c3_truth_t *t, double T)
{
    double u = (double)slt_truth_u_hold(t->plant, (float)T);
    if (t->cubic_g != 0.0) {
        const double tk = T + 273.15, ak = t->amb + 273.15;
        u += t->cubic_g * (tk * tk * tk - ak * ak * ak);
    }
    return u;
}

/* Fit from (t1, u1*(1+n1)) and (t2, u2*(1+n2)), store with K at t2, return the signed relative duty error at t_eval. */
static double c3_acc_err(const c3_truth_t *t, double t1, double t2, double n1, double n2, double t_eval, double max_temp_c)
{
    const double amb = t->amb;
    const double u1 = c3_truth_u(t, t1) * (1.0 + n1), u2 = c3_truth_u(t, t2) * (1.0 + n2);
    const double d1 = t1 - amb, d2 = t2 - amb, q1 = slt_q(t1, amb), q2 = slt_q(t2, amb);
    const double det = d1 * q2 - d2 * q1;
    const double alpha = (u1 * q2 - u2 * q1) / det, beta = (d1 * u2 - d2 * u1) / det;
    zone_cfg_t zc;
    memset(&zc, 0, sizeof(zc));
    zc.model_k_dc = (float)(d2 / u2); zc.model_tau_s = 3000.0f; zc.model_dead_time_s = 60.0f;
    zc.model_fit_temp_c = (float)t2; zc.model_fit_ambient_c = (float)amb;
    zc.max_temp_c = (float)max_temp_c;
    zc.loss_source = 1; zc.loss_alpha = (float)alpha; zc.loss_beta = (float)beta;
    zc.loss_t_amb_c = (float)amb; zc.loss_t_lo_c = (float)t1; zc.loss_t_hi_c = (float)t2;
    if (!zone_loss_params_valid(zc.loss_source, zc.loss_alpha, zc.loss_beta, zc.loss_t_amb_c, zc.loss_t_lo_c, zc.loss_t_hi_c)) {
        return 1e9;
    }
    float k = 0, tau = 0, dt = 0;
    zone_cfg_model_at(&zc, (float)t_eval, &k, &tau, &dt);
    const double u_pred = (t_eval - amb) / (double)k, u_true = c3_truth_u(t, t_eval);
    return (u_pred - u_true) / u_true;
}

static double c3_worst_err(const c3_truth_t *t, double t1, double t2, double noise, double t_eval, double max_temp_c)
{
    const double sg[4][2] = {{1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    double worst = 0.0;
    for (int i = 0; i < (noise > 0.0 ? 4 : 1); i++) {
        const double e = c3_acc_err(t, t1, t2, sg[i][0] * noise, sg[i][1] * noise, t_eval, max_temp_c);
        if (fabs(e) > fabs(worst)) worst = e;
    }
    return worst;
}

static void test_c3_noncircular_accuracy(void)
{
    TEST_SECTION("C3: noisy (+-2%) two-point fit evaluated at a third temperature, and extrapolation above the fit");
    static const char *presets[] = { "big_rad30", "big_rad60" };
    /* Measured worst case over the four +-2% sign combinations (this run printed them); bound = measured + margin. */
    static const double bound_far[] = { 0.07, 0.08 };      /* fit 829/1105, eval 600  */
    static const double bound_close[] = { 0.15, 0.18 };      /* fit 900/1000, eval 600  */
    static const double bound_extrap[] = { 0.10, 0.09 };    /* fit 750/1000, eval 1250 (max_temp 1300): extrapolated */
    for (int pi = 0; pi < 2; pi++) {
        sim_kiln_cfg_t plant;
        TEST_CHECK(sim_kiln_preset_by_name(presets[pi], &plant), "preset exists");
        plant.zone_count = 1;
        const c3_truth_t t = { &plant, (double)plant.zone[0].plant.ambient_c, 0.0 };
        const double e0 = c3_worst_err(&t, 829.0, 1105.0, 0.0, 600.0, 1300.0);
        const double e_far = c3_worst_err(&t, 829.0, 1105.0, 0.02, 600.0, 1300.0);
        const double e_close = c3_worst_err(&t, 900.0, 1000.0, 0.02, 600.0, 1300.0);
        const double e_ext = c3_worst_err(&t, 750.0, 1000.0, 0.02, 1250.0, 1300.0);
        const double e_ext0 = c3_worst_err(&t, 750.0, 1000.0, 0.0, 1250.0, 1300.0);
        const double e_clamp = c3_worst_err(&t, 750.0, 1000.0, 0.0, 1250.0, 1100.0); /* eval above max_temp_c: clamped */
        printf("  C3 accuracy %s: noise-free 829/1105 @600 %+.1f%%; +-2%% far 829/1105 @600 %+.1f%%; close 900/1000 @600 %+.1f%%; "
               "extrapolated 750/1000 @1250 %+.1f%% (noise-free %+.1f%%); clamped at max_temp 1100 %+.1f%%\n",
               presets[pi], 100.0 * e0, 100.0 * e_far, 100.0 * e_close, 100.0 * e_ext, 100.0 * e_ext0, 100.0 * e_clamp);
        TEST_CHECK(fabs(e0) < 0.02, "noise-free two-point fit of the plant's own law: <2% at a third temperature");
        TEST_CHECK(fabs(e_far) < bound_far[pi], "+-2% noise, far-apart fit points: bounded error at 600 C");
        TEST_CHECK(fabs(e_close) < bound_close[pi], "+-2% noise, close fit points: the (larger) bounded error at 600 C");
        TEST_CHECK(fabs(e_ext) < bound_extrap[pi], "extrapolation above the fitted range (no single-K fallback): bounded error");
    }
}

static void test_c3_non_two_term_plant(void)
{
    TEST_SECTION("C3: a plant whose loss law is NOT two-term (extra T^3 term, 40% of the duty at 1105 C): model error reported");
    for (int pi = 0; pi < 2; pi++) {
        const char *name = pi == 0 ? "big_rad30" : "big_rad60";
        sim_kiln_cfg_t plant;
        TEST_CHECK(sim_kiln_preset_by_name(name, &plant), "preset exists");
        plant.zone_count = 1;
        c3_truth_t t = { &plant, (double)plant.zone[0].plant.ambient_c, 0.0 };
        const double tk = 1105.0 + 273.15, ak = t.amb + 273.15;
        t.cubic_g = 0.40 * c3_truth_u(&t, 1105.0) / (tk * tk * tk - ak * ak * ak);
        const double e600 = c3_worst_err(&t, 829.0, 1105.0, 0.0, 600.0, 1300.0);
        const double e300 = c3_worst_err(&t, 829.0, 1105.0, 0.0, 300.0, 1300.0);
        const double e1250 = c3_worst_err(&t, 750.0, 1000.0, 0.0, 1250.0, 1300.0);
        printf("  C3 non-two-term %s: fit 829/1105 -> 600 C %+.1f%%, 300 C %+.1f%%; fit 750/1000 -> 1250 C %+.1f%%\n", name,
               100.0 * e600, 100.0 * e300, 100.0 * e1250);
        TEST_CHECK(fabs(e600) < 0.05 && fabs(e300) < 0.12, "T^3 plant: error at 600 C / 300 C bounded (reported above)");
        TEST_CHECK(fabs(e1250) < 0.05, "T^3 plant: extrapolated error at 1250 C bounded (reported above)");
    }
}

// C3 review fix 7: zone_load_model() evaluates the model at actual_c, so for a loss-model zone the evaluated K moves with the
// reading. Its "model changed" verdict (which triggers a bumpless re-seed on a config reload) must compare the STORED
// parameters, not that evaluated K.
static void test_c3_load_model_change_is_about_stored_parameters(void)
{
    TEST_SECTION("C3: zone_load_model -- a config reload at another temperature is not a model change; a stored parameter change is");
    memset(&s_exec, 0, sizeof(s_exec));
    zone_cfg_t zc;
    memset(&zc, 0, sizeof(zc));
    zc.model_k_dc = 1500.0f; zc.model_tau_s = 3000.0f; zc.model_dead_time_s = 60.0f;
    zc.model_fit_temp_c = 800.0f; zc.model_fit_ambient_c = 20.0f; zc.max_temp_c = 1300.0f;
    zc.loss_source = 1; zc.loss_alpha = 4.0e-4f; zc.loss_beta = 1.5e-13f;
    zc.loss_t_amb_c = 20.0f; zc.loss_t_lo_c = 300.0f; zc.loss_t_hi_c = 1000.0f;
    sfe_fake_zone_cfg_set(0, &zc);
    s_exec.zones[0].actual_c = 300.0f;
    TEST_CHECK(zone_load_model(0), "first load: feedforward switches on (a change)");
    const float k_cold = s_exec.zones[0].ff_k_dc;
    s_exec.zones[0].actual_c = 900.0f;
    TEST_CHECK(!zone_load_model(0), "reload with the same stored model at a different reading: NOT a change");
    TEST_CHECK(fabsf(s_exec.zones[0].ff_k_dc - k_cold) > 0.2f * k_cold, "setup: the evaluated K did move with the reading");
    zc.loss_alpha = 4.4e-4f;
    sfe_fake_zone_cfg_set(0, &zc);
    TEST_CHECK(zone_load_model(0), "a changed stored loss parameter IS a change");
    zc.model_k_dc = 1400.0f;
    sfe_fake_zone_cfg_set(0, &zc);
    TEST_CHECK(zone_load_model(0), "a changed stored single K IS a change");
    sfe_fake_zone_cfg_clear();
}

// C3 review fix 7: the K/tau refresh must run before the taper and the feedforward read them, and once for every zone
// before any zone's tick (neighbours in the coupled solve). Both are about call ORDER inside the tick, so pin the source.
static void test_c3_refresh_precedes_taper_and_zone_pass(void)
{
    TEST_SECTION("C3: zone_refresh_ff_model_at runs before zone_taper_climb_rate (tick) and before the control pass (executor)");
    char *p1 = test_resolve_from_here(__FILE__, "../drivers/control/profile_executor_pid_tick.c");
    char *p2 = test_resolve_from_here(__FILE__, "../drivers/control/profile_executor.c");
    TEST_CHECK(p1 && p2, "resolve sources");
    static char a[600000], b[600000];
    size_t na = 0, nb = 0;
    FILE *f = p1 ? fopen(p1, "rb") : NULL;
    if (f) { na = fread(a, 1, sizeof(a) - 1, f); fclose(f); }
    f = p2 ? fopen(p2, "rb") : NULL;
    if (f) { nb = fread(b, 1, sizeof(b) - 1, f); fclose(f); }
    free(p1); free(p2);
    a[na] = '\0'; b[nb] = '\0';
    const char *r1 = strstr(a, "zone_refresh_ff_model_at(zi, zone_commanded_setpoint_c(z, zi));");
    const char *t1 = strstr(a, "ff_rate = zone_taper_climb_rate(");
    TEST_CHECK(r1 && t1 && r1 < t1, "pid tick: the refresh comes before the taper call");
    const char *r2 = strstr(b, "zone_refresh_ff_model_at(zi, zone_commanded_setpoint_c(&s_exec.zones[zi], zi));");
    const char *c2 = strstr(b, "pass 1: decide, don't apply yet");
    TEST_CHECK(r2 && c2 && r2 < c2, "executor: every zone is refreshed before the per-zone control pass");
}

// ---- E3c: the stepwise session API ----------------------------------------------------------------------------
#define STEP_N 20000
typedef struct { long n; double hash; float sp[STEP_N]; float du[STEP_N][3]; } step_trace_t;

static void step_trace_cb(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES],
                          const float du[SFE_MAX_ZONES], const bool rl[SFE_MAX_ZONES])
{
    step_trace_t *tr = (step_trace_t *)ctx;
    (void)t_s; (void)rl;
    if (tr->n < STEP_N) { tr->sp[tr->n] = sp[0]; for (int i = 0; i < 3; i++) tr->du[tr->n][i] = du[i]; }
    tr->n++;
    tr->hash = tr->hash * 1.0000001 + (double)rd[0] + 3.0 * (double)rd[1] + 7.0 * (double)rd[2];
}

static void step_cfg(sfe_cfg_t *cfg, step_trace_t *tr)
{
    sweep_cfg(cfg, 90.0f, 150.0f, 1800.0f, 0.0f, 0.5f, 1.0f, true); /* 3480 ticks: 28 min ramp to 90 C, 30 min hold */
    memset(tr, 0, sizeof(*tr));
    cfg->trace = step_trace_cb;
    cfg->trace_ctx = tr;
}

static sfe_session_t *step_to(const sfe_cfg_t *cfg, sfe_result_t *r, int ticks)
{
    sfe_session_t *s = sfe_open(cfg, r);
    TEST_CHECK(s != NULL, "sfe_open ok");
    for (int i = 0; i < ticks && s != NULL; i++) if (!sfe_step(s)) { TEST_CHECK(false, "step ended early"); break; }
    return s;
}

static void step_finish(sfe_session_t *s) { while (sfe_step(s)) {} TEST_CHECK(sfe_close(s), "sfe_close ok"); }

/* NOTE on leaks: sfe_open/sfe_close allocate with malloc and no counting allocator hook exists in this harness, so a leak in
 * sfe_close is NOT checked here (a leaked trace or session is invisible to every check below). */
static void test_stepwise_api(void)
{
    TEST_SECTION("E3c stepwise session: sfe_run == manual step loop; hold_now; end_hold; set_rate");
    static step_trace_t trA, trB, trH, trR, trN, trS, trM, trE, trO;
    sfe_cfg_t cfg;
    sfe_result_t ra, rb, r;
    step_cfg(&cfg, &trA);
    TEST_CHECK(sfe_run(&cfg, &ra), "sfe_run ok");
    step_cfg(&cfg, &trB);
    sfe_session_t *s = sfe_open(&cfg, &rb);
    TEST_CHECK(s != NULL, "sfe_open ok");
    sfe_result_t rx;
    TEST_CHECK(sfe_open(&cfg, &rx) == NULL, "a second session while one is open is refused (not re-entrant)");
    long steps = 0;
    while (sfe_step(s)) steps++;
    TEST_CHECK(!sfe_step(s), "step after the end stays false");
    TEST_CHECK(!sfe_hold_now(s, 60.0f, 0.0f, NULL) && !sfe_set_rate(s, 300.0f) && !sfe_end_hold(s), "hold_now / set_rate / end_hold after step returned false all return false");
    TEST_CHECK(sfe_close(s), "sfe_close ok");
    TEST_CHECK(steps == ra.ticks && rb.ticks == ra.ticks, "same tick count");
    TEST_CHECK(trA.hash == trB.hash && trA.n == trB.n, "identical per-tick trace");
    TEST_CHECK(ra.energy_kwh == rb.energy_kwh && ra.relay_cycles == rb.relay_cycles && ra.max_rate_c_per_min == rb.max_rate_c_per_min &&
               ra.settle_s == rb.settle_s && ra.max_over_smoothed_c == rb.max_over_smoothed_c && ra.timed_out == rb.timed_out,
               "same aggregate results");
    for (int z = 0; z < 3; z++)
        TEST_CHECK(ra.ramp_max_err_c[z] == rb.ramp_max_err_c[z] && ra.dwell_offset_c[z] == rb.dwell_offset_c[z] &&
                   ra.ramp_rms_c[z] == rb.ramp_rms_c[z] && ra.final_entry_overshoot_c[z] == rb.final_entry_overshoot_c[z],
                   "same per-zone results");
    TEST_CHECK_NEAR(trA.sp[1700], 90.0f, 0.01, "baseline ramp has reached its target by tick 1700");

    /* hold_now (fixed length to the original end) at tick 600: setpoint 45 C on the 150 C/h ramp, hold at 60 C. */
    step_cfg(&cfg, &trH);
    s = step_to(&cfg, &r, 600);
    TEST_CHECK_NEAR(trH.sp[599], 20.0f + 150.0f / 3600.0f * 599.0f, 0.01, "still on the original ramp at tick 600");
    TEST_CHECK(sfe_hold_now(s, 60.0f, 2880.0f, NULL), "hold_now ok");
    step_finish(s);
    TEST_CHECK(r.ticks == ra.ticks, "hold_s = the remaining schedule keeps the original end");
    TEST_CHECK(trH.sp[600] == 60.0f && trH.sp[1500] == 60.0f && trH.sp[r.ticks - 1] == 60.0f, "setpoint is the held 60 C from the next tick");
    TEST_CHECK(r.max_reading_c[0] < 75.0f, "plant never follows the dropped ramp to 90 C");
    TEST_CHECK(trH.n == ra.ticks && trH.hash != trA.hash, "run differs from the baseline");

    /* hold_now with NaN holds the setpoint from the call (45 C at tick 600), not a later or final target. */
    step_cfg(&cfg, &trN);
    s = step_to(&cfg, &r, 600);
    TEST_CHECK(sfe_hold_now(s, NAN, 600.0f, NULL), "hold_now NaN ok");
    step_finish(s);
    TEST_CHECK_NEAR(trN.sp[600], 20.0f + 150.0f / 3600.0f * 600.0f, 0.01, "NaN hold: setpoint = the setpoint at the call");
    TEST_CHECK(trN.sp[1000] == trN.sp[600] && trN.sp[1199] == trN.sp[600], "NaN hold: constant");
    TEST_CHECK(r.ticks == 1200, "hold_s = 600 ends the run 600 ticks after the call");

    /* open-ended hold: the run continues past the original end (3480) with no timeout; sfe_end_hold ends it. */
    step_cfg(&cfg, &trO);
    s = step_to(&cfg, &r, 600);
    TEST_CHECK(sfe_hold_now(s, 60.0f, 0.0f, NULL), "open-ended hold_now ok");
    bool more = true;
    for (int i = 0; i < 6000 && more; i++) more = sfe_step(s);
    TEST_CHECK(more, "an open-ended hold runs past the original schedule end (and past max_ticks, trace grown)");
    TEST_CHECK(sfe_end_hold(s), "end_hold ends the open hold");
    TEST_CHECK(!sfe_step(s), "no later phase: the run ends");
    TEST_CHECK(sfe_close(s), "close");
    TEST_CHECK(r.ticks == 6600 && !r.timed_out && trO.sp[6599] == 60.0f, "open hold lasted to the end_hold tick, no timeout");

    /* hold_now mid-hold changes the setpoint on the next tick (original hold at 90 C from tick ~1680). */
    step_cfg(&cfg, &trM);
    s = step_to(&cfg, &r, 2000);
    TEST_CHECK_NEAR(trM.sp[1999], 90.0f, 0.001, "in the 90 C hold at tick 2000");
    TEST_CHECK(sfe_hold_now(s, 70.0f, 300.0f, NULL), "hold_now mid-hold ok");
    TEST_CHECK(sfe_step(s), "step");
    TEST_CHECK(trM.sp[2000] == 70.0f, "setpoint 70 C on the very next tick");
    step_finish(s);
    TEST_CHECK(r.ticks == 2300, "mid-hold hold_now with hold_s 300 ends 300 ticks later");

    /* end_hold on a scripted hold moves to the next phase at once: add a second segment (90 -> 120 at 300 C/h, hold 600 s). */
    step_cfg(&cfg, &trE);
    cfg.n_seg = 2;
    cfg.seg[1] = (sfe_seg_t){ .rate_c_per_hr = 300.0f, .target_c = 120.0f, .hold_s = 600.0f };
    s = step_to(&cfg, &r, 2000);
    TEST_CHECK(!sfe_end_hold(NULL), "end_hold(NULL) false");
    TEST_CHECK(sfe_end_hold(s), "end_hold in the 90 C hold ok");
    TEST_CHECK(sfe_step(s), "step");
    TEST_CHECK(trE.sp[2000] == 90.0f, "next tick starts the next ramp at 90 C"); TEST_CHECK(sfe_step(s), "step"); TEST_CHECK_NEAR(trE.sp[2001] - 90.0f, 300.0f / 3600.0f, 0.01, "then climbs at the next ramp's own 300 C/h");
    step_finish(s);
    TEST_CHECK(r.ticks >= 2000 + 360 + 600 - 3 && r.ticks <= 2000 + 360 + 600 + 3, "schedule shortened: ramp 360 s + hold 600 s follow the early end");
    TEST_CHECK(trE.sp[r.ticks - 1] == 120.0f, "run ends on the second hold");
    step_cfg(&cfg, &trE);
    s = step_to(&cfg, &r, 600); /* in a ramp */
    TEST_CHECK(!sfe_end_hold(s), "end_hold in a ramp refused");
    step_finish(s);

    /* set_rate at tick 600: 300 C/h from there. The setpoint is continuous; the run is shorter. */
    step_cfg(&cfg, &trR);
    s = step_to(&cfg, &r, 600);
    TEST_CHECK(!sfe_set_rate(s, 0.0f), "zero rate refused");
    TEST_CHECK(sfe_set_rate(s, 300.0f), "set_rate ok");
    step_finish(s);
    TEST_CHECK_NEAR(trR.sp[600], 20.0f + 150.0f / 3600.0f * 600.0f, 0.001, "setpoint continuous across the rate change (no jump)");
    TEST_CHECK_NEAR(trR.sp[601] - trR.sp[600], 300.0f / 3600.0f, 0.005, "then steps at the new rate");
    TEST_CHECK_NEAR(trR.sp[700] - trR.sp[600], 100.0f * 300.0f / 3600.0f, 0.01, "current ramp now climbs at 300 C/h");
    TEST_CHECK_NEAR(trR.sp[0], trA.sp[0], 0.001, "history before the change untouched");
    TEST_CHECK(r.ticks < ra.ticks && ra.ticks - r.ticks > 500, "schedule ended earlier by the faster remaining ramp");
    TEST_CHECK_NEAR(trR.sp[r.ticks - 1], 90.0f, 0.01, "still ends at the target");

    /* slower: 50 C/h from tick 600 -> 3240 s for the remaining 45 C; more ticks than the original, no timeout (max_ticks and the trace grow). */
    step_cfg(&cfg, &trS);
    s = step_to(&cfg, &r, 600);
    TEST_CHECK(sfe_set_rate(s, 50.0f), "slower set_rate ok");
    step_finish(s);
    TEST_CHECK(r.ticks > ra.ticks + 2000 && !r.timed_out, "a slower rate finishes later than the original, without a timeout");
    TEST_CHECK_NEAR(trS.sp[r.ticks - 1], 90.0f, 0.01, "slower run still ends at the target");
    TEST_CHECK(trS.n == r.ticks, "every tick of the longer run was traced");

    /* ramp_assist = 1: the executor's segment table follows set_rate and hold_now. */
    {
        static step_trace_t trT;
        sfe_cfg_t ca;
        step_cfg(&ca, &trT);
        ca.ramp_assist = true;
        ca.ramp_lock_band_c = 25.0f;
        s = step_to(&ca, &r, 600);
        TEST_CHECK(s_exec.profile.segments[0].target_c == 90.0f && s_exec.profile.segments[0].ramp_c_per_hr == 150.0f &&
                   s_exec.profile.segments[0].dwell_min == 30, "RA table before: 90 C, 150 C/h, 30 min");
        TEST_CHECK(sfe_set_rate(s, 300.0f), "RA set_rate ok");
        TEST_CHECK(s_exec.profile.segments[0].ramp_c_per_hr == 300.0f && s_exec.profile.segments[0].target_c == 90.0f &&
                   s_exec.profile.segments[0].dwell_min == 30, "RA table after set_rate: rate 300, target and dwell unchanged");
        TEST_CHECK(sfe_hold_now(s, 60.0f, 600.0f, NULL), "RA hold_now ok");
        TEST_CHECK(s_exec.profile.segments[0].target_c == 60.0f && s_exec.profile.segments[0].dwell_min == 10 &&
                   s_exec.profile.segments[0].ramp_c_per_hr == 300.0f && s_exec.profile.segment_count == 1,
                   "RA table after hold_now: target 60 C, dwell 10 min, rate kept");
        step_finish(s);
    }

    /* seed_u: the first duty of the hold is the seed (bumpless), and it is applied after the ramp-to-hold unwind. */
    {
        static step_trace_t trU, trV;
        sfe_cfg_t cu;
        sfe_result_t ru, rv;
        const float seed[3] = { 0.55f, 0.55f, 0.55f };
        adapt_cfg(&cu, "big_uncoupled");
        cu.trace = step_trace_cb; cu.trace_ctx = &trU; memset(&trU, 0, sizeof(trU));
        s = step_to(&cu, &ru, 9500); /* in the 150 C/h ramp to 400 C, k' estimated, UNWIND on */
        TEST_CHECK(sfe_hold_now(s, NAN, 600.0f, seed), "seeded hold_now ok");
        TEST_CHECK(sfe_step(s), "step");
        step_finish(s);
        cu.trace_ctx = &trV; memset(&trV, 0, sizeof(trV));
        s = step_to(&cu, &rv, 9500);
        TEST_CHECK(sfe_hold_now(s, NAN, 600.0f, NULL), "unseeded hold_now ok");
        TEST_CHECK(sfe_step(s), "step");
        step_finish(s);
        printf("  seed 0.55: first hold duty seeded %.3f unseeded %.3f\n", (double)trU.du[9500][0], (double)trV.du[9500][0]);
        TEST_CHECK(fabsf(trV.du[9500][0] - 0.55f) > 0.1f, "the unseeded first duty differs from the seed (the seed matters)");
        for (int z = 0; z < 3; z++)
            TEST_CHECK_NEAR(trU.du[9500][z], 0.55f, 0.02, "seeded first duty equals the seed on every zone (after the unwind, not before it)");
    }
}

// ---- E3i parity: a real sfe_run session on the scripted plant of at_bp_parity.h -------------------------------
// The session is stepped with sfe_open / sfe_step (sfe_run's own loop), bootstrap variant SFE_BOOT_ADAPT_DEC, on a one-zone
// legacy plant that is the scripted first-order one (K1 C/s at full duty, ATP_LOSS 1/s, no delay, lag, noise or relay lag; FF,
// taper and ramp lock off). It yields the golden Kp / Ti / duty sequence and the readings the plant produced; the executor
// test replays those readings into the real executor tick (test_profile_executor_prestart.c) and must reproduce the sequence.
typedef struct { long n; float du[ATP_TICKS]; char relay[ATP_TICKS + 1]; } atp_trace_t;
static void atp_trace_cb(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES],
                         const float du[SFE_MAX_ZONES], const bool rl[SFE_MAX_ZONES])
{
    atp_trace_t *tr = (atp_trace_t *)ctx;
    (void)t_s; (void)sp; (void)rd;
    if (tr->n < ATP_TICKS) tr->relay[tr->n] = rl[0] ? '1' : '0';
    if (tr->n < ATP_TICKS) tr->du[tr->n] = du[0];
    tr->n++;
}

static atp_trace_t g_atp_tr;
static void atp_run(float *kp_s, float *ti_s, float *duty_s)
{
    atp_trace_t tr;
    memset(&tr, 0, sizeof(tr));
    sfe_cfg_t cfg;
    sfe_cfg_default(&cfg);
    cfg.relay_lag_s = 0.0f;
    cfg.use_taper = false;
    cfg.use_phase3b = false;
    cfg.seed_on_membership = false;
    cfg.ramp_lock_band_c = 0.0f;
    memset(&cfg.plant, 0, sizeof(cfg.plant));
    cfg.plant.zone_count = 1;
    sim_plant_cfg_t *pl = &cfg.plant.zone[0].plant;
    pl->ambient_c = ATP_AMBIENT_C;
    pl->thermal_mass_j_per_c = 1000.0f;
    pl->heater_power_w = ATP_K1 * 1000.0f;
    pl->loss_coeff_w_per_c = ATP_LOSS * 1000.0f;
    sfe_bootstrap_apply(&cfg, ATP_MAX_TEMP_C, SFE_BOOT_ADAPT_DEC);
    cfg.n_seg = 1;
    cfg.seg[0] = (sfe_seg_t){ .rate_c_per_hr = ATP_RATE_C_S * 3600.0f, .target_c = ATP_T0_C + ATP_RATE_C_S * (float)ATP_RAMP_TICKS,
                              .hold_s = (float)(ATP_TICKS - ATP_RAMP_TICKS + 100) }; /* ends after tick ATP_TICKS */
    cfg.trace = atp_trace_cb;
    cfg.trace_ctx = &tr;
    sfe_result_t res;
    sfe_session_t *S = sfe_open(&cfg, &res);
    TEST_CHECK(S != NULL, "parity: sfe_open accepts the scripted plant");
    if (!S) return;
    /* The session's tick k is the executor's tick k: the executor profile starts with a degenerate segment (target = the
     * start temperature, no dwell) so its first tick is the session's tick 0 (setpoint at the start, duty 0, plant at rest)
     * and the heater windows of the two open on the same tick. */
    for (int k = 0; k < ATP_TICKS; k++) {
        const pid_cfg_t g = s_exec.zones[0].pid_cfg; /* the gains tick k's control runs with */
        if (!sfe_step(S)) { TEST_CHECK(false, "parity: the session ran the whole scripted length"); break; }
        if ((k + 1) % ATP_EVERY == 0) {
            const int i = (k + 1) / ATP_EVERY - 1;
            kp_s[i] = g.kp; ti_s[i] = g.kp / g.ki; duty_s[i] = tr.du[k];
        }
    }
    TEST_CHECK(sfe_close(S), "parity: sfe_close ok");
    tr.relay[ATP_TICKS] = 0;
    g_atp_tr = tr;
}

static void atp_print_f(int i, float v) // a float literal that always has a '.' or exponent
{
    char b[40];
    snprintf(b, sizeof(b), "%.9g", (double)v);
    printf("%s%s%sf", i ? "," : "", b, strpbrk(b, ".eEn") ? "" : ".0");
}

static void test_e3i_parity_reference(void)
{
    TEST_SECTION("E3i parity: the sfe tick order on the scripted plant reproduces the pinned Kp / Ti / duty sequence");
    static float kp[ATP_NS], ti[ATP_NS], duty[ATP_NS];
    atp_run(kp, ti, duty);
    if (getenv("KILN_ATP_PRINT")) {
        printf("static const float k_atp_kp[ATP_NS] = {");
        for (int i = 0; i < ATP_NS; i++) atp_print_f(i, kp[i]);
        printf("};\nstatic const float k_atp_ti[ATP_NS] = {");
        for (int i = 0; i < ATP_NS; i++) atp_print_f(i, ti[i]);
        printf("};\nstatic const float k_atp_duty[ATP_NS] = {");
        for (int i = 0; i < ATP_NS; i++) atp_print_f(i, duty[i]);
        printf("};\nstatic const char k_atp_relay[ATP_TICKS + 1] = \"%s\";\n", g_atp_tr.relay);
    }
    bool kp_ok = true, ti_ok = true, du_ok = true;
    for (int i = 0; i < ATP_NS; i++) {
        if (fabsf(kp[i] - k_atp_kp[i]) > 1e-4f * fabsf(k_atp_kp[i]) + 1e-9f) kp_ok = false;
        if (fabsf(ti[i] - k_atp_ti[i]) > 1e-3f * fabsf(k_atp_ti[i]) + 1e-6f) ti_ok = false;
        if (fabsf(duty[i] - k_atp_duty[i]) > ATP_DUTY_TOL) du_ok = false;
    }
    TEST_CHECK(kp_ok, "parity (sfe side): Kp sequence equals the pinned one");
    TEST_CHECK(ti_ok, "parity (sfe side): Ti sequence equals the pinned one");
    TEST_CHECK(du_ok, "parity (sfe side): duty sequence equals the pinned one");
    TEST_CHECK(kp[ATP_NS - 1] < kp[0] * 0.9f, "parity: the session actually adapted Kp (a vacuous sequence would pass trivially)");
}

// E3u: the production executor derives a zone's PID range from its persisted model (pid_range_model.h, the formula the autotune result uses) at the
// commanded setpoint; an invalid or missing model keeps the 25 C of before.
static void test_e3u_derived_pid_range(void)
{
    TEST_SECTION("E3u: the executor derives pid_range_c from the persisted model (valid), keeps 25 C (invalid or missing model, pinned, autotune run)");
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.ambient_c = 20.0f;
    zone_runtime_t *z = &s_exec.zones[0];
    z->active = true;
    z->pid_cfg.pid_range_c = PID_FUNCTIONAL_RANGE_C;
    z->heater_cfg.window_ms = 60000;
    z->ff_enabled = true, z->ff_k_dc = 800.0f, z->ff_tau_s = 1200.0f, z->ff_dead_time_s = 200.0f;
    const float u = (600.0f - 20.0f) / 800.0f;
    const float want = 2.0f * (800.0f / 1200.0f) * (1.0f - u) * (200.0f - 30.0f);
    zone_refresh_ff_model_at(0, 600.0f);
    TEST_CHECK(want > 25.0f && fabsf(z->pid_cfg.pid_range_c - want) < 1e-3f * want, "a valid persisted model: the derived range (2 k' (1-u) (L - window/2)), above the 25 C floor");
    TEST_CHECK(fabsf(pid_range_from_model(800.0f, 1200.0f, 200.0f, 60.0f, u) - want) < 1e-3f * want, "the shared helper is the same number");
    TEST_CHECK(isfinite(pid_range_from_model(800.0f, 1e-38f, 200.0f, 60.0f, 0.0f)) && pid_range_from_model(800.0f, 1e-38f, 200.0f, 60.0f, 0.0f) <= PID_RANGE_MODEL_MAX_C, "LOW-1: tau 1e-38 gives a finite range, capped at the kiln maximum");
    TEST_CHECK(pid_range_from_model(1e38f, 1e-30f, 200.0f, 60.0f, 0.0f) == PID_RANGE_MODEL_MAX_C || pid_range_from_model(1e38f, 1e-30f, 200.0f, 60.0f, 0.0f) == PID_RANGE_MODEL_FLOOR_C, "LOW-1: an overflowing model gives the cap or the floor, never inf/NaN");
    TEST_CHECK(pid_range_from_model(5000.0f, 10.0f, 600.0f, 60.0f, 0.0f) == PID_RANGE_MODEL_MAX_C, "LOW-1: a finite but absurd range (K 5000, tau 10, L 600 gives 540000 C) is capped at the kiln maximum");
    { /* LOW-3: a heater window change alone recomputes the range */
        z->heater_cfg.window_ms = 60000;
        zone_refresh_ff_model_at(0, 600.0f);
        const float before = z->pid_cfg.pid_range_c;
        z->heater_cfg.window_ms = 240000;
        zone_refresh_ff_model_at(0, 600.0f);
        TEST_CHECK(z->pid_cfg.pid_range_c != before, "LOW-3: a changed heater window recomputes the range (it is part of the cache key)");
        z->heater_cfg.window_ms = 60000;
        zone_refresh_ff_model_at(0, 600.0f);
    }
    zone_refresh_ff_model_at(0, 300.0f);
    TEST_CHECK(z->pid_cfg.pid_range_c > want, "a lower setpoint: lower hold duty, wider range (recomputed on the setpoint change)");
    z->ff_enabled = false;
    zone_refresh_ff_model_at(0, 300.0f);
    TEST_CHECK(z->pid_cfg.pid_range_c == PID_FUNCTIONAL_RANGE_C, "the model went missing: back to 25 C");
    z->ff_enabled = true, z->ff_tau_s = 0.0f;
    zone_refresh_ff_model_at(0, 600.0f);
    TEST_CHECK(z->pid_cfg.pid_range_c == PID_FUNCTIONAL_RANGE_C, "an invalid model (tau 0): 25 C");
    z->ff_tau_s = 1200.0f, z->ff_dead_time_s = NAN;
    zone_refresh_ff_model_at(0, 600.0f);
    TEST_CHECK(z->pid_cfg.pid_range_c == PID_FUNCTIONAL_RANGE_C, "an invalid model (L NaN): 25 C");
    z->ff_dead_time_s = 200.0f, z->range_pinned = true, z->pid_cfg.pid_range_c = 77.0f;
    zone_refresh_ff_model_at(0, 600.0f);
    TEST_CHECK(z->pid_cfg.pid_range_c == 77.0f, "a pinned zone (host sims) keeps its fixed range");
    z->range_pinned = false, s_exec.at_run = true;
    zone_refresh_ff_model_at(0, 600.0f);
    TEST_CHECK(z->pid_cfg.pid_range_c == 77.0f, "an autotune run keeps its own range");
    s_exec.at_run = false;
}

int main(void)
{
    SIM_PLANT_ASSERT_ABI_FRESH();
    test_reproduces_wide_temp_sweep();
    test_ff_path_selection_and_provenance();
    test_metrics_match_trace();
    test_checkpoint_gain_switch();
    test_checkpoint_end_of_hold();
    test_firmware_paths_live();
    test_ramp_assist();
    test_stretch_cap();
    test_cool_hold_wait();
    test_guards_and_defaults();
    test_bootstrap_pi();
    test_adaptation();
    test_e3i_parity_reference();
    test_c3_loss_model_ff_at_600();
    test_c3_noncircular_accuracy();
    test_c3_non_two_term_plant();
    test_c3_load_model_change_is_about_stored_parameters();
    test_c3_refresh_precedes_taper_and_zone_pass();
    test_stepwise_api();
    test_e3u_derived_pid_range();
    test_boot_table_sets_resolve();
    if (getenv("KILN_SIM_BOOT_TABLE")) test_boot_table();
    printf("sim_firing_eval: %d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
