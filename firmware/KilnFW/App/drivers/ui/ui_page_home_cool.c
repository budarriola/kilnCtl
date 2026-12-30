/* LCD-COOL (owner 2026-12-26: "when the firing completes it should show a banner over the graph saying the cooling rate and expected time to
 * reach safe opening temperature"): the cooling banner of the home page, the LCD twin of the dashboard's banner (main_page.html coolBannerText).
 *
 * One label above the graph row (built hidden in ui_page_home_build(), zero height while hidden like the trip strip). The sentences come from
 * control/cooling_text.c (pure, host-tested); this file only decides WHEN it shows and touches the label when its text changes.
 * LVGL task only, from the 1 Hz refresh.
 *
 * Shown when the service has something to say (cooling_service_get(), O(1), one short critical section, a copy of the report) and
 *   - no firing or autotune runs or is paused (a new start hides it in the same tick: the check reads the live executor state, not the service's
 *     report, which is up to 60 s old), and
 *   - no trip strip and no standing-divergence notice shows (they have priority; the strip and the notice never share the column with it).
 * While it shows, the progress block, the TC-noise and finish-short notices and the rail's watts line give way (the budget in ui_page_home.c); the
 * finish-short notice is not lost: its lead ("Firing ended short.", "Target not reached.", "Cone reached.") opens the banner text, and a FAULTED
 * executor opens it with "Fault: not heating." (words per guard) (review 2026-12-26); the full notice returns when the banner ends.
 * Rebuilt on EVERY tick this runs (the page refresh returns early on other pages, so a counter would freeze there and show an old unit or an hour-old
 * time on return; the work is a small copy and a few snprintf calls); the label is written only when the text changes.
 * The report and the text live in PSRAM statics: nothing big is on the LVGL task's stack. */
#include "ui_page_home_internal.h"

#include <string.h>
#include <time.h>

#include "autotune_engine.h"
#include "cooling_service.h"
#include "cooling_text.h"
#include "esp_attr.h"
#include "unit_pref.h"

lv_obj_t *s_ui_home_cool_banner;
bool s_ui_home_cool_visible;

static EXT_RAM_BSS_ATTR cooling_report_t s_rep;
static EXT_RAM_BSS_ATTR char s_text[COOLING_TEXT_MAX];

static void fill_clock(const cooling_report_t *r, cooling_text_clock_t *c)
{
    c->valid = false;
    if (r->info.state != COOLING_COOLING || !r->info.eta_valid) return;
    const uint32_t utc = time_sync_utc_or_zero();
    if (utc == 0u) return;
    const time_t now_t = (time_t)utc, fin_t = (time_t)utc + (time_t)r->info.eta_s;
    struct tm now_tm, fin_tm;
    if (localtime_r(&now_t, &now_tm) == NULL || localtime_r(&fin_t, &fin_tm) == NULL) return;
    cooling_text_make_clock(&now_tm, &fin_tm, r->info.eta_s, c);
}

static void set_visible(bool on)
{
    if (on == s_ui_home_cool_visible) return;
    s_ui_home_cool_visible = on;
    if (on) {
        lv_obj_remove_flag(s_ui_home_cool_banner, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui_home_cool_banner, LV_OBJ_FLAG_HIDDEN);
        s_text[0] = '\0';
    }
}

bool ui_home_cool_hot_now(float *hot_c)
{
    cooling_service_get(&s_rep);
    if (s_rep.info.state != COOLING_COOLING) return false;
    if (hot_c != NULL) *hot_c = s_rep.info.hot_c;
    return true;
}

void ui_home_cool_refresh(const profile_exec_status_t *st, bool trip_or_divergence_visible, cooling_text_lead_t lead)
{
    if (s_ui_home_cool_banner == NULL) return;
    const bool run = st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED || autotune_engine_is_active_unlocked() ||
                     autotune_engine_allzones_active_unlocked();
    if (!cooling_text_banner_allowed(run, trip_or_divergence_visible)) {
        set_visible(false);
        return;
    }
    cooling_service_get(&s_rep);
    cooling_text_clock_t clk;
    fill_clock(&s_rep, &clk);
    if (cooling_text_banner(&s_rep.info, unit_pref_get() == UNIT_PREF_FAHRENHEIT, &clk, lead, st->fault_guard, s_text, sizeof(s_text)) == 0u) {
        set_visible(false);
        return;
    }
    ui_label_set_text_if_changed(s_ui_home_cool_banner, s_text);
    set_visible(true);
}
