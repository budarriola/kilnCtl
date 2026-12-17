// witness_cone -- pure witness-cone model (docs/WITNESS_CONE_PLAN.md sec 3, 4).
//
// No FreeRTOS, no I/O, no globals, no allocation. WP1a part: the sec 4 constants, the offset
// sensitivity mapping, the cone state table, bend, and the monotone clamp across a set's adjacent
// cones. WP1b part: forecast (sec 4.4), forecast-closest cone set (3.4), inference (4.3), half_in and
// down_in. WP2a part: refusals (4.2), the hold solve (4.4) and the dwell_min diff check (4.5). Trims (WP2c):
// witness_trim.h; learning and hot start: witness_learn.h, witness_hotstart.h.
#ifndef WITNESS_CONE_H
#define WITNESS_CONE_H

#include <stdbool.h>

#include "profile_trims.h"
#include "profiles_types.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---- sec 4 constants ----
#define WITNESS_F_STARTING 0.50          // F where the tip first moves
#define WITNESS_F_HALF 0.70              // F where it passes about 45 degrees
#define WITNESS_F_DOWN 1.00              // F where the tip reaches the top of the base
#define WITNESS_GUARD_MARGIN_F 0.10      // guard cap: the guard cone's F at the firing cone's chart point + this (4.4, decision 44)
#define WITNESS_OBS_WIDEN_C 1.5f         // interval widening each side (4.3)
#define WITNESS_DT_HARD_C 50.0f          // |dT| refusal and learned-offset hard limit (4.2, 7.1)
#define WITNESS_GATE_BELOW_PEAK_C 100.0f // (4.2)
#define WITNESS_HOT_START_C 400.0f       // first valid reading above this = hot start (3.6)
#define WITNESS_DEADBAND_MIN 3           // minutes (4.4)
#define WITNESS_CORR_MAX_MIN 60          // minutes either way per correction (4.4); a SHORTENING (and the diff check) keeps 60
#define WITNESS_ADD_MAX_MIN 45           // minutes one correction adds to the hold (4.4, decisions 53 and 59; a later look can add more)
// Decision 61: the guard cap forecasts a positive cap offset at this fraction over the peak dwell. Measured minimum true
// future-lag fraction 0.30-0.33 in the WP3 sim: the lag between thermocouple and cones keeps falling during a hold, so
// holding the cumulative offset constant over-forecasts the cone lag and over-fires. Owner 2026-12-14 (decision 63) chose
// 0.40 over the coordinator's 1/3 for less under-fire; the margin on the gate grids is thin (about -0.002 guard excess).
#define WITNESS_GUARD_LAG_DECAY 0.40
#define WITNESS_FIRING_ADD_MAX_MIN 120   // minutes added per firing (3.6, 4.4)
#define WITNESS_SHORTEN_MAX_FRAC 0.5     // of the remaining hold per correction (4.4)
#define WITNESS_LEARN_STEP_C 3.0f        // (7.1)
#define WITNESS_LEARN_STEP_RAMP_C 1.5f   // soft step for a ramp-time observation (7.1)
#define WITNESS_LEARN_SOFT_C 25.0f       // soft total (7.1)
#define WITNESS_LEARN_FAR_C 15.0f        // "far from" (7.1)
#define WITNESS_TRIM_STEP_C 10.0f        // per correction (4.8)
#define WITNESS_TRIM_RELIEF_C 10.0f      // decision 68: relief floor, never lower than -10 C over the firing (Trim + hold, odd zone raised)
#define WITNESS_TRIM_MAX_C 25.0f         // |trim| per zone (4.8)
_Static_assert(WITNESS_TRIM_MAX_C == PROFILE_TRIM_MAX_C, "witness trim bound must equal the profile HARD bound");
#define WITNESS_TRIM_RES_C 0.5f          // (4.8)
#define WITNESS_TRIM_CEIL_MARGIN_C 10.0f // below the zone's max_temp_c (4.8)
#define WITNESS_TRIM_DUTY_MAX 0.85       // mean duty (4.8)
#define WITNESS_TRIM_MODEL_DUTY_MAX 0.95 // predicted duty (4.8)
#define WITNESS_TRIM_XZONE_MARGIN_C 5.0f // inside cross_zone_max_delta_c (4.8)
#define WITNESS_TRIM_SLEW_DEFAULT_C_HR 60.0f // (4.8)
#define WITNESS_TRIM_COUPLING_FALLBACK 0.5   // (4.8)
#define WITNESS_RECOMMEND_SPREAD_C 5.0f  // (4.8)
// Valid firing cones, cone_table.c labels (3.4); both ends inclusive.
#define WITNESS_FIRING_CONE_MIN_LABEL "018"
#define WITNESS_FIRING_CONE_MAX_LABEL "13"

