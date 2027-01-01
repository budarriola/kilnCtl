#include "esp_attr.h" /* EXT_RAM_BSS_ATTR (RAM-04, 2026-10-16: task-only data, no ISR/DMA/cache-off access) */
#include "telemetry_log.h"
#include "element_watch_feed_gather.h"

#include <stdint.h>
#include <stdio.h>

#include "esp_heap_caps.h" /* MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT below -- was previously reached
                            * only transitively via freertos/idf_additions.h */
#include "esp_log.h"
#include "hal_time.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

#include "autotune_engine.h"
#include "autotune_event_edge.h"
#include "dram_watch.h" /* dram_watch_service() -- SK-04 log lines, run here, not in the esp_timer callback */
#include "event_log.h"
#include "profile_executor.h"
#include "profile_executor_weak_release.h" /* WZR_DRIFT_END */
#include "run_energy_feed.h" /* cost-e1: once-per-second run energy accounting */
#include "stack_margin.h"
#include "telemetry_format.h"
#include "telemetry_time_sync.h"
#include "trip_history.h" /* FD-05: trip_history_flush() */

static const char *TAG = "KTEL";

/* 1 Hz would match profile_executor's own control tick, but the values it
 * carries (temperature, duty) do not move meaningfully faster than a few
 * seconds on a kiln -- see pid_autotune.h's own tau_s scale (thousands of
 * seconds). 5 s keeps a 30+ minute, 3-zone firing's telemetry volume small
 * while still being far faster than anything a human or a plotting script
 * needs to see a ramp/dwell move.
 *
 * Rate arithmetic (report requirement): a 3-zone FIRE line runs ~190 bytes
 * (measured against telemetry_format_firing()'s actual format string: ~62B
 * header + 3 * ~42B per zone). At one line per 5s that is ~38 B/s, ~2.3
 * KB/min, ~68 KB over a 30-minute firing -- trivially small for a PC to
 * capture, and small relative to uart_log_bridge.c's queue: at a steady
 * 1-per-5s production rate against a link that drains far faster than 5s
 * per line under any real connection, telemetry never has more than about
 * one entry resident in that 64-entry queue at a time (~1.6% occupancy),
 * leaving the other ~63 slots for boot logs and everything else exactly as
 * before this feature existed. */
#define TELEMETRY_LOG_FIRING_PERIOD_S 5u

/* Matches AUTOTUNE_ENGINE_SAMPLE_PERIOD_S (autotune_engine.h) exactly -- the
 * trace itself only gains a new sample every 10s, so telemetry faster than
 * that would just repeat the same reading.
 *
 * Rate arithmetic: a mid-run TUNE line (no model yet) is ~55 bytes; the
 * single DONE line with the full fitted model is ~230 bytes -- both well
 * under UART_LOG_TEXT_MAX (uart_log_bridge.c, ~252B). At one line per 10s
 * for the full 4h AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S budget that is at
 * most 1440 lines * ~55B = ~79 KB, plus one ~230B DONE/ABORTED line --
 * again trivial for a PC to capture, and (same reasoning as FIRE above)
 * never more than about one queue entry at a time in steady state. */
#define TELEMETRY_LOG_AUTOTUNE_PERIOD_S 10u

/* The task's own poll tick -- must divide both periods above so neither
 * drifts. 1 Hz, same as profile_executor's control tick, so "how promptly
 * does telemetry notice DONE/ABORTED" is bounded the same way every other
 * 1 Hz status consumer already is. */
#define TELEMETRY_LOG_TICK_MS 1000u

