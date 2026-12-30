#ifndef KILNCTL_TEST_STUBS_BX_WORKER_STUB_H
#define KILNCTL_TEST_STUBS_BX_WORKER_STUB_H

// Shared busy-modeling stub for uart_bridge_ext_run_on_flash_worker() /
// uart_bridge_ext_is_on_flash_worker(). Originally lived only in
// test_adaptive_tune.c (R1/R2, opus review of commit 7c47683) after the OLD
// stub shape -- bare `fn(arg); return ESP_OK;` with no lock/queue modeling
// at all -- let a re-entrant call (a job already running through the stub
// calling back into it) silently run fn() again with no complaint. That is
// NOT what the real bx_run_on_internal_stack() does: it takes a non-
// recursive mutex and feeds a depth-1 queue that only the worker task
// itself drains, so a re-entrant call from within an already-dispatched job
// deadlocks the real board permanently (see uart_bridge_ext.c's own comment
// on that function, and adaptive_tune.c's adaptive_tune_clear_ki_baseline()/
// adaptive_tune_run_end() call-site comments, for the deadlock shapes this
// represents).
//
// S2 (2026-09-01 audit, second re-entrant path on the halt path): the bare
// `fn(arg); return ESP_OK;` shape this replaces was ALSO still sitting,
// undetected, in test_profile_executor_prestart.c -- which links the real
// adaptive_tune.c and exercises profile_executor_halt() (itself calling
// adaptive_tune_run_end()) at several call sites. A busy-modeling stub
// added to only one file does not protect the other, so this header makes
// it shared: both test files now include it and get identical re-entrancy
// modeling instead of each hand-rolling (or forgetting to hand-roll) their
// own.
//
// S3 (self-consistency): a caller-supplied fn() used to have to set
// s_stub_on_flash_worker = true BY HAND before calling back into
// adaptive_tune.c from inside a dispatched job, decoupled from s_stub_bx_
// busy -- easy to forget when writing a NEW re-entrant-path test, and a
// forgotten flag silently fails to catch the bug it was meant to catch.
// This stub now sets s_stub_on_flash_worker = true itself for the duration
// of fn(arg) (restoring whatever it was before on the way out, so nested/
// sequential dispatches from a non-worker context still see `false`
// afterward), so "we are now running on the flash worker's own task" is
// modeled automatically by the one thing that is actually true whenever
// fn() is executing: it always runs via this dispatch path, or inline (see
// s_stub_on_flash_worker's own use below) via the is_on_flash_worker()
// check the code under test performs.
//
// Include AFTER "test_common.h" (TEST_CHECK()/g_test_failures) and
// "esp_err.h" (esp_err_t/ESP_OK/ESP_FAIL) are already visible -- this
// header does not include either itself, to avoid dragging a header-guard
// ordering dependency into files that already curate their own include
// list carefully (see test_adaptive_tune.c's and test_profile_executor_
// prestart.c's own #include blocks).
//
// The two globals are `static` (this header is included into exactly one
// translation unit per test executable -- each test file here builds its
// own separate .exe, see build_host_tests.ps1 -- so there is no multiple-
// definition hazard even though several executables include it). The two
// functions themselves are NOT `static`: uart_bridge.h declares both with
// external linkage (uart_bridge_ext_run_on_flash_worker()/_is_on_flash_
// worker()), and a `static` definition here would conflict with that
// earlier non-static declaration once these drivers' own headers are
// #included later in the same translation unit.

// 2026-10-16 (PSRAM-stack write hop, flash_hop.h): when the including test also links fake_kv
// (fake_kv.h seen first), a dispatched job runs with hal_kv_write_safe_here() forced TRUE, like
// the real worker whose stack is internal, and the previous value is restored afterwards. A test
// then models a PSRAM-stack caller with fake_kv_set_write_safe_here(false) and a persisted write
// proves it went through this dispatch. Without fake_kv.h the macros are no-ops.
#ifdef KILNCTL_FAKE_KV_H
#define BX_STUB_ENTER_WORKER_CTX() bool bx_stub_prev_safe_ = hal_kv_write_safe_here(); fake_kv_set_write_safe_here(true)
#define BX_STUB_LEAVE_WORKER_CTX() fake_kv_set_write_safe_here(bx_stub_prev_safe_)
#else
#define BX_STUB_ENTER_WORKER_CTX() ((void)0)
#define BX_STUB_LEAVE_WORKER_CTX() ((void)0)
#endif

