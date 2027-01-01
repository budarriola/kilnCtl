/* profile_executor_start(): board/hw wiring hookup, plus the pre-run
 * feasibility checks and warm-start plan builder profile_executor_run()
 * calls -- split out of profile_executor.c (2026-09-01, "files over 1500
 * lines should be broken up where it makes sense"). See
 * profile_executor_internal.h's own doc comment for the full multi-way
 * split this is one piece of. */

#include "profile_executor_internal.h"
#include "profile_plan_remaining.h"

#include <math.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/idf_additions.h"

#include "adaptive_tune.h"
#include "autotune_engine.h"
#include "relay_cycles.h"
#include "run_state.h"
#include "stack_margin.h"
#include "startup_faults.h"
#include "zones_config_accessors.h"

_Static_assert(WITNESS_REC_ZONES >= MAX31856_CHANNEL_COUNT, "witness record must hold every executor zone (L5)");

esp_err_t profile_executor_start(kiln_io_t *io_or_null, MAX31856BusClass *thermo_bus_or_null,
                                  SafetyLinkClass *safety_or_null)
{
    memset(&s_exec, 0, sizeof(s_exec));
    ktl_init_rows(&s_exec.klog, s_exec.klog_temp, s_exec.klog_set, s_exec.klog_row); /* LCDIDLE: the always-on kiln temperature log starts empty */
    s_exec.witness_seg = WITNESS_REC_SEG_NONE; /* WP7a: .bss is zero, "no witness segment" is 0xFF */
    witness_rec_reset(&s_exec.witness, false, 0);
    s_exec.io = io_or_null;
    s_exec.thermo_bus = thermo_bus_or_null;
    s_exec.safety = safety_or_null;
    s_exec.state = PROFILE_EXEC_IDLE;
    s_exec.last_tick_tick = xTaskGetTickCount();

    s_exec.lock = xSemaphoreCreateMutex();
    if (!s_exec.lock) {
        ESP_LOGE(PE_TAG, "xSemaphoreCreateMutex failed");
        return ESP_ERR_NO_MEM;
    }

    /* Load (and log) the previous run's breadcrumb before the control task
     * exists, so the WARN banner lands in the boot log ahead of any tick
     * output. Loading is ALL that happens: the executor comes up IDLE with
     * every relay already off, exactly as it did before this record existed,
     * and nothing below consults it. TODO.md 6A.3: no auto-resume, ever.
     * A failure costs the breadcrumb, not the executor -- same non-fatal
     * convention as relay_cycles_init() in main.c. */
    esp_err_t rs_err = run_state_init();
    if (rs_err != ESP_OK) {
        ESP_LOGW(PE_TAG, "run_state_init failed: %s -- no reboot breadcrumb kept this boot",
                 esp_err_to_name(rs_err));
    }

    /* PID_EXPANSION_PLAN.md Phase 7d: loads the per-zone opt-in flags (own
     * NVS namespace, see adaptive_tune.c's top comment) and registers its
     * HTTP endpoints. No init entry point of its own in main.c -- hooked
     * here since profile_executor.c is this feature's owner and this
     * function already runs once, from app_main's task, before the control
     * task exists. */
    adaptive_tune_init();

    /* Priority 5, matching the UART bridge tasks (uart_bridge.c, all 5) --
     * TODO.md 6A.7 calls for "below the link-loss watchdog (6), above the
     * bridge tasks". FreeRTOS priorities are integers with nothing between
     * 5 and 6, so exactly "above the bridge tasks" isn't representable
     * without also renumbering uart_bridge.c's tasks (out of scope here);
     * tying at 5 is the closest achievable approximation, still strictly
     * below link_watchdog_task/UART_PROTOCOL_TASK_PRIORITY (6).
     *
     * 4096: MAX31856_read_all/pid_update_terms/thermal_guard_tick/
     * kiln_io_set_relay_mask/safety_link_set_fault_source all run on this
     * stack, now looped up to MAX31856_CHANNEL_COUNT times per tick. */
    /* PSRAM stack (2026-10-14, docs/audits/AUDIT_INTERNAL_RAM_XIP.md). The
     * 2026-08-22 bench crash that forced this onto an internal stack was a
     * flash write (run_state_note(), relay_cycles_maybe_persist()) from the
     * tick path asserting esp_task_stack_is_sane_cache_disabled() while the
     * cache was frozen. Under CONFIG_SPIRAM_XIP_FROM_PSRAM the cache stays on
     * for flash erase/write (SPI_FLASH_CACHE_NO_DISABLE), so that is gone.
     * What still freezes the cache is mmap (esp_ota_*, esp_image_*,
     * esp_partition_mmap, esp_core_dump_*): nothing reachable from this task
     * calls those (traced 2026-10-14; the only lazy one,
     * dashboard_get_status()'s flash facts, is now primed on app_main).
     * tools/check_psram_task_stacks.ps1 pins this placement. Do not add an
     * mmap-path call under this task without moving it back.
     *
     * 6144 -> 7168 (2026-12-16, owner pre-authorized stack raises): the static walk
     * reports the deepest path at its 3424 B ceiling with only 1500 B honest free and
     * cannot follow indirect calls. PSRAM stack (heap, MALLOC_CAP_SPIRAM), so no
     * .dram0.bss / .dram0.data cost.
     *
     * 4096 -> 6144 (2026-09-24, owner-authorized per CLAUDE.md's 2026-09-21
     * decision: "task stack SIZES may be raised without asking when measured
     * too small"). Evidence: docs/stack_margin_baseline/stack_margin_
     * mid_firing_111b1b6f_20260924T183836Z.json and stack_margin_web_ui_
     * open_111b1b6f_20260924T184140Z.json (fw 111b1b6f) both recorded this
     * task worst-since-boot at 468 B free of 4096 B (11.4%, CRITICAL) during
     * a real bench firing -- check_executor_task_stack_budget.py's own
     * static-plus-overhead model separately puts honest headroom at 940 B/
     * 22.9% (LOW), so the live reading is the tighter of the two and the one
     * that matters: this is a measured-too-small stack, not a code-path
     * regression to fix by moving locals off it (there is no new deep call
     * chain here since the 2026-09-10 fix -- see
     * check_executor_task_stack_budget.py's own CEILING_BYTES history). */
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(executor_task_entry, "profile_executor", 7168, NULL, 5,
                                                    &s_exec.task, tskNO_AFFINITY,
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(PE_TAG, "xTaskCreatePinnedToCoreWithCaps(profile_executor) failed");
        vSemaphoreDelete(s_exec.lock);
        s_exec.lock = NULL;
        return ESP_ERR_NO_MEM;
    }
    /* Opus review round 3, item 5: registered even on the ok==pdPASS-only
     * path (matching every other stack_margin_register() call site in this
     * codebase -- creation failure already returned above, so this line is
     * only ever reached with a real handle). 7168 must match the literal
     * xTaskCreatePinnedToCore() argument two lines up exactly -- see
     * stack_margin.h's own doc comment on why this number is never assumed
     * equal to another task's. */
    stack_margin_register("profile_executor", &s_exec.task, 7168);
    /* Small and independent on purpose -- guard 9 exists precisely because
     * the control task cannot be trusted to notice its own death. Same
     * priority as the control task it's watching.
     *
     * PSRAM stack since 2026-10-14, for the same reason as executor_task_entry()
     * below (XIP keeps the cache on during flash writes). This task persists
     * why on its abort path (run_state_note()); that is a plain NVS write, not
     * an mmap call, so it is safe from a PSRAM stack under XIP.
     *
     * 2560 -> 4096 (DRAM_PSRAM_PLAN.md sec 9, 2026-09-02): the live board's
     * 3.1 baseline measured this task's own worst case at 368 B free of
     * 2560 B (14.4%, "CRITICAL") -- i.e. this task's real stack usage is
     * ~2192 B, not a guess. That is close enough to the edge that guard 9
     * (the thing that is supposed to still be running when other things are
     * not) could plausibly overrun on a code path this pass did not exercise
     * -- watchdog_task_entry() calls run_state_note()/safety_link_get_
     * status()/safety_link_get_fault_sources()/kiln_io_all_relays_off()/
     * io_segs_force_all_off()/guard9_assert_stale_tick_fault()/heat_enable_
     * reconcile(), several of which are themselves multi-frame call chains,
     * against a stack this small. 4096 gives back the same ~1900 B of
     * headroom profile_executor itself runs with (1388 B free of 4096 B,
     * 33.9%, same table) rather than inventing a new number: this is the
     * fix, not just a bigger constant -- the next boot's stack_margin read
     * should confirm the new worst case lands in the same ballpark as
     * profile_executor's own. Unflashed as of this commit -- the board is
     * mid-firing; this needs the same reboot §7's cap raise is waiting on.
     *
     * THE THREE NUMBERS, RECONCILED 2026-09-15 (review of 8813bedd). Three
     * different figures for this one task were in circulation, each true of
     * something different, which together read as a safety argument that was
     * never actually made. They are:
     *
     *   4096 B  -- the DECLARED size: the literal below and its matching
     *              stack_margin_register() literal. This is the allocation.
     *   2496 B  -- the CEILING_BYTES entry in App/test/check_all_task_stack_
     *              budgets.py. This is not a measurement of this task's worst
     *              case; it is a 2026-09-09 baseline capture used as a
     *              regression tripwire, and that capture's run never entered
     *              the deep path below.
     *   1696 B  -- the static checker's computed lower bound, which it
     *              reports as INDETERMINATE, not as a pass. The checker's own
     *              docstring says every modelling limitation makes its number
     *              an UNDER-estimate, and profile_exec_wdt specifically hits
     *              unresolved indirect calls (ESP-IDF's UART driver is
     *              function-pointer dispatched), so the walk stops short of
     *              the deepest chain rather than costing it.
     *
     * THE DEEP PATH IS heat_enable_reconcile() -> send_enable() ->
     * he_flush_release_blocking() -> safety_link_request_enable() ->
     * safety_exchange() -> uart_protocol_send_broadcast() -> ... -- the same
     * chain whose depth on profile_executor's own equally-sized 4096 B stack
     * was the single largest contributor to four recurring stack-smash panics
     * (docs/audits/profile_executor_coredump_2026-09-15.md). It is entered
     * only when a heat-enable request is outstanding AND failed, which is
     * why no high-water-mark capture taken so far has touched it.
     *
     * STATED PLAINLY, BECAUSE IT CANNOT BE SHOWN SAFE: this task's worst-case
     * stack depth is UNMEASURED AND UNBOUNDED BY ANALYSIS. Measuring it needs
     * the deep path driven on real hardware with a high-water-mark read after
     * it; bounding it analytically is not available while the chain ends in
     * indirect calls the checker cannot resolve. Neither has been done. The
     * 4096 B declaration is therefore a HOPE informed by profile_executor's
     * own measured ~2200 B on a shallower path -- not a proof, and the 2496 B
     * tripwire and the 1696 B INDETERMINATE lower bound are not evidence for
     * it either. Do not quote any of the three as "the" number; they answer
     * different questions.
     *
     * NOT CHANGED, deliberately: the 2496 B ceiling is left where it is
     * rather than raised (raising it to make the numbers agree would be
     * exactly the "papering over" its own table comment forbids), and the
     * 4096 B declaration is left where it is rather than lowered toward
     * either smaller figure (neither is an upper bound on anything).
     *
     * THE REAL FIX, follow-up: move the reconcile retry drive off this task
     * entirely, onto safety_poll_task's 8192 B stack -- which already drains
     * release_pending every loop iteration and is where this module's other
     * blocking send already runs. That removes the deep path from guard 9's
     * task instead of arguing about how much of it fits. Not done here: it
     * is a second restructuring on top of this commit's epoch change, and
     * stacking both at once on the heat path is not worth the risk. */
    /* 2026-10-10 safety-link fix batch 2, MED-4: raised 4096 -> 6144 B. F1 made the deep
     * send chain (reconcile -> send_enable -> safety_exchange -> UART) a ROUTINE path here
     * (every mismatched K4, e.g. each benign Pico reboot mid-firing), and the watchdog now
     * also calls profile_executor_pause_with_reason(). Margin on that path was never
     * measured (no bench in this pass), so the stack is sized from the 4 KB figure that
     * produced four stack-smash panics on profile_executor: +2 KB buys >= 512 B of
     * margin under the same worst case. Read the real high-water mark with
     * get_stack_margin after forcing a K4 re-request mid-firing and tighten then. */
    ok = xTaskCreatePinnedToCoreWithCaps(watchdog_task_entry, "profile_exec_wdt", 6144, NULL, 5,
                                         &s_exec.watchdog_task, tskNO_AFFINITY,
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(PE_TAG, "xTaskCreatePinnedToCoreWithCaps(profile_exec_wdt) failed -- guard 9 unavailable this boot");
        startup_fault_note(STARTUP_FAULT_EXEC_WATCHDOG);
    }
    /* Registered unconditionally, ok==pdPASS or not -- stack_margin_register()
     * reads *task_handle_slot fresh at report time (stack_margin.h's own
     * doc comment), so a creation failure just reads back alive=false
     * rather than needing a second branch here. Must match the literal
     * xTaskCreatePinnedToCore() argument two lines up exactly (6144). */
    stack_margin_register("profile_exec_wdt", &s_exec.watchdog_task, 6144);

    ESP_LOGI(PE_TAG, "profile executor up (io_ready=%d, thermo_ready=%d, safety_ready=%d) -- "
                  "NOT YET VERIFIED AGAINST REAL RELAY/THERMOCOUPLE HARDWARE (single- or multi-zone), "
                  "see profile_executor.h",
             io_or_null != NULL, thermo_bus_or_null != NULL && thermo_bus_or_null->initialized,
             safety_or_null != NULL);
    return ESP_OK;
}

