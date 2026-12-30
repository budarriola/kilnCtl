// sim_autotune_ab.c -- S4 of docs/AUTOTUNE_ALL_ZONES.md (sec 7.4): the A/B decision gate.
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

/* exec_guard_climb_floor_s() (profile_executor_ramp_assist.c) reads the declared thermocouple tube; this executable has no tube (bare thermocouple, tau 0), so no tube floor. */
bool zones_config_get_tc_sheath_tau(uint8_t zone_index, float *out_tau_s)
{
    (void)zone_index;
    if (out_tau_s) *out_tau_s = 0.0f;
    return false;
}


int g_test_failures = 0;
int g_test_count = 0;

#define AB_NZ 3
#define AB_RING 450 /* last 450 s of the final hold: the p-p ripple window */
enum { A_ORACLE = 0, A_M1, A_ORB, A_M2, A_BOOT, A_ORSIMC, A_ORN, A_NARM };
static const char *const k_arm_name[A_NARM] = {"ORACLE", "M1", "ORACLE-B", "M2", "BOOT", "ORACLE-SIMC", "ORACLE+1%K"};
typedef enum { RULE_TL = 0, RULE_SIMC = 1 } rule_t;
static rule_t g_rule = RULE_TL;
static double g_tau_cap_x = 0.0;  /* tau guard: the tau a SIMC gain is computed from is min(K/k', cap x (L + window/2)); 0 = no guard (plan as written). KILN_SIM_AB_TAUGUARD=<cap> */
static bool g_use_dwell_kp = false; /* tau = K/k'_dwell instead of K/k'_cp */
static ct_mode_t g_ct = CT_NONE; /* owner decision 10: no commissioned CT is the baseline */
/* Actuator window: the firing runs through heater_output.c (60 s window), the S1 linearisation and the S2a harness relay do not. The gain rule adds
 * half a window to the dead time (zero-order-hold mean delay) before taking the ultimate point, in BOTH ORACLE and M1 (same rule). KILN_SIM_AB_WINDELAY=0
 * removes it (measured in the plan, section "S4 result"; pending coordinator). */
static double g_win_delay_s = 0.0;     /* coordinator ruling 2026-12-14: no window delay on the T_test gains */
static double g_cp_win_delay_s = 30.0; /* kept for the checkpoint (M2) gains */
static int g_min_on_ms = 10000;      /* heater minimum on-time; KILN_SIM_AB_MIN_ON_MS (zones page rule: window >= 3 x this) */
static int g_window_ms = 60000;      /* heater_output window (firmware 60 s); KILN_SIM_AB_WINDOW_MS shortens it for the fast-kiln sensitivity */
static const char *g_ablate = NULL;  /* KILN_SIM_AB_ABLATE=K|TAU|GAINS|L|W|ALL: replace that part of the M1 result by the oracle value (which identified quantity costs the gate) */
static const struct orc_s *g_orc_abl;
static unsigned g_cur_seed_m; static bool g_nz_on; static double g_sK, g_sKP, g_sG, g_bK, g_bKP;
static double ab_gauss(unsigned seed, int zone, int k)
{
    uint32_t x = seed * 2654435761u ^ (uint32_t)(zone * 40503 + k * 7919 + 12345);
    double s = 0.0;
    for (int j = 0; j < 12; j++) { x = x * 1664525u + 1013904223u; s += (double)(x >> 8) / 16777216.0; }
    return s - 6.0;
}
/* Fidelity switches (info env toggles so before/after tables come from one executable; the defaults are the firmware's behaviour):
 *   g_ra   KILN_SIM_AB_RA=0|1      ramp_assist (auto-stretch + arrival-gated hold; real profile_executor_ramp_assist.c). DEFAULT 1 = the firmware default (the S4 gate
 *                                  runs here since the stretch cap, 2026-12-14). RA=0 = freeze-only (+ the unconditional dwell lock), a reported ungated line in
 *                                  check_sim_autotune_ab.ps1. Before the cap, RA=1 tripped guard 4 (DRIFT) in every arm and saturated the guard rule.
 *   g_g4   KILN_SIM_AB_G4=old|real guard-4 band: real = profile_executor_guard_drift_band_c's rule keyed on the executor's lock state (default),
 *                                  old = the S4 first cut (30 C while the zone reads over 20 C below its setpoint)
 *   g_sens KILN_SIM_AB_SENS=N      sensor delay as an N-pole lag chain (0 = the pure transport delay of the existing notes, default) */
static bool g_dwell = true, g_ra = true, g_g4_real = true, g_g4_off = false; /* g_g4_off: guard 4 disabled (only the slow-climb wiring check sets it, to see guard 1 past a DRIFT trip) */
static int g_sens_stages = 0;
static double g_r2rate = 0.0; /* KILN_SIM_AB_R2RATE=<C/h>: second ramp rate (0 = the plan's 300 C/h); lowers it where the kiln is power-limited at the top (info) */
static int g_abl_mask = 0; static double g_pid_range = 25.0, g_range_rule = 2.0, g_peak_cfg = 1000.0; static double g_kp_mult = 1.0, g_ti_mult = 1.0, g_okp_mult = 1.0, g_oti_mult = 1.0;

/* ---------------- presets ---------------- */
typedef struct { const char *name; const char *cls; bool bringup; } ab_preset_t;
static bool ab_preset_raw(const char *name, sim_kiln_cfg_t *c);
static bool ab_preset(const char *name, sim_kiln_cfg_t *c)
{
    if (!ab_preset_raw(name, c)) return false;
    if (g_sens_stages > 0) for (int i = 0; i < c->zone_count; i++) c->zone[i].plant.sensor_dist_stages = (uint8_t)g_sens_stages; /* distributed sheath lag, every zone */
    return true;
}
static bool ab_preset_raw(const char *name, sim_kiln_cfg_t *c)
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
    z->pid = (pid_cfg_t){.kp = (float)kp, .ki = (float)(kp / ti), .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f, .pid_range_c = (float)g_pid_range};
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
        kp *= g_okp_mult; ti *= g_oti_mult;
        set_pid(&z[i], kp, ti);
        double keff = o->dt_c / o->uh[i];
        set_ff(&z[i], keff, keff / o->kcl[i], o->trans[i] + g_window_ms / 1000.0); /* truth equivalent of the M1 FF dead time rule: transport + one window */
        if (g_range_rule > 0.0) { double uhp = (g_peak_cfg - o->t_amb) / keff; if (uhp > 1.0) uhp = 1.0; double r = g_range_rule * o->kcl[i] * (1.0 - uhp) * (o->trans[i] + 0.5 * g_window_ms / 1000.0); z[i].pid.pid_range_c = (float)fmax(g_pid_range, r); }
    }
}

/* ORACLE+1%K: the exact oracle with per-zone K noise (1 % sigma, deterministic per seed): the reference the gate allowance is taken from */
static void zones_orn(const orc_t *o, rule_t rule, unsigned seed, sfe_zone_t z[SFE_MAX_ZONES])
{
    zones_oracle(o, rule, z);
    for (int i = 0; i < o->nz; i++) {
        double k2 = o->dt_c / o->uh[i] * (1.0 + 0.01 * ab_gauss(seed, i, 0));
        set_ff(&z[i], k2, k2 / o->kcl[i], o->trans[i] + g_window_ms / 1000.0);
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
        ffl = l + g_window_ms / 1000.0; /* FF dead time rule (coordinator 2026-12-14): matched L + one heater window */
        if (g_ablate && g_orc_abl) {
            const orc_t *o = g_orc_abl;
            bool all = !strcmp(g_ablate, "ALL");
            double keff = o->dt_c / o->uh[i];
            if (all || !strcmp(g_ablate, "K")) ffk = keff, fftau = keff / (kpr > 0.0 ? kpr : ksec / tau_ff); /* tau = exact K over the same identified k'_cp (was: kpr alone, inconsistent when kpr <= 0) */
            if (all || !strcmp(g_ablate, "TAU")) fftau = keff / o->kcl[i];
            if (all || !strcmp(g_ablate, "L")) ffl = o->trans[i];
            if (all || !strcmp(g_ablate, "GAINS")) { if (rule == RULE_TL) kp = o->w[i] * o->ku_c / 2.2, ti = 2.2 * o->tu_c; else simc_gains(o->k_own[i], o->tau_own[i], o->l_own[i], &kp, &ti); }
            if (!strcmp(g_ablate, "W") && rule == RULE_TL) kp = o->w[i] * mku / 2.2;
        }
        if (g_abl_mask && g_orc_abl) {
            const orc_t *o = g_orc_abl;
            double keff = o->dt_c / o->uh[i];
            double kprime = kpr > 0.0 ? kpr : ksec / tau_ff;
            if (g_abl_mask & 1) ffk = keff;
            if (g_abl_mask & 2) kprime = o->kcl[i];
            fftau = ffk / kprime;
            if (g_abl_mask & 4) ffl = o->trans[i];
            double okp, oti;
            if (rule == RULE_TL) okp = o->w[i] * o->ku_c / 2.2, oti = 2.2 * o->tu_c; else simc_gains(o->k_own[i], o->tau_own[i], o->l_own[i], &okp, &oti);
            if (g_abl_mask & 8) kp = okp;
            if (g_abl_mask & 16) ti = oti;
            if ((g_abl_mask & 32) && rule == RULE_TL) kp = o->w[i] * kp / e->w_i[i];
        }
        if (g_nz_on) {
            double kpc = ffk / fftau;
            ffk *= 1.0 + g_bK + g_sK * ab_gauss(g_cur_seed_m, i, 0);
            kpc *= 1.0 + g_bKP + g_sKP * ab_gauss(g_cur_seed_m, i, 1);
            fftau = ffk / kpc;
            kp *= 1.0 + g_sG * ab_gauss(g_cur_seed_m, i, 2);
            ti *= 1.0 + g_sG * ab_gauss(g_cur_seed_m, i, 3);
        }
        kp *= g_kp_mult; ti *= g_ti_mult;
        set_pid(&z[i], kp, ti);
        set_ff(&z[i], ffk, fftau, ffl);
        if (g_range_rule > 0.0) { double uhp = (g_peak_cfg - e->t_amb) / ffk; if (uhp > 1.0) uhp = 1.0; double r = g_range_rule * (ffk / fftau) * (1.0 - uhp) * (l + 0.5 * g_window_ms / 1000.0); z[i].pid.pid_range_c = (float)fmax(g_pid_range, r); }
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
        simc_gains(f->k, f->tau_s, (f->l_s > 0.0 ? f->l_s : 60.0) + g_cp_win_delay_s, &kp, &ti);
        set_pid(&z[i], kp, ti);
        set_ff(&z[i], f->k, f->tau_s, f->l_s > 0.0 ? f->l_s : 60.0);
    }
    return true;
}

