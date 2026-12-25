// autotune_allzones_ident.c -- see the header. Pure functions, doubles, caller buffers, no globals.
#include "autotune_allzones_ident.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef ESP_PLATFORM /* host only: every exp() in this file is counted (a test asserts one per fit pass, not one per sample) */
uint32_t aaz_exp_libm_calls;
static double aaz_counted_exp(double x)
{
    aaz_exp_libm_calls++;
    return (exp)(x);
}
#define exp(x) aaz_counted_exp(x)
#endif

#define AAZ_PI 3.14159265358979323846

double aaz_delivered_duty(double commanded, double supply_factor) { return commanded * supply_factor; }

double aaz_robust_sigma(const double *y, int n, double *work)
{
    if (!y || !work || n < 4) return NAN;
    for (int k = 0; k + 1 < n; k++) work[k] = fabs(y[k + 1] - y[k]);
    for (int i = 1; i < n - 1; i++) { /* insertion sort: no qsort frame on the engine task's stack */
        const double v = work[i];
        int j = i - 1;
        while (j >= 0 && work[j] > v) { work[j + 1] = work[j]; j--; }
        work[j + 1] = v;
    }
    int m = n - 1;
    double med = (m & 1) ? work[m / 2] : 0.5 * (work[m / 2 - 1] + work[m / 2]);
    return med / 0.6745 / sqrt(2.0);
}

double aaz_ls_slope(const double *y, int n, double dt_s)
{
    if (!y || n < 2 || !(dt_s > 0.0)) return 0.0;
    double xm = 0.5 * (n - 1), ym = 0.0;
    for (int k = 0; k < n; k++) ym += y[k];
    ym /= n;
    double sxy = 0.0, sxx = 0.0;
    for (int k = 0; k < n; k++) {
        sxy += (k - xm) * (y[k] - ym);
        sxx += (k - xm) * (k - xm);
    }
    return sxx > 0.0 ? sxy / sxx / dt_s : 0.0;
}

/* ---- u(t) = u_inf + B exp(-t/tau) ---- */

uint32_t aaz_ident_exp_calls;
#ifndef ESP_PLATFORM
uint32_t aaz_fit_yield_calls;
#endif

/* Linear LS of (y - ym) on [1, e^{-t/tau}] at a fixed tau; returns the SSE (+inf when degenerate). */
static double exp_lsq(const double *y, int n, double dt_s, double ym, double tau, double *u_out, double *b_out)
{
    double se = 0.0, see = 0.0, sey = 0.0, sy = 0.0, syy = 0.0;
    const double r = exp(-dt_s / tau); /* one exp per pass: the decay is carried by recurrence e_k = r^k (a soft-double exp per sample starved idle) */
    aaz_ident_exp_calls++;
    if ((aaz_ident_exp_calls & 7u) == 0u) AAZ_FIT_YIELD();
    double e = 1.0;
    for (int k = 0; k < n; k++, e *= r) {
        double v = y[k] - ym;
        se += e;
        see += e * e;
        sey += e * v;
        sy += v;
        syy += v * v;
    }
    double det = n * see - se * se;
    if (!(det > 1e-12 * n * see)) return INFINITY;
    double u = (see * sy - se * sey) / det;
    double b = (n * sey - se * sy) / det;
    if (u_out) *u_out = u + ym;
    if (b_out) *b_out = b;
    double sse = syy - u * sy - b * sey;
    return sse < 0.0 ? 0.0 : sse;
}

bool aaz_exp_fit(const double *y, int n, double dt_s, double tau_fixed_s, aaz_exp_fit_t *out)
{
    if (!y || !out || n < 8 || !(dt_s > 0.0)) return false;
    memset(out, 0, sizeof(*out));
    double ym = 0.0;
    for (int k = 0; k < n; k++) ym += y[k];
    ym /= n;
    double u, b, sse;
    if (tau_fixed_s > 0.0) {
        sse = exp_lsq(y, n, dt_s, ym, tau_fixed_s, &u, &b);
        if (!isfinite(sse)) return false;
        out->u_inf = u, out->b = b, out->tau_s = tau_fixed_s, out->rms = sqrt(sse / n), out->ok = true;
        return true;
    }
    const int grid = 64;
    const double t_lo = 0.5 * dt_s, t_hi = 4.0 * n * dt_s;
    const double ratio = pow(t_hi / t_lo, 1.0 / (grid - 1));
    double best = INFINITY;
    int bi = -1;
    for (int g = 0; g < grid; g++) {
        double s = exp_lsq(y, n, dt_s, ym, t_lo * pow(ratio, g), NULL, NULL);
        if (s < best) best = s, bi = g;
    }
    if (bi < 0) return false;
    /* golden section on ln tau between the neighbours of the best grid point */
    double a = log(t_lo * pow(ratio, bi > 0 ? bi - 1 : 0)), c = log(t_lo * pow(ratio, bi < grid - 1 ? bi + 1 : grid - 1));
    const double gr = 0.6180339887498949;
    double x1 = c - gr * (c - a), x2 = a + gr * (c - a);
    double f1 = exp_lsq(y, n, dt_s, ym, exp(x1), NULL, NULL), f2 = exp_lsq(y, n, dt_s, ym, exp(x2), NULL, NULL);
    for (int it = 0; it < 30; it++) {
        if (f1 < f2) {
            c = x2, x2 = x1, f2 = f1;
            x1 = c - gr * (c - a);
            f1 = exp_lsq(y, n, dt_s, ym, exp(x1), NULL, NULL);
        } else {
            a = x1, x1 = x2, f1 = f2;
            x2 = a + gr * (c - a);
            f2 = exp_lsq(y, n, dt_s, ym, exp(x2), NULL, NULL);
        }
    }
    double tau = exp(f1 < f2 ? x1 : x2);
    if (best <= (f1 < f2 ? f1 : f2) || !isfinite(f1 < f2 ? f1 : f2)) tau = t_lo * pow(ratio, bi);
    sse = exp_lsq(y, n, dt_s, ym, tau, &u, &b);
    if (!isfinite(sse)) return false;
    out->u_inf = u, out->b = b, out->tau_s = tau, out->rms = sqrt(sse / n), out->ok = true;
    out->at_edge = (bi == grid - 1);
    return true;
}

