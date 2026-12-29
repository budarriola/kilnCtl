// autotune_engine -- on-target driver for pid_autotune.h's identification
// math. TODO.md section 6A.4.
//
// Three methods, sharing one state machine, one guard suite, one relay
// authority claim and one trace buffer:
//   - AUTOTUNE_METHOD_STEP: the open-loop step test (settle at duty 0, apply
//     a fixed duty, fit a FOPDT model). The default single-zone method.
//   - AUTOTUNE_METHOD_RELAY: relay-feedback (Astrom-Hagglund) -- bang-bang
//     the zone around an operator-supplied setpoint and recover (Ku, Tu)
//     from the resulting limit cycle. Opt-in, never a default, because it
//     deliberately oscillates the chamber at temperature: see the
//     AUTOTUNE_RELAY_* constants below and pid_autotune.h's warning.
//   - AUTOTUNE_METHOD_ALLZONES (2026-12): the all-zones M1 run (scope=all).
//     The profile executor drives the heat as a RAM-only firing (bootstrap
//     PI, climb, checkpoint, dwell at T_test, relay), the engine owns the
//     fits, the guards and the result. Sources: autotune_engine_allzones*.c,
//     autotune_boot_pi.c. Accept is atomic (autotune_engine_allzones_accept.c).
//     Design, measurements and as-built notes: docs/AUTOTUNE_ALL_ZONES.md;
//     control behaviour: firmware/KilnFW/docs/PID_CONTROL.md.
//
// Validation is the host simulation (test/sim_autotune_engine.c and the e3q
// sweep over the S4 presets); the 4 W bench fixture is gone, so no method has
// a real-kiln fit on record. Single-zone runs remain guarded by A0.
//
// NOT built:
//   - Gain-scheduling bands (multiple {Kp,Ki,Kd,K,tau,L} per zone).
//   - The Phase B cross-zone coupling matrix (dropped, owner decision 12,
//     2026-12-14; the old per-run coupling rows and /api/autotune/matrix
//     remain for single-zone STEP runs only).
//   - Persisting the trace to flash -- it lives in RAM only, for the
//     duration of one run plus its DONE/ABORTED result, and is lost on
//     reboot. CSV download while it's live is what's built.
//
// Owns the zone's relay(s) while running (single-zone), or hands them to the
// executor's autotune run (all-zones), through the same relay_authority
// chokepoint profile_executor.c uses, and refuses to start (or is refused
// by profile_executor_run()) while the other is active -- see .c for the
// mutual-exclusion check.
//
// Single-zone STEP only: every configured zone's temperature is sampled each
// period, and on a successful fit every OTHER zone's trace is fit against the
// SAME duty step to yield one row of the cross-zone coupling matrix, kept in
// RAM only (lost on reboot, not persisted).
#ifndef AUTOTUNE_ENGINE_H
#define AUTOTUNE_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "MAX31856.h"
#include "kiln_io.h"
#include "pid_autotune.h"
#include "safety_link.h"
#include "system_mode_gate.h"
#include "thermal_guard.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AUTOTUNE_ENGINE_IDLE = 0,
    AUTOTUNE_ENGINE_SETTLING,  /* step method: holding baseline_duty, waiting for the pre-step baseline to be trustworthy */
    AUTOTUNE_ENGINE_STEPPING,  /* step method: step applied, recording the trace */
    /* Relay method. The two phases are separated because only the second one
     * produces data: the approach is an ordinary heat-up under the same relay
     * law, and folding it into the recorded trace would put a long monotonic
     * ramp in front of the oscillation -- see the .c for why that breaks the
     * fit rather than merely padding it. */
    AUTOTUNE_ENGINE_RELAY_APPROACH, /* relay law running, driving to the setpoint, not yet recording */
    AUTOTUNE_ENGINE_RELAY_CYCLING,  /* limit-cycling around the setpoint, recording the trace */
    AUTOTUNE_ENGINE_DONE,      /* fit succeeded -- gains proposed, awaiting autotune_accept()/autotune_abort() */
    AUTOTUNE_ENGINE_ABORTED,   /* guard trip, time budget exceeded without a usable fit, or manual abort */
    AUTOTUNE_ENGINE_ALLZONES,  /* E3k: an all-zones (M1) run is in progress (the executor drives the heat; see autotune_engine_allzones.c) */
} autotune_engine_state_t;

/* Which identification method a run is using. STEP is 0 so a zeroed status
 * struct (and a caller that never asks) reads as the safe default. */
typedef enum {
    AUTOTUNE_METHOD_STEP = 0,
    AUTOTUNE_METHOD_RELAY,
    AUTOTUNE_METHOD_ALLZONES, /* E3f/E3k: the all-zones (M1) run */
} autotune_method_t;

/* E3f: what a run covers, and which phase an all-zones run is in (AUTOTUNE_AZ_NONE for a single-zone run). */
typedef enum {
    AUTOTUNE_SCOPE_ZONE = 0,
    AUTOTUNE_SCOPE_ALL,
} autotune_scope_t;

typedef enum {
    AUTOTUNE_AZ_NONE = 0,
    AUTOTUNE_AZ_BRINGUP,
    AUTOTUNE_AZ_CHECKPOINT,
    AUTOTUNE_AZ_DWELL,
    AUTOTUNE_AZ_RELAY,
} autotune_az_phase_t;

