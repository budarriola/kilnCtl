#include "autotune_engine_internal.h"
#include "autotune_boot_pi.h"

/* All-zones (M1) autotune, E3k: the fits and stores behind the bring-up and checkpoint (docs/AUTOTUNE_ALL_ZONES_PLAN.md
 * "E3 split", Q4, Q6, Q10-Q12, Q17). Pure functions on the PSRAM workspace az_ws_t: no s_at, no locks, no executor. The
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
        if (ok) {
            w->last_good_c[k] = sn->zone[z].reading_c;
            w->invalid_ticks[k] = 0u;
        } else if (w->invalid_ticks[k] < 255u) {
            w->invalid_ticks[k]++;
        }
        w->acc_t[k] += w->last_good_c[k] * wt; /* an invalid tick repeats the last finite reading (the caller aborts on a run of them) */
        w->acc_c[k] += az_clamp01(sn->zone[z].duty) * wt;
        w->acc_on[k] = (uint16_t)(w->acc_on[k] + sn->zone[z].on_ticks);
    }
    w->acc_w = (uint16_t)(w->acc_w + sn->ticks);
    if (w->acc_w < AZ_SAMPLE_TICKS) return false;
    const float inv = 1.0f / (float)w->acc_w;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->s_t[k] = w->acc_t[k] * inv;
        w->s_c[k] = az_clamp01(w->acc_c[k] * inv);
        w->bx[k][w->bx_pos] = az_clamp01((float)w->acc_on[k] * inv);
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
    for (uint8_t k = 0; k < w->nz; k++) aaz_gb_tick(&w->gb[k], (double)w->s_t[k], (double)w->s_c[k]);
    if (!w->win_frozen) {
        for (uint8_t k = 0; k < w->nz; k++) {
            w->win_t[k][w->win_pos] = w->s_t[k];
            w->win_u[k][w->win_pos] = w->s_d[k];
        }
        w->win_pos = (uint16_t)((w->win_pos + 1u) % AZ_WIN_N);
        if (w->win_n < AZ_WIN_N) w->win_n++;
    }
    if (!record_ramp) {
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
        if (w->kcold_set[k]) continue;
        const uint8_t z = w->zi[k];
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
 * 2 % AND two fitted tau_u have passed. A zone whose fit fails is not converged. */
AZF_NOINLINE bool az_ws_hold_converged(az_ws_t *w)
{
    AZ_OUTSIDE_LOCK("checkpoint convergence fit");
    if (w->hold_n < 16u) return false;
    for (uint8_t k = 0; k < w->nz; k++) {
        for (uint16_t j = 0; j < w->hold_n; j++) w->dscr[0][j] = (double)w->hold_u[k][j];
        aaz_exp_fit_t full;
        memset(&full, 0, sizeof(full));
        if (!aaz_exp_fit_converged(w->dscr[0], (int)w->hold_n, AZ_CP_LAG_SAMPLES, (double)AAZ_GB_SAMPLE_S, AZ_CP_TOL, &full)) return false;
        if ((double)w->hold_n * (double)AAZ_GB_SAMPLE_S < 2.0 * full.tau_s) return false;
    }
    return true;
}

/* k' of zone k over the last window of ramp 1 against hold duty `u_hold0` at T_cp (unrolls the ring into dscr). */
static AZF_NOINLINE bool az_win_kprime(az_ws_t *w, uint8_t k, double u_hold0, double t_hold_c, double du_dt, double *kp_out)
{
    if (w->win_n < AZ_WIN_N) return false;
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

void az_ws_checkpoint(az_ws_t *w, bool converged, double run_est_s)
{
    AZ_OUTSIDE_LOCK("checkpoint fit");
    w->cp_converged = converged;
    bool all_curve = true;
    double kramp = 0.0, tau_max = 0.0;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->u_cp[k] = NAN; /* fail closed: a zone whose hold cannot be fitted has NaN headroom, which stops the run */
        w->kp_use[k] = 0.0;
        for (uint16_t j = 0; j < w->hold_n; j++) w->dscr[0][j] = (double)w->hold_u[k][j];
        aaz_exp_fit_t hf;
        memset(&hf, 0, sizeof(hf));
        if (w->hold_n >= 8u && aaz_exp_fit(w->dscr[0], (int)w->hold_n, (double)AAZ_GB_SAMPLE_S, 0.0, &hf)) w->u_cp[k] = hf.u_inf;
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
    aaz_cp_plan_t plan;
    aaz_checkpoint_plan(w->u_cp, (int)w->nz, run_est_s, (double)AUTOTUNE_AZ_RUN_CAP_S, converged, &plan);
    w->cp_stop = plan.stop;
    if (plan.stop) {
        w->flags |= AUTOTUNE_AZ_FLAG_CP_STOP;
        bool headroom = false;
        for (uint8_t k = 0; k < w->nz; k++) headroom = headroom || !isfinite(w->u_cp[k]) || (converged && w->u_cp[k] >= AAZ_HEADROOM_DUTY);
        const bool estimate = AUTOTUNE_AZ_RUN_CAP_S > 0 && (run_est_s > (double)AUTOTUNE_AZ_RUN_CAP_S || !isfinite(run_est_s));
        if (headroom) w->flags |= AUTOTUNE_AZ_FLAG_CP_HEADROOM;
        if (estimate) w->flags |= AUTOTUNE_AZ_FLAG_CP_ESTIMATE;
    }
    if (plan.unconverged) w->flags |= AUTOTUNE_AZ_FLAG_CP_UNCONVERGED;
    w->cp_done = true;
}

/* Q4. Duty backoff: x0.85 per 5 min while the mean commanded duty over the zones is above 0.85 (floor 25 % of the rate),
 * and in ramp 2 the curve cap 0.8 k'_ramp (0.9 - u_hold(T)) from the checkpoint's hold-duty curve (floor 20 % of the
 * commanded rate). Never raises the rate above the commanded one. */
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
        bool all = true;
        double tm = 0.0, uh = 0.0;
        for (uint8_t k = 0; k < w->nz; k++) {
            all = all && w->has_curve[k];
            tm += (double)w->s_t[k] / (double)w->nz;
        }
        if (all) {
            for (uint8_t k = 0; k < w->nz; k++) {
                const double u = aaz_loss_u(&w->loss[k], tm);
                if (u > uh) uh = u;
            }
            double cap = AZ_RATE_CAP_MARGIN * w->kramp * (AZ_RATE_CAP_DUTY - uh) * 3600.0;
            const double floor_c = (double)AZ_RATE_CAP_FLOOR_FRAC * (double)w->rate0_c_per_hr;
            if (cap < floor_c) cap = floor_c;
            if (cap < rate) rate = cap;
        }
    }
    if (fabs(rate - (double)w->rate_c_per_hr) > 0.01 * (double)w->rate_c_per_hr) {
        w->rate_c_per_hr = (float)rate;
        return true;
    }
    return false;
}

