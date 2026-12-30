#ifndef ELEMENT_WATCH_FEED_H
#define ELEMENT_WATCH_FEED_H
/* AGEWATCH: the logic half of the feed. element_watch_feed_tick() is called once per telemetry tick (1 s) by the telemetry task, the ONLY writer of the
 * measurement. It sees only the plain inputs below, so the host tests drive the real code with fake sources; the target gather
 * (element_watch_feed_gather.c) fills them from the executor status, the relay shadow, the safety link and the zone configuration.
 *
 * What it does, in the order production calls it:
 *   - takes a posted clear ("Measure again", changed or switched kiln configuration, factory reset): the record is dropped and its file deleted;
 *   - reads the file once (idle only) and adopts it if its configuration hash is the live one; a changed zone hash restarts that zone's record (in memory; the file is replaced at the end of the first counted firing);
 *   - firing = the executor RUNNING/PAUSED, from its start (or the first tick seen after a restart) to its end. Autotune, sweep and manual switching
 *     are not firings. Samples only while RUNNING (not PAUSED), per zone: 4 s after a relay-on, then every 30 s while the relay stays on, only with a
 *     fresh current, a commissioned unshared channel (not a summed topology), K4 on, the relay state known and a valid zone temperature;
 *   - a firing with a fault or a trip is not used; a stopped one is used (the band rule decides); a restart in mid firing counts what was seen since;
 *   - at the end of a usable firing: band medians, ratios, one write of the record (never during a firing; a failed write retries when idle).
 * HARD RULE as element_watch.h: nothing here is read by a guard, trip, start refusal, duty, gain or the safety link. */
#include <stdbool.h>
#include <stdint.h>

#include "element_watch.h"

#ifdef __cplusplus
extern "C" {
#endif

#define EWF_FIRST_SAMPLE_MS 4000u  /* after a relay-on (the current envelope has settled) */
#define EWF_SAMPLE_PERIOD_MS 30000u /* while the relay stays on */
#define EWF_RETRY_MS 60000u         /* after a failed read or write; doubles with every further failure ... */
#define EWF_RETRY_MAX_MS 3840000u   /* ... up to 64 minutes (a full or broken store is not hammered, nor the log filled) */

typedef enum { EWF_RUN_IDLE = 0, EWF_RUN_RUNNING, EWF_RUN_PAUSED, EWF_RUN_DONE, EWF_RUN_FAULTED } ewf_run_t;

typedef struct {
    bool eligible;    /* a commissioned, unshared current channel for this zone, topology not summed, sensing installed */
    bool relay_on;    /* every heater relay of the zone commanded on (relay shadow), heat allowed */
    bool amps_fresh;  /* the safety link data is fresh and the channel sample finite */
    bool temp_valid;
    bool faulted;     /* the zone's own guard tripped */
    float amps;       /* the zone's current, summed over its channels */
    float cal;        /* the zone's sensor calibration factor (element_watch_zone_cal), 0 = unknown */
    float temp_c;     /* the zone's own thermocouple */
} ewf_zone_in_t;

typedef struct {
    uint32_t now_ms;
    ewf_run_t run;
    bool autotune;     /* the autotune engine is active or the executor runs the autotune profile: not a firing */
    bool k4_on;        /* the safety relay K4 is on (SAFETY_FLAG_RELAY) */
    bool relay_known;  /* the relay shadow exists */
    bool cfg_known;    /* the zone configuration is loaded (not a failed load running on defaults) and has zones */
    uint32_t zone_hash[EW_MAX_ZONES]; /* element_watch_zone_hash() of each present zone, 0 for a zone the kiln does not have */
    uint64_t run_key;  /* profile_executor_run_key(): changes at every run start */
    ewf_zone_in_t zone[EW_MAX_ZONES];
} ewf_in_t;

void element_watch_feed_tick(const ewf_in_t *in);

/* One zone's hash (FNV-1a, never 0): the zone index and its relay, thermocouple and current channel masks. */
uint32_t element_watch_zone_hash(uint8_t zone, uint8_t relay_mask, uint8_t thermo_mask, uint8_t ct_mask);

/* Is this zone's current usable as evidence: sensing installed, topology not summed, the zone has a heater relay and a current channel, every channel it
 * maps is commissioned (k_ct > 0) and none is shared with another zone (a neighbour's current would read as the zone's). */
bool element_watch_zone_eligible(uint8_t zone, uint8_t zone_count, bool installed, bool summed, const uint8_t ct_mask[EW_MAX_ZONES],
                                 const uint8_t relay_mask[EW_MAX_ZONES], const float k_ct[3]);

/* Amps reported per sensor volt, the mean over the zone's channels: ct_cal gain (when calibrated) / (front-end gain x k_ct). 0 when a channel has no k_ct.
 * The heater test on the Zones page rewrites k_ct from the measured total current and the nameplate, so the reported amps move although the element did not. */
float element_watch_zone_cal(uint8_t ct_mask, const float k_ct[3], const float gain[3], const float ct_cal_gain[3]);

/* Test hooks: the owner's record and the dirty flag. */
const element_watch_t *element_watch_feed_peek_for_test(void);
bool element_watch_feed_dirty_for_test(void);
void element_watch_feed_reset_for_test(void);

#ifdef __cplusplus
}
#endif
#endif /* ELEMENT_WATCH_FEED_H */