// Cone states (3.2).
typedef enum {
    WITNESS_UPRIGHT = 0,
    WITNESS_STARTING = 1,
    WITNESS_HALF = 2,
    WITNESS_DOWN = 3,
} witness_state_t;

// A set is {guide, firing, guard}, cooler to hotter.
#define WITNESS_SET_CONES 3

// State from F (NaN/negative -> Upright).
witness_state_t witness_state_from_f(double f);

// bend 0..1000 within the state (3.2): Upright 0; Starting/Half 1000*(F-lo)/(hi-lo);
// Down 1000*min(1, F-1).
int witness_bend_from_f(double f);

// F of a cone at a uniform offset dT (C, > 0 = cones colder than the TC estimate), by the effective
// isothermal mapping (plan sec 3.1): T_e = sqrt(E*F/(R*S)) K, F(dT) = F*exp(-(E/R)*(1/(T_e-dT) - 1/T_e)).
// e_j_mol = the cone's activation energy (HEATWORK_KINETICS[c].e_j_mol). F <= 0, S <= 0, non-finite
// input, or dT >= T_e returns 0.
double witness_f_at_offset(double f, double s, double e_j_mol, double dt_c);

// Closed-form inverse: the dT at which this cone's F equals f_th:
// dT = T_e - 1/(1/T_e - (R/E)*ln(f_th/F)). Returns NaN for non-positive/non-finite input or when no
// finite offset gives f_th.
double witness_offset_for_f(double f, double s, double e_j_mol, double f_th);

// F values for {guide, firing, guard} -> clamped so a hotter cone is never more bent than a cooler
// one (f_eff[i] = min(f[i], f_eff[i-1])), then state and bend per cone. Any output may be NULL.
void witness_set_states(const double f[WITNESS_SET_CONES], witness_state_t state_out[WITNESS_SET_CONES],
                        int bend_out[WITNESS_SET_CONES]);

// True when `first_reading_c` (the zone's first valid reading of the run) marks a hot start.
bool witness_reading_is_hot_start(float first_reading_c);

// True when cone_table.c index `idx` is a valid firing cone (018 to 13 inclusive, never a half cone).
bool witness_firing_cone_valid(int idx);

// ---- WP1b: forecast (plan sec 4.4) ----

// One planned segment, as the caller flattens the profile. Only ZONE_RAMP segments are listed: the
// caller omits non-ZONE_RAMP (relay/IO) segments, which take no heating time. `rate_c_hr` > 0 moves to
// target_c at that rate (up or down). Rate 0 means "no ramp-rate limit" (profiles_types.h): rising, the
// zone climbs at witness_fc_in_t::fast_rate_c_hr; falling, it is a free cool and takes zero time (the
// temperature just becomes target_c).
typedef struct {
    float target_c;
    float rate_c_hr;
    float hold_min; // hold after arrival (>= 0)
} witness_seg_t;