bool aaz_exp_fit_converged_with(const double *y, int n, int lag, double dt_s, double tol, const aaz_exp_fit_t *full)
{
    aaz_exp_fit_t a;
    if (!full || !full->ok || lag < 1 || n - lag < 8 || !aaz_exp_fit(y, n - lag, dt_s, 0.0, &a)) return false;
    return !a.at_edge && !full->at_edge && fabs(a.u_inf - full->u_inf) <= tol * fabs(full->u_inf);
}

bool aaz_exp_fit_converged(const double *y, int n, int lag, double dt_s, double tol, aaz_exp_fit_t *out_full)
{
    aaz_exp_fit_t b;
    if (lag < 1 || n - lag < 8 || !aaz_exp_fit(y, n, dt_s, 0.0, &b)) return false;
    if (out_full) *out_full = b;
    return aaz_exp_fit_converged_with(y, n, lag, dt_s, tol, &b);
}

bool aaz_stationary(const double *y, int n, double dt_s, double tau_z_s, double tau_floor_s)
{
    if (!y || !(tau_z_s > 0.0) || !(dt_s > 0.0)) return false;
    double tau = (tau_floor_s > tau_z_s) ? tau_floor_s : tau_z_s;
    int w = (int)ceil(AAZ_STATIONARY_WIN_OF_TAU * tau / dt_s);
    if (w < 6 || 2 * w > n) return false;
    double m1 = 0.0, m2 = 0.0;
    for (int k = n - 2 * w; k < n - w; k++) m1 += y[k];
    for (int k = n - w; k < n; k++) m2 += y[k];
    m1 /= w, m2 /= w;
    return fabs(m2 - m1) < AAZ_STATIONARY_TOL * fabs(m2);
}

bool aaz_dwell_balance(const double *const *u, int nz, int n, double dt_s, double t_hold_c, double t_amb_c,
                       const double *tau_prior_s, double tau_floor_s, aaz_dwell_t *out)
{
    if (!u || !out || nz < 1 || nz > AAZ_MAX_ZONES || n < 8 || !(t_hold_c > t_amb_c)) return false;
    memset(out, 0, sizeof(*out));
    out->nz = nz;
    double sum = 0.0;
    out->soaked_all = true;
    for (int i = 0; i < nz; i++) {
        if (!aaz_exp_fit(u[i], n, dt_s, tau_prior_s ? tau_prior_s[i] : 0.0, &out->fit[i])) return false;
        out->u_inf[i] = out->fit[i].u_inf;
        out->u0[i] = out->fit[i].u_inf + out->fit[i].b;
        if (!(out->u_inf[i] > 0.0)) return false;
        out->k_i[i] = (t_hold_c - t_amb_c) / out->u_inf[i];
        out->soaked[i] = aaz_stationary(u[i], n, dt_s, out->fit[i].tau_s, tau_floor_s);
        if (!out->soaked[i]) out->soaked_all = false;
        sum += out->u_inf[i];
    }
    out->u_mean = sum / nz;
    for (int i = 0; i < nz; i++) out->w_i[i] = out->u_inf[i] / out->u_mean;
    return true;
}

/* ---- climb and the loss model ---- */

bool aaz_kprime(const double *temp, const double *u, int n, double dt_s, double u_hold0, double t_hold_c, double du_dt,
                double *r_out, double *k_out, double *du_out)
{
    if (!temp || !u || n < 4 || !k_out) return false;
    double r = aaz_ls_slope(temp, n, dt_s), um = 0.0, tm = 0.0;
    for (int k = 0; k < n; k++) um += u[k], tm += temp[k];
    um /= n, tm /= n;
    double du = um - (u_hold0 - du_dt * (t_hold_c - tm));
    if (r_out) *r_out = r;
    if (!(r > 0.0) || !(du > 0.0)) return false;
    *k_out = r / du;
    if (du_out) *du_out = du;
    return true;
}

static double kelvin4(double t_c) { double k = t_c + 273.15; return k * k * k * k; }

double aaz_loss_u(const aaz_loss_t *m, double t_c)
{
    return m->alpha * (t_c - m->t_amb_c) + m->beta * (kelvin4(t_c) - kelvin4(m->t_amb_c));
}

double aaz_loss_du_dt(const aaz_loss_t *m, double t_c)
{
    double k = t_c + 273.15;
    return m->alpha + 4.0 * m->beta * k * k * k;
}

bool aaz_hold_curve_fit(const double *temp, const double *u, int n, double dt_s, int bin, double kprime, double t_amb_c,
                        aaz_loss_t *out)
{
    if (!temp || !u || !out || bin < 4 || !(kprime > 0.0) || !(dt_s > 0.0)) return false;
    memset(out, 0, sizeof(*out));
    int nb = n / bin;
    if (nb < 4) return false;
    const double sc = 1e-9;
    double s11 = 0, s12 = 0, s22 = 0, s1y = 0, s2y = 0, syy = 0;
    for (int b = 0; b < nb; b++) {
        const double *tb = temp + b * bin, *ub = u + b * bin;
        double tm = 0, um = 0;
        for (int k = 0; k < bin; k++) tm += tb[k], um += ub[k];
        tm /= bin, um /= bin;
        double uh = um - aaz_ls_slope(tb, bin, dt_s) / kprime;
        double x1 = tm - t_amb_c, x2 = (kelvin4(tm) - kelvin4(t_amb_c)) * sc;
        s11 += x1 * x1, s12 += x1 * x2, s22 += x2 * x2, s1y += x1 * uh, s2y += x2 * uh, syy += uh * uh;
    }
    double det = s11 * s22 - s12 * s12;
    if (!(fabs(det) > 1e-12 * s11 * s22)) return false;
    double a = (s22 * s1y - s12 * s2y) / det, b = (s11 * s2y - s12 * s1y) / det;
    double sse = syy - a * s1y - b * s2y;
    out->alpha = a, out->beta = b * sc, out->t_amb_c = t_amb_c, out->rms = sqrt((sse > 0 ? sse : 0) / nb);
    out->ok = isfinite(a) && isfinite(b);
    return out->ok;
}

