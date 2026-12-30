// profile_executor_weak_release -- see the header. Pure.
#include "profile_executor_weak_release.h"

#include <math.h>
#include <string.h>

/* Cost: one wzr_k_per_h (an exp) per WZR_COOL_NODE_C of (t0_c - floor_c) plus one: the floor is the plan peak - 150 C at the lowest, so a reading at most about 50 C above the peak is at most
 * about 9 exp per zone (was 100 with a 2 C midpoint sum, 6.2 us a forecast on the host). Between two nodes ln k is taken linear (k is a decaying exponential there): the integral of
 * k over dx is (ka - kb) dx / ln(ka/kb), exact for that shape; docs/sim/ENDRULE2_STUDY.md L7 compares it with the 2 C sum (test_weak_release pins it within 0.001 cone). */
double wzr_cool_work_f(int cone, double t0_c, double rate_c_hr, double floor_c, double dt_c)
{
    if (!isfinite(t0_c) || !(rate_c_hr > 0.0) || !(t0_c > floor_c)) return 0.0;
    const int n = (int)ceil((t0_c - floor_c) / WZR_COOL_NODE_C);
    const double dx = (t0_c - floor_c) / (double)n;
    double sum = 0.0, ka = wzr_k_per_h(cone, t0_c - dt_c);
    for (int i = 1; i <= n; i++) {
        const double kb = wzr_k_per_h(cone, t0_c - dx * (double)i - dt_c);
        const double r = (ka > 0.0 && kb > 0.0 && fabs(ka - kb) > 1.0e-9 * ka) ? (ka - kb) / log(ka / kb) : (ka > kb ? ka : kb);
        sum += r * dx / rate_c_hr;
        ka = kb;
    }
    return sum;
}

double wzr_cool_trail_s(double lag_s)
{
    /* a zone follows a falling setpoint late by about the dead time plus the closed-loop time constant: WZR_COOL_TRAIL_LAG_MUL times its stored dead time (measured, docs/sim/ENDRULE2_STUDY.md) */
    return (isfinite(lag_s) && lag_s > 0.0) ? lag_s * WZR_COOL_TRAIL_LAG_MUL : WZR_COOL_TRAIL_DEFAULT_S;
}

double wzr_cool_forecast_f(int cone, double reading_c, double rate_c_hr, double floor_c, double dt_c, double tau_s, double lag_s)
{
    if (!isfinite(reading_c)) return 0.0;
    /* The zone stays near its current reading for the trail time (it follows a falling setpoint late), then follows the cool down from the reading. The trail is never longer than the
     * time the setpoint needs to fall WZR_COOL_TRAIL_MAX_C: a setpoint no zone can follow (the free coast, the larger work below, takes over). */
    double trail_s = wzr_cool_trail_s(lag_s);
    if (rate_c_hr > 0.0 && trail_s > WZR_COOL_TRAIL_MAX_C / rate_c_hr * 3600.0) trail_s = WZR_COOL_TRAIL_MAX_C / rate_c_hr * 3600.0;
    const double trail_w = (rate_c_hr > 0.0 && reading_c > floor_c) ? wzr_k_per_h(cone, reading_c - dt_c) * trail_s / 3600.0 : 0.0;
    const double w = trail_w + wzr_cool_work_f(cone, reading_c, rate_c_hr, floor_c, dt_c);
    /* A cool faster than the zone's own coast: the zone trails the setpoint (trail_w), then can only coast: the work is the trail plus the coast, not the larger of the two (the
     * larger alone ended a fast x1.5 FSCG1 at E +0.27 with the lead finishing +0.37, docs/sim/ENDRULE2_STUDY.md MED-3). */
    const double c = trail_w + wzr_coast_f(cone, reading_c, tau_s);
    return w > c ? w : c;
}

double wzr_hold_work_f(int cone, double hold_c, double dt_c, double hold_min)
{
    if (!isfinite(hold_c) || !(hold_min > 0.0)) return 0.0;
    return wzr_k_per_h(cone, hold_c - dt_c) * hold_min / 60.0;
}

static witness_seg_t s_wzr_plan[WZR_MAX_SEGS]; /* plan copy through the programmed cool (executor task only; .bss) */

