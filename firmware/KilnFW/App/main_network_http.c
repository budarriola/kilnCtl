/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 */

/* ROADMAP.md M15 1500-line item: main.c split by boot phase, 2026-09-04.
 * This file is phase 3 of app_main(): the "network+HTTP" stretch --
 * dashboard/board-temps/settings/zones/profiles/factory-reset/readiness/
 * log/adaptive-tune/diagnostics/partition-info/settings/ota/kiln-cfg/
 * backup/safety-cfg/sim HTTP registration, the monitor task, and the PC-link
 * UART owner+protocol stack -- ending on the "heap stage uart_owner+proto"
 * checkpoint. See main_internal.h for the shared context struct and main.c
 * for app_main() itself, which calls main_network_http_bringup() after
 * main_control_bringup(). */

#include "autotune_engine.h" /* autotune_engine_boot_config_ready() */
#include <stdlib.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "boot_guard.h"
#include "dashboard_http.h"
#include "board_temps.h"
#include "board_temps_http.h"
#include "diagnostics_http.h"
#include "iter_tune_http.h"
#include "partition_info_http.h"
#include "dualwrite_window_http.h"
#include "backup_http.h"
#include "security_backend_web_auth.h"
#include "security_http.h"
#include "web_auth_login_http.h"
#include "auth_totp_http.h"
#include "web_auth_session_status_http.h"
#include "settings_http.h"
#include "cfg_fs_format_http.h"
#include "update_http.h"
#include "update_install_http.h"
#include "update_install_record.h"
#include "update_settings.h"
#include "update_settings_http.h"
#include "factory_reset.h"
#include "sw_reset_http.h"
#include "kiln_io.h"
#include "kiln_io_owner.h"
#include "monitor_task.h"
#include "nvs_report.h"
#include "ota_http.h"
#include "profile_executor.h"
#include "profiles_builtin.h"
#include "live_profile.h"
#include "profiles_favorites.h"
#include "ramp_assist_cfg.h"
#include "unit_pref.h"
#include "profiles_http.h"
#include "profiles_export_http.h"
#include "profiles_live_http.h"
#include "log_http.h"
#include "adaptive_tune.h"
#include "adaptive_tune_http.h"
#include "readiness_http.h"
#include "setup_progress_http.h"
#include "setup_wizard_http.h"
#include "safety_link.h"
#include "sim_backend.h"
#include "stack_margin.h"
#include "uart_owner.h"
#include "uart_protocol.h"
#include "kiln_cfg_http.h"
#include "aux_outputs_http.h"
#include "energy_rates_http.h"
#include "run_energy_http.h"
#include "safety_cfg_http.h"
#include "ct_guided_cal_http.h"
#include "ct_leak_alarm_service.h"
#include "safety_stack_margin_http.h"
#include "safety_cfg_store.h"
#include "kiln_cfg_store.h"
#include "kiln_cfg_swap.h"        /* kiln_cfg_swap_boot_recover() -- plan section 4.4 */
#include "kiln_cfg_swap_worker.h" /* the dedicated apply task -- plan item 5 */
#include "zones_http.h"

#include "main_internal.h"
#include "flash_xip_lock.h"
#include "startup_faults.h"

/* --- OTA rollback confirmation (UPDATE_PROTOCOL.md sec 3, TODO.md 9.2) ----
 *
 * With CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y, an image that just got OTA'd
 * in boots as PENDING_VERIFY and the bootloader will revert to the previous
 * slot on the next boot unless esp_ota_mark_app_valid_cancel_rollback() has
 * been called. UPDATE_PROTOCOL.md is emphatic, twice, that this must NOT be
 * called at the end of app_main() -- reaching the last line of main proves
 * nothing about whether the things that matter actually came up.
 *
 * So this runs as its own low-priority task rather than being invoked inline
 * from app_main() at a fixed point, and defers the actual "is this healthy"
 * decision to boot_confirm_is_healthy() (boot_guard.h) -- the SAME function
 * used a few lines below to decide whether to clear boot_guard's recovery
 * counter. See that function's doc comment for the full story, but the short
 * version: this used to ALSO require safety_link_get_status()->link_up, live,
 * on every poll -- and on a board with no RP2040 attached or answering (this
 * project's own bench board, right now), that condition is never true, so
 * the image never confirmed and every OTA update silently reverted on the
 * next reset. Confirmed on hardware 2026-08-22: "OTA rollback not yet
 * confirmed ... safety_link_up=0" logged forever, then rollback on the next
 * boot. A missing safety processor is a real, already-acknowledged condition
 * elsewhere in this codebase (ota_interlock.h's
 * OTA_INTERLOCK_REFUSED_NEEDS_ACK) -- it must not ALSO silently undo the
 * operator's own OTA update.
 *
 * nvs_ok/web_ok/ota_ok are booleans captured once, from state app_main
 * already established (nvs_report_get()'s mounted flags,
 * dashboard_http_start()'s and ota_http_start()'s return codes) -- all three
 * fixed at boot, so if boot_confirm_is_healthy() is false on the first poll
 * it stays false for the life of this boot and the image is correctly left
 * PENDING_VERIFY (that is the rollback doing its job, not a bug). The safety
 * link's live up/down state is still read and logged here -- loudly, when
 * down -- purely as an informational side note; it is NOT part of the
 * confirm/clear decision itself. `safety` may be NULL if safety_link_start()
 * failed this boot, same fail-closed convention as everywhere else in this
 * file; the log below tolerates that.
 *
 * FACTORY VS. OTA-SLOT BOOTS (2026-08-24) ---------------------------------
 * esp_ota_mark_app_valid_cancel_rollback() only means something when running
 * from an OTA slot (ota_0/ota_1) that the bootloader put into PENDING_VERIFY.
 * partitions.csv placed `factory` at 0x810000 (pre-single-slot table; `app` is now ota_0 at 0x210000), and the JTAG flash path this
 * project uses on the bench (flash_firmware in tools/PcTools: bootloader @0x0,
 * partition table @0x8000, app @ the `app` row offset, 0x210000 now) wrote every (historical; the app is now an ota_0 image) bench-flashed build
 * into THAT partition, not an OTA slot -- there is no rollback to cancel, and
 * the call reliably returns ESP_FAIL. That used to be logged as two ERRORs on
 * every single boot ("esp_ota_ops: Running firmware is factory" from IDF
 * itself, plus this file's own ESP_LOGE on the ESP_FAIL) despite being
 * entirely expected, which is real damage on a board whose whole diagnostic
 * story is "read the device log" -- it trains the reader to ignore ERROR
 * lines. This task now checks esp_ota_get_running_partition() once and routes
 * the decision through boot_confirm_decide() (boot_guard.h): a healthy
 * factory boot logs an explanatory INFO line and skips the rollback-cancel
 * call entirely (but still calls boot_guard_mark_healthy() -- that counter's
 * job does not depend on which partition type is running, and skipping it on
 * every factory boot would walk an otherwise-healthy bench board into
 * recovery mode after RECOVERY_MODE_BOOT_THRESHOLD reboots for no real
 * reason). A healthy OTA-slot boot keeps doing exactly what this file always
 * did, byte for byte, including the safety-link caveat warning below. */
