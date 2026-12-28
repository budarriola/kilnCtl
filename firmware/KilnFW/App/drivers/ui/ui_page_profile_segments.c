#include "ui_page_profile_segments.h"

#include <stdio.h>

#include "esp_attr.h" /* EXT_RAM_BSS_ATTR -- s_prof */

#include "profile_feasibility.h"
#include "profiles_builtin.h"
#include "profiles_http.h"
#include "ui_page_profile_detail.h"
#include "ui_page_home_graph.h"
#include "ui_theme.h"
#include "ui_topbar.h"
#include "unit_pref.h"

/* Arithmetic (same style as every other page in this pass), against the real
 * ~267px content budget:
 *
 *     row list: 4 rows x 48px + 3 gaps (4px each) ... 204px
 *                                                     ------
 *                                                      204px  <= 267px  OK
 *
 * The nav row's Back/Prev/Next moved into the shared top bar (ui_topbar.c)
 * in the 2026-08-21 icon-topbar pass, freeing the 44px + 4px gap they used
 * to cost here -- see ui_page_profiles_mine.c's header comment for the
 * identical rationale. Only the "N of M" indicator still lives in content.
 *
 * Read-only rows (spec explicitly allows shorter than
 * UI_THEME_MIN_TOUCH_TARGET_PX for a non-tap-target row -- these are not
 * clickable) so 4 fit per page; up to PROFILE_MAX_SEGMENTS (12) needs at
 * most 3 pages. */
#define ROWS_PER_PAGE 4
#define ROW_HEIGHT_PX 48
#define SEGMENTS_LIST_HEIGHT_PX (ROW_HEIGHT_PX * ROWS_PER_PAGE + (UI_THEME_PADDING_PX / 2) * (ROWS_PER_PAGE - 1))

static EXT_RAM_BSS_ATTR profile_t s_prof; /* PSRAM: profile_t grew (WP5a trims), no internal-RAM growth */
static bool s_prof_valid;
static profile_seg_verdict_t s_seg_verdict[PROFILE_MAX_SEGMENTS];
static uint8_t s_page_count;
static uint8_t s_page;

static lv_obj_t *s_list;
static lv_obj_t *s_indicator;
static ui_topbar_t s_tb;

static void render_page(void)
{
    if (!s_list) {
        return;
    }
    lv_obj_clean(s_list);

    if (!s_prof_valid) {
        lv_obj_t *none = lv_label_create(s_list);
        lv_obj_set_style_text_color(none, UI_THEME_COLOR_TEXT_SECONDARY, 0);
        lv_label_set_text(none, "Profile not found");
        return;
    }

    uint8_t start = (uint8_t)(s_page * ROWS_PER_PAGE);
    for (uint8_t i = start; i < s_prof.segment_count && i < (uint8_t)(start + ROWS_PER_PAGE); i++) {
        lv_obj_t *row = lv_obj_create(s_list);
        lv_obj_set_width(row, lv_pct(100));
        lv_obj_set_height(row, ROW_HEIGHT_PX);
        lv_obj_set_style_bg_color(row, UI_THEME_COLOR_CARD, 0);
        lv_obj_set_style_radius(row, UI_THEME_CORNER_RADIUS_PX, 0);
        lv_obj_set_style_pad_all(row, UI_THEME_PADDING_PX / 4, 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE); /* read-only row, not a tap target */
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        /* Feasibility colouring, per-segment, same rule as
         * ui_page_profile_detail.c's whole-profile card: too_fast/unreachable
         * -> dark red left border, unknown -> no marking, ok -> ordinary. */
        profile_seg_verdict_t v = s_seg_verdict[i];
        if (v == PROFILE_SEG_TOO_FAST || v == PROFILE_SEG_UNREACHABLE) {
            lv_obj_set_style_border_width(row, 3, 0);
            lv_obj_set_style_border_side(row, LV_BORDER_SIDE_LEFT, 0);
            lv_obj_set_style_border_color(row, UI_THEME_ACCENT_5, 0);
            lv_obj_set_style_pad_left(row, UI_THEME_PADDING_PX, 0);
        }

        lv_obj_t *label = lv_label_create(row);
        lv_obj_set_style_text_color(label, UI_THEME_COLOR_TEXT_PRIMARY, 0);
        char buf[64];
        /* LCD item 2 (2026-08-21): this row is READ-ONLY (the row is not
         * clickable -- see this file's own comment a few lines up), so both
         * numbers are pure display and safe to run through unit_pref_convert()
         * -- unlike ui_page_profile_builder_segment.c's editable target/ramp
         * cards, nothing here can feed a converted value back into
         * s_prof.segments[i], which stays Celsius in memory regardless of
         * what's painted. Target is an ABSOLUTE reading (a real setpoint,
         * +32 offset is correct); ramp is a RATE (magnitude only, no +32 --
         * unit_pref.h's own comment: "a rate has no such point to add") AND
         * its unit label changes alongside the number ("C/hr" -> "F/hr") --
         * scaling the number while leaving the old label is the "silent
         * corruption" case that header warns about. */
        unit_pref_t pref = unit_pref_get();
        float target_disp = unit_pref_convert(s_prof.segments[i].target_c, pref, UNIT_PREF_KIND_ABSOLUTE);
        float ramp_disp = unit_pref_convert(s_prof.segments[i].ramp_c_per_hr, pref, UNIT_PREF_KIND_RATE);
        const char *suffix = unit_pref_suffix(pref);
        char dwell[24];
        ui_page_home_format_hm_words((uint32_t)s_prof.segments[i].dwell_min * 60u, dwell, sizeof(dwell)); /* L9: "1 h 30 min", never "90min" */
        snprintf(buf, sizeof(buf), "Seg %u: %.0f%s @ %.0f%s/hr, dwell %s", (unsigned)(i + 1),
                 (double)target_disp, suffix, (double)ramp_disp, suffix, dwell);
        lv_label_set_text(label, buf);
        lv_obj_center(label);
    }

    if (s_indicator) {
        lv_label_set_text_fmt(s_indicator, "%u of %u", (unsigned)(s_page + 1), (unsigned)(s_page_count ? s_page_count : 1));
    }

    ui_topbar_set_prev_enabled(&s_tb, s_page > 0);
    ui_topbar_set_next_enabled(&s_tb, (uint8_t)(s_page + 1) < s_page_count);
}

