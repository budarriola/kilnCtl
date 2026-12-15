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

What changed in the instrument (all host simulation, no firmware change). Env toggles keep every row reproducible from one executable (`KILN_SIM_AB_RA`, `_G4`, `_SENS`, `_R2RATE`).

1. **ramp_assist** (`sfe_cfg_t.ramp_assist`, firmware default on, now the S4 default): the evaluator calls the REAL `profile_executor_ramp_assist.c` on `s_exec`: `ramp_assist_zone_lag_tick_ex`, `ramp_assist_stretch_rate_c_per_s` (schedule advances at the slowest lagging zone's achieved rate, not clamped to the commanded rate, as `profile_executor.c`), `ramp_assist_stretch_tick`, `arrival_gate_tick` (dwell timer waits for arrival or stall, budget 100 % of planned time), `arrival_settle_tick`, `arrival_g1_defer_tick`. The lock also freezes a dwell (as the executor does). Dwell credit is NOT modelled. The guards get the executor's inputs: `slow_climb_ok`, `g1_defer`, `finish_short`, and guard 1's sanity rate not narrowed to a stretch rate.
2. **Guard-4 band**: the executor's rule (`profile_executor_guard_drift_band_c`: 25 C, 30 C while the lock is held or the arrival gate waits, keyed on the lock state, not on a per-zone 20 C test). `profile_executor_relay_io.c` cannot be linked, so the two helper functions are mirrored and pinned to the firmware test's hand values in `rule_checks()`. Effect on counts: none (both rules give 30 C whenever a zone lags; the old per-zone test was already equivalent in this sweep).
3. **Distributed sensor lag** (`sim_plant_cfg_t.sensor_dist_stages`, default 0 = the existing pure 120 s delay + 60 s tip): N equal first-order lags of total mean delay `sensor_delay_s`, first-order-hold discretisation, the frequency-response truth follows (`test_sim_kiln.c`: sine sweep phase error 0.002-0.0035 rad on the new cases, Erlang step check). A zero-order-hold first cut added dt/2 per stage and made M1 look 13/13; the first-order hold removed that.

20 seeds, 26 presets, seeds tripped (first-trip guard), mean ramp RMS, mean reach. Rows: A = before (origin/dev), B = + ramp_assist (300 C/h second ramp as the plan), C/D = info runs with a 100 C/h second ramp (`KILN_SIM_AB_R2RATE=100`, a rate every preset can follow), E/F = + 4-pole sensor lag.

| config | arm | seeds tripped /520 | g1 / g2 / g4 / other | RMS | reach | verdict |
|---|---|---|---|---|---|---|
| A before | ORACLE | 111 | 20 / 91 / 0 / 0 | 13.93 | 0.967 | 24 pass 2 fail |
| | ORACLE+1%K | 112 | 20 / 92 / 0 / 0 | 13.92 | 0.971 | |
| | M1 | 92 | 19 / 71 / 0 / 2 | 14.04 | 0.958 | |
| | ORACLE-B | 95 | 19 / 74 / 0 / 2 | 14.08 | 0.962 | |
| | BOOT | 431 | 335 / 32 / 0 / 64 | 17.12 | 0.429 | |
| B + ramp_assist | ORACLE | 377 | 0 / 59 / 318 / 0 | 19.77 | 1.000 | 26 pass 0 fail |
| | ORACLE+1%K | 349 | 0 / 58 / 291 / 0 | 18.65 | 1.000 | |
| | M1 | 349 | 0 / 25 / 322 / 2 | 18.95 | 0.998 | |
| | ORACLE-B | 351 | 0 / 32 / 317 / 2 | 18.86 | 1.000 | |
| | BOOT | 441 | 37 / 3 / 337 / 64 | 26.99 | 0.817 | |
| C 100 C/h, no assist | ORACLE | 51 | 20 / 31 / 0 / 0 | 7.05 | 0.971 | 22 pass 4 fail |
| | ORACLE+1%K | 48 | 20 / 28 / 0 / 0 | 7.02 | 0.971 | |
| | M1 | 67 | 19 / 46 / 0 / 2 | 7.22 | 0.971 | |
| | ORACLE-B | 58 | 19 / 37 / 0 / 2 | 7.33 | 0.975 | |
| | BOOT | 132 | 64 / 4 / 0 / 64 | 11.15 | 0.902 | |
| D 100 C/h + assist | ORACLE | 104 | 0 / 45 / 59 / 0 | 7.84 | 1.000 | 22 pass 4 fail |
| | ORACLE+1%K | 84 | 0 / 47 / 37 / 0 | 7.70 | 1.000 | |
| | M1 | 85 | 0 / 46 / 37 / 2 | 7.84 | 1.000 | |
| | ORACLE-B | 82 | 0 / 43 / 37 / 2 | 7.94 | 1.000 | |
| | BOOT | 139 | 4 / 11 / 60 / 64 | 12.00 | 1.000 | |
| E 4-pole lag, no assist | ORACLE | 96 | 20 / 76 / 0 / 0 | 13.06 | 0.973 | 24 pass 2 fail |
| | ORACLE+1%K | 102 | 20 / 82 / 0 / 0 | 13.07 | 0.973 | |
| | M1 | 112 | 20 / 92 / 0 / 0 | 12.89 | 0.971 | |
| | ORACLE-B | 108 | 20 / 88 / 0 / 0 | 12.91 | 0.971 | |
| | BOOT | 448 | 327 / 41 / 0 / 80 | 16.25 | 0.373 | |
| F 4-pole lag + assist, 100 C/h | ORACLE | 115 | 0 / 55 / 60 / 0 | 6.85 | 1.000 | 22 pass 4 fail |
| | ORACLE+1%K | 98 | 0 / 61 / 37 / 0 | 6.75 | 1.000 | |
| | M1 | 92 | 0 / 49 / 43 / 0 | 6.58 | 1.000 | |
| | ORACLE-B | 79 | 0 / 41 / 38 / 0 | 6.66 | 1.000 | |
| | BOOT | 159 | 18 / 1 / 60 / 80 | 14.07 | 0.996 | |

"other" is guard 3 (runaway) on the small kilns' BOOT firings and the 2 M1/ORACLE-B small_tau15_b20 stage-2 seeds. Under B the two old failures are gone (26 / 0) but that is NOT a better M1: every arm trips guard 4 on the power-limited second ramp, so the Fisher test has nothing to compare. Failures under C/D/F are ramp RMS (big_top_loss, big_underpowered_top, asym_unc_toploss: M1 2.7-3.5 C against a tight ORACLE 1.7 C) and small_tau15_b20 (stage-2 seeds); E fails big_dead_time_x2 over 2.40 > 2.35 and asym_unc_toploss guard trips (12 vs 3 seeds).

### Guard-1 / guard-2 trips: artefact or real

- **big_uneven_power70 guard 2 (11 vs 4 seeds, the old failure):** artefact of the unreachable top. Trips are in the second ramp / hold entry (ORACLE 4 in ramp 2; M1 6 + 5 at hold entry), where ORACLE runs at duty 1.0. With the second ramp at 100 C/h and no assist the trips are 0 / 0 / 0 / 1 / 0 (ORACLE, +1%K, M1, ORACLE-B, BOOT); with assist at 100 C/h the same. At 300 C/h with assist guard 4 fires first in all arms (20 of 20), so the guard-2 question cannot be asked there. M1 is not the cause.
- **hold_1p10_6h guard 1 (20 of 20 in every arm, incl. ORACLE and BOOT):** artefact of not modelling EA C7. Without assist the kiln (hold-limited, 1.10 x hold power) climbs 0.48-0.50 C/min at the top and guard 1's floor is 0.5 C/min (rose 7.27-7.48 C in 15 min, need 7.50, at 43-45 ks). With assist the lock or the stretch holds `slow_climb_ok`, the floor drops to 0.15 C/min and guard 1 never fires (0 of 520). It is replaced by guard 4 in ramp 1: the kiln is at duty 1.0 from 900 s and climbs 0.027 C/s (98 C/h) against 150 C/h commanded; the stretch rate is 0.028-0.039 C/s, above the actual rate, the lag crosses 30 C at about 3.6 ks and DRIFT trips 600 s later (4.1-4.3 ks, 20 of 20). That one is REAL controller/guard behaviour, see the finding below.
- **size_6h_3z guard 2 (ORACLE 20 of 20, +1%K 20, M1 1, ORACLE-B 3, at 667 s):** cold-start transient: the ORACLE feedforward starts at duty 0.83, the sensor (bias 0.83, pure delay) reads 58 C against a 35 C setpoint at 420 s, then the PI cuts the duty to 0.33-0.64 and the reading falls 5 C while heat is commanded (1.16 C/min). With the 4-pole lag the ORACLE trips are 0 of 20 (E), so this is a sensor-model artefact (a pure delay passes the element's fast pole through undamped); M1 and BOOT start gentler and do not trip. Real kiln unknown (bench fixture gone).
- **big_uncoupled and the other 300 C/h presets under assist, guard 4:** real, see below.

### Finding for the owner (real firmware behaviour, not a sim artefact of the model code)

With ramp_assist on (the default) a kiln that cannot follow the commanded rate trips DRIFT (guard 4) in the sim: healthy, exactly-tuned ORACLE on `big_uncoupled` at the plan's 300 C/h (duty 1.0 above 750 C), 20 of 20 seeds, about 600 s after the lag passes 30 C. Mechanism, from the real functions: `ramp_assist_zone_lag_tick_ex` adds to `lag_held_s` only on lagging ticks (a gap under 30 s freezes it instead of counting), so `(actual - lag_start) / lag_held_s` overestimates the achieved rate while the lock flickers (trace: held 54 s of 131 s elapsed, rate 0.204 C/s against 0.084 true); the stretch is not clamped to the commanded rate (0.098 C/s against 0.083 commanded); the rate is an average since lag onset and the climb rate of a power-limited kiln falls, so the setpoint outruns the zone; the lag grows past 25 + 5 C, the band guard 4 gets while the lock is held. Freeze-only (assist off) holds the lag at the 25 C edge and never trips. Options (owner decisions): clamp the stretch to the commanded rate and count gap time in `lag_held_s`, or widen guard 4 while stretched. The sim cannot say how large the effect is on a real kiln (noise, element aging, profile rates real firings use).

Instrument checks added: ramp_assist liveness (ORACLE stretch and arrival-wait seconds both > 0 over the sweep), the guard-input mirrors pinned to the firmware test values, the healthy canary now on a kiln that can follow its profile (100 C/h second ramp), `test_sim_firing_eval` ramp_assist section (stretch live, bounded by the lock, arrival gate live, off = counters zero), `test_sim_kiln` lag-chain truth (sine sweep, Erlang step, pure delay unchanged).

## Negative tests (`tools/negtest.ps1`, all CAUGHT, real tree unchanged)

control win (ORACLE kp /22); matched Ku swapped for describing function; real thermal_guard unlinked; uncoupled twin made coupled; gate constants: rms tightened and loosened, relays, overshoot allowance, spread allowance, reach removed; reference ignoring ORACLE+1%K; reference taking the better of the two; Fisher threshold loosened and tightened; guard rule off; NA no longer a FAIL; NA threshold; control-win rule disabled; healthy canary on seed 1 only; M1 FF dead time dropped; ORACLE FF dead time without window; per-zone PID range rule off; doctored CSV (via `-KeepCsv` / `-VerdictCsv`) accepted when the control-win rule is disabled or its allowance loosened.
Reach Fisher threshold loosened and tightened, and the reach rule off, are also CAUGHT.
Fidelity round, all CAUGHT: guard-4 mirror band +5 changed to +6; healthy canary left at the 300 C/h second ramp; ramp_assist never stretching and never holding the dwell (liveness checks); lag-chain truth ignoring the stages (test_sim_kiln sine checks); arrival gate never holding (test_sim_firing_eval and sim_autotune_ab). Defaulting RA off is not caught by design: the liveness check only runs when ramp_assist is on.
