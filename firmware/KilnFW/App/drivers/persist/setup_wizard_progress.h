// setup_wizard_progress -- thin, versioned NVS record of which steps of the
// whole-kiln setup wizard (docs/SETUP_WIZARD.md) have been visited.
//
// This module owns ONLY step-visited state: {state, timestamp, note} per
// step, nothing else. It never stores a copy of any config value (zone
// settings, PID gains, safety-processor params, ...) -- every such value's
// source of truth stays its existing store (zones_cfg via
// zones_config_json.h, the Pico's config_store via safety_cfg_store.h,
// etc). See docs/SETUP_WIZARD.md section 5 point 2: "the wizard can
// never disagree with the board about a value; at worst it disagrees about
// whether a step was visited" -- and section 9: "do not add a wizard-owned
// copy of any config value" (this repo's "reset one side of a pair" bug
// class, four confirmed instances -- see MEMORY.md
// project_reset_one_side_bug_class).
//
// PERSISTENCE (owner decision 2026-10-07, docs/CONFIG_FILESYSTEM.md): the
// record lives in ONE cfg LittleFS file (SETUP_WIZARD_PROGRESS_FILE_PATH,
// pref_cfg_fs rev-prefixed record). Saves go there ONLY. The legacy NVS record
// (namespace setup_wiz, every historical layout) is read at boot as a
// fallback, migrated forward in RAM and copied into the file; nothing writes it
// any more. This reverses the earlier "NVS only, deliberately" stance
// (docs/SETUP_WIZARD.md section 5 point 1): that rested on the cfg migration
// being mid-flight, and it is finished. While cfg is unmounted a save fails
// (the HTTP route refuses with 503 and the readiness cfg item names the cause);
// the step still applies live and reverts on reboot. The record holds no
// config value, so losing it costs only "which steps were visited".
//
// AUTHORITY: `/api/readiness` is authoritative over this store. A step
// recorded here as done, whose corresponding readiness item reports
// not_done, must render as REGRESSED, never as done -- the precedence rule
// is setup_wizard_progress_effective_state() below, a pure function so it
// can be exercised by a host test with no HTTP/readiness wiring at all.
// Wiring it to a live readiness snapshot is the setup-page shell's job
// (docs/SETUP_WIZARD.md implementation step 3), not this module's.
//
// SCHEMA HISTORY / MIGRATION: version 1 stored {state, ts} per step only.
// Version 2 appended `note[SETUP_WIZARD_NOTE_MAX]` to the TAIL of each
// per-step record -- same "append only at the true tail" discipline
// zones_config_migrate.c documents for its own per-zone structs. A v1 blob
// loads with every note defaulted to empty; nothing else changes. Version 3
// grew the step count 13->14 (added step 13, "Authentication (optional)").
// Version 4 DROPPED what was step 11 ("Coupling matrix (optional)", removed
// from the wizard 2026-09-19) and shifted every step after it down by one
// slot, landing SETUP_WIZARD_STEP_COUNT at 13. Version 5 (current) removes a
// second, separate step: the old standalone step 8 ("Current sensing:
// install & calibrate") was folded into step 7 (safety processor
// commissioning), which now also carries the CT channel-mapping and gain
// calibration fields, and every step after old 8 shifts down by one more
// slot -- SETUP_WIZARD_STEP_COUNT was then 12. Version 6 (current, 2026-12-13)
// folds the v5 step 8 ("CT mapping verification") into step 7 as well (the
// "Verify CT mapping" section of the safety/CT screen) and shifts every step
// after it down once more -- SETUP_WIZARD_STEP_COUNT is now 11. The merged
// step is DONE only if the old verification step was done (see
// setup_wizard_progress.c's merge_ct_verify_into_step7()). An old blob's real per-step
// state survives all the shifts (see setup_wizard_progress.c's
// remap_drop_index() and the version-specific migrate functions built on
// it); only whatever was recorded for a removed step itself is discarded,
// never anything else. Version 7 (2026-12-31) APPENDS step 11 ("Emergency stop") at the tail: a v6 blob loads with
// its 11 records unchanged and step 11 pending (the page takes that step's state from readiness until the user saves it).
#ifndef KILNCTL_SETUP_WIZARD_PROGRESS_H
#define KILNCTL_SETUP_WIZARD_PROGRESS_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// One row per docs/SETUP_WIZARD.md section 3's table (steps 0..10 as of
// 2026-12-13's merge of CT mapping verification into step 7).
// Kept in lockstep with setup_wizard_page.html's WIZARD_STEPS array -- the
// two used to drift silently (WIZARD_STEPS grew a 14th entry, step 13
// "Authentication (optional)", for the web-auth work while this constant
// stayed at 13, so GET /api/setup/progress never surfaced step 13 and POST
// rejected it with "step out of range"; found 2026-09-18 against the live
// bench board). setup_wizard_step_count_mirror_drift_check.py pins these two
// counts against each other so this cannot happen again silently.
#define SETUP_WIZARD_STEP_COUNT 12