typedef struct {
    autotune_engine_state_t state;
    autotune_method_t method;
    /* E3f: all-zones run fields (zero for a single-zone run). tau_climb_s = K_cp / k'_cp (plan Q18, no size class);
     * est_remaining_s stays 0 until E3k fills it. */
    autotune_scope_t scope;
    autotune_az_phase_t az_phase;
    float    tau_climb_s;
    float    est_remaining_s;
    uint32_t az_flags;          /* E3k/E3l: AUTOTUNE_AZ_FLAG_* of an all-zones run */
    bool     az_restored;       /* the DONE result was reloaded from flash after a restart (it predates this boot) */
    uint32_t az_saved_at_s;     /* wall-clock seconds the result was saved at DONE (0 = clock unsynced / unknown) */
    uint32_t az_run_gen;        /* E6b: the run generation (autotune_engine_az_run_gen) the status belongs to */
    uint8_t  az_tuned_mask;     /* E6b: the zones THIS run tuned (bit z = zone z; the run's own set, not the live zones config) */
    uint16_t trace_period_s;    /* E3n: seconds per stored trace sample (10 for a single-zone run, 40 for an all-zones run: 16 h in 1440 samples) */
    /* E3l: the dwell's measured result (valid when AUTOTUNE_AZ_FLAG_DWELL_DONE is set; indexed by ZONE NUMBER (slot z = zone z, set only for
     * the tuned zones; every other slot is NaN = unmeasured). az_t_test_c is the T_test the climb ended on (the fired zone's last finite reading, or the nominal). */
    float    az_t_test_c;
    bool     az_t_defaulted;     /* atpage: az_t_stated_c is the default that was used (the field was blank) */
    bool     az_warmup_hold;     /* ATCANDLE-L5: the run is in the candle warm-up hold that may end early (settle rule on: not long_warmup, not ended yet): the time left is an upper bound. Display only. */
    bool     az_long_warmup;     /* ATCANDLE1: the run was started with the fixed 60 min warm-up hold (long_warmup=1); false = the hold ends when the zones settle */
    float    az_t_stated_c;      /* atpage: the T_test stated at the start (or the default that was used), C; NaN = none (idle, or a result restored from flash). Compare with az_t_test_c: the climb detector or the 16 h budget can lower the test */
    float    az_k_i[3];          /* K_i = (T_test - T_amb) / u_inf,i, C per delivered duty */
    float    az_w_i[3];          /* w_i = u_inf,i / mean(u_inf) */
    float    az_kprime_dwell[3]; /* k' at dwell entry (C/s per delivered duty, 0 = none) */
    float    az_l_meas_s[3];     /* E3z: the bring-up's first-response time (first relay-on to the first 1 C rise; a neighbour zone's heat can answer too; NaN = not seen) */
    uint32_t az_dwell_s;         /* dwell length in seconds (0 = none) */
    uint32_t az_dwell_max_left_s; /* ATDWELL-A: in the dwell, the latest end of the hold from now (the 4 h limit, or the 16 h cap if that comes first); 0 outside the dwell */
    uint32_t az_relay_need_s;     /* ATDWELL-A: in the dwell, the testing (relay) time the engine predicts, the flat expectation when no prediction is possible; 0 outside the dwell */
    uint8_t  zone_index;
    uint32_t elapsed_s;         /* time in the current phase */
    uint16_t sample_count;
    float    actual_c;
    bool     actual_valid;
    float    duty;
    char     abort_reason[96];  /* only meaningful when state == ABORTED */

    /* Relay method only: the run's parameters, echoed back so the UI never
     * has to remember what it asked for (and so a page loaded mid-run can
     * still say what is being done to the kiln), plus live progress. */
    float    relay_setpoint_c;
    float    relay_amplitude_duty;  /* d, half-amplitude in duty units */
    float    relay_hysteresis_c;    /* h, HALF-width of the switching band */
    uint16_t relay_cycles_seen;     /* complete cycles recorded so far */
    uint16_t relay_cycles_target;   /* how many are needed before a fit is attempted */
    /* C2 relay plant model, meaningful from DONE (and ABORTED for the note). relay_model_ok: a model was
     * derived; relay_model_needs_confirm: T0 was >= AUTOTUNE_RELAY_MODEL_MAX_START_C, so it is saved only
     * with save_warm_model; relay_model_note: why there is no model, or the warm-start reason. */
    bool     relay_model_ok;
    bool     relay_model_needs_confirm;
    float    relay_t0_c;            /* start temperature, NAN before the first valid reading */
    char     relay_model_note[72];

    /* Target-temperature step mode (autotune_engine_run_to_target()), STEP
     * method only. Meaningful in every state, not just DONE -- see
     * autotune_engine_get_status()'s own comment -- so a caller can show
     * which of the two phases is running and, once probe_k_rough is
     * nonzero, why a particular identification duty was chosen. */
    bool     target_mode;    /* true: this run was started via _run_to_target(), not _run() */
    bool     probe_phase;    /* true while PHASE 1 (the low-duty probe) is in progress */
    float    target_c;       /* the requested (or defaulted) target temperature */
    float    probe_k_rough;  /* K estimated from the probe fit; 0 until the probe completes */
    /* What the identification step's OWN fitted model says it actually
     * asymptotes to (baseline_c + k_gain_c_per_duty * step_duty), NOT
     * target_c -- 0 until finalize_fit() has run on a valid model. Can
     * legitimately differ from target_c: duty is computed from the PROBE's
     * baseline, but the identification step re-baselines after only a
     * short re-settle from a zone still cooling from the probe, biasing
     * toward overshoot. See autotune_engine.c's AUTOTUNE_TARGET_ACHIEVED_
     * WARN_C for the full reasoning; this field is what lets a caller show
     * the operator the real landing point instead of the requested one. */
    float    target_achieved_c;

    /* Zone gain write reservation: mirrors s_at.external_write_reserved/_zone so a caller
     * (or an operator reading dashboard JSON) can see a reservation exists
     * without a JTAG read of s_at. There is no timeout on the reservation --
     * it can only ever be left true by a bug (reserve() with no matching
     * release()) or a crash mid-window, and both are reboot-only: this
     * lives in s_at (RAM), not NVS, so any reboot clears it unconditionally. */
    bool     external_write_reserved;
    uint8_t  external_write_reserved_zone;

    /* Cold-junction ambient reference captured at the SETTLING->STEPPING
     * transition (autotune_engine.c ~line 2102), used by finalize_fit()'s
     * physical-plausibility check. Exposed here, next to model.baseline_c,
     * because the two have been conflated in past analysis despite being
     * different quantities: step_ambient_c is a cold-junction reading taken
     * once at step-start, baseline_c (fopdt_model_t) is the zone's own
     * settled temperature reading fed into the fit. Meaningful whenever a
     * step (not relay) run has reached STEPPING at least once; 0 before
     * that, same convention as target_achieved_c above. */
    float    step_ambient_c;

    /* Only meaningful when state == DONE.
     *
     * Exactly one of model.valid / relay.valid is ever true, and which one
     * depends on `method`: a step test yields a FOPDT model, a relay test
     * yields a single frequency-response point (model.valid stays false; C2's Accept-time
     * plant model is the separate relay_model_* fields above). See
     * autotune_engine_accept() for why that difference reaches all the way
     * out to what gets written to NVS. */
    fopdt_model_t    model;            /* step method only */
    relay_model_t    relay;            /* relay method only */
    autotune_gains_t proposed_gains;   /* .rule says which rule produced these */
    float            predicted_max_ramp_c_per_hr; /* step method only -- needs tau, which a relay test never measures.
                                                    * Evaluated at t_now_c = end-of-step temperature (the hottest
                                                    * point this run actually reached), so it is the SMALLEST
                                                    * climb rate available from that point on, not a
                                                    * temperature-independent ceiling. Kept for UI/status display
                                                    * only -- see predicted_max_ramp_ambient_c_per_hr below for the
                                                    * value that is actually safe to adopt as a hard ceiling. */
    float            predicted_max_ramp_ambient_c_per_hr; /* step method only. Same estimator
                                                    * (pid_autotune_estimate_max_ramp_c_per_hr()) evaluated at
                                                    * t_now_c == t_ambient_c, i.e. the (T_now - T_ambient) term
                                                    * drops out and this reduces to K*u_max/tau*3600 -- the rate
                                                    * the plant can sustain from a cold start, which is what a
                                                    * caller checking "can this profile ever start" (profile_
                                                    * executor_run.c, profile_feasibility.c, profiles_edit_http.c)
                                                    * actually needs. This is the field autotune_engine_accept()
                                                    * (with opts->adopt_ceiling true) adopts into
                                                    * zones_config_set_max_ramp(), never the end-of-step field
                                                    * above. */
} autotune_engine_status_t;

#define AUTOTUNE_ENGINE_TICK_MS 1000u        /* same 1Hz as profile_executor */
/* Trace resolution. Raised 5s -> 10s on 2026-08-12 as half of the DRAM fix
 * described below: a kiln's time constant is on the order of 10,000 s, so
 * 10 s sampling loses nothing a FOPDT fit can see, and it halves the trace. */
#define AUTOTUNE_ENGINE_SAMPLE_PERIOD_S 10u
#define AUTOTUNE_ENGINE_SETTLE_S 180u         /* baseline hold before stepping */
#define AUTOTUNE_AZ_START_TEXT_MAX 640u /* the all-zones start's text slot (the HTTP handler's heap block): stored-model warning + run-time sentence + first-heat note, joined; ATEST pins the worst case against it */
#define AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S (4u * 3600u) /* TODO.md 6A.4's 4h budget */
#define AUTOTUNE_ENGINE_MAX_SAMPLES 1440u     /* 4h at 10s/sample */

/* ---------------------------------------------------------------------------
 * Relay-feedback defaults. Every one of these is picked for a KILN -- a plant
 * whose limit-cycle period is ten minutes or more, not the seconds a hotend
 * takes -- and each is justified where it stands. None has been checked
 * against a real firing; they are reasoned starting points, not measurements.
 * ------------------------------------------------------------------------- */

/* The relay swings duty between CENTER - d and CENTER + d. Centring on 0.5 is
 * not arbitrary: the describing function Ku = 4d/(pi*sqrt(a^2-h^2)) assumes a
 * *symmetric* square wave, so both branches must land inside [0, 1] without
 * being clamped -- a clamped branch silently makes the real d smaller than the
 * d handed to the fit, which is the same factor-of-two class of error
 * pid_autotune.h warns about. 0.5 is the only centre that allows the largest
 * possible d, and it needs no prior knowledge of the duty required to hold the
 * setpoint, which is precisely the thing we have not identified yet. */
#define AUTOTUNE_RELAY_CENTER_DUTY 0.5f

/* d = 0.35 -> the relay alternates between duty 0.15 and 0.85.
 *
 * A limit cycle exists only if the duty that would hold the setpoint lies
 * strictly *between* the two branches; otherwise the low branch still heats
 * (temperature never comes back down) or the high branch never catches up.
 * 0.35 therefore covers any zone whose hold-duty is between 15% and 85%,
 * which is a wide net for a kiln below its ceiling. Going further (d -> 0.5,
 * i.e. full-off/full-on, what Marlin does) buys nothing but a larger
 * oscillation amplitude: more overshoot, more thermal abuse of the ware and
 * the elements, and more headroom eaten under the guard-5 ceiling. Going much
 * smaller shrinks the amplitude `a` toward the hysteresis band h, and
 * pid_autotune_fit_relay() correctly refuses a <= h. */
#define AUTOTUNE_RELAY_DEFAULT_D 0.35f
#define AUTOTUNE_RELAY_MAX_D 0.5f       /* above this a branch would clamp -- see CENTER_DUTY */

/* h = 2.0 degC HALF-width, i.e. a 4 degC switching band.
 *
 * Two floors set this from below: type-K noise through the MAX31856 is a few
 * tenths of a degree, and the trace is stored quantised to 0.1 degC, so a band
 * much tighter than a degree would have the relay switching on noise instead
 * of on the plant. From above, h subtracts under a square root against the
 * oscillation amplitude, so a large h both demands a large (more abusive)
 * oscillation and makes Ku ill-conditioned. 2.0 sits above the noise while
 * staying small compared with the overshoot a kiln's dead time produces
 * anyway -- on a plant with this much lag, `a` is set mostly by the dead time,
 * not by h. */
