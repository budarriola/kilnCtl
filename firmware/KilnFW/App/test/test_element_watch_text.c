// Host tests for persist/element_watch_text.c (AGEFW-2): the JSON fragment, the one LCD line and the event-log decision, over every state, with small buffers.
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "../drivers/persist/element_watch_text.h"

static ew_out_t mk(uint8_t st, uint8_t zone, uint8_t pct, uint8_t counted, uint8_t needed, uint8_t stage)
{
    ew_out_t o;
    memset(&o, 0, sizeof(o));
    o.state = st; o.zone = zone; o.percent = pct; o.counted = counted; o.needed = needed; o.stage = stage;
    return o;
}

static void test_json(void)
{
    char b[EW_TEXT_JSON_MAX];
    ew_out_t o = mk(EW_ST_ZONE_WEAKER, 0, 30, 0, 0, 0);
    size_t n = element_watch_text_json(&o, b, sizeof(b));
    TEST_CHECK(n == strlen(b) && strcmp(b, "{\"state\":\"zone_weaker\",\"zone\":0,\"zones\":1,\"percent\":30,\"counted\":0,\"needed\":0,\"stage\":0,\"last_use\":\"none\"}") == 0, "zone weaker fragment");
    o = mk(EW_ST_MEASURING, 0, 0, 2, 3, 1);
    n = element_watch_text_json(&o, b, sizeof(b));
    TEST_CHECK(n > 0 && strstr(b, "\"state\":\"measuring\"") && strstr(b, "\"counted\":2,\"needed\":3,\"stage\":1,\"last_use\":"), "measuring fragment carries the counters");
    static const struct { uint8_t st; const char *w; } W[] = {
        {EW_ST_NORMAL, "normal"}, {EW_ST_WEAKER, "weaker"}, {EW_ST_STRONGER, "stronger"}, {EW_ST_STEP, "step"}, {EW_ST_WIRING, "wiring"}, {EW_ST_NO_RESULT, "no_result"},
    };
    for (unsigned i = 0; i < sizeof(W) / sizeof(W[0]); i++) {
        char want[40];
        o = mk(W[i].st, 1, 15, 0, 0, 0);
        snprintf(want, sizeof(want), "\"state\":\"%s\"", W[i].w);
        TEST_CHECK(element_watch_text_json(&o, b, sizeof(b)) > 0 && strstr(b, want) != NULL, "every state has its word");
    }
    o = mk(EW_ST_NORMAL, 0, 0, 0, 0, 0);
    o.last_use = EW_USE_FAULT;
    TEST_CHECK(element_watch_text_json(&o, b, sizeof(b)) > 0 && strstr(b, "\"last_use\":\"fault\"}") != NULL, "json: last firing ended with a fault");
    o.last_use = EW_USE_SHORT;
    TEST_CHECK(element_watch_text_json(&o, b, sizeof(b)) > 0 && strstr(b, "\"last_use\":\"short\"}") != NULL, "json: last firing too short");
    o.last_use = EW_USE_SETUP;
    TEST_CHECK(element_watch_text_json(&o, b, sizeof(b)) > 0 && strstr(b, "\"last_use\":\"setup\"}") != NULL, "json: sensor settings changed");
    o.last_use = EW_USE_OTHER;
    TEST_CHECK(element_watch_text_json(&o, b, sizeof(b)) > 0 && strstr(b, "\"last_use\":\"other\"}") != NULL, "json: other");
    o.last_use = EW_USE_USED;
    TEST_CHECK(element_watch_text_json(&o, b, sizeof(b)) > 0 && strstr(b, "\"last_use\":\"used\"}") != NULL, "json: used");
    o.last_use = 99;
    TEST_CHECK(element_watch_text_json(&o, b, sizeof(b)) > 0 && strstr(b, "\"last_use\":\"none\"}") != NULL, "json: unknown value reads as none");
    o = mk(EW_ST_NONE, 0, 0, 0, 0, 0);
    TEST_CHECK(element_watch_text_json(&o, b, sizeof(b)) == 0 && b[0] == '\0', "state NONE: nothing (no key at all)");
    o = mk(77, 0, 0, 0, 0, 0);
    TEST_CHECK(element_watch_text_json(&o, b, sizeof(b)) == 0, "an unknown state: nothing");
    TEST_CHECK(element_watch_text_json(NULL, b, sizeof(b)) == 0 && element_watch_text_json(&o, NULL, 10) == 0 && element_watch_text_json(&o, b, 0) == 0, "NULL and zero capacity are safe");
    /* worst case: every number at its widest still fits EW_TEXT_JSON_MAX */
    o = mk(EW_ST_ZONE_WEAKER, 255, 255, 255, 255, 255);
    n = element_watch_text_json(&o, b, sizeof(b));
    TEST_CHECK(n > 0 && n < EW_TEXT_JSON_MAX, "worst case fits the documented maximum");
    /* small buffers: never truncated, never overrun (a guard byte after the buffer stays) */
    o = mk(EW_ST_ZONE_WEAKER, 2, 30, 0, 0, 0);
    const size_t full = element_watch_text_json(&o, b, sizeof(b));
    int ok = 1;
    for (size_t cap = 1; cap <= full + 1u; cap++) {
        char g[EW_TEXT_JSON_MAX + 1];
        memset(g, 0x5A, sizeof(g));
        const size_t r = element_watch_text_json(&o, g, cap);
        if (cap <= full) { if (r != 0u || g[0] != '\0') ok = 0; }
        else if (r != full || strcmp(g, b) != 0) ok = 0;
        if (g[cap < sizeof(g) ? cap : sizeof(g) - 1u] != 0x5A && cap < sizeof(g) - 1u) ok = 0;
    }
    TEST_CHECK(ok, "every capacity below the length gives 0 and an empty string; the exact capacity+1 gives the whole text; no byte past the capacity is touched");
}

