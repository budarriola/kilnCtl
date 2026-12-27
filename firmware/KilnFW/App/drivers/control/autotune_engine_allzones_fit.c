#include "autotune_engine_internal.h"
#include "autotune_boot_pi.h"

/* All-zones (M1) autotune, E3k: the fits and stores behind the bring-up and checkpoint (docs/AUTOTUNE_ALL_ZONES.md
 * "E3 split", Q4, Q6, Q10-Q12, Q17). Pure functions on the PSRAM workspace az_ws_t: no s_at, no executor (the engine task calls them with s_at.lock not held). The
 * orchestration (autotune_engine_allzones.c) calls them from the engine task with s_at.lock NOT held (AZ_OUTSIDE_LOCK).
 * Float stores, double scratch per fit (Q11); every fit frame is small, the arrays live in the workspace. */

#if defined(_MSC_VER)
#define AZF_NOINLINE
#else
#define AZF_NOINLINE __attribute__((noinline))
#endif

static float az_clamp01(float v)
{
    if (!isfinite(v)) return 0.0f;
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

void az_ws_init(az_ws_t *w, uint8_t nz, const uint8_t *zi, float t_amb_c, float start_c, float t_cp_c, float t_test_c,
                float rate_c_per_hr, float candle_rate_c_per_hr, float max_ramp_c_per_hr)
{
    memset(w, 0, sizeof(*w));
    if (nz > AAZ_MAX_ZONES) nz = AAZ_MAX_ZONES;
    w->nz = nz;
    for (uint8_t k = 0; k < nz; k++) w->zi[k] = zi[k];
    w->seg_cand = w->seg_cp = w->seg_final = AZ_SEG_NONE;
    w->t_amb_c = t_amb_c;
    w->start_c = start_c;
    w->start_hot_c = start_c;
    w->t_cp_c = t_cp_c;
    w->t_test_c = t_test_c;
    w->rate0_c_per_hr = w->rate_c_per_hr = rate_c_per_hr;
    w->candle_rate_c_per_hr = candle_rate_c_per_hr;
    w->max_ramp_c_per_hr = max_ramp_c_per_hr;
    w->rate_scale = 1.0f;
    w->ph = AZ_P_RAMP;
    for (uint8_t k = 0; k < nz; k++) {
        w->last_good_c[k] = start_c;
        (void)aaz_gb_init(&w->gb[k], (double)AAZ_GB_SAMPLE_S, AAZ_GB_BIN_N, AAZ_GB_WIN_N, (double)t_amb_c,
                          (double)t_amb_c + AAZ_GB_START_FRAC * (double)(t_cp_c - t_amb_c), AAZ_GB_TAU_CAP_FRAC,
                          0.0 /* k'_cold arrives with the bootstrap's warm-up estimate (az_ws_note_kprime) */);
    }
}

bool az_ws_feed(az_ws_t *w, const profile_exec_at_snapshot_t *sn)
{
    if (!sn->valid || sn->ticks == 0u) return false;
    const float wt = (float)sn->ticks;
    for (uint8_t k = 0; k < w->nz; k++) {
        const uint8_t z = w->zi[k];
        const bool ok = sn->zone[z].reading_valid && isfinite(sn->zone[z].reading_c);
        if (ok && sn->zone[z].reading_held) w->acc_held = (uint8_t)(w->acc_held | (1u << k)); /* tcdrop M4: valid for guards and the abort rule, never for identification */
        if (ok) {
            w->last_good_c[k] = sn->zone[z].reading_c;
            w->invalid_ticks[k] = 0u;
        } else {
            w->cd_inv = (uint8_t)(w->cd_inv | (1u << k)); /* ATCANDLE1: an invalid tick restarts that zone's settle run */
            w->smp_inv = (uint8_t)(w->smp_inv | (1u << k)); /* E6b: the trace marks this sample window invalid */
            if (w->invalid_ticks[k] < 255u) w->invalid_ticks[k]++;
        }
        w->acc_t[k] += w->last_good_c[k] * wt; /* an invalid tick repeats the last finite reading (the caller aborts on a run of them) */
        w->acc_c[k] += az_clamp01(sn->zone[z].duty) * wt;
        w->acc_on[k] = (uint16_t)(w->acc_on[k] + sn->zone[z].on_ticks);
    }
    w->acc_w = (uint16_t)(w->acc_w + sn->ticks);
    if (w->acc_w < AZ_SAMPLE_TICKS) return false;
    const float inv = 1.0f / (float)w->acc_w;
    w->s_held = w->acc_held;
    w->acc_held = 0u;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->s_t[k] = w->acc_t[k] * inv;
        w->s_c[k] = az_clamp01(w->acc_c[k] * inv);
        w->bx[k][w->bx_pos] = az_clamp01((float)w->acc_on[k] * inv);
        w->s_on[k] = w->bx[k][w->bx_pos];
        float m = 0.0f;
        const uint8_t n = (uint8_t)(w->bx_n + 1u > AZ_DELIVERED_WIN_SAMPLES ? AZ_DELIVERED_WIN_SAMPLES : w->bx_n + 1u);
        for (uint8_t j = 0; j < n; j++) m += w->bx[k][j];
        w->s_d[k] = m / (float)n;
        w->acc_t[k] = w->acc_c[k] = 0.0f;
        w->acc_on[k] = 0u;
    }
    w->bx_pos = (uint8_t)((w->bx_pos + 1u) % AZ_DELIVERED_WIN_SAMPLES);
    if (w->bx_n < AZ_DELIVERED_WIN_SAMPLES) w->bx_n++;
    w->acc_w = 0u;
    return true;
}

void az_ws_sample(az_ws_t *w, bool record_ramp)
{
    w->n_samples++;
    if (w->s_held != 0u) w->flags |= AUTOTUNE_AZ_FLAG_TC_DISCARD;
    if (w->tan_n < AZ_TAN_N) { /* E3p: the cold start, for the tangent L of a run that skips the relay */ /* tcdrop H1: a held slot is kept (true time position), marked */
        for (uint8_t k = 0; k < w->nz; k++) w->tan_t[k][w->tan_n] = w->s_t[k];
        w->tan_h[w->tan_n] = w->s_held;
        w->tan_n++;
    }
    az_ws_win_push(w);
    for (uint8_t k = 0; k < w->nz; k++) {
        if (w->s_held & (1u << k)) aaz_gb_mark_held(&w->gb[k]); /* tcdrop M4: the bin it falls in is discarded */
        aaz_gb_tick(&w->gb[k], (double)w->s_t[k], (double)w->s_c[k]);
    }
    if (!w->win_frozen) { /* tcdrop H1: a held slot stays in the ring (spacing kept), marked: the k' fit refuses a window that holds one */
        for (uint8_t k = 0; k < w->nz; k++) {
            w->win_t[k][w->win_pos] = w->s_t[k];
            w->win_u[k][w->win_pos] = w->s_d[k];
        }
        w->win_h[w->win_pos] = w->s_held;
        w->win_pos = (uint16_t)((w->win_pos + 1u) % AZ_WIN_N);
        if (w->win_n < AZ_WIN_N) w->win_n++;
    }
    if (!record_ramp) {
        w->ramp_acc_n = 0u;
        return;
    }
    if (w->s_held != 0u) { /* tcdrop M4: the ramp block being averaged is not a measurement: start it again */
        w->ramp_acc_n = 0u;
        return;
    }
    /* past 30 % of the way to T_cp for every zone (the hold-curve fit starts there, like the gb bins) */
    const float t_from = w->t_amb_c + (float)AAZ_GB_START_FRAC * (w->t_cp_c - w->t_amb_c);
    bool in = true;
    for (uint8_t k = 0; k < w->nz; k++) in = in && (w->s_t[k] >= t_from);
    if (!in) {
        w->ramp_acc_n = 0u;
        return;
    }
    for (uint8_t k = 0; k < w->nz; k++) {
        if (w->ramp_acc_n == 0u) w->ramp_acc_t[k] = w->ramp_acc_u[k] = 0.0f;
        w->ramp_acc_t[k] += w->s_t[k];
        w->ramp_acc_u[k] += w->s_d[k];
    }
    if (++w->ramp_acc_n >= AZ_RAMP_MIN_SAMPLES) {
        if (w->ramp_n < AZ_RAMP_N) {
            for (uint8_t k = 0; k < w->nz; k++) {
                w->ramp_t[k][w->ramp_n] = w->ramp_acc_t[k] / (float)AZ_RAMP_MIN_SAMPLES;
                w->ramp_u[k][w->ramp_n] = w->ramp_acc_u[k] / (float)AZ_RAMP_MIN_SAMPLES;
            }
            w->ramp_n++;
        }
        w->ramp_acc_n = 0u;
    }
}

void az_ws_hold_add(az_ws_t *w)
{
    if (w->hold_n >= AZ_HOLD_N) return;
    for (uint8_t k = 0; k < w->nz; k++) w->hold_u[k][w->hold_n] = w->s_d[k];
    w->hold_n++;
}