// Remaining schedule for one zone. seg[0] is the segment in progress (or the first one); a segment
// already holding is passed as {target = temperature, rate = its ramp rate, hold = rest} with
// start_c == target_c.
typedef struct {
    const witness_seg_t *seg;
    int n;
    float start_c;        // zone temperature now (recent mean); 20 for a whole-schedule forecast
    int peak_idx;         // index in seg[] of the peak segment (witness_peak_index over ZONE_RAMP segments), -1 none
    bool dwelling_peak;   // seg[peak_idx] is already holding: no ramp. Requires peak_idx == 0 (else NaN)
    float peak_hold_min;  // peak hold remaining (replaces seg[peak_idx].hold_min)
    float trim_now_c;     // trim already applied
    float trim_final_c;   // trim at the end of its slew (the peak setpoint offset)
    float trim_slew_c_hr; // <= 0: the trim steps in at once. The slew runs INSIDE the peak hold (the dwell timer
                          // runs during it, sec 4.8): it starts at goal - (trim_final - trim_now) (any gap to the
                          // zone temperature is a jump) and takes min(slew time, hold); the rest holds at the goal.
    bool odd_traj;        // decision 69 (MED-2a): the zone is latched odd, so the executor trims it at witness_tc_odd_slew_c_hr(trim_slew_c_hr) and, while the
                          // peak segment still ramps and the goal is above the trim in place, grows the trim already in that ramp (the setpoint climbs
                          // at the ramp rate PLUS the slew). The forecast follows that trajectory. The caller sets it from witness_trim_zone_t.odd.
    bool stalled_peak;    // WP2e C5: while dwelling in the peak, forecast at the stalled temperature (start_c + trim still to slew
                          // in) when that is below the planned setpoint; false: the planned setpoint (target + trim).
                          // The SOLVES set this per forecast from witness_zone_in_t.stalled (firing cone only, never a guard
                          // cone): callers of witness_hold_solve / witness_trim_solve set `stalled` and leave this false.
    float fast_rate_c_hr; // climb rate for a rising rate-0 segment; <= 0 or non-finite: 60 C/hr (over-predicts F,
                          // so the error is on the under-fire side). WP7 passes the zone's achievable rate.
} witness_fc_in_t;

// Index of the highest target (the later one on a tie), -1 if n <= 0. Pass only ZONE_RAMP segments.
int witness_peak_index(const witness_seg_t *seg, int n);

// F at the end of the schedule for kinetics/cone index `cone`, at uniform offset dt_c (> 0 = cones
// colder than the TC): F_c(dT) from (f_now, s_now) plus every remaining segment shifted down by dT.
// Ramps and the trim slew are stepped by temperature (<= 2 C and <= 60 s per step, at most 2000 steps per
// segment, coarser past that, never failing); holds are closed form; samples under HEATWORK_MIN_TEMP_C add
// nothing (as the estimator). Float inside the per-step exp, double accumulators. Returns NAN for a bad
// cone or input (f_now > 0 with s_now <= 0 is NaN unless dt_c == 0).
double witness_forecast_f(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in);

// Seconds FROM NOW along the schedule (in->peak_hold_min as scheduled) until the cone's F first reaches
// f_target: 0 if already there, -1 if the schedule ends first, NAN for bad input.
double witness_time_to_f_s(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in,
                           double f_target);
// Late look (owner 2026-12-15): a firing with NO hold at the peak (hold 0) gets one more look this many minutes before the
// peak is reached; its only other look (the ramp look 30 min before the peak) comes before the cones have bent, so it under-fires.
#define WITNESS_LATE_LOOK_LEAD_MIN 10
// Minutes before the peak of the late look: WITNESS_LATE_LOOK_LEAD_MIN for peak_hold_min == 0, else 0 (no late look).
int witness_late_look_lead_min(int peak_hold_min);
// The late look is due by witness_look_reached (setpoint based, no clock time) and latched by witness_rec_look_due_tick (witness_record.h);
// the former clock-time function witness_late_look_due_s is gone (the sim and the executor never knew the peak time beforehand).
// Ramp look (plan sec 3 setup text, decision 67): every firing takes one look this many minutes before the shared setpoint reaches the peak
// (the sim's EV_RAMP 30 look). The late look reuses the same mechanism at WITNESS_LATE_LOOK_LEAD_MIN.
#define WITNESS_RAMP_LOOK_LEAD_MIN 30
// Rate (C/h) a step peak segment (ramp rate 0) is assumed to climb at when the look is due: decision 17's achievable rate when unknown.
#define WITNESS_STEP_PEAK_RATE_C_H 60.0
// Setpoint (C) at which a look of lead_min is due: peak - rate * lead / 60; a step segment (rate <= 0) uses WITNESS_STEP_PEAK_RATE_C_H.
double witness_look_threshold_c(int lead_min, double peak_c, double rate_c_per_h);
// The look of lead_min is reached. rate > 0: the live shared setpoint sp_c >= threshold (pause-proof: no clock). rate 0 (step peak): the
// lagging heating zone's measured temperature zone_c >= threshold (NaN never reaches). false for lead_min <= 0 or non-finite peak / rate.
bool witness_look_reached(int lead_min, double peak_c, double rate_c_per_h, double sp_c, double zone_c);
// Minutes until witness_look_reached (0 when already reached), at the segment rate (step: the assumed rate); NAN when unknown.
double witness_look_eta_min(int lead_min, double peak_c, double rate_c_per_h, double sp_c, double zone_c);

