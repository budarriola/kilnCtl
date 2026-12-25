#pragma once
/* The autotune event-log edge detector of telemetry_log.c, split out so a host test drives it (telemetry_log.c itself is task-only).
 * prev/cur are consecutive samples of autotune_engine_get_status().state. `restored` is the status' az_restored: a DONE result reloaded
 * from flash after a restart is not an event of this boot, so IDLE -> DONE with restored set emits nothing (no TUNE_STARTED / TUNE_DONE
 * every boot). Returns the EVENT_CODE_TUNE_* to log, or -1. */
#include <stdbool.h>
#include "autotune_engine.h"
#include "event_log.h"

static inline int autotune_event_code_for_transition(autotune_engine_state_t prev, autotune_engine_state_t cur, bool restored)
{
    if (prev == cur) {
        return -1;
    }
    if (restored && cur == AUTOTUNE_ENGINE_DONE) {
        return -1;
    }
    if (cur != AUTOTUNE_ENGINE_IDLE && prev == AUTOTUNE_ENGINE_IDLE) {
        return EVENT_CODE_TUNE_STARTED;
    }
    if (cur == AUTOTUNE_ENGINE_DONE) {
        return EVENT_CODE_TUNE_DONE;
    }
    if (cur == AUTOTUNE_ENGINE_ABORTED) {
        return EVENT_CODE_TUNE_ABORTED;
    }
    return -1;
}

/* M1 (ATHEADROOM P4 B6): an all-zones run that ends DONE with the test-stop flag stored nothing and carries its reason in the status; its event is a WARN like an abort
 * (a plain DONE stays INFO). The note is the 16-byte event field: only a marker, the reason text itself is in the status. */
static inline event_log_severity_t autotune_event_severity(int code, uint32_t az_flags)
{
    if (code == EVENT_CODE_TUNE_ABORTED) return EVENT_LOG_SEV_WARN;
    if (code == EVENT_CODE_TUNE_DONE && (az_flags & AUTOTUNE_AZ_FLAG_TEST_STOP) != 0u) return EVENT_LOG_SEV_WARN;
    return EVENT_LOG_SEV_INFO;
}
static inline const char *autotune_event_note(int code, uint32_t az_flags)
{
    return (code == EVENT_CODE_TUNE_DONE && (az_flags & AUTOTUNE_AZ_FLAG_TEST_STOP) != 0u) ? "test stop" : NULL;
}