#define AUTOTUNE_RELAY_DEFAULT_H_C 2.0f
#define AUTOTUNE_RELAY_MIN_H_C 0.5f     /* below this the relay would chatter on sensor noise */
#define AUTOTUNE_RELAY_MAX_H_C 20.0f    /* above this the test is abusing the kiln, not measuring it */

/* Cycles recorded before a fit is attempted.
 *
 * pid_autotune_fit_relay() fits the trailing AUTOTUNE_RELAY_FIT_CYCLES (3) and
 * requires at least AUTOTUNE_RELAY_MIN_CYCLES (3), discarding nothing on its
 * own -- but the first cycles after the relay starts are the transient
 * *converging toward* the limit cycle, biased by wherever the plant happened
 * to be. 5 = 3 fitted + 2 thrown away as transient. Each extra cycle costs
 * ten-plus minutes of a kiln oscillating at temperature, so this is a
 * deliberate floor rather than "collect as much as the budget allows". */
#define AUTOTUNE_RELAY_TARGET_CYCLES 5u
/* C2 (owner 2026-12-13): a relay Accept saves the derived plant model by default only when the kiln's start
 * temperature T0 (first approach tick) is below this fixed value; a warmer start needs the explicit
 * save_warm_model override, and then K is referenced to the cold-junction ambient instead of T0. */
#define AUTOTUNE_RELAY_MODEL_MAX_START_C 40.0f

/* Guard 5 trips on an absolute ceiling, and a relay test is *designed* to
 * overshoot its band -- by however much the dead time allows, which is exactly
 * the quantity being measured and therefore unknown before the test. Refusing
 * a setpoint within 50 degC of the zone's max_temp_c keeps the test from being
 * built to trip its own guard. The same margin is required above min_temp_c:
 * an oscillation that undershoots into the floor limit aborts just as hard. */
#define AUTOTUNE_RELAY_SETPOINT_HEADROOM_C 50.0f

/* Two separate budgets, because the two phases fail differently. If the zone
 * cannot reach the setpoint within the approach budget, the setpoint is out of
 * reach (or an element has failed) and continuing just holds a kiln at high
 * duty. If it reached the setpoint but has not produced
 * AUTOTUNE_RELAY_TARGET_CYCLES cycles within the cycling budget, the period is
 * longer than this test can afford. 4h each mirrors the step test's own
 * TODO.md 6A.4 budget; the worst case is therefore ~8h of unattended-if-you-
 * let-it heat, which is why the UI says to attend the run. */
#define AUTOTUNE_RELAY_APPROACH_MAX_S (4u * 3600u)
#define AUTOTUNE_RELAY_CYCLE_MAX_S (4u * 3600u)
/* Plan 1.3: past two closed cycles the cycling timeout is k x the measured period, k = 2 x the target cycle count. */
#define AUTOTUNE_RELAY_TIMEOUT_TU_FACTOR (2u * AUTOTUNE_RELAY_TARGET_CYCLES)

/* Packed per-sample trace storage, one row per channel. The unpacked
 * {float t_s; float measurement_c} form (autotune_sample_t, still what
 * autotune_engine_get_trace() hands back) cost 8 bytes a sample, i.e.
 * 3 x 2880 x 8 = 69 KB of .bss for a board with ~196 KB of DRAM total. That,
 * plus the executor's history buffer, is why the board was found on
 * 2026-08-12 booting with 7 KB of free heap, failing to create tasks and
 * unable to serve HTTP. Packing to 4 bytes and halving the sample rate takes
 * this to ~17 KB.
 *
 *   t        implicit: sample i is at i * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S
 *   temp     0.1 degC in an i16, AUTOTUNE_TRACE_TEMP_INVALID (INT16_MIN)
 *            for "no valid reading at this sample" */
#define AUTOTUNE_TRACE_TEMP_INVALID INT16_MIN
typedef int16_t autotune_trace_sample_t;

/* Non-fatal bring-up, same convention as every other driver's *_start(). */
esp_err_t autotune_engine_start(kiln_io_t *io_or_null, MAX31856BusClass *thermo_bus_or_null,
                                SafetyLinkClass *safety_or_null);

/* Starts a step test on zone_index at the given step_duty (applied on top of
 * a 0.0 baseline -- TODO.md 6A.4's "from steady state, apply a fixed duty
 * step"; baseline_duty other than 0 is not exposed in this pass, matching
 * "one monotonic climb" being the interesting case for a kiln that starts
 * cold). Refuses (false, err_msg filled) if: zone_index has no relay mask
 * configured, step_duty is out of (0, 1], profile_executor has a run active
 * (RUNNING/PAUSED, any zone -- TODO.md 6A.4: "cannot run while a profile
 * runs"), or this engine is already SETTLING/STEPPING.
 *
 * rule selects the tuning rule finalize_fit() applies to the fitted FOPDT
 * model once the step completes: AUTOTUNE_RULE_SIMC (the default -- pass it
 * explicitly, there is no "0 means default" magic here) or
 * AUTOTUNE_RULE_COHEN_COON, opt-in only, see PID_EXPANSION_PLAN.md Phase 1 /
 * pid_autotune.h's header comment on why it must never become the default on
 * a kiln. AUTOTUNE_RULE_ZIEGLER_NICHOLS and AUTOTUNE_RULE_TYREUS_LUYBEN are
 * relay-only (they need Ku/Tu, not a FOPDT model) and are refused here with
 * err_msg filled, the mirror image of autotune_engine_run_relay() refusing
 * AUTOTUNE_RULE_SIMC. */
bool autotune_engine_run(uint8_t zone_index, float step_duty, autotune_rule_t rule, char *err_msg, size_t err_cap);

/* Starts a TARGET-TEMPERATURE step test on zone_index: instead of the
 * operator guessing a duty and discovering where the response asymptotes
 * (autotune_engine_run() above), this picks the duty itself so the response
 * asymptotes at (approximately) target_c.
 *
 * Two phases, both visible through autotune_engine_get_status()'s
 * target_mode/probe_phase/probe_k_rough fields:
 *   PHASE 1 (probe): a short, conservative-duty step (AUTOTUNE_ENGINE_
 *     PROBE_DUTY for AUTOTUNE_ENGINE_PROBE_DURATION_S -- see their comments
 *     in the .c for the tradeoff) to get a rough gain estimate, fit with the
 *     SAME pid_autotune_fit_fopdt() finalize_fit() uses -- no second
 *     estimator.
 *   PHASE 2 (identify): duty = (target_c - baseline_c) / K_rough, clamped to
 *     (0, 1]; refused, not silently clamped, if that ratio exceeds 1.0 (the
 *     zone cannot reach target_c at full duty) -- the abort names the
 *     target and the highest temperature the rough fit says the zone CAN
 *     reach. The real identification step then runs exactly as
 *     autotune_engine_run() would, through the same finalize_fit() guards
 *     (ceiling headroom, physical plausibility, minimum excursion).
 *
 * target_c <= 0 means "use the default": AUTOTUNE_ENGINE_TARGET_DEFAULT_
 * FRACTION (75%) of the zone's configured max_temp_c. ZERO-SEMANTICS TRAP:
 * max_temp_c == 0 means that zone's ceiling guard is DISABLED, not "the
 * ceiling is 0C" -- in that case there is no usable maximum to take 75% of,
 * and this refuses (err_msg filled) rather than computing 0.75 * 0 or
 * inventing a fallback ceiling of its own. An explicit target_c is still
 * accepted with no ceiling configured (nothing to validate it against).
 *
 * Whether given explicitly or defaulted, target_c is validated against the
 * zone's max_temp_c ceiling (when configured) WITH MARGIN
 * (AUTOTUNE_ENGINE_TARGET_CEILING_MARGIN_C) and refused up front if too
 * close -- BEFORE begin_run_locked() is even called, i.e. before any
 * heating starts, same as every other refusal in this function. This is in
 * addition to, not instead of, finalize_fit()'s own ceiling-headroom check
 * on the identification step's ACTUAL fitted rise once PHASE 2 completes.
 *
 * rule is restricted exactly as autotune_engine_run()'s is (SIMC or
 * Cohen-Coon -- see that function's doc comment); the same relay-only
 * refusal applies. Every other refusal condition (no relay mask, a profile
 * active on the zone, a test already running, heat blocked, OTA/current-
 * sweep interlocks) is identical too, since both funnel through the same
 * begin_run_locked(). */
bool autotune_engine_run_to_target(uint8_t zone_index, float target_c, autotune_rule_t rule, char *err_msg,
                                   size_t err_cap);

