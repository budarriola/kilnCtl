// witness_cone -- pure witness-cone model (docs/WITNESS_CONE_PLAN.md sec 3, 4).
//
// No FreeRTOS, no I/O, no globals, no allocation. WP1a part: the sec 4 constants, the offset
// sensitivity mapping, the cone state table, bend, and the monotone clamp across a set's adjacent
// cones. WP1b part: forecast (sec 4.4), forecast-closest cone set (3.4), inference (4.3), half_in and
// down_in. The correction rules and the hold solve arrive in later work packages.
#ifndef WITNESS_CONE_H
#define WITNESS_CONE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- sec 4 constants ----
#define WITNESS_F_STARTING 0.50          // F where the tip first moves
#define WITNESS_F_HALF 0.70              // F where it passes about 45 degrees
#define WITNESS_F_DOWN 1.00              // F where the tip reaches the top of the base
#define WITNESS_OBS_WIDEN_C 1.5f         // interval widening each side (4.3)
#define WITNESS_DT_HARD_C 50.0f          // |dT| refusal and learned-offset hard limit (4.2, 7.1)
#define WITNESS_GATE_BELOW_PEAK_C 100.0f // (4.2)
#define WITNESS_HOT_START_C 400.0f       // first valid reading above this = hot start (3.6)
#define WITNESS_DEADBAND_MIN 3           // minutes (4.4)
#define WITNESS_CORR_MAX_MIN 60          // minutes either way per correction (4.4)
#define WITNESS_FIRING_ADD_MAX_MIN 120   // minutes added per firing (3.6, 4.4)
#define WITNESS_SHORTEN_MAX_FRAC 0.5     // of the remaining hold per correction (4.4)
#define WITNESS_LEARN_STEP_C 3.0f        // (7.1)
#define WITNESS_LEARN_STEP_RAMP_C 1.5f   // soft step for a ramp-time observation (7.1)
#define WITNESS_LEARN_SOFT_C 25.0f       // soft total (7.1)
#define WITNESS_LEARN_FAR_C 15.0f        // "far from" (7.1)
#define WITNESS_TRIM_STEP_C 10.0f        // per correction (4.8)
#define WITNESS_TRIM_MAX_C 25.0f         // |trim| per zone (4.8)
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

// True when cone_table.c index `idx` is a valid firing cone (018 to 13 inclusive).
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

// Integration steps one cone's forecast of this schedule takes (for budgeting: cone-set selection costs
// 38 + 2 = 40 forecasts of this size), -1 for bad input.
long witness_forecast_step_count(const witness_fc_in_t *in);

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
    double learn_target;  // learning target D against l_z0 (sec 7.1)
} witness_inference_t;

// fit[0..2] = {guide, firing, guard}, states the observed states. A cone with F < 1e-6 constrains
// nothing. d0 = the offset in use, l_z0 = the zone's learned offset at run start. Fills *out always.
void witness_infer(const witness_cone_fit_t fit[WITNESS_SET_CONES], const witness_state_t states[WITNESS_SET_CONES],
                   double d0, double l_z0, witness_inference_t *out);

#ifdef __cplusplus
}
#endif

#endif // WITNESS_CONE_H
