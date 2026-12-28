#include "pid.h"

#include <math.h>
#include <string.h>

/* Limits on the integral (ki-blowup guard).  The hold/climb floor divides by ki (-ff_hold / ki); that division is guarded against ki == 0, but for a small positive ki the raw
 * integral itself becomes enormous (ff_hold 0.5, ki 1e-6 -> -500000), and pid_rescale_integral_for_new_ki() (integral *= old_ki / new_ki) can blow it up again on a later ki change.
 *
 * POSITIVE side (pid_integral_abs_bound): the bound is on the duty-space term ki * integral, the output range (|ki * integral| <= 1), not on the raw integral (TCGAP, 2026-12-27):
 * a raw bound of 1e5 cut the I term of a slow zone (ki 1.07e-6) to 0.107 where 0.354 was needed, and its duty sat at 0.77 instead of 1.00 for hours after a re-seed. A rescale
 * keeps ki * integral, so nothing compounds in duty space. PID_INTEGRAL_RAW_ABS_BACKSTOP only guards float range for a ki that is practically zero.
 *
 * NEGATIVE side (pid_integral_neg_bound): min(1 / ki, 1e5). So for ki up to 1e-5 the limit is the old raw 1e5; for ki ABOVE 1e-5 it is 1 / ki, tighter than the old limit (owner and
 * preset ki are 1.07e-6 to 5.5e-6, so they keep 1e5). The raw 1e5 is kept there because it is also the -hold floor, which a resume seeds at duty 0, and a floor of the full
 * -hold / ki took a slow zone hours to integrate away (measured: a 60 s pause at 1000 C ended a firing 6 cones short). */
#define PID_INTEGRAL_RAW_ABS_BACKSTOP 1.0e12f

static float pid_integral_abs_bound(float ki)
{
    if (!(ki > 0.0f)) {
        return 0.0f;
    }
    float bound = 1.0f / ki;
    return (bound > PID_INTEGRAL_RAW_ABS_BACKSTOP) ? PID_INTEGRAL_RAW_ABS_BACKSTOP : bound;
}

/* See the block above: min(1 / ki, 1e5). */
static float pid_integral_neg_bound(float ki)
{
    return fminf(pid_integral_abs_bound(ki), 1.0e5f);
}

void pid_reset(pid_state_t *state)
{
    memset(state, 0, sizeof(*state));
}

void pid_reseed_derivative(pid_state_t *state, float measurement)
{
    if (!state->initialized) {
        return; /* the first update seeds prev_measurement itself */
    }
    state->prev_measurement = measurement;
    state->d_filtered = 0.0f;
    state->close_rate_f = 0.0f; /* E3z-F3: paired with d_filtered (reset-one-side class) */
    state->prev_sp_valid = false;
    state->freeze_latched = false;
}

void pid_seed_bumpless(pid_state_t *state, const pid_cfg_t *cfg, float setpoint, float measurement,
                       float u_desired, float ff_u, float ff_hold)
{
    state->prev_measurement = measurement;
    state->d_filtered = 0.0f;
    state->close_rate_f = 0.0f; /* E3z-F3: paired with d_filtered */
    state->prev_sp_valid = false;
    state->freeze_latched = false;
    float p_term = cfg->kp * (cfg->b * setpoint - measurement);
    float integral_needed = (cfg->ki > 0.0f) ? (u_desired - p_term - ff_u) / cfg->ki : 0.0f;
    /* Same floor pid_update_terms() enforces every tick: the integral may
     * cancel at most what feedforward's HOLD component added
     * (ki*integral >= -ff_hold), never more, and never any of the climb
     * component -- see pid.h's top-of-file doc comment for the full
     * rationale (the 2026-08-31 hold-only-floor fix). ff_hold==ff_u (no
     * hold/climb split) reproduces the old -ff_u floor byte-for-byte;
     * ff_hold==ff_u==0.0f (no feedforward model) reduces this further to the
     * original >= 0 floor. */
    /* A negative hold (coupling correction larger than the zone's own hold)
     * must never become a POSITIVE floor: clamp the hold at 0. */
    float integral_floor = (cfg->ki > 0.0f) ? (-fmaxf(ff_hold, 0.0f) / cfg->ki) : 0.0f;
    if (integral_needed < integral_floor) {
        integral_needed = integral_floor;
    }
    /* ki-blowup guard (separate from the hold/climb change above) -- see
     * duty-space bound (pid_integral_abs_bound)'s doc comment at the top of this file: a
     * small (positive or negative-approaching) ki makes integral_needed a
     * huge RAW integral even for a modest u_desired/ff_hold. Bound the raw
     * magnitude directly: positive side by the duty-space bound, negative side
     * by the same bound but never beyond the old raw 1e5 (pid_integral_neg_bound). */
    const float integral_bound = pid_integral_abs_bound(cfg->ki);
    if (integral_needed < -pid_integral_neg_bound(cfg->ki)) {
        integral_needed = -pid_integral_neg_bound(cfg->ki);
    } else if (integral_needed > integral_bound) {
        integral_needed = integral_bound;
    }
    state->integral = integral_needed;
    state->initialized = true;
}

