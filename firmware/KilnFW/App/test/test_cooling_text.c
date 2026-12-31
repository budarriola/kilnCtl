// Host tests for control/cooling_text.c -- the sentences of the LCD cooling banner (LCD-COOL, owner 2026-12-26).
// Pinned: every state in F and C, short and long times, clock not synced, next-day and far-day clock times, state 3 at the limit ("about"),
// the two sensor texts, never "safe to open", and the layout: every text wraps to at most 3 lines at montserrat_14 over the page width
// (measured with the font's own advance widths, see FONT14_ADV below). The web's wording of the same facts is pinned in test_cooling_ui.js.
#include "test_common.h"
#include "../drivers/control/cooling_text.h"
#include "../drivers/ui/ui_page_home_graph.h"
#include "../drivers/control/thermal_guard.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* lv_font_montserrat_14.c glyph_dsc adv_w (1/16 px) for the characters 32..126 (components/lvgl/src/font). */
static const uint8_t FONT14_ADV[95] = {60,60,88,157,139,189,154,47,75,76,90,130,51,86,51,79,149,83,129,128,150,129,138,134,144,138,51,51,130,130,130,128,
    232,164,170,162,185,150,142,173,182,69,115,161,133,214,182,188,162,188,163,139,131,177,159,252,151,145,147,75,79,75,131,112,134,134,
    153,128,153,137,79,155,153,62,64,138,62,237,153,142,153,153,92,112,93,152,125,201,124,125,117,79,67,79,130};

/* The page: 480 px landscape, 8 px page padding each side, the label's own 3 px padding each side, minus a 6 px safety margin. */
#define BANNER_TEXT_WIDTH_PX (480 - 2 * 8 - 2 * 3 - 6)

static int glyph_px16(char c)
{
    return (c >= 32 && c <= 126) ? FONT14_ADV[c - 32] : 160; /* anything else: a wide guess */
}

/* LVGL's own rule (components/lvgl/src/misc/lv_text.c, lv_text_get_next_word/lv_text_get_next_line, review 2026-12-26 finding 5), ported:
 *  - a glyph is (adv_w + 8) >> 4 px wide, ROUNDED PER GLYPH (lv_font_fmt_txt.c), not summed in 1/16 px;
 *  - a word ends at a break character (LV_TXT_BREAK_CHARS " ,.;:-_)]}", and '\n'); the break character is then an item of its own (one glyph wide), so a
 *    line can end before a comma or a full stop;
 *  - an item that does not fit the rest of the line ends the line (the first item of a line is always taken); spaces at the start of an
 *    automatically wrapped line are skipped; an explicit '\n' ends the line and keeps the next line's spaces.
 * NOT ported: the font's kerning pairs (a table of the whole font); the 6 px safety margin of BANNER_TEXT_WIDTH_PX covers them (the reviewer measured
 * the kerning of these texts at a few px a line). Returns the line count, the widest line in px. */
static int glyph_px(char c)
{
    return (glyph_px16(c) + 8) >> 4;
}

static bool is_break(char c)
{
    return c != '\0' && strchr(" ,.;:-_)]}", c) != NULL;
}

static int wrap_lines(const char *text, int width_px, int *widest_px)
{
    int lines = 1, cur = 0, widest = 0;
    const char *p = text;
    bool line_start = true; /* nothing placed on this line yet */
    bool auto_wrapped = false;
    while (*p) {
        if (*p == '\n') {
            if (cur > widest) widest = cur;
            lines++;
            cur = 0;
            line_start = true;
            auto_wrapped = false;
            p++;
            continue;
        }
        if (auto_wrapped && line_start && *p == ' ') { /* leading spaces of an automatically wrapped line are skipped */
            p++;
            continue;
        }
        const char *q = p;
        int w = 0;
        if (is_break(*p)) {
            w = glyph_px(*q++);
        } else {
            while (*q && *q != '\n' && !is_break(*q)) w += glyph_px(*q++);
        }
        if (!line_start && cur + w > width_px) {
            if (cur > widest) widest = cur;
            lines++;
            cur = 0;
            line_start = true;
            auto_wrapped = true;
            continue; /* the same item, now on the new line (a space is skipped above) */
        }
        cur += w;
        line_start = false;
        p = q;
    }
    if (cur > widest) widest = cur;
    if (widest_px) *widest_px = widest;
    return lines;
}

