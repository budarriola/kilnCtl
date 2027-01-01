/* The home page's 1 Hz periodic refresh (ui_page_home.c) -- split out
 * 2026-09-04, ROADMAP.md M15's 1500-line item. ui_home_refresh_cb() repaints
 * every live number on the page (status text, safety-trip strip, lag
 * notice, progress bar, chart data/axes/legend, fire/pause buttons) from
 * the same plain-C getters dashboard_http.c's HTTP handlers call -- see
 * ui_page_home.c's own header comment for the full "why" history behind
 * each section below. See ui_page_home_internal.h for the shared
 * statics/prototypes this file reaches across the split. */
#include "../common/unit_text.h"
#include "zones_thermo_mask.h"
#include "persist_scratch.h" /* RAM-02: status structs from PSRAM, internal fallback */
#include "ui_page_home_internal.h"

/* The TCNOISE line takes turns with the progress block, so it is as high as the block (UI_PAGE_HOME_PROGRESS_WRAP_PX, ui_page_home_internal.h): swapping them never resizes the flex-grow chart. */
#include "profile_plan_remaining.h"
#include "profile_executor_weak_release.h" /* WZR_HEATWORK_END */
#include "autotune_engine.h" /* autotune_engine_allzones_active_unlocked(): Stop stays offered through the relay phase */
#include "ui_page_home_rail.h"
#include "run_state.h" /* run_state_boot_finish_short(): FSNOTICE-REBOOT */

/* Plan still to come from the present setpoint (times relative to now): PSRAM .bss
 * (200 B), so neither the 8192 B LVGL stack nor internal DRAM grows. */
static EXT_RAM_BSS_ATTR profile_plan_point_t s_rest_pts[1 + 2 * PROFILE_MAX_SEGMENTS];

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_attr.h" /* EXT_RAM_BSS_ATTR */
#include "relay_cycles.h"
#include "kiln_cfg_store.h" /* docs/KILN_PROFILES_PLAN.md section 7.4 -- "Kiln: <name>" line */
#include "safety_ceiling_sync.h" /* 2026-09-15 review (review_divergence_rework_c1d2c526_2026-09-15.md,
                                   * HIGH 2): safety_ceiling_sync_is_standing_diverged() surfaced on the LCD. */
#include "config_divergence.h" /* CONFIG_DIVERGENCE_REASON_MAX */
#include "zones_config_accessors.h" /* zones_config_get_load_fault() -- CLAUDE.md's
                                       * ota_rollback_esp() hazard, closed 2026-09-16 */
#include "kiln_cfg_swap.h" /* kiln_cfg_swap_get_boot_fault_kind() -- M13 fix */
#include "live_profile.h" /* live_profile_load_record()/live_profile_generation() -- "Keep?" button */
#include "hal_time.h" /* hal_time_now_us() -- auth_reset_gesture's now_ms argument */
#include "web_auth_store.h" /* FS-02 storage-reset banner */
#include "wifi_prov.h" /* wifi_prov_get_cached_sta_ip_netmask(): the address in the first-setup line */
#include "ct_leak_alarm.h" /* H9 CT alarm -- trip-strip branch */
#include "ui_page_safety_logic.h" /* shared live-trip derive for the trip strip */

/* 2026-09-15 review follow-up (review_divergence_wiring_60d6552f_2026-09-15.md,
 * items A/B/C and HIGH 1): the deferred Pico-half recapture poll and its
 * bx_flash_worker dispatch used to live in this file, driven by the 1 Hz
 * LVGL refresh below. That made a config-divergence detector's existence
 * depend on which LCD page the operator happened to open (this timer is
 * created inside ui_page_home.c's lazy build(), so a touch_cal boot never
 * creates it at all), nested it inside an `if (s_ui_home_lag_notice !=
 * NULL)` widget check, and blocked the LVGL task unbounded behind any other
 * caller's flash job. The poll now lives in safety_poll_task()'s steady
 * loop (safety_link_poll.c), which is display-independent and already owns
 * the divergence evaluation. This file keeps only the on-screen "Config
 * mismatch (Pico)" notice, which IS legitimately display-dependent. */

/* docs/WEB_AUTH_PLAN.md item 10 -- tracks the gesture's armed-and-live state
 * across ticks so a transition from true to false (whether by successful
 * confirm, which logs itself in ui_home_auth_reset_confirm_yes_cb(), or by
 * the 30 s window elapsing with no confirm at all) can be told apart and
 * logged as an expiry/cancel exactly once. ui_confirm.h's Cancel button has
 * no callback hook (see its own doc comment) so a dialog-Cancel tap cannot
 * log directly -- this 1 Hz observation of natural expiry is the mechanism
 * actually used for the "cancel" ESP_LOGE, not a true button-press hook. */
static bool s_ui_home_auth_reset_was_armed_live = false;

static uint32_t s_chart_sig;
static bool s_chart_sig_valid;

void ui_home_chart_sig_reset(void)
{
    s_chart_sig_valid = false;
}

/* lv_chart_refresh() invalidates the whole chart (~22 ms flush on the
 * ST7796); skip it when no point in either series changed. Axis-range
 * changes invalidate on their own via lv_chart_set_axis_range(). */
void ui_home_chart_refresh_if_changed(void)
{
    uint32_t sig = ui_page_home_chart_signature(s_ui_home_chart_actual_pts, s_ui_home_chart_planned_pts,
                                                UI_PAGE_HOME_CHART_POINTS);
    if (s_chart_sig_valid && sig == s_chart_sig) {
        return;
    }
    s_chart_sig = sig;
    s_chart_sig_valid = true;
    lv_chart_refresh(s_ui_home_chart);
}

/* Out of line (noinline) so the refresh callback's own frame -- the LVGL task's deepest known dispatch target -- does not grow. */
static __attribute__((noinline)) void ui_home_progress_line(const profile_exec_status_t *st, uint32_t elapsed_s, int64_t left_s,
                                                            char *out, size_t cap)
{
    if (st->state == PROFILE_EXEC_FAULTED) { /* a fault is not "X elapsed, Y left" (review 2026-12-26) */
        (void)ui_page_home_fault_text(st->fault_guard, out, cap);
        return;
    }
    char finish_clock[32];
    finish_clock[0] = '\0';
    uint32_t utc = time_sync_utc_or_zero();
    if (left_s >= 0 && st->state != PROFILE_EXEC_DONE && utc != 0u) {
        time_t now_t = (time_t)utc;
        time_t fin_t = now_t + (time_t)left_s;
        struct tm now_tm, fin_tm;
        if (localtime_r(&now_t, &now_tm) != NULL && localtime_r(&fin_t, &fin_tm) != NULL) {
            (void)ui_page_home_finish_clock_text(&now_tm, &fin_tm, left_s, finish_clock, sizeof(finish_clock));
        }
    }
    const bool upper = st->profile_id == PROFILE_EXEC_AT_PROFILE_ID && st->state == PROFILE_EXEC_RUNNING && autotune_engine_get_warmup_hold(); /* ATCANDLE-L5 */
    profile_exec_weak_release_t wrd; /* G4SAG-R2: "about" while the finish time is counted from the measured climb (the page's deferred_about) */
    profile_executor_get_weak_release(&wrd);
    (void)ui_page_home_progress_text_about(elapsed_s, left_s, finish_clock, upper, wrd.defer_slow && st->state == PROFILE_EXEC_RUNNING, out, cap);
}

static __attribute__((noinline)) float ui_home_live_kiln_mean(const profile_exec_status_t *st)
{
    float live[MAX31856_CHANNEL_COUNT];
    uint8_t live_mask = 0;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        live[zi] = NAN;
        if (st->zones[zi].active && st->zones[zi].actual_valid && !st->zones[zi].faulted) {
            live[zi] = st->zones[zi].actual_c;
            live_mask |= (uint8_t)(1u << zi);
        }
    }
    return ui_page_home_kiln_mean(live, live_mask, MAX31856_CHANNEL_COUNT);
}


/* LCD-COOL: which text the lag notice picked this tick (the cooling banner yields to a standing divergence only). */
/* TCTWO-ALONE: the finished-short line that names the zones whose thermocouples stopped working (live and after a reboot); the names are read here, the words are ui_page_home_tclost_end_text(). */
static __attribute__((noinline)) size_t tclost_notice_text(bool boot, uint8_t lost_mask, char *out, size_t out_cap)
{
    char store[MAX31856_CHANNEL_COUNT][16];
    const char *names[MAX31856_CHANNEL_COUNT];
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        store[zi][0] = '\0';
        names[zi] = ((lost_mask & (1u << zi)) && zones_config_get_name(zi, store[zi], sizeof(store[zi])) && store[zi][0]) ? store[zi] : NULL;
    }
    return ui_page_home_tclost_end_text(boot, lost_mask, names, MAX31856_CHANNEL_COUNT, out, out_cap);
}

static ui_home_notice_t s_lag_pick = UI_HOME_NOTICE_LAG;
/* LCD-COOL: why the banner opens with a lead this tick (the finish-short notice's reason, or the executor FAULTED). */
static cooling_text_lead_t s_cool_lead = COOLING_LEAD_NONE;

