// sim_autotune_ab.c -- S4 of docs/AUTOTUNE_ALL_ZONES_PLAN.md (sec 7.4): the A/B decision gate.
//
// Scores the all-zones autotune result (M1) against an oracle by FIRING each arm's gains through the S3 evaluator
// (sim_firing_eval.c: real pid.c, heater_output.c, zone_coupling_solve.c, profile_executor_feedforward.c) with the real
// thermal_guard.c ticked on every control tick (guards 1..7 as the firmware runs them; guard 8 off as shipped).
//
// Arms (each mapped to the config the firmware would hold, then fired):
//   ORACLE    the gain rule on the exact linearisation of the firing plant at the preset's true T_test (the reference)
//   M1        the autotune result: S2a harness run (find-it-while-climbing T_test via the (b') detector, dwell, relay on the
//             mean, matched Ku/Tu), turned into gains by the SAME rule as ORACLE
//   ORACLE-B  M1 plus the exact secant coupling matrix from sim truth (one arm, closes decision 4's build gate; no M1+B)
//   M2        open-loop balanced step from rest (informational)
//   BOOT      the S3 bootstrap PI with no model (informational baseline, an untuned kiln)
// The S2a harness (test_autotune_allzones_ident.c) is #included, so the identification IS the S2a sweep's run_scenario().
//
// Gain rule (RULE_TL, default): zone i gets kp_i = w_i Ku / 2.2, Ti = 2.2 Tu (Tyreus-Luyben on the weighted common mode, as the
// plan's "M1-TL from the relay"). Ku/Tu for M1 are the MATCHED ultimate point (aaz_fopdt_at_w + aaz_ultimate_point, plan S2a
// round 3), never the relay's describing-function gain (aaz_relay_fit_t.ku_c_df). RULE_SIMC: per zone SIMC PI (kp = tau/(2 K L),
// Ti = min(tau, 8 L)) from each zone's relay-matched FOPDT. The feedforward model is (K_i, tau = K_i/k'_cp, L_i).
//
// Env: KILN_SIM_AB_SEEDS (default 5), KILN_SIM_AB_SET=check|default|full, KILN_SIM_AB_RULE=tl|simc, KILN_SIM_AB_CT=none|model,
// KILN_SIM_AB_CSV=<path> (per-seed rows), KILN_SIM_AB_VERDICT_EXIT=1 (exit code = verdict), KILN_SIM_AB_ONLY=<substring>,
// KILN_SIM_AB_TAUGUARD=0|1|2, KILN_SIM_AB_TABLE=1 (per-preset table). Mode: sim_autotune_ab --verdict <csv>.
#include <math.h>
#include <time.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_autotune_allzones_ident.c" /* statics: run_scenario, run_m2, truth_build, solve_hold, ct_of_t, hold_cfg ... */
#include "sim_firing_eval.h"
#include "../drivers/control/thermal_guard.h"

int g_test_failures = 0;
int g_test_count = 0;

#define AB_NZ 3
#define AB_RING 450 /* last 450 s of the final hold: the p-p ripple window */
enum { A_ORACLE = 0, A_M1, A_ORB, A_M2, A_BOOT, A_ORSIMC, A_NARM };
static const char *const k_arm_name[A_NARM] = {"ORACLE", "M1", "ORACLE-B", "M2", "BOOT", "ORACLE-SIMC"};
typedef enum { RULE_TL = 0, RULE_SIMC = 1 } rule_t;
static rule_t g_rule = RULE_TL;
static double g_tau_cap_x = 0.0;  /* tau guard: the tau a SIMC gain is computed from is min(K/k', cap x (L + window/2)); 0 = no guard (plan as written). KILN_SIM_AB_TAUGUARD=<cap> */
static bool g_use_dwell_kp = false; /* tau = K/k'_dwell instead of K/k'_cp */
static ct_mode_t g_ct = CT_NONE; /* owner decision 10: no commissioned CT is the baseline */
/* Actuator window: the firing runs through heater_output.c (60 s window), the S1 linearisation and the S2a harness relay do not. The gain rule adds
 * half a window to the dead time (zero-order-hold mean delay) before taking the ultimate point, in BOTH ORACLE and M1 (same rule). KILN_SIM_AB_WINDELAY=0
 * removes it (measured in the plan, section "S4 result"; pending coordinator). */
static double g_win_delay_s = 30.0;
static int g_window_ms = 60000;      /* heater_output window (firmware 60 s); KILN_SIM_AB_WINDOW_MS shortens it for the fast-kiln sensitivity */
static const char *g_ablate = NULL;  /* KILN_SIM_AB_ABLATE=K|TAU|GAINS|L|W|ALL: replace that part of the M1 result by the oracle value (which identified quantity costs the gate) */
static const struct orc_s *g_orc_abl;

/* ---------------- presets ---------------- */
typedef struct { const char *name; const char *cls; bool bringup; } ab_preset_t;
static bool ab_preset(const char *name, sim_kiln_cfg_t *c)
{
    if (!strcmp(name, "asym_unc_power70") || !strcmp(name, "asym_unc_toploss")) { /* the UNCOUPLED twins of big_uneven_power70 / big_top_loss_x1p5 */
        sim_kiln_big_params_t p;
        sim_kiln_big_params_default(&p);
        p.rad_share = 0.30f, p.coupling_ratio = 0.0f;
        if (!strcmp(name, "asym_unc_power70")) p.zone_power_frac[0] = 0.7f; else p.top_loss_mult = 1.5f;
        return sim_kiln_preset_big(&p, c);
    }
    for (int k = 0; k_hold_presets[k].name; k++)
        if (!strcmp(name, k_hold_presets[k].name)) {
            if (!hold_cfg(k_hold_presets[k].hold, k_hold_presets[k].size, c)) return false;
            if (k_hold_presets[k].z0_hold > 0.0) c->zone[0].plant.heater_power_w *= (float)(k_hold_presets[k].hold / k_hold_presets[k].z0_hold);
            return true;
        }
    return sim_kiln_preset_by_name(name, c);
}
/* class: ctl = negative control (equal power, uncoupled), asym = asymmetric coupled (required), unc = asymmetric uncoupled twin, big = other big presets,
 * size = size-generator and A0 small kilns (pwr / bias variants), hold = hold-limited kilns */
static const ab_preset_t k_presets_check[] = {
    {"big_uncoupled", "ctl", false}, {"big_uneven_power70", "asym", false}, {"asym_unc_power70", "unc", false}, {"size_3h_3z_pwr0p7", "size", false}, {"hold_0p86", "hold", false}, {NULL, NULL, false}};
static const ab_preset_t k_presets_default[] = {
    {"big_uncoupled", "ctl", true}, {"big_uneven_power70", "asym", true}, {"big_top_loss_x1p5", "asym", true}, {"big_dead_time_x2", "asym", false},
    {"big_underpowered_top", "asym", false}, {"big_coupling_strong", "big", false}, {"big_coupling_vstrong", "big", false},
    {"asym_unc_power70", "unc", false}, {"asym_unc_toploss", "unc", false},
    {"size_20min_1z", "size", false}, {"small_tau15", "size", false}, {"small_tau15_b20", "size", false}, {"small_tau30_b50", "size", false},
    {"small_tau30_pwr0p7", "size", false}, {"small_tau30_pwr1p5", "size", false}, {"small_tau60_pwr0p7", "size", false}, {"small_tau60_pwr1p5", "size", false},
    {"size_90min_3z", "size", false}, {"size_3h_3z", "size", false}, {"size_3h_3z_b20", "size", false}, {"size_3h_3z_pwr0p7", "size", true}, {"size_6h_3z", "size", false},
    {"hold_0p86", "hold", false}, {"hold_1p10", "hold", false}, {"hold_1p20", "hold", false}, {"hold_1p10_6h", "hold", false}, {NULL, NULL, false}};

/* ---------------- the exact reference (sim ground truth on the FIRING plant) ---------------- */
typedef struct orc_s {
    bool ok;
    int nz;
    double t_amb, t_hold, dt_c, uh[AB_NZ], w[AB_NZ], ku_c, tu_c;
    double k_own[AB_NZ], tau_own[AB_NZ], l_own[AB_NZ], kcl[AB_NZ], trans[AB_NZ], ginc[AB_NZ][AB_NZ];
} orc_t;

