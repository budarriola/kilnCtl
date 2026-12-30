#include "ct_guided_cal_engine.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define CGC_SQRT2 1.41421356f

/* Every failure/cancel exit passes through force_off (idempotent) before the terminal state is set. */
static void finish(cgc_t *e, cgc_state_t terminal, const char *why)
{
    e->hooks.force_off(e->hooks.ctx);
    e->relays_on = false;
    snprintf(e->reason, sizeof(e->reason), "%s", why ? why : "");
    e->state = terminal;
}

void cgc_init(cgc_t *e, const cgc_hooks_t *hooks)
{
    memset(e, 0, sizeof(*e));
    e->hooks = *hooks;
    e->state = CGC_IDLE;
    e->dominant_ch = 0xFFu;
}

const char *cgc_state_name(cgc_state_t s)
{
    static const char *const n[] = {"idle", "sampling_off", "energized", "sampling_on", "await_amps", "confirm", "settling",
                                    "committing", "done", "failed", "cancelled"};
    return (unsigned)s < sizeof(n) / sizeof(n[0]) ? n[s] : "?";
}

bool cgc_is_active(const cgc_t *e)
{
    return e->state != CGC_IDLE && e->state != CGC_DONE && e->state != CGC_FAILED && e->state != CGC_CANCELLED;
}

static void begin_window(cgc_t *e, cgc_state_t s)
{
    e->state = s;
    e->t_state_ms = e->hooks.now_ms(e->hooks.ctx);
    e->n_samples = 0;
    memset(e->acc_mv, 0, sizeof(e->acc_mv));
}

const char *cgc_start(cgc_t *e, uint8_t ch, uint8_t relay_mask)
{
    if (cgc_is_active(e)) {
        return "calibration already running";
    }
    if (ch >= CGC_CHANNELS) {
        return "bad channel";
    }
    if (relay_mask == 0u || (relay_mask & 0xF0u) != 0u) {
        return "no relay for this CT";
    }
    const char *g = e->hooks.gate_refusal ? e->hooks.gate_refusal(e->hooks.ctx) : NULL;
    if (g) {
        return g;
    }
    cgc_hooks_t h = e->hooks;
    cgc_init(e, &h);
    e->ch = ch;
    e->relay_mask = relay_mask;
    begin_window(e, CGC_SAMPLING_OFF);
    return NULL;
}

static void compute_result(cgc_t *e);

const char *cgc_submit_amps(cgc_t *e, float i_ref_a)
{
    if (e->state != CGC_SAMPLING_OFF && e->state != CGC_ENERGIZED && e->state != CGC_SAMPLING_ON &&
        e->state != CGC_AWAIT_AMPS && e->state != CGC_CONFIRM) {
        return "not waiting for amps";
    }
    if (!isfinite(i_ref_a) || i_ref_a < CGC_I_REF_MIN_A || i_ref_a > CGC_I_REF_MAX_A) {
        return "amps out of range";
    }
    e->i_ref_a = i_ref_a;
    e->amps_submitted = true;
    if (e->state == CGC_CONFIRM) {
        /* operator corrected the reading: recompute, restart the confirm timer, require a fresh confirm */
        e->confirm_requested = false;
        compute_result(e);
    }
    return NULL;
}

const char *cgc_confirm(cgc_t *e)
{
    if (e->state != CGC_CONFIRM) {
        return "not waiting for confirmation";
    }
    e->confirm_requested = true;
    return NULL;
}

void cgc_cancel(cgc_t *e)
{
    e->cancel_requested = true;
}

const char *cgc_compute(float off_mv, float on_mv, float i_ref_a, float *a_fs, float *zero_mv)
{
    if (!isfinite(off_mv) || !isfinite(on_mv) || !isfinite(i_ref_a) || i_ref_a < CGC_I_REF_MIN_A ||
        i_ref_a > CGC_I_REF_MAX_A) {
        return "bad input";
    }
    float delta_mv = on_mv - off_mv;
    if (delta_mv < CGC_MIN_DELTA_MV) {
        return "on voltage barely differs from off voltage (no current seen by this CT)";
    }
    /* mV are peak-hold (sqrt2 x RMS); A_fs is per 1 V RMS (Pico: amps = v / (gain*sqrt2*k_ct), k_ct = 1/A_fs) */
    float a = CGC_SQRT2 * i_ref_a / (delta_mv / 1000.0f);
    if (!isfinite(a) || a < CGC_A_FS_MIN || a > CGC_A_FS_MAX) {
        return "computed gain is outside the plausible range";
    }
    if (off_mv < CGC_ZERO_MV_MIN || off_mv > CGC_ZERO_MV_MAX) {
        return "off voltage is outside the plausible zero range";
    }
    if (a_fs) {
        *a_fs = a;
    }
    if (zero_mv) {
        *zero_mv = off_mv;
    }
    return NULL;
}

