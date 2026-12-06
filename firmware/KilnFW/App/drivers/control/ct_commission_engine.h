#ifndef CT_COMMISSION_ENGINE_H
#define CT_COMMISSION_ENGINE_H

/* CT commissioning (wizard step 8) -- pure, tick-driven state machine (no ESP-IDF, no HTTP, no link, host-testable).
 *
 * Operator flow: zero every CT with all relays off; then for each relay (one step per relay bit, not per zone) the
 * operator clamps the meter around the wire leaving that relay, presses heat; the engine energizes exactly that relay,
 * measures every CT's mV rise, de-energizes, attributes the CT with the highest rise to that relay's zone, and only
 * THEN asks for the clamp-meter amps.  After the last step a REVIEW plan (old vs new per CT, new zone->CT map) is shown;
 * confirm -> SETTLING (relays off) -> COMMIT_READY.  The engine NEVER writes anything: the glue commits the plan and
 * reports back with cce_commit_result().  Nothing is committed before cce_confirm().
 *
 * Reuses the CGC_* constants and cgc_compute() maths of ct_guided_cal_engine.h.
 *
 * Time bounds: AWAIT_PLACE CCE_PLACE_MAX_MS; AWAIT_AMPS / STEP_RESULT / REVIEW CGC_CONFIRM_MAX_MS each (CANCELLED,
 * "nothing was saved"); relays-off with no cce_poll() for CCE_POLL_DEADMAN_MS -> CANCELLED; relays on longer than
 * CGC_ON_MAX_MS -> FAILED; whole run CCE_RUN_MAX_MS.  While relays are on the glue keeps its own 15 s poll dead-man
 * (cce_last_poll_ms() exposes the last poll time).  Every terminal path calls force_off first. */

#include <stdbool.h>
#include <stdint.h>

#include "ct_guided_cal_engine.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CCE_CHANNELS CGC_CHANNELS
#define CCE_MAX_ZONES 4u
#define CCE_MAX_STEPS 4u
#define CCE_ZERO_MS 4000u
#define CCE_PLACE_MAX_MS 300000u
#define CCE_POLL_DEADMAN_MS 120000u
#define CCE_RUN_MAX_MS 1800000u
#define CCE_SAMPLE_MAX_MS 15000u   /* a sampling window that cannot collect valid samples fails after this */
#define CCE_INVALID_MAX 3u         /* consecutive invalid samples with relays on abort the heat */
#define CCE_COMMIT_MAX_MS 60000u   /* COMMIT_READY must be answered by cce_commit_result() within this */
#define CCE_AGREE_PCT 10.0f        /* same-CT readings (multi-relay zone / summed) must agree within this spread */
#define CCE_NO_CH 0xFFu

typedef enum {
    CCE_IDLE = 0,
    CCE_ZERO,          /* all relays off, averaging the zero of every fitted CT */
    CCE_AWAIT_PLACE,   /* operator places the clamp meter, then cce_heat() (or cce_skip()) */
    CCE_SAMPLING_OFF,  /* relays off, baseline window (starts only once the peak-hold settled after the last off) */
    CCE_ENERGIZED,     /* one relay on, live mV, window discarded */
    CCE_SAMPLING_ON,
    CCE_AWAIT_AMPS,    /* relays OFF, CT attributed, waiting for the clamp-meter amps */
    CCE_STEP_RESULT,   /* relays OFF, step status + a_fs shown; retry / next / amps correction */
    CCE_REVIEW,        /* plan built; confirm (unless blocked) / retry a step */
    CCE_SETTLING,      /* confirmed, relays off, waiting out the Pico write window */
    CCE_COMMIT_READY,  /* glue commits the review plan now, then calls cce_commit_result() */
    CCE_DONE,
    CCE_FAILED,
    CCE_CANCELLED
} cce_state_t;

typedef enum {
    CCE_ST_PENDING = 0,
    CCE_ST_OK,         /* clear winner, amps (if given) turned into a_fs */
    CCE_ST_NO_CT,      /* best rise below CGC_MIN_DELTA_MV */
    CCE_ST_AMBIGUOUS,  /* another CT rose >= CGC_WRONG_CH_RATIO x the winner */
    CCE_ST_BAD,        /* winner clear but the maths refused (reason in step.why) */
    CCE_ST_SKIPPED
} cce_step_status_t;

typedef enum { CCE_FAIL_NONE = 0, CCE_FAIL_REJECTED, CCE_FAIL_UNCONFIRMED } cce_fail_kind_t;

typedef struct {
    uint32_t (*now_ms)(void *ctx);
    void (*sample_mv)(void *ctx, float out_mv[3]);   /* NaN = invalid */
    bool (*energize)(void *ctx, uint8_t relay_mask); /* true only if the relay write was accepted */
    void (*force_off)(void *ctx);
    const char *(*gate_refusal)(void *ctx);          /* NULL when every gate holds */
    bool (*get_old)(void *ctx, uint8_t ch, float *a_fs, float *zero_mv); /* false when none stored */
    void *ctx;
} cce_hooks_t;

typedef struct {
    bool summed;                          /* true: only CT channel 2 counts, all zones map to it */
    uint8_t zone_count;                   /* 1..CCE_MAX_ZONES */
    uint8_t relay_mask[CCE_MAX_ZONES];    /* relays of each zone; bits 0..3 = heater relays 1-4, higher bits refused; 0 = unheated */
    uint8_t fitted_mask;                  /* bit c = CT channel c is fitted */
} cce_setup_t;

