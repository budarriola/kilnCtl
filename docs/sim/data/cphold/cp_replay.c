/* cp_replay -- replays a recorded checkpoint hold (10 s delivered-duty samples per zone) through the production fit
 * (aaz_exp_fit, aaz_exp_fit_converged_with) with the production convergence rule of the engine: first check at AZ_CP_HOLD_MIN_S,
 * then once a minute, all zones fitted, converged when every zone has u_inf(first n-60) within 2 % of u_inf(all n) and n*10 >= 2*tau.
 * usage: cp_replay hold.csv [tol] [mode] [min_s]  (mode as the prototype: 0 today, 1 abs floor 0.01, 3 decision based, 4 = 3 or 1)   (columns t_s,u_bottom,u_mid,u_top,...)
 * Prints per zone and per minute: n, u_inf, tau, at_edge, dev of the n-60 fit, and the two conditions. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "autotune_allzones_ident.h"
int main(int argc, char **argv)
{
    static double u[3][400];
    int n = 0;
    FILE *f = fopen(argv[1], "r");
    char ln[512];
    const double tol = argc > 2 ? atof(argv[2]) : 0.02;
    const int mode = argc > 3 ? atoi(argv[3]) : 0;
    const int min_m = argc > 4 ? atoi(argv[4]) / 60 : 20;
    if (!f || !fgets(ln, sizeof ln, f)) return 1;
    while (fgets(ln, sizeof ln, f) && n < 400) {
        double t, a, b, c;
        if (sscanf(ln, "%lf,%lf,%lf,%lf", &t, &a, &b, &c) == 4) { u[0][n] = a; u[1][n] = b; u[2][n] = c; n++; }
    }
    aaz_exp_fit_t fin[3];
    for (int k = 0; k < 3; k++) aaz_exp_fit(u[k], n, 10.0, 0.0, &fin[k]);
    printf("final n=%d (%.1f min): u_inf %.4f %.4f %.4f tau_s %.0f %.0f %.0f\n", n, n / 6.0, fin[0].u_inf, fin[1].u_inf, fin[2].u_inf, fin[0].tau_s, fin[1].tau_s, fin[2].tau_s);
    printf("min,zone,u_inf,tau_s,edge,u_inf_lag60,rel_dev,conv2pct,tau2x,err_to_final\n");
    int first_all = -1;
    for (int m = min_m; m * 6 <= n; m++) {
        int nn = m * 6, allc = 1;
        for (int k = 0; k < 3; k++) {
            aaz_exp_fit_t full, a;
            aaz_exp_fit(u[k], nn, 10.0, 0.0, &full);
            aaz_exp_fit(u[k], nn - 60, 10.0, 0.0, &a);
            int c1 = aaz_exp_fit_converged_with(u[k], nn, 60, 10.0, tol, &full);
            int c2 = (double)nn * 10.0 >= 2.0 * full.tau_s;
            if (!c1 && mode == 5 && nn >= 120) {
                double m1 = 0.0, m2 = 0.0;
                for (int j = 0; j < 60; j++) { m1 += u[k][nn - 120 + j]; m2 += u[k][nn - 60 + j]; }
                const double tt = full.tau_s < 600.0 ? 600.0 : full.tau_s > 2400.0 ? 2400.0 : full.tau_s;
                c1 = fabs(m1 - m2) / 60.0 * (tt / 600.0) <= 0.015 && !full.at_edge;
                c2 = 1;
            }
            if (!c1 && mode == 6 && nn >= 68 && (double)nn * 10.0 >= 1.5 * full.tau_s && !full.at_edge) {
                aaz_exp_fit_t a5, a10;
                aaz_exp_fit(u[k], nn - 30, 10.0, 0.0, &a5); aaz_exp_fit(u[k], nn - 60, 10.0, 0.0, &a10);
                c1 = !a5.at_edge && !a10.at_edge && fabs(a5.u_inf - full.u_inf) <= 0.02 && fabs(a10.u_inf - full.u_inf) <= 0.04 && fabs(full.u_inf - 0.85) > 0.10;
                c2 = 1;
            }
            if (!c1 && mode && mode != 5 && mode != 6 && c2 && !full.at_edge && !a.at_edge) {
                const double dev = fabs(a.u_inf - full.u_inf);
                const int abs_ok = dev <= fmax(0.02 * fabs(full.u_inf), 0.01);
                const double err = 3.0 * fmax(dev, 0.005);
                const int dec_ok = err <= 0.03 && fabs(full.u_inf - 0.85) > err + 0.05;
                c1 = (mode == 1) ? abs_ok : (mode == 3) ? dec_ok : (mode == 4) ? (dec_ok || abs_ok) : 0;
            }
            if (!(c1 && c2)) allc = 0;
            printf("%d,%d,%.4f,%.0f,%d,%.4f,%.4f,%d,%d,%.4f\n", m, k, full.u_inf, full.tau_s, full.at_edge, a.u_inf, fabs(a.u_inf - full.u_inf) / fabs(full.u_inf), c1, c2, full.u_inf - fin[k].u_inf);
        }
        if (allc && first_all < 0) first_all = m;
    }
    printf("first minute all zones converged (tol %.3f): %d\n", tol, first_all);
    return 0;
}
