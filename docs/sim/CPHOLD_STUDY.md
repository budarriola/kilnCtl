# CPHOLD study: shorten the autotune checkpoint hold from what the kiln does

Study of 2026-12-26, prototype only. Shipped default behaviour is unchanged in what this commit contains. Owner request (2026-12-25): "make it so that the checkpoint hold time is dependent on the behavior of the kiln at that time with the goal of reducing the hold time of the autotune."

## Summary

- **What held the real run for 52 min.** Replaying the logged commanded duty of the owner's 3-zone kiln run of 2026-12-25 through the production fit (`aaz_exp_fit`, `aaz_exp_fit_converged_with`) converges at minute 33 (2 % rule) or 27 (5 %), not 52. The real engine fits the delivered duty (`s_d`, on-ticks over the trailing 60 s window, 1/60 quantisation), which the log does not contain. A replay with an emulated delivered series reproduces a hold of 43 to 52 min or never converging inside 52 min, because the 2 % lag test (`dev <= 0.02 u_inf`) is 0.004 for the middle zone (u_inf 0.20), below one quantum of the delivered duty (0.0167). So the likely blocker is the 2 % lag test on the lowest-duty zone, not the two-tau rule (which passes from minute 22 to 27). This is an emulation: the real delivered series was not read (no kiln access in this study).
- **No candidate that is shorter AND safe was found for the simulated kilns.** Every rule that ends the hold earlier than today's rule on the same data (shorter minimum, looser tolerance, decision margin, fit uncertainty) ends some holds at 15 to 17 min with a u_inf that is wrong by up to 0.29 on slow kilns, and the result changes (refused, stopped, `MISMATCH` flag, Ti 20 % off). The accuracy the later steps need is about +-0.02 absolute (section 2), which today's 2 % of u_inf already approximates for u_inf above 0.5.
- **Recommended (patch text, not shipped): candidate 7**, "also accept convergence of the commanded duty". In the simulated kilns it is the only candidate with zero rows worse (4 of 130 rows move, hold -0.2 min); on the real log replay it would end the hold at 33 min instead of 52 if the delivered fit agrees within 0.02 with the commanded one, which is unproven. Expected minutes saved: 0 simulated, up to 19 on the real kiln (unproven). It needs one more 3 x 400 float store (4.8 kB, PSRAM workspace). Before building it for production the next real run should record the delivered hold series (it is in the status trace; not read here).
- **Not recommended:** any shortened minimum (modes 2 to 6 below), the absolute tolerance floor alone (mode 1: -1.1 min, 12 rows move), the commanded-duty fit (mode 8: 49 of 130 rows move, 13 holds at the 60 min cap instead of 4), the ramp-only prediction (candidate d: median error 0.026, 61 % of zones off by more than 0.02), the energy balance (candidate c: no better than the fit at 20 min on the real data).

## What is real and what is simulated

| item | source |
| --- | --- |
| hold duty per zone, temperature, setpoint, relay state, 03:03:17Z to 03:55:40Z | **measured**: the owner's 3-zone kiln run of 2026-12-25 (read only; 10 s grid in `real_hold_10s.csv`) |
| first convergence minutes on the commanded duty (Q1) | production fit code, **measured data** |
| delivered duty series (`emu_*`) | **emulated** from the commanded duty (60 s window, ms floor, 1 s ticks, six start phases, three roundings); the real series was not read |
| everything in sections 2 and 3 (e3q presets, ownerkiln plant) | **simulated** (host sim, not kiln-verified); sensor noise 0.3 C and +-2 % supply walk per seed as `sim_at_e3q` runs them |
| candidate c on the real hold | **measured data**, own regression, offline only |

No kiln was contacted. `logs/kiln_runs/autotune_2026-12-25/readings.csv` was only read.

## 1. Replay of the real hold (Q1)

Host program `cp_replay.c` (links `autotune_allzones_ident.c`), data `real_hold_10s.csv`, outputs `replay_*.txt`. The engine rule: first check at 1200 s, then every 60 s; per zone `u_inf(first n-60 samples)` within 2 % of `u_inf(all n)` AND `n dt >= 2 tau_fit`; the hold ends when every zone passes, else at 3600 s.

Production fit on the logged **commanded** duty (final fit at 52.3 min: u_inf 0.6116 / 0.2037 / 0.5363 for bottom / middle / top, tau 797 / 699 / 812 s):

