// witness_cone -- pure witness-cone model (docs/WITNESS_CONE_PLAN.md sec 3, 4).
//
// No FreeRTOS, no I/O, no globals, no allocation. WP1a part: the sec 4 constants, the offset
// sensitivity mapping, the cone state table, bend, and the monotone clamp across a set's adjacent
// cones. Forecast, cone set, inference and the correction rules arrive in later work packages.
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

#ifdef __cplusplus
}
#endif

#endif // WITNESS_CONE_H
