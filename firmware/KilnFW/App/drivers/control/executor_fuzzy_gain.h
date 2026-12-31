#pragma once
/* RULEHDR: the fuzzy gain step of one control tick, shared by pid_fuzzy_prepare_gains() (the firing) and the closed-loop tests. Pure and inline: no executor state. */
#include <stdint.h>
#include "pid.h"
#include "pid_fuzzy.h"

/* The gains for this tick: the fuzzy-adjusted kp/ki/kd of base_cfg (strength_pct 0 = bit-exact base gains) written into *out_cfg (everything else in *out_cfg is the caller's), with
 * hazard 3's bump transfer: the integral is rescaled for the new Ki via pid.c's own pid_rescale_integral_for_new_ki() (a *prev_effective_ki of 0 on a cold start, mode change or
 * reseed makes that a no-op: pid_reset()/pid_seed_bumpless() already gave the integral its starting value), and *prev_effective_ki becomes the new Ki. */
static inline void exec_fuzzy_apply_gains(pid_state_t *state, const pid_cfg_t *base_cfg, float error_c, float error_rate_c_per_s, float error_band_c, float rate_band_c_per_s,
                                          uint8_t strength_pct, float *prev_effective_ki, pid_cfg_t *out_cfg)
{
    float adj_kp = base_cfg->kp, adj_ki = base_cfg->ki, adj_kd = base_cfg->kd;
    pid_fuzzy_adjust(error_c, error_rate_c_per_s, error_band_c, rate_band_c_per_s, base_cfg->kp, base_cfg->ki, base_cfg->kd, strength_pct, &adj_kp, &adj_ki, &adj_kd);
    pid_rescale_integral_for_new_ki(state, *prev_effective_ki, adj_ki);
    *prev_effective_ki = adj_ki;
    out_cfg->kp = adj_kp;
    out_cfg->ki = adj_ki;
    out_cfg->kd = adj_kd;
}
