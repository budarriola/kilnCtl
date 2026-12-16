#include "autotune_engine_internal.h"

/* All-zones (M1) autotune, E3m: the weak / dead element aborts (docs/AUTOTUNE_ALL_ZONES_PLAN.md section 2.2, "Weak or dead element").
 * Pure functions on the PSRAM workspace az_ws_t, called once per completed 10 s sample from the engine tick (autotune_engine_allzones.c),
 * engine task, no lock held. Everything reads the rolling 10 min window cw_* (az_ws_win_push); the only state added to the workspace is
 * gd_app / gd_weak[] / gd_pin[] (about 14 B). Locals are scalars only (the autotune_engine stack ceiling).
 *
 *  - Ramp rate test: a zone's 10 min least-squares dT/dt stays under 30 % of k'_i (u_i - u_hold,i(T)) (u_i the delivered duty, k' from the
 *    checkpoint when it exists, else the cold-start tangent latched by az_ws_note_kprime; u_hold from the checkpoint's hold-duty curve, else 0
 *    in the cold part of ramp 1, below 35 % of the way to T_cp, where a hold duty is small; elsewhere before the checkpoint the test does not
 *    judge). The 10 min window is the plan's max(10 min, 3 L): the engine measures no dead time L, so the 3 L term is 0 (a six-sample judgment
 *    run, one minute, keeps a single noisy window from aborting).
 *  - Pinned duty: the mean commanded duty over the window is at least 0.95 and the zone's reading is NOT rising (10 min slope under 0.05 C/min:
 *    an underpowered zone at u = 1 that is still climbing is legitimate), sustained for max(10 min, 0.1 tau_est), in the checkpoint hold, the
 *    settle (in-band zones only: an out-of-band pinned zone is E3l's test_stop) and the dwell. The relay phase (E3o) calls the same judgment.
 *    A checkpoint-hold zone pinned and flat BELOW its setpoint is not dead (the rate test of the ramp would have said so): it is the reachable
 *    maximum and the run ends flagged (AZG_REACH).
 *  - CT confirm: only where a zone owns a CT channel. The engine has no per-zone CT yet (owner rule: skipped silently), so nothing here.
 *  - Budget: the dwell (90 min minimum) cannot finish inside the 16 h cap once the climb or the settle runs past cap - 90 min: the run ends
 *    flagged at the reachable max (AZG_REACH) instead of aborting at the cap. */

#if defined(_MSC_VER)
#define AZG_NOINLINE
#else
#define AZG_NOINLINE __attribute__((noinline))
#endif

#define AZG_RATE_FRAC 0.3f
#define AZG_LAG_C 5.0f            /* the zone must also read at least this far under its setpoint */
#define AZG_ANCHOR_MIN_S 1200u    /* the achieved rate is judged against an anchor at least 20 min old ... */
#define AZG_ANCHOR_RENEW_S 2400u  /* ... renewed every 40 min */
#define AZG_PROJ_SUSTAIN 30u      /* consecutive samples (5 min) the ramp-1 projection must fall short */
#define AZG_RATE_SUSTAIN 6u       /* consecutive weak judgments (samples) before the abort */
#define AZG_MIN_U 0.1f            /* the rate test judges only a zone driven at least this hard (delivered, 10 min mean) */
#define AZG_NEIGHBOUR_FRAC 0.5f   /* before the checkpoint a zone's k' is at least this fraction of the best neighbour's */
#define AZG_COLD_REL_C 40.0f      /* within this of ambient the hold duty is taken as 0 whatever the duty */
#define AZG_COLD_MIN_U 0.4f       /* ... and only at a delivered duty at least this (the hold duty is taken as 0 there) */
#define AZG_COLD_FRAC 0.35f       /* before the checkpoint curve exists the rate test judges below this fraction of the way to T_cp */
#define AZG_PIN_DUTY 0.95f
#define AZG_PIN_RISE_C_S (0.05f / 60.0f)
#define AZG_PIN_MIN_S 600.0f
#define AZG_PIN_TAU_FRAC 0.1f

