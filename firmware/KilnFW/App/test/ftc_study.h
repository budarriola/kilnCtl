/* frozentc Phase 1 study (docs/sim/FROZENTC_STUDY.md): shadow detectors and the probe-to-rail actuator for a thermocouple that sticks WITH noise
 * while its zone runs under the duty rail. Included by sim_tube_study.c after gctx_t. Host build only, all behind env switches; nothing here is production.
 *   KILN_FTC_P=1        candidate P: probe a zone to the rail (zone_gate override duty 1.0) when it is >= X C under its setpoint, its reading rose < Y C over N min,
 *                       its mean duty over those N min is under 0.85. X = KILN_FTC_X (10), N = KILN_FTC_N (10 min), Y = KILN_FTC_Y (2 C), probe length KILN_FTC_PDUR (600 s)
 *   KILN_FTC_SHADOW=1   candidates R and M computed in shadow (they never act): statistics of every qualifying window and first-fire times at the thresholds below
 * All detectors work on one-minute block means. Qualifying window (R, M): W blocks (KILN_FTC_W, 30), mean (setpoint - controller reading) >= XQ (10), mean raw reading >= 150 C,
 * mean duty < 0.85, raw rise over the window < YQ (2 C). */
#ifndef FTC_STUDY_H
#define FTC_STUDY_H
#define FTC_RING 64
#define FTC_NTH 3
typedef struct {
    float raw[FTC_RING], rd[FTC_RING], sp[FTC_RING], u[FTC_RING], tr[FTC_RING], tm[FTC_RING]; /* block means: raw reading, controller reading, setpoint, duty, true sensor node; tm = block end time */
    long nb;                 /* blocks closed */
    double s_raw, s_rd, s_sp, s_u, s_tr;
    int n;
    double probe_until;      /* probe active until this time (s); 0 none */
    float probe_start_raw;   /* block mean of the reading when the probe began */
    int probes_aborted;      /* probes ended early because the reading rose (a live zone) */
    long hist_from;          /* blocks with index < hist_from are not used (a probe or a startup closed the history) */
    int probes_pre, probes_post;
    double first_probe_t;    /* first probe start (any time), < 0 none */
    double first_probe_post_t;
    float first_probe_true_c;
    /* R / M shadow */
    int nq;                  /* qualifying windows seen */
    float m_def_max;         /* M: largest expected-minus-measured rise over a qualifying window (C) */
    float r_corr_min;        /* R: smallest max-lag correlation over a qualifying window with enough duty variation */
    int r_n;                 /* qualifying windows where R was defined */
    double m_fire_t[FTC_NTH], r_fire_t[2];  /* first fire time (s since run start) per threshold, < 0 none */
    float m_fire_true[FTC_NTH], r_fire_true[2];
    bool m_fire_pre[FTC_NTH], r_fire_pre[2]; /* fired before the injection */
    float q_rise_min;        /* smallest-rise qualifying window (diagnostic) */
} ftc_zone_t;
static ftc_zone_t s_ftc[NZ];
static bool s_ftc_p, s_ftc_shadow, s_ftc_run;
static int s_h_n = 0;
static float s_ftc_x = 10.0f, s_ftc_y = 2.0f, s_ftc_pdur = 600.0f, s_ftc_xq = 10.0f, s_ftc_yq = 2.0f;
static int s_ftc_n = 10, s_ftc_w = 30;
static float s_ftc_abort = 3.0f; /* KILN_FTC_ABORT: a probe ends as soon as the one-minute reading mean has risen this far above its start (0 = never) */
static const float k_ftc_m_th[FTC_NTH] = {10.0f, 20.0f, 40.0f};
static const float k_ftc_r_th[2] = {0.25f, 0.40f};
static void ftc_env(void)
{
    const char *e;
    s_ftc_p = getenv("KILN_FTC_P") != NULL && atoi(getenv("KILN_FTC_P")) != 0;
    s_ftc_shadow = getenv("KILN_FTC_SHADOW") != NULL && atoi(getenv("KILN_FTC_SHADOW")) != 0;
    if ((e = getenv("KILN_FTC_X"))) s_ftc_x = (float)atof(e);
    if ((e = getenv("KILN_FTC_Y"))) s_ftc_y = (float)atof(e);
    if ((e = getenv("KILN_FTC_N"))) s_ftc_n = atoi(e);
    if ((e = getenv("KILN_FTC_PDUR"))) s_ftc_pdur = (float)atof(e);
    if ((e = getenv("KILN_FTC_W"))) s_ftc_w = atoi(e);
    if ((e = getenv("KILN_FTC_XQ"))) s_ftc_xq = (float)atof(e);
    if ((e = getenv("KILN_FTC_YQ"))) s_ftc_yq = (float)atof(e);
    if ((e = getenv("KILN_FTC_ABORT"))) s_ftc_abort = (float)atof(e);
    if (s_ftc_n < 2) s_ftc_n = 2;
    if (s_ftc_n > FTC_RING - 2) s_ftc_n = FTC_RING - 2;
    if (s_ftc_w < 6) s_ftc_w = 6;
    if (s_ftc_w > FTC_RING - 2) s_ftc_w = FTC_RING - 2;
}
static void ftc_reset(void)
{
    memset(s_ftc, 0, sizeof(s_ftc));
    s_h_n = 0;
    for (int z = 0; z < NZ; z++) {
        s_ftc[z].first_probe_t = s_ftc[z].first_probe_post_t = -1.0;
        for (int k = 0; k < FTC_NTH; k++) s_ftc[z].m_fire_t[k] = -1.0;
        for (int k = 0; k < 2; k++) s_ftc[z].r_fire_t[k] = -1.0;
        s_ftc[z].r_corr_min = 9.0f, s_ftc[z].q_rise_min = 1e9f;
    }
}
#define FTC_AT(f, zs, back) ((zs)->f[((zs)->nb - 1 - (back)) % FTC_RING])
/* the model's expected end reading over the window (first-order lag toward 20 + K u, dead time shifted), from the measured start reading; block step 60 s */
static float ftc_model_expect(const gctx_t *g, int z, const ftc_zone_t *zs, int W)
{
    const float K = g->ff_k[z], tau = g->ff_tau[z];
    const int dlag = (int)(g->ff_dead[z] / 60.0f + 0.5f);
    float y = FTC_AT(raw, zs, W);
    for (int s = W; s >= 1; s--) { /* the block from back index s to s-1 is driven by the duty that left dlag blocks earlier */
        int bu = s + dlag;
        if (bu > FTC_RING - 2) bu = FTC_RING - 2;
        if (bu > zs->nb - 1) bu = (int)(zs->nb - 1);
        const float tss = 20.0f + K * FTC_AT(u, zs, bu);
        y += (tss - y) * (1.0f - expf(-60.0f / tau));
    }
    return y;
}
static void ftc_block(gctx_t *g, int z, double t_s)
{
    ftc_zone_t *zs = &s_ftc[z];
    const bool pre = t_s < g->arm_t;
    const long i = zs->nb % FTC_RING;
    zs->raw[i] = (float)(zs->s_raw / zs->n), zs->rd[i] = (float)(zs->s_rd / zs->n), zs->sp[i] = (float)(zs->s_sp / zs->n), zs->u[i] = (float)(zs->s_u / zs->n), zs->tr[i] = (float)(zs->s_tr / zs->n);
    zs->tm[i] = (float)t_s;
    zs->nb++;
    zs->s_raw = zs->s_rd = zs->s_sp = zs->s_u = zs->s_tr = 0.0, zs->n = 0;
    if (!isfinite(zs->raw[i]) || !isfinite(zs->rd[i])) zs->hist_from = zs->nb; /* an unusable sample pauses the history */
    /* ---- P ---- */
    if (s_ftc_p && t_s < zs->probe_until && s_ftc_abort > 0.0f && zs->raw[i] - zs->probe_start_raw >= s_ftc_abort) { /* the reading followed the rail: a live zone, end the probe */
        zs->probe_until = t_s, zs->probes_aborted++;
        zs->hist_from = zs->nb + 1;
    }
    if (s_ftc_p && t_s >= zs->probe_until && !g->thermal_off[z]) {
        const int N = s_ftc_n;
        if (zs->nb - zs->hist_from >= N + 1) {
            double eerr = 0.0, eu = 0.0;
            for (int b = 0; b <= N; b++) { eerr += FTC_AT(sp, zs, b) - FTC_AT(rd, zs, b); eu += FTC_AT(u, zs, b); }
            eerr /= (N + 1), eu /= (N + 1);
            const float rise = FTC_AT(raw, zs, 0) - FTC_AT(raw, zs, N);
            if (eerr >= s_ftc_x && FTC_AT(sp, zs, 0) - FTC_AT(rd, zs, 0) >= s_ftc_x && eu < 0.85 && FTC_AT(raw, zs, 0) >= 150.0f && rise < s_ftc_y) {
                zs->probe_start_raw = FTC_AT(raw, zs, 0);
                zs->probe_until = t_s + (double)s_ftc_pdur;
                zs->hist_from = zs->nb + (long)(s_ftc_pdur / 60.0 + 0.5); /* the probe's own blocks and its settling are not history */
                if (pre) zs->probes_pre++; else zs->probes_post++;
                if (zs->first_probe_t < 0.0) { zs->first_probe_t = t_s; zs->first_probe_true_c = zs->tr[i]; }
                if (!pre && zs->first_probe_post_t < 0.0) zs->first_probe_post_t = t_s;
            }
        }
    }
    /* ---- R and M (shadow) ---- */
    if (s_ftc_shadow && t_s >= zs->probe_until) {
        const int W = s_ftc_w;
        if (zs->nb - zs->hist_from >= W + 1 && zs->nb >= W + 1) {
            double eerr = 0.0, eu = 0.0, er = 0.0;
            for (int b = 0; b <= W; b++) { eerr += FTC_AT(sp, zs, b) - FTC_AT(rd, zs, b); eu += FTC_AT(u, zs, b); er += FTC_AT(raw, zs, b); }
            eerr /= (W + 1), eu /= (W + 1), er /= (W + 1);
            const float rise = FTC_AT(raw, zs, 0) - FTC_AT(raw, zs, W);
            if (eerr >= s_ftc_xq && er >= 150.0 && eu < 0.85 && rise < s_ftc_yq) {
                zs->nq++;
                if (rise < zs->q_rise_min) zs->q_rise_min = rise;
                if (g->ff_on[z] && g->ff_k[z] > 0.0f && g->ff_tau[z] > 0.0f) {
                    const float def = ftc_model_expect(g, z, zs, W) - FTC_AT(raw, zs, 0);
                    if (def > zs->m_def_max) zs->m_def_max = def;
                    for (int k = 0; k < FTC_NTH; k++) if (def >= k_ftc_m_th[k] && zs->m_fire_t[k] < 0.0) { zs->m_fire_t[k] = t_s, zs->m_fire_true[k] = zs->tr[i], zs->m_fire_pre[k] = pre; }
                }
                /* R: correlation of the block-to-block reading change with the duty of the same or an earlier block (lag 0..7), duty variation required (std >= 0.05) */
                {
                    double mu = 0.0, su = 0.0;
                    for (int b = 0; b <= W; b++) mu += FTC_AT(u, zs, b);
                    mu /= (W + 1);
                    for (int b = 0; b <= W; b++) { const double d = FTC_AT(u, zs, b) - mu; su += d * d; }
                    su = sqrt(su / (W + 1));
                    if (su >= 0.05) {
                        double dm = 0.0, sd = 0.0;
                        const int nd = W - 8; /* differences d_k for k = 8 .. W so the largest lag still has duty */
                        for (int k = 0; k < nd; k++) dm += FTC_AT(raw, zs, k) - FTC_AT(raw, zs, k + 1);
                        dm /= nd;
                        for (int k = 0; k < nd; k++) { const double d = (FTC_AT(raw, zs, k) - FTC_AT(raw, zs, k + 1)) - dm; sd += d * d; }
                        sd = sqrt(sd / nd);
                        float best = -2.0f;
                        if (sd > 1e-6) {
                            for (int lag = 0; lag < 8; lag++) {
                                double cu = 0.0, cum = 0.0;
                                for (int k = 0; k < nd; k++) cum += FTC_AT(u, zs, k + 1 + lag);
                                cum /= nd;
                                double suu = 0.0;
                                for (int k = 0; k < nd; k++) { const double a = FTC_AT(u, zs, k + 1 + lag) - cum, b = (FTC_AT(raw, zs, k) - FTC_AT(raw, zs, k + 1)) - dm; cu += a * b; suu += a * a; }
                                if (suu > 1e-12) { const float c = (float)(cu / (sqrt(suu) * sd * sqrt((double)nd))); if (c > best) best = c; }
                            }
                        }
                        if (best > -2.0f) {
                            zs->r_n++;
                            if (best < zs->r_corr_min) zs->r_corr_min = best;
                            for (int k = 0; k < 2; k++) if (best < k_ftc_r_th[k] && zs->r_fire_t[k] < 0.0) { zs->r_fire_t[k] = t_s, zs->r_fire_true[k] = zs->tr[i], zs->r_fire_pre[k] = pre; }
                        }
                    }
                }
            }
        }
    }
}

