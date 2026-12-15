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

Overshoot = worst zone, smoothed (300 s EMA of the reading) error peak over the WHOLE hold, worst of the checkpoint and final hold. Spread = spread of the per-zone MEAN error over the second half of the final hold. Reach = every zone within 2 C of the peak at SOME tick. The old metrics (raw max error in the first 1200 s, instantaneous spread, all zones at the same tick) are printed as info lines and stored as CSV columns. Allowance (per scenario, s = largest seed sd of the arms involved): overshoot and spread <= worse of ORACLE and ORACLE+1%K + max(0.5 C, s); ramp RMS and relay cycles <= worse of the two + 10 %; reach >= the lower of the two; guards: fail only when M1 trips on more seeds than ORACLE with two-sided Fisher exact p < 0.05. NA is a FAIL. The control-win check stays against exact ORACLE.

## Result (no CT, TL rule; exit 1)

5 seeds: 25 pass, 1 fail. 20 seeds: 21 pass, 5 fail. Per-preset mean over / spread (C):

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
| small_tau15 | 8.13/0.00 | 8.33/0.00 | 5.96/0.00 | 6.16/0.00 | 1.18/0.00 (1.00) | PASS | FAIL reach 0.90<0.95 |
| small_tau15_b20 | 6.87/0.00 | 6.71/0.00 | 10.12/0.00 | 10.32/0.00 | 1.26/0.00 (1.00) | FAIL | FAIL rms 28.42>28.39 reach 0.85<0.95 |
| small_tau30_b50 | 2.93/0.00 | 2.95/0.10 | 1.80/0.07 | 2.00/0.07 | 0.99/0.00 (1.00) | PASS | FAIL reach 0.95<1.00 |
| small_tau30_pwr0p7 | 1.22/0.00 | 1.29/0.10 | 2.18/0.05 | 2.03/0.05 | -0.88/0.00 (0.90) | PASS | PASS |
| small_tau30_pwr1p5 | 14.89/0.00 | 14.19/0.10 | 13.44/0.11 | 13.42/0.13 | 12.43/0.00 (1.00) | PASS | FAIL reach 0.95<1.00 |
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

## Remaining failures (20 seeds) and causes

- big_uneven_power70: guard trips on 11 of 20 M1 seeds against 4 of 20 ORACLE seeds (Fisher p = 0.048, borderline); every metric passes.
- small_tau15, small_tau30_b50, small_tau30_pwr1p5, small_tau15_b20 (reach 0.85-0.95): one seed (12) misses the peak in 4 of these presets, a ramp-lock freeze on a PWM-limited kiln; ORACLE misses one seed on tau15 and tau15_b20 too. The reach rule has zero tolerance (any miss rate below ORACLE fails); a binomial allowance would pass these (pending coordinator).
- small_tau15_b20: M1 ramp RMS 28.4 vs 28.4 at the limit, and 3 of 20 seeds finish at stage 2 (no relay).
- 5 seeds: small_tau15_b20 only (rms 38.8 > 28.7; stage-2 seed).

## Findings

- ORACLE-B does not beat M1 beyond seed spread on any preset: decision 4's build gate is not met, no full coupling mode.
- Own-loop (SIMC) vs common-mode (TL) oracle on the control: over 7.02 vs 5.25 C, spread 0 vs 0 (20 seeds 6.94 vs 5.16): they differ by more than s. They are two different tunings, so agreement is reported, not gated. TL is better in absolute terms; SIMC rule on both arms: 23 pass / 3 fail (5 seeds) against 25 / 1 for TL.
- CT supply (5 seeds): 26 pass, 0 fail.
- Stage-2 seeds (dwell without relay, SIMC fallback; no Ku exists to apply the TL rule): 6 of 130 runs (5 seeds), 18 of 520 (20 seeds); counted, printed.
- Old failures: size_6h_3z (was reach and spread) was ramp dephasing plus the all-zones-same-tick reach rule, not M1; hold_0p86 (was +2.2 C overshoot) was a metric artefact of raw max over PWM ripple.
- Window delay: 0 s adopted; 30 s kept only for checkpoint gains. Tau guard: none (see the bring-up table; the K mix-up was the cause of the ringing).

## Bring-up (checkpoint switch), final-hold p-p (C), 3 seeds, after the secant-K fix

Medians over the 26 presets: BOOT-only 7.2, CP-M1 (gain switch) 8.5, CP-ORACLE 7.6, CP-FF-only (FF update, bootstrap gains kept) 5.1. Worst: BOOT-only 14.2, CP-M1 46.4, CP-ORACLE 14.4, CP-FF-only 363.8. Bootstrap-only is the best overall; the FF-only update is good on the big kilns (p-p 4-6 against 7) but rings badly on the small ones (size_20min_1z 120 C, small_tau15 285 C, small_tau15_b20 364 C, small_tau30_b50 183 C, small_tau30_pwr1p5 222 C): dropping the checkpoint gain switch is confirmed, keeping the checkpoint FF update is NOT harmless on small kilns (pending coordinator).

## Negative tests (`tools/negtest.ps1`, all CAUGHT, real tree unchanged)

control win (ORACLE kp /22); matched Ku swapped for describing function; real thermal_guard unlinked; uncoupled twin made coupled; gate constants: rms tightened and loosened, relays, overshoot allowance, spread allowance, reach removed; reference ignoring ORACLE+1%K; reference taking the better of the two; Fisher threshold loosened and tightened; guard rule off; NA no longer a FAIL; NA threshold; control-win rule disabled; healthy canary on seed 1 only; M1 FF dead time dropped; ORACLE FF dead time without window; per-zone PID range rule off; doctored CSV (via `-KeepCsv` / `-VerdictCsv`) accepted when the control-win rule is disabled or its allowance loosened.
