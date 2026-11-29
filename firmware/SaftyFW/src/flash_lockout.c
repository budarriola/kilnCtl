// flash_lockout.c -- strong override of pico-sdk's weak get_flash_safety_helper().
//
// WHY: the SDK's FreeRTOS-SMP helper (pico_flash/flash.c, default_enter_safe_zone_
// timeout_ms) creates a "flash lockout" task (256 words + TCB, ~1.2 KB from the heap)
// on the other core for EVERY flash_safe_execute() call; the task vTaskDelete()s
// itself and its memory returns only when the idle task cleans up. update_task erases
// a slot one 4 KB sector per call in a tight loop, so ~9 back-to-back erases exhausted
// the 56 KB heap -> vApplicationMallocFailedHook -> watchdog reset mid-erase, and
// every ESP-driven Pico OTA failed ("Pico did not confirm RECEIVING"). Bench-diagnosed
// 2026-11-29: heap_4 free stuck at ~10.9 KB. Fix: one persistent, statically
// allocated lockout task per core, created once at boot, never deleted. The handshake
// is the SDK's own (LOCKER_WAITING -> LOCKEE_READY -> LOCKER_DONE -> LOCKEE_DONE).
#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"

#include "hardware/sync.h"
#include "pico/flash.h"
#include "pico/time.h"

#include "flash_lockout.h"

enum {
    LK_NONE = 0,
    LK_LOCKER_WAITING,
    LK_LOCKEE_READY,
    LK_LOCKER_DONE,
    LK_LOCKEE_DONE,
};

// s_state[c] = handshake for a lockout launched FROM core c (lockee is core c^1).
static volatile uint8_t s_state[2];
static uint32_t         s_irq_state[2];

// s_task[v] is pinned to core v and locks core v out on behalf of core v^1.
static TaskHandle_t s_task[2];
static StackType_t  s_stack[2][configMINIMAL_STACK_SIZE];
static StaticTask_t s_tcb[2];
static bool         s_ready;

static void __not_in_flash_func(lockout_task)(void *arg)
{
    const uint victim = (uint)(uintptr_t)arg;
    const uint locker = victim ^ 1u;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        // Locker sets WAITING before notifying. If it already timed out and set DONE,
        // skip: otherwise we would spin forever on READY with nobody to release us.
        if (s_state[locker] != LK_LOCKER_WAITING) {
            continue;
        }
        uint32_t save = save_and_disable_interrupts();
        if (s_state[locker] == LK_LOCKER_WAITING) {
            s_state[locker] = LK_LOCKEE_READY;
            __sev();
            while (s_state[locker] == LK_LOCKEE_READY) {
                __wfe();
            }
        }
        restore_interrupts(save);
        s_state[locker] = LK_LOCKEE_DONE;
        __sev();
    }
}

bool flash_lockout_init(void)
{
    for (uint c = 0; c < 2; c++) {
        s_task[c] = xTaskCreateStaticAffinitySet(lockout_task, "flash_lockout", configMINIMAL_STACK_SIZE,
                                                 (void *)(uintptr_t)c, configMAX_PRIORITIES - 1, s_stack[c],
                                                 &s_tcb[c], 1u << c);
        if (s_task[c] == NULL) {
            return false;
        }
    }
    s_ready = true;
    return true;
}

static bool irq_only(void)
{
    // Before the scheduler runs (boot-time config reads/writes) or if init failed,
    // only this core's IRQs are masked, as in the SDK's use_irq_only() path.
    return !s_ready || xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED;
}

static bool core_init_deinit(bool init)
{
    (void)init;
    return true; // FreeRTOS SMP path of the SDK: nothing per-core to set up.
}

static int enter_safe_zone(uint32_t timeout_ms)
{
    const uint core = get_core_num();
    int        rc   = PICO_OK;
    if (!irq_only()) {
        s_state[core] = LK_LOCKER_WAITING;
        __sev();
        xTaskNotifyGive(s_task[core ^ 1u]);
        absolute_time_t until = make_timeout_time_ms(timeout_ms);
        while (s_state[core] != LK_LOCKEE_READY && !time_reached(until)) {
            __wfe();
        }
        if (s_state[core] != LK_LOCKEE_READY) {
            s_state[core] = LK_LOCKER_DONE;
            rc            = PICO_ERROR_TIMEOUT;
        }
    }
    if (rc == PICO_OK) {
        s_irq_state[core] = save_and_disable_interrupts();
    }
    return rc;
}

static int exit_safe_zone(uint32_t timeout_ms)
{
    const uint core = get_core_num();
    restore_interrupts_from_disabled(s_irq_state[core]);
    if (!irq_only()) {
        s_state[core] = LK_LOCKER_DONE;
        __sev();
        absolute_time_t until = make_timeout_time_ms(timeout_ms);
        while (s_state[core] != LK_LOCKEE_DONE && !time_reached(until)) {
            __wfe();
        }
        if (s_state[core] != LK_LOCKEE_DONE) {
            return PICO_ERROR_TIMEOUT;
        }
    }
    return PICO_OK;
}

static flash_safety_helper_t s_helper = {
    .core_init_deinit           = core_init_deinit,
    .enter_safe_zone_timeout_ms = enter_safe_zone,
    .exit_safe_zone_timeout_ms  = exit_safe_zone,
};

flash_safety_helper_t *get_flash_safety_helper(void)
{
    return &s_helper;
}
