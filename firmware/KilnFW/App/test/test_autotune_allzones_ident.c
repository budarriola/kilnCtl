// S2a (docs/AUTOTUNE_ALL_ZONES.md sec 7.2): the all-zones identification functions of
// drivers/control/autotune_allzones_ident.c scored against the S1 ground truth on scripted sim_kiln runs.
//
// The script (one run = one preset, one seed): rest, a duty step (tangent L), a PI-driven ramp to the checkpoint T_cp,
// the checkpoint hold (stop here only if the MEASURED hold is already at or over 0.85), then "find it while climbing" (owner
// 2026-12-14): the ramp continues toward the nominal T_test and the first zone a headroom detector calls out of power ends the climb;
// the mean reading there is T_test, and the truth is re-derived at it. Then the dwell, then the relay on the mean of the zones,
// centred on the measured hold. KILN_SIM_DETECT=i|ii|iii picks the detector, KILN_SIM_ONLY=<substring> filters presets, KILN_SIM_REPORT=1
// skips the gates, KILN_SIM_NOCAP=1 removes the hold-curve cap on the climb, KILN_SIM_GEN=1 prints k_miss table entries. The PI is a harness stand-in for the bring-up controller (its gains come from the exact linearisation: it is not
// under test). Every measurement is the plant reading plus 0.3 C Gaussian noise, quantised to the MAX31856 code; the
// supply random walk (+-2%) moves delivered power. Duty fed to identification is DELIVERED duty (commanded x supply).
//
// Gates (plan 7.2, S2a rows): K_i 5%, w_i 3%, k' 10% (checkpoint and dwell entry), predicted u_hold(T_test) 10%, Tu_c 10%,
// Ku_c 10% against the noise-free sim relay with the same d and h, L_i max(30 s, 25%). A case that cannot meet a gate is
// listed in k_miss[] with its numbers (never loosened); the suite then requires it to STILL miss, so a fix shows up.
// Default run: every size point and big preset, both supply cases, 5 seeds (about 30 s). KILN_SIM_QUICK: a subset. KILN_SIM_TABLE prints
// the per-preset table (value mean, min..max over seeds).
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/control/autotune_allzones_ident.h"
#include "sim_kiln_presets.h"
#include "sim_plant.h"

#define PI_D 3.14159265358979323846
#define DT_S 10.0
#define MAXN 20000
#define NZ_MAX 3
#define N_SEEDS 5
#define SIGMA_C 0.3
#define RAMP_CPH 150.0
#define REST_N 40
#define HR_TOL_C 20.0 /* a chosen T_test within this of the true highest T with hold <= 0.85 counts as found */
#define WIN_S 900.0 /* the plan's 10-15 min k' window */

/* CT model (firmware has per-channel CT amps only; no supply estimate exists). One CT per zone reads the element current
 * while the zone is on: I = g (1 + adc_drift) I0 sqrt(supply) / Ct(T) + offset + noise, quantised. g is a fixed gain error.
 * The reference I_ref is latched from the same CT over the first on-readings of the CHECKPOINT HOLD (not cold, so the cold
 * element resistance does not enter the reference); before that the factor is 1. Ct(T) is the element resistance factor:
 * ASSUMPTION Kanthal A1 resistivity factor 1.00 at 20 C rising linearly to 1.05 at 1300 C (datasheet: about 1.03-1.04 at
 * 1000 C; linear is a simplification), taken at the zone reading. R(T) is in the PLANT too (round 4): the plant is delivered
 * V^2/R(T), i.e. duty / Ct(T), so the truth hold duties are COMMANDED duties (plant duty x Ct). The CT sees I = V/R(T): a rising R(T)
 * reads as a falling supply; (I/I_ref)^2 differs from the true power ratio by Ct_ref/Ct (about 1% from T_cp to T_test). adc_drift: the RP2040 ADC reference is the unregulated 3.3 V rail
 * (SaftyFW/docs/CURRENT_SENSE.md sec 0): ASSUMPTION a random walk of 0.3% per sqrt(h), clamped to +-1%. Noise and LSB are the
 * measured ones (sec 4: 3.8 mA idle noise, ~24 mA/count). The supply factor is (I / I_ref)^2 on a 3 min filter; no CT
 * (CT_NONE) means factor 1. */
#define CT_I0_A 12.0
#define CT_GAIN_ERR 0.03
#define CT_OFFSET_A 0.05
#define CT_NOISE_A 0.0038
#define CT_LSB_A 0.024
#define CT_LATCH_N 12  /* on-readings averaged into I_ref at the start of the checkpoint hold */
#define CT_FILT_N 18   /* one-pole filter length in on-readings (3 min at 10 s) */
#ifndef CT_R_RISE_1300
#define CT_R_RISE_1300 0.05
#endif
#define CT_ADC_DRIFT_PER_SQRTH 0.003
#define CT_ADC_DRIFT_MAX 0.01
#define FAC_TRACK_BOUND 0.047 /* 1.2 x the measured worst 0.0387 under a 5% walk (supply, ADC drift, 3 min filter lag, R(T) in plant AND CT) */
typedef enum { CT_MODEL = 0, CT_NONE = 1 } ct_mode_t;
/* Element resistance factor R(T)/R(20 C): ONE function for the CT reading AND the plant's delivered power (P = V^2 / R(T), so the
 * plant sees duty / Ct(T)); the truth hold duties below are the COMMANDED duty that holds a temperature (plant duty x Ct). */
static double ct_of_t(double t)
{
    double ct = 1.0 + CT_R_RISE_1300 * (t - 20.0) / 1280.0;
    return ct < 1.0 ? 1.0 : ct;
}

/* ---------- rng ---------- */
typedef struct { uint32_t s; } rng_t;
static double rng_u(rng_t *r)
{
    r->s ^= r->s << 13, r->s ^= r->s >> 17, r->s ^= r->s << 5;
    return ((double)r->s + 0.5) / 4294967296.0;
}
static double rng_n(rng_t *r) { double a = rng_u(r), b = rng_u(r); return sqrt(-2.0 * log(a)) * cos(2.0 * PI_D * b); }

/* ---------- the scripted environment ---------- */
typedef struct {
    double T[NZ_MAX][MAXN]; /* measured reading */
    double U[NZ_MAX][MAXN]; /* delivered duty (identification input) */
    double C[NZ_MAX][MAXN]; /* commanded duty */
    int n;
} trace_t;

typedef struct {
    sim_kiln_cfg_t cfg;
    sim_kiln_state_t st;
    int nz;
    rng_t rng;
    bool noisy;
    trace_t *tr;
    double integ[NZ_MAX];
    bool overflow;
    ct_mode_t ct;
    double fac_err_max, adc_drift;
    bool ct_armed; /* set by the harness at the start of the checkpoint hold: the CT reference latches from here */
    double ct_gain[NZ_MAX], ct_ref[NZ_MAX], ct_acc[NZ_MAX], ct_ema[NZ_MAX], fac[NZ_MAX];
    int ct_n[NZ_MAX], ct_gap[NZ_MAX];
    double ct_ctlat[NZ_MAX]; /* element resistance factor at the latch: the level the CT reference stands for */
    double ct_macc[NZ_MAX], ct_mlat[NZ_MAX]; /* supply averaged over the latch window: the level the CT reference stands for */
} env_t;

static double ct_read(env_t *e, int i)
{
    double v = sqrt((e->cfg.supply_walk_amp > 0.0f) ? (double)e->st.supply_mult : 1.0);
    double t = (double)sim_kiln_reading_c(&e->st, &e->cfg, i);
    double ct = ct_of_t(t);
    double a = e->ct_gain[i] * (1.0 + e->adc_drift) * CT_I0_A * v / ct + CT_OFFSET_A + CT_NOISE_A * rng_n(&e->rng);
    return floor(a / CT_LSB_A + 0.5) * CT_LSB_A;
}

/* one CT reading for zone i after a tick with commanded duty c: latches I_ref, then updates the factor */
static void ct_update(env_t *e, int i, double c)
{
    if (e->ct == CT_NONE || !e->ct_armed) { e->fac[i] = 1.0; return; }
    if (c < 0.02) { e->ct_gap[i]++; return; } /* element off: no current to read, hold the last factor */
    double a = ct_read(e, i);
    if (e->ct_n[i] < CT_LATCH_N) {
        e->ct_gap[i] = 0;
        e->ct_acc[i] += a;
        e->ct_macc[i] += (e->cfg.supply_walk_amp > 0.0f) ? (double)e->st.supply_mult : 1.0;
        if (++e->ct_n[i] == CT_LATCH_N) e->ct_ref[i] = e->ct_acc[i] / CT_LATCH_N, e->ct_ema[i] = e->ct_ref[i], e->ct_mlat[i] = e->ct_macc[i] / CT_LATCH_N, e->ct_ctlat[i] = ct_of_t((double)sim_kiln_reading_c(&e->st, &e->cfg, i));
        return; /* factor 1 until the reference is latched */
    }
    if (e->ct_gap[i] > CT_FILT_N) e->ct_ema[i] = a; /* back on after a long off period: the filter state is stale, restart it */
    e->ct_gap[i] = 0;
    e->ct_ema[i] += (a - e->ct_ema[i]) / CT_FILT_N;
    double r = e->ct_ema[i] / e->ct_ref[i];
    e->fac[i] = r * r;
}

static void env_ct_init(env_t *e, ct_mode_t mode)
{
    e->ct = mode;
    for (int i = 0; i < NZ_MAX; i++) {
        e->fac[i] = 1.0, e->ct_n[i] = 0, e->ct_gap[i] = 0, e->ct_acc[i] = 0.0, e->ct_macc[i] = 0.0, e->ct_mlat[i] = 1.0, e->ct_ctlat[i] = 1.0;
        e->ct_gain[i] = 1.0 + CT_GAIN_ERR * rng_n(&e->rng);
    }
}

static double env_fac(const env_t *e)
{
    double s = 0.0;
    for (int i = 0; i < e->nz; i++) s += e->fac[i];
    return s / e->nz;
}

static void env_tick(env_t *e, const double *cmd)
{
    if (e->tr->n >= MAXN) { e->overflow = true; return; }
    float duty[NZ_MAX];
    int k = e->tr->n;
    double cc[NZ_MAX];
    for (int i = 0; i < e->nz; i++) {
        double c = cmd[i] < 0.0 ? 0.0 : (cmd[i] > 1.0 ? 1.0 : cmd[i]);
        duty[i] = (float)(c / ct_of_t((double)sim_kiln_reading_c(&e->st, &e->cfg, i))); /* R(T) rises: the plant is delivered V^2/R(T) */
        cc[i] = c;
        e->tr->C[i][k] = c;
    }
    sim_kiln_step(&e->st, &e->cfg, duty, (float)DT_S);
    if (e->ct == CT_MODEL) {
        e->adc_drift += CT_ADC_DRIFT_PER_SQRTH * sqrt(DT_S / 3600.0) * rng_n(&e->rng);
        if (e->adc_drift > CT_ADC_DRIFT_MAX) e->adc_drift = CT_ADC_DRIFT_MAX;
        if (e->adc_drift < -CT_ADC_DRIFT_MAX) e->adc_drift = -CT_ADC_DRIFT_MAX;
    }
    for (int i = 0; i < e->nz; i++) {
        ct_update(e, i, cc[i]); /* the CT reads the tick that was just delivered */
        e->tr->U[i][k] = aaz_delivered_duty(cc[i], e->fac[i]);
    }
    for (int i = 0; i < e->nz; i++) {
        double r = (double)sim_kiln_reading_c(&e->st, &e->cfg, i);
        if (e->noisy) r = (double)sim_max31856_quantize_tc((float)(r + SIGMA_C * rng_n(&e->rng)));
        e->tr->T[i][k] = r;
    }
    e->tr->n++;
    if (e->ct == CT_MODEL && e->cfg.supply_walk_amp > 0.0f)
        for (int i = 0; i < e->nz; i++)
            if (e->ct_n[i] >= CT_LATCH_N && e->tr->C[i][e->tr->n - 1] >= 0.02) { /* tracking relative to the latched level */
                /* the CT-derived factor against the TRUE delivered-power ratio to the latch: supply level and element resistance both move it */
                double pr = ((double)e->st.supply_mult / e->ct_mlat[i]) * (e->ct_ctlat[i] / ct_of_t((double)sim_kiln_reading_c(&e->st, &e->cfg, i)));
                double er = fabs(e->fac[i] / pr - 1.0);
                if (er > e->fac_err_max) e->fac_err_max = er;
            }
}

static double mean_reading(const env_t *e)
{
    double s = 0.0;
    for (int i = 0; i < e->nz; i++) s += e->tr->T[i][e->tr->n - 1];
    return s / e->nz;
}

typedef struct { double kc, ti; double w[NZ_MAX]; } pi_t;
static void pi_tick(env_t *e, const pi_t *p, double sp)
{
    double cmd[NZ_MAX];
    int k = e->tr->n - 1;
    for (int i = 0; i < e->nz; i++) {
        double err = sp - e->tr->T[i][k];
        double u = p->w[i] * p->kc * (err + e->integ[i]);
        double uc = u < 0.0 ? 0.0 : (u > 1.0 ? 1.0 : u);
        if (u == uc || (u > 1.0 && err < 0.0) || (u < 0.0 && err > 0.0)) e->integ[i] += err * DT_S / p->ti;
        cmd[i] = uc;
    }
    env_tick(e, cmd);
}

/* ---------- truth ---------- */
typedef struct {
    int nz;
    double t_amb, t_test, t_cp, t_nom, t_star, u_hold_max, u_cp_max;
    double u_hold[NZ_MAX], u_cp_true[NZ_MAX], w[NZ_MAX], k_sec[NZ_MAX];
    bool reachable; /* every hold duty <= 1 */
    sim_kiln_linearisation_t lin;
    double ku_c, tu_c;
    double transport[NZ_MAX]; /* sensor delay + lag + tip tau */
} truth_t;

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

/* duties holding every reading at t_hold (Newton on the steady state) */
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

/* The truth at a given test temperature (hold duties, weights, secant gains, linearisation). T_test is a run RESULT now (owner
 * 2026-12-14: found while climbing), so the truth is re-derived at the temperature the run chose. */
static bool truth_set_test(const sim_kiln_cfg_t *cfg, truth_t *t, double t_test)
{
    t->t_test = t_test;
    double u[3];
    const double ct = ct_of_t(t->t_test);
    if (!solve_hold(cfg, t->nz, t->t_test, u)) for (int i = 0; i < 3; i++) u[i] = 1.5; /* T_test cannot be held: sentinel, unreachable */
    else for (int i = 0; i < t->nz; i++) u[i] *= ct; /* plant duty -> the commanded duty that delivers it through R(T) */
    double sum = 0.0;
    t->reachable = true;
    t->u_hold_max = 0.0;
    for (int i = 0; i < t->nz; i++) { t->u_hold[i] = u[i]; sum += u[i]; if (u[i] > 1.0) t->reachable = false; if (u[i] > t->u_hold_max) t->u_hold_max = u[i]; }
    float hold[3], wt[3];
    for (int i = 0; i < t->nz; i++) {
        t->w[i] = t->u_hold[i] / (sum / t->nz);
        t->k_sec[i] = (t->t_test - t->t_amb) / t->u_hold[i];
        hold[i] = (float)fmin(t->u_hold[i] / ct, 0.99), wt[i] = (float)t->w[i]; /* linearise at the clamp when the hold is unreachable */
        const sim_plant_cfg_t *p = &cfg->zone[i].plant;
        t->transport[i] = (double)p->sensor_delay_s + (double)p->sensor_lag_tau_s + (double)p->sensor_tau_s;
    }
    if (!sim_kiln_linearise_weighted(cfg, NULL, hold, wt, &t->lin)) return false;
    t->ku_c = (double)t->lin.ku_k_common / (double)t->lin.k_common * ct; /* per COMMANDED duty: the gain is 1/Ct smaller */
    t->tu_c = (double)t->lin.tu_common_s;
    return isfinite(t->ku_c) && isfinite(t->tu_c);
}

/* the largest hold duty over the zones at temperature t (a sentinel above 1 when the kiln cannot hold it) */
static double hold_max_at(const sim_kiln_cfg_t *cfg, int nz, double t)
{
    double u[3], m = 0.0;
    if (!solve_hold(cfg, nz, t, u)) return 9.0;
    for (int i = 0; i < nz; i++) if (u[i] > m) m = u[i];
    return m * ct_of_t(t);
}

static bool truth_build(const sim_kiln_cfg_t *cfg, truth_t *t)
{
    memset(t, 0, sizeof(*t));
    t->nz = cfg->zone_count;
    t->t_amb = cfg->zone[0].plant.ambient_c;
    t->t_nom = SIM_KILN_BIG_T_TEST_C;
    t->t_cp = t->t_amb + 0.75 * (t->t_nom - t->t_amb);
    if (!solve_hold(cfg, t->nz, t->t_cp, t->u_cp_true)) return false;
    for (int i = 0; i < t->nz; i++) t->u_cp_true[i] *= ct_of_t(t->t_cp);
    for (int i = 0; i < t->nz; i++) if (t->u_cp_true[i] > t->u_cp_max) t->u_cp_max = t->u_cp_true[i];
    /* t_star: the highest temperature in [T_cp, nominal] where every hold duty is at or under 0.85 (the owner's headroom); T_cp itself when
     * even the checkpoint is over */
    if (hold_max_at(cfg, t->nz, t->t_nom) <= AAZ_HEADROOM_DUTY) t->t_star = t->t_nom;
    else if (hold_max_at(cfg, t->nz, t->t_cp) > AAZ_HEADROOM_DUTY) t->t_star = t->t_cp;
    else {
        double lo = t->t_cp, hi = t->t_nom;
        for (int it = 0; it < 30; it++) { double mid = 0.5 * (lo + hi); if (hold_max_at(cfg, t->nz, mid) <= AAZ_HEADROOM_DUTY) lo = mid; else hi = mid; }
        t->t_star = lo;
    }
    return truth_set_test(cfg, t, t->t_nom);
}

/* ---------- one scripted run ---------- */
typedef struct {
    bool ran, reached_cp, reached_test, relay_ran, cp_stop, truncated;
    bool soaked_all;
    int dwell_min;
    double sigma;
    /* worst over zones of each relative error (NAN = not measured) */
    double k_err, w_err, kp_cp_err, kp_dw_err, upred_err, k_err_60, k_err_60_prior;
    double upred_lit_err, kp_lit_err, tu_err, tu_raw_err, ku_exact_err, ku_err, ku_df_bias, l_err_own, l_err_common, l_rel_err_own;
    double l_tan_err_own, l_tan_err_transport, l_tan_abs;
    double hi_over_lo, relay_a, relay_d;
    double k_err_cmd; /* same dwell fit on commanded duty: shows what the normalisation buys */
    bool false_stop, deferred_stop, refit_refused, fit_failed, centre_ok, test_stop;
    double kcold_err, tau_floor_s, k_sgn, tu_sp_err, ku_sp_err, ku_raw_err;
    bool cp_nopred, cp_conv, relay_skipped, plan_unconverged;
    double l_tan_sgn, ramp_cph, fac_err;
    int l_tan_n, kp_cp_state; /* 1 measured, 3 ramp saturated or no duty rise over the hold curve (flagged), 4 no hold curve in some zone (flagged); 0 only when no zone reached it */
    /* M2 */
    bool m2_ran, m2_settled;
    double m2_k_err, m2_spread_c;
    /* headroom detector (owner 2026-12-14, find it while climbing) */
    bool hr_fired, hr_nok; /* the detector ended the climb; some zone had no usable k' (degraded to the saturation test) */
    double t_chosen, t_err, u_true_max, climb_min, hr_metric, kp_anch_err;
    /* S4 (sim_autotune_ab.c): the RAW estimates the run produced, so a gain rule can be built from them. Not read by the S2a gates. */
    struct est_s {
        bool dwell_ok, relay_ok, mc_ok, mc_fallback, m2_ok;
        double t_amb, t_cp, t_test, tau_floor_s;
        double k_i[NZ_MAX], w_i[NZ_MAX], u_inf[NZ_MAX], u_cp[NZ_MAX];
        double kp_cp[NZ_MAX], kp_dw[NZ_MAX], kp_ramp[NZ_MAX], tan_l[NZ_MAX]; /* 0 = not measured */
        double k_inc[NZ_MAX];                /* incremental gain used for the per-zone FOPDT (two-point loss model, else the secant K) */
        aaz_fopdt_t mc;                      /* common-mode FOPDT matched at the relay's measured point */
        double mc_tu, mc_ku;                 /* aaz_ultimate_point(&mc): the MATCHED Tu and Ku (what S4 uses) */
        double df_ku, df_tu;                 /* the relay's own 4d/(pi a) and oscillation period (NOT used for gains) */
        bool zf_ok[NZ_MAX];
        aaz_fopdt_t zf[NZ_MAX];              /* per-zone FOPDT matched at the relay's per-zone point */
        double zf_tu[NZ_MAX], zf_ku[NZ_MAX];
        aaz_fopdt_t m2f[NZ_MAX];             /* M2 per-zone step fits (K per delivered duty) */
        double m2_u[NZ_MAX];
    } est;
} res_t;

static double rel(double a, double b) { return fabs(a - b) / fabs(b); }
static void worst(double *w, double v) { if (!isfinite(*w) || v > *w) *w = v; }

typedef struct { double supply_amp; bool do_relay, do_m2, with_cmd_eval; ct_mode_t ct; } opt_t;

static void nan_res(res_t *r)
{
    memset(r, 0, sizeof(*r));
    double *f[] = {&r->k_err, &r->w_err, &r->kp_cp_err, &r->kp_dw_err, &r->upred_err, &r->k_err_60, &r->k_err_60_prior,
                   &r->upred_lit_err, &r->kp_lit_err, &r->tu_err, &r->tu_raw_err, &r->ku_exact_err, &r->ku_err, &r->ku_df_bias, &r->l_err_own, &r->l_err_common, &r->l_rel_err_own,
                   &r->l_tan_err_own, &r->l_tan_err_transport, &r->l_tan_abs, &r->hi_over_lo, &r->relay_a, &r->relay_d,
                   &r->k_err_cmd, &r->m2_k_err, &r->m2_spread_c, &r->l_tan_sgn, &r->ramp_cph, &r->fac_err, &r->kcold_err, &r->k_sgn, &r->tu_sp_err, &r->ku_sp_err, &r->ku_raw_err, &r->t_chosen, &r->t_err, &r->u_true_max, &r->climb_min, &r->kp_anch_err};
    for (size_t i = 0; i < sizeof(f) / sizeof(f[0]); i++) *f[i] = NAN;
}

/* settled band: every zone within 1.5 C of sp for 5 consecutive minutes; waits at most max_wait samples. Returns the
 * index where the band run started, or -1. */
static int wait_band(env_t *e, const pi_t *p, double sp, int max_wait)
{
    int run = 0;
    for (int k = 0; k < max_wait && !e->overflow; k++) {
        pi_tick(e, p, sp);
        bool in = true;
        for (int i = 0; i < e->nz; i++) if (fabs(e->tr->T[i][e->tr->n - 1] - sp) > 1.5) in = false;
        run = in ? run + 1 : 0;
        if (run >= 30) return e->tr->n - 30;
    }
    return -1;
}

/* The ramp (decision 9): rate = min(rate0 x duty backoff, 0.8 x k'_ramp x (0.9 - u_hold(T))). u_hold(T) comes from the
 * anchored hold curve once the checkpoint produced one, recomputed every tick; k'_ramp is the one measured on ramp 1.
 * Before there is a curve (ramp 1) and always as a second guard: when the PI's mean duty over 5 min is above 0.85 the rate
 * drops by 15% (floor 25% of rate0). The cap never goes under 20% of rate0 (a kiln whose hold exceeds 0.9 still arrives).
 * With rp->det set the climb ends early when the headroom detector reports a zone out of power (rp->fired, fired_t = the fired zone's reading). */
typedef struct {
    double rate0, scale, rate, kramp;
    const aaz_loss_t *curve;
    const bool *has;
    /* headroom detector: evaluated every tick once 2 windows of the climb exist */
    const aaz_hr_cfg_t *det;
    const double *kp_zone;
    int det_win, det_start_n;
    bool fired, kp_missing;
    double fired_t, fired_metric;
} ramp_t;
#define RAMP_LOCK_C 25.0
/* The climb detector (S2c, owner 2026-12-14): the online two-node grey-box detector (b') of the production module, one aaz_gb_zone_t per zone fed
 * from the trace (a catch-up before every judgement: the firmware feeds each control sample). A zone with no usable fit falls back to the
 * detector (i) (rp->det) for that zone. KILN_SIM_DETECT=i|ii|iii selects the old detectors for comparison only. */
