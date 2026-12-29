// thermal_guard -- the Klipper/Marlin-class thermal-protection suite.
// TODO.md section 6A.3.
//
// Pure function of (config, input) -> verdict, same host-testability
// reasoning as pid.h: no FreeRTOS, no ESP-IDF, no logging, no I/O, no
// relay access. The executor owns the state struct (one per zone) and acts
// on the verdict (drops relays, asserts a SAFETY_FAULT_SRC_* bit); this
// module never touches a relay itself.
//
// Implemented here: guards 1 (heating-failed/no-progress), 2
// (wrong-direction), 3 (runaway with heat off), 4 (drift at setpoint), 5
// (absolute limits), 6 (sensor validity), 7 (frozen sensor), and -- added
// 2026-08-12, once the executor gained concurrent multi-zone execution
// (TODO.md 6A.5(a)) -- 8 (cross-zone plausibility). Guard 8 ships
// **disabled by default**: its threshold is supposed to come from a
// measured cross-gain matrix, which no hardware has ever produced, so
// cross_zone_max_delta_c defaults to 0 (off) rather than to a hand-picked
// number pretending to be validated. See its field comment below.
// NOT implemented here:
//   - Guard 9 (control-tick liveness) is explicitly NOT this module's job
//     per TODO.md 6A.3/6A.7 ("a control loop cannot be its own watchdog") --
//     it's a second, independent task in profile_executor.c.
//
// Latching, always (TODO.md 6A.3's "common trip semantics"): once tripped,
// this module reports is_tripped == true on every subsequent call until the
// caller explicitly thermal_guard_clear()s it -- there is no auto-recovery
// when the underlying condition clears.
#ifndef THERMAL_GUARD_H
#define THERMAL_GUARD_H

#include <stdbool.h>
#include <stdint.h>

/* EA C7 (docs/ELEMENT_AGING_PLAN.md): constants for the slow-climb floor, no UI. */
#define THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN 0.15f
#define THERMAL_GUARD_SLOW_CLIMB_DUTY_MIN       0.95f
#define THERMAL_GUARD_SLOW_CLIMB_MIN_C          900.0f

/* Guard 1 climb relief (owner decision 2026-12-15 rule (d); duty gate 0.95 -> 0.6 owner 2026-12-17 E3z-G2b): for a window whose
 * MINIMUM commanded duty is >= DUTY_MIN AND whose average climb is >= RATE, guard 1 does not trip
 * for that window. No temperature gate, no ramp-assist gate. Non-finite duty or rate = no relief. */
#define THERMAL_GUARD_G1_RELIEF_DUTY_MIN        0.6f
#define THERMAL_GUARD_G1_RELIEF_RATE_C_PER_MIN  0.2f
/* ONEZONE-G1 (B): heater edges step the thermocouple reading (5 to 15 C in one tick, the new level kept while the relay keeps its state). A guard 1 / 2 window that starts or ends on different relay states judged the step, not the kiln
 * (autotune, one zone, constant 8 or 15 C steps: false guard 1 trips at 8.9 to 13 h). One-tick jumps of EDGE_C to EDGE_MAX_C are summed over the window and a net fall is given back, at most the largest single step down; the sheath lead earns no credit within EDGE_MEMORY_S of one. */
#define THERMAL_GUARD_G1_EDGE_C          4.0f  /* C per second of tick (one 1 s tick: 4 C) */
#define THERMAL_GUARD_G1_PAIR_C          2.5f  /* C per second of tick: a jump this size or more, up and down within the memory, tells heater edges from one drop */
#define THERMAL_GUARD_G1_EDGE_MEMORY_S   90.0f /* longer than one whole heater window: the window in use is at most 60 s (ZONE_HEATER_WINDOW_MS_USE_MAX); raise it with that limit */
#define THERMAL_GUARD_G1_EDGE_MAX_C      30.0f
#define THERMAL_GUARD_G1_SWING_FALL_MAX_C 15.0f /* G1FRAME: a reading that closes the window more than this under the window's highest 60 s mean is a fall (a dead element, a slipped or pulled thermocouple), not the trough of a duty swing (10 C): the mean earns no credit */
/* finshort (MED-1): a guard 4 end is labelled finished short only for a zone whose reading still climbs. The required climb between the start of the drift clock and the trip is
 * this rate (the guard 1 relief rate, 0.2 C/min = 2 C per 600 s) times the configured drift period, so a period other than 600 s keeps the same rate. A zone at full power whose
 * reading climbs is a weak kiln; one whose reading does not climb is a sensor, element or true-stall case and keeps the fault. */
#define THERMAL_GUARD_G4F_CLIMB_RATE_C_PER_MIN  THERMAL_GUARD_G1_RELIEF_RATE_C_PER_MIN
/* finshort: the required rise is the larger of this floor and rate times period, so a short configured period (60 s would need 0.2 C) cannot be passed by sensor noise. */
#define THERMAL_GUARD_G4F_CLIMB_MIN_C           2.0f
/* finshort (MED-1): another active zone (valid reading, not on/off) reading more than this far below the tripping zone means the tripping zone is the one that reads wrong
 * (a pulled thermocouple): the fault stays. An invalid peer reading is not far below. */
#define THERMAL_GUARD_G4F_PEER_FAR_BELOW_C      150.0f
/* G3MARGIN: added to guard 3 absolute margin while the zone CT is proven live this run and shows no current (60 C total at the default margin). */
#define THERMAL_GUARD_MARGIN_CT_EXTRA_C         40.0f

/* G12 phase 2 (owner/coordinator 2026-12-20, window average 2026-12-21): guards 1 and 2 judge (trip or arm) a window only when the window's
 * AVERAGE commanded duty, as a fraction of the zone's effective upper limit (thermal_guard_input_t.duty_rail) and weighted by time over every tick of that
 * guard's window, is at least this fraction. A zone whose loop is regulating below its rail for part of the window is not failing to heat: a falling or
 * flat reading is ripple or supply walk (the closing tick alone judged windows that were mostly below the rail and tripped a healthy autotune hold, docs/sim/GUARD12_STUDY.md).
 * The average restarts wherever the window does. Additive to the window-minimum duty condition, the 0.6 relief, the sanity rate and the band. */
#define THERMAL_GUARD_G12_AT_RAIL_FRAC          0.85f
/* G1QUICK-M4, the below-rail PROBE. A zone whose stored model says how much duty holds it (model_hold_duty) and whose thermocouple stopped reading shows up as a zone well behind its setpoint,
 * commanded clearly above its hold duty, and not climbing. The model alone cannot tell that from a zone whose true hold duty is above the model's (an aged element, a model that is too low): so this
 * rule NEVER trips. Its verdict is a request (state->g1_probe): the executor commands that zone at its rail, guard 1's own window restarts fresh, and the unchanged at-rail rule (with its relief and
 * slow-climb floor) judges the zone at full power. Conditions, per tick over a whole guard 1 climbing window (a separate tracker, the guard 1 window itself is untouched): a model is stored; the
 * duty (rail-normalised) at least K x the hold duty, never under FLOOR; the CONTROL error (setpoint minus the calibrated reading, measurement_c + cal_offset_c) at least E_MIN on every tick; the
 * window's average duty under the at-rail fraction (a window at the rail is guard 1's own); the reading climbed less than the normal requirement scaled by (duty - hold) / (1 - hold), never more
 * than the distance to the setpoint less the arrival band, and a requirement under MIN_CLIMB_C is not judged. The probe ends when the control error falls under E_MIN, heat is not commanded, the
 * schedule is cooling or has no setpoint, the model input goes away, or the zone's state is cleared (run end, ride-through, follow, trip). Off with no model and on every autotune path (they feed no model hold duty). */
#define THERMAL_GUARD_G1_BELOW_RAIL_K           1.25f
#define THERMAL_GUARD_G1_BELOW_RAIL_FLOOR       0.25f
#define THERMAL_GUARD_G1_BELOW_RAIL_E_MIN_C     15.0f
#define THERMAL_GUARD_G1_BELOW_RAIL_MIN_CLIMB_C 2.0f
/* Round 4 (coordinator 2026-12-25): a sub-rail guard 1 failure with error >= E_MIN becomes a probe request only for a zone PROVEN ALIVE in this run: a probe that ended with the error under E_MIN,
 * the reading up by the at-rail requirement for the probe's length and at least ALIVE_MIN_C, no more than ALIVE_HOLD_S ago. Otherwise the trip stands as on dev. */