bool aaz_checkpoint_solve(const double *temp, const double *u, int n, double dt_s, int win, int bin, double t_hold_c,
                          double u_hold0, double t_amb_c, aaz_loss_t *loss, double *kprime_out)
{
    if (!temp || !u || !loss || !kprime_out || win < 4 || win > n) return false;
    double slope = 0.0, k = 0.0, tm = 0.0;
    for (int j = n - win; j < n; j++) tm += temp[j];
    tm /= win;
    for (int it = 0; it < 12; it++) {
        double knew;
        if (!aaz_kprime(temp + n - win, u + n - win, win, dt_s, u_hold0, t_hold_c, slope, NULL, &knew, NULL)) return false;
        if (!aaz_hold_curve_fit(temp, u, n, dt_s, bin, knew, t_amb_c, loss) || !aaz_loss_anchor(loss, t_hold_c, u_hold0)) return false;
        slope = aaz_loss_du_dt(loss, 0.5 * (tm + t_hold_c));
        bool done = it > 0 && fabs(knew - k) < 1e-5 * knew;
        k = knew;
        if (done) break;
    }
    *kprime_out = k;
    return true;
}

bool aaz_hold_curve_fit_offset(const double *temp, const double *u, int n, int bin, double t_amb_c, aaz_loss_t *out, double *c_out)
{
    if (!temp || !u || !out || bin < 4) return false;
    memset(out, 0, sizeof(*out));
    int nb = n / bin;
    if (nb < 5) return false;
    const double sc = 1e-9;
    double a[3][4];
    memset(a, 0, sizeof(a));
    for (int b = 0; b < nb; b++) {
        double tm = 0, um = 0;
        for (int k = 0; k < bin; k++) tm += temp[b * bin + k], um += u[b * bin + k];
        tm /= bin, um /= bin;
        double x[3] = {1.0, tm - t_amb_c, (kelvin4(tm) - kelvin4(t_amb_c)) * sc};
        for (int i = 0; i < 3; i++) {
            for (int j = 0; j < 3; j++) a[i][j] += x[i] * x[j];
            a[i][3] += x[i] * um;
        }
    }
    for (int c = 0; c < 3; c++) {
        int p = c;
        for (int r = c + 1; r < 3; r++) if (fabs(a[r][c]) > fabs(a[p][c])) p = r;
        if (fabs(a[p][c]) < 1e-12) return false;
        for (int j = 0; j < 4; j++) { double t = a[c][j]; a[c][j] = a[p][j]; a[p][j] = t; }
        for (int r = 0; r < 3; r++) if (r != c) { double f = a[r][c] / a[c][c]; for (int j = c; j < 4; j++) a[r][j] -= f * a[c][j]; }
    }
    double c0 = a[0][3] / a[0][0], al = a[1][3] / a[1][1], be = a[2][3] / a[2][2];
    out->alpha = al, out->beta = be * sc, out->t_amb_c = t_amb_c;
    double sse = 0.0; /* direct residuals: the normal-equation form cancels catastrophically */
    for (int b = 0; b < nb; b++) {
        double tm = 0, um = 0;
        for (int k = 0; k < bin; k++) tm += temp[b * bin + k], um += u[b * bin + k];
        tm /= bin, um /= bin;
        double r = um - (c0 + al * (tm - t_amb_c) + be * (kelvin4(tm) - kelvin4(t_amb_c)) * sc);
        sse += r * r;
    }
    out->rms = sqrt(sse / nb);
    out->ok = isfinite(c0) && isfinite(al) && isfinite(be) && al >= 0.0 && be >= 0.0;
    if (c_out) *c_out = c0;
    return out->ok;
}

bool aaz_loss_anchor(aaz_loss_t *m, double t_c, double u_hold)
{
    if (!m || !m->ok) return false;
    double cur = aaz_loss_u(m, t_c);
    if (!(cur > 0.0) || !(u_hold > 0.0)) return false;
    double s = u_hold / cur;
    m->alpha *= s, m->beta *= s;
    return true;
}

bool aaz_loss_two_point(double t_amb_c, double t1_c, double u1, double t2_c, double u2, aaz_loss_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    const double sc = 1e-9;
    double a1 = t1_c - t_amb_c, b1 = (kelvin4(t1_c) - kelvin4(t_amb_c)) * sc;
    double a2 = t2_c - t_amb_c, b2 = (kelvin4(t2_c) - kelvin4(t_amb_c)) * sc;
    double det = a1 * b2 - a2 * b1;
    if (!(fabs(det) > 1e-12 * fabs(a1 * b2))) return false;
    double a = (u1 * b2 - u2 * b1) / det, b = (a1 * u2 - a2 * u1) / det;
    out->alpha = a, out->beta = b * sc, out->t_amb_c = t_amb_c;
    out->ok = isfinite(a) && isfinite(b) && a >= 0.0 && b >= 0.0;
    return out->ok;
}

double aaz_mismatch(double predicted, double measured) { return fabs(measured - predicted) / fabs(measured); }
bool aaz_mismatch_flag(double predicted, double measured) { return !(aaz_mismatch(predicted, measured) <= AAZ_MISMATCH_TOL); }

void aaz_checkpoint_plan(const double *u_meas, int nz, double run_est_s, double run_cap_s, bool hold_converged, aaz_cp_plan_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->worst_u = -INFINITY;
    out->unconverged = !hold_converged;
    bool stop = false;
    if (!u_meas || nz < 1) { out->stop = true, out->worst_zone = -1, out->worst_u = NAN; return; } /* nothing measured: fail closed */
    for (int i = 0; i < nz; i++) {
        if (!isfinite(u_meas[i])) { out->stop = true, out->worst_zone = i, out->worst_u = u_meas[i]; return; } /* fail closed */
        if (u_meas[i] > out->worst_u) out->worst_u = u_meas[i], out->worst_zone = i;
        /* owner: an unconverged checkpoint prediction is flagged and can never trigger the stop; only a converged hold does */
        if (hold_converged && u_meas[i] >= AAZ_HEADROOM_DUTY) stop = true;
    }
    if (run_cap_s > 0.0 && (run_est_s > run_cap_s || !isfinite(run_est_s))) stop = true;
    out->stop = stop;
}

