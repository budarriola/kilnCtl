// Host tests for the LCD redundant-redraw removal: ui_label_util.h's
// set-text-if-changed guard (mocked lv_label_*), the home chart signature
// that gates lv_chart_refresh(), the refresh-path source pins, and
// panel_codec_swap16_buf() (bit-exact vs the original per-pixel loop).
#include "test_common.h"

#define UI_LABEL_UTIL_HOST 1
#include "../drivers/ui/ui_label_util.h"
#include "../drivers/ui/ui_page_home_graph.h"
#include "../drivers/hw/panel_codec.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct lv_obj_t {
    char text[64];
    int set_calls;
    int style_calls;
    void *ud;
    int dots; /* simulate LONG_DOT: truncate the stored text in place */
};

const char *lv_label_get_text(const lv_obj_t *obj) { return obj->text; }
uint32_t ui_label_test_hash_mask = 0xFFFFFFFFu;
void *lv_obj_get_user_data(const lv_obj_t *obj) { return obj->ud; }
void lv_obj_set_user_data(lv_obj_t *obj, void *ud) { obj->ud = ud; }
void lv_label_set_text(lv_obj_t *obj, const char *text)
{
    obj->set_calls++;
    snprintf(obj->text, sizeof(obj->text), "%s", text ? text : "");
    if (obj->dots && strlen(obj->text) > 5) {
        strcpy(obj->text + 5, "...");
    }
    obj->text[sizeof(obj->text) - 1] = '\0';
}

/* A refresh-style site: text via the guard, style applied unconditionally. */
static void refresh_site(lv_obj_t *l, const char *text)
{
    ui_label_set_text_if_changed(l, text);
    l->style_calls++;
}

static const char *HOME_LIVE_C[] = {"../drivers/ui/ui_page_home_live.c", "App/drivers/ui/ui_page_home_live.c",
                                    "firmware/KilnFW/App/drivers/ui/ui_page_home_live.c"};
static const char *HOME_REFRESH_C[] = {"../drivers/ui/ui_page_home_refresh.c", "App/drivers/ui/ui_page_home_refresh.c",
                                       "firmware/KilnFW/App/drivers/ui/ui_page_home_refresh.c"};

static void ref_swap(uint8_t *dst, const uint8_t *src, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        dst[i * 2] = src[i * 2 + 1];
        dst[i * 2 + 1] = src[i * 2];
    }
}

