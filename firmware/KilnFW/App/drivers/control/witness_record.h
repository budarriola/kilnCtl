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
// Deferred to WP7b (plan WP7 row): anchoring (anchored flag, t_x, anchoring commit), pinned zone, net_min, cone-set generation.
#ifndef WITNESS_RECORD_H
#define WITNESS_RECORD_H

#include <stdbool.h>
#include <stdint.h>

#include "witness_cone.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WITNESS_REC_ZONES 4         // >= THERMO_CHANNEL_COUNT (static-asserted in profile_executor_start.c)
#define WITNESS_REC_MAX_INTERVALS 16 // widened intervals kept per zone per firing (full: the OLDEST is dropped; sim_witness.c ignores the newest, plan 7.1)
#define WITNESS_REC_SEG_NONE 0xFF

typedef struct {
    bool placed;       // a set is placed on this zone
    bool observed;     // observed (non-look-again) this firing
    bool has_cap;      // dt_cap valid (decision 52)
    bool l_updated;    // learned at least once this firing (n_z counts firings that learned); kept across unplace/re-place (L2)
    bool lz0_set;      // lz0 was taken this firing; kept across unplace/re-place (L2)
    double dt_use;     // offset in use
    double cap;        // cautious offset (witness_inference_t.dt_cap)
    double lz0;        // learned offset at run start (or first setup of the zone)
    uint8_t nint;      // recorded intervals
    uint8_t nrepl;     // replaced_prev count this firing
    uint16_t zseq;     // bumped on this zone's commit (infer/commit token)
    double lo[WITNESS_REC_MAX_INTERVALS];
    double hi[WITNESS_REC_MAX_INTERVALS];
} witness_rec_zone_t;

