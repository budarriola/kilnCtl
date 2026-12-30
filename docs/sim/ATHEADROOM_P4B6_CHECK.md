# AT-HEADROOM P4 rule B6: measurement on the ownerkiln plant

Host-simulated, not kiln-verified; everything above 600 C is extrapolation. Measurement only, no shipped source changed. New = `4242ef81e`, base = `40786b9a7`. Tables and short excerpts: `data/atheadroom/p4b6_check/`.

## Verdict
- Stop condition hit: **false "element weak or dead" abort after a B6 lowering** (item 3), in 4 of ~60 probes. None in the standard cells.
- No base-saveable cell becomes unsaveable; no firing worse by more than 0.02 cone; no healthy row triggers; the new nom set does not fault where the default-level set finishes (it finishes where the default set faults without sensors).

## Update (2026-12-25, integrated into the B6 worktree): the stop condition is resolved, with a cost
Two changes follow this measurement (`ATHEADROOM_DESIGN.md` sections 8.1 and 9.1): fix A (AT-FALLCLIMB: the neighbour-relative falling rule holds for the whole SETTLE after any lowering below the stated level; kill delay accepted by the owner, new limit 30 min) and the DWELL stop (after a lowering, with two or more zones, the dwell "pinned" verdict ends the run as a flagged test stop, nothing stored, instead of the abort; the "exempt a zone pinned in band" variant was built and rejected because a middle element weakened to 80 % mid-dwell then ended saveable on request with K_i error 0.23 to 0.24).
Re-run of item 3 (58 probes), the 16 cells and the one-zone rows against origin/dev (`probes_vs_origin_dev.tsv`, `cells_origin_dev_vs_new.tsv`):
- None of the four false aborts of item 3 is left: nom top -20 % at cone 6 ends as the SETTLE out-of-band test stop (947 C), high ramp 150 (958 C), nom default top -20 % (835 C) and low top -10 % (968 C) as the DWELL test stop.
- **Probes saveable on origin/dev and not now: one, `high_ramp150`** (990 C, saveable on request, becomes a flagged test stop at 958 C, nothing stored). No standard cell saveable on origin/dev becomes unsaveable. Four probes become saveable (on request): `high_def_t90`, `low_t85`, `nom_pwr120_t80`, `nom_t100`.
- One-zone kilns (nom and high, sensors on, all rows and firings): identical to origin/dev except the wall-clock field.
- Kill sweeps (before and after each change, 384 runs each, `kill_settle_sweep.tsv`, `kill_dwell_sweep.tsv`, raw rows `*_raw.jsonl`): SETTLE, seven dead-middle-element rows end as a flagged test stop 130 to 1600 s later; DWELL, every changed row is an abort that becomes a flagged test stop at the same second; no dead element ends saveable, peak true element at most 8.9 C (SETTLE changed rows) and 5.0 C (DWELL) over the level. Host-simulated, everything above about 600 C extrapolated.
- Three weak-element e3q rows go from saveable on request to refused under B6 (section 9 table).

Update 2026-12-25 (review fix round, `ATHEADROOM_DESIGN.md` section 9.2): B6 is skipped once the checkpoint planned a lower level, so `high_ramp150` equals origin/dev again (990 C, saveable on request) and the 58-probe list has no probe saveable on origin/dev and not now; the other 57 probes, the 16 cells, m1 and e3q are identical to the numbers above, and the nom kill sweeps too. The high ramp-150 kill sweeps behave as origin/dev (no lowering; `kill_sweeps_before_after_plan_skip.tsv`).

Data of the update (`data/atheadroom/p4b6_check/`): `kill_settle_sweep.tsv`, `kill_dwell_sweep.tsv` (192 pairs each, before and after) and their raw rows `*_raw.jsonl`; `probes_vs_origin_dev.tsv`; `cells_origin_dev_vs_new.tsv`; scripts `scripts/ks_settle_mode1_and_dwell_mode2.py` (`KILN_TUBE_BDKILL` mode 1 = SETTLE, 2 = DWELL; paths are those of the scratch worktrees), `ks3.py`, `summ.py`, `probes.py`, `cells_run.py`, `kr.py`.

## 1. Nom cone 6 firing (`firings_cone6_cone04.txt`, `stored_sets.txt`)
New: DONE 13 h 38 min, 976 C, flags hr_fired|dwell_done|relay_skipped, kinds SKIPPED x3, saveable on request, sensors on and off identical. Base: REFUSED x3, not saveable.
Cone error bottom / mid / top, time, trips (same plant; default-level set = base 948.5 C, saveable on request):
| firing | sens | new cone 6 set | base default-level set |
|---|---|---|---|
| cone 6 | on | -0.11 / -0.02 / -0.91, 16 h 23, 0 | -0.10 / -0.02 / -0.91, 16 h 13, 0 |
| cone 6 | off | -0.11 / -0.02 / -0.91, 16 h 23, 0 | **faults** 10 h 34, 4 trips (guard 1), -7.2 |
| cone 04 | on | +0.19 / +0.10 / -0.08, 12 h 04, 0 | +0.18 / +0.11 / -0.08, 12 h 08, 0 |
| cone 04 | off | +0.19 / +0.10 / -0.08, 12 h 04, 0 | +0.18 / +0.11 / -0.08, 12 h 08, 0 |
Stored sets, kind SKIPPED x3 both (K C, tau s, Kp, Ti s):
- new cone 6: z0 1222 / 14044 / 0.0183 / 4213; z1 3895 / 51497 / 0.0069 / 15449; z2 1093 / 11315 / 0.0196 / 3395.
- base default: z0 1214 / 13347 / 0.0182 / 4004; z1 4062 / 49011 / 0.0066 / 14703; z2 1115 / 12909 / 0.0198 / 3873.
Top zone 0.91 cone short: **element at its maximum**, not gains and not finished short. In the firing the top command is 1.00 on every sample from 15000 s to the end (last 2 h: 100 %, bottom 100 %, middle 68 %), and the top reads 35 to 38 C under the setpoint at the end (bottom and middle 21 to 22 C). Same -0.91 with the base default-level set, so it is the plant, not B6 (`nom_cone6_firing_trace_10min.csv`).

