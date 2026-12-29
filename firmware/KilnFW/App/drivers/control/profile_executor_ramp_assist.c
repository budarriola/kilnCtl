// profile_executor_ramp_assist -- PID_EXPANSION_PLAN.md sec 7.1/7.2/7.3/7.4:
// sustained-lag detection, auto-stretch INSTRUMENTATION, and sec 7.3's dwell
// credit, all built on top of the ramp-lock machinery that already lives in
// profile_executor.c (sec 7.1, "already built, do not rebuild").
//
// HONEST ACCOUNTING (see the task report this file's commit message points
// at): the lag/stretch functions add no new schedule-altering control
// behaviour; the two dwell-credit functions at the bottom of this file DO --
// see each function's own doc comment for exactly which half is gated.
//   - ramp_assist_zone_lag_tick() only WATCHES the existing ramp-lock
//     signal (s_exec.ramp_lock_lagging_mask, computed in profile_executor.c
//     from EXEC_RAMP_LOCK_BAND_C) for how long it has held CONTINUOUSLY per
//     zone, and turns that into a reportable "lag_sustained" condition. It
//     never touches target_c, segment_elapsed_s, or any other schedule
//     state -- the lock itself, unconditionally, is what keeps every ramp
//     endpoint reachable (sec 7.1). This function runs regardless of
//     ramp_assist_cfg_enabled(): the owner asked for raw lag visibility
//     during PID testing even with assist off.
//   - ramp_assist_stretch_tick() only RECORDS, in seconds, how long the
//     existing lock has held the setpoint during an actual ramp (not a
//     dwell -- sec 7.3's dwell credit is a separate accumulator, below).
//     It never changes target_c or the segment's ramp rate either. Gated on
//     ramp_assist_cfg_enabled(): with the flag off, the lock still runs
//     exactly as it always has (7.1's guarantee is and remains
//     unconditional), this file just does not count that time as "assist".
//   - ramp_assist_stretch_rate_c_per_s() IS the sec 7.2 control behaviour:
//     it reads the sustained-lagging zones' own achieved climb rate
//     (lag_held_s/lag_start_actual_c, already maintained above) and returns
//     the rate profile_executor.c's segment-stepping block should advance
//     target_c by INSTEAD of the commanded seg->ramp_c_per_hr, once ramp-
//     lock has held long enough (EXEC_SUSTAINED_LAG_S) to call the segment
//     unachievable at the commanded rate. It writes nothing itself -- the
//     caller is what actually assigns the returned rate to target_c's
//     advance, gated the same way seg->ramp_c_per_hr's ordinary advance
//     already was on `lock_ok`. The sentinel -1.0f (assist off, or no zone
//     both lagging and sustained) tells the caller to fall back to the
//     pre-existing freeze -- sec 7.1's lock, unconditionally, still
//     guarantees no zone is ever outrun regardless of whether this
//     function's stretch is what is currently moving target_c or the lock
//     alone is holding it still.
//   - ramp_assist_dwell_credit_tick() banks heat-work-weighted credit,
//     ALWAYS (same "report regardless of the flag" convention as the lag
//     functions above) -- it writes only zone_runtime_t.dwell_credit_s,
//     never target_c/segment_elapsed_s/dwelling, so dwell TIMING cannot be
//     affected by this function running or not.
//   - ramp_assist_dwell_credit_spend() is the one function in this file
//     whose RETURN VALUE is gated on ramp_assist_cfg_enabled() -- see its
//     own doc comment (profile_executor_internal.h) for exactly what stays
//     unconditional (the credit reset) vs. what is gated (the nonzero
//     spend). Its caller (profile_executor.c's dwelling-transition code)
//     is what actually turns that return value into a shortened dwell.
//
// HARD REFUSAL (sec 7.2's "a target above the kiln's permitted maximum is a
// hard refusal, never stretched"): enforced entirely by profile_executor_
// run.c's existing max_temp_c re-check at firing start, not by anything
// here. Because none of the functions below ever writes target_c/seg->
// target_c, there is no code path in this file that COULD push the
// commanded target past what that start-time refusal already allowed
// through -- the constraint holds by construction, not by an added runtime
// check.
#include "profile_executor_internal.h"
#include "zone_guard_floor.h" /* ONESETUP */
#include "profile_trims.h" /* profile_peak_segment_index() */

#include <math.h>
#include <string.h>

#include "cone_table.h"

void ramp_assist_zone_lag_tick(zone_runtime_t *z, bool lagging_now, float dt_s)
{
    ramp_assist_zone_lag_tick_ex(z, lagging_now, dt_s, false);
}

/* EA C4 (docs/ELEMENT_AGING_PLAN.md F3): the ramp lock holds a zone at the
 * band edge, so sensor noise drops it out of "lagging" well inside 30 s and
 * lag_held_s reset every time. With stretch on, lag_held_s now resets only
 * after the zone has been continuously not lagging for EXEC_SUSTAINED_LAG_S;
 * shorter gaps freeze it. stretch_on false = the old reset-on-any-gap rule. */
void ramp_assist_zone_lag_tick_ex(zone_runtime_t *z, bool lagging_now, float dt_s, bool stretch_on)
{
    if (!lagging_now) {
        if (stretch_on && z->lag_held_s > 0.0f) {
            z->lag_clear_s += dt_s;
            if (z->lag_clear_s < EXEC_SUSTAINED_LAG_S) {
                return; /* flicker: keep lag_held_s and lag_sustained */
            }
        }
        z->lag_held_s = 0.0f;
        z->lag_sustained = false;
        z->lag_clear_s = 0.0f;
        return;
    }
    z->lag_clear_s = 0.0f;
    if (z->lag_held_s <= 0.0f) {
        /* Rising edge -- snapshot the temperature this lag started from, so
         * a caller reporting an achieved rate later has a baseline. actual_c
         * is already this tick's fresh reading (profile_executor.c's
         * reading loop runs before the lock/lag update), so this is the
         * temperature AT the first lagging tick, not one tick stale. */
        z->lag_start_actual_c = z->actual_c;
    }
    z->lag_held_s += dt_s;
    z->lag_sustained = (z->lag_held_s >= EXEC_SUSTAINED_LAG_S);
}

float ramp_assist_drift_band_base_c(float configured_drift_c, float lock_band_c, bool extend)
{
    float base = (configured_drift_c > 0.0f) ? configured_drift_c : THERMAL_GUARD_DRIFT_HYSTERESIS_C;
    float lock = (lock_band_c > 0.0f) ? lock_band_c : PROFILE_EXECUTOR_RAMP_LOCK_BAND_C;
    float ext = lock + THERMAL_GUARD_DRIFT_LOCK_EXTEND_C;
    return (extend && ext > base) ? ext : base;
}

/* actual + guard 4's lock-widened limit - 2 C. Guard 4 reads raw_c, and profile_executor_guard_drift_band_c adds the offset (actual - raw)
 * only up to 30 C, so an offset above 30 C makes the real gap in guard 4's frame exceed the limit by (off - 30): subtract it, and the
 * "a stretch never causes a guard-4 trip" bound holds for every offset (the 2 C margin is kept). NaN or negative offset counts 0. */
float ramp_assist_stretch_gap_cap_c(float actual_c, float configured_drift_c, float lock_band_c, float offset_c)
{
    float off = (offset_c > 0.0f) ? offset_c : 0.0f;
    float excess = (off > THERMAL_GUARD_DRIFT_OFFSET_CAP_C) ? (off - THERMAL_GUARD_DRIFT_OFFSET_CAP_C) : 0.0f;
    return actual_c + ramp_assist_drift_band_base_c(configured_drift_c, lock_band_c, true) - 2.0f - excess;
}

float ramp_assist_stretch_cap_c(uint8_t lagging_mask, uint8_t valid_mask, uint8_t nzones, const float *actual_c,
                                const float *configured_drift_c, const float *lock_band_c, const float *offset_c)
{
    float cap = INFINITY;
    for (uint8_t zi = 0; zi < nzones; zi++) {
        if ((lagging_mask & (1u << zi)) == 0 || (valid_mask & (1u << zi)) == 0) continue;
        float c = ramp_assist_stretch_gap_cap_c(actual_c[zi], configured_drift_c[zi], lock_band_c[zi], offset_c[zi]);
        if (c < cap) cap = c;
    }
    return cap;
}

float ramp_assist_stretch_target_c(float target_c, float direction, float stretch_rate_c_per_s,
                                   float commanded_c_per_s, float dt_s, float cap_c)
{
    float rate = (stretch_rate_c_per_s < commanded_c_per_s) ? stretch_rate_c_per_s : commanded_c_per_s;
    float nt = target_c + direction * rate * dt_s;
    if (direction > 0.0f && nt > cap_c) {
        nt = (cap_c > target_c) ? cap_c : target_c;
    }
    return nt;
}

void ramp_assist_stretch_tick(s_exec_state_t *ex, uint8_t segment_index, bool assist_enabled,
                              bool ramping_now, bool lock_held_now, float dt_s)
{
    if (!assist_enabled || !ramping_now || !lock_held_now) {
        return;
    }
    if (segment_index < PROFILE_MAX_SEGMENTS) {
        ex->stretch_by_segment_s[segment_index] += dt_s;
    }
    ex->stretch_total_s += dt_s;
}

// PID_EXPANSION_PLAN.md sec 7.2: auto-stretch, the actual control behaviour.
// Returns the rate (degC/s, always >= 0 -- direction is the caller's problem,
// same convention seg->ramp_c_per_hr already uses) the currently-lagging
// zones have ACTUALLY been achieving, for the caller to advance target_c by
// instead of the commanded seg->ramp_c_per_hr when ramp-lock (sec 7.1) would
// otherwise hold the setpoint indefinitely -- or the sentinel -1.0f when no
// stretch should happen (assist off, or no zone has lagged long enough to
// call the segment "unachievable" rather than "momentarily behind").
//
// Deliberately gates on lag_sustained (EXEC_SUSTAINED_LAG_S, ~30s), not the
// instantaneous lagging_mask bit alone: a brief hold during normal PID
// settling is not evidence the SCHEDULE is wrong, only that this tick is.
// Stretching on every momentary hold would make the setpoint's rate noisy
// tick to tick; waiting for "sustained" means auto-stretch only engages once
// ramp-lock has already proven it would otherwise hold indefinitely.
//
// The achieved rate is (actual_c - lag_start_actual_c) / lag_held_s -- the
// zone's own average climb since lag onset, exactly the arithmetic lag_
// start_actual_c was captured for (see its own doc comment,
// profile_executor_internal.h). Clamped to >= 0 so a zone that is
// momentarily falling (a load-cap window, a brief guard interaction) never
// pushes target_c backward -- the worst case degrades to "stretch adds zero
// distance this tick", not "the schedule runs in reverse".
//
// Takes the MINIMUM across every active, non-faulted, sustained-lagging
// zone -- the same conservative "never outrun the slowest one" direction
// sec 7.3's dwell-credit spend already uses (ramp_assist_dwell_credit_
// spend()) -- so a healthy zone's fast recent average can never make target_c
// outrun a genuinely-stuck neighbour sharing the same shared target_c.
//
// Never writes anything -- purely a read of already-updated zone_runtime_t
// state (lag_held_s/lag_start_actual_c/lag_sustained, all maintained by
// ramp_assist_zone_lag_tick() above, which the caller runs first each tick).
// This is also why the hard refusal (sec 7.2: a target above max_temp_c is
// never stretched) needs no check here: the caller clamps the resulting
// target_c to seg->target_c exactly as it always has (the "reached" logic in
// profile_executor.c's segment-stepping block is untouched by this
// function), and max_temp_c is already enforced against seg->target_c itself
// at firing start (profile_executor_run.c) -- there is no path through this
// function that could produce a target_c beyond what that start-time check
// already allowed.
float ramp_assist_stretch_rate_c_per_s(s_exec_state_t *ex, uint8_t lagging_mask, bool assist_enabled)
{
    if (!assist_enabled) {
        return -1.0f;
    }
    float min_rate_c_per_s = -1.0f; /* sentinel: "no sustained-lagging zone seen yet" */
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        zone_runtime_t *z = &ex->zones[zi];
        if (!z->active || z->faulted) {
            continue;
        }
        if ((lagging_mask & (uint8_t)(1u << zi)) == 0) {
            continue;
        }
        if (!z->lag_sustained || z->lag_held_s <= 0.0f) {
            continue;
        }
        float rate_c_per_s = (z->actual_c - z->lag_start_actual_c) / z->lag_held_s;
        if (rate_c_per_s < 0.0f) {
            rate_c_per_s = 0.0f; /* never let a falling zone run the schedule backward */
        }
        if (min_rate_c_per_s < 0.0f || rate_c_per_s < min_rate_c_per_s) {
            min_rate_c_per_s = rate_c_per_s;
        }
    }
    return min_rate_c_per_s;
}


