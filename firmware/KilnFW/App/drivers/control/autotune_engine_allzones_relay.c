#include "autotune_engine_internal.h"
#include "../common/unit_text.h" /* WEBUNIT: UT_ABS / UT_DELTA */
#include "backup_restore_state.h" /* backup_import_restore_in_flight() */
#include "pid_range_model.h" /* the shared range formula (E3u) */
#include "danger_mode.h"          /* danger_mode_blocks_start() */
#include "zone_output_setup.h" /* ONESETUP */
#include "zone_guard_floor.h"
#include "tc_lag_comp.h"           /* A5: the relay phase tracks the sheath lead for the guards */

/* All-zones (M1) hand-over and relay drive, E3o (docs/AUTOTUNE_ALL_ZONES.md "E3 split", plan section 2.1 step 4).
 *
 * After the dwell the executor is stopped (profile_executor_at_stop_for_handover: relays off, no fault, the board lock stays set) and the engine
 * claims every tuned zone within AZ_HANDOVER_MAX_S, the same claims a single-zone run takes (per-zone and whole-board heat claims, the relay
 * owner, K4) minus the rested check, which does not apply (the kiln is at T_test and has been held there). A zone that cannot be claimed in time
 * ends the run with the Quick result (the dwell's K_i, w_i): flag RELAY_BLOCKED.
 *
 * The relay is a bang-bang on the common input u_c = u_hold +- d (aaz_relay_levels, centred on the MEASURED hold, zone i drives w_i u_c), switching
 * on the MEAN reading against T_test +- h (h >= 3 sigma of that reading in the dwell). Every zone renders its duty through its own heater_output
 * window, the windows offset by the CUMULATIVE duty of the zones before it (heater_output_seed_phase, Q14), so with a max_simultaneous_relays cap
 * the on-intervals never overlap past the cap; d is limited so that the sum of the high-level duties fits the cap and the relay is skipped below 0.1.
 * All tuned relays are written in ONE relay-mask command per 1 Hz tick; an excluded zone's relay is never in the mask. Per tick, per zone: the
 * relay_authority block, then the zone's own thermal_guard state (s_at.zr[zone]). Every exit goes through az_finish (which releases here). The
 * relay's 10 s samples (mean reading, common delivered duty, zone readings, zone delivered duties) are kept in w->rl_store for the E3p fit.
 * Runs on the engine task with no lock held; every helper is its own noinline frame (the engine task's stack ceiling). */

#ifndef AZ_NOINLINE
#if defined(_MSC_VER)
#define AZ_NOINLINE
#else
#define AZ_NOINLINE __attribute__((noinline))
#endif
#endif

/* ---- eligibility and sizing ---------------------------------------------------------------------------------- */

#define AZ_RL_PRED_L_DEFAULT_S 100.0f /* the dead time the up-front period prediction assumes (none is measured; every sim plant's true L is 110-190 s) */
#ifndef AZ_RL_PRED_L_S
#define AZ_RL_PRED_L_S AZ_RL_PRED_L_DEFAULT_S /* host-test hook: a huge value turns the prediction off */
#endif
#define AZ_RL_WINDOW_MAX_DEFAULT_S 230.0 /* sweep boundary: no relay on any sim preset (cap or not) gives a FULL result inside the gates above 220 s windows, and the model prediction cannot place that boundary (it skips the 1-zone kiln only above 300 s) */
#define AZ_RL_WINDOW_MAX_CAP_DEFAULT_S 400.0 /* the looser limit under a binding load cap (capped big_uncoupled at 450 / 600 s heated 3700-4100 s for nothing; the 300 s capped relay is FULL) */
#ifndef AZ_RL_WINDOW_MAX_CAP_S
#define AZ_RL_WINDOW_MAX_CAP_S AZ_RL_WINDOW_MAX_CAP_DEFAULT_S
#endif
#ifndef AZ_RL_WINDOW_MAX_S
#define AZ_RL_WINDOW_MAX_S AZ_RL_WINDOW_MAX_DEFAULT_S
#endif
#ifndef AZ_RL_PERIOD_MULT
#define AZ_RL_PERIOD_MULT 3.0 /* ONE multiple of the heater window: the fit gate refuses a period under it, the backstop ends the relay under it, the prediction skips the relay under it */
#endif

/* The levels at half amplitude d (already clamped to rl_dmax by the caller) into the float stores. */
static AZ_NOINLINE bool az_rl_levels(az_ws_t *w, double d)
{
    double wd[AAZ_MAX_ZONES];
    for (uint8_t k = 0; k < w->nz; k++) wd[k] = (double)w->rl_w[k];
    if (!aaz_relay_levels((double)w->rl_uhold, wd, (int)w->nz, d, &w->rl_lv)) return false;
    w->rl_d = (float)w->rl_lv.d;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->rl_hi_u[k] = (float)w->rl_lv.u_hi[k];
        w->rl_lo_u[k] = (float)w->rl_lv.u_lo[k];
    }
    return true;
}

/* d_max: the plan's d_max (every branch in [0,1]) limited by the load cap (Q14): the sum of the high-level duties must fit under
 * max_simultaneous_relays, so d <= cap / sum(w) - u_hold. Below AAZ_RELAY_MIN_D the relay is skipped. */
static AZ_NOINLINE bool az_rl_size(az_ws_t *w)
{
    double sum = 0.0, wsum = 0.0;
    for (uint8_t k = 0; k < w->nz; k++) {
        if (!w->dz_ok[k] || !(w->dz_uinf[k] > 0.0) || !isfinite(w->dz_uinf[k]) || !(w->dw_w[k] > 0.0) || !isfinite(w->dw_w[k])) return false;
        sum += w->dz_uinf[k];
        w->rl_w[k] = (float)w->dw_w[k];
        wsum += w->dw_w[k];
    }
    w->rl_uhold = (float)(sum / (double)w->nz);
    if (!az_rl_levels(w, (double)AAZ_RELAY_MIN_D)) return false;
    double dmax = w->rl_lv.d_max;
    w->rl_cap_lim = false;
    const uint8_t cap = zones_config_get_max_simultaneous_relays();
    if (cap > 0u) {
        const double dcap = (double)cap / wsum - (double)w->rl_uhold;
        if (dcap < dmax) {
            dmax = dcap;
            w->rl_cap_lim = true;
        }
    }
    if (!(dmax >= (double)AAZ_RELAY_MIN_D)) return false;
    w->rl_dmax = (float)dmax;
    return az_rl_levels(w, (double)AAZ_RELAY_MIN_D);
}

/* h = 3 sigma of the mean reading over the last 10 min of the dwell (robust first-difference sigma), floored. False when it cannot be measured. */
static AZ_NOINLINE bool az_rl_noise(az_ws_t *w)
{
    if (w->cw_n < AZ_WIN_N) return false;
    for (uint16_t j = 0; j < AZ_WIN_N; j++) {
        const uint16_t src = (uint16_t)((w->cw_pos + j) % AZ_WIN_N); /* oldest first */
        double m = 0.0;
        for (uint8_t k = 0; k < w->nz; k++) m += (double)w->cw_t[k][src];
        w->dwd[j] = m / (double)w->nz;
    }
    const double s = aaz_robust_sigma(w->dwd, (int)AZ_WIN_N, w->dwd + AZ_WIN_N);
    if (!isfinite(s)) return false;
    const float h = 3.0f * (float)s;
    w->rl_h = h > AZ_RELAY_H_FLOOR_C ? h : AZ_RELAY_H_FLOOR_C;
    return true;
}

static AZ_NOINLINE double az_res_kprime(const az_ws_t *w, uint8_t k);

/* E3p MED-C: the ultimate period of K e^{-Ls}/(tau s + 1): atan(w tau) + w L = pi, by bisection on w in (0, pi / L). */
static AZ_NOINLINE double az_rl_predict_tu(double tau, double l)
{
    double lo = 0.0, hi = 3.14159265358979 / l;
    for (int i = 0; i < 60; i++) {
        const double m = 0.5 * (lo + hi);
        if (atan(m * tau) + m * l < 3.14159265358979) lo = m;
        else hi = m;
    }
    return 2.0 * 3.14159265358979 / (0.5 * (lo + hi));
}

/* AT-FIT: the dead time the up-front period prediction uses: AZ_RL_PRED_L_S (100 s) unless the cold-start tangent of the run measured a clearly longer one.
 * The tangent runs 3.4-3.8x the true L on the sim plants and the result code scales it by 0.25 (AZ_RES_TANGENT_SCALE); the same scale is used here, and only a
 * value over 1.5 x the default replaces it, so every kiln whose L is near the sim plants' (110-190 s) predicts exactly as before. */
#define AZ_RL_PRED_TAN_SCALE 0.25
#define AZ_RL_PRED_TAN_MIN_FACTOR 1.5
static AZ_NOINLINE double az_res_tangent_l(az_ws_t *w, uint8_t k);
static AZ_NOINLINE void az_rl_set_lpred(az_ws_t *w)
{
    w->rl_lpred = (float)AZ_RL_PRED_L_S;
    double sum = 0.0;
    uint8_t n = 0u;
    for (uint8_t k = 0; k < w->nz; k++) {
        const double l = az_res_tangent_l(w, k);
        if (l > 0.0 && isfinite(l)) {
            sum += l;
            n++;
        }
    }
    if (n == 0u) return;
    const double m = AZ_RL_PRED_TAN_SCALE * sum / (double)n;
    if (m > AZ_RL_PRED_TAN_MIN_FACTOR * (double)AZ_RL_PRED_L_S) w->rl_lpred = (float)m;
}

/* AT-FIT: the mean tau of the zones with a k', the longest zone heater window and the predicted ultimate period (L = rl_lpred + half the window: no dead time is
 * measured up front). False when no zone has a usable k' (win is still set). */
static AZ_NOINLINE bool az_rl_pred_tu_k(const az_ws_t *w, const double *kv, double *win_out, double *tu_out)
{
    double tau = 0.0, win = 0.0;
    uint8_t n = 0u;
    for (uint8_t k = 0; k < w->nz; k++) {
        const double ws = (double)zone_heater_cfg_for_zone(w->zi[k]).window_ms / 1000.0;
        if (ws > win) win = ws;
        const double kp = az_res_kprime(w, k);
        const double kk = kv ? kv[k] : w->dw_k[k]; /* ATDWELL-A: kv = the dwell's provisional K per zone while dw_k does not exist yet */
        if (kp > 0.0 && isfinite(kk) && kk > 0.0) {
            tau += kk / kp;
            n++;
        }
    }
    *win_out = win;
    if (n == 0u) return false;
    const double l = w->rl_lpred > 0.0f ? (double)w->rl_lpred : (double)AZ_RL_PRED_L_S;
    *tu_out = az_rl_predict_tu(tau / (double)n, l + 0.5 * win);
    return true;
}
static AZ_NOINLINE bool az_rl_pred_tu(const az_ws_t *w, double *win_out, double *tu_out)
{
    return az_rl_pred_tu_k(w, NULL, win_out, tu_out);
}

/* True when the relay would end under AZ_RL_PERIOD_MULT (3) heater windows and its fit would be refused: the predicted period (az_rl_pred_tu) under
 * AZ_RL_PERIOD_MULT x the longest zone window, or a window over the window cap. The cap is AZ_RL_WINDOW_MAX_S (230 s) or, when the predicted period is long
 * (a slow kiln), AZ_RL_WINDOW_TU_DIV (4) windows per predicted period: max(230 s, Tu / 4), so a 600 s window is not refused on a loop whose period is 2400 s or more.
 * When the load cap really limits the levels (they stretch the period) the looser AZ_RL_WINDOW_MAX_CAP_S (400 s, same scaling) applies and the backstop in
 * az_rl_edge covers the rest. */
#define AZ_RL_WINDOW_TU_DIV 4.0
static AZ_NOINLINE bool az_rl_window_too_long(const az_ws_t *w)
{
    double win = 0.0, tu = 0.0;
    const bool have = az_rl_pred_tu(w, &win, &tu);
    const double scaled = (have && isfinite(tu)) ? tu / AZ_RL_WINDOW_TU_DIV : 0.0;
    double lim = w->rl_cap_lim ? (double)AZ_RL_WINDOW_MAX_CAP_S : (double)AZ_RL_WINDOW_MAX_S;
    if (scaled > lim) lim = scaled;
    if (win > lim) return true;
    if (w->rl_cap_lim || !have) return false;
    return tu < AZ_RL_PERIOD_MULT * win;
}

/* E3s: the time a relay needs: the predicted ultimate period x (AZ_RELAY_CYCLES + 2: the approach and one warm-up cycle) + the hand-over, never under
 * AZ_RELAY_MIN_S (the shortest relay the 20-seed sweep finished), never over AZ_RELAY_MAX_S (the 4 h sample store ends it). */
uint32_t az_relay_need_s(const az_ws_t *w)
{
    double win = 0.0, tu = 0.0;
    double need = (double)AZ_RELAY_MIN_S;
    if (az_rl_pred_tu(w, &win, &tu)) {
        const double p = tu * (double)(AZ_RELAY_CYCLES + 2u) + (double)AZ_HANDOVER_MAX_S;
        if (isfinite(p) && p > need) need = p;
        if (need > (double)AZ_RELAY_MAX_S) need = (double)AZ_RELAY_MAX_S;
    }
    return need > (double)AUTOTUNE_AZ_RUN_CAP_S ? (uint32_t)AUTOTUNE_AZ_RUN_CAP_S : (uint32_t)need;
}

/* ATDWELL-A: the testing time during the dwell, for the time shown. Same prediction as az_relay_need_s, but dw_k does not exist before the dwell result, so K per zone is the
 * provisional (T_test - T_amb) / u_inf from the latest stop-rule fit of each zone (az_ws_dwell_fit_one), k' from the checkpoint. The flat AUTOTUNE_AZ_RELAY_EXPECTED_S when no zone has
 * both (before the first check at 90 min, or no usable k'). Display only; no decision reads it. */
static uint32_t az_relay_need_dwell_calc(const az_ws_t *w);
uint32_t az_relay_need_dwell_s(az_ws_t *w)
{
    const uint16_t bucket = (uint16_t)(w->dwell_n / AZ_DWELL_CHECK_SAMPLES);
    if (w->dw_need_at == bucket) return w->dw_need_s;     /* once per check (the fit refreshes it), not per 1 Hz tick or per caller */
    az_rl_set_lpred(w);                                    /* the measured cold dead time when the run has one (rl_lpred is otherwise unset before the hand-over); it also sets tan_held_zones for a zone whose cold climb had a thermocouple dropout (az_res_tangent_l), a side effect the dwell result and the result build read later */
    w->dw_need_s = az_relay_need_dwell_calc(w);
    w->dw_need_at = bucket;
    return w->dw_need_s;
}
static uint32_t az_relay_need_dwell_calc(const az_ws_t *w)
{
    double kv[AAZ_MAX_ZONES] = {0.0}, win = 0.0, tu = 0.0;
    for (uint8_t k = 0; k < w->nz && k < AAZ_MAX_ZONES; k++) {
        if (w->dz_ok[k] && w->dz_uinf[k] > 0.0 && isfinite(w->dz_uinf[k])) kv[k] = ((double)w->t_test_c - (double)w->t_amb_c) / w->dz_uinf[k];
    }
    if (!az_rl_pred_tu_k(w, kv, &win, &tu) || !isfinite(tu)) return (uint32_t)AUTOTUNE_AZ_RELAY_EXPECTED_S;
    double need = tu * (double)(AZ_RELAY_CYCLES + 2u) + (double)AZ_HANDOVER_MAX_S;
    if (!isfinite(need) || need < (double)AZ_RELAY_MIN_S) need = (double)AZ_RELAY_MIN_S;
    if (need > (double)AZ_RELAY_MAX_S) need = (double)AZ_RELAY_MAX_S;
    return (uint32_t)need;
}
/* AT-FIT (a): the relay time predicted at the START of a run, before any dwell exists: the same prediction as az_relay_need_s, but from the tuned zones' STORED models
 * (tau = model_tau_s of every zone with a model). L is the 100 s default (no cold tangent exists yet), so on a kiln whose true L is far longer the prediction runs short
 * (it is a warning, never a refusal). With no stored model on any tuned zone it is the flat AUTOTUNE_AZ_RELAY_EXPECTED_S the estimate already carries. */
uint32_t az_relay_need_start_s(uint8_t tuned_mask)
{
    double tau = 0.0, win = 0.0, dmax = 0.0;
    uint8_t n = 0u;
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT && z < AAZ_MAX_ZONES; z++) {
        if (!(tuned_mask & (1u << z))) continue;
        const double ws = (double)zone_heater_cfg_for_zone(z).window_ms / 1000.0;
        if (ws > win) win = ws;
        float k = 0.0f, t = 0.0f, d = 0.0f;
        if (zones_config_get_model(z, &k, &t, &d) && k > 0.0f && t > 0.0f && isfinite(t)) {
            if (isfinite(d) && d > 0.0f && (double)d > dmax) dmax = (double)d; /* L2: a long stored dead time lengthens the prediction */
            tau += (double)t;
            n++;
        }
    }
    if (n == 0u) return (uint32_t)AUTOTUNE_AZ_RELAY_EXPECTED_S;
    const double tu = az_rl_predict_tu(tau / (double)n, (dmax > (double)AZ_RL_PRED_L_S ? dmax : (double)AZ_RL_PRED_L_S) + 0.5 * win);
    double need = tu * (double)(AZ_RELAY_CYCLES + 2u) + (double)AZ_HANDOVER_MAX_S;
    if (!isfinite(need) || need < (double)AZ_RELAY_MIN_S) need = (double)AZ_RELAY_MIN_S;
    if (need > (double)AZ_RELAY_MAX_S) need = (double)AZ_RELAY_MAX_S;
    return (uint32_t)need;
}