/* Starts a relay-feedback (Astrom-Hagglund) test on zone_index, oscillating
 * the zone around setpoint_c.
 *
 * setpoint_c is NOT optional and has no default. TODO.md 6A.4's whole
 * argument for the method is that it identifies the plant *at the temperature
 * it will actually run at*; a relay test at an arbitrary temperature measures
 * a kiln nobody fires. It is validated against the zone's own guard limits
 * (AUTOTUNE_RELAY_SETPOINT_HEADROOM_C either side) and refused if the guards
 * would trip on it, rather than started and allowed to abort later.
 *
 * relay_d and hysteresis_c accept <= 0 meaning "use the documented default"
 * (AUTOTUNE_RELAY_DEFAULT_D / AUTOTUNE_RELAY_DEFAULT_H_C); otherwise they are
 * range-checked against the MIN/MAX constants above. Both follow
 * pid_autotune.h's HALF-amplitude convention -- d is half the duty swing, h is
 * half the switching band's width.
 *
 * rule must be one of the two rules defined in terms of (Ku, Tu):
 * AUTOTUNE_RULE_TYREUS_LUYBEN (recommended, roughly half ZN's gain) or
 * AUTOTUNE_RULE_ZIEGLER_NICHOLS. AUTOTUNE_RULE_SIMC is refused here -- it is a
 * model-based rule and a relay test produces no model, so accepting it would
 * silently propose kp=ki=kd=0 (see pid_autotune_tune_from_relay()).
 *
 * Refuses under the same conditions autotune_engine_run() does (no relay mask,
 * a profile active on the zone, a test already running), plus the parameter
 * and setpoint checks above. */
bool autotune_engine_run_relay(uint8_t zone_index, float setpoint_c, float relay_d, float hysteresis_c,
                               autotune_rule_t rule, char *err_msg, size_t err_cap);

/* Abortable at any time (TODO.md 6A.4). Drops the relay, keeps the partial
 * trace's sample_count/state for diagnosis, does not write any tuning. A
 * no-op from IDLE/DONE/ABORTED. */
void autotune_engine_abort(const char *reason);
/* The operator Stop/Abort: as autotune_engine_abort(), but an all-zones run past its dwell keeps the flagged Quick result (every other abort is a refusal). */
void autotune_engine_abort_operator(const char *reason);
/* Bounded-wait variant for the guard-9 watchdog (SL3-R2 A2); false = lock busy, retry next tick. */
bool autotune_engine_abort_bounded(const char *reason, uint32_t timeout_ms);

/* Options for autotune_engine_accept() below. A zeroed struct (or opts ==
 * NULL) means the original default behavior: refuse an unsettled fit,
 * never touch the ramp ceiling. */
typedef struct {
    bool ack_unsettled;  /* see autotune_engine_accept()'s doc comment on the three fit-confidence signals */
    bool adopt_ceiling;  /* see autotune_engine_accept()'s doc comment on ceiling adoption */
    /* RELAY only (owner 2026-12-13): the kiln started at or above AUTOTUNE_RELAY_MODEL_MAX_START_C, so by
     * default Accept writes gains only; true saves the relay-derived model too (K referenced to the
     * cold-junction ambient). HTTP only -- the UART accept has no override. */
    bool save_warm_model;
} autotune_accept_opts_t;

/* Outcome of the ceiling-adoption attempt inside autotune_engine_accept()
 * below, reported back to the caller instead of only to the log (review
 * finding: an HTTP/UART caller had no way to tell "adopted" from "silently
 * skipped" from "silently clamped"). Never a clamp: an out-of-range request
 * is REJECTED_OUT_OF_RANGE, not adopted at a clamped value. */
typedef enum {
    AUTOTUNE_CEILING_ADOPTED = 0,
    AUTOTUNE_CEILING_SKIPPED_NOT_REQUESTED,   /* adopt_ceiling was false */
    AUTOTUNE_CEILING_SKIPPED_RELAY_METHOD,    /* relay test has no FOPDT model to derive a ceiling from */
    AUTOTUNE_CEILING_SKIPPED_MODEL_NOT_PERSISTED, /* zones_config_set_model() failed for this run */
    AUTOTUNE_CEILING_SKIPPED_ZERO,            /* predicted_max_ramp_ambient_c_per_hr <= 0 -- nothing to adopt */
    AUTOTUNE_CEILING_SKIPPED_WOULD_TIGHTEN,   /* stored ceiling is nonzero and looser than the new estimate --
                                                * adoption never auto-tightens */
    AUTOTUNE_CEILING_REJECTED_OUT_OF_RANGE,   /* new estimate > ZONE_MAX_RAMP_C_PER_HR_MAX -- refused, not clamped */
    AUTOTUNE_CEILING_SKIPPED_READ_FAILED,     /* zones_config_get_max_ramp() failed -- never adopt over a value
                                                * we could not read, even though that reads the same as "no old
                                                * value" would */
    AUTOTUNE_CEILING_FAILED_TO_PERSIST,       /* zones_config_set_max_ramp() itself failed -- but that function
                                                * writes RAM and bumps s_config_generation BEFORE it calls
                                                * nvs_save(), so the new ceiling IS live in RAM for this boot;
                                                * it just was not persisted and will revert on reboot */
    AUTOTUNE_CEILING_REFUSED_NOT_WRITTEN,     /* zones_config_set_max_ramp() refused (e.g. a run holds the heat
                                                * claim) and the ceiling read back unchanged -- NOTHING was
                                                * written, not even RAM; new_ceiling_c_per_hr reports the old
                                                * value */
} autotune_ceiling_adoption_t;

/* Result of autotune_engine_accept() below: what happened to the
 * ceiling-adoption attempt (see autotune_ceiling_adoption_t above) and the
 * old/new ceiling values involved, so an HTTP or UART caller can show the
 * operator the actual outcome instead of inferring it from a log line.
 * Meaningful only when opts->adopt_ceiling was true; otherwise adoption
 * reads AUTOTUNE_CEILING_SKIPPED_NOT_REQUESTED and both ceilings are 0. */
typedef struct {
    autotune_ceiling_adoption_t adoption;
    float old_ceiling_c_per_hr;
    float new_ceiling_c_per_hr;
    /* Owner decision 2026-10-08: accept writes zone PID gains/max_ramp, so
     * it is refused while a firing or autotune run is active (system mode
     * gate, SYS_ACTION_WRITE_ZONES_CONFIG). When that is why it returned
     * false, refused_by_mode_gate is true and mode_reason holds the gate's
     * text; HTTP maps it to 409. Nothing is written in that case. */
    bool refused_by_mode_gate;
    char mode_reason[SYSTEM_MODE_GATE_REASON_MAX];
} autotune_accept_result_t;

/* Writes proposed_gains into this zone's stored PID config via
 * zones_config_set_pid() (TODO.md 6A.4: "results are proposed, never
 * auto-applied... only then does it get written through zones_http's
 * config"). Only valid from DONE; returns false otherwise. Resets the
 * engine to IDLE on success.
 *
 * opts may be NULL, meaning {ack_unsettled=false, adopt_ceiling=false} --
 * the original, most conservative behavior. out may be NULL when the caller
 * does not need the ceiling-adoption outcome.
 *
 * opts->ack_unsettled: for a STEP-method result, acceptance is refused
 * unless this is true whenever ANY of THREE independent trustworthiness
 * signals reads false -- model.settled (the STEPPING-phase relative-slope
 * detector never genuinely fired; ended via the max-duration backstop
 * instead), model.extrapolation_converged (the asymptote-correction loop
 * hit its iteration cap or safety ceiling without converging), or
 * model.tau_consistent_with_gain (tau_s/dead_time_s could not be re-fitted
 * to match the corrected k_gain_c_per_duty) -- so an operator (or automated
 * caller) must make a deliberate, distinct choice to persist a
 * lower-confidence fit rather than it happening silently by default. ONE
 * acknowledgement covers all three; a refused call's ESP_LOGW names exactly
 * which one(s) tripped, and all three are surfaced distinctly (not
 * collapsed into one bit) through autotune_engine_get_status()/the
 * dashboard JSON/the wire status so a caller can show the operator WHY
 * before they tick the box. Has no effect on a RELAY-method result
 * (relay_model_t has none of these three concepts) or on a STEP result
 * where all three already read true/settled.
 *
 * A step-test acceptance also writes the fitted FOPDT model. A relay-test
 * acceptance writes gains ONLY, and deliberately leaves any stored model
 * alone -- see the .c for the reasoning, which is the difference between
 * "this run measured no model" and "this run measured that there is no
 * model".
 *
 * opts->adopt_ceiling additionally lets the caller adopt the run's
 * predicted_max_ramp_ambient_c_per_hr (TODO.md 6A.4: "the ceiling is shown
 * but not wired into max_ramp_c_per_hr") into the zone's stored ramp
 * ceiling (zones_config_set_max_ramp()) in the same accept action, rather
 * than requiring a separate manual edit on /settings/zones. Adopts
 * predicted_max_ramp_ambient_c_per_hr, never the end-of-step
 * predicted_max_ramp_c_per_hr -- see that field's own comment in
 * autotune_engine_status_t for why the end-of-step value is unsafe to use
 * as a hard block.
 *
 * Adoption is skipped (out->adoption names which condition, never a silent
 * no-op) when:
 *   - the method is RELAY (a relay test measures no FOPDT model, so there
 *     is no predicted ceiling to adopt),
 *   - the STEP result's predicted_max_ramp_ambient_c_per_hr is <= 0 (never
 *     computed, e.g. pid_autotune_estimate_max_ramp_c_per_hr() had no
 *     ambient headroom to extrapolate from),
 *   - zones_config_set_model() itself was rejected/failed for this run (the
 *     same model that produced the estimate did not persist, so adopting a
 *     ceiling derived from it would outlive the model it depends on),
 *   - zones_config_get_max_ramp() (the fresh read of the currently stored
 *     ceiling) fails -- never adopt over a value that could not be read,
 *     even though a failed read and "nothing configured yet" would
 *     otherwise look identical, or
 *   - the currently stored ceiling is nonzero and looser than the new
 *     estimate -- adoption never auto-tightens an existing,
 *     deliberately-set ceiling.
 * An out-of-range estimate (> ZONE_MAX_RAMP_C_PER_HR_MAX) is REJECTED, never
 * clamped. A persist failure on the ceiling write itself is reported as
 * AUTOTUNE_CEILING_FAILED_TO_PERSIST (value live in RAM), a refusal that
 * wrote nothing as AUTOTUNE_CEILING_REFUSED_NOT_WRITTEN.
 *
 * In every case the gains (and model, if any) are still accepted/persisted
 * regardless of adopt_ceiling's outcome -- adopt_ceiling only ever adds a
 * write, never blocks the ones this function already made. */