void run_test_ui_lcd_redraw(void)
{
    TEST_SECTION("ui_label_util: set text only when changed");
    {
        lv_obj_t l;
        memset(&l, 0, sizeof(l));
        ui_label_set_text_if_changed(&l, "A");
        TEST_CHECK(l.set_calls == 1 && strcmp(l.text, "A") == 0, "first write sets text");
        ui_label_set_text_if_changed(&l, "A");
        TEST_CHECK(l.set_calls == 1, "unchanged text makes no lv_label_set_text call (no invalidation)");
        ui_label_set_text_if_changed(&l, "B");
        TEST_CHECK(l.set_calls == 2 && strcmp(l.text, "B") == 0, "changed text sets exactly once");
        ui_label_set_text_if_changed(NULL, "x");
        TEST_CHECK(l.set_calls == 2, "NULL label is a no-op (no other label touched)");
        TEST_CHECK(ui_label_text_needs_set("a", NULL), "NULL text forwarded (behaves as before)");
        refresh_site(&l, "B");
        refresh_site(&l, "B");
        TEST_CHECK(l.set_calls == 2 && l.style_calls == 2, "style still applied every refresh when text unchanged");
    }

    TEST_SECTION("ui_label_util: LONG_DOT hash guard");
    {
        lv_obj_t d;
        memset(&d, 0, sizeof(d));
        d.dots = 1;
        ui_label_set_text_if_changed(&d, "a long status line");
        TEST_CHECK(d.set_calls == 1, "plain guard: first write sets");
        ui_label_set_text_if_changed(&d, "a long status line");
        TEST_CHECK(d.set_calls == 2, "plain guard never skips a truncated LONG_DOT label (why the hash helper exists)");
        memset(&d, 0, sizeof(d));
        d.dots = 1;
        ui_label_set_text_if_changed_dots(&d, "a long status line");
        ui_label_set_text_if_changed_dots(&d, "a long status line");
        TEST_CHECK(d.set_calls == 1, "dots helper: same long text skips despite in-place truncation");
        ui_label_set_text_if_changed_dots(&d, "another long line");
        TEST_CHECK(d.set_calls == 2, "dots helper: different text sets");
        ui_label_set_text_if_changed_dots(&d, "another long line");
        TEST_CHECK(d.set_calls == 2, "dots helper: repeat of the new text skips");
        ui_label_set_text_if_changed_dots(NULL, "x");
        TEST_CHECK(ui_label_text_hash("a") != ui_label_text_hash("b"), "hash differs for different text");
        /* forced hash collision: a different visible prefix must still be set */
        memset(&d, 0, sizeof(d));
        d.dots = 1;
        ui_label_test_hash_mask = 0;
        ui_label_set_text_if_changed_dots(&d, "alpha long banner");
        ui_label_set_text_if_changed_dots(&d, "omega long banner");
        TEST_CHECK(d.set_calls == 2 && strncmp(d.text, "omega", 5) == 0, "colliding hash with a different visible prefix is still written");
        ui_label_set_text_if_changed_dots(&d, "omega long banner");
        TEST_CHECK(d.set_calls == 2, "same text with matching visible prefix still skips under the mask");
        ui_label_test_hash_mask = 0xFFFFFFFFu;
    }

    TEST_SECTION("home chart signature gates lv_chart_refresh");
    {
        int32_t a[30], p[30];
        for (int i = 0; i < 30; i++) { a[i] = i; p[i] = 100 + i; }
        uint32_t s0 = ui_page_home_chart_signature(a, p, 30);
        TEST_CHECK(s0 == ui_page_home_chart_signature(a, p, 30), "same points -> same signature (refresh skipped)");
        a[29] += 1;
        TEST_CHECK(s0 != ui_page_home_chart_signature(a, p, 30), "actual point change alters signature");
        a[29] -= 1;
        p[0] += 1;
        TEST_CHECK(s0 != ui_page_home_chart_signature(a, p, 30), "planned point change alters signature");
        char *h = test_read_source_anchored(__FILE__, HOME_REFRESH_C[0], HOME_REFRESH_C, 3);
        TEST_CHECK(h != NULL, "ui_page_home_refresh.c found");
        if (h) {
            int raw = 0, gated = 0;
            for (const char *q = h; (q = strstr(q, "lv_chart_refresh(s_ui_home_chart)")) != NULL; q++) raw++;
            for (const char *q = h; (q = strstr(q, "ui_home_chart_refresh_if_changed();")) != NULL; q++) gated++;
            TEST_CHECK(raw == 1, "only the gated helper calls lv_chart_refresh");
            TEST_CHECK(gated == 1, "the run view's refresh site goes through the signature gate");
            TEST_CHECK(strstr(h, "ui_home_whole_axis_apply(lo, hi, unit, have_log, have_log ? lv.start_s : 0u)") != NULL &&
                           strstr(h, "ui_page_home_active_y_axis_range(lo") == NULL,
                       "the run view uses the same axis and epoch-keyed hold as the after view (the scale does not jump at the end of a run)");
            free(h);
            char *lv = test_read_source_anchored(__FILE__, HOME_LIVE_C[0], HOME_LIVE_C, 3);
            TEST_CHECK(lv != NULL, "ui_page_home_live.c found");
            if (lv) {
                int lg = 0, lraw = 0;
                for (const char *q = lv; (q = strstr(q, "ui_home_chart_refresh_if_changed();")) != NULL; q++) lg++;
                for (const char *q = lv; (q = strstr(q, "lv_chart_refresh(")) != NULL; q++) lraw++;
                TEST_CHECK(lg == 2 && lraw == 0, "both exits of the whole-firing log view go through the signature gate");
                /* LCDIDLE fix round: the axis hold belongs to the log epoch (a new firing never inherits the last one's scale), both views share
                 * it, the newest bucket is the live average (never blank), and a cooled firing's legend goes top right. */
                TEST_CHECK(strstr(lv, "s_ui_home_axis_hold_epoch_s != epoch_s") != NULL, "the axis hold is dropped when the log epoch changes");
                TEST_CHECK(strstr(lv, "ui_home_whole_axis_apply(lo, hi, unit, v.firing, v.start_s)") != NULL, "the after view draws its axis through the shared hold, keyed to the epoch");
                TEST_CHECK(strstr(lv, "s_log_temp_c[now_idx] = live_c") != NULL, "the newest bucket takes the live average");
                TEST_CHECK(strstr(lv, "v.closed && !relay_phase") != NULL, "the legend of a cooled firing goes top right");
                free(lv);
            }
        }
    }

    TEST_SECTION("panel_codec_swap16_buf bit-exact vs per-pixel loop (aligned fast path and unaligned fallback)");
    {
        static const size_t lens[] = {0, 1, 2, 3, 479, 480, 481};
        /* uint32_t-backed so offset 0 is genuinely 4-byte aligned (fast path) and 1..3 are not. */
        static uint32_t src_w[(2 * 481 + 16) / 4 + 1], got_w[(2 * 481 + 16) / 4 + 1], want_w[(2 * 481 + 16) / 4 + 1];
        uint8_t *src = (uint8_t *)src_w, *got = (uint8_t *)got_w, *want = (uint8_t *)want_w;
        for (size_t i = 0; i < sizeof(src_w); i++) src[i] = (uint8_t)(i * 37u + 11u);
        int bad = 0;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            for (size_t so = 0; so < 4; so++) {
                for (size_t doff = 0; doff < 4; doff++) {
                    memset(got, 0xA5, sizeof(got_w));
                    memset(want, 0xA5, sizeof(want_w));
                    panel_codec_swap16_buf(got + doff, src + so, lens[li]);
                    ref_swap(want + doff, src + so, lens[li]);
                    if (memcmp(got, want, sizeof(got_w)) != 0) bad++;
                }
            }
        }
        TEST_CHECK(bad == 0, "lengths 0,1,2,3,479,480,481 x src offset 0..3 x dst offset 0..3 match, no overrun");
    }

    TEST_SECTION("ui_page_home_build resets the chart signature");
    {
        static const char *BUILD_C[] = {"../drivers/ui/ui_page_home.c", "App/drivers/ui/ui_page_home.c",
                                        "firmware/KilnFW/App/drivers/ui/ui_page_home.c"};
        char *b = test_read_source_anchored(__FILE__, BUILD_C[0], BUILD_C, 3);
        TEST_CHECK(b != NULL, "ui_page_home.c found");
        if (b) {
            const char *r = strstr(b, "ui_home_chart_sig_reset();");
            const char *s = strstr(b, "lv_chart_set_series_ext_y_array(s_ui_home_chart, s_ui_home_chart_actual_series");
            TEST_CHECK(r != NULL && s != NULL && r < s, "build resets the signature before wiring the series arrays");
            free(b);
        }
        char *h = test_read_source_anchored(__FILE__, HOME_REFRESH_C[0], HOME_REFRESH_C, 3);
        if (h) {
            const char *f = strstr(h, "void ui_home_chart_sig_reset(void)");
            const char *v = f ? strstr(f, "s_chart_sig_valid = false;") : NULL;
            const char *e = f ? strstr(f, "\n}") : NULL;
            TEST_CHECK(v != NULL && e != NULL && v < e, "the reset clears the valid flag (next refresh redraws)");
            free(h);
        }
    }

    TEST_SECTION("swap fast path source pin and flush-failure heal pins");
    {
        static const char *PC_C[] = {"../drivers/hw/panel_codec.c", "App/drivers/hw/panel_codec.c",
                                     "firmware/KilnFW/App/drivers/hw/panel_codec.c"};
        static const char *LP_C[] = {"../drivers/ui/lvgl_port.c", "App/drivers/ui/lvgl_port.c",
                                     "firmware/KilnFW/App/drivers/ui/lvgl_port.c"};
        char *pc = test_read_source_anchored(__FILE__, PC_C[0], PC_C, 3);
        TEST_CHECK(pc != NULL, "panel_codec.c found");
        if (pc) {
            const char *f = strstr(pc, "void panel_codec_swap16_buf(");
            const char *w = f ? strstr(f, "swap16_word_t") : NULL;
            TEST_CHECK(f != NULL && w != NULL, "the 32-bit word path exists in panel_codec_swap16_buf");
            /* body = from the function to end of file (it is the last function) */
            TEST_CHECK(f != NULL && strstr(f, "memcpy") == NULL && strstr(f, "__builtin_bswap") == NULL &&
                           strstr(f, "bswap32") == NULL,
                       "the swap function has no memcpy or bswap (ROM calls on Xtensa)");
            free(pc);
        }
        char *lp = test_read_source_anchored(__FILE__, LP_C[0], LP_C, 3);
        TEST_CHECK(lp != NULL, "lvgl_port.c found");
        if (lp) {
            int sets = 0;
            for (const char *q = lp; (q = strstr(q, "s_flush_failed = true;")) != NULL; q++) sets++;
            TEST_CHECK(sets == 4, "s_flush_failed is set at all 4 flush failure paths");
            int warns = 0;
            for (const char *q = lp; (q = strstr(q, "if (flush_warn_ok()) ESP_LOGW(")) != NULL; q++) warns++;
            TEST_CHECK(warns == 4, "all 4 flush failure WARNs are rate limited");
            TEST_CHECK(strstr(lp, "#define LVGL_PORT_FLUSH_FAIL_RATE_MS 1000u") != NULL, "the bound is 1000 ms");
            const char *sf = strstr(lp, "static void lvgl_port_service_flush_failed(void)");
            const char *lim = sf ? strstr(sf, "< LVGL_PORT_FLUSH_FAIL_RATE_MS) return;") : NULL;
            const char *clr = sf ? strstr(sf, "s_flush_failed = false;") : NULL;
            TEST_CHECK(lim != NULL && clr != NULL && lim < clr, "the heal checks the rate limit before clearing the flag");
            const char *task = strstr(lp, "lvgl_port_service_flush_failed();");
            const char *tick = task ? strstr(task, "lv_timer_handler()") : NULL;
            TEST_CHECK(task != NULL && tick != NULL, "the heal service call is followed by lv_timer_handler() in the task loop");
            free(lp);
        }
    }
}
