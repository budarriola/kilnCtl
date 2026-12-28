// Host-test stub -- see stubs/esp_err.h for why these exist.
#ifndef TEST_STUB_TASK_H
#define TEST_STUB_TASK_H

#include <stddef.h>

#include "freertos/FreeRTOS.h"

typedef struct task_s *TaskHandle_t;

/* 2026-08-22: added for boot_button.c's host tests -- see xTaskCreate()
 * below, added the same day for the same reason. Value is arbitrary (never
 * reached: boot_button_start() is never called by the tests). */
#define tskIDLE_PRIORITY 0u

/* 2026-08-21: added for wifi_prov.c's host tests. xTaskCreatePinnedToCore()
 * deliberately never invokes pxTaskCode -- the tests call wifi_prov.c's
 * do_*() bodies directly rather than through owner_task()/dns_hijack_task(),
 * so nothing here needs those tasks to actually run. */
typedef void (*TaskFunction_t)(void *);
#define tskNO_AFFINITY ((BaseType_t)-1)

static inline BaseType_t xTaskCreatePinnedToCore(TaskFunction_t task, const char *name, unsigned long stack_depth,
                                                  void *arg, UBaseType_t priority, TaskHandle_t *out_handle,
                                                  BaseType_t core_id)
{
    (void)task;
    (void)name;
    (void)stack_depth;
    (void)arg;
    (void)priority;
    (void)core_id;
    if (out_handle) {
        *out_handle = NULL;
    }
    return pdPASS;
}

static inline void vTaskDelete(TaskHandle_t task) { (void)task; }

/* 2026-08-21: added for uart_log_bridge.c's host test. uart_log_vprintf()
 * calls this to detect (and drop) a log line produced by its own sender
 * task, by comparing against uart_log_bridge_t.sender_task -- which is
 * zero-initialized (NULL) until uart_log_bridge_start() runs, exactly the
 * state the host tests exercise (they call uart_log_vprintf() directly,
 * never uart_log_bridge_start()). Returning NULL here too would make every
 * call look like it came from the (nonexistent) sender task and get
 * silently self-filtered -- a stub artifact, not real firmware behavior
 * (on target, "no task" is never a real return value here). A fixed
 * non-NULL sentinel keeps "current task == sender_task" false, matching
 * every real caller before the sender task exists. */
/* 2026-10-11 (REVIEW_DEVBREAK4 MED-1): the current-task handle is settable so a test can prove a DIFFERENT task is
 * refused by task-identity predicates (relay_authority reset fence). Default 1 keeps every existing test unchanged. */
__declspec(selectany) TaskHandle_t g_test_stub_current_task = (TaskHandle_t)1;
static inline void stub_set_current_task(TaskHandle_t t) { g_test_stub_current_task = t; }
static inline TaskHandle_t xTaskGetCurrentTaskHandle(void) { return g_test_stub_current_task; }

/* 2026-08-22: added for profile_executor.c's/autotune_engine.c's host tests,
 * which #include those .c files directly (same convention as the functions
 * above). Neither is ever actually reached by those tests -- every call site
 * sits behind the pre-start guard under test -- these exist purely so the
 * translation unit compiles and links. */
/* Host tests may advance time by setting g_test_stub_tick (default 0). */
__declspec(selectany) TickType_t g_test_stub_tick = 0;
static inline TickType_t xTaskGetTickCount(void) { return g_test_stub_tick; }
/* host: counts the yields (BACKUP-GAPS: the restore must give the CPU back once for each profile it validates) */
static unsigned g_stub_vtaskdelay_calls;
static inline void vTaskDelay(TickType_t ticks) { (void)ticks; g_stub_vtaskdelay_calls++; }

/* 2026-08-22: added for boot_button.c's host tests (test_boot_button.c),
 * same reasoning as xTaskCreatePinnedToCore() above -- boot_button_start()
 * is never called by the tests (only its pure boot_button_step()/
 * state_refuses_bypass() logic is), but the translation unit still needs
 * this symbol to link.
 *
 * 2026-09-25: g_test_stub_xtaskcreate_result below lets
 * http_async_job.c's host tests (test_http_async_job.c) exercise the
 * "task creation itself fails" refusal path -- default pdPASS (1) preserves
 * every existing host test's behavior (none of them depend on this call
 * failing). selectany, same reasoning as freertos/semphr.h's
 * g_test_stub_semaphore_take_default: this header is included by more than
 * one .c file in the same test executable. */
__declspec(selectany) BaseType_t g_test_stub_xtaskcreate_result = 1; /* pdPASS */

/* OR-03: counts xTaskCreate() calls so a test can assert a path creates no task. */
__declspec(selectany) int g_test_stub_xtaskcreate_calls = 0;

static inline BaseType_t xTaskCreate(TaskFunction_t task, const char *name, uint32_t stack_depth,
                                      void *arg, UBaseType_t priority, TaskHandle_t *out_handle)
{
    g_test_stub_xtaskcreate_calls++;
    (void)task;
    (void)name;
    (void)stack_depth;
    (void)arg;
    (void)priority;
    if (out_handle) {
        *out_handle = NULL;
    }
    return g_test_stub_xtaskcreate_result;
}

/* OR-08: static task create + notifications for the persistent Pico rollback worker. Never runs the task. */
typedef struct { long opaque[16]; } StaticTask_t;
typedef uint8_t StackType_t;
__declspec(selectany) int g_test_stub_static_task_creates = 0;
__declspec(selectany) int g_test_stub_static_task_fail = 0; /* nonzero: create returns NULL */
__declspec(selectany) int g_test_stub_notify_gives = 0;
__declspec(selectany) TaskHandle_t g_test_stub_notify_last = 0; /* OW-02: handle the last xTaskNotifyGive targeted */
static inline TaskHandle_t xTaskCreateStaticPinnedToCore(TaskFunction_t task, const char *name, unsigned long stack,
                                                          void *arg, UBaseType_t prio, StackType_t *stack_buf,
                                                          StaticTask_t *tcb, BaseType_t core)
{
    (void)task; (void)name; (void)stack; (void)arg; (void)prio; (void)stack_buf; (void)tcb; (void)core;
    if (g_test_stub_static_task_fail) {
        return NULL;
    }
    g_test_stub_static_task_creates++;
    return (TaskHandle_t)2;
}
static inline BaseType_t xTaskNotifyGive(TaskHandle_t t) { g_test_stub_notify_last = t; g_test_stub_notify_gives++; return 1; }
static inline uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks) { (void)clear; (void)ticks; return 0; }

/* 2026-08-24: added for stack_margin.c's host build (linked into
 * test_rules_task_prestart.c's executable, which #includes rules_task.c
 * directly and so needs stack_margin_register()/etc. to resolve). Every
 * xTaskCreate*() stub above always leaves *out_handle == NULL, so
 * stack_margin_read() never dereferences a non-NULL handle in a host build
 * and this is never actually called -- it exists purely so the translation
 * unit links, same reasoning as xTaskGetTickCount()/vTaskDelay() above. */
static inline UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task)
{
    (void)task;
    return 0;
}

/* ET-02: name lookup of an IDF-owned task ("esp_timer"); host builds have none. */
static inline TaskHandle_t xTaskGetHandle(const char *name)
{
    (void)name;
    return NULL;
}

#endif // TEST_STUB_TASK_H