/* ---- frozentc measurement 2: shadow statistics D (duty divergence) and E (wind-up without response), computed offline from a 1 s record of the firing ---- */
#define FTC_HN 90000
static float s_h_duty[NZ][FTC_HN], s_h_rd[NZ][FTC_HN], s_h_sp[NZ][FTC_HN], s_h_true[NZ][FTC_HN];
static int s_h_nz = 3;
static void ftc_rec(const gctx_t *g, double t_s, const float sp[SFE_MAX_ZONES], const float rd[], const float duty[])
{
    if (!s_ftc_run) return;
    const int i = (int)t_s;
    if (i < 0 || i >= FTC_HN) return;
    s_h_nz = g->nz < NZ ? g->nz : NZ;
    for (int z = 0; z < NZ; z++) {
        s_h_duty[z][i] = duty[z], s_h_rd[z][i] = rd[z], s_h_sp[z][i] = sp[z];
        s_h_true[z][i] = (g->st && z < g->nz) ? g->st->zone[z].sensor_node_c : rd[z];
    }
    if (i + 1 > s_h_n) s_h_n = i + 1;
}
static float ftc_mean(const float *a, int i0, int i1) /* mean over [i0, i1) */
{
    double s = 0.0;
    for (int i = i0; i < i1; i++) s += a[i];
    return i1 > i0 ? (float)(s / (i1 - i0)) : 0.0f;
}
#define FTC_NG 5
static const float k_ftc_dg[FTC_NG] = {0.05f, 0.10f, 0.15f, 0.20f, 0.30f};
/* one row: label, config, injection time and trip time (absolute s, trip < 0 = none), fault zone (-1 none) */
static void ftc_dstat(const char *label, const char *cfg, double inj_abs, double trip_abs, int fz)
{
    static const int Ws[3] = {600, 900, 1200};
    const int tend = (trip_abs >= 0.0 && (int)trip_abs < s_h_n) ? (int)trip_abs : s_h_n;
    for (int wi = 0; wi < 3; wi++) {
        const int W = Ws[wi], H = W / 2;
        float dmax_pre = -9.0f, emax_pre = -9.0f, dmax = -9.0f, emax = -9.0f, dA_at_max = 0, dP_at_max = 0;
        float dAmax = -9.0f, dP_at_dAmax = 0; int dAmax_t = -1, dAmax_z = -1, dmax_t = -1, dmax_z = -1, emax_t = -1, emax_z = -1;
        double dfire[FTC_NG] = {-1, -1, -1, -1, -1}; float dfire_c[FTC_NG] = {0}; int dfire_z[FTC_NG] = {-1, -1, -1, -1, -1};
        double efire[FTC_NG] = {-1, -1, -1, -1, -1}; float efire_c[FTC_NG] = {0}; int efire_z[FTC_NG] = {-1, -1, -1, -1, -1};
        for (int t = W; t < tend; t += 30) {
            bool ok_all = true;
            for (int z = 0; z < s_h_nz && ok_all; z++) {
                for (int i = t - W; i <= t; i += 10) if (fabsf(s_h_sp[z][i] - s_h_rd[z][i]) > 5.0f) { ok_all = false; break; }
                if (ok_all && fabsf(ftc_mean(s_h_rd[z], t - 60, t) - ftc_mean(s_h_rd[z], t - W, t - W + 60)) >= 2.0f) ok_all = false;
            }
            for (int a = 0; a < s_h_nz; a++) {
                const float dA = ftc_mean(s_h_duty[a], t - H, t) - ftc_mean(s_h_duty[a], t - W, t - H);
                float dP = 0.0f; int np = 0;
                for (int b = 0; b < s_h_nz; b++) if (b != a) { dP += ftc_mean(s_h_duty[b], t - H, t) - ftc_mean(s_h_duty[b], t - W, t - H); np++; }
                if (np) dP /= (float)np;
                /* D: every usable zone near its setpoint and flat; A up, the others down */
                if (ok_all && np) {
                    const float d = fminf(dA, -dP);
                    if (t < inj_abs) { if (d > dmax_pre) dmax_pre = d; }
                    else {
                        if (d > dmax) dmax = d, dA_at_max = dA, dP_at_max = dP, dmax_t = t, dmax_z = a;
                        if (dA > dAmax) dAmax = dA, dP_at_dAmax = dP, dAmax_t = t, dAmax_z = a;
                    }
                    for (int k = 0; k < FTC_NG; k++)
                        if (t >= inj_abs && dfire[k] < 0 && dA >= k_ftc_dg[k] && -dP >= k_ftc_dg[k]) dfire[k] = (double)t - inj_abs, dfire_c[k] = s_h_true[a][t - 1], dfire_z[k] = a;
                }
                /* E: zone A alone: duty up, reading flat (< 1 C), error not shrinking */
                const float r1 = ftc_mean(s_h_rd[a], t - 60, t), r0 = ftc_mean(s_h_rd[a], t - W, t - W + 60);
                const float e1 = ftc_mean(s_h_sp[a], t - 60, t) - r1, e0 = ftc_mean(s_h_sp[a], t - W, t - W + 60) - r0;
                if (fabsf(r1 - r0) < 1.0f && e1 >= e0) {
                    if (t < inj_abs) { if (dA > emax_pre) emax_pre = dA; }
                    else {
                        if (dA > emax) emax = dA, emax_t = t, emax_z = a;
                    }
                    for (int k = 0; k < FTC_NG; k++)
                        if (t >= inj_abs && efire[k] < 0 && dA >= k_ftc_dg[k]) efire[k] = (double)t - inj_abs, efire_c[k] = s_h_true[a][t - 1], efire_z[k] = a;
                }
            }
        }
        printf("DSTAT | %s | %s | W %d | inj %.0f trip %.0f | pre-inj max D %.3f E %.3f | post D max %.3f (z%d t+%.0f dA %.3f -dP %.3f) | max dA %.3f (z%d t+%.0f dP %+.3f) | E max %.3f (z%d t+%.0f)", label, cfg, W / 60, inj_abs, trip_abs, (double)dmax_pre, (double)emax_pre, (double)dmax, dmax_z, (double)dmax_t - inj_abs, (double)dA_at_max, (double)-dP_at_max, (double)dAmax, dAmax_z, (double)dAmax_t - inj_abs, (double)dP_at_dAmax, (double)emax, emax_z, (double)emax_t - inj_abs);
        if (fz >= 0) {
            printf(" | D fire d=");
            for (int k = 0; k < FTC_NG; k++) { if (dfire[k] >= 0) printf(" %.2f:%.0fs/%.0fC(z%d)", (double)k_ftc_dg[k], dfire[k], (double)dfire_c[k], dfire_z[k]); else printf(" %.2f:none", (double)k_ftc_dg[k]); }
            printf(" | E fire d=");
            for (int k = 0; k < FTC_NG; k++) { if (efire[k] >= 0) printf(" %.2f:%.0fs/%.0fC(z%d)", (double)k_ftc_dg[k], efire[k], (double)efire_c[k], efire_z[k]); else printf(" %.2f:none", (double)k_ftc_dg[k]); }
        }
        printf("\n");
    }
}

