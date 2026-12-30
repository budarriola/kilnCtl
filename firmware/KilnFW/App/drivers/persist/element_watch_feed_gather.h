#ifndef ELEMENT_WATCH_FEED_GATHER_H
#define ELEMENT_WATCH_FEED_GATHER_H
/* Target side of the element watch feed: called once per telemetry tick next to run_energy_feed_service(). Gathers the plain inputs of
 * element_watch_feed_tick() (executor status, relay shadow, safety link status and current sensing parameters, zone configuration) and hands them
 * over. Telemetry task only; no lock held across calls, no flash access (the feed's file access hops onto the flash worker). */
#include "profile_executor.h"

void element_watch_feed_service(const profile_exec_status_t *fst);

#endif /* ELEMENT_WATCH_FEED_GATHER_H */
