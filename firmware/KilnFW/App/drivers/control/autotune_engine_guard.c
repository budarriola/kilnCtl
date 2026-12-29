#include "persist_scratch.h" // persist_scratch_alloc(): PSRAM-first scratch (IRAMGATE)
#include "zones_config_accessors.h" /* CFGOWN: zones_config_batch_begin()/_end() */
#include "autotune_engine_internal.h"
#include "heat_enable.h"
#include "profile_feasibility.h"

/* Shared low-level plumbing: "is a run in progress" and the abort entry points (operator Stop, watchdog, request).
 * See autotune_engine_internal.h's top comment for the split this file is one piece of. */

/* profile_feasibility.h's FEASIBILITY_TUNING_METHOD_STEP is a literal copy
 * of AUTOTUNE_METHOD_STEP (autotune_engine.h) kept out of that module to
 * avoid pulling in this whole state machine for one enumerator -- pinned
 * here, in the one .c that already includes both, so the two cannot drift
 * silently. Portable compile-time assert (not _Static_assert): this file is
 * #included directly by test_autotune_engine_prestart.c's host-test
 * executable, which (unlike most of this repo's host-test executables) is
 * NOT built with /std:c11 -- see kiln_cfg_store.c's identical-pattern
 * comment for the same reasoning. A negative array size is a hard error in
 * every C standard this file has ever been built under. */
typedef char autotune_method_step_matches_feasibility_check
    [(AUTOTUNE_METHOD_STEP == FEASIBILITY_TUNING_METHOD_STEP) ? 1 : -1];

bool state_is_running(autotune_engine_state_t s)
{
    return s == AUTOTUNE_ENGINE_ALLZONES;
}

uint32_t at_ticks_to_s(TickType_t t) { return (uint32_t)(t / configTICK_RATE_HZ); }
uint32_t at_ticks_to_ms(TickType_t t) { return (uint32_t)t * (1000u / configTICK_RATE_HZ); }

/* The single non-guard abort path. The all-zones run is the only run: the executor owns its heat and is never called with this lock held, so
 * the request is left for the engine task, which ends the run through its single exit funnel within a tick (autotune_az_task_tick).
 * Must be called with s_at.lock held, and only from a running state. */
void abort_locked(const char *reason)
{
    if (s_at.state != AUTOTUNE_ENGINE_ALLZONES) return;
    if (s_at.az_ws && s_at.az_ws->finishing) return; /* the exit funnel already fixed the outcome and its text (its own halt() must not rewrite it as an operator stop) */
    s_at.az_abort_req = true;
    s_at.az_abort_op = false; /* a fault, guard or watchdog abort; autotune_engine_abort_operator() sets it after a first request */
    snprintf(s_at.abort_reason, sizeof(s_at.abort_reason), "%s", reason ? reason : "aborted");
}

/* SL3-R2 A2: watchdog variant. The guard-9 task must never block on s_at.lock (the start path holds it
 * across a long section). Returns true if no autotune is running or the abort was applied; false if the
 * lock was not obtained within timeout_ms (caller retries next tick). */
bool autotune_engine_abort_bounded(const char *reason, uint32_t timeout_ms)
{
    if (s_at.lock == NULL) {
        return true;
    }
    if (xSemaphoreTake(s_at.lock, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        ESP_LOGW(AT_TAG, "autotune_engine_abort_bounded(%s): s_at.lock busy for %u ms -- retry next tick",
                 reason ? reason : "?", (unsigned)timeout_ms);
        return false;
    }
    if (!state_is_running(s_at.state)) {
        xSemaphoreGive(s_at.lock);
        return true;
    }
    abort_locked(reason);
    xSemaphoreGive(s_at.lock);
    ESP_LOGI(AT_TAG, "autotune zone %u aborted by watchdog: %s", s_at.zone_index, s_at.abort_reason);
    return true;
}

/* The operator Stop (LCD, web, PC, UART GUI): like autotune_engine_abort(), and an all-zones run that already has a valid dwell keeps its Quick result.
 * A fault abort already pending stays a fault (the request is not upgraded). */
void autotune_engine_abort_operator(const char *reason)
{
    if (s_at.lock == NULL) return;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    if (!state_is_running(s_at.state)) {
        xSemaphoreGive(s_at.lock);
        return;
    }
    const bool was_pending = s_at.state == AUTOTUNE_ENGINE_ALLZONES && s_at.az_abort_req;
    const bool was_op = was_pending && s_at.az_abort_op; /* a second operator Stop before the engine consumed the first is still an operator Stop (abort_locked clears the flag) */
    abort_locked(reason);
    if (s_at.state == AUTOTUNE_ENGINE_ALLZONES && s_at.az_abort_req && (!was_pending || was_op)) s_at.az_abort_op = true;
    xSemaphoreGive(s_at.lock);
    ESP_LOGI(AT_TAG, "autotune zone %u aborted by the operator: %s", s_at.zone_index, s_at.abort_reason);
}

void autotune_engine_abort(const char *reason)
{
    /* See the start checks' guard comment in autotune_engine.c. */
    if (s_at.lock == NULL) {
        ESP_LOGW(AT_TAG, "autotune_engine_abort() called before autotune_engine_start() -- refused");
        return;
    }
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    if (!state_is_running(s_at.state)) {
        xSemaphoreGive(s_at.lock);
        return;
    }
    abort_locked(reason);
    xSemaphoreGive(s_at.lock);
    ESP_LOGI(AT_TAG, "autotune zone %u aborted by request: %s", s_at.zone_index, s_at.abort_reason);
}
