// e3d_study.c -- E3d of docs/AUTOTUNE_ALL_ZONES_PLAN.md: guard-1 trips in the bootstrap-only (BOOT) arm.
// Measurement only, host only, no firmware change. Includes sim_autotune_ab.c (its statics: presets, thermal_guard mirror
// trace_cb/tctx_t, truth_build) and the S2a harness it includes (the (b') detector, loss-curve / dwell fits).
//
//   e3d_study s4   <ra> <seeds> [only]            classify every guard trip of the S4 BOOT arm (task 1)
//   e3d_study m1   <ra> <cand> <seeds> [only]      BOOT on M1's own schedule (task 2/3); cand = d | c0 | c5 | a | b | ac0 | ab ...
//   e3d_study dead <ra> <cand> <seeds> <mode> [only]  dead-element canary (mode 1: kill zone 0 30 min into the dwell, 2: at hold-now)
// Candidate letters (combine freely): a = seed output to the detector hold estimate at hold entry, b = Ti from the climb tau,
// c0 / c5 = unwind fraction 0 / 0.5 (default 0.3 = the DEC bootstrap), d = no change.
#define main ab_orig_main
#include "../../../firmware/KilnFW/App/test/sim_autotune_ab.c"
#undef main

#define NZ 3
#define NMAX 20000 /* 10 s samples: 55 h */

typedef struct { bool seed, ti; float unwind; char name[16]; } cand_t;
static bool parse_cand(const char *s, cand_t *c)
{
    memset(c, 0, sizeof(*c));
    c->unwind = 0.3f;
    snprintf(c->name, sizeof c->name, "%s", s);
    if (!strcmp(s, "d")) return true;
    for (const char *p = s; *p; p++) {
        if (*p == 'a') c->seed = true;
        else if (*p == 'b') c->ti = true;
        else if (*p == 'c') { p++; if (*p == '0') c->unwind = 0.0f; else if (*p == '5') c->unwind = 0.5f; else if (*p == '3') c->unwind = 0.3f; else if (*p == '1') c->unwind = 0.15f; else return false; }
        else return false;
    }
    return true;
}

typedef struct {
    tctx_t c;
    int nz, mode;           /* mode 0 = S4 BOOT profile, 1 = M1 schedule */
    double peak, t_cp, t_amb, t_test;
    float prev_sp, sp;
    bool moving;
    long tick;
    bool hold_called, cp_done, dwell_dead_kill;
    int phase, last_phase;
    double ph_t0;
    bool ph_inband[NZ];
    double ph_maxover[NZ];
    float rrd[NZ][600], rdu[NZ][600];
    float last_rd[NZ], last_du[NZ];
    bool tripped[NZ];
    double ema[NZ]; bool ema_init;
    /* 10 s decimation */
    double acc_t[NZ], acc_c[NZ];
    int acc_n;
    int n10;
    double T10[NZ][NMAX], C10[NZ][NMAX];
    /* dwell metrics (1 s) */
    double dw_t0;
    bool arrived[NZ], crossed[NZ];
    double dip, end_under, end_over;
    double over_ema, under_ema, over_raw20, under_raw, last_out_t;
    double msum2[NZ]; long mcnt2; double dw_len_s;
    double reach_t;
    /* first trip */
    int first_zone, first_reason, first_phase; double first_t;
    int nphase_g1[8], nphase_g3[8], nphase_other[8];
    const char *preset; unsigned seed; int ra; const char *candname;
    bool csv_trips;
    double kill_t; int kill_zone; bool killed; double dead_trip_dt; int dead_reason; bool dead_tripped, pre_trip;
} drv_t;
static drv_t D;

static int phase_of(const drv_t *d, float sp)
{
    bool moving = fabsf(sp - d->prev_sp) > 1e-7f;
    if (d->mode == 0) {
        if (moving) return sp <= 600.02f ? 0 : 2;
        if (fabsf(sp - 600.0f) < 0.01f) return 1;
        if (fabs((double)sp - d->peak) < 0.01) return 3;
        return sp <= 600.0f ? 0 : 2;
    }
    if (d->hold_called) return 5;
    if (moving) { if (sp <= 120.02f) return 0; return d->cp_done ? 4 : 2; }
    if (fabsf(sp - 120.0f) < 0.01f) return 1;
    if (fabs((double)sp - d->t_cp) < 0.01 && !d->cp_done) return 3;
    if (sp <= 120.0f) return 0;
    return d->cp_done ? 4 : 2;
}
static const char *k_ph_s4[4] = {"R1", "H1", "R2", "H2"};
static const char *k_ph_m1[6] = {"candle", "candle_hold", "ramp1", "cp_hold", "climb", "dwell"};

