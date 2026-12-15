// profile_trims_json.h -- the outward JSON form of profile_t::zone_trim_c / trim_seg (docs/WITNESS_CONE_PLAN.md
// sec 9.2 "Outward codecs", WP5c). One definition shared by the profile export/import and the backup profiles
// section (emit and both importer passes) so the keys cannot drift.
//
// Keys, flat in the profile object: "trim0".."trimN" (deg C, 0 when absent), "trim_seg" (0..255, 0xFF = none).
// Absent keys (a v4 export or backup) give zero trims and PROFILE_TRIM_SEG_NONE, exactly the v4 migration default.
// Range here is only a sanity bound; the HARD validator (profiles_http_save) owns the real trim rules.
#ifndef PROFILE_TRIMS_JSON_H
#define PROFILE_TRIMS_JSON_H

#include <math.h>
#include <stdbool.h>
#include <stdio.h>

#include "backup_json.h"
#include "profile_trims.h"
#include "profiles_types.h"

#if defined(__GNUC__)
#define PROFILE_TRIMS_JSON_NOINLINE __attribute__((noinline))
#else
#define PROFILE_TRIMS_JSON_NOINLINE
#endif

/* Format string for the emitters: print as "...,<PROFILE_TRIMS_JSON_FMT>" with PROFILE_TRIMS_JSON_ARGS(p).
 * Three zones is pinned by a static assert (the format has three trim slots). */
#define PROFILE_TRIMS_JSON_FMT "\"trim0\":%.9g,\"trim1\":%.9g,\"trim2\":%.9g,\"trim_seg\":%u"
#define PROFILE_TRIMS_JSON_ARGS(p) \
    (double)(p)->zone_trim_c[0], (double)(p)->zone_trim_c[1], (double)(p)->zone_trim_c[2], (unsigned)(p)->trim_seg
_Static_assert(PROFILE_TRIM_ZONES == 3, "PROFILE_TRIMS_JSON_FMT carries exactly three trims");

/* Parse the trim keys of profile object `obj` into `p` (absent = no trims). False with err_msg set on a
 * malformed or out-of-range value. */
static PROFILE_TRIMS_JSON_NOINLINE bool profile_trims_json_parse(const char *obj, profile_t *p, char *err_msg,
                                                                 size_t err_cap)
{
    static const char *const keys[3] = {"trim0", "trim1", "trim2"};
    for (unsigned z = 0; z < PROFILE_TRIM_ZONES; z++) {
        double d = 0.0;
        bool has = false;
        p->zone_trim_c[z] = 0.0f;
        if (!backup_json_field_opt_num(obj, keys[z], -(double)PROFILE_TRIM_MAX_C, (double)PROFILE_TRIM_MAX_C, &d,
                                       &has, keys[z], NULL, 0, z) ||
            (has && !isfinite(d))) {
            snprintf(err_msg, err_cap, "%s out of range", keys[z]);
            return false;
        }
        if (has) {
            p->zone_trim_c[z] = (float)d;
        }
    }
    double ds = 0.0;
    bool has = false;
    p->trim_seg = PROFILE_TRIM_SEG_NONE;
    if (!backup_json_field_opt_num(obj, "trim_seg", 0, 255, &ds, &has, "trim_seg", NULL, 0, 0)) {
        snprintf(err_msg, err_cap, "trim_seg out of range");
        return false;
    }
    if (has) {
        p->trim_seg = (uint8_t)ds;
    }
    return true;
}

#endif // PROFILE_TRIMS_JSON_H