bool autotune_engine_accept(const autotune_accept_opts_t *opts, autotune_accept_result_t *out);

void autotune_engine_get_status(autotune_engine_status_t *out);

/* ATWIN L2: the reason the last all-zones run ended ABORTED on its own (not the operator's Stop), for the LCD notice; false = none. Lock-free. */
bool autotune_engine_allzones_ended_reason_unlocked(char *out, size_t cap);

/* Paged access to the raw trace, oldest-first, for a caller that wants to
 * stream a CSV export (TODO.md 6A.4's "persist the full autotune trace...
 * downloadable as CSV") without allocating an AUTOTUNE_ENGINE_MAX_SAMPLES-
 * sized buffer of its own -- see profile_executor_get_history()'s doc
 * comment for the same reasoning (and the OOM it was written to avoid).
 * Returns the number of samples actually written to out. */
size_t autotune_engine_get_trace(autotune_sample_t *out, size_t start_index, size_t max_entries);

/* E3n: the all-zones columns of the same trace (sample i matches get_trace's sample i; its t_s = i x status.trace_period_s). One row
 * per sample: the zone-under-test column of get_trace is the lowest tuned zone; duty[z] is the mean DELIVERED duty of zone z over the
 * sample (the raw relay-on fraction of its ticks, not the 60 s trailing boxcar the fit uses) in 1/255 (0 for an untuned zone), seg the marker byte (AUTOTUNE_AZ_TRACE_SEG_* below). Returns the count written. */
typedef struct {
    uint8_t duty[3];
    uint8_t seg;
    int16_t reading_dc[3]; /* E6: zone z's mean reading in 0.1 C (AUTOTUNE_TRACE_TEMP_INVALID = none: also when an invalid-reading tick fell inside the sample) */
    uint8_t q;             /* E6b: AUTOTUNE_AZ_TRACE_Q_* */
} autotune_az_trace_row_t;
#define AUTOTUNE_AZ_TRACE_Q_EVENT_ONLY 0x01u /* a marker flushed with no sample behind it: its duty is unknown, NOT heater-off */
/* bits 1..3 of q: zone z (0..2) had an invalid-reading tick inside this sample */
uint32_t autotune_engine_az_run_gen(void); /* E6b: bumped by every accepted all-zones or single-zone start; a trace download that sees it change must stop */
#define AUTOTUNE_AZ_TRACE_SEG_PHASE(s)   ((s) & 0x07u)        /* the engine's phase: 0 ramp, 1 checkpoint hold, 2 climb, 3 settle, 4 dwell, 5 relay */
#define AUTOTUNE_AZ_TRACE_SEG_INDEX(s)   (((s) >> 3) & 0x07u) /* the executor's segment index (7 = 7 or more) */
#define AUTOTUNE_AZ_TRACE_SEG_CHANGE     0x40u                /* a phase or segment change fell inside this sample (the first sample too) */
#define AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW   0x80u               /* the climb detector's hold-now was accepted inside this sample */
size_t autotune_engine_get_az_trace(autotune_az_trace_row_t *out, size_t start_index, size_t max_entries);

/* One coupling matrix cell: zone i's step response as seen at zone j
 * (i == j is the direct/diagonal gain, identical to the model in
 * autotune_engine_status_t for the run that produced it). valid=false means
 * this cell has never been filled (no completed run on row i yet) or that
 * run's fit for this j didn't converge (e.g. j's sensor was invalid/absent
 * for that run, or the response was too small to fit against the noise
 * floor -- a genuinely decoupled pair looks the same as an unmeasured one
 * from this struct alone; check row i's own model.valid to tell "zone i has
 * never been tested" apart from "zone i was tested but j didn't respond"). */
typedef struct {
    fopdt_model_t model;
    bool valid;
} autotune_coupling_cell_t;

/* Row i, column j -- filled by row when zone i's autotune run finishes with
 * a valid fit. MAX31856_CHANNEL_COUNT x MAX31856_CHANNEL_COUNT, dense
 * (rows/columns for unconfigured zones are simply never written, valid
 * stays false). TODO.md 6A.5(c)'s RGA and (e)'s decoupler both consume this
 * directly once built. */
typedef struct {
    autotune_coupling_cell_t cell[MAX31856_CHANNEL_COUNT][MAX31856_CHANNEL_COUNT];
} autotune_coupling_matrix_t;

/* Copies the whole matrix out under lock. Cheap (<= 9 cells at
 * THERMO_CHANNEL_COUNT=3), no pagination needed unlike the sample traces. */
void autotune_engine_get_coupling_matrix(autotune_coupling_matrix_t *out);

/* TODO.md 6A.5(c): the Relative Gain Array of the coupling matrix -- "are
 * independent per-zone PID loops legitimate on this kiln?", as a number.
 *
 * Pure adapter: flattens `m`'s cells into the row-major arrays
 * pid_autotune_rga() takes and hands back its verdict unmodified. It takes
 * a caller-owned *copy* of the matrix rather than reading the engine's own
 * (and so takes no lock) because callers invariably already have one --
 * dashboard_http's handler serves both in the same response, and computing
 * the RGA from a second, later snapshot could describe a matrix the
 * operator was never shown.
 *
 * The result is only ever as real as its input, and no input cell has ever
 * been filled on hardware: every on-target autotune run to date aborts on
 * guard 6 (sensor invalid) because the bench unit has no thermocouples
 * attached, so this has never run on measured data. The math itself is
 * host-tested (App/test/test_sim_kiln.c). */
void autotune_engine_compute_rga(const autotune_coupling_matrix_t *m, autotune_rga_t *out);

/* True while a test is running -- any of SETTLING/STEPPING (step method) or
 * RELAY_APPROACH/RELAY_CYCLING (relay method). Both methods hold the zone's
 * relay authority for exactly as long as this is true. */
bool autotune_engine_is_active(void);
/* COOLING: the same answer without the lock (one aligned word read, no RTOS call), for the once-a-second cooling observer in the executor task, which
 * must never wait on s_at.lock. At most one refresh stale; nothing may ACT on it (use autotune_engine_is_active()). */
bool autotune_engine_is_active_unlocked(void);

/* The same est_remaining_s autotune_engine_get_status() reports (one source), without the big status copy.
 * While an all-zones run is in progress: the estimate, 0 when it has none yet (a finite, never negative number).
 * -1 when no all-zones run is in progress (idle, done, aborted, single-zone run). */
float autotune_engine_get_est_remaining_s(void);

/* ATDWELL-A (public monitoring): the two figures of the all-zones hold's sentence besides est_remaining_s, for the public part of GET /api/profile_exec (profile 255):
 * max_left_s = seconds to the hold's latest end, relay_need_s = the testing time the engine predicts. Both 0 outside the hold and when no all-zones run is in progress. */
void autotune_engine_get_hold_times_s(uint32_t *max_left_s, uint32_t *relay_need_s);
/* ATCANDLE-L5: true while an all-zones autotune is in the candle warm-up hold that the settle rule may end early. Lock-free display read, like the hold times above. */
bool autotune_engine_get_warmup_hold(void);

/* COOLING M3 (public monitoring): the all-zones run's test temperature in C: where the climb ended once it did (az_t_test_c), else the stated one
 * (az_t_stated_c, the default when the field was blank). NAN outside an all-zones run or when none is known. Unlocked display read like
 * autotune_engine_get_hold_times_s(). */
float autotune_engine_get_test_c(void);

