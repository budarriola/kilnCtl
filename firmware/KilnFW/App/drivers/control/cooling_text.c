#include "cooling_text.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "thermal_guard.h"

static int round_half_up(float v)
{
    return (int)floorf(v + 0.5f);
}

static int disp_abs(float c, bool f)
{
    return round_half_up(f ? c * 1.8f + 32.0f : c);
}

size_t cooling_text_duration(uint32_t seconds, char *out, size_t cap)
{
    int n;
    if (seconds < 60u) {
        n = snprintf(out, cap, "%lu s", (unsigned long)seconds);
    } else if (seconds < 600u) {
        const unsigned long m = seconds / 60u, s = seconds % 60u;
        n = s ? snprintf(out, cap, "%lu min %lu s", m, s) : snprintf(out, cap, "%lu min", m);
    } else if (seconds >= 86400u) {
        n = snprintf(out, cap, "%lu h", (unsigned long)((seconds + 1800u) / 3600u)); /* above 24 h: no minutes (the LCD line is short) */
    } else {
        const unsigned long mins = (seconds + 30u) / 60u;
        if (mins < 60u) {
            n = snprintf(out, cap, "%lu min", mins);
        } else if (mins % 60u) {
            n = snprintf(out, cap, "%lu h %lu min", mins / 60u, mins % 60u);
        } else {
            n = snprintf(out, cap, "%lu h", mins / 60u);
        }
    }
    return n < 0 ? 0u : ((size_t)n < cap ? (size_t)n : cap - 1u);
}

