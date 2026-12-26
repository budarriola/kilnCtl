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
            const char *f = strstr(h, "if (st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED) {\n        ui_label_set_text_if_changed(s_ui_home_fire_btn_label, \"Stop\")");
            if (!f) f = strstr(h, "if (st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED) {\r\n        ui_label_set_text_if_changed(s_ui_home_fire_btn_label, \"Stop\")");
            TEST_CHECK(f != NULL, "RUNNING/PAUSED shows Stop (a bring-up run can be stopped from the LCD)");
            TEST_CHECK(strstr(h, "if (st->state == PROFILE_EXEC_RUNNING) {\n        ui_label_set_text_if_changed(s_ui_home_pause_btn_label, \"Pause\")") != NULL ||
                           strstr(h, "if (st->state == PROFILE_EXEC_RUNNING) {\r\n        ui_label_set_text_if_changed(s_ui_home_pause_btn_label, \"Pause\")") != NULL,
                       "RUNNING shows Pause");
            TEST_CHECK(strstr(h, "autotune") == NULL && strstr(h, "AUTOTUNE") == NULL && strstr(h, "Autotune") == NULL,
                       "no autotune token anywhere in the Home refresh: the bring-up state comes from the executor like a firing");
            TEST_CHECK(strstr(h, "ui_page_home_notice_pick(") != NULL && strstr(h, "st->state == PROFILE_EXEC_DONE && st->finish_short") != NULL,
                       "G4CLIMB: the Home notice strip shows the finished-short line for a DONE run with the status finish_short flag (until the next run clears it)");
            free(h);
        }
    }
}