/* True if an autotune run is currently SETTLING/STEPPING on zone_index
 * specifically -- profile_executor_run() checks this per zone (TODO.md
 * 6A.5 made per-zone the meaningful granularity; before concurrent
 * multi-zone execution existed, "any zone" and "this zone" were the same
 * question). */
bool autotune_engine_is_active_on_zone(uint8_t zone_index);

/* E3f: the all-zones tuned set. A zone is tuned when it is a heater with a relay, runs PID or PID_FUZZY and has exactly
 * one thermocouple (J7 counts as one). Every other zone gets an exclusion reason. is_active_on_zone() is true for every
 * tuned zone while an all-zones run is active. */
typedef enum {
    AUTOTUNE_AZ_EXCL_NONE = 0,    /* tuned */
    AUTOTUNE_AZ_EXCL_ON_OFF,      /* on/off device, not a heater */
    AUTOTUNE_AZ_EXCL_MONITOR_ONLY, /* heater zone whose relay became an aux output */
    AUTOTUNE_AZ_EXCL_MODE_OFF,
    AUTOTUNE_AZ_EXCL_BANGBANG,
    AUTOTUNE_AZ_EXCL_NO_RELAY,
    AUTOTUNE_AZ_EXCL_TC_COUNT,    /* thermocouple count is not exactly one */
} autotune_az_excl_t;

typedef struct {
    uint8_t tuned_mask;                          /* bit z set: zone z is tuned */
    uint8_t zone_count;                          /* configured zones inspected */
    uint8_t reason[MAX31856_CHANNEL_COUNT];      /* autotune_az_excl_t per zone */
} autotune_az_set_t;

void autotune_az_tuned_set(autotune_az_set_t *out);
/* E6b: the wiring signature of zone z: relay mask, thermocouple mask, control mode, on/off and monitor-only meaning (the inputs of the tuned-set decision),
 * packed so a rewire changes it and an unrelated zones save (name, PID, model, limits) does not. Recorded at the run's claim, compared at Accept. */
uint32_t autotune_az_zone_sig(uint8_t z);
const char *autotune_az_excl_str(uint8_t reason);

/* E3k: start an all-zones (M1) run at t_test_c (0: the default, max(0.70 x max, min(0.85 x max, 800 C)) of the lowest tuned zone max_temp_c, autotune_az_default_t_test_c). Every
 * refusal is decided before any heat, in the user's unit, and names the zone. Past the refusals the run claims the
 * engine (state ALLZONES), builds the bring-up schedule and starts it through the executor
 * (profile_executor_run_autotune), outside the engine lock. The run is then driven from the engine task (1 Hz). */
bool autotune_engine_run_all(float t_test_c, char *err_msg, size_t err_cap);
/* ATCANDLE1: the same with the warm-up choice. long_warmup false (what autotune_engine_run_all does): the 120 C hold ends when every tuned zone is settled (at most 60 min);
 * true: the fixed 60 min hold. */
bool autotune_engine_run_all_opt(float t_test_c, bool long_warmup, char *err_msg, size_t err_cap);
/* atpage: for the start form. *default_c = the value a blank T_test field uses on this kiln, *limit_c = the highest T_test a stated value may have
 * (lowest tuned max_temp_c - AUTOTUNE_AZ_T_TEST_KILN_MARGIN_C), both C. False (outputs untouched) when no zone can be tuned. Reads the zones config only. */
bool autotune_az_t_test_bounds(float *default_c, float *limit_c);

/* E3k: az_flags bits (status). CP_STOP: the checkpoint measured no headroom (or the run estimate was over the cap) and
 * the run stopped there with a flagged checkpoint result. CP_UNCONVERGED: the checkpoint hold hit its 60 min cap with
 * u_inf not stable within 2 %: flagged, never a stop (owner 2026-12-14). CP_NO_CURVE: no hold-duty curve for some zone,
 * the ramp-2 curve cap is not applied. CLIMB_DONE: the climb reached the nominal T_test (E3l continues from there). */
#define AUTOTUNE_AZ_FLAG_CP_STOP        0x01u
#define AUTOTUNE_AZ_FLAG_CP_UNCONVERGED 0x02u
#define AUTOTUNE_AZ_FLAG_CP_NO_CURVE    0x04u
#define AUTOTUNE_AZ_FLAG_CLIMB_DONE     0x08u
#define AUTOTUNE_AZ_FLAG_CP_HEADROOM    0x10u /* with CP_STOP: a zone's converged hold duty was at or over the headroom limit (or no hold duty could be measured) */
#define AUTOTUNE_AZ_FLAG_CP_ESTIMATE    0x20u /* with CP_STOP: the run estimate was over the 16 h cap (or not finite) */
/* E3l: CLIMB_DONE now means the climb reached the NOMINAL T_test with no zone firing the headroom detector. */
#define AUTOTUNE_AZ_FLAG_HR_FIRED       0x40u   /* the climb detector (b' or the (i) fallback) or the headroom rule HR-C with the reach test (B6: the stated level needs more than full power) ended the climb: T_test is the fired zone's last finite reading */
#define AUTOTUNE_AZ_FLAG_TEST_STOP      0x80u   /* the run ended DONE and flagged, nothing stored: a zone pinned at full command (mean command >= 0.99 for 10 min) could not reach T_test (settle, no dwell), or, after a lowering below the stated level with two or more zones, a zone was pinned or falling in the settle or the dwell (AZG_TEST_STOP); the reason is in the status abort_reason */
#define AUTOTUNE_AZ_FLAG_DWELL_DONE     0x100u  /* the dwell was measured: K_i, w_i, k' at dwell entry are valid */
#define AUTOTUNE_AZ_FLAG_NOT_SOAKED     0x200u  /* the dwell ended (4 h or the 16 h cap) with a zone not stationary / not converged */
#define AUTOTUNE_AZ_FLAG_MISMATCH       0x400u  /* a zone's measured hold duty at T_test differs from the checkpoint model's prediction by more than 15 % */
#define AUTOTUNE_AZ_FLAG_DWELL_NONE     0x800u  /* no dwell result: the zones never settled in band within 4 h, or a dwell fit failed */
#define AUTOTUNE_AZ_FLAG_AUX_RESTART    0x1000u /* the dwell window was restarted by an aux output change (aux option) */
#define AUTOTUNE_AZ_FLAG_REACH_STOP     0x4000u /* E3m: a zone cannot reach T_test / hold the checkpoint (full command, flat, or the dwell no longer fits the 16 h cap): the run ends flagged at the reachable max, no dwell result */
#define AUTOTUNE_AZ_FLAG_HOLD_REFUSED   0x2000u /* the executor refused the hold at T_test 30 times in a row: the run was aborted */
#define AUTOTUNE_AZ_FLAG_TRACE_FULL     0x8000u /* E3n: the 1440-sample trace filled before the run ended (the later samples are not stored) */
/* E3o: the hand-over and the relay phase. RELAY_SKIPPED: no relay was run (d_max < 0.1, T_test too near the kiln maximum, the load cap, or no usable
 * dwell/noise measurement): the dwell result is the Quick result. RELAY_BLOCKED: a zone could not be claimed within 5 s of the hand-over (Quick result).
 * RELAY_DONE: four settled whole cycles were recorded. RELAY_SHORT: the relay ended (2 h store, 16 h cap) before four settled cycles: Quick result. */
#define AUTOTUNE_AZ_FLAG_RELAY_SKIPPED  0x10000u
#define AUTOTUNE_AZ_FLAG_RELAY_BLOCKED  0x20000u
#define AUTOTUNE_AZ_FLAG_RELAY_DONE     0x40000u
#define AUTOTUNE_AZ_FLAG_RELAY_LIMIT 0x100000u /* a zone ran over its relay limit: the relay ended early, Quick result */
#define AUTOTUNE_AZ_FLAG_RELAY_SHORT    0x80000u
#define AUTOTUNE_AZ_FLAG_RELAY_TIME    0x400000u /* E3s: the relay was skipped up front: less than AZ_RELAY_MIN_S of the 16 h cap is left, a relay started now could not finish (Quick result) */
#define AUTOTUNE_AZ_FLAG_T_TEST_BUDGET 0x800000u /* E3v: the climb was still short of the nominal T_test at cap - (30 min settle + 90 min dwell): the hold was taken at the lagging zone's reading and a dwell measured there (lowered T_test, flagged, relay skipped for time) */
#define AUTOTUNE_AZ_FLAG_T_TEST_PLANNED 0x4000000u /* atplan (owner 2026-12-23): at the checkpoint the run estimate (scaled by the measured first leg) did not fit the stated T_test in 16 h, so the test was aimed at a lower level on purpose, with the full settle and dwell. A note, not a blocker: a proper test at a lower level, accepted like a climb-detector lowering. Never in AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS (the persisted layout fingerprint stays) */
#define AUTOTUNE_AZ_FLAG_TC_DISCARD   0x2000000u /* tcdrop L3: a relay cycle, gain bin or fit window was discarded because a thermocouple reading was held (dropout) */
#define AUTOTUNE_AZ_FLAG_DWELL_LAST_HOUR 0x8000000u /* ATDWELL-A: the dwell was accepted on the last 60 min alone (the second chance after 120 min); info only, in neither the blocking nor the refusal list, the persisted layout fingerprint stays */
#define AUTOTUNE_AZ_FLAG_LOW_LEVEL    0x10000000u /* ATLOWLVL: the test temperature was below AZ_LOW_LEVEL_C and a tuned zone has no two-point loss curve, so its gain is only known at that level (a hotter firing may need an autotune at a higher level; set only when two or more zones are tuned): saveable on request only, the device never saves by itself (never offered as a plain finished result); in neither the blocking nor the request list, see autotune_az_flags_save_on_request */
#define AUTOTUNE_AZ_FLAG_PINNED_LOW   0x1000000u /* AT-FIT (c): in the settle a zone stayed above the band with its duty at 0 for 30 min (heated by its neighbours): it cannot be identified, the run ends there flagged, no dwell (not a trip) */
#define AUTOTUNE_AZ_FLAG_RELAY_WINDOW  0x200000u /* the relay was skipped up front: its predicted period is under 2.4 heater windows (SKIPPED, no-relay gains) */