typedef struct {
    uint8_t zone;                         /* first zone using this relay */
    uint8_t relay;                        /* relay bit index 0..2 */
    uint8_t relay_zones;                  /* every zone listing this relay (note kept when shared) */
    cce_step_status_t status;
    uint8_t ch;                           /* winning CT, CCE_NO_CH when none */
    float off_mv[3], on_mv[3], rise_mv[3];
    float i_ref_a, a_fs;
    bool have_amps, have_a_fs;
    bool have_a_fs_old;                   /* committed cal of the winning CT, read when the step was attributed */
    float a_fs_old;
    char why[64];
} cce_step_t;

typedef struct {
    uint8_t ch;
    bool write;                           /* channel won at least one step -> committed */
    float a_fs_new, zero_new;             /* a_fs_new valid when write */
    bool have_old;
    float a_fs_old, zero_old;
    uint8_t zones_mask, relays_mask;      /* winning relays / their zones */
    uint8_t map_slot;                     /* lowest winning relay; identity ch when unused */
} cce_row_t;

typedef struct {
    cce_state_t state;
    uint8_t step_idx, step_count;
    cce_step_t steps[CCE_MAX_STEPS];
    float zero_mv[3], live_mv[3];
    bool relays_on;
    cce_row_t rows[CCE_CHANNELS];
    uint8_t zone_ct_new[CCE_MAX_ZONES];
    bool summed, blocked;
    char block_reason[192];
    char reason[256];
    cce_fail_kind_t fail_kind;
    uint32_t place_left_ms, wait_left_ms, on_left_ms; /* on_left: this heat window (settle + sample), not the cap */
    bool have_amps_pending;               /* provisional reading typed during the heat (never used to compute) */
    float amps_pending;
} cce_snapshot_t;

typedef struct {
    cce_hooks_t hooks;
    cce_setup_t setup;
    cce_state_t state;
    cce_step_t steps[CCE_MAX_STEPS];
    uint8_t step_count, cur;
    uint32_t t_state_ms, t_energized_ms, t_start_ms, t_last_off_ms, t_poll_ms;
    unsigned n_samples;
    double acc_mv[CCE_CHANNELS];
    float zero_mv[3], live_mv[3];
    bool relays_on, cancel_requested, confirm_requested, skip_requested, heat_requested;
    cce_row_t rows[CCE_CHANNELS];
    uint8_t zone_ct_new[CCE_MAX_ZONES];
    bool blocked;
    char block_reason[192];
    char reason[256];
    cce_fail_kind_t fail_kind;
    bool have_pending;                    /* amps typed during the heat of the current step: provisional only */
    float amps_pending;
    unsigned n_invalid;                   /* consecutive invalid CT samples while relays are on */
} cce_t;

void cce_init(cce_t *e, const cce_hooks_t *hooks);
/* Begin. NULL on accept (state ZERO), else a refusal reason (state unchanged). */
const char *cce_start(cce_t *e, const cce_setup_t *setup);
/* Operator pressed heat in AWAIT_PLACE. NULL on accept. */
const char *cce_heat(cce_t *e);
/* Skip the current step (AWAIT_PLACE or STEP_RESULT). NULL on accept. */
const char *cce_skip(cce_t *e);
/* Clamp-meter amps for the current step. During the heat (SAMPLING_OFF..SAMPLING_ON) the value is kept as a provisional
 * pre-fill only; AWAIT_AMPS computes and moves to STEP_RESULT; STEP_RESULT recomputes (correction). NULL on accept. */
const char *cce_submit_amps(cce_t *e, float i_ref_a);
/* Re-run step `idx` (STEP_RESULT / REVIEW: any step; AWAIT_AMPS: only the current step); back to AWAIT_PLACE for it. */
const char *cce_retry(cce_t *e, uint8_t idx);
/* Accept the step result (STEP_RESULT); moves to the next pending step or REVIEW. */
const char *cce_next(cce_t *e);
/* Accept the review plan (REVIEW, not blocked) -> SETTLING -> COMMIT_READY. */
const char *cce_confirm(cce_t *e);
/* Glue reports the commit outcome (COMMIT_READY only). ok -> DONE; else FAILED with kind + why. */
void cce_commit_result(cce_t *e, bool ok, cce_fail_kind_t kind, const char *why);
/* Heartbeat from the browser poll. Relays off and no poll for CCE_POLL_DEADMAN_MS -> CANCELLED. */
void cce_poll(cce_t *e);
uint32_t cce_last_poll_ms(const cce_t *e);
/* Current k_ct for a channel: the safety processor's value when readable and > 0, else the committed ESP row
 * when valid and > 0, else 0 (unknown). */
float cce_pick_k_ct(bool pico_ok, float pico_k, bool row_ok, float row_k);
/* True when a channel the review will write has no known current k_ct (k[ch] <= 0 or not finite): the commit must
 * not be sent, because unmoved zones' i_normal could not be rescaled. */
bool cce_k_ct_missing(const cce_t *e, const float k[CCE_CHANNELS]);
void cce_cancel(cce_t *e);
/* Drive the machine; call every ~100 ms. Returns true while still active. */
bool cce_tick(cce_t *e);
bool cce_is_active(const cce_t *e);
const char *cce_state_name(cce_state_t s);
const char *cce_step_status_name(cce_step_status_t s);
/* Fill the snapshot the glue serialises (time-left fields computed from now_ms). */
void cce_snapshot(const cce_t *e, cce_snapshot_t *out);

#ifdef __cplusplus
}
#endif
#endif