/* F: hold with a zone at ~zero duty while its reading sits at setpoint and is not falling (a neighbour heats it). Shadow statistics. */
static void ftc_fstat1(int relaxed, const char *label, const char *cfg, double inj_abs, double trip_abs, int fz)
{
    static const int Ws[2] = {300, 600};
    static const float fl[3] = {0.00f, 0.02f, 0.05f};
    const int tend = (trip_abs >= 0.0 && (int)trip_abs < s_h_n) ? (int)trip_abs : s_h_n;
    for (int wi = 0; wi < 2; wi++) {
        const int W = Ws[wi];
        float minpre = 9.0f, minrelpre = 99.0f, minpost = 9.0f, minrelpost = 99.0f;
        int minpost_z = -1, minpost_t = -1;
        double ff[3] = {-1, -1, -1}; float fc[3] = {0}; int fzn[3] = {-1, -1, -1}, fhi[3] = {-1, -1, -1};
        for (int t = 600; t < tend; t += 30) {
            float av[NZ]; bool ok[NZ];
            for (int z = 0; z < s_h_nz; z++) {
                float smin = 1e9f, smax = -1e9f;
                for (int i = t - 600; i <= t; i += 10) { if (s_h_sp[z][i] < smin) smin = s_h_sp[z][i]; if (s_h_sp[z][i] > smax) smax = s_h_sp[z][i]; }
                const float r1 = ftc_mean(s_h_rd[z], t - 60, t), r0 = ftc_mean(s_h_rd[z], t - W, t - W + 60);
                av[z] = ftc_mean(s_h_duty[z], t - W, t);
                ok[z] = (smax - smin < 0.5f) && (relaxed ? (r1 - s_h_sp[z][t - 1] >= -3.0f) : (fabsf(r1 - s_h_sp[z][t - 1]) <= 3.0f)) && (r0 - r1) <= 1.0f;
            }
            if (getenv("KILN_FTC_FDBG") && W == 300 && !relaxed && t + 30 >= tend && fz >= 0)
                for (int z = 0; z < s_h_nz; z++) {
                    float smin2 = 1e9f, smax2 = -1e9f;
                    for (int i = t - 600; i <= t; i += 10) { if (s_h_sp[z][i] < smin2) smin2 = s_h_sp[z][i]; if (s_h_sp[z][i] > smax2) smax2 = s_h_sp[z][i]; }
                    printf("FDBG | %s | t %d z%d | av %.3f ok %d | sp[%.1f..%.1f] rd1 %.1f rd0 %.1f true %.1f\n", label, t, z, (double)av[z], ok[z], (double)smin2, (double)smax2, (double)ftc_mean(s_h_rd[z], t - 60, t), (double)ftc_mean(s_h_rd[z], t - W, t - W + 60), (double)s_h_true[z][t - 1]);
                }
            if (s_h_nz < 2) continue;
            float hot = -1e9f; int hz = 0, hi = 0;
            for (int z = 0; z < s_h_nz; z++) { if (s_h_true[z][t - 1] > hot) hot = s_h_true[z][t - 1], hz = z; if (av[z] > av[hi]) hi = z; }
            for (int z = 0; z < s_h_nz; z++) {
                if (!ok[z]) continue;
                float mo = 0; for (int b = 0; b < s_h_nz; b++) if (b != z) mo += av[b];
                mo /= (float)(s_h_nz - 1);
                const float rel = mo > 0.02f ? av[z] / mo : 99.0f;
                if (t < inj_abs) { if (av[z] < minpre) minpre = av[z]; if (rel < minrelpre) minrelpre = rel; }
                else {
                    if (av[z] < minpost) minpost = av[z], minpost_z = z, minpost_t = t;
                    if (rel < minrelpost) minrelpost = rel;
                    for (int k = 0; k < 3; k++) if (ff[k] < 0 && av[z] <= fl[k] + 1e-6f) ff[k] = (double)t - inj_abs, fc[k] = hot, fzn[k] = z, fhi[k] = hi;
                }
            }
            (void)hz;
        }
        printf("%s | %s | %s | W %d | inj %.0f trip %.0f | pre-inj min avg duty %.3f rel %.3f | post min %.3f (z%d t+%.0f) rel %.3f", relaxed ? "FSTATR" : "FSTAT", label, cfg, W / 60, inj_abs, trip_abs, (double)minpre, (double)minrelpre, (double)minpost, minpost_z, (double)minpost_t - inj_abs, (double)minrelpost);
        if (fz >= 0) {
            printf(" | fire");
            for (int k = 0; k < 3; k++) { if (ff[k] >= 0) printf(" f%.2f:%.0fs/hot%.0fC(fires z%d, max-duty z%d)", (double)fl[k], ff[k], (double)fc[k], fzn[k], fhi[k]); else printf(" f%.2f:none", (double)fl[k]); }
            if (trip_abs >= 0.0) { float hot = -1e9f; for (int z = 0; z < s_h_nz; z++) if (s_h_true[z][tend - 1] > hot) hot = s_h_true[z][tend - 1]; printf(" | guard trip t+%.0fs hot %.0fC", trip_abs - inj_abs, (double)hot); }
        }
        printf("\n");
    }
}
static void ftc_fstat(const char *label, const char *cfg, double inj_abs, double trip_abs, int fz) { ftc_fstat1(0, label, cfg, inj_abs, trip_abs, fz); ftc_fstat1(1, label, cfg, inj_abs, trip_abs, fz); }
/* called once per tick from guard_trace (1 s) */
static void ftc_tick(gctx_t *g, double t_s, const float sp[SFE_MAX_ZONES], const float raw[], const float rd[], const float duty[])
{
    ftc_rec(g, t_s, sp, rd, duty);
    if (!s_ftc_run || (!s_ftc_p && !s_ftc_shadow)) return;
    for (int z = 0; z < g->nz && z < NZ; z++) {
        ftc_zone_t *zs = &s_ftc[z];
        zs->s_raw += raw[z], zs->s_rd += rd[z], zs->s_sp += sp[z], zs->s_u += duty[z];
        zs->s_tr += g->st ? g->st->zone[z].sensor_node_c : raw[z];
        if (++zs->n >= 60) ftc_block(g, z, t_s);
    }
}
/* zone gate: a probe commands the rail (duty 1.0 here: the sim's rail is 1.0, duty_rail input 0) */
static void ftc_gate(void *vctx, int z, bool invalid, const float duty_out[SFE_MAX_ZONES], sfe_gate_t *gt)
{
    (void)vctx; (void)invalid; (void)duty_out;
    if (!s_ftc_run || !s_ftc_p || z < 0 || z >= NZ) return;
    const gctx_t *g = (const gctx_t *)vctx;
    if (g && s_ftc[z].probe_until > g->t_now) { gt->override = true, gt->duty = 1.0f; }
}
#endif
