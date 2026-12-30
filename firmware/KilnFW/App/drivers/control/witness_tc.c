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
    const bool ahead = (reason & (WITNESS_TC_REASON_AHEAD | WITNESS_TC_REASON_LEARNED_AHEAD)) != 0;
    double *e = ahead ? &out->excess_ahead_c[i] : &out->excess_behind_c[i];
    if (excess > *e) *e = excess;
}

void witness_tc_suspect(const witness_tc_zone_in_t *z, int n, double th_c, witness_tc_out_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!z || n <= 1 || !(th_c > 0.0)) return; // a non-positive or NaN threshold would flag every zone
    if (n > WITNESS_TC_MAX_ZONES) n = WITNESS_TC_MAX_ZONES;

    // This look: the bending zones (b[], offsets) and, for the AHEAD lower-bound path, every observed zone with the Upright ones at dt_lo (a[]).
    double b[WITNESS_TC_MAX_ZONES], a[WITNESS_TC_MAX_ZONES];
    int idx[WITNESS_TC_MAX_ZONES];
    int nb = 0, na = 0, nu = 0;
    for (int i = 0; i < n; i++) {
        if (!isfinite(z[i].dt)) continue;
        if (z[i].kind == WITNESS_TC_BENT) {
            b[nb] = z[i].dt;
            idx[nb++] = i;
            a[na++] = z[i].dt;
        } else if (z[i].kind == WITNESS_TC_UPRIGHT_LB) {
            a[na++] = z[i].dt;
            nu++;
        }
    }
    // Candidate flags of the bending zones, decided together (the even-split rule below may withdraw them all).
    unsigned cand_reason[WITNESS_TC_MAX_ZONES] = {0};
    double cand_ex[WITNESS_TC_MAX_ZONES] = {0};
    int nflag = 0;
    if (nb >= 3) {
        const double med = witness_tc_median(b, nb); // self included
        for (int k = 0; k < nb; k++) {
            const double ex = b[k] - med;
            if (ex >= th_c) cand_reason[idx[k]] = WITNESS_TC_REASON_BEHIND, cand_ex[idx[k]] = ex;
            else if (-ex >= th_c) cand_reason[idx[k]] = WITNESS_TC_REASON_AHEAD, cand_ex[idx[k]] = -ex;
        }
    }
    // AHEAD against a LOWER BOUND of the median: the Upright zones enter at dt_lo (their true offset is at least that, and the median is monotone,
    // so the true median is >= this one). Needs three observed zones, at least one of them Upright; this is the mirror of the all-Upright BEHIND rule.
    if (na >= 3 && nu >= 1) {
        const double mlo = witness_tc_median(a, na);
        for (int k = 0; k < nb; k++) {
            if (cand_reason[idx[k]]) continue;
            const double ex = mlo - b[k];
            if (ex >= th_c) cand_reason[idx[k]] = WITNESS_TC_REASON_AHEAD, cand_ex[idx[k]] = ex;
        }
    }
    for (int k = 0; k < nb; k++)
        if (cand_reason[idx[k]]) nflag++;
    if (na >= 3 && 2 * nflag >= na) { // an even split (or worse): no zone is the odd one out
        double lo = a[0], hi = a[0];
        for (int k = 1; k < na; k++) {
            if (a[k] < lo) lo = a[k];
            if (a[k] > hi) hi = a[k];
        }
        out->zones_differ = true;
        out->differ_c = hi - lo;
    } else {
        for (int k = 0; k < nb; k++)
            if (cand_reason[idx[k]]) flag(out, idx[k], cand_reason[idx[k]], cand_ex[idx[k]]);
        if (nb == 2 && na == 2) {
            const double d = fabs(b[0] - b[1]);
            if (d >= th_c) {
                out->zones_differ = true;
                out->differ_c = d;
            }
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

// Decision 68: the min2 latch. Only BEHIND / UPRIGHT_LB; AHEAD and the learned reasons never; nothing when zones_differ.
unsigned witness_tc_behind_mask(const witness_tc_out_t *o)
{
    if (!o || o->zones_differ) return 0u;
    unsigned m = 0u;
    for (int i = 0; i < WITNESS_TC_MAX_ZONES; i++)
        if (o->reason[i] & (WITNESS_TC_REASON_BEHIND | WITNESS_TC_REASON_UPRIGHT_LB)) m |= 1u << i;
    return m;
}

// Decision 68 (e2): zone z is an all-Upright lower-bound driver at this look (UPRIGHT_LB, not zones_differ).
bool witness_tc_lb_driver(const witness_tc_out_t *o, int z)
{
    if (!o || o->zones_differ || z < 0 || z >= WITNESS_TC_MAX_ZONES) return false;
    return (o->reason[z] & WITNESS_TC_REASON_UPRIGHT_LB) != 0u;
}

// Decision 68 (M1): zone z is flagged AHEAD at this look (not zones_differ): never raised.
bool witness_tc_ahead(const witness_tc_out_t *o, int z)
{
    if (!o || o->zones_differ || z < 0 || z >= WITNESS_TC_MAX_ZONES) return false;
    return (o->reason[z] & WITNESS_TC_REASON_AHEAD) != 0u;
}

// Decision 68 (d): this look's lag of a zone flagged BEHIND, AHEAD or UPRIGHT_LB (not zones_differ): max(excess_behind, excess_ahead).
bool witness_tc_step_lag(const witness_tc_out_t *o, int z, double *lag_c)
{
    if (!o || o->zones_differ || z < 0 || z >= WITNESS_TC_MAX_ZONES) return false;
    if (!(o->reason[z] & (WITNESS_TC_REASON_BEHIND | WITNESS_TC_REASON_AHEAD | WITNESS_TC_REASON_UPRIGHT_LB))) return false;
    if (lag_c) *lag_c = o->excess_behind_c[z] > o->excess_ahead_c[z] ? o->excess_behind_c[z] : o->excess_ahead_c[z];
    return true;
}
