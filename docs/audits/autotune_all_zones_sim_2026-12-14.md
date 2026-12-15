# Autotune all zones: S4 A/B simulation gate (2026-12-14, fix round)

Source: `firmware/KilnFW/App/test/sim_autotune_ab.c` (host test `sim_autotune_ab`, 112th executable), `check_sim_autotune_ab.ps1` (5-scenario subset, baseline `test/baselines/sim_autotune_ab_check.txt`). Plan: `docs/AUTOTUNE_ALL_ZONES_PLAN.md` section 7.4 and "S4 result". Host simulation only.

## What is run

Each preset is fired per seed through `sfe_run` (real `pid.c`, `heater_output.c`, `zone_coupling_solve.c`, `profile_executor_feedforward.c`, real `thermal_guard.c` every tick on every zone), `sfe_profile_standard`, ramp lock band 25 C, final hold 3600 s, peak `min(1000, max(650, 0.95 t_star))`, no CT supply (owner decision 10; CT reported alongside).

| arm | what |
|---|---|
| ORACLE | gains and FF from simulation truth on the firing plant (TL common-mode rule `kp_i = w_i Ku/2.2`, `Ti = 2.2 Tu`, no window delay on the ultimate point) |
| ORACLE+1%K | ORACLE with per-zone K noise (1 % sigma, same seeds): the reference the allowance is taken from |
| M1 | the S2a run (T_test from the fired zone, (b') detector, dwell, relay on the mean, matched ultimate point via `aaz_fopdt_at_w` + `aaz_ultimate_point`, not `ku_c_df`) |
| ORACLE-B | M1 plus exact G_sec (one arm, no M1+B); closes decision 4's gate |
| BOOT | bootstrap PI only; M2 and ORACLE-SIMC informational |

Rules in both arms (coordinator rulings 2026-12-14): `pid_range_c = max(25, 2 k' (1 - u_hold(peak)) (L + window/2))` per zone (ORACLE from truth, M1 from the identified model); FF dead time = matched L + one window (60 s) for M1 and transport + 60 s for ORACLE; window delay 0 s on the T_test gains (30 s only for checkpoint gains); no tau guard.

## Gate metrics

Overshoot = worst zone, smoothed (300 s EMA of the reading) error peak over the WHOLE hold, worst of the checkpoint and final hold. Spread = spread of the per-zone MEAN error over the second half of the final hold. Reach = every zone within 2 C of the peak at SOME tick. The old metrics (raw max error in the first 1200 s, instantaneous spread, all zones at the same tick) are printed as info lines and stored as CSV columns. Allowance (per scenario, s = largest seed sd of the arms involved): overshoot and spread <= worse of ORACLE and ORACLE+1%K + max(0.5 C, s); ramp RMS and relay cycles <= worse of the two + 10 %; reach misses and guard trips: fail only when M1 has more seeds than ORACLE with two-sided Fisher exact p < 0.05. NA is a FAIL. The control-win check stays against exact ORACLE.

## Result (no CT, TL rule; exit 1)

5 seeds: 25 pass, 1 fail. 20 seeds: 24 pass, 2 fail (reach is judged by the same Fisher exact rule as the guards, coordinator ruling). Per-preset mean over / spread (C):

| preset | ORACLE over/spread | ORACLE+1%K | M1 | ORACLE-B | BOOT (reach) | 5 seeds | 20 seeds |
|---|---|---|---|---|---|---|---|
| big_uncoupled | 5.16/0.00 | 6.41/0.45 | 5.97/0.24 | 5.85/0.25 | 7.12/0.00 (0.50) | PASS | PASS |
| big_uneven_power70 | 4.08/0.46 | 4.32/0.40 | 3.73/0.66 | 4.02/0.60 | 8.46/11.49 (0.00) | PASS | FAIL guard-trip seeds 11 vs 4 Fisher p=0.048 |
| big_top_loss_x1p5 | 6.30/1.28 | 6.26/1.30 | 5.97/1.37 | 6.66/1.77 | 7.11/12.46 (0.00) | PASS | PASS |
| big_dead_time_x2 | 5.70/0.73 | 5.79/0.77 | 5.30/0.76 | 5.15/0.76 | 7.20/1.29 (0.35) | PASS | PASS |
| big_underpowered_top | 3.77/0.48 | 4.39/0.39 | 3.91/0.65 | 4.08/0.61 | 8.58/11.50 (0.00) | PASS | PASS |
| big_coupling_strong | 5.16/0.00 | 6.25/0.53 | 6.13/0.35 | 6.02/0.41 | 7.12/0.00 (0.50) | PASS | PASS |
| big_coupling_vstrong | 5.16/0.00 | 5.83/0.46 | 5.53/0.17 | 5.58/0.33 | 7.12/0.00 (0.50) | PASS | PASS |
| asym_unc_power70 | 3.16/0.50 | 3.34/0.51 | 3.03/0.61 | 2.82/0.63 | 7.01/11.50 (0.00) | PASS | PASS |
| asym_unc_toploss | 6.12/1.05 | 5.48/0.94 | 5.94/1.50 | 6.06/1.53 | 7.12/12.36 (0.00) | PASS | PASS |
| size_20min_1z | 1.71/0.00 | 1.89/0.00 | 1.14/0.00 | 1.45/0.00 | 0.22/0.00 (1.00) | PASS | PASS |
| small_tau15 | 8.13/0.00 | 8.33/0.00 | 5.96/0.00 | 6.16/0.00 | 1.18/0.00 (1.00) | PASS | PASS |
| small_tau15_b20 | 6.87/0.00 | 6.71/0.00 | 10.12/0.00 | 10.32/0.00 | 1.26/0.00 (1.00) | FAIL | FAIL rms 28.42>28.39 |
| small_tau30_b50 | 2.93/0.00 | 2.95/0.10 | 1.80/0.07 | 2.00/0.07 | 0.99/0.00 (1.00) | PASS | PASS |
| small_tau30_pwr0p7 | 1.22/0.00 | 1.29/0.10 | 2.18/0.05 | 2.03/0.05 | -0.88/0.00 (0.90) | PASS | PASS |
| small_tau30_pwr1p5 | 14.89/0.00 | 14.19/0.10 | 13.44/0.11 | 13.42/0.13 | 12.43/0.00 (1.00) | PASS | PASS |
| small_tau60_pwr0p7 | 0.74/0.00 | 0.79/0.08 | 1.75/0.10 | 1.74/0.13 | -0.60/0.00 (0.90) | PASS | PASS |
| small_tau60_pwr1p5 | 5.36/0.00 | 5.62/0.17 | 5.28/0.17 | 5.47/0.11 | 4.72/0.00 (1.00) | PASS | PASS |
| size_90min_3z | 2.18/0.00 | 2.24/0.06 | 1.58/0.05 | 1.60/0.07 | 6.19/0.00 (1.00) | PASS | PASS |
| size_3h_3z | 5.14/0.00 | 6.52/0.56 | 6.24/0.33 | 6.09/0.35 | 7.13/0.00 (0.50) | PASS | PASS |
| size_3h_3z_b20 | 0.49/0.00 | 0.52/0.07 | 0.67/0.04 | 0.57/0.06 | 7.81/0.00 (0.00) | PASS | PASS |
| size_3h_3z_pwr0p7 | 2.40/0.00 | 2.46/0.08 | 2.87/0.02 | 2.97/0.04 | 9.29/0.00 (0.00) | PASS | PASS |
| size_6h_3z | 4.85/0.00 | 5.47/0.63 | 5.19/0.42 | 5.18/0.47 | 11.87/0.00 (0.00) | PASS | PASS |
| hold_0p86 | 2.20/0.00 | 2.24/0.09 | 2.48/0.02 | 2.57/0.03 | 9.58/0.00 (0.00) | PASS | PASS |
| hold_1p10 | 2.59/0.00 | 2.64/0.12 | 2.83/0.04 | 2.75/0.04 | 3.84/0.00 (0.00) | PASS | PASS |
| hold_1p20 | 1.64/0.00 | 1.66/0.15 | 1.82/0.13 | 1.61/0.07 | 0.81/0.00 (0.00) | PASS | PASS |
| hold_1p10_6h | -2.98/0.00 | -2.94/0.02 | -2.61/0.05 | -2.46/0.06 | -14.35/0.00 (0.00) | PASS | PASS |

## Remaining failures

- 20 seeds: big_uneven_power70 (guard trips 11 vs 4 seeds, Fisher p = 0.048, metrics pass; left as is, pending the investigation of whether guard 2 trips at hold entry are a sim-plant artefact) and small_tau15_b20 (ramp RMS 28.42 vs limit 28.39; 3 of 20 seeds end at stage 2, no relay).
- 5 seeds: small_tau15_b20 only (rms 38.8 > 28.7; stage-2 seed).
- The small-kiln reach misses (one seed in 4 presets, ORACLE misses some too) are no longer failures under the Fisher rule.

## Findings

- ORACLE-B does not beat M1 beyond seed spread on any preset: decision 4's build gate is not met, no full coupling mode.
- Own-loop (SIMC) vs common-mode (TL) oracle on the control: over 7.02 vs 5.25 C, spread 0 vs 0 (20 seeds 6.94 vs 5.16): they differ by more than s. They are two different tunings, so agreement is reported, not gated. TL is better in absolute terms; SIMC rule on both arms: 23 pass / 3 fail (5 seeds) against 25 / 1 for TL.
- CT supply (5 seeds): 26 pass, 0 fail.
- Stage-2 seeds (dwell without relay, SIMC fallback; no Ku exists to apply the TL rule): 6 of 130 runs (5 seeds), 18 of 520 (20 seeds); counted, printed.
- Old failures: size_6h_3z (was reach and spread) was ramp dephasing plus the all-zones-same-tick reach rule, not M1; hold_0p86 (was +2.2 C overshoot) was a metric artefact of raw max over PWM ripple.
- Window delay: 0 s adopted; 30 s kept only for checkpoint gains. Tau guard: none (see the bring-up table; the K mix-up was the cause of the ringing).

## Bring-up (checkpoint switch), final-hold p-p (C), 3 seeds, after the secant-K fix

Medians over the 26 presets: BOOT-only 7.2, CP-M1 (gain switch) 8.5, CP-ORACLE 7.6, CP-FF-only (FF update, bootstrap gains kept) 5.1. Worst: BOOT-only 14.2, CP-M1 46.4, CP-ORACLE 14.4, CP-FF-only 363.8. Bootstrap-only is the best overall; the FF-only update is good on the big kilns (p-p 4-6 against 7) but rings badly on the small ones (size_20min_1z 120 C, small_tau15 285 C, small_tau15_b20 364 C, small_tau30_b50 183 C, small_tau30_pwr1p5 222 C): coordinator ruling: bring-up is BOOT-only, no gain switch and no FF update at the checkpoint. The CP variants stay as opt-in info runs (`KILN_SIM_AB_CPRUNS=1`).

## Fidelity round 2026-12-14 (sim gaps closed, guard counts re-measured)

What changed in the instrument (host simulation only, no firmware change). Env toggles keep every row reproducible from one executable: `KILN_SIM_AB_RA` (default 0), `_DWELL` (default 1), `_G4`, `_SENS`, `_R2RATE`, `_G4OFF`.

1. **ramp_assist** (`sfe_cfg_t.ramp_assist`, firmware default on; **S4 gate default OFF**, see below): the evaluator calls the REAL `profile_executor_ramp_assist.c` on `s_exec`: `ramp_assist_zone_lag_tick_ex`, `ramp_assist_stretch_rate_c_per_s` (schedule advances at the slowest lagging zone's achieved rate, not clamped to the commanded rate, as `profile_executor.c`), `ramp_assist_stretch_tick`, `arrival_gate_tick`, `arrival_settle_tick`, `arrival_g1_defer_tick`. Guard inputs from the executor state: `slow_climb_ok`, `g1_defer`, `finish_short`, guard-1 sanity rate not narrowed to a stretch rate. Dwell credit NOT modelled.
2. **Dwell lock** (`sfe_cfg_t.dwell_lock`): the firmware's dwell freeze under the ramp lock is unconditional (`profile_executor.c` dwell timer runs only while `lock_ok || stretched`, independent of `ramp_assist_cfg_enabled()`). RA=0 is now freeze-only + dwell lock (S4 sets it; `sfe_cfg_default` leaves it off so the S3 pins stay bit-identical). Effect on RA=0 counts: M1 34 -> 35 seeds tripped, nothing else moves (table A0 vs A).
3. **Guard-4 band**: the executor's rule (`profile_executor_guard_drift_band_c`: 25 C, lock band + 5 = 30 C while the lock is held or the arrival gate waits). `profile_executor_relay_io.c` cannot be linked, so the two helpers are mirrored and pinned to the firmware test's hand values in `rule_checks()`. Without ramp_assist the lock is derived from the readings against the configured band. No count difference against the old per-zone 20 C test. The guard-2 rewrite on dev (961b84aa4) does not touch these inputs.
4. **Distributed sensor lag** (`sim_plant_cfg_t.sensor_dist_stages`, default 0 = the existing pure delay + tip): N equal first-order lags, first-order-hold discretisation, frequency-response truth follows (`test_sim_kiln.c`: sine phase error 0.002-0.0035 rad, Erlang step check). A zero-order-hold first cut added dt/2 per stage and looked like M1 13/13; fixed.
5. **Gate default RA=1 (changed 2026-12-14, was RA=0) and the saturation rule.** Before the stretch cap, RA=1 at the plan's 300 C/h tripped guard 4 in every arm (table B), so the gate ran RA=0. Since the cap (section "Stretch cap landed" below) the gate runs RA=1, the firmware default; RA=0 is run too and printed as a reported, ungated line by `check_sim_autotune_ab.ps1`; an RA=1 dead-element canary sits next to the RA=0 one. The saturation rule is unchanged: a scenario whose ORACLE trips a guard on more than half of its seeds is INVALID (not PASS) in `verdict()`; `--verdict` exits 2 and `check_sim_autotune_ab.ps1` FAILs. The wide sweep only prints it.
6. **Known gap pinned.** The canary fires the power-limited control at 300 C/h with ramp_assist on and asserts guard 4 (DRIFT) trips on every seed ("KNOWN GAP pinned"); the firmware DRIFT fix will flip that check, which is the cue to change it to `== 0`. The healthy canary itself runs at a 100 C/h second ramp.

20 seeds, 26 presets, seeds tripped out of 520 per arm (g1 / g2 / g3 / g4), mean ramp RMS (C), mean reach. Arms: ORACLE, +1%K, M1, ORACLE-B, BOOT. Rows: before = origin/dev at the start of the round (old guard 2, freeze-only); A0 = RA=0, dev guard-2 fix, no dwell lock; **A = RA=0 + dwell lock (the gate)**; B = RA=1, 300 C/h; C = RA=0, 100 C/h second ramp; D = RA=1, 100 C/h; E = RA=0 + 4-pole sensor lag; F = RA=1 + 4-pole + 100 C/h.

| config | arm | seeds | g1 / g2 / g3 / g4 | RMS | reach | wide-sweep verdict |
|---|---|---|---|---|---|---|
| before | ORACLE | 111 | 20 / 91 / 0 / 0 | 13.93 | 0.967 | 24 pass 2 fail |
| | ORACLE+1%K | 112 | 20 / 92 / 0 / 0 | 13.92 | 0.971 | |
| | M1 | 92 | 19 / 71 / 2 / 0 | 14.04 | 0.958 | |
| | ORACLE-B | 95 | 19 / 74 / 2 / 0 | 14.08 | 0.962 | |
| | BOOT | 431 | 335 / 32 / 64 / 0 | 17.12 | 0.429 | |
| A0 no dwell lock | ORACLE | 33 | 27 / 6 / 0 / 0 | 13.93 | 0.967 | 24 pass 1 fail 1 invalid |
| | ORACLE+1%K | 33 | 28 / 5 / 0 / 0 | 13.92 | 0.971 | |
| | M1 | 34 | 20 / 12 / 2 / 0 | 14.04 | 0.958 | |
| | ORACLE-B | 34 | 20 / 12 / 2 / 0 | 14.08 | 0.962 | |
| | BOOT | 431 | 361 / 6 / 64 / 0 | 17.12 | 0.429 | |
| **A gate (RA=0)** | ORACLE | 33 | 27 / 6 / 0 / 0 | 13.93 | 0.967 | 24 pass 1 fail 1 invalid |
| | ORACLE+1%K | 33 | 28 / 5 / 0 / 0 | 13.92 | 0.971 | |
| | M1 | 35 | 20 / 13 / 2 / 0 | 14.04 | 0.958 | |
| | ORACLE-B | 33 | 20 / 11 / 2 / 0 | 14.08 | 0.960 | |
| | BOOT | 431 | 361 / 6 / 64 / 0 | 17.12 | 0.429 | |
| B RA=1, 300 C/h | ORACLE | 339 | 0 / 1 / 0 / 338 | 19.77 | 1.000 | 9 pass 0 fail 17 invalid |
| | ORACLE+1%K | 311 | 0 / 0 / 0 / 311 | 18.65 | 1.000 | |
| | M1 | 332 | 0 / 0 / 2 / 330 | 18.95 | 0.998 | |
| | ORACLE-B | 331 | 0 / 2 / 2 / 327 | 18.86 | 1.000 | |
| | BOOT | 441 | 37 / 1 / 64 / 339 | 26.99 | 0.817 | |
| C RA=0, 100 C/h | ORACLE | 35 | 35 / 0 / 0 / 0 | 7.05 | 0.971 | 20 pass 4 fail 2 invalid |
| | ORACLE+1%K | 36 | 36 / 0 / 0 / 0 | 7.03 | 0.971 | |
| | M1 | 25 | 21 / 2 / 2 / 0 | 7.22 | 0.971 | |
| | ORACLE-B | 25 | 21 / 2 / 2 / 0 | 7.34 | 0.975 | |
| | BOOT | 128 | 64 / 0 / 64 / 0 | 11.14 | 0.902 | |
| D RA=1, 100 C/h | ORACLE | 59 | 0 / 0 / 0 / 59 | 7.84 | 1.000 | 19 pass 4 fail 3 invalid |
| | ORACLE+1%K | 37 | 0 / 0 / 0 / 37 | 7.69 | 1.000 | |
| | M1 | 45 | 0 / 4 / 2 / 39 | 7.84 | 1.000 | |
| | ORACLE-B | 44 | 0 / 3 / 2 / 39 | 7.94 | 1.000 | |
| | BOOT | 129 | 4 / 1 / 64 / 60 | 12.00 | 1.000 | |
| E RA=0, 4-pole lag | ORACLE | 54 | 20 / 34 / 0 / 0 | 13.07 | 0.973 | 22 pass 1 fail 3 invalid |
| | ORACLE+1%K | 56 | 20 / 36 / 0 / 0 | 13.06 | 0.973 | |
| | M1 | 41 | 20 / 21 / 0 / 0 | 12.89 | 0.971 | |
| | ORACLE-B | 39 | 20 / 19 / 0 / 0 | 12.91 | 0.971 | |
| | BOOT | 448 | 366 / 2 / 80 / 0 | 16.26 | 0.373 | |
| F RA=1, 4-pole, 100 C/h | ORACLE | 62 | 0 / 2 / 0 / 60 | 6.85 | 1.000 | 19 pass 4 fail 3 invalid |
| | ORACLE+1%K | 38 | 0 / 1 / 0 / 37 | 6.75 | 1.000 | |
| | M1 | 53 | 0 / 9 / 0 / 44 | 6.58 | 1.000 | |
| | ORACLE-B | 47 | 0 / 8 / 0 / 39 | 6.66 | 1.000 | |
| | BOOT | 159 | 19 / 0 / 80 / 60 | 14.07 | 0.996 | |

Why "before" differs from A0: the guard-2 rewrite landed on dev between the two measurements (ORACLE guard 2 first trips 91 -> 6). A0 -> A isolates the dwell lock. The A fail is `small_tau15_b20` ramp RMS (28.43 > 28.39); the A invalid is `hold_1p10_6h`. Failures under C/D/F are ramp RMS on big_top_loss_x1p5, big_underpowered_top, asym_unc_toploss (M1 2.7-3.6 C against a tight ORACLE 1.7 C), small_tau15_b20 (C, D) and big_uneven_power70 (F, 1.19 > 1.17); E fails big_dead_time_x2 (over 2.40 > 2.35). Under B the old failures are gone but that is NOT a better M1: guard 4 fires in every arm, so the Fisher test has nothing to compare (17 INVALID scenarios).

### Guard-1 / guard-2 trips: artefact or real

- **big_uneven_power70 guard 2:** artefact of the TEST PROFILE (an unfollowable 300 C/h second ramp), not of the sim. Trips sit in R2/H2 where ORACLE runs at duty 1.0. At 300 C/h, no assist, before the guard-2 rewrite M1 tripped MORE than ORACLE (11 vs 4 seeds, p = 0.048, the old failure); with the rewrite it is M1 4 vs ORACLE 1 (not significant, PASS). "M1 is not the cause" is only shown at 100 C/h: 0 / 0 / 0 / 0 / 0 (ORACLE, +1%K, M1, ORACLE-B, BOOT; table C), with or without assist.
- **hold_1p10_6h guard 1 (20 of 20 in every arm):** with assist OFF the trip is REAL guard behaviour on an under-powered kiln, not a sim artefact: the kiln climbs 0.48-0.50 C/min at full duty at 818-828 C (trips 7.27-7.48 C in 15 min, need 7.50, at 43-45 ks) and guard 1's floor is 0.5 C/min. With assist ON (firmware default) the earlier claim "slow_climb_ok removes it" was wrong in general: slow-climb relief needs duty >= 0.95 AND reading >= 900 C (`THERMAL_GUARD_SLOW_CLIMB_MIN_C`), this kiln trips at 819-893 C, below it. With RA=1 and guard 4 disabled (`KILN_SIM_AB_G4OFF=1`) ORACLE still trips guard 1 at 45.6 ks (7.43 C), lock and stretch active, so the relief does not apply. With the guard-4 on, DRIFT fires first in ramp 1 (duty 1.0 from 900 s, climb 98 C/h against 150 C/h commanded, lag passes 30 C at about 3.6 ks, DRIFT at 4.1-4.3 ks, 20 of 20): real, see the finding below. Scaling the element power x1.09 removes the guard-1 trip altogether, so no preset climbs 0.48 C/min inside the relief domain; the `slow_climb_ok` wiring is therefore pinned by counting (guard fed exactly on the executor's lock / stretch / wait ticks), not by a guard-1 outcome.
- **size_6h_3z (ORACLE and +1%K at 667 s, guard 2, before the rewrite 20 of 20):** model-dependent, UNRESOLVED. It rests on the pure-delay sensor model (58 C reading against a 35 C setpoint at 420 s after a duty-0.83 feedforward kick, then falling 1.16 C/min with heat commanded). With the guard-2 rewrite that first trip is gone and the same ORACLE firings now trip guard 1 in the checkpoint hold H1 (7 of 20 at 300 C/h, 15 of 20 at 100 C/h; M1 0 / 1): the exact-gain PI undershoots to 586 C on the 600 C hold and recovers at 0.36 C/min (5.4 C in 15 min at 14.6 ks, need 7.5). With the 4-pole sensor lag (E) ORACLE trips 0 of 20, but that sensor model is itself unvalidated (bench fixture gone), so neither the old nor the new trip can be called real or artefact.
- **big_uncoupled and the other 300 C/h presets under assist, guard 4:** real, see below.

### Stretch cap landed (2026-12-14, owner "cap the stretch")

Firmware fix for the finding below: the stretch advances at `min(stretch rate, commanded rate)` and, heating only, holds the target at `min over lagging zones (actual + guard 4 lock-widened limit - 2 C)` (28 C by default), never below the current target. A cap at the lock band itself would freeze the stretch (a lagging zone is by definition already more than the band below the target), so the limit is guard 4's. `lag_held_s` gap counting was left alone. RA=1, 300 C/h, 26 presets x 20 seeds, seeds tripped per arm (g1 / g2 / g3 / g4), mean ramp RMS, mean reach:

| arm | before | after |
|---|---|---|
| ORACLE | 339 (0/1/0/338), 19.77, 1.000 | 21 (20/1/0/0), 14.86, 0.979 |
| ORACLE+1%K | 311 (0/0/0/311), 18.65, 1.000 | 20 (20/0/0/0), 14.77, 0.979 |
| M1 | 332 (0/0/2/330), 18.95, 0.998 | 27 (21/4/2/0), 14.89, 0.979 |
| ORACLE-B | 331 (0/2/2/327), 18.86, 1.000 | 27 (20/5/2/0), 14.93, 0.981 |
| BOOT | 441 (37/1/64/339), 26.99, 0.817 | 260 (195/1/64/0), 17.98, 0.694 |

RA=0 (freeze-only, reported ungated) is unchanged by the cap: ORACLE 33, +1%K 33, M1 35, ORACLE-B 33, BOOT 431 seeds tripped, RMS 13.93 / 13.92 / 14.04 / 14.08 / 17.12, reach 0.967 / 0.971 / 0.958 / 0.960 / 0.429 (table A). The remaining BOOT g1 trips at RA=1 (195) are queued for E3. Guard 4 no longer trips (0 of 520 in every arm). The remaining guard-1 trips are `hold_1p10_6h` (20 of 20, under-powered kiln, below). Verdict 25 pass / 0 fail / 1 invalid (was 9 / 0 / 17). The canary pin is now `== 0` DRIFT with an advance assertion (setpoint advanced 2378 C over 37727 stretch s in the 20-seed canary, worst stretch-tick gap 28.0 C), so a freeze cannot pass.

### Finding for the owner (RESOLVED by "Stretch cap landed" above; kept as the original diagnosis)

**Resolved 2026-12-14 by the stretch cap (see "Stretch cap landed"); the text below is the diagnosis as found, and its "separate firmware package / the canary pins the gap" statements are obsolete.** With ramp_assist on (the default) a kiln that cannot follow the commanded rate trips DRIFT (guard 4) in the sim: healthy, exactly-tuned ORACLE on `big_uncoupled` at the plan's 300 C/h (duty 1.0 above 750 C), 20 of 20 seeds, about 600 s after the lag passes 30 C. Mechanism, from the real functions: `ramp_assist_zone_lag_tick_ex` adds to `lag_held_s` only on lagging ticks (a gap under 30 s freezes it instead of counting), so `(actual - lag_start) / lag_held_s` overestimates the achieved rate while the lock flickers (trace: held 54 s of 131 s elapsed, rate 0.204 C/s against 0.084 true); the stretch is not clamped to the commanded rate (0.098 C/s against 0.083 commanded); the rate is an average since lag onset and the climb rate of a power-limited kiln falls, so the setpoint outruns the zone; the lag grows past 25 + 5 C. Freeze-only never trips. Options (owner decisions): clamp the stretch to the commanded rate and count gap time in `lag_held_s`, or widen guard 4 while stretched. This is a separate firmware package; the canary pins the gap.

Instrument checks added: saturation rule (ORACLE trips on > 50 % of seeds = INVALID, synthetic 3-of-5 / 2-of-5 rows), the known-gap pin, slow_climb_ok counting check, ramp_assist liveness (stretch and arrival-wait seconds > 0 in the RA=1 canary firings), guard-input mirrors pinned to the firmware test values, `test_sim_firing_eval` ramp_assist and dwell-lock checks, `test_sim_kiln` lag-chain truth. Known simplifications: the guard sees this tick's setpoint with the lock state decided at the end of the same tick (1 s offset, windows are 120-900 s).

## Negative tests (`tools/negtest.ps1`, all CAUGHT, real tree unchanged)

control win (ORACLE kp /22); matched Ku swapped for describing function; real thermal_guard unlinked; uncoupled twin made coupled; gate constants: rms tightened and loosened, relays, overshoot allowance, spread allowance, reach removed; reference ignoring ORACLE+1%K; reference taking the better of the two; Fisher threshold loosened and tightened; guard rule off; NA no longer a FAIL; NA threshold; control-win rule disabled; healthy canary on seed 1 only; M1 FF dead time dropped; ORACLE FF dead time without window; per-zone PID range rule off; doctored CSV (via `-KeepCsv` / `-VerdictCsv`) accepted when the control-win rule is disabled or its allowance loosened.
Reach Fisher threshold loosened and tightened, and the reach rule off, are also CAUGHT.
Fidelity round, all CAUGHT: guard-4 mirror band +5 changed to +6; healthy canary left at the 300 C/h second ramp; ramp_assist never stretching and never holding the dwell (liveness checks); lag-chain truth ignoring the stages (test_sim_kiln sine checks); arrival gate never holding (test_sim_firing_eval and sim_autotune_ab). Review round, all CAUGHT: saturation threshold 0.5 -> 1.5; `slow_climb_ok` forced false; `slow_climb_ok` dropping the arrival wait; known-gap firing moved to 100 C/h; gate default RA=1 (every scenario INVALID); dwell lock never applied (test_sim_firing_eval).