typedef struct {
    bool setup;                 // witness_seg set (sets placed)
    uint8_t witness_seg;        // WITNESS_REC_SEG_NONE when none; frozen at the first setup
    bool hot_start;             // set at run start, only ever upgraded false -> true, and only before setup / the first observation
    bool pre_done;              // the single learned-start solve of the firing has been taken
    bool learned_token;         // the one-shot learned-start token (set by take, consumed by solve_fill)
    int scheduled_dwell_min;    // decision 49: the profile's scheduled peak hold; frozen at the first setup
    int added_min;              // lengthening minutes spent this firing (headroom = WITNESS_FIRING_ADD_MAX_MIN - added)
    uint16_t seq;               // bumped on every committed change (snapshot / staleness for the route)
    uint8_t run_id;             // passed to reset by the executor (random per-boot seed, +1 per run): top byte of every token
    uint8_t gen;                // bumped by setup only: structural byte of the infer/commit token
    bool origin_valid;          // the ORIGIN profile's peak was captured at the RUNNING commit
    uint16_t origin_peak_dwell_min; // the ORIGIN profile's peak hold (scheduled hold, decision 49)
    float origin_peak_target_c;     // the ORIGIN profile's peak target (identifies the peak across live edits that insert / delete segments)
    uint8_t setup_refusal;      // WITNESS_SETUP_* of the last refused setup (0 = none)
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

// Run start (run_id: the executor's per-boot random seed, +1 per run; the module keeps no globals): everything cleared, witness_seg NONE, first readings NaN, hot_start as given.
void witness_rec_reset(witness_record_t *r, bool hot_start, uint8_t run_id);

// Re-evaluate hot start. first_reading_c[] is merged into the record (NaN ignored, a zone's first valid reading is kept). It only
// ever upgrades false -> true, and only before setup and before any observation (L3: after that the sets are recorded against a
// cold estimate and flipping would invalidate them). Returns the current hot_start.
bool witness_rec_hot_start_update(witness_record_t *r, bool warm_started, bool live_edit_copy, bool prev_unfinished,
                                  const float first_reading_c[WITNESS_REC_ZONES]);

enum { WITNESS_SETUP_OK = 0, WITNESS_SETUP_NO_ORIGIN = 1, WITNESS_SETUP_PEAK_CHANGED = 2, WITNESS_SETUP_SEG_CHANGED = 3 };

// Capture the ORIGIN profile's PEAK hold and target (profile_peak_segment_index() of the stored origin slot, before any working-copy
// pickup). Called once at the RUNNING commit. Live edits may insert or delete segments before the peak, so the peak is identified by
// its target, never by its index.
void witness_rec_set_origin_peak(witness_record_t *r, int dwell_min, float target_c);

// Setup / re-setup. The FIRST setup freezes witness_seg and scheduled_dwell_min (= the captured ORIGIN peak hold; the caller cannot name
// it) and seeds added_min = max(0, working_dwell_min - scheduled) (HIGH 2; sim_witness.c does the same). It is refused (false,
// setup_refusal set, nothing changes) when no origin was captured (NO_ORIGIN), or when the working copy's segment at witness_seg is not
// its peak or its target no longer matches the captured origin peak target (PEAK_CHANGED; working_is_peak / working_target_c come
// from the working copy). A re-setup (Change sets) may only change which zones carry a set: a different witness_seg is refused
// (SEG_CHANGED), the frozen hold and added_min are kept; the working_* arguments are ignored. Zones in placed_mask keep their
// observations; a zone no longer placed loses them but keeps lz0 and l_updated for a later re-place within the firing (L2).
// lz0[] = learned offsets (C) for a zone whose lz0 starts. Bumps seq and gen (gen is bumped ONLY here).
// TODO(tcmin2): decision 49 at hold 0 -- when witness_solve_in_t gains a has_scheduled flag, set it from r->setup in solve_fill.
bool witness_rec_setup(witness_record_t *r, uint8_t witness_seg, int working_dwell_min, float working_target_c, bool working_is_peak,
                       uint8_t placed_mask,
                       const double lz0[WITNESS_REC_ZONES]);

// Remaining firing headroom: WITNESS_FIRING_ADD_MAX_MIN - added (>= 0).
int witness_rec_headroom_min(const witness_record_t *r);
// Spend lengthening minutes of an accepted apply (ignored when <= 0).
void witness_rec_note_added(witness_record_t *r, int added_min);

// Decision 62: true ONCE per firing, on the learned-offset-only solve at the start of the peak segment: set up, not yet taken, not hot
// start, not dwelling, current segment == witness_seg, some placed zone learned, and NO zone observed yet (M3). Marks it taken and
// sets the one-shot token; witness_rec_solve_fill hands it to exactly one solve input (learned_start) and clears it.
bool witness_rec_take_learned_start(witness_record_t *r, bool any_placed_learned, bool dwelling, int seg_idx);

// Inference of one zone's observation over this firing's recorded intervals; mutates nothing (a refused look commits nothing).
// d0 = the offset in use (dt_use once observed, else l_cur, the zone's learned offset now). *token (optional) = the zone's commit
// token (run_id << 24 | gen << 16 | zone seq); witness_rec_commit refuses a stale one (M4). A commit of ANOTHER zone does not invalidate it, so a
// multi-zone request can infer every zone and then commit each.
void witness_rec_infer(const witness_record_t *r, int zone, const witness_cone_fit_t fit[WITNESS_SET_CONES],
                       const witness_state_t states[WITNESS_SET_CONES], double l_cur, witness_inference_t *out, uint32_t *token);

// Commit an ACCEPTED observation of `zone`: offset in use; for a non-look-again one the cap (has_dt_cap/dt_cap), the
// observed flag and the interval; after replaced_prev the zone's intervals restart from this look. Returns false (nothing stored)
// when the zone has no placed set, inf->status != WITNESS_INF_OK (so no refused/NaN interval is ever stored), or `token` is stale
// (the record changed since the infer). *learn_target (optional) = the learning target D over the recorded intervals, NaN for a
// look-again (witness_learn_step then changes nothing); *first_update (optional) = first learning update of the zone this firing.
// Bumps seq and the zone's seq.
bool witness_rec_commit(witness_record_t *r, int zone, const witness_inference_t *inf, uint32_t token, double *learn_target,
                        bool *first_update);

// The record's contribution to one witness_zone_in_t: has_dt_cap/dt_cap, has_learned/l_z, dt_in_use, observed. `requested`
// = the zone is in this request and has a set; `inf` is this request's inference of it (NULL when not requested): its
// non-look-again cap and offset in use apply for THIS solve before the commit. n_z = learned firings of the zone.
void witness_rec_zone_input(const witness_record_t *r, int zone, bool requested, const witness_inference_t *inf, int n_z,
                            double l_z, witness_zone_in_t *out);

// Call ONLY for the solve whose result is being applied: it CONSUMES the learned-start token (the next fill gets false).
// witness_solve_in_t fields the record owns: witness_seg, scheduled_dwell_min, headroom_min, and learned_start = the one-shot
// token (consumed here: the next fill gets false).
void witness_rec_solve_fill(witness_record_t *r, witness_solve_in_t *out);

void witness_rec_snapshot(const witness_record_t *r, witness_rec_snap_t *out);

#ifdef __cplusplus
}
#endif
#endif // WITNESS_RECORD_H