static bool s_stub_bx_busy = false;
static bool s_stub_on_flash_worker = false;

// LOW-1 fix (docs/audits/review_crash_gate_followups_62e95bbd_2026-09-15.md):
// counts real dispatches through this stub, so a test can assert that a
// write it expects to be flash-worker-routed actually went through here
// rather than as a direct call from the caller's own task -- a docstring
// claiming "still routes through the flash worker" with nothing checking
// it would pass just as well for a hypothetical direct write. Not reset
// automatically; a test that cares about a delta should snapshot this
// before and after the call under test.
static unsigned s_stub_dispatch_count = 0;
// When true, uart_bridge_ext_run_on_flash_worker() refuses without running fn (worker unusable).
static bool s_stub_dispatch_fail = false;

esp_err_t uart_bridge_ext_run_on_flash_worker(void (*fn)(void *arg), void *arg)
{
    if (s_stub_dispatch_fail) {
        return ESP_ERR_INVALID_STATE;
    }
    s_stub_dispatch_count++;
    if (s_stub_bx_busy) {
        // Models the real deadlock: a caller re-entering the worker while a
        // job is already in flight. On hardware this blocks forever; here
        // it must fail loudly instead, or this stub is exactly as blind as
        // the one it replaces.
        TEST_CHECK(false,
                   "uart_bridge_ext_run_on_flash_worker() called re-entrantly -- "
                   "this deadlocks the real flash worker permanently (see R1, commit 7c47683)");
        return ESP_FAIL;
    }
    s_stub_bx_busy = true;
    bool prev_on_worker = s_stub_on_flash_worker;
    s_stub_on_flash_worker = true; // S3: self-consistent -- fn() really is now "on the worker"
    BX_STUB_ENTER_WORKER_CTX();
    fn(arg);
    BX_STUB_LEAVE_WORKER_CTX();
    s_stub_on_flash_worker = prev_on_worker;
    s_stub_bx_busy = false;
    return ESP_OK;
}

// Bounded-wait sibling stub for uart_bridge_ext_run_on_flash_worker_timeout()
// (MEDIUM 1, docs/audits/review_crash_gate_low_fixes_c534a0df_2026-09-15.md
// -- crash_report_acknowledge_timeout()'s dispatch). `timeout_ms` is ignored
// here (host tests have no clock-driven busy window to model): a busy
// worker (s_stub_bx_busy) is reported as a timeout immediately rather than
// asserting like the unbounded stub above does, since a bounded caller
// hitting a busy worker is the exact non-deadlock case this function
// exists to handle, not a bug to catch. Counted in the SAME s_stub_
// dispatch_count as the unbounded stub -- a test asserting "dispatched
// through the flash worker" should not have to know which of the two
// entry points was used.
esp_err_t uart_bridge_ext_run_on_flash_worker_timeout(void (*fn)(void *arg), void *arg, uint32_t timeout_ms)
{
    (void)timeout_ms;
    if (s_stub_bx_busy) {
        return ESP_ERR_TIMEOUT;
    }
    s_stub_dispatch_count++;
    s_stub_bx_busy = true;
    bool prev_on_worker = s_stub_on_flash_worker;
    s_stub_on_flash_worker = true;
    BX_STUB_ENTER_WORKER_CTX();
    fn(arg);
    BX_STUB_LEAVE_WORKER_CTX();
    s_stub_on_flash_worker = prev_on_worker;
    s_stub_bx_busy = false;
    return ESP_OK;
}

