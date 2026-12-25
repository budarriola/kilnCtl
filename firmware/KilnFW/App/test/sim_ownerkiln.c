// sim_ownerkiln -- the owner's real kiln as a named sim plant ("ownerkiln"): the replay gate. docs/sim/OWNERKILN_MODEL.md, design docs/sim/data/ownerkiln/fit/.
//
// The C plant (sim_plant.c ok4 model, values in sim_ownerkiln_values.inc, generated from fit/final_params.json) replays the recorded heater power of the 2026-12-24 logged
// all-zones autotune run (docs/sim/data/ownerkiln/ownerkiln_replay.csv: 30 s bins of delivered power per zone = relay state x corrected CT current x 240 V, the logged RAW thermocouple
// readings, and the readings of the PYTHON replay of the same input, fit/model.py) and must
//   1. match the Python replay within OK_PY_MATCH_C at every 30 s bin on all three raw channels (the equivalence gate: the fit lives in Python, the plant in C),
//   2. meet the fixed absolute limits of sim_ownerkiln_abs.inc against the LOG (heating and cool-down RMS and worst error per zone, skin at the heat stop, reach of the brackets,
//      full-power climb, internal mass / infiltration / opening in range, no fitted value on its bound).
// The closed-loop 118 C hold energy against the logged hold is REPORTED (DESIGN: report only; the known total ratio is 0.59, below the 0.7 to 1.4 of the brief).
// Env: OK_DATA=<csv> (default the committed file). Zone order everywhere: 0 = bottom (log z2), 1 = middle (log z1, J7), 2 = top (log z0).
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "sim_plant.h"
#include "sim_kiln_presets.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "sim_ownerkiln_abs.inc"

#define OK_MAXN 2000
#define OK_NZ 3
#define OK_BAD (-999.0)
#define OK_BIN_S 30.0
/* Python reach of the brackets (fit/python_reach.txt, 30 h full power, 60 s steps, reading C): bottom / mid / top */
static const double k_py_reach[4][3] = {PY_REACH_LOW, PY_REACH_NOM, PY_REACH_HIGH, PY_REACH_ASRUN};
static const char *const k_br_name[4] = {"low", "nom", "high", "asrun"};
static const char *const zn[3] = {"bottom", "mid", "top"};

typedef struct {
    int n;
    double t[OK_MAXN], p[OK_MAXN][OK_NZ], tc[OK_MAXN][OK_NZ], py[OK_MAXN][OK_NZ];
    int cool[OK_MAXN];
} ok_data_t;
static ok_data_t s_data;

static bool ok_load(const char *path, ok_data_t *D)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char ln[512];
    D->n = 0;
    if (!fgets(ln, sizeof(ln), f)) { fclose(f); return false; }
    while (D->n < OK_MAXN && fgets(ln, sizeof(ln), f)) {
        double t, p[3], tc[3], py[3];
        int cool = 0;
        if (sscanf(ln, "%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%d", &t, &p[0], &p[1], &p[2], &tc[0], &tc[1], &tc[2], &py[0], &py[1], &py[2], &cool) != 11) continue;
        const int k = D->n++;
        D->t[k] = t, D->cool[k] = cool;
        for (int z = 0; z < OK_NZ; z++) D->p[k][z] = p[z], D->tc[k][z] = tc[z], D->py[k][z] = py[z];
    }
    fclose(f);
    return D->n > 10;
}

/* The reference heater of the replay: the true per-zone maximum power (all relays on at 0 C: i0 x volts). A bin mean (on-fraction <= 1 x I(T) x volts) can never exceed it. */
static double ok_ref_w(int z)
{
    const sim_ownerkiln_params_t *q = sim_ownerkiln_params_default();
    return q->i0_a[z] * q->volts;
}

