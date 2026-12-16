// sim_autotune_e3t.c -- E3t MEASURE-FIRST study (sim only, no production change). Includes sim_autotune_e3q.c (main renamed) and fires the engine's
// result under VARIANTS (gain / Ti scaling, feedforward off or scaled, PI off, floors) next to ORACLE on chosen presets, with guard-4 / guard-1 trip
// diagnostics and the feedforward-vs-truth split at the hold.
// Env: E3T_PRESETS=a,b,c  E3T_SEEDS=5  E3T_RELAY=1|0 (0 = no-relay tangent-L path)  E3T_MODE=guard|ff|var|series  E3T_SERIES=<seed>
#define E3T_STUDY 1
#include "sim_autotune_e3q.c"

typedef struct { bool have; double t, hold_t; int zone; double sp[3], rd[3], duty[3]; int reason; bool in_hold; } e3t_trip_t;
typedef struct { e3q_ctx_t *c; e3t_trip_t trip; int series; double series_next; double hold_t0; bool hold_seen; double duty_sum[3]; long duty_n; double rd_sum[3]; double ff_dev_sum[3]; } e3t_tr_t;
static e3t_tr_t s_tr;

static void e3t_trace(void *vctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES], const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    e3q_ctx_t *c = (e3q_ctx_t *)vctx;
    const int before = c->trips;
    e3q_trace(vctx, t_s, sp, rd, duty, relay);
    if (c->in_hold && !s_tr.hold_seen) { s_tr.hold_seen = true; s_tr.hold_t0 = t_s; }
    if (c->in_hold && (t_s - s_tr.hold_t0) >= 0.5 * c->hold_len) {   /* second half of the hold: mean duty */
        for (int i = 0; i < c->nz; i++) { s_tr.duty_sum[i] += duty[i]; s_tr.rd_sum[i] += (double)rd[i] - (double)sp[i]; }
        s_tr.duty_n++;
    }
    if (c->trips > 0 && before == 0 && !s_tr.trip.have) {
        e3t_trip_t *t = &s_tr.trip;
        t->have = true, t->t = t_s, t->hold_t = s_tr.hold_seen ? t_s - s_tr.hold_t0 : -1.0, t->in_hold = c->in_hold, t->reason = c->first_reason;
        double wm = -1; t->zone = 0;
        for (int i = 0; i < c->nz; i++) { t->sp[i] = sp[i], t->rd[i] = rd[i], t->duty[i] = duty[i]; if (fabs((double)sp[i] - rd[i]) > wm) { wm = fabs((double)sp[i] - rd[i]); t->zone = i; } }
    }
    if (s_tr.series > 0 && t_s >= s_tr.series_next) {
        s_tr.series_next = t_s + (double)s_tr.series;
        printf("    S t=%6.0f", (double)t_s);
        for (int i = 0; i < c->nz; i++) printf(" | sp %7.1f rd %7.1f d %.3f A%d e%.0f i%.0f", (double)sp[i], (double)rd[i], (double)duty[i], (int)c->gs[i].at_setpoint_window_active, (double)c->gs[i].at_setpoint_elapsed_s, (double)c->gs[i].idle_elapsed_s);
        printf("\n");
    }
}

