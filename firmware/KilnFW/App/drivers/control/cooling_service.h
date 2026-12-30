/* cooling_service -- feeds cooling_estimate.h once a minute and serves its report (COOLING package, owner 2026-12-26).
 *
 * cooling_service_due()/cooling_service_feed() are called once per second from the executor task, OUTSIDE s_exec.lock; every 60th tick
 * the executor reads the thermocouples (only when idle: nothing is read for the estimate during a run, and never a second time in a tick)
 * and the service combines them per zone (and J7 when it may serve as a witness), checks whether a relay a HEATING zone owns is on
 * (kiln_io_owner) and whether a firing or an autotune is running, and feeds one sample. No new task, no new route. The estimator state (2.9 kB) is in PSRAM.
 *
 * FOR THE LCD BANNER (built: ui/ui_page_home_cool.c, sentences in control/cooling_text.c):
 *     cooling_report_t r;
 *     cooling_service_get(&r);
 *     r.info.state        COOLING_NONE / MEASURING / COOLING / SAFE (cooling_estimate.h)
 *     r.info.rate_c_per_h, r.info.eta_s (already rounded), r.info.hot_c, r.info.safe_c   (all degrees C / seconds)
 * O(1), lock-brief, safe from any task (the LVGL task included); the answer is at most 60 s old (a changed safe temperature shows within a second). Convert with unit_pref_convert(); show the clock time as now + eta_s in the page's 12-hour format.
 */
#ifndef COOLING_SERVICE_H
#define COOLING_SERVICE_H

#include <stdbool.h>

#include "cooling_estimate.h"
#include "esp_err.h"
#include "hw/MAX31856.h"
#include "thermo_channel_read.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Both once per second from the executor task (profile_executor_set_tick_hook). due(): a thermocouple reading is wanted this tick: a
 * sample is owed and no firing or autotune runs. feed(): every tick; takes the sample when one is owed, from the snapshot the executor
 * read in this very tick (NULL: none; the sample waits for the next tick that has one). No bus read of its own. During a run (an autotune with
 * the executor idle, a pause) due() is false; the sample stays owed and the kiln log's read (every 30 s, every state) delivers it (third review H3). */
bool cooling_service_due(void);
void cooling_service_feed(const ThermoChannelSnapshot *snap_or_null);

/* A copy of the latest report (state NONE before the first sample). */
void cooling_service_get(cooling_report_t *out);

#ifdef __cplusplus
}
#endif

#endif /* COOLING_SERVICE_H */
