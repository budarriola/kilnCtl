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
    int32_t x, y;
    int pos_calls;
    int dots; /* simulate LONG_DOT: truncate the stored text in place */
};

const char *lv_label_get_text(const lv_obj_t *obj) { return obj->text; }
void *lv_obj_get_user_data(const lv_obj_t *obj) { return obj->ud; }
void lv_obj_set_user_data(lv_obj_t *obj, void *ud) { obj->ud = ud; }
int32_t lv_obj_get_x(const lv_obj_t *obj) { return obj->x; }
int32_t lv_obj_get_y(const lv_obj_t *obj) { return obj->y; }
void lv_obj_set_pos(lv_obj_t *obj, int32_t x, int32_t y) { obj->pos_calls++; obj->x = x; obj->y = y; }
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

    TEST_SECTION("ui_label_util: LONG_DOT hash guard and set_pos guard");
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
        lv_obj_t p;
        memset(&p, 0, sizeof(p));
        ui_obj_set_pos_if_changed(&p, 3, 4);
        ui_obj_set_pos_if_changed(&p, 3, 4);
        TEST_CHECK(p.pos_calls == 1, "set_pos skipped when coordinates unchanged");
        ui_obj_set_pos_if_changed(&p, 3, 5);
        TEST_CHECK(p.pos_calls == 2 && p.y == 5, "set_pos issued when a coordinate changes");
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
            TEST_CHECK(gated == 2, "both refresh sites go through the signature gate");
            free(h);
        }
    }

    TEST_SECTION("panel_codec_swap16_buf bit-exact vs per-pixel loop (aligned fast path and unaligned fallback)");
    {
        static const size_t lens[] = {0, 1, 2, 3, 479, 480, 481};
        /* uint32_t-backed so offset 0 is genuinely 4-byte aligned (fast path) and 1..3 are not. */
        static uint32_t src_w[(2 * 481 + 16) / 4 + 1], got_w[(2 * 481 + 16) / 4 + 1], want_w[(2 * 481 + 16) / 4 + 1];
        uint8_t *src = (uint8_t *)src_w, *got = (uint8_t *)got_w, *want = (uint8_t *)want_w;
        for (size_t i = 0; i < sizeof(src_w); i++) src[i] = (uint8_t)(i * 37u + 11u);
        int bad = 0, aligned_cases = 0;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            for (size_t so = 0; so < 4; so++) {
                for (size_t doff = 0; doff < 4; doff++) {
                    memset(got, 0xA5, sizeof(got_w));
                    memset(want, 0xA5, sizeof(want_w));
                    panel_codec_swap16_buf(got + doff, src + so, lens[li]);
                    ref_swap(want + doff, src + so, lens[li]);
                    if (memcmp(got, want, sizeof(got_w)) != 0) bad++;
                    if (so == 0 && doff == 0) aligned_cases++;
                }
            }
        }
        TEST_CHECK(aligned_cases == 7, "the aligned fast path was exercised for every length");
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
}