static void my_cb(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES], const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    drv_t *d = (drv_t *)ctx;
    const int nz = d->nz;
    trace_cb(&d->c, t_s, sp, rd, duty, relay);
    d->sp = sp[0];
    d->moving = fabsf(sp[0] - d->prev_sp) > 1e-7f;
    int ph = phase_of(d, sp[0]);
    if (d->mode == 1 && !d->cp_done && !d->hold_called && sp[0] > (float)d->t_cp + 0.01f) { d->cp_done = true; ph = 4; }
    if (ph != d->last_phase) {
        d->ph_t0 = t_s;
        for (int i = 0; i < nz; i++) d->ph_inband[i] = false, d->ph_maxover[i] = -1e9;
        d->last_phase = ph;
    }
    d->phase = ph;
    long ri = d->tick % 600;
    for (int i = 0; i < nz; i++) {
        d->rrd[i][ri] = rd[i], d->rdu[i][ri] = duty[i];
        d->last_rd[i] = rd[i], d->last_du[i] = duty[i];
        double e = (double)sp[i] - (double)rd[i];
        if (fabs(e) <= 3.0) d->ph_inband[i] = true;
        if (-e > d->ph_maxover[i]) d->ph_maxover[i] = -e;
        if (!d->ema_init) d->ema[i] = rd[i]; else d->ema[i] += (rd[i] - d->ema[i]) / 300.0;
        d->acc_t[i] += rd[i], d->acc_c[i] += duty[i];
        if (d->c.gs[i].is_tripped && !d->tripped[i]) {
            d->tripped[i] = true;
            int r = (int)d->c.gs[i].reason;
            if (!d->killed) d->pre_trip = true;
            if (d->first_reason == 0) d->first_zone = i, d->first_reason = r, d->first_phase = ph, d->first_t = t_s;
            if (ph >= 0 && ph < 8) { if (r == 1) d->nphase_g1[ph]++; else if (r == 3) d->nphase_g3[ph]++; else d->nphase_other[ph]++; }
            double d5 = 0.0, s5 = 0.0; int n = d->tick >= 300 ? 300 : (int)d->tick;
            for (int k = 0; k < n; k++) d5 += d->rdu[i][(d->tick - k) % 600];
            if (n > 1) d5 /= n;
            if (n > 10) s5 = ((double)rd[i] - (double)d->rrd[i][(d->tick - n + 1) % 600]) / (n - 1) * 60.0;
            const char *pn = d->mode == 0 ? (ph < 4 ? k_ph_s4[ph] : "?") : (ph < 6 ? k_ph_m1[ph] : "?");
            printf("TRIP,%s,%s,%u,%d,%s,%d,%d,%s,%.0f,%.1f,%.1f,%.3f,%.3f,%.3f,%.0f,%d,%.1f,%s\n", d->mode == 0 ? "s4" : "m1", d->preset, d->seed, d->ra, d->candname, i, r, pn, t_s,
                   (double)rd[i], (double)sp[i], (double)duty[i], d5, s5, t_s - d->ph_t0, d->ph_inband[i], d->ph_maxover[i], d->c.gs[i].detail);
            if (d->killed && i == d->kill_zone && !d->dead_tripped) d->dead_tripped = true, d->dead_trip_dt = t_s - d->kill_t, d->dead_reason = r;
        }
    }
    d->ema_init = true;
    /* dwell metrics */
    if (d->mode == 1 && d->hold_called) {
        double tin = t_s - d->dw_t0;
        bool all_arr = true;
        for (int i = 0; i < nz; i++) {
            double e = d->ema[i] - sp[i];
            if (fabs(e) <= SFE_SETTLE_BAND_C) d->arrived[i] = true;
            if (!d->arrived[i]) all_arr = false;
            if (e > d->over_ema) d->over_ema = e;
            if (d->arrived[i] && -e > d->under_ema) d->under_ema = -e;
            if (e >= -0.5) d->crossed[i] = true;
            if (d->crossed[i] && -e > d->dip) d->dip = -e;
            if (fabs(e) > SFE_SETTLE_BAND_C) d->last_out_t = tin;
            double er = (double)rd[i] - sp[i];
            if (tin < 1200.0 && er > d->over_raw20) d->over_raw20 = er;
            if (d->arrived[i] && -er > d->under_raw) d->under_raw = -er;
        }
        if (all_arr && d->reach_t < 0.0) d->reach_t = tin;
        d->mcnt2++;
    }
    d->prev_sp = sp[0];
    d->tick++;
    if (++d->acc_n == 10) {
        if (d->n10 < NMAX) {
            for (int i = 0; i < nz; i++) d->T10[i][d->n10] = d->acc_t[i] / 10.0, d->C10[i][d->n10] = d->acc_c[i] / 10.0;
            d->n10++;
        }
        for (int i = 0; i < nz; i++) d->acc_t[i] = d->acc_c[i] = 0.0;
        d->acc_n = 0;
    }
}

