/* profile_executor_halt()/pause()/resume()/get_status() and the small
 * read-only accessors (zone_is_active(), get_firing_history(),
 * get_history_count()/get_history()) -- split out of profile_executor.c
 * (2026-09-01, "files over 1500 lines should be broken up where it makes
 * sense"). See profile_executor_internal.h's own doc comment for the full
 * multi-way split this is one piece of. */

#include "profile_executor_internal.h"
#include "profile_history_search.h"
#include "profile_trims.h" /* profile_peak_segment_index() */
#include "ramp_assist_cfg.h" /* ramp_assist_cfg_enabled(): WP11 look window of a step peak */

#include <math.h>
#include <stdlib.h> /* free() -- firing-history blob is heap-allocated, see get_firing_history() */

#include "esp_attr.h" /* EXT_RAM_BSS_ATTR */
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "adaptive_tune.h"
#include "firing_trace.h" /* FD-02 */
#include "flash_hop.h"
#include "tc_suspect_store.h" /* decision 70 */
#include "heat_enable.h"
#include "readiness_gate.h" /* READINESS_GATE_MSG_CAP */
#include "relay_authority.h"
#include "relay_cycles.h"
#include "run_state.h"
#include "zones_config_accessors.h"
#include "tc_reading_hold.h"
#include "thermo_channel_read.h" /* LCDIDLE: kiln_log_feed() */
#include "thermo_combine.h"

/* TCNOISE: the zone latch bits live in the noise field (PE_TC_NOISE_MASK, three bits): a fourth zone would need a wider field. */
_Static_assert(MAX31856_CHANNEL_COUNT <= 3, "the noise field holds three zones");
_Static_assert(((PE_TC_NOISE_MASK / PE_TC_NOISE_BIT0) & (PE_TC_NOISE_MASK / PE_TC_NOISE_BIT0 + 1u)) == 0u, "the noise bits are one contiguous field");

/* Hand-declared rather than #include "uart_bridge.h" -- same reasoning as
 * relay_cycles.c's/safety_cfg_store.c's identical block: that header pulls
 * in ILI9488.h/screen_idle.h/kiln_io.h for hardware-bridge task
 * declarations this file needs none of, and which are not part of this
 * module's host-test stub surface (test_profile_executor_prestart.c
 * #includes bx_worker_stub.h for these instead). Used by profile_executor_
 * fault_halt() below -- see its own comment for why. */
esp_err_t uart_bridge_ext_run_on_flash_worker(void (*fn)(void *arg), void *arg);
bool uart_bridge_ext_is_on_flash_worker(void);

/* Asks a running all-zones engine to end (outside s_exec.lock). Its own frame, so exec_halt_impl's stays small (executor stack budget). An operator Stop
 * of a live run is labelled as one; everything else is a fault abort (the engine then refuses the result). */
#ifdef _MSC_VER
#define PE_NOINLINE /* cl.exe host tests: no GCC attribute syntax */
#else
#define PE_NOINLINE __attribute__((noinline))
#endif
static PE_NOINLINE void exec_halt_ask_engine(bool op_halt)
{
    if (!autotune_engine_allzones_active()) return;
    if (op_halt) autotune_engine_abort_operator("stopped by the operator");
    else autotune_engine_abort("executor fault halted the run");
}

/* keep_at_lock: E3h hand-over keeps the autotune board lock set (halt proper clears it). */
bool exec_halt_impl(bool keep_at_lock)
{
    /* See profile_executor_run()'s guard comment above -- s_exec.lock is
     * NULL until profile_executor_start() runs. */
    if (s_exec.lock == NULL) {
        ESP_LOGW(PE_TAG, "profile_executor_halt() called before profile_executor_start() -- refused");
        return false;
    }
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    if (keep_at_lock) {
        /* E3h hand-over: decided under THIS lock hold (no gap for a trip to land in). Never clears a fault or latch:
         * refused, nothing changed, unless an autotune run is active, no run-level fault source is asserted and the
         * state is RUNNING or DONE (IDLE, the hand-over gap, is a no-op success). */
        bool active = s_exec.at_run && s_exec.at_board_lock;
        if (active) s_exec.at_hb_tick = xTaskGetTickCount(); /* E3o (M1): the heartbeat starts at the stop (kept if the stop is then refused: harmless) */
        bool state_ok = s_exec.state == PROFILE_EXEC_IDLE || s_exec.state == PROFILE_EXEC_RUNNING ||
                        s_exec.state == PROFILE_EXEC_DONE;
        if (!active || !state_ok || s_exec.global_fault_source != 0) {
            xSemaphoreGive(s_exec.lock);
            return false;
        }
    }
    /* E3o (H1): an operator Stop ends an all-zones run for good: the board lock must not clear while the engine still heats (the relay phase
     * runs with the executor IDLE), so the engine is asked to end its run through its single exit funnel (relays off, claims released). The
     * request is a flag the engine task consumes within a tick; s_exec.lock -> s_at.lock is the existing order. */
    /* 0 = no engine to ask, 1 = a fault abort, 2 = an operator Stop. MED-1: only a Stop of a live run is an operator Stop; a fault halt (fault_halt, the
     * snapshot watchdog) or a Stop that only dismisses FAULTED/DONE reaches here with a fault source asserted or in FAULTED, and ends the all-zones run as a
     * fault (REFUSED). One variable, so the frame (executor stack budget) does not grow. */
    /* LOW-1: no at_run term: a Stop in the claim window (the engine active, the executor's run not yet started) is kept; exec_halt_ask_engine checks the engine. */
    const uint8_t abort_az = !keep_at_lock
                                 ? (((s_exec.state == PROFILE_EXEC_RUNNING || s_exec.state == PROFILE_EXEC_PAUSED || s_exec.state == PROFILE_EXEC_IDLE) && s_exec.global_fault_source == 0) ? 2u : 1u)
                                 : 0u;
    /* LOW-2: the engine is asked BEFORE the board lock clears (s_exec.lock -> s_at.lock is the allowed order): a cleared lock with no request is read as a
     * fault, so a tick that ran between the two would turn a real operator Stop into a REFUSED result. */
    /* L3: with no autotune executor run (at_run false) the engine is asked only while the executor is IDLE (a Stop in the claim window); dismissing an old DONE/FAULTED run
     * while an all-zones start sits between az_claim and the executor start must not abort that new run. */
    if (abort_az && (s_exec.at_run || s_exec.state == PROFILE_EXEC_IDLE)) exec_halt_ask_engine(abort_az == 2u);
    /* HIGH-1: in the relay phase (executor IDLE, the engine active and asked to end) the board lock and the relay mask stay set: only the engine's exit
     * funnel (az_finish) or the 120 s heartbeat backstop clears them, so a wedged engine cannot hide behind a cleared lock with its relays still closed.
     * The autotune-owned relays go OFF at once below (outside the lock). */
    const bool relay_phase = abort_az != 0u && s_exec.at_run && s_exec.at_board_lock && s_exec.state == PROFILE_EXEC_IDLE && autotune_engine_allzones_active();
    s_exec.at_stop_off = relay_phase; /* M1: the Stop's failed OFF on the engine's relays is retried every tick while the lock stays */
    if (s_exec.at_run && !relay_phase) {
        s_exec.at_board_lock = keep_at_lock; /* E3g: a Stop frees the board, also in the hand-over gap (IDLE) */
    }
    if (!keep_at_lock && !relay_phase) s_exec.at_relay_mask = 0u; /* E3o (M4) */
    if (s_exec.state == PROFILE_EXEC_IDLE) {
        xSemaphoreGive(s_exec.lock);
        if (relay_phase) exec_at_relay_off_now();
        return true;
    }
    force_all_relays_off();
    /* Spare-relay WP-3: every aux OFF, before the claims below are released
     * (exec_enter_terminal_state() would also do it; this keeps the order
     * the same as the zone relays and does not rely on it). */
    force_aux_relays_off();
    /* An operator halt is an abnormal stop for the segment machinery too --
     * force off regardless of leave_on_at_end, same as a guard trip. An
     * operator stopping a firing on purpose is not the "reached its own
     * planned end" case that flag exists for. */
    io_segs_force_all_off(false);
    /* Hand every relay this run ever claimed back to unowned -- a halted run
     * owns nothing, and the next run (or a manual command) starts clean. */
    relay_authority_release_mask(s_exec.claimed_relay_mask);
    /* ...and give back the shared heat claim too (relay_authority.h) -- a
     * halt from RUNNING or PAUSED must free the whole-board sweep to start,
     * not just this run's relays. Not routed through release_profile_relay_
     * claim() (unlike every OTHER terminal transition) because that
     * function's single relay_authority_release_mask() call is this one's
     * near-duplicate, not something halt() can share without also pulling
     * in its own separate lock-held/state-transition assumptions -- calling
     * both here inline keeps halt() self-contained the way it already is.
     * Safe unconditionally, same no-op-if-never-held reasoning as
     * release_profile_relay_claim()'s call. */
    relay_authority_heat_zone_claim_end(RELAY_HEAT_ZONE_CLAIM_PROFILE);
    /* ...and the per-zone claim (relay_authority.h) too, for the same
     * "halt() is self-contained" reason the two calls above are inline
     * rather than routed through release_profile_relay_claim() -- see that
     * function's own matching call for why s_exec.profile.zone_mask is the
     * right mask and why this is safe unconditionally. */
    relay_authority_zone_claim_end(RELAY_HEAT_ZONE_CLAIM_PROFILE, s_exec.profile.zone_mask);
    /* ...and K4, inline for the same reason the two calls above are inline
     * rather than routed through release_profile_relay_claim(). After
     * force_all_relays_off() above, never before it. */
    heat_enable_release(HEAT_ENABLE_CLAIMANT_PROFILE);
    /* Captured BEFORE the fault fields are cleared below: if this halt is the
     * operator acknowledging a trip, the reason for that trip is the most
     * useful thing the breadcrumb can carry, and clearing it first would
     * throw it away. */
    run_snapshot_buf_t halt_snap;
    capture_run_snapshot(&halt_snap);
    profile_exec_state_t state_at_halt = s_exec.state;
    /* PID_EXPANSION_PLAN.md Phase 7a: the OTHER ending the tick loop's DONE/
     * FAULTED branch doesn't see -- an operator Stop straight out of RUNNING
     * or PAUSED. firing_stats_maybe_finalize()'s own fs_persisted/IDLE guard
     * makes this a no-op when state_at_halt is DONE/FAULTED (already
     * persisted by the tick loop above) or when this run never produced a
     * single tick worth persisting. Must happen before s_exec.state is reset
     * to IDLE just below -- firing_stats_build_record() reads s_exec.profile/
     * zones/total_elapsed_s, all still this run's values here. */
    bool fs_need_persist = false;
    profile_firing_run_record_t fs_rec;
    fs_need_persist = firing_stats_maybe_finalize(&fs_rec);
    if (!keep_at_lock) {
        clear_this_runs_faults();
    } /* hand-over: per-zone latches (per_zone_blocked, guard latch, faulted) survive for the engine's claim */
    /* Routed through the same helper every other terminal transition uses
     * (profile_executor_relay_io.c) rather than assigning s_exec.state
     * directly -- 2026-09-24 halt-clear follow-up. Before this, a halt
     * straight out of RUNNING/PAUSED (mid-dwell, or mid-ramp-lock) left
     * dwelling/ramp_lock_held stale and every zone's `active` still true,
     * which rule 4/5's "Correction, audit 2026-09-24" comment (profile_
     * executor_internal.h) documents as unreachable-by-the-assert-today but
     * real, stale data -- this call is what makes it not exist in the first
     * place. The zone `active` clear happens on IDLE only (FAULTED/DONE keep
     * it), which is why this must stay AFTER force_all_relays_off(),
     * firing_stats_maybe_finalize() and clear_this_runs_faults() above --
     * each iterates active zones. Still under s_exec.lock here, the same
     * precondition the helper documents. */
    exec_enter_terminal_state(PROFILE_EXEC_IDLE);
    s_exec.fault_reason[0] = '\0';
    s_exec.fault_zone = -1;
    s_exec.pause_reason[0] = '\0';
    s_exec.fault_guard = THERMAL_GUARD_TRIP_NONE;
    if (fs_need_persist) {
        s_exec.run_end_busy = true; /* profile_executor_run() refuses until the run-end work below is done */
    }
    xSemaphoreGive(s_exec.lock);

    if (fs_need_persist) {
        firing_trace_end(); /* FD-02: final synchronous flush of this firing's trace */
        firing_stats_persist(&fs_rec);
        /* PID_EXPANSION_PLAN.md Phase 7d: `clean` is always false here --
         * every run finalized on THIS path (see the comment above) is
         * either an operator stop straight out of RUNNING/PAUSED (stopped
         * early, by definition) or a dismiss of an already-persisted
         * DONE/FAULTED run (fs_need_persist is false for that case, so this
         * line is not reached at all -- see firing_stats_maybe_finalize()'s
         * fs_persisted guard). Never "true" from this call site. */
        adaptive_tune_run_end(&fs_rec, false);
        xSemaphoreTake(s_exec.lock, portMAX_DELAY);
        s_exec.run_end_busy = false;
        xSemaphoreGive(s_exec.lock);
    }

    /* An operator halt is a CLEAN end -- that is the whole point of recording
     * it. Without this write the record would still say RUNNING, and the next
     * boot would report a firing the operator deliberately stopped as one the
     * power cut short. A halt that acknowledges a latched trip keeps the
     * FAULTED phase instead, and dismissing a finished run keeps DONE: "a
     * guard stopped it" and "it ran to completion" are truer summaries of
     * those firings than "the operator stopped it", and halt() is also how
     * both of those states are dismissed from the dashboard. Only a halt out
     * of RUNNING/PAUSED is genuinely an operator stop. Either way the record
     * ends up marked ended, which is the property that matters. */
    run_state_phase_t end_phase = RUN_STATE_PHASE_HALTED;
    if (state_at_halt == PROFILE_EXEC_FAULTED) {
        end_phase = RUN_STATE_PHASE_FAULTED;
    } else if (state_at_halt == PROFILE_EXEC_DONE) {
        end_phase = RUN_STATE_PHASE_DONE;
        halt_snap.snap.finish_short = false; /* FSNOTICE-REBOOT: the operator dismissed the finished run and its notice: a later reboot does not bring the line back */
    }
    exec_run_state_note(end_phase, &halt_snap.snap);

    /* Natural end point for the contact-cycle counter: force a write now
     * rather than waiting out the 10-minute interval, so a firing's relay
     * wear survives a power-down right after it stops. Outside the lock --
     * relay_cycles.c takes its own. */
    esp_err_t flush_err = relay_cycles_flush();
    if (flush_err != ESP_OK) {
        /* No tick will retry this -- the executor is already halted -- so the
         * contact-cycle counts stay dirty in RAM only until the next periodic
         * relay_cycles_maybe_persist() from some other run, or a reboot loses
         * them. Log loudly rather than silently swallow it. */
        ESP_LOGW(PE_TAG, "relay_cycles_flush() failed at halt: %s -- cycle counts stay dirty in RAM",
                 esp_err_to_name(flush_err));
    }
    ESP_LOGI(PE_TAG, "profile executor halted");
    return true;
}