#define THERMAL_GUARD_G1_PROBE_ALIVE_MIN_C      5.0f
#define THERMAL_GUARD_G1_PROBE_ALIVE_HOLD_S     3600.0f

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    THERMAL_GUARD_TRIP_NONE = 0,
    THERMAL_GUARD_TRIP_HEATING_FAILED, /* guard 1 */
    THERMAL_GUARD_TRIP_WRONG_DIRECTION, /* guard 2 */
    THERMAL_GUARD_TRIP_RUNAWAY,        /* guard 3 -- welded contact / shorted SSR */
    THERMAL_GUARD_TRIP_DRIFT,          /* guard 4 */
    THERMAL_GUARD_TRIP_MAX_TEMP,       /* guard 5 */
    THERMAL_GUARD_TRIP_MIN_TEMP,       /* guard 6 */
    THERMAL_GUARD_TRIP_SENSOR_INVALID, /* guard 7 */
    THERMAL_GUARD_TRIP_FROZEN,         /* guard 8 */
    THERMAL_GUARD_TRIP_CROSS_ZONE,     /* guard 8 (enum value 9) */
    THERMAL_GUARD_TRIP_RELAY_STALLED,  /* guards 1/2's relay-cycling discriminator --
                                        * see thermal_guard_input_t.relay_min_swing_c */
} thermal_guard_trip_t;

/* Per-zone thresholds. max_temp_c/min_temp_c come from zone_cfg_t
 * (user-configurable), as do every field below through the rest of the
 * struct (TODO.md 6A.3's "every threshold above is config, not a constant" --
 * closed 2026-08-16 for the thresholds it names explicitly: wrong-dir
 * rate/window, off-settle, runaway rate/margin, drift period, sensor
 * debounce count, frozen window). Every one of these follows the same
 * "0 means not configured, thermal_guard.c substitutes its own firmware-wide
 * default" convention as sanity_rate_c_per_min -- unlike cross_zone_max_delta_c
 * below, 0 here does NOT disable the guard, since these protect against
 * failures a kiln can hit with no operator tuning at all and must stay armed
 * by default. Guard 4's own settle/drift band is DRIFT_HYSTERESIS_C
 * (thermal_guard.c, still a firmware constant -- not asked for by TODO.md's
 * list) -- deliberately NOT the bang-bang hysteresis (heater_output.h owns
 * that one; it's too tight for this guard, see thermal_guard.c's guard-4
 * comment). Guard 1's PROGRESS_WINDOW_S/PROGRESS_DUTY_MIN are likewise still
 * firmware constants -- also not named in TODO.md's list. */
typedef struct {
    float max_temp_c;              /* guard 5 -- mandatory in spirit; 0 means "not set", treated as no ceiling */
    float min_temp_c;               /* guard 5 -- default -20 */
    float sanity_rate_c_per_min;    /* guards 1/2's rate threshold -- zone_cfg_t.sanity_rate_c_per_min,
                                     * 0 substituted with a default by the caller (same rule
                                     * profile_executor.c already applies elsewhere) */
    float wrong_dir_window_s;       /* guard 2's rolling window; 0 -> WRONG_DIR_WINDOW_S */
    float wrong_dir_rate_c_per_min; /* guard 2's falling-rate trip threshold; 0 -> WRONG_DIR_RATE_C_PER_MIN */
    float off_settle_s;             /* guard 3: delay before the ABSOLUTE MARGIN is judged after heat-off (0 -> OFF_SETTLE_S 120 s); for the RATE path it is only a floor (the rate settle is max(this, 300 s, 2 x response time), capped 900 s) */
    float runaway_rate_c_per_min;   /* guard 3's rate trip threshold; 0 -> RUNAWAY_RATE_C_PER_MIN */
    float runaway_margin_c;         /* guard 3's absolute-rise trip threshold; 0 -> RUNAWAY_MARGIN_C */
    float drift_period_s;           /* guard 4's sustained-excursion window; 0 -> DRIFT_PERIOD_S */
    float sensor_fault_debounce_ticks; /* guard 6's consecutive-bad-read count; 0 -> SENSOR_FAULT_DEBOUNCE_TICKS */
    float frozen_window_s;          /* guard 7's value-identity window; 0 -> FROZEN_WINDOW_S */
    /* Guard 8. **0 disables the check**, and that is the shipped default:
     * TODO.md 6A.5's last bullet is explicit that this threshold should be
     * informed by the measured cross-gain matrix K, and no real K has ever
     * been captured (no thermocouple hardware). Hard-coding a plausible
     * number and calling the guard "done" is exactly what that bullet says
     * not to do, so the mechanism ships disabled and the number stays the
     * operator's (or, later, the autotune matrix's) to supply. A kiln that
     * genuinely stratifies needs a generous value -- 150C is the figure
     * TODO.md floats as a starting guess, not a validated one. */
    float cross_zone_max_delta_c;
    float cross_zone_period_s;      /* 0 substituted with CROSS_ZONE_PERIOD_S_DEFAULT (600s) */
    /* 2026-08-27: the four thresholds this module used to hold as firmware
     * constants with no operator override at all -- the owner's "i dont realy
     * like magic numbers". Same 0-substitutes-a-default rule as every field
     * above; 0 does not disable. The named constants stay in thermal_guard.c
     * as the documented defaults. */
    float progress_duty_min;   /* guard 1 arms at/above this duty; 0 -> PROGRESS_DUTY_MIN */
    float progress_window_s;   /* guard 1's window; 0 -> PROGRESS_WINDOW_S. Note
                                * wrong_dir_window_s, if set, still overrides BOTH
                                * guards -- see thermal_guard.c's comment there. */
    float drift_hysteresis_c;  /* guard 4's settle band; 0 -> DRIFT_HYSTERESIS_C */
    float drift_below_hysteresis_c; /* guard 4: wider settle band BELOW the setpoint only (a released weak zone, WP-WZ); <= drift_hysteresis_c means no extra */
    float frozen_eps_c;        /* guard 7's movement epsilon; 0 -> FROZEN_EPS_C */
    /* Guard 1's ARRIVAL BAND -- added 2026-08-29 after guard 1 aborted a real
     * multi-segment firing in the middle of a healthy dwell. 0 -> PROGRESS_BAND_C.
     *
     * Guard 1 asks "heat is commanded and the zone is below setpoint, so is it
     * rising?". That question is only meaningful while the zone is still
     * CLIMBING TOWARD setpoint. Once a PID loop has arrived, it sits a little
     * below setpoint by construction (the steady-state offset a finite gain
     * leaves) and holds there at whatever duty the losses demand -- which on a
     * well-insulated kiln is easily above progress_duty_min. So a settled,
     * perfectly healthy dwell presents guard 1 with exactly its trip
     * condition: duty high, error positive, temperature not rising. Not rising
     * is the CORRECT behaviour there; it is what "settled" means.
     *
     * Within this many degrees of setpoint the guard therefore stops
     * demanding a rise and demands only that the zone does not FALL (guard
     * 2's falling-rate test, which is the shape a dead element actually takes
     * once the plant is already hot). Outside the band -- a ramp, a cold
     * start, a genuinely lagging zone -- guard 1 is unchanged.
     *
     * E3z-G2b: while the schedule is ramping (thermal_guard_input_t.g2_ramp_defer) this band also gates guard 2's
     * second window: a zone more than this far below setpoint is exempt there (guard 1 owns it). */
    float progress_band_c;
    /* Guard 1's climbing-branch window FLOOR, in seconds -- 2026-09-10,
     * docs/audits/esp_panic_after_zone0_guard_trip_2026-09-10.md. Unlike
     * every field above, 0 does NOT mean "substitute a firmware default":
     * it means "no derived floor available" (no trusted plant model this
     * tick), and thermal_guard_tick() leaves window_s completely alone in
     * that case -- byte-identical to before this field existed. When
     * nonzero (the caller has a valid model -- see
     * thermal_guard_derive_climb_window_floor_s() below, meant to be called
     * once per tick from the zone's cached ff_tau_s/ff_dead_time_s), it
     * raises guard 1's climbing window up to this floor if the configured/
     * fallback window would otherwise be shorter -- it can only lengthen
     * window_s, never shorten it, and it never touches guard 2's
     * falling-rate window. This is a per-tick LOCAL value the caller
     * computes fresh (same pattern profile_executor.c's guard_cfg_this_tick
     * already uses for sanity_rate_c_per_min), not a persisted zone_cfg_t
     * field -- the plant model can change (a fresh autotune) without an
     * operator ever touching Settings > Zones. */
    float climb_window_floor_s;
} thermal_guard_cfg_t;

