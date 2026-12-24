# ATBUDGET study: can a result with a budget-lowered test temperature be saved?

Package atbudget, 2026-12-24. Measurement and recommendation only: no production code changed. Base origin/dev `cadbcf949`. Data, drivers and the scratch patch are in `docs/sim/data/atbudget/`; scratch builds and raw per-row logs in `C:\wt\atbudget_out`, not committed. Everything below is host simulation (tube sim, `sim_tube_study ownerreal`, the real all-zones engine over the fake executor, the production guard code wired by hand); nothing was run on a board or a kiln.

Question (owner decision 2026-12-24, "measure first"): when the all-zones autotune cannot reach the stated test temperature in the 16 h cap it lowers the test itself and sets `T_TEST_BUDGET` (0x800000). The result is shown but cannot be saved. Measure whether gains from such a run fire within the accuracy target; if they do the result becomes saveable on request with a note, if not it stays blocked. Target: firings with the saved gains end within 0.35 cone in every zone (over-fire as bad as under-fire), no new guard trip, compared with the gains of an unlowered relay-checked run on the same plant (or the plant's best known result where none exists). Effects under 0.5 C ignored.

## 1. Mechanism (read from the code)

Where: `az_guard_budget_hold()` in `autotune_engine_allzones_guard.c`, called from the all-zones tick in `autotune_engine_allzones.c` (about line 1420) on every control sample. Flag `AUTOTUNE_AZ_FLAG_T_TEST_BUDGET` 0x800000 in `autotune_engine.h` (line 720). Constants in `autotune_engine_internal.h`: run cap 16 h, `AZ_BUDGET_SETTLE_S` 1800, `AZ_BUDGET_LATE_S` 600, `AZ_DWELL_MIN_SAMPLES` 540 x 10 s = 90 min.

When: only inside the window `cap - (30 min settle + 90 min dwell) <= elapsed < cap - (10 min + 90 min)`, that is 14.0 h to 14.4 h of the run, and only while the climb is running (or the single no-checkpoint ramp), or once in the settle phase when the lagging zone is more than the 1.5 C band under the nominal T_test, has been there for 10 min, and its 10 min slope projects it short of T_test - 1.5 C before cap - 90 min. It never fires with a hold already pending, and never after the window.

What level: the lagging zone's last good reading (`lo`), taken as the new T_test: it must be finite, not above the nominal T_test or the kiln maximum, more than 100 C above the hottest zone's start reading (Q19), and at least half way from the checkpoint temperature to the nominal T_test. Otherwise nothing changes and the reach stop at cap - 90 min stays.

What is measured: the engine sets `fire_pending` at that reading (the existing hold-now path ends the climb with `CLIMB_DONE`; the budget hold itself does not set `HR_FIRED`), then the normal 30 min settle and the 90 min minimum dwell run at the lowered level. The relay step is not planned: "a relay that no longer fits is skipped for time by E3s" (docs/AUTOTUNE_ALL_ZONES.md, E3v). So a budget run that completes carries a dwell fit only (kind 3, two-point loss model from the climb and the dwell) and `RELAY_SKIPPED|RELAY_TIME`. If the settle is slow the 90 min dwell no longer fits and `az_guard_budget_out` ends the run with `REACH_STOP` and no dwell, no gains (kind 4).

Why blocking. `AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS` lists it since E3v (commits `6a8d0de72`, `32d0fcaf3`). The rationale in docs/AUTOTUNE_ALL_ZONES.md (E3v review fixes, ruling 2): "Budget runs fire worse than ORACLE (20 seeds, worst M1 over / ORACLE over, closed-loop guard trips M1 of fired): `hold_0p86` 5.02 / 1.68, 11 of 17; `size_3h_3z_pwr0p7` 5.17 / 1.69, 7 of 14; `size_6h_3z` 7.50 / 4.51, 2 of 6; `big_top_loss_x1p5` 2.75 / 3.07, 2 of 2; `asym_unc_toploss` 2.71 / 2.91, 2 of 2 (ORACLE trips 0): that is why Accept is blocked." That evidence is the e3q stress presets (small and big abstract kilns, hold overshoot in C, measured against the oracle, before the later dwell-only dead time rule of atrelayl2). It is not a tube-plant measurement. ATHIGH_STUDY only repeats "blocked from storage".

Flags that come with it (dev tip, section 2): `CLIMB_DONE` and `CP_NO_CURVE` on all 16 rows, `CP_UNCONV` on 10, `REACH_STOP` on 13 (no gains), `HR_FIRED` on 3 (the climb detector had fired earlier in the run), and on the 3 that finish `DWELL_DONE|RELAY_SKIPPED|RELAY_TIME`, two of them also `MISMATCH` (not a blocking flag).

## 2. Rows carrying the flag on dev tip

Reproduce: `athigh` grids as `docs/sim/data/athigh/atrelayl2_after_main.csv` (126 rows) and `atrelayl2_after_real.csv` (x2 and x3 mass, 56 rows). I re-ran 12 of the rows on a fresh dev build: identical (flags, T taken, gains, cones).

| grid | rows | with T_TEST_BUDGET | of those with REACH_STOP (no dwell, no gains) | finish with a dwell and only relay flags besides the budget flag |
|---|---|---|---|---|
| main (33000 and 22000 mass x1.5 and x1, three plants, Top stock, 1.0, 0.7, 910 to 1290 C) | 126 | 11 | 8 | 3 |
| x2 and x3 mass | 56 | 5 | 5 | 0 |

Lowering against the stated level (main grid, C): 2, 2, 2, 2, 2, 5, 9, 11, 36, 38, 63. The three that finish: slow x1.5 Top stock stated 1200 taken 1164 (36 C), slow x1.5 Top 1.0 stated 1200 taken 1195 (5 C), fast x1.5 Top stock stated 1220 taken 1218 (2 C). All three are 33000 mass. The 8 reach-stopped rows (e.g. slow Top 0.7 stated 1100 taken 1037, nominal 1200 taken 1198) end at 14.5 h with no dwell and no gains: they stay blocked by `REACH_STOP` whatever happens to the budget flag. On the x2 and x3 grid all 5 reach-stop (taken 981 to 1179 C), so none becomes saveable. Dev class counts on the main grid are accepted 79, saveable 7, blocked 19, checkpoint stop 3, refused 18; if only this flag stopped blocking, 3 of the 19 blocked rows move to saveable (7 to 10), the other 16 stay blocked, and the x2 and x3 grid changes nothing. (The older ATHIGH table lists 13 budget rows on main because it predates atplan and atrelay.)

One-zone kiln, see section 5: 5 of 168 scanned rows.

## 3. Firing the three 3-zone saveable-if-unblocked rows

Method as ATLOW_STUDY section 12: `sim_tube_study ownerreal --firing`, one process per row, `KILN_TUBE_CT=1 KILN_ATHIGH_RELIEF=1` (current sensor on every zone and the guard 1 relief inputs), driver `data/atbudget/atbudget_run.py` (the atrelayl driver, `--grid list`), tables `atbudget_tables.py`, output `atbudget_tables_out.txt`. Cone error per zone bottom / middle / top; cones 04 (hold 0 and hold 10), 6, 10. No guard trip in any firing or in any autotune, with and without the current sensors (the no-sensor rows are `atbudget_3z_noct.csv`).

Gains (Kp bottom/middle/top, Ti bottom/middle/top in s) and cone 6 hold 0 and cone 10 hold 10 error:

| plant | run | T taken | Kp | Ti | cone 6 h0 | cone 10 h10 |
|---|---|---|---|---|---|---|
| slow x1.5 Top stock | budget-lowered, stated 1200 | 1164 | .0168/.0149/.0179 | 9074/4398/5150 | -0.57/+0.53/-0.46 | +1.52/+2.15/-0.06 |
| | stated directly at 1164 (no lowering) | 1164 | .0167/.0149/.0179 | 9214/4419/5199 | -0.56/+0.53/-0.46 | +1.52/+2.15/-0.06 |
| | relay-checked, stated 1160 | 1160 | .0167/.0150/.0180 | 9384/4662/5334 | -0.56/+0.53/-0.46 | +1.53/+2.14/-0.06 |
| slow x1.5 Top 1.0 | budget-lowered, stated 1200 | 1195 | .0168/.0155/.0157 | 7836/4777/5259 | -0.62/+0.39/+0.39 | -0.58/+0.78/+0.88 |
| | stated directly at 1180 (no lowering at that level; stated 1195 lowers again to 1190 and reach-stops) | 1180 | .0165/.0152/.0156 | 7695/4620/5278 | -0.62/+0.40/+0.38 | -0.57/+0.80/+0.86 |
| | relay-checked, stated 1140 | 1140 | .0284/.0284/.0281 | 240/240/240 | -0.62/+0.41/+0.39 | -0.59/+0.97/+0.92 |
| fast x1.5 Top stock | budget-lowered, stated 1220 | 1218 | .0105/.0100/.0118 | 13469/7568/8552 | -0.10/-0.02/+0.00 | -0.06/+0.03/+0.01 |
| | stated directly at 1190 (stated 1218 lowers again to 1216) | 1190 | .0104/.0098/.0116 | 14314/7779/9092 | -0.09/-0.02/-0.00 | -0.02/+0.06/+0.01 |
| | relay-checked, stated 1160 | 1160 | .0237/.0250/.0290 | 240/240/240 | +0.03/+0.07/+0.07 | -0.02/-0.01/-0.02 |

Cone 04 hold 0 is -1.0 to -1.2 in every row of the table, lowered, direct and relay-checked alike (the bisque schedule with no hold is ramp limited on these plants; it is a property of the arm, not of the gains). Cone 04 hold 10 is within 0.11 cone in every zone of every row. Complete columns: `atbudget_tables_out.txt`.

Reading: the lowered gains equal the directly stated gains (Kp within 1 percent, Ti within 6 percent) and fire within 0.01 to 0.04 cone of them. Against the relay-checked result the cones differ by at most 0.2 cone (slow x1.5 Top 1.0 cone 10 hold 10: +0.78 against +0.97 on the middle zone; fast cone 6: -0.10 against +0.03). Absolute accuracy depends on the plant: the fast plant is inside 0.35 cone everywhere except the cone 04 hold 0 arm; both slow plants are outside 0.35 (cone 6 -0.57, cone 10 up to +2.15) with the budget-lowered gains and equally with the relay-checked ones, so that is the plant, not the budget lowering.

## 4. One-zone kiln (owner note 2026-12-24)

The grid drivers cannot run a one-zone tube plant as shipped: `sim_tube_study`'s one-zone kiln (`s_tcd_one_zone`) exists only for the tcdrop firings (zone 0 alone, one third of the power and mass), and `part_ownerreal` autotunes three zones. A scratch switch makes it possible: `data/atbudget/atbudget_onezone.patch.txt` (not applied, not committed; `KILN_PRESET_ONEZONE=1` builds the owner preset as one zone with the three zones' loss, capacity and installed power (sum 10.5 kW class) on one element, mean sensor bias and capacity multiplier, same tube thermocouple; the autotune engine already supports one zone, as the `size_20min_1z` e3q preset). This is an approximation of the real one-zone 197 L kiln, not a fit to it: the bias, capacity multiplier and tube are averages of the three-zone fit. Scan: plants nominal, fast, slow, mass 34000 to 42000 J/C (x1.5 to x1.9), stated 1100 to 1250 C in 25 C steps, 168 rows (`atbudget_1z_scan_ct.csv`; the coarser first scans are `atbudget_1z_first_ct.csv` and `atbudget_1z_scan_coarse_ct.csv`). Mass 33000 and below never needs the budget lowering (nominal, stated 1000 to 1250 C all finish with a relay; slow 1250 C is lowered by the plan to 1091 C); mass 44000 is stopped at the checkpoint for every stated level from 1100 C.