/* E3p: the per-zone result of an all-zones run (zone-indexed like az_k_i, an untuned zone is kind NONE), written once by the exit funnel and kept
 * after the workspace is freed. kind: FULL = gains from the relay (Tyreus-Luyben on the matched Ku/Tu), SKIPPED = no relay was run (the plan's skip
 * rules): SIMC on the secant K with the tangent L, flagged; QUICK = the run ended after the dwell without a relay result (relay blocked, short,
 * 16 h cap): the same SIMC numbers, flagged; REFUSED = no gains (the run ended with a flag that forbids them, or the gains failed their bounds).
 * K and k' are C per duty and C/s per duty (deltas; the JSON stays Celsius). Unknown values are NaN. kp is duty per C, ti seconds. */
#define AUTOTUNE_AZ_RES_NONE    0u
#define AUTOTUNE_AZ_RES_FULL    1u
#define AUTOTUNE_AZ_RES_SKIPPED 2u
#define AUTOTUNE_AZ_RES_QUICK   3u
#define AUTOTUNE_AZ_RES_REFUSED 4u
#define AUTOTUNE_AZ_RF_SECANT_K     0x0001u /* the two-point loss refit was refused: the common and the zone K are the SECANT K (flagged fallback) */
#define AUTOTUNE_AZ_RF_TANGENT_L    0x0002u /* L is the cold-start tangent L (no relay result for this zone) */
#define AUTOTUNE_AZ_RF_L_DEFAULT    0x0004u /* no tangent either: L is the 60 s default */
#define AUTOTUNE_AZ_RF_NO_KPRIME    0x0008u /* no k' measured: tau and the feed-forward are unknown (NaN) */
#define AUTOTUNE_AZ_RF_NO_RELAY_FIT 0x0010u /* the relay finished but its fit or the matched FOPDT failed: SIMC fallback */
#define AUTOTUNE_AZ_RF_BOUNDS       0x0020u /* the gains failed the over-fire bounds: withheld, not clamped */
#define AUTOTUNE_AZ_RF_NO_DWELL     0x0040u /* no dwell result to build on */
#define AUTOTUNE_AZ_RF_REF_REACH    0x0100u /* refusal reasons: the run ended with the matching az_flags bit or state */
#define AUTOTUNE_AZ_RF_REF_TEST     0x0200u
#define AUTOTUNE_AZ_RF_REF_DWELLNONE 0x0400u
#define AUTOTUNE_AZ_RF_REF_HOLD     0x0800u
#define AUTOTUNE_AZ_RF_RELAY_LIMIT  0x1000u /* the relay ended on the per-zone limit: QUICK from the dwell result, the relay data discarded */
#define AUTOTUNE_AZ_RF_REF_UNSOAKED 0x0080u /* E3s: the dwell did not soak (4 h maximum or the 16 h cap) and no relay measured the zone: K_i is an extrapolation, gains refused */
#define AUTOTUNE_AZ_RF_REF_ABORTED  0x2000u /* a safety or fault abort: no result */
#define AUTOTUNE_AZ_RF_OP_STOP      0x4000u /* an operator Stop after a valid dwell: QUICK from the dwell result, the relay data discarded */
#define AUTOTUNE_AZ_RF_TWO_POINT    0x80000u /* the dwell's two-point loss refit succeeded for this zone: alpha and beta are the exact model of K (else a checkpoint curve or none) */
#define AUTOTUNE_AZ_RF_RELAY_WINDOW 0x40000u /* SKIPPED because the predicted relay period is under 2.4 heater windows (the zone's windows are too long for a relay test) */
#define AUTOTUNE_AZ_RF_KP_CLAMPED   0x400000u /* FULL only: the Kp was cut to the kp x span over-fire bound (it was at most 1.5 times the bound; beyond that, or for a SIMC result, the result is refused). The clamp itself sets neither LOW_CONF nor CONSERVATIVE (the result is below the Tyreus-Luyben Kp because of the clamp, which this flag names); the pages show only the clamp note for such a zone */
#define AUTOTUNE_AZ_RF_L_BORROWED   0x800000u /* FULL: this zone has no relay L (cold-start tangent only) while another zone's relay L is under a third of it: L is the median of the other zones' relay L (rule C); not TANGENT_L */
#define AUTOTUNE_AZ_RF_RELAY_FALLBACK 0x1000000u /* ATBOUND (rule FB): the relay gains of some zone were out of bounds, so ALL zones carry the hold-only (SIMC) gains, kind SKIPPED; the run is saveable on request. Not in AZ_PERSIST_REFUSED_RF_MASK */
#define AUTOTUNE_AZ_RF_UNCONVERGED  0x2000000u /* ATHEADROOM P2: this zone's dwell was stationary but its fitted hold duty did not converge: its hold duty is the midpoint of the last stationarity window mean and the full-fit u_inf (they agree within AZ_UNCONV_AGREE_FRAC). Informational, not in AZ_PERSIST_REFUSED_RF_MASK; a FULL zone carrying it also carries LOW_CONF (that zone only). Storage vs before P2: relay passed in bounds = same storage; relay passed, a zone out of bounds = was refused, now the on-request fall-back; relay ran and its fit failed = refused, unchanged; relay skipped or time/cap/budget = was refused, now on request; limit/short/blocked/window/operator stop = was refused, now QUICK gains with the run blocked by its own flag, as for a converged zone */
#define AUTOTUNE_AZ_RF_TC_DISTURBED 0x4000000u /* TCNOISE (c): this zone's thermocouple reading jumped at the switching edges of its own heater during the run (tc_noise_detect.h): the numbers of this zone may be wrong. Informational (flag only): it never refuses and changes nothing that is stored; not in AZ_PERSIST_REFUSED_RF_MASK */
#define AUTOTUNE_AZ_RF_TC_DROPOUT   0x200000u /* tcdrop H1: the k' (tau) or the tangent L was withheld because thermocouple dropouts (held readings) fell in its window: never a biased number */
#define AUTOTUNE_AZ_RF_NO_L         0x10000u /* no-relay result REFUSED: no measured dead time (60 s default) or a tangent L under the 30 s floor; model fields kept, gains withheld */
#define AUTOTUNE_AZ_RF_REF_LOOP_WEAK 0x100000u /* E3u: no-relay result REFUSED: the loop gain Kp x K of the SIMC gains is under AZ_RES_LOOP_MIN, where the first-ramp start-up crawl trips guard 4 (small kilns); model fields kept, gains withheld */
#define AUTOTUNE_AZ_RF_LOW_CONF     0x20000u /* FULL: the three gain candidates disagree by more than 2x, or the zones' weights differ by more than 1.3x: accepted, shown as a note */
#define AUTOTUNE_AZ_RF_CONSERVATIVE    0x8000u /* FULL: the final Kp (the middle of the three candidates, capped at the relay point) is below the Tyreus-Luyben Kp of the matched ultimate point */
typedef struct {
    uint8_t  kind;
    uint8_t  zone;
    uint16_t pad;
    uint32_t flags; /* AUTOTUNE_AZ_RF_* */
    float k, kprime, tau_s, l_s, alpha, beta, w; /* K (C per duty; incremental from the loss model when it was refit), k' (C/s per duty), tau = K / k', L, loss model, weight */
    float ku, tu_s;                              /* the matched ultimate point of the common mode (FULL), else NaN */
    float kp, ti_s;                              /* the gains (NaN = none) */
    float pid_range_c;                           /* max(25, 2 k' (1 - u_hold) (L + window / 2)) */
    float ff_k, ff_tau_s, ff_l_s;                /* feed-forward model: secant K, tau = K / k', L + one heater window */
    float l_meas_s;                              /* E3z: the first-response time measured in the bring-up (first relay-on to the first 1 C rise, own relay on; not a pure dead time); NaN = not seen */
    float l_use_s;                               /* the L the no-relay SIMC rule used (l_s floored at 90 s); NaN for a FULL result */
    float tan_l_s, tan_ratio;                    /* E3u diagnostic: the raw cold-start tangent L (NaN = none) and, for a FULL result, tangent / relay-matched L */
    float shadow_kp, shadow_ti_s;                /* E3u diagnostic, FULL only: the no-relay SIMC gains the same run's tangent would have given (never used) */
} az_result_t;
/* False for a zone outside 0..2. */
bool autotune_engine_get_az_result(uint8_t zone, az_result_t *out);

