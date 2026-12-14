// witness_learn -- pure learned-offset update rule (docs/WITNESS_CONE_PLAN.md sec 7.1).
//
// No state, no I/O, no allocation. The caller owns L_z, L_z0 (value at run start), n_z and the
// undo value; this computes one step from L_z0, never from the current L_z, so repeated identical
// applies cannot walk the offset.
#ifndef WITNESS_LEARN_H
#define WITNESS_LEARN_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float l_z0;          // L_z at run start
    float l_cur;         // L_z now (may differ from the step result after an earlier apply this firing)
    float d;             // learning target D of the latest observation (sec 4.3)
    bool ramp_time;      // the latest observation was taken while not dwelling
    bool learn_big;      // user confirmed passing the soft limits
    bool first_update;   // first update of this zone this firing (n_z counts once per firing)
    int n_z;             // observation count before this update
} witness_learn_in_t;

typedef struct {
    float l_new;         // new L_z (equals l_cur when nothing changes)
    bool changed;        // l_new != l_cur: persist and log
    bool exceeds_soft;   // the unlimited step (within the hard limit) passes a soft limit: ask for the confirm
    bool far;            // |D - L_z| > 15 C and n_z >= 2: the big-step confirm defaults to No
    float undo_value;    // value to restore on Undo (l_cur before the change); valid when changed
    int n_new;           // n_z after this update
} witness_learn_out_t;

// Sec 7.1 update: L_z = L_z0 + clamp(D - L_z0). Soft: |step| <= 3 C (1.5 C ramp-time) and
// |L_z| <= 25 C unless learn_big; hard: |L_z| <= 50 C always.
void witness_learn_step(const witness_learn_in_t *in, witness_learn_out_t *out);

#ifdef __cplusplus
}
#endif
#endif
