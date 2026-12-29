#include "element_watch_text.h"

#include <stdio.h>
#include <string.h>

static const char *state_word(uint8_t s)
{
    switch (s) {
    case EW_ST_MEASURING: return "measuring";
    case EW_ST_NORMAL: return "normal";
    case EW_ST_WEAKER: return "weaker";
    case EW_ST_STRONGER: return "stronger";
    case EW_ST_ZONE_WEAKER: return "zone_weaker";
    case EW_ST_STEP: return "step";
    case EW_ST_WIRING: return "wiring";
    case EW_ST_NO_RESULT: return "no_result";
    default: return NULL;
    }
}

static const char *use_word(uint8_t u)
{
    switch (u) {
    case EW_USE_USED: return "used";
    case EW_USE_FAULT: return "fault";
    case EW_USE_SHORT: return "short";
    case EW_USE_SETUP: return "setup";
    case EW_USE_OTHER: return "other";
    default: return "none";
    }
}

static bool wrote(int w, size_t cap)
{
    return w > 0 && (size_t)w < cap;
}

/* The zones a step or weak state is about: the mask, or the one zone when the mask is empty (a result written before the mask existed). */
static uint8_t zone_mask(const ew_out_t *o)
{
    if (o->zones != 0u) return o->zones;
    return o->zone < 8u ? (uint8_t)(1u << o->zone) : 0u;
}

/* "2" or "1+3" for the LCD; more than three zones give a count and set *many. */
static int zone_list(uint8_t m, char *buf, size_t cap, bool *many)
{
    unsigned cnt = 0u;
    for (unsigned i = 0u; i < 8u; i++) cnt += (m >> i) & 1u;
    *many = cnt > 3u;
    size_t len = 0u;
    buf[0] = '\0';
    if (*many) return snprintf(buf, cap, "%u", cnt);
    for (unsigned i = 0u; i < 8u; i++) {
        if (((m >> i) & 1u) == 0u) continue;
        int w = snprintf(buf + len, cap - len, "%s%u", len > 0u ? "+" : "", i + 1u);
        if (w < 0 || (size_t)w >= cap - len) return -1;
        len += (size_t)w;
    }
    return (int)len;
}

size_t element_watch_text_json(const ew_out_t *o, char *out, size_t cap)
{
    if (out == NULL || cap == 0u) return 0u;
    out[0] = '\0';
    if (o == NULL) return 0u;
    const char *w = state_word(o->state);
    if (w == NULL) return 0u;
    int n = snprintf(out, cap, "{\"state\":\"%s\",\"zone\":%u,\"zones\":%u,\"percent\":%u,\"counted\":%u,\"needed\":%u,\"stage\":%u,\"last_use\":\"%s\"}", w,
                     (unsigned)o->zone, (unsigned)zone_mask(o), (unsigned)o->percent, (unsigned)o->counted, (unsigned)o->needed, (unsigned)o->stage, use_word(o->last_use));
    if (!wrote(n, cap)) {
        out[0] = '\0';
        return 0u;
    }
    return (size_t)n;
}

