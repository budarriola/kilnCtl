// profile_executor_weak_release -- weak-zone / lead-zone decisions while a lagging zone holds the schedule
// (docs/WITNESS_CONE.md, "Weak-zone release: implementation (WP-WZ)"; docs/sim/WEAKTOP_STUDY.md for the rule that ends the heating).
// Pure: no FreeRTOS, no I/O, no globals.
//
// Keep-together holds the healthy zones at the ramp lock / arrival gate while a weak zone lags. This module decides WHEN that stops.
// Heat work is the firing cone's F, compared on the CONE scale (one cone = ln F between a cone's chart point and the next hotter
// cone's, wzr_cone_cache_t::ln_per_cone) against the PLANNED heat work of the schedule (f_plan: a zone that follows the whole
// schedule exactly, at the same cone offset). Heating is taken as stopped NOW (the free-cool coast is the schedule's, as in
// wzr_build_schedule):
//   E = lead excess (cones) = the hottest healthy zone's heat work (plus its coast) over f_plan.
//   S = shortfall (cones)   = f_plan over the weakest lagging zone's heat work.
//   1. cap:        stretch ON and held_s >= the hold-back cap (stretch_max_pct of planned time; 0 % = at once): the weak zones are
//                  released and the schedule runs on.
//   2. lead cap:   E >= WZR_BACKSTOP_EXCESS_CONE: the heating ends, whatever the shortfall.
//   3. equal miss: E >= 0 and E >= S: the heating ends. Never while the leads are short (E < 0).
//   4. HOLDCAP: no lead exists (every zone is or was a laggard: after a cap release the others became laggards in turn) and no programmed cool follows: E is the hottest laggard's excess (coast included)
//                  and ONLY the lead cap (2.) judges it, never the equal miss. Without it the hold ran on to its time end with the hottest zone up to +0.77 cone (docs/sim/HOLDCAP_STUDY.md).
// "The heating ends" = the executor finishes the current ramp/dwell at once and goes on to the cool-down ("finishes short", no trip).
// Evaluated every WZR_EVAL_PERIOD_S of hold-back, and every tick once E is within WZR_NEAR_CONE of the cap or of the shortfall (wzr_state_t::near_eval).
// The rule judges the heating segments and the plan tail (segments within WZR_PLAN_TAIL_C of the peak); it never acts in a later programmed cool-down.
// A zone with a held (last trusted) reading, or riding through a thermocouple fault, is no evidence: it is no lead, no laggard, no candidate.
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
// Lead excess (cones) at which the heating ends whatever the laggard's shortfall (coordinator ruling 2026-12-20; the owner's band is 0.35).
#define WZR_BACKSTOP_EXCESS_CONE 0.30
// Lead back-off (coordinator ruling 2026-12-20, the only place this number lives): while a lagging zone holds the schedule, a zone
// reading more than this above the lowest valid controlling reading is controlled to that lowest reading + this (never above its own
// setpoint). C.
#define WZR_LEAD_BACKOFF_C 10.0f
// The back-off acts only while the schedule's commanded temperature is within this of the plan's highest setpoint (coordinator ruling 2026-12-21: lower down it saves
// no heat work and starves the laggard of coupled heat). An active offset releases at WZR_LEAD_RELEASE_C_PER_S when the schedule leaves the span. C.
#define WZR_BACKOFF_NEAR_PEAK_C 100.0f
#define WZR_G1_DEFER_MAX_S 21600.0f    /* a laggard the rule manages is not judged by guard 1 for at most this long (continuous, per zone); then never again in the run */
#define WZR_BACKOFF_GRACE_S 60.0f      /* an engaged back-off ends only after this long without a held-back candidate */
#define WZR_NEAR_CONE 0.10              /* E this near the cap or the shortfall: judge every executor tick instead of every WZR_EVAL_PERIOD_S */
#define WZR_ARM_HELD_S 300.0f           /* the post-hold judging arms only after this much real hold-back (or a release): a brief ramp-corner lag never arms it */
#define WZR_LEAD_RELEASE_C_PER_S (3.0f / 60.0f) /* the back-off offset returns to 0 at 3 C/min */
// A segment after the peak is part of the plan (it still heats) when its target is within this of the peak target. C.
#define WZR_PLAN_TAIL_C 100.0f
// Per-zone coast: the heat work a zone still adds after heat-off while it cools (wzr_coast_f) is added to that zone's F before E is taken. This small floor stays on top
// (tube sheath overshoot and anything the exponential cool-down model misses), so a lead excess of 0.30 means 0.30 at the end of the cool-down.
#define WZR_COAST_CONE 0.02
#define WZR_COOL_TAU_DEFAULT_S 7200.0f  /* cool-down time constant when the zone has no stored model: the value that centres the forecast error on the sim tube plant (docs/sim/WEAKTOP_STUDY.md 8.2) */
#define WZR_COOL_TAU_FRAC 0.2f          /* the stored tau is the HEATING plant constant; the cool-down constant of the sim plant measured about this fraction of it (8.2) */
#define WZR_COOL_TRAIL_DEFAULT_S 300.0f /* how long a zone trails a falling setpoint when it has no stored dead time (endrule2: measured on the sim tube plant, docs/sim/ENDRULE2_STUDY.md) */
#define WZR_COOL_TRAIL_LAG_MUL 3.0     /* a zone trails a falling setpoint by about this many dead times (endrule2, measured on the sim tube plant) */
#define WZR_COOL_TRAIL_MAX_C 40.0      /* the setpoint falls at most this far during the trail (limits the trail time on a fast cool) */
#define WZR_COOL_NODE_C 25.0            /* node spacing of the closed-form cool work (ln k linear between nodes) */
#define WZR_COOL_TAU_MIN_S 60.0f        /* sanity floor for a stored tau (s); the stored plant tau is the best estimate of the cool-down time constant */
#define WZR_COOL_AMBIENT_C 20.0f
// Shortfall / excess reported when a heat work is zero (cones).
#define WZR_CONE_CLAMP 99.0