bool aaz_headroom_gone(const aaz_hr_cfg_t *cfg, const double *temp, const double *u_deliv, const double *u_cmd, int n, double dt_s,
                       double kprime, double rate_cmd_c_s, double *metric_out)
{
    if (metric_out) *metric_out = NAN;
    if (!cfg || !temp || !u_cmd || n < 4 || !(dt_s > 0.0)) return true; /* fail closed */
    aaz_hr_kind_t kind = cfg->kind;
    if (!isfinite(cfg->hold_duty) || !isfinite(cfg->sat_duty) || (kind == AAZ_HR_RATE_SHORT && !isfinite(cfg->rate_frac))) return true; /* bad config: fail closed */
    /* a NaN or non-positive k' falls back to the (ii) saturation test */
    if (kind == AAZ_HR_HOLD_EST && (!u_deliv || !(kprime > 0.0) || !isfinite(kprime))) kind = AAZ_HR_SAT_DUTY; /* no k': the plain saturation test */
    if (kind == AAZ_HR_RATE_SHORT && !(rate_cmd_c_s > 0.0)) kind = AAZ_HR_SAT_DUTY;
    double mc = 0.0;
    for (int k = 0; k < n; k++) mc += u_cmd[k];
    mc /= n;
    if (!isfinite(mc)) return true;
    if (kind == AAZ_HR_SAT_DUTY) {
        if (metric_out) *metric_out = mc;
        return mc >= cfg->sat_duty;
    }
    double r = aaz_ls_slope(temp, n, dt_s);
    if (!isfinite(r)) return true;
    if (kind == AAZ_HR_RATE_SHORT) {
        if (metric_out) *metric_out = r / rate_cmd_c_s;
        return mc >= cfg->sat_duty && r < cfg->rate_frac * rate_cmd_c_s;
    }
    double mu = 0.0;
    for (int k = 0; k < n; k++) mu += u_deliv[k];
    mu /= n;
    double ue = mu - r / kprime; /* the hold duty at the window's own temperature: what the zone would need standing still */
    if (metric_out) *metric_out = ue;
    if (!isfinite(ue)) return true;
    return ue >= cfg->hold_duty;
}

/* ---- online two-node grey-box headroom detector (b') ---- see the header ---- */
static const double k_gb_taus[AAZ_GB_NTAU] = AAZ_GB_TAUS_S;

static double gb_k4(double t_c)
{
    double k = t_c + 273.15;
    return k * k * k * k;
}

bool aaz_gb_init(aaz_gb_zone_t *z, double dt_s, int bin_n, int win_n, double t_amb_c, double t_start_c, double tau_cap_frac, double kprime_cold)
{
    if (!z) return false;
    memset(z, 0, sizeof *z);
    if (!(dt_s > 0.0) || bin_n < 2 || win_n < 4 || win_n > AAZ_GB_MAX_WIN || !isfinite(t_amb_c) || !isfinite(t_start_c) || !(tau_cap_frac > 0.0)) return false;
    z->bin_n = bin_n, z->win_n = win_n, z->dt_s = dt_s, z->t_amb_c = t_amb_c, z->t_start_c = t_start_c, z->tau_cap_frac = tau_cap_frac;
    z->kprime_cold = (isfinite(kprime_cold) && kprime_cold > 0.0) ? kprime_cold : 0.0; /* 0: no a3 plausibility clamp */
    for (int j = 0; j < AAZ_GB_NTAU; j++) z->al[j] = 1.0 - exp(-dt_s / k_gb_taus[j]);
    z->cfg_ok = true;
    return true;
}

/* Bins full: merge neighbours pairwise (exact: the means average, the slope combines from the two slopes and the step between the means). */
static void gb_merge(aaz_gb_zone_t *z)
{
    const double l = z->blen, sxx_h = l * (l * l - 1.0) / 12.0, sxx = 2.0 * l * (4.0 * l * l - 1.0) / 12.0;
    for (int b = 0; b < AAZ_GB_MAX_BINS / 2; b++) {
        const int a = 2 * b, c = 2 * b + 1;
        const unsigned char bad = (unsigned char)(z->bb[a] | z->bb[c]);
        if (bad) { z->bb[b] = 1, z->tb[b] = z->ub[b] = z->rb[b] = 0.0f; for (int j = 0; j < AAZ_GB_NTAU; j++) z->yb[j][b] = 0.0f; continue; }
        z->bb[b] = 0;
        double m1 = z->tb[a], m2 = z->tb[c];
        double sxy = (z->rb[a] + z->rb[c]) * sxx_h * z->dt_s + 0.5 * l * l * (m2 - m1);
        z->tb[b] = (float)(0.5 * (m1 + m2)), z->ub[b] = (float)(0.5 * ((double)z->ub[a] + z->ub[c])), z->rb[b] = (float)(sxy / sxx / z->dt_s);
        for (int j = 0; j < AAZ_GB_NTAU; j++) z->yb[j][b] = (float)(0.5 * ((double)z->yb[j][a] + z->yb[j][c]));
    }
    z->nbins = AAZ_GB_MAX_BINS / 2, z->blen *= 2, z->decim++;
}

void aaz_gb_mark_held(aaz_gb_zone_t *z)
{
    if (z && z->cfg_ok) { z->held_now = true; if (z->started) z->bin_bad = true; }
}

