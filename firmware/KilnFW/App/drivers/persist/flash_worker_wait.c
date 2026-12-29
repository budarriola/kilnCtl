// See flash_worker_wait.h for the full rationale.
#include "flash_worker_wait.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "flash_worker.h"

/* uart_bridge_ext_* flash worker calls: declared once in flash_worker.h. */

bool flash_worker_wait_until_started(bool (*started_fn)(void), uint32_t poll_ms, uint32_t ceiling_ms)
{
    if (!started_fn) {
        return false;
    }
    uint32_t waited_ms = 0;
    while (!started_fn()) {
        if (waited_ms >= ceiling_ms) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(poll_ms));
        waited_ms += poll_ms;
    }
    return true;
}

bool flash_worker_wait_default(void)
{
    return flash_worker_wait_until_started(uart_bridge_ext_flash_worker_started,
                                            FLASH_WORKER_WAIT_POLL_MS_DEFAULT, FLASH_WORKER_WAIT_CEILING_MS_DEFAULT);
}