/* Scratch line buffer. UART_LOG_TEXT_MAX (uart_log_bridge.c) is
 * UART_PROTO_MAX_PAYLOAD-1, currently 252 bytes -- the hard ceiling for what
 * a single queue entry can carry. This is sized well above the worst case
 * either formatter produces in the common (<=3 zone) case specifically so a
 * real call never exercises the formatters' own truncation path;
 * ESP_LOGI/vsnprintf inside uart_log_bridge.c truncates independently and
 * safely if a future field addition ever does push a line past
 * UART_LOG_TEXT_MAX, but that would show up as a truncated telemetry line
 * on the PC -- see telemetry_format.c's own worst-case comment on
 * telemetry_format_firing() for why 5-zone-active is flagged, not solved. */
#define TELEMETRY_LOG_LINE_BUF 320

static volatile bool s_enabled = false;
static TaskHandle_t s_task = NULL;

void telemetry_log_set_enabled(bool enabled)
{
    s_enabled = enabled;
    ESP_LOGI(TAG, "telemetry %s", enabled ? "enabled" : "disabled");
}

bool telemetry_log_is_enabled(void)
{
    return s_enabled;
}

/* event_log_code_t for a profile_exec_state_t transition, or -1 if this
 * transition is not one of the events flash persists. Pure decision table,
 * pulled out of the task loop so it is easy to see every transition this
 * file treats as "genuinely necessary for debug" at a glance -- see
 * event_log.h's file banner for the owner decision this implements. */
static int firing_event_code_for_transition(profile_exec_state_t prev, profile_exec_state_t cur)
{
    if (prev == cur) {
        return -1;
    }
    if (cur == PROFILE_EXEC_RUNNING && prev != PROFILE_EXEC_PAUSED) {
        return EVENT_CODE_FIRING_STARTED;
    }
    if (cur == PROFILE_EXEC_PAUSED) {
        return EVENT_CODE_FIRING_PAUSED;
    }
    if (cur == PROFILE_EXEC_RUNNING && prev == PROFILE_EXEC_PAUSED) {
        return EVENT_CODE_FIRING_RESUMED;
    }
    if (cur == PROFILE_EXEC_DONE) {
        return EVENT_CODE_FIRING_DONE;
    }
    if (cur == PROFILE_EXEC_FAULTED) {
        return EVENT_CODE_FIRING_FAULTED;
    }
    return -1;
}

