// ATWIN M4: the zones-config glue of the guard 8 start check (cross_zone_start_gate.h is the pure part).
#ifndef CROSS_ZONE_START_REFUSE_H
#define CROSS_ZONE_START_REFUSE_H

#include <math.h>
#include <string.h>

#include "cross_zone_start_gate.h"
#include "unit_pref.h"
#include "zones_config_accessors.h"

#ifndef STACK32_NOINLINE
#if defined(_MSC_VER)
#define STACK32_NOINLINE
#else
#define STACK32_NOINLINE __attribute__((noinline))
#endif
#endif

// The whole start check for the executor and the autotune start: c[] indexed by zone (NaN = no reading, not used) (n zones), limits and names from the zones config,
// numbers in the user's unit. Returns true (and fills err) when the start must be refused.
/* STACK32: out of line, so its lim/per/name buffers are not part of the executor start frame. */
static STACK32_NOINLINE bool cross_zone_start_refuse(const float *c, unsigned n, char *err, size_t cap)
{
    bool use[MAX31856_CHANNEL_COUNT]; /* a zone takes part when it has a calibrated start reading (NaN = none) */
    for (unsigned i = 0; i < n && i < MAX31856_CHANNEL_COUNT; i++) use[i] = !isnan(c[i]);
    float lim[MAX31856_CHANNEL_COUNT], per[MAX31856_CHANNEL_COUNT];
    if (n > MAX31856_CHANNEL_COUNT) n = MAX31856_CHANNEL_COUNT;
    for (unsigned i = 0; i < n; i++) {
        lim[i] = 0.0f;
        per[i] = 0.0f;
        if (use[i]) {
            (void)zones_config_get_cross_zone_delta((uint8_t)i, &lim[i]);
            float a = 0.0f, b = 0.0f, d = 0.0f, e = 0.0f; /* guard 8's own period (0 = its default, substituted in the find) */
            if (!zones_config_get_guard_extra((uint8_t)i, &a, &b, &d, &e, &per[i])) per[i] = 0.0f;
        }
    }
    cross_zone_start_t w;
    if (!cross_zone_start_find(c, use, lim, per, n, &w)) return false;
    char hot[ZONE_NAME_MAX_LEN + 1] = "", cold[ZONE_NAME_MAX_LEN + 1] = "";
    (void)zones_config_get_name((uint8_t)w.hot, hot, sizeof hot);
    (void)zones_config_get_name((uint8_t)w.cold, cold, sizeof cold);
    if (hot[0] == '\0') snprintf(hot, sizeof hot, "%d", w.hot + 1);
    if (cold[0] == '\0') snprintf(cold, sizeof cold, "%d", w.cold + 1);
    const unit_pref_t up = unit_pref_get();
    if (err && cap) cross_zone_start_text(err, cap, hot, cold, (double)unit_pref_convert(w.delta_c, up, UNIT_PREF_KIND_RATE), (double)unit_pref_convert(w.limit_c, up, UNIT_PREF_KIND_RATE), unit_pref_suffix(up));
    return true;
}

#endif
