// sim_lowhold_minon -- LOWHOLD-MINON study driver (docs/sim/LOWHOLD_MINON_STUDY.md). Measurement only, not in any check.
//
// One run per process (the minimum on-time comes from the scratch switch KILN_LHM_MINON_MS in heater_output.c, see
// docs/sim/data/lowhold_minon/heater_output_lhm_scratch.patch.txt; unset = production 10 s, 0 = exact rendering).
// The closed loop is sim_firing_eval (real pid.c, heater_output.c, feedforward, ramp assist, staggered windows).
//
//   sim_lowhold_minon hold <plant> <level_c> <rate_c_per_h> <hold_s>
//   sim_lowhold_minon fire <plant> <cone04|cone6>
// Plants: small20 (size_20min_1z), size1h1z, one_x1, one_x2 (the large one-zone owner kiln, tube, mass x1 / x2), size90min3z,
//         own_bare, own_tube (owner stock three-zone, bare / tube thermocouple), ownerkiln (ownerkiln nominal bracket, 3 zones).
// Gains: SIMC on the exact linearisation of the plant at the hold level (hold) or at 0.8 of the peak (fire), exact feedforward
// (the "ORACLE" arm of the earlier rounds); KILN_LHM_BOOT=1 uses the bootstrap PI instead (no model).
// Output: one CSV line (header with LHM_HDR=1).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "sim_firing_eval.h"
#include "sim_kiln_presets.h"
#include "../drivers/control/heatwork_estimator.h"
#include "../drivers/control/cone_table.h"
#include "../drivers/control/witness_cone.h"
#include "../drivers/control/profile_executor_internal.h"

bool zones_config_get_tc_sheath_tau(uint8_t zone_index, float *out_tau_s)
{
    (void)zone_index;
    if (out_tau_s) *out_tau_s = 0.0f;
    return false;
}
int g_test_failures = 0;
int g_test_count = 0;

/* ---- plants ------------------------------------------------------------------------------------------------------ */
static bool make_plant(const char *name, sim_kiln_cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    if (!strcmp(name, "small20")) return sim_kiln_preset_by_name("size_20min_1z", c);
    if (!strcmp(name, "size90min3z")) return sim_kiln_preset_by_name("size_90min_3z", c);
    if (!strcmp(name, "size1h1z")) {
        sim_kiln_size_params_t p;
        sim_kiln_size_params_default(&p);
        p.size = 3600.0f / 10800.0f;
        p.zones = 1;
        p.sensor_bias = 0.83f;
        p.power_to_mass_mult = 1.0f;
        p.coupling_ratio = 0.5f;
        p.load_mass_mult = 1.0f;
        p.rad_share = 0.30f;
        return sim_kiln_preset_sized(&p, c);
    }
    sim_kiln_owner_params_t o;
    sim_kiln_owner_params_default(&o);
    if (!strcmp(name, "one_x1") || !strcmp(name, "one_x2")) {
        o.tc = SIM_OWNER_TC_TUBE;
        o.zones = 1;
        if (!strcmp(name, "one_x2")) o.c_tot_j_per_c = 44000.0f;
        return sim_kiln_preset_owner(&o, c);
    }
    if (!strcmp(name, "own_bare")) { o.tc = SIM_OWNER_TC_BARE; return sim_kiln_preset_owner(&o, c); }
    if (!strcmp(name, "own_tube")) { o.tc = SIM_OWNER_TC_TUBE; return sim_kiln_preset_owner(&o, c); }
    if (!strcmp(name, "ownerkiln")) {
        sim_kiln_owner_params_real(&o, SIM_OWNER_REAL_OWNERKILN);
        return sim_kiln_preset_owner(&o, c);
    }
    return false;
}

