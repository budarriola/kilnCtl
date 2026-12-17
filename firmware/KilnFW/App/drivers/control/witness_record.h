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
// WP7b adds: anchoring (anchored flag, t_x, the anchoring commit, which sets observed), the pinned zone, net_min and the frozen
// cone set with the live-edit generation it was computed for.
#ifndef WITNESS_RECORD_H
#define WITNESS_RECORD_H

#include <stdbool.h>
#include <stdint.h>

#include "witness_cone.h"
#include "witness_tc.h"
#include "witness_trim.h"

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
    bool anchored;     // WP7b: hot-start anchoring done (witness_anchor_solve accepted)
    float tx_min;      // WP7b: the anchored t_x in minutes (valid when anchored)
    double dt_use;     // offset in use
    double cap;        // cautious offset (witness_inference_t.dt_cap)
    double lz0;        // learned offset at run start (or first setup of the zone)
    uint8_t nint;      // recorded intervals
    uint8_t nrepl;     // replaced_prev count this firing
    uint16_t zseq;     // bumped on this zone's commit (infer/commit token)
    double lo[WITNESS_REC_MAX_INTERVALS];
    double hi[WITNESS_REC_MAX_INTERVALS];
} witness_rec_zone_t;

// WP7c: compact witness_tc output (the latest look, and the run-summary latch). Excess in C, 0 when none.
#define WITNESS_REC_TC_ITEMS 8 // tc_suspect entries: at most one per direction (behind side, ahead side) per zone
typedef struct {
    uint8_t reason[WITNESS_REC_ZONES]; // WITNESS_TC_REASON_* bits (run latch: OR over the firing)
    float behind_c[WITNESS_REC_ZONES]; // the look's OWN behind-side excess (BEHIND / UPRIGHT_LB; run latch: the largest over the firing)
    float ahead_c[WITNESS_REC_ZONES];  // the look's own AHEAD excess
    float lbehind_c[WITNESS_REC_ZONES]; // the LEARNED excess (learned reasons only), kept apart from the look's own
    float lahead_c[WITNESS_REC_ZONES];
    bool differ;                       // two bending zones differ (no zone named)
    float differ_c;
    uint8_t followup_min;              // tc_last only (0 in the run latch): minutes after THIS look at which to look again (WITNESS_TC_FOLLOWUP_LOOK_MIN), 0 = none; set when
                                       // this look flagged a zone BEHIND / UPRIGHT_LB that no earlier look of the firing had (decision 69). WP9 / WP10 surface it as the look-again time
} witness_tc_sum_t;

// One tc_suspect entry of the run summary / look answer (plan sec 7.2: reason behind, ahead, behind_at_least, learned_behind, learned_ahead).
enum { WITNESS_TC_ITEM_BEHIND = 1, WITNESS_TC_ITEM_AHEAD, WITNESS_TC_ITEM_BEHIND_AT_LEAST, WITNESS_TC_ITEM_LEARNED_BEHIND, WITNESS_TC_ITEM_LEARNED_AHEAD };
typedef struct {
    uint8_t zone;
    uint8_t reason; // WITNESS_TC_ITEM_*
    float excess_c;
} witness_tc_item_t;

