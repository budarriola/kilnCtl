#include "ridethru_window.h"
#include "heater_output.h"
#include "thermal_guard.h"
#include <math.h>
#include <string.h>

float ridethru_win_length_s(void)
{
    return GUARD3_CT_WAIT_S + GUARD3_CT_SUSTAIN_S + RIDETHRU_WIN_MARGIN_S;
}

void ridethru_win_band(unsigned window_ms, unsigned min_on_ms, unsigned min_off_ms, float *d_min, float *d_max)
{
    const float win = (float)window_ms;
    const unsigned on = min_on_ms < HEATER_MIN_ON_MS_FLOOR ? HEATER_MIN_ON_MS_FLOOR : min_on_ms; /* heater_output_duty raises it to the floor */
    if (!(win > 0.0f)) { *d_min = 1.0f; *d_max = 0.0f; return; }
    *d_min = (float)on / win;
    float hi = 1.0f - (float)min_off_ms / win - 0.01f;
    *d_max = hi < RIDETHRU_WIN_D_MAX ? hi : RIDETHRU_WIN_D_MAX;
}

float ridethru_win_interval_band_s(float d, float d_min, float d_max)
{
    if (!isfinite(d) || !(d_max > d_min) || d < d_min || d >= d_max || d >= 1.0f) return 0.0f;
    float n = 4.0f * d * ridethru_win_length_s() / (1.0f - d);
    if (n < RIDETHRU_WIN_N_MIN_S) n = RIDETHRU_WIN_N_MIN_S;
    if (n > RIDETHRU_WIN_N_MAX_S) n = RIDETHRU_WIN_N_MAX_S;
    return n;
}

float ridethru_win_interval_s(float d)
{
    float lo, hi;
    ridethru_win_band(HEATER_DEFAULT_WINDOW_MS, HEATER_DEFAULT_MIN_ON_MS, HEATER_DEFAULT_MIN_OFF_MS, &lo, &hi);
    return ridethru_win_interval_band_s(d, lo, hi);
}

/* One tick of the shadow: what plain rendering of the copied duty does with this PWM window. The first tick adopts the real heater's phase. */
static bool win_shadow_on(ridethru_win_t *w, const ridethru_win_in_t *in, float dt)
{
    heater_output_cfg_t cfg = {
        .window_ms = in->window_ms ? in->window_ms : HEATER_DEFAULT_WINDOW_MS,
        .min_on_ms = in->min_on_ms ? in->min_on_ms : HEATER_DEFAULT_MIN_ON_MS,
        .min_off_ms = in->min_off_ms ? in->min_off_ms : (in->window_ms ? 0u : HEATER_DEFAULT_MIN_OFF_MS),
    };
    if (!w->shadow_init) {
        w->shadow_init = true;
        if (in->heater) { w->shadow = *in->heater; return w->shadow.relay_on; }
        heater_output_reset(&w->shadow);
    }
    return heater_output_duty(&w->shadow, &cfg, in->d, (uint32_t)(dt * 1000.0f + 0.5f));
}

void ridethru_win_reset(ridethru_win_t *w)
{
    memset(w, 0, sizeof(*w));
}

float ridethru_win_render_duty(const ridethru_win_t *w, float d)
{
    if (!(w->owed_s > 0.0f) || !(w->pay_duty > 0.0f)) return d;
    float r = d + w->pay_duty;
    return r > 1.0f ? 1.0f : r;
}

/* Close the open window: spacing N is counted from its start, so the next one can never open before N. What the window removed joins the debt. */
static void win_close(ridethru_win_t *w)
{
    const float rest = w->interval_s > w->open_s ? w->interval_s - w->open_s : 1.0f;
    w->left_s = 0.0f;
    w->due_s = rest;
    w->stale_s = 0.0f;
    w->below_n = 0;
    w->owed_s += w->removed_s;
    w->removed_total_s += w->removed_s;
    w->removed_s = 0.0f;
}

/* Repay at once: the rendered duty rises by as much as the headroom allows, but by no more than the debt needs in one PWM window (the heater fixes a
 * window's on-time when the window starts, so a larger raise would overpay). A raise that would still render under the minimum on-time waits until the
 * debt itself is a whole minimum pulse. */
