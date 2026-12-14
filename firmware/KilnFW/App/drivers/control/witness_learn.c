// witness_learn -- see witness_learn.h (docs/WITNESS_CONE_PLAN.md sec 7.1).
#include "witness_learn.h"
#include "witness_cone.h"

#include <math.h>

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void witness_learn_step(const witness_learn_in_t *in, witness_learn_out_t *out)
{
    if (!isfinite(in->l_z0) || !isfinite(in->l_cur) || !isfinite(in->d)) {
        out->l_new = in->l_cur;
        out->changed = false;
        out->exceeds_soft = false;
        out->far = false;
        out->undo_value = in->l_cur;
        out->n_new = in->n_z;
        return;
    }
    const float step_lim = in->ramp_time ? WITNESS_LEARN_STEP_RAMP_C : WITNESS_LEARN_STEP_C;
    const float delta = in->d - in->l_z0;

    // Hard-limited result: what learn_big=1 allows.
    const float l_hard = clampf(in->l_z0 + delta, -WITNESS_DT_HARD_C, WITNESS_DT_HARD_C);

    // Soft-limited result. The 25 C total never forces a step larger than the step limit: when L_z0 is
    // already beyond 25 C (earlier confirmed big step) the bound is |L_z0|, so it cannot move further out.
    const float tot = fmaxf(WITNESS_LEARN_SOFT_C, fabsf(in->l_z0));
    float l_soft = in->l_z0 + clampf(delta, -step_lim, step_lim);
    l_soft = clampf(l_soft, -tot, tot);
    l_soft = clampf(l_soft, -WITNESS_DT_HARD_C, WITNESS_DT_HARD_C);

    out->l_new = in->learn_big ? l_hard : l_soft;
    out->exceeds_soft = fabsf(l_hard - l_soft) > 1e-4f;
    out->far = fabsf(in->d - in->l_cur) > WITNESS_LEARN_FAR_C && in->n_z >= 2;
    out->changed = fabsf(out->l_new - in->l_cur) > 1e-6f;
    out->undo_value = in->l_cur;
    out->n_new = in->first_update ? in->n_z + 1 : in->n_z;
}

double witness_learn_target_from_intervals(const double *lo, const double *hi, int n, double l_z0)
{
    if (!lo || !hi || n <= 0 || !isfinite(l_z0)) return l_z0;
    double ilo = -INFINITY, ihi = INFINITY;
    for (int i = 0; i < n; i++) {
        if (isnan(lo[i]) || isnan(hi[i]) || lo[i] > hi[i]) return l_z0; // bad interval: no learning change
        if (lo[i] > ilo) ilo = lo[i];
        if (hi[i] < ihi) ihi = hi[i];
    }
    if (ilo <= ihi) return witness_learn_target_interval(ilo, ihi, l_z0);
    return witness_learn_target_interval(lo[n - 1], hi[n - 1], l_z0);
}