void profile_executor_halt(void)
{
    (void)exec_halt_impl(false);
}

/* Job wrapper so profile_executor_halt() can be dispatched through
 * uart_bridge_ext_run_on_flash_worker() (see profile_executor_fault_halt()
 * below) -- that entry point's signature is `void (*)(void *arg)`, and
 * halt() takes nothing. */
static void fault_halt_run_halt_job(void *arg)
{
    (void)arg;
    profile_executor_halt();
}

/* See profile_executor.h's doc comment. Forces PROFILE_EXEC_FAULTED (with
 * `reason`, unless a fault already latched the reason it wants kept) BEFORE
 * delegating to the exact same shutdown profile_executor_halt() performs --
 * that function's own state_at_halt capture is what turns FAULTED-going-in
 * into RUN_STATE_PHASE_FAULTED coming out (see its own comment on
 * `end_phase`), so this wrapper needs no separate relay/persist/run_state
 * logic of its own; it earns its idempotency the same way halt() already
 * has it, from halt()'s own "no-op from PROFILE_EXEC_IDLE" early return.
 *
 * PSRAM-stack hazard: profile_executor_halt() ends by calling run_state_
 * note()/firing_stats_persist()/relay_cycles_flush(), all real NVS/flash
 * writes. Each of those has its own caller_stack_is_external() guard (run_
 * state.c/profile_executor_firing_stats.c/relay_cycles.c) so a call from a
 * PSRAM-backed stack REFUSES loudly rather than aborting the whole board --
 * but a refusal here would mean this divergence's FAULTED ending silently
 * never reaches NVS, which defeats the entire point of this function
 * (docs/audits -- the "Previous firing ended" card reads the PERSISTED
 * run_state, not live executor state). safety_ceiling_sync.c's disable_
 * halt_run hook, the caller this function exists for, fires from
 * safety_poll_task (safety_link.c's xTaskCreatePinnedToCoreWithCaps(...,
 * MALLOC_CAP_SPIRAM, ...) -- an 8192 B PSRAM stack), so this cannot just
 * call halt() inline. Routed through the same flash-safe worker every
 * other PSRAM-stack caller of NVS-touching code in this codebase already
 * uses (relay_cycles_reset(), safety_cfg_store_flush_if_dirty()) --
 * checking uart_bridge_ext_is_on_flash_worker() first, exactly like relay_
 * cycles_reset()'s identical guard -- needed because this same hook can
 * also fire from kiln_cfg_swap.c's synchronous safety_ceiling_sync_
 * reconcile_on_link_up() while a config-package swap is applying. That
 * caller runs on the dedicated kiln_cfg_swap_worker task (kiln_cfg_swap.c:511,
 * its OWN internal-SRAM-stack task, distinct from bx_flash_worker), so it is
 * NOT "already on the worker" and this guard does not fire for it -- it
 * dispatches through uart_bridge_ext_run_on_flash_worker() same as any other
 * caller, one internal-stack task blocking on another, which is an ordinary
 * cross-task call and not the hazard this guard exists for. The guard
 * matters only for a caller that is a job ALREADY running ON bx_flash_worker
 * itself (dispatched there by someone else) and calls back in -- dispatching
 * a second time from inside that job would be flash_worker.h's documented
 * RE-ENTRANCY HAZARD and deadlock the board; no such caller of this hook is
 * known today, but the guard costs nothing and matches every other PSRAM-
 * safe caller's idiom in this codebase. The FAULTED-state transition and the
 * idempotency check above happen BEFORE this dispatch and touch no
 * flash/NVS (a mutex take/give only), so they are safe on either stack;
 * only the tail that halt() performs needs routing. */
void profile_executor_fault_halt(const char *reason)
{
    if (s_exec.lock == NULL) {
        ESP_LOGW(PE_TAG, "profile_executor_fault_halt() called before profile_executor_start() -- refused");
        return;
    }
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    if (s_exec.state == PROFILE_EXEC_IDLE) {
        /* Already halted by an earlier tick (or was never running) -- a
         * standing divergence calls this hook every tick, and re-running
         * halt()'s NVS/run_state tail for each one would hammer NVS for as
         * long as the divergence lasts. Same "no-op from PROFILE_EXEC_IDLE"
         * early return profile_executor_halt() already has. */
        xSemaphoreGive(s_exec.lock);
        return;
    }
    if (s_exec.state == PROFILE_EXEC_RUNNING || s_exec.state == PROFILE_EXEC_PAUSED) {
        /* First tick of this condition -- claim the fault. An already-
         * FAULTED run (a guard trip that beat this call to it) keeps its own
         * fault_reason; overwriting it here would discard the more specific
         * cause an operator needs, the same "first fault wins" rule exec_
         * mode_state_check()'s was_faulted guard documents. A DONE run is
         * NOT claimed either: it already finished cleanly (the tick loop
         * recorded RUN_STATE_PHASE_DONE), so a divergence appearing while
         * that finished run still awaits dismissal must not rewrite the
         * completed firing's record as FAULTED -- halt() below dismisses it
         * as DONE, exactly as the pre-fault_halt() hook did. */
        exec_enter_terminal_state(PROFILE_EXEC_FAULTED);
        if (reason != NULL) {
            strncpy(s_exec.fault_reason, reason, sizeof(s_exec.fault_reason) - 1);
            s_exec.fault_reason[sizeof(s_exec.fault_reason) - 1] = '\0';
            s_exec.fault_zone = -1;
        }
    }
    xSemaphoreGive(s_exec.lock);

    /* Lock released above before calling back in -- profile_executor_halt()
     * takes s_exec.lock itself and this is not a recursive mutex. Runs the
     * exact same relay-off/persist/exec_run_state_note(RUN_STATE_PHASE_FAULTED,
     * ...) path a guard trip dismissed via halt() would -- on whichever
     * stack is safe to do it from, per this function's own doc comment. */
    if (uart_bridge_ext_is_on_flash_worker()) {
        profile_executor_halt();
    } else {
        esp_err_t dispatch_err = uart_bridge_ext_run_on_flash_worker(fault_halt_run_halt_job, NULL);
        if (dispatch_err != ESP_OK) {
            ESP_LOGE(PE_TAG,
                     "profile_executor_fault_halt: could not dispatch profile_executor_halt() to the "
                     "flash-safe worker (%s) -- heat stays disabled via safety_ceiling_sync's own "
                     "gating, but this run's FAULTED ending may not have persisted to NVS; a later "
                     "divergence tick (or an operator Stop) will retry",
                     esp_err_to_name(dispatch_err));
        }
    }
}

/* F5HOLDERFX4 LOW-1: why the last resume() was refused (guarded by s_exec.lock). Empty when not a gate refusal.
 * E3g also records why a pause/resume of an autotune run was refused. */
EXT_RAM_BSS_ATTR static char s_resume_refusal[READINESS_GATE_MSG_CAP]; /* PSRAM: only touched in task context under s_exec.lock */

bool profile_executor_pause(void)
{
    return profile_executor_pause_with_reason(NULL);
}

static bool pause_with_reason_impl(const char *reason, TickType_t lock_wait)
{
    /* See profile_executor_run()'s guard comment above. */
    if (s_exec.lock == NULL) {
        ESP_LOGW(PE_TAG, "profile_executor_pause() called before profile_executor_start() -- refused");
        return false;
    }
    if (xSemaphoreTake(s_exec.lock, lock_wait) != pdTRUE && lock_wait != portMAX_DELAY) {
        /* Only reachable on the bounded (watchdog) path: a wedged holder must not block guard 9. */
        ESP_LOGE(PE_TAG, "pause(%s): s_exec.lock not obtained within the bound -- not paused", reason ? reason : "");
        return false;
    }
    s_resume_refusal[0] = '\0'; /* LCDFIX 6: a refused pause must not carry an older refused resume's reason */
    if (s_exec.state != PROFILE_EXEC_RUNNING) {
        xSemaphoreGive(s_exec.lock);
        return false;
    }
    /* E3g (Q15): an operator pause (no reason) of an autotune run is refused, stop = abort. A reasoned pause is the
     * executor's own safety action (pico/heat-grant loss) and still lands; resume stays refused for it. */
    if (s_exec.at_run && reason == NULL) {
        snprintf(s_resume_refusal, sizeof(s_resume_refusal), "autotune run cannot be paused -- stop it");
        xSemaphoreGive(s_exec.lock);
        ESP_LOGW(PE_TAG, "profile_executor_pause() refused: an autotune run cannot be paused (stop aborts it)");
        return false;
    }
    force_all_relays_off();
    for (uint8_t gz = 0; gz < MAX31856_CHANNEL_COUNT; gz++) if (s_exec.zones[gz].active) s_exec.ctn_stretch_s[gz] = 0.0f; /* this run's zones only (atrelayct); ctnormdrift: the relays are off, so resume gets the 2 s settle again */
    /* A pause gives K4 back, even though the relay claim is only handed to
     * MANUAL rather than released (see the comment just below). The two are
     * not the same question: keeping this run's relays reserved for a resume
     * costs nothing, whereas leaving the safety processor permitting heat
     * across a pause of unknown length -- possibly forever, if nobody ever
     * resumes -- means the ONE interlock that stands between a stuck relay
     * and a live element is held open by a firing that is not driving
     * anything. profile_executor_resume() re-acquires; heat_enable_acquire()
     * is a single frame, so nothing about that is expensive. Also consistent
     * with heater_output_force_off()'s own treatment of a pause as a full
     * de-energize that bypasses the min-on-time hold. */
    heat_enable_release(HEAT_ENABLE_CLAIMANT_PROFILE);
    /* TODO.md section 0: pausing is the one explicit way to hand a
     * PROFILE-owned relay back to MANUAL (not NONE -- a paused firing still
     * "belongs" to the operator's session, it's just not driving right now;
     * resuming reclaims PROFILE below). Chosen over auto-pause-on-touch so
     * a manual command never has the side effect of pausing a firing.
     * This relay_authority reclaim is NOT the same as system_mode_gate's own
     * relay-ON refusal: relay_authority_heat_run_active() (docs/SYSTEM_MODE_
     * GATE_PLAN.md, owner decision 2026-09-25 Q1) reads the heat claim, not
     * this relay-ownership mask, and that claim is released only in halt()
     * below, never here -- so a manual relay-ON is still blanket-refused by
     * kiln_io_owner.c's mode gate while PAUSED, even though this function
     * just handed the relay mask itself back to MANUAL ownership. */
    relay_authority_claim_mask(s_exec.claimed_relay_mask, RELAY_OWNER_MANUAL);
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) { s_exec.zones[zi].cs_ref_valid = false; s_exec.zones[zi].cs_falling = false; s_exec.zones[zi].cs_falling_n = 0; }
    exec_pausefix_reset(true); /* PAUSEFIX H1: the last valid readings before the pause */
    s_exec.state = PROFILE_EXEC_PAUSED;
    if (reason != NULL) {
        strncpy(s_exec.pause_reason, reason, sizeof(s_exec.pause_reason) - 1);
        s_exec.pause_reason[sizeof(s_exec.pause_reason) - 1] = '\0';
    } else {
        s_exec.pause_reason[0] = '\0';
    }
    run_snapshot_buf_t pause_snap;
    capture_run_snapshot(&pause_snap);
    xSemaphoreGive(s_exec.lock);

    /* PAUSED is recorded but is NOT an ending (see run_state.h): a firing
     * paused at 2am and never resumed because the power failed is still an
     * interrupted firing, and the operator deserves to be told so. Recording
     * it at all is what makes the segment progress accurate at the moment
     * the ramp/dwell clock stopped -- the periodic refresh is RUNNING-only. */
    exec_run_state_note(RUN_STATE_PHASE_PAUSED, &pause_snap.snap);
    return true;
}