/* ---- oracle gains (copied in shape from sim_autotune_ab.c orc_build / zones_oracle; keep in step) ----------------- */
static bool solve3(double a[3][3], const double *b, int n, double *x)
{
    double m[3][4];
    for (int i = 0; i < n; i++) { for (int j = 0; j < n; j++) m[i][j] = a[i][j]; m[i][n] = b[i]; }
    for (int c = 0; c < n; c++) {
        int p = c;
        for (int r = c + 1; r < n; r++) if (fabs(m[r][c]) > fabs(m[p][c])) p = r;
        if (fabs(m[p][c]) < 1e-12) return false;
        for (int j = 0; j <= n; j++) { double t = m[c][j]; m[c][j] = m[p][j]; m[p][j] = t; }
        for (int r = 0; r < n; r++) if (r != c) { double f = m[r][c] / m[c][c]; for (int j = c; j <= n; j++) m[r][j] -= f * m[c][j]; }
    }
    for (int i = 0; i < n; i++) x[i] = m[i][n] / m[i][i];
    return true;
}
static bool solve_hold(const sim_kiln_cfg_t *cfg, int nz, double t_hold, double *u)
{
    for (int i = 0; i < 3; i++) u[i] = 0.55;
    for (int it = 0; it < 40; it++) {
        float d[3] = {(float)u[0], (float)u[1], (float)u[2]}, r[3];
        if (!sim_kiln_steady_state(cfg, NULL, d, NULL, r)) return false;
        double err[3], worst = 0.0;
        for (int i = 0; i < nz; i++) { err[i] = t_hold - r[i]; if (fabs(err[i]) > worst) worst = fabs(err[i]); }
        if (worst < 0.01) break;
        double jac[3][3];
        for (int j = 0; j < nz; j++) {
            float d2[3] = {d[0], d[1], d[2]}, r2[3];
            d2[j] += 0.01f;
            if (!sim_kiln_steady_state(cfg, NULL, d2, NULL, r2)) return false;
            for (int i = 0; i < nz; i++) jac[i][j] = ((double)r2[i] - (double)r[i]) / 0.01;
        }
        double dx[3];
        if (!solve3(jac, err, nz, dx)) return false;
        for (int i = 0; i < nz; i++) { u[i] += dx[i]; if (u[i] < 0.01) u[i] = 0.01; if (u[i] > 3.0) u[i] = 3.0; }
    }
    return true;
}
static double s_hold_duty[3];
static bool oracle_zones(const sim_kiln_cfg_t *c, double t_hold, sfe_zone_t z[SFE_MAX_ZONES])
{
    const int nz = c->zone_count;
    double u[3];
    if (!solve_hold(c, nz, t_hold, u)) return false;
    float hold[3] = {0, 0, 0};
    for (int i = 0; i < nz; i++) { hold[i] = (float)fmin(u[i], 0.99); s_hold_duty[i] = u[i]; }
    sim_kiln_linearisation_t lu;
    if (!sim_kiln_linearise(c, NULL, hold, &lu)) return false;
    const double amb = c->zone[0].plant.ambient_c, dtc = t_hold - amb;
    for (int i = 0; i < nz; i++) {
        double k = lu.k_own[i], tau = lu.tau_u_own_s[i], l = lu.l_u_own_s[i];
        if (!(k > 0.0) || !isfinite(tau) || !isfinite(l)) return false;
        if (l < 30.0) l = 30.0;
        const double kp = tau / (k * 2.0 * l), ti = fmin(tau, 8.0 * l);
        const double keff = dtc / u[i];
        const double kcl = lu.k_climb_c_per_s[i], trans = lu.transport_s[i];
        z[i].pid = (pid_cfg_t){.kp = (float)kp, .ki = (float)(kp / ti), .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f, .pid_range_c = 25.0f};
        z[i].ff_enabled = true, z[i].ff_k_dc = (float)keff, z[i].ff_tau_s = (float)(keff / kcl), z[i].ff_dead_time_s = (float)(trans + 60.0);
        for (int j = 0; j < SFE_MAX_ZONES; j++) z[i].coupling_row[j] = 0.0f;
        z[i].diag_measured = false, z[i].diag_k_dc = 0.0f;
        const double uhp = fmin(1.0, dtc / keff);
        const double r = 2.0 * kcl * (1.0 - uhp) * (trans + 30.0);
        z[i].pid.pid_range_c = (float)fmax(25.0, r);
    }
    return true;
}