// witness_time_to_f_s for F = WITNESS_F_HALF and WITNESS_F_DOWN: the "Look again around" times
// (half_in_s / down_in_s, plan sec 5.1).
double witness_half_in(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in);
double witness_down_in(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in);

// Minutes of PEAK HOLD (in->peak_hold_min is ignored) after which the forecast F reaches f_target: 0 when
// already there, INFINITY when the hold never gets there, NAN for bad input. The hold at the goal
// temperature is linear in F; the trim slew inside the hold is not, so it is solved separately. This is
// the r_need / r_cap primitive of the hold solve (sec 4.4).
double witness_hold_min_to_f(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in,
                             double f_target);
// Same with dt_c scaled by dwell_dt_scale from the peak dwell on (trim slew and hold; the ramp to the peak keeps dt_c), only when
// dt_c > 0 (decision 61: the guard cap uses WITNESS_GUARD_LAG_DECAY).
double witness_hold_min_to_f_decayed(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in,
                                     double f_target, double dwell_dt_scale);

// Integration steps one cone's forecast of this schedule takes (for budgeting: cone-set selection costs
// 38 + 2 = 40 forecasts of this size), -1 for bad input.
long witness_forecast_step_count(const witness_fc_in_t *in);

// The guard cap (sec 4.4, decisions 44/44a): min(1, the guard cone's F at the firing cone's chart point + WITNESS_GUARD_MARGIN_F).
// Chart point = the temperature where the firing cone's model F first reaches 1 on a pure ramp from 20 C at a FIXED
// 60 C/hr (independent of the profile and zone), dT 0, no hold. NaN for a bad cone or when the ramp never gets there.
double witness_guard_limit_f(int firing, int guard);
// The pure part: min(1, guard_f_chart + WITNESS_GUARD_MARGIN_F); NaN for a non-finite input.
double witness_guard_limit_from_f(double guard_f_chart);

// ---- WP1b: cone set (sec 3.4) ----

// cone_table.c index of the neighbouring real cone (dir -1 cooler, +1 hotter), skipping 05HALF/5HALF;
// -1 off the end. The guard is always the next-hotter cone, also for firing cones 1 and 2 (owner 2026-12-13).
int witness_neighbour_cone(int idx, int dir);

// Index in [0, n) of the F closest to 1 by |ln F| (F <= 0 or non-finite skipped), a near tie
// (within 1e-12) to the lower index; -1 if none.
int witness_pick_closest(const double *f, int n);

typedef struct {
    int guide, firing, guard; // cone_table.c indices, cooler to hotter
} witness_cone_set_t;

// A set is eligible only when F_guide >= 1 > F_guard and |ln F_firing| <= ln(this) (peaks above the chart
// range extrapolate wildly and fail it).
#define WITNESS_CONE_SET_F_RATIO_MAX 4.0