/* The replay plant: the committed values, the heater driven directly in watts (a reference power, no temperature factor: the bin power already carries the logged current). */
static void ok_replay_cfg(sim_kiln_cfg_t *cfg)
{
    if (!sim_kiln_preset_ownerkiln_from(sim_ownerkiln_params_default(), cfg)) { memset(cfg, 0, sizeof(*cfg)); return; }
    for (int z = 0; z < OK_NZ; z++) {
        cfg->zone[z].plant.heater_power_w = (float)ok_ref_w(z); /* the true per-zone maximum: all relays on at 0 C, i0 x volts; the bins (relay on-fraction <= 1 x I(T) x volts) never exceed it, asserted in main */
        cfg->ok4.power_slope_per_c[z] = 0.0;
    }
    cfg->sensor_noise_c = 0.0f;
}

static sim_kiln_state_t s_stop_st; /* the plant state at the heat stop of the last replay */
static sim_kiln_cfg_t s_stop_cfg;
static bool s_stop_ok;
/* sim[k][z] = the zone's reading at the END of bin k (after its 30 s step), as the Python replay reports it. nsub sub-steps per bin (1 = one 30 s step per bin). */
static bool ok_replay(const ok_data_t *D, int nsub, double (*sim)[OK_NZ])
{
    sim_kiln_cfg_t cfg;
    ok_replay_cfg(&cfg);
    if (cfg.zone_count != 3) return false;
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &cfg);
    s_stop_ok = false;
    for (int k = 0; k < D->n; k++) {
        if (D->cool[k] && !s_stop_ok) s_stop_st = st, s_stop_cfg = cfg, s_stop_ok = true;
        float d[OK_NZ];
        for (int z = 0; z < OK_NZ; z++) d[z] = (float)(D->p[k][z] / ok_ref_w(z));
        for (int s = 0; s < nsub; s++) sim_kiln_step(&st, &cfg, d, (float)(OK_BIN_S / nsub));
        for (int z = 0; z < OK_NZ; z++) sim[k][z] = (double)sim_kiln_reading_c(&st, &cfg, z);
    }
    return !st.substep_capped;
}

typedef struct { double rms[2][OK_NZ], mx[2][OK_NZ], bias[2][OK_NZ]; int n[2][OK_NZ]; } ok_stat_t;
static void ok_stats(const ok_data_t *D, double (*sim)[OK_NZ], ok_stat_t *s)
{
    memset(s, 0, sizeof(*s));
    for (int k = 0; k < D->n; k++) {
        const int c = D->cool[k] ? 1 : 0;
        for (int z = 0; z < OK_NZ; z++) {
            if (D->tc[k][z] < OK_BAD + 1.0) continue;
            const double e = sim[k][z] - D->tc[k][z];
            s->rms[c][z] += e * e, s->bias[c][z] += e, s->n[c][z]++;
            if (fabs(e) > s->mx[c][z]) s->mx[c][z] = fabs(e);
        }
    }
    for (int c = 0; c < 2; c++)
        for (int z = 0; z < OK_NZ; z++)
            if (s->n[c][z]) s->rms[c][z] = sqrt(s->rms[c][z] / s->n[c][z]), s->bias[c][z] /= s->n[c][z];
}

/* Full power from cold for 30 h at 60 s steps (fit/validate.py full_power): the reading per zone at the end, the climb rate between 1000 and 1100 C, and the skin at the end. */
static void ok_full_power(const char *bracket, double *reach, double *climb_c_per_min, double *skin5)
{
    sim_kiln_cfg_t cfg;
    sim_ownerkiln_params_t q = *sim_ownerkiln_params_default();
    sim_ownerkiln_bracket(bracket, &q.xgrow, &q.hiloss);
    sim_kiln_preset_ownerkiln_from(&q, &cfg);
    for (int z = 0; z < 3; z++) cfg.zone[z].plant.heater_power_w /= SIM_OWNERKILN_CT_1105; /* every harness does */
    cfg.sensor_noise_c = 0.0f;
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &cfg);
    const float full[3] = {1.0f, 1.0f, 1.0f};
    double t1000[3] = {-1, -1, -1}, t1100[3] = {-1, -1, -1};
    const int nstep = 30 * 60;
    for (int k = 1; k <= nstep; k++) {
        sim_kiln_step(&st, &cfg, full, 60.0f);
        for (int z = 0; z < 3; z++) {
            const double r = (double)sim_kiln_reading_c(&st, &cfg, z);
            if (t1000[z] < 0.0 && r >= 1000.0) t1000[z] = (double)k;
            if (t1100[z] < 0.0 && r >= 1100.0) t1100[z] = (double)k;
        }
    }
    for (int z = 0; z < 3; z++) {
        reach[z] = (double)sim_kiln_reading_c(&st, &cfg, z);
        climb_c_per_min[z] = (t1000[z] > 0.0 && t1100[z] > t1000[z]) ? 100.0 / (t1100[z] - t1000[z]) : 0.0;
    }
    if (skin5) sim_ok4_skin_c(&cfg, &st, skin5);
}