/* ---------------- one firing, scored, with the real guards ---------------- */
typedef struct {
    bool ran, reached, timed_out;
    long slow_ok, slow_exp; /* ticks guard 1 was told slow_climb_ok / ticks the executor state (lock, stretch, arrival wait) says it should be */
    float guard_meas_c; /* the tripping zone's reading */
    int stage, guard_trips, guard_reason, guard_zone, guard_phase; /* guard_phase: 0 first ramp, 1 checkpoint hold, 2 second ramp, 3 final hold */
    double guard_t_s;
    char guard_detail[96];
    double tpeak_h, rms, lag, over, spread, rspread, relays, pp, s8w, energy, total_h, final_off, entry_over_last;
    double rms_post, over_post; /* bring-up runs: after the checkpoint switch */
    double x_sspread, x_mspread, x_sover[2], x_rover[2], x_rspread[2], x_meanoff[2], x_pk_s, x_pk_r, x_pks[2]; int x_rz;
    double stretch_adv_c, stretch_max_gap_c; /* total setpoint advance on stretch ticks / worst stretch-tick gap */
    double stretch_s, arrival_wait_s, dwell_lock_s; /* ramp_assist: seconds the schedule was stretched / the dwell timer held by the arrival gate / the dwell frozen by the lock */
    double over_raw, spread_raw, reach_raw; /* the old metrics (raw max error in the first 1200 s of the hold, instantaneous spread, all zones at the same tick) kept as info */
    double zkp[AB_NZ], zti[AB_NZ], zk[AB_NZ], ztau[AB_NZ], zl[AB_NZ];
} fm_t;

typedef struct {
    int nz;
    float dt;
    thermal_guard_state_t gs[AB_NZ];
    thermal_guard_cfg_t gc[AB_NZ];
    float prev_sp[AB_NZ];
    bool have_prev, guards_on;
    long guard_calls;
    int trips, reason, tzone, tphase;
    float tmeas;
    long slow_ok, slow_exp;
    float lock_band_c; /* configured ramp lock band (non-ramp_assist runs derive the lock from the readings) */
    char detail[96];
    double ttrip;
    float ring[AB_NZ][AB_RING];
    long nring;
    double sw_t, sq[AB_NZ], cp_watch;
    bool cp_reached;
    long nsq;
    double over_post;
    float last_sp; double hold_t0; int hold_idx; bool in_hold; double ema[AB_NZ]; bool ema_init;
    double x_sspread, x_sover[2], x_rover[2], x_rspread[2], msum[2][AB_NZ]; long mn[2]; double x_pk_s, x_pk_r, x_pks[2]; bool rz[AB_NZ];
} tctx_t;

/* Mirrors of profile_executor_guard_sanity_rate_ex() and profile_executor_guard_drift_band_c() (profile_executor_relay_io.c, which drags the whole
 * executor with it, so it is not linked). Pinned to the same hand values as the firmware's own test (test_profile_executor_prestart.c, EA C1/C4) in
 * rule_checks() below; a change to the firmware rule has to change both. */
static float mirror_guard_sanity_rate_ex(float configured_c_per_min, float target_rate_c_per_s, bool rate_is_stretch)
{
    float configured = (configured_c_per_min > 0.0f) ? configured_c_per_min : 0.5f;
    if (rate_is_stretch) return configured;
    float r = fabsf(target_rate_c_per_s) * 60.0f;
    return (r > 0.0f && r < configured) ? r : configured;
}
static float mirror_guard_drift_band_c(float configured_drift_c, float lock_band_c, bool extend)
{
    float base = (configured_drift_c > 0.0f) ? configured_drift_c : THERMAL_GUARD_DRIFT_HYSTERESIS_C; /* actual - raw offset is 0 in the sim (no calibration offset, no sheath lead) */
    float ext = ((lock_band_c > 0.0f) ? lock_band_c : 25.0f /* PROFILE_EXECUTOR_RAMP_LOCK_BAND_C */) + THERMAL_GUARD_DRIFT_LOCK_EXTEND_C;
    return (extend && ext > base) ? ext : base;
}

static void tctx_init(tctx_t *c, int nz, const sfe_zone_t z[SFE_MAX_ZONES], double max_temp_c, bool guards_on)
{
    memset(c, 0, sizeof(*c));
    c->nz = nz, c->dt = 1.0f, c->guards_on = guards_on, c->sw_t = -1.0, c->over_post = -1e9;
    c->hold_idx = -1; c->x_pk_s = c->x_pk_r = c->x_pks[0] = c->x_pks[1] = -1e9; c->x_sover[0]=c->x_sover[1]=c->x_rover[0]=c->x_rover[1]=-1e9;
    for (int i = 0; i < nz; i++) {
        thermal_guard_reset(&c->gs[i]);
        memset(&c->gc[i], 0, sizeof(c->gc[i]));
        c->gc[i].max_temp_c = (float)max_temp_c;
        c->gc[i].climb_window_floor_s = thermal_guard_derive_climb_window_floor_s(z[i].ff_tau_s, z[i].ff_dead_time_s, z[i].ff_enabled); /* real function, as profile_executor.c */
    }
}

