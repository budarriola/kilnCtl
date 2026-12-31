#include "thermal_guard.h"

#include "ident_floor.h" /* AUTOTUNE_L_FLOOR_MIN_S: the dead-time floor the fits carry (A0b); leaf header, no autotune dependency */

#include "../common/unit_text.h" /* WEBUNIT: UT_ABS / UT_DELTA, rendered at the exits */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Fallback defaults, substituted by effective_f()/effective_ticks() below
 * whenever a zone's thermal_guard_cfg_t field is 0 ("not configured") --
 * see thermal_guard.h's doc comment. Values and rationale are TODO.md 6A.3's
 * own first-pass numbers, carried over verbatim from when these were the
 * only values that existed. */
#define PROGRESS_DUTY_MIN 0.5f
#define PROGRESS_WINDOW_S 300.0f
#define WRONG_DIR_RATE_C_PER_MIN 1.0f
/* Guard 1's arrival band -- see thermal_guard_cfg_t.progress_band_c for the
 * full reasoning. 3 C is chosen against the two things that have to fit
 * inside it: a time-proportioning window's own ripple (under 2 C on this
 * bench at a 60 s window and full duty) and a PID's steady-state offset. It
 * is deliberately small, because everything inside the band is a degree of
 * dead-element detection traded for a firing that does not abort itself: a
 * ramp presents errors of tens of degrees, so a dead element on the way up
 * is still caught exactly as before. */
#define PROGRESS_BAND_C 3.0f
#define WRONG_DIR_WINDOW_S 120.0f
#define OFF_SETTLE_S 120.0f
#define RUNAWAY_RATE_C_PER_MIN 1.0f
#define RUNAWAY_MARGIN_C 20.0f
#define GUARD3_UNKNOWN_SETTLE_S 300.0f /* settle when no response time is known */
#define GUARD3_PLAN_RATE_CAP_C_PER_HR 300.0f /* G3PLANRISE: most plan rise one tick may add to the allowance (a setpoint step never opens the margin) */
#define GUARD3_SETTLE_CAP_S 900.0f
#define GUARD3_SETTLE_FULL_BELOW_C 600.0f /* at or below: the full rate-path settle */
#define GUARD3_SETTLE_BASE_ABOVE_C 900.0f /* at or above: only the configured off_settle_s (the pre-g3lag behaviour) */
#define GUARD3_RATE_WINDOW_S 60.0f
#define GUARD3_DECAY_KEEP 0.8f
#define GUARD3_NEIGHBOUR_DUTY 0.3f
#define GUARD3_NEIGHBOUR_DUTY_MODEL 0.1f /* G3EARLY: for a zone WITH a model (its own full-power rate is known) the neighbours count as driving from this mean duty (the rate must then exceed half that rate to be a weld) */
#define GUARD3_FULL_RATE_FRAC 0.5f
#define GUARD3_NBR_HEAT_COUPLE 0.4f /* G3OWNRES: share of a neighbour's commanded heat (in this zone's own full-power rate) counted as able to reach a heat-off zone */
#define GUARD3_NBR_HEAT_CAP_C 12.0f /* G3OWNRES: most the neighbour heat adds to the margin */
#define GUARD3_NBR_HEAT_FRAC 0.75f /* G3OWNRES: only while the window's mean rise is under this share of the zone's full-power rate */
#define GUARD3_NBR_HEAT_COLD_C 200.0f /* G3OWNRES: only when the reading at heat-off was under this (the tube lag is large only cold) */
#define GUARD3_CATCH_EXTRA_C 20.0f /* G3CATCH: most a one-zone kiln's cold catch-up adds to the margin */
#define GUARD3_CATCH_KEEP 0.9f /* G3CATCH: the second half of the heat-off window must rise slower than this share of the first half (a weld rises steadily or faster) */
#define GUARD3_CATCH_BIN_S 30.0f
#define GUARD3_NOPROOF_OVER_FRAC 0.75f /* G3EARLY: without the sensor's proof the plan's rise carries a zone with a model only up to this share of the margin above the plan (15 C at the default 20 C) */
/* CT reading fall time after the relay opens. Owner observed about 10 s. Measured chain (read 2026-12-19): the front end is a
 * rectified peak envelope with a 1.0 s decay (SaftyFW current_sense.c: R77||C57, tau 1.0 s, so ~3 s to 5 %), then the
 * sampler (SAFTYFW_PERIOD_CURRENT_TASK_MS 50 ms, task_priorities.h), then the 0.5 s reporting filter (CS_FILTER_TAU_S), then the
 * STATUS frame the Pico pushes every 500 ms (safety_link.h, SAFETY_LINK_STALE_MS 1500 = 3 periods; the ESP's age cap here is
 * 3000 ms). That adds up to ~5 s; the owner's ~10 s is used, so the wait is 3 x 10 = 30 s. */
#define GUARD3_MARGIN_UNWIDEN_S 10.0f /* G3MARGIN: current at or above the weld threshold must be sustained this long (ct_weld_s) before the widened margin drops back */
#define GUARD3_MARGIN_DISABLED_C 1.0e8f /* a configured margin at or above this means the path is disabled; the extra never applies */
/* GUARD3_CT_DECAY_S / _WAIT_S / _STALE_RESET_S / _SUSTAIN_S live in thermal_guard.h (rtct: the ride-through forced window sizes itself from them). */
#define DRIFT_HYSTERESIS_C THERMAL_GUARD_DRIFT_HYSTERESIS_C
#define DRIFT_PERIOD_S 600.0f
/* g4cool: an above-band zone with the heat off for a whole drift window is cooling, not drifting, if it fell by at
 * least this fraction of the modelled natural cooling over the window (floor and no-model default below). */
#define DRIFT_COOL_FRAC 0.25f
#define DRIFT_COOL_MIN_FALL_C 0.5f
/* coolend: when the model term (0.25 x natural fall over the window) is under DRIFT_COOL_MIN_FALL_C the model says this kiln cannot reliably
 * fall a measurable amount at this temperature (T - ambient below tau/300; about ambient + 144 C with no model). Guard 4's heat-off
 * above-band requirement is then "not rising": the window trips only if the reading ROSE by at least this much. */
#define G4_TAIL_RISE_C 1.0f
#define G4_TAIL_KEEP_FRAC 0.5f /* the second window must rise at least this fraction of the first (catch-up decays, real heating does not) */
#define G4_COOL_PULSE_S 120.0f /* INTBAND review 3: two relay windows: the longest the last pulses can outlive the band exit (the PID range edge is passed a little after the guard band edge; 60 s left one large kiln faulting) */
#define G4_FRAME_MAX_C 30.0f /* the largest calibration + lead correction guard 4 follows above the setpoint (the same cap as profile_executor_guard_drift_band_c) */
#define G4_TAIL_MEAN_S 60.0f /* the window ends are 60 s means (not single samples) */
/* g4below (2026-12-21): below the band, a zone that sat at its rail on EVERY tick of one drift period (duty / rail >= THERMAL_GUARD_G12_AT_RAIL_FRAC, relay not
 * held off) and whose reading rose by at least this much (60 s means at both ends, the tail rule's own measure) is slow, not drifting: the drift clock restarts.
 * 6 C per 600 s = 0.6 C/min. Why 6: a thermocouple shorted at the head creeps up slowly at duty 1.0 (reading about 40 to 55 C at 600 s, sim_tube_study Part 2b)
 * and must still trip at 600 s; a healthy laggard at the rail climbs 2 C/min (20 C per window). Guard 1 judges lack of heat; this only stops guard 4 calling a
 * healthy weak zone that cannot follow a ramp a drift. Reuses the cool_* window fields (the heat-off window never runs below the band). */
#define G4_BELOW_RISE_C 6.0f
/* g4below: relief is granted only to an excursion that began with the reading NOT falling and the zone already at its rail on the tick before it left the band.
 * At the tick the zone first leaves the band the reading is compared with its 20 s moving average (G4_BELOW_FELL_TAU_S); a reading more than G4_BELOW_FELL_C under it
 * is a fall (a thermocouple that read low, a step), and the whole excursion gets no relief until the zone is back inside the band. 5 C: the reading noise is under 1 C, and a
 * healthy zone at its rail does not fall (the setpoint running away from a climbing zone never shows a falling reading); 5 C over 20 s is 15 C/min of fall. */
#define G4_BELOW_FELL_C 5.0f
#define G4_BELOW_FELL_TAU_S 20.0f
/* g4below (third review, LOW-noise): the fall test needs persistence, the reading more than G4_BELOW_FELL_C under its average on this many consecutive finite ticks
 * (a ripple of a healthy zone's relay or a noisy tick must not end the relief). While a fall is only a candidate (fewer ticks) the average is held, so a step cannot
 * pull it down before the count completes. */
#define G4_BELOW_FELL_TICKS 3u
/* finshort: the last current the zone's own sensor showed at or above the absolute threshold is at most this old at the trip (one 60 s heater window plus margin: at its rail the relay can be off for part of every window). A zone whose element or contactor died earlier in the drift period is a fault. */
#define G4F_CUR_MAX_AGE_S 75.0f
/* finshort (MED-1): true when some other zone (valid reading, not on/off) reads more than THERMAL_GUARD_G4F_PEER_FAR_BELOW_C below this one: this zone is then the odd one out. */
static bool g4f_peer_far_below(const thermal_guard_input_t *in)
{
    if (in->peer_c == NULL || in->peer_ok == NULL) return false;
    for (uint8_t i = 0; i < in->peer_count; i++) {
        if (i == in->peer_index_self || !in->peer_ok[i] || !isfinite(in->peer_c[i])) continue;
        if (in->peer_is_on_off && in->peer_is_on_off[i]) continue;
        if (in->measurement_c - in->peer_c[i] > THERMAL_GUARD_G4F_PEER_FAR_BELOW_C) return true;
    }
    return false;
}
/* g4ct (owner decision 2026-12-21; docs/sim/G4DRIFT_STUDY.md): above the band with the heat off, a reading can keep rising for minutes after the heat is cut (the
 * protection tube's catch-up). Three classes of zone, decided per window:
 *  - a proven-live current sensor (usable evidence and ct_live_stretch: it showed on-current during the zone's most recent relay-on stretch; MED-2, so a sensor that
 *    died while the relay was off is not trusted on the strength of an old run) that read under ct_g4_threshold_a (an absolute floor, GUARD3_CT_MIN_ABS_A; never a ratio
 *    of a stored current and not guard 3's i_present-based threshold) on EVERY tick of the window older than GUARD3_CT_WAIT_S (MED-1: current left over from the heat just cut is not judged) proves the element
 *    off: up to G4C_LIVE_GRACE_WINDOWS windows that would fail the fall test are excused;
 *  - a sensor that showed current at or above the threshold on any settled tick of the window: no grace at all (a welded relay shows current);
 *  - no proven-live sensor (none fitted, not usable, stale, or fitted but never seen reading on-current this run): the 10 minute grace (the first rising window passes,
 *    the window right after a rise passes once if flat or falling, a second rising window at least half as steep as the first trips). ACCEPTED COST (owner decision
 *    2026-12-21): a real stuck relay on such a zone is caught about 10 minutes later, about 65 to 80 C hotter at 600 C, and 38 of 72 catch-up rows still trip. */
#define G4C_LIVE_GRACE_WINDOWS 2u
#define G4_RATE_AT_AMBIENT 1e-6f /* a finite reading at or below ambient: no usable fall, always the tail rule */
#define SENSOR_FAULT_DEBOUNCE_TICKS 3u
#define FROZEN_PAUSE_MAX_C 60.0f /* guard 7 pauses while the relay is held off only under this reading: without the bound a frozen thermocouple in a 120 C drying hold stayed unseen for up to 5.8 h (host sim) */
#define FROZEN_WINDOW_S 600.0f
/* Guard 7's "unchanged" tolerance -- see the guard-7 comment at its call
 * site for why bit-exact comparison cannot work on real hardware. Chosen
 * against the ANCHOR (the reading at window-start, not the previous tick):
 * +/-0.02C alternating dither around a steady anchor can differ from that
 * anchor by up to 0.04C on either side, so 0.03C alone is not enough
 * margin -- 0.05C clears that with room, while staying far below any real
 * thermal movement accumulated over a whole window (even a slow 0.5C/min
 * drift is >0.05C within about 6s). */
#define FROZEN_EPS_C THERMAL_GUARD_FROZEN_EPS_C
/* Guard 8's window. Only the *period* has a default -- the delta threshold
 * deliberately does not; see thermal_guard_cfg_t.cross_zone_max_delta_c. */
#define CROSS_ZONE_PERIOD_S_DEFAULT 600.0f

/* Guard 1's climbing-branch window floor -- see thermal_guard_derive_climb_
 * window_floor_s()'s own comment (thermal_guard.h) for the derivation.
 * Bounds exist for the same reason S8's estimate has them
 * (s8_rate_guard_estimate.h): a degenerate model (near-zero tau/dead_time
 * from a bad fit) must not silently produce a near-zero floor that is
 * effectively no floor at all, and a wildly large one must not silently
 * disarm the guard by making the window practically infinite. FLOOR_MIN_S
 * matches WRONG_DIR_WINDOW_S (120s) -- never derive a floor shorter than the
 * guard's own pre-existing "how long may heat be commanded with no
 * response" ceiling. FLOOR_MAX_S (900s = 15min) is a detection-latency cap:
 * even a very slow zone's dead element must be caught within a quarter
 * hour. */
#define CLIMB_WINDOW_FLOOR_MIN_S 120.0f
#define CLIMB_WINDOW_FLOOR_MAX_S 900.0f
/* Climbing-window floor for a zone with a declared thermocouple tube and NO stored plant model (a kiln fired on the wizard's placeholder PID
 * before its first autotune). The default 300 s window (PROGRESS_WINDOW_S) is shorter than the cold tube lag (about 437 s: frozentc study,
 * docs/sim/FROZENTC_STUDY.md), so guard 1 false-trips a healthy tubed zone; in the placeholder-PID rows 600 s gives zero false trips, and 900 s
 * (CLIMB_WINDOW_FLOOR_MAX_S) buys nothing more while costing another 300 s on every lack-of-heat fault. With a tube declared the floor is the larger of this value and
 * the model-derived floor (the tube lag is the same with or without a model); bare zones keep the derived floor only. */
#define CLIMB_WINDOW_FLOOR_TUBE_S 600.0f

float thermal_guard_derive_climb_window_floor_s(float tau_s, float dead_time_s, bool model_valid)
{
    /* Fail safe: no model, or a model the caller itself didn't trust ->
     * 0.0f, meaning "no derived floor" -- the caller (thermal_guard_tick())
     * treats 0 as "don't touch window_s", i.e. exactly today's behaviour.
     * Never guess a floor from partial/untrusted data. */
    if (!model_valid) {
        return 0.0f;
    }
    /* Defence in depth, same lesson as s8_rate_guard_estimate.c's 2026-09-10
     * fix: don't trust model_valid alone. ZONE_MODEL_FIT_TEMP_UNKNOWN
     * (-273.15f) is finite, so isfinite() alone would not catch a sentinel
     * accidentally routed into these parameters; reject anything <= 0 too
     * (a dead-time or tau of zero or less is not physically meaningful and
     * would make the derived floor collapse toward the very failure mode
     * this function exists to prevent). */
    if (!isfinite(tau_s) || !isfinite(dead_time_s) || tau_s <= 0.0f || dead_time_s < 0.0f) {
        return 0.0f;
    }
    /* A0b: a dead time under the autotune L floor (a stored model from before the floor, or a zero) is raised to it
     * instead of switching the derived floor off: a zero L is a fit artifact, never a real plant. */
    if (dead_time_s < AUTOTUNE_L_FLOOR_MIN_S) {
        dead_time_s = AUTOTUNE_L_FLOOR_MIN_S;
    }

    /* A first-order-plus-dead-time plant cannot show ANY response before
     * dead_time_s elapses, and after that needs on the order of one time
     * constant to accumulate a rise a 0.5C/min sanity-rate check (this
     * guard's default) can reliably clear -- a step response reaches ~63%
     * of its final value at t = L + tau, and profile_executor's own
     * feedforward ramps duty up rather than stepping it, so a real climb is
     * if anything slower to get going than that idealization. dead_time_s +
     * tau_s is therefore the minimum window inside which a HEALTHY slow
     * zone can be expected to clear the rise bar; below that, the guard is
     * not testing health, it's testing the plant's own time constant. No
     * extra multiplicative margin is added on top -- unlike S8's rate
     * threshold, a longer window only ever COSTS detection latency, so the
     * bias here is to keep it as tight as the physics honestly allows
     * rather than pad it further. */
    float floor_s = dead_time_s + tau_s;

    if (floor_s < CLIMB_WINDOW_FLOOR_MIN_S) {
        floor_s = CLIMB_WINDOW_FLOOR_MIN_S;
    } else if (floor_s > CLIMB_WINDOW_FLOOR_MAX_S) {
        floor_s = CLIMB_WINDOW_FLOOR_MAX_S;
    }
    return floor_s;
}

float thermal_guard_climb_window_floor_s(float tau_s, float dead_time_s, bool model_valid, bool tube_declared, float progress_window_s)
{
    const float derived = thermal_guard_derive_climb_window_floor_s(tau_s, dead_time_s, model_valid);
    /* A declared tube with no operator window: never below the tube floor, with or without a model (a model fitted hot, or a bench-type model of
     * 324 s, is no better a window against the cold tube lag). An explicit operator window (a NaN is not one) is honoured: the model floor only. */
    if (tube_declared && !(progress_window_s > 0.0f)) return derived > CLIMB_WINDOW_FLOOR_TUBE_S ? derived : CLIMB_WINDOW_FLOOR_TUBE_S;
    return derived;
}

/* G3PLANRISE: a real setpoint and a neighbour that follows the same plan: the plan's own rise while the heat is off (a 60 C/h start with a held-off minimum
 * on-time is 1 C/min, the rate constant itself) is ACCUMULATED in g3_allow_c for every zone with neighbours. Only a rising setpoint counts, each tick capped at
 * GUARD3_PLAN_RATE_CAP_C_PER_HR; a falling or frozen setpoint gives none. No neighbour: none. Whether the margin USES it is decided at the margin:
 * always for a zone without a model (full_power_rate 0); for a zone with a model only while its sensor proves the relay open or the driven neighbours explain the
 * rise, and never while the element current is flowing (G3EARLY review). It is accumulated always so that a lost sensor proof does not forfeit what was earned. */
static bool guard3_plan_allowed(const thermal_guard_input_t *in)
{
    return in->g3_neighbours && isfinite(in->setpoint_c);
}