static void telemetry_log_task(void *arg)
{
    (void)arg;
    /* telemetry_log_task's own stack is 6144 B (xTaskCreatePinnedToCoreWithCaps
     * below) and this task runs forever, so a 1752-byte profile_exec_status_t
     * still must not live on this stack -- but a heap allocation made exactly
     * once per task lifetime and never freed is functionally the same as a
     * .bss static, and the heap-alloc shape had a real failure mode: on OOM
     * the task logged and deleted itself, silently ending firing telemetry
     * forever with no other symptom. Since fst is used for the task's entire
     * life and never released, own it as a static instead -- .dram0.bss
     * +1752 B, but the OOM-and-vanish failure mode is gone entirely rather
     * than just retried. */
    static EXT_RAM_BSS_ATTR profile_exec_status_t fst_storage;
    profile_exec_status_t *fst = &fst_storage;
    static EXT_RAM_BSS_ATTR autotune_engine_status_t ast; /* static: this task's stack ceiling (check_all_task_stack_budgets) */
    char line[TELEMETRY_LOG_LINE_BUF];

    uint32_t firing_next_s = 0;
    uint32_t autotune_next_s = 0;
    profile_exec_state_t firing_prev_state = PROFILE_EXEC_IDLE;
    autotune_engine_state_t autotune_prev_state = AUTOTUNE_ENGINE_IDLE;
    /* PID_EXPANSION_PLAN.md sec 7.1/7.4: per-zone sustained-lag edge
     * tracking. lag_prev_* hold the LAST tick's values while sustained was
     * true, so a CLEARED event (fired the tick ramp_lag_sustained flips
     * back to false, at which point profile_exec_zone_status_t's own
     * held_s/rate fields already read 0 -- see ramp_lag_event_for_
     * transition()'s doc comment) still has real numbers to report. */
    bool lag_prev_sustained[MAX31856_CHANNEL_COUNT] = {0};
    float lag_prev_held_s[MAX31856_CHANNEL_COUNT] = {0};
    float lag_prev_commanded[MAX31856_CHANNEL_COUNT] = {0};
    float lag_prev_achieved[MAX31856_CHANNEL_COUNT] = {0};
    bool lb_prev = false; /* LEADBACK round 3: the deferral flag seen at the last poll */
    bool g4f_prev[MAX31856_CHANNEL_COUNT] = {false}; /* g4follow: the hand-off bit seen at the last poll */
    telemetry_tc_ride_t tcr[MAX31856_CHANNEL_COUNT] = {{0}}; /* LEFTOVERS-1: lost-thermocouple ride-through episodes per zone */
    uint8_t weld_prev = 0; /* WELD-REPORT: the zone bits of the stuck-relay notice seen at the last poll */

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(TELEMETRY_LOG_TICK_MS));

        /* SK-04 (dram_watch.h): the 2 s esp_timer sampler only records; its
         * "new low" line and the once-per-boot alarm heap dump are logged
         * here, on this task's 6144 B stack, instead of on the shared
         * esp_timer task. No flash access, so the PSRAM-stack note in
         * telemetry_log_start() still holds. */
        dram_watch_service();

        /* The live debug-UART feed (ESP_LOGI below) stays exactly as it
         * was: default-OFF, opt-in via telemetry_log_set_enabled(), the
         * intended home for per-tick temperature/telemetry debugging (owner
         * decision, 2026-09-02: "loging of temps for debug should be done
         * over the uart interface").
         *
         * What changed: flash persistence (event_log_emit(), event_log.h)
         * no longer runs on this 5s/10s poll at all -- it fires ONLY on a
         * genuine state transition (run started/paused/resumed/done/
         * faulted; tune started/done/aborted), as a small binary record,
         * never a per-tick sample. See log_store.h's file banner for why:
         * the old unconditional-every-tick write filled the 256 KiB/kind
         * flash cap in under 2 hours of a single firing.
         *
         * Never blocks: profile_executor_get_status()/
         * autotune_engine_get_status() are documented snapshot copies that
         * never block on their owning task (profile_executor.h); the
         * ESP_LOGI() calls enqueue onto uart_log_bridge.c's queue with a
         * ZERO-tick xQueueSend (see this file's header comment); and
         * event_log_emit() blocks only on the internal-stack flash worker
         * (log_store_mount.c), never on this task's own PSRAM stack
         * touching flash directly. Nothing in this loop can stall waiting
         * on another task indefinitely. */
        profile_executor_get_status(fst);
        if (fst->state == PROFILE_EXEC_RUNNING || fst->state == PROFILE_EXEC_PAUSED) {
            if (fst->total_elapsed_s >= firing_next_s) {
                firing_next_s = fst->total_elapsed_s + TELEMETRY_LOG_FIRING_PERIOD_S;
                if (s_enabled) {
                    int n = telemetry_format_firing(fst, line, sizeof(line));
                    if (n > 0) {
                        ESP_LOGI(TAG, "%s", line);
                    }
                }
            }
        } else {
            firing_next_s = 0; /* re-arm so the NEXT run logs its first tick immediately */
        }
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) { /* LEFTOVERS-1: a lost thermocouple the firing rode through (status ridethru 1 or 2, not guard 4's hand-off bit 8): one WARN at the start of the episode, one INFO when it is back, rate bound in telemetry_tc_ride_step() */
            if (fst->state != PROFILE_EXEC_RUNNING && fst->state != PROFILE_EXEC_PAUSED) { telemetry_tc_ride_reset(&tcr[zi]); continue; }
            const bool riding = fst->zones[zi].active && (fst->zones[zi].ridethru & 3u) != 0u && (fst->zones[zi].ridethru & 8u) == 0u;
            uint32_t dur_s = 0;
            const int tcs = telemetry_tc_ride_step(&tcr[zi], riding, fst->total_elapsed_s, &dur_s);
            if (tcs != TELEMETRY_TC_RIDE_NONE) {
                char tcnote[EVENT_LOG_NOTE_LEN];
                (void)telemetry_format_tc_ride_note(tcnote, sizeof(tcnote), (int)zi + 1, tcs == TELEMETRY_TC_RIDE_LOST ? -1 : (int32_t)dur_s);
                event_log_emit(LOG_STORE_KIND_FIRING, tcs == TELEMETRY_TC_RIDE_LOST ? EVENT_LOG_SEV_WARN : EVENT_LOG_SEV_INFO, EVENT_LOG_SRC_FIRING,
                               tcs == TELEMETRY_TC_RIDE_LOST ? EVENT_CODE_FIRING_TC_LOST : EVENT_CODE_FIRING_TC_BACK, zi, tcs == TELEMETRY_TC_RIDE_LOST ? 0 : (int32_t)dur_s, tcnote);
            }
        }
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) { /* g4follow: logged BEFORE the DONE / FAULTED event of the same poll (a hand-off then a later end in one poll reads in that order). One WARN when a zone enters guard 4's hand-off (status ridethru bit 3); the bit stays to the end of the run and goes with the next start */
            const bool g4 = fst->zones[zi].active && (fst->zones[zi].ridethru & 8u) != 0u;
            if (g4 && !g4f_prev[zi]) {
                char g4note[EVENT_LOG_NOTE_LEN];
                (void)telemetry_format_g4_follow_note(g4note, sizeof(g4note), (int)zi + 1, fst->zones[zi].ridethru_follow >= 0 ? (int)fst->zones[zi].ridethru_follow + 1 : 0);
                event_log_emit(LOG_STORE_KIND_FIRING, EVENT_LOG_SEV_WARN, EVENT_LOG_SRC_FIRING, EVENT_CODE_FIRING_G4_FOLLOW, zi, 0, g4note);
            }
            g4f_prev[zi] = g4;
        }

        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) { /* WELD-REPORT: one ERROR when a zone's bit joins the stuck-relay notice (a refused start or the end of a firing); it is written before the FAULTED event of the same poll */
            const uint8_t wb = (uint8_t)(1u << zi);
            if ((fst->weld_mask & wb) && !(weld_prev & wb)) {
                char wnote[EVENT_LOG_NOTE_LEN];
                snprintf(wnote, sizeof(wnote), "weld z%u", (unsigned)zi + 1u);
                event_log_emit(LOG_STORE_KIND_FIRING, EVENT_LOG_SEV_ERROR, EVENT_LOG_SRC_FIRING, EVENT_CODE_FIRING_WELD, zi, 0, wnote);
            }
        }
        weld_prev = (uint8_t)(fst->weld_mask & 0x07u);

        if (fst->state == PROFILE_EXEC_RUNNING) { /* LEADBACK round 3: one WARN when a finish-short verdict is deferred (once per run; the flag is cleared at the next run start) */
            profile_exec_weak_release_t lbw;
            profile_executor_get_weak_release(&lbw);
            if (telemetry_leadback_event_due(&lb_prev, lbw.lb_deferred, true)) {
                char lbnote[EVENT_LOG_NOTE_LEN];
                snprintf(lbnote, sizeof(lbnote), lbw.lb_why == 3u ? "dip z%d" : lbw.lb_why == 2u ? "creep z%d" : "lb off z%d", (int)lbw.lb_zone + 1); /* G4SAG-R1: the zone creeps toward its peak (the knife rule), no lead back-off involved */
                event_log_emit(LOG_STORE_KIND_FIRING, EVENT_LOG_SEV_WARN, EVENT_LOG_SRC_FIRING, EVENT_CODE_FIRING_LEADBACK_DEFER, lbw.lb_zone, 0, lbnote);
            }
        } else {
            /* a pause (or the end) does not re-arm the event: the flag stays set until the next run start clears it, so it is written once per deferral */
            profile_exec_weak_release_t lbw;
            profile_executor_get_weak_release(&lbw);
            (void)telemetry_leadback_event_due(&lb_prev, lbw.lb_deferred, false);
        }

        int firing_code = firing_event_code_for_transition(firing_prev_state, fst->state);
        if (firing_code >= 0 && telemetry_firing_event_allowed(firing_code, fst->profile_id)) {
            event_log_severity_t sev = (firing_code == EVENT_CODE_FIRING_FAULTED) ? EVENT_LOG_SEV_ERROR
                                                                                   : EVENT_LOG_SEV_INFO;
            int32_t arg = (firing_code == EVENT_CODE_FIRING_FAULTED) ? (int32_t)fst->fault_guard
                                                                      : (int32_t)fst->total_elapsed_s;
            char firing_note[EVENT_LOG_NOTE_LEN];
            firing_note[0] = '\0';
            const char *note_ptr = NULL;
            uint8_t firing_zone = EVENT_LOG_ZONE_NONE;
            if (firing_code == EVENT_CODE_FIRING_DONE) { /* finshort: a drift end names the zone and the guard in the note, as a warning, no trip */
                profile_exec_weak_release_t fwr; /* state and release read in one lock section */
                profile_executor_get_weak_release(&fwr);
                if (fwr.exec_state == (uint8_t)PROFILE_EXEC_DONE && fwr.reason == (uint8_t)WZR_J7_END && fwr.zone >= 0) { /* onezone1a: guard 1 stall ended a one-zone firing, the safety thermocouple agreed; a warning, no trip */
                    (void)telemetry_format_j7_end_note(firing_note, sizeof(firing_note), note_ptr, (int)fwr.zone + 1);
                    note_ptr = firing_note;
                    firing_zone = (uint8_t)fwr.zone;
                    sev = EVENT_LOG_SEV_WARN;
                } else if (fwr.exec_state == (uint8_t)PROFILE_EXEC_DONE && fwr.zone >= 0 && (fwr.reason == (uint8_t)WZR_PLATEAU_END || fwr.reason == (uint8_t)WZR_HEATWORK_END || fwr.reason == (uint8_t)WZR_OVERFIRE_END || fwr.reason == (uint8_t)WZR_SLOW_END || fwr.reason == (uint8_t)WZR_TCLOST_END || fwr.reason == (uint8_t)WZR_GLAZE_END)) { /* G4CLIMB plateau end (guard 4 or 1), STALLEND heat-work end, LEADBACK 0.30 cone end and 12 h end: a warning, no trip; L7: one branch, the tag names the reason */
                    const char *tag = fwr.reason == (uint8_t)WZR_PLATEAU_END ? "plateau" : fwr.reason == (uint8_t)WZR_HEATWORK_END ? "hwend" : fwr.reason == (uint8_t)WZR_OVERFIRE_END ? "hwcap" : fwr.reason == (uint8_t)WZR_TCLOST_END ? "tclost" : fwr.reason == (uint8_t)WZR_GLAZE_END ? "glaze" : "slow";
                    (void)telemetry_format_end_note(firing_note, sizeof(firing_note), note_ptr, tag, (int)fwr.zone + 1);
                    note_ptr = firing_note;
                    firing_zone = (uint8_t)fwr.zone;
                    sev = EVENT_LOG_SEV_WARN;
                } else if (fwr.exec_state == (uint8_t)PROFILE_EXEC_DONE && (fwr.reason == (uint8_t)WZR_LIMIT_END || fwr.reason == (uint8_t)WZR_LIMIT_COOL_END)) { /* TIMELIMIT: names no zone; the hours are the run's own (it ended at its limit) */
                    (void)telemetry_format_limit_end_note(firing_note, sizeof(firing_note), (unsigned)(fst->total_elapsed_s / 3600u), fwr.reason == (uint8_t)WZR_LIMIT_COOL_END);
                    note_ptr = firing_note;
                    sev = EVENT_LOG_SEV_WARN;
                } else if (fwr.exec_state == (uint8_t)PROFILE_EXEC_DONE && fwr.reason == (uint8_t)WZR_DRIFT_END && fwr.zone >= 0) {
                    /* an existing "dwc=" note is kept and the g4 note appended when both fit the note field (they do not today: 15 chars); otherwise the g4 note wins */
                    (void)telemetry_format_drift_end_note(firing_note, sizeof(firing_note), note_ptr, (int)fwr.zone + 1);
                    note_ptr = firing_note;
                    firing_zone = (uint8_t)fwr.zone;
                    sev = EVENT_LOG_SEV_WARN;
                }
            }
            event_log_emit(LOG_STORE_KIND_FIRING, sev, EVENT_LOG_SRC_FIRING, (event_log_code_t)firing_code,
                            firing_zone, arg, note_ptr);
        }
        firing_prev_state = fst->state;

        /* FD-04/FQ-01..03/BH-02: SYS_BOOT marker, TIME_SYNC event, boot_history wall-time backfill. */
        telemetry_time_sync_service((uint32_t)(hal_time_now_us() / 1000000));

        /* cost-e1: run energy accounting (run_energy.c). No new large local: fst is the static above, the feed keeps its own small statics. */
        run_energy_feed_service(fst);
        element_watch_feed_service(fst); /* AGEWATCH: measurement and storage only; nothing in control reads it */

        /* FD-05: persist any Pico trips the link RX task queued (flash hop, not the RX context). */
        (void)trip_history_flush();

        /* PID_EXPANSION_PLAN.md sec 7.1/7.4: sustained-lag warning event,
         * ALWAYS checked (not gated on ramp_assist_enabled -- see
         * profile_exec_zone_status_t.ramp_lag_sustained's own doc
         * comment). Reset to "not lagging" whenever the run itself is not
         * live, same reasoning as firing_next_s's re-arm just above --
         * without this, a zone that was still mid-lag when a run ended
         * would report a spurious CLEARED (or never report the CLEARED for
         * a lag that was genuinely still open) against the NEXT run's own
         * numbers. */
        bool firing_live = (fst->state == PROFILE_EXEC_RUNNING || fst->state == PROFILE_EXEC_PAUSED);
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            bool cur_sustained = firing_live && fst->zones[zi].active && fst->zones[zi].ramp_lag_sustained;
            int32_t arg = 0;
            uint8_t note[EVENT_LOG_NOTE_LEN];
            int lag_code = telemetry_ramp_lag_event_for_transition(
                lag_prev_sustained[zi], cur_sustained, fst->zones[zi].actual_c,
                fst->zones[zi].ramp_lag_commanded_rate_c_per_hr, fst->zones[zi].ramp_lag_achieved_rate_c_per_hr,
                lag_prev_held_s[zi], lag_prev_commanded[zi], lag_prev_achieved[zi], &arg, note);
            if (lag_code >= 0) {
                event_log_emit(LOG_STORE_KIND_FIRING, EVENT_LOG_SEV_WARN, EVENT_LOG_SRC_FIRING,
                                (event_log_code_t)lag_code, zi, arg, (const char *)note);
            }
            lag_prev_sustained[zi] = cur_sustained;
            if (cur_sustained) {
                lag_prev_held_s[zi] = fst->zones[zi].ramp_lag_held_s;
                lag_prev_commanded[zi] = fst->zones[zi].ramp_lag_commanded_rate_c_per_hr;
                lag_prev_achieved[zi] = fst->zones[zi].ramp_lag_achieved_rate_c_per_hr;
            }
        }

        autotune_engine_get_status(&ast);
        bool at_active = (ast.state != AUTOTUNE_ENGINE_IDLE);
        if (at_active) {
            bool boundary = (ast.state == AUTOTUNE_ENGINE_DONE || ast.state == AUTOTUNE_ENGINE_ABORTED);
            if (boundary || ast.elapsed_s >= autotune_next_s) {
                autotune_next_s = ast.elapsed_s + TELEMETRY_LOG_AUTOTUNE_PERIOD_S;
                if (s_enabled) {
                    int n = telemetry_format_autotune(&ast, line, sizeof(line));
                    if (n > 0) {
                        ESP_LOGI(TAG, "%s", line);
                    }
                }
            }
        } else {
            autotune_next_s = 0;
        }
        int autotune_code = autotune_event_code_for_transition(autotune_prev_state, ast.state, ast.az_restored);
        if (autotune_code >= 0) {
            event_log_emit(LOG_STORE_KIND_AUTOTUNE, autotune_event_severity(autotune_code, ast.az_flags), EVENT_LOG_SRC_AUTOTUNE, (event_log_code_t)autotune_code,
                            ast.zone_index, (int32_t)ast.elapsed_s, autotune_event_note(autotune_code, ast.az_flags));
        }
        autotune_prev_state = ast.state;
    }
}