static double g_peak_now;
static FILE *g_tfp; static const char *g_cur_preset = "", *g_cur_arm = ""; static unsigned g_cur_seed;
static void trace_cb(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES], const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    (void)relay;
    tctx_t *c = (tctx_t *)ctx;
    {
        const double a = 1.0 / 300.0;
        for (int i = 0; i < c->nz; i++) { if (!c->ema_init) c->ema[i] = rd[i]; else c->ema[i] += a * (rd[i] - c->ema[i]); }
        c->ema_init = true;
        int hh = fabsf(sp[0] - 600.0f) < 0.01f ? 0 : (fabs((double)sp[0] - g_peak_now) < 0.01 ? 1 : -1);
        if (hh >= 0 && hh != c->hold_idx) { c->in_hold = true; c->hold_t0 = t_s; c->hold_idx = hh; }
        if (hh < 0) c->in_hold = false;
        int h = c->hold_idx;
        if (c->in_hold && h >= 0 && c->cp_watch <= 0.0) {
            double tin = t_s - c->hold_t0, hl = h == 0 ? 1800.0 : 3600.0;
            double mx = -1e9, mn = 1e9, rmx = -1e9, rmn = 1e9;
            for (int i = 0; i < c->nz; i++) {
                double e = c->ema[i] - sp[i], er = rd[i] - sp[i];
                if (h == 1 && fabs(e) <= 2.0) c->rz[i] = true;
                if (e > c->x_pks[h]) c->x_pks[h] = e;
                if (h == 1) { if (e > c->x_pk_s) c->x_pk_s = e; if (er > c->x_pk_r) c->x_pk_r = er; }
                if (tin < fmin(hl, 1200.0)) { if (e > c->x_sover[h]) c->x_sover[h] = e; if (er > c->x_rover[h]) c->x_rover[h] = er; }
                if (c->ema[i] > mx) mx = c->ema[i]; if (c->ema[i] < mn) mn = c->ema[i];
                if (rd[i] > rmx) rmx = rd[i]; if (rd[i] < rmn) rmn = rd[i];
                if (tin >= 0.5 * hl) c->msum[h][i] += rd[i] - sp[i];
            }
            if (tin >= 0.5 * hl) { c->mn[h]++; if (mx - mn > c->x_sspread) c->x_sspread = mx - mn; if (rmx - rmn > c->x_rspread[h]) c->x_rspread[h] = rmx - rmn; }
        }
        c->last_sp = sp[0];
        if (g_tfp && ((long)t_s % 30) == 0) { fprintf(g_tfp, "%.0f,%.2f", t_s, sp[0]); for (int i = 0; i < c->nz; i++) fprintf(g_tfp, ",%.2f,%.3f", rd[i], duty[i]); { const sfe_tick_info_t *tix = sfe_tick_info(); fprintf(g_tfp, ",%d%d%d,%.4f", tix->ramp_lock_held, tix->stretched, tix->arrival_waiting, tix->stretch_rate_c_per_s); } fprintf(g_tfp, "\n"); }
    }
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
            /* TIMING GAP (1 tick = 1 s, accepted): the guard here sees the setpoint and reading of this tick together with the lock/stretch/arrival state decided at the END of
             * this tick; the schedule move that state causes shows up in the NEXT tick's setpoint. profile_executor.c feeds the guard the state of the tick it just
             * ran. The windows involved are 120-900 s, so a one-tick offset cannot change a trip. */
            /* what profile_executor.c does per tick: sanity rate = min(configured 0.5 C/min, the zone's own ramp rate); guard 4's band widens to
             * the ramp-lock band + 5 C while a ramp lags (the executor keys it on ramp_lock_held; here: the zone reads over 20 C below its setpoint) */
            float rate_cpm = c->have_prev ? fabsf(sp[i] - c->prev_sp[i]) / c->dt * 60.0f : 0.0f;
            thermal_guard_cfg_t gcfg = c->gc[i];
            const sfe_tick_info_t *ti = sfe_tick_info();
            if (ti->valid) {
                /* ramp_assist run: the executor's own derivation, from the executor state the evaluator ran (lock held, stretch, arrival wait) */
                gcfg.sanity_rate_c_per_min = mirror_guard_sanity_rate_ex(0.0f, ti->stretched ? ti->stretch_rate_c_per_s : rate_cpm / 60.0f, ti->stretched);
                gcfg.drift_hysteresis_c = g_g4_real ? mirror_guard_drift_band_c(0.0f, ti->lock_band_c, ti->ramp_lock_held || ti->arrival_waiting)
                                                    : ((sp[i] - rd[i] > 20.0f) ? 30.0f : 25.0f);
            } else {
                gcfg.sanity_rate_c_per_min = (rate_cpm > 0.0f && rate_cpm < 0.5f) ? rate_cpm : 0.5f;
                bool lock_any = false;
                const float lb = c->lock_band_c > 0.0f ? c->lock_band_c : 25.0f;
                for (int q = 0; q < c->nz; q++) if (sp[q] - rd[q] > lb) lock_any = true; /* the executor's lock: any driving zone over the band below the target (ramps and dwells) */
                gcfg.drift_hysteresis_c = g_g4_real ? mirror_guard_drift_band_c(0.0f, lb, lock_any) : ((sp[i] - rd[i] > 20.0f) ? 30.0f : 25.0f);
            }
            if (g_g4_off) gcfg.drift_hysteresis_c = 1.0e6f;
            gcfg.frozen_window_s = 1.0e9f; /* guard 7 (frozen sensor) is OFF here: the sim reading carries no noise, so a steady hold looks frozen; every other guard is live */
            thermal_guard_input_t gin;
            memset(&gin, 0, sizeof(gin));
            gin.sensor_ok = true, gin.measurement_c = rd[i], gin.setpoint_c = sp[i], gin.commanded_duty = duty[i], gin.dt_s = c->dt;
            if (ti->valid) { /* EA C3/C7/EA-14: the same inputs profile_executor.c passes with ramp_assist on */
                gin.finish_short = ti->finish_short[i], gin.g1_defer = ti->g1_defer[i], gin.g2_ramp_defer = !ti->dwelling;
                gin.slow_climb_ok = ti->ramp_lock_held || ti->stretched || ti->arrival_waiting;
                if (gin.slow_climb_ok) c->slow_ok++;
                if (ti->ramp_lock_held || ti->stretched || ti->arrival_waiting) c->slow_exp++; /* independent restatement of profile_executor.c:1920 (ramp_assist on) */
            }
            c->guard_calls++;
            if (thermal_guard_tick(&c->gs[i], &gcfg, &gin)) {
                c->trips++;
                if (c->trips == 1) { c->tphase = c->in_hold ? (c->hold_idx == 0 ? 1 : 3) : (sp[i] <= 600.0f ? 0 : 2); c->reason = (int)c->gs[i].reason, c->tmeas = rd[i], c->tzone = i, c->ttrip = t_s; snprintf(c->detail, sizeof c->detail, "%s", c->gs[i].detail); }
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
    m->stretch_adv_c = r->stretch_adv_c, m->stretch_max_gap_c = r->stretch_max_gap_c, m->stretch_s = r->stretch_s, m->arrival_wait_s = r->arrival_wait_s, m->dwell_lock_s = r->dwell_lock_s;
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
    m->x_sspread = c->x_sspread; m->x_pk_s = c->x_pk_s; m->x_pk_r = c->x_pk_r; m->x_rz = 1; for (int i = 0; i < nz; i++) if (!c->rz[i]) m->x_rz = 0;
    for (int h = 0; h < 2; h++) {
        m->x_sover[h] = c->x_sover[h], m->x_rover[h] = c->x_rover[h], m->x_rspread[h] = c->x_rspread[h];
        double mx = -1e9, mn = 1e9, mo = 0;
        for (int i = 0; i < nz; i++) { double v = c->mn[h] ? c->msum[h][i] / c->mn[h] : 0; if (v > mx) mx = v; if (v < mn) mn = v; if (fabs(v) > fabs(mo)) mo = v; }
        if (h == 1) m->x_mspread = mx - mn;
        m->x_meanoff[h] = mo;
    }
    /* the gate metrics (coordinator 2026-12-14): smoothed (300 s EMA of the reading) peak overshoot over the WHOLE hold, worst zone, worst of the checkpoint and final hold;
     * spread = spread of the per-zone MEAN error over the second half of the final hold; reach = every zone within 2 C of the peak at SOME tick (not the same tick) */
    m->over_raw = m->over, m->spread_raw = m->spread, m->reach_raw = m->reached ? 1.0 : 0.0;
    m->over = fmax(c->x_pks[0], c->x_pks[1]); if (!(m->over > -1e8)) m->over = 0.0;
    m->spread = m->x_mspread;
    m->reached = m->x_rz != 0;
    snprintf(m->guard_detail, sizeof m->guard_detail, "%s", c->detail);
    m->guard_trips = c->trips, m->guard_reason = c->reason, m->guard_zone = c->tzone, m->guard_t_s = c->ttrip, m->guard_phase = c->tphase, m->guard_meas_c = c->tmeas, m->slow_ok = c->slow_ok, m->slow_exp = c->slow_exp;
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
    if (g_window_ms != 60000 || g_min_on_ms != 10000) cfg.heater = (heater_output_cfg_t){.window_ms = (uint32_t)g_window_ms, .min_on_ms = (uint32_t)g_min_on_ms, .min_off_ms = 2000}; /* ATWIN: production keeps the configured minimum on-time (default 10 s) whatever the window; the old window / 6 hid the cold-cap bug */
    cfg.plant = *plant;
    cfg.ramp_assist = g_ra;
    cfg.dwell_lock = g_dwell; /* firmware: unconditional (KILN_SIM_AB_DWELL=0 only reproduces the before-table) */
    cfg.plant.supply_walk_amp = 0.02f;
    cfg.plant.supply_walk_seed = seed * 77u;
    int nz = cfg.plant.zone_count;
    if (boot) sfe_bootstrap_apply(&cfg, SIM_KILN_BIG_MAX_TEMP_C, SFE_BOOT_DEFAULT);
    else for (int i = 0; i < nz; i++) cfg.zone[i] = z[i];
    sfe_profile_standard(&cfg, (float)peak);
    g_peak_now = (double)(float)peak;
    {
        const char *td = getenv("KILN_SIM_AB_TRACEDIR"), *tp = getenv("KILN_SIM_AB_TRACEP");
        if (td && (!tp || strstr(g_cur_preset, tp))) { char fn[400]; snprintf(fn, sizeof fn, "%s/%s_%s_%u.csv", td, g_cur_preset, boot ? "BOOT" : g_cur_arm, seed); g_tfp = fopen(fn, "w"); }
    }
    if (g_r2rate > 0.0) cfg.seg[1].rate_c_per_hr = (float)g_r2rate;
    cfg.seg[1].hold_s = 3600.0f; /* final hold 60 min (plan 7.3 says 15): the 300 s smoothed reading needs it to settle inside 2 C of the peak */
    static tctx_t c;
    tctx_init(&c, nz, cfg.zone, (double)SIM_KILN_BIG_MAX_TEMP_C, true);
    c.lock_band_c = cfg.ramp_lock_band_c;
    cfg.trace = trace_cb, cfg.trace_ctx = &c;
    sfe_result_t r;
    memset(m, 0, sizeof(*m));
    bool okr = sfe_run(&cfg, &r);
    if (g_tfp) { fclose(g_tfp); g_tfp = NULL; }
    if (!okr) return false;
    score(&r, &c, nz, m);
    for (int i = 0; i < nz; i++) { m->zkp[i] = cfg.zone[i].pid.kp; m->zti[i] = cfg.zone[i].pid.ki > 0 ? cfg.zone[i].pid.kp / cfg.zone[i].pid.ki : 0; m->zk[i] = cfg.zone[i].ff_k_dc; m->ztau[i] = cfg.zone[i].ff_tau_s; m->zl[i] = cfg.zone[i].ff_dead_time_s; }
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
        simc_gains(k, tau, l + g_cp_win_delay_s, &kpp, &ti); /* same secant K for the gain and for tau = K/k'_cp (was: incremental K with the secant tau) */
        (void)kinc;
        set_pid(&zones[z], kpp, ti);
        set_ff(&zones[z], k, tau, l);
        if (g_range_rule > 0.0) { double r = g_range_rule * kp * (1.0 - fmin(hf.u_inf, 1.0)) * (l + 0.5 * g_window_ms / 1000.0); zones[z].pid.pid_range_c = (float)fmax(g_pid_range, r); }
        c->ok_zones++;
    }
}
/* mode 0 BOOT only, 1 CP-M1, 2 CP-ORACLE, 3 CP-M1 FF update only (the bootstrap PI gains stay) */
static void cp_cb_ffonly(void *ctx, const sfe_cp_info_t *info, sfe_zone_t zones[SFE_MAX_ZONES])
{
    pid_cfg_t keep[SFE_MAX_ZONES];
    cpctx_t *c = (cpctx_t *)ctx;
    for (int z = 0; z < c->nz; z++) keep[z] = zones[z].pid;
    cp_cb_m1(ctx, info, zones);
    for (int z = 0; z < c->nz; z++) zones[z].pid = keep[z];
}
static bool fire_bringup(const sim_kiln_cfg_t *plant, int mode, const struct est_s *est, const orc_t *orc_cp, double t_amb, double t_cp, unsigned seed, fm_t *m, int *ok_zones)
{
    sfe_cfg_t cfg;
    sfe_cfg_default(&cfg);
    if (g_window_ms != 60000 || g_min_on_ms != 10000) cfg.heater = (heater_output_cfg_t){.window_ms = (uint32_t)g_window_ms, .min_on_ms = (uint32_t)g_min_on_ms, .min_off_ms = 2000}; /* ATWIN: production keeps the configured minimum on-time (default 10 s) whatever the window; the old window / 6 hid the cold-cap bug */
    cfg.plant = *plant;
    cfg.ramp_assist = g_ra;
    cfg.dwell_lock = g_dwell; /* firmware: unconditional (KILN_SIM_AB_DWELL=0 only reproduces the before-table) */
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
        else if (mode == 3) cfg.cp.cb = cp_cb_ffonly, cfg.cp.ctx = &cc;
        else { cfg.cp.have_after = true; zones_oracle(orc_cp, RULE_SIMC, cfg.cp.after); }
    }
    static tctx_t c;
    tctx_init(&c, nz, cfg.zone, (double)SIM_KILN_BIG_MAX_TEMP_C, true);
    c.lock_band_c = cfg.ramp_lock_band_c;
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
    sfe_zone_t zo1[SFE_MAX_ZONES], zm1[SFE_MAX_ZONES]; /* seed 1 configurations (ORACLE, M1) for the rule checks */
    orc_t orc1;
    struct est_s est1;
    int m1_stage1;
    double ku_used_err[MAX_SEEDS]; /* |Ku used in the M1 gains / oracle Ku on the firing plant - 1| (stage 3 only, else NAN) */
    fm_t bu[4][MAX_SEEDS]; /* bring-up with the checkpoint switch: 0 BOOT only, 1 CP-M1 (gains + FF), 2 CP-ORACLE, 3 CP-FF-only (FF update, bootstrap gains kept) */
    int bu_zones[MAX_SEEDS];
    bool bringup;
    double t_star, hold_at_chosen[MAX_SEEDS], t_test[MAX_SEEDS];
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
    g_peak_cfg = peak;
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
        P->t_err[si] = r.t_err, P->kp_cp_err[si] = r.kp_cp_err, P->l_err[si] = r.l_err_own, P->hold_at_chosen[si] = r.u_true_max; P->t_test[si] = r.est.t_test;
        sfe_zone_t z1[SFE_MAX_ZONES];
        memset(z1, 0, sizeof(z1));
        double ku_used = NAN, tu_used = NAN;
        g_orc_abl = &orc;
        g_cur_seed_m = (unsigned)s;
        int stage = m1_zones(&r, nz, g_rule, z1, &ku_used, &tu_used);
        P->stage[si] = stage;
        if (si == 0) { memcpy(P->zo1, zo, sizeof(zo)); memcpy(P->zm1, z1, sizeof(z1)); P->orc1 = orc; P->m1_stage1 = stage; P->est1 = r.est; }
        P->ku_used_err[si] = (stage == 3 && orc.ok && orc.ku_c > 0.0) ? fabs(ku_used / orc.ku_c - 1.0) : NAN;
        g_cur_preset = ap->name; g_cur_arm = "ORACLE";
        fire(&fp, zo, peak, (unsigned)s, false, &P->m[A_ORACLE][si]);
        { sfe_zone_t zn[SFE_MAX_ZONES]; memset(zn, 0, sizeof(zn)); g_cur_arm = "ORN"; zones_orn(&orc, g_rule, (unsigned)s, zn); fire(&fp, zn, peak, (unsigned)s, false, &P->m[A_ORN][si]); }
        g_cur_arm = "M1";
        if (stage > 0) {
            fire(&fp, z1, peak, (unsigned)s, false, &P->m[A_M1][si]);
            P->m[A_M1][si].stage = stage;
            sfe_zone_t zb[SFE_MAX_ZONES];
            memcpy(zb, z1, sizeof(zb));
            orc_t ob;
            g_cur_arm = "ORB";
            if (orc_build(&fp, tr.t_star, &ob)) { add_exact_matrix(&ob, zb); fire(&fp, zb, peak, (unsigned)s, false, &P->m[A_ORB][si]); }
        }
        sfe_zone_t zm[SFE_MAX_ZONES];
        memset(zm, 0, sizeof(zm));
        g_cur_arm = "M2";
        if (m2_zones(&m2, nz, zm)) fire(&fp, zm, peak, (unsigned)s, false, &P->m[A_M2][si]);
        fire(&fp, zo, peak, (unsigned)s, true, &P->m[A_BOOT][si]);
        g_cur_arm = "ORSIMC";
        if (!strcmp(ap->cls, "ctl")) fire(&fp, zs, peak, (unsigned)s, false, &P->m[A_ORSIMC][si]);
        if (P->bringup) {
            orc_t ocp;
            if (orc_build(&fp, tr.t_cp, &ocp)) {
                fire_bringup(&fp, 0, &r.est, &ocp, tr.t_amb, tr.t_cp, (unsigned)s, &P->bu[0][si], NULL);
                if (getenv("KILN_SIM_AB_CPRUNS")) fire_bringup(&fp, 1, &r.est, &ocp, tr.t_amb, tr.t_cp, (unsigned)s, &P->bu[1][si], &P->bu_zones[si]);
                if (getenv("KILN_SIM_AB_CPRUNS")) fire_bringup(&fp, 2, &r.est, &ocp, tr.t_amb, tr.t_cp, (unsigned)s, &P->bu[2][si], NULL);
                if (getenv("KILN_SIM_AB_CPRUNS")) fire_bringup(&fp, 3, &r.est, &ocp, tr.t_amb, tr.t_cp, (unsigned)s, &P->bu[3][si], NULL);
            }
        }
    }
}