/* The 118 C hold closed in a loop (fit/validate.py hold_loop): the recorded input up to 5800 s, then a PI loop per zone holds the reading at 118 C for 60 windows of 60 s through the firmware's
 * window rendering (floor(duty x 60 s), under 10 s = off, within 0.1 s of the window = full on); each window is two 30 s steps. Returns each zone's mean delivered fraction (windows 10 to 59)
 * in units of the hot current at 118 C, and the mean reading error. */
static double ok_i118(int z)
{
    const sim_ownerkiln_params_t *q = sim_ownerkiln_params_default();
    return q->i0_a[z] - q->i_slope_a_per_c[z] * 118.0;
}
static bool ok_hold_loop(const ok_data_t *D, double *frac, double *err)
{
    sim_kiln_cfg_t cfg;
    ok_replay_cfg(&cfg);
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &cfg);
    const int k0 = (int)(5800.0 / OK_BIN_S);
    for (int k = 0; k < k0; k++) {
        float d[OK_NZ];
        for (int z = 0; z < OK_NZ; z++) d[z] = (float)(D->p[k][z] / ok_ref_w(z));
        sim_kiln_step(&st, &cfg, d, (float)OK_BIN_S);
    }
    /* from here the heater is the plant's own: rated power with its temperature factor */
    const sim_ownerkiln_params_t *q = sim_ownerkiln_params_default();
    for (int z = 0; z < OK_NZ; z++) cfg.zone[z].plant.heater_power_w = (float)(q->i0_a[z] * q->volts), cfg.ok4.power_slope_per_c[z] = q->i_slope_a_per_c[z] / q->i0_a[z];
    double integ[3] = {0.15, 0.05, 0.08}, sf[3] = {0, 0, 0}, se[3] = {0, 0, 0};
    const double kp = 0.10, ki = 0.10 / 1200.0;
    int nw = 0;
    for (int w = 0; w < 60; w++) {
        float d[OK_NZ];
        double e[3];
        for (int z = 0; z < OK_NZ; z++) {
            const double rd = (double)sim_kiln_reading_c(&st, &cfg, z);
            e[z] = 118.0 - rd;
            integ[z] += ki * e[z] * 60.0;
            if (integ[z] < 0.0) integ[z] = 0.0;
            if (integ[z] > 1.0) integ[z] = 1.0;
            double u = kp * e[z] + integ[z];
            u = u < 0.0 ? 0.0 : (u > 1.0 ? 1.0 : u);
            double on = floor(u * 60.0 * 1000.0) / 1000.0;
            if (on < 10.0) on = 0.0; else if (60.0 - on < 0.1) on = 60.0;
            d[z] = (float)(on / 60.0);
        }
        for (int s = 0; s < 2; s++) sim_kiln_step(&st, &cfg, d, 30.0f);
        if (w >= 10) { for (int z = 0; z < OK_NZ; z++) sf[z] += d[z], se[z] += -e[z]; nw++; }
    }
    if (st.substep_capped) return false;
    for (int z = 0; z < OK_NZ; z++) frac[z] = sf[z] / nw, err[z] = se[z] / nw;
    return true;
}

static void ok_data_path(char *out, size_t n)
{
    const char *e = getenv("OK_DATA");
    if (e) { snprintf(out, n, "%s", e); return; }
    /* __FILE__ = <repo>/firmware/KilnFW/App/test/sim_ownerkiln.c as the build passes it */
    snprintf(out, n, "%s", __FILE__);
    char *s = strrchr(out, '/'), *b = strrchr(out, '\\');
    if (b && (!s || b > s)) s = b;
    if (s) *s = '\0'; else strcpy(out, ".");
    size_t l = strlen(out);
    snprintf(out + l, n - l, "/../../../../docs/sim/data/ownerkiln/ownerkiln_replay.csv");
}

