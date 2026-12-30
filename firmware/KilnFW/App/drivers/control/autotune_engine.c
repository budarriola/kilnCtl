#include "autotune_engine_internal.h"
#include "unit_pref.h"
#include "backup_restore_state.h" /* backup_import_restore_in_flight() -- 2026-09-28
                                    * A4 review follow-up A */
#include "heat_enable.h"
#include "zones_thermo_mask.h" /* A2: J7 peer-zone identity fill */
#include "own_tc_start_gate.h" /* AT-24: autotune is a new firing */
#include "danger_mode.h" /* danger_mode_blocks_start(): LCD review R1/R2 */

#include "esp_attr.h" /* EXT_RAM_BSS_ATTR -- see s_at's definition below */

/* Task/lifecycle, the shared tick state machine, run setup and the plain
 * lifecycle/status API. See autotune_engine_internal.h's top comment for the
 * full five-way split this file is one piece of. */

const char *AT_TAG = "autotune_engine";

/* Moved off internal DRAM to PSRAM 2026-09-06 (DRAM_PSRAM_PLAN.md's
 * ranked-consumer table): 10428 B, second-largest single static after
 * kiln_cfg_store.c's s_store. Safe to move -- unlike s_store, nothing in
 * this file or its four siblings (autotune_engine_guard.c,
 * autotune_engine_relay.c, autotune_engine_step_identify.c,
 * autotune_engine_coupling.c) passes &s_at or a field of it as an
 * nvs_get_blob()/nvs_set_blob() buffer; the one NVS write reachable from
 * this engine (autotune_finalize_fit() -> zones_config_set_coupling_cell())
 * already reads s_at.model/s_at.coupling into locals and persists through
 * the flash worker (see autotune_engine_step_identify.c's 2026-08-31 PANIC
 * FIX comment) rather than handing NVS a pointer into this struct. Still a
 * plain global (not heap_caps_malloc'd), so every extern s_at_t s_at;
 * reference in the other four files needs no change. */
EXT_RAM_BSS_ATTR s_at_t s_at;

/* "A test is in progress" -- the one definition of it. There are four running
 * states across two methods now, and every place that used to spell out
 * "SETTLING || STEPPING" (relay authority, mutual exclusion with
 * profile_executor, the tick's own early-out, the abort paths) has to agree
 * about all four or the engine can end up driving relays in a state the rest
 * of the firmware believes is idle. */
/* Portable always-inline for the two start-check bodies below (cl.exe hard-fails on GCC's __attribute__ syntax). */
#if defined(_MSC_VER)
#define AUTOTUNE_ENGINE_ALWAYS_INLINE inline
#else
#define AUTOTUNE_ENGINE_ALWAYS_INLINE inline __attribute__((always_inline))
#endif

static bool autotune_engine_tick_under_lock(void);

/* One iteration of task_entry() after its delay (a function of its own so a host test drives the real idle backstop). */
static void autotune_engine_task_step(void)
{
    /* E3k: an all-zones run is driven here with NO engine lock held (executor calls, fits). It is the only run there is. */
    if (autotune_az_task_tick()) {
        return;
    }

    if (autotune_engine_tick_under_lock()) {
        /* Backstop, same shape and reasoning as profile_executor.c's in its own not-RUNNING branch: a state that is
         * not running must not be holding the safety processor's permission to heat, whether or not the transition
         * that got here remembered to release it. Sends at most one frame -- heat_enable_release() only puts anything
         * on the wire on the last-claimant edge. Outside s_at.lock (2026-09-15 review of 059a896e, MEDIUM-4). */
        heat_enable_release_backstop(HEAT_ENABLE_CLAIMANT_AUTOTUNE);
    }
}

static void task_entry(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(AUTOTUNE_ENGINE_TICK_MS));
        autotune_engine_task_step();
    }
}

/* One tick of task_entry() from taking s_at.lock onward: the boot restore of a persisted all-zones result and the definitive
 * running check. Returns true when the engine was not running. Split out of task_entry() so host tests drive the real ordering. */