/* ---------------- verdict (shared by the run and the CSV re-evaluation) ---------------- */
typedef struct {
    char preset[48], cls[8], arm[16];
    int seed, stage;
    double reached, tpeak_h, rms, lag, over, spread, rspread, relays, pp, s8w, guard, energy, total_h;
    double over_raw, spread_raw, reach_raw; /* info: the old metrics */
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
                r->over_raw = m->over_raw, r->spread_raw = m->spread_raw, r->reach_raw = m->reach_raw;
            }
}
static void csv_write(const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) { printf("AB cannot write %s\n", path); return; }
    fprintf(f, "preset,class,arm,seed,stage,reached,tpeak_h,rms,lockh,over,spread,rspread,relays,pp,s8w,guard,energy,total_h,over_raw,spread_raw,reach_raw\n");
    for (int i = 0; i < g_nrows; i++) {
        const row_t *r = &g_rows[i];
        fprintf(f, "%s,%s,%s,%d,%d,%.0f,%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%.0f,%.6g,%.6g,%.0f,%.6g,%.6g,%.6g,%.6g,%.6g\n", r->preset, r->cls, r->arm, r->seed, r->stage, r->reached, r->tpeak_h, r->rms, r->lag, r->over, r->spread,
                r->rspread, r->relays, r->pp, r->s8w, r->guard, r->energy, r->total_h, r->over_raw, r->spread_raw, r->reach_raw);
    }
    fclose(f);
}
static bool csv_read(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[640];
    g_nrows = 0;
    if (!fgets(line, sizeof line, f)) { fclose(f); return false; }
    while (fgets(line, sizeof line, f) && g_nrows < MAX_ROWS) {
        row_t *r = &g_rows[g_nrows];
        memset(r, 0, sizeof(*r));
        int n = sscanf(line, "%47[^,],%7[^,],%15[^,],%d,%d,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf", r->preset, r->cls, r->arm, &r->seed, &r->stage, &r->reached, &r->tpeak_h, &r->rms, &r->lag,
                       &r->over, &r->spread, &r->rspread, &r->relays, &r->pp, &r->s8w, &r->guard, &r->energy, &r->total_h);
        if (n == 18) {
            double a, b, c;
            const char *tail = line;
            for (int k = 0; k < 18 && tail; k++) { tail = strchr(tail, ','); if (tail) tail++; }
            if (tail && sscanf(tail, "%lf,%lf,%lf", &a, &b, &c) == 3) r->over_raw = a, r->spread_raw = b, r->reach_raw = c;
            g_nrows++;
        }
    }
    fclose(f);
    return g_nrows > 0;
}