// Firing cone = forecast-closest cone (all cones, dT 0, no trims, from 20 C) at the end of the planned
// schedule; guide and guard its neighbours. Returns false (indices -1, reason "cone_range") when the
// schedule is empty, the firing cone is not a valid firing cone (018 to 13), or the set fails the
// eligibility rule above. fast_rate_c_hr as in witness_fc_in_t.
// The eligibility rule on its own (testable): |ln F_firing| <= ln 4 and F_guide >= 1 > F_guard.
bool witness_cone_set_eligible(double f_guide, double f_firing, double f_guard);

bool witness_select_cone_set(const witness_seg_t *seg, int n, float fast_rate_c_hr, witness_cone_set_t *out);

// ---- WP1b: inference (sec 4.3) ----

// One observed cone: kinetics index and its estimate (F, S) at dT 0.
typedef struct {
    int cone;
    double f;
    double s;
} witness_cone_fit_t;

typedef enum {
    WITNESS_INF_OK = 0,
    WITNESS_INF_ORDER,         // hotter cone more bent than a cooler one (400 order)
    WITNESS_INF_CONTRADICTION, // no dT fits all three (400 contradiction)
    WITNESS_INF_IMPLAUSIBLE,   // new |dT| > WITNESS_DT_HARD_C (400 implausible)
    WITNESS_INF_BAD_INPUT,
} witness_inf_status_t;

typedef enum {
    WITNESS_ACT_NONE = 0, // d0 inside the interval: record only
    WITNESS_ACT_LENGTHEN, // interval wholly above d0 (cones further behind)
    WITNESS_ACT_SHORTEN,  // interval wholly below d0 (cones further ahead)
} witness_action_t;

typedef struct {
    witness_inf_status_t status;
    witness_action_t action;
    double dt_lo, dt_hi;  // intersected interval, widened by WITNESS_OBS_WIDEN_C each side; +-INFINITY = open
    double dt_new;        // offset in use afterwards (d0 for NONE)
    double learn_target;  // learning target D against l_z0 (sec 7.1, midpoint of the interval); NaN when look_again (learn_step then changes nothing)
    double dt_cap;        // decision 52: the cautious offset for the guard cap = min(dt_new, finite lower edge of the intersection); the caller
                          // copies it to witness_zone_in_t.dt_cap (has_dt_cap) while this intersection stands
    bool replaced_prev;   // decision 55 (witness_infer_firing only): this look contradicted the earlier ones and replaced them (latest look wins);
                          // the caller restarts its recorded intervals of the zone from this one
    bool look_again;      // WP2e C4: all three Upright (only a lower bound): no correction, no learning ("Look again nearer the top").
                          // Its dt_lo/dt_hi must NOT be recorded for the C6 intersection (the caller skips them).
} witness_inference_t;

// fit[0..2] = {guide, firing, guard}, states the observed states. A cone with F < 1e-6 constrains
// nothing. d0 = the offset in use, l_z0 = the zone's learned offset at run start. Fills *out always.
void witness_infer(const witness_cone_fit_t fit[WITNESS_SET_CONES], const witness_state_t states[WITNESS_SET_CONES],
                   double d0, double l_z0, witness_inference_t *out);

// Decision 46 (owner 2026-12-14): one firing's observations of one zone's set. Runs witness_infer, then intersects its
// widened interval with the earlier non-look-again observations' [prev_lo, prev_hi] (n_prev of them) and puts the offset
// in use at the midpoint (the finite end of a half-open intersection). Decision 55 (owner 2026-12-14): an intersection with
// the earlier looks that is empty is NOT a contradiction: the latest look replaces the earlier ones (status OK, the result of
// this look alone, replaced_prev set). A single contradictory observation (witness_infer) still is WITNESS_INF_CONTRADICTION.
// A look_again observation is returned as witness_infer gives it.
void witness_infer_firing(const witness_cone_fit_t fit[WITNESS_SET_CONES], const witness_state_t states[WITNESS_SET_CONES],
                          const double *prev_lo, const double *prev_hi, int n_prev, double d0, double l_z0,
                          witness_inference_t *out);