void az_ws_note_kprime(az_ws_t *w, const profile_exec_at_snapshot_t *sn)
{
    for (uint8_t k = 0; k < w->nz; k++) {
        const uint8_t z = w->zi[k];
        if (w->l_meas[k] <= 0.0f && sn->zone[z].l_meas_s > 0.0f && isfinite(sn->zone[z].l_meas_s)) w->l_meas[k] = sn->zone[z].l_meas_s; /* E3z: latched at the first sighting */
        if (w->kcold_set[k]) continue;
        const float kp = sn->zone[z].kprime_c_per_s;
        /* the bootstrap re-estimates k' while the reading is within 100 C of ambient, then freezes it */
        if (kp > 0.0f && isfinite(kp) && w->last_good_c[k] >= w->t_amb_c + 100.0f) {
            w->gb[k].kprime_cold = (double)kp;
            w->kcold_set[k] = true;
        }
    }
}

bool az_ws_refit_one(az_ws_t *w, uint8_t slot)
{
    AZ_OUTSIDE_LOCK("gb refit");
    return slot < w->nz && aaz_gb_refit(&w->gb[slot]);
}

/* Q6: the hold has converged when, for every zone, u_inf from all n samples and from the first n - 10 min agree within
 * 2 % AND two fitted tau_u have passed. A zone whose fit fails is not converged. One zone per call (Q12): the all-n fit is kept
 * for the checkpoint, which would otherwise fit it again. */
void az_ws_hold_conv_begin(az_ws_t *w)
{
    w->hc_pending = (uint8_t)((1u << w->nz) - 1u);
    w->hc_have = 0u;
    w->hc_ok = w->hold_n >= 16u;
    for (uint8_t k = 0; k < w->nz; k++) w->hc_u[k] = w->hc_tau[k] = NAN;
}

AZF_NOINLINE bool az_ws_hold_conv_step(az_ws_t *w, bool *conv_out)
{
    AZ_OUTSIDE_LOCK("checkpoint convergence fit");
    uint8_t k = 0;
    while (k < w->nz && !(w->hc_pending & (1u << k))) k++;
    if (k >= w->nz) {
        *conv_out = w->hc_ok;
        w->hc_pending = 0u;
        return true;
    }
    w->hc_pending = (uint8_t)(w->hc_pending & ~(1u << k));
    if (w->hold_n >= 8u) {
        const int n = (int)w->hold_n;
        for (int j = 0; j < n; j++) w->dscr[0][j] = (double)w->hold_u[k][j];
        aaz_exp_fit_t full;
        memset(&full, 0, sizeof(full));
        if (aaz_exp_fit(w->dscr[0], n, (double)AAZ_GB_SAMPLE_S, 0.0, &full)) {
            w->hc_u[k] = (float)full.u_inf;
            w->hc_tau[k] = (float)full.tau_s; /* an edge tau is a lower bound: exactly what the stationarity floor needs on a slow kiln */
            w->hc_have |= (uint8_t)(1u << k);
            if (!aaz_exp_fit_converged_with(w->dscr[0], n, AZ_CP_LAG_SAMPLES, (double)AAZ_GB_SAMPLE_S, AZ_CP_TOL, &full) ||
                (double)n * (double)AAZ_GB_SAMPLE_S < 2.0 * full.tau_s) {
                w->hc_ok = false;
            }
        } else {
            w->hc_ok = false;
        }
    } else {
        w->hc_ok = false;
    }
    if (w->hc_pending != 0u) return false;
    *conv_out = w->hc_ok;
    return true;
}
/* k' of zone k over the last window of ramp 1 against hold duty `u_hold0` at T_cp (unrolls the ring into dscr). */
static AZF_NOINLINE bool az_win_kprime(az_ws_t *w, uint8_t k, double u_hold0, double t_hold_c, double du_dt, double *kp_out)
{
    if (w->win_n < AZ_WIN_N) return false;
    for (uint16_t j = 0; j < AZ_WIN_N; j++) if (w->win_h[j] & (1u << k)) { w->kp_held_zones |= (uint8_t)(1u << k); return false; } /* tcdrop H1: no value while a held slot is in the window */
    for (uint16_t j = 0; j < AZ_WIN_N; j++) {
        const uint16_t src = (uint16_t)((w->win_pos + j) % AZ_WIN_N);
        w->dscr[0][j] = (double)w->win_t[k][src];
        w->dscr[1][j] = (double)w->win_u[k][src];
    }
    return aaz_kprime(w->dscr[0], w->dscr[1], AZ_WIN_N, (double)AAZ_GB_SAMPLE_S, u_hold0, t_hold_c, du_dt, NULL, kp_out, NULL);
}

static AZF_NOINLINE double az_win_mean_t(const az_ws_t *w, uint8_t k)
{
    double m = 0.0;
    for (uint16_t j = 0; j < AZ_WIN_N; j++) m += (double)w->win_t[k][j];
    return m / (double)AZ_WIN_N;
}

static AZF_NOINLINE double az_win_mean_u(const az_ws_t *w, uint8_t k)
{
    double m = 0.0;
    for (uint16_t j = 0; j < AZ_WIN_N; j++) m += (double)w->win_u[k][j];
    return m / (double)AZ_WIN_N;
}

/* Per zone: the hold-duty curve from the ramp-1 store, anchored at the checkpoint hold, and the k' that goes with it. */
static AZF_NOINLINE void az_zone_curve(az_ws_t *w, uint8_t k, double *kramp_min)
{
    w->has_curve[k] = false;
    if (w->ramp_n < (uint16_t)(5 * AZ_CURVE_BIN)) return;
    for (uint16_t j = 0; j < w->ramp_n; j++) {
        w->dscr[0][j] = (double)w->ramp_t[k][j];
        w->dscr[1][j] = (double)w->ramp_u[k][j];
    }
    double cfree = 0.0;
    aaz_loss_t *m = &w->loss[k];
    if (!aaz_hold_curve_fit_offset(w->dscr[0], w->dscr[1], (int)w->ramp_n, AZ_CURVE_BIN, (double)w->t_amb_c, m, &cfree) ||
        !aaz_loss_anchor(m, (double)w->t_cp_c, w->u_cp[k])) {
        return;
    }
    w->has_curve[k] = true;
    const double twin = az_win_mean_t(w, k);
    double kpc = 0.0;
    if (w->win_n >= AZ_WIN_N && az_win_kprime(w, k, aaz_loss_u(m, twin), twin, 0.0, &kpc) && az_win_mean_u(w, k) < AAZ_SAT_DUTY) {
        w->kp_use[k] = kpc;
        if (*kramp_min <= 0.0 || kpc < *kramp_min) *kramp_min = kpc;
    }
}

/* The checkpoint in two file-local steps, called back to back by az_ws_checkpoint (the fits, then the plan on the run estimate the caller made): the arithmetic is origin/dev's. */
static void az_ws_checkpoint_fit(az_ws_t *w, bool converged)
{
    AZ_OUTSIDE_LOCK("checkpoint fit");
    w->cp_converged = converged;
    bool all_curve = true;
    double kramp = 0.0, tau_max = 0.0;
    w->hold_tau_s = 0.0f;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->u_cp[k] = NAN; /* fail closed: a zone whose hold cannot be fitted has NaN headroom, which stops the run */
        w->kp_use[k] = 0.0;
        for (uint16_t j = 0; j < w->hold_n; j++) w->dscr[0][j] = (double)w->hold_u[k][j];
        double hf_tau = NAN;
        if (w->hc_have & (1u << k)) { /* the convergence step already fitted this zone's hold: no second fit in this tick */
            w->u_cp[k] = (double)w->hc_u[k];
            hf_tau = (double)w->hc_tau[k];
        } else {
            aaz_exp_fit_t hf;
            memset(&hf, 0, sizeof(hf));
            if (w->hold_n >= 8u && aaz_exp_fit(w->dscr[0], (int)w->hold_n, (double)AAZ_GB_SAMPLE_S, 0.0, &hf)) w->u_cp[k] = hf.u_inf;
            hf_tau = hf.tau_s; /* edge or not: a lower bound is a valid floor (NaN is skipped below) */
        }
        if (isfinite(hf_tau) && (float)hf_tau > w->hold_tau_s) w->hold_tau_s = (float)hf_tau; /* the dwell stationarity window floor (checkpoint tau, an edge tau included) */
        if (!isfinite(w->u_cp[k])) {
            all_curve = false;
            w->has_curve[k] = false;
            continue;
        }
        double kp0 = 0.0;
        if (w->win_n >= AZ_WIN_N && az_win_kprime(w, k, w->u_cp[k], (double)w->t_cp_c, 0.0, &kp0)) w->kp_use[k] = kp0;
        az_zone_curve(w, k, &kramp);
        if (!w->has_curve[k]) all_curve = false;
        if (w->kp_use[k] > 0.0 && w->u_cp[k] > 0.0) {
            const double tau = ((double)(w->t_cp_c - w->t_amb_c) / w->u_cp[k]) / w->kp_use[k]; /* K_cp / k'_cp (Q18) */
            if (tau > tau_max) tau_max = tau;
        }
    }
    w->kramp = kramp;
    w->tau_climb_s = (float)tau_max;
    if (!all_curve || !(kramp > 0.0)) w->flags |= AUTOTUNE_AZ_FLAG_CP_NO_CURVE;
    /* E3o (E3k review): the fitted hold duty is DELIVERED (on-ticks). A zone held back by a load cap (or min-on) delivers less than the PID
     * commands, so its delivered duty can sit under 0.85 while the zone has no headroom left at all. The headroom decision therefore reads the
     * larger of the delivered fit and the mean COMMANDED duty over the last 10 min of the hold, when the command exceeds the delivery by more
     * than AZ_CP_CMD_GAP. A NaN delivered fit stays NaN (fail closed); u_cp itself (the physics: k', K_cp) stays delivered. */
    for (uint8_t k = 0; k < w->nz; k++) {
        w->u_plan[k] = w->u_cp[k];
        if (!isfinite(w->u_cp[k]) || w->cw_n < AZ_WIN_N) continue;
        double cm = 0.0, dm = 0.0; /* commanded and delivered means over the SAME 10 min window: the gap is what the cap (or min-on) withheld */
        for (uint16_t j = 0; j < AZ_WIN_N; j++) { cm += (double)w->cw_c[k][j]; dm += (double)w->cw_d[k][j]; }
        const double gap = (cm - dm) / (double)AZ_WIN_N;
        if (gap > AZ_CP_CMD_GAP) w->u_plan[k] = w->u_cp[k] + gap;
    }
}

