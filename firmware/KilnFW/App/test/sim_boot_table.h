// sim_boot_table.h -- candidate scoring for the bootstrap PI (plan sec 10 / 11). Included by test_sim_firing_eval.c only.
//
// Scores each bootstrap candidate with ONE set of constants over the whole size sweep (S1b generator points, the
// A0 small presets) and the big presets, on the readings. Printed only when KILN_SIM_BOOT_TABLE is set (it is a
// measurement table, not a pass/fail test); the default run does not execute it.
#ifndef SIM_BOOT_TABLE_H
#define SIM_BOOT_TABLE_H

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim_firing_eval.h"
#include "sim_kiln_presets.h"

#define BT_SPAN 1280.0f
#define BT_KP_D (1.0f / (0.04f * BT_SPAN))   /* option (d) */

typedef struct {
    const char *name;
    unsigned flags;
    float kp_start, kp_min, kp_max;  /* 0 = (start / start/30 / start) */
    float horizon_s;                 /* 0 = default */
    float unwind_frac;               /* 0 = default (1) */
} bt_cand_t;

typedef struct {
    float lag_sm, lag_raw, over_sm, over_raw, hold_pp, hold_off, oob_pct, rate, total_h, lock_h, uinf_err_pct, end_err;
    float k_est_ratio, kp_ratio, first_up_s, lag_before, lag_after;
    float s8_win, gain_lag_min, power_lag_min;
    int   s8_trips;
    long  changes, cuts, boosts, clampt, plim;
    bool  timeout, ok;
    int   nz;
} bt_res_t;

#define BT_TMAX 220000
static float *bt_sp, *bt_rd[3], *bt_du[3];
static long bt_n;
static void bt_trace(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES],
                     const float du[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    (void)ctx; (void)t_s; (void)relay;
    if (bt_n >= BT_TMAX) return;
    bt_sp[bt_n] = sp[0];
    for (int i = 0; i < 3; i++) { bt_rd[i][bt_n] = rd[i]; bt_du[i][bt_n] = du[i]; }
    bt_n++;
}

static void bt_alloc(void)
{
    if (bt_sp) return;
    bt_sp = (float *)malloc(BT_TMAX * sizeof(float));
    for (int i = 0; i < 3; i++) { bt_rd[i] = (float *)malloc(BT_TMAX * sizeof(float)); bt_du[i] = (float *)malloc(BT_TMAX * sizeof(float)); }
}

// k' truth: reading rise per second per unit duty at ~300 C (all zones stepped together), 300 s difference.
static float bt_k_truth(const sim_kiln_cfg_t *pc, float *full_rate_c_per_min)
{
    sim_kiln_state_t st;
    sim_kiln_reset(&st, pc);
    float d1[3] = { 1, 1, 1 }, d0[3] = { 0, 0, 0 };
    long guard = 0;
    while (sim_kiln_reading_c(&st, pc, 0) < 300.0f && guard++ < 400000) sim_kiln_step(&st, pc, d1, 1.0f);
    sim_kiln_state_t a = st, b = st;
    float r0 = sim_kiln_reading_c(&a, pc, 0), rmax = 0.0f, prev = r0;
    for (int t = 0; t < 300; t++) {
        sim_kiln_step(&a, pc, d1, 1.0f);
        sim_kiln_step(&b, pc, d0, 1.0f);
        float q = sim_kiln_reading_c(&a, pc, 0);
        if (t >= 60 && (q - prev) * 60.0f > rmax) rmax = (q - prev) * 60.0f;
        prev = q;
    }
    if (full_rate_c_per_min) *full_rate_c_per_min = (sim_kiln_reading_c(&a, pc, 0) - r0) / 300.0f * 60.0f;
    (void)rmax;
    return (sim_kiln_reading_c(&a, pc, 0) - sim_kiln_reading_c(&b, pc, 0)) / 300.0f;
}

