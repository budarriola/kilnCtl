// profile_trim_zones.h -- the zone-config half of the trim rules (WP5a review M2c): ONE builder of the zone facts
// profile_trims.h needs, used by the HARD validator, the run-start drop, and the live-edit fork / window reference.
// Static inline so each includer links against zones_config_accessors.h's own symbols only.
#ifndef PROFILE_TRIM_ZONES_H
#define PROFILE_TRIM_ZONES_H

#include "profile_trims.h"
#include "zones_config_accessors.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Ceiling per zone (0 = unknown/uncommissioned: no ceiling to compare) and whether the zone drives the run
 * (neither on/off nor monitor-only -- the same predicate as profile_executor_zone_drives_run()). */
static inline void profile_trim_zones_fill(profile_trim_zones_t *z)
{
    for (unsigned i = 0; i < PROFILE_TRIM_ZONES; i++) {
        float max_temp_c = 0.0f, min_temp_c = 0.0f;
        (void)zones_config_get_temp_limits((uint8_t)i, &max_temp_c, &min_temp_c); /* return ignored: 0 = no ceiling */
        z->max_temp_c[i] = max_temp_c;
        z->drives[i] = !zone_is_on_off((uint8_t)i) && !zone_is_monitor_only((uint8_t)i);
    }
}

/* Drop trims that fail against the CURRENT zone config (see profile_trims_drop_invalid()). */
static inline uint8_t profile_trims_drop_invalid_now(profile_t *p, profile_trim_verdict_t *why, uint8_t *bad_zone)
{
    if (!profile_has_trims(p)) {
        if (why) *why = PROFILE_TRIM_OK;
        return 0;
    }
    profile_trim_zones_t z;
    profile_trim_zones_fill(&z);
    return profile_trims_drop_invalid(p, &z, why, bad_zone);
}

/* True when the trims would be dropped at a start right now (no mutation); for save-time warnings (ADVISORY). */
static inline bool profile_trims_would_drop_now(const profile_t *p, profile_trim_verdict_t *why, uint8_t *bad_zone)
{
    if (!profile_has_trims(p)) {
        return false;
    }
    profile_trim_zones_t z;
    uint8_t zone = 0;
    profile_trim_zones_fill(&z);
    profile_trim_verdict_t v = profile_trims_check_full(p, &z, &zone);
    if (why) *why = v;
    if (bad_zone) *bad_zone = zone;
    return v != PROFILE_TRIM_OK;
}

#ifdef __cplusplus
}
#endif

#endif // PROFILE_TRIM_ZONES_H