/* atplan: the first leg's model time (candle, ramp to T_cp, expected checkpoint hold): what the measured time to the checkpoint is scaled against. */
static AZF_NOINLINE float az_ws_first_leg_model_s(const az_ws_t *w)
{
    float t = 0.0f, at = w->start_c;
    if (w->seg_cand != AZ_SEG_NONE) {
        /* the candle dwell time that ACTUALLY ran, at most the full hour. dwell_ticks counts every dwelling candle tick: from the setpoint reaching the target, so it includes the executor's arrival wait before the
         * hold timer starts, and it stops when the hold ends early on settle. The measured cp_s contains those ticks. Decided in round C: the cap at the full hour stays (the model leg of a full hold is exactly
         * the hour, as on dev), so an arrival wait is counted only inside a settle-ended hold and not beyond the hour of a full one; counting it in the full hold too (uncapped dwell_ticks) is the more faithful
         * model but moves sim_at_e3q's pinned size_6h_3z@fitfail e3y_mean_lo from its bound 1.3899 to 1.5290, a ruling for the coordinator (see docs/AUTOTUNE_ALL_ZONES.md, ATCANDLE_STUDY round C M4).
         * Direction against the old constant full hour: a settle-ended (shorter) dwell gives a shorter model leg, a larger scale (cp_s / leg) and a HIGHER planned level. Safety neutral: the planned level stays
         * strictly below the stated level (anchor), and the 16 h cap and the budget logic still apply. */
        t += (AUTOTUNE_AZ_CANDLE_TARGET_C - at) / (w->candle_rate_c_per_hr > 1.0f ? w->candle_rate_c_per_hr : 1.0f) * 3600.0f + fminf((float)w->dwell_ticks, AUTOTUNE_AZ_CANDLE_HOLD_S);
        at = AUTOTUNE_AZ_CANDLE_TARGET_C;
    }
    if (w->seg_cp != AZ_SEG_NONE) t += (w->t_cp_c - at) / fminf(w->rate0_c_per_hr, AUTOTUNE_AZ_RAMP_ATTAIN_C_PER_HR) * 3600.0f + AUTOTUNE_AZ_CP_HOLD_EXPECTED_S;
    return t;
}

/* atplan: the first-leg-scaled total run time if the test is taken at t_c (the ATLOW study's candidate 2: mean error 1.2 h, +1.6 / -3.5 h). */
static AZF_NOINLINE float az_ws_plan_total_s(const az_ws_t *w, float t_c, float scale)
{
    const float rc = fminf(w->rate0_c_per_hr, AUTOTUNE_AZ_CLIMB_ATTAIN_C_PER_HR);
    const float bulk_end = fmaxf(w->t_cp_c, t_c - AUTOTUNE_AZ_ARRIVAL_BAND_C);
    const float climb = (bulk_end - w->t_cp_c) / rc * 3600.0f + (t_c - bulk_end) / fminf(rc, AUTOTUNE_AZ_ARRIVAL_RATE_C_PER_HR) * 3600.0f;
    return (float)w->cp_s + scale * (climb + AUTOTUNE_AZ_SETTLE_EXPECTED_S + AUTOTUNE_AZ_DWELL_EXPECTED_S + AUTOTUNE_AZ_RELAY_EXPECTED_S);
}

/* atplan: origin_total_s is the run estimate that triggered the stop. The plan estimate is multiplied by max(1, origin / scaled total at the stated level), so at the stated level it is the origin
 * estimate (over the cap: the stated level never fits) and a level just under it is never judged more optimistically than the rule that stopped the run: no cliff, the search is monotonic. */
float az_ws_plan_level_c(const az_ws_t *w, double origin_total_s)
{
    const float leg = az_ws_first_leg_model_s(w);
    if (!(leg > 0.0f) || w->cp_s == 0u) return 0.0f;
    const float scale = (float)w->cp_s / leg, fit = AUTOTUNE_AZ_RUN_CAP_S - AZ_PLAN_MARGIN_S;
    float hi = w->t_test_c, lo = autotune_az_default_t_test_c(w->kiln_max_c);
    const float stated_total = az_ws_plan_total_s(w, hi, scale);
    if (!isfinite(stated_total) || !isfinite(origin_total_s)) return 0.0f;
    const float anchor = (stated_total > 0.0f && (float)origin_total_s > stated_total) ? (float)origin_total_s / stated_total : 1.0f;
    if (anchor * stated_total <= fit) return 0.0f; /* the stated level fits even anchored: nothing to plan, the stop stands */
    if (w->t_cp_c + AZ_PLAN_ABOVE_CP_C > lo) lo = w->t_cp_c + AZ_PLAN_ABOVE_CP_C;
    if (!(lo < hi) || anchor * az_ws_plan_total_s(w, lo, scale) > fit) return 0.0f;
    float cut = lo;
    for (int i = 0; i < 12; i++) {
        const float mid = 0.5f * (cut + hi);
        if (anchor * az_ws_plan_total_s(w, mid, scale) <= fit) cut = mid;
        else hi = mid;
    }
    const float r = floorf(cut); /* the anchored estimate at the stated level is the origin estimate, over the cap by more than the margin, so the result is always well under the stated level (the tests sweep this) */
    return r >= lo ? r : 0.0f;
}

/* atplan (owner 2026-12-23): the checkpoint stopped on the run estimate alone (no headroom finding): aim the test at the highest LOWER level that fits, or keep the stop when none does.
 * Called only where the origin rule stops, so a run that dev finishes never reaches it. */
static AZF_NOINLINE void az_ws_checkpoint_replan(az_ws_t *w, double run_est_s)
{
    const float t = az_ws_plan_level_c(w, run_est_s);
    if (!(t > 0.0f)) return;
    w->cp_stop = false;
    w->flags &= ~(AUTOTUNE_AZ_FLAG_CP_STOP | AUTOTUNE_AZ_FLAG_CP_ESTIMATE);
    w->t_plan_c = t;
    w->t_test_c = t;
    w->flags |= AUTOTUNE_AZ_FLAG_T_TEST_PLANNED;
}

static void az_ws_checkpoint_plan(az_ws_t *w, bool converged, double run_est_s)
{
    aaz_cp_plan_t plan;
    aaz_checkpoint_plan(w->u_plan, (int)w->nz, run_est_s, (double)AUTOTUNE_AZ_RUN_CAP_S, converged, &plan);
    w->cp_stop = plan.stop;
    {   /* a load cap bounds the SUM of the delivered duties: a kiln already at 0.85 of the cap has no headroom left, whatever each zone's own duty */
        const uint8_t cap = zones_config_get_max_simultaneous_relays();
        double sum = 0.0;
        bool fin = true;
        for (uint8_t k = 0; k < w->nz; k++) { fin = fin && isfinite(w->u_cp[k]); sum += w->u_cp[k]; }
        if (cap > 0u && converged && fin && !plan.stop && sum >= (double)AAZ_HEADROOM_DUTY * (double)cap) {
            w->cp_stop = true;
            w->flags |= AUTOTUNE_AZ_FLAG_CP_STOP | AUTOTUNE_AZ_FLAG_CP_HEADROOM;
        }
    }
    if (plan.stop) {
        w->flags |= AUTOTUNE_AZ_FLAG_CP_STOP;
        bool headroom = false;
        for (uint8_t k = 0; k < w->nz; k++) headroom = headroom || !isfinite(w->u_plan[k]) || (converged && w->u_plan[k] >= AAZ_HEADROOM_DUTY);
        const bool estimate = AUTOTUNE_AZ_RUN_CAP_S > 0 && (run_est_s > (double)AUTOTUNE_AZ_RUN_CAP_S || !isfinite(run_est_s));
        if (headroom) w->flags |= AUTOTUNE_AZ_FLAG_CP_HEADROOM;
        if (estimate) w->flags |= AUTOTUNE_AZ_FLAG_CP_ESTIMATE;
    }
    if (plan.unconverged) w->flags |= AUTOTUNE_AZ_FLAG_CP_UNCONVERGED;
    if (w->cp_stop && (w->flags & AUTOTUNE_AZ_FLAG_CP_ESTIMATE) && !(w->flags & AUTOTUNE_AZ_FLAG_CP_HEADROOM) && isfinite(run_est_s)) az_ws_checkpoint_replan(w, run_est_s); /* atplan: the estimate alone stopped it */
    w->cp_done = true;
}