typedef enum {
    WZR_NONE = 0,
    WZR_EQUAL_MISS = 1,   // the heating ended: E >= S, E >= 0
    WZR_BACKSTOP = 2,     // the heating ended: E >= WZR_BACKSTOP_EXCESS_CONE
    WZR_CAP = 3,          // the weak zones were released
    WZR_J7_END = 5,       // onezone1a: guard 1's stall on a one-zone kiln ended the firing (not a fault) because the safety thermocouple (J7) agrees; rel_e = zone C, rel_s = J7 C
    WZR_PLATEAU_END = 6,  // G4CLIMB: a zone that heated normally sat on its plateau at full power (guard 4 below the band, or guard 1 with a live current sensor) and the firing ended finished short, not a fault; rel_e = zone C
    WZR_HEATWORK_END = 7, // STALLEND: the ramp was held by the ramp lock at full duty with no zone climbing, and every driving zone already had the heat work of its cone: finished short, not a fault; rel_e = zone C
    WZR_OVERFIRE_END = 8, // LEADBACK M2: after a deferred verdict a driving zone already had 0.30 cone more heat work than the plan while the firing waited for another zone: finished short, not a fault; rel_e = zone C
    WZR_SLOW_END = 9,     // LEADBACK M2: after a deferred verdict the slowest zone still needed more than 24 h from the 12 h point on: the kiln climbs too slowly to finish within a day, finished short, not a fault; rel_e = zone C
    WZR_TCLOST_END = 10,  // TCTWO-ALONE: all other driving zones lost their thermocouple and the zone that works could not reach the peak: finished short, not a fault; last_mask = the lost zones, rel_e = the working zone's reading C
    WZR_GLAZE_END = 11,   // GLAZEHOLD-G1: past the program's highest peak, in a programmed fall or hold below it, guard 1 or 2 stopped a zone that provably carried current (no stuck relay, no frozen reading seen): the hold after the peak was cut short, finished short, not a fault; rel_e = zone C
    WZR_LIMIT_END = 12,   // TIMELIMIT: the firing reached the longest-firing limit (profile_executor_run_limit.h), finished short, not a fault; names no zone, no element
    WZR_LIMIT_COOL_END = 13, // TIMELIMIT review: the same limit, reached in the programmed cooling after the peak: every driving zone had been at the peak and missed no target, only the cooling part was cut short
    WZR_DRIFT_END = 4,    // finshort: guard 4's below-band drift check ended the firing (not a fault) on a zone the schedule had outrun after a release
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
    bool released;        // at least one release / finish happened this run
    wzr_reason_t reason;  // the LATEST release
    float held_s;         // sustained hold-back time since the last release (or run start)
    float since_eval_s;
    float rel_e;          // E, S at the latest release (NaN when unavailable), cones
    float rel_s;
    float rel_held_s;
    uint8_t rel_mask;     // every zone released so far (one-way for the run)
    uint8_t last_mask;    // zones of the LATEST release (reason, E, S and held time describe this one)
    uint8_t end_z1;       // NOCTHOT M1: zone + 1 of the zone that really tripped a plateau or stall end (0 = none); rel_e is that zone's reading. last_mask may name more zones (the elements to check)
    uint8_t n_rel;        // number of release events (a later weak zone is evaluated on its own)
    int16_t short_c[WZR_MAX_ZONES]; // WZNOTE (display only, nothing in control reads it): each released zone's shortfall at its release = commanded setpoint minus the reading the dashboard shows (actual_c less the lag lead), whole C, clamped >= 0; valid where rel_mask has the bit
    uint16_t held_min_z[WZR_MAX_ZONES]; // WZNOTE (display only): how long the firing had been waiting (the shared hold-back clock since the last release) when it released the zone, whole minutes (saturating)
    bool near_eval;       // the last evaluation had E within WZR_NEAR_CONE of the cap or of S: judge every tick
} wzr_state_t;