static cooling_info_t info(cooling_state_t st, uint8_t sensor, float rate, uint32_t eta, float hot, float safe)
{
    cooling_info_t i;
    memset(&i, 0, sizeof(i));
    i.state = st;
    i.sensor = sensor;
    i.rate_valid = rate >= 0.0f;
    i.rate_c_per_h = rate;
    i.eta_valid = eta != 0xFFFFFFFFu;
    i.eta_s = eta;
    i.hot_c = hot;
    i.safe_c = safe;
    return i;
}

static cooling_text_clock_t clk(bool same, bool far, int h, int m, int wday, int mday, int mon)
{
    cooling_text_clock_t c;
    c.valid = true;
    c.same_day = same;
    c.far_day = far;
    c.hour24 = h;
    c.minute = m;
    c.wday = wday;
    c.mday = mday;
    c.mon = mon;
    return c;
}

static void check_text(const char *got, const char *want, const char *msg)
{
    if (strcmp(got, want) != 0) printf("    got : [%s]\n    want: [%s]\n", got, want);
    TEST_CHECK(strcmp(got, want) == 0, msg);
}

#define NO_RATE (-1.0f)
#define NO_ETA 0xFFFFFFFFu
#define CHECK_LINE "\nAlways check yourself before opening the lid."

static const char *REFRESH_C[] = {"../drivers/ui/ui_page_home_refresh.c", "App/drivers/ui/ui_page_home_refresh.c", "firmware/KilnFW/App/drivers/ui/ui_page_home_refresh.c"};
static const char *COOL_C[] = {"../drivers/ui/ui_page_home_cool.c", "App/drivers/ui/ui_page_home_cool.c", "firmware/KilnFW/App/drivers/ui/ui_page_home_cool.c"};