// PID_EXPANSION_PLAN.md sec 7.3: dwell credit accrual. Ports tools/PcTools/
// src/kilnctrl/ramp_assist.py's RampStep branch (~line 366-390) tick for
// tick:
//   in_band = band_bottom <= actual_c < target_c
//   if behind_schedule and in_band: credit += heat_work_weight(actual_c, target_c) * dt
// `segment_target_c` is the caller's seg->target_c (this ramp segment's
// final target), not the moving s_exec.target_c -- see this function's
// declaration comment (profile_executor_internal.h). ALWAYS runs regardless
// of ramp_assist_cfg_enabled(); the caller decides what to do with the
// accumulated total (ramp_assist_dwell_credit_spend(), below).
//
// DELIBERATELY NOT the ramp-lock's `lagging_now` (sec 7.1's `(target_c -
// actual_c) > EXEC_RAMP_LOCK_BAND_C`, 25C for every shipped config). That
// band and this credit gate answer two different questions and must stay
// two different booleans:
//   - ramp-lock's lagging_now: "is the zone SO far behind that the schedule
//     must freeze" -- correctly a wide band, and it must stay wide; it is
//     also what auto-stretch, the warning surfaces and the event log key
//     off of, and none of that changes here.
//   - this gate (`behind_schedule_now`): "is the zone behind AT ALL, however
//     slightly" -- deliberately narrow (zero), because the credit itself is
//     already scoped tight by `in_band` (half a cone step below
//     segment_target_c) and weighted by actual heat-work
//     (cone_table_heat_work_weight()). Tying it to the 25C lock band instead
//     made credit and in_band mutually exclusive: during a ramp, target_c <=
//     segment_target_c, so a lock-lagging zone is always >25C below
//     segment_target_c, while in_band requires being within half a cone
//     step -- under 25C everywhere in the Orton table except cone 019.
//     Measured result before this fix: credit was exactly zero at bisque,
//     cone 6 and cone 10, at every mass loading tested. See the commit this
//     function's history points at for the full measurement.
//
// If a future change makes this parameter track the ramp-lock band again
// (by reusing `lagging_now`, or by widening `behind_schedule_now`'s
// definition past "actual_c < target_c"), it will silently zero out dwell
// credit again exactly as before -- test_ramp_assist_credit_not_ramp_lock_
// gated in test_profile_executor_prestart.c exists to catch that.
void ramp_assist_dwell_credit_tick(zone_runtime_t *z, bool ramping_now, bool behind_schedule_now,
                                   float segment_target_c, float dt_s)
{
    if (!ramping_now || !behind_schedule_now) {
        return;
    }
    float band_bottom_c;
    if (cone_table_band_bottom_c(segment_target_c, &band_bottom_c) != CONE_TABLE_OK) {
        /* Out of the cone table's covered range -- cone_table reports this
         * explicitly (CONE_TABLE_ERR_OUT_OF_RANGE_LOW/HIGH), so the correct
         * behaviour is "no credit, no crash", never a silent/garbage band. */
        return;
    }
    bool in_band = (z->actual_cal_c >= band_bottom_c) && (z->actual_cal_c < segment_target_c);
    if (!in_band) {
        return;
    }
    /* REMOVED (2026-09-03, opus review of commit 5312e14, "DEFECT 2"): this
     * used to also fill a second "audit" accumulator via its own duplicate
     * cone_table_heat_work_weight() call. Deleted rather than kept -- see
     * zone_runtime_t's doc comment (profile_executor_internal.h, right
     * after dwell_credit_s) for the full justification. Real protection
     * against a wrong Ea/band/weight-function/dt now comes from
     * test_profile_executor_prestart.c's hand-computed weight pins. */
    float w;
    if (cone_table_heat_work_weight(z->actual_cal_c, segment_target_c, &w) == CONE_TABLE_OK) {
        z->dwell_credit_s += w * dt_s;
    }
}

// PID_EXPANSION_PLAN.md sec 7.3: dwell credit spend, called exactly once per
// dwell entry (profile_executor.c's dwelling-transition code, both the
// normal ramp-reaches-target case and the ramp_c_per_hr<=0 instant-jump
// case -- see that call site's own comment). Mirrors ramp_assist.py's
// DwellStep branch (~line 424-432):
//   spend = z.credit_s if apply_dwell_credit else 0.0
//   spend = min(spend, nominal_s)
//   z.dwell_remaining_s = nominal_s - spend
//   z.credit_s = 0.0
// with one firmware-specific adaptation: this executor has ONE shared
// segment_elapsed_s/dwelling pair across every active zone (unlike ramp_
// assist.py's independent per-zone dwell timers), so the single spend
// value applied to that shared timer is the MINIMUM of every active,
// non-faulted zone's own banked credit -- never any zone's alone. That is
// the conservative direction (matches cone_table.h's own documented
// under-credit-is-safe stance): no zone is ever credited for heat work it
// did not itself accrue, at the cost of a heavily-lagging zone's slower
// neighbour capping everyone's payback.
float ramp_assist_dwell_credit_spend(s_exec_state_t *ex, float nominal_dwell_s, bool assist_enabled)
{
    float min_credit_s = -1.0f; /* sentinel: "no active zone seen yet" */
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        zone_runtime_t *z = &ex->zones[zi];
        if (!z->active || z->faulted) {
            continue;
        }
        if (z->monitor_only) {
            continue; /* SPARE_RELAY_ONOFF_PLAN.md sec 10: never accrues credit, must not floor the minimum */
        }
        if (min_credit_s < 0.0f || z->dwell_credit_s < min_credit_s) {
            min_credit_s = z->dwell_credit_s;
        }
        /* "Spent once", unconditionally -- see this function's declaration
         * comment for why this reset happens even with assist_enabled ==
         * false (matches ramp_assist.py's z.credit_s = 0.0 outside its own
         * apply_dwell_credit branch). */
        z->dwell_credit_s = 0.0f;
    }
    if (min_credit_s < 0.0f) {
        return 0.0f; /* no active zones -- nothing to spend */
    }
    if (!assist_enabled) {
        return 0.0f; /* the one gated half of dwell credit -- see ramp_assist_cfg.h */
    }
    float spend = min_credit_s;
    if (spend < 0.0f) spend = 0.0f;               /* never a negative dwell */
    if (nominal_dwell_s < 0.0f) nominal_dwell_s = 0.0f;
    if (spend > nominal_dwell_s) spend = nominal_dwell_s; /* clamp to the nominal dwell */
    return spend;
}

// PID_EXPANSION_PLAN.md sec 7.6: bounded in-dwell dwell credit -- the read
// half. See these three functions' own declaration comments (profile_
// executor_internal.h, right after ramp_assist_dwell_credit_spend()) for the
// two-bound safety argument; this file only implements the arithmetic.

float ramp_assist_dwell_credit_peek_min_s(const s_exec_state_t *ex)
{
    float min_credit_s = -1.0f; /* sentinel: "no active zone seen yet" */
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &ex->zones[zi];
        if (!z->active || z->faulted || z->monitor_only) {
            continue;
        }
        if (min_credit_s < 0.0f || z->dwell_credit_s < min_credit_s) {
            min_credit_s = z->dwell_credit_s;
        }
        /* Deliberately no reset here -- that is exactly what makes this a
         * "peek", safe to call every tick of a dwell. */
    }
    if (min_credit_s < 0.0f) {
        return 0.0f; /* no active zones */
    }
    return min_credit_s;
}

float ramp_assist_dwell_credit_total_spend_s(const s_exec_state_t *ex, float entry_applied_s,
                                             float cap_s)
{
    if (entry_applied_s < 0.0f) entry_applied_s = 0.0f;
    if (cap_s < 0.0f) cap_s = 0.0f;
    float live_topup_s = ramp_assist_dwell_credit_peek_min_s(ex);
    if (live_topup_s < 0.0f) live_topup_s = 0.0f;
    float total_s = entry_applied_s + live_topup_s;
    /* Bound 1: never more than cap_s, however large entry_applied_s or the
     * live top-up are individually or combined. */
    if (total_s > cap_s) {
        total_s = cap_s;
    }
    return total_s;
}

/* WP6b (plan 4.8): the reference an arrival-type check uses for one zone: min(shared, own) = shared + min(trim, 0). A
 * positive trim never raises it (a trimmed-up zone must not delay arrival, dwell start or finish); a negative trim lowers it
 * to the zone's own setpoint. Zero trim: exactly `shared`. */
float exec_zone_arrival_ref_c(const zone_runtime_t *z, float shared_c)
{
    return (z->trim_applied_c < 0.0f) ? (shared_c + z->trim_applied_c) : shared_c;
}

/* WP6b: the reference a too-hot (above band) check uses: max(shared, own) = shared + max(trim, 0). A positive trim raises it (a
 * zone held at its own higher setpoint is not too hot); a negative trim never lowers it (it must not restart the dwell timer or
 * make a zone look above band when it is not). Zero trim: exactly `shared`. */
float exec_zone_hot_ref_c(const zone_runtime_t *z, float shared_c)
{
    return (z->trim_applied_c > 0.0f) ? (shared_c + z->trim_applied_c) : shared_c;
}

/* WP6b: the zone's own setpoint for an error or too-hot comparison: shared + trim. Zero trim: exactly `shared`. */
float exec_zone_own_ref_c(const zone_runtime_t *z, float shared_c)
{
    return shared_c + z->trim_applied_c;
}

bool ramp_assist_dwell_target_reached(const s_exec_state_t *ex)
{
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &ex->zones[zi];
        if (!z->active || z->faulted || z->monitor_only || z->rt_active) {
            continue; /* a monitor-only zone cannot reach the heated target; a ride-through zone has no reading (decision 71) */
        }
        if (!z->actual_valid || z->actual_c < exec_zone_arrival_ref_c(z, ex->target_c)) {
            return false; /* Bound 2: not every active zone is there yet */
        }
    }
    return true; /* every active, non-faulted zone has reached target_c (or there are none) */
}

bool ramp_assist_dwell_too_hot(const s_exec_state_t *ex)
{
    return ex->dwelling && ex->dwell_arrived_hot && ramp_assist_zones_above_band(ex);
}

/* g4cool: this zone's natural cooling rate with the heat off at its current temperature, 60 x (T - Tamb) / tau, with the zone's model tau
 * (ff_enabled means a validated model is present; ff_k_dc only gates its presence; for a loss-model zone ff_tau_s is already the tau at the setpoint)
 * or, with no usable model (no model, an executor autotune run, tau non-finite or under 60 s), the slowest assumed kiln tau (thermal_guard.h). */
float exec_zone_natural_cool_rate(const zone_runtime_t *z, float temp_c, float ambient_c)
{
    const bool model = z->ff_enabled && z->ff_k_dc > 0.0f;
    return thermal_guard_natural_cool_rate(temp_c, ambient_c, model ? z->ff_tau_s : 0.0f);
}

/* coolend: the same with the tau clamped to the no-model default: decides which of guard 4's rules judges (the switch point). */
float exec_zone_natural_cool_rate_tail(const zone_runtime_t *z, float temp_c, float ambient_c)
{
    const bool model = z->ff_enabled && z->ff_k_dc > 0.0f;
    return thermal_guard_natural_cool_rate_tail(temp_c, ambient_c, model ? z->ff_tau_s : 0.0f);
}

#if defined(_MSC_VER)
#define HOT_NOINLINE
#else
#define HOT_NOINLINE __attribute__((noinline))
#endif
/* CL-03 no-progress bound (owner ruling 2026-12-20, coolend). The wait for a too-hot kiln ends when every zone holding it has its heat off, sits BELOW guard 4's switch point (read from guard 4's own cooling-window state)
 * (thermal_guard_g4_tail: there the model says the kiln cannot reliably fall 0.5 C per 600 s, so guard 4 judges only "not rising") and its measured reading (actual minus the lag
 * lead) neither fell nor rose for a whole EXEC_HOT_WAIT_WINDOW_S. Not a fault: the run continues, the dwell timer runs, and hot_stop_zone / hot_stop_c record where it started.
 * The reference ratchets only on a real change: a fall of EXEC_HOT_WAIT_FALL_C (progress) or a rise of EXEC_HOT_WAIT_RISE_C (that is guard 4 / guard 3's business, the wait goes on)
 * restart the window, so noise of under 0.5 C peak to peak around a flat reading can never restart it. A zone with its heat on, or above the switch point (guard 4 still judges
 * its fall), makes the whole tick not count and clears the window. Invalid and ride-through ticks freeze it. Resume clears it (profile_executor_status.c). */
HOT_NOINLINE bool ramp_assist_dwell_too_hot_tick(s_exec_state_t *ex, float dt_s)
{
    if (!ex->dwelling || !ex->dwell_arrived_hot) {
        ex->hot_win_s = 0.0f;
        ex->hot_ref_c = NAN;
        return false;
    }
    float hot_m = NAN;
    int hot_zone = -1;
    bool freeze = false, blocked = false;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &ex->zones[zi];
        if (!z->active || z->faulted || z->monitor_only || !profile_executor_zone_drives_run(zi)) continue;
        if (z->rt_active) continue; /* decision 71: a ride-through zone has no reading and does not hold the wait (as ramp_assist_zones_above_band) */
        if (!z->actual_valid) { freeze = true; continue; } /* a transient invalid reading freezes the window */
        const float above = z->actual_c - exec_zone_hot_ref_c(z, ex->target_c);
        if (above - EXEC_RAMP_LOCK_BAND_C(zi) <= 0.0f) continue;
        if (z->guard_state.drift_in_band) continue; /* guard 4 says this zone is in its band (calibration offset, configured band): guard 4 never judges it, so it cannot hold this wait either */
        const float m = z->actual_c - (isfinite(z->tc_lag_corr_c) ? z->tc_lag_corr_c : 0.0f);
        /* one decision: guard 4's own state (cool_tail_live: heat off, above its band, judged by the tail rule); not recomputed here */
        const bool tail_judged = z->guard_state.cool_tail_live;
        if (!tail_judged) { blocked = true; continue; }
        if (isnan(hot_m) || m > hot_m) { hot_m = m; hot_zone = (int)zi; }
    }
    if (blocked) { /* a holding zone has heat on or is above the switch point: this bound does not apply, the wait goes on */
        ex->hot_win_s = 0.0f;
        ex->hot_ref_c = NAN;
        return true;
    }
    if (isnan(hot_m)) { /* no valid above-band zone: not too hot (or only invalid readings: the ramp lock's business) */
        if (!freeze) { ex->hot_win_s = 0.0f; ex->hot_ref_c = NAN; }
        return false;
    }
    if (isnan(ex->hot_ref_c) || hot_m <= ex->hot_ref_c - EXEC_HOT_WAIT_FALL_C || hot_m >= ex->hot_ref_c + EXEC_HOT_WAIT_RISE_C) {
        ex->hot_ref_c = hot_m;
        ex->hot_win_s = 0.0f;
    } else if (!freeze) {
        ex->hot_win_s += dt_s;
    }
    if (ex->hot_win_s >= EXEC_HOT_WAIT_WINDOW_S) {
        ex->hot_stop_c = hot_m;
        ex->hot_stop_zone = (int8_t)hot_zone;
        ex->hot_stop_seg = ex->segment_index;
        ex->dwell_arrived_hot = false;
        ex->hot_win_s = 0.0f;
        ex->hot_ref_c = NAN;
        return false;
    }
    return true;
}