/* AT-FIT: the stored-sample limit of the relay: AZ_RL_STORE_MARGIN x the predicted time, between the 2 h floor (AZ_RELAY_N, unchanged for every kiln whose
 * relay needs under 96 min) and the 4 h store. */
uint16_t az_relay_ncap_for(uint32_t need_s)
{
    double n = ceil(AZ_RL_STORE_MARGIN * (double)need_s / (double)AAZ_GB_SAMPLE_S);
    if (n < (double)AZ_RELAY_N) n = (double)AZ_RELAY_N;
    if (n > (double)AZ_RELAY_N_MAX) n = (double)AZ_RELAY_N_MAX;
    return (uint16_t)n;
}

static inline uint16_t az_rl_ncap(const az_ws_t *w) { return w->rl_ncap != 0u ? w->rl_ncap : (uint16_t)AZ_RELAY_N; }

bool az_relay_time_short(uint32_t elapsed_s, uint32_t need_s)
{
    return (uint64_t)elapsed_s + (uint64_t)need_s >= (uint64_t)AUTOTUNE_AZ_RUN_CAP_S;
}

bool az_relay_begin(az_ws_t *w)
{
    if (!AZ_RELAY_ENABLED()) return false;
    w->flags |= AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
    if (w->cap_fin || !(w->flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) || !w->dwell_valid) return false; /* no dwell result to centre the relay on */
    const float span = w->kiln_max_c - w->t_amb_c;
    float margin = AZ_RELAY_MARGIN_C;
    if (AZ_RELAY_MARGIN_SPAN_FRAC * span < margin) margin = AZ_RELAY_MARGIN_SPAN_FRAC * span; /* small spans: 0.25 of the span */
    if (!(w->kiln_max_c > 0.0f) || !(w->t_test_c <= w->kiln_max_c - margin)) return false;
    if (!az_rl_size(w) || !az_rl_noise(w)) return false;
    az_rl_set_lpred(w);
    if (az_rl_window_too_long(w)) { /* the period would be under two windows: no relay, no two hours of heating for nothing */
        w->flags |= AUTOTUNE_AZ_FLAG_RELAY_WINDOW;
        return false;
    }
    if (az_relay_time_short(at_ticks_to_s(xTaskGetTickCount() - w->start_tick), az_relay_need_s(w))) { /* E3s: it would run into the cap and end as the same Quick result later; judged after the skip rules so a relay skipped anyway keeps its own reason */
        w->flags |= AUTOTUNE_AZ_FLAG_RELAY_TIME;
        return false;
    }
    w->rl_ncap = az_relay_ncap_for(az_relay_need_s(w));
    w->flags &= ~AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
    w->rl_margin_c = margin;
    w->rl_a = 0.0f;
    w->rl_k4 = false;
    w->rl_fin = false;
    w->rl_fast = false;
    /* guard 1's climb window is floored like the executor's (dead time is not measured here: 0): set per zone in az_rl_zone_setup */
    w->ph = AZ_P_RELAY;
    w->rl_st = AZ_RL_STOP;
    w->hold_refused = 0u; /* counts the refused executor stops from here */
    w->rl_hi = true;
    w->rl_edges = 1u; /* the relay start is the first rising edge */
    w->rl_pmin = w->rl_pmax = w->t_test_c;
    return true;
}

/* ---- claims -------------------------------------------------------------------------------------------------- */

/* One zone's claim, the start checks the old single-zone runs made at their commit apart from the rested check. */
/* 0 = claimed, 1 = refused (retried until the hand-over limit), 2 = the zone is latched (a guard trip survived the stop: the run is ABORTED). */
static AZ_NOINLINE int az_rl_claim_one(az_ws_t *w, uint8_t k, const char **why)
{
    const uint8_t zi = w->zi[k];
    const uint8_t bit = (uint8_t)(1u << zi);
    uint8_t rmask = 0u;
    if (!zones_config_get_relay_mask(zi, &rmask) || rmask == 0u) {
        *why = "no relay assigned";
        return 1;
    }
    if (relay_authority_zone_latched_blocked(zi)) {
        *why = "blocked by a guard trip";
        return 2;
    }
    if (!relay_authority_zone_claim_begin(RELAY_HEAT_ZONE_CLAIM_AUTOTUNE, bit, NULL)) {
        *why = "another claimant holds it";
        return 1;
    }
    relay_authority_claim_mask(rmask, RELAY_OWNER_AUTOTUNE);
    return 0;
}

/* The whole-board claim and the second looks (update, restore, danger mode, factory reset, config change), then K4. */
static AZ_NOINLINE bool az_rl_claim_board(az_ws_t *w, const char **why)
{
    if (!relay_authority_heat_zone_claim_begin(RELAY_HEAT_ZONE_CLAIM_AUTOTUNE)) {
        *why = "a zone current sweep is running";
        return false;
    }
    w->rl_heat = true;
    if (ota_http_heat_blocked_by_update(w->rl_scratch, sizeof(w->rl_scratch))) {
        *why = "an update is in progress";
        return false;
    }
    if (backup_import_restore_in_flight()) {
        *why = "a backup restore started";
        return false;
    }
    if (danger_mode_blocks_start()) {
        *why = "danger mode opened";
        return false;
    }
    if (relay_authority_reset_in_flight()) {
        *why = "a factory reset is in progress";
        return false;
    }
    if (zones_config_changed_since(w->rl_gen)) {
        *why = "the zones configuration changed";
        return false;
    }
    return true; /* K4 was taken before the stop (az_rl_stop): a down link is relay_authority_on_blocked's refusal, per tick */
}

/* The zone's guard configuration and heater window, built like the old single-zone relay run built them, the window
 * seeded at the CUMULATIVE duty offset: zone k's on-interval starts where the previous zones' high-level on-times end (Q14). */
static AZ_NOINLINE void az_rl_zone_setup(az_ws_t *w, uint8_t k, double cum_before)
{
    const uint8_t zi = w->zi[k];
    at_zone_rt_t *zr = &s_at.zr[zi];
    zr->heater_cfg = zone_heater_cfg_for_zone(zi); /* ONESETUP: the firing's derivation */
    heater_output_reset(&zr->heater_state);
    {   /* the delivered duty of this zone is its on-fraction over the last heater window (a boxcar of whole 10 s samples, at least 60 s) */
        const uint32_t n = (zr->heater_cfg.window_ms + 9999u) / 10000u;
        w->rl_bn[k] = (uint8_t)(n < AZ_DELIVERED_WIN_SAMPLES ? AZ_DELIVERED_WIN_SAMPLES : (n > AZ_RL_RAW_MAX ? AZ_RL_RAW_MAX : n));
    }
    {
        /* k' of the dwell, else of the checkpoint, else the bootstrap's; 0 = unknown (the observed per-window swing is used then) */
        double kp = (isfinite(w->dw_kp[k]) && w->dw_kp[k] > 0.0) ? w->dw_kp[k] : 0.0;
        if (!(kp > 0.0) && isfinite(w->kp_use[k]) && w->kp_use[k] > 0.0) kp = w->kp_use[k];
        if (!(kp > 0.0) && isfinite(w->snap.zone[zi].kprime_c_per_s) && w->snap.zone[zi].kprime_c_per_s > 0.0f) kp = (double)w->snap.zone[zi].kprime_c_per_s;
        w->rl_zmin[k] = 1e9f;
        w->rl_zmax[k] = -1e9f;
        w->rl_obs[k] = 0.0f;
        w->rl_off_s[k] = 0u;
        w->rl_off_c[k] = w->last_good_c[k];
        w->rl_ext[k] = (float)(kp * (double)w->rl_w[k] * ((double)w->rl_uhold + (double)w->rl_dmax) * (double)zr->heater_cfg.window_ms / 1000.0);
    }
    const double frac = cum_before - floor(cum_before);
    const uint32_t wms = zr->heater_cfg.window_ms;
    const uint32_t start_ms = (uint32_t)(frac * (double)wms + 0.5);
    heater_output_seed_phase(&zr->heater_state, wms, (wms - start_ms % wms) % wms); /* the first window is cut so the on-time starts at start_ms */

    thermal_guard_cfg_t *gc = &zr->guard_cfg;
    zone_guard_cfg_for_zone(zi, false, gc); /* ONESETUP: the firing's guard configuration; guard 8 stays off here on purpose (see the helper) */
    w->rl_g3_base[k] = gc->runaway_margin_c;
    /* ONESETUP N4: a declared tube gives the 600 s floor here too. The relay phase's swing test (thermal_guard_tick, relay_min_swing_c > 0) never reads progress_window_s, so an
     * operator's window neither replaces the tube floor (0 passed here) nor shortens the test (60 s ends healthy slow kilns); a longer one lengthens it. */
    gc->climb_window_floor_s = fmaxf(zone_guard_climb_floor_s(zi, w->tau_climb_s, 0.0f, w->tau_climb_s > 0.0f, 0.0f), gc->progress_window_s);
    /* The relay phase holds a constant temperature inside a band of a few degrees, and guard 4 is what ends it when an element dies. A wider drift band (stored for ramps) let the
     * relay finish and store a tuning measured with a dead element (sim_tube_study: from 40 C on); a wider frozen epsilon (from 3 C) calls the healthy swing itself a stuck sensor.
     * Narrower values are taken as stored. */
    if (gc->drift_hysteresis_c > THERMAL_GUARD_DRIFT_HYSTERESIS_C) gc->drift_hysteresis_c = THERMAL_GUARD_DRIFT_HYSTERESIS_C;
    if (gc->frozen_eps_c > THERMAL_GUARD_FROZEN_EPS_C) gc->frozen_eps_c = THERMAL_GUARD_FROZEN_EPS_C;
    gc->progress_duty_min = AUTOTUNE_PROGRESS_DUTY_MIN_FOR_STEP_TEST; /* the low branch sits under the stock 0.5 */
    thermal_guard_reset(&zr->guard_state);
}

/* The relay second of a rising edge of the commanded level (the start counts as the first), newest last. */
static AZ_NOINLINE void az_rl_et_push(az_ws_t *w)
{
    for (uint8_t i = 0u; i < 5u; i++) w->rl_et[i] = w->rl_et[i + 1u];
    w->rl_et[5] = w->rl_s;
    if (w->rl_en < 6u) w->rl_en++;
}

static AZ_NOINLINE void az_rl_init_drive(az_ws_t *w)
{
    /* Offsets from the high-level duties at d_max, the most any later d can reach: the on-intervals laid end to end stay disjoint past the cap. */
    double cum = 0.0;
    for (uint8_t k = 0; k < w->nz; k++) {
        az_rl_zone_setup(w, k, cum);
        cum += (double)w->rl_w[k] * ((double)w->rl_uhold + (double)w->rl_dmax);
    }
    {
        uint8_t zm = 0u;
        for (uint8_t k = 0; k < w->nz; k++) zm = (uint8_t)(zm | (1u << w->zi[k]));
        profile_executor_at_set_relay_zones(zm, w->t_test_c); /* the Pico's S2 covers the relay's zones: ACTIVE at T_test */
        profile_executor_at_g3_phase_begin(zm, true); /* atrelayct: hand-over from the executor bring-up: its CT latch and drift window carry on (same session, same CTs); only the on-stretch settle restarts */
    }
    w->rl_st = AZ_RL_DRIVE;
    w->rl_vf = false;
    w->rl_hist_n = w->rl_hist_i = 0u;
    w->rl_s = 0u;
    w->rs_on = false;
    w->rs_cyc = 0u;
    w->rs_trip = 0u;
    memset(w->rs_miss, 0, sizeof(w->rs_miss));
    memset(w->rl_ct_none_s, 0, sizeof(w->rl_ct_none_s));
    memset(w->rl_ct_hi_a, 0, sizeof(w->rl_ct_hi_a));
    memset(w->rl_ct_age_s, 0xFF, sizeof(w->rl_ct_age_s)); /* AZ_RL_CT_NEVER */
    w->rl_n = 0u;
    w->rl_acc_n = 0u;
    w->rl_hi_n = 0u;
    w->rl_en = 0u;
    w->rl_end_wait = 0u;
    az_rl_et_push(w);
    w->rl_raw_n = w->rl_raw_pos = 0u;
    w->rl_cyc_ok = 0u;
    w->rl_cyc_held = false;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->rl_inv[k] = 0u;
        w->rl_acc_t[k] = w->rl_acc_on[k] = 0.0f;
    }
}

/* ---- releasing ----------------------------------------------------------------------------------------------- */

void az_relay_release(az_ws_t *w)
{
    if (w->rl_claimed == 0u && !w->rl_heat && !w->rl_k4) return;
    uint8_t all = 0u;
    for (uint8_t k = 0; k < w->nz; k++) {
        uint8_t m = 0u;
        if ((w->rl_claimed & (1u << k)) && zones_config_get_relay_mask(w->zi[k], &m)) all = (uint8_t)(all | m);
    }
    if (all != 0u) { /* relays off first, never gated on the releases below; only the claimed tuned zones' relays are in the mask */
        for (uint8_t k = 0; k < w->nz; k++) heater_output_force_off(&s_at.zr[w->zi[k]].heater_state);
        const uint32_t since = kiln_io_relay_off_epoch();
        esp_err_t err = ESP_FAIL;
        for (uint8_t t = 0; t < 3u && err != ESP_OK; t++) err = kiln_io_owner_command_set_relay_mask_authorized_since(all, 0u, since);
        if (err != ESP_OK) { /* the OFF write failed three times: latch the zones blocked (the guards' own latch) and keep K4 released below */
            ESP_LOGE(AT_TAG, "all-zones relay release: the OFF write failed: %s -- zones latched blocked", esp_err_to_name(err));
            for (uint8_t k = 0; k < w->nz; k++) {
                if (w->rl_claimed & (1u << k)) relay_authority_set_zone_blocked(w->zi[k], true);
            }
        }
        for (uint8_t k = 0; k < w->nz; k++) sim_backend_note_zone_relay(w->zi[k], false);
    }
    for (uint8_t k = 0; k < w->nz; k++) {
        if (!(w->rl_claimed & (1u << k))) continue;
        uint8_t m = 0u;
        if (zones_config_get_relay_mask(w->zi[k], &m) && m != 0u) relay_authority_release_mask(m);
        relay_authority_zone_claim_end(RELAY_HEAT_ZONE_CLAIM_AUTOTUNE, (uint8_t)(1u << w->zi[k]));
    }
    if (w->rl_heat) relay_authority_heat_zone_claim_end(RELAY_HEAT_ZONE_CLAIM_AUTOTUNE);
    heat_enable_release(HEAT_ENABLE_CLAIMANT_AUTOTUNE);
    profile_executor_at_set_relay_zones(0u, 0.0f);
    w->rl_claimed = 0u;
    w->rl_heat = false;
    w->rl_k4 = false;
}

/* ---- hand-over ------------------------------------------------------------------------------------------------ */

/* RLDEAD: the slot whose relay was on for AZ_RL_CT_NONE_S s without its own current sensor reading current, or -1. The sensor must have shown current earlier this run
 * (counted in az_rl_guard_zone): one that never did is no evidence. */
static int az_rl_no_current_slot(const az_ws_t *w)
{
    for (uint8_t k = 0; k < w->nz; k++)
        if (w->rl_ct_none_s[k] >= AZ_RL_CT_NONE_S) return (int)k;
    return -1;
}

/* Helpers never call az_finish: they set the verdict (rl_fin) and the text, and az_relay_tick ends the run once. RLDEAD: every exit that would leave a result (measured or Quick) comes
 * through here with ok = true, so the no-current test sits here once: a dead element ends the run without a result, whatever the exit. */
static AZ_NOINLINE void az_rl_end_run(az_ws_t *w, bool ok)
{
    const int dead = ok ? az_rl_no_current_slot(w) : -1;
    if (dead >= 0) {
        w->flags &= ~(AUTOTUNE_AZ_FLAG_RELAY_DONE | AUTOTUNE_AZ_FLAG_RELAY_LIMIT | AUTOTUNE_AZ_FLAG_RELAY_SHORT | AUTOTUNE_AZ_FLAG_RELAY_WINDOW); /* the notes of the result that is not given */
        snprintf(w->msg, sizeof(w->msg), "zone %u: element weak or dead during the relay (no current, relay on %u s): no result", (unsigned)w->zi[dead] + 1u, (unsigned)w->rl_ct_none_s[dead]);
        ok = false;
    }
    w->rl_fin = true;
    w->rl_fin_ok = ok;
}

/* zone 0xFF = the claim as a whole or the board claim. */
static AZ_NOINLINE void az_rl_quick(az_ws_t *w, uint8_t zone, const char *why)
{
    w->flags |= AUTOTUNE_AZ_FLAG_RELAY_BLOCKED;
    if (zone == 0xFFu) snprintf(w->msg, sizeof(w->msg), "hand-over: claim blocked (%.40s): Quick result", why);
    else snprintf(w->msg, sizeof(w->msg), "hand-over: zone %u blocked (%.40s): Quick result", (unsigned)zone + 1u, why);
    az_rl_end_run(w, true);
}