static bool orc_build(const sim_kiln_cfg_t *c, double t_hold, orc_t *o)
{
    memset(o, 0, sizeof(*o));
    o->nz = c->zone_count;
    o->t_amb = c->zone[0].plant.ambient_c;
    o->t_hold = t_hold;
    o->dt_c = t_hold - o->t_amb;
    double u[3];
    if (!solve_hold(c, o->nz, t_hold, u)) return false;
    float hold[3] = {0, 0, 0}, wt[3] = {1, 1, 1};
    double sum = 0.0;
    for (int i = 0; i < o->nz; i++) sum += u[i];
    for (int i = 0; i < o->nz; i++) { o->uh[i] = u[i]; o->w[i] = u[i] / (sum / o->nz); hold[i] = (float)fmin(u[i], 0.99); wt[i] = (float)o->w[i]; }
    sim_kiln_linearisation_t lw, lu;
    if (!sim_kiln_linearise_weighted(c, NULL, hold, wt, &lw) || !sim_kiln_linearise(c, NULL, hold, &lu)) return false;
    o->ku_c = (double)lw.ku_k_common / (double)lw.k_common;
    o->tu_c = (double)lw.tu_common_s;
    if (g_win_delay_s > 0.0 && isfinite(lw.tau_u_common_s) && isfinite(lw.l_u_common_s)) {
        aaz_fopdt_t f = {(double)lw.k_common, (double)lw.tau_u_common_s, (double)lw.l_u_common_s + g_win_delay_s, true};
        double tu, ku;
        if (aaz_ultimate_point(&f, &tu, &ku)) o->ku_c = ku, o->tu_c = tu;
    }
    for (int i = 0; i < o->nz; i++) {
        o->k_own[i] = lu.k_own[i], o->tau_own[i] = lu.tau_u_own_s[i], o->l_own[i] = lu.l_u_own_s[i] + g_win_delay_s;
        o->kcl[i] = lu.k_climb_c_per_s[i], o->trans[i] = lu.transport_s[i];
        for (int j = 0; j < o->nz; j++) o->ginc[i][j] = lu.g_inc[i][j];
    }
    o->ok = isfinite(o->ku_c) && isfinite(o->tu_c) && o->ku_c > 0.0 && o->tu_c > 0.0;
    return o->ok;
}

static void set_pid(sfe_zone_t *z, double kp, double ti)
{
    z->pid = (pid_cfg_t){.kp = (float)kp, .ki = (float)(kp / ti), .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f, .pid_range_c = 25.0f};
}
static void set_ff(sfe_zone_t *z, double k, double tau, double l)
{
    z->ff_enabled = true, z->ff_k_dc = (float)k, z->ff_tau_s = (float)tau, z->ff_dead_time_s = (float)l;
    for (int j = 0; j < SFE_MAX_ZONES; j++) z->coupling_row[j] = 0.0f;
    z->diag_measured = false, z->diag_k_dc = 0.0f;
}
static double simc_tau_guard(double tau, double l_eff)
{
    return (g_tau_cap_x > 0.0 && tau > g_tau_cap_x * l_eff) ? g_tau_cap_x * l_eff : tau;
}
static void simc_gains(double k, double tau, double l, double *kp, double *ti)
{
    if (l < 30.0) l = 30.0;
    *kp = tau / (k * 2.0 * l);
    *ti = fmin(tau, 8.0 * l);
}

static void zones_oracle(const orc_t *o, rule_t rule, sfe_zone_t z[SFE_MAX_ZONES])
{
    for (int i = 0; i < o->nz; i++) {
        double kp, ti;
        if (rule == RULE_TL) kp = o->w[i] * o->ku_c / 2.2, ti = 2.2 * o->tu_c;
        else simc_gains(o->k_own[i], o->tau_own[i], o->l_own[i], &kp, &ti);
        set_pid(&z[i], kp, ti);
        double keff = o->dt_c / o->uh[i];
        set_ff(&z[i], keff, keff / o->kcl[i], o->trans[i]);
    }
}

/* secant-scaled exact matrix rows (the S2b consumer's "Gsec_true"): row i scaled so that row . u_hold = T_hold - T_amb */
static void add_exact_matrix(const orc_t *o, sfe_zone_t z[SFE_MAX_ZONES])
{
    for (int i = 0; i < o->nz; i++) {
        double gu = 0.0;
        for (int j = 0; j < o->nz; j++) gu += o->ginc[i][j] * o->uh[j];
        double s = o->dt_c / gu;
        for (int j = 0; j < o->nz; j++) if (j != i) z[i].coupling_row[j] = (float)(s * o->ginc[i][j]);
        z[i].diag_measured = true;
        z[i].diag_k_dc = (float)(s * o->ginc[i][i]);
    }
}

/* ---------------- M1 / M2 gains from the identification run ---------------- */
/* stage 3 = relay on the mean (matched Ku/Tu), 2 = dwell result without a relay (SIMC on the secant K and the climb tau, flagged), 1 = checkpoint
 * result only (the run stopped at the checkpoint), 0 = no result */
static int m1_zones(const res_t *r, int nz, rule_t rule, sfe_zone_t z[SFE_MAX_ZONES], double *ku_used, double *tu_used)
{
    const struct est_s *e = &r->est;
    int stage = 0;
    if (e->dwell_ok) stage = (e->relay_ok && e->mc_ok && isfinite(e->mc_ku) && e->mc_ku > 0.0 && isfinite(e->mc_tu) && e->mc_tu > 0.0) ? 3 : 2;
    else if (e->t_cp > 0.0 && e->u_cp[0] > 0.0) stage = 1;
    if (stage == 0) return 0;
    /* THE matched ultimate point: aaz_fopdt_at_w (done in the S2a run, e->mc) then aaz_ultimate_point, here with the half-window added to L */
    double mku = e->mc_ku, mtu = e->mc_tu;
    if (stage == 3 && g_win_delay_s > 0.0) {
        aaz_fopdt_t fw = e->mc;
        fw.l_s += g_win_delay_s;
        if (!aaz_ultimate_point(&fw, &mtu, &mku)) mku = e->mc_ku, mtu = e->mc_tu;
    }
    *ku_used = stage == 3 ? mku : NAN;
    *tu_used = stage == 3 ? mtu : NAN;
    for (int i = 0; i < nz; i++) {
        double t_hold = stage >= 2 ? e->t_test : e->t_cp;
        double ksec = stage >= 2 ? e->k_i[i] : (e->t_cp - e->t_amb) / e->u_cp[i];
        double kpr = g_use_dwell_kp ? (e->kp_dw[i] > 0 ? e->kp_dw[i] : e->kp_cp[i]) : (e->kp_cp[i] > 0 ? e->kp_cp[i] : e->kp_dw[i]);
        if (!(kpr > 0.0)) kpr = e->kp_ramp[i];
        double tau_relay = stage == 3 ? (e->zf_ok[i] ? e->zf[i].tau_s : e->mc.tau_s) : 0.0;
        double tau_c = kpr > 0.0 ? ksec / kpr : (tau_relay > 0.0 ? tau_relay : 600.0);
        double l = (stage == 3 && e->zf_ok[i]) ? e->zf[i].l_s : (e->tan_l[i] > 0.0 ? e->tan_l[i] : 60.0);
        double tau_ff = tau_c;
        double kp, ti;
        if (stage == 3 && rule == RULE_TL) kp = e->w_i[i] * mku / 2.2, ti = 2.2 * mtu;
        else if (stage == 3 && e->zf_ok[i]) simc_gains(e->k_inc[i] > 0 ? e->k_inc[i] : ksec, e->zf[i].tau_s, l + g_win_delay_s, &kp, &ti);
        else simc_gains(ksec, simc_tau_guard(tau_ff, l + g_win_delay_s), l + g_win_delay_s, &kp, &ti);
        double ffk = ksec, fftau = tau_ff, ffl = l;
        if (g_ablate && g_orc_abl) {
            const orc_t *o = g_orc_abl;
            bool all = !strcmp(g_ablate, "ALL");
            double keff = o->dt_c / o->uh[i];
            if (all || !strcmp(g_ablate, "K")) ffk = keff, fftau = keff / kpr;
            if (all || !strcmp(g_ablate, "TAU")) fftau = keff / o->kcl[i];
            if (all || !strcmp(g_ablate, "L")) ffl = o->trans[i];
            if (all || !strcmp(g_ablate, "GAINS")) { if (rule == RULE_TL) kp = o->w[i] * o->ku_c / 2.2, ti = 2.2 * o->tu_c; else simc_gains(o->k_own[i], o->tau_own[i], o->l_own[i], &kp, &ti); }
            if (!strcmp(g_ablate, "W") && rule == RULE_TL) kp = o->w[i] * mku / 2.2;
        }
        set_pid(&z[i], kp, ti);
        set_ff(&z[i], ffk, fftau, ffl);
        (void)t_hold;
    }
    return stage;
}

static bool m2_zones(const res_t *m, int nz, sfe_zone_t z[SFE_MAX_ZONES])
{
    if (!m->est.m2_ok) return false;
    for (int i = 0; i < nz; i++) {
        const aaz_fopdt_t *f = &m->est.m2f[i];
        if (!(f->k > 0.0 && f->tau_s > 0.0)) return false;
        double kp, ti;
        simc_gains(f->k, f->tau_s, (f->l_s > 0.0 ? f->l_s : 60.0) + g_win_delay_s, &kp, &ti);
        set_pid(&z[i], kp, ti);
        set_ff(&z[i], f->k, f->tau_s, f->l_s > 0.0 ? f->l_s : 60.0);
    }
    return true;
}