static void bt_cfg(sfe_cfg_t *cfg, const sim_kiln_cfg_t *pc, const bt_cand_t *c, float t_cp, float hold_s)
{
    sfe_cfg_default(cfg);
    cfg->plant = *pc;
    cfg->n_seg = 2;
    cfg->seg[0] = (sfe_seg_t){ .rate_c_per_hr = 80.0f, .target_c = 120.0f, .hold_s = 3600.0f };
    cfg->seg[1] = (sfe_seg_t){ .rate_c_per_hr = 150.0f, .target_c = t_cp, .hold_s = hold_s };
    for (int i = 0; i < pc->zone_count; i++) {
        float kp = c->kp_start;
        cfg->zone[i].pid = (pid_cfg_t){ .kp = kp, .ki = kp / 3600.0f, .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f,
                                        .pid_range_c = 10.0f * BT_SPAN };
    }
    sfe_adapt_defaults(&cfg->adapt);
    cfg->adapt.flags = c->flags;
    cfg->adapt.kp_min = c->kp_min;
    cfg->adapt.kp_max = c->kp_max;
    if (c->horizon_s > 0.0f) cfg->adapt.horizon_s = c->horizon_s;
    if (c->unwind_frac > 0.0f) cfg->adapt.unwind_frac = c->unwind_frac;
    cfg->trace = bt_trace;
}

// Exponential fit u(t) = u_inf + B exp(-t/tau) over duty samples [k0, n); returns u_inf.
static double bt_fit_uinf(const float *u, long k0, long n)
{
    double best = 1e30, bu = 0;
    for (double tau = 300; tau <= 30000; tau *= 1.05) {
        double s1 = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (long k = k0; k < n; k++) { double x = exp(-(double)(k - k0) / tau), y = u[k]; s1++; sx += x; sy += y; sxx += x * x; sxy += x * y; }
        double det = s1 * sxx - sx * sx;
        if (fabs(det) < 1e-12) continue;
        double B = (s1 * sxy - sx * sy) / det, uu = (sy - B * sx) / s1, sse = 0;
        for (long k = k0; k < n; k++) { double e = u[k] - uu - B * exp(-(double)(k - k0) / tau); sse += e * e; }
        if (sse < best) { best = sse; bu = uu; }
    }
    return bu;
}