bool ramp_assist_zones_above_band(const s_exec_state_t *ex)
{
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &ex->zones[zi];
        if (!z->active || z->faulted || z->monitor_only || z->rt_active || !profile_executor_zone_drives_run(zi)) { /* decision 71: a ride-through zone's reading must not reset the hold; coolend: an on/off zone does not follow the shared setpoint (and guard 4 never watches it), it cannot hold the wait */
            continue;
        }
        /* An invalid reading says nothing about direction; the ramp lock
         * already holds the schedule for it. */
        if (z->actual_valid && (z->actual_c - exec_zone_hot_ref_c(z, ex->target_c)) > EXEC_RAMP_LOCK_BAND_C(zi)) {
            return true;
        }
    }
    return false;
}

/* ---- EA C3: arrival-gated hold (docs/ELEMENT_AGING_PLAN.md F2) ------------------------------ */

/* Stall detector, called every tick per active zone. No duty condition (a real cone-10 kiln runs
 * near 100% duty at the top even healthy): a zone is "stalled" when its signed rise over the last
 * EXEC_ARRIVAL_SETTLE_WINDOW_S, measured as a slope between the first and last 30 s averages of a
 * 10-bucket ring (not two single samples), is under EXEC_ARRIVAL_STALL_RATE_C_PER_MIN. Falling
 * counts as stalled. Needs a full window of valid readings; an invalid reading restarts it. The
 * caller restarts it (arrival_settle_reset) at dwell entry, segment change and pause/resume. */
void arrival_settle_reset(zone_runtime_t *z)
{
    z->settle_nb = 0;
    z->settle_acc = 0.0f;
    z->settle_acc_s = 0.0f;
    z->settle_stalled = false;
    z->finish_short = z->weak_released && z->finish_short; /* WP-WZ: a released zone keeps its latch across NaN glitches and dwell restarts */
    z->finish_short_low_duty_s = 0.0f;
}

/* EA-14: while the arrival hold's stall window is still filling (settle_nb < full, so at most 300 s
 * per dwell), guard 1 must not trip on a rise shortfall; the window slides instead. */
bool arrival_g1_defer(bool arrival_waiting, uint8_t settle_nb)
{
    return arrival_waiting && settle_nb < EXEC_ARRIVAL_SETTLE_BUCKETS;
}

/* EA-14 review: the settle window resets on every NaN reading, so intermittent NaN could re-arm the
 * deferral indefinitely. Total deferral is capped per dwell at EXEC_ARRIVAL_SETTLE_WINDOW_S seconds;
 * the counter resets only at dwell entry / resume / run start (arrival_gate_tick). */
bool arrival_g1_defer_tick(zone_runtime_t *z, bool arrival_waiting, float dt_s)
{
    if (!arrival_g1_defer(arrival_waiting, z->settle_nb)) return false;
    if (z->g1_defer_s >= EXEC_ARRIVAL_SETTLE_WINDOW_S) return false;
    z->g1_defer_s += dt_s;
    return true;
}

/* EA-11 cross-check (owner 2026-11-19): a stalled zone latches finish-short only if at least one
 * OTHER valid zone reading is within EXEC_FINISH_SHORT_PEER_C of it and is itself stalled or in
 * the arrival band. A lone low zone (slipped TC) or a single-TC kiln never latches. The Pico TC
 * reading is not available to the executor, so only other zones corroborate. */
bool arrival_finish_short_corroborated(const s_exec_state_t *ex, uint8_t zi, float target_c)
{
    const zone_runtime_t *self = &ex->zones[zi];
    for (uint8_t pi = 0; pi < MAX31856_CHANNEL_COUNT; pi++) {
        const zone_runtime_t *p = &ex->zones[pi];
        if (pi == zi || !p->active || p->faulted || p->rt_active || isnan(p->actual_c)) continue;
        /* EA-14 review: a monitor-only (or on/off) peer does not drive the run, so it cannot corroborate. */
        if (!profile_executor_zone_drives_run(pi)) continue;
        if (fabsf(p->actual_c - self->actual_c) > EXEC_FINISH_SHORT_PEER_C) continue;
        float band_c = (p->guard_cfg.progress_band_c > 0.0f) ? p->guard_cfg.progress_band_c : 3.0f;
        if (arrival_zone_ok(p->actual_c, exec_zone_arrival_ref_c(p, target_c), band_c, p->settle_stalled)) return true; /* WP6b: target_c is the shared value; each peer against its own min(shared, own) */
    }
    return false;
}

/* WP-WZ re-review MED: a latch that spans segments must keep the EA-11 cross-check alive. True while another valid driving zone reads
 * within EXEC_FINISH_SHORT_PEER_C of this one (the proximity half of arrival_finish_short_corroborated, valid in any segment). */
bool arrival_finish_short_peer_near(const s_exec_state_t *ex, uint8_t zi)
{
    const zone_runtime_t *self = &ex->zones[zi];
    for (uint8_t pi = 0; pi < MAX31856_CHANNEL_COUNT; pi++) {
        const zone_runtime_t *p = &ex->zones[pi];
        if (pi == zi || !p->active || p->faulted || p->rt_active || isnan(p->actual_c) || !profile_executor_zone_drives_run(pi)) continue;
        if (fabsf(p->actual_c - self->actual_c) <= EXEC_FINISH_SHORT_PEER_C) return true;
    }
    return false;
}

void arrival_finish_short_clear_all(s_exec_state_t *ex)
{
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        ex->zones[zi].finish_short = ex->zones[zi].weak_released && ex->zones[zi].finish_short; /* WP-WZ: survives pause/resume */
        ex->zones[zi].finish_short_used = false;
    }
}

/* WP7a: 300 s duty mean (same ten 30 s buckets as settle_ring, but not reset with the stall window). */
static void duty_mean_tick(zone_runtime_t *z, float duty, float dt_s)
{
    if (isnan(duty) || dt_s <= 0.0f) return;
    z->duty_acc += duty * dt_s;
    z->duty_acc_s += dt_s;
    if (z->duty_acc_s < EXEC_ARRIVAL_SETTLE_BUCKET_S) return;
    const float avg = z->duty_acc / z->duty_acc_s;
    z->duty_acc = 0.0f;
    z->duty_acc_s = 0.0f;
    if (z->duty_nb >= EXEC_ARRIVAL_SETTLE_BUCKETS) {
        for (uint8_t i = 1; i < EXEC_ARRIVAL_SETTLE_BUCKETS; i++) z->duty_ring[i - 1] = z->duty_ring[i];
        z->duty_nb = EXEC_ARRIVAL_SETTLE_BUCKETS - 1;
    }
    z->duty_ring[z->duty_nb++] = avg;
}

/* L6: a pause (relays off, no ticks) breaks the 300 s window; restart it on resume, like the stall windows (settle_ring). */
void zone_duty_mean_reset(zone_runtime_t *z)
{
    z->duty_nb = 0;
    z->duty_acc = 0.0f;
    z->duty_acc_s = 0.0f;
}

bool zone_duty_mean_300s(const zone_runtime_t *z, float *out)
{
    if (out) *out = 0.0f;
    if (z->duty_nb == 0) return false;
    float s = 0.0f;
    for (uint8_t i = 0; i < z->duty_nb; i++) s += z->duty_ring[i];
    if (out) *out = s / (float)z->duty_nb;
    return true;
}

void arrival_settle_tick(zone_runtime_t *z, float actual_c, float duty, float dt_s)
{
    if (!isnan(actual_c)) duty_mean_tick(z, duty, dt_s); /* WP7a: valid-reading ticks only */
    /* No duty threshold for the stall rule (cone-10 kilns run ~100% healthy). Duty only matters to
     * the finish-short latch: below 0.5 it clears. */
    if (z->finish_short && !isnan(actual_c)) {
        /* The 10 C fall clears at once; low duty must persist (EA-15, relay-cycling zones dip). */
        z->finish_short_low_duty_s = (duty < EXEC_FINISH_SHORT_DUTY_MIN) ? z->finish_short_low_duty_s + dt_s : 0.0f;
        if (actual_c < z->finish_short_c - EXEC_FINISH_SHORT_DROP_C ||
            z->finish_short_low_duty_s >= EXEC_FINISH_SHORT_LOW_DUTY_CLEAR_S) {
            z->finish_short = false;
        }
    }
    if (isnan(actual_c)) {
        arrival_settle_reset(z);
        return;
    }
    z->settle_acc += actual_c * dt_s;
    z->settle_acc_s += dt_s;
    if (z->settle_acc_s < EXEC_ARRIVAL_SETTLE_BUCKET_S) {
        return;
    }
    float avg = z->settle_acc / z->settle_acc_s;
    z->settle_acc = 0.0f;
    z->settle_acc_s = 0.0f;
    if (z->settle_nb >= EXEC_ARRIVAL_SETTLE_BUCKETS) {
        for (uint8_t i = 1; i < EXEC_ARRIVAL_SETTLE_BUCKETS; i++) z->settle_ring[i - 1] = z->settle_ring[i];
        z->settle_nb = EXEC_ARRIVAL_SETTLE_BUCKETS - 1;
    }
    z->settle_ring[z->settle_nb++] = avg;
    if (z->settle_nb >= EXEC_ARRIVAL_SETTLE_BUCKETS) {
        float span_min = (float)(EXEC_ARRIVAL_SETTLE_BUCKETS - 1) * EXEC_ARRIVAL_SETTLE_BUCKET_S / 60.0f;
        float rise = (z->settle_ring[EXEC_ARRIVAL_SETTLE_BUCKETS - 1] - z->settle_ring[0]) / span_min;
        z->settle_stalled = rise < EXEC_ARRIVAL_STALL_RATE_C_PER_MIN;
    } else {
        z->settle_stalled = false;
    }
}

/* One zone satisfies the arrival gate: at or above target - band (one-sided, overshoot never
 * blocks) or settled. An invalid (NaN) reading never satisfies. */
bool arrival_zone_ok(float actual_c, float target_c, float band_c, bool settled)
{
    if (isnan(actual_c)) {
        return false;
    }
    return (actual_c >= target_c - band_c) || settled;
}

/* A heating segment: ZONE_RAMP whose target is above the previous ZONE_RAMP segment's target (or
 * above run_start_c for the first). Cooling and flat segments are untouched by C3. */
bool arrival_segment_is_heating(const profile_segment_t *segs, uint8_t count, uint8_t index, float run_start_c)
{
    if (index >= count || segs[index].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) {
        return false;
    }
    float prior_c = run_start_c;
    for (int i = (int)index - 1; i >= 0; i--) {
        if (segs[i].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP) {
            prior_c = segs[i].target_c;
            break;
        }
    }
    return segs[index].target_c > prior_c;
}

/* WT-COOL-G12: the CURRENT segment is a falling ramp segment (its target is below the previous ramp segment's target, or below the run start for the first). */
bool arrival_segment_is_cooling(const profile_segment_t *segs, uint8_t count, uint8_t index, float run_start_c)
{
    if (index >= count || segs[index].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) {
        return false;
    }
    float prior_c = run_start_c;
    for (int i = (int)index - 1; i >= 0; i--) {
        if (segs[i].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP) {
            prior_c = segs[i].target_c;
            break;
        }
    }
    return segs[index].target_c < prior_c;
}

/* Lower bound of the planned duration: every dwell plus every rate-limited ramp. A step segment
 * (ramp_c_per_hr <= 0) has no known duration here and contributes 0 (documented in
 * docs/ELEMENT_AGING_PLAN.md: the budget is conservative), so the budget is never
 * larger than the dashboard's plan (the gate opens sooner, never later, than intended). Kept
 * local instead of calling profile_feasibility_plan_curve() so this module needs no extra link.
 *
 * AUTOTUNE (AT-REMAIN review MED-1): an executor autotune run uses this too (stretch/arrival gate/weak release are
 * not gated on at_run). Its open-ended dwell (PROFILE_EXEC_AT_OPEN_DWELL_MIN, "the engine ends it") adds
 * ~8.6e9 s on purpose-by-effect: the budget is effectively unbounded, so the gate never gives up and the weak-zone
 * cap never trips while the engine owns the hold. Left as is (pinned by test_ea_c3_arrival_gate). The plan
 * curve (dashboard) treats the same dwell as unknown instead. */
float arrival_planned_lower_bound_s(const profile_segment_t *segs, uint8_t count, float start_c)
{
    float total_s = 0.0f;
    float prior_c = start_c;
    for (uint8_t i = 0; i < count; i++) {
        if (segs[i].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP) {
            if (segs[i].ramp_c_per_hr > 0.0f) {
                total_s += fabsf(segs[i].target_c - prior_c) / segs[i].ramp_c_per_hr * 3600.0f;
            }
            total_s += (float)segs[i].dwell_min * 60.0f;
            prior_c = segs[i].target_c;
        } else if (segs[i].io_blocking) {
            total_s += (float)segs[i].dwell_min * 60.0f;
        }
    }
    return total_s;
}