// Step-numbering layout the page and POST /api/setup/progress agree on. Every progress POST must carry
// `layout=<this>`; a missing or different value (a tab opened before a step renumbering) is refused with 409, so a
// stale page can never mark the wrong step. Bump it with every change that renumbers steps (equal to
// SETUP_WIZARD_PROGRESS_VERSION today, but a separate constant: the page mirrors it as SETUP_WIZARD_LAYOUT and
// setup_wizard_step_count_mirror_drift_check.py pins the two).
#define SETUP_WIZARD_LAYOUT 7

/* cfg_fs relative path of the progress file (kiln-scope factory reset names it). */
#define SETUP_WIZARD_PROGRESS_FILE_PATH "setup_wiz.bin"

typedef enum {
    SETUP_WIZ_STEP_PENDING = 0,
    SETUP_WIZ_STEP_DONE = 1,
    SETUP_WIZ_STEP_SKIPPED = 2,
} setup_wizard_step_state_t;

static inline bool setup_wizard_step_state_is_valid(setup_wizard_step_state_t s)
{
    return s == SETUP_WIZ_STEP_PENDING || s == SETUP_WIZ_STEP_DONE || s == SETUP_WIZ_STEP_SKIPPED;
}

// Wire-format name <-> enum, shared by setup_progress_http.c's GET/POST
// handlers and this header's own host tests -- kept here (rather than
// file-static in the .c, like readiness_http.c's status_name()) so the
// endpoint's JSON shape can be exercised without dragging in
// esp_http_server, same "pure predicate split out for host testing" reason
// readiness_http.h gives for readiness_commissioning_status().
static inline const char *setup_wizard_step_state_name(setup_wizard_step_state_t s)
{
    switch (s) {
    case SETUP_WIZ_STEP_DONE: return "done";
    case SETUP_WIZ_STEP_SKIPPED: return "skipped";
    case SETUP_WIZ_STEP_PENDING:
    default: return "pending";
    }
}

static inline bool setup_wizard_step_state_from_name(const char *name, setup_wizard_step_state_t *out)
{
    if (strcmp(name, "pending") == 0) { *out = SETUP_WIZ_STEP_PENDING; return true; }
    if (strcmp(name, "done") == 0)    { *out = SETUP_WIZ_STEP_DONE; return true; }
    if (strcmp(name, "skipped") == 0) { *out = SETUP_WIZ_STEP_SKIPPED; return true; }
    return false;
}

// Max length of the free-text note (a skip reason, mainly -- section 5
// point 5: "[s]kipping is allowed and recorded with a reason"), NUL
// included.
#define SETUP_WIZARD_NOTE_MAX 32

// In-RAM view of one step's recorded state -- shape only, no config value.
typedef struct {
    setup_wizard_step_state_t state;
    uint32_t ts;                          // seconds since boot at last write (esp_timer, monotonic -- see .c)
    char note[SETUP_WIZARD_NOTE_MAX];     // "" unless state == SKIPPED (or a note was recorded some other way)
} setup_wizard_step_t;

// The effective state a caller (eventually the /setup page, via a live
// readiness snapshot) must render -- REGRESSED is not a stored value, only
// ever a computed one: see setup_wizard_progress_effective_state().
typedef enum {
    SETUP_WIZ_EFFECTIVE_PENDING = 0,
    SETUP_WIZ_EFFECTIVE_DONE = 1,
    SETUP_WIZ_EFFECTIVE_SKIPPED = 2,
    SETUP_WIZ_EFFECTIVE_REGRESSED = 3,
} setup_wizard_effective_state_t;

