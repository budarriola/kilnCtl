#ifndef ELEMENT_WATCH_STATE_H
#define ELEMENT_WATCH_STATE_H
/* AGEWATCH: the one published state and the requests other tasks may make. OWNER: the telemetry task (element_watch_feed.c) is the only writer of
 * the measurement and of the published struct. Other tasks never touch the record; they
 *   - read a copy of the published struct (element_watch_get: a sequence-counter copy-out, no lock, never blocks, never waits on flash),
 *   - post a request (element_watch_restart "Measure again", element_watch_request_clear for a changed or switched kiln configuration, the
 *     factory reset) that the owner takes on its next tick.
 * Only zero-initialised statics: no lock initialiser (the .dram0.data budget), no allocation, no ESP or RTOS call. HARD RULE as element_watch.h. */
#include <stdbool.h>
#include <stdint.h>

#include "element_watch.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Copy of the last published result. Returns false (out zeroed, state EW_ST_NONE) before the owner published anything. */
bool element_watch_get(ew_out_t *out);

/* "Measure again": forget references and history, start from the next firing. Posts a request; the owner clears and persists when idle. */
void element_watch_restart(void);
/* A different kiln configuration or a reset: same effect, different caller (the record belongs to the kiln it was measured on). */
void element_watch_request_clear(void);

/* ---- owner side (element_watch_feed.c only) ---- */
void element_watch_state_publish(const ew_out_t *out);
/* True once per posted request (or burst of them): the owner clears its record. */
bool element_watch_state_take_clear(void);
/* Generation: moves with every clear request (the factory reset posts one); a queued write is dropped when it moved since it was built. */
uint32_t element_watch_state_gen(void);
void element_watch_state_reset_for_test(void);

#ifdef __cplusplus
}
#endif
#endif /* ELEMENT_WATCH_STATE_H */