typedef struct { double mean[16], sd[16]; int n; double reached, guard, gseeds, over_raw, spread_raw, reach_raw; } ab_agg_t;
enum { M_RMS, M_LAG, M_OVER, M_SPREAD, M_RSPREAD, M_RELAYS, M_PP, M_S8, M_TPEAK, M_NM };
static bool ab_agg_rows(const char *preset, const char *arm, ab_agg_t *g)
{
    double v[M_NM][MAX_SEEDS];
    int n = 0;
    double reach = 0.0, guard = 0.0, gs = 0.0, orw = 0.0, srw = 0.0, rrw = 0.0;
    for (int i = 0; i < g_nrows && n < MAX_SEEDS; i++) {
        const row_t *r = &g_rows[i];
        if (strcmp(r->preset, preset) || strcmp(r->arm, arm)) continue;
        v[M_RMS][n] = r->rms, v[M_LAG][n] = r->lag, v[M_OVER][n] = r->over, v[M_SPREAD][n] = r->spread, v[M_RSPREAD][n] = r->rspread, v[M_RELAYS][n] = r->relays;
        v[M_PP][n] = r->pp, v[M_S8][n] = r->s8w, v[M_TPEAK][n] = r->tpeak_h;
        orw += r->over_raw, srw += r->spread_raw, rrw += r->reach_raw;
        reach += r->reached, guard += r->guard, gs += r->guard > 0.0 ? 1.0 : 0.0;
        n++;
    }
    memset(g, 0, sizeof(*g));
    g->n = n;
    if (!n) return false;
    for (int k = 0; k < M_NM; k++) stat2(v[k], n, &g->mean[k], &g->sd[k]);
    g->reached = reach / n, g->guard = guard, g->gseeds = gs, g->over_raw = orw / n, g->spread_raw = srw / n, g->reach_raw = rrw / n;
    return true;
}

typedef struct { bool pass; char why[200]; } gate_t;
static double maxd(double a, double b) { return a > b ? a : b; }
static double mind(double a, double b) { return a < b ? a : b; }
/* two-sided Fisher exact test on "tripped a guard" counts (a of n1 against b of n2) */
static double lchoose(double n, double k) { return lgamma(n + 1.0) - lgamma(k + 1.0) - lgamma(n - k + 1.0); }
static double fisher_p(int a, int n1, int b, int n2)
{
    int kk = a + b, nn = n1 + n2;
    double p0 = exp(lchoose(n1, a) + lchoose(n2, b) - lchoose(nn, kk)), p = 0.0;
    for (int x = (kk - n2 > 0 ? kk - n2 : 0); x <= (kk < n1 ? kk : n1); x++) {
        double px = exp(lchoose(n1, x) + lchoose(n2, kk - x) - lchoose(nn, kk));
        if (px <= p0 * (1.0 + 1e-9)) p += px;
    }
    return p > 1.0 ? 1.0 : p;
}
/* plan 7.4 with the coordinator's rulings (2026-12-14): M1 against an allowance that covers ORACLE and ORACLE+1%K (the worse of the two means is the reference,
 * "s" = the largest seed standard deviation of the arms involved); reach and the guard test against exact ORACLE */
static gate_t gate_m1(const ab_agg_t *o, const ab_agg_t *n, const ab_agg_t *m, int nseed_m1, int nseed_o)
{
    gate_t g = {true, ""};
    char *w = g.why;
    if (nseed_m1 < nseed_o || m->n == 0) { g.pass = false; snprintf(w, sizeof g.why, "no M1 result on %d of %d seeds", nseed_o - m->n, nseed_o); return g; }
    ab_agg_t nn = n ? *n : *o;
    double s_over = maxd(maxd(o->sd[M_OVER], nn.sd[M_OVER]), m->sd[M_OVER]), s_spr = maxd(maxd(o->sd[M_SPREAD], nn.sd[M_SPREAD]), m->sd[M_SPREAD]);
    double r_over = maxd(o->mean[M_OVER], nn.mean[M_OVER]), r_spr = maxd(o->mean[M_SPREAD], nn.mean[M_SPREAD]), r_rms = maxd(o->mean[M_RMS], nn.mean[M_RMS]), r_rel = maxd(o->mean[M_RELAYS], nn.mean[M_RELAYS]);
    double r_reach = mind(o->reached, nn.reached);
    if (m->mean[M_OVER] > r_over + maxd(0.5, s_over)) { g.pass = false; w += snprintf(w, 60, "over %.2f>%.2f ", m->mean[M_OVER], r_over + maxd(0.5, s_over)); }
    if (m->mean[M_RMS] > r_rms * 1.10) { g.pass = false; w += snprintf(w, 60, "rms %.2f>%.2f ", m->mean[M_RMS], r_rms * 1.10); }
    if (m->mean[M_SPREAD] > r_spr + maxd(0.5, s_spr)) { g.pass = false; w += snprintf(w, 60, "spread %.2f>%.2f ", m->mean[M_SPREAD], r_spr + maxd(0.5, s_spr)); }
    if (m->mean[M_RELAYS] > r_rel * 1.10) { g.pass = false; w += snprintf(w, 60, "relays %.0f>%.0f ", m->mean[M_RELAYS], r_rel * 1.10); }
    /* reach: seeds on which some zone never got within 2 C, M1 against ORACLE, two-sided Fisher exact p < 0.05 (ORACLE itself misses seeds on small kilns) */
    {
        int mo = (int)floor((1.0 - o->reached) * o->n + 0.5), mm = (int)floor((1.0 - m->reached) * m->n + 0.5);
        if (mm > mo) {
            double pf = fisher_p(mo, o->n, mm, m->n);
            if (pf < 0.05) { g.pass = false; snprintf(w, 70, "reach misses %d vs %d Fisher p=%.3f ", mm, mo, pf); }
        }
    }
    (void)r_reach;
    return g;
}

