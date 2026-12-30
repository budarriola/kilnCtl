#ifndef CT_GCAL_SUPERVISE_H
#define CT_GCAL_SUPERVISE_H

/* Mode-neutral relay-on supervision for the ct_gcal task (single-channel guided cal AND CT setup).
 * Pure + host-testable: the live hardware reads come in through ctg_sup_hooks_t.
 *
 * While a relay is energized the run is supervised at CGCG_TEMP_POLL_MS: a lost heat grant, a stale browser poll,
 * a watched zone at its ceiling or with a lost thermocouple ends the run (the task cancels the engine, which forces
 * the relays off). While the relays are off only the poll dead-man (CGC_POLL_OFF_DEADMAN_MS) applies, in both modes. */

#include <stdbool.h>
#include <stdint.h>

#include "ct_commission_engine.h"
#include "ct_guided_cal_glue.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CGC_POLL_DEADMAN_MS 15000u      /* relays on */
#define CGC_POLL_OFF_DEADMAN_MS 120000u /* relays off (operator thinking time) */

/* What the supervisor needs to know about the running engine, whichever one it is. */
typedef struct {
    bool relays_on;
    uint8_t relay_mask; /* relays being energized */
    uint8_t zone_p1;    /* zone being heated, 1-based; 0 = no particular zone (single-channel wizard run) */
} ctg_view_t;

/* CT setup: the step being heated (valid while relays are on). */
void ctg_view_from_cce(const cce_t *e, ctg_view_t *v);

typedef struct {
    uint32_t (*now_ms)(void *ctx);
    bool (*grant_lost)(void *ctx); /* heat grant lost / unconfirmed / reboot hold */
    float (*ceiling_c)(void *ctx);
    uint8_t (*thermo_count)(void *ctx);
    bool (*zone_relay_mask)(void *ctx, uint8_t zi, uint8_t *mask);
    bool (*zone_is_onoff)(void *ctx, uint8_t zi);
    bool (*zone_tc_less_onoff)(void *ctx, uint8_t zi);
    void (*read_temp)(void *ctx, uint8_t zi, float *t_c, bool *valid);
    void *ctx;
} ctg_sup_hooks_t;

typedef struct {
    cgcg_temp_watch_t w[CGCG_ZONES];
    uint32_t last_ms;
    bool armed;
} ctg_supervise_t;

/* Zones whose temperature must be watched for this view. */
uint8_t ctg_watch_mask(const ctg_view_t *v, const ctg_sup_hooks_t *h);

/* Abort reason, or NULL. Call every task iteration. */
const char *ctg_supervise_step(ctg_supervise_t *sv, const ctg_view_t *v, const ctg_sup_hooks_t *h,
                               uint32_t last_poll_ms);

#ifdef __cplusplus
}
#endif
#endif
