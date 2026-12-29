// sim_agewatch (AGEWATCH study driver, docs/sim/AGEWATCH_STUDY.md), derived from sim_adaptcmp -- ADAPTCMP study driver (docs/sim/ADAPTCMP_STUDY.md): does "continuous tuning" (adaptive_tune*.c) make a sequence of firings
// better than the gains and model of the all-zones autotune alone?
//
// One process = one (plant, sequence, arm): N firings back to back on the real executor (sim_realexec.c's rx_fire), in the order production runs them:
//   firing -> the executor task's next iteration finalizes the run record and calls the REAL adaptive_tune_run_end() (profile_executor.c, non-RUNNING branch)
//   -> the learner writes through the REAL zones setters' test stand-ins (g_stub_cfg_persist, test_profile_executor_prestart.c) -> the next firing starts
//   from those stored values (rx_configure_zones re-applies s_zin, which this driver refreshes from the stored stubs after every firing).
// Arm ON: the zones' adaptive_tune_zones[z].enabled flag is set (what an accepted autotune does). Arm OFF: it stays false (the same code path, the learner skips).
// Test code only: no production file is edited.
//
// Environment (all ADC_*; the plant switches are sim_realexec's RX_* ones, set by the caller):
//   ADC_FILE   RXPLANT / RXZ file (an accepted autotune's stored values) ADC_PROFIDX an RXPROF index present in it (only to satisfy the loader, default 14)
//   ADC_SEQ    a b c d e f gp gm h1 h2 i (see the study)        ADC_LEARN 0|1        ADC_N firings (default 8)        ADC_TAG label
#define RX_NO_MAIN 1
#include "sim_realexec.c"

typedef struct {
    const char *cone;
    double hold_min;
    double ctot_x;   /* load: thermal mass factor (0 = unset) */
    double age_x;    /* elements at this fraction of power and CT current (0 = unset) */
    double bias_c;   /* thermocouple of ADC_BIAS_ZONE reads this much high */
    bool drop;       /* a momentary thermocouple drop (open circuit, 30 s at 800 C on zone 0) */
    double stop_s;   /* the operator stops the firing at this simulated second (0 = never) */
    bool ladder;     /* extra best case for the learner: a cone 6 firing at 60 C/h (no ramp lock stretch) with 60 min holds at 500, 800 and 1100 C before the peak hold */
} adc_fire_t;

static void adc_row(rx_row_t *r, const char *cone, double hold_min, bool ladder)
{
    memset(r, 0, sizeof *r);
    const int ci = cone_index(cone);
    const double pk = design_peak(ci, hold_min);
    r->cone = ci, r->xc = -1, r->lpc = 1.0, r->planf = 0.0;
    int n = 0;
    if (ladder) { static const float lv[3] = {500.0f, 800.0f, 1100.0f}; for (int q = 0; q < 3; q++) r->rate[n] = 60.0f, r->target[n] = lv[q], r->hold_s[n] = 3600.0f, n++; }
    if (!strcmp(cone, "04")) r->rate[n] = 60.0f, r->target[n] = 90.0f, r->hold_s[n] = 3600.0f, n++;
    if (!strcmp(cone, "10")) r->rate[n] = 80.0f, r->target[n] = 120.0f, r->hold_s[n] = 3600.0f, n++;
    r->rate[n] = ladder ? 60.0f : (!strcmp(cone, "6") ? 150.0f : (!strcmp(cone, "10") ? 100.0f : 150.0f)), r->target[n] = (float)(pk - 100.0), r->hold_s[n] = 0.0f, n++;
    r->rate[n] = 60.0f, r->target[n] = (float)pk, r->hold_s[n] = (float)(hold_min * 60.0), n++;
    r->n = n;
    snprintf(r->name, sizeof r->name, "cone %s hold %.0f min", cone, hold_min);
}