static void test_lcd(void)
{
    char b[EW_TEXT_LCD_MAX];
    ew_out_t o = mk(EW_ST_NORMAL, 0, 0, 0, 0, 0);
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Elements OK") == 0, "normal");
    o.last_use = EW_USE_USED;
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Elements OK") == 0, "normal after a used firing");
    o.last_use = EW_USE_FAULT;
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Elements not measured: fault") == 0, "normal but the last firing ended with a fault: no reassurance");
    o.last_use = EW_USE_SHORT;
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Elements not measured: firing too short") == 0, "last firing too short");
    o.last_use = EW_USE_SETUP;
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Elements not measured: sensors changed") == 0 && strlen(b) < EW_TEXT_LCD_MAX, "sensor settings changed");
    o.last_use = EW_USE_OTHER;
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Elements not measured last firing") == 0, "last firing could not be used");
    o = mk(EW_ST_WEAKER, 0, 15, 0, 0, 0);
    o.last_use = EW_USE_FAULT;
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Elements weaker ~15%") == 0, "a warning-type result keeps its own line after a fault");
    o = mk(EW_ST_WEAKER, 0, 15, 0, 0, 0);
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Elements weaker ~15%") == 0, "weaker with the rounded percent");
    o = mk(EW_ST_WEAKER, 0, 0, 0, 0, 0);
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Elements weaker") == 0, "weaker without a number");
    o = mk(EW_ST_ZONE_WEAKER, 2, 30, 0, 0, 0);
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Zone 3 weak") == 0, "one zone weaker names the zone 1-based");
    o = mk(EW_ST_MEASURING, 0, 0, 2, 3, 0);
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Measuring 2/6") == 0, "measuring, first round");
    o = mk(EW_ST_MEASURING, 0, 0, 0, 3, 1);
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Measuring 3/6") == 0, "second round: the count goes on, it does not fall back to 0");
    o = mk(EW_ST_STEP, 1, 40, 0, 0, 0);
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Zone 2 current dropped") == 0, "step");
    o = mk(EW_ST_STEP, 0, 40, 0, 0, 0);
    o.zones = 0x05u;
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Zones 1+3 current dropped") == 0, "step in two zones (AGEFW-1R mask)");
    o.zones = 0x07u;
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Zones 1+2+3 current dropped") == 0 && strlen(b) < EW_TEXT_LCD_MAX, "three zones fit");
    o.zones = 0x0Fu;
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "4 zones current dropped") == 0, "more than three zones give a count");
    o = mk(EW_ST_STEP, 1, 100, 0, 0, 0);
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Zone 2 no current") == 0, "a dead element (step 100 percent)");
    o.zones = 0x0Au;
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Zone 2 no current") == 0, "two zones stepped, the worst is dead: only that one is said to draw nothing");
    {
        char j[EW_TEXT_JSON_MAX];
        TEST_CHECK(element_watch_text_json(&o, j, sizeof(j)) > 0 && strstr(j, "\"zones\":10,") != NULL, "json carries the mask");
        o.zones = 0xFFu; o.zone = 255u; o.percent = 255u; o.counted = 255u; o.needed = 255u; o.stage = 255u;
        TEST_CHECK(element_watch_text_json(&o, j, sizeof(j)) > 0, "worst-case fragment fits EW_TEXT_JSON_MAX");
    }
    o = mk(EW_ST_WIRING, 0, 0, 0, 0, 0);
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Sensors swapped?") == 0, "wiring");
    o = mk(EW_ST_STRONGER, 0, 20, 0, 0, 0);
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Elements stronger") == 0, "stronger");
    o = mk(EW_ST_NO_RESULT, 1, 0, 0, 0, 0);
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) > 0 && strcmp(b, "Zone 2 not measured") == 0, "no result for a zone");
    o = mk(EW_ST_NONE, 0, 0, 0, 0, 0);
    TEST_CHECK(element_watch_text_lcd(&o, b, sizeof(b)) == 0 && b[0] == '\0', "unknown or empty state: no line");
    /* every line of every state fits EW_TEXT_LCD_MAX at its widest and 26 characters was the limit of the first version */
    int fits = 1;
    for (uint8_t st = EW_ST_MEASURING; st <= EW_ST_NO_RESULT; st++) {
        o = mk(st, 255, 255, 255, 255, 1);
        size_t n = element_watch_text_lcd(&o, b, sizeof(b));
        if (n == 0u || n >= EW_TEXT_LCD_MAX) fits = 0;
    }
    TEST_CHECK(fits, "the widest numbers still fit EW_TEXT_LCD_MAX");
    o = mk(EW_ST_ZONE_WEAKER, 2, 30, 0, 0, 0);
    char s[8];
    TEST_CHECK(element_watch_text_lcd(&o, s, sizeof(s)) == 0 && s[0] == '\0', "a buffer too small for the line gives no line, never half of one");
    TEST_CHECK(element_watch_text_lcd(NULL, b, sizeof(b)) == 0 && element_watch_text_lcd(&o, NULL, 5) == 0, "NULL is safe");
}

