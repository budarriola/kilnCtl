#include "autotune_engine_internal.h"

/* All-zones (M1) autotune, E3m: the weak / dead element aborts (docs/AUTOTUNE_ALL_ZONES.md section 2.2, "Weak or dead element").
 * Pure functions on the PSRAM workspace az_ws_t, called once per completed 10 s sample from the engine tick (autotune_engine_allzones.c),
 * engine task, no lock held. Everything reads the rolling 10 min window cw_* (az_ws_win_push); the state added to the workspace is the guard counters
 * gd_* (per zone: 4 x uint16 judgment runs, an uint32 anchor time and a float anchor reading; a few scalars: about 80 B in all). Locals are scalars only.
 *
 *  - Ramp rate test: a zone's 10 min least-squares dT/dt stays under 30 % of k'_i (u_i - u_hold,i(T)) (u_i the delivered duty, k' from the
 *    checkpoint when it exists, else the cold-start tangent, else the bootstrap's live estimate; u_hold from the checkpoint's hold-duty curve,
 *    else 0 in the cold part of ramp 1). Before the checkpoint the zone must ALSO rise under 30 % of its best neighbour's rise per unit of duty (the warm-up
 *    k' is a peak tangent: a healthy zone ramping slowly at low duty rises far under k' u). Off while the climb detector has fired (fire_pending) and for a zone whose grey-box metric is already
 *    at or over 0.80 (near its headroom limit a low rise is legitimate). The engine measures no dead time L, so the 3 L term is 0.
 *  - Pinned duty: the window-mean commanded duty is at least 0.95 and the zone is NOT rising (under 0.05 C/min), sustained for
 *    max(10 min, 0.1 tau_est), and only over a window that lies INSIDE the phase (counters restart at phase entry, judged after 10 min in the
 *    phase). Checkpoint hold: only flat BELOW T_cp (the reachable max; in band the E3k checkpoint plan decides, CP_STOP at u_cp >= 0.85). Settle:
 *    no verdict (out of band is E3l's test_stop; in band the settle goes on and the dwell exempts a zone pinned at its entry). Dwell: an abort, but only for a zone that was not already pinned at dwell entry (AT-HEADROOM P4 B6 option 1: after a lowering below the stated level, with two or more zones, the verdict is a flagged test stop in the engine instead of an abort).
 *  - Falling while pinned (every phase): commanded >= 0.95, 5 C or more under the setpoint and the 10 min slope <= -0.05 C/min, sustained the
 *    same way, over a window inside the phase: an element that died after the cold part of ramp 1. Abort. AT-BUDGETDEAD: after an in-place lowering of the level in SETTLE (gd_inplace, set by az_enter_settle, cleared on a phase change) the zone must also fall 0.05 C/min faster than the mean of the neighbours whose 10 min mean command is under 0.95 (azg_peer_slope); no such neighbour: the rule above unchanged.
 *  - Ramp-1 projection (per zone; an early stop on projected time) and the budget (the dwell minimum no longer fits before the 16 h cap): flagged stops.
 *  - CT confirm: only where a zone owns a CT channel; the engine has none yet (owner rule: skipped silently). */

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
#define AZG_RATE_SUSTAIN (AZ_WIN_N + 6u) /* consecutive weak judgments (samples): one full window AFTER the first (a 10 min slope is a moving average, 6 more samples are the same data; a transient while the bootstrap retunes at k' arrival is gone by the next window) */
#define AZG_GB_OFF 0.80           /* the rate test is off for a zone whose grey-box metric is at or over this */
#define AZG_MIN_U 0.1f            /* the rate test judges only a zone driven at least this hard (delivered, 10 min mean) */
#define AZG_NEIGHBOUR_FRAC 0.5f   /* before the checkpoint a zone's k' is at least this fraction of the best neighbour's */
#define AZG_COLD_REL_C 40.0f      /* within this of ambient the hold duty is taken as 0 whatever the duty */
#define AZG_COLD_MIN_U 0.4f       /* ... and only at a delivered duty at least this (the hold duty is taken as 0 there) */
#define AZG_COLD_FRAC 0.35f       /* before the checkpoint curve exists the rate test judges below this fraction of the way to T_cp */
#define AZG_UH_REL 0.15           /* the hold duty u_hold(T) is a curve fitted to the noisy checkpoint hold and extrapolated up the climb: judged with a margin of this fraction of u_hold ... */
#define AZG_UH_ABS 0.05           /* ... plus this absolute duty, capped at AZG_UH_CAP of the headroom (1 - u_hold), so a zone near its hold duty is not judged on a difference of two near-equal numbers. */
#define AZG_UH_CAP 0.5            /* BLIND ZONE (documented): a zone whose delivered duty exceeds u_hold by less than the margin is not judged by the rate test (min(0.15 u_hold + 0.05, 0.5 (1 - u_hold)): 0.125 at u_hold 0.5); its stuck case is the pinned / falling rules, and a weak zone that must run near u = 1 still shows a surplus. */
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
    double gm = NAN;
    if (slope >= AZG_PIN_RISE_C_S && aaz_gb_metric((aaz_gb_zone_t *)&w->gb[k], &gm) && gm >= AZG_GB_OFF) return false; /* the zone is near its headroom limit: a low rise is legitimate */
    if (ud < AZG_MIN_U) return false; /* too little drive to judge a rise against: the zone may be coasting or cooling */
    double kp = azg_k_known(w, sn, k);
    if (!(w->cp_done && w->kp_use[k] > 0.0)) { /* before the checkpoint: a zone far weaker than its neighbours' warm-up k' is weak or dead, whatever it measured of itself */
        for (uint8_t j = 0; j < w->nz; j++) {
            if (j != k) kp = fmax(kp, AZG_NEIGHBOUR_FRAC * azg_k_known(w, sn, j));
        }
    }
    if (!(kp > 0.0) || !isfinite(kp)) return false; /* no k' yet: nothing to judge against */
    if (!w->cp_done) {
        /* Before the checkpoint a warm-up k' is the peak tangent: a healthy zone ramping slowly at low duty rises far under k' x u (losses, the load),
         * so the absolute test alone would judge it. A zone is weak only if it ALSO rises far less per unit of duty than its best neighbour does. */
        double best_n = 0.0;
        for (uint8_t j = 0; j < w->nz; j++) {
            if (j == k) continue;
            float tj, udj, ucj, sj;
            azg_stats(w, j, &tj, &udj, &ucj, &sj);
            if (udj >= AZG_MIN_U && sj > 0.0f) best_n = fmax(best_n, (double)sj / (double)udj);
        }
        if (best_n > 0.0 && !((double)slope / (double)ud < (double)AZG_RATE_FRAC * best_n)) return false;
    }
    double uh = 0.0;
    if (w->cp_done && w->has_curve[k]) {
        uh = aaz_loss_u(&w->loss[k], (double)tm);
        if (!isfinite(uh)) return false;
    } else if (tm > w->t_amb_c + AZG_COLD_FRAC * (w->t_cp_c - w->t_amb_c) || (ud < AZG_COLD_MIN_U && tm > w->t_amb_c + AZG_COLD_REL_C)) {
        return false; /* hot part of ramp 1 and no hold curve yet, or a duty so low the unknown hold duty could be all of it */
    }
    const double margin = fmin((double)AZG_UH_REL * uh + (double)AZG_UH_ABS, (double)AZG_UH_CAP * (1.0 - uh));
    const double expect = kp * ((double)ud - uh - margin);
    if (!(expect > 0.0)) return false; /* at or below the hold duty: no rise is expected */
    return (double)slope < (double)AZG_RATE_FRAC * expect;
}