static aaz_gb_zone_t g_gbz[NZ_MAX];
static int g_gb_fed, g_gb_last_fit;
static bool g_gb_on, g_det_b = true;
static unsigned g_gb_nofit_mask; /* test knob: bit i set = zone i never collects bins (no fit: the (i) fallback must carry it) */
static long g_gb_n_fits, g_gb_n_fails, g_gb_n_fallback, g_gb_n_judged, g_gb_n_nan_ttest;
static double g_gb_lastfin[NZ_MAX]; /* the last FINITE reading fed per zone: a climb that ends on a NaN sample ends THERE (T_test is never NaN, L6) */
static int g_gb_nan_call = -1;      /* test knob: poison zone 0's newest sample on the Nth gb_feed call of a run (-1: never) */
static int g_gb_feed_calls;
static double g_gb_nan_prev = NAN;  /* the last finite reading of zone 0 before the poisoned sample */
static const char *g_ctx_ct = "", *g_ctx_name = "";
static unsigned g_ctx_seed;
static void gb_feed(const env_t *e)
{
    g_gb_feed_calls++;
    for (; g_gb_fed < e->tr->n; g_gb_fed++)
        for (int i = 0; i < e->nz; i++) {
            double t = e->tr->T[i][g_gb_fed];
            if (i == 0 && g_gb_nan_call >= 0 && g_gb_feed_calls == g_gb_nan_call && g_gb_fed == e->tr->n - 1) g_gb_nan_prev = g_gb_lastfin[0], t = NAN;
            if (isfinite(t)) g_gb_lastfin[i] = t;
            aaz_gb_tick(&g_gbz[i], t, e->tr->C[i][g_gb_fed]); /* COMMANDED duty */
        }
}
static void gb_log_fit(int zone, bool ok)
{
    if (!getenv("KILN_SIM_GBFIT")) return;
    const aaz_gb_zone_t *z = &g_gbz[zone];
    printf("GBFIT %s %s %u zone %d ok %d tau %.0f a1 %.6f a2 %.6f a3 %.4f a4 %.6f kcold %.5f a3k %.4f bins %d\n", g_ctx_ct, g_ctx_name, g_ctx_seed, zone, ok, ok ? z->fit.tau_s : 0.0,
           ok ? z->fit.a[0] : 0.0, ok ? z->fit.a[1] : 0.0, ok ? z->fit.a[2] : 0.0, ok ? z->fit.a[3] : 0.0, z->kprime_cold, ok ? z->fit.a[2] * z->kprime_cold : 0.0, z->nbins);
}
static void gb_setup(const env_t *e, int nz, double t_amb, double t_cp, int win, const double *kc_zone)
{
    for (int i = 0; i < nz; i++) {
        /* a failed init leaves an unusable zone: it has no model and the (i) fallback carries it (counted, gated to zero) */
        (void)aaz_gb_init(&g_gbz[i], DT_S, AAZ_GB_BIN_N, win, t_amb, ((g_gb_nofit_mask >> i) & 1u) ? 1e9 : t_amb + AAZ_GB_START_FRAC * (t_cp - t_amb), AAZ_GB_TAU_CAP_FRAC, kc_zone[i]);
        g_gb_lastfin[i] = NAN;
    }
    g_gb_fed = 0, g_gb_feed_calls = 0;
    gb_feed(e);
    for (int i = 0; i < nz; i++) {
        bool ok = aaz_gb_refit(&g_gbz[i]);
        gb_log_fit(i, ok);
        if (getenv("KILN_SIM_GBDBG")) printf("GB zone %d ticks %ld bins %d overflow %d started %d bad %d fit %d tau %.0f\n", i, g_gbz[i].ticks, g_gbz[i].nbins, g_gbz[i].decim, g_gbz[i].started, g_gbz[i].bad, ok, g_gbz[i].fit.tau_s);
    }
    g_gb_last_fit = e->tr->n;
}
static void ramp_to(env_t *e, const pi_t *p, double *sp, double target, ramp_t *rp)
{
    int cnt = 0;
    double acc = 0.0;
    if (rp->rate <= 0.0) rp->rate = rp->rate0 * rp->scale;
    while (*sp < target && !e->overflow) {
        /* the engine's 25 C ramp lock (plan sec 3, applied unchanged): the setpoint waits while any zone lags it by more than the lock */
        bool locked = false;
        for (int i = 0; i < e->nz; i++) if (*sp - e->tr->T[i][e->tr->n - 1] > RAMP_LOCK_C) locked = true;
        if (!locked) *sp += rp->rate * DT_S;
        if (*sp > target) *sp = target;
        pi_tick(e, p, *sp);
        for (int i = 0; i < e->nz; i++) acc += e->tr->C[i][e->tr->n - 1] / e->nz;
        if (++cnt == 30) {
            /* the duty backoff acts on the whole climb: the rate is NOT constant over the stretch the hold curve is fitted on */
            if (acc / cnt > AAZ_HEADROOM_DUTY && rp->scale > 0.25) rp->scale *= 0.85;
            cnt = 0, acc = 0.0;
        }
        rp->rate = rp->rate0 * rp->scale;
        if (rp->curve && rp->kramp > 0.0) {
            double tm = 0.0, uh = 0.0;
            for (int i = 0; i < e->nz; i++) tm += e->tr->T[i][e->tr->n - 1] / e->nz;
            for (int i = 0; i < e->nz; i++) if (rp->has[i]) { double u = aaz_loss_u(&rp->curve[i], tm); if (u > uh) uh = u; }
            double cap = 0.8 * rp->kramp * (0.9 - uh);
            if (cap < 0.2 * rp->rate0) cap = 0.2 * rp->rate0;
            if (cap < rp->rate) rp->rate = cap;
        }
        if (rp->det && g_gb_on && e->tr->n - rp->det_start_n >= 2 * rp->det_win) {
            gb_feed(e);
            const int n = e->tr->n, w = rp->det_win;
            if (n - g_gb_last_fit >= 60) { /* the 10 min refit cadence */
                for (int i = 0; i < e->nz; i++) { bool ok = aaz_gb_refit(&g_gbz[i]); ok ? g_gb_n_fits++ : g_gb_n_fails++; gb_log_fit(i, ok); }
                g_gb_last_fit = n;
            }
            for (int i = 0; i < e->nz && !rp->fired; i++) {
                double m;
                bool gone;
                g_gb_n_judged++;
                if (aaz_gb_metric(&g_gbz[i], &m)) gone = !(m < rp->det->hold_duty); /* NaN fires: fail closed */
                else { /* no model for this zone: the detector (i) carries it */
                    double kp = rp->kp_zone ? rp->kp_zone[i] : 0.0;
                    g_gb_n_fallback++;
                    if (rp->det->kind == AAZ_HR_HOLD_EST && !(kp > 0.0)) rp->kp_missing = true;
                    gone = aaz_headroom_gone(rp->det, e->tr->T[i] + n - w, e->tr->U[i] + n - w, e->tr->C[i] + n - w, w, DT_S, kp, rp->rate, &m);
                }
                if (gone) rp->fired = true, rp->fired_t = g_gb_lastfin[i], rp->fired_metric = m; /* the FIRED zone's last FINITE reading, not the mean */
            }
            if (rp->fired) return;
        } else if (rp->det && e->tr->n - rp->det_start_n >= 2 * rp->det_win) {
            int n = e->tr->n, w = rp->det_win;
            for (int i = 0; i < e->nz && !rp->fired; i++) {
                double kp = rp->kp_zone ? rp->kp_zone[i] : 0.0, m;
                if (rp->det->kind == AAZ_HR_HOLD_EST && !(kp > 0.0)) rp->kp_missing = true;
                if (aaz_headroom_gone(rp->det, e->tr->T[i] + n - w, e->tr->U[i] + n - w, e->tr->C[i] + n - w, w, DT_S, kp, rp->rate, &m))
                    rp->fired = true, rp->fired_t = e->tr->T[i][n - 1], rp->fired_metric = m; /* the FIRED zone's reading, not the mean */
                if (rp->fired && getenv("KILN_SIM_DBG")) {
                    double mu = 0, mc = 0;
                    for (int k = n - w; k < n; k++) mu += e->tr->U[i][k], mc += e->tr->C[i][k];
                    printf("DBG fire zone %d t+%d min T %.1f r %.5f C/s mean U %.3f mean C %.3f kp %.5f metric %.3f rate_cmd %.5f\n", i, (n - rp->det_start_n) / 6, e->tr->T[i][n - 1],
                           aaz_ls_slope(e->tr->T[i] + n - w, w, DT_S), mu / w, mc / w, kp, m, rp->rate);
                }
            }
            if (rp->fired) return;
        }
    }
}

static double win_mean(const double *y, int end, int win)
{
    double m = 0.0;
    for (int k = end - win; k < end; k++) m += y[k];
    return m / win;
}

/* the relay on the mean: returns false when the loop could not be completed */
typedef struct { sim_kiln_state_t st; rng_t rng; bool hi; int start; double d; } relay_snap_t;

static bool run_relay(env_t *e, const aaz_dwell_t *dw, const truth_t *tr, double h, res_t *res, relay_snap_t *snap_out,
                      double *w_est_out, double *u_hi_out, double *u_lo_out)
{
    double w[NZ_MAX];
    for (int i = 0; i < e->nz; i++) w[i] = dw->w_i[i];
    double u_c_cmd = dw->u_mean / env_fac(e); /* commanded duty that delivers the measured hold: the CT factor, not the sim's */
    aaz_relay_levels_t lv;
    double d_want = AAZ_RELAY_MIN_D;
    if (!aaz_relay_levels(u_c_cmd, w, e->nz, d_want, &lv)) return false;
    res->relay_skipped = lv.skip;
    if (lv.skip) return false;
    bool hi = true;
    int start = e->tr->n, edges = 0, tries = 0, limit = e->tr->n + 3000;
    relay_snap_t snap = {e->st, e->rng, hi, start, lv.d};
    int last_edge = start;
    (void)last_edge;
    while (e->tr->n < limit && !e->overflow) {
        double cmd[NZ_MAX];
        double mean = mean_reading(e);
        bool was_hi = hi;
        if (hi && mean > tr->t_test + h) hi = false;
        else if (!hi && mean < tr->t_test - h) hi = true;
        if (hi && !was_hi) edges++;
        for (int i = 0; i < e->nz; i++) cmd[i] = hi ? lv.u_hi[i] : lv.u_lo[i];
        env_tick(e, cmd);
        if (edges == 3 && tries < 6) { /* amplitude check after two full cycles */
            double lo = 1e9, hi_t = -1e9;
            for (int k = start + (e->tr->n - start) / 2; k < e->tr->n; k++) {
                double mm = 0.0;
                for (int i = 0; i < e->nz; i++) mm += e->tr->T[i][k];
                mm /= e->nz;
                if (mm < lo) lo = mm;
                if (mm > hi_t) hi_t = mm;
            }
            double a = 0.5 * (hi_t - lo);
            double nd = aaz_relay_next_d(lv.d, a, h, lv.d_max);
            if (nd > lv.d * 1.0001) {
                aaz_relay_levels(u_c_cmd, w, e->nz, nd, &lv);
                tries++, edges = 0, start = e->tr->n;
                snap.st = e->st, snap.rng = e->rng, snap.hi = hi, snap.start = start, snap.d = lv.d;
            } else tries = 99;
        }
        if (edges >= 6) break;
    }
    if (edges < 6) return false;
    *snap_out = snap;
    snap_out->start = start;
    for (int i = 0; i < e->nz; i++) w_est_out[i] = w[i], u_hi_out[i] = lv.u_hi[i], u_lo_out[i] = lv.u_lo[i];
    res->relay_d = lv.d;
    return true;
}

/* fits a relay slice of the trace [start, n) */
static bool fit_relay_slice(const trace_t *tr, int nz, int start, const double *w, aaz_relay_fit_t *out)
{
    int n = tr->n - start;
    double *tm = malloc(sizeof(double) * (size_t)n * 2);
    if (!tm) return false;
    double *uc = tm + n;
    for (int k = 0; k < n; k++) {
        double a = 0.0, b = 0.0;
        for (int i = 0; i < nz; i++) { a += tr->T[i][start + k]; b += tr->U[i][start + k] / w[i]; }
        tm[k] = a / nz, uc[k] = b / nz;
    }
    const double *tz[NZ_MAX], *uz[NZ_MAX];
    for (int i = 0; i < nz; i++) tz[i] = tr->T[i] + start, uz[i] = tr->U[i] + start;
    bool ok = aaz_relay_fit(tm, uc, tz, uz, nz, n, DT_S, out);
    free(tm);
    return ok;
}

static void run_m2(const sim_kiln_cfg_t *cfg0, const truth_t *tr, uint32_t seed, trace_t *trace, res_t *res)
{
    env_t e;
    memset(&e, 0, sizeof(e));
    e.cfg = *cfg0;
    e.cfg.supply_walk_amp = 0.0f;
    e.nz = tr->nz;
    e.noisy = true;
    e.rng.s = seed * 2654435761u + 77u;
    e.tr = trace;
    trace->n = 0;
    sim_kiln_reset(&e.st, &e.cfg);
    env_ct_init(&e, CT_NONE);
    double zero[NZ_MAX] = {0, 0, 0};
    for (int k = 0; k < REST_N; k++) env_tick(&e, zero);
    double t0[NZ_MAX], base[NZ_MAX];
    for (int i = 0; i < e.nz; i++) { base[i] = 0; for (int k = 0; k < REST_N; k++) base[i] += trace->T[i][k]; base[i] /= REST_N; t0[i] = base[i]; }
    const double u_probe = 0.15;
    double c15[NZ_MAX] = {u_probe, u_probe, u_probe};
    const int probe_n = 360; /* 1 h */
    for (int k = 0; k < probe_n; k++) env_tick(&e, c15);
    aaz_fopdt_t pf[NZ_MAX];
    double kp[NZ_MAX], tau_sum = 0.0;
    for (int i = 0; i < e.nz; i++) {
        if (!aaz_step_fit(trace->T[i] + REST_N, probe_n, DT_S, base[i], u_probe, &pf[i])) return;
        kp[i] = pf[i].k, tau_sum += pf[i].tau_s;
    }
    double ub[NZ_MAX];
    aaz_m2_balance_duties(kp, t0, e.nz, tr->t_test, ub);
    /* the balanced step starts from the probe's end state in the sim; the plan's M2 restarts from rest, so rest the plant */
    sim_kiln_reset(&e.st, &e.cfg);
    trace->n = 0;
    for (int k = 0; k < REST_N; k++) env_tick(&e, zero);
    int run_n = (int)ceil(3.0 * (tau_sum / e.nz) / DT_S);
    if (run_n < 360) run_n = 360;
    if (run_n > MAXN - REST_N - 1) run_n = MAXN - REST_N - 1;
    for (int k = 0; k < run_n; k++) env_tick(&e, ub);
    float dtrue[3], rtrue[3];
    double um[NZ_MAX];
    for (int i = 0; i < e.nz; i++) { um[i] = 0; for (int k = REST_N; k < trace->n; k++) um[i] += trace->U[i][k]; um[i] /= (trace->n - REST_N); dtrue[i] = (float)(um[i] / ct_of_t(tr->t_test)); }
    if (!sim_kiln_steady_state(&e.cfg, NULL, dtrue, NULL, rtrue)) return;
    res->ran = true;
    res->m2_ran = true;
    double lo = 1e9, hi = -1e9;
    res->m2_settled = (double)run_n * DT_S >= 3.0 * (double)tr->lin.tau_dom_s;
    for (int i = 0; i < e.nz; i++) {
        aaz_fopdt_t f;
        if (!aaz_step_fit(trace->T[i] + REST_N, run_n, DT_S, base[i], um[i], &f)) { res->m2_ran = false; return; }
        double ktrue = ((double)rtrue[i] - base[i]) / um[i];
        worst(&res->m2_k_err, rel(f.k, ktrue));
        res->est.m2f[i] = f, res->est.m2_u[i] = um[i];
        if (rtrue[i] < lo) lo = rtrue[i];
        if (rtrue[i] > hi) hi = rtrue[i];
    }
    res->m2_spread_c = hi - lo;
    res->est.m2_ok = true;
}

/* the headroom detector under test (KILN_SIM_DETECT=i|ii|iii selects; default = the provisional one, pending coordinator) */
static aaz_hr_cfg_t g_hr = {AAZ_HR_HOLD_EST, AAZ_HEADROOM_DUTY, AAZ_SAT_DUTY, 0.7};
static int g_hr_delay = 0; /* extra samples after the climb starts before the detector may fire */
static int g_hr_win = AAZ_GB_WIN_N; /* detector window in samples (10 min) */
static bool g_nocap;      /* measurement only: no hold-curve cap on ramp 2 */