// Learning target of one interval [lo, hi] (sec 4.3/7.1, decision 48): the midpoint of a two-sided interval; a
// half-open one has no midpoint: l_z0 when inside it, else the finite end. witness_infer's learn_target and
// witness_learn_target_from_intervals both use it, so one interval gives the same result either way.
double witness_learn_target_interval(double lo, double hi, double l_z0);

// ---- WP2a: refusals (sec 4.2, the pure part) ----

#define WITNESS_DWELL_MAX_MIN 1440 // PROFILE_DWELL_MIN_MAX (profiles_http_internal.h)

typedef enum {
    WITNESS_REF_NONE = 0,
    WITNESS_REF_NOT_RUNNING,
    WITNESS_REF_NO_SET,
    WITNESS_REF_PEAK_CHANGED,
    WITNESS_REF_PAST_PEAK,
    WITNESS_REF_ZONE_INVALID,
    WITNESS_REF_ORDER,
    WITNESS_REF_CONTRADICTION,
    WITNESS_REF_IMPLAUSIBLE,
    WITNESS_REF_BAD_INPUT, // inference input invalid: a caller bug, refused (400), never shown as a cone-number hint
    WITNESS_REF_TOO_EARLY,
    WITNESS_REF_PINNED_UNOBSERVED,
} witness_refusal_t;
// The `stale` and live-edit `core` refusals are decided by the route (generation, expectations, the core)
// and are not here.

// "not_running", "no_set", ... (the error_code strings of sec 4.2); "" for NONE.
const char *witness_refusal_code(witness_refusal_t r);
// 409 or 400 as sec 4.2; 0 for NONE.
int witness_refusal_http(witness_refusal_t r);

typedef struct {
    bool in_request;          // this set has an observation in the request
    bool pinned;
    bool observed_before;     // observed earlier this firing
    bool zone_ok;             // zone active and not faulted
    float zone_temp_c;        // recent mean temperature of the set's zone
    witness_inf_status_t inf; // witness_infer status of this request's observation (in_request only)
} witness_ref_set_t;

typedef struct {
    bool running;             // RUNNING or PAUSED
    int seg_idx;              // current segment index of the working copy
    int witness_seg;          // frozen at setup
    int peak_seg_now;         // peak segment of the working copy now, as a profile segment index
    float peak_target_c;      // target_c of the peak segment
    const witness_ref_set_t *sets;
    int n_sets;               // placed sets
} witness_ref_in_t;

// First refusal in the sec 4.2 order, else WITNESS_REF_NONE. too_early and pinned_unobserved are returned
// for apply; a preview reports them as `blocked`. Passes: no set / peak / phase, then zone validity, then
// order, contradiction, implausible (each over every set), then too_early, then pinned_unobserved. An
// inference BAD_INPUT is refused as a contradiction (fail closed). A zone exactly 100 C below the peak target
// is allowed.
witness_refusal_t witness_refusal_eval(const witness_ref_in_t *in);

// ---- WP2a: hold solve (sec 4.4) ----

typedef struct {
    int zone;
    bool has_set;              // a set is placed on this zone
    bool observed;             // that set was observed this firing
    bool pinned;
    bool relay_driving;        // heats a relay (a capping zone even without a set)
    bool zone_ok;              // active and not faulted
    bool stalled;              // WP2e C5: finish-short latched OR stall-detected (the executor's EA C3 stall detector,
                               // profile_executor_internal.h): the FIRING-cone forecast uses the stalled temperature, never a guard cone
    double f_fire, s_fire;     // firing cone estimate at dT 0 (has_set)
    double f_guard, s_guard;   // guard cone estimate at dT 0
    double dt_in_use;          // offset in use (observed)
    bool has_dt_cap;           // decision 52: dt_cap is set (zero-initialised: off). Only witness_hold_solve's guard cap reads it
    double dt_cap;             // cautious offset (witness_inference_t.dt_cap): the guard cap of an observed set uses min(dt_cap, dt_in_use)
    bool has_learned;          // decision 56: the zone has at least one learned firing (zero-initialised: not learned); l_z drives only then, 0 included
    double l_z;                // learned offset of the zone
    const witness_fc_in_t *fc; // this zone's remaining schedule (trims, peak_idx, dwelling_peak set by the caller)
    bool lb_only;              // decision 68 (e2): THIS look the zone drives at a lower bound of its lag (observed = true, dt_in_use = dt_cap = dt_lo, set by the
                               // caller from witness_tc_lb_driver). Its trim is never lowered, it is no capping median input (decision 47), and a lower
                               // bound never authorises a shortening of the hold. Zero-initialised: off
} witness_zone_in_t;