// Non-blocking post stub for uart_bridge_ext_post_on_flash_worker()
// (2026-09-16, HIGH 1 of the adversarial review of 60d6552f). The real call
// never runs fn() on the caller's task and never waits: it parks fn in a
// single coalescing slot that bx_flash_worker drains on a later loop
// iteration. Modeled the same way here -- the slot is remembered, and a test
// that wants the job to actually run calls bx_stub_run_posted_job(). Running
// fn() inline from this stub would be wrong in exactly the way the fix is
// about: it would hand the job's cost back to the poster.
//
// Counted in s_stub_dispatch_count only when the job actually RUNS, for the
// same reason: a post that was merely accepted has performed no flash work.
static void (*s_stub_posted_fn)(void *arg) = NULL;

esp_err_t uart_bridge_ext_post_on_flash_worker(void (*fn)(void *arg))
{
    if (!fn) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_stub_posted_fn) {
        return ESP_ERR_INVALID_STATE; // one outstanding post at a time
    }
    s_stub_posted_fn = fn;
    return ESP_OK;
}

// FY-01: the firing trace's separate slot, same shape.
static void (*s_stub_trace_fn)(void *arg) = NULL;

esp_err_t uart_bridge_ext_post_trace_on_flash_worker(void (*fn)(void *arg))
{
    if (!fn) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_stub_trace_fn) {
        return ESP_ERR_INVALID_STATE;
    }
    s_stub_trace_fn = fn;
    return ESP_OK;
}

// FWSLOT-H1: the zones witness flush's separate slot, same shape.
static void (*s_stub_witness_fn)(void *arg) = NULL;

esp_err_t uart_bridge_ext_post_witness_on_flash_worker(void (*fn)(void *arg))
{
    if (!fn) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_stub_witness_fn) {
        return ESP_ERR_INVALID_STATE;
    }
    s_stub_witness_fn = fn;
    return ESP_OK;
}

// Drains the posted slot the way bx_worker_task's own loop does. Returns
// true if there was something to run.
static bool bx_stub_run_posted_job(void)
{
    // Drains all three slots, in the real worker's order (safety recapture, trace, witness).
    void (*fns[3])(void *arg) = { s_stub_posted_fn, s_stub_trace_fn, s_stub_witness_fn };
    s_stub_posted_fn = NULL;
    s_stub_trace_fn = NULL;
    s_stub_witness_fn = NULL;
    bool ran = false;
    for (int i = 0; i < 3; i++) {
        if (!fns[i]) {
            continue;
        }
        s_stub_dispatch_count++;
        bool prev_on_worker = s_stub_on_flash_worker;
        s_stub_on_flash_worker = true;
        fns[i](NULL);
        s_stub_on_flash_worker = prev_on_worker;
        ran = true;
    }
    return ran;
}

// Stands in for "is the calling task bx_flash_worker" -- see uart_bridge_
// ext.c's real uart_bridge_ext_is_on_flash_worker(), which this host build
// does not link (it reads a FreeRTOS task handle). Driven automatically by
// the dispatch stub above while fn() is running (S3); a test that wants to
// simulate "already on the worker" from OUTSIDE a dispatched job (e.g. to
// call a function under test directly, without going through the stub
// above first) may still set s_stub_on_flash_worker = true by hand around
// that call.
bool uart_bridge_ext_is_on_flash_worker(void)
{
    return s_stub_on_flash_worker;
}

// Stands in for "the flash-safe worker task has been created" -- see
// uart_bridge_ext.c's real uart_bridge_ext_flash_worker_started(), added
// alongside cfg_fs_mount.c's wait_for_flash_worker() (the fix for the
// worker-not-started-yet race that made every cold-boot deferred cfg auto-
// format fail in ~16 ms). Always true here: every test file that includes
// this stub dispatches through uart_bridge_ext_run_on_flash_worker()
// directly and never exercises the boot-ordering race itself, so there is
// never a reason for a wait loop built on this stub to actually wait.
bool uart_bridge_ext_flash_worker_started(void)
{
    return true;
}

#endif // KILNCTL_TEST_STUBS_BX_WORKER_STUB_H