static void run_scenario(const sim_kiln_cfg_t *cfg0, const truth_t *tr0, uint32_t seed, const opt_t *opt, trace_t *trace, res_t *res)
{
    nan_res(res);
    truth_t tl = *tr0; /* T_test is a run result: the truth is re-derived at the temperature the climb ends on */
    truth_t *tr = &tl;
    env_t e;
    memset(&e, 0, sizeof(e));
    e.cfg = *cfg0;
    e.cfg.supply_walk_amp = (float)opt->supply_amp;
    e.cfg.supply_walk_seed = seed * 40503u + 11u;
    e.nz = tr->nz;
    e.noisy = true;
    e.rng.s = seed * 2654435761u + 5u;
    e.tr = trace;
    trace->n = 0;
    sim_kiln_reset(&e.st, &e.cfg);
    env_ct_init(&e, opt->ct);
    const int nz = e.nz;
    res->ran = true;
    g_gb_on = false;

    pi_t pi;
    {
        double kc = tr->ku_c / 5.0; /* gain margin 5, TL integral time */
        pi.kc = kc, pi.ti = 2.2 * tr->tu_c;
        for (int i = 0; i < nz; i++) pi.w[i] = tr->w[i];
    }
    double zero[NZ_MAX] = {0, 0, 0};
    for (int k = 0; k < REST_N; k++) env_tick(&e, zero);
    double base[NZ_MAX], work[REST_N], sig = 0.0;
    for (int i = 0; i < nz; i++) {
        base[i] = 0;
        for (int k = 0; k < REST_N; k++) base[i] += trace->T[i][k];
        base[i] /= REST_N;
        sig += aaz_robust_sigma(trace->T[i], REST_N, work);
    }
    sig /= nz;
    res->sigma = sig;

    /* duty step: until every zone has risen 30 sigma */
    const double u_step = 0.3;
    double cs[NZ_MAX] = {u_step, u_step, u_step};
    for (int k = 0; k < 360 && !e.overflow; k++) {
        env_tick(&e, cs);
        bool all = true;
        for (int i = 0; i < nz; i++) if (trace->T[i][trace->n - 1] - base[i] < 30.0 * sig) all = false;
        if (all) break;
    }
    int n_step = trace->n;
    double kc_zone[NZ_MAX] = {0, 0, 0}; /* per zone cold-start climb gain: the fallback k' of the headroom detector when no ramp k' was measured */
    double k_cold = 1e30; /* slowest zone's cold-start climb gain (C/s per duty): the tangent slope over the step duty (plan 1.3) */
    {
        double tl = 0.0;
        int nl = 0;
        for (int i = 0; i < nz; i++) {
            double l, sl;
            /* A0b window: max(6 samples, tau/6) with tau from a FOPDT step fit of the cold step (the run so far) */
            int win = 6;
            aaz_fopdt_t sf;
            if (aaz_step_fit(trace->T[i] + REST_N, n_step - REST_N, DT_S, base[i], u_step, &sf) && sf.tau_s > 0.0) {
                int w2 = (int)ceil(sf.tau_s / 6.0 / DT_S);
                if (w2 > win) win = w2;
            }
            if (win > (n_step - REST_N) / 2) win = (n_step - REST_N) / 2 > 6 ? (n_step - REST_N) / 2 : 6;
            if (aaz_tangent_l(trace->T[i] + REST_N, n_step - REST_N, DT_S, base[i], win, &l, &sl)) {
                double lo = (double)tr->lin.l_u_own_s[i], gate = fmax(30.0, 0.25 * lo);
                res->est.tan_l[i] = l;
                worst(&res->l_tan_err_own, fabs(l - lo) / gate);
                if (!isfinite(res->l_tan_sgn) || fabs((l - lo) / gate) > fabs(res->l_tan_sgn)) res->l_tan_sgn = (l - lo) / gate;
                worst(&res->l_tan_err_transport, fabs(l - tr->transport[i]) / fmax(30.0, 0.25 * tr->transport[i]));
                tl += l, nl++;
                if (sl / u_step < k_cold) k_cold = sl / u_step;
                kc_zone[i] = sl / u_step;
                worst(&res->kcold_err, rel(sl / u_step, (double)tr->lin.k_climb_c_per_s[i])); /* cold-start tangent k' (plan 1.3), the alternative to flagging */
            }
        }
        res->l_tan_abs = nl ? tl / nl : NAN;
        res->l_tan_n = nl;
    }
    /* bring the PI in bumpless */
    double sp = 0.0;
    for (int i = 0; i < nz; i++) sp += trace->T[i][trace->n - 1];
    sp /= nz;
    for (int i = 0; i < nz; i++) e.integ[i] = u_step / (pi.w[i] * pi.kc);
    ramp_t ramp = {RAMP_CPH / 3600.0, 1.0, 0.0, 0.0, NULL, NULL}; /* ramp 1: duty backoff all the way (no curve exists yet) */
    if (getenv("KILN_SIM_ORACLE_RAMP")) { /* measurement only: a constant rate from the TRUE k' and the TRUE hold at T_cp (what a perfect cap would give) */
        double kmin = 1e30, um = 0.0;
        for (int i = 0; i < nz; i++) { if ((double)tr->lin.k_climb_c_per_s[i] < kmin) kmin = (double)tr->lin.k_climb_c_per_s[i]; if (tr->u_cp_true[i] > um) um = tr->u_cp_true[i]; }
        double cap = 0.8 * kmin * (0.9 - um);
        if (cap < 0.2 * ramp.rate0) cap = 0.2 * ramp.rate0;
        if (cap < ramp.rate0) ramp.rate0 = cap;
    }
    res->ramp_cph = ramp.rate0 * 3600.0;
    ramp_to(&e, &pi, &sp, tr->t_cp, &ramp);
    double ramp1_scale = ramp.scale;
    int n_ramp1 = trace->n;
    int win_n = (int)(WIN_S / DT_S);
    int hold0 = wait_band(&e, &pi, tr->t_cp, 1440);
    if (hold0 < 0 || e.overflow) return;
    res->reached_cp = true;
    e.ct_armed = true; /* the CT reference latches over the first readings of the checkpoint hold */
    /* checkpoint hold: at least 20 min, until u_inf is stable within 2% across successive fits, at most 60 min */
    int lag = 60;
    bool cp_conv = false;
    for (int k = 0; k < 360 && !e.overflow; k++) {
        pi_tick(&e, &pi, tr->t_cp);
        int nh = trace->n - hold0;
        if (nh >= 120 && nh % 30 == 0) {
            bool all = true;
            for (int i = 0; i < nz; i++) {
                aaz_exp_fit_t cf;
                /* converged (u_inf within 2% across successive fits) AND measured for at least 2 fitted tau_u */
                if (!aaz_exp_fit_converged(trace->U[i] + hold0, nh, lag, DT_S, 0.02, &cf) || nh * DT_S < 2.0 * cf.tau_s) all = false;
            }
            if (all) { cp_conv = true; break; }
        }
    }
    res->cp_conv = cp_conv;
    int n_hold = trace->n - hold0;
    aaz_loss_t loss[NZ_MAX];
    aaz_exp_fit_t hf[NZ_MAX];
    double kp_cp[NZ_MAX], kp_use[NZ_MAX] = {0, 0, 0}, u_cp[NZ_MAX], tau_floor = 0.0, kramp = 0.0;
    bool has_pred[NZ_MAX], cp_ok = true, any_nopred = false, all_pred = true;
    int kp_st = 0;
    for (int i = 0; i < nz; i++) {
        has_pred[i] = false;
        if (!aaz_exp_fit(trace->U[i] + hold0, n_hold, DT_S, 0.0, &hf[i])) { cp_ok = false; break; }
        u_cp[i] = hf[i].u_inf;
        if (hf[i].tau_s > tau_floor) tau_floor = hf[i].tau_s;
        double u0 = hf[i].u_inf + hf[i].b;
        {
            /* k' of the ramp without any curve: the last window of ramp 1 against the MEASURED checkpoint hold (the window sits a ramp lag
             * below T_cp, so the hold under it is a little lower: k' reads a little low). The headroom detector's k'. A saturated ramp is
             * fine here: r = k'(u - hold) holds at u = 1 as well (the cold-start tangent k' is 1.5-3x the hot k' and is NOT used). */
            double rr, kk;
            if (aaz_kprime(trace->T[i] + n_ramp1 - win_n, trace->U[i] + n_ramp1 - win_n, win_n, DT_S, u_cp[i], tr->t_cp, 0.0, &rr, &kk, NULL)) {
                kp_use[i] = kk;
                worst(&res->kp_anch_err, rel(kk, (double)tr->lin.k_climb_c_per_s[i]));
                res->est.kp_ramp[i] = kk;
            }
        }
        /* ramp-locked stretch: from where the reading passes 30% of the way to T_cp, to the end of the ramp */
        int s0 = REST_N;
        while (s0 < n_ramp1 && trace->T[i][s0] < tr->t_amb + 0.3 * (tr->t_cp - tr->t_amb)) s0++;
        /* shape of the hold curve from the ramp with a free constant (absorbs r/k' and the ramp's element offset),
         * anchored on the soaked checkpoint hold */
        double cfree;
        if (!aaz_hold_curve_fit_offset(trace->T[i] + s0, trace->U[i] + s0, n_ramp1 - s0, win_n, tr->t_amb, &loss[i], &cfree) ||
            !aaz_loss_anchor(&loss[i], tr->t_cp, u_cp[i])) {
            any_nopred = true, all_pred = false; continue; } /* sign check failed: no curve, no prediction (flagged) */
        has_pred[i] = true;
        double twin = 0.0;
        for (int k = n_ramp1 - win_n; k < n_ramp1; k++) twin += trace->T[i][k];
        twin /= win_n;
        double du_cp = 0.0;
        if (!aaz_kprime(trace->T[i] + n_ramp1 - win_n, trace->U[i] + n_ramp1 - win_n, win_n, DT_S, aaz_loss_u(&loss[i], twin), twin, 0.0, NULL, &kp_cp[i], &du_cp)) {
            if (kp_st == 0) kp_st = 3; /* r <= 0 or no duty rise over the hold curve: the ramp was not ramp-locked */
        } else if (win_mean(trace->U[i], n_ramp1, win_n) < AAZ_SAT_DUTY) { /* a saturated ramp is not ramp-locked: k' undefined */
            worst(&res->kp_cp_err, rel(kp_cp[i], (double)tr->lin.k_climb_c_per_s[i]));
            kp_use[i] = kp_cp[i];
            res->est.kp_cp[i] = kp_cp[i];
            if (kp_st == 0 || kp_st == 3) kp_st = 1;
            if (kramp <= 0.0 || kp_cp[i] < kramp) kramp = kp_cp[i];
        } else if (kp_st == 0) kp_st = 3;
        /* the plan's literal curve (u - r/k' per bin, k' from the same window) for the record */
        {
            aaz_loss_t ll;
            double kl;
            if (aaz_checkpoint_solve(trace->T[i] + s0, trace->U[i] + s0, n_ramp1 - s0, DT_S, win_n, win_n, tr->t_cp, u0, tr->t_amb, &ll, &kl) &&
                aaz_loss_anchor(&ll, tr->t_cp, u_cp[i])) {
                worst(&res->upred_lit_err, rel(aaz_loss_u(&ll, tr->t_test), tr->u_hold[i]));
                worst(&res->kp_lit_err, rel(kl, (double)tr->lin.k_climb_c_per_s[i]));
            }
        }
    }
    {
        /* window floor options (coordinator measures): default = the checkpoint hold's fitted tau; KILN_SIM_FLOOR=climb adds the
         * climb tau K_secant(T_cp)/k'_cold, =ramp adds K_secant(T_cp)/k'_ramp (the k' measured on the ramp) */
        const char *fl = getenv("KILN_SIM_FLOOR");
        if (fl && cp_ok) {
            double um = 0.0, kk = !strcmp(fl, "climb") ? k_cold : kramp;
            for (int i = 0; i < nz; i++) um += u_cp[i] / nz;
            if (kk > 0.0 && kk < 1e29 && um > 0.0) {
                double tc = (tr->t_cp - tr->t_amb) / um / kk;
                if (tc > tau_floor) tau_floor = tc;
            }
        }
    }
    res->tau_floor_s = tau_floor;
    res->est.t_amb = tr->t_amb, res->est.t_cp = tr->t_cp, res->est.tau_floor_s = tau_floor;
    for (int i = 0; i < nz; i++) res->est.u_cp[i] = u_cp[i];
    if (any_nopred && kp_st == 0) kp_st = 4; /* no hold curve in some zone: k' and the prediction are unavailable and flagged */
    res->kp_cp_state = kp_st;
    res->cp_nopred = any_nopred;
    if (!cp_ok) return;
    {
        aaz_cp_plan_t plan;
        aaz_checkpoint_plan(u_cp, nz, 0.0, 0.0, cp_conv, &plan); /* measured hold at the checkpoint: no prediction decides anything */
        res->cp_stop = plan.stop;
        res->plan_unconverged = plan.unconverged;
        res->false_stop = plan.stop && tr->u_cp_max < AAZ_HEADROOM_DUTY;
        res->deferred_stop = !plan.stop && tr->u_cp_max >= AAZ_HEADROOM_DUTY; /* by design when the hold had not converged: the measured stop needs a converged hold */
        if (plan.stop) {
            res->t_chosen = tr->t_cp, res->t_err = tr->t_cp - tr->t_star, res->u_true_max = tr->u_cp_max;
            return;
        }
    }
    /* find it while climbing: continue past the checkpoint to the nominal T_test; the first zone the detector calls out of power
     * ends the climb and the mean reading there becomes T_test */
    const int ck0 = trace->n;
    g_gb_on = g_det_b;
    if (g_gb_on) gb_setup(&e, nz, tr->t_amb, tr->t_cp, g_hr_win, kc_zone);
    ramp_t ramp2 = {ramp.rate0, ramp1_scale, 0.0, kramp, (all_pred && kramp > 0.0 && !g_nocap) ? loss : NULL, has_pred,
                    &g_hr, kp_use, g_hr_win, ck0 + g_hr_delay, false, false, 0.0, 0.0};
    ramp_to(&e, &pi, &sp, tr->t_nom, &ramp2);
    double t_run = tr->t_nom;
    if (ramp2.fired) t_run = ramp2.fired_t, res->hr_fired = true, res->hr_metric = ramp2.fired_metric;
    if (!isfinite(t_run)) { g_gb_n_nan_ttest++; return; } /* never report a NaN T_test: the run has no outcome (counted, gated to zero) */
    if (ramp2.fired && getenv("KILN_SIM_DBG")) {
        double uu[3];
        solve_hold(cfg0, nz, t_run, uu);
        printf("DBG true hold at %.1f: %.3f %.3f %.3f (x ct %.4f); k_climb true %.4f %.4f %.4f; kp_use %.4f %.4f %.4f; kc_zone %.4f %.4f %.4f\n", t_run, uu[0], uu[1], uu[2], ct_of_t(t_run),
               (double)tr->lin.k_climb_c_per_s[0], (double)tr->lin.k_climb_c_per_s[1], (double)tr->lin.k_climb_c_per_s[2], kp_use[0], kp_use[1], kp_use[2], kc_zone[0], kc_zone[1], kc_zone[2]);
    }
    res->hr_nok = ramp2.kp_missing;
    res->climb_min = (double)(trace->n - ck0) * DT_S / 60.0;
    if (e.overflow || !truth_set_test(cfg0, tr, t_run)) return;
    res->t_chosen = t_run, res->t_err = t_run - tr->t_star, res->u_true_max = tr->u_hold_max;
    res->est.t_test = t_run;
    for (int i = 0; i < nz; i++) if (has_pred[i]) worst(&res->upred_err, rel(aaz_loss_u(&loss[i], tr->t_test), tr->u_hold[i])); /* feeds the run estimate only */
    int n_ramp2 = trace->n;
    int d0 = wait_band(&e, &pi, tr->t_test, 1440);
    if (d0 < 0 && !e.overflow) {
        /* T_test cannot be held: the stop decision belongs to the T_test hold (owner 2026-12-14): a zone pinned at full command stops */
        for (int i = 0; i < nz; i++) {
            /* pinned: the PI commands full duty (0.99 and up) and the reading still cannot get in band */
            if (win_mean(trace->C[i], trace->n, 60) >= 0.99) res->test_stop = true;
        }
    }
    if (d0 < 0 || e.overflow) return;
    res->reached_test = true;
    /* dwell: at least 90 min, stop at the first 10 min check where every zone is stationary, at most 4 h */
    aaz_dwell_t dw;
    bool dok = false;
    for (int k = 0; k < 1440 && !e.overflow; k++) {
        pi_tick(&e, &pi, tr->t_test);
        int nd = trace->n - d0;
        if (nd >= 540 && nd % 60 == 0) {
            const double *uu[NZ_MAX];
            for (int i = 0; i < nz; i++) uu[i] = trace->U[i] + d0;
            dok = aaz_dwell_balance(uu, nz, nd, DT_S, tr->t_test, tr->t_amb, NULL, tau_floor, &dw);
            bool conv = dok && dw.soaked_all;
            for (int i = 0; conv && i < nz; i++) conv = aaz_exp_fit_converged(uu[i], nd, 60, DT_S, 0.02, NULL);
            if (conv) break;
        }
    }
    if (e.overflow) return;
    int nd = trace->n - d0;
    {
        const double *uu[NZ_MAX], *uc[NZ_MAX];
        for (int i = 0; i < nz; i++) uu[i] = trace->U[i] + d0, uc[i] = trace->C[i] + d0;
        dok = aaz_dwell_balance(uu, nz, nd, DT_S, tr->t_test, tr->t_amb, NULL, tau_floor, &dw);
        if (!dok) return;
        res->dwell_min = nd / 6;
        res->est.dwell_ok = true;
        for (int i = 0; i < nz; i++) res->est.k_i[i] = dw.k_i[i], res->est.w_i[i] = dw.w_i[i], res->est.u_inf[i] = dw.u_inf[i];
        res->soaked_all = dw.soaked_all;
        /* The CT normalises delivered duty to the supply level of its LATCH (the checkpoint hold), which the walk has moved by the
         * time of the dwell: K_i is measured per latch-supply duty, so the reference is K at the latch supply (K_true x latch level).
         * No CT: the factor is 1 and the reference is the nominal-supply K. */
        double kref[NZ_MAX];
        for (int i = 0; i < nz; i++) kref[i] = tr->k_sec[i] * ((opt->ct == CT_MODEL && e.ct_n[i] >= CT_LATCH_N) ? e.ct_mlat[i] : 1.0);
        for (int i = 0; i < nz; i++) {
            worst(&res->k_err, rel(dw.k_i[i], kref[i]));
            if (!isfinite(res->k_sgn) || fabs(dw.k_i[i] / kref[i] - 1.0) > fabs(res->k_sgn)) res->k_sgn = dw.k_i[i] / kref[i] - 1.0; /* signed, of the worst zone */
            worst(&res->w_err, rel(dw.w_i[i], tr->w[i]));
            double u0 = dw.u0[i], r, kd;
            aaz_loss_t m2;
            double tw = 0.0;
            for (int k = n_ramp2 - win_n; k < n_ramp2; k++) tw += trace->T[i][k];
            tw /= win_n;
            (void)u0;
            if (n_ramp2 - ck0 >= win_n && aaz_loss_two_point(tr->t_amb, tr->t_cp, u_cp[i], tr->t_test, dw.u_inf[i], &m2) &&
                aaz_kprime(trace->T[i] + n_ramp2 - win_n, trace->U[i] + n_ramp2 - win_n, win_n, DT_S, aaz_loss_u(&m2, tw), tw, 0.0, &r, &kd, NULL))
                if (win_mean(trace->U[i], n_ramp2, win_n) < AAZ_SAT_DUTY) { worst(&res->kp_dw_err, rel(kd, (double)tr->lin.k_climb_c_per_s[i])); res->est.kp_dw[i] = kd; }
        }
        /* the commanded-duty version of the same fit (what supply drift does without the normalisation) */
        aaz_dwell_t dc;
        if (aaz_dwell_balance(uc, nz, nd, DT_S, tr->t_test, tr->t_amb, NULL, tau_floor, &dc))
            for (int i = 0; i < nz; i++) worst(&res->k_err_cmd, rel(dc.k_i[i], tr->k_sec[i]));
        /* the S2a question: does a 60 min dwell hold the K gate, free or with the checkpoint's tau as a prior */
        if (nd >= 360) {
            aaz_dwell_balance(uu, nz, 360, DT_S, tr->t_test, tr->t_amb, NULL, tau_floor, &dc);
            for (int i = 0; i < nz; i++) worst(&res->k_err_60, rel(dc.k_i[i], kref[i]));
            double prior[NZ_MAX];
            for (int i = 0; i < nz; i++) prior[i] = hf[i].tau_s;
            if (aaz_dwell_balance(uu, nz, 360, DT_S, tr->t_test, tr->t_amb, prior, tau_floor, &dc))
                for (int i = 0; i < nz; i++) worst(&res->k_err_60_prior, rel(dc.k_i[i], kref[i]));
        }
    }
    res->fac_err = e.fac_err_max;
    if (opt->do_relay) {
        double h = 3.0 * sig / sqrt((double)nz);
        relay_snap_t snap;
        double w[NZ_MAX], uhi[NZ_MAX], ulo[NZ_MAX];
        if (run_relay(&e, &dw, tr, h, res, &snap, w, uhi, ulo)) {
            aaz_relay_fit_t rf, ref;
            if (fit_relay_slice(trace, nz, snap.start, w, &rf)) {
                res->relay_ran = true;
                res->est.relay_ok = true, res->est.df_ku = rf.ku_c_df, res->est.df_tu = rf.tu_s;
                res->hi_over_lo = rf.hi_over_lo;
                {
                    /* the high/low time ratio must be explained by the error of the measured hold: a hold off by e (duty)
                     * against half amplitude d splits the time (d+e)/(d-e); the allowance is the K error plus 2% supply drift */
                    double e_ = (res->k_err + 0.02) * dw.u_mean, d_ = res->relay_d;
                    double lo_ = 0.8 * (d_ - e_) / (d_ + e_), hi_ = 1.25 * (d_ + e_) / (d_ - e_);
                    res->centre_ok = (e_ >= 0.8 * d_) || (rf.hi_over_lo >= lo_ && rf.hi_over_lo <= hi_);
                }
                res->relay_a = rf.a_c;
                res->tu_raw_err = rel(rf.tu_s, (double)tr->tu_c);
                /* common-mode FOPDT at the measured point, incremental K from the two-point loss models -> ultimate period.
                 * A refused two-point refit (negative coefficient, no checkpoint u_inf) is a MISS, never a silent absence; the
                 * fallbacks are measured next to it: raw relay Tu/Ku, and a single-point FOPDT match with the SECANT K. */
                {
                    double kc = 0.0, ks = 0.0;
                    int nk = 0;
                    for (int i = 0; i < nz; i++) {
                        aaz_loss_t m2;
                        ks += dw.w_i[i] * dw.k_i[i];
                        if (aaz_loss_two_point(tr->t_amb, tr->t_cp, u_cp[i], tr->t_test, dw.u_inf[i], &m2)) kc += dw.w_i[i] / aaz_loss_du_dt(&m2, tr->t_test), nk++;
                    }
                    aaz_fopdt_t fc;
                    double tu_u, ku_u;
                    bool sp_ok = aaz_fopdt_at_w(ks / nz, rf.gain_c, rf.phase_c_rad, rf.w_rad_s, &fc) && aaz_ultimate_point(&fc, &tu_u, &ku_u);
                    if (sp_ok) {
                        res->tu_sp_err = rel(tu_u, (double)tr->tu_c);
                        res->ku_sp_err = rel(ku_u, tr->ku_c);
                    }
                    if (nk == nz && aaz_fopdt_at_w(kc / nk, rf.gain_c, rf.phase_c_rad, rf.w_rad_s, &fc) && aaz_ultimate_point(&fc, &tu_u, &ku_u)) {
                        res->tu_err = rel(tu_u, (double)tr->tu_c);
                        res->ku_exact_err = rel(ku_u, tr->ku_c);
                        res->est.mc_ok = true, res->est.mc = fc, res->est.mc_tu = tu_u, res->est.mc_ku = ku_u; /* THE matched ultimate point: aaz_fopdt_at_w + aaz_ultimate_point */
                    } else {
                        /* DECIDED (coordinator, round 4): a refused two-point refit falls back to the single-point secant-K FOPDT, FLAGGED.
                         * The fallback's own numbers are what the Tu_c / Ku_vs_exact gates see; the refusal is counted as its own gated quantity. */
                        res->refit_refused = true;
                        if (sp_ok) { res->tu_err = res->tu_sp_err, res->ku_exact_err = res->ku_sp_err; res->est.mc_ok = true, res->est.mc_fallback = true; aaz_fopdt_at_w(ks / nz, rf.gain_c, rf.phase_c_rad, rf.w_rad_s, &res->est.mc); aaz_ultimate_point(&res->est.mc, &res->est.mc_tu, &res->est.mc_ku); }
                        else res->fit_failed = true;
                    }
                    res->ku_raw_err = rel(rf.ku_c_df, tr->ku_c);
                }
                /* noise-free reference relay: same state, same d and h, no noise, no quantisation, no supply walk */
                env_t r;
                memset(&r, 0, sizeof(r));
                r.cfg = e.cfg;
                r.cfg.supply_walk_amp = 0.0f;
                r.st = snap.st;
                r.st.supply_mult = 1.0f;
                r.nz = nz;
                r.noisy = false;
                env_ct_init(&r, CT_NONE);
                trace_t *rt = calloc(1, sizeof(trace_t));
                if (rt) {
                    r.tr = rt;
                    bool hi = snap.hi;
                    int edges = 0;
                    int want = trace->n - snap.start;
                    for (int k = 0; k < want && !r.overflow; k++) {
                        double mean = 0.0;
                        if (rt->n > 0) { for (int i = 0; i < nz; i++) mean += rt->T[i][rt->n - 1]; mean /= nz; }
                        else { for (int i = 0; i < nz; i++) mean += (double)sim_kiln_reading_c(&r.st, &r.cfg, i); mean /= nz; }
                        bool was = hi;
                        if (hi && mean > tr->t_test + h) hi = false;
                        else if (!hi && mean < tr->t_test - h) hi = true;
                        if (hi && !was) edges++;
                        double cmd[NZ_MAX];
                        for (int i = 0; i < nz; i++) cmd[i] = hi ? uhi[i] : ulo[i];
                        env_tick(&r, cmd);
                    }
                    if (fit_relay_slice(rt, nz, 0, w, &ref)) {
                        res->ku_err = rel(rf.ku_c_df, ref.ku_c_df);
                        /* DF bias: the relay's own 4d/(pi a) against the exact common-mode Ku */
                        res->ku_df_bias = (ref.ku_c_df - tr->ku_c) / tr->ku_c;
                    }
                    free(rt);
                }
                /* per-zone L from the relay phase, K from the two-point loss model (incremental, not secant) */
                for (int i = 0; i < nz; i++) {
                    aaz_loss_t m2;
                    double k_inc;
                    if (aaz_loss_two_point(tr->t_amb, tr->t_cp, u_cp[i], tr->t_test, dw.u_inf[i], &m2)) k_inc = 1.0 / aaz_loss_du_dt(&m2, tr->t_test);
                    else k_inc = dw.k_i[i], res->refit_refused = true; /* the same flagged fallback: the secant K */
                    aaz_fopdt_t f;
                    res->est.k_inc[i] = k_inc;
                    if (!aaz_fopdt_at_w(k_inc, 1.0 / rf.ku_i[i], rf.phase_i_rad[i], rf.w_rad_s, &f)) { res->fit_failed = true; continue; }
                    res->est.zf_ok[i] = true, res->est.zf[i] = f;
                    if (!aaz_ultimate_point(&f, &res->est.zf_tu[i], &res->est.zf_ku[i])) res->est.zf_ok[i] = false;
                    double lo = (double)tr->lin.l_u_own_s[i], lc = (double)tr->lin.l_u_common_s;
                    worst(&res->l_err_own, fabs(f.l_s - lo) / fmax(30.0, 0.25 * lo));
                    worst(&res->l_err_common, fabs(f.l_s - lc) / fmax(30.0, 0.25 * lc));
                    worst(&res->l_rel_err_own, fabs(f.l_s - lo));
                }
            }
        }
    }
}

/* ---------- presets and the known-miss table ---------- */
typedef enum { KM_MISS = 0, KM_NOMEAS = 1 } km_kind_t;
/* kind MISS: the gate is not met on some seed and the suite requires it to STILL miss, and the worst value to stay under `bound`
 * (1.2 x the measured worst). For L_tangent a sign applies too: +1 = the tangent over-estimates L (conservative), -1 = under-estimates
 * (aggressive); the opposite side must stay inside one gate. kind NOMEAS: the metric is expected to be absent (reported
 * as not measured / not soaked) and the suite requires it to stay absent. */