static void test_events(void)
{
    ew_event_mem_t m;
    memset(&m, 0, sizeof(m));
    bool warn = false;
    uint8_t zone = 0;
    int32_t arg = 0;
    char note[EW_TEXT_NOTE_MAX];
    ew_out_t o = mk(EW_ST_STEP, 1, 40, 0, 0, 0);
    TEST_CHECK(!element_watch_text_event_due(&m, false, &o, &warn, &zone, &arg, note, sizeof(note)) && !m.known, "before the owner published: nothing and nothing learned");
    TEST_CHECK(!element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)) && m.known, "the first look after boot only learns (a stored result is no change)");
    TEST_CHECK(!element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)), "the same state again: nothing");
    o = mk(EW_ST_STEP, 1, 40, 0, 0, 0);
    o.zones = 0x06u;
    TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)) && strcmp(note, "step z2+3 -40%") == 0, "a second zone joining the step is a new entry");
    o = mk(EW_ST_STEP, 1, 100, 0, 0, 0);
    o.zones = 0x06u;
    TEST_CHECK(!element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)), "percent alone makes no entry");
    o = mk(EW_ST_STEP, 1, 40, 0, 0, 0);
    TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)), "the mask shrinking back is a new entry");
    o = mk(EW_ST_STEP, 1, 45, 0, 0, 0);
    TEST_CHECK(!element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)), "only the percent moved: nothing");
    o = mk(EW_ST_NORMAL, 0, 0, 0, 0, 0);
    TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)) && !warn && strcmp(note, "elements ok") == 0 && zone == 0xFFu && arg == 0,
               "back from a warning state: one INFO entry");
    TEST_CHECK(!element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)), "and only once");
    o = mk(EW_ST_WEAKER, 0, 15, 0, 0, 0);
    TEST_CHECK(!element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)), "normal to weaker: not a warning state, no entry");
    o = mk(EW_ST_ZONE_WEAKER, 2, 30, 0, 0, 0);
    TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)) && warn && zone == 2 && arg == 30 && strcmp(note, "weak z3 -30%") == 0,
               "to one zone weaker: one WARN entry naming zone and percent");
    o = mk(EW_ST_ZONE_WEAKER, 0, 30, 0, 0, 0);
    TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)) && warn && zone == 0, "another zone weak: a new entry");
    o = mk(EW_ST_STEP, 0, 40, 0, 0, 0);
    TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)) && warn && strcmp(note, "step z1 -40%") == 0, "warning to another warning: an entry");
    o = mk(EW_ST_WIRING, 0, 0, 0, 0, 0);
    TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)) && warn && zone == 0xFFu && strcmp(note, "swap?") == 0, "wiring changed");
    o = mk(EW_ST_MEASURING, 0, 0, 0, 3, 0);
    TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)) && !warn && strcmp(note, "measuring") == 0, "back to measuring: INFO, not \"ok\"");
    /* leaving a warning is written as what the result is now, never as "ok" when it is not */
    static const struct { uint8_t st, z, pct; const char *note; } L[] = {
        {EW_ST_NONE, 0, 0, "record cleared"}, {EW_ST_WEAKER, 0, 15, "all weaker -15%"}, {EW_ST_NO_RESULT, 1, 0, "z2 no result"}, {EW_ST_STRONGER, 0, 15, "elements ok"},
    };
    for (unsigned i = 0; i < sizeof(L) / sizeof(L[0]); i++) {
        o = mk(EW_ST_STEP, 0, 40, 0, 0, 0);
        (void)element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note));
        o = mk(L[i].st, L[i].z, L[i].pct, 0, 0, 0);
        TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)) && !warn && strcmp(note, L[i].note) == 0, L[i].note);
    }
    /* the longest notes are whole: three zones, and a dead zone with two others that dropped */
    o = mk(EW_ST_STEP, 0, 95, 0, 0, 0); o.zones = 7u;
    TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)) && strcmp(note, "step 1+2+3 -95%") == 0, "three zones: the percent is not cut");
    o = mk(EW_ST_STEP, 1, 100, 0, 0, 0); o.zones = 7u;
    TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)) && zone == 1 && strcmp(note, "dead z2 +z1+3") == 0, "one dead, two dropped");
    o = mk(EW_ST_STEP, 1, 100, 0, 0, 0);
    TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note)) && strcmp(note, "dead z2") == 0, "one dead zone alone");
    /* a short note field cuts the text but is always terminated */
    memset(&m, 0, sizeof(m));
    o = mk(EW_ST_NORMAL, 0, 0, 0, 0, 0);
    (void)element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, note, sizeof(note));
    o = mk(EW_ST_STEP, 1, 40, 0, 0, 0);
    char tiny[5];
    memset(tiny, 'x', sizeof(tiny));
    TEST_CHECK(element_watch_text_event_due(&m, true, &o, &warn, &zone, &arg, tiny, sizeof(tiny)) && tiny[sizeof(tiny) - 1] == '\0', "a small note buffer is terminated");
    TEST_CHECK(element_watch_text_is_warning(EW_ST_ZONE_WEAKER) && element_watch_text_is_warning(EW_ST_STEP) && element_watch_text_is_warning(EW_ST_WIRING) &&
                   !element_watch_text_is_warning(EW_ST_WEAKER) && !element_watch_text_is_warning(EW_ST_STRONGER) && !element_watch_text_is_warning(EW_ST_NORMAL) &&
                   !element_watch_text_is_warning(EW_ST_NO_RESULT) && !element_watch_text_is_warning(EW_ST_MEASURING),
               "the warning states are exactly one zone weaker, step and wiring");
}