esp_err_t telemetry_log_start(void)
{
    if (s_task != NULL) {
        return ESP_OK; /* already running -- idempotent, same convention as the other *_start() calls */
    }
    /* PSRAM stack, matching autotune_engine.c/profile_executor.c's own
     * control tasks: this task never touches NVS or any flash-backed
     * storage (it only reads the two RAM-only status snapshots and calls
     * ESP_LOGI, which enqueues into uart_log_bridge.c's RAM queue), so the
     * "PSRAM stack must not be live while the flash cache is down" hazard
     * (uart_bridge_ext.c ~lines 91-156) does not apply to it the way it did
     * to profiles_task/control_task/autotune_task before those were routed
     * through bx_run_on_internal_stack() -- there is no flash call anywhere
     * in this task's call graph to trigger a cache-disable while this stack
     * is live. */
    /* 2026-09-07: the idle-board high-water mark (4096 B stack, 1048 B free,
     * 25.6% headroom [LOW]) was measured with s_enabled==false and no firing/
     * tune active -- telemetry_log_task's own `line[TELEMETRY_LOG_LINE_BUF]`
     * (320 B) is always resident in the frame regardless, but the deepest
     * call chain (s_enabled==true during an active firing with several
     * zones, an AUTOTUNE_ENGINE_DONE STEP-method line chaining ~15 float
     * conversions through snprintf, plus a same-tick event_log_emit() for a
     * state transition or ramp-lag edge) never ran on that board and was
     * never captured. Per CLAUDE.md the idle baseline is a floor, not a
     * measurement of the worst case, so this task's worst-of-three status
     * ([LOW] at 25.6%) is closed by growing the stack rather than trusting
     * the untested margin. This is a PSRAM stack (MALLOC_CAP_SPIRAM below,
     * same as autotune_engine/profile_executor's control tasks) so the
     * increase costs PSRAM, not the internal DRAM that is actually under
     * pressure (~78 kB free, HTTP socket resets seen near 11.9 kB) -- zero
     * DRAM cost for meaningfully more headroom on the untested deep path. */
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(telemetry_log_task, "telemetry_log", 6144, NULL,
                                                     3, &s_task, tskNO_AFFINITY,
                                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "xTaskCreatePinnedToCoreWithCaps(telemetry_log) failed");
        s_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    /* DRAM_PSRAM_PLAN.md Phase 0 (4.2): registration only, no size change --
     * only reached with a real handle since the failure branch above already
     * returned. 6144 must match the xTaskCreatePinnedToCoreWithCaps() literal
     * above (grown from 4096 -- see the comment above that call). */
    stack_margin_register("telemetry_log", &s_task, 6144);
    return ESP_OK;
}