bool profile_executor_pause_with_reason(const char *reason)
{
    return pause_with_reason_impl(reason, portMAX_DELAY);
}

bool profile_executor_pause_with_reason_bounded(const char *reason)
{
    return pause_with_reason_impl(reason, pdMS_TO_TICKS(1000));
}

bool profile_executor_resume(void)
{
    /* See profile_executor_run()'s guard comment above. */
    if (s_exec.lock == NULL) {
        ESP_LOGW(PE_TAG, "profile_executor_resume() called before profile_executor_start() -- refused");
        return false;
    }
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    s_resume_refusal[0] = '\0';
    if (s_exec.state != PROFILE_EXEC_PAUSED) {
        xSemaphoreGive(s_exec.lock);
        return false;
    }
    if (s_exec.at_run) { /* E3g (Q15): a safety-paused autotune run is never resumed, only stopped */
        snprintf(s_resume_refusal, sizeof(s_resume_refusal), "autotune run cannot be resumed -- stop it");
        xSemaphoreGive(s_exec.lock);
        return false;
    }
    /* g4ct: the "last relay-on stretch" evidence must not carry over a pause (the relay was off for an unknown time): the next stretch starts fresh. The run-level proof (seen) stays. */
    EXEC_MASK_CLEAR(g4_prevon_mask, 0xFFu);
    /* LD-01 follow-up (REVIEW_LD01_WWFIX MED-1): the same start gate a fresh run uses. A resume on a down or
     * unconfirmed safety link would otherwise report RUNNING and heat silently when the link returns. Shared
     * by every caller (UART, HTTP, LCD). Refused resume leaves the run PAUSED; retry once the link is up. */
    if (relay_authority_start_blocked(s_exec.safety, s_resume_refusal, sizeof(s_resume_refusal), "stays paused")) {
        xSemaphoreGive(s_exec.lock);
        ESP_LOGW(PE_TAG, "profile_executor_resume() refused: heat is blocked or the safety link is not positively up");
        return false;
    }
    /* Reclaim PROFILE ownership handed to MANUAL on pause -- see
     * profile_executor_pause()'s comment. */
    relay_authority_claim_mask(s_exec.claimed_relay_mask, RELAY_OWNER_PROFILE);
    /* Re-ask for K4, released on pause -- see profile_executor_pause()'s
     * comment. Same "not a reason to refuse" handling as the start path.
     *
     * 2026-09-15 (review of 1c8d7f6e, finding MEDIUM-3): this used to run
     * right here, under s_exec.lock -- and since heat_enable_acquire() may
     * now itself flush a still-pending release (a blocking link exchange)
     * before its own enable=true exchange, that put up to TWO sequential
     * blocking link round-trips under this lock, which safety_poll_task
     * (via profile_executor_get_status()) and the HTTP status handlers all
     * block on every tick. Moved below the unlock: the state transition to
     * RUNNING and this call now happen in the same order as before from
     * every caller's point of view (state flips, then heat is asked for),
     * just without the lock held across the wire exchange. A request that
     * fails here is already tolerated -- see the start path's identical
     * comment -- heat_blocked/heat_block_sources report it and
     * heat_enable_reconcile() (watchdog task) retries. */
    /* Shared ramp/dwell state (target_c, segment_elapsed_s) is untouched by
     * pause -- the control task simply doesn't tick it while PAUSED, so
     * there's nothing to un-shift on resume (unlike the old tick-delta-
     * based timing this replaced, which needed to shift phase_start_tick by
     * the paused duration). prev_control_tick is reset so the next tick's
     * measured dt_s doesn't include the whole pause. */
    s_exec.prev_control_tick = xTaskGetTickCount();
    s_exec.resume_step = true; /* PAUSEFIX: the first tick steps the setpoint back to the coldest driven zone when the pause cooled it past its band */
    /* PAUSEFIX HIGH-2: resume_climb is NOT cleared here: a pause during the climb back resumes the climb (the hold / relay-IO branch ends it at the goal, a start clears it) */
    s_exec.arrival_gate_seg = -1; /* EA C3: restart the stall windows after a pause */
    s_exec.hot_win_s = 0.0f; /* CL-03 bound: a pause restarts the no-progress window (dwell_arrived_hot stays, so an ended wait is not re-armed) */
    s_exec.hot_ref_c = NAN;
    s_exec.hh_arrived = false; /* peakfix part H: the arrival latch and the floor restart after a pause */
    s_exec.hh_wall_s = 0.0f;
    s_exec.hold_clock_started = false; /* B2: a pause in the peak hold re-arms the median start (the old gate re-held the timer until the zones were back in band) */
    memset(s_exec.wzr_arr_s, 0, sizeof(s_exec.wzr_arr_s));
    s_exec.wzr_finish_req = false;
    s_exec.wzr_nocand_s = 1.0e9f; /* weaktop: a resume after a pause starts without a back-off grace: the offsets release at 3 C/min from the next tick */
    s_exec.wzr_backoff_mask = 0;
    s_exec.arrival_gate_waited = false;
    arrival_finish_short_clear_all(&s_exec);
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) zone_duty_mean_reset(&s_exec.zones[zi]); /* WP7a L6 */
    /* Bumpless transfer (TODO.md 6A.2): each active PID-mode zone resumes
     * as if it had been driving u=0 the whole pause (relays were off),
     * rather than an integral that jumps on the first post-resume tick.
     *
     * With feedforward on, u=0 is not reachable from a zero integral -- the
     * model contributes its hold duty the moment the loop runs again. So this
     * seeds the integral to 0 (see seed_bumpless_with_ff()) and the zone comes
     * back at exactly its feedforward duty: the model's own estimate of what
     * the setpoint costs to hold, with nothing accumulated on top. That is the
     * right place to restart from -- resuming a firing means resuming the heat
     * it needs -- and it is still bumpless in the sense that matters, no
     * integrator windup survives the pause. */
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        zone_runtime_t *z = &s_exec.zones[zi];
        if (z->active && !z->faulted &&
            (z->control_mode == ZONE_CONTROL_MODE_PID || z->control_mode == ZONE_CONTROL_MODE_PID_FUZZY) &&
            z->actual_valid) {
            seed_bumpless_with_ff(z, zi, 0.0f);
            z->fuzzy_prev_effective_ki = z->pid_cfg.ki; /* see reload_zone_config()'s same reasoning */
        }
        /* AUDIT_CONTROL_EXECUTOR MED-1: the guards were not ticked while PAUSED and the kiln may have
         * cooled. Restart their rolling windows from the first post-resume sample; the guards stay fully
         * armed (same thresholds) and any latched trip is kept. */
        if (z->active) {
            thermal_guard_restart_windows(&z->guard_state);
            if (z->actual_valid) thermal_guard_pause_allowance(&z->guard_state, exec_pause_ref_c(zi)); /* PAUSELIM */
            else z->guard_state.g4r_left_s = 0.0f; /* PAUSELIM: no valid reading at the resume: an allowance left from an earlier pause does not carry on */
            /* AUDIT_CONTROL_EXECUTOR LOW-1 / ON_OFF_ZONE.md sec 5: pause opened the relay, so resume starts
             * the on/off device in its fail-safe state -- the same three resets a fresh run applies in
             * profile_executor_run(). Without them on_off_actuated_on stayed true and apply_relay(true)
             * re-energised a relay that was open all pause, for up to min_on_s. Aux outputs hold their
             * last state through a pause (profile_executor.c), so they are deliberately not reset here. */
            z->rt_recover_s = 0.0f; /* decision 71: the recovery debounce restarts after a pause */
            ridethru_gap_forget(z); /* TCGAP rule B: a pause during a gap: the return re-seeds as before */
            /* tcstep: no sample was taken while PAUSED and the kiln cooled; the first sample after resume must not be compared with the pre-pause one. A latched notice is kept. */
            z->ts_contig = false;
            z->ts_prev_c = NAN;
            z->ts_move_c = z->ts_slope_c = z->ts_dmv_c = 0.0f;
            if (z->ts_state != 3u) z->ts_state = 0u;
            tcn_off(&z->tcn); /* TCNOISE: the kiln cooled while paused; sampling restarts, a latch is kept */
            on_off_trigger_state_reset(&z->on_off_trigger_state);
            z->on_off_actuated_on = false;
            profile_executor_on_off_seed_hold(&z->on_off_trigger_state, &z->on_off_actuated_held_s,
                                              z->relay_mask);
        }
    }
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) { s_exec.zones[zi].cs_ref_valid = false; s_exec.zones[zi].cs_falling = false; s_exec.zones[zi].cs_falling_n = 0; }
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.pause_reason[0] = '\0';
    leadback_resumed();
    s_exec.paused_run = true; /* PAUSELIM */
    stallend_reset(&s_exec.stall_end); /* STALLEND: the kiln may have cooled while paused; the buckets from before the pause are no evidence about the readings after it */
    run_snapshot_buf_t resume_snap;
    capture_run_snapshot(&resume_snap);
    /* Epoch sampled under s_exec.lock -- a halt landing between this unlock
     * and the acquire makes the acquire refuse instead of re-claiming heat
     * for a run that was just stopped. See heat_enable.h. */
    uint32_t he_epoch = heat_enable_claim_epoch(HEAT_ENABLE_CLAIMANT_PROFILE);
    xSemaphoreGive(s_exec.lock);
    if (!heat_enable_acquire_since(HEAT_ENABLE_CLAIMANT_PROFILE, he_epoch)) {
        /* Same handling as the start path: not a reason to unwind a RUNNING run
         * (no K4 means no heat, which fails safe), but never silent -- the zones
         * report heat_blocked and heat_enable_reconcile() (watchdog task) retries.
         * Firing review 2026-10-09 item 7. */
        ESP_LOGW(PE_TAG, "resume: heat_enable_acquire_since() failed -- run resumes with heat blocked until "
                         "heat_enable_reconcile() succeeds");
    }

    /* Back to "in progress" -- and it must be written now rather than left to
     * the periodic refresh, or a brownout minutes after a resume would show
     * the firing as paused when it was actively driving elements. */
    exec_run_state_note(RUN_STATE_PHASE_RUNNING, &resume_snap.snap);
    return true;
}

