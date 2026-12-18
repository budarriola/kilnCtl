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
};

const char *lv_label_get_text(const lv_obj_t *obj) { return obj->text; }
void lv_label_set_text(lv_obj_t *obj, const char *text)
{
    obj->set_calls++;
    snprintf(obj->text, sizeof(obj->text), "%s", text ? text : "");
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
        TEST_CHECK(1, "NULL label is a no-op");
        TEST_CHECK(ui_label_text_needs_set("a", NULL), "NULL text forwarded (behaves as before)");
        refresh_site(&l, "B");
        refresh_site(&l, "B");
        TEST_CHECK(l.set_calls == 2 && l.style_calls == 2, "style still applied every refresh when text unchanged");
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

    TEST_SECTION("panel_codec_swap16_buf bit-exact vs per-pixel loop");
    {
        static const size_t lens[] = {0, 1, 2, 3, 479, 480, 481};
        uint8_t src[2 * 481 + 8], got[2 * 481 + 8], want[2 * 481 + 8];
        for (size_t i = 0; i < sizeof(src); i++) src[i] = (uint8_t)(i * 37u + 11u);
        int bad = 0;
        for (size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); li++) {
            for (size_t off = 0; off < 4; off++) {
                memset(got, 0xA5, sizeof(got));
                memset(want, 0xA5, sizeof(want));
                panel_codec_swap16_buf(got + off, src + off, lens[li]);
                ref_swap(want + off, src + off, lens[li]);
                if (memcmp(got, want, sizeof(got)) != 0) bad++;
            }
        }
        TEST_CHECK(bad == 0, "all lengths 0,1,2,3,479,480,481 at offsets 0..3 match, no overrun");
    }
}