/* G3CATCH: a reading in a tube goes on rising after a heat pulse although the node already falls; that rise slows down from the start, a weld's does not. */
static void guard3_catch_reset(thermal_guard_state_t *state)
{
    state->g3c_bin_s = GUARD3_CATCH_BIN_S;
    state->g3c_sum = state->g3c_cnt = state->g3c_t = 0.0f;
    state->g3c_n = 0u;
}

static void guard3_catch_tick(thermal_guard_state_t *state, const thermal_guard_input_t *in)
{
    if (!in->reading_held && isfinite(in->measurement_c)) {
        state->g3c_sum += in->measurement_c;
        state->g3c_cnt += 1.0f;
    }
    state->g3c_t += in->dt_s;
    if (state->g3c_t < state->g3c_bin_s || !(state->g3c_cnt > 0.0f)) return;
    if (state->g3c_n >= 16u) {
        for (int i = 0; i < 8; i++) state->g3c_bin_c[i] = 0.5f * (state->g3c_bin_c[2 * i] + state->g3c_bin_c[2 * i + 1]);
        state->g3c_n = 8u;
        state->g3c_bin_s *= 2.0f;
        return; /* the open slice goes on to the new length */
    }
    state->g3c_bin_c[state->g3c_n++] = state->g3c_sum / state->g3c_cnt;
    state->g3c_sum = state->g3c_cnt = state->g3c_t = 0.0f;
}

static bool guard3_catching_up(const thermal_guard_state_t *state)
{
    if (state->g3c_n < 4u) return false;
    const int e = state->g3c_n - 1, m = e / 2;
    const float r1 = (state->g3c_bin_c[m] - state->g3c_bin_c[0]) / (float)m;
    const float r2 = (state->g3c_bin_c[e] - state->g3c_bin_c[m]) / (float)(e - m);
    return r1 > 0.0f && r2 < GUARD3_CATCH_KEEP * r1;
}

static void guard3_plan_start(thermal_guard_state_t *state, const thermal_guard_input_t *in)
{
    state->g3_allow_c = 0.0f;
    state->g3_nbr_duty_s = 0.0f;
    state->g3_nbr_heat_c = 0.0f;
    state->g3_cond_s = 0.0f;
    state->g3_sp_max_c = in->setpoint_c;
    guard3_catch_reset(state);
}

static void guard3_plan_tick(thermal_guard_state_t *state, const thermal_guard_input_t *in)
{
    if (isfinite(in->other_zones_duty) && in->other_zones_duty > 0.0f) {
        state->g3_nbr_duty_s += in->other_zones_duty * in->dt_s;
        if (in->full_power_rate_c_per_min > 0.0f) state->g3_nbr_heat_c += GUARD3_NBR_HEAT_COUPLE * in->other_zones_duty * in->full_power_rate_c_per_min / 60.0f * in->dt_s;
    }
    if (!guard3_plan_allowed(in)) {
        /* A zone that must not have an allowance loses it. A momentary gap (setpoint not finite for a tick, the last neighbour dropped out) only stops
         * it from growing: the rise the plan already asked for in this window stays allowed, or a healthy zone far into its plan would trip on that tick. */
        if (isfinite(in->setpoint_c) && !(in->setpoint_c <= state->g3_sp_max_c)) state->g3_sp_max_c = in->setpoint_c;
        return;
    }
    /* Only a NEW maximum of the setpoint inside this window counts: the lead back-off lowers the commanded setpoint at once and lets it back up at 3 C/min,
     * and an up-down-up setpoint must not be paid for twice (the allowance would ratchet far above the plan's real rise). */
    float d = isfinite(state->g3_sp_max_c) ? in->setpoint_c - state->g3_sp_max_c : 0.0f;
    const float cap = GUARD3_PLAN_RATE_CAP_C_PER_HR / 3600.0f * in->dt_s;
    if (d > cap) d = cap;
    if (d > 0.0f) state->g3_allow_c += d;
    if (!isfinite(state->g3_sp_max_c) || in->setpoint_c > state->g3_sp_max_c) state->g3_sp_max_c = in->setpoint_c;
}

/* G3NOISE: every place that drops the guard 3 rate state drops the span history with it (no stale window may survive). */
static void guard3_span_reset(thermal_guard_state_t *state)
{
    state->runaway_span_n = 0;
    state->runaway_span_prev_valid = false;
    state->runaway_span_prev_c_per_min = 0.0f;
    state->runaway_span_base_c[0] = state->runaway_span_base_c[1] = 0.0f;
    state->runaway_span_dur_s[0] = state->runaway_span_dur_s[1] = 0.0f;
    state->runaway_span_coupled[0] = state->runaway_span_coupled[1] = false;
}

void thermal_guard_reset(thermal_guard_state_t *state)
{
    memset(state, 0, sizeof(*state));
}

/* TCGAP rule F: fresh windows after a short own-duty hold, except guard 4's state, which goes on where it stopped (no guard ran during the hold, so the hold itself is not counted).
 * WHICH FIELDS ARE KEPT, AND WHY. A new field of guard 4 (or of the frozen-reading window) must be decided here: forgetting it fails silently.
 *  - Guard 4's clocks: idle_elapsed_s, at_setpoint_window_active, at_setpoint_elapsed_s, drift_in_band, g4b_prev_rail/relief_ok/since/judged/cur, g4f_rail_s/cur/nocur_s/start_c/start_valid.
 *    Why: a contact that opens more often than the clock's period must not keep a dead element on a one-zone kiln from ever being found.
 *  - The windows that EXCUSE those clocks: cool_* (heat-off fall above the band; at-rail rise below it), cool_tail*, g4c_proof/cur/grace. Why: a clock kept without its excuse reaches the
 *    period first and trips guard 4 on a healthy one-zone kiln that cools slower than programmed after one 60 s gap (tcgap_review2.md H1).
 *  - frozen_window_active/last_c/elapsed_s (guard 7/8 value identity). Why: a reading frozen at one value that comes back after every hold is still the same frozen reading (H2); any
 *    other value restarts the window on the next tick.
 *  - Cleared on purpose: guard 1/2/3 windows and the g4b_slow*, g4b_fall_n, g4f_follow_ok/rail_ok/end_ok judgements (recomputed from live readings), sensor_fault_streak, cross_zone_elapsed_s.
 *  - g4r_left_s/ref_c/floor_c (guard 4 allowance after a pause, PAUSELIM): kept. Why: a one-zone hold return during the recovery must not drop the allowance, else a healthy kiln near its limit faults 10 min later.
 */
void thermal_guard_reset_keep_drift(thermal_guard_state_t *state)
{
    const thermal_guard_state_t o = *state;
    thermal_guard_reset(state);
    state->idle_elapsed_s = o.idle_elapsed_s;
    state->at_setpoint_window_active = o.at_setpoint_window_active;
    state->at_setpoint_elapsed_s = o.at_setpoint_elapsed_s;
    state->drift_in_band = o.drift_in_band;
    state->g4b_prev_rail = o.g4b_prev_rail;
    state->g4b_relief_ok = o.g4b_relief_ok;
    state->g4b_since = o.g4b_since;
    state->g4b_judged = o.g4b_judged;
    state->g4b_cur = o.g4b_cur;
    state->g4f_rail_s = o.g4f_rail_s;
    state->g4f_cur = o.g4f_cur;
    state->g4f_nocur_s = o.g4f_nocur_s;
    state->g4f_start_c = o.g4f_start_c;
    state->g4f_start_valid = o.g4f_start_valid;
    /* The window that can excuse the clock goes on with it (heat-off fall above the band, at-rail rise below it): a clock kept without its window reached the period first and
     * tripped guard 4 on a healthy one-zone kiln that cools slower than programmed after ONE 60 s gap (tcgap_review2.md H1). */
    state->cool_active = o.cool_active;
    state->cool_elapsed_s = o.cool_elapsed_s;
    state->cool_start_c = o.cool_start_c;
    state->cool_need_c = o.cool_need_c;
    state->cool_exempt_windows = o.cool_exempt_windows;
    state->cool_exempt_now = o.cool_exempt_now;
    state->cool_rise_prev_c = o.cool_rise_prev_c;
    state->cool_rise_c = o.cool_rise_c;
    state->cool_s0_sum = o.cool_s0_sum;
    state->cool_s1_sum = o.cool_s1_sum;
    state->cool_s0_n = o.cool_s0_n;
    state->cool_s1_n = o.cool_s1_n;
    state->cool_tail = o.cool_tail;
    state->cool_tail_live = o.cool_tail_live;
    state->g4c_proof = o.g4c_proof;
    state->g4c_cur = o.g4c_cur;
    state->g4c_grace = o.g4c_grace;
    /* Guard 7/8 value-identity window: a reading that comes back at the same value is still the same frozen reading; any other value restarts the window on the next tick. */
    state->frozen_window_active = o.frozen_window_active;
    state->frozen_last_c = o.frozen_last_c;
    state->g4r_left_s = o.g4r_left_s; /* PAUSELIM: guard 4's allowance after a pause survives a one-zone hold return (the hold is not recovery; a plain reset clears it) */
    state->g4r_ref_c = o.g4r_ref_c;
    state->g4r_floor_c = o.g4r_floor_c;
    state->frozen_elapsed_s = o.frozen_elapsed_s;
}

static float cool_rate(float temp_c, float ambient_c, float tau_s, bool clamp)
{
    if (!isfinite(temp_c) || !isfinite(ambient_c)) return 0.0f;
    if (!(temp_c > ambient_c)) return G4_RATE_AT_AMBIENT; /* coolend: at or below ambient the kiln cannot fall: the tail rule, never the fall rule */
    if (!isfinite(tau_s) || tau_s < THERMAL_GUARD_TAU_MIN_S) tau_s = THERMAL_GUARD_TAU_MAX_S;
    if (clamp && tau_s > THERMAL_GUARD_TAU_MAX_S) tau_s = THERMAL_GUARD_TAU_MAX_S;
    return 60.0f * (temp_c - ambient_c) / tau_s;
}

/* the fall rule's rate: the stored tau as is (exactly as before coolend) */
float thermal_guard_natural_cool_rate(float temp_c, float ambient_c, float tau_s)
{
    return cool_rate(temp_c, ambient_c, tau_s, false);
}

/* coolend: the rate that decides WHICH rule judges (the switch point): a stored tau above the no-model default can only make the kiln look slower, so it is clamped to
 * THERMAL_GUARD_TAU_MAX_S: a stored model can only lower the switch point below ambient + 144 C, never raise it. */
float thermal_guard_natural_cool_rate_tail(float temp_c, float ambient_c, float tau_s)
{
    return cool_rate(temp_c, ambient_c, tau_s, true);
}

/* The one place the tail rule measures a window (tcdrop: re-check against held readings here). True when the reading rose by at least G4_TAIL_RISE_C. */
static float g4_model_term(float rate_c_per_min, float period_s)
{
    return DRIFT_COOL_FRAC * rate_c_per_min / 60.0f * period_s;
}

/* The switch point (one definition, also the executor's no-progress bound): true when the model says the kiln cannot reliably fall DRIFT_COOL_MIN_FALL_C over the
 * window at this temperature (model term under 0.5 C; exactly 0.5 C stays on the fall rule). rate <= 0 / not finite = no usable rate: false (the 0.5 C fall rule alone). */
bool thermal_guard_g4_tail(float natural_cool_rate_c_per_min, float period_s)
{
    if (!isfinite(natural_cool_rate_c_per_min) || !(natural_cool_rate_c_per_min > 0.0f)) return false;
    if (!(period_s > 0.0f)) period_s = DRIFT_PERIOD_S;
    return g4_model_term(natural_cool_rate_c_per_min, period_s) < DRIFT_COOL_MIN_FALL_C;
}

/* The one place the tail rule measures a window (tcdrop: re-check against held readings here): 60 s mean at the end minus 60 s mean at the start. */
static float g4_tail_rise(const thermal_guard_state_t *state, float now_c)
{
    if (state->cool_s0_n > 0 && state->cool_s1_n > 0)
        return state->cool_s1_sum / (float)state->cool_s1_n - state->cool_s0_sum / (float)state->cool_s0_n;
    return now_c - state->cool_start_c;
}

/* g1ct G-F: the window's slope sums restart with the window (see g1ct_tick below). */
static void g1ct_slope_reset(thermal_guard_state_t *state)
{
    state->g1s_n = state->g1s_t = state->g1s_y = state->g1s_tt = state->g1s_ty = 0.0f;
}

/* PAUSELIM (docs/sim/PAUSELIM_STUDY.md): a kiln near its power limit cannot make up the heat a pause cost it and sags a further 10 to 20 C at full power; guard 4 then ended a healthy firing 10 minutes after
 * the zone left the band. For THERMAL_GUARD_G4R_MAX_S after a resume a zone that has been at its rail the whole period, with current when its sensor is proven, no valid peer far below, and a reading not more than
 * THERMAL_GUARD_G4R_BELOW_C under its highest reading since the resume is recovering, not drifting: the drift clock restarts. A pause that cooled the zone by more than THERMAL_GUARD_G4R_MAX_FALL_C arms nothing (the setpoint step back covers it). */
#define THERMAL_GUARD_G4R_MAX_S 21600.0f /* longest recovery measured with the setpoint kept: 14561 s after a 300 s pause (ok3 90 percent, 1100 C) */
#define THERMAL_GUARD_G4R_SETTLE_S 1200.0f
#define THERMAL_GUARD_G4R_MAX_FALL_C 70.0f /* the setpoint is kept only when the coldest zone lost less than 60 C (EXEC_RESUME_AT_LIMIT_FALL_C); another zone may have lost a little more */
void thermal_guard_pause_allowance(thermal_guard_state_t *state, float pre_pause_c)
{
    const bool ok = isfinite(pre_pause_c);
    state->g4r_left_s = ok ? THERMAL_GUARD_G4R_MAX_S : 0.0f;
    state->g4r_ref_c = ok ? pre_pause_c : 0.0f;
    state->g4r_floor_c = NAN; /* set from the first reading after the resume (the reading held over the pause is the old one) */
}

/* PAUSEFALL: a thermocouple in a tube still reads the heat from before a short pause when the heat comes back, and falls on for some minutes (a large kiln, 2 minutes of pause at 1000 C: 1001 C at the resume, 979 C
 * 150 s later, 1000 C again after 10 minutes, a guard 1 fault on a healthy kiln). Guard 1's window is therefore also measured from the lowest 60 s mean of the first SETTLE_S after the resume to its last 60 s mean
 * (means: the lowest single reading is mostly noise, and noise of 2 C let a dead element under 300 C or a stuck reading pass). The window is no longer than before, so a dead element, which goes on falling, is found in the same
 * window; a slide may pass one window. Guard 2 keeps the plain start. */
#define THERMAL_GUARD_G1_SETTLE_S 300.0f
void thermal_guard_g1_settle(thermal_guard_state_t *state)
{
    state->g1_settle_s = THERMAL_GUARD_G1_SETTLE_S;
    state->g1_settle_drop_c = state->g1_settle_now_c = 0.0f;
}

void thermal_guard_restart_windows(thermal_guard_state_t *state)
{
    state->cool_active = false; /* g4cool: the first window after a resume measures its own fall */
    state->cool_elapsed_s = 0.0f;
    state->cool_start_c = 0.0f;
    state->cool_need_c = 0.0f;
    state->cool_exempt_now = false;
    state->cool_tail = false;
    state->cool_tail_live = false;
    state->cool_s0_sum = state->cool_s1_sum = 0.0f; /* g4below: the first period after a resume holds no pre-pause samples */
    state->cool_s0_n = state->cool_s1_n = 0;
    state->g4b_slow_valid = false;
    state->g4b_fall_n = 0u;
    state->g4b_since = 255u;
    state->g4b_judged = state->g4b_cur = false;
    state->g4b_prev_rail = false;
    state->g4b_relief_ok = false;
    state->g4c_proof = state->g4c_cur = false;
    state->g4c_grace = 0u;
    state->g1_settle_s = THERMAL_GUARD_G1_SETTLE_S;
    state->g1_settle_drop_c = state->g1_settle_now_c = 0.0f;
    state->drift_in_band = false;
    state->cool_rise_prev_c = 0.0f;
    state->cool_rise_c = 0.0f;
    state->g1_proof_s = 0.0f; /* round 4: a new run, a resume or a restart owes the proof afresh */
    state->progress_window_active = false;
    state->progress_window_start_c = 0.0f;
    state->progress_window_start_sp_c = 0.0f;
    state->sp_prev_c = 0.0f;
    state->sp_mark_s = 0.0f;
    state->sp_fall_c_per_min = 0.0f;
    state->progress_window_start_lead_c = 0.0f;
    state->g1_prev_valid = false;
    state->g1_prev_meas_c = 0.0f;
    state->g1_edge_left_s = 0.0f;
    state->progress_window_jump_c = 0.0f;
    state->progress_window_jump_down_c = 0.0f;
    state->g1_up_left_s = state->g1_down_left_s = state->g1_up_c = state->g1_down_c = 0.0f;
    state->progress_window_start_edge = false;
    state->progress_window_elapsed_s = 0.0f;
    state->progress_window_min_c = 0.0f;
    state->progress_window_max_c = 0.0f;
    state->g1_rise_peak_c = state->g1_rise_ref_c = state->g1_rise_blk_sum = state->g1_rise_blk_s = 0.0f;
    state->g1_rise_ref_ok = false;
    state->progress_window_min_duty = 0.0f;
    state->progress_window_duty_s = state->progress_window_cmd_duty_s = 0.0f;
    state->progress_window_ct_s = 0.0f;
    g1ct_slope_reset(state);
    state->g2_duty_s = 0.0f;
    thermal_guard_probe_clear(state); /* G1QUICK-M4: reset-one-side: the probe and its tracker belong to the windows */
    state->g2_armed = false; /* reset-one-side: the armed second check belongs to the window above */
    state->g2_elapsed_s = 0.0f;
    state->g2_start_c = 0.0f;
    state->g2_start_sp_c = 0.0f;
    state->g2_start_lead_c = 0.0f;
    state->off_window_active = false;
    state->off_window_elapsed_s = 0.0f;
    state->runaway_baseline_c = 0.0f;
    state->g3_allow_c = 0.0f;
    state->g3_nbr_duty_s = 0.0f;
    state->g3_nbr_heat_c = 0.0f;
    state->g3_cond_s = 0.0f;
    state->g3_sp_max_c = 0.0f;
    state->runaway_baseline_lead_c = 0.0f;
    state->runaway_rate_baseline_valid = false;
    state->runaway_rate_baseline_c = 0.0f;
    state->runaway_rate_baseline_lead_c = 0.0f;
    state->runaway_rate_elapsed_s = 0.0f;
    state->runaway_prev_rate_c_per_min = 0.0f;
    state->runaway_prev_rate_valid = false;
    guard3_span_reset(state);
    state->ct_weld_s = 0.0f;
    state->g3_margin_widened = false;
    state->ct_stale_s = 0.0f;
    state->runaway_rate_settle_s = 0.0f;
    state->at_setpoint_elapsed_s = 0.0f;
    state->frozen_window_active = false;
    state->frozen_last_c = 0.0f;
    state->frozen_elapsed_s = 0.0f;
}