static bool window_done(const cgc_t *e, uint32_t now, uint32_t span_ms)
{
    return (uint32_t)(now - e->t_state_ms) >= span_ms && e->n_samples >= CGC_MIN_SAMPLES;
}

static void accumulate(cgc_t *e)
{
    float mv[CGC_CHANNELS];
    e->hooks.sample_mv(e->hooks.ctx, mv);
    bool all_ok = true;
    for (unsigned c = 0; c < CGC_CHANNELS; c++) {
        if (isfinite(mv[c])) {
            e->live_mv[c] = mv[c];
        } else {
            all_ok = false;
        }
    }
    if (!all_ok) {
        return; /* a sample with any invalid channel is dropped whole */
    }
    for (unsigned c = 0; c < CGC_CHANNELS; c++) {
        e->acc_mv[c] += (double)mv[c];
    }
    e->n_samples++;
}

static void window_avg(const cgc_t *e, float out[CGC_CHANNELS])
{
    for (unsigned c = 0; c < CGC_CHANNELS; c++) {
        out[c] = e->n_samples ? (float)(e->acc_mv[c] / (double)e->n_samples) : NAN;
    }
}

/* End of the on window: de-energize IMMEDIATELY, before any maths or write. */
static void end_on_window(cgc_t *e)
{
    window_avg(e, e->on_mv);
    e->hooks.force_off(e->hooks.ctx);
    e->relays_on = false;
    if (e->amps_submitted) {
        compute_result(e);
    } else {
        begin_window(e, CGC_AWAIT_AMPS); /* relays off, waiting for the clamp-meter reading */
    }
}

/* Wrong-channel check + maths on the stored off/on averages and i_ref; relays are already off. */
static void compute_result(cgc_t *e)
{
    e->have_result = false;
    /* wrong-channel check. The CT being calibrated is by definition carrying i_ref, so any OTHER channel that also
     * rose appreciably means the relay is mapped to the wrong CT (or the cable runs past it). Judged in amps through
     * the other channel's committed A_fs when it has one (peak-hold mV: amps = dV/1000 * A_fs / sqrt2), as a
     * fraction of i_ref; with no committed cal the only honest comparison is the mV rise against this CT's own mV
     * rise. Flagged at >= CGC_WRONG_CH_RATIO of the reference either way, so a crosstalk-sized rise on the real CT
     * with the current on a neighbour is caught, not just a >2x one. */
    float own_rise = e->on_mv[e->ch] - e->off_mv[e->ch];
    uint8_t worst_ch = e->ch;
    float worst_score = 0.0f;
    for (unsigned c = 0; c < CGC_CHANNELS; c++) {
        if (c == e->ch) {
            continue;
        }
        float rise = e->on_mv[c] - e->off_mv[c];
        float a_c = 0.0f, z_c = 0.0f;
        float score;
        if (e->hooks.get_old && e->hooks.get_old(e->hooks.ctx, (uint8_t)c, &a_c, &z_c) && a_c > 0.0f) {
            score = (rise / 1000.0f * a_c / CGC_SQRT2) / e->i_ref_a;
        } else {
            score = own_rise > CGC_MIN_DELTA_MV * 0.25f ? rise / own_rise : (rise > CGC_MIN_DELTA_MV ? 1.0f : 0.0f);
        }
        if (score > worst_score) {
            worst_score = score;
            worst_ch = (uint8_t)c;
        }
    }
    e->dominant_ch = e->ch;
    if (worst_ch != e->ch && worst_score >= CGC_WRONG_CH_RATIO) {
        e->dominant_ch = worst_ch;
        char m[96];
        snprintf(m, sizeof(m), "current appears on CT %u, not CT %u: wrong CT assignment", (unsigned)e->dominant_ch,
                 (unsigned)e->ch);
        finish(e, CGC_FAILED, m);
        return;
    }
    const char *bad = cgc_compute(e->off_mv[e->ch], e->on_mv[e->ch], e->i_ref_a, &e->a_fs_new, &e->zero_mv_new);
    if (bad) {
        finish(e, CGC_FAILED, bad);
        return;
    }
    e->have_old = e->hooks.get_old && e->hooks.get_old(e->hooks.ctx, e->ch, &e->a_fs_old, &e->zero_mv_old) &&
                  e->a_fs_old > 0.0f;
    if (e->have_old) {
        float old_i = (e->on_mv[e->ch] - e->zero_mv_old) / 1000.0f * e->a_fs_old / CGC_SQRT2;
        e->old_err_pct = (old_i - e->i_ref_a) / e->i_ref_a * 100.0f;
        e->change_pct = (e->a_fs_new / e->a_fs_old - 1.0f) * 100.0f;
    }
    e->have_result = true;
    /* Relays are already off. Nothing is written until the operator has seen old vs new and accepted. */
    begin_window(e, CGC_CONFIRM);
}