| zone | u_inf within 0.02 of final from | within 0.05 from | 2 % lag test passes from | two-tau rule passes from |
| --- | --- | --- | --- | --- |
| bottom | min 20 (first check) | min 20 | min 29 | min 26 |
| middle | min 20 | min 20 | min 38 | min 22 |
| top | min 20 | min 20 | min 28 | min 27 |

First minute where all zones pass: **33** (2 %) and **27** (5 %). The error of the u_inf at minute 20 against the final fit is 0.012 / 0.011 / 0.008.

What keeps the engine for 52 min is therefore not the fit on the commanded duty. Emulated delivered series (`emu_round_*`, `replay_emu_round_ph*.txt`; ceil and floor roundings in the same scripts) give: bottom and top pass the 2 % lag test from minute 39 to 52, the **middle zone never passes it inside 52 min in all three phases shown** (tolerance 0.0045 against steps of 0.0167 and an extrapolated u_inf that moves by up to 0.08). Across 18 emulated series (6 start phases x 3 roundings) the production rule converged in 2 (minute 43 and 50) and not at all in 16 inside the 52 min of data; the real run ended at 52.2 min. The emulation cannot say which series the real engine saw, only that quantisation of the delivered duty is enough to produce a hold of this length. Real-log evidence that delivered and commanded agree on average (`cmd_vs_delivered.txt`): whole hold gap -0.004 / +0.016 / +0.008 (bottom / middle / top, relay-on fraction of the log rows against the commanded mean); the sampling error of that estimate is about +-0.03, so a small systematic gap is not excluded.

## 2. How accurate must the checkpoint value be (Q2)

`u_cp` (delivered hold duty at T_cp, the exponential-fit u_inf) feeds, in `autotune_engine_allzones_fit.c`:

| use | where | what an error does |
| --- | --- | --- |
| headroom stop | `az_ws_checkpoint_plan`: `u_plan >= AAZ_HEADROOM_DUTY (0.85)` and converged; load-cap sum `>= 0.85 x cap` | only matters within the error of 0.85; a zone at 0.2 to 0.5 is 0.35 or more away. Measured: of 45 rows, 1 became refused or stopped (at -0.10), none at the other errors |
| run-time estimate, lower-level planning | `az_ws_est_decision_s` and `az_ws_plan_level_c` read `cp_s` (the hold time), the rate and constants only, not u_cp | none directly; indirectly through the ramp-2 rate cap below |
| curve anchor | `aaz_loss_anchor(m, T_cp, u_cp)` scales alpha and beta | the whole hold-duty curve scales by u_cp; the mismatch check at T_test (`AAZ_MISMATCH_TOL 0.15`) and the ramp-2 rate cap `az_ws_cap_rate_at` (so the real climb rate and run time) read it; `tau_climb = (T_cp - T_amb) / u_cp / k'` is proportional to 1/u_cp |
| k' | `az_win_kprime(..., u_cp)` and `kramp` | k' = r / (mean u - u_hold): for example a u_hold error of 0.02 on a window duty difference of 0.2 is 10 % |
| dwell two-point refit | `aaz_loss_two_point(T_cp, u_cp, T_test, u_dw)` | the stored loss model (alpha, beta) and the feed-forward in every firing |
| tau floor for the dwell window | `hold_tau_s` from the fit tau | not the u value |

Measured sensitivity, `u_cp` and `u_plan` shifted by a fixed error on every zone, same seeds (so the same noise), `bias_table.txt` and `bias*.csv` (9 presets x 5 seeds = 45 e3q rows):

| error | state or kinds changed | T_test moved > 1 C (mean / max C) | `MISMATCH` flag set / cleared | run time change mean, min, max (h) | closed loop over/under moved > 0.25 C | reach or trips changed |
| --- | --- | --- | --- | --- | --- | --- |
| -0.10 | 1 (1 newly refused or stopped) | 4 (13.2 / 28.8) | 20 / 1 | -0.30, -3.07, +1.77 | 12 | 6 |
| -0.05 | 1 | 4 (9.9 / 15.1) | 9 / 5 | -0.13, -2.97, +2.00 | 14 | 1 |
| -0.02 | 1 | 4 (3.9 / 5.9) | 3 / 5 | -0.01, -2.93, +2.46 | 10 | 1 |
| +0.02 | 2 | 4 (5.8 / 9.0) | 3 / 0 | +0.17, -0.62, +1.94 | 9 | 2 |
| +0.05 | 2 | 4 (10.1 / 15.4) | 11 / 0 | +0.31, -0.32, +2.63 | 8 | 7 |
| +0.10 | 4 | 5 (15.9 / 28.2) | 20 / 0 | +0.49, -0.32, +2.67 | 9 | 9 |