static void adc_setenv(const char *name, const char *val) { char b[160]; snprintf(b, sizeof b, "%s=%s", name, val ? val : ""); _putenv(b); }


/* ---- AGEWATCH: scenario per firing from env (all AW_*), the plant knobs are sim_realexec's RX_* ---- */
typedef struct { const char *cone; double hold_min, ctot_x, loss, supply_amp, bias_c, lid_frac, lid_at_s, stop_s, tube_s; int weak_zone, bias_zone; bool drop, ladder; unsigned seed; } aw_fire_t;
static double aw_rand(unsigned *s) { *s = *s * 1664525u + 1013904223u; return (double)(*s >> 8) / 16777216.0; }
static unsigned aw_mix(unsigned x) { x ^= x >> 16; x *= 0x85ebca6bu; x ^= x >> 13; x *= 0xc2b2ae35u; x ^= x >> 16; return x; } /* murmur finalizer: neighbouring series and firings get unrelated draws */
static aw_fire_t aw_plan(int k, unsigned series)
{
    aw_fire_t f = {"6", 10.0, 0.0, 0.0, 0.025, 0.0, 0.0, 0.0, 0.0, 0.0, -1, 0, false, false, 0x1234567u + 1000u * (unsigned)k + 7919u * series};
    unsigned rs = series * 2654435761u + (unsigned)k * 40503u + 12345u;
    const char *mix = getenv("AW_MIX");
    if (mix && atoi(mix)) {
        const double u = aw_rand(&rs), v = aw_rand(&rs);
        if (u < 0.3) { f.cone = "04"; f.hold_min = v < 0.5 ? 0.0 : 20.0; } else if (u < 0.8) { f.cone = "6"; f.hold_min = v < 0.34 ? 0.0 : (v < 0.67 ? 10.0 : 30.0); } else { f.cone = "10"; f.hold_min = v < 0.5 ? 0.0 : 10.0; }
        f.ctot_x = 1.0 + 0.35 * aw_rand(&rs);
        f.supply_amp = 0.015 + 0.015 * aw_rand(&rs);
    }
    if (getenv("AW_NO10") && !strcmp(f.cone, "10")) f.cone = "6";
    if (getenv("AW_CONE")) f.cone = getenv("AW_CONE");
    if (getenv("AW_HOLD")) f.hold_min = atof(getenv("AW_HOLD"));
    if (getenv("AW_LADDER_LOAD") && atoi(getenv("AW_LADDER_LOAD"))) { static const double lad[8] = {1.0, 1.35, 1.35, 1.0, 1.2, 1.35, 1.0, 1.35}; f.ctot_x = lad[k % 8]; }
    if (getenv("AW_TUBE")) f.tube_s = atof(getenv("AW_TUBE"));
    const double aend = getenv("AW_AGE_END") ? atof(getenv("AW_AGE_END")) : 0.0; /* loss fraction reached at firing AW_AGE_N-1 (0.3 = 30 percent weaker) */
    const int an = getenv("AW_AGE_N") ? atoi(getenv("AW_AGE_N")) : 8;
    const int renew = getenv("AW_RENEW_AT") ? atoi(getenv("AW_RENEW_AT")) : -1;
    const int az = getenv("AW_AGE_ZONE") ? atoi(getenv("AW_AGE_ZONE")) : -1;
    if (aend > 0.0) {
        const int ast = getenv("AW_AGE_START") ? atoi(getenv("AW_AGE_START")) : -1; /* AW_AGE_START=s: ageing begins after firing s-1; loss reaches AW_AGE_END at firing s+AW_AGE_N-1 (the reference firings stay healthy) */
        int kk = (renew >= 0 && k >= renew) ? 0 : k;
        double l = ast >= 0 ? (k < ast ? 0.0 : aend * (double)(k - ast + 1) / (double)an) : aend * (double)kk / (double)(an > 1 ? an - 1 : 1);
        if (l > aend) l = aend;
        if (renew >= 0 && k >= renew) l = 0.0;
        f.loss = l;
        f.weak_zone = az;
    }
    if (getenv("AW_STEP_K") && k >= atoi(getenv("AW_STEP_K"))) { /* one of several parallel elements in one zone fails: that zone keeps AW_STEP_FRAC of its power and current from firing AW_STEP_K on */
        f.loss = 1.0 - (getenv("AW_STEP_FRAC") ? atof(getenv("AW_STEP_FRAC")) : 0.65); f.weak_zone = getenv("AW_STEP_Z") ? atoi(getenv("AW_STEP_Z")) : 1;
    }
    const char *ev = getenv("AW_EV"); const int evk = getenv("AW_EV_K") ? atoi(getenv("AW_EV_K")) : 1;
    const bool evfrom = getenv("AW_EV_FROM") && atoi(getenv("AW_EV_FROM")); /* the event happens at firing evk only, or from evk on */
    if (ev && (evfrom ? k >= evk : k == evk)) {
        if (!strcmp(ev, "drop")) f.drop = true;
        if (!strcmp(ev, "lid")) f.lid_frac = 0.4, f.lid_at_s = 6.0 * 3600.0;
        if (!strcmp(ev, "leak")) f.lid_frac = getenv("AW_LEAK") ? atof(getenv("AW_LEAK")) : 0.1, f.lid_at_s = 1.0; /* extra heat loss from the start of the firing (worn insulation, a gap): a persistent change that is NOT element ageing */
        if (!strcmp(ev, "stop")) f.stop_s = 5.0 * 3600.0;
        if (!strcmp(ev, "bias")) f.bias_c = 5.0, f.bias_zone = getenv("AW_BIAS_ZONE") ? atoi(getenv("AW_BIAS_ZONE")) : 0;
    }
    return f;
}

