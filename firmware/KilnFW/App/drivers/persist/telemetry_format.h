// telemetry_format -- pure formatters for the firing/autotune telemetry
// lines telemetry_log.c emits over the debug UART, split out into their own
// no-FreeRTOS/no-ESP-IDF-logging file for the exact reason dashboard_json.c
// was split out of dashboard_http.c (see that file's own doc comment):
// these functions only ever touch profile_exec_status_t/
// autotune_engine_status_t and a caller-owned buffer, so pulling them out of
// telemetry_log.c (which needs FreeRTOS task creation, ESP_LOGI, and
// MALLOC_CAP_SPIRAM to actually run the emitting task) is what lets them be
// host-tested at all -- linking a host test against real
// profile_executor_get_status()/autotune_engine_get_status() bodies would
// drag in the whole control-task/relay_authority/thermal_guard dependency
// graph for no reason, when all a formatting test needs is the struct shape.
#ifndef TELEMETRY_FORMAT_H
#define TELEMETRY_FORMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "autotune_engine.h"
#include "event_log.h"
#include "profile_executor.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bumped any time a field is added, removed, or changes meaning/units in
 * either format below -- carried as the "ver=" key on every FIRE line (and
 * the same numeral prefixes TUNE's tag too, "KTELn") so a PC-side parser
 * written against an older schema fails loudly (unknown/missing key)
 * instead of silently misreading a shifted line. */
#define TELEMETRY_LOG_SCHEMA_VERSION 1u

/* One line, tag "KTEL<ver> FIRE": elapsed time, profile/segment/dwell state,
 * the executor's current RAMPED target (profile_exec_status_t::target_c,
 * NOT a segment endpoint), then per ACTIVE zone: actual_c, actual_valid,
 * the signed error (actual - target, 0 if !actual_valid), commanded duty,
 * and the two feedforward-hold diagnostics (ff_hold_used_matrix/
 * ff_hold_infeasible). A zone with .active == false is skipped entirely,
 * same convention as profile_exec_zone_status_t itself.
 *
 * Per-zone firing_stats (mean_error_c etc., profile_exec_firing_stats_t) are
 * deliberately NOT included here -- unlike dashboard_json.c's JSON, this
 * line has to fit inside ONE uart_log_bridge.c queue entry (UART_LOG_TEXT_MAX
 * bytes, currently UART_PROTO_MAX_PAYLOAD-1 = 252); adding firing_stats'
 * ~16 more fields per zone would add on the order of 200 more bytes at 3
 * zones and blow that single-entry budget for data that is already visible
 * over HTTP (GET /api/profile_exec).
 *
 * Follows the exact snprintf-return convention dashboard_json.c's
 * append_zone_status_json() already uses in this codebase: the return value
 * is the number of bytes that WOULD have been written for an unbounded
 * buffer (so a caller compares it against cap to detect truncation), and
 * out[] is ALWAYS left NUL-terminated and never written past cap-1
 * regardless of how small cap is, down to cap==0 (nothing written at all).
 * Worst case at MAX31856_CHANNEL_COUNT==5 all-active zones is bigger than
 * UART_LOG_TEXT_MAX -- see telemetry_format.c's own comment on this
 * function for the exact arithmetic and why that's flagged rather than
 * "fixed": a real run targets at most a handful of zones. */
int telemetry_format_firing(const profile_exec_status_t *st, char *out, size_t cap);

/* One line, tag "KTEL<ver> TUNE": state, method, zone, elapsed time in the
 * current phase, sample_count, actual_c, actual_valid, commanded duty. When
 * state == AUTOTUNE_ENGINE_DONE, appends the fitted model (whichever of
 * model/relay is valid for this run's method), the confidence flags, and
 * proposed_gains. When state == AUTOTUNE_ENGINE_ABORTED, appends
 * abort_reason, sanitized (see telemetry_sanitize_token() in the .c) so a
 * free-text reason can never embed a space/'='/'"' of its own and break
 * this format's whitespace-delimited key=value parsing. Same NUL-
 * termination/truncation-safety and snprintf-return convention as
 * telemetry_format_firing() above. */
int telemetry_format_autotune(const autotune_engine_status_t *st, char *out, size_t cap);

/* PID_EXPANSION_PLAN.md sec 7.1/7.4: EVENT_CODE_FIRING_RAMP_LAG_STARTED/
 * CLEARED's note-byte encoding -- see event_log.h's doc comment on those
 * two codes for why +128 with a clamp to [-126,126] rather than a raw
 * signed byte (avoids event_log_emit()'s strncpy() truncating the note on
 * an embedded 0x00). Pure, split out here (not telemetry_log.c, which
 * needs FreeRTOS/ESP_LOGI and is not host-testable) for the same reason
 * telemetry_format_firing()/telemetry_format_autotune() above are. */
uint8_t telemetry_ramp_lag_encode_rate_byte(float rate_c_per_hr);

/* Pure edge detector for one zone's ramp_lag_sustained, mirroring
 * telemetry_log.c's own firing_event_code_for_transition()'s shape:
 * returns -1 (out_note left untouched) if this tick is not a rising/
 * falling edge, else the event_log_code_t and the arg/note the caller
 * should pass to event_log_emit(). Takes the CURRENT tick's status fields
 * for a rising edge (STARTED) and the CALLER-REMEMBERED previous-tick
 * fields for a falling edge (CLEARED) -- profile_exec_zone_status_t reads
 * 0 for held_s/rates the instant ramp_lag_sustained clears (profile_
 * executor_ramp_assist.c's ramp_assist_zone_lag_tick() resets on the very
 * same tick), so the numbers a CLEARED event needs to report must be
 * captured BEFORE that reset, by the caller's own per-zone tracking
 * (telemetry_log.c's lag_prev_* arrays), not read back out of this tick's
 * snapshot. */
/* True when the firing transition event may be emitted for this profile id (see the definition). */
bool telemetry_firing_event_allowed(int firing_code, uint8_t profile_id);
int telemetry_ramp_lag_event_for_transition(bool prev_sustained, bool cur_sustained, float actual_c,
                                            float cur_commanded_rate, float cur_achieved_rate,
                                            float prev_held_s, float prev_commanded_rate,
                                            float prev_achieved_rate, int32_t *out_arg,
                                            uint8_t out_note[EVENT_LOG_NOTE_LEN]);

/* finshort: the event note of a DONE firing that ended on guard 4's drift check ("g4 short z<zone1>", zone1 = 1-based). `existing` is a note already chosen for this event
 * (the dwell credit "dwc=<n>s") or NULL/empty. When both fit in `cap` bytes the result is "<existing> g4 short z<n>"; otherwise the g4 note wins (it is the only record that a guard
 * ended the firing). Returns the length written (always NUL-terminated; 0 when cap is 0). */
size_t telemetry_format_drift_end_note(char *out, size_t cap, const char *existing, int zone1);
/* TIMELIMIT: the note of a firing that the longest-firing limit ended: "limit 36h", or "limit 36h cool" in the cooling after the peak (at most 15 chars, the note field). */
size_t telemetry_format_limit_end_note(char *out, size_t cap, unsigned limit_h, bool cooling);
/* The shared form of the finished-short end notes: "<tag> z<N>" appended to an existing note when both fit, else alone. LEADBACK M2 uses the tags "hwcap" (0.30 cone end) and "slow" (12 h end). */
size_t telemetry_format_end_note(char *out, size_t cap, const char *existing, const char *tag, int zone1);
/* G4CLIMB: the event note of a DONE firing that ended on the plateau test ("plateau z<zone1>", 1-based). An existing "dwc=" note is kept when both fit, else the plateau note wins (it is the record that a guard ended the firing). */
size_t telemetry_format_plateau_end_note(char *out, size_t cap, const char *existing, int zone1);
/* STALLEND: the note of a stalled ramp that had the heat work of its cone ("hwend zN", same append rules as the plateau note). */
size_t telemetry_format_heatwork_end_note(char *out, size_t cap, const char *existing, int zone1);
size_t telemetry_format_j7_end_note(char *out, size_t cap, const char *existing, int zone1); /* onezone1a: "g1 short zN", an existing dwc= note kept (compact form when both do not fit) */

/* g4follow: the event note of guard 4's hand-off, "g4 stall z<zone1>>z<follow1>" (1-based zones; follow1 <= 0 = not known yet: "g4 stall z<zone1>"). Returns the length written
 * (always NUL-terminated; 0 when cap is 0). A zone outside 1..99 is written as 0. */
size_t telemetry_format_g4_follow_note(char *out, size_t cap, int zone1, int follow1);

/* LEFTOVERS-1: thermocouple ride-through episodes for the event log. One per zone; `riding` = the status poll shows the zone riding through on a lost thermocouple. step() returns TELEMETRY_TC_RIDE_NONE,
 * _LOST (write TC_LOST now) or _BACK (write TC_BACK, *out_dur_s = seconds without the thermocouple). A lost is written at most once per TELEMETRY_TC_RIDE_MIN_GAP_S per zone (a loose contact cannot flood the log);
 * the back follows only a written lost. now_s is any monotonic seconds (the run's elapsed time). reset() at every run start/end. */
#define TELEMETRY_TC_RIDE_MIN_GAP_S 600u
enum { TELEMETRY_TC_RIDE_NONE = 0, TELEMETRY_TC_RIDE_LOST = 1, TELEMETRY_TC_RIDE_BACK = 2 };
typedef struct {
    bool     riding;
    bool     logged;       /* the lost of this episode was written */
    bool     ever_logged;
    uint32_t start_s;
    uint32_t last_logged_s;
} telemetry_tc_ride_t;
void telemetry_tc_ride_reset(telemetry_tc_ride_t *st);
int telemetry_tc_ride_step(telemetry_tc_ride_t *st, bool riding, uint32_t now_s, uint32_t *out_dur_s);
/* "tc lost z2" (dur_s < 0) or "tc back z2 45s" / "z2 7m" / "z2 1h7m". Always NUL-terminated within cap. */
size_t telemetry_format_tc_ride_note(char *out, size_t cap, int zone1, int32_t dur_s);

/* LEADBACK (second review L1): the deferral event (EVENT_CODE_FIRING_LEADBACK_DEFER) is due once per deferral. `*prev` is the deferral flag seen at the last poll (updated here, in every state); due = the flag
 * newly set while the run is RUNNING. A pause does not clear the flag, so it is not written again after it; the next run start clears the flag and re-arms it. */
bool telemetry_leadback_event_due(bool *prev, bool deferred, bool running);

#ifdef __cplusplus
}
#endif

#endif // TELEMETRY_FORMAT_H
