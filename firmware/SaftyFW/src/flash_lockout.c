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
#include "semphr.h"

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

// Serialises lockers (update_task and link_task can both be on core 0) so s_state[core]
// and s_irq_state[core] have a single owner at a time; held for the whole safe zone.
static SemaphoreHandle_t s_mutex;
static StaticSemaphore_t s_mutex_buf;
// Hardware spinlock (claimed unused, never an SDK/FreeRTOS fixed one) making the
// lockee's WAITING->READY and the locker's timeout WAITING->LOCKER_DONE atomic.
static spin_lock_t *s_hs_lock;

static void __not_in_flash_func(lockout_task)(void *arg)
{
    const uint victim = (uint)(uintptr_t)arg;
    const uint locker = victim ^ 1u;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        // Locker sets WAITING before notifying. The WAITING->READY transition is atomic
        // against the locker's timeout (WAITING->LOCKER_DONE) under s_hs_lock; IRQs stay
        // off from the lock until the locker releases us.
        uint32_t save = spin_lock_blocking(s_hs_lock);
        if (s_state[locker] != LK_LOCKER_WAITING) {
            spin_unlock(s_hs_lock, save);
            continue;
        }
        s_state[locker] = LK_LOCKEE_READY;
        spin_unlock_unsafe(s_hs_lock);
        __sev();
        while (s_state[locker] == LK_LOCKEE_READY) {
            __wfe();
        }
        // LOCKEE_DONE is written BEFORE restoring IRQs: once the locker sees DONE it may
        // release the mutex and a next locker may store WAITING; a lockee write after
        // that point (delayed by preemption/IRQ return) would clobber it.
        s_state[locker] = LK_LOCKEE_DONE;
        __sev();
        restore_interrupts(save);
    }
}

bool flash_lockout_init(void)
{
    s_mutex = xSemaphoreCreateMutexStatic(&s_mutex_buf);
    if (s_mutex == NULL) {
        return false;
    }
    if (s_hs_lock == NULL) {
        s_hs_lock = spin_lock_instance((uint)spin_lock_claim_unused(true));
    }
    for (uint c = 0; c < 2; c++) {
        s_task[c] = xTaskCreateStaticAffinitySet(lockout_task, c ? "flash_lk1" : "flash_lk0", configMINIMAL_STACK_SIZE,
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
    // Before the scheduler runs (boot-time config reads/writes) only this core's IRQs
    // are masked, as in the SDK's use_irq_only() path. After it runs, a failed init
    // is refused (enter_safe_zone) rather than masking one core while the other XIPs.
    return xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED;
}

static bool core_init_deinit(bool init)
{
    (void)init;
    return true; // FreeRTOS SMP path of the SDK: nothing per-core to set up.
}

static int enter_safe_zone(uint32_t timeout_ms)
{
    const uint core = get_core_num();
    if (!irq_only()) {
        if (!s_ready) {
            return PICO_ERROR_NOT_PERMITTED;
        }
        // The caller must be pinned: s_state[]/s_irq_state[] are indexed by this core and an
        // unpinned task migrating mid-handshake would hang the rendezvous.
        const UBaseType_t aff = vTaskCoreAffinityGet(NULL);
        configASSERT(aff != 0u && (aff & (aff - 1u)) == 0u);
        // One deadline covers the mutex wait AND the handshake.
        const absolute_time_t until = make_timeout_time_ms(timeout_ms);
        if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
            // Not a lockee-did-not-answer timeout: another flash op held the lockout.
            return PICO_ERROR_INSUFFICIENT_RESOURCES;
        }
        s_state[core] = LK_LOCKER_WAITING;
        __sev();
        xTaskNotifyGive(s_task[core ^ 1u]);
        while (s_state[core] != LK_LOCKEE_READY && !time_reached(until)) {
            __wfe();
        }
        // On the ok path the spinlock's saved IRQ state becomes s_irq_state[core] and the
        // lock is released with spin_unlock_unsafe, so IRQs stay masked continuously from
        // the READY check through the flash op (exit_safe_zone restores exactly once).
        // A plain spin_unlock + save_and_disable_interrupts would open an IRQ-on window
        // in which preemption leaves the lockee masked for unbounded time. The few-us gap
        // between READY and the lockee waking from __wfe is accepted; never busy-poll
        // with IRQs off.
        const uint32_t hs = spin_lock_blocking(s_hs_lock);
        const bool     ok = (s_state[core] == LK_LOCKEE_READY);
        if (!ok) {
            s_state[core] = LK_LOCKER_DONE;
            spin_unlock(s_hs_lock, hs);
            xSemaphoreGive(s_mutex);
            return PICO_ERROR_TIMEOUT;
        }
        s_irq_state[core] = hs;
        spin_unlock_unsafe(s_hs_lock);
        return PICO_OK;
    }
    s_irq_state[core] = save_and_disable_interrupts();
    return PICO_OK;
}

static int exit_safe_zone(uint32_t timeout_ms)
{
    const uint core = get_core_num();
    int        rc   = PICO_OK;
    if (irq_only()) {
        restore_interrupts_from_disabled(s_irq_state[core]);
        return PICO_OK;
    }
    // Flash op is complete: release the lockee BEFORE restoring this core's IRQs so
    // core 1 does not stay IRQs-off while this core is switched out.
    uint32_t irq = s_irq_state[core];
    s_state[core] = LK_LOCKER_DONE;
    __sev();
    restore_interrupts_from_disabled(irq);
    absolute_time_t until = make_timeout_time_ms(timeout_ms);
    while (s_state[core] != LK_LOCKEE_DONE && !time_reached(until)) {
        __wfe();
    }
    if (s_state[core] != LK_LOCKEE_DONE) {
        rc = PICO_ERROR_TIMEOUT;
    }
    xSemaphoreGive(s_mutex);
    return rc;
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