bool profile_executor_resume_refusal(char *out, size_t cap)
{
    if (!out || cap == 0 || s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    snprintf(out, cap, "%s", s_resume_refusal);
    xSemaphoreGive(s_exec.lock);
    return out[0] != '\0';
}

/* WP11 (docs/WITNESS_CONE.md decisions 67 / WP11): the live inputs of the ramp / late look trigger. Caller holds s_exec.lock. The peak is the
 * frozen witness segment once sets are placed, else the live profile's peak (the LAST segment of an equal-target plateau); the look window opens on the
 * plateau's FIRST segment (the climb: 1222 hold 10 then 1222 hold 0 climbs in the first), whose rate counts. A step peak (rate 0) has no setpoint to follow:
 * the arrival gate's own zones decide, via the shared arrival_gate_zone predicate (weak-released zones skipped, stalled zones arrived, each zone against its
 * own arrival reference so a negative trim counts): zone_c = peak + the smallest gap. false when the profile has no peak segment. */
static bool exec_witness_look_in(witness_look_in_t *in)
{
    int pk = s_exec.witness_seg != WITNESS_REC_SEG_NONE ? (int)s_exec.witness_seg : profile_peak_segment_index(&s_exec.profile);
    if (pk < 0 || pk >= (int)s_exec.profile.segment_count || pk >= PROFILE_MAX_SEGMENTS) return false;
    int first = pk;
    while (first > 0 && s_exec.profile.segments[first - 1].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP &&
           s_exec.profile.segments[first - 1].target_c == s_exec.profile.segments[pk].target_c)
        first--;
    const profile_segment_t *ps = &s_exec.profile.segments[first];
    const int si = (int)s_exec.segment_index;
    const bool step = ps->ramp_c_per_hr <= 0.0f;
    /* the dwell timer has started on the peak plateau: the window is closed for good (CL-03 dwell_too_hot may reset segment_elapsed_s mid-hold) */
    if (si >= first && si <= pk && s_exec.dwelling && s_exec.segment_elapsed_s > 0u) s_exec.witness.look_win_closed = true;
    in->past_peak = si > pk;
    /* A step peak is dwelling from its first tick, but the schedule only moves on once the zones are near (ramp lock, then with stretch on the arrival gate):
     * evaluated until the dwell timer starts (segment_elapsed_s stays 0 while they hold). */
    in->in_peak_ramp = si >= first && si <= pk && !s_exec.witness.look_win_closed && (!s_exec.dwelling || (step && s_exec.segment_elapsed_s == 0u));
    in->gate_can_wait = arrival_gate_can_wait(&s_exec, (uint8_t)first, ramp_assist_cfg_enabled(), ramp_assist_cfg_stretch_max_pct());
    in->peak_c = ps->target_c;
    in->rate_c_per_h = ps->ramp_c_per_hr;
    in->sp_c = s_exec.target_c;
    in->zone_c = NAN;
    in->now_s = s_exec.total_elapsed_s;
    float gap_min = NAN;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        bool ok = false;
        float gap = NAN;
        if (!arrival_gate_zone(&s_exec, zi, ps->target_c, &ok, &gap)) continue;
        if (ok && !isfinite(gap)) continue;
        if (ok && gap < 0.0f) gap = 0.0f; /* in the band, or stalled: arrived */
        if (!isfinite(gap)) continue;
        if (!isfinite(gap_min) || gap < gap_min) gap_min = gap;
    }
    if (isfinite(gap_min)) in->zone_c = (double)ps->target_c + (double)gap_min;
    return true;
}

void exec_witness_look_due_tick(void)
{
    if (s_exec.at_run) return;
    witness_look_in_t li;
    if (exec_witness_look_in(&li)) witness_rec_look_due_tick(&s_exec.witness, &li);
}

void profile_executor_get_status(profile_exec_status_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->hot_stop_zone = -1; /* CL-03 bound: none (also when idle) */
    out->witness_seg = WITNESS_REC_SEG_NONE; /* WP7a: 0 would name segment 0 */
    out->witness_pinned_zone = -1;           /* WP7b */
    out->witness_look_eta_min = -1;          /* WP11 */
    for (uint8_t wi = 0; wi < WITNESS_SET_CONES; wi++) out->witness_cone_set[wi] = -1;

    /* See profile_executor_run()'s guard comment above -- this is the exact
     * call chain (safety_poll_task -> safety_build_and_send_context() ->
     * profile_executor_get_status()) that panicked on the bench. The zeroed
     * struct above already reads as a well-formed IDLE snapshot
     * (PROFILE_EXEC_IDLE == 0), so a caller here needs nothing more than
     * "don't touch the NULL lock". */
    if (s_exec.lock == NULL) {
        LOG_PRESTART_ONCE("profile_executor_get_status() called before profile_executor_start() -- reporting IDLE");
        return;
    }

    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    out->state = s_exec.state;
    /* Unconditional, unlike fault_reason/fault_guard below: a lifetime-of-
     * this-boot diagnostics counter, meaningful even once the board has
     * moved past the run that latched it (docs/audits/
     * profile_executor_panic_2026-09-24.md). */
    out->mode_state_violation_count = s_exec.mode_state_violation_count;
    /* Independent of s_exec.state on purpose -- see the field's own doc
     * comment (profile_executor_state.h). relay_authority.c has no lock of
     * its own (a plain static array read), so this needs no ordering
     * relative to s_exec.lock either way. */
    out->zone_blocked_mask = relay_authority_latched_blocked_mask();
    /* ctnormdrift: independent of the state on purpose; the notice stays after Stop/DONE until the next run start clears it. */
    out->ct_norm_drift_mask = s_exec.ctn_mask;
    memcpy(out->ct_norm_drift_a, s_exec.ctn_mean_a, sizeof(out->ct_norm_drift_a));
    for (uint8_t tzi = 0; tzi < MAX31856_CHANNEL_COUNT; tzi++) { /* tcdrop: also independent of the state */
        uint8_t tcm = 0;
        (void)zones_config_get_thermo_mask(tzi, &tcm);
        tc_hold_bank_counters(tcm, &out->tc_drop_n[tzi], &out->tc_drop_s[tzi]);
        if ((tc_hold_bank_held_mask() & tcm) && s_exec.state == PROFILE_EXEC_RUNNING) out->tc_held_mask = (uint8_t)(out->tc_held_mask | (1u << tzi));
        out->tc_step_c[tzi] = s_exec.zones[tzi].ts_step_c; /* tcstep */
        if (tc_hold_bank_fall_mask() & tcm) out->tc_fall_mask = (uint8_t)(out->tc_fall_mask | (1u << tzi));
        if (s_exec.zones[tzi].tcn.latched) out->tc_fall_mask = (uint8_t)(out->tc_fall_mask | (PE_TC_NOISE_BIT0 << tzi)); /* TCNOISE: bits 4 to 6 of tc_fall_mask (profile_executor_state.h) */
    }
    /* G12 "no current" notice: the zone bits, plus 0x80 when at least two zones show it and every zone that had a usable CT this run shows it (the contactor or the supply). */
    out->ct_silent_mask = (uint8_t)(s_exec.cts_mask & 0x07u); /* SENSOR-SILENT */
    out->ct_none_mask = (uint8_t)(s_exec.ncn_mask & 0x07u);
    const uint8_t ct_none_zones = out->ct_none_mask;
    if (ct_none_zones != 0u && (ct_none_zones & (uint8_t)(ct_none_zones - 1u)) != 0u && (uint8_t)(s_exec.ncn_ok_mask & 0x07u) == ct_none_zones) {
        out->ct_none_mask |= 0x80u;
        if (s_exec.ncn_estop) out->ct_none_mask |= 0x40u; /* L2: the E-stop flag was set: the text names it as the likely cause */
    }
    if (s_exec.state != PROFILE_EXEC_IDLE) {
        out->profile_id = s_exec.profile_id;
        strncpy(out->profile_name, s_exec.profile.name, sizeof(out->profile_name) - 1);
        out->zone_mask = s_exec.profile.zone_mask;
        out->segment_index = s_exec.segment_index;
        out->segment_count = s_exec.profile.segment_count;
        out->dwelling = s_exec.dwelling;
        out->resume_climb_rate_c_per_hr = (uint16_t)(fminf(fmaxf(exec_resume_climb_rate_c_per_hr(0.0f), 1.0f), 65000.0f) + 0.5f); /* PAUSEFIX r3: the plan helper climbs a rate-0 hold back at the executor's own rate */
        out->hold_clock = exec_hold_clock_state(&s_exec);
        out->hot_stop_c = s_exec.hot_stop_c;
        out->hot_stop_zone = (s_exec.hot_stop_zone >= 0 && s_exec.hot_stop_seg == s_exec.segment_index) ? s_exec.hot_stop_zone : -1; /* the notice belongs to the segment it happened in */
        out->target_c = s_exec.target_c;
        out->segment_elapsed_s = s_exec.segment_elapsed_s;
        out->ramp_lock_held = s_exec.ramp_lock_held;
        out->ramp_lock_lagging_mask = s_exec.ramp_lock_lagging_mask;
        out->ramp_stretch_segment_s = (s_exec.segment_index < PROFILE_MAX_SEGMENTS)
                                           ? s_exec.stretch_by_segment_s[s_exec.segment_index]
                                           : 0.0f;
        /* Total schedule stretch: ramp-lock stretch plus arrival-gate wait (separate budgets, one sum for
         * the dashboard note and the adaptive-tune stretched-run exclusion). */
        out->ramp_stretch_total_s = s_exec.stretch_total_s + s_exec.arrival_wait_s;
        out->target_shortfall_c = s_exec.target_shortfall_c;
        out->finish_short = pe_fs_pack(s_exec.finish_short_run, s_exec.finish_short_quiet, s_exec.finish_short_zones);
        out->ramp_dwell_credit_applied_s = s_exec.dwell_credit_applied_s;
        { /* WP7a: straight from the record, no witness_rec_snap_t local (profile_exec_status_t callers are stack-tight) */
            const witness_record_t *wr = &s_exec.witness;
            out->witness_seg = s_exec.witness_seg;
            out->witness_hot_start = wr->hot_start;
            out->witness_pre_done = wr->pre_done;
            if (s_exec.state == PROFILE_EXEC_RUNNING || s_exec.state == PROFILE_EXEC_PAUSED) { /* a look prompt only exists while a firing does */
                out->witness_look_due = wr->look_due; /* 1 ramp, 2 late, 3 follow-up */
                out->witness_look_eta_min = wr->look_eta_min;
                out->witness_look_note = wr->look_note;
            }
            out->witness_scheduled_dwell_min = (int16_t)wr->scheduled_dwell_min;
            out->witness_added_min = (int16_t)wr->added_min;
            out->witness_headroom_min = (int16_t)witness_rec_headroom_min(wr);
            out->witness_seq = wr->seq;
            out->witness_net_min = wr->net_min;
            out->witness_pinned_zone = wr->pinned_zone;
            out->witness_cone_gen = wr->cone_gen;
            out->witness_cones_frozen = wr->cones_frozen;
            for (uint8_t wi = 0; wi < WITNESS_SET_CONES; wi++) out->witness_cone_set[wi] = wr->cone_set[wi];
            for (uint8_t wi = 0; wi < WITNESS_REC_ZONES; wi++) {
                if (wr->z[wi].anchored) out->witness_anchored_mask |= (uint8_t)(1u << wi);
                if (wr->z[wi].placed) out->witness_placed_mask |= (uint8_t)(1u << wi);
                if (wr->z[wi].observed) out->witness_observed_mask |= (uint8_t)(1u << wi);
            }
        }
        out->run_start_c = s_exec.run_start_c;
        out->total_elapsed_s = s_exec.total_elapsed_s;
        out->warm_started = s_exec.warm_started;
        if (s_exec.warm_started) {
            strncpy(out->warm_start_reason, s_exec.warm_start_reason, sizeof(out->warm_start_reason) - 1);
            out->warm_start_replayed_count = s_exec.warm_start_replayed_count;
            memcpy(out->warm_start_replayed_segments, s_exec.warm_start_replayed_segments,
                   sizeof(out->warm_start_replayed_segments));
        }
        size_t seg_n = s_exec.profile.segment_count;
        if (seg_n > PROFILE_MAX_SEGMENTS) seg_n = PROFILE_MAX_SEGMENTS;
        memcpy(out->segments, s_exec.profile.segments, seg_n * sizeof(out->segments[0]));
        /* PLAN-LEFT: after a weak-zone rule end (finish short) the later ZONE_RAMP segments really run at
         * min(programmed, lowered target) (exec_eff_seg() in profile_executor.c) until the first one at or below it;
         * the status carries those effective targets so every plan reader (dashboard remaining time, LCD graph) agrees
         * with what the executor does. Readers of out->segments are plan displays only. */
        if (s_exec.wzr_lowered) {
            for (size_t si = s_exec.segment_index; si < seg_n; si++) {
                if (out->segments[si].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) continue;
                if (out->segments[si].target_c <= s_exec.wzr_lowered_c) break;
                out->segments[si].target_c = s_exec.wzr_lowered_c;
            }
        }

        if (s_exec.dwelling) {
            const profile_segment_t *seg = &s_exec.profile.segments[s_exec.segment_index < s_exec.profile.segment_count
                                                                         ? s_exec.segment_index
                                                                         : s_exec.profile.segment_count - 1];
            /* PID_EXPANSION_PLAN.md sec 7.3: mirror the same dwell_credit_
             * applied_s subtraction the control tick's ready_to_advance
             * check uses (profile_executor.c), so this reported remaining
             * time agrees with when the schedule will actually advance --
             * 0.0f (no change) whenever the flag was off at this dwell's
             * entry, same bit-identical-with-flag-off guarantee. */
            uint32_t dwell_total_s = seg->dwell_min * 60u - (uint32_t)s_exec.dwell_credit_applied_s;
            out->dwell_remaining_s = s_exec.segment_elapsed_s >= dwell_total_s ? 0 : dwell_total_s - s_exec.segment_elapsed_s;
            if (seg->dwell_min == AT_HOLD_OPEN_DWELL_MIN) {
                out->dwell_remaining_s = UINT32_MAX; /* E3h open-ended autotune hold: unknown (UI shows "--") */
            }
        }

        for (uint8_t ai = 0; ai < AUX_OUTPUTS_COUNT; ai++) {
            if (!(s_exec.aux_claim_mask & (1u << ai))) continue;
            out->aux[ai].claimed = true;
            out->aux[ai].commanded_on = s_exec.aux[ai].commanded_on;
            out->aux[ai].actuated_on = s_exec.aux[ai].actuated_on;
            out->aux[ai].rule_reason = s_exec.aux[ai].rule_reason;
            out->aux[ai].on_time_s = (uint32_t)s_exec.aux[ai].on_time_s;
            out->aux[ai].switch_count = s_exec.aux[ai].switch_count;
        }

        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            const zone_runtime_t *z = &s_exec.zones[zi];
            profile_exec_zone_status_t *zo = &out->zones[zi];
            zo->active = z->active;
            if (!z->active) continue;
            zo->actual_c = z->actual_c;
            zo->actual_valid = z->actual_valid;
            zo->tc_lag_corr_cc = (int16_t)lrintf(isfinite(z->tc_lag_corr_c) ? z->tc_lag_corr_c * 100.0f : 0.0f);
            zo->relay_commanded_on = z->relay_commanded_on;
            zo->duty = z->duty;
            zo->control_mode = (uint8_t)z->control_mode;
            zo->faulted = z->faulted;
            if (z->faulted) {
                strncpy(zo->fault_reason, z->fault_reason, sizeof(zo->fault_reason) - 1);
                zo->fault_guard = (uint8_t)z->fault_guard;
            }
            zo->pid_p = z->last_pid_terms.p;
            zo->pid_i = z->last_pid_terms.i;
            zo->pid_d = z->last_pid_terms.d;
            zo->pid_ff = z->last_pid_terms.ff;
            zo->duty_breakdown = z->duty_breakdown; /* ROADMAP.md M15 B4, whole-struct copy */
            zo->cooling_limited = z->cooling_limited;
            zo->cool_slow = s_exec.state == PROFILE_EXEC_RUNNING && !z->faulted && !z->rt_active &&
                            (z->guard_state.cool_exempt_now || z->cooling_limited) && z->cs_falling;
            /* bit 2 (value 4) = the zone's sensor is the safety board's J7 (j7ride): the dashboard says so in plain words. */
            zo->ridethru = !z->rt_active ? 0u : (uint8_t)((z->rt_solo ? 3u : ((z->rt_follow >= 0 && !z->rt_no_model) ? 1u : 2u)) | (ridethru_zone_uses_j7(zi) ? 4u : 0u) | (z->rt_g4 ? 8u : 0u)); /* bit 3 (8): g4follow, entered by guard 4's hand-off, not a lost thermocouple */
            zo->ridethru_follow = z->rt_follow;
            zo->own_setpoint_c = zone_commanded_setpoint_c(z, zi);
            zo->trim_applied_c = z->trim_applied_c;
            zo->heat_blocked = z->heat_blocked;
            zo->heat_blocked_sources = z->heat_blocked_sources;
            zo->relay_starved_s = z->relay_starved_s;
            zo->relay_denied_reason = z->relay_denied_reason;
            zo->ff_hold_used_matrix = z->ff_hold_used_matrix;
            zo->ff_hold_infeasible = z->ff_hold_infeasible;
            zo->ff_climb_used_matrix = z->ff_climb_used_matrix;
            zo->ff_climb_infeasible = z->ff_climb_infeasible;
            zo->ff_membership_change_count = z->ff_membership_change_count;

            /* PID_EXPANSION_PLAN.md Phase 7a: live tracking-quality
             * snapshot, same derivation used for the persisted record --
             * see firing_stats_snapshot()'s doc comment. span uses the
             * run's current fs_target_min_c/max_c even mid-run, so this
             * live figure converges toward (but does not exactly equal, for
             * a still-narrowing/widening span) the final persisted one. */
            {
                float span = fabsf(s_exec.fs_target_max_c - s_exec.fs_target_min_c);
                if (isnan(s_exec.fs_target_min_c) || isnan(s_exec.fs_target_max_c)) {
                    span = 0.0f;
                }
                firing_stats_snapshot(z, span, &zo->firing_stats);
            }
            /* docs/audits/iter_tune_decision_2026-09-07.md prep -- live-only,
             * see profile_exec_zone_status_t.start_temp_c's own comment for
             * why this stays outside firing_stats_snapshot()/firing_stats
             * (that struct is also embedded in the persisted history blob). */
            zo->start_temp_c = z->fs_start_temp_c;

            /* Heat-work estimate; target = hottest ZONE_RAMP segment target of
             * the run's own profile copy (NaN = none). */
            {
                float max_t = NAN;
                size_t sn = s_exec.profile.segment_count;
                if (sn > PROFILE_MAX_SEGMENTS) sn = PROFILE_MAX_SEGMENTS;
                for (size_t si = 0; si < sn; si++) {
                    const profile_segment_t *sg = &s_exec.profile.segments[si];
                    if (sg->seg_kind != PROFILE_SEG_KIND_ZONE_RAMP || !isfinite(sg->target_c)) continue;
                    if (isnan(max_t) || sg->target_c > max_t) max_t = sg->target_c;
                }
                heatwork_report(&z->hw, max_t, &zo->heatwork);
                zo->heatwork.active = (s_exec.state == PROFILE_EXEC_RUNNING || s_exec.state == PROFILE_EXEC_PAUSED);
            }

            /* PID_EXPANSION_PLAN.md sec 7.1/7.4: sustained-lag reporting,
             * ALWAYS (not gated on ramp_assist_enabled -- see profile_
             * executor.h's field comment). Commanded rate is this segment's
             * own signed ramp_c_per_hr (direction toward its target, same
             * sign convention the control loop's target_rate_c_per_s
             * uses); achieved is measured from lag_start_actual_c over the
             * time the lag has been held. Both 0 while not sustained. */
            zo->ramp_lag_sustained = z->lag_sustained;
            zo->ramp_lag_held_s = z->lag_held_s;
            zo->ramp_lag_commanded_rate_c_per_hr = 0.0f;
            zo->ramp_lag_achieved_rate_c_per_hr = 0.0f;
            if (z->lag_sustained && s_exec.segment_index < s_exec.profile.segment_count) {
                const profile_segment_t *lag_seg = &s_exec.profile.segments[s_exec.segment_index];
                if (lag_seg->seg_kind == PROFILE_SEG_KIND_ZONE_RAMP) {
                    float direction = (lag_seg->target_c >= s_exec.target_c) ? 1.0f : -1.0f;
                    zo->ramp_lag_commanded_rate_c_per_hr = direction * lag_seg->ramp_c_per_hr;
                    if (z->lag_held_s > 0.0f) {
                        zo->ramp_lag_achieved_rate_c_per_hr =
                            (z->actual_c - z->lag_start_actual_c) / (z->lag_held_s / 3600.0f);
                    }
                }
            }

            /* PID_EXPANSION_PLAN.md sec 7.3: dwell credit, ALWAYS reported
             * (same convention as ramp_lag_* just above). */
            zo->ramp_dwell_credit_s = z->dwell_credit_s;
            zo->duty_mean_valid = zone_duty_mean_300s(z, &zo->duty_mean_300s); /* WP7a */
        }

        if (s_exec.state == PROFILE_EXEC_PAUSED) {
            strncpy(out->pause_reason, s_exec.pause_reason, sizeof(out->pause_reason) - 1);
        } else if (s_exec.state == PROFILE_EXEC_RUNNING && heat_enable_reboot_undecided()) {
            /* Pico rebooted, cause not yet known (no DIAG of the new boot):
             * heat is withheld; say why instead of a silent cold run. */
            strncpy(out->pause_reason, "pico_reboot_undecided", sizeof(out->pause_reason) - 1);
        }
        if (s_exec.state == PROFILE_EXEC_FAULTED) {
            strncpy(out->fault_reason, s_exec.fault_reason, sizeof(out->fault_reason) - 1);
            out->fault_guard = (uint8_t)s_exec.fault_guard;
            out->mode_state_fault_latched = s_exec.mode_state_fault_latched;
        }
    }
    /* E3o (M4): the engine's relay phase runs with the executor IDLE; its zones are reported ACTIVE at T_test so the Pico's S2 covers them. */
    if (s_exec.at_run && s_exec.at_board_lock && s_exec.at_relay_mask != 0u && s_exec.state == PROFILE_EXEC_IDLE) {
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (!(s_exec.at_relay_mask & (1u << zi))) continue;
            out->zones[zi].active = true;
            out->zones[zi].own_setpoint_c = s_exec.at_relay_c;
        }
    }
    xSemaphoreGive(s_exec.lock);
}

