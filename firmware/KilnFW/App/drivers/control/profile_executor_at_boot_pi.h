/* E3i (AUTOTUNE_ALL_ZONES.md): executor wiring of the production bootstrap PI (autotune_boot_pi.c) for an
 * autotune run's bootstrap zones. Everything here is gated on s_exec.at_bp[zi].enabled, which is false for every zone of
 * every normal run (profile_executor_run.c clears it at each start), so a normal profile run never reaches the module.
 * The hooks are small noinline functions so the PID-tick edits stay one line each and the stack cost is one frame.
 * RAM only: no zones_config_set_* anywhere on this path (the gains live in z->pid_cfg and s_exec.at_zone[]). */
#ifndef PROFILE_EXECUTOR_AT_BOOT_PI_H
#define PROFILE_EXECUTOR_AT_BOOT_PI_H

#include "profile_executor_internal.h"

/* The control tick nominal period handed to the module, never the measured tick dt (L5: a stretched or late tick must
 * not move the 60 s block boundaries off the plan's numbers). */
#define AT_BP_NOMINAL_DT_S ((float)PROFILE_EXECUTOR_TICK_MS / 1000.0f)

/* Start check (locked, before any claim): every bootstrap zone of the run needs a valid max temperature and start gain.
 * Returns false and fills err when boot_pi_init would refuse. ambient_c as the run will use it. */
bool at_bp_start_check(const profile_exec_at_cfg_t *cfg, uint32_t zone_mask, float ambient_c, char *err, size_t err_cap);
/* Start (locked, after s_exec.ambient_c is set): clears every zone's state, then inits the bootstrap zones. */
void at_bp_run_init(const profile_exec_at_cfg_t *cfg, uint32_t zone_mask);
/* Pass 1 of executor_task_entry(), per PID / PID_FUZZY zone, before the control-mode switch (so before pid_fuzzy_prepare_gains()): pairs THIS tick's reading with the previous tick's applied
 * relay state and commanded duty (the sample the S3 evaluator takes after its plant step), feeds the module (block
 * accumulation, k', new gains + bumpless re-seed), then applies the ramp-to-hold unwind edge. measured_dt_s is the
 * tick's measured dt and is deliberately NOT used: the module always gets AT_BP_NOMINAL_DT_S (L5). */
void at_bp_pre_tick(zone_runtime_t *z, uint8_t zi, bool sensor_ok, float measured_dt_s);
/* After pid_update_terms(): the cold cap (duty itself for a non-bootstrap zone or once k' is known). */
float at_bp_cap_duty(uint8_t zi, float duty);
/* First-heat limit within a heater window: duty capped so the window cannot overspend the on-seconds budget (identity otherwise). */
float at_bp_window_cap(uint8_t zi, float duty, uint32_t window_ms, uint32_t min_on_ms);

#endif