typedef struct {
    const witness_zone_in_t *zones;
    int n_zones;
    int fire_cone, guard_cone; // frozen cone set (cone_table.c indices)
    int dwell_min_old;         // working copy's peak dwell_min
    int seg_idx, witness_seg;
    bool dwelling;
    float segment_elapsed_s;   // counts during the ramp too: used only while dwelling in the peak
    int headroom_min;          // 120 - added so far (>= 0)
    bool has_scheduled_dwell;  // decision 68 (w0): scheduled_dwell_min is explicit (the record owns it): decision 49 applies even at 0 min. Set BOTH TOGETHER from the
                               // record's setup (has_scheduled_dwell = true with the profile's scheduled hold, or neither); a negative hold counts as absent.
                               // Zero-initialised: the old sentinel (scheduled_dwell_min > 0) decides
    int scheduled_dwell_min;   // decision 49: the profile's scheduled peak hold (the executor record owns it, WP7). <= 0 or
                               // unset (zero-initialised): no withdrawal of witness-added minutes (fail closed)
    bool shorten_trim_first;   // WP2c: a driving set that is ahead sits beside a positive trim: no shortening here
    bool learned_start;        // decision 62: this is the single learned-start solve of the firing (WP7 sets it): unobserved sets drive at
                               // their learned offset. Zero-initialised (off, fail safe): a request where every set answered look-again
                               // has no driver, recommendation NONE
} witness_solve_in_t;

typedef enum {
    WITNESS_LIM_NONE = 0,
    WITNESS_LIM_GUARD_CAP,
    WITNESS_LIM_CORR_60,
    WITNESS_LIM_FIRING_120,
    WITNESS_LIM_HALF,
    WITNESS_LIM_ELAPSED,
    WITNESS_LIM_DWELL_MAX,
    WITNESS_LIM_ADD_MAX, // decisions 53, 59: one correction adds at most WITNESS_ADD_MAX_MIN (JSON "add_max")
} witness_limited_by_t;

// The JSON name of a limited_by reason (header-only so the JSON appenders link without witness_record.c). "add_max", never "add_30".
static inline const char *witness_limited_by_name(witness_limited_by_t by)
{
    switch (by) {
    case WITNESS_LIM_NONE: return "none";
    case WITNESS_LIM_GUARD_CAP: return "guard_cap";
    case WITNESS_LIM_CORR_60: return "corr_60";
    case WITNESS_LIM_FIRING_120: return "firing_120";
    case WITNESS_LIM_HALF: return "half";
    case WITNESS_LIM_ELAPSED: return "elapsed";
    case WITNESS_LIM_DWELL_MAX: return "dwell_max";
    case WITNESS_LIM_ADD_MAX: return "add_max";
    }
    return "none";
}

typedef enum {
    WITNESS_NOTE_NONE = 0,
    WITNESS_NOTE_OBSERVE_ALL, // shortening held: unobserved placed set(s), none pinned
    WITNESS_NOTE_TRIM_FIRST,  // shortening held: trims reduce first (WP2c)
    WITNESS_NOTE_NO_DRIVER,   // no driving set
    WITNESS_NOTE_LOOK_AGAIN,  // WP2e C4: all-Upright observation, caller answers "Look again nearer the top" (never set by the solve)
} witness_note_t;