static bool autotune_engine_tick_under_lock(void)
{
    az_persist_restore_tick(); /* the one boot restore of a persisted all-zones result, once the zones config is final (no lock held); it asks kiln_cfg_swap_is_pending() at most every 5 s while a swap journal stays open */
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    const bool not_running = !state_is_running(s_at.state);
    xSemaphoreGive(s_at.lock);
    return not_running;
}

esp_err_t autotune_engine_start(kiln_io_t *io_or_null, MAX31856BusClass *thermo_bus_or_null,
                                SafetyLinkClass *safety_or_null)
{
    memset(&s_at, 0, sizeof(s_at));
    s_at.az_t_stated_c = NAN;
    s_at.io = io_or_null;
    s_at.thermo_bus = thermo_bus_or_null;
    s_at.safety = safety_or_null;
    s_at.state = AUTOTUNE_ENGINE_IDLE;

    s_at.lock = xSemaphoreCreateMutex();
    if (!s_at.lock) {
        return ESP_ERR_NO_MEM;
    }

    /* Same priority as profile_executor's control task (5) -- the two never
     * run their control logic simultaneously (mutual exclusion in
     * the all-zones run/profile_executor_run()), so there's no
     * starvation concern between them; both still sit below the link-loss
     * watchdog (6). */
    /* 2026-08-22: PSRAM stack -- audited against uart_bridge_ext.c's
     * cache-disable hazard (see that file's boot-time comment). At the time
     * of this audit task_entry() never touched flash/NVS itself
     * (the former one-zone accept's zones_http writes run on whichever task
     * calls it, not this one) and reached hardware only through
     * thermo_owner_task/kiln_io_owner_task's queues (owner tasks keep their
     * own internal stacks; the caller-owned result struct they write into
     * being in PSRAM is a plain memory store, not a DMA target). Safe to
     * move off internal SRAM, which several other tasks are contending for
     * during the WiFi-driver boot-time buffer storm that same comment
     * documents.
     *
     * 2026-08-31 UPDATE -- that "never touches flash/NVS" premise broke:
     * autotune_finalize_fit() gained a direct NVS-writing call this session
     * (zones_config_set_coupling_cell(), to persist a step test's measured
     * cross-zone coupling) and it panicked the board on hardware the first
     * time it ran for real -- see autotune_finalize_fit()'s own comment for the
     * coredump. Fixed there by routing that write through bx_flash_worker
     * (uart_bridge_ext_run_on_flash_worker()) rather than moving this task's
     * stack back to internal SRAM, which would reopen the WiFi-driver
     * internal-DRAM race this comment's first half describes. This task's
     * stack stays in PSRAM; task_entry() itself must still never call
     * anything that reaches flash/NVS directly -- route it through the
     * worker instead, same as autotune_finalize_fit() now does. */
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(task_entry, "autotune_engine", 5632, NULL, 5, &s_at.task,
                                                    tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        vSemaphoreDelete(s_at.lock);
        s_at.lock = NULL;
        return ESP_ERR_NO_MEM;
    }
    /* DRAM_PSRAM_PLAN.md Phase 0 (4.2): registration only, no size change --
     * only reached with a real handle since the failure branch above already
     * returned. 5632 must match the xTaskCreatePinnedToCoreWithCaps() literal (E3k: was 4608)
     * above. */
    stack_margin_register("autotune_engine", &s_at.task, 5632);
    ESP_LOGI(AT_TAG, "autotune engine up -- the all-zones autotune, see autotune_engine.h");
    return ESP_OK;
}

/* E3f: the start refusals that need no zone and claim nothing, shared by begin_run and the all-zones prestart. Reads
 * only; takes no lock. `zone_index` is only for the log line. */
