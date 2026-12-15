// E3i: see autotune_boot_pi_wire.h.
#include "autotune_boot_pi_wire.h"

unsigned at_bp_wire_tick(boot_pi_t *bp, zone_runtime_t *z, uint8_t zi, float q, bool relay_on, float duty, bool bad,
                         float dt_s, float ambient_c)
{
    const unsigned r = boot_pi_tick(bp, q, relay_on, duty, bad, dt_s, ambient_c);
    if (r & BOOT_PI_R_GAINS) {
        z->pid_cfg.kp = bp->kp;
        z->pid_cfg.ki = bp->kp / bp->ti;
        seed_bumpless_with_ff(z, zi, z->duty);
    }
    return r;
}

void at_bp_wire_unwind(const boot_pi_t *bp, zone_runtime_t *z, float rate_c_per_s)
{
    if (!(bp->k_est > 0.0f) || !(z->pid_cfg.ki > 0.0f)) return;
    z->pid_state.integral -= boot_pi_unwind(bp, rate_c_per_s, z->pid_cfg.ki);
    if (z->pid_state.integral < 0.0f) z->pid_state.integral = 0.0f;
}