float arrival_budget_s(float planned_total_s, uint16_t stretch_max_pct)
{
    return planned_total_s * ((float)stretch_max_pct / 100.0f);
}

/* True while the dwell timer must wait. Pure and stateless: the memory is arrival_wait_s (this
 * gate's own budget) and stretch_total_s (ramp-time stretch). The gate waits while arrival_wait_s
 * is under budget_s AND the two together are under the overall cap of 2 * budget_s. Stretch off, a
 * non-heating segment, or every zone arrived means no wait; an exhausted budget opens the gate. */
bool arrival_gate_waits(bool stretch_on, bool heating_seg, bool all_zones_ok, float arrival_wait_s,
                        float stretch_total_s, float budget_s)
{
    if (!stretch_on || !heating_seg || all_zones_ok) {
        return false;
    }
    return arrival_wait_s < budget_s && (arrival_wait_s + stretch_total_s) < 2.0f * budget_s;
}

/* The whole C3 decision for one dwelling tick (stretch on, heating segment): returns true while the
 * dwell timer must wait. Waiting spends the stretch budget (arrival_wait_s and the per-segment
 * slot, but arrival_wait_s, not stretch_total_s). When the budget is exhausted and a zone has still not arrived, the gate opens and the
 * largest shortfall over the driving zones is recorded in ex->target_shortfall_c. The caller
 * undoes this tick's timer accumulation when this returns true. */
/* The arrival gate's per-zone predicate, shared with the witness look window (profile_executor_status.c): does zone zi hold the gate, and how far is it from the
 * segment target? false = the zone is not part of the gate (inactive, faulted, ride-through, not driving the run, weak-released). *ok = the zone has arrived (inside
 * its band, or stalled); *gap_c = actual - the zone's own arrival reference (NaN without a reading). */
bool arrival_gate_zone(const s_exec_state_t *ex, uint8_t zi, float seg_target_c, bool *ok, float *gap_c)
{
    const zone_runtime_t *z = &ex->zones[zi];
    if (!z->active || z->faulted || z->rt_active || !profile_executor_zone_drives_run(zi)) return false; /* decision 71: a ride-through zone's dead reading must not hold the gate */
    if (weak_release_zone_released(ex, zi)) return false;
    const float band_c = (z->guard_cfg.progress_band_c > 0.0f) ? z->guard_cfg.progress_band_c : 3.0f;
    const float ref_c = exec_zone_arrival_ref_c(z, seg_target_c);
    if (ok) *ok = arrival_zone_ok(z->actual_c, ref_c, band_c, z->settle_stalled);
    if (gap_c) *gap_c = isnan(z->actual_c) ? NAN : z->actual_c - ref_c;
    return true;
}

/* Can the arrival gate still hold the dwell timer on segment `seg`? Heating segment, stretch on, and budget left (see arrival_gate_waits); with every zone short. */
bool arrival_gate_can_wait(const s_exec_state_t *ex, uint8_t seg, bool stretch_on, uint16_t stretch_max_pct)
{
    if (seg >= ex->profile.segment_count) return false;
    const float budget_s = arrival_budget_s(arrival_planned_lower_bound_s(ex->profile.segments, ex->profile.segment_count, ex->run_start_c), stretch_max_pct);
    return arrival_gate_waits(stretch_on, arrival_segment_is_heating(ex->profile.segments, ex->profile.segment_count, seg, ex->run_start_c), false,
                              ex->arrival_wait_s, ex->stretch_total_s, budget_s);
}

/* Hold-stretch option B2: has the median driving zone arrived (2 of 3; the first of 2; the only zone of 1)? The cone solver designs the peak for the
 * programmed hold counted from the setpoint reaching the peak; waiting for the LAST zone adds 0.1-0.36 cone on every zone. Used only on the witness
 * segment (profile_executor.c): it frees the hold TIMER, while the gate itself, the stretch budget and the guard deferral keep waiting. */
bool arrival_gate_median_arrived(const s_exec_state_t *ex)
{
    if (ex->segment_index >= ex->profile.segment_count) return false;
    const float seg_target_c = ex->profile.segments[ex->segment_index].target_c;
    int n = 0, ok = 0;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        bool zone_ok = false;
        if (arrival_gate_zone(ex, zi, seg_target_c, &zone_ok, NULL)) {
            n++;
            if (zone_ok) ok++;
        }
    }
    return n > 0 && ok >= (n + 1) / 2;
}

bool exec_witness_segment(const s_exec_state_t *ex, uint8_t seg_idx)
{
    return ex->witness_seg != WITNESS_REC_SEG_NONE && ex->witness_seg == seg_idx;
}

/* Hold-stretch B2, one dwelling tick: should the hold TIMER wait? arrival_wait is arrival_gate_tick()'s answer (every driving zone). Off the witness segment the timer
 * waits exactly as the gate does. On it the timer starts once the median zone has arrived (or the gate does not wait) and is then latched for this dwell
 * (hold_clock_started, cleared at dwell entry / run start): later dips do not restart it. The gate, its budget and the guard deferral keep the all-zones answer. */
bool hold_clock_wait_tick(s_exec_state_t *ex, bool arrival_wait)
{
    if (!exec_witness_segment(ex, ex->segment_index)) return arrival_wait;
    if (!arrival_wait || arrival_gate_median_arrived(ex)) ex->hold_clock_started = true;
    return arrival_wait && !ex->hold_clock_started;
}

#if defined(_MSC_VER)
#define HC_NOINLINE
#else
#define HC_NOINLINE __attribute__((noinline))
#endif
/* Status field of the witness hold clock (noinline leaf, outside the executor task path); 0 unless the run is RUNNING and dwelling on the witness segment.
 * 1: the hold timer is stopped and the hold IS stretched: (a) the ramp lock holds the dwell (a zone more than the band below the peak freezes the timer), reported whether
 * or not the all-zones gate waits (after resume, on a step peak's first ticks, with the gate budget used up); (b) the gate waits and the median zone has not arrived;
 * (c) the too-hot rule resets the timer (dwell began above target+band and a zone is still above band), so the hold is not counting.
 * 2: the gate waits for a zone but the median rule started the timer and nothing freezes or resets it: the hold runs and is NOT stretched.
 * 0: no witness peak dwell, or neither the ramp lock nor the gate holds it. */
HC_NOINLINE uint8_t exec_hold_clock_state(const s_exec_state_t *ex)
{
    if (ex->state != PROFILE_EXEC_RUNNING || !ex->dwelling || !exec_witness_segment(ex, ex->segment_index)) return 0;
    if (ex->ramp_lock_held) return 1u;
    if (!ex->arrival_gate_waited) return 0;
    if (!ex->hold_clock_started) return 1u;
    if (ex->dwell_arrived_hot && ramp_assist_zones_above_band(ex)) return 1u;
    return 2u;
}

/* B2, MED-3: a hold that ends through the median rule while the all-zones gate still waits would never reach arrival_gate_tick's gate-open write. Record the largest miss over
 * the driving zones outside the band into target_shortfall_c (dashboard note, firing stats) and set finish_short_run (run-level flag: status finish_short, adaptive-tune exclusion).
 * No per-zone latch (zones[].finish_short feeds guard 1 relief and later segments) is set here. */
/* Largest miss (C) below the arrival reference over the driving zones that sit outside their band, 0 when none. */
static float arrival_outside_band_max_c(const s_exec_state_t *ex)
{
    if (ex->segment_index >= ex->profile.segment_count) return 0.0f;
    const float seg_target_c = ex->profile.segments[ex->segment_index].target_c;
    float shortfall_c = 0.0f;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &ex->zones[zi];
        if (!z->active || z->faulted || z->rt_active || !profile_executor_zone_drives_run(zi)) continue;
        const float band_c = (z->guard_cfg.progress_band_c > 0.0f) ? z->guard_cfg.progress_band_c : 3.0f;
        const float target_c = exec_zone_arrival_ref_c(z, seg_target_c);
        if (!isnan(z->actual_c) && z->actual_c < target_c - band_c && target_c - z->actual_c > shortfall_c) shortfall_c = target_c - z->actual_c;
    }
    return shortfall_c;
}

void arrival_gate_record_short_end(s_exec_state_t *ex)
{
    if (ex->segment_index >= ex->profile.segment_count) return;
    const float shortfall_c = arrival_outside_band_max_c(ex);
    if (shortfall_c > 0.0f) {
        if (shortfall_c > ex->target_shortfall_c) ex->target_shortfall_c = shortfall_c;
        ex->finish_short_run = true;
    }
}

#define EXEC_PEAK_MISS_MIN_C 15.0f  /* no cone schedule: a peak hold that ends this far (or more) below its target is told as a miss (the ramp lock keeps a zone within 25 C of the setpoint, so 25 would never be told) */
#define EXEC_PEAK_MISS_CONES (-0.35) /* cone schedule: told when a zone is this much short of the plan's heat work, whatever its temperature */

/* True when the running segment holds the highest target of the program (the last such segment on a tie). */
static bool exec_segment_is_peak(const s_exec_state_t *ex)
{
    if (ex->segment_index >= ex->profile.segment_count) return false;
    const float t = ex->profile.segments[ex->segment_index].target_c;
    for (uint8_t i = 0; i < ex->profile.segment_count; i++) {
        if (ex->profile.segments[i].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) continue;
        if (ex->profile.segments[i].target_c > t || (ex->profile.segments[i].target_c == t && i > ex->segment_index)) return false;
    }
    return true;
}

/* Owner ruling 2026-12-28 (M1): the stretch budget ran out (arrival_budget_out), so the dwell of the PEAK step was counted while a zone was still low. When that dwell ends and a driving
 * zone is short, flag the run (status finish_short: web notice, LCD "Target not reached", run record after a reboot). Decided at the END of the hold; earlier steps are not told. With a
 * cone schedule the heat work decides, whatever the temperature (a zone 25 C under after a slow climb can sit at its cone; one that arrives late in the hold can be a cone short), else
 * the temperature. Tells only.
 * A witness peak has its own rules. target_shortfall_c becomes the miss at this end, not the largest one of the run (which is taken when the gate opens, or on an earlier step).
 * One criterion for everything the user sees: a firing whose driving zones all reached the planned heat work (within 0.35 cone) is told nothing (finish_short_quiet), whichever internal flag is set; the flags for learning stay. */
void arrival_gate_peak_end(s_exec_state_t *ex, bool timed_end)
{
    /* ARRGATE: one owner for the flag: a time end after the stretch budget ran out, or an end by the median zone's heat work (exec_hold_heat_tick), is judged here; nothing else flags the run */
    const bool miss_end = (timed_end && ex->arrival_budget_out) || ex->hh_median_end;
    ex->hh_median_end = false;
    if (!exec_segment_is_peak(ex)) return;
    const bool cone_peak = exec_witness_segment(ex, ex->segment_index); /* its misses are flagged by its own rules (record_short_end, lead rule); the "nothing to tell" judgement below is the same */
    const float seg_target_c = ex->profile.segments[ex->segment_index].target_c;
    uint8_t driving = 0u, missed = 0u;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &ex->zones[zi];
        if (!z->active || z->faulted || z->rt_active || !profile_executor_zone_drives_run(zi) || isnan(z->actual_c)) continue;
        driving |= (uint8_t)(1u << zi);
        double f_now = 0.0, f_goal = 0.0;
        if (exec_stall_heat_work(ex, zi, &f_now, &f_goal) && f_now > 0.0 && ex->wzr_cones.ln_per_cone > 0.0) {
            if (log(f_now * HOLD_HEAT_FRAC / f_goal) / ex->wzr_cones.ln_per_cone <= EXEC_PEAK_MISS_CONES) missed |= (uint8_t)(1u << zi);
        } else {
            const float band_c = (z->guard_cfg.progress_band_c > 0.0f) ? z->guard_cfg.progress_band_c : 3.0f;
            const float miss_c = exec_zone_arrival_ref_c(z, seg_target_c) - z->actual_c;
            if (miss_c > band_c && miss_c >= EXEC_PEAK_MISS_MIN_C) missed |= (uint8_t)(1u << zi);
        }
    }
    if (!cone_peak && miss_end && missed != 0u) {
        ex->finish_short_run = true;
        ex->finish_short_quiet = false;
        ex->finish_short_zones = (missed != driving) ? missed : 0u; /* named only when some zones missed and others did not */
    } else if (driving != 0u && missed == 0u) {
        ex->finish_short_quiet = true; /* no zone missed (0.35 cone, or 15 C without a cone schedule): whatever internal flag is set, the user is told nothing */
    }
    if (ex->finish_short_run && !ex->finish_short_quiet) ex->target_shortfall_c = arrival_outside_band_max_c(ex);
}