static AUTOTUNE_ENGINE_ALWAYS_INLINE bool prestart_global_impl(uint8_t zone_index, char *err_msg, size_t err_cap)
{
    /* THE READINESS INTERLOCK (owner decision 2026-09-09; readiness_gate.h has
     * the full rationale and the standing "NO OVERRIDE" instruction). Extended
     * to autotune the same day, same owner decision: autotune commands heat
     * through the same relays a firing does, and until this point
     * profile_executor_run() was the only gated entry point -- an unverified
     * E-stop or an unacknowledged crash report blocked a firing but not an
     * autotune run.
     *
     * Placed HERE because this is the single choke point of the all-zones autotune start (autotune_engine_run_all(), reached from
     * POST /api/autotune/start; there is no UART start and no LCD autotune-start button), exactly the way profile_executor_run() is the one
     * choke point for a firing. The next start path added inherits this gate by calling through the same function.
     *
     * Checked FIRST -- before even the s_at.lock == NULL guard below -- for
     * the same two reasons profile_executor_run() checks it first: the answer
     * must not depend on which zone was asked for, and in recovery
     * mode s_at.lock IS NULL, so reaching the gate first means a recovery-mode
     * refusal names recovery mode instead of "autotune engine not started".
     * Nothing here touches s_at, so running before that guard is safe.
     *
     * Slice 2 (docs/SYSTEM_MODE_GATE.md section 3.6): same
     * collect-once-then-check pattern as profile_executor_run() -- runs
     * system_mode_gate_check()'s recovery-mode rule against the same facts
     * before readiness_gate_evaluate(), so the recovery-mode wording matches
     * dashboard_autotune_http.c's HTTP response exactly (retiring
     * App/drivers/http/recovery_start_refusal.h's separate wording) and the
     * benchproto AUTOTUNE path gets it too. */
    {
        readiness_gate_facts_t facts;
        readiness_gate_collect(&facts);

        sys_mode_snapshot_t mode_snap;
        memset(&mode_snap, 0, sizeof(mode_snap));
        mode_snap.recovery_mode = facts.recovery_mode;
        /* 2026-09-28, A4 review follow-up A: same reasoning as
         * profile_executor_run()'s identical check -- a backup restore's
         * commit pass writes the same zone state an autotune start reads. */
        mode_snap.restore_in_flight = backup_import_restore_in_flight();
        mode_snap.danger_mode_active = danger_mode_blocks_start(); /* LCD review R1/R3 */
        if (system_mode_gate_check(SYS_ACTION_START_AUTOTUNE, &mode_snap, err_msg, err_cap)) {
            ESP_LOGW(AT_TAG, "autotune begin_run(zone %u) refused by the system mode gate (recovery mode or restore)",
                     (unsigned)zone_index);
            return false;
        }

        readiness_gate_block_t which = readiness_gate_evaluate(&facts, err_msg, err_cap);
        if (which != READINESS_GATE_OK) {
            ESP_LOGW(AT_TAG, "autotune begin_run(zone %u) refused by the readiness interlock (item %d): %s",
                     (unsigned)zone_index, (int)which, err_msg ? err_msg : "(no message)");
            return false;
        }
    }

    /* Recovery mode (boot_guard.h) deliberately skips autotune_engine_start()
     * -- but other code that DOES still run in that mode can still call into
     * this module's public API. s_at.lock is NULL until
     * autotune_engine_start() creates it, and taking a NULL FreeRTOS mutex
     * asserts (the exact failure profile_executor.c hit on the bench --
     * safety_poll_task -> ... -> xQueueSemaphoreTake() -> "assert failed:
     * (( pxQueue ))" -> panic; see that file for the full backtrace). Every
     * public entry point below tests it first and returns a clean
     * "not running" answer instead of touching s_at at all. This covers the
     * all-zones start, which funnels through here before taking the lock itself. */
    if (s_at.lock == NULL) {
        ESP_LOGW(AT_TAG, "autotune begin_run() called before autotune_engine_start() -- refused");
        if (err_msg) snprintf(err_msg, err_cap, "autotune engine not started");
        return false;
    }

    /* Direction B of the mutual OTA interlock (see profile_executor_run()'s
     * identical check and ota_http.h's doc comment above
     * ota_http_heat_blocked_by_update()): refuse to start the autotune
     * while an update is in progress on either processor. Checked
     * first, before any zone-config/relay-mask state, for the same
     * "cheapest and orthogonal" reasoning ota_interlock_check() documents
     * for its own mutex check. */
    if (ota_http_heat_blocked_by_update(err_msg, err_cap)) {
        return false;
    }

    /* B2 (opus review, 2026-08-27): same reverse interlock as
     * profile_executor.c's identical check -- see
     * zones_current_sweep_is_active()'s doc comment (zones_http.h). Checked
     * here, right after the OTA check above, for the same reasoning. */
    if (zones_current_sweep_is_active()) {
        if (err_msg) {
            snprintf(err_msg, err_cap,
                     "a zone current sweep is running -- autotune cannot run at the same time");
        }
        return false;
    }

    /* Refuse up front if heat is blocked at all -- most importantly a safety
     * link that is down or faulted. Every heat command this engine issues is
     * already gated (see the relay phase's relay_authority_zone_blocked() checks),
     * so a run started this way was never DANGEROUS: the relays simply never
     * closed. It was dishonest, which is its own problem. Observed on the
     * bench: with no safety processor answering, POST /api/autotune/start
     * returned {"ok":true} and the engine sat in "settling" indefinitely,
     * heating nothing and explaining nothing, while the same condition makes
     * a manual relay-ON return a 403 that says exactly what is wrong and
     * makes a profile abort with "safety processor link silent". An autotune
     * that cannot heat should say so at the point the operator asks for it,
     * in the same words. */
    {
        if (relay_authority_start_blocked(s_at.safety, err_msg, err_cap,
                                          "autotune cannot drive the element")) {
            return false;
        }
    }

    /* AT-24 (EA review): autotune is a new firing, so it gets the same own-TC start refusal as
     * profile_executor_run(): the Pico cannot tell a new start from a resume and rides through a
     * faulted own thermocouple for 60..120 s. Fail-open on unknown state (link down is refused above). */
    if (s_at.safety != NULL) {
        safety_link_status_t own_tc_st;
        if (safety_link_get_status(s_at.safety, &own_tc_st) == ESP_OK &&
            own_tc_start_must_refuse(own_tc_st.link_up, own_tc_st.flags, own_tc_st.tc_fault)) {
            if (err_msg) snprintf(err_msg, err_cap, "%s", OWN_TC_START_REFUSAL_MSG);
            return false;
        }
    }

    /* TODO.md 8.2 "Tie it to the guards, not only the UI": same explicit
     * refusal as profile_executor_run() -- must not rely on the relay_mask
     * check below happening to read 0 for a failed-to-load config too. */
    if (!zones_config_is_valid()) {
        if (err_msg) {
            snprintf(err_msg, err_cap,
                     "zone config failed to load or has not been saved -- autotune cannot run until "
                     "zone config loads cleanly (see /settings/zones)");
        }
        return false;
    }
    {
        /* M-C: same rule as a firing start -- a loaded zone-zone relay overlap refuses. */
        char conflict[96];
        if (zones_config_get_live_conflict(conflict, sizeof(conflict))) {
            if (err_msg) {
                snprintf(err_msg, err_cap, "%s; fix on the zones page", conflict);
            }
            return false;
        }
    }
    return true;
}

