// sim_autotune_fake_exec -- E3j of docs/AUTOTUNE_ALL_ZONES.md: a host-only FAKE executor behind the E3g/E3h
// autotune API of profile_executor.h (profile_executor_at_hold_now / _end_hold / _set_rate / _snapshot /
// _stop_for_handover / _board_lock), driven over the E3c stepwise S3 session (sfe_open/step/hold_now/end_hold/set_rate/
// close). The control loop is the real pid.c, heater_output.c, ramp_assist and thermal-guard inputs that sim_firing_eval.c
// already runs; the bootstrap gains come from sfe_bootstrap_apply (autotune_boot_pi since E3e). The stub executor in
// autotune_engine_host_stubs.h keeps serving the prestart test; this file defines the real at_* symbol names, so link it
// only into executables that do not define them.
//
// Refusal semantics match the real executor: every call is refused unless an autotune run is active (fx_open, until
// profile_executor_at_board_lock_set(false)); hold_now refuses t_c above the driving zones' max_temp; set_rate refuses
// above max_ramp; stop_for_handover accepts RUNNING and DONE (IDLE no-op), refuses FAULTED/PAUSED and never clears a
// fault. Lock rule (E3h header): no at_* call while the engine lock is held; the fake counts violations from the stub
// semaphore depth (g_test_stub_lock_depth) in fx_lock_violations().
#ifndef SIM_AUTOTUNE_FAKE_EXEC_H
#define SIM_AUTOTUNE_FAKE_EXEC_H

#include <stdbool.h>
#include <stdint.h>

#include "sim_firing_eval.h"
#include "../drivers/control/thermal_guard.h"
#include "../drivers/control/profile_executor.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Starts a run (cfg is copied; cfg->trace is chained). Sets the board lock. False on a bad cfg or while a run is open. */
bool fx_open(const sfe_cfg_t *cfg, sfe_result_t *out, float max_temp_c, float max_ramp_c_per_hr);
/* One executor tick (what the engine's task would wait for). True while RUNNING after the tick. */
bool fx_tick(void);
/* Frees the session and clears the board lock. */
void fx_close(void);
/* Test hooks: a run-level fault / an operator-or-safety pause (state only; neither is cleared by the API under test). */
void fx_inject_fault(int zone);
extern const char *fx_fault_text; /* NULL = the default fault_reason */
void fx_inject_pause(void);
/* ATWIN: the zones' heater timing the fake executor's firing simulation uses (0 window = the 60 s / 10 s / 2 s default). Production keeps the configured minimum on-time whatever the window. */
void fx_set_heater(uint32_t window_ms, uint32_t min_on_ms);
/* E3m: the element of `zone` delivers `fraction` of its power from now on (0 = dead); sfe_inject_element_weak on the open session. */
bool fx_inject_element_weak(int zone, float fraction);
bool fx_inject_tc_detached(int zone, float coupling); /* E3r: the zone's thermocouple comes out of place (coupling 0 = out, 0.3-0.5 = partly displaced) */
float fx_true_element_c(int zone);                   /* E3r: the zone's TRUE element temperature (NaN without a session) */
typedef void (*fx_g3_hook_fn)(thermal_guard_input_t *gin, uint8_t zi, bool relay_on, float dt_s);
extern fx_g3_hook_fn fx_g3_hook; /* atrelayct: guard 3 CT evidence model for the relay phase (NULL = none) */
float fx_zone_duty(int zone);
bool fx_zone_held_off(int zone); /* ATWIN: the open session's zone has a duty its window cannot render (relay_held_off) */
float fx_true_sensor_c(int zone); /* kilnmodel 5b: the open session's plant sensor node of a zone, NaN when no session is open */
bool fx_gap_plant(sim_kiln_state_t **st, sim_kiln_cfg_t **cfg); /* E3o: the plant copied at the hand-over (false until one happened) */
bool fx_relays_off(void);          /* true once the run is stopped / done / not open */
void fx_set_aux_mask(uint8_t mask); /* E3q: what profile_executor_aux_claim_mask() returns (default 0) */
int  fx_lock_violations(void);     /* at_* calls made while g_test_stub_lock_depth > 0 */
void fx_reset_lock_violations(void); /* the count survives fx_close / fx_open; reset it explicitly */
const sfe_result_t *fx_result(void);
/* E3k: the template profile_executor_run_autotune() builds its session from (plant, heater, fidelity switches, trace). Segments,
 * zones and the bootstrap come from the profile and cfg the engine hands over. fx_last_cfg()/fx_last_prof() are what the engine passed. */
void fx_set_template(const sfe_cfg_t *tmpl, float max_temp_c, float max_ramp_c_per_hr);
/* Optional (tube study): rewrites the reading the engine's snapshot carries for zone z (NULL = the executor's own reading). */
typedef float (*fx_snap_reading_hook_t)(int zone, float reading_c);
extern fx_snap_reading_hook_t g_fx_snap_reading_hook;
/* Optional (tube study, tcdrop): called last on every snapshot the engine takes, may rewrite readings and set reading_valid / reading_held. */
typedef void (*fx_snap_post_hook_t)(profile_exec_at_snapshot_t *snap);
extern fx_snap_post_hook_t g_fx_snap_post_hook;
const profile_exec_at_cfg_t *fx_last_cfg(void);
const profile_t *fx_last_prof(void);
int fx_halt_calls(void);
int fx_cur_seg(void);

#ifdef __cplusplus
}
#endif
#endif