static const char *g_bt_cur_point = "";
static bt_res_t bt_run(const sim_kiln_cfg_t *pc, const bt_cand_t *c, float k_true)
{
    bt_res_t R;
    memset(&R, 0, sizeof(R));
    bt_alloc();
    const float t_cp = 834.0f;
    sfe_cfg_t cfg;
    sfe_result_t r;
    bt_cfg(&cfg, pc, c, t_cp, 2700.0f);
    bt_n = 0;
    R.ok = sfe_run(&cfg, &r);
    if (!R.ok) return R;
    {
        const char *dn = getenv("KILN_SIM_BOOT_DUMP");   // "<preset>:<cand>" prints zone 0 every 300 s
        if (dn && c->name) {
            char key[96];
            snprintf(key, sizeof(key), "%s", dn);
            char *col = strchr(key, ':');
            if (col && strcmp(col + 1, c->name) == 0) {
                *col = 0;
                if (strcmp(key, g_bt_cur_point) == 0)
                    for (long k = 0; k < bt_n; k += 300)
                        printf("    dump %s t %5ld sp %6.1f rd %6.1f du %.3f\n", c->name, k, (double)bt_sp[k], (double)bt_rd[0][k], (double)bt_du[0][k]);
            }
        }
    }
    R.nz = r.zone_count;
    R.lag_sm = r.max_under_smoothed_c; R.lag_raw = r.max_under_setpoint_c;
    R.over_sm = r.max_over_smoothed_c; R.over_raw = r.max_over_setpoint_c;
    R.rate = r.max_rate_c_per_min;
    R.s8_win = r.s8_window_max_c_per_min; R.s8_trips = r.s8_trips; R.gain_lag_min = r.gain_lag_min; R.power_lag_min = r.power_lag_min;
    R.total_h = r.total_s / 3600.0f; R.lock_h = r.ramp_lock_s / 3600.0f;
    R.timeout = r.timed_out || r.plant_substep_capped;
    R.changes = r.adapt_kp_changes; R.cuts = r.adapt_osc_cuts; R.boosts = r.adapt_lag_boosts;
    R.clampt = r.adapt_rate_clamp_ticks; R.plim = r.adapt_power_limited_ticks;
    R.first_up_s = r.adapt_kp_first_up_s[0];
    float kp0 = (c->kp_start > 0.0f) ? c->kp_start : 1.0f;
    float worst_kr = 1.0f;
    for (int i = 0; i < R.nz; i++) {
        if (fabsf(r.final_smoothed_err_c[i]) > fabsf(R.end_err)) R.end_err = r.final_smoothed_err_c[i];
        if (r.adapt_k_est[i] > 0.0f && k_true > 0.0f) { float kr = r.adapt_k_est[i] / k_true; if (fabsf(logf(kr)) > fabsf(logf(worst_kr))) worst_kr = kr; }
    }
    R.k_est_ratio = worst_kr;
    R.kp_ratio = r.adapt_kp_final[0] / kp0;
    // lag before / after the first upward Kp change: worst smoothed lag in the 60 min before / after (zone 0 reading)
    if (R.first_up_s > 0.0f) {
        long k1 = (long)R.first_up_s;
        for (long k = (k1 > 3600 ? k1 - 3600 : 0); k < k1 && k < bt_n; k++) { float l = bt_sp[k] - bt_rd[0][k]; if (l > R.lag_before) R.lag_before = l; }
        for (long k = k1; k < k1 + 3600 && k < bt_n; k++) { float l = bt_sp[k] - bt_rd[0][k]; if (l > R.lag_after) R.lag_after = l; }
    }
    // hold metrics over the last 1800 s of the 2700 s hold (the first 900 s are the settle)
    long n0 = bt_n - 1800;
    if (n0 < 0) n0 = 0;
    long oob = 0, cnt = 0;
    double sum = 0;
    for (int z = 0; z < R.nz; z++) {
        float mx = -1e9f, mn = 1e9f;
        for (long k = n0; k < bt_n; k++) {
            float rd = bt_rd[z][k];
            if (rd > mx) mx = rd;
            if (rd < mn) mn = rd;
            if (fabsf(rd - bt_sp[k]) > 25.0f) oob++;
            sum += rd - bt_sp[k]; cnt++;
        }
        if (mx - mn > R.hold_pp) R.hold_pp = mx - mn;
    }
    R.hold_off = cnt ? (float)(sum / (double)cnt) : 0.0f;
    R.oob_pct = cnt ? 100.0f * (float)oob / (float)cnt : 0.0f;
    // u_inf of the exponential fit on the 45 min hold duty (first 5 min skipped) vs the duty a 6 h hold settles to
    float u_fit[3];
    long h0 = bt_n - 2700 + 300;
    for (int z = 0; z < R.nz; z++) u_fit[z] = (float)bt_fit_uinf(bt_du[z], h0, bt_n);
    sfe_cfg_t cfg2;
    bt_cfg(&cfg2, pc, c, t_cp, 6.0f * 3600.0f);
    bt_n = 0;
    if (sfe_run(&cfg2, &r)) {
        for (int z = 0; z < R.nz; z++) {
            double s = 0;
            for (long k = bt_n - 600; k < bt_n; k++) s += bt_du[z][k];
            s /= 600.0;
            if (s > 0.02) { float e = 100.0f * (u_fit[z] / (float)s - 1.0f); if (fabsf(e) > fabsf(R.uinf_err_pct)) R.uinf_err_pct = e; }
        }
    }
    return R;
}

static bool bt_pass(const bt_res_t *R)
{
    return R->ok && !R->timeout && R->total_h <= 16.0f && R->lag_sm <= 25.0f && R->over_sm <= 20.0f && R->over_raw <= 20.0f &&
           R->rate < 33.3f && fabsf(R->end_err) <= 20.0f && R->hold_pp <= 10.0f;
}