void thermal_guard_clear(thermal_guard_state_t *state)
{
    thermal_guard_reset(state);
}

void thermal_guard_sag_restart(thermal_guard_state_t *state)
{
    const bool frozen_on = state->frozen_window_active;
    const float frozen_c = state->frozen_last_c, frozen_s = state->frozen_elapsed_s;
    const bool put_off = state->is_tripped;
    thermal_guard_restart_windows(state);
    state->frozen_window_active = frozen_on;
    state->frozen_last_c = frozen_c;
    state->frozen_elapsed_s = frozen_s;
    state->is_tripped = false;
    state->reason = THERMAL_GUARD_TRIP_NONE;
    state->detail[0] = '\0';
    if (put_off) { state->at_setpoint_window_active = false; state->idle_elapsed_s = 0.0f; }
}

static void trip(thermal_guard_state_t *state, thermal_guard_trip_t reason, const char *fmt, ...)
{
    state->is_tripped = true;
    thermal_guard_probe_clear(state); /* G1QUICK-M4: a trip ends any probe */
    state->g1_proof_s = 0.0f;
    state->reason = reason;
    state->cool_exempt_now = false; /* a tripped zone is not "cooling slower than programmed" */
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(state->detail, sizeof(state->detail), fmt, ap);
    va_end(ap);
}

void thermal_guard_sag_trip(thermal_guard_state_t *state, float fell_c)
{
    trip(state, THERMAL_GUARD_TRIP_HEATING_FAILED, "still %.0f" UT_DELTA " down after a mains sag", (double)fell_c);
}

/* Generic "0 means not configured" substitution -- used for every
 * thermal_guard_cfg_t threshold field, not just rates, hence the name. */
static float effective_f(float cfg_val, float fallback)
{
    return (cfg_val > 0.0f) ? cfg_val : fallback;
}

static uint8_t effective_ticks(float cfg_val, uint8_t fallback)
{
    return (cfg_val > 0.0f) ? (uint8_t)cfg_val : fallback;
}

/* guard 3 CT path for one tick of a heat-off window past its first tick (shared by thermal_guard_tick and thermal_guard_ct_tick). */
static bool guard3_ct_step(thermal_guard_state_t *state, const thermal_guard_input_t *in)
{
    if (in->ct_stale) {
        /* L8: a stale tick neither counts nor resets; only a long outage resets the sustain counter. */
        state->ct_stale_s += in->dt_s;
        if (state->ct_stale_s > GUARD3_CT_STALE_RESET_S) {
            state->ct_weld_s = 0.0f;
        }
    } else {
        state->ct_stale_s = 0.0f;
        if (in->ct_evidence && isfinite(in->ct_current_a) && in->ct_current_a >= in->ct_weld_threshold_a &&
            state->off_window_elapsed_s >= GUARD3_CT_WAIT_S) {
            state->ct_weld_s += in->dt_s;
            if (state->ct_weld_s >= GUARD3_CT_SUSTAIN_S) {
                trip(state, THERMAL_GUARD_TRIP_RUNAWAY,
                     "relay is off but element current is flowing (%.1f A) -- possible welded relay",
                     (double)in->ct_current_a);
                return true;
            }
        } else {
            state->ct_weld_s = 0.0f;
        }
    }
    return false;
}

bool thermal_guard_ct_tick(thermal_guard_state_t *state, const thermal_guard_input_t *in)
{
    /* A ride-through zone is latched is_tripped / SENSOR_INVALID by the guard 6 trip that sent it into ride-through; that is the one latch this
     * tick runs through (any other trip stays final). A CT trip replaces the reason with RUNAWAY, which escalates globally. */
    if (state->is_tripped && state->reason != THERMAL_GUARD_TRIP_SENSOR_INVALID) return false;
    if (in->on_off_zone || !(in->commanded_duty <= 0.0f || in->relay_held_off)) {
        state->off_window_active = false;
        state->ct_weld_s = 0.0f;
        return false;
    }
    if (!state->off_window_active) {
        state->off_window_active = true;
        state->off_window_elapsed_s = 0.0f;
        state->runaway_baseline_c = isfinite(in->measurement_c) ? in->measurement_c : 0.0f; /* the dead reading is not a baseline */
        state->runaway_rate_settle_s = 0.0f;
        state->runaway_rate_baseline_valid = false;
        state->runaway_prev_rate_valid = false;
        guard3_span_reset(state);
        state->ct_weld_s = 0.0f;
        state->ct_stale_s = 0.0f;
        return false;
    }
    state->off_window_elapsed_s += in->dt_s;
    return guard3_ct_step(state, in);
}

static float g12_duty_frac(const thermal_guard_input_t *in)
{
    float rail = (isfinite(in->duty_rail) && in->duty_rail > 0.0f && in->duty_rail <= 1.0f) ? in->duty_rail : 1.0f;
    return isfinite(in->commanded_duty) ? fminf(in->commanded_duty / rail, 1.0f) : 0.0f;
}

/* G1FRAME: the highest 60 s mean of guard 1's window and the start it is measured from (thermal_guard.h, g1_rise_*). */
static void g1_rise_restart(thermal_guard_state_t *state, float m)
{
    state->g1_rise_peak_c = state->g1_rise_ref_c = m;
    state->g1_rise_ref_ok = false;
    state->g1_rise_blk_sum = state->g1_rise_blk_s = 0.0f;
}
static void g1_rise_tick(thermal_guard_state_t *state, const thermal_guard_input_t *in)
{
    if (!isfinite(in->measurement_c)) return;
    state->g1_rise_blk_sum += in->measurement_c * in->dt_s;
    state->g1_rise_blk_s += in->dt_s;
    if (state->g1_rise_blk_s >= 60.0f) {
        const float mean = state->g1_rise_blk_sum / state->g1_rise_blk_s;
        const float under = state->progress_window_start_c - mean; /* PAUSEFALL: 60 s means at both ends: the lowest single reading of 300 s is mostly noise (2 C of noise passed a dead element below 300 C, a sticking reading) */
        if (state->g1_settle_s > 0.0f && under > state->g1_settle_drop_c) state->g1_settle_drop_c = under;
        state->g1_settle_now_c = -under;
        if (!state->g1_rise_ref_ok) { state->g1_rise_ref_ok = true; if (mean > state->g1_rise_ref_c) state->g1_rise_ref_c = mean; }
        if (mean > state->g1_rise_peak_c) state->g1_rise_peak_c = mean;
        state->g1_rise_blk_sum = state->g1_rise_blk_s = 0.0f;
    }
}
/* G1QUICK-M4 round 6: guard 1's own window (and its minimum duty) counts what the PID asked while a probe forces the zone to its rail (g1_pid_duty > 0 only then); every other guard keeps the commanded duty. */
static float g1_win_duty(const thermal_guard_input_t *in)
{
    const float c = isfinite(in->commanded_duty) ? in->commanded_duty : 0.0f;
    if (in->g1_pid_duty > 0.0f) return in->g1_pid_duty < c ? in->g1_pid_duty : c;
    return c;
}
static float g1_win_duty_frac(const thermal_guard_input_t *in)
{
    if (!(in->g1_pid_duty > 0.0f)) return g12_duty_frac(in);
    const float rail = (isfinite(in->duty_rail) && in->duty_rail > 0.0f && in->duty_rail <= 1.0f) ? in->duty_rail : 1.0f;
    const float d = g1_win_duty(in) / rail;
    return d < 1.0f ? d : 1.0f;
}
/* Guards 1/2 judge a window only when its AVERAGE duty fraction (duty / rail, time-weighted over every tick of that guard's window) is at least
 * THERMAL_GUARD_G12_AT_RAIL_FRAC. duty_s is the sum of (duty / rail) x dt kept by the window, elapsed_s the window's length; a window with no length is not judged. */
static bool g12_window_at_rail(float duty_s, float elapsed_s)
{
    return elapsed_s > 0.0f && duty_s >= THERMAL_GUARD_G12_AT_RAIL_FRAC * elapsed_s;
}

static bool g1ct_relief_core(float duty_s, float ct_s, float sn, float st, float sy, float stt, float sty, const thermal_guard_input_t *in);
#define G1_PROBE_NOT_AT_RAIL_FRAC 0.999f /* a command at or above this fraction of the rail is at the rail */
/* G1QUICK-M4 (the below-rail probe, see THERMAL_GUARD_G1_BELOW_RAIL_K): the model hold duty as a fraction of this tick's rail; 0 = no model (the probe is off). */
static float g1_hold_frac(const thermal_guard_input_t *in)
{
    if (!(isfinite(in->model_hold_duty) && in->model_hold_duty > 0.0f && in->model_hold_duty <= 1.0f)) return 0.0f;
    float rail = (isfinite(in->duty_rail) && in->duty_rail > 0.0f && in->duty_rail <= 1.0f) ? in->duty_rail : 1.0f;
    return fminf(in->model_hold_duty / rail, 1.0f);
}
/* The duty fraction a probe window needs: K x the hold fraction, never under the floor. 0 = off (no model). */
static float g1_below_rail_thr(float hold_frac)
{
    if (!(hold_frac > 0.0f)) return 0.0f;
    float thr = THERMAL_GUARD_G1_BELOW_RAIL_K * hold_frac;
    return thr < THERMAL_GUARD_G1_BELOW_RAIL_FLOOR ? THERMAL_GUARD_G1_BELOW_RAIL_FLOOR : thr;
}
/* The window average duty fraction a_d reaches the threshold of the average hold fraction a_h and exceeds a_h; *scale = (a_d - a_h) / (1 - a_h). */
static bool g1_below_rail_scale(float duty_s, float hold_s, float elapsed_s, float *scale)
{
    if (!(elapsed_s > 0.0f)) return false;
    const float a_d = duty_s / elapsed_s, a_h = hold_s / elapsed_s;
    const float thr = g1_below_rail_thr(a_h);
    if (!(thr > 0.0f) || !(a_h < 1.0f) || !(a_d >= thr) || !(a_d > a_h)) return false;
    *scale = (a_d - a_h) / (1.0f - a_h);
    return true;
}
/* The probe tracker's own window length: the length guard 1's climbing branch uses (the error is at least E_MIN, so always the climbing branch; same overrides and floors). */
static float g1_probe_window_s(const thermal_guard_cfg_t *cfg)
{
    float window_s = effective_f(cfg->progress_window_s, effective_f(cfg->wrong_dir_window_s, PROGRESS_WINDOW_S));
    if (cfg->climb_window_floor_s > window_s) window_s = cfg->climb_window_floor_s;
    if (cfg->climb_window_floor_s <= 0.0f && cfg->progress_window_s <= 0.0f && cfg->wrong_dir_window_s > 0.0f && window_s < CLIMB_WINDOW_FLOOR_MIN_S) window_s = CLIMB_WINDOW_FLOOR_MIN_S;
    return window_s;
}
static void g1_probe_tracker_clear(thermal_guard_state_t *state)
{
    state->bq_active = false;
    state->bq_start_c = state->bq_start_sp_c = state->bq_start_lead_c = 0.0f;
    state->bq_elapsed_s = state->bq_duty_s = state->bq_hold_s = 0.0f;
}
#ifndef ESP_PLATFORM
int g1_probe_starts;
#endif
void thermal_guard_probe_clear(thermal_guard_state_t *state)
{
    state->g1_probe = false;
    state->g1_probe_new = false;
    state->g1_pr_start_c = state->g1_pr_start_lead_c = state->g1_pr_elapsed_s = 0.0f;
    state->g1_pr_w_start_c = state->g1_pr_w_lead_c = state->g1_pr_w_elapsed_s = 0.0f;
    state->g1_pr_duty_s = state->g1_pr_min_duty = state->g1_pr_ct_s = 0.0f;
    state->g1_pr_sn = state->g1_pr_st = state->g1_pr_sy = state->g1_pr_stt = state->g1_pr_sty = 0.0f;
    g1_probe_tracker_clear(state);
}
/* A probe starts: its own rise tracker and its OWN guard 1 window (round 5). Guard 1's window and the second check are not touched: the probe never discards guard 1's evidence. */
static void g1_probe_begin(thermal_guard_state_t *state, const thermal_guard_input_t *in, float lead_c)
{
    g1_probe_tracker_clear(state);
    state->g1_probe = true;
    state->g1_probe_new = true;
    state->g1_pr_start_c = state->g1_pr_w_start_c = in->measurement_c;
    state->g1_pr_start_lead_c = state->g1_pr_w_lead_c = lead_c;
    state->g1_pr_elapsed_s = state->g1_pr_w_elapsed_s = 0.0f;
    state->g1_pr_duty_s = state->g1_pr_ct_s = 0.0f;
    state->g1_pr_min_duty = 1.0f; /* round 6: the probe window is judged at the rail it forces; the PID duty from before the override must not deny the 0.2 C/min relief */
    state->g1_pr_sn = state->g1_pr_st = state->g1_pr_sy = state->g1_pr_stt = state->g1_pr_sty = 0.0f;
#ifndef ESP_PLATFORM
    g1_probe_starts++;
#endif
}
/* The probe's own window, one tick (the same sums guard 1's window keeps: duty seconds, minimum duty, CT seconds, least-squares slope sums). */
static void g1_probe_win_tick(thermal_guard_state_t *state, const thermal_guard_input_t *in)
{
    state->g1_pr_elapsed_s += in->dt_s;
    state->g1_pr_w_elapsed_s += in->dt_s;
    state->g1_pr_duty_s += g12_duty_frac(in) * in->dt_s;
    const float d_now = isfinite(in->commanded_duty) ? in->commanded_duty : 0.0f;
    if (d_now < state->g1_pr_min_duty) state->g1_pr_min_duty = d_now;
    const float thr = in->ct_g4_threshold_a;
    if (in->ct_evidence && isfinite(in->ct_current_a) && isfinite(thr) && thr > 0.0f && in->ct_current_a >= thr) state->g1_pr_ct_s += in->dt_s;
    if (isfinite(in->measurement_c)) {
        const float t = state->g1_pr_w_elapsed_s / 60.0f, y = in->measurement_c - state->g1_pr_w_start_c;
        state->g1_pr_sn += 1.0f, state->g1_pr_st += t, state->g1_pr_sy += y, state->g1_pr_stt += t * t, state->g1_pr_sty += t * y;
    }
}
/* The probe's own window is complete: the same verdict guard 1 gives a climbing window (the rise requirement at the zone's rate, the 0.6 relief, the CT relief, the at-rail average), on the probe's own anchor. true = heating failed. */
static bool g1_probe_win_fails(const thermal_guard_state_t *state, const thermal_guard_input_t *in, float lead_c, float rate_cfg, float *delta_o, float *expected_o)
{
    float delta = in->measurement_c - state->g1_pr_w_start_c;
    const float delta_comp = delta + (lead_c - state->g1_pr_w_lead_c);
    if (delta_comp < delta) delta = delta_comp;
    const float elapsed_min = state->g1_pr_w_elapsed_s / 60.0f;
    float rate = rate_cfg;
    if (in->slow_climb_ok && in->commanded_duty >= THERMAL_GUARD_SLOW_CLIMB_DUTY_MIN && in->measurement_c >= THERMAL_GUARD_SLOW_CLIMB_MIN_C && rate > THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN)
        rate = THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN;
    const float expected = rate * elapsed_min;
    *delta_o = delta;
    *expected_o = expected;
    const bool relief = state->g1_pr_min_duty >= THERMAL_GUARD_G1_RELIEF_DUTY_MIN && (delta / elapsed_min) >= THERMAL_GUARD_G1_RELIEF_RATE_C_PER_MIN;
    return delta < expected && !relief && g12_window_at_rail(state->g1_pr_duty_s, state->g1_pr_w_elapsed_s) && !in->finish_short && !in->g1_defer &&
           !g1ct_relief_core(state->g1_pr_duty_s, state->g1_pr_ct_s, state->g1_pr_sn, state->g1_pr_st, state->g1_pr_sy, state->g1_pr_stt, state->g1_pr_sty, in);
}
/* Called once per tick after guard 1/2 did not trip. The tracker never trips; a running probe's own window can (heating failed, the at-rail rule). */
static bool g1_probe_tick(thermal_guard_state_t *state, const thermal_guard_cfg_t *cfg, const thermal_guard_input_t *in, float lead_c, float rate_cfg)
{
    const float off = isfinite(in->cal_offset_c) ? in->cal_offset_c : 0.0f;
    const float err = in->setpoint_c - (in->measurement_c + off); /* the control error: the calibrated reading the PID uses */
    const float hf = g1_hold_frac(in);
    const float thr = g1_below_rail_thr(hf);
    const bool eligible = !in->on_off_zone && !in->sp_cooling && thr > 0.0f && isfinite(err) && err >= THERMAL_GUARD_G1_BELOW_RAIL_E_MIN_C;
    if (state->g1_proof_s > 0.0f) {
        state->g1_proof_s -= in->dt_s;
        if (!(state->g1_proof_s > 0.0f) || in->sp_cooling) state->g1_proof_s = 0.0f;
    }
    if (state->g1_probe) { /* running: ends when the control error falls under E_MIN, heat is not commanded, the schedule cools, the model goes away, guard 1 defers or the run finishes short, the zone may not be probed (relay load cap, heat block), or two guard windows have passed */
        g1_probe_win_tick(state, in);
        const float pw = g1_probe_window_s(cfg);
        const bool ended = !eligible || !(in->commanded_duty > 0.0f) || in->g1_defer || in->finish_short || !in->g1_probe_ok;
        if (!ended && state->g1_pr_w_elapsed_s >= pw) { /* the probe's own window is complete: judged at the rail like guard 1's own, whichever trips first ends it */
            float delta = 0.0f, expected = 0.0f;
            if (g1_probe_win_fails(state, in, lead_c, rate_cfg, &delta, &expected)) {
                trip(state, THERMAL_GUARD_TRIP_HEATING_FAILED, "heating but rose only %.2f" UT_DELTA " in %.1fmin (need >=%.2f" UT_DELTA ")", (double)delta, (double)(state->g1_pr_w_elapsed_s / 60.0f), (double)expected);
                return true;
            }
            state->g1_pr_w_start_c = in->measurement_c;
            state->g1_pr_w_lead_c = lead_c;
            state->g1_pr_w_elapsed_s = 0.0f;
            state->g1_pr_duty_s = state->g1_pr_ct_s = 0.0f;
            state->g1_pr_min_duty = isfinite(in->commanded_duty) ? in->commanded_duty : 0.0f;
            state->g1_pr_sn = state->g1_pr_st = state->g1_pr_sy = state->g1_pr_stt = state->g1_pr_sty = 0.0f;
        }
        if (ended || state->g1_pr_elapsed_s >= 2.0f * pw) {
            if (ended && isfinite(err) && err < THERMAL_GUARD_G1_BELOW_RAIL_E_MIN_C && in->commanded_duty > 0.0f && !in->sp_cooling && !in->on_off_zone && !in->g1_defer && !in->finish_short && in->g1_probe_ok) {
                /* ended because the control error fell under E_MIN: ALIVE if the reading rose the at-rail requirement for the probe's length and at least ALIVE_MIN_C */
                float delta = in->measurement_c - state->g1_pr_start_c;
                const float delta_comp = delta + (lead_c - state->g1_pr_start_lead_c);
                if (delta_comp < delta) delta = delta_comp;
                float rate = rate_cfg;
                if (in->slow_climb_ok && in->commanded_duty >= THERMAL_GUARD_SLOW_CLIMB_DUTY_MIN && in->measurement_c >= THERMAL_GUARD_SLOW_CLIMB_MIN_C && rate > THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN)
                    rate = THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN;
                float need = rate * (state->g1_pr_elapsed_s / 60.0f);
                if (need < THERMAL_GUARD_G1_PROBE_ALIVE_MIN_C) need = THERMAL_GUARD_G1_PROBE_ALIVE_MIN_C;
                if (delta >= need) state->g1_proof_s = THERMAL_GUARD_G1_PROBE_ALIVE_HOLD_S;
            }
            thermal_guard_probe_clear(state);
            /* round 6: guard 1's own window is fed the PID duty during a probe, so it is kept when the probe ends */
            state->g2_armed = false;
        }
        return false;
    }
    if (!eligible || !(g12_duty_frac(in) >= thr)) {
        g1_probe_tracker_clear(state);
        return false;
    }
    if (in->g1_held_by_peer) return false; /* another zone holds the schedule: pause, neither count nor judge */
    if (!state->bq_active) {
        state->bq_active = true;
        state->bq_start_c = in->measurement_c;
        state->bq_start_sp_c = in->setpoint_c;
        state->bq_start_lead_c = lead_c;
        state->bq_elapsed_s = state->bq_duty_s = state->bq_hold_s = 0.0f;
        return false;
    }
    state->bq_elapsed_s += in->dt_s;
    state->bq_duty_s += g12_duty_frac(in) * in->dt_s;
    state->bq_hold_s += hf * in->dt_s;
    if (state->bq_elapsed_s < g1_probe_window_s(cfg)) return false;
    /* the window is complete: judge it, then slide to a fresh one */
    float delta = in->measurement_c - state->bq_start_c;
    const float delta_comp = delta + (lead_c - state->bq_start_lead_c);
    if (delta_comp < delta) delta = delta_comp;
    const float elapsed_min = state->bq_elapsed_s / 60.0f;
    float scale = 1.0f;
    bool request = false;
    if (!g12_window_at_rail(state->bq_duty_s, state->bq_elapsed_s) && /* a window at the rail is guard 1's own */
        g1_below_rail_scale(state->bq_duty_s, state->bq_hold_s, state->bq_elapsed_s, &scale) &&
        in->g1_probe_ok && g12_duty_frac(in) < G1_PROBE_NOT_AT_RAIL_FRAC && /* a zone already commanded at its rail gains nothing from a probe; one the load cap or a heat block holds back would judge commanded, not delivered, heat */
        !in->finish_short && !in->g1_defer) {
        float rate = rate_cfg;
        if (in->slow_climb_ok && in->commanded_duty >= THERMAL_GUARD_SLOW_CLIMB_DUTY_MIN && in->measurement_c >= THERMAL_GUARD_SLOW_CLIMB_MIN_C && rate > THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN)
            rate = THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN;
        float expected = rate * elapsed_min * scale;
        const float cap = (state->bq_start_sp_c - state->bq_start_c) - effective_f(cfg->progress_band_c, PROGRESS_BAND_C);
        if (cap < expected) expected = cap;
        request = expected >= THERMAL_GUARD_G1_BELOW_RAIL_MIN_CLIMB_C && delta < expected;
    }
    if (request) {
        g1_probe_begin(state, in, lead_c); /* guard 1's own window keeps running untouched beside the probe's own */
        return false;
    }
    state->bq_start_c = in->measurement_c;
    state->bq_start_sp_c = in->setpoint_c;
    state->bq_start_lead_c = lead_c;
    state->bq_elapsed_s = state->bq_duty_s = state->bq_hold_s = 0.0f;
    return false;
}