/* ---- cone scorer (copied from sim_tube_study.c cone_ref / cone_temp_for_f / cone_offset; keep in step) ---------------- */
#define CT_N 1300
static float s_ct_f[CT_N + 1][HEATWORK_KINETICS_COUNT];
static double s_ct_rate;
static void cone_ref(double rate)
{
    if (s_ct_rate == rate) return;
    heatwork_state_t h;
    heatwork_reset(&h);
    const float dt = (float)(360.0 / rate);
    int k = 0;
    for (double t = 400.0; k <= CT_N; t += rate / 3600.0 * (double)dt) {
        heatwork_accumulate(&h, (float)t, true, dt, true);
        while (k <= CT_N && t >= 400.0 + (double)k) { for (int c = 0; c < HEATWORK_KINETICS_COUNT; c++) s_ct_f[k][c] = (float)h.f[c]; k++; }
    }
    s_ct_rate = rate;
}
static double cone_temp_for_f(int c, double f)
{
    if (!(f > 0.0)) return -1.0;
    if (f > (double)s_ct_f[CT_N][c]) return 1.0e9;
    int lo = 0;
    while (lo < CT_N && (double)s_ct_f[lo + 1][c] < f) lo++;
    const double f0 = (double)s_ct_f[lo][c], f1 = (double)s_ct_f[lo + 1][c];
    return 400.0 + (double)lo + (f1 > f0 ? (f - f0) / (f1 - f0) : 0.0);
}
static double cone_offset(int c, double f, double rate)
{
    cone_ref(rate);
    const double te = cone_temp_for_f(c, f);
    if (te < 0.0) return -9.0;
    if (te > 1.0e8) return 9.0;
    const double t0 = cone_temp_for_f(c, 1.0);
    double o;
    if (te >= t0) { const int n = witness_neighbour_cone(c, +1); o = n < 0 ? 9.0 : (te - t0) / (cone_temp_for_f(n, 1.0) - t0); }
    else { const int n = witness_neighbour_cone(c, -1); o = n < 0 ? -9.0 : (te - t0) / (t0 - cone_temp_for_f(n, 1.0)); }
    return o < -9.0 ? -9.0 : (o > 9.0 ? 9.0 : o);
}
static int cone_index(const char *label)
{
    for (int i = 0; i < cone_table_count(); i++) if (!strcmp(cone_table_get(i)->cone_label, label)) return i;
    return -1;
}

/* ---- trace accumulation ------------------------------------------------------------------------------------------ */
typedef struct {
    int nz;
    double level;                 /* hold level, C (hold mode) */
    sfe_session_t *S;
    long tick;
    bool in_hold;
    long hold_ticks, hold_begin_tick;
    double sum_r[3], sum_t[3], max_r[3], min_r[3], max_t[3], min_t[3];
    double ent_r[3], ent_t[3];    /* highest reading / element minus level in the first 1200 s of the hold */
    long edges[3];
    bool prev_on[3];
    /* steady part: last 3600 s of the setpoint-at-level interval is only known at the end, so keep a ring of the readings */
    float *rd_hist[3];
    long hist_n;
    heatwork_state_t hw[3];
    bool hw_on;
} acc_t;
static acc_t A;

static void trace_cb(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES], const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    (void)ctx; (void)t_s; (void)duty;
    A.tick++;
    if (A.hw_on) {
        sim_kiln_state_t *st = sfe_plant_state(A.S);
        for (int i = 0; i < A.nz; i++) heatwork_accumulate(&A.hw[i], st->zone[i].sensor_node_c, true, 1.0f, true);
    }
    if (A.level > 0.0) {
        const bool at = (double)sp[0] >= A.level - 0.01;
        if (at) {
            if (!A.in_hold) { A.in_hold = true; A.hold_begin_tick = A.tick; for (int i = 0; i < A.nz; i++) A.prev_on[i] = relay[i]; }
            for (int i = 0; i < A.nz; i++) {
                const double r = (double)rd[i], e = (double)sfe_zone_element_c(A.S, i);
                A.sum_r[i] += r; A.sum_t[i] += e;
                if (r > A.max_r[i]) A.max_r[i] = r;
                if (r < A.min_r[i]) A.min_r[i] = r;
                if (e > A.max_t[i]) A.max_t[i] = e;
                if (e < A.min_t[i]) A.min_t[i] = e;
                if (A.tick - A.hold_begin_tick < 1200) { if (r - A.level > A.ent_r[i]) A.ent_r[i] = r - A.level; if (e - A.level > A.ent_t[i]) A.ent_t[i] = e - A.level; }
                if (relay[i] && !A.prev_on[i]) A.edges[i]++;
                A.prev_on[i] = relay[i];
                if (A.hist_n < 40000) A.rd_hist[i][A.hist_n] = (float)r;
            }
            A.hist_n++;
            A.hold_ticks++;
        }
    }
}

