// sim_ownerkiln2 -- the second generation of the owner's real kiln plant ("ownerkiln2", variant 4): the replay gate. docs/sim/OWNERKILN2_MODEL.md, fit in docs/sim/data/ownerkiln/refit2/.
//
// The C plant (sim_plant.c ok4 model, values in sim_ownerkiln2_values.inc generated from refit2/final_params2.json) replays the recorded heater power of the COMPLETE 2026-12-25/26 logged
// all-zones autotune run (docs/sim/data/ownerkiln/ownerkiln2_replay.csv: 30 s bins of delivered power per zone = relay state x CT current x 240 V, the logged RAW thermocouple readings, and
// the readings of the PYTHON replay of the same input, refit2/model2.py) and must
//   1. match the Python replay within OK2_PY_MATCH_C at every 30 s bin on all three raw channels (the fit lives in Python, the plant in C),
//   2. meet the fixed absolute limits below against the LOG for the nominal bracket (heating RMS and worst error per zone; the top zone's reading moves with its own heater above 940 C after
//      8 h 45 min, an artefact of the thermocouple, so the limits are loose enough to include it),
//   3. keep the brackets' full-power reach (30 h, 60 s steps) within 3 C of the Python reach and in their stated order (extrapolation above 950 C: reported as a bracket, not data).
// The first generation (sim_ownerkiln.c, variant 3) is untouched and keeps its own gate. Zone order: 0 = bottom (log z2), 1 = middle (log z1, J7), 2 = top (log z0).
// Env: OK2_DATA=<csv> (default the committed file).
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

#include "sim_ownerkiln2_abs.inc"

#define OK2_MAXN 2400
#define OK2_NZ 3
#define OK2_BAD (-999.0)
#define OK2_BIN_S 30.0
static const char *const k_br_name[4] = {"low", "nom", "high", "asrun"};
static const double k_py_reach[4][3] = {PY2_REACH_LOW, PY2_REACH_NOM, PY2_REACH_HIGH, PY2_REACH_ASRUN};
static const char *const zn[3] = {"bottom", "mid", "top"};

typedef struct {
    int n;
    double t[OK2_MAXN], p[OK2_MAXN][OK2_NZ], tc[OK2_MAXN][OK2_NZ], py[OK2_MAXN][OK2_NZ];
    int cool[OK2_MAXN];
} ok2_data_t;
static ok2_data_t s_data;

static bool ok2_load(const char *path, ok2_data_t *D)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char ln[512];
    D->n = 0;
    if (!fgets(ln, sizeof(ln), f)) { fclose(f); return false; }
    while (D->n < OK2_MAXN && fgets(ln, sizeof(ln), f)) {
        double t, p[3], tc[3], py[3];
        int cool = 0;
        if (sscanf(ln, "%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%d", &t, &p[0], &p[1], &p[2], &tc[0], &tc[1], &tc[2], &py[0], &py[1], &py[2], &cool) != 11) continue;
        const int k = D->n++;
        D->t[k] = t, D->cool[k] = cool;
        for (int z = 0; z < OK2_NZ; z++) D->p[k][z] = p[z], D->tc[k][z] = tc[z], D->py[k][z] = py[z];
    }
    fclose(f);
    return D->n > 10;
}

/* The reference heater of the replay: the true per-zone maximum power (all relays on at 0 C: i0 x volts). A bin mean can never exceed it. */
static double ok2_ref_w(const sim_ownerkiln_params_t *q, int z) { return q->i0_a[z] * q->volts; }

static void ok2_replay_cfg(const sim_ownerkiln_params_t *q, sim_kiln_cfg_t *cfg)
{
    if (!sim_kiln_preset_ownerkiln_from(q, cfg)) { memset(cfg, 0, sizeof(*cfg)); return; }
    for (int z = 0; z < OK2_NZ; z++) {
        cfg->zone[z].plant.heater_power_w = (float)ok2_ref_w(q, z); /* the bins already carry the logged current: no temperature factor */
        cfg->ok4.power_slope_per_c[z] = 0.0;
    }
    cfg->sensor_noise_c = 0.0f;
}