/* Guard 5's absolute ceiling, checked BEFORE a firing is allowed to start.
 * TODO.md's 2026-08-27 audit ("Guard 5's absolute ceiling is off by
 * default") found that max_temp_c == 0 means "no ceiling" in
 * thermal_guard.c, so a zone that was never saved through /settings/zones
 * fires with guard 5 permanently a no-op -- every OTHER per-zone threshold
 * in this repo's convention treats 0 as "not configured, substitute a
 * firmware default that still protects" (see zones_http.h's field-by-field
 * doc comments), but max_temp_c is the one field where 0 was instead wired
 * to mean "disabled". That is backwards for the single most dangerous field
 * on the page: a substituted number would have to be invented (there is no
 * physically-meaningful default temperature anywhere in this repo --
 * ZONE_MAX_TEMP_C_MAX is a 2500C INPUT-validation sanity bound mirrored
 * from profiles_http.c's PROFILE_TARGET_C_MAX, not a safe ceiling for an
 * arbitrary owner's kiln), and a wrong invented ceiling either does nothing
 * (too high) or nags a correctly-configured kiln (too low). Refusing
 * instead cannot be silently wrong, matches the ramp-ceiling refusal in
 * profile_executor_run() (same field-is-zero-means-uncommissioned
 * reasoning, same message shape), and matches autotune_engine_run_relay()'s
 * own guard-5 refusal for the identical reason (autotune_engine.c ~line
 * 1164, this task's FILES YOU OWN excludes that file so it is read-only
 * precedent here, not touched). autotune_engine_run() (the step-test path)
 * is the one place in the repo that deliberately tolerates max_temp_c == 0
 * -- see its STEP_TEST_GUARD_HEADROOM_C comment -- because a step test is a
 * short, operator-watched open-loop probe, not an unattended multi-hour
 * firing; that carve-out does not apply here.
 *
 * Pulled out to its own function (rather than left inline in
 * profile_executor_run()) purely so a host test can drive it directly
 * against a profile_t without needing profile_executor_start()'s full
 * FreeRTOS/relay/thermocouple harness -- see
 * test_profile_executor_prestart.c's test_profile_zones_have_ceiling_*.
 *
 * Checked against zones that can actually command heat, not merely against
 * p->zone_mask (2026-08-27, revised after the owner's live board reply:
 * heaters are now physically wired, and a real GET /api/zones read back
 * zone1/zone2 at max_temp_c==0, control_mode==0/OFF, never assigned to any
 * profile that actually drives them -- exactly the case this carve-out
 * exists for). ZONE_CONTROL_MODE_OFF (zones_http.h) "never commands heat" --
 * confirmed by reading heater_output_duty()'s switch in this file, which has
 * no case that can assert a relay for an OFF zone. Guard 5 exists to catch a
 * runaway zone that IS being driven; a zone this profile targets but that
 * cannot physically command a relay has nothing for guard 5 to protect
 * against, so refusing the whole firing over it would be a nuisance refusal
 * of exactly the kind SAFETY_MODEL.md's doctrine warns against, and the
 * fastest way to get this check disabled by whoever hits it. This mirrors
 * profile_executor_run()'s own n_heating_zones logic just below (same
 * "OFF stays a valid per-zone choice" reasoning, same zones_config_get_
 * control_mode() call, same OFF-is-the-safe-fallback-on-read-failure
 * default). Returns false and, if out_missing_zone is non-NULL, the first
 * (lowest-index) offending zone the instant any zone that CAN heat reads
 * max_temp_c == 0; returns true when every zone this profile can actually
 * drive has a real ceiling (including the case where none of them can heat
 * at all -- profile_executor_run()'s separate all-OFF refusal owns that
 * case, not this function). */