static void init_acc(int nz, double level, sfe_session_t *S)
{
    memset(&A, 0, sizeof(A));
    A.nz = nz; A.level = level; A.S = S;
    for (int i = 0; i < 3; i++) {
        A.max_r[i] = A.max_t[i] = -1e9; A.min_r[i] = A.min_t[i] = 1e9; A.ent_r[i] = A.ent_t[i] = -1e9;
        A.rd_hist[i] = (float *)calloc(40000, sizeof(float));
        heatwork_reset(&A.hw[i]);
    }
}

int main(int argc, char **argv)
{
    if (getenv("LHM_HDR")) {
        printf("mode,plant,gains,level_c,rate_c_h,minon_ms,nz,hold_s,mean_read,peak_read,trough_read,mean_true,peak_true,trough_true,entry_ovs_read,entry_ovs_true,ops_per_h_zone,steady_mean_read,steady_p2p_read,end_s\n");
        printf("#fire: mode,plant,gains,cone,0,minon_ms,nz,total_s,cone_off_mean,cone_off_worst_abs,ops_total_zone_mean,ops_z0,ops_z1,ops_z2,timed_out,relay_cycles,trip_note,0,0,0\n");
        return 0;
    }
    if (argc < 4) { fprintf(stderr, "usage: hold <plant> <level> <rate> <hold_s> | fire <plant> <cone04|cone6>\n"); return 2; }
    if (!strcmp(argv[1], "duty")) { /* steady hold duty per zone at a level: the on-time per 60 s window it asks for */
        sim_kiln_cfg_t c;
        double u[3] = {0, 0, 0};
        if (argc < 4 || !make_plant(argv[2], &c) || !solve_hold(&c, c.zone_count, atof(argv[3]), u)) { printf("duty,%s,%s,fail\n", argv[2], argc > 3 ? argv[3] : "?"); return 1; }
        printf("duty,%s,%s,%d,%.4f,%.4f,%.4f\n", argv[2], argv[3], c.zone_count, u[0], c.zone_count > 1 ? u[1] : 0.0, c.zone_count > 2 ? u[2] : 0.0);
        return 0;
    }
    const bool fire = !strcmp(argv[1], "fire");
    const char *pname = argv[2];
    const char *e = getenv("KILN_LHM_MINON_MS");
    const long minon_ms = e ? atol(e) : 10000;
    sfe_cfg_t cfg;
    sfe_cfg_default(&cfg);
    if (!make_plant(pname, &cfg.plant)) { fprintf(stderr, "bad plant %s\n", pname); return 2; }
    const int nz = cfg.plant.zone_count;
    if (getenv("KILN_LHM_AMB")) { const float da = (float)atof(getenv("KILN_LHM_AMB")); for (int i = 0; i < nz; i++) cfg.plant.zone[i].plant.ambient_c += da; } /* replicate: shifts the start state, so the window phases and noise differ */
    cfg.heater = (heater_output_cfg_t){ .window_ms = 60000, .min_on_ms = 10000, .min_off_ms = 2000 };
    cfg.relay_lag_s = 0.5f;
    cfg.ramp_assist = true;
    cfg.stagger_windows = true;
    cfg.dwell_lock = true;
    cfg.reseed_on_range_reentry = false;
    double level = 0.0, rate = 0.0, hold_s = 0.0, tref;
    const char *cone = NULL;
    if (!fire) {
        if (argc < 6) { fprintf(stderr, "hold needs level rate hold_s\n"); return 2; }
        level = atof(argv[3]); rate = atof(argv[4]); hold_s = atof(argv[5]);
        cfg.n_seg = 1;
        cfg.seg[0] = (sfe_seg_t){ .rate_c_per_hr = (float)rate, .target_c = (float)level, .hold_s = (float)hold_s };
        tref = level;
    } else {
        cone = argv[3];
        if (!strcmp(cone, "cone04c")) { /* bisque with a candling hold (90 C, 2 h) first */
            cfg.n_seg = 4;
            cfg.seg[0] = (sfe_seg_t){60.0f, 90.0f, 7200.0f};
            cfg.seg[1] = (sfe_seg_t){150.0f, 600.0f, 0.0f};
            cfg.seg[2] = (sfe_seg_t){300.0f, 950.0f, 0.0f};
            cfg.seg[3] = (sfe_seg_t){120.0f, 1062.8f, 600.0f};
            tref = 0.8 * 1062.8;
        } else if (!strcmp(cone, "cone04")) {
            cfg.n_seg = 3;
            cfg.seg[0] = (sfe_seg_t){150.0f, 600.0f, 0.0f};
            cfg.seg[1] = (sfe_seg_t){300.0f, 950.0f, 0.0f};
            cfg.seg[2] = (sfe_seg_t){120.0f, 1062.8f, 600.0f};
            tref = 0.8 * 1062.8;
        } else {
            cfg.n_seg = 3;
            cfg.seg[0] = (sfe_seg_t){150.0f, 600.0f, 0.0f};
            cfg.seg[1] = (sfe_seg_t){300.0f, 1100.0f, 0.0f};
            cfg.seg[2] = (sfe_seg_t){120.0f, 1222.2f, 600.0f};
            tref = 0.8 * 1222.2;
        }
        if (!strcmp(pname, "ownerkiln")) tref = 600.0; /* the fitted plant is trusted below 600 C */
    }
    const char *gains = "oracle";
    if (getenv("KILN_LHM_BOOT") || !oracle_zones(&cfg.plant, tref, cfg.zone)) {
        sfe_bootstrap_apply(&cfg, 1300.0f, SFE_BOOT_DEFAULT);
        gains = "boot";
    }
    cfg.trace = trace_cb;
    static sfe_result_t res;
    sfe_session_t *S = sfe_open(&cfg, &res);
    if (!S) { fprintf(stderr, "sfe_open failed\n"); return 3; }
    init_acc(nz, level, S);
    int cone_idx = -1;
    double finish_rate = 120.0;
    if (fire) { cone_idx = cone_index(strncmp(cone, "cone04", 6) == 0 ? "04" : "6"); A.hw_on = true; }
    while (sfe_step(S)) { }
    sfe_close(S);
    if (!fire) {
        const double n = (double)A.hold_ticks;
        double mr = 0, mt = 0, pr = -1e9, tr = 1e9, pt = -1e9, tt = 1e9, er = -1e9, et = -1e9, ops = 0;
        for (int i = 0; i < nz; i++) {
            mr += A.sum_r[i] / n / nz; mt += A.sum_t[i] / n / nz;
            if (A.max_r[i] > pr) pr = A.max_r[i];
            if (A.min_r[i] < tr) tr = A.min_r[i];
            if (A.max_t[i] > pt) pt = A.max_t[i];
            if (A.min_t[i] < tt) tt = A.min_t[i];
            if (A.ent_r[i] > er) er = A.ent_r[i];
            if (A.ent_t[i] > et) et = A.ent_t[i];
            ops += (double)A.edges[i] / (n / 3600.0) / nz;
        }
        /* steady: the last 3600 s of the hold, mean of zone means and worst zone peak-to-peak of the reading */
        double sm = 0.0, sp2p = 0.0;
        const long hn = A.hist_n < 40000 ? A.hist_n : 40000;
        const long s0 = hn > 3600 ? hn - 3600 : 0;
        for (int i = 0; i < nz; i++) {
            double s = 0, lo = 1e9, hi = -1e9;
            for (long k = s0; k < hn; k++) { s += A.rd_hist[i][k]; if (A.rd_hist[i][k] < lo) lo = A.rd_hist[i][k]; if (A.rd_hist[i][k] > hi) hi = A.rd_hist[i][k]; }
            sm += s / (double)(hn - s0) / nz;
            if (hi - lo > sp2p) sp2p = hi - lo;
        }
        printf("hold,%s,%s,%.0f,%.0f,%ld,%d,%.0f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.0f\n", pname, gains, level, rate, minon_ms, nz, n,
               mr, pr, tr, mt, pt, tt, er, et, ops, sm, sp2p, (double)res.total_s);
    } else {
        double cm = 0, cw = 0, opsm = 0;
        for (int i = 0; i < nz; i++) {
            const double c = cone_offset(cone_idx, A.hw[i].f[cone_idx], finish_rate);
            cm += c / nz;
            if (fabs(c) > fabs(cw)) cw = c;
            opsm += (double)res.relay_cycles_zone[i] / nz;
        }
        printf("fire,%s,%s,%s,0,%ld,%d,%.0f,%.3f,%.3f,%.1f,%u,%u,%u,%d,%u,-,0,0,0\n", pname, gains, cone, minon_ms, nz, (double)res.total_s, cm, cw, opsm,
               (unsigned)res.relay_cycles_zone[0], (unsigned)(nz > 1 ? res.relay_cycles_zone[1] : 0), (unsigned)(nz > 2 ? res.relay_cycles_zone[2] : 0),
               res.timed_out ? 1 : 0, (unsigned)res.relay_cycles);
    }
    return 0;
}
