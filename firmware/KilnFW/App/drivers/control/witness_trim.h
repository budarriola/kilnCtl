// witness_trim -- pure per-zone peak trim solve (docs/WITNESS_CONE_PLAN.md sec 4.8, WP2c).
//
// No FreeRTOS, no I/O, no globals, no allocation. Builds on witness_cone.h: the trim bounds, the coupling
// gain, the cross-zone spread, the Hold / Trim / Trim + hold plans, the recommendation, trim-before-shorten
// and the trim diff check. Zones are addressed by position in the caller's arrays (zone numbers are carried
// only for naming).
#ifndef WITNESS_TRIM_H
#define WITNESS_TRIM_H

#include <stdbool.h>

#include "witness_cone.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WITNESS_TRIM_ZONES 4 // >= MAX31856_CHANNEL_COUNT (asserted in the test)

typedef enum {
    WITNESS_TRIM_OK = 0,
    WITNESS_TRIM_BAD_INPUT,   // non-finite input (fail closed)
    WITNESS_TRIM_NOT_ELIGIBLE,// not a relay-driving zone of the mask (monitor-only, inactive, faulted)
    WITNESS_TRIM_NOT_RES,     // not a multiple of 0.5 C
    WITNESS_TRIM_STEP,        // |new - now| > 10 C
    WITNESS_TRIM_MAX,         // |new| > 25 C
    WITNESS_TRIM_CEILING,     // target + new > max_temp - 10 C
    WITNESS_TRIM_FINISH_SHORT,// raising a trim while the finish-short latch is set
    WITNESS_TRIM_FULL_POWER,  // raising a trim at mean duty >= 0.85
    WITNESS_TRIM_MODEL_DUTY,  // raising a trim: duty + trim/ff_k_dc > 0.95
} witness_trim_reason_t;

// One zone's trim state and limits (caller fills from the snapshot).
typedef struct {
    bool eligible;        // relay-driving zone in zone_mask, active, not faulted, not monitor-only
    bool heating;         // counts in the cross-zone spread
    bool finish_short;    // finish-short latch set
    float duty;           // recent mean duty 0..1 (NaN: unknown, fails closed for a raise)
    float ff_k_dc;        // feedforward gain (C per unit duty); <= 0 disables the model-duty limit
    float max_temp_c;     // zone ceiling
    float target_c;       // peak segment target (shared)
    float trim_now_c;     // zone_trim_c[z] of the working copy
    float trim_applied_c; // trim currently applied by the executor
    float mean_c;         // recent mean zone temperature (spread)
    float step_c;         // decision 68 (d): per-correction step bound of a zone witness_tc flags at this look, 10..25 C; <= 10 or NaN = WITNESS_TRIM_STEP_C
    bool odd;             // decision 68 (odd-by-flag): the zone was flagged behind (BEHIND or UPRIGHT_LB) at a look of this firing (latched by the caller).
                          // While any zone is odd the Trim + hold plan raises only odd zones; none odd: today's behaviour, byte for byte
    bool ahead;           // decision 68 (M1): the zone is flagged AHEAD at THIS look: never raised, in either plan; its wider step (d) applies to decreases only
} witness_trim_zone_t;

// Decision 68 (d): the step of a zone flagged at this look = max(excess_behind, excess_ahead) (witness_tc), rounded DOWN to 0.5 C, clamped to
// [WITNESS_TRIM_STEP_C, WITNESS_TRIM_MAX_C]. Non-finite or <= 0: WITNESS_TRIM_STEP_C.
double witness_trim_flag_step_c(double excess_c);

// Allowed? One new trim value for one zone. A raise (new > now, whatever the sign) is bound by the ceiling,
// FINISH_SHORT, FULL_POWER (duty must be 0 <= duty < 0.85; NaN fails) and MODEL_DUTY (duty + max(new, new - now)
// / ff_k_dc <= 0.95); a decrease is exempt from those. The step, the 25 C limit, the 0.5 C resolution and
// eligibility apply always (eligibility only to a change of the trim).
witness_trim_reason_t witness_trim_check(const witness_trim_zone_t *z, double new_trim_c);

// Allowed range (0.5 C grid) for a zone: *hi is the highest new trim, *lo the lowest; both equal trim_now
// (0 when it is not finite) when nothing is allowed or the input is bad. (void: no return value.)
void witness_trim_range(const witness_trim_zone_t *z, double *lo, double *hi);