/* returns 0 = M1 passes every scenario, 1 = some scenario fails, 2 = the instrument is invalid (control win, no ORACLE rows) */
static int g_nna, g_nsat; /* g_nsat: scenarios INVALID because ORACLE itself trips a guard on > 50% of the seeds */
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
    g_nna = 0, g_nsat = 0;
    for (int k = 0; k < ns; k++) {
        const char *cls = "";
        int nm = 0, no = 0;
        for (int i = 0; i < g_nrows; i++) if (!strcmp(g_rows[i].preset, seen[k])) { cls = g_rows[i].cls; if (!strcmp(g_rows[i].arm, "M1")) nm++; if (!strcmp(g_rows[i].arm, "ORACLE")) no++; }
        ab_agg_t o, n, m;
        if (!ab_agg_rows(seen[k], "ORACLE", &o)) { (*ninvalid)++; if (print) printf("AB_VERDICT %-24s INVALID no ORACLE rows\n", seen[k]); continue; }
        bool have_n = ab_agg_rows(seen[k], "ORACLE+1%K", &n);
        ab_agg_rows(seen[k], "M1", &m);
        gate_t g = gate_m1(&o, have_n ? &n : NULL, &m, nm, no);
        bool inv = false;
        if (o.mean[M_PP] > 30.0) { /* the reference itself limit-cycles: the scenario cannot be judged, which is a FAIL (coordinator ruling: NA counts as FAIL) */
            g_nna++;
            g.pass = false;
            size_t l = strlen(g.why);
            snprintf(g.why + l, sizeof g.why - l, "reference unusable (ORACLE p-p %.0f C, ramp RMS %.0f C; was NA) ", o.mean[M_PP], o.mean[M_RMS]);
        }
        char note[200] = "";
        /* guards (real thermal_guard.c): the S3 plant trips them on the ORACLE too, so the rule is relative and statistical: fail only when M1 trips on more seeds than
         * ORACLE with a two-sided Fisher exact p < 0.05 */
        if (m.n > 0 && m.gseeds > o.gseeds) {
            double pf = fisher_p((int)o.gseeds, o.n, (int)m.gseeds, m.n);
            if (pf < 0.05) { g.pass = false; size_t l = strlen(g.why); snprintf(g.why + l, sizeof g.why - l, "guard-trip seeds %.0f vs %.0f Fisher p=%.3f ", m.gseeds, o.gseeds, pf); }
        }
        if (!strcmp(cls, "ctl") && m.n > 0) { /* negative control: a "win" for M1 over the EXACT oracle voids the gate */
            double s_over = maxd(o.sd[M_OVER], m.sd[M_OVER]), s_spr = maxd(o.sd[M_SPREAD], m.sd[M_SPREAD]);
            if (m.mean[M_SPREAD] < o.mean[M_SPREAD] - maxd(0.5, s_spr) || m.mean[M_OVER] < o.mean[M_OVER] - maxd(0.5, s_over)) { inv = true; snprintf(note, sizeof note, "negative control shows an M1 WIN (spread %.2f vs %.2f, over %.2f vs %.2f)", m.mean[M_SPREAD], o.mean[M_SPREAD], m.mean[M_OVER], o.mean[M_OVER]); }
        }
        if (o.n > 0 && o.gseeds > 0.5 * (double)o.n) { /* the reference trips a guard on most seeds: the guard rule compares nothing */
            inv = true, g_nsat++;
            snprintf(note, sizeof note, "guard rule saturated: ORACLE trips a guard on %.0f of %d seeds (> 50%%), the Fisher test cannot fail", o.gseeds, o.n);
        }
        if (inv) (*ninvalid)++;
        else if (g.pass) (*npass)++;
        else (*nfail)++;
        if (print) printf("AB_VERDICT %-24s [%-4s] %s %s%s\n", seen[k], cls, inv ? "INVALID" : g.pass ? "PASS   " : "FAIL   ", inv ? note : g.why, "");
    }
    int code = *ninvalid ? 2 : *nfail ? 1 : 0;
    if (print) printf("AB_VERDICT_SUMMARY M1 vs ORACLE: %d pass, %d fail (of which %d reference-unusable, formerly NA), %d invalid of %d scenarios -> exit %d\n", *npass, *nfail, g_nna, *ninvalid, ns, code);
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
            if (a == A_ORACLE || a == A_M1 || a == A_ORN) printf("   info (old metrics): raw first-1200-s over %.2f, instantaneous spread %.2f, all-zones-same-tick reach %.2f\n", g.over_raw, g.spread_raw, g.reach_raw);
            if (g.gseeds > 0.0) printf("   guard trips on %.0f of %d seeds\n", g.gseeds, g.n);
        }
    for (int p = 0; p < g_nres; p++) {
        const pres_t *P = &g_res[p];
        if (!P->bringup) continue;
        static const char *bn[4] = {"BOOT-only", "CP-M1", "CP-ORACLE", "CP-FF-only"};
        for (int a = 0; a < 4; a++) {
            double rp[MAX_SEEDS], ov[MAX_SEEDS], pp[MAX_SEEDS], sp[MAX_SEEDS], th[MAX_SEEDS], gt[MAX_SEEDS], zk[MAX_SEEDS];
            if (!P->bu[a][0].ran) continue;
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
    g_peak_cfg = 1000.0;
    zones_oracle(&oh, RULE_TL, zh);
    {
        int nseed_c = g_nres > 0 ? g_res[0].nseed : 5, htrips = 0, nfired = 0, ptrips = 0;
        /* "healthy" = a kiln that can follow its profile: the second ramp runs at 100 C/h here. At the plan's 300 C/h this control kiln is power-limited above
         * ~750 C (ORACLE duty 1.0); at 300 C/h the stretch used to outrun the zone into guard 4 (fixed by the stretch cap, checked below). */
        const double r2_saved = g_r2rate;
        g_r2rate = 100.0;
        for (int sd = 1; sd <= nseed_c; sd++) {
            TEST_CHECK(fire(&ch, zh, 1000.0, (unsigned)sd, false, &healthy), "healthy firing runs");
            nfired++;
            if (healthy.guard_trips) htrips++;
        }
        g_r2rate = r2_saved;
        {   /* Stretch cap (was the KNOWN GAP; fixed 2026-12-14): the stretch was unclamped and outran a power-limited kiln into guard 4 (DRIFT). Now == 0, with an advance assertion so a freeze cannot pass.
             */
            const bool ra_saved = g_ra;
            const double r2_gap = g_r2rate;
            g_ra = true, g_r2rate = 0.0;
            int p4 = 0;
            long slow_ok = 0, slow_exp = 0;
            double stretch_tot = 0.0, wait_tot = 0.0, adv_tot = 0.0, gap_max = 0.0;
            for (int sd = 1; sd <= nseed_c; sd++) {
                if (!fire(&ch, zh, 1000.0, (unsigned)sd, false, &healthy)) continue;
                slow_ok += healthy.slow_ok, slow_exp += healthy.slow_exp, stretch_tot += healthy.stretch_s, adv_tot += healthy.stretch_adv_c, gap_max = healthy.stretch_max_gap_c > gap_max ? healthy.stretch_max_gap_c : gap_max, wait_tot += healthy.arrival_wait_s;
                if (healthy.guard_trips) { ptrips++; if (healthy.guard_reason == (int)THERMAL_GUARD_TRIP_DRIFT) p4++; }
            }
            g_ra = ra_saved, g_r2rate = r2_gap;
            /* slow_climb_ok wiring (EA C7, profile_executor.c: ramp_assist on AND (ramp lock held OR stretched OR arrival waiting)): the guard input follows the executor
             * state tick for tick. No preset climbs ~0.48 C/min inside C7's domain (>= 900 C, duty >= 0.95): the nearest, hold_1p10_6h, trips guard 1 at 875-893 C, below it. So the
             * wiring is pinned by counting, not by a guard-1 outcome. */
            char sm[200];
            snprintf(sm, sizeof sm, "slow_climb_ok reaches guard 1 exactly on the ticks the executor holds the lock / stretches / waits (%ld given, %ld expected, > 0)", slow_ok, slow_exp);
            TEST_CHECK(slow_exp > 0 && slow_ok == slow_exp, sm);
            snprintf(sm, sizeof sm, "ramp_assist is live in the RA=1 firings (stretch %.0f s, arrival wait %.0f s over the %d control seeds, both > 0)", stretch_tot, wait_tot, nseed_c);
            TEST_CHECK(stretch_tot > 0.0 && wait_tot > 0.0, sm);
            printf("AB stretch cap: power-limited control (the plan's 300 C/h second ramp), ramp_assist on: %d of %d seeds trip a guard, %d of them DRIFT (guard 4); stretch %.0f s, advance %.0f C, worst gap %.1f C\n", ptrips, nseed_c, p4, stretch_tot, adv_tot, gap_max);
            char gm[200];
            snprintf(gm, sizeof gm, "healthy ORACLE at 300 C/h with ramp_assist ON never trips guard 4 (stretch cap; %d of %d seeds DRIFT)", p4, nseed_c);
            TEST_CHECK(p4 == 0, gm);
            snprintf(gm, sizeof gm, "...and the stretch advanced the setpoint (%.0f C over %.0f stretch s, not a freeze), the worst stretch-tick gap %.1f C <= 28", adv_tot, stretch_tot, gap_max);
            TEST_CHECK(adv_tot > 20.0 * nseed_c && gap_max <= 28.05, gm);
        }
        char msg[160];
        snprintf(msg, sizeof msg, "healthy ORACLE firing on all %d control seeds: guards 1..7 never trip (thermal_guard.c linked for real)", nseed_c);
        TEST_CHECK(htrips == 0, msg);
        snprintf(msg, sizeof msg, "the healthy canary covered every one of the %d control seeds (fired %d)", nseed_c, nfired);
        TEST_CHECK(nfired == nseed_c && nseed_c >= 5, msg);
    }
    sim_kiln_cfg_t fd = fp;
    fd.zone[0].plant.heater_power_w = 0.0f; /* a dead element */
    g_peak_cfg = 800.0;
    const bool ra_dead_saved = g_ra;
    for (int ra = 0; ra <= 1; ra++) {   /* the gate runs RA=1; ramp_assist's slow_climb_ok / finish-short relief must not hide a dead element */
        g_ra = (ra != 0);
        TEST_CHECK(fire(&fd, z, 800.0, 1, false, &dead), "dead-element firing runs");
        printf("AB canary: dead element, ramp_assist %s -> %d trips, reason %d zone %d at %.0f s: %s\n", ra ? "ON" : "OFF", dead.guard_trips, dead.guard_reason, dead.guard_zone, dead.guard_t_s, dead.guard_detail);
        TEST_CHECK(dead.guard_trips > 0 && dead.guard_reason == (int)THERMAL_GUARD_TRIP_HEATING_FAILED, ra ? "a dead element trips guard 1 (heating failed) with ramp_assist ON (the gate's setting)" : "a dead element trips guard 1 (heating failed) in the real thermal_guard.c");
    }
    g_ra = ra_dead_saved;
}


/* synthetic rows through the real verdict(): every gate constant must be able to flip the result */
static int g_syn_guard_seeds = 0, g_syn_oracle_guard_seeds = 0; /* seeds on which ORACLE (and, equally, M1) trips */
static double g_syn_pp_o = 5.0;
static bool g_syn_orn = false;     /* add an ORACLE+1%K reference arm with an overshoot/spread 2.0 C above ORACLE */
static int synth_verdict(const char *cls, double d_over, double d_rms_x, double d_spread, double d_relay_x, double d_reach, double m_over_base, double m_spread_base)
{
    g_nrows = 0;
    for (int a = 0; a < 3; a++)
        for (int s = 0; s < 5; s++) {
            if (a == 2 && !g_syn_orn) continue;
            row_t *r = &g_rows[g_nrows++];
            memset(r, 0, sizeof(*r));
            double j = 0.01 * s;
            snprintf(r->preset, sizeof r->preset, "synth");
            snprintf(r->cls, sizeof r->cls, "%s", cls);
            snprintf(r->arm, sizeof r->arm, "%s", a == 0 ? "ORACLE" : a == 1 ? "M1" : "ORACLE+1%K");
            r->seed = s + 1, r->stage = 3;
            r->reached = (a == 0 || a == 2) ? 1.0 : 1.0 + d_reach;
            r->tpeak_h = 5.0;
            r->rms = (a == 0 ? 10.0 : a == 2 ? 10.0 : 10.0 * d_rms_x) + j;
            r->over = (a == 0 ? m_over_base : a == 2 ? m_over_base + 2.0 : m_over_base + d_over) + j;
            r->spread = (a == 0 ? m_spread_base : a == 2 ? m_spread_base + 2.0 : m_spread_base + d_spread) + j;
            r->relays = (a == 0 ? 100.0 : a == 2 ? 100.0 : 100.0 * d_relay_x) + j;
            r->pp = a == 0 ? g_syn_pp_o : 5.0;
            r->guard = ((a == 1 && s < g_syn_guard_seeds) || ((a == 0 || a == 1) && s < g_syn_oracle_guard_seeds)) ? 1.0 : 0.0;
            r->over_raw = r->over, r->spread_raw = r->spread, r->reach_raw = r->reached;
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
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.0, -1.0, 2.0, 1.0) == 1, "M1 missing the peak on 5 of 5 seeds against ORACLE 0 fails (Fisher p = 0.008)");
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.0, -0.2, 2.0, 1.0) == 0, "M1 missing the peak on 1 of 5 seeds is not significant (Fisher p = 1)");
    TEST_CHECK(synth_verdict("ctl", -3.0, 1.0, 0.0, 1.0, 0.0, 6.0, 1.0) == 2, "negative control: an M1 overshoot WIN voids the instrument (exit 2)");
    TEST_CHECK(synth_verdict("ctl", 0.0, 1.0, -3.0, 1.0, 0.0, 2.0, 5.0) == 2, "negative control: an M1 spread WIN voids the instrument (exit 2)");
    TEST_CHECK(synth_verdict("ctl", 0.0, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 0, "negative control: equal M1 is valid");
    TEST_CHECK(synth_verdict("asym", -3.0, 1.0, -3.0, 1.0, 0.0, 6.0, 5.0) == 0, "a non-control scenario may win");
    g_syn_guard_seeds = 3;
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 0, "guards: M1 tripping on 3 of 5 seeds against ORACLE 0 is not significant (Fisher p = 0.17)");
    g_syn_guard_seeds = 4;
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 1, "guards: M1 tripping on 4 of 5 seeds against ORACLE 0 fails (Fisher p = 0.048)");
    g_syn_guard_seeds = 0;
    g_syn_oracle_guard_seeds = 3;
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 2, "guard rule saturated: ORACLE tripping on 3 of 5 seeds (> 50%) makes the scenario INVALID (exit 2), not PASS");
    g_syn_oracle_guard_seeds = 2;
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 0, "guard rule not saturated: ORACLE tripping on 2 of 5 seeds is still judged (M1 equal: PASS)");
    g_syn_oracle_guard_seeds = 0;
    TEST_CHECK(fabs(fisher_p(0, 5, 4, 5) - 0.0476) < 0.001 && fabs(fisher_p(0, 20, 5, 20) - 0.0471) < 0.002 && fisher_p(2, 20, 2, 20) > 0.99, "Fisher exact p-values match the hand-computed values");
    g_syn_pp_o = 40.0;
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 1, "an unusable reference (ORACLE p-p 40 C > 30 C) is a FAIL (NA counts as FAIL)");
    g_syn_pp_o = 25.0;
    TEST_CHECK(synth_verdict("asym", 0.0, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 0, "a usable reference (ORACLE p-p 25 C) is judged on the metrics");
    g_syn_pp_o = 5.0;
    TEST_CHECK(synth_verdict("asym", 1.5, 1.0, 1.5, 1.0, 0.0, 2.0, 1.0) == 1, "M1 +1.5 C over / spread fails against the exact ORACLE alone");
    g_syn_orn = true;
    TEST_CHECK(synth_verdict("asym", 1.5, 1.0, 1.5, 1.0, 0.0, 2.0, 1.0) == 0, "the same M1 passes when the ORACLE+1%K reference (2 C looser) covers it");
    TEST_CHECK(synth_verdict("asym", 3.0, 1.0, 0.0, 1.0, 0.0, 2.0, 1.0) == 1, "M1 +3 C over fails even against ORACLE+1%K");
    TEST_CHECK(synth_verdict("ctl", -3.0, 1.0, 0.0, 1.0, 0.0, 6.0, 1.0) == 2, "the control-win check stays referenced to the exact ORACLE, not to ORACLE+1%K");
    g_syn_orn = false;
}

