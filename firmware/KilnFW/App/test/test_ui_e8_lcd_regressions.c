// E8 (docs/AUTOTUNE_ALL_ZONES.md section 6, "LCD regressions"): the all-zones autotune adds no LCD screen, so these
// pin that the EXISTING LCD behaviour is not broken by it.
//   (a) the Temperature page's relay-refusal text for DASHBOARD_RELAY_ERR_RUNNING and the owner -> dashboard mapping that
//       produces it (the three causes, a firing, an autotune run and a backup restore, are covered at the gate by
//       test_system_mode_gate.c);
//   (b) the Home page shows an autotune bring-up (a RAM-only profile the executor runs as a firing) like a firing:
//       progress bar, Stop and Pause keyed on the executor state alone, with no autotune special case that would hide it.
#include "test_common.h"

#include <stdlib.h>
#include <string.h>

static const char *TEMP_C[] = {"../drivers/ui/ui_page_temperature.c", "App/drivers/ui/ui_page_temperature.c",
                               "firmware/KilnFW/App/drivers/ui/ui_page_temperature.c"};
static const char *OWNER_C[] = {"../drivers/owners/kiln_io_owner.c", "App/drivers/owners/kiln_io_owner.c",
                                "firmware/KilnFW/App/drivers/owners/kiln_io_owner.c"};
static const char *HOME_C[] = {"../drivers/ui/ui_page_home_refresh.c", "App/drivers/ui/ui_page_home_refresh.c",
                               "firmware/KilnFW/App/drivers/ui/ui_page_home_refresh.c"};

static const char *ACT_C[] = {"../drivers/ui/ui_page_home_actions.c", "App/drivers/ui/ui_page_home_actions.c",
                              "firmware/KilnFW/App/drivers/ui/ui_page_home_actions.c"};

static const char *DASH_C[] = {"../drivers/http/dashboard_http.c", "App/drivers/http/dashboard_http.c",
                               "firmware/KilnFW/App/drivers/http/dashboard_http.c"};

static char *src(const char *const *c) { return test_read_source_anchored(__FILE__, c[0], c, 3); }