float wzr_cool_end_c(float peak_c, float cool_target_c)
{
    const float floor_c = peak_c - WZR_COOL_FLOOR_BELOW_PEAK_C;
    return cool_target_c > floor_c ? cool_target_c : floor_c;
}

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
    /* Redundant by construction (equal miss needs E >= S >= 0, the backstop E >= 0.30) but kept as the documented intent: a lead short of the plan never ends the heating. */
    if (in->e < 0.0) return WZR_NONE; /* the leads are short of the plan: never end the heating */
    if (in->e >= WZR_BACKSTOP_EXCESS_CONE) return WZR_BACKSTOP;
    if (in->e_lag_only) return WZR_NONE; /* HOLDCAP: the hottest laggard against itself is no equal miss */
    if (in->s_valid && isfinite(in->s) && in->e >= in->s) return WZR_EQUAL_MISS;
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
    for (uint8_t zi = 0; zi < WZR_MAX_ZONES; zi++) {
        if (mask & (1u << zi)) { const float m = st->held_s / 60.0f + 0.5f; st->held_min_z[zi] = (m >= 65535.0f) ? 65535u : (m > 0.0f ? (uint16_t)m : 0u); } /* WZNOTE */
    }
    st->held_s = 0.0f; // a later weak zone starts its own hold-back clock
    st->since_eval_s = 0.0f;
    st->rel_e = e_valid ? (float)e : NAN;
    st->rel_s = s_valid ? (float)s : NAN;
}