typedef struct { const char *preset, *metric; km_kind_t kind; int sign; double bound; } known_miss_t;
/* Known misses with the per-zone CT model (numbers: worst of 5 seeds, plan S2a result table). Never loosened; each must STILL miss. */
static const known_miss_t k_miss[] = {
   {"size_20min_1z", "k'_cp", KM_MISS, 0, 0.2678}, /* worst 0.2231 */
   {"size_20min_1z", "k'_dwell", KM_MISS, 0, 0.1842}, /* worst 0.1535 */
   {"size_45min_2z", "k'_cp", KM_MISS, 0, 0.1989}, /* worst 0.1657 */
   {"size_45min_2z", "k'_dwell", KM_MISS, 0, 0.1480}, /* worst 0.1233 */
   {"size_90min_3z", "u_hold_pred", KM_MISS, 0, 0.1332}, /* worst 0.1110 */
   {"size_3h_3z", "u_hold_pred", KM_MISS, 0, 0.2480}, /* worst 0.2066 */
   {"size_6h_3z", "refit_refused", KM_MISS, 0, 4.0000}, /* worst 3.0000 */
   {"size_6h_3z", "k'_cp", KM_MISS, 0, 0.2195}, /* worst 0.1829 */
   {"size_6h_3z", "u_hold_pred", KM_MISS, 0, 0.2577}, /* worst 0.2147 */
   {"size_6h_2z", "refit_refused", KM_MISS, 0, 4.0000}, /* worst 3.0000 */
   {"size_6h_2z", "K_i", KM_MISS, 0, 0.0968}, /* worst 0.0806 */
   {"size_6h_2z", "k'_cp", KM_MISS, 0, 0.1817}, /* worst 0.1514 */
   {"size_6h_2z", "k'_dwell", KM_MISS, 0, 0.3416}, /* worst 0.2846 */
   {"size_6h_2z", "u_hold_pred", KM_MISS, 0, 0.2387}, /* worst 0.1989 */
   {"size_1h_1z_b20", "k'_cp", KM_MISS, 0, 0.1670}, /* worst 0.1391 */
   {"size_1h_1z_b20", "k'_dwell", KM_MISS, 0, 0.2159}, /* worst 0.1799 */
   {"size_1h_1z_b20", "Ku_vs_exact", KM_MISS, 0, 0.1472}, /* worst 0.1226 */
   {"size_1h_3z_b50", "k'_cp", KM_MISS, 0, 0.1730}, /* worst 0.1441 */
   {"size_3h_3z_b20", "u_hold_pred", KM_MISS, 0, 0.1644}, /* worst 0.1369 */
   {"size_3h_3z_b50", "u_hold_pred", KM_MISS, 0, 0.2103}, /* worst 0.1752 */
   {"size_3h_3z_b50", "L_tangent", KM_MISS, 1, 1.3418}, /* worst 1.1181 */
   {"size_3h_3z_pwr0p7", "k'_dwell", KM_MISS, 0, 0.1796}, /* worst 0.1496 */
   {"size_3h_3z_pwr0p7", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"size_3h_3z_pwr0p7", "L_tangent", KM_MISS, 1, 1.3382}, /* worst 1.1151 */
   {"size_3h_3z_pwr1p5", "u_hold_pred", KM_MISS, 0, 0.2894}, /* worst 0.2411 */
   {"size_3h_3z_c0p1", "u_hold_pred", KM_MISS, 0, 0.2485}, /* worst 0.2070 */
   {"size_3h_3z_c1p5", "u_hold_pred", KM_MISS, 0, 0.2476}, /* worst 0.2063 */
   {"size_3h_3z_rad60", "u_hold_pred", KM_MISS, 0, 0.2524}, /* worst 0.2103 */
   {"size_3h_3z_rad60", "Tu_c", KM_MISS, 0, 0.1226}, /* worst 0.1021 */
   {"size_3h_3z_rad60", "L_tangent", KM_MISS, 1, 1.3393}, /* worst 1.1160 */
   {"size_6h_3z_load3x", "refit_refused", KM_MISS, 0, 6.0000}, /* worst 5.0000 */
   {"size_6h_3z_load3x", "k'_cp", KM_MISS, 0, 2.1305}, /* worst 1.7754 */
   {"size_6h_3z_load3x", "u_hold_pred", KM_MISS, 0, 0.6486}, /* worst 0.5404 */
   {"size_6h_3z_load3x", "Ku_c", KM_MISS, 0, 0.1267}, /* worst 0.1055 */
   {"small_tau15", "K_i", KM_MISS, 0, 0.0724}, /* worst 0.0603 */
   {"small_tau15", "k'_cp", KM_MISS, 0, 1.0108}, /* worst 0.8423 */
   {"small_tau15", "k'_dwell", KM_MISS, 0, 0.6857}, /* worst 0.5713 */
   {"small_tau15", "u_hold_pred", KM_MISS, 0, 0.1203}, /* worst 0.1002 */
   {"small_tau15", "L_tangent", KM_MISS, -1, 1.6013}, /* worst 1.3344 */
   {"small_tau30", "k'_cp", KM_MISS, 0, 1.1574}, /* worst 0.9645 */
   {"small_tau30", "k'_dwell", KM_MISS, 0, 0.3572}, /* worst 0.2976 */
   {"small_tau30", "u_hold_pred", KM_MISS, 0, 0.1235}, /* worst 0.1029 */
   {"small_tau30", "L_tangent", KM_MISS, -1, 1.2860}, /* worst 1.0716 */
   {"small_tau60", "k'_cp", KM_MISS, 0, 0.2381}, /* worst 0.1984 */
   {"small_tau60", "k'_dwell", KM_MISS, 0, 0.2212}, /* worst 0.1843 */
   {"small_tau30_pwr0p7", "k'_cp", KM_MISS, 0, 1.1920}, /* worst 0.9933 */
   {"small_tau30_pwr0p7", "k'_dwell", KM_MISS, 0, 0.3493}, /* worst 0.2910 */
   {"small_tau30_pwr1p5", "k'_cp", KM_MISS, 0, 0.2775}, /* worst 0.2312 */
   {"small_tau30_pwr1p5", "k'_dwell", KM_MISS, 0, 0.3572}, /* worst 0.2976 */
   {"small_tau30_pwr1p5", "L_tangent", KM_MISS, -1, 1.3520}, /* worst 1.1267 */
   {"small_tau60_pwr0p7", "k'_cp", KM_MISS, 0, 0.2375}, /* worst 0.1979 */
   {"small_tau60_pwr0p7", "k'_dwell", KM_MISS, 0, 0.4262}, /* worst 0.3551 */
   {"small_tau60_pwr0p7", "Ku_c", KM_MISS, 0, 0.1290}, /* worst 0.1075 */
   {"small_tau60_pwr1p5", "k'_cp", KM_MISS, 0, 0.2395}, /* worst 0.1995 */
   {"small_tau15_b20", "k'_cp", KM_MISS, 0, 0.4405}, /* worst 0.3670 */
   {"small_tau15_b20", "k'_dwell", KM_MISS, 0, 0.8578}, /* worst 0.7148 */
   {"small_tau15_b20", "u_hold_pred", KM_MISS, 0, 0.1854}, /* worst 0.1545 */
   {"small_tau15_b20", "L_tangent", KM_MISS, -1, 1.7466}, /* worst 1.4555 */
   {"small_tau30_b50", "k'_cp", KM_MISS, 0, 2.1567}, /* worst 1.7972 */
   {"small_tau30_b50", "k'_dwell", KM_MISS, 0, 0.3300}, /* worst 0.2750 */
   {"small_tau30_b50", "u_hold_pred", KM_MISS, 0, 0.1256}, /* worst 0.1046 */
   {"small_tau30_b50", "L_tangent", KM_MISS, -1, 1.3362}, /* worst 1.1135 */
   {"big_uncoupled", "u_hold_pred", KM_MISS, 0, 0.2500}, /* worst 0.2083 */
   {"big_rad30", "u_hold_pred", KM_MISS, 0, 0.2495}, /* worst 0.2079 */
   {"big_rad60", "u_hold_pred", KM_MISS, 0, 0.2546}, /* worst 0.2121 */
   {"big_rad60", "L_tangent", KM_MISS, 1, 1.3382}, /* worst 1.1152 */
   {"big_coupling_weak", "u_hold_pred", KM_MISS, 0, 0.2499}, /* worst 0.2082 */
   {"big_coupling_medium", "u_hold_pred", KM_MISS, 0, 0.2495}, /* worst 0.2079 */
   {"big_coupling_strong", "u_hold_pred", KM_MISS, 0, 0.2491}, /* worst 0.2075 */
   {"big_coupling_vstrong", "u_hold_pred", KM_MISS, 0, 0.2519}, /* worst 0.2099 */
   {"big_coupling_vstrong", "L_tangent", KM_MISS, 1, 1.2480}, /* worst 1.0400 */
   {"big_underpowered_top", "K_i", KM_MISS, 0, 0.0616}, /* worst 0.0513 */
   {"big_underpowered_top", "u_hold_pred", KM_MISS, 0, 0.2340}, /* worst 0.1950 */
   {"big_underpowered_top", "L_tangent", KM_MISS, 1, 1.3402}, /* worst 1.1168 */
   {"big_uneven_power70", "K_i", KM_MISS, 0, 0.0605}, /* worst 0.0504 */
   {"big_uneven_power70", "k'_dwell", KM_MISS, 0, 0.2322}, /* worst 0.1934 */
   {"big_uneven_power70", "u_hold_pred", KM_MISS, 0, 0.2243}, /* worst 0.1869 */
   {"big_uneven_power70", "L_tangent", KM_MISS, 1, 1.2432}, /* worst 1.0360 */
   {"big_top_loss_x1p5", "k'_cp", KM_MISS, 0, 0.1947}, /* worst 0.1622 */
   {"big_top_loss_x1p5", "k'_dwell", KM_MISS, 0, 0.1527}, /* worst 0.1272 */
   {"big_top_loss_x1p5", "u_hold_pred", KM_MISS, 0, 0.1371}, /* worst 0.1142 */
   {"big_dead_time_x2", "u_hold_pred", KM_MISS, 0, 0.2361}, /* worst 0.1967 */
   {"big_dead_time_x2", "L_tangent", KM_MISS, 1, 1.2502}, /* worst 1.0418 */
   {"big_load_1x", "u_hold_pred", KM_MISS, 0, 0.2495}, /* worst 0.2079 */
   {"big_load_1p5x", "k'_dwell", KM_MISS, 0, 0.1996}, /* worst 0.1663 */
   {"big_load_1p5x", "u_hold_pred", KM_MISS, 0, 0.2917}, /* worst 0.2430 */
   {"big_load_3x", "refit_refused", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"big_load_3x", "k'_cp", KM_MISS, 0, 0.1881}, /* worst 0.1567 */
   {"big_load_3x", "k'_dwell", KM_MISS, 0, 0.2055}, /* worst 0.1712 */
   {"hold_0p70", "k'_dwell", KM_MISS, 0, 0.1540}, /* worst 0.1283 */
   {"hold_0p70", "L_tangent", KM_MISS, 1, 1.2965}, /* worst 1.0803 */
   {"hold_0p80", "k'_dwell", KM_MISS, 0, 0.4669}, /* worst 0.3891 */
   {"hold_0p80", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"hold_0p80", "L_tangent", KM_MISS, 1, 1.3309}, /* worst 1.1091 */
   {"hold_0p86", "k'_dwell", KM_MISS, 0, 0.1474}, /* worst 0.1228 */
   {"hold_0p86", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"hold_0p86", "Tu_c", KM_MISS, 0, 0.1641}, /* worst 0.1367 */
   {"hold_0p86", "Ku_vs_exact", KM_MISS, 0, 0.1865}, /* worst 0.1554 */
   {"hold_0p86", "L_tangent", KM_MISS, 1, 1.3526}, /* worst 1.1272 */
   {"hold_0p90", "hr_late", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"hold_0p90", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"hold_0p90", "Tu_c", KM_MISS, 0, 0.1838}, /* worst 0.1531 */
   {"hold_0p90", "Ku_vs_exact", KM_MISS, 0, 0.2527}, /* worst 0.2106 */
   {"hold_0p90", "L_tangent", KM_MISS, 1, 1.3760}, /* worst 1.1467 */
   {"hold_0p94", "hr_late", KM_MISS, 0, 3.0000}, /* worst 2.0000 */
   {"hold_0p94", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"hold_0p94", "L_tangent", KM_MISS, 1, 1.4024}, /* worst 1.1687 */
   {"hold_1p10", "hr_late", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"hold_1p10", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"hold_1p10", "Tu_c", KM_MISS, 0, 0.2009}, /* worst 0.1673 */
   {"hold_1p10", "Ku_vs_exact", KM_MISS, 0, 0.3722}, /* worst 0.3101 */
   {"hold_1p10", "L_tangent", KM_MISS, 1, 1.4882}, /* worst 1.2402 */
   {"hold_1p20", "hr_late", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"hold_1p20", "refit_refused", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"hold_1p20", "k'_cp", KM_MISS, 0, 0.3049}, /* worst 0.2540 */
   {"hold_1p20", "Tu_c", KM_MISS, 0, 0.1800}, /* worst 0.1500 */
   {"hold_1p20", "Ku_vs_exact", KM_MISS, 0, 0.2469}, /* worst 0.2057 */
   {"hold_1p20", "L_tangent", KM_MISS, 1, 1.5082}, /* worst 1.2568 */
   {"hold_1p50", "cp_deferred_stop", KM_MISS, 0, 3.0000}, /* worst 2.0000 */
   {"hold_1p50", "hr_over", KM_MISS, 0, 3.0000}, /* worst 2.0000 */
   {"hold_1p50", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"hold_1p50", "L_tangent", KM_MISS, 1, 1.5865}, /* worst 1.3221 */
   {"hold_1p10_6h", "hr_early", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"hold_1p10_6h", "refit_refused", KM_MISS, 0, 6.0000}, /* worst 5.0000 */
   {"hold_1p10_6h", "K_i", KM_MISS, 0, 0.0745}, /* worst 0.0620 */
   {"hold_1p10_6h", "u_hold_pred", KM_MISS, 0, 0.4549}, /* worst 0.3791 */
   {"hold_1p10_6h", "Tu_c", KM_MISS, 0, 0.3035}, /* worst 0.2529 */
   {"hold_1p10_6h", "L_i", KM_MISS, 0, 1.2547}, /* worst 1.0456 */
   {"hold_1p10_6h", "Ku_vs_exact", KM_MISS, 0, 0.3945}, /* worst 0.3287 */
   {"hold_1p10_6h", "L_tangent", KM_MISS, 1, 2.4664}, /* worst 2.0553 */
   {"asym_1p10", "hr_late", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"asym_1p10", "k'_cp", KM_MISS, 0, 0.3384}, /* worst 0.2820 */
   {"asym_1p10", "k'_dwell", KM_MISS, 0, 0.1406}, /* worst 0.1171 */
   {"asym_1p10", "L_tangent", KM_MISS, 1, 1.5064}, /* worst 1.2553 */
   {"asym_1p30", "hr_late", KM_MISS, 0, 3.0000}, /* worst 2.0000 */
   {"asym_1p30", "refit_refused", KM_MISS, 0, 3.0000}, /* worst 2.0000 */
   {"asym_1p30", "k'_dwell", KM_MISS, 0, 0.3723}, /* worst 0.3102 */
   {"asym_1p30", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"asym_1p30", "L_tangent", KM_MISS, 1, 1.6328}, /* worst 1.3606 */
   {"asym_1p10_6h", "hr_late", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"asym_1p10_6h", "refit_refused", KM_MISS, 0, 4.0000}, /* worst 3.0000 */
   {"asym_1p10_6h", "K_i", KM_MISS, 0, 0.1057}, /* worst 0.0880 */
   {"asym_1p10_6h", "w_i", KM_MISS, 0, 0.0525}, /* worst 0.0437 */
   {"asym_1p10_6h", "k'_dwell", KM_MISS, 0, 2.1795}, /* worst 1.8162 */
   {"asym_1p10_6h", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"asym_1p10_6h", "Tu_c", KM_MISS, 0, 0.3240}, /* worst 0.2699 */
   {"asym_1p10_6h", "L_i", KM_MISS, 0, 1.6665}, /* worst 1.3887 */
   {"asym_1p10_6h", "Ku_vs_exact", KM_MISS, 0, 0.5676}, /* worst 0.4730 */
   {"asym_1p10_6h", "L_tangent", KM_MISS, 1, 2.5310}, /* worst 2.1091 */
    {NULL, NULL, KM_MISS, 0, 0.0},
};

/* Known misses with NO per-zone CT (supply factor 1, owner 2026-12-14: runs silently). Same rule. */
static const known_miss_t k_miss_noct[] = {
   {"size_20min_1z", "k'_cp", KM_MISS, 0, 0.8004}, /* worst 0.6670 */
   {"size_20min_1z", "k'_dwell", KM_MISS, 0, 0.5568}, /* worst 0.4640 */
   {"size_20min_1z", "u_hold_pred", KM_MISS, 0, 0.3279}, /* worst 0.2732 */
   {"size_45min_2z", "k'_cp", KM_MISS, 0, 0.1817}, /* worst 0.1513 */
   {"size_45min_2z", "k'_dwell", KM_MISS, 0, 0.3543}, /* worst 0.2952 */
   {"size_90min_3z", "k'_dwell", KM_MISS, 0, 0.2280}, /* worst 0.1899 */
   {"size_90min_3z", "u_hold_pred", KM_MISS, 0, 0.1352}, /* worst 0.1126 */
   {"size_3h_3z", "k'_dwell", KM_MISS, 0, 0.1849}, /* worst 0.1541 */
   {"size_3h_3z", "u_hold_pred", KM_MISS, 0, 0.2421}, /* worst 0.2017 */
   {"size_6h_3z", "refit_refused", KM_MISS, 0, 3.0000}, /* worst 2.0000 */
   {"size_6h_3z", "K_i", KM_MISS, 0, 0.0677}, /* worst 0.0564 */
   {"size_6h_3z", "k'_cp", KM_MISS, 0, 0.2048}, /* worst 0.1706 */
   {"size_6h_3z", "k'_dwell", KM_MISS, 0, 0.3877}, /* worst 0.3231 */
   {"size_6h_2z", "refit_refused", KM_MISS, 0, 3.0000}, /* worst 2.0000 */
   {"size_6h_2z", "k'_cp", KM_MISS, 0, 0.2161}, /* worst 0.1800 */
   {"size_6h_2z", "k'_dwell", KM_MISS, 0, 0.3408}, /* worst 0.2840 */
   {"size_1h_1z_b20", "k'_cp", KM_MISS, 0, 0.1780}, /* worst 0.1483 */
   {"size_1h_1z_b20", "k'_dwell", KM_MISS, 0, 0.3003}, /* worst 0.2502 */
   {"size_1h_3z_b50", "k'_cp", KM_MISS, 0, 0.1665}, /* worst 0.1387 */
   {"size_1h_3z_b50", "k'_dwell", KM_MISS, 0, 0.2888}, /* worst 0.2406 */
   {"size_1h_3z_b50", "u_hold_pred", KM_MISS, 0, 0.1202}, /* worst 0.1001 */
   {"size_3h_3z_b20", "k'_dwell", KM_MISS, 0, 0.2409}, /* worst 0.2007 */
   {"size_3h_3z_b20", "u_hold_pred", KM_MISS, 0, 0.1698}, /* worst 0.1414 */
   {"size_3h_3z_b50", "u_hold_pred", KM_MISS, 0, 0.2068}, /* worst 0.1723 */
   {"size_3h_3z_b50", "L_tangent", KM_MISS, 1, 1.3416}, /* worst 1.1179 */
   {"size_3h_3z_pwr0p7", "k'_dwell", KM_MISS, 0, 0.2848}, /* worst 0.2373 */
   {"size_3h_3z_pwr0p7", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"size_3h_3z_pwr0p7", "Tu_c", KM_MISS, 0, 0.2119}, /* worst 0.1766 */
   {"size_3h_3z_pwr0p7", "Ku_c", KM_MISS, 0, 0.1352}, /* worst 0.1126 */
   {"size_3h_3z_pwr0p7", "Ku_vs_exact", KM_MISS, 0, 0.3351}, /* worst 0.2792 */
   {"size_3h_3z_pwr0p7", "L_tangent", KM_MISS, 1, 1.3107}, /* worst 1.0922 */
   {"size_3h_3z_pwr1p5", "k'_dwell", KM_MISS, 0, 0.1589}, /* worst 0.1324 */
   {"size_3h_3z_pwr1p5", "u_hold_pred", KM_MISS, 0, 0.2831}, /* worst 0.2359 */
   {"size_3h_3z_c0p1", "K_i", KM_MISS, 0, 0.0720}, /* worst 0.0600 */
   {"size_3h_3z_c0p1", "k'_dwell", KM_MISS, 0, 0.4595}, /* worst 0.3829 */
   {"size_3h_3z_c0p1", "u_hold_pred", KM_MISS, 0, 0.2421}, /* worst 0.2017 */
   {"size_3h_3z_c0p1", "Tu_c", KM_MISS, 0, 0.1280}, /* worst 0.1066 */
   {"size_3h_3z_c0p1", "Ku_vs_exact", KM_MISS, 0, 0.1554}, /* worst 0.1294 */
   {"size_3h_3z_c1p5", "k'_dwell", KM_MISS, 0, 0.1854}, /* worst 0.1545 */
   {"size_3h_3z_c1p5", "u_hold_pred", KM_MISS, 0, 0.2419}, /* worst 0.2016 */
   {"size_3h_3z_rad60", "K_i", KM_MISS, 0, 0.0740}, /* worst 0.0617 */
   {"size_3h_3z_rad60", "u_hold_pred", KM_MISS, 0, 0.2310}, /* worst 0.1925 */
   {"size_3h_3z_rad60", "Ku_vs_exact", KM_MISS, 0, 0.1524}, /* worst 0.1270 */
   {"size_3h_3z_rad60", "L_tangent", KM_MISS, 1, 1.3172}, /* worst 1.0976 */
   {"size_6h_3z_load3x", "refit_refused", KM_MISS, 0, 6.0000}, /* worst 5.0000 */
   {"size_6h_3z_load3x", "K_i", KM_MISS, 0, 0.0842}, /* worst 0.0701 */
   {"size_6h_3z_load3x", "k'_cp", KM_MISS, 0, 2.3431}, /* worst 1.9525 */
   {"size_6h_3z_load3x", "u_hold_pred", KM_MISS, 0, 0.8929}, /* worst 0.7441 */
   {"size_6h_3z_load3x", "Tu_c", KM_MISS, 0, 0.1347}, /* worst 0.1122 */
   {"size_6h_3z_load3x", "Ku_vs_exact", KM_MISS, 0, 0.1312}, /* worst 0.1093 */
   {"small_tau15", "k'_cp", KM_MISS, 0, 0.5559}, /* worst 0.4632 */
   {"small_tau15", "k'_dwell", KM_MISS, 0, 0.9800}, /* worst 0.8166 */
   {"small_tau15", "L_tangent", KM_MISS, -1, 1.6719}, /* worst 1.3932 */
   {"small_tau30", "k'_cp", KM_MISS, 0, 0.2854}, /* worst 0.2378 */
   {"small_tau30", "k'_dwell", KM_MISS, 0, 2.8805}, /* worst 2.4003 */
   {"small_tau30", "L_tangent", KM_MISS, -1, 1.3323}, /* worst 1.1102 */
   {"small_tau60", "k'_cp", KM_MISS, 0, 0.3096}, /* worst 0.2580 */
   {"small_tau60", "k'_dwell", KM_MISS, 0, 0.4351}, /* worst 0.3626 */
   {"small_tau30_pwr0p7", "k'_cp", KM_MISS, 0, 0.2882}, /* worst 0.2401 */
   {"small_tau30_pwr0p7", "k'_dwell", KM_MISS, 0, 2.9175}, /* worst 2.4312 */
   {"small_tau30_pwr0p7", "u_hold_pred", KM_MISS, 0, 0.1209}, /* worst 0.1007 */
   {"small_tau30_pwr1p5", "k'_cp", KM_MISS, 0, 0.2865}, /* worst 0.2387 */
   {"small_tau30_pwr1p5", "k'_dwell", KM_MISS, 0, 2.9174}, /* worst 2.4311 */
   {"small_tau30_pwr1p5", "L_tangent", KM_MISS, -1, 1.3753}, /* worst 1.1460 */
   {"small_tau60_pwr0p7", "k'_cp", KM_MISS, 0, 0.3091}, /* worst 0.2576 */
   {"small_tau60_pwr0p7", "k'_dwell", KM_MISS, 0, 0.6598}, /* worst 0.5498 */
   {"small_tau60_pwr1p5", "k'_cp", KM_MISS, 0, 0.3101}, /* worst 0.2583 */
   {"small_tau60_pwr1p5", "k'_dwell", KM_MISS, 0, 0.4351}, /* worst 0.3625 */
   {"small_tau15_b20", "k'_cp", KM_MISS, 0, 0.9665}, /* worst 0.8053 */
   {"small_tau15_b20", "k'_dwell", KM_MISS, 0, 0.8235}, /* worst 0.6862 */
   {"small_tau15_b20", "u_hold_pred", KM_MISS, 0, 0.2842}, /* worst 0.2368 */
   {"small_tau15_b20", "L_tangent", KM_MISS, -1, 1.8265}, /* worst 1.5221 */
   {"small_tau15_b20", "relay_ran", KM_MISS, 0, 1.2000}, /* worst 1.0000 */
   {"small_tau30_b50", "k'_cp", KM_MISS, 0, 0.5372}, /* worst 0.4477 */
   {"small_tau30_b50", "k'_dwell", KM_MISS, 0, 0.6260}, /* worst 0.5216 */
   {"small_tau30_b50", "u_hold_pred", KM_MISS, 0, 0.1501}, /* worst 0.1250 */
   {"small_tau30_b50", "L_tangent", KM_MISS, -1, 1.3173}, /* worst 1.0977 */
   {"big_uncoupled", "k'_dwell", KM_MISS, 0, 0.1872}, /* worst 0.1560 */
   {"big_uncoupled", "u_hold_pred", KM_MISS, 0, 0.2436}, /* worst 0.2030 */
   {"big_rad30", "k'_dwell", KM_MISS, 0, 0.1871}, /* worst 0.1559 */
   {"big_rad30", "u_hold_pred", KM_MISS, 0, 0.2435}, /* worst 0.2029 */
   {"big_rad60", "K_i", KM_MISS, 0, 0.0745}, /* worst 0.0621 */
   {"big_rad60", "u_hold_pred", KM_MISS, 0, 0.2329}, /* worst 0.1941 */
   {"big_rad60", "Ku_vs_exact", KM_MISS, 0, 0.1513}, /* worst 0.1260 */
   {"big_rad60", "L_tangent", KM_MISS, 1, 1.3177}, /* worst 1.0981 */
   {"big_coupling_weak", "k'_dwell", KM_MISS, 0, 0.1872}, /* worst 0.1560 */
   {"big_coupling_weak", "u_hold_pred", KM_MISS, 0, 0.2436}, /* worst 0.2030 */
   {"big_coupling_medium", "k'_dwell", KM_MISS, 0, 0.1871}, /* worst 0.1559 */
   {"big_coupling_medium", "u_hold_pred", KM_MISS, 0, 0.2435}, /* worst 0.2029 */
   {"big_coupling_strong", "k'_dwell", KM_MISS, 0, 0.1873}, /* worst 0.1560 */
   {"big_coupling_strong", "u_hold_pred", KM_MISS, 0, 0.2435}, /* worst 0.2029 */
   {"big_coupling_vstrong", "k'_dwell", KM_MISS, 0, 0.1902}, /* worst 0.1585 */
   {"big_coupling_vstrong", "u_hold_pred", KM_MISS, 0, 0.2436}, /* worst 0.2030 */
   {"big_coupling_vstrong", "L_tangent", KM_MISS, 1, 1.2272}, /* worst 1.0227 */
   {"big_underpowered_top", "k'_dwell", KM_MISS, 0, 0.3244}, /* worst 0.2703 */
   {"big_underpowered_top", "u_hold_pred", KM_MISS, 0, 0.2113}, /* worst 0.1761 */
   {"big_underpowered_top", "L_tangent", KM_MISS, 1, 1.2473}, /* worst 1.0394 */
   {"big_uneven_power70", "k'_dwell", KM_MISS, 0, 0.2232}, /* worst 0.1860 */
   {"big_uneven_power70", "u_hold_pred", KM_MISS, 0, 0.2096}, /* worst 0.1747 */
   {"big_uneven_power70", "L_tangent", KM_MISS, 1, 1.2477}, /* worst 1.0397 */
   {"big_top_loss_x1p5", "k'_dwell", KM_MISS, 0, 0.5122}, /* worst 0.4268 */
   {"big_top_loss_x1p5", "u_hold_pred", KM_MISS, 0, 0.2524}, /* worst 0.2103 */
   {"big_dead_time_x2", "u_hold_pred", KM_MISS, 0, 0.2322}, /* worst 0.1935 */
   {"big_load_1x", "k'_dwell", KM_MISS, 0, 0.1871}, /* worst 0.1559 */
   {"big_load_1x", "u_hold_pred", KM_MISS, 0, 0.2435}, /* worst 0.2029 */
   {"big_load_1p5x", "K_i", KM_MISS, 0, 0.0711}, /* worst 0.0592 */
   {"big_load_1p5x", "u_hold_pred", KM_MISS, 0, 0.2934}, /* worst 0.2444 */
   {"big_load_3x", "refit_refused", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"big_load_3x", "k'_dwell", KM_MISS, 0, 0.3069}, /* worst 0.2557 */
   {"big_load_3x", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"hold_0p70", "k'_dwell", KM_MISS, 0, 0.4370}, /* worst 0.3642 */
   {"hold_0p70", "L_tangent", KM_MISS, 1, 1.2771}, /* worst 1.0642 */
   {"hold_0p80", "k'_dwell", KM_MISS, 0, 0.2741}, /* worst 0.2284 */
   {"hold_0p80", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"hold_0p80", "Tu_c", KM_MISS, 0, 0.1342}, /* worst 0.1118 */
   {"hold_0p80", "Ku_vs_exact", KM_MISS, 0, 0.1729}, /* worst 0.1441 */
   {"hold_0p80", "L_tangent", KM_MISS, 1, 1.3070}, /* worst 1.0892 */
   {"hold_0p86", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"hold_0p86", "Tu_c", KM_MISS, 0, 0.2750}, /* worst 0.2291 */
   {"hold_0p86", "Ku_vs_exact", KM_MISS, 0, 0.5259}, /* worst 0.4382 */
   {"hold_0p86", "L_tangent", KM_MISS, 1, 1.3223}, /* worst 1.1019 */
   {"hold_0p90", "hr_early", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"hold_0p90", "hr_late", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"hold_0p90", "Tu_c", KM_MISS, 0, 0.2170}, /* worst 0.1808 */
   {"hold_0p90", "Ku_vs_exact", KM_MISS, 0, 0.3472}, /* worst 0.2893 */
   {"hold_0p90", "L_tangent", KM_MISS, 1, 1.3314}, /* worst 1.1094 */
   {"hold_0p94", "hr_late", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"hold_0p94", "refit_refused", KM_MISS, 0, 3.0000}, /* worst 2.0000 */
   {"hold_0p94", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"hold_0p94", "Tu_c", KM_MISS, 0, 0.1960}, /* worst 0.1633 */
   {"hold_0p94", "Ku_c", KM_MISS, 0, 0.1216}, /* worst 0.1013 */
   {"hold_0p94", "Ku_vs_exact", KM_MISS, 0, 0.2711}, /* worst 0.2259 */
   {"hold_0p94", "L_tangent", KM_MISS, 1, 1.3427}, /* worst 1.1189 */
   {"hold_0p94", "relay_centred", KM_MISS, 0, 1.2000}, /* worst 1.0000 */
   {"hold_1p10", "hr_early", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"hold_1p10", "hr_late", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"hold_1p10", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"hold_1p10", "Tu_c", KM_MISS, 0, 0.2793}, /* worst 0.2327 */
   {"hold_1p10", "Ku_vs_exact", KM_MISS, 0, 0.4723}, /* worst 0.3935 */
   {"hold_1p10", "L_tangent", KM_MISS, 1, 1.4648}, /* worst 1.2207 */
   {"hold_1p20", "refit_refused", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"hold_1p20", "k'_cp", KM_MISS, 0, 0.1967}, /* worst 0.1639 */
   {"hold_1p20", "Tu_c", KM_MISS, 0, 0.3041}, /* worst 0.2534 */
   {"hold_1p20", "Ku_c", KM_MISS, 0, 0.1406}, /* worst 0.1171 */
   {"hold_1p20", "L_i", KM_MISS, 0, 1.2347}, /* worst 1.0289 */
   {"hold_1p20", "Ku_vs_exact", KM_MISS, 0, 0.5721}, /* worst 0.4767 */
   {"hold_1p20", "L_tangent", KM_MISS, 1, 1.5005}, /* worst 1.2504 */
   {"hold_1p50", "cp_deferred_stop", KM_MISS, 0, 3.0000}, /* worst 2.0000 */
   {"hold_1p50", "hr_over", KM_MISS, 0, 3.0000}, /* worst 2.0000 */
   {"hold_1p50", "L_tangent", KM_MISS, 1, 1.4780}, /* worst 1.2317 */
   {"hold_1p10_6h", "hr_early", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"hold_1p10_6h", "refit_refused", KM_MISS, 0, 6.0000}, /* worst 5.0000 */
   {"hold_1p10_6h", "K_i", KM_MISS, 0, 0.0989}, /* worst 0.0824 */
   {"hold_1p10_6h", "u_hold_pred", KM_MISS, 0, 0.1581}, /* worst 0.1317 */
   {"hold_1p10_6h", "Tu_c", KM_MISS, 0, 0.5334}, /* worst 0.4445 */
   {"hold_1p10_6h", "L_i", KM_MISS, 0, 2.2666}, /* worst 1.8888 */
   {"hold_1p10_6h", "Ku_vs_exact", KM_MISS, 0, 1.3139}, /* worst 1.0948 */
   {"hold_1p10_6h", "L_tangent", KM_MISS, 1, 1.7215}, /* worst 1.4345 */
   {"asym_1p10", "refit_refused", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"asym_1p10", "K_i", KM_MISS, 0, 0.0633}, /* worst 0.0527 */
   {"asym_1p10", "k'_dwell", KM_MISS, 0, 0.5311}, /* worst 0.4425 */
   {"asym_1p10", "L_tangent", KM_MISS, 1, 1.3006}, /* worst 1.0838 */
   {"asym_1p10", "relay_ran", KM_MISS, 0, 1.2000}, /* worst 1.0000 */
   {"asym_1p30", "hr_late", KM_MISS, 0, 3.0000}, /* worst 2.0000 */
   {"asym_1p30", "refit_refused", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"asym_1p30", "k'_dwell", KM_MISS, 0, 0.5272}, /* worst 0.4393 */
   {"asym_1p30", "u_hold_pred", KM_NOMEAS, 0, 0.0},
   {"asym_1p30", "L_tangent", KM_MISS, 1, 1.4079}, /* worst 1.1732 */
   {"asym_1p30", "relay_ran", KM_MISS, 0, 1.2000}, /* worst 1.0000 */
   {"asym_1p10_6h", "hr_early", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"asym_1p10_6h", "hr_late", KM_MISS, 0, 2.0000}, /* worst 1.0000 */
   {"asym_1p10_6h", "refit_refused", KM_MISS, 0, 4.0000}, /* worst 3.0000 */
   {"asym_1p10_6h", "K_i", KM_MISS, 0, 0.0687}, /* worst 0.0572 */
   {"asym_1p10_6h", "w_i", KM_MISS, 0, 0.0433}, /* worst 0.0360 */
   {"asym_1p10_6h", "k'_dwell", KM_MISS, 0, 0.7411}, /* worst 0.6175 */
   {"asym_1p10_6h", "Tu_c", KM_MISS, 0, 0.2428}, /* worst 0.2023 */
   {"asym_1p10_6h", "L_i", KM_MISS, 0, 2.0823}, /* worst 1.7352 */
   {"asym_1p10_6h", "Ku_vs_exact", KM_MISS, 0, 0.2687}, /* worst 0.2239 */
   {"asym_1p10_6h", "L_tangent", KM_MISS, 1, 1.6026}, /* worst 1.3354 */
    {NULL, NULL, KM_MISS, 0, 0.0},
};