/* True when this run's level was lowered below the stated one (headroom rule, climb detector, budget, plan): the same test az_enter_settle makes for the neighbour-relative fall rule. A NaN stated level (no run, restored result) is never a lowering. */
static AZG_NOINLINE bool azg_level_lowered(const az_ws_t *w)
{
    return isfinite(s_at.az_t_stated_c) && w->t_test_c < s_at.az_t_stated_c - 0.5f;
}

/* The pinned-duty rule, per phase, for a window that lies entirely inside the phase (the caller waits AZ_WIN_N in-phase samples). True when this
 * zone's window counts as pinned. HOLD: only flat BELOW the checkpoint setpoint (the reachable max); in band the checkpoint plan (CP_STOP at
 * u_cp >= 0.85) decides, never an abort. SETTLE: in-band zones only (an out-of-band pinned zone is E3l's test_stop). DWELL: any zone that was not
 * already pinned at dwell entry (gd_pre). The relay phase (E3o) adds its case here. */
static AZG_NOINLINE bool azg_pinned(const az_ws_t *w, uint8_t k, float tm, float uc, float slope)
{
    if (!(uc >= AZG_PIN_DUTY)) return false;
    if (slope >= AZG_PIN_RISE_C_S) return false; /* still rising: an underpowered zone that has not stopped climbing */
    if (w->ph == AZ_P_HOLD) return tm < w->t_cp_c - AZ_BAND_C;
    if (w->ph == AZ_P_SETTLE) return false; /* in band the settle goes on (the dwell gd_pre exemption covers a saturated zone); out of band is E3l's test_stop */
    if (w->ph == AZ_P_DWELL) return ((w->gd_pre >> k) & 1u) == 0u;
    return false;
}

