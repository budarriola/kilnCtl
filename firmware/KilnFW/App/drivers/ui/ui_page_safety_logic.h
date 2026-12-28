// Pure decision logic for the LCD Safety / Alarm page (ui_page_safety.c) and
// for the home page's trip strip. No LVGL, no ESP-IDF: host-testable.
//
// THE RULE THIS FILE EXISTS TO ENFORCE ("reset one side of a pair", CLAUDE.md):
// whether a trip is shown, and whether Clear Trip is offered, is a pure
// function of the Pico's LIVE diagnostics (the same DIAG fields the web
// dashboard polls). There is deliberately NO latch, flag or timestamp in
// this module or in ui_page_safety.c that only the LCD's own button resets:
// a trip cleared from the web, MCP/HTTP, UART or the Pico itself changes the
// next DIAG frame, the next derive() call returns tripped_live == false, and
// the LCD indication disappears with no LCD action involved.
#ifndef UI_PAGE_SAFETY_LOGIC_H
#define UI_PAGE_SAFETY_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool tripped_live;  // fresh DIAG says TRIPPED right now -> alarm shown, Clear offered
    bool diag_unknown;  // never received, or stale: the trip state is UNKNOWN, not "clear"
} ui_safety_view_t;

// Same predicate the home trip strip has always used (diag_ever_received &&
// state == TRIPPED && age < SAFETY_LINK_STALE_MS), now shared so the strip and
// the Safety page cannot disagree. A STALE tripped state is a silent link, not
// a live trip: tripped_live is false and diag_unknown is true.
ui_safety_view_t ui_safety_view_derive(bool diag_ever_received, uint8_t diag_state, uint32_t diag_age_ms);

typedef enum {
    UI_SAFETY_CLEAR_SEND = 0,           // go ahead: hand the clear to the shared clear path
    UI_SAFETY_CLEAR_NOT_TRIPPED,        // nothing live to clear (cleared elsewhere, or stale link)
    UI_SAFETY_CLEAR_NEEDS_ADMIN,        // trip is live but the LCD session is not an admin
} ui_safety_clear_verdict_t;

// Decides what the Clear Trip button may do, from the page's latest derive()
// (at most one refresh old) and the LCD session's admin status. Never a
// bypass and never the live gate: SEND only means "call the same clear path
// the web uses", and that path (safety_link_send_clear_trip) re-reads the
// live DIAG under the link lock and refuses a trip that is no longer latched.
ui_safety_clear_verdict_t ui_safety_clear_verdict(const ui_safety_view_t *view, bool has_admin);

// "12 s ago" / "3 min 5 s ago" / "2 h 7 min ago" (owner rule: an hour or more is hours and minutes).
void ui_safety_format_age(uint32_t age_ms, char *buf, unsigned long buf_len);

// L9: a length of time in words: "45 s", "3 min 5 s", "2 h 7 min" (never "127 min"), above 24 h whole hours. This is cooling_text_duration(), the one LCD duration text.
void ui_format_span(uint64_t secs, char *buf, unsigned long buf_len);

#include <stddef.h>

// L1: why the main controller (ESP) stopped the kiln, in plain words, for a live S6a trip. The Pico only knows "the main controller asked for it";
// the reason is the run fault the executor holds. run_faulted: the executor is in FAULTED; guard: its fault_guard (thermal_guard_trip_t).
// "Fault: not heating." for a known guard, else "The main controller stopped the kiln." Never empty, never cut (cap >= 40 holds every text).
size_t ui_safety_s6a_why(bool run_faulted, unsigned guard, char *out, size_t cap);

// L1: the whole cause line of the Safety page for a live S6a trip: "Detected: The main controller stopped the kiln." and, only when a guard is named, its reason after it
// ("... Fault: not heating."). Without a guard the reason is the same sentence and is never printed twice.
size_t ui_safety_s6a_cause_line(bool run_faulted, unsigned guard, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif // UI_PAGE_SAFETY_LOGIC_H