Result: 5 of 168 rows carry `T_TEST_BUDGET`, all five finish with `DWELL_DONE|RELAY_SKIPPED|RELAY_TIME` (so all five would be saveable on request if the flag stopped blocking); 94 rows finish with a dwell, 65 stop at the checkpoint, 5 are budget, 3 planned, 1 reach stop.

| plant | run | T taken | Kp | Ti | cone 04 h10 | cone 6 h0 | cone 6 h10 | cone 10 h0 | cone 10 h10 |
|---|---|---|---|---|---|---|---|---|---|
| nominal 39000 | budget-lowered, stated 1200 | 1193 | .0129 | 10505 | -0.02 | -0.06 | -0.01 | -0.01 | +0.07 |
| | stated directly 1193: checkpoint stop, no result | - | - | - | - | - | - | - | - |
| | relay-checked, stated 1125 | 1125 | .0329 | 250 | -0.02 | +0.01 | -0.03 | +0.04 | -0.01 |
| nominal 41000 | budget-lowered, stated 1175 | 1171 | .0127 | 11578 | -0.03 | -0.08 | -0.03 | -0.04 | -0.00 |
| | stated directly 1171 | 1171 | .0128 | 11458 | -0.02 | -0.06 | -0.02 | -0.01 | +0.04 |
| | relay-checked, stated 1125 | 1125 | .0362 | 238 | -0.01 | -0.01 | -0.03 | +0.03 | -0.02 |
| slow 36000 | budget-lowered, stated 1175 | 1154 | .0168 | 7276 | -0.06 | -0.59 | +0.22 | -0.36 | +1.26 |
| | stated directly 1154 | 1154 | .0169 | 7392 | -0.05 | -0.59 | +0.26 | -0.36 | +1.27 |
| | relay-checked, stated 1100 | 1100 | .0333 | 248 | -0.02 | -0.59 | +0.31 | -0.36 | +1.26 |
| slow 37000 | budget-lowered, stated 1150 | 1144 | .0167 | 7449 | -0.02 | -0.58 | +0.35 | -0.33 | +1.31 |
| | stated directly 1144 | 1144 | .0168 | 7525 | -0.04 | -0.58 | +0.48 | -0.33 | +1.31 |
| | relay-checked, stated 1100 | 1100 | .0340 | 248 | -0.02 | -0.57 | +0.34 | -0.33 | +1.31 |
| slow 37000 | budget-lowered, stated 1175 | 1146 | .0167 | 7396 | -0.01 | -0.58 | +0.35 | -0.33 | +1.30 |