static AZG_NOINLINE bool azg_sustained(uint16_t n, float need_s)
{
    /* the first judgment already covers a full 10 min window; each later one adds one sample */
    return n >= 1u && AZG_PIN_MIN_S + (float)(n - 1u) * (float)AAZ_GB_SAMPLE_S >= need_s;
}

/* Ramp 1 re-runs the run estimate for one zone (its 10 min mean against an anchor 20-40 min old: the 10 min slope of a small kiln's wobbling reading
 * is noise): even at that rate (an exponential approach only slows) T_cp, its hold and the 90 min dwell do not fit before the cap. True = stop. */
static AZG_NOINLINE bool azg_projection(az_ws_t *w, uint8_t k, float tm, uint32_t elapsed_s, bool ramp)
{
    if (!(ramp && w->ph == AZ_P_RAMP && w->seg_cp != AZ_SEG_NONE && w->gd_app >= 2u * AZ_WIN_N && tm < w->t_cp_c &&
          tm > w->t_amb_c + AZG_COLD_FRAC * (w->t_cp_c - w->t_amb_c))) { /* past the cold start's slow first stretch */
        w->gd_proj[k] = 0u;
        w->gd_anc_s[k] = 0u;
        return false;
    }
    if (w->gd_anc_s[k] == 0u || elapsed_s - w->gd_anc_s[k] >= AZG_ANCHOR_RENEW_S) {
        w->gd_anc_s[k] = elapsed_s ? elapsed_s : 1u;
        w->gd_anc_c[k] = tm;
        return false;
    }
    if (elapsed_s - w->gd_anc_s[k] < AZG_ANCHOR_MIN_S) return false;
    const float rate = (tm - w->gd_anc_c[k]) / (float)(elapsed_s - w->gd_anc_s[k]);
    const float left_s = (float)AUTOTUNE_AZ_RUN_CAP_S - (float)elapsed_s - (float)AZ_CP_HOLD_MIN_S - (float)(AZ_DWELL_MIN_SAMPLES * AAZ_GB_SAMPLE_S);
    const bool short_of = !(rate > 0.0f) || (w->t_cp_c - tm) / rate > left_s;
    w->gd_proj[k] = short_of ? (uint16_t)(w->gd_proj[k] + 1u) : 0u;
    return w->gd_proj[k] >= AZG_PROJ_SUSTAIN;
}