bool cgc_tick(cgc_t *e)
{
    if (!cgc_is_active(e)) {
        return false;
    }
    uint32_t now = e->hooks.now_ms(e->hooks.ctx);
    if (e->cancel_requested) {
        finish(e, CGC_CANCELLED, "cancelled");
        return false;
    }
    /* Gates hold for every active state, including settling/committing (a trip there must stop the write). */
    const char *g = e->hooks.gate_refusal ? e->hooks.gate_refusal(e->hooks.ctx) : NULL;
    if (g) {
        finish(e, CGC_FAILED, g);
        return false;
    }
    if (e->relays_on && (uint32_t)(now - e->t_energized_ms) >= CGC_ON_MAX_MS) {
        finish(e, CGC_FAILED, "on-time limit reached, relays turned off");
        return false;
    }
    switch (e->state) {
    case CGC_SAMPLING_OFF:
        accumulate(e);
        if (window_done(e, now, CGC_OFF_SAMPLE_MS)) {
            window_avg(e, e->off_mv);
            if (!e->hooks.energize(e->hooks.ctx, e->relay_mask)) {
                finish(e, CGC_FAILED, "relay refused to energize");
                return false;
            }
            e->relays_on = true;
            e->t_energized_ms = now;
            e->state = CGC_ENERGIZED;
            e->t_state_ms = now;
        }
        break;
    case CGC_ENERGIZED:
        accumulate(e); /* keeps live_mv fresh; the window itself is discarded */
        /* automatic: hold until the Pico's peak-hold envelope has settled after energizing */
        if ((uint32_t)(now - e->t_energized_ms) >= CGC_ENERGIZED_SETTLE_MS) {
            begin_window(e, CGC_SAMPLING_ON);
        }
        break;
    case CGC_AWAIT_AMPS:
        if (e->amps_submitted) {
            compute_result(e);
        } else if ((uint32_t)(now - e->t_state_ms) >= CGC_CONFIRM_MAX_MS) {
            finish(e, CGC_CANCELLED, "no clamp meter reading entered in time; nothing was saved");
            return false;
        }
        break;
    case CGC_SAMPLING_ON:
        accumulate(e);
        if (window_done(e, now, CGC_ON_SAMPLE_MS)) {
            end_on_window(e);
        }
        break;
    case CGC_CONFIRM:
        if (e->confirm_requested) {
            e->confirm_requested = false;
            begin_window(e, CGC_SETTLING);
        } else if ((uint32_t)(now - e->t_state_ms) >= CGC_CONFIRM_MAX_MS) {
            finish(e, CGC_CANCELLED, "result was not confirmed in time; nothing was saved");
            return false;
        }
        break;
    case CGC_SETTLING:
        if ((uint32_t)(now - e->t_state_ms) >= CGC_SETTLE_MS && !e->relays_on) {
            e->state = CGC_COMMITTING;
            e->commit_tries = 0;
            e->t_commit_try_ms = now - CGC_COMMIT_RETRY_MS;
        }
        break;
    case CGC_COMMITTING: {
        if ((uint32_t)(now - e->t_commit_try_ms) < CGC_COMMIT_RETRY_MS) {
            break;
        }
        if (e->relays_on) { /* structurally unreachable; fail closed */
            finish(e, CGC_FAILED, "internal: commit while energized");
            return false;
        }
        e->t_commit_try_ms = now;
        e->commit_tries++;
        char why[96] = {0};
        if (e->hooks.commit(e->hooks.ctx, e->ch, e->a_fs_new, e->zero_mv_new, why, sizeof(why))) {
            e->reason[0] = '\0';
            e->state = CGC_DONE;
            return false;
        }
        if (e->commit_tries >= CGC_COMMIT_TRIES) {
            finish(e, CGC_FAILED, why[0] ? why : "write to safety processor failed");
            return false;
        }
        break;
    }
    default:
        break;
    }
    return cgc_is_active(e);
}