void run_test_ui_e8_lcd_regressions(void)
{
    TEST_SECTION("E8a: LCD relay-refusal text and the owner/dashboard mapping (the gate itself is test_system_mode_gate.c)");
    {
        char *own = src(OWNER_C);
        int sites = 0;
        for (const char *q = own; q && (q = strstr(q, "mode_blocked ? KILN_IO_OWNER_RELAY_ERR_RUNNING")) != NULL; q++) sites++;
        TEST_CHECK(sites == 2, "both owner relay-ON paths (set and toggle) map the gate verdict to RELAY_ERR_RUNNING");
        free(own);
        char *d = src(DASH_C);
        const char *dm = d ? strstr(d, "case KILN_IO_OWNER_RELAY_ERR_RUNNING:") : NULL;
        const char *dr = dm ? strstr(dm, "return DASHBOARD_RELAY_ERR_RUNNING;") : NULL;
        const char *dn = dm ? strstr(dm, "case KILN_IO_OWNER_RELAY_ERR_IO_FAIL:") : NULL;
        TEST_CHECK(dr != NULL && dn != NULL && dr < dn,
                   "dashboard_http.c maps KILN_IO_OWNER_RELAY_ERR_RUNNING to DASHBOARD_RELAY_ERR_RUNNING");
        free(d);
        char *t = src(TEMP_C);
        const char *c = t ? strstr(t, "case DASHBOARD_RELAY_ERR_RUNNING:") : NULL;
        TEST_CHECK(c && strstr(c, "\"Relay %u refused -- firing/autotune/restore active\"") != NULL &&
                       strstr(c, "\"Relay %u refused -- firing/autotune/restore active\"") < strstr(c, "break;"),
                   "the LCD shows the exact firing/autotune/restore refusal text for RELAY_ERR_RUNNING");
        free(t);
    }

    TEST_SECTION("E8b: Home page shows an autotune bring-up like a firing");
    {
        char *h = src(HOME_C);
        TEST_CHECK(h != NULL, "ui_page_home_refresh.c found");
        if (h) {
            TEST_CHECK(strstr(h, "bool bar_running = (st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED ||") != NULL,
                       "the progress bar is keyed on the executor state (RUNNING/PAUSED/...)");
            /* RUNNING/PAUSED, or an all-zones autotune that is active in any phase (relay phase: executor IDLE), shows Stop */
            const char *f = strstr(h, "if (st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED ||");
            const char *fz = f ? strstr(f, "ui_page_home_stop_offered(false, autotune_engine_allzones_active_unlocked())) {") : NULL;
            const char *fs = fz ? strstr(fz, "ui_label_set_text_if_changed(s_ui_home_fire_btn_label, \"Stop\")") : NULL;
            const char *fe = fs ? strstr(fs, "} else {") : NULL;
            TEST_CHECK(f != NULL && fz != NULL && fs != NULL && fz < fs && fe != NULL && strstr(fe, "ui_label_set_text_if_changed(s_ui_home_fire_btn_label, \"Start\")") != NULL,
                       "RUNNING/PAUSED shows Stop (a bring-up run can be stopped from the LCD), and so does an active all-zones autotune in its relay phase");
            TEST_CHECK(strstr(h, "if (pe_ok && st->state == PROFILE_EXEC_RUNNING) {\n        ui_label_set_text_if_changed(s_ui_home_pause_btn_label, \"Pause\")") != NULL ||
                           strstr(h, "if (pe_ok && st->state == PROFILE_EXEC_RUNNING) {\r\n        ui_label_set_text_if_changed(s_ui_home_pause_btn_label, \"Pause\")") != NULL,
                       "RUNNING shows Pause");
            TEST_CHECK(strstr(h, "ui_page_home_notice_pick(") != NULL && strstr(h, "st->state == PROFILE_EXEC_DONE && pe_fs_told(st->finish_short)") != NULL,
                       "G4CLIMB: the Home notice strip shows the finished-short line for a DONE run with the status finish_short flag (until the next run clears it)");
            TEST_CHECK(strstr(h, "ui_page_home_finish_short_text(true, true, early_end, wr.reason == (uint8_t)WZR_PLATEAU_END && (wr.mask & (uint8_t)(wr.mask - 1u)) != 0u, fs_buf") != NULL,
                       "NOCTHOT M3: the finished-short line says 'all elements' when a plateau end's release mask names more than one zone (no current sensor says which element)");
            TEST_CHECK(strstr(h, "ui_page_home_tc_noise_visible(tcn_bar_running, s_tcn_tick) && ui_page_home_tc_noise_text(") != NULL,
                       "TCNOISE: the latched notice shows only in turns (it must not hide the progress block for the whole firing)");
            TEST_CHECK(strstr(h, "lv_obj_set_height(s_ui_home_lag_notice, UI_PAGE_HOME_PROGRESS_WRAP_PX)") != NULL && strstr(h, "lv_obj_set_height(s_ui_home_lag_notice, UI_PAGE_HOME_STRIP_HEIGHT_PX)") != NULL,
                       "TCNOISE: the notice line is as high as the progress block it alternates with, so the chart keeps its size (no resize every few seconds)");
            TEST_CHECK(strstr(h, "ui_safety_view_derive(ds->diag_ever_received, ds->diag_state, ds->diag_age_ms).diag_unknown, &s_silent_ticks)") != NULL && strstr(h, "st->state == PROFILE_EXEC_IDLE && !ds->zones_config_valid && !ds->zones_config_load_fault") != NULL &&
                           strstr(h, "ui_page_home_notice_pick(s_ui_home_trip_strip != NULL && !lv_obj_has_flag(s_ui_home_trip_strip, LV_OBJ_FLAG_HIDDEN), safety_silent, standing_diverged, pause_text, fs_text, setup_text)") != NULL && strstr(h, "ui_home_cool_hot_now(&cool_hot_c)") != NULL,
                       "LCDFIX 5: the home notice strip is fed by the silent-safety-processor and first-setup (only while Start would be refused) conditions");
            TEST_CHECK(strstr(h, "(unsigned)idx[i] + 1u); /* 1-based like the web page */") != NULL,
                       "an unnamed lagging zone reads Zone 1, 2, 3 like the web page and the TCNOISE line");
            /* the only autotune tokens: the include and the lock-free all-zones read behind the Stop offer (relay phase); the bring-up state itself
             * still comes from the executor like a firing */
            int stray = 0;
            for (const char *p = h; *p;) {
                const char *e = strchr(p, '\n'); size_t n = e ? (size_t)(e - p) : strlen(p);
                char line[512]; if (n >= sizeof(line)) n = sizeof(line) - 1; memcpy(line, p, n); line[n] = 0;
                if ((strstr(line, "autotune") || strstr(line, "AUTOTUNE") || strstr(line, "Autotune")) && !strstr(line, "#include \"autotune_engine.h\"") &&
                    !strstr(line, "ui_page_home_stop_offered(false, autotune_engine_allzones_active_unlocked())) {") && !strstr(line, "autotune_engine_get_warmup_hold(); /* ATCANDLE-L5 */") && !strstr(line, "ATWIN L2") && !strstr(line, "/* L11: an autotune shows Stop only") && !strstr(line, "PROFILE_EXEC_AT_PROFILE_ID, autotune_engine_is_active_unlocked());") && !strstr(line, "autotune_engine_allzones_ended_reason_unlocked(") && !strstr(line, "ui_page_home_autotune_end_line(") &&
                    !strstr(line, "if (!fs_text && st->state == PROFILE_EXEC_IDLE && !autotune_engine_is_active_unlocked() && !autotune_engine_allzones_active_unlocked()) { /* FSNOTICE-REBOOT")) stray++;
                p = e ? e + 1 : p + n;
            }
            TEST_CHECK(stray == 0, "no autotune token in the Home refresh beyond the include, the one unlocked all-zones read behind the Stop offer, the same read that hides the last-firing line, and the lock-free warm-up-hold read (ATCANDLE-L5), the L11 read that hides Pause and Edit during an autotune, and the ATWIN L2 ended-reason notice (one lock-free read, one pure text function)");
            TEST_CHECK(strstr(h, "const bool end_have = autotune_engine_allzones_ended_reason_unlocked(end_reason, sizeof(end_reason));") != NULL &&
                           strstr(h, "const bool end_firing = st->state != PROFILE_EXEC_IDLE && st->profile_id != PROFILE_EXEC_AT_PROFILE_ID;") != NULL &&
                           strstr(h, "if (!fs_text) fs_text = ui_page_home_autotune_end_line(&s_az_end_latch, st->state == PROFILE_EXEC_IDLE, end_firing, autotune_engine_allzones_active_unlocked(), end_have ? end_reason : NULL, fs_buf, sizeof(fs_buf)) > 0;") != NULL,
                       "ATWIN L2: the Home refresh asks the engine for the ended reason and shows it through the latch (a later firing hides it): the wiring is not switched off");
            TEST_CHECK(strstr(h, "autotune_engine_allzones_active_unlocked()") != NULL && strstr(h, "autotune_engine_allzones_active()") == NULL,
                       "the Home refresh reads the all-zones flag without taking the engine lock");
            free(h);
        }
    }
    TEST_SECTION("P1: the LCD offers Stop (never Start) for an all-zones autotune in any phase, and a confirmed Stop ends the whole autotune");
    {
        char *h = src(ACT_C);
        TEST_CHECK(h != NULL, "ui_page_home_actions.c found");
        if (h) {
            {   /* LCDFIX 6: a refused Pause or Resume is told, with the executor's reason */
                const char *pr = strstr(h, "static void ui_home_pause_resume_gated_cb(void *user_data)");
                const char *pa = pr ? strstr(pr, "if (!profile_executor_pause()) {") : NULL;
                const char *pn = pa ? strstr(pa, "ui_home_notice(\"Cannot Pause\", why);") : NULL;
                const char *re = pn ? strstr(pn, "if (!profile_executor_resume()) {") : NULL;
                const char *rn = re ? strstr(re, "profile_executor_resume_refusal(why, sizeof(why))") : NULL;
                const char *rt = rn ? strstr(rn, "ui_home_notice(\"Cannot Resume\", why);") : NULL;
                TEST_CHECK(pa != NULL && pn != NULL && re != NULL && rn != NULL && rt != NULL, "LCDFIX 6: a refused Pause and a refused Resume each open a notice with the refusal reason (the result is no longer dropped)");
            }
            const char *tap = strstr(h, "void ui_home_fire_btn_cb(lv_event_t *e)");
            const char *gate = tap ? strstr(tap, "ui_page_home_stop_offered(profile_executor_get_active_id(&active_id), autotune_engine_allzones_active_unlocked())") : NULL;
            const char *els = gate ? strstr(gate, "} else {") : NULL;
            TEST_CHECK(gate != NULL && els != NULL, "the tap takes the Stop branch while an all-zones autotune is active, read without waiting for the engine lock");
            const char *yes = strstr(h, "static void ui_home_confirm_stop_yes_cb(void *user_data)");
            const char *act = yes ? strstr(yes, "ui_page_home_stop_action(user_data != NULL, autotune_engine_allzones_active(), active, id == PROFILE_EXEC_AT_PROFILE_ID, profile_executor_state_is_faulted())") : NULL;
            const char *hl = act ? strstr(act, "case UI_HOME_STOP_HALT: ui_home_do_stop();") : NULL;
            const char *chg = hl ? strstr(hl, "The run changed. Nothing was stopped.") : NULL;
            const char *yes_end = yes ? strstr(yes, "static void ui_home_show_start_confirm(void)") : NULL;
            TEST_CHECK(act != NULL && hl != NULL && chg != NULL && yes_end != NULL && chg < yes_end,
                       "the confirmed Stop is the executor halt for an autotune and a firing alike, and a changed run is said, not silent");
            {
                const char *ab = strstr(h, "autotune_engine_abort_operator(");
                const char *eo = strstr(h, "case UI_HOME_STOP_ENGINE_ONLY: autotune_engine_abort_operator(");
                TEST_CHECK(ab != NULL && ab == eo + strlen("case UI_HOME_STOP_ENGINE_ONLY: ") && strstr(ab + 1, "autotune_engine_abort_operator(") == NULL,
                           "the only operator abort of the engine is the FAULTED-executor case (engine alone, trip kept); the halt carries every other Stop");
            }
            TEST_CHECK(strstr(h, "const bool at = live ? (live_id == PROFILE_EXEC_AT_PROFILE_ID) : autotune_engine_allzones_active();") != NULL,
                       "MEDIUM-1: the Stop dialog names the run from the live executor first");
            const char *sg = strstr(h, "static void ui_home_show_stop_confirm_gated_cb(void *user_data)");
            const char *sge = sg ? strstr(sg, "ui_home_show_stop_confirm();") : NULL;
            const char *sgc = sg ? strstr(sg, "if (!autotune_engine_allzones_active() && !profile_executor_get_active_id(&id)) {") : NULL;
            const char *sgm = sgc ? strstr(sgc, "The run has ended. Nothing was stopped.") : NULL;
            TEST_CHECK(sgc != NULL && sgm != NULL && sge != NULL && sgm < sge,
                       "the PIN-gated Stop re-checks that a run is active and says so when it ended");
            const char *st = strstr(h, "static void ui_home_show_start_confirm_gated_cb(void *user_data)");
            const char *ret = st ? strstr(st, "if (autotune_engine_allzones_active() || profile_executor_get_active_id(&id)) {") : NULL;
            const char *shw = ret ? strstr(ret, "ui_home_show_start_confirm();") : NULL;
            TEST_CHECK(ret != NULL && shw != NULL && strstr(ret, "Nothing was started.") != NULL && strstr(ret, "Nothing was started.") < shw,
                       "a run that began while the PIN keypad was open never gets a Start dialog and the operator is told");
            TEST_CHECK(strstr(h, ".user_data = at ? (void *)(uintptr_t)1u : NULL,") != NULL, "the Stop dialog carries what it named to the confirm");
            free(h);
        }
    }
}
