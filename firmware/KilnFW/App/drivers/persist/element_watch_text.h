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

/* AGEFW-3: the notice before a start. DISPLAY ONLY (HARD RULE as element_watch.h): it never refuses a start, asks nothing, and nothing in control reads it.
 * heat_zones = the zones of the program that really heat (zones_heat_zones.h), top_c = the program's highest target, limit_c = the highest stated maximum of those
 * zones (0 = unknown). EW_START_MAY ("may not reach its top, or may take longer"): the elements of every zone (state weaker), of one zone (zone_weaker) or of the zones
 * that dropped (step) are weaker by EW_START_MIN_PERCENT or more, at least one of them heats in this program, and top_c is above EW_START_TOP_PCT percent of limit_c.
 * EW_START_DEAD ("will probably not reach"): the worst zone of a step drew no current at all and heats in this program; no element, no heat, so the program's top does
 * not matter (any program with a target). The numbers are the ones of the study (docs/sim/AGEWATCH_STUDY.md, "AGEFW-3"), mirrored in app.js (kcElementsStartNote).
 * *zones = the weak (or dead) zones that heat in this program, 0 when no zone needs a name because they are all of them; may be NULL. */
#define EW_START_MIN_PERCENT 15u
#define EW_START_TOP_PCT 75u
typedef enum { EW_START_NONE = 0, EW_START_MAY, EW_START_DEAD } ew_start_t;
ew_start_t element_watch_start_note(const ew_out_t *o, uint8_t heat_zones, float top_c, float limit_c, uint8_t *zones);
/* The LCD line for it ("Elements weak: may fall short", "Zone 2 weak: may fall short", "Zone 2 no current: likely too cool"); 0 = no line (no notice, or the
 * buffer is too small). */
#define EW_START_LCD_MAX 40u
size_t element_watch_start_text_lcd(const ew_out_t *o, uint8_t heat_zones, float top_c, float limit_c, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif /* ELEMENT_WATCH_TEXT_H */