typedef struct {
    SafetyLinkClass *safety; /* NULL if safety_link_start() failed this boot -- logged, not gating */
    bool nvs_ok;
    bool web_ok;
    bool ota_ok; /* ota_http_start() succeeded -- the OTA routes this whole recovery mechanism needs exist */
} main_ota_confirm_ctx_t;

#define MAIN_OTA_CONFIRM_POLL_MS   500
/* BC-01: derived from the soak (boot_guard.h) plus a margin, never a bare constant below it. */
#define MAIN_OTA_CONFIRM_WARN_MS   (BOOT_CONFIRM_SOAK_MS + 15000)

/* stack_margin_register() target for the ota_confirm task; cleared by the task before it self-deletes. */
static TaskHandle_t s_ota_confirm_task;

typedef struct {
    bool rollback_cancel_ok;
    bool link_up;
    TickType_t complete_tick; /* 0 until boot_guard_boot_complete() first seen true */
} main_ota_confirm_step_ctx_t;

static bool main_ota_resample_nvs(void *c)
{
    (void)c;
    nvs_report_capture(); /* re-runnable, read-only probe */
    size_t                      n = 0;
    const nvs_report_section_t *sec = nvs_report_get(&n);
    bool                        ok = (n > 0);
    for (size_t i = 0; i < n; i++) {
        if (!sec[i].mounted) {
            ok = false;
        }
    }
    return ok;
}

static bool main_ota_mark_valid(void *c)
{
    main_ota_confirm_step_ctx_t *sc = (main_ota_confirm_step_ctx_t *)c;
    flash_xip_reader_enter(); /* mmap read_otadata + rewrite (REVIEW_FLASH_MMAP_SERIALIZATION) */
    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    flash_xip_reader_exit();
    if (err == ESP_OK) {
        sc->rollback_cancel_ok = true;
        ESP_LOGI(MAIN_TAG, "OTA rollback confirmed: NVS readable, web server and OTA routes up "
                      "-- this image is no longer PENDING_VERIFY");
        if (!sc->link_up) {
            ESP_LOGW(MAIN_TAG, "OTA rollback confirmed WITHOUT a live safety-link check "
                          "(safety_link_up=0)");
        }
        return true;
    }
    ESP_LOGE(MAIN_TAG, "esp_ota_mark_app_valid_cancel_rollback failed: %s -- will retry",
             esp_err_to_name(err));
    return false;
}

/* Read back the running image's otadata state; never trust one mmap read (XIP audit MED-1). */
static bool main_ota_read_valid(void *c)
{
    (void)c;
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t   state = ESP_OTA_IMG_UNDEFINED;
    flash_xip_reader_enter();
    esp_err_t serr = run ? esp_ota_get_state_partition(run, &state) : ESP_FAIL;
    flash_xip_reader_exit();
    if (serr != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "ota state read-back failed -- will retry mark-valid");
        return false;
    }
    if (state != ESP_OTA_IMG_VALID) {
        ESP_LOGW(MAIN_TAG, "ota state reads %d (not VALID) after mark-valid -- will retry", (int)state);
        return false;
    }
    return true;
}

/* MED-1: ms since boot_guard_boot_complete() first read true; -1 while not complete or withheld.
 * The first-seen tick lives in the step ctx, so the soak counts from when this task saw completion. */
static int32_t main_ota_ms_since_boot_complete(void *c)
{
    main_ota_confirm_step_ctx_t *sc = (main_ota_confirm_step_ctx_t *)c;
    if (!boot_guard_boot_complete()) {
        return -1;
    }
    if (sc->complete_tick == 0) {
        sc->complete_tick = xTaskGetTickCount();
        if (sc->complete_tick == 0) {
            sc->complete_tick = 1;
        }
    }
    return boot_guard_soak_elapsed_ms((uint32_t)xTaskGetTickCount(), (uint32_t)sc->complete_tick,
                                      (uint32_t)portTICK_PERIOD_MS);
}

static bool main_ota_clear_counter(void *c)
{
    (void)c;
    return boot_guard_mark_healthy();
}