typedef struct {
    bool setup;                 // witness_seg set (sets placed)
    uint8_t witness_seg;        // WITNESS_REC_SEG_NONE when none; frozen at the first setup
    bool hot_start;             // set at run start, only ever upgraded false -> true, and only before setup / the first observation
    bool pre_done;              // the single learned-start solve of the firing has been taken
    bool look_committed;        // WP9: a look (or anchoring) was committed this firing; run level, never cleared by unplacing a zone (the learned start must precede every look)
    bool learned_token;         // the one-shot learned-start token (set by take, consumed by solve_fill)
    int scheduled_dwell_min;    // decision 49: the profile's scheduled peak hold; frozen at the first setup
    int added_min;              // lengthening minutes spent this firing (headroom = WITNESS_FIRING_ADD_MAX_MIN - added)
    uint16_t seq;               // bumped on every committed change (snapshot / staleness for the route)
    uint8_t run_id;             // passed to reset by the executor (random per-boot seed, +1 per run): top byte of every token
    uint8_t gen;                // bumped by setup only: structural byte of the infer/commit token
    bool origin_valid;          // the ORIGIN profile's peak was captured at the RUNNING commit
    uint16_t origin_peak_dwell_min; // the ORIGIN profile's peak hold (scheduled hold, decision 49)
    float origin_peak_target_c;     // the ORIGIN profile's peak target (identifies the peak across live edits that insert / delete segments)
    bool origin_plateau_valid;  // WP11: origin_plateau_hold_min was captured at the RUNNING commit
    uint16_t origin_plateau_hold_min; // WP11: the ORIGIN holds summed over the equal-target peak plateau (decisions 67 / WP11: hold-0 means this is 0)
    uint16_t look_count;        // WP11: committed looks (and anchorings) this firing; the due latch clears when it moves after the latch
    uint8_t look_due;           // WP11: WITNESS_LOOK_DUE_* latched (until a look is committed after it was latched, or the run ends)
    uint16_t look_due_at;       // WP11: look_count when look_due was latched
    bool fu_armed;              // WP11: a decision 69 follow-up look is pending (the last committed look asked for one)
    uint32_t fu_due_at_s;       // WP11: firing clock (executor total_elapsed_s) at which the follow-up is due: last look + followup_min
    bool ramp_look_done, late_look_done; // WP11: that look was taken (once per run: never re-prompted)
    int16_t look_eta_min;       // WP11: minutes to the next look (0 due now), -1 unknown / none; computed each executor tick (status only copies it)
    bool look_win_closed;       // WP11: the peak dwell timer has started (never reopens: CL-03 dwell_too_hot may reset the elapsed time mid-hold)
    uint8_t look_note;          // WP11: WITNESS_LOOK_NOTE_*: why no look prompt can come
    uint8_t setup_refusal;      // WITNESS_SETUP_* of the last refused setup (0 = none)
    int8_t pinned_zone;         // WP7b: -1 = all sets drive, else the pinned zone (a placed one)
    int16_t net_min;            // WP7b: net minutes the applies changed the peak hold by (signed)
    bool cones_frozen;          // WP7b: the cone set was frozen at setup
    int8_t cone_set[WITNESS_SET_CONES]; // WP7b: cone_table indexes (guide, firing, guard), -1 until frozen
    uint32_t cone_gen;          // WP7b: the live-edit generation (live_profile_generation(), uint32) the cone set was computed for
    uint8_t odd_mask;           // WP7c decision 68 (b): per-firing behind-mask latch (bit z: zone z was flagged BEHIND or UPRIGHT_LB at a look); cleared per zone on replaced_prev
    uint8_t gross_cnt[WITNESS_REC_ZONES]; // decision 70: accepted looks of this firing whose BEHIND excess beyond L_z was >= WITNESS_TC_BLOCK_EXCESS_C
    uint8_t gross_mask;         // decision 70: zones with gross_cnt >= WITNESS_TC_BLOCK_LOOKS (start-blocking latch at run end)
    uint8_t warn_mask;          // decision 70: zones flagged BEHIND / UPRIGHT_LB at any look (non-blocking warning at run end)
    uint32_t tc_now_s;          // decision 70: firing clock (s) the caller sets before a commit / note; spaces the gross looks apart
    uint32_t gross_last_s[WITNESS_REC_ZONES]; // decision 70: tc_now_s of the last COUNTED gross look of the zone
    uint8_t gross_seen;         // decision 70: bit z: gross_last_s[z] is valid
    bool suspect_dirty;         // decision 70: warn_mask / gross_mask gained a bit since the executor last handed them to tc_suspect_store
    uint8_t fu_mask;            // decision 69: zones that already asked for a follow-up look (BEHIND / UPRIGHT_LB); cleared per zone on replaced_prev
    bool tc_seen;               // WP7c: tc_last holds a committed look
    witness_tc_sum_t tc_last;   // WP7c: the latest committed look's witness_tc output (with learned data: the display evaluation)
    witness_tc_sum_t tc_run;    // WP7c: the run-summary latch (OR of reasons, largest excess per zone and direction)
    float first_reading_c[WITNESS_REC_ZONES]; // NaN until the zone's first valid reading (hot start re-evaluation)
    witness_rec_zone_t z[WITNESS_REC_ZONES];
} witness_record_t;