/* Mean 10 min slope of the other zones whose mean command is under AZG_PIN_DUTY (they cut their duty). False when there is none. */
static AZG_NOINLINE bool azg_peer_slope(const az_ws_t *w, uint8_t k, float *mean)
{
    float acc = 0.0f;
    uint8_t n = 0u;
    for (uint8_t j = 0; j < w->nz; j++) {
        if (j == k) continue;
        float tm, ud, uc, slope;
        azg_stats(w, j, &tm, &ud, &uc, &slope);
        if (uc < AZG_PIN_DUTY) acc += slope, n++;
    }
    if (n == 0u) return false;
    *mean = acc / (float)n;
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
    const bool phase_new = (uint8_t)w->ph != w->gd_ph;
    if (phase_new) { /* the pinned rule judges only a window that lies inside the phase: counters restart at phase entry */
        w->gd_ph = (uint8_t)w->ph;
        w->gd_inph = 0u;
        memset(w->gd_pin, 0, sizeof(w->gd_pin));
        memset(w->gd_fall, 0, sizeof(w->gd_fall));
        w->gd_pre = 0u;
        if (w->ph != AZ_P_SETTLE) w->gd_inplace = 0u; /* the neighbour-relative rule lasts until SETTLE ends (az_enter_settle sets it for a lowering from CLIMB or RAMP too) */
    }
    if (w->gd_inph < 0xFFFFu) w->gd_inph++;
    if (w->cw_n < AZ_WIN_N) return AZG_NONE;
    const bool inphase_window = w->gd_inph >= AZ_WIN_N;
    const float tau = w->hold_tau_s > 0.0f ? w->hold_tau_s : w->tau_climb_s;
    float need_s = AZG_PIN_TAU_FRAC * (tau > 0.0f && isfinite(tau) ? tau : 0.0f);
    if (need_s < AZG_PIN_MIN_S) need_s = AZG_PIN_MIN_S;
    for (uint8_t k = 0; k < w->nz; k++) {
        float tm, ud, uc, slope;
        azg_stats(w, k, &tm, &ud, &uc, &slope);
        const float lag = sn->zone[w->zi[k]].setpoint_c - tm; /* the window mean: one noisy sample cannot flip the 5 C gate */
        const bool weak = ramp && !w->fire_pending && w->gd_app >= AZ_WIN_N && azg_rate_weak(w, sn, k, tm, ud, slope, lag);
        /* a leaky count: a healthy judgment takes one off instead of restarting, so a flickering verdict cannot postpone the abort forever (nor a transient accumulate: it leaks as fast as it grows) */
        w->gd_weak[k] = weak ? (uint16_t)(w->gd_weak[k] + 1u) : (uint16_t)(w->gd_weak[k] > 0u ? w->gd_weak[k] - 1u : 0u);
        if (w->gd_weak[k] >= AZG_RATE_SUSTAIN) {
            *zone_out = w->zi[k];
            return AZG_ABORT;
        }
        if (azg_projection(w, k, tm, elapsed_s, ramp) && !w->fire_pending) {
            w->reach_c = tm;
            *zone_out = w->zi[k];
            return AZG_REACH_PROJ;
        }
        /* an element that dies after the cold part of ramp 1: full command, below the setpoint, and the reading FALLING (every phase) */
        bool fall = inphase_window && uc >= AZG_PIN_DUTY && lag >= AZG_LAG_C && slope <= -AZG_PIN_RISE_C_S;
        if (fall && w->gd_inplace && w->ph == AZ_P_SETTLE) { /* AT-BUDGETDEAD: after any lowering of the level (in place, from CLIMB or from the ramp) a kiln-wide cool-down drains a zone at its reachable maximum (its neighbours cut their duty); a dead element makes its zone fall FASTER than the neighbours that still hold. Without such a neighbour (one zone, or every zone at full command: lost supply phase, all elements dead) the old rule applies unchanged. */
            float sn_mean;
            if (azg_peer_slope(w, k, &sn_mean)) fall = slope <= sn_mean - AZG_PIN_RISE_C_S;
        }
        w->gd_fall[k] = fall ? (uint16_t)(w->gd_fall[k] + 1u) : 0u;
        if (azg_sustained(w->gd_fall[k], need_s)) {
            *zone_out = w->zi[k];
            return AZG_ABORT;
        }
        if (w->ph == AZ_P_DWELL && inphase_window && ((w->gd_pre >> k) & 1u) && !(uc >= AZG_PIN_DUTY)) w->gd_pre = (uint8_t)(w->gd_pre & ~(1u << k)); /* no longer pinned: judged from now */
        if (w->ph == AZ_P_DWELL && w->gd_inph == 1u && uc >= AZG_PIN_DUTY) w->gd_pre = (uint8_t)(w->gd_pre | (1u << k)); /* pinned when the dwell began */
        const bool pin = inphase_window && azg_pinned(w, k, tm, uc, slope);
        w->gd_pin[k] = pin ? (uint16_t)(w->gd_pin[k] + 1u) : 0u;
        if (azg_sustained(w->gd_pin[k], need_s)) {
            *zone_out = w->zi[k];
            if (w->ph != AZ_P_DWELL) { /* checkpoint hold flat below T_cp: the reachable max, a flagged DONE */
                w->reach_c = tm;
                return AZG_REACH;
            }
            /* AT-HEADROOM P4 B6 option 1: after a lowering below the stated level (headroom rule, detector, budget, plan) the zones near the level can need the top element at its cap (its command creeps over 0.95 inside the band) and a healthy kiln then ended in an abort. A pinned zone in the dwell after a lowering, two or more zones, is a flagged test stop like the settle's: nothing is stored, nothing is saveable. One zone, or no lowering: the abort as before. */
            if (w->nz >= 2u && azg_level_lowered(w)) return AZG_TEST_STOP;
            return AZG_ABORT;
        }
    }
    return AZG_NONE;
}