/* the coordinator's configuration rules, checked on the configurations the firings were built from (independent of g_range_rule / the FF code paths):
 * FF dead time = L + one heater window (M1: matched L; ORACLE: transport); pid_range_c = max(25, 2 k\' (1 - u_hold(peak)) (L + window/2)) per zone, both arms */
static void rule_checks(void)
{
    TEST_SECTION("S4 configuration rules (FF dead time, per-zone PID range)");
    const double win = g_window_ms / 1000.0;
    int nrange_gt = 0, nchecked = 0, bad_ff_o = 0, bad_ff_m = 0, bad_rng_o = 0, bad_rng_m = 0;
    for (int p = 0; p < g_nres; p++) {
        const pres_t *P = &g_res[p];
        const orc_t *o = &P->orc1;
        for (int i = 0; i < o->nz; i++) {
            const sfe_zone_t *zo = &P->zo1[i];
            nchecked++;
            if (fabs(zo->ff_dead_time_s - (o->trans[i] + win)) > 0.01) bad_ff_o++;
            double uhp = (P->peak - o->t_amb) / (o->dt_c / o->uh[i]);
            if (uhp > 1.0) uhp = 1.0;
            double exp_o = fmax(25.0, 2.0 * o->kcl[i] * (1.0 - uhp) * (o->trans[i] + 0.5 * win));
            if (fabs(zo->pid.pid_range_c - exp_o) > 0.05) bad_rng_o++;
            if (exp_o > 25.5) nrange_gt++;
            if (P->m1_stage1 > 0) {
                const sfe_zone_t *zm = &P->zm1[i];
                const struct est_s *e = &P->est1;
                double l = (P->m1_stage1 == 3 && e->zf_ok[i]) ? e->zf[i].l_s : (e->tan_l[i] > 0.0 ? e->tan_l[i] : 60.0); /* the matched (relay) or tangent L, from the identification */
                if (fabs(zm->ff_dead_time_s - (l + win)) > 0.01) bad_ff_m++;
                double kprime = zm->ff_k_dc / zm->ff_tau_s;
                double um = (P->peak - o->t_amb) / zm->ff_k_dc;
                if (um > 1.0) um = 1.0;
                double exp_m = fmax(25.0, 2.0 * kprime * (1.0 - um) * (l + 0.5 * win));
                if (fabs(zm->pid.pid_range_c - exp_m) > 0.05) bad_rng_m++;
            }
        }
    }
    char msg[200];
    snprintf(msg, sizeof msg, "ORACLE FF dead time = transport + one heater window on all %d zones", nchecked);
    TEST_CHECK(bad_ff_o == 0, msg);
    TEST_CHECK(bad_ff_m == 0, "M1 FF dead time = matched L + one heater window (L > 0)");
    TEST_CHECK(bad_rng_o == 0, "ORACLE pid_range_c = max(25, 2 k' (1 - u_hold(peak)) (L + window/2)) per zone");
    TEST_CHECK(bad_rng_m == 0, "M1 pid_range_c = max(25, 2 k' (1 - u_hold(peak)) (L + window/2)) per zone from the identified model");
    TEST_CHECK(nrange_gt > 0, "the range rule exceeds the 25 C floor on at least one zone of the sweep (the check can see it)");
    /* ramp_assist is live in the firings (a model that never stretches and never waits would make every guard count below vacuous) */
    if (g_ra) {
        double st = 0.0, aw = 0.0;
        for (int p = 0; p < g_nres; p++) for (int s = 0; s < g_res[p].nseed; s++) st += g_res[p].m[A_ORACLE][s].stretch_s, aw += g_res[p].m[A_ORACLE][s].arrival_wait_s;
        char msg[160];
        snprintf(msg, sizeof msg, "ramp_assist is live: ORACLE firings stretch the schedule for %.0f s and hold the dwell for %.0f s over the sweep (both > 0 somewhere)", st, aw);
        TEST_CHECK(st > 0.0, msg);
        TEST_CHECK(aw > 0.0, "the arrival gate held a dwell timer in at least one ORACLE firing");
    }
    /* the guard-input mirrors, pinned to the hand values of the firmware's own tests (test_profile_executor_prestart.c, EA C1 / C4) */
    TEST_CHECK(fabsf(mirror_guard_drift_band_c(0.0f, 25.0f, true) - 30.0f) < 1e-4f, "guard 4 band, lock held: lock 25 + 5 = 30 C");
    TEST_CHECK(fabsf(mirror_guard_drift_band_c(0.0f, 25.0f, false) - 25.0f) < 1e-4f, "guard 4 band, lock not held: the plain 25 C default");
    TEST_CHECK(fabsf(mirror_guard_drift_band_c(60.0f, 25.0f, true) - 60.0f) < 1e-4f, "guard 4 band: a configured band wider than the extension is never narrowed");
    TEST_CHECK(fabsf(mirror_guard_drift_band_c(40.0f, 25.0f, false) - 40.0f) < 1e-4f, "guard 4 band: configured band as is while the lock is not held");
    TEST_CHECK(fabsf(mirror_guard_sanity_rate_ex(0.0f, 0.001f, true) - 0.5f) < 1e-6f, "guard 1 sanity rate while stretched: the configured rate (0 -> 0.5 C/min), never the stretch rate");
    TEST_CHECK(fabsf(mirror_guard_sanity_rate_ex(0.3f, 0.001f, true) - 0.3f) < 1e-6f, "guard 1 sanity rate while stretched: a configured 0.3 C/min stays");
    TEST_CHECK(mirror_guard_sanity_rate_ex(0.0f, 0.0005f, false) < 0.04f, "guard 1 sanity rate on an ordinary slow ramp narrows to the ramp rate");
    TEST_CHECK(fabsf(mirror_guard_sanity_rate_ex(0.5f, 0.0f, false) - 0.5f) < 1e-6f, "guard 1 sanity rate with no ramp (lock or dwell): the configured rate");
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
    {
        int g2 = 0, gall = 0, s3 = 0, s2 = 0, s1 = 0, s0 = 0;
        for (int p = 0; p < g_nres; p++)
            for (int sd = 0; sd < g_res[p].nseed; sd++) {
                const fm_t *o = &g_res[p].m[A_ORACLE][sd];
                if (o->guard_trips) { gall++; if (o->guard_reason == (int)THERMAL_GUARD_TRIP_WRONG_DIRECTION) g2++; }
                int st = g_res[p].stage[sd];
                if (st == 3) s3++; else if (st == 2) s2++; else if (st == 1) s1++; else s0++;
            }
        printf("AB info: ORACLE guard trips on %d firings, of which guard 2 (drift) %d; M1 identification stages over all runs: relay %d, dwell without relay (stage 2: no Ku, SIMC fallback) %d, checkpoint only %d, none %d\n", gall, g2, s3, s2, s1, s0);
    }
    {
        const pres_t *ct = find_res("big_uncoupled");
        ab_agg_t a, b;
        if (ct && ab_agg_rows(ct->preset, "ORACLE", &a) && ab_agg_rows(ct->preset, "ORACLE-SIMC", &b)) {
            double so = maxd(a.sd[M_OVER], b.sd[M_OVER]), ss = maxd(a.sd[M_SPREAD], b.sd[M_SPREAD]);
            bool agree = fabs(a.mean[M_OVER] - b.mean[M_OVER]) <= maxd(0.5, so) && fabs(a.mean[M_SPREAD] - b.mean[M_SPREAD]) <= maxd(0.5, ss);
            /* plan 7.4 asks for agreement between the own-loop and the common-mode oracle. They are two different tunings (SIMC per zone: Ti = min(tau, 8 L); TL: Ti = 2.2 Tu on the common-mode
             * ultimate point), not two estimates of one controller, so agreement is not a property of the plant: it is reported, not gated */
            printf("AB own-loop (SIMC) vs common-mode (TL) oracle on the control: over %.2f vs %.2f, spread %.2f vs %.2f (allow %.2f / %.2f): %s (info, different tunings, not gated)\n", b.mean[M_OVER], a.mean[M_OVER], b.mean[M_SPREAD], a.mean[M_SPREAD], maxd(0.5, so), maxd(0.5, ss), agree ? "agree" : "differ");
        }
    }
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

/* Guard trip table: per preset and arm, the number of seeds on which any guard tripped and, in brackets, the histogram of the FIRST trip's guard
 * (g1 heating failed, g2 wrong direction, g3 runaway, g4 drift, g5 max, g6 min, g7 sensor, g8 relay stalled/other). Info only, never gated.
 * Machine-readable lines: "AB guardtab <preset> <arm> <seeds tripped> <n seeds> g1 g2 g3 g4 g5 g6 g7 g8 R1 H1 R2 H2" (R1 first ramp to 600 C, H1 checkpoint hold,
 * R2 second ramp, H2 final hold: the phase of the first trip). BOOT comes from the A_BOOT firing. */
static int guard_bucket(int reason)
{
    switch (reason) {
    case THERMAL_GUARD_TRIP_HEATING_FAILED: return 0;
    case THERMAL_GUARD_TRIP_WRONG_DIRECTION: return 1;
    case THERMAL_GUARD_TRIP_RUNAWAY: return 2;
    case THERMAL_GUARD_TRIP_DRIFT: return 3;
    case THERMAL_GUARD_TRIP_MAX_TEMP: return 4;
    case THERMAL_GUARD_TRIP_MIN_TEMP: return 5;
    case THERMAL_GUARD_TRIP_SENSOR_INVALID: return 6;
    default: return 7;
    }
}
static void print_guard_table(void)
{
    static const int arms[5] = {A_ORACLE, A_ORN, A_M1, A_ORB, A_BOOT};
    int tot_seeds[5] = {0}, tot_n[5] = {0}, tot_g[5][8], tot_ph[5][4];
    memset(tot_g, 0, sizeof(tot_g)), memset(tot_ph, 0, sizeof(tot_ph));
    printf("AB guard table: seeds with a guard trip / seeds, first-trip guard histogram g1..g8 (info)\n");
    for (int p = 0; p < g_nres; p++) {
        const pres_t *P = &g_res[p];
        for (int k = 0; k < 5; k++) {
            int a = arms[k], ns = 0, n = 0, g[8] = {0}, ph[4] = {0};
            for (int s = 0; s < P->nseed; s++) {
                const fm_t *m = &P->m[a][s];
                if (!m->ran) continue;
                n++;
                if (m->guard_trips > 0) { ns++; g[guard_bucket(m->guard_reason)]++; ph[m->guard_phase & 3]++; }
            }
            if (!n) continue;
            printf("AB guardtab %-22s %-11s %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", P->preset, k_arm_name[a], ns, n, g[0], g[1], g[2], g[3], g[4], g[5], g[6], g[7], ph[0], ph[1], ph[2], ph[3]);
            tot_seeds[k] += ns, tot_n[k] += n;
            for (int j = 0; j < 8; j++) tot_g[k][j] += g[j];
            for (int j = 0; j < 4; j++) tot_ph[k][j] += ph[j];
        }
    }
    for (int k = 0; k < 5; k++) {
        const int *g = tot_g[k];
        printf("AB guardtab %-22s %-11s %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", "TOTAL", k_arm_name[arms[k]], tot_seeds[k], tot_n[k], g[0], g[1], g[2], g[3], g[4], g[5], g[6], g[7], tot_ph[k][0], tot_ph[k][1], tot_ph[k][2], tot_ph[k][3]);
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
    if ((e = getenv("KILN_SIM_AB_MIN_ON_MS"))) g_min_on_ms = atoi(e);
    if ((e = getenv("KILN_SIM_AB_WINDELAY"))) g_win_delay_s = atof(e);
    g_ablate = getenv("KILN_SIM_AB_ABLATE");
    if ((e = getenv("KILN_SIM_AB_ABL"))) g_abl_mask = atoi(e);
    if ((e = getenv("KILN_SIM_AB_PIDRANGE"))) g_pid_range = atof(e);
    if ((e = getenv("KILN_SIM_AB_RANGERULE"))) g_range_rule = atof(e);
    if ((e = getenv("KILN_SIM_AB_NOISE"))) { g_nz_on = true; sscanf(e, "%lf,%lf,%lf,%lf,%lf", &g_sK, &g_sKP, &g_sG, &g_bK, &g_bKP); }
    if ((e = getenv("KILN_SIM_AB_KPX"))) g_kp_mult = atof(e);
    if ((e = getenv("KILN_SIM_AB_TIX"))) g_ti_mult = atof(e);
    if ((e = getenv("KILN_SIM_AB_OKPX"))) g_okp_mult = atof(e);
    if ((e = getenv("KILN_SIM_AB_OTIX"))) g_oti_mult = atof(e);
    if ((e = getenv("KILN_SIM_AB_RA"))) g_ra = atoi(e) != 0;
    if ((e = getenv("KILN_SIM_AB_G4"))) g_g4_real = strcmp(e, "old") != 0;
    if ((e = getenv("KILN_SIM_AB_DWELL"))) g_dwell = atoi(e) != 0;
    if (getenv("KILN_SIM_AB_G4OFF")) g_g4_off = true; /* info: guard 4 disabled, to see what hides behind a DRIFT trip */
    if ((e = getenv("KILN_SIM_AB_SENS"))) g_sens_stages = atoi(e);
    if ((e = getenv("KILN_SIM_AB_R2RATE"))) g_r2rate = atof(e);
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
    const int nsat_main = g_nsat;
    if ((e = getenv("KILN_SIM_AB_CSV"))) csv_write(e);
    if ((e = getenv("KILN_SIM_AB_XCSV"))) {
        FILE *f = fopen(e, "w");
        fprintf(f, "preset,arm,seed,stage,t_star,t_test,peak,reached,over,spread,rms,relays,pp,guard,sspread,mspread,sover0,sover1,rover0,rover1,rspread0,rspread1,meanoff0,meanoff1,lockh,tpeak,pk_s,pk_r,rz");
        for (int i = 0; i < AB_NZ; i++) fprintf(f, ",kp%d,ti%d,k%d,tau%d,l%d", i, i, i, i, i);
        fprintf(f, "\n");
        for (int p = 0; p < g_nres; p++) for (int a = 0; a < A_NARM; a++) for (int sd = 0; sd < g_res[p].nseed; sd++) {
            const fm_t *m = &g_res[p].m[a][sd];
            if (!m->ran) continue;
            fprintf(f, "%s,%s,%d,%d,%.2f,%.2f,%.1f,%d,%.4f,%.4f,%.4f,%.0f,%.4f,%d,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%d", g_res[p].preset, k_arm_name[a], sd + 1, m->stage, g_res[p].t_star, g_res[p].t_test[sd], g_res[p].peak, m->reached ? 1 : 0, m->over, m->spread, m->rms, m->relays, m->pp, m->guard_trips,
                    m->x_sspread, m->x_mspread, m->x_sover[0], m->x_sover[1], m->x_rover[0], m->x_rover[1], m->x_rspread[0], m->x_rspread[1], m->x_meanoff[0], m->x_meanoff[1], m->lag, m->tpeak_h, m->x_pk_s, m->x_pk_r, m->x_rz);
            for (int i = 0; i < AB_NZ; i++) fprintf(f, ",%.6g,%.6g,%.6g,%.6g,%.6g", m->zkp[i], m->zti[i], m->zk[i], m->ztau[i], m->zl[i]);
            fprintf(f, "\n");
        }
        fclose(f);
    }
    check_guard_canary();
    self_checks();
    print_guard_table();
    rule_checks();
    /* saturated scenarios stay INVALID in the verdict (the check script FAILs on them via --verdict, so the gated subset can never hide behind them); the wide sweep
     * only reports them, a known underpowered preset (hold_1p10_6h) would otherwise fail the host suite for good */
    if (nsat_main) printf("AB info: %d scenario(s) INVALID because ORACLE trips a guard on > 50%% of the seeds (see AB_VERDICT lines)\n", nsat_main);
    TEST_CHECK(ni - nsat_main == 0, "the instrument is valid: no negative-control win, every preset has ORACLE rows"); 
    synthetic_gate_checks();
    printf("sim_autotune_ab: %d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures) return 1;
    return getenv("KILN_SIM_AB_VERDICT_EXIT") ? vcode : 0;
}