/* Window statistics of one zone: mean reading, mean delivered and commanded duty, least-squares slope (C/s). */
static AZG_NOINLINE void azg_stats(const az_ws_t *w, uint8_t k, float *tm, float *ud, float *uc, float *slope)
{
    float st = 0.0f, sd = 0.0f, sc = 0.0f, sx = 0.0f;
    const float n = (float)AZ_WIN_N, xm = 0.5f * (n - 1.0f);
    for (uint16_t j = 0; j < AZ_WIN_N; j++) {
        const uint16_t src = (uint16_t)((w->cw_pos + j) % AZ_WIN_N); /* oldest first once the ring is full */
        st += w->cw_t[k][src];
        sd += w->cw_d[k][src];
        sc += w->cw_c[k][src];
        sx += ((float)j - xm) * w->cw_t[k][src];
    }
    *tm = st / n;
    *ud = sd / n;
    *uc = sc / n;
    *slope = sx / (n * (n * n - 1.0f) / 12.0f) / (float)AAZ_GB_SAMPLE_S;
}

/* The ramp rate test for one zone. True = this window's rise is under 30 % of the duty-scaled expectation. */
/* The best k' known for slot k: the checkpoint's, else the latched cold tangent, else the bootstrap's live warm-up estimate (0 = none). */
static AZG_NOINLINE double azg_k_known(const az_ws_t *w, const profile_exec_at_snapshot_t *sn, uint8_t k)
{
    if (w->cp_done && w->kp_use[k] > 0.0) return w->kp_use[k];
    if (w->gb[k].kprime_cold > 0.0) return w->gb[k].kprime_cold;
    const float live = sn->zone[w->zi[k]].kprime_c_per_s;
    return (live > 0.0f && isfinite(live)) ? (double)live : 0.0;
}

static AZG_NOINLINE bool azg_rate_weak(const az_ws_t *w, const profile_exec_at_snapshot_t *sn, uint8_t k, float tm, float ud, float slope, float lag_c)
{
    if (!(lag_c >= AZG_LAG_C)) return false; /* a zone that keeps up with its setpoint is not weak, however flat its window (a transient after a hold) */
    if (ud < AZG_MIN_U) return false; /* too little drive to judge a rise against: the zone may be coasting or cooling */
    double kp = azg_k_known(w, sn, k);
    if (!(w->cp_done && w->kp_use[k] > 0.0)) { /* before the checkpoint: a zone far weaker than its neighbours' warm-up k' is weak or dead, whatever it measured of itself */
        for (uint8_t j = 0; j < w->nz; j++) {
            if (j != k) kp = fmax(kp, AZG_NEIGHBOUR_FRAC * azg_k_known(w, sn, j));
        }
    }
    if (!(kp > 0.0) || !isfinite(kp)) return false; /* no k' yet: nothing to judge against */
    double uh = 0.0;
    if (w->cp_done && w->has_curve[k]) {
        uh = aaz_loss_u(&w->loss[k], (double)tm);
        if (!isfinite(uh)) return false;
    } else if (tm > w->t_amb_c + AZG_COLD_FRAC * (w->t_cp_c - w->t_amb_c) || (ud < AZG_COLD_MIN_U && tm > w->t_amb_c + AZG_COLD_REL_C)) {
        return false; /* hot part of ramp 1 and no hold curve yet, or a duty so low the unknown hold duty could be all of it */
    }
    const double expect = kp * ((double)ud - uh);
    if (!(expect > 0.0)) return false; /* at or below the hold duty: no rise is expected */
    return (double)slope < (double)AZG_RATE_FRAC * expect;
}

/* The phases the pinned-duty rule judges: the checkpoint hold, the settle and the dwell (E3o adds the relay phase here). */
static AZG_NOINLINE bool azg_pin_phase(az_p_t ph)
{
    return ph == AZ_P_HOLD || ph == AZ_P_SETTLE || ph == AZ_P_DWELL;
}

/* One pinned-duty judgment. 1 = pinned and flat and sustained long enough, 0 = not (counter reset by the caller). */
static AZG_NOINLINE bool azg_pinned(const az_ws_t *w, float tm, float uc, float slope)
{
    if (!azg_pin_phase(w->ph)) return false;
    if (!(uc >= AZG_PIN_DUTY)) return false;
    if (slope >= AZG_PIN_RISE_C_S) return false; /* still rising: an underpowered zone that has not stopped climbing */
    if (w->ph == AZ_P_SETTLE && fabsf(tm - w->t_test_c) > AZ_BAND_C) return false; /* out of band: E3l's test_stop owns it */
    return true;
}