/* The executor stop. False while it is refused (retried, 10 tries) or once the run ended. */
static AZ_NOINLINE bool az_rl_stop(az_ws_t *w)
{
    AZ_OUTSIDE_LOCK("hand-over stop");
    if (!w->rl_k4) { /* K4 first, so the executor's own release at the stop never drops it */
        const uint32_t he_epoch = heat_enable_claim_epoch(HEAT_ENABLE_CLAIMANT_AUTOTUNE);
        (void)heat_enable_acquire_since(HEAT_ENABLE_CLAIMANT_AUTOTUNE, he_epoch);
        w->rl_k4 = true;
    }
    if (!profile_executor_at_stop_for_handover()) {
        if (++w->hold_refused >= 10u) {
            snprintf(w->msg, sizeof(w->msg), "the executor refused the hand-over stop 10 times in a row");
            az_rl_end_run(w, false);
        }
        return false;
    }
    w->rl_stop_tick = xTaskGetTickCount();
    w->rl_gen = zones_config_generation();
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.az_phase = AUTOTUNE_AZ_RELAY; /* from here is_active_on_zone is true for the tuned zones (the claim is the engine's) */
    xSemaphoreGive(s_at.lock);
    w->rl_st = AZ_RL_CLAIM;
    return true;
}

/* Claims every tuned zone; the whole thing must land within AZ_HANDOVER_MAX_S of the stop. False while claiming or once the run ended. */
static AZ_NOINLINE bool az_rl_claim(az_ws_t *w)
{
    const uint32_t el_s = at_ticks_to_s(xTaskGetTickCount() - w->rl_stop_tick);
    const char *why = "";
    uint8_t bad = 0xFFu;
    for (uint8_t k = 0; k < w->nz; k++) {
        if (w->rl_claimed & (1u << k)) continue;
        const int rc = az_rl_claim_one(w, k, &why);
        if (rc == 2) { /* a latched zone is a guard trip that survived the stop, not a busy claimant: ABORTED, no Quick result */
            snprintf(w->msg, sizeof(w->msg), "zone %u: blocked by a guard trip at the hand-over", (unsigned)w->zi[k] + 1u);
            az_rl_end_run(w, false);
            return false;
        }
        if (rc != 0) {
            bad = w->zi[k];
            break;
        }
        w->rl_claimed = (uint8_t)(w->rl_claimed | (1u << k));
    }
    if (bad != 0xFFu) {
        if (el_s >= AZ_HANDOVER_MAX_S) az_rl_quick(w, bad, why);
        return false;
    }
    if (el_s > AZ_HANDOVER_MAX_S) {
        az_rl_quick(w, 0xFFu, "took over the hand-over limit");
        return false;
    }
    if (!w->rl_heat && !az_rl_claim_board(w, &why)) {
        az_rl_quick(w, 0xFFu, why);
        return false;
    }
    az_rl_init_drive(w);
    return true;
}

/* ---- the drive ------------------------------------------------------------------------------------------------ */

/* L2: a bad reading runs the sheath-lag filter with valid = false, as the executor does (the filter resets at once, so no stale lead is carried: the lead is 0 and the next valid reading re-primes it). */
static AZ_NOINLINE void az_rl_lag_invalid(az_ws_t *w, uint8_t k)
{
    float tau_s = 0.0f;
    bool lag_reset = false;
    (void)zones_config_get_tc_sheath_tau(w->zi[k], &tau_s);
    (void)tc_lag_comp_step(&w->rl_tcl[k], tau_s, NAN, false, 1.0f, &lag_reset);
    w->rl_lead_c[k] = w->rl_tcl[k].corr_c;
}

/* Reads every tuned zone's thermocouple (calibrated into last_good_c; a bad reading repeats the last good one and counts). False once the run ended. */
static AZ_NOINLINE bool az_rl_read(az_ws_t *w)
{
    thermo_channels_read(s_at.thermo_bus, &w->rl_snap);
    for (uint8_t k = 0; k < w->nz; k++) {
        uint8_t tmask = 0u;
        bool ok = false;
        float c = NAN;
        if (zones_config_get_thermo_mask(w->zi[k], &tmask)) {
            c = thermo_combine(w->rl_snap.raw_c, w->rl_snap.ok, THERMO_SNAPSHOT_CHANNELS, tmask, &ok);
            w->rl_held_mask = (uint8_t)(w->rl_held_mask & ~(1u << k));
            for (uint8_t hc = 0; hc < THERMO_SNAPSHOT_CHANNELS; hc++) {
                if (ok && (tmask & (1u << hc)) != 0u && w->rl_snap.held[hc]) { w->rl_cyc_held = true; w->rl_held_mask = (uint8_t)(w->rl_held_mask | (1u << k)); } /* tcdrop M4: valid for the guards, never for a cycle */
            }
        }
        w->rl_peer_ok[k] = ok && isfinite(c);
        if (ok && isfinite(c)) {
            w->rl_raw_c[k] = c;
            w->last_good_c[k] = zones_config_apply_cal(w->zi[k], c);
            {   /* A5: the executor's lead (tc_lag_comp on the offset-corrected reading, 1 Hz) -- identification keeps the measured reading, only the guards read the lead */
                float tau_s = 0.0f;
                bool lag_reset = false;
                (void)zones_config_get_tc_sheath_tau(w->zi[k], &tau_s);
                if ((w->rl_held_mask & (1u << k)) != 0u && tau_s > 0.0f) (void)tc_lag_comp_hold(&w->rl_tcl[k], w->last_good_c[k], 1.0f); /* tcdrop LOW 4: frozen on a held reading */
                else (void)tc_lag_comp_step(&w->rl_tcl[k], tau_s, w->last_good_c[k], true, 1.0f, &lag_reset);
                w->rl_lead_c[k] = w->rl_tcl[k].corr_c;
            }
            w->rl_inv[k] = 0u;
        } else if ((void)az_rl_lag_invalid(w, k), w->smp_inv = (uint8_t)(w->smp_inv | (1u << k)), ++w->rl_inv[k] >= AZ_SENSOR_INVALID_TICKS) {
            snprintf(w->msg, sizeof(w->msg), "zone %u: thermocouple reading invalid", (unsigned)w->zi[k] + 1u);
            az_rl_end_run(w, false);
            return false;
        }
    }
    return true;
}

#define AZ_RL_SETTLE_S 120u      /* E3r: floor of guard 3's off_settle_s: a zone commanded off this long has had its heat removed */
#define AZ_RL_VF_WATCH_S 300u    /* E3r: the verification window is the (configured) settle plus this long: it covers the dead time of a slow kiln (a big, dead-time x2 sim kiln
                                  * still climbs on heat that was on its way for about 5 min after every zone is commanded off; the engine measures no L) */
#define AZ_RL_VF_FIT_S 120u      /* the slope is a regression over the LAST this-many seconds of the window: by then the heat on its way has arrived (a healthy zone falls) */
#define AZ_RL_VERIFY_S (AZ_RL_SETTLE_S + AZ_RL_VF_WATCH_S) /* the window with the default settle: 420 s */
#define AZ_RL_WELD_SLOPE_C_MIN 0.2f /* E3r: a zone still rising at least this fast (C/min, regression over the last AZ_RL_VF_FIT_S of the window) with every relay commanded off is welded.
                                     * Noise (0.3 C, 120 s) moves the slope by about 0.05 C/min; a healthy zone falls 3-5 C/min there (the sim's forced-window sweep reports the
                                     * distribution); the slowest welded sim case (x0.68 power) still rises 0.43 C/min there. */
#ifndef ESP_PLATFORM
float az_rl_vf_last_slope_c_min;
int az_rl_vf_last_slot = -1;
uint8_t az_rl_tcn_max_inside; /* TCNOISE host seam, see autotune_engine_internal.h */
float az_rl_tcn_max_ratio;
#endif
#define AZ_RL_SETTLE_MAX_S 300u  /* E3r: the configured settle (up to 7200 s) is clamped for the window and the kiln-limit rule: the window may not lift guard 3 or the 16 h cap for hours */
#define AZ_RL_KILN_RISE_C 1.5f /* the kiln-limit rise compares 10-sample means (the engine has no noise estimate; 0.5 C noise moves a 10-sample mean by 0.16 C) */
/* The board-wide fault source of a global trip: latched until the operator acknowledges it. */
static AZ_NOINLINE void az_rl_raise_global(bool sensor_invalid)
{
    /* only ever a non-APP source (the app-hold check reads this literal): no caller can hand in SAFETY_FAULT_SRC_APP */
    uint32_t source = SAFETY_FAULT_SRC_THERMAL_SANITY;
    if (sensor_invalid) source = SAFETY_FAULT_SRC_THERMO;
    if (s_at.safety) (void)safety_link_set_fault_source(s_at.safety, source, true);
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.global_fault_source = source;
    xSemaphoreGive(s_at.lock);
}

/* A zone's thermal guard tripped: global trips raise the board-wide fault source, the rest block the zone (the single-zone escalation). */
static AZ_NOINLINE void az_rl_trip(az_ws_t *w, uint8_t k)
{
    const uint8_t zi = w->zi[k];
    const thermal_guard_state_t *gs = &s_at.zr[zi].guard_state;
    const thermal_guard_trip_t reason = gs->reason;
    const bool global = (reason == THERMAL_GUARD_TRIP_RUNAWAY || reason == THERMAL_GUARD_TRIP_MAX_TEMP || reason == THERMAL_GUARD_TRIP_MIN_TEMP ||
                         reason == THERMAL_GUARD_TRIP_SENSOR_INVALID);
    if (global) {
        az_rl_raise_global(reason == THERMAL_GUARD_TRIP_SENSOR_INVALID);
    } else {
        relay_authority_set_zone_blocked(zi, true);
    }
    snprintf(w->msg, sizeof(w->msg), "zone %u: relay guard tripped: %s", (unsigned)zi + 1u, gs->detail);
    az_rl_end_run(w, false);
}

/* The relay's band above T_test for slot k (M4): the relay's own (3 a, at least 10 C) or what a staggered window lets the zone rise on its own, whichever is
 * more; 1e9 while no k' and no full window are known (the band cannot be judged yet). */
static AZ_NOINLINE float az_rl_band(const az_ws_t *w, uint8_t k)
{
    const float swing = fmaxf(w->rl_ext[k] * (2.0f / 3.0f), w->rl_obs[k]); /* the known-k' allowance keeps its earlier 2 x ext */
    return (swing > 0.0f) ? fmaxf(fmaxf(3.0f * w->rl_a, 10.0f), 3.0f * swing) : 1e9f;
}

/* The configured guard-3 settle of slot k, floor 120 s, clamped to AZ_RL_SETTLE_MAX_S. */
static float az_rl_settle_s(const az_ws_t *w, uint8_t k)
{
    return fminf(fmaxf(s_at.zr[w->zi[k]].guard_cfg.off_settle_s, (float)AZ_RL_SETTLE_S), (float)AZ_RL_SETTLE_MAX_S);
}

/* Mean of slot k's last 10 readings. */
static float az_rl_hist_mean(const az_ws_t *w, uint8_t k)
{
    const uint8_t n = w->rl_hist_n < 10u ? w->rl_hist_n : 10u;
    if (n == 0u) return w->last_good_c[k];
    float m = 0.0f;
    for (uint8_t j = 0; j < n; j++) m += w->rl_hist[k][j];
    return m / (float)n;
}

/* The kiln limit (E3r): never waits on the verification window. ANY tuned zone commanded off for at least the guard-3 settle (the configured one, floor 120 s, clamped
 * to 300 s) that has also RISEN (10-sample means, AZ_RL_KILN_RISE_C) since its OFF writes began is a weld: latch THERMAL_SANITY and name that zone. Otherwise K4 and the
 * claims are released at once and the run ends unlatched (the Quick result). True: the run ended. */
static AZ_NOINLINE bool az_rl_weld_or_release(az_ws_t *w, uint8_t hot)
{
    for (uint8_t k = 0; k < w->nz; k++) {
        if (w->rl_off_s[k] == 0u) continue; /* never written OFF: no baseline */
        const thermal_guard_state_t *gs = &s_at.zr[w->zi[k]].guard_state;
        const float settle = az_rl_settle_s(w, k);
        const bool rose = az_rl_hist_mean(w, k) - w->rl_off_c[k] >= AZ_RL_KILN_RISE_C;
        if (rose && ((gs->off_window_active && gs->off_window_elapsed_s >= settle) || (float)w->rl_off_s[k] >= settle)) {
            az_rl_raise_global(false);
            snprintf(w->msg, sizeof(w->msg), "zone %u: possible welded relay or SSR (%.1f" UT_ABS " at the kiln limit with heat commanded off %us)", (unsigned)w->zi[k] + 1u,
                     (double)w->last_good_c[k], (unsigned)w->rl_off_s[k]);
            w->rl_vf = false;
            az_rl_end_run(w, false);
            return true;
        }
    }
    w->rl_vf = false;
    az_relay_release(w); /* relays off, claims and K4 released now */
    w->flags |= AUTOTUNE_AZ_FLAG_RELAY_LIMIT;
    snprintf(w->msg, sizeof(w->msg), "zone %u: %.1f" UT_ABS " is at the kiln limit: Quick result", (unsigned)w->zi[hot] + 1u, (double)w->last_good_c[hot]);
    az_rl_end_run(w, true);
    return true;
}

static AZ_NOINLINE void az_rl_verify_begin(az_ws_t *w, uint8_t k)
{
    float settle = (float)AZ_RL_SETTLE_S;
    for (uint8_t q = 0; q < w->nz; q++) settle = fmaxf(settle, az_rl_settle_s(w, q)); /* the configured guard-3 settle, floor 120 s, clamped to 300 s */
    w->rl_vf = true;
    w->rs_over = 0xFFu; /* the window breaks the record: the cycle in progress is not judged */
    w->rl_vf_k = k;
    w->rl_vf_s = 0u;
    w->rl_vf_len = (uint16_t)(settle + (float)AZ_RL_VF_WATCH_S);
    for (uint8_t q = 0; q < w->nz; q++) {
        w->rl_vf_y0[q] = w->last_good_c[q];
        w->rl_vf_sy[q] = w->rl_vf_sty[q] = 0.0;
        heater_output_force_off(&s_at.zr[w->zi[q]].heater_state);
    }
}

#ifndef ESP_PLATFORM
void az_relay_verify_begin(az_ws_t *w, uint8_t k) { az_rl_verify_begin(w, k); }
#endif

/* M4: a zone far above the relay's own band, or near the kiln's limit, ends the relay at once: everything goes to its low level (the release
 * switches every relay off) and the run ends with the Quick result, flagged RELAY_LIMIT. True when a zone is over. */