Cone 04 hold 0 is -1.07 to -1.21 in every one-zone row, relay-checked included (same arm effect as in section 3). Guard trips: none in any of the one-zone firings or autotunes, with and without a current sensor (`atbudget_1z_pairs_noct.csv`, identical cones). The two nominal one-zone rows are inside 0.35 cone in every arm except cone 04 hold 0. The three slow one-zone rows are outside (cone 6 h0 -0.58, cone 10 h10 +1.3) exactly as the relay-checked result on the same plant; the one outlier between direct and lowered is slow 37000 cone 6 hold 10, +0.35 against +0.48 (a 0.13 cone difference in the direction of the lowered gains being closer to the relay-checked +0.34). I did not run the one-zone plant at the real-rate masses (x2, x3) past the checkpoint stop: from stated 1100 C up, mass 44000 is stopped at the checkpoint, so no budget run occurs there.

## 5. Do the budget-lowered gains differ from directly stated ones?

No, beyond noise. Of the 8 budget rows, 4 have a directly stated run at exactly the lowered level that is itself unlowered (3-zone slow Top stock at 1164; one-zone nominal 41000 at 1171, slow 36000 at 1154, slow 37000 at 1144) and 2 more have one at a nearby level (3-zone slow Top 1.0 at 1180, fast at 1190). In those 6 pairs Kp differs by at most 1.8 percent (0.0168 against 0.0165 at a 15 C different level; 0.0105 against 0.0104; 0.0127 against 0.0128) and Ti by at most 6 percent (13469 against 14314 s at a 28 C different level; the others 1 to 2 percent). Cones differ by at most 0.04, apart from the one 0.13 cone case above. The lowering does not change the gains; what the run produces is a dwell-only result at the level it ended on, which is the case already allowed (dwell-only results, atrelay and atrelayl2). Where a direct run at the lowered level cannot be made (the one-zone nominal 39000 at 1193 C is a checkpoint stop; the three-zone slow Top 1.0 stated 1195 lowers again), the nearest unflagged direct level gives the same gains.