typedef struct { int fail_gates; bool report_only; const known_miss_t *tab; } totals_t;

static const known_miss_t *find_km(const totals_t *tot, const char *preset, const char *metric)
{
    for (size_t i = 0; tot->tab[i].preset; i++)
        if (!strcmp(tot->tab[i].preset, preset) && !strcmp(tot->tab[i].metric, metric)) return &tot->tab[i];
    return NULL;
}

typedef struct { double lo, hi, sum; int n, bad; } stat_t;
static void stat_add(stat_t *s, double v, double limit)
{
    if (!isfinite(v)) return;
    if (s->n == 0) s->lo = s->hi = v;
    if (v < s->lo) s->lo = v;
    if (v > s->hi) s->hi = v;
    s->sum += v, s->n++;
    if (v > limit) s->bad++;
}

typedef struct {
    stat_t tu_sp, ku_sp, ku_raw, tu_sp_ref, ku_sp_ref, tu_raw_ref, ku_raw_ref, k_sgn, relay_miss, centre_miss, kcold, m2sp, upred_lit, kp_lit, tu_raw, ku_exact, k, w, kp_cp, kp_dw, upred, tu, ku, l, ltan_own, ltan_sgn, ltan_tr, k60, k60p, kcmd, bias, m2k, hilo, fac, ramp, terr, urun, climb, kpa;
    int hr_n, hr_fired, hr_nok, hr_early, hr_late, hr_over, hr_unholdable, fit_failed;
    int ran, reached, soaked, stopped, relay, relay_skipped, m2, m2_settled;
    int test_stop, cp_nopred, cp_conv, cp_unconv, plan_unconv, false_stop, deferred_stop, refused, kp_meas, kp_sat, kp_nocurve, kp_none, ltan_runs;
    double dwell_sum, ltan_abs;
    int centre_bad;
} agg_t;

static void agg_add(agg_t *a, const res_t *r)
{
    if (!r->ran) return;
    if (r->m2_ran) {
        a->m2++;
        stat_add(&a->m2sp, r->m2_spread_c, 1e9);
        if (r->m2_settled) { a->m2_settled++; stat_add(&a->m2k, r->m2_k_err, 0.05); }
        return;
    }
    a->ran++;
    if (r->cp_stop) a->stopped++;
    if (r->test_stop) a->test_stop++;
    stat_add(&a->kcold, r->kcold_err, 1e9);
    if (r->reached_cp) { r->cp_conv ? a->cp_conv++ : a->cp_unconv++; }
    if (r->plan_unconverged) a->plan_unconv++;
    if (r->cp_nopred) a->cp_nopred++;
    if (r->false_stop) a->false_stop++;
    if (r->deferred_stop) a->deferred_stop++;
    if (r->fit_failed) a->fit_failed++;
    if (r->reached_cp && isfinite(r->t_chosen)) { /* the headroom detector's outcome: where T_test ended up against the true highest T with hold <= 0.85 */
        a->hr_n++, a->hr_fired += r->hr_fired, a->hr_nok += r->hr_nok;
        stat_add(&a->terr, r->t_err, 1e9);
        stat_add(&a->climb, r->climb_min, 1e9);
        if (r->t_err < -HR_TOL_C) a->hr_early++;                   /* stopped short: the kiln could have gone on at hold <= 0.85 */
        if (r->t_err > HR_TOL_C) a->hr_late++;                     /* went past it: the hold at T_test is over 0.85 */
        if (!r->cp_stop && r->u_true_max > AAZ_SAT_DUTY) a->hr_over++; /* saturated at the chosen T_test (relay skipped); a correct checkpoint stop is not a miss */
        if (r->u_true_max > 1.0) a->hr_unholdable++;               /* cannot be held at all */
    }
    if (r->reached_test) stat_add(&a->urun, r->u_true_max, 1e9);
    stat_add(&a->kpa, r->kp_anch_err, 1e9);
    if (r->reached_test) a->reached++;
    if (r->soaked_all) a->soaked++, a->dwell_sum += r->dwell_min;
    if (r->reached_cp) {
        if (r->kp_cp_state == 1) a->kp_meas++;
        else if (r->kp_cp_state == 3) a->kp_sat++;
        else if (r->kp_cp_state == 4) a->kp_nocurve++;
        else a->kp_none++;
    }
    if (r->reached_test && r->soaked_all) {
        stat_add(&a->k, r->k_err, 0.05);
        stat_add(&a->k_sgn, r->k_sgn, 1e9);
        stat_add(&a->w, r->w_err, 0.03);
        stat_add(&a->kp_dw, r->kp_dw_err, 0.10);
    }
    if (r->reached_test) stat_add(&a->upred, r->upred_err, 0.10);
    stat_add(&a->upred_lit, r->upred_lit_err, 1e9);
    stat_add(&a->kp_lit, r->kp_lit_err, 1e9);
    if (r->reached_cp) stat_add(&a->kp_cp, r->kp_cp_err, 0.10);
    stat_add(&a->k60, r->k_err_60, 0.05);
    stat_add(&a->k60p, r->k_err_60_prior, 0.05);
    stat_add(&a->kcmd, r->k_err_cmd, 0.05);
    stat_add(&a->ltan_own, r->l_tan_err_own, 1.0);
    stat_add(&a->ltan_sgn, r->l_tan_sgn, 1e9);
    if (r->l_tan_n > 0 && isfinite(r->l_tan_abs)) a->ltan_abs += r->l_tan_abs, a->ltan_runs++;
    stat_add(&a->ltan_tr, r->l_tan_err_transport, 1.0);
    stat_add(&a->fac, r->fac_err, 1e9);
    stat_add(&a->ramp, r->ramp_cph, 1e9);
    if (r->relay_skipped) a->relay_skipped++;
    if (r->reached_test && !r->relay_skipped) stat_add(&a->relay_miss, r->relay_ran ? 0.0 : 1.0, 0.5);
    if (r->relay_ran) stat_add(&a->centre_miss, r->centre_ok ? 0.0 : 1.0, 0.5);
    if (r->relay_ran) {
        a->relay++;
        if (!r->centre_ok) a->centre_bad++;
        stat_add(&a->tu, r->tu_err, 0.10);
        stat_add(&a->tu_raw, r->tu_raw_err, 1e9);
        stat_add(&a->ku_exact, r->ku_exact_err, 0.10); /* the matched Ku S4 will use: within 10% of the exact ultimate gain */
        stat_add(&a->ku, r->ku_err, 0.10);
        stat_add(&a->tu_sp, r->tu_sp_err, 1e9), stat_add(&a->ku_sp, r->ku_sp_err, 1e9), stat_add(&a->ku_raw, r->ku_raw_err, 1e9);
        if (r->refit_refused) a->refused++, stat_add(&a->tu_sp_ref, r->tu_sp_err, 1e9), stat_add(&a->ku_sp_ref, r->ku_sp_err, 1e9), stat_add(&a->tu_raw_ref, r->tu_raw_err, 1e9), stat_add(&a->ku_raw_ref, r->ku_raw_err, 1e9);
        stat_add(&a->l, r->l_err_own, 1.0);
        stat_add(&a->bias, fabs(r->ku_df_bias), 1e9);
        stat_add(&a->hilo, r->hi_over_lo, 1e9);
    }
}

static void print_stat(const char *n, const stat_t *s, double lim)
{
    if (!s->n) { printf(" %s -", n); return; }
    printf(" %s %.3f[%.3f..%.3f]/%.2f%s", n, s->sum / s->n, s->lo, s->hi, lim, s->bad ? "!" : "");
}

static bool is_count_metric(const char *m)
{
    static const char *const names[] = {"cp_false_stop", "cp_deferred_stop", "hr_early", "hr_late", "hr_over", "hr_unholdable", "refit_refused", "fit_failed", NULL};
    for (int i = 0; names[i]; i++) if (!strcmp(m, names[i])) return true;
    return false;
}

/* required: the metric must have samples (a gate with no samples is a silent skip) unless the table says NOMEAS */
static void check_gate(const char *preset, const char *metric, const stat_t *s, const stat_t *sgn, bool required, totals_t *tot)
{
    if (tot->report_only) return;
    char msg[200];
    if (getenv("KILN_SIM_GEN")) { /* print the table entries the current numbers need, instead of checking */
        const char *tn = tot->tab == k_miss ? "k_miss" : "k_miss_noct";
        if (!s->n) { if (required) printf("GEN %s    {\"%s\", \"%s\", KM_NOMEAS, 0, 0.0},\n", tn, preset, metric); }
        else if (s->bad > 0) {
            int sg = 0;
            if (sgn && sgn->n) { double hi = sgn->hi, lo = -sgn->lo; sg = hi >= lo ? 1 : -1; }
            /* a count (limit 0, whole numbers over <= N_SEEDS seeds): 1.2 x of at most 5 is 6, a bound that can never fail; use measured + 1 */
            double bnd = is_count_metric(metric) ? s->hi + 1.0 : ceil(s->hi * 1.2 * 10000.0) / 10000.0;
            printf("GEN %s    {\"%s\", \"%s\", KM_MISS, %d, %.4f}, /* worst %.4f */\n", tn, preset, metric, sg, bnd, s->hi);
        }
        return;
    }
    const known_miss_t *km = find_km(tot, preset, metric);
    if (km && km->kind == KM_NOMEAS) {
        snprintf(msg, sizeof msg, "%s %s: reported not measured (known) and must stay so (remove the table entry when it measures)", preset, metric);
        TEST_CHECK(s->n == 0, msg);
    } else if (km) {
        snprintf(msg, sizeof msg, "known miss %s/%s must still miss (remove the table entry when it passes)", preset, metric);
        TEST_CHECK(s->bad > 0, msg);
        snprintf(msg, sizeof msg, "known miss %s/%s stays within its upper bound (worst %.4f, bound %.4f = 1.2 x the measured worst, a count: measured + 1)", preset, metric, s->hi, km->bound);
        TEST_CHECK(s->hi <= km->bound, msg);
        if (km->sign && sgn && sgn->n) {
            double over = km->sign > 0 ? sgn->hi : -sgn->lo, other = km->sign > 0 ? -sgn->lo : sgn->hi;
            snprintf(msg, sizeof msg, "%s %s: sign %s (worst %.2f gates), other side %.2f within one gate", preset, metric,
                     km->sign > 0 ? "conservative" : "aggressive", over, other);
            TEST_CHECK(other < 1.0 && over > 0.0, msg);
        }
    } else if (!s->n) {
        snprintf(msg, sizeof msg, "%s %s has samples (a gate with no samples is a silent skip; add a NOMEAS table entry if intended)", preset, metric);
        TEST_CHECK(!required, msg);
    } else {
        snprintf(msg, sizeof msg, "%s %s within its 7.2 gate on every seed (worst %.4f)", preset, metric, s->hi);
        TEST_CHECK(s->bad == 0, msg);
    }
}

/* The detector's outcome pooled over the sweep (the categories of the S2c research summary): per supply case, "nominal" kilns (the true limit is
 * the nominal T_test: any stop more than 20 C short is a FALSE TRIGGER), hold-limited fast/medium kilns and the 6 h hold-limited kilns. */
typedef struct { int n, early, late; double sabs, ssum, hmax; } sum_cat_t;
static sum_cat_t g_sum[2][3];
static int g_sum_false_trig[2], g_sum_runs[2], g_sum_nan[2]; /* g_sum_nan: runs (hold_1p50 excepted: unholdable by design) with no finite T_test error */
static void sum_add(ct_mode_t ct, const char *name, const truth_t *tr, const res_t *r)
{
    const int c = ct == CT_MODEL ? 0 : 1;
    g_sum_runs[c]++;
    if (!strcmp(name, "hold_1p50")) return;
    if (!isfinite(r->t_err)) { g_sum_nan[c]++; return; } /* a run with no T_test outcome is counted, never silently dropped (gated to zero) */
    int cat = -1;
    if (fabs(tr->t_star - tr->t_nom) < 0.5) { if (r->t_err < -HR_TOL_C) g_sum_false_trig[c]++; return; }
    if (tr->t_star < tr->t_nom - 0.5) cat = (!strcmp(name, "hold_1p10_6h") || !strcmp(name, "asym_1p10_6h")) ? 2 : 1;
    if (cat < 0) return;
    sum_cat_t *k = &g_sum[c][cat];
    k->n++, k->sabs += fabs(r->t_err), k->ssum += r->t_err;
    if (r->t_err < -HR_TOL_C) k->early++;
    if (r->t_err > HR_TOL_C) k->late++;
    if (isfinite(r->u_true_max) && r->u_true_max > k->hmax) k->hmax = r->u_true_max;
}

static const char *hr_kind_name(void) { return g_det_b ? "b-prime:grey-box" : g_hr.kind == AAZ_HR_HOLD_EST ? "i:hold_est" : g_hr.kind == AAZ_HR_SAT_DUTY ? "ii:sat_duty" : "iii:rate_short"; }