static AZ_NOINLINE bool az_rl_limit(az_ws_t *w)
{
    /* each zone's band: the relay's own (3 a, at least 10 C) or what a staggered window lets the zone rise on its own, whichever is more */
    float bmax = 0.0f;
    uint8_t hot = 0u, cold = 0u, cross = 0u;
    float cross_by = -1.0e9f;
    bool over = false;
    for (uint8_t k = 0; k < w->nz; k++) {
        if (w->last_good_c[k] < w->rl_zmin[k]) w->rl_zmin[k] = w->last_good_c[k];
        if (w->last_good_c[k] > w->rl_zmax[k]) w->rl_zmax[k] = w->last_good_c[k];
        /* no k' and no full window observed yet: the band cannot be judged, only the kiln limit below stands (the zone guards run regardless) */
        const float band = az_rl_band(w, k);
        if (band > bmax) bmax = band;
        if (w->last_good_c[k] > w->t_test_c + band) over = true;
        if (w->last_good_c[k] - w->t_test_c - band > cross_by) { cross_by = w->last_good_c[k] - w->t_test_c - band; cross = k; } /* the zone furthest past its own band */
        if (w->last_good_c[k] > w->last_good_c[hot]) hot = k;
        if (w->last_good_c[k] < w->last_good_c[cold]) cold = k;
    }
    if (++w->rl_wtick >= (uint32_t)(s_at.zr[w->zi[0]].heater_cfg.window_ms / 1000u > 0u ? s_at.zr[w->zi[0]].heater_cfg.window_ms / 1000u : 1u)) {
        w->rl_wtick = 0u; /* one heater window done: each zone's observed swing over it */
        for (uint8_t k = 0; k < w->nz; k++) {
            if (w->rl_zmax[k] >= w->rl_zmin[k] && w->rl_zmax[k] - w->rl_zmin[k] > w->rl_obs[k]) w->rl_obs[k] = w->rl_zmax[k] - w->rl_zmin[k]; /* the largest so far */
            w->rl_zmin[k] = 1e9f;
            w->rl_zmax[k] = -1e9f;
        }
    }
    const float c = w->last_good_c[hot];
    const bool kiln_near = c > w->kiln_max_c - 0.5f * w->rl_margin_c;
    if (w->rl_vf) { /* E3r: the verification window is running (every zone commanded OFF): the kiln limit never waits on it */
        if (kiln_near) return az_rl_weld_or_release(w, hot);
        if (w->rl_vf_s + AZ_RL_VF_FIT_S >= w->rl_vf_len) { /* the fit part: the last AZ_RL_VF_FIT_S seconds; every zone is commanded off, so every zone's slope counts, not only the one that crossed */
            const uint16_t t = (uint16_t)(w->rl_vf_s + AZ_RL_VF_FIT_S - w->rl_vf_len);
            for (uint8_t k = 0; k < w->nz; k++) {
                if (t == 0u) w->rl_vf_y0[k] = w->last_good_c[k];
                const double y = (double)(w->last_good_c[k] - w->rl_vf_y0[k]);
                w->rl_vf_sy[k] += y;
                w->rl_vf_sty[k] += y * (double)t;
            }
        }
        if (++w->rl_vf_s < w->rl_vf_len) return false;
        const double n = (double)AZ_RL_VF_FIT_S;
        const double st = n * (n - 1.0) / 2.0, stt = (n - 1.0) * n * (2.0 * n - 1.0) / 6.0;
        const double den = n * stt - st * st;
        double best = -1.0e9;
        uint8_t bk = 0u;
        for (uint8_t k = 0; k < w->nz; k++) {
            const double sl = den > 0.0 ? 60.0 * (n * w->rl_vf_sty[k] - st * w->rl_vf_sy[k]) / den : 0.0; /* C/min */
            if (sl > best) { best = sl; bk = k; }
        }
        w->rl_vf = false;
#ifndef ESP_PLATFORM
        az_rl_vf_last_slope_c_min = (float)best;
        az_rl_vf_last_slot = (int)bk;
#endif
        if (best >= (double)AZ_RL_WELD_SLOPE_C_MIN) {
            az_rl_raise_global(false);
            snprintf(w->msg, sizeof(w->msg), "zone %u: possible welded relay or SSR (%.1f" UT_DELTA " over T_test, still rising %.2f" UT_DELTA "/min after %us with every relay commanded off)",
                     (unsigned)w->zi[bk] + 1u, (double)(w->last_good_c[bk] - w->t_test_c), best, (unsigned)w->rl_vf_s);
            az_rl_end_run(w, false);
            return true;
        }
        /* settled: the normal RELAY_LIMIT Quick result below */
    } else {
        if (!over && !kiln_near) return false;
        if (kiln_near) return az_rl_weld_or_release(w, hot);
        az_rl_verify_begin(w, cross); /* a zone crossed its band: everything OFF, K4 and the claims kept, every zone watched */
        return false;
    }
    if (w->last_good_c[hot] - w->last_good_c[cold] > 1.5f * bmax) { /* one zone far below the others: its element is weak or dead (the others carry the common input) */
        snprintf(w->msg, sizeof(w->msg), "zone %u: element weak or dead during the relay (zone %u is %.0f" UT_DELTA " over)", (unsigned)w->zi[cold] + 1u, (unsigned)w->zi[hot] + 1u,
                 (double)(c - w->t_test_c));
        az_rl_end_run(w, false);
        return true;
    }
    w->flags |= AUTOTUNE_AZ_FLAG_RELAY_LIMIT;
    snprintf(w->msg, sizeof(w->msg), "zone %u: %.1f" UT_ABS " is over the relay limit: Quick result", (unsigned)w->zi[hot] + 1u, (double)c);
    az_rl_end_run(w, true);
    return true;
}

/* atswing2: the relay swing bar for the guard: AZ_RL_SWING_BAR_F x h at every test temperature, never under AZ_RL_SWING_BAR_MIN_C. A slow zone (the bottom zone of a tube kiln, first response 400 s) swings only
 * 0.8 to 1.5 x h in a 15 min window whatever the temperature, so the earlier bar of 2 h (1 h from 1100 C) ended healthy runs; a stalled reading is ended by the response check (atswrev2),
 * guard 7 and guard 4, so the bar only has to catch a flat reading (ATCANDLE_STUDY.md 8). */
static AZ_NOINLINE float az_rl_swing_bar(const az_ws_t *w)
{
    const float b = AZ_RL_SWING_BAR_F * w->rl_h;
    return (b > AZ_RL_SWING_BAR_MIN_C) ? b : AZ_RL_SWING_BAR_MIN_C; /* a NaN h gives the minimum */
}

/* atswrev2: the amplitude of the fundamental at the cycle period (period_s) in zone k's recorded points: a least-squares fit of a constant, a straight line and a sine and cosine of the
 * period together (the line and the fundamental are fitted jointly: removing the line first would take up to 61 percent of a fundamental that starts in phase with the cycle), A = the
 * length of the (sine, cosine) pair. Works in place on the workspace buffers (4 x 5 floats of locals). Returns -1 when the cycle is not judgeable: overflow, fewer than AZ_RL_RESP_MIN_PTS
 * points, points covering less than AZ_RL_RESP_COVER_F of the cycle, or a singular fit. */
static AZ_NOINLINE float az_rl_resp_amp(const az_ws_t *w, uint8_t k, float period_s)
{
    const uint16_t n = w->rs_n[k];
    if ((w->rs_over & (1u << k)) != 0u || n < AZ_RL_RESP_MIN_PTS || !(period_s > 0.0f)) return -1.0f;
    if ((float)n * (float)AZ_RL_RESP_STEP < AZ_RL_RESP_COVER_F * period_s) return -1.0f;
    const float *r = w->rs_r[k];
    const uint16_t *t = w->rs_t[k];
    float mr = 0.0f;
    for (uint16_t i = 0; i < n; i++) {
        if (!isfinite(r[i])) return -1.0f;
        mr += r[i];
    }
    mr /= (float)n;
    const float om = 6.2831853f / period_s, inv_p = 1.0f / period_s;
    float m[4][5];
    memset(m, 0, sizeof(m));
    for (uint16_t i = 0; i < n; i++) {
        const float ph = om * (float)t[i];
        const float f[4] = {1.0f, (float)t[i] * inv_p - 0.5f, sinf(ph), cosf(ph)};
        const float y = r[i] - mr;
        for (int p = 0; p < 4; p++) {
            for (int q = p; q < 4; q++) m[p][q] += f[p] * f[q];
            m[p][4] += f[p] * y;
        }
    }
    for (int p = 0; p < 4; p++)
        for (int q = 0; q < p; q++) m[p][q] = m[q][p];
    for (int c = 0; c < 4; c++) { /* Gauss-Jordan with partial pivoting */
        int piv = c;
        for (int q = c + 1; q < 4; q++)
            if (fabsf(m[q][c]) > fabsf(m[piv][c])) piv = q;
        if (!(fabsf(m[piv][c]) > 1.0e-6f)) return -1.0f;
        if (piv != c)
            for (int q = 0; q < 5; q++) { const float tmp = m[c][q]; m[c][q] = m[piv][q]; m[piv][q] = tmp; }
        const float d = 1.0f / m[c][c];
        for (int q = c; q < 5; q++) m[c][q] *= d;
        for (int p = 0; p < 4; p++) {
            if (p == c) continue;
            const float g = m[p][c];
            for (int q = c; q < 5; q++) m[p][q] -= g * m[c][q];
        }
    }
    return sqrtf(m[2][4] * m[2][4] + m[3][4] * m[3][4]);
}

/* atswrev2: a full relay cycle closed (flip to high): judge each zone, then start the next cycle's record. */
static AZ_NOINLINE void az_rl_resp_close(az_ws_t *w)
{
    const float period = (float)(w->rl_s - w->rs_s);
    if (w->rs_cyc < 0xFFu) w->rs_cyc++;
    for (uint8_t k = 0; k < w->nz; k++) {
        const float a = az_rl_resp_amp(w, k, period);
        if (w->rs_cyc <= AZ_RL_RESP_ARM || !(a >= 0.0f)) continue; /* not judgeable (-1) or not a number (a fit that overflowed): neither a hit nor a miss */
        if (a >= fmaxf(AZ_RL_RESP_MIN_F * w->rl_h, AZ_RL_RESP_MIN_ABS_C)) {
            w->rs_miss[k] = 0u;
        } else if (w->rs_miss[k] < 0xFFu && ++w->rs_miss[k] >= AZ_RL_RESP_N) {
            w->rs_trip = (uint8_t)(w->rs_trip | (1u << k));
        }
    }
}

/* atswrev2: one relay tick of the response check (after the readings, the branch and before the guards). flipped: the branch changed this tick. Only the readings and the relay level are used. */
static AZ_NOINLINE void az_rl_phase(az_ws_t *w, bool flipped)
{
    if (flipped && w->rl_hi) {
        if (w->rs_on) az_rl_resp_close(w);
        w->rs_on = true;
        w->rs_s = w->rl_s;
        w->rs_over = 0u;
        for (uint8_t k = 0; k < w->nz; k++) {
            w->rs_n[k] = 0u;
            w->rs_tick[k] = 0u;
        }
        return;
    }
    if (!w->rs_on) return;
    for (uint8_t k = 0; k < w->nz; k++) {
        const bool good = w->rl_inv[k] == 0u && (w->rl_held_mask & (1u << k)) == 0u && isfinite(w->last_good_c[k]); /* an invalid or held tick adds no point and never counts */
        if (!good || ++w->rs_tick[k] < AZ_RL_RESP_STEP) continue;
        w->rs_tick[k] = 0u;
        if (w->rs_n[k] >= AZ_RL_RESP_PTS) {
            w->rs_over = (uint8_t)(w->rs_over | (1u << k));
            continue;
        }
        const uint32_t dt = w->rl_s - w->rs_s;
        w->rs_r[k][w->rs_n[k]] = az_rl_hist_mean(w, k);
        w->rs_t[k][w->rs_n[k]] = (uint16_t)(dt > 0xFFFFu ? 0xFFFFu : dt);
        w->rs_n[k]++;
    }
}

/* The guard input for slot k (the raw reading, the peers, the held-off relay), then the zone's own guard state. True when it tripped. */
static AZ_NOINLINE bool az_rl_guard_zone(az_ws_t *w, uint8_t k, bool hi)
{
    const uint8_t zi = w->zi[k];
    at_zone_rt_t *zr = &s_at.zr[zi];
    const bool ok = w->rl_inv[k] == 0u;
    thermal_guard_input_t *g = &w->rl_gin;
    memset(g, 0, sizeof(*g));
    g->sensor_ok = ok;
    g->measurement_c = ok ? w->rl_raw_c[k] : w->last_good_c[k]; /* guards see RAW readings (a calibration offset may never hide a sensor) */
    g->cal_offset_c = ok ? w->last_good_c[k] - w->rl_raw_c[k] : 0.0f;
    g->natural_cool_rate_c_per_min = thermal_guard_natural_cool_rate(g->measurement_c, AUTOTUNE_FALLBACK_AMBIENT_C, 0.0f); /* g4cool: no model here: the slowest assumed tau */
    g->setpoint_c = w->t_test_c;
    g->commanded_duty = (ok && !w->rl_vf) ? (hi ? w->rl_hi_u[k] : w->rl_lo_u[k]) : 0.0f; /* the intended duty (0 in the verification window: every zone is commanded off) */
    g->duty_rail = g->commanded_duty; /* G12: the relay law's own level is its rail (0 = unset) */
    g->relay_held_off = g->commanded_duty > 0.0f && zr->heater_state.on_ms_this_window == 0u; /* SR-10: guard 3 arms while the window renders OFF */
    g->lead_c = ok ? w->rl_lead_c[k] : 0.0f;                                                   /* A5: the guards get the lead exactly as the executor passes it */
    g->response_time_s = w->l_meas[k]; /* g3lag: this zone's measured first response (0 = not seen: guard 3 uses its 300 s default settle) */
    g->peer_c = w->rl_raw_c;
    g->peer_ok = w->rl_peer_ok;
    g->peer_count = w->nz;
    g->peer_index_self = k;
    g->reading_held = ok && (w->rl_held_mask & (1u << k)) != 0u; /* tcdrop LOW 5: guard 7 pauses and the rate windows end on live ticks, as in the executor */
    g->dt_s = 1.0f;
    /* atrelayct: the executor's CT evidence (same code, latch and drift advice): a CT reading current with this window rendered fully off (relay_held_off, or the
     * verification window with every relay commanded off) trips guard 3 after its 30 s wait and 60 s sustain; the CT's own fall of about 10 s after a window ends is inside that wait. */
    profile_executor_at_g3_evidence(g, zi, zr->heater_state.relay_on, g->dt_s);
    if (zr->heater_state.relay_on && !w->rl_vf) { /* RLDEAD: what the zone's own sensor says while its relay is on. Guard 4's absolute floor and its proof that the sensor showed current this run,
                                                   * never ct_weld_threshold_a (it can come from a stored normal current); the only ratio is against this relay phase's own highest reading */
        const bool usable = g->ct_evidence && g->ct_live_run;
        const bool flows = usable && g->ct_current_a >= g->ct_g4_threshold_a;
        if (flows) w->rl_ct_none_s[k] = 0u;
        else if (usable && w->rl_ct_none_s[k] < 0xFFFFu) w->rl_ct_none_s[k]++; /* a missing or stale sample is no evidence of a dead element ... */
        if (flows) w->rl_ct_hi_a[k] = fmaxf(w->rl_ct_hi_a[k], g->ct_current_a);
        if (flows && g->ct_current_a >= AZ_RL_CT_KEEP * w->rl_ct_hi_a[k]) w->rl_ct_age_s[k] = 0u;
        else if (w->rl_ct_age_s[k] < AZ_RL_CT_NEVER) w->rl_ct_age_s[k]++; /* ... and none of a working one */
    }
    g->relay_min_swing_c = az_rl_swing_bar(w);
    /* E3r: guard 3 (heat commanded off, temperature rose) judges the rise from where the off window began. In the relay a zone commanded to its low
     * level (a duty under the heater's minimum on-time renders OFF) coasts and takes its neighbours' heat inside the band the relay itself allows (M4's
     * band); with readings that wobble the relay's levels grow and that excursion passes the stock 20 C. Guard 3's own margin therefore follows the band
     * (the stock margin or band + 2 h, whichever is more; a per-tick copy, the stored configuration is not changed). It is NOT the welded-relay catch in
     * the relay: past the band, az_rl_limit opens the verification window and judges the zones' slopes (THERMAL_SANITY on a weld). */
    thermal_guard_cfg_t gcl = zr->guard_cfg;
    {
        const float band = az_rl_band(w, k);
        const float m = (band < 1.0e8f) ? band + 2.0f * w->rl_h : 0.0f;
        gcl.runaway_margin_c = fmaxf(w->rl_g3_base[k] > 0.0f ? w->rl_g3_base[k] : 20.0f, m);
    }
    /* Guard 4 reads the raw value against the calibrated T_test: a reading corrected UP sits that much below it for good. The band is widened by the correction (capped), as
     * profile_executor_guard_drift_band_c does for a firing; without it a narrow stored band ends a healthy zone after one drift period. The other sign is inside thermal_guard_tick. */
    gcl.drift_hysteresis_c = (gcl.drift_hysteresis_c > 0.0f ? gcl.drift_hysteresis_c : THERMAL_GUARD_DRIFT_HYSTERESIS_C) + fminf(fmaxf(g->cal_offset_c + g->lead_c, 0.0f), THERMAL_GUARD_DRIFT_OFFSET_CAP_C);
    if (w->rl_vf) { gcl.runaway_margin_c = 1.0e9f; gcl.runaway_rate_c_per_min = 1.0e9f; } /* the verification window is the weld judge (it ends at the kiln limit at the latest): guard 3 would trip a healthy zone still coasting on its dead time */
    bool g3_trip = thermal_guard_tick(&zr->guard_state, &gcl, g);
    if (w->rl_vf) { /* the verification window judges: a response trip set on the tick it opened (or before) never fires, its count starts over */
        w->rs_trip = 0u;
        w->rs_miss[k] = 0u;
    } else if (!g3_trip && (w->rs_trip & (1u << k)) != 0u) { /* atswrev2: the zone's reading showed no response to the relay in its last AZ_RL_RESP_N cycles: ended as the swing guard ends it */
        thermal_guard_state_t *gs = &zr->guard_state;
        gs->is_tripped = true;
        gs->reason = THERMAL_GUARD_TRIP_RELAY_STALLED;
        gs->cool_exempt_now = false;
        snprintf(gs->detail, sizeof(gs->detail), "no response to heater switching in %u relay cycles", (unsigned)AZ_RL_RESP_N);
        g3_trip = true;
    }
    /* the margin actually in force on this tick (host tests read it): the CT extra is added while the margin is widened (a disabled margin stays disabled) */
    w->rl_g3_used = gcl.runaway_margin_c + ((zr->guard_state.g3_margin_widened && gcl.runaway_margin_c < 1.0e8f) ? THERMAL_GUARD_MARGIN_CT_EXTRA_C : 0.0f);
    return g3_trip;
}