/* The dwell minimum no longer fits before the whole-run cap: true when the climb or the settle (or, with no checkpoint, the single ramp to T_test)
 * is still running at cap - 90 min. */
bool az_guard_budget_out(const az_ws_t *w, uint32_t elapsed_s)
{
    const bool nocp_ramp = w->ph == AZ_P_RAMP && w->seg_cp == AZ_SEG_NONE;
    if (w->ph != AZ_P_CLIMB && w->ph != AZ_P_SETTLE && !nocp_ramp) return false;
    return elapsed_s + AZ_DWELL_MIN_SAMPLES * (uint32_t)AAZ_GB_SAMPLE_S >= (uint32_t)AUTOTUNE_AZ_RUN_CAP_S;
}

/* 10 min least-squares slope of zone k's reading, C per second (oldest at cw_pos), as az_ws_pinned_out_of_band reads it. NaN when it cannot be told. */
static double azg_slope_c_per_s(const az_ws_t *w, uint8_t k)
{
    double sx = 0.0, sxy = 0.0, sy = 0.0;
    for (uint16_t j = 0; j < AZ_PIN_SAMPLES; j++) {
        const double y = (double)w->cw_t[k][(w->cw_pos + j) % AZ_WIN_N];
        sx += (double)j, sxy += (double)j * y, sy += y;
    }
    const double n = (double)AZ_PIN_SAMPLES, den = n * (n * (n - 1.0) * (2.0 * n - 1.0) / 6.0) - sx * sx;
    return (n * sxy - sx * sy) / den / (double)AAZ_GB_SAMPLE_S;
}

bool az_guard_budget_hold(const az_ws_t *w, uint32_t elapsed_s, float lo_c)
{
    const uint32_t dwell_s = AZ_DWELL_MIN_SAMPLES * (uint32_t)AAZ_GB_SAMPLE_S;
    const bool nocp_ramp = w->ph == AZ_P_RAMP && w->seg_cp == AZ_SEG_NONE;
    if (w->fire_pending) return false;
    if (elapsed_s + AZ_BUDGET_LATE_S + dwell_s >= (uint32_t)AUTOTUNE_AZ_RUN_CAP_S) return false; /* too late for a 90 min dwell: the reach stop at cap - 90 min keeps its place */
    if (elapsed_s + AZ_BUDGET_SETTLE_S + dwell_s < (uint32_t)AUTOTUNE_AZ_RUN_CAP_S) return false; /* not yet: cap - (30 min settle + 90 min dwell) */
    if (w->ph == AZ_P_SETTLE) { /* the climb arrived at T_test but a zone has not got into band: lower once, only when the lagging zone's own trend will not make the band in time */
        if ((w->flags & AUTOTUNE_AZ_FLAG_T_TEST_BUDGET) || w->settle_n < AZ_PIN_SAMPLES || !(lo_c < w->t_test_c - AZ_BAND_C)) return false;
        uint8_t kl = 0;
        for (uint8_t k = 1; k < w->nz; k++) if (w->last_good_c[k] < w->last_good_c[kl]) kl = k;
        const double slope = azg_slope_c_per_s(w, kl);
        if (!isfinite(slope)) return false;
        const double left_s = (double)AUTOTUNE_AZ_RUN_CAP_S - (double)dwell_s - (double)elapsed_s;
        if ((double)lo_c + slope * left_s >= (double)(w->t_test_c - AZ_BAND_C)) return false; /* it is getting there */
    } else if (w->ph != AZ_P_CLIMB && !nocp_ramp) {
        return false;
    }
    if (!isfinite(lo_c) || lo_c > w->t_test_c || lo_c > w->kiln_max_c) return false;
    if (!(lo_c > w->start_hot_c + AUTOTUNE_AZ_T_TEST_MARGIN_C)) return false; /* Q19 as at the start: every zone more than 100 C above its own start, so the hottest start decides */
    if (w->seg_cp != AZ_SEG_NONE && !(lo_c >= w->t_cp_c + 0.5f * (w->t_test_c - w->t_cp_c))) return false; /* at least half way from the checkpoint to T_test */
    return true;
}