bool profile_zones_have_ceiling(const profile_t *p, uint8_t *out_missing_zone)
{
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        if (!(p->zone_mask & (1u << zi))) continue;

        /* OFF, not BANGBANG, as the fallback if the getter fails -- same
         * fail-safe default profile_executor_run()'s n_heating_zones loop
         * uses: "we could not read this zone's control mode" must not be
         * read as "assume it can heat, and gate a real firing on it". */
        zone_control_mode_t mode = ZONE_CONTROL_MODE_OFF;
        zones_config_get_control_mode(zi, &mode);
        if (mode == ZONE_CONTROL_MODE_OFF) continue;

        float max_temp_c = 0.0f, min_temp_c = 0.0f;
        zones_config_get_temp_limits(zi, &max_temp_c, &min_temp_c);
        if (!(max_temp_c > 0.0f)) {
            if (out_missing_zone) *out_missing_zone = zi;
            return false;
        }
    }
    return true;
}

/* ---- Warm-start (PROFILES.md "Warm-start: joining a profile already at
 * temperature", owner request 2026-08-30) -----------------------------------
 *
 * Pure decision core, deliberately pulled out of profile_executor_run() the
 * same way profile_executor_wd_decide() (profile_executor.h) is pulled out
 * of watchdog_task_entry() -- no I/O, no locking, host-testable directly.
 * Decides ONLY where the schedule should enter (segment index, dwelling or
 * not, starting target_c, and how much of the entry segment's ramp time is
 * already spent); profile_executor_run() is the only caller and is the one
 * that turns "entry_segment_index > 0" into replayed RELAY_IO commands and a
 * log line.
 *
 * current_c is the reading profile_executor_run() decided is "current
 * temperature" for this decision -- Q4: the SAME coolest-active-zone reading
 * used elsewhere in this run's own start-of-run baseline, not a second,
 * differently-sourced notion of "now". NAN means no valid reading was
 * available at all (an absent thermocouple bus, every active zone's sensor
 * unhealthy) -- the safe answer is never skip anything without knowing where
 * the kiln actually is, so this returns the exact pre-feature default
 * (segment 0, target_c = the profile's own first segment target, not
 * warm-started).
 *
 * Q2, mid-ramp entry: prev_level tracks the temperature the CURRENT
 * ZONE_RAMP segment under examination ramps FROM (its predecessor's own
 * target, or current_c for segment 0 -- segment 0 has always ramped from
 * "wherever the kiln actually is right now", warm-start or not, which is
 * exactly why the i==0 case below produces byte-identical output to the
 * pre-feature code whether or not a warm start ends up happening). The first
 * segment whose OWN target_c is at or above current_c is where the ramp
 * would cross current_c, so that is where the run enters -- at the crossing
 * point (entry_target_c = current_c, carrying the remaining ramp distance/
 * time automatically: profile_executor_run() seeds s_exec.target_c with
 * entry_target_c and the ordinary per-tick ramp step in the control loop
 * takes it from there), never at the segment's own start (which would be
 * BELOW current_c and reintroduce the bug this feature exists to remove).
 *
 * Q3, dwell segments: deliberately NOT special-cased. A segment already at
 * or above current_c for its own target enters as a DWELL with
 * entry_segment_elapsed_s == 0 -- the full configured soak still runs. The
 * tempting wrong optimization would be "we're already at temperature, count
 * the soak as satisfied too" -- a soak is time AT temperature, not time
 * spent arriving there, and this function never shortens one.
 *
 * Q5, falling edges: the loop scans segments in profile order and BREAKS at
 * the first ZONE_RAMP segment whose target_c is below the level the
 * previous ZONE_RAMP segment left off at -- the "leading ascent" only.
 * RELAY_IO segments are skipped over (their target_c is meaningless, Q1) and
 * never count as an ascent or a descent themselves. A profile that comes
 * down again after climbing (a controlled cool, an anneal) has that descent
 * entirely out of reach of this function -- if current_c is not reached
 * within the leading ascent, warm_started stays false rather than ever
 * considering a later, lower segment.
 *
 * Hotter-than-everything (falls off the end of the loop without ever
 * finding a segment whose target_c >= current_c): lands on the LAST
 * ZONE_RAMP segment of the leading ascent, entered as a DWELL from its own
 * start (entry_segment_elapsed_s == 0) -- i.e. treated the same as "already
 * at this segment's target" above, running that segment's full configured
 * soak. Rejected alternatives and why:
 *   - Refuse to start: the kiln is at a perfectly fireable temperature
 *     (hotter than the profile only means "further along than planned"),
 *     and refusing a start over that would make the feature this exists to
 *     fix -- "firing back-to-back loads... wastes hours" -- worse, not
 *     better, for the exact case (a kiln that never fully cooled) the
 *     owner's request opens with.
 *   - Silently mark DONE / skip straight to whatever comes after the ascent
 *     (a cooling leg, or end of profile): would skip the top segment's own
 *     dwell -- Q3's "a soak is time at temperature" applies here at least as
 *     much as it does mid-profile; the top of the ascent is usually the
 *     whole point of the firing (the final maturing soak of a glaze/bisque
 *     schedule) and is exactly the segment a "just run the last dwell"
 *     choice must not shortcut.
 *   Landing on the top segment's dwell keeps that soak intact and then lets
 *   the ordinary segment-stepping machinery carry on from there completely
 *   unmodified -- if a cooling leg follows, it runs normally once the dwell
 *   finishes, same as any other run that reaches that point the ordinary
 *   way. */