/* g1ct (docs/sim/G1SLOW_STUDY.md): guard 1 must not abort a healthy slow kiln. A window whose element carried current and that has a comparable peer zone is a weak kiln (the
 * owner's finish-short case), not a failed element. Evidence is the zone's own CT against the ABSOLUTE floor ct_g4_threshold_a (never a ratio of a stored normal current, never the Pico's
 * i_present): a fresh, calibrated, unshared sensor read at or above it for at least THERMAL_GUARD_G1CT_ON_FRAC of the window's rail-normalised duty seconds. A zone with no usable CT, a
 * dead or open element, an open relay or K4 reads no current and keeps today's rule. Corroboration is the EA-11 cross-check applied to guard 1: another valid, comparable (not on/off) zone within
 * THERMAL_GUARD_G1CT_PEER_C of this reading, so a lone low reading (a slipped or frozen thermocouple while the element runs) and a single zone kiln still trip.
 * Three gates narrow it (docs/sim/G1SLOW_STUDY.md section 9): G-T the reading is at least 600 C (a thermocouple pulled out at the start never gets relief), G-F the window's least-squares slope is at least -0.5 C/min (running sums in the guard state), G-P no valid comparable peer reads 8 C or more above its OWN effective setpoint (an over-firing neighbour). */
#define THERMAL_GUARD_G1CT_ON_FRAC 0.5f
#define THERMAL_GUARD_G1CT_PEER_C 35.0f
#define THERMAL_GUARD_G1CT_BETWEEN_PEER_C 50.0f
#define THERMAL_GUARD_G1CT_MIN_C 600.0f
#define THERMAL_GUARD_G1CT_MIN_SLOPE_C_PER_MIN (-0.5f)
#define THERMAL_GUARD_G1CT_PEER_OVER_C 8.0f
#if defined(_MSC_VER)
#define G1CT_NOINLINE
#else
#define G1CT_NOINLINE __attribute__((noinline))
#endif
/* Leaf helpers (no locals beyond the loop index): the executor stack budget has no room for a bigger thermal_guard_tick frame. */
static G1CT_NOINLINE void g1ct_tick(thermal_guard_state_t *state, const thermal_guard_input_t *in)
{
    /* L2: ONLY the absolute guard 4 floor counts. ct_weld_threshold_a can be derived from a stored normal current (a ratio, owner rule): no absolute floor, no relief. */
    const float thr = in->ct_g4_threshold_a;
    if (in->ct_evidence && isfinite(in->ct_current_a) && isfinite(thr) && thr > 0.0f && in->ct_current_a >= thr) state->progress_window_ct_s += in->dt_s;
    if (isfinite(in->measurement_c)) { /* G-F sums: t in minutes from the window start, y relative to the window's first reading */
        const float t = state->progress_window_elapsed_s / 60.0f, y = in->measurement_c - state->progress_window_start_c;
        state->g1s_n += 1.0f, state->g1s_t += t, state->g1s_y += y, state->g1s_tt += t * t, state->g1s_ty += t * y;
    }
}
/* G-F: least-squares slope of the window's reading in C per minute from the running sums; false (deny) when there are too few samples to define one. */
static G1CT_NOINLINE bool g1ct_slope_ok(float sn, float st, float sy, float stt, float sty)
{
    const float den = sn * stt - st * st;
    if (!(den > 1.0e-6f)) return false;
    return (sn * sty - st * sy) / den >= THERMAL_GUARD_G1CT_MIN_SLOPE_C_PER_MIN;
}
static G1CT_NOINLINE bool g1ct_not_falling(const thermal_guard_state_t *s)
{
    return g1ct_slope_ok(s->g1s_n, s->g1s_t, s->g1s_y, s->g1s_tt, s->g1s_ty);
}
/* G1PEER (docs/sim/G1SLOW_STUDY.md section 12): a zone whose reading lies between the readings of two valid, non-exempt, non-ride-through peers (peer_ok already drops ride-through,
 * peer_is_on_off the exempt) is not a lone outlier; it is corroborated when the nearer of them is within THERMAL_GUARD_G1CT_BETWEEN_PEER_C. Fails closed: with fewer than two such peers lo == hi (or empty) and only an exact match would pass, which the 35 C rule already covers. */
static G1CT_NOINLINE bool g1ct_between(const thermal_guard_input_t *in)
{
    float lo = 1.0e9f, hi = -1.0e9f, nearest = 1.0e9f;
    for (uint8_t i = 0; i < in->peer_count; i++) {
        if (i == in->peer_index_self || !in->peer_ok[i] || !isfinite(in->peer_c[i])) continue;
        if (in->peer_is_on_off && in->peer_is_on_off[i]) continue;
        if (in->peer_c[i] < lo) lo = in->peer_c[i];
        if (in->peer_c[i] > hi) hi = in->peer_c[i];
        const float d = fabsf(in->peer_c[i] - in->measurement_c);
        if (d < nearest) nearest = d;
    }
    return in->measurement_c >= lo && in->measurement_c <= hi && nearest <= THERMAL_GUARD_G1CT_BETWEEN_PEER_C;
}
/* The relief rule on a window's own sums: guard 1's window (g1ct_relief) and the probe's own window (round 5) share it. */
static G1CT_NOINLINE bool g1ct_relief_core(float duty_s, float ct_s, float sn, float st, float sy, float stt, float sty, const thermal_guard_input_t *in)
{
    if (in->g1_peers_low) return false; /* NOCTHOT H1: the kiln is not at its limit, only this zone lags */
    /* L1: progress_window_ct_s counts wall seconds, progress_window_duty_s is rail-normalised: a zone whose duty rail is below 2 x THERMAL_GUARD_G1CT_ON_FRAC never reaches half and gets no relief (fails safe). */
    if (!(duty_s > 0.0f) || !(in->g1_no_ct || ct_s >= THERMAL_GUARD_G1CT_ON_FRAC * duty_s)) return false; /* NOCTHOT: a zone that never had a current sample skips only this clause */
    if (!in->peer_c || !in->peer_ok || !isfinite(in->measurement_c)) return false;
    if (!(in->measurement_c >= THERMAL_GUARD_G1CT_MIN_C)) return false; /* G-T: a thermocouple pulled out at the start never gets relief */
    if (!g1ct_slope_ok(sn, st, sy, stt, sty)) return false; /* G-F: not falling over the window */
    if (in->g1_alone_ok) return true; /* TCTWO-ALONE: no peer is left, the zone's own plateau history stands in for it */
    bool corroborated = false;
    for (uint8_t i = 0; i < in->peer_count; i++) {
        if (i == in->peer_index_self || !in->peer_ok[i] || !isfinite(in->peer_c[i])) continue;
        if (in->peer_is_on_off && in->peer_is_on_off[i]) continue;
        if (fabsf(in->peer_c[i] - in->measurement_c) <= THERMAL_GUARD_G1CT_PEER_C) corroborated = true;
        /* G-P: a peer over its OWN effective setpoint (lead back-off and weak release included) is over-fired: this zone's low reading is not a weak kiln */
        if (in->peer_setpoint_c && isfinite(in->peer_setpoint_c[i]) && in->peer_setpoint_c[i] > 0.0f && in->peer_c[i] >= in->peer_setpoint_c[i] + THERMAL_GUARD_G1CT_PEER_OVER_C) return false;
    }
    return corroborated || g1ct_between(in);
}
static G1CT_NOINLINE bool g1ct_relief(const thermal_guard_state_t *state, const thermal_guard_input_t *in)
{
    return g1ct_relief_core(state->progress_window_duty_s, state->progress_window_ct_s, state->g1s_n, state->g1s_t, state->g1s_y, state->g1s_tt, state->g1s_ty, in);
}

bool thermal_guard_g1_window_not_falling(const thermal_guard_state_t *state)
{
    return state != NULL && g1ct_not_falling(state);
}

/* PAUSELIM: the allowance's own bookkeeping, every tick inside and outside the band: its 6 h are time since the resume. Calibrated readings (the reference is one). It is spent when the zone is back at its reading
 * before the pause, but not in the first THERMAL_GUARD_G4R_SETTLE_S: a pause of seconds costs less than 3 C at first and the sag follows 10 minutes later. */
static void g4r_tick(thermal_guard_state_t *state, const thermal_guard_input_t *in)
{
    if (!(state->g4r_left_s > 0.0f)) return;
    state->g4r_left_s -= in->dt_s;
    if (!isfinite(in->measurement_c)) return;
    const float m = in->measurement_c + (isfinite(in->cal_offset_c) ? in->cal_offset_c : 0.0f);
    if (isnan(state->g4r_floor_c) && state->g4r_ref_c - m > THERMAL_GUARD_G4R_MAX_FALL_C) { state->g4r_left_s = 0.0f; return; } /* cooled far: the setpoint step back covers it */
    state->g4r_floor_c = fmaxf(state->g4r_floor_c, m - THERMAL_GUARD_G4R_BELOW_C); /* follows the highest reading since the resume (NaN: the first one) */
    /* spent inside the band only: a zone that ran 27 to 30 C under its setpoint before the pause is still outside the band at 3 C under its old reading, with a drift clock of up to 10 minutes: it would trip on this tick. */
    if (m >= state->g4r_ref_c - 3.0f && (state->drift_in_band || m >= state->g4r_ref_c) && state->g4r_left_s <= THERMAL_GUARD_G4R_MAX_S - THERMAL_GUARD_G4R_SETTLE_S) state->g4r_left_s = 0.0f;
}