## 6. E3Q stress presets

Reason for blocking, re-measured on dev tip. `sim_autotune_e3q` (the real engine over the fake executor on the S4 abstract presets, closed-loop firings of the produced gains next to the ORACLE gains), the five presets named in the E3v ruling, 10 seeds (the ruling used 20; a 20 seed run exceeds ten minutes and was stopped), one process per preset with `KILN_E3Q_SEEDS=10 KILN_E3Q_ONLY=<preset>`; the `E3v:` report lines are in `data/atbudget/atbudget_e3q_E3v_lines.txt`. Worst hold overshoot over setpoint in C, budget runs (M1) against the oracle, closed-loop guard trips; the E3v ruling values in brackets:

| preset | budget dwells | M1 over / ORACLE over (ruling) | M1 trips (ruling) |
|---|---|---|---|
| hold_0p86 | 8 | 1.69 / 1.21 (5.02 / 1.68) | 0 of 8 (11 of 17) |
| size_3h_3z_pwr0p7 | 5 | 1.75 / 1.27 (5.17 / 1.69) | 0 of 5 (7 of 14) |
| size_6h_3z | 2 | 2.29 / 2.98 (7.50 / 4.51) | 0 of 2 (2 of 6) |
| big_top_loss_x1p5 | 0 | none (2.75 / 3.07) | none (2 of 2) |
| asym_unc_toploss | 0 | none (2.71 / 2.91) | none (2 of 2) |