#define WARM_LEAD_COLD_REL_C 40.0f /* within this of room temperature the kiln is cold (as AZG_COLD_REL_C) */
profile_warm_start_plan_t profile_executor_plan_warm_start(const profile_t *p, float current_c)
{
    profile_warm_start_plan_t plan;
    memset(&plan, 0, sizeof(plan));
    plan.entry_segment_index = 0;
    plan.entry_dwelling = false;
    plan.entry_segment_elapsed_s = 0;
    plan.warm_started = false;

    if (p == NULL || p->segment_count == 0 || isnan(current_c)) {
        /* No usable reading (or nothing to scan) -- the pre-feature default:
         * segment 0's own target, ramping from wherever run() otherwise
         * decided the baseline was (it does not use entry_target_c in this
         * branch; see profile_executor_run()'s "only apply plan fields when
         * plan.warm_started" rule). */
        plan.entry_target_c = (p != NULL && p->segment_count > 0) ? p->segments[0].target_c : 0.0f;
        return plan;
    }

    /* Pass 1 (Q5): find the leading-ascent boundary using ONLY the
     * segments' own target_c sequence, completely independent of current_c.
     * Doing this as its own pass (rather than seeding the walk below's
     * "previous level" with current_c and testing descent against THAT)
     * matters: segment 0 always ramps from wherever the kiln actually is
     * (current_c), so a kiln reading above segment 0's own target would
     * otherwise look like an immediate "descent" relative to current_c and
     * wrongly cut the ascent down to nothing, even on a purely ascending
     * profile -- exactly the "hotter than segment 0" case this feature
     * exists to handle, not a real cool-down/anneal profile at all. */
    uint8_t ascent_end = p->segment_count; /* exclusive */
    bool have_last_seg_target = false;
    float last_seg_target = 0.0f;
    for (uint8_t i = 0; i < p->segment_count; i++) {
        const profile_segment_t *seg = &p->segments[i];
        if (seg->seg_kind == PROFILE_SEG_KIND_RELAY_IO) {
            continue; /* no temperature of its own -- neither ascent nor descent */
        }
        if (have_last_seg_target && seg->target_c < last_seg_target) {
            ascent_end = i;
            break;
        }
        last_seg_target = seg->target_c;
        have_last_seg_target = true;
    }

    /* Pass 2 (Q2/Q3/Q4): walk the leading ascent looking for where current_c
     * fits. prev_level starts at current_c -- segment 0 (or the first
     * ZONE_RAMP segment, if segment 0 is a RELAY_IO) has always ramped from
     * "wherever the kiln actually is right now", warm-start or not, which is
     * why landing here at i==0 produces byte-identical output to the
     * pre-feature code. Every later ZONE_RAMP segment instead uses the
     * PRECEDING segment's own target_c as prev_level -- current_c already
     * played its one role (picking the ascent boundary above) and must not
     * also masquerade as an earlier segment's target here. */
    float prev_level = current_c;
    bool first_ramp = true;
    for (uint8_t i = 0; i < ascent_end; i++) {
        const profile_segment_t *seg = &p->segments[i];
        if (seg->seg_kind == PROFILE_SEG_KIND_RELAY_IO) {
            continue; /* Q1: no temperature of its own */
        }

        if (current_c <= seg->target_c) {
            /* This segment's ramp reaches (or already starts at/above)
             * current_c -- this is where the run enters. */
            plan.entry_segment_index = i;
            plan.entry_dwelling = false;
            if (first_ramp && current_c < FALLBACK_AMBIENT_C + WARM_LEAD_COLD_REL_C) {
                /* STEPCLOCK: a cold kiln in front of the first ramp skips nothing, also not the relay/IO steps before it (a
                 * fan that runs 10 min first, or a vent that opens with the first ramp). */
                plan.entry_segment_index = 0;
                plan.entry_target_c = current_c;
                return plan;
            }
            if (current_c <= prev_level) {
                /* Kiln is at/above where this segment's own ramp starts --
                 * i==0 always lands here (prev_level == current_c), which is
                 * exactly the pre-feature start: segment 0, offset 0,
                 * ramping from current_c. Not a warm start. A later segment
                 * can also land here if an earlier one's target already
                 * reached/exceeded current_c -- entering it at its own start
                 * is correct and IS a warm start (segments before it were
                 * skipped). */
                plan.entry_target_c = prev_level;
                plan.entry_segment_elapsed_s = 0;
                plan.warm_started = (i > 0);
            } else if (seg->ramp_c_per_hr > 0.0f) {
                /* Q2: mid-ramp entry. Seeding target_c at current_c (instead
                 * of prev_level) is what carries the remaining ramp time --
                 * the ordinary per-tick ramp step takes it from there. The
                 * elapsed figure is reported for visibility only (Q6); the
                 * control loop does not consume it during a ramp. */
                plan.entry_target_c = current_c;
                plan.entry_segment_elapsed_s =
                    (uint32_t)(((current_c - prev_level) / seg->ramp_c_per_hr) * 3600.0f + 0.5f);
                plan.warm_started = true;
            } else {
                /* A step segment (no ramp rate configured) has no partial
                 * distance to carry -- it jumps straight to its target. */
                plan.entry_target_c = seg->target_c;
                plan.entry_segment_elapsed_s = 0;
                plan.warm_started = true;
            }
            return plan;
        }

        /* current_c is past this whole segment already -- keep scanning the
         * ascent, and remember this as the fallback "hotter than the whole
         * ascent" landing spot (see this function's header comment). */
        prev_level = seg->target_c;
        first_ramp = false;
        plan.entry_segment_index = i;
        plan.entry_target_c = seg->target_c;
        plan.entry_dwelling = true;
        plan.entry_segment_elapsed_s = 0;
        plan.warm_started = true;
    }
    return plan;
}