int main(void)
{
    const char *file = getenv("AW_FILE");
    if (!file) { printf("sim_agewatch (docs/sim/AGEWATCH_STUDY.md), study driver, nothing to check without AW_*. usage: AW_FILE=<RXPLANT/RXZ file> [AW_N=8] [AW_TAG=x] [AW_SERIES=n] [AW_MIX=1] [AW_AGE_END=0.3 AW_AGE_N=8 AW_AGE_ZONE=-1 AW_RENEW_AT=k] [AW_EV=drop|lid|stop|bias AW_EV_K=1] [AW_KMULT=f] [AW_TRACE=<dir>] [AW_ADJ=0|1]\n"); return 0; }
    const int nf = getenv("AW_N") ? atoi(getenv("AW_N")) : 8;
    const char *tag = getenv("AW_TAG") ? getenv("AW_TAG") : "x";
    const unsigned series = getenv("AW_SERIES") ? (unsigned)atoi(getenv("AW_SERIES")) : 0u;
    const char *tdir = getenv("AW_TRACE");
    rx_apply_onezone_env();
    rx_row_t dummy;
    if (!rx_load_file(file, getenv("AW_PROFIDX") ? atoi(getenv("AW_PROFIDX")) : 14, &dummy)) { printf("cannot load %s\n", file); return 2; }
    const int nz = s_rx_nz;
    for (int z = 0; z < nz; z++) if (!s_zin[z].have) { printf("zone %d missing in %s\n", z, file); return 2; }
    s_kp = s_zin[0].kp;
    float kmult = getenv("AW_KMULT") ? (float)atof(getenv("AW_KMULT")) : 1.0f;
    if (kmult != 1.0f) for (int z = 0; z < nz; z++) { s_zin[z].k *= kmult; s_zin[z].kp /= kmult; s_zin[z].ki /= kmult; s_zin[z].kd /= kmult; }
    g_stub_cfg_persist = true;
    adaptive_tune_ensure_lock();
    memset(adaptive_tune_zones, 0, sizeof adaptive_tune_zones);
    for (int z = 0; z < nz; z++) g_stub_base_k_dc[z] = s_zin[z].k;
    const char *adj_cli = getenv("AW_ADJ_CLI"), *adj_state = getenv("AW_ADJ_STATE"); /* AW_ADJ=1: the slow adjustment prototype (python) runs between firings and scales the stored model and gains */
    const int adj_mode = getenv("AW_ADJ") ? atoi(getenv("AW_ADJ")) : 0; /* 1: the python estimator; 2: ORACLE, the true power of the firing just flown (an upper bound on what any measurement could give) */
    const bool adj = adj_mode == 1 && adj_cli && adj_state && tdir;
    rx_zin_t base_zin[NZ];
    for (int z = 0; z < nz; z++) base_zin[z] = s_zin[z];
    if (adj) remove(adj_state);
    printf("AWHEAD tag %s series %u nz %d kmult %.2f adj %d\n", tag, series, nz, (double)kmult, adj_mode);
    for (int k = 0; k < nf; k++) {
        if (getenv("AW_KMULT_AT") && k == atoi(getenv("AW_KMULT_AT"))) { /* a new autotune is accepted before this firing: the stored model and gains change by AW_KMULT_B (the plant does not) */
            const float km = getenv("AW_KMULT_B") ? (float)atof(getenv("AW_KMULT_B")) : 1.3f;
            for (int z = 0; z < nz; z++) { s_zin[z].k *= km; s_zin[z].kp /= km; s_zin[z].ki /= km; s_zin[z].kd /= km; }
            printf("AWEVENT autotune_accepted before firing %d model x%.2f\n", k, (double)km);
        }
        const aw_fire_t f = aw_plan(k, series);
        rx_row_t row;
        adc_row(&row, f.cone, f.hold_min, false);
        char b[260];
        snprintf(b, sizeof b, "%u", f.seed); adc_setenv("RX_SEED", b);
        snprintf(b, sizeof b, "%.4f", f.supply_amp); adc_setenv("RX_SUPPLY_AMP", b); snprintf(b, sizeof b, "%u", series * 100u + (unsigned)k + 1u); adc_setenv("RX_SUPPLY_SEED", b);
        adc_setenv("RX_QUIET", "1"); adc_setenv("RX_RUNEND_TICKS", "3");
        if (f.ctot_x > 0.0) snprintf(b, sizeof b, "%.3f", f.ctot_x), adc_setenv("RX_CTOT_X", b); else adc_setenv("RX_CTOT_X", NULL);
        adc_setenv("RX_AGE_X", NULL); adc_setenv("RX_WEAK_FRAC", NULL); adc_setenv("RX_WEAK_ZONE", NULL);
        if (f.loss > 0.0) {
            snprintf(b, sizeof b, "%.4f", 1.0 - f.loss);
            if (f.weak_zone < 0) adc_setenv("RX_AGE_X", b); else { adc_setenv("RX_WEAK_FRAC", b); snprintf(b, sizeof b, "%d", f.weak_zone); adc_setenv("RX_WEAK_ZONE", b); }
        }
        if (f.bias_c != 0.0) snprintf(b, sizeof b, "%d,%.2f", f.bias_zone, f.bias_c), adc_setenv("RX_TC_BIAS", b); else adc_setenv("RX_TC_BIAS", NULL);
        if (f.stop_s > 0.0) snprintf(b, sizeof b, "%.0f", f.stop_s), adc_setenv("RX_STOP_AT_S", b); else adc_setenv("RX_STOP_AT_S", NULL);
        if (f.lid_frac > 0.0) { snprintf(b, sizeof b, "%.0f", f.lid_at_s); adc_setenv("RX_LID_AT_S", b); snprintf(b, sizeof b, "%.2f", f.lid_frac); adc_setenv("RX_LID_FRAC", b); } else { adc_setenv("RX_LID_AT_S", NULL); adc_setenv("RX_LID_FRAC", NULL); }
        if (f.tube_s > 0.0) snprintf(b, sizeof b, "%.0f", f.tube_s), adc_setenv("RX_SENSOR_TAU", b);
        if (tdir) { snprintf(b, sizeof b, "%s/%s_s%u_f%d.csv", tdir, tag, series, k); adc_setenv("RX_TRACE2", b); }
        if (getenv("AW_MAINS") && atoi(getenv("AW_MAINS")) && tdir) { /* AGEWATCH 1c: mains and sensor model (sim_realexec.c rx_mn_*), the constants of a series are drawn from the series number, the firing's mean voltage from the firing */
            unsigned rs2 = aw_mix(series * 2246822519u + 97u); (void)aw_rand(&rs2); (void)aw_rand(&rs2);
            double gn[3];
            for (int z = 0; z < 3; z++) gn[z] = getenv("AW_GAIN") && atoi(getenv("AW_GAIN")) ? 0.90 + 0.20 * aw_rand(&rs2) : 1.0;
            unsigned rf = aw_mix(series * 3266489917u + (unsigned)k * 668265263u + 5u); (void)aw_rand(&rf); (void)aw_rand(&rf);
            const double base = (getenv("AW_MAINS_FIXED") ? atof(getenv("AW_MAINS_FIXED")) : 0.965 + 0.05 * aw_rand(&rf)); /* firing mean 0.965 .. 1.015; drift and sag move it within -5 / +3 percent */
            if (getenv("AW_GAIN_SET")) sscanf(getenv("AW_GAIN_SET"), "%lf,%lf,%lf", &gn[0], &gn[1], &gn[2]); /* explicit gains (self-check) */
            unsigned mask = getenv("AW_CT_MASK") ? (unsigned)atoi(getenv("AW_CT_MASK")) : 7u;
            if (getenv("AW_CTEV_K")) { /* sensor events from firing AW_CTEV_K on: mask_b, gain swap of zones 0 and 1, relay rewired to another element (zone AW_CTEV_Z current x AW_CTEV_R) */
                const int ek = atoi(getenv("AW_CTEV_K")); const char *kd = getenv("AW_CTEV") ? getenv("AW_CTEV") : "";
                if (k >= ek) {
                    if (!strcmp(kd, "added") || !strcmp(kd, "removed")) mask = (unsigned)atoi(getenv("AW_CT_MASK_B"));
                    if (!strcmp(kd, "swap")) { const double g0 = gn[0]; gn[0] = gn[1]; gn[1] = g0; }
                    if (!strcmp(kd, "rewire")) gn[getenv("AW_CTEV_Z") ? atoi(getenv("AW_CTEV_Z")) : 1] *= getenv("AW_CTEV_R") ? atof(getenv("AW_CTEV_R")) : 0.7;
                }
            }
            snprintf(b, sizeof b, "%u", series * 1000u + (unsigned)k + 1u); adc_setenv("RX_MAINS_SEED", b);
            snprintf(b, sizeof b, "%.4f", base); adc_setenv("RX_MAINS_BASE", b);
            snprintf(b, sizeof b, "%.4f,%.4f,%.4f", gn[0], gn[1], gn[2]); adc_setenv("RX_CT_GAIN", b);
            snprintf(b, sizeof b, "%u", mask); adc_setenv("RX_CT_MASK", b);
            if (getenv("AW_CT_SD")) adc_setenv("RX_CT_SD", getenv("AW_CT_SD"));
            snprintf(b, sizeof b, "%s/%s_s%u_f%d_ct.csv", tdir, tag, series, k); adc_setenv("RX_CTLOG", b);
            snprintf(b, sizeof b, "%.4f", 1.0e-6); adc_setenv("RX_SUPPLY_AMP", b);
        }
        s_flt_dur_s = f.drop ? 30.0 : 1.0e12;
        s_ntrip = 0, s_refused = false;
        const float k_before[NZ] = {s_zin[0].k, nz > 1 ? s_zin[1].k : 0.0f, nz > 2 ? s_zin[2].k : 0.0f};
        rx_out_t o;
        const bool started = rx_fire(&row, f.drop ? RXF_TC_OPEN : RXF_NONE, 0, 800.0f, &o);
        if (!started) { printf("AWFIRE tag %s series %u k %d REFUSED %s\n", tag, series, k, s_refuse_text); fflush(stdout); continue; }
        printf("AWFIRE tag %s series %u k %d prof \"%s\" ctotx %.3f supply %.3f loss %.3f lossz %d ev_bias %.1f ev_drop %d ev_lid %.2f ev_stop %.0f hours %.3f finished %d faulted %d trips %d cone", tag, series, k, row.name, f.ctot_x, f.supply_amp, f.loss, f.weak_zone, f.bias_c, (int)f.drop, f.lid_frac, f.stop_s, o.t_hold_end_s > 0.0 ? o.t_hold_end_s / 3600.0 : o.t_end_s / 3600.0, (int)o.finished, (int)o.faulted, s_ntrip);
        for (int z = 0; z < nz; z++) printf(" %+.3f", o.off_end[z]);
        printf(" K_before");
        for (int z = 0; z < nz; z++) printf(" %.1f", (double)k_before[z]);
        printf(" applied");
        for (int z = 0; z < nz; z++) printf(" %.3f", (double)(base_zin[z].k > 0.0f ? s_zin[z].k / base_zin[z].k : 0.0f));
        printf("\n");
        fflush(stdout);
        profile_executor_halt();
        if (adj_mode == 2) { /* oracle: the exact element power of the firing just flown becomes the stored scale for the next one */
            for (int z = 0; z < nz; z++) {
                const double sc = 1.0 - ((f.weak_zone < 0 || f.weak_zone == z) ? f.loss : 0.0);
                s_zin[z].k = base_zin[z].k * (float)sc; s_zin[z].kp = base_zin[z].kp / (float)sc; s_zin[z].ki = base_zin[z].ki / (float)sc; s_zin[z].kd = base_zin[z].kd / (float)sc;
                s_zin[z].alpha = base_zin[z].alpha / (float)sc; s_zin[z].beta = base_zin[z].beta / (float)sc;
            }
        }
        if (adj) { /* between firings: the prototype looks at this firing's trace and decides the scales (absolute, against the autotune values) */
            snprintf(b, sizeof b, "python -I \"%s\" \"%s\" \"%s/%s_s%u_f%d.csv\" %d %d %d", adj_cli, adj_state, tdir, tag, series, k, nz, (int)(o.faulted || s_ntrip > 0), (int)(!o.finished || f.stop_s > 0.0));
            FILE *pp = _popen(b, "r");
            char ln[256];
            if (pp) {
                while (fgets(ln, sizeof ln, pp)) {
                    float sc[NZ] = {1, 1, 1};
                    if (sscanf(ln, "ADJ %f %f %f", &sc[0], &sc[1], &sc[2]) >= 1) {
                        for (int z = 0; z < nz; z++) {
                            s_zin[z].k = base_zin[z].k * sc[z]; s_zin[z].kp = base_zin[z].kp / sc[z]; s_zin[z].ki = base_zin[z].ki / sc[z]; s_zin[z].kd = base_zin[z].kd / sc[z];
                            s_zin[z].alpha = base_zin[z].alpha / sc[z]; s_zin[z].beta = base_zin[z].beta / sc[z];
                        }
                        printf("AWADJ tag %s series %u k %d scales %.3f %.3f %.3f\n", tag, series, k, (double)sc[0], (double)sc[1], (double)sc[2]);
                    } else printf("AWADJ_MSG %s", ln);
                }
                _pclose(pp);
            }
        }
    }
    return 0;
}