/* Per zone: the relay_authority block (the per-zone gate), the limits, then the zone's own guard state. False once the run is to end. */
static AZ_NOINLINE bool az_rl_guards(az_ws_t *w, bool hi)
{
    uint32_t src = 0u;
    if (relay_authority_on_blocked(s_at.safety, &src)) {
        if ((src & SAFETY_FAULT_SRC_SAFETY_LINK) != 0u) { /* L3 (LINKSIL review): a firing rides out a silence under 30 s; the test does not */
            snprintf(w->msg, sizeof(w->msg), "the safety processor was silent for 1.5 s or more, so heat was blocked and the test ended (fault sources 0x%02X)", (unsigned)src);
        } else {
            snprintf(w->msg, sizeof(w->msg), "heat is blocked (safety trip, link loss or update), fault sources 0x%02X", (unsigned)src);
        }
        az_rl_end_run(w, false);
        return false;
    }
    for (uint8_t k = 0; k < w->nz; k++) {
        const uint8_t zi = w->zi[k];
        src = 0u;
        if (relay_authority_zone_blocked(s_at.safety, zi, &src)) {
            snprintf(w->msg, sizeof(w->msg), "zone %u: blocked during the relay (guard trip or heat block), sources 0x%02X", (unsigned)zi + 1u, (unsigned)src);
            az_rl_end_run(w, false);
            return false;
        }
    }
    if (az_rl_limit(w)) return false;
    profile_executor_at_g3_refresh(); /* atrelayct: one safety-link read and param scan per tick for every zone's CT evidence */
    for (uint8_t k = 0; k < w->nz; k++) {
        if (az_rl_guard_zone(w, k, hi)) {
            az_rl_trip(w, k);
            return false;
        }
    }
    return true;
}

/* The mean reading drives the branch; true when it flipped. */
static AZ_NOINLINE bool az_rl_branch(az_ws_t *w, float mean_c)
{
    if (w->rl_hi && mean_c > w->t_test_c + w->rl_h) {
        w->rl_hi = false;
        return true;
    }
    if (!w->rl_hi && mean_c < w->t_test_c - w->rl_h) {
        w->rl_hi = true;
        return true;
    }
    return false;
}

/* One relay-mask command for every tuned zone. The cap is the safety net: the offsets keep the count under it, so a suppression means they failed.
 * off_epoch was read at the top of the tick, before the guards: an all-off that lands in between refuses an ON write. */
static AZ_NOINLINE void az_rl_write(az_ws_t *w, uint32_t off_epoch)
{
    uint8_t all = 0u, on_mask = 0u;
    uint8_t want[AAZ_MAX_ZONES] = {0};
    bool before_on[AAZ_MAX_ZONES] = {false};
    uint32_t cc_before[AAZ_MAX_ZONES] = {0};
    uint8_t n_on = 0u;
    for (uint8_t k = 0; k < w->nz; k++) {
        const uint8_t zi = w->zi[k];
        at_zone_rt_t *zr = &s_at.zr[zi];
        const float duty = (w->rl_inv[k] != 0u || w->rl_vf) ? 0.0f : (w->rl_hi ? w->rl_hi_u[k] : w->rl_lo_u[k]); /* an invalid sensor: off at once */
        before_on[k] = zr->heater_state.relay_on;
        cc_before[k] = zr->heater_state.cycle_count;
        /* a level change waits for the window's own boundary, so the phase offsets survive every edge */
        want[k] = heater_output_duty(&zr->heater_state, &zr->heater_cfg, duty, 1000u) ? 1u : 0u;
        n_on = (uint8_t)(n_on + want[k]);
    }
    const uint8_t cap = zones_config_get_max_simultaneous_relays();
    for (uint8_t k = w->nz; cap > 0u && n_on > cap && k > 0u; k--) { /* highest slot first */
        if (want[k - 1u]) {
            want[k - 1u] = 0u;
            n_on--;
            w->rl_cap_sup++;
            heater_output_note_denied(&s_at.zr[w->zi[k - 1u]].heater_state, before_on[k - 1u], cc_before[k - 1u]);
        }
    }
    for (uint8_t k = 0; k < w->nz; k++) {
        uint8_t m = 0u;
        (void)zones_config_get_relay_mask(w->zi[k], &m);
        all = (uint8_t)(all | m);
        if (want[k]) on_mask = (uint8_t)(on_mask | m);
        w->rl_acc_on[k] += want[k] ? 1.0f : 0.0f;
        if (want[k]) {
            w->rl_off_s[k] = 0u;
        } else {
            if (w->rl_off_s[k] == 0u) w->rl_off_c[k] = az_rl_hist_mean(w, k); /* the 10-sample mean before the OFF writes began */
            if (w->rl_off_s[k] < 0xFFFFu) w->rl_off_s[k]++;
        }
    }
    const esp_err_t err = kiln_io_owner_command_set_relay_mask_authorized_since(all, on_mask, off_epoch);
    if (err != ESP_OK) ESP_LOGW(AT_TAG, "all-zones relay write failed: %s", esp_err_to_name(err));
    for (uint8_t k = 0; k < w->nz; k++) sim_backend_note_zone_relay(w->zi[k], want[k] != 0u);
    for (uint8_t k = 0; k < w->nz; k++) w->rl_hist[k][w->rl_hist_i] = w->last_good_c[k]; /* the last 10 readings (the kiln-limit rise compares their mean) */
    w->rl_hist_i = (uint8_t)((w->rl_hist_i + 1u) % 10u);
    if (w->rl_hist_n < 10u) w->rl_hist_n++;
}

/* One completed 10 s sample into the relay store: the means of the readings and the 60 s boxcar of the on-ticks (the delivered duty, like the
 * rest of the run), the common delivered duty u_c = mean_i(u_i / w_i). */
static AZ_NOINLINE void az_rl_sample(az_ws_t *w)
{
    const float inv = 1.0f / (float)w->rl_acc_n;
    float mean_t = 0.0f, uc = 0.0f;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->s_t[k] = w->rl_acc_t[k] * inv;
        w->rl_raw[k][w->rl_raw_pos] = w->rl_acc_on[k] * inv;
        w->s_on[k] = fminf(1.0f, fmaxf(0.0f, w->rl_acc_on[k] * inv)); /* E6b: the trace's raw delivered fraction */
        float m = 0.0f;
        const uint8_t bn = w->rl_bn[k] != 0u ? w->rl_bn[k] : (uint8_t)AZ_DELIVERED_WIN_SAMPLES;
        const uint8_t n = (uint8_t)(w->rl_raw_n + 1u > bn ? bn : w->rl_raw_n + 1u);
        for (uint8_t j = 0; j < n; j++) m += w->rl_raw[k][(w->rl_raw_pos + AZ_RL_RAW_MAX - j) % AZ_RL_RAW_MAX];
        w->s_d[k] = m / (float)n;
        w->s_c[k] = w->rl_hi ? w->rl_hi_u[k] : w->rl_lo_u[k];
        mean_t += w->s_t[k];
        uc += w->s_d[k] / w->rl_w[k];
        w->rl_acc_t[k] = w->rl_acc_on[k] = 0.0f;
    }
    w->rl_raw_pos = (uint8_t)((w->rl_raw_pos + 1u) % AZ_RL_RAW_MAX);
    if (w->rl_raw_n < AZ_RL_RAW_MAX) w->rl_raw_n++;
    const float hi_frac = (float)w->rl_hi_n * inv;
    w->rl_hi_n = 0u;
    w->rl_acc_n = 0u;
    if (w->rl_n < az_rl_ncap(w)) {
        float *row = w->rl_store[w->rl_n];
        row[0] = mean_t / (float)w->nz;
        row[1] = uc / (float)w->nz;
        for (uint8_t k = 0; k < AAZ_MAX_ZONES; k++) {
            row[2 + k] = k < w->nz ? w->s_t[k] : NAN;
            row[5 + k] = k < w->nz ? w->s_d[k] : NAN;
        }
        row[8] = hi_frac;
        w->rl_n++;
    }
    az_trace_sample(w, 7u); /* phase RELAY (the trace's phase-change marker), segment 7 = none */
}

/* A rising edge ends a cycle: the amplitude of the mean reading over it decides whether d grows (aaz_relay_next_d); four settled cycles end the relay. */
static AZ_NOINLINE bool az_rl_edge(az_ws_t *w)
{
    if (w->rl_cyc_held) { /* tcdrop M4: a held (not measured) reading fell in the cycle that just ended: it is not used. The settled-cycle count starts over, so the
                           * fit window (the last four whole cycles) lies entirely after it and the relay measures another cycle in its place. */
        if (w->rl_disc < 255u) w->rl_disc++;
        w->flags |= AUTOTUNE_AZ_FLAG_TC_DISCARD; /* tcdrop LOW 7: a discarded relay cycle says so itself (info only) */
        w->rl_cyc_held = false;
        w->rl_pmin = w->rl_pmax = w->t_test_c;
        w->rl_cyc_ok = 0u;
        w->rl_edges++;
        az_rl_et_push(w);
        return false;
    }
    const double a = 0.5 * (double)(w->rl_pmax - w->rl_pmin); /* the cycle's amplitude of the mean reading */
    w->rl_a = (float)a;
    const double nd = aaz_relay_next_d((double)w->rl_d, a, (double)w->rl_h, (double)w->rl_dmax);
    w->rl_pmin = w->rl_pmax = w->t_test_c;
    if (nd > (double)w->rl_d + 1e-9) { /* too small a swing: grow d, the settled-cycle count starts over from this edge */
        (void)az_rl_levels(w, nd);
        w->rl_cyc_ok = 0u;
        w->rl_edges = 1u;
        w->rl_en = 0u;
        az_rl_et_push(w);
        return false;
    }
    w->rl_cyc_ok++;
    w->rl_edges++;
    az_rl_et_push(w);
    if (w->rl_en == 4u && w->rl_end_wait == 0u) { /* MED-C backstop, judged once per change of d: the mean of the two cycles after the transient one (edges 1-3 since the change), under the period multiple of the heater window */
        double nmax = 0.0;
        for (uint8_t k = 0; k < w->nz; k++) {
            const double bn = (double)(w->rl_bn[k] != 0u ? w->rl_bn[k] : (uint8_t)AZ_DELIVERED_WIN_SAMPLES);
            if (bn > nmax) nmax = bn;
        }
        if ((double)(w->rl_et[5] - w->rl_et[3]) * 0.5 < AZ_RL_PERIOD_MULT * nmax * (double)AAZ_GB_SAMPLE_S) {
            w->rl_fast = true;
            w->flags |= AUTOTUNE_AZ_FLAG_RELAY_WINDOW;
            snprintf(w->msg, sizeof(w->msg), "the relay period is too short for the heater window: Quick result");
            az_rl_end_run(w, true);
            return true;
        }
    }
    /* The cycle that starts at the relay start or at the last change of d still carries the transient of the old amplitude: the fit takes the last four
     * whole cycles by the commanded edges, so wait for a fifth cycle and the fit window then lies entirely after the first one. */
    if (w->rl_cyc_ok >= AZ_RELAY_CYCLES + 1u) w->rl_end_wait = 2u; /* the closing edge reaches the store in the sample after the one it falls in */
    return false;
}

/* RLDEAD: the zone whose own element died in the relay gives a measurement that is not its own. Judged where the relay would finish, on the four whole cycles the fit uses (the five newest
 * rising edges of the commanded level, found as aaz_relay_fit_ex finds them; without five there is no fit either). A settled relay repeats its cycles; a zone without its heater cools
 * through them. It is ended when its cycle mean fell by more than AZ_RL_FALL_BASE_C + AZ_RL_FALL_SWING x its own swing (peak to peak) AND was still falling in the last cycle: a reading that
 * stepped down once and stayed (a thermocouple that moved, the 5-8 C steps of the real kiln's top reading) is no dead element. A step inside the last two cycles looks like one, so a zone whose own,
 * proven sensor still reads this relay phase's current is not judged: its element works, whatever the reading does. True: the run ended. */
static AZ_NOINLINE bool az_rl_dead_zone(az_ws_t *w)
{
    enum { NC = AZ_RELAY_CYCLES };
    const int n = (int)w->rl_n;
    if (n < 16) return false;
    float lo = w->rl_store[0][8], hi = lo;
    for (int i = 1; i < n; i++) {
        lo = fminf(lo, w->rl_store[i][8]);
        hi = fmaxf(hi, w->rl_store[i][8]);
    }
    const float mid = 0.5f * (lo + hi);
    int e[NC + 1], ne = 0;
    for (int i = n - 1; i >= 1 && ne <= NC; i--)
        if (w->rl_store[i][8] >= mid && w->rl_store[i - 1][8] < mid) e[NC - ne++] = i; /* e[0] oldest */
    if (ne <= NC) return false;
    for (uint8_t k = 0; k < w->nz; k++) {
        if (w->rl_ct_age_s[k] <= AZ_RL_CT_ALIVE_S) continue; /* its element carries current */
        float mean[NC], swing = 0.0f;
        for (int c = 0; c < NC; c++) {
            float sum = 0.0f, mn = 1.0e9f, mx = -1.0e9f;
            for (int i = e[c]; i < e[c + 1]; i++) {
                const float t = w->rl_store[i][2 + k];
                sum += t;
                mn = fminf(mn, t);
                mx = fmaxf(mx, t);
            }
            mean[c] = sum / (float)(e[c + 1] - e[c]);
            swing += (mx - mn) / (float)NC;
        }
        const float fall = mean[0] - mean[NC - 1];
        if (!(fall > AZ_RL_FALL_BASE_C + AZ_RL_FALL_SWING * swing) || !(mean[NC - 2] - mean[NC - 1] > AZ_RL_FALL_LAST * fall)) continue;
        snprintf(w->msg, sizeof(w->msg), "zone %u: element weak or dead, or thermocouple moved (reading fell %.0f" UT_DELTA "): no result", (unsigned)w->zi[k] + 1u, (double)fall);
        az_rl_end_run(w, false);
        return true;
    }
    return false;
}

/* The relay is done once the closing edge is in the store (the fit finds its five rising edges there). */
static AZ_NOINLINE bool az_rl_done_check(az_ws_t *w)
{
    if (w->rl_end_wait == 0u || --w->rl_end_wait != 0u) return false;
    if (az_rl_no_current_slot(w) < 0 && az_rl_dead_zone(w)) return true; /* RLDEAD: a zone without current is named by az_rl_end_run below (the surer evidence) */
    w->flags |= AUTOTUNE_AZ_FLAG_RELAY_DONE;
    if (w->rl_cap_sup > 0u) ESP_LOGW(AT_TAG, "all-zones relay: the load-cap safety net suppressed %u zone-ticks", (unsigned)w->rl_cap_sup);
    snprintf(w->msg, sizeof(w->msg), "relay measured: four settled cycles (cap suppressed %u)", (unsigned)w->rl_cap_sup);
    az_rl_end_run(w, true);
    return true;
}

static AZ_NOINLINE void az_rl_status(az_ws_t *w)
{
    float mean_c = 0.0f, mean_u = 0.0f;
    for (uint8_t k = 0; k < w->nz; k++) {
        mean_c += w->last_good_c[k];
        mean_u += w->rl_vf ? 0.0f : (w->rl_hi ? w->rl_hi_u[k] : w->rl_lo_u[k]); /* every zone is commanded off inside the verification window */
    }
    mean_c /= (float)w->nz;
    mean_u /= (float)w->nz;
    const uint32_t el = at_ticks_to_s(xTaskGetTickCount() - w->start_tick);
    const float left = (float)(az_rl_ncap(w) * AAZ_GB_SAMPLE_S) - (float)w->rl_s;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.az_phase = AUTOTUNE_AZ_RELAY;
    s_at.est_remaining_s = left > 0.0f ? left : 0.0f;
    s_at.az_warmup_hold = false;
    s_at.az_dwell_max_left_s = s_at.az_relay_need_s = 0u; /* ATDWELL-A: the hold is over */
    s_at.az_flags = w->flags;
    s_at.actual_c = mean_c;
    s_at.actual_valid = true;
    s_at.duty = mean_u;
    s_at.elapsed_s = el;
    xSemaphoreGive(s_at.lock);
}

/* TCNOISE (docs/sim/TCNOISE_STUDY.md, tc_noise_detect.h): the relay phase is driven by the engine, so the executor's detector does not see it; the same pure rule runs here, one call per
 * 1 Hz tick after az_rl_write(), on the raw combined reading and the zone's relay state as commanded (a cap suppression has already rewound it). A zone with an invalid or held reading
 * resets its sampling. Only sets w->tcn_mask (the result flag); it never changes a command, a guard or the run. */
static AZ_NOINLINE void az_rl_tcnoise(az_ws_t *w)
{
    int8_t edge[AAZ_MAX_ZONES];
    for (uint8_t k = 0; k < w->nz; k++) edge[k] = tcn_edge(&w->rl_tcn[k], s_at.zr[w->zi[k]].heater_state.relay_on);
    for (uint8_t k = 0; k < w->nz; k++) {
        float cap_c_per_s = 0.0f;
        {
            float ceiling_c_per_hr = 0.0f;
            if (zones_config_get_max_ramp(w->zi[k], &ceiling_c_per_hr) && isfinite(ceiling_c_per_hr) && ceiling_c_per_hr > 0.0f) cap_c_per_s = ceiling_c_per_hr / 3600.0f;
        }
        tcn_seed(&w->rl_tcn[k], w->tcn_rise[k]); /* once: the bounded rise the executor measured before the relay phase */
        const bool ok = w->rl_peer_ok[k] && (w->rl_held_mask & (1u << k)) == 0u && w->rl_inv[k] == 0u;
        if (tcn_tick(&w->rl_tcn[k], w->rl_raw_c[k], ok, edge[k], tcn_peer_edge(edge, w->nz, k), 1.0f, cap_c_per_s) && (w->tcn_mask & (1u << w->zi[k])) == 0u) {
            w->tcn_mask = (uint8_t)(w->tcn_mask | (1u << w->zi[k]));
            profile_executor_tcnoise_mark(w->zi[k]); /* show it live: the executor owns the status bit */
        }
#ifndef ESP_PLATFORM
        if (w->rl_tcn[k].max_inside > az_rl_tcn_max_inside) az_rl_tcn_max_inside = w->rl_tcn[k].max_inside;
        if (w->rl_tcn[k].max_ratio > az_rl_tcn_max_ratio) az_rl_tcn_max_ratio = w->rl_tcn[k].max_ratio;
#endif
    }
}