static void bt_print(const char *pt, const bt_cand_t *c, const bt_res_t *R, float k_true)
{
    printf("  %-20s %-9s k'%.3f lag %5.1f/%5.1f over %5.1f/%5.1f pp %5.1f off %+5.1f oob %3.0f%% rate %5.1f tot %4.1fh lock %4.1fh uinf %+6.1f%% | Kp x%.2f k'est x%.2f up@%.0fs lag %.0f->%.0f ch %ld cut %ld bst %ld clamp %ld plim %ld | s8win %.1f trips %d glag %.0fm plag %.0fm%s%s\n",
           pt, c->name, (double)k_true, (double)R->lag_sm, (double)R->lag_raw, (double)R->over_sm, (double)R->over_raw,
           (double)R->hold_pp, (double)R->hold_off, (double)R->oob_pct, (double)R->rate, (double)R->total_h, (double)R->lock_h,
           (double)R->uinf_err_pct, (double)R->kp_ratio, (double)R->k_est_ratio, (double)R->first_up_s, (double)R->lag_before,
           (double)R->lag_after, R->changes, R->cuts, R->boosts, R->clampt, R->plim, (double)R->s8_win, R->s8_trips, (double)R->gain_lag_min, (double)R->power_lag_min, R->timeout ? " TIMEOUT" : "", bt_pass(R) ? "" : " FAIL");
}

static float bt_cost(const bt_res_t *R)
{
    if (!R->ok) return 1000.0f;
    float c = 0.0f;
    if (R->lag_sm > 25.0f) c += R->lag_sm - 25.0f;
    if (R->over_sm > 20.0f) c += R->over_sm - 20.0f;
    if (R->over_raw > 20.0f) c += 0.5f * (R->over_raw - 20.0f);
    if (R->hold_pp > 10.0f) c += R->hold_pp - 10.0f;
    if (R->total_h > 12.0f) c += 5.0f * (R->total_h - 12.0f);
    if (fabsf(R->end_err) > 15.0f) c += 0.5f * (fabsf(R->end_err) - 15.0f);
    if (R->rate > 33.3f) c += 0.3f * (R->rate - 33.3f);
    if (R->timeout) c += 100.0f;
    return c;
}
typedef struct { float lag_sm, lag_raw, over_sm, over_raw, hold_pp, oob, rate, tot, lock, uinf, off, cost_sum, cost_max, s8win, glag, plag; int fails, n, worse, s8trips; } bt_agg_t;
static void bt_agg_add(bt_agg_t *a, const bt_res_t *R)
{
    a->n++;
    if (R->s8_win > a->s8win) a->s8win = R->s8_win;
    a->s8trips += R->s8_trips;
    if (R->gain_lag_min > a->glag) a->glag = R->gain_lag_min;
    if (R->power_lag_min > a->plag) a->plag = R->power_lag_min;
    if (!bt_pass(R)) a->fails++;
    { float cc = bt_cost(R); a->cost_sum += cc; if (cc > a->cost_max) a->cost_max = cc; }
    if (R->lag_sm > a->lag_sm) a->lag_sm = R->lag_sm;
    if (R->lag_raw > a->lag_raw) a->lag_raw = R->lag_raw;
    if (R->over_sm > a->over_sm) a->over_sm = R->over_sm;
    if (R->over_raw > a->over_raw) a->over_raw = R->over_raw;
    if (R->hold_pp > a->hold_pp) a->hold_pp = R->hold_pp;
    if (R->oob_pct > a->oob) a->oob = R->oob_pct;
    if (R->rate > a->rate) a->rate = R->rate;
    if (R->total_h > a->tot) a->tot = R->total_h;
    if (R->lock_h > a->lock) a->lock = R->lock_h;
    if (fabsf(R->uinf_err_pct) > a->uinf) a->uinf = fabsf(R->uinf_err_pct);
    if (fabsf(R->hold_off) > a->off) a->off = fabsf(R->hold_off);
}