size_t element_watch_text_lcd(const ew_out_t *o, char *out, size_t cap)
{
    if (out == NULL || cap == 0u) return 0u;
    out[0] = '\0';
    if (o == NULL || state_word(o->state) == NULL) return 0u;
    char zl[16];
    bool many = false;
    const uint8_t zm = zone_mask(o);
    if (zone_list(zm, zl, sizeof zl, &many) < 0) return 0u;
    const bool multi = zm != 0u && (zm & (zm - 1u)) != 0u;
    const char *zw = multi ? (many ? "zones" : "Zones") : "Zone";
    int n = 0;
    switch (o->state) {
    case EW_ST_MEASURING: /* two rounds of `needed` firings (measure, then compare) counted as one row, as on the card */
        n = snprintf(out, cap, "Measuring %u/%u", (unsigned)o->counted + (o->stage != 0u ? (unsigned)o->needed : 0u), 2u * (unsigned)o->needed);
        break;
    case EW_ST_NORMAL:
        /* The last firing was not used: no reassuring line (the card says why in full). The line names the elements: it stands alone under the relay rows, and
         * "Last firing too short" there reads as a verdict on the firing. */
        if (o->last_use == EW_USE_FAULT) n = snprintf(out, cap, "Elements not measured: fault");
        else if (o->last_use == EW_USE_SHORT) n = snprintf(out, cap, "Elements not measured: firing too short");
        else if (o->last_use == EW_USE_SETUP) n = snprintf(out, cap, "Elements not measured: sensors changed");
        else if (o->last_use == EW_USE_OTHER) n = snprintf(out, cap, "Elements not measured last firing");
        else n = snprintf(out, cap, "Elements OK");
        break;
    case EW_ST_WEAKER:
        if (o->percent > 0u) n = snprintf(out, cap, "Elements weaker ~%u%%", (unsigned)o->percent);
        else n = snprintf(out, cap, "Elements weaker");
        break;
    case EW_ST_STRONGER: n = snprintf(out, cap, "Elements stronger"); break;
    case EW_ST_ZONE_WEAKER: n = many ? snprintf(out, cap, "%s zones weak", zl) : snprintf(out, cap, "%s %s weak", zw, zl); break;
    case EW_ST_STEP:
        if (o->percent >= 100u) n = snprintf(out, cap, "Zone %u no current", (unsigned)o->zone + 1u); /* the percent is the worst zone's: only that one is known to be dead */
        else n = many ? snprintf(out, cap, "%s zones current dropped", zl) : snprintf(out, cap, "%s %s current dropped", zw, zl);
        break;
    case EW_ST_WIRING: n = snprintf(out, cap, "Sensors swapped?"); break;
    case EW_ST_NO_RESULT: n = snprintf(out, cap, "Zone %u not measured", (unsigned)o->zone + 1u); break;
    default: break;
    }
    if (!wrote(n, cap)) {
        out[0] = '\0';
        return 0u;
    }
    return (size_t)n;
}

ew_start_t element_watch_start_note(const ew_out_t *o, uint8_t heat_zones, float top_c, float limit_c, uint8_t *zones)
{
    if (zones != NULL) *zones = 0u;
    if (o == NULL || heat_zones == 0u || !(top_c > 0.0f)) return EW_START_NONE; /* NaN, or a program that heats nothing */
    uint8_t weak;
    switch (o->state) {
    case EW_ST_WEAKER: weak = heat_zones; break;
    case EW_ST_ZONE_WEAKER:
    case EW_ST_STEP: weak = (uint8_t)(zone_mask(o) & heat_zones); break;
    default: return EW_START_NONE;
    }
    if (weak == 0u || o->percent < EW_START_MIN_PERCENT) return EW_START_NONE; /* the weak zone does not heat in this program */
    ew_start_t kind = EW_START_MAY;
    if (o->state == EW_ST_STEP && o->percent >= 100u && o->zone < 8u && (weak & (1u << o->zone)) != 0u) {
        kind = EW_START_DEAD; /* the percent is the worst zone's: only that one is known to be dead */
        weak = (uint8_t)(1u << o->zone);
    } else if (!(limit_c > 0.0f) || !(top_c * 100.0f > (float)EW_START_TOP_PCT * limit_c)) {
        return EW_START_NONE; /* unknown maximum, or a program well under it */
    }
    if (zones != NULL && weak != heat_zones) *zones = weak;
    return kind;
}

size_t element_watch_start_text_lcd(const ew_out_t *o, uint8_t heat_zones, float top_c, float limit_c, char *out, size_t cap)
{
    if (out == NULL || cap == 0u) return 0u;
    out[0] = '\0';
    uint8_t zones = 0u;
    const ew_start_t kind = element_watch_start_note(o, heat_zones, top_c, limit_c, &zones);
    if (kind == EW_START_NONE) return 0u;
    char zl[8]; /* at most "1+2+3" */
    bool many = false;
    if (zone_list(zones, zl, sizeof zl, &many) < 0) return 0u;
    int n;
    if (kind == EW_START_DEAD) {
        n = zones == 0u ? snprintf(out, cap, "No heater current: likely too cool") : snprintf(out, cap, "Zone %s no current: likely too cool", zl);
    } else if (zones == 0u) {
        n = snprintf(out, cap, "Elements weak: may fall short");
    } else {
        n = snprintf(out, cap, "%s %s weak: may fall short", (zones & (zones - 1u)) != 0u ? "Zones" : "Zone", zl);
    }
    if (!wrote(n, cap)) {
        out[0] = '\0';
        return 0u;
    }
    return (size_t)n;
}

