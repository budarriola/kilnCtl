// event_log -- fixed-size BINARY event records for the on-flash log store.
//
// Replaces telemetry_log.c's old behaviour of writing a full text FIRE/TUNE
// line to flash every 5s/10s (~136 KiB/hour, truncating any firing over
// ~2 hours against the old 1 MiB cap -- see FLASH_BUDGET.md section
// 5.2). Owner decision, verbatim: "dont log the temps to flash, log
// errors,warnings,infos that are nessary for debug. be frugal. dont do it
// in human readable form. loging of temps for debug should be done over the
// uart interface" -- the UART path already exists (telemetry_log.c's
// ESP_LOGI of the SAME formatted lines, gated by telemetry_log_set_enabled(),
// unaffected by this change).
//
// So: flash now gets ONE fixed 32-byte binary record per genuinely-necessary
// event (run start/pause/resume/done/fault, autotune start/done/aborted) --
// never a per-tick sample. At 8 segments * 32 KiB = 256 KiB per kind
// (log_store.h), that is 8192 records/kind: thousands of firings' worth of
// state transitions, where the old per-5s text scheme filled the same 256
// KiB in under 2 hours of a single firing.
//
// Fixed-size, manually serialized (not a packed struct cast over the wire):
// this project's host tests build under MSVC and its device build under
// GCC/Xtensa -- relying on struct layout/packing agreeing across both is
// exactly the kind of "worked on one compiler" trap this file avoids by
// writing/reading each field at an explicit byte offset instead.
//
// Every record starts with its own magic+version byte pair (not just once
// per stream) so a reader can (a) detect the format at all -- an old
// deployment's flash log store still holds the PREVIOUS text-line format,
// which cannot begin with this magic byte by construction (ASCII 'K' from
// old "KTEL..." lines != EVENT_LOG_RECORD_MAGIC) -- and (b) resync after a
// corrupt/short record without losing the rest of the file. See
// event_log_decode()'s doc comment for exactly what a bad magic/version
// means to a caller (PC decoder or a future firmware reader): refuse THAT
// record with a clear "unrecognized format" signal, never guess.
#ifndef EVENT_LOG_H
#define EVENT_LOG_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "log_store.h"