typedef struct {
    bool ok, fired, cp_ok, cp_stop, cp_conv, no_cp_band, curve_all, climb_timeout, test_stop, dwell_done;
    double t_test, climb_min, dwell_min, rms, total_h, reach, settle_s, offend, kramp;
    double u_cp[NZ], kp_use[NZ], tau_floor, ti_b[NZ];
    double seed_u[NZ], u_true[NZ], u_early, u_late;
    bool has_pred[NZ];
    aaz_loss_t loss[NZ];
} m1_t;

static void zone_metric_all(drv_t *d, int nz, const double *kp_use, double rate, double *m_out, bool *gone_out)
{
    const int n = d->n10, w = AAZ_GB_WIN_N;
    for (int i = 0; i < nz; i++) {
        double m = NAN;
        bool gone;
        if (aaz_gb_metric(&g_gbz[i], &m)) gone = !(m < g_hr.hold_duty);
        else gone = aaz_headroom_gone(&g_hr, d->T10[i] + n - w, d->C10[i] + n - w, d->C10[i] + n - w, w, DT_S, kp_use[i], rate, &m);
        m_out[i] = m, gone_out[i] = gone;
    }
}

static bool run_m1(const sim_kiln_cfg_t *cfgraw, const truth_t *tr, unsigned seed, int ra, const cand_t *cand, int dead_mode, m1_t *R)
{
    memset(R, 0, sizeof(*R));
    sim_kiln_cfg_t fp = *cfgraw;
    const int nz = fp.zone_count;
    for (int i = 0; i < nz; i++) fp.zone[i].plant.heater_power_w /= (float)ct_of_t(SIM_KILN_BIG_T_TEST_C);
    sfe_cfg_t cfg;
    sfe_cfg_default(&cfg);
    cfg.plant = fp;
    cfg.ramp_assist = ra != 0;
    cfg.dwell_lock = true;
    cfg.plant.supply_walk_amp = 0.02f;
    cfg.plant.supply_walk_seed = seed * 77u;
    sfe_bootstrap_apply(&cfg, SIM_KILN_BIG_MAX_TEMP_C, SFE_BOOT_DEFAULT);
    cfg.adapt.unwind_frac = cand->unwind;
    const double t_amb = tr->t_amb, t_cp = tr->t_cp, t_nom = tr->t_nom, rate0 = RAMP_CPH / 3600.0;
    cfg.n_seg = 3;
    cfg.seg[0] = (sfe_seg_t){.rate_c_per_hr = 80.0f, .target_c = 120.0f, .hold_s = 3600.0f};
    cfg.seg[1] = (sfe_seg_t){.rate_c_per_hr = (float)RAMP_CPH, .target_c = (float)t_cp, .hold_s = 2700.0f};
    cfg.seg[2] = (sfe_seg_t){.rate_c_per_hr = (float)RAMP_CPH, .target_c = (float)t_nom, .hold_s = 60.0f};
    memset(&D, 0, sizeof(D));
    D.nz = nz, D.mode = 1, D.t_cp = t_cp, D.t_amb = t_amb, D.last_phase = -1, D.phase = 0;
    D.preset = g_cur_preset, D.seed = seed, D.ra = ra, D.candname = cand->name;
    D.reach_t = -1.0, D.over_ema = -1e9, D.under_ema = -1e9, D.over_raw20 = -1e9, D.under_raw = -1e9;
    D.kill_zone = 0;
    D.dip = -1e9;
    tctx_init(&D.c, nz, cfg.zone, (double)SIM_KILN_BIG_MAX_TEMP_C, true);
    D.c.lock_band_c = cfg.ramp_lock_band_c;
    if (getenv("E3D_NOG1")) for (int i = 0; i < nz; i++) D.c.gc[i].progress_duty_min = 2.0f; /* negative control: guards 1/2's progress window never runs */
    cfg.trace = my_cb, cfg.trace_ctx = &D;
    sfe_result_t res;
    memset(&res, 0, sizeof(res));
    sfe_session_t *S = sfe_open(&cfg, &res);
    if (!S) return false;
    double scale = 1.0, cur_rate = rate0, acc5 = 0.0;
    int cnt5 = 0, lastph = -1, last_n10 = 0, ck0 = -1, last_fit = 0, hold0 = -1, n_ramp1 = -1, dw0 = -1;
    int band_run = 0;
    bool cp_fitted = false, gb_on = false;
    double kp_use[NZ] = {0, 0, 0}, u_cp[NZ] = {0, 0, 0}, kramp = 0.0, tau_floor = 0.0;
    bool has_pred[NZ] = {0, 0, 0}, all_pred = false;
    aaz_loss_t *loss = R->loss;
    aaz_dwell_t dw;
    double dw_kill_t = -1.0;
    long guard_max = 0;
    while (sfe_step(S)) {
        guard_max++;
        if (D.n10 == last_n10) continue;
        last_n10 = D.n10;
        const int n = D.n10;
        if (D.phase != lastph) { acc5 = 0.0, cnt5 = 0, lastph = D.phase; }
        /* bookkeeping for the checkpoint: arrival of ramp 1 */
        if (n_ramp1 < 0 && D.phase == 3) n_ramp1 = n;
        if (D.phase == 3 && hold0 < 0) {
            bool in = true;
            for (int i = 0; i < nz; i++) if (fabs(D.T10[i][n - 1] - t_cp) > 1.5) in = false;
            band_run = in ? band_run + 1 : 0;
            if (band_run >= 30) hold0 = n - 30;
        }
        if (gb_on) for (int i = 0; i < nz; i++) aaz_gb_tick(&g_gbz[i], D.T10[i][n - 1], D.C10[i][n - 1]);
        /* the checkpoint hold has ended: fit */
        if (D.cp_done && !cp_fitted && !D.hold_called) {
            cp_fitted = true;
            ck0 = n;
            R->no_cp_band = hold0 < 0;
            if (hold0 < 0) hold0 = n_ramp1; /* BOOT overshoots T_cp and never sits in +-1.5 C: fit the hold from its first sample (flagged) */
            if (getenv("E3D_DBG")) { printf("DBG cp: n=%d n_ramp1=%d hold0=%d T=%.1f %.1f %.1f t_cp=%.1f\n", n, n_ramp1, hold0, D.T10[0][n-1], nz>1?D.T10[1][n-1]:0, nz>2?D.T10[2][n-1]:0, t_cp); for (int k = n_ramp1; k < n; k += 18) printf("  k=%d T0=%.1f C0=%.3f\n", k, D.T10[0][k], D.C10[0][k]); }
            bool cp_ok = hold0 >= 0 && n_ramp1 > 0;
            int n_hold = n - (hold0 < 0 ? n : hold0);
            const int win_n = (int)(WIN_S / DT_S);
            aaz_exp_fit_t hf[NZ];
            bool any_nopred = false;
            all_pred = true;
            if (cp_ok) {
                bool conv = true;
                for (int i = 0; i < nz; i++) {
                    if (!aaz_exp_fit(D.C10[i] + hold0, n_hold, DT_S, 0.0, &hf[i])) { cp_ok = false; break; }
                    u_cp[i] = hf[i].u_inf;
                    if (hf[i].tau_s > tau_floor) tau_floor = hf[i].tau_s;
                    aaz_exp_fit_t cf;
                    if (!aaz_exp_fit_converged(D.C10[i] + hold0, n_hold, 60, DT_S, 0.02, &cf) || n_hold * DT_S < 2.0 * cf.tau_s) conv = false;
                }
                R->cp_conv = conv;
            }
            R->cp_ok = cp_ok;
            if (cp_ok) {
                for (int i = 0; i < nz; i++) {
                    has_pred[i] = false;
                    double rr, kk;
                    if (aaz_kprime(D.T10[i] + n_ramp1 - win_n, D.C10[i] + n_ramp1 - win_n, win_n, DT_S, u_cp[i], t_cp, 0.0, &rr, &kk, NULL)) kp_use[i] = kk;
                    int s0 = REST_N;
                    while (s0 < n_ramp1 && D.T10[i][s0] < t_amb + 0.3 * (t_cp - t_amb)) s0++;
                    double cfree;
                    if (!aaz_hold_curve_fit_offset(D.T10[i] + s0, D.C10[i] + s0, n_ramp1 - s0, win_n, t_amb, &loss[i], &cfree) || !aaz_loss_anchor(&loss[i], t_cp, u_cp[i])) { any_nopred = true, all_pred = false; continue; }
                    has_pred[i] = true;
                    double twin = 0.0, kpc;
                    for (int k = n_ramp1 - win_n; k < n_ramp1; k++) twin += D.T10[i][k];
                    twin /= win_n;
                    if (aaz_kprime(D.T10[i] + n_ramp1 - win_n, D.C10[i] + n_ramp1 - win_n, win_n, DT_S, aaz_loss_u(&loss[i], twin), twin, 0.0, NULL, &kpc, NULL)) {
                        double wm = 0.0;
                        for (int k = n_ramp1 - win_n; k < n_ramp1; k++) wm += D.C10[i][k];
                        if (wm / win_n < AAZ_SAT_DUTY) { kp_use[i] = kpc; if (kramp <= 0.0 || kpc < kramp) kramp = kpc; }
                    }
                }
                (void)any_nopred;
                aaz_cp_plan_t plan;
                aaz_checkpoint_plan(u_cp, nz, 0.0, 0.0, R->cp_conv, &plan);
                R->cp_stop = plan.stop;
                R->kramp = kramp;
                R->curve_all = all_pred && kramp > 0.0;
                for (int i = 0; i < nz; i++) {
                    R->u_cp[i] = u_cp[i], R->kp_use[i] = kp_use[i];
                    double tau = (kp_use[i] > 0.0 && u_cp[i] > 0.0) ? ((t_cp - t_amb) / u_cp[i]) / kp_use[i] : 0.0;
                    R->ti_b[i] = tau > 0.0 ? fmin(7200.0, fmax(600.0, tau)) : 0.0;
                }
                if (plan.stop) { /* the checkpoint hold is the T_test hold: dwell here */
                    R->t_test = t_cp;
                    double seedv[NZ] = {0};
                    float sf[NZ];
                    for (int i = 0; i < nz; i++) sf[i] = (float)fmin(1.0, fmax(0.0, u_cp[i]));
                    (void)seedv;
                    D.t_test = t_cp;
                    if (!sfe_hold_now(S, (float)t_cp, 0.0f, cand->seed ? sf : NULL)) break;
                    D.hold_called = true, D.dw_t0 = (double)D.tick, dw0 = n;
                    D.phase = 5;
                    if (cand->ti) for (int i = 0; i < nz; i++) if (R->ti_b[i] > 0.0) sfe_set_zone_ti(S, i, (float)R->ti_b[i]);
                    continue;
                }
            }
            /* start the detector */
            gb_on = true;
            double kc_zone[NZ] = {0, 0, 0};
            for (int i = 0; i < nz; i++) (void)aaz_gb_init(&g_gbz[i], DT_S, AAZ_GB_BIN_N, AAZ_GB_WIN_N, t_amb, t_amb + AAZ_GB_START_FRAC * (t_cp - t_amb), AAZ_GB_TAU_CAP_FRAC, kc_zone[i]);
            for (int k = 0; k < n; k++) for (int i = 0; i < nz; i++) aaz_gb_tick(&g_gbz[i], D.T10[i][k], D.C10[i][k]);
            for (int i = 0; i < nz; i++) (void)aaz_gb_refit(&g_gbz[i]);
            last_fit = n;
        }
        /* rate rules (decision 9 / Q4): duty backoff on ramps, plus the hold-curve cap on the climb */
        if (!D.hold_called && (D.phase == 2 || D.phase == 4)) {
            double mc = 0.0;
            for (int i = 0; i < nz; i++) mc += D.C10[i][n - 1] / nz;
            acc5 += mc;
            if (++cnt5 == 30) {
                if (acc5 / cnt5 > AAZ_HEADROOM_DUTY && scale > 0.25) scale *= 0.85;
                cnt5 = 0, acc5 = 0.0;
            }
            double rate = rate0 * scale;
            if (D.phase == 4 && R->curve_all && kramp > 0.0) {
                double tm = 0.0, uh = 0.0;
                for (int i = 0; i < nz; i++) tm += D.T10[i][n - 1] / nz;
                for (int i = 0; i < nz; i++) if (has_pred[i]) { double u = aaz_loss_u(&loss[i], tm); if (u > uh) uh = u; }
                double cap = 0.8 * kramp * (0.9 - uh);
                { const char *fe = getenv("E3D_FLOOR"); double ff = fe ? atof(fe) : 0.2; if (cap < ff * rate0) cap = ff * rate0; } /* Q4 floor: 20% of rate0 = 0.5 C/min = guard 1's own minimum rise */
                if (cap < rate) rate = cap;
            }
            if (fabs(rate - cur_rate) > 0.01 * cur_rate) { if (sfe_set_rate(S, (float)(rate * 3600.0))) cur_rate = rate; }
        }
        /* the climb detector */
        if (D.phase == 4 && gb_on && !D.hold_called) {
            bool fire = false, arrive = false;
            double m[NZ], tt = NAN;
            bool gone[NZ];
            if (n - ck0 >= 2 * AAZ_GB_WIN_N) {
                if (n - last_fit >= 60) { for (int i = 0; i < nz; i++) (void)aaz_gb_refit(&g_gbz[i]); last_fit = n; }
                zone_metric_all(&D, nz, kp_use, cur_rate, m, gone);
                for (int i = 0; i < nz && !fire; i++) if (gone[i]) fire = true, tt = D.last_rd[i];
            }
            if (!fire && fabs((double)D.sp - t_nom) < 0.01 && !D.moving) arrive = true, tt = NAN;
            if (fire || arrive) {
                if (!(fire || arrive)) continue;
                double mm[NZ]; bool gg[NZ];
                if (n - ck0 >= 2 * AAZ_GB_WIN_N) zone_metric_all(&D, nz, kp_use, cur_rate, mm, gg); else for (int i = 0; i < nz; i++) mm[i] = u_cp[i];
                float sf[NZ];
                for (int i = 0; i < nz; i++) { double v = isfinite(mm[i]) ? mm[i] : 0.5; R->seed_u[i] = v; sf[i] = (float)fmin(1.0, fmax(0.0, v)); }
                R->fired = fire;
                R->t_test = fire ? tt : t_nom;
                R->climb_min = (n - ck0) * DT_S / 60.0;
                D.t_test = R->t_test;
                if (!sfe_hold_now(S, fire ? (float)tt : NAN, 0.0f, cand->seed ? sf : NULL)) break;
                D.hold_called = true, D.dw_t0 = (double)D.tick, dw0 = n;
                D.phase = 5;
                if (cand->ti) for (int i = 0; i < nz; i++) if (R->ti_b[i] > 0.0) sfe_set_zone_ti(S, i, (float)R->ti_b[i]);
                if (dead_mode == 2) { sfe_inject_element_weak(S, D.kill_zone, 0.0f); D.killed = true; D.kill_t = (double)D.tick; D.pre_trip = D.pre_trip; }
            }
            continue;
        }
        /* the dwell */
        if (D.hold_called && dw0 >= 0) {
            int nd = n - dw0;
            if (dead_mode == 1 && !D.killed && nd >= 180) { sfe_inject_element_weak(S, D.kill_zone, 0.0f); D.killed = true; D.kill_t = (double)D.tick; }
            if (dead_mode) {
                if (D.dead_tripped || (D.killed && (double)D.tick - D.kill_t > 5400.0)) { R->dwell_done = true; break; }
                continue;
            }
            for (int i = 0; i < nz && !R->test_stop; i++) {
                if (nd >= 60) {
                    double wm = 0.0;
                    for (int k = n - 60; k < n; k++) wm += D.C10[i][k];
                    if (wm / 60.0 >= 0.99 && ((double)D.sp - D.last_rd[i]) > SFE_SETTLE_BAND_C) R->test_stop = true;
                }
            }
            if (R->test_stop) break;
            if (nd >= 540 && nd % 60 == 0) {
                const double *uu[NZ];
                for (int i = 0; i < nz; i++) uu[i] = D.C10[i] + dw0;
                bool dok = aaz_dwell_balance(uu, nz, nd, DT_S, D.t_test, t_amb, NULL, tau_floor, &dw);
                bool conv = dok && dw.soaked_all;
                for (int i = 0; conv && i < nz; i++) conv = aaz_exp_fit_converged(uu[i], nd, 60, DT_S, 0.02, NULL);
                if (conv) { R->dwell_done = true; break; }
            }
            if (nd >= 1440) { R->dwell_done = false; break; }
        }
    }
    bool timed = res.timed_out;
    R->climb_timeout = !D.hold_called && timed;
    R->dwell_min = dw0 >= 0 ? (D.n10 - dw0) / 6.0 : 0.0;
    D.end_under = -1e9, D.end_over = -1e9;
    for (int i = 0; i < nz; i++) { double e = D.ema[i] - D.sp; if (-e > D.end_under) D.end_under = -e; if (e > D.end_over) D.end_over = e; }
    sfe_close(S);
    for (int i = 0; i < nz; i++) if (res.ramp_rms_c[i] > R->rms) R->rms = res.ramp_rms_c[i];
    R->total_h = res.total_s / 3600.0;
    R->reach = D.reach_t >= 0.0 ? 1.0 : 0.0;
    R->settle_s = (D.reach_t >= 0.0 && D.last_out_t < (R->dwell_min * 60.0 - 600.0)) ? D.last_out_t : -1.0;
    if (dw0 >= 0 && D.n10 - dw0 >= 180) {
        double ue = 0.0, ul = 0.0;
        for (int i = 0; i < nz; i++) { for (int k = dw0; k < dw0 + 60; k++) ue += D.C10[i][k]; for (int k = D.n10 - 60; k < D.n10; k++) ul += D.C10[i][k]; }
        R->u_early = ue / (60.0 * nz), R->u_late = ul / (60.0 * nz);
    }
    if (R->t_test > 0.0) solve_hold(&fp, nz, R->t_test, R->u_true);
    R->ok = true;
    return true;
}