/* sim[k][z] = the zone's reading at the END of bin k (after its 30 s step), as the Python replay reports it. */
static bool ok2_replay(const sim_ownerkiln_params_t *q, const ok2_data_t *D, double (*sim)[OK2_NZ])
{
    sim_kiln_cfg_t cfg;
    ok2_replay_cfg(q, &cfg);
    if (cfg.zone_count != 3) return false;
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &cfg);
    for (int k = 0; k < D->n; k++) {
        float d[OK2_NZ];
        for (int z = 0; z < OK2_NZ; z++) d[z] = (float)(D->p[k][z] / ok2_ref_w(q, z));
        sim_kiln_step(&st, &cfg, d, (float)OK2_BIN_S);
        for (int z = 0; z < OK2_NZ; z++) sim[k][z] = (double)sim_kiln_reading_c(&st, &cfg, z);
    }
    return !st.substep_capped;
}

typedef struct { double rms[2][OK2_NZ], mx[2][OK2_NZ], bias[2][OK2_NZ]; int n[2][OK2_NZ]; } ok2_stat_t;
static void ok2_stats(const ok2_data_t *D, double (*sim)[OK2_NZ], ok2_stat_t *s)
{
    memset(s, 0, sizeof(*s));
    for (int k = 0; k < D->n; k++) {
        const int c = D->cool[k] ? 1 : 0;
        for (int z = 0; z < OK2_NZ; z++) {
            if (D->tc[k][z] < OK2_BAD + 1.0) continue;
            const double e = sim[k][z] - D->tc[k][z];
            s->rms[c][z] += e * e, s->bias[c][z] += e, s->n[c][z]++;
            if (fabs(e) > s->mx[c][z]) s->mx[c][z] = fabs(e);
        }
    }
    for (int c = 0; c < 2; c++)
        for (int z = 0; z < OK2_NZ; z++)
            if (s->n[c][z]) s->rms[c][z] = sqrt(s->rms[c][z] / s->n[c][z]), s->bias[c][z] /= s->n[c][z];
}

/* Full power from cold for 30 h at 60 s steps (refit2/reach2.py full_power): the reading per zone at the end. */
static void ok2_full_power(const sim_ownerkiln_params_t *q, double *reach)
{
    sim_kiln_cfg_t cfg;
    sim_kiln_preset_ownerkiln_from(q, &cfg);
    for (int z = 0; z < 3; z++) cfg.zone[z].plant.heater_power_w /= SIM_OWNERKILN_CT_1105; /* every harness does */
    cfg.sensor_noise_c = 0.0f;
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &cfg);
    const float full[3] = {1.0f, 1.0f, 1.0f};
    for (int k = 1; k <= 30 * 60; k++) sim_kiln_step(&st, &cfg, full, 60.0f);
    for (int z = 0; z < 3; z++) reach[z] = (double)sim_kiln_reading_c(&st, &cfg, z);
}

static void ok2_data_path(char *out, size_t n)
{
    const char *e = getenv("OK2_DATA");
    if (e) { snprintf(out, n, "%s", e); return; }
    snprintf(out, n, "%s", __FILE__);
    char *s = strrchr(out, '/'), *b = strrchr(out, '\\');
    if (b && (!s || b > s)) s = b;
    if (s) *s = '\0'; else strcpy(out, ".");
    size_t l = strlen(out);
    snprintf(out + l, n - l, "/../../../../docs/sim/data/ownerkiln/ownerkiln2_replay.csv");
}