## 2. Four brackets (`cells.tsv`; saveable = engine decision)
Identical base to new: high (both levels, both sensor settings), low default, asrun cone 6. Changed:
| cell | base | new | saveable base / new |
|---|---|---|---|
| nom cone 6, on | 14 h 26, 1210 C, REFUSED x3 | 13 h 38, 976 C, SKIPPED x3 | no / **on request** |
| nom cone 6, off | 13 h 22, 1222 C, NOT DONE (guard 1 trip) | 13 h 38, 976 C, SKIPPED x3 | no / **on request** |
| low cone 6, on and off | 14 h 30, 1220 C, REFUSED (reach stop) | 16 h 00, 1012 C, REFUSED (not soaked) | no / no |
| asrun default, on | 14 h 56, 805 C, SKIPPED x3 | 14 h 14, 779 C, SKIPPED x3 | on request / on request |
| asrun default, off | NOT DONE 7 h 46, 805 C (guard 1 trip) | NOT DONE 7 h 29, 779 C (guard 1 trip) | no / no |
Base-saveable cells (nom, high, asrun-on default): all stay saveable. Firings of changed saveable sets: nom above; asrun default on, cone 6 -22.41 / -22.82 / -25.08 against -22.40 / -22.81 / -25.07 (cone 04 -6.06 / -6.16 / -7.43 against -6.04 / -6.14 / -7.42, 0 trips). Unsaveable changed sets (low, asrun off) cannot be fired.

## 3. False abort (`ptable.tsv`, `scan_table.txt`, `pcmp.txt`)
Standard cells: the three strings occur only in base-identical outputs (asrun cone 6 reach stop, no HR lowering). Nothing after an HR lowering.
Probes (nom/low/high/asrun, top element -5 to -30 % via `KILN_G1AT_TOPRATIO`, ramp 150/600/900, all elements x0.85/x1.2, lowerings 114 to 276 C, 70 runs new, same on base). Rule fired and the run ended in the guard abort "zone N or a neighbour: element weak or dead":
| probe | base | new |
|---|---|---|
| nom, top -20 % (ratio 0.684), cone 6 | NOT DONE 995 C (state 7) | **NOT DONE, 947 C, SETTLE, falling rule, one sample after 1800 s**: top uc 0.95, 8.2 C under, -0.079 C/min (limit -0.05); bottom and middle fall faster (-0.20, -0.17) |
| high, ramp 150, cone 6 | DONE 990 C (flags like a saveable set) | **NOT DONE 958 C, DWELL pinned rule** (top 0.95, flat) |
| nom, top -20 %, default level | DONE test_stop 948 C | NOT DONE 835 C, DWELL pinned |
| low, top -10 %, cone 6 | NOT DONE | NOT DONE 968 C, DWELL pinned |
Mechanism: a CLIMB-to-SETTLE lowering is a phase change, so `gd_inplace` stays 0 and the neighbour-relative fall rule of AT-BUDGETDEAD does not apply; the dwell pinned rule trips when the lowered level still needs the top element at its cap. Closest approach without an abort (uc >= 0.95, lag >= 5 C, slope against -0.05 C/min): nom top -18 % **-0.048** (margin 0.002), -22 % -0.045, -15 % +0.018, high -10 % -0.038. Most runs never had uc >= 0.95 with lag >= 5 after the lowering. Fewer than 4 of the ~20 rule-fired non-standard probes abort; the rest end test_stop, dwell results or not soaked, and 10 turn a base NOT DONE into a DONE.

## 4. One zone
`--zones 1`, nom and high, sensors on: autotune rows, gains files and rxfiles byte identical base to new; firing outputs identical except the wall-clock field. Both levels covered by the at rows.

## 5. Noise (1 C peak to peak, seeds 0 to 5; `noise_*`)
Nom cone 6 new: seeds 1, 4, 5 fire the rule (976 / 979 / 976 C) and are saveable on request (base: REFUSED test_stop); seeds 0, 2, 3 are not saveable (954 not soaked, 939 QUICK, 954 not soaked) and identical to base. ATSWID, largest extrapolated value per seed: 0.944 / 0.950 / 0.953 / 0.948 / 0.944 / 0.945 (seeds 0 to 5); rule never fires (limit 1.00).

## Method and rerun
Build both trees with `build_host_tests.ps1 -OutDir D -Only '^(sim_tube_study|sim_realexec) '` (kill the tests it then starts). Rows: `python docs/sim/data/ownerkiln/ownerkiln_rows.py D --out O --bracket nom|low|high|asrun --ct on|off [--zones 1]`. Probes, noise, firings: `data/atheadroom/p4b6_check/scripts/` (`prov.py`, `noise2.py`, `fire2.py`). Debug prints (P_reach, guard state, noise seed `KILN_SIM_RNGSEED`) were a scratch patch in a third worktree, text in `scratch_debug_print_and_seed.patch.txt`; base noise used the seed line only.
Not done: 1-zone noise, 1-zone probes, base-run of every abort at the finer scan beyond `scan_table.txt`.
