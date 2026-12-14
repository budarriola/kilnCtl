// autotune_allzones_ident.h -- S2a of docs/AUTOTUNE_ALL_ZONES_PLAN.md (sections 2.1, 2.2, 7.2): the identification
// arithmetic of the all-zones autotune as PURE functions. No engine wiring, no persistence, no HTTP, no globals, no
// allocation: every function reads caller arrays and writes caller structs. Everything is double.
//
// Rule of section 1.3: no fixed time or temperature constants. Windows, bins and sizes are arguments the caller derives
// from measured quantities (sensor sigma, k', tau_est). The only literals are the plan's own tolerances (2% stationarity,
// 0.3 tau_z window, 0.95 / 0.85 hold duty, 15% mismatch, d >= 0.1, a >= 3h).
//
// Duty convention: every duty array here is DELIVERED power fraction, not the commanded duty: commanded x the realised
// supply factor (CT current where a zone has a CT channel, else the supply estimate) x element health. The plant sees
// power, so delivered duty is the only quantity in which K_i, w_i and k'_i do not move with supply drift.
//
// Target cost (E3 note): these functions run OUTSIDE the control tick, on the autotune worker, and never in an ISR. They are
// not small: aaz_dwell_t is 240 B and aaz_relay_fit_t 160 B (MSVC x64), and the caller arrays are n doubles per zone (a 4 h dwell at
// 10 s is 1440 samples = 11.5 kB per zone per quantity; the relay slice about the same). E3 must NOT put aaz_dwell_t,
// aaz_relay_fit_t or the sample arrays on the 2960 B autotune_engine stack: allocate them once in PSRAM (the S2a test
// prints sizeof for both). Float arrays (half the size, 5.8 kB per zone per quantity at 1440 samples) were NOT measured
// against the gates: pending coordinator decision.
//
// NaN policy (fail closed): a NaN input never produces a go decision: aaz_checkpoint_plan stops, aaz_mismatch_flag flags,
// aaz_relay_next_d does not grow, aaz_m2_balance_duties never commands duty 1.0 for an invalid zone (0 and counted).
//
// Sample timing convention (relay and tangent functions): duty[j] is the duty applied over (j dt, (j+1) dt], temp[j] is the
// reading taken at (j+1) dt. Index 0 is the first sample after the start of the record.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AAZ_MAX_ZONES 3

/* The plan's own tolerances. */
#define AAZ_STATIONARY_TOL 0.02       /* two consecutive 0.3 tau_z windows move less than 2% */
#define AAZ_STATIONARY_WIN_OF_TAU 0.3 /* window length as a fraction of tau_z */
#define AAZ_SAT_DUTY 0.95             /* a ramp / zone at or above this duty is saturated (no k', no relay) */
#define AAZ_HEADROOM_DUTY 0.85        /* owner 2026-12-14: the highest T_test keeps every zone's measured hold at or under this */
#define AAZ_MISMATCH_TOL 0.15         /* measured vs predicted hold duty at T_test: "model mismatch" */
#define AAZ_RELAY_MIN_D 0.1           /* relay amplitude below this is skipped */
#define AAZ_RELAY_AMP_OVER_H 3.0      /* relay amplitude a >= 3 h */

/* ---- delivered duty ---- */
/* commanded x supply factor (supply_factor 1 = nominal). Never feed commanded duty to the functions below. */
double aaz_delivered_duty(double commanded, double supply_factor);

/* ---- small statistics ---- */
/* Robust first-difference sigma: median(|diff|)/0.6745/sqrt(2). work: caller scratch of n-1 doubles. NaN if n < 4. */
double aaz_robust_sigma(const double *y, int n, double *work);
/* Least-squares slope of y against sample index, per second (dt_s per sample). 0 for n < 2. */
double aaz_ls_slope(const double *y, int n, double dt_s);

/* ---- u(t) = u_inf + B exp(-t/tau) fit (dwell and checkpoint hold) ---- */
typedef struct {
    double u_inf, b, tau_s, rms;
    bool ok;
    bool at_edge; /* best tau sat on the grid's upper edge: no visible decay, u_inf is an extrapolation */
} aaz_exp_fit_t;
/* y[k] at t = k dt, n >= 8. tau in [dt/2, 4 n dt]. If tau_fixed_s > 0 only (u_inf, B) are fitted at that tau (prior). */
bool aaz_exp_fit(const double *y, int n, double dt_s, double tau_fixed_s, aaz_exp_fit_t *out);
/* The checkpoint hold has converged when u_inf from the first n - lag samples and from all n agree within `tol`
 * (plan section 11 item 7: u_inf stable within 2% across two successive fits). */