// THE precedence rule (docs/SETUP_WIZARD.md section 5 point 3):
// `/api/readiness` is authoritative over this store. A step stored as DONE
// whose readiness-backed item is applicable and reports not-ready must
// render as REGRESSED, never as DONE -- readiness wins.
//
// `readiness_applicable` is false for a step with no 1:1 readiness item
// (e.g. step 4, zone type) or when the caller has no live readiness
// snapshot yet -- in either case there is nothing to regress against, so
// the stored state is reported as-is. `readiness_ready` is only consulted
// when `readiness_applicable` is true.
//
// Pure function, no I/O -- host-testable with no NVS/HTTP/readiness stub at
// all, which is exactly what lets this precedence be negative-tested in
// isolation (see test_setup_wizard_progress.c).
static inline setup_wizard_effective_state_t setup_wizard_progress_effective_state(
    setup_wizard_step_state_t stored, bool readiness_applicable, bool readiness_ready)
{
    if (stored == SETUP_WIZ_STEP_DONE && readiness_applicable && !readiness_ready) {
        return SETUP_WIZ_EFFECTIVE_REGRESSED;
    }
    switch (stored) {
    case SETUP_WIZ_STEP_DONE:
        return SETUP_WIZ_EFFECTIVE_DONE;
    case SETUP_WIZ_STEP_SKIPPED:
        return SETUP_WIZ_EFFECTIVE_SKIPPED;
    case SETUP_WIZ_STEP_PENDING:
    default:
        return SETUP_WIZ_EFFECTIVE_PENDING;
    }
}

// Loads the persisted record: the cfg file, else the legacy NVS record
// (migrating an older-version blob if found). Never fails the boot: on any problem (partition absent, never
// written, corrupt/wrong-size/unrecognized-version blob), every step is
// left at {PENDING, 0, ""} -- the safe "nothing visited yet" state -- and
// ESP_OK is still returned, same convention as touch_cal_store_load()/
// display_power_cfg_start(). Idempotent; safe to call more than once.
esp_err_t setup_wizard_progress_start(void);

// Copies every step's current in-RAM state into out[SETUP_WIZARD_STEP_COUNT].
void setup_wizard_progress_get_all(setup_wizard_step_t out[SETUP_WIZARD_STEP_COUNT]);

// Single-step read. Returns ESP_ERR_INVALID_ARG (leaving *out untouched) for
// step_index >= SETUP_WIZARD_STEP_COUNT.
esp_err_t setup_wizard_progress_get_step(uint8_t step_index, setup_wizard_step_t *out);

// Largest decoded "note" form value the HTTP handler can see: its POST body cap
// (setup_progress_http.c SETUP_PROGRESS_BODY_MAX, 192) bounds it.
#define SETUP_WIZARD_NOTE_FORM_MAX 193

// Extracts the "note" field from a url-encoded form body into out (out_cap
// bytes, normally SETUP_WIZARD_NOTE_MAX), TRUNCATING to out_cap-1 bytes
// without splitting a UTF-8 sequence, never rejecting a long note. out is ""
// when the field is absent or empty. Returns false only if the decoded value
// cannot fit even the form scratch (body larger than the handler's cap).
bool setup_wizard_progress_note_from_form(const char *body, char *out, size_t out_cap);

// Records `state` (and `note`, which may be NULL/empty -- truncated to
// SETUP_WIZARD_NOTE_MAX-1 bytes if longer, never rejected outright, since a
// too-long note is an operator's free text, not a schema violation) for one
// step, stamps `ts` from the monotonic clock, and persists the whole record.
// Refuses (ESP_ERR_INVALID_ARG, in-RAM state left untouched) for
// step_index >= SETUP_WIZARD_STEP_COUNT or an out-of-range `state` value --
// this is how "unknown-step rejection" is enforced, since there is no other
// gate between an HTTP POST body and this call.
//
// In-RAM state updates first regardless of whether the cfg write below
// succeeds (same ordering as display_power_cfg_set()/unit_pref_set()); a
// persist failure (ESP_ERR_INVALID_STATE when cfg is not mounted) is logged
// loudly and returned, never silently discarded, but the live value already
// took effect for this boot.
esp_err_t setup_wizard_progress_set_step(uint8_t step_index, setup_wizard_step_state_t state, const char *note);

// Read-only dual-write status for GET /api/cfgfs; same contract as
// unit_pref_get_dualwrite_status(). The NVS side is the legacy current-layout (v6) record
// only. Any output pointer may be NULL.
void setup_wizard_progress_get_dualwrite_status(bool *file_valid, uint32_t *file_rev, bool *nvs_valid,
                                                uint32_t *nvs_rev, bool *diverged);

#ifdef __cplusplus
}
#endif

#endif // KILNCTL_SETUP_WIZARD_PROGRESS_H