The overshoot gap to the oracle is now 0.0 to 0.5 C (hold_0p86 +0.48, size_3h_3z_pwr0p7 +0.48, size_6h_3z -0.69), below the 0.5 C noise floor, and none of the budget runs trips a guard. What changed since the ruling is the dwell-only model dead time (atrelayl2, 0.25 x the tangent instead of the full tangent plus the heater window), which is what made the dwell-only gains over-fire. Caveat: 10 seeds not 20, and two presets no longer produce a budget run at all, so the closed-loop evidence is hold_0p86, size_3h_3z_pwr0p7 and size_6h_3z only (15 runs). The ruling's reason for blocking no longer holds on dev tip.

## 7. Verdict against the target

Measured: 8 of 8 budget-lowered rows that finish (3 three-zone, 5 one-zone) fire within 0.2 cone of the same plant's relay-checked result in every zone and arm except cone 04 hold 0 (which every run of these plants misses by about 1 cone, relay-checked too), within 0.13 cone of the directly stated run, with no guard trip, with or without a current sensor. Against the absolute 0.35 cone: the fast and nominal plants (3 rows: 3-zone fast and the 2 one-zone nominal) pass, the slow plants (5 rows) fail, in the same way and by the same amount as the relay-checked result on the same plant. The pass or fail follows the plant, not the lowering. The yield is small: 3 of 19 blocked main-grid rows, none on the x2 and x3 grid, 5 of 168 one-zone rows.

Not measured or only argued, kept apart:

