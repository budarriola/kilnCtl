#ifndef ELEMENT_WATCH_TEXT_H
#define ELEMENT_WATCH_TEXT_H
/* AGEWATCH part 2 (AGEFW-2): the readers of the published element result: the JSON the dashboard reads, the one LCD line and the event-log entry.
 * PURE: plain strings from an ew_out_t, no ESP, RTOS or flash call (host tested, including very small buffers). HARD RULE as element_watch.h: this
 * only reports; nothing in control reads it. The web card's sentences live in app.js (kcElementsText), where the user's zone names are known.
 *
 * JSON fragment (the value of "elements" in GET /api/dashboard_public; no key at all for EW_ST_NONE):
 *   {"state":"zone_weaker","zone":0,"percent":30,"counted":0,"needed":0,"stage":0,"last_use":"used"}
 * state is one of measuring, normal, weaker, stronger, zone_weaker, step, wiring, no_result.
 * last_use is none, used, fault, short, setup or other: whether the last finished firing was used for the measurement and if not why. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "element_watch.h"

#ifdef __cplusplus
extern "C" {
#endif

#define EW_TEXT_JSON_MAX 136u /* worst case fragment with every number at its widest, plus the NUL */
#define EW_TEXT_LCD_MAX 44u  /* longest LCD line plus the NUL (the row is one full-width line) */
#define EW_TEXT_NOTE_MAX 16u /* the event-log note field (EVENT_LOG_NOTE_LEN) */

/* Writes the fragment; returns its length, or 0 when there is nothing to say (state NONE or unknown) or the buffer is too small (never truncates). */
size_t element_watch_text_json(const ew_out_t *o, char *out, size_t cap);

/* One short LCD line for a potter ("Elements OK", "Elements weaker ~15%", "Zone 3 weak", "Measuring 2/6" ...). Returns its length, 0 = no line
 * (state NONE, unknown, or the buffer is too small). */
size_t element_watch_text_lcd(const ew_out_t *o, char *out, size_t cap);

/* States the owner colours as a warning: one zone weaker, a step in one zone, wiring changed. */
bool element_watch_text_is_warning(uint8_t state);

/* Event-log entry once when the state changes to a warning state or back from one. `mem` is the caller's memory (zero it once). avail = the owner has
 * published (element_watch_get returned true). The first look after boot only learns the state (the stored result is not a change). On true, *warn
 * says whether the new state is a warning (WARN entry) or not (INFO); note gets "step z2 -40%" style text, "elements ok" only when the new result really is that. The percent or a counter
 * moving alone never makes an entry. */
typedef struct {
    uint8_t known;  /* 0 = nothing seen yet */
    uint8_t state;  /* last (state, zone) key */
    uint8_t zone;
    uint8_t zones;  /* the zone mask too: a second zone joining a step is a new entry */
} ew_event_mem_t;
bool element_watch_text_event_due(ew_event_mem_t *mem, bool avail, const ew_out_t *o, bool *warn, uint8_t *zone, int32_t *arg, char *note, size_t note_cap);

#ifdef __cplusplus
}
#endif
#endif /* ELEMENT_WATCH_TEXT_H */
