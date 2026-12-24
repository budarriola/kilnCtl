#ifndef RUN_ENERGY_FEED_H
#define RUN_ENERGY_FEED_H

/* cost-e1: target-side feed of run_energy_tick(), called once per second by the telemetry task. Gathers the plain inputs (executor state and
 * per-zone duty, the Pico energy counter, zone nameplate watts, wall clock) and hands them to the host-tested run_energy.c. No task, no
 * lock held across calls. */

#include "profile_executor.h"
#include "safety_link.h"

/* The link whose Frame E counter is read; NULL (or never set) means "no Pico counter", i.e. every run is estimated. */
void run_energy_feed_set_link(SafetyLinkClass *link);

/* One tick. `fst` is the executor status the caller already holds (read-only here). */
void run_energy_feed_service(const profile_exec_status_t *fst);

#endif /* RUN_ENERGY_FEED_H */