/* E3f: the per-zone start refusals (relay mask, monitor-only, on/off, no thermocouple, profile on the zone). Reads
 * only; takes no lock and claims nothing. */
static AUTOTUNE_ENGINE_ALWAYS_INLINE bool prestart_zone_impl(uint8_t zone_index, char *err_msg, size_t err_cap)
{
    uint8_t mask = 0;
    if (!zones_config_get_relay_mask(zone_index, &mask) || mask == 0) {
        if (err_msg) snprintf(err_msg, err_cap, "zone has no relay mask configured");
        return false;
    }

    /* Autotune readiness audit (docs/audits/autotune_readiness_2026-09-07.md,
     * item 3): a zone with no thermocouple channel assigned (thermo_mask ==
     * 0) is not caught by any existing prestart check -- zones_config_
     * is_valid() only confirms the config blob loaded, and the relay_mask
     * check above is a completely independent field. Left unchecked, such a
     * zone sails through the start checks and even through
     * check_thermal_readiness_locked()'s SETTLING-phase gate, because that
     * function's own "cannot judge it, so it cannot block the run" degrade
     * path (see its doc comment) skips exactly this zone's own row whenever
     * ok_by_zone[zone_index] is false -- which it always is here, since
     * thermo_combine() over an empty mask can never produce a valid reading.
     * The run then proceeds to STEPPING with actual_valid permanently false,
     * sensor_ok gating every commanded duty to 0.0f (see the thermal_guard_
     * input_t.commanded_duty comment below), and drives nothing for the
     * FULL step-test budget (up to AUTOTUNE_ENGINE_WHOLE_RUN_MAX_DURATION_S,
     * hours) before autotune_finalize_fit() finally refuses the trace as
     * "flat or noise-dominated" -- exactly the wasted-tune shape this refusal
     * exists to prevent cheaply, up front, instead of hours in. Checked here,
     * not only in the tick, for the same "refuse before any heating starts"
     * convention as every other check in this function. */
    /* docs/ON_OFF_ZONE.md sec 1/step 1: refuse an on/off zone BEFORE
     * the thermo_mask check just below, same "refuse before any heating"
     * convention as every other check in this function -- a TC-equipped
     * on/off zone (legal per plan sec 2) must get THIS message, not sail
     * past the thermo_mask check only to fail later on a flat trace that
     * looks identical to a genuinely dead element. An on/off zone is never a
     * heat source (plan sec 1's "one rule governs everything"): autotune has
     * no step response to identify on it at all. */
    if (zone_is_monitor_only(zone_index)) {
        if (err_msg) {
            snprintf(err_msg, err_cap,
                     "zone %u is monitor-only (no heater relay) -- autotune has nothing to drive",
                     (unsigned)zone_index + 1u);
        }
        return false;
    }
    if (zone_is_on_off(zone_index)) {
        if (err_msg) {
            snprintf(err_msg, err_cap,
                     "zone %u is an on/off device, not a heater -- autotune has nothing to identify",
                     (unsigned)zone_index + 1u);
        }
        return false;
    }

    uint8_t tmask = 0;
    if (!zones_config_get_thermo_mask(zone_index, &tmask) || tmask == 0) {
        if (err_msg) {
            snprintf(err_msg, err_cap,
                     "zone %u has no thermocouple channel assigned -- autotune cannot measure a "
                     "response with no sensor to read",
                     (unsigned)zone_index + 1u);
        }
        return false;
    }

    /* TODO.md 6A.5: per-zone, not "any profile anywhere" -- a profile
     * running on a *different* zone no longer blocks autotune here, now
     * that concurrent multi-zone execution exists. Zones must still be
     * autotuned one at a time relative to each OTHER autotune run (this
     * engine is a single global instance, see the already-running check below), and never on a zone a profile is
     * actively driving. */
    if (profile_executor_zone_is_active(zone_index)) {
        if (err_msg) {
            snprintf(err_msg, err_cap, "a profile is running on zone %u -- autotune cannot run on it at "
                                       "the same time",
                     (unsigned)zone_index + 1u);
        }
        return false;
    }
    return true;
}