static void win_set_pay(ridethru_win_t *w, const ridethru_win_in_t *in)
{
    if (!(w->owed_s > 0.0f)) { w->owed_s = 0.0f; w->pay_duty = 0.0f; return; }
    const unsigned win_ms = in->window_ms ? in->window_ms : HEATER_DEFAULT_WINDOW_MS;
    const unsigned on_ms = in->min_on_ms ? in->min_on_ms : HEATER_DEFAULT_MIN_ON_MS;
    const float win_s = (float)win_ms / 1000.0f;
    const float floor_s = (float)(on_ms < HEATER_MIN_ON_MS_FLOOR ? HEATER_MIN_ON_MS_FLOOR : on_ms) / 1000.0f;
    const float d = (isfinite(in->d) && in->d > 0.0f) ? (in->d > 1.0f ? 1.0f : in->d) : 0.0f;
    const float base = (d * win_s < floor_s) ? 0.0f : d; /* what plain rendering delivers: a duty under the minimum pulse renders off */
    float r = base + w->owed_s / win_s;
    if (r > 1.0f) r = 1.0f;
    if (r * win_s < floor_s) r = (w->owed_s >= floor_s) ? floor_s / win_s : base; /* would still render off: wait, or ask for one whole minimum pulse */
    float pay = r - d;
    if (pay < 0.0f) pay = 0.0f;
    w->pay_duty = pay;
}

bool ridethru_win_step(ridethru_win_t *w, const ridethru_win_in_t *in)
{
    const float dt = (isfinite(in->dt_s) && in->dt_s > 0.0f) ? in->dt_s : 0.0f;
    if (in->tripped || (!in->running && !in->paused)) { /* a trip or the run's end: no window, nothing is repaid after it */
        ridethru_win_reset(w);
        return false;
    }
    if (!in->running) { /* a pause: the window ends without a verdict, the debt is kept and does not run */
        if (w->left_s > 0.0f) win_close(w);
        w->pay_duty = 0.0f;
        w->shadow_init = false; /* the heater restarts its phase on resume */
        return false;
    }
    const bool shadow_on = win_shadow_on(w, in, dt);
    if (w->left_s > 0.0f) { /* an open window runs to its verdict whatever the duty does */
        w->pay_duty = 0.0f;
        bool fresh = false;
        if (in->ct_ok) {
            w->stale_s = 0.0f;
            fresh = true;
        } else if (in->ct_stale) { /* mirror guard3_ct_step: a stale tick neither counts nor resets (so it does not use up the window either); only a long outage ends it */
            w->stale_s += dt;
            w->below_n = 0; /* a stale tick is no sample */
            if (w->stale_s > GUARD3_CT_STALE_RESET_S) { win_close(w); return false; }
        } else { /* the evidence is gone altogether (no per-zone CT any more) */
            win_close(w);
            return false;
        }
        w->open_s += dt;
        if (fresh) w->left_s -= dt;
        /* early end: a welded relay never reads below the threshold, so END_SAMPLES consecutive fresh below-threshold samples prove the relay opened,
         * whatever the elapsed time (guard3_ct_step is unchanged: it just never arms and keeps its own wait/sustain for a weld) */
        if (in->ct_ok && in->ct_below) w->below_n++; else w->below_n = 0;
        if (w->below_n >= RIDETHRU_WIN_END_SAMPLES || w->left_s <= 0.0f) {
            win_close(w);
            win_set_pay(w, in);
            return false;
        }
        if (in->nat_on && !in->skip_account) w->removed_s += dt; /* a held tick: the on-time the hold took away */
        return true;
    }
    /* repayment: raise the rendered duty until the debt is back (kept outside the band: the render is capped at 1.0 anyway) */
    if (w->owed_s > 0.0f && !in->skip_account) {
        const float extra = (in->nat_on ? 1.0f : 0.0f) - (shadow_on ? 1.0f : 0.0f); /* what the heater delivered above what plain rendering of the copied duty delivers this tick */
        w->owed_s -= extra * dt;
        if (w->owed_s > w->removed_total_s) w->owed_s = w->removed_total_s;
    }
    w->due_s -= dt;
    win_set_pay(w, in);
    const float n = ridethru_win_interval_band_s(in->d, in->d_min, in->d_max); /* the band only decides whether a new window may OPEN */
    if (n > 0.0f && w->due_s <= 0.0f && in->ct_ok && !in->nat_on) { /* a natural off: the minimum on-time is already met */
        w->left_s = ridethru_win_length_s();
        w->open_s = 0.0f;
        w->interval_s = n;
        w->removed_s = 0.0f;
        w->stale_s = 0.0f;
        w->below_n = 0;
        w->pay_duty = 0.0f; /* the debt stays owed; repayment resumes after the window */
        return true;
    }
    return false;
}