Presets with a cone excess worse than 0.05: `small_tau60_pwr1p5` at -0.10, -0.05, -0.02, +0.02, `big_underpowered_top` at +0.10. Note that even +-0.02 moves rows: a change of the checkpoint value perturbs every later decision the same way a different noise draw would, so single rows are noise-like; the reliable signals are the `MISMATCH` flag (3 rows at +-0.02, 9 to 20 at +-0.05 to +-0.10) and T_test (5 to 28 C at +-0.05 to +-0.10).

ownerkiln plant, nominal bracket, current sensors on, cone 6 level then default level (`ok_bias_table.txt`): the stored Ti of the three zones moves monotonically with the error: at +0.05 Ti 3371 / 12688 / 2596 s against 4213 / 15449 / 3395 s (-18 to -24 %), Kp -6 %; at -0.05 Ti 5055 / 19119 / 4185 s (+20 to +24 %). The cone 6 autotune stays stored (on request) from -0.05 to +0.05, is **refused at -0.10 (T_test 1026 C, 16 h)** and is **stopped at +0.10** (checkpoint stop, flags 0x15, no dwell). The default level result is stored in every row. The firing after the cone 6 autotune (cone error bottom / mid / top; base -0.11 / -0.02 / -0.91): -0.05 gives +0.02 / +0.08 / -0.80, +0.05 gives +0.12 / +0.20 / -0.63, so +-0.05 moves a cone error by up to 0.2 cone (the top zone's -0.9 is the reach limit of that element).

**Requirement that follows:** u_cp must be right to about **+-0.02 absolute** (+-0.01 for a stored model that should stay within the 0.35 cone limit with margin), and a stop decision (0.85) needs only +-0.1 of the limit. A tolerance of 2 % of u_inf is 0.004 for u 0.2 and 0.014 for u 0.7, so it is tighter than needed for a low-duty zone and about right for a high-duty one.

## 3. Candidates (Q3)

Prototype hooks (host builds only, not in the commit's firmware): `prototype_hooks.patch`. Modes (env `KILN_CPHOLD_MODE`): 0 today; 1 = b with tolerance `max(2 % u, 0.01)`; 2 = mode 1 with a 15 min minimum; 3 = a, decision based (error estimate `3 max(dev, 0.005) <= 0.03` and `|u_inf - 0.85| > error + 0.05`, 15 min minimum); 4 = mode 3 or mode 2; 5 = b, uncertainty from the data without the 2 % rule (the remaining change after the last 10 min, `|m1 - m2| max(tau, 600) / 600 <= 0.015`, 15 min minimum); 6 = fit uncertainty (u_inf shifts of the last 5 and 10 min within 0.02 and 0.04, 1.5 tau seen, 0.10 away from 0.85, 15 min minimum); 7 = commanded duty test (the same 2 % and two-tau rule on the commanded series, accepted only if the delivered fit agrees within `max(0.02, 5 %)`; minimum 20 min kept); 8 = the hold fitted on the commanded series when it agrees with the delivered one over the last 10 min. The 60 min cap, the unconverged flag, and "if something still drifts the hold goes on" are untouched. `sim_at_e3q` bounds are untouched (the prototype only adds env-selected behaviour).

### 3.1 sim_at_e3q, 26 presets x 5 seeds

`sweeps_summary.txt` (compare), `class_table.txt`, `worse_rows.txt`. 105 runs have a checkpoint hold. Mean hold today 41.1 min (median 45; 26 runs up to 25 min, 31 from 25 to 45, 44 from 45 to 59, 4 at the 60 min cap).

| mode (candidate) | mean hold min | saved mean (max) min | rows changed of 130 | hard-worse rows | `MISMATCH` newly set | presets with cone excess worse > 0.05 |
| --- | --- | --- | --- | --- | --- | --- |
| 0 today | 41.1 | 0 | 0 | 0 | 0 | none |
| 1 (b, floor) | 40.1 | 1.1 (13.0) | 12 | 1 | 1 | `big_coupling_vstrong` |
| 2, 3, 4 (b with 15 min, a, a or b) | 34.0 | 7.1 (45.0) | 30 | 3 | 6 | `big_coupling_vstrong`, `small_tau60_pwr1p5` |
| 5 (b, data uncertainty) | 33.8 | 7.3 (45.0) | 34 | 3 | 7 | `big_coupling_vstrong`, `small_tau60_pwr1p5` |
| 6 (fit uncertainty) | 25.4 | 15.7 (45.0) | 64 | 6 | 13 | `big_coupling_vstrong`, `small_tau60_pwr1p5` |
| 7 (commanded test, 20 min) | 40.9 | 0.2 (6.0) | 4 | **0** | 0 | **none** |
| 8 (commanded fit) | 42.1 | -1.0 (20.0), 13 holds at the cap | 49 | 3 | 0 | `big_coupling_vstrong`, `big_dead_time_x2`, `size_90min_3z` |

Modes 2, 3 and 4 give identical rows: with a 15 min minimum all three end the same holds, and the extra decision or floor tests never decide. `big_coupling_vstrong` moves in every candidate including mode 1 (hi excess +0.13 to +0.19 to +0.22); the preset is the most sensitive to any change of the hold time (compare the +-0.02 bias rows) and is listed as worse for modes 1 to 6 and 8. Mean hold per plant class (`class_table.txt`; today / mode 1 / mode 3 / mode 6 / mode 7): big, coupled, uneven or weak kilns 49.2 / 47.5 / 43.3 / 32.1 / 48.9; `hold_*` presets 42.5 / 42.5 / 28.1 / 20.9 / 42.1; `size_*` 38.0 / 37.2 / 29.8 / 21.8 / 38.0; small kilns (tau 15 to 60) 22.0 / 21.1 / 20.9 / 16.8 / 21.6 (they already end at the minimum). Rows named worse by hard criterion (newly refused kind 4, newly CP_STOP / TEST_STOP / REACH_STOP, closed loop lost its reach, trips; the `size_20min_1z` one-zone kiln never has a checkpoint hold):

- mode 1: `size_20min_1z` seed 5 (kinds 1/0/0 to 3/0/0, closed loop not fired).
- modes 3 and 5: `size_6h_3z` seed 2 (kind 1 to 4 REFUSED, REACH_STOP; the 15 min pass gives u_cp 0.28 against 0.31 and an extrapolation to 0.60 on one zone before), `big_underpowered_top` seed 2 (mode 3), `big_dead_time_x2` seed 2 (mode 5).
- mode 6: `size_6h_3z` seeds 2 and 4 (REFUSED), `big_underpowered_top` seeds 1, 2, 4, `big_dead_time_x2` seed 2.
- mode 8: `big_underpowered_top` seed 4 (REFUSED), `big_top_loss_x1p5` seeds 1 and 2.
- mode 7: none.

The gross errors behind modes 2 to 6 (`m2.csv` against `m0.csv`, runs whose u_cp differs): at the 15 to 17 min pass the fitted u_inf was off by up to **0.287** (`size_6h_3z` seed 2: 0.598 against 0.311 after the full hold; the median over the 62 runs that differ is only 0.002), 0.134 (`big_uncoupled` seed 3), 0.117 (`big_coupling_vstrong` seed 5). Slow kilns have not shown enough of the decay at 15 min for the fit to know tau, and the existing 2 % lag test passes by chance at 15 to 17 min while failing at 20 min, which is what the 20 min minimum currently hides.

### 3.2 ownerkiln plant (nom, low, high, asrun; current sensors on and off; cone 6 level and default level; one-zone nominal)

`ok_all.csv`, `ok_summary_*.txt` (`ownerkiln_rows.py`, rows `at,fire`; every row of this plant at today's rule ends with the hold at 57 to 60 min, i.e. at the cap, except asrun cone 6 which stops before it: the real kiln run is this kiln, the fitted plant shows the same long hold). Mean hold saved over the 14 autotune rows (positive = shorter) and outcome changes against today's rule:

| mode | mean hold saved (min) | worse by name | better by name |
| --- | --- | --- | --- |
| 1 | 11.6 | asrun on default, high on and off default: SKIPPED x3 (on request) to REFUSED x3 (hold 60 to 50 min for asrun, 60 to 42 min for high) | low on and off cone 6: REFUSED to SKIPPED (on request) |
| 2, 3, 4 | 11.6 | same three as mode 1 | same two |
| 5 | 4.1 | none by class; firing of `high` (cone error -6.3 to -7.7 / -5.0 to -5.4, a bracket that cannot reach cone 6 at all, fired with a different gain set) | high on and off cone 6, low on and off cone 6 |
| 6 | 25.7 | asrun on default (REFUSED), nom on and off cone 6 (REFUSED/FULL/REFUSED, nothing stored; the firing that the harness runs from the default level gains changes from -0.11 / -0.02 / -0.91 to +0.10 / +0.16 / -0.69 cone: the middle zone's error grows from 0.02 to 0.16, worse by 0.14 cone; the top zone improves from -0.91 to -0.69) | none |
| 7 | 1.3 | none by class; same `high` firing note as mode 5 | high on and off cone 6 (hold 60 to 56 min, REFUSED to SKIPPED) |
| 8 | 1.9 | none by class; the firings of the unreachable `asrun` and `high` brackets move by 0.1 to 1.0 cone (-22.4 to -22.5, -6.3 to -7.3) | high on and off cone 6 (hold 60 to 50 min, REFUSED to SKIPPED) |

The one-zone nominal plant (`nom_1z`, at rows) is in `ok_all.csv` for every mode.

The default level autotune row of the nominal kiln: today 60 min (cap) with flags `cp_unconverged`; mode 1, 3 end it at 46 min and clear the flag, result unchanged. Closed loop after the autotune, nominal, cone 6: today -0.11 / -0.02 / -0.91 (nothing else moves it by more than 0.03 in modes 1, 3, 5, 7).

### 3.3 c: energy balance (offline, real hold)

`energy_balance.py`. Regression of the 5 min slope of the reading on duty and temperature error over the first t minutes (k' fitted, not the engine's):

| first minutes used | bottom u_inf (final 0.617) | middle (final 0.206) | top (final 0.541) |
| --- | --- | --- | --- |
| 20 | 0.620 | 0.230 | 0.514 |
| 30 | 0.619 | 0.188 | 0.540 |
| 50 | 0.619 | 0.196 | 0.537 |

Errors 0.003 to 0.03 for bottom and top and 0.02 to 0.04 for the middle zone at 20 to 30 min: no better than the plain exponential fit on the commanded duty at 20 min (0.012 / 0.011 / 0.008), and it needs the k' the engine only has with its own error. Not built. The setpoint overshoot of 2 to 9 C in the log is handled by the regression term but its estimate (loss slope 0.0001 to 0.0005 duty per C) is noise-level.

### 3.4 d: no hold when the ramp gives the hold-duty curve

Measured with the engine's own pieces (`aaz_hold_curve_fit` with the bootstrap k' on the ramp store, evaluated at T_cp, printed as `u_ramp_pred`) against the fitted hold u_cp of the same run, 300 zone values of the base sweep: median absolute error 0.026, 90th percentile 0.062, maximum 0.116; within 0.02 for 39 %, within 0.05 for 79 %. Q2 asks for 0.02, so the ramp prediction is a plausibility check, not a replacement for the hold. The hold as a fallback and a prediction as a prior could shorten it only by agreeing within 0.02, which holds for 39 % of zones; not built.

### 3.5 a and b as asked

- a (decision based): modes 3 and 4. In the 45 sim rows with a bias of +-0.10 the stop decision changed in 1 row; only the `hold_*` presets (hold duty 0.86 to 1.2) sit near 0.85, so a clearly low kiln may leave early in principle, but u_cp is also used for the curve anchor, k' and the stored model (section 2), where +-0.05 is already visible. Measured result: the decision margin never decided anything (mode 3 equals mode 2). Not recommended.
- b (looser tolerance, uncertainty as the test): modes 1, 2, 5, 6. Mode 1 saves 1.1 min; the uncertainty tests at 15 min save 7 to 16 min and are the ones that end holds with gross errors.

## 4. The dwell (Q4), measured only

From the 93 base e3q runs with a dwell (`m0.csv`, `dwell_s`): mean 107 min; **65 % of runs sit at the 90 min plan minimum** (`AZ_DWELL_MIN_SAMPLES 540`, "never shortened"); the mean time beyond the minimum is 17 min (11 runs end at 100 min, 22 end later, 110 to 240 min; the 4 h maximum is reached in 2). An analogous rule can only reduce the 17 min above the minimum on average, and only if the 90 min minimum stays. The long phase of the ownerkiln rows is not the dwell but the settle at T_test: nominal cone 6 SETTLE 33141 s to DWELL 43411 s = 2.9 h, default level 31160 s to 44331 s = 3.7 h (`ok/m0_nom_on/at_*`), which the owner's request did not name. The real run's dwell was not complete when this study read the log. Nothing prototyped.

## 5. Recommendation

1. Do not shorten the minimum or loosen the fit test: the sweeps show gross early fits at 15 min on slow kilns and rows that become refused or stopped (named above). The accuracy the later steps need (+-0.02) is already about what the 2 % rule delivers.
2. Candidate 7 (`candidate7.patch`, source change only), if the owner wants the real-kiln case addressed. **Not shipped:** applied to origin/dev it builds, but `test_autotune_engine_prestart` goes from 313954/313954 to 289261/289271 checks: the watchdog bound ("no tick runs more than one zone's two fits", 11349) fails because the commanded fit and its lag fit add two more fits to a conv tick, the atplan end-to-end checks (14493 to 14537) and E6b (12045) move because the holds end at other times, and the new test I wrote for it (10002, delivered offset 0.08) fails because the delivered series passes the 2 % test by itself there. A production version needs the commanded fits in their own tick and those checks re-ruled; this study did not do that. What it is: it ends a hold earlier than today's rule only when the same two-tau and 2 % tests pass on the commanded series AND the delivered fit agrees with the commanded fit within `max(0.02, 5 %)`; never before the 20 min minimum, the 60 min cap and the unconverged flag are unchanged. Simulated rows: 4 of 130 move, none worse; ownerkiln: 2 `high` rows move from refused to stored. Real kiln: 0 to 19 min saved on the replayed hold, depending on how noisy the real delivered series was.
3. Before building anything for the real kiln, read the delivered hold series of the run of 2026-12-25 from the status trace (needs a kiln read, so not done here) and replay it with `cp_replay`; that settles whether quantisation is the cause. A one-line next step if it is: convergence tolerance floor from the quantum (1 / window ticks), not from u_inf.

ROADMAP row `CPHOLD` added (size S for candidate 7, M with its test; recommendation as above; expected minutes saved 0 simulated, up to 19 real, unproven).

## 6. Files and reproduction

`docs/sim/data/cphold/`: `real_hold_10s.csv` (the real hold on a 10 s grid), `cp_replay.c`, `make_hold_csv.py`, `emulate_delivered.py`, `q1_table.py`, `energy_balance.py`, `cmd_vs_delivered.py` and the outputs `replay_*.txt`, `cmd_vs_delivered.txt`; sweep tooling `cphold_sweep.py`, `cphold_parse.py`, `cphold_compare.py`, `cphold_bias_table.py`, `cphold_class_table.py`, `cphold_worse_rows.py`, `cphold_ok_table.py`, `cphold_ok_compare.py`, `ok_summary.py`, `ok_bias_table.py`; results `m*.csv`, `m*_presets.csv`, `bias*.csv`, `ok_all.csv`, `*.txt`; `prototype_hooks.patch` (hooks, not shipped) and `candidate7.patch`.

Build the prototype (host only): apply `prototype_hooks.patch` to a worktree, `build_host_tests.ps1 -OutDir <dir> -Only 'sim_at_e3q|sim_tube_study|sim_realexec'`, then `python cphold_sweep.py <e3q exe> <outdir> m3 --mode 3` and `python docs/sim/data/ownerkiln/ownerkiln_rows.py <dir> --out ... --bracket nom --ct on --rows at,fire` with `KILN_CPHOLD_MODE` set. `KILN_E3Q_EXACT=1` selects one preset exactly (it is in the patch). Each single-preset e3q run prints pooled-gate FAIL lines that the base run prints too (they need all presets); only FAIL lines absent in the base count.