bool profile_executor_get_trim_drop(uint8_t *mask, uint8_t *why, uint8_t *zone)
{
    uint8_t m = 0, w = 0, z = 0;
    bool started = (s_exec.lock != NULL);
    if (started) {
        xSemaphoreTake(s_exec.lock, portMAX_DELAY);
        m = s_exec.trim_drop_mask;
        w = s_exec.trim_drop_why;
        z = s_exec.trim_drop_zone;
        xSemaphoreGive(s_exec.lock);
    }
    if (mask) *mask = m;
    if (why) *why = w;
    if (zone) *zone = z;
    return started;
}

/* ---- WP7a witness record API (docs/WITNESS_CONE.md sec 7). All copy under s_exec.lock and never call out while holding it. The
 * mutators need a run (RUNNING or PAUSED); the snapshot is readable after the run until the next start. ---- */
static bool witness_run_active_locked(void)
{
    return s_exec.state == PROFILE_EXEC_RUNNING || s_exec.state == PROFILE_EXEC_PAUSED;
}

bool profile_executor_witness_snapshot(witness_rec_snap_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->witness_seg = WITNESS_REC_SEG_NONE;
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    witness_rec_snapshot(&s_exec.witness, out);
    xSemaphoreGive(s_exec.lock);
    return true;
}