/* ---------------- one firing, scored, with the real guards ---------------- */
typedef struct {
    bool ran, reached, timed_out;
    int stage, guard_trips, guard_reason, guard_zone;
    double guard_t_s;
    char guard_detail[96];
    double tpeak_h, rms, lag, over, spread, rspread, relays, pp, s8w, energy, total_h, final_off, entry_over_last;
    double rms_post, over_post; /* bring-up runs: after the checkpoint switch */
} fm_t;

typedef struct {
    int nz;
    float dt;
    thermal_guard_state_t gs[AB_NZ];
    thermal_guard_cfg_t gc[AB_NZ];
    float prev_sp[AB_NZ];
    bool have_prev, guards_on;
    long guard_calls;
    int trips, reason, tzone;
    char detail[96];
    double ttrip;
    float ring[AB_NZ][AB_RING];
    long nring;
    double sw_t, sq[AB_NZ], cp_watch;
    bool cp_reached;
    long nsq;
    double over_post;
} tctx_t;

static void tctx_init(tctx_t *c, int nz, const sfe_zone_t z[SFE_MAX_ZONES], double max_temp_c, bool guards_on)
{
    memset(c, 0, sizeof(*c));
    c->nz = nz, c->dt = 1.0f, c->guards_on = guards_on, c->sw_t = -1.0, c->over_post = -1e9;
    for (int i = 0; i < nz; i++) {
        thermal_guard_reset(&c->gs[i]);
        memset(&c->gc[i], 0, sizeof(c->gc[i]));
        c->gc[i].max_temp_c = (float)max_temp_c;
        c->gc[i].climb_window_floor_s = thermal_guard_derive_climb_window_floor_s(z[i].ff_tau_s, z[i].ff_dead_time_s, z[i].ff_enabled); /* real function, as profile_executor.c */
    }
}

static void trace_cb(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES], const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    (void)relay;
    tctx_t *c = (tctx_t *)ctx;
    if (c->cp_watch > 0.0 && c->sw_t < 0.0) { /* the checkpoint hold ends when the setpoint leaves T_cp upward (bring-up runs: statistics after the gain switch) */
        if (sp[0] >= (float)c->cp_watch - 0.01f) c->cp_reached = true;
        if (c->cp_reached && sp[0] > (float)c->cp_watch + 0.2f) c->sw_t = t_s;
    }
    for (int i = 0; i < c->nz; i++) {
        c->ring[i][c->nring % AB_RING] = rd[i];
        if (c->sw_t >= 0.0 && t_s >= (float)c->sw_t) {
            double e = (double)rd[i] - (double)sp[i];
            c->sq[i] += e * e;
            if (e > c->over_post) c->over_post = e;
        }
        if (c->guards_on) {
            /* what profile_executor.c does per tick: sanity rate = min(configured 0.5 C/min, the zone's own ramp rate); guard 4's band widens to
             * the ramp-lock band + 5 C while a ramp lags (the executor keys it on ramp_lock_held; here: the zone reads over 20 C below its setpoint) */
            float rate_cpm = c->have_prev ? fabsf(sp[i] - c->prev_sp[i]) / c->dt * 60.0f : 0.0f;
            thermal_guard_cfg_t gcfg = c->gc[i];
            gcfg.sanity_rate_c_per_min = (rate_cpm > 0.0f && rate_cpm < 0.5f) ? rate_cpm : 0.5f;
            gcfg.drift_hysteresis_c = (sp[i] - rd[i] > 20.0f) ? 30.0f : 25.0f;
            gcfg.frozen_window_s = 1.0e9f; /* guard 7 (frozen sensor) is OFF here: the sim reading carries no noise, so a steady hold looks frozen; every other guard is live */
            thermal_guard_input_t gin;
            memset(&gin, 0, sizeof(gin));
            gin.sensor_ok = true, gin.measurement_c = rd[i], gin.setpoint_c = sp[i], gin.commanded_duty = duty[i], gin.dt_s = c->dt;
            c->guard_calls++;
            if (thermal_guard_tick(&c->gs[i], &gcfg, &gin)) {
                c->trips++;
                if (c->trips == 1) { c->reason = (int)c->gs[i].reason, c->tzone = i, c->ttrip = t_s; snprintf(c->detail, sizeof c->detail, "%s", c->gs[i].detail); }
            }
        }
        c->prev_sp[i] = sp[i];
    }
    if (c->sw_t >= 0.0 && t_s >= (float)c->sw_t) c->nsq++;
    c->have_prev = true;
    c->nring++;
}

static void score(const sfe_result_t *r, const tctx_t *c, int nz, fm_t *m)
{
    m->ran = true;
    m->reached = r->reached_peak;
    m->timed_out = r->timed_out || r->plant_substep_capped;
    m->tpeak_h = r->reached_peak ? r->time_to_peak_s / 3600.0 : NAN;
    for (int i = 0; i < nz; i++) {
        if (r->ramp_rms_c[i] > m->rms) m->rms = r->ramp_rms_c[i];
        if (r->entry_overshoot_c[i] > m->over) m->over = r->entry_overshoot_c[i];
        if (r->final_entry_overshoot_c[i] > m->entry_over_last) m->entry_over_last = r->final_entry_overshoot_c[i];
        if (fabs(r->final_smoothed_err_c[i]) > m->final_off) m->final_off = fabs(r->final_smoothed_err_c[i]);
    }
    m->lag = r->ramp_lock_s / 3600.0; /* hours the schedule was frozen by the 25 C ramp lock: the ramp-tracking lag (max smoothed lag is pinned at the lock band) */
    m->spread = r->hold_spread_max_c;
    m->rspread = r->ramp_spread_max_c;
    m->relays = (double)r->relay_cycles;
    m->s8w = r->s8_window_max_c_per_min;
    m->energy = r->energy_kwh;
    m->total_h = r->total_s / 3600.0;
    long n = c->nring < AB_RING ? c->nring : AB_RING;
    for (int i = 0; i < nz; i++) {
        float mx = -1e9f, mn = 1e9f;
        for (long k = 0; k < n; k++) { float v = c->ring[i][k]; if (v > mx) mx = v; if (v < mn) mn = v; }
        if (n > 0 && mx - mn > m->pp) m->pp = mx - mn;
    }
    if (getenv("KILN_SIM_AB_DBG")) printf("AB dbg run: total %.2f h timed_out %d reached %d max_over %.1f max_under %.1f peakt %.0f final_err %.1f %.1f %.1f\n", r->total_s / 3600.0, r->timed_out, r->reached_peak, r->max_over_setpoint_c, r->max_under_setpoint_c, r->peak_target_c, r->final_smoothed_err_c[0], r->final_smoothed_err_c[1], r->final_smoothed_err_c[2]);
    snprintf(m->guard_detail, sizeof m->guard_detail, "%s", c->detail);
    m->guard_trips = c->trips, m->guard_reason = c->reason, m->guard_zone = c->tzone, m->guard_t_s = c->ttrip;
    if (c->nsq > 0) {
        double w = 0.0;
        for (int i = 0; i < nz; i++) { double q = sqrt(c->sq[i] / (double)c->nsq); if (q > w) w = q; }
        m->rms_post = w, m->over_post = c->over_post;
    }
}

static bool fire(const sim_kiln_cfg_t *plant, const sfe_zone_t z[SFE_MAX_ZONES], double peak, unsigned seed, bool boot, fm_t *m)
{
    sfe_cfg_t cfg;
    sfe_cfg_default(&cfg);
    if (g_window_ms != 60000) cfg.heater = (heater_output_cfg_t){.window_ms = (uint32_t)g_window_ms, .min_on_ms = (uint32_t)(g_window_ms / 6), .min_off_ms = 2000};
    cfg.plant = *plant;
    cfg.plant.supply_walk_amp = 0.02f;
    cfg.plant.supply_walk_seed = seed * 77u;
    int nz = cfg.plant.zone_count;
    if (boot) sfe_bootstrap_apply(&cfg, SIM_KILN_BIG_MAX_TEMP_C, SFE_BOOT_DEFAULT);
    else for (int i = 0; i < nz; i++) cfg.zone[i] = z[i];
    sfe_profile_standard(&cfg, (float)peak);
    cfg.seg[1].hold_s = 3600.0f; /* final hold 60 min (plan 7.3 says 15): the 300 s smoothed reading needs it to settle inside 2 C of the peak */
    static tctx_t c;
    tctx_init(&c, nz, cfg.zone, (double)SIM_KILN_BIG_MAX_TEMP_C, true);
    cfg.trace = trace_cb, cfg.trace_ctx = &c;
    sfe_result_t r;
    memset(m, 0, sizeof(*m));
    if (!sfe_run(&cfg, &r)) return false;
    score(&r, &c, nz, m);
    return true;
}

/* ---------------- the M1 bring-up firing with the checkpoint switch (SFE_CP_END_OF_HOLD) ----------------
 * Candle 80 C/h to 120 C (60 min), 150 C/h to T_cp with a 45 min checkpoint hold (segment 1), then the gains of the arm take over at the END of
 * that hold and the run continues 150 C/h to T_cp + 100 C (15 min hold). BOOT never switches (bootstrap PI all the way), CP-M1 runs the S2a checkpoint
 * fit on the evaluator's own trace (info->trace, the hold marked by hold_begin) and writes the first-estimate gains (SIMC on the secant-corrected K,
 * tau = K/k'_cp) and the FF model into zones[], CP-ORACLE gets the exact model at T_cp. */