void az_ws_checkpoint(az_ws_t *w, bool converged, double run_est_s)
{
    az_ws_checkpoint_fit(w, converged);
    az_ws_checkpoint_plan(w, converged, run_est_s);
}

/* Q4 ramp-2 curve cap on the commanded rate (C/h) at mean reading tm: 0.8 k'_ramp (0.9 - u_hold(tm)), floor 20 % of the commanded rate; 0 = none (no ramp gain
 * or a zone without a hold-duty curve). Shared by the rate update and the remaining-time estimate. */
static double az_ws_cap_rate_at(const az_ws_t *w, double tm)
{
    if (!(w->kramp > 0.0)) return 0.0;
    double uh = 0.0;
    for (uint8_t k = 0; k < w->nz; k++) {
        if (!w->has_curve[k]) return 0.0;
        const double u = aaz_loss_u(&w->loss[k], tm);
        if (u > uh) uh = u;
    }
    double cap = AZ_RATE_CAP_MARGIN * w->kramp * (AZ_RATE_CAP_DUTY - uh) * 3600.0;
    const double floor_c = (double)AZ_RATE_CAP_FLOOR_FRAC * (double)w->rate0_c_per_hr;
    if (cap < floor_c) cap = floor_c;
    return cap;
}

/* Q4. Duty backoff: x0.85 per 5 min while the mean commanded duty over the zones is above 0.85 (floor 25 % of the rate),
 * and in ramp 2 the curve cap 0.8 k'_ramp (0.9 - u_hold(T)) from the checkpoint's hold-duty curve (floor 20 % of the
 * commanded rate). Never raises the rate above the commanded one. */
/* The climb rate at mean temperature tm below t_test_c: the arrival rate over the last AUTOTUNE_AZ_ARRIVAL_BAND_C, a slower commanded rate is kept. */
double az_arrival_cap(double t_test_c, double tm, double rate)
{
    return (t_test_c - tm <= (double)AUTOTUNE_AZ_ARRIVAL_BAND_C && rate > (double)AUTOTUNE_AZ_ARRIVAL_RATE_C_PER_HR) ? (double)AUTOTUNE_AZ_ARRIVAL_RATE_C_PER_HR : rate;
}

/* ATTIME: the arrival at T_test is slow. A fast climb (the wizard max ramp, 300 C/h) overshoots T_test and starts an oscillation the zones do not damp inside the 4 h hold on a low-maximum kiln
 * (800 C small_tau60_pwr1p5: the hold swings +14 / -24 C and no dwell result is made); the last AUTOTUNE_AZ_ARRIVAL_BAND_C below T_test run at min(rate, AUTOTUNE_AZ_ARRIVAL_RATE_C_PER_HR). */
double az_ws_arrival_rate(const az_ws_t *w, double rate)
{
    double tm = 0.0;
    for (uint8_t k = 0; k < w->nz; k++) tm += (double)w->s_t[k] / (double)w->nz;
    return az_arrival_cap((double)w->t_test_c, tm, rate);
}

bool az_ws_rate_update(az_ws_t *w, bool ramp2)
{
    float mc = 0.0f;
    for (uint8_t k = 0; k < w->nz; k++) mc += w->s_c[k];
    w->backoff_acc += mc / (float)w->nz;
    if (++w->backoff_n >= AZ_BACKOFF_SAMPLES) {
        if (w->backoff_acc / (float)w->backoff_n > (float)AAZ_HEADROOM_DUTY && w->rate_scale > AZ_BACKOFF_FLOOR) w->rate_scale = fmaxf(w->rate_scale * AZ_BACKOFF_FACTOR, AZ_BACKOFF_FLOOR);
        w->backoff_n = 0u;
        w->backoff_acc = 0.0f;
    }
    double rate = (double)w->rate0_c_per_hr * (double)w->rate_scale;
    if (ramp2 && w->cp_done && w->kramp > 0.0) {
        double tm = 0.0;
        for (uint8_t k = 0; k < w->nz; k++) tm += (double)w->s_t[k] / (double)w->nz;
        const double cap = az_ws_cap_rate_at(w, tm);
        if (cap > 0.0 && cap < rate) rate = cap;
    }
    if (ramp2) rate = az_ws_arrival_rate(w, rate); /* the last 100 C below T_test at no more than 150 C/h */
    if (fabs(rate - (double)w->rate_c_per_hr) > 0.01 * (double)w->rate_c_per_hr) {
        w->rate_c_per_hr = (float)rate;
        return true;
    }
    return false;
}

/* The expected settle into the band: the fixed expectation, raised after the checkpoint by the measured time constant (tau_climb_s; 0 before it is fitted). */
static float az_ws_settle_expected_s(const az_ws_t *w)
{
    if (!(w->tau_climb_s > 0.0f)) return AUTOTUNE_AZ_SETTLE_EXPECTED_S; /* no measured time constant yet (before the checkpoint): the start's figure */
    float s = AUTOTUNE_AZ_SETTLE_TAU_FRAC * w->tau_climb_s; /* measured settles run 0.5-3.2 ks on the stock and m1 kilns whatever their tau: a short floor, the tau term for the slow ones */
    if (!(s > AUTOTUNE_AZ_SETTLE_MEASURED_MIN_S)) s = AUTOTUNE_AZ_SETTLE_MEASURED_MIN_S;
    return s > AUTOTUNE_AZ_SETTLE_MAX_EXPECTED_S ? AUTOTUNE_AZ_SETTLE_MAX_EXPECTED_S : s;
}

/* The checkpoint STOP decision estimate: exactly the origin/dev rule (the run from the checkpoint at the commanded rate, the dwell and the relay at their fixed expectations).
 * It over-predicts on some kiln classes (docs/sim/OWNER_REAL_PRESET.md, checkpoint estimate error); the re-fitted az_ws_est_remaining_s is for display and the start only. */
float az_ws_est_decision_s(const az_ws_t *w, float mean_c)
{
    const float rate = w->rate_c_per_hr > 1.0f ? w->rate_c_per_hr : 1.0f;
    float t = 0.0f;
    if (w->t_test_c > mean_c) t += (w->t_test_c - mean_c) / rate * 3600.0f;
    return t + AUTOTUNE_AZ_DWELL_EXPECTED_S + AUTOTUNE_AZ_RELAY_EXPECTED_S;
}

float az_ws_est_remaining_s(az_ws_t *w, float mean_c, bool in_candle_hold, bool in_candle_ramp)
{
    const float settle_s = az_ws_settle_expected_s(w);
    if (w->ph == AZ_P_SETTLE) {
        const float done = (float)w->settle_n * (float)AAZ_GB_SAMPLE_S;
        return (done < settle_s ? settle_s - done : 0.0f) + AUTOTUNE_AZ_DWELL_EXPECTED_S + AUTOTUNE_AZ_RELAY_EXPECTED_S;
    }
    if (w->ph == AZ_P_DWELL) { /* ATDWELL-A: the testing time the engine predicts (the flat figure when it cannot) plus the wait to the next possible end of the hold: the minimum dwell, then the next 10 min check, none at the 4 h end */
        const unsigned n = w->dwell_n;
        unsigned wait = 0u;
        if (n < AZ_DWELL_MIN_SAMPLES) wait = AZ_DWELL_MIN_SAMPLES - n;
        else if (n < AZ_DWELL_N) wait = (AZ_DWELL_CHECK_SAMPLES - n % AZ_DWELL_CHECK_SAMPLES) % AZ_DWELL_CHECK_SAMPLES;
        return (float)(wait * (unsigned)AAZ_GB_SAMPLE_S) + (float)az_relay_need_dwell_s(w);
    }
    const float rate = w->rate_c_per_hr > 1.0f ? w->rate_c_per_hr : 1.0f;
    const float rate_ramp = fminf(rate, AUTOTUNE_AZ_RAMP_ATTAIN_C_PER_HR);
    float t = 0.0f, at = mean_c;
    if (w->ph == AZ_P_RAMP) {
        if (in_candle_ramp) {
            t += (AUTOTUNE_AZ_CANDLE_TARGET_C - at) / (w->candle_rate_c_per_hr > 1.0f ? w->candle_rate_c_per_hr : 1.0f) * 3600.0f + AUTOTUNE_AZ_CANDLE_HOLD_S;
            at = AUTOTUNE_AZ_CANDLE_TARGET_C;
        } else if (in_candle_hold) {
            const float done = (float)w->dwell_ticks;
            t += done < AUTOTUNE_AZ_CANDLE_HOLD_S ? AUTOTUNE_AZ_CANDLE_HOLD_S - done : 0.0f;
            at = AUTOTUNE_AZ_CANDLE_TARGET_C;
        }
        if (w->seg_cp != AZ_SEG_NONE) {
            if (w->t_cp_c > at) t += (w->t_cp_c - at) / rate_ramp * 3600.0f;
            t += AUTOTUNE_AZ_CP_HOLD_EXPECTED_S;
            at = w->t_cp_c;
        }
    } else if (w->ph == AZ_P_HOLD) {
        const float done = (float)w->hold_n * (float)AAZ_GB_SAMPLE_S;
        t += done < AUTOTUNE_AZ_CP_HOLD_EXPECTED_S ? AUTOTUNE_AZ_CP_HOLD_EXPECTED_S - done : 0.0f;
        at = w->t_cp_c;
    }
    if (w->t_test_c > at) {
        const float rate_climb = w->cp_done ? rate : fminf(rate, AUTOTUNE_AZ_CLIMB_ATTAIN_C_PER_HR); /* after the checkpoint the commanded rate already carries the Q4 cap */
        /* Once the checkpoint fitted the ramp gain the Q4 curve cap falls as the climb gets hotter (the hold duty rises): the time is summed over 8 slices at the cap at each slice's middle, not
         * taken at the middle of the climb. */
        const double dt_c = ((double)w->t_test_c - (double)at) / 8.0;
        for (int i = 0; i < 8; i++) {
            float r = rate_climb;
            const double cap = az_ws_cap_rate_at(w, (double)at + dt_c * ((double)i + 0.5));
            if (cap > 0.0 && (float)cap < r) r = (float)cap;
            r = (float)az_arrival_cap((double)w->t_test_c, (double)at + dt_c * ((double)i + 0.5), (double)r); /* the last 100 C at no more than 150 C/h: no jump on entering the band */
            t += (float)(dt_c / (double)r * 3600.0);
        }
    }
    return t + settle_s + AUTOTUNE_AZ_DWELL_EXPECTED_S + AUTOTUNE_AZ_RELAY_EXPECTED_S;
}