float az_ws_est_remaining_s(const az_ws_t *w, float mean_c, bool in_candle_hold, bool in_candle_ramp)
{
    const float rate = w->rate_c_per_hr > 1.0f ? w->rate_c_per_hr : 1.0f;
    float t = 0.0f, at = mean_c;
    if (w->ph == AZ_P_RAMP) {
        if (in_candle_ramp) {
            t += (AUTOTUNE_AZ_CANDLE_TARGET_C - at) / w->candle_rate_c_per_hr * 3600.0f + AUTOTUNE_AZ_CANDLE_HOLD_S;
            at = AUTOTUNE_AZ_CANDLE_TARGET_C;
        } else if (in_candle_hold) {
            const float done = (float)w->dwell_ticks;
            t += done < AUTOTUNE_AZ_CANDLE_HOLD_S ? AUTOTUNE_AZ_CANDLE_HOLD_S - done : 0.0f;
            at = AUTOTUNE_AZ_CANDLE_TARGET_C;
        }
        if (w->seg_cp != AZ_SEG_NONE) {
            if (w->t_cp_c > at) t += (w->t_cp_c - at) / rate * 3600.0f;
            t += AUTOTUNE_AZ_CP_HOLD_EXPECTED_S;
            at = w->t_cp_c;
        }
    } else if (w->ph == AZ_P_HOLD) {
        const float done = (float)w->hold_n * (float)AAZ_GB_SAMPLE_S;
        t += done < AUTOTUNE_AZ_CP_HOLD_EXPECTED_S ? AUTOTUNE_AZ_CP_HOLD_EXPECTED_S - done : 0.0f;
        at = w->t_cp_c;
    }
    if (w->t_test_c > at) t += (w->t_test_c - at) / rate * 3600.0f;
    return t + AUTOTUNE_AZ_DWELL_EXPECTED_S + AUTOTUNE_AZ_RELAY_EXPECTED_S;
}

/* The bring-up schedule (plan 2.1): candle (ramp to 120 C at min(80, rate), hold 1 h) when the coldest zone starts below
 * 120 C, the T_cp ramp with an open-ended checkpoint hold when T_cp is at least 100 C past the candle or the start, then
 * the ramp to the nominal T_test (a 1 min hold: the climb detector, E3l, normally ends it with a hold-now). Every tuned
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
        s->dwell_min = 1u;
        w->seg_final = n++;
    }
    w->prof.segment_count = n;
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        if (!(tuned_mask & (1u << z))) continue;
        float mx = 0.0f, mn = 0.0f;
        (void)zones_config_get_temp_limits(z, &mx, &mn);
        if (!boot_pi_args_ok(boot_pi_start_kp(mx), mx, w->t_amb_c)) {
            if (err) snprintf(err, err_cap, "zone %u has no valid max temperature for the bootstrap PI", (unsigned)z);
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