void aaz_gb_tick(aaz_gb_zone_t *z, double t_c, double u_cmd)
{
    if (!z || !z->cfg_ok) return;
    if (z->held_now) { /* tcdrop L1/MED-3: a held value is not a sample: no filter step, no tick, but the ring advances with a marked slot (the time axis stays true) */
        z->held_now = false;
        const int hp = z->rpos;
        if (z->rh[hp]) z->rheld--;
        z->rt[hp] = z->rc[hp] = 0.0f;
        for (int j = 0; j < AAZ_GB_NTAU; j++) z->ry[j][hp] = 0.0f;
        z->rh[hp] = 1, z->rheld++;
        z->rpos = (hp + 1) % z->win_n;
        if (z->rn < z->win_n) z->rn++;
        return;
    }
    if (!isfinite(t_c) || !isfinite(u_cmd)) { z->bad = true; return; } /* fail closed: no model for the rest of the run */
    if (z->ticks == 0)
        for (int j = 0; j < AAZ_GB_NTAU; j++) z->lp[j] = t_c;
    z->ticks++;
    double y[AAZ_GB_NTAU];
    for (int j = 0; j < AAZ_GB_NTAU; j++) {
        z->lp[j] += z->al[j] * (t_c - z->lp[j]);
        y[j] = t_c - z->lp[j];
    }
    int p = z->rpos;
    if (z->rh[p]) { z->rh[p] = 0; z->rheld--; }
    z->rt[p] = (float)t_c, z->rc[p] = (float)u_cmd;
    for (int j = 0; j < AAZ_GB_NTAU; j++) z->ry[j][p] = (float)y[j];
    z->rpos = (p + 1) % z->win_n;
    if (z->rn < z->win_n) z->rn++;
    if (!z->started && t_c >= z->t_start_c) z->started = true;
    if (!z->started) return;
    z->s_t += t_c, z->s_u += u_cmd, z->s_kt += (double)z->in_bin * t_c;
    for (int j = 0; j < AAZ_GB_NTAU; j++) z->s_y[j] += y[j];
    if (!z->blen) z->blen = z->bin_n;
    if (++z->in_bin < z->blen) return;
    if (z->bin_bad) { /* tcdrop M4/LOW 1: a held sample fell in this bin: it is not a measurement; the bin keeps its index, flagged, and is dropped from the fit and the merge */
        const int bi = z->nbins++;
        z->bin_bad = false, z->bb[bi] = 1, z->tb[bi] = z->ub[bi] = z->rb[bi] = 0.0f;
        for (int j = 0; j < AAZ_GB_NTAU; j++) z->yb[j][bi] = 0.0f;
        if (z->nbins == AAZ_GB_MAX_BINS) gb_merge(z);
        z->in_bin = 0, z->s_t = z->s_u = z->s_kt = 0.0;
        for (int j = 0; j < AAZ_GB_NTAU; j++) z->s_y[j] = 0.0;
        return;
    }
    const double n = z->blen, kbar = 0.5 * (n - 1.0), sxx = n * (n * n - 1.0) / 12.0;
    int b = z->nbins++;
    z->bb[b] = 0;
    z->tb[b] = (float)(z->s_t / n), z->ub[b] = (float)(z->s_u / n);
    z->rb[b] = (float)((z->s_kt - kbar * z->s_t) / sxx / z->dt_s);
    for (int j = 0; j < AAZ_GB_NTAU; j++) z->yb[j][b] = (float)(z->s_y[j] / n); /* the mean of the per-sample Y */
    z->in_bin = 0, z->s_t = z->s_u = z->s_kt = 0.0;
    for (int j = 0; j < AAZ_GB_NTAU; j++) z->s_y[j] = 0.0;
    if (z->nbins == AAZ_GB_MAX_BINS) gb_merge(z);
}

/* The tau-independent part of the normal equations (columns x0 = T - Ta, x1 = (T^4 - Ta^4) 1e-9, x2 = r) and y.y; per tau only the Y column is added. */
typedef struct { double g[3][3], h[3], yy; } gb_base_t;

/* One tau: the sign-constrained least squares (active-set: drop the most negative of a1, a2, a4 and refit) from the Gram matrix alone.
 * col = {x0.Y, x1.Y, x2.Y, Y.Y, Y.u}; SSE = y.y - 2 a.h + a.G.a (no second pass over the bins). */
static bool gb_solve(const gb_base_t *bs, const double col[5], double a[4], double *sse_out)
{
    double g[4][4], h[4];
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) g[r][c] = bs->g[r][c];
        g[r][3] = g[3][r] = col[r];
        h[r] = bs->h[r];
    }
    g[3][3] = col[3], h[3] = col[4];
    bool act[4] = {true, true, true, true};
    bool ok = false;
    for (int it = 0; it < 4; it++) {
        double sc[4], m[4][5];
        int idx[4], q = 0;
        for (int c = 0; c < 4; c++) if (act[c]) idx[q++] = c;
        for (int r = 0; r < q; r++) sc[r] = g[idx[r]][idx[r]] > 0.0 ? 1.0 / sqrt(g[idx[r]][idx[r]]) : 1.0;
        for (int r = 0; r < q; r++) {
            for (int c = 0; c < q; c++) m[r][c] = g[idx[r]][idx[c]] * sc[r] * sc[c];
            m[r][q] = h[idx[r]] * sc[r];
        }
        bool sing = false;
        for (int c = 0; c < q && !sing; c++) {
            int pv = c;
            for (int r = c + 1; r < q; r++) if (fabs(m[r][c]) > fabs(m[pv][c])) pv = r;
            if (fabs(m[pv][c]) < 1e-12) { sing = true; break; }
            for (int k = 0; k <= q; k++) { double t = m[c][k]; m[c][k] = m[pv][k]; m[pv][k] = t; }
            for (int r = 0; r < q; r++) if (r != c) { double f = m[r][c] / m[c][c]; for (int k = c; k <= q; k++) m[r][k] -= f * m[c][k]; }
        }
        if (sing) break;
        for (int c = 0; c < 4; c++) a[c] = 0.0;
        for (int r = 0; r < q; r++) a[idx[r]] = m[r][q] / m[r][r] * sc[r];
        int worst_j = -1;
        double wv = 0.0;
        const int cj[3] = {0, 1, 3};
        for (int k = 0; k < 3; k++) { int c = cj[k]; if (act[c] && a[c] < wv) wv = a[c], worst_j = c; }
        if (worst_j < 0) { ok = a[2] > 0.0; break; }
        act[worst_j] = false;
    }
    if (!ok) return false;
    double sse = bs->yy, ga = 0.0;
    for (int r = 0; r < 4; r++) {
        double gr = 0.0;
        for (int c = 0; c < 4; c++) gr += g[r][c] * a[c];
        sse -= 2.0 * a[r] * h[r];
        ga += a[r] * gr;
    }
    sse += ga;
    if (sse < 0.0) sse = 0.0; /* rounding of a perfect fit */
    *sse_out = sse;
    return isfinite(sse);
}