/* ATCANDLE1: the warm-up hold settle rule (docs/sim/ATCANDLE_STUDY.md, H1a), called once per 10 s sample while the candle segment dwells. A zone counts only on valid, unheld
 * readings: an invalid tick or a held (ride-through) sample inside the sample window restarts its run. True when every tuned zone has had the settle window of in-band samples
 * (within AUTOTUNE_AZ_CANDLE_SETTLE_BAND_C of the candle target), its change over the window is at most the slope, and the hold has lasted the floor. The 60 min segment timer is the cap. */
bool az_ws_candle_settle(az_ws_t *w)
{
    const uint16_t need = (uint16_t)(AUTOTUNE_AZ_CANDLE_SETTLE_WINDOW_S / AAZ_GB_SAMPLE_S);
    bool all = true;
    for (uint8_t k = 0; k < w->nz; k++) {
        const bool valid = (w->cd_inv & (1u << k)) == 0u && (w->s_held & (1u << k)) == 0u && isfinite(w->s_t[k]);
        if (valid && fabsf(w->s_t[k] - AUTOTUNE_AZ_CANDLE_TARGET_C) <= AUTOTUNE_AZ_CANDLE_SETTLE_BAND_C) {
            if (w->cd_run[k] < 0xFFFFu) w->cd_run[k]++;
        } else {
            w->cd_run[k] = 0u;
        }
        if (w->cd_run[k] < need) all = false;
    }
    if (!all || w->dwell_ticks < AUTOTUNE_AZ_CANDLE_SETTLE_MIN_HOLD_S) return false;
    const float win_min = (float)(need - 1u) * (float)AAZ_GB_SAMPLE_S / 60.0f; /* the true span of the first-to-last sample: 29 intervals = 290 s, not the 300 s window */
    for (uint8_t k = 0; k < w->nz; k++) {
        const float y1 = w->win_t[k][(w->win_pos + AZ_WIN_N - 1u) % AZ_WIN_N];
        const float y0 = w->win_t[k][(w->win_pos + AZ_WIN_N - need) % AZ_WIN_N];
        if (fabsf(y1 - y0) / win_min > AUTOTUNE_AZ_CANDLE_SETTLE_SLOPE_C_PER_MIN) return false;
    }
    return true;
}

/* The bring-up schedule (plan 2.1): candle (ramp to 120 C at min(80, rate), hold 1 h) when the coldest zone starts below
 * 120 C, the T_cp ramp with an open-ended checkpoint hold when T_cp is at least 100 C past the candle or the start, then
 * the ramp to the nominal T_test (an open-ended hold: the climb detector normally ends the ramp with a hold-now, else the engine holds the nominal). Every tuned
 * zone is a bootstrap zone (Q2): the executor module owns Ki and the range; nothing is persisted (Q7). */
bool az_ws_build(az_ws_t *w, uint8_t tuned_mask, char *err, size_t err_cap)
{
    memset(&w->prof, 0, sizeof(w->prof));
    memset(&w->cfg, 0, sizeof(w->cfg));
    snprintf(w->prof.name, sizeof(w->prof.name), "autotune");
    w->prof.zone_mask = tuned_mask;
    const bool candle = w->start_c < AUTOTUNE_AZ_CANDLE_TARGET_C;
    const float base = candle ? AUTOTUNE_AZ_CANDLE_TARGET_C : w->start_c;
    const bool cp = (w->t_cp_c - base) >= AUTOTUNE_AZ_CP_SKIP_MARGIN_C;
    uint8_t n = 0;
    if (candle) {
        profile_segment_t *s = &w->prof.segments[n];
        s->seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
        s->target_c = AUTOTUNE_AZ_CANDLE_TARGET_C;
        s->ramp_c_per_hr = w->candle_rate_c_per_hr;
        s->dwell_min = (uint32_t)(AUTOTUNE_AZ_CANDLE_HOLD_S / 60.0f);
        w->seg_cand = n++;
    }
    if (cp) {
        profile_segment_t *s = &w->prof.segments[n];
        s->seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
        s->target_c = w->t_cp_c;
        s->ramp_c_per_hr = w->rate0_c_per_hr;
        s->dwell_min = PROFILE_EXEC_AT_OPEN_DWELL_MIN;
        w->seg_cp = n++;
    }
    {
        profile_segment_t *s = &w->prof.segments[n];
        s->seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
        s->target_c = w->t_test_c;
        s->ramp_c_per_hr = w->rate0_c_per_hr;
        s->dwell_min = PROFILE_EXEC_AT_OPEN_DWELL_MIN; /* E3l: the executor never ends it; the engine holds at the nominal T_test (hold_now) or the detector fires first */
        w->seg_final = n++;
    }
    w->prof.segment_count = n;
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        if (!(tuned_mask & (1u << z))) continue;
        float mx = 0.0f, mn = 0.0f;
        (void)zones_config_get_temp_limits(z, &mx, &mn);
        if (!boot_pi_args_ok(boot_pi_start_kp(mx), mx, w->t_amb_c)) {
            if (err) snprintf(err, err_cap, "zone %u has no valid max temperature for the bootstrap PI", (unsigned)z + 1u);
            return false;
        }
        const float kp = boot_pi_start_kp(mx);
        w->cfg.zone[z].bootstrap = true;
        w->cfg.zone[z].kp = kp;
        w->cfg.zone[z].ki = kp / BOOT_PI_TI_S;
        w->cfg.zone[z].kd = 0.0f;
        w->cfg.zone[z].pid_range_c = boot_pi_range_c(mx);
    }
    w->cfg.aux_enabled = false;
    return true;
}

/* ---- E3l: climb detector, settle, dwell ------------------------------------------------------------------------- */

void az_ws_win_push(az_ws_t *w)
{
    w->cw_h[w->cw_pos] = w->s_held;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->cw_t[k][w->cw_pos] = w->s_t[k];
        w->cw_d[k][w->cw_pos] = w->s_d[k];
        w->cw_c[k][w->cw_pos] = w->s_c[k];
    }
    w->cw_pos = (uint16_t)((w->cw_pos + 1u) % AZ_WIN_N);
    if (w->cw_n < AZ_WIN_N) w->cw_n++;
}

/* The climb judgement of one zone (plan section 3): the grey-box metric of the production module when the zone has a model; a zone
 * with none uses the detector (i) on the unrolled 10 min window with the zone's k'_ramp from ramp 1 against the checkpoint hold (kp_use;
 * without a k' the function degrades to the saturated-duty test). Fires at !(metric < 0.85): a NaN metric fires (fail closed). */
AZF_NOINLINE bool az_ws_climb_gone(az_ws_t *w, uint8_t k, double *m_out)
{
    AZ_OUTSIDE_LOCK("climb judgement");
    double m = NAN;
    bool gone;
    if (aaz_gb_metric(&w->gb[k], &m)) {
        gone = !(m < AAZ_HEADROOM_DUTY);
    } else if (w->cw_n < AZ_WIN_N) {
        gone = false; /* no model and no full window yet: nothing to judge */
    } else {
        double *wt = w->dwd, *wd = w->dwd + AZ_WIN_N, *wc = w->dwd + 2u * AZ_WIN_N;
        for (uint16_t j = 0; j < AZ_WIN_N; j++) {
            const uint16_t src = (uint16_t)((w->cw_pos + j) % AZ_WIN_N);
            wt[j] = (double)w->cw_t[k][src];
            wd[j] = (double)w->cw_d[k][src];
            wc[j] = (double)w->cw_c[k][src];
        }
        const aaz_hr_cfg_t cfg = {AAZ_HR_HOLD_EST, AAZ_HEADROOM_DUTY, AAZ_SAT_DUTY, 0.7};
        gone = aaz_headroom_gone(&cfg, wt, wd, wc, (int)AZ_WIN_N, (double)AAZ_GB_SAMPLE_S, w->kp_use[k], (double)w->rate_c_per_hr / 3600.0, &m);
    }
    if (m_out) *m_out = m;
    return gone;
}

