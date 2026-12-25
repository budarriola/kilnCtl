# AT-HEADROOM P4 reach test (rule B5 and B6): does extrapolating the hold power to the stated level pick the right headroom threshold?

Study only: no shipped code changed, nothing here is kiln-verified. Base = origin/dev at ee0f05363 plus the P3b/P4 study commit (0b50eeafa). Every number about a level above about 600 C on `ownerkiln` is extrapolation (four loss brackets, `OWNERKILN_MODEL.md`; the plant's true hold table converges only up to about 900 C). Effects under 0.5 C or 0.02 cone are noise; the firing target is +-0.35 cone. Durations of an hour or more are written "h min". The coordinator makes the design decisions; this file measures and ranks.

## 0. Rule, method, files
HR-C (`ATHEADROOM_DESIGN.md` section 1) predicts the hold power P of the hungriest zone every sample from the 10 min window and stops the climb when P is at or over the threshold for 10 min. The reach test only chooses the threshold of the multi-zone form (the per-zone form keeps 0.85):
- P_reach = P + s x (T_stated - T_now), T_now = reading of the hungriest zone, s = least-squares slope of the 10 min P values over the last 100 C of climb (at least 4 values; fewer: s = 0, P_reach = P), **cautious**: s is the slope minus its standard error, and zero if that is not positive (then P_reach = P).
- **B5**: threshold 0.80 if P_reach > L, else 0.85. **B6**: threshold 0.80 if P_reach > L, else no stop at all. **B1** = 0.85 always. L = 0.95 unless stated.
- One scratch engine build (second worktree, removed at the end), switched by environment variables (`KILN_HRC`, `KILN_RE_RULE` 5/6, `KILN_RE_L`, `KILN_RE_SPAN`, `KILN_RE_LCB`, `KILN_RE_NOFIRE` = log only, `KILN_RE_L2`/`KILN_RE_THR_HI2`); unset = base (checked: the log-only run and the base run give the same `ownerkiln` and harness results). Also `KILN_SIM_RNGSEED` (noise seed) in `sim_plant.c` for the sensitivity runs. Patch text (LF, on top of origin/dev, includes the P3b/P4 scratch patch): `data/atheadroom/p4reach/p4reach_scratch_engine_all.patch.txt`.
- Scripts (`data/atheadroom/p4reach/scripts/`): `run_rows.py` + `orows.py` (ownerkiln rows, also keeps the scratch prints), `run_std.py` (sim_at_e3q, sim_at_m1, sim_tube_study), `step1.py`/`step1_md.py` (separation table), `cmp_std.py` (row and gate diff), `own_table.py` (ownerkiln table), `sens.py`/`sens_sum.py` (sensitivity). Build: `build_host_tests.ps1 -Only '^(sim_tube_study|sim_realexec|sim_at_e3q|sim_at_m1) '` with `KILN_TUBE_PART=zzz KILN_E3Q_ONLY=zzz KILN_M1_ONLY=zzz`.
- Data: `rows/<config>/` (ownerkiln `at` and `fire` rows, 3 zones, 4 brackets, sensors on and off, both levels), `std/` (full harness outputs of base, the log-only run, B1, B5, B6; diffs `*_vs_base_rows.tsv`, `*_vs_b1_rows.tsv`, `cmp_vs_base.txt`, `cmp_vs_b1.txt`; the 0.80 run reproduces the P3b/P4 numbers: e3q 4436/4441, tube 1 row), `sens/`, `step1_base_log.tsv`, `step1_table.md`, `rows_table_all.txt`.
- The e3q presets appear in several sections of the harness (same seeds), so one preset row is listed once here. m1 and the tube study have no seeds; e3q runs 5 seeds per preset by itself.

## 1. Does P_reach separate the runs? (log-only run of base; `step1_table.md`)
Event = the first 10 min window in which P stays at or over 0.80 for 10 min (the rule's own condition) with at least 4 slope values. Groups: **C** = base stores a result (accept-ok, soaked, dwell measured; ownerkiln: saveable) within 25 C of min(stated level, harness T*) and is not a weak-element preset; **W** = weak-element presets (`big_uncoupled`, `big_underpowered_top`: B1 itself moves them, section 3); **N** = every other row. (`size_3h_3z_pwr0p7` completes at exactly its stated 1105.0 C; the other C rows are stored at 1 to 20 C below their stated or plant-limit level, ATSWID at 1138.6 C where the harness T* is 1105.)

Highest of group C, lowest of the others (P_reach cautious / plain):
| group | rows | P_reach range |
|---|---|---|
| C (healthy, completes) | `size_3h_3z_pwr0p7` 0.843, nom default 0.856, `hold_0p86` 0.857, `big_coupling_strong` 0.872, high default 0.897, **ATSWID 0.933 / 0.935** | 0.843 to 0.933 |
| N, needs a stop | nom cone 6 **1.201 / 1.209** (sensors on and off), low cone 6 **1.061 / 1.066**, asrun default 1.226; asrun cone 6 and high cone 6: P never at 0.80 for 10 min | 1.061 to 1.226 |
| W, weak elements | 13 rows: 0.859 to 1.309 (`big_underpowered_top` e3q 0.859 and 0.877; m1 1.03 to 1.23; `big_uncoupled` 1.01 to 1.31) | 0.859 to 1.309 |
**Gap between C and the rows that need a stop: 0.933 (ATSWID) to 1.014 (lowest W row that needs it, `big_uncoupled` e3q 1.014; lowest N row 1.061).** L = 0.95 and L = 1.00 both sit in it (margins 0.017 / 0.064 for 0.95; 0.067 / 0.014 for 1.00); 0.90 does not (ATSWID 0.933 and high default 0.897 are next to it). The middle of the gap is about 0.97; 0.95 is the measured candidate with the better balance.

**Literal overlap, stated plainly.** Three distinct rows whose base result is not stored have a low P_reach inside the C band: low default (0.823; reaches its 948 C level, ends not soaked at the 4 h dwell maximum), and `big_underpowered_top` e3q (0.859, 0.877; base flags `relay_limit`, quick result, reached 1097.9 and 1101.3 C of 1105). They fail for a reason that is not headroom and no stop is wanted for them in base's sense: B6 leaves all three identical to base. Read as "does not complete" they overlap the C band; read as "needs a stop to reach" they do not. I continued on that reading (the rule is a reach rule); the table gives everything to re-judge.

## 2. B5 and B6 (L = 0.95)
### 2.1 Standard harnesses (against base; `std/cmp_vs_base.txt`)
| harness | B1 (0.85) | B5 | B6 |
|---|---|---|---|
| e3q rows changed | 11 | 11 | **6** |
| m1 rows changed | 4 | 7 | 7 |
| tube study rows changed | 0 | 0 | 0 |
| healthy rows moved (`size_3h_3z_pwr0p7`, `hold_0p86`, ATSWID, `big_coupling_strong`) | none | none | none |
| gates | e3q FAIL 4446/4452 (`big_underpowered_top` cap_runs, unconverged_runs, `@fitfail` x2 at :1369 :1371, :1392 :1394) | same 6 gates as B1 | **none: e3q 4450/4450, m1 1479/1479, tube 385/0** |
Gate lines (not re-pinned): B1 and B5: `sim_autotune_e3q.c:1091` `big_underpowered_top cap_runs: 1.0000 within its gate 0.0000` and `unconverged_runs: 1.0000 ...`; `:1369` `big_underpowered_top@fitfail: at least 5 gated closed-loop firings (got 4)`; `:1371` `@fitfail: exactly 0 fired runs Accept would refuse (got 1)`; `:1392` `big_underpowered_top: at least 5 gated closed-loop firings (got 4)`; `:1394` `exactly 0 fired runs Accept would refuse (got 1)`. These are the 0.85 branch (P_reach 0.859 and 0.877 is under L, so B5 uses 0.85), which is why B6, which has no 0.85 stop, moves no gate. For comparison fixed 0.80 fails six other lines (`size_3h_3z_pwr0p7` :1394 and :1371, :1550, :1648, :1091 `false_trigger`).
- Rows moved by B5 or B6 against base are all weak-element rows (section 3): e3q `big_uncoupled` E3R fault rows (6) and `big_underpowered_top` (5 for B1 and B5 only); m1 `big_underpowered_top` (6) and the weak middle row. **B6 does not leave every row identical to base: 6 e3q rows and 7 m1 rows move, 0 tube rows, 0 gates, none of the healthy or gated sections.**
- B5 against B1: 6 e3q and 6 m1 rows differ (the weak rows with P_reach over L get 0.80 instead of 0.85: -20 to -48 C instead of -4 to -28 C). B6 against B1: 11 e3q, 7 m1 rows (B1's extra moves of `big_underpowered_top` are gone).
- Hard requirement (no run that completes at its stated level on base moves because of the 0.80 branch): **met**. `size_3h_3z_pwr0p7` (1105.0), `hold_0p86`, ATSWID, `big_coupling_strong`, nom default, high default and low default are unchanged by the 0.80 branch under B5 and B6. The only healthy-at-stated row B5 moves is **high default (948.0 -> 920.3 C, P 0.863, thr 0.85)**, by its 0.85 branch (it equals B1); B6 leaves it identical to base.

### 2.2 ownerkiln 3 zones, cone 6 level 1222.2 C stated (`rows_table_all.txt`; sensors on and off agree except where stated)
| bracket | base | B1 (0.85) | B5 = B6 (L 0.95) | fixed 0.80 (P3b/P4) |
|---|---|---|---|---|
| nom | NOT DONE (t_test_budget), 14 h 17 min, 1210 C, REFUSED x3, no | 9 h 35 min, 1000.1 C: DONE 16 h 00 min, REFUSED x3 not soaked, no | **9 h 12 min, 976.1 C (P 0.834): DONE 13 h 38 min, SKIPPED x3, flags cp_no_curve\|hr_fired\|dwell_done\|relay_skipped, saveable on request** | 8 h 59 min, 962.5 C, 14 h 31 min, on request |
| low | DONE 14 h 30 min, 1220 C, reach_stop, REFUSED x3, no | 10 h 06 min, 1059.8 C, 14 h 06 min, dwell_none, no | 9 h 24 min, 1011.8 C (P 0.813): DONE 16 h 00 min, not soaked, REFUSED x3, no | same as B5 |
| high | DONE 14 h 36 min, 931 C (production HR), no | same | same | same |
| asrun | DONE 9 h 59 min, 887 C, reach_stop, no; sensors off NOT DONE 8 h 59 min | same | same | same |
Default level (948.5 C), sensors on: nom unchanged (948 C, 14 h 32 min, on request) for B1, B5, B6; low unchanged (948 C, not soaked, no); high 948 C -> **B1 and B5: 920.3 C at 8 h 27 min, 15 h 49 min**, B6 unchanged; asrun 805 C (14 h 56 min, SKIPPED) -> B1 793 C NOT DONE 13 h 32 min REFUSED; B5 and B6 779.1 C (7 h 03 min, P 0.840, thr 0.80), DONE 14 h 14 min, SKIPPED. nom fires 13.6 C higher than fixed 0.80 (976.1 vs 962.5 C): the rule needs 4 slope values, so it decides about 10 min later.

Cone 6 firing (`sim_realexec`, h10) of the newly saveable cone 6 set (nom, B5 = B6): cone error bottom / mid / top **-0.11 / -0.02 / -0.91**, finished 16 h 23 min, trips 0, sensors on **and off identical** (base's own saveable default-level set: -0.10 / -0.02 / -0.91, 16 h 13 min, trips 0 with sensors on; **with sensors off it faults at 10 h 34 min, guard 1, 4 trips, -7.2 cone**). Fixed 0.80's set was -0.03 / +0.04 / -0.85, 16 h 40 min. Top zone 0.91 cone short against the +-0.35 target in both; the cone 6 set is not better than base's default-level set with sensors on (differences 0.01 cone, noise), it turns the sensors-off fault into a finished firing. Extrapolation above 600 C.

## 3. Weak-element rows that B1 itself moves
Base to B1 / B5 / B6 (K_i err and w_i err of the T_test line; `std/*_rows.tsv`):
| row | base | B1 | B5 | B6 | verdict |
|---|---|---|---|---|---|
| `big_underpowered_top` e3q (5 rows; P_reach 0.859 / 0.877) | 1097.9 / 1101.3 C, 13 h 00 to 14 h, K_i 0.030 w_i 0.000, flags `relay_limit` | -1.5 C (1099.8), **ends at the 16 h cap**, K_i 0.019 w_i 0.006, 4 of 5 gated firings, 6 gates fail | same as B1 | identical to base | B1 and B5 are worse (cap, gates); error noise-level |
| `big_underpowered_top` m1 (6 rows; P_reach 1.03 to 1.25) | 968 / 936 / 926 / 905 C; K_i 0.000 to 0.002, w_i 0.000 to 0.002; 15 h 18 to 15 h 48 min | 929.6, 865.6 C (-7 to -39); errors 0.002 to 0.003; 15 h 24 min | 940.2 / 890.8 / 890.8 / 865.6 (-28 to -46); errors 0.002 | 940.2 / 890.8 / 890.8 / 872.7; errors 0.001 to 0.002 | accuracy unchanged (noise); T_test lower by 28 to 46 C, end 14 h 54 min to 15 h 48 min against 15 h 18 min to 15 h 48 min in base (equal to 30 min earlier); kinds/flags still 0x4x146 results |
| `big_uncoupled` E3R fault "weak element x0.50" (6 rows; P_reach 1.01 to 1.23; T* 913.7) | 889.7 to 926.5 C; K_i 0.023 to 0.032, w_i 0.000 to 0.008; 15 h 24 min to 16 h; guard tripped in 3 of 3 runs | 876.7 to 899.9 C; K_i up to 0.060, w_i up to 0.028 | 869.2 to 878.0 C; **K_i err 0.017 to 0.102 (0.102 and 0.066 above the 0.050 bound), w_i up to 0.027; 4 of 6 end at the 16 h cap in the dwell or relay (quick result); guard tripped in 2 and 1 of 3 runs (noise 0.3 / 0.5)** | same as B5 | worse than base on accuracy and run time (3 of 6 K_i errors up, worst 0.102 against 0.032); fewer guard trips; below T* by 36 to 45 C. These rows are not gated (no gate line moves) |
| `big_uncoupled` m1 weak middle x0.50 | 913.1 C, K_i 0.004 | 891.1 | 873.5, K_i 0.005 | 873.5 | no accuracy change; 40 C lower |
The closed-loop firing accuracy lines of the gated sections (`E3Q closed loop`: overshoot M1 1.91 / 2.12 C, undershoot, misses of the 2 C reach 0 of 5) are identical to base under B6; under B1 and B5 `big_underpowered_top` becomes "of 4" firings (overshoot 1.98 / 2.03 / 2.11) with the gate failures above. **Summary: where B1 moves a weak-element row it is not better than base (cap, gates, equal accuracy); B5/B6 move the heavily weak rows (P_reach over 1.0) 28 to 50 C lower, with equal accuracy on m1 and worse accuracy and cap ends on the E3R `big_uncoupled` fault rows.**

## 4. Sensitivity (`sens/`, `sens/summary.txt`)
Reference = B5 (L 0.95, span 100) on nom cone 6 sensors on, `size_3h_3z_pwr0p7`, `hold_0p86` (e3q), ATSWID (tube study part atswrev).
| variation | nom | healthy rows |
|---|---|---|
| L 0.90 | fires, 976.1 C (same) | **ATSWID moves (1138.6 -> 1120.6 C)**; e3q presets unchanged |
| L 1.00 | same | unchanged (no row has P_reach between 0.95 and 1.01) |
| slope span 60 C | same (976.1 C) | unchanged |
| slope span 150 C | same | unchanged |
| 1 C peak to peak noise, 5 seeds | nom: base ends 1209.8 / 938.7 / 954.4 / 1222.2 (test stop, no dwell) / 1210.5; B5 976.5 / 938.7 / 954.4 / 979.0 / 976.2: **fires and saveable-set levels in 3 seeds, the 2 seeds where base is already lowered by its own detector are unchanged; no seed moves a run that stores a result in base** | ATSWID: base = B5 in all 5 seeds (1138.7 to 1141.2 C); e3q healthy presets: base = B5 under noise 1.0 (their own 5 seeds) |
So the decision does not flip for L between 0.95 and 1.00, for either span, or for 1 C noise; it flips for L 0.90 (ATSWID). L above about 1.01 would stop treating the weakest `big_uncoupled` row (P_reach 1.014) as needing the stop. The cautious slope was not compared with the plain slope in the engine (the table shows both P_reach values, they differ by under 0.01 on the C and N rows, up to 0.17 on the noisy weak rows).

## 5. The `low` bracket (cone 6, sensors on)
Base: climbs to 1220 C in 14 h 30 min; `reach_stop`: "the 90 min dwell no longer fits the 16 h limit", no dwell, REFUSED. With the stop at 1011.8 C (9 h 24 min, B5, B6, fixed 0.80): settle 3 h 04 min (9 h 24 min to 12 h 28 min), dwell 3 h 32 min until the 16 h cap: zone 0 not converged, zone 2 not stationary: "whole-run limit of 16 h reached in the dwell", not soaked, relay skipped. So the 16 h cap against a slow settle plus a 4 h dwell limits it, not the climb.
Lower stops (fixed thresholds on the 10 min P; B5 with `KILN_RE_L2` = 1.0 and 0.75 / 0.72 / 0.70 gives 986.0 C in all three because the rule needs 4 slope values first):
| stop | level (-from 1011.8) | fire | end | result |
|---|---|---|---|---|
| 0.80 (B5) | 1011.8 | 9 h 24 min | 16 h 00 min, not soaked | REFUSED |
| 0.78 | 993.5 (-18) | 9 h 08 min | 13 h 59 min | **SKIPPED x3, saveable on request** |
| 0.75 with P_reach > 1.0 (rule) | 986.0 (-26) | 9 h 01 min | 15 h 36 min, dwell 4 h maximum, zone 0 not stationary | REFUSED |
| 0.77 | 981.6 (-30) | 8 h 58 min | 15 h 28 min, not soaked (zones 0 and 1 not stationary in 4 h) | REFUSED |
| 0.75 | 970.7 (-41) | 8 h 49 min | 14 h 23 min | **on request** |
| 0.73 | 959.2 (-53) | 8 h 39 min | 12 h 54 min | **on request** |
A stop 30 C lower does not make it finish (981.6 and 986.0 fail), one 41 to 53 C lower does (970.7, 959.2), and so does 993.5; the outcome is not monotone in the level (stationarity of the slow bottom and middle zones within the 4 h dwell), so one more point could land either side. Everything above 600 C is extrapolation on this plant.

## 6. Recommendation (measure and rank; the coordinator decides)
1. **B6 with L = 0.95** is the smallest rule that works on these data: it gives nom its saveable cone 6 set (976.1 C), changes no healthy or gated row, moves no gate (e3q 4450/4450, m1 1479/1479, tube 385/0), and leaves high default identical to base (B5 moves it -28 C by its 0.85 branch). It is **not** identical to base: it moves 6 e3q and 7 m1 weak-element rows 28 to 50 C lower (m1 accuracy equal; the E3R `big_uncoupled` fault rows end worse: cap ends, K_i error up to 0.102), so the owner should decide whether a weak element that would otherwise store a result 20 to 40 C higher should be stopped lower.
2. B5 adds nothing over B6 on the data except the 0.85 stop, which moves high default and breaks the same six e3q gates as B1.
3. L between 0.95 and 1.00; 0.90 is too low. The gap is thin on the upper side (1.014) and the C side is set by a single row (ATSWID, 0.933).
4. The low bracket needs its own rule (a lower stop, section 5); the reach test does not give it one.

## 7. Not done
No stop-decision budget estimate (B4 type) combined with B5; plain versus cautious slope not run in the engine; no one-zone (per-zone) rows (no large one-zone HR-C case); the weak-row accuracy was read from the harness K_i / w_i errors and the gated closed-loop lines only; no kiln run, no target build, no stack or DRAM measurement, no negative test (nothing shipped); the E3R `big_uncoupled` rows are not gated, so a gate for them would need a ruling. Scratch engine in worktree `atp4scr` (removed); the patch text is the only engine change kept.