/* E3f: out-of-line entries for the all-zones prestart (autotune_engine_allzones.c). begin_run uses the inline bodies
 * directly so the shared start path (autotune_start_post_handler, check_httpd_task_stack_budget) keeps its old depth. */
bool autotune_prestart_global_checks(uint8_t zone_index, char *err_msg, size_t err_cap)
{
    return prestart_global_impl(zone_index, err_msg, err_cap);
}

bool autotune_prestart_zone_checks(uint8_t zone_index, char *err_msg, size_t err_cap)
{
    return prestart_zone_impl(zone_index, err_msg, err_cap);
}

/* main_network_http.c, right after kiln_cfg_store_init() (success or failure): the zones config is final for this boot, so the persisted
 * all-zones result may be compared against it (az_persist_restore_tick). Before this call nothing is restored and nothing is erased. */
void autotune_engine_boot_config_ready(bool ok)
{
    if (s_at.lock == NULL) return;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.az_boot_ready = true;
    if (!ok) s_at.az_restore_done = true; /* kiln_cfg_store_init failed: the zones config is not trustworthy, skip the restore and never erase this boot (L3) */
    xSemaphoreGive(s_at.lock);
}

void autotune_engine_get_status(autotune_engine_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    /* See the guard comment of the start checks above. The zeroed struct above
     * already reads as a well-formed IDLE snapshot (AUTOTUNE_ENGINE_IDLE ==
     * 0), so a caller here needs nothing more than "don't touch the NULL
     * lock". */
    if (s_at.lock == NULL) {
        LOG_PRESTART_ONCE("autotune_engine_get_status() called before autotune_engine_start() -- reporting IDLE");
        return;
    }
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    out->state = s_at.state;
    out->method = s_at.method;
    out->scope = s_at.scope;
    out->az_phase = s_at.az_phase;
    out->tau_climb_s = s_at.tau_climb_s;
    out->est_remaining_s = s_at.est_remaining_s;
    out->az_flags = s_at.az_flags;
    out->trace_period_s = s_at.az_trace_period_s ? s_at.az_trace_period_s : (uint16_t)AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
    out->az_t_test_c = s_at.az_t_test_c;
    out->az_t_stated_c = s_at.az_t_stated_c;
    out->az_t_defaulted = s_at.az_t_defaulted;
    out->az_long_warmup = s_at.az_long_warmup;
    out->az_warmup_hold = s_at.az_warmup_hold;
    for (int i = 0; i < 3; i++) {
        out->az_k_i[i] = s_at.az_k_i[i];
        out->az_w_i[i] = s_at.az_w_i[i];
        out->az_kprime_dwell[i] = s_at.az_kprime_dwell[i];
        out->az_l_meas_s[i] = s_at.az_l_meas_s[i];
    }
    out->az_dwell_s = s_at.az_dwell_s;
    out->az_dwell_max_left_s = s_at.az_dwell_max_left_s;
    out->az_relay_need_s = s_at.az_relay_need_s;
    out->az_tuned_mask = s_at.az_tuned_mask;
    out->az_run_gen = s_at.az_run_gen;
    out->az_restored = s_at.az_restored;
    out->az_saved_at_s = s_at.az_saved_at_s;
    out->zone_index = s_at.zone_index;
    out->elapsed_s = s_at.elapsed_s;
    out->sample_count = s_at.trace_count;
    out->actual_c = s_at.actual_c;
    out->actual_valid = s_at.actual_valid;
    out->duty = s_at.duty;
    strncpy(out->abort_reason, s_at.abort_reason, sizeof(out->abort_reason) - 1);
    out->relay_t0_c = (s_at.method == AUTOTUNE_METHOD_RELAY && s_at.relay_t0_captured) ? s_at.relay_t0_c : NAN;
    /* Target mode's own progress, visible in every state (not just DONE) for
     * the same reason the relay fields above are: while probing/identifying
     * this is the only way a caller can show WHICH phase is running and WHY
     * a particular duty was picked, and after an abort probe_k_rough is
     * still meaningful diagnostic context for the abort_reason text. */
    out->target_mode = s_at.target_mode;
    out->probe_phase = s_at.probe_phase;
    out->target_c = s_at.target_c;
    out->probe_k_rough = s_at.probe_k_rough;
    /* Only meaningful once autotune_finalize_fit() has actually run on the
     * identification step (target_mode + a valid model) -- 0 otherwise,
     * same "only meaningful when ..." convention as model/relay below. */
    out->target_achieved_c = s_at.target_achieved_c;
    /* Insurance against a permanently leaked reservation -- see s_at_t's own
     * comment: there is no timeout, so the only way this can ever stay true
     * forever is a bug (a reserve() with no matching release()) or a crash
     * mid-window, and both are reboot-only conditions (this flag lives in
     * s_at, not NVS, so a reboot always clears it). Exposed unconditionally,
     * same convention as the other fields above, so a caller/operator has a
     * way to SEE a leak exists without a JTAG read. */
    out->external_write_reserved = s_at.external_write_reserved;
    out->external_write_reserved_zone = s_at.external_write_reserved_zone;
    /* See autotune_engine_status_t::step_ambient_c's own comment -- exposed
     * unconditionally like target_achieved_c above, not gated to DONE, so a
     * caller can see it was captured even while STEPPING is still running. */
    out->step_ambient_c = s_at.step_ambient_c;
    /* 2026-08-31 fix: this used to gate on state == DONE only, which erases
     * out->model (baseline_c/final_c/raw_rise_c/rise_inf_c/k_gain_c_per_duty
     * etc, all fields fopdt_model_t's own comment calls out as existing
     * specifically to make a rejected fit diagnosable) at the exact moment
     * they are needed most: autotune_finalize_fit()'s (B)/(C0)/(C) refusal paths all
     * populate s_at.model (the removed one-zone FOPDT fit already ran, see
     * autotune_finalize_fit()'s very first call) BEFORE setting state = ABORTED and
     * returning, so the data exists in s_at.model the whole time -- it was
     * only this getter throwing it away on the way out. A real aborted run
     * confirmed this: every diagnostic field read 0.00 even though the abort
     * message's own numbers proved the fit had computed a real, non-zero
     * gain.
     *
     * This does NOT reintroduce the stale-payload bug the run start's
     * full-zero fix (commit 49d979d) exists to prevent: s_at.model is
     * zeroed there at the START of every new run (`s_at.model = (fopdt_
     * model_t){0}`, above), so a fresh run always begins with zeroed
     * diagnostics regardless of this getter. What changes here is only
     * whether THIS run's own diagnostics, once computed, are still handed
     * out after a reject -- exposing them on ABORTED, not clearing them
     * again on the way out, is exactly the "cleared at start, preserved on
     * this run's own reject" distinction the fix needs. relay/proposed_gains/
     * predicted_max_ramp_c_per_hr are included on ABORTED too, for the same
     * reason and because none of them carry stale-run risk either -- they
     * are only ever written by THIS run's own autotune_finalize_fit()/finalize_
     * relay_fit(), never left over from a previous one (the run start
     * zeros s_at.proposed_gains/s_at.relay the same way). */
    if (s_at.state == AUTOTUNE_ENGINE_DONE || s_at.state == AUTOTUNE_ENGINE_ABORTED) {
        out->model = s_at.model;
        out->relay = s_at.relay;
        if (s_at.method == AUTOTUNE_METHOD_RELAY) {
            out->relay_model_ok = s_at.relay_model_ok;
            out->relay_model_needs_confirm = s_at.relay_model_ok && s_at.relay_model_warm;
            memcpy(out->relay_model_note, s_at.relay_model_note, sizeof(out->relay_model_note));
        }
        out->proposed_gains = s_at.proposed_gains;
        out->predicted_max_ramp_c_per_hr = s_at.predicted_max_ramp_c_per_hr;
        out->predicted_max_ramp_ambient_c_per_hr = s_at.predicted_max_ramp_ambient_c_per_hr;
    }
    xSemaphoreGive(s_at.lock);
}