/* Derives guard 1's climbing-branch window floor from a zone's identified
 * FOPDT plant model (tau_s, dead_time_s). Pure, host-testable, no I/O --
 * same discipline as s8_rate_guard_estimate.c's estimator, which this
 * mirrors: fails safe (returns 0.0f, meaning "no derived floor") on any
 * missing/non-finite/non-positive input rather than guessing, so a bad or
 * absent model can only fall back to thermal_guard.c's pre-existing
 * defaults/operator config -- it can never widen OR shrink the guard
 * silently. model_valid should be the same validity gate the caller already
 * applies to the model (e.g. profile_executor.c's zone_runtime_t.ff_enabled,
 * which zone_load_model() only sets once k_dc/tau_s/dead_time_s are all
 * finite and positive) -- this function does not re-derive that gate, only
 * defends against the specific sentinel/non-finite/<=0 cases documented at
 * its call site, since a caller's own validity flag has been wrong before
 * (s8_rate_guard_estimate.c's 2026-09-10 finding). Result is clamped to
 * [120s, 900s] -- see thermal_guard.c's CLIMB_WINDOW_FLOOR_MIN_S/MAX_S. */
float thermal_guard_derive_climb_window_floor_s(float tau_s, float dead_time_s, bool model_valid);
/* The floor the executor passes: the derived floor when a model gives one (unchanged, larger or smaller than 600 s), else
 * CLIMB_WINDOW_FLOOR_TUBE_S (600 s) when a thermocouple tube is declared for the zone, else 0 (bare thermocouple, nothing changes). An explicit operator progress_window_s > 0 switches the tube floor off (the operator's window is honoured unchanged); a model floor still applies. A NaN window is not an operator window. */
float thermal_guard_climb_window_floor_s(float tau_s, float dead_time_s, bool model_valid, bool tube_declared, float progress_window_s);
/* E3z-F3: the climb rate guard 1 demands while heating below setpoint (cfg->sanity_rate_c_per_min, 0/NaN/NULL ->
 * THERMAL_GUARD_DEFAULT_SANITY_RATE_C_PER_MIN, today 0.5 C/min = 7.5 C per 15 min). The PID held-schedule freeze
 * takes this as its minimum closing rate so the freeze never lets a zone climb slower than the guard requires. */
#define THERMAL_GUARD_DEFAULT_SANITY_RATE_C_PER_MIN 0.5f
static inline float thermal_guard_climb_floor_rate_c_per_min(const thermal_guard_cfg_t *cfg)
{
    return (cfg && cfg->sanity_rate_c_per_min > 0.0f) ? cfg->sanity_rate_c_per_min : THERMAL_GUARD_DEFAULT_SANITY_RATE_C_PER_MIN;
}

/* One call's worth of input. measurement_c must be the RAW (uncalibrated)
 * reading -- TODO.md 6A.7 is explicit that a calibration offset must not be
 * able to hide an out-of-range sensor from guards 5/6. sensor_ok folds
 * together spi_failed/isnan/THERMO_FAULT_OPEN|OVUV|TCRANGE -- the caller
 * (which already has MAX31856Reading) computes this so thermal_guard.c
 * doesn't need to know that header's bit layout.
 *
 * TODO.md 10.8 (multi-thermocouple-per-zone, 2026-08-17): with more than one
 * thermocouple channel assigned to a zone, sensor_ok/measurement_c are the
 * zone's COMBINED reading (thermo_combine.c's mean of that zone's valid
 * channels), not one channel's. Guard 6's "invalid" therefore already means
 * "every channel assigned to this zone is invalid" wherever this struct's
 * sensor_ok came from a combined read -- the caller (profile_executor.c)
 * is what changed to produce that; this module's own guard-6 code below is
 * unchanged, because it was always written against an opaque caller-decided
 * bool and never needed to know how many channels fed it. */
