// snapshots.h -- shared producer/consumer snapshot structs, exactly as
// specified in docs/ARCHITECTURE.md section 6 ("Data flow and snapshots").
// Each producer task publishes a complete, self-consistent, timestamped
// snapshot; consumers take the newest whole snapshot, never a partial read.
//
// This file is shared across independently-developed tasks (thermo_task,
// current_task, ...). If you are adding a struct here and another one
// already exists, ADD to this file rather than replacing it, and re-read it
// immediately before editing in case another in-flight change landed first.
#ifndef SAFTYFW_SNAPSHOTS_H
#define SAFTYFW_SNAPSHOTS_H

#include <stdbool.h>
#include <math.h> // isfinite(), context_reduce_zones() F5
#include <stddef.h> // NULL, for context_reduce_zones()/current_any_present() below
#include <stdint.h>
#include <string.h> // memcpy(), context_reduce_hottest_ex() value-identity bits

#ifdef __cplusplus
extern "C" {
#endif

// thermo_snapshot_t -- thermo_task / max31856.c (docs/ARCHITECTURE.md
// section 6, docs/THERMOCOUPLE.md). valid == false implies tc_c and cj_c are
// NaN (never 0, never a cached reading -- the MAX31856 driver's "failure
// honesty" discipline, firmware/KilnFW/docs/MAX31856.md). While valid ==
// true, tc_c and/or cj_c can still independently be NaN when the part's own
// SR fault bits say that specific half of the reading is meaningless (e.g.
// OPEN leaves tc_c NaN while cj_c, from the same successful transaction, is
// still good) -- see max31856.c's MAX31856_TC_INVALIDATING_FAULTS/CJRANGE
// handling. fault_bits mirrors the MAX31856 SR register layout that
// safety_guards.h's SAFETY_THERMO_FAULT_* macros and max31856.h's
// MAX31856_FAULT_* macros both already document -- this struct just carries
// the raw SR byte, it does not redefine the bits a third time.
typedef struct {
    uint32_t timestamp_ms;
    bool     valid;
    float    tc_c, cj_c;      /* NaN when !valid */
    uint8_t  fault_bits;      /* THERMO_FAULT_* */
    bool     spi_failed;
    // 2026-09-08 (safety_tc_warn_mask_disagreement audit): cold-junction
    // validity, tracked INDEPENDENTLY of `valid` above. `valid` answers "is
    // this a trustworthy THERMOCOUPLE (probe) reading" -- it is downgraded
    // to false by, among other things, thermo_task.c's CR1-verify check,
    // which is a fact about the commissioned TC TYPE / probe wiring, not
    // about the MAX31856's own on-chip cold-junction sensor. A finite cj_c
    // from a successful SPI transfer stays a finite, trustworthy reading
    // even when `valid` is false for TC-only reasons -- `cj_valid` is what
    // lets link_task.c send that reading on rather than NaN-ing it out
    // alongside tc_c. `cj_valid` is false (and cj_c is NaN) whenever no real
    // conversion happened at all (DRDY silence) or the CJ half of the SR
    // register itself faulted -- those cases are genuinely indistinguishable
    // from "chip not converting" and must stay NaN.
    bool     cj_valid;
    // TC sheath lag (param 0x010B): the tc_lag_comp lead estimate for tc_c,
    // degC (compensated - raw). Exactly 0 when tau is 0 (bare TC), when the
    // reading is invalid, and on any injected snapshot. Guards use only its
    // positive part, on top of raw tc_c (never in place of it).
    float    tc_lead_c;
} thermo_snapshot_t;

// current_snapshot_t -- current_task / adc_owner (docs/ARCHITECTURE.md
// section 6, docs/CURRENT_SENSE.md). `amps[n]` is the UNFILTERED,
// 16x-oversample-averaged reading a future guard must consume (S3/S4/S9,
// Phase 7) -- never the slow tau=0.5s reporting filter from
// docs/CURRENT_SENSE.md section 4. The filtered, reporting-only quantities
// (`i_conducting_a`, `conduction_fraction`, `p_avg_w`, docs/CURRENT_SENSE.md
// section 3b) live in current_sense_power_t (src/current_sense.h)
// deliberately OUTSIDE this struct, so nothing that reads current_snapshot_t
// can accidentally end up consuming a delayed value.
// `present[n]`, added 2026-08-24 alongside the current-sense-calibration-
// wiring fix: current_sense.c's own current_presence_policy.h computes this
// DECOUPLED from k_ct_v_per_a (whereas `amps[n]` is 0.0f, honestly, whenever
// k_ct_v_per_a is not commissioned -- see current_sense.c's cs_counts_to_
// amps()). current_any_present() below reads `present[n]`, not a
// recomputed amps-vs-threshold comparison, specifically so S3/S9/S11/S6b's
// presence fact survives an uncommissioned k_ct_v_per_a -- see current_
// presence_policy.h's header comment for the full safe-direction reasoning.
typedef struct {
    uint32_t timestamp_ms;
    float    amps[3];
    bool     clipped[3];
    bool     present[3];
    bool     calibrated;
    // Raw 16x-oversampled ADC counts per channel (current_sense.c's
    // cs_read_channel_counts() -- CURRENT_SENSE.md section 4), published
    // UNCONDITIONALLY, regardless of `calibrated` or any per-channel
    // k_ct_v_per_a/zero_counts commissioning state. Added 2026-09-06 to
    // close the "noise floor cannot be measured" gap in CURRENT_SENSE.md
    // section 4 ("Tooling gap" option 1) -- `amps[n]` reads 0.0f honestly
    // when uncommissioned (see cs_counts_to_amps()), so before this field
    // there was no way to see the ADC's actual value independent of
    // calibration. Never consumed by a guard -- diagnostic/display only,
    // same scope note as current_sense_power_t.
    uint16_t counts_avg[3];
} current_snapshot_t;

// context_snapshot_t -- link_task / SAFETY_CMD_PUSH_CONTEXT (0x07),
// CommonFW/docs/LINK_PROTOCOL.md section 4. Published by link_task.c on every
// well-formed context frame received from the ESP; consumed (once built) by
// the context-dependent guards (S2/S6/S10, TODO.md Phase 7) and by
// link_task's own DIAG frame (context_age_100ms etc). `valid == false` means
// no well-formed PUSH_CONTEXT has ever been parsed this boot -- every other
// field is then meaningless, not zeroed-and-trustworthy.
//
// Field layout mirrors the wire frame directly (LINK_PROTOCOL.md section 4's
// table), not a firmware-side reinterpretation of it -- link_frame.c's
// unpacker is the only place that translates wire offsets into these names.
#define CONTEXT_SNAPSHOT_MAX_ZONES 3u

// Top-level flags byte (wire offset 1), passed through raw rather than
// exploded into bools -- callers that only need one bit (e.g. SIM_PLANT)
// mask it directly, matching how the ESP-side spec documents the byte.
#define CONTEXT_FLAG_PROFILE_RUNNING  0x01u
#define CONTEXT_FLAG_ANY_ZONE_FAULTED 0x02u
#define CONTEXT_FLAG_HEAT_REQUESTED   0x04u
#define CONTEXT_FLAG_CONTEXT_VALID    0x08u
#define CONTEXT_FLAG_SIM_PLANT        0x10u
// 2026-09-15 Opus re-review N1 -- mirrors kilnlink_context.h's
// KILNLINK_CONTEXT_FLAG_HEAT_OWNER_ACTIVE (see that header for the full
// definition of what this bit means). "reset one side of a pair" class:
// this file's flag values are a hand-kept mirror of kilnlink_context.h's,
// not a shared type -- any new bit added there must be added here too.
#define CONTEXT_FLAG_HEAT_OWNER_ACTIVE 0x20u

// Per-zone flags byte (wire offset 1 of each 14-byte zone block).
#define CONTEXT_ZONE_FLAG_MEASURED_VALID 0x01u
#define CONTEXT_ZONE_FLAG_ACTIVE         0x02u
#define CONTEXT_ZONE_FLAG_RELAY_ON       0x04u
#define CONTEXT_ZONE_FLAG_GUARD_TRIPPED  0x08u
// Protocol 19 (docs/ZONE_SENSOR_RELAY_FLEX_PLAN.md WP-0): mirrors
// kilnlink_context.h's KILNLINK_ZONE_FLAG_SOURCE_SAFETY_TC. The zone's sensor
// is this Pico's own J7 TC. Hand-kept mirror, pinned by _Static_asserts in tests/test_safety_guards.c.
#define CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC 0x10u

typedef struct {
    uint8_t zone_index;
    uint8_t flags;          /* CONTEXT_ZONE_FLAG_* */
    float   setpoint_c;
    float   measured_c;     /* raw, uncalibrated -- LINK_PROTOCOL.md section 4 */
    uint8_t sample_counter; /* increments only on a fresh conversion -- S13 */
    uint8_t tc_type;        /* THERMO_TC_* */
    uint8_t tc_fault;       /* MAX31856 SR bits */
    uint8_t conv_counter;   /* protocol 20: true conversion counter (wire byte 13); meaningful only when
                             * context_snapshot_t::conv_counter_valid (peer >= 20) */
} context_zone_t;

typedef struct {
    uint32_t timestamp_ms; /* local (Pico) uptime this snapshot was published, not the ESP's */
    bool     valid;        /* a well-formed PUSH_CONTEXT has been parsed this boot */
    uint8_t  flags;        /* CONTEXT_FLAG_* */
    uint8_t  boot_id;      /* ESP boot_id -- a change resets every correlation window */
    uint32_t seq;
    uint32_t uptime_ms;         /* ESP-reported uptime */
    uint8_t  relay_now_mask;    /* bits 0-3, relays 1-4, as actually commanded */
    uint8_t  relay_recent_mask; /* relays commanded on at any point in recent_window_s */
    uint8_t  recent_window_s;
    uint8_t  zone_count; /* 0..CONTEXT_SNAPSHOT_MAX_ZONES */
    context_zone_t zones[CONTEXT_SNAPSHOT_MAX_ZONES];
    /* Protocol 19 (WP-B4): true only when the sending ESP announced a protocol >= 19, i.e. each
     * zone entry's RELAY_ON flag means "a relay in this zone's relay_mask is on". Set by
     * link_task, not on the wire. false = legacy relay_now_mask & (1u << zone). */
    bool per_zone_relay_flag;
    /* Protocol 20 (j7ride): true only when the sending ESP announced protocol >= 20, i.e. each zone's
     * conv_counter is a real conversion counter. Set by link_task, not on the wire. false = a zone can never be
     * "proven live" (context_zone_proven) and behaviour is as before protocol 20. */
    bool conv_counter_valid;
    /* j7ride: proof-session generation. link_task bumps it on every announce / new ESP session and stamps the current value into each
     * published frame, so a frame carries the session it was received in. safety_core resets the proof trackers when it sees a new value, so the
     * counter baseline always comes from the first frame received AFTER the announce, never from a frame of the previous boot. */
    uint8_t proof_gen;
} context_snapshot_t;

// Per-zone "commanded on now" for zone index `zone` (S14/S15 summed topology). v19 peer: the zone
// entry's RELAY_ON flag (false when the zone has no entry). Otherwise, or without a valid
// context: relay_now_mask bit `zone` as before.
static inline bool context_zone_relay_on(const context_snapshot_t *ctx, unsigned zone)
{
    if (ctx == NULL || !ctx->valid) {
        return false;
    }
    if (!ctx->per_zone_relay_flag) {
        return (ctx->relay_now_mask & (1u << zone)) != 0u;
    }
    uint8_t n = ctx->zone_count;
    if (n > CONTEXT_SNAPSHOT_MAX_ZONES) {
        n = CONTEXT_SNAPSHOT_MAX_ZONES;
    }
    for (uint8_t i = 0; i < n; i++) {
        if (ctx->zones[i].zone_index == zone) {
            return (ctx->zones[i].flags & CONTEXT_ZONE_FLAG_RELAY_ON) != 0u;
        }
    }
    /* LOW-2: no entry for this zone (e.g. the ESP has no thermo bus): fall back to the legacy mask
     * so S14/S15 are not blinded. */
    return (ctx->relay_now_mask & (1u << zone)) != 0u;
}

// Builds the S14/S15 "commanded on now" inputs (pure; safety_core.c calls it). `ct_map` is the
// 3-byte ct_channel_map (relay id per CT channel, 0..3; anything else, e.g. 0xFF, leaves that
// channel false), used only when `ct_map_set`. Per-zone flags need only `context_valid`.
static inline void context_build_commanded_now(const context_snapshot_t *ctx, bool context_valid,
                                               const uint8_t ct_map[3], bool ct_map_set,
                                               bool for_ct[3], bool for_zone[3])
{
    for (unsigned i = 0; i < 3u; i++) {
        for_ct[i] = false;
        for_zone[i] = false;
    }
    if (ctx == NULL || !context_valid) {
        return;
    }
    if (ct_map_set && ct_map != NULL) {
        for (unsigned ch = 0; ch < 3u; ch++) {
            uint8_t relay_id = ct_map[ch];
            if (relay_id < 4u) { /* WP B3: relay ids 0..3 (relay_now_mask bits 0..3) */
                for_ct[ch] = (ctx->relay_now_mask & (1u << relay_id)) != 0u;
            }
        }
    }
    for (unsigned z = 0; z < 3u; z++) {
        for_zone[z] = context_zone_relay_on(ctx, z); /* WP-B4 */
    }
}

// --- Pure reduction helpers -------------------------------------------------
// safety_core.c (src/tasks/safety_core.c) needs these to turn the raw structs
// above into the handful of scalars safety_guards.h's safety_guard_input_t
// actually takes (S2/S10's "already reduced by the caller" contract, see that
// struct's own field comments) -- but safety_core.c is structurally forbidden
// from #include-ing any header whose name contains "link" or "uart"
// (docs/ARCHITECTURE.md section 2, tools/check_isolation.ps1), which rules out
// putting them in link_frame.h/.c alongside link_frame_unpack_context() where
// they would otherwise belong. snapshots.h already has neither substring in
// its name and is already included by both safety_core.c and link_task.c for
// the structs themselves, so it is the one legal shared home. `static inline`
// (not `static`) deliberately: GCC/Clang do not warn on an unused static
// inline function the way they would a plain unused static one, so
// thermo_task.c/current_task.c/link_frame.c -- which include this header for
// the structs but never call these two -- build clean under -Wall -Wextra
// -Werror without needing a suppression. Free host-test coverage too
// (test/test_snapshots.c, test/build_host_tests.ps1): no FreeRTOS/pico-sdk
// dependency, same reasoning link_frame.c's own pure functions already rely
// on.

// S2/S10's zone reduction (SAFETY_MODEL.md section 4). Only zones with both
// CONTEXT_ZONE_FLAG_ACTIVE and CONTEXT_ZONE_FLAG_MEASURED_VALID set are
// eligible -- an inactive or faulted zone must influence neither S2's ceiling
// nor S10's nearest-match search. `*out_zone_count` is the count of ELIGIBLE
// zones, not `ctx->zone_count` itself: safety_guard_input_t's own doc
// comment is explicit that "zone_count == 0" means "no ACTIVE zones this
// tick", not "no zones were on the wire". `*out_max_setpoint_c` is the
// highest `setpoint_c` among eligible zones (S2). `*out_nearest_measured_c`
// is the eligible zone's `measured_c` whose absolute difference from `tc_c`
// is smallest (S10: "compares against the *nearest* valid zone reading, not
// the mean -- kilns stratify by well over 100C top to bottom"). When
// `ctx == NULL`, `!ctx->valid`, or no zone is eligible, `*out_zone_count` is
// 0 and the two float outputs are left at 0.0f -- meaningless in that case,
// exactly like every other "count == 0" contract already in this codebase
// (the guards themselves gate on context_valid/zone_count before ever
// reading the floats, so this never needs to publish NaN to be safe).
static inline void context_reduce_zones(const context_snapshot_t *ctx, float tc_c,
                                         uint8_t *out_zone_count, float *out_max_setpoint_c,
                                         float *out_nearest_measured_c, uint8_t *out_s2_only_count)
{
    uint8_t count = 0;
    float   max_setpoint = 0.0f;
    float   nearest_measured = 0.0f;
    float   nearest_diff = 0.0f; /* meaningful only once count > 0 */
    uint8_t s2_only = 0;          /* ACTIVE + SOURCE_SAFETY_TC zones: S2 setpoint only */
    bool    have_max = false;

    if (ctx != NULL && ctx->valid) {
        uint8_t n = ctx->zone_count;
        if (n > CONTEXT_SNAPSHOT_MAX_ZONES) {
            n = CONTEXT_SNAPSHOT_MAX_ZONES; /* defensive -- ctx is caller-trusted here, but never overrun */
        }
        for (uint8_t i = 0; i < n; i++) {
            const context_zone_t *z = &ctx->zones[i];
            bool eligible = (z->flags & CONTEXT_ZONE_FLAG_ACTIVE) != 0u &&
                            (z->flags & CONTEXT_ZONE_FLAG_MEASURED_VALID) != 0u &&
                            (z->flags & CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC) == 0u;
            /* Guard review 2026-10-09 F5: a non-finite setpoint/measured
             * float from the wire would poison max_setpoint / nearest (NaN
             * makes every later > comparison false, silencing S2/S10), so
             * such a zone is ineligible. Skipping it can only lower
             * max_setpoint (tighter S2), never raise it. */
            if (eligible && (!isfinite(z->setpoint_c) || !isfinite(z->measured_c))) {
                eligible = false;
            }
            if (!eligible) {
                /* WP-0: a J7 zone is never working (the ESP sends it not-measured-valid), but
                 * its setpoint still bounds S2. Never counted in `count` (S10 nearest,
                 * working, over, stalled, tcrange). */
                if ((z->flags & CONTEXT_ZONE_FLAG_ACTIVE) != 0u &&
                    (z->flags & CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC) != 0u && isfinite(z->setpoint_c)) {
                    if (!have_max || z->setpoint_c > max_setpoint) {
                        max_setpoint = z->setpoint_c;
                        have_max = true;
                    }
                    s2_only++;
                }
                continue;
            }
            if (!have_max || z->setpoint_c > max_setpoint) {
                max_setpoint = z->setpoint_c;
                have_max = true;
            }
            float diff = z->measured_c - tc_c;
            if (diff < 0.0f) {
                diff = -diff;
            }
            if (count == 0u || diff < nearest_diff) {
                nearest_diff = diff;
                nearest_measured = z->measured_c;
            }
            count++;
        }
    }

    if (out_zone_count) {
        *out_zone_count = count;
    }
    if (out_s2_only_count) {
        *out_s2_only_count = s2_only;
    }
    if (out_max_setpoint_c) {
        *out_max_setpoint_c = max_setpoint;
    }
    if (out_nearest_measured_c) {
        *out_nearest_measured_c = nearest_measured;
    }
}

// S3/S4/S6b/S11's "is the load actually drawing current right now" fact
// (SAFETY_MODEL.md section 3: presence/absence only, never a magnitude
// guard) -- OR across all three channels' precomputed `present[n]`.
// `cur == NULL` conservatively reads as "no current present", same "unknown
// means the conservative default" convention every other input in this
// codebase uses.
//
// 2026-08-24: this used to recompute `amps[n] > i_present_a` itself, taking
// i_present_a as a parameter. Changed to read the already-decided
// `present[n]` fact instead (current_sense.c computes it via current_
// presence_policy.h, decoupled from k_ct_v_per_a) so this function no
// longer needs -- and no longer CAN accidentally reintroduce -- the
// dependency on k_ct_v_per_a that silently disabled S3/S9/S11/S6b whenever
// a channel's CT scale factor was never commissioned. See current_
// presence_policy.h for the full reasoning.
static inline bool current_any_present(const current_snapshot_t *cur)
{
    if (cur == NULL) {
        return false;
    }
    return cur->present[0] || cur->present[1] || cur->present[2];
}

// RETIRED 2026-09-24 (owner decision: "the safety limits should be the
// same"): no guard reads the result of this gate any more (S1 is always
// abs_max_temp_c); kept host-tested because safety_core.c still computes it.
// S1's firing-ceiling gate (SAFETY_MODEL.md section 4, S1 /
// docs/GUARD_TEST_MATRIX.md section 6). `have_ceiling` is link_task_get_
// firing_ceiling()'s own already-bounds-checked fact (link_frame_ceiling_
// is_active() ran at RX time, in link_task.c, before the value was ever
// stored); `context_valid` is safety_core.c's own already-computed "stale
// context is no context" fact (SAFETY_MODEL.md section 5 rule 2,
// CONTEXT_MAX_AGE_MS in safety_core.c). SAFETY_CMD_SET_FIRING_CEILING is sent
// "repeated in every context frame's shadow" (CommonFW/docs/LINK_PROTOCOL.md
// section 4), so it shares PUSH_CONTEXT's own liveness contract rather than
// needing an independent staleness clock of its own.
//
// A pure one-line AND, factored out (rather than inlined at the one call
// site in safety_core.c) for the same reason context_reduce_zones()/
// current_any_present() are pure functions here rather than inline code in
// safety_core_build_input(): it is the isolation-legal, host-testable half of
// wiring SET_FIRING_CEILING, and it is short precisely because the actual
// bounds-checking work already happened elsewhere (link_frame_ceiling_
// is_active() at RX time) -- this only decides whether an already-valid fact
// is still fresh enough to act on.
//
// On link loss (or a version-mismatch DEGRADED_NO_CONTEXT, folded into
// context_valid the same way safety_core_build_input() already folds it for
// every other context-dependent input), this returns false and S1 reverts to
// abs_max_temp_c alone -- the same "goes inactive, not pessimistic" treatment
// every other context-consuming guard (S2/S3/S4/S10) already gets, rather
// than either trusting a stale ceiling forever (a hazard: a ceiling
// tightened for a bisque firing silently still capping a cone-10 firing hours
// later) or dropping S1 to some invented unclamped state -- abs_max_temp_c is
// never unclamped, it is the hard, always-commissioned backstop this falls
// back to.
static inline bool link_firing_ceiling_should_apply(bool have_ceiling, bool context_valid)
{
    return have_ceiling && context_valid;
}

// S13's sample_counter_advancing (SAFETY_MODEL.md section 4, S13 /
// docs/GUARD_TEST_MATRIX.md section 6 row S13 -- the field the row calls "a
// one-step plumbing gap": borrowed_zone_index has been a real config_store
// field for a while, but nothing read it back out against a context frame).
// Finds the borrowed zone by `zone_index` -- NOT by `zones[]` array position:
// link_frame_unpack_context() (link_frame.c) fills zones[] in wire order, so
// a given zone_index can land at any array slot from one frame to the next --
// and compares its `sample_counter` against the caller's own remembered
// last-seen value for that zone_index, updating it in place. The comparison
// itself is pure/host-testable; safety_core.c owns the actual state
// (*last_counter/*last_counter_known must persist across ticks, which this
// function cannot do itself without file-static storage of its own -- and
// snapshots.h's whole reason for existing here is to stay a pure, stateless
// reduction, matching context_reduce_zones()/current_any_present() above).
//
// have_index is CONFIG_STORE_SET_BORROWED_ZONE_INDEX: an uncommissioned index
// has no zone to scan for, and 0 is both the zero-init sentinel and a
// legitimate real zone id, so "unset" cannot be told apart from "zone 0" any
// other way (same reasoning tc_placement_valid uses for tc_placement_mode).
//
// A zone missing from this tick's context (context_valid false, or the zone
// simply absent from zones[]) reads as "not advancing" WITHOUT touching
// *last_counter/*last_counter_known -- SAFETY_MODEL.md's S13 is exactly
// "context frames arriving AND sample_counter has not advanced", so a
// borrowed zone that stops being reported at all is the same fault, not a
// free pass; leaving the remembered state untouched means a single-tick drop
// followed by the zone reappearing compares against the value from before
// the drop, not a false "just started" reset that would silently clear an
// otherwise-continuous stall.
static inline bool context_borrowed_sample_counter_advancing(const context_snapshot_t *ctx, bool context_valid,
                                                               bool have_index, uint8_t borrowed_zone_index,
                                                               bool *last_counter_known, uint8_t *last_counter)
{
    if (!context_valid || !have_index || ctx == NULL) {
        return false;
    }
    uint8_t n = ctx->zone_count;
    if (n > CONTEXT_SNAPSHOT_MAX_ZONES) {
        n = CONTEXT_SNAPSHOT_MAX_ZONES; /* defensive -- ctx is caller-trusted here, but never overrun */
    }
    for (uint8_t i = 0; i < n; i++) {
        const context_zone_t *z = &ctx->zones[i];
        if (z->zone_index != borrowed_zone_index) {
            continue;
        }
        bool advancing = *last_counter_known && (*last_counter != z->sample_counter);
        *last_counter = z->sample_counter;
        *last_counter_known = true;
        return advancing;
    }
    return false;
}

// PN-01: the borrowed zone's reading as a guard temperature input. True (and
// *out_c / *out_fault_bits filled) only when the context is valid, the zone is
// present, flagged MEASURED_VALID and its measured_c is finite
// (a stalled sample_counter is deliberately NOT checked here: S13 owns that,
// graduated WARN then trip). Anything else -> false, and
// the caller must present the reading as invalid (S5 then handles blindness).
static inline bool context_borrowed_guard_reading(const context_snapshot_t *ctx, bool context_valid,
                                                  bool have_index, uint8_t borrowed_zone_index,
                                                  float *out_c, uint8_t *out_fault_bits)
{
    if (!context_valid || !have_index || ctx == NULL) {
        return false;
    }
    uint8_t n = ctx->zone_count;
    if (n > CONTEXT_SNAPSHOT_MAX_ZONES) {
        n = CONTEXT_SNAPSHOT_MAX_ZONES;
    }
    for (uint8_t i = 0; i < n; i++) {
        const context_zone_t *z = &ctx->zones[i];
        if (z->zone_index != borrowed_zone_index) {
            continue;
        }
        if ((z->flags & CONTEXT_ZONE_FLAG_MEASURED_VALID) == 0u || !isfinite(z->measured_c)) {
            return false;
        }
        *out_c = z->measured_c;
        *out_fault_bits = z->tc_fault;
        return true;
    }
    return false;
}

// Borrowed-channel type mismatch (docs/THERMOCOUPLE.md "Type checking a
// borrowed channel", docs/CONFIG_REFERENCE.md's borrowed_type_expected row,
// THERMOCOUPLE.md's own open checklist item "Borrowed tc_type compared
// against borrowed_type_expected"). This was a real gap: borrowed_type_
// expected has been a live config_store field (config_params.c param
// 0x0210) since before S13 landed, and the context frame has always carried
// each zone's tc_type (kilnlink_context.h, wire offset 11 of the per-zone
// block) -- nothing ever read the two against each other. Not a
// SAFETY_MODEL.md guard (no S-number, no trip, no WARN level in the guard
// table) -- it is a diagnostic: "someone reconfigured the borrowed channel's
// sensor type on the main board since commissioning", which invalidates the
// plausibility ranges max31856_tc_range_policy.c built for the type that WAS
// expected. Left to the caller (safety_core.c) to decide what to do with a
// true result (this codebase's convention: log it, same as any other
// non-tripping diagnostic) -- this function only answers the pure question.
//
// Same zone_index-not-array-position lookup as context_borrowed_sample_
// counter_advancing() above (link_frame_unpack_context() does not guarantee
// wire-order == array-slot stability across ticks), and the same "missing
// zone reads as no-mismatch, not a spurious clear" choice: a zone briefly
// absent from a frame says nothing about its tc_type, so this returns false
// rather than either latching the last known answer or asserting a fresh
// one. have_index is gated the identical way (CONFIG_STORE_SET_BORROWED_
// ZONE_INDEX) -- with no borrowed zone commissioned there is no channel to
// compare, matching sample_counter_advancing's own "return false" for that
// case rather than inventing a "mismatch because unknown" reading.
static inline bool context_borrowed_type_mismatch(const context_snapshot_t *ctx, bool context_valid,
                                                    bool have_index, uint8_t borrowed_zone_index,
                                                    uint8_t borrowed_type_expected)
{
    if (!context_valid || !have_index || ctx == NULL) {
        return false;
    }
    uint8_t n = ctx->zone_count;
    if (n > CONTEXT_SNAPSHOT_MAX_ZONES) {
        n = CONTEXT_SNAPSHOT_MAX_ZONES; /* defensive -- ctx is caller-trusted here, but never overrun */
    }
    for (uint8_t i = 0; i < n; i++) {
        const context_zone_t *z = &ctx->zones[i];
        if (z->zone_index != borrowed_zone_index) {
            continue;
        }
        return z->tc_type != borrowed_type_expected;
    }
    return false;
}

// --- AT: every thermocouple is an in-chamber TC (owner decision 2026-11-19) ---
// tc_source is deprecated. The Pico's own J7 TC and EVERY zone reading in the
// PUSH_CONTEXT frame (active or idle) feed the over-temperature guards. A zone
// reading counts as WORKING only when ALL of these hold:
//   - context_valid (the caller's CONTEXT_MAX_AGE_MS collapse);
//   - S6b is not active (link up);
//   - CONTEXT_ZONE_FLAG_MEASURED_VALID is set and measured_c is finite;
//   - tc_fault has none of OPEN / OVUV / TCRANGE;
//   - sample_counter advanced within stale_s (per-zone tracker below);
//   - the value is inside the plausibility range for the zone's tc_type.
// Anything else is NOT working: it is excluded from the hottest-of reduction
// (never treated as a safe/cool value) and the guards treat it as "no reading".
#define CONTEXT_ZONE_FAULT_OPEN    0x01u
#define CONTEXT_ZONE_FAULT_OVUV    0x02u
#define CONTEXT_ZONE_FAULT_TCRANGE 0x40u
#define CONTEXT_ZONE_FAULT_MASK \
    (CONTEXT_ZONE_FAULT_OPEN | CONTEXT_ZONE_FAULT_OVUV | CONTEXT_ZONE_FAULT_TCRANGE)

typedef bool (*context_plausible_fn)(uint8_t tc_type, float tc_c);

// Per-zone sample_counter tracker, indexed by zone_index (0..MAX-1), not by
// array position. known is false until the zone has been seen once this boot.
// j7ride liveness proof (owner 2026-12-20): a forwarded zone is "proven live" only while it is working AND
//   (b) its true conversion counter advanced within CONTEXT_PROVEN_CONV_WINDOW_MS, and
//   (c) while heat is requested, its float value changed within CONTEXT_PROVEN_VALUE_WINDOW_S of heat-requested time.
// Compile-time constants, deliberately not Pico params (no SET_PARAM surface, no range rules; changing them is a
// firmware change reviewed against the longest-identical-run diagnostic). The converter resolution is 1/128 C and the
// value is carried exactly in the float, so a live thermocouple changes its reported value whenever the temperature or the
// converter noise moves it one step; what keeps a healthy zone changing is controller ripple and cold-junction drift.
// A bit-identical run of 60 heat-requested seconds is treated as a stuck value. That figure is NOT yet measured on a
// kiln: it is to be confirmed against the longest-identical-run diagnostic (safety_core_zone_longest_identical_s).
#define CONTEXT_PROVEN_CONV_WINDOW_MS 3000u
#define CONTEXT_PROVEN_VALUE_WINDOW_S 60.0f
#define CONTEXT_LONGEST_RUN_MAX_S     65535u

typedef struct {
    uint8_t  last_counter;
    bool     known;
    bool     ever_advanced;
    uint32_t last_advance_ms;
    /* j7ride: conversion-counter and value-identity trackers (per zone_index). */
    uint8_t  last_conv;
    bool     conv_known;
    bool     conv_ever_advanced;
    uint32_t conv_advance_ms;
    uint32_t last_value_bits; /* bit pattern of the last measured_c, compared bit-for-bit */
    bool     value_known;
    uint32_t last_eval_ms;
    bool     eval_known;
    float    identical_run_s;    /* heat-requested seconds the value has stayed bit-identical */
    uint16_t longest_identical_s; /* longest such run seen since boot, saturating (diagnostic) */
} context_zone_track_t;

/* j7ride: forget the conversion-counter proof (a new ANNOUNCE / ESP session). Capability is re-earned from the first counter advance. */
static inline void context_zone_track_proof_reset(context_zone_track_t track[CONTEXT_SNAPSHOT_MAX_ZONES])
{
    for (uint8_t i = 0; i < CONTEXT_SNAPSHOT_MAX_ZONES; i++) {
        track[i].conv_known = false;
        track[i].conv_ever_advanced = false;
        track[i].value_known = false;
        track[i].identical_run_s = 0.0f;
    }
}

/* j7ride: called each tick with the snapshot's generation. A change forgets the proof (the frame being reduced is then the baseline). */
static inline bool context_proof_gen_sync(context_zone_track_t track[CONTEXT_SNAPSHOT_MAX_ZONES], uint8_t *last_gen, uint8_t ctx_gen)
{
    if (*last_gen == ctx_gen) {
        return false;
    }
    *last_gen = ctx_gen;
    context_zone_track_proof_reset(track);
    return true;
}

/* j7ride: true once any zone's conversion counter has advanced since the last reset (the ESP really has a DRDY provider). */
static inline bool context_zone_track_conv_capable(const context_zone_track_t track[CONTEXT_SNAPSHOT_MAX_ZONES])
{
    for (uint8_t i = 0; i < CONTEXT_SNAPSHOT_MAX_ZONES; i++) {
        if (track[i].conv_ever_advanced) {
            return true;
        }
    }
    return false;
}

/* j7ride: the Pico may use the proof only with a valid context, a peer >= 20 AND a real counter advance this session. */
static inline bool context_proof_capable(bool context_valid, bool conv_counter_valid,
                                         const context_zone_track_t track[CONTEXT_SNAPSHOT_MAX_ZONES])
{
    return context_valid && conv_counter_valid && context_zone_track_conv_capable(track);
}

typedef struct {
    float   hot_max_c;     /* hottest WORKING zone reading; meaningless when working_count == 0 */
    uint8_t working_count; /* zones passing every test above */
    bool    over_any;      /* MED-2: measured-valid finite zone above its type's max (or out-of-table type), no fault bits */
    float   over_c;        /* hottest such value */
    bool    stalled_any;   /* a zone is otherwise good but its sample_counter has not advanced in time */
    bool    working[CONTEXT_SNAPSHOT_MAX_ZONES]; /* by zone_index */
    bool    proven[CONTEXT_SNAPSHOT_MAX_ZONES];  /* j7ride: working AND conversion counter live AND value not stuck */
    uint8_t proven_count;
    float   proven_hot_max_c; /* hottest proven reading; meaningless when proven_count == 0 */
    float   c[CONTEXT_SNAPSHOT_MAX_ZONES];       /* measured_c where working[] */
    bool    open[CONTEXT_SNAPSHOT_MAX_ZONES];     /* M2: valid context, tc_fault has OPEN */
    bool    tcrange[CONTEXT_SNAPSHOT_MAX_ZONES]; /* valid context, tc_fault has TCRANGE and not OPEN (SR-33) */
} context_zone_reduction_t;

// Pure single-zone verdict. counter_fresh is the tracker's "advanced within
// stale_s" fact. plausible may be NULL only in tests that do not care.
static inline bool context_zone_working(const context_zone_t *z, bool context_valid, bool s6b_active,
                                         bool counter_fresh, context_plausible_fn plausible)
{
    if (z == NULL || !context_valid || s6b_active) {
        return false;
    }
    if ((z->flags & CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC) != 0u) {
        return false; /* MED-1: the Pico's own J7 echoed back is never an independent zone */
    }
    if ((z->flags & CONTEXT_ZONE_FLAG_MEASURED_VALID) == 0u || !isfinite(z->measured_c)) {
        return false;
    }
    if ((z->tc_fault & CONTEXT_ZONE_FAULT_MASK) != 0u) {
        return false;
    }
    if (!counter_fresh) {
        return false;
    }
    if (plausible != NULL && !plausible(z->tc_type, z->measured_c)) {
        return false;
    }
    return true;
}

// Updates every zone's sample_counter tracker from this tick's context and
// reduces to the hottest working reading. Trackers are only touched for zones
// present in the frame; a zone missing from a frame keeps its tracker (a
// single-tick drop does not forge a fresh "just advanced"). stale_s <= 0 is
// treated as 10 s.
static inline void context_reduce_hottest_ex(const context_snapshot_t *ctx, bool context_valid, bool s6b_active,
                                              uint32_t now_ms, float stale_s,
                                              context_zone_track_t track[CONTEXT_SNAPSHOT_MAX_ZONES],
                                              context_plausible_fn plausible, context_plausible_fn above_max,
                                              context_zone_reduction_t *out)
{
    if (out == NULL) {
        return;
    }
    out->hot_max_c = 0.0f;
    out->working_count = 0u;
    out->proven_count = 0u;
    out->proven_hot_max_c = 0.0f;
    out->stalled_any = false;
    out->over_any = false;
    out->over_c = 0.0f;
    for (uint8_t i = 0; i < CONTEXT_SNAPSHOT_MAX_ZONES; i++) {
        out->working[i] = false;
        out->proven[i] = false;
        out->c[i] = 0.0f;
        out->tcrange[i] = false;
        out->open[i] = false;
    }
    if (ctx == NULL || track == NULL) {
        return;
    }
    float stale = (stale_s > 0.0f) ? stale_s : 10.0f;
    uint8_t n = ctx->zone_count;
    if (n > CONTEXT_SNAPSHOT_MAX_ZONES) {
        n = CONTEXT_SNAPSHOT_MAX_ZONES;
    }
    bool have_hot = false;
    bool have_proven_hot = false;
    /* AT-14: a zone_index appearing more than once in one frame shares one tracker, so two
     * alternating frozen counters would look fresh forever. Such a zone never counts as working
     * (its values still feed the S1 over-range path below). */
    uint32_t seen_mask = 0u, dup_mask = 0u;
    for (uint8_t i = 0; i < n; i++) {
        uint8_t zi0 = ctx->zones[i].zone_index;
        if (zi0 < CONTEXT_SNAPSHOT_MAX_ZONES) {
            uint32_t bit = 1u << zi0;
            if ((seen_mask & bit) != 0u) {
                dup_mask |= bit;
            }
            seen_mask |= bit;
        }
    }
    for (uint8_t i = 0; i < n; i++) {
        const context_zone_t *z = &ctx->zones[i];
        uint8_t zi = z->zone_index;
        if (zi >= CONTEXT_SNAPSHOT_MAX_ZONES) {
            continue;
        }
        if ((z->flags & CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC) != 0u) {
            continue; /* MED-1: J7 entry counts toward S2 setpoint only (context_reduce_zones) */
        }
        context_zone_track_t *t = &track[zi];
        if (context_valid && !t->known) {
            t->last_counter = z->sample_counter;
            t->known = true;
        } else if (context_valid && t->last_counter != z->sample_counter) {
            t->last_counter = z->sample_counter;
            t->ever_advanced = true;
            t->last_advance_ms = now_ms;
        }
        bool fresh = t->ever_advanced && (float)(uint32_t)(now_ms - t->last_advance_ms) <= stale * 1000.0f;
        if ((dup_mask & (1u << zi)) != 0u) {
            fresh = false;
        }
        /* j7ride: conversion-counter + value-identity trackers (touched only on a valid context). */
        bool proof_live = false;
        if (context_valid) {
            if (!t->conv_known) {
                t->last_conv = z->conv_counter;
                t->conv_known = true;
            } else if (t->last_conv != z->conv_counter) {
                t->last_conv = z->conv_counter;
                t->conv_ever_advanced = true;
                t->conv_advance_ms = now_ms;
            }
            bool heat = (ctx->flags & (CONTEXT_FLAG_HEAT_REQUESTED | CONTEXT_FLAG_HEAT_OWNER_ACTIVE)) != 0u;
            float dt_s = 0.0f;
            if (t->eval_known) {
                uint32_t d = now_ms - t->last_eval_ms;
                dt_s = (d > 1000u) ? 1.0f : (float)d / 1000.0f; /* a gap is not identical-value time */
            }
            t->last_eval_ms = now_ms;
            t->eval_known = true;
            if ((z->flags & CONTEXT_ZONE_FLAG_MEASURED_VALID) != 0u && isfinite(z->measured_c)) {
                uint32_t bits;
                memcpy(&bits, &z->measured_c, sizeof(bits));
                if (!t->value_known || bits != t->last_value_bits) {
                    t->last_value_bits = bits;
                    t->value_known = true;
                    t->identical_run_s = 0.0f;
                } else if (heat) {
                    t->identical_run_s += dt_s;
                    float whole = t->identical_run_s;
                    uint16_t w = (whole >= (float)CONTEXT_LONGEST_RUN_MAX_S) ? (uint16_t)CONTEXT_LONGEST_RUN_MAX_S : (uint16_t)whole;
                    if (w > t->longest_identical_s) {
                        t->longest_identical_s = w;
                    }
                }
            }
            proof_live = ctx->conv_counter_valid && t->conv_ever_advanced &&
                         (uint32_t)(now_ms - t->conv_advance_ms) <= CONTEXT_PROVEN_CONV_WINDOW_MS &&
                         t->identical_run_s <= CONTEXT_PROVEN_VALUE_WINDOW_S;
        }
        if (context_valid && (z->tc_fault & CONTEXT_ZONE_FAULT_OPEN) != 0u) {
            out->open[zi] = true;
        }
        /* SR-33 (owner 2026-11-29): OPEN means open circuit, not over-range; OPEN|TCRANGE is not tcrange. */
        if (context_valid && (z->tc_fault & CONTEXT_ZONE_FAULT_TCRANGE) != 0u &&
            (z->tc_fault & CONTEXT_ZONE_FAULT_OPEN) == 0u) {
            out->tcrange[zi] = true;
        }
        if (context_zone_working(z, context_valid, s6b_active, fresh, plausible)) {
            /* AT-11: a duplicate zone_index keeps the hotter working value. */
            if (!out->working[zi]) {
                out->working[zi] = true;
                out->c[zi] = z->measured_c;
                out->working_count++;
            } else if (z->measured_c > out->c[zi]) {
                out->c[zi] = z->measured_c;
            }
            if (!have_hot || z->measured_c > out->hot_max_c) {
                out->hot_max_c = z->measured_c;
                have_hot = true;
            }
            if (proof_live) {
                if (!out->proven[zi]) {
                    out->proven[zi] = true;
                    out->proven_count++;
                }
                if (!have_proven_hot || z->measured_c > out->proven_hot_max_c) {
                    have_proven_hot = true;
                    out->proven_hot_max_c = z->measured_c;
                }
            }
        } else if (above_max != NULL && context_valid && !s6b_active &&
                   (z->flags & CONTEXT_ZONE_FLAG_MEASURED_VALID) != 0u && isfinite(z->measured_c) &&
                   (z->tc_fault & (CONTEXT_ZONE_FAULT_MASK & ~CONTEXT_ZONE_FAULT_TCRANGE)) == 0u &&
                   above_max(z->tc_type, z->measured_c)) {
            /* AT-17: a TCRANGE-flagged zone above its max still feeds S1 (a converter running out
             * of range upward is the hot case); OPEN/OVUV zones stay excluded. */
            /* MED-2: implausibly HIGH is not dropped; S1 sees it (freshness not required: a
             * high value is never made safer by being old). */
            if (!out->over_any || z->measured_c > out->over_c) {
                out->over_c = z->measured_c;
            }
            out->over_any = true;
        } else if (context_valid && !s6b_active && !fresh &&
                   (z->flags & CONTEXT_ZONE_FLAG_MEASURED_VALID) != 0u && isfinite(z->measured_c) &&
                   (z->tc_fault & CONTEXT_ZONE_FAULT_MASK) == 0u) {
            out->stalled_any = true;
        }
    }
}

static inline void context_reduce_hottest(const context_snapshot_t *ctx, bool context_valid, bool s6b_active,
                                           uint32_t now_ms, float stale_s,
                                           context_zone_track_t track[CONTEXT_SNAPSHOT_MAX_ZONES],
                                           context_plausible_fn plausible, context_zone_reduction_t *out)
{
    context_reduce_hottest_ex(ctx, context_valid, s6b_active, now_ms, stale_s, track, plausible, NULL, out);
}

// --- Link-task boundary getters ---------------------------------------------
// Declared here, not in link_task.h, for the same isolation reason as the
// pure functions above -- these three are implemented in link_task.c (their
// full doc comments live there / in link_task.h, which re-declares
// link_task_get_context_snapshot() and link_task_get_degraded_no_context()
// for link_task.c's own internal use and any other non-isolation-constrained
// caller). A matching prototype in two headers is ordinary, legal C -- the
// same trick reboot_announce.h already established for the ANNOUNCE_REBOOT
// grace-window fact (see safety_core.c's own header comment), applied here
// for context and link liveness, which need a snapshot-shaped and a
// boolean-shaped crossing respectively rather than reboot_announce.h's single
// timestamp.
bool link_task_get_context_snapshot(context_snapshot_t *out);
bool link_task_get_degraded_no_context(void);
// True iff link_task decoded a valid (CRC-passing, well-formed) kilnlink
// frame from the ESP within the last LINK_UP_RECENCY_MS (link_task.c) --
// a per-tick LEVEL, deliberately mirroring discrete_task_estop_pressed()'s
// own shape (safety_guard_input_t's own doc comment on link_up: "a level
// (true/false per tick), not a duration"). safety_guards.c's own
// s6b_link_down_elapsed_s accumulator is what turns this level into the
// real two-tier (10s soft / 120s hard) timeout -- this function only ever
// answers "is a frame arriving right now", never does the timeout math
// itself.
bool link_task_link_up(void);

// Milliseconds `relay_now_mask` (the context frame's instantaneous field, not
// `relay_recent_mask`'s already-ESP-computed OR-over-window) has been
// continuously nonzero across the sequence of PUSH_CONTEXT frames link_task
// has actually received, or 0 if it is not on right now. safety_core.c
// compares this against `correlation_window_s` (safety_guard_cfg_t) itself
// to produce S4's `relay_commanded_continuously` (SAFETY_MODEL.md section 4:
// "commanded on throughout the last correlation_window_s" -- an AND over the
// window, which neither wire mask alone answers: `relay_now_mask` is a single
// instant and `relay_recent_mask` is an OR, not an AND). Tracked in
// link_task.c because it is single-writer-safe there (link_task's own RX
// path is the only writer, matching s_context_frames_ok/bad's own
// documented reasoning) -- safety_core_build_input() is called from two
// different task contexts (safety_core_task's own tick, and
// safety_core_request_clear_trip() from link_task's CLEAR_TRIP handler), so
// it must never own a mutable time accumulator of its own.
uint32_t link_task_get_relay_on_continuous_ms(void);

// (0x09 is decoded-but-inert since 2026-09-24 -- no guard acts on this value.)
// The most recently decoded SAFETY_CMD_SET_FIRING_CEILING (0x09) value that
// link_frame_ceiling_is_active() judged an active ceiling (finite, strictly
// positive) -- link_task.c's RX handler already applies that bounds check
// before ever storing a value here, so a caller never has to re-check it.
// Returns false (and leaves `*out_firing_max_c` at 0.0f) if no such frame has
// ever been decoded this boot, OR the most recent one carried 0/NaN/negative
// (the wire's own "no firing" state) -- both collapse to the same "no active
// ceiling" answer, matching context_snapshot_t's own "valid == false means
// every other field is meaningless" convention. Deliberately NOT gated on
// link liveness or context freshness in here: that combination is
// safety_core.c's own job (link_frame_firing_ceiling_should_apply(),
// src/tasks/link_frame.h) using its own already-computed context_valid, the
// same division of labour link_task_get_context_snapshot() above already
// establishes (link_task publishes the raw fact, safety_core decides what
// "stale" means for it).
bool link_task_get_firing_ceiling(float *out_firing_max_c);

// The most recently decoded SAFETY_CMD_SET_CLOCK (0x0C) epoch, in Unix
// milliseconds, if link_frame_clock_epoch_is_plausible() judged it plausible
// at RX time. Purely diagnostic (LINK_PROTOCOL.md section 4: "no guard may
// ever read this clock") -- no consumer exists in this codebase yet (nothing
// here is time-based in a way that needs wall-clock time; trip timestamps
// stay in milliseconds-since-boot, per Frame D's own fixed wire layout), so
// this is published for a future log/diag consumer the same "exposed but
// unconsumed" way link_task_get_context_snapshot() originally was. Returns
// false (and leaves `*out_epoch_ms` at 0) if no plausible SET_CLOCK has ever
// been decoded this boot.
bool link_task_get_wall_clock_epoch_ms(uint64_t *out_epoch_ms);

#ifdef __cplusplus
}
#endif

#endif // SAFTYFW_SNAPSHOTS_H