static AZ_NOINLINE void az_rl_drive(az_ws_t *w)
{
    const uint32_t off_epoch = kiln_io_relay_off_epoch(); /* M2: before the guards, so an all-off that lands during them refuses the write */
    if (!w->rl_vf && at_ticks_to_s(xTaskGetTickCount() - w->start_tick) >= (uint32_t)AUTOTUNE_AZ_RUN_CAP_S) { /* a running verification window finishes its verdict first */
        w->flags |= AUTOTUNE_AZ_FLAG_RELAY_SHORT;
        snprintf(w->msg, sizeof(w->msg), "whole-run limit of 16 h reached in the relay: Quick result");
        az_rl_end_run(w, true);
        return;
    }
    if (!az_rl_read(w)) return;
    float mean_c = 0.0f;
    for (uint8_t k = 0; k < w->nz; k++) mean_c += w->last_good_c[k];
    mean_c /= (float)w->nz;
    if (mean_c > w->rl_pmax) w->rl_pmax = mean_c;
    if (mean_c < w->rl_pmin) w->rl_pmin = mean_c;
    const bool changed = w->rl_vf ? false : az_rl_branch(w, mean_c);
    if (!w->rl_vf) az_rl_phase(w, changed);
    if (!az_rl_guards(w, w->rl_hi)) return;
    az_rl_write(w, off_epoch);
    az_rl_tcnoise(w); /* TCNOISE: advice only, after the relays were commanded */
    if (w->rl_vf) { /* E3r: the verification window: no samples, no edges */
        az_rl_status(w);
        return;
    }
    if (w->rl_hi) w->rl_hi_n++;
    for (uint8_t k = 0; k < w->nz; k++) w->rl_acc_t[k] += w->last_good_c[k];
    w->rl_acc_n++;
    w->rl_s++;
    if (changed && w->rl_hi && w->rl_end_wait == 0u && az_rl_edge(w)) return; /* a rising edge: the cycle just ended */
    if (w->rl_acc_n >= (uint8_t)AZ_SAMPLE_TICKS) {
        az_rl_sample(w);
        if (az_rl_done_check(w)) return;
        if (w->rl_n >= az_rl_ncap(w)) {
            w->flags |= AUTOTUNE_AZ_FLAG_RELAY_SHORT;
            snprintf(w->msg, sizeof(w->msg), "the relay did not settle in %u h (store full): Quick result", (unsigned)(az_rl_ncap(w) * AAZ_GB_SAMPLE_S / 3600u));
            az_rl_end_run(w, true);
            return;
        }
    }
    az_rl_status(w);
}

/* Ends the run once, from the tick: a helper only sets the verdict and the text. */
static AZ_NOINLINE void az_rl_finish(az_ws_t *w)
{
    if (!w->rl_fin) return;
    w->rl_fin = false;
    az_finish(w, w->rl_fin_ok, w->msg);
}

void az_relay_tick(az_ws_t *w)
{
    profile_executor_at_engine_heartbeat(); /* M1: the executor's idle branch forces the relays off when this stops for 120 s */
    if (!profile_executor_at_board_lock()) { /* H1/L1: a lock found cleared means the 120 s backstop fired (an operator Stop in the relay phase keeps the lock) or a Stop outside it asked first */
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        const bool req = s_at.az_abort_req; /* re-read as LOW-3 does */
        w->abort_op = req && s_at.az_abort_op; /* only a positively requested operator Stop; a cleared lock alone, or a pending fault abort, is a fault */
        xSemaphoreGive(s_at.lock);
        az_finish(w, false, req ? NULL : "the autotune engine did not respond for 120 s"); /* with a request the reason it left (operator Stop, or a fault abort's own text) stays */
        return;
    }
    const uint32_t rl_s0 = (uint32_t)w->rl_s;
    if (w->rl_st == AZ_RL_STOP && !az_rl_stop(w)) {
        az_rl_finish(w);
        return;
    }
    if (w->rl_st == AZ_RL_CLAIM && !az_rl_claim(w)) {
        az_rl_finish(w);
        return;
    }
    if (w->rl_st == AZ_RL_DRIVE) az_rl_drive(w);
    if ((uint32_t)w->rl_s == rl_s0) az_trace_gap_tick(w, 7u); /* E6b: a tick that gathered no sample (hand-over, claim, weld-verification window, an early return) still advances the trace clock */
    az_rl_finish(w);
}

/* ==== E3p: relay fit and result (docs/AUTOTUNE_ALL_ZONES.md "E3p") =========================================================================
 * Called once by the exit funnel (az_finish), engine task, no lock held, before the workspace is freed; the result lands in w->rs and az_finish copies it,
 * zone-indexed, into s_at.az_res. Every helper is its own noinline frame (the engine task's stack ceiling); the relay fit's arrays are one transient PSRAM
 * block (8 x n doubles, about 46 kB at the 2 h store), the fit struct and the matched FOPDT live in the workspace.
 *
 * Refused (no gains, kind REFUSED, no Quick result either): the run ended with REACH_STOP, TEST_STOP, DWELL_NONE or HOLD_REFUSED in az_flags, or NOT_SOAKED with no finished relay (E3s), or on a
 * safety or fault abort (every ABORTED except an operator Stop, told apart by the abort source). Those runs have no dwell result or ended on a guard.
 * An operator Stop after a valid dwell and RELAY_LIMIT give the flagged Quick result from the dwell (SIMC), the relay data discarded.
 *
 * With a dwell result: FULL = relay fit, the common-mode FOPDT matched at the measured point with the INCREMENTAL K of the two-point loss model, its
 * ultimate point (Ku, Tu), Tyreus-Luyben per zone kp_i = w_i Ku / 2.2, Ti = 2.2 Tu (the S4 rule; not the describing-function Ku). A refused two-point refit falls
 * back to the secant K (flag SECANT_K). No usable relay (skipped, blocked, short, fit failed): SIMC PI on the secant K, tau = K / k' and the cold-start tangent L
 * (30 s floor in the rule, 60 s default when no tangent), flagged; the kind says why (SKIPPED by the plan's skip rules, QUICK when a relay was due and ended
 * without a result). The gains then go through az_res_gains_ok: out of bounds they are WITHHELD (flag BOUNDS), never clamped. Only a FULL (relay) result is clamped, and only up to 1.5 x the kp x span bound (az_res_bound): a SIMC result over the bound is withheld as before. */

/* Test hook: a host harness may inject the plant's true dead time for slot k (0 = none, the normal case); production never defines it. */
#if defined(ESP_PLATFORM) && defined(AZ_RES_L_OVERRIDE_S)
#error "AZ_RES_L_OVERRIDE_S is a host-test hook and must never be defined in a target build"
#endif
#ifndef AZ_RES_L_OVERRIDE_S
#define AZ_RES_L_OVERRIDE_S(w, k) (0.0)
#endif
#if defined(ESP_PLATFORM) && defined(AZ_RES_TANGENT_OVERRIDE_S)
#error "AZ_RES_TANGENT_OVERRIDE_S is a host-test hook and must never be defined in a target build"
#endif
#ifndef AZ_RES_TANGENT_OVERRIDE_S
#define AZ_RES_TANGENT_OVERRIDE_S(w, k) (0.0) /* host-test hook: a cold-start tangent L for slot k (the snapshot tests have no candle-ramp data); production never defines it */
#endif
#if defined(ESP_PLATFORM) && defined(AZ_RES_TAU_SCALE)
#error "AZ_RES_TAU_SCALE is a host-test hook and must never be defined in a target build"
#endif
#ifndef AZ_RES_TAU_SCALE
#define AZ_RES_TAU_SCALE(w, k) (1.0) /* host-test hook: scales the tau the no-relay SIMC sees (a mis-estimated tau) */
#endif
#define AZ_RES_L_DEFAULT_S 60.0
#define AZ_RES_SIMC_L_FLOOR_S 90.0  /* no-relay SIMC: the L the rule uses is at least this (every sim plant's true L is 110-190 s; a shorter L over-fires) */
#define AZ_RES_L_FLOOR_S 30.0       /* the SIMC rule's floor on L (the S4 harness) */
#define AZ_RES_KP_SPAN_MAX 40.0     /* kp x (T_test - T_amb) <= this: a proportional band no narrower than 2.5 % of the span. The S4 sweep's oracle gains span 7-25 (kp x span); 40 leaves margin above the largest and refuses a gain that is not even the right order */
#define AZ_RES_SIMC_TAU_FRAC 0.034   /* no-relay SIMC: the closed-loop time constant is at least this fraction of tau (E3u: 0.034, was 0.053: with the shorter L' the old floor left Kp at 0.5x the oracle on the 3-zone kilns; 0.032 is the smallest that holds Kp <= 1.5 of the oracle at a 3x tau over-estimate, size_20min_1z; 0.01 refuses firings on the kp x span bound) */
#define AZ_RES_SIMC_TI_L 8.0        /* no-relay SIMC: Ti = max(this x L', AZ_RES_SIMC_TI_TAU x tau) (E3u; was 13 L) */
#define AZ_RES_KP_CLAMP_RATIO 1.5   /* CKPT W: a Kp up to this many times the kp x span bound is clamped to it (flagged KP_CLAMPED); beyond it the result is refused as before */
#define AZ_RES_TI_MAX_S (16.0 * 3600.0)
#define AZ_RES_RANGE_FLOOR_C 25.0
#define AZ_RES_TANGENT_SCALE 0.25   /* E3u: L' = this x the cold tangent L. SIM-DERIVED: the tangent runs 3.4-3.8x the true L on every sim plant (E3t); the real kiln's tangent bias is unknown */
#define AZ_RES_SIMC_TI_TAU 0.3      /* E3u: no-relay Ti = max(8 L', this x tau): 0.3-0.4 measured, a larger value makes Ti 7x the oracle on the 3-zone kilns (size_6h_3z guard 1) */
#define AZ_RES_LOOP_MIN 2.6         /* E3u: a no-relay result whose loop gain Kp x K = tau / (tc + L') is under this is REFUSED (REF_LOOP_WEAK). Sim sweep (8 seeds x 25 presets): every result under 2.5 tripped guard 4 in the first ramp (small_tau15, small_tau15_b20, one small_tau30_pwr1p5), the healthy ones start at 2.73; big kilns sit near 24 */
#define AZ_RES_TANGENT_WIN 6

uint32_t az_res_refusal(uint32_t az_flags, bool ok_result, bool op_stop)
{
    uint32_t r = 0u;
    if (az_flags & AUTOTUNE_AZ_FLAG_REACH_STOP) r |= AUTOTUNE_AZ_RF_REF_REACH;
    if (az_flags & AUTOTUNE_AZ_FLAG_TEST_STOP) r |= AUTOTUNE_AZ_RF_REF_TEST;
    if (az_flags & AUTOTUNE_AZ_FLAG_DWELL_NONE) r |= AUTOTUNE_AZ_RF_REF_DWELLNONE;
    if (az_flags & AUTOTUNE_AZ_FLAG_HOLD_REFUSED) r |= AUTOTUNE_AZ_RF_REF_HOLD;
    /* RELAY_LIMIT is NOT a refusal: the dwell result is valid and the run ends in the flagged Quick result (the relay data is discarded). An abort is a
     * refusal unless it is an operator Stop (the abort SOURCE, az_abort_op, not the text): guard trips, link loss, max_temp, a latched or blocked zone, a
     * dead element and the engine-dead watchdog are all refused. */
    /* E3s: a dwell that did not soak (4 h maximum, or cut by the 16 h cap) gives a K_i that is an extrapolation (22 % off in the E3q sweep): with no measured relay
     * to stand on there are no gains. A relay that finished measures the zone itself, so that run is not refused. */
    if ((az_flags & AUTOTUNE_AZ_FLAG_NOT_SOAKED) && !((az_flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) && !(az_flags & (AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_LIMIT)))) r |= AUTOTUNE_AZ_RF_REF_UNSOAKED;
    if (!ok_result && !op_stop) r |= AUTOTUNE_AZ_RF_REF_ABORTED;
    return r;
}

bool az_res_gains_ok(double kp, double ti_s, double l_s, double span_c)
{
    if (!(isfinite(kp) && kp > 0.0 && isfinite(ti_s) && ti_s > 0.0)) return false;
    if (!(isfinite(span_c) && span_c > 0.0) || kp * span_c > AZ_RES_KP_SPAN_MAX) return false; /* over-fire: a band narrower than 2.5 % of the span */
    if (ti_s > AZ_RES_TI_MAX_S) return false;
    if (isfinite(l_s) && ti_s < l_s) return false;                                          /* integral faster than the dead time */
    return true;
}

static AZ_NOINLINE void az_res_clear(az_result_t *r, uint8_t zone)
{
    memset(r, 0, sizeof(*r));
    r->kind = AUTOTUNE_AZ_RES_NONE;
    r->zone = zone;
    r->k = r->kprime = r->tau_s = r->l_s = r->alpha = r->beta = r->w = r->l_meas_s = NAN;
    r->ku = r->tu_s = r->kp = r->ti_s = r->pid_range_c = r->ff_k = r->ff_tau_s = r->ff_l_s = r->l_use_s = r->tan_l_s = r->tan_ratio = r->shadow_kp = r->shadow_ti_s = NAN;
}

/* The zone's heater window in seconds (the FF dead time is L + one window, the range allowance L + half of it). */
static AZ_NOINLINE double az_res_window_s(const az_ws_t *w, uint8_t k)
{
    return (double)zone_heater_cfg_for_zone(w->zi[k]).window_ms / 1000.0;
}

/* The delivered-duty boxcar of slot k in samples (0 = not set: the 60 s default). */
static inline double az_res_bn(const az_ws_t *w, uint8_t k)
{
    return (double)(w->rl_bn[k] != 0u ? w->rl_bn[k] : (uint8_t)AZ_DELIVERED_WIN_SAMPLES);
}

/* The relay fit on the stored relay samples, then the common-mode matched FOPDT (incremental K, else the secant) and its ultimate point.
 * The whole cycles are found on the COMMANDED level (column 8), not on the delivered duty: that one is smoothed over a heater window and carries its ripple
 * (a window longer than the boxcar once locked the fit onto it). False (flagged by the caller) when the data or the fit is unusable, or when the fitted period
 * is not the relay's: under the period multiple (3) of the heater window, or more than 25 % from the mean commanded cycle the engine timed. */
