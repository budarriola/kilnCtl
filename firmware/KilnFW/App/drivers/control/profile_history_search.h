#ifndef PROFILE_HISTORY_SEARCH_H
#define PROFILE_HISTORY_SEARCH_H

/* Mean of the valid zone values of one history sample, for the home page graph. */

#include <stdbool.h>
#include <stddef.h>
#include <math.h>
#include <stdint.h>

/* Mean of vals[z] over the zones whose bit is set in mask and whose value is finite (a NAN zone is a drop-out for this
 * sample and does not pull the mean toward zero). NAN when no masked zone has a valid value: the caller draws a gap. */
static inline float profile_history_mean_valid(const float *vals, uint8_t mask, size_t nz)
{
    float sum = 0.0f;
    size_t n = 0;
    for (size_t z = 0; z < nz && z < 8u; z++) {
        if ((mask & (1u << z)) && isfinite(vals[z])) {
            sum += vals[z];
            n++;
        }
    }
    return n > 0 ? sum / (float)n : NAN;
}

#endif