bool aaz_gb_refit(aaz_gb_zone_t *z)
{
    if (!z || !z->cfg_ok || z->bad || z->nbins < 8) return false;
    int nb = 0; /* tcdrop LOW 1: valid bins only */
    for (int b = 0; b < z->nbins; b++) if (!z->bb[b]) nb++;
    if (nb < 8) return false;
    const double tau_cap = z->tau_cap_frac * (double)z->ticks * z->dt_s;
    const double ta = z->t_amb_c, ta4 = gb_k4(ta);
    bool use[AAZ_GB_NTAU];
    for (int j = 0; j < AAZ_GB_NTAU; j++) use[j] = k_gb_taus[j] <= tau_cap;
    gb_base_t bs;
    double cs[AAZ_GB_NTAU][5];
    memset(&bs, 0, sizeof bs);
    memset(cs, 0, sizeof cs);
    for (int b = 0; b < z->nbins; b++) { /* one pass over the bins: the base block once, one Y column per tau */
        if (z->bb[b]) continue;
        const double tb = z->tb[b], x[3] = {tb - ta, (gb_k4(tb) - ta4) * 1e-9, z->rb[b]}, y = z->ub[b];
        for (int r = 0; r < 3; r++) {
            for (int c = r; c < 3; c++) bs.g[r][c] += x[r] * x[c];
            bs.h[r] += x[r] * y;
        }
        bs.yy += y * y;
        for (int j = 0; j < AAZ_GB_NTAU; j++) {
            if (!use[j]) continue;
            const double yv = z->yb[j][b];
            cs[j][0] += x[0] * yv, cs[j][1] += x[1] * yv, cs[j][2] += x[2] * yv, cs[j][3] += yv * yv, cs[j][4] += yv * y;
        }
    }
    for (int r = 0; r < 3; r++) for (int c = 0; c < r; c++) bs.g[r][c] = bs.g[c][r];
    aaz_gb_fit_t best;
    memset(&best, 0, sizeof best);
    for (int j = 0; j < AAZ_GB_NTAU; j++) {
        double a[4], sse;
        if (!use[j]) continue;
        if (!gb_solve(&bs, cs[j], a, &sse)) continue;
        if (!best.ok || sse < best.rms) {
            best.ok = true, best.tau_idx = j, best.tau_s = k_gb_taus[j], best.rms = sse, best.nb = nb;
            for (int c = 0; c < 4; c++) best.a[c] = a[c];
        }
    }
    /* no valid fit, or an implausible a3 (a3 x k'_cold is about 1 for a real zone): the zone has NO model, it goes to the detector (i) */
    if (!best.ok || (z->kprime_cold > 0.0 && !(best.a[2] * z->kprime_cold <= AAZ_GB_A3_MAX_X_KCOLD))) {
        z->fit.ok = false;
        return false;
    }
    best.rms = sqrt(best.rms / nb);
    z->fit = best;
    return true;
}

bool aaz_gb_metric(const aaz_gb_zone_t *z, double *metric_out)
{
    if (metric_out) *metric_out = NAN;
    if (!z || !z->cfg_ok) return false;
    if (z->bad) return true; /* a NaN sample disabled the model: headroom is gone (NaN metric), the climb ends at the last finite reading */
    if (!z->fit.ok || z->rn < z->win_n) return false;
    if (z->rheld > 0) return false; /* tcdrop MED-3: a held slot is in the window: no metric, the caller falls back to detector (i) */
    const int w = z->win_n, j = z->fit.tau_idx;
    double uc = 0.0, yc = 0.0, tm = 0.0, sxt = 0.0;
    const double xm = 0.5 * (w - 1);
    for (int k = 0; k < w; k++) { /* oldest first: the ring is full, rpos is the oldest sample */
        int p = (z->rpos + k) % w;
        uc += z->rc[p], yc += z->ry[j][p], tm += z->rt[p], sxt += (k - xm) * z->rt[p];
    }
    uc /= w, yc /= w, tm /= w;
    const double r = sxt / ((double)w * ((double)w * w - 1.0) / 12.0) / z->dt_s; /* LS slope of the reading, C/s */
    if (!isfinite(tm)) return false;
    double m = uc - z->fit.a[2] * r - z->fit.a[3] * yc;
    if (metric_out) *metric_out = m;
    return true;
}

bool aaz_tangent_l(const double *temp, int n, double dt_s, double baseline_c, int win, double *l_out, double *slope_out)
{
    if (!temp || !l_out || win < 3 || n < win || !(dt_s > 0.0)) return false;
    double best = 0.0, best_mid_t = 0.0, best_mean = 0.0;
    bool have = false;
    for (int s = 0; s + win <= n; s++) {
        double sl = aaz_ls_slope(temp + s, win, dt_s);
        if (sl > best) {
            double m = 0.0;
            for (int k = 0; k < win; k++) m += temp[s + k];
            best = sl, best_mean = m / win, best_mid_t = (s + 0.5 * (win - 1) + 1.0) * dt_s, have = true;
        }
    }
    if (!have) return false;
    double l = best_mid_t - (best_mean - baseline_c) / best;
    if (slope_out) *slope_out = best;
    if (!(l > 0.0)) return false;
    *l_out = l;
    return true;
}

/* ---- relay ---- */

bool aaz_relay_levels(double u_hold_c, const double *w, int nz, double d_want, aaz_relay_levels_t *out)
{
    if (!w || !out || nz < 1 || nz > AAZ_MAX_ZONES || !(u_hold_c > 0.0) || !(d_want > 0.0)) return false;
    memset(out, 0, sizeof(*out));
    double dmax = u_hold_c; /* the low branch w_i (u_c - d) stays >= 0 */
    for (int i = 0; i < nz; i++) {
        if (!(w[i] > 0.0)) return false;
        double lim = 1.0 / w[i] - u_hold_c; /* w_i (u_c + d) <= 1 */
        if (lim < dmax) dmax = lim;
    }
    if (!(dmax > 0.0)) return false;
    out->d_max = dmax;
    out->d = d_want < dmax ? d_want : dmax;
    out->skip = dmax < AAZ_RELAY_MIN_D;
    for (int i = 0; i < nz; i++) {
        out->u_hi[i] = w[i] * (u_hold_c + out->d);
        out->u_lo[i] = w[i] * (u_hold_c - out->d);
    }
    return true;
}