static agg_t sweep_preset(const char *name, const sim_kiln_cfg_t *cfg, trace_t *trace, bool table, bool do_m2, ct_mode_t ct, totals_t *tot)
{
    agg_t a;
    memset(&a, 0, sizeof(a));
    truth_t tr;
    char msg[200];
    if (getenv("KILN_SIM_ONLY") && !strstr(name, getenv("KILN_SIM_ONLY"))) return a; /* measurement only: a name filter */
    snprintf(msg, sizeof msg, "%s: truth builds", name);
    bool ok = truth_build(cfg, &tr);
    TEST_CHECK(ok, msg);
    if (!ok) return a;
    opt_t opt = {0.02, true, do_m2, true, ct};
    for (uint32_t s = getenv("KILN_SIM_SEED0") ? (uint32_t)atoi(getenv("KILN_SIM_SEED0")) : 1; s <= (getenv("KILN_SIM_SEED1") ? (uint32_t)atoi(getenv("KILN_SIM_SEED1")) : N_SEEDS); s++) {
        res_t r;
        g_ctx_ct = ct == CT_MODEL ? "CT" : "NOCT", g_ctx_name = name, g_ctx_seed = (unsigned)s;
        run_scenario(cfg, &tr, s, &opt, trace, &r);
        sum_add(ct, name, &tr, &r);
        if (getenv("KILN_SIM_KRS")) /* one line per run, the format of the S2c research summary (summ.py) */
            printf("KRS %s %s %u tstar %.1f tnom %.1f cpmax %.3f cpstop %d conv %d fired %d test %d teststop %d terr %.1f utrue %.3f soaked %d relay %d skip %d kperr %.3f climb %.0f extra %.0f metric %.3f kuex %.4f tuc %.4f reld %.4f rela %.2f\n", ct == CT_MODEL ? "CT" : "NOCT", name, (unsigned)s, tr.t_star, tr.t_nom, tr.u_cp_max, r.cp_stop, r.cp_conv, r.hr_fired, r.reached_test, r.test_stop, r.t_err, r.u_true_max, r.soaked_all, r.relay_ran, r.relay_skipped, r.kp_anch_err, r.climb_min, 0.0, r.hr_metric, r.ku_exact_err, r.tu_err, r.relay_d, r.relay_a);
        if (getenv("KILN_SIM_SEEDS"))
            printf("S2A   %s seed %u: cp %d conv %d stop %d unconv %d test %d soaked %d relay %d skip %d n %d ramp %.0f kp %d facerr %.4f\n", name, (unsigned)s, r.reached_cp, r.cp_conv, r.cp_stop,
                   r.plan_unconverged, r.reached_test, r.soaked_all, r.relay_ran, r.relay_skipped, trace->n, r.ramp_cph, r.kp_cp_state, r.fac_err);
        agg_add(&a, &r);
        if (do_m2) { res_t m; nan_res(&m); run_m2(cfg, &tr, s, trace, &m); agg_add(&a, &m); }
    }
    double umax = 0.0; /* the true hold at the NOMINAL T_test (the preset's name for it) */
    for (int i = 0; i < tr.nz; i++) if (tr.u_hold[i] > umax) umax = tr.u_hold[i];
    if (table) {
        printf("S2A %-22s u_nom %.2f T* %.0f ran %d cp_stop %d test %d soaked %d dwell %.0fmin relay %d skipped %d cp_conv %d/%d kp meas %d sat %d nocurve %d false_stop %d deferred_stop %d refused %d fit_failed %d\n", name, umax, tr.t_star, a.ran,
               a.stopped, a.reached, a.soaked, a.soaked ? a.dwell_sum / a.soaked : 0.0, a.relay, a.relay_skipped, a.cp_conv, a.cp_conv + a.cp_unconv, a.kp_meas, a.kp_sat, a.kp_nocurve,
               a.false_stop, a.deferred_stop, a.refused, a.fit_failed);
        printf("S2A  HR %s fired %d/%d (no k' %d) early %d late %d over0.95 %d unholdable %d", hr_kind_name(), a.hr_fired, a.hr_n, a.hr_nok, a.hr_early, a.hr_late, a.hr_over, a.hr_unholdable);
        print_stat("T-T*", &a.terr, 1e9), print_stat("hold@T", &a.urun, 1e9), print_stat("climb_min", &a.climb, 1e9), print_stat("kp_anchor_err", &a.kpa, 1e9);
        printf("\n");
        printf("S2A  ");
        print_stat("K", &a.k, 0.05), print_stat("Ksgn", &a.k_sgn, 1e9), print_stat("w", &a.w, 0.03), print_stat("kp_cp", &a.kp_cp, 0.10), print_stat("kp_dw", &a.kp_dw, 0.10);
        print_stat("upred", &a.upred, 0.10), print_stat("Tu", &a.tu, 0.10), print_stat("Ku", &a.ku, 0.10), print_stat("L", &a.l, 1.0);
        printf("\nS2A  ");
        print_stat("Ltan/own", &a.ltan_own, 1.0), print_stat("Ltan_sgn", &a.ltan_sgn, 1e9), print_stat("Ltan/transp", &a.ltan_tr, 1.0), print_stat("K@60", &a.k60, 0.05);
        print_stat("K@60+prior", &a.k60p, 0.05), print_stat("K(cmd)", &a.kcmd, 0.05), print_stat("DFbias", &a.bias, 1e9);
        print_stat("hi/lo", &a.hilo, 1e9), print_stat("upred_lit", &a.upred_lit, 1e9), print_stat("kp_lit", &a.kp_lit, 1e9), print_stat("Tu_raw", &a.tu_raw, 1e9), print_stat("Ku_vs_exact", &a.ku_exact, 1e9);
        print_stat("fac_err", &a.fac, 1e9), print_stat("ramp_cph", &a.ramp, 1e9);
        print_stat("kcold", &a.kcold, 1e9), print_stat("Tu_sp", &a.tu_sp, 1e9), print_stat("Ku_sp", &a.ku_sp, 1e9), print_stat("Ku_raw", &a.ku_raw, 1e9);
        if (a.refused) print_stat("REF:Tu_raw", &a.tu_raw_ref, 1e9), print_stat("REF:Tu_sp", &a.tu_sp_ref, 1e9), print_stat("REF:Ku_raw", &a.ku_raw_ref, 1e9), print_stat("REF:Ku_sp", &a.ku_sp_ref, 1e9);
        printf(" Ltan %.0f s, L_u own %.0f common %.0f, transport %.0f", a.ltan_runs ? a.ltan_abs / a.ltan_runs : 0.0, (double)tr.lin.l_u_own_s[0], (double)tr.lin.l_u_common_s, tr.transport[0]);
        if (do_m2) print_stat("M2K", &a.m2k, 0.05), printf(" M2 ran %d settled %d spread %.0f..%.0f C", a.m2, a.m2_settled, a.m2sp.lo, a.m2sp.hi);
        printf("\n");
    }
    if (tot->report_only) return a;
    snprintf(msg, sizeof msg, "%s: every seed reached the test temperature or stopped at the checkpoint (ran %d reached %d stopped at cp %d at T_test %d)", name, a.ran, a.reached, a.stopped, a.test_stop);
    TEST_CHECK(a.reached + a.stopped + a.test_stop == a.ran, msg);
    {
        /* a checkpoint stop on a kiln whose true checkpoint hold is under 0.85 (an unconverged hold fit over-reads): its own counted quantity */
        stat_t sfs = {0}, sms = {0};
        stat_add(&sfs, (double)a.false_stop, 0.0), stat_add(&sms, (double)a.deferred_stop, 0.0);
        check_gate(name, "cp_false_stop", &sfs, NULL, false, tot);
        check_gate(name, "cp_deferred_stop", &sms, NULL, false, tot);
    }
    {
        /* the headroom detector (owner 2026-12-14): early / late / over-saturated counts per preset, gated like the other quantities */
        stat_t se = {0}, sl = {0}, so = {0}, su = {0}, sr = {0}, sf = {0};
        if (a.hr_n) stat_add(&se, (double)a.hr_early, 0.0), stat_add(&sl, (double)a.hr_late, 0.0), stat_add(&so, (double)a.hr_over, 0.0), stat_add(&su, (double)a.hr_unholdable, 0.0);
        if (a.relay) stat_add(&sr, (double)a.refused, 0.0), stat_add(&sf, (double)a.fit_failed, 0.0);
        check_gate(name, "hr_early", &se, NULL, false, tot);
        check_gate(name, "hr_late", &sl, NULL, false, tot);
        check_gate(name, "hr_over", &so, NULL, false, tot);
        check_gate(name, "hr_unholdable", &su, NULL, false, tot);
        check_gate(name, "refit_refused", &sr, NULL, false, tot); /* its own gated count: the flagged single-point fallback ran on this many seeds */
        check_gate(name, "fit_failed", &sf, NULL, false, tot);
    }
    snprintf(msg, sizeof msg, "%s: every seed has a k' outcome (measured %d, ramp not ramp-locked %d, no hold curve %d, none %d)", name, a.kp_meas, a.kp_sat, a.kp_nocurve, a.kp_none);
    TEST_CHECK(a.kp_none == 0, msg);
    const bool relay_expected = a.urun.n > 0 && a.urun.hi < 0.80; /* d_max >= 0.1 with margin: the relay must run on every seed */
    const bool relay_skip_expected = a.urun.n > 0 && a.urun.hi > 0.92; /* d_max < 0.1 on at least some seeds: the relay is skipped, L from the tangent */
    check_gate(name, "K_i", &a.k, NULL, a.reached > 0, tot);
    check_gate(name, "w_i", &a.w, NULL, a.reached > 0, tot);
    check_gate(name, "k'_cp", &a.kp_cp, NULL, false, tot);
    check_gate(name, "k'_dwell", &a.kp_dw, NULL, false, tot);
    check_gate(name, "u_hold_pred", &a.upred, NULL, a.reached > 0, tot);
    check_gate(name, "Tu_c", &a.tu, NULL, relay_expected && a.reached > 0, tot);
    check_gate(name, "Ku_c", &a.ku, NULL, relay_expected && a.reached > 0, tot);
    check_gate(name, "L_i", &a.l, NULL, relay_expected && a.reached > 0, tot);
    check_gate(name, "Ku_vs_exact", &a.ku_exact, NULL, relay_expected && a.reached > 0, tot);
    check_gate(name, "L_tangent", &a.ltan_own, &a.ltan_sgn, true, tot);
    check_gate(name, "M2_K", &a.m2k, NULL, false, tot);
    check_gate(name, "relay_ran", &a.relay_miss, NULL, relay_expected && a.reached > 0, tot);
    if (relay_skip_expected) {
        snprintf(msg, sizeof msg, "%s: hold %.2f: every seed that reached the dwell either skipped the relay (%d) or ran it (%d), at least one skipped, and L comes from the tangent", name, umax, a.relay_skipped, a.relay);
        TEST_CHECK(a.relay_skipped + a.relay == a.reached && a.relay_skipped > 0 && a.ltan_runs == a.ran, msg);
    }
    check_gate(name, "relay_centred", &a.centre_miss, NULL, relay_expected && a.reached > 0, tot);
    return a;
}

/* ---------- unit tests of the pure functions ---------- */
static void test_units(void)
{
    TEST_SECTION("autotune_allzones_ident units");
    rng_t rg = {12345u};
    /* exp fit: u_inf recovered, free and with a prior tau */
    {
        double y[540];
        for (int k = 0; k < 540; k++) y[k] = 0.55 + 0.30 * exp(-k * 10.0 / 2800.0) + 0.002 * rng_n(&rg);
        aaz_exp_fit_t f;
        TEST_CHECK(aaz_exp_fit(y, 540, 10.0, 0.0, &f) && rel(f.u_inf, 0.55) < 0.01, "exp fit recovers u_inf within 1%");
        TEST_CHECK(aaz_exp_fit(y, 540, 10.0, 2800.0, &f) && rel(f.u_inf, 0.55) < 0.005, "exp fit with the true tau as a prior");
        TEST_CHECK(aaz_exp_fit(y, 540, 10.0, 0.0, &f) && fabs(f.tau_s - 2800.0) / 2800.0 < 0.35, "exp fit tau within 35% at 90 min");
        TEST_CHECK(!aaz_stationary(y, 540, 10.0, 2800.0, 0.0), "a duty still decaying is not stationary");
        /* two modes: the fast one (tau 600 s) has settled, the slow one (tau 20000 s) has not. A window set from the fast mode
         * alone calls this soaked; the floor on the climb / checkpoint tau reports it not soaked. */
        double z2[540];
        for (int k = 0; k < 540; k++) z2[k] = 0.55 + 0.12 * exp(-k * 10.0 / 600.0) + 0.08 * exp(-k * 10.0 / 20000.0);
        TEST_CHECK(aaz_stationary(z2, 540, 10.0, 600.0, 0.0), "two-mode duty: the fast-mode window alone says soaked");
        TEST_CHECK(!aaz_stationary(z2, 540, 10.0, 600.0, 20000.0), "two-mode duty: a window floored on the slow tau says not soaked");
        double z[540];
        for (int k = 0; k < 540; k++) z[k] = 0.55 + 0.12 * exp(-k * 10.0 / 600.0) + 0.002 * rng_n(&rg);
        TEST_CHECK(aaz_stationary(z, 540, 10.0, 600.0, 0.0), "a settled duty is stationary");
        /* hold-curve fit: sign check, recovers a physical curve, refuses a negative beta */
        {
            double tt[600], uu[600];
            aaz_loss_t lm, truth = {2.0e-4, 6.0e-13, 20.0, 0.0, true};
            double c0;
            for (int k = 0; k < 600; k++) { tt[k] = 100.0 + 1.5 * k; uu[k] = 0.02 + aaz_loss_u(&truth, tt[k]); }
            bool okf = aaz_hold_curve_fit_offset(tt, uu, 600, 60, 20.0, &lm, &c0);
            TEST_CHECK(okf && rel(lm.alpha, 2.0e-4) < 0.05 && lm.rms < 1e-4,
                       "hold-curve fit with a free constant recovers a physical curve");
            for (int k = 0; k < 600; k++) uu[k] = 0.9 - 2.0e-4 * (tt[k] - 20.0) - 3.0e-13 * (pow(tt[k] + 273.15, 4.0) - pow(293.15, 4.0));
            TEST_CHECK(!aaz_hold_curve_fit_offset(tt, uu, 600, 60, 20.0, &lm, &c0), "hold-curve fit refuses a negative loss coefficient (sign check)");
        }
        TEST_CHECK(aaz_exp_fit_converged(z, 540, 60, 10.0, 0.02, NULL), "successive fits agree on a settled hold");
    }
    /* loss model: two-point exactness, anchor, mismatch flag */
    {
        aaz_loss_t m;
        double a = 3.0e-4, b = 1.2e-12;
        aaz_loss_t t = {a, b, 20.0, 0.0, true};
        TEST_CHECK(aaz_loss_two_point(20.0, 800.0, aaz_loss_u(&t, 800.0), 1100.0, aaz_loss_u(&t, 1100.0), &m) &&
                       rel(m.alpha, a) < 1e-6 && rel(m.beta, b) < 1e-6,
                   "two-point loss model recovers alpha and beta exactly");
        TEST_CHECK(rel(1.0 / aaz_loss_du_dt(&m, 1100.0), 1.0 / aaz_loss_du_dt(&t, 1100.0)) < 1e-6, "incremental gain from the loss model");
        aaz_loss_t s = t;
        TEST_CHECK(aaz_loss_anchor(&s, 800.0, 2.0 * aaz_loss_u(&t, 800.0)) && rel(aaz_loss_u(&s, 1100.0), 2.0 * aaz_loss_u(&t, 1100.0)) < 1e-9,
                   "anchoring rescales the curve through the soaked point");
        TEST_CHECK(!aaz_mismatch_flag(0.50, 0.55) && aaz_mismatch_flag(0.50, 0.60), "model mismatch flag at 15%");
        TEST_CHECK(aaz_mismatch_flag(NAN, 0.55) && aaz_mismatch_flag(0.5, NAN) && aaz_mismatch_flag(0.5, 0.0), "model mismatch flag: NaN or zero measured fails closed (flagged)");
        TEST_CHECK(!aaz_loss_two_point(20.0, 800.0, 0.3, 1100.0, 0.2, &m), "two-point refit refuses a negative loss coefficient");
    }
    /* checkpoint plan (owner 2026-12-14, find it while climbing): stop only when the MEASURED checkpoint hold is already at or over 0.85,
     * or the run estimate is over the cap; unconverged is flagged; NaN fails closed */
    {
        aaz_cp_plan_t p;
        double u1[3] = {0.5, 0.6, 0.7}, u2[3] = {0.5, 0.84, 0.7}, u3[3] = {0.5, 0.85, 0.7}, u4[3] = {0.5, 1.2, 0.7};
        aaz_checkpoint_plan(u1, 3, 100.0, 1000.0, true, &p);
        TEST_CHECK(!p.stop && !p.unconverged && p.worst_zone == 2, "checkpoint plan: healthy kiln continues");
        aaz_checkpoint_plan(u2, 3, 100.0, 1000.0, true, &p);
        TEST_CHECK(!p.stop, "checkpoint plan: a measured hold of 0.84 keeps climbing (headroom left)");
        aaz_checkpoint_plan(u3, 3, 100.0, 1000.0, true, &p);
        TEST_CHECK(p.stop && p.worst_zone == 1, "checkpoint plan: a measured hold of 0.85 has no headroom: stop at the checkpoint");
        aaz_checkpoint_plan(u4, 3, 100.0, 1000.0, false, &p);
        TEST_CHECK(!p.stop && p.unconverged, "checkpoint plan: an unconverged hold over 0.85 is flagged and never stops (owner)");
        aaz_checkpoint_plan(u4, 3, 2000.0, 1000.0, false, &p);
        TEST_CHECK(p.stop && p.unconverged, "checkpoint plan: an unconverged hold still stops on an over-cap run estimate");
        aaz_checkpoint_plan(u1, 3, 2000.0, 1000.0, true, &p);
        TEST_CHECK(p.stop, "checkpoint plan: estimate over the cap stops");
        double un[3] = {0.5, NAN, 0.7};
        aaz_checkpoint_plan(un, 3, 100.0, 1000.0, true, &p);
        TEST_CHECK(p.stop, "checkpoint plan: a NaN measurement fails closed (stop)");
        aaz_checkpoint_plan(un, 3, 100.0, 1000.0, false, &p);
        TEST_CHECK(p.stop, "checkpoint plan: a NaN measurement stops even on an unconverged hold");
        aaz_checkpoint_plan(u1, 0, 100.0, 1000.0, true, &p);
        TEST_CHECK(p.stop, "checkpoint plan: no zones fails closed (stop)");
        aaz_checkpoint_plan(NULL, 3, 100.0, 1000.0, true, &p);
        TEST_CHECK(p.stop, "checkpoint plan: a NULL measurement array fails closed (stop)");
    }
    /* headroom detector: the three candidates on synthetic windows (10 min at 10 s) */
    {
        enum { N = 60 };
        double T[N], ud[N], uc[N];
        const double k = 0.04; /* k' C/s per duty */
        for (int j = 0; j < N; j++) T[j] = 800.0 + 0.04 * (j + 1); /* 0.04 C per 10 s sample = 0.004 C/s */
        double r = aaz_ls_slope(T, N, 10.0);
        aaz_hr_cfg_t cfg = {AAZ_HR_HOLD_EST, AAZ_HEADROOM_DUTY, AAZ_SAT_DUTY, 0.7};
        double m;
        /* u_hold_est = mean(u) - r/k': mean duty 0.80 with r/k' = 0.004/0.0004 = 0.1 gives 0.70 (headroom) and 0.95 gives 0.85 (gone) */
        for (int j = 0; j < N; j++) ud[j] = uc[j] = 0.80;
        TEST_CHECK(fabs(r - 0.004) < 1e-9, "synthetic window slope");
        TEST_CHECK(!aaz_headroom_gone(&cfg, T, ud, uc, N, 10.0, k, 0.004, &m) && fabs(m - 0.70) < 1e-9, "headroom (i): duty 0.80 at r/k' 0.10 is a hold of 0.70, not gone");
        for (int j = 0; j < N; j++) ud[j] = uc[j] = 0.95;
        TEST_CHECK(aaz_headroom_gone(&cfg, T, ud, uc, N, 10.0, k, 0.004, &m) && fabs(m - 0.85) < 1e-9, "headroom (i): duty 0.95 at r/k' 0.10 is a hold of 0.85: gone");
        TEST_CHECK(!aaz_headroom_gone(&cfg, T, ud, uc, N, 10.0, k * 0.5, 0.004, &m) && fabs(m - 0.75) < 1e-9, "headroom (i): a smaller k' means a larger r/k' (lower hold estimate)");
        cfg.kind = AAZ_HR_SAT_DUTY;
        TEST_CHECK(aaz_headroom_gone(&cfg, T, ud, uc, N, 10.0, k, 0.004, &m) && m >= 0.95 - 1e-12, "headroom (ii): commanded duty at 0.95 for the whole window is gone");
        for (int j = 0; j < N; j++) uc[j] = 0.94;
        TEST_CHECK(!aaz_headroom_gone(&cfg, T, ud, uc, N, 10.0, k, 0.004, &m), "headroom (ii): 0.94 is not saturated");
        cfg.kind = AAZ_HR_RATE_SHORT;
        for (int j = 0; j < N; j++) uc[j] = 1.0;
        TEST_CHECK(aaz_headroom_gone(&cfg, T, ud, uc, N, 10.0, k, 0.004 / 0.6, &m) && fabs(m - 0.6) < 1e-9, "headroom (iii): saturated with 60% of the commanded rate is gone");
        TEST_CHECK(!aaz_headroom_gone(&cfg, T, ud, uc, N, 10.0, k, 0.004 / 0.8, &m), "headroom (iii): saturated but 80% of the commanded rate is still climbing");
        for (int j = 0; j < N; j++) uc[j] = 0.8;
        TEST_CHECK(!aaz_headroom_gone(&cfg, T, ud, uc, N, 10.0, k, 0.004 / 0.6, &m), "headroom (iii): a slow ramp at unsaturated duty is not out of power");
        cfg.kind = AAZ_HR_HOLD_EST;
        {
            aaz_hr_cfg_t bad = cfg;
            for (int j = 0; j < N; j++) ud[j] = uc[j] = 0.10;
            bad.hold_duty = NAN;
            TEST_CHECK(aaz_headroom_gone(&bad, T, ud, uc, N, 10.0, k, 0.004, &m), "headroom (i): a NaN hold_duty config fails closed (gone)");
            bad = cfg, bad.kind = AAZ_HR_SAT_DUTY, bad.sat_duty = NAN;
            TEST_CHECK(aaz_headroom_gone(&bad, T, ud, uc, N, 10.0, k, 0.004, &m), "headroom (ii): a NaN sat_duty config fails closed (gone)");
            bad = cfg;
            TEST_CHECK(!aaz_headroom_gone(&bad, T, ud, uc, N, 10.0, NAN, 0.004, &m) && fabs(m - 0.10) < 1e-9, "headroom (i): a NaN k' falls back to the (ii) saturation test (mean commanded duty)");
            for (int j = 0; j < N; j++) ud[j] = uc[j] = 0.80;
        }
        TEST_CHECK(!aaz_headroom_gone(&cfg, T, ud, uc, N, 10.0, 0.0, 0.004, &m), "headroom (i) without a k' degrades to the saturation test (0.80 not saturated)");
        double bad[N];
        memcpy(bad, T, sizeof bad), bad[10] = NAN;
        TEST_CHECK(aaz_headroom_gone(&cfg, bad, ud, uc, N, 10.0, k, 0.004, &m), "headroom: a NaN reading fails closed (gone)");
        TEST_CHECK(aaz_headroom_gone(&cfg, T, ud, uc, 2, 10.0, k, 0.004, &m), "headroom: a window too short to judge fails closed (gone)");
    }
    /* ATHEADROOM P4: rule HR-C arithmetic and the reach test (variant B6) */
    {
        const double kp[3] = {0.087, 0.087, 0.099}, ucp[3] = {0.78, 0.24, 0.78};
        const double u[3] = {1.0, 0.52, 1.0}, r[3] = {0.0203, 0.0205, 0.0175}; /* C/s: 1.22 / 1.23 / 1.05 C/min */
        double p = 0.0;
        int z = -1;
        TEST_CHECK(aaz_headroom_common(u, r, kp, ucp, 3, &p, &z) && z == 0 && p > 0.60 && p < 0.95,
                   "HR-C: the nom window at 950 C judges P on the zone with the largest checkpoint share (bottom, 1.3 x U)");
        const double h = ((1.0 - 0.0203 / 0.087) + (0.52 - 0.0205 / 0.087) + (1.0 - 0.0175 / 0.099)) / 3.0;
        TEST_CHECK(fabs(p - 0.78 / 0.60 * h) < 1e-12, "HR-C: P = u_cp,i / mean(u_cp) x mean(u_k - r_k / k'_k)");
        const double ucp_nan[3] = {0.78, NAN, 0.78}, kp_zero[3] = {0.087, 0.0, 0.099}, u_nan[3] = {1.0, NAN, 1.0}, ucp_zero[3] = {0.78, 0.0, 0.78};
        TEST_CHECK(!aaz_headroom_common(u, r, kp, ucp_nan, 3, &p, &z), "HR-C: a NaN checkpoint duty gives no judgement");
        TEST_CHECK(!aaz_headroom_common(u, r, kp, ucp_zero, 3, &p, &z), "HR-C: a zero checkpoint duty gives no judgement");
        TEST_CHECK(!aaz_headroom_common(u, r, kp_zero, ucp, 3, &p, &z), "HR-C: a zero k' gives no judgement");
        TEST_CHECK(!aaz_headroom_common(u_nan, r, kp, ucp, 3, &p, &z), "HR-C: a NaN duty gives no judgement");
        TEST_CHECK(!aaz_headroom_common(u, r, kp, ucp, 1, &p, &z), "HR-C: one zone gives no judgement (today's detectors stay in charge)");
        const double u_ok[3] = {0.60, 0.60, 0.60}, r_ok[3] = {0.0333, 0.0333, 0.0333}; /* 2 C/min at k' 0.087 */
        const double ucp_eq[3] = {0.6, 0.6, 0.6};
        TEST_CHECK(aaz_headroom_common(u_ok, r_ok, kp, ucp_eq, 3, &p, &z) && p < 0.60, "HR-C: a healthy window (u 0.6, r 2 C/min) gives P under 0.6");
    }
    {
        /* reach test on an exact line P = 0.80 + 0.001 (T - 1000): slope exact, standard error 0 */
        float t[6], p[6];
        for (int j = 0; j < 6; j++) { t[j] = 1000.0f + 10.0f * (float)j; p[j] = 0.80f + 0.001f * (t[j] - 1000.0f); }
        const double p_now = (double)p[5], t_now = (double)t[5];
        TEST_CHECK(fabs(aaz_reach_power(t, p, 6, t_now, AAZ_HRC_SPAN_C, p_now, t_now + 200.0) - (p_now + 0.2)) < 1e-4, "reach: P + slope x (stated - now) on an exact line");
        TEST_CHECK(aaz_reach_power(t, p, 6, t_now, AAZ_HRC_SPAN_C, p_now, t_now + 200.0) > AAZ_HRC_REACH_LIMIT, "reach: 0.85 + 0.2 = 1.05 is above the limit 1.00");
        const double r99 = aaz_reach_power(t, p, 6, t_now, AAZ_HRC_SPAN_C, p_now, t_now + 140.0);
        TEST_CHECK(fabs(r99 - 0.99) < 1e-4 && !(r99 > AAZ_HRC_REACH_LIMIT), "reach: 0.99 is not above the limit");
        TEST_CHECK(aaz_reach_power(t, p, 3, t_now, AAZ_HRC_SPAN_C, p_now, t_now + 200.0) == p_now, "reach: only 3 values: no slope, P_reach = P");
        TEST_CHECK(aaz_reach_power(t, p, 4, t_now, AAZ_HRC_SPAN_C, p_now, t_now + 200.0) > p_now, "reach: 4 values are enough");
        {
            const float tw[6] = {900.0f, 910.0f, 920.0f, 1000.0f, 1010.0f, 1020.0f}, pw[6] = {0.7f, 0.72f, 0.74f, 0.80f, 0.81f, 0.82f};
            TEST_CHECK(aaz_reach_power(tw, pw, 6, 1020.0, AAZ_HRC_SPAN_C, 0.82, 1220.0) > 0.82, "reach: 4 values inside the last 100 C are used");
            TEST_CHECK(aaz_reach_power(tw, pw, 6, 1020.0, 60.0, 0.82, 1220.0) == 0.82, "reach: a shorter span leaves 3 values inside it: no slope");
        }
        float pf[6], pc[6];
        for (int j = 0; j < 6; j++) { pf[j] = 0.90f - 0.001f * (float)j; pc[j] = 0.85f; }
        TEST_CHECK(aaz_reach_power(t, pf, 6, t_now, AAZ_HRC_SPAN_C, 0.895, t_now + 500.0) == 0.895, "reach: a falling slope gives P_reach = P");
        TEST_CHECK(aaz_reach_power(t, pc, 6, t_now, AAZ_HRC_SPAN_C, 0.85, t_now + 500.0) == 0.85, "reach: a flat slope gives P_reach = P");
        TEST_CHECK(aaz_reach_power(t, p, 6, t_now, AAZ_HRC_SPAN_C, p_now, t_now - 5.0) == p_now, "reach: a stated level under the reading gives P_reach = P");
        {
            /* the cautious slope: noise on the same line lowers the slope by its standard error, never raises it */
            float pn[6];
            for (int j = 0; j < 6; j++) pn[j] = p[j] + ((j & 1) ? 0.02f : -0.02f);
            const double rn = aaz_reach_power(t, pn, 6, t_now, AAZ_HRC_SPAN_C, p_now, t_now + 200.0);
            TEST_CHECK(rn < p_now + 0.2 && rn >= p_now, "reach: a noisy line extrapolates less than the exact line (slope minus its standard error)");
        }
    }
    /* ATHEADROOM P4 B6 (atp4b6 negative tests): the four numbers of the rule are design values; the engine compares them inline, so a pin here is what catches a changed one.
     * The exact-line reach values above are computed with the macros, a macro moved together with its test would pass them. */
    TEST_CHECK(AAZ_HRC_DUTY == 0.80, "HR-C pin: the sustained hold power threshold is 0.80 (variant B6)");
    TEST_CHECK(AAZ_HRC_REACH_LIMIT == 1.00, "HR-C pin: the stated level cannot be held when the extrapolated power is above 1.00 (full power)");
    TEST_CHECK(AAZ_HRC_SLOPE_MIN_N == 4 && AAZ_HRC_SPAN_C == 100.0, "HR-C pin: the slope needs at least 4 values within the last 100 C");
    /* relay levels */
    {
        aaz_relay_levels_t lv;
        double w[3] = {1.2, 1.0, 0.8};
        TEST_CHECK(aaz_relay_levels(0.5, w, 3, 0.1, &lv) && !lv.skip && fabs(lv.u_hi[0] - 1.2 * 0.6) < 1e-12 && fabs(lv.u_lo[2] - 0.8 * 0.4) < 1e-12,
                   "relay levels w_i (u_hold,c +- d), centred on the hold");
        TEST_CHECK(aaz_relay_levels(0.8, w, 3, 0.5, &lv) && lv.d < 0.5 && lv.u_hi[0] <= 1.0 + 1e-12, "relay levels clamp so no zone exceeds 1");
        TEST_CHECK(aaz_relay_levels(0.8, w, 3, 0.1, &lv) && lv.skip == (lv.d_max < 0.1), "relay is skipped when the clamp forces d under 0.1");
        double w2[3] = {1.0, 1.0, 1.0};
        TEST_CHECK(aaz_relay_levels(0.95, w2, 3, 0.1, &lv) && lv.skip, "hold 0.95: skipped");
        TEST_CHECK(aaz_relay_next_d(0.1, NAN, 1.0, 0.4) == 0.1 && aaz_relay_next_d(0.1, 2.0, NAN, 0.4) == 0.1 && aaz_relay_next_d(0.1, 2.0, 1.0, NAN) == 0.1,
                   "relay amplitude: NaN reading never grows d");
        TEST_CHECK(aaz_relay_next_d(0.1, 2.0, 1.0, 0.4) > 0.1 && aaz_relay_next_d(0.1, 30.0, 1.0, 0.4) == 0.1 && aaz_relay_next_d(0.1, 0.1, 1.0, 0.15) == 0.15,
                   "relay amplitude grows until a >= 3 h, clamped");
    }
    /* Ku/Tu + K -> FOPDT against the S1 exact numbers (big_coupling_medium reference) */
    {
        sim_kiln_cfg_t c;
        truth_t t;
        TEST_CHECK(sim_kiln_preset_by_name("big_coupling_medium", &c) && truth_build(&c, &t), "reference preset truth");
        aaz_fopdt_t f;
        TEST_CHECK(aaz_fopdt_from_ku_tu(t.lin.k_common, t.ku_c / ct_of_t(t.t_test), t.tu_c, &f) && rel(f.tau_s, t.lin.tau_u_common_s) < 0.01 && rel(f.l_s, t.lin.l_u_common_s) < 0.01,
                   "Ku/Tu + K -> FOPDT reproduces the S1 matched tau and L (common mode)");
        /* and the any-frequency form agrees at the ultimate point */
        aaz_fopdt_t g;
        TEST_CHECK(aaz_fopdt_at_w(t.lin.k_common, ct_of_t(t.t_test) / t.ku_c, PI_D, 2.0 * PI_D / t.tu_c, &g) && rel(g.l_s, f.l_s) < 1e-9, "fopdt_at_w at the ultimate point equals the Ku/Tu form");
    }
    /* relay fit on a synthetic FOPDT limit cycle: Tu, Ku from the Fourier sums */
    {
        const double dt = 10.0, tau = 1000.0, K = 2000.0, L = 140.0;
        const int n = 2400;
        double *T = calloc((size_t)n * 3, sizeof(double));
        double *u = T + n, *uc = T + 2 * n;
        double x = 1105.0 - K * 0.55 + K * 0.55 - 0.0;
        const int ld = (int)(L / dt);
        double *xh = calloc((size_t)n, sizeof(double));
        int hi = 1;
        x = 1105.0;
        for (int k = 0; k < n; k++) {
            double mean = k > ld ? xh[k - 1 - ld] : 1105.0;
            if (hi && mean > 1105.0 + 0.5) hi = 0; else if (!hi && mean < 1105.0 - 0.5) hi = 1;
            u[k] = hi ? 0.65 : 0.45, uc[k] = u[k];
            x += (1105.0 + K * (u[k] - 0.55) - x) * (1.0 - exp(-dt / tau));
            xh[k] = x;
            T[k] = k >= ld ? xh[k - ld] : 1105.0;
        }
        free(xh);
        const double *tz[1] = {T}, *uz[1] = {u};
        aaz_relay_fit_t rf;
        TEST_CHECK(aaz_relay_fit(T, uc, tz, uz, 1, n, dt, &rf), "relay fit on a synthetic limit cycle");
        double a = rf.a_c;
        TEST_CHECK(rf.ok && rf.hi_over_lo > 0.9 && rf.hi_over_lo < 1.1 && a > 0.0, "synthetic relay is symmetric");
        /* FOPDT (K, tau, L): gain and phase at the measured w */
        double w = rf.w_rad_s, gain = K / sqrt(1.0 + w * w * tau * tau), lag = atan(w * tau) + w * L;
        TEST_CHECK(rel(rf.ku_c_df, 1.0 / gain) < 0.04, "relay fit: Ku from the fundamental matches 1/|G(jw)|");
        TEST_CHECK(fabs(rf.phase_c_rad - lag) < 0.15, "relay fit: lag matches atan(w tau) + w L");
        aaz_fopdt_t f;
        TEST_CHECK(aaz_fopdt_at_w(K, 1.0 / rf.ku_i[0], rf.phase_i_rad[0], w, &f) && fabs(f.l_s - L) < 15.0 && rel(f.tau_s, tau) < 0.1,
                   "phase and gain at w give tau and L back");
        free(T);
    }
    /* step fit and tangent L on a synthetic FOPDT */
    {
        const double dt = 10.0, tau = 900.0, K = 2000.0, L = 150.0, u = 0.15;
        double T[400];
        for (int k = 0; k < 400; k++) { double t = (k + 1) * dt; T[k] = 20.0 + (t > L ? K * u * (1.0 - exp(-(t - L) / tau)) : 0.0); }
        aaz_fopdt_t f;
        TEST_CHECK(aaz_step_fit(T, 400, dt, 20.0, u, &f) && rel(f.k, K) < 0.03 && rel(f.tau_s, tau) < 0.1 && fabs(f.l_s - L) < 20.0, "M2 step fit recovers K, tau, L");
        double l, sl;
        TEST_CHECK(aaz_tangent_l(T, 60, dt, 20.0, 6, &l, &sl) && fabs(l - L) < 25.0, "tangent L of a clean FOPDT");
        double kn[3] = {2000, NAN, 0.0}, ubn[3] = {9, 9, 9}, t0n[3] = {20, 20, 20};
        TEST_CHECK(aaz_m2_balance_duties(kn, t0n, 3, 1105.0, ubn) == 2 && ubn[1] == 0.0 && ubn[2] == 0.0, "M2 balance: an invalid zone gets duty 0, never 1.0");
        double ub[3], k3[3] = {2000, 1000, 2000}, t0[3] = {20, 20, 20};
        TEST_CHECK(aaz_m2_balance_duties(k3, t0, 3, 1105.0, ub) == 1 && ub[1] == 1.0 && fabs(ub[0] - 0.5425) < 1e-9, "M2 balance duties (T_A - T_i0)/K_i, clamped");
    }
}