void ui_home_refresh_cb(lv_timer_t *timer)
{
    (void)timer;

    /* Relay-life budget warning (RELAY_LIFE_BUDGET.md). Cheap --
     * relay_cycles_max_budget_tier() just reads RAM state already loaded at
     * boot -- so this rides the existing 1 Hz tick rather than getting its
     * own timer. Map straight onto ui_topbar_warning_tier_t; both enums are
     * NONE=0/WARN=1/ERROR=2 by construction but this stays an explicit
     * switch rather than a cast so the two headers can drift independently
     * without silently miscoloring the icon. DELIBERATELY not debounced or
     * auto-cleared like the lag notice above: the plan calls for a
     * *persistent* icon once a relay crosses 80%, on purpose, even though
     * main_page.html's own comment elsewhere warns "a warning always present
     * is a warning nobody reads" -- this is the one exception, because the
     * thing it reports (contact life spent) never goes back down on its own
     * the way a lag condition does, so hiding it after N ticks would make an
     * operator believe the wear stopped. See ui_topbar_set_warning()'s
     * header comment for the same note from the other side. */
    ui_topbar_warning_tier_t warn_tier;
    switch (relay_cycles_max_budget_tier()) {
        case RELAY_BUDGET_TIER_ERROR: warn_tier = UI_TOPBAR_WARNING_ERROR; break;
        case RELAY_BUDGET_TIER_WARN:  warn_tier = UI_TOPBAR_WARNING_WARN;  break;
        case RELAY_BUDGET_TIER_NONE:
        default:                      warn_tier = UI_TOPBAR_WARNING_NONE; break;
    }
    ui_topbar_set_warning(&s_ui_home_topbar, warn_tier);

    /* wifi_status_ui.h -- TODO.md 10.9 factored this formatter out of this
     * file into its own shared module so ui_page_network.c can call the
     * exact same "human-readable WiFi state" text instead of a second copy
     * of the switch statement that used to live here. */
    char status_buf[96];
    wifi_status_ui_get_text(status_buf, sizeof(status_buf));

    /* docs/KILN_PROFILES_PLAN.md section 7.4: "the LCD must show the active
     * kiln name" -- appended onto the SAME status label (no new label
     * object, no new colour, still one line, still truncated by the
     * label's own LV_LABEL_LONG_DOT long-mode if the combined text runs
     * past the available width) rather than a second row, per the "no
     * scrolling" LCD constraint (a fixed 480x320 page has no room to grow
     * downward for a feature this small). kiln_cfg_store_get_active_id()/
     * _get_name() are cheap RAM reads (no NVS access), safe on this 1 Hz
     * LVGL-task tick. "(none)" matches KILN_CFG_NO_ACTIVE_ID's own "nothing
     * has ever been applied/saved as the starting point" meaning. */
    /* Owner rule 2026-09-19 (UI_PLAN.md section 6.8 item 6): the suffix is
     * shown only when the board holds two or more saved kiln configs.
     * ui_page_home_kiln_suffix_visible() owns that threshold (host-tested
     * at counts 0, 1, 2, 10); kiln_cfg_store_count() is a plain in_use
     * tally with no kiln_cfg_summary_t buffer at all, so nothing is put on
     * the 8192 B LVGL task stack -- the same stack the 2026-09-04 panic
     * corrupted, and which this callback is already the deepest known
     * dispatch target of. For the same reason the formatting is written
     * out here rather than behind a helper: an extra call frame on this
     * path measured +80 B in check_all_task_stack_budgets.ps1, enough on
     * its own to push lvgl over its 4880 B ceiling. */
    if (ui_page_home_kiln_suffix_visible(kiln_cfg_store_count())) {
        int32_t active_kiln_id = kiln_cfg_store_get_active_id();
        char kiln_name[KILN_CFG_NAME_MAX_LEN + 1];
        size_t used = strlen(status_buf);
        if (active_kiln_id != KILN_CFG_NO_ACTIVE_ID &&
            kiln_cfg_store_get_name(active_kiln_id, kiln_name, sizeof(kiln_name))) {
            snprintf(status_buf + used, sizeof(status_buf) - used, "  Kiln: %s", kiln_name);
        } else {
            snprintf(status_buf + used, sizeof(status_buf) - used, "  Kiln: (none)");
        }
    }
    ui_label_set_text_if_changed_dots(s_ui_home_status_label, status_buf);

    /* Same plain-C getters dashboard_http.c's GET /api/status and
     * GET /api/profile_exec handlers call -- TODO.md 10.1a's shared-backend
     * rule, not a reimplementation. */
    /* Audit L21: the heavy producer reads below (SPI, queue wait, heap walks)
     * are skipped while Home is not the active screen. The cheap RAM reads
     * above (topbar warning tier, wifi text) stay live. */
    if (lv_obj_get_screen(s_ui_home_status_label) != lv_screen_active()) {
        return;
    }
    /* PSRAM, not this frame: dashboard_status_t is 1136 B and the LVGL task's deepest stack path runs through this callback (check_all_task_stack_budgets). */
    dashboard_status_t *ds = persist_scratch_alloc(sizeof(*ds));
    if (ds == NULL) {
        return; /* out of memory: skip this tick, the next one tries again */
    }
    dashboard_get_status(ds);
    /* ui_home_refresh_cb runs on the LVGL task's 1 Hz timer and is already
     * that task's deepest known dispatch target against the 4880 B
     * measured ceiling within its 8192 B stack (see this file's own header
     * comment above and check_all_task_stack_budgets.py) -- heap-allocate
     * rather than add a 1752-byte profile_exec_status_t stack local here,
     * same pattern as safety_cfg_http.c/dashboard_exec_http.c. */
    profile_exec_status_t *st = persist_scratch_alloc(sizeof(*st));
    if (!st) {
        free(ds);
        return; /* out of memory -- skip this tick's repaint, next 1 Hz tick tries again */
    }
    profile_executor_get_status(st);

    /* UI_PLAN.md 6.5 -- right-quarter rail, same ds/st snapshot, no new
     * producer call. Kept out-of-line (see ui_home_rail_refresh()'s own
     * header comment in ui_page_home_internal.h) so this callback's own
     * stack frame does not grow -- it is already the lvgl task's deepest
     * known dispatch target against check_all_task_stack_budgets.py's
     * 4880 B ceiling. */
    ui_home_rail_refresh(ds, st);

    /* UI_PLAN.md 6.1 -- same st snapshot, no new producer call. Out-of-line
     * for the same stack-budget reason as ui_home_rail_refresh() above. */
    ui_home_profile_label_refresh(st);

    /* Progress bar -- see s_ui_home_progress_wrap's own static-declaration comment.
     * dashboard_plan_exec_fields() reports elapsed 0 / total -1 for IDLE, so
     * the "running" gate below matches main_page.html's renderProgress()
     * (RUNNING/PAUSED/FAULTED/DONE only) without a separate state check
     * here. */
    {
        int64_t total_planned_s, remaining_s;
        uint32_t elapsed_s;
        bool remaining_is_estimate;
        dashboard_plan_exec_fields_bar(st, &total_planned_s, &elapsed_s, &remaining_s, &remaining_is_estimate);

        bool bar_running = (st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED ||
                            st->state == PROFILE_EXEC_FAULTED || st->state == PROFILE_EXEC_DONE);
        if (!bar_running) {
            lv_obj_add_flag(s_ui_home_progress_wrap, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(s_ui_home_progress_wrap, LV_OBJ_FLAG_HIDDEN);

            char label_buf[80];
            /* 2026-12-25 owner rule: hours and minutes ("3 h 43 min elapsed, 8 h 08 min left"), plus the 12-hour finish
             * clock time when the clock is set. The remaining time is the
             * dashboard's own figure (dashboard_plan_exec_fields), so the LCD and the web page never disagree and a
             * bring-up run shows its own estimate, not the end of the segments loaded so far. */
            int64_t left_s = remaining_s;
            if (total_planned_s < 0) {
                /* No denominator -- elapsed only, no fill at all (matches
                 * renderProgress()'s total_planned_s==null branch). */
                lv_obj_set_width(s_ui_home_progress_fill, 0);
                lv_obj_set_style_bg_color(s_ui_home_progress_fill, UI_THEME_ACCENT_1, 0);
                left_s = -1;
            } else if (remaining_s < 0) {
                /* Unknown remaining (a zero/negative ramp segment) -- full
                 * track in a muted color stands in for the web's animated
                 * indeterminate stripe (see s_ui_home_progress_fill's own comment). */
                lv_obj_set_width(s_ui_home_progress_fill, lv_pct(100));
                lv_obj_set_style_bg_color(s_ui_home_progress_fill, UI_THEME_COLOR_TEXT_SECONDARY, 0);
                left_s = -1;
            } else {
                int32_t pct = total_planned_s > 0
                                  ? (int32_t)((100 * (int64_t)elapsed_s) / total_planned_s)
                                  : 100;
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                lv_obj_set_width(s_ui_home_progress_fill, lv_pct(pct));
                lv_obj_set_style_bg_color(s_ui_home_progress_fill, UI_THEME_ACCENT_1, 0);
            }
            ui_home_progress_line(st, elapsed_s, left_s, label_buf, sizeof(label_buf));
            ui_label_set_text_if_changed_dots(s_ui_home_progress_label, label_buf);
        }
    }

    /* docs/WEB_AUTH_PLAN.md item 10 -- cancel/expiry logging for the
     * physical credential-reset gesture. See s_ui_home_auth_reset_was_armed_live's
     * own doc comment for why this 1 Hz observation, rather than a true
     * button-press hook, is the mechanism used for "cancel". A transition
     * from armed-and-live to not-live with the gesture STILL reporting
     * armed==true (auth_reset_gesture_cancel() below actually clears it) can
     * only mean the 30 s confirm window elapsed with no confirm pressed --
     * a successful confirm already transitions the state to idle itself
     * (auth_reset_gesture_confirm()'s own contract), so this branch never
     * double-logs a real confirm. */
    {
        uint32_t now_ms = (uint32_t)(hal_time_now_us() / 1000);
        auth_reset_gesture_state_t *gesture = auth_reset_gesture_singleton();
        bool armed_live = auth_reset_gesture_is_armed_and_live(gesture, now_ms);
        if (s_ui_home_auth_reset_was_armed_live && !armed_live && gesture->armed) {
            ESP_LOGE(UI_HOME_TAG,
                     "Auth reset gesture's 30 s confirm window elapsed with no confirm -- "
                     "cancelled/expired, no credential change. Re-arm by repeating all four "
                     "corner taps.");
            auth_reset_gesture_cancel(gesture);
        }
        s_ui_home_auth_reset_was_armed_live = armed_live;
    }

    /* Safety-trip strip. Same gate the removed state-card banner used, kept
     * verbatim on purpose: diag_age_ms < SAFETY_LINK_STALE_MS, because a
     * STALE diag_state == TRIPPED is a silent link, not a live trip, and
     * painting the two identically is exactly the "guard firing vs. dead
     * peer" confusion this codebase has been careful to avoid elsewhere.
     *
     * Hidden (not blanked) when clear: LVGL skips hidden children in flex
     * layout, so this costs zero height whenever nothing is wrong, which is
     * what lets the chart still reach all the way down to the Start button. */
    if (s_ui_home_trip_strip != NULL) {
        /* Same live-trip predicate the Safety page uses (one shared derive,
         * ui_page_safety_logic.h) so the strip and the page cannot disagree. */
        bool safety_tripped = ui_safety_view_derive(ds->diag_ever_received, ds->diag_state,
                                                     ds->diag_age_ms).tripped_live;
        s_ui_home_trip_strip_is_safety = safety_tripped;
        // The BOOT-button OTA-auth bypass banner that used to rank above the
        // safety-trip text here was retired 2026-09-29 along with the
        // AP-password HMAC scheme itself: ROUTE_TIER_ADMIN is the only gate
        // on OTA routes now, and there is nothing left for a bypass window
        // to suspend. See boot_button.h/.c's deletion in the same change.
        if (safety_tripped) {
            char trip_buf[96];
            if (ds->diag_trip_reason == 6u) {
                /* L1: S6a is "the main controller asked for it"; say why, from the fault the executor holds (the same words as after the trip). */
                char why[48];
                (void)ui_safety_s6a_why(st->state == PROFILE_EXEC_FAULTED, st->fault_guard, why, sizeof(why));
                snprintf(trip_buf, sizeof(trip_buf), "SAFETY TRIP -- %s", why);
            } else {
                snprintf(trip_buf, sizeof(trip_buf), "SAFETY TRIP -- %s",
                         safety_trip_words_short(ds->diag_trip_reason));
            }
            ui_label_set_text_if_changed_dots(s_ui_home_trip_strip, trip_buf);
            lv_obj_remove_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN);
        } else if (ct_leak_alarm_is_active()) {
            /* H9 CT alarm (owner decision 2026-10-04): CT current with every
             * relay commanded off. Ranked just below a live safety trip and
             * above everything informational. Short: 96-char strip, 480x320,
             * no scrolling; the channel and peak are on the web dashboard. */
            ui_label_set_text_if_changed_dots(s_ui_home_trip_strip, "CT CURRENT WITH ALL RELAYS OFF -- see dashboard");
            lv_obj_remove_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN);
        } else if (auth_reset_gesture_is_armed_and_live(auth_reset_gesture_singleton(),
                                                          (uint32_t)(hal_time_now_us() / 1000))) {
            /* docs/WEB_AUTH_PLAN.md item 10 step 4's "AUTH RESET ARMED --
             * confirm within 30 s" banner. Ranked below the live-safety-trip
             * banner above (the BOOT-button OTA-auth bypass banner that used
             * to also rank above this was retired 2026-09-29, see the
             * comment above the safety-trip branch),
             * above the config-quarantine branches below: this is a live,
             * time-boxed operator action in progress and deserves more
             * visibility than an informational config warning. Reused
             * verbatim -- same widget, same styling, no new LCD color. */
            ui_label_set_text_if_changed_dots(s_ui_home_trip_strip, "AUTH RESET ARMED -- confirm within 30 s");
            lv_obj_remove_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN);
        } else if (web_auth_store_storage_reset_latched()) {
            /* FS-02: nvs auth data was lost on a board that was set up before;
             * auth is failed closed until an admin is set again. */
            ui_label_set_text_if_changed_dots(s_ui_home_trip_strip, web_auth_store_storage_reset_banner_text());
            lv_obj_remove_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN);
        } else if (web_auth_store_policy_lost()) {
            /* RV-04: login policy record lost; web is dashboards only and the LCD lock is on. */
            ui_label_set_text_if_changed_dots(s_ui_home_trip_strip, web_auth_store_policy_lost_banner_text());
            lv_obj_remove_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN);
        } else if (web_auth_store_lcd_pin_pending()) {
            /* F2-01: recovered board keeps the LCD lock on with no admin PIN. */
            ui_label_set_text_if_changed_dots(s_ui_home_trip_strip, web_auth_store_lcd_pin_pending_banner_text());
            lv_obj_remove_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN);
        } else {
            /* Config-load-fault quarantine: the board could not decode its
             * stored zones config (either NEWER than this firmware knows,
             * e.g. after an OTA rollback past a schema bump, or older than
             * its migration chain can consume) and is running/would run on
             * firmware-default PID gains -- profile_executor_run.c refuses
             * to start a firing in this state. Below a live safety trip on
             * purpose (the OTA-bypass banner once ranked here too, retired
             * 2026-09-29 -- see the comment above the safety-trip branch), same
             * ordering as main_page.html's renderZonesConfigLoadFault().
             * Short by necessity: 96-char strip, 480x320, no scrolling. No
             * "fire anyway" affordance here either -- see
             * profile_executor_run.c's comment for why. */
            zones_cfg_load_fault_t fault;
            if (zones_config_get_load_fault(&fault)) {
                char fault_buf[96];
                if (fault.kind == ZONES_CFG_LOAD_FAULT_NEWER) {
                    snprintf(fault_buf, sizeof(fault_buf),
                             "CONFIG QUARANTINED -- v%u newer than fw v%u, reflash",
                             (unsigned)fault.on_disk_version, (unsigned)fault.fw_version);
                } else if (fault.file_rejected) {
                    /* Damaged/invalid zones.json: not a version problem, so no "vN" and no reflash advice. */
                    snprintf(fault_buf, sizeof(fault_buf), "CONFIG FILE REJECTED -- reconfigure zones");
                } else {
                    snprintf(fault_buf, sizeof(fault_buf),
                             "CONFIG QUARANTINED -- v%u unreadable, reflash matching fw",
                             (unsigned)fault.on_disk_version);
                }
                if (kiln_cfg_swap_get_boot_fault_kind() != KILN_CFG_SWAP_BOOT_FAULT_NONE) {
                    /* Do not hide the kiln-config swap fault behind this banner. */
                    size_t fl = strlen(fault_buf);
                    snprintf(fault_buf + fl, sizeof(fault_buf) - fl, " | +CFG SWAP FAULT");
                }
                ui_label_set_text_if_changed_dots(s_ui_home_trip_strip, fault_buf);
                lv_obj_remove_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN);
            } else if (kiln_cfg_swap_get_boot_fault_kind() != KILN_CFG_SWAP_BOOT_FAULT_NONE) {
                /* M13 fix: an interrupted two-processor kiln-config swap
                 * could not be recovered at boot. For every kind but
                 * ACTIVE_ID_UNSAVED the record is left pending and the
                 * divergence/ceiling gates kiln_cfg_swap.c reuses are what
                 * refuse heat while the two sides disagree; this strip only
                 * says why. ACTIVE_ID_UNSAVED (LOW-1) is display-only: both
                 * processors agree on the applied config, heat is not gated,
                 * and only the saved "which kiln is active" marker failed --
                 * boot retries it -- so it gets softer text that does not
                 * claim anything is interrupted. Ranked above the
                 * migration-persist warning below and below a live safety
                 * trip (the OTA-bypass banner once ranked here too, retired
                 * 2026-09-29). Same 96-char/no-scroll strip; the full reason
                 * is on the web dashboard only -- these literals are the
                 * short forms that fit here. Reads the kind only, not
                 * kiln_cfg_swap_get_boot_fault()'s struct, so no second copy
                 * of its 200-byte reason lands on this stack (ds already
                 * carries one). */
                kiln_cfg_swap_boot_fault_kind_t swap_kind = kiln_cfg_swap_get_boot_fault_kind();
                ui_label_set_text_if_changed_dots(s_ui_home_trip_strip,
                                   swap_kind == KILN_CFG_SWAP_BOOT_FAULT_ACTIVE_ID_UNSAVED
                                       ? "KILN APPLIED -- active kiln not saved, retried at boot"
                                   : swap_kind == KILN_CFG_SWAP_BOOT_FAULT_ROLLBACK_ACTIVE_ID_UNSAVED
                                       ? "KILN ROLLED BACK -- active kiln not saved, retried at boot"
                                       : "CONFIG SWAP INTERRUPTED -- see dashboard, re-apply config");
                lv_obj_remove_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN);
            } else {
                /* M13 fix (2026-09-16): lowest priority of the branches
                 * here on purpose -- this boot's config IS valid and running;
                 * it is only a warning that a migrated blob's write-back to
                 * flash could not be confirmed, so a LATER boot might hit the
                 * quarantine branch above instead. Same strip, same 96-char/
                 * no-scroll constraint, no new colors -- see
                 * main_page.html's renderZonesConfigMigrationPersistFault()
                 * for the same condition on the web side. */
                zones_cfg_migration_persist_fault_t mfault;
                if (zones_config_get_migration_persist_fault(&mfault)) {
                    char mfault_buf[96];
                    snprintf(mfault_buf, sizeof(mfault_buf),
                             "CONFIG MIGRATION v%u->v%u NOT CONFIRMED SAVED -- re-save zones",
                             (unsigned)mfault.on_disk_version, (unsigned)mfault.fw_version);
                    ui_label_set_text_if_changed_dots(s_ui_home_trip_strip, mfault_buf);
                    lv_obj_remove_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN);
                } else if (ds->cfg_fs_format_pending) {
                    /* cfg_fs ask-first format refusal (docs/CONFIG_FILESYSTEM.md):
                     * lowest priority. While this shows, cfg is unmounted and
                     * every save is refused (owner decision 2026-10-06), so
                     * the text says so. No action from the LCD (the confirm
                     * is the web UI's, admin-gated, POST /api/cfgfs/
                     * format_confirm); the reason text is on the web
                     * dashboard/Settings page. Same strip, same 96-char/
                     * no-scroll constraint. Hides itself once the format
                     * completes (the flag clears). */
                    ui_label_set_text_if_changed_dots(s_ui_home_trip_strip,
                                       "SAVES REFUSED: CONFIG FS NEEDS FORMAT CONFIRM -- see web Settings");
                    lv_obj_remove_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_add_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN);
                }
            }
        }
    }

    /* PID_EXPANSION_PLAN.md 7.4's LCD lag notice -- INFORMATIONAL, not a
     * fault (see s_ui_home_lag_notice's own build()-site comment for the styling
     * rationale). Debounce policy: ui_page_home_lag_notice_active()
     * (ui_page_home_graph.h) decides -- commit 1e03448 added
     * profile_exec_zone_status_t::ramp_lag_sustained, already debounced in
     * firmware (EXEC_SUSTAINED_LAG_S == 30s continuous), so THIS file's own
     * ~5s counter is redundant for that field and is not applied to it
     * (stacking both would be ~35s before a real lag reaches the LCD). This
     * firmware build and profile_executor.c ship in the same binary -- there
     * is no "older firmware" skew possible on-device the way main_page.html
     * faces from a stale browser tab -- so have_rich_zone_data is always
     * true here; the false branch exists for host-test parity with the web
     * decision and costs nothing. The tick counter is still advanced off
     * ramp_lock_held every tick regardless, matching the function's own
     * doc comment. profile_exec_status_t's fields are read whether or not a
     * run is active -- all false/0 while IDLE, so this is a no-op then. */
    if (s_ui_home_lag_notice != NULL) {
        /* 2026-09-15 review (review_divergence_rework_c1d2c526_2026-09-15.md,
         * HIGH 2 -- "warning invisible"): a standing (non-ceiling) config
         * divergence between the ESP's expected safety-processor config and
         * the Pico's live one previously had no on-screen surface at all,
         * so autosave could be silently blocked forever with no operator
         * ever seeing why. Reuses this same WARNING-styled widget (not the
         * ALARM-styled trip strip above -- a standing divergence never
         * disables heat) and takes priority over the ramp-lag notice below:
         * a config mismatch is rarer and more consequential than a lagging
         * ramp, and this label (like the trip strip) must not scroll on the
         * 480x320 LCD, so only one message can occupy it per tick. No new
         * httpd/zones-JSON buffers are touched -- this reads the existing
         * in-RAM divergence latch directly. */
        char diverge_reason[CONFIG_DIVERGENCE_REASON_MAX];
        bool standing_diverged = safety_ceiling_sync_is_standing_diverged(diverge_reason, sizeof(diverge_reason));

        /* No recapture poll here -- see this file's header comment. It runs
         * on safety_poll_task now. */
        char pause_buf[96];
        char fs_buf[112]; /* ATWIN L2: "Autotune ended: " + a reason of up to 95 characters */
        const bool pause_text = ui_page_home_pause_reason_text(st->pause_reason, pause_buf, sizeof(pause_buf)) > 0;
        /* A DONE run with the finish_short flag: an early end (drift, J7 or plateau end) or only a missed target (the whole program ran). The release record is read only then (it takes the executor lock). */
        bool fs_text = false;
        s_cool_lead = COOLING_LEAD_NONE;
        if (st->state == PROFILE_EXEC_DONE && pe_fs_told(st->finish_short)) {
            profile_exec_weak_release_t wr;
            profile_executor_get_weak_release(&wr);
            const bool early_end = ui_page_home_release_reason_is_early_end(wr.reason);
            fs_text = ui_page_home_finish_short_text(true, true, early_end, wr.reason == (uint8_t)WZR_PLATEAU_END && (wr.mask & (uint8_t)(wr.mask - 1u)) != 0u, fs_buf, sizeof(fs_buf)) > 0;
            s_cool_lead = early_end ? COOLING_LEAD_SHORT : COOLING_LEAD_TARGET;
            if (fs_text && wr.reason == (uint8_t)WZR_HEATWORK_END) {
                fs_text = ui_page_home_heatwork_end_text(fs_buf, sizeof(fs_buf)) > 0; /* STALLEND: the cone was reached, so not "check elements" */
                s_cool_lead = COOLING_LEAD_CONE;
            } else if (fs_text && wr.reason == (uint8_t)WZR_BACKSTOP && wr.mask == 0u) {
                fs_text = ui_page_home_lead_end_text(wr.reason, fs_buf, sizeof(fs_buf)) > 0; /* HOLDCAP: the lead-cap end named no zone short: every zone had the heat work */
            } else if (fs_text && !early_end && wr.reason == (uint8_t)WZR_NONE && pe_fs_zones(st->finish_short) != 0u) {
                char fs_names_store[MAX31856_CHANNEL_COUNT][16];
                const char *fs_names[MAX31856_CHANNEL_COUNT];
                for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
                    fs_names_store[zi][0] = '\0';
                    fs_names[zi] = (zones_config_get_name(zi, fs_names_store[zi], sizeof(fs_names_store[zi])) && fs_names_store[zi][0]) ? fs_names_store[zi] : NULL;
                }
                if (ui_page_home_target_miss_text(pe_fs_zones(st->finish_short), fs_names, MAX31856_CHANNEL_COUNT, fs_buf, sizeof(fs_buf)) == 0) fs_text = false; /* only some zones missed: the line names them */
            } else if (fs_text && (wr.reason == (uint8_t)WZR_OVERFIRE_END || wr.reason == (uint8_t)WZR_SLOW_END || wr.reason == (uint8_t)WZR_GLAZE_END || wr.reason == (uint8_t)WZR_LIMIT_END || wr.reason == (uint8_t)WZR_LIMIT_COOL_END)) {
                fs_text = ui_page_home_lead_end_text(wr.reason, fs_buf, sizeof(fs_buf)) > 0; /* LEADBACK M2: not "check elements" */
            } else if (fs_text && wr.reason == (uint8_t)WZR_TCLOST_END) {
                fs_text = tclost_notice_text(false, wr.mask, fs_buf, sizeof(fs_buf)) > 0; /* TCTWO-ALONE: names the zones whose thermocouples stopped working */
            } else if (fs_text && (wr.reason == (uint8_t)WZR_J7_END || (wr.reason == (uint8_t)WZR_PLATEAU_END && (wr.mask & (uint8_t)(wr.mask - 1u)) == 0u))) {
                fs_text = ui_page_home_stall_end_text(false, fs_buf, sizeof(fs_buf)) > 0; /* ONEZONE-G1 M5: one zone stopped getting hotter: elements, relay, thermocouple */
            }
        }
        { /* ATWIN L2: an all-zones autotune that ended on its own says so (it used to leave an idle page without a word); a later firing hides the notice for good (the latch) */
            static ui_page_home_end_latch_t s_az_end_latch;
            char end_reason[96];
            const bool end_have = autotune_engine_allzones_ended_reason_unlocked(end_reason, sizeof(end_reason));
            const bool end_firing = st->state != PROFILE_EXEC_IDLE && st->profile_id != PROFILE_EXEC_AT_PROFILE_ID;
            if (!fs_text) fs_text = ui_page_home_autotune_end_line(&s_az_end_latch, st->state == PROFILE_EXEC_IDLE, end_firing, autotune_engine_allzones_active_unlocked(), end_have ? end_reason : NULL, fs_buf, sizeof(fs_buf)) > 0;
            else (void)ui_page_home_autotune_end_line(&s_az_end_latch, st->state == PROFILE_EXEC_IDLE, end_firing, autotune_engine_allzones_active_unlocked(), NULL, fs_buf, 0u); /* keep the latch current while another line shows */
        }
        if (!fs_text && st->state == PROFILE_EXEC_IDLE && !autotune_engine_is_active_unlocked() && !autotune_engine_allzones_active_unlocked()) { /* FSNOTICE-REBOOT: after a reboot the executor is IDLE; the last run's finished-short flag, reason and mask come from the run-state record (until the next run starts) */
            uint8_t boot_reason = 0, boot_mask = 0;
            if (run_state_boot_finish_short(&boot_reason, &boot_mask)) {
                fs_text = (boot_reason == (uint8_t)WZR_TCLOST_END ? tclost_notice_text(true, boot_mask, fs_buf, sizeof(fs_buf)) : ui_page_home_finish_short_boot_text(boot_reason, boot_mask, fs_buf, sizeof(fs_buf))) > 0;
                /* a kiln still hot after the reboot shows the cooling banner over this strip: its first words say it, as for the live DONE run */
                s_cool_lead = boot_reason == (uint8_t)WZR_HEATWORK_END ? COOLING_LEAD_CONE : (boot_reason >= (uint8_t)WZR_DRIFT_END ? COOLING_LEAD_SHORT : COOLING_LEAD_TARGET);
            }
        }
        if ((st->weld_mask & 0x07u) != 0u) { /* WELD-REPORT: a heater relay found stuck on (refused start, or the end of a firing) shows in the finish-short slot until the next start check; first zone named, the web page names all */
            uint8_t wz = 0;
            while (!(st->weld_mask & (1u << wz))) wz++;
            char wname[16];
            if (!(zones_config_get_name(wz, wname, sizeof(wname)) && wname[0])) snprintf(wname, sizeof(wname), "Zone %u", (unsigned)wz + 1u);
            fs_text = ui_page_home_weld_text(wname, fs_buf, sizeof(fs_buf)) > 0;
        }
        if (fs_text) unit_text_render_inplace(fs_buf, sizeof(fs_buf), unit_pref_get() == UNIT_PREF_FAHRENHEIT); /* WEBUNIT: a notice text may carry unit markers */
        /* Every notice but the TCNOISE line uses the standard strip height; the TCNOISE line (below) uses the height of the progress block it alternates with, so the flex-grow chart keeps its size
         * when the line and the progress block take turns every few seconds (LCD: no scrolling, no resizing chart). */
        lv_obj_set_height(s_ui_home_lag_notice, UI_PAGE_HOME_STRIP_HEIGHT_PX);
        /* LCDFIX 5: a silent safety processor (no fresh diagnostics, idle or running) is a runtime notice, never a setup item; first setup shows a line only while a Start would be refused for it
         * (zones not configured). An available update is not shown here: the LCD cannot install one. */
        static uint8_t s_silent_ticks;
        const bool safety_silent = ui_page_home_safety_silent_visible(ui_safety_view_derive(ds->diag_ever_received, ds->diag_state, ds->diag_age_ms).diag_unknown, &s_silent_ticks);
        const bool setup_text = st->state == PROFILE_EXEC_IDLE && !ds->zones_config_valid && !ds->zones_config_load_fault;
        const ui_home_notice_t pick = ui_page_home_notice_pick(s_ui_home_trip_strip != NULL && !lv_obj_has_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN), safety_silent, standing_diverged, pause_text, fs_text, setup_text);
        s_lag_pick = pick;
        if (pick == UI_HOME_NOTICE_HIDDEN_BY_TRIP) {
            lv_obj_add_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN);
            s_ui_home_lag_notice_ticks = ui_page_home_lag_notice_tick(st->ramp_lock_held, s_ui_home_lag_notice_ticks);
            goto lag_notice_done;
        }
        if (pick == UI_HOME_NOTICE_SAFETY_SILENT || pick == UI_HOME_NOTICE_SETUP) {
            char line_buf[64];
            float cool_hot_c = 0.0f;
            const bool cooling_now = pick == UI_HOME_NOTICE_SAFETY_SILENT && ui_home_cool_hot_now(&cool_hot_c); /* both facts in the one line while the kiln cools */
            const unit_pref_t line_unit = unit_pref_get();
            char setup_ip[16] = "";
            char setup_mask[16] = "";
            if (pick == UI_HOME_NOTICE_SETUP) { (void)wifi_prov_get_cached_sta_ip_netmask(setup_ip, sizeof(setup_ip), setup_mask, sizeof(setup_mask)); } /* non-blocking cache read; empty when no lease */
            (void)(pick == UI_HOME_NOTICE_SAFETY_SILENT ? ui_page_home_safety_silent_text(cooling_now, (int)lroundf(unit_pref_convert(cool_hot_c, line_unit, UNIT_PREF_KIND_ABSOLUTE)), unit_pref_suffix(line_unit), line_buf, sizeof(line_buf)) : ui_page_home_setup_text(setup_ip, line_buf, sizeof(line_buf)));
            ui_label_set_text_if_changed_dots(s_ui_home_lag_notice, line_buf);
            lv_obj_remove_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN);
            s_ui_home_lag_notice_ticks = ui_page_home_lag_notice_tick(st->ramp_lock_held, s_ui_home_lag_notice_ticks);
            goto lag_notice_done;
        }
        if (pick == UI_HOME_NOTICE_DIVERGED) {
            /* The strip is one fixed-height line (~55-65 chars, LV_LABEL_LONG_DOT ellipsizes the tail,
             * never scrolls). config_divergence_lcd_notice() leads with the short ARMED action when
             * that hint applies (REVIEW_ZPRECFX6 LOW-B); the full text stays on web/readiness. */
            char notice_buf[CONFIG_DIVERGENCE_REASON_MAX + 32];
            config_divergence_lcd_notice(diverge_reason, notice_buf, sizeof(notice_buf));
            ui_label_set_text_if_changed_dots(s_ui_home_lag_notice, notice_buf);
            lv_obj_remove_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN);
            s_ui_home_lag_notice_ticks = ui_page_home_lag_notice_tick(st->ramp_lock_held, s_ui_home_lag_notice_ticks);
            goto lag_notice_done;
        }

        /* pause_reason (executor-initiated pause, or Pico-reboot heat withhold while RUNNING): shown in this
         * same strip so a cold firing explains itself. Below the config-mismatch message, above the lag notice. */
        if (pick == UI_HOME_NOTICE_PAUSE) {
            ui_label_set_text_if_changed_dots(s_ui_home_lag_notice, pause_buf);
            lv_obj_remove_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN);
            s_ui_home_lag_notice_ticks = ui_page_home_lag_notice_tick(st->ramp_lock_held, s_ui_home_lag_notice_ticks);
            goto lag_notice_done;
        }

        /* G4CLIMB fix round: a DONE run with the finish_short flag says so here until the next run starts (the flag is cleared at run start): "Finished short, heat is off..." for an early end,
         * "Target not reached, see web page" when the whole program ran but a zone missed its target by more than its band. Below the pause reason, above the lag notice. */
        if (pick == UI_HOME_NOTICE_FINISH_SHORT) {
            ui_label_set_text_if_changed_dots(s_ui_home_lag_notice, fs_buf);
            lv_obj_remove_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN);
            s_ui_home_lag_notice_ticks = ui_page_home_lag_notice_tick(st->ramp_lock_held, s_ui_home_lag_notice_ticks);
            goto lag_notice_done;
        }

        s_ui_home_lag_notice_ticks = ui_page_home_lag_notice_tick(st->ramp_lock_held, s_ui_home_lag_notice_ticks);

        bool any_sustained = false;
        uint8_t sustained_mask = 0;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            if (st->zones[zi].active && st->zones[zi].ramp_lag_sustained) {
                any_sustained = true;
                sustained_mask |= (uint8_t)(1u << zi);
            }
        }

        if (!ui_page_home_lag_notice_active(true, any_sustained, s_ui_home_lag_notice_ticks)) {
            /* TCNOISE: the lowest-priority text of this strip, advice only: a zone whose thermocouple reading jumps at its own heater's edges this firing.
             * The remedy ("check the thermocouple ... cold and unplugged") is on the web dashboard; this strip is one line. */
            const uint8_t tcn_zones = (uint8_t)((st->tc_fall_mask & PE_TC_NOISE_MASK) / PE_TC_NOISE_BIT0);
            const uint8_t cts_zones = (uint8_t)(st->ct_silent_mask & 0x07u); /* SENSOR-SILENT: shares the alternation; with both set the two lines take turns every 20 ticks */
            char tcn_buf[96];
            char tcn_name_store[MAX31856_CHANNEL_COUNT][16];
            const char *tcn_names[MAX31856_CHANNEL_COUNT];
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
                tcn_name_store[zi][0] = '\0';
                tcn_names[zi] = (((tcn_zones | cts_zones) & (1u << zi)) && zones_config_get_name(zi, tcn_name_store[zi], sizeof(tcn_name_store[zi])) && tcn_name_store[zi][0]) ? tcn_name_store[zi] : NULL;
            }
            const bool tcn_bar_running = (st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED || st->state == PROFILE_EXEC_FAULTED || st->state == PROFILE_EXEC_DONE); /* the progress block is shown */
            static uint16_t s_tcn_tick; /* the notice alternates with the progress block (it is latched for the whole firing) */
            if (tcn_zones != 0u || cts_zones != 0u) {
                s_tcn_tick++;
                lv_obj_set_height(s_ui_home_lag_notice, UI_PAGE_HOME_PROGRESS_WRAP_PX); /* same height as the block it swaps with: the chart does not resize */
            }
            if (cts_zones != 0u && (tcn_zones == 0u || ((s_tcn_tick / 20u) & 1u) != 0u)) {
                if (ui_page_home_tc_noise_visible(tcn_bar_running, s_tcn_tick) && ui_page_home_ct_silent_text(cts_zones, tcn_names, MAX31856_CHANNEL_COUNT, tcn_buf, sizeof(tcn_buf)) > 0) {
                    ui_label_set_text_if_changed_dots(s_ui_home_lag_notice, tcn_buf);
                    lv_obj_remove_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_add_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN);
                }
            } else if (ui_page_home_tc_noise_visible(tcn_bar_running, s_tcn_tick) && ui_page_home_tc_noise_text(tcn_zones, tcn_names, MAX31856_CHANNEL_COUNT, tcn_buf, sizeof(tcn_buf)) > 0) {
                ui_label_set_text_if_changed_dots(s_ui_home_lag_notice, tcn_buf);
                lv_obj_remove_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            /* Zone names, not just indices -- ui_page_home_lagging_zone_indices()
             * (ui_page_home_graph.c) only hands back the pure index list;
             * looking a name up per index is this file's job (needs
             * zones_config_get_name(), NVS-backed, not host-testable) same
             * split ui_home_show_start_confirm()'s zones_buf loop above already
             * uses for a different list of zone indices. */
            uint8_t idx[MAX31856_CHANNEL_COUNT];
            size_t n = ui_page_home_lagging_zone_indices(sustained_mask, MAX31856_CHANNEL_COUNT, idx,
                                                          MAX31856_CHANNEL_COUNT);
            char zones_buf[96];
            size_t zlen = 0;
            zones_buf[0] = '\0';
            for (size_t i = 0; i < n && zlen < sizeof(zones_buf) - 1; i++) {
                char name[16];
                const char *zname =
                    (zones_config_get_name(idx[i], name, sizeof(name)) && name[0]) ? name : NULL;
                char piece[24];
                if (zname) {
                    snprintf(piece, sizeof(piece), "%s%s", zlen ? ", " : "", zname);
                } else {
                    snprintf(piece, sizeof(piece), "%sZone %u", zlen ? ", " : "", (unsigned)idx[i] + 1u); /* 1-based like the web page */
                }
                size_t piece_len = strlen(piece);
                if (zlen + piece_len < sizeof(zones_buf)) {
                    memcpy(zones_buf + zlen, piece, piece_len + 1);
                    zlen += piece_len;
                }
            }

            char notice_buf[160];
            /* Plain sentence, lower-case lead word -- deliberately not
             * "SAFETY TRIP"-style all-caps: this is normal, expected
             * behaviour (profile_executor.h's own header comment calls the
             * ramp lock "healthy"), not an alert.
             *
             * Exactly one sustained zone: the rate/duration numbers fit and
             * are the whole point of the richer fields (owner ask: "zone 2
             * lagging: 60 C/hr commanded, 22 C/hr achieved, 145 s"). More
             * than one: rates for N zones would not fit this label at any
             * reasonable font size, so this stays to names only, same as
             * the pre-1e03448 message -- LV_LABEL_LONG_DOT (build()-site,
             * below) still truncates with an ellipsis rather than wrap or
             * scroll if the name list itself runs long, per the LCD's
             * no-scroll rule. */
            /* STALLEND: when the "relay is on but no current flows" notice names a zone, say that here instead of "waiting on ... to catch up": a zone that draws no current is why the kiln cannot follow. */
            const uint8_t ct_none_zones = (uint8_t)(st->ct_none_mask & 0x07u);
            if (ct_none_zones != 0u) {
                uint8_t cz = 0;
                while (!(ct_none_zones & (1u << cz))) cz++;
                char cname[16];
                if (!(zones_config_get_name(cz, cname, sizeof(cname)) && cname[0])) snprintf(cname, sizeof(cname), "Zone %u", (unsigned)cz + 1u);
                (void)ui_page_home_no_current_text(cname, notice_buf, sizeof(notice_buf));
            } else if (n == 1) {
                const profile_exec_zone_status_t *z = &st->zones[idx[0]];
                /* Rates in the selected unit (owner 2026-12-05: unit used
                 * everywhere); a rate scales by 9/5 with no +32. */
                unit_pref_t lag_unit = unit_pref_get();
                const char *lag_sfx = unit_pref_suffix(lag_unit);
                char lag_t[24];
                ui_page_home_format_lag_span(z->ramp_lag_held_s, lag_t, sizeof(lag_t)); /* L9: a lag of hours reads "2 h 00 min", never "7200s" */
                snprintf(notice_buf, sizeof(notice_buf),
                         "%s slow for %s: %ld%s/hr, plan %ld%s/hr",
                         zones_buf[0] ? zones_buf : "Zone", lag_t,
                         lroundf(unit_pref_convert(z->ramp_lag_achieved_rate_c_per_hr, lag_unit,
                                                   UNIT_PREF_KIND_RATE)),
                         lag_sfx,
                         lroundf(unit_pref_convert(z->ramp_lag_commanded_rate_c_per_hr, lag_unit,
                                                   UNIT_PREF_KIND_RATE)),
                         lag_sfx);
            } else {
                snprintf(notice_buf, sizeof(notice_buf), "Waiting for %s to catch up",
                         zones_buf[0] ? zones_buf : "a zone");
            }
            ui_label_set_text_if_changed_dots(s_ui_home_lag_notice, notice_buf);
            lv_obj_remove_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN);
        }