// Neighbour rise gain g = coupling/ff_k_dc clamped to [0, 1]; 0.5 when unidentified: coupling 0 means "not
// measured" (zones_config_accessors.h), so a non-finite, zero or negative coupling or ff_k_dc <= 0 gives 0.5.
double witness_trim_coupling_gain(double coupling, double ff_k_dc);

// Cross-zone spread: max(mean + dtrim) - min(mean + dtrim) over heating zones, dtrim = new - trim_applied.
// Returns NaN on bad input. witness_trim_spread_ok: cross_zone_max_delta_c <= 0 (off) is ok; otherwise
// spread <= cross_zone_max_delta_c - 5 C. Non-finite input is not ok.
double witness_trim_spread(const witness_trim_zone_t *z, const double *new_trim_c, int n);
bool witness_trim_spread_ok(const witness_trim_zone_t *z, const double *new_trim_c, int n, double cross_zone_max_delta_c);

typedef enum {
    WITNESS_PLAN_NONE = -1,
    WITNESS_PLAN_HOLD = 0,
    WITNESS_PLAN_TRIM,
    WITNESS_PLAN_TRIM_HOLD,
} witness_plan_kind_t;

typedef struct {
    bool valid;                // meets every bound, guard cap obeyed on the final integer hold (WP2e: a capped or deadband
                               // Hold / Trim + hold is valid even when it does not reach F = 1 on every driving set)
    bool meets;                // the plan reaches F = 1 on every driving set (judged on the integer hold); when valid but
                               // not meeting, the preview says "cones may still be under-fired"; drives the recommendation
    bool trims_changed;        // any new_trim differs from trim_now
    double new_trim_c[WITNESS_TRIM_ZONES]; // trim per zone position after the plan
    witness_hold_out_t hold;   // the hold outcome (Hold: as solved; Trim: hold unchanged; Trim + hold: after trims)
} witness_plan_t;

typedef struct {
    witness_solve_in_t solve;           // zones[i] is parallel to trim_zone[i]; shorten_trim_first is computed here
    const witness_trim_zone_t *trim_zone;
    float coupling[WITNESS_TRIM_ZONES][WITNESS_TRIM_ZONES]; // coupling[j][z]: effect of z on j; NaN = unidentified
    float cross_zone_max_delta_c;       // 0 = off
} witness_trim_in_t;

typedef struct {
    bool ok;
    bool shorten_trim_first;           // a driving set ahead sits beside a positive trim (hold not shortened)
    double dt_spread_c;                // spread of the driving sets' offsets in use
    witness_plan_t hold, trim, trim_hold;
    witness_plan_kind_t recommended;   // NONE when no plan is valid
} witness_trim_out_t;

// Solve the plans of sec 4.8 and the recommendation. Fills *out always.
void witness_trim_solve(const witness_trim_in_t *in, witness_trim_out_t *out);

// Trim part of the diff check: the new trims differ from the old only as sec 4.5/4.8 allow: |step| <= 10 C
// per zone, |trim| <= 25 C, 0.5 C resolution, trim_seg only witness_seg (or 0xFF with all-zero trims), every
// raise only where witness_trim_check allows it, and the cross-zone spread of the new trims inside
// cross_zone_max_delta_c - 5 C (0 = off). tz[] gives the zone limits (trim_now = old trims). A trim on a zone
// that is not eligible is refused. Unchanged zones pass as they are. n must be MAX31856_CHANNEL_COUNT (WP5a
// fixes the callers); new_trim_c / new_trim_seg must be the CANDIDATE profile's own fields, old_* the working copy's.
bool witness_trim_diff_ok(const witness_trim_zone_t *tz, const float *old_trim_c, const float *new_trim_c, int n,
                          int old_trim_seg, int new_trim_seg, int witness_seg, double cross_zone_max_delta_c);

// witness_candidate_diff_ok plus the trim part, on the trims the caller carries beside the profile (profile_t
// gains its trim fields with WP5a).
bool witness_candidate_diff_trims_ok(const profile_t *working, const profile_t *cand, int witness_seg,
                                     double elapsed_min, const witness_trim_zone_t *tz, const float *old_trim_c,
                                     const float *new_trim_c, int n, int old_trim_seg, int new_trim_seg,
                                     double cross_zone_max_delta_c);

#ifdef __cplusplus
}
#endif

#endif // WITNESS_TRIM_H