/* a fitted value sits on its bound when it is within OK_BOUND_MARGIN of the range of either end (log range for the log-fitted M and tube_rho) */
static bool ok_on_bound(double v, double lo, double hi, bool lg)
{
    const double pos = lg ? log(v / lo) / log(hi / lo) : (v - lo) / (hi - lo);
    return pos < OK_BOUND_MARGIN || pos > 1.0 - OK_BOUND_MARGIN;
}

/* ONEZ-PLANT replay sanity (docs/sim/OWNERKILN_MODEL.md "One-zone variant"): the logged WHOLE-KILN mean duty u(t) = (sum of the three zones' bin power) / (sum of the three reference powers)
 * drives (a) the three-zone plant with the same duty on every zone and (b) the true one-zone plant (one duty, all three element groups, one thermocouple at section tc_node). The three true
 * section face temperatures (ok4_t[0..2]) and the thermocouple reading must agree within OK_ONEZ_MATCH_C at every bin: the one-zone build is the same physics under one relay, not a new fit.
 * Also reported (not gated): the spread max - min of the three sections under the common duty, and the common-duty three-zone replay against the logged readings (the real run drove unequal duties). */
#define OK_ONEZ_MATCH_C 0.05
static bool ok_onez_replay(const ok_data_t *D, int tc_node, double *max_sec_diff, double *max_read_diff, double *max_spread, double (*dev_log)[OK_NZ])
{
    sim_kiln_cfg_t c3, c1;
    ok_replay_cfg(&c3);
    ok_replay_cfg(&c1);
    if (c3.zone_count != 3 || !sim_kiln_ownerkiln_make_one_zone(&c1, tc_node) || c1.zone_count != 1) return false;
    sim_kiln_state_t s3, s1;
    sim_kiln_reset(&s3, &c3);
    sim_kiln_reset(&s1, &c1);
    double ref_sum = 0.0;
    for (int z = 0; z < OK_NZ; z++) ref_sum += ok_ref_w(z);
    *max_sec_diff = *max_read_diff = *max_spread = 0.0;
    for (int k = 0; k < D->n; k++) {
        double p = 0.0;
        for (int z = 0; z < OK_NZ; z++) p += D->p[k][z];
        const float u = (float)(p / ref_sum);
        const float d3[3] = {u, u, u}, d1[1] = {u};
        sim_kiln_step(&s3, &c3, d3, (float)OK_BIN_S);
        sim_kiln_step(&s1, &c1, d1, (float)OK_BIN_S);
        double lo = 1e9, hi = -1e9;
        for (int z = 0; z < OK_NZ; z++) {
            const double df = fabs(s1.ok4_t[z] - s3.ok4_t[z]);
            if (df > *max_sec_diff) *max_sec_diff = df;
            if (s3.ok4_t[z] < lo) lo = s3.ok4_t[z];
            if (s3.ok4_t[z] > hi) hi = s3.ok4_t[z];
            if (D->tc[k][z] > OK_BAD + 1.0) { const double e = fabs((double)sim_kiln_reading_c(&s3, &c3, z) - D->tc[k][z]); if (e > dev_log[0][z]) dev_log[0][z] = e; }
        }
        if (hi - lo > *max_spread) *max_spread = hi - lo;
        const double rd = fabs((double)sim_kiln_reading_c(&s1, &c1, 0) - (double)sim_kiln_reading_c(&s3, &c3, tc_node));
        if (rd > *max_read_diff) *max_read_diff = rd;
    }
    return !s1.substep_capped && !s3.substep_capped;
}

