/* cooling_text -- the sentences of the cooling banner on the kiln's LCD (LCD-COOL, owner 2026-12-26: "when the firing completes it should show a
 * banner over the graph saying the cooling rate and expected time to reach safe opening temperature").
 *
 * ONE builder, pure C (no LVGL, no clock, no locks), so a host test pins every state. The web page's coolBannerText() in main_page.html says the same
 * facts in the same order; the sensor sentences are shortened here to fit 3 lines of the panel. test_cooling_text.c holds the LCD wording and
 * test_cooling_ui.js the web's as separate literals: NOTHING ties the two, so a change of the facts on one side needs the same edit on the other by
 * hand (review 2026-12-26, finding 6). NEVER the words "safe to open": the banner states a
 * reading against the owner's setting and always ends with the check-yourself line.
 *
 * Output: "<main sentences>\n<check line>" (the label wraps the first part to at most 2 lines at montserrat_14 over the 464 px page width; the
 * host test measures that with the font's own advance widths). Empty string: no banner. */
#ifndef COOLING_TEXT_H
#define COOLING_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cooling_estimate.h"

#ifdef __cplusplus
extern "C" {
#endif

#define COOLING_TEXT_MAX 224 /* longest text with its NUL (the longest actual one is about 190) */

/* The clock time the kiln should be below the limit, in the kiln's local time. valid=false: the clock is not synced (no clock time is shown). */
typedef struct {
    bool valid;
    bool same_day; /* the same local calendar day as now */
    bool far_day;  /* more than 5 days ahead: the date is added to the weekday */
    int hour24;    /* 0..23 */
    int minute;    /* 0..59 */
    int wday;      /* 0 = Sunday .. 6 */
    int mday;      /* 1..31 */
    int mon;       /* 0..11 */
} cooling_text_clock_t;

/* "4 h 10 min", "25 min", "7 min 30 s", "40 s" (the web's kcDur); above 24 h the minutes go ("143 h", rounded to the hour: the LCD's line is short). Returns the length. */
size_t cooling_text_duration(uint32_t seconds, char *out, size_t cap);

/* "4:20 PM" or "Sun 12:40 AM" (the weekday when not the same day); more than 5 days ahead: the date alone, "Sun 3 Jan" (no clock time). "" when !clock->valid. */
size_t cooling_text_clock(const cooling_text_clock_t *clock, char *out, size_t cap);

/* Why the banner opens with a lead (the LCD's notices that the banner replaces while it shows; the full notice returns when the banner ends). */
typedef enum {
    COOLING_LEAD_NONE = 0,
    COOLING_LEAD_SHORT,  /* the firing ended short of its goal (an early end)  "Firing ended short. " */
    COOLING_LEAD_TARGET, /* the whole program ran, a zone missed its target     "Target not reached. " */
    COOLING_LEAD_CONE,   /* the cone's heat work was reached, the peak was not  "Cone reached. " */
    COOLING_LEAD_FAULT,  /* the executor is FAULTED                             "Stopped by guard N. " / "Stopped by a fault. " */
    COOLING_LEAD_WELD    /* a heater relay was found stuck on (WELD-REPORT)     "Heater relay stuck. " */
} cooling_text_lead_t;

/* The banner text for the cooling report fields (degrees C and seconds; the unit is the selected one). clock may be NULL (not synced).
 * Any lead other than NONE puts its words first and uses the compact form (no "Cooling:", shorter sensor sentences) so it still fits 3 lines;
 * the reason and the advice stay on the web page. guard: the executor's fault_guard (thermal_guard_trip_t) for COOLING_LEAD_FAULT; no number is ever printed.
 * Returns the length; 0 and out[0] == '\0' when there is nothing to show (state NONE with no sensor trouble). */
size_t cooling_text_banner(const cooling_info_t *info, bool fahrenheit, const cooling_text_clock_t *clock, cooling_text_lead_t lead, unsigned guard, char *out, size_t cap);

/* The lead words, "Firing ended short. " ... (guard: see above). "" for NONE. */
/* The words for a FAULTED run from thermal_guard_trip_t (the executor's fault_guard): "Fault: not heating. " ... ; "Stopped by a fault. " for NONE or an unknown value. */
const char *cooling_text_fault_words(unsigned guard);

size_t cooling_text_lead(cooling_text_lead_t lead, unsigned guard, char *out, size_t cap);

/* The clock facts for the time the kiln should be below the limit: now and then (local broken-down times) and the seconds between (pure, host-tested). */
struct tm;
void cooling_text_make_clock(const struct tm *now, const struct tm *fin, uint32_t eta_s, cooling_text_clock_t *out);

/* May the banner show at all? Never while a firing or an autotune runs or is paused (a new start hides it at once: the caller passes the LIVE
 * run state, not the service's report, which is up to 60 s old), never while a higher-priority notice (a trip strip, a standing divergence) shows. */
bool cooling_text_banner_allowed(bool run_active, bool higher_priority_notice);

#define COOLING_TEXT_CHECK_LINE "Always check yourself before opening the lid."

#ifdef __cplusplus
}
#endif

#endif /* COOLING_TEXT_H */