bool aaz_exp_fit_converged(const double *y, int n, int lag, double dt_s, double tol, aaz_exp_fit_t *out_full);
/* Stationarity: the means of the last two consecutive windows of 0.3 max(tau_z, tau_floor) move by less than 2% of the
 * later one. The floor (the checkpoint hold's fitted tau, or the climb tau) stops a long kiln's fast mode from setting a
 * short window that locks onto the fast decay while the slow mode is still moving (size_6h reads K low by 3-6.5%).
 * tau_floor_s <= 0: no floor. */
bool aaz_stationary(const double *y, int n, double dt_s, double tau_z_s, double tau_floor_s);

/* ---- dwell balance (section 2.1 step 3) ---- */
typedef struct {
    int nz;
    aaz_exp_fit_t fit[AAZ_MAX_ZONES];
    double u_inf[AAZ_MAX_ZONES];  /* fitted hold duty (delivered) */
    double u0[AAZ_MAX_ZONES];     /* fitted duty at dwell start, u_inf + B */
    double k_i[AAZ_MAX_ZONES];    /* secant gain (T_hold - T_amb)/u_inf, C per delivered duty */
    double w_i[AAZ_MAX_ZONES];    /* u_inf_i / mean(u_inf) */
    double u_mean;                /* mean of u_inf over the tuned zones: the common hold duty u_hold,c */
    bool soaked[AAZ_MAX_ZONES];
    bool soaked_all;
} aaz_dwell_t;
/* u[i][k], k < n, delivered duty of zone i at period dt. t_hold_c is the held reading. tau_prior_s[i] (may be NULL) fixes
 * tau_z from the checkpoint prior (see aaz_exp_fit). False if any fit failed or u_inf <= 0. */
bool aaz_dwell_balance(const double *const *u, int nz, int n, double dt_s, double t_hold_c, double t_amb_c,
                       const double *tau_prior_s, double tau_floor_s, aaz_dwell_t *out);

/* ---- climb k' and the two-term hold-duty curve (section 2.1 step 2) ---- */
/* k' = r / (mean(u_win) - u_hold(T_win)): r is the LS slope of the reading over the window (C/s). u_hold0 is the hold
 * duty at t_hold_c (the exp fit of the following hold, extrapolated to its start); the window sits below t_hold_c by the
 * ramp's lag, so the hold duty at the window's own temperature is u_hold0 - du_dt (t_hold_c - mean T_win), with du_dt the
 * local slope of the hold-duty curve (0 = no correction). C/s per delivered own duty. */
bool aaz_kprime(const double *temp, const double *u, int n, double dt_s, double u_hold0, double t_hold_c, double du_dt,
                double *r_out, double *k_out, double *du_out);

typedef struct {
    double alpha, beta, t_amb_c, rms;
    bool ok;
} aaz_loss_t;
/* Both coefficients are physical conductances: a fit with alpha < 0 or beta < 0 is not a loss curve (ok = false). The
 * free-constant fit also assumes the ramp's element conductance is LINEAR in temperature (the constant absorbs only a
 * temperature-independent offset); a strongly nonlinear element would leak into alpha/beta. */
/* u_hold(T) = alpha (T - T_amb) + beta (T_K^4 - T_amb_K^4) */
double aaz_loss_u(const aaz_loss_t *m, double t_c);
double aaz_loss_du_dt(const aaz_loss_t *m, double t_c); /* local slope, 1/K_incremental */
/* Fit over the ramp-locked stretch: bins of `bin` samples give (mean T_b, slope r_b, mean u_b); u_hold,b = u_b - r_b/k'.
 * Needs >= 4 bins. The curve is the shape; anchor it with aaz_loss_anchor. */
bool aaz_hold_curve_fit(const double *temp, const double *u, int n, double dt_s, int bin, double kprime, double t_amb_c,
                        aaz_loss_t *out);
/* The checkpoint k' and hold-duty curve together: k' needs the curve's slope, the curve needs k'. Iterates to a fixed
 * point. temp/u: the whole ramp-locked stretch (n samples, the last `win` form the k' window, bins of `bin` samples feed
 * the curve fit). The returned model is anchored at (t_hold_c, u_hold0); re-anchor on the soaked hold afterwards. */
bool aaz_checkpoint_solve(const double *temp, const double *u, int n, double dt_s, int win, int bin, double t_hold_c,
                          double u_hold0, double t_amb_c, aaz_loss_t *loss, double *kprime_out);
