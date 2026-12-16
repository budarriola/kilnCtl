// witness_tc -- "zone far from its neighbours: check its thermocouple" detection (docs/WITNESS_CONE_PLAN.md sec 7.2).
//
// Pure: no FreeRTOS, no I/O, no globals, no sentence text (the page builds the sentence, with the selected C/F unit, from the
// output). A zone whose thermocouple reads high (Type K ageing, sheath) shows cones far BEHIND its neighbours (under-fired); one that
// reads low shows them AHEAD (over-fired). The witness cannot fix this within a firing and learning it into control was measured
// harmful, so the answer is a warning. Surfacing (run summary, look answer) is WP7/WP9; this is only the decision.
#ifndef WITNESS_TC_H
#define WITNESS_TC_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WITNESS_TC_MAX_ZONES 8
// Excess over the zones' median (C) that flags a zone. Measured on the sim_witness grids (plan sec 7.2).
#define WITNESS_TC_SUSPECT_TH_C 10.0
// Decision 69 (option 1, executor parts): a zone latched as odd (BEHIND / UPRIGHT_LB, witness_record odd_mask) trims at this multiple of the
// finish rate (the peak segment's ramp rate, 60 C/h when 0) and may also grow its trim during the peak segment's ramp, not only in the hold.
#define WITNESS_TC_SLEW_MULT 2.0f
// LOW-4: ... but never faster than this absolute rate (C/h); a finish rate already above it is not slowed down.
#define WITNESS_TC_SLEW_MAX_C_HR 240.0f
// The odd zone's trim slew for a finish rate (C/h): max(rate, min(rate * WITNESS_TC_SLEW_MULT, WITNESS_TC_SLEW_MAX_C_HR)). One function for the executor,
// the forecast and the sim, so they cannot drift.
static inline float witness_tc_odd_slew_c_hr(float rate_c_hr)
{
    if (!(rate_c_hr > 0.0f)) return rate_c_hr;
    float v = rate_c_hr * WITNESS_TC_SLEW_MULT;
    if (v > WITNESS_TC_SLEW_MAX_C_HR) v = WITNESS_TC_SLEW_MAX_C_HR;
    return v > rate_c_hr ? v : rate_c_hr;
}
// A look that flags a zone BEHIND / UPRIGHT_LB that no earlier look of the firing flagged asks for another look this many minutes later.
#define WITNESS_TC_FOLLOWUP_LOOK_MIN 10
// Decision 70 (owner refinement 2026-12-16): the start-blocking "thermocouple suspect" latch is VERY lenient, because cones sit in a different
// place from the thermocouple and a big difference can be real. A zone latches BLOCK only when its BEHIND / UPRIGHT_LB excess, minus the part its
// learned offset L_z (n_z > 0, L_z > 0) already explains, is >= WITNESS_TC_BLOCK_EXCESS_C on >= WITNESS_TC_BLOCK_LOOKS accepted looks of one
// firing. Any smaller excess, or a single gross look, is a non-blocking WARN. 30 C is three times the 10 C flag threshold (the T8 grids' 20/30 C
// cells are the only ones a healthy-but-heavy zone cannot reach); two looks stop one misread cone from blocking a firing.
#define WITNESS_TC_BLOCK_EXCESS_C 30.0
#define WITNESS_TC_BLOCK_LOOKS 2
// Learned-offset flag needs at least this many firings of the flagged zone.
#define WITNESS_TC_MIN_N 2

// Reason bits per zone.
#define WITNESS_TC_REASON_BEHIND 1u         // this look's offset is >= TH above the median of the bending zones (cones behind)
#define WITNESS_TC_REASON_AHEAD 2u          // ... >= TH below the median (cones ahead); also against a lower bound of the median when a set is all-Upright
#define WITNESS_TC_REASON_UPRIGHT_LB 4u     // all-Upright set: its lower-bound offset is >= TH/2 above EVERY bending zone's offset (behind, "at least")
#define WITNESS_TC_REASON_LEARNED_BEHIND 8u // learned L_z >= TH above the median of the learned zones' L, n_z >= 2
#define WITNESS_TC_REASON_LEARNED_AHEAD 16u // ... >= TH below

