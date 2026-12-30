// sim_adaptcmp -- ADAPTCMP study driver (docs/sim/ADAPTCMP_STUDY.md): does "continuous tuning" (adaptive_tune*.c) make a sequence of firings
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

/* The learner's own measurement, without the adjusting: the fit of the zone's ring of settled-dwell observations, carried to the model's fit temperature through the
 * loss model exactly as adaptive_tune_plan_zone_locked() does (adaptive_tune_model.c, "C3"), before the blend, the caps and the write. Used to ask what a
 * measure-only warning (fit against the autotune baseline) would have said. */
static bool adc_k_fit(uint8_t zi, float *out_k, uint32_t *out_n)
{
    adaptive_tune_zone_t *z = &adaptive_tune_zones[zi];
    *out_n = z->ring_count;
    if (z->ring_count < 1) return false;
    float duty[ADAPTIVE_TUNE_RING_CAPACITY], rise[ADAPTIVE_TUNE_RING_CAPACITY];
    for (uint32_t i = 0; i < z->ring_count; i++) {
        const uint32_t idx = (z->ring_head + i) % ADAPTIVE_TUNE_RING_CAPACITY;
        duty[i] = z->ring[idx].duty, rise[i] = z->ring[idx].rise_c;
    }
    uint8_t ls = ZONE_LOSS_SOURCE_NONE;
    float la = 0.0f, lb = 0.0f, lta = 0.0f, ltl = 0.0f, lth = 0.0f, t_ref = 0.0f, t_ref_amb = 0.0f, s_ref = 0.0f;
    if (zones_config_get_loss_model(zi, &ls, &la, &lb, &lta, &ltl, &lth) && ls != ZONE_LOSS_SOURCE_NONE && zones_config_get_model_fit_context(zi, &t_ref, &t_ref_amb) &&
        zone_loss_fit_temp_ok(ls, lta, lth, t_ref) && zone_loss_k_at(ls, la, lb, lta, lth, t_ref, &s_ref)) {
        const float t_cap = zone_loss_eval_cap(lth, zones_config_peek_slot_max_temp_c(zi));
        for (uint32_t i = 0; i < z->ring_count; i++) {
            float s_i = 0.0f;
            if (zone_loss_k_at(ls, la, lb, lta, t_cap, lta + rise[i], &s_i)) rise[i] *= s_ref / s_i;
        }
    }
    float k = 0.0f;
    if (!adaptive_tune_fit_gain(duty, rise, z->ring_count, &k) || !(k > 0.0f)) return false;
    *out_k = k;
    return true;
}

static adc_fire_t adc_plan(const char *seq, int k)
{
    adc_fire_t f = {"6", 10.0, 0.0, 0.0, 0.0, false, 0.0, false};
    if (!strcmp(seq, "b") || !strncmp(seq, "h1", 2) || !strcmp(seq, "h2b")) { f.cone = (k % 2 == 0) ? "04" : "6"; f.hold_min = (k % 2 == 0) ? 20.0 : 10.0; }
    if (!strcmp(seq, "c")) f.cone = "10";
    if (seq[0] == 'q') f.ladder = true; /* "q": K as autotuned; "qp": K +30 percent; "qf": aging as in f; "qm": K -30 percent */
    if (!strcmp(seq, "p")) { f.cone = "04"; f.hold_min = 60.0; } /* mechanism proof: a 1 h soak at 90 C and a 1 h hold at the peak, so the learner gets settled dwells */
    if (!strcmp(seq, "d")) { f.cone = (k % 2 == 0) ? "04" : "6"; f.hold_min = 0.0; }
    if (!strcmp(seq, "e")) { static const double lad[8] = {1.0, 1.35, 1.35, 1.0, 1.2, 1.35, 1.0, 1.35}; f.ctot_x = lad[k % 8]; }
    if (!strcmp(seq, "f") || !strcmp(seq, "qf")) f.age_x = k == 0 ? 0.0 : 1.0 - 0.30 * (double)k / 7.0;
    if (!strncmp(seq, "h1", 2)) f.bias_c = 5.0;
    if (!strcmp(seq, "h2") && k == 3) f.drop = true;
    if (!strcmp(seq, "i") && k == 3) f.stop_s = 18000.0;
    return f;
}

static void adc_setenv(const char *name, const char *val) { char b[160]; snprintf(b, sizeof b, "%s=%s", name, val ? val : ""); _putenv(b); }

