/* E3i parity (docs/AUTOTUNE_ALL_ZONES_PLAN.md): the scripted plant and the pinned Kp / Ti / duty sequence shared by
 * test_sim_firing_eval.c (a real sfe_run session, SFE_BOOT_ADAPT_DEC, on a one-zone legacy plant of these constants) and
 * test_profile_executor_prestart.c (the real executor tick, bootstrap zone of an autotune run, on the same first-order
 * plant with the same reading quantisation). The two executables cannot link together (each defines s_exec); the golden
 * values are the sfe session's output (regenerate with KILN_ATP_PRINT=1 on test_sim_firing_eval).
 * One zone, a 2400 s ramp of 0.02 C/s from 25 C (then a hold), no relay lag, no quantisation, FF/coupling off. */
#ifndef AT_BP_PARITY_H
#define AT_BP_PARITY_H

#define ATP_TICKS       3000
#define ATP_RAMP_TICKS  2400
#define ATP_T0_C        20.0f    /* = ambient: a session starts its plant there */
#define ATP_RATE_C_S    0.02f
#define ATP_K1          0.2f     /* C/s at full duty */
#define ATP_LOSS        0.0003f  /* 1/s toward ambient */
#define ATP_AMBIENT_C   20.0f
#define ATP_MAX_TEMP_C  1300.0f
#define ATP_EVERY       60
#define ATP_TC_STEP_C   0.0078125f /* the sfe session reads through sim_max31856_quantize_tc: 32 LSB of 1/4096 C */
/* Kp and Ti are exact (the same module decides them). The duty differs by at most ~2.4e-4: sfe_run re-seeds at the end of
 * its tick (that tick's setpoint and reading), the executor at the start of the next one (the new reading), a one-tick
 * input phase in the bumpless solve. 3e-3 keeps a changed unwind fraction (about 2e-2 here) or cap visible. */
#define ATP_DUTY_TOL    3e-3f
#define ATP_NS          (ATP_TICKS / ATP_EVERY)

static inline float atp_plant_step(float t_c, int relay_on)
{
    return t_c + ATP_K1 * (relay_on ? 1.0f : 0.0f) - ATP_LOSS * (t_c - ATP_AMBIENT_C);
}

/* Sampled at tick k = ATP_EVERY * (i + 1) - 1, after that tick's control: the gains in force (kp, ti = kp / ki) and the
 * commanded duty. */
#include "at_bp_parity_golden.h"

#endif