typedef struct {
    bool  sensor_ok;
    float measurement_c;
    float setpoint_c;
    /* setpoint_c means two different things depending on the caller, and
     * that ambiguity has already caused one real regression (guard 4's idle-
     * arming backstop, 2026-09-03): profile_executor.c fills setpoint_c with
     * a genuine target temperature the PID loop is driving toward. autotune_
     * engine.c's STEP method has no target at all -- open-loop, it fills
     * setpoint_c with a placeholder (historically the zone's max_temp_c
     * ceiling, or raw_c+headroom with no ceiling configured) purely to keep
     * guard 1's `error = setpoint_c - measurement_c` positive so guard 1's
     * rise-check branch (not guard 2's falling-rate branch) is what
     * evaluates a stalled STEP run. That placeholder is not a setpoint by
     * any definition a *drift-from-setpoint* check can use.
     *
     * no_setpoint makes that distinction explicit instead of leaving a
     * consumer to infer it from setpoint_c's magnitude. Default false (a
     * plain struct literal that doesn't name it, or memset(0), reads as
     * "setpoint_c is real") so every existing producer -- profile_executor.c
     * included, which this field's addition must not require touching --
     * keeps its current behavior with no source change. Only a producer
     * whose setpoint_c is a placeholder, not a target, sets this true.
     *
     * Any NEW guard that reads setpoint_c to mean "the target this zone is
     * trying to reach" (guard 4's drift check is the first; there will be
     * more) MUST check no_setpoint first and skip its setpoint-dependent
     * logic when true, exactly as guard 4 now does -- rather than compute
     * something from a placeholder value and pass every existing test
     * because profile_executor.c's tests never exercise the other producer.
     * Guards 1/2, which reason about the SIGN and magnitude of error/rise
     * rather than "are we near a real target", are deliberately unaffected
     * by this field -- autotune_engine.c's own progress_rise_check_relaxed
     * mechanism (below) is what covers STEP's guard 1/2 behavior instead. */
    bool  no_setpoint;
    float commanded_duty; /* what this tick decided to drive, 0..1, AFTER any
                           * safety-refusal -- guards reason about what was
                           * actually commanded, not what control wanted */
    float dt_s;
    /* The zone's effective upper duty limit THIS tick (0..1): the lowest of every cap that can hold commanded_duty down (bootstrap
     * cold cap, ...). 0, NaN or above 1 = unset = 1.0, so a producer that omits it is judged against the full scale. Guards 1/2 trip
     * only while the window's average (commanded_duty / rail per tick, capped at 1, time-weighted) is >= THERMAL_GUARD_G12_AT_RAIL_FRAC. A producer that commands a fixed duty (autotune engine)
     * passes that duty, so it is always at its rail. */
    float duty_rail;
    /* G1QUICK-M4: the duty the stored zone model says holds this zone at its setpoint (the executor ff_hold). 0, NaN or above 1 = no model = the below-rail probe is off. Every autotune path leaves it 0. */
    float model_hold_duty;
    bool  g1_probe_ok;   /* G1QUICK-M4 round 3: the executor may command this zone at its rail (a running profile, not ride-through, heat not blocked). Autotune producers leave it false. Round 4: a sub-rail guard 1 failure becomes a probe only with the zone's ALIVE proof (g1_proof_s), never otherwise */
    bool  g1_held_by_peer; /* the ramp lock holds the shared setpoint for ANOTHER zone and this zone is not lagging itself: the schedule is paused for it, so its setpoint stands still or, with ramp assist stretching (ramp_lock_held stays true while the setpoint creeps on), moves only slowly; a zone dropped from the lagging mask by the weak-zone release also counts as held although it lags. "Not climbing" is weak evidence either way and the below-rail tracker pauses. Default false = unchanged */
    float g1_pid_duty;   /* G1QUICK-M4 round 6: > 0 only in a tick where the executor forces this zone to its rail for a probe: the duty the PID asked (floored at 0.001). Guard 1's own window counts it instead of the forced commanded_duty; 0 = no override (every other producer) */
    /* SR-10: true when commanded_duty is positive but heater_output rendered
     * the relay OFF for the whole current window (on-time under the minimum
     * on-time floor, on_ms_this_window == 0). The relay is physically commanded
     * off, so guard 3 (runaway / welded relay) arms exactly as at duty 0.
     * Default false = unchanged behaviour for every producer that omits it. */
    bool relay_held_off;
    /* szct: true when the relay was actually WRITTEN off for this tick's interval while commanded_duty is positive (the single-zone relay engine's low
     * half-cycle: the heater's minimum on-time floor renders a low duty of 0.15 fully off). Opens ONLY guard 3's CT path (the same guard3_ct_step, same
     * wait and sustain, restarted by any written-on tick); the margin and rate paths stay unarmed, because a kiln coasts upward after its heat is cut.
     * Default false = unchanged behaviour for every other producer. */
    bool relay_written_off;
    /* tcdrop L5: this tick's measurement is a held (last trusted) value, not a live sample. Guard 7 pauses its frozen timer on it (a held
     * value is constant by construction, not a frozen sensor); guard 3's rate windows start and end on live ticks only (a held tick
     * is never an end point; a deferral keeps the previous rate), and its heat-off window takes no baseline on one (the CT path and the absolute margin are unchanged). Default false = unchanged for every producer that omits it. */
    bool reading_held;

    /* Guard 8's view of the other zones this tick, from the SAME snapshot
     * (profile_executor.c reads every channel once per tick precisely so
     * control, guards, and history see one consistent picture). Entries are
     * raw readings, same contract as measurement_c above; peer_ok[i] false
     * means that channel had no trustworthy reading and is skipped rather
     * than compared against garbage. peer_index_self names this zone's own
     * slot so it can be excluded. Leave peer_count 0 (and the pointers NULL)
     * to skip guard 8 entirely -- a single-zone run has nothing to compare
     * against, which is one of the two reasons the guard can be inactive;
     * the other is cross_zone_max_delta_c == 0. */
    const float *peer_c;
    const bool  *peer_ok;
    uint8_t      peer_count;
    uint8_t      peer_index_self;
    /* peer_is_on_off[i] true means that channel belongs to a ZONE_TYPE_
     * ON_OFF zone (docs/ON_OFF_ZONE.md sec 1, guard 8/cross-zone row):
     * an on/off device's channel is not comparable to a heater's, so it must
     * be excluded from the OTHER side of every cross-zone comparison too, not
     * just skipped when it is the zone being ticked (see on_off_zone below).
     * NULL means "no on/off zones in this snapshot" -- every peer is treated
     * as comparable, bit-identical to before this field existed. */
    const bool  *peer_is_on_off;
    /* g1ct gate G-P: each channel's own effective (commanded) setpoint in the frame of peer_c (raw readings: the setpoint minus that zone's calibration offset), same indexing; NULL or a NaN entry = unknown, no denial. A peer reading
     * THERMAL_GUARD_G1CT_PEER_OVER_C or more above ITS setpoint is over-fired: guard 1's current relief is denied (a parked weak zone does not read over its own setpoint). */
    const float *peer_setpoint_c;
    /* True when THIS zone (the one thermal_guard_tick() is being called for)
     * is ZONE_TYPE_ON_OFF (docs/ON_OFF_ZONE.md sec 1's guard table).
     * Guards 1 (heating-failed), 2 (wrong-direction), 3 (runaway) and 4
     * (drift) all read a signature that a correctly-operating on/off device
     * (a vent commanding duty 1.0 for hours with a flat or FALLING reading)
     * produces as its completely normal, healthy behaviour -- guard 1's trip
     * condition is identical to a working vent's signature, so there is no
     * way to relax any of the four rather than not run them at all. Guards 5
     * (max/min temp), 6 (sensor validity) and 7 (frozen sensor) are NOT
     * gated by this flag -- they protect the kiln/sensor regardless of what
     * the relay drives, and stay live whenever the zone has a thermocouple.
     * Defaults false (a plain struct literal or memset(0)) so every existing
     * caller/zone is bit-identical to before this field existed. */
    bool on_off_zone;

    /* Guard 3 context (g3lag 2026-12-19); all zero-initialised = unknown.
     * response_time_s: this zone's best known thermal response time (the larger of the identified dead time
     * and this run's measured first response); 0/NaN = unknown. other_zones_duty: mean commanded duty of the
     * OTHER guarded zones this tick (coupled heat). full_power_rate_c_per_min: this zone's own full-power rise
     * rate AT ITS CURRENT TEMPERATURE (60 x max(K - (T - Tamb), floor) / tau), 0 = no model.
     * ct_evidence: calibrated CT, fresh link data, this zone's CT channel not shared: ct_current_a >=
     * ct_weld_threshold_a with the relay fully off trips (current path). ct_veto: in addition the CT has been
     * seen at or above the threshold with this zone's relay on during THIS run (so it is plausible); only then
     * does the temperature RATE path stand down. ct_stale: the CT is configured but the link data is older
     * than the freshness limit this tick (the current sustain counter neither counts nor resets). */
    float response_time_s;
    float other_zones_duty;
    float full_power_rate_c_per_min;
    /* G3PLANRISE: another guarded, heat-driven zone follows the same plan (the executor sets it; false = no plan allowance, the default for every other caller; a one-zone kiln has nothing else that heats the zone with its heater off). */
    bool  g3_one_zone; /* G3CATCH: the only zone being fired (no other guarded zone), not an autotune run: guard 3 may excuse a cold reading that is still catching up its tube */
    bool  g3_neighbours;
    /* g4cool 2026-12-20: this zone's natural cooling rate with the heat off AT ITS CURRENT TEMPERATURE,
     * 60 x (T - Tamb) / tau (same K/tau/ambient model as full_power_rate_c_per_min), 0 = no model.
     * Guard 4 derives the fall it requires of an above-band, heat-off zone from it (thermal_guard_natural_cool_rate fills it, with the
     * no-model constant when the zone has no usable tau); 0 = unknown, the 0.5 C floor alone. */
    float natural_cool_rate_c_per_min;
    /* coolend: the same rate with the stored tau clamped to THERMAL_GUARD_TAU_MAX_S (thermal_guard_natural_cool_rate_tail): decides which rule judges (the switch point);
     * 0 = the producer does not supply it, natural_cool_rate_c_per_min decides. The fall rule's requirement always comes from natural_cool_rate_c_per_min. */
    float natural_cool_rate_tail_c_per_min;
    bool  ct_evidence;
    bool  ct_veto;
    /* g4ct (2026-12-21 third review): the two pieces of current-sensor evidence guard 4 reads, deliberately NOT ct_veto (the executor drops that latch after
     * GUARD3_VETO_EXPIRE_S of relay-on time without current, which a zone at its rail with a dead element reaches 30 s into the excursion).
     * ct_live_run: this zone's sensor showed on-current at or above the threshold with the relay on at some time THIS run (the executor's g4_seen_mask).
     * ct_live_stretch: the sensor showed on-current during the most recent relay-on stretch (the executor's g4_stretch_mask). Default false. */
    bool  ct_live_run;
    bool  ct_live_stretch;
    bool  ct_stale;
    float ct_current_a;
    float ct_weld_threshold_a;
    /* g4ct (fourth review MED-1): the current threshold guard 4's evidence uses: an ABSOLUTE floor (the executor passes GUARD3_CT_MIN_ABS_A), never a ratio of a stored
     * normal current and not guard 3's ct_weld_threshold_a (which can be the Pico's i_present, half the smallest stored normal). NaN or not above 0 = not supplied:
     * guard 4 then falls back to ct_weld_threshold_a (unit tests that fill only that field). */
    float ct_g4_threshold_a;

    /* Relaxes ONLY guard 1's "still rising" requirement for this tick.
     * Exists for autotune_engine.c's step test: a step response that has
     * genuinely reached (or is approaching) its asymptote legitimately
     * stops rising, and guard 1 previously could not tell that apart from a
     * dead element -- it fired on an honest, successful identification
     * exactly as the run was about to succeed (confirmed on the bench, zone
     * 0, 100% duty: aborted at 840s, 69.61C, "rose only 0.5C in 1.0min",
     * approaching a ~72C asymptote).
     *
     * IMPORTANT, found in review of the first version of this mechanism:
     * during a step test guard 2 (falling while heating, "every other guard
     * is unaffected" as this comment used to claim) is ALSO effectively
     * silenced by this flag in practice, even though its own code path never
     * reads it -- autotune_engine.c pins this run's setpoint_c to the
     * zone's ceiling for the whole test, so `climbing` (the arrival-band
     * check just above, in thermal_guard.c) is true on nearly every tick and
     * guard 2's falling branch is structurally almost never reached whether
     * or not this flag is set. autotune_engine.c therefore does NOT rely on
     * guard 2 to catch an element dying after this flag goes true -- it
     * tracks its own running-peak-vs-current-rise check
     * (step_rise_running_max_c / AUTOTUNE_ELEMENT_DEATH_DROP_C) and aborts
     * through escalate_and_abort() directly, the same trip reason and
     * severity guard 2 itself would have used, once a real drop is seen.
     * See that file's comments for the reasoning -- this field's own
     * scope is still "relax guard 1's rise check, nothing else in this
     * file's code", the caller-side mitigation for guard 2's practical
     * unreachability lives in autotune_engine.c, not here.
     *
     * Callers earn this by proving the element genuinely heats FIRST --
     * autotune_engine.c only ever sets it true once the zone's cumulative
     * rise from baseline has crossed a small ABSOLUTE alive threshold
     * (AUTOTUNE_ELEMENT_ALIVE_RISE_C, autotune_engine.c) with a genuine
     * onset already detected -- deliberately NOT finalize_fit()'s much
     * larger fit-trust threshold, which the first version of this mechanism
     * reused and which never actually engaged before guard 1 tripped on the
     * measured plant (see that constant's own comment for the arithmetic).
     * Before that threshold, and for a dead element that never reaches it,
     * guard 1 behaves exactly as it always has -- this field defaults false
     * (a plain struct literal that doesn't name it, or a memset(0), reads
     * as "not relaxed"), and profile_executor.c's own thermal_guard_input_t
     * construction never sets it, so an ordinary firing sees no behavior
     * change at all. */
    bool progress_rise_check_relaxed;

    /* EA C7 (docs/ELEMENT_AGING_PLAN.md F4): the producer (profile_executor.c)
     * sets this only when schedule stretch is on AND the ramp lock is held or
     * a stretch is active this tick. Guard 1's climbing branch then lowers
     * its required rate to min(sanity_rate, THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN)
     * but ONLY while commanded_duty >= THERMAL_GUARD_SLOW_CLIMB_DUTY_MIN and
     * measurement_c >= THERMAL_GUARD_SLOW_CLIMB_MIN_C (saturated, hot: an aged
     * element near its ceiling). Default false = unchanged behaviour. */
    bool slow_climb_ok;
    /* EA C3 finish-short latch (owner 2026-11-19): guard 1 demands no rise from this zone. Guard 2,
     * guard 7 and every other guard are unchanged. The executor clears it per the latch rules. */
    bool finish_short;
    /* g4below: the executor's hold timer is frozen waiting on this zone and no bounded wait is in force (a dwell, this zone holds the ramp lock, the arrival gate is not
     * waiting): guard 4's below-band relief is refused, so a frozen hold can never wait without bound on a laggard that climbs 0.6 C/min. Default false. */
    bool g4_no_relief;
    /* EA-14: executor sets this while the arrival hold's stall window is still filling (bounded 300 s):
     * a guard 1 rise shortfall is not tripped, the window just slides. Default false. */
    bool g1_defer;
    /* NOCTHOT (docs/sim/NOCTHOT_STUDY.md): this zone never delivered a usable current sample this run and its hold-off time (EXEC_NOCTHOT_LIMIT_S) is not used up: guard 1's current relief then skips only its current clause (g1ct_relief_core). Default false = today's rule; the autotune evidence builder leaves it false. The below-rail probe's window is built from the SAME input (g1ct_relief_core serves both windows), so the probe window gets the relief too. */
    bool g1_no_ct;
    /* NOCTHOT H1: the peers of this zone are throttling (their running mean commanded duty is under EXEC_NOCTHOT_PEER_DUTY): the whole kiln is not at its limit, so a zone that lags is behind alone (a low-reading thermocouple, a weak element) and guard 1's current relief is refused, with or without a current clause. Default false = today's rule; the autotune evidence builder leaves it false. Only a zone without any current sample gets it (a zone with a sensor keeps today's rule: see the safety case, NOCTHOT H1). */
    bool g1_peers_low;
    /* TCTWO-ALONE: this zone is the last one with a working thermocouple (every other driving zone is in a gap or in ride-through, short or for good) and its own 45 min history is that of a kiln near its power limit
     * (the one-zone plateau test). There is no peer left to corroborate the relief above, so this stands in for the peer clause; the current, 600 C and "not falling" clauses stay. Default false = today's rule. */
    bool g1_alone_ok;
    /* E3z-G2b (owner 2026-12-17, narrowed to ramps by the coordinator): true while the schedule is RAMPING (the
     * setpoint is moving; not dwelling/holding). Then guard 2's second window is exempt while the zone is more
     * than progress_band_c below setpoint (guard 1 owns it). Default false = guard 2 unchanged (dwell behaviour). */
    bool g2_ramp_defer;
    /* WT-COOL-G12: true only while the schedule's CURRENT segment is a falling segment (its target is below its start). Only then do guards
     * 1/2 judge a falling setpoint as the zone's own programmed fall. A setpoint that falls for any other reason (the weak-zone back-off sets
     * a lead's setpoint from the laggard's reading, a live edit, autotune) is never excused. Default false = fail closed. */
    bool sp_cooling;

    /* Selects guards 1/2's RELAY-CYCLING discriminator for this tick, added
     * after review found the directional (climbing/falling) test from the
     * step-test path structurally unsafe for a bang-bang relay run --
     * autotune_engine.c's own comment on why the PWM-duty fix armed guards
     * 1/2 for every tick of a relay run (previously they were inert on this
     * path) explains how the exposure got here.
     *
     * A relay run does not behave like a step or a settled dwell: it is
     * deliberately, continuously crossing back and forth through the
     * setpoint, so `error > band` ("still climbing toward setpoint") and its
     * negation are both true many times a minute and say nothing about
     * health. Guard 1's "must be rising" and guard 2's "must not be falling"
     * tests each cover only ONE half of a cycle that a healthy run is
     * SUPPOSED to spend the other half doing -- evaluated against a single
     * window landing on a downswing (guard 2) or the cooling half of a
     * wide-hysteresis cycle (guard 1), either fires on a perfectly healthy
     * oscillation.
     *
     * The property that actually distinguishes a live element from a dead
     * one during relay cycling is not direction, it's AMPLITUDE: a live
     * element's reading must cross both switching-band edges (setpoint -/+
     * the run's hysteresis h) to have produced the cycling in the first
     * place -- relay_law_tick() only flips branches when the measurement
     * reaches setpoint-h or setpoint+h, so any element that is actually
     * driving the plant guarantees a swing of at least 2*h peak-to-trough,
     * before dead-time overshoot even adds to it. A dead or disconnected
     * element produces no such swing regardless of which way the branch
     * happens to be pointing -- the reading just sits flat (thermocouple
     * noise only, typically well under 1C) while the relay law dutifully
     * keeps switching on a schedule the plant never follows.
     *
     * So: when this field is > 0.0f, guards 1/2 stop asking "is it moving
     * the right way" and instead track the min/max reading across the same
     * rolling window, tripping THERMAL_GUARD_TRIP_RELAY_STALLED only if the
     * window's whole span (max - min) stays below this floor -- direction
     * never enters into it, so a downswing, a long cooling half-cycle, or a
     * wide operator-chosen hysteresis (h up to AUTOTUNE_RELAY_MAX_H_C) never
     * trips it as long as the element is genuinely producing the swing its
     * own switching band requires. autotune_engine.c sets this to
     * 2*relay_h (the physical floor above) only for AUTOTUNE_METHOD_RELAY;
     * every other caller leaves it at its zero default and guards 1/2 keep
     * their ordinary directional behaviour unchanged -- this field and
     * progress_rise_check_relaxed are mutually exclusive in practice (STEP
     * sets the latter, RELAY sets this one) but nothing here enforces that;
     * a nonzero value here simply takes priority for guards 1/2 on this
     * tick, and progress_rise_check_relaxed is ignored while it does. */
    float relay_min_swing_c;
    /* TC protection-tube lead (2026-10-16): the sheath-lag compensation's
     * correction this tick, i.e. compensated reading minus calibrated reading
     * (tc_lag_comp.c's corr_c), 0 when the zone has no tube (tc_sheath_tau_s
     * 0) or the filter just reset. measurement_c stays RAW. The guards that
     * a lagging sensor would make late evaluate both domains and take the
     * trip-favouring one, so a guard never reacts later than on raw alone:
     *   guard 5 max-temp: measurement_c + max(0, lead_c)
     *   guards 1/2 window rise: min(raw rise, compensated rise)
     *   guard 3 runaway rise/rate: max(raw, compensated)
     * Guards 4/6/7/8/9 and relay-stalled stay on raw (min-temp is the
     * cooling direction, frozen/sensor-invalid/cross-zone are properties of
     * the sensor itself). Zero-initialised by every designated initialiser
     * that predates it. */
    float lead_c;
    /* Calibration offset (calibrated minus raw, C) for this zone's reading; 0 = none.
     * measurement_c stays RAW for every guard; ONLY guard 2's overshoot-recovery
     * exemption (owner 2026-12-14) uses measurement_c + cal_offset_c, because
     * setpoint_c lives in the calibrated frame. Never hides a sensor fault. */
    float cal_offset_c;
} thermal_guard_input_t;