size_t autotune_engine_get_trace(autotune_sample_t *out, size_t start_index, size_t max_entries)
{
    if (!out || max_entries == 0) return 0;
    /* See the guard comment of the start checks above. */
    if (s_at.lock == NULL) {
        LOG_PRESTART_ONCE("autotune_engine_get_trace() called before autotune_engine_start() -- refused");
        return 0;
    }
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    if (start_index >= s_at.trace_count) {
        xSemaphoreGive(s_at.lock);
        return 0;
    }
    size_t count = (size_t)s_at.trace_count - start_index;
    if (count > max_entries) count = max_entries;
    /* Trace is written oldest-first into a flat (non-ring) array during
     * STEPPING -- no modular indexing needed, unlike the history buffer.
     * This is the zone under test's own row; the other zones' rows (TODO.md
     * 6A.5(b)) aren't downloadable as CSV in this pass, only their fitted
     * models via autotune_engine_get_coupling_matrix(). */
    const size_t period = s_at.az_trace_period_s ? s_at.az_trace_period_s : AUTOTUNE_ENGINE_SAMPLE_PERIOD_S; /* E3n: 40 s in an all-zones run */
    for (size_t i = 0; i < count; i++) {
        size_t idx = start_index + i;
        int16_t dc = s_at.zone_trace[s_at.zone_index][idx];
        out[i].t_s = (float)(idx * period);
        out[i].measurement_c = (dc == AUTOTUNE_TRACE_TEMP_INVALID) ? NAN : (float)dc / 10.0f;
    }
    xSemaphoreGive(s_at.lock);
    return count;
}

