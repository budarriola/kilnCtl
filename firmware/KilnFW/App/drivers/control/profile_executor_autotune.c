/* E3g: executor autotune run entry points (AUTOTUNE_ALL_ZONES_PLAN.md "E3 split"). The start body is
 * profile_executor_run() itself (reserved id PROFILE_EXEC_AT_PROFILE_ID plus a request posted here), so every refusal
 * and claim is the same code; this file owns the autotune-specific API and the board-wide lock accessors. */

#include "profile_executor_internal.h"

#include <string.h>

bool profile_executor_run_autotune(const profile_t *prof, const profile_exec_at_cfg_t *cfg, char *err_msg,
                                   size_t err_cap)
{
    if (prof == NULL || cfg == NULL) {
        if (err_msg) snprintf(err_msg, err_cap, "autotune run: no schedule or gains");
        return false;
    }
    if (s_exec.lock == NULL) {
        if (err_msg) snprintf(err_msg, err_cap, "profile executor not started");
        return false;
    }
    /* The start body is profile_executor_run() (one copy, no wrapper frame on the httpd start path): post the
     * request bound to this task, start with the reserved id, then clear it on every path. */
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    if (s_exec.at_req_prof != NULL) {
        xSemaphoreGive(s_exec.lock);
        if (err_msg) snprintf(err_msg, err_cap, "another autotune start is in progress");
        return false;
    }
    s_exec.at_req_prof = prof;
    s_exec.at_req_cfg = cfg;
    s_exec.at_req_task = xTaskGetCurrentTaskHandle();
    xSemaphoreGive(s_exec.lock);
    bool ok = profile_executor_run((uint8_t)PROFILE_EXEC_AT_PROFILE_ID, err_msg, err_cap);
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    s_exec.at_req_prof = NULL;
    s_exec.at_req_cfg = NULL;
    s_exec.at_req_task = NULL;
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_at_board_lock(void)
{
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    bool on = s_exec.at_board_lock;
    xSemaphoreGive(s_exec.lock);
    return on;
}

void profile_executor_at_board_lock_set(bool on)
{
    if (s_exec.lock == NULL) return;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    s_exec.at_board_lock = on;
    xSemaphoreGive(s_exec.lock);
}