bool arrival_gate_tick(s_exec_state_t *ex, bool stretch_on, uint16_t stretch_max_pct, float dt_s)
{
    if (!stretch_on || !arrival_segment_is_heating(ex->profile.segments, ex->profile.segment_count,
                                                   ex->segment_index, ex->run_start_c)) {
        ex->arrival_gate_waited = false;
        return false;
    }
    if (ex->arrival_gate_seg != (int16_t)ex->segment_index) {
        /* Dwell entry (or first tick after a pause/resume/run start): restart every stall window. */
        ex->arrival_gate_seg = (int16_t)ex->segment_index;
        ex->arrival_gate_waited = false;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            arrival_settle_reset(&ex->zones[zi]);
            ex->zones[zi].g1_defer_s = 0.0f;
            ex->zones[zi].finish_short_used = false;
        }
    }
    const float seg_target_c = ex->profile.segments[ex->segment_index].target_c;
    bool all_ok = true;
    float shortfall_c = 0.0f;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &ex->zones[zi];
        if (!z->active || z->faulted || z->rt_active || !profile_executor_zone_drives_run(zi)) continue; /* decision 71: a ride-through zone's dead reading must not hold the gate */
        float band_c = (z->guard_cfg.progress_band_c > 0.0f) ? z->guard_cfg.progress_band_c : 3.0f;
        const float target_c = exec_zone_arrival_ref_c(z, seg_target_c);
        bool zone_ok = true;
        if (arrival_gate_zone(ex, zi, seg_target_c, &zone_ok, NULL) && !zone_ok) all_ok = false; /* the shared predicate (also the witness look window's) */
        /* Shortfall counts every driving zone outside the band, whether the gate opens by stall or
         * by budget exhaustion. */
        if (!isnan(z->actual_c) && z->actual_c < target_c - band_c) {
            float miss_c = target_c - z->actual_c;
            if (miss_c > shortfall_c) shortfall_c = miss_c;
        }
    }
    float budget_s = arrival_budget_s(
        arrival_planned_lower_bound_s(ex->profile.segments, ex->profile.segment_count, ex->run_start_c),
        stretch_max_pct);
    bool wait = arrival_gate_waits(true, true, all_ok, ex->arrival_wait_s, ex->stretch_total_s, budget_s);
    if (!wait) {
        /* The gate just opened (closed-to-open, once per zone per dwell). Only an arrival/stall opening
         * (all_ok) may latch a stalled zone outside the band; budget exhaustion never does. Either way
         * every zone is marked used so a cleared latch cannot re-arm and a later stall or sag cannot
         * latch. finish_short_used resets at dwell entry, resume and run start. */
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            zone_runtime_t *z = &ex->zones[zi];
            if (weak_release_zone_released(ex, zi)) continue; /* evaluated every dwelling tick below */
            if (z->finish_short_used) continue;
            z->finish_short_used = true;
            if (!all_ok || !z->active || z->faulted || z->rt_active || !profile_executor_zone_drives_run(zi)) continue;
            float band_c = (z->guard_cfg.progress_band_c > 0.0f) ? z->guard_cfg.progress_band_c : 3.0f;
            const float target_c = exec_zone_arrival_ref_c(z, seg_target_c);
            if (z->settle_stalled && !isnan(z->actual_c) && z->actual_c < target_c - band_c &&
                (z->guard_state.g1_probe ? z->pid_duty : z->duty) >= EXEC_FINISH_SHORT_DUTY_MIN /* round 6: a probe's forced 1.0 is not the zone's own duty */ && arrival_finish_short_corroborated(ex, zi, seg_target_c)) {
                z->finish_short = true;
                z->finish_short_seg = ex->segment_index;
                z->finish_short_c = z->actual_c;
                ex->finish_short_run = true;
            }
        }
    }
    /* WP-WZ re-review HIGH: a released zone is not part of the gate, so the closed-to-open tick above never latches it. Evaluate the same
     * rule (stalled + duty + below band + EA-11 corroboration) on every dwelling tick, once per dwell (finish_short_used), so a stalled
     * released zone gets the finish-short relief instead of a guard-1 HEATING_FAILED trip. */
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        zone_runtime_t *z = &ex->zones[zi];
        if (!weak_release_zone_released(ex, zi) || z->finish_short_used || z->finish_short) continue;
        if (!z->active || z->faulted || z->rt_active || !profile_executor_zone_drives_run(zi)) continue;
        const float band_c = (z->guard_cfg.progress_band_c > 0.0f) ? z->guard_cfg.progress_band_c : 3.0f;
        const float target_c = exec_zone_arrival_ref_c(z, seg_target_c);
        if (z->settle_stalled && !isnan(z->actual_c) && z->actual_c < target_c - band_c && (z->guard_state.g1_probe ? z->pid_duty : z->duty) >= EXEC_FINISH_SHORT_DUTY_MIN /* round 6: a probe's forced 1.0 is not the zone's own duty */ &&
            arrival_finish_short_corroborated(ex, zi, seg_target_c)) {
            z->finish_short = true;
            z->finish_short_used = true;
            z->finish_short_seg = ex->segment_index;
            z->finish_short_c = z->actual_c;
            ex->finish_short_run = true;
        }
    }
    ex->arrival_gate_waited = wait;
    if (wait) {
        if (ex->segment_index < PROFILE_MAX_SEGMENTS) {
            ex->stretch_by_segment_s[ex->segment_index] += dt_s;
        }
        ex->arrival_wait_s += dt_s;
    } else {
        if (shortfall_c > ex->target_shortfall_c) ex->target_shortfall_c = shortfall_c;
        if (!all_ok && shortfall_c > 0.0f) ex->arrival_budget_out = true; /* opened by the spent budget, not by arrival or a stall */
    }
    return wait;
}

/* The dwell-done decision, factored so the gate's effect is testable: while the arrival gate
 * waits, neither the nominal exit nor the credited early exit may fire (credit is not spent). */
bool exec_dwell_done(bool too_hot, bool arrival_wait, uint32_t elapsed_s, uint32_t nominal_s,
                     uint32_t credited_threshold_s, bool target_reached)
{
    return !too_hot && !arrival_wait &&
           ((elapsed_s >= nominal_s) || (elapsed_s >= credited_threshold_s && target_reached));
}

/* ---- WP-WZ: weak-zone equal-miss release (profile_executor_weak_release.h) ---------------------- */

bool weak_release_zone_released(const s_exec_state_t *ex, uint8_t zi)
{
    return zi < 8u && (ex->wzr.rel_mask & (uint8_t)(1u << zi)) != 0;
}

static witness_seg_t s_wzr_full[WZR_MAX_SEGS];
static wzr_fc_in_t s_wzr_fc; /* executor task only */
float weak_release_fc_hold_target_c(void) { return s_wzr_fc.hold_cap_c; } /* test seam: the held target the last forecast used for a blocking dwell after the tail */

/* Builds the whole planned schedule (ZONE_RAMP segments only) for the plan heat work. False: nothing to plan. */
static bool wzr_build_schedule(const s_exec_state_t *ex, int *n_full)
{
    const profile_segment_t *segs = ex->profile.segments;
    const uint8_t count = ex->profile.segment_count;
    int nf = 0;
    for (uint8_t i = 0; i < count && nf < PROFILE_MAX_SEGMENTS; i++) {
        if (segs[i].seg_kind == PROFILE_SEG_KIND_RELAY_IO) { /* a blocking IO dwell holds the shared target of the segment before it: that is heat work the plan counts */
            if (segs[i].io_blocking && nf > 0) s_wzr_full[nf - 1].hold_min += (float)segs[i].dwell_min;
            continue;
        }
        if (segs[i].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) continue;
        s_wzr_full[nf++] = (witness_seg_t){segs[i].target_c, segs[i].ramp_c_per_hr, (float)segs[i].dwell_min};
    }
    *n_full = nf;
    return nf > 0;
}

/* The plan tail: the first peak ZONE_RAMP segment pk and the last ZONE_RAMP segment after it within WZR_PLAN_TAIL_C of the peak (the span
 * profile_executor_weak_release.c counts in f_plan). False when the plan has no ZONE_RAMP segment. */
static bool wzr_tail_span(const s_exec_state_t *ex, int *pk_out, int *last_out)
{
    const profile_segment_t *segs = ex->profile.segments;
    const uint8_t count = ex->profile.segment_count;
    int pk = -1;
    for (uint8_t i = 0; i < count; i++) {
        if (segs[i].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) continue;
        if (pk < 0 || segs[i].target_c > segs[pk].target_c) pk = i;
    }
    if (pk < 0) return false;
    int last = pk;
    for (uint8_t i = (uint8_t)(pk + 1); i < count; i++) {
        if (segs[i].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP && segs[i].target_c >= segs[pk].target_c - WZR_PLAN_TAIL_C) last = i;
    }
    *pk_out = pk;
    *last_out = last;
    return true;
}

/* endrule2: the first ZONE_RAMP segment after the plan tail (the segments within WZR_PLAN_TAIL_C of the peak, which the rule judges) is a rate-controlled cool (falling, a rate above 0).
 * The rule then forecasts every zone's heat work through that cool (not a natural coast) and, when it ends the heating, starts the cool from the leads' commanded setpoint. A free cool
 * (rate 0) or the end of the profile keeps the natural-coast forecast. */
static bool wzr_cool_follows_peak(const s_exec_state_t *ex)
{
    int pk = 0, last = 0;
    if (!wzr_tail_span(ex, &pk, &last)) return false;
    const profile_segment_t *segs = ex->profile.segments;
    for (uint8_t i = (uint8_t)(last + 1); i < ex->profile.segment_count; i++) { /* the first segment after the plan tail */
        if (segs[i].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) continue;
        return segs[i].target_c < segs[pk].target_c && segs[i].ramp_c_per_hr > 0.0f;
    }
    return false;
}

/* endrule2: the rate-controlled cool that follows the plan tail: its rate and the temperature below which its heat work is not counted (wzr_cool_end_c). False when the
 * first ZONE_RAMP segment after the tail is a free cool (rate 0), not a cool at all, or there is none. RELAY_IO segments are skipped, as everywhere in this module. */
bool weak_release_cool_params(const s_exec_state_t *ex, float *rate, float *end_c)
{
    if (!wzr_cool_follows_peak(ex)) return false;
    int pk = 0, last = 0;
    if (!wzr_tail_span(ex, &pk, &last)) return false;
    const profile_segment_t *segs = ex->profile.segments;
    for (uint8_t i = (uint8_t)(last + 1); i < ex->profile.segment_count; i++) {
        if (segs[i].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) continue;
        *rate = segs[i].ramp_c_per_hr;
        *end_c = wzr_cool_end_c(segs[pk].target_c, segs[i].target_c);
        return true;
    }
    return false;
}

/* MED-2: the end rule ends only the current heating segment or dwell. The programmed holds after it still run (as min(programmed, the end's lowered target), exec_eff_seg): the
 * ZONE_RAMP tail segments after the current one up to the plan tail's end (a glaze hold, a crystal-growth hold) and every blocking RELAY_IO dwell before the cool, so the zones keep adding
 * heat work then and the forecast counts it. Fills c[]/m[] (target, minutes) up to max entries (more are merged into the last, at the higher target) and returns the count. */
int weak_release_tail_holds(const s_exec_state_t *ex, float *c, float *m, int max, float *cool_from_c)
{
    int pk = 0, last = 0, n = 0;
    if (cool_from_c) *cool_from_c = 1.0e9f;
    if (max <= 0 || !wzr_tail_span(ex, &pk, &last)) return 0;
    const profile_segment_t *segs = ex->profile.segments;
    float prev_c = (ex->segment_index < ex->profile.segment_count && segs[ex->segment_index].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP) ? segs[ex->segment_index].target_c : ex->target_c;
    for (int i = (int)ex->segment_index + 1; i < (int)ex->profile.segment_count; i++) {
        float tc, mm;
        if (segs[i].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP) {
            if (i > last) break; /* the first segment after the plan tail: the cool (counted by the cool forecast) */
            prev_c = tc = segs[i].target_c;
            if (cool_from_c) *cool_from_c = tc; /* the programmed cool starts from the last tail segment's target, not from the (hotter) reading: a drop-and-hold tail */
            mm = (float)segs[i].dwell_min;
        } else if (segs[i].seg_kind == PROFILE_SEG_KIND_RELAY_IO && segs[i].io_blocking) {
            tc = prev_c;
            mm = (float)segs[i].dwell_min;
        } else continue;
        if (!(mm > 0.0f)) continue;
        if (n < max) c[n] = tc, m[n++] = mm;
        else { m[max - 1] += mm; if (tc > c[max - 1]) c[max - 1] = tc; }
    }
    return n;
}

/* endrule2: the shared target a heating end sets: before a free cool (or none) the lowest usable reading elig_low (the cool starts below every zone); before a rate-controlled cool the
 * highest lead's commanded setpoint (never above a lead's own reading less a positive trim: no rise is commanded; never below elig_low). Used by the end itself and by the forecast
 * (the temperature a blocking dwell after the end is held at), so both agree. */
static float wzr_end_target_c(const s_exec_state_t *ex, uint8_t elig, uint8_t seen, float elig_low)
{
    if (!wzr_cool_follows_peak(ex)) return elig_low;
    float cmd = -1.0e9f, cap = 1.0e9f;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &ex->zones[zi];
        if (!(elig & (1u << zi))) continue;
        /* L1: a zone's setpoint is the shared target + its trim (+ its back-off); the end must raise NO zone's setpoint, so the shared target stays at or below every eligible zone's
         * own (target + back-off) (the trim cancels: new = nt + trim <= old = target + back-off + trim). */
        if (ex->target_c + z->lead_backoff_c < cap) cap = ex->target_c + z->lead_backoff_c;
        if (seen & (1u << zi)) continue;
        /* a lead is held at its reading: reading less its FULL trim (a negative trim lets the shared target be higher, so the lead is not driven below its reading by its trim) */
        const float c1 = fminf(ex->target_c + z->lead_backoff_c, z->actual_c - z->trim_applied_c);
        if (c1 > cmd) cmd = c1;
    }
    float nt = (cmd > -1.0e8f) ? cmd : elig_low;
    if (nt > cap) nt = cap;
    if (nt < elig_low) nt = elig_low;
    return nt;
}

/* One zone's cone offset for the heat work: the witness engine's own observed offset, else the median of the observed ones, else the learned
 * start offset, else the assumed lag (wzr_pick_offset): the rule and the witness logic then agree on each zone's temperature. */