typedef struct { const struct est_s *est; int nz; double t_amb, t_cp; int ok_zones; bool oracle; sfe_zone_t after[SFE_MAX_ZONES]; } cpctx_t;
static double g_t10[AB_NZ][6000], g_u10[AB_NZ][6000];
static void cp_cb_m1(void *ctx, const sfe_cp_info_t *info, sfe_zone_t zones[SFE_MAX_ZONES])
{
    cpctx_t *c = (cpctx_t *)ctx;
    const sfe_trace_view_t *tv = &info->trace;
    long nb = tv->n / 10, hb = tv->hold_begin / 10;
    const int win_n = 90;
    if (nb > 6000) nb = 6000;
    for (int z = 0; z < c->nz; z++) {
        double *T = g_t10[z], *U = g_u10[z];
        for (long k = 0; k < nb; k++) {
            double st = 0.0, su = 0.0;
            for (int j = 0; j < 10; j++) st += tv->reading_c[z][k * 10 + j], su += tv->duty[z][k * 10 + j];
            T[k] = st / 10.0, U[k] = su / 10.0;
        }
        if (hb < win_n + 10 || nb - hb < 30) continue;
        aaz_exp_fit_t hf;
        if (!aaz_exp_fit(U + hb, (int)(nb - hb), 10.0, 0.0, &hf) || !(hf.u_inf > 0.01)) continue;
        long s0 = 0;
        while (s0 < hb && T[s0] < c->t_amb + 0.3 * (c->t_cp - c->t_amb)) s0++;
        aaz_loss_t loss;
        double cfree, kp = 0.0;
        bool lok = false;
        if (aaz_hold_curve_fit_offset(T + s0, U + s0, (int)(hb - s0), win_n, c->t_amb, &loss, &cfree) && aaz_loss_anchor(&loss, c->t_cp, hf.u_inf)) {
            double twin = 0.0;
            for (long k = hb - win_n; k < hb; k++) twin += T[k];
            twin /= win_n;
            lok = true;
            if (!aaz_kprime(T + hb - win_n, U + hb - win_n, win_n, 10.0, aaz_loss_u(&loss, twin), twin, 0.0, NULL, &kp, NULL)) kp = 0.0;
        }
        if (!(kp > 0.0)) { double rr, kk; if (aaz_kprime(T + hb - win_n, U + hb - win_n, win_n, 10.0, hf.u_inf, c->t_cp, 0.0, &rr, &kk, NULL)) kp = kk; }
        if (!(kp > 0.0)) continue;
        double k = (c->t_cp - c->t_amb) / hf.u_inf, kinc = lok ? 1.0 / aaz_loss_du_dt(&loss, c->t_cp) : k;
        if (!(kinc > 0.0) || !isfinite(kinc)) kinc = k;
        double tau = k / kp, l = c->est->tan_l[z] > 0.0 ? c->est->tan_l[z] : 60.0, kpp, ti;
        simc_gains(kinc, simc_tau_guard(tau, l + g_win_delay_s), l + g_win_delay_s, &kpp, &ti);
        set_pid(&zones[z], kpp, ti);
        set_ff(&zones[z], k, tau, l);
        c->ok_zones++;
    }
}
/* mode 0 BOOT only, 1 CP-M1, 2 CP-ORACLE */
static bool fire_bringup(const sim_kiln_cfg_t *plant, int mode, const struct est_s *est, const orc_t *orc_cp, double t_amb, double t_cp, unsigned seed, fm_t *m, int *ok_zones)
{
    sfe_cfg_t cfg;
    sfe_cfg_default(&cfg);
    if (g_window_ms != 60000) cfg.heater = (heater_output_cfg_t){.window_ms = (uint32_t)g_window_ms, .min_on_ms = (uint32_t)(g_window_ms / 6), .min_off_ms = 2000};
    cfg.plant = *plant;
    cfg.plant.supply_walk_amp = 0.02f;
    cfg.plant.supply_walk_seed = seed * 77u;
    int nz = cfg.plant.zone_count;
    sfe_bootstrap_apply(&cfg, SIM_KILN_BIG_MAX_TEMP_C, SFE_BOOT_DEFAULT);
    cfg.n_seg = 3;
    cfg.seg[0] = (sfe_seg_t){.rate_c_per_hr = 80.0f, .target_c = 120.0f, .hold_s = 3600.0f};
    cfg.seg[1] = (sfe_seg_t){.rate_c_per_hr = 150.0f, .target_c = (float)t_cp, .hold_s = 2700.0f};
    cfg.seg[2] = (sfe_seg_t){.rate_c_per_hr = 150.0f, .target_c = (float)(t_cp + 100.0), .hold_s = 900.0f};
    static cpctx_t cc;
    memset(&cc, 0, sizeof(cc));
    cc.est = est, cc.nz = nz, cc.t_amb = t_amb, cc.t_cp = t_cp;
    if (mode > 0) {
        cfg.cp.enabled = true, cfg.cp.trigger = SFE_CP_END_OF_HOLD, cfg.cp.hold_seg = 1;
        if (mode == 1) cfg.cp.cb = cp_cb_m1, cfg.cp.ctx = &cc;
        else { cfg.cp.have_after = true; zones_oracle(orc_cp, RULE_SIMC, cfg.cp.after); }
    }
    static tctx_t c;
    tctx_init(&c, nz, cfg.zone, (double)SIM_KILN_BIG_MAX_TEMP_C, true);
    c.cp_watch = t_cp;
    cfg.trace = trace_cb, cfg.trace_ctx = &c;
    sfe_result_t r;
    memset(m, 0, sizeof(*m));
    if (!sfe_run(&cfg, &r)) return false;
    if (ok_zones) *ok_zones = cc.ok_zones;
    score(&r, &c, nz, m);
    return true;
}
/* ---------------- S4 sweep ---------------- */
#define MAX_PRESETS 40
#define MAX_SEEDS 40
typedef struct {
    char preset[48];
    const char *cls;
    int nseed;
    fm_t m[A_NARM][MAX_SEEDS];
    /* identification quality (M1 run) per seed */
    double ku_err[MAX_SEEDS], tu_err[MAX_SEEDS], ku_df_err[MAX_SEEDS], k_err[MAX_SEEDS], t_err[MAX_SEEDS], kp_cp_err[MAX_SEEDS], l_err[MAX_SEEDS];
    int stage[MAX_SEEDS];
    double ku_used_err[MAX_SEEDS]; /* |Ku used in the M1 gains / oracle Ku on the firing plant - 1| (stage 3 only, else NAN) */
    fm_t bu[3][MAX_SEEDS]; /* bring-up with the checkpoint switch: 0 BOOT only, 1 CP-M1, 2 CP-ORACLE */
    int bu_zones[MAX_SEEDS];
    bool bringup;
    double t_star, hold_at_chosen[MAX_SEEDS];
    double peak;
} pres_t;
static pres_t g_res[MAX_PRESETS];
static int g_nres;

static void stat2(const double *v, int n, double *mean, double *sd)
{
    double s = 0.0; int k = 0;
    for (int i = 0; i < n; i++) if (isfinite(v[i])) s += v[i], k++;
    *mean = k ? s / k : NAN;
    double q = 0.0;
    for (int i = 0; i < n; i++) if (isfinite(v[i])) q += (v[i] - *mean) * (v[i] - *mean);
    *sd = k > 1 ? sqrt(q / (k - 1)) : 0.0;
}
static double pct(double *v, int n, double p)
{
    double t[MAX_SEEDS * 4]; int k = 0;
    for (int i = 0; i < n && k < MAX_SEEDS * 4; i++) if (isfinite(v[i])) t[k++] = v[i];
    if (!k) return NAN;
    for (int i = 1; i < k; i++) { double x = t[i]; int j = i - 1; while (j >= 0 && t[j] > x) { t[j + 1] = t[j]; j--; } t[j + 1] = x; }
    return t[(int)floor(p * (k - 1) + 0.5)];
}

