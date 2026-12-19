// config_store.h -- the safety processor's versioned, CRC'd configuration
// record. TODO.md Phase 9's "Config store: versioned, CRC'd, safe defaults,
// calibration_missing flag" and "Config writes refused while ARMED".
//
// Deliberately the SAME discipline as bootloader/metadata.h: a small
// append-only log of fixed-size, magic+CRC'd records inside one flash
// sector, "scan every slot, keep the highest seq among those whose own CRC
// validates" to find the current record, safe defaults (never a hard
// failure) when nothing in the sector validates. See metadata.h's own header
// comment for why an append-only log, not "two copies alternately
// overwritten", is the only scheme that is actually safe on NOR flash within
// a single erase-granularity sector.
//
// Split the same way metadata.h/.c vs bootloader/main.c and
// src/tasks/update_task.c are split: this file (config_store.c) is pure --
// no RTOS, no pico-sdk, no direct flash I/O, operates only on caller-supplied
// buffers -- so it is host-testable exactly like metadata.c
// (test/test_config_store.c). The real flash reads/writes, the ARMED check
// against relay_owner, and the tc_type/calibration_missing getters main.c
// and future callers actually use live in config_store_flash.c, which is
// NOT host-tested for the same reason update_task.c and bootloader/main.c
// are not: it needs a real RP2040 (XIP-mapped reads, flash_safe_execute()).
//
// --- Format version 2 (this pass) ------------------------------------------
//
// Version 1 held only `tc_type`, `calibration_missing` and `ct_cal[3]` in a
// 256 B record (16 slots/sector) -- nowhere near enough room for
// docs/CONFIG_REFERENCE.md sections 1-5's full commissioning surface. This
// pass:
//
//   - Grows CONFIG_STORE_RECORD_LEN 256 -> 512 B (8 slots/sector instead of
//     16 -- still ample, since a record is written only at commissioning,
//     not at runtime; docs/COMMISSIONING.md section 1.1).
//   - Adds every field in CONFIG_REFERENCE.md sections 1-5.
//   - Adds `fields_set`, a bitmask of CONFIG_STORE_SET_* flags marking which
//     of the handful of fields that have NO safe compiled-in default have
//     actually been commissioned. CONFIG_REFERENCE.md section 7 is explicit
//     that "no default may be a guess dressed as a value" -- for
//     `tc_source`, `borrowed_zone_index`, `tc_placement_mode`,
//     `abs_max_temp_c`, `ct_channel_map`, `max_rate_c_per_min` and
//     `mains_voltage_v`, every representable numeric value (including 0,
//     which is a perfectly plausible temperature or a deliberate "rate
//     limit off") is a value someone could have meant. A sentinel value
//     collides with that; a separate bit cannot, which is why this module
//     uses an explicit "is this set" bit per field rather than trying to
//     reserve a magic number out of each field's own range. Any consumer
//     that reads one of these fields MUST check the corresponding
//     CONFIG_STORE_SET_* bit before trusting the value; the raw bytes when
//     the bit is clear are documented in config_store_default()'s comment
//     but are not a promise -- only the bit is authoritative.
//     `max_rate_c_per_min` is a partial exception since 2026-09-05: the
//     compiled RECORD now carries CONFIG_STORE_DEFAULT_MAX_RATE_C_PER_MIN
//     (2x the fastest rising built-in-profile ramp) as its at-rest value
//     instead of a bare 0.0f. That does not make it an armed default,
//     though -- safety_core.c's safety_core_load_guard_cfg() (around lines
//     393-394) still forces the value the guard actually runs with to 0.0f
//     (S8 off) unless CONFIG_STORE_SET_MAX_RATE_C_PER_MIN has been set
//     through commissioning, so the "no safe compiled-in ARMED default"
//     rule this paragraph describes is otherwise unchanged for this field.
//   - Three-outcome load in config_store_unpack(), mirroring the discipline
//     KilnFW's NVS loaders use (see e.g. App/drivers/http/zones_http.c):
//       * stored format_version == CONFIG_STORE_FORMAT_VERSION (2): load
//         normally.
//       * stored format_version == 1 (the only older version that has ever
//         existed): migrate forward. `tc_type`, `calibration_missing`
//         (forced true regardless of what v1 held -- see below) and
//         `ct_cal[3]` are preserved; everything new is defaulted via
//         config_store_default(). `calibration_missing` STAYS true because a
//         migrated record was never commissioned against the new fields --
//         setting it false here would tell every guard added in this pass
//         "the operator confirmed these" when nobody ever did.
//       * stored format_version > CONFIG_STORE_FORMAT_VERSION (a future
//         record read by older/this firmware): REFUSE. Returns false, same
//         as a CRC failure, so the caller falls back to
//         config_store_default(). This is deliberately NOT "best effort
//         parse what we recognise": a v3 record's byte offsets are not
//         guaranteed to mean what v2 thinks they mean, so reinterpreting
//         them would produce a confident, plausible, WRONG threshold --
//         exactly the failure mode this outcome exists to prevent
//         (docs/COMMISSIONING.md section 1.1).
//   - Reserved tail still packed 0xFF (matching erased flash), so a later
//     field costs a pack/unpack change, not a layout move.
//
// What the original pass built: the record format, the pure pack/unpack/
// find-latest/next-write-slot logic, the pure ARMED-refusal decision, and
// tc_type wired as the first real consumer (replacing max31856.h's
// MAX31856_TC_TYPE_PLACEHOLDER call site in main.c), plus SAFETY_CMD_
// SET_CONFIG (0x16) as the wire command that actually sets tc_type.
//
// A later pass added `ct_cal`: three channels' worth of CT amps calibration
// constants, wired to SAFETY_CMD_SET_CT_CAL (0x19) / GET_CT_CAL (0x1A).
//
// This pass (v2) adds the record fields only -- staging/commit wire commands
// (`SET_PARAM`/`COMMIT_CONFIG`/`GET_PARAM`/`GET_CONFIG_PAGE`,
// docs/COMMISSIONING.md section 2) are a separate, later pass; nothing here
// wires a new getter for every new field, the same way v1's own landing did
// not wire getters for fields nothing consumed yet.
//
// --- 2026-08-24: `tc_type` joins the fields_set-gated set, for a DIFFERENT
// reason than the seven fields above ------------------------------------
//
// `tc_type` is not a "no safe default" field -- it keeps CONFIG_STORE_
// DEFAULT_TC_TYPE (K) exactly as before, and every read site
// (config_store_get_tc_type(), max31856_configure()'s caller) still gets a
// usable byte with no bit check required. What it lacked, until now, was any
// way to tell "an operator commissioned Type K" apart from "nobody has ever
// touched this, it defaulted to K" -- and those two states are NOT merely
// similar, they are byte-for-byte IDENTICAL in the record, which is a
// sharper problem than any of the seven no-safe-default fields have (an
// unset abs_max_temp_c at least reads back as the suspicious value 0.0).
// max31856_tc_range_policy.h's per-type plausibility band is the first real
// consumer that cares about this distinction: a genuinely commissioned type
// earns its own tight datasheet band, but asserting that same tight band
// against a value nobody ever confirmed is a check dressed as more precise
// than it can honestly be. CONFIG_STORE_SET_TC_TYPE exists so that consumer
// (and any future one) can tell the two states apart.
// config_params_all_required_set() below now includes CONFIG_STORE_SET_
// TC_TYPE in its required mask, for the same "surfaced, not silently
// permissive" reason the six/seven original fields are there: this is the
// existing, already-wired channel (calibration_missing -> DIAG's
// CALIBRATION_MISSING bit -> link_task.c) for telling an operator/GUI "this
// board has not been fully commissioned" -- not tc_type's own separate wire
// flag, because no such per-field flag exists on the wire and this pass adds
// none.
#ifndef SAFTYFW_CONFIG_STORE_H
#define SAFTYFW_CONFIG_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flash_layout.h" // bootloader/ -- SAFTYFW_CONFIG_STORE_FLASH_SIZE