/* ATHEADROOM P4, rule HR-C with the reach test (variant B6). The per-zone window sums sit in the dwell scratch (no stack arrays). One call per climb
 * sample. A held reading in the window, or a zone without k' or checkpoint duty: no judgement, the count stays (a gap in the data is not a failed judgement).
 * No zone at the rail (10 min mean command at AAZ_SAT_DUTY) resets the count, like a judged sample not at or over the duty with the reach test passed: the stop needs
 * 10 min in a row. A planned lower level (t_plan_c, atplan) switches the rule off. Here w->t_test_c is always the STATED level: it only changes when the checkpoint plans a
 * lower one (the first return) or az_enter_settle runs (the phase is then no longer CLIMB or RAMP), and this function runs only in CLIMB or on the single ramp. */
AZF_NOINLINE bool az_ws_climb_common(az_ws_t *w, uint8_t *zone_out)
{
    AZ_OUTSIDE_LOCK("climb common judgement");
    if (w->nz < 2u || !w->cp_done || w->t_plan_c > 0.0f || w->cw_n < AZ_WIN_N) return false; /* a planned lower level (atplan) already carries the reach: no second lowering */
    const bool store = (w->hrc_win_n++ % AZ_WIN_N) == 0u;
    for (uint16_t j = 0; j < AZ_WIN_N; j++) if (w->cw_h[j]) return false;
    double *wt = w->dwd, *u = w->dwd + AZ_WIN_N, *r = u + AAZ_MAX_ZONES;
    bool rail = false;
    for (uint8_t k = 0; k < w->nz; k++) {
        double mu = 0.0, mc = 0.0;
        for (uint16_t j = 0; j < AZ_WIN_N; j++) {
            const uint16_t src = (uint16_t)((w->cw_pos + j) % AZ_WIN_N);
            wt[j] = (double)w->cw_t[k][src];
            mu += (double)w->cw_d[k][src];
            mc += (double)w->cw_c[k][src];
        }
        u[k] = mu / (double)AZ_WIN_N;
        r[k] = aaz_ls_slope(wt, (int)AZ_WIN_N, (double)AAZ_GB_SAMPLE_S);
        if (mc / (double)AZ_WIN_N >= AAZ_SAT_DUTY) rail = true;
    }
    double p = 0.0;
    int zf = 0;
    if (!aaz_headroom_common(u, r, w->kp_use, w->u_cp, (int)w->nz, &p, &zf)) return false;
    const double t_now = (double)w->last_good_c[zf];
    if (store && isfinite(t_now)) {
        if (w->hrc_pn >= AZ_HRC_RING) {
            memmove(w->hrc_t, w->hrc_t + 1, (AZ_HRC_RING - 1u) * sizeof(float));
            memmove(w->hrc_p, w->hrc_p + 1, (AZ_HRC_RING - 1u) * sizeof(float));
            w->hrc_pn = AZ_HRC_RING - 1u;
        }
        w->hrc_t[w->hrc_pn] = (float)t_now;
        w->hrc_p[w->hrc_pn] = (float)p;
        w->hrc_pn++;
    }
    if (!rail) { w->hrc_n = 0u; return false; } /* L1: a stretch without a zone at the rail is not 10 min in a row */
    const double p_reach = aaz_reach_power(w->hrc_t, w->hrc_p, (int)w->hrc_pn, t_now, AAZ_HRC_SPAN_C, p, (double)w->t_test_c);
    w->hrc_n = (p >= AAZ_HRC_DUTY && p_reach > AAZ_HRC_REACH_LIMIT) ? (uint16_t)(w->hrc_n + 1u) : 0u;
    if (w->hrc_n < AZ_HRC_SUSTAIN_SAMPLES) return false;
    *zone_out = (uint8_t)zf;
    return true;
}

void az_ws_freeze_kw(az_ws_t *w)
{
    w->kw_ok = w->cw_n >= AZ_WIN_N;
    if (!w->kw_ok) return;
    for (uint8_t k = 0; k < w->nz; k++) {
        for (uint16_t j = 0; j < AZ_WIN_N; j++) {
            const uint16_t src = (uint16_t)((w->cw_pos + j) % AZ_WIN_N);
            w->kw_t[k][j] = w->cw_t[k][src];
            w->kw_d[k][j] = w->cw_d[k][src];
            w->kw_h[j] = w->cw_h[src];
        }
    }
}

/* Mean reading of zone k over the last AZ_BAND_SAMPLES samples (5 min): the heater's own switching (a 10 s window against a small kiln's
 * tau) moves the instantaneous reading by more than the band on a small kiln, the 5 min mean is what "in band" means. */
static float az_cw_mean_t(const az_ws_t *w, uint8_t k)
{
    float m = 0.0f;
    for (uint16_t j = 1u; j <= AZ_BAND_SAMPLES; j++) m += w->cw_t[k][(w->cw_pos + AZ_WIN_N - j) % AZ_WIN_N];
    return m / (float)AZ_BAND_SAMPLES;
}

bool az_ws_band_step(az_ws_t *w, float t_c)
{
    bool in = w->cw_n >= AZ_BAND_SAMPLES;
    for (uint8_t k = 0; in && k < w->nz; k++) {
        const float m = az_cw_mean_t(w, k);
        in = isfinite(m) && fabsf(m - t_c) <= AZ_BAND_C;
    }
    w->band_run = in ? (uint16_t)(w->band_run + 1u) : 0u;
    if (w->band_run < AZ_BAND_SAMPLES) return false;
    const uint16_t first = (uint16_t)((w->cw_pos + AZ_WIN_N - AZ_BAND_SAMPLES) % AZ_WIN_N); /* the dwell counts from the start of the in-band stretch */
    for (uint8_t k = 0; k < w->nz; k++) {
        for (uint16_t j = 0; j < AZ_BAND_SAMPLES; j++) w->dwell_u[k][j] = w->cw_d[k][(first + j) % AZ_WIN_N];
    }
    w->dwell_n = AZ_BAND_SAMPLES;
    return true;
}

bool az_ws_pinned_out_of_band(const az_ws_t *w, float t_c, uint8_t *zone_out)
{
    _Static_assert(AZ_PIN_SAMPLES == AZ_WIN_N, "the pin test reads the whole 10 min ring (cw_c from index 0, cw_t oldest at cw_pos)");
    if (w->cw_n < AZ_PIN_SAMPLES) return false;
    for (uint8_t k = 0; k < w->nz; k++) {
        float m = 0.0f;
        for (uint16_t j = 0; j < AZ_PIN_SAMPLES; j++) m += w->cw_c[k][j];
        m /= (float)AZ_PIN_SAMPLES;
        if (!(m >= AZ_PIN_DUTY) || fabsf(az_cw_mean_t(w, k) - t_c) <= AZ_BAND_C) continue;
        /* 10 min least-squares slope of the reading (oldest at cw_pos): a zone still rising can get there, only a flat one cannot */
        double sx = 0.0, sxy = 0.0, sy = 0.0;
        for (uint16_t j = 0; j < AZ_PIN_SAMPLES; j++) {
            const double y = (double)w->cw_t[k][(w->cw_pos + j) % AZ_WIN_N];
            sx += (double)j, sxy += (double)j * y, sy += y;
        }
        const double n = (double)AZ_PIN_SAMPLES, den = n * (n * (n - 1.0) * (2.0 * n - 1.0) / 6.0) - sx * sx;
        const double slope_c_min = (n * sxy - sx * sy) / den * 60.0 / (double)AAZ_GB_SAMPLE_S;
        if (!(slope_c_min > (double)AZ_PIN_SLOPE_C_MIN)) { /* NaN slope: cannot tell, stops (fail closed) */
            if (zone_out) *zone_out = w->zi[k];
            return true;
        }
    }
    return false;
}
/* AT-FIT (c): the mirror of az_ws_pinned_out_of_band for a zone ABOVE the band: its 10 min mean commanded duty is at or under AZ_LOW_PIN_DUTY and its reading is
 * flat or rising (a zone that is only coasting down into the band falls faster than AZ_PIN_SLOPE_C_MIN C/min and will arrive). NaN slope: cannot tell, not pinned
 * (the run is not ended on an unreadable window; the 4 h settle limit still bounds it). */