float weak_release_zone_offset_c(const s_exec_state_t *ex, uint8_t zi)
{
    if (zi >= WITNESS_REC_ZONES) return WZR_ASSUMED_LAG_C;
    const witness_rec_zone_t *w = &ex->witness.z[zi];
    float obs[WITNESS_REC_ZONES];
    int n = 0;
    for (int k = 0; k < WITNESS_REC_ZONES; k++) {
        if (ex->witness.z[k].observed && isfinite(ex->witness.z[k].dt_use)) obs[n++] = (float)ex->witness.z[k].dt_use;
    }
    return wzr_pick_offset(w->observed && isfinite(w->dt_use), (float)w->dt_use, obs, n, w->lz0_set && isfinite(w->lz0) && w->lz0 != 0.0, (float)w->lz0, NULL);
}

_Static_assert(WZR_MAX_SEGS >= PROFILE_MAX_SEGMENTS + 1, "weak-release schedule buffer holds every segment plus the free-cool segment");
_Static_assert(WZR_MAX_ZONES >= MAX31856_CHANNEL_COUNT, "weak-release forecast covers every executor zone");

/* peakfix part H: the hold at the profile's highest target ends when the coldest driving zone's heat work (from its readings, the firing cone at the zone's cone offset) has
 * reached HOLD_HEAT_FRAC of the plan's heat work to the end of that hold, but only after every driving zone has ARRIVED once in this dwell and only HOLD_HEAT_FLOOR_PCT percent of
 * the programmed hold after that first arrival (exec_hold_heat_tick): on a kiln slower than the plan the zones reach the peak with the plan's heat work already counted, and the
 * programmed hold (evenness, ware interior) must not shrink to nothing for it. The time end stays the upper bound (the caller ORs this into dwell_done). */
static bool hh_peak_dwell(const s_exec_state_t *ex)
{
    const profile_segment_t *segs = ex->profile.segments;
    const uint8_t cnt = ex->profile.segment_count;
    const uint8_t si = ex->segment_index;
    if (ex->at_run || ex->state != PROFILE_EXEC_RUNNING || si >= cnt || segs[si].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP || exec_witness_segment(ex, si)) return false;
    for (uint8_t i = 0; i < si; i++) {
        if (segs[i].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP && segs[i].target_c > segs[si].target_c) return false; /* an earlier segment was hotter */
    }
    return true;
}

/* The heat-work test alone. Qualifies: the dwell of the last ZONE_RAMP segment at the profile's highest target (a later, hotter segment moves the plan's hold end past this dwell), a cone
 * set that witness_select_cone_set finds over the ZONE_RAMP schedule (wzr_cone_cache_refresh_z), no witness record for the segment (the witness engine owns that hold), no autotune run, and NO
 * weak-zone release or candidate this run (the weak-zone rule and the time end decide those holds: leads may go up to +0.30 cone so the laggard ends less short). Zones that are not driving
 * (inactive, faulted, riding through, off-run) are skipped; an active zone whose readings are invalid stops accumulating, so it lags and the time end applies. */
#define HOLD_HEAT_OVER_CONE 0.20 /* the median zone may go this far over the plan before the floor stops counting (ends about +0.2 to +0.3 after the cool-down) */
#if defined(_MSC_VER)
#define HH_INLINE __forceinline
#else
#define HH_INLINE inline __attribute__((always_inline))
#endif
/* ARRGATE: median = true asks the same test of the MEDIAN driving zone (the (n+1)/2-th: 2 of 3, the first of 2, the only zone of 1) instead of every zone, and does not mind a weak-zone candidate that
 * has not been released (the laggard is exactly why the arrival gate waits); a release still hands the hold to the weak-zone rule. Inlined into both callers: no stack frame is added. */
static HH_INLINE bool hh_heat_end(s_exec_state_t *ex, bool median, bool over)
{
    const profile_segment_t *segs = ex->profile.segments;
    const uint8_t si = ex->segment_index;
    if (!hh_peak_dwell(ex)) return false;
    if (ex->wzr.rel_mask != 0u || (!median && (ex->wzr_cand_seen != 0u || ex->wzr.held_s > 0.0f))) return false; /* candseen: held_s > 0 keeps 'a candidate this run' true after a caught-up zone left wzr_cand_seen */
    int n_full = 0;
    float dt_z[WZR_MAX_ZONES];
    for (uint8_t zi = 0; zi < WZR_MAX_ZONES; zi++) dt_z[zi] = weak_release_zone_offset_c(ex, zi);
    if (!wzr_build_schedule(ex, &n_full) || !wzr_cone_cache_refresh_z(&ex->wzr_cones, s_wzr_full, n_full, dt_z)) return false;
    uint8_t n = 0, ok = 0;
    float hi = -99.0f, lo = 99.0f;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < WZR_MAX_ZONES; zi++) {
        if (!arrival_gate_zone(ex, zi, segs[si].target_c, NULL, NULL)) continue;
        if (median) { /* equal miss: how far this zone is over (+) or short of (-) the plan, in cones */
            const wzr_cone_cache_t *cc = &ex->wzr_cones;
            double f = ex->zones[zi].hw.f[cc->set.firing];
            if (cc->dt_z[zi] != 0.0f && f > 0.0) f = witness_f_at_offset(f, ex->zones[zi].hw.s[cc->set.firing], HEATWORK_KINETICS[cc->set.firing].e_j_mol, cc->dt_z[zi]);
            const float c = (f > 0.0 && cc->f_hold_z[zi] > 0.0 && cc->ln_per_cone > 0.0) ? (float)(log(f / (HOLD_HEAT_FRAC * cc->f_hold_z[zi])) / cc->ln_per_cone) : -99.0f;
            if (c > hi) hi = c;
            if (c < lo) lo = c;
        }
        if (wzr_hold_work_reached(&ex->wzr_cones, zi, &ex->zones[zi].hw, over ? HOLD_HEAT_FRAC * exp(HOLD_HEAT_OVER_CONE * ex->wzr_cones.ln_per_cone) : HOLD_HEAT_FRAC)) ok++;
        else if (!median) return false;
        n++;
    }
    if (median && !(hi >= 0.30f || hi >= -lo)) return false; /* the laggard still gains more than the lead loses: up to the lead cap, as the weak-zone rule */
    return n > 0 && (!median || ok >= (n + 1) / 2);
}

bool exec_hold_heat_end(s_exec_state_t *ex) { return hh_heat_end(ex, false, false); }

/* ARRGATE: while the ramp lock holds a peak dwell (a zone more than the lock band low, typically for hours after a pause on a kiln at its limit) the dwelling branch does not run, so exec_hold_heat_tick
 * never looks. True: the median zone is already HOLD_HEAT_OVER_CONE over the plan and the gate would wait: let this tick through, exec_hold_heat_tick ends the hold on it. */
bool exec_hold_over_under_lock(s_exec_state_t *ex, bool stretch_on, uint16_t stretch_max_pct)
{
    if (!ex->ramp_lock_held || !ex->dwelling || !hh_peak_dwell(ex) || profile_peak_segment_index(&ex->profile) != (int)ex->segment_index) return false;
    if (!arrival_gate_can_wait(ex, ex->segment_index, stretch_on, stretch_max_pct)) return false;
    return hh_heat_end(ex, true, true);
}

/* STALLEND: the heat work the stall end compares. For one zone: *f_now = its heat work now at its own cone offset and *f_goal = the heat work at which exec_hold_heat_end finishes the firing
 * (HOLD_HEAT_FRAC of the plan's heat work to the end of the peak hold, the same cone cache and offsets). False when the profile has no cone schedule or no goal for the zone: the stall end
 * then falls back to its longer flat window. Called once per 10 minutes, from the executor task. */
bool exec_stall_heat_work(s_exec_state_t *ex, uint8_t zi, double *f_now, double *f_goal)
{
    if (zi >= WZR_MAX_ZONES || ex->at_run) return false;
    int n_full = 0;
    float dt_z[WZR_MAX_ZONES];
    for (uint8_t i = 0; i < WZR_MAX_ZONES; i++) dt_z[i] = weak_release_zone_offset_c(ex, i);
    if (!wzr_build_schedule(ex, &n_full) || !wzr_cone_cache_refresh_z(&ex->wzr_cones, s_wzr_full, n_full, dt_z)) return false;
    const wzr_cone_cache_t *c = &ex->wzr_cones;
    const double fp = c->f_hold_z[zi];
    if (!c->valid || !isfinite(fp) || !(fp > 0.0)) return false;
    double f = ex->zones[zi].hw.f[c->set.firing];
    if (c->dt_z[zi] != 0.0f && f > 0.0) f = witness_f_at_offset(f, ex->zones[zi].hw.s[c->set.firing], HEATWORK_KINETICS[c->set.firing].e_j_mol, c->dt_z[zi]);
    if (!isfinite(f)) return false;
    *f_now = f;
    *f_goal = HOLD_HEAT_FRAC * fp;
    return true;
}

/* One dwelling tick of part H: latch the first arrival of every driving zone, count wall seconds from it, and ask the heat-work test only once the floor has passed
 * (so the cone cache is first built then, not on the first tick of a drying hold). A true result records the hold length for the status note (hh_end_s). */
bool exec_hold_heat_tick(s_exec_state_t *ex, float dt_s)
{
    ex->hh_median_end = false;
    if (!hh_peak_dwell(ex)) return false;
    /* ARRGATE: the gate waits for a zone at the peak while every zone keeps collecting heat work: the wait is part of the hold. The hold ends when the MEDIAN zone has the plan's heat work to the end of
     * the hold AND HOLD_HEAT_FLOOR_PCT of the programmed hold has passed since the median zone first arrived (owner ruling, PEAKWAIT_STUDY.md: a kiln slower than the plan arrives with the plan's heat
     * work already counted, its hold must not shrink to nothing), or at once when the median zone is HOLD_HEAT_OVER_CONE over the plan. */
    if (ex->arrival_gate_waited && profile_peak_segment_index(&ex->profile) == (int)ex->segment_index) {
        if (!ex->hh_arrived && (ex->hh_wall_s > 0.0f || arrival_gate_median_arrived(ex))) ex->hh_wall_s += dt_s; /* before the last zone arrives: seconds since the median zone arrived */
        const float hold_s = (float)(ex->profile.segments[ex->segment_index].dwell_min * 60u);
        const bool floor_ok = ex->hh_wall_s >= hold_s * (float)HOLD_HEAT_FLOOR_PCT / 100.0f;
        if (hh_heat_end(ex, true, !floor_ok)) {
            ex->hh_median_end = true; /* the caller's arrival_gate_peak_end names the zones 0.35 cone short, or tells nothing */
            ex->hh_end_s = (ex->hh_wall_s < 1.0f) ? (uint16_t)65535u : (uint16_t)(ex->hh_wall_s > 65534.0f ? 65534.0f : ex->hh_wall_s); /* counted from the median zone's arrival (never the ramp stretch); 65535 = it never arrived */
            return true;
        }
    }
    if (!ex->hh_arrived) {
        const float tgt = ex->profile.segments[ex->segment_index].target_c;
        int n = 0, ok = 0;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            bool zone_ok = false;
            if (arrival_gate_zone(ex, zi, tgt, &zone_ok, NULL)) { n++; if (zone_ok) ok++; }
        }
        if (n > 0 && ok == n) ex->hh_arrived = true; /* ARRGATE L1: the clock keeps running from the median zone's arrival (0 when the gate did not wait: it starts here) */
        return false;
    }
    ex->hh_wall_s += dt_s;
    const float hold_s = (float)(ex->profile.segments[ex->segment_index].dwell_min * 60u);
    if (ex->hh_wall_s < hold_s * (float)HOLD_HEAT_FLOOR_PCT / 100.0f) return false;
    if (!exec_hold_heat_end(ex)) return false;
    const float w = ex->hh_wall_s < 1.0f ? 1.0f : (ex->hh_wall_s > 65534.0f ? 65534.0f : ex->hh_wall_s);
    ex->hh_end_s = (uint16_t)(w + 0.5f);
    return true;
}

/* Sustained-lag rule (H2). A zone is a release candidate only after a SUSTAINED lag:
 *  - lock path: the zone is lagging at the ramp lock (target - actual > lock band) and its flicker-tolerant
 *    lag_held_s has reached EXEC_SUSTAINED_LAG_S (30 s);
 *  - arrival path (dwelling, stretch on): the zone has been not-arrived at the gate for the whole stall window
 *    EXEC_ARRIVAL_SETTLE_WINDOW_S (300 s), so the 3 to 10 C PID end-of-ramp lag, which closes inside that window, never counts.
 * Hold-back also needs a healthy zone: at least one other participating driving zone that is neither a candidate nor released.
 * When every zone lags (a step segment, a cold start) nobody is held back and nothing is released. */
uint8_t weak_release_candidates(s_exec_state_t *ex, const bool *sensor_ok, uint8_t lagging, bool stretch_on, float dt_s)
{
    const float target_c = ex->profile.segments[ex->segment_index].target_c;
    uint8_t cand = 0, driving = 0;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        zone_runtime_t *z = &ex->zones[zi];
        bool arr_hold = false;
        if (z->active && !z->faulted && profile_executor_zone_drives_run(zi) && sensor_ok[zi] && !isnan(z->actual_c) && !z->tc_held && !z->rt_active &&
            !weak_release_zone_released(ex, zi)) { /* tcdrop: a held (last trusted) value is no progress evidence: never a candidate */
            driving |= (uint8_t)(1u << zi);
            if (ex->dwelling && stretch_on) {
                const float band_c = (z->guard_cfg.progress_band_c > 0.0f) ? z->guard_cfg.progress_band_c : 3.0f;
                arr_hold = !arrival_zone_ok(z->actual_c, exec_zone_arrival_ref_c(z, target_c), band_c, z->settle_stalled); /* WP6b: as the gate */
            }
            if (arr_hold && ex->arrival_gate_waited) { /* counts only while the gate really waits (previous tick's result) */
                ex->wzr_arr_s[zi] += dt_s;
            } else {
                ex->wzr_arr_s[zi] = 0.0f;
            }
            const bool lock_sustained = (lagging & (1u << zi)) != 0 && z->lag_held_s >= EXEC_SUSTAINED_LAG_S;
            if (lock_sustained || ex->wzr_arr_s[zi] >= EXEC_ARRIVAL_SETTLE_WINDOW_S) cand |= (uint8_t)(1u << zi);
        } else {
            ex->wzr_arr_s[zi] = 0.0f;
        }
    }
    if ((uint8_t)(driving & (uint8_t)~cand) == 0) return 0; /* nobody left to be held back */
    return cand;
}