static void run_preset(const ab_preset_t *ap, int nseed, trace_t *trace, bool bringup_table)
{
    (void)bringup_table;
    sim_kiln_cfg_t cfg;
    if (!ab_preset(ap->name, &cfg)) { printf("AB preset %s unknown\n", ap->name); g_test_count++; g_test_failures++; return; }
    truth_t tr;
    if (!truth_build(&cfg, &tr)) { printf("AB %s: truth fails\n", ap->name); g_test_count++; g_test_failures++; return; }
    pres_t *P = &g_res[g_nres++];
    memset(P, 0, sizeof(*P));
    for (int q = 0; q < MAX_SEEDS; q++) P->ku_used_err[q] = NAN;
    snprintf(P->preset, sizeof P->preset, "%s", ap->name);
    P->cls = ap->cls, P->nseed = nseed, P->t_star = tr.t_star, P->bringup = ap->bringup || getenv("KILN_SIM_AB_BRINGUP") != NULL;
    const int nz = cfg.zone_count;
    /* the FIRING plant: the S2a plant has R(T) in it (delivered power V^2/R(T)); the S3 plant has no R(T), so the element power is scaled by
     * 1/Ct at T_test to keep the identified K (commanded-duty units) the plant's own */
    sim_kiln_cfg_t fp = cfg;
    for (int i = 0; i < nz; i++) fp.zone[i].plant.heater_power_w /= (float)ct_of_t(SIM_KILN_BIG_T_TEST_C);
    double peak = fmin(1000.0, fmax(650.0, 0.95 * tr.t_star));
    P->peak = peak;
    orc_t orc;
    bool orc_ok = orc_build(&fp, tr.t_star, &orc);
    if (!orc_ok) { printf("AB %s: oracle fails\n", ap->name); g_test_count++; g_test_failures++; return; }
    sfe_zone_t zo[SFE_MAX_ZONES], zs[SFE_MAX_ZONES];
    memset(zo, 0, sizeof(zo)), memset(zs, 0, sizeof(zs));
    zones_oracle(&orc, g_rule, zo);
    zones_oracle(&orc, RULE_SIMC, zs);
    for (int s = 1; s <= nseed; s++) {
        int si = s - 1;
        opt_t opt = {0.02, true, false, true, g_ct};
        res_t r;
        run_scenario(&cfg, &tr, (uint32_t)s, &opt, trace, &r);
        res_t m2;
        nan_res(&m2);
        run_m2(&cfg, &tr, (uint32_t)s, trace, &m2);
        /* identification errors against the truth at the chosen T_test (run_scenario re-derives tl internally; the S2a fields are the same ones) */
        P->ku_err[si] = r.ku_exact_err, P->tu_err[si] = r.tu_err, P->ku_df_err[si] = r.ku_raw_err, P->k_err[si] = r.k_err;
        P->t_err[si] = r.t_err, P->kp_cp_err[si] = r.kp_cp_err, P->l_err[si] = r.l_err_own, P->hold_at_chosen[si] = r.u_true_max;
        sfe_zone_t z1[SFE_MAX_ZONES];
        memset(z1, 0, sizeof(z1));
        double ku_used = NAN, tu_used = NAN;
        g_orc_abl = &orc;
        int stage = m1_zones(&r, nz, g_rule, z1, &ku_used, &tu_used);
        P->stage[si] = stage;
        P->ku_used_err[si] = (stage == 3 && orc.ok && orc.ku_c > 0.0) ? fabs(ku_used / orc.ku_c - 1.0) : NAN;
        fire(&fp, zo, peak, (unsigned)s, false, &P->m[A_ORACLE][si]);
        if (stage > 0) {
            fire(&fp, z1, peak, (unsigned)s, false, &P->m[A_M1][si]);
            P->m[A_M1][si].stage = stage;
            sfe_zone_t zb[SFE_MAX_ZONES];
            memcpy(zb, z1, sizeof(zb));
            orc_t ob;
            if (orc_build(&fp, tr.t_star, &ob)) { add_exact_matrix(&ob, zb); fire(&fp, zb, peak, (unsigned)s, false, &P->m[A_ORB][si]); }
        }
        sfe_zone_t zm[SFE_MAX_ZONES];
        memset(zm, 0, sizeof(zm));
        if (m2_zones(&m2, nz, zm)) fire(&fp, zm, peak, (unsigned)s, false, &P->m[A_M2][si]);
        fire(&fp, zo, peak, (unsigned)s, true, &P->m[A_BOOT][si]);
        if (!strcmp(ap->cls, "ctl")) fire(&fp, zs, peak, (unsigned)s, false, &P->m[A_ORSIMC][si]);
        if (P->bringup) {
            orc_t ocp;
            if (orc_build(&fp, tr.t_cp, &ocp)) {
                fire_bringup(&fp, 0, &r.est, &ocp, tr.t_amb, tr.t_cp, (unsigned)s, &P->bu[0][si], NULL);
                fire_bringup(&fp, 1, &r.est, &ocp, tr.t_amb, tr.t_cp, (unsigned)s, &P->bu[1][si], &P->bu_zones[si]);
                fire_bringup(&fp, 2, &r.est, &ocp, tr.t_amb, tr.t_cp, (unsigned)s, &P->bu[2][si], NULL);
            }
        }
    }
}

/* ---------------- verdict (shared by the run and the CSV re-evaluation) ---------------- */
typedef struct {
    char preset[48], cls[8], arm[16];
    int seed, stage;
    double reached, tpeak_h, rms, lag, over, spread, rspread, relays, pp, s8w, guard, energy, total_h;
} row_t;
#define MAX_ROWS 8000
static row_t g_rows[MAX_ROWS];
static int g_nrows;

static void rows_from_res(void)
{
    g_nrows = 0;
    for (int p = 0; p < g_nres; p++)
        for (int a = 0; a < A_NARM; a++)
            for (int s = 0; s < g_res[p].nseed; s++) {
                const fm_t *m = &g_res[p].m[a][s];
                if (!m->ran || g_nrows >= MAX_ROWS) continue;
                row_t *r = &g_rows[g_nrows++];
                snprintf(r->preset, sizeof r->preset, "%s", g_res[p].preset), snprintf(r->cls, sizeof r->cls, "%s", g_res[p].cls), snprintf(r->arm, sizeof r->arm, "%s", k_arm_name[a]);
                r->seed = s + 1, r->stage = m->stage, r->reached = m->reached, r->tpeak_h = m->tpeak_h, r->rms = m->rms, r->lag = m->lag, r->over = m->over, r->spread = m->spread;
                r->rspread = m->rspread, r->relays = m->relays, r->pp = m->pp, r->s8w = m->s8w, r->guard = m->guard_trips, r->energy = m->energy, r->total_h = m->total_h;
            }
}
static void csv_write(const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) { printf("AB cannot write %s\n", path); return; }
    fprintf(f, "preset,class,arm,seed,stage,reached,tpeak_h,rms,lockh,over,spread,rspread,relays,pp,s8w,guard,energy,total_h\n");
    for (int i = 0; i < g_nrows; i++) {
        const row_t *r = &g_rows[i];
        fprintf(f, "%s,%s,%s,%d,%d,%.0f,%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%.0f,%.6g,%.6g,%.0f,%.6g,%.6g\n", r->preset, r->cls, r->arm, r->seed, r->stage, r->reached, r->tpeak_h, r->rms, r->lag, r->over, r->spread,
                r->rspread, r->relays, r->pp, r->s8w, r->guard, r->energy, r->total_h);
    }
    fclose(f);
}
static bool csv_read(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[512];
    g_nrows = 0;
    if (!fgets(line, sizeof line, f)) { fclose(f); return false; }
    while (fgets(line, sizeof line, f) && g_nrows < MAX_ROWS) {
        row_t *r = &g_rows[g_nrows];
        memset(r, 0, sizeof(*r));
        int n = sscanf(line, "%47[^,],%7[^,],%15[^,],%d,%d,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf", r->preset, r->cls, r->arm, &r->seed, &r->stage, &r->reached, &r->tpeak_h, &r->rms, &r->lag,
                       &r->over, &r->spread, &r->rspread, &r->relays, &r->pp, &r->s8w, &r->guard, &r->energy, &r->total_h);
        if (n == 18) g_nrows++;
    }
    fclose(f);
    return g_nrows > 0;
}

typedef struct { double mean[16], sd[16]; int n; double reached, guard, gseeds; } ab_agg_t;
enum { M_RMS, M_LAG, M_OVER, M_SPREAD, M_RSPREAD, M_RELAYS, M_PP, M_S8, M_TPEAK, M_NM };
static bool ab_agg_rows(const char *preset, const char *arm, ab_agg_t *g)
{
    double v[M_NM][MAX_SEEDS];
    int n = 0;
    double reach = 0.0, guard = 0.0, gs = 0.0;
    for (int i = 0; i < g_nrows && n < MAX_SEEDS; i++) {
        const row_t *r = &g_rows[i];
        if (strcmp(r->preset, preset) || strcmp(r->arm, arm)) continue;
        v[M_RMS][n] = r->rms, v[M_LAG][n] = r->lag, v[M_OVER][n] = r->over, v[M_SPREAD][n] = r->spread, v[M_RSPREAD][n] = r->rspread, v[M_RELAYS][n] = r->relays;
        v[M_PP][n] = r->pp, v[M_S8][n] = r->s8w, v[M_TPEAK][n] = r->tpeak_h;
        reach += r->reached, guard += r->guard, gs += r->guard > 0.0 ? 1.0 : 0.0;
        n++;
    }
    memset(g, 0, sizeof(*g));
    g->n = n;
    if (!n) return false;
    for (int k = 0; k < M_NM; k++) stat2(v[k], n, &g->mean[k], &g->sd[k]);
    g->reached = reach / n, g->guard = guard, g->gseeds = gs;
    return true;
}