// Runs the candidate list over every size point + the big presets. mode: 0 = full rows + aggregates, 1 = aggregates only.
static void bt_table(const bt_cand_t *cands, int nc, int rows)
{
    static const char *big[] = { "big_uncoupled", "big_dead_time_x2", "big_top_loss_x1p5", "big_uneven_power70", "big_coupling_medium",
                                 "big_rad60", "big_load_3x", "big_coupling_vstrong", "big_underpowered_top" };
    const int nbig = (int)(sizeof(big) / sizeof(big[0]));
    const int nsz = sim_kiln_size_point_count();
    bt_agg_t small[24], bigr[24];
    memset(small, 0, sizeof(small)); memset(bigr, 0, sizeof(bigr));
    for (int p = 0; p < nsz + nbig; p++) {
        sim_kiln_cfg_t pc;
        const char *nm;
        bool is_small = false;
        if (p < nsz) {
            sim_kiln_size_params_t sp;
            sim_kiln_size_point(p, &nm, &sp);
            if (!sim_kiln_preset_sized(&sp, &pc)) continue;
            is_small = (strncmp(nm, "small_", 6) == 0 || strncmp(nm, "size_20min", 10) == 0 || strncmp(nm, "size_45min", 10) == 0 ||
                        strncmp(nm, "size_90min", 10) == 0 || strncmp(nm, "size_1h", 7) == 0);
        } else {
            nm = big[p - nsz];
            if (!sim_kiln_preset_by_name(nm, &pc)) continue;
        }
        { const char *only = getenv("KILN_SIM_BOOT_ONLY"); if (only && !strstr(nm, only)) continue; }
        g_bt_cur_point = nm;
        float full_rate = 0.0f;
        float k_true = bt_k_truth(&pc, &full_rate);
        if (rows) printf(" %s: k' %.3f C/s per duty, full-power rise %.1f C/min at 300 C, %d zones, %s\n", nm, (double)k_true, (double)full_rate, pc.zone_count, is_small ? "SMALL" : "BIG");
        // oracle: the best FIXED Kp of a grid for this very kiln (what a perfect one-shot tuner of a fixed PI could do)
        static const float grid[] = { 0.0006f, 0.0012f, 0.0024f, 0.0048f, 0.0097f, 0.0195f };
        bt_res_t Ro; float oc = 1.0e9f; const char *ogn = "";
        static char ogname[8][16];
        for (int gi = 0; gi < 6; gi++) {
            bt_cand_t gc = { "grid", 0u, grid[gi], 0, 0, 0 };
            bt_res_t Rg = bt_run(&pc, &gc, k_true);
            if (bt_cost(&Rg) < oc) { oc = bt_cost(&Rg); Ro = Rg; snprintf(ogname[0], sizeof(ogname[0]), "%.4f", (double)grid[gi]); ogn = ogname[0]; }
        }
        {
            bt_cand_t oc_c = { "ORACLE", 0u, 0, 0, 0, 0 };
            if (rows) { printf(" oracle Kp %s ->\n", ogn); bt_print(nm, &oc_c, &Ro, k_true); }
            bt_agg_add(is_small ? &small[nc] : &bigr[nc], &Ro);
        }
        for (int ci = 0; ci < nc; ci++) {
            bt_res_t R = bt_run(&pc, &cands[ci], k_true);
            if (rows) bt_print(nm, &cands[ci], &R, k_true);
            bt_agg_t *ag = is_small ? &small[ci] : &bigr[ci];
            bt_agg_add(ag, &R);
            if (bt_cost(&R) > oc + 10.0f) ag->worse++;
        }
    }
    printf("== AGGREGATE worst case (fails = points failing the bounds lag_sm<=25, over_sm<=20, over_raw<=20, pp<=10, rate<33.3, <=16h, end<=20)\n");
    for (int g = 0; g < 2; g++) {
        printf(" %s kilns\n", g == 0 ? "SMALL (tau <= 1 h)" : "BIG");
        for (int ci = 0; ci <= nc; ci++) {
            const bt_agg_t *a = (g == 0) ? &small[ci] : &bigr[ci];
            printf("  %-10s n %2d fails %2d worse-than-oracle %2d cost mean %5.1f max %5.1f | lag %5.1f/%5.1f over %5.1f/%5.1f pp %5.1f off %5.1f oob %3.0f%% rate %5.1f tot %4.1fh lock %4.1fh uinf %5.1f%%\n",
                   ci < nc ? cands[ci].name : "ORACLE", a->n, a->fails, a->worse, a->n ? (double)(a->cost_sum / (float)a->n) : 0.0, (double)a->cost_max,
                   (double)a->lag_sm, (double)a->lag_raw, (double)a->over_sm, (double)a->over_raw,
                   (double)a->hold_pp, (double)a->off, (double)a->oob, (double)a->rate, (double)a->tot, (double)a->lock, (double)a->uinf);
            printf("             S8-window max %5.1f C/min trips %d | worst gain-limited lag %4.0f min, power-limited lag %4.0f min\n",
                   (double)a->s8win, a->s8trips, (double)a->glag, (double)a->plag);
        }
    }
}

#endif