typedef struct {
    bool     is_tripped;
    thermal_guard_trip_t reason;
    char     detail[96];

    /* Guards 1/2: rolling window over commanded-heat periods. */
    bool  progress_window_active;
    float progress_window_start_c;
    float progress_window_start_lead_c; /* lead_c when progress_window_start_c was taken */
    bool  g1_prev_valid;                /* ONEZONE-G1: g1_prev_meas_c holds the previous tick's reading */
    float g1_prev_meas_c;
    float progress_window_jump_c;       /* ONEZONE-G1: signed sum of the one-tick jumps (EDGE_C to EDGE_MAX_C) since this window opened */
    float progress_window_jump_down_c;  /* ONEZONE-G1: largest single one-tick jump down since this window opened (>= 0) */
    float g1_up_left_s, g1_down_left_s, g1_up_c, g1_down_c; /* ONEZONE-G1: seconds of memory left of the last one-tick jump of THERMAL_GUARD_G1_PAIR_C or more up / down (0 = none), and its size */
    bool  progress_window_start_edge;   /* ONEZONE-G1: an edge lay within EDGE_MEMORY_S of the window start */
    float g1_edge_left_s;               /* seconds of memory left of the last one-tick jump of THERMAL_GUARD_G1_EDGE_C or more (0 = none; a zeroed state means none) */
    float progress_window_elapsed_s;
    /* Relay-cycling discriminator's own running extremes across the SAME
     * window as the fields above -- see thermal_guard_input_t.relay_min_swing_c.
     * Tracked unconditionally whenever the window is active (trivially cheap,
     * two comparisons a tick) so a mid-run switch of relay_min_swing_c from 0
     * to nonzero -- not that any caller does this today -- would already see
     * a populated window instead of one sample wide. */
    float progress_window_min_c;
    float progress_window_max_c;
    /* G1FRAME: guard 1's rise within the window: the highest 60 s MEAN of the reading seen in it (a single noisy or spiked sample cannot count), and the running block. A zone that swings with a duty cycle has risen at some moment. */
    float g1_rise_peak_c;
    float g1_rise_ref_c; /* the start the peak is measured from: the higher of the start reading and the FIRST 60 s mean (one low noisy start sample must not look like a rise); valid once that block is complete */
    bool  g1_rise_ref_ok;
    float g1_rise_blk_sum;
    float g1_rise_blk_s;
    /* G1QUICK-M4: the below-rail probe tracker (its own window, separate from the progress window) and its output. All zero = idle; reset, restart_windows and probe_clear zero them together. */
    bool  g1_probe;          /* output: the executor commands this zone at its rail while set */
    bool  g1_probe_new;      /* set at the probe start; the executor reads and clears it to log once per probe */
    bool  bq_active;
    float g1_pr_start_c, g1_pr_start_lead_c, g1_pr_elapsed_s; /* the running probe's own rise tracker (round 4) */
    float g1_pr_w_start_c, g1_pr_w_lead_c, g1_pr_w_elapsed_s; /* the probe's own window anchor (restarts every guard 1 window length; the probe ends after two) */
    float g1_pr_duty_s, g1_pr_min_duty, g1_pr_ct_s, g1_pr_sn, g1_pr_st, g1_pr_sy, g1_pr_stt, g1_pr_sty; /* round 5: the probe's OWN guard 1 window (rail-normalised duty seconds, minimum duty, CT seconds, slope sums); guard 1's own window runs untouched beside it */
    float g1_proof_s;       /* round 4: seconds the zone's ALIVE proof still holds (a probe ended alive, error under E_MIN, rose the at-rail requirement and at least ALIVE_MIN_C); 0 = no proof. Cleared by reset, restart_windows, a trip, run end, cooling; NOT by a probe end */
    float bq_start_c, bq_start_sp_c, bq_start_lead_c, bq_elapsed_s, bq_duty_s, bq_hold_s;
    float progress_window_duty_s;   /* g12 gate: sum over the window ticks of (commanded duty / rail) x dt; the window-average duty fraction is this over progress_window_elapsed_s */
    float progress_window_cmd_duty_s; /* round 6: the same sum on the commanded (probe-forced) duty; guard 2 judges this one */
    float progress_window_ct_s;     /* g1ct: seconds of this window with a fresh, usable CT reading at or above the absolute threshold (ct_g4_threshold_a); the zone element carried current. Reset with the window */
    float g1s_n, g1s_t, g1s_y, g1s_tt, g1s_ty; /* g1ct gate G-F: least-squares slope of the reading over the guard 1 window as running sums (samples, sum t, sum y, sum t^2, sum t*y; t in minutes from the window start, y relative to the window's first reading). Reset with the window */
    float progress_window_start_sp_c; /* cool: setpoint when this window started; a fall since then is the zone's own programmed fall (guards 1 and 2 judge the reading against it) */
    float sp_prev_c;                  /* setpoint at the start of the current 60 s block (guard 1/2 window active) */
    float sp_mark_s;                  /* age of that block, s */
    float sp_fall_c_per_min;          /* the setpoint's fall over the last COMPLETED 60 s block, C/min (negative = rising); drives the guard 1 blend */
    float g2_start_sp_c;              /* the same for the armed second window */
    float progress_window_min_duty; /* G1 relief (2026-12-15): minimum commanded duty over the current guard-1 window; NaN counts as 0 */
    /* Guard 2 second check (owner 2026-12-14): a first failing 120 s window arms
     * this; it trips only if the NEXT 120 s (own start reading, evaluated every
     * tick, but only INSIDE the arrival band since owner 2026-12-17 E3z-G2b: outside it guard 1 owns the zone) also falls faster than the threshold. Cleared
     * whenever the duty-high window drops. RAM only, not persisted. */
    bool  g2_armed;
    float g2_elapsed_s;
    float g2_start_c;
    float g2_start_lead_c; /* lead_c when g2_start_c was taken */
    float g2_duty_s;       /* g12 gate: the same sum over the armed second window */

    /* Guard 3: sustained duty==0 while temperature still rises.
     * runaway_baseline_c is where the temperature was when heat was commanded
     * off (the margin check's reference); the rate check uses its own
     * baseline, latched when the settle window ends, so its rise and its
     * elapsed time cover the same interval -- see thermal_guard.c for the
     * false positive that cost. */
    bool  off_window_active;
    bool  ct_stretch_active;           /* szct: a CT-only off-stretch is being timed (off_window_elapsed_s) while commanded_duty > 0 */
    float off_window_elapsed_s;
    float runaway_baseline_c;
    float g3_allow_c;                  /* G3PLANRISE: the plan's own rise since the heat-off window began (each tick capped at GUARD3_PLAN_RATE_CAP_C_PER_HR), accumulated for every zone with neighbours; applied by the margin per its rules */
    float g3_cond_s;                   /* G3EARLY: seconds of this heat-off window with fresh element current at or above the absolute floor ct_g4_threshold_a (after GUARD3_CT_WAIT_S); sustained GUARD3_CT_SUSTAIN_S (60 s, as the current path) it is conduction and removes the allowance */
    float g3_nbr_heat_c;               /* G3OWNRES: heat the driven neighbours could have delivered to this zone since its heat-off (C): sum of coupling x neighbour mean duty x this zone's full-power rate x dt */
    float g3c_bin_c[16];               /* G3CATCH: mean reading of each equal slice of this heat-off window; when full, pairs are merged and the slice length doubles */
    float g3c_bin_s, g3c_sum, g3c_cnt, g3c_t; /* G3CATCH: slice length, running sum, ticks and time of the open slice */
    uint8_t g3c_n;                     /* G3CATCH: closed slices */
    float g3_nbr_duty_s;               /* G3EARLY: the other zones' commanded duty summed over this heat-off window (duty x seconds; divide by off_window_elapsed_s for the window mean) */
    float g3_sp_max_c;                 /* G3PLANRISE: highest setpoint seen since the window began (only a new maximum adds to g3_allow_c) */
    float runaway_baseline_lead_c; /* lead_c when runaway_baseline_c was taken */
    bool  runaway_rate_baseline_valid;
    float runaway_rate_baseline_c;
    float runaway_rate_baseline_lead_c; /* lead_c when runaway_rate_baseline_c was taken */
    float runaway_rate_elapsed_s;
    float runaway_prev_rate_c_per_min; /* g3lag: previous complete 60 s window's rate */
    bool  runaway_prev_rate_valid;
    float ct_weld_s;                   /* g3lag: seconds of CT current with the relay commanded off */
    float ct_stale_s;                  /* g3lag L8: consecutive seconds the CT link data was stale */
    bool  g3_margin_widened;           /* G3MARGIN: the margin carried the CT extra on the last fresh tick of this window */
    float runaway_rate_settle_s;       /* g3lag M3: rate-path settle, latched at the start of each heat-off window */
    /* G3NOISE: the rate path judges the slope over a sliding span of three 60 s windows (two earlier ones kept here), not one window. */
    float runaway_span_base_c[2];      /* baselines of the two previous windows; [1] is the oldest (the span start once two exist) */
    float runaway_span_dur_s[2];       /* real durations of those two windows */
    float runaway_span_prev_c_per_min; /* previous span slope (decay check) */
    uint8_t runaway_span_n;            /* complete earlier windows held, 0..2 */
    bool  runaway_span_coupled[2];     /* per stored window: neighbours drove it (the span is coupled if any of its three windows was) */
    bool  runaway_span_prev_valid;

    /* Guard 4: at_setpoint_window_active latches true once the zone has ever
     * settled within DRIFT_HYSTERESIS_C of setpoint; at_setpoint_elapsed_s
     * then tracks continuous time spent OUTSIDE that band since settling
     * (reset to 0 on every tick back inside it) -- see thermal_guard.c. */
    bool  at_setpoint_window_active;
    float at_setpoint_elapsed_s;
    /* g4cool: cooling window of an above-band zone whose heat is off for the whole window (see thermal_guard.c).
     * cool_active/cool_elapsed_s/cool_start_c/cool_need_c are the window; cool_exempt_windows counts the windows
     * that passed (the zone was cooling slower than programmed, not faulted); cool_exempt_now is true from the
     * first passed window until the zone leaves the exemption (a non-latching diagnostic, nothing trips on it). */
    bool  cool_active;
    float cool_elapsed_s;
    float cool_start_c;
    float cool_need_c;
    uint16_t cool_exempt_windows;
    bool  cool_exempt_now;
    float cool_rise_prev_c; /* coolend: rise of the previous tail window when it rose by G4_TAIL_RISE_C or more, else 0 (two rising windows in a row trip) */
    float cool_rise_c; /* coolend: rise of the last completed tail window (60 s mean at its end minus 60 s mean at its start) */
    float cool_s0_sum, cool_s1_sum; /* coolend: sums of the readings in the first / last 60 s of the window */
    uint16_t cool_s0_n, cool_s1_n;
    bool  drift_in_band; /* coolend: guard 4's own answer this tick: the reading is within its drift band of the setpoint (the executor bound skips such zones) */
    bool  cool_tail_live; /* coolend: heat off, above the band and judged by the tail rule: true from the window start until the zone is in band / heat on / not above (stays true between two passing windows, so the executor bound reads a stable flag) */
    bool  cool_tail; /* coolend: this window is judged by "not rising" (model term under 0.5 C) */
    float g4b_slow_c; /* g4below: 20 s moving average of the reading; the tick the zone leaves the band is compared with it (a reading that fell is no slow zone) */
    bool  g4b_slow_valid;
    bool  g4b_prev_rail; /* g4below: the last in-band tick was at the rail (duty / rail >= THERMAL_GUARD_G12_AT_RAIL_FRAC, relay not held off) */
    bool  g4c_proof; /* g4ct: above the band, every settled tick of this window had usable evidence, ct_live_stretch, and a reading under ct_weld_threshold_a */
    bool  g4c_cur;   /* g4ct: some settled tick (age >= GUARD3_CT_WAIT_S) of this above-band window showed current at or above the threshold */
    bool  g4b_judged; /* g4ct (M3): below the band, some tick of this period had usable evidence with ct_live_run (the sensor was proven live this run) */
    bool  g4b_cur;    /* g4ct (M3): below the band, some tick of this period showed current at or above the threshold */
    uint8_t g4b_since; /* g4below: ticks since the last period boundary that granted relief (255 = none this excursion) */
    uint8_t g4b_fall_n; /* g4below: consecutive finite ticks with the reading more than G4_BELOW_FELL_C under its 20 s average */
    float g4r_left_s; /* PAUSELIM: seconds left of the post-pause allowance (0 = none): a zone at its rail that is only recovering from a pause is not a drift fault */
    float g4r_ref_c;  /* PAUSELIM: the zone's reading when the pause began */
    float g4r_floor_c; /* PAUSELIM: its reading at the resume less THERMAL_GUARD_G4R_BELOW_C: further under it is not a recovery */
    uint8_t g4r_pad[12]; /* the size of this struct sets how executor_task_entry addresses zones[]: with 4 or 8 bytes here (and the ONEZONE-G1 fields) its frame is 704 B and check_executor_task_stack_budget fails (3456 B, ceiling 3440 B); 12 gives 688 B (3440 B). Re-measure after any field change in this struct */
    uint8_t g4c_grace; /* g4ct: windows excused by the proven-live sensor so far in this heat-off stretch (at most G4C_LIVE_GRACE_WINDOWS) */
    bool  g4b_relief_ok; /* g4below: this excursion left the band at the rail with a reading that had not fallen; false from reset, cleared inside the band */
    /* finshort: seconds the zone has been below the band at its duty rail without a break (relay not held off, reading finite); 0 inside the band, above it, or on any tick off the rail. */
    float g4f_rail_s;
    bool  g4f_cur;    /* finshort: some tick of that unbroken at-rail stretch showed current at or above the absolute threshold (own sensor usable) */
    float g4f_nocur_s; /* finshort: seconds since the last tick of that stretch that showed such current (0 on a tick that does) */
    float g4f_start_c;      /* finshort: the reading on the first tick of the drift clock for this trip (captured where at_setpoint_elapsed_s is 0, reset with it) */
    bool  g4f_start_valid;  /* finshort: g4f_start_c is a finite reading of this clock (overwritten on the first drift tick of each clock; cleared where a whole period is credited) */
    bool  g4f_follow_ok;   /* g4follow (docs/sim/G4FOLLOW_STUDY.md): at the drift trip: g4f_end_ok's conditions without the climb clause (below band, at the rail the whole period, own current proven and recent, no valid peer far below) */
    bool  g4f_rail_ok;     /* G4CLIMB (docs/sim/G4FOLLOW_STUDY.md section 12): at a below-band drift trip: below the band and at the rail the whole drift period, nothing about current or climb (the executor judges the plateau shape and the current) */
    bool  g4f_end_ok; /* finshort: set at the moment of a below-band drift trip, never otherwise: the zone sat at its rail for the whole drift period, its sensor proven live this run and showed current, and the last tick with current is at most G4F_CUR_MAX_AGE_S old (reset with the state) */
    /* Guard 4's arming backstop -- cumulative time spent NOT actively
     * demanding heat (commanded_duty below progress_duty_min, the same
     * threshold guard 1 uses), accumulated regardless of at_setpoint_
     * window_active. A zone that starts a run already hot (or otherwise
     * never settles within DRIFT_HYSTERESIS_C even once) used to leave
     * at_setpoint_window_active permanently false, which meant guard 4's
     * sustained-excursion clock could never even start -- see thermal_
     * guard.c's guard-4 comment for the full reasoning, and for why this is
     * gated on duty (not plain wall-clock time): a zone actively climbing
     * toward a distant setpoint at high duty can legitimately take far
     * longer than DRIFT_PERIOD_S to first close a 25C gap on a
     * heavy/well-insulated kiln, and gating on duty keeps that case from
     * ever arming this backstop -- guard 1 already owns "commanding heat
     * but not progressing". This field only accumulates while the zone is
     * NOT trying, which is exactly the shape of the hot-start gap it
     * exists to close. */
    float idle_elapsed_s;

    /* Guard 6: consecutive-bad-read debounce. */
    uint8_t sensor_fault_streak;

    /* Guard 7: value-identity window. */
    bool  frozen_window_active;
    float frozen_last_c;
    float frozen_elapsed_s;

    /* Guard 8: continuous time this zone has been implausibly far from its
     * furthest-away peer. Reset the moment it comes back inside the band --
     * real kilns stratify transiently, and only a *sustained* disagreement
     * says a thermocouple has left the building. */
    float cross_zone_elapsed_s;
} thermal_guard_state_t;