typedef struct { e3q_fire_t f; e3t_trip_t trip; double duty_mean[3], off_mean[3]; } e3t_res_t;
static bool e3t_fire(const sim_kiln_cfg_t *plant, const sfe_zone_t z[SFE_MAX_ZONES], double peak, unsigned seed, int series_s, e3t_res_t *r)
{
    static e3q_ctx_t c;
    sfe_cfg_t cfg;
    sfe_cfg_default(&cfg);
    cfg.plant = *plant;
    cfg.ramp_assist = true;
    cfg.dwell_lock = true;
    cfg.plant.supply_walk_amp = 0.02f;
    cfg.plant.supply_walk_seed = seed * 77u;
    cfg.plant.sensor_noise_c = 0.3f;
    const int nz = cfg.plant.zone_count;
    for (int i = 0; i < nz; i++) cfg.zone[i] = z[i];
    sfe_profile_standard(&cfg, (float)peak);
    cfg.seg[1].hold_s = E3Q_HOLD_S;
    e3q_ctx_init(&c, nz, cfg.zone, (double)SIM_KILN_BIG_MAX_TEMP_C, (double)(float)peak);
    c.hold_len = (double)E3Q_HOLD_S;
    c.lock_band_c = cfg.ramp_lock_band_c;
    memset(&s_tr, 0, sizeof(s_tr));
    s_tr.series = series_s;
    cfg.trace = e3t_trace, cfg.trace_ctx = &c;
    sfe_result_t sr;
    memset(r, 0, sizeof(*r));
    if (!sfe_run(&cfg, &sr)) return false;
    e3q_fire_t *m = &r->f;
    m->ran = true;
    m->hold_len = c.hold_len;
    m->over = c.over > -1e8 ? c.over : 0.0;
    m->reached = true;
    for (int i = 0; i < nz; i++) m->reached = m->reached && c.reach[i];
    double mx = -1e9, mn = 1e9;
    for (int i = 0; i < nz; i++) {
        const double mean = c.mn ? c.msum[i] / (double)c.mn : 0.0;
        r->off_mean[i] = mean;
        if (mean < -m->under) m->under = -mean;
        if (mean > mx) mx = mean;
        if (mean < mn) mn = mean;
        r->duty_mean[i] = s_tr.duty_n ? s_tr.duty_sum[i] / (double)s_tr.duty_n : 0.0;
    }
    m->spread = mx - mn;
    m->settle_s = c.last_bad_t + 1.0;
    memcpy(m->off_at, c.off_at, sizeof(m->off_at));
    m->trips = c.trips, m->first_reason = c.first_reason;
    r->trip = s_tr.trip;
    return true;
}

/* ---- variants ------------------------------------------------------------------------------------------------------ */
typedef struct { const char *name; float kp_mul, ti_mul, ff_k_mul; bool ff_off, pi_off; float kp_floor; int from_orc; float l_mul, ti_l, g_floor; bool boot; float ti_tau; } e3t_var_t;   /* l_mul: no-relay recompute with L = max(90, l_mul x tangent); ti_l: Ti = ti_l x L (0 = 13); g_floor: Kp >= g_floor/K; boot: the engine's bootstrap PI (refuse + keep existing) */
static const az_result_t *s_cur_res;   /* from_orc: 1 = FF params from the oracle, 2 = PI gains from the oracle (keeps range), 3 = both but M1 pid_range */   /* kp_floor: min Kp as a fraction of the oracle kp */
static void e3t_apply(const e3t_var_t *v, sfe_zone_t z[SFE_MAX_ZONES], int nz, const e3q_orc_t *orc)
{
    for (int i = 0; i < nz; i++) {
        if ((v->from_orc & 1) || (v->from_orc & 4)) { z[i].ff_enabled = true, z[i].ff_k_dc = (float)orc->ff_k[i]; if (v->from_orc & 1) { z[i].ff_tau_s = (float)orc->ff_tau[i]; z[i].ff_dead_time_s = (float)orc->ff_l[i]; } }
        if (v->from_orc & 2) { z[i].pid.kp = (float)orc->kp[i], z[i].pid.ki = (float)(orc->kp[i] / orc->ti[i]); }
        if (v->boot) { sfe_zone_t b; sfe_bootstrap_zone_ex((float)SIM_KILN_BIG_MAX_TEMP_C, SFE_BOOT_DEFAULT, &b); z[i].pid = b.pid; z[i].ff_enabled = false; continue; }
        if (v->l_mul > 0.0f && s_cur_res) {
            const az_result_t *r = &s_cur_res[i];
            double L = (double)r->l_s * (double)v->l_mul;
            if (L < 90.0) L = 90.0;
            const double tau = (double)r->tau_s, K = (double)r->k, tc = L > 0.053 * tau ? L : 0.053 * tau;
            z[i].pid.kp = (float)(tau / (K * (tc + L)));
            { double ti = (v->ti_l > 0.0f ? v->ti_l : 13.0f) * L; if (v->ti_tau > 0.0f && ti < (double)v->ti_tau * tau) ti = (double)v->ti_tau * tau; z[i].pid.ki = z[i].pid.kp / (float)ti; }
        }
        if (v->g_floor > 0.0f && z[i].ff_k_dc > 0.0f && z[i].pid.kp * z[i].ff_k_dc < v->g_floor) { const float ti0 = z[i].pid.ki > 0 ? z[i].pid.kp / z[i].pid.ki : 1e9f; z[i].pid.kp = v->g_floor / z[i].ff_k_dc; z[i].pid.ki = z[i].pid.kp / ti0; }
        float kp = z[i].pid.kp, ti = z[i].pid.ki > 0.0f ? z[i].pid.kp / z[i].pid.ki : 1e9f;
        kp *= v->kp_mul, ti *= v->ti_mul;
        if (v->kp_floor > 0.0f && kp < v->kp_floor * (float)orc->kp[i]) kp = v->kp_floor * (float)orc->kp[i];
        z[i].pid.kp = kp, z[i].pid.ki = kp / ti;
        if (v->pi_off) z[i].pid.kp = 0.0f, z[i].pid.ki = 0.0f;
        if (v->ff_off) z[i].ff_enabled = false;
        if (v->ff_k_mul != 1.0f) z[i].ff_k_dc *= v->ff_k_mul;
    }
}

