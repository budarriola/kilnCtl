// profile_trims_json_fmt.h -- the emit half of the profile trims JSON shape (see profile_trims_json.h for the parser
// and the full contract). Dependency-light so every JSON emitter can use it without linking backup_json.
#ifndef PROFILE_TRIMS_JSON_FMT_H
#define PROFILE_TRIMS_JSON_FMT_H

#include "profile_trims.h"
#include "profiles_types.h"

/* Emit as "...,<PROFILE_TRIMS_JSON_FMT>" with PROFILE_TRIMS_JSON_ARGS(p). Three slots, pinned below. */
#define PROFILE_TRIMS_JSON_FMT "\"zone_trim_c\":[%.9g,%.9g,%.9g],\"trim_seg\":%u"
#define PROFILE_TRIMS_JSON_ARGS(p) \
    (double)(p)->zone_trim_c[0], (double)(p)->zone_trim_c[1], (double)(p)->zone_trim_c[2], (unsigned)(p)->trim_seg
_Static_assert(PROFILE_TRIM_ZONES == 3, "PROFILE_TRIMS_JSON_FMT carries exactly three trims");

#endif // PROFILE_TRIMS_JSON_FMT_H
