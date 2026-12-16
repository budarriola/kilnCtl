// witness_record -- the executor-side witness record of one firing (docs/WITNESS_CONE_PLAN.md sec 7, WP7a).
//
// Pure: no FreeRTOS, no I/O, no globals, no allocation. The executor keeps one witness_record_t in s_exec (PSRAM) and
// calls these under s_exec.lock. The functions implement the CALLER DUTIES the witness_cone.c core expects (decisions 46, 49,
// 52, 55, 56, 62; sim_witness.c exercises the same duties):
//   - record the widened interval of every non-look-again observation per zone and call witness_infer_firing over them;
//   - copy dt_cap to has_dt_cap/dt_cap on every observed zone (a look-again keeps the earlier cap);
//   - scheduled_dwell_min = the profile's scheduled hold;
//   - set has_learned from n_z > 0;
//   - at most ONE learned-offset-only solve per firing, learned_start true on that solve only;
//   - restart a zone's intervals on replaced_prev; commit the cap and the restart only with an accepted apply.
#ifndef WITNESS_RECORD_H
#define WITNESS_RECORD_H

#include <stdbool.h>
#include <stdint.h>

#include "witness_cone.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WITNESS_REC_ZONES 4         // >= THERMO_CHANNEL_COUNT (asserted by the executor)
#define WITNESS_REC_MAX_INTERVALS 16 // widened intervals kept per zone per firing
#define WITNESS_REC_SEG_NONE 0xFF

typedef struct {
    bool placed;       // a set is placed on this zone
    bool observed;     // observed (non-look-again) this firing
    bool has_cap;      // dt_cap valid (decision 52)
    bool l_updated;    // learned at least once this firing (n_z counts firings that learned)
    double dt_use;     // offset in use
    double cap;        // cautious offset (witness_inference_t.dt_cap)
    double lz0;        // learned offset at run start (or setup)
    uint8_t nint;      // recorded intervals
    uint8_t nrepl;     // replaced_prev count this firing
    double lo[WITNESS_REC_MAX_INTERVALS];
    double hi[WITNESS_REC_MAX_INTERVALS];
} witness_rec_zone_t;

typedef struct {
    bool setup;                 // witness_seg set (sets placed)
    uint8_t witness_seg;        // WITNESS_REC_SEG_NONE when none
    bool hot_start;             // set at run start, only ever upgraded false -> true
    bool pre_done;              // the single learned-start solve of the firing has been taken
    int scheduled_dwell_min;    // decision 49: the profile's scheduled peak hold
    int added_min;              // lengthening minutes spent this firing (headroom = WITNESS_FIRING_ADD_MAX_MIN - added)
    uint16_t seq;               // bumped on every committed change
    float first_reading_c[WITNESS_REC_ZONES]; // NaN until the zone's first valid reading (hot start re-evaluation)
    witness_rec_zone_t z[WITNESS_REC_ZONES];
} witness_record_t;

// Small copy for callers (no intervals): the executor snapshot / HTTP side.
typedef struct {
    bool setup, hot_start, pre_done;
    uint8_t witness_seg;
    uint16_t seq;
    int16_t scheduled_dwell_min, added_min, headroom_min;
    struct {
        bool placed, observed, has_cap;
        uint8_t nint, nrepl;
        float dt_use, cap, lz0;
    } z[WITNESS_REC_ZONES];
} witness_rec_snap_t;

// Run start: everything cleared, witness_seg NONE, first readings NaN, hot_start as given.
void witness_rec_reset(witness_record_t *r, bool hot_start);

// Re-evaluate hot start (only ever upgrades false -> true). first_reading_c[] is merged into the record (NaN ignored,
// a zone's first valid reading is kept). Returns the new hot_start.
bool witness_rec_hot_start_update(witness_record_t *r, bool warm_started, bool live_edit_copy, bool prev_unfinished,
                                  const float first_reading_c[WITNESS_REC_ZONES]);

// Setup / re-setup: freezes witness_seg and scheduled_dwell_min; zones in placed_mask keep their observations, a zone no
// longer placed is cleared. lz0[] = learned offsets (C) at this setup for zones whose lz0 starts (a zone that already has
// observations keeps its lz0). Bumps seq.
void witness_rec_setup(witness_record_t *r, uint8_t witness_seg, int scheduled_dwell_min, uint8_t placed_mask,
                       const double lz0[WITNESS_REC_ZONES]);

// Remaining firing headroom: WITNESS_FIRING_ADD_MAX_MIN - added (>= 0).
int witness_rec_headroom_min(const witness_record_t *r);
// Spend lengthening minutes of an accepted apply (ignored when <= 0).
void witness_rec_note_added(witness_record_t *r, int added_min);

// Decision 62: true ONCE per firing, on the learned-offset-only solve at the start of the peak segment: not yet taken, not hot
// start, not dwelling, current segment == witness_seg, and some placed zone is learned. Marks it taken.
bool witness_rec_take_learned_start(witness_record_t *r, bool any_placed_learned, bool dwelling, int seg_idx);

// Inference of one zone's observation over this firing's recorded intervals; mutates nothing (a refused look commits nothing).
// d0 = the offset in use (dt_use once observed, else l_cur, the zone's learned offset now).
void witness_rec_infer(const witness_record_t *r, int zone, const witness_cone_fit_t fit[WITNESS_SET_CONES],
                       const witness_state_t states[WITNESS_SET_CONES], double l_cur, witness_inference_t *out);

// Commit an ACCEPTED observation of `zone`: offset in use; for a non-look-again one the cap (has_dt_cap/dt_cap), the
// observed flag and the interval; after replaced_prev the zone's intervals restart from this look. Returns the learning target
// D over the recorded intervals (witness_learn_target_from_intervals), NaN for a look-again (witness_learn_step then changes
// nothing). *first_update (optional) = first learning update of the zone this firing, and marks it. Bumps seq.
double witness_rec_commit(witness_record_t *r, int zone, const witness_inference_t *inf, bool *first_update);

// The record's contribution to one witness_zone_in_t: has_dt_cap/dt_cap, has_learned/l_z, dt_in_use, observed. `requested`
// = the zone is in this request and has a set; `inf` is this request's inference of it (NULL when not requested): its
// non-look-again cap and offset in use apply for THIS solve before the commit. n_z = learned firings of the zone.
void witness_rec_zone_input(const witness_record_t *r, int zone, bool requested, const witness_inference_t *inf, int n_z,
                            double l_z, witness_zone_in_t *out);

// witness_solve_in_t fields the record owns: witness_seg, scheduled_dwell_min, headroom_min, and learned_start (as given).
void witness_rec_solve_fill(const witness_record_t *r, bool learned_start, witness_solve_in_t *out);

void witness_rec_snapshot(const witness_record_t *r, witness_rec_snap_t *out);

#ifdef __cplusplus
}
#endif
#endif // WITNESS_RECORD_H