/* Variant for a ramp whose per-bin storage term is not well known: u_b = c + alpha x1 + beta x2 over the bins (a free
 * constant c absorbs r/k' and the ramp's element offset). Returns the shape (alpha, beta), c and the fit rms. ok = false
 * when beta < 0 or alpha < 0 (sign check: not a loss curve). */
bool aaz_hold_curve_fit_offset(const double *temp, const double *u, int n, int bin, double t_amb_c, aaz_loss_t *out, double *c_out);
/* Rescale the model so it passes through the soaked hold duty u_hold at t_c. */
bool aaz_loss_anchor(aaz_loss_t *m, double t_c, double u_hold);
/* Exact two-term model through two soaked holds (the T_test check refit). ok = finite and alpha, beta >= 0. */
bool aaz_loss_two_point(double t_amb_c, double t1_c, double u1, double t2_c, double u2, aaz_loss_t *out);
/* |measured - predicted| / measured, and the plan's 15% flag. */
double aaz_mismatch(double predicted, double measured);
bool aaz_mismatch_flag(double predicted, double measured);

typedef struct {
    bool stop;        /* some zone's MEASURED checkpoint hold duty is at or over AAZ_HEADROOM_DUTY, or the run estimate is over the cap */
    bool unconverged; /* the checkpoint hold had not converged (u_inf not stable within 2%): the prediction is flagged and never stops (owner) */
    int worst_zone;
    double worst_u;
} aaz_cp_plan_t;
/* Owner decision 2026-12-14 ("find it while climbing"): no prediction decides the stop or T_test. u_meas[i] is zone i's
 * measured hold duty (delivered, exp fit u_inf) at the checkpoint hold. Stop at the checkpoint only when headroom is already
 * gone there, AND only when that hold converged (owner: an unconverged checkpoint prediction is flagged and can never trigger
 * the stop or the relay skip; 2026-12-14 note: the measured stop applies to converged holds only). A NaN measurement, nz < 1 or
 * a NULL u_meas fails closed (stop); so does an over-cap run estimate. The prediction feeds only the run-time estimate. The relay skip is
 * decided at T_test from the measured hold (d_max < 0.1). */
void aaz_checkpoint_plan(const double *u_meas, int nz, double run_est_s, double run_cap_s, bool hold_converged, aaz_cp_plan_t *out);

/* ---- headroom detector while climbing past the checkpoint (owner 2026-12-14, candidates measured in the S2a harness) ----
 * Evaluated every tick on the trailing window of the ramp for each zone; the climb ends at the first zone that reports gone and
 * the mean reading there becomes T_test. kind HOLD_EST: u_hold_est = mean(u_delivered) - r / k'_ramp (r = LS slope of the window,
 * k' the ramp's own k' from the checkpoint) >= hold_duty; SAT_DUTY: mean commanded duty over the window >= sat_duty;
 * RATE_SHORT: mean commanded duty >= sat_duty AND the measured rate r < rate_frac x the commanded ramp rate. HOLD_EST without a
 * valid k' (NaN, <= 0) (and RATE_SHORT without a commanded rate) degrades to SAT_DUTY. NaN inputs and NaN config duties fail closed
 * (gone). E3 note: n-sample windows are FLAT arrays; a ring buffer must be unrolled to a flat window first. */
typedef enum { AAZ_HR_HOLD_EST = 0, AAZ_HR_SAT_DUTY = 1, AAZ_HR_RATE_SHORT = 2 } aaz_hr_kind_t;
typedef struct { aaz_hr_kind_t kind; double hold_duty, sat_duty, rate_frac; } aaz_hr_cfg_t;
bool aaz_headroom_gone(const aaz_hr_cfg_t *cfg, const double *temp, const double *u_deliv, const double *u_cmd, int n, double dt_s,
                       double kprime, double rate_cmd_c_s, double *metric_out);

