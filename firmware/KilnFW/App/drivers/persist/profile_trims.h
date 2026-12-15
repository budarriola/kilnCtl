// profile_trims.h -- the pure rules for profile_t::zone_trim_c / trim_seg (docs/WITNESS_CONE_PLAN.md sec 4.8,
// WP5a). Header-only and dependency-free (beyond profiles_types.h) so the HARD validator, the live-edit window
// check, the run-start filter and the host tests share ONE definition and cannot drift.
//
// "No trims" means every zone_trim_c is exactly 0, whatever trim_seg holds: a zero-initialised profile_t has
// trim_seg 0, and must behave (and validate) exactly like a migrated one (trim_seg PROFILE_TRIM_SEG_NONE).
#ifndef PROFILE_TRIMS_H
#define PROFILE_TRIMS_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "profiles_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PROFILE_TRIM_MAX_C 25.0f            /* |zone_trim_c[z]| limit */
#define PROFILE_TRIM_STEP_C 0.5f            /* stored values are multiples of this */
#define PROFILE_TRIM_CEILING_MARGIN_C 10.0f /* target + trim <= zone max_temp_c - this */

/* The peak segment (sec 4.4): the ZONE_RAMP segment with the highest target_c, the later one on a tie.
 * -1 when the profile has no ZONE_RAMP segment. Same rule as witness_peak_index() over ZONE_RAMP segments. */
static inline int profile_peak_segment_index(const profile_t *p)
{
    int best = -1;
    for (int i = 0; p != NULL && i < (int)p->segment_count && i < PROFILE_MAX_SEGMENTS; i++) {
        if (p->segments[i].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) {
            continue;
        }
        if (best < 0 || p->segments[i].target_c >= p->segments[best].target_c) {
            best = i;
        }
    }
    return best;
}

/* True when any zone's trim is non-zero (a NaN counts: it is not "no trim"). */
static inline bool profile_has_trims(const profile_t *p)
{
    for (unsigned z = 0; z < PROFILE_TRIM_ZONES; z++) {
        if (p->zone_trim_c[z] != 0.0f) {
            return true;
        }
    }
    return false;
}

/* Zone facts the zone-dependent rules need, filled by the caller from the zone config (the validator and the
 * run-start filter each read it their own way). A zone is a trim target only when it drives the run
 * (not on/off, not monitor-only). max_temp_c <= 0 means uncommissioned: no ceiling to compare against here
 * (HARD refuses an uncommissioned ceiling on its own). */
typedef struct {
    float max_temp_c[PROFILE_TRIM_ZONES];
    bool drives[PROFILE_TRIM_ZONES];
} profile_trim_zones_t;

typedef enum {
    PROFILE_TRIM_OK = 0,
    PROFILE_TRIM_NOT_FINITE,
    PROFILE_TRIM_OUT_OF_RANGE,  /* |trim| > PROFILE_TRIM_MAX_C */
    PROFILE_TRIM_BAD_STEP,      /* not a multiple of PROFILE_TRIM_STEP_C */
    PROFILE_TRIM_BAD_SEGMENT,   /* trim_seg is not the profile's peak segment */
    PROFILE_TRIM_BAD_ZONE,      /* trim on a zone outside zone_mask or not driving the run */
    PROFILE_TRIM_OVER_CEILING,  /* peak target + trim > max_temp_c - PROFILE_TRIM_CEILING_MARGIN_C */
} profile_trim_verdict_t;

/* Zone-independent data sanity, applied in every validation mode: finite, within +-25 C, 0.5 C steps. */
static inline profile_trim_verdict_t profile_trims_check_values(const profile_t *p, uint8_t *bad_zone)
{
    for (unsigned z = 0; z < PROFILE_TRIM_ZONES; z++) {
        float t = p->zone_trim_c[z];
        profile_trim_verdict_t v = PROFILE_TRIM_OK;
        if (!isfinite(t)) {
            v = PROFILE_TRIM_NOT_FINITE;
        } else if (fabsf(t) > PROFILE_TRIM_MAX_C) {
            v = PROFILE_TRIM_OUT_OF_RANGE;
        } else if (t * 2.0f != floorf(t * 2.0f)) {
            v = PROFILE_TRIM_BAD_STEP;
        }
        if (v != PROFILE_TRIM_OK) {
            if (bad_zone) *bad_zone = (uint8_t)z;
            return v;
        }
    }
    return PROFILE_TRIM_OK;
}

/* The full (HARD / run-start) check. Zero trims are always valid. Otherwise: values (above), trim_seg is the
 * peak segment, every non-zero trim sits on a zone that is in zone_mask and drives the run, and the peak target
 * plus the trim stays 10 C under that zone's ceiling. `zones` NULL skips the zone-dependent rules. */
static inline profile_trim_verdict_t profile_trims_check_full(const profile_t *p, const profile_trim_zones_t *zones,
                                                              uint8_t *bad_zone)
{
    if (!profile_has_trims(p)) {
        return PROFILE_TRIM_OK;
    }
    profile_trim_verdict_t v = profile_trims_check_values(p, bad_zone);
    if (v != PROFILE_TRIM_OK) {
        return v;
    }
    int peak = profile_peak_segment_index(p);
    if (peak < 0 || p->trim_seg != (uint8_t)peak) {
        if (bad_zone) {
            *bad_zone = 0;
            for (unsigned z = 0; z < PROFILE_TRIM_ZONES; z++) { /* name the first zone that carries a trim */
                if (p->zone_trim_c[z] != 0.0f) {
                    *bad_zone = (uint8_t)z;
                    break;
                }
            }
        }
        return PROFILE_TRIM_BAD_SEGMENT;
    }
    if (zones == NULL) {
        return PROFILE_TRIM_OK;
    }
    for (unsigned z = 0; z < PROFILE_TRIM_ZONES; z++) {
        float t = p->zone_trim_c[z];
        if (t == 0.0f) {
            continue;
        }
        if (bad_zone) *bad_zone = (uint8_t)z;
        if (!(p->zone_mask & (1u << z)) || !zones->drives[z]) {
            return PROFILE_TRIM_BAD_ZONE;
        }
        /* Owner-decided reading (WP5a review M3, as WP2c reading 31 / witness_trim.c): the ceiling margin binds only a
         * raise. A reduction (t < 0) can never push a zone toward its ceiling and is always allowed. */
        if (t > 0.0f && zones->max_temp_c[z] > 0.0f &&
            p->segments[peak].target_c + t > zones->max_temp_c[z] - PROFILE_TRIM_CEILING_MARGIN_C) {
            return PROFILE_TRIM_OVER_CEILING;
        }
    }
    return PROFILE_TRIM_OK;
}

