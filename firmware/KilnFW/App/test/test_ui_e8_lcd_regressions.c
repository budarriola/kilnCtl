// E8 (docs/AUTOTUNE_ALL_ZONES_PLAN.md section 6, "LCD regressions"): the all-zones autotune adds no LCD screen, so these
// pin that the EXISTING LCD behaviour is not broken by it.
//   (a) the Temperature page's relay-refusal text for DASHBOARD_RELAY_ERR_RUNNING, and that each of its three causes
//       (a firing, an autotune run, a backup restore) reaches that verdict through the system-mode gate;
//   (b) the Home page shows an autotune bring-up (a RAM-only profile the executor runs as a firing) like a firing:
//       progress bar, Stop and Pause keyed on the executor state alone, with no autotune special case that would hide it.
#include "test_common.h"
#include "../drivers/safety/system_mode_gate.h"

#include <stdlib.h>
#include <string.h>

static const char *TEMP_C[] = {"../drivers/ui/ui_page_temperature.c", "App/drivers/ui/ui_page_temperature.c",
                               "firmware/KilnFW/App/drivers/ui/ui_page_temperature.c"};
static const char *OWNER_C[] = {"../drivers/owners/kiln_io_owner.c", "App/drivers/owners/kiln_io_owner.c",
                                "firmware/KilnFW/App/drivers/owners/kiln_io_owner.c"};
static const char *HOME_C[] = {"../drivers/ui/ui_page_home_refresh.c", "App/drivers/ui/ui_page_home_refresh.c",
                               "firmware/KilnFW/App/drivers/ui/ui_page_home_refresh.c"};

static char *src(const char *const *c) { return test_read_source_anchored(__FILE__, c[0], c, 3); }

void run_test_ui_e8_lcd_regressions(void)
{
    TEST_SECTION("E8a: LCD relay-refusal text, three causes through the gate");
    {
        sys_mode_snapshot_t idle;
        memset(&idle, 0, sizeof(idle));
        TEST_CHECK(!system_mode_gate_check(SYS_ACTION_RAW_RELAY_DEBUG_WRITE, &idle, NULL, 0),
                   "baseline: nothing running, relay write allowed");
        sys_mode_snapshot_t fire = idle, at = idle, restore = idle;
        fire.profile_running = true;
        at.autotune_running = true;
        restore.restore_in_flight = true;
        TEST_CHECK(system_mode_gate_check(SYS_ACTION_RAW_RELAY_DEBUG_WRITE, &fire, NULL, 0), "a firing refuses the relay write");
        TEST_CHECK(system_mode_gate_check(SYS_ACTION_RAW_RELAY_DEBUG_WRITE, &at, NULL, 0), "an autotune run refuses the relay write");
        TEST_CHECK(system_mode_gate_check(SYS_ACTION_RAW_RELAY_DEBUG_WRITE, &restore, NULL, 0), "a backup restore refuses the relay write");

        char *own = src(OWNER_C);
        int sites = 0;
        for (const char *q = own; q && (q = strstr(q, "mode_blocked ? KILN_IO_OWNER_RELAY_ERR_RUNNING")) != NULL; q++) sites++;
        TEST_CHECK(sites == 2, "both owner relay-ON paths (set and toggle) map the gate verdict to RELAY_ERR_RUNNING");
        free(own);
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
            const char *f = strstr(h, "if (st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED) {\n        lv_label_set_text(s_ui_home_fire_btn_label, \"Stop\")");
            if (!f) f = strstr(h, "if (st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED) {\r\n        lv_label_set_text(s_ui_home_fire_btn_label, \"Stop\")");
            TEST_CHECK(f != NULL, "RUNNING/PAUSED shows Stop (a bring-up run can be stopped from the LCD)");
            TEST_CHECK(strstr(h, "if (st->state == PROFILE_EXEC_RUNNING) {\n        lv_label_set_text(s_ui_home_pause_btn_label, \"Pause\")") != NULL ||
                           strstr(h, "if (st->state == PROFILE_EXEC_RUNNING) {\r\n        lv_label_set_text(s_ui_home_pause_btn_label, \"Pause\")") != NULL,
                       "RUNNING shows Pause");
            TEST_CHECK(strstr(h, "autotune_engine_is_active") == NULL,
                       "no autotune special case in the Home refresh: the bring-up state comes from the executor like a firing");
            free(h);
        }
    }
}