void wzr_record_short(wzr_state_t *st, uint8_t zi, float short_c)
{
    if (zi >= WZR_MAX_ZONES) return;
    st->short_c[zi] = (isfinite(short_c) && short_c > 0.0f) ? (int16_t)(short_c > 30000.0f ? 30000 : short_c + 0.5f) : 0;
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

// ln F of the firing cone between its own chart point and the next hotter (guard) cone's, on the fixed 60 C/hr reference ramp
// (the witness_guard_limit_f reference): one cone of heat work, in the ln F scale this module compares on. 0 when unavailable.
double wzr_ln_per_cone(int firing, int guard)
{
    witness_seg_t sg = {.target_c = 2000.0f, .rate_c_hr = 60.0f, .hold_min = 0.0f};
    witness_fc_in_t in = {.seg = &sg, .n = 1, .start_c = 20.0f, .peak_idx = 0, .peak_hold_min = 0.0f};
    const double t_s = witness_time_to_f_s(guard, 0.0, 0.0, 0.0, &in, WITNESS_F_DOWN);
    if (!(t_s >= 0.0) || !isfinite(t_s)) return 0.0;
    sg.target_c = (float)(20.0 + 60.0 * t_s / 3600.0);
    const double f = witness_forecast_f(firing, 0.0, 0.0, 0.0, &in);
    if (!isfinite(f) || !(f > 1.0)) return 0.0;
    return log(f);
}

bool wzr_cone_cache_refresh(wzr_cone_cache_t *c, const witness_seg_t *full, int n, float dt_c)
{
    const float dz[WZR_MAX_ZONES] = {dt_c, dt_c, dt_c};
    return wzr_cone_cache_refresh_z(c, full, n, dz);
}

bool wzr_cone_cache_refresh_z(wzr_cone_cache_t *c, const witness_seg_t *full, int n, const float dt_z[WZR_MAX_ZONES])
{
    const uint32_t key = seg_key(full, n);
    const float dt_c = dt_z[0];
    if (c->key == key && c->dt_c == dt_c && c->dt_z[0] == dt_z[0] && c->dt_z[1] == dt_z[1] && c->dt_z[2] == dt_z[2]) return c->valid;
    c->key = key;
    c->dt_c = dt_c;
    for (int i = 0; i < WZR_MAX_ZONES; i++) { c->dt_z[i] = dt_z[i]; c->f_plan_z[i] = NAN; c->f_hold_z[i] = NAN; }
    c->valid = false;
    c->glim = NAN;
    c->f_plan = NAN;
    c->ln_per_cone = 0.0;
    if (n <= 0 || !witness_select_cone_set(full, n, 60.0f, &c->set)) return false;
    c->glim = witness_guard_limit_f(c->set.firing, c->set.guard);
    c->valid = isfinite(c->glim);
    if (!c->valid) return false;
    {
        witness_fc_in_t in;
        memset(&in, 0, sizeof in);
        in.seg = full;
        in.start_c = 20.0f;
        in.peak_idx = witness_peak_index(full, n);
        in.n = n;
        if (in.peak_idx >= 0) { /* the plan ends with the last heating segment: the last one within WZR_PLAN_TAIL_C of the peak (a later cool-down is the same for every zone) */
            in.n = in.peak_idx + 1;
            for (int k = in.peak_idx + 1; k < n; k++) if (full[k].target_c >= full[in.peak_idx].target_c - WZR_PLAN_TAIL_C) in.n = k + 1;
        }
        in.peak_hold_min = in.peak_idx >= 0 ? full[in.peak_idx].hold_min : 0.0f;
        in.fast_rate_c_hr = 60.0f;
        /* A rate-controlled cool right after the tail (endrule2): the plan runs through THAT segment down to the floor: the end of the cool segment, but not below
         * peak - WZR_COOL_FLOOR_BELOW_PEAK_C. A cool that ends above the floor ends the plan there (a later hold or reheat is the same for every zone, and the
         * zones' own forecast stops at the same temperature, wzr_cool_end_c). The copy is a file-scope buffer: this runs on the executor task stack. */
        if (in.peak_idx >= 0 && in.n < n && full[in.n].target_c < full[in.peak_idx].target_c && full[in.n].rate_c_hr > 0.0f) {
            memcpy(s_wzr_plan, full, (size_t)(in.n + 1) * sizeof s_wzr_plan[0]);
            s_wzr_plan[in.n].target_c = wzr_cool_end_c(full[in.peak_idx].target_c, full[in.n].target_c);
            s_wzr_plan[in.n].hold_min = 0.0f;
            in.seg = s_wzr_plan;
            in.n = in.n + 1;
        }
        c->f_plan = witness_forecast_f(c->set.firing, 0.0, 0.0, (double)dt_c, &in);
        for (int i = 0; i < WZR_MAX_ZONES; i++) c->f_plan_z[i] = (i == 0 || dt_z[i] != dt_c) ? ((i == 0) ? c->f_plan : witness_forecast_f(c->set.firing, 0.0, 0.0, (double)dt_z[i], &in)) : c->f_plan;
        c->ln_per_cone = wzr_ln_per_cone(c->set.firing, c->set.guard);
        if (in.peak_idx >= 0) { /* peakfix part H: the same plan cut at the end of the peak hold */
            in.n = in.peak_idx + 1;
            for (int i = 0; i < WZR_MAX_ZONES; i++) c->f_hold_z[i] = witness_forecast_f(c->set.firing, 0.0, 0.0, (double)dt_z[i], &in);
        }
    }
    return true;
}

double wzr_coast_f(int cone, double t0, double tau_s)
{
    if (!isfinite(t0) || !(t0 > WZR_COOL_AMBIENT_C + 1.0)) return 0.0;
    tau_s = (isfinite(tau_s) && tau_s >= WZR_COOL_TAU_MIN_S) ? tau_s * WZR_COOL_TAU_FRAC : WZR_COOL_TAU_DEFAULT_S; // a stored plant tau scaled to the cool-down; none stored: the default
    const double k0 = wzr_k_per_h(cone, t0), k1 = wzr_k_per_h(cone, t0 - 1.0);
    if (!(k0 > 0.0) || !(k1 > 0.0) || !(k0 > k1)) return 0.0;
    const double gamma = log(k0 / k1);                       // d ln k / dT, per C
    const double r_c_h = (t0 - WZR_COOL_AMBIENT_C) / (tau_s / 3600.0); // initial cooling rate, C per hour
    return k0 / (gamma * r_c_h);
}

// One zone's firing-cone F at the zone's cone offset (the reading is hotter than the cones by dt_c); NaN when unavailable.
static double zone_f(const wzr_fc_in_t *in, int z)
{
    const int firing = in->cones->set.firing;
    double f = in->hw[z]->f[firing];
    const float dT = in->dt_c[z];
    if (dT != 0.0f && f > 0.0) f = witness_f_at_offset(f, in->hw[z]->s[firing], HEATWORK_KINETICS[firing].e_j_mol, dT);
    return isfinite(f) ? f : NAN;
}

bool wzr_hold_work_reached(const wzr_cone_cache_t *c, int zi, const heatwork_state_t *hw, double frac)
{
    if (!c || !hw || !c->valid || zi < 0 || zi >= WZR_MAX_ZONES) return false;
    const double fp = c->f_hold_z[zi];
    if (!isfinite(fp) || !(fp > 0.0)) return false;
    double f = hw->f[c->set.firing];
    if (c->dt_z[zi] != 0.0f && f > 0.0) f = witness_f_at_offset(f, hw->s[c->set.firing], HEATWORK_KINETICS[c->set.firing].e_j_mol, c->dt_z[zi]);
    return isfinite(f) && f >= frac * fp;
}

static uint8_t s_wzr_caught; /* candseen: see wzr_forecast_caught_mask (executor task only) */
uint8_t wzr_forecast_caught_mask(void) { return s_wzr_caught; }
static bool s_wzr_lag_lead; /* HOLDCAP: see wzr_forecast_lag_lead (executor task only) */
bool wzr_forecast_lag_lead(void) { return s_wzr_lag_lead; }
static uint8_t s_wzr_short; /* see wzr_forecast_short_mask (executor task only) */
uint8_t wzr_forecast_short_mask(void) { return s_wzr_short; }

void wzr_forecast(const wzr_fc_in_t *in, double *e_out, bool *e_valid, double *s_out, bool *s_valid)
{
    s_wzr_caught = 0;
    s_wzr_lag_lead = false;
    s_wzr_short = 0;
    *e_out = 0.0;
    *s_out = 0.0;
    *e_valid = false;
    *s_valid = false;
    if (!in->cones || !in->cones->valid || !(in->cones->ln_per_cone > 0.0) || !(in->cones->f_plan > 0.0) || !isfinite(in->cones->f_plan)) return;
    const double lpc = in->cones->ln_per_cone;
    double hi_e = -1.0e9, hi_lag = -1.0e9, s = 0.0;
    int n_h = 0, n_p = 0;
    bool any_w = false, s_ok = true;
    for (int z = 0; z < in->n_zones && z < WZR_MAX_ZONES; z++) {
        if (!in->participates[z] || !in->hw[z]) continue;
        n_p++;
        const double fp = isfinite(in->cones->f_plan_z[z]) ? in->cones->f_plan_z[z] : in->cones->f_plan;
        double f = zone_f(in, z);
        for (int h = 0; h < in->n_hold && h < WZR_HOLD_SEGS && isfinite(f) && isfinite(in->reading_c[z]); h++) { /* the programmed holds that still run after the end (tail segments, a blocking dwell): the zone holds at the least of its reading, the hold's target and the end's target */
            double hc = (double)in->reading_c[z];
            if (in->hold_seg_c[h] < hc) hc = (double)in->hold_seg_c[h];
            if (in->hold_cap_c < hc) hc = (double)in->hold_cap_c;
            f += wzr_hold_work_f(in->cones->set.firing, hc, (double)in->dt_c[z], (double)in->hold_seg_min[h]);
        }
        if (isfinite(f) && in->cool_thru && isfinite(in->reading_c[z]) && in->cool_from_c > 0.0f && in->cool_from_c < in->reading_c[z]) { /* a drop to a tail hold the zone still has to run: it coasts down to that hold's target (no faster than its own coast) before the cool starts there */
            const double c0 = wzr_coast_f(in->cones->set.firing, (double)in->reading_c[z], (double)in->cool_tau_s[z]), c1 = wzr_coast_f(in->cones->set.firing, (double)in->cool_from_c, (double)in->cool_tau_s[z]);
            if (c0 > c1) f += c0 - c1;
        }
        if (isfinite(f) && in->cool_thru && isfinite(in->reading_c[z])) f += wzr_cool_forecast_f(in->cones->set.firing, (double)((in->cool_from_c > 0.0f && in->cool_from_c < in->reading_c[z]) ? in->cool_from_c : in->reading_c[z]), (double)in->cool_rate_c_hr, (double)in->cool_floor_c, (double)in->dt_c[z], (double)in->cool_tau_s[z], (double)in->cool_lag_s[z]); /* endrule2: both lead and laggard cool through the programmed cool from their own reading */
        else if (isfinite(f) && !in->weak[z] && isfinite(in->reading_c[z])) f += wzr_coast_f(in->cones->set.firing, (double)in->reading_c[z], (double)in->cool_tau_s[z]); // the heat work the zone still adds while it cools
        bool weak = in->weak[z];
        if (weak && in->healthy && (in->soft_mask & (1u << z)) && isfinite(f) && f >= fp) { weak = false; s_wzr_caught |= (uint8_t)(1u << z); if (!in->cool_thru && isfinite(in->reading_c[z])) f += wzr_coast_f(in->cones->set.firing, (double)in->reading_c[z], (double)in->cool_tau_s[z]); } /* candseen: a remembered zone that has reached the plan is no laggard: it is a lead (its excess caps the heating) */
        if (!isfinite(f)) {
            if (weak) s_ok = false;
            continue; // a healthy zone without a heat work is skipped: the lead then is the others (a lower bound, keeps holding)
        }
        if (!weak) {
            n_h++;
            const double ez = (f > 0.0) ? log(f / fp) / lpc + WZR_COAST_CONE : -WZR_CONE_CLAMP; /* this zone's excess over the plan at its own offset */
            if (n_h == 1 || ez > hi_e) hi_e = ez; /* the first healthy zone replaces any laggard's excess held in hi_e (endrule4) */
        } else {
            any_w = true;
            if (f < fp) s_wzr_short |= (uint8_t)(1u << z);
            if (n_h == 0 && !in->cool_thru && isfinite(in->reading_c[z])) { /* HOLDCAP: no cool follows, every zone so far is a laggard: the hottest laggard's excess, coast included, is the lead for the lead cap only (a laggard that already has the plan's heat work plus the cap ends the firing; see wzr_forecast_lag_lead) */
                const double fc = f + wzr_coast_f(in->cones->set.firing, (double)in->reading_c[z], (double)in->cool_tau_s[z]);
                hi_lag = fmax(hi_lag, (fc > 0.0) ? log(fc / fp) / lpc + WZR_COAST_CONE : -WZR_CONE_CLAMP);
            }
            if (n_h == 0 && in->cool_thru) hi_e = fmax(hi_e, (f > 0.0) ? log(f / fp) / lpc + WZR_COAST_CONE : -WZR_CONE_CLAMP); /* endrule4: until a healthy zone is seen, the hottest laggard's excess: the lead when every zone has been held back at some time (a plan with a cool) */
            const double sz = (f > 0.0) ? log(fp / f) / lpc : WZR_CONE_CLAMP;
            if (sz > s) s = sz < WZR_CONE_CLAMP ? sz : WZR_CONE_CLAMP;
        }
    }
    if (n_h == 0 && any_w && in->cool_thru && n_p >= 2) n_h = 1; /* endrule4: every zone is a laggard: the hottest one is the lead (hi_e); a single participating zone is no lead AND laggard (an equal miss would fire at E >= 0) */
    if (n_h == 0 && any_w && !in->cool_thru && n_p >= 2 && hi_lag > -1.0e8) { /* HOLDCAP: the whole kiln has been held back at some time and nothing is a lead any more (after a cap release the others became laggards in turn): the lead cap still judges the hottest zone. The equal miss does not (E >= S would compare a zone with itself). */
        *e_out = hi_lag > WZR_CONE_CLAMP ? WZR_CONE_CLAMP : hi_lag;
        *e_valid = true;
        s_wzr_lag_lead = true;
    } else if (n_h > 0) {
        *e_out = hi_e; /* the hottest participating lead: the cap and the equal miss are per zone (hottest lead against the coldest laggard) */
        if (*e_out > WZR_CONE_CLAMP) *e_out = WZR_CONE_CLAMP;
        *e_valid = true;
    }
    *s_out = s;
    *s_valid = any_w && s_ok;
}