size_t cooling_text_clock(const cooling_text_clock_t *c, char *out, size_t cap)
{
    static const char *const wd[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *const mo[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    if (cap == 0u) return 0u;
    out[0] = '\0';
    if (c == NULL || !c->valid) return 0u;
    const int h12 = (c->hour24 % 12) == 0 ? 12 : (c->hour24 % 12);
    char day[24];
    day[0] = '\0';
    if (!c->same_day) {
        const int w = (c->wday >= 0 && c->wday < 7) ? c->wday : 0;
        if (c->far_day) {
            const int m = (c->mon >= 0 && c->mon < 12) ? c->mon : 0;
            snprintf(day, sizeof(day), "%s %d %s ", wd[w], c->mday, mo[m]);
        } else {
            snprintf(day, sizeof(day), "%s ", wd[w]);
        }
    }
    int n;
    if (c->far_day) { /* more than 5 days ahead: the date alone, a clock time would only add a line */
        n = snprintf(out, cap, "%s", day);
        while (n > 0 && out[n - 1] == ' ') out[--n] = '\0';
        return n < 0 ? 0u : ((size_t)n < cap ? (size_t)n : cap - 1u);
    }
    n = snprintf(out, cap, "%s%d:%02d %s", day, h12, c->minute, c->hour24 < 12 ? "AM" : "PM");
    return n < 0 ? 0u : ((size_t)n < cap ? (size_t)n : cap - 1u);
}

/* A temperature in the selected unit, "195 F". */
static void temp_text(float c, bool f, char *out, size_t cap)
{
    snprintf(out, cap, "%d %c", disp_abs(c, f), f ? 'F' : 'C');
}

/* The words for a FAULTED run, keyed by thermal_guard_trip_t NAMES (no bare numbers: the web page prints none either, and the raw enum values 9 and
 * 10 differ from the guard numbering). One entry per enum value: the _Static_assert fails when the enum grows, test_cooling_text.c checks the table. */
_Static_assert(THERMAL_GUARD_TRIP_RELAY_STALLED == 10, "thermal_guard_trip_t changed: update cooling_text.c fault_words[] and its test");
static const char *const fault_words[THERMAL_GUARD_TRIP_RELAY_STALLED + 1] = {
    [THERMAL_GUARD_TRIP_NONE] = "Stopped by a fault. ",
    [THERMAL_GUARD_TRIP_HEATING_FAILED] = "Fault: not heating. ",
    [THERMAL_GUARD_TRIP_WRONG_DIRECTION] = "Fault: lost heat. ",
    [THERMAL_GUARD_TRIP_RUNAWAY] = "Fault: runaway. ",
    [THERMAL_GUARD_TRIP_DRIFT] = "Fault: off its plan. ",
    [THERMAL_GUARD_TRIP_MAX_TEMP] = "Fault: too hot. ",
    [THERMAL_GUARD_TRIP_MIN_TEMP] = "Fault: too cold. ",
    [THERMAL_GUARD_TRIP_SENSOR_INVALID] = "Fault: bad sensor. ",
    [THERMAL_GUARD_TRIP_FROZEN] = "Fault: sensor stuck. ",
    [THERMAL_GUARD_TRIP_CROSS_ZONE] = "Fault: zones disagree. ",
    [THERMAL_GUARD_TRIP_RELAY_STALLED] = "Fault: not heating. ",
};

const char *cooling_text_fault_words(unsigned guard)
{
    if (guard > (unsigned)THERMAL_GUARD_TRIP_RELAY_STALLED || fault_words[guard] == NULL) return fault_words[THERMAL_GUARD_TRIP_NONE];
    return fault_words[guard];
}

size_t cooling_text_lead(cooling_text_lead_t lead, unsigned guard, char *out, size_t cap)
{
    if (out == NULL || cap == 0u) return 0u;
    int n = 0;
    out[0] = '\0';
    switch (lead) {
    case COOLING_LEAD_SHORT: n = snprintf(out, cap, "Firing ended short. "); break;
    case COOLING_LEAD_TARGET: n = snprintf(out, cap, "Target not reached. "); break;
    case COOLING_LEAD_CONE: n = snprintf(out, cap, "Cone reached. "); break;
    case COOLING_LEAD_WELD: n = snprintf(out, cap, "Heater relay stuck. "); break;
    case COOLING_LEAD_FAULT:
        n = snprintf(out, cap, "%s", cooling_text_fault_words(guard));
        break;
    default: break;
    }
    return n < 0 ? 0u : ((size_t)n < cap ? (size_t)n : cap - 1u);
}

void cooling_text_make_clock(const struct tm *now, const struct tm *fin, uint32_t eta_s, cooling_text_clock_t *c)
{
    c->valid = false;
    if (now == NULL || fin == NULL) return;
    c->valid = true;
    c->same_day = fin->tm_year == now->tm_year && fin->tm_yday == now->tm_yday;
    c->far_day = eta_s > 5u * 86400u;
    c->hour24 = fin->tm_hour;
    c->minute = fin->tm_min;
    c->wday = fin->tm_wday;
    c->mday = fin->tm_mday;
    c->mon = fin->tm_mon;
}

bool cooling_text_banner_allowed(bool run_active, bool higher_priority_notice)
{
    return !run_active && !higher_priority_notice;
}

size_t cooling_text_banner(const cooling_info_t *info, bool fahrenheit, const cooling_text_clock_t *clock, cooling_text_lead_t lead, unsigned guard, char *out, size_t cap)
{
    const bool finished_short = lead != COOLING_LEAD_NONE;
    if (out == NULL || cap == 0u) return 0u;
    out[0] = '\0';
    if (info == NULL) return 0u;
    char hot[16], safe[16], body[COOLING_TEXT_MAX];
    body[0] = '\0';
    temp_text(info->hot_c, fahrenheit, hot, sizeof(hot));
    temp_text(info->safe_c, fahrenheit, safe, sizeof(safe));
    if (info->sensor == 1u && finished_short) {
        snprintf(body, sizeof(body), "A thermocouple reading is not trustworthy (fell too fast or not changing). No time shown.");
    } else if (info->sensor != 0u && info->sensor != 1u && finished_short) {
        if (info->state != COOLING_NONE) snprintf(body, sizeof(body), "A thermocouple is not reading, the kiln may be hotter. Working sensors read %s. No time shown.", hot);
        else snprintf(body, sizeof(body), "A thermocouple is not reading, the kiln may be hotter than shown. No time shown.");
    } else if (info->sensor == 1u) {
        /* The web: "A thermocouple reading is not trustworthy: it fell faster than a closed kiln can cool (a lid opened early does this too), or it is
         * not changing. No time estimate is shown." Never a time, never "safe", no temperature named (nothing false). */
        snprintf(body, sizeof(body), "A thermocouple reading is not trustworthy: it fell too fast (a lid opened early does this) or is not changing. No time shown.");
    } else if (info->sensor != 0u) {
        /* sensor 2 and any unknown nonzero value: a missing sensor. The working sensors' hottest reading is a true statement, named unless state NONE. */
        if (info->state != COOLING_NONE) {
            snprintf(body, sizeof(body), "A thermocouple is not reading: part of the kiln may be hotter than shown. Working sensors read %s. No time shown.", hot);
        } else {
            snprintf(body, sizeof(body), "A thermocouple is not reading: part of the kiln may be hotter than shown. No time shown.");
        }
    } else if (info->state == COOLING_SAFE) {
        /* State 3 is held up to 2 C above the limit (release band): at or above the limit the sentence says "about", never "below". */
        const char *word = (info->hot_c >= info->safe_c || disp_abs(info->hot_c, fahrenheit) >= disp_abs(info->safe_c, fahrenheit)) ? "about" : "below"; /* equal figures read "about" too */
        snprintf(body, sizeof(body), "The kiln reads %s, %s your safe opening temperature of %s.", hot, word, safe);
    } else if (info->state == COOLING_MEASURING || (info->state == COOLING_COOLING && (!info->rate_valid || !info->eta_valid))) {
        snprintf(body, sizeof(body), "Cooling. The time estimate appears in a few minutes.");
    } else if (info->state == COOLING_COOLING) {
        char dur[24], clk[32];
        cooling_text_duration(info->eta_s, dur, sizeof(dur));
        cooling_text_clock(clock, clk, sizeof(clk));
        const int rate = round_half_up(fahrenheit ? info->rate_c_per_h * 1.8f : info->rate_c_per_h);
        int n = finished_short ? snprintf(body, sizeof(body), "%d %c per hour. Hottest zone now %s. Below %s in about %s", rate, fahrenheit ? 'F' : 'C', hot, safe, dur)
                               : snprintf(body, sizeof(body), "Cooling: %d %c per hour. Hottest zone now %s. Should be below %s in about %s", rate, fahrenheit ? 'F' : 'C', hot, safe, dur);
        if (n > 0 && (size_t)n < sizeof(body)) {
            if (clk[0] != '\0') snprintf(body + n, sizeof(body) - (size_t)n, ", around %s.", clk);
            else snprintf(body + n, sizeof(body) - (size_t)n, ".");
        }
    } else {
        return 0u;
    }
    char lead_txt[32];
    cooling_text_lead(lead, guard, lead_txt, sizeof(lead_txt));
    const int n = snprintf(out, cap, "%s%s\n%s", lead_txt, body, COOLING_TEXT_CHECK_LINE);
    if (n < 0) {
        out[0] = '\0';
        return 0u;
    }
    return (size_t)n < cap ? (size_t)n : cap - 1u;
}