/* g4cool: the natural cooling rate (C/min, heat off) guard 4 judges an above-band zone's fall against: 60 x (T - Tamb) / tau.
 * tau_s non-finite or below THERMAL_GUARD_TAU_MIN_S (a tiny tau would demand an impossible fall) = no model: the slowest kiln time constant
 * assumed before a tune, THERMAL_GUARD_TAU_MAX_S, is used instead. 0 when T is not above ambient or either temperature is not finite.
 * Every producer of thermal_guard_input_t passes this in natural_cool_rate_c_per_min. */
#define THERMAL_GUARD_TAU_MIN_S 60.0f
#define THERMAL_GUARD_TAU_MAX_S 43200.0f
float thermal_guard_natural_cool_rate(float temp_c, float ambient_c, float tau_s);
float thermal_guard_natural_cool_rate_tail(float temp_c, float ambient_c, float tau_s);
/* coolend: guard 4's switch point -- true when the model term (0.25 x natural fall over the window) is under 0.5 C; see thermal_guard.c. period_s <= 0 -> the 600 s default. */
bool thermal_guard_g4_tail(float natural_cool_rate_c_per_min, float period_s);

/* Guard 3 CT path timing (see the comment block above guard3_ct_step in thermal_guard.c). */
#define GUARD3_CT_DECAY_S 10.0f
#define GUARD3_CT_WAIT_S ((3.0f * GUARD3_CT_DECAY_S) > 30.0f ? (3.0f * GUARD3_CT_DECAY_S) : 30.0f) /* fully-off time before CT is judged */
#define GUARD3_CT_STALE_RESET_S 10.0f /* L8: stale link longer than this resets the CT sustain counter */
#define GUARD3_CT_SUSTAIN_S 60.0f /* current must then stay above threshold this long */

