# Autotune all zones: S4 A/B simulation gate (2026-12-14)

Source: `firmware/KilnFW/App/test/sim_autotune_ab.c` (host test `sim_autotune_ab`, 112th executable), `check_sim_autotune_ab.ps1` (5-scenario subset, baseline `test/baselines/sim_autotune_ab_check.txt`). Plan: `docs/AUTOTUNE_ALL_ZONES_PLAN.md` section 7.4 and "S4 result". Host simulation only (no bench kiln). Default run: 26 presets, 5 seeds, no CT, TL rule, 30 s window delay; about 33 s wall with /O2. `KILN_SIM_AB_SEEDS=20` is the heavy run.

## What is run

Each preset is fired per seed through `sfe_run` (real `pid.c`, `heater_output.c`, `zone_coupling_solve.c`, `profile_executor_feedforward.c`, real `thermal_guard.c` every tick on every zone) with `sfe_profile_standard`, ramp lock band 25 C, final hold 3600 s, peak `min(1000, max(650, 0.95 t_star))`.

| arm | what |
|---|---|
| ORACLE | gains and feed-forward from simulation ground truth on the firing plant (common-mode TL rule: `kp_i = w_i Ku/2.2`, `Ti = 2.2 Tu`; exact K, tau, L) |
| M1 | the S2a run on the same preset and seed: T_test from the fired zone via the (b') detector, dwell, relay on the mean, matched ultimate point (`aaz_fopdt_at_w` then `aaz_ultimate_point`, NOT the describing-function `ku_c_df`); gates M1 vs ORACLE |
| ORACLE-B | M1 plus exact G_sec (exact incremental matrix, rows scaled so row . u_hold = T_hold - T_amb, `diag_measured`); the one arm that closes decision 4's build gate |
| BOOT | bootstrap PI only (never tuned), informational |
| M2, ORACLE-SIMC | informational (M2 at the checkpoint; SIMC gains from exact values on the control only) |

Bring-up with the checkpoint switch (`SFE_CP_END_OF_HOLD`, M2 gains at the end of the checkpoint hold) is run on big_uncoupled, big_uneven_power70, big_top_loss_x1p5, size_3h_3z_pwr0p7 (BOOT-only, CP-M1, CP-ORACLE).

Gate (plan 7.4), M1 vs ORACLE per scenario, s = larger seed standard deviation: overshoot <= ORACLE + max(0.5, s); ramp RMS <= ORACLE +10%; hold spread <= ORACLE + max(0.5, s); relay cycles <= ORACLE +10%; reaches the peak wherever ORACLE does; guard trips on at most ORACLE + 1 seeds. Verdict exit: 0 all pass, 1 some scenario fails, 2 instrument invalid (the negative control `big_uncoupled` shows an M1 win). A scenario whose ORACLE p-p ripple exceeds 30 C is reported NA (the reference itself limit-cycles).

## Result: gate NOT met (exit 1)

10 pass, 12 fail, 0 invalid, 4 NA of 26. Per-preset means over 5 seeds:

| preset | arm | ramp RMS C | over C | spread C | p-p C | relays | reach | M1 verdict |
|---|---|---|---|---|---|---|---|---|
| big_uncoupled | ORACLE | 9.34 | 2.43 | 0.00 | 2.66 | 1022 | 1.00 |  |
|  | M1 | 9.35 | 4.53 | 1.21 | 3.10 | 1038 | 1.00 | FAIL over 4.53>3.20 spread 1.21>0.50 |
|  | ORACLE-B | 9.32 | 4.13 | 1.15 | 3.07 | 1035 | 1.00 |  |
|  | BOOT | 15.07 | 7.78 | 0.00 | 2.29 | 1024 | 0.40 |  |
| big_uneven_power70 | ORACLE | 14.83 | 4.94 | 2.69 | 2.61 | 1166 | 0.40 |  |
|  | M1 | 14.85 | 5.62 | 3.37 | 2.48 | 1161 | 0.40 | PASS |
|  | ORACLE-B | 14.89 | 4.64 | 3.12 | 2.65 | 1161 | 0.60 |  |
|  | BOOT | 17.37 | 8.81 | 15.59 | 2.50 | 1267 | 0.00 |  |
| big_top_loss_x1p5 | ORACLE | 13.71 | 8.12 | 5.53 | 2.95 | 1109 | 0.00 |  |
|  | M1 | 13.77 | 7.55 | 4.87 | 2.81 | 1109 | 0.20 | PASS |
|  | ORACLE-B | 13.71 | 7.47 | 5.87 | 2.52 | 1101 | 0.20 |  |
|  | BOOT | 16.92 | 7.86 | 16.58 | 2.32 | 1232 | 0.00 |  |
| big_dead_time_x2 | ORACLE | 9.77 | 4.18 | 1.41 | 2.76 | 1026 | 1.00 |  |
|  | M1 | 9.76 | 5.02 | 2.63 | 2.82 | 1027 | 0.80 | FAIL spread 2.63>1.91 reach 0.80<1.00 |
|  | ORACLE-B | 9.83 | 4.32 | 1.70 | 2.61 | 1027 | 1.00 |  |
|  | BOOT | 14.57 | 10.03 | 2.78 | 2.93 | 1026 | 0.40 |  |
| big_underpowered_top | ORACLE | 15.15 | 3.91 | 2.68 | 2.38 | 1186 | 0.60 |  |
|  | M1 | 15.25 | 5.10 | 3.03 | 2.41 | 1174 | 0.40 | FAIL reach 0.40<0.60 guard-trip seeds 4>0+1 |
|  | ORACLE-B | 15.42 | 4.76 | 4.07 | 2.49 | 1175 | 0.40 |  |
|  | BOOT | 17.64 | 8.81 | 15.62 | 2.43 | 1281 | 0.00 |  |
| big_coupling_strong | ORACLE | 9.34 | 2.43 | 0.00 | 2.66 | 1022 | 1.00 |  |
|  | M1 | 9.43 | 3.68 | 0.86 | 2.95 | 1044 | 1.00 | FAIL over 3.68>3.32 spread 0.86>0.50 |
|  | ORACLE-B | 9.40 | 5.37 | 2.09 | 2.99 | 1043 | 0.80 |  |
|  | BOOT | 15.07 | 7.78 | 0.00 | 2.29 | 1024 | 0.40 |  |
| big_coupling_vstrong | ORACLE | 9.34 | 2.43 | 0.00 | 2.66 | 1022 | 1.00 |  |
|  | M1 | 9.38 | 3.11 | 0.36 | 2.74 | 1025 | 1.00 | FAIL over 3.11>3.06 |
|  | ORACLE-B | 9.41 | 3.59 | 1.47 | 2.89 | 1040 | 1.00 |  |
|  | BOOT | 15.07 | 7.78 | 0.00 | 2.29 | 1024 | 0.40 |  |
| asym_unc_power70 | ORACLE | 13.83 | 3.65 | 2.11 | 2.78 | 1165 | 1.00 |  |
|  | M1 | 13.83 | 3.86 | 2.20 | 2.98 | 1169 | 1.00 | PASS |
|  | ORACLE-B | 13.85 | 3.41 | 2.75 | 2.83 | 1170 | 1.00 |  |
|  | BOOT | 16.40 | 7.70 | 15.56 | 2.46 | 1230 | 0.00 |  |
| asym_unc_toploss | ORACLE | 13.91 | 7.67 | 5.69 | 2.75 | 1125 | 0.00 |  |
|  | M1 | 14.32 | 8.63 | 5.83 | 2.67 | 1117 | 0.40 | PASS |
|  | ORACLE-B | 14.42 | 7.98 | 5.42 | 2.94 | 1120 | 0.40 |  |
|  | BOOT | 17.05 | 7.78 | 16.68 | 2.34 | 1239 | 0.00 |  |
| size_20min_1z | ORACLE | 9.62 | 5.87 | 0.00 | 10.21 | 321 | 1.00 |  |
|  | M1 | 12.41 | 16.85 | 0.00 | 26.50 | 305 | 1.00 | FAIL rms 12.41>10.58 guard-trip seeds 2>0+1 |
|  | ORACLE-B | 12.36 | 16.46 | 0.00 | 27.10 | 305 | 1.00 |  |
|  | BOOT | 11.54 | 5.89 | 0.00 | 9.89 | 325 | 1.00 |  |
| small_tau15 | ORACLE | 144.04 | 242.27 | 0.00 | 311.20 | 65 | 1.00 |  |
|  | M1 | 143.58 | 242.58 | 0.00 | 301.26 | 67 | 1.00 | NA reference unusable: ORACLE p-p ripple 311 C, ramp RMS 144 C |
|  | ORACLE-B | 143.33 | 240.82 | 0.00 | 306.00 | 67 | 1.00 |  |
|  | BOOT | 25.86 | 5.18 | 0.00 | 14.32 | 342 | 1.00 |  |
| small_tau15_b20 | ORACLE | 147.71 | 282.83 | 0.00 | 309.63 | 63 | 1.00 |  |
|  | M1 | 143.43 | 288.38 | 0.00 | 306.69 | 67 | 1.00 | NA reference unusable: ORACLE p-p ripple 310 C, ramp RMS 148 C |
|  | ORACLE-B | 142.42 | 291.78 | 0.00 | 299.89 | 69 | 1.00 |  |
|  | BOOT | 28.55 | 5.21 | 0.00 | 8.18 | 341 | 1.00 |  |
| small_tau30_b50 | ORACLE | 52.70 | 82.77 | 0.00 | 100.40 | 391 | 1.00 |  |
|  | M1 | 48.93 | 71.12 | 0.54 | 107.81 | 414 | 1.00 | NA reference unusable: ORACLE p-p ripple 100 C, ramp RMS 53 C |
|  | ORACLE-B | 49.15 | 87.87 | 42.80 | 121.99 | 395 | 0.80 |  |
|  | BOOT | 14.13 | 6.43 | 0.00 | 8.18 | 644 | 1.00 |  |
| small_tau30_pwr0p7 | ORACLE | 8.55 | 6.36 | 0.00 | 8.24 | 692 | 1.00 |  |
|  | M1 | 8.42 | 5.42 | 0.99 | 7.49 | 693 | 1.00 | PASS |
|  | ORACLE-B | 8.60 | 5.61 | 0.64 | 7.97 | 691 | 1.00 |  |
|  | BOOT | 12.44 | 3.46 | 0.00 | 7.30 | 694 | 1.00 |  |
| small_tau30_pwr1p5 | ORACLE | 121.23 | 195.03 | 0.00 | 216.95 | 122 | 1.00 |  |
|  | M1 | 120.39 | 178.46 | 0.00 | 208.44 | 122 | 1.00 | NA reference unusable: ORACLE p-p ripple 217 C, ramp RMS 121 C |
|  | ORACLE-B | 121.20 | 183.92 | 0.01 | 211.96 | 124 | 1.00 |  |
|  | BOOT | 20.11 | 40.17 | 0.00 | 14.17 | 578 | 1.00 |  |
| small_tau60_pwr0p7 | ORACLE | 4.00 | 4.08 | 0.00 | 5.30 | 1108 | 1.00 |  |
|  | M1 | 4.09 | 3.65 | 0.61 | 5.63 | 1105 | 1.00 | FAIL spread 0.61>0.53 |
|  | ORACLE-B | 4.18 | 3.79 | 0.85 | 5.53 | 1101 | 1.00 |  |
|  | BOOT | 11.07 | 2.87 | 0.00 | 5.23 | 1129 | 0.80 |  |
| small_tau60_pwr1p5 | ORACLE | 18.62 | 43.94 | 0.00 | 10.36 | 754 | 1.00 |  |
|  | M1 | 19.41 | 35.98 | 7.87 | 10.78 | 759 | 1.00 | FAIL spread 7.87>5.62 |
|  | ORACLE-B | 16.07 | 37.14 | 13.55 | 10.54 | 780 | 1.00 |  |
|  | BOOT | 11.87 | 21.73 | 0.00 | 10.56 | 824 | 1.00 |  |
| size_90min_3z | ORACLE | 1.67 | 3.19 | 0.00 | 3.90 | 1206 | 1.00 |  |
|  | M1 | 1.62 | 2.53 | 0.63 | 4.05 | 1205 | 1.00 | FAIL spread 0.63>0.50 |
|  | ORACLE-B | 1.63 | 2.56 | 0.79 | 4.15 | 1205 | 1.00 |  |
|  | BOOT | 11.87 | 7.81 | 0.00 | 4.35 | 1201 | 1.00 |  |
| size_3h_3z | ORACLE | 9.35 | 2.45 | 0.00 | 2.68 | 1023 | 1.00 |  |
|  | M1 | 9.39 | 4.51 | 1.24 | 3.00 | 1041 | 1.00 | FAIL over 4.51>3.31 spread 1.24>0.74 |
|  | ORACLE-B | 9.37 | 4.34 | 1.41 | 3.12 | 1040 | 1.00 |  |
|  | BOOT | 15.06 | 7.74 | 0.00 | 2.25 | 1024 | 0.40 |  |
| size_3h_3z_b20 | ORACLE | 11.36 | 5.11 | 0.00 | 0.62 | 957 | 1.00 |  |
|  | M1 | 11.38 | 4.99 | 0.37 | 0.68 | 959 | 1.00 | PASS |
|  | ORACLE-B | 11.39 | 5.22 | 0.28 | 0.70 | 957 | 1.00 |  |
|  | BOOT | 14.96 | 8.66 | 0.00 | 0.91 | 1015 | 0.00 |  |
| size_3h_3z_pwr0p7 | ORACLE | 15.57 | 1.10 | 0.00 | 1.66 | 939 | 1.00 |  |
|  | M1 | 15.57 | 2.20 | 0.30 | 1.62 | 938 | 1.00 | PASS |
|  | ORACLE-B | 15.59 | 2.35 | 0.53 | 1.68 | 938 | 1.00 |  |
|  | BOOT | 18.04 | 9.35 | 0.00 | 2.19 | 986 | 0.00 |  |
| size_6h_3z | ORACLE | 15.91 | 0.00 | 0.00 | 1.06 | 938 | 1.00 |  |
|  | M1 | 15.62 | 4.77 | 6.11 | 1.78 | 1050 | 0.20 | FAIL over 4.77>2.67 spread 6.11>2.04 relays 1050>1032 reach 0.20< |
|  | ORACLE-B | 15.65 | 4.81 | 6.08 | 1.84 | 1052 | 0.20 |  |
|  | BOOT | 18.99 | 10.40 | 0.00 | 1.94 | 933 | 0.00 |  |
| hold_0p86 | ORACLE | 16.19 | 1.15 | 0.00 | 1.41 | 928 | 1.00 |  |
|  | M1 | 16.16 | 2.62 | 0.30 | 1.43 | 927 | 1.00 | FAIL over 2.62>2.25 |
|  | ORACLE-B | 16.16 | 2.65 | 0.44 | 1.45 | 927 | 1.00 |  |
|  | BOOT | 18.62 | 9.43 | 0.00 | 2.05 | 983 | 0.00 |  |
| hold_1p10 | ORACLE | 17.18 | 2.01 | 0.00 | 0.86 | 673 | 1.00 |  |
|  | M1 | 17.17 | 2.52 | 0.32 | 0.94 | 658 | 1.00 | PASS |
|  | ORACLE-B | 17.19 | 2.67 | 0.60 | 0.93 | 658 | 1.00 |  |
|  | BOOT | 20.58 | 2.42 | 0.00 | 1.88 | 709 | 0.00 |  |
| hold_1p20 | ORACLE | 17.36 | 0.66 | 0.00 | 0.76 | 593 | 1.00 |  |
|  | M1 | 17.23 | 1.05 | 0.29 | 0.75 | 570 | 1.00 | PASS |
|  | ORACLE-B | 17.24 | 1.43 | 1.01 | 0.85 | 568 | 1.00 |  |
|  | BOOT | 21.21 | 0.04 | 0.00 | 2.03 | 638 | 0.00 |  |
| hold_1p10_6h | ORACLE | 24.38 | 0.00 | 0.00 | 2.03 | 97 | 0.20 |  |
|  | M1 | 24.40 | 0.00 | 0.66 | 2.49 | 82 | 0.20 | PASS |
|  | ORACLE-B | 24.40 | 0.00 | 0.61 | 2.61 | 80 | 0.20 |  |
|  | BOOT | 24.88 | 0.00 | 0.00 | 2.27 | 463 | 0.00 |  |

Reading: M1 ramp RMS matches ORACLE everywhere it is usable (within 1%). The failures are hold entry overshoot (+1 to +4 C) and hold spread (+0.5 to +6 C) on the big coupled kilns and the 3h/6h size points, plus two reach failures. ORACLE-B does not beat M1 beyond seed spread on any preset (decision 4 build gate: not met, no full coupling mode). BOOT never reaches the peak on most presets inside the run.

## Open measurements

- Identification (S4 side): Ku used in the M1 gains vs the oracle Ku, median error 0.023 over 20 runs (check subset). Matched Ku median 0.022 over 124 relay runs (p90 0.075) against describing function median 0.109 (p90 0.195).
- Hold-limited kilns, 20 seeds (hold_0p86, hold_1p10, hold_1p20, hold_1p10_6h): matched Ku error median 0.107, p90 0.403 over 77 relay runs; describing function median 0.143, p90 0.233 (so the matched point has the heavier tail here). Tuned control against ORACLE: hold_1p10, hold_1p20, hold_1p10_6h pass; hold_0p86 fails on overshoot (+2.2 C: 3.16 vs 0.93) and on guard-trip seeds (2 > 0+1). So: not materially worse on 1.10 / 1.20 / 1.10_6h, worse on 0.86.
- Single-quantity ablation on big_uncoupled (replace one identified quantity by the exact one, K / tau / gains / L / window): none alone removes the failure; replacing all gives exact ORACLE. On size_6h_3z the same: only ALL passes. No single identified quantity explains the gap.
- size_6h_3z: 4 of 5 M1 seeds do not reach the peak in the 3600 s final hold (ramp-lock freeze 5-8 h vs 0.6 h for the one reaching seed); ORACLE-B behaves the same, so the cause is not G_sec.
- Rule: SIMC per-zone rule on both arms: 13 pass, 9 fail (TL: 10 / 12). CT model supply: 8 pass, 14 fail. ORACLE-SIMC overshoot on the control 0.74 C vs 2.43 C for TL.
- Shorter PWM window (`KILN_SIM_AB_WINDOW_MS=30000`) does not make the small-kiln ORACLE usable (6 of 7 small presets NA).

## tau = K/k'_cp guard (measured, recommendation only)

Checkpoint bring-up CP-M1 on the small presets, 3 seeds, final-hold p-p / overshoot (C), tau cap = N x (L + window/2), `KILN_SIM_AB_TAUGUARD=N`:

| preset | no guard | N=8 | N=4 | CP-ORACLE |
|---|---|---|---|---|
| small_tau15 | 312 / 198 | 291 / 185 | 24 / 18 | 13 / 8 |
| small_tau15_b20 | 235 / 139 | 111 / 68 | 14 / 11 | 8 / 4 |
| small_tau30_b50 | 66 / 38 | 8 / 6 | 8 / 5 | 7 / 3 |
| small_tau30_pwr0p7 | 22 / 10 | 9 / 4 | 8 / 4 | 8 / 3 |
| small_tau30_pwr1p5 | 65 / 70 | 65 / 69 | 122 / 125 | 15 / 9 |
| small_tau60_pwr0p7 | 6.6 / 5.6 | 6.8 / 4.9 | 7.8 / 10.5 | 5.7 / 2.2 |
| small_tau60_pwr1p5 | 44 / 32 | 45 / 67 | 77 / 97 | 11 / 7 |

On big_uncoupled (3 seeds): p-p 42 / 11.3 / 20.2 for no guard / N=8 / N=4 (CP-ORACLE 8.5, BOOT-only 7). Without the guard CP-M1 rings badly on every kiln (SIMC with tau = K/k'_cp of about 8000 s against an effective tau of about 1000 s gives about 10x the gain). N=8 fixes the big kilns and the pwr0.7 / b50 small kilns; N=4 also fixes tau15 but hurts the over-powered (pwr1.5) kilns, which ring under every setting and need a separate fix (pending coordinator). Recommendation: guard with N=8 as the minimum; tau15 kilns need N<=4. Not decided here.

## Negative tests (`tools/negtest.ps1`, preset `check`, all CAUGHT, real tree unchanged)

control win (ORACLE kp /22) -> instrument invalid; matched Ku swapped for describing function; real thermal_guard unlinked; uncoupled twin made coupled (coupled and uncoupled presets then agree); gate constants: rms tightened, rms loosened, relays loosened, overshoot allowance loosened, spread allowance loosened, reach check removed, guard allowance loosened, NA threshold loosened, control-win rule disabled.

## Pending coordinator (choices measured, not made)

Window delay 30 s added to L (0 / 30 measurable via `KILN_SIM_AB_WINDELAY`); final hold 3600 s instead of the plan's 15 min (15 min never reaches the peak in the sim); guard rule relative (M1 <= ORACLE + 1 seeds) because ORACLE itself trips guards in the S3 plant; NA threshold 30 C; no-CT supply default vs CT model; TL vs SIMC rule; peak = 0.95 t_star; ORACLE T = t_star; tau guard N.
