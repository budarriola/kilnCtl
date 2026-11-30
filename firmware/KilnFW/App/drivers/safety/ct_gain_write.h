#ifndef CT_GAIN_WRITE_H
#define CT_GAIN_WRITE_H

/* The one place a CT gain (k_ct) plus zero_counts is written to the Pico (manual ct_cal endpoint, guided CT cal).
 * i_normal_a (0x031A+zone) is amps = volts / k_ct, so a new scale makes every committed normal current for a
 * zone on that channel stale. This wrapper appends the rescaled i_normal_a rows (k_old/k_new, from the committed
 * Pico rows) to the same stage + COMMIT transaction, so the Pico never holds a new k_ct with the old amps. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "safety_link.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ch < SAFETY_CT_CAL_CHANNELS. commit=false stages only (the rescaled amps ride along). Returns
 * safety_cfg_write_apply_pairs()'s result; reason_out is filled on failure. */
/* k_old_pico: the Pico's own committed k_ct when the caller just read it (the value shown as "old"); the rescale uses
 * it. <= 0 or non-finite falls back to the ESP store's cached copy. */
bool ct_gain_write_apply(SafetyLinkClass *link, uint8_t ch, float k_new, uint16_t zero_counts, bool commit,
                         float k_old_pico, char *reason_out, size_t reason_cap);

#ifdef __cplusplus
}
#endif
#endif