void thermal_guard_reset(thermal_guard_state_t *state);
void thermal_guard_reset_keep_drift(thermal_guard_state_t *state); /* TCGAP rule F: as above, but guard 4's drift clock, the windows that excuse it and the frozen-reading window are kept (field list in thermal_guard.c) */

/* AUDIT_CONTROL_EXECUTOR MED-1: re-baselines the rolling windows after a pause. While paused the guard
 * is not ticked, so the kiln may have cooled; a window carried across would read that cooling as
 * "heating failed" / "wrong direction". This drops the guard 1/2 progress window, the guard 3 off-window
 * and rate baselines, the guard 4 excursion clock and the guard 7 frozen window, so each restarts from
 * the first post-resume sample at the current temperature. Same thresholds, nothing disabled: a latched
 * trip (is_tripped/reason/detail), the guard 4 settled latch and idle backstop, the guard 6 streak and
 * the guard 8 clock are all KEPT, and every guard evaluates from the first post-resume tick. */
void thermal_guard_restart_windows(thermal_guard_state_t *state);
#define THERMAL_GUARD_G4R_BELOW_C 25.0f /* PAUSELIM: a zone further than this under its highest reading since the resume is not recovering (also the executor's odd-one-out floor) */
void thermal_guard_pause_allowance(thermal_guard_state_t *state, float pre_pause_c); /* PAUSELIM: arm the post-pause allowance (the resume calls it after restart_windows) */