int main(void)
{
    char path[1024];
    ok2_data_path(path, sizeof(path));
    if (!ok2_load(path, &s_data)) {
        printf("sim_ownerkiln2: cannot read the replay data %s\n", path);
        TEST_CHECK(false, "ownerkiln2: replay data readable");
        printf("sim_ownerkiln2: %d checks, %d failed\n", g_test_count, g_test_failures);
        return 1;
    }
    const ok2_data_t *D = &s_data;
    printf("sim_ownerkiln2: %d bins from %s (t %.0f .. %.0f s)\n", D->n, path, D->t[0], D->t[D->n - 1]);

    const sim_ownerkiln_params_t *qn = sim_ownerkiln2_params("nom");
    TEST_CHECK(qn != NULL && sim_ownerkiln2_params(NULL) == qn && sim_ownerkiln2_params("nominal") == qn, "ownerkiln2: the nominal bracket is the default and answers to nom / nominal");
    TEST_CHECK(sim_ownerkiln2_params("bogus") == NULL, "ownerkiln2: an unknown bracket is refused");
    TEST_CHECK(sim_ownerkiln_params_default()->xg950 == 0.0, "ownerkiln2: the first generation keeps xg950 off (its rows stay byte identical)");
    {   /* no bin may clip the reference heater */
        double worst = 0.0;
        for (int k = 0; k < D->n; k++) for (int z = 0; z < OK2_NZ; z++) { const double r = D->p[k][z] / ok2_ref_w(qn, z); if (r > worst) worst = r; }
        printf("sim_ownerkiln2: largest bin power / reference heater power = %.3f\n", worst);
        TEST_CHECK(worst <= 1.0 + 1e-6, "ownerkiln2: no replay bin exceeds the reference heater power (no clipping)");
    }
    static double sim[OK2_MAXN][OK2_NZ];
    TEST_CHECK(ok2_replay(qn, D, sim), "ownerkiln2: the replay ran to the end of the log");

    /* 1. the C plant against the Python replay */
    double pymax[3] = {0, 0, 0};
    for (int k = 0; k < D->n; k++) for (int z = 0; z < OK2_NZ; z++) { const double e = fabs(sim[k][z] - D->py[k][z]); if (e > pymax[z]) pymax[z] = e; }
    for (int z = 0; z < OK2_NZ; z++) {
        char msg[160];
        printf("PYMATCH %s max |C - Python| over %d bins: %.3f C\n", zn[z], D->n, pymax[z]);
        snprintf(msg, sizeof(msg), "ownerkiln2: C replay matches the Python replay within %.1f C every bin, zone %s", OK2_PY_MATCH_C, zn[z]);
        TEST_CHECK(pymax[z] <= OK2_PY_MATCH_C, msg);
    }

    /* 2. the absolute limits against the log, every bracket (the brackets differ only above 950 C and in the as-run loss law) */
    for (int b = 0; b < 4; b++) {
        const sim_ownerkiln_params_t *q = sim_ownerkiln2_params(k_br_name[b]);
        static double sb[OK2_MAXN][OK2_NZ];
        TEST_CHECK(ok2_replay(q, D, sb), "ownerkiln2: the bracket replay ran");
        ok2_stat_t s;
        ok2_stats(D, sb, &s);
        for (int z = 0; z < OK2_NZ; z++) {
            char msg[200];
            const double lr = b == 3 ? OK2_ABS_ASRUN_RMS : OK2_ABS_HEAT_RMS;
            printf("STAT %s heating %s n %d rms %.3f worst %.3f bias %+.3f\n", k_br_name[b], zn[z], s.n[0][z], s.rms[0][z], s.mx[0][z], s.bias[0][z]);
            TEST_CHECK(s.n[0][z] > 1000, "ownerkiln2: enough recorded bins in the heating phase");
            snprintf(msg, sizeof(msg), "ownerkiln2 ABSOLUTE: bracket %s heating zone %s RMS at most %.1f C", k_br_name[b], zn[z], lr);
            TEST_CHECK(s.rms[0][z] <= lr, msg);
            snprintf(msg, sizeof(msg), "ownerkiln2 ABSOLUTE: bracket %s heating zone %s worst error at most %.1f C", k_br_name[b], zn[z], OK2_ABS_HEAT_MAX);
            TEST_CHECK(s.mx[0][z] <= OK2_ABS_HEAT_MAX, msg);
            if (s.n[1][z] > 0) { /* the first minutes of cooling that the logger caught */
                snprintf(msg, sizeof(msg), "ownerkiln2 ABSOLUTE: bracket %s cooling zone %s worst error at most %.1f C", k_br_name[b], zn[z], OK2_ABS_COOL_MAX);
                TEST_CHECK(s.mx[1][z] <= OK2_ABS_COOL_MAX, msg);
            }
        }
    }

    /* 3. reach of the brackets (extrapolation above 950 C) against the Python reach, and the stated order */
    double reach[4][3];
    for (int b = 0; b < 4; b++) {
        ok2_full_power(sim_ownerkiln2_params(k_br_name[b]), reach[b]);
        double mn = 1e9;
        for (int z = 0; z < 3; z++) {
            char msg[160];
            if (reach[b][z] < mn) mn = reach[b][z];
            snprintf(msg, sizeof(msg), "ownerkiln2: bracket %s 30 h full-power reach zone %s within %.0f C of the Python reach", k_br_name[b], zn[z], OK2_REACH_PY_TOL_C);
            TEST_CHECK(fabs(reach[b][z] - k_py_reach[b][z]) <= OK2_REACH_PY_TOL_C, msg);
        }
        printf("REACH %s bottom/mid/top %.0f %.0f %.0f C (Python %.0f %.0f %.0f)\n", k_br_name[b], reach[b][0], reach[b][1], reach[b][2], k_py_reach[b][0], k_py_reach[b][1], k_py_reach[b][2]);
        const double lo = b == 0 ? OK2_LOW_REACH_LO_C : (b == 1 ? OK2_NOM_REACH_LO_C : (b == 2 ? OK2_HIGH_REACH_LO_C : OK2_ASRUN_REACH_LO_C));
        const double hi = b == 0 ? OK2_LOW_REACH_HI_C : (b == 1 ? OK2_NOM_REACH_HI_C : (b == 2 ? OK2_HIGH_REACH_HI_C : OK2_ASRUN_REACH_HI_C));
        TEST_CHECK(mn >= lo && mn <= hi, "ownerkiln2: the bracket's hottest-zone-minimum reach lies in its stated range");
    }
    TEST_CHECK(reach[0][0] > reach[1][0] && reach[1][0] > reach[2][0], "ownerkiln2: reach order low > nom > high");

    /* the 30 s implicit step against 1 s sub-steps of the same input (reported, bounded loosely) */
    {
        sim_kiln_cfg_t cfg;
        ok2_replay_cfg(qn, &cfg);
        sim_kiln_state_t st;
        sim_kiln_reset(&st, &cfg);
        double mx = 0.0;
        for (int k = 0; k < D->n; k++) {
            float d[OK2_NZ];
            for (int z = 0; z < OK2_NZ; z++) d[z] = (float)(D->p[k][z] / ok2_ref_w(qn, z));
            for (int s = 0; s < 30; s++) sim_kiln_step(&st, &cfg, d, 1.0f);
            for (int z = 0; z < OK2_NZ; z++) { const double e = fabs((double)sim_kiln_reading_c(&st, &cfg, z) - sim[k][z]); if (e > mx) mx = e; }
        }
        printf("DT max |30 s step - 1 s steps| %.3f C\n", mx);
        TEST_CHECK(mx <= 3.0, "ownerkiln2: the 30 s implicit step stays within 3 C of the 1 s step");
    }

    printf("sim_ownerkiln2: %d checks, %d failed\n", g_test_count, g_test_failures);
    return g_test_failures ? 1 : 0;
}