static int s_nseeds = 5;
static const char *e3t_csv(const char *list, int idx, char *buf, size_t n)
{
    const char *p = list;
    for (int k = 0; k < idx; k++) { p = strchr(p, ','); if (!p) return NULL; p++; }
    const char *e = strchr(p, ',');
    size_t l = e ? (size_t)(e - p) : strlen(p);
    if (l >= n) l = n - 1;
    memcpy(buf, p, l); buf[l] = 0;
    return buf;
}

typedef struct { int n, g[8]; double over, under, off60, off60max, settle; int reach; } e3t_agg_t;
static void agg_add(e3t_agg_t *a, const e3t_res_t *r, int nz)
{
    a->n++;
    if (r->f.trips > 0) a->g[r->f.first_reason < 8 ? r->f.first_reason : 7]++;
    a->over += r->f.over, a->under += r->f.under;
    double w = 0; for (int z = 0; z < nz; z++) if (fabs(r->f.off_at[5][z]) > fabs(w)) w = r->f.off_at[5][z];
    a->off60 += w; if (fabs(w) > fabs(a->off60max)) a->off60max = w;
    a->settle += r->f.settle_s;
    a->reach += r->f.reached ? 1 : 0;
}
static void agg_print(const char *name, const char *label, const e3t_agg_t *a)
{
    const double n = a->n ? a->n : 1;
    printf("  %-22s %-26s n=%d over %5.2f under %5.2f off60 mean %+6.2f worst %+6.2f settle %5.0f s reach %d/%d trips g1 %d g2 %d g3 %d g4 %d g6 %d\n", name, label, a->n, a->over / n, a->under / n, a->off60 / n, a->off60max,
           a->settle / n, a->reach, a->n, a->g[THERMAL_GUARD_TRIP_HEATING_FAILED], a->g[THERMAL_GUARD_TRIP_WRONG_DIRECTION], a->g[THERMAL_GUARD_TRIP_RUNAWAY], a->g[THERMAL_GUARD_TRIP_DRIFT], a->g[THERMAL_GUARD_TRIP_MIN_TEMP]);
}

