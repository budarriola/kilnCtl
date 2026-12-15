// witness_tc -- see witness_tc.h.
#include "witness_tc.h"

#include <math.h>
#include <string.h>

double witness_tc_median(const double *v, int n)
{
    if (!v || n <= 0 || n > WITNESS_TC_MAX_ZONES) return NAN;
    double s[WITNESS_TC_MAX_ZONES];
    for (int i = 0; i < n; i++) s[i] = v[i];
    for (int i = 1; i < n; i++) { // insertion sort, n <= 8
        const double x = s[i];
        int j = i - 1;
        while (j >= 0 && s[j] > x) {
            s[j + 1] = s[j];
            j--;
        }
        s[j + 1] = x;
    }
    return (n & 1) ? s[n / 2] : 0.5 * (s[n / 2 - 1] + s[n / 2]);
}

static void flag(witness_tc_out_t *out, int i, unsigned reason, double excess)
{
    out->reason[i] |= reason;
    if (excess > out->excess_c[i]) out->excess_c[i] = excess;
}

void witness_tc_suspect(const witness_tc_zone_in_t *z, int n, double th_c, witness_tc_out_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!z || n <= 1) return;
    if (n > WITNESS_TC_MAX_ZONES) n = WITNESS_TC_MAX_ZONES;

    // This look: the bending zones.
    double b[WITNESS_TC_MAX_ZONES];
    int idx[WITNESS_TC_MAX_ZONES];
    int nb = 0;
    for (int i = 0; i < n; i++)
        if (z[i].kind == WITNESS_TC_BENT && isfinite(z[i].dt)) {
            b[nb] = z[i].dt;
            idx[nb++] = i;
        }
    if (nb >= 3) {
        const double med = witness_tc_median(b, nb); // self included
        for (int k = 0; k < nb; k++) {
            const double ex = b[k] - med;
            if (ex >= th_c) flag(out, idx[k], WITNESS_TC_REASON_BEHIND, ex);
            else if (-ex >= th_c) flag(out, idx[k], WITNESS_TC_REASON_AHEAD, -ex);
        }
    } else if (nb == 2) {
        const double d = fabs(b[0] - b[1]);
        if (d >= th_c) {
            out->zones_differ = true;
            out->differ_c = d;
        }
    }
    // All-Upright sets against the LARGEST offset of the bending zones, with at least two of them: beside a lone bending zone that is itself
    // the odd one out (a low reader) the healthy Upright zones must not be flagged, and with one reference nobody can tell which zone is odd.
    if (nb >= 2) {
        double med = b[0];
        for (int k = 1; k < nb; k++)
            if (b[k] > med) med = b[k];
        for (int i = 0; i < n; i++) {
            if (z[i].kind != WITNESS_TC_UPRIGHT_LB || !isfinite(z[i].dt)) continue;
            const double ex = z[i].dt - med;
            if (ex > 0.0 && ex >= 0.5 * th_c) flag(out, i, WITNESS_TC_REASON_UPRIGHT_LB, ex);
        }
    }
    // Across firings: learned offsets, at least three zones with a learned offset.
    double l[WITNESS_TC_MAX_ZONES];
    int li[WITNESS_TC_MAX_ZONES];
    int nl = 0;
    for (int i = 0; i < n; i++)
        if (z[i].has_learned && z[i].n_z >= 1 && isfinite(z[i].l_z)) {
            l[nl] = z[i].l_z;
            li[nl++] = i;
        }
    if (nl >= 3) {
        const double med = witness_tc_median(l, nl);
        for (int k = 0; k < nl; k++) {
            if (z[li[k]].n_z < WITNESS_TC_MIN_N) continue;
            const double ex = l[k] - med;
            if (ex >= th_c) flag(out, li[k], WITNESS_TC_REASON_LEARNED_BEHIND, ex);
            else if (-ex >= th_c) flag(out, li[k], WITNESS_TC_REASON_LEARNED_AHEAD, -ex);
        }
    }
    for (int i = 0; i < n; i++)
        if (out->reason[i]) out->mask |= 1u << i;
}