int main(void)
{
    const char *file = getenv("ADC_FILE"), *seq = getenv("ADC_SEQ");
    if (!file || !seq) { printf("sim_adaptcmp (docs/sim/ADAPTCMP_STUDY.md), study driver, nothing to check without ADC_*. usage: ADC_FILE=<RXPLANT/RXZ file> ADC_SEQ=<a b c d e f gp gm h1 h2 i> [ADC_LEARN=0|1] [ADC_N=8] [ADC_TAG=x] [ADC_KMULT=<f>] [ADC_BIAS_ZONE=<z>] sim_adaptcmp\n"); return 0; }
    const bool learn = getenv("ADC_LEARN") && atoi(getenv("ADC_LEARN")) != 0;
    const int nf = getenv("ADC_N") ? atoi(getenv("ADC_N")) : 8;
    const char *tag = getenv("ADC_TAG") ? getenv("ADC_TAG") : "x";
    const int bias_zone = getenv("ADC_BIAS_ZONE") ? atoi(getenv("ADC_BIAS_ZONE")) : 0;
    rx_apply_onezone_env();
    rx_row_t dummy;
    if (!rx_load_file(file, getenv("ADC_PROFIDX") ? atoi(getenv("ADC_PROFIDX")) : 14, &dummy)) { printf("cannot load %s\n", file); return 2; }
    const int nz = s_rx_nz;
    for (int z = 0; z < nz; z++) if (!s_zin[z].have) { printf("zone %d missing in %s\n", z, file); return 2; }
    s_kp = s_zin[0].kp;
    float kmult = 1.0f;
    if (!strcmp(seq, "gp")) kmult = 1.3f;
    if (!strcmp(seq, "gm")) kmult = 0.7f;
    if (!strcmp(seq, "qp")) kmult = 1.3f;
    if (!strcmp(seq, "qm")) kmult = 0.7f;
    if (getenv("ADC_KMULT")) kmult = (float)atof(getenv("ADC_KMULT"));
    if (kmult != 1.0f) for (int z = 0; z < nz; z++) { s_zin[z].k *= kmult; s_zin[z].kp /= kmult; s_zin[z].ki /= kmult; s_zin[z].kd /= kmult; } /* an imperfect autotune: K off, gains consistent with it (Kp, Ki, Kd all go as 1/K) */
    g_stub_cfg_persist = true;
    adaptive_tune_ensure_lock();
    memset(adaptive_tune_zones, 0, sizeof adaptive_tune_zones);
    float k_start[NZ], base_k[NZ];
    for (int z = 0; z < nz; z++) { g_stub_base_k_dc[z] = s_zin[z].k; k_start[z] = s_zin[z].k; base_k[z] = s_zin[z].k; } /* Accept stores the autotune K as the baseline (autotune_engine_guard.c) */
    if (learn) for (int z = 0; z < nz; z++) adaptive_tune_zones[z].enabled = true; /* the first accepted autotune turns the learner on (autotune_engine_allzones_accept.c:105) */
    printf("ADCHEAD tag %s seq %s learn %d nz %d kmult %.2f\n", tag, seq, (int)learn, nz, (double)kmult);
    for (int k = 0; k < nf; k++) {
        const adc_fire_t f = adc_plan(seq, k);
        rx_row_t row;
        adc_row(&row, f.cone, f.hold_min, f.ladder);
        char b[64];
        snprintf(b, sizeof b, "%u", 0x1234567u + 1000u * (unsigned)k); adc_setenv("RX_SEED", b);          /* same noise seed per firing index in both arms */
        adc_setenv("RX_SUPPLY_AMP", "0.01"); snprintf(b, sizeof b, "%d", k + 1); adc_setenv("RX_SUPPLY_SEED", b);
        adc_setenv("RX_QUIET", "1");
        adc_setenv("RX_RUNEND_TICKS", "3");
        if (f.ctot_x > 0.0) snprintf(b, sizeof b, "%.3f", f.ctot_x), adc_setenv("RX_CTOT_X", b); else adc_setenv("RX_CTOT_X", NULL);
        if (f.age_x > 0.0) snprintf(b, sizeof b, "%.4f", f.age_x), adc_setenv("RX_AGE_X", b); else adc_setenv("RX_AGE_X", NULL);
        if (f.bias_c != 0.0) snprintf(b, sizeof b, "%d,%.2f", bias_zone, f.bias_c), adc_setenv("RX_TC_BIAS", b); else adc_setenv("RX_TC_BIAS", NULL);
        if (f.stop_s > 0.0) snprintf(b, sizeof b, "%.0f", f.stop_s), adc_setenv("RX_STOP_AT_S", b); else adc_setenv("RX_STOP_AT_S", NULL);
        s_flt_dur_s = f.drop ? 30.0 : 1.0e12;
        s_ntrip = 0, s_refused = false;
        const float k_before[NZ] = {s_zin[0].k, nz > 1 ? s_zin[1].k : 0.0f, nz > 2 ? s_zin[2].k : 0.0f};
        const float kp_before[NZ] = {s_zin[0].kp, nz > 1 ? s_zin[1].kp : 0.0f, nz > 2 ? s_zin[2].kp : 0.0f};
        rx_out_t o;
        const bool started = rx_fire(&row, f.drop ? RXF_TC_OPEN : RXF_NONE, 0, 800.0f, &o);
        if (!started) { printf("ADCFIRE tag %s seq %s learn %d k %d REFUSED %s\n", tag, seq, (int)learn, k, s_refuse_text); fflush(stdout); continue; }
        /* the learner ran inside rx_fire's RX_RUNEND_TICKS (or inside profile_executor_halt for the early stop). What it stored is in the stubs: carry it to the next firing */
        float kn[NZ] = {0}, kpn[NZ] = {0}, kin[NZ] = {0}, kdn[NZ] = {0};
        for (int z = 0; z < nz; z++) {
            kn[z] = g_stub_model_k_dc[z], kpn[z] = g_stub_pid_zone_gains[z][0], kin[z] = g_stub_pid_zone_gains[z][1], kdn[z] = g_stub_pid_zone_gains[z][2];
            s_zin[z].k = kn[z], s_zin[z].kp = kpn[z], s_zin[z].ki = kin[z], s_zin[z].kd = kdn[z];
            s_zin[z].tau = g_stub_model_tau_s[z], s_zin[z].dead = g_stub_model_dead_s[z];
        }
        printf("ADCFIRE tag %s seq %s learn %d k %d prof \"%s\" hours %.3f finished %d faulted %d trips %d cone", tag, seq, (int)learn, k, row.name, o.t_hold_end_s > 0.0 ? o.t_hold_end_s / 3600.0 : o.t_end_s / 3600.0, (int)o.finished, (int)o.faulted, s_ntrip);
        for (int z = 0; z < nz; z++) printf(" %+.3f", o.off_end[z]);
        printf(" K_before");
        for (int z = 0; z < nz; z++) printf(" %.1f", (double)k_before[z]);
        printf(" K_after");
        for (int z = 0; z < nz; z++) printf(" %.1f", (double)kn[z]);
        printf(" Kp_before");
        for (int z = 0; z < nz; z++) printf(" %.5f", (double)kp_before[z]);
        printf(" Kp_after");
        for (int z = 0; z < nz; z++) printf(" %.5f", (double)kpn[z]);
        printf(" Ki_after");
        for (int z = 0; z < nz; z++) printf(" %.4e", (double)kin[z]);
        printf(" ring");
        for (int z = 0; z < nz; z++) printf(" %u", (unsigned)adaptive_tune_zones[z].ring_count);
        printf(" applied");
        for (int z = 0; z < nz; z++) printf(" %d", (int)adaptive_tune_zones[z].has_applied);
        printf(" ratio");
        for (int z = 0; z < nz; z++) { adaptive_tune_zone_status_t st; adaptive_tune_get_status((uint8_t)z, &st); printf(" %.3f/%d/%d", st.k_dc_ratio_known ? (double)st.k_dc_ratio : -1.0, (int)st.elements_weak, (int)st.k_dc_frozen); }
        printf(" fit");
        for (int z = 0; z < nz; z++) { float kf = 0.0f; uint32_t nob = 0; const bool okf = adc_k_fit((uint8_t)z, &kf, &nob); printf(" %.1f/%u", okf ? (double)kf : -1.0, (unsigned)nob); }
        printf(" base");
        for (int z = 0; z < nz; z++) printf(" %.1f", (double)g_stub_base_k_dc[z]);
        printf(" coupling_writes %d", g_stub_coupling_cell_writes);
        printf(" end_state %d peak", (int)s_exec.state);
        for (int z = 0; z < nz; z++) printf(" %.0f", (double)o.peak_s[z]);
        printf("\n");
        for (int z = 0; z < nz; z++) printf("ADCWHY tag %s seq %s learn %d k %d zone %d refusal \"%s\" ki_reason \"%s\"\n", tag, seq, (int)learn, k, z, adaptive_tune_zones[z].last_refusal_reason, adaptive_tune_zones[z].ki_refusal_reason);
        fflush(stdout);
        (void)k_start; (void)base_k;
        profile_executor_halt(); /* dismiss the finished run, as the dashboard does (a no-op out of IDLE) */
    }
    return 0;
}