bool autotune_engine_is_active_unlocked(void)
{
    return s_at.lock != NULL && state_is_running(s_at.state);
}

bool autotune_engine_is_active(void)
{
    /* See the guard comment of the start checks above. */
    if (s_at.lock == NULL) {
        return false;
    }
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    bool active = state_is_running(s_at.state);
    xSemaphoreGive(s_at.lock);
    return active;
}

void autotune_engine_get_hold_times_s(uint32_t *max_left_s, uint32_t *relay_need_s)
{
    /* Display only, called from public handlers (GET /api/profile_exec, the LCD bar) that must never wait for the engine lock (a long fit or an update holds it): read without the lock, like
     * autotune_engine_allzones_active_unlocked(). Two aligned 32-bit words, written by the engine task under the lock; a read that lands between the two writes shows one new and one old value for one poll. */
    uint32_t m = 0u, r = 0u;
    if (s_at.lock != NULL && s_at.state == AUTOTUNE_ENGINE_ALLZONES) m = s_at.az_dwell_max_left_s, r = s_at.az_relay_need_s;
    if (max_left_s != NULL) *max_left_s = m;
    if (relay_need_s != NULL) *relay_need_s = r;
}

bool autotune_engine_get_warmup_hold(void)
{
    return s_at.lock != NULL && s_at.state == AUTOTUNE_ENGINE_ALLZONES && s_at.az_warmup_hold;
}