bool az_ws_pinned_low_above_band(const az_ws_t *w, float t_c, uint8_t *zone_out)
{
    _Static_assert(AZ_PIN_SAMPLES == AZ_WIN_N, "the pin test reads the whole 10 min ring (cw_c from index 0, cw_t oldest at cw_pos)");
    if (w->cw_n < AZ_PIN_SAMPLES) return false;
    for (uint8_t k = 0; k < w->nz; k++) {
        float m = 0.0f;
        for (uint16_t j = 0; j < AZ_PIN_SAMPLES; j++) m += w->cw_c[k][j];
        m /= (float)AZ_PIN_SAMPLES;
        if (!(m <= AZ_LOW_PIN_DUTY) || !(az_cw_mean_t(w, k) - t_c > AZ_BAND_C)) continue;
        double sx = 0.0, sxy = 0.0, sy = 0.0;
        for (uint16_t j = 0; j < AZ_PIN_SAMPLES; j++) {
            const double y = (double)w->cw_t[k][(w->cw_pos + j) % AZ_WIN_N];
            sx += (double)j, sxy += (double)j * y, sy += y;
        }
        const double n = (double)AZ_PIN_SAMPLES, den = n * (n * (n - 1.0) * (2.0 * n - 1.0) / 6.0) - sx * sx;
        const double slope_c_min = (n * sxy - sx * sy) / den * 60.0 / (double)AAZ_GB_SAMPLE_S;
        if (isfinite(slope_c_min) && slope_c_min >= -(double)AZ_PIN_SLOPE_C_MIN) {
            /* M1: only once every other tuned zone has arrived (5 min mean at or over the band's lower edge); neighbours still climbing at full power are what heats it */
            bool arrived = true;
            for (uint8_t o = 0; o < w->nz; o++) {
                if (o != k && !(az_cw_mean_t(w, o) >= t_c - AZ_BAND_C)) arrived = false;
            }
            if (!arrived) continue;
            if (zone_out) *zone_out = w->zi[k];
            return true;
        }
    }
    return false;
}
void az_ws_dwell_add(az_ws_t *w)
{
    if (w->dwell_n >= AZ_DWELL_N) return;
    for (uint8_t k = 0; k < w->nz; k++) w->dwell_u[k][w->dwell_n] = w->s_d[k];
    w->dwell_n++;
}

int az_dwell_conv_lag(double tau_s, int n)
{
    int lag = AZ_DWELL_CONV_LAG;
    if (isfinite(tau_s) && tau_s > 0.0) {
        const double want = ceil(AZ_DWELL_CONV_TAU_FRAC * tau_s / (double)AAZ_GB_SAMPLE_S);
        if (want > (double)lag) lag = want > (double)(n / 2) ? n / 2 : (int)want;
    }
    return lag;
}

AZF_NOINLINE void az_ws_dwell_fit_one(az_ws_t *w, uint8_t k)
{
    az_ws_dwell_fit_range(w, k, 0u, w->dwell_n);
}

/* The stop rule's fit, stationarity and convergence tests on dwell_u[k][from .. from + nn). */
AZF_NOINLINE void az_ws_dwell_fit_range(az_ws_t *w, uint8_t k, uint16_t from, uint16_t nn)
{
    w->dw_need_at = 0xFFFFu;                                  /* the fit changes the provisional K: the cached testing time is stale */
    AZ_OUTSIDE_LOCK("dwell fit");
    const int n = (int)nn;
    for (int j = 0; j < n; j++) w->dwd[j] = (double)w->dwell_u[k][from + j];
    const double *pu = w->dwd;
    const bool ok = aaz_dwell_balance(&pu, 1, n, (double)AAZ_GB_SAMPLE_S, (double)w->t_test_c, (double)w->t_amb_c, NULL, (double)w->hold_tau_s, &w->dz);
    w->dz_ok[k] = ok;
    w->dz_soaked[k] = ok && w->dz.soaked[0];
    w->dz_uinf[k] = ok ? w->dz.u_inf[0] : NAN;
    /* u_inf convergence reuses the balance's all-n fit (one more fit, not two), on the raw series; K_i is the raw fit. */
    w->dz_conv[k] = ok && aaz_exp_fit_converged_with(w->dwd, n, az_dwell_conv_lag(w->dz.fit[0].tau_s, n), (double)AAZ_GB_SAMPLE_S, AZ_CP_TOL, &w->dz.fit[0]);
    if (ok) { /* the stop rule's stationarity on the raw series (K_i is the raw fit too) */
        /* the stationarity window is never shorter than 5 min: a one-zone kiln's 60 s on-tick boxcar is noise against 2 % over a 4-sample window,
         * and a short-tau kiln would otherwise get fewer than the 6 samples the test needs. */
        const double span_floor = (double)AZ_BAND_SAMPLES * (double)AAZ_GB_SAMPLE_S / AAZ_STATIONARY_WIN_OF_TAU; /* the window is 0.3 of this: AZ_BAND_SAMPLES samples */
        const double floor_s = (double)w->hold_tau_s > span_floor ? (double)w->hold_tau_s : span_floor;
        w->dz_soaked[k] = aaz_stationary(w->dwd, n, (double)AAZ_GB_SAMPLE_S, w->dz.fit[0].tau_s, floor_s);
        /* ATHEADROOM P2: the mean of the last stationarity window (the same window aaz_stationary compares: 0.3 of max(tau, floor), at least 6 samples). */
        w->dz_wmean[k] = 0.0;
        const double tau_w = floor_s > (double)w->dz.fit[0].tau_s ? floor_s : (double)w->dz.fit[0].tau_s;
        const int win = (int)ceil(AAZ_STATIONARY_WIN_OF_TAU * tau_w / (double)AAZ_GB_SAMPLE_S);
        if (w->dz_soaked[k] && win >= 6 && 2 * win <= n) {
            double m = 0.0;
            for (int j = n - win; j < n; j++) m += w->dwd[j];
            m /= (double)win;
            if (isfinite(m) && m > 0.0) w->dz_wmean[k] = m;
            else w->dz_soaked[k] = false; /* no usable window mean: fail closed, not stationary */
        }
    }
}

/* ATDWELL-A (candidate A of docs/sim/ATDWELL2_STUDY.md), in plain words. Today's rule runs first and is unchanged. Only when it fails and the dwell is at least 120 min old does each
 * zone it fails for get the same fit, stationarity and convergence tests on the LAST 60 min of its duties alone (a disturbance early in the dwell then no longer spoils the whole
 * history). A zone takes the window's fit only if the trend floor holds too: the least-squares slope over the whole 60 min window, carried over 2 more hours, stays under a floor that rises with the age of the dwell (ATDWELL-P2: 3 % up to
 * 120 min, 7.5 % at 180 min, 12 % at 240 min; a kiln still creeping faster is not called soaked; two 15 min means had a standard deviation of 3.6 to 4.9 % on a settled zone). A creep that fades as exp(-t/q) can pass with
 * the hold duty still wrong by about the floor x q / 2 h of its value (up to 12 % x q / 2 h late in the dwell), which is the rule's residual error. All or nothing: unless every zone passes by one of the two
 * routes, the zones' per-zone state (ok, soaked, conv, u_inf, window mean: everything az_ws_dwell_soaked, _take_unconverged and _result read) is restored exactly and the dwell goes on,
 * so the END OF THE HOLD can only come earlier than today, never later (the run as a whole can end later, because the saved time may now fit a relay test that today's rule skips, and an extra
 * relay test can also trip a guard), and a run today's rule accepts is not touched. The zones that pass today's route keep it; the others carry the window's
 * values, so u_inf, the window mean, the two-point gain and the relay's centre all come from the window that was accepted. One zone per tick (the engine task's budget). */
AZF_NOINLINE void az_ws_sc_abort(az_ws_t *w)
{
    if (!w->sc_active) return;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->dz_ok[k] = w->sc_s_ok[k], w->dz_soaked[k] = w->sc_s_soaked[k], w->dz_conv[k] = w->sc_s_conv[k];
        w->dz_uinf[k] = w->sc_s_uinf[k], w->dz_wmean[k] = w->sc_s_wmean[k];
    }
    w->sc_active = false;
    w->sc_pending = 0u;
}

/* TCNOISE: a zone latched by the thermocouple-noise detector (w->tcn_mask, a result flag only) is NOT excluded from the second chance: its last 60 min are judged by the same tests as any zone's, and its result keeps the
 * TC_DISTURBED flag (az_result_build sets it from tcn_mask on every path). The noise detector never changes a command, a guard or an acceptance. */
AZF_NOINLINE bool az_ws_sc_begin(az_ws_t *w)
{
    const unsigned n = w->dwell_n;
    w->sc_active = false;
    w->sc_pending = 0u;
    if (w->cap_fin || w->nz < AZ_DWELL_SECOND_MIN_ZONES || n < AZ_DWELL_SECOND_MIN_SAMPLES || n < 2u * AZ_DWELL_SECOND_WIN_SAMPLES || az_ws_dwell_soaked(w)) return false;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->sc_s_ok[k] = w->dz_ok[k], w->sc_s_soaked[k] = w->dz_soaked[k], w->sc_s_conv[k] = w->dz_conv[k];
        w->sc_s_uinf[k] = w->dz_uinf[k], w->sc_s_wmean[k] = w->dz_wmean[k];
        if (!(w->dz_ok[k] && w->dz_soaked[k] && w->dz_conv[k])) w->sc_pending = (uint8_t)(w->sc_pending | (1u << k));
    }
    w->sc_n = (uint16_t)n;
    w->sc_ok = true;
    w->sc_active = true;
    return true;
}

