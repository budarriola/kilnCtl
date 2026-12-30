#ifndef CT_GAIN_WRITE_H
#define CT_GAIN_WRITE_H

/* The one place a CT gain (k_ct) plus zero_counts is written to the Pico (manual ct_cal endpoint, guided CT cal).
 * i_normal_a (0x031A+zone) is amps = volts / k_ct, so a new scale makes every committed normal current for a
 * zone on that channel stale. This wrapper appends the rescaled i_normal_a rows (k_old/k_new, from the committed
 * Pico rows) to the same stage + COMMIT transaction, so the Pico never holds a new k_ct with the old amps. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "safety_cfg_write.h"
#include "safety_link.h"

#define CT_GAIN_WRITE_ZONES 8u /* == CGCG_ZONES (asserted in the .c) */

#ifdef __cplusplus
extern "C" {
#endif

/* ch < SAFETY_CT_CAL_CHANNELS. commit=false stages only (the rescaled amps ride along). Returns
 * safety_cfg_write_apply_pairs()'s result; reason_out is filled on failure. */
/* k_old_pico: the Pico's own committed k_ct when the caller just read it (the value shown as "old"); the rescale uses
 * it. <= 0 or non-finite falls back to the ESP store's cached copy. */
bool ct_gain_write_apply(SafetyLinkClass *link, uint8_t ch, float k_new, uint16_t zero_counts, bool commit,
                         float k_old_pico, char *reason_out, size_t reason_cap);

/* Pure pair builder. old_zone_ct/new_zone_ct: effective CT channel per zone (CT_GAIN_WRITE_ZONES entries, 0xFF = none). Emits k_ct[ch],
 * zero[ch], then a rescaled i_normal (k_old/k_new) only for zones whose old AND new channel are both `ch` and whose
 * committed i_normal is valid (> 0); a zone whose channel moved gets none (the Pico clears i_normal on a channel
 * change). k_old <= 0 skips the rescale. Returns false when `cap` is too small or an argument is NULL. */
bool ct_gain_write_build_pairs(uint8_t ch, float k_new, uint16_t zero_counts, float k_old, const uint8_t old_zone_ct[CT_GAIN_WRITE_ZONES],
                               const uint8_t new_zone_ct[CT_GAIN_WRITE_ZONES], safety_cfg_post_pair_t *pairs, size_t cap, size_t *n_out);

#ifdef __cplusplus
}
#endif
#endif
