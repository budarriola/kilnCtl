/* OFFSETWARN: a thermocouple calibration offset is accepted from -50 to +50 C, but beyond about 25 C healthy firings end with a fault. Nothing is refused;
 * an offset over 25 C (absolute value, judged in C: 25.0 is fine, 25.1 warns) is a warning in the start check. Pure and header-only (string constants live
 * in flash); the web start popup and the setup pages say the same in app.js (window.kcCalOffset). An offset is a temperature DIFFERENCE: shown with the
 * rate kind (C*9/5, no +32), so 25 C reads 45 F, never 77 F. */
#ifndef CAL_OFFSET_WARN_H
#define CAL_OFFSET_WARN_H

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CAL_OFFSET_WARN_C 25.0f

static inline bool cal_offset_is_large(float c)
{
    return isfinite(c) && fabsf(c) > CAL_OFFSET_WARN_C;
}

/* The zones of zone_mask (bit n = zone n, n < count) whose offset is large, as a bit mask. A zone without a thermocouple of its own (thermo_mask 0) or on the
 * safety board's one (8: its offset is another setting) is not judged. offsets/thermo_masks are indexed by zone. */
static inline uint8_t cal_offset_large_zones(uint8_t zone_mask, uint8_t count, const float *offsets, const uint8_t *thermo_masks)
{
    uint8_t out = 0;
    for (uint8_t z = 0; z < count && z < 8u; z++) {
        if (!(zone_mask & (1u << z)) || thermo_masks[z] == 0u || thermo_masks[z] == 8u) {
            continue;
        }
        if (cal_offset_is_large(offsets[z])) {
            out |= (uint8_t)(1u << z);
        }
    }
    return out;
}

/* The LCD start dialog line (one or two short sentences, the dialog does not scroll). `large` from cal_offset_large_zones(); returns 0 and writes "" for none.
 * fahrenheit: show differences in F. */
static inline size_t cal_offset_warn_line(char *out, size_t cap, uint8_t large, const float *offsets, bool fahrenheit)
{
    if (cap == 0u) {
        return 0u;
    }
    out[0] = '\0';
    if (large == 0u) {
        return 0u;
    }
    const float k = fahrenheit ? 1.8f : 1.0f;
    const char u = fahrenheit ? 'F' : 'C';
    unsigned n = 0, first = 0;
    for (unsigned z = 0; z < 8u; z++) {
        if (large & (1u << z)) {
            if (n++ == 0u) {
                first = z;
            }
        }
    }
    int w;
    if (n == 1u) {
        w = snprintf(out, cap, "Zone %u offset %+.0f %c is over %.0f %c: check the thermocouple. The firing may stop by itself.", first + 1u,
                     (double)(offsets[first] * k), u, (double)(CAL_OFFSET_WARN_C * k), u);
    } else {
        char list[24];
        size_t lo = 0;
        for (unsigned z = 0; z < 8u && lo + 4u < sizeof(list); z++) {
            if (large & (1u << z)) {
                lo += (size_t)snprintf(list + lo, sizeof(list) - lo, "%s%u", lo ? ", " : "", z + 1u);
            }
        }
        w = snprintf(out, cap, "Zones %s: offsets over %.0f %c; check the thermocouples. The firing may stop by itself.", list, (double)(CAL_OFFSET_WARN_C * k), u);
    }
    return (w > 0 && (size_t)w < cap) ? (size_t)w : strlen(out);
}

#endif