typedef struct {
    bool ok;                     // false: bad input or a NaN forecast (nothing computed)
    bool changed;                // new_dwell_min differs from the old by >= WITNESS_DEADBAND_MIN
    witness_action_t action;     // LENGTHEN/SHORTEN when changed, else NONE
    double elapsed_min;
    double r_now, r_need, r_cap; // minutes; r_need and r_cap may be INFINITY
    int r_need_zone, r_cap_zone; // zones that set them (-1 none)
    double r;                    // chosen remaining hold
    int new_dwell_min;           // == dwell_min_old when not changed
    int added_min;               // max(0, new - old) when changed (spends the firing headroom)
    witness_limited_by_t limited_by;
    witness_note_t note;
    bool nothing_to_correct;     // WP2e H1: the dwell in the peak is at or past its scheduled end (the early return): no trim plan either
} witness_hold_out_t;

// Dwell elapsed in minutes: segment_elapsed_s/60 only while dwelling in the peak segment, else 0 (the counter
// also runs during the ramp, sec 4.1).
double witness_dwell_elapsed_min(int seg_idx, int witness_seg, bool dwelling, float segment_elapsed_s);

// Guard-cone offset of capping zone i: its own dT when observed, L_z when its set is unobserved and learned (decision 60), and for a
// zone without a set the MEDIAN of the observed sets' offsets (decision 47; when none is observed: the median of the learned zones' caps, decision 60, else bare TC, 0; an unobserved learned set caps at L_z).
double witness_zone_cap_dt(const witness_zone_in_t *zones, int n, int i);
// Decision 52: the same with the cautious (lower-edge) offsets, min(dt_cap, dt_in_use) where has_dt_cap. Used ONLY by
// witness_hold_solve's r_cap; the trim guard checks keep witness_zone_cap_dt (the midpoint).
double witness_zone_cap_dt_cautious(const witness_zone_in_t *zones, int n, int i);

// The rule of sec 4.4, whole. Driving sets: observed this firing, or only the pinned one. Capping zones:
// zone_ok and (relay_driving or has_set); the guard cone is forecast at the set's offset in use when observed,
// L_z when its set is unobserved and learned (decision 60), the MEDIAN of the observed sets' offsets with no set (decision 47). Decision
// 49: when the dwell is above in->scheduled_dwell_min (witness-added minutes) and the guard cap is below the remaining
// hold, the new dwell never exceeds max(scheduled, min(dwell, cap)), whatever r_need says. Decision 52: r_cap uses the cautious
// offsets (witness_zone_cap_dt_cautious) while r_need keeps the midpoint. Decision 53: a lengthening adds at most
// WITNESS_ADD_MAX_MIN. Decision 56: while NO set with a placed zone has been observed, a set whose zone has a learned offset L_z != 0
// drives at dt = L_z, only when in->learned_start (decision 62); its cap is L_z (decision 60). Fills *out always.
void witness_hold_solve(const witness_solve_in_t *in, witness_hold_out_t *out);

// Decision 49 ceiling (the part of witness_hold_solve that withdraws witness-added minutes): max(scheduled hold, min(dwell,
// floor(elapsed + r_cap))) when in->scheduled_dwell_min > 0 (decision 68, w0: or >= 0 with has_scheduled_dwell), the dwell is above it and r_cap < r_now and that is below the dwell,
// else -1. Reading 57: witness_trim_solve applies it to Trim and Trim + hold plans too.
int witness_withdraw_ceiling(const witness_solve_in_t *in, double elapsed_min, double r_now, double r_cap);

// ---- WP2a: diff check (sec 4.5) ----

// True when `cand` equals `working` field by field except segments[witness_seg].dwell_min, which moves by at
// most WITNESS_CORR_MAX_MIN and ends within [ceil(elapsed_min), WITNESS_DWELL_MAX_MIN]. witness_seg must be a
// ZONE_RAMP segment of both. (Trims: witness_trim.h, witness_candidate_diff_trims_ok.)
bool witness_candidate_diff_ok(const profile_t *working, const profile_t *cand, int witness_seg, double elapsed_min);

#ifdef __cplusplus
}
#endif

#endif // WITNESS_CONE_H