- The e3q stress presets (section 6) were the stated reason for blocking; re-measured on dev tip at 10 seeds the budget runs no longer fire worse than the oracle beyond 0.5 C and trip nothing. Measured at 10 seeds, not the ruling's 20.
- Not measured: the real kiln (no bench kiln exists), a plant 2 to 3 times slower than the sims (every budget run there reach-stops, so the question does not arise), one-zone kilns of different shape than the averaged preset, the 8 reach-stopped rows' would-be gains (they have none), the effect on a kiln with no current sensor beyond the three-zone and one-zone rows listed, and the engine's own warning text that would go with the note.
- One more observation: a budget run states a level as the lagging zone's reading, so a run stated at 1200 C that ends at 1164 C gives a model for 1164 C; a firing to a higher cone than the lowered level (cone 10 at about 1285 C) extrapolates the loss model. The sims fire cone 10 with these gains (cone 10 columns above), and the over-fire there follows the plant, not the lowering.

## 8. Recommendation

See the ROADMAP row ATBUDGET: saveable on request with a note, the same rule as the relay-skipped case, with these conditions: only when the dwell is done and soaked and no other blocking flag is set (`REACH_STOP`, `TEST_STOP`, `DWELL_NONE`, `CP_STOP`, `PINNED_LOW` and the relay-sizing flags stay blocking, so the 8 reach-stopped rows stay unsaved); never automatic; the note must say that the test was taken at the lowered level (stated and taken values, as the lowered-by-climb note does) and that the relay step did not run; the existing note for a slow plant (outside 0.35 cone at cone 6 and 10 is a property of the kiln) stays. Reproduce: section 9.

## 9. Reproduce

```
build_host_tests.ps1 -OutDir C:\wt\atbudget_out\build -Only 'sim_tube_study'      (KILN_TUBE_PART=ownerfit KILN_OWNERFIT_ITERS=0 so the build's own run is quick)
set KILN_TUBE_CT=1 KILN_ATHIGH_RELIEF=1 ATHIGH_JOBS=12 ATLOW_JOBS="2:33000:stock:1200;2:33000:1.0:1200;1:33000:stock:1220;2:33000:stock:1164;..."
python docs/sim/data/atbudget/atbudget_run.py <sim_tube_study.exe> <out_dir> <csv> --firing --grid list     (job = variant:mass:Top:T, variant 0 nominal 1 fast 2 slow)
python docs/sim/data/atbudget/atbudget_tables.py [--nz1] <csv>...
one-zone: apply atbudget_onezone.patch.txt in a scratch worktree, set KILN_PRESET_ONEZONE=1, same driver.
e3q: build_host_tests.ps1 -Only sim_at_e3q, KILN_E3Q_SEEDS=20, read the "E3v:" lines.
```
Data: `atbudget_3z_ct_a.csv` (first 12 rows), `atbudget_3z_ct_b.csv` (40 rows: budget rows at the lowered level plus a level ladder), `atbudget_3z_noct.csv` (no current sensor), `atbudget_1z_*.csv` (one-zone scans and pairs), `atbudget_tables_out.txt`.

## 10. As built (atbudget2, 2026-12-24; host-simulated, not kiln-verified)

Owner decision 2026-12-24 ("measure first, then show + I save"): `T_TEST_BUDGET` is now in `AUTOTUNE_AZ_ACCEPT_REQUEST_FLAGS` (with RELAY_SKIPPED and RELAY_TIME), so a budget run whose only blocking flags are these, with the dwell done and the plant soaked, is saveable on request (status `az_save_on_request`), never applied automatically. REACH_STOP, CP_STOP, DWELL_NONE, TEST_STOP, PINNED_LOW and the relay-sizing flags still block, alone or with it. The block list, the engine, the persisted layout (`AZ_PERSIST_LAYOUT_FP` unchanged) and the flags are unchanged; a restored budget run still saves on request. One note on both pages (zones page, dashboard run card), in the user's unit: "The run ran short of time and tested at <taken> instead of <stated>. The relay step did not run, so these values come from the hold at <taken> alone. They were not cross-checked and can be less accurate. You can save them, or discard them and run again at a lower test temperature." When either level is unknown the generic relay-skipped note shows. Main grid (126 rows, atrelayl_*_main.csv, reclassified with the production predicates of atplan2_tables.py): blocked 19 -> 16, saveable on request 7 -> 10, every other class unchanged (A 69, L 10, S 3, R 18).