static void print_run_m1(const char *pn, unsigned seed, int ra, const cand_t *cd, const m1_t *R)
{
    int ph = D.first_phase;
    printf("RUN,m1,%s,%u,%d,%s,fired=%d,t_test=%.1f,climb_min=%.0f,dwell_min=%.0f,cp_ok=%d,cp_stop=%d,no_band=%d,curve=%d,test_stop=%d,climb_to=%d,rms=%.2f,reach=%.0f,reach_min=%.1f,settle_min=%.1f,"
           "over_ema=%.2f,under_ema=%.2f,over_raw20=%.2f,under_raw=%.2f,dip=%.2f,end_under=%.2f,end_over=%.2f,total_h=%.2f,seedu=%.2f/%.2f/%.2f,utrue=%.2f/%.2f/%.2f,uearly=%.3f,ulate=%.3f,trip=%d,tz=%d,tphase=%s,tt=%.0f,g1=%d,%d,%d,%d,%d,%d,g3=%d,%d,%d,%d,%d,%d\n",
           pn, seed, ra, cd->name, R->fired, R->t_test, R->climb_min, R->dwell_min, R->cp_ok, R->cp_stop, R->no_cp_band, R->curve_all, R->test_stop, R->climb_timeout, R->rms, R->reach,
           D.reach_t >= 0 ? D.reach_t / 60.0 : -1.0, R->settle_s >= 0 ? R->settle_s / 60.0 : -1.0, D.over_ema > -1e8 ? D.over_ema : NAN, D.under_ema > -1e8 ? D.under_ema : NAN,
           D.over_raw20 > -1e8 ? D.over_raw20 : NAN, D.under_raw > -1e8 ? D.under_raw : NAN, D.dip > -1e8 ? D.dip : NAN, D.end_under, D.end_over, R->total_h, R->seed_u[0], R->seed_u[1], R->seed_u[2], R->u_true[0], R->u_true[1], R->u_true[2], R->u_early, R->u_late, D.first_reason, D.first_zone, ph >= 0 && ph < 6 && D.first_reason ? k_ph_m1[ph] : "-", D.first_t,
           D.nphase_g1[0], D.nphase_g1[1], D.nphase_g1[2], D.nphase_g1[3], D.nphase_g1[4], D.nphase_g1[5], D.nphase_g3[0], D.nphase_g3[1], D.nphase_g3[2], D.nphase_g3[3], D.nphase_g3[4], D.nphase_g3[5]);
}

