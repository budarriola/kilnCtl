// profile_executor_run_limit -- TIMELIMIT (owner 2026-12-31): the longest firing. Pure and header-only (no FreeRTOS, no I/O, no globals).
// The setting is whole hours, 1..168, default 36. The clock is the executor's own time since the start (total_elapsed_s: accumulated from the executor's tick period,
// so a wall-clock change cannot end a firing, and frozen while paused); a controlled cooling segment counts. The executor ends the firing finished short at the limit
// (WZR_LIMIT_END, state done, heaters off through the normal end path). The autotune keeps its own 16 h cap and ignores this limit.
#ifndef PROFILE_EXECUTOR_RUN_LIMIT_H
#define PROFILE_EXECUTOR_RUN_LIMIT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RUN_LIMIT_DEFAULT_H 36u
#define RUN_LIMIT_MIN_H 1u
#define RUN_LIMIT_MAX_H 168u

static inline bool run_limit_valid_h(uint32_t h) { return h >= RUN_LIMIT_MIN_H && h <= RUN_LIMIT_MAX_H; }

/* The limit in seconds. */
static inline uint32_t run_limit_s(uint8_t limit_h) { return (uint32_t)limit_h * 3600u; }

/* True when the firing's own elapsed time has reached the limit. O(1), no clock. */
static inline bool run_limit_reached(uint32_t elapsed_s, uint8_t limit_h) { return elapsed_s >= run_limit_s(limit_h); }

/* Seconds left to the limit (0 when reached). */
static inline uint32_t run_limit_left_s(uint32_t elapsed_s, uint8_t limit_h)
{
    const uint32_t l = run_limit_s(limit_h);
    return elapsed_s >= l ? 0u : l - elapsed_s;
}

/* A new value is refused while a firing runs when it would already be reached (the firing is not ended by a settings change). */
static inline bool run_limit_refuses(uint32_t elapsed_s, uint8_t new_h) { return run_limit_reached(elapsed_s, new_h); }

#ifdef __cplusplus
}
#endif

#endif /* PROFILE_EXECUTOR_RUN_LIMIT_H */
