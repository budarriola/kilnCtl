// profile_executor_weak_release -- see the header. Pure.
#include "profile_executor_weak_release.h"

#include <math.h>
#include <string.h>

float wzr_pick_offset(bool own_ok, float own_c, const float *obs, int nobs, bool learned_ok, float learned_c,
                      wzr_offset_src_t *src_out)
{
    wzr_offset_src_t dummy;
    if (!src_out) src_out = &dummy;
    if (own_ok && isfinite(own_c)) {
        *src_out = WZR_SRC_OWN;
        return own_c;
    }
    float v[WZR_MAX_ZONES + 1];
    int m = 0;
    for (int i = 0; obs && i < nobs && m < (int)(sizeof v / sizeof v[0]); i++) {
        if (isfinite(obs[i])) v[m++] = obs[i];
    }
    if (m > 0) {
        for (int i = 1; i < m; i++) {
            float x = v[i];
            int j = i - 1;
            while (j >= 0 && v[j] > x) {
                v[j + 1] = v[j];
                j--;
            }
            v[j + 1] = x;
        }
        *src_out = WZR_SRC_MEDIAN;
        return (m % 2) ? v[m / 2] : 0.5f * (v[m / 2 - 1] + v[m / 2]);
    }
    if (learned_ok && isfinite(learned_c)) {
        *src_out = WZR_SRC_LEARNED;
        return learned_c;
    }
    *src_out = WZR_SRC_ASSUMED;
    return WZR_ASSUMED_LAG_C;
}

void wzr_reset(wzr_state_t *st)
{
    memset(st, 0, sizeof *st);
    st->rel_e = NAN;
    st->rel_s = NAN;
}

bool wzr_advance(wzr_state_t *st, bool held, float dt_s, bool stretch_on, float cap_s)
{
    if (!held || !(dt_s > 0.0f)) return false;
    st->held_s += dt_s;
    st->since_eval_s += dt_s;
    if (stretch_on && st->held_s >= cap_s) return true;
    if (st->held_s >= WZR_EVAL_PERIOD_S && st->since_eval_s >= WZR_EVAL_PERIOD_S) {
        st->since_eval_s = 0.0f;
        return true;
    }
    return false;
}

wzr_reason_t wzr_decide(const wzr_state_t *st, const wzr_decide_in_t *in)
{
    if (in->stretch_on && st->held_s >= in->cap_s) return WZR_CAP;
    if (!in->e_valid || !isfinite(in->e)) return WZR_NONE;
    if (in->e >= WZR_BACKSTOP_EXCESS_F) return WZR_BACKSTOP;
    if (in->stretch_on && in->s_valid && isfinite(in->s) && in->e > 0.0 && in->e >= in->s) return WZR_EQUAL_MISS;
    return WZR_NONE;
}

void wzr_commit(wzr_state_t *st, wzr_reason_t reason, uint8_t mask, double e, double s, bool e_valid, bool s_valid)
{
    st->released = true;
    st->reason = reason;
    st->rel_mask |= mask;
    st->last_mask = mask;
    if (st->n_rel < 255) st->n_rel++;
    st->rel_held_s = st->held_s;
    st->held_s = 0.0f; // a later weak zone starts its own hold-back clock
    st->since_eval_s = 0.0f;
    st->rel_e = e_valid ? (float)e : NAN;
    st->rel_s = s_valid ? (float)s : NAN;
}

double wzr_k_per_h(int cone, double temp_c)
{
    if (cone < 0 || cone >= HEATWORK_KINETICS_COUNT || !(temp_c >= HEATWORK_MIN_TEMP_C)) return 0.0;
    return exp(HEATWORK_KINETICS[cone].ln_a_per_hr -
               HEATWORK_KINETICS[cone].e_j_mol / (HEATWORK_R_J_MOL_K * (temp_c + HEATWORK_C_TO_K)));
}

static uint32_t seg_key(const witness_seg_t *s, int n)
{
    uint32_t h = 2166136261u ^ (uint32_t)n;
    for (int i = 0; i < n; i++) {
        const float v[3] = {s[i].target_c, s[i].rate_c_hr, s[i].hold_min};
        for (int k = 0; k < 3; k++) {
            uint32_t b;
            memcpy(&b, &v[k], sizeof b);
            h = (h ^ b) * 16777619u;
        }
    }
    return h | 1u;
}

bool wzr_cone_cache_refresh(wzr_cone_cache_t *c, const witness_seg_t *full, int n)
{
    const uint32_t key = seg_key(full, n);
    if (c->key == key) return c->valid;
    c->key = key;
    c->valid = false;
    c->glim = NAN;
    if (n <= 0 || !witness_select_cone_set(full, n, 60.0f, &c->set)) return false;
    c->glim = witness_guard_limit_f(c->set.firing, c->set.guard);
    c->valid = isfinite(c->glim);
    return c->valid;
}

void wzr_forecast(const wzr_fc_in_t *in, double *e_out, bool *e_valid, double *s_out, bool *s_valid)
{
    double e = 0.0, s = 0.0;
    bool any_h = false, any_w = false, e_ok = true, s_ok = true;
    *e_out = 0.0;
    *s_out = 0.0;
    *e_valid = false;
    *s_valid = false;
    if (!in->cones || !in->cones->valid || in->n <= 0) return;
    const int firing = in->cones->set.firing, guard = in->cones->set.guard;
    for (int z = 0; z < in->n_zones && z < WZR_MAX_ZONES; z++) {
        if (!in->participates[z] || !in->hw[z]) continue;
        const float dT = in->dt_c[z];
        if (!in->weak[z]) {
            witness_fc_in_t f;
            memset(&f, 0, sizeof f);
            f.seg = in->seg;
            f.n = in->n;
            f.start_c = in->actual_c[z];
            f.peak_idx = in->peak_idx;
            f.dwelling_peak = in->dwelling;
            f.peak_hold_min = in->peak_hold_min;
            f.fast_rate_c_hr = 60.0f;
            const double fg = witness_forecast_f(guard, in->hw[z]->f[guard], in->hw[z]->s[guard], dT, &f);
            if (!isfinite(fg)) {
                e_ok = false;
                continue;
            }
            any_h = true;
            if (fg - in->cones->glim > e) e = fg - in->cones->glim;
        } else {
            const double t0 = in->actual_c[z];
            if (!isfinite(t0)) {
                s_ok = false;
                continue;
            }
            double f = in->hw[z]->f[firing];
            if (dT != 0.0f && f > 0.0) f = witness_f_at_offset(f, in->hw[z]->s[firing], HEATWORK_KINETICS[firing].e_j_mol, dT);
            if (!isfinite(f)) {
                s_ok = false;
                continue;
            }
            f += wzr_k_per_h(firing, t0 - dT) * in->dur_s / 3600.0;
            any_w = true;
            if (1.0 - f > s) s = 1.0 - f;
        }
    }
    *e_out = e;
    *s_out = s;
    // A healthy zone whose forecast failed is skipped: the max over the valid zones is a LOWER bound of E, so the
    // backstop (E >= 1) stays sound and the equal-miss rule errs toward keep-together.
    (void)e_ok;
    *e_valid = any_h;
    *s_valid = any_w && s_ok;
}