/* the kind for a program that heats zones `heat`; *z = the zones the notice names (0 = all of them) */
static ew_start_t note(const ew_out_t *o, uint8_t heat, float top, float lim, uint8_t *z)
{
    uint8_t mine = 0x5Au;
    const ew_start_t k = element_watch_start_note(o, heat, top, lim, &mine);
    if (z != NULL) *z = mine;
    return k;
}

static const char *lcd_note(const ew_out_t *o, uint8_t heat, float top, float lim)
{
    static char line[EW_START_LCD_MAX];
    line[0] = 'x';
    const size_t n = element_watch_start_text_lcd(o, heat, top, lim, line, sizeof(line));
    return n == strlen(line) ? line : "length wrong";
}

static void test_start_note(void)
{
    TEST_SECTION("AGEFW-3: the notice before a start (display only): shown loss, zones that heat, program top against the stated maximum");
    ew_out_t o = mk(EW_ST_WEAKER, 0, 20, 0, 0, 0);
    uint8_t z = 0;
    TEST_CHECK(note(&o, 7u, 1280.0f, 1355.0f, &z) == EW_START_MAY && z == 0u, "weaker 20 percent, top 94 percent of the maximum: notice for all zones");
    TEST_CHECK(strcmp(lcd_note(&o, 7u, 1280.0f, 1355.0f), "Elements weak: may fall short") == 0, "the LCD line");
    TEST_CHECK(note(&o, 1u, 1280.0f, 1355.0f, &z) == EW_START_MAY && z == 0u, "a kiln with one zone: the same");
    o.percent = 15;
    TEST_CHECK(note(&o, 7u, 1280.0f, 1355.0f, NULL) == EW_START_MAY, "15 percent is enough");
    o.percent = 10;
    TEST_CHECK(note(&o, 7u, 1280.0f, 1355.0f, NULL) == EW_START_NONE, "10 percent: no notice");
    o.percent = 0;
    TEST_CHECK(note(&o, 7u, 1280.0f, 1355.0f, NULL) == EW_START_NONE, "weaker with no number: no notice");
    o.percent = 30;
    TEST_CHECK(note(&o, 7u, 1016.8f, 1355.0f, NULL) == EW_START_MAY && note(&o, 7u, 1015.7f, 1355.0f, NULL) == EW_START_NONE && note(&o, 7u, 1000.0f, 1355.0f, NULL) == EW_START_NONE,
               "the program's top must be above 75 percent of the stated maximum (cone 04 on a 1355 C kiln is inside)");
    TEST_CHECK(note(&o, 7u, 1280.0f, 0.0f, NULL) == EW_START_NONE && note(&o, 7u, 0.0f, 1355.0f, NULL) == EW_START_NONE && note(&o, 7u, NAN, 1355.0f, NULL) == EW_START_NONE &&
                   note(&o, 7u, 1280.0f, NAN, NULL) == EW_START_NONE && note(&o, 7u, 1280.0f, -5.0f, NULL) == EW_START_NONE, "no stated maximum, no top, NaN: no notice");
    TEST_CHECK(note(&o, 0u, 1280.0f, 1355.0f, NULL) == EW_START_NONE && note(NULL, 7u, 1280.0f, 1355.0f, NULL) == EW_START_NONE, "a program that heats no zone, or no result: no notice");
    /* one zone weaker, and a sudden loss: the zones that heat in the program count */
    const uint8_t zoned[] = {EW_ST_ZONE_WEAKER, EW_ST_STEP};
    for (size_t i = 0; i < 2u; i++) {
        o = mk(zoned[i], 1, 30, 0, 0, 0);
        TEST_CHECK(note(&o, 7u, 1222.0f, 1355.0f, &z) == EW_START_MAY && z == 2u && strcmp(lcd_note(&o, 7u, 1222.0f, 1355.0f), "Zone 2 weak: may fall short") == 0, "zone 2 of three lost 30 percent");
        TEST_CHECK(note(&o, 5u, 1222.0f, 1355.0f, NULL) == EW_START_NONE && lcd_note(&o, 5u, 1222.0f, 1355.0f)[0] == '\0', "the weak zone does not heat in this program: no notice");
        TEST_CHECK(note(&o, 7u, 1000.0f, 1355.0f, NULL) == EW_START_NONE, "a cooler program: no notice");
        TEST_CHECK(note(&o, 2u, 1222.0f, 1355.0f, &z) == EW_START_MAY && z == 0u, "the only zone of the program: all of it");
        o.percent = 10;
        TEST_CHECK(note(&o, 7u, 1222.0f, 1355.0f, NULL) == EW_START_NONE, "10 percent in one zone: no notice");
        o.percent = 30;
        o.zones = 0x05u;
        o.zone = 2;
        TEST_CHECK(note(&o, 7u, 1222.0f, 1355.0f, &z) == EW_START_MAY && z == 5u && strcmp(lcd_note(&o, 7u, 1222.0f, 1355.0f), "Zones 1+3 weak: may fall short") == 0, "two of three zones");
        o.zones = 0x07u;
        TEST_CHECK(note(&o, 7u, 1222.0f, 1355.0f, &z) == EW_START_MAY && z == 0u && strcmp(lcd_note(&o, 7u, 1222.0f, 1355.0f), "Elements weak: may fall short") == 0, "every zone");
    }
    /* no current at all */
    o = mk(EW_ST_STEP, 1, 100, 0, 0, 0);
    TEST_CHECK(note(&o, 7u, 1222.0f, 1355.0f, &z) == EW_START_DEAD && z == 2u && strcmp(lcd_note(&o, 7u, 1222.0f, 1355.0f), "Zone 2 no current: likely too cool") == 0, "a dead zone of three");
    TEST_CHECK(note(&o, 7u, 600.0f, 1355.0f, NULL) == EW_START_DEAD && note(&o, 7u, 1222.0f, 0.0f, NULL) == EW_START_DEAD, "a dead zone gives no heat: the notice does not depend on the program's top or on a stated maximum");
    TEST_CHECK(note(&o, 5u, 1222.0f, 1355.0f, NULL) == EW_START_NONE && note(&o, 7u, 0.0f, 1355.0f, NULL) == EW_START_NONE, "dead zone not in the program, or a program without a target: no notice");
    o.zones = 0x03u;
    TEST_CHECK(note(&o, 7u, 1222.0f, 1355.0f, &z) == EW_START_DEAD && z == 2u, "one dead zone and one that dropped: only the dead one is named");
    TEST_CHECK(note(&o, 1u, 1222.0f, 1355.0f, &z) == EW_START_MAY && z == 0u && note(&o, 5u, 1222.0f, 1355.0f, &z) == EW_START_MAY && z == 1u, "the dead zone is not in the program, the one that dropped is: may");
    o = mk(EW_ST_STEP, 0, 100, 0, 0, 0);
    TEST_CHECK(note(&o, 1u, 1222.0f, 1355.0f, &z) == EW_START_DEAD && z == 0u && strcmp(lcd_note(&o, 1u, 1222.0f, 1355.0f), "No heater current: likely too cool") == 0, "one-zone kiln with a dead element");
    const uint8_t others[] = {EW_ST_NONE, EW_ST_MEASURING, EW_ST_NORMAL, EW_ST_STRONGER, EW_ST_WIRING, EW_ST_NO_RESULT, 77};
    for (size_t i = 0; i < sizeof(others); i++) {
        ew_out_t x = mk(others[i], 1, 40, 1, 3, 0);
        TEST_CHECK(note(&x, 7u, 1300.0f, 1355.0f, NULL) == EW_START_NONE, "no notice in the other states");
    }
    /* every line of every kind and zone set fits: the widest is "Zone 2 no current: likely too cool" (34 characters) */
    size_t longest = 0;
    for (uint8_t zs = 1; zs <= 7u; zs++) {
        for (uint8_t pct = 30; pct <= 100u; pct += 70u) {
            o = mk(EW_ST_STEP, 0, pct, 0, 0, 0);
            o.zones = zs;
            while (((zs >> o.zone) & 1u) == 0u) o.zone++;
            const size_t n = strlen(lcd_note(&o, 7u, 1300.0f, 1355.0f));
            if (n == 0u) longest = 99;
            if (n > longest) longest = n;
        }
    }
    TEST_CHECK(longest == 34u && longest < EW_START_LCD_MAX, "a line for every zone set, none longer than the one measured on the page");
    char line[EW_START_LCD_MAX], tiny[8];
    o = mk(EW_ST_WEAKER, 0, 30, 0, 0, 0);
    TEST_CHECK(element_watch_start_text_lcd(&o, 7u, 1300.0f, 1355.0f, tiny, sizeof(tiny)) == 0u && tiny[0] == '\0', "a buffer that is too small gives no line, terminated");
    TEST_CHECK(element_watch_start_text_lcd(&o, 7u, 1300.0f, 1355.0f, NULL, 10u) == 0u && element_watch_start_text_lcd(&o, 7u, 1300.0f, 1355.0f, line, 0u) == 0u, "no buffer: nothing");
    TEST_CHECK(element_watch_start_note(&o, 7u, 1300.0f, 1355.0f, NULL) == EW_START_MAY, "the zones are optional");
}

int main(void)
{
    test_start_note();
    test_json();
    test_lcd();
    test_events();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures ? 1 : 0;
}