void wzr_reset(wzr_state_t *st);

// One executor tick. `held` = at least one releasable weak zone is held back this tick. Returns true when an
// evaluation is due now (call wzr_decide with fresh forecasts). cap_due: stretch ON and held_s >= cap_s.
bool wzr_advance(wzr_state_t *st, bool held, float dt_s, bool stretch_on, float cap_s);

typedef struct {
    bool stretch_on;
    float cap_s;          // hold-back cap in seconds (stretch_max_pct of planned time)
    bool e_lag_only;      // HOLDCAP: E is the hottest laggard's (no lead exists): the equal miss is off, the lead cap stays
    bool e_valid;         // lead zones' heat work available
    double e;             // lead excess over the plan, cones (signed)
    bool s_valid;         // weak-zone heat work available
    double s;             // shortfall, cones (>= 0)
} wzr_decide_in_t;

// Pure decision (see the header). Invalid or negative E: no end (keep-together; only the cap can release).
// Invalid S (weak reading NaN): no equal-miss end, but the lead cap still evaluates on E.
wzr_reason_t wzr_decide(const wzr_state_t *st, const wzr_decide_in_t *in);

// Records the release.
void wzr_commit(wzr_state_t *st, wzr_reason_t reason, uint8_t mask, double e, double s, bool e_valid, bool s_valid);
// WZNOTE: records zone zi's shortfall in C at its release (NaN or negative: 0).
void wzr_record_short(wzr_state_t *st, uint8_t zi, float short_c);

// ---- forecast ----
typedef struct {
    witness_cone_set_t set;
    double glim;
    bool valid;
    uint32_t key;
    double f_plan;        // the firing cone's F after a zone follows the whole schedule at dt_c (NaN: unavailable)
    double ln_per_cone;   // ln F of the firing cone between its chart point and the next hotter cone's (> 0), 0 when unavailable
    float dt_c;           // the offset f_plan was computed for (zone 0's)
    double f_plan_z[WZR_MAX_ZONES]; // the plan heat work at each zone's own offset (witness own / learned offset, else the assumed lag)
    float dt_z[WZR_MAX_ZONES];
    double f_hold_z[WZR_MAX_ZONES]; // peakfix part H: the plan heat work at each zone's offset to the END OF THE PEAK HOLD (no tail beyond it; NaN: unavailable)
} wzr_cone_cache_t;

// (Re)selects the cone set over the whole planned schedule (ZONE_RAMP segments only) and f_plan / ln_per_cone when the schedule key
// or dt_c changed. Returns cache->valid (the cone set); f_plan / ln_per_cone may still be unavailable (the decision then keeps holding).
bool wzr_cone_cache_refresh(wzr_cone_cache_t *c, const witness_seg_t *full, int n, float dt_c);
// The same with one offset per zone (a zone following the plan has the plan's heat work at ITS cone offset, so E and S compare like with like).
bool wzr_cone_cache_refresh_z(wzr_cone_cache_t *c, const witness_seg_t *full, int n, const float dt_z[WZR_MAX_ZONES]);

#define WZR_HOLD_SEGS 6 /* programmed holds after the end that the forecast lists (more are merged into the last) */