/* ------------------------------ S4 BOOT classification ------------------------------ */
static bool run_s4(const sim_kiln_cfg_t *cfgraw, double peak, unsigned seed, int ra)
{
    sim_kiln_cfg_t fp = *cfgraw;
    const int nz = fp.zone_count;
    for (int i = 0; i < nz; i++) fp.zone[i].plant.heater_power_w /= (float)ct_of_t(SIM_KILN_BIG_T_TEST_C);
    sfe_cfg_t cfg;
    sfe_cfg_default(&cfg);
    cfg.plant = fp;
    cfg.ramp_assist = ra != 0;
    cfg.dwell_lock = true;
    cfg.plant.supply_walk_amp = 0.02f;
    cfg.plant.supply_walk_seed = seed * 77u;
    sfe_bootstrap_apply(&cfg, SIM_KILN_BIG_MAX_TEMP_C, SFE_BOOT_DEFAULT);
    sfe_profile_standard(&cfg, (float)peak);
    cfg.seg[1].hold_s = 3600.0f;
    memset(&D, 0, sizeof(D));
    D.nz = nz, D.mode = 0, D.peak = (double)(float)peak, D.last_phase = -1;
    D.preset = g_cur_preset, D.seed = seed, D.ra = ra, D.candname = "boot";
    tctx_init(&D.c, nz, cfg.zone, (double)SIM_KILN_BIG_MAX_TEMP_C, true);
    D.c.lock_band_c = cfg.ramp_lock_band_c;
    cfg.trace = my_cb, cfg.trace_ctx = &D;
    sfe_result_t r;
    if (!sfe_run(&cfg, &r)) return false;
    printf("RUN,s4,%s,%u,%d,boot,trip=%d,tz=%d,tphase=%s,tt=%.0f,g1=%d,%d,%d,%d,g3=%d,%d,%d,%d,reached=%d,total_h=%.2f\n", g_cur_preset, seed, ra, D.first_reason, D.first_zone,
           D.first_reason && D.first_phase < 4 ? k_ph_s4[D.first_phase] : "-", D.first_t, D.nphase_g1[0], D.nphase_g1[1], D.nphase_g1[2], D.nphase_g1[3], D.nphase_g3[0], D.nphase_g3[1],
           D.nphase_g3[2], D.nphase_g3[3], r.reached_peak, r.total_s / 3600.0);
    return true;
}

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: e3d_study s4 <ra> <seeds> [only] | m1 <ra> <cand> <seeds> [only] | dead <ra> <cand> <seeds> <mode> [only]\n"); return 2; }
    const char *kind = argv[1];
    int ra = atoi(argv[2]);
    const char *only = NULL;
    cand_t cand;
    int nseed, dead_mode = 0, seed0 = 1;
    if (!strcmp(kind, "s4")) { nseed = atoi(argv[3]); if (argc > 4) only = argv[4]; (void)parse_cand("d", &cand); }
    else {
        if (!parse_cand(argv[3], &cand)) { fprintf(stderr, "bad cand\n"); return 2; }
        nseed = atoi(argv[4]);
        if (!strcmp(kind, "dead")) { dead_mode = atoi(argv[5]); if (argc > 6) only = argv[6]; }
        else if (argc > 5) only = argv[5];
    }
    if (getenv("E3D_SEED0")) seed0 = atoi(getenv("E3D_SEED0"));
    g_ra = ra != 0;
    g_dwell = true;
    for (int k = 0; k_presets_default[k].name; k++) {
        const ab_preset_t *ap = &k_presets_default[k];
        if (only && !strstr(ap->name, only)) continue;
        sim_kiln_cfg_t cfg;
        if (!ab_preset(ap->name, &cfg)) { printf("PRESET_UNKNOWN,%s\n", ap->name); continue; }
        truth_t tr;
        if (!truth_build(&cfg, &tr)) { printf("TRUTH_FAIL,%s\n", ap->name); continue; }
        g_cur_preset = ap->name;
        printf("PRESET,%s,t_star=%.1f,t_cp=%.1f,t_nom=%.1f,nz=%d\n", ap->name, tr.t_star, tr.t_cp, tr.t_nom, cfg.zone_count);
        double peak = fmin(1000.0, fmax(650.0, 0.95 * tr.t_star));
        g_peak_now = peak;
        for (int s = seed0; s < seed0 + nseed; s++) {
            if (!strcmp(kind, "s4")) { run_s4(&cfg, peak, (unsigned)s, ra); }
            else {
                m1_t R;
                g_peak_now = 0.0;
                run_m1(&cfg, &tr, (unsigned)s, ra, &cand, dead_mode, &R);
                if (dead_mode) printf("DEAD,%s,%u,%d,%s,mode=%d,killed=%d,tripped=%d,reason=%d,dt_s=%.0f,pre_trip=%d,hold=%d,t_test=%.1f\n", ap->name, (unsigned)s, ra, cand.name, dead_mode, D.killed, D.dead_tripped,
                                          D.dead_reason, D.dead_tripped ? D.dead_trip_dt : -1.0, D.pre_trip, D.hold_called, R.t_test);
                else print_run_m1(ap->name, (unsigned)s, ra, &cand, &R);
            }
            fflush(stdout);
        }
    }
    return 0;
}