// Small copy for callers (no intervals): the executor snapshot / HTTP side.
typedef struct {
    bool setup, hot_start, pre_done, look_committed;
    uint8_t witness_seg;
    uint16_t seq;
    int16_t origin_dwell_min; // the stored-slot peak hold captured at run start (-1: unknown)
    int16_t scheduled_dwell_min, added_min, headroom_min, net_min;
    int8_t pinned_zone;
    bool cones_frozen;
    int8_t cone_set[WITNESS_SET_CONES];
    uint32_t cone_gen;
    struct {
        bool placed, observed, has_cap, anchored, lz0_set;
        float tx_min;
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

// WP11: the origin's peak hold summed over every ZONE_RAMP segment of the peak target (an equal-target plateau: 1222 hold 10 then 1222 hold 0 is 10).
// Never the working copy's dwell: a ramp-look correction that raised it must not cancel the late look. Called once with witness_rec_set_origin_peak.
void witness_rec_set_origin_plateau_hold(witness_record_t *r, int hold_min);

enum { WITNESS_LOOK_NOTE_NONE = 0, WITNESS_LOOK_NOTE_STEP_NO_HOLD = 1 }; // a step peak with no hold and stretch off: it ends when the 25 C ramp lock releases (peak - 25 C), so the late look (peak - 10 C) cannot come
enum { WITNESS_LOOK_DUE_NONE = 0, WITNESS_LOOK_DUE_RAMP = 1, WITNESS_LOOK_DUE_LATE = 2, WITNESS_LOOK_DUE_FOLLOWUP = 3 };
typedef struct {
    bool in_peak_ramp;   // the run is in the peak segment and not dwelling (the final ramp, or the step's wait to arrive)
    bool past_peak;      // the run left the peak segment for a later one (looks are refused after the peak): the latch clears
    double peak_c;       // peak target of the live profile
    double rate_c_per_h; // the peak segment's ramp rate; 0 = a step segment
    double sp_c;         // the live shared setpoint (executor target_c)
    double zone_c;       // the lagging heating zone's measured temperature (a step segment only; NAN when none)
    uint32_t now_s;      // the firing clock (executor total_elapsed_s: pauses do not advance it), for the follow-up look
    bool gate_can_wait;  // the arrival gate can still hold the dwell timer (heating segment, stretch on, budget left); else a hold-0 step ends at the ramp lock's release: no late look window
} witness_look_in_t;
// Re-evaluated each executor tick (pause-proof: only the live setpoint / temperature, no clock). Needs setup (a set placed). The ramp look is due
// once the setpoint is within WITNESS_RAMP_LOOK_LEAD_MIN of the peak; the late look (origin plateau hold 0 only, never the current dwell)
// within WITNESS_LATE_LOOK_LEAD_MIN. The state latches until a look is committed after it was latched (then that look is done and never
// re-prompted) or the peak is past; a late due supersedes a ramp due.
// Also stores look_eta_min and look_note (the note even before a set is placed).
void witness_rec_look_due_tick(witness_record_t *r, const witness_look_in_t *in);
// Clears a latched due / pending follow-up (a stop, abort, fault or run end).
void witness_rec_look_clear(witness_record_t *r);
// Minutes until the next pending look is due: 0 when due now, NAN when none pending or unknown (not in the peak ramp yet).
double witness_rec_look_eta_min(const witness_record_t *r, const witness_look_in_t *in);

// Setup / re-setup. The FIRST setup freezes witness_seg and scheduled_dwell_min (= the captured ORIGIN peak hold; the caller cannot name
// it) and seeds added_min = max(0, working_dwell_min - scheduled) (HIGH 2; sim_witness.c does the same). It is refused (false,
// setup_refusal set, nothing changes) when no origin was captured (NO_ORIGIN), or when the working copy's segment at witness_seg is not
// its peak or its target no longer matches the captured origin peak target (PEAK_CHANGED; working_is_peak / working_target_c come
// from the working copy). A re-setup (Change sets) may only change which zones carry a set: a different witness_seg is refused
// (SEG_CHANGED), the frozen hold and added_min are kept; the working_* arguments are ignored. Zones in placed_mask keep their
// observations; a zone no longer placed loses them but keeps lz0 and l_updated for a later re-place within the firing (L2).
// lz0[] = learned offsets (C) for a zone whose lz0 starts. Bumps seq and gen (gen is bumped ONLY here).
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
// Same gate, marks the single solve taken and bumps seq, but sets NO token (the route solved with learned_start forced; nothing may leak into a later solve).
bool witness_rec_spend_learned_start(witness_record_t *r, bool any_placed_learned, bool dwelling, int seg_idx);
// Read-only twin of the gate (no token taken): would take_learned_start succeed now?
bool witness_rec_learned_start_available(const witness_record_t *r, bool any_placed_learned, bool dwelling, int seg_idx);
// Read-only: the learning target witness_rec_commit would return for this inference (NaN for a look-again or a bad zone). Mutates nothing.
double witness_rec_learn_target_preview(const witness_record_t *r, int zone, const witness_inference_t *inf);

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

// ---- WP7b ----
// The zone's commit token (same formula witness_rec_infer hands out); 0 for a bad zone. The anchoring commit uses it so a stale
// anchoring (the record changed since the solve) is refused like a stale observation.
uint32_t witness_rec_zone_token(const witness_record_t *r, int zone);

// Anchoring commit (plan sec 3.6, sim_witness.c's gate.anchoring_only branch): the zone's set is anchored at t_x = tx_min and,
// like an observation, is then observed (so it drives). dt_c = the anchoring dT (the offset the anchoring solve ran at, i.e. dt_use);
// it becomes dt_use and the zone's cautious dT cap (has_cap) so every observed zone has its cap. Refused (false, nothing changes)
// when the run is not a hot start (anchoring exists only for hot starts), for a zone with no placed set, an already anchored zone,
// a non-finite or negative tx_min, a non-finite dt_c, or a stale token. Bumps seq and the zone's seq.
bool witness_rec_commit_anchor(witness_record_t *r, int zone, double tx_min, double dt_c, uint32_t token);

// The pinned zone: -1 = every set drives, else a zone with a placed set (refused, false, otherwise). Bumps seq.
bool witness_rec_set_pinned(witness_record_t *r, int zone);
// WP9: L_z0 follows a learned offset changed outside a look (learn_undo, reset_learned, invalidation); l_updated clears, an unobserved set
// predicts at the new value. False for a bad zone or a non-finite value. Bumps seq.
bool witness_rec_set_lz0(witness_record_t *r, int zone, double lz0);

// Freeze the cone set (cone_table indexes guide, firing, guard, each 0..127) with the live-edit generation it was computed for.
// Witness corrections never move it, but "Change sets" recomputes it (it fixes the description of cones already in the kiln, e.g. a
// wrong cone typed): a later call REPLACES the set, bumps `gen` (so every earlier infer/commit token goes stale) and seq. Trims already
// applied stay; the next solve uses the new set. Returns WITNESS_FREEZE_OK or the reason it refused (nothing changes).
enum { WITNESS_FREEZE_OK = 0, WITNESS_FREEZE_NO_SETUP = 1, WITNESS_FREEZE_BAD_CONE = 2, WITNESS_FREEZE_NO_RUN = 3 /* executor wrapper */ };
int witness_rec_freeze_cone_set(witness_record_t *r, const int cones[WITNESS_SET_CONES], uint32_t live_gen);

// ---- WP7c: decision 68 caller duties (docs/WITNESS_CONE_PLAN.md decision 68, sec 7.2; sim_witness.c is the reference) ----
// inf[z] = this apply's inference of zone z, NULL when the zone is not in this request. A zone is marked in witness_tc ONLY when it was
// observed at THIS apply (kind per set): BENT (dt_new, also an IMPLAUSIBLE refusal: its dt_new, else the finite end of its interval),
// UPRIGHT_LB (look_again, finite dt_lo), else NONE. Other refusals mark nothing.
// (a) CONTROL evaluation: NO learned inputs (has_learned false, n_z 0), so no excess ever includes a learned excess; zones_differ wipes the
//     whole output (every latch, step and e2 decision needs !zones_differ). Evaluate BEFORE the solve, once per look. Mutates nothing.
void witness_rec_tc_eval_ctl(const witness_record_t *r, const witness_inference_t *const inf[WITNESS_REC_ZONES], witness_tc_out_t *o);
// DISPLAY evaluation (look answer, run summary): the same marking plus the learned data (n_z[z] > 0 -> has_learned, l_z[z]); zones_differ kept.
// Never drives control.
void witness_rec_tc_eval_disp(const witness_record_t *r, const witness_inference_t *const inf[WITNESS_REC_ZONES],
                              const int n_z[WITNESS_REC_ZONES], const double l_z[WITNESS_REC_ZONES], witness_tc_out_t *o);
// Per zone, AFTER witness_rec_zone_input: (b) tz->odd = the latch with this look's replaced_prev clear and this look's behind-mask OR'd in
// (the record is NOT mutated: a preview never latches), (d) tz->step_c = witness_trim_flag_step_c(lag) for a zone flagged at this look,
// M1 tz->ahead = flagged AHEAD at this look (never raised), (c) the lb rewrite for a requested look-again zone with finite dt_lo that
// witness_tc_lb_driver names: zi->observed = true, dt_in_use = dt_cap = dt_lo, has_dt_cap, lb_only. o_ctl NULL (the single learned-start
// solve has no look): nothing flagged, odd = the latch. Leaves other tz / zi fields untouched.
void witness_rec_tc_zone_fill(const witness_record_t *r, const witness_tc_out_t *o_ctl, int zone, const witness_inference_t *inf,
                              witness_zone_in_t *zi, witness_trim_zone_t *tz);
// Freshness token of the record for tc_commit / commit_look: run_id << 24 | gen << 16 | seq, taken when the look is evaluated (the evaluation
// mutates nothing). 0 when no setup (never valid). ANY committed change bumps seq, so a commit before an eval (token 0), after a
// re-setup, a gen bump (Change sets), a new run, a newer commit, or a duplicate commit of the same look is refused.
uint32_t witness_rec_tc_token(const witness_record_t *r);
// Commit with an ACCEPTED apply (never for a preview or a refused look). The record RECOMPUTES the control output (no learned inputs) and
// the summary from inf / n_z / l_z itself, so a caller cannot hand in garbage: latch odd_mask (replaced_prev of inf[z] clears the zone first,
// then the control behind mask), keep the look's own output (+ the learned excess apart) as the latest and fold it into the run summary.
// Refused (false, nothing changes) when no setup or `token` != witness_rec_tc_token(r). Bumps seq.
// Decision 70: the gross-look counter step (pure): count + 1 when behind_c minus the learned part (n_z > 0, l_z > 0) is >= WITNESS_TC_BLOCK_EXCESS_C.
int witness_rec_gross_count(int count, double behind_c, double learned_part);
// Decision 70: the part of zone z's excess the learned offset already explains: max(0, L_z0 - median(L_z0 of the learned zones, z included)),
// from the RUN-START values (lz0), so a learn_big step at look 1 cannot hide a later gross look. 0 when z has no learned offset (n_z[z] <= 0).
double witness_rec_learned_part(const witness_record_t *r, int z, const int n_z[WITNESS_REC_ZONES]);
// Decision 70: one gross-look observation of zone z (behind_c = the look's BEHIND excess). Counts only when the excess beyond the learned
// part is >= WITNESS_TC_BLOCK_EXCESS_C AND (no earlier counted look OR >= WITNESS_TC_FOLLOWUP_LOOK_MIN minutes since it, by r->tc_now_s).
// Sets warn_mask always, gross_mask at WITNESS_TC_BLOCK_LOOKS counted looks. Returns true when warn_mask or gross_mask gained a bit.
bool witness_rec_gross_note(witness_record_t *r, int z, double behind_c, const int n_z[WITNESS_REC_ZONES]);
// Decision 70: a REFUSED look (nothing committed) whose zone is IMPLAUSIBLE on the HIGH side (dt over WITNESS_DT_HARD_C, every other marked zone
// OK, not zones_differ, not AHEAD) counts as a gross look through the same 2-distinct-looks rule. The apply stays refused; seq is NOT bumped.
// Returns true when warn_mask or gross_mask gained a bit.
bool witness_rec_note_implausible(witness_record_t *r, const witness_inference_t *const inf[WITNESS_REC_ZONES],
                                  const int n_z[WITNESS_REC_ZONES], const double l_z[WITNESS_REC_ZONES]);
bool witness_rec_tc_commit(witness_record_t *r, uint32_t token, const witness_inference_t *const inf[WITNESS_REC_ZONES],
                           const int n_z[WITNESS_REC_ZONES], const double l_z[WITNESS_REC_ZONES]);
// The whole accepted look, atomically: validates the tc token, every requested zone (placed, status OK, zone_tok[z] current) BEFORE anything is
// stored, then witness_rec_commit per zone and the tc commit (after the zone commits succeeded). learn_target[] / first_update[] (optional,
// per zone, NaN / false when the zone is not in the request) are the witness_rec_commit outputs. False = nothing changed.
bool witness_rec_commit_look(witness_record_t *r, uint32_t tc_token, const uint32_t zone_tok[WITNESS_REC_ZONES],
                             const witness_inference_t *const inf[WITNESS_REC_ZONES], const int n_z[WITNESS_REC_ZONES],
                             const double l_z[WITNESS_REC_ZONES], double learn_target[WITNESS_REC_ZONES], bool first_update[WITNESS_REC_ZONES]);
// Pack one witness_tc output into the compact form.
void witness_rec_tc_pack(const witness_tc_out_t *o, witness_tc_sum_t *out);
// tc_suspect entries: per zone at most one per direction. Behind side: behind, else behind_at_least, else learned_behind; ahead side: ahead, else
// learned_ahead. Behind / ahead items carry the look's own excess; learned items the learned excess. Returns the count (<= max, 8 holds all).
int witness_rec_tc_items(const witness_tc_sum_t *s, witness_tc_item_t *items, int max);

// The event-log arg of WITNESS (code 7): (new_dwell_min << 16) | old_dwell_min, each clamped to 0..65535.
int32_t witness_rec_event_arg_dwell(int new_dwell_min, int old_dwell_min);

// Net minutes of an accepted apply: net_min += new_dwell_min - old_dwell_min (signed, saturating at int16). Bumps seq when it changes.
void witness_rec_note_net(witness_record_t *r, int old_dwell_min, int new_dwell_min);

// Event-log note formatters (docs/WITNESS_CONE_PLAN.md sec 7; the note field is 16 bytes: at most 15 characters). Each writes a
// NUL-terminated string into buf (cap >= 16) and returns its length.
//   obs:    "<cone> <g><f><u> <dT>[r]"   e.g. "6 310 +14.3", "05H 320 -4.0r"  (05HALF -> 05H, 5HALF -> 5H)
//   anchor: "<cone> <g><f><u> a<tx>"     e.g. "6 310 a34"
//   learn:  "z<zone> <+d.d> n<n>" / "z2 +9.0 big" / "z2 undo" / "z2 reset" / "z2 cal"
//   trim:   "seg<seg> <+d.d>"            e.g. "seg4 +6.0"
int witness_rec_note_obs(char *buf, int cap, const char *cone_label, const int states[WITNESS_SET_CONES], double dt_c, bool ramp);
int witness_rec_note_anchor(char *buf, int cap, const char *cone_label, const int states[WITNESS_SET_CONES], double tx_min);
enum { WITNESS_LEARN_NOTE_N = 0, WITNESS_LEARN_NOTE_BIG, WITNESS_LEARN_NOTE_UNDO, WITNESS_LEARN_NOTE_RESET, WITNESS_LEARN_NOTE_CAL };
int witness_rec_note_learn(char *buf, int cap, int zone, int kind, double offset_c, int n);
int witness_rec_note_trim(char *buf, int cap, int seg, double trim_c);

#ifdef __cplusplus
}
#endif
#endif // WITNESS_RECORD_H