/* ---- online two-node grey-box headroom detector (b'), S2c, owner decision 2026-12-14 ----
 * Replaces the detector (i) above as the climb detector; (i) stays as the per-zone fallback while a zone has no usable fit. Judges only at
 * the CURRENT reading (no forward prediction). Per zone the caller keeps one aaz_gb_zone_t (below) and feeds EVERY control sample of the
 * run with aaz_gb_tick (from the autotune start, so the lowpass bank is warm): the per-tick lowpass bank, the 5-min bins and the 10-min
 * window ring all live in it. Every 10 min the caller calls aaz_gb_refit (bins from 30% of the way to T_cp through ramp 1, the checkpoint
 * hold and the climb so far): u = a1 (T - Ta) + a2 (T^4 - Ta^4) + a3 r + a4 Y_tau, Y = T - lowpass_tau(T) (the bin value is the MEAN of the
 * per-tick Y, not a lowpass of bin means: that reads +25 C late), a1, a2, a4 >= 0, a3 > 0, tau from the grid 10 min..27 h CAPPED at
 * tau_cap_frac x the record length (without the cap one seed lands +90 C). u is the COMMANDED duty (CT-delivered changes units at the
 * checkpoint latch). aaz_gb_metric gives mean(u, window) - a3 r - a4 mean(Y): never above the measured duty, so a zone whose measured duty
 * is under hold_duty (0.85) cannot fire. A caller fires when !(metric < hold_duty) (a NaN metric fires: fail closed). aaz_gb_metric
 * returns false while the zone has no fit (no bins yet, no usable fit, a NaN sample): the caller then uses (i) for that zone.
 * E3 NOTES: sizeof(aaz_gb_zone_t) is printed by the S2a test (18 440 B per zone: float bins 192 x (3 + 15) = 13.8 kB, ring 60 x 17 floats
 * = 4.1 kB; 3 zones about 55 kB): allocate once in PSRAM, NEVER on the 2960 B autotune_engine stack. aaz_gb_tick costs about 15 lowpass
 * updates per zone per sample (cheap, may sit in the control tick); aaz_gb_refit costs about 70 k flops per zone (15 taus x 192 bins x a 4x4
 * solve) every 10 min and runs on the autotune worker OUTSIDE the control tick. Float storage, double lowpass states and accumulators. */
#define AAZ_GB_NTAU 15       /* the tau grid size (10 min .. 27 h) */
#define AAZ_GB_MAX_BINS 192  /* 16 h of 5-min bins; when full, neighbouring bins merge exactly (10-min bins, then 20-min ...): a 6 h kiln's record is 24-40 h */
#define AAZ_GB_MAX_WIN 60    /* ring / window samples (10 min at 10 s) */
typedef struct {
    bool ok;
    int tau_idx;
    double tau_s, a[4]; /* a1 (T - Ta), a2 (T^4 - Ta^4) x 1e-9, a3 r (C/s), a4 Y */
    double rms;
    int nb;
} aaz_gb_fit_t;
typedef struct {
    /* configuration */
    bool cfg_ok;
    int bin_n, win_n;
    double dt_s, t_amb_c, t_start_c, tau_cap_frac, al[AAZ_GB_NTAU];
    /* per-sample state */
    long ticks;
    bool bad; /* a NaN sample was seen: no model for the rest of the run */
    double lp[AAZ_GB_NTAU];
    int rn, rpos;
    float rt[AAZ_GB_MAX_WIN], rc[AAZ_GB_MAX_WIN], ry[AAZ_GB_NTAU][AAZ_GB_MAX_WIN];
    /* bins */
    bool started;
    int in_bin, nbins, blen, decim; /* blen: samples per bin now (bin_n, doubled by each merge), decim: merges so far */
    double s_t, s_u, s_kt, s_y[AAZ_GB_NTAU];
    float tb[AAZ_GB_MAX_BINS], ub[AAZ_GB_MAX_BINS], rb[AAZ_GB_MAX_BINS], yb[AAZ_GB_NTAU][AAZ_GB_MAX_BINS];
    aaz_gb_fit_t fit;
} aaz_gb_zone_t;
/* bin_n samples per bin (30 at 10 s), win_n window samples (<= AAZ_GB_MAX_WIN), t_start_c the reading from which bins are collected
 * (T_amb + 0.3 (T_cp - T_amb)), tau_cap_frac 0.33. False (and an unusable zone) on bad arguments. */
bool aaz_gb_init(aaz_gb_zone_t *z, double dt_s, int bin_n, int win_n, double t_amb_c, double t_start_c, double tau_cap_frac);
void aaz_gb_tick(aaz_gb_zone_t *z, double t_c, double u_cmd);
/* Refit; on failure the previous model (if any) is kept. True when this call produced a model. */
bool aaz_gb_refit(aaz_gb_zone_t *z);
/* The measured-duty metric over the last win_n samples; false when the zone has no model (NaN metric_out). */
bool aaz_gb_metric(const aaz_gb_zone_t *z, double *metric_out);

/* ---- tangent L at the cold start ---- */
/* temp[j] after a duty step at index 0 (the baseline is baseline_c), LS slope over `win` samples; the tangent through the
 * steepest window crosses the baseline at L (seconds after the step). False if no rising window or L <= 0. */
bool aaz_tangent_l(const double *temp, int n, double dt_s, double baseline_c, int win, double *l_out, double *slope_out);