#if defined(ESP_PLATFORM) && defined(AZ_RES_RELAY_FIT_FAIL)
#error "AZ_RES_RELAY_FIT_FAIL is a host-test hook and must never be defined in a target build"
#endif
#ifndef AZ_RES_RELAY_FIT_FAIL
#define AZ_RES_RELAY_FIT_FAIL() false /* host-test hook: force the relay fit to fail (the NO_RELAY_FIT population); production never defines it */
#endif
static AZ_NOINLINE bool az_res_relay_fit(az_ws_t *w, bool *secant)
{
    if (AZ_RES_RELAY_FIT_FAIL()) return false;
    const int n = (int)w->rl_n;
    if (n < 16) return false;
    double *buf = (double *)heap_caps_malloc((size_t)9 * (size_t)n * sizeof(double), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return false;
    double *col[9];
    for (int c = 0; c < 9; c++) col[c] = buf + (size_t)c * (size_t)n;
    for (int i = 0; i < n; i++) {
        col[0][i] = (double)w->rl_store[i][0];
        col[1][i] = (double)w->rl_store[i][1];
        col[8][i] = (double)w->rl_store[i][8];
        for (int k = 0; k < 3; k++) {
            col[2 + k][i] = isfinite(w->rl_store[i][2 + k]) ? (double)w->rl_store[i][2 + k] : 0.0;
            col[5 + k][i] = isfinite(w->rl_store[i][5 + k]) ? (double)w->rl_store[i][5 + k] : 0.0;
        }
    }
    const double *tz[3] = {col[2], col[3], col[4]};
    const double *uz[3] = {col[5], col[6], col[7]};
    const bool fit = aaz_relay_fit_ex(col[0], col[1], col[8], tz, uz, (int)w->nz, n, (double)AAZ_GB_SAMPLE_S, &w->rs_rf);
    free(buf);
    if (!fit || !w->rs_rf.ok) return false;
    double nmax = 0.0;
    for (uint8_t k = 0; k < w->nz; k++) {
        const double bn = az_res_bn(w, k);
        if (bn > nmax) nmax = bn;
    }
    const double dt = (double)AAZ_GB_SAMPLE_S;
    if (w->rs_rf.tu_s < AZ_RL_PERIOD_MULT * nmax * dt) return false; /* under the period multiple of the heater window: the fit found the window, not the loop */
    if (w->rl_en >= 5u) {
        const double mp = (double)(w->rl_et[5] - w->rl_et[1]) * 0.25;
        if (!(mp > 0.0) || fabs(w->rs_rf.tu_s - mp) > 0.25 * mp) return false;
    }
    /* The stored delivered duty is the trailing mean of the on-fraction over one heater window (smooth enough to carry the fundamental; a raw 10 s on-fraction
     * toggles inside every heater window): a boxcar of N samples, centred N / 2 samples before the sample end, while the fit assumes its u samples half a
     * sample before the reading's. The lag the fit measures is short by (N / 2 - 1) samples and the input amplitude is read low by the boxcar gain
     * sinc(w W / 2); correct both before the matched FOPDT is built. Each zone with its own window; the common input is the MEAN of the zones' boxcars, so
     * its correction is the complex mean of the zones' (gain, lag) responses (equal windows: that zone's own correction). */
    {
        const double wr = w->rs_rf.w_rad_s;
        double zr = 0.0, zi = 0.0;
        for (uint8_t k = 0; k < w->nz; k++) {
            const double bn = az_res_bn(w, k);
            const double x = 0.5 * wr * bn * dt;
            const double h = x > 1e-9 ? sin(x) / x : 1.0;
            const double lag = wr * (bn * 0.5 - 1.0) * dt;
            zr += h * cos(lag) / (double)w->nz;
            zi += h * sin(lag) / (double)w->nz;
            w->rs_rf.phase_i_rad[k] += lag;
            if (w->rs_rf.ku_i[k] > 0.0 && h > 0.2) w->rs_rf.ku_i[k] /= h; /* the zone's own gain, read low by its own boxcar */
        }
        const double hc = sqrt(zr * zr + zi * zi);
        if (!(hc > 0.2)) return false; /* the boxcars have all but removed the fundamental: no fit */
        w->rs_rf.phase_c_rad += atan2(zi, zr);
        w->rs_rf.gain_c *= hc;
    }
    double kc = 0.0, ks = 0.0;
    bool all_two = true;
    for (uint8_t k = 0; k < w->nz; k++) {
        ks += w->dw_w[k] * w->dw_k[k];
        const double du = (w->dw_two_pt & (1u << k)) ? aaz_loss_du_dt(&w->loss[k], (double)w->t_test_c) : NAN;
        if (isfinite(du) && du > 0.0) kc += w->dw_w[k] / du;
        else all_two = false;
    }
    ks /= (double)w->nz;
    kc /= (double)w->nz;
    *secant = false;
    if (all_two && aaz_fopdt_at_w(kc, w->rs_rf.gain_c, w->rs_rf.phase_c_rad, w->rs_rf.w_rad_s, &w->rs_fc) &&
        aaz_ultimate_point(&w->rs_fc, &w->rs_tu, &w->rs_ku))
        return true;
    *secant = true; /* the flagged fallback: the single-point match with the secant K */
    return aaz_fopdt_at_w(ks, w->rs_rf.gain_c, w->rs_rf.phase_c_rad, w->rs_rf.w_rad_s, &w->rs_fc) && aaz_ultimate_point(&w->rs_fc, &w->rs_tu, &w->rs_ku);
}

/* The cold-start tangent L of slot k (the first readings); 0 = none. */
static AZ_NOINLINE double az_res_tangent_l(az_ws_t *w, uint8_t k)
{
    if (AZ_RES_TANGENT_OVERRIDE_S(w, k) > 0.0) return AZ_RES_TANGENT_OVERRIDE_S(w, k);
    if (w->tan_n < 2u * AZ_RES_TANGENT_WIN) return 0.0;
    const int n = (int)w->tan_n;
    for (int i = 0; i < n; i++) if (w->tan_h[i] & (1u << k)) { w->tan_held_zones |= (uint8_t)(1u << k); return 0.0; } /* tcdrop H1: a squeezed time axis would give a short L */
    for (int i = 0; i < n; i++) w->dwd[i] = (double)w->tan_t[k][i];
    double l = 0.0, sl = 0.0;
    if (!aaz_tangent_l(w->dwd, n, (double)AAZ_GB_SAMPLE_S, w->dwd[0], AZ_RES_TANGENT_WIN, &l, &sl)) return 0.0;
    return (isfinite(l) && l > 0.0) ? l : 0.0;
}

/* The k' of slot k: the checkpoint's, else the dwell entry's (0 = none). */
static AZ_NOINLINE double az_res_kprime(const az_ws_t *w, uint8_t k)
{
    if (w->kp_use[k] > 0.0 && isfinite(w->kp_use[k])) return w->kp_use[k];
    if (w->dw_kp[k] > 0.0 && isfinite(w->dw_kp[k])) return w->dw_kp[k];
    return 0.0;
}

/* Fills slot k: K, k', tau, loss model, the FF model and pid_range_c (everything that does not depend on the rule). */
static AZ_NOINLINE void az_res_model(az_ws_t *w, uint8_t k, double l_s, bool scale_tangent)
{
    az_result_t *r = &w->rs[k];
    const double kp_ = az_res_kprime(w, k);
    r->k = (float)w->dw_k[k];
    r->w = (float)w->dw_w[k];
    if (w->has_curve[k] && w->loss[k].ok) {
        r->alpha = (float)w->loss[k].alpha;
        r->beta = (float)w->loss[k].beta;
    }
    r->l_s = (float)l_s;
    if (w->kp_held_zones & (1u << k)) r->flags |= AUTOTUNE_AZ_RF_TC_DROPOUT; /* the withheld k' and tau: thermocouple dropouts */
    if (w->tan_held_zones & (1u << k)) r->flags |= AUTOTUNE_AZ_RF_TC_DROPOUT;
    /* ATTIME: a FULL result on the cold tangent (TANGENT_L) carries the tube lag at ambient (609-637 s against 68-85 s on relay-matched zones): the feed-forward dead time, the guard 1
     * climb floor and the guard 3 response time read ff_l_s, so they get 0.25 x the tangent, as the no-relay rule does for its L'. l_s keeps the raw tangent. */
    if (scale_tangent && (r->flags & AUTOTUNE_AZ_RF_TANGENT_L)) l_s *= AZ_RES_TANGENT_SCALE;
    if (w->dw_two_pt & (1u << k)) r->flags |= AUTOTUNE_AZ_RF_TWO_POINT;
    r->ff_k = r->k;
    if (kp_ > 0.0) {
        r->kprime = (float)kp_;
        r->tau_s = (float)(w->dw_k[k] / kp_);
        r->ff_tau_s = r->tau_s;
        double u = w->dz_uinf[k];
        if (!(u < 1.0)) u = 1.0;
        const double win = az_res_window_s(w, k);
        r->ff_l_s = (float)(l_s + win);
        r->pid_range_c = pid_range_from_model(r->k, r->tau_s, r->ff_l_s, (float)win, (float)u);
    } else {
        r->flags |= AUTOTUNE_AZ_RF_NO_KPRIME;
        r->pid_range_c = (float)AZ_RES_RANGE_FLOOR_C;
        r->ff_l_s = (float)(l_s + az_res_window_s(w, k));
    }
}

/* Applies the bounds to slot k's gains; out of bounds they are withheld and the zone is REFUSED, flagged BOUNDS. */
double az_res_bound_l_s(const az_result_t *r)
{
    /* A FULL result whose L is the cold-start tangent (TANGENT_L: the relay-matched FOPDT gave no positive L) carries the tube lag at ambient, not the dead time at the
     * test temperature (437 s cold against 10-30 s hot on the owner kiln): Ti is not held against it. Every other bound, and the bound against a relay-matched L, stay. */
    if (r->kind == AUTOTUNE_AZ_RES_FULL && (r->flags & AUTOTUNE_AZ_RF_TANGENT_L) != 0u) return (double)NAN;
    return (double)r->l_s;
}

/* The span the kp x span bound uses: a defaulted T_test keeps the span of origin/dev (T_test was 0.85 x the kiln max, now 0.70 or the low-kiln floor), so its Kp limit does not loosen; an explicit T_test
 * uses its own span, as on origin/dev. */
double az_res_bound_span_c(const az_ws_t *w)
{
    const double t_ref = w->t_test_defaulted ? fmax((double)w->t_test_c, 0.85 * (double)w->kiln_max_c) : (double)w->t_test_c;
    return t_ref - (double)w->t_amb_c;
}

static AZ_NOINLINE void az_res_bound(az_ws_t *w, uint8_t k)
{
    az_result_t *r = &w->rs[k];
    const double span = az_res_bound_span_c(w);
    if (az_res_gains_ok((double)r->kp, (double)r->ti_s, az_res_bound_l_s(r), span)) return;
    /* CKPT W: the one bound that is a gain range, not a safety limit (kp x span, the over-fire band), is clamped to the limit (when over it by at most 1.5 times) and the zone flagged
     * KP_CLAMPED (a FULL result only; the pages show that note alone for the zone) instead of withholding the whole result; a Ti or L bound failure, or a clamped gain that still fails, keeps the refusal below. */
    if (isfinite(r->kp) && r->kp > 0.0f && isfinite(span) && span > 0.0 && r->kind == AUTOTUNE_AZ_RES_FULL && (double)r->kp * span > AZ_RES_KP_SPAN_MAX && (double)r->kp * span <= AZ_RES_KP_CLAMP_RATIO * AZ_RES_KP_SPAN_MAX) {
        float kc = (float)(AZ_RES_KP_SPAN_MAX / span);
        while ((double)kc * span > AZ_RES_KP_SPAN_MAX) kc = nextafterf(kc, 0.0f); /* float rounding must not leave it over the limit */
        if (az_res_gains_ok((double)kc, (double)r->ti_s, az_res_bound_l_s(r), span)) {
            r->kp = kc;
            r->flags |= AUTOTUNE_AZ_RF_KP_CLAMPED;
            return;
        }
    }
    r->flags |= AUTOTUNE_AZ_RF_BOUNDS;
    r->kind = AUTOTUNE_AZ_RES_REFUSED;
    r->kp = r->ti_s = NAN;
}

/* The no-relay SIMC arithmetic on a scaled dead time l (floored at 90 s here): kp = tau / (K (tc + L')), Ti = max(8 L', 0.3 tau). Shared by the no-relay
 * result and the FULL result's shadow set (E3u first-kiln diagnostic). */
static AZ_NOINLINE void az_res_simc_calc(double tau, double k_dc, double l, double *kp, double *ti, double *l_out)
{
    if (l < AZ_RES_SIMC_L_FLOOR_S) l = AZ_RES_SIMC_L_FLOOR_S;
    const double tc = l > AZ_RES_SIMC_TAU_FRAC * tau ? l : AZ_RES_SIMC_TAU_FRAC * tau;
    *kp = tau / (k_dc * (tc + l));
    double t = AZ_RES_SIMC_TI_L * l;
    if (t < AZ_RES_SIMC_TI_TAU * tau) t = AZ_RES_SIMC_TI_TAU * tau;
    *ti = t;
    *l_out = l;
}

/* SIMC PI on the secant K (the S4 harness rule: kp = tau / (2 K L), Ti = min(tau, 8 L), L floored at 30 s) for slot k. */
static AZ_NOINLINE void az_res_simc(az_ws_t *w, uint8_t k, uint32_t kind_flags)
{
    az_result_t *r = &w->rs[k];
    r->flags |= kind_flags;
    /* L, best source first: the matched relay FOPDT (only when a relay fit exists), then the dwell/checkpoint fit (none of them measures a dead time), then
     * the cold-start tangent (flagged: it is read off the candle ramp, not a clean step, and runs long), then the 60 s default (flagged). */
    double l = AZ_RES_L_OVERRIDE_S(w, k);
    if (!(l > 0.0)) {
        l = az_res_tangent_l(w, k);
        if (l > 0.0) r->flags |= AUTOTUNE_AZ_RF_TANGENT_L;
        else l = AZ_RES_L_DEFAULT_S, r->flags |= AUTOTUNE_AZ_RF_L_DEFAULT;
    }
    az_res_model(w, k, l, true); /* ATRELAYL2: a dwell-only result scales a tangent L exactly as the FULL fallback does (ATTIME) */
    if (!(r->kprime > 0.0f)) { /* no k': tau unknown, no gains */
        r->kind = AUTOTUNE_AZ_RES_REFUSED;
        return;
    }
    /* No measured dead time (the 60 s default), or a tangent L under the floor (noise, not a dead time: the true L of every sim plant is 110-190 s): the
     * gains are withheld, the model fields (K, K', tau, loss, feed-forward) stay. */
    if ((r->flags & AUTOTUNE_AZ_RF_L_DEFAULT) || l < AZ_RES_L_FLOOR_S) {
        r->flags |= AUTOTUNE_AZ_RF_NO_L;
        r->kind = AUTOTUNE_AZ_RES_REFUSED;
        return;
    }
    /* SIMC PI: kp = tau / (K (tc + L)). The cold tangent L is only an upper bound on the true L (it runs ~5x long on the sim plants), and a rule that
     * trusts a short L over-fires (tc = L gave 2.2-3.8x the oracle Kp at the true L). So tc is the larger of L and a fraction of tau: at a long L the rule
     * is the classic tc = L (unchanged), at a short L it stays safe. E3u: the tangent L is scaled by 0.25 (AZ_RES_TANGENT_SCALE) before use, L' is floored at 90 s,
     * Ti = max(8 L', 0.3 tau). */
    if ((r->flags & AUTOTUNE_AZ_RF_TANGENT_L) && !(AZ_RES_L_OVERRIDE_S(w, k) > 0.0)) r->tan_l_s = (float)l, l *= AZ_RES_TANGENT_SCALE; /* E3u: after the NO_L test above, which reads the raw tangent */
    const double tau = (double)r->tau_s * AZ_RES_TAU_SCALE(w, k);
    double kp_n, ti_n, l_n;
    az_res_simc_calc(tau, w->dw_k[k], l, &kp_n, &ti_n, &l_n);
    r->l_use_s = (float)l_n;
    r->kp = (float)kp_n;
    r->ti_s = (float)ti_n;
    if (!((double)r->kp * w->dw_k[k] >= AZ_RES_LOOP_MIN)) { /* the start-up crawl: the PI cannot render the 1/6 duty quantum before the ramp lock trips guard 4 */
        r->flags |= AUTOTUNE_AZ_RF_REF_LOOP_WEAK;
        r->kind = AUTOTUNE_AZ_RES_REFUSED;
        r->kp = r->ti_s = NAN;
        return;
    }
    az_res_bound(w, k);
}

/* The FULL Kp from its candidates: Tyreus-Luyben on the matched ultimate point (always), SIMC on the matched FOPDT and the relay point (each used only when
 * > 0 and finite). One candidate: it; two: the lower; three: the middle. Capped at the relay point when there is one (gain margin 2.2 on the measured loop).
 * Also returns the smallest and largest candidate (the LOW_CONFIDENCE test). */
static AZ_NOINLINE double az_res_kp_pick(double kp_tl, double kp_s, double kp_d, double *cmin, double *cmax)
{
    double cand[3] = { kp_tl, 0.0, 0.0 };
    double kp_cap = 1e30;
    unsigned nc = 1;
    *cmin = *cmax = kp_tl;
    if (isfinite(kp_s) && kp_s > 0.0) {
        cand[nc++] = kp_s;
        if (kp_s < *cmin) *cmin = kp_s;
        if (kp_s > *cmax) *cmax = kp_s;
    }
    if (isfinite(kp_d) && kp_d > 0.0) {
        cand[nc++] = kp_d;
        kp_cap = kp_d;
        if (kp_d < *cmin) *cmin = kp_d;
        if (kp_d > *cmax) *cmax = kp_d;
    }
    for (unsigned i = 1; i < nc; i++) {  /* sort the (at most three) candidates */
        const double v = cand[i];
        unsigned j = i;
        while (j > 0 && cand[j - 1] > v) { cand[j] = cand[j - 1]; j--; }
        cand[j] = v;
    }
    double kp_g = cand[nc / 2 - (nc == 2 ? 1u : 0u)];  /* 1: the TL; 2: the lower; 3: the middle */
    if (kp_g > kp_cap) kp_g = kp_cap;
    return kp_g;
}

/* G1QUICK-adjacent rule C (ATSWING2 study section 9): a zone whose dead time is the cold-start tangent (src 1) while at least one other zone's relay-measured dead time (src 0) is under a third of it
 * takes the median of the OTHER zones' relay dead times (mean of the two middle ones for an even count), floored at AZ_RES_L_FLOOR_S. Returns 0 when the rule does not apply (a one-zone run, a relay or default L, no other zone
 * under a third). The tangent carries the tube lag at ambient (581-590 s against 27-30 s true on the runs that showed it); the other zones' relay L is the dead time at the test temperature. */
static double az_res_borrow_l(const double *l_s, const uint8_t *src, uint8_t nz, uint8_t k)
{
    if (nz < 2u || src[k] != 1u || !(l_s[k] > 0.0)) return 0.0;
    double v[AAZ_MAX_ZONES];
    unsigned n = 0;
    bool third = false;
    for (uint8_t j = 0; j < nz; j++) {
        if (j == k || src[j] != 0u || !(l_s[j] > 0.0)) continue;
        v[n++] = l_s[j];
        if (l_s[j] < l_s[k] / 3.0) third = true;
    }
    if (!third || n == 0u) return 0.0;
    for (unsigned i = 1; i < n; i++) {
        const double x = v[i];
        unsigned j = i;
        while (j > 0 && v[j - 1] > x) { v[j] = v[j - 1]; j--; }
        v[j] = x;
    }
    const double med = (n & 1u) ? v[n / 2u] : 0.5 * (v[n / 2u - 1u] + v[n / 2u]);
    return med < AZ_RES_L_FLOOR_S ? AZ_RES_L_FLOOR_S : med; /* the source zones' relay dead time is often 0.1 to 16 s against about 30 s true: never store a borrowed L under the SIMC floor */
}

/* The relay result: TL gains per zone from the matched common ultimate point, L per zone from its own phase point. */
static AZ_NOINLINE void az_res_full(az_ws_t *w, bool secant)
{
    double wmin = 1e30, wmax = 0.0;
    for (uint8_t k = 0; k < w->nz; k++) {
        if (w->dw_w[k] < wmin) wmin = w->dw_w[k];
        if (w->dw_w[k] > wmax) wmax = w->dw_w[k];
    }
    double l_pre[AAZ_MAX_ZONES] = {0}, tan_pre[AAZ_MAX_ZONES] = {0};
    uint8_t src_pre[AAZ_MAX_ZONES] = {0};
    for (uint8_t k = 0; k < w->nz; k++) { /* pass 1 (no flags): each zone's relay L, else the tangent, else the default, for the borrow rule */
        double kinc = w->dw_k[k];
        if (!secant && (w->dw_two_pt & (1u << k))) {
            const double du = aaz_loss_du_dt(&w->loss[k], (double)w->t_test_c);
            if (isfinite(du) && du > 0.0) kinc = 1.0 / du;
        }
        aaz_fopdt_t f0;
        double l0 = 0.0;
        if (w->rs_rf.ku_i[k] > 0.0 && aaz_fopdt_at_w(kinc, 1.0 / w->rs_rf.ku_i[k], w->rs_rf.phase_i_rad[k], w->rs_rf.w_rad_s, &f0)) l0 = f0.l_s;
        if (l0 > 0.0) { l_pre[k] = l0; src_pre[k] = 0u; }
        else {
            tan_pre[k] = az_res_tangent_l(w, k);
            if (tan_pre[k] > 0.0) { l_pre[k] = tan_pre[k]; src_pre[k] = 1u; }
            else { l_pre[k] = AZ_RES_L_DEFAULT_S; src_pre[k] = 2u; }
        }
    }
    for (uint8_t k = 0; k < w->nz; k++) {
        az_result_t *r = &w->rs[k];
        r->kind = AUTOTUNE_AZ_RES_FULL;
        if (secant) r->flags |= AUTOTUNE_AZ_RF_SECANT_K;
        double kinc = w->dw_k[k];
        if (!secant && (w->dw_two_pt & (1u << k))) {
            const double du = aaz_loss_du_dt(&w->loss[k], (double)w->t_test_c);
            if (isfinite(du) && du > 0.0) kinc = 1.0 / du;
            else r->flags |= AUTOTUNE_AZ_RF_SECANT_K;
        } else if (!secant) {
            r->flags |= AUTOTUNE_AZ_RF_SECANT_K;
        }
        aaz_fopdt_t f;
        double l = 0.0;
        if (w->rs_rf.ku_i[k] > 0.0 && aaz_fopdt_at_w(kinc, 1.0 / w->rs_rf.ku_i[k], w->rs_rf.phase_i_rad[k], w->rs_rf.w_rad_s, &f)) l = f.l_s;
        if (!(l > 0.0)) {
            const double lb = az_res_borrow_l(l_pre, src_pre, w->nz, k);
            if (lb > 0.0) l = lb, r->flags |= AUTOTUNE_AZ_RF_L_BORROWED; /* rule C: the other zones' relay L, not the cold tangent (no TANGENT_L: no 0.25 scaling, the Ti >= L bound applies) */
            else {
                l = tan_pre[k];
                if (l > 0.0) r->flags |= AUTOTUNE_AZ_RF_TANGENT_L;
                else l = AZ_RES_L_DEFAULT_S, r->flags |= AUTOTUNE_AZ_RF_L_DEFAULT;
            }
        }
        az_res_model(w, k, l, true);
        r->ku = (float)w->rs_ku;
        r->tu_s = (float)w->rs_tu;
        {   /* E3u first-kiln diagnostic: the raw cold tangent, its ratio to the relay-matched L, and the no-relay SIMC set the same run would have given (shadow only, never used) */
            const double tg = az_res_tangent_l(w, k);
            if (tg > 0.0) {
                r->tan_l_s = (float)tg;
                if (l > 0.0) r->tan_ratio = (float)(tg / l);
                if (tg >= AZ_RES_L_FLOOR_S && r->tau_s > 0.0f) {
                    double kp_n, ti_n, l_n;
                    az_res_simc_calc((double)r->tau_s, w->dw_k[k], tg * AZ_RES_TANGENT_SCALE, &kp_n, &ti_n, &l_n);
                    r->shadow_kp = (float)kp_n;
                    r->shadow_ti_s = (float)ti_n;
                }
            }
        }
        const double kp_tl = w->dw_w[k] * w->rs_ku / 2.2;
        double ti_g = 2.2 * w->rs_tu;
        /* Ti floor: the measured relay period itself. A load-capped relay (300 s windows, cap 2) fits a Tu 0.6x off, whose 2.2 Tu is 0.39x the oracle's Ti. */
        if (w->rs_rf.tu_s > ti_g && isfinite(w->rs_rf.tu_s)) ti_g = w->rs_rf.tu_s;
        /* E3u: the Tyreus-Luyben set extrapolates the FOPDT matched at the relay frequency to the ultimate point, which runs aggressive when the relay sits
         * well below it (3-zone presets: Ku +36 %, Tu -18 %). Two other Kp candidates are computed, SIMC on the same matched FOPDT (K, tau, L; L floored at
         * 30 s; scaled by w_i like TL) and the relay point itself (Ku = 1 / |G_c| with the boxcar correction). Kp is the MIDDLE of the available candidates
         * (the lower of two) and at most the relay point's, Ti is the Tyreus-Luyben 2.2 Tu of the matched point (floored at the measured relay period). E3t measured the old rule (lowest Kp, longest Ti) at Kp 0.56-0.6 and
         * Ti 1.3-1.4x the oracle: guard 4 trips on the small kilns, guard 1 slow approaches; the middle Kp with the TL Ti was the closest of three
         * constructions to the scalar Kp x1.5 / Ti x0.5 result (docs/AUTOTUNE_ALL_ZONES.md, E3u as built). */
        double kp_s = 0.0, kp_d = 0.0, kp_cmin, kp_cmax;
        if (w->rs_fc.ok && w->rs_fc.k > 0.0 && w->rs_fc.tau_s > 0.0) {
            const double le = w->rs_fc.l_s < AZ_RES_L_FLOOR_S ? AZ_RES_L_FLOOR_S : w->rs_fc.l_s;
            kp_s = w->dw_w[k] * w->rs_fc.tau_s / (2.0 * w->rs_fc.k * le);
        }
        if (w->rs_rf.gain_c > 0.0 && w->rs_rf.tu_s > 0.0) kp_d = w->dw_w[k] / w->rs_rf.gain_c / 2.2;
        double kp_g = az_res_kp_pick(kp_tl, kp_s, kp_d, &kp_cmin, &kp_cmax);
        if (kp_g < kp_tl) r->flags |= AUTOTUNE_AZ_RF_CONSERVATIVE;
        /* LOW_CONFIDENCE: accepted, but the candidate sets disagree by more than 2x, or the zones' heater weights differ by more than 1.3x (the relay on the
         * MEAN of unequal zones measures a mode away from each zone's own). */
        if (kp_cmin > 0.0 && kp_cmax > 2.0 * kp_cmin) r->flags |= AUTOTUNE_AZ_RF_LOW_CONF;
        if (wmax > 1.3 * wmin) r->flags |= AUTOTUNE_AZ_RF_LOW_CONF;
        if (w->flags & AUTOTUNE_AZ_FLAG_NOT_SOAKED) r->flags |= AUTOTUNE_AZ_RF_LOW_CONF; /* E3s: a relay measured on a dwell that did not soak: accepted, shown as a note */
        r->kp = (float)kp_g;
        r->ti_s = (float)ti_g;
        az_res_bound(w, k);
    }
}

/* ATBOUND, rule FB (relay fall-back). In plain words: the relay measured the loop, but at least one zone's relay gains are outside the safe range (the
 * over-fire bounds) and so that zone is REFUSED. When the hold (dwell) soaked, the hold alone still gives a gentler set for every zone (the no-relay SIMC set).
 * Then ALL zones are rebuilt together from the hold alone: kind SKIPPED, each zone flagged RELAY_FALLBACK, and the run flagged RELAY_SKIPPED so the result is
 * SAVEABLE ON REQUEST (the owner presses Save; never automatic). Zones are never mixed (no relay-tuned zone beside hold-only zones): Accept is all or nothing
 * and the relay is one measurement for the whole kiln. When the hold did not soak, the relay alone stood behind the result and nothing changes (refused).
 * When the hold-only set refuses any zone itself (no dead time, loop too weak, out of bounds), the original relay result is kept untouched. Only called after a
 * valid relay fit (az_res_full). The relay's own Ku and Tu stay in the result (information).
 * An older build or a cached page shows the generic relay-skipped note for a fall-back result. rl_fast may carry NO_RELAY_FIT and RELAY_WINDOW (extra) into
 * the rebuilt zones, which keeps the run blocked as before. */
static AZ_NOINLINE void az_res_fallback(az_ws_t *w, uint32_t extra)
{
    if (w->flags & AUTOTUNE_AZ_FLAG_NOT_SOAKED) return;
    bool any_bounds = false;
    for (uint8_t k = 0; k < w->nz; k++)
        if (w->rs[k].kind == AUTOTUNE_AZ_RES_REFUSED && (w->rs[k].flags & AUTOTUNE_AZ_RF_BOUNDS)) any_bounds = true;
    if (!any_bounds) return;
    az_result_t *const keep = w->rs_keep; /* PSRAM workspace: no stack cost for the copy */
    memcpy(keep, w->rs, sizeof(w->rs));
    bool ok = true;
    for (uint8_t k = 0; k < w->nz; k++) {
        const float lm = keep[k].l_meas_s;
        az_res_clear(&w->rs[k], w->zi[k]);
        w->rs[k].l_meas_s = lm;
        w->rs[k].kind = AUTOTUNE_AZ_RES_SKIPPED;
        az_res_simc(w, k, extra | AUTOTUNE_AZ_RF_RELAY_FALLBACK);
        if (w->rs[k].kind != AUTOTUNE_AZ_RES_SKIPPED) ok = false;
        w->rs[k].ku = (float)w->rs_ku;
        w->rs[k].tu_s = (float)w->rs_tu;
    }
    if (!ok) {
        memcpy(w->rs, keep, sizeof(w->rs));
        return;
    }
    w->flags |= AUTOTUNE_AZ_FLAG_RELAY_SKIPPED; /* no relay result is used for the gains (RELAY_DONE stays set): saveable on request */
}

/* ATHEADROOM P2: the result per zone. A zone whose dwell was stationary but whose fitted hold duty did not converge (w->dz_unconv) took the midpoint of its
 * last-window mean and its fit as its hold duty; at the end of this function (inline: no extra call frame on the engine task) its result, when it carries
 * gains, gets the informational per-zone flag UNCONVERGED (not in AZ_PERSIST_REFUSED_RF_MASK), and a FULL one also LOW_CONF (that zone only). A refused or
 * empty zone is never flagged. Storage: see docs/AUTOTUNE_ALL_ZONES.md "Per-zone acceptance as built" (a dwell-only or fall-back result is on request through
 * RELAY_SKIPPED; a relay fit failure with an unconverged zone stays refused). */
static AZ_NOINLINE void az_result_build_core(az_ws_t *w, bool ok_result)
{
    AZ_OUTSIDE_LOCK("result");
    for (uint8_t k = 0; k < AAZ_MAX_ZONES; k++) {
        az_res_clear(&w->rs[k], k < w->nz ? w->zi[k] : k);
        if (k < w->nz && w->l_meas[k] > 0.0f) w->rs[k].l_meas_s = w->l_meas[k]; /* E3z: every kind carries it (refused / no-model too) */
    }
    const bool op_stop = !ok_result && w->abort_op && !w->late_fault;
    /* A fault source that asserted while the stop was refused is a fault whatever the exit verdict (an ok run that reached its end, or an operator Stop). */
    const uint32_t ref = az_res_refusal(w->flags, ok_result && !w->late_fault, op_stop);
    if (ref) {
        for (uint8_t k = 0; k < w->nz; k++) {
            w->rs[k].kind = AUTOTUNE_AZ_RES_REFUSED;
            w->rs[k].flags = ref;
        }
        return;
    }
    if (!w->dwell_valid || !(w->flags & AUTOTUNE_AZ_FLAG_DWELL_DONE)) { /* e.g. a checkpoint stop: no dwell result to build on */
        for (uint8_t k = 0; k < w->nz; k++) w->rs[k].flags = AUTOTUNE_AZ_RF_NO_DWELL;
        return;
    }
    bool secant = false;
    const bool discard = op_stop || (w->flags & AUTOTUNE_AZ_FLAG_RELAY_LIMIT) != 0u; /* the relay did not finish its job: its data is not used */
    const bool relay_done = !discard && (w->flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u && (w->flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) == 0u;
    uint32_t extra = op_stop ? AUTOTUNE_AZ_RF_OP_STOP : 0u;
    if (w->flags & AUTOTUNE_AZ_FLAG_RELAY_WINDOW) extra |= AUTOTUNE_AZ_RF_RELAY_WINDOW;
    if (w->rl_fast && !discard) extra |= AUTOTUNE_AZ_RF_NO_RELAY_FIT;
    if (w->flags & AUTOTUNE_AZ_FLAG_RELAY_LIMIT) extra |= AUTOTUNE_AZ_RF_RELAY_LIMIT;
    if (discard) memset(&w->rs_fc, 0, sizeof(w->rs_fc));
    if (relay_done) {
        if (az_res_relay_fit(w, &secant)) {
            az_res_full(w, secant);
            az_res_fallback(w, extra);
            goto flag_unconverged;
        }
        extra |= AUTOTUNE_AZ_RF_NO_RELAY_FIT;
        if ((w->flags & AUTOTUNE_AZ_FLAG_NOT_SOAKED) || w->dz_unconv != 0u) { /* P2: an unconverged zone is as unsound as a not-soaked dwell when the relay fit failed: refused as before; E3s: RELAY_DONE is not a measurement when its fit failed: an unsoaked dwell has nothing to stand on */
            for (uint8_t k = 0; k < w->nz; k++) {
                w->rs[k].kind = AUTOTUNE_AZ_RES_REFUSED;
                w->rs[k].flags = AUTOTUNE_AZ_RF_REF_UNSOAKED | extra;
            }
            return;
        }
    }
    const bool quick = discard || relay_done || (w->flags & (AUTOTUNE_AZ_FLAG_RELAY_BLOCKED | AUTOTUNE_AZ_FLAG_RELAY_SHORT | AUTOTUNE_AZ_FLAG_RELAY_TIME)) != 0u || w->cap_fin || w->rl_fast;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->rs[k].kind = quick ? AUTOTUNE_AZ_RES_QUICK : AUTOTUNE_AZ_RES_SKIPPED;
        az_res_simc(w, k, extra);
    }
flag_unconverged:
    for (uint8_t k = 0; k < w->nz; k++) {
        if (!(w->dz_unconv & (1u << k))) continue;
        const uint8_t kd = w->rs[k].kind;
        if (kd != AUTOTUNE_AZ_RES_FULL && kd != AUTOTUNE_AZ_RES_QUICK && kd != AUTOTUNE_AZ_RES_SKIPPED) continue;
        w->rs[k].flags |= AUTOTUNE_AZ_RF_UNCONVERGED;
        if (kd == AUTOTUNE_AZ_RES_FULL) w->rs[k].flags |= AUTOTUNE_AZ_RF_LOW_CONF;
    }
}

/* TCNOISE (c): the informational flag goes on every zone result of every path (refused, no dwell, aborted, built), once, here. Flag only: nothing else about the result changes. */
void az_result_build(az_ws_t *w, bool ok_result)
{
    az_result_build_core(w, ok_result);
    /* ATLOWLVL: a result measured below AZ_LOW_LEVEL_C holds its gain only at that level where a zone has no two-point loss curve (the middle zone's checkpoint hold is never settled enough to give one): the run is flagged, saveable on request. */
    if (ok_result && w->nz >= 2u && (w->flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) && w->t_test_c < AZ_LOW_LEVEL_C) { /* M2: a one-zone kiln has no neighbour that warms a zone, so the cause does not exist there */
        for (uint8_t k = 0; k < w->nz; k++) {
            const uint8_t kd = w->rs[k].kind;
            if ((kd == AUTOTUNE_AZ_RES_FULL || kd == AUTOTUNE_AZ_RES_QUICK || kd == AUTOTUNE_AZ_RES_SKIPPED) && !(w->rs[k].flags & AUTOTUNE_AZ_RF_TWO_POINT)) w->flags |= AUTOTUNE_AZ_FLAG_LOW_LEVEL;
        }
    }
    for (uint8_t k = 0; k < w->nz; k++) {
        if (w->tcn_mask & (1u << w->zi[k])) w->rs[k].flags |= AUTOTUNE_AZ_RF_TC_DISTURBED;
    }
}