/* E5: atomic Accept of an all-zones result. The commit (autotune_az_accept.c) writes every tuned zone and clears its coupling row and diagonal,
 * all through the _no_save setters and ONE save, restoring the zones config from a snapshot on any failure (all zones or nothing). Only kinds FULL and
 * QUICK/SKIPPED with gains are acceptable; any other tuned zone refuses the whole set. t_test_c / t_amb_c / t_cp_c: fit context and loss range. */
typedef struct {
    uint8_t  tuned_mask;
    uint32_t sig[3];                             /* E6b: the run's per-zone signatures (autotune_az_zone_sig at the claim) */
    int32_t  cfg_id;                             /* the active kiln_cfg id at DONE */
    uint32_t zhash[3];                           /* per tuned zone, at DONE: tc type, cal offset, gains, model (autotune_az_zone_hash) */
    float    t_test_c, t_amb_c, t_cp_c;
    az_result_t res[3];
} az_accept_plan_t;
typedef enum { AZ_ACC_OK = 0, AZ_ACC_NOTHING, AZ_ACC_NOT_ACCEPTABLE, AZ_ACC_BUSY, AZ_ACC_REJECTED, AZ_ACC_SAVE_FAILED, AZ_ACC_NOMEM, AZ_ACC_NOT_READY, AZ_ACC_OUT_OF_BOUNDS, AZ_ACC_JOURNAL, AZ_ACC_OK_READBACK, AZ_ACC_ZONES_CHANGED } az_accept_status_t;
/* Detail for a refusal: the zone and, for OUT_OF_BOUNDS, the quantity and its value. */
typedef struct { uint8_t zone; char what[8]; float value; bool residual_coupling; } az_accept_info_t;
bool autotune_az_result_acceptable(const az_result_t *r);
az_accept_status_t autotune_az_accept_commit(const az_accept_plan_t *p, uint8_t *zones_written, az_accept_info_t *info);
/* E3v: the run flags that block an all-zones Accept (a flagged result is a partial or time-cut measurement). ONE list: the engine's Accept refuses on it
 * and the zones page's AZ_FLAGGED mirrors it (test_autotune_all_zones_ui.js compares the two). A NOT_ACCEPTABLE answer names the flags in blocked_flags. */
#define AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS (AUTOTUNE_AZ_FLAG_REACH_STOP | AUTOTUNE_AZ_FLAG_TEST_STOP | AUTOTUNE_AZ_FLAG_DWELL_NONE | AUTOTUNE_AZ_FLAG_CP_STOP | \
    AUTOTUNE_AZ_FLAG_HOLD_REFUSED | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_BLOCKED | AUTOTUNE_AZ_FLAG_RELAY_SHORT | AUTOTUNE_AZ_FLAG_RELAY_LIMIT | \
    AUTOTUNE_AZ_FLAG_RELAY_WINDOW | AUTOTUNE_AZ_FLAG_RELAY_TIME | AUTOTUNE_AZ_FLAG_T_TEST_BUDGET | AUTOTUNE_AZ_FLAG_PINNED_LOW)
/* atrelay (owner 2026-12-23): a run whose ONLY blocking flags are these (the relay step was skipped, or skipped for lack of time) with the dwell measured and soaked is
 * SAVEABLE ON REQUEST: never applied automatically, the owner chooses to save it (the same Accept) or discard it. Any other blocking flag keeps it blocked.
 * atbudget2 (owner 2026-12-24): T_TEST_BUDGET joins them (the budget lowering does not change the gains, ATBUDGET_STUDY.md); such a run also carries RELAY_SKIPPED (usually with RELAY_TIME). */
#define AUTOTUNE_AZ_ACCEPT_REQUEST_FLAGS (AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_TIME | AUTOTUNE_AZ_FLAG_T_TEST_BUDGET)
static inline bool autotune_az_flags_save_on_request(uint32_t f)
{
    /* ATLOWLVL: LOW_LEVEL is in neither list (the blocking list is part of the persisted layout fingerprint): it makes a run saveable on request by itself, and with a request flag, but never overrides another blocker */
    return ((f & AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS) != 0u || (f & AUTOTUNE_AZ_FLAG_LOW_LEVEL) != 0u) && (f & AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS & ~AUTOTUNE_AZ_ACCEPT_REQUEST_FLAGS) == 0u &&
           (f & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0u && (f & AUTOTUNE_AZ_FLAG_NOT_SOAKED) == 0u;
}
/* The one server-side rule (Accept, the persisted copy, the status field): no blocking flag, or saveable on request. */
static inline bool autotune_az_flags_accept_ok(uint32_t f) { return (f & AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS) == 0u || autotune_az_flags_save_on_request(f); }
typedef struct {
    az_accept_status_t status;
    uint8_t zones_written;
    bool refused_by_mode_gate;
    bool readback_warning; /* saved, but the save reported a failure and the file reads back as the new set */
    az_accept_info_t info;
    uint32_t blocked_flags; /* E3v: with NOT_ACCEPTABLE and info.zone 0xFF: the AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS bits the run carries (the HTTP layer names them, 409) */
    char mode_reason[SYSTEM_MODE_GATE_REASON_MAX];
} autotune_az_accept_result_t;
/* Mode gate, then the engine must be DONE with scope ALL; afterwards the engine is IDLE (a second Accept finds nothing). */
bool autotune_engine_accept_allzones(autotune_az_accept_result_t *out);
/* Dismiss an all-zones result (DONE or ABORTED, scope ALL): the engine goes IDLE and the persisted copy is erased. False when there is none. */
bool autotune_engine_az_dismiss(void);
/* Operator dismiss (POST /api/autotune/abort dismiss=1), decided under the engine lock. nr: the page saw no result, so a held result with a full, quick or
 * skipped tuned zone is kept (AZ_DISMISS_HAS_RESULT). While idle and the stored result is not restored yet (boot), nothing is erased (AZ_DISMISS_NOT_READY). */
typedef enum { AZ_DISMISS_OK = 0, AZ_DISMISS_HAS_RESULT, AZ_DISMISS_NOT_READY } az_dismiss_op_t;
az_dismiss_op_t autotune_engine_az_dismiss_op(bool nr);
/* main_network_http.c, after kiln_cfg_store_init(): the persisted all-zones result may now be restored (once the zones config is valid). */
void autotune_engine_boot_config_ready(bool ok); /* ok = kiln_cfg_store_init succeeded; false: skip the restore this boot, erase nothing */

/* E3k: true while an all-zones run owns the board (state ALLZONES). The executor's board-wide profile-start refusal is
 * keyed on it. Takes s_at.lock briefly (executor callers hold s_exec.lock: the allowed order). */
bool autotune_engine_allzones_active(void);
/* Same answer without the lock: two aligned word reads, no call into the RTOS. For the LCD's periodic refresh and tap handler, which must never wait on
 * s_at.lock; a read that races a state change is at most one refresh stale. Anything that ACTS on the answer uses autotune_engine_allzones_active(). */
bool autotune_engine_allzones_active_unlocked(void);

/* Zone gain write reservation (the old restore handler that also used it was removed 2026-12-28; accept() and the
 * all-zones accept remain): the check-then-apply shape (autotune_engine_is_active_on_zone() once, then zones_config_set_pid()
 * later) left a window where autotune could begin on the zone in between,
 * clobbering the restore or being silently clobbered by it. Reserve the zone
 * before reading/computing the gains to restore; release it once the write
 * (zones_config_set_pid() + the persisted-store update) is done, on EVERY
 * exit path once reserved, success or failure. Reserve takes and releases
 * s_at.lock internally and never holds it across the caller's own write --
 * the actual interlock is that autotune_begin_run_locked() refuses to start
 * on a reserved zone at the same commit point (under the same lock) it
 * already refuses an already-running zone. Returns false (does not reserve,
 * nothing to release) if autotune already owns this zone or another external
 * writer already holds the single reservation slot; returns true (trivially,
 * nothing to protect against) if the engine has never started. */
void autotune_engine_release_zone_for_external_write(uint8_t zone_index);

#ifdef __cplusplus
}
#endif

#endif // AUTOTUNE_ENGINE_H