lag_notice_done:;
    }

    /* Audit L15 visibility rule (pinned by the _Static_asserts in
     * ui_page_home.c): the lag notice yields to the trip strip, and the
     * progress wrap hides while either strip shows, so the rail never shares
     * the column with more than one extra block. */
    if (s_ui_home_trip_strip != NULL && s_ui_home_lag_notice != NULL &&
        !lv_obj_has_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN);
    }
    if ((s_ui_home_trip_strip != NULL && !lv_obj_has_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN)) ||
        (s_ui_home_lag_notice != NULL && !lv_obj_has_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN))) {
        lv_obj_add_flag(s_ui_home_progress_wrap, LV_OBJ_FLAG_HIDDEN);
    }

    /* LCD-COOL (owner 2026-12-26): the cooling banner. A trip strip and the standing-divergence notice have priority and hide it; the other lag-notice
     * texts (finish short, TC noise) and the progress block give way to it, so the column never holds more than the banner, the graph row and the
     * action row (the _Static_assert in ui_page_home.c). A new run of any kind hides it in the same tick (run state read live). */
    ui_home_cool_refresh(st, (s_ui_home_trip_strip != NULL && !lv_obj_has_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN)) ||
                                 (s_ui_home_lag_notice != NULL && !lv_obj_has_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN) && (s_lag_pick == UI_HOME_NOTICE_DIVERGED || s_lag_pick == UI_HOME_NOTICE_SAFETY_SILENT)),
                         (st->weld_mask & 0x07u) != 0u ? COOLING_LEAD_WELD : /* WELD-REPORT: a firing ends hot, so this banner replaces the stuck relay notice for hours: it must say it */
                         st->state == PROFILE_EXEC_FAULTED ? COOLING_LEAD_FAULT : (s_lag_pick == UI_HOME_NOTICE_FINISH_SHORT ? s_cool_lead : COOLING_LEAD_NONE));
    if (s_ui_home_cool_visible) {
        if (s_ui_home_lag_notice != NULL) lv_obj_add_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui_home_progress_wrap, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui_home_rail_watts_label, LV_OBJ_FLAG_HIDDEN);
    }

    /* Compact home chart -- see this file's header comment ("DESIRED SERIES
     * + PROGRESS BAR RETURN, part 2") for the idle-dot vs. whole-run-timeline
     * split. Same state==IDLE && history_count==0 gate ui_page_history.c
     * uses, so both pages flip from dot to timeline at the exact same
     * instant. profile_feasibility_plan_curve() is also used by the
     * progress-bar block further down -- computed once here and passed down
     * rather than called twice per tick. 2026-08-22: the progress bar itself
     * is gone (see this function's tail comment), but plan_pts/plan_n are
     * still needed for the chart's planned-ahead series and time-axis label,
     * so the call stays -- only its total-seconds return value is now
     * discarded. */
    /* static: LVGL-task-only, keeps the plan curve between ticks so it is
     * rebuilt only when the run's segments change (LCD audit L27) and takes
     * this callback's deepest-stack frame down by the array size. */
    static profile_plan_point_t plan_pts[1 + 2 * PROFILE_MAX_SEGMENTS];
    static size_t s_plan_cache_n = 0;
    static uint32_t s_plan_cache_key = 0;
    static bool s_plan_cache_valid = false;
    static EXT_RAM_BSS_ATTR float s_hist_t[UI_PAGE_HOME_CHART_POINTS];
    static EXT_RAM_BSS_ATTR float s_hist_c[UI_PAGE_HOME_CHART_POINTS];
    static EXT_RAM_BSS_ATTR float s_hist_d[UI_PAGE_HOME_CHART_POINTS];
    size_t plan_n = 0;
    /* LCDIDLE (owner 2026-12-26: the graph always shows the whole firing): anything but RUNNING/PAUSED draws the whole-firing kiln log, see
     * ui_page_home_live.c (DONE, FAULTED, IDLE, and the relay phase). The executor's 5 h 20 min history ring is no longer drawn. The hold of the
     * run view's axis hold belongs to the log epoch, not to this view (ui_home_whole_axis_apply), so a new firing never inherits the last one's. */
    const ui_home_graph_mode_t gmode = ui_home_graph_mode_now(st->state);
    if (gmode != UI_HOME_GRAPH_RUN) {
        ui_home_chart_draw_live(gmode == UI_HOME_GRAPH_RELAY);
    } else {
        /* RUN view: the executor is RUNNING or PAUSED (DONE and FAULTED draw the after view, ui_page_home_live.c).
         * LCDIDLE: the kiln curve and the commanded setpoint come from the whole-firing log (kiln_temp_log.h, one sample every 30 s, halved
         * when full), indexed by MONOTONIC time and drawn on a wall-clock axis from the run's start, so a run of any length keeps its
         * beginning, a pause shows as the time it really took, and a clock step cannot move the curve. */
        bool state_active = (st->state != PROFILE_EXEC_IDLE);
        /* 2026-12-25: the actual curve is the kiln average (mean of the zones in each history entry's own mask with a valid
         * reading), not one representative zone; the plan curve follows the setpoint that was really commanded. */
        /* The run's 0:00 is the log's: it is cleared when the firing starts. Wall clock (monotonic), so a pause shows as the time it took. */
        profile_kiln_log_view_t lv;
        const bool have_log = profile_executor_kiln_log_view(&lv);
        const uint32_t run_end_s = have_log ? lv.end_off_s : st->total_elapsed_s;
        const float wall_s = (float)run_end_s;
        float horizon_s;
        size_t rest_n = 0;
        {
            /* segments[]/run_start_c/total_elapsed_s are all meaningful once
             * state != IDLE (profile_executor.h's own field comments) --
             * profile_feasibility_plan_curve() is pure math over that copy,
             * safe to call from this refresh timer every tick. */
            uint32_t plan_key = 2166136261u; /* FNV-1a over the plan's inputs */
            {
                const uint8_t *kb = (const uint8_t *)st->segments;
                size_t kn = (size_t)st->segment_count * sizeof(st->segments[0]);
                for (size_t k = 0; k < kn; k++) { plan_key = (plan_key ^ kb[k]) * 16777619u; }
                const uint8_t *rb = (const uint8_t *)&st->run_start_c;
                for (size_t k = 0; k < sizeof(st->run_start_c); k++) { plan_key = (plan_key ^ rb[k]) * 16777619u; }
                plan_key = (plan_key ^ (uint32_t)st->segment_count) * 16777619u;
            }
            if (!s_plan_cache_valid || plan_key != s_plan_cache_key) {
                s_plan_cache_n = 0;
                (void)profile_feasibility_plan_curve(st->segments, st->segment_count, st->run_start_c,
                                                      plan_pts, sizeof(plan_pts) / sizeof(plan_pts[0]),
                                                      &s_plan_cache_n);
                s_plan_cache_key = plan_key;
                s_plan_cache_valid = true;
            }
            plan_n = s_plan_cache_n;
            /* 2026-12-25: the plan still to come, from the present setpoint (the full curve above is walked from the run
             * start over the CURRENT segment table, so it drifts from what was really commanded after a ramp lock, a
             * pause or a rewritten segment). The axis ends where that remaining plan ends. */
            rest_n = (st->segment_count > 0)
                         ? profile_plan_remaining_rate(st->segments, st->segment_count, st->segment_index,
                                                       st->dwelling, st->target_c, (float)st->dwell_remaining_s,
                                                       s_rest_pts, sizeof(s_rest_pts) / sizeof(s_rest_pts[0]), NULL, NULL, st->resume_climb_rate_c_per_hr)
                         : 0;
            float rest_end = (rest_n > 0) ? s_rest_pts[rest_n - 1].t : 0.0f;
            /* L26/L28: the axis follows a run that outlasts its plan, and is clamped so a tiny ramp rate cannot overflow the tick math. */
            horizon_s = ui_page_home_horizon_round_s(ui_page_home_active_horizon_s(wall_s + rest_end, wall_s)); /* moves once per 30 s at most (L8) */
        }

        unit_pref_t unit = unit_pref_get();
        bool have_range = false;
        float lo = 0.0f, hi = 0.0f;
        /* Count of real (non-NaN) actual points plotted this tick -- feeds
         * ui_page_home_legend_visibility()'s has_actual_multi so a lone
         * run_start_c anchor point (the very first tick of a run, before any
         * history sample exists) does not advertise an "Actual" legend row
         * for a line that has nothing visible to draw (a single point is not
         * a line, and per-point dot markers were removed elsewhere on this
         * chart -- see that function's header comment in
         * ui_page_home_graph.h). */
        size_t actual_point_count = 0;
        /* One locked pass over the log: bucket i is t_i seconds after the run's start (wall clock); s_hist_c = kiln average,
         * s_hist_d = the setpoint that was commanded (a gap where none was). The log covers the whole run from 0:00. */
        for (uint32_t i = 0; i < UI_PAGE_HOME_CHART_POINTS; i++) {
            s_hist_t[i] = (float)i * horizon_s / (float)(UI_PAGE_HOME_CHART_POINTS - 1);
        }
        (void)profile_executor_kiln_log_sample(s_hist_t, UI_PAGE_HOME_CHART_POINTS, s_hist_c, s_hist_d);
        const bool have_plan = state_active && rest_n > 0;
        const float now_s = wall_s; /* "now" on the wall-clock axis: the end of the run once it is DONE or FAULTED */
        size_t now_idx = UI_PAGE_HOME_CHART_POINTS;
        float live_avg_c = NAN;
        if (state_active) {
            now_idx = ui_page_home_now_bucket_index(horizon_s, now_s, UI_PAGE_HOME_CHART_POINTS);
            live_avg_c = (st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED) ? ui_home_live_kiln_mean(st) : NAN;
        }
        for (uint32_t i = 0; i < UI_PAGE_HOME_CHART_POINTS; i++) {
            float t_i = (UI_PAGE_HOME_CHART_POINTS > 1)
                            ? (float)i * horizon_s / (float)(UI_PAGE_HOME_CHART_POINTS - 1)
                            : 0.0f;

            float planned_c = NAN;
            if (have_plan) {
                /* Past the ring's reach (a run longer than the ring) the old full curve stands in. */
                float fb = (plan_n > 0 && t_i <= plan_pts[plan_n - 1].t) ? ui_home_plan_lookup(plan_pts, plan_n, t_i) : NAN;
                planned_c = ui_page_home_plan_joined(i, now_idx, t_i, now_s, s_hist_d[i], fb, st->target_c,
                                                     s_rest_pts, rest_n);
            }
            float planned_disp = unit_pref_convert(planned_c, unit, UNIT_PREF_KIND_ABSOLUTE);
            s_ui_home_chart_planned_pts[i] = (isnan(planned_disp) || ui_page_home_plan_dash_gap(i, now_idx))
                                                 ? LV_CHART_POINT_NONE : (int32_t)lroundf(planned_disp);
            if (!isnan(planned_disp)) {
                if (!have_range) { lo = hi = planned_disp; have_range = true; }
                else { if (planned_disp < lo) lo = planned_disp; if (planned_disp > hi) hi = planned_disp; }
            }

            /* The average curve: recorded kiln average per bucket, the live average in the bucket nearest now, nothing
             * after it. A bucket with no valid zone is a gap. */
            float recorded = (!isnan(s_hist_c[i]) || i != 0) ? s_hist_c[i] : st->run_start_c; /* the start anchor until the log has its first minute */
            float actual_c = state_active ? ui_page_home_actual_bucket(i, now_idx, recorded, live_avg_c) : recorded;
            if (!isnan(actual_c)) {
                float disp = unit_pref_convert(actual_c, unit, UNIT_PREF_KIND_ABSOLUTE);
                s_ui_home_chart_actual_pts[i] = isnan(disp) ? LV_CHART_POINT_NONE : (int32_t)lroundf(disp);
                if (!isnan(disp)) {
                    actual_point_count++;
                    if (!have_range) { lo = hi = disp; have_range = true; }
                    else { if (disp < lo) lo = disp; if (disp > hi) hi = disp; }
                }
            } else {
                s_ui_home_chart_actual_pts[i] = LV_CHART_POINT_NONE;
            }
        }
        /* lo/hi are the range of BOTH series across the loop above (the plan's peak anchors the view to where the firing is going, an actual
         * overshoot is never clipped). With nothing plotted yet there is nothing to range an axis over. */
        if (have_range) {
            /* LCDIDLE: the same round-step axis and hold as the after view (ui_home_whole_axis_apply), so the scale does not jump when the
             * run ends; the hold belongs to the log's epoch and is dropped when a new firing starts. */
            ui_home_whole_axis_apply(lo, hi, unit, have_log, have_log ? lv.start_s : 0u);
        } else {
            /* Nothing plotted yet this tick: nothing to honestly range an axis over. */
            ui_home_chart_hide_y_ticks();
        }
        /* X (time) ticks -- a real scale, not just a single span string
         * (2026-08-21 owner request: "I want a time scale on the LCD
         * chart"). 2026-08-30 owner request ("the LCD chart should always
         * show the same markers as the web page") and 2026-08-31 ("the times
         * ... should be at the bottom of the graph"): both spanned states
         * below now share ui_home_chart_set_x_ticks() -- main_page.html's
         * drawChartAxis() four-tick shape (tickCount=3: 0, 1/3, 2/3, full
         * span), laid out along the bottom edge -- honest per branch about
         * WHAT it is spanning, matching main_page.html's own choice of what
         * gets an axis at all (see ui_page_home_x_ticks()'s header comment in
         * ui_page_home_graph.h):
         *   - state_active: the chart's horizontal axis is the WHOLE-RUN
         *     PLANNED horizon (0..horizon_s) from profile_feasibility_
         *     plan_curve(), NOT a trailing "last N samples" window (this
         *     file's header comment, part 2) -- "0:00 | <mid> | <end>" is the
         *     actual planned duration being plotted, not a guess. Gated on
         *     plan_n > 0: horizon_s falls back to a hardcoded 1.0f guard a
         *     few lines up specifically to avoid a div-by-zero when the plan
         *     curve came back empty (e.g. a malformed/zero-segment profile)
         *     -- that fallback is a guard, not a real duration, so labelling
         *     it would be exactly the "confident wrong number" this task's
         *     own instructions warn against.
         *   - !state_active (idle, leftover history): there is no planned
         *     run to span -- horizon_s here is the RECENT-HISTORY window
         *     actually being plotted (oldest retained sample to now, see
         *     its own comment above), a genuine span exactly like
         *     main_page.html's drawHistoryChart() draws one over for its own
         *     idle-with-history case (rows.length>0 there too). Gated on
         *     count > 1 (need at least two samples for a non-zero span to be
         *     honest about); a single leftover sample has no span to show a
         *     scale for.
         *   - idle, NO history (handled entirely in the outer `if` above,
         *     not this else-branch): deliberately still gets no axis. A
         *     static per-channel dot is a single instant, not a series, to
         *     put a time scale on -- main_page.html's own equivalent state
         *     (drawIdleDots()) agrees: it only calls drawChartAxis() when
         *     there is an active plan PREVIEW (a profile picked but not yet
         *     started), and this page has no equivalent preview data to draw
         *     one from while IDLE (profile_executor_state_t's segments/
         *     run_start_c are only meaningful once state != IDLE, see
         *     profile_executor.h). Inventing a span here would be exactly the
         *     "confident wrong number" this task warns against, so it stays
         *     hidden -- see that branch's own comment. */
        bool has_span = have_plan;
        ui_home_chart_set_x_ticks(horizon_s, has_span);
        ui_home_chart_set_legend_name(false);
        /* Same "state_active && plan_n > 0" condition that gates the dashed
         * planned series and the current-position dot below -- the legend's
         * "Plan" row must never claim a series is drawn that isn't.
         * has_actual_multi (>=2 real actual points plotted this tick) is what
         * keeps the "Actual" row honest at the very start of a run -- see
         * ui_page_home_legend_visibility()'s header comment. */
        ui_home_chart_set_legend(has_span, actual_point_count >= 2, have_plan, false);
        if (have_plan) {
            /* Current-position dot -- see its own static declaration comment.
             * Only meaningful here (a live plan with a real horizon to place
             * a position along); positioned on the ACTUAL series when a real
             * sample already exists at that bucket, else on the PLANNED
             * series (covers the first tick or two of a run before any
             * actual sample has been recorded yet) so the dot never just
             * vanishes at the very start of a firing. */
            lv_point_t dot_pos;
            bool have_dot_pos = false;
            if (s_ui_home_chart_actual_pts[now_idx] != LV_CHART_POINT_NONE) {
                lv_chart_get_point_pos_by_id(s_ui_home_chart, s_ui_home_chart_actual_series, (uint32_t)now_idx, &dot_pos);
                have_dot_pos = true;
            } else if (s_ui_home_chart_planned_pts[now_idx] != LV_CHART_POINT_NONE) {
                lv_chart_get_point_pos_by_id(s_ui_home_chart, s_ui_home_chart_planned_series, (uint32_t)now_idx, &dot_pos);
                have_dot_pos = true;
            }
            if (have_dot_pos) {
                /* lv_chart_get_point_pos_by_id() returns a position relative
                 * to the chart's own top-left content origin, per its own
                 * doc comment (lv_chart.h) -- s_ui_home_chart_now_dot is a CHILD of
                 * s_ui_home_chart, so lv_obj_set_pos() (parent-relative) is the right
                 * call here, not lv_obj_align() or an absolute coordinate. */
                lv_obj_set_pos(s_ui_home_chart_now_dot, dot_pos.x - 3, dot_pos.y - 3);
                lv_obj_remove_flag(s_ui_home_chart_now_dot, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(s_ui_home_chart_now_dot, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            /* !has_span: idle with no history (a single static dot, not a
             * series -- see the block comment above) or a running state
             * whose plan curve came back empty. ui_home_chart_set_x_ticks() above
             * already hid all four tick labels for this case (has_span was
             * false), so only the now-dot needs hiding here. */
            lv_obj_add_flag(s_ui_home_chart_now_dot, LV_OBJ_FLAG_HIDDEN);
        }
        ui_home_chart_refresh_if_changed();
    }

    /* 2026-08-22 owner request: "remove whatever it is between the graph and
     * the start button" -- the run-state summary card (profile/state text,
     * live safety-trip banner, active kiln-config name) and the progress bar
     * (elapsed/remaining time) that used to live in this space are both
     * GONE, not just hidden -- see this function's/ui_page_home_build()'s
     * removed state_card/progress_row for what used to be here.
     * (The home page has its own trip strip, so a live safety trip is shown here too.) */

    /* Merged fire button -- label and color follow the same st->state this
     * function already polled above. Running/Paused reads "Stop" in the
     * danger accent; everything else (Idle/Done/Faulted) reads "Start" in
     * the start-ish accent. */
    if (st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED ||
        ui_page_home_stop_offered(false, autotune_engine_allzones_active_unlocked())) { /* relay phase of an all-zones run: executor IDLE, still heating */
        ui_label_set_text_if_changed(s_ui_home_fire_btn_label, "Stop");
        lv_obj_set_style_bg_color(s_ui_home_fire_btn, UI_THEME_ACCENT_5, 0);
    } else {
        ui_label_set_text_if_changed(s_ui_home_fire_btn_label, "Start");
        lv_obj_set_style_bg_color(s_ui_home_fire_btn, UI_THEME_ACCENT_4, 0);
    }

    /* Pause/Resume -- owner request 2026-08-30: "should show on the main
     * page of the lcd like it does on the web page" (app.js's sticky-bar
     * toggle button, next to Stop). Same toggle shape: one button whose
     * label/action flips with state, hidden (zero flex-row width, same
     * discipline as s_ui_home_trip_strip/s_ui_home_progress_wrap above) outside RUNNING/
     * PAUSED -- there is nothing to pause or resume in any other state.
     * No confirmation dialog, matching the web button exactly (only
     * Start/Stop confirm on either surface). */
    /* L11: an autotune shows Stop only (Pause does nothing there, and Edit has no firing to open). */
    const bool pe_ok = ui_page_home_pause_edit_offered(st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED,
                                                       st->profile_id == PROFILE_EXEC_AT_PROFILE_ID, autotune_engine_is_active_unlocked());
    if (pe_ok && st->state == PROFILE_EXEC_RUNNING) {
        ui_label_set_text_if_changed(s_ui_home_pause_btn_label, "Pause");
        lv_obj_remove_flag(s_ui_home_pause_btn, LV_OBJ_FLAG_HIDDEN);
    } else if (pe_ok && st->state == PROFILE_EXEC_PAUSED) {
        ui_label_set_text_if_changed(s_ui_home_pause_btn_label, "Resume");
        lv_obj_remove_flag(s_ui_home_pause_btn, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui_home_pause_btn, LV_OBJ_FLAG_HIDDEN);
    }

    /* Owner request 2026-09-28 -- Edit visible exactly when there is a
     * firing to edit, same RUNNING/PAUSED condition as Pause/Resume above. */
    if (pe_ok) {
        ui_label_set_text_if_changed(s_ui_home_edit_btn_label, "Edit");
        lv_obj_remove_flag(s_ui_home_edit_btn, LV_OBJ_FLAG_HIDDEN);
    } else if (st->state != PROFILE_EXEC_FAULTED && st->state != PROFILE_EXEC_RUNNING && st->state != PROFILE_EXEC_PAUSED && ui_home_live_edit_decision_owed()) {
        /* A live-edited working copy is waiting for Discard / Save as /
         * Overwrite (same condition as GET /api/profile/live's
         * pending_decision). The Edit slot is reused, relabeled; its tap is
         * the same PIN-gated callback and routes to the decision page. */
        ui_label_set_text_if_changed(s_ui_home_edit_btn_label, "Keep?");
        lv_obj_remove_flag(s_ui_home_edit_btn, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui_home_edit_btn, LV_OBJ_FLAG_HIDDEN);
    }
    free(st);
    free(ds);
}

/* True iff the persisted live-edit record says a decision is owed. The read
 * is an NVS read, so it is cached: re-read only when live_profile_generation()
 * moves (fork/save/clear all bump it), on the first call, and as a slow
 * backstop every UI_HOME_LIVE_EDIT_REREAD_TICKS refreshes (1 Hz). The caller
 * has already excluded RUNNING/PAUSED/FAULTED. */
#define UI_HOME_LIVE_EDIT_REREAD_TICKS 30
bool ui_home_live_edit_decision_owed(void)
{
    static bool s_valid;
    static bool s_pending;
    static uint32_t s_gen;
    static uint8_t s_ticks;
    uint32_t gen = live_profile_generation();
    if (!s_valid || gen != s_gen || ++s_ticks >= UI_HOME_LIVE_EDIT_REREAD_TICKS) {
        live_edit_record_t rec;
        s_pending = live_profile_load_record(&rec) && rec.pending;
        s_gen = gen;
        s_valid = true;
        s_ticks = 0;
    }
    return s_pending;
}

/* UI_PLAN.md 6.1 -- sets the profile-name label left of Start/Pause from the
 * SAME profile_executor_get_status() snapshot ui_home_refresh_cb() already
 * holds. No new producer call.
 *
 * While a run is up the snapshot already carries the name
 * (profile_exec_status_t::profile_name), so nothing is looked up at all.
 * While IDLE the snapshot carries NOTHING usable -- see
 * ui_home_resolve_profile_id()'s comment: get_status() zeroes profile_id for
 * an idle board, so reading it directly would label every idle dashboard
 * with user slot 0's name while Start ran something else entirely. The idle
 * branch therefore goes through that shared resolver, which is the same
 * function ui_home_fire_btn_cb()'s confirmation dialog uses.
 *
 * Owner decision, UI_PLAN.md 6.8 item 2: whenever the snapshot is not IDLE
 * the control is greyed (UI_THEME_COLOR_TEXT_SECONDARY) and its clickable
 * flag is cleared -- changing the profile under a running firing is out of
 * scope, so the affordance is removed rather than left to be tapped and
 * silently ignored. */
void ui_home_profile_label_refresh(const profile_exec_status_t *st)
{
    bool idle = (st->state == PROFILE_EXEC_IDLE);

    if (idle) {
        lv_obj_add_flag(s_ui_home_profile_btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_text_color(s_ui_home_profile_label, UI_THEME_COLOR_TEXT_PRIMARY, 0);

        uint8_t id = 0;
        char name[PROFILE_NAME_MAX_LEN + 1];
        if (ui_home_resolve_profile_id(st, &id) && ui_home_profile_name_for_id(id, name, sizeof(name))) {
            ui_label_set_text_if_changed(s_ui_home_profile_label, name);
        } else {
            ui_label_set_text_if_changed(s_ui_home_profile_label, "--");
        }
        return;
    }

    lv_obj_remove_flag(s_ui_home_profile_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_text_color(s_ui_home_profile_label, UI_THEME_COLOR_TEXT_SECONDARY, 0);
    ui_label_set_text_if_changed(s_ui_home_profile_label, st->profile_name[0] ? st->profile_name : "--");
}

/* UI_PLAN.md 6.5 -- fills the right-quarter rail. Called once per tick from
 * ui_home_refresh_cb() above, given pointers to the SAME ds/st snapshot
 * that callback already fetched -- no new dashboard_get_status()/
 * profile_executor_get_status() call, no new lock. All buffers here are
 * this function's OWN small locals, not ui_home_refresh_cb()'s -- see this
 * function's prototype (ui_page_home_internal.h) for why it is kept
 * out-of-line rather than inlined into that callback's body. */
_Static_assert(UI_PAGE_HOME_RAIL_AUX_CAPTION_COUNT == KILN_IO_RELAY_COUNT,
               "aux caption table must cover every relay");

void ui_home_rail_refresh(const dashboard_status_t *ds, const profile_exec_status_t *st)
{
    for (uint32_t i = 0; i < KILN_IO_RELAY_COUNT; i++) {
        bool on = ui_page_home_rail_pill_on(ds->io_ready && !ds->io_read_failed, ds->relay_on[i]);
        lv_obj_set_style_bg_color(s_ui_home_rail_relay_pill[i],
                                   on ? UI_THEME_ACCENT_4 : UI_THEME_COLOR_TEXT_SECONDARY, 0);
        /* Spare-relay WP-6: aux-bound relays carry an "A<n>" caption (state
         * only, no control). Written only on change so a steady state never
         * invalidates the pill. */
        lv_obj_t *cap_lbl = lv_obj_get_child(s_ui_home_rail_relay_pill[i], 0);
        const char *cap_txt = ui_page_home_rail_aux_caption(ds->aux_enabled_mask, i);
        ui_label_set_text_if_changed(cap_lbl, cap_txt);
    }

    for (uint32_t i = 0; i < MAX31856_CHANNEL_COUNT; i++) {
        if (i >= s_ui_home_zone_count) {
            lv_obj_add_flag(s_ui_home_rail_zone_row[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(s_ui_home_rail_zone_row[i], LV_OBJ_FLAG_HIDDEN);

        char name_buf[20];
        if (!zones_config_get_name((uint8_t)i, name_buf, sizeof(name_buf)) || name_buf[0] == '\0') {
            snprintf(name_buf, sizeof(name_buf), "Zone %u", (unsigned)(i + 1));
        }
        ui_label_set_text_if_changed_dots(s_ui_home_rail_zone_name[i], name_buf);

        /* A6: the sensor shown is what the zone's thermo_mask names (a channel in any order, or
         * the J7 safety thermocouple), not channel == zone index. An unreadable mask falls back to legacy; mask 0 shows --. */
        bool valid = false;
        bool stale = false;
        float zone_temp_c = 0.0f;
        {
            uint8_t zmask = 0;
            bool got_mask = zones_config_get_thermo_mask((uint8_t)i, &zmask);
            bool have_mask = got_mask && zones_thermo_mask_zone_has_tc(zmask);
            if (got_mask && !have_mask) {
                /* TC-less ON/OFF zone: no sensor, shows "--" (valid stays false). The legacy
                 * channel == zone index fallback is only for an unreadable mask. */
            } else if (have_mask && zmask == 8u) {
                valid = ds->safety_temp_valid;
                zone_temp_c = ds->safety_temp_c;
            } else {
                uint8_t want = (uint8_t)i;
                if (have_mask) {
                    want = 0;
                    while (!((zmask >> want) & 1u)) {
                        want++;
                    }
                }
                for (size_t k = 0; k < ds->channel_count; k++) {
                    if (ds->channels[k].channel == want) {
                        valid = ds->channels[k].valid;
                        stale = ds->channels[k].stale;
                        zone_temp_c = ds->channels[k].temp_c;
                        break;
                    }
                }
            }
        }
        char temp_buf[16];
        ui_page_home_rail_format_zone_temp(valid, valid && stale, zone_temp_c, ds->temp_unit,
                                           temp_buf, sizeof(temp_buf));
        ui_label_set_text_if_changed(s_ui_home_rail_zone_temp[i], temp_buf);

        int pct = st->zones[i].active ? ui_page_home_rail_duty_pct(st->zones[i].duty) : 0;
        lv_bar_set_value(s_ui_home_rail_zone_bar[i], pct, LV_ANIM_OFF);
    }

    char watts_buf[16];
    ui_page_home_rail_format_kiln_watts(ds->power_valid, ds->power_w, watts_buf, sizeof(watts_buf));
    if (watts_buf[0] == '\0' || s_ui_home_cool_visible) { /* LCD-COOL: the watts line gives its height to the cooling banner (ui_page_home.c budget) */
        lv_obj_add_flag(s_ui_home_rail_watts_label, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(s_ui_home_rail_watts_label, LV_OBJ_FLAG_HIDDEN);
        ui_label_set_text_if_changed(s_ui_home_rail_watts_label, watts_buf);
    }
}
