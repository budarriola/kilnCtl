# PID control, feed-forward and thermal guards: how it works

Short reference written from the code (2026-12-17). Source: `firmware/KilnFW/App/drivers/control/`
(`pid.c`, `pid_range_model.h`, `profile_executor_feedforward.c`, `autotune_boot_pi.c/.h`,
`profile_executor_at_boot_pi.c`, `thermal_guard.c/.h`) and `drivers/persist/zone_loss_model.h`.
Plans and measurements: `docs/AUTOTUNE_ALL_ZONES_PLAN.md`. Known limits: `docs/KNOWN_ISSUES.md` (AUZ-01).

## Per-zone PID and the derived range
- One PID per zone (`pid.c`, pure, host-tested). The executor tick sums P + I + D with the feed-forward `u_ff` as an
  input and clamps the sum; feed-forward is never a bypass. Heat still goes through `heater_output`, the load cap,
  the guards and `relay_authority_zone_blocked()`.
- The functional range (`pid_range_c`): outside it the output is full on or full off, inside it the PID blends.
  With an identified model it is derived, not typed: `range = max(25 C, 2 k' (1 - u) (Lff - window/2))` with
  `k' = K/tau`, `u` = the feed-forward hold duty at the setpoint, `Lff` = the stored FF dead time (measured L plus one
  heater window), `window` = the zone's heater window (`pid_range_from_model`, one definition for the autotune result
  and the executor; 25 C floor, 2500 C ceiling, invalid model keeps the floor).
- Anti-windup: conditional integration; the integral is frozen or bounded, never silently cleared.

## Feed-forward and the loss model
- `u_ff = (T_sp - T_amb)/K + (dT_sp/dt) tau/K`: the first term holds the setpoint against losses, the second climbs at
  the commanded rate. A zone with no valid model (K, tau, L all finite and > 0) gets no feed-forward
  (`zone_load_model`). Feed-forward and coupling are off for an executor autotune run.
- Loss model (`zone_loss_model.h`, set by all-zones autotune; sources NONE, CHECKPOINT, DWELL):
  `u_hold(T) = alpha (T - T_amb) + beta (T_K^4 - T_amb_K^4)` and `K(T) = (T - T_amb)/u_hold(T)`, so the hold duty
  tracks the radiative loss at high temperature. With source NONE the single `K` is used.

## Bootstrap PI (all-zones autotune bring-up)
A zone without identified gains starts on `autotune_boot_pi` (pure per-zone state):
- Start: `Kp = 1/(0.04 span)`, integral range 10 span, `Ti` 3600 s.
- k' (C/s per unit duty): 60 s blocks, a slope over the last 5 blocks (300 s) divided by the mean relay duty, every 5th
  block, until the reading is 100 C above ambient. Saturated (mean duty >= 0.98) or locked blocks are not used.
- Then `Kp = min(Kp_d, 1/(450 k'))` (floor `Kp_d/30`, one step up at most 1.5x), `Ti = 3600 min(1, 0.15/k')`, floor 600 s.
- Cold cap: duty <= 0.17 while no k' exists.
- F1, `l_meas_s` (measurement only, no control effect): time from the zone's own first relay-on to the first 1 C rise;
  0 until seen; reported in the status (`az_l_meas_s`) and the result. Not a pure dead time. A relay-on throttle was tried
  and dropped (big-kiln cost, AUZ-01).

## Ramp-to-hold unwind
At every ramp-to-hold change the bootstrap integral drops by `0.3 r/k'` (`boot_pi_unwind`, `at_bp_wire_unwind`), unconditionally, so the rate part of the ramp duty does not overshoot the hold. A variant that skipped it while a zone was behind the arrival band (E3z-F2c) removed false guard-1 aborts but cost over-fire, unsoaked runs or g2 trips, and was not landed. Known limit: with no ramp feed-forward the slow integral recovers only about 0.001 duty/min after the unwind, so underpowered or aged-element kilns can get false g1 aborts after a ramp end (KNOWN_ISSUES AUZ-02).

## F3 integral freeze during the arrival wait
While the dwell-arrival wait holds the schedule (not an autotune run, never the ramp lock) and the error is positive,
the integral is frozen (not cleared), but only while the gap is closing: 60 s low-passed closing rate (measurement rise
minus setpoint rate) >= 1.5 x need to engage, held until it falls below 1.25 x need, with
`need = max(floor, error/60 min)` and `floor` = the zone guard's slow-climb requirement
(`thermal_guard_climb_floor_rate_c_per_min()`, 0.5 C/min when unset). So the freeze never makes a zone climb slower than
guard 1 demands. A stalled or slowly closing gap keeps integrating.

## Ramp lock
Multi-zone ramps are governed by the slowest zone: the shared setpoint does not advance while a not-faulted zone is
more than `PROFILE_EXECUTOR_RAMP_LOCK_BAND_C` (25 C) behind. A zone's own per-zone setpoint (witness trim) is compared as
`min(shared, own)`; a positive trim never holds the lock. The lock is never part of the F3 freeze.

## Thermal guards (`thermal_guard.c`, pure, latching until cleared)
Defaults in `thermal_guard.c`; the executor owns the per-zone state and acts on the verdict.
- g1 heating failed / no progress: heat commanded (duty >= 0.5) and the zone more than 3 C below setpoint but rising too
  slowly over a 300 s window (climb floor: sanity rate, 0.5 C/min unset). Arrival band and a climbing-branch window floor
  (120..900 s) avoid false trips on healthy dwells.
  - Relief A (owner 2026-12-15): a window whose minimum commanded duty is >= 0.6 (was 0.95, E3z-G2b) and whose average
    climb is >= 0.2 C/min does not trip. Relief C: with stretch on, duty >= 0.95, reading >= 900 C and lock, stretch or
    arrival wait active, the floor is 0.15 C/min (EA C7).
- g2 wrong direction: falling faster than 1 C/min over 120 s while heating is expected. While the schedule ramps
  (`g2_ramp_defer`) its second window defers for a zone more than the arrival band below setpoint (g1 owns it).
- g3 runaway with heat off: after a 120 s settle, a rise over 1 C/min or 20 C above the off-time reading (welded relay,
  shorted SSR).
- g4 drift at setpoint: more than 25 C (hysteresis, widened by the ramp-lock band plus offset in the executor) from
  setpoint for 600 s.
- g8 cross-zone plausibility: shipped disabled (`cross_zone_max_delta_c` = 0); the threshold is meant to come from a
  measured coupling matrix.
- g5, g6, g7 (limits, sensor validity, frozen sensor) and g9 (executor liveness, in `profile_executor.c`) are outside this
  note. The Pico's S-guards in SaftyFW are independent of all of the above.
