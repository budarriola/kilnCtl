#ifndef CT_COMMISSION_COMMIT_H
#define CT_COMMISSION_COMMIT_H

/* Glue between the pure CT setup engine (ct_commission_engine.h) and the Pico / ESP stores: builds the engine's
 * setup from the committed configuration, and commits its COMMIT_READY plan.
 *
 * Commit order (ct_commission_http.c runs it on the ct_gcal task, relays off, never under a lock):
 *   1. Pico: ONE safety_cfg_write_apply_pairs(commit=true) carrying map 0x0106+c (per_zone only), zone_ct_channel
 *      0x0320+z (per_zone only), k_ct/zero for every written channel and the rescaled i_normal of unmoved zones.
 *      A link/read-back failure is retried up to CGC_COMMIT_TRIES; ANY final failure unstages every id of the plan
 *      (the Pico keeps staged values after a failed write) and reports cce_commit_result(false, kind).
 *   2. Only after the engine is DONE: the ESP records (ct cal input per written channel, zones' ct_mask) -- never on
 *      failure. Their failures are warnings, the run stays DONE.
 * ct_topology (0x031F) is NEVER written here. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ct_commission_engine.h"
#include "safety_cfg_write.h"
#include "safety_link.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CTC_ZONES 3u        /* zone_ct_channel[] entries the Pico has */
#define CTC_MAX_PAIRS 20u   /* 3 map + 3 zone_ct + 3 x (k_ct + zero) + 3 i_normal = 15, with slack */
#define CTC_CFG_ZONES 8u    /* ESP zones a start request carries (CT setup uses zones 0-2) */
#define CTC_MAX_WARN 4u
#define CTC_WARN_LEN 120u

/* ---- start --------------------------------------------------------------- */
typedef struct {
    uint8_t zone_count;                         /* ESP thermo_count */
    uint8_t relay_mask[CTC_CFG_ZONES];          /* committed relay mask per zone (all ESP zones, not only 0-2) */
    bool summed;                                /* derived topology (ct_topology.h) */
    bool ct_installed;                          /* committed ct_installed (unset reads as installed) */
} ctc_cfg_in_t;

/* NULL and *out filled, or an operator refusal. fitted_mask is always 0x07: every CT channel is measured (a CT fitted
 * after the last setup must be detectable); the engine's attribution decides which ones carry a zone. */
const char *ctc_build_setup(const ctc_cfg_in_t *in, cce_setup_t *out);

/* ---- commit -------------------------------------------------------------- */
typedef struct {
    float (*channel_gain)(void *ctx, uint8_t ch);       /* ADC front-end gain of the channel */
    float (*pico_k_ct)(void *ctx, uint8_t ch);          /* Pico's committed k_ct, <= 0 when unknown */
    bool (*set_ct_cal_input)(void *ctx, uint8_t ch, float a_fs, float zero_mv); /* ESP record, source MANUAL */
    bool (*set_ct_mask)(void *ctx, uint8_t zone, uint8_t mask);                 /* no save */
    bool (*save_zones)(void *ctx);
    void (*delay_ms)(void *ctx, uint32_t ms);
    void *ctx;
} ctc_commit_hooks_t;

typedef struct {
    char warnings[CTC_MAX_WARN][CTC_WARN_LEN];
    uint8_t n_warn;
} ctc_commit_out_t;

/* Builds the pair list of the plan in `snap`. old_zone_ct/new_zone_ct: effective channel per zone, 0xFF = none
 * (CT_GAIN_WRITE_ZONES entries). False with `why` when a value is out of range or `cap` is too small. */
bool ctc_build_pairs(const cce_snapshot_t *snap, const uint8_t old_zone_ct[8], const uint8_t new_zone_ct[8],
                     const ctc_commit_hooks_t *h, safety_cfg_post_pair_t *pairs, size_t cap, size_t *n_out, char *why,
                     size_t why_cap);

/* Whole commit of an engine in COMMIT_READY: Pico write (retried / unstaged), cce_commit_result(), then on success the
 * ESP side. Returns true when the engine ended DONE. */
bool ctc_commit(cce_t *e, SafetyLinkClass *link, const ctc_commit_hooks_t *h, uint8_t zone_count, ctc_commit_out_t *out);

#ifdef __cplusplus
}
#endif
#endif