/* ATDWELL-P2: 3 % per 2 h up to 120 min of dwell, then rising linearly to 12 % at 240 min (the ownerkiln3 middle zone still creeps 4 to 15 % per 2 h there; AT_OWNERKILN3_STUDY section 4). */
double az_dwell_second_floor(unsigned n)
{
    if (n <= AZ_DWELL_SECOND_MIN_SAMPLES) return AZ_DWELL_SECOND_TREND_FRAC;
    if (n >= AZ_DWELL_N) return AZ_DWELL_SECOND_TREND_FRAC_MAX;
    const double t = (double)(n - AZ_DWELL_SECOND_MIN_SAMPLES) / (double)(AZ_DWELL_N - AZ_DWELL_SECOND_MIN_SAMPLES);
    return AZ_DWELL_SECOND_TREND_FRAC + (AZ_DWELL_SECOND_TREND_FRAC_MAX - AZ_DWELL_SECOND_TREND_FRAC) * t;
}

AZF_NOINLINE int az_ws_sc_step(az_ws_t *w)
{
    if (!w->sc_active) return -1;
    if (w->cap_fin) {
        az_ws_sc_abort(w);
        return -1;
    }
    if (w->sc_ok && w->sc_pending != 0u) {
        uint8_t k = 0;
        while (!(w->sc_pending & (1u << k))) k++;
        w->sc_pending = (uint8_t)(w->sc_pending & ~(1u << k));
        const unsigned n = w->sc_n, wn = AZ_DWELL_SECOND_WIN_SAMPLES;
        /* least-squares slope over the whole window, carried over 2 more hours (two 15 min means were too noisy: sd 3.6-4.9 % against a 3 % limit) */
        double sy = 0.0, sty = 0.0;
        const double c = 0.5 * (double)(wn - 1u);
        for (unsigned j = 0; j < wn; j++) {
            const double y = (double)w->dwell_u[k][n - wn + j];
            sy += y, sty += ((double)j - c) * y;
        }
        const double m2 = sy / (double)wn;
        const double var = (double)wn * ((double)wn * (double)wn - 1.0) / 12.0;  /* sum of (j - c)^2 */
        const double extrap = sty / var / (double)AAZ_GB_SAMPLE_S * 7200.0;
        const bool floor_ok = m2 > 0.0 && fabs(extrap) <= az_dwell_second_floor(n) * m2;
        az_ws_dwell_fit_range(w, k, (uint16_t)(n - wn), (uint16_t)wn);
        if (!(floor_ok && w->dz_ok[k] && w->dz_soaked[k] && w->dz_conv[k])) w->sc_ok = false;
    }
    if (w->sc_ok && w->sc_pending != 0u) return 0;
    if (!w->sc_ok) {
        az_ws_sc_abort(w);
        return -1;
    }
    w->flags |= AUTOTUNE_AZ_FLAG_DWELL_LAST_HOUR;             /* the result is marked: accepted on the last hour */
    w->sc_active = false;                                     /* every zone passed: the per-zone state now belongs to the accepted window (zones on today's route are untouched) */
    return 1;
}

AZF_NOINLINE bool az_ws_dwell_second_chance(az_ws_t *w)
{
    if (!az_ws_sc_begin(w)) return false;
    int r = 0;
    while (r == 0) r = az_ws_sc_step(w);
    return r > 0;
}

bool az_ws_dwell_soaked(const az_ws_t *w)
{
    for (uint8_t k = 0; k < w->nz; k++) {
        if (!w->dz_ok[k] || !w->dz_soaked[k] || !w->dz_conv[k]) return false;
    }
    return true;
}

/* ATHEADROOM P2, the per-zone acceptance rule, in plain words. The dwell is "soaked" (az_ws_dwell_soaked) when every zone's fit is ok, the zone is
 * stationary (its last two windows agree within 2 %) AND its fitted hold duty u_inf converged. The run is only "not soaked" now when a zone's fit
 * failed or a zone is NOT stationary (az_ws_dwell_acceptable). A zone that is stationary and fitted but whose u_inf did not converge keeps the run
 * soaked: it takes the mean delivered duty of its last stationarity window as its hold duty (instead of the extrapolated u_inf) and carries the
 * per-zone result flag UNCONVERGED. The dwell itself still runs on to the 4 h maximum while a zone is unconverged (it stops early only when all converge). */
bool az_ws_dwell_acceptable(const az_ws_t *w)
{
    for (uint8_t k = 0; k < w->nz; k++) {
        if (!w->dz_ok[k] || !w->dz_soaked[k]) return false;
        /* an unconverged zone must be stationary AND its last-window mean and its full-fit u_inf must agree (AZ_UNCONV_AGREE_FRAC of the window mean): a zone still
         * creeping along a long tail passes the 2 % window test and could otherwise carry the window mean (now the midpoint with the fit), which then sits on the wrong side of the true asymptote */
        if (!w->dz_conv[k] && !(fabs(w->dz_wmean[k] - w->dz_uinf[k]) <= AZ_UNCONV_AGREE_FRAC * w->dz_wmean[k])) return false;
    }
    return true;
}

/* Called when the dwell ends acceptable: every ok + stationary zone whose u_inf did not converge (its mean and fit agree, az_ws_dwell_acceptable) takes the MIDPOINT of its last-window mean and its full-fit u_inf as its hold duty. */
void az_ws_dwell_take_unconverged(az_ws_t *w)
{
    w->dz_unconv = 0u;
    for (uint8_t k = 0; k < w->nz; k++) {
        if (w->dz_ok[k] && w->dz_soaked[k] && !w->dz_conv[k] && w->dz_wmean[k] > 0.0) {
            w->dz_uinf[k] = 0.5 * (w->dz_wmean[k] + w->dz_uinf[k]);
            w->dz_unconv = (uint8_t)(w->dz_unconv | (1u << k));
        }
    }
}

AZF_NOINLINE bool az_ws_dwell_result(az_ws_t *w)
{
    AZ_OUTSIDE_LOCK("dwell result");
    w->dw_two_pt = 0u;
    double sum = 0.0;
    for (uint8_t k = 0; k < w->nz; k++) {
        if (!w->dz_ok[k] || !(w->dz_uinf[k] > 0.0) || !isfinite(w->dz_uinf[k])) return false;
        sum += w->dz_uinf[k];
    }
    const double mean = sum / (double)w->nz;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->dw_k[k] = ((double)w->t_test_c - (double)w->t_amb_c) / w->dz_uinf[k];
        w->dw_w[k] = w->dz_uinf[k] / mean;
        w->dw_kp[k] = 0.0;
        if (!w->cp_done || !isfinite(w->u_cp[k]) || !(w->u_cp[k] > 0.0)) continue;
        /* The check at T_test (plan 2.1): the checkpoint model's prediction against the measured hold, then the exact two-point refit. */
        if (w->has_curve[k] && aaz_mismatch_flag(aaz_loss_u(&w->loss[k], (double)w->t_test_c), w->dz_uinf[k])) w->flags |= AUTOTUNE_AZ_FLAG_MISMATCH;
        aaz_loss_t m2;
        if (!aaz_loss_two_point((double)w->t_amb_c, (double)w->t_cp_c, w->u_cp[k], (double)w->t_test_c, w->dz_uinf[k], &m2)) continue;
        w->loss[k] = m2;
        w->has_curve[k] = true;
        w->dw_two_pt |= (uint8_t)(1u << k);
        if (!w->kw_ok) continue;
        bool kw_held = false;
        for (uint16_t j = 0; j < AZ_WIN_N; j++) if (w->kw_h[j] & (1u << k)) kw_held = true;
        if (kw_held) { w->kp_held_zones |= (uint8_t)(1u << k); continue; } /* tcdrop H1: the dwell-entry k' is withheld, never biased */
        double tw = 0.0, um = 0.0, kd = 0.0;
        for (uint16_t j = 0; j < AZ_WIN_N; j++) {
            w->dwd[j] = (double)w->kw_t[k][j];
            w->dwd[AZ_WIN_N + j] = (double)w->kw_d[k][j];
            tw += w->dwd[j];
            um += w->dwd[AZ_WIN_N + j];
        }
        tw /= (double)AZ_WIN_N;
        um /= (double)AZ_WIN_N;
        if (um < AAZ_SAT_DUTY && aaz_kprime(w->dwd, w->dwd + AZ_WIN_N, (int)AZ_WIN_N, (double)AAZ_GB_SAMPLE_S, aaz_loss_u(&m2, tw), tw, 0.0, NULL, &kd, NULL)) {
            w->dw_kp[k] = kd;
        }
    }
    w->dwell_valid = true;
    return true;
}

bool az_ws_note_aux(az_ws_t *w, uint8_t mask)
{
    if (mask == w->aux_mask) return false;
    w->aux_mask = mask;
    if (w->ph != AZ_P_DWELL && w->ph != AZ_P_SETTLE) return false;
    w->flags |= AUTOTUNE_AZ_FLAG_AUX_RESTART;
    w->ph = AZ_P_SETTLE; /* the window restarts: back to the in-band wait, the dwell store counts again from there */
    w->dwell_n = 0u;
    w->dw_need_at = 0xFFFFu;
    w->band_run = 0u;
    w->dwell_pending = 0u;
    w->sc_active = false;
    w->sc_pending = 0u;
    memset(w->dz_ok, 0, sizeof(w->dz_ok));
    return true;
}