float autotune_engine_get_test_c(void)
{
    if (s_at.lock == NULL || s_at.state != AUTOTUNE_ENGINE_ALLZONES) return NAN;
    const float v = isfinite(s_at.az_t_test_c) ? s_at.az_t_test_c : s_at.az_t_stated_c;
    return isfinite(v) && v > 0.0f ? v : NAN;
}

float autotune_engine_get_est_remaining_s(void)
{
    if (s_at.lock == NULL) {
        return -1.0f;
    }
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    const bool az = (s_at.state == AUTOTUNE_ENGINE_ALLZONES);
    const float est = s_at.est_remaining_s;
    xSemaphoreGive(s_at.lock);
    if (!az) return -1.0f;
    return (isfinite(est) && est > 0.0f) ? est : 0.0f;
}

bool autotune_engine_is_active_on_zone(uint8_t zone_index)
{
    /* See the guard comment of the start checks above. */
    if (s_at.lock == NULL) {
        return false;
    }
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    /* E3k: an all-zones run claims a zone only from the relay hand-over on (the executor owns it until then); one shared
     * locked helper, */
    bool active = (s_at.state == AUTOTUNE_ENGINE_ALLZONES)
                      ? autotune_az_zone_claimed_locked(zone_index, true)
                      : (state_is_running(s_at.state) && s_at.zone_index == zone_index);
    xSemaphoreGive(s_at.lock);
    return active;
}

void autotune_engine_release_zone_for_external_write(uint8_t zone_index)
{
    if (s_at.lock == NULL) {
        return;
    }
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    if (s_at.external_write_reserved && s_at.external_write_reserved_zone == zone_index) {
        s_at.external_write_reserved = false;
    }
    xSemaphoreGive(s_at.lock);
}