// What one zone's set told THIS look (the caller marks a set only when it was observed at this apply).
typedef enum {
    WITNESS_TC_NONE = 0,   // not observed at this look
    WITNESS_TC_BENT,       // observed, at least one cone not Upright: dt = witness_inference_t.dt_new (the offset in use). An IMPLAUSIBLE (> 50 C)
                           // result is passed the same way (its dt_new, or the finite end of its interval)
    WITNESS_TC_UPRIGHT_LB, // observed, all Upright: dt = the finite lower bound dt_lo (a larger offset only makes the cones lag more)
} witness_tc_kind_t;

typedef struct {
    witness_tc_kind_t kind;
    double dt;
    bool has_learned; // the zone has learned firings (n_z > 0)
    double l_z;       // learned offset of the zone
    int n_z;          // learned firings
} witness_tc_zone_in_t;

typedef struct {
    unsigned mask;                         // bit z: zone z flagged (any reason)
    double excess_behind_c[WITNESS_TC_MAX_ZONES]; // per zone, the largest excess over the reference for the behind-side reasons (C, > 0); 0 when none
    double excess_ahead_c[WITNESS_TC_MAX_ZONES];  // the same for the ahead-side reasons
    unsigned reason[WITNESS_TC_MAX_ZONES]; // WITNESS_TC_REASON_* bits per zone
    bool zones_differ;                     // no zone can be named: two bending zones differ by >= TH (a median of two is no reference), or half or more of the
                                           // observed zones are flagged (an even split: {0,0,20,20}); every per-zone flag of that look is withdrawn
    double differ_c;                       // the spread (C, >= TH) when zones_differ
} witness_tc_out_t;

// Median of v[0..n) (mean of the middle two when n is even); NaN for n <= 0 or n > WITNESS_TC_MAX_ZONES.
double witness_tc_median(const double *v, int n);

// n zones (clamped to WITNESS_TC_MAX_ZONES); th_c = flag threshold (callers pass WITNESS_TC_SUSPECT_TH_C). Always fills *out.
// Non-finite inputs are ignored; a threshold that is not > 0 (or NaN) flags nothing. A zone is compared with the median of ALL bending zones, itself included, and only with at least
// three of them: with three, a low reader is the odd one out, not its two healthy neighbours.
void witness_tc_suspect(const witness_tc_zone_in_t *z, int n, double th_c, witness_tc_out_t *out);

// Decision 68 (e2): zone z drives at its lower bound this look: UPRIGHT_LB, and false when zones_differ.
bool witness_tc_lb_driver(const witness_tc_out_t *o, int z);
// Decision 68 (M1): zone z is flagged AHEAD at this look (false when zones_differ): the solve never raises it.
bool witness_tc_ahead(const witness_tc_out_t *o, int z);
// Decision 68 (min2) INPUT RULE: the *o used by the three helpers above and by witness_tc_step_lag must come from a witness_tc_suspect call whose inputs carry NO
// learned data (has_learned = false, n_z = 0: the zero-initialised struct), and its excess_* must never include a learned excess (the learned reasons never
// latch, drive or widen). The WP7 caller evaluates it before the solve, once per look.
// Decision 68 (min2): bit z set when zone z is flagged BEHIND or UPRIGHT_LB; AHEAD and learned reasons never; 0 when zones_differ.
unsigned witness_tc_behind_mask(const witness_tc_out_t *o);
// Decision 68 (d): true when zone z is flagged BEHIND, AHEAD or UPRIGHT_LB at this look (not zones_differ); *lag_c = max(excess_behind, excess_ahead).
bool witness_tc_step_lag(const witness_tc_out_t *o, int z, double *lag_c);

#ifdef __cplusplus
}
#endif
#endif