bool thermal_guard_tick(thermal_guard_state_t *state, const thermal_guard_cfg_t *cfg,
                        const thermal_guard_input_t *in)
{
    if (state->is_tripped) {
        return false; /* already latched -- caller should have stopped driving anyway */
    }
    /* TC sheath lead (zone tc_sheath_tau_s > 0): compensated minus raw
     * reading. Non-finite reads as 0 so a bad estimate can never mask a raw
     * trip. 0 (every zone without a tube) leaves every guard byte-identical. */
    const float lead_c = isfinite(in->lead_c) ? in->lead_c : 0.0f;
    if (state->g1_settle_s > 0.0f) state->g1_settle_s -= in->dt_s; /* PAUSEFALL: time since the resume, also while no window is open: a window that opens later gets no credit */
    /* ONEZONE-G1 (B): a heater edge steps the thermocouple reading by 5 to 15 C in one tick and the reading keeps the new level while the relay keeps its state (the owner kiln's top thermocouple does this; docs/sim/TCNOISE_STUDY.md).
     * A kiln never moves that far in one tick. The one-tick jumps from THERMAL_GUARD_G1_EDGE_C up to THERMAL_GUARD_G1_EDGE_MAX_C are summed over the open guard 1 / 2 window; a net fall is given back, at most the largest single step down (the window judges the kiln,
     * not the relay's state at its two ends), and the sheath lead, which differentiates the step into a pulse, earns no credit within THERMAL_GUARD_G1_EDGE_MEMORY_S of an edge. Bigger jumps (a pulled or detached thermocouple) are
     * not taken out. A reading that never jumps by PAIR_C in one tick (every noise-free run) is untouched; noise of 3 C peak to peak reaches PAIR_C, so it can earn the arrival allowance (up to 3 C) below. Every zone of every kiln, not one-zone kilns only. */
    if (isfinite(in->measurement_c) && isfinite(in->dt_s) && in->dt_s > 0.0f) {
        if (state->g1_edge_left_s > 0.0f) state->g1_edge_left_s -= in->dt_s;
        if (state->g1_up_left_s > 0.0f && (state->g1_up_left_s -= in->dt_s) <= 0.0f) state->g1_up_c = 0.0f; /* a step whose memory ran out counts 0 */
        if (state->g1_down_left_s > 0.0f && (state->g1_down_left_s -= in->dt_s) <= 0.0f) state->g1_down_c = 0.0f;
        if (state->g1_prev_valid) {
            const float jump_c = in->measurement_c - state->g1_prev_meas_c;
            const float tick_s = in->dt_s > 1.0f ? in->dt_s : 1.0f; /* the sizes are per second: a slower tick (host tests step 10 s) moves the reading further without any edge */
            if (fabsf(jump_c) >= THERMAL_GUARD_G1_PAIR_C * tick_s && fabsf(jump_c) <= THERMAL_GUARD_G1_EDGE_MAX_C * tick_s) { /* the pair memory: a smaller jump than an edge counts, a heater edge is often split over two ticks */
                if (jump_c > 0.0f) { state->g1_up_left_s = THERMAL_GUARD_G1_EDGE_MEMORY_S; state->g1_up_c = jump_c; }
                else { state->g1_down_left_s = THERMAL_GUARD_G1_EDGE_MEMORY_S; state->g1_down_c = -jump_c; }
            }
            if (-jump_c > THERMAL_GUARD_G1_EDGE_MAX_C * tick_s) { /* G1FRAME: a slipped or pulled thermocouple: what the window had risen before the drop is no proof any more */
                state->g1_rise_peak_c = in->measurement_c;
                state->g1_rise_blk_sum = state->g1_rise_blk_s = 0.0f;
            }
            if (fabsf(jump_c) >= THERMAL_GUARD_G1_EDGE_C * tick_s) {
                state->g1_edge_left_s = THERMAL_GUARD_G1_EDGE_MEMORY_S;
                if (fabsf(jump_c) <= THERMAL_GUARD_G1_EDGE_MAX_C * tick_s) {
                    state->progress_window_jump_c += jump_c;
                    if (-jump_c > state->progress_window_jump_down_c) state->progress_window_jump_down_c = -jump_c;
                }
            }
        }
        state->g1_prev_meas_c = in->measurement_c;
        state->g1_prev_valid = true;
    } else {
        state->g1_prev_valid = false;
    }

    /* Guard 4's arming backstop -- see thermal_guard_state_t.idle_elapsed_s's
     * doc comment. Accumulated ahead of every other guard (including the
     * sensor-invalid early return below) whenever this tick is NOT actively
     * demanding heat, so a run that spends its opening ticks with a bad
     * reading (commanded_duty would ordinarily be 0 then anyway) still ages
     * toward arming once readings resume. */
    if (g1_win_duty(in) < effective_f(cfg->progress_duty_min, PROGRESS_DUTY_MIN)) { /* round 6: the PID duty under a probe's forced rail, so a probe does not pause the arming clock */
        state->idle_elapsed_s += in->dt_s;
    }

    /* --- Guard 6: sensor validity, debounced ------------------------------
     * TODO.md 10.8: in->sensor_ok is the caller's combined verdict across
     * every thermocouple channel assigned to this zone (thermo_combine.c),
     * not necessarily one channel -- see thermal_guard_input_t's doc comment.
     * No change needed here: this guard was always just consuming whatever
     * bool the caller decided "the reading" was trustworthy. */
    if (!in->sensor_ok) {
        state->sensor_fault_streak++;
        if (state->sensor_fault_streak >= effective_ticks(cfg->sensor_fault_debounce_ticks, SENSOR_FAULT_DEBOUNCE_TICKS)) {
            trip(state, THERMAL_GUARD_TRIP_SENSOR_INVALID,
                 "sensor invalid for %u consecutive reads", (unsigned)state->sensor_fault_streak);
            return true;
        }
        /* A bad read also can't feed any window below with a real number --
         * skip the rest of this tick's checks rather than reasoning about a
         * value that isn't trustworthy. */
        /* G3NOISE: the skipped tick adds no time to the rate window, so a window or span across it would overstate the slope: an invalid sample inside the span restarts it
         * (history and the current window, which re-baselines on the next live tick), so a momentary drop only delays a rate verdict and never makes one. A held tick does not need
         * this: it is never a window end point (tcdrop M1) and its time is counted. */
        guard3_span_reset(state);
        state->runaway_rate_baseline_valid = false;
        state->runaway_prev_rate_valid = false;
        return false;
    }
    state->sensor_fault_streak = 0;

    /* --- Guard 5: absolute limits, immediate, no debounce ------------------ */
    /* TC sheath lead (lead_c, see thermal_guard_input_t): the higher of the
     * raw reading and raw + lead. A negative lead (cooling) never lowers the
     * value checked, so this can only trip earlier than raw alone. */
    float max_check_c = in->measurement_c + (lead_c > 0.0f ? lead_c : 0.0f);
    if (cfg->max_temp_c > 0.0f && max_check_c >= cfg->max_temp_c) {
        trip(state, THERMAL_GUARD_TRIP_MAX_TEMP, "%.1f" UT_ABS " >= Max temp %.1f" UT_ABS, (double)max_check_c,
             (double)cfg->max_temp_c);
        return true;
    }
    if (in->measurement_c <= cfg->min_temp_c) {
        trip(state, THERMAL_GUARD_TRIP_MIN_TEMP, "%.1f" UT_ABS " <= Min temp %.1f" UT_ABS, (double)in->measurement_c,
             (double)cfg->min_temp_c);
        return true;
    }

    /* --- Guard 7: frozen sensor -------------------------------------------- */
    /* A "stuck" reading must be compared with a tolerance band, not bit-exact
     * equality: a live MAX31856 in K-type has ~0.0078C ADC resolution but
     * dithers by 0.01-0.1C read-to-read from thermal/electrical noise even
     * while the junction is genuinely steady. Bit-exact comparison meant this
     * guard's window reset almost every tick on real hardware and the 120s
     * window never completed -- confirmed on the bench: readings moved every
     * single second for 6 minutes straight. See FROZEN_EPS_C's own comment
     * above for the exact value and why. */
    if (in->reading_held || (in->relay_held_off && in->measurement_c < FROZEN_PAUSE_MAX_C)) {
        /* tcdrop L5: a held value is constant by construction: the frozen timer neither advances nor restarts on it. A duty below the minimum on-time closed no relay in this window: no heat, so an unchanged reading proves nothing on a cold kiln (cold start of a bootstrap autotune, ATWIN); a warm kiln without heat cools, there an unchanged reading is a frozen thermocouple */
    } else if (in->commanded_duty > 0.0f) {
        if (!state->frozen_window_active || fabsf(in->measurement_c - state->frozen_last_c) > effective_f(cfg->frozen_eps_c, FROZEN_EPS_C)) {
            state->frozen_window_active = true;
            state->frozen_last_c = in->measurement_c;
            state->frozen_elapsed_s = 0.0f;
        } else {
            state->frozen_elapsed_s += in->dt_s;
            if (state->frozen_elapsed_s >= effective_f(cfg->frozen_window_s, FROZEN_WINDOW_S)) {
                trip(state, THERMAL_GUARD_TRIP_FROZEN, "reading unchanged at %.1f" UT_ABS " for %.0fs while duty > 0",
                     (double)in->measurement_c, (double)state->frozen_elapsed_s);
                return true;
            }
        }
    } else {
        state->frozen_window_active = false;
    }

    float rate_cfg = effective_f(cfg->sanity_rate_c_per_min, THERMAL_GUARD_DEFAULT_SANITY_RATE_C_PER_MIN);

    /* --- Guards 1 & 2: heating-failed / wrong-direction --------------------
     * Both share one rolling window over "duty is at/above the progress
     * threshold" periods; which guard applies depends on which way the
     * error points.
     *
     * ON_OFF_ZONE.md sec 1: disabled entirely for an on/off zone. A
     * correctly working vent commands duty 1.0 for hours and produces no
     * rise at all (often a fall) -- guard 1's whole trip condition ("duty
     * high, temperature flat") is also a healthy vent's normal operating
     * signature, and guard 2 would trip immediately on the falling-while-
     * commanded-on case that IS the intended use. Nothing about either
     * guard's own logic can tell the two apart; not running them is the
     * only correct fix. */
    if (in->on_off_zone) {
        state->progress_window_active = false;
        state->g2_armed = false;
    } else if (g1_win_duty(in) >= effective_f(cfg->progress_duty_min, PROGRESS_DUTY_MIN)) { /* round 6: the window is open while the duty it counts (the PID duty under a probe) is at least the minimum, exactly as without a probe */
        float error = in->setpoint_c - in->measurement_c;
        if (!state->progress_window_active) {
            state->progress_window_active = true;
            state->progress_window_start_c = in->measurement_c;
            state->progress_window_start_lead_c = lead_c;
            state->progress_window_start_edge = state->g1_edge_left_s > 0.0f;
            state->progress_window_jump_c = 0.0f;
            state->progress_window_jump_down_c = 0.0f;
            state->progress_window_elapsed_s = 0.0f;
            state->progress_window_min_c = in->measurement_c;
            state->progress_window_max_c = in->measurement_c;
            state->g1_settle_drop_c = state->g1_settle_now_c = 0.0f;
            g1_rise_restart(state, in->measurement_c);
            state->progress_window_start_sp_c = in->setpoint_c;
            state->sp_prev_c = in->setpoint_c;
            state->sp_mark_s = 0.0f;
            state->sp_fall_c_per_min = 0.0f;
            state->progress_window_min_duty = g1_win_duty(in);
            state->progress_window_duty_s = state->progress_window_cmd_duty_s = 0.0f;
            state->progress_window_ct_s = 0.0f;
            g1ct_slope_reset(state);
            state->g2_armed = false;
        } else {
            state->progress_window_elapsed_s += in->dt_s;
            state->progress_window_duty_s += g1_win_duty_frac(in) * in->dt_s;
            state->progress_window_cmd_duty_s += g12_duty_frac(in) * in->dt_s;
            g1ct_tick(state, in);
            /* the setpoint's fall as a 60 s BLOCK rate (not per tick: a laggard-following setpoint jitters by a few hundredths of a C per tick) */
            state->sp_mark_s += in->dt_s;
            if (state->sp_mark_s >= 60.0f) {
                state->sp_fall_c_per_min = (state->sp_prev_c - in->setpoint_c) * 60.0f / state->sp_mark_s;
                state->sp_prev_c = in->setpoint_c;
                state->sp_mark_s = 0.0f;
            }
            {
                float d_now = g1_win_duty(in);
                if (d_now < state->progress_window_min_duty) {
                    state->progress_window_min_duty = d_now;
                }
            }
            if (in->measurement_c < state->progress_window_min_c) {
                state->progress_window_min_c = in->measurement_c;
            }
            if (in->measurement_c > state->progress_window_max_c) {
                state->progress_window_max_c = in->measurement_c;
            }
            g1_rise_tick(state, in);
            if (in->relay_min_swing_c > 0.0f) {
                /* --- Relay-cycling discriminator (guards 1/2, RELAY mode) ---
                 * See thermal_guard_input_t.relay_min_swing_c for the full
                 * reasoning: direction is meaningless mid-cycle, so this
                 * checks amplitude instead. Window length reuses guard 1's
                 * own PROGRESS_WINDOW_S default (300s) rather than guard 2's
                 * shorter WRONG_DIR_WINDOW_S (120s) -- a relay run's period
                 * (dead time both directions plus the hysteresis crossing)
                 * can comfortably exceed 120s on a slow zone, and this check
                 * has no "climbing" branch to fall back to a longer window
                 * for the way guard 1 used to. wrong_dir_window_s still wins
                 * if an operator has actually configured it, same override
                 * rule as the directional path below. */
                float window_s = effective_f(cfg->wrong_dir_window_s, PROGRESS_WINDOW_S);
                /* 2026-09-10 opus review finding B (narrower half): this
                 * branch is the same guard-1-family "must show enough
                 * response in a bounded window" check as the directional
                 * path below, and takes the same operator wrong_dir_window_s
                 * override -- but never applied climb_window_floor_s, so a
                 * relay-method autotune on a slow zone (relay_min_swing_c is
                 * only non-zero during that method, per this field's own
                 * doc comment) could evaluate a 300s-or-operator-configured
                 * window against a plant whose own dead_time_s+tau_s is
                 * longer than that, undercounting how long a healthy slow
                 * zone legitimately takes to show a full swing. Same "only
                 * ever lengthens window_s" rule as the directional branch's
                 * own fix: a zone with no model, or a window already longer
                 * than the derived floor, sees byte-identical behaviour. */
                if (cfg->climb_window_floor_s > window_s) {
                    window_s = cfg->climb_window_floor_s;
                }
                if (state->progress_window_elapsed_s >= window_s) {
                    float swing = state->progress_window_max_c - state->progress_window_min_c;
                    if (swing < in->relay_min_swing_c) {
                        float elapsed_min = state->progress_window_elapsed_s / 60.0f;
                        trip(state, THERMAL_GUARD_TRIP_RELAY_STALLED,
                             "relay cycling but only %.2f" UT_DELTA " swing in %.1fmin (need %.2f" UT_DELTA "): "
                             "element may be dead", (double)swing, (double)elapsed_min,
                             (double)in->relay_min_swing_c);
                        return true;
                    }
                    state->progress_window_start_c = in->measurement_c;
                    state->progress_window_start_sp_c = in->setpoint_c;
                    state->progress_window_start_lead_c = lead_c;
                    state->progress_window_start_edge = state->g1_edge_left_s > 0.0f;
                    state->progress_window_jump_c = 0.0f;
                    state->progress_window_jump_down_c = 0.0f;
                    state->progress_window_elapsed_s = 0.0f;
                    state->progress_window_duty_s = state->progress_window_cmd_duty_s = 0.0f;
                    state->progress_window_ct_s = 0.0f;
                    g1ct_slope_reset(state);
                    state->progress_window_min_c = in->measurement_c;
                    state->progress_window_max_c = in->measurement_c;
                }
            } else {
                /* wrong_dir_window_s is exposed to operators (Settings > Zones) as
                 * "how long heat may be commanded without the temperature
                 * responding" -- that description covers BOTH branches below, not
                 * just the falling-while-heating case its name suggests. Applying
                 * it only to the error<=0 branch left guard 1 (the case that
                 * actually matters when a heating element dies) stuck on the
                 * hardcoded PROGRESS_WINDOW_S with no per-zone override at all --
                 * confirmed on the bench: a dead element was only caught after a
                 * fixed 5 minutes regardless of the operator's configured 60s.
                 * Use the same effective_f() substitution for both branches so
                 * the field means what its UI label says. Each branch keeps its
                 * OWN pre-existing fallback (PROGRESS_WINDOW_S=300s for guard 1,
                 * WRONG_DIR_WINDOW_S=120s for guard 2) so an unconfigured zone
                 * (wrong_dir_window_s == 0) behaves exactly as it did before this
                 * fix -- only a zone that has actually set wrong_dir_window_s
                 * sees the new behaviour of it applying to guard 1 too. */
                /* THE ARRIVAL BAND, added 2026-08-29. `error > 0` is not the
                 * same question as "is this zone still climbing toward
                 * setpoint", and treating it as such is what aborted a healthy
                 * three-segment firing on this bench mid-dwell: zone 0 was
                 * holding 50.7 C against a 52.0 C setpoint at full duty --
                 * settled, 1.3 C of steady-state offset, exactly as a PID
                 * should -- and guard 1 read "duty high, below setpoint, not
                 * rising" and tripped with "rose only -0.2C in 1min". Demanding
                 * a rise from a loop that has already arrived is demanding that
                 * it overshoot.
                 *
                 * So the rise test now applies only OUTSIDE the band. Inside it
                 * the zone still has to answer for itself -- it must not FALL --
                 * which is the shape a dead element takes once the plant is hot,
                 * and is guard 2's existing test applied to a case that
                 * previously had no test at all. See
                 * thermal_guard_cfg_t.progress_band_c. */
                /* Guard 2 second check (owner 2026-12-14): armed by a first failing
                 * window below; evaluated here every tick regardless of the arrival
                 * band, over its own 120 s from its own start reading. */
                if (state->g2_armed) {
                    state->g2_elapsed_s += in->dt_s;
                    state->g2_duty_s += g12_duty_frac(in) * in->dt_s;
                    float w2 = effective_f(cfg->wrong_dir_window_s, WRONG_DIR_WINDOW_S);
                    if (state->g2_elapsed_s >= w2) {
                        /* Same min(raw, lead-compensated) delta as the first window. */
                        float d2 = in->measurement_c - state->g2_start_c;
                        float d2_comp = d2 + (lead_c - state->g2_start_lead_c);
                        if (d2_comp < d2) d2 = d2_comp;
                        float fr2 = -d2 / (state->g2_elapsed_s / 60.0f);
                        if (in->sp_cooling && state->g2_start_sp_c - in->setpoint_c > 0.0f) {
                            fr2 -= (state->g2_start_sp_c - in->setpoint_c) / (state->g2_elapsed_s / 60.0f);
                        }
                        /* Rule (a) applies here too: if the setpoint dropped below the reading
                         * during the armed window this is overshoot recovery, no trip. NaN is
                         * not exempt (fails closed). */
                        float off2 = isfinite(in->cal_offset_c) ? in->cal_offset_c : 0.0f;
                        bool exempt2 = (in->measurement_c + off2 > in->setpoint_c);
                        /* Owner 2026-12-17 (E3z-G2b, C), narrowed to ramps by the coordinator after review:
                         * ONLY while the schedule is ramping (in->g2_ramp_defer) AND the zone is more than the
                         * progress band below setpoint does guard 1 own the zone and the second window defer
                         * (a healthy under-driven zone in the final ramp). During a dwell/hold, or with the flag
                         * unset, the second check is exactly as before (a dead element at setpoint is caught). */
                        if (in->g2_ramp_defer &&
                            in->setpoint_c - in->measurement_c > effective_f(cfg->progress_band_c, PROGRESS_BAND_C)) exempt2 = true;
                        if (!exempt2 && g12_window_at_rail(state->g2_duty_s, state->g2_elapsed_s) && fr2 > effective_f(cfg->wrong_dir_rate_c_per_min, WRONG_DIR_RATE_C_PER_MIN)) {
                            trip(state, THERMAL_GUARD_TRIP_WRONG_DIRECTION,
                                 "heating commanded but temperature falling %.2f" UT_DELTA "/min (2nd window)", (double)fr2);
                            return true;
                        }
                        state->g2_armed = false;
                    }
                }
                float band_c = effective_f(cfg->progress_band_c, PROGRESS_BAND_C);
                /* ONEZONE-G1: while heater edges are seen in BOTH directions (a one-tick jump of THERMAL_GUARD_G1_PAIR_C or more up and one down, each within THERMAL_GUARD_G1_EDGE_MEMORY_S of now) the arrival band is judged against the highest reading of the window: a window that closes with the heater off reads one step low, and a kiln that has arrived and holds its target must not owe the climb rule's rise. Without edges nothing changes */
                /* heater edges come in pairs: the allowance is the window's best reading over the current one, never more than the smaller of the last two steps, and a step whose memory ran out is 0 (a single drop, a stuck or detached thermocouple, is no heater edge) */
                float edge_low_c = (state->progress_window_max_c > in->measurement_c) ? state->progress_window_max_c - in->measurement_c : 0.0f;
                const float edge_cap_c = state->g1_up_c < state->g1_down_c ? state->g1_up_c : state->g1_down_c;
                if (edge_low_c > edge_cap_c) edge_low_c = edge_cap_c;
                bool climbing = (error - edge_low_c > band_c);
                /* Review F3: on the climbing branch an explicit progress_window_s wins over
                 * wrong_dir_window_s; wrong_dir_window_s is the fallback, then the default. */
                float window_s = climbing
                                     ? effective_f(cfg->progress_window_s,
                                                   effective_f(cfg->wrong_dir_window_s, PROGRESS_WINDOW_S))
                                     : effective_f(cfg->wrong_dir_window_s, WRONG_DIR_WINDOW_S);
                /* 2026-09-10 fix (docs/audits/esp_panic_after_zone0_guard_
                 * trip_2026-09-10.md): wrong_dir_window_s is sized for
                 * guard 2's falling-while-heating case and can be
                 * (correctly, for THAT case) much shorter than a slow
                 * zone's own thermal time constant -- 60s on a bench whose
                 * zones run tau ~264-271s. Applied to guard 1's climbing
                 * branch too (the override above does that unconditionally),
                 * a window shorter than dead_time_s+tau_s cannot
                 * distinguish a healthy slow zone from a dead one: neither
                 * has produced a measurable rise yet. climb_window_floor_s
                 * (0 unless the caller has a trusted plant model; see
                 * thermal_guard_derive_climb_window_floor_s()) raises
                 * window_s to that physical minimum ONLY on the climbing
                 * branch -- guard 2's falling-rate check, which must stay
                 * fast regardless of tau, is untouched. This only ever
                 * lengthens window_s, never shortens it: a zone with no
                 * model, or an operator's OWN window already longer than
                 * the derived floor, sees byte-identical behaviour. */
                if (climbing && cfg->climb_window_floor_s > window_s) {
                    window_s = cfg->climb_window_floor_s;
                }
                /* No trusted plant model (climb_window_floor_s == 0) AND the window came
                 * from wrong_dir_window_s (sized for guard 2's falling case) rather than
                 * the operator's own progress_window_s: floor it at the SAME minimum the
                 * model path never goes below (CLIMB_WINDOW_FLOOR_MIN_S). Without this an
                 * unmodelled slow zone with a 60 s wrong_dir_window_s gets a climbing
                 * window shorter than its own dead time -- false HEATING_FAILED trips
                 * (firing review 2026-10-09 item 6). Only ever lengthens window_s; an
                 * explicit progress_window_s is honoured unchanged; a dead element is
                 * still caught within CLIMB_WINDOW_FLOOR_MIN_S. */
                if (climbing && cfg->climb_window_floor_s <= 0.0f && cfg->progress_window_s <= 0.0f &&
                    cfg->wrong_dir_window_s > 0.0f && window_s < CLIMB_WINDOW_FLOOR_MIN_S) {
                    window_s = CLIMB_WINDOW_FLOOR_MIN_S;
                }
                if (state->progress_window_elapsed_s >= window_s) {
                    float delta = in->measurement_c - state->progress_window_start_c;
                    /* Sheath lead: the same window seen on the compensated
                     * reading. Guards 1 and 2 both trip on too little rise,
                     * so take the smaller of the two deltas -- never later
                     * than raw alone. lead_c == 0 leaves delta unchanged. */
                    /* ONEZONE-G1: give back a net fall made of heater-edge steps, at most the largest single step down. Never take a rise away and never add up more than one step: an edge pair
                     * leaves at most one step in the window, and with uneven steps (one side under EDGE_C) the plain sum runs away in one direction. */
                    const float jump_back_c = -state->progress_window_jump_c;
                    if (jump_back_c > 0.0f) delta += jump_back_c < state->progress_window_jump_down_c ? jump_back_c : state->progress_window_jump_down_c;
                    /* G1FRAME: the rise is also the highest 60 s MEAN of the window minus its start reading: a zone whose duty cycles (the ramp lock of a large kiln) swings by 10 C within a window and may close on a trough, but it has risen at some moment; a dead element has not. A single noisy or spiked sample cannot count (the mean of 60 s), and a fall is never turned into a rise (only a peak above the start counts). */
                    if (climbing && state->g1_rise_peak_c - in->measurement_c <= THERMAL_GUARD_G1_SWING_FALL_MAX_C && state->g1_rise_peak_c > state->g1_rise_ref_c && state->g1_rise_peak_c - state->g1_rise_ref_c > delta) delta = state->g1_rise_peak_c - state->g1_rise_ref_c;
                    const float from_low_c = state->g1_settle_now_c + state->g1_settle_drop_c;
                    if (climbing && state->g1_settle_drop_c > 0.0f && from_low_c > delta) delta = from_low_c; /* PAUSEFALL */
                    float delta_comp = delta + (lead_c - state->progress_window_start_lead_c);
                    if (state->progress_window_start_edge || state->g1_edge_left_s > 0.0f) delta_comp = delta; /* ONEZONE-G1: a lead pulse of a heater edge earns no credit */
                    if (delta_comp < delta) {
                        delta = delta_comp;
                    }
                    float elapsed_min = state->progress_window_elapsed_s / 60.0f;
                    if (climbing) {
                        /* Guard 1: heating, below setpoint, must be rising. */
                        float expected_rate_cfg = rate_cfg;
                        /* EA C7: see thermal_guard_input_t.slow_climb_ok. Every
                         * gate must hold, otherwise sanity_rate is unchanged. */
                        if (in->slow_climb_ok && g1_win_duty(in) >= THERMAL_GUARD_SLOW_CLIMB_DUTY_MIN && /* L1: the PID duty under a probe's forced rail, as guard 1's window sums count it */
                            in->measurement_c >= THERMAL_GUARD_SLOW_CLIMB_MIN_C &&
                            expected_rate_cfg > THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN) {
                            expected_rate_cfg = THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN;
                        }
                        float expected = expected_rate_cfg * elapsed_min;
                        /* Cool (WT-COOL-G12): a window in which the setpoint FELL by drop is judged against the setpoint's own fall: the bar moves
                         * smoothly from the rise above (drop 0) to "the reading fell by no more than allow + drop" once drop reaches
                         * allow = wrong_dir_rate x minutes (a setpoint falling 1 C/min or more). A weak zone still below a falling setpoint is not
                         * a dead element. Only in a falling schedule segment (sp_cooling). */
                        if (in->sp_cooling && state->progress_window_start_sp_c - in->setpoint_c > 0.0f) {
                            const float drop = state->progress_window_start_sp_c - in->setpoint_c;
                            const float allow = effective_f(cfg->wrong_dir_rate_c_per_min, WRONG_DIR_RATE_C_PER_MIN) * elapsed_min;
                            float f = drop / allow;
                            const float fr = state->sp_fall_c_per_min / effective_f(cfg->wrong_dir_rate_c_per_min, WRONG_DIR_RATE_C_PER_MIN);
                            if (fr > f) f = fr; /* the setpoint is falling at the wrong-direction rate or more NOW: a window that only just entered the cool is relaxed fully */
                            if (!(f < 1.0f)) f = 1.0f;
                            expected = expected - drop - (expected + allow) * f;
                        }
                        /* delta < expected is a STRICT inequality on purpose --
                         * delta == expected means the zone cleared the bar
                         * exactly and must NOT trip (see the test pinning this
                         * boundary). %.2f below (not %.1f) is deliberate too: a
                         * genuine near-miss like delta=0.494C/expected=0.500C
                         * used to both round to "0.5C" at one decimal, so the
                         * logged "rose only 0.5C ... need >=0.5C" read as an
                         * inclusive-boundary bug when the actual numbers were
                         * never equal -- see the bench trip this was found from. */
                        /* Owner 2026-12-15 rule (d), duty gate 0.6 since 2026-12-17: a window whose MINIMUM commanded duty
                         * is >= 0.6 and that is still climbing >= 0.2 C/min is a healthy slow climb; the duty condition is the MINIMUM commanded duty seen over the
                         * whole window (progress_window_min_duty, NaN counts as 0). Only suppresses this window's trip (the window slides
                         * as usual, so the timer restarts each window); never clears a latch. NaN
                         * duty/rate fails every compare = no relief. */
                        bool g1_relief = state->progress_window_min_duty >= THERMAL_GUARD_G1_RELIEF_DUTY_MIN &&
                                         (delta / elapsed_min) >= THERMAL_GUARD_G1_RELIEF_RATE_C_PER_MIN;
                        if (delta < expected && !g1_relief && !g1ct_relief(state, in) && g12_window_at_rail(state->progress_window_duty_s, state->progress_window_elapsed_s) && !in->finish_short &&
                            !in->g1_defer) {
                            /* G1QUICK-M4 rounds 3 to 5 (coordinator 2026-12-25, "no trip below the rail without a full-power test"): a window that failed while its minimum duty was under the rail, on a zone still
                             * at least E_MIN behind its setpoint (calibrated), that may be probed (g1_probe_ok), has a stored model (a hold duty) AND a proof (g1_proof_s: a probe
                             * ended alive in this run within the hold) is not "heating failed" yet: this one failed window is replaced by a probe, and the probe's own window (its own anchor, at the rail) judges it
                             * as guard 1 does. Without the model, the proof, or any other condition the window trips as on dev. No at-rail test here (unlike the tracker): a proven zone whose PID sits at the rail on the closing tick still converts, the probe restarts guard 1's window clean; refusing it tripped a healthy sag and probe cycle (one-zone model hold 2.0 times too low) in the round 5 rows. */
                            const float e_cal = in->setpoint_c - (in->measurement_c + (isfinite(in->cal_offset_c) ? in->cal_offset_c : 0.0f));
                            if (state->g1_proof_s > 0.0f && g1_below_rail_thr(g1_hold_frac(in)) > 0.0f && in->g1_probe_ok && !state->g1_probe && !in->sp_cooling && state->progress_window_min_duty < THERMAL_GUARD_SLOW_CLIMB_DUTY_MIN &&
                                isfinite(e_cal) && e_cal >= THERMAL_GUARD_G1_BELOW_RAIL_E_MIN_C) {
                                g1_probe_begin(state, in, lead_c); /* the failed window of a zone with a proof is the one thing a probe replaces (round 5) */
                                state->progress_window_active = false;
                                state->g2_armed = false;
                                goto g1_probe_requested;
                            }
                            trip(state, THERMAL_GUARD_TRIP_HEATING_FAILED,
                                 "heating but rose only %.2f" UT_DELTA " in %.1fmin (need >=%.2f" UT_DELTA ")", (double)delta,
                                 (double)elapsed_min, (double)expected);
                            return true;
                        }
                    } else {
                        /* Guard 2: heating while at, above, or within the arrival
                         * band of setpoint, and falling faster than the
                         * wrong-direction threshold -- a miswired zone driving
                         * full output and making things worse, or an element that
                         * has died during a dwell. */
                        float falling_c_per_min = -delta / elapsed_min;
                        if (in->sp_cooling && state->progress_window_start_sp_c - in->setpoint_c > 0.0f) {
                            falling_c_per_min -= (state->progress_window_start_sp_c - in->setpoint_c) / elapsed_min; /* the setpoint's own fall is not wrong-direction */
                        }
                        if (falling_c_per_min > effective_f(cfg->wrong_dir_rate_c_per_min, WRONG_DIR_RATE_C_PER_MIN) && g12_window_at_rail(state->progress_window_cmd_duty_s, state->progress_window_elapsed_s)) { /* guard 2 keeps the commanded (forced) duty */
                            /* Owner 2026-12-14: (a) above setpoint (calibrated frame) is overshoot
                             * recovery, never a trip; (b) the first failing window only arms a
                             * second 120 s check (above), it never trips by itself. */
                            float off1 = isfinite(in->cal_offset_c) ? in->cal_offset_c : 0.0f;
                            if (!state->g2_armed && !(in->measurement_c + off1 > in->setpoint_c)) {
                                state->g2_armed = true;
                                state->g2_start_lead_c = lead_c;
                                state->g2_elapsed_s = 0.0f;
                                state->g2_duty_s = 0.0f;
                                state->g2_start_c = in->measurement_c;
                                state->g2_start_sp_c = in->setpoint_c;
                            }
                        }
                    }
                    /* Window satisfied (or the falling-but-under-threshold case
                     * for guard 2) -- slide to a fresh window rather than
                     * growing forever. */
                    state->progress_window_start_c = in->measurement_c;
                    state->progress_window_start_sp_c = in->setpoint_c;
                    state->progress_window_start_lead_c = lead_c;
                    state->progress_window_start_edge = state->g1_edge_left_s > 0.0f;
                    state->progress_window_jump_c = 0.0f;
                    state->progress_window_jump_down_c = 0.0f;
                    state->progress_window_elapsed_s = 0.0f;
                    state->progress_window_min_duty = g1_win_duty(in);
                    state->progress_window_duty_s = state->progress_window_cmd_duty_s = 0.0f;
                    state->progress_window_ct_s = 0.0f;
                    g1ct_slope_reset(state);
                    state->g1_settle_s = state->g1_settle_drop_c = state->g1_settle_now_c = 0.0f;
                    g1_rise_restart(state, in->measurement_c);
                }
            }
        }
    } else {
        state->progress_window_active = false;
        state->g2_armed = false;
    }
g1_probe_requested:
    if (g1_probe_tick(state, cfg, in, lead_c, rate_cfg)) return true; /* G1QUICK-M4: below-rail probe tracker (never trips) and the running probe's own window (round 5) */

    /* --- Guard 3: runaway with heat off (welded contact) -------------------
     * ON_OFF_ZONE.md sec 1: disabled for an on/off zone -- this guard
     * infers a welded output from "temperature rising while commanded off",
     * which an on/off channel's relay cannot express (its whole job may BE
     * cooling while on). Welded-contactor detection for this output is a
     * CT/contactor-feedback problem, out of scope here -- see the plan's
     * accepted-coverage-gap note. */
    if (in->on_off_zone) {
        state->off_window_active = false;
        state->g3_margin_widened = false;
        state->g3_cond_s = 0.0f;
        state->runaway_rate_baseline_valid = false;
        state->runaway_prev_rate_valid = false;
        guard3_span_reset(state);
        state->ct_weld_s = 0.0f;
    } else if (in->commanded_duty <= 0.0f || in->relay_held_off) {
        /* g3lag 2026-12-19 (first all-zones autotune, tubed TCs, false "welded relay" 160 s after heat-off):
         * 1) rise/rate use the MEASURED reading only (no sheath-lead term, it amplifies noise);
         * 2) TWO delays. The absolute margin is judged from the configured off_settle_s exactly as before
         *    (a fast weld must not wait for a slow zone's lag). Only the RATE path uses the long settle:
         *    max(off_settle_s, GUARD3_UNKNOWN_SETTLE_S, 2 x response time), capped at GUARD3_SETTLE_CAP_S
         *    (never below the configured value). It is latched when the heat-off window starts, so a
         *    response time that changes mid-window (the bootstrap's first response landing) cannot skip
         *    ticks or shorten the counted time;
         * 3) rate trips only if the rise is NOT decaying (G3NOISE: judged over a sliding 180 s span; the first
         *    span verdict is held back when the last three 60 s windows each fall under 0.8 x the one before,
         *    later ones when the span slope falls under 0.8 x the previous span slope) and three
         *    complete windows exist;
         * 4) coupled heat: with the other zones driven (mean duty >= 0.3, or >= 0.1 for a zone with a model) the rate must also exceed half this
         *    zone's own full-power rate at its current temperature (unknown model = no rate trip). The margin path: a zone with a model that the driven neighbours explain, or whose
         *    sensor proves the relay open, has the plan's own rise as an allowance on the margin (never an unlimited veto; G3EARLY), not byte-identical to before;
         * 5) a calibrated CT with fresh data trips on current flowing with the relay off, and, once the CT has
         *    been seen reading on-current with the relay on during this run (ct_veto), the rate path stands
         *    down. The absolute margin stays the hard backstop in every case. */
        const float off_settle_s = effective_f(cfg->off_settle_s, OFF_SETTLE_S);
        if (!state->off_window_active) {
            /* tcdrop LOW 4: no baseline on a held tick (a held value can sit above the true reading and hide a rise): the window starts on the next live tick */
            if (!in->reading_held) {
            float resp = in->response_time_s;
            float want_s = (isfinite(resp) && resp > 0.0f) ? 2.0f * resp : 0.0f;
            if (want_s < GUARD3_UNKNOWN_SETTLE_S) {
                want_s = GUARD3_UNKNOWN_SETTLE_S;
            }
            if (want_s < off_settle_s) {
                want_s = off_settle_s;
            }
            if (want_s > GUARD3_SETTLE_CAP_S) {
                want_s = GUARD3_SETTLE_CAP_S;
            }
            if (want_s < off_settle_s) {
                want_s = off_settle_s; /* never below the configured value */
            }
            /* The tube lag and the coast behind the 2026-12-19 false trip only exist cold (lag about 437 s at 50 C, 66 s at
             * 600 C, 31 s at 900 C), so the long settle falls with the temperature at the start of the window:
             * full at or below GUARD3_SETTLE_FULL_BELOW_C, the configured off_settle_s at or above
             * GUARD3_SETTLE_BASE_ABOVE_C, linear between. Latched with the window (M3). */
            float w = (GUARD3_SETTLE_BASE_ABOVE_C - in->measurement_c) / (GUARD3_SETTLE_BASE_ABOVE_C - GUARD3_SETTLE_FULL_BELOW_C);
            if (!(w > 0.0f)) {
                w = 0.0f; /* also a NaN reading */
            } else if (w > 1.0f) {
                w = 1.0f;
            }
            want_s = off_settle_s + (want_s - off_settle_s) * w;
            state->runaway_rate_settle_s = want_s;
            state->off_window_active = true;
            state->g3_cond_s = 0.0f;
            state->g3_margin_widened = false;
            state->off_window_elapsed_s = 0.0f;
            state->runaway_baseline_c = in->measurement_c;
            guard3_plan_start(state, in);
            state->runaway_baseline_lead_c = lead_c;
            state->ct_weld_s = 0.0f;
            state->ct_stale_s = 0.0f;
            state->runaway_rate_baseline_valid = false;
            state->runaway_prev_rate_valid = false;
            guard3_span_reset(state);
            }
        } else {
            state->off_window_elapsed_s += in->dt_s;
            guard3_plan_tick(state, in);
            if (in->g3_one_zone) guard3_catch_tick(state, in);
            if (guard3_ct_step(state, in)) return true;
            float delta = in->measurement_c - state->runaway_baseline_c;
            float runaway_rate_cfg = effective_f(cfg->runaway_rate_c_per_min, RUNAWAY_RATE_C_PER_MIN);
            float runaway_margin_cfg = effective_f(cfg->runaway_margin_c, RUNAWAY_MARGIN_C);
            /* G3MARGIN: a CT seen working this run (ct_veto, the same latch as the rate path) that reads below the weld threshold with fresh data says the
             * relay is open: a rise above the margin is then heat still arriving (tubed reading, coast), not a weld verdict, and the margin is the
             * configured one plus THERMAL_GUARD_MARGIN_CT_EXTRA_C (the catch-up does not scale with the user margin; a disabled margin stays disabled). Once
             * widened it stays widened through a stale CT for no longer than GUARD3_CT_STALE_RESET_S and through current at or above the threshold
             * until that current has been sustained GUARD3_MARGIN_UNWIDEN_S (ct_weld_s), so one stale tick or one spike does not drop it back; a CT lost
             * for longer, or never seen live, or no CT, keeps the configured margin. The current path above is the weld detector for these zones. */
            bool widen_now = false;
            if (in->ct_stale) {
                widen_now = state->g3_margin_widened && state->ct_stale_s <= GUARD3_CT_STALE_RESET_S;
            } else if (in->ct_evidence && in->ct_veto) {
                if (in->ct_current_a < in->ct_weld_threshold_a) {
                    widen_now = true;
                } else {
                    widen_now = state->g3_margin_widened && state->ct_weld_s < GUARD3_MARGIN_UNWIDEN_S;
                }
            }
            state->g3_margin_widened = widen_now;
            if (widen_now && runaway_margin_cfg < GUARD3_MARGIN_DISABLED_C) {
                runaway_margin_cfg += THERMAL_GUARD_MARGIN_CT_EXTRA_C;
            }
            /* G3EARLY: heat from driven neighbours explains a rise below half this zone's own full-power rate, as it does for the rate path: with a model, the neighbours driving on average
             * over the window (mean duty >= GUARD3_NEIGHBOUR_DUTY_MODEL) and the whole window's mean rise rate under GUARD3_FULL_RATE_FRAC of the full-power rate, the margin gets the plan's own
             * rise as an allowance (a weaker element or a model that is too fast can look the same, so it is bounded below). No model, no neighbours or a faster rise: unchanged. */
            const bool g3_nbr_explains = in->full_power_rate_c_per_min > 0.0f && in->g3_neighbours && state->off_window_elapsed_s > 0.0f &&
                                         state->g3_nbr_duty_s >= GUARD3_NEIGHBOUR_DUTY_MODEL * state->off_window_elapsed_s &&
                                         delta * 60.0f < GUARD3_FULL_RATE_FRAC * in->full_power_rate_c_per_min * state->off_window_elapsed_s;
            /* G3EARLY review: current at or above the ABSOLUTE floor (ct_g4_threshold_a, 1.5 A; never the Pico's i_present, which is derived from a stored normal current), fresh and
             * shared by no other zone, sustained GUARD3_CT_SUSTAIN_S (as long as the current path: pickup from a neighbour's pulses falls away in every heater window) with the relay commanded off and after the same GUARD3_CT_WAIT_S the current path waits (the relay's own
             * off delay), is conduction, even a partial one that stays under ct_weld_threshold_a: no allowance and no neighbour explanation. A stale or unproven sensor neither
             * adds nor clears; one low reading clears it. */
            if (in->ct_evidence && !in->ct_stale && isfinite(in->ct_current_a) && isfinite(in->ct_g4_threshold_a) && in->ct_g4_threshold_a > 0.0f) {
                if (in->ct_current_a >= in->ct_g4_threshold_a) {
                    if (state->off_window_elapsed_s >= GUARD3_CT_WAIT_S) state->g3_cond_s += in->dt_s;
                } else {
                    state->g3_cond_s = 0.0f;
                }
            }
            const bool cond = state->g3_cond_s >= GUARD3_CT_SUSTAIN_S;
            /* G3EARLY review: for a zone with a model the neighbour rule is an ALLOWANCE, never an unlimited veto: while the driven neighbours explain the rise or the sensor proves the
             * relay open (and no conduction), the margin is the configured one plus the plan's own rise (g3_allow_c) as bounded just below (only above the window-start reading; without the sensor proof at most 15 C above the plan). The rate path keeps its own threshold and its own explanation. */
            /* A zone with a model gets it only as far as the plan rose ABOVE the reading at the window's start: the limit is max(baseline, highest setpoint) + margin with
             * the sensor's proof, and without it max(baseline + margin, highest setpoint + GUARD3_NOPROOF_OVER_FRAC x margin): a healthy passive zone follows the plan, a weld climbs away from it. A zone that was hotter than
             * the plan when its heat went off (a hot start, a restart after a pause) needs no allowance until the plan has reached it, or a weld could stand that head start above the plan. */
            float model_allow_c = isfinite(state->g3_sp_max_c) ? state->g3_sp_max_c - state->runaway_baseline_c : 0.0f;
            if (!widen_now) model_allow_c -= (1.0f - GUARD3_NOPROOF_OVER_FRAC) * runaway_margin_cfg;
            if (model_allow_c > state->g3_allow_c) model_allow_c = state->g3_allow_c;
            if (model_allow_c < 0.0f || !((widen_now || g3_nbr_explains) && !cond)) model_allow_c = 0.0f;
            const float plan_allow_c = in->full_power_rate_c_per_min > 0.0f ? model_allow_c : state->g3_allow_c;
            const float plan_allow_rate_c = (!(in->full_power_rate_c_per_min > 0.0f) || widen_now) ? state->g3_allow_c : 0.0f; /* the rate path: the sensor proof only (its neighbour test is rate_blocked) */
            /* G3OWNRES: a cold zone (reading at heat-off under GUARD3_NBR_HEAT_COLD_C: the tube's lag is large only cold, so its reading is still catching up the node after an end zone's own heat dropped
             * under the minimum on-time) whose driven neighbours explain a rise under GUARD3_NBR_HEAT_FRAC of its full-power rate gets the heat they could have delivered (at most GUARD3_NBR_HEAT_CAP_C) on the margin.
             * Model needed (own full-power rate), neighbours driving, no usable current sensor (a zone whose sensor reads keeps the sensor's verdict, whatever it reads); hot zones and no-model zones are judged as before. */
            float nbr_heat_c = 0.0f;
            if (in->full_power_rate_c_per_min > 0.0f && in->g3_neighbours && state->runaway_baseline_c < GUARD3_NBR_HEAT_COLD_C && !cond && !in->ct_evidence && state->off_window_elapsed_s > 0.0f &&
                state->g3_nbr_duty_s >= GUARD3_NEIGHBOUR_DUTY_MODEL * state->off_window_elapsed_s &&
                delta * 60.0f < GUARD3_NBR_HEAT_FRAC * in->full_power_rate_c_per_min * state->off_window_elapsed_s) {
                nbr_heat_c = state->g3_nbr_heat_c < GUARD3_NBR_HEAT_CAP_C ? state->g3_nbr_heat_c : GUARD3_NBR_HEAT_CAP_C;
            }
            if (in->g3_one_zone && state->runaway_baseline_c < GUARD3_NBR_HEAT_COLD_C && !cond && !in->ct_evidence && guard3_catching_up(state)) nbr_heat_c = GUARD3_CATCH_EXTRA_C;
            if (state->off_window_elapsed_s >= off_settle_s && delta - plan_allow_c - nbr_heat_c > runaway_margin_cfg) {
                trip(state, THERMAL_GUARD_TRIP_RUNAWAY,
                     "heat commanded off %.0fs but temperature rose %.1f" UT_DELTA " -- possible welded relay",
                     (double)state->off_window_elapsed_s, (double)delta);
                return true;
            }
            if (state->off_window_elapsed_s >= state->runaway_rate_settle_s) {
                /* Re-baseline once at the end of the rate settle (see the 2026-08-12 false positive: rise and
                 * elapsed time must cover the same interval). The margin keeps the ORIGINAL baseline. */
                /* tcdrop M1: a rate window is defined by LIVE end points: it starts on a live tick and ends on the first live tick at least the window length later (the rate uses the
                 * real elapsed time); a held tick in between does not matter and a deferral never resets runaway_prev_rate_valid. */
                if (!state->runaway_rate_baseline_valid) {
                    if (!in->reading_held) {
                        state->runaway_rate_baseline_valid = true;
                        state->runaway_rate_baseline_c = in->measurement_c;
                        /* tcdrop LOW2: the held-tick start check here and the end check at the window-close test are behaviourally redundant (negtest: removing either is not caught: the first window never trips, and phase-locked window ends cancel); kept for intent, not pinned by a test */
                        state->runaway_rate_elapsed_s = 0.0f;
                        state->runaway_prev_rate_valid = false;
                        guard3_span_reset(state);
                    }
                } else {
                    state->runaway_rate_elapsed_s += in->dt_s;
                }
                if (state->runaway_rate_baseline_valid && state->runaway_rate_elapsed_s >= GUARD3_RATE_WINDOW_S && !in->reading_held) {
                    {
                    float rate = (in->measurement_c - state->runaway_rate_baseline_c) /
                                 (state->runaway_rate_elapsed_s / 60.0f);
                    /* The span covers 180 s: it counts as coupled when the neighbours drove any of its three windows (a ramp-to-hold corner must not turn
                     * 3 min of neighbour-driven rise into an uncoupled verdict). */
                    const bool coupled_now = in->other_zones_duty >= (in->full_power_rate_c_per_min > 0.0f ? GUARD3_NEIGHBOUR_DUTY_MODEL : GUARD3_NEIGHBOUR_DUTY);
                    bool coupled = coupled_now || (state->runaway_span_n >= 1 && state->runaway_span_coupled[0]) ||
                                   (state->runaway_span_n >= 2 && state->runaway_span_coupled[1]);
                    bool rate_blocked = in->ct_evidence && in->ct_veto;
                    if (coupled) {
                        /* G3SPAN: the same 180 s slope the verdict uses (one 60 s difference moves by the whole reading noise: 3 C of noise alone reached half the full-power rate) */
                        const float cpl_rate = state->runaway_span_n >= 2 ? (in->measurement_c - state->runaway_span_base_c[1]) * 60.0f /
                                                   (state->runaway_rate_elapsed_s + state->runaway_span_dur_s[0] + state->runaway_span_dur_s[1]) : rate;
                        rate_blocked = rate_blocked || !(in->full_power_rate_c_per_min > 0.0f &&
                                                         cpl_rate > GUARD3_FULL_RATE_FRAC * in->full_power_rate_c_per_min);
                    }
                    /* G3NOISE: the verdict is the slope over the last three windows (180 s), judged at each window close; reading noise of N C peak to peak
                     * moves one 60 s difference by up to N C/min but a 180 s span by N/3 C/min. First verdict at the third close. */
                    /* g3lag coast guard for the FIRST span verdict only (no earlier span slope to compare yet): the three windows each under 0.8 x the one before (two successive falls) are a
                     * coast. From the second verdict on the span slopes are compared (span_decaying). Two successive falls, not one: a single-window comparison is decided by reading noise and
                     * would only delay a real weld by whole windows (G3NOISE measurement). */
                    bool decaying = false;
                    if (!state->runaway_span_prev_valid && state->runaway_span_n >= 2 && state->runaway_span_dur_s[1] > 0.0f && state->runaway_prev_rate_valid) {
                        const float rate_first = (state->runaway_span_base_c[0] - state->runaway_span_base_c[1]) / (state->runaway_span_dur_s[1] / 60.0f);
                        decaying = rate < GUARD3_DECAY_KEEP * state->runaway_prev_rate_c_per_min && state->runaway_prev_rate_c_per_min < GUARD3_DECAY_KEEP * rate_first;
                    }
                    const bool span_have = state->runaway_span_n >= 2;
                    float span_rate = rate;
                    if (span_have) {
                        const float span_s = state->runaway_rate_elapsed_s + state->runaway_span_dur_s[0] + state->runaway_span_dur_s[1];
                        span_rate = (in->measurement_c - state->runaway_span_base_c[1]) / (span_s / 60.0f);
                    }
                    const bool span_decaying = state->runaway_span_prev_valid && span_rate < GUARD3_DECAY_KEEP * state->runaway_span_prev_c_per_min;
                    bool trip_rate = span_have && !decaying && !span_decaying && span_rate > runaway_rate_cfg + plan_allow_rate_c / (state->off_window_elapsed_s / 60.0f) && !rate_blocked;
                    if (span_have) {
                        state->runaway_span_prev_c_per_min = span_rate;
                        state->runaway_span_prev_valid = true;
                    }
                    state->runaway_span_base_c[1] = state->runaway_span_base_c[0];
                    state->runaway_span_dur_s[1] = state->runaway_span_dur_s[0];
                    state->runaway_span_base_c[0] = state->runaway_rate_baseline_c;
                    state->runaway_span_dur_s[0] = state->runaway_rate_elapsed_s;
                    state->runaway_span_coupled[1] = state->runaway_span_coupled[0];
                    state->runaway_span_coupled[0] = coupled_now;
                    if (state->runaway_span_n < 2) state->runaway_span_n++;
                    float tripped_s = state->off_window_elapsed_s;
                    state->runaway_prev_rate_c_per_min = rate;
                    state->runaway_prev_rate_valid = true;
                    state->runaway_rate_baseline_c = in->measurement_c;
                    state->runaway_rate_elapsed_s = 0.0f;
                    if (trip_rate) {
                        trip(state, THERMAL_GUARD_TRIP_RUNAWAY,
                             "heat commanded off %.0fs but temp rose %.1f" UT_DELTA " (rate %.2f" UT_DELTA "/min): possible welded relay",
                             (double)tripped_s, (double)delta, (double)span_rate);
                        return true;
                    }
                    }
                }
            }
        }
    } else {
        state->off_window_active = false;
        state->g3_margin_widened = false;
        state->g3_cond_s = 0.0f;
        state->runaway_rate_baseline_valid = false;
        state->runaway_prev_rate_valid = false;
        guard3_span_reset(state);
        state->ct_weld_s = 0.0f;
    }

    /* --- Guard 4: drift at setpoint -----------------------------------------
     * "Settled" once the zone has ever come within DRIFT_HYSTERESIS_C of
     * setpoint (at_setpoint_window_active, reused as that latch); from then
     * on a *sustained* excursion back outside that band for DRIFT_PERIOD_S
     * trips. A brief excursion (a dwell wandering, a ramp segment just
     * starting) resets the sustained-excursion timer but doesn't un-settle
     * the zone -- matches TODO.md 6A.3's "loose and slow, a kiln legitimately
     * wanders" intent, deliberately looser than a 3D printer's 4C/40s. Note
     * this deliberately does NOT use the bang-bang hysteresis band
     * (heater_output.h, typically ~2C) -- that band is tight enough that a
     * normal dwell cycling the relay would spend most of its time just
     * outside it, which would make this guard fire on completely healthy
     * operation.
     *
     * ARMING (2026-09-03, profile_executor.c hot-start ramp-lock defect):
     * a zone that starts a run already OUTSIDE the band and never once
     * settles within it left at_setpoint_window_active permanently false --
     * the sustained-excursion clock could never start, so this guard could
     * never trip no matter how long the zone sat far from setpoint. That is
     * exactly the reachable failure a zone that starts a firing already hot
     * (e.g. re-firing soon after a previous run) produces: it is never
     * "lagging" in the sense guards 1/2/7 look for (they gate on commanded
     * duty, and a hot zone commands none), so ONLY guard 4 was positioned to
     * catch a sustained hot excursion, and its arming gap meant it silently
     * didn't.
     *
     * Fix: also treat the guard as armed once idle_elapsed_s (accumulated
     * above, only while commanded_duty stays below progress_duty_min) has
     * passed a full DRIFT_PERIOD_S, even if the zone has never yet settled
     * -- `settled_or_timed_out` below. Gating the backstop's clock on duty,
     * not plain wall-clock time since reset, is what keeps this safe on an
     * ordinary cold start: a heavy/well-insulated kiln can legitimately
     * take far longer than DRIFT_PERIOD_S to first close a 25C gap while
     * COMMANDING FULL DUTY the entire time (confirmed against this
     * repo's own 4h closed-loop host test, sim_plant.c's default thermal
     * mass -- an earlier, plain-wall-clock version of this arming rule
     * false-tripped that exact healthy run at ~1180s). Because such a zone
     * is actively trying (duty >= progress_duty_min), idle_elapsed_s never
     * accumulates for it, so the backstop never arms on it -- guard 1's own
     * (much shorter, 300s) no-progress window is what would catch a truly
     * stuck-but-still-commanded zone, and this backstop does not duplicate
     * that job. What idle_elapsed_s DOES accumulate on is a zone commanding
     * little or no heat while outside the band -- exactly the hot-start
     * shape (a zone above target commands none) this fix exists for. Once
     * armed, a zone that comes back inside the band still resets at_
     * setpoint_elapsed_s (the sustained-excursion clock) below, same as
     * always -- only a zone that stays BOTH outside the band AND idle for
     * two full DRIFT_PERIODs (one to arm, one sustained after) trips. */
    /* ON_OFF_ZONE.md sec 1: disabled for an on/off zone: "drifted from setpoint" has no
     * meaning for a device with no setpoint to drift from. */
    if (!in->on_off_zone) {
        float abs_error = fabsf(in->setpoint_c - in->measurement_c);
        float drift_band_c = effective_f(cfg->drift_hysteresis_c, DRIFT_HYSTERESIS_C);
        if (in->measurement_c < in->setpoint_c && cfg->drift_below_hysteresis_c > drift_band_c) {
            drift_band_c = cfg->drift_below_hysteresis_c; /* WP-WZ: below-setpoint side only */
        }
        if (in->measurement_c > in->setpoint_c) {
            /* COOLFIX review: the PID judges its range on the calibrated, lead-corrected reading, this guard on the raw one. A reading that is corrected DOWN (a negative calibration offset, the lead while cooling)
             * left the band here minutes before the PID stopped heating. Above the setpoint the band is widened by that correction so both leave together (the other sign: profile_executor_guard_drift_band_c). */
            const float down = -(in->cal_offset_c + in->lead_c);
            if (down > 0.0f) drift_band_c += fminf(down, G4_FRAME_MAX_C);
        }
        float drift_period_cfg = effective_f(cfg->drift_period_s, DRIFT_PERIOD_S);
        bool settled_or_timed_out = state->at_setpoint_window_active || (state->idle_elapsed_s >= drift_period_cfg);
        const bool g4b_was_in_band = state->drift_in_band;
        const float g4c_thr = (isfinite(in->ct_g4_threshold_a) && in->ct_g4_threshold_a > 0.0f) ? in->ct_g4_threshold_a : in->ct_weld_threshold_a;
        const bool g4c_have = in->ct_evidence && isfinite(in->ct_current_a) && isfinite(g4c_thr);
        const bool g4c_cur_tick = g4c_have && in->ct_current_a >= g4c_thr;
        bool g4b_fell = !isfinite(in->measurement_c);
        if (isfinite(in->measurement_c)) {
            if (!state->g4b_slow_valid) { state->g4b_slow_c = in->measurement_c; state->g4b_slow_valid = true; state->g4b_fall_n = 0u; }
            else {
                const bool under = (state->g4b_slow_c - in->measurement_c) > G4_BELOW_FELL_C;
                if (under) { if (state->g4b_fall_n < 255u) state->g4b_fall_n++; } else state->g4b_fall_n = 0u;
                g4b_fell = state->g4b_fall_n >= G4_BELOW_FELL_TICKS;
                if (!under || g4b_fell) state->g4b_slow_c += (in->dt_s / (G4_BELOW_FELL_TAU_S + in->dt_s)) * (in->measurement_c - state->g4b_slow_c);
            }
        }
        g4r_tick(state, in);
        state->drift_in_band = abs_error <= drift_band_c;
        if (abs_error <= drift_band_c) {
            state->g4b_relief_ok = false; /* decided again at the next exit */
            state->g4b_since = 255u;
            state->g4b_prev_rail = g12_duty_frac(in) >= THERMAL_GUARD_G12_AT_RAIL_FRAC && !in->relay_held_off; /* guard 4 keeps the forced duty: a probe's rail is real heat */
            state->at_setpoint_window_active = true;
            state->at_setpoint_elapsed_s = 0.0f;
            state->cool_active = false;
            state->cool_tail_live = false;
            state->cool_rise_prev_c = 0.0f;
            state->cool_exempt_now = false;
            state->g4c_grace = 0u;
            state->g4f_rail_s = 0.0f; /* finshort: a band entry ends the at-rail stretch */
            state->g4f_cur = false;
            state->g4f_nocur_s = 0.0f;
            state->cool_elapsed_s = 0.0f; /* g4below: no half-built below-band window survives a band entry */
            state->cool_s0_n = state->cool_s1_n = 0;
            state->cool_s0_sum = state->cool_s1_sum = 0.0f;
        } else if (settled_or_timed_out) {
            if (state->g4b_since < 255u) state->g4b_since++;
            if (g4b_was_in_band) { state->g4b_relief_ok = state->g4b_prev_rail && !g4b_fell; /* the tick the zone leaves the band decides whether relief starts */ state->g4b_since = 255u; }
            else if (g4b_fell && isfinite(in->measurement_c)) {
                /* a false-low step later in the excursion ends the relief for the rest of it (it could slip past the per-period rise check near a period boundary). The fall is
                 * confirmed G4_BELOW_FELL_TICKS - 1 ticks after it began: if the period boundary that granted relief was at or after its first tick, that grant was for a period the step
                 * already belonged to, and the period is judged now as it would have been at the boundary (third review: steps landing in the last two ticks of a period escaped it). */
                if (state->g4b_relief_ok && state->g4b_since < G4_BELOW_FELL_TICKS) state->at_setpoint_elapsed_s += drift_period_cfg;
                if (state->g4b_relief_ok && state->g4b_since < G4_BELOW_FELL_TICKS) state->g4f_start_valid = false; /* finshort: a credited period is not a climb of this clock */
                state->g4b_relief_ok = false;
            }
            if (state->at_setpoint_elapsed_s <= 0.0f) { state->g4f_start_c = in->measurement_c; state->g4f_start_valid = isfinite(in->measurement_c); } /* finshort: first tick of this drift clock */
            state->at_setpoint_elapsed_s += in->dt_s;
            /* g4cool: above the band with the heat off for a whole window and falling is a kiln cooling slower than
             * the program asked, not a drift fault (opening the safety relay cannot help; a welded relay shows as a
             * fall slower than DRIFT_COOL_FRAC of natural cooling or a plateau, which fails the test below). The
             * lead never enters: measurement_c is the raw reading. */
            bool above = in->measurement_c > in->setpoint_c;
            /* heat off = guard 3's notion: duty 0, or the relay held off (a duty below the minimum on-time renders OFF); only a tick on which the
             * relay is really commanded on voids the window (the drift clock keeps running then, as before) */
            bool off = (in->commanded_duty <= 0.0f || in->relay_held_off) && isfinite(in->measurement_c);
            bool cool_failed = false;
            if (above && off) {
                if (!state->cool_active) {
                    float rate = in->natural_cool_rate_c_per_min;
                    /* the requirement is fixed when the window starts (a later change of the reading or of the rate does not move it) */
                    float need = DRIFT_COOL_MIN_FALL_C;
                    bool tail = false;
                    if (isfinite(rate) && rate > 0.0f) {
                        float m = g4_model_term(rate, drift_period_cfg);
                        if (m > need) need = m;
                        /* coolend: below the switch point, judged by "not rising"; the switch point uses the clamped rate when the producer supplies one */
                        const float trate = (isfinite(in->natural_cool_rate_tail_c_per_min) && in->natural_cool_rate_tail_c_per_min > 0.0f) ? in->natural_cool_rate_tail_c_per_min : rate;
                        tail = thermal_guard_g4_tail(trate, drift_period_cfg);
                    }
                    state->cool_tail = tail;
                    state->cool_tail_live = tail;
                    state->cool_active = true;
                    state->cool_elapsed_s = in->dt_s; /* the window spans the tick's own interval, so it completes with the drift clock */
                    state->cool_start_c = in->measurement_c;
                    state->cool_need_c = need;
                    state->cool_s0_sum = in->measurement_c;
                    state->cool_s0_n = 1;
                    state->cool_s1_sum = 0.0f;
                    state->cool_s1_n = 0;
                    state->g4c_proof = g4c_have && in->ct_live_stretch; /* the first tick is younger than GUARD3_CT_WAIT_S: its current (left over from the heat just cut) is not judged */
                    state->g4c_cur = false;
                } else {
                    state->cool_elapsed_s += in->dt_s;
                    if (state->cool_elapsed_s >= GUARD3_CT_WAIT_S) { /* MED-1: current in the first GUARD3_CT_WAIT_S of the window is the cut's decay, neither a showing-current tick nor a proof-clearing one */
                        state->g4c_proof = state->g4c_proof && g4c_have && in->ct_live_stretch && !g4c_cur_tick;
                        state->g4c_cur = state->g4c_cur || g4c_cur_tick;
                    }
                    if (state->cool_elapsed_s <= G4_TAIL_MEAN_S) { state->cool_s0_sum += in->measurement_c; state->cool_s0_n++; }
                    if (state->cool_elapsed_s > drift_period_cfg - G4_TAIL_MEAN_S) { state->cool_s1_sum += in->measurement_c; state->cool_s1_n++; }
                    if (state->cool_elapsed_s >= drift_period_cfg) {
                        bool pass;
                        bool rose = false;
                        const float rise = g4_tail_rise(state, in->measurement_c); /* 60 s mean at the end minus 60 s mean at the start: rise > 0, fall < 0 (both rules) */
                        state->cool_rise_c = rise;
                        if (state->cool_tail) { /* two consecutive rising windows trip, the second at least half as steep as the first (one noisy window or a decaying tube catch-up never does) */
                            const float prev = state->cool_rise_prev_c;
                            rose = rise >= G4_TAIL_RISE_C;
                            pass = !(rose && prev >= G4_TAIL_RISE_C && rise >= G4_TAIL_KEEP_FRAC * prev);
                            state->cool_rise_prev_c = rose ? rise : 0.0f;
                        } else {
                            pass = -rise >= state->cool_need_c; /* means, not single samples */
                            if (state->g4c_cur) { /* a sensor showed current during the window: a welded relay looks like this, no grace */
                                state->cool_rise_prev_c = 0.0f;
                            } else if (state->g4c_proof) { /* a proven-live sensor under the threshold on every tick: the element is off, the rise is the tube's catch-up */
                                state->cool_rise_prev_c = 0.0f;
                                if (!pass && state->g4c_grace < G4C_LIVE_GRACE_WINDOWS) { pass = true; state->g4c_grace++; rose = rise >= G4_TAIL_RISE_C; }
                            } else { /* no proven-live sensor: the 10 minute grace (owner decision 2026-12-21) */
                                const float prev = state->cool_rise_prev_c;
                                rose = rise >= G4_TAIL_RISE_C;
                                if (rose) pass = !(prev >= G4_TAIL_RISE_C && rise >= G4_TAIL_KEEP_FRAC * prev);
                                else if (prev >= G4_TAIL_RISE_C) pass = true;
                                state->cool_rise_prev_c = (rose && pass) ? rise : 0.0f;
                            }
                        }
                        /* COOLFIX review: a window the drift clock waited for must really have fallen: the grace for a rising or flat window would hide a real fault for another 10 to 20 minutes, or for good when a pulse every 11 minutes restarts it */
                        if (state->at_setpoint_elapsed_s > state->cool_elapsed_s + 0.5f * in->dt_s && (state->cool_tail ? rose : -rise < state->cool_need_c)) pass = false;
                        if (pass) {
                            state->at_setpoint_elapsed_s = 0.0f;
                            state->cool_active = false; /* next tick starts the next window */
                            if (!rose) { /* a rising window is not "cooling slower than programmed" */
                                state->cool_exempt_now = true;
                                if (state->cool_exempt_windows < 0xFFFFu) state->cool_exempt_windows++;
                            }
                        } else {
                            cool_failed = true;
                        }
                    }
                }
            } else {
                if (state->cool_active) { /* a step from above the band straight to below it: no heat-off window sums carry into the below-band period */
                    state->cool_elapsed_s = 0.0f;
                    state->cool_s0_n = state->cool_s1_n = 0;
                    state->cool_s0_sum = state->cool_s1_sum = 0.0f;
                }
                state->cool_active = false;
                state->cool_tail_live = false;
                state->cool_rise_prev_c = 0.0f;
                state->cool_exempt_now = false;
                state->g4c_grace = 0u;
            }
            if (!above && isfinite(in->measurement_c) && g12_duty_frac(in) >= THERMAL_GUARD_G12_AT_RAIL_FRAC && !in->relay_held_off) { /* finshort: an unbroken at-rail stretch below the band, with the current its own sensor showed */ /* guard 4 keeps the forced duty (real heat) */
                state->g4f_rail_s += in->dt_s;
                if (g4c_cur_tick) { state->g4f_cur = true; state->g4f_nocur_s = 0.0f; } else state->g4f_nocur_s += in->dt_s;
            } else {
                state->g4f_rail_s = 0.0f;
                state->g4f_cur = false;
                state->g4f_nocur_s = 0.0f;
            }
            if (!above) { /* g4below: below the band; any tick not at the rail (or relay held off) restarts the period sums, a zone that is not at its rail gets no relief */
                if (!state->g4b_relief_ok || in->g4_no_relief || g12_duty_frac(in) < THERMAL_GUARD_G12_AT_RAIL_FRAC || in->relay_held_off || !isfinite(in->measurement_c)) { /* forced duty kept: real heat */
                    state->cool_elapsed_s = 0.0f;
                    state->cool_s0_n = state->cool_s1_n = 0;
                    state->cool_s0_sum = state->cool_s1_sum = 0.0f;
                } else {
                    const bool g4b_judged_tick = g4c_have && in->ct_live_run;
                    if (state->cool_elapsed_s <= 0.0f) { /* a period starts: nothing from an earlier one survives */
                        state->cool_s0_n = state->cool_s1_n = 0;
                        state->cool_s0_sum = state->cool_s1_sum = 0.0f;
                        state->g4b_judged = g4b_judged_tick;
                        state->g4b_cur = g4c_cur_tick;
                    } else {
                        state->g4b_judged = state->g4b_judged || g4b_judged_tick;
                        state->g4b_cur = state->g4b_cur || g4c_cur_tick;
                    }
                    state->cool_elapsed_s += in->dt_s;
                    if (state->cool_elapsed_s <= G4_TAIL_MEAN_S) { state->cool_s0_sum += in->measurement_c; state->cool_s0_n++; }
                    if (state->cool_elapsed_s > drift_period_cfg - G4_TAIL_MEAN_S) { state->cool_s1_sum += in->measurement_c; state->cool_s1_n++; }
                    if (state->cool_elapsed_s >= drift_period_cfg) {
                        /* g4ct (M3, third review HIGH-1): a zone whose current sensor was proven live this run (ct_live_run, run-level evidence, not the 30 s ct_veto latch) and showed no current at the threshold
                         * on any tick of the period, at its rail, heats nothing itself: its rise is a neighbour's heat, no relief (guard 4 then trips as on dev) */
                        if (state->cool_s0_n > 0 && state->cool_s1_n > 0 && !(state->g4b_judged && !state->g4b_cur) && g4_tail_rise(state, in->measurement_c) >= G4_BELOW_RISE_C) { state->at_setpoint_elapsed_s = 0.0f; state->g4b_since = 0u; }
                        state->cool_elapsed_s = 0.0f;
                        state->cool_s0_n = state->cool_s1_n = 0;
                        state->cool_s0_sum = state->cool_s1_sum = 0.0f;
                    }
                }
            }
            if (state->g4r_left_s > 0.0f) { /* PAUSELIM */
                if (state->at_setpoint_elapsed_s >= drift_period_cfg && !cool_failed && !above && isfinite(in->measurement_c) && state->g4f_rail_s >= drift_period_cfg &&
                         isfinite(state->g4r_floor_c) && in->measurement_c + (isfinite(in->cal_offset_c) ? in->cal_offset_c : 0.0f) >= state->g4r_floor_c && !g4f_peer_far_below(in) &&
                         (!g4c_have || !in->ct_live_run || (state->g4f_cur && state->g4f_nocur_s <= G4F_CUR_MAX_AGE_S))) {
                    state->at_setpoint_elapsed_s = 0.0f; /* recovering from the pause at its rail: the clock restarts */
                    state->g4f_start_c = in->measurement_c; state->g4f_start_valid = true;
                }
            }
            /* INTBAND review 3: a zone that leaves the band upward while its last relay pulse is still on starts the heat-off window some seconds after the drift clock, and the clock ran
             * out first: a healthy kiln that cools slower than the program asked was a fault. The clock waits for a heat-off window that began within G4_COOL_PULSE_S of it (the window
             * ends the wait itself: a failed window trips, one tick of heat closes the window and the clock trips at once), so a real fault is found at most that much later. */
            const bool cool_pending = above && state->cool_active && !cool_failed && state->at_setpoint_elapsed_s - state->cool_elapsed_s <= G4_COOL_PULSE_S;
            if (state->at_setpoint_elapsed_s >= drift_period_cfg && !cool_pending) {
                /* finshort: decided here, read by the executor only for a below-band drift trip (never for the heat-off path, a zone above its setpoint, or without proven current evidence) */
                state->g4f_end_ok = !cool_failed && !above && isfinite(in->measurement_c) && in->measurement_c < in->setpoint_c && state->g4f_rail_s >= drift_period_cfg &&
                                    state->g4f_cur && state->g4f_nocur_s <= G4F_CUR_MAX_AGE_S && g4c_have && in->ct_live_run &&
                                    /* finshort (MED-1): the reading still climbs (a weak kiln) and no valid peer is far below (not the odd one out); fail closed on a missing or NaN start reading */
                                    state->g4f_start_valid && isfinite(state->g4f_start_c) && (in->measurement_c - state->g4f_start_c) >= fmaxf(THERMAL_GUARD_G4F_CLIMB_MIN_C, THERMAL_GUARD_G4F_CLIMB_RATE_C_PER_MIN * (drift_period_cfg / 60.0f)) &&
                                    !g4f_peer_far_below(in); /* the current is recent: an element or contactor that died more than G4F_CUR_MAX_AGE_S before the trip is not excused */
/* g4follow (docs/sim/G4FOLLOW_STUDY.md): the same conditions without the climb clause; the executor hands the zone to a peer when only the climb failed */
                state->g4f_follow_ok = !cool_failed && !above && isfinite(in->measurement_c) && in->measurement_c < in->setpoint_c && state->g4f_rail_s >= drift_period_cfg &&
                                       state->g4f_cur && state->g4f_nocur_s <= G4F_CUR_MAX_AGE_S && g4c_have && in->ct_live_run && !g4f_peer_far_below(in);
                state->g4f_rail_ok = !cool_failed && !above && isfinite(in->measurement_c) && in->measurement_c < in->setpoint_c && state->g4f_rail_s >= drift_period_cfg; /* G4CLIMB: the plateau end's guard half */
                if (cool_failed) {
                    const float fell = -state->cool_rise_c;
                    if (state->cool_tail) {
                        trip(state, THERMAL_GUARD_TRIP_DRIFT,
                             "heat off but temp rose again (%.1f" UT_DELTA " in %.0fs): >%.0f" UT_DELTA " over setpoint", (double)state->cool_rise_c,
                             (double)state->cool_elapsed_s, (double)drift_band_c);
                    } else if (fell > 0.0f) {
                        trip(state, THERMAL_GUARD_TRIP_DRIFT,
                             "heat off but temp fell only %.1f" UT_DELTA " in %.0fs (needs %.1f" UT_DELTA "): >%.0f" UT_DELTA " over setpoint",
                             (double)fell, (double)state->cool_elapsed_s, (double)state->cool_need_c, (double)drift_band_c);
                    } else {
                        trip(state, THERMAL_GUARD_TRIP_DRIFT,
                             "heat off, not falling: >%.0f" UT_DELTA " over setpoint for %.0fs (fell %.1f" UT_DELTA ", needs %.1f" UT_DELTA ")",
                             (double)drift_band_c, (double)state->at_setpoint_elapsed_s, (double)fell, (double)state->cool_need_c);
                    }
                } else {
                    trip(state, THERMAL_GUARD_TRIP_DRIFT, "drifted >%.0f" UT_DELTA " from setpoint for %.0fs%s",
                         (double)drift_band_c, (double)state->at_setpoint_elapsed_s,
                         state->at_setpoint_window_active ? " after settling" : " (armed by run duration, never settled)");
                }
                return true;
            }
        }
    }

    /* --- Guard 8: cross-zone plausibility ----------------------------------
     * Two zones in one chamber cannot disagree by more than
     * cross_zone_max_delta_c for longer than cross_zone_period_s. This is the
     * check that catches a thermocouple which fell out of the kiln body even
     * when guards 1 and 2 are satisfied, because that zone's elements really
     * are heating the chamber -- its neighbors climb, it doesn't.
     *
     * Disabled unless the caller supplies BOTH a threshold and peer readings;
     * see thermal_guard_cfg_t.cross_zone_max_delta_c for why the threshold
     * has no default. Compared against the *worst* disagreeing peer rather
     * than an average: with three zones, an average would let one badly wrong
     * channel hide behind a healthy one. */
    if (!in->on_off_zone && cfg->cross_zone_max_delta_c > 0.0f && in->peer_c && in->peer_count > 0) {
        float worst_delta = 0.0f;
        int worst_peer = -1;
        for (uint8_t i = 0; i < in->peer_count; i++) {
            if (i == in->peer_index_self) continue;
            if (in->peer_ok && !in->peer_ok[i]) continue; /* untrustworthy reading -- guard 6's problem, not this one */
            /* ON_OFF_ZONE.md sec 1: exclude an on/off zone from the
             * OTHER side of this comparison too -- a vent reading 200C below
             * its heater neighbours is the design working, not a fault. */
            if (in->peer_is_on_off && in->peer_is_on_off[i]) continue;
            float delta = fabsf(in->measurement_c - in->peer_c[i]);
            if (delta > worst_delta) {
                worst_delta = delta;
                worst_peer = (int)i;
            }
        }

        if (worst_peer >= 0 && worst_delta > cfg->cross_zone_max_delta_c) {
            state->cross_zone_elapsed_s += in->dt_s;
            float period_s = (cfg->cross_zone_period_s > 0.0f) ? cfg->cross_zone_period_s
                                                               : CROSS_ZONE_PERIOD_S_DEFAULT;
            if (state->cross_zone_elapsed_s >= period_s) {
                trip(state, THERMAL_GUARD_TRIP_CROSS_ZONE,
                     "%.1f" UT_ABS " differs from zone %d's %.1f" UT_ABS " by %.1f" UT_DELTA " (>%.1f" UT_DELTA ") for %.0fs",
                     (double)in->measurement_c, worst_peer + 1, /* L4: counted from 1 like every other zone text */ (double)in->peer_c[worst_peer],
                     (double)worst_delta, (double)cfg->cross_zone_max_delta_c,
                     (double)state->cross_zone_elapsed_s);
                return true;
            }
        } else {
            state->cross_zone_elapsed_s = 0.0f;
        }
    }

    return false;
}