void pid_rescale_integral_for_new_ki(pid_state_t *state, float old_ki, float new_ki)
{
    if (!(old_ki > 0.0f) || !(new_ki > 0.0f) || old_ki == new_ki) {
        return; /* nothing sensible to rescale against/onto, or nothing changed */
    }
    double rescaled = state->integral * (double)old_ki / (double)new_ki;
    /* ki-blowup guard -- see duty-space bound (pid_integral_abs_bound)'s doc comment at the
     * top of this file. This function is the compounding path the guard's
     * doc comment names explicitly: a ki drop rescales an already-large raw
     * integral even larger, and a further ki drop compounds it again. Bound
     * the result the same way the other two call sites do. */
    const double rescale_bound = (double)pid_integral_abs_bound(new_ki);
    if (rescaled > rescale_bound) {
        rescaled = rescale_bound;
    } else if (rescaled < -(double)pid_integral_neg_bound(new_ki)) {
        rescaled = -(double)pid_integral_neg_bound(new_ki);
    }
    state->integral = (float)rescaled;
}

float pid_update(pid_state_t *state, const pid_cfg_t *cfg, float setpoint, float measurement,
                 float dt_s, float ff_u, float ff_hold)
{
    return pid_update_terms(state, cfg, setpoint, measurement, dt_s, ff_u, ff_hold, NULL);
}

float pid_update_terms(pid_state_t *state, const pid_cfg_t *cfg, float setpoint, float measurement,
                       float dt_s, float ff_u, float ff_hold, pid_terms_t *out_terms)
{
    return pid_update_terms_ex(state, cfg, setpoint, measurement, dt_s, ff_u, ff_hold, out_terms, false, 0.0f);
}

/* INTBAND: the most holding power (0..1) a zone without a heating model is believed to need at this temperature. */
static float keep_power_level(float temp_c)
{
    const float x = temp_c <= 0.0f ? 0.0f : (temp_c >= PID_KEEP_FULL_C ? 1.0f : temp_c / PID_KEEP_FULL_C);
    return x * x;
}