typedef struct { bool pass; char why[200]; } gate_t;
static double maxd(double a, double b) { return a > b ? a : b; }
/* plan 7.4: M1 passes against ORACLE per scenario ("s" = seed spread: the larger standard deviation of the two arms) */
static gate_t gate_m1(const ab_agg_t *o, const ab_agg_t *m, int nseed_m1, int nseed_o)
{
    gate_t g = {true, ""};
    char *w = g.why;
    if (nseed_m1 < nseed_o || m->n == 0) { g.pass = false; snprintf(w, sizeof g.why, "no M1 result on %d of %d seeds", nseed_o - m->n, nseed_o); return g; }
    double s_over = maxd(o->sd[M_OVER], m->sd[M_OVER]), s_spr = maxd(o->sd[M_SPREAD], m->sd[M_SPREAD]);
    if (m->mean[M_OVER] > o->mean[M_OVER] + maxd(0.5, s_over)) { g.pass = false; w += snprintf(w, 60, "over %.2f>%.2f ", m->mean[M_OVER], o->mean[M_OVER] + maxd(0.5, s_over)); }
    if (m->mean[M_RMS] > o->mean[M_RMS] * 1.10) { g.pass = false; w += snprintf(w, 60, "rms %.2f>%.2f ", m->mean[M_RMS], o->mean[M_RMS] * 1.10); }
    if (m->mean[M_SPREAD] > o->mean[M_SPREAD] + maxd(0.5, s_spr)) { g.pass = false; w += snprintf(w, 60, "spread %.2f>%.2f ", m->mean[M_SPREAD], o->mean[M_SPREAD] + maxd(0.5, s_spr)); }
    if (m->mean[M_RELAYS] > o->mean[M_RELAYS] * 1.10) { g.pass = false; w += snprintf(w, 60, "relays %.0f>%.0f ", m->mean[M_RELAYS], o->mean[M_RELAYS] * 1.10); }
    if (m->reached < o->reached) { g.pass = false; snprintf(w, 60, "reach %.2f<%.2f ", m->reached, o->reached); }
    return g;
}

/* returns 0 = M1 passes every scenario, 1 = some scenario fails, 2 = the instrument is invalid (control win, guard trip, no row) */
static int g_nna;
static int verdict(bool print, int *npass, int *nfail, int *ninvalid)
{
    char seen[MAX_PRESETS][48];
    int ns = 0;
    for (int i = 0; i < g_nrows; i++) {
        bool f = false;
        for (int k = 0; k < ns; k++) if (!strcmp(seen[k], g_rows[i].preset)) f = true;
        if (!f && ns < MAX_PRESETS) snprintf(seen[ns++], 48, "%s", g_rows[i].preset);
    }
    *npass = *nfail = *ninvalid = 0;
    g_nna = 0;
    for (int k = 0; k < ns; k++) {
        const char *cls = "";
        int nm = 0, no = 0;
        for (int i = 0; i < g_nrows; i++) if (!strcmp(g_rows[i].preset, seen[k])) { cls = g_rows[i].cls; if (!strcmp(g_rows[i].arm, "M1")) nm++; if (!strcmp(g_rows[i].arm, "ORACLE")) no++; }
        ab_agg_t o, m;
        if (!ab_agg_rows(seen[k], "ORACLE", &o)) { (*ninvalid)++; if (print) printf("AB_VERDICT %-24s INVALID no ORACLE rows\n", seen[k]); continue; }
        ab_agg_rows(seen[k], "M1", &m);
        gate_t g = gate_m1(&o, &m, nm, no);
        bool inv = false;
        if (o.mean[M_PP] > 30.0) { /* the reference itself limit-cycles (the 60 s PWM window against a very fast plant): no verdict */
            g_nna++;
            if (print) printf("AB_VERDICT %-24s [%-4s] NA      reference unusable: ORACLE p-p ripple %.0f C, ramp RMS %.0f C\n", seen[k], cls, o.mean[M_PP], o.mean[M_RMS]);
            continue;
        }
        char note[160] = "";
        /* guards (real thermal_guard.c): the S3 plant trips them on the ORACLE too (ripple, start-up), so the rule is relative: M1 may not trip on more seeds than ORACLE + 1 */
        if (m.n > 0 && m.gseeds > o.gseeds + 1.0) { g.pass = false; size_t l = strlen(g.why); snprintf(g.why + l, sizeof g.why - l, "guard-trip seeds %.0f>%.0f+1 ", m.gseeds, o.gseeds); }
        if (!strcmp(cls, "ctl") && m.n > 0) { /* negative control: a "win" for M1 over the oracle voids the gate */
            double s_over = maxd(o.sd[M_OVER], m.sd[M_OVER]), s_spr = maxd(o.sd[M_SPREAD], m.sd[M_SPREAD]);
            if (m.mean[M_SPREAD] < o.mean[M_SPREAD] - maxd(0.5, s_spr) || m.mean[M_OVER] < o.mean[M_OVER] - maxd(0.5, s_over)) { inv = true; snprintf(note, sizeof note, "negative control shows an M1 WIN (spread %.2f vs %.2f, over %.2f vs %.2f)", m.mean[M_SPREAD], o.mean[M_SPREAD], m.mean[M_OVER], o.mean[M_OVER]); }
        }
        if (inv) (*ninvalid)++;
        else if (g.pass) (*npass)++;
        else (*nfail)++;
        if (print) printf("AB_VERDICT %-24s [%-4s] %s %s%s\n", seen[k], cls, inv ? "INVALID" : g.pass ? "PASS   " : "FAIL   ", inv ? note : g.why, "");
    }
    int code = *ninvalid ? 2 : *nfail ? 1 : 0;
    if (print) printf("AB_VERDICT_SUMMARY M1 vs ORACLE: %d pass, %d fail, %d invalid, %d NA (reference unusable) of %d scenarios -> exit %d\n", *npass, *nfail, *ninvalid, g_nna, ns, code);
    return code;
}

/* ---------------- printing ---------------- */
static void print_tables(bool table)
{
    printf("AB per-preset means over seeds (rms = ramp RMS, lock = hours of ramp-lock freeze, over = worst hold-entry overshoot, spread = hold spread, pp = p-p ripple last 450 s, relays = relay cycles, tpk = hours to peak, s8 = max 60 s rise C/min)\n");
    printf("AB %-22s %-11s %2s | %6s %6s %6s %6s %6s %7s %5s %5s %4s\n", "preset", "arm", "n", "rms", "lock", "over", "spread", "pp", "relays", "tpk_h", "s8", "reach");
    for (int p = 0; p < g_nres; p++)
        for (int a = 0; a < A_NARM; a++) {
            ab_agg_t g;
            if (!ab_agg_rows(g_res[p].preset, k_arm_name[a], &g)) continue;
            if (!table && (a == A_M2 || a == A_BOOT || a == A_ORSIMC) && 0) continue;
            printf("AB %-22s %-11s %2d | %6.2f %6.2f %6.2f %6.2f %6.2f %7.0f %5.2f %5.1f %4.2f%s\n", g_res[p].preset, k_arm_name[a], g.n, g.mean[M_RMS], g.mean[M_LAG], g.mean[M_OVER], g.mean[M_SPREAD], g.mean[M_PP],
                   g.mean[M_RELAYS], g.mean[M_TPEAK], g.mean[M_S8], g.reached, "");
            if (g.gseeds > 0.0) printf("   guard trips on %.0f of %d seeds\n", g.gseeds, g.n);
        }
    for (int p = 0; p < g_nres; p++) {
        const pres_t *P = &g_res[p];
        if (!P->bringup) continue;
        static const char *bn[3] = {"BOOT-only", "CP-M1", "CP-ORACLE"};
        for (int a = 0; a < 3; a++) {
            double rp[MAX_SEEDS], ov[MAX_SEEDS], pp[MAX_SEEDS], sp[MAX_SEEDS], th[MAX_SEEDS], gt[MAX_SEEDS], zk[MAX_SEEDS];
            for (int s = 0; s < P->nseed; s++) { rp[s] = P->bu[a][s].rms_post, ov[s] = P->bu[a][s].over_post, pp[s] = P->bu[a][s].pp, sp[s] = P->bu[a][s].spread, th[s] = P->bu[a][s].total_h, gt[s] = P->bu[a][s].guard_trips > 0, zk[s] = P->bu_zones[s]; }
            double m1, d1, m2, d2, m3, d3, m4, d4, m5, d5;
            stat2(rp, P->nseed, &m1, &d1), stat2(ov, P->nseed, &m2, &d2), stat2(pp, P->nseed, &m3, &d3), stat2(sp, P->nseed, &m4, &d4), stat2(th, P->nseed, &m5, &d5);
            double gs = 0, zs2 = 0;
            for (int s = 0; s < P->nseed; s++) gs += gt[s], zs2 += zk[s];
            printf("AB bring-up %-22s %-9s | post-switch rms %6.2f over %6.2f | final-hold p-p %6.2f spread %5.2f | %5.2f h | guard seeds %.0f | zones fitted %.1f\n", P->preset, bn[a], m1, m2, m3, m4, m5, gs, zs2 / P->nseed);
        }
    }
    printf("AB identification vs exact (matched Ku/Tu per aaz_fopdt_at_w + aaz_ultimate_point; DF = the relay's own 4d/(pi a), NOT used): median over seeds\n");
    printf("AB %-22s %5s | %6s %6s %6s %6s %6s %6s %6s %s\n", "preset", "stage", "Ku", "Tu", "KuDF", "K_i", "k'cp", "L_i", "T_err", "(stages per seed)");
    for (int p = 0; p < g_nres; p++) {
        const pres_t *P = &g_res[p];
        double a[MAX_SEEDS * 4];
        memcpy(a, P->ku_err, sizeof(double) * (size_t)P->nseed);
        char sg[MAX_SEEDS + 1];
        for (int s = 0; s < P->nseed && s < MAX_SEEDS; s++) sg[s] = (char)('0' + P->stage[s]);
        sg[P->nseed < MAX_SEEDS ? P->nseed : MAX_SEEDS] = 0;
        double ku = pct((double *)P->ku_err, P->nseed, 0.5), tu = pct((double *)P->tu_err, P->nseed, 0.5), kd = pct((double *)P->ku_df_err, P->nseed, 0.5), ke = pct((double *)P->k_err, P->nseed, 0.5);
        double kc = pct((double *)P->kp_cp_err, P->nseed, 0.5), le = pct((double *)P->l_err, P->nseed, 0.5), te = pct((double *)P->t_err, P->nseed, 0.5);
        printf("AB %-22s %5s | %6.3f %6.3f %6.3f %6.3f %6.3f %6.2f %6.1f %s\n", P->preset, "", ku, tu, kd, ke, kc, le, te, sg);
        (void)a;
    }
}

