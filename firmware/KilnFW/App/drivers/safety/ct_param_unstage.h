#ifndef CT_PARAM_UNSTAGE_H
#define CT_PARAM_UNSTAGE_H

/* Back out staged-but-uncommitted Pico params (the link has no "discard staged" command): each listed id is
 * re-staged to its committed value, or to a fallback when the Pico never committed one. Used by the current sweep and
 * by CT setup for map 0x0106+c, zone_ct_channel 0x0320+z, k_ct, zero, i_normal. */

#include <stddef.h>
#include <stdint.h>

#include "kilnlink/kilnlink_param_value.h"
#include "safety_link.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t param_id;
    uint8_t type;                   /* KILNLINK_PARAM_TYPE_* */
    kilnlink_param_value_t fallback; /* used when the id has no committed value */
    uint8_t u8_limit;               /* type U8 only: committed value must be < limit to be trusted (0 = any) */
} ct_param_unstage_item_t;

/* Attempts EVERY item even after a failure. Returns the number of items whose SET_PARAM failed (0 = all backed out). */
size_t ct_param_unstage(SafetyLinkClass *link, const ct_param_unstage_item_t *items, size_t n);

/* Same, and *no_row_out (may be NULL) receives how many items had NO committed value (the fallback was staged
 * instead): the Pico has no "unset" write, so for those the staged edit may stay staged and be committed by the next
 * COMMIT_CONFIG from any writer. */
size_t ct_param_unstage_ex(SafetyLinkClass *link, const ct_param_unstage_item_t *items, size_t n, size_t *no_row_out);

#ifdef __cplusplus
}
#endif
#endif