/* STEPCLOCK: seconds the plan gives a ramp from from_c to to_c on this step; a rate of 0 (as fast as it goes) counts 0 s, as the plan graph draws it. */
static uint64_t warm_ramp_s(const profile_segment_t *seg, float from_c, float to_c)
{
    return seg->ramp_c_per_hr > 0.0f ? (uint64_t)(fabsf(to_c - from_c) / seg->ramp_c_per_hr * 3600.0f + 0.5f) : 0u;
}

/* STEPCLOCK: planned clock of the skipped relay/IO steps at the warm-start entry point (docs/PROFILES.md, warm start, hazard 1).
 * The clock is the plan's own: ramps at their programmed rate from room temperature, holds and blocking steps their
 * minutes. It lands in the state a cold firing has there: a step runs from its start to its end (an entry exactly on the
 * end counts as ended; a blocking step before the entry is always over), and a later OFF step on the same output cancels
 * every earlier ON step. */
uint8_t profile_executor_plan_warm_relays(const profile_t *p, const profile_warm_start_plan_t *plan,
                                          profile_warm_relay_t out[PROFILE_MAX_SEGMENTS])
{
    if (p == NULL || plan == NULL || !plan->warm_started || plan->entry_segment_index >= p->segment_count ||
        plan->entry_segment_index >= PROFILE_MAX_SEGMENTS) {
        return 0;
    }
    const uint8_t entry = plan->entry_segment_index; /* always a ramp/hold step */
    uint64_t end_s[PROFILE_MAX_SEGMENTS] = {0};
    uint64_t t = 0;
    float cur_c = FALLBACK_AMBIENT_C;
    for (uint8_t i = 0; i < entry; i++) {
        const profile_segment_t *seg = &p->segments[i];
        if (seg->seg_kind == PROFILE_SEG_KIND_RELAY_IO) {
            end_s[i] = t + (uint64_t)seg->dwell_min * 60u;
            if (seg->io_blocking) {
                t = end_s[i]; /* the profile waits here */
            }
            continue;
        }
        t += warm_ramp_s(seg, cur_c, seg->target_c) + (uint64_t)seg->dwell_min * 60u;
        cur_c = seg->target_c;
    }
    /* What is already behind of the entry step: its whole ramp when entered as a hold, else the ramp up to the kiln's
     * temperature (also on the first ramp, where the plan's own elapsed figure is 0 because that ramp starts at the kiln). */
    const profile_segment_t *es = &p->segments[entry];
    t += warm_ramp_s(es, cur_c, plan->entry_dwelling ? es->target_c : fmaxf(plan->entry_target_c, cur_c));

    uint8_t n = 0;
    for (uint8_t i = 0; i < entry; i++) {
        const profile_segment_t *seg = &p->segments[i];
        if (seg->seg_kind != PROFILE_SEG_KIND_RELAY_IO) {
            continue;
        }
        bool last = true, off_later = false;
        for (uint8_t j = (uint8_t)(i + 1u); j < entry; j++) {
            if (p->segments[j].seg_kind == PROFILE_SEG_KIND_RELAY_IO && p->segments[j].io_target == seg->io_target) {
                last = false;
                off_later = off_later || p->segments[j].io_state == 0;
            }
        }
        if (end_s[i] > t && !(seg->io_state != 0 && off_later)) {
            out[n].seg = i;
            out[n++].remaining_s = (uint32_t)(end_s[i] - t);
            continue;
        }
        bool held = !last;
        for (uint8_t k = 0; k < n && !held; k++) {
            held = p->segments[out[k].seg].io_target == seg->io_target;
        }
        if (!held) { /* the last step on an output that no step runs on any more */
            out[n].seg = i;
            out[n++].remaining_s = 0u;
        }
    }
    return n;
}