bool profile_executor_witness_setup(uint8_t witness_seg, uint8_t placed_mask,
                                    const double lz0[WITNESS_REC_ZONES])
{
    if (s_exec.lock == NULL) return false;
    bool ok = false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    /* L4: an autotune run (at_run) is no firing. HIGH 2: the working copy's peak hold minus the scheduled one is what the firing
     * already added (live pickup swaps the working copy into s_exec.profile); only the first setup seeds it (witness_rec_setup). */
    if (witness_run_active_locked() && !s_exec.at_run && witness_seg < s_exec.profile.segment_count) {
        const profile_segment_t *ws = &s_exec.profile.segments[witness_seg];
        ok = witness_rec_setup(&s_exec.witness, witness_seg, (int)ws->dwell_min, ws->target_c,
                               profile_peak_segment_index(&s_exec.profile) == (int)witness_seg, placed_mask, lz0);
    }
    if (ok) {
        s_exec.witness_seg = witness_seg; /* sec 4.6: from now the dwell credit is not spent there */
        if (s_exec.dwelling && s_exec.segment_index == witness_seg) s_exec.dwell_credit_applied_s = 0.0f; /* an in-progress credited end goes back to nominal */
        ok = true;
    }
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_witness_infer(int zone, const witness_cone_fit_t fit[WITNESS_SET_CONES],
                                    const witness_state_t states[WITNESS_SET_CONES], double l_cur, witness_inference_t *out,
                                    uint32_t *token)
{
    if (token) *token = 0;
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->status = WITNESS_INF_BAD_INPUT;
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool ok = witness_run_active_locked() && s_exec.witness.setup;
    if (ok) witness_rec_infer(&s_exec.witness, zone, fit, states, l_cur, out, token);
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_witness_commit(int zone, const witness_inference_t *inf, uint32_t token, double *learn_target,
                                     bool *first_update)
{
    if (learn_target) *learn_target = NAN;
    if (first_update) *first_update = false;
    if (!inf || s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool ok = witness_run_active_locked() && s_exec.witness.setup && zone >= 0 && zone < WITNESS_REC_ZONES && s_exec.witness.z[zone].placed;
    bool done = false;
    if (ok) done = witness_rec_commit(&s_exec.witness, zone, inf, token, learn_target, first_update);
    xSemaphoreGive(s_exec.lock);
    return done;
}

bool profile_executor_witness_zone_input(int zone, bool requested, const witness_inference_t *inf, int n_z, double l_z,
                                         witness_zone_in_t *out)
{
    if (!out || s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    witness_rec_zone_input(&s_exec.witness, zone, requested, inf, n_z, l_z, out);
    xSemaphoreGive(s_exec.lock);
    return true;
}

bool profile_executor_witness_solve_fill(witness_solve_in_t *out)
{
    if (!out || s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    witness_rec_solve_fill(&s_exec.witness, out);
    xSemaphoreGive(s_exec.lock);
    return true;
}

bool profile_executor_witness_take_learned_start(bool any_placed_learned)
{
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool take = witness_run_active_locked() &&
                      witness_rec_take_learned_start(&s_exec.witness, any_placed_learned, s_exec.dwelling, s_exec.segment_index);
    xSemaphoreGive(s_exec.lock);
    return take;
}

bool profile_executor_witness_spend_learned_start(bool any_placed_learned)
{
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool take = witness_run_active_locked() &&
                      witness_rec_spend_learned_start(&s_exec.witness, any_placed_learned, s_exec.dwelling, s_exec.segment_index);
    xSemaphoreGive(s_exec.lock);
    return take;
}

void profile_executor_witness_note_added(int added_min)
{
    if (s_exec.lock == NULL) return;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    if (witness_run_active_locked()) witness_rec_note_added(&s_exec.witness, added_min);
    xSemaphoreGive(s_exec.lock);
}

bool profile_executor_witness_zone_token(int zone, uint32_t *token)
{
    if (token) *token = 0;
    if (!token || s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool ok = witness_run_active_locked() && s_exec.witness.setup && zone >= 0 && zone < WITNESS_REC_ZONES;
    if (ok) *token = witness_rec_zone_token(&s_exec.witness, zone);
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_witness_commit_anchor(int zone, double tx_min, double dt_c, uint32_t token)
{
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool ok = witness_run_active_locked() && witness_rec_commit_anchor(&s_exec.witness, zone, tx_min, dt_c, token);
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_witness_set_pinned(int zone)
{
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool ok = witness_run_active_locked() && s_exec.witness.setup && witness_rec_set_pinned(&s_exec.witness, zone);
    xSemaphoreGive(s_exec.lock);
    return ok;
}

int profile_executor_witness_freeze_cone_set(const int cones[WITNESS_SET_CONES], uint32_t live_gen)
{
    if (!cones || s_exec.lock == NULL) return WITNESS_FREEZE_NO_RUN;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const int rc = witness_run_active_locked() ? witness_rec_freeze_cone_set(&s_exec.witness, cones, live_gen) : WITNESS_FREEZE_NO_RUN;
    xSemaphoreGive(s_exec.lock);
    return rc;
}

bool profile_executor_witness_tc_eval(const witness_inference_t *const inf[WITNESS_REC_ZONES], const int n_z[WITNESS_REC_ZONES],
                                      const double l_z[WITNESS_REC_ZONES], witness_tc_out_t *o_ctl, witness_tc_out_t *o_disp, uint32_t *token)
{
    if (token) *token = 0;
    if (!inf || !o_ctl || o_disp == o_ctl || s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool ok = witness_run_active_locked() && s_exec.witness.setup;
    if (ok) {
        witness_rec_tc_eval_ctl(&s_exec.witness, inf, o_ctl);
        if (o_disp) witness_rec_tc_eval_disp(&s_exec.witness, inf, n_z, l_z, o_disp);
        if (token) *token = witness_rec_tc_token(&s_exec.witness);
    }
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_witness_tc_zone_fill(const witness_tc_out_t *o_ctl, int zone, const witness_inference_t *inf, witness_zone_in_t *zi,
                                           witness_trim_zone_t *tz)
{
    if (!zi || !tz || s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    witness_rec_tc_zone_fill(&s_exec.witness, o_ctl, zone, inf, zi, tz);
    xSemaphoreGive(s_exec.lock);
    return true;
}

bool profile_executor_witness_tc_commit(uint32_t token, const witness_inference_t *const inf[WITNESS_REC_ZONES], const int n_z[WITNESS_REC_ZONES],
                                        const double l_z[WITNESS_REC_ZONES])
{
    if (!inf || s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    s_exec.witness.tc_now_s = s_exec.total_elapsed_s;
    const bool ok = witness_run_active_locked() && witness_rec_tc_commit(&s_exec.witness, token, inf, n_z, l_z);
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_witness_commit_look(uint32_t tc_token, const uint32_t zone_tok[WITNESS_REC_ZONES],
                                          const witness_inference_t *const inf[WITNESS_REC_ZONES], const int n_z[WITNESS_REC_ZONES],
                                          const double l_z[WITNESS_REC_ZONES], double learn_target[WITNESS_REC_ZONES], bool first_update[WITNESS_REC_ZONES])
{
    if (!inf || s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    s_exec.witness.tc_now_s = s_exec.total_elapsed_s;
    const bool ok = witness_run_active_locked() &&
                    witness_rec_commit_look(&s_exec.witness, tc_token, zone_tok, inf, n_z, l_z, learn_target, first_update);
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_witness_note_implausible(const witness_inference_t *const inf[WITNESS_REC_ZONES], const int n_z[WITNESS_REC_ZONES],
                                               const double l_z[WITNESS_REC_ZONES])
{
    if (!inf || s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    s_exec.witness.tc_now_s = s_exec.total_elapsed_s;
    const bool ch = witness_run_active_locked() && witness_rec_note_implausible(&s_exec.witness, inf, n_z, l_z);
    xSemaphoreGive(s_exec.lock);
    return ch;
}

/* Decision 70, item 5: hands a fresh warn / gross bit to tc_suspect_store (RAM, under the lock) and persists it on the flash worker (outside the
 * lock, from the httpd look handler, never the executor). A reboot mid-firing then keeps the latch. */
static void tc_suspect_flush_job(void *arg)
{
    (void)arg;
    (void)tc_suspect_flush();
}

void profile_executor_witness_suspect_persist(void)
{
    if (s_exec.lock == NULL) return;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool dirty = s_exec.witness.suspect_dirty;
    if (dirty) {
        s_exec.witness.suspect_dirty = false;
        tc_suspect_note_run_end(s_exec.witness.gross_mask, (uint8_t)(s_exec.witness.warn_mask & ~s_exec.witness.gross_mask));
    }
    xSemaphoreGive(s_exec.lock);
    if (dirty) (void)flash_hop_run(tc_suspect_flush_job, NULL);
}

bool profile_executor_witness_tc_summary(witness_tc_sum_t *latest, witness_tc_sum_t *run)
{
    if (latest) memset(latest, 0, sizeof *latest);
    if (run) memset(run, 0, sizeof *run);
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool seen = s_exec.witness.tc_seen;
    if (seen) {
        if (latest) *latest = s_exec.witness.tc_last;
        if (run) *run = s_exec.witness.tc_run;
    }
    xSemaphoreGive(s_exec.lock);
    return seen;
}

uint64_t profile_executor_run_key(void)
{
    if (s_exec.lock == NULL) return 0;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const uint64_t k = ((uint64_t)s_exec.witness.run_id << 32) | (uint64_t)s_exec.run_started_unix_s;
    xSemaphoreGive(s_exec.lock);
    return k;
}

void profile_executor_witness_note_net(int old_dwell_min, int new_dwell_min)
{
    if (s_exec.lock == NULL) return;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    if (witness_run_active_locked()) witness_rec_note_net(&s_exec.witness, old_dwell_min, new_dwell_min);
    xSemaphoreGive(s_exec.lock);
}

bool profile_executor_witness_set_lz0(int zone, double lz0)
{
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool ok = witness_run_active_locked() && witness_rec_set_lz0(&s_exec.witness, zone, lz0);
    xSemaphoreGive(s_exec.lock);
    return ok;
}

double profile_executor_witness_learn_target_preview(int zone, const witness_inference_t *inf)
{
    if (s_exec.lock == NULL) return NAN;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const double t = witness_run_active_locked() ? witness_rec_learn_target_preview(&s_exec.witness, zone, inf) : NAN;
    xSemaphoreGive(s_exec.lock);
    return t;
}

bool profile_executor_witness_look_inputs(const int8_t cone_set[WITNESS_SET_CONES], profile_exec_witness_in_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    for (int z = 0; z < WITNESS_REC_ZONES; z++)
        for (int j = 0; j < WITNESS_REC_ZONES; j++) out->z[z].coupling[j] = NAN;
    if (s_exec.lock == NULL || !cone_set) return false;
    bool cones_ok = true;
    for (int k = 0; k < WITNESS_SET_CONES; k++) cones_ok = cones_ok && cone_set[k] >= 0 && cone_set[k] < HEATWORK_KINETICS_COUNT;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool ok = witness_run_active_locked() && !s_exec.at_run && cones_ok;
    if (ok) {
        out->run_ok = true;
        out->paused = s_exec.state == PROFILE_EXEC_PAUSED;
        out->profile_id = s_exec.profile_id;
        out->segment_index = s_exec.segment_index;
        out->dwelling = s_exec.dwelling;
        out->segment_elapsed_s = (float)s_exec.segment_elapsed_s;
        for (int i = 0; i < MAX31856_CHANNEL_COUNT && i < WITNESS_REC_ZONES; i++) {
            const zone_runtime_t *zr = &s_exec.zones[i];
            out->z[i].active = zr->active;
            out->z[i].ok = zr->active && !zr->faulted && zr->actual_valid;
            out->z[i].relay_driving = zr->active && !zr->monitor_only;
            out->z[i].finish_short = zr->finish_short;
            out->z[i].stalled = zr->settle_stalled || zr->finish_short; /* decision C5: the firing-cone forecast uses the stalled temperature */
            float sum = 0.0f;
            int n = 0;
            for (int b = (int)zr->settle_nb - 1; b >= 0 && n < 5; b--, n++) sum += zr->settle_ring[b];
            if (n > 0) {
                out->z[i].mean_c = sum / (float)n;
                out->z[i].mean_valid = isfinite(out->z[i].mean_c);
            } else if (zr->actual_valid && isfinite(zr->actual_c)) {
                out->z[i].mean_c = zr->actual_c;
                out->z[i].mean_valid = true;
            }
            float dm = 0.0f;
            out->z[i].duty_valid = zone_duty_mean_300s(zr, &dm);
            out->z[i].duty_mean = out->z[i].duty_valid ? dm : 0.0f;
            out->z[i].trim_applied_c = zr->trim_applied_c;
            out->z[i].ff_k_dc = zr->ff_enabled && isfinite(zr->ff_k_dc) && zr->ff_k_dc > 0.0f ? zr->ff_k_dc : 0.0f;
            for (int k = 0; k < WITNESS_SET_CONES; k++) {
                out->z[i].f[k] = zr->hw.f[cone_set[k]];
                out->z[i].s[k] = zr->hw.s[cone_set[k]];
            }
        }
    }
    xSemaphoreGive(s_exec.lock);
    if (!ok) return false;
    /* Zones config AFTER the executor lock is released (no lock-order edge s_exec.lock -> zones lock). */
    for (int i = 0; i < MAX31856_CHANNEL_COUNT && i < WITNESS_REC_ZONES; i++) {
        float mx = 0.0f, mn = 0.0f;
        if (zones_config_get_temp_limits((uint8_t)i, &mx, &mn)) out->z[i].max_temp_c = mx;
        float xz = 0.0f;
        if (out->z[i].active && zones_config_get_cross_zone_delta((uint8_t)i, &xz) && isfinite(xz) && xz > 0.0f &&
            (out->cross_zone_max_delta_c <= 0.0f || xz < out->cross_zone_max_delta_c))
            out->cross_zone_max_delta_c = xz;
        float row[MAX31856_CHANNEL_COUNT];
        if (zones_config_get_coupling((uint8_t)i, row)) {
            for (int j = 0; j < MAX31856_CHANNEL_COUNT && j < WITNESS_REC_ZONES; j++)
                out->z[i].coupling[j] = (j != i && isfinite(row[j]) && row[j] > 0.0f) ? row[j] : NAN;
        }
    }
    return true;
}

bool profile_executor_get_running_profile(profile_t *out, uint8_t expect_profile_id)
{
    if (!out || s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    /* Live editing is allowed RUNNING, PAUSED and FAULTED (profile_executor_live_status_t.active). */
    const bool ok = (s_exec.state == PROFILE_EXEC_RUNNING || s_exec.state == PROFILE_EXEC_PAUSED || s_exec.state == PROFILE_EXEC_FAULTED) &&
                    !s_exec.at_run && s_exec.profile_id == expect_profile_id;
    if (ok) *out = s_exec.profile;
    xSemaphoreGive(s_exec.lock);
    return ok;
}

void profile_executor_get_live_status(profile_executor_live_status_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));

    if (s_exec.lock == NULL) {
        LOG_PRESTART_ONCE(
            "profile_executor_get_live_status() called before profile_executor_start() -- reporting inactive");
        return;
    }

    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    out->active = (s_exec.state == PROFILE_EXEC_RUNNING || s_exec.state == PROFILE_EXEC_PAUSED ||
                   s_exec.state == PROFILE_EXEC_FAULTED);
    if (out->active) {
        out->profile_id = s_exec.profile_id;
        out->segment_index = s_exec.segment_index;
    }
    out->has_refusal = s_exec.live_edit_last_refusal.valid;
    if (out->has_refusal) {
        out->refusal_generation = s_exec.live_edit_last_refusal.generation;
        out->refusal_result = (int)s_exec.live_edit_last_refusal.result;
        strncpy(out->refusal_err_msg, s_exec.live_edit_last_refusal.err_msg, sizeof(out->refusal_err_msg) - 1);
    }
    xSemaphoreGive(s_exec.lock);
}

bool profile_executor_zone_is_active(uint8_t zone_index)
{
    if (zone_index >= MAX31856_CHANNEL_COUNT) {
        return false;
    }
    /* See profile_executor_run()'s guard comment above. */
    if (s_exec.lock == NULL) {
        LOG_PRESTART_ONCE("profile_executor_zone_is_active() called before profile_executor_start() -- refused");
        return false;
    }
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    bool active = (s_exec.state == PROFILE_EXEC_RUNNING || s_exec.state == PROFILE_EXEC_PAUSED) &&
                  (s_exec.profile.zone_mask & (1u << zone_index)) != 0;
    xSemaphoreGive(s_exec.lock);
    return active;
}

uint8_t profile_executor_aux_claim_mask(void)
{
    if (s_exec.lock == NULL) {
        return 0;
    }
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    uint8_t mask = s_exec.aux_claim_mask;
    xSemaphoreGive(s_exec.lock);
    return mask;
}

bool profile_executor_get_active_id(uint8_t *out_id)
{
    /* Narrow sibling of profile_executor_get_status() for callers that only
     * need "is a profile running/paused, and which one" -- e.g. the
     * benchproto PROFILES_CMD_DELETE handler in uart_bridge_ext_control.c,
     * which runs on bx_flash_worker's task stack (3792 B ceiling, zero
     * headroom on clean main). profile_exec_status_t is large enough that a
     * single stack-local instance of it there was itself the regression
     * (see git history); this avoids materializing that struct at all. Same
     * locking discipline as profile_executor_zone_is_active() just above:
     * no producer call under the lock, pure field reads only. */
    if (out_id) {
        *out_id = 0;
    }
    if (s_exec.lock == NULL) {
        LOG_PRESTART_ONCE("profile_executor_get_active_id() called before profile_executor_start() -- reporting idle");
        return false;
    }
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    bool active = (s_exec.state == PROFILE_EXEC_RUNNING || s_exec.state == PROFILE_EXEC_PAUSED);
    uint8_t id = s_exec.profile_id;
    xSemaphoreGive(s_exec.lock);
    if (active && out_id) {
        *out_id = id;
    }
    return active;
}

bool profile_executor_state_is_running_or_paused(void)
{
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool active = s_exec.state == PROFILE_EXEC_RUNNING || s_exec.state == PROFILE_EXEC_PAUSED;
    xSemaphoreGive(s_exec.lock);
    return active;
}

bool profile_executor_state_is_faulted(void)
{
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool faulted = s_exec.state == PROFILE_EXEC_FAULTED;
    xSemaphoreGive(s_exec.lock);
    return faulted;
}

size_t profile_executor_get_firing_history(uint8_t profile_id, profile_firing_run_record_t *out,
                                            size_t max_entries)
{
    if (!out || max_entries == 0) {
        return 0;
    }
    /* NVS-only, no s_exec/lock -- see firing_stats_load()'s own doc comment.
     * Safe from any task/state, including before profile_executor_start(). */
    /* HEAP, not the stack (2026-09-08 panic, docs/audits/firing_history_
     * stack_overflow_2026-09-08.md): profile_firing_history_blob_t is 1364 B
     * and this function is called from firing_history_get_handler() on the
     * 8192 B httpd_worker stack, which was measured with 632-468 B free.
     * This frame plus firing_stats_load()'s / firing_stats_cfg_fs_resolve()'s
     * / _load_raw()'s own copies of the same blob summed to 6544 B of
     * statically-measured depth and overflowed the stack, smashing the TCB
     * (garbled exc_task, nonsense PC) on every GET /api/firing_history.
     * Internal DRAM, not PSRAM: firing_stats_load() reaches NVS/flash. */
    profile_firing_history_blob_t *blob =
        heap_caps_malloc(sizeof(*blob), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (blob == NULL) {
        ESP_LOGE(PE_TAG, "profile_executor_get_firing_history(%u): malloc(%u) failed -- reporting no history",
                 (unsigned)profile_id, (unsigned)sizeof(*blob));
        return 0;
    }
    if (!firing_stats_load(profile_id, blob)) {
        free(blob);
        return 0;
    }
    size_t n = blob->count;
    if (n > PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH) n = PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH; /* corrupt-blob guard */
    if (n > max_entries) n = max_entries;
    memcpy(out, blob->runs, n * sizeof(blob->runs[0])); /* runs[0] = newest, matches this function's contract */
    free(blob);
    return n;
}

uint32_t profile_executor_last_run_started_unix_s(uint8_t profile_id)
{
    /* RAM cache first (profile_executor_firing_stats.c's "last-run-started
     * RAM cache" section) -- GET /api/profiles calls this once per profile
     * id (PROFILES_MAX_COUNT + g_builtin_profile_count times per request),
     * and this used to mean a full firing_stats_load() NVS read every single
     * time, for every id, on every request. A hit here touches no NVS at
     * all; a miss falls through to the exact lookup this function always
     * did, then fills the cache so the NEXT request for this id is a hit. */
    uint32_t cached;
    if (firing_stats_cache_lookup(profile_id, &cached)) {
        return cached;
    }
    uint32_t started_unix_s = 0;
    /* L12: the newest run that has a date: an undated newer run (the clock was not set) does not hide the date of an older one. HEAP, as firing_stats_load()'s other callers. */
    profile_firing_history_blob_t *blob = heap_caps_malloc(sizeof(*blob), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (blob != NULL) {
        if (firing_stats_load(profile_id, blob)) {
            started_unix_s = firing_stats_newest_dated_start(blob);
        }
        free(blob);
    }
    firing_stats_cache_store(profile_id, started_unix_s);
    return started_unix_s;
}

size_t profile_executor_get_history_count(void)
{
    /* See profile_executor_run()'s guard comment above. */
    if (s_exec.lock == NULL) {
        LOG_PRESTART_ONCE("profile_executor_get_history_count() called before profile_executor_start() -- refused");
        return 0;
    }
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    size_t count = s_exec.history_count;
    xSemaphoreGive(s_exec.lock);
    return count;
}

size_t profile_executor_get_history(profile_history_entry_t *out, size_t start_index, size_t max_entries)
{
    if (!out || max_entries == 0) {
        return 0;
    }
    /* See profile_executor_run()'s guard comment above. */
    if (s_exec.lock == NULL) {
        LOG_PRESTART_ONCE("profile_executor_get_history() called before profile_executor_start() -- refused");
        return 0;
    }
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    /* history_count only ever increments when s_exec.history is non-NULL
     * (profile_executor.c's sample site checks first), so this NULL check
     * is defensive, not load-bearing -- but a PSRAM allocation failure
     * (history_buf_ensure_alloc()) is exactly the case where being wrong
     * about that would deref NULL. */
    if (s_exec.history == NULL || start_index >= s_exec.history_count) {
        xSemaphoreGive(s_exec.lock);
        return 0;
    }
    size_t count = s_exec.history_count - start_index;
    if (count > max_entries) {
        count = max_entries;
    }
    /* Oldest-first: history_head is the next WRITE slot, so the oldest
     * valid entry (once the buffer has wrapped) is exactly history_head;
     * before it wraps, the oldest is index 0. start_index is relative to
     * that chronological ordering, not the raw array index. */
    uint16_t oldest = (s_exec.history_count < HISTORY_MAX_SAMPLES) ? 0 : s_exec.history_head;
    for (size_t i = 0; i < count; i++) {
        uint16_t idx = (uint16_t)((oldest + start_index + i) % HISTORY_MAX_SAMPLES);
        history_unpack(&s_exec.history[idx], &out[i]);
    }
    xSemaphoreGive(s_exec.lock);
    return count;
}

typedef struct {
    size_t oldest;
} history_search_ctx_t;

static uint32_t history_elapsed_at(const void *ctx, size_t index)
{
    const history_search_ctx_t *c = (const history_search_ctx_t *)ctx;
    profile_history_entry_t e;
    history_unpack(&s_exec.history[(c->oldest + index) % HISTORY_MAX_SAMPLES], &e);
    return e.elapsed_s;
}

size_t profile_executor_history_sample_actual(uint8_t zone, const float *t_s, size_t n, float tol_s, float *out_c)
{
    if (!out_c) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        out_c[i] = NAN;
    }
    if (!t_s || zone >= MAX31856_CHANNEL_COUNT || s_exec.lock == NULL) {
        return 0;
    }
    size_t found = 0;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    if (s_exec.history != NULL && s_exec.history_count > 0) {
        history_search_ctx_t ctx = { .oldest = (s_exec.history_count < HISTORY_MAX_SAMPLES) ? 0u : s_exec.history_head };
        for (size_t i = 0; i < n; i++) {
            size_t idx;
            if (profile_history_find_nearest(s_exec.history_count, history_elapsed_at, &ctx, t_s[i], tol_s, &idx)) {
                profile_history_entry_t e;
                history_unpack(&s_exec.history[(ctx.oldest + idx) % HISTORY_MAX_SAMPLES], &e);
                out_c[i] = e.actual_c[zone];
                if (!isnan(out_c[i])) {
                    found++;
                }
            }
        }
    }
    xSemaphoreGive(s_exec.lock);
    return found;
}

/* ---- LCDIDLE: the whole-firing kiln temperature log (kiln_temp_log.h) ------------------------------------------- */

uint32_t profile_executor_mono_s(void)
{
    return (uint32_t)(xTaskGetTickCount() / configTICK_RATE_HZ);
}

bool profile_executor_kiln_log_view(profile_kiln_log_view_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (s_exec.lock == NULL) return false;
    uint32_t now_s = profile_executor_mono_s();
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const ktl_t *k = &s_exec.klog;
    out->valid = k->valid && k->count > 0u;
    out->firing = (k->kind == KTL_FIRING);
    out->closed = k->closed;
    out->start_s = k->start_s;
    out->interval_s = k->interval_s;
    uint32_t end_off = (now_s > k->start_s) ? now_s - k->start_s : 0u;
    /* The newest slot is the last one the log has; "now" never reaches past it, so the newest bucket is never blank while the next sample is
     * still owed (L3). */
    if (k->count > 0u && end_off >= k->count * k->interval_s) end_off = k->count * k->interval_s - 1u;
    out->end_off_s = k->closed ? ktl_covered_s(k) : end_off;
    xSemaphoreGive(s_exec.lock);
    return out->valid;
}

size_t profile_executor_kiln_log_sample(const float *off_s, size_t n, float *out_temp_c, float *out_set_c)
{
    if (!out_temp_c || !out_set_c) return 0;
    for (size_t i = 0; i < n; i++) { out_temp_c[i] = NAN; out_set_c[i] = NAN; }
    if (!off_s || s_exec.lock == NULL) return 0;
    size_t found = 0;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    for (size_t i = 0; i < n; i++) {
        out_temp_c[i] = ktl_temp_at(&s_exec.klog, off_s[i]);
        out_set_c[i] = ktl_set_at(&s_exec.klog, off_s[i]);
        if (!isnan(out_temp_c[i])) found++;
    }
    xSemaphoreGive(s_exec.lock);
    return found;
}

/* LCDIDLE: the whole-firing kiln temperature log (kiln_temp_log.h), fed by the executor task once a tick, outside s_exec.lock.
 *
 * Epochs: the log starts as a LIVE epoch (the kiln average since the restart). A FIRING epoch is started by profile_executor_run() itself, under
 * the lock, in the step that makes the run RUNNING (so a refused start never clears it and the feeder can never see a half-started run): a normal
 * firing and an all-zones autotune (one executor run per session) both come through there, and the relay phase after it (executor IDLE, relays
 * heating) stays on the same epoch. The only start made here is a single-zone or relay autotune engine run, which has no executor run: its
 * rising edge starts a FIRING epoch. After the run ends a FIRING epoch keeps following the cooling and closes for good below 60 C.
 *
 * Sampling: every 30 s, at every interval, from the snapshot the control tick already read (thermo_channels_read in executor_task_entry, or the
 * one read it makes for this feed when it needed none): this function never reads the bus. The mean is over the run's active, non-faulted zones
 * (the mask is kept for the cooling after the run; no run yet, or no mask: every configured zone), calibrated, never counting an invalid reading
 * as 0; a mask with no valid zone is a GAP (never a step to another set of zones). The setpoint is stored only while RUNNING or PAUSED. */
static bool s_klog_prev_engine; /* executor task only */
static bool s_klog_prev_live;   /* executor task only: a run was live at the previous feed_due (M1: the first tick after it still collects the guard codes) */

static bool klog_run_live_locked(void)
{
    return s_exec.state == PROFILE_EXEC_RUNNING || s_exec.state == PROFILE_EXEC_PAUSED;
}

bool kiln_log_feed_due(void)
{
    if (s_exec.lock == NULL) return false;
    const uint32_t now_s = profile_executor_mono_s();
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    if (s_exec.klog.temp_dc == NULL) ktl_init_rows(&s_exec.klog, s_exec.klog_temp, s_exec.klog_set, s_exec.klog_row); /* a harness that built s_exec without profile_executor_start() */
    const bool engine = autotune_engine_is_active(); /* s_exec.lock -> s_at.lock is the allowed order */
    const bool at_active = s_exec.at_run && (s_exec.at_board_lock || klog_run_live_locked());
    if (!s_exec.klog.valid) {
        ktl_start(&s_exec.klog, now_s, KTL_LIVE);
        s_exec.klog_mask = 0;
        s_exec.klog_rows_mask = 0;
        s_exec.klog_live_c = NAN;
        memset(&s_exec.klog_acc, 0, sizeof(s_exec.klog_acc));
    } else if (engine && !s_klog_prev_engine && !at_active && !klog_run_live_locked() && !autotune_engine_allzones_active()) {
        /* M5: a single-zone or relay autotune runs with the executor IDLE and no executor run of its own (an all-zones one has, and
         * profile_executor_run() starts the epoch for it) */
        ktl_start(&s_exec.klog, now_s, KTL_FIRING);
        s_exec.klog_mask = 0;
        s_exec.klog_rows_mask = 0;
        s_exec.klog_live_c = NAN;
        memset(&s_exec.klog_acc, 0, sizeof(s_exec.klog_acc));
    }
    s_klog_prev_engine = engine;
    /* WEBGRAPH-C: the per-slot duty is a MEAN over the slot, so every executor tick adds its zone duties here (a few float adds under the lock
     * already held; no bus read) and the 30 s feed takes the mean. Only a live run drives a duty; a monitor-only zone has none. */
    const bool run_live_now = klog_run_live_locked();
    if (run_live_now || s_klog_prev_live) {
        /* M1: a trip that ends the firing sets the reason and moves the state to FAULTED inside one locked tick, so the guard code is only
         * visible on the first tick after the live run: that tick still copies the zones' nonzero reasons (once), and adds no duty. */
        for (uint8_t zi = 0; zi < KTL_ZONES; zi++) {
            const zone_runtime_t *az = &s_exec.zones[zi];
            if (!az->active || az->monitor_only) continue;
            if (run_live_now) {
                s_exec.klog_acc.dsum[zi] += isfinite(az->duty) ? az->duty : 0.0f;
                if (s_exec.klog_acc.dn[zi] < UINT16_MAX) s_exec.klog_acc.dn[zi]++;
            }
            if (az->guard_state.reason != 0) s_exec.klog_acc.g[zi] = (uint8_t)az->guard_state.reason;
        }
    }
    s_klog_prev_live = run_live_now;
    const bool due = ktl_due(&s_exec.klog, now_s);
    xSemaphoreGive(s_exec.lock);
    return due;
}

void kiln_log_feed(const ThermoChannelSnapshot *snap)
{
    if (s_exec.lock == NULL || snap == NULL) return;
    const uint32_t now_s = profile_executor_mono_s();
    uint8_t mask, rows_mask;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    if (klog_run_live_locked()) { /* this run's zones, minus the ones that dropped out of it */
        mask = KLOG_MASK_SET;
        rows_mask = KLOG_MASK_SET;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (s_exec.zones[zi].active) rows_mask |= (uint8_t)(1u << zi);
            if (s_exec.zones[zi].active && !s_exec.zones[zi].faulted) mask |= (uint8_t)(1u << zi);
        }
        s_exec.klog_mask = mask;
        s_exec.klog_rows_mask = (uint8_t)(rows_mask & ~KLOG_MASK_SET);
    } else {
        mask = s_exec.klog_mask; /* the cooling keeps the run's zones */
        rows_mask = (mask & KLOG_MASK_SET) != 0u ? (uint8_t)(KLOG_MASK_SET | s_exec.klog_rows_mask) : 0u;
    }
    xSemaphoreGive(s_exec.lock);

    _Static_assert(KTL_ZONES == MAX31856_CHANNEL_COUNT, "kiln log rows hold every executor zone");
    float zc[KTL_ZONES];
    uint8_t zmask_row = 0;
    for (uint8_t zi = 0; zi < KTL_ZONES; zi++) zc[zi] = NAN;
    float sum = 0.0f;
    uint8_t nvalid = 0;
    size_t nz = zones_config_get_thermo_count();
    if (nz > MAX31856_CHANNEL_COUNT) nz = MAX31856_CHANNEL_COUNT;
    for (uint8_t zi = 0; zi < nz; zi++) {
        const bool in_mean = ((mask & KLOG_MASK_SET) == 0u) || (mask & (uint8_t)(1u << zi)) != 0u;
        const bool in_rows = ((rows_mask & KLOG_MASK_SET) == 0u) || (rows_mask & (uint8_t)(1u << zi)) != 0u;
        if (!in_mean && !in_rows) continue;
        uint8_t tmask = 0;
        zones_config_get_thermo_mask(zi, &tmask);
        bool valid = false;
        float combined = thermo_combine(snap->raw_c, snap->ok, THERMO_SNAPSHOT_CHANNELS, tmask, &valid);
        float cal_c = valid ? zones_config_apply_cal(zi, combined) : NAN;
        if (in_rows) { /* L3: a faulted zone with a good thermocouple keeps its curve; only the kiln mean leaves it out */
            zmask_row |= (uint8_t)(1u << zi);
            if (valid && isfinite(cal_c)) zc[zi] = cal_c;
        }
        if (in_mean && valid && isfinite(cal_c)) { sum += cal_c; nvalid++; }
    }
    const float mean_c = (nvalid > 0) ? sum / (float)nvalid : NAN;

    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const bool run_live = klog_run_live_locked(); /* re-read under the lock: a run that started or ended since */
    const bool at_active = s_exec.at_run && (s_exec.at_board_lock || run_live);
    const bool run_active = run_live || at_active || s_klog_prev_engine;
    s_exec.klog_live_c = mean_c;
    if (ktl_due(&s_exec.klog, now_s)) {
        const float set_c = run_live ? s_exec.target_c : NAN;
        /* WEBGRAPH-C: the row of this sample. Phase: firing / autotune (executor run, or an engine-only run) / relay check (the all-zones
         * autotune's board lock after its executor run ended) / cooling (a FIRING epoch with nothing running) / idle (the live epoch). */
        ktl_row_t row;
        ktl_row_clear(&row);
        row.zmask = zmask_row;
        row.phase = (s_exec.klog.kind != KTL_FIRING) ? KTL_PH_IDLE
                  : run_live ? (s_exec.at_run ? KTL_PH_AUTOTUNE : KTL_PH_FIRING)
                  : at_active ? KTL_PH_RELAY_CHECK
                  : s_klog_prev_engine ? KTL_PH_AUTOTUNE : KTL_PH_COOLING;
        for (uint8_t zi = 0; zi < KTL_ZONES; zi++) {
            row.z_dc[zi] = ktl_pack(zc[zi]);
            if (s_exec.klog_acc.dn[zi] > 0u && row.phase != KTL_PH_COOLING) { /* L1: a cooling row has no duty (the mean covers only the ticks before the stop) */
                float pct = s_exec.klog_acc.dsum[zi] / (float)s_exec.klog_acc.dn[zi] * 100.0f;
                if (pct < 0.0f) pct = 0.0f;
                if (pct > 100.0f) pct = 100.0f;
                row.duty[zi] = (uint8_t)(pct + 0.5f);
                row.w[zi] = 1u;
            }
            row.guard[zi] = s_exec.klog_acc.g[zi];
        }
        memset(&s_exec.klog_acc, 0, sizeof(s_exec.klog_acc));
        ktl_push_row(&s_exec.klog, now_s, mean_c, set_c, &row);
        ktl_note_cooling(&s_exec.klog, run_active, mean_c);
    }
    xSemaphoreGive(s_exec.lock);
}

/* WEBGRAPH-C: a copy of the whole log for GET /api/history.csv?whole=1. Under s_exec.lock it is one memcpy of count slots (at most 720 * 22 B =
 * 15.8 KB, PSRAM to PSRAM: well under 1 ms), so the lock time is bounded and the caller formats from the copy. */
bool profile_executor_kiln_log_snapshot(ktl_snapshot_t *out)
{
    if (!out) return false;
    memset(out, 0, offsetof(ktl_snapshot_t, temp_dc));
    if (s_exec.lock == NULL) return false;
    const uint32_t now_s = profile_executor_mono_s();
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    ktl_snapshot(&s_exec.klog, now_s, out);
    xSemaphoreGive(s_exec.lock);
    return out->valid;
}

float profile_executor_kiln_log_live_c(void)
{
    if (s_exec.lock == NULL) return NAN;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    const float v = s_exec.klog.valid ? s_exec.klog_live_c : NAN;
    xSemaphoreGive(s_exec.lock);
    return v;
}

/* WP-WZ: run-summary of the weak-zone release (profile_executor_weak_release.h). A narrow accessor instead of new fields
 * in profile_exec_status_t (its size is cited by many stack-budget comments and a static assert). Per run. */
void profile_executor_get_weak_release(profile_exec_weak_release_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->zone = -1;
    out->e = NAN;
    out->s = NAN;
    if (s_exec.lock != NULL) xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    out->hold_heat_end_s = s_exec.hh_end_s;
    out->exec_state = (uint8_t)s_exec.state;
    out->lb_deferred = s_exec.lb_deferred_run;
    out->lb_wait = s_exec.lb_seg != 0u && s_exec.state == PROFILE_EXEC_RUNNING && (leadback_waiting() || (!s_exec.dwelling && !exec_guard_sp_cooling(&s_exec, &s_exec.zones[0]))); /* L5: waiting (the same test as the executor's), or climbing in a ramp; not a timed hold, not a cool */
    out->lb_zone = s_exec.lb_zone;
    out->held_s = s_exec.wzr.released ? s_exec.wzr.rel_held_s : s_exec.wzr.held_s;
    if (s_exec.wzr.released) {
        out->mask = s_exec.wzr.rel_mask;
        if (s_exec.wzr.reason == WZR_PLATEAU_END || s_exec.wzr.reason == WZR_TCLOST_END) out->mask = s_exec.wzr.last_mask; /* TCTWO-ALONE: the lost zones */ /* NOCTHOT M3: a plateau end's mask = the zones whose elements are to be checked (one zone, or every driving zone when no current sensor says which), not the weak-zone releases */
        out->reason = (uint8_t)s_exec.wzr.reason;
        out->e = s_exec.wzr.rel_e;
        out->s = s_exec.wzr.rel_s;
        for (uint8_t zi = 0; zi < 3u; zi++) { out->short_c[zi] = s_exec.wzr.short_c[zi]; out->held_min_z[zi] = s_exec.wzr.held_min_z[zi]; }
        if ((s_exec.wzr.reason == WZR_PLATEAU_END || s_exec.wzr.reason == WZR_HEATWORK_END || s_exec.wzr.reason == WZR_OVERFIRE_END || s_exec.wzr.reason == WZR_SLOW_END || s_exec.wzr.reason == WZR_TCLOST_END) && s_exec.wzr.end_z1 != 0u) out->zone = (int8_t)(s_exec.wzr.end_z1 - 1u); /* NOCTHOT M1: the zone that tripped (its reading is e), not the lowest bit of the widened check mask */
        else for (uint8_t zi = 0; zi < 8u; zi++) {
            if (s_exec.wzr.last_mask & (1u << zi)) {
                out->zone = (int8_t)zi; /* lowest zone of the LATEST release (reason, E, S, held describe it); the mask names every released zone */
                break;
            }
        }
    }
    if (s_exec.lock != NULL) xSemaphoreGive(s_exec.lock);
}