/* ---------- the sweeps ---------- */
static const char *k_default_presets[] = {"size_20min_1z", "small_tau15", "small_tau60", "size_90min_3z", "size_3h_3z", "size_6h_3z",
                                          "size_3h_3z_pwr0p7", "size_3h_3z_b20", "big_coupling_medium", "big_rad60",
                                          "big_coupling_vstrong", "big_underpowered_top", "big_dead_time_x2", "big_load_3x", NULL};

/* presets with a chosen hold duty at T_test (power-to-mass mult = 0.55 / hold): the relay-skip, stop and tangent-fallback paths */
typedef struct { const char *name; double hold, size, z0_hold; } hold_preset_t; /* z0_hold > 0: zone 0 alone holds at that duty, the others at `hold` (an uneven kiln) */
static const hold_preset_t k_hold_presets[] = {{"hold_0p70", 0.70, 1.0, 0.0}, {"hold_0p80", 0.80, 1.0, 0.0}, {"hold_0p86", 0.86, 1.0, 0.0}, {"hold_0p90", 0.90, 1.0, 0.0}, {"hold_0p94", 0.94, 1.0, 0.0},
                                              {"hold_1p10", 1.10, 1.0, 0.0}, {"hold_1p20", 1.20, 1.0, 0.0}, {"hold_1p50", 1.50, 1.0, 0.0}, {"hold_1p10_6h", 1.10, 2.0, 0.0},
                                              {"asym_1p10", 0.80, 1.0, 1.10}, {"asym_1p30", 0.80, 1.0, 1.30}, {"asym_1p10_6h", 0.80, 2.0, 1.10}, {NULL, 0.0, 0.0, 0.0}};

static bool hold_cfg(double hold, double size, sim_kiln_cfg_t *c)
{
    sim_kiln_size_params_t sp;
    sim_kiln_size_params_default(&sp);
    sp.size = (float)size;
    sp.zones = 3;
    sp.power_to_mass_mult = (float)(0.55 * ct_of_t(SIM_KILN_BIG_T_TEST_C) / hold); /* the COMMANDED hold duty at T_test, R(T) included */
    return sim_kiln_preset_sized(&sp, c);
}

static void test_supply_normalisation(trace_t *trace)
{
    TEST_SECTION("supply factor: CT model vs no CT vs commanded duty under a 5% supply walk");
    sim_kiln_cfg_t c;
    truth_t t;
    TEST_CHECK(sim_kiln_preset_by_name("size_20min_1z", &c) && truth_build(&c, &t), "preset truth");
    opt_t opt = {0.05, false, false, true, CT_MODEL};
    int fail_cmd = 0, ok_deliv = 0, n = 0;
    double fac_worst = 0.0, worst_k = 0.0;
    for (uint32_t s = 1; s <= N_SEEDS; s++) {
        res_t r;
        run_scenario(&c, &t, s, &opt, trace, &r);
        if (!r.reached_test || !r.soaked_all) continue;
        n++;
        if (r.k_err > worst_k) worst_k = r.k_err;
        if (r.k_err <= 0.05) ok_deliv++;
        if (r.k_err_cmd > 0.05) fail_cmd++;
        if (isfinite(r.fac_err) && r.fac_err > fac_worst) fac_worst = r.fac_err;
    }
    TEST_CHECK(n >= 4, "supply-walk runs reached a soaked dwell");
    /* K_i is measured per LATCH-supply duty (the CT normalises to the supply of the checkpoint hold, which drifts 0.91-1.06 after the
     * walk), so the reference is K at the latch supply: run_scenario compares against it. The 5% gate holds on every seed. */
    printf("S2A supply walk 5%%: K_i from CT-delivered duty worst %.4f over %d seeds (%d inside 5%%), from commanded duty %d of %d outside 5%%\n", worst_k, n, ok_deliv, fail_cmd, n);
    TEST_CHECK(ok_deliv == n, "K_i from CT-DELIVERED duty (against K at the latch supply) is inside the 5% gate on every seed under a 5% supply walk");
    TEST_CHECK(fail_cmd >= 1, "K_i from COMMANDED duty misses the gate under the same walk (the normalisation is what makes it pass)");
    printf("S2A CT factor tracking worst %.4f under a 5%% walk\n", fac_worst);
    TEST_CHECK(fac_worst < FAC_TRACK_BOUND, "the CT-derived supply factor tracks the true delivered-power ratio to the latch (supply and R(T) both in the plant) within the measured bound under a 5% walk");
    /* no CT (factor 1): the same runs carry the raw supply drift into K_i; this is what an uncommissioned CT costs */
    opt.ct = CT_NONE;
    int miss_none = 0;
    n = 0;
    for (uint32_t s = 1; s <= N_SEEDS; s++) {
        res_t r;
        run_scenario(&c, &t, s, &opt, trace, &r);
        if (!r.reached_test || !r.soaked_all) continue;
        n++;
        if (r.k_err > 0.05) miss_none++;
    }
    TEST_CHECK(n >= 4 && miss_none >= 1, "no CT (factor 1): K_i misses its gate on some seed under a 5% walk (an uncommissioned CT is not enough)");
}

/* ---- the online grey-box detector (b') as pure functions: synthetic records (S2c) ---- */
#define GBS_TA 20.0
/* A rising record T_k = Ta + 780 (1 - exp(-t / 30000 s)) and the duty u = a1 x1 + a2 x2 + a3 r + a4 Y_tau_true built from it per sample. */
static int g_gb_synth_held_k = -1; /* tcdrop LOW 1: >= 0: this sample index reports a held reading */
static void gb_synth(aaz_gb_zone_t *z, int n, double tau_true, const double a[4], double *u_last_mean, int mean_n)
{
    double lp = 0.0;
    *u_last_mean = 0.0;
    for (int k = 0; k < n; k++) {
        double t = k * 10.0, tk = GBS_TA + 780.0 * (1.0 - exp(-t / 30000.0)), rate = 780.0 / 30000.0 * exp(-t / 30000.0);
        if (k == 0) lp = tk;
        lp += (1.0 - exp(-10.0 / tau_true)) * (tk - lp);
        double k4 = (tk + 273.15) * (tk + 273.15) * (tk + 273.15) * (tk + 273.15), k4a = (GBS_TA + 273.15) * (GBS_TA + 273.15) * (GBS_TA + 273.15) * (GBS_TA + 273.15);
        double u = a[0] * (tk - GBS_TA) + a[1] * (k4 - k4a) * 1e-9 + a[2] * rate + a[3] * (tk - lp);
        if (k >= n - mean_n) *u_last_mean += u / mean_n;
        if (k == g_gb_synth_held_k) aaz_gb_mark_held(z);
        aaz_gb_tick(z, tk, u);
    }
}