static void prev_cb(lv_event_t *e)
{
    (void)e;
    if (s_page > 0) {
        s_page--;
        render_page();
    }
}

static void next_cb(lv_event_t *e)
{
    (void)e;
    if (s_page + 1 < s_page_count) {
        s_page++;
        render_page();
    }
}

void ui_page_profile_segments_prepare(void)
{
    uint8_t id = ui_page_profile_detail_get_id();
    s_prof_valid = profiles_http_get(id, &s_prof);
    s_page = 0;

    if (s_prof_valid) {
        profile_feasibility_profile_mask(s_prof.zone_mask, &s_prof, s_seg_verdict, PROFILE_MAX_SEGMENTS);
        s_page_count = (uint8_t)((s_prof.segment_count + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE);
        if (s_page_count == 0) {
            s_page_count = 1;
        }
    } else {
        s_page_count = 1;
    }

    {
        const builtin_profile_t *b = (id >= PROFILE_BUILTIN_ID_BASE) ? profiles_builtin_entry(id) : NULL;
        char buf[64];
        snprintf(buf, sizeof(buf), "Segments -- %s", s_prof_valid ? (b ? b->title : s_prof.name) : "?");
        ui_topbar_set_title(&s_tb, buf);
    }

    render_page();
}

lv_obj_t *ui_page_profile_segments_build(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, UI_THEME_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(scr, UI_THEME_PADDING_PX, 0);
    lv_obj_set_style_pad_gap(scr, UI_THEME_PADDING_PX / 2, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    ui_topbar_create(scr, &(ui_topbar_cfg_t){
        .title = "Segments",
        .back_page = "profile_detail",
        .show_home = true,
        .prev_cb = prev_cb,
        .next_cb = next_cb,
    }, &s_tb);

    s_indicator = lv_label_create(scr);
    lv_obj_set_style_text_color(s_indicator, UI_THEME_COLOR_TEXT_SECONDARY, 0);
    lv_label_set_text(s_indicator, "");

    s_list = lv_obj_create(scr);
    lv_obj_set_width(s_list, lv_pct(100));
    lv_obj_set_height(s_list, SEGMENTS_LIST_HEIGHT_PX);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_list, 0, 0);
    lv_obj_set_style_pad_all(s_list, 0, 0);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(s_list, UI_THEME_PADDING_PX / 2, 0);
    lv_obj_remove_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);

    ui_topbar_raise(&s_tb);

    render_page();
    return scr;
}
