// profile_trims_json.h -- the outward JSON form of profile_t::zone_trim_c / trim_seg (docs/WITNESS_CONE_PLAN.md
// sec 9.2 "Outward codecs", WP5c). One definition shared by the profile export/import and the backup profiles
// section (emit and both importer passes) so the shape cannot drift.
//
// Shape, in the profile object: "zone_trim_c":[a,b,c] (deg C deltas, %.9g) and "trim_seg":N (0..255 integer,
// 0xFF = none). Absent zone_trim_c = zero trims; a shorter array pads with 0; a longer one is refused unless every
// entry past PROFILE_TRIM_ZONES is 0. Absent trim_seg = 0xFF (the v4 migration default). Entries must be JSON
// numbers (a string or a NaN/Inf token is refused). No backup version bump: absent trims are a defined, safe state.
//
// profile_trims_json_parse() ALSO runs the zone-independent HARD trim rules (profile_trims_check_full with no
// zones: values, 0.5 C step, trim_seg is the peak segment), so it must be called AFTER the segments are filled in.
// Zone-dependent results (BAD_ZONE, OVER_CEILING) are left to the save's warnings so a restore onto another kiln
// still works.
#ifndef PROFILE_TRIMS_JSON_H
#define PROFILE_TRIMS_JSON_H

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "backup_json.h"
#include "profile_trims.h"
#include "profiles_types.h"

#if defined(__GNUC__)
#define PROFILE_TRIMS_JSON_NOINLINE __attribute__((noinline))
#else
#define PROFILE_TRIMS_JSON_NOINLINE
#endif

/* Emit as "...,<PROFILE_TRIMS_JSON_FMT>" with PROFILE_TRIMS_JSON_ARGS(p). Three slots, pinned below. */
#define PROFILE_TRIMS_JSON_FMT "\"zone_trim_c\":[%.9g,%.9g,%.9g],\"trim_seg\":%u"
#define PROFILE_TRIMS_JSON_ARGS(p) \
    (double)(p)->zone_trim_c[0], (double)(p)->zone_trim_c[1], (double)(p)->zone_trim_c[2], (unsigned)(p)->trim_seg
_Static_assert(PROFILE_TRIM_ZONES == 3, "PROFILE_TRIMS_JSON_FMT carries exactly three trims");

/* One array element: a strict JSON number token (digits, sign, '.', 'e'), finite. */
static PROFILE_TRIMS_JSON_NOINLINE bool profile_trims_json_num(const char *e, double *out)
{
    const char *q = e;
    while (*q != '\0' && *q != ',' && *q != ']' && *q != ' ' && *q != '\t' && *q != '\r' && *q != '\n') {
        if (strchr("0123456789+-.eE", *q) == NULL) {
            return false; /* string, NaN, Inf, hex ... */
        }
        q++;
    }
    if (q == e) {
        return false;
    }
    char *end = NULL;
    *out = strtod(e, &end);
    return end == q && isfinite(*out);
}

static PROFILE_TRIMS_JSON_NOINLINE bool profile_trims_json_parse(const char *obj, profile_t *p, char *err_msg,
                                                                 size_t err_cap)
{
    for (unsigned z = 0; z < PROFILE_TRIM_ZONES; z++) {
        p->zone_trim_c[z] = 0.0f;
    }
    p->trim_seg = PROFILE_TRIM_SEG_NONE;
    const char *arr = backup_json_obj_find(obj, "zone_trim_c");
    if (arr != NULL) {
        if (*arr != '[') {
            snprintf(err_msg, err_cap, "zone_trim_c must be an array");
            return false;
        }
        unsigned n = 0;
        for (const char *e = backup_json_arr_first(arr); e != NULL && n < 64u; e = backup_json_arr_next(e), n++) {
            double d = 0.0;
            if (!profile_trims_json_num(e, &d)) {
                snprintf(err_msg, err_cap, "zone_trim_c[%u] is not a finite number", n);
                return false;
            }
            if (n < PROFILE_TRIM_ZONES) {
                if (fabs(d) > (double)PROFILE_TRIM_MAX_C) {
                    snprintf(err_msg, err_cap, "zone_trim_c[%u] out of range", n);
                    return false;
                }
                p->zone_trim_c[n] = (float)d;
            } else if (d != 0.0) {
                snprintf(err_msg, err_cap, "zone_trim_c has more entries than zones");
                return false;
            }
        }
    }
    double ds = 0.0;
    bool has = false;
    if (!backup_json_field_opt_num(obj, "trim_seg", 0, 255, &ds, &has, "trim_seg", NULL, 0, 0) ||
        (has && ds != floor(ds))) {
        snprintf(err_msg, err_cap, "trim_seg out of range");
        return false;
    }
    if (has) {
        p->trim_seg = (uint8_t)ds;
    }
    uint8_t bz = 0;
    profile_trim_verdict_t v = profile_trims_check_full(p, NULL, &bz);
    if (v != PROFILE_TRIM_OK) {
        snprintf(err_msg, err_cap, "zone %u trim %s", (unsigned)bz + 1u, profile_trim_verdict_text(v));
        return false;
    }
    return true;
}

#endif // PROFILE_TRIMS_JSON_H