void run_test_cooling_text(void)
{
    char b[COOLING_TEXT_MAX];

    TEST_SECTION("cooling_text: durations (hours and minutes above an hour, the web's kcDur)");
    {
        cooling_text_duration(40u, b, sizeof(b)); check_text(b, "40 s", "40 s");
        cooling_text_duration(450u, b, sizeof(b)); check_text(b, "7 min 30 s", "7 min 30 s");
        cooling_text_duration(600u, b, sizeof(b)); check_text(b, "10 min", "10 min");
        cooling_text_duration(3570u, b, sizeof(b)); check_text(b, "1 h", "59.5 min rounds to 1 h, never 60 min");
        cooling_text_duration(3600u, b, sizeof(b)); check_text(b, "1 h", "on the hour: no minutes");
        cooling_text_duration(4u * 3600u + 10u * 60u, b, sizeof(b)); check_text(b, "4 h 10 min", "4 h 10 min");
        cooling_text_duration(14u * 3600u + 5u * 60u, b, sizeof(b)); check_text(b, "14 h 5 min", "minutes are not zero-padded (the web)");
        cooling_text_duration(7u * 24u * 3600u, b, sizeof(b)); check_text(b, "168 h", "the longest estimate");
        cooling_text_duration(143u * 3600u + 50u * 60u, b, sizeof(b)); check_text(b, "144 h", "above 24 h the minutes go, rounded to the hour (review finding 5)");
        cooling_text_duration(86400u - 1u, b, sizeof(b)); check_text(b, "24 h", "just under 24 h rounds to 24 h");
        cooling_text_duration(24u * 3600u + 25u * 60u, b, sizeof(b)); check_text(b, "24 h", "24 h 25 min: minutes dropped");
        cooling_text_duration(23u * 3600u + 40u * 60u, b, sizeof(b)); check_text(b, "23 h 40 min", "under 24 h the minutes stay");
    }

    TEST_SECTION("cooling_text: clock times (12-hour, weekday when not today)");
    {
        cooling_text_clock_t c = clk(true, false, 16, 20, 6, 26, 11);
        cooling_text_clock(&c, b, sizeof(b)); check_text(b, "4:20 PM", "same day");
        c = clk(false, false, 0, 40, 0, 27, 11);
        cooling_text_clock(&c, b, sizeof(b)); check_text(b, "Sun 12:40 AM", "next day: weekday, midnight hour is 12");
        c = clk(false, false, 12, 5, 3, 30, 11);
        cooling_text_clock(&c, b, sizeof(b)); check_text(b, "Wed 12:05 PM", "noon is 12 PM");
        c = clk(false, true, 9, 0, 2, 5, 0);
        cooling_text_clock(&c, b, sizeof(b)); check_text(b, "Tue 5 Jan", "more than 5 days ahead: the date alone, no clock time (review finding 5)");
        c.valid = false;
        TEST_CHECK(cooling_text_clock(&c, b, sizeof(b)) == 0 && b[0] == '\0', "clock not synced: no clock text");
        TEST_CHECK(cooling_text_clock(NULL, b, sizeof(b)) == 0 && b[0] == '\0', "no clock: no clock text");
    }

    TEST_SECTION("cooling_text: state 2 (the same facts as the web banner)");
    {
        cooling_text_clock_t today = clk(true, false, 16, 20, 6, 26, 11);
        cooling_info_t i = info(COOLING_COOLING, 0, 58.0f, 22800u, 330.0f, 93.3f);
        cooling_text_banner(&i, true, &today, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "Cooling: 104 F per hour. Hottest zone now 626 F. Should be below 200 F in about 6 h 20 min, around 4:20 PM." CHECK_LINE, "state 2, F, same day");
        cooling_text_banner(&i, false, &today, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "Cooling: 58 C per hour. Hottest zone now 330 C. Should be below 93 C in about 6 h 20 min, around 4:20 PM." CHECK_LINE, "state 2, C");
        cooling_text_clock_t nextday = clk(false, false, 0, 40, 0, 27, 11);
        i.eta_s = 52800u;
        cooling_text_banner(&i, true, &nextday, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "Cooling: 104 F per hour. Hottest zone now 626 F. Should be below 200 F in about 14 h 40 min, around Sun 12:40 AM." CHECK_LINE, "state 2, next-day clock");
        cooling_text_banner(&i, true, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "Cooling: 104 F per hour. Hottest zone now 626 F. Should be below 200 F in about 14 h 40 min." CHECK_LINE, "clock not synced: no clock time");
        i.eta_s = 420u;
        cooling_text_banner(&i, true, &today, COOLING_LEAD_NONE, 0, b, sizeof(b));
        TEST_CHECK(strstr(b, "in about 7 min, around 4:20 PM.") != NULL, "short time in minutes");
        i.eta_valid = false;
        cooling_text_banner(&i, true, &today, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "Cooling. The time estimate appears in a few minutes." CHECK_LINE, "state 2 without a time falls back to the first-minutes sentence");
        i = info(COOLING_MEASURING, 0, NO_RATE, NO_ETA, 400.0f, 93.3f);
        cooling_text_banner(&i, true, &today, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "Cooling. The time estimate appears in a few minutes." CHECK_LINE, "state 1");
    }

    TEST_SECTION("cooling_text: state 3 and the limit (a reading against the setting, never \"safe to open\")");
    {
        cooling_info_t i = info(COOLING_SAFE, 0, NO_RATE, NO_ETA, 90.6f, 93.3f);
        cooling_text_banner(&i, true, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "The kiln reads 195 F, below your safe opening temperature of 200 F." CHECK_LINE, "state 3 below the limit, F");
        cooling_text_banner(&i, false, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "The kiln reads 91 C, below your safe opening temperature of 93 C." CHECK_LINE, "state 3, C");
        i.hot_c = 95.0f;
        cooling_text_banner(&i, true, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "The kiln reads 203 F, about your safe opening temperature of 200 F." CHECK_LINE, "state 3 held above the limit: about");
        i.hot_c = 93.3f;
        cooling_text_banner(&i, true, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "The kiln reads 200 F, about your safe opening temperature of 200 F." CHECK_LINE, "state 3 exactly at the limit: about");
        i.hot_c = 93.0f;
        cooling_text_banner(&i, false, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "The kiln reads 93 C, about your safe opening temperature of 93 C." CHECK_LINE, "just under the limit with equal shown figures (93 and 93): about, never '93 C, below 93 C'");
        i.hot_c = 92.4f;
        cooling_text_banner(&i, false, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "The kiln reads 92 C, below your safe opening temperature of 93 C." CHECK_LINE, "shown figures differ: below");
        i.hot_c = 93.2f;
        cooling_text_banner(&i, true, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b));
        check_text(b, "The kiln reads 200 F, about your safe opening temperature of 200 F." CHECK_LINE, "93.2 C shows 200 F, equal to the limit in F: about");
    }

    TEST_SECTION("cooling_text: sensor trouble (no time, never safe, the check line always)");
    {
        for (int st = 0; st <= 3; st++) {
            cooling_info_t i1 = info((cooling_state_t)st, 1, 50.0f, 3600u, 80.0f, 93.3f);
            cooling_info_t i2 = info((cooling_state_t)st, 2, 50.0f, 3600u, 80.0f, 93.3f);
            cooling_info_t i7 = info((cooling_state_t)st, 7, 50.0f, 3600u, 80.0f, 93.3f);
            cooling_text_banner(&i1, true, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b));
            TEST_CHECK(strstr(b, "not trustworthy") != NULL && strstr(b, "No time") != NULL && strstr(b, "lid opened early") != NULL && strstr(b, " in about ") == NULL &&
                           strstr(b, "around") == NULL && strstr(b, "below your") == NULL && strstr(b, CHECK_LINE + 1) != NULL && strstr(b, "176") == NULL,
                       "sensor 1: names the doubt, no time, no temperature, check line");
            cooling_text_banner(&i2, true, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b));
            TEST_CHECK(strstr(b, "A thermocouple is not reading") != NULL && strstr(b, "No time") != NULL && strstr(b, " in about ") == NULL && strstr(b, CHECK_LINE + 1) != NULL &&
                           ((st == 0) == (strstr(b, "Working sensors read") == NULL)) && (st == 0 || strstr(b, "Working sensors read 176 F.") != NULL),
                       "sensor 2: missing sensor, working sensors named (not in state 0), no time, check line");
            cooling_text_banner(&i7, false, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b));
            TEST_CHECK(strstr(b, "not reading") != NULL, "an unknown nonzero sensor value counts as a missing sensor, never as fine");
        }
        cooling_info_t i = info(COOLING_NONE, 0, NO_RATE, NO_ETA, 25.0f, 93.3f);
        TEST_CHECK(cooling_text_banner(&i, true, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b)) == 0 && b[0] == '\0', "state 0, sensor 0: no banner");
        TEST_CHECK(cooling_text_banner(NULL, true, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b)) == 0, "NULL info: no banner");
        TEST_CHECK(cooling_text_banner(&i, true, NULL, COOLING_LEAD_NONE, 0, b, 0) == 0, "no room: nothing, no crash");
        i.state = COOLING_COOLING;
        i.rate_valid = true; i.eta_valid = true; i.eta_s = 3600u; i.rate_c_per_h = 50.0f; i.hot_c = 300.0f;
        char small[20];
        cooling_text_banner(&i, true, NULL, COOLING_LEAD_NONE, 0, small, sizeof(small));
        TEST_CHECK(strlen(small) < sizeof(small), "a small buffer is cut, terminated");
    }

    TEST_SECTION("cooling_text: layout -- at most 3 lines at montserrat_14 on the 480 px page, in every state and both units");
    {
        int worst_lines = 0, worst_px = 0, count = 0;
        const cooling_text_clock_t cl[3] = {clk(true, false, 12, 59, 3, 26, 11), clk(false, false, 12, 59, 3, 27, 11), clk(false, true, 12, 59, 3, 31, 11)};
        const uint32_t etas[9] = {20u, 450u, 3599u, 4u * 3600u + 10u * 60u, 23u * 3600u + 59u * 60u, 5u * 86400u, 143u * 3600u + 50u * 60u, 5u * 86400u + 1u, 7u * 24u * 3600u};
        for (int fs = 0; fs <= (int)COOLING_LEAD_WELD; fs++) for (int g = 0; g < (fs == 4 ? 11 : 1); g++) for (int f = 0; f < 2; f++) {
            for (int st = 0; st <= 3; st++) {
                for (int sensor = 0; sensor <= 2; sensor++) {
                    for (int e = 0; e < 9; e++) {
                        for (int c = 0; c < 4; c++) {
                            /* the widest figures: a 1300 C peak (2372 F), a 3-digit rate, a 3-digit safe temperature, an unsynced clock too */
                            cooling_info_t i = info((cooling_state_t)st, (uint8_t)sensor, 888.0f, etas[e], 1298.0f, 177.7f);
                            if (st == COOLING_SAFE) i.hot_c = 179.0f;
                            const size_t n = cooling_text_banner(&i, f != 0, c < 3 ? &cl[c] : NULL, (cooling_text_lead_t)fs, (unsigned)g, b, sizeof(b));
                            if (n == 0) continue;
                            int px = 0;
                            const int lines = wrap_lines(b, BANNER_TEXT_WIDTH_PX, &px);
                            count++;
                            if (lines > worst_lines) worst_lines = lines;
                            if (px > worst_px) worst_px = px;
                            if (lines > 3) printf("    %d lines: [%s]\n", lines, b);
                            TEST_CHECK(lines <= 3 && n < COOLING_TEXT_MAX - 1u, "banner text fits 3 lines and the buffer");
                        }
                    }
                }
            }
        }
        printf("    %d texts measured, worst case %d lines, widest line %d px of %d\n", count, worst_lines, worst_px, BANNER_TEXT_WIDTH_PX);
        TEST_CHECK(count > 100 && worst_lines >= 2 && worst_lines <= 3, "the layout sweep covered the states");
    }

    TEST_SECTION("cooling_text: a firing that ended short (the banner carries the finish-short notice's lead)");
    {
        cooling_text_clock_t today = clk(true, false, 16, 20, 6, 26, 11);
        cooling_info_t i = info(COOLING_COOLING, 0, 58.0f, 22800u, 330.0f, 93.3f);
        cooling_text_banner(&i, true, &today, COOLING_LEAD_SHORT, 0, b, sizeof(b));
        check_text(b, "Firing ended short. 104 F per hour. Hottest zone now 626 F. Below 200 F in about 6 h 20 min, around 4:20 PM." CHECK_LINE, "short, state 2");
        i = info(COOLING_SAFE, 0, NO_RATE, NO_ETA, 90.6f, 93.3f);
        cooling_text_banner(&i, true, NULL, COOLING_LEAD_SHORT, 0, b, sizeof(b));
        check_text(b, "Firing ended short. The kiln reads 195 F, below your safe opening temperature of 200 F." CHECK_LINE, "short, state 3");
        i = info(COOLING_MEASURING, 1, NO_RATE, NO_ETA, 90.6f, 93.3f);
        cooling_text_banner(&i, true, NULL, COOLING_LEAD_SHORT, 0, b, sizeof(b));
        TEST_CHECK(strncmp(b, "Firing ended short. A thermocouple reading is not trustworthy", 59) == 0 && strstr(b, "No time shown.") != NULL && strstr(b, CHECK_LINE + 1) != NULL, "short, sensor 1 keeps no time and the check line");
        i = info(COOLING_COOLING, 2, 5.0f, 600u, 90.6f, 93.3f);
        cooling_text_banner(&i, true, NULL, COOLING_LEAD_SHORT, 0, b, sizeof(b));
        TEST_CHECK(strstr(b, "Working sensors read 195 F.") != NULL && strstr(b, " in about ") == NULL && strstr(b, CHECK_LINE + 1) != NULL, "short, sensor 2");
        i = info(COOLING_NONE, 0, NO_RATE, NO_ETA, 25.0f, 93.3f);
        TEST_CHECK(cooling_text_banner(&i, true, NULL, COOLING_LEAD_SHORT, 0, b, sizeof(b)) == 0 && cooling_text_banner(&i, true, NULL, COOLING_LEAD_FAULT, 4, b, sizeof(b)) == 0, "a lead with nothing to say: no banner (the full notice shows)");
        cooling_text_banner(&(cooling_info_t){.state = COOLING_SAFE, .hot_c = 90.6f, .safe_c = 93.3f}, true, NULL, COOLING_LEAD_TARGET, 0, b, sizeof(b));
        check_text(b, "Target not reached. The kiln reads 195 F, below your safe opening temperature of 200 F." CHECK_LINE, "the whole program ran, a zone missed its target");
        cooling_text_banner(&(cooling_info_t){.state = COOLING_SAFE, .hot_c = 90.6f, .safe_c = 93.3f}, true, NULL, COOLING_LEAD_CONE, 0, b, sizeof(b));
        check_text(b, "Cone reached. The kiln reads 195 F, below your safe opening temperature of 200 F." CHECK_LINE, "the cone's heat work was reached (good news, not a failure)");
        cooling_text_banner(&(cooling_info_t){.state = COOLING_SAFE, .hot_c = 90.6f, .safe_c = 93.3f}, true, NULL, COOLING_LEAD_FAULT, THERMAL_GUARD_TRIP_DRIFT, b, sizeof(b));
        check_text(b, "Fault: off its plan. The kiln reads 195 F, below your safe opening temperature of 200 F." CHECK_LINE, "a FAULTED executor: the words of the guard lead");
        cooling_text_banner(&(cooling_info_t){.state = COOLING_SAFE, .hot_c = 90.6f, .safe_c = 93.3f}, true, NULL, COOLING_LEAD_FAULT, 0, b, sizeof(b));
        check_text(b, "Stopped by a fault. The kiln reads 195 F, below your safe opening temperature of 200 F." CHECK_LINE, "a FAULTED executor, no guard");
        i = info(COOLING_COOLING, 0, 58.0f, 22800u, 330.0f, 93.3f);
        cooling_text_banner(&i, true, &today, COOLING_LEAD_FAULT, THERMAL_GUARD_TRIP_HEATING_FAILED, b, sizeof(b));
        check_text(b, "Fault: not heating. 104 F per hour. Hottest zone now 626 F. Below 200 F in about 6 h 20 min, around 4:20 PM." CHECK_LINE, "FAULTED, state 2: compact form, never a plain 'Cooling:'");
        i = info(COOLING_COOLING, 2, 5.0f, 600u, 90.6f, 93.3f);
        cooling_text_banner(&i, true, NULL, COOLING_LEAD_FAULT, THERMAL_GUARD_TRIP_MAX_TEMP, b, sizeof(b));
        TEST_CHECK(strncmp(b, "Fault: too hot. A thermocouple is not reading", 45) == 0, "FAULTED, sensor 2: the lead, then the sensor text");
        i = info(COOLING_COOLING, 0, 58.0f, 22800u, 330.0f, 93.3f);
        cooling_text_banner(&i, true, &today, COOLING_LEAD_WELD, 0, b, sizeof(b));
        check_text(b, "Heater relay stuck. 104 F per hour. Hottest zone now 626 F. Below 200 F in about 6 h 20 min, around 4:20 PM." CHECK_LINE, "WELD-REPORT: a stuck heater relay is said by the banner that replaces its notice");
        /* the table: every enum value has its own words, in the plain order; no digit is ever printed */
        {
            static const struct { int g; const char *w; } want[] = {
                {THERMAL_GUARD_TRIP_NONE, "Stopped by a fault. "}, {THERMAL_GUARD_TRIP_HEATING_FAILED, "Fault: not heating. "},
                {THERMAL_GUARD_TRIP_WRONG_DIRECTION, "Fault: lost heat. "}, {THERMAL_GUARD_TRIP_RUNAWAY, "Fault: runaway. "},
                {THERMAL_GUARD_TRIP_DRIFT, "Fault: off its plan. "}, {THERMAL_GUARD_TRIP_MAX_TEMP, "Fault: too hot. "},
                {THERMAL_GUARD_TRIP_MIN_TEMP, "Fault: too cold. "}, {THERMAL_GUARD_TRIP_SENSOR_INVALID, "Fault: bad sensor. "},
                {THERMAL_GUARD_TRIP_FROZEN, "Fault: sensor stuck. "}, {THERMAL_GUARD_TRIP_CROSS_ZONE, "Fault: zones disagree. "},
                {THERMAL_GUARD_TRIP_RELAY_STALLED, "Fault: not heating. "},
            };
            for (size_t k = 0; k < sizeof(want) / sizeof(want[0]); k++) {
                check_text(cooling_text_fault_words((unsigned)want[k].g), want[k].w, "fault words per guard name");
                char t[48];
                snprintf(t, sizeof(t), "%s", want[k].w);
                TEST_CHECK(strpbrk(t, "0123456789") == NULL, "no digit in a fault lead");
            }
            check_text(cooling_text_fault_words(11u), "Stopped by a fault. ", "an unknown guard value: the generic words");
            check_text(cooling_text_fault_words(255u), "Stopped by a fault. ", "a large guard value: the generic words");
            TEST_CHECK(sizeof(want) / sizeof(want[0]) == (size_t)THERMAL_GUARD_TRIP_RELAY_STALLED + 1u, "the test lists every enum value");
            /* the enum must not grow unseen: count its names in thermal_guard.h */
            static const char *TG_H[] = {"../drivers/control/thermal_guard.h", "App/drivers/control/thermal_guard.h", "firmware/KilnFW/App/drivers/control/thermal_guard.h"};
            char *tg = test_read_source_anchored(__FILE__, TG_H[0], TG_H, 3);
            TEST_CHECK(tg != NULL, "thermal_guard.h found");
            if (tg) {
                const char *s = strstr(tg, "THERMAL_GUARD_TRIP_NONE");
                const char *e = s ? strstr(s, "} thermal_guard_trip_t;") : NULL;
                int names = 0;
                for (const char *p = s; s && e && p < e; p++) if (strncmp(p, "THERMAL_GUARD_TRIP_", 19) == 0 && (p == s || p[-1] == ' ' || p[-1] == '\n' || p[-1] == '\t')) names++;
                TEST_CHECK(names == (int)THERMAL_GUARD_TRIP_RELAY_STALLED + 1, "thermal_guard_trip_t has exactly the entries the fault words table covers");
                free(tg);
            }
        }
        TEST_CHECK(cooling_text_lead(COOLING_LEAD_NONE, 0, b, sizeof(b)) == 0 && b[0] == '\0', "no lead: empty");
        char fb[96];
        ui_page_home_fault_text(THERMAL_GUARD_TRIP_DRIFT, fb, sizeof(fb)); check_text(fb, "Fault: off its plan. See web page.", "progress block, FAULTED, drift");
        ui_page_home_fault_text(0u, fb, sizeof(fb)); check_text(fb, "Stopped by a fault. See web page.", "progress block, FAULTED, no guard");
    }

    TEST_SECTION("cooling_text: the day logic (same day, next day, later, year change, 12 AM and PM)");
    {
        struct tm now, fin;
        cooling_text_clock_t c;
        memset(&now, 0, sizeof(now));
        now.tm_year = 126; now.tm_mon = 11; now.tm_mday = 26; now.tm_yday = 359; now.tm_wday = 6; now.tm_hour = 10;
        fin = now; fin.tm_hour = 16; fin.tm_min = 20;
        cooling_text_make_clock(&now, &fin, 22800u, &c);
        TEST_CHECK(c.valid && c.same_day && !c.far_day, "the same calendar day");
        cooling_text_clock(&c, b, sizeof(b)); check_text(b, "4:20 PM", "same day: no weekday");
        fin.tm_mday = 27; fin.tm_yday = 360; fin.tm_wday = 0; fin.tm_hour = 0; fin.tm_min = 40;
        cooling_text_make_clock(&now, &fin, 52800u, &c);
        TEST_CHECK(c.valid && !c.same_day && !c.far_day, "the next day");
        cooling_text_clock(&c, b, sizeof(b)); check_text(b, "Sun 12:40 AM", "next day: weekday, 12 AM");
        fin.tm_mday = 28; fin.tm_yday = 361; fin.tm_wday = 1; fin.tm_hour = 12; fin.tm_min = 0;
        cooling_text_make_clock(&now, &fin, 3u * 86400u, &c);
        TEST_CHECK(c.valid && !c.same_day && !c.far_day, "two days later (within 5 days)");
        cooling_text_clock(&c, b, sizeof(b)); check_text(b, "Mon 12:00 PM", "later day: weekday, 12 PM");
        fin.tm_year = 127; fin.tm_mon = 0; fin.tm_mday = 5; fin.tm_yday = 4; fin.tm_wday = 2; fin.tm_hour = 9; fin.tm_min = 0;
        cooling_text_make_clock(&now, &fin, 6u * 86400u, &c);
        TEST_CHECK(c.valid && !c.same_day && c.far_day && c.mon == 0 && c.mday == 5, "year change, more than 5 days: far day");
        cooling_text_clock(&c, b, sizeof(b)); check_text(b, "Tue 5 Jan", "far day: the date alone");
        fin = now; fin.tm_year = 127; /* the same day number a year on: the year decides, not yday alone */
        cooling_text_make_clock(&now, &fin, 20u, &c);
        TEST_CHECK(!c.same_day, "the same yday in another year is not the same day");
        cooling_text_make_clock(&now, &now, 5u * 86400u, &c);
        TEST_CHECK(!c.far_day, "exactly 5 days is not far");
        cooling_text_make_clock(&now, NULL, 20u, &c);
        TEST_CHECK(!c.valid, "no local time: no clock");
    }

    TEST_SECTION("cooling_text: when the banner may show (a new start hides it at once, a trip notice has priority)");
    {
        TEST_CHECK(cooling_text_banner_allowed(false, false), "idle or done, no notice: allowed");
        TEST_CHECK(!cooling_text_banner_allowed(true, false), "a firing or autotune runs or is paused: hidden");
        TEST_CHECK(!cooling_text_banner_allowed(false, true), "a trip strip or standing divergence shows: hidden (they have priority)");
        TEST_CHECK(!cooling_text_banner_allowed(true, true), "both: hidden");
    }

    TEST_SECTION("cooling_text: the Home wiring (source scan): priority, finish-short lead, notices return");
    {
        char *h = test_read_source_anchored(__FILE__, REFRESH_C[0], REFRESH_C, 3);
        char *c = test_read_source_anchored(__FILE__, COOL_C[0], COOL_C, 3);
        TEST_CHECK(h != NULL && c != NULL, "ui_page_home_refresh.c and ui_page_home_cool.c found");
        if (h && c) {
            const char *call = strstr(h, "ui_home_cool_refresh(st,");
            TEST_CHECK(call != NULL && strstr(call, "s_lag_pick == UI_HOME_NOTICE_DIVERGED") != NULL && strstr(call, "s_lag_pick == UI_HOME_NOTICE_FINISH_SHORT ? s_cool_lead") != NULL,
                       "a trip strip or a standing divergence hides the banner; the finish-short notice due becomes the banner's lead");
            TEST_CHECK(call != NULL && strstr(call, "st->state == PROFILE_EXEC_FAULTED ? COOLING_LEAD_FAULT") != NULL, "a FAULTED executor gives the banner the fault lead (review finding 1)");
            const char *weld_lead = call ? strstr(call, "(st->weld_mask & 0x07u) != 0u ? COOLING_LEAD_WELD :") : NULL;
            TEST_CHECK(weld_lead != NULL && weld_lead < strstr(call, "st->state == PROFILE_EXEC_FAULTED ? COOLING_LEAD_FAULT"), "WELD-REPORT: a stuck heater relay is the banner's lead, before the fault lead (a refused start is FAULTED too)");
            TEST_CHECK(strstr(h, "s_cool_lead = early_end ? COOLING_LEAD_SHORT : COOLING_LEAD_TARGET;") != NULL && strstr(h, "s_cool_lead = COOLING_LEAD_CONE;") != NULL,
                       "the finish-short reason picks the lead: short, target not reached, cone reached");
            TEST_CHECK(strstr(h, "if (st->state == PROFILE_EXEC_FAULTED) {") != NULL && strstr(h, "ui_page_home_fault_text(st->fault_guard, out, cap)") != NULL,
                       "a FAULTED run's progress block says what happened, not 'X elapsed, Y left'");
            TEST_CHECK(strstr(c, "UI_HOME_COOL_PERIOD_TICKS") == NULL && strstr(c, "s_ticks") == NULL && strstr(c, "ui_label_set_text_if_changed(s_ui_home_cool_banner, s_text)") != NULL,
                       "no tick limit: rebuilt on every tick this runs, the label written only when its text changes (review finding 4)");
            TEST_CHECK(strstr(h, "tclost_notice_text(false, wr.mask, fs_buf") != NULL && strstr(h, "tclost_notice_text(true, boot_mask, fs_buf") != NULL && strstr(h, "wr.reason == (uint8_t)WZR_TCLOST_END") != NULL && strstr(h, "boot_reason == (uint8_t)WZR_TCLOST_END") != NULL,
                       "TCTWO-ALONE: the live and the after-reboot finished-short lines of reason 10 name the lost thermocouples (zone names, no scrolling)");
            const char *gate = strstr(h, "if (s_ui_home_cool_visible) {");
            TEST_CHECK(gate != NULL && call != NULL && call < gate && strstr(gate, "lv_obj_add_flag(s_ui_home_lag_notice, LV_OBJ_FLAG_HIDDEN)") != NULL,
                       "the lag/finish-short/TC-noise notice is hidden only while the banner shows (it returns when the banner ends)");
            TEST_CHECK(strstr(c, "cooling_text_banner_allowed(run, trip_or_divergence_visible)") != NULL && strstr(c, "autotune_engine_is_active_unlocked()") != NULL &&
                           strstr(c, "PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED") != NULL,
                       "the live run state (firing, pause, autotune) gates the banner every tick");
        }
        free(h);
        free(c);
    }

    TEST_SECTION("cooling_text: no text ever says safe to open");
    {
        for (int f = 0; f < 2; f++)
            for (int st = 0; st <= 3; st++)
                for (int sensor = 0; sensor <= 2; sensor++) {
                    cooling_info_t i = info((cooling_state_t)st, (uint8_t)sensor, 50.0f, 3600u, 80.0f, 93.3f);
                    cooling_text_banner(&i, f != 0, NULL, COOLING_LEAD_NONE, 0, b, sizeof(b));
                    char low[COOLING_TEXT_MAX];
                    size_t k;
                    for (k = 0; b[k]; k++) low[k] = (char)tolower((unsigned char)b[k]);
                    low[k] = '\0';
                    TEST_CHECK(strstr(low, "safe to open") == NULL && strstr(low, "is safe") == NULL, "no 'safe to open' in any state");
                    if (b[0]) TEST_CHECK(strstr(b, "Always check yourself before opening the lid.") != NULL, "the check line is always there");
                }
    }
}
