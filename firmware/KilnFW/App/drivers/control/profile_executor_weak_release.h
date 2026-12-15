// profile_executor_weak_release -- weak-zone "equal miss" release (docs/WITNESS_CONE_PLAN.md, "Weak-zone
// release: implementation (WP-WZ)"). Pure: no FreeRTOS, no I/O, no globals.
//
// Keep-together holds the healthy zones at the ramp lock / arrival gate while a weak zone lags. This
// module decides WHEN to stop holding (release the lagging zones for the rest of the run):
//   1. cap:         stretch ON and held_s >= the hold-back cap (stretch_max_pct of planned time; 0 % = at once).
//   2. backstop:    (EVERY mode) healthy zones' forecast guard excess E >= WZR_BACKSTOP_EXCESS_F.
//   3. equal miss:  (stretch ON only) E > 0 and E >= S, S = the weak zone's forecast shortfall (1 - firing-cone F).
// E and S come from wzr_forecast(): healthy zones forecast with witness_forecast_f; the weak zone is
// projected flat at its current reading. Evaluated every WZR_EVAL_PERIOD_S of hold-back.
#ifndef PROFILE_EXECUTOR_WEAK_RELEASE_H
#define PROFILE_EXECUTOR_WEAK_RELEASE_H

#include <stdbool.h>
#include <stdint.h>

#include "heatwork_estimator.h"
#include "witness_cone.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WZR_MAX_ZONES 3
#define WZR_MAX_SEGS 13                 // PROFILE_MAX_SEGMENTS + the trailing free-cool segment
#define WZR_EVAL_PERIOD_S 60.0f
#define WZR_ASSUMED_LAG_C 6.0f          // cone lag assumed when no cone information exists (owner 2026-12-14)
// One cone of over-fire. witness_cone's F scale: F = 0 upright, 0.5 starting, 0.7 half, 1.0 down (WITNESS_F_DOWN), so
// one whole cone of heat work is 1.0 F. The sim's "guard excess" is F_guard_end - witness_guard_limit_f(); the
// backstop fires when that reaches one full cone (1.0 F) above the guard cap.
#define WZR_BACKSTOP_EXCESS_F WITNESS_F_DOWN

typedef enum {
    WZR_NONE = 0,
    WZR_EQUAL_MISS = 1,
    WZR_BACKSTOP = 2,
    WZR_CAP = 3,
} wzr_reason_t;

typedef enum {
    WZR_SRC_OWN = 0,      // the zone's own observed cone set
    WZR_SRC_MEDIAN = 1,   // median of the observed sets
    WZR_SRC_LEARNED = 2,  // learned offset
    WZR_SRC_ASSUMED = 3,  // WZR_ASSUMED_LAG_C
} wzr_offset_src_t;

// Offset (C, > 0 = cones colder than the TC) for one zone's forecast: own observed set, else the median of
// the observed sets (obs[0..nobs-1], finite entries only), else the learned offset, else the assumed lag.
float wzr_pick_offset(bool own_ok, float own_c, const float *obs, int nobs, bool learned_ok, float learned_c,
                      wzr_offset_src_t *src_out);

typedef struct {
    bool released;        // at least one release happened this run
    wzr_reason_t reason;  // the LATEST release
    float held_s;         // sustained hold-back time since the last release (or run start)
    float since_eval_s;
    float rel_e;          // E, S at the latest release (NaN when unavailable)
    float rel_s;
    float rel_held_s;
    uint8_t rel_mask;     // every zone released so far (one-way for the run)
    uint8_t last_mask;    // zones of the LATEST release (reason, E, S and held time describe this one)
    uint8_t n_rel;        // number of release events (a later weak zone is evaluated on its own)
} wzr_state_t;

void wzr_reset(wzr_state_t *st);

// One executor tick. `held` = at least one releasable weak zone is held back this tick. Returns true when an
// evaluation is due now (call wzr_decide with fresh forecasts). cap_due: stretch ON and held_s >= cap_s.
bool wzr_advance(wzr_state_t *st, bool held, float dt_s, bool stretch_on, float cap_s);

typedef struct {
    bool stretch_on;
    float cap_s;          // hold-back cap in seconds (stretch_max_pct of planned time)
    bool e_valid;         // healthy-zone forecast available
    double e;             // healthy guard excess (clipped to >= 0 by wzr_forecast)
    bool s_valid;         // weak-zone forecast available
    double s;
} wzr_decide_in_t;

// Pure decision. NaN or invalid E: no forecast release (keep-together; only the cap can release).
// Invalid S (weak reading NaN): no equal-miss release, but the backstop still evaluates on E.
wzr_reason_t wzr_decide(const wzr_state_t *st, const wzr_decide_in_t *in);

// Records the release.
void wzr_commit(wzr_state_t *st, wzr_reason_t reason, uint8_t mask, double e, double s, bool e_valid, bool s_valid);

// ---- forecast ----
typedef struct {
    witness_cone_set_t set;
    double glim;
    bool valid;
    uint32_t key;
} wzr_cone_cache_t;

// (Re)selects the cone set over the whole planned schedule (ZONE_RAMP segments only) when the schedule key
// changed. Returns cache->valid. Falls back to invalid (no forecast) when witness_select_cone_set refuses.
bool wzr_cone_cache_refresh(wzr_cone_cache_t *c, const witness_seg_t *full, int n);

typedef struct {
    const wzr_cone_cache_t *cones;
    const witness_seg_t *seg;   // remaining schedule: seg[0] = the one in progress; ends with the free-cool segment
    int n;
    int peak_idx;
    bool dwelling;
    float peak_hold_min;        // remaining hold of the peak (dwelling) or the peak's hold (ramping)
    double dur_s;               // time from now to the end of the peak hold, for the flat projection
    int n_zones;
    bool participates[WZR_MAX_ZONES];
    bool weak[WZR_MAX_ZONES];   // lagging, held back, reading valid
    float actual_c[WZR_MAX_ZONES];
    float dt_c[WZR_MAX_ZONES];
    const heatwork_state_t *hw[WZR_MAX_ZONES];
} wzr_fc_in_t;

// E = max over healthy zones of (guard F at the end of the schedule - guard cap), clipped >= 0.
// S = max over weak zones of (1 - firing F at the end of the schedule, weak zone flat at its reading), clipped >= 0.
// *e_valid false: no healthy zone or a forecast failed. *s_valid false: no weak zone or a bad reading.
void wzr_forecast(const wzr_fc_in_t *in, double *e, bool *e_valid, double *s, bool *s_valid);

// Cone kinetics rate (F per hour) at temp_c for a cone index; 0 below HEATWORK_MIN_TEMP_C.
double wzr_k_per_h(int cone, double temp_c);

#ifdef __cplusplus
}
#endif

#endif