float pid_update_terms_ex(pid_state_t *state, const pid_cfg_t *cfg, float setpoint, float measurement,
                          float dt_s, float ff_u, float ff_hold, pid_terms_t *out_terms, bool hold_schedule,
                          float freeze_min_rate_c_per_min)
{
    if (!state->initialized) {
        state->prev_measurement = measurement;
        state->integral = 0.0f;
        state->d_filtered = 0.0f;
        state->close_rate_f = 0.0f;
        state->prev_sp_valid = false;
        state->freeze_latched = false;
        state->initialized = true;
    }
    if (!(dt_s > 0.0f)) {
        dt_s = 1.0f; /* guards against div-by-zero on a zero/negative tick delta */
    }

    float error = setpoint - measurement;

    /* Functional range blending (TODO.md 6A.2 / Marlin PID_FUNCTIONAL_RANGE):
     * outside pid_range_c, skip the PID math entirely and clear the
     * integrator (CL-04) -- a 900C climb from cold must not spend an hour winding
     * up I only to overshoot on arrival. prev_measurement still updates so
     * D isn't fed a stale value when re-entering the range; the caller is
     * responsible for pid_seed_bumpless() at that transition. Note this
     * early return does NOT update d_filtered -- it is cleared to 0.0f (CL-04) on a
     * cold start) for the whole time error is out of range. Gains don't
     * matter while out of range, but any fuzzy-PID layer reading d_filtered
     * (pid_fuzzy.c) will see a stale/zero rate on the first in-range tick
     * or two after re-entering, until the low-pass filter catches up. */
    if (fabsf(error) > cfg->pid_range_c) {
        state->prev_measurement = measurement;
        /* CL-04: do NOT carry the integral (or the frozen D filter) across an
         * out-of-range excursion. A long dwell at 1000 C leaves a large hold
         * integral; a following segment that cools to 600 C would otherwise
         * re-enter the range with it and overdrive. Cold-start state is what
         * the loop is built to enter from (see the initialized branch). Both
         * paired states are cleared together (reset-one-side class). */
        /* INTBAND: without a heating model the integral IS the loop's only knowledge of the holding power, and the ramp lock holds the
         * setpoint at this range edge, so clearing it on every crossing left the zone at kp * range for hours. Such a zone
         * (keep_integral) keeps it while it is BELOW the setpoint. Close to the edge the integral also follows the full output the zone
         * really gets (back-calculation, it stops where P + I = full at the edge); farther below it stands still, so a long climb winds
         * nothing up. Above the setpoint (a cooling segment) it is cleared as before. */
        if (!(cfg->keep_integral && error > 0.0f)) {
            state->integral = 0.0f;
        } else if (cfg->ki > 0.0f) {
            /* The holding power of any kiln is small when it is cold: full output seen during a fast climb to a low hold (candling, 90 to 400 C) is climb power,
             * and an integral that learned it overshoots the hold by 20 to 33 C. Both limits (the kept integral and the level the follow aims at) are a share of full output
             * that follows (T / PID_KEEP_FULL_C)^2, and the share is 1 from PID_KEEP_FULL_C up. The square: a kiln's heat loss grows faster than linearly with temperature
             * (conduction about T, radiation about T^4); T^2 sits between them and stays well above the power the simulated kilns need at 90 to 400 C. 800 C: the knee the second review chose among 600 C, 600 / 1000 C and 800 C: limits that are full from 600 C
             * bring back rows that end 7 cones short, and 600 / 1000 C leaves a 15 C overshoot at the low holds (docs/sim/INTBAND_STUDY.md section 9). The limit is a continuous function
             * of the reading: it moves smoothly in a pause and with a borrowed reading, and a momentary thermocouple gap does not call the PID at all, so the integral stands (the last reading stands). */
            const float level = keep_power_level(measurement);
            const float keep_max = level / cfg->ki;
            if (state->integral > keep_max) state->integral = keep_max;
            if (error <= cfg->pid_range_c + PID_KEEP_FOLLOW_BAND_C) {
                const float gap = (1.0f - cfg->kp * cfg->pid_range_c) * level - cfg->ki * (float)state->integral;
                if (gap > 0.0f) state->integral += dt_s / (PID_KEEP_FOLLOW_TAU_S + dt_s) * gap / cfg->ki;
            }
        }
        state->d_filtered = 0.0f;
        state->close_rate_f = 0.0f;
        state->prev_sp_valid = false;
        state->freeze_latched = false;
        float u = (error > 0.0f) ? 1.0f : 0.0f;
        if (out_terms) {
            *out_terms = (pid_terms_t){.p = u, .i = 0.0f, .d = 0.0f, .ff = 0.0f};
        }
        return u;
    }

    /* Derivative on measurement, low-pass filtered. dT/dt sign flips
     * because d(error)/dt = -d(measurement)/dt when setpoint is (locally)
     * constant within one tick. */
    float raw_d = -(measurement - state->prev_measurement) / dt_s;
    float alpha = dt_s / (cfg->d_filter_tau_s + dt_s);
    state->d_filtered += alpha * (raw_d - state->d_filtered);
    state->prev_measurement = measurement;

    float p_term = cfg->kp * (cfg->b * setpoint - measurement);
    float d_term = cfg->kd * state->d_filtered;

    /* Anti-windup: conditional integration (freeze I when the unclamped
     * output is already saturated *and* integrating would push it further
     * out) plus a hard clamp on Ki*I itself -- TODO.md 6A.2 is explicit
     * that both are needed, not either. */
    float unclamped = p_term + cfg->ki * state->integral + d_term + ff_u;
    bool would_push_further_out =
        (unclamped >= 1.0f && error > 0.0f) || (unclamped <= 0.0f && error < 0.0f);
    /* E3z-F3: gap-closing rate = -(d error / dt) = measurement rise rate minus setpoint rate (a zone tracking a rising
     * target with constant lag is NOT closing), 60 s low-passed every tick so it is warm when a hold begins. A
     * non-finite or implausible (> 1 C/s: setpoint step) sample counts as 0, i.e. not closing. */
    float sp_rate = state->prev_sp_valid ? (setpoint - state->prev_setpoint) / dt_s : 0.0f;
    float close_sample = -raw_d - sp_rate;
    if (!isfinite(close_sample) || fabsf(close_sample) > 1.0f) close_sample = 0.0f;
    state->prev_setpoint = setpoint;
    state->prev_sp_valid = true;
    state->close_rate_f += dt_s / (PID_CLOSE_RATE_TAU_S + dt_s) * (close_sample - state->close_rate_f);
    float fz_need = error / PID_FREEZE_CLOSE_MIN;
    if (!(freeze_min_rate_c_per_min >= 0.0f)) freeze_min_rate_c_per_min = 0.0f;
    if (fz_need < freeze_min_rate_c_per_min) fz_need = freeze_min_rate_c_per_min;
    /* hysteresis: enter at ENTER x need, stay frozen until it falls below EXIT x need; any non-held or non-positive-error tick drops the latch */
    const float close_c_per_min = state->close_rate_f * 60.0f;
    if (!hold_schedule || !(error > 0.0f)) {
        state->freeze_latched = false;
    } else if (state->freeze_latched) {
        if (close_c_per_min < PID_FREEZE_EXIT_MARGIN * fz_need) state->freeze_latched = false;
    } else if (close_c_per_min >= PID_FREEZE_ENTER_MARGIN * fz_need) {
        state->freeze_latched = true;
    }
    const bool frozen_by_hold = state->freeze_latched; /* E3z-F3: see pid_update_terms_ex() in pid.h */
    if (!would_push_further_out && !frozen_by_hold) {
        state->integral += error * dt_s;
    }

    /* Floor: the integral may cancel at most what feedforward's HOLD
     * component (ff_hold) added, never more, and never any of the CLIMB
     * component -- there is no active cooling, so once the I term has
     * subtracted ff_hold's entire contribution the total is back to plain
     * P+D+climb, and further negative integral would mean the loop owing a
     * duty debt the hardware cannot repay. ff_hold==ff_u (no hold/climb
     * split, e.g. a dwell where climb is exactly 0, or a caller with no
     * model to split) reproduces the OLD -ff_u floor byte-for-byte;
     * ff_hold==ff_u==0.0f (no feedforward model, or a zone whose feedforward
     * under-predicts and whose integral never approaches this floor)
     * reduces it further to the original i_term >= 0 clamp -- both strict
     * generalizations, not new behavior for those zones/ticks. See pid.h's
     * top-of-file doc comment for why hold-only (not the full ff_u) is the
     * right floor basis: flooring at -ff_u let the integral cancel climb
     * too, which during a constant-rate ramp bound the floor for the WHOLE
     * ramp and ran the loop on P+D alone with feedforward absent -- the
     * dwell case is unaffected by the change (climb is exactly 0 there) but
     * a ramp now keeps its climb contribution once the floor binds.
     * Unbounded negative windup during a genuine cool-down or heat-blocked
     * period (ff_hold ~ 0) is prevented the same way it always was: the
     * conditional-integration freeze above (would_push_further_out) stops
     * the integral from accumulating further once the total output is
     * already pinned at the 0 rail with error still negative, so this floor
     * is rarely even the thing that bites in that case. */
    float i_term = cfg->ki * state->integral;
    float i_floor = -fmaxf(ff_hold, 0.0f); /* never a positive floor from a negative hold */
    if (i_term < i_floor) {
        i_term = i_floor;
        state->integral = (cfg->ki > 0.0f) ? i_floor / cfg->ki : 0.0f;
        /* ki-blowup guard -- see duty-space bound (pid_integral_abs_bound)'s doc comment at
         * the top of this file. Same bound as pid_seed_bumpless(), kept
         * separate because this path recomputes state->integral from i_floor
         * every bound tick rather than once at a seed. Recomputing i_term
         * from the clamped integral (rather than leaving i_term at i_floor)
         * means the reported/used i_term for THIS tick honestly reflects
         * what the clamped integral actually contributes -- it stops
         * matching -ff_hold exactly once this guard has engaged, which is
         * the intended, visible cost of protecting against the ki blowup. */
        if (state->integral < -pid_integral_neg_bound(cfg->ki)) {
            state->integral = -pid_integral_neg_bound(cfg->ki);
            i_term = cfg->ki * state->integral;
        }
    } else if (i_term > 1.0f) {
        i_term = 1.0f;
        state->integral = (cfg->ki > 0.0f) ? 1.0f / cfg->ki : 0.0f;
        /* ki-blowup guard, positive side -- see duty-space bound (pid_integral_abs_bound)'s
         * doc comment at the top of this file. A tiny positive ki makes
         * 1.0f/ki just as enormous on this branch as -ff_hold/ki is on the
         * negative one, so this side needs its own clamp too. */
        if (state->integral > pid_integral_abs_bound(cfg->ki)) {
            state->integral = pid_integral_abs_bound(cfg->ki);
            i_term = cfg->ki * state->integral;
        }
    }

    float u = p_term + i_term + d_term + ff_u;
    if (u < 0.0f) {
        u = 0.0f;
    } else if (u > 1.0f) {
        u = 1.0f;
    }
    if (out_terms) {
        *out_terms = (pid_terms_t){.p = p_term, .i = i_term, .d = d_term, .ff = ff_u};
    }
    return u;
}