static void main_ota_rollback_confirm_task(void *arg)
{
    main_ota_confirm_ctx_t ctx = *(main_ota_confirm_ctx_t *)arg;
    free(arg);

    // Fixed for the life of this boot -- the running partition cannot change
    // underneath a running image. Determined once, outside the poll loop, so
    // every iteration reuses the same answer rather than re-querying it.
    const esp_partition_t *running    = esp_ota_get_running_partition();
    bool                   is_factory = running && running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY;
    if (running) {
        ESP_LOGI(MAIN_TAG, "running partition: '%s' (subtype 0x%02x)", running->label, running->subtype);
    } else {
        // esp_ota_get_running_partition() returning NULL is not documented to
        // happen in practice, but treat it the same as "not factory" rather
        // than crash on a NULL deref -- boot_confirm_decide() then takes the
        // OTA-slot branch, which is this file's pre-existing behavior.
        ESP_LOGW(MAIN_TAG, "esp_ota_get_running_partition() returned NULL -- assuming an OTA slot");
    }

    TickType_t start = xTaskGetTickCount();
    bool       warned = false;

    /* MED-3 (docs/audits/AUDIT_UPDATE_FAULTS.md): nvs_ok is re-sampled every poll and
     * mark-valid is retried until it reports ESP_OK, both through boot_confirm_step()
     * (boot_guard.c, host-tested). web_ok/ota_ok are route-registration results that
     * cannot change within this boot. */
    main_ota_confirm_step_ctx_t sctx = { .rollback_cancel_ok = false, .link_up = false };
    boot_confirm_ops_t          ops  = { .ctx = &sctx,
                                         .resample_nvs = main_ota_resample_nvs,
                                         .mark_valid = main_ota_mark_valid,
                                         .read_valid = main_ota_read_valid,
                                         .clear_counter = main_ota_clear_counter,
                                         .ms_since_boot_complete = main_ota_ms_since_boot_complete };
    boot_confirm_state_t        st   = { .is_factory = is_factory, .web_ok = ctx.web_ok,
                                         .ota_ok = ctx.ota_ok, .nvs_ok = ctx.nvs_ok };
    if (is_factory) {
        ESP_LOGI(MAIN_TAG, "running from the factory partition -- OTA rollback confirmation does "
                      "not apply here (no PENDING_VERIFY slot to cancel); boot_guard's counter is "
                      "still cleared once NVS, web server and OTA routes are healthy.");
    }

    for (;;) {
        sctx.link_up = false;
        if (ctx.safety) {
            safety_link_status_t lst;
            if (safety_link_get_status(ctx.safety, &lst) == ESP_OK) {
                sctx.link_up = lst.link_up;
            }
        }

        if (boot_confirm_step(&st, &ops) == BOOT_CONFIRM_STEP_DONE) {
            if (!is_factory) {
                /* OT-G06: only now (marked valid, boot_guard cleared) drop a stage that is the
                 * image we are running. Uses OUR mark-valid result. Never gates anything. */
                (void)update_http_stale_stage_check(st.mark_valid_done);
                /* LOW-4: a leftover install request must not replay at a later recovery entry. */
                (void)update_install_http_drop_stale_request();
                /* OH-04: boot confirm done, so the recorded OK install is now confirmed. */
                ESP_LOGI(MAIN_TAG, "ota_confirm stack high-water mark before mark loop: %u bytes free of 5632",
                         (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
                for (unsigned attempt = 0;; attempt++) {
                    int mrc = update_install_http_mark_confirmed();
                    uint32_t wait_ms = update_install_confirm_retry_delay_ms(attempt);
                    if (mrc == 0 || mrc == UPD_INST_CONFIRM_NOT_RUNNING || mrc == UPD_INST_CONFIRM_UNVERIFIED || wait_ms == 0) {
                        break; /* OC-01/OC-02: busy claim and write failures are retried with backoff */
                    }
                    vTaskDelay(pdMS_TO_TICKS(wait_ms));
                }
                ESP_LOGI(MAIN_TAG, "ota_confirm stack high-water mark: %u bytes free of 5632",
                         (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
            }
            stack_margin_task_exit(&s_ota_confirm_task); /* UB-01 */
            vTaskDelete(NULL);
            return;
        }

        if (!warned && (xTaskGetTickCount() - start) > pdMS_TO_TICKS(MAIN_OTA_CONFIRM_WARN_MS)) {
            ESP_LOGW(MAIN_TAG, "boot confirm not complete %lu ms after boot: nvs_ok=%d web_ok=%d "
                          "ota_ok=%d mark_valid=%d guard_clear=%d (safety_link_up=%d, informational "
                          "only) -- retrying every %d ms; the image stays PENDING_VERIFY and this "
                          "boot counted as unconfirmed until it succeeds",
                     (unsigned long)MAIN_OTA_CONFIRM_WARN_MS, (int)st.nvs_ok, (int)st.web_ok,
                     (int)st.ota_ok, (int)st.mark_valid_done, (int)st.clear_done,
                     (int)sctx.link_up, MAIN_OTA_CONFIRM_POLL_MS);
            warned = true;
        }

        vTaskDelay(pdMS_TO_TICKS(MAIN_OTA_CONFIRM_POLL_MS));
    }
}

void main_network_http_bringup(main_boot_ctx_t *ctx)
{
    // --- Dashboard HTTP API (live status + manual relay control) -----------
    // Registers on the httpd instance wifi_prov_start() already brought up
    // (main_boot_early.c) -- if that failed (no Wi-Fi this boot), this just
    // logs and is skipped like every other bring-up step here; a dashboard
    // nobody can reach over Wi-Fi is not a reason to fail app_main. Reads the
    // same kio/thermo_bus this file owns rather than duplicating them, and
    // reuses the safety pointer for the same relay_authority gate the UART
    // bridge uses below.
    ctx->dash_err = dashboard_http_start(ctx->io_ready ? &ctx->kio : NULL,
                                          ctx->thermo_bus.initialized ? &ctx->thermo_bus : NULL,
                                          ctx->safety_err == ESP_OK ? ctx->safety : NULL);
    if (ctx->dash_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "dashboard_http_start failed: %s -- no dashboard this boot",
                 esp_err_to_name(ctx->dash_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // TODO.md 10.7: board-health IC temperature JSON, deliberately its own
    // route rather than folded into /api/status above -- kiln-process temp
    // and board-health temp are different audiences and mixing them was
    // exactly what 10.7 said to avoid. Same thermo_bus pointer as
    // dashboard_http_start() just above (this module borrows it to call
    // MAX31856_read_all() itself per request rather than owning the bus);
    // esp32_c is independent of thermo_bus and already came up in
    // board_temps_start() (main_boot_early.c).
    esp_err_t board_temps_http_err = board_temps_http_start(ctx->thermo_bus.initialized ? &ctx->thermo_bus : NULL);
    if (board_temps_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "board_temps_http_start failed: %s -- no /api/board_temps or /board_temps "
                      "page this boot", esp_err_to_name(board_temps_http_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // --- Settings/Profiles HTTP pages (TODO.md sections 3 and 5) -----------
    // Pure config CRUD -- none of these take hardware pointers, they only
    // need the shared httpd instance above. Each failure is logged and
    // skipped, same non-fatal convention as dashboard_http_start: a missing
    // settings page is never a reason to fail app_main or touch the
    // control/safety path.
    // 2026-08-21, ROADMAP.md "a real shared temperature-unit setting":
    // dashboard_http_start() was already called above this block, but it
    // only registers the handler here -- it does not read unit_pref_get()
    // until the first request actually arrives (dashboard_get_status()),
    // and the LCD's first redraw tick is likewise well after app_main
    // returns, so loading the preference here (before either can be polled)
    // is still in time for both. Same non-fatal convention as every module
    // in this block: a failed load means Celsius for this boot only, never a
    // reason to fail app_main.
    esp_err_t unit_pref_err = unit_pref_start();
    if (unit_pref_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "unit_pref_start failed: %s -- defaulting to Celsius this boot",
                 esp_err_to_name(unit_pref_err));
        startup_fault_note(STARTUP_FAULT_SETTINGS_STORE);
    }

    // 2026-09-02, forthcoming "ramp assist" feature: same non-fatal, load-
    // before-first-poll placement as unit_pref_start() just above -- a
    // failed load leaves ramp_assist_cfg_enabled() at its safe default
    // (disabled) for this boot only, never a reason to fail app_main.
    esp_err_t ramp_assist_err = ramp_assist_cfg_start();
    if (ramp_assist_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "ramp_assist_cfg_start failed: %s -- ramp assist stays disabled this boot",
                 esp_err_to_name(ramp_assist_err));
        startup_fault_note(STARTUP_FAULT_SETTINGS_STORE);
    }

    // docs/GITHUB_RELEASE_UPDATE_PLAN.md WP9: the persisted update repo. Same
    // non-fatal, load-before-first-reader placement; a failed load leaves the
    // compiled-in default repo in effect for this boot.
    (void)update_settings_start();

    esp_err_t zones_err = zones_http_start();
    if (zones_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "zones_http_start failed: %s -- no Thermocouples & Zones page this boot",
                 esp_err_to_name(zones_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }
    // PID_EXPANSION_PLAN.md 3.3, U2: adaptive_tune.c's per-zone opt-in flags
    // now live in the zone config blob zones_http_start() just loaded (or
    // failed to -- either way, s_zones.cfg is in a defined, safe-default
    // state by the time this returns, same as every other module's non-
    // fatal load above). MUST run after zones_http_start(), never before --
    // adaptive_tune_init() (profile_executor_start(), main_control_bringup.c)
    // runs too early for it; see adaptive_tune_load_enable_flags()'s own
    // comment for the ordering evidence. Non-fatal like every settings-load
    // call in this block: this function has no failure mode that stops
    // app_main, only zones left at their struct-zero (opted-out) default if
    // something upstream never loaded.
    adaptive_tune_load_enable_flags();
    // 2026-08-27+2 (Tasks 1/2/3): the per-zone current sweep, the runtime
    // CT-to-zone mapping check, and the read-only safety-processor wiring
    // display all need real hardware, which zones_http_start() itself
    // deliberately does not take (pure config CRUD -- see its own comment).
    // Same io/thermo_bus/safety pointers as dashboard_http_start()/
    // ota_http_start() above, same NULL-tolerant convention: called
    // unconditionally, even if zones_http_start() itself failed to register
    // its HTTP routes, so the underlying state (sweep refusal, safety
    // wiring) is still correct for whichever caller (MCP, a future retry)
    // reaches it.
    zones_http_set_hw(ctx->io_ready ? &ctx->kio : NULL, ctx->thermo_bus.initialized ? &ctx->thermo_bus : NULL,
                      ctx->safety_err == ESP_OK ? ctx->safety : NULL);
    // The shipped Digital Fire schedule catalogue's persisted hidden-mask.
    // Must load before profiles_http_start() registers the read paths that
    // consult it, or the first listing after boot would show hidden entries.
    // Non-fatal like every settings module here: a failed load means the
    // catalogue simply shows everything this boot.
    esp_err_t builtin_err = profiles_builtin_start();
    if (builtin_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "profiles_builtin_start failed: %s -- built-in schedules shown unfiltered this boot",
                 esp_err_to_name(builtin_err));
        startup_fault_note(STARTUP_FAULT_SETTINGS_STORE);
    }
    // The operator's persisted "favorite" marks, on both saved slots and
    // shipped catalogue entries. Must load before profiles_http_start()
    // registers the read path that reports them, for the same reason the
    // hidden-mask above must. Non-fatal in the same way: a failed load means
    // nothing shows as favorited this boot, and nothing is lost -- a
    // favorite is a shortcut, never the profile's only home.
    // Copy any legacy NVS live-edit record / working profile into cfg once
    // (owner decision 2026-10-07); never erases NVS, never fatal.
    live_profile_start();
    esp_err_t fav_err = profiles_favorites_start();
    if (fav_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "profiles_favorites_start failed: %s -- favorites unresolved (the next favorite POST retries the read)",
                 esp_err_to_name(fav_err));
        startup_fault_note(STARTUP_FAULT_SETTINGS_STORE);
    }
    esp_err_t profiles_err = profiles_http_start();
    if (profiles_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "profiles_http_start failed: %s -- no Profiles page this boot",
                 esp_err_to_name(profiles_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }
    // docs/LIVE_PROFILE_EDIT.md pass 2: must run after profiles_http_start()
    // just above -- calls the same profiles_http_get()/profiles_http_save()
    // seam.
    esp_err_t profiles_live_err = profiles_live_http_start();
    if (profiles_live_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "profiles_live_http_start failed: %s -- no live profile editing this boot",
                 esp_err_to_name(profiles_live_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }
    // Must run AFTER profiles_http_start() just above -- see
    // profiles_export_http.h's own comment: both handlers read/write the
    // NVS-backed slot state that call just loaded.
    esp_err_t profiles_export_err = profiles_export_http_start();
    if (profiles_export_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "profiles_export_http_start failed: %s -- no single-profile export/import this boot",
                 esp_err_to_name(profiles_export_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // TODO.md 8.1: the explicit-scope reset/factory-default endpoint. Only
    // needs the shared httpd instance -- no hardware pointers, same as the
    // settings pages just above -- and is likewise never a reason to fail
    // app_main.
    esp_err_t factory_reset_err = factory_reset_http_start();
    if (factory_reset_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "factory_reset_http_start failed: %s -- no reset/factory-default endpoint this boot",
                 esp_err_to_name(factory_reset_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // Owner request 2026-09-08: a non-destructive "reboot both processors"
    // item in the same reset menu, for clearing stuck state (e.g. an S6a
    // trip) without JTAG. Same safety pointer as ota_http_start() above, so
    // the ANNOUNCE_REBOOT courtesy notice reaches the real link handle.
    esp_err_t sw_reset_err = sw_reset_http_start(ctx->safety_err == ESP_OK ? ctx->safety : NULL);
    if (sw_reset_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "sw_reset_http_start failed: %s -- no sw-reset endpoint this boot",
                 esp_err_to_name(sw_reset_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // cfg_fs_mount_device() (main_boot_early.c) may have refused to
    // auto-format the `cfg` partition because its content scan found
    // evidence of real data -- this is the operator-facing surface for that
    // refusal (GET status + explicit-confirm POST), see
    // cfg_fs_format_http.h's own comment.
    esp_err_t cfg_fs_format_http_err = cfg_fs_format_http_start();
    if (cfg_fs_format_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "cfg_fs_format_http_start failed: %s -- no format-confirmation endpoint this boot",
                 esp_err_to_name(cfg_fs_format_http_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // WP9: the persisted update repo's ADMIN GET/POST route. Registered independently of
    // the stage partition, so it exists even on a board with no `stage`.
    esp_err_t update_settings_http_err = update_settings_http_start();
    if (update_settings_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "update_settings_http_start failed: %s -- no update-settings endpoint this boot",
                 esp_err_to_name(update_settings_http_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // docs/GITHUB_RELEASE_UPDATE_PLAN.md WP4: the update stager's three ADMIN
    // routes. ESP_ERR_NOT_FOUND is a board still on the pre-WP2 partition
    // table (no `stage`), an expected, non-fault state.
    esp_err_t update_http_err = update_http_start();
    if (update_http_err == ESP_ERR_NOT_FOUND) {
        ESP_LOGW(MAIN_TAG, "update_http_start: no stage partition -- update staging unavailable this boot");
    } else if (update_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "update_http_start failed: %s -- no update-stage endpoints this boot",
                 esp_err_to_name(update_http_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // Unattended install of the staged update (POST /api/update/install, GET /api/update/status).
    esp_err_t update_install_http_err = update_install_http_start();
    if (update_install_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "update_install_http_start failed: %s -- no install endpoint this boot",
                 esp_err_to_name(update_install_http_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // TODO.md 8.2's boot-time report: capture AFTER every module above that
    // owns an NVS partition (wifi_prov_start() in main_boot_early.c,
    // relay_cycles_init(), zones/profiles_http_start() just above) has
    // already run its own nvs_partition_init() -- this only observes what
    // those calls established, it does not itself mount or erase anything.
    nvs_report_capture();

    // TODO.md 8.2's boot-time report -- kept here (its original spot); the
    // OTA rollback confirmation task that used to be kicked off right after
    // it now starts further below, after ota_http_start(), because it needs
    // that call's result too (see boot_confirm_is_healthy()/ota_ok).

    // TODO.md 8.3: the "is this kiln ready to fire?" status page. Read-only
    // aggregator over the getters every module above already exposes --
    // registered last among the settings pages so every fact it can report
    // (zones_config_is_valid(), nvs_report_get(), dashboard_http_get_hw_ready(),
    // etc.) reflects this boot's actual state rather than a partial one.
    esp_err_t readiness_err = readiness_http_start();
    if (readiness_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "readiness_http_start failed: %s -- no readiness page this boot",
                 esp_err_to_name(readiness_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // SETUP_WIZARD.md step 3: the /setup page shell. Registered right
    // after readiness for the same reason -- no ordering dependency, the
    // page is static markup/JS that reads GET /api/readiness (just started
    // above) and GET /api/setup/progress (a later step's endpoint) entirely
    // client-side.
    esp_err_t setup_wizard_err = setup_wizard_http_start();
    if (setup_wizard_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "setup_wizard_http_start failed: %s -- no /setup page this boot",
                 esp_err_to_name(setup_wizard_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // SETUP_WIZARD.md implementation step 2: GET/POST
    // /api/setup/progress, the endpoint the /setup page shell just started
    // above already fetches. Registered right after it for the same
    // "no ordering dependency, just keep the two together" reason --
    // setup_progress_http_start() also loads/migrates the persisted
    // wizard-progress NVS record (setup_wizard_progress_start()).
    esp_err_t setup_progress_err = setup_progress_http_start();
    if (setup_progress_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "setup_progress_http_start failed: %s -- no /api/setup/progress endpoint this boot",
                 esp_err_to_name(setup_progress_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // log_http.c: read-back for the firing/autotune logs log_store_mount.c
    // persists to flash (GET /api/logs/firing, GET /api/logs/autotune).
    // Registered here alongside the other read-only status pages -- no
    // ordering dependency on anything else, and it lives in its own file
    // rather than dashboard_http.c (owned by parallel work at the time this
    // was added).
    esp_err_t log_http_err = log_http_start();
    if (log_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "log_http_start failed: %s -- no /api/logs/* endpoints this boot",
                 esp_err_to_name(log_http_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // adaptive_tune_http.c: GET /api/adaptive_tune (status, all zones), POST
    // /api/adaptive_tune/enable -- the operator's only way to reach Phase 7d
    // continuous tuning (adaptive_tune.c). Registered here, after profile_
    // executor_start() (main_control_bringup.c) has already called
    // adaptive_tune_init() to load the persisted opt-in mask, and alongside
    // the other read-mostly status APIs -- no ordering dependency beyond the
    // shared httpd server already being up, same as log_http_start() just
    // above.
    esp_err_t adaptive_tune_http_err = adaptive_tune_http_start();
    if (adaptive_tune_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "adaptive_tune_http_start failed: %s -- no /api/adaptive_tune* endpoints this boot",
                 esp_err_to_name(adaptive_tune_http_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // UI_PLAN.md "page structure rework" section: /diagnostics, /diagnostics/
    // thermo and /safety -- the four LCD pages (diagnostics + board health
    // merged into one web page, thermo faults, safety) that had no web
    // equivalent at all until this pass. Takes no hardware pointers -- these
    // are static pages that poll the existing GET /api/status and
    // GET /api/board_temps endpoints client-side, same "pure page, no
    // server-side data gathering of its own" shape as readiness_http_start()
    // just above. Registered right after readiness for the same reason: no
    // ordering dependency on anything below it, so placement only matters for
    // reading this boot sequence top-to-bottom.
    // link_reply_us (HW_ABSTRACTION.md "Still open") reads safety_link_get_
    // stats() directly -- same safety pointer/NULL-tolerant convention as
    // dashboard_http_start() above.
    esp_err_t diagnostics_err = diagnostics_http_start(ctx->safety_err == ESP_OK ? ctx->safety : NULL);
    if (diagnostics_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "diagnostics_http_start failed: %s -- no /diagnostics, /diagnostics/thermo "
                      "or /safety page this boot", esp_err_to_name(diagnostics_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // FLASH_BUDGET.md section 8 item 3: GET /api/partitions reports
    // the live partition table this running app is actually using (see
    // partition_info_http.h's header comment for why this replaced a JTAG
    // flash read at 0x8000, which does not work on this chip). No hardware
    // pointers needed, registered right after diagnostics for the same
    // "no ordering dependency" reason as everything else in this block.
    esp_err_t partition_info_err = partition_info_http_start();
    if (partition_info_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "partition_info_http_start failed: %s -- no /api/partitions this boot",
                 esp_err_to_name(partition_info_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // ITER_TUNE_REDESIGN.md sec 8 row 7: persistence + read/restore
    // surface for the iter_tune decision core. Same "no ordering
    // dependency" placement as everything else in this block -- iter_tune
    // itself stays unwired from profile_executor.c pending owner sign-off
    // (sec 9.3), so this route pair is the only production caller and only
    // ever reads a persisted anchor/baseline back into zones_config_set_pid().
    esp_err_t iter_tune_http_err = iter_tune_http_start();
    if (iter_tune_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "iter_tune_http_start failed: %s -- no /api/iter_tune/* this boot",
                 esp_err_to_name(iter_tune_http_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // FILESYSTEM.md "Dual-write window" section: GET /api/dualwrite_window
    // reports progress toward the owner-approved dual-write closure criterion
    // (20 consecutive clean boots + one file-backed firing + one verified
    // restore round trip), and POST .../restore_verified lets PC-side backup
    // tooling attest the restore leg. Also runs the once-per-boot clean/
    // unclean check (dualwrite_window_boot_check()) -- see that function's own
    // doc comment for why here rather than main_boot_early.c. Same "pure
    // page/small endpoint, no ordering dependency" placement as everything
    // else in this block.
    esp_err_t dualwrite_window_err = dualwrite_window_http_start();
    if (dualwrite_window_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "dualwrite_window_http_start failed: %s -- no /api/dualwrite_window this boot",
                 esp_err_to_name(dualwrite_window_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // UI_PLAN.md "web page structure" section, items 2-4: the settings hub
    // and the manual-relay page that finally split main_page.html apart --
    // that file kept its own inline Settings block, Danger zone, and
    // per-relay toggles even after the diagnostics/safety pages above
    // shipped. Same "pure page, no server-side data gathering of its own"
    // shape as diagnostics_http_start() just above, registered right after
    // it for the same reason (no ordering dependency on anything below).
    esp_err_t settings_err = settings_http_start();
    if (settings_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "settings_http_start failed: %s -- no /settings or "
                      "/settings/display page this boot", esp_err_to_name(settings_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // WEB_AUTH_PLAN.md items 10/11: installs the real security_backend_
    // vtable and registers POST /api/auth/bootstrap_password -- the sole
    // consumer of web_auth_admin_bootstrap_needed() (net/web_auth_session.h).
    // Non-fatal on failure, same convention as every other *_http_start()
    // call in this block: a board that fails this registration still boots
    // with the Dashboard viewable, just without a way to bootstrap an
    // administrator credential until the next successful boot.
    esp_err_t security_backend_err = security_backend_web_auth_start();
    if (security_backend_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "security_backend_web_auth_start failed: %s -- no "
                      "/api/auth/bootstrap_password route this boot", esp_err_to_name(security_backend_err));
        startup_fault_note(STARTUP_FAULT_WEB_AUTH_ROUTES);
    }

    // WEB_AUTH_PLAN.md section 6: the admin password/settings page --
    // GET /settings/security, GET /api/auth/config, POST /api/auth/security.
    // Registered after security_backend_web_auth_start() so the real vtable
    // is already installed by the time this page's first request can
    // arrive. Non-fatal on failure, same convention as the rest of this
    // block: a board that fails this registration still boots, just
    // without a way to change credentials/policy via the web UI until the
    // next successful boot.
    esp_err_t security_http_err = security_http_start();
    if (security_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "security_http_start failed: %s -- no /settings/security "
                      "page this boot", esp_err_to_name(security_http_err));
        startup_fault_note(STARTUP_FAULT_WEB_AUTH_ROUTES);
    }

    // WEB_AUTH_PLAN.md section 6: the browser-side login -- GET /login and
    // POST /api/auth/login. Non-fatal on failure, same convention as every
    // other *_http_start() call in this block: a board that fails this
    // registration still boots, just with no way for a browser to
    // authenticate until the next successful boot.
    esp_err_t web_auth_login_err = web_auth_login_http_start();
    if (web_auth_login_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "web_auth_login_http_start failed: %s -- no /login or "
                      "/api/auth/login route this boot", esp_err_to_name(web_auth_login_err));
        startup_fault_note(STARTUP_FAULT_WEB_AUTH_ROUTES);
    }

    // docs/TOTP_PASSWORD_RESET_PLAN.md WT-A part 2: TOTP enrollment/status
    // (ADMIN) and the /api/auth/forgot + /api/auth/reset password-reset flow
    // (OPEN). Registered after security_backend_web_auth_start() so
    // reset_post_handler()'s security_backend_get_vtable()->set_web_password()
    // call reaches the real vtable, same ordering requirement as
    // security_http_start() above. Non-fatal on failure, same convention as
    // every other *_http_start() call in this block.
    esp_err_t auth_totp_err = auth_totp_http_start();
    if (auth_totp_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "auth_totp_http_start failed: %s -- no TOTP enrollment or "
                      "password-reset routes this boot", esp_err_to_name(auth_totp_err));
        startup_fault_note(STARTUP_FAULT_WEB_AUTH_ROUTES);
    }

    // WEB_AUTH_PLAN.md section 8, web-GUI half: the inactivity lock's status
    // poll and explicit "stay unlocked" extend. Non-fatal on failure, same
    // convention as the rest of this block.
    esp_err_t web_auth_session_status_err = web_auth_session_status_http_start();
    if (web_auth_session_status_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "web_auth_session_status_http_start failed: %s -- no "
                      "/api/auth/session route this boot", esp_err_to_name(web_auth_session_status_err));
        startup_fault_note(STARTUP_FAULT_WEB_AUTH_ROUTES);
    }

    // CommonFW/docs/UPDATE_PROTOCOL.md section 1 / TODO.md 9.4: the OTA/
    // factory-reset/sw-reset routes, plus the interlock check and update
    // mutex (ota_interlock.{h,c}, ota_http_check_interlocks()/
    // _update_try_begin()/_update_end()). Auth is ROUTE_TIER_ADMIN alone
    // (the AP-password HMAC scheme this comment used to describe was
    // retired 2026-09-29, WEB_AUTH_PLAN.md item 2b); the interlock
    // precondition logic is host-tested (App/test/test_ota_interlock.c).
    // Same io/thermo_bus/safety pointers as dashboard_http_start() just
    // above, for the same reason: the interlock's per-zone checks read
    // hardware state directly rather than through profile_executor, so they
    // see the truth whether or not a profile happens to be running.
    esp_err_t ota_http_err = ota_http_start(ctx->io_ready ? &ctx->kio : NULL,
                                            ctx->thermo_bus.initialized ? &ctx->thermo_bus : NULL,
                                            ctx->safety_err == ESP_OK ? ctx->safety : NULL);
    if (ota_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "ota_http_start failed: %s -- OTA/factory-reset/sw-reset routes not registered this boot",
                 esp_err_to_name(ota_http_err));
        startup_fault_note(STARTUP_FAULT_OTA_ROUTES);
    }

    // TODO.md 9.2 / UPDATE_PROTOCOL.md sec 3: kick off OTA rollback
    // confirmation now that NVS's mounted state, the web server's start
    // result, AND ota_http_start()'s own result all exist to capture. See
    // main_ota_rollback_confirm_task() above for why this is a background
    // poller and not an inline call here, and boot_confirm_is_healthy()
    // (boot_guard.h) for what "healthy" means as of this pass. Moved here
    // (from right after nvs_report_capture(), a few hundred lines above)
    // specifically because ota_ok needs ota_http_err, which does not exist
    // until this line.
    {
        size_t                       nvs_section_count = 0;
        const nvs_report_section_t *nvs_sections = nvs_report_get(&nvs_section_count);
        bool                         nvs_ok = (nvs_section_count > 0);
        for (size_t i = 0; i < nvs_section_count; i++) {
            if (!nvs_sections[i].mounted) {
                nvs_ok = false;
            }
        }

        main_ota_confirm_ctx_t *ota_ctx = calloc(1, sizeof(*ota_ctx));
        if (ota_ctx) {
            ota_ctx->safety = (ctx->safety_err == ESP_OK) ? ctx->safety : NULL;
            ota_ctx->nvs_ok = nvs_ok;
            ota_ctx->web_ok = (ctx->dash_err == ESP_OK);
            ota_ctx->ota_ok = (ota_http_err == ESP_OK);
            if (xTaskCreate(main_ota_rollback_confirm_task, "ota_confirm", 5632, ota_ctx,
                             tskIDLE_PRIORITY + 1, &s_ota_confirm_task) != pdPASS) {
                s_ota_confirm_task = NULL;
                ESP_LOGE(MAIN_TAG, "Failed to start OTA rollback confirmation task -- this image "
                              "will stay PENDING_VERIFY for the rest of this boot, and boot_guard's "
                              "counter will not be cleared this boot either");
                startup_fault_note(STARTUP_FAULT_OTA_CONFIRM);
                free(ota_ctx);
            } else {
                /* 5632 must match the xTaskCreate stack literal above (check_stack_margin_registration.ps1
                 * compares them). The task loops until boot_guard's clear verifies, so it needs a measured margin. */
                stack_margin_register("ota_confirm", &s_ota_confirm_task, 5632);
            }
        } else {
            ESP_LOGE(MAIN_TAG, "OTA rollback confirmation context alloc failed -- this image "
                          "will stay PENDING_VERIFY for the rest of this boot, and boot_guard's "
                          "counter will not be cleared this boot either");
            startup_fault_note(STARTUP_FAULT_OTA_CONFIRM);
        }
    }

    // Rule evaluator (rules_task.c/rules_http.c) was deleted 2026-08-27:
    // relay/IO control moved into firing profiles as segments (see
    // profile_executor.c's io_seg_* machinery and its guard-9 watchdog,
    // which now covers the stale-tick force-off this task used to do) per
    // the owner's "instead of the relays and rules section I want them to be
    // part of the profile" request.

    // Owner-report (2026-08-21 follow-up): saved "kiln config" slots --
    // whole-zones-config snapshots, named, cloneable, switchable -- that
    // must survive a programming cycle like every other user-set parameter
    // here. kiln_cfg_store_init() must run AFTER zones_http_start() (already
    // called above): its boot-time active-config restore falls back to
    // whatever zones_http_start() already loaded on its own if nothing (or
    // an invalid something) is marked active, and that fallback is only
    // correct if a real zones config load already happened. kiln_cfg_http_start()
    // must run AFTER ota_http_start() just above: its apply handler calls
    // ota_http_check_interlocks(), which needs the io/thermo_bus/safety
    // pointers ota_http_start() just stashed -- same ordering reasoning
    // backup_http_start()'s own comment below gives for the identical call.
    esp_err_t kiln_cfg_store_err = kiln_cfg_store_init();
    if (kiln_cfg_store_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "kiln_cfg_store_init failed: %s -- saved kiln configs unavailable this boot",
                 esp_err_to_name(kiln_cfg_store_err));
        startup_fault_note(STARTUP_FAULT_SETTINGS_STORE);
    }
    autotune_engine_boot_config_ready(kiln_cfg_store_err == ESP_OK); /* the zones config is final for this boot: a persisted all-zones autotune result may be restored */
    /* Spare-relay aux outputs (docs/SPARE_RELAY_ONOFF_PLAN.md WP-2). MUST run AFTER
     * kiln_cfg_store_init() just above: that call re-imports the active kiln package and
     * can change zone relay_masks, and the aux store reconciles itself against the zones
     * union at load. relay_names_load()/zones_http_start() are too early (union still 0).
     * It also registers the zones-validate aux provider, so that import can never fail
     * (and clear the active package id) over a conflict the reconcile has not yet
     * resolved. A route-registration failure is non-fatal: the store and provider are
     * already live, only the three /api/aux_outputs routes 404 this boot. */
    esp_err_t aux_outputs_err = aux_outputs_http_start();
    if (aux_outputs_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "aux_outputs_http_start failed: %s -- no /api/aux_outputs routes this boot",
                 esp_err_to_name(aux_outputs_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }
    /* Electricity rate schedule (ROADMAP row COST r1): store + GET/POST /api/rates. Needs the cfg partition mounted
     * (long since true here) and the HTTP server; a route failure is non-fatal, the store is live either way. */
    esp_err_t energy_rates_err = energy_rates_http_start();
    if (energy_rates_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "energy_rates_http_start failed: %s -- no /api/rates routes this boot",
                 esp_err_to_name(energy_rates_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }
    /* Per-run energy buckets (ROADMAP row COST e2): GET /api/run_energy, read only. */
    esp_err_t run_energy_http_err = run_energy_http_start();
    if (run_energy_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "run_energy_http_start failed: %s -- no /api/run_energy route this boot",
                 esp_err_to_name(run_energy_http_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }
    /* docs/KILN_PROFILES_PLAN.md item 5 / section 4.4. Boot recovery for an
     * interrupted two-processor swap is NOT called here -- it runs as the
     * swap worker task's first act, before that task takes any job (see
     * kiln_cfg_swap_worker.c). Two reasons, either sufficient: called inline
     * on the `main` task it contributed a 4928 B frame plus the safety-link
     * push chain beneath it, overflowing main's stack budget
     * (check_main_task_stack_budget.ps1); and it performs a full re-push and
     * verify against the Pico, a multi-second-to-minutes UART exchange that
     * has no business stalling the rest of boot bringup -- including the
     * HTTP server that is the operator's only way to see it happening.
     * kiln_cfg_swap_worker_start() below is therefore also what schedules
     * recovery, and it is started AFTER kiln_cfg_store_init() just above
     * (kiln_cfg_swap.h states that ordering explicitly -- recovery reads and
     * may rewrite the slot store) and after main_control_bringup.c's
     * kiln_cfg_swap_set_link(). */

    /* The dedicated task that runs kiln_cfg_swap_apply() -- NOT the httpd
     * worker and NOT the flash worker; kiln_cfg_swap_worker.h carries both
     * exclusions and the stack arithmetic behind them. Started BEFORE
     * kiln_cfg_http_start() below so the apply route is never live with no
     * worker behind it. A failure here is logged, not fatal: the apply
     * route then refuses every request with that reason, rather than
     * accepting one and silently doing nothing. */
    esp_err_t kiln_cfg_swap_worker_err = kiln_cfg_swap_worker_start();
    if (kiln_cfg_swap_worker_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "kiln_cfg_swap_worker_start failed: %s -- applying a saved kiln config is "
                      "unavailable this boot (reading, saving and exporting still work)",
                 esp_err_to_name(kiln_cfg_swap_worker_err));
        startup_fault_note(STARTUP_FAULT_KILN_CFG_SWAP);
    }

    esp_err_t kiln_cfg_http_err = kiln_cfg_http_start();
    if (kiln_cfg_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "kiln_cfg_http_start failed: %s -- no /api/kiln_configs this boot",
                 esp_err_to_name(kiln_cfg_http_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // TODO.md 0.5 / UI_PLAN.md's settings+profile import/export, unified into
    // one Backup & Restore page (backup_http.c). Registered AFTER
    // ota_http_start() just above, deliberately: its import handler calls
    // ota_http_check_interlocks() before writing anything, which reads the
    // io/thermo_bus/safety pointers ota_http_start() just stashed -- calling
    // it before that point would see stale/unset state.
    esp_err_t backup_err = backup_http_start();
    if (backup_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "backup_http_start failed: %s -- no /settings/backup page this boot",
                 esp_err_to_name(backup_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    /* Safety-processor commissioning (SaftyFW/docs/COMMISSIONING.md). The
     * store is the ESP's CACHE of parameters that live on the Pico; the Pico's
     * own config_store is the source of truth, and the config_crc carried on
     * every FW_VERSION frame is what decides whether this cache is current.
     * Init before the HTTP half so a request arriving immediately after
     * registration finds a loaded (or honestly-empty) cache rather than
     * uninitialised state.
     *
     * `safety` may be NULL here -- safety_link_start() is allowed to fail this
     * boot (see its own error path above, which logs that the isolated fault
     * line is unavailable and carries on). safety_cfg_http_start() takes it as
     * link_or_null precisely so the page still serves in that case, showing
     * link_up=false and its cached values marked stale, instead of the route
     * silently not existing. A missing page and a dead link look identical
     * from a browser, and only one of them is the truth. */
    esp_err_t safety_cfg_store_err = safety_cfg_store_init();
    if (safety_cfg_store_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "safety_cfg_store_init failed: %s -- safety commissioning cache "
                      "unavailable this boot (values will refetch from the Pico)",
                 esp_err_to_name(safety_cfg_store_err));
        startup_fault_note(STARTUP_FAULT_SETTINGS_STORE);
    }
    ct_leak_alarm_service_bind(ctx->io_ready ? &ctx->kio : NULL); /* H9 CT alarm: full relay shadow */
    esp_err_t safety_cfg_http_err =
        safety_cfg_http_start(ctx->safety_err == ESP_OK ? ctx->safety : NULL,
                               ctx->io_ready ? &ctx->kio : NULL);
    (void)ct_guided_cal_http_start(ctx->safety_err == ESP_OK ? ctx->safety : NULL);
    if (safety_cfg_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "safety_cfg_http_start failed: %s -- no /safety/commissioning this boot",
                 esp_err_to_name(safety_cfg_http_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    /* GET /api/saftyfw_stack_margin -- surfaces the Pico's nine live
     * per-task stack high-water marks (safety_link_get_stack_margin(),
     * docs/audits/saftyfw_live_stack_reporting_impl_2026-09-14.md). Its own
     * route, not folded into /safety/commissioning or /api/zones* -- this
     * is safety-processor task data, unrelated to either. Same
     * `ctx->safety_err == ESP_OK ? ctx->safety : NULL` link-or-null
     * pattern as safety_cfg_http_start() just above, for the same reason:
     * the route must exist and report link_up=false rather than vanish
     * when the isolated fault line failed to come up this boot. */
    esp_err_t safety_stack_margin_http_err =
        safety_stack_margin_http_start(ctx->safety_err == ESP_OK ? ctx->safety : NULL);
    if (safety_stack_margin_http_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "safety_stack_margin_http_start failed: %s -- no /api/saftyfw_stack_margin this boot",
                 esp_err_to_name(safety_stack_margin_http_err));
        startup_fault_note(STARTUP_FAULT_HTTP_ROUTES);
    }

    // Development-only /api/sim (fault injection into the simulated plant).
    // Compiles to a no-op returning ESP_OK unless CONFIG_KILNCTL_SIM_PLANT --
    // there is no way to reach this endpoint from a production image.
    esp_err_t sim_err = sim_backend_register_http();
    if (sim_err != ESP_OK) {
        ESP_LOGW(MAIN_TAG, "sim_backend_register_http failed: %s -- no /api/sim this boot",
                 esp_err_to_name(sim_err));
    }

    main_heap_stage("http_handlers");

    static monitor_task_t monitor;
    monitor_task_init(&monitor, &ctx->expander.owner.task_handle);
    if (monitor_task_start(&monitor) != pdPASS) {
        ESP_LOGE(MAIN_TAG, "Failed to start heartbeat monitor task");
        startup_fault_note(STARTUP_FAULT_HEARTBEAT_MONITOR);
        /* MED-1: no heartbeat monitor means nothing feeds the RTC watchdog and the chip
         * resets ~20 s after boot. Never confirm such a boot, so the boot_guard counter
         * climbs and the board reaches recovery instead of reset-looping. */
        boot_guard_confirm_withhold();
    }

    // --- PC link -----------------------------------------------------------
    // NOTE (2026-08-19): this block used to `return;` from app_main on
    // either failure below, which silently skipped EVERY subsequent line in
    // this function -- including lvgl_port_start(). On a bench where the
    // PC<->ESP USB-serial UART is the thing that's actually broken (a known,
    // separate, already-documented fault -- see ROADMAP.md M1's bench-state
    // notes), that meant a dead PC cable also took down the local LCD UI,
    // which has no dependency on the PC link at all. A board that can't be
    // driven from a PC should still show its own screen; per this file's own
    // "non-fatal like everything else in app_main" convention (see the
    // Wi-Fi/mDNS/I2C comments in main_boot_early.c), a missing PC link is
    // exactly that kind of independent, non-fatal peripheral, not a reason
    // to abort boot. pc_link_ready gates only the uart_proto-dependent
    // bridge tasks in main_bridges_bringup.c; lvgl_port_start() and the
    // fail-safe link watchdog there do not take uart_proto and are
    // unaffected either way.
    ctx->pc_link_ready = false;
    esp_err_t uart_err = uart_owner_init(&ctx->uart_owner, UART_OWNER_PORT_NUM, UART_OWNER_TX_IO,
                                          UART_OWNER_RX_IO, UART_OWNER_BAUD_RATE,
                                          UART_OWNER_QUEUE_LEN, UART_OWNER_TASK_PRIORITY,
                                          UART_OWNER_STACK_SIZE, tskNO_AFFINITY);
    if (uart_err != ESP_OK) {
        ESP_LOGE(MAIN_TAG, "uart_owner_init failed: %s", esp_err_to_name(uart_err));
        /* No PC link will ever come up. Relays go to their safe state right
         * here rather than waiting on the link watchdog further down (which
         * needs a link to watch and will never get one) -- otherwise the
         * board sits with whatever the expander's power-on latch left
         * energized. Local UI/display bring-up continues below regardless. */
        main_kiln_enter_safe_state(ctx->io_ready ? &ctx->kio : NULL, ctx->safety, ctx->safety_err == ESP_OK,
                              SAFETY_FAULT_SRC_PC_LINK | SAFETY_FAULT_SRC_APP,
                              "the PC link UART could not be opened");
    } else {
        /* TODO.md section 13: internal-only (plain xTaskCreatePinnedToCore(),
         * no MALLOC_CAP_SPIRAM) and a named candidate for the DRAM-trough
         * investigation. Registering here, against the SAME
         * &ctx->uart_owner.event_task_handle field uart_owner_init() just
         * filled in, not a copy -- see stack_margin.h's registration comment
         * for why that indirection matters. (2026-09-06 uart collapse:
         * uart_owner_task()/task_handle -- the request-queue worker -- were
         * deleted, since uart_owner_transfer() had zero real callers; only
         * the event task remains.) The safety-link UART also runs this same
         * uart_owner.c code (safety_link.c's uart_owner_init() call) but is
         * deliberately NOT registered here: same task name, different
         * instance, and disambiguating them needs its own naming scheme --
         * left for whoever picks that up next rather than silently
         * conflated with the PC-link pair below. */
        stack_margin_register("uart_owner_evt_task", &ctx->uart_owner.event_task_handle, UART_OWNER_STACK_SIZE);
    }

    if (uart_err == ESP_OK) {
        uart_err = uart_protocol_init(ctx->uart_proto, &ctx->uart_owner, UART_PROTO_DEVICE_ESP,
                                       UART_PROTOCOL_TASK_PRIORITY, UART_PROTOCOL_STACK_SIZE,
                                       tskNO_AFFINITY);
        if (uart_err != ESP_OK) {
            ESP_LOGE(MAIN_TAG, "uart_protocol_init failed: %s", esp_err_to_name(uart_err));
            /* Same reasoning as the uart_owner_init failure above: the port
             * exists but nothing can be addressed over it, so no host will
             * ever command these relays. */
            main_kiln_enter_safe_state(ctx->io_ready ? &ctx->kio : NULL, ctx->safety, ctx->safety_err == ESP_OK,
                                  SAFETY_FAULT_SRC_PC_LINK | SAFETY_FAULT_SRC_APP,
                                  "the PC link protocol stack could not be started");
        } else {
            ctx->pc_link_ready = true;
            /* TODO.md section 13's third PC-link-side entry -- same
             * internal-only, plain xTaskCreatePinnedToCore() stack, same
             * "PC-link instance only, not the safety-link one" caveat as
             * uart_owner above. */
            stack_margin_register("uart_proto_rx", &ctx->uart_proto->rx_task_handle, UART_PROTOCOL_STACK_SIZE);
        }
    }

    /* ET-02: the IDF-owned "esp_timer" task (CONFIG_ESP_TIMER_TASK_STACK_SIZE) exists since startup;
     * register it once at boot so its high-water accumulates over every timer callback. */
    static TaskHandle_t s_esp_timer_task_handle;
    s_esp_timer_task_handle = xTaskGetHandle("esp_timer");
    if (s_esp_timer_task_handle != NULL) {
        stack_margin_register("esp_timer", &s_esp_timer_task_handle, CONFIG_ESP_TIMER_TASK_STACK_SIZE);
    } else {
        ESP_LOGW(MAIN_TAG, "esp_timer task not found; stack_margin row not registered");
    }

    main_heap_stage("uart_owner+proto");
}