#ifdef __cplusplus
extern "C" {
#endif

// One flash-programming page family, and the record size -- same reasoning
// as BOOTLOADER_METADATA_RECORD_LEN (metadata.h): page-aligned writes are
// the simplest correct thing on NOR flash. 512 B is enough for every field
// in CONFIG_REFERENCE.md sections 1-5 with ~300 B of reserved room to spare
// (see config_store.c's REC_OFF_* layout comment) -- see `reserved` below.
#define CONFIG_STORE_RECORD_LEN 512u
#define CONFIG_STORE_SLOTS_PER_SECTOR \
    (SAFTYFW_CONFIG_STORE_FLASH_SIZE / CONFIG_STORE_RECORD_LEN) // 8

// Sentinel: no record slot chosen / nothing found -- same convention as
// BOOTLOADER_METADATA_NO_SLOT.
#define CONFIG_STORE_NO_SLOT ((size_t)-1)

// "KLC1" ("KiLn Config 1") packed little-endian, same convention as
// BOOTLOADER_METADATA_MAGIC's "KLN1" -- distinct from that magic and from
// any kilnlink/link_frame magic. The magic does NOT change with
// format_version -- it identifies "this is a config_store record of some
// version", and format_version is what says which one.
#define CONFIG_STORE_MAGIC 0x4B4C4331u
#define CONFIG_STORE_FORMAT_VERSION 3u

// The one prior format version this module knows how to migrate FORWARD
// from. Not "the previous version" in a generic sense -- if a v3 ever
// exists, this module's job is still only "migrate v1, load v2, refuse
// anything newer than v2"; a hypothetical future pass that bumps
// CONFIG_STORE_FORMAT_VERSION again also grows this migration chain, it does
// not just redefine this macro.
#define CONFIG_STORE_FORMAT_VERSION_V1 1u

// The second prior format version, added by the zone_ct_channel pass
// (docs/CT_CHANNEL_MASK.md step 2). v2 is the layout in which
// fields_set was a uint16_t at offset 12 and every field from tc_source
// onward sat 2 bytes earlier than it does in v3; its CRC covered bytes
// [0, REC_V2_OFF_CRC) == [0, 504) -- the same region v3 uses, over
// different contents, which is exactly why the format_version field (not
// the CRC, and not the record length) is what discriminates them. Both
// prior versions are migrated FORWARD, never written: config_store_pack()
// only ever emits CONFIG_STORE_FORMAT_VERSION.
#define CONFIG_STORE_FORMAT_VERSION_V2 2u

// Safe, documented default -- matches max31856.h's own doc comment on
// MAX31856_TC_TYPE_PLACEHOLDER: Type K is the "does not crash, does not
// claim precision it cannot have" placeholder, not a claim that K is correct
// for any given installation.
#define CONFIG_STORE_DEFAULT_TC_TYPE 0x03u // MAX31856_TC_TYPE_K -- duplicated
                                            // as a literal, not #included,
                                            // because max31856.h is an
                                            // application-layer driver header
                                            // and this module must stay as
                                            // dependency-free as metadata.h
                                            // is; config_store_flash.c (which
                                            // DOES know about max31856.h)
                                            // asserts the two agree.

// S8 sanity-rate guard code default -- 2x the fastest RISING ramp_c_per_hr
// found across all 28 KilnFW built-in profiles (firmware/KilnFW/App/drivers/
// profiles_builtin_table.inc). S8 (safety_guards.c) is a strictly rising-rate
// guard -- it compares the signed temperature delta against the threshold,
// so it can only ever trip while the setpoint is climbing, never while it is
// falling. That means only segments whose target_c is ABOVE the previous
// segment's target_c (or above the start temperature, for a profile's first
// segment) are legitimate basis candidates; a segment's declared
// ramp_c_per_hr is the same field regardless of direction, so a fast COOLING
// segment (target_c dropping) must be excluded even though its number is
// large. The four tied 9999.0 C/hr segments (e.g. "FSCGCL" -- Shimbo Crystal
// Celestite Schedule) are all crash-COOL segments (target_c below the
// previous segment's), so none of them qualify. The fastest RISING segments
// across all 28 profiles are two tied 999.0 C/hr steps in "FSCGB1" (Shimbo
// Crystal Holding Pattern 2), both part of its holding-pattern dwell
// cycling: 1050 C to 1075 C, and 1075 C to 1100 C -- so 999.0 / 60 * 2 =
// 33.3 C/min. Unlike CONFIG_STORE_DEFAULT_TC_TYPE
// this is NOT a "safe, documented default" in the same sense -- it is
// deliberately permissive (every shipped profile's actual rising ramp, at
// 2x, cannot trip it), decided 2026-09-05 to replace the previous "ships
// disabled" (0.0f) default. Still overridable through the normal
// commissioning path (0x0204 / CONFIG_STORE_SET_MAX_RATE_C_PER_MIN); a bench
// rig with a real measured max heating rate should commission its own
// tighter value rather than rely on this one.
#define CONFIG_STORE_DEFAULT_MAX_RATE_C_PER_MIN 33.3f

// docs/audits/s8_rate_guard_retune_2026-09-09.md: a hard floor/ceiling on any
// COMMISSIONED (nonzero) max_rate_c_per_min value, enforced in
// config_params.c regardless of who or what produced the number -- an
// operator's typo, a stale/mis-identified plant-model auto-derivation, or a
// compromised/buggy sender on the link. 0.0f (disabled/not-commissioned)
// always bypasses both bounds; it is the sentinel, not a rate.
//   FLOOR: the same audit measured the firmware's own 60s-window rate
//   estimator peaking at 7.69 C/min (raw per-sample: 9.92) across all 65
//   recorded bench captures, and the extended simulator at 13.1-13.5 C/min
//   at the faithful (power_scale=1) bench model. A guard tighter than this
//   floor would trip on ordinary recorded operation -- see
//   test_s8_rate_guard_bounds() (test_config_store.c) for the proof this
//   bound is load-bearing, not decorative.
#define CONFIG_STORE_MAX_RATE_C_PER_MIN_FLOOR   15.0f
//   CEILING: deliberately left ABOVE the historical 33.3 C/min default so a
//   hand-set legacy/manual value stays valid (backward compatibility), while
//   still refusing an obviously-wrong magnitude (e.g. a units slip such as
//   999 C/hr typed into a C/min field, or an auto-derivation that ran away
//   from a bad plant-model fit). A guard looser than this ceiling could miss
//   a genuine runaway.
#define CONFIG_STORE_MAX_RATE_C_PER_MIN_CEILING 60.0f

// Highest tc_type/borrowed_type_expected byte that is a real, linearized
// MAX31856 thermocouple type (MAX31856_TC_TYPE_T) -- duplicated as a literal
// for the same dependency-free reason CONFIG_STORE_DEFAULT_TC_TYPE's comment
// gives; config_store_flash.c asserts the two agree. Bytes above this select
// the part's Voltage Mode (CR1 TC TYPE[3:0] 0x08-0x0F, datasheet page 20's
// field table) rather than a linearized temperature -- see
// max31856_tc_type_policy.h's header comment for why max31856_configure()
// refuses them outright. config_store_unpack() (config_store.c) clamps any
// out-of-range byte it decodes from a CRC-valid record back to
// CONFIG_STORE_DEFAULT_TC_TYPE using this bound, as a defense-in-depth
// backstop independent of whatever wrote the record: today's two writers
// (link_task.c's SAFETY_CMD_SET_CONFIG, config_params.c's SET_PARAM/
// COMMIT_CONFIG for param 0x0105/0x0210) already bound the byte themselves
// before it reaches flash, but a CRC-valid record whose tc_type byte was
// garbled by something that still happens to leave the CRC intact, or a
// future writer that forgets to validate, must not be able to hand
// max31856_configure() a voltage-mode code just because the record it came
// from otherwise checks out.
#define CONFIG_STORE_TC_TYPE_MAX_REAL 0x07u // MAX31856_TC_TYPE_T

// Number of current-sense channels a config record carries calibration for --
// must equal current_task.c's channel count (3, one per ADC0/1/2). Not
// #included from anywhere hardware-specific: this module stays as
// dependency-free as the rest of it.
#define CONFIG_STORE_CT_CAL_NUM_CHANNELS 3u

// --- tc_source (CONFIG_REFERENCE.md section 1) ------------------------------
#define CONFIG_STORE_TC_SOURCE_OWN_J7        0u
#define CONFIG_STORE_TC_SOURCE_BORROWED_ZONE 1u
#define CONFIG_STORE_TC_SOURCE_BOTH          2u

// --- tc_placement_mode (CONFIG_REFERENCE.md section 1) ----------------------
// "Forced to CHAMBER_AGREED when tc_source is BORROWED_ZONE" and "rejected
// (not silently reconciled) if it contradicts tc_source" are both
// cross-field validation rules -- CONFIG_REFERENCE.md section 1 and
// docs/COMMISSIONING.md section 2 place that check at COMMIT_CONFIG, a later
// pass's wire command. This module stores whatever combination is asked of
// it; it does not itself referee tc_source vs tc_placement_mode.
#define CONFIG_STORE_TC_PLACEMENT_CHAMBER_AGREED    0u
#define CONFIG_STORE_TC_PLACEMENT_EXTERNAL_OVERHEAT 1u

// --- fields_set bits ---------------------------------------------------------
//
// One bit per field in CONFIG_REFERENCE.md section 1 (plus max_rate_c_per_min
// and mains_voltage_v from sections 2/3) that ships with NO compiled-in
// default. See this file's header comment above for why a bit, not a
// sentinel value, is the only correct way to represent "unset" for a field
// whose entire numeric range is plausible.
//
// ct_channel_map is one bit covering all CONFIG_STORE_CT_CAL_NUM_CHANNELS
// entries, not one bit per channel: CONFIG_REFERENCE.md section 1 describes
// it as confirmed by a single "one-relay-at-a-time" commissioning pass
// (CURRENT_SENSE.md section 5 step 2) that either has been done or has not --
// there is no meaningful "channel 0 confirmed, channel 1 not" partial state
// this store needs to represent as far as any GUARD is concerned.
//
// The wire, however, addresses each of the three channels as its OWN
// param_id (docs/COMMISSIONING.md section 2.1: 0x0106-0x0108), so SET_PARAM
// necessarily stages them one at a time. CONFIG_STORE_SET_CT_CHANNEL_MAP_0/
// _1/_2 below are that per-channel bookkeeping -- set by config_params.c's
// SET_PARAM handling as each channel arrives, never exposed on the wire and
// never consulted by any guard directly. CONFIG_STORE_SET_CT_CHANNEL_MAP
// itself (the bit guards and config_params_all_required_set() actually
// check) is DERIVED, not set directly by SET_PARAM: config_params.c's
// COMMIT_CONFIG handling sets it only once all three per-channel bits are
// present, so committing with only two of three channels staged leaves it
// unset (and therefore calibration_missing stays true) -- a half-populated
// map is exactly the "S3/S4 correlate against a channel nobody confirmed"
// failure CONFIG_REFERENCE.md section 1 warns is worse than no guard at
// all, since it "trips on healthy firings and stays quiet on the failure it
// exists to catch." Like every other fields_set bit, all four of these are
// monotonic -- a commit that fails to newly confirm the group does not
// un-confirm one a prior commit already did.
#define CONFIG_STORE_SET_TC_SOURCE           (1u << 0)
#define CONFIG_STORE_SET_BORROWED_ZONE_INDEX (1u << 1)
#define CONFIG_STORE_SET_TC_PLACEMENT_MODE   (1u << 2)
#define CONFIG_STORE_SET_ABS_MAX_TEMP_C      (1u << 3)
#define CONFIG_STORE_SET_CT_CHANNEL_MAP      (1u << 4)
#define CONFIG_STORE_SET_MAX_RATE_C_PER_MIN  (1u << 5)
#define CONFIG_STORE_SET_MAINS_VOLTAGE_V     (1u << 6)
#define CONFIG_STORE_SET_CT_CHANNEL_MAP_0    (1u << 7)
#define CONFIG_STORE_SET_CT_CHANNEL_MAP_1    (1u << 8)
#define CONFIG_STORE_SET_CT_CHANNEL_MAP_2    (1u << 9)

// tc_type -- added 2026-08-24, NOT for the "no safe default" reason the nine
// bits above exist. tc_type already has a real, safe compiled default (K,
// CONFIG_STORE_DEFAULT_TC_TYPE) and every existing reader (config_store_get_
// tc_type(), max31856_configure()) keeps working exactly as before whether
// or not this bit is set. What this bit exists for: a commissioned Type K
// and a never-touched, defaulted-to-K record are the SAME byte in the
// record, at every layer below this one -- there is no sentinel value to
// distinguish them the way abs_max_temp_c == 0 distinguishes "unset" (a
// plausible temperature IS 0, but at least it is a suspicious one; K is not
// a suspicious tc_type, it is the single most common real answer). The one
// consumer that cares about the distinction today is
// max31856_tc_range_policy.h's per-type plausibility band (see that file's
// header comment): a genuinely commissioned type earns its own tight
// datasheet band; an uncommissioned one gets only the widest band across all
// eight types, because asserting a tight band against a value nobody ever
// confirmed is precision this check cannot honestly claim. See this file's
// header comment above ("2026-08-24: tc_type joins...") for the full
// argument, including why config_params_all_required_set() below folds this
// bit into `calibration_missing` rather than inventing a second, tc_type-
// specific wire-visible flag.
#define CONFIG_STORE_SET_TC_TYPE             (1u << 10)

// max_expected_power_w -- added ROADMAP.md M12 "maximum expected kiln power"
// pass. Gated for the SAME reason tc_type is (config_store.h header comment
// above), not the "no safe default" reason the first ten bits exist: there is
// no guard reading this field today (it is a sanity/plausibility input for
// the commissioning UI only -- breakers are assumed sized for full load at
// 100% duty, this is NOT a derating input), so a stale/garbage byte at this
// offset in a record written before this field existed cannot silently
// mis-trip anything. It is still bit-gated rather than trusted unconditionally
// because 0 W (and the NaN/Inf garbage an old record's now-repurposed reserved
// bytes could otherwise decode as) is a nonsensical value for a real kiln, and
// this codebase's convention (config_store.h's own header comment) is that an
// old record's bytes at a newly-added offset are never trustworthy without an
// explicit bit saying an operator actually wrote them.
#define CONFIG_STORE_SET_MAX_EXPECTED_POWER_W (1u << 11)

// i_normal_a[0..2] -- COMMISSIONING_UX.md section 3.3, S14 over-current
// guard. THREE separate bits, deliberately NOT one group bit like
// CT_CHANNEL_MAP -- see that field's own comment and i_normal_a's struct
// comment above for why the two cases are opposite: a half-populated set of
// normals is a strictly correct partial result (the guard is honestly
// active on the channels measured so far), not an unsafe subset like a
// half-populated CT map would be.
#define CONFIG_STORE_SET_I_NORMAL_A_0         (1u << 12)
#define CONFIG_STORE_SET_I_NORMAL_A_1         (1u << 13)
#define CONFIG_STORE_SET_I_NORMAL_A_2         (1u << 14)

// ct_installed -- ROADMAP.md M12 "CTs are optional hardware" pass. ASKED
// (COMMISSIONING_UX.md section 3): required by config_params_all_required_set()
// like the no-safe-default fields, but for a different reason than either
// group above. ct_installed HAS a safe compiled default (1, installed) and
// every guard keeps working unchanged at that default -- what it does not
// have is a way for the firmware to observe the truth. Silently defaulting
// to "installed" would leave every CT-less board permanently uncommissionable
// (the state this pass exists to fix); silently defaulting to "not installed"
// would disarm S3/S9/S14 on a board that really does have CTs, which is far
// worse. So the question must be ANSWERED, not defaulted, and the bit is what
// records that an answer was given.
//
// THIS WAS THE LAST FREE BIT of the old uint16_t fields_set. That widening
// has now happened: fields_set is a uint32_t as of CONFIG_STORE_FORMAT_
// VERSION 3 (docs/CT_CHANNEL_MASK.md step 2), which is exactly the
// record-layout change plus format_version bump this comment predicted.
// Bits 20-31 are free again, and a new bit in that upper half is a drop-in
// (the record already carries all four bytes), not another version bump.
#define CONFIG_STORE_SET_CT_INSTALLED         (1u << 15)

// zone_ct_channel[0..2] -- docs/CT_CHANNEL_MASK.md. ONE group bit for
// all three zones, not three per-zone bits: unlike i_normal_a (where a
// half-measured set is a strictly correct partial result), a half-answered
// zone-to-channel map is an unsafe subset in exactly the way a
// half-populated ct_channel_map is -- a zone whose channel nobody confirmed
// would silently keep the compiled identity default while its siblings
// moved, which is a different, wrong kiln topology rather than a smaller
// one. So this bit is DERIVED at COMMIT_CONFIG once all three per-zone
// SET_PARAM writes have arrived, the same shape as
// CONFIG_STORE_SET_CT_CHANNEL_MAP (config_params_finalize_zone_ct_channel()).
//
// When the bit is CLEAR the stored bytes are not trusted at all: the record
// is read as "this board has never been commissioned per zone", and the
// effective map is DERIVED from the legacy ct_topology byte
// (config_store_effective_zone_ct_channel() below), so an already-
// commissioned PER_ZONE or SUMMED board's guard behaviour is unchanged by a
// firmware upgrade that merely adds this field.
#define CONFIG_STORE_SET_ZONE_CT_CHANNEL      (1u << 16)

// The three per-zone bookkeeping bits the group bit above is derived FROM,
// exactly mirroring CONFIG_STORE_SET_CT_CHANNEL_MAP_0/_1/_2. SET_PARAM sets
// one of these per zone as it arrives; nothing outside
// config_params_finalize_zone_ct_channel() and config_params_is_set() (which
// reports per-zone progress so an operator can see WHICH zone is still
// unanswered) may read them, and no guard may key off them -- the group bit
// is the only thing that licenses trusting the array.
#define CONFIG_STORE_SET_ZONE_CT_CHANNEL_0    (1u << 17)
#define CONFIG_STORE_SET_ZONE_CT_CHANNEL_1    (1u << 18)
#define CONFIG_STORE_SET_ZONE_CT_CHANNEL_2    (1u << 19)

// ct_topology (param 0x031F, CT_COMMISSIONING_PLAN.md step 3) and
// i_present_a_manual are NOT fields_set bits -- fields_set is completely
// full (the comment above CONFIG_STORE_SET_CT_INSTALLED is the last free
// bit). Unlike safety_tc_installed_marker/ct_installed_marker
// (config_store.c's REC_OFF_SAFETY_TC_INSTALLED/REC_OFF_CT_INSTALLED, which
// DO use an improbable marker byte), these two are plain 0/1 bytes -- see
// config_store.c's comment above REC_OFF_CT_TOPOLOGY for why a marker isn't
// needed here: this build only ever writes 0 or 1 to them
// (config_params.c's CHECK_U8_MAX(1u)/CHECK_TYPE(BOOL)), and both decoders
// only special-case the value 1 (SUMMED / manual==true); any other byte,
// including a legacy record's never-written 0xFF reserved-tail fill or an
// old record's zeroed 0x00, already falls through to the safe default
// (per_zone / auto-derive) without needing a distinct sentinel. (Fixed
// 2026-09-06, Opus review of 51c084f/c49bb0e finding 4 -- this comment
// previously claimed the marker-byte convention for both fields; the .c
// side was always right.) See config_store.c's unpack for the exact decode
// and config_store_record_t::ct_topology/i_present_a_manual below for the
// DECODED values guards and config_params.c see.
#define CONFIG_STORE_CT_TOPOLOGY_PER_ZONE 0u
#define CONFIG_STORE_CT_TOPOLOGY_SUMMED   1u

// config_store_derive_zone_ct_channel() -- the legacy ct_topology byte's
// equivalent zone-to-channel map, docs/CT_CHANNEL_MASK.md's
// "old record read by new firmware" rule. PER_ZONE (0) becomes the identity
// {0,1,2}; SUMMED (1) -- and, deliberately, ANY unrecognised byte -- becomes
// {2,2,2}.
//
// The "anything unrecognised becomes SUMMED" direction is NOT the same
// fall-through config_store_ct_channel_fitted() applies to a raw topology
// byte, and the difference is intentional: this function is only ever
// reached for a record whose ZONE_CT_CHANNEL bit is clear, where the
// topology byte has already been decoded and range-checked by unpack
// (config_store.c) to 0 or 1. The default arm therefore exists only as a
// structural backstop, and it points at the map with strictly FEWER
// independent thresholds (one pooled channel rather than three per-channel
// ones), which is the conservative collapse the plan requires.
static inline void config_store_derive_zone_ct_channel(uint8_t ct_topology, uint8_t out[3])
{
    if (ct_topology == CONFIG_STORE_CT_TOPOLOGY_PER_ZONE) {
        out[0] = 0u; out[1] = 1u; out[2] = 2u;
        return;
    }
    out[0] = 2u; out[1] = 2u; out[2] = 2u;
}

// config_store_ct_topology_from_zone_ct_channel() -- the reverse direction,
// docs/CT_CHANNEL_MASK.md's "new record read by old firmware" rule.
// Returns the legacy byte new firmware must keep writing so a downgraded
// board still reads something meaningful:
//   identity {0,1,2} (all three distinct) -> PER_ZONE
//   everything else                        -> SUMMED
// The collapse of a genuine SPLIT to SUMMED rather than PER_ZONE is the
// whole point and is deliberately lossy: old firmware reading PER_ZONE would
// arm each channel against a threshold sized for one zone while a shared CT
// hands it the sum of two, i.e. a guard that trips on healthy firings.
// SUMMED instead pools every normal against the one channel, which is
// blunter but never mis-scaled.
static inline uint8_t config_store_ct_topology_from_zone_ct_channel(const uint8_t zone_ct_channel[3])
{
    bool all_distinct = (zone_ct_channel[0] != zone_ct_channel[1]) &&
                        (zone_ct_channel[1] != zone_ct_channel[2]) &&
                        (zone_ct_channel[0] != zone_ct_channel[2]);
    if (all_distinct && zone_ct_channel[0] == 0u && zone_ct_channel[1] == 1u &&
        zone_ct_channel[2] == 2u) {
        return CONFIG_STORE_CT_TOPOLOGY_PER_ZONE;
    }
    return CONFIG_STORE_CT_TOPOLOGY_SUMMED;
}

// config_store_ct_channel_member_count() -- |member(ch)|, the number of
// zones that read channel `ch`. 0 means no zone claims the channel, i.e.
// nothing is wired behind it. S15 is gated on >= 2 (a genuinely SHARED
// channel) -- see safety_guards.c.
static inline uint8_t config_store_ct_channel_member_count(const uint8_t zone_ct_channel[3],
                                                            uint8_t ch)
{
    uint8_t n = 0u;
    for (uint8_t z = 0; z < 3u; z++) {
        if (zone_ct_channel[z] == ch) {
            n++;
        }
    }
    return n;
}

// config_store_ct_channel_fitted_map() -- the generalised form of
// config_store_ct_channel_fitted() below: a channel is fitted iff CTs are
// installed at all AND at least one zone claims it. Collapses exactly onto
// the topology-derived predicate for both legacy maps -- {0,1,2} makes all
// three channels fitted (PER_ZONE), {2,2,2} makes only channel 2 fitted
// (SUMMED) -- which is the backward-compatibility property the plan requires
// and test_config_store_zone_ct_channel.c proves case by case.
static inline bool config_store_ct_channel_fitted_map(uint8_t ch, bool ct_installed_effective,
                                                       const uint8_t zone_ct_channel[3])
{
    if (!ct_installed_effective) {
        return false;
    }
    return config_store_ct_channel_member_count(zone_ct_channel, ch) > 0u;
}

// config_store_ct_channel_fitted() -- THE single place that answers "does
// hardware channel `ch` (0-2) have a CT physically wired behind it". Two
// call sites used to encode this rule independently (safety_core.c's
// s_current_sensing_commissioned gate and its S14 per-channel amps_valid_
// for_ct loop) -- exactly the "reset one side of a pair" drift shape this
// codebase has shipped four times before (see safety_link_frames.c's
// boot_id_changed comment for the class). Every reader of "is this channel
// fitted" must call this function rather than re-deriving the rule inline,
// so the two/three/N call sites cannot drift apart again.
//
// `ct_installed_effective` is the CALLER-resolved answer to "are CTs
// installed on this board at all", with the CONFIG_STORE_SET_CT_INSTALLED
// fields_set gate already applied (an unanswered ct_installed question
// means "installed", the same safe default every other CT-optional-
// hardware check in this codebase uses -- see CONFIG_STORE_SET_CT_INSTALLED's
// own doc comment above). This function does not take fields_set/ct_installed
// raw and re-derive that gate itself, on purpose: the gate already has one
// documented owner (safety_core.c's `cts_disabled` local, load_guard_cfg's
// mirror of it) and this function's only job is the TOPOLOGY half of the
// rule, not a second copy of the fields_set gate.
//
// `ct_topology` is the raw/decoded config_store_record_t::ct_topology value
// (CONFIG_STORE_CT_TOPOLOGY_PER_ZONE or _SUMMED; any other byte, including a
// legacy/erased record's fill value, already decodes to PER_ZONE before it
// reaches here -- see this file's comment above CONFIG_STORE_CT_TOPOLOGY_
// PER_ZONE).
//
// Today's data model: a channel is fitted iff CTs are installed AND (this
// is PER_ZONE topology, where all three channels have their own CT, OR this
// is SUMMED topology and `ch` is the one shared CT's channel, index 2 --
// HARDWARE.md's "channel 3"/GPIO28). A later change is expected to replace
// the ct_topology-derived rule inside this function with a per-zone
// CT-selection lookup (each zone will pick which CT channel it uses, and
// "fitted" becomes "some zone selects this channel") -- this function is
// deliberately the seam that change will cut along: its signature stays a
// simple per-channel predicate, and every caller already goes through it
// rather than reading ct_installed/ct_topology directly, so that future
// swap touches this one body, not each call site.
static inline bool config_store_ct_channel_fitted(uint8_t ch, bool ct_installed_effective,
                                                    uint8_t ct_topology)
{
    if (!ct_installed_effective) {
        return false;
    }
    if (ct_topology == CONFIG_STORE_CT_TOPOLOGY_SUMMED) {
        return ch == 2u; // the one shared CT, wired to channel index 2
    }
    return true; // PER_ZONE (and any unrecognized/legacy byte, which decodes to PER_ZONE)
}

// True iff every bit in `mask` (some OR of CONFIG_STORE_SET_* above) is set
// in `rec->fields_set`. Small enough to inline; exists so call sites read as
// "is X commissioned" rather than repeating the `& / ==` bit-test idiom
// everywhere a caller wants to check one of these fields.
static inline bool config_store_field_is_set(const void *fields_set_ptr, uint32_t mask)
{
    // Takes the bitmask by pointer-to-uint16_t-castable-int rather than by
    // value so callers can write config_store_field_is_set(&rec.fields_set,
    // CONFIG_STORE_SET_TC_SOURCE) or, just as easily,
    // config_store_field_is_set((void*)(uintptr_t)rec.fields_set, ...) --
    // but the simplest and intended usage is the boolean expression form
    // below, kept for direct field reads without indirection:
    //   (rec.fields_set & CONFIG_STORE_SET_TC_SOURCE) != 0
    // This helper exists only for symmetry with future call sites that pass
    // the mask around; most code in this codebase uses the inline `&`
    // expression directly, which is why this helper is not exercised by its
    // own dedicated unit test -- it is a trivial, header-only convenience
    // wrapper over that same expression, not independent logic.
    // NOTE the pointee type: uint32_t as of CONFIG_STORE_FORMAT_VERSION 3.
    // Every caller must pass the address of a uint32_t
    // (config_store_record_t::fields_set, or a uint32_t local) -- passing a
    // uint16_t's address here reads two bytes past it, and the compiler
    // cannot catch that through the void*, which is why this note exists.
    uint32_t fields_set = *(const uint32_t *)fields_set_ptr;
    return (fields_set & mask) == mask;
}

// One channel's CT amps calibration -- a linear correction applied on top of
// current_sense.c's own physics-based conversion (zero_counts/k_ct_v_per_a/
// gain), fit by firmware/SimFW/tools/ct_calibration/'s bench sweep-and-fit
// runner against THIS firmware's own reported current_a (SAFETY_CMD_
// GET_STATUS's current field, read back over the existing kilnctrl UART
// link -- see that tool's README, "Readback path").
//
// `calibrated == false` means "no bench run has ever set this channel" and
// `gain`/`offset` are then IGNORED ENTIRELY -- ct_amps_cal.c falls back to
// the compiled-in IDENTITY (the raw reading, unmodified), never to any
// number stored here. This must be an explicit flag, not a gain==1/
// offset==0 convention, for exactly the reason firmware/SimFW/src/sim/
// ct_calibration.h's header comment gives for its own `calibrated` bool: a
// zero-initialized struct (gain 0, offset 0) would otherwise silently
// force every reading on that channel to 0 A, and "nobody calibrated this"
// would be indistinguishable from "this channel was measured to need
// gain=0" -- the single worst way an uncommissioned channel could fail,
// since S3/S4/S9 read current_a to decide whether current is flowing where
// it should not be. A blank/corrupt/unreadable config record (see
// config_store_default()) and any record written before this field existed
// (config_store_default()'s memset leaves it exactly this way) both decode
// as calibrated == false on every channel -- see config_store_unpack()'s
// handling of the wire bytes for exactly why 0x00 AND 0xFF both mean "not
// calibrated", not just one of them.
//
// `gain`/`offset` are meant to be stored ALREADY INVERTED, the same way
// firmware/SimFW/tools/gen_ct_cal_table.py inverts its fit before writing a
// compiled table: firmware/SimFW/tools/ct_calibration/calibrate_ct.py fits
// `measured_a = fit_gain * commanded + fit_offset` (commanded = the
// fixture's known true amps, measured_a = this firmware's own reported
// current_a). To correct a RAW reading back to true amps, the PC-side
// sender of SAFETY_CMD_SET_CT_CAL must invert that fit before transmitting:
// `gain = 1 / fit_gain`, `offset = -fit_offset / fit_gain` -- so that
// ct_amps_cal_apply()'s `corrected = gain * raw + offset` undoes the
// measured error exactly. This module has no way to enforce that inversion
// happened; it only stores and applies whatever two floats arrive.
typedef struct {
    bool  calibrated;
    float gain;
    float offset;
} config_store_ct_channel_cal_t;

typedef struct {
    uint16_t format_version;
    uint32_t seq; // log sequence number; config_store_find_latest() keeps the highest

    // Bitmask of CONFIG_STORE_SET_* -- see the block comment above. MUST be
    // checked before trusting any of the seven fields it covers; the raw
    // bytes underneath an unset bit are whatever config_store_default() or a
    // migrated v1 record happened to leave there (typically 0), never a
    // value to act on.
    // Widened from uint16_t to uint32_t at CONFIG_STORE_FORMAT_VERSION 3.
    // Bits 0-15 keep their exact meanings AND their exact positions, so a
    // v2 record's 16-bit value zero-extends into this field with no
    // remapping at all (config_store.c's v2->v3 migration branch).
    uint32_t fields_set;

    // --- CONFIG_REFERENCE.md section 1: commissioning ----------------------
    uint8_t  tc_source;           // CONFIG_STORE_TC_SOURCE_*; gated by _SET_TC_SOURCE
    uint8_t  borrowed_zone_index; // 0-2; gated by _SET_BORROWED_ZONE_INDEX
    uint8_t  tc_placement_mode;   // CONFIG_STORE_TC_PLACEMENT_*; gated by _SET_TC_PLACEMENT_MODE
    float    abs_max_temp_c;      // degC; gated by _SET_ABS_MAX_TEMP_C
    uint8_t  tc_type;             // one of MAX31856_TC_TYPE_* (max31856.h) --
                                   // this module does not validate the value
                                   // is a recognised type; that is
                                   // config_store_flash.c's job. STILL keeps
                                   // its v1 compiled default
                                   // (CONFIG_STORE_DEFAULT_TC_TYPE) -- every
                                   // existing reader gets a usable byte
                                   // whether or not commissioned -- but,
                                   // as of 2026-08-24, ALSO gated by
                                   // CONFIG_STORE_SET_TC_TYPE (see that
                                   // bit's own comment above for why a
                                   // compiled-default field still needed a
                                   // bit): a consumer that needs to tell
                                   // "operator commissioned K" apart from
                                   // "nobody ever touched this, it defaulted
                                   // to K" MUST check that bit; a consumer
                                   // that only wants a plausible byte to
                                   // hand max31856_configure() may keep
                                   // reading this field unconditionally, as
                                   // every call site already does.
    uint8_t  ct_channel_map[3];   // zone/relay id watched by each CT channel;
                                   // gated by _SET_CT_CHANNEL_MAP as a whole
    uint8_t  ct_installed;        // 0/1, param 0x0109 -- "are current
                                   // transformers physically fitted to this
                                   // board." Modelled on safety_tc_installed
                                   // above (same 0/1 shape, same "unknown
                                   // decodes to the strict state" marker
                                   // encoding in config_store.c) with ONE
                                   // deliberate difference: this one IS
                                   // fields_set-gated (_SET_CT_INSTALLED),
                                   // because COMMISSIONING_UX.md classifies
                                   // it ASKED -- whether a CT is bolted
                                   // around a wire is a hardware fact only
                                   // the person commissioning the board
                                   // knows, and neither answer is safe to
                                   // assume. The VALUE's default is 1
                                   // (installed = strict: ct_channel_map
                                   // stays required, every CT-fed guard
                                   // stays armed), so a record that never
                                   // answers behaves exactly as builds
                                   // before this field did.
                                   //
                                   // Only an EXPLICIT 0 (bit set AND value
                                   // 0) disables the CT-fed guards. See
                                   // safety_guard_input_t::current_sensing_
                                   // disabled for what "disabled" does to
                                   // S3/S4/S9/S14, and what it deliberately
                                   // does NOT do to S6b.
    uint8_t  safety_tc_installed; // 0/1, param 0x0211 -- "is the Pico's own
                                   // safety thermocouple physically wired
                                   // up." Default 1 (installed): the safe
                                   // default is "I expect a sensor and I
                                   // will trip if it is missing", not the
                                   // reverse. NOT fields_set-gated -- see
                                   // config_params.c's 0x0211 comment for
                                   // why 1 is a real, safe compiled default
                                   // rather than an unset-until-commissioned
                                   // flag. When 0, S5 (safety_guards.c)
                                   // downgrades a persistent bad-read streak
                                   // from TRIP to a permanent WARN (never
                                   // auto-promoted), and safety_core_request_
                                   // enable() unconditionally refuses the ON
                                   // direction -- the trade documented on
                                   // that function: S5 is only allowed to
                                   // stop trying to protect a sensor that
                                   // does not exist because the enable path
                                   // is the one refusing unconditionally
                                   // instead.
    bool     calibration_missing; // true until a real commissioning pass
                                   // clears it. A blank/corrupt/unreadable
                                   // store, and any record migrated forward
                                   // from v1, must also read back as true
                                   // here -- see config_store_default() and
                                   // config_store_unpack()'s v1 migration
                                   // path.

    // --- CONFIG_REFERENCE.md section 2: temperature guards ------------------
    float    firing_margin_c;         // degC, S1 -- INERT since the 2026-09-24
                                       // SET_FIRING_CEILING revert (owner: the
                                       // Pico must never run tighter than the
                                       // ESP); S1 is unconditionally
                                       // abs_max_temp_c. Still commissionable
                                       // and persisted (no
                                       // CONFIG_STORE_FORMAT_VERSION bump),
                                       // just never read by safety_guards.c.
    float    overshoot_margin_c;      // degC, S2
    uint32_t overshoot_time_s;        // s, S2
    float    max_rate_c_per_min;      // degC/min, S8; gated by _SET_MAX_RATE_C_PER_MIN --
                                       // "0 = off" in CONFIG_REFERENCE.md's
                                       // table is the FUNCTIONAL behaviour
                                       // (S8 stays disabled), but section 7
                                       // is explicit this ships genuinely
                                       // UNSET, not merely zero, so a GUI can
                                       // tell "nobody has looked at this yet"
                                       // apart from "someone measured and
                                       // deliberately left it off".
    uint32_t rate_window_s;           // s, S8
    uint32_t blind_grace_s;           // s, S5
    uint32_t frozen_window_s;         // s, S11
    float    tc_disagreement_c;       // degC, S10
    uint32_t tc_disagreement_time_s;  // s, S10
    float    tc_expected_offset_c;    // degC, S10
    float    cj_warn_c;               // degC, S12
    float    cj_max_c;                // degC, S12
    uint32_t cj_time_s;               // s, S12
    uint32_t borrowed_stale_s;        // s, S13
    uint32_t borrowed_stale_trip_s;   // s, S13
    uint8_t  borrowed_type_expected;  // MAX31856_TC_TYPE_*, S13 -- no
                                      // documented default in
                                      // CONFIG_REFERENCE.md beyond "the type
                                      // the borrowed channel is expected to
                                      // report"; reuses tc_type's own
                                      // documented K placeholder rather than
                                      // inventing a second one, and is NOT
                                      // one of the fields_set-gated fields:
                                      // CONFIG_REFERENCE.md section 1 does
                                      // not list it among the four/six
                                      // no-safe-default fields, and S13 is
                                      // itself only armed in BORROWED_ZONE/
                                      // BOTH mode (also fields_set-gated via
                                      // tc_source), so an uncommissioned
                                      // borrowed_type_expected cannot arm a
                                      // guard on its own.

    // --- CONFIG_REFERENCE.md section 3: current channels --------------------
    float    i_present_a;             // A, S3/S4/S9
    uint16_t zero_counts[3];          // ADC counts, S3/S4/S9 -- "measured",
                                       // re-measured at runtime after idle;
                                       // 0 is the documented placeholder,
                                       // same convention as k_ct_v_per_a
                                       // below, not fields_set-gated because
                                       // CONFIG_REFERENCE.md section 1 does
                                       // not list it among the no-safe-
                                       // default fields (it is expected to
                                       // be re-measured routinely, not set
                                       // once at commissioning).
    uint32_t correlation_window_s;    // s, S3/S4
    uint32_t stuck_on_time_s;         // s, S3
    uint32_t trip_verify_s;           // s, S9
    float    k_ct_v_per_a[3];         // V/A, power estimate AND the presence
                                       // threshold's domain conversion; gates
                                       // S14/S15 and S9 -- no documented
                                       // default ("--")
    float    gain[3];                 // dimensionless, R46/R43 trim
    float    mains_voltage_v;         // V; gated by _SET_MAINS_VOLTAGE_V --
                                       // same "0 is plausible, ships
                                       // genuinely unset" reasoning as
                                       // max_rate_c_per_min above
    uint32_t power_window_s;          // s

    // --- CONFIG_REFERENCE.md section 4: link and liveness --------------------
    uint32_t context_max_age_s;       // s, S2/S3/S4
    uint32_t link_timeout_s;          // s, S6b
    uint32_t link_dead_hard_s;        // s, S6b
    uint32_t mainfault_debounce_ms;   // ms, S6a
    uint32_t telemetry_period_ms;     // ms

    // --- CONFIG_REFERENCE.md section 5: timing and system ---------------------
    uint32_t startup_grace_s;         // s
    uint32_t estop_debounce_ms;       // ms
    uint32_t watchdog_timeout_ms;     // ms
    uint32_t config_check_period_s;   // s

    config_store_ct_channel_cal_t ct_cal[CONFIG_STORE_CT_CAL_NUM_CHANNELS];

    // Sanity/plausibility input only, ROADMAP.md M12 "maximum expected kiln
    // power" -- the operator's own estimate of the kiln's expected power draw
    // in watts, used only by the KilnFW commissioning UI to sanity-check
    // itself against wiring/breaker assumptions. Breakers are assumed sized
    // for full load at 100% duty per the owner's own framing; this is NOT a
    // derating input and NO SaftyFW guard trips on it -- it is captured and
    // persisted here only so it round-trips through GET_PARAM/GET_CONFIG_PAGE
    // like every other commissioning field. Gated by
    // CONFIG_STORE_SET_MAX_EXPECTED_POWER_W -- see that bit's own comment
    // above for why a "no guard reads this" field still needs the gate.
    float    max_expected_power_w;    // W; gated by _SET_MAX_EXPECTED_POWER_W

    // --- COMMISSIONING_UX.md section 3.3: S14 over-current guard (NEW) ------
    // i_normal_a[ch]: A, the per-channel current measured while that
    // channel's zone was the only one energized (ROADMAP M12's per-zone
    // measurement, zones_http.c). Individually fields_set-gated --
    // CONFIG_STORE_SET_I_NORMAL_A_0/_1/_2, deliberately THREE separate bits
    // rather than one group bit like CT_CHANNEL_MAP: a half-populated set of
    // normals is a strictly correct partial result (S14 active on the
    // channels measured so far, inactive on the rest), unlike a
    // half-populated CT map (which would be a guard watching a channel
    // nobody confirmed). 0.0f with the bit clear means "never measured" --
    // S14 must skip that channel entirely, never treat 0 as a real normal.
    float    i_normal_a[3];
    // overcurrent_pct/overcurrent_time_s: NOT fields_set-gated -- both have
    // real, documented defaults (150%, 30s) and follow the same "0 means
    // not configured, substitute the default" convention as gain[]/
    // power_window_s above, not the no-safe-default convention i_normal_a
    // uses.
    uint16_t overcurrent_pct;         // %, 0 -> 150 default
    uint32_t overcurrent_time_s;      // s, 0 -> 30 default

    // --- CT_COMMISSIONING_PLAN.md step 3: CT topology (NEW) ------------------
    // ct_topology: CONFIG_STORE_CT_TOPOLOGY_PER_ZONE (0, default) or _SUMMED
    // (1) -- param 0x031F. Already the DECODED value by the time any reader
    // outside config_store.c sees it (unpack applies the marker-byte
    // defaulting -- see this file's comment above CONFIG_STORE_CT_TOPOLOGY_
    // PER_ZONE); every reader may compare it directly against the two named
    // constants. Default per_zone reproduces every existing behaviour
    // unchanged -- S3/S4/S9 do not read this field at all, only S14/S15
    // (safety_guards.c) do.
    uint8_t ct_topology;

    // zone_ct_channel[z] -- which physical CT channel (0-2) zone z's current
    // is read on, params 0x0320-0x0322, docs/CT_CHANNEL_MASK.md. The
    // semantic INVERSE of ct_channel_map[ch] -> relay id above, and strictly
    // more expressive: many zones may name the same channel (they are summed
    // on it), which is what makes a two-shared-CT kiln representable at all.
    //   per-zone (today's default) : {0, 1, 2}
    //   summed on channel 2        : {2, 2, 2}
    //   split, z0+z1 on ch0, z2 ch1: {0, 0, 1}
    // ONLY trustworthy when CONFIG_STORE_SET_ZONE_CT_CHANNEL is set. Readers
    // must go through config_store_effective_zone_ct_channel() below rather
    // than reading this array directly, so an uncommissioned record falls
    // back to the ct_topology-derived map instead of the raw bytes.
    uint8_t zone_ct_channel[3];
    // i_present_a_manual: true once an operator has written i_present_a
    // directly via SET_PARAM (config_params.c's 0x0301 handler sets this
    // alongside the value) -- false means config_params_finalize_i_present_a()
    // (called at COMMIT_CONFIG, same timing as ct_channel_map's group bit) is
    // free to auto-derive i_present_a as half the smallest commissioned
    // i_normal_a[] whenever at least one zone normal is set. A manual write
    // always wins and is never overwritten by the auto-derivation, even if
    // i_normal_a changes afterward -- CT_COMMISSIONING_PLAN.md step 3's
    // "unless set by hand".
    bool    i_present_a_manual;

    // tc_offset_c: a calibration correction ADDED to the safety processor's
    // OWN MAX31856 hot-junction reading (thermo_task.c) before any guard, or
    // the wire telemetry, ever sees it -- owner request 2026-09-08 ("I should
    // be able to set the safety thermocouple type", scope-expanded to include
    // this offset in the same pass). NOT fields_set-gated: 0.0f (no
    // correction) is a genuinely safe default for an unset offset, unlike
    // abs_max_temp_c/tc_type, which have no safe compiled default at all --
    // and every pre-existing record's bytes at this now-carved-out offset are
    // 0x00 (this file's own hardware-confirmed note on REC_OFF_SAFETY_TC_
    // INSTALLED: config_store_default() memsets `reserved` to 0 and
    // config_store_pack() memcpy's it verbatim), which decodes as exactly
    // 0.0f -- no NaN/garbage hazard the way max_expected_power_w/i_normal_a
    // had to guard against. Deliberately distinct from tc_expected_offset_c
    // above: that field is S10's captured steady-state DISAGREEMENT between
    // the safety TC and a zone TC, compared but never applied to a reading;
    // this field changes what the safety processor believes its own sensor
    // says, which is why it carries the same "dangerous" risk rating as
    // tc_type in CONFIG_REFERENCE.md / the commissioning page. Range: like
    // tc_expected_offset_c, deliberately left UNBOUNDED beyond finiteness
    // (config_params.c's CHECK_F32_FINITE) -- no MAX31856 hardware offset
    // register backs this (it is a software correction, not a trim register
    // field), and CONFIG_REFERENCE.md/COMMISSIONING.md document no sign or
    // magnitude constraint for a calibration correction, so inventing one
    // would be exactly the "tight sensible bound this discipline forbids"
    // config_params.c's own header comment already argues against for this
    // field's sibling.
    float   tc_offset_c;

    // E-stop input polarity, param 0x0212 -- owner decision 2026-09-08.
    // DISCRETE_PIN_POLICY_ESTOP_ACTIVE_HIGH (0) or _ACTIVE_LOW (1); see
    // discrete_pin_policy.h for the full semantics and for why 0 is the
    // default in every direction (compiled default, legacy record, erased
    // flash) rather than something inferred from whatever byte happens to
    // be at this offset.
    //
    // 0 is not merely "the old behaviour" -- it is the polarity this bench
    // is physically wired for (GPIO9 measured LOW 2026-09-08 = healthy,
    // safe to fire) AND the only polarity under which a lost E-stop signal
    // is itself detectable: R10's pull-up floats a broken line HIGH, which
    // at ACTIVE_HIGH reads as STOP. Selecting ACTIVE_LOW trades that away,
    // permanently and unrecoverably in firmware.
    //
    // NOT fields_set-gated -- fields_set is completely full (see
    // CONFIG_STORE_SET_CT_INSTALLED's "LAST FREE BIT" comment above), and
    // this field does not need a bit: it has a genuinely safe compiled
    // default, so "never answered" and "answered 0" are the same state, the
    // same reasoning ct_topology/i_present_a_manual use.
    uint8_t estop_active_level;

    // Reserved, unused, packed as 0xFF (matches the erased-flash background,
    // same convention as metadata.h's per-slot reserved bytes). ~270 B of
    // headroom (config_store.c's REC_OFF_RESERVED..REC_OFF_CRC; one byte of
    // the original 300 was carved off the FRONT of this block for
    // safety_tc_installed, 4 more for max_expected_power_w, 16 more (3xF32
    // i_normal_a + U16 overcurrent_pct + U32-on-wire-but-U16-tagged
    // overcurrent_time_s) for S14, 1 more for ct_installed, 2 more
    // (ct_topology + i_present_a_manual, both 1-byte markers) for CT_
    // COMMISSIONING_PLAN.md step 3, and 4 more (F32) for tc_offset_c above --
    // see REC_OFF_SAFETY_TC_INSTALLED / REC_OFF_MAX_EXPECTED_POWER_W /
    // REC_OFF_I_NORMAL_A / REC_OFF_CT_TOPOLOGY / REC_OFF_TC_OFFSET_C in
    // config_store.c) -- adding a field later is a struct/pack/unpack/
    // host-test change, not a layout change, same as metadata.h's own
    // signature/sig_required reservation.
    // Safety TC protection-tube (sheath) lag time constant, seconds, param
    // 0x010B (TC sheath lag, 2026-10-16). 0 = bare TC, no compensation (the
    // pre-existing behaviour, bit for bit). 1..CONFIG_PARAMS_TC_SHEATH_TAU_MAX_S
    // runs the tc_lag_comp lead estimate in thermo_task; S1 and the overshoot
    // guard then check raw + max(0, lead), the conservative of raw and
    // compensated. Not fields_set-gated: 0 is the safe compiled default, and
    // unpack decodes any stored value above the max (legacy 0xFFFF reserved
    // fill) as 0. Carved from the front of the reserved tail.
    uint16_t tc_sheath_tau_s;

    uint8_t  reserved[262];
} config_store_record_t;

// config_store_effective_zone_ct_channel() -- THE single place "which CT
// channel does each zone read" is answered. Every consumer (guards, the
// fitted predicate below, the ESP-side sweep via the wire params) must come
// through here rather than reading rec->zone_ct_channel directly, so the
// "bit clear means derive from ct_topology" rule cannot be forgotten at one
// call site and remembered at another -- this repo's "reset one side of a
// pair" bug class, closed structurally.
static inline void config_store_effective_zone_ct_channel(const config_store_record_t *rec,
                                                           uint8_t out[3])
{
    if (rec == NULL) {
        config_store_derive_zone_ct_channel(CONFIG_STORE_CT_TOPOLOGY_PER_ZONE, out);
        return;
    }
    if ((rec->fields_set & CONFIG_STORE_SET_ZONE_CT_CHANNEL) != 0u) {
        out[0] = rec->zone_ct_channel[0];
        out[1] = rec->zone_ct_channel[1];
        out[2] = rec->zone_ct_channel[2];
        return;
    }
    config_store_derive_zone_ct_channel(rec->ct_topology, out);
}

// config_store_backfill_legacy_ct_topology() -- docs/CT_CHANNEL_MASK.md
// step 3, the "new record read by old firmware" rule. New firmware must keep
// the legacy ct_topology byte in sync with whatever zone_ct_channel says on
// EVERY write, so a board downgraded to firmware that has never heard of
// zone_ct_channel still reads a meaningful topology out of the same record.
// The derivation is exactly the reporting one
// (config_store_ct_topology_from_zone_ct_channel() above), so a genuine
// SPLIT collapses to SUMMED and never to PER_ZONE.
//
// Gated on the group bit: with ZONE_CT_CHANNEL clear the stored zone bytes
// are the compiled/derived default rather than an operator answer, and
// ct_topology is then the AUTHORITATIVE side of the pair -- deriving in that
// direction would let the default map overwrite a commissioned SUMMED board
// with PER_ZONE. With the bit set the zone map is authoritative and this is
// a pure projection of it.
//
// Deliberately does NOT touch ct_channel_map: despite the similar name that
// field is channel -> RELAY id (which relay each CT channel watches),
// confirmed by its own one-relay-at-a-time commissioning pass, not a
// restatement of zone -> channel. Synthesising it from zone_ct_channel would
// overwrite operator-confirmed wiring facts with a guess.
//
// Idempotent, NULL-safe, and byte-for-byte a no-op for both legacy maps
// (identity {0,1,2} already implies PER_ZONE, {2,2,2} already implies
// SUMMED) -- test_config_store_zone_ct_channel.c proves that on packed
// records.
static inline void config_store_backfill_legacy_ct_topology(config_store_record_t *rec)
{
    if (rec == NULL) {
        return;
    }
    if (!config_store_field_is_set(&rec->fields_set, CONFIG_STORE_SET_ZONE_CT_CHANNEL)) {
        return;
    }
    rec->ct_topology = config_store_ct_topology_from_zone_ct_channel(rec->zone_ct_channel);
}

// config_store_ct_channel_fitted_rec() -- CT audit 2026-10-14 HIGH-1: the
// RECORD-aware fitted predicate every guard path must use. When the operator
// has committed a zone_ct_channel map (CONFIG_STORE_SET_ZONE_CT_CHANNEL set)
// the map is authoritative (a channel is fitted iff some zone claims it);
// only with the bit clear does the legacy ct_topology rule apply. The
// back-fill in config_store_backfill_legacy_ct_topology() collapses every
// split map to SUMMED, so the topology-only predicate called a committed
// {0,0,1} map "channel 2 only" and blinded S3/S9/S6b/S11/S14/S15 on the
// channels that actually carry the CTs. This only WIDENS what guards see for
// split maps; for both legacy maps it is bit-identical to the old rule.
static inline bool config_store_ct_installed_effective(const config_store_record_t *rec)
{
    return ((rec->fields_set & CONFIG_STORE_SET_CT_INSTALLED) == 0u) || (rec->ct_installed != 0u);
}

static inline bool config_store_ct_channel_fitted_rec(const config_store_record_t *rec, uint8_t ch)
{
    bool installed = config_store_ct_installed_effective(rec);
    if ((rec->fields_set & CONFIG_STORE_SET_ZONE_CT_CHANNEL) != 0u) {
        return config_store_ct_channel_fitted_map(ch, installed, rec->zone_ct_channel);
    }
    return config_store_ct_channel_fitted(ch, installed, rec->ct_topology);
}

// Bit n set iff channel n is fitted (see _rec above).
static inline uint8_t config_store_fitted_channel_mask(const config_store_record_t *rec)
{
    uint8_t m = 0u;
    for (uint8_t ch = 0; ch < 3u; ch++) {
        if (config_store_ct_channel_fitted_rec(rec, ch)) {
            m |= (uint8_t)(1u << ch);
        }
    }
    return m;
}

// Same OR as config_store_mask_current_present_to_fitted(), keyed on a
// precomputed fitted-channel mask (config_store_fitted_channel_mask()).
static inline bool config_store_mask_current_present_to_fitted_mask(const bool present[3],
                                                                      uint8_t fitted_mask)
{
    for (uint8_t ch = 0; ch < 3u; ch++) {
        if ((fitted_mask & (1u << ch)) != 0u && present[ch]) {
            return true;
        }
    }
    return false;
}

// config_store_current_sensing_commissioned() -- THE single place S9's
// "is the current reading a MEASUREMENT or a heuristic" gate is decided.
// safety_core.c's s_current_sensing_commissioned caches this per COMMIT_
// CONFIG (safety_core_load_guard_cfg()'s own doc comment explains why it is
// cached rather than read fresh every tick).
//
// 2026-09-18 (owner-directed fix, summed-CT-topology support): commissioned
// now requires k_ct_v_per_a > 0 on every FITTED channel (config_store_ct_
// channel_fitted() just above) and requires at least one channel be fitted
// at all -- NOT all three unconditionally, which is what this used to
// require and which made this flag permanently false on every summed-CT
// board (channels 0/1 have no CT behind them and can never be calibrated),
// permanently downgrading S9 (TRIP_INEFFECTIVE, the welded-contactor guard)
// to a warning. A board with no fitted channel at all (ct_installed == 0)
// still reports NOT commissioned -- there is no measurement to certify.
// PER_ZONE with all three channels calibrated is bit-for-bit the same
// answer as before this fix (all three are fitted, so "every fitted
// channel calibrated" is still "all three calibrated").
//
// This relaxation is safe only together with config_store_mask_current_
// present_to_fitted() below being wired into every any_current_present
// derivation: S9 is unclearable once latched
// (safety_guards_try_clear()/link_frame_decide_clear_trip() both refuse it
// unconditionally), so relaxing this gate alone would let it arm while it
// could still latch off an UNFITTED channel's raw ADC noise floor
// (current_presence_policy.c's fallback-margin branch, taken whenever
// k_ct_v_per_a <= 0 -- measured ~16-17 counts idle on this bench board's
// unfitted channels, against a 25-count margin). Masking removes exactly
// that noise from any_current_present, so there is nothing left for a
// relaxed commissioned gate to arm against.
static inline bool config_store_current_sensing_commissioned(const config_store_record_t *rec)
{
    bool any_channel_fitted = false;
    bool every_fitted_channel_calibrated = true;
    for (uint8_t ch = 0; ch < 3u; ch++) {
        if (!config_store_ct_channel_fitted_rec(rec, ch)) {
            continue;
        }
        any_channel_fitted = true;
        if (!(rec->k_ct_v_per_a[ch] > 0.0f)) {
            every_fitted_channel_calibrated = false;
        }
    }
    return any_channel_fitted && every_fitted_channel_calibrated;
}

// config_store_mask_current_present_to_fitted() -- THE single place
// current_any_present()'s (snapshots.h) per-channel OR is masked down to
// FITTED channels only. Two call sites need this (safety_core.c's
// safety_core_build_input() and current_task.c's current_task_any_current_
// present(), see each file's own comment on why both exist) -- factored
// here, once, so they cannot drift apart the way this codebase's "reset one
// side of a pair" bug class has four times before.
//
// Why masking at all: a channel with no CT connected carries no current
// information whatsoever -- only an op-amp DC offset floor read through an
// uncalibrated chain -- so removing its contribution removes NOISE, not
// detection capability. current_presence_policy.h's header comment argues
// the loose fallback margin (25 counts) deliberately biases toward
// DETECTING current for S3/S9 on an uncalibrated channel that might still
// be real; that bias is the right default for a channel that MIGHT have a
// CT and simply hasn't been calibrated yet, but it is actively wrong for a
// channel this topology says can never have one at all -- there, the
// "detection" that bias produces is unconditionally noise, not caution.
// Masking restores the fail-safe direction for this specific case: a
// FITTED channel's real present[] fact is never touched by this function
// (so genuine current flow is never hidden), only an unfitted channel's
// noise floor is removed from the OR.
static inline bool config_store_mask_current_present_to_fitted(const bool present[3],
                                                                 bool ct_installed_effective,
                                                                 uint8_t ct_topology)
{
    for (uint8_t ch = 0; ch < 3u; ch++) {
        if (config_store_ct_channel_fitted(ch, ct_installed_effective, ct_topology) &&
            present[ch]) {
            return true;
        }
    }
    return false;
}

// Compile-time budget check, mirroring bootloader/metadata.c's
// bootloader_metadata_record_budget_check: the fixed header + every field +
// reserved room must fit inside CONFIG_STORE_RECORD_LEN with the trailing
// CRC still present. Enforced in config_store.c (needs the byte-offset
// macros defined there); declared here only as documentation that such a
// check exists.

// --- Load-time rejection diagnostics (2026-08-27 fail-open fix) -----------
//
// config_store_unpack()/config_store_find_latest() both collapse two VERY
// different inputs into the same `false`/CONFIG_STORE_NO_SLOT return:
//   1. "nothing here" -- bad magic, a CRC mismatch, or an unrecognised
//      format_version. This is the ordinary shape of a fresh, never-
//      committed board (an erased sector reads back as all-0xFF, which is
//      exactly a bad-magic failure) and is not, by itself, news.
//   2. "something here, and it's wrong" -- magic/CRC/format_version all
//      checked out (the bytes are provably intact) but
//      config_params_validate_ranges() refused a field's VALUE. This can
//      only happen to a record that was actually written and committed at
//      some point -- by this build, an older build, or bit rot that
//      happened to preserve the CRC-32 -- and it is the one case where
//      falling back to config_store_default() is a DOWNGRADE from what the
//      board was supposed to be running, not a neutral "nothing to load
//      yet." abs_max_temp_c defaults to 0.0f, which safety_guards.h
//      documents as "0 = not commissioned, guard never trips" -- silently
//      substituting that for a real, previously-committed ceiling is a
//      fail-OPEN of S1, the primary absolute overtemperature guard, and it
//      must never look the same in a log (or to an operator) as a board
//      that was simply never commissioned.
//
// This struct is how case 2 is reported back out of the _ex() variants
// below, so config_store_flash.c's config_store_boot_load() can (a) log the
// specific field/rule/seq a human needs to debug this from a log line alone,
// and (b) keep the board from claiming "commissioned" -- see
// config_store_get_config_crc()'s own comment for how that claim is denied.
typedef struct {
    bool        rejected; // true iff a magic+CRC(+format_version)-valid
                           // record was found but config_params_validate_
                           // ranges() refused one of its fields -- case 2
                           // above. Left false (with the rest of this struct
                           // zeroed) for case 1 -- an ordinary "nothing valid
                           // here", ordinary for a fresh board and not worth
                           // a log line.
    const char *field;    // config_params_validate_ranges()'s out_field for
                           // the rejected record -- a static string, valid
                           // only when rejected == true.
    const char *rule;     // config_params_validate_ranges()'s out_rule --
                           // same validity contract as `field`.
    uint32_t    seq;      // the rejected record's own seq, so the log line
                           // names WHICH commit was refused. Also used by
                           // config_store_find_latest_ex() to prefer the
                           // highest-seq rejection when more than one slot in
                           // the sector fails validation, matching the
                           // "highest seq wins" rule the valid-record path
                           // already follows.
    bool        tc_offset_clamped; // independent of `rejected`: set on a
                           // SUCCESSFUL load when the stored tc_offset_c was
                           // beyond +/-CONFIG_PARAMS_TC_OFFSET_ABS_MAX_C and
                           // was clamped (2026-10-10 review LOW-A). Carried
                           // by config_store_find_latest*_ex() for the
                           // winning slot.
    float       tc_offset_stored_c; // pre-clamp value; valid iff tc_offset_clamped.
    bool        i_present_clamped;  // M-b: stored i_present_a above CONFIG_PARAMS_I_PRESENT_A_MAX, clamped at load
    float       i_present_stored_a; // pre-clamp value; valid iff i_present_clamped.
    // PS2-03: independent of `rejected`. refused_any is set when ANY slot that
    // scanned was refused (range rule, or a format version newer than this
    // build); max_refused_seq is the highest seq among them. Unlike `rejected`
    // these survive a successful load of an older valid record, so the caller
    // can tell "a newer record exists that this build refused".
    bool        refused_any;
    uint32_t    max_refused_seq;
} config_store_reject_info_t;

// --- Record pack/unpack ---------------------------------------------------

// Packs `rec` into a CONFIG_STORE_RECORD_LEN-byte record, including the
// trailing CRC over everything before it. Pure byte layout, no validation of
// `rec`'s own field values. Always writes the CURRENT (v2) layout -- there
// is no "pack as v1" entry point; v1-shaped bytes are only ever produced by
// test code that needs to exercise the migration path (see
// test_config_store.c) or by real flash written before this pass shipped.
void config_store_pack(const config_store_record_t *rec,
                        uint8_t out[CONFIG_STORE_RECORD_LEN]);

// Unpacks and validates a single record, with the three-outcome load this
// file's header comment describes:
//   - format_version == CONFIG_STORE_FORMAT_VERSION (2) and CRC valid: loads
//     every v2 field, returns true.
//   - format_version == CONFIG_STORE_FORMAT_VERSION_V1 (1) and its (legacy,
//     shorter) CRC valid: migrates forward -- `tc_type`, `ct_cal[3]` and
//     `seq` are preserved from the v1 bytes, everything else comes from
//     config_store_default(), `calibration_missing` is forced true
//     regardless of what the v1 record held, and `format_version` in `*out`
//     reads back as 2 (the record is now v2-shaped in RAM). Returns true.
//   - Anything else -- wrong magic, an unrecognised format_version (0,
//     anything > CONFIG_STORE_FORMAT_VERSION, or any value that is neither
//     1 nor 2), or a CRC mismatch at whichever layout `format_version`
//     implies -- returns false and leaves `*out` COMPLETELY untouched, same
//     as bootloader_metadata_unpack(). An erased (all-0xFF) or torn-write
//     record falls in here (bad magic). A record from some hypothetical v3
//     also falls in here DELIBERATELY: see the "REFUSE" outcome in this
//     file's header comment for why reinterpreting it would be worse than
//     refusing it.
bool config_store_unpack(const uint8_t in[CONFIG_STORE_RECORD_LEN],
                          config_store_record_t *out);

// Same contract as config_store_unpack() above, plus `out_reject` (optional,
// NULL-safe): on a `false` return, `*out_reject` says WHICH of the two
// failure shapes this file's "Load-time rejection diagnostics" block comment
// describes just happened -- bad magic/CRC/format_version (out_reject->
// rejected left false) versus a structurally-intact record whose field
// values config_params_validate_ranges() refused (out_reject->rejected true,
// with ->field/->rule/->seq naming the specific offender). `*out_reject` is
// left fully zeroed (rejected == false) on a `true` return, and is always
// written (never left uninitialised) whenever `out_reject != NULL`.
// config_store_unpack() is a thin wrapper over this with out_reject == NULL,
// so every existing caller (including test_config_store.c's) is unaffected --
// same "thin wrapper adds one out-param" pattern config_params_validate_ex()
// already uses in this codebase.
bool config_store_unpack_ex(const uint8_t in[CONFIG_STORE_RECORD_LEN],
                             config_store_record_t *out,
                             config_store_reject_info_t *out_reject);

// Fills `*out` with the safe, documented default record: format_version
// current (2), seq 0, fields_set 0 (nothing commissioned), tc_type
// CONFIG_STORE_DEFAULT_TC_TYPE (K, with CONFIG_STORE_SET_TC_TYPE clear --
// see that bit's comment above: K here is a real, usable, safe value, just
// not a COMMISSIONED one), calibration_missing true, every section 2-5 field
// at the compiled default CONFIG_REFERENCE.md documents, and the seven
// no-safe-default fields_set-gated fields left at 0/0.0f -- which is
// IRRELEVANT to any caller since fields_set says they are unset, but
// documented here so the zero is never mistaken for "the default is zero":
// it is "the bit says don't look at this byte". This is what every caller must fall back to
// when the flash region has never held a valid record or its latest record
// is corrupt -- "a missing part must not abort boot" (max31856_configure()'s
// own doc comment) applies just as much to configuration as to a missing
// sensor.
void config_store_default(config_store_record_t *out);

// --- Sector scan -----------------------------------------------------------

// Scans all CONFIG_STORE_SLOTS_PER_SECTOR records in `sector` (exactly
// SAFTYFW_CONFIG_STORE_FLASH_SIZE bytes, as read straight from the XIP-mapped
// config region -- this function does no flash I/O itself), unpacks each,
// and keeps the one with the highest `seq` among those that unpack
// successfully (config_store_unpack()'s three-outcome load applies per slot:
// a v1 slot that migrates cleanly is a valid candidate, seq and all; a slot
// whose format_version is newer than this firmware understands is NOT a
// candidate at all, exactly as if it were corrupt). Corrupt, erased
// (all-0xFF), or too-new slots are silently skipped.
//
// Returns the winning slot's index, or CONFIG_STORE_NO_SLOT (leaving
// `*out_rec` untouched) if not a single slot in the sector holds a valid
// record. Callers that want "a real record, or safe defaults" rather than a
// slot index should check for CONFIG_STORE_NO_SLOT and call
// config_store_default() themselves (config_store_flash.c does exactly
// this) -- this function stays a pure, honest "what did I find", matching
// bootloader_metadata_find_latest()'s own contract.
size_t config_store_find_latest(const uint8_t sector[SAFTYFW_CONFIG_STORE_FLASH_SIZE],
                                 config_store_record_t *out_rec);

// Same contract as config_store_find_latest() above, plus `out_reject`
// (optional, NULL-safe). Only meaningful when this function returns
// CONFIG_STORE_NO_SLOT: `*out_reject` is then filled with the highest-seq
// slot in the sector that was found structurally intact (magic/CRC/
// format_version all valid) but refused by config_params_validate_ranges()
// -- see config_store_unpack_ex() and this file's "Load-time rejection
// diagnostics" comment above for why that case (`rejected == true`) must not
// be reported, logged, or treated the same as an ordinary empty/fresh
// sector (`rejected == false`, every slot's magic/CRC itself was bad).
// When a valid slot IS found (return != CONFIG_STORE_NO_SLOT), `*out_reject`
// has rejected == false (tc_offset_clamped may be set for the winning slot) regardless of whether some OTHER,
// lower-seq slot in the sector was also rejected -- a board that has a real,
// trustworthy current config is not in the state this diagnostic exists to
// surface. `*out_reject` is always written (never left uninitialised) when
// `out_reject != NULL`. config_store_find_latest() is a thin wrapper over
// this with out_reject == NULL.
size_t config_store_find_latest_ex(const uint8_t sector[SAFTYFW_CONFIG_STORE_FLASH_SIZE],
                                    config_store_record_t *out_rec,
                                    config_store_reject_info_t *out_reject);

// --- A/B sector arbitration (flash_endurance_review_2026-09-07.md R2) ------
//
// Sector A (the legacy single sector) and sector B (flash_layout.h's new
// SAFTYFW_CONFIG_STORE_FLASH_OFFSET_B) are each an independent 8-slot
// append-only log, exactly as config_store_find_latest_ex() already
// understands. The reader is the arbiter: at boot (or after any write), it
// scans BOTH sectors' slots and keeps the single highest-`seq`, CRC-valid
// record across all CONFIG_STORE_NUM_SECTORS * CONFIG_STORE_SLOTS_PER_SECTOR
// slots -- there is no separate "which sector is active" flag stored
// anywhere, so there is nothing shaped like a pointer that a torn write
// could corrupt. This is what makes the sector switch atomic, but be
// precise about which half is doing the verifying: config_store_flash.c's
// write path does NOT read back or CRC-verify what it just programmed (see
// config_store_write() in that file) -- it programs the bytes and returns.
// The CRC check that actually decides whether a write "took" happens later,
// lazily, the next time THIS reader function runs and re-scans every slot:
// until a record's own CRC validates under that scan, this function keeps
// returning the old sector's last-good record. So the atomicity claim above
// still holds (there is no window where neither sector's answer is
// trustworthy, and no window where both are), but a caller cannot conclude
// from `config_store_write()` returning true that the new record is
// actually retrievable -- a torn write silently reverts on the next boot
// with no error anywhere (docs/audits/unreviewed_changes_review_2026-09-08.md
// finding D2). Adding a real post-program readback is a separate, deliberately
// deferred proposal -- this store just flashed to the Pico, and changing its
// write path in the same pass that documents the gap is the wrong tradeoff.
//
// `sectors[0]`/`sectors[1]` are exactly SAFTYFW_CONFIG_STORE_FLASH_SIZE bytes
// each, same "caller already did the flash I/O" contract as
// config_store_find_latest_ex(). Returns the winning slot index within
// `sectors[*out_sector_index]`, or CONFIG_STORE_NO_SLOT (leaving `*out_rec`
// and `*out_sector_index` untouched) if neither sector holds a single valid
// record. `out_reject`, when non-NULL, reports the highest-seq structurally-
// valid-but-range-refused record across BOTH sectors -- same "only meaningful
// when this returns CONFIG_STORE_NO_SLOT" contract as config_store_find_
// latest_ex(), extended across the pair the same way the good-record search
// is.
size_t config_store_find_latest_multi_ex(const uint8_t *sectors[SAFTYFW_CONFIG_STORE_NUM_SECTORS],
                                          size_t *out_sector_index,
                                          config_store_record_t *out_rec,
                                          config_store_reject_info_t *out_reject);

// Pure decision for where the NEXT write should land, given the CURRENT
// winning (sector, slot) config_store_find_latest_multi_ex() returned (or
// (0, CONFIG_STORE_NO_SLOT) for a never-written pair of sectors -- sector 0
// is an arbitrary but fixed starting point, matching config_store_next_
// write_slot()'s existing "slot 0 may already be erased, don't assume
// otherwise" stance for the needs_erase field below).
//
//   - If the current sector still has room for another slot (config_store_
//     next_write_needs_erase() on the current slot says false): stay in the
//     same sector, next slot, no erase. Identical behaviour to the old
//     single-sector design for 7 out of every 8 writes.
//   - If the current sector is full (next_write_needs_erase() says true):
//     SWITCH to the other sector, slot 0, needs_erase = true. The other
//     sector holds either nothing (fresh board) or a full 8 slots of now-
//     doubly-stale records from the last time it was active -- either way it
//     must be erased before slot 0 can be programmed. Crucially, this erase
//     targets the OTHER (already-superseded) sector, never the one holding
//     the current live record, which is exactly what keeps a valid copy
//     available through the whole erase+program pair.
typedef struct {
    size_t sector_index; // which of sectors[0]/[1] the caller should target
    size_t slot_index;   // slot within that sector
    bool   needs_erase;  // whether that sector must be erased before this
                          // program -- true only on a sector switch
} config_store_write_plan_t;

config_store_write_plan_t config_store_plan_write(size_t current_sector_index,
                                                    size_t current_slot_index);

// Given the slot index config_store_find_latest() returned (or
// CONFIG_STORE_NO_SLOT), returns the index the NEXT write should target.
// Same wrap/never-written semantics as bootloader_metadata_next_write_slot().
size_t config_store_next_write_slot(size_t latest_slot_index);

// True iff the write slot config_store_next_write_slot() just returned
// requires a sector erase first. Same semantics as
// bootloader_metadata_next_write_needs_erase().
bool config_store_next_write_needs_erase(size_t latest_slot_index);

// --- Write-while-ARMED refusal ---------------------------------------------

typedef enum {
    CONFIG_STORE_WRITE_OK = 0,
    CONFIG_STORE_WRITE_REFUSED_ARMED, // TODO.md Phase 9: "Config writes refused while ARMED"
    // 2026-09-15 (Opus review F1): distinct from the plain ARMED refusal
    // above so the caller can surface a clear, specific reason -- this is a
    // tc_type-only change that WOULD have been allowed through while ARMED,
    // but heat is currently on (or a firing may be running), so the Pico's
    // own inputs say it isn't safe yet. Every other ARMED refusal (any other
    // field, or tc_type bundled with another field change) is still the
    // plain CONFIG_STORE_WRITE_REFUSED_ARMED above.
    CONFIG_STORE_WRITE_REFUSED_ARMED_HEAT_ON,
    // 2026-09-15 (Opus review item 6): config_store_write() (the no-heat-
    // state overload) hitting an ARMED tc_type-only-looking change. It has
    // no heat_safe input at all -- routing that through config_store_
    // decide_write_ex(armed, true, false) would report CONFIG_STORE_WRITE_
    // REFUSED_ARMED_HEAT_ON, falsely claiming heat was checked and found on
    // when heat state was simply never passed. Distinct reason so a caller
    // (and a log line) never reports a specific safety fact ("heat is on")
    // that was never actually determined.
    CONFIG_STORE_WRITE_REFUSED_ARMED_HEAT_UNKNOWN,
    // 2026-09-15 (Opus re-review N3): not an ARMED-family refusal at all --
    // the ARMED/heat gate passed, but the actual flash program/erase (or the
    // hal_flash_safe_execute() lockout handshake) failed. Kept distinct so
    // an out_decision-switching caller never mistakes "flash write failed"
    // for one of the ARMED refusals above; the human-readable *out_reason
    // string still carries the specific hal/flash rc.
    CONFIG_STORE_WRITE_FLASH_FAILURE,
    // PS2-04: ARMED, the change itself is a permitted narrow one, but the
    // write needs a sector erase (log wrap or torn-slot fallback). The erase
    // stalls core 1 (guards, relay owner) for up to ~400 ms, so it is refused
    // while ARMED. Appended last so existing values keep their numbers.
    CONFIG_STORE_WRITE_REFUSED_ARMED_NEEDS_ERASE,
} config_store_write_decision_t;

// Pure decision: given whether the relay is currently ARMED (relay_owner's
// RELAY_OWNER_STATE_ARMED -- the caller reads that and passes the bool in,
// this module never includes relay_owner.h so it stays as dependency-free as
// metadata.c/safety_guards.c), decides whether a config write may proceed.
// A write is refused unconditionally while ARMED, regardless of what the
// write would change -- there is no "this field is harmless" carve-out,
// matching this codebase's general preference for a simple, honest rule
// over a permissive one that has to be reasoned about per field.
config_store_write_decision_t config_store_decide_write(bool armed);

// 2026-09-15 owner decision (Opus review F1): the same decision as
// config_store_decide_write() above, except a NARROW change (see
// config_store_only_tc_type_differs() and, 2026-09-18,
// config_store_only_ct_cal_differs() below) is allowed through while ARMED
// when `heat_safe` is true -- the caller's own answer to "as far as the
// Pico can tell from its own inputs, is heat currently NOT being
// delivered" (link_task.c: no relay reported on by the ESP AND no CT
// current sensed). The Pico stays ARMED throughout this path; it never
// disarms or drops to GRACE to accept the change. Every other field, and a
// narrow-eligible field change bundled with any other field change, is
// still refused unconditionally while ARMED -- config_store_decide_write(armed)
// is exactly config_store_decide_write_ex(armed, false, false).
//
// `narrow_change_only` was named `tc_type_only_change` until the 2026-09-18
// CT-auto-zero deadlock fix (docs/audits/) widened it to also accept a
// single channel's zero_counts/k_ct_v_per_a-only change -- the parameter
// itself has no opinion on WHICH narrow field changed, only that the
// caller has already confirmed exactly one such field (and nothing else)
// differs. It stays a single bool, not a bitmask of which narrow field
// applies, because the ARMED+heat_safe decision below is identical either
// way; only the caller-facing refusal message (config_store_write_ex()'s
// MIXED-change naming) needs to know which field it was.
config_store_write_decision_t config_store_decide_write_ex(bool armed, bool narrow_change_only,
                                                              bool heat_safe);

// True iff `candidate` differs from `current` ONLY in tc_type (plus the
// fields_set CONFIG_STORE_SET_TC_TYPE bit, which legitimately flips
// alongside a board's first-ever commissioning of the value) -- false if
// tc_type is unchanged (nothing to relax for) or if ANY other field also
// differs. Pure, host-tested; the single caller is config_store_write_ex()
// deciding whether F1's ARMED relaxation above can even apply to a given
// write.
bool config_store_only_tc_type_differs(const config_store_record_t *current,
                                        const config_store_record_t *candidate);

// Erase gate under ARMED (PS2-04 + owner decision 2026-11-29): true = REFUSE the write.
// A sector erase locks core 1 out, so while ARMED it needs BOTH the caller's heat_safe
// AND the Pico's own re-checked probe (`heat_possible_now`) to say heat is off. Pure so
// each term is host-testable on its own; config_store_write_ex() is the single caller.
bool config_store_armed_erase_refused(bool armed, bool needs_erase, bool heat_safe,
                                       bool heat_possible_now);

// 2026-09-18 CT-auto-zero deadlock fix: true iff `candidate` differs from
// `current` ONLY in exactly ONE CT channel's zero_counts[ch]/k_ct_v_per_a[ch]
// pair -- false if neither field changed on any channel, if more than one
// channel's pair changed, or if ANY other field (including another
// channel's zero_counts/k_ct_v_per_a) also differs. Pure, host-tested, same
// shape and same single-caller (config_store_write_ex()) as
// config_store_only_tc_type_differs() above.
//
// Why this one is safety-argued to be at least as narrow as the tc_type
// carve-out it mirrors: the two fields it allows are exactly what
// current_sense.c's S3/S4/S9 (and, in summed-CT topology, S14/S15) convert
// raw ADC counts through -- comparably safety-relevant to tc_type, which
// feeds S1's abs_max_temp comparison. Unlike a hand-typed manual value,
// the one caller that actually exercises this path (KilnFW's CT auto-zero
// commissioning flow, safety_cfg_http.c's ct_auto_zero_post_handler())
// only ever proposes a value that was itself measured with every relay
// verified off for >=5s continuously through the whole measurement window
// (both before AND after, ct_auto_zero_check_preconditions()/
// _check_postconditions()) and sanity-bounded to within 100mV of the
// previously stored value -- so the write this exemption admits is no
// less trustworthy than the state heat_safe already requires of the
// write itself.
bool config_store_only_ct_cal_differs(const config_store_record_t *current,
                                       const config_store_record_t *candidate);

// Human-readable reason for a config_store_write_decision_t, for surfacing
// over HTTP/PC UART the same way other refusal reasons in this codebase are
// surfaced as plain strings rather than caller-decoded enums.
const char *config_store_write_decision_reason(config_store_write_decision_t decision);

// --- Real flash glue (config_store_flash.c -- most of it IS host-tested
// against a fake flash backend, including the ram_integrity repair path and
// its RAM-corruption CRC checks below; see that file's header comment for
// which specific pieces still are not) ------------------------------------

// Reads the config store's flash sector once and caches the result. Must be
// called early in main()'s boot sequence, before any of the getters below
// are relied on -- see config_store_flash.c.
void config_store_boot_load(void);

// The cached tc_type -- one of MAX31856_TC_TYPE_* (max31856.h). Safe to call
// from any task (single cached struct, written only by config_store_boot_load()
// and config_store_write(), both expected to run before/without concurrent
// readers in this build's current call pattern). Returns
// CONFIG_STORE_DEFAULT_TC_TYPE if called before config_store_boot_load().
uint8_t config_store_get_tc_type(void);

// The tc_type that is actually PERSISTED ON FLASH -- distinct from
// config_store_get_tc_type() above, which reads the RAM cache that
// config_store_write_volatile() also updates for a RAM-only install. See
// config_store_flash.c's s_persisted_record doc comment (the "item 15"
// block) for why the two can legitimately disagree.
//
// Added 2026-09-15 (Opus adversarial re-review of d43e96b2, defect 1):
// link_task_handle_commit_config() classifies a refused ARMED write as
// MIXED-or-plain by asking whether the candidate changes the thermocouple
// type, and must ask that against the same record config_store_write_ex()
// asked it against when it built the matching log sentence -- otherwise the
// wire reason and the Pico's own log line disagree about one single
// refusal. Use this getter for any comparison that must agree with a
// config_store_write()/_ex() classification; use config_store_get_tc_type()
// for anything that must match what the chip is currently configured for.
//
// Same single-writer contract as s_persisted_record itself: written only by
// config_store_boot_load() and by a confirmed successful
// config_store_write_ex(), both on link_task/core 0, so this needs no
// seqlock and must not be called from SAFTYFW_CORE_TRIP_PATH. Returns
// CONFIG_STORE_DEFAULT_TC_TYPE if called before config_store_boot_load().
uint8_t config_store_get_persisted_tc_type(void);

// The config_check_period_s that is PERSISTED ON FLASH (A7). The S16 RAM-integrity
// check must not take its own period from the live RAM record it is checking: a
// corrupted live 0 would disable it, a corrupted large value would defer it.
// Same single-writer contract as config_store_get_persisted_tc_type(). Returns
// false (and leaves *out untouched) before config_store_boot_load().
bool config_store_get_persisted_check_period_s(uint32_t *out);

// The cached tc_offset_c -- a calibration correction to be ADDED to the
// safety board's own MAX31856 hot-junction reading (thermo_task.c is the one
// caller, applied to reading.tc_temperature_c before anything else -- fault
// bits, plausibility, guards -- ever sees the value). Returns 0.0f (no
// correction, the safe default) if called before config_store_boot_load().
// Same "safe to call from any task" contract as config_store_get_tc_type()
// above.
float config_store_get_tc_offset_c(void);

// The cached safety TC sheath tau (param 0x010B), seconds. Returns 0 (no
// compensation, the safe default) before config_store_boot_load(). Read by
// thermo_task on every conversion.
uint16_t config_store_get_tc_sheath_tau_s(void);

// The commissioned E-stop input polarity (param 0x0212), one of
// DISCRETE_PIN_POLICY_ESTOP_ACTIVE_HIGH/_LOW. Returns ACTIVE_HIGH -- the
// fail-safe polarity, and this bench's real wiring -- if the store has not
// been loaded yet. Read by discrete_task on every sample, the same
// "re-read where it's used" pattern config_store_get_tc_type() uses, so a
// SET_PARAM takes effect without a reboot.
uint8_t config_store_get_estop_active_level(void);

// The cached calibration_missing flag. Returns true (the safe default) if
// called before config_store_boot_load().
bool config_store_is_calibration_missing(void);

// True iff the cached record's abs_max_temp_c is <= 0, i.e. S1 (absolute
// ceiling) ships disabled per safety_guards.c's own "abs_max_temp_c == 0
// means not commissioned -- never trip" comment. Returns true (the safe
// default: report disabled) if called before config_store_boot_load().
// This is a DISTINCT signal from config_store_is_calibration_missing()
// above: that bit is a bundled "board not fully commissioned" summary
// across many fields and does not by itself tell an operator whether S1
// specifically is armed or silently inert.
bool config_store_is_abs_max_temp_disabled(void);

// True iff the cached record's max_rate_c_per_min is <= 0, i.e. S8
// (implausible rate of rise) ships disabled per safety_guards.c's own
// "max_rate_c_per_min == 0" comment -- same distinct-signal rationale as
// config_store_is_abs_max_temp_disabled() above, for S8 instead of S1.
bool config_store_is_rate_guard_disabled(void);

// True iff config_store_boot_load() found NO valid slot in the sector AND at
// least one slot it scanned was structurally intact but refused by
// config_params_validate_ranges() -- case 2 of this file's "Load-time
// rejection diagnostics" comment. False for every other outcome, including
// "never called config_store_boot_load() yet" and the ordinary fresh-board
// case (no slot decodes at all). This is a strictly narrower condition than
// `config_store_is_calibration_missing()`, which is also true here but is
// ALSO true for a perfectly ordinary uncommissioned board -- this getter
// exists because "board is uncommissioned" and "board's committed config was
// just thrown out for being invalid" call for different operator responses,
// and calibration_missing alone cannot tell them apart. No consumer is wired
// to this yet (see config_store_flash.c's config_store_boot_load(), which
// logs the same condition over the console UART); it is exposed here so a
// future consumer -- a DIAG bit, a boot-reason report -- does not have to
// reconstruct the distinction from scratch.
bool config_store_is_config_rejected(void);

// True iff config_store_boot_load() loaded a valid record whose stored
// tc_offset_c was beyond +/-CONFIG_PARAMS_TC_OFFSET_ABS_MAX_C and was clamped
// (2026-10-10 review LOW-A). The clamp is also logged on the console at boot.
bool config_store_tc_offset_was_clamped(void);

// True iff the loaded record's i_present_a was above CONFIG_PARAMS_I_PRESENT_A_MAX and was
// clamped at load (M-b); logged on the console at boot, same as the tc_offset clamp.
bool config_store_i_present_was_clamped(void);

// PS2-03: true when a record with a seq above the loaded one was refused at
// boot (format version too new after a rollback, or a range rule), so the
// loaded record is OLDER than what the board last committed. Cleared once a
// write lands (that record supersedes the refused one).
bool config_store_newer_record_refused(void);
// PS2-03: highest seq seen at boot among refused records (0 if none). The
// next write's seq is always above this.
uint32_t config_store_refused_seq_floor(void);

// True iff the cached record's tc_type has actually been commissioned
// (CONFIG_STORE_SET_TC_TYPE, see that bit's own comment) rather than merely
// holding its compiled default. Returns false (the safe default -- "treat
// it as uncommissioned") if called before config_store_boot_load(). The one
// caller today is thermo_task.c, choosing between max31856_tc_range_
// policy.h's per-type band (this true) and its widest-band garbage floor
// (this false) -- see that header's file comment.
bool config_store_is_tc_type_set(void);

// Copies the cached record's CT calibration into `out[0..CONFIG_STORE_CT_
// CAL_NUM_CHANNELS-1]`. Same "safe default before boot_load()" contract as
// every other getter here: if called before config_store_boot_load(), every
// channel comes back calibrated == false (config_store_default()'s shape),
// never uninitialised memory. Used by current_task.c (boot-time load) and
// link_task_handle_set_ct_cal() (read-modify-write: fetch every channel's
// current constants before overwriting just the one SAFETY_CMD_SET_CT_CAL
// named, so setting channel 1 can never disturb channel 0 or 2's stored
// values).
void config_store_get_ct_cal(config_store_ct_channel_cal_t out[CONFIG_STORE_CT_CAL_NUM_CHANNELS]);

// Copies the ENTIRE cached record into `*out` -- the read side of
// COMMISSIONING.md section 2's staging model: SET_PARAM (config_params.c,
// via link_task.c) stages a RAM copy that starts as whatever is currently
// committed, and GET_PARAM/GET_CONFIG_PAGE report what is currently
// committed (CONFIG_REFERENCE.md section 7: "which thresholds is the safety
// processor actually enforcing... answerable... without trusting a separate
// record of what was uploaded" -- the read-back path must reflect the
// enforced record, not a caller's in-progress edits). Same "safe default
// before boot_load()" contract as every other getter here: if called before
// config_store_boot_load(), `*out` is config_store_default()'s record.
//
// Returns true iff `*out` is a genuine snapshot of a loaded record (from
// config_store_seqlock_read() succeeding), false when it fell back to
// config_store_default() -- either because boot_load() has not run yet, OR
// because config_store_seqlock_read() exhausted both its primary and
// fallback retries (2026-09-14 review finding C: this is reachable on a
// COMMISSIONED, ARMED board under a pathological retry-exhaustion window,
// not only on a genuinely never-committed one). `*out`'s bytes are
// IDENTICAL in both cases (config_store_default()'s fields_set == 0) -- a
// caller that needs to tell "unconfigured" apart from "could not read right
// now" MUST check this return value, not just `out->fields_set`. Most
// callers correctly don't care (a missing part must not abort boot/a guard
// tick, so falling back to the safe default is fine either way); the one
// call site that DOES care is safety_core.c's item-16 backstop, precisely
// because treating a failed read as "unconfigured" there forces a spurious
// de-energize of a possibly live, correctly-commissioned firing.
bool config_store_get_full_record(config_store_record_t *out);

// Writes `rec` as the new current config record, refusing while ARMED (see
// config_store_decide_write()). Returns false and fills `*out_reason` (if
// non-NULL) with a human-readable explanation on refusal or flash failure.
// `rec->format_version`/`rec->seq` are overwritten internally -- callers
// only need to set the rest of the record's fields.
//
// Wired to SAFETY_CMD_SET_CONFIG (0x16, LINK_PROTOCOL.md sec 4) via
// link_task_handle_set_config() (src/tasks/link_task.c).
bool config_store_write(const config_store_record_t *rec, const char **out_reason);

// F1 (2026-09-15 owner decision): same contract as config_store_write()
// above, except a tc_type-only change is not unconditionally refused while
// ARMED -- config_store_decide_write_ex() decides, using `heat_safe`
// exactly as documented on that function. config_store_write(rec,
// out_reason) is exactly config_store_write_ex(rec, false, out_reason).
// The two SAFTYFW_CMD_SET_CONFIG/COMMIT_CONFIG handlers (link_task.c) are
// the only callers that pass a `heat_safe` computed from live inputs;
// SET_CT_CAL and every other config_store_write() call site keeps calling
// the plain wrapper, which can never relax the ARMED refusal.
// `out_decision`, if non-NULL, receives the exact config_store_write_decision_t
// this call computed internally (config_store_decide_write_ex()) -- including
// CONFIG_STORE_WRITE_OK on success -- so a caller (link_task.c) can switch on
// the real reason instead of string-matching `*out_reason`. Added 2026-09-15
// Opus re-review N3: the old string-compare-only contract collapsed both
// CONFIG_STORE_WRITE_REFUSED_ARMED_HEAT_ON and _HEAT_UNKNOWN into one generic
// wire reject reason.
bool config_store_write_ex(const config_store_record_t *rec, bool heat_safe, const char **out_reason,
                            config_store_write_decision_t *out_decision);

// KILN_PROFILES_PLAN.md item 15 -- installs `rec` into the live in-RAM
// record (config_store_get_full_record()/every guard's seqlock snapshot)
// WITHOUT writing flash and WITHOUT config_store_decide_write()'s ARMED
// refusal: this is the whole point of the volatile path, since a swap that
// stayed on config_store_write() would have to unarm the Pico for the
// duration of 68 param writes, which the plan's section 1a.2 explicitly
// rules out. Bypassing that gate is safe here BECAUSE this function never
// reaches the flash write it protects -- there is nothing downstream of it
// that a torn or half-applied write could corrupt on disk. Never call
// config_store_seqlock_write() directly from any other new call site
// instead of going through this function or config_store_write(): both of
// them are the only two places allowed to touch it (config_store_flash.c's
// own file header comment), and adding a third, uncommented bypass is
// exactly the mistake this function's own header comment (config_store_
// flash.c) warns a careless implementation would make.
//
// Same validation contract as config_store_write(): the CALLER (link_task's
// SAFETY_CMD_APPLY_CONFIG_VOLATILE handler) must run config_params_
// validate_ex() and config_params_finalize_*() over the staged record
// first, exactly as it does before config_store_write() -- this function
// does not re-validate, matching config_store_write()'s own contract (it
// trusts its caller's `rec` too). A volatile install is not a
// less-checked install; it is the same checked install with a different
// persistence policy.
//
// `rec->format_version` is overwritten to CONFIG_STORE_FORMAT_VERSION and
// `rec->seq` to `s_cached_record.seq + 1u`, exactly as config_store_write()
// does -- this is what makes config_store_get_config_version()/_get_config_
// crc() (both already derived from the live seqlock snapshot, not from a
// separately-tracked "last flashed" value) report the NEW identity the
// instant this returns, with no second step required: the Pico's FW_VERSION/
// telemetry `config_version`/`config_crc` fields bump on their own the next
// time either is read, because both are pure functions of s_cached_record.
//
// `s_cached_slot`/`s_cached_sector` are left UNCHANGED -- nothing was
// flashed, so the position of the last-persisted (fallback) record on disk
// has not moved. A later, deliberate config_store_write() (e.g. "persist
// what is now proven live", plan section 1a.4) still lands in the correct
// next slot relative to that unchanged position.
//
// 2026-10-09 guard-fixes review (HIGH-1, MED-1) -- the gate, as it is now:
//
//   WHEN: only while heat is POSSIBLE. config_store_set_heat_possible_probe()
//   registers the predicate (link_task registers one: K4 energized, a recent
//   accepted REQUEST_ENABLE(true), a stale/absent ESP context, or any ESP
//   heat-requested/profile-running/heat-owner flag -- the same fail-closed
//   signal the tc_type reapply gate uses). With no probe registered the gate
//   is "relay_owner is ARMED". ARMED alone is NOT the criterion in the wired
//   build: ARMED is the normal idle state from 60 s after boot, and refusing
//   there blocked idle kiln-package swaps, rollbacks and ESP replays.
//
//   WHAT: refuse ANY change to a trip-relevant field (config_store_volatile_
//   would_loosen_safety(), config_store.c): the whole packed record is
//   compared against the running one after copying over an explicit
//   allowlist of non-safety fields (telemetry cadence, power estimate
//   inputs, bookkeeping, reserved) and after accepting provable tightenings
//   (abs_max_temp_c / max_rate_c_per_min first-set or lowered, first
//   commissioning of tc_type). A field added later is refused by default.
//   An identical resend is not a change.
//
//   Idle and de-energized, every install is allowed (the plan's "a package
//   swap must not have to unarm the Pico" requirement).
//
// Returns false and fills `*out_reason` (if non-NULL, same shape as
// config_store_write()'s own contract) when refused; the caller (link_task_
// handle_apply_config_volatile()) reports this with the existing
// KILNLINK_COMMIT_CONFIG_REJECT_ARMED wire reason -- no new wire value, no
// protocol bump. Cannot fail for any OTHER reason (no flash I/O).
bool config_store_write_volatile(const config_store_record_t *rec, const char **out_reason);

// True iff installing `next` over `cur` changes any trip-relevant field (see
// above). Pure; exposed for host tests. Fail-closed on re-entry.
bool config_store_volatile_would_loosen_safety(const config_store_record_t *cur,
                                                const config_store_record_t *next);

// "Is heat possible right now" predicate consulted by config_store_write_
// volatile(). Must be conservative: true on any doubt. Register once at
// start-up (link_task); NULL restores the ARMED-only fallback.
typedef bool (*config_store_heat_possible_probe_t)(void);
void config_store_set_heat_possible_probe(config_store_heat_possible_probe_t probe);

// TEST-ONLY instrumentation (opus review 2026-09-09): counts how many times
// config_store_seqlock_read() has fallen through to the writer-owned
// fallback double buffer (i.e. the primary seqlock's
// CONFIG_STORE_SEQLOCK_MAX_RETRIES were exhausted). Exists so a host test
// asserting "no torn read" can also prove the fallback path was actually
// exercised, rather than merely never reached -- see config_store_flash.c's
// s_fallback_taken_count comment. Not gated behind a build flag: cheap
// enough to leave live in production too.
uint32_t config_store_test_fallback_taken_count(void);
void config_store_test_fallback_taken_count_reset(void);

// TEST-ONLY (2026-09-09; gated 2026-09-10, opus review finding B): deterministic
// single-threaded race injection for the fallback double buffer's own
// ABA-closing seqlock. See config_store_flash.c's own comments on
// s_fallback_test_hook and s_fallback_test_force for what each does. Both
// are now compiled out of target firmware entirely -- neither the function-
// pointer hook nor the seqlock-bypass flag exists in the flashed ELF at
// all -- behind SAFTYFW_HOST_TEST_BUILD, defined only by
// test/build_host_tests.ps1's cl.exe invocation; the host tests that call
// these (test_config_store_flash.c) are only ever built there. NOT reset by
// config_store_flash_host_stub_reset() -- a test that installs a hook or
// forces the fallback path must clear it itself (hook(NULL), force(false))
// before returning, the same discipline any other test-only global here
// would need.
#ifdef SAFTYFW_HOST_TEST_BUILD
void config_store_test_set_fallback_hook(void (*hook)(void));
void config_store_test_force_fallback_path(bool force);
#endif

// TEST-ONLY (2026-09-09): resets the fallback double buffer's validity/
// index/generation/contents back to a true cold-boot state -- see
// config_store_flash.c's own comment on config_store_test_reset_fallback_
// state() for why this is needed at all in a host test binary.
void config_store_test_reset_fallback_state(void);

// TEST-ONLY (2026-09-23): flips one byte of the live cached record WITHOUT
// touching its tracked CRC (s_cached_record_crc) or going through
// config_store_seqlock_write() -- i.e. it manufactures exactly the RAM
// corruption config_store_check_ram_integrity() exists to catch (bit rot, an
// overrun, a wild write landing on s_cached_record from outside every
// legitimate updater). Gated behind SAFTYFW_HOST_TEST_BUILD, same posture as
// the fallback-race hooks above -- compiled out of target firmware entirely.
#ifdef SAFTYFW_HOST_TEST_BUILD
void config_store_test_corrupt_cached_record(void);

// TEST-ONLY (2026-09-23, s_persisted_record CRC hardening): sibling of
// config_store_test_corrupt_cached_record() above, but flips a byte of
// s_persisted_record (the RAM mirror of flash truth, the repair's own
// "known-good" source) WITHOUT touching s_persisted_record_crc -- lets a
// host test manufacture the "no known-good copy left" case: call this AND
// config_store_test_corrupt_cached_record() to make both CRCs fail, or call
// this alone with a healthy cache to confirm a quietly-corrupted persisted
// copy that is never needed as a repair source causes no trip and no repair.
void config_store_test_corrupt_persisted_record(void);
#endif

// The cached record's `seq`, mapped through config_store_seq_to_version()
// below -- what SAFETY_CMD_FW_VERSION's `config_version` byte carries
// (LINK_PROTOCOL.md sec 4). Bumped by every accepted config_store_write(),
// so a GUI watching FW_VERSION can tell a commissioning write actually
// landed. Returns 0 (config_store_default()'s own seq, mapped: see
// config_store_seq_to_version()'s own comment for why 0 maps to 0) if called
// before config_store_boot_load().
uint8_t config_store_get_config_version(void);

// True when a RAM-only config_store_write_volatile() install has moved the
// cache (s_cached_record.seq) ahead of the last record actually landed in
// flash (s_persisted_record.seq) -- i.e. config_store_get_config_version()
// is currently reporting a version that a reboot right now would NOT
// reproduce, because nothing has persisted it. Both fields are single-writer,
// core-0-only (see their own comments in config_store_flash.c), so this is
// safe to call from the same link_task/core-0 context config_store_write()
// and config_store_write_volatile() already run in; it does not need the
// s_cached_record seqlock itself for anything s_persisted_record touches, but
// still reads s_cached_record through the same config_store_seqlock_read()
// path every other cache getter uses, so a caller on the trip path core
// cannot tear it either. Returns false before config_store_boot_load() (no
// divergence is possible if nothing has loaded yet). A seqlock retry
// exhaustion inside that read also reports false (clean), the same safe-
// default fallback config_store_get_config_version() uses.
bool config_store_is_volatile_dirty(void);

// config_store_get_config_version() applied to s_persisted_record (the last
// record actually landed in flash) instead of s_cached_record (the live,
// possibly volatile-only, cache) -- what a reboot right now would report.
// Returns 0 before config_store_boot_load(), same sentinel as config_store_
// get_config_version() for the same reason (see that function's own
// comment).
uint8_t config_store_get_persisted_config_version(void);

// Pure mapping from the cached record's `seq` (a uint32_t log counter -- one
// commit can run for the life of a board, so it must never wrap back onto a
// meaningful value in any human timeframe) to the u8 byte SAFETY_CMD_
// FW_VERSION's `config_version` field actually carries on the wire.
// config_store_get_config_version() above is just this function applied to
// the cache; exposed separately so it is pure/host-testable on its own,
// matching config_store_record_crc()'s split for the same reason.
//
// `config_version` is a FROZEN u8 field (LINK_PROTOCOL.md sec 4; see
// link_frame.c's link_frame_build_fw_version()/safety_link.c's frame C
// parser, both of which read/write exactly one byte at this position) --
// widening it to u16/u32 is a wire-format change this module cannot make
// unilaterally, so the fix for a truncating map has to be a different map,
// not a wider field.
//
// The old `(uint8_t)(seq & 0xFFu)` truncation could report 0 for a real,
// committed config -- every 256th commit (seq == 256, 512, 768, ...) landed
// back on the one value config_store_confirm_crc_ok() treats as "no valid
// config was ever loaded" (see that function's own header comment). This
// mapping keeps seq == 0 (config_store_default()'s own seq -- a board that
// never committed, or booted with a blank/corrupt sector) at 0, exactly as
// before, and folds every seq >= 1 into {1, ..., 255} instead of {0, ...,
// 255}: a 255-wide range that, by construction, can never land back on 0.
// This does not give every seq a globally unique byte forever (impossible in
// 8 bits regardless of the mapping) -- it only has to, and does, keep every
// REAL commit's byte out of the one reserved "unloaded" value, which is the
// entire property config_store_confirm_crc_ok() and update_task.c's
// PENDING_VERIFY -> VALID gate depend on.
uint8_t config_store_seq_to_version(uint32_t seq);

// A CRC over the cached record's active fields -- what
// SAFETY_CMD_FW_VERSION's `config_crc` field carries. The low 16 bits of
// config_store_record_crc() applied to the cached record; returns 0 if
// called before config_store_boot_load().
//
// ALSO returns 0 -- never the default record's own (non-zero) packed CRC --
// whenever the cached record's `seq` is 0, i.e. whenever config_store_get_
// config_version() would also read back 0 (see that function's own comment
// for the two inputs that produce seq == 0: never committed, or committed-
// then-rejected-at-load). This mirrors config_store_confirm_crc_ok()'s
// deliberate choice not to distinguish those two cases in the unsafe
// direction, for a reason specific to THIS getter: KilnFW's safety_page.html
// and diagnostics_page.html (App/drivers/*.html; not owned by this module)
// both test `safety_config_crc === 0` as their ONLY "UNCOMMISSIONED" signal
// -- no calibration_missing check backs it up on those pages. Before this
// fix, a board running entirely on config_store_default() -- including one
// whose only committed record was just refused by config_params_validate_
// ranges() at load, config_store.h's "Load-time rejection diagnostics" case
// 2 -- still packed and returned the DEFAULT record's own real, non-zero
// CRC-32 here, so those two pages read a rejected/never-committed board as
// "commissioned." Returning 0 for seq == 0 closes that: the one operator-
// visible signal those pages already have now actually fires for both
// halves of case 2's hazard (never told, AND told the wrong thing), without
// requiring any KilnFW-side change. Pure/host-testable via config_store_
// record_crc() and config_store_seq_to_version()'s own seq == 0 handling --
// this getter only adds the cache read and the same sentinel check.
uint16_t config_store_get_config_crc(void);

// Pure: packs `rec` (config_store_pack()) and returns the CRC-32 that ends
// up in its trailing field. Exposed so callers that only want the
// checksum -- not a full pack/unpack round trip -- don't have to carry a
// scratch CONFIG_STORE_RECORD_LEN buffer themselves. Host-testable exactly
// like the rest of this file's pure logic.
uint32_t config_store_record_crc(const config_store_record_t *rec);

// --- Periodic in-RAM re-CRC (CONFIG_REFERENCE.md's config_check_period_s) --
//
// Pure decision: does `rec` still hash to `expected_crc`? `expected_crc` is
// whatever config_store_record_crc() computed for the cached record at the
// moment it was last legitimately installed (boot load, a committed write,
// or a volatile install) -- NOT a re-read of flash. This deliberately
// checks the RAM record's own self-consistency, not RAM-against-flash:
// config_store_is_volatile_dirty() already exists and correctly tells a
// live, legitimate volatile divergence (config_store_write_volatile()) apart
// from corruption -- the reason this check is still CRC-at-install rather
// than a raw RAM-vs-flash comparison is that a raw byte comparison would
// flag every live volatile install as a false positive regardless of
// is_volatile_dirty()'s value; CRC-at-install works uniformly whether or not
// a volatile install is outstanding. Comparing against a CRC captured at the same moment the
// record was last written closes that gap: every legitimate updater
// (config_store_write(), config_store_write_volatile(), boot load) goes
// through the single seqlock-write choke point that keeps the record and
// its tracked CRC in lockstep, so only a corruption that happens AFTER that
// point -- bit rot, an overrun, a wild write -- can make this return false.
// Host-testable: build a record, take its CRC, flip one byte in a copy, and
// confirm this returns false against the original CRC and true against the
// copy's own freshly computed one.
bool config_store_ram_integrity_ok(const config_store_record_t *rec, uint32_t expected_crc);

// Glue: snapshots the live cached record (config_store_get_full_record()),
// checks it against the CRC captured at its last legitimate install via
// config_store_ram_integrity_ok(), and on a mismatch repairs the cache from
// s_persisted_record -- the RAM mirror of flash truth, never compiled
// defaults (2026-09-23, Opus review: installing config_store_default() here
// zeroed abs_max_temp_c and silently disabled S1 while possibly energized,
// and went through config_store_seqlock_write() directly, bypassing
// config_store_write_ex()'s "refuse while ARMED" gate -- unacceptable for a
// repair, which must never itself make the board less safe). The restored
// copy has calibration_missing forced true regardless of what was persisted
// (SAFETY_MODEL.md section 4: "reload from flash, report calibration_
// missing"), and restoring the whole record (seq included) keeps the cache's
// seq in lockstep with s_persisted_record's, so config_store_is_volatile_
// dirty() correctly reads false afterward instead of mistaking a repair for
// a live volatile install. First detection this boot: reload + WARN only.
// Second (recurrence) detection: also latches
// config_store_ram_integrity_recurrence_pending(), which safety_core.c polls
// every tick to trip SAFETY_TRIP_CONFIG_CORRUPT (S16) -- "corrupted once is
// a fluke worth a warning; corrupted twice in one boot means something is
// actively stomping RAM." Returns true if the record was fine (or no stable
// snapshot was available this poll -- a transient seqlock-retry exhaustion
// is not treated as corruption; the next period tries again), false if a
// mismatch was found and repaired. Increments the counter
// config_store_get_ram_integrity_fail_count() reports on a mismatch. Meant
// to be ticked at config_check_period_s cadence by link_task, the sole
// owner of config_store writes -- see link_task.c's call site. This function
// itself does no flash I/O (the repair is RAM-only, same as any other
// seqlock-write install) and IS host-tested:
// test_config_store_flash.c's ram_integrity tests corrupt s_cached_record
// via config_store_test_corrupt_cached_record() against a real fake-flash-
// backed persisted record and assert the restore-from-persisted, counter,
// volatile-dirty-false, and recurrence-trip posture end to end.
bool config_store_check_ram_integrity(void);

// How many times config_store_check_ram_integrity() has found and repaired
// a RAM integrity mismatch since boot. Monotonic, never reset by anything
// other than a reboot -- there is no "acknowledge" path for this counter,
// unlike calibration_missing. Surfaced read-only over the wire via
// SAFETY_CMD_GET_PARAM id 0x0505 (link_task.c's link_task_send_param(),
// special-cased ahead of config_params_get() since it reads a runtime
// counter, not a config_store_record_t field) -- deliberately absent from
// CONFIG_PARAM_TABLE[] (config_params.c) so it never enumerates under
// GET_CONFIG_PAGE and is automatically refused by config_params_set() (no
// SET path for a monotonic fault counter).
uint32_t config_store_get_ram_integrity_fail_count(void);

// True once a SECOND (recurrence) RAM-integrity corruption has been found
// and repaired within the current boot -- see config_store_check_ram_
// integrity()'s own comment. Cross-core: written only by link_task (core 0,
// inside config_store_check_ram_integrity()), read every tick by
// safety_core.c (core 1) to latch SAFETY_TRIP_CONFIG_CORRUPT. Level, not
// edge -- stays true (and the guard keeps re-tripping, harmlessly, same as
// any other already-latched guard) until a fresh boot; only a reboot, never
// a CLEAR_TRIP, can make a config_store this untrustworthy trustworthy
// again.
bool config_store_ram_integrity_recurrence_pending(void);

// --- update_task's PENDING_VERIFY -> VALID gate (TODO.md Phase 10.8) -------

// Pure decision for src/update/confirm.h's `config_crc_ok` checklist bit.
// `config_version` is whatever config_store_get_config_version() just
// returned. That getter returns 0 in exactly two situations, and this
// codebase must not tell them apart in the unsafe direction:
//   1. config_store_boot_load() has never run (s_loaded == false in
//      config_store_flash.c) -- the cache is not even populated yet.
//   2. It HAS run, but config_store_find_latest() found no slot in flash
//      whose magic/format_version/CRC all validated (blank sector, torn
//      write, bit rot, or every slot newer than this firmware understands),
//      so the cache fell back to config_store_default(), whose seq is 0.
// A genuinely written, CRC-verified record can never read back as version 0:
// config_store_write() always assigns `s_cached_record.seq + 1u`, and the
// cached seq starts at 0 (the default's), so the first real write already
// produces version 1, and every subsequent one is strictly higher. So
// version == 0 is an unambiguous, permanent signal that no CRC-verified
// config record has ever been loaded -- config_crc_ok MUST be false in that
// case, and version != 0 is the only condition under which it may be true.
//
// This is the deliberate safe-direction choice for TODO.md Phase 10.8: the
// two failure inputs above (never loaded; loaded-but-nothing-valid-found)
// both resolve to `false`, which keeps update_confirm_missing() non-zero and
// the slot stuck at BOOTLOADER_SLOT_PENDING_VERIFY rather than letting it
// reach BOOTLOADER_SLOT_VALID. Getting this backwards -- treating "I don't
// know" as "confirmed good" -- would let a freshly-flashed image be marked
// VALID on a board whose config store was never actually re-validated,
// which is exactly the "sails through any check that just proves main()
// ran" failure docs/BOOTLOADER.md section 5 warns against. A slot stuck at
// PENDING_VERIFY is recoverable (it can still be confirmed once config_store
// loads a real record, or rolled back); a slot wrongly marked VALID cannot be
// un-confirmed except by pushing yet another update.
//
// Pure/host-testable: this is only the version==0 test, not the flash read
// itself (config_store_flash.c, NOT host-tested, is the only caller).
bool config_store_confirm_crc_ok(uint8_t config_version);

// --- flash_safe_execute() failure surfacing (TODO.md Phase 2) --------------
//
// config_store.c is pure and must stay dependency-free of pico-sdk (this
// file's own header comment), so it cannot #include pico/error.h and use
// PICO_OK/PICO_ERROR_* directly. These values are config_store's own and are
// independent of pico/error.h's `enum pico_error_codes`: they happen to
// share the same numbers for historical reasons, but nothing asserts that
// equality any more and nothing depends on it. config_store_flash.c no
// longer sees a raw pico rc at all -- it receives a hal_status_t and maps it
// to one of these values itself -- and update_task.c compares only against
// PICO_OK. A future pico-sdk renumbering therefore cannot mismatch the
// reason strings below.
#define CONFIG_STORE_FLASH_RC_OK                      0
#define CONFIG_STORE_FLASH_RC_TIMEOUT                (-2)
#define CONFIG_STORE_FLASH_RC_NOT_PERMITTED          (-4)
#define CONFIG_STORE_FLASH_RC_INSUFFICIENT_RESOURCES (-9)

// Turns the int flash_safe_execute() (pico/flash.h) returned into a human,
// honest reason string for config_store_write()'s `*out_reason`. Pure --
// this is only the string mapping, not the flash call itself.
//
// pico/flash.h's own doc comment on flash_safe_execute() names three
// distinct non-OK outcomes, and collapsing all of them into one opaque
// "flash write failed" would hide exactly the distinction a bench log or a
// retry policy needs:
//   - PICO_ERROR_TIMEOUT: the other core never answered the lockout
//     handshake within the timeout passed to flash_safe_execute() -- e.g. it
//     is spinning with interrupts disabled somewhere else, or is stuck. The
//     callback was NOT invoked (pico/flash.h: "the function may have been
//     called" is TIMEOUT's only caveat, but in this specific lockout path it
//     means the other core did not even reach the rendezvous). Worth a
//     retry and worth asking what the other core was doing.
//   - PICO_ERROR_NOT_PERMITTED: safe execution is not possible at all --
//     e.g. flash_safe_execute_core_init() was never called on the other
//     core, or this is being invoked before the scheduler starts or from an
//     unsafe context. This is a bug in THIS firmware's own init order, not a
//     transient condition, and must not be reported the same way as a
//     timeout.
//   - PICO_ERROR_INSUFFICIENT_RESOURCES: the lockout mutex stayed held by another
//     flash operation for the whole timeout (no handshake was attempted).
// Any other/unrecognised negative value still returns a non-NULL, honest
// "unrecognised error code" string rather than silently reusing one of the
// three named reasons above for a code that does not actually mean that.
const char *config_store_flash_rc_reason(int rc);

#ifdef __cplusplus
}
#endif

#endif // SAFTYFW_CONFIG_STORE_H
