// profiles_types -- pure profile types/constants shared by lower-tier headers
// (profile_executor.h, profile_executor_state.h, profile_feasibility.h,
// run_state.h, profiles_builtin.h) that only need profile_t's shape, not the
// httpd handler API declared in profiles_http.h. Split out per
// tools/drivers_reorg/DRYRUN.md section 5 "Fix 1" (same shape as the plan's
// item 4 profile_executor_state.h split, ad46061/5f2812a) so those headers
// stop pulling in an http-tier header. No httpd or http-tier includes here.
#ifndef PROFILES_TYPES_H
#define PROFILES_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "uart_task_ids.h" /* THERMO_CHANNEL_COUNT (== MAX31856_CHANNEL_COUNT) */

#ifdef __cplusplus
extern "C" {
#endif

/* docs/PROFILE_SLOTS_100.md section 7 task 6: 100 user slots (ids
 * 0..99), id 100 is the reserved live-edit slot (LIVE_EDIT_WORKING_SLOT_ID,
 * live_profile.h, defined as PROFILES_MAX_COUNT so it tracks this value
 * automatically), and id 101 is the hidden bench-harness slot
 * (PROFILE_BENCH_SLOT_ID, profiles_bench_slot.h) added by the plan's
 * 2026-09-19 owner decision. PROFILE_BUILTIN_ID_BASE (profiles_builtin.h) is
 * 128 and is the HARD CEILING for this whole id space -- any later raise of
 * PROFILES_MAX_COUNT (or addition of another reserved id) past 127 total is
 * a protocol change (profiles_builtin.h's own ids, and PcTools'
 * devices_profiles.py two disjoint ranges), not a constant bump. Today's
 * ids leave 102..127 (26 ids) free. */
#define PROFILES_MAX_COUNT 100
#define PROFILE_NAME_MAX_LEN 15
#define PROFILE_MAX_SEGMENTS 12
/* E3k: dwell_min of an autotune ZONE_RAMP segment that the executor never ends on its own (the engine ends it).
 * Its duration is UNKNOWN in plan math (profile_feasibility_plan_curve() reports -1). */
#define PROFILE_EXEC_AT_OPEN_DWELL_MIN (0xFFFFFFFFu / 60u)

/* profiles_slot_bitmap.h's profiles_slot_bitmap_to_u32()/_from_u32() are now
 * ONLY the legacy single-word migration seam: they let profiles_http.c's
 * nvs_load_all_from() and profiles_favorites.c's favorites load path accept
 * a pre-task-6 board's old single-word "used slots"/favorites blob. The
 * live persisted format as of task 6 is the full 4-word
 * profiles_slot_bitmap_t. This assert protects that: PROFILES_MAX_COUNT
 * plus the reserved live-edit and bench-harness ids above it must never
 * exceed what four 32-bit words (ids 0..127) can address -- the same 128
 * ceiling PROFILE_BUILTIN_ID_BASE enforces from the other direction. */
_Static_assert(PROFILES_MAX_COUNT + 2 <= 128,
               "PROFILES_MAX_COUNT (plus the reserved live-edit and "
               "bench-harness ids) must stay within profiles_slot_bitmap.h's "
               "4x32-bit id space (0..127), which is also "
               "PROFILE_BUILTIN_ID_BASE's hard ceiling");

/* Owner's request, verbatim (2026-08-27): "insted of the relays and rules
 * section i want them to be part of the profile. unused relays or io may be
 * controled through the profile as a segment. the relay/io segments should
 * have the option to be blocking or nonblocking for the rest of the profile
 * (runs with the next segment or before)". This is the segment "kind"
 * discriminator that request adds: a segment is either the pre-existing
 * temperature ramp/dwell step, or a relay/IO command. The rules engine
 * (rules_http.c/rules_task.c) still exists and is NOT touched by this pass --
 * it is deleted in a later task, once this gives every "drive a non-zone
 * relay" use case a home that doesn't depend on it. Do not add a case here
 * for anything rules-specific. */
typedef enum {
    PROFILE_SEG_KIND_ZONE_RAMP = 0, /* target_c/ramp_c_per_hr/dwell_min drive the shared
                                      * zone setpoint, exactly the pre-existing behavior */
    PROFILE_SEG_KIND_RELAY_IO = 1,  /* io_target/io_state/io_blocking/io_leave_on_at_end below
                                      * drive one relay or general-purpose IO line instead */
} profile_seg_kind_t;

/* profile_segment_t::io_target encoding -- deliberately NOT the SX1509's raw
 * IO0..IO15 pin numbers, so an out-of-range or miscoded value cannot land on
 * a pin this feature must never reach. kiln_io.h's own pin map (see that
 * file's top comment, and its "IO8..IO10 ~DRDY... IO14 LCD_IORQ, IO15
 * LCD_Reset" lines) is why: a profile that could assert LCD_Reset would blank
 * the display mid-firing, and one that could toggle a thermocouple's ~DRDY
 * line would corrupt SPI framing on a live temperature reading -- neither a
 * profile segment has any legitimate reason to touch. Two disjoint ranges,
 * both validated against kiln_io.h's own KILN_IO_RELAY_COUNT/
 * KILN_IO_DIGITAL_COUNT (never a literal 4/7 duplicated here) by
 * profiles_http.c's validate_io_target() AND profile_executor.c's own
 * (independent, "two checks deliberately" per the owner's ask) re-check at
 * run start -- see that function for the second gate. */
#define PROFILE_IO_TARGET_NONE 0u
#define PROFILE_IO_TARGET_RELAY_BASE 1u  /* 1..KILN_IO_RELAY_COUNT (4) = Relay1..Relay4 */
#define PROFILE_IO_TARGET_IO_BASE 11u    /* 11..(10+KILN_IO_DIGITAL_COUNT) (17) = IO_1..IO_7.
                                           * The 10-wide gap between the two ranges (5..10) is
                                           * deliberately never assigned to anything -- it is not
                                           * "DRDY" or "LCD" by construction, just dead encoding
                                           * space, so a future relay/IO count change on the board
                                           * has room to grow either range without the two ever
                                           * touching. */

typedef struct {
    float target_c;
    float ramp_c_per_hr; /* 0 = no ramp-rate constraint on this segment (TODO.md section 5) */
    uint32_t dwell_min;  /* ZONE_RAMP: dwell minutes at target_c.
                           * RELAY_IO: how long this segment's hold/handoff lasts, in minutes --
                           * for a BLOCKING segment, how long the rest of the schedule waits;
                           * for a NON-BLOCKING one, how long its own on/off command holds before
                           * this segment finishes on its own (see profile_executor.c's
                           * io_segs_tick()), independent of whatever ramp/dwell segments run
                           * during that time. 0 is legal for either kind: a blocking segment with
                           * dwell_min 0 fires its relay/IO command and releases the schedule on
                           * the very next tick ("blocking... before" the next segment, per the
                           * owner's wording, with essentially no hold); a non-blocking one with
                           * dwell_min 0 fires and is immediately eligible to finish (see
                           * io_seg_finish()). */
    uint8_t seg_kind;     /* profile_seg_kind_t */
    uint8_t io_target;    /* PROFILE_IO_TARGET_* encoding; meaningful only when
                            * seg_kind == PROFILE_SEG_KIND_RELAY_IO */
    uint8_t io_state;     /* 0 = off, nonzero = on; meaningful only for RELAY_IO */
    uint8_t io_blocking;  /* nonzero = the rest of the profile's schedule waits for this segment's
                            * dwell_min before advancing (runs BEFORE the next segment); zero =
                            * the schedule advances to the next segment immediately and this
                            * segment's hold runs concurrently (runs WITH the next segment) --
                            * this is the owner's "blocking or nonblocking... runs with the next
                            * segment or before" option, verbatim. Meaningful only for RELAY_IO. */
    uint8_t io_leave_on_at_end; /* Owner's follow-up answer: "each segment chooses" whether a
                                  * still-active NON-BLOCKING segment is left in its last state if
                                  * the run ends before its own hold time elapses, or forced off
                                  * like everything else. DEFAULT MUST STAY 0/false -- a
                                  * zero-initialized profile_segment_t (a fresh save, a partially
                                  * filled form, a still-v2 profile carried across the migration
                                  * below) must force its relay off, never leave it energized with
                                  * nothing owning it. The elements on this board are live as of
                                  * 2026-08-26 -- see profile_executor.c's io_seg_finish() for the
                                  * one place this flag is actually read, and its doc comment for
                                  * exactly which run-ending paths honor it (only the clean DONE
                                  * path; FAULTED/HALT/PAUSE force off regardless, on purpose).
                                  * Meaningful only for a RELAY_IO segment with io_blocking == 0. */
} profile_segment_t;

/* True when a ZONE_RAMP segment climbs (or holds level) from prev_target_c to target_c. The max_ramp_c_per_hr ceiling
 * limits what the elements must deliver, so only a rising segment is held to it: a kiln cannot be forced to cool, a fast
 * programmed cool (999 or 9999 C/hr = "as fast as it goes") just coasts. Same test the executor uses at run time to pick
 * the setpoint direction (target >= current setpoint is rising). */
static inline bool profile_seg_rises(float prev_target_c, float target_c)
{
    return target_c >= prev_target_c;
}

/* docs/ON_OFF_ZONE.md sec 3/7 (plan step 5) -- one per (profile,
 * segment, on/off zone) rule. Storage lives with the PROFILE, not the zone
 * (zone_cfg_t only holds the device's physical properties -- type,
 * fail-safe state, hysteresis, min on/off times): the same vent is used
 * differently by a bisque and a glaze firing. Deliberately a SPARSE array
 * (PROFILE_MAX_ON_OFF_RULES entries, each carrying its own segment_index/
 * zone_index) rather than inline in profile_segment_t -- inlining up to
 * MAX31856_CHANNEL_COUNT rules per segment would multiply profile_t's size
 * by roughly that factor for a feature most profiles never use, and would
 * touch profile_segment_t's layout, which every existing PROFILE_VERSION
 * migration (see profiles_http.c) already depends on staying put except at
 * its own documented growth points.
 *
 * Field-for-field identical to control/on_off_trigger_decide.h's
 * on_off_trigger_rule_t (minus that struct's caller-resolved fields) PLUS
 * the two keys (segment_index/zone_index) that let this array be sparse --
 * this is deliberate, not a coincidence, so profile_executor.c's lookup can
 * copy the trigger axes across without a field-by-field translation layer
 * silently drifting from the decision core's own struct. */
#define PROFILE_MAX_ON_OFF_RULES 8

/* Per-zone trim array length and the "no trim segment" sentinel (profile_t::zone_trim_c/trim_seg). */
#define PROFILE_TRIM_ZONES THERMO_CHANNEL_COUNT
#define PROFILE_TRIM_SEG_NONE 0xFFu

typedef struct {
    uint8_t  segment_index;      /* 0-based; must be < the owning profile's segment_count */
    uint8_t  zone_index;         /* must reference a zone typed ZONE_TYPE_ON_OFF */
    uint8_t  enable;             /* 0 = this array slot carries no rule (unused/deleted);
                                   * nonzero = the rule below is active for this
                                   * (segment_index, zone_index). Distinct from "array slot
                                   * unused" so a profile author can disable a rule without
                                   * losing its configured axes. */
    uint8_t  phase_mask;         /* bit0 RAMP, bit1 DWELL -- on_off_phase_bit_t */
    uint8_t  direction_mask;     /* bit0 HEATING, bit1 COOLING, bit2 FLAT -- on_off_direction_bit_t */
    uint8_t  temp_source;        /* 0 = none, 1 = measured (this zone's TC),
                                   * 2 = measured (named zone's TC), 3 = executor setpoint.
                                   * Only 0/1 are wired by the executor as of plan step 5 --
                                   * 2/3 are reserved encoding space for a later step, matching
                                   * PROFILE_IO_TARGET_*'s "reserved gap" precedent above. */
    uint8_t  temp_ref_zone;      /* for temp_source == 2 */
    uint8_t  temp_cmp;           /* on_off_temp_cmp_t: 0 = none, 1 = ABOVE, 2 = BELOW */
    float    temp_threshold_c;
    uint16_t time_start_s;       /* offset into the segment at which the rule becomes eligible */
    uint16_t time_stop_s;        /* 0 = to end of segment; else eligible window ends here */
    uint8_t  invert;             /* device ON when the configured axes AND to FALSE */
} profile_on_off_rule_t;

typedef struct {
    char name[PROFILE_NAME_MAX_LEN + 1];
    /* TODO.md 6A.5: a profile can now drive more than one zone at once,
     * sharing a single ramp/dwell schedule via ramp-lock (the shared
     * setpoint only advances once every participating zone is within
     * PROFILE_EXECUTOR_RAMP_LOCK_BAND_C of it). Bit i = zone i participates;
     * replaces the single zone_index this field used to be -- a profile
     * targeting exactly one zone is just a mask with one bit set, so this
     * is a superset, not a behavior change for the single-zone case. */
    uint8_t zone_mask;
    uint8_t segment_count;
    profile_segment_t segments[PROFILE_MAX_SEGMENTS];
    /* Tail-append, PROFILE_VERSION 3 -> 4 (profiles_http.c). Migration
     * default for every pre-existing profile: on_off_rule_count = 0, every
     * profile_on_off_rule_t zeroed -- reproduces today's behavior exactly
     * (no rule for any segment/zone -- on_off_trigger_decide() reports
     * precedence level 6, "no rule -> OFF", same as before this field
     * existed). */
    uint8_t on_off_rule_count;
    profile_on_off_rule_t on_off_rules[PROFILE_MAX_ON_OFF_RULES];
    /* Tail-append, PROFILE_VERSION 4 -> 5 (docs/WITNESS_CONE.md sec 4.8).
     * Per-zone peak trim: a DELTA in C on the shared schedule's setpoint for
     * that zone, applied only while dwelling in segment trim_seg (the executor
     * side is WP6a; until then these fields are stored and validated but never
     * acted on). trim_seg is the profile's peak segment index, or
     * PROFILE_TRIM_SEG_NONE. Migration default for every pre-existing profile:
     * all 0 and PROFILE_TRIM_SEG_NONE -- today's behaviour exactly. A profile
     * whose trims are ALL zero is "no trims" whatever trim_seg holds (a
     * zero-initialised profile has trim_seg 0). Rules: profile_trims.h. */
    float zone_trim_c[PROFILE_TRIM_ZONES];
    uint8_t trim_seg;
} profile_t;

#ifdef __cplusplus
}
#endif

#endif // PROFILES_TYPES_H