/* ---------------- instrument self-checks ---------------- */
static const pres_t *find_res(const char *name)
{
    for (int p = 0; p < g_nres; p++) if (!strcmp(g_res[p].preset, name)) return &g_res[p];
    return NULL;
}

static void check_guard_canary(void)
{
    TEST_SECTION("guard canary: the real thermal_guard.c trips a dead element and stays quiet on a healthy firing");
    sim_kiln_cfg_t c;
    TEST_CHECK(ab_preset("size_20min_1z", &c), "canary preset (one zone: a dead element has no neighbour to confuse the first trip)");
    sim_kiln_cfg_t fp = c;
    for (int i = 0; i < 3; i++) fp.zone[i].plant.heater_power_w /= (float)ct_of_t(SIM_KILN_BIG_T_TEST_C);
    orc_t o;
    TEST_CHECK(orc_build(&fp, 900.0, &o), "canary oracle");
    sfe_zone_t z[SFE_MAX_ZONES];
    memset(z, 0, sizeof(z));
    zones_oracle(&o, RULE_TL, z);
    fm_t healthy, dead;
    sim_kiln_cfg_t ch;
    TEST_CHECK(ab_preset("big_uncoupled", &ch), "canary healthy preset");
    for (int i = 0; i < 3; i++) ch.zone[i].plant.heater_power_w /= (float)ct_of_t(SIM_KILN_BIG_T_TEST_C);
    orc_t oh;
    sfe_zone_t zh[SFE_MAX_ZONES];
    memset(zh, 0, sizeof(zh));
    TEST_CHECK(orc_build(&ch, 1105.0, &oh), "canary healthy oracle");
    zones_oracle(&oh, RULE_TL, zh);
    TEST_CHECK(fire(&ch, zh, 1000.0, 1, false, &healthy), "healthy firing runs");
    TEST_CHECK(healthy.guard_trips == 0, "healthy ORACLE firing: guards 1..7 never trip (thermal_guard.c linked for real)");
    sim_kiln_cfg_t fd = fp;
    fd.zone[0].plant.heater_power_w = 0.0f; /* a dead element */
    TEST_CHECK(fire(&fd, z, 800.0, 1, false, &dead), "dead-element firing runs");
    printf("AB canary: dead element -> %d trips, reason %d zone %d at %.0f s: %s\n", dead.guard_trips, dead.guard_reason, dead.guard_zone, dead.guard_t_s, dead.guard_detail);
    TEST_CHECK(dead.guard_trips > 0 && dead.guard_reason == (int)THERMAL_GUARD_TRIP_HEATING_FAILED, "a dead element trips guard 1 (heating failed) in the real thermal_guard.c");
}


/* synthetic rows through the real verdict(): every gate constant must be able to flip the result */
static int g_syn_guard_seeds = 0;
static double g_syn_pp_o = 5.0;
static int synth_verdict(const char *cls, double d_over, double d_rms_x, double d_spread, double d_relay_x, double d_reach, double m_over_base, double m_spread_base)
{
    g_nrows = 0;
    for (int a = 0; a < 2; a++)
        for (int s = 0; s < 5; s++) {
            row_t *r = &g_rows[g_nrows++];
            memset(r, 0, sizeof(*r));
            double j = 0.01 * s;
            snprintf(r->preset, sizeof r->preset, "synth");
            snprintf(r->cls, sizeof r->cls, "%s", cls);
            snprintf(r->arm, sizeof r->arm, "%s", a == 0 ? "ORACLE" : "M1");
            r->seed = s + 1, r->stage = 3;
            r->reached = a == 0 ? 1.0 : 1.0 + d_reach;
            r->tpeak_h = 5.0;
            r->rms = (a == 0 ? 10.0 : 10.0 * d_rms_x) + j;
            r->over = (a == 0 ? m_over_base : m_over_base + d_over) + j;
            r->spread = (a == 0 ? m_spread_base : m_spread_base + d_spread) + j;
            r->relays = (a == 0 ? 100.0 : 100.0 * d_relay_x) + j;
            r->pp = a == 0 ? g_syn_pp_o : 5.0;
            r->guard = (a == 1 && s < g_syn_guard_seeds) ? 1.0 : 0.0;
        }
    int np, nf, ni;
    return verdict(false, &np, &nf, &ni);
}
static void synthetic_gate_checks(void)
{
    TEST_SECTION("S4 gate unit checks (synthetic rows)");
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 0, "equal M1 passes");
    TEST_CHECK(synth_verdict("asym", 0.4, 1.09, 0.4, 1.09, 0.0, 2.0, 1.0) == 0, "M1 inside every allowance (0.4 C, +9%) passes");
    TEST_CHECK(synth_verdict("asym", 0.7, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 1, "overshoot +0.7 C fails");
    TEST_CHECK(synth_verdict("asym", 0.0, 1.15, 0.0, 1.0, 0.0, 2.0, 1.0) == 1, "ramp RMS +15% fails");
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.7, 1.0, 0.0, 2.0, 1.0) == 1, "spread +0.7 C fails");
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.15, 0.0, 2.0, 1.0) == 1, "relay cycles +15% fails");
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.0, -0.2, 2.0, 1.0) == 1, "reaching the peak less often than ORACLE fails");
    TEST_CHECK(synth_verdict("ctl", -3.0, 1.0, 0.0, 1.0, 0.0, 6.0, 1.0) == 2, "negative control: an M1 overshoot WIN voids the instrument (exit 2)");
    TEST_CHECK(synth_verdict("ctl", 0.0, 1.0, -3.0, 1.0, 0.0, 2.0, 5.0) == 2, "negative control: an M1 spread WIN voids the instrument (exit 2)");
    TEST_CHECK(synth_verdict("ctl", 0.0, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 0, "negative control: equal M1 is valid");
    TEST_CHECK(synth_verdict("asym", -3.0, 1.0, -3.0, 1.0, 0.0, 6.0, 5.0) == 0, "a non-control scenario may win");
    g_syn_guard_seeds = 1;
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 0, "guards: M1 tripping on 1 seed against ORACLE 0 is inside the +1 allowance of the relative rule");
    g_syn_guard_seeds = 2;
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 1, "guards: M1 tripping on 2 seeds against ORACLE 0 fails");
    g_syn_guard_seeds = 0;
    g_syn_pp_o = 40.0;
    TEST_CHECK(synth_verdict("asym", 5.0, 1.0, 5.0, 1.0, 0.0, 2.0, 1.0) == 0, "an unusable reference (ORACLE p-p 40 C > 30 C) gives NA, not a verdict");
    g_syn_pp_o = 25.0;
    TEST_CHECK(synth_verdict("asym", 5.0, 1.0, 5.0, 1.0, 0.0, 2.0, 1.0) == 1, "a usable reference (ORACLE p-p 25 C) is judged");
    g_syn_pp_o = 5.0;
}

