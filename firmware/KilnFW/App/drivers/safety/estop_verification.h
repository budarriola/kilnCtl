// estop_verification -- persisted record of whether an operator has
// performed the bench verification procedure for the E-stop interlock
// (firmware/SaftyFW/README.md's "E-stop bench verification" section).
//
// WHY THIS EXISTS: 3b5ced00 made the firmware side of E-stop test-locked
// (relay_owner drives the pin low on TRIP, negative-tested) and documented
// the wiring (README.md/HARDWARE.md 5.1): pole 1, in series with the
// external line contactor's coil, is wiring the OWNER adds -- firmware
// cannot see it, cannot test it, and cannot know it was ever connected
// correctly. The honest coverage for a fact firmware structurally cannot
// observe is a documented manual procedure plus a durable, DELIBERATE record
// that a human performed it -- never something inferred from a GPIO read,
// because the whole point is that no GPIO read can tell pole 1 from an open
// circuit that happens to also read healthy.
//
// SAME NVS PATTERN AS crash_report.c/run_state.c, DELIBERATELY SIMPLER: a
// tiny versioned record in the same "kiln_cfg" namespace on KILN_NVS_PARTITION.
// No per-field CRC the way crash_report.c has one -- that module protects
// fields written from a fault path where memory could be half-written;
// this one is written only from a single explicit HTTP POST with one
// meaningful bit, so a version check on load is enough: a version mismatch or
// missing key both read as "unverified," which is the fail-safe direction
// (an operator who never confirmed reads exactly the same as one whose
// record failed to load).
//
// THE BOARD MUST HAVE SEEN THE INPUT OPEN FIRST (owner rule 2027-01-01: there
// is no option to turn the emergency stop off; a kiln with no button runs
// only with a wire across the two emergency stop terminals, and fitting that
// wire is the acceptance). A second record, "seen pressed", is written when
// the safety link is up and the safety processor's debounced input reads
// pressed, and kept over a power cycle (a wire user opens the cabinet with
// the breaker off in between). A confirmation is taken only when that record
// exists AND the link is up AND the input now reads not pressed; a
// successful confirmation uses the record up. Owner of both records: this
// file. The "seen" flag is set from safety_poll_task (RAM only) and written
// to flash by a job on the flash worker, never on the link receive path.
//
// WHAT CLEARS THESE RECORDS:
//   1. A factory reset of the "kiln" or "all" scope (factory_reset.c) --
//      handled for free: both live in KILN_NVS_PARTITION, which those scopes
//      erase whole.
//   2. A successful confirmation clears "seen" (uses it up).
//   3. NOT a reboot, an OTA or a config change: the procedure verifies
//      WIRING. (The old 0x0212 polarity commit hook is gone: the polarity is
//      fixed, there is nothing to re-verify against.)
#ifndef KILNCTL_ESTOP_VERIFICATION_H
#define KILNCTL_ESTOP_VERIFICATION_H

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Call once at boot (main_boot_early.c, alongside crash_report_init()/
// run_state_init()) so the NVS partition is up before any HTTP handler asks.
void estop_verification_init(void);

// True only after estop_verification_confirm() has been called and has not
// since been invalidated by estop_verification_clear(). Any load failure
// (never confirmed, corrupt record, version mismatch) reads false -- the
// fail-safe direction, per this header's own reasoning above.
bool estop_verification_is_verified(void);

// The deliberate operator action ("I have verified the E-stop interlock").
// Persists a verified record. Returns the underlying NVS error on failure --
// callers should treat any non-ESP_OK as "not actually recorded" and say so,
// not report success optimistically.
esp_err_t estop_verification_confirm(void);

typedef enum {
    ESTOP_CONFIRM_OK = 0,
    ESTOP_CONFIRM_NO_LINK,       /* safety link down: the input cannot be read */
    ESTOP_CONFIRM_STILL_PRESSED, /* input reads pressed right now */
    ESTOP_CONFIRM_NOT_SEEN,      /* the board never saw the input pressed since the last clear */
    ESTOP_CONFIRM_STORE_FAILED,  /* could not be recorded */
    ESTOP_CONFIRM_SAFETY_OLD,    /* the safety processor still holds the retired inverted-polarity setting */
} estop_confirm_result_t;

// Plain text when the safety processor still reports 1 for the retired polarity parameter 0x0212 (a new main board
// with an old safety processor: the off switch stays until that processor is updated). NULL otherwise, including an
// unknown value (no cache yet or stale): behaviour is unchanged then. Reads the main board's cached value only, no
// link traffic. Used by the readiness item and by the confirm route; never touches a running firing.
const char *estop_verification_safety_old_words(void);

// The one verdict the start gate and the readiness item both use: confirmed, and the safety processor does not still
// hold the retired inverted setting.
bool estop_verification_allows_start(void);

// The only way a confirmation is taken. `link_up` and `pressed_now` come from
// the safety link's current status. Refuses (without writing) unless the link
// is up, the input reads not pressed, and "seen pressed" is recorded; on
// success writes the verified record and uses the "seen" record up. An already
// verified board answers OK and writes nothing (a lost reply can be retried).
estop_confirm_result_t estop_verification_confirm_checked(bool link_up, bool pressed_now);

// Plain-words refusal text for the HTTP answer (NULL for ESTOP_CONFIRM_OK).
const char *estop_verification_refusal_words(estop_confirm_result_t r);

// True when the board has seen the input pressed since the last clear.
// RAM read, no flash access. Loaded once by estop_verification_init().
bool estop_verification_seen_pressed(void);

// Called every safety poll pass with the safety link's current view. RAM only,
// never touches flash: records "seen" when link_up && pressed && not yet
// verified, and marks a flash write as owed.
void estop_verification_note_input(bool link_up, bool pressed);

// True while a "seen" change is in RAM but not yet in flash.
bool estop_verification_seen_write_owed(void);

// Persists the owed "seen" record. Flash-worker context only (see
// flash_worker_lint.py). Clears the owed flag only when the write succeeded,
// so a failed write is retried on the next pass.
esp_err_t estop_verification_seen_write(void);

// Invalidates a standing verification (and the "seen" record with it). No
// production call site at present: a factory reset erases the partition whole.
// A missing/never-written record is already "unverified," so this is idempotent.
//
// The clear is confirmed by READ-BACK before ESP_OK is returned (one
// bounded erase-then-retry, then ESP_ERR_INVALID_STATE) -- see the
// implementation's comment for why a return code alone is not trusted for
// an NVS write on this board. A non-ESP_OK return means a standing
// "verified" record may still be readable, so the caller MUST surface the
// failure rather than logging it and reporting success: a stale
// "confirmed by operator" outliving a polarity change is the exact hazard
// this function exists to remove.
esp_err_t estop_verification_clear(void);

#ifdef __cplusplus
}
#endif

#endif // KILNCTL_ESTOP_VERIFICATION_H