/* ---- relay on the mean (section 2.1 step 4) ---- */
typedef struct {
    double d;            /* half amplitude used (after the clamp) */
    double d_max;        /* largest d that keeps every branch in [0,1] */
    double u_hi[AAZ_MAX_ZONES], u_lo[AAZ_MAX_ZONES]; /* commanded duty per zone on each branch: w_i (u_hold,c +- d) */
    bool skip;           /* d_max < 0.1: the relay is skipped and L comes from the tangent */
} aaz_relay_levels_t;
/* The relay is centred on the MEASURED hold u_hold_c (the mean delivered hold duty, in commanded units by the caller). */
bool aaz_relay_levels(double u_hold_c, const double *w, int nz, double d_want, aaz_relay_levels_t *out);
/* Next d from the measured fundamental amplitude a of the mean reading: unchanged when a >= 3 h, else grown, clamped. */
double aaz_relay_next_d(double d, double a_c, double h_c, double d_max);

typedef struct {
    bool ok;
    int cycles;                    /* whole cycles used (4) */
    double tu_s;                   /* oscillation period over the window */
    double w_rad_s;
    double u1_c, a_c, gain_c, phase_c_rad; /* common input / mean reading fundamental amplitudes, |G_c|, lag */
    double d_eff;                  /* (pi/4) u1_c: the equivalent square-wave half amplitude of the delivered u_c */
    double ku_c_df;                /* 4 d_eff/(pi a_c) = 1/|G_c| */
    double hi_over_lo;             /* time at the high level over time at the low level in the window */
    double mean_t_c;               /* mean of the mean reading over the window */
    double ku_i[AAZ_MAX_ZONES];    /* 1/|G_i|, G_i = Y_i1/U_i1 (own delivered duty) */
    double phase_i_rad[AAZ_MAX_ZONES]; /* lag of zone i's reading behind its own duty, [0, 2 pi) */
    double a_i[AAZ_MAX_ZONES];     /* zone reading fundamental amplitude */
} aaz_relay_fit_t;
/* t_mean[k] mean of the tuned readings, uc[k] common delivered duty (mean_i u_i/w_i), tz[i][k] zone readings, uz[i][k]
 * delivered zone duties. Whole cycles are found from rising edges of uc. Needs 5 rising edges (4 whole cycles). */
bool aaz_relay_fit(const double *t_mean, const double *uc, const double *const *tz, const double *const *uz, int nz, int n,
                   double dt_s, aaz_relay_fit_t *out);

/* ---- Ku/Tu + K -> FOPDT, and the per-zone phase -> L_i ---- */
typedef struct {
    double k, tau_s, l_s;
    bool ok;
} aaz_fopdt_t;
/* FOPDT matched at the ultimate point: tau = sqrt((K Ku)^2 - 1)/wu, L = (pi - atan(wu tau))/wu, wu = 2 pi/Tu. */
bool aaz_fopdt_from_ku_tu(double k, double ku, double tu_s, aaz_fopdt_t *out);
/* FOPDT matched at any measured point: |G| = gain, lag phase_lag_rad at w. tau = sqrt((K/gain)^2 - 1)/w,
 * L = (phase - atan(w tau))/w. k is the INCREMENTAL gain (1/du_hold_dT), not the secant. ok needs K/gain > 1 and L > 0. */
bool aaz_fopdt_at_w(double k_inc, double gain, double phase_lag_rad, double w_rad_s, aaz_fopdt_t *out);

/* The ultimate point of the FOPDT matched at a measured point: w_u where atan(w tau) + w L = pi, Tu = 2 pi/w_u,
 * Ku = sqrt(1 + (w_u tau)^2)/K. Corrects the relay's oscillation period (hysteresis, harmonics) to the ultimate period. */
bool aaz_ultimate_point(const aaz_fopdt_t *f, double *tu_s, double *ku);
/* NOTE for S4 / the gain rule: use THIS matched Ku (and Tu), not aaz_relay_fit_t.ku_c_df. The describing-function Ku
 * 4d/(pi a) is biased against the exact ultimate gain by the relay hysteresis and harmonics (S2a prints the bias). */

/* ---- M2: open-loop balanced step from rest (section 2.2) ---- */
/* temp[j] after a duty step u_step at index 0 from baseline_c; fits K u (1 - exp(-(t-L)/tau)); k = K (per duty). */
bool aaz_step_fit(const double *temp, int n, double dt_s, double baseline_c, double u_step, aaz_fopdt_t *out);
/* u_i = (T_aim - T_i0)/K_i, clamped to [0,1]; returns the number of zones that hit the clamp. */
int aaz_m2_balance_duties(const double *k_i, const double *t0_c, int nz, double t_aim_c, double *u_out);

#ifdef __cplusplus
}
#endif