static void self_checks(void)
{
    TEST_SECTION("S4 instrument checks");
    int guard_total = 0;
    for (int p = 0; p < g_nres; p++)
        for (int a = A_ORACLE; a <= A_ORB; a++)
            for (int s = 0; s < g_res[p].nseed; s++) {
                const fm_t *gm = &g_res[p].m[a][s];
                guard_total += gm->guard_trips;
                if (gm->guard_trips) printf("AB guard trip: %s %s seed %d: reason %d zone %d at %.0f s: %s\n", g_res[p].preset, k_arm_name[a], s + 1, gm->guard_reason, gm->guard_zone, gm->guard_t_s, gm->guard_detail);
            }
    printf("AB guard trips counted over ORACLE / M1 / ORACLE-B firings: %d (the verdict compares M1 against ORACLE per preset, the S3 plant trips ORACLE too)\n", guard_total);
    long calls = 0;
    (void)calls;
    for (int p = 0; p < g_nres; p++) {
        char msg[160];
        const pres_t *P = &g_res[p];
        int nm1 = 0;
        for (int s = 0; s < P->nseed; s++) if (P->m[A_M1][s].ran) nm1++;
        snprintf(msg, sizeof msg, "%s: ORACLE ran on every seed", P->preset);
        int no = 0;
        for (int s = 0; s < P->nseed; s++) if (P->m[A_ORACLE][s].ran) no++;
        TEST_CHECK(no == P->nseed, msg);
        (void)nm1;
    }
    /* S4's own matched-Ku rule: the relay's Ku used in the gains is the matched ultimate point, never the describing function */
    {
        double worst_matched = 0.0, worst_df = 0.0;
        int nmeas = 0;
        for (int p = 0; p < g_nres; p++)
            for (int s = 0; s < g_res[p].nseed; s++)
                if (g_res[p].stage[s] == 3) {
                    if (isfinite(g_res[p].ku_err[s]) && g_res[p].ku_err[s] > worst_matched) worst_matched = g_res[p].ku_err[s];
                    if (isfinite(g_res[p].ku_df_err[s]) && g_res[p].ku_df_err[s] > worst_df) worst_df = g_res[p].ku_df_err[s];
                    nmeas++;
                }
        if (nmeas) {
            double med_m[MAX_PRESETS * MAX_SEEDS], med_d[MAX_PRESETS * MAX_SEEDS];
            int k = 0;
            for (int p = 0; p < g_nres; p++) for (int s = 0; s < g_res[p].nseed; s++) if (g_res[p].stage[s] == 3 && isfinite(g_res[p].ku_err[s]) && isfinite(g_res[p].ku_df_err[s]) && k < MAX_PRESETS * MAX_SEEDS) { med_m[k] = g_res[p].ku_err[s], med_d[k] = g_res[p].ku_df_err[s]; k++; }
            for (int i = 1; i < k; i++) { double x = med_m[i]; int j = i - 1; while (j >= 0 && med_m[j] > x) { med_m[j + 1] = med_m[j]; j--; } med_m[j + 1] = x; }
            for (int i = 1; i < k; i++) { double x = med_d[i]; int j = i - 1; while (j >= 0 && med_d[j] > x) { med_d[j + 1] = med_d[j]; j--; } med_d[j + 1] = x; }
            printf("AB Ku error vs exact over %d relay runs: matched median %.3f p90 %.3f | describing function median %.3f p90 %.3f\n", k, med_m[k / 2], med_m[(int)(0.9 * (k - 1))], med_d[k / 2], med_d[(int)(0.9 * (k - 1))]);
            double uu[MAX_PRESETS * MAX_SEEDS];
            int ku = 0;
            for (int p = 0; p < g_nres; p++) for (int s = 0; s < g_res[p].nseed; s++) if (isfinite(g_res[p].ku_used_err[s]) && ku < MAX_PRESETS * MAX_SEEDS) uu[ku++] = g_res[p].ku_used_err[s];
            for (int i = 1; i < ku; i++) { double x = uu[i]; int j = i - 1; while (j >= 0 && uu[j] > x) { uu[j + 1] = uu[j]; j--; } uu[j + 1] = x; }
            if (ku) {
                printf("AB Ku actually used in the M1 gains vs the oracle Ku (matched, window-delayed): median error %.3f over %d runs\n", uu[ku / 2], ku);
                TEST_CHECK(uu[ku / 2] <= 0.07, "the Ku used in the M1 gains is the matched ultimate point (median error vs the oracle Ku <= 7%; a describing-function Ku fails this)");
            }
            TEST_CHECK(med_m[k / 2] <= 0.10, "matched Ku (aaz_ultimate_point) median error vs exact <= 10%");
            TEST_CHECK(med_m[k / 2] < med_d[k / 2], "the matched Ku is closer to the exact Ku than the describing-function Ku (the swap would show here)");
        }
    }
    /* coupled vs uncoupled asymmetric presets must differ, or the gate cannot see coupling */
    const pres_t *c1 = find_res("big_uneven_power70"), *u1 = find_res("asym_unc_power70");
    const pres_t *c2 = find_res("big_top_loss_x1p5"), *u2 = find_res("asym_unc_toploss");
    const pres_t *cp[2] = {c1, c2}, *up[2] = {u1, u2};
    for (int q = 0; q < 2; q++) {
        if (!cp[q] || !up[q]) continue;
        double d = 0.0;
        ab_agg_t a, b;
        for (int ar = A_ORACLE; ar <= A_ORB; ar++) {
            if (!ab_agg_rows(cp[q]->preset, k_arm_name[ar], &a) || !ab_agg_rows(up[q]->preset, k_arm_name[ar], &b)) continue;
            double dd = fabs(a.mean[M_SPREAD] - b.mean[M_SPREAD]) + fabs(a.mean[M_OVER] - b.mean[M_OVER]) + fabs(a.mean[M_RMS] - b.mean[M_RMS]) + fabs(a.mean[M_LAG] - b.mean[M_LAG]);
            if (dd > d) d = dd;
        }
        char msg[200];
        snprintf(msg, sizeof msg, "%s vs %s: coupled and uncoupled asymmetric presets give different results (sum |delta| %.3f C > 0.05)", cp[q]->preset, up[q]->preset, d);
        TEST_CHECK(d > 0.05, msg);
    }
}

/* ---------------- main ---------------- */
int main(int argc, char **argv)
{
    SIM_PLANT_ASSERT_ABI_FRESH();
    if (argc >= 3 && !strcmp(argv[1], "--verdict")) {
        if (!csv_read(argv[2])) { printf("AB cannot read %s\n", argv[2]); return 3; }
        int np, nf, ni;
        return verdict(true, &np, &nf, &ni);
    }
    const char *e;
    int nseed = (e = getenv("KILN_SIM_AB_SEEDS")) ? atoi(e) : 5;
    if (nseed < 1) nseed = 1;
    if (nseed > MAX_SEEDS) nseed = MAX_SEEDS;
    if ((e = getenv("KILN_SIM_AB_RULE")) && !strcmp(e, "simc")) g_rule = RULE_SIMC;
    if ((e = getenv("KILN_SIM_AB_CT")) && !strcmp(e, "model")) g_ct = CT_MODEL;
    if ((e = getenv("KILN_SIM_AB_TAUGUARD"))) g_tau_cap_x = atof(e);
    if (getenv("KILN_SIM_AB_DWELLKP")) g_use_dwell_kp = true;
    if ((e = getenv("KILN_SIM_AB_WINDOW_MS"))) { g_window_ms = atoi(e); g_win_delay_s = 0.5 * g_window_ms / 1000.0; }
    if ((e = getenv("KILN_SIM_AB_WINDELAY"))) g_win_delay_s = atof(e);
    g_ablate = getenv("KILN_SIM_AB_ABLATE");
    const char *set = (e = getenv("KILN_SIM_AB_SET")) ? e : "default";
    const ab_preset_t *list = !strcmp(set, "check") ? k_presets_check : k_presets_default;
    trace_t *trace = calloc(1, sizeof(trace_t));
    if (!trace) return 1;
    printf("AB S4 A/B gate: set %s, %d seeds, rule %s, supply %s, tau guard cap %d x L, tau from k'_%s\n", set, nseed, g_rule == RULE_TL ? "TL(matched Ku, Tu)" : "SIMC", g_ct == CT_MODEL ? "CT model" : "no CT",
           (int)g_tau_cap_x, g_use_dwell_kp ? "dwell" : "checkpoint");
    for (int k = 0; list[k].name; k++) {
        if (getenv("KILN_SIM_AB_ONLY") && !strstr(list[k].name, getenv("KILN_SIM_AB_ONLY"))) continue;
        clock_t c0 = clock();
        run_preset(&list[k], nseed, trace, false);
        if (getenv("KILN_SIM_AB_TIME")) printf("AB time %-22s %.1f s\n", list[k].name, (double)(clock() - c0) / CLOCKS_PER_SEC);
    }
    free(trace);
    rows_from_res();
    print_tables(getenv("KILN_SIM_AB_TABLE") != NULL);
    int np, nf, ni;
    int vcode = verdict(true, &np, &nf, &ni);
    if ((e = getenv("KILN_SIM_AB_CSV"))) csv_write(e);
    check_guard_canary();
    self_checks();
    TEST_CHECK(ni == 0, "the instrument is valid: no negative-control win, every preset has ORACLE rows");
    synthetic_gate_checks();
    printf("sim_autotune_ab: %d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures) return 1;
    return getenv("KILN_SIM_AB_VERDICT_EXIT") ? vcode : 0;
}