az_guard_t az_guard_sample(az_ws_t *w, const profile_exec_at_snapshot_t *sn, uint32_t elapsed_s, uint8_t *zone_out)
{
    const bool ramp = (w->ph == AZ_P_RAMP || w->ph == AZ_P_CLIMB) && !sn->dwelling;
    if (ramp) {
        if (w->gd_app < 0xFFFFu) w->gd_app++;
    } else {
        w->gd_app = 0u;
    }
    if (w->cw_n < AZ_WIN_N) return AZG_NONE;
    const float tau = w->hold_tau_s > 0.0f ? w->hold_tau_s : w->tau_climb_s;
    float need_s = AZG_PIN_TAU_FRAC * (tau > 0.0f && isfinite(tau) ? tau : 0.0f);
    if (need_s < AZG_PIN_MIN_S) need_s = AZG_PIN_MIN_S;
    for (uint8_t k = 0; k < w->nz; k++) {
        float tm, ud, uc, slope;
        azg_stats(w, k, &tm, &ud, &uc, &slope);
        const bool weak = ramp && w->gd_app >= AZ_WIN_N && azg_rate_weak(w, sn, k, tm, ud, slope, sn->zone[w->zi[k]].setpoint_c - w->last_good_c[k]);
        w->gd_weak[k] = weak ? (uint16_t)(w->gd_weak[k] + 1u) : 0u;
        if (w->gd_weak[k] >= AZG_RATE_SUSTAIN) {
            *zone_out = w->zi[k];
            return AZG_ABORT;
        }
        /* ramp 1 re-runs the run estimate with the rate the zone achieves now (its 10 min mean against an anchor 20-40 min old: the 10 min
         * slope of a small kiln's wobbling reading is noise): even at that rate (an exponential approach only slows) the checkpoint
         * temperature, its hold and the 90 min dwell do not fit before the cap = the reachable maximum is below T_cp */
        if (ramp && w->ph == AZ_P_RAMP && w->seg_cp != AZ_SEG_NONE && w->gd_app >= 2u * AZ_WIN_N && tm < w->t_cp_c &&
            tm > w->t_amb_c + AZG_COLD_FRAC * (w->t_cp_c - w->t_amb_c)) { /* past the cold start's slow first stretch */
            if (w->gd_anc_s == 0u || elapsed_s - w->gd_anc_s >= AZG_ANCHOR_RENEW_S) {
                if (k == 0u) w->gd_anc_s = elapsed_s ? elapsed_s : 1u;
                w->gd_anc_c[k] = tm;
            } else if (elapsed_s - w->gd_anc_s >= AZG_ANCHOR_MIN_S) {
                const float rate = (tm - w->gd_anc_c[k]) / (float)(elapsed_s - w->gd_anc_s);
                const float left_s = (float)AUTOTUNE_AZ_RUN_CAP_S - (float)elapsed_s - (float)AZ_CP_HOLD_MIN_S - (float)(AZ_DWELL_MIN_SAMPLES * AAZ_GB_SAMPLE_S);
                const bool short_of = !(rate > 0.0f) || (w->t_cp_c - tm) / rate > left_s;
                w->gd_proj = short_of ? (uint16_t)(w->gd_proj + 1u) : 0u;
                if (w->gd_proj >= AZG_PROJ_SUSTAIN) {
                    w->reach_c = tm;
                    *zone_out = w->zi[k];
                    return AZG_REACH;
                }
            }
        } else if (k == 0u) {
            w->gd_proj = 0u;
            w->gd_anc_s = 0u;
        }
        const bool pin = azg_pinned(w, tm, uc, slope);
        w->gd_pin[k] = pin ? (uint16_t)(w->gd_pin[k] + 1u) : 0u;
        /* the first pinned judgment already covers a full 10 min window; each later one adds one sample */
        if (pin && AZG_PIN_MIN_S + (float)(w->gd_pin[k] - 1u) * (float)AAZ_GB_SAMPLE_S >= need_s) {
            *zone_out = w->zi[k];
            if (w->ph == AZ_P_HOLD && tm < w->t_cp_c - AZ_BAND_C) {
                w->reach_c = tm; /* flat below the checkpoint setpoint at full command: the reachable maximum of this zone */
                return AZG_REACH;
            }
            return AZG_ABORT;
        }
    }
    return AZG_NONE;
}

/* The dwell minimum no longer fits before the whole-run cap: true when the climb or the settle is still running at cap - 90 min. */
bool az_guard_budget_out(const az_ws_t *w, uint32_t elapsed_s)
{
    if (w->ph != AZ_P_CLIMB && w->ph != AZ_P_SETTLE) return false;
    return elapsed_s + AZ_DWELL_MIN_SAMPLES * (uint32_t)AAZ_GB_SAMPLE_S >= (uint32_t)AUTOTUNE_AZ_RUN_CAP_S;
}