/* LEFTOVERS-1: the time the start check plans a firing for, from the kiln's present temperature: the warm start's own entry
 * (profile_executor_plan_warm_start) and the plan still to come from there (profile_plan_remaining.h), the same two the
 * executor and the dashboard use. coolest_c is the coolest driving zone's reading; not finite: room temperature. -1 = not known
 * (a segment without a rate or an open hold). Pure. */
int64_t profile_executor_plan_start_total_s(const profile_t *p, float coolest_c)
{
    if (p == NULL || p->segment_count == 0) {
        return -1;
    }
    const float cur_c = isfinite(coolest_c) ? coolest_c : FALLBACK_AMBIENT_C;
    const profile_warm_start_plan_t plan = profile_executor_plan_warm_start(p, cur_c);
    const bool warm = plan.warm_started && plan.entry_segment_index < p->segment_count;
    const uint8_t entry = warm ? plan.entry_segment_index : 0u;
    float total = 0.0f;
    bool known = false; /* not warm: the whole plan from the kiln's own temperature */
    (void)profile_plan_remaining_ex(p->segments, p->segment_count, entry, warm && plan.entry_dwelling, warm ? plan.entry_target_c : cur_c,
                                    (float)p->segments[entry].dwell_min * 60.0f, NULL, 0, &total, &known);
    return known ? (int64_t)(total + 0.5f) : -1;
}