static void test_gb_units(void)
{
    TEST_SECTION("online grey-box headroom detector (b') pure functions");
    aaz_gb_zone_t *z = calloc(1, sizeof *z);
    TEST_CHECK(z != NULL, "grey-box zone allocates");
    if (!z) return;
    TEST_CHECK(!aaz_gb_init(z, 0.0, 30, 60, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init: dt 0 refused");
    TEST_CHECK(!aaz_gb_init(z, 10.0, 30, AAZ_GB_MAX_WIN + 1, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init: a window over the ring refused");
    TEST_CHECK(!aaz_gb_init(z, 10.0, 30, 60, NAN, 100.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init: a NaN ambient refused");
    TEST_CHECK(!aaz_gb_init(z, 10.0, 30, 60, GBS_TA, 100.0, 0.0, 0.0), "init: a zero tau cap refused");
    double m = 0.0;
    TEST_CHECK(!aaz_gb_metric(z, &m) && isnan(m), "an unusable zone has no metric (the (i) fallback carries it)");
    TEST_CHECK(aaz_gb_init(z, 10.0, 30, 60, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init: valid arguments");
    TEST_CHECK(!aaz_gb_refit(z) && !aaz_gb_metric(z, &m), "no samples: no fit, no metric");

    /* a record built from the model with a SLOW soak mode (tau 21600 s) over 18000 s: the cap (0.33 x 18000 = 5940 s) must hold the tau under it */
    const double at[4] = {1e-4, 1e-4, 10.0, 0.003};
    double ulast;
    TEST_CHECK(aaz_gb_init(z, 10.0, 30, 60, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init for the capped record");
    gb_synth(z, 1800, 21600.0, at, &ulast, 60);
    bool ok = aaz_gb_refit(z);
    printf("S2C gb capped record: ok %d tau %.0f a %.5f %.5f %.3f %.5f bins %d\n", ok, z->fit.tau_s, z->fit.a[0], z->fit.a[1], z->fit.a[2], z->fit.a[3], z->nbins);
    TEST_CHECK(ok, "the model fits the synthetic record");
    TEST_CHECK(ok && z->fit.tau_s <= 0.33 * 1800 * 10.0 + 1e-9, "tau is capped at a third of the record (a longer tau is not identifiable)");
    TEST_CHECK(ok && z->fit.a[0] >= 0.0 && z->fit.a[1] >= 0.0 && z->fit.a[3] >= 0.0 && z->fit.a[2] > 0.0, "signs: a1, a2, a4 >= 0 and a3 > 0");
    /* the metric is the window mean of the MEASURED duty minus the rate and soak terms, recomputed here from the same samples */
    if (ok) {
        double mm, yc = 0.0, rr, uc = 0.0, T[60];
        int j = z->fit.tau_idx;
        for (int k = 0; k < 60; k++) {
            int p = (z->rpos + k) % 60;
            uc += z->rc[p] / 60.0, yc += z->ry[j][p] / 60.0, T[k] = z->rt[p];
        }
        rr = aaz_ls_slope(T, 60, 10.0);
        TEST_CHECK(aaz_gb_metric(z, &mm), "the metric exists once a fit exists");
        TEST_CHECK(fabs(mm - (uc - z->fit.a[2] * rr - z->fit.a[3] * yc)) < 1e-6, "metric = mean measured duty - a3 r - a4 mean(Y)");
        TEST_CHECK(fabs(uc - ulast) < 1e-4, "the window's duty is the duty the zone was commanded (measured, not predicted)");
        TEST_CHECK(mm <= uc + 1e-9, "the metric never exceeds the measured duty on a rising reading: a zone under the threshold cannot fire");
        /* the per-bin Y is the MEAN of the per-sample Y: recompute it from an independent lowpass */
        double lp = 0.0, al = 1.0 - exp(-10.0 / z->fit.tau_s), ys = 0.0;
        int bin0 = 0, b = 5; /* the sixth bin; bins start at the first sample >= t_start (100 C) */
        for (int k = 0; k < 1800; k++) {
            double tk = GBS_TA + 780.0 * (1.0 - exp(-k * 10.0 / 30000.0));
            if (k == 0) lp = tk;
            lp += al * (tk - lp);
            if (!bin0 && tk >= 100.0) bin0 = k;
            if (bin0 && k >= bin0 + b * 30 && k < bin0 + (b + 1) * 30) ys += (tk - lp) / 30.0;
        }
        printf("S2C gb bin Y: stored %.4f recomputed %.4f\n", (double)z->yb[z->fit.tau_idx][b], ys);
        TEST_CHECK(fabs((double)z->yb[z->fit.tau_idx][b] - ys) < 1e-2, "the bin's Y is the mean of the per-sample Y (not the lowpass of the bin means)");
    }
    /* M1: a refit that finds no valid fit CLEARS the model (the zone goes to (i)); here every tau is over the cap */
    if (ok) {
        z->tau_cap_frac = 1e-9;
        TEST_CHECK(!aaz_gb_refit(z), "a refit with no tau under the cap fails");
        TEST_CHECK(!z->fit.ok && !aaz_gb_metric(z, &m) && isnan(m), "...and the previous model is cleared: no metric, the zone falls back to (i)");
    }
    /* L7: a3 plausibility: a3 x k'_cold above AAZ_GB_A3_MAX_X_KCOLD fails the fit (the synthetic a3 is 10 duty per C/s) */
    TEST_CHECK(aaz_gb_init(z, 10.0, 30, 60, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 1.0), "init with k'_cold 1.0 (a3 x k' = 10, plausible)");
    gb_synth(z, 1800, 3600.0, at, &ulast, 60);
    TEST_CHECK(aaz_gb_refit(z) && z->fit.ok, "a3 x k'_cold under the bound: the fit stands");
    TEST_CHECK(aaz_gb_init(z, 10.0, 30, 60, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 2.0), "init with k'_cold 2.0 (a3 x k' = 20, over the bound)");
    gb_synth(z, 1800, 3600.0, at, &ulast, 60);
    TEST_CHECK(!aaz_gb_refit(z) && !z->fit.ok && !aaz_gb_metric(z, &m), "a3 x k'_cold over the bound: the fit fails and the zone falls back to (i)");
    TEST_CHECK(aaz_gb_init(z, 10.0, 30, 60, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init without k'_cold");
    gb_synth(z, 1800, 3600.0, at, &ulast, 60);
    TEST_CHECK(aaz_gb_refit(z), "no k'_cold given: no a3 clamp");
    /* a record with u falling as T rises can only be fitted with a3 < 0: no fit (a3 > 0 is a constraint) */
    TEST_CHECK(aaz_gb_init(z, 10.0, 30, 60, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init for the negative-a3 record");
    const double an[4] = {0.0, 0.0, -10.0, 0.0};
    gb_synth(z, 1800, 3600.0, an, &ulast, 60);
    ok = aaz_gb_refit(z);
    TEST_CHECK(!ok && !z->fit.ok, "a record that needs a3 < 0 gives no fit (a3 > 0 is required)");
    TEST_CHECK(!aaz_gb_metric(z, &m) && isnan(m), "...and no metric (the zone falls back to (i))");
    /* a NaN sample ends the model for the run */
    TEST_CHECK(aaz_gb_init(z, 10.0, 30, 60, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init for the NaN record");
    gb_synth(z, 1800, 3600.0, at, &ulast, 60);
    TEST_CHECK(aaz_gb_refit(z) && aaz_gb_metric(z, &m), "a clean record fits");
    aaz_gb_tick(z, NAN, 0.5);
    TEST_CHECK(!aaz_gb_refit(z), "a NaN sample: no refit");
    TEST_CHECK(aaz_gb_metric(z, &m) && isnan(m), "a NaN sample: the metric is true with a NaN value (headroom gone: the climb ends at the last finite reading, (i) does not take over)");
    TEST_CHECK(aaz_gb_init(z, 10.0, 30, 60, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init for a record whose first sample is NaN");
    aaz_gb_tick(z, NAN, 0.5);
    TEST_CHECK(aaz_gb_metric(z, &m) && isnan(m), "a NaN before any fit: headroom gone as well (a sensor that reads NaN is never judged by (i))");
    /* tcdrop L1 / MED-3: a held sample is not a sample (no lp filter step, no tick), but its ring slot is kept (marked) so the window's time axis stays true;
     * while a held slot is in the window the metric is false (the caller falls back to detector (i)), and it returns once the slot has left the window */
    TEST_CHECK(aaz_gb_init(z, 10.0, 30, 60, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init for the held-sample record");
    gb_synth(z, 1800, 3600.0, at, &ulast, 60);
    TEST_CHECK(aaz_gb_refit(z) && aaz_gb_metric(z, &m) && isfinite(m), "a clean record fits and has a metric");
    {
        const int rn0 = z->rn, rp0 = z->rpos;
        const long tk0 = (long)z->ticks;
        double lp0[AAZ_GB_NTAU];
        for (int j = 0; j < AAZ_GB_NTAU; j++) lp0[j] = z->lp[j];
        aaz_gb_mark_held(z);
        aaz_gb_tick(z, 500.0, 0.5);
        int same = (long)z->ticks == tk0;
        for (int j = 0; j < AAZ_GB_NTAU; j++) same = same && z->lp[j] == lp0[j];
        TEST_CHECK(same, "tcdrop L1: a held sample moves neither the lp filter state nor the tick count");
        TEST_CHECK(z->rpos == (rp0 + 1) % z->win_n && z->rn == (rn0 < z->win_n ? rn0 + 1 : rn0) && z->rheld == 1, "tcdrop MED-3: the held sample keeps its ring slot (the ring advances, the slot is marked)");
        TEST_CHECK(z->fit.ok && !aaz_gb_metric(z, &m), "tcdrop MED-3: with a held slot in the window the metric is false (detector (i) judges), although the fit stands");
        for (int k = 0; k < z->win_n - 1; k++) aaz_gb_tick(z, GBS_TA + 700.0, 0.5);
        TEST_CHECK(!aaz_gb_metric(z, &m), "tcdrop MED-3: still false while the held slot is the oldest in the window");
        aaz_gb_tick(z, GBS_TA + 700.0, 0.5);
        TEST_CHECK(z->rheld == 0 && aaz_gb_metric(z, &m), "tcdrop MED-3: the metric is back once the held slot has left the window");
        /* sustained flapping: every other tick held: the ring keeps advancing, the stale metric is never offered */
        for (int k = 0; k < 4 * z->win_n; k++) { if (k & 1) aaz_gb_mark_held(z); aaz_gb_tick(z, GBS_TA + 700.0, 0.5); }
        TEST_CHECK(z->rheld > 0 && !aaz_gb_metric(z, &m), "tcdrop MED-3: under sustained flapping the ring does not freeze on a stale metric");
    }
    /* tcdrop LOW 1: the bin that held a held sample is flagged and left out of the fit: the fit equals the clean record's (a zeroed row in the sums would not) */
    {
        double a_clean[4] = {0, 0, 0, 0};
        for (int pass = 0; pass < 2; pass++) {
            TEST_CHECK(aaz_gb_init(z, 10.0, 30, 60, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init for the flagged-bin fit record");
            g_gb_synth_held_k = (pass == 1) ? 700 : -1;
            gb_synth(z, 1800, 3600.0, at, &ulast, 60);
            g_gb_synth_held_k = -1;
            TEST_CHECK(aaz_gb_refit(z), "the record fits");
            if (pass == 0) { for (int j = 0; j < 4; j++) a_clean[j] = z->fit.a[j]; }
            else {
                int nbad = 0;
                for (int b = 0; b < z->nbins; b++) nbad += z->bb[b] ? 1 : 0;
                TEST_CHECK(nbad == 1, "exactly one bin is flagged");
                TEST_CHECK(fabs(z->fit.a[2] - a_clean[2]) <= 0.02 * fabs(a_clean[2]) && fabs(z->fit.a[0] - a_clean[0]) <= 0.05 * fabs(a_clean[0]) + 1e-6,
                           "tcdrop LOW 1: the fit with a flagged bin equals the clean fit (the flagged bin is not in the sums)");
            }
        }
    }
    /* tcdrop LOW 1: a bin with a held sample keeps its index (flagged), so the pairwise merge does not join non-adjacent bins: on a straight ramp every
     * valid merged bin has the ramp's own slope (the old gap made one merged bin about 75 % too steep) */
    TEST_CHECK(aaz_gb_init(z, 10.0, 30, 60, GBS_TA, 100.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init for the merge-gap record");
    {
        const double slope_c_s = 0.005;
        int bad_bins = 0, good_bins = 0, wrong = 0;
        for (int k = 0; k < 30 * AAZ_GB_MAX_BINS + 30; k++) {
            if (k == 30 * 5 + 7) aaz_gb_mark_held(z);
            aaz_gb_tick(z, 150.0 + slope_c_s * 10.0 * k, 0.5);
        }
        for (int b = 0; b < z->nbins; b++) {
            if (z->bb[b]) { bad_bins++; continue; }
            good_bins++;
            if (fabs((double)z->rb[b] - slope_c_s) > 0.02 * slope_c_s) wrong++;
        }
        TEST_CHECK(z->decim == 1 && bad_bins == 1 && good_bins == z->nbins - 1 && wrong == 0,
                   "tcdrop LOW 1: after a merge the held bin is flagged, its neighbours stay adjacent and every valid bin keeps the true ramp slope");
    }
    /* bins full: neighbours merge exactly. Hand-computed from the raw samples: the merged tb, ub, rb and yb of bin 0 are the mean, mean, LS slope and
     * mean-of-Y of its own 60 samples, and a SECOND merge (bins full again 5760 samples later) gives the same over the first 120 samples. */
    TEST_CHECK(aaz_gb_init(z, 10.0, 30, 60, -1000.0, -1000.0, AAZ_GB_TAU_CAP_FRAC, 0.0), "init for the decimation record");
    {
        enum { NS = 2 * 30 * AAZ_GB_MAX_BINS + 30 };
        double *tt = malloc(NS * sizeof *tt), *uu = malloc(NS * sizeof *uu);
        TEST_CHECK(tt && uu, "decimation record allocates");
        if (tt && uu) {
            const int jt = 2;
            const double al = 1.0 - exp(-10.0 / 1350.0); /* the tau grid entry jt */
            double lp = 0.0, yk[NS];
            for (int k = 0; k < NS; k++) {
                tt[k] = 100.0 + 0.001 * k * 10.0 + 2e-6 * k * k, uu[k] = 0.3 + 0.0004 * k + 0.05 * sin(0.01 * k);
                if (k == 0) lp = tt[k];
                lp += al * (tt[k] - lp);
                yk[k] = tt[k] - lp; /* the per-sample Y of the grid entry jt, from an independent lowpass */
            }
            int fed = 0;
            for (; fed < 30 * AAZ_GB_MAX_BINS + 10; fed++) aaz_gb_tick(z, tt[fed], uu[fed]);
            TEST_CHECK(z->decim == 1 && z->nbins == AAZ_GB_MAX_BINS / 2 && z->blen == 60, "a full bin store merges neighbours into 10 min bins");
            for (int mg = 1; mg <= 2; mg++) {
                const int n = 30 * (mg == 1 ? 2 : 4); /* samples in bin 0 after merge mg: 60, then 120 */
                double want = aaz_ls_slope(tt, n, 10.0), mt = 0.0, mu = 0.0, my = 0.0;
                for (int k = 0; k < n; k++) mt += tt[k] / n, mu += uu[k] / n, my += yk[k] / n;
                char msg[160];
                snprintf(msg, sizeof msg, "merge %d: bin 0 has the exact mean T, mean u, LS slope and mean Y of its %d samples (tb %.4f/%.4f ub %.6f/%.6f yb %.6f/%.6f)", mg, n, (double)z->tb[0], mt, (double)z->ub[0], mu, (double)z->yb[jt][0], my);
                TEST_CHECK(fabs((double)z->rb[0] - want) < 1e-5 * fabs(want) + 1e-9 && fabs((double)z->tb[0] - mt) < 1e-3 && fabs((double)z->ub[0] - mu) < 1e-6 && fabs((double)z->yb[jt][0] - my) < 1e-5, msg);
                if (mg == 1) {
                    for (; z->decim < 2 && fed < NS; fed++) aaz_gb_tick(z, tt[fed], uu[fed]);
                    TEST_CHECK(z->decim == 2 && z->nbins == AAZ_GB_MAX_BINS / 2 && z->blen == 120, "the second merge makes 20 min bins");
                }
            }
        }
        free(tt), free(uu);
    }
    free(z);
}

/* A zone with no fit must be carried by the detector (i): the grey-box zones never collect bins (the harness knob), and every seed of a hold-limited
 * kiln must still end its climb through the (i) fallback, near where (i) ends it. */
static void test_gb_fallback(trace_t *trace)
{
    TEST_SECTION("grey-box detector: a zone with no fit falls back to the detector (i)");
    sim_kiln_cfg_t c;
    truth_t tr;
    TEST_CHECK(hold_cfg(1.10, 1.0, &c) && truth_build(&c, &tr), "hold 1.10 builds");
    opt_t opt = {0.02, true, false, true, CT_MODEL};
    const long fb0 = g_gb_n_fallback, ok0 = g_gb_n_fits;
    int fired = 0, near = 0;
    g_gb_nofit_mask = 7u;
    for (uint32_t sd = 1; sd <= N_SEEDS; sd++) {
        res_t r;
        run_scenario(&c, &tr, sd, &opt, trace, &r);
        fired += r.hr_fired, near += (isfinite(r.t_err) && fabs(r.t_err) <= 40.0);
    }
    g_gb_nofit_mask = 0u;
    printf("S2C no-fit fallback (hold 1.10, all zones without bins): fired %d/%d, within 40 C of the limit %d, fallback judgements %ld, grey-box fits %ld\n", fired, N_SEEDS, near, g_gb_n_fallback - fb0, g_gb_n_fits - ok0);
    TEST_CHECK(g_gb_n_fallback - fb0 > 0 && g_gb_n_fits == ok0, "every judgement without a model went through the fallback");
    TEST_CHECK(fired == N_SEEDS, "the (i) fallback ends the climb on every seed (a zone with no fit never silently never fires)");
    TEST_CHECK(near == N_SEEDS, "...at the limit the detector (i) finds, on every seed (within 40 C)");
}

/* L6 / ruling c: a NaN sample in a zone's reading ends the climb at that zone's last FINITE reading; the reported T_test is never NaN and the zone is
 * not handed to the detector (i) (the climb would go on to the (i) limit). The harness poisons zone 0's feed on the 150th gb_feed call. */
static void test_gb_nan_reading(trace_t *trace)
{
    TEST_SECTION("grey-box detector: a NaN reading ends the climb at the last finite reading");
    sim_kiln_cfg_t c;
    truth_t tr;
    TEST_CHECK(hold_cfg(1.10, 1.0, &c) && truth_build(&c, &tr), "hold 1.10 builds");
    opt_t opt = {0.02, true, false, true, CT_MODEL};
    res_t r;
    g_gb_nan_call = 150, g_gb_nan_prev = NAN;
    run_scenario(&c, &tr, 1, &opt, trace, &r);
    g_gb_nan_call = -1;
    printf("S2C NaN reading: fired %d, T_test %.2f, last finite reading %.2f, metric %.3f\n", r.hr_fired, r.t_chosen, g_gb_nan_prev, r.hr_metric);
    TEST_CHECK(isfinite(g_gb_nan_prev), "the NaN sample was injected during the climb");
    TEST_CHECK(r.hr_fired && isnan(r.hr_metric), "the NaN ends the climb with a NaN metric (headroom gone)");
    TEST_CHECK(isfinite(r.t_chosen) && isfinite(r.t_err), "the reported T_test is finite (never a NaN reading)");
    TEST_CHECK(isfinite(g_gb_nan_prev) && fabs(r.t_chosen - g_gb_nan_prev) < 1e-9, "T_test is the last finite reading of the zone that went NaN");
}

/* M3: hold_1p20 seed 19 is the case where removing the tau cap lands about +90 C over-climb (a true hold of 1.0+): the sweep
 * gates only seeds 1..N_SEEDS, so this seed is gated by itself, both supply cases. */
static void test_gb_hold1p20_seed19(trace_t *trace)
{
    TEST_SECTION("grey-box detector: hold_1p20 seed 19 does not over-climb");
    sim_kiln_cfg_t c;
    truth_t tr;
    TEST_CHECK(hold_cfg(1.20, 1.0, &c) && truth_build(&c, &tr), "hold 1.20 builds");
    for (int k = 0; k < 2; k++) {
        opt_t opt = {0.02, true, false, true, k ? CT_NONE : CT_MODEL};
        res_t r;
        char msg[200];
        run_scenario(&c, &tr, 19, &opt, trace, &r);
        snprintf(msg, sizeof msg, "hold_1p20 seed 19 %s: T_test error %+.1f C (<= %.0f), true hold at the chosen T_test %.3f (<= 0.91)", k ? "no CT" : "CT model", r.t_err, HR_TOL_C, r.u_true_max);
        TEST_CHECK(isfinite(r.t_err) && r.t_err <= HR_TOL_C && isfinite(r.u_true_max) && r.u_true_max <= 0.91, msg);
    }
}

/* The T_test stop path (owner 2026-12-14: a zone pinned at full command at T_test stops the run). Deterministic: the headroom detector is
 * disabled (hold threshold 9) on a kiln whose hold at the nominal T_test is 1.05, so the climb reaches T_test, no zone can get in band
 * pinned at full command, and the run must END THERE (test_stop), never at the checkpoint and never reach a dwell. 1.05 because the
 * 25 C ramp lock holds the setpoint back on a kiln that cannot follow it: with holds of 1.08 and up (detector off) the climb stalls
 * below T_test and the run has no outcome at all; with 0.98 and under some seeds still reach a dwell. */
static void test_ttest_stop(trace_t *trace)
{
    TEST_SECTION("T_test stop: a zone pinned at full command at T_test ends the run");
    sim_kiln_cfg_t c;
    truth_t tr;
    TEST_CHECK(hold_cfg(1.05, 1.0, &c) && truth_build(&c, &tr), "hold 1.05 builds");
    const aaz_hr_cfg_t saved = g_hr;
    g_hr.hold_duty = 9.0;
    opt_t opt = {0.02, true, false, true, CT_MODEL};
    int n_stop = 0, n_cp = 0, n_reached = 0;
    for (uint32_t sd = 1; sd <= N_SEEDS; sd++) {
        res_t r;
        run_scenario(&c, &tr, sd, &opt, trace, &r);
        n_stop += r.test_stop, n_cp += r.cp_stop, n_reached += r.reached_test;
    }
    g_hr = saved;
    printf("S2A T_test stop (detector off, hold 1.05): test_stop %d/%d, checkpoint stops %d, reached %d\n", n_stop, N_SEEDS, n_cp, n_reached);
    TEST_CHECK(n_stop == N_SEEDS, "T_test stop recorded on every seed (a zone pinned at full command at T_test)");
    TEST_CHECK(n_cp == 0 && n_reached == 0, "the T_test stop is its own outcome: no checkpoint stop, no dwell");
}

static void sweep_all(trace_t *trace, bool full, bool table, ct_mode_t ct, totals_t *tot)
{
    if (full) {
        int cnt = sim_kiln_size_point_count();
        for (int k = 0; k < cnt; k++) {
            const char *nm;
            sim_kiln_size_params_t sp;
            sim_kiln_size_point(k, &nm, &sp);
            sim_kiln_cfg_t c;
            if (!sim_kiln_preset_by_name(nm, &c)) continue;
            sweep_preset(nm, &c, trace, table, true, ct, tot);
        }
        static const char *bigs[] = {"big_uncoupled", "big_rad30", "big_rad60", "big_coupling_weak", "big_coupling_medium", "big_coupling_strong",
                                     "big_coupling_vstrong", "big_underpowered_top", "big_uneven_power70", "big_top_loss_x1p5",
                                     "big_dead_time_x2", "big_load_1x", "big_load_1p5x", "big_load_3x", NULL};
        for (int k = 0; bigs[k]; k++) {
            sim_kiln_cfg_t c;
            if (sim_kiln_preset_by_name(bigs[k], &c)) sweep_preset(bigs[k], &c, trace, table, true, ct, tot);
        }
    } else {
        for (int k = 0; k_default_presets[k]; k++) {
            sim_kiln_cfg_t c;
            if (sim_kiln_preset_by_name(k_default_presets[k], &c)) sweep_preset(k_default_presets[k], &c, trace, table, true, ct, tot);
        }
    }
    for (int k = 0; k_hold_presets[k].name; k++) {
        sim_kiln_cfg_t c;
        TEST_CHECK(hold_cfg(k_hold_presets[k].hold, k_hold_presets[k].size, &c), "hold preset builds");
        if (k_hold_presets[k].z0_hold > 0.0) c.zone[0].plant.heater_power_w *= (float)(k_hold_presets[k].hold / k_hold_presets[k].z0_hold); /* zone 0 alone is the weak one */
        sweep_preset(k_hold_presets[k].name, &c, trace, table, false, ct, tot);
    }
}

/* The pooled outcome of the grey-box detector over the sweeps (both supply cases): gated, never loosened. Bounds are 1.2 x the measured value
 * (rounded up) at N_SEEDS seeds; the 20-seed research numbers (KILN_SIM_SEED1=20 KILN_SIM_KRS=1, summ.py) are in the plan, section "S2c". */
static void test_gb_summary(void)
{
    TEST_SECTION("grey-box detector: pooled outcome over the sweep");
    static const char *const cn[2] = {"CT model", "no CT"};
    for (int c = 0; c < 2; c++)
        for (int k = 1; k < 3; k++) {
            const sum_cat_t *s = &g_sum[c][k];
            printf("S2C %s %s: n %d MAE %.1f mean %+.1f early %d late %d hold at T_test max %.3f\n", cn[c], k == 1 ? "fast/medium hold-limited" : "6 h hold-limited", s->n, s->n ? s->sabs / s->n : 0.0,
                   s->n ? s->ssum / s->n : 0.0, s->early, s->late, s->hmax);
        }
    printf("S2C false triggers (a kiln that reaches nominal stopped > 20 C short): CT %d, no CT %d; fallbacks to (i) %ld, refits failed %ld\n", g_sum_false_trig[0], g_sum_false_trig[1], g_gb_n_fallback, g_gb_n_fails);
    /* bounds: MAE, mean, early/late counts at N_SEEDS = 5 seeds (measured x 1.2 rounded up; counts measured + 1); the hold at the chosen T_test never above 0.91 */
    static const double mae_b[2][2] = {{14.1, 14.8}, {13.0, 15.6}}, mean_lo[2][2] = {{-1.0, -4.6}, {-1.0, -6.9}}, mean_hi[2][2] = {{5.4, 1.0}, {4.4, 1.0}};
    static const int early_b[2][2] = {{1, 2}, {3, 3}}, late_b[2][2] = {{9, 2}, {6, 2}};
    for (int c = 0; c < 2; c++)
        for (int k = 0; k < 2; k++) {
            const sum_cat_t *t = &g_sum[c][k + 1];
            char msg[200];
            snprintf(msg, sizeof msg, "grey-box %s %s: runs measured (n %d)", cn[c], k ? "6 h kilns" : "fast/medium kilns", t->n);
            TEST_CHECK(t->n > 0, msg);
            if (t->n == 0) continue;
            snprintf(msg, sizeof msg, "grey-box %s %s: MAE %.1f C within %.1f", cn[c], k ? "6 h kilns" : "fast/medium kilns", t->sabs / t->n, mae_b[c][k]);
            TEST_CHECK(t->sabs / t->n <= mae_b[c][k], msg);
            snprintf(msg, sizeof msg, "grey-box %s %s: mean error %+.1f C within [%.1f, %.1f]", cn[c], k ? "6 h kilns" : "fast/medium kilns", t->ssum / t->n, mean_lo[c][k], mean_hi[c][k]);
            TEST_CHECK(t->ssum / t->n >= mean_lo[c][k] && t->ssum / t->n <= mean_hi[c][k], msg);
            snprintf(msg, sizeof msg, "grey-box %s %s: early %d (<= %d), late %d (<= %d), hold at the chosen T_test %.3f (<= 0.91)", cn[c], k ? "6 h kilns" : "fast/medium kilns", t->early, early_b[c][k], t->late, late_b[c][k], t->hmax);
            TEST_CHECK(t->early <= early_b[c][k] && t->late <= late_b[c][k] && t->hmax <= 0.91, msg);
        }
    TEST_CHECK(g_sum_nan[0] == 0 && g_sum_nan[1] == 0 && g_gb_n_nan_ttest == 0, "grey-box detector: every run (hold_1p50 aside) has a finite T_test (no NaN outcome dropped from the pooled statistics)");
    TEST_CHECK(g_sum_false_trig[0] == 0 && g_sum_false_trig[1] == 0, "grey-box detector: no false trigger on any kiln that reaches the nominal T_test (CT and no CT)");
    TEST_CHECK(g_gb_n_fallback == 0 && g_gb_n_fails == 0, "grey-box detector: every zone had a fit at every refit and no judgement fell back to (i) in the sweeps");
}

void run_test_autotune_allzones_ident(void)
{
    TEST_SECTION("autotune_allzones_ident (S2a)");
    test_units();
    test_gb_units();
    printf("S2A sizeof aaz_dwell_t %zu aaz_relay_fit_t %zu aaz_loss_t %zu aaz_gb_zone_t %zu (x3 zones %zu); trace buffer %zu\n", sizeof(aaz_dwell_t), sizeof(aaz_relay_fit_t), sizeof(aaz_loss_t),
           sizeof(aaz_gb_zone_t), 3 * sizeof(aaz_gb_zone_t), sizeof(trace_t));
    trace_t *trace = calloc(1, sizeof(trace_t));
    TEST_CHECK(trace != NULL, "trace buffer");
    if (!trace) return;
    /* the full sweep (every size point and big preset, both supply cases, about 30 s) is the default; KILN_SIM_QUICK runs the subset */
    const bool full = getenv("KILN_SIM_QUICK") == NULL, table = getenv("KILN_SIM_TABLE") != NULL;
    {
        const char *dt = getenv("KILN_SIM_DETECT"); /* i | ii | iii: the OLD headroom detectors, comparison only (default: the grey-box detector b') */
        if (dt) g_det_b = false, g_hr.kind = !strcmp(dt, "ii") ? AAZ_HR_SAT_DUTY : !strcmp(dt, "iii") ? AAZ_HR_RATE_SHORT : AAZ_HR_HOLD_EST;
        if (getenv("KILN_SIM_HR_WIN")) g_hr_win = atoi(getenv("KILN_SIM_HR_WIN")) / (int)DT_S;
        if (getenv("KILN_SIM_HR_THR")) g_hr.hold_duty = atof(getenv("KILN_SIM_HR_THR"));
        if (getenv("KILN_SIM_HR_DELAY")) g_hr_delay = atoi(getenv("KILN_SIM_HR_DELAY")) / (int)DT_S;
        g_nocap = getenv("KILN_SIM_NOCAP") != NULL;
    }
    totals_t tot = {0, getenv("KILN_SIM_REPORT") != NULL, k_miss};
    sweep_all(trace, full, table, CT_MODEL, &tot); /* gated: supply factor from the per-zone CT model */
    totals_t tn = {0, getenv("KILN_SIM_REPORT") != NULL, k_miss_noct};
    if (table) printf("S2A ---- no per-zone CT (supply factor 1), gated against k_miss_noct ----\n");
    sweep_all(trace, full, table, CT_NONE, &tn); /* gated: owner 2026-12-14, silent factor 1 */
    printf("S2A grey-box detector over both sweeps: refits ok %ld failed %ld, zone judgements %ld, fallbacks to (i) %ld\n", g_gb_n_fits, g_gb_n_fails, g_gb_n_judged, g_gb_n_fallback);
    test_gb_summary();
    test_supply_normalisation(trace);
    test_ttest_stop(trace);
    test_gb_fallback(trace);
    test_gb_nan_reading(trace);
    test_gb_hold1p20_seed19(trace);
    free(trace);
}
