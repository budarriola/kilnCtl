// E3i (docs/AUTOTUNE_ALL_ZONES_PLAN.md): the one place the production bootstrap PI (autotune_boot_pi.c) is applied to a
// zone_runtime_t. Both the executor PID tick (profile_executor_at_boot_pi.c) and the S3 evaluator (sim_firing_eval.c) call
// these, so the gain apply, the bumpless re-seed and the ramp-to-hold unwind are one body. Pure apart from
// seed_bumpless_with_ff() (profile_executor_feedforward.c). No zones_config_set_* here, by design: the gains are RAM only.
#ifndef AUTOTUNE_BOOT_PI_WIRE_H
#define AUTOTUNE_BOOT_PI_WIRE_H

#include "autotune_boot_pi.h"
#include "profile_executor_internal.h"

/* One accounting tick (reading q, the applied relay state, the commanded duty). On BOOT_PI_R_GAINS the zone's kp and
 * ki (= kp / ti) are replaced and the PID is re-seeded bumpless at z->duty. Returns the BOOT_PI_R_* bits. */
unsigned at_bp_wire_tick(boot_pi_t *bp, zone_runtime_t *z, uint8_t zi, float q, bool relay_on, float duty, bool bad,
                         float dt_s, float ambient_c);

/* Ramp-to-hold: take boot_pi_unwind() out of the integral (floor 0, as pid.c's own floor). */
void at_bp_wire_unwind(const boot_pi_t *bp, zone_runtime_t *z, float rate_c_per_s);

#endif