double aaz_relay_next_d(double d, double a_c, double h_c, double d_max)
{
    if (!isfinite(d)) return 0.0;
    if (!isfinite(a_c) || !isfinite(h_c) || !isfinite(d_max)) return d; /* fail closed: no growth */
    double want = AAZ_RELAY_AMP_OVER_H * h_c;
    if (a_c >= want) return d < d_max ? d : d_max;
    double g = (a_c > 0.0) ? 1.1 * want / a_c : 2.0;
    if (g > 2.0) g = 2.0;
    if (g < 1.2) g = 1.2;
    double nd = d * g;
    return nd < d_max ? nd : d_max;
}

static void dft(const double *y, int i0, int n, double w, double t0, double dt_s, double *re, double *im)
{
    double sr = 0.0, si = 0.0;
    for (int k = 0; k < n; k++) {
        double t = t0 + (i0 + k) * dt_s;
        sr += y[i0 + k] * cos(w * t);
        si -= y[i0 + k] * sin(w * t);
    }
    *re = 2.0 * sr / n, *im = 2.0 * si / n;
}

static double lag_of(double ure, double uim, double yre, double yim)
{
    double l = atan2(uim, ure) - atan2(yim, yre);
    while (l < 0.0) l += 2.0 * AAZ_PI;
    while (l >= 2.0 * AAZ_PI) l -= 2.0 * AAZ_PI;
    return l;
}

bool aaz_relay_fit_ex(const double *t_mean, const double *uc, const double *edge, const double *const *tz, const double *const *uz, int nz, int n,
                      double dt_s, aaz_relay_fit_t *out)
{
    if (!t_mean || !uc || !edge || !tz || !uz || !out || nz < 1 || nz > AAZ_MAX_ZONES || n < 16 || !(dt_s > 0.0)) return false;
    memset(out, 0, sizeof(*out));
    double lo = edge[0], hi = edge[0];
    for (int k = 1; k < n; k++) {
        if (edge[k] < lo) lo = edge[k];
        if (edge[k] > hi) hi = edge[k];
    }
    if (!(hi > lo)) return false;
    double mid = 0.5 * (lo + hi);
    int e[5], ne = 0;
    for (int k = n - 1; k >= 1 && ne < 5; k--)
        if (edge[k] >= mid && edge[k - 1] < mid) e[4 - ne++] = k; /* e[0] oldest */
    if (ne < 5) return false;
    int i0 = e[0], cnt = e[4] - e[0];
    double tu = cnt * dt_s / 4.0, w = 2.0 * AAZ_PI / tu;
    int hi_n = 0;
    double tm = 0.0;
    for (int k = i0; k < i0 + cnt; k++) {
        if (edge[k] >= mid) hi_n++;
        tm += t_mean[k];
    }
    out->cycles = 4, out->tu_s = tu, out->w_rad_s = w, out->mean_t_c = tm / cnt;
    out->hi_over_lo = (cnt - hi_n) > 0 ? (double)hi_n / (cnt - hi_n) : INFINITY;
    double ur, ui, yr, yi;
    dft(uc, i0, cnt, w, 0.5 * dt_s, dt_s, &ur, &ui);
    dft(t_mean, i0, cnt, w, dt_s, dt_s, &yr, &yi);
    out->u1_c = hypot(ur, ui), out->a_c = hypot(yr, yi);
    if (!(out->u1_c > 0.0) || !(out->a_c > 0.0)) return false;
    out->gain_c = out->a_c / out->u1_c;
    out->phase_c_rad = lag_of(ur, ui, yr, yi);
    out->d_eff = AAZ_PI / 4.0 * out->u1_c;
    out->ku_c_df = 4.0 * out->d_eff / (AAZ_PI * out->a_c);
    for (int i = 0; i < nz; i++) {
        double zur, zui, zyr, zyi;
        dft(uz[i], i0, cnt, w, 0.5 * dt_s, dt_s, &zur, &zui);
        dft(tz[i], i0, cnt, w, dt_s, dt_s, &zyr, &zyi);
        double zu = hypot(zur, zui), zy = hypot(zyr, zyi);
        if (!(zu > 0.0) || !(zy > 0.0)) return false;
        out->a_i[i] = zy;
        out->ku_i[i] = zu / zy;
        out->phase_i_rad[i] = lag_of(zur, zui, zyr, zyi);
    }
    out->ok = true;
    return true;
}

bool aaz_relay_fit(const double *t_mean, const double *uc, const double *const *tz, const double *const *uz, int nz, int n,
                   double dt_s, aaz_relay_fit_t *out)
{
    return aaz_relay_fit_ex(t_mean, uc, uc, tz, uz, nz, n, dt_s, out);
}

bool aaz_fopdt_from_ku_tu(double k, double ku, double tu_s, aaz_fopdt_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    double kk = k * ku, wu = 2.0 * AAZ_PI / tu_s;
    if (!(kk > 1.0) || !(wu > 0.0)) return false;
    out->k = k;
    out->tau_s = sqrt(kk * kk - 1.0) / wu;
    out->l_s = (AAZ_PI - atan(wu * out->tau_s)) / wu;
    out->ok = out->l_s > 0.0;
    return out->ok;
}

bool aaz_fopdt_at_w(double k_inc, double gain, double phase_lag_rad, double w_rad_s, aaz_fopdt_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!(gain > 0.0) || !(w_rad_s > 0.0)) return false;
    double kg = k_inc / gain;
    if (!(kg > 1.0)) return false;
    out->k = k_inc;
    out->tau_s = sqrt(kg * kg - 1.0) / w_rad_s;
    out->l_s = (phase_lag_rad - atan(w_rad_s * out->tau_s)) / w_rad_s;
    out->ok = out->l_s > 0.0;
    return out->ok;
}