int main(void)
{
    const char *e;
    const char *presets = (e = getenv("E3T_PRESETS")) ? e : "small_tau15";
    s_nseeds = (e = getenv("E3T_SEEDS")) ? atoi(e) : 5;
    const bool relay = !((e = getenv("E3T_RELAY")) != NULL && !strcmp(e, "0"));
    const char *mode = (e = getenv("E3T_MODE")) ? e : "var";
    const int series = (e = getenv("E3T_SERIES")) ? atoi(e) : 0;
    s_m1_relay = relay;
    static const e3t_var_t vars[] = {
        {"M1 as built", 1, 1, 1, false, false, 0, 0, 0, 0, 0, false},
        {"Kp x0.5", 0.5f, 1, 1, false, false, 0},
        {"Kp x2", 2, 1, 1, false, false, 0},
        {"Kp x1.25", 1.25f, 1, 1, false, false, 0},
        {"Kp x1.5", 1.5f, 1, 1, false, false, 0},
        {"Ti x0.75", 1, 0.75f, 1, false, false, 0},
        {"Kp x1.25 Ti x0.75", 1.25f, 0.75f, 1, false, false, 0},
        {"Kp x1.5 Ti x0.75", 1.5f, 0.75f, 1, false, false, 0},
        {"Kp x1.5 Ti x0.5", 1.5f, 0.5f, 1, false, false, 0},
        {"Kp x4", 4, 1, 1, false, false, 0},
        {"Ti x0.5", 1, 0.5f, 1, false, false, 0},
        {"Ti x0.25", 1, 0.25f, 1, false, false, 0},
        {"Kp x2 Ti x0.5", 2, 0.5f, 1, false, false, 0},
        {"Kp floor 0.5 oracle", 1, 1, 1, false, false, 0.5f},
        {"Kp floor 0.8 oracle", 1, 1, 1, false, false, 0.8f},
        {"FF off", 1, 1, 1, true, false, 0},
        {"L x0.5 (Ti 13L)", 1, 1, 1, false, false, 0, 0, 0.5f, 0, 0, false},
        {"L x0.35 (Ti 13L)", 1, 1, 1, false, false, 0, 0, 0.35f, 0, 0, false},
        {"L x0.5 Ti 6L", 1, 1, 1, false, false, 0, 0, 0.5f, 6, 0, false},
        {"L x0.35 Ti 6L", 1, 1, 1, false, false, 0, 0, 0.35f, 6, 0, false},
        {"L x0.35 Ti 8L", 1, 1, 1, false, false, 0, 0, 0.35f, 8, 0, false},
        {"L x0.25 Ti 8L", 1, 1, 1, false, false, 0, 0, 0.25f, 8, 0, false},
        {"L x0.5 Ti 8L", 1, 1, 1, false, false, 0, 0, 0.5f, 8, 0, false},
        {"L x0.25 Ti max(8L,0.3tau)", 1, 1, 1, false, false, 0, 0, 0.25f, 8, 0, false, 0.3f},
        {"L x0.25 Ti max(8L,0.2tau)", 1, 1, 1, false, false, 0, 0, 0.25f, 8, 0, false, 0.2f},
        {"L x0.25 Ti max(8L,0.15tau)", 1, 1, 1, false, false, 0, 0, 0.25f, 8, 0, false, 0.15f},
        {"L x0.35 Ti max(8L,0.3tau)", 1, 1, 1, false, false, 0, 0, 0.35f, 8, 0, false, 0.3f},
        {"L x0.35 Ti max(8L,0.2tau)", 1, 1, 1, false, false, 0, 0, 0.35f, 8, 0, false, 0.2f},
        {"L x0.5 Ti max(8L,0.3tau)", 1, 1, 1, false, false, 0, 0, 0.5f, 8, 0, false, 0.3f},
        {"L x1 Ti 6L", 1, 1, 1, false, false, 0, 0, 1.0f, 6, 0, false},
        {"L x1 Ti 4L", 1, 1, 1, false, false, 0, 0, 1.0f, 4, 0, false},
        {"loop gain floor 1.5", 1, 1, 1, false, false, 0, 0, 0, 0, 1.5f, false},
        {"loop gain floor 3", 1, 1, 1, false, false, 0, 0, 0, 0, 3.0f, false},
        {"gain floor 3 + Ti 6L", 1, 1, 1, false, false, 0, 0, 1.0f, 6, 3.0f, false},
        {"bootstrap PI (refuse, keep)", 1, 1, 1, false, false, 0, 0, 0, 0, 0, true},
        {"oracle FF + M1 PI", 1, 1, 1, false, false, 0, 1},
        {"M1 FF + oracle PI", 1, 1, 1, false, false, 0, 2},
        {"oracle FF K only", 1, 1, 1, false, false, 0, 4},
        {"PI off (FF only)", 1, 1, 1, false, true, 0},
        {"FF K x0.9", 1, 1, 0.9f, false, false, 0},
        {"FF K x1.1", 1, 1, 1.1f, false, false, 0},
    };
    const int nv = (int)(sizeof(vars) / sizeof(vars[0]));
    printf("E3T relay=%d seeds=%d mode=%s\n", (int)relay, s_nseeds, mode);
    char pn[64];
    for (int pi = 0; e3t_csv(presets, pi, pn, sizeof(pn)); pi++) {
        e3t_agg_t A[64], AO;
        memset(A, 0, sizeof(A)); memset(&AO, 0, sizeof(AO));
        sim_kiln_cfg_t plant;
        int nz = 0, nf = 0;
        for (int sd = 1; sd <= s_nseeds; sd++) {
            m1_out_t o;
            s_e3q_seed = (unsigned)sd;
            m1_run(pn, NULL, 16 * 3600 + 600, &o);
            s_e3q_seed = 0;
            if (o.state != AUTOTUNE_ENGINE_DONE || !(o.flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) || !isfinite(o.t_test_c) || !e3q_plant(pn, &plant)) { printf("  %s seed %d: no usable result (state %d)\n", pn, sd, (int)o.state); continue; }
            nz = s_nz;
            bool ok = true;
            for (int z = 0; z < nz; z++) ok = ok && isfinite(o.res[z].kp) && isfinite(o.res[z].ti_s) && o.res[z].ti_s > 0.0f;
            e3q_orc_t orc;
            if (!ok || !e3q_oracle(&plant, (double)o.t_test_c, &orc)) { printf("  %s seed %d: no gains / oracle\n", pn, sd); continue; }
            nf++;
            const double amb = plant.zone[0].plant.ambient_c, dT = (double)o.t_test_c - amb;
            sfe_zone_t zm[SFE_MAX_ZONES], zo[SFE_MAX_ZONES];
            e3q_zones_from_result(&o, nz, zm);
            s_cur_res = o.res;
            e3q_zones_from_oracle(&orc, zo);
            if (!strcmp(mode, "ff") || sd == 1) {
                for (int z = 0; z < nz; z++) {
                    const az_result_t *r = &o.res[z];
                    printf("  %s seed %d zone %d kind %u: Kp %.4f (oracle %.4f) Ti %.0f (oracle %.0f) | ff_k %.1f (true dT/u_hold %.1f, ratio %.3f) ff_tau %.0f (true %.0f) ff_l %.0f (true %.0f) | K %.1f k' %.4f tau %.0f L %.0f u_hold true %.3f\n",
                           pn, sd, z, (unsigned)r->kind, (double)r->kp, orc.kp[z], (double)r->ti_s, orc.ti[z], (double)r->ff_k, orc.ff_k[z], (double)r->ff_k / orc.ff_k[z], (double)r->ff_tau_s, orc.ff_tau[z],
                           (double)r->ff_l_s, orc.ff_l[z], (double)r->k, (double)r->kprime, (double)r->tau_s, (double)r->l_s, orc.uh[z]);
                }
            }
            e3t_res_t ro;
            e3t_fire(&plant, zo, (double)o.t_test_c, (unsigned)sd, (getenv("E3T_SERIES_ORC") && series == sd) ? 120 : 0, &ro); if (getenv("E3T_SERIES_ORC")) printf("    ^^ ORACLE series above\n");
            agg_add(&AO, &ro, nz);
            for (int v = 0; v < nv; v++) {
                if (!strcmp(mode, "guard") && v > 0) break;
                sfe_zone_t zz[SFE_MAX_ZONES];
                memcpy(zz, zm, sizeof(zz));
                e3t_apply(&vars[v], zz, nz, &orc);
                e3t_res_t r;
                if (!e3t_fire(&plant, zz, (double)o.t_test_c, (unsigned)sd, (v == 0 && series == sd) ? 120 : 0, &r)) continue;
                agg_add(&A[v], &r, nz);
                if (v == 0 && (!strcmp(mode, "guard") || !strcmp(mode, "ff"))) {
                    printf("    M1 firing %s seed %d: duty hold mean", pn, sd);
                    for (int z = 0; z < nz; z++) printf(" %.3f(true %.3f ff %.3f)", r.duty_mean[z], orc.uh[z], zz[z].ff_enabled ? dT / (double)zz[z].ff_k_dc : -1.0);
                    printf(" | hold offset mean (2nd half)");
                    for (int z = 0; z < nz; z++) printf(" %+.2f", r.off_mean[z]);
                    if (r.trip.have) printf(" | FIRST TRIP %s zone %d at t=%.0f s (hold t=%.0f, in_hold %d) sp %.1f rd %.1f duty %.2f", guard_name(r.trip.reason), r.trip.zone, r.trip.t, r.trip.hold_t, (int)r.trip.in_hold,
                                            r.trip.sp[r.trip.zone], r.trip.rd[r.trip.zone], r.trip.duty[r.trip.zone]);
                    printf("\n");
                    e3t_res_t r2 = ro;
                    printf("    ORACLE firing: duty hold mean");
                    for (int z = 0; z < nz; z++) printf(" %.3f", r2.duty_mean[z]);
                    printf(" | hold offset mean");
                    for (int z = 0; z < nz; z++) printf(" %+.2f", r2.off_mean[z]);
                    printf(" over %.2f settle %.0f\n", r2.f.over, r2.f.settle_s);
                }
            }
        }
        printf("== %s (%d usable seeds)\n", pn, nf);
        agg_print(pn, "ORACLE", &AO);
        for (int v = 0; v < nv; v++) { if (!strcmp(mode, "guard") && v > 0) break; agg_print(pn, vars[v].name, &A[v]); }
    }
    return 0;
}
