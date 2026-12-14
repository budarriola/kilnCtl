// witness_hotstart -- see witness_hotstart.h (docs/WITNESS_CONE_PLAN.md sec 3.6).
#include "witness_hotstart.h"

#include <math.h>

#include "heatwork_estimator.h"

bool witness_hot_start_decide(bool warm_started, bool live_edit_copy, bool prev_unfinished,
                              const float *first_reading_c, int n)
{
    if (warm_started || live_edit_copy || prev_unfinished) return true;
    if (!first_reading_c) return false;
    for (int i = 0; i < n; i++)
        if (isfinite(first_reading_c[i]) && witness_reading_is_hot_start(first_reading_c[i])) return true;
    return false;
}

witness_anchor_state_t witness_anchor_state(bool hot_start, bool set_anchored)
{
    if (!hot_start) return WITNESS_ANCHOR_NA;
    return set_anchored ? WITNESS_ANCHORED : WITNESS_UNANCHORED;
}

bool witness_set_may_correct(witness_anchor_state_t st) { return st != WITNESS_UNANCHORED; }

bool witness_anchor_add(int cone, double tx_min, double mean_c, double *f, double *s)
{
    if (cone < 0 || cone >= HEATWORK_KINETICS_COUNT || !f || !s || !isfinite(tx_min) || tx_min < 0.0 ||
        !isfinite(mean_c) || mean_c <= 0.0 || !isfinite(*f) || !isfinite(*s))
        return false;
    const double t_k = mean_c + HEATWORK_C_TO_K;
    const double e = HEATWORK_KINETICS[cone].e_j_mol;
    const double k = exp(HEATWORK_KINETICS[cone].ln_a_per_hr - e / (HEATWORK_R_J_MOL_K * t_k));
    const double h = tx_min / 60.0;
    *f += k * h;
    *s += k * e / (HEATWORK_R_J_MOL_K * t_k * t_k) * h;
    return true;
}

static const double K_LO[4] = {0.0, WITNESS_F_STARTING, WITNESS_F_HALF, WITNESS_F_DOWN};

// F of the anchored cone after tx minutes, at offset dt.
static double f_anchored(const witness_cone_fit_t *ft, double tx, double mean_c, double dt)
{
    double f = ft->f, s = ft->s;
    if (!witness_anchor_add(ft->cone, tx, mean_c, &f, &s)) return NAN;
    return witness_f_at_offset(f, s, HEATWORK_KINETICS[ft->cone].e_j_mol, dt);
}

// Least tx in [0, TX_MAX] with F(tx, dt) >= f_th (bisection; F nondecreasing in tx). 0 if already there,
// INFINITY if unreachable by TX_MAX.
static double tx_reaching(const witness_cone_fit_t *ft, double f_th, double mean_c, double dt)
{
    if (f_anchored(ft, 0.0, mean_c, dt) >= f_th) return 0.0;
    double hi = WITNESS_TX_MAX_MIN;
    if (!(f_anchored(ft, hi, mean_c, dt) >= f_th)) return INFINITY;
    double lo = 0.0;
    for (int i = 0; i < 30; i++) {
        const double mid = 0.5 * (lo + hi);
        if (f_anchored(ft, mid, mean_c, dt) >= f_th) hi = mid;
        else lo = mid;
    }
    return hi;
}

void witness_anchor_solve(const witness_cone_fit_t fit[WITNESS_SET_CONES],
                          const witness_state_t states[WITNESS_SET_CONES], double d0, double mean_c,
                          witness_tx_result_t *out)
{
    if (!out) return;
    out->status = WITNESS_TX_BAD_INPUT;
    out->tx_lo_min = 0.0;
    out->tx_hi_min = INFINITY;
    out->tx_min = 0.0;
    if (!fit || !states || !isfinite(d0) || !isfinite(mean_c) || mean_c <= 0.0) return;
    for (int i = 0; i < WITNESS_SET_CONES; i++)
        if (fit[i].cone < 0 || fit[i].cone >= HEATWORK_KINETICS_COUNT || (int)states[i] < 0 ||
            (int)states[i] > WITNESS_DOWN || !isfinite(fit[i].f) || !isfinite(fit[i].s))
            return;
    for (int i = 1; i < WITNESS_SET_CONES; i++) {
        if (states[i] > states[i - 1]) {
            out->status = WITNESS_TX_ORDER;
            return;
        }
    }
    double lo = 0.0, hi = INFINITY;
    bool any_bent = false;
    for (int i = 0; i < WITNESS_SET_CONES; i++) {
        if (states[i] != WITNESS_UPRIGHT) {
            any_bent = true;
            // F >= f_lo must hold: most generous (hottest) reading is d0 - widen.
            const double b = tx_reaching(&fit[i], K_LO[states[i]], mean_c, d0 - WITNESS_OBS_WIDEN_C);
            if (!isfinite(b)) { out->status = WITNESS_TX_CONTRADICTION; return; }
            if (b > lo) lo = b;
        }
        if (states[i] != WITNESS_DOWN) {
            // F < f_hi must hold: most generous (coldest) reading is d0 + widen.
            const double b = tx_reaching(&fit[i], K_LO[states[i] + 1], mean_c, d0 + WITNESS_OBS_WIDEN_C);
            if (b < hi) hi = b;
        }
    }
    out->tx_lo_min = lo;
    out->tx_hi_min = hi;
    if (lo > hi) { out->status = WITNESS_TX_CONTRADICTION; return; }
    if (!any_bent) { out->status = WITNESS_TX_LOOK_AGAIN; return; } // only an upper bound
    out->tx_min = isfinite(hi) ? 0.5 * (lo + hi) : lo;
    out->status = WITNESS_TX_OK;
}

witness_apply_gate_t witness_apply_gate(bool hot_start, int n, const bool in_request[], const bool anchored[],
                                        const bool drives[])
{
    witness_apply_gate_t g = {false, true, true, true, false};
    if (!hot_start) return g;
    bool closed = !in_request || !anchored || !drives || n <= 0;
    for (int i = 0; !closed && i < n && i < WITNESS_SETS_MAX; i++)
        if ((in_request[i] || drives[i]) && !anchored[i]) closed = true;
    if (closed) {
        g.anchoring_only = true;
        g.allow_hold_change = false;
        g.allow_trim = false;
        g.allow_learn = false;
        g.preview_record_first = true;
    }
    return g;
}

double witness_cap_tx_min(bool hot_start, bool zone_set_anchored, double zone_tx_min, int n_sets,
                          const bool anchored[], const double tx_min[])
{
    if (!hot_start) return 0.0;
    if (zone_set_anchored) return (isfinite(zone_tx_min) && zone_tx_min > 0.0) ? zone_tx_min : 0.0;
    double m = 0.0;
    bool any = false;
    if (anchored && tx_min)
        for (int i = 0; i < n_sets && i < WITNESS_SETS_MAX; i++)
            if (anchored[i]) {
                any = true;
                if (isfinite(tx_min[i]) && tx_min[i] > m) m = tx_min[i];
            }
    return any ? m : (double)NAN;
}