bool element_watch_text_is_warning(uint8_t state)
{
    return state == EW_ST_ZONE_WEAKER || state == EW_ST_STEP || state == EW_ST_WIRING;
}

bool element_watch_text_event_due(ew_event_mem_t *mem, bool avail, const ew_out_t *o, bool *warn, uint8_t *zone, int32_t *arg, char *note, size_t note_cap)
{
    if (mem == NULL || o == NULL || !avail) return false;
    /* Zone only counts for the states that name one. */
    const bool named = o->state == EW_ST_ZONE_WEAKER || o->state == EW_ST_STEP || o->state == EW_ST_NO_RESULT;
    const uint8_t z = named ? o->zone : 0u;
    const uint8_t zm = (named && o->state != EW_ST_NO_RESULT) ? zone_mask(o) : 0u;
    if (!mem->known) {
        mem->known = 1u;
        mem->state = o->state;
        mem->zone = z;
        mem->zones = zm;
        return false;
    }
    if (mem->state == o->state && mem->zone == z && mem->zones == zm) return false;
    const bool was_warn = element_watch_text_is_warning(mem->state);
    const bool now_warn = element_watch_text_is_warning(o->state);
    mem->state = o->state;
    mem->zone = z;
    mem->zones = zm;
    if (!was_warn && !now_warn) return false; /* neither side is a warning: nothing to write */
    if (warn != NULL) *warn = now_warn;
    if (zone != NULL) *zone = now_warn && named ? z : 0xFFu; /* EVENT_LOG_ZONE_NONE for a return to normal or the wiring warning */
    if (arg != NULL) *arg = now_warn ? (int32_t)o->percent : 0;
    if (note != NULL && note_cap > 0u) {
        char zl[16];
        bool many = false;
        if (zone_list(zm != 0u ? zm : (uint8_t)(1u << (z & 7u)), zl, sizeof zl, &many) < 0) zl[0] = '\0';
        int n = 0;
        if (!now_warn) { /* leaving a warning is not always good news: every zone weaker, no measurement, or the record thrown away */
            switch (o->state) {
            case EW_ST_NORMAL:
            case EW_ST_STRONGER: n = snprintf(note, note_cap, "elements ok"); break;
            case EW_ST_WEAKER: n = snprintf(note, note_cap, "all weaker -%u%%", (unsigned)o->percent); break;
            case EW_ST_NO_RESULT: n = snprintf(note, note_cap, "z%u no result", (unsigned)o->zone + 1u); break;
            case EW_ST_MEASURING: n = snprintf(note, note_cap, "measuring"); break;
            default: n = snprintf(note, note_cap, "record cleared"); break; /* Measure again, or another kiln */
            }
        } else if (o->state == EW_ST_STEP && o->percent >= 100u) {
            const uint8_t rest = (uint8_t)(zm & ~(1u << (z & 7u))); /* only the worst zone is known to be dead; the others dropped */
            if (rest != 0u && zone_list(rest, zl, sizeof zl, &many) > 0) n = snprintf(note, note_cap, "dead z%u +z%s", (unsigned)z + 1u, zl);
            else n = snprintf(note, note_cap, "dead z%u", (unsigned)z + 1u);
        } else if (o->state == EW_ST_STEP) {
            n = snprintf(note, note_cap, "step z%s -%u%%", zl, (unsigned)o->percent);
            if (n >= (int)note_cap) n = snprintf(note, note_cap, "step %s -%u%%", zl, (unsigned)o->percent); /* three zones: the whole number fits without the z */
        } else if (o->state == EW_ST_ZONE_WEAKER) n = snprintf(note, note_cap, "weak z%s -%u%%", zl, (unsigned)o->percent);
        else n = snprintf(note, note_cap, "swap?");
        if (n < 0 || (size_t)n >= note_cap) note[note_cap - 1u] = '\0'; /* a short field cuts the text, never overruns */
    }
    return true;
}