bool aaz_ultimate_point(const aaz_fopdt_t *f, double *tu_s, double *ku)
{
    if (!f || !f->ok || !(f->tau_s > 0.0) || !(f->l_s > 0.0) || !(f->k > 0.0)) return false;
    double lo = 1e-6 / f->l_s, hi = AAZ_PI / f->l_s; /* phase tau-part <= pi/2 so the root is below pi/L */
    for (int it = 0; it < 80; it++) {
        double mid = 0.5 * (lo + hi);
        if (atan(mid * f->tau_s) + mid * f->l_s < AAZ_PI) lo = mid; else hi = mid;
    }
    double wu = 0.5 * (lo + hi);
    if (tu_s) *tu_s = 2.0 * AAZ_PI / wu;
    if (ku) *ku = sqrt(1.0 + wu * wu * f->tau_s * f->tau_s) / f->k;
    return true;
}

/* ---- M2 ---- */

typedef struct {
    const double *y;
    int n, stride;
    double dt_s, y0, uk;
} step_ctx_t;

/* SSE of the best K for (L, tau); K u returned in *ku. */
static double step_sse(const step_ctx_t *c, double l, double tau, double *ku)
{
    double sff = 0.0, sfy = 0.0, syy = 0.0;
    for (int k = 0; k < c->n; k += c->stride) {
        double t = (k + 1) * c->dt_s, v = c->y[k] - c->y0;
        double f = t > l ? 1.0 - exp(-(t - l) / tau) : 0.0;
        sff += f * f, sfy += f * v, syy += v * v;
    }
    if (!(sff > 0.0)) return INFINITY;
    *ku = sfy / sff;
    return syy - (*ku) * sfy;
}

bool aaz_step_fit(const double *temp, int n, double dt_s, double baseline_c, double u_step, aaz_fopdt_t *out)
{
    if (!temp || !out || n < 8 || !(u_step > 0.0) || !(dt_s > 0.0)) return false;
    memset(out, 0, sizeof(*out));
    step_ctx_t c = {temp, n, n > 300 ? n / 300 : 1, dt_s, baseline_c, u_step};
    double span = n * dt_s;
    double l_lo = 0.0, l_hi = 0.5 * span, t_lo = dt_s, t_hi = 20.0 * span;
    double bl = 0.0, bt = span, bk = 0.0, best = INFINITY;
    for (int round = 0; round < 4; round++) {
        const int gl = 16, gt = 32;
        for (int a = 0; a <= gl; a++) {
            double l = l_lo + (l_hi - l_lo) * a / gl;
            for (int b = 0; b < gt; b++) {
                double tau = t_lo * pow(t_hi / t_lo, (double)b / (gt - 1));
                double ku, s = step_sse(&c, l, tau, &ku);
                if (s < best && ku > 0.0) best = s, bl = l, bt = tau, bk = ku;
            }
        }
        double dl = (l_hi - l_lo) / gl;
        l_lo = bl - 2 * dl > 0.0 ? bl - 2 * dl : 0.0, l_hi = bl + 2 * dl;
        t_lo = bt / 1.5, t_hi = bt * 1.5;
    }
    if (!isfinite(best) || !(bk > 0.0)) return false;
    out->k = bk / u_step, out->tau_s = bt, out->l_s = bl, out->ok = true;
    return true;
}

int aaz_m2_balance_duties(const double *k_i, const double *t0_c, int nz, double t_aim_c, double *u_out)
{
    int clamped = 0;
    for (int i = 0; i < nz; i++) {
        double u = (k_i[i] > 0.0) ? (t_aim_c - t0_c[i]) / k_i[i] : NAN;
        if (!isfinite(u)) u = 0.0, clamped++; /* invalid zone: no heat, never duty 1.0 */
        else if (u >= 1.0) u = 1.0, clamped++;
        else if (u < 0.0) u = 0.0;
        u_out[i] = u;
    }
    return clamped;
}

bool aaz_headroom_common(const double *u, const double *r, const double *kp, const double *u_cp, int nz, double *p_out, int *zone_out)
{
    if (!u || !r || !kp || !u_cp || nz < 2 || nz > AAZ_MAX_ZONES) return false;
    double mcp = 0.0, big_u = 0.0;
    for (int k = 0; k < nz; k++) {
        if (!isfinite(u[k]) || !isfinite(r[k]) || !(kp[k] > 0.0) || !isfinite(kp[k]) || !(u_cp[k] > 0.0) || !isfinite(u_cp[k])) return false;
        mcp += u_cp[k];
        big_u += u[k] - r[k] / kp[k];
    }
    mcp /= (double)nz;
    big_u /= (double)nz;
    double p = -1.0;
    int zf = 0;
    for (int k = 0; k < nz; k++) {
        const double pk = u_cp[k] / mcp * big_u;
        if (pk > p) { p = pk; zf = k; }
    }
    if (p_out) *p_out = p;
    if (zone_out) *zone_out = zf;
    return true;
}

double aaz_reach_power(const float *t, const float *p, int n, double t_now, double span_c, double p_now, double t_stated)
{
    if (!t || !p || n < AAZ_HRC_SLOPE_MIN_N || !isfinite(t_now) || !isfinite(p_now) || !(t_stated > t_now)) return p_now;
    const double t_lo = t_now - span_c;
    int nn = 0;
    double sx = 0.0, sy = 0.0;
    for (int j = 0; j < n; j++) if ((double)t[j] >= t_lo) { nn++; sx += (double)t[j]; sy += (double)p[j]; }
    if (nn < AAZ_HRC_SLOPE_MIN_N) return p_now;
    const double mx = sx / nn, my = sy / nn;
    double sxx = 0.0, sxy = 0.0;
    for (int j = 0; j < n; j++) if ((double)t[j] >= t_lo) { const double dx = (double)t[j] - mx; sxx += dx * dx; sxy += dx * ((double)p[j] - my); }
    if (!(sxx > 1e-9)) return p_now;
    const double slope = sxy / sxx;
    double rss = 0.0;
    for (int j = 0; j < n; j++) if ((double)t[j] >= t_lo) { const double e = (double)p[j] - my - slope * ((double)t[j] - mx); rss += e * e; }
    const double se = sqrt(rss / (nn - 2) / sxx);
    const double sl = slope - se;
    return (sl > 0.0 && isfinite(sl)) ? p_now + sl * (t_stated - t_now) : p_now;
}