/* H1 (WP-WZ, owner question pending): guard 4's band BELOW the setpoint for a released weak zone: lock band + a bounded margin
 * + the calibration/lead offset (capped at 30 C like profile_executor_guard_drift_band_c). The hot side keeps the 25 C band. */
float profile_executor_guard_drift_below_band_c(float lock_band_c, float actual_c, float raw_c)
{
    float off = actual_c - raw_c;
    if (!(off > 0.0f)) off = 0.0f;
    if (off > 30.0f) off = 30.0f;
    const float lock = (lock_band_c > 0.0f) ? lock_band_c : 25.0f;
    return lock + EXEC_WEAK_RELEASE_DRIFT_BELOW_MARGIN_C + off;
}

/* Guard-input wiring for one zone (H1/M1, pure so it is unit tested). Hot side of guard 4 stays at the lock-held rule; a released
 * zone gets a bounded, one-sided (below-setpoint) extension kept until the run ends. */
/* Guard 1/2 climbing-window floor for zone zi: with a thermocouple tube declared (tc_sheath_tau_s > 0) and no operator progress window the larger of the model floor and 600 s,
 * else the model floor (0 without a model) (thermal_guard_climb_window_floor_s). Noinline so its address-taken tube tau stays out of
 * executor_task_entry's frame. */
HOT_NOINLINE float exec_guard_climb_floor_s(const s_exec_state_t *ex, uint8_t zi)
{
    const zone_runtime_t *z = &ex->zones[zi];
    return zone_guard_climb_floor_s(zi, z->ff_tau_s, z->ff_dead_time_s, z->ff_enabled, z->guard_cfg.progress_window_s); /* ONESETUP: shared with the autotune relay phase */
}

void exec_guard_wire(const s_exec_state_t *ex, uint8_t zi, bool ramp_assist_on, bool arrival_waiting, bool stretched,
                     float lock_band_c, float actual_c, float raw_c, exec_guard_wire_t *out)
{
    const zone_runtime_t *z = &ex->zones[zi];
    const bool rel = weak_release_zone_released(ex, zi);
    out->drift_extend = ex->ramp_lock_held || arrival_waiting;
    out->drift_below_c = rel ? profile_executor_guard_drift_below_band_c(lock_band_c, actual_c, raw_c) : 0.0f;
    out->finish_short = ramp_assist_on && z->finish_short && (z->finish_short_seg == ex->segment_index || rel);
    out->slow_climb_ok = ramp_assist_on && (ex->ramp_lock_held || stretched || arrival_waiting || rel);
    out->g1_defer_wait = arrival_waiting || (rel && ex->dwelling);
}

/* rtclosed: the number of zones in the weak-zone rule's cone set (ride-through zones are already masked out of it). noinline: its own scalar frame. */
#if defined(_MSC_VER)
#define WZR_NOINLINE
#else
#define WZR_NOINLINE __attribute__((noinline))
#endif
static WZR_NOINLINE uint8_t wzr_working_count(const bool *participates)
{
    uint8_t n = 0;
    for (uint8_t zi = 0; zi < WZR_MAX_ZONES; zi++) if (participates[zi]) n++;
    return n;
}

/* candseen: the zones the forecast found caught up (bits of wzr_forecast_caught_mask in the remembered set) leave wzr_cand_seen. Their lag timing restarts (as when a candidate first forms): they re-enter only after a new
 * sustained lag (the hysteresis); held_s and the guard 1 deferral total stay (the 6 h cap keeps counting). */
static WZR_NOINLINE void wzr_drop_caught(s_exec_state_t *ex, uint8_t cm)
{
    ex->wzr_cand_seen &= (uint8_t)~cm;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < WZR_MAX_ZONES; zi++) {
        if (!(cm & (1u << zi))) continue;
        zone_runtime_t *z = &ex->zones[zi];
        z->lag_held_s = 0.0f;
        z->lag_sustained = false;
        z->lag_clear_s = 0.0f;
        ex->wzr_arr_s[zi] = 0.0f;
    }
}

void weak_release_exec_tick(s_exec_state_t *ex, const bool *sensor_ok, bool *lock_ok, uint8_t *lagging, bool stretch_on,
                            uint16_t stretch_max_pct, float dt_s)
{
    ex->wzr_cand = 0;
    if (ex->wzr.rel_mask != 0) {
        uint8_t ok_mask = 0;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < 8u; zi++) {
            if (sensor_ok[zi]) ok_mask |= (uint8_t)(1u << zi); /* an invalid reading still holds the lock (as before) */
            zone_runtime_t *z = &ex->zones[zi];
            /* MED: a spanning latch keeps the EA-11 cross-check: with no peer within EXEC_FINISH_SHORT_PEER_C it is dropped (guard 1 sees the zone). */
            if (weak_release_zone_released(ex, zi) && z->finish_short && !isnan(z->actual_c) && !arrival_finish_short_peer_near(ex, zi)) {
                z->finish_short = false;
            }
            /* M1: a released zone's finish-short latch ratchets up with the highest reading, so a later fall of 10 C clears it. */
            if (weak_release_zone_released(ex, zi) && z->finish_short && !isnan(z->actual_c) && z->actual_c > z->finish_short_c) {
                z->finish_short_c = z->actual_c;
            }
        }
        *lagging &= (uint8_t)~(ex->wzr.rel_mask & ok_mask);
        *lock_ok = (*lagging == 0);
    }
    /* weaktop: a lead that is deliberately held back (lead_backoff_c < 0) is judged against its OWN commanded setpoint, not the shared target:
     * it is not lagging and never a hold-back candidate. The laggard keeps being judged against the schedule.
     * endrule2: only while the back-off is ENGAGED (the zone is in wzr_backoff_mask). A lead whose offset is returning (no held-back candidate any more) is judged against the shared target again, so the schedule
     * does not run away from the leads while the offset comes back (measured, FSCG1 slow x1.5: the shared target ran to the released laggard + 50 C, the leads sat 40 C under it, guard 4 aborted the firing).
     * Only for a plan with a rate-controlled cool after the peak (the back-off is new there, endrule2). A plan without one keeps the earlier rule (judged against its own setpoint while the offset returns): the strict rule made
     * the leads and the laggard swap roles at the back-off's size (26..35 C), every return pinned the stretch cap under the target and brtf6slow never advanced (no finish in 12 h). */
    const bool strict_return = wzr_cool_follows_peak(ex); /* see above: only a plan with a rate-controlled cool judges a returning lead against the shared target */
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < 8u; zi++) {
        const zone_runtime_t *z = &ex->zones[zi];
        if (z->lead_backoff_c < 0.0f && (!strict_return || (ex->wzr_backoff_mask & (1u << zi))) && (*lagging & (1u << zi)) && sensor_ok[zi] && !isnan(z->actual_c) &&
            ((ex->target_c + fminf(z->trim_applied_c, 0.0f) + z->lead_backoff_c) - z->actual_c) <= EXEC_RAMP_LOCK_BAND_C(zi)) {
            *lagging &= (uint8_t)~(1u << zi);
        }
    }
    *lock_ok = (*lagging == 0);
    bool in_tail = false;
    {
        int pk = 0, last = 0;
        if (wzr_tail_span(ex, &pk, &last) && (int)ex->segment_index > pk && (int)ex->segment_index <= last &&
            ex->profile.segments[ex->segment_index].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP && (!arrival_segment_is_cooling(ex->profile.segments, ex->profile.segment_count, ex->segment_index, ex->run_start_c) || !wzr_cool_follows_peak(ex))) in_tail = true; /* weaktop: the plan tail still heats and f_plan counts it; endrule4: before a rate-controlled cool a falling tail segment (the drop of a drop-and-hold, its ramp AND its hold) is not judged: an end there leaves the drop and its programmed hold unfinished and starts the cool from the lowered target, hotter than the plan assumed (also for a fast drop like 555 C/h). Judging the dwell was measured (slow x1.5: the lead cap ends the hold on its first tick, C6DHSC top -0.38, C6IRED -0.40) and dropped */
    }
    if (ex->state != PROFILE_EXEC_RUNNING ||
        !(in_tail || arrival_segment_is_heating(ex->profile.segments, ex->profile.segment_count, ex->segment_index, ex->run_start_c))) {
        ex->wzr_backoff_mask = 0; /* a non-heating segment: no candidate (wzr_cand is already 0) and no engaged back-off survives it */
        return;
    }
    uint8_t cand = weak_release_candidates(ex, sensor_ok, *lagging, stretch_on, dt_s);
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < 8u; zi++) {
        if (ex->zones[zi].lead_backoff_c < 0.0f) cand &= (uint8_t)~(1u << zi); /* a zone still carrying a back-off offset is a lead (the offset releases at 3 C/min): never a hold-back candidate */
    }
    ex->wzr_cand = cand;
    const float planned_s = arrival_planned_lower_bound_s(ex->profile.segments, ex->profile.segment_count, ex->run_start_c);
    const float cap_s = arrival_budget_s(planned_s, stretch_max_pct);
    /* weaktop: once a laggard held the schedule (released or not), the leads still must not end the firing more than the cap over the plan (the cap and the equal miss against the released zone keep being judged, WZR_EVAL_PERIOD_S apart, with no new hold-back needed). */
    ex->wzr_cand_seen |= cand;
    /* armed only after a real hold-back (WZR_ARM_HELD_S of it, or a release): a zone briefly behind at a ramp corner never arms it */
    const bool post = (cand == 0 && (ex->wzr.rel_mask != 0 || ex->wzr.held_s >= WZR_ARM_HELD_S) && !ex->at_run);
    if (cand == 0 && !post) ex->wzr.near_eval = false;
    if (post) {
        ex->wzr.since_eval_s += dt_s;
        if (ex->wzr.since_eval_s < WZR_EVAL_PERIOD_S && !ex->wzr.near_eval) return; /* within WZR_NEAR_CONE of the cap or the shortfall: every tick */
        ex->wzr.since_eval_s = 0.0f;
    } else if (!wzr_advance(&ex->wzr, cand != 0, dt_s, stretch_on, cap_s)) {
        if (!(cand != 0 && ex->wzr.near_eval && !ex->at_run)) return;
        ex->wzr.since_eval_s = 0.0f;
    }
    uint8_t wmask = post ? (uint8_t)(ex->wzr.rel_mask | ex->wzr_cand_seen) : cand;

    wzr_decide_in_t din = {.stretch_on = stretch_on && !post, .cap_s = cap_s};
    int n_full = 0;
    float dt_z[WZR_MAX_ZONES];
    for (uint8_t zi = 0; zi < WZR_MAX_ZONES; zi++) dt_z[zi] = weak_release_zone_offset_c(ex, zi);
    if (wzr_build_schedule(ex, &n_full) && wzr_cone_cache_refresh_z(&ex->wzr_cones, s_wzr_full, n_full, dt_z)) { /* no cone-set data in the executor yet (WP7): every zone uses the assumed lag */
        s_wzr_fc.cones = &ex->wzr_cones;
        s_wzr_fc.n_zones = MAX31856_CHANNEL_COUNT;
        s_wzr_fc.soft_mask = post ? (uint8_t)(ex->wzr_cand_seen & ~ex->wzr.rel_mask) : 0u; /* candseen: remembered zones judged on their present heat work */
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < WZR_MAX_ZONES; zi++) {
            const zone_runtime_t *z = &ex->zones[zi];
            s_wzr_fc.participates[zi] = z->active && !z->faulted && profile_executor_zone_drives_run(zi) && sensor_ok[zi] &&
                                        !isnan(z->actual_c) && !z->tc_held && !z->rt_active && (!weak_release_zone_released(ex, zi) || (wmask & (1u << zi)) != 0); /* rtclosed: a ride-through zone is not in the cone set (its reading is dead or untrusted) */
            s_wzr_fc.hw[zi] = &z->hw;
            s_wzr_fc.dt_c[zi] = dt_z[zi];
            s_wzr_fc.reading_c[zi] = z->actual_c;
            s_wzr_fc.cool_tau_s[zi] = z->ff_tau_s;
            s_wzr_fc.cool_lag_s[zi] = z->ff_dead_time_s;
        }
        for (uint8_t pass = 0; pass < 2u; pass++) { /* candseen: pass 1 finds the caught-up zones; the drop then applies before the end's target, the forecast and the commit of this tick, so pass 2 and the commit see one set */
            s_wzr_fc.healthy = false;
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < WZR_MAX_ZONES; zi++) {
                s_wzr_fc.weak[zi] = (wmask & (1u << zi)) != 0;
                if (s_wzr_fc.participates[zi] && !s_wzr_fc.weak[zi]) s_wzr_fc.healthy = true; /* a lead that was never a candidate: the catch is valid only then */
            }
        { float cr = 0.0f, cf = 0.0f;
          s_wzr_fc.cool_thru = weak_release_cool_params(ex, &cr, &cf);
          s_wzr_fc.cool_rate_c_hr = cr, s_wzr_fc.cool_floor_c = cf;
          s_wzr_fc.n_hold = weak_release_tail_holds(ex, s_wzr_fc.hold_seg_c, s_wzr_fc.hold_seg_min, WZR_HOLD_SEGS, &s_wzr_fc.cool_from_c);
          s_wzr_fc.hold_cap_c = 1.0e9f;
          if (s_wzr_fc.n_hold > 0 || s_wzr_fc.cool_from_c < 1.0e8f) {
            float lo = 1.0e9f;
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) if (s_wzr_fc.participates[zi] && ex->zones[zi].actual_c - fmaxf(ex->zones[zi].trim_applied_c, 0.0f) < lo) lo = ex->zones[zi].actual_c - fmaxf(ex->zones[zi].trim_applied_c, 0.0f);
            uint8_t el = 0;
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) if (s_wzr_fc.participates[zi]) el |= (uint8_t)(1u << zi);
            if (lo < 1.0e8f) s_wzr_fc.hold_cap_c = wzr_end_target_c(ex, el, ex->wzr_cand_seen, lo);
            if (s_wzr_fc.cool_from_c < 1.0e8f && s_wzr_fc.hold_cap_c < s_wzr_fc.cool_from_c) s_wzr_fc.cool_from_c = s_wzr_fc.hold_cap_c; /* held at the lowered target when that is lower than the programmed tail target */
             /* after a rule end the executor holds the lowered target (min(programmed, it)), not the tail target; the same function the end uses */
          } }
            wzr_forecast(&s_wzr_fc, &din.e, &din.e_valid, &din.s, &din.s_valid);
            din.e_lag_only = wzr_forecast_lag_lead();
            if (pass != 0u || (wzr_forecast_caught_mask() & ex->wzr_cand_seen) == 0u || ex->wzr_finish_req) break;
            wmask &= (uint8_t)~wzr_forecast_caught_mask();
            wzr_drop_caught(ex, (uint8_t)(wzr_forecast_caught_mask()));
        }
    }
    ex->wzr.near_eval = din.e_valid && (fabs(din.e - WZR_BACKSTOP_EXCESS_CONE) <= WZR_NEAR_CONE || din.e > WZR_BACKSTOP_EXCESS_CONE ||
                                        (din.s_valid && fabs(din.e - din.s) <= WZR_NEAR_CONE));
    const wzr_reason_t why = wzr_decide(&ex->wzr, &din);
    if (why == WZR_NONE) return;
    /* An end that cannot act (autotune run, a zone riding through) is not committed either: nothing is released, nothing is counted, the dashboard says nothing. */
    /* rtclosed (owner 2026-12-22 no ride-through cap): the lead cap and the equal-miss end keep running while a zone rides through, judged on the working zones only (the
     * ride-through zones are masked out of the cone set above). With fewer than two working zones there is no lead and laggard to compare: the rule stays off then. */
    if ((why == WZR_EQUAL_MISS || why == WZR_BACKSTOP) && (ex->at_run || (ridethru_mask() != 0 && wzr_working_count(s_wzr_fc.participates) < 2u))) return;
    if (din.e_lag_only && why == WZR_BACKSTOP) wmask &= wzr_forecast_short_mask(); /* HOLDCAP: every zone was a laggard at some time; only the ones still short of the plan are named and released (none: the whole kiln has its heat work) */
    wzr_commit(&ex->wzr, why, wmask, din.e, din.s, din.e_valid, din.s_valid);
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        if (cand & (1u << zi)) wzr_record_short(&ex->wzr, zi, zone_commanded_setpoint_c(&ex->zones[zi], zi) - (ex->zones[zi].actual_c - ex->zones[zi].tc_lag_corr_c)); /* WZNOTE: setpoint minus the reading the dashboard shows (actual_c less the lag lead tc_lag_corr_c); display only, no control or guard code reads short_c */
        if (cand & (1u << zi)) ex->zones[zi].weak_released = true; /* no finish-short latch here: it forms through the stall + duty + corroboration rule */
    }
    if (why == WZR_EQUAL_MISS || why == WZR_BACKSTOP) ex->wzr_finish_req = true; /* the lead heat work met the laggard's shortfall (or the lead cap): the heating ends, see weak_release_lead_tick */
    *lagging &= (uint8_t)~cand;
    *lock_ok = (*lagging == 0);
}

