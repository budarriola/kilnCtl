#ifndef CT_GUIDED_CAL_ENGINE_H
#define CT_GUIDED_CAL_ENGINE_H

/* Guided CT calibration -- pure, tick-driven state machine (no ESP-IDF, host-testable).
 *
 * Flow: start -> sample OFF voltage (averaged, relays off) -> energize ONE relay (the one the CT
 * watches) -> ENERGIZED (live mV, automatic ~10 s settle) -> sample ON voltage (averaged) -> force relays
 * off -> (AWAIT_AMPS, relays off, only if the operator's clamp-meter amps are not in yet) -> CONFIRM
 * (operator sees old vs new and accepts, bounded wait; amps may still be corrected) -> settle (K4/heat off)
 * -> commit (durable Pico write) -> DONE.  Amps are accepted any time from SAMPLING_OFF through CONFIRM.
 * Relays are on only for the settle + on window.  The commit hook is NEVER called while relays are on.
 *
 * Maths (CURRENT_SENSE.md model, same as safety_ct_cal_convert()): a_fs [A per probe volt] =
 * sqrt2 * I_ref / ((on_mv - off_mv)/1000) (mV are peak-hold, A_fs is per V RMS); zero_mv = off_mv.  The glue converts a_fs/zero_mv to
 * k_ct_v_per_a / zero_counts through the existing ct_cal path. */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CGC_CHANNELS 3u
#define CGC_OFF_SAMPLE_MS 2000u
#define CGC_ON_SAMPLE_MS 2000u
#define CGC_MIN_SAMPLES 8u
#define CGC_ENERGIZED_SETTLE_MS 10000u /* min energized time before the ON window (peak-hold settle, bench-measured ~10 s) */
#define CGC_ON_MAX_MS 60000u       /* hard cap: energized time, enforced by the firmware not the browser */
#define CGC_SETTLE_MS 5000u        /* relays off -> Pico accepts a durable write (2 s enable-recent window) */
#define CGC_COMMIT_TRIES 3u
#define CGC_COMMIT_RETRY_MS 2000u
#define CGC_MIN_DELTA_MV 20.0f     /* on-vs-off difference below this is noise/crosstalk, not a calibration (a 5-20 mV delta is what a neighbouring cable induces) */
#define CGC_CONFIRM_MAX_MS 120000u /* operator has this long to confirm the computed result; relays are already off */
#define CGC_I_REF_MIN_A 0.05f
#define CGC_I_REF_MAX_A 2000.0f
#define CGC_A_FS_MIN 0.1f          /* mirror SAFETY_CT_CAL_A_FS_MIN/MAX */
#define CGC_A_FS_MAX 2000.0f
#define CGC_ZERO_MV_MIN (-200.0f)
#define CGC_ZERO_MV_MAX 200.0f
#define CGC_WRONG_CH_RATIO 0.5f    /* another channel carrying >= 0.5x I_ref (in amps via its committed A_fs; or, when it has
                            * no committed cal, a mV rise >= 0.5x the watched CT's own rise) => wrong channel */

typedef enum {
    CGC_IDLE = 0,
    CGC_SAMPLING_OFF,
    CGC_ENERGIZED,       /* relay ON, live display, automatic settle, window discarded */
    CGC_SAMPLING_ON,     /* energized, averaging the on voltage; relays off the moment it ends */
    CGC_AWAIT_AMPS,      /* relays OFF, on window done, waiting for the operator's clamp-meter amps */
    CGC_CONFIRM,         /* relays OFF, result computed, waiting for the operator to confirm old vs new */
    CGC_SETTLING,        /* relays commanded off, waiting out the Pico's write window */
    CGC_COMMITTING,
    CGC_DONE,
    CGC_FAILED,
    CGC_CANCELLED
} cgc_state_t;

typedef struct {
    uint32_t (*now_ms)(void *ctx);
    /* mV at the probe output (gain-corrected) for all three channels; NaN = invalid. */
    void (*sample_mv)(void *ctx, float out_mv[3]);
    bool (*energize)(void *ctx, uint8_t relay_mask); /* true only if the relay write was accepted */
    void (*force_off)(void *ctx);
    /* NULL when every gate holds (link ready, no trip, no run); else a short reason. */
    const char *(*gate_refusal)(void *ctx);
    /* Old calibration for ch; false when none stored. */
    bool (*get_old)(void *ctx, uint8_t ch, float *a_fs, float *zero_mv);
    /* Durable write (ct_cal path + read-back). Only ever called with relays off. */
    bool (*commit)(void *ctx, uint8_t ch, float a_fs, float zero_mv, char *reason, unsigned cap);
    void *ctx;
} cgc_hooks_t;

typedef struct {
    cgc_state_t state;
    uint8_t ch;
    uint8_t relay_mask;
    bool relays_on;
    uint32_t t_state_ms, t_energized_ms, t_commit_try_ms;
    unsigned n_samples;
    double acc_mv[CGC_CHANNELS];
    float off_mv[CGC_CHANNELS], on_mv[CGC_CHANNELS], live_mv[CGC_CHANNELS];
    float i_ref_a;
    bool amps_submitted, cancel_requested, confirm_requested;
    unsigned commit_tries;
    /* result */
    float a_fs_new, zero_mv_new, a_fs_old, zero_mv_old, old_err_pct, change_pct; /* change_pct: new vs old A_fs, valid with have_old */
    bool have_old, have_result;
    uint8_t dominant_ch;
    char reason[96];
    cgc_hooks_t hooks;
} cgc_t;

void cgc_init(cgc_t *e, const cgc_hooks_t *hooks);
/* Begin. Returns NULL on accept, else a refusal reason (state unchanged). */
const char *cgc_start(cgc_t *e, uint8_t ch, uint8_t relay_mask);
/* Operator's clamp-meter reading; valid SAMPLING_OFF..CONFIRM (recomputes in CONFIRM). NULL on accept. */
const char *cgc_submit_amps(cgc_t *e, float i_ref_a);
/* Operator accepts the computed result; valid only in CONFIRM. NULL on accept. */
const char *cgc_confirm(cgc_t *e);
void cgc_cancel(cgc_t *e);
/* Drive the machine; call every ~100 ms. Returns true while still active. */
bool cgc_tick(cgc_t *e);
bool cgc_is_active(const cgc_t *e);
const char *cgc_state_name(cgc_state_t s);
/* Pure maths (exposed for tests). Returns NULL on success else reason. */
const char *cgc_compute(float off_mv, float on_mv, float i_ref_a, float *a_fs, float *zero_mv);

#ifdef __cplusplus
}
#endif
#endif
