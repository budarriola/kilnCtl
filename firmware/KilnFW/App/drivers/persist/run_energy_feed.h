#ifndef RUN_ENERGY_FEED_H
#define RUN_ENERGY_FEED_H

/* cost-e1: target-side feed of run_energy_tick(), called once per second by the telemetry task. Gathers the plain inputs (executor and autotune run state, the
 * relay shadow, the Pico energy counter, zone nameplate watts, wall clock) and hands them to the host-tested run_energy.c. No task, no
 * lock held across calls. */

#include "kiln_io.h"
#include "profile_executor.h"
#include "safety_link.h"

/* The link whose Frame E counter is read; NULL (or never set) means "no Pico counter", i.e. every run is estimated. */
void run_energy_feed_set_link(SafetyLinkClass *link);

/* The relay shadow source for the estimate (the output stage's commanded relay state); NULL means every zone reads off (estimate 0). */
void run_energy_feed_set_io(const kiln_io_t *io);

/* The two sources set above (element_watch_feed_gather.c reads the same link and relay shadow; NULL when unset). */
SafetyLinkClass *run_energy_feed_get_link(void);
const kiln_io_t *run_energy_feed_get_io(void);

/* One tick. `fst` is the executor status the caller already holds (read-only here). */
void run_energy_feed_service(const profile_exec_status_t *fst);

#endif /* RUN_ENERGY_FEED_H */
