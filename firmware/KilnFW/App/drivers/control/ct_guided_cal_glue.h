#ifndef CT_GUIDED_CAL_GLUE_H
#define CT_GUIDED_CAL_GLUE_H

/* Pure, host-testable decisions behind ct_guided_cal_http.c (no ESP-IDF, no hardware):
 *  - the energize sequence that actually closes K4 (zone relay, REQUEST_ENABLE claimant, bounded wait for the
 *    Pico's SAFETY_FLAG_RELAY) and unwinds on every failure,
 *  - the energized-window temperature supervision (ceiling / thermocouple lost), mirroring a sweep zone,
 *  - the start refusals (a relay already on, ct not installed, no thermo bus, safety not ready, ...),
 *  - the i_normal_a rescale that must ride in the same Pico transaction as the new CT scale. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- K4 energize sequence ------------------------------------------- */
#define CGCG_K4_WAIT_MS 6000u
#define CGCG_K4_POLL_MS 100u

typedef struct {
    uint32_t (*now_ms)(void *ctx);
    void (*delay_ms)(void *ctx, uint32_t ms);
    bool (*relay_energize)(void *ctx); /* zone relay write accepted */
    bool (*k4_acquire)(void *ctx);     /* heat_enable claim + REQUEST_ENABLE; false = no request is standing (link down): fail fast */
    bool (*k4_closed)(void *ctx);      /* SAFETY_FLAG_RELAY as the Pico reports it */
    void (*relays_off)(void *ctx);
    void (*k4_release)(void *ctx);
    void *ctx;
} cgcg_k4_ops_t;

typedef enum {
    CGCG_K4_OK = 0,
    CGCG_K4_RELAY_REFUSED,
    CGCG_K4_ACQUIRE_REFUSED, /* the heat_enable request could not be sent; relay forced off, claim released */
    CGCG_K4_NOT_CLOSED /* the Pico never reported K4 closed inside CGCG_K4_WAIT_MS; everything unwound */
} cgcg_k4_result_t;

/* Order: zone relay on, then the K4 claim, then wait for K4. On any failure the zone relays are forced off FIRST and
 * the claim released second (heat_enable.h's ordering rule). On OK the claim stays held; the caller releases it via
 * its force-off hook. */
cgcg_k4_result_t cgcg_energize_with_k4(const cgcg_k4_ops_t *ops);

/* ---- energized-window temperature supervision ----------------------- */
#define CGCG_TEMP_POLL_MS 500u       /* same cadence as the sweep (safety_link poll period) */
#define CGCG_TEMP_LOST_POLLS 2u      /* same as ZONE_SWEEP_TEMP_LOST_POLLS */

typedef enum { CGCG_TEMP_OK = 0, CGCG_TEMP_CEILING, CGCG_TEMP_LOST } cgcg_temp_verdict_t;

typedef struct {
    uint8_t invalid_streak;
} cgcg_temp_watch_t;

void cgcg_temp_watch_reset(cgcg_temp_watch_t *w);
/* One poll of one zone. Valid readings at or above ceiling_c are CEILING; CGCG_TEMP_LOST_POLLS consecutive invalid
 * readings are LOST (an invalid reading is never a ceiling hit). */
cgcg_temp_verdict_t cgcg_temp_watch_step(cgcg_temp_watch_t *w, float temp_c, bool valid, float ceiling_c);

/* ---- start refusals -------------------------------------------------- */
typedef struct {
    bool restore_in_flight, reset_in_flight;
    bool profile_running, autotune_running, sweep_active, cal_active;
    bool have_hw;        /* relay io, thermo bus present and initialized */
    bool relays_on;      /* any relay shadow bit set */
    bool ct_installed;   /* committed ct_installed (unset reads as installed) */
    bool link_up, power_counts_valid, peer_known, trip_latched;
    bool zone_live_conflict; /* zones_config_get_live_conflict(): zones share a relay; same refusal as a run/sweep */
} cgcg_start_in_t;

/* NULL when the run may start, else a short refusal. Nothing is touched on a refusal. */
const char *cgcg_start_refusal(const cgcg_start_in_t *in);

/* ---- i_normal_a rescale ------------------------------------------------ */
#define CGCG_ZONES 8u
/* amps_new = amps_old * (k_old / k_new) for every zone in (plan_mask & affected_mask); returns the mask of zones
 * rescaled. A non-positive/non-finite k leaves the amps untouched and returns 0. */
uint8_t cgcg_rescale_i_normal(float *amps, uint8_t plan_mask, uint8_t affected_mask, float k_old, float k_new);

/* Run token. start returns a non-zero token; ONLY a status poll carrying it stamps the dead-man heartbeat, so an
 * unrelated GET (the live-amps poller on every zones page and wizard step) can never keep a run alive. */
bool cgcg_token_matches(uint32_t expected, uint32_t supplied);

/* Zone/CT configuration the run was started against. Any change while it runs aborts the run (relay and CT
 * assignment are what make the energized relay the one the CT watches). */
typedef struct {
    uint8_t thermo_count;
    uint8_t relay_mask[CGCG_ZONES];
    uint8_t ct_mask[CGCG_ZONES];
} cgcg_cfg_snap_t;
bool cgcg_cfg_snap_equal(const cgcg_cfg_snap_t *a, const cgcg_cfg_snap_t *b);

/* True when the relay shadow has a bit set that this run did not command (a manual write or another owner got in). */
bool cgcg_unexpected_relays(uint8_t relay_shadow, uint8_t expected_mask);

/* True when a relay this run commanded on is no longer on in the shadow: something switched it off mid-measurement
 * (danger mode, a stop, a relays-off command). The measurement is then not a normal current and is never stored. */
bool cgcg_relays_dropped(uint8_t relay_shadow, uint8_t expected_mask);

/* Dead-man: true when no status poll has arrived for more than limit_ms (wrap-safe). */
bool cgcg_poll_stale(uint32_t now_ms, uint32_t last_poll_ms, uint32_t limit_ms);

#ifdef __cplusplus
}
#endif
#endif