/* Explicit operator acknowledgement -- the only way out of a latched trip
 * (TODO.md 6A.3: "no auto-recovery when the condition clears"). Resets
 * every window too, so the zone starts the next run clean. */
void thermal_guard_clear(thermal_guard_state_t *state);
/* G1QUICK-M4: drop the below-rail probe and its tracker (every place that resets the guard 1 window state does this too). */
void thermal_guard_probe_clear(thermal_guard_state_t *state);
#ifndef ESP_PLATFORM
extern int g1_probe_starts; /* host sims only: probes started since the counter was last zeroed (never read by firmware) */
#endif

/* onezone1a: the guard 1 window's least-squares slope is at least -0.5 C/min (the same G-F gate guard 1's own current relief uses); false when the window is too short to define one. */
bool thermal_guard_g1_window_not_falling(const thermal_guard_state_t *state);

/* Evaluates one tick. Returns true if this call is the one that newly
 * tripped it (state->is_tripped was false, now true) -- the caller uses
 * this to log/assert the fault source exactly once, not every tick
 * afterward. Once tripped, further calls are no-ops that just re-report
 * is_tripped == true until thermal_guard_clear(). */
bool thermal_guard_tick(thermal_guard_state_t *state, const thermal_guard_cfg_t *cfg,
                        const thermal_guard_input_t *in);

/* g3gate: guard 3's CT path only (current flowing with the relay off), for a ride-through zone whose thermocouple is dead:
 * no temperature path runs, the relay still switches so the CT evidence stands. Same window, 30 s wait and 60 s sustain as the tick.
 * A zone enters ride-through by one of two paths: guard 6 SENSOR_INVALID trip (leaves is_tripped set: that latch, and only that reason, does not stop this tick),
 * or a fast-fall hold that outlasted its allowance (no trip, is_tripped clear). Either way this tick runs for the whole ride-through. */
bool thermal_guard_ct_tick(thermal_guard_state_t *state, const thermal_guard_input_t *in);

#ifdef __cplusplus
}
#endif

#endif // THERMAL_GUARD_H