/* The one start-time drop rule (Q1 a), shared by the run start, the live-edit fork and the window reference: when the
 * trims fail the full check, zero them all and set trim_seg NONE. Returns the mask of zones that carried a trim
 * (0 = nothing dropped); *why / *bad_zone (either may be NULL) say what failed first. Valid or trim-free: untouched. */
static inline uint8_t profile_trims_drop_invalid(profile_t *p, const profile_trim_zones_t *zones,
                                                 profile_trim_verdict_t *why, uint8_t *bad_zone)
{
    uint8_t zone = 0;
    profile_trim_verdict_t v = profile_trims_check_full(p, zones, &zone);
    if (why) *why = v;
    if (bad_zone) *bad_zone = zone;
    if (v == PROFILE_TRIM_OK) {
        return 0;
    }
    uint8_t mask = 0;
    for (unsigned z = 0; z < PROFILE_TRIM_ZONES; z++) {
        if (p->zone_trim_c[z] != 0.0f) {
            mask |= (uint8_t)(1u << z);
        }
    }
    for (unsigned z = 0; z < PROFILE_TRIM_ZONES; z++) {
        p->zone_trim_c[z] = 0.0f;
    }
    p->trim_seg = PROFILE_TRIM_SEG_NONE;
    return mask;
}

/* WP5b (Q1 (a), amended 2026-12-15): the peak has moved when its index differs from the reference trim_seg, OR its
 * target_c differs from the reference peak's by more than PROFILE_TRIM_PEAK_TARGET_TOL_C (a retarget in place would
 * carry a load-specific correction to a different temperature; the tolerance absorbs a F-unit page's rounding of
 * about 0.28 C). ref_seg is the stored trim_seg, ref_target the stored peak's target_c. */
#define PROFILE_TRIM_PEAK_TARGET_TOL_C 0.5f
static inline bool profile_trims_peak_moved(const profile_t *p, uint8_t ref_seg, float ref_target)
{
    int idx = profile_peak_segment_index(p);
    if (ref_seg == PROFILE_TRIM_SEG_NONE || idx < 0 || idx != (int)ref_seg) {
        return true;
    }
    return !(fabsf(p->segments[idx].target_c - ref_target) <= PROFILE_TRIM_PEAK_TARGET_TOL_C);
}

/* WP5b (docs/WITNESS_CONE_PLAN.md sec 4.8, Q1 (a)): a text writer (the edit-page POST, the live-edit POST) never
 * parses trims; it CARRIES them from the stored copy so an edit that does not mention them cannot drop or invent
 * them. `p` is the freshly parsed candidate (segments already set), `carry` the stored copy (NULL: nothing to carry),
 * `clear` the request's clear_trims=1. Trims and trim_seg are always set explicitly (p may be poison-filled).
 * An edit that moved the peak (profile_trims_peak_moved: index or target_c) clears the trims instead.
 * Returns true only in that last case, so the caller can say "Cone trims cleared because the peak changed". */
static inline bool profile_trims_carry(profile_t *p, const profile_t *carry, bool clear)
{
    for (unsigned z = 0; z < PROFILE_TRIM_ZONES; z++) {
        p->zone_trim_c[z] = 0.0f;
    }
    p->trim_seg = PROFILE_TRIM_SEG_NONE;
    if (clear || carry == NULL || !profile_has_trims(carry)) {
        return false;
    }
    if (carry->trim_seg >= carry->segment_count || carry->trim_seg >= PROFILE_MAX_SEGMENTS ||
        profile_trims_peak_moved(p, carry->trim_seg, carry->segments[carry->trim_seg].target_c)) {
        return true;
    }
    for (unsigned z = 0; z < PROFILE_TRIM_ZONES; z++) {
        p->zone_trim_c[z] = carry->zone_trim_c[z];
    }
    p->trim_seg = carry->trim_seg;
    return false;
}

/* Operator-facing reason, no temperatures in it (the unit preference applies to every shown temperature, and
 * the callers add the zone number). */
static inline const char *profile_trim_verdict_text(profile_trim_verdict_t v)
{
    switch (v) {
    case PROFILE_TRIM_OK: return "ok";
    case PROFILE_TRIM_NOT_FINITE: return "is not a number";
    case PROFILE_TRIM_OUT_OF_RANGE: return "is larger than the allowed trim";
    case PROFILE_TRIM_BAD_STEP: return "is not a multiple of 0.5";
    case PROFILE_TRIM_BAD_SEGMENT: return "is not on the peak segment";
    case PROFILE_TRIM_BAD_ZONE: return "is on a zone that is not in the profile or does not drive the kiln";
    case PROFILE_TRIM_OVER_CEILING: return "puts the peak target too close to the zone's ceiling";
    }
    return "is invalid";
}

#ifdef __cplusplus
}
#endif

#endif // PROFILE_TRIMS_H
