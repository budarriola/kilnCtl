// witness_hotstart -- pure hot-start logic of the witness cone (docs/WITNESS_CONE_PLAN.md sec 3.6, 4.4).
//
// No state, no globals, no allocation, no large stack: safe on the 8 KB httpd stack. The caller owns the
// run-level hot_start flag, each set's anchored flag and t_x (the witness record, WP7).
#ifndef WITNESS_HOTSTART_H
#define WITNESS_HOTSTART_H

#include <stdbool.h>

#include "witness_cone.h"

#ifdef __cplusplus
extern "C" {
#endif

// Largest t_x the anchoring will consider (minutes): one week of missing history.
#define WITNESS_TX_MAX_MIN 10080.0

// hot_start (run level, set once at run start): the executor's warm_started flag (entry past segment 0), or
// prev_unfinished (the previous boot's run_state breadcrumb, loaded at start in profile_executor_firing_stats.c,
// says the last firing was not cleanly ended: an ESP reboot ends the firing with no auto-resume, and a restart
// at segment 0 never sets warm_started, so this input is what makes a restart a hot start; every set is then
// unanchored and cone adjustments stay off until the user next gives a cone status), or the run's profile is a
// live-edit working copy, or any active zone's first valid reading of the run is above WITNESS_HOT_START_C.
// first_reading_c[i] is NaN when zone i has no valid first reading yet (ignored). The caller (WP7) should
// re-evaluate on any active zone's late first valid reading, only ever upgrading false to true.
bool witness_hot_start_decide(bool warm_started, bool live_edit_copy, bool prev_unfinished,
                              const float *first_reading_c, int n);

typedef enum {
    WITNESS_ANCHOR_NA = 0,  // not a hot start: nothing to anchor, the estimate started at F = 0
    WITNESS_ANCHORED,       // hot start, this set has been anchored
    WITNESS_UNANCHORED,     // hot start, this set not yet anchored: shows "?", no correction, no learning
} witness_anchor_state_t;

witness_anchor_state_t witness_anchor_state(bool hot_start, bool set_anchored);

// True when corrections (hold or trim) and learning may be derived from this set.
bool witness_set_may_correct(witness_anchor_state_t st);

// Same-zone cone F and S with t_x minutes of missing history added at the zone's recent mean
// temperature mean_c: F += k_c(T)*t_x_h, S += k_c(T)*E_c/(R*T^2)*t_x_h. Returns false (outputs unchanged)
// for a bad cone, non-finite input, t_x_min < 0 or mean_c <= 0.
bool witness_anchor_add(int cone, double tx_min, double mean_c, double *f, double *s);

typedef enum {
    WITNESS_TX_OK = 0,        // t_x chosen, set may be anchored
    WITNESS_TX_LOOK_AGAIN,    // every cone Upright: t_x bounded only from above; stays unanchored ("Look again nearer the top")
    WITNESS_TX_CONTRADICTION, // no t_x fits all three observations
    WITNESS_TX_ORDER,         // hotter cone more bent than a cooler one (400 `order`, WITNESS_INF_ORDER)
    WITNESS_TX_BAD_INPUT,
} witness_tx_status_t;

typedef struct {
    witness_tx_status_t status;
    double tx_lo_min, tx_hi_min; // intersected interval (hi = INFINITY open), lo clamped to 0
    double tx_min;               // chosen t_x (0 unless OK)
} witness_tx_result_t;

// t_x from the sec 4.3 interval rule on the observed states at dT = d0 (the offset in use: learned
// offset, else 0): fit[i] = {cone, F, S} at the zone's recorded estimate, mean_c the zone's recent mean.
// Each state is an F interval, widened by WITNESS_OBS_WIDEN_C (lower bound reached at d0 - 1.5, upper at
// d0 + 1.5), mapped to t_x through the anchored F_c; intersected; t_x = midpoint of a two-sided interval,
// the finite end of a half-open one. An order violation (hotter cone more bent) is WITNESS_TX_ORDER.
// Degenerate case: lo = hi = 0 (the observation fits t_x = 0 only) gives t_x = 0, i.e. anchored with no missing
// history: the conservative reading.
void witness_anchor_solve(const witness_cone_fit_t fit[WITNESS_SET_CONES],
                          const witness_state_t states[WITNESS_SET_CONES], double d0, double mean_c,
                          witness_tx_result_t *out);

// ---- anchoring-only apply (sec 3.6) ----

typedef struct {
    bool anchoring_only;   // this apply anchors at least one set: it records every set in it, nothing else
    bool allow_hold_change;
    bool allow_trim;
    bool allow_learn;
    bool preview_record_first; // preview must answer "Record your cones first; this observation sets the estimate"
} witness_apply_gate_t;

// n sets (<= WITNESS_SETS_MAX); in_request[i] = set i is observed in this request; anchored[i] its flag
// before the request; drives[i] = set i drives the correction (observed this firing, or pinned, or in the
// request, sec 4.4). Not a hot start: anchoring_only false, everything allowed. Hot start: if ANY requested or
// driving set is unanchored the apply is anchoring-only (and the preview says record first). Hot start with a
// NULL array or n <= 0 fails closed (anchoring-only).
#define WITNESS_SETS_MAX 3
witness_apply_gate_t witness_apply_gate(bool hot_start, int n, const bool in_request[], const bool anchored[],
                                        const bool drives[]);

// ---- caps for zones without an anchored set (sec 3.6, 4.4) ----

// t_x to add to a capping zone's guard-cone F and S: its own anchored set's t_x, else the largest anchored
// t_x of the run. Adding t_x >= 0 only raises F, so it only tightens caps. Returns 0 when not a hot start (no
// missing history). On a hot start with nothing anchored it returns NaN: there is no basis for a cap, callers
// must refuse lengthening (the gate also refuses correction while nothing is anchored).
double witness_cap_tx_min(bool hot_start, bool zone_set_anchored, double zone_tx_min, int n_sets,
                          const bool anchored[], const double tx_min[]);

#ifdef __cplusplus
}
#endif

#endif // WITNESS_HOTSTART_H
