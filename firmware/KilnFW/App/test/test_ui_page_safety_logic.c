// Host tests for ui_page_safety_logic.c -- the decision logic behind the LCD
// Safety / Alarm page's trip indication and Clear Trip button.
//
// Two properties matter and each has a test that fails when it is broken:
//   1. AUTH GATE: Clear is only ever SEND for an admin session, and a fresh
//      "is a trip live" check is part of the verdict (no clearing a non-trip).
//   2. CLEAR-ELSEWHERE: the indication is a pure function of live DIAG. A trip
//      cleared by the web / MCP / UART (a later DIAG frame says ARMED) makes
//      the alarm go away with no LCD action, and a stale link never paints a
//      "trip" nor a "clear".
#include "test_common.h"
#include "../drivers/ui/ui_page_safety_logic.h"
#include "../drivers/safety/safety_link.h" // SAFETY_LINK_DIAG_STATE_*, SAFETY_LINK_STALE_MS

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "font14_text_px.h"
#include "../drivers/safety/safety_trip_words.h"

void run_test_ui_page_safety_logic(void)
{
    TEST_SECTION("ui_safety_view_derive: live trip needs fresh DIAG that says TRIPPED");
    {
        ui_safety_view_t v = ui_safety_view_derive(true, SAFETY_LINK_DIAG_STATE_TRIPPED, 100);
        TEST_CHECK(v.tripped_live && !v.diag_unknown, "fresh TRIPPED is a live trip");

        v = ui_safety_view_derive(true, SAFETY_LINK_DIAG_STATE_ARMED, 100);
        TEST_CHECK(!v.tripped_live && !v.diag_unknown, "fresh ARMED is not a trip and is known");

        v = ui_safety_view_derive(true, SAFETY_LINK_DIAG_STATE_TRIPPED, SAFETY_LINK_STALE_MS);
        TEST_CHECK(v.tripped_live && !v.diag_unknown, "EL-02: stale cached TRIPPED still shows as tripped");

        v = ui_safety_view_derive(true, SAFETY_LINK_DIAG_STATE_TRIPPED, 600000u);
        TEST_CHECK(v.tripped_live, "EL-02: a very old cached TRIPPED still shows as tripped");

        v = ui_safety_view_derive(true, SAFETY_LINK_DIAG_STATE_ARMED, SAFETY_LINK_STALE_MS);
        TEST_CHECK(!v.tripped_live && v.diag_unknown, "stale ARMED is a silent link, unknown");

        v = ui_safety_view_derive(true, SAFETY_LINK_DIAG_STATE_TRIPPED, SAFETY_LINK_STALE_MS - 1);
        TEST_CHECK(v.tripped_live, "one ms inside the staleness bound is still live");

        v = ui_safety_view_derive(false, SAFETY_LINK_DIAG_STATE_TRIPPED, 0);
        TEST_CHECK(!v.tripped_live && v.diag_unknown, "never-received DIAG is unknown even if state byte reads TRIPPED");
    }

    TEST_SECTION("ui_safety_clear_verdict: auth gate");
    {
        ui_safety_view_t live = { .tripped_live = true, .diag_unknown = false };
        TEST_CHECK(ui_safety_clear_verdict(&live, false) == UI_SAFETY_CLEAR_NEEDS_ADMIN,
                   "live trip + non-admin session is refused, never sent");
        TEST_CHECK(ui_safety_clear_verdict(&live, true) == UI_SAFETY_CLEAR_SEND,
                   "live trip + admin session may send");
        TEST_CHECK(ui_safety_clear_verdict(NULL, true) == UI_SAFETY_CLEAR_NOT_TRIPPED,
                   "NULL view fails closed");

        ui_safety_view_t none = { .tripped_live = false, .diag_unknown = false };
        TEST_CHECK(ui_safety_clear_verdict(&none, true) == UI_SAFETY_CLEAR_NOT_TRIPPED,
                   "admin cannot clear a trip that is not live");
        TEST_CHECK(ui_safety_clear_verdict(&none, false) == UI_SAFETY_CLEAR_NOT_TRIPPED,
                   "non-admin, no trip -> not tripped (no login prompt reason)");

        ui_safety_view_t unk = { .tripped_live = false, .diag_unknown = true };
        TEST_CHECK(ui_safety_clear_verdict(&unk, true) == UI_SAFETY_CLEAR_NOT_TRIPPED,
                   "unknown (stale) link is never cleared blind");
    }

    TEST_SECTION("clear elsewhere: the LCD indication follows live state, no page latch");
    {
        // Poll sequence as the page's refresh timer sees it. The trip is
        // cleared by something other than the LCD between samples 2 and 3.
        // Nothing here ever tells the module "the LCD cleared it".
        struct { bool ever; uint8_t state; uint32_t age; bool expect_alarm; const char *what; } seq[] = {
            { true, SAFETY_LINK_DIAG_STATE_ARMED,   50, false, "armed: no alarm" },
            { true, SAFETY_LINK_DIAG_STATE_TRIPPED, 50, true,  "trip latches: alarm" },
            { true, SAFETY_LINK_DIAG_STATE_TRIPPED, 60, true,  "still tripped: alarm persists" },
            { true, SAFETY_LINK_DIAG_STATE_ARMED,   40, false, "cleared via web/MCP/UART: alarm gone" },
            { true, SAFETY_LINK_DIAG_STATE_TRIPPED, 40, true,  "tripped again: alarm returns" },
            { true, SAFETY_LINK_DIAG_STATE_WARN,    40, false, "state left TRIPPED: alarm gone" },
        };
        for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
            ui_safety_view_t v = ui_safety_view_derive(seq[i].ever, seq[i].state, seq[i].age);
            TEST_CHECK(v.tripped_live == seq[i].expect_alarm, seq[i].what);
        }

        // A Clear tap armed while tripped, with the trip cleared elsewhere
        // before the PIN was entered: once a refresh has re-derived the view,
        // the verdict refuses (and if no refresh ran yet, the send path's own
        // live check in safety_link_send_clear_trip() refuses instead).
        ui_safety_view_t at_tap = ui_safety_view_derive(true, SAFETY_LINK_DIAG_STATE_TRIPPED, 10);
        TEST_CHECK(ui_safety_clear_verdict(&at_tap, true) == UI_SAFETY_CLEAR_SEND, "tap time: send allowed");
        ui_safety_view_t at_action = ui_safety_view_derive(true, SAFETY_LINK_DIAG_STATE_ARMED, 10);
        TEST_CHECK(ui_safety_clear_verdict(&at_action, true) == UI_SAFETY_CLEAR_NOT_TRIPPED,
                   "cleared while the PIN prompt was open: re-derived verdict refuses");
    }

    TEST_SECTION("ui_safety_format_age");
    {
        char b[24];
        ui_safety_format_age(12000, b, sizeof(b));
        TEST_CHECK(strcmp(b, "12 s ago") == 0, "seconds");
        ui_safety_format_age(185000, b, sizeof(b));
        TEST_CHECK(strcmp(b, "3 min 5 s ago") == 0, "minutes");
        ui_safety_format_age(7620000, b, sizeof(b));
        TEST_CHECK(strcmp(b, "2 h 7 min ago") == 0, "LCDFIX 7: hours, minutes not zero padded (the one LCD duration text)");
        ui_safety_format_age(3600000, b, sizeof(b));
        TEST_CHECK(strcmp(b, "1 h ago") == 0, "L9: exactly an hour is 1 h, never 60 min");
    }

    TEST_SECTION("ui_format_span (L9): 60 minutes or more is hours and minutes, never minutes only");
    {
        char b[32];
        ui_format_span(59, b, sizeof(b));
        TEST_CHECK(strcmp(b, "59 s") == 0, "59 s");
        ui_format_span(3599, b, sizeof(b));
        TEST_CHECK(strcmp(b, "1 h") == 0, "just under an hour rounds to 1 h, never 60 min");
        ui_format_span(27120, b, sizeof(b));
        TEST_CHECK(strcmp(b, "7 h 32 min") == 0, "7 h 32 min");
        ui_format_span(86400u + 7u * 3600u + 32u * 60u, b, sizeof(b));
        TEST_CHECK(strcmp(b, "32 h") == 0, "LCDFIX 7: above 24 h whole hours (the common text)");
        int bad = 0;
        for (uint32_t s = 0; s < 400000u; s += 37u) {
            ui_format_span(s, b, sizeof(b));
            const char *m = strstr(b, " min");
            if (s >= 3570u && strstr(b, " h") == NULL) bad++;                    /* an hour or more always names hours */
            if (m != NULL) {                                                      /* the minute figure is never 60 or more */
                const char *p = m;
                while (p > b && p[-1] >= '0' && p[-1] <= '9') p--;
                if (atoi(p) >= 60) bad++;
            }
        }
        TEST_CHECK(bad == 0, "no length of time from 0 to 400000 s shows 60 or more minutes as minutes");
    }

    TEST_SECTION("ui_safety_s6a_cause_line (L1): the page line names the reason only when a guard is known, never the same sentence twice");
    {
        char l[160];
        (void)ui_safety_s6a_cause_line(true, 0u, l, sizeof(l));
        TEST_CHECK(strcmp(l, "Detected: The main controller stopped the kiln.") == 0, "a run fault with no guard: the sentence once");
        (void)ui_safety_s6a_cause_line(false, 0u, l, sizeof(l));
        TEST_CHECK(strcmp(l, "Detected: The main controller stopped the kiln.") == 0, "no run fault: the sentence once");
        (void)ui_safety_s6a_cause_line(true, 1u, l, sizeof(l));
        TEST_CHECK(strcmp(l, "Detected: The main controller stopped the kiln. Fault: not heating.") == 0, "a named guard: the reason follows once");
    }
    TEST_SECTION("ui_safety_s6a_why (L1): a live S6a trip says why, in plain words");
    {
        char w[64];
        (void)ui_safety_s6a_why(true, 1u /* heating failed */, w, sizeof(w));
        TEST_CHECK(strcmp(w, "Fault: not heating.") == 0, "a faulted run names its guard");
        (void)ui_safety_s6a_why(true, 8u /* frozen sensor */, w, sizeof(w));
        TEST_CHECK(strcmp(w, "Fault: sensor stuck.") == 0, "a stuck sensor");
        (void)ui_safety_s6a_why(false, 0u, w, sizeof(w));
        TEST_CHECK(strcmp(w, "The main controller stopped the kiln.") == 0, "no run fault: still plain words, never empty");
        (void)ui_safety_s6a_why(true, 0u, w, sizeof(w));
        TEST_CHECK(strcmp(w, "The main controller stopped the kiln.") == 0, "a fault with no guard named");
        (void)ui_safety_s6a_why(true, 250u, w, sizeof(w));
        TEST_CHECK(w[0] != '\0' && strstr(w, "Stopped by a fault") != NULL, "an unknown guard value still reads as a fault");
        char small[12];
        TEST_CHECK(ui_safety_s6a_why(true, 1u, small, sizeof(small)) == strlen(small), "a small buffer is cut and terminated, length honest");
        /* Home strip: "SAFETY TRIP -- " + why must fit one 458 px line for every guard. */
        int worst = 0;
        for (unsigned g = 0; g <= 12u; g++) {
            (void)ui_safety_s6a_why(true, g, w, sizeof(w));
            char strip[96];
            snprintf(strip, sizeof(strip), "SAFETY TRIP -- %s", w);
            if (font14_text_px(strip) > worst) worst = font14_text_px(strip);
        }
        TEST_CHECK(worst > 0 && worst <= 458 - 6, "the Home strip line fits one line for every guard");
        TEST_CHECK(strstr(safety_trip_words_cause(6), "below") == NULL && strstr(safety_trip_words_remedy(6), "below") == NULL,
                   "L1: the S6a words do not point at a row that is not there");
    }
}