#ifdef __cplusplus
extern "C" {
#endif

#define EVENT_LOG_RECORD_MAGIC   ((uint8_t)0xE7u)
#define EVENT_LOG_RECORD_VERSION ((uint8_t)1u)
#define EVENT_LOG_NOTE_LEN       ((size_t)16u)
#define EVENT_LOG_RECORD_SIZE    ((size_t)32u)

typedef enum {
    EVENT_LOG_SEV_INFO = 0,
    EVENT_LOG_SEV_WARN = 1,
    EVENT_LOG_SEV_ERROR = 2,
} event_log_severity_t;

typedef enum {
    EVENT_LOG_SRC_FIRING = 0,
    EVENT_LOG_SRC_AUTOTUNE = 1,
    EVENT_LOG_SRC_SYSTEM = 2,
} event_log_source_t;

/* Source-specific event codes. Each is only meaningful under the source it
 * is grouped with below; a decoder keys off `source` first, then `code`. */
typedef enum {
    EVENT_CODE_FIRING_STARTED = 0,
    EVENT_CODE_FIRING_PAUSED = 1,
    EVENT_CODE_FIRING_RESUMED = 2,
    EVENT_CODE_FIRING_DONE = 3,
    EVENT_CODE_FIRING_FAULTED = 4,   /* arg = fault_guard (thermal_guard_trip_t) */

    /* PID_EXPANSION_PLAN.md sec 7.1/7.4: ramp assist's sustained-lag
     * warning, reported REGARDLESS of ramp_assist_enabled (see
     * ramp_assist_cfg.h) -- the owner wants raw lag visibility during PID
     * testing even with the assist feature off. `zone` is the lagging
     * zone. STARTED's arg = actual_c*100 (centidegC, int32) at the tick
     * the lag became sustained; CLEARED's arg = total seconds the lag was
     * continuously sustained. Both carry note[0] = commanded ramp rate,
     * note[1] = achieved rate, each degC/hr rounded to the nearest whole
     * degree and offset by +128 (so the stored byte is always 2..254,
     * NEVER 0) -- event_log_emit() copies note via strncpy(), which stops
     * at the first NUL byte, so a signed value that legitimately encodes to
     * a raw 0x00 (rate == -128) would otherwise silently truncate/zero
     * everything after it; the +128 offset with a clamp to [-126,126]
     * guarantees that never happens. Coarse (whole-degree) on purpose --
     * this is a flash breadcrumb naming roughly what happened, not a
     * measurement channel (the dashboard JSON's ramp_lag_*_rate_c_per_hr
     * fields carry the full-precision live figures). */
    EVENT_CODE_FIRING_RAMP_LAG_STARTED = 5,
    EVENT_CODE_FIRING_RAMP_LAG_CLEARED = 6,

    /* WITNESS_CONE.md sec 7 (WP7b; the emitters are WP9's apply route). note is at most 15 characters
     * (witness_record.h's witness_rec_note_* formatters build them):
     *   WITNESS (7): one per observed set per apply (record-only and anchoring included), zone = the set's zone,
     *     arg = (new_dwell_min << 16) | old_dwell_min, note "<cone> <g><f><u> <dT>[r]" or "<cone> <g><f><u> a<t_x>".
     *   WITNESS_LEARN (8): per learned-offset change, arg = new offset in 0.1 C, note "z2 +3.0 n5" / "z2 +9.0 big" /
     *     "z2 undo" / "z2 reset" / "z2 cal".
     *   WITNESS_TRIM (9): per zone trim change, arg = new trim in 0.1 C, note "seg4 +6.0". */
    EVENT_CODE_FIRING_WITNESS = 7,
    EVENT_CODE_FIRING_WITNESS_LEARN = 8,
    EVENT_CODE_FIRING_WITNESS_TRIM = 9,

    /* g4follow (owner 2026-12-23): guard 4's hand-off. WARN, `zone` = the zone that stopped climbing at its rail and now follows a peer, arg 0, note
     * "g4 stall z2>z1" (telemetry_format_g4_follow_note: zone 2 now driven from zone 1; "g4 stall z2" while no followed zone is known). The cause is not known. */
    EVENT_CODE_FIRING_G4_FOLLOW = 10,

    /* LEADBACK round 3 (review): a finish-short verdict was deferred because the lead back-off was holding a zone back: all zones now get full heat and the firing takes longer. WARN, `zone` = the zone of the verdict, arg 0,
     * note "lb off z2". Once per run. G4SAG-R1: the same event, note "creep z2", when the firing is put off because the zone still creeps toward its peak (PLATEAU-KNIFE). */
    EVENT_CODE_FIRING_LEADBACK_DEFER = 11,

    /* WELD-REPORT: a heater relay found stuck on (its own current sensor read current with every zone relay off, at a start that was then refused or at the end of a firing). ERROR, `zone` = the zone, arg 0, note "weld z2".
     * Written once per zone when the executor's weld notice gains the zone's bit; the notice and the event are reports only. */
    EVENT_CODE_FIRING_WELD = 12,

    /* LEFTOVERS-1: a zone's thermocouple was lost and the firing rode through on its neighbours (TC_LOST) and came back (TC_BACK). WARN / INFO, `zone` = that zone. TC_LOST arg 0, note "tc lost z2";
     * TC_BACK arg = seconds without the thermocouple, note "tc back z2 7m" (telemetry_format_tc_ride_note). Written by the telemetry task from the status poll (never by the executor task), once per episode,
     * and at most once per zone per 10 minutes (a loose contact cannot flood the log); a back is written only for a lost that was written. */
    EVENT_CODE_FIRING_TC_LOST = 13,
    EVENT_CODE_FIRING_TC_BACK = 14,

    EVENT_CODE_TUNE_STARTED = 16,
    EVENT_CODE_TUNE_DONE = 17,
    EVENT_CODE_TUNE_ABORTED = 18,

    /* FD-04: SYSTEM source. arg = UTC epoch seconds (uint32 bits stored in the int32) at the
     * SNTP sync. The record's uptime_s is stamped when the telemetry task emits it, up to ~1-2 s
     * AFTER the sync (task tick), so a decoder's utc = arg + (uptime_s' - uptime_s) runs
     * 1-2 s ahead of true UTC. Wall time is display only. */
    EVENT_CODE_SYS_TIME_SYNC = 32,
    /* FQ-01: SYSTEM source, first record of each boot. arg = boot_history seq (0 if unknown).
     * Decoders start a new boot segment here even if uptime did not decrease. */
    EVENT_CODE_SYS_BOOT = 33,
    /* AUDIT5 LOW-6: SYSTEM source, appended by GET /api/logs/firing and /api/logs/autotune after the last record when records were
     * unreadable (zero-length prefix or bad magic) and left out. arg = how many. */
    EVENT_CODE_SYS_LOG_SKIPPED = 34,
    /* AGEFW-2: SYSTEM source, written once when the element ageing result changes to one of the warning states (one zone weaker, a step in one zone,
     * wiring changed: WARN) or back from one (INFO, note "elements ok", "all weaker -15%", "z2 no result", "measuring" or "record cleared"). zone = the zone named, else EVENT_LOG_ZONE_NONE; arg = percent; note "step z2 -40%" /
     * "weak z3 -30%" / "swap?". A measurement report only; nothing in control reads it. */
    EVENT_CODE_SYS_ELEMENTS = 35,
} event_log_code_t;

/* 0xFF in the `zone` field means "not zone-specific" (a global/run-level
 * event). Kept out of the enum above -- it is a sentinel, not a code. */
#define EVENT_LOG_ZONE_NONE ((uint8_t)0xFFu)

typedef struct {
    uint8_t  severity;   /* event_log_severity_t */
    uint8_t  source;     /* event_log_source_t */
    uint8_t  code;       /* event_log_code_t, meaning depends on `source` */
    uint8_t  zone;       /* zone index, or EVENT_LOG_ZONE_NONE */
    uint32_t uptime_s;   /* seconds since boot (esp_timer_get_time()/1e6) */
    int32_t  arg;        /* event-specific: fault_guard, elapsed_s, etc. */
    char     note[EVENT_LOG_NOTE_LEN]; /* short free text; NUL-padded, may
                                         * be empty; truncated safely if the
                                         * caller's note is longer. */
} event_log_event_t;

/* Pure, host-testable: serializes `ev` into exactly EVENT_LOG_RECORD_SIZE
 * bytes at `out`, little-endian multi-byte fields, stamping the current
 * magic/version. `ev->note` need not be NUL-terminated if it fills all
 * EVENT_LOG_NOTE_LEN bytes; longer input than that is truncated, never
 * overrun. */
void event_log_encode(const event_log_event_t *ev, uint8_t out[EVENT_LOG_RECORD_SIZE]);

/* Pure, host-testable: parses EVENT_LOG_RECORD_SIZE bytes at `in` into
 * `out`. Returns false (out left untouched) if the magic or version byte is
 * not one this build recognizes -- e.g. a segment left over from the old
 * text-line format, or a byte-stream that has lost sync -- so a caller can
 * refuse that record with a clear message instead of misreading garbage as
 * a valid event. `out->note` is always NUL-terminated on success. */
bool event_log_decode(const uint8_t in[EVENT_LOG_RECORD_SIZE], event_log_event_t *out);

/* AUDIT5 LOW-6, pure: true when `n` bytes at `rec` are exactly one record this build can decode. The log
 * download sends only these; anything else (zero length, wrong size, bad magic) is counted and replaced by one
 * marker at the end. A zero-length chunk must never reach httpd_resp_send_chunk (it ends the response). */
bool event_log_stream_record_ok(const uint8_t *rec, size_t n);

/* AUDIT5 LOW-6, pure: the marker record (SYSTEM / EVENT_CODE_SYS_LOG_SKIPPED, arg = `skipped`). */
void event_log_encode_skipped_marker(uint32_t skipped, uint8_t out[EVENT_LOG_RECORD_SIZE]);

/* Device-only: encodes `ev` and appends it to the flash-backed store for
 * `kind` via the internal-stack flash worker (log_store_write_event(),
 * log_store_mount.c) -- same dispatch telemetry_log.c's old per-tick writes
 * used, just now called only on a genuine event instead of every 5s/10s.
 * Never blocks beyond that worker round trip; degrades the same way
 * log_store_append() always has (drops the record, returns an error, never
 * asserts/hangs) on a full or failing filesystem. */
esp_err_t event_log_emit(log_store_kind_t kind, event_log_severity_t severity, event_log_source_t source,
                          event_log_code_t code, uint8_t zone, int32_t arg, const char *note);

#ifdef __cplusplus
}
#endif

#endif // EVENT_LOG_H