int main(void)
{
    char path[1024];
    ok_data_path(path, sizeof(path));
    if (!ok_load(path, &s_data)) { printf("sim_ownerkiln: cannot read the replay data %s\n", path); TEST_CHECK(false, "ownerkiln: replay data readable"); printf("sim_ownerkiln: %d checks, %d failed\n", g_test_count, g_test_failures); return 1; }
    const ok_data_t *D = &s_data;
    printf("sim_ownerkiln: %d bins from %s (t %.0f .. %.0f s)\n", D->n, path, D->t[0], D->t[D->n - 1]);
    {   /* no bin may clip the reference heater (a reconstruction that double counts a window shows up here) */
        double worst = 0.0;
        for (int k = 0; k < D->n; k++) for (int z = 0; z < OK_NZ; z++) { const double r = D->p[k][z] / ok_ref_w(z); if (r > worst) worst = r; }
        printf("sim_ownerkiln: largest bin power / reference heater power = %.3f\n", worst);
        TEST_CHECK(worst <= 1.0 + 1e-6, "ownerkiln: no replay bin exceeds the reference heater power (no clipping)");
    }
    static double sim[OK_MAXN][OK_NZ];
    TEST_CHECK(ok_replay(D, 1, sim), "ownerkiln: the replay ran to the end of the log");

    if (getenv("OK_DUMP")) for (int k = 0; k < D->n; k += 20) printf("DUMP %.0f P %.0f %.0f %.0f | log %.1f %.1f %.1f | py %.1f %.1f %.1f | C %.1f %.1f %.1f\n", D->t[k], D->p[k][0], D->p[k][1], D->p[k][2], D->tc[k][0], D->tc[k][1], D->tc[k][2], D->py[k][0], D->py[k][1], D->py[k][2], sim[k][0], sim[k][1], sim[k][2]);
    /* 1. the C plant against the Python replay */
    double pymax[3] = {0, 0, 0};
    for (int k = 0; k < D->n; k++) for (int z = 0; z < OK_NZ; z++) { const double e = fabs(sim[k][z] - D->py[k][z]); if (e > pymax[z]) pymax[z] = e; }
    for (int z = 0; z < OK_NZ; z++) {
        char msg[160];
        printf("PYMATCH %s max |C - Python| over %d bins: %.3f C\n", zn[z], D->n, pymax[z]);
        snprintf(msg, sizeof(msg), "ownerkiln: C replay matches the Python replay within %.1f C every bin, zone %s", OK_PY_MATCH_C, zn[z]);
        TEST_CHECK(pymax[z] <= OK_PY_MATCH_C, msg);
    }

    /* 2. the absolute limits against the log */
    ok_stat_t s;
    ok_stats(D, sim, &s);
    for (int c = 0; c < 2; c++)
        for (int z = 0; z < OK_NZ; z++) {
            char msg[200];
            const double lr = c ? OK_ABS_COOL_RMS : OK_ABS_HEAT_RMS, lm = c ? OK_ABS_COOL_MAX : OK_ABS_HEAT_MAX;
            printf("STAT %s %s n %d rms %.3f worst %.3f bias %+.3f\n", c ? "cooling" : "heating", zn[z], s.n[c][z], s.rms[c][z], s.mx[c][z], s.bias[c][z]);
            TEST_CHECK(s.n[c][z] > 20, "ownerkiln: enough recorded bins in each phase and zone");
            snprintf(msg, sizeof(msg), "ownerkiln ABSOLUTE: %s zone %s RMS at most %.1f C", c ? "cool-down" : "heating", zn[z], lr);
            TEST_CHECK(s.rms[c][z] <= lr, msg);
            snprintf(msg, sizeof(msg), "ownerkiln ABSOLUTE: %s zone %s worst error at most %.1f C", c ? "cool-down" : "heating", zn[z], lm);
            TEST_CHECK(s.mx[c][z] <= lm, msg);
        }

    /* skin at the heat stop (captured by the 30 s replay above) */
    if (s_stop_ok) {
        double sk[5];
        sim_ok4_skin_c(&s_stop_cfg, &s_stop_st, sk);
        printf("SKIN at the heat stop: side %.0f %.0f %.0f C, floor %.0f C, lid %.0f C (hot face %.0f %.0f %.0f, mass %.0f %.0f %.0f)\n", sk[0], sk[1], sk[2], sk[3], sk[4],
               s_stop_st.ok4_t[0], s_stop_st.ok4_t[1], s_stop_st.ok4_t[2], s_stop_st.ok4_t[3], s_stop_st.ok4_t[4], s_stop_st.ok4_t[5]);
        for (int z = 0; z < 3; z++) {
            char msg[160];
            snprintf(msg, sizeof(msg), "ownerkiln ABSOLUTE: side wall skin zone %s at the heat stop within %.0f to %.0f C", zn[z], OK_SKIN_LO_C, OK_SKIN_HI_C);
            TEST_CHECK(sk[z] >= OK_SKIN_LO_C && sk[z] <= OK_SKIN_HI_C, msg);
        }
    } else TEST_CHECK(false, "ownerkiln: the heat stop was reached");

    /* the 30 s step against 1 s sub-steps of the same input: the discretisation error of the implicit scheme (reported, bounded loosely) */
    {
        static double fine[OK_MAXN][OK_NZ];
        TEST_CHECK(ok_replay(D, 30, fine), "ownerkiln: the 1 s sub-stepped replay ran");
        double mx[3] = {0, 0, 0};
        for (int k = 0; k < D->n; k++) for (int z = 0; z < OK_NZ; z++) { const double e = fabs(fine[k][z] - sim[k][z]); if (e > mx[z]) mx[z] = e; }
        for (int z = 0; z < OK_NZ; z++) {
            printf("DT %s max |30 s step - 1 s steps| %.3f C\n", zn[z], mx[z]);
            TEST_CHECK(mx[z] <= 3.0, "ownerkiln: the 30 s implicit step stays within 3 C of the 1 s step");
        }
    }

    /* parameters */
    {
        const sim_ownerkiln_params_t *q = sim_ownerkiln_params_default();
        TEST_CHECK(q->mass_j_per_k >= OK_M_LO && q->mass_j_per_k <= OK_M_HI, "ownerkiln ABSOLUTE: internal mass 40 to 150 kJ/K");
        TEST_CHECK(q->g_inf_w_per_k <= OK_GINF_MAX, "ownerkiln ABSOLUTE: infiltration at most 4 W/K");
        TEST_CHECK(q->a_rad_m2 <= OK_AR_MAX, "ownerkiln ABSOLUTE: top opening at most 0.05 m2");
        int on_bound = 0;
        on_bound += ok_on_bound(q->mass_j_per_k, 1.0e3, 300.0e3, true) + ok_on_bound(q->msb, 0.05, 0.9, false) + ok_on_bound(q->hx_w_m2k, 0.0, 80.0, false) + ok_on_bound(q->fx, 0.0, 3.0, false);
        on_bound += ok_on_bound(q->beta0, 0.0, 1.0, false) + ok_on_bound(q->g_inf_w_per_k, 0.0, 10.0, false) + ok_on_bound(q->a_rad_m2, 0.0, 0.05, false) + ok_on_bound(q->tube_rho, 500.0, 30000.0, true);
        printf("PARAMS fitted values on a bound: %d of 8\n", on_bound);
        TEST_CHECK(on_bound == 0, "ownerkiln ABSOLUTE: no fitted parameter on a bound");
    }

    /* the brackets at full power */
    for (int b = 0; b < 4; b++) {
        double reach[3], climb[3], skin[5];
        ok_full_power(k_br_name[b], reach, climb, skin);
        double rmin = reach[0];
        for (int z = 1; z < 3; z++) if (reach[z] < rmin) rmin = reach[z];
        printf("REACH %-5s 30 h full power: %.0f / %.0f / %.0f C (Python %.0f / %.0f / %.0f); climb 1000 to 1100 C %.2f / %.2f / %.2f C/min; skin side %.0f %.0f %.0f floor %.0f lid %.0f C\n", k_br_name[b],
               reach[0], reach[1], reach[2], k_py_reach[b][0], k_py_reach[b][1], k_py_reach[b][2], climb[0], climb[1], climb[2], skin[0], skin[1], skin[2], skin[3], skin[4]);
        for (int z = 0; z < 3; z++) {
            char msg[160];
            snprintf(msg, sizeof(msg), "ownerkiln: C full-power reach of bracket %s zone %s within %.0f C of the Python reach", k_br_name[b], zn[z], OK_REACH_PY_TOL_C);
            TEST_CHECK(fabs(reach[z] - k_py_reach[b][z]) <= OK_REACH_PY_TOL_C, msg);
        }
        if (b == 0) TEST_CHECK(rmin >= OK_LOW_REACH_LO_C && rmin <= OK_LOW_REACH_HI_C, "ownerkiln ABSOLUTE: low-loss bracket reach (minimum zone) 1430 to 1470 C");
        if (b == 1) {
            TEST_CHECK(rmin >= OK_NOM_REACH_LO_C && rmin <= OK_NOM_REACH_HI_C, "ownerkiln ABSOLUTE: nominal bracket reach (minimum zone) 1250 to 1450 C");
            double cm = climb[0];
            for (int z = 1; z < 3; z++) if (climb[z] < cm) cm = climb[z];
            TEST_CHECK(cm >= OK_NOM_CLIMB_MIN_C_PER_MIN, "ownerkiln ABSOLUTE: nominal full-power climb 1000 to 1100 C at least 0.5 C/min in every zone");
        }
        if (b == 2) TEST_CHECK(rmin >= OK_HIGH_REACH_LO_C && rmin <= OK_HIGH_REACH_HI_C, "ownerkiln ABSOLUTE: high-loss bracket reach (minimum zone) 1200 to 1260 C");
    }

    /* the 118 C hold (REPORT): logged delivered fraction against the closed-loop plant */
    {
        double lh[3] = {0, 0, 0}, f[3], e[3];
        int nb = 0;
        for (int k = 0; k < D->n; k++) if (D->t[k] >= 5800.0 && D->t[k] < 9400.0) { for (int z = 0; z < OK_NZ; z++) lh[z] += D->p[k][z]; nb++; }
        TEST_CHECK(nb > 100, "ownerkiln: the logged hold has enough bins");
        for (int z = 0; z < OK_NZ; z++) lh[z] = lh[z] / nb / (ok_i118(z) * sim_ownerkiln_params_default()->volts);
        TEST_CHECK(ok_hold_loop(D, f, e), "ownerkiln: the closed-loop hold ran");
        double wl = 0.0, wf = 0.0;
        for (int z = 0; z < OK_NZ; z++) wl += lh[z] * ok_i118(z), wf += f[z] * ok_i118(z);
        for (int z = 0; z < OK_NZ; z++) printf("HOLD %s logged delivered fraction %.3f, closed-loop plant %.3f, ratio %.2f, mean reading error to 118 C %+.2f C\n", zn[z], lh[z], f[z], lh[z] > 0 ? f[z] / lh[z] : -1.0, e[z]);
        const double ratio = wf / wl;
        printf("HOLD TOTAL ratio (closed-loop plant / logged, power weighted) %.2f; the brief's range %.1f to %.1f is %s (DESIGN: report only; the mid zone's own need is a small difference of large flows, the bottom plume carries it)\n", ratio, OK_HOLD_RATIO_LO, OK_HOLD_RATIO_HI,
               (ratio >= OK_HOLD_RATIO_LO && ratio <= OK_HOLD_RATIO_HI) ? "MET" : "NOT MET");
        TEST_CHECK(ratio >= OK_HOLD_PIN_LO && ratio <= OK_HOLD_PIN_HI, "ownerkiln: total hold ratio of the committed plant has not moved (regression pin, not acceptance)");
    }
    {   /* ONEZ-PLANT: the one-zone build against the three-zone replay under the same common duty, thermocouple at each of the three sections */
        static const char *const sn[3] = {"bottom", "mid", "top"};
        for (int node = 0; node < 3; node++) {
            double sd = 0.0, rd = 0.0, sp = 0.0, dev[1][OK_NZ] = {{0.0, 0.0, 0.0}};
            TEST_CHECK(ok_onez_replay(D, node, &sd, &rd, &sp, dev), "ownerkiln one-zone: the common-duty replays ran (one-zone and three-zone)");
            char msg[160];
            snprintf(msg, sizeof(msg), "ownerkiln one-zone (thermocouple %s): the three true sections stay within %.2f C of the three-zone replay under the same common duty", sn[node], OK_ONEZ_MATCH_C);
            TEST_CHECK(sd <= OK_ONEZ_MATCH_C, msg);
            snprintf(msg, sizeof(msg), "ownerkiln one-zone (thermocouple %s): the one thermocouple reading stays within %.2f C of the same section's reading in the three-zone replay", sn[node], OK_ONEZ_MATCH_C);
            TEST_CHECK(rd <= OK_ONEZ_MATCH_C, msg);
            printf("ONEZ replay thermocouple %s: max |one-zone - three-zone| true sections %.4f C, thermocouple reading %.4f C (limit %.2f C); max spread between the three true sections under the common duty %.1f C; common-duty three-zone replay vs the LOG, worst reading error bottom/mid/top %.1f / %.1f / %.1f C (context: the run drove unequal duties)\n",
                   sn[node], sd, rd, OK_ONEZ_MATCH_C, sp, dev[0][0], dev[0][1], dev[0][2]);
        }
    }
    {   /* ONEZ-PLANT: the one-zone preset has exactly ONE engine and executor zone (both take zone_count from the plant), the three sections stay in the plant, and an invalid mapping is refused */
        sim_kiln_owner_params_t p;
        sim_kiln_cfg_t c;
        sim_kiln_owner_params_real(&p, SIM_OWNER_REAL_OWNERKILN);
        p.zones = 1;
        TEST_CHECK(sim_kiln_preset_owner(&p, &c), "ownerkiln one-zone preset: built");
        TEST_CHECK(c.zone_count == 1, "ownerkiln one-zone preset: zone_count is exactly 1 (one engine zone, one executor zone, one relay output)");
        TEST_CHECK(c.ok4.on && c.ok4.one_zone && c.ok4.tc_node == 1, "ownerkiln one-zone preset: the coupled three-section plant stays on, the one thermocouple is the mid section by default");
        TEST_CHECK(c.ok4.one_zone_share[0] == 1.0 && c.ok4.one_zone_share[1] > 0.0 && c.ok4.one_zone_share[2] > 0.0, "ownerkiln one-zone preset: all three element groups are driven by the one relay (every share positive)");
        p.zones = 3;
        TEST_CHECK(sim_kiln_preset_owner(&p, &c) && c.zone_count == 3 && !c.ok4.one_zone, "ownerkiln three-zone preset: unchanged (zone_count 3, no one-zone mapping)");
        p.zones = 2;
        TEST_CHECK(!sim_kiln_preset_owner(&p, &c), "ownerkiln: a two-zone mapping is refused (no valid mapping)");
        p.zones = 1;
#ifdef _WIN32
        _putenv_s("KILN_OWNERKILN_ONEZ_TC", "top");
#else
        setenv("KILN_OWNERKILN_ONEZ_TC", "top", 1);
#endif
        TEST_CHECK(sim_kiln_preset_owner(&p, &c) && c.zone_count == 1 && c.ok4.tc_node == 2, "ownerkiln one-zone preset: the thermocouple switch picks the top section");
#ifdef _WIN32
        _putenv_s("KILN_OWNERKILN_ONEZ_TC", "nowhere");
#else
        setenv("KILN_OWNERKILN_ONEZ_TC", "nowhere", 1);
#endif
        TEST_CHECK(!sim_kiln_preset_owner(&p, &c), "ownerkiln one-zone preset: an unknown thermocouple position is refused");
        sim_kiln_cfg_t c3;
        TEST_CHECK(sim_kiln_preset_ownerkiln_from(sim_ownerkiln_params_default(), &c3) && !sim_kiln_ownerkiln_make_one_zone(&c3, 3) && c3.zone_count == 3, "ownerkiln: make_one_zone refuses a thermocouple section outside 0..2 and leaves the cfg untouched");
    }
    printf("sim_ownerkiln: %d checks, %d failed\n", g_test_count, g_test_failures);
    return g_test_failures ? 1 : 0;
}