typedef struct {
    const wzr_cone_cache_t *cones;
    int n_zones;
    bool participates[WZR_MAX_ZONES];
    bool weak[WZR_MAX_ZONES];   // lagging, held back, reading valid
    bool healthy;               // candseen: a participating zone that is not weak exists (the caller sets it): only then is a soft zone's catch valid (every zone weak and a cool after the peak: the lead excess is the hottest laggard's on purpose, endrule4)
    uint8_t soft_mask;          // candseen: bit z = zone z is weak only because it was a hold-back candidate earlier in the run (not released): it counts as a laggard while it is still short of the plan and as a lead once its heat work has reached the plan
    float dt_c[WZR_MAX_ZONES];
    float reading_c[WZR_MAX_ZONES]; // controller reading (NaN: no coast forecast for the zone)
    float cool_tau_s[WZR_MAX_ZONES]; // the zone's plant time constant (<= 0: default)
    float cool_lag_s[WZR_MAX_ZONES]; // the zone's stored dead time (<= 0: WZR_COOL_TRAIL_DEFAULT_S): how long it trails a falling setpoint
    const heatwork_state_t *hw[WZR_MAX_ZONES];
    bool cool_thru;          // a rate-controlled cool follows the plan tail: the forecast runs through it instead of a natural coast
    float cool_rate_c_hr;    // the programmed cool's rate
    float cool_floor_c;      // wzr_cool_end_c: temperature below which heat work is no longer counted
    int n_hold;              // programmed holds that still run after the end (the tail segments after the current one, a blocking relay/IO dwell before the cool/coast): MED-2, the end rule never skips them
    float hold_seg_c[WZR_HOLD_SEGS];   // each hold's programmed target
    float hold_seg_min[WZR_HOLD_SEGS]; // and its minutes
    float cool_from_c;       // the programmed cool starts no hotter than this (the last tail segment still to run after the end; 1e9: none)
    float hold_cap_c;        // the end's shared target: the zone holds at the least of its reading, the hold's target and this
} wzr_fc_in_t;
// candseen: the zones (bit z) the last wzr_forecast found caught up (soft_mask zones whose heat work had reached the plan): the caller drops them from its remembered laggards, so they stay leads (a zone re-enters only as a new sustained hold-back candidate: the hysteresis).
uint8_t wzr_forecast_caught_mask(void);
// HOLDCAP: true when the last wzr_forecast had no lead (every participating zone weak, no programmed cool) and E is the hottest laggard's excess: only the lead cap (WZR_BACKSTOP) may act on it, never the equal miss.
bool wzr_forecast_lag_lead(void);
// The weak zones (bit z) whose heat work in the last wzr_forecast was still short of the plan. A lag-only end names (and releases) only these: a laggard that has reached the plan did not fail to keep up.
uint8_t wzr_forecast_short_mask(void);

// peakfix part H: true when zone zi's heat work (hw, the firing cone, moved to the zone's cone offset like E and S) has reached frac of the plan's heat work to the end of the peak hold.
// False when the cache is invalid, the plan or the zone's heat work is unavailable (the time end then rules).
bool wzr_hold_work_reached(const wzr_cone_cache_t *c, int zi, const heatwork_state_t *hw, double frac);

// Plan and forecast through a programmed cool (endrule2): the heat work stops at the end of the first falling segment after the plan tail, but not below peak - this.
// Both the plan side (wzr_cone_cache_refresh_z) and every zone's forecast (wzr_cool_work_f) stop at wzr_cool_end_c, so a later hold or reheat is common to all zones.
#define WZR_COOL_FLOOR_BELOW_PEAK_C 150.0f
// Heat work (F, k-hours) of a controlled cool from t0_c down to floor_c at rate_c_hr, at a cone offset dt_c (the reading is hotter than the cone temperature by dt_c).
float wzr_cool_end_c(float peak_c, float cool_target_c); // where the plan's cool stops counting
double wzr_cool_work_f(int cone, double t0_c, double rate_c_hr, double floor_c, double dt_c);
// The heat work a zone adds through the programmed cool, as the rule forecasts it: the larger of the work at the programmed rate (the zone stays near its reading for the trail time, 3 x the zone's stored
// dead time ff_dead_time_s, wzr_cool_trail_s, then follows the cool down from the reading) and the trail work plus the zone's free coast (wzr_coast_f): a zone cannot cool faster than its own coast and trails a falling setpoint first (MED-3 margin).
double wzr_cool_forecast_f(int cone, double reading_c, double rate_c_hr, double floor_c, double dt_c, double tau_s, double lag_s);
double wzr_cool_trail_s(double lag_s); // how long a zone trails a falling setpoint (its stored dead time; WZR_COOL_TRAIL_DEFAULT_S when none), seconds
// The heat work of holding at hold_c for hold_min minutes (a blocking relay/IO dwell), at the cone offset dt_c.
double wzr_hold_work_f(int cone, double hold_c, double dt_c, double hold_min);

// E = (the hottest non-weak zone's firing-cone F plus its coast) over the plan, cones, signed; -WZR_CONE_CLAMP for a zero heat work.
// S = the largest shortfall of a weak zone, cones, clipped >= 0 (WZR_CONE_CLAMP for a zero heat work).
// *e_valid false: no healthy zone or no plan. *s_valid false: no weak zone or a bad heat work.
void wzr_forecast(const wzr_fc_in_t *in, double *e, bool *e_valid, double *s, bool *s_valid);

// F (hours at the cone's reference) a zone at reading_c adds after heat-off while it cools exponentially to ambient with time constant tau_s:
// k(T0)/(gamma*R) with R = (T0 - ambient)/tau and gamma = d ln k / dT. 0 when unavailable.
double wzr_coast_f(int cone, double reading_c, double tau_s);

// ln F per cone of `firing` (its chart point to the next hotter cone's on the 60 C/h reference ramp): the unit E and S are counted in. 0 when unavailable.
double wzr_ln_per_cone(int firing, int guard);

// Cone kinetics rate (F per hour) at temp_c for a cone index; 0 below HEATWORK_MIN_TEMP_C.
double wzr_k_per_h(int cone, double temp_c);

#ifdef __cplusplus
}
#endif

#endif
