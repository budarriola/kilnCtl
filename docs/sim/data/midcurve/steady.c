/* MIDCURVE: true steady-state heat of the ownerkiln3 plant with all three readings at T. Host simulation only.
 * Build: cl /I<App/test> steady.c (includes sim_plant.c and sim_kiln_presets.c; see build_steady.ps1). usage: steady <bracket> T1 T2 ...
 * Output per T: duties u0 u1 u2 (relay on-fraction), heater power W per zone, total W, coupling matrix G_ij = d reading_i / d duty_j. */
#include "sim_plant.c"
#include "sim_kiln_presets.c"
#include <stdio.h>
#include <stdlib.h>
static sim_kiln_cfg_t C;
static bool rd(const double *u, double *r, double *pw)
{
    float d[3] = {(float)u[0], (float)u[1], (float)u[2]}, rr[3];
    if (!sim_kiln_steady_state(&C, NULL, d, NULL, rr)) return false;
    for (int i = 0; i < 3; i++) r[i] = rr[i];
    if (pw) {
        sim_kiln_state_t st; memset(&st, 0, sizeof(st)); st.supply_mult = 1.0f;
        for (int n = 0; n < SIM_OK4_N; n++) st.ok4_t[n] = 0;
        sim_kiln_state_t t; memset(&t, 0, sizeof(t)); t.supply_mult = 1.0f;
        for (int i = 0; i < 3; i++) t.weak_fraction[i] = 1.0f;
        for (int n = 0; n < SIM_OK4_N; n++) t.ok4_t[n] = C.zone[0].plant.ambient_c;
        ok4_relax(&t, &C, d);
        ok4_power(&t, &C, d, pw);
    }
    return true;
}
int main(int argc, char **argv)
{
    const sim_ownerkiln_params_t *q = sim_ownerkiln3_params(argv[1]);
    if (!q || !sim_kiln_preset_ownerkiln_from(q, &C)) { puts("preset failed"); return 1; }
    const double ps = getenv("PSCALE") ? atof(getenv("PSCALE")) : 1.0; /* power scale: duties printed are x ps (a duty above 1 = the kiln cannot hold T) */
    for (int z = 0; z < 3; z++) C.zone[z].plant.heater_power_w *= (float)ps;
    for (int a = 2; a < argc; a++) {
        double T = atof(argv[a]), u[3] = {0.3, 0.3, 0.3}, r[3], pw[3];
        for (int it = 0; it < 30; it++) {
            if (!rd(u, r, NULL)) { puts("no converge"); break; }
            double e[3] = {T - r[0], T - r[1], T - r[2]}, m = fmax(fabs(e[0]), fmax(fabs(e[1]), fabs(e[2])));
            if (m < 0.02) break;
            double G[3][3];
            for (int j = 0; j < 3; j++) { double u2[3] = {u[0], u[1], u[2]}, r2[3]; double h = 0.01; u2[j] += h; rd(u2, r2, NULL); for (int i = 0; i < 3; i++) G[i][j] = (r2[i] - r[i]) / h; }
            /* solve G dx = e */
            double M[3][4]; for (int i = 0; i < 3; i++) { for (int j = 0; j < 3; j++) M[i][j] = G[i][j]; M[i][3] = e[i]; }
            for (int c = 0; c < 3; c++) { int p = c; for (int i = c + 1; i < 3; i++) if (fabs(M[i][c]) > fabs(M[p][c])) p = i; for (int j = 0; j < 4; j++) { double t = M[c][j]; M[c][j] = M[p][j]; M[p][j] = t; }
                for (int i = 0; i < 3; i++) if (i != c) { double f = M[i][c] / M[c][c]; for (int j = c; j < 4; j++) M[i][j] -= f * M[c][j]; } }
            for (int i = 0; i < 3; i++) u[i] += M[i][3] / M[i][i];
        }
        rd(u, r, pw);
        double G[3][3];
        for (int j = 0; j < 3; j++) { double u2[3] = {u[0], u[1], u[2]}, r2[3]; u2[j] += 0.01; rd(u2, r2, NULL); for (int i = 0; i < 3; i++) G[i][j] = (r2[i] - r[i]) / 0.01; }
        printf("T %.1f read %.2f %.2f %.2f duty %.4f %.4f %.4f pW %.0f %.0f %.0f tot %.0f G %.0f %.0f %.0f / %.0f %.0f %.0f / %.0f %.0f %.0f\n", T, r[0], r[1], r[2], u[0] * ps, u[1] * ps, u[2] * ps, pw[0], pw[1], pw[2], pw[0] + pw[1] + pw[2],
               G[0][0] / ps, G[0][1] / ps, G[0][2] / ps, G[1][0] / ps, G[1][1] / ps, G[1][2] / ps, G[2][0] / ps, G[2][1] / ps, G[2][2] / ps);
    }
    return 0;
}