/* weaktop (docs/sim/WEAKTOP_STUDY.md): the two lead-zone actions of a held schedule, once per executor tick right after weak_release_exec_tick.
 *  1. Lead back-off: while a sustained-lagging zone holds the schedule (ex->wzr_cand), a zone reading more than WZR_LEAD_BACKOFF_C above the
 *     lowest valid controlling reading is controlled to that lowest reading + WZR_LEAD_BACKOFF_C, never above its own setpoint (the offset is
 *     <= 0). The lowest is taken over zones that are active, not faulted, drive the run (not on/off, not monitor-only), have a valid reading
 *     and are not riding through a thermocouple fault. Anything else: 0.
 *  2. Heating end: weak_release_exec_tick set wzr_finish_req (lead heat work >= the laggard's shortfall, or the lead cap). The current ramp or dwell
 *     ends at once: the schedule enters a dwell that the E3h end-hold path completes this tick, and the shared setpoint drops: before a free cool or no cool to the lowest
 *     reading (the cool-down starts below every zone); before a rate-controlled cool to the highest lead's commanded setpoint (endrule2: the cool starts from there, never a rise). A "finishes short" outcome: no trip, no abort. */
void weak_release_lead_tick(s_exec_state_t *ex, const bool *sensor_ok, float dt_s)
{
    const uint8_t rt = ridethru_mask();
    uint8_t elig = 0, n = 0;
    bool have_low = false;
    float elig_low = 1.0e9f; /* this tick's lowest usable reading: the heating end's target, never the (possibly hours old) back-off reference */
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &ex->zones[zi];
        if (z->active && !z->faulted && profile_executor_zone_drives_run(zi) && sensor_ok[zi] && !isnan(z->actual_c) && !z->tc_held && !(rt & (uint8_t)(1u << zi))) {
            elig |= (uint8_t)(1u << zi);
            n++;
        }
        /* the heating end's start: every zone that is running and has a reading, a held one included (a held laggard must not be commanded up from the lowest lead);
         * a positive trim raises the zone's own setpoint, so the zone's reading less the trim is what the shared target must not exceed */
        if (z->active && !z->faulted && profile_executor_zone_drives_run(zi) && sensor_ok[zi] && !isnan(z->actual_c) && !(rt & (uint8_t)(1u << zi))) {
            const float lowv = z->actual_c - fmaxf(z->trim_applied_c, 0.0f);
            if (lowv < elig_low) elig_low = lowv;
            have_low = true;
        }
    }
    /* The reference is the lowest usable reading among the held-back candidates only (the leads never become each other's reference); a
     * candidate-free tick keeps the last one for the WZR_BACKOFF_GRACE_S grace. */
    float cand_low = 1.0e9f;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        if ((ex->wzr_cand & (1u << zi)) && (elig & (1u << zi)) && ex->zones[zi].actual_c < cand_low) cand_low = ex->zones[zi].actual_c;
    }
    if (cand_low < 1.0e8f) { ex->wzr_low_c = cand_low; ex->wzr_nocand_s = 0.0f; }
    else if (ex->wzr_nocand_s < 1.0e6f) ex->wzr_nocand_s += dt_s;
    const float low = ex->wzr_low_c;
    /* Engaged while a candidate holds the schedule, and for WZR_BACKOFF_GRACE_S after the last one (an engaged zone only; no new engagement in the grace). */
    const bool cand_now = cand_low < 1.0e8f;
    const bool grace = !cand_now && ex->wzr_backoff_mask != 0 && ex->wzr_nocand_s < WZR_BACKOFF_GRACE_S;
    /* Only near the plan's peak, where heat work matters: below it the leads follow the schedule exactly. */
    bool near_peak = false;
    {
        int pk = 0, last = 0;
        if (wzr_tail_span(ex, &pk, &last)) near_peak = ex->target_c >= ex->profile.segments[pk].target_c - WZR_BACKOFF_NEAR_PEAK_C;
    }
    uint8_t engaged = 0;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        zone_runtime_t *z = &ex->zones[zi];
        float b = 0.0f;
        /* A zone is newly held back only while it keeps up with the schedule itself (a zone that lags the shared target is a laggard, not a lead); one already
         * held back stays so (it sits below the target because of the back-off) until it is within half the back-off of the lowest reading. */
        const bool keeps_up = (ex->target_c + fminf(z->trim_applied_c, 0.0f) - z->actual_c) <= EXEC_RAMP_LOCK_BAND_C(zi);
        const bool was = (ex->wzr_backoff_mask & (1u << zi)) != 0;
        if ((cand_now || grace) && near_peak && !ex->at_run && ex->lb_seg == 0u && n >= 2 && (elig & (1u << zi)) && !(ex->wzr_cand & (1u << zi)) &&
            ((!grace && keeps_up && z->actual_c > low + WZR_LEAD_BACKOFF_C) || (was && z->actual_c > low + 0.5f * WZR_LEAD_BACKOFF_C))) {
            const float sp = zone_base_setpoint_c(z, zi) + z->trim_applied_c;
            const float want = low + WZR_LEAD_BACKOFF_C;
            if (want < sp) { b = want - sp; engaged |= (uint8_t)(1u << zi); }
        }
        /* the offset comes back slowly: a lead that was held 19 C down must not see the setpoint jump (guard 1 reads that as a heating failure) */
        if (b > z->lead_backoff_c) { const float up = WZR_LEAD_RELEASE_C_PER_S * dt_s; b = (b - z->lead_backoff_c > up) ? z->lead_backoff_c + up : b; }
        z->lead_backoff_c = b;
    }
    ex->wzr_backoff_mask = engaged;
    if (ex->wzr_finish_req && have_low) { /* no usable zone this tick: the end waits for one (the target is never set from a stale value) */
        ex->wzr_backoff_mask = 0;
        { const float nt = wzr_end_target_c(ex, elig, ex->wzr_cand_seen, elig_low); if (nt < ex->target_c) ex->target_c = nt; }
        /* a zone with an approach-rate cap follows a drop of the shared target only at the cap rate: its base setpoint (effective_target_c) must not sit above
         * the new target when the offsets go to 0, or a backed-off lead re-heats toward the old peak */
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (isfinite(ex->zones[zi].effective_target_c) && ex->zones[zi].effective_target_c > ex->target_c) ex->zones[zi].effective_target_c = ex->target_c;
        }
        ex->wzr_lowered = true; /* later ZONE_RAMP segments run at min(programmed, this) until one is at or below it (exec_eff_seg) */
        ex->wzr_lowered_c = ex->target_c;
        ex->dwelling = true;
        ex->at_end_hold_req = true;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) ex->zones[zi].lead_backoff_c = 0.0f;
    }
}

/* weaktop (owner decision 2026-11-19, a stalled zone finishes short): while the rule has a lead back-off engaged, the zones it is holding the schedule for (the CURRENT
 * held-back candidates) crawl at full duty by design, and guard 1 would read that as a heating failure; while an end is pending the remembered laggards are covered the same
 * way. They are passed g1_defer (guard 1 only; guards 4, 7 and every excess-heat guard are untouched). A released zone is excused by its own rules and never deferred here, nor
 * is a zone carrying a back-off offset (a lead) or any zone in an autotune run. The 6 h cap (WZR_G1_DEFER_MAX_S) is a per-zone TOTAL for the whole run: deferred seconds only
 * accumulate (a one-tick gap resets nothing), and once used up the zone is never deferred again in this run. A paused run does not tick the guards, so a pause does not count. */
bool weak_release_g1_defer_tick(s_exec_state_t *ex, uint8_t zi, float dt_s)
{
    zone_runtime_t *z = &ex->zones[zi];
    const uint8_t bit = (uint8_t)(1u << zi);
    const bool backoff_on = ex->wzr_backoff_mask != 0 && (ex->wzr_cand & bit) != 0;
    const bool end_on = ex->wzr_finish_req && (ex->wzr_cand_seen & bit) != 0;
    const bool managed = (backoff_on || end_on) && !ex->at_run && !weak_release_zone_released(ex, zi) && z->lead_backoff_c >= 0.0f;
    if (!managed || z->wzr_defer_dropped) return false;
    z->wzr_defer_s += dt_s;
    if (z->wzr_defer_s >= WZR_G1_DEFER_MAX_S) { z->wzr_defer_dropped = true; return false; }
    return true;
}

/* weaktop: a heating end by the lead rule leaves the lagging zones short of the segment's target: same bookkeeping as the median-rule short end
 * (target_shortfall_c, finish_short_run: the firing is excluded from adaptive tuning), but its own entry point: the cause lives in ex->wzr.reason. */
void weak_release_record_end(s_exec_state_t *ex)
{
    arrival_gate_record_short_end(ex);
}

bool weak_release_take_end(s_exec_state_t *ex)
{
    ex->at_end_hold_req = false;
    const bool wzr_end = ex->wzr_finish_req;
    ex->wzr_finish_req = false;
    return wzr_end;
}

void weak_release_advance_segment(s_exec_state_t *ex, bool wzr_end, bool median_short_end)
{
    if (wzr_end) weak_release_record_end(ex); /* the lead rule ended the heating: its own reason lives in ex->wzr.reason */
    else if (median_short_end) arrival_gate_record_short_end(ex); /* B2: ended through the median rule, the gate still waiting */
    ex->segment_index++;
    ex->wzr_finish_req = false; /* a pending end (no usable zone yet) never ends a later segment */
}
