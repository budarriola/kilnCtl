// ATWIN M4: the start-time version of guard 8 (cross-zone plausibility). Guard 8 trips when two driving zones differ by more than the limit for
// one PERIOD (cross_zone_period_s, default 600 s, a zone setting). Zones a little over the limit even out within that time once the heat is on, so a start is
// refused only when the excess is more than the zones can close within the period: CROSS_ZONE_START_CLOSE_C_PER_MIN x period. Pure, header-only.
// A zone i is judged against its OWN limit (limit_c[i] > 0; 0 = guard 8 off for that zone) and its OWN period (period_s[i] > 0, else 600 s) and against every
// other used zone; the pair with the largest excess over the limit is reported. use[] = the zone drives the run and has a valid reading (on/off and
// monitor-only zones are left out, as in thermal_guard.c). c[] is the raw combined reading (what guard 8 compares), not the calibrated one.
#ifndef CROSS_ZONE_START_GATE_H
#define CROSS_ZONE_START_GATE_H

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#define CROSS_ZONE_START_PERIOD_S_DEFAULT 600.0f /* thermal_guard.c CROSS_ZONE_PERIOD_S_DEFAULT: the period a zone with no setting has */
#define CROSS_ZONE_START_CLOSE_C_PER_MIN 2.0f    /* how fast two zones can even out once heat is on (ATWIN review 1: 20 C in a 10 min period) */

typedef struct {
    int   hot, cold;   // zone indexes (0-based); hot = the hotter of the pair
    float delta_c, limit_c;
} cross_zone_start_t;

static inline bool cross_zone_start_find(const float *c, const bool *use, const float *limit_c, const float *period_s, unsigned n, cross_zone_start_t *out)
{
    float best = 0.0f;
    bool found = false;
    for (unsigned i = 0; i < n; i++) {
        if (!use[i] || !(limit_c[i] > 0.0f) || !isfinite(c[i])) continue;
        for (unsigned j = 0; j < n; j++) {
            if (j == i || !use[j] || !isfinite(c[j])) continue;
            const float d = fabsf(c[i] - c[j]);
            const float per = (period_s != NULL && period_s[i] > 0.0f) ? period_s[i] : CROSS_ZONE_START_PERIOD_S_DEFAULT;
            const float closable = CROSS_ZONE_START_CLOSE_C_PER_MIN * per / 60.0f; /* what the zones can even out before guard 8 trips */
            if (d - limit_c[i] > closable && d - limit_c[i] > best) {
                best = d - limit_c[i];
                out->hot = (c[i] >= c[j]) ? (int)i : (int)j;
                out->cold = (c[i] >= c[j]) ? (int)j : (int)i;
                out->delta_c = d;
                out->limit_c = limit_c[i];
                found = true;
            }
        }
    }
    return found;
}

// Plain text; delta_shown and limit_shown are already in the user's unit (differences: no 32 offset), suffix is that unit's letter.
static inline void cross_zone_start_text(char *err, size_t cap, const char *hot_name, const char *cold_name, double delta_shown, double limit_shown, const char *suffix)
{
    snprintf(err, cap,
             "Zone %s is %.0f degrees %s hotter than %s, more than the allowed %.0f %s between zones (guard 8). Let them even out, or raise the limit on the zones page.",
             hot_name, delta_shown, suffix, cold_name, limit_shown, suffix);
}

#endif
