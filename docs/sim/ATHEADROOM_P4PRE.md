# AT-HEADROOM P4-PRE: measuring the open points of rule HR-C before it is built

Host simulation only, no board, no kiln. Base commit 3dea77fcb (holds the plant `ownerkiln`, `ATC6_STUDY.md`, `ATHEADROOM_DESIGN.md` and package P1, the relay fall-back).
**No production code is changed by this commit.** HR-C was built as a scratch patch (`data/atheadroom/hrc_scratch_not_adopted.patch.txt`, two files, 115 lines), run, and reverted before the commit.
What is committed besides this note: test-harness prints in `firmware/KilnFW/App/test/sim_tube_study.c` (`KILN_TUBE_KP=1`, `KILN_OWNERREAL_CFG`), the patch text, the data and the analysis scripts
(`data/atheadroom/p4pre/`). Everything above about 600 C on `ownerkiln` is extrapolation in four loss brackets (OWNERKILN_MODEL.md); every number about a level above 600 C is a sim prediction on one of them.
Rows: `ownerkiln_rows.py` environment (three zones, kiln maximum `KILN_TUBE_KILNMAX=1355`, stated level 1222.2 C, wizard settings, real guard mode, sensor on = `KILN_TUBE_CT=1` plus `KILN_ATHIGH_RELIEF=1`).
Times of an hour or more are in hours and minutes. Effects under 0.5 C are ignored.

## 0. How HR-C was built (scratch) and what the switches do
`az_hrc_judge()` in `autotune_engine_allzones.c`, called at the end of `az_climb_detect` (so the existing detectors keep the first word), one `uint16_t` counter plus one print counter in `az_ws_t`.
Exactly the design: every sample once `climb_n >= AZ_CLIMB_MIN_SAMPLES` (20 min), 10 min windows of `cw_t / cw_d / cw_c`; h_k = mean delivered duty - LS slope of the reading / k'; U = mean of h_k;
P_k = u_cp,k / mean(u_cp) x U; judged only if every zone has k' > 0 and a finite u_cp > 0, no held sample (`cw_h`) in the window, and some zone's mean commanded duty >= 0.95; fires when P = max P_k >= threshold for 60 samples
(10 min) in a row; a sample with no judgement leaves the count. Firing sets `fire_pending` and `t_fire_c` = the fired zone's last good reading (never above T_test), as `az_climb_detect` does, so the run goes to settle there
(flag HR_FIRED; the new informational flag HR_HEADROOM of the design is NOT in the scratch, so the rows' flags read `hr_fired`). With one zone or no checkpoint: per-zone form max_k h_k at 0.85 (k' = `kp_use`, else the bring-up value).
Environment (scratch only): `KILN_HRC=1` switches the rule on (unset = the base engine, bit-identical: the nom no-fire row reproduces the base 14 h 17 min abort), `KILN_HRC_THR` (default 0.80) the multi-zone threshold,
`KILN_HRC_THR1` (default 0.85) the per-zone threshold. It prints U, P_k, the window values and the count every 10 min (`HRC n=...`) and `HRC FIRE`. The same switch prints the per-zone dwell verdicts at the dwell end (`HRC DWELL_FINISH`).
A fire time is `n x 10 s` (n = `n_samples`; checked against the SETTLE start of each row).
Because HR-C is off without `KILN_HRC`, one build served as the base and as both thresholds; the standard harnesses (m1, e3q, tube study, witness) were run base, 0.80, 0.85 from that build.

## 1. What k' is (task 1)
Test-harness print `KILN_TUBE_KP=1` (committed) writes, every 5 min, the engine's own per-zone values (units C/s per unit duty):
- **`kp_use`** (`w->kp_use[k]`): the checkpoint fit. `az_win_kprime` = `aaz_kprime` over the last 10 min window of ramp 1 (reading slope and delivered duty), against the hold duty u_cp at T_cp. It exists only from the checkpoint on, and is then constant to the end of the run. This is the design's k'.
- **`kcold`** (`gb[k].kprime_cold`): the bootstrap PI's k' (`kprime_c_per_s`), latched the first time the zone is 100 C above ambient (about 110 to 120 C) and frozen. The only k' before the checkpoint; what HR-R would use.
- **`kgb`** = 1 / a3 of the online grey-box fit (a3 = the coefficient of the reading slope, duty per C/s): what the production climb detector's metric uses. It is a different quantity (the fit has a second, filtered node and a loss term), refitted every 10 min, and exists once the first fit is accepted (about 500 C).
The plant (`ownerkiln`, ok4 structure) refuses `sim_kiln_linearise`, so the TRUE k' is not available; the three engine values are compared with the TRUE hold duty instead (`m1_hold_u`, uniform reading, with the plant's 1105 C current-rise factor that `m1_setup` applies; it converges only up to about 1000 C, NOCONV above).

### The values (nom, `data/atheadroom/p4pre/rows/t1_nom_nofire.txt`; low in `t1_low_nofire.txt`)
| Quantity | Bottom / mid / top | When |
|---|---|---|
| kcold (nom and low, same plant to 600 C) | 0.0744 / 0.1263 / 0.1103 | latched at about 120 C, then constant |
| kgb nom | 0.091 / 0.137 / 0.110 (507-523 C), 0.111 / 0.150 / 0.158 (at T_cp, 920-936 C), 0.098 / 0.130 / 0.138 (1000 C), 0.103 / 0.176 / 0.153 (1150 C) | refits, not constant |
| **kp_use nom** | **0.0870 / 0.0756 / 0.0966** | checkpoint, constant afterwards |
| kp_use low | 0.0850 / 0.0835 / 0.0850 | checkpoint |
| kgb low | 0.109 / 0.152 / 0.155 (T_cp), 0.100 / 0.129 / 0.132 (1021 C), 0.100 / 0.134 / 0.138 (1128 C) | refits |
| designer's reconstruction (nom) | 0.087 / 0.087 / 0.099 | |
u_cp (the checkpoint holds) are 0.750 / 0.282 / 0.788 (nom) and 0.733 / 0.268 / 0.746 (low): the design used 0.750 / 0.281 / 0.791 and 0.736 / 0.263 / 0.750.
**Against the designer's reconstruction:** bottom and top agree (0.0870 and 0.0966 against 0.087 and 0.099); the middle zone is 0.0756, 13 % under the reconstructed 0.087. The effect on U is small (the middle zone's h moves by 0.028, U by 0.009).
**With temperature:** kp_use does not move (one value from the checkpoint); kcold is a cold value and is 15 % under (bottom), 67 % over (mid), 14 % over (top) kp_use; kgb moves by 10 to 30 % between 500 C and 1150 C and sits 25 to 100 % over kp_use.
The true k' at 1000 C and 1150 C could not be measured here (see above). What can be said is how well each value predicts the hold.

### Which value HR-C should use, from the numbers (`u_vs_true_tables.txt`)
U with each k', against the true mean hold duty of the three zones at the same mean reading (nom, tube tau 60, the row HR-C runs on):
| mean reading | U with kp_use | U with kcold | U with kgb | true mean hold | P top (kp_use) | true top hold |
|---|---|---|---|---|---|---|
| 936.5 C | 0.596 | 0.621 | 0.665 | 0.607 | 0.774 | 0.836 |
| 959.0 C | 0.620 | 0.649 | 0.691 | 0.624 | 0.805 | 0.865 |
| 981.1 C | 0.642 | 0.672 | 0.706 | 0.641 | 0.834 | 0.895 |
| 992.3 C | 0.652 | 0.682 | 0.715 | 0.650 | 0.847 | 0.911 |
low: U (kp_use) 0.566 / 0.589 / 0.612 against true 0.579 / 0.595 / 0.611 at 938 / 964 / 989 C (`u_vs_true_tables.txt`).
At the fired window of nom (962.5 C) U = 0.624 and the dwell that followed measured the three zones at u_inf 0.784 / 0.226 / 0.871 (mean 0.627): U is 0.5 % low.
- **kp_use gives a common-mode U within 2 % of the truth** (-1.8 % to +0.3 % on nom, -2 % to 0 on low). kcold is 4 to 5 % high, kgb 10 to 15 % high. A U error of +0.03 (kcold) moves P by +0.04 and the level by about 30 C earlier; kgb would fire at the very first judged window (P 0.864 at 936 C, 15 C above T_cp): unusable. A 20 % error in k' moves U by about 0.04, P by 0.05 and the fired level by about 38 C (the design's figure: 50 C).
- **HR-C should use `kp_use`** (the checkpoint fit), with kcold only as the per-zone fall-back of the no-checkpoint form (not tested for accuracy here: HR-R is not built).
- **The split is the larger error.** P of the top zone is 0.062 BELOW its true hold duty on nom at every temperature from 936 to 992 C (0.774 against 0.836, 0.847 against 0.911) and 0.041 to 0.047 below on low; at the fired level of nom (962.5 C) P = 0.815 against the harness's true top hold 0.870. The design's measured 0.05 holds. A threshold of 0.80 therefore stops where the top zone's TRUE hold is 0.85 to 0.87, a threshold of 0.85 where it is 0.90 to 0.92 (nom 1000.1 C: 0.922). If the aim is 0.85 true hold, the threshold for the bias seen here would be 0.79 on nom and 0.81 on low.
Caveats: kp_use is one measurement per run (a bad checkpoint window would carry through the whole climb); the true k' is not known; above 600 C the plant is extrapolation.

## 2. HR-C rows (task 2a): ownerkiln, cone 6 level, kiln maximum 1355 C
Sensor on and off give the SAME result on every bracket that reaches the climb (the rule never reads the current sensor; the no-sensor guard 1 never trips because the run leaves the climb earlier). `T*` = the level the harness's oracle (`m1_truth`) prints; it did not change with the kiln maximum
(947.7 / 1011.8 / 887.5 / 830.9 C, the same values as at 1300 C: the search runs from T_cp to the plant's nominal test level and does not depend on the kiln maximum). "True hold max" = the plant's true largest zone hold duty at the level chosen (`m1_truth`).
| Bracket | Thr | HR-C fires | Level chosen (zone) | Oracle T* | True hold max at the level | End | Run flags | Zone results | Saveable |
|---|---|---|---|---|---|---|---|---|---|
| nom | 0.80 | 8 h 59 min | 962.5 C (top) | 947.7 | 0.870 | DONE 14 h 31 min, soaked, dwell 3 h 10 min | cp_no_curve, hr_fired, dwell_done, relay_skipped | SKIPPED x3 [tangent_l; top also two_point] Kp / Ti 0.0183 / 4194, 0.0065 / 16715, 0.0195 / 3401 | **on request** (sensor on and off) |
| nom | 0.85 | 9 h 35 min | 1000.1 C (top) | 947.7 | 0.922 | DONE 16 h 00 min at the 16 h limit in the dwell, not soaked | ..., not_soaked, relay_skipped | REFUSED x3 [refused_not_soaked] | no |
| low | 0.80 | 9 h 24 min | 1011.8 C (top) | 1011.8 | 0.850 | DONE 16 h 00 min at the limit, dwell 3 h 37 min, not soaked | ..., not_soaked, relay_skipped | REFUSED x3 [refused_not_soaked] | no |
| low | 0.85 | 10 h 06 min | 1059.8 C (top) | 1011.8 | 0.905 | DONE 14 h 06 min, no settle within 4 h: no dwell | cp_no_curve, hr_fired, dwell_none | REFUSED x3 [refused_dwell_none] | no |
| high | 0.80 and 0.85 | does not fire: the existing climb detector fires first (8 h 37 min) | 931.1 C | 887.5 | 0.922 | DONE 14 h 36 min, dwell 4 h cap, not soaked | cp_unconverged, cp_no_curve, hr_fired, dwell_done, not_soaked, relay_skipped | REFUSED x3 [refused_not_soaked] | no (as today) |
| asrun | 0.80 and 0.85 | not reached: the run stays in RAMP (never reaches T_cp 918.8 C); HR-R's case | none | 830.9 | n/a | sensor on: DONE 9 h 59 min reach_stop at 887 C, REFUSED x3 [refused_reach_stop]; sensor off: NOT DONE 8 h 59 min, guard 1 trip (ESP zone 2, rose 0.69 C in 5 min at 879.1 C, true nodes 907 / 907 / 882 C) | | | no |
Both thresholds give the same first window: the rule is judged from 20 min into the climb (about 935 C) and P rises about 0.0013 per C (nom 0.774 at 936 C to 0.847 at 992 C), so a threshold step of 0.05 is 40 C of level.
Rows: `data/atheadroom/p4pre/rows/r_<bracket>_ct<on|off>_t<80|85>.txt` (trimmed: all HRC windows, every 30 min of the timeline, results).
**The no-sensor rows.** The base rows trip guard 1 at 13 h 22 min (nom, true 1218 / 1226 / 1207 C) and at 8 h 59 min (asrun). With HR-C nom (both thresholds) leaves before the 1217 C band: no trip at all (sensor off: same end as sensor on). asrun is not helped (HR-R needed: the run never reaches the checkpoint).
**Against the design's estimate.** Fire at 8 h 59 min and 962.5 C (design: 8 h 35 min, about 950 C), low 9 h 24 min and 1011.8 C (design 9 h 00 min, 990 C). The levels are 12 C and 22 C above the design's, because the engine's middle-zone k' is 0.0756 (not 0.087) and the real windows are noisier than the 5 min timelines; the low level lands exactly on the oracle T*.
**Acceptance (a) of the design:** nom stores a saveable result at 0.80 in both sensor settings, no trip, under 16 h, true hold 0.870 (inside 0.75 to 0.90): met. At 0.85 nom is not met (0.922, REFUSED). low: no worse than today (nothing is stored today either): met at both. high: unchanged.

### 2b. Firing with the nom 0.80 set (`sim_realexec`, h10 cone 6, `RX_KILN_MAX=1355`, sensor on and off; `data/atheadroom/p4pre/fire/`)
| Set | End | Cone error bottom / mid / top | Peak sensor node | Trips |
|---|---|---|---|---|
| nom 0.80 result (962.5 C, SKIPPED x3, saveable on request), sensor on | finished 16 h 40 min | -0.03 / +0.04 / -0.85 | 1192 / 1193 / 1178 C | none |
| the same set, sensor off | finished 16 h 40 min | -0.03 / +0.04 / -0.85 | 1192 / 1193 / 1178 C | none |
Reference (OWNERKILN_MODEL.md rows): the dwell-only set of the 910 C autotune gives -0.10 / -0.02 / -0.91 (sensor on) and faults on guard 1 at 10 h 34 min (sensor off); the design's gate is "within 0.35 cone where the plant reaches cone 6 with oracle gains, never further than the 910 C dwell-only firing": bottom and mid are inside 0.35, the top zone is 0.85 short, which is 0.06 CLOSER than -0.91 and 0.16 further than the design's quoted -0.69.
**The top shortfall is a reach limit.** `HWSTAT`: the top zone's heater was on 89 % of the 16 h 40 min with one continuous pulse of 45,279 s (12 h 34 min) at full power; the bottom zone was on 92 % with a pulse of 25,011 s; the middle zone 53 % (max pulse 96 s). The top zone at full power cannot follow the profile in the last climb (peak 1178 C of a 1222 C target); no gain set fixes that on this plant bracket (extrapolation above 600 C). The no-sensor firing does not trip (unlike the dwell-only 910 C set).
No other row has a saveable set (nom 0.85, low and high are REFUSED), so there is no other firing.

## 3. The healthy kilns (task 2c): what HR-C changes on rows the design says it must not lower
Standard harnesses built from the same scratch build; base, 0.80, 0.85. Files `data/atheadroom/p4pre/healthy/`. The design's hard gate: no row whose dev run ends at its stated or nominal T_test changes T_test by more than 0.5 C unless the true maximum hold at dev's T_test is over 0.85.
| Harness | Base | 0.80 | 0.85 |
|---|---|---|---|
| `sim_at_m1` | 1479 / 1479 checks | 1479 / 1479 | 1479 / 1479 |
| `sim_at_e3q` | PASS 4442 / 4442 | FAIL 4428 / 4433 (5 checks) | FAIL 4437 / 4442 (5 checks) |
| `sim_tube_study` (default parts) | 380 checks, 0 failed | 380 checks, 0 failed | 380 checks, 0 failed |
| `sim_witness` | 304 checks, 0 failed, 1 known MISS | the same | the same |
`sim_witness` does not run the autotune engine: HR-C cannot change it (identical output). The tube study default run changes one row at 0.80 only: `ATSWID 22000 J/C` (owner plant, bottom bias 0.06): T_test 1138.6 -> 1120.6 C (true hold 0.837 -> 0.814), no result kind change, no check fails.
**sim_at_m1 (default run): rows where HR-C fires or changes a result** (`m1_changed_rows.txt`; all other 217 blocks, including `size_20min_1z`, `size_90min_3z`, every `big_uncoupled` default row, are bit-identical):
| Row | dev T_test (true hold max) | 0.80 | 0.85 |
|---|---|---|---|
| big_underpowered_top (top x0.78) | 968.2 (0.872) | 940.2 (0.834), relay now runs | unchanged |
| top x0.74 | 936.4 (0.874) | 890.8 (0.811) | 929.6 (0.864) |
| forced no-fit (the (i) fall-back) | 925.6 (0.859) | 890.8 (0.811) | unchanged |
| top x0.70 | 904.6 (0.877) | 852.0 (0.804) | 865.6 (0.823) |
| big_coupling_strong + weak top x0.62 | 1103.0 (0.922) | 1055.7 (0.858) | unchanged |
| **big_uncoupled, weak middle zone x0.50** | **913.1 (0.849)** | **853.2 (0.769): -60 C** | **891.1 (0.819): -22 C** |
All rows but the last are over 0.85 at dev's T_test (exempt). The last row has true hold 0.849 at dev's level: **both thresholds change it by more than 0.5 C** (by the letter of the gate, 0.849 is not over 0.85; the row is a kiln with a deliberately weak element, not a healthy one).
**sim_at_e3q** (`e3q_changed_rows.txt`; 31 changed blocks, the same rows appear in up to four sections):
| Row | dev T_test (true hold max) | 0.80 | 0.85 |
|---|---|---|---|
| size_3h_3z_pwr0p7 (ends at the nominal 1105.0 C) | 1105.0 (0.819) | 1086.3 (0.796): **-18.7 C** | unchanged |
| hold_0p86 | 1086.5 (0.836) and 1101.2 (0.855) | 1062.1 (0.806) and 1080.1 (0.828): -24 C, -21 C | unchanged |
| big_underpowered_top | 1097.9 (0.832) and 1101.3 (0.836) | 1086.4 (0.817) and 1075.2 (0.804): -11.5 C, -26 C | 1097.9 unchanged; **1101.3 -> 1099.8 (-1.5 C, 0.836)** and the result gets worse (relay done -> 16 h limit, not soaked, relay skipped) |
| big_uncoupled, E3r fault rows (weak or dead element, displaced TC; six rows) | 889.8 (0.817), 926.5 (0.868), 895.5 (0.825), 889.7 (0.817), 922.5 (0.862), 896.1 (0.826) | 850.9, 855.5, 855.7, 850.9, 856.7, 854.2: -34 to -71 C | 885.3, 898.6, 887.3, 876.7, 899.9, 888.4: -4.5 to -28 C; the 0.817 and 0.826 rows lose a kind (relay done -> not soaked at the 16 h limit) |
The five failing checks at 0.80: `big_underpowered_top false_trigger`, `size_3h_3z_pwr0p7: exactly 2 fired runs Accept would refuse (got 1)` (twice), the gated-coverage pin, and a k_shift listing entry that now resolves. At 0.85: `big_underpowered_top` `gated_short`, `unsoaked_runs`, `cap_runs`, "at least 5 gated closed-loop firings (got 4)" (twice, once under `@fitfail`).
**Reading of the gate.**
- **0.80 fails it clearly.** `size_3h_3z_pwr0p7` is a healthy preset whose dev run ends at its nominal 1105.0 C with true hold 0.819 (the only row of the harnesses that ends exactly at the nominal level); HR-C lowers it 18.7 C. `hold_0p86` (hold 0.836 and 0.855 at dev's level), `big_underpowered_top` (0.832, 0.836), the tube-study ATSWID row (0.837) and the weak-middle rows are lowered by 11 to 71 C at true holds from 0.81 to 0.85.
- **0.85 passes the gate on every healthy preset** (size_3h_3z_pwr0p7, hold_0p86, ATSWID, every m1 row but one: unchanged) **but not on the three weak-element rows**: `big_uncoupled` weak middle x0.50 (hold 0.849, -22 C), the E3r fault rows at hold 0.817 to 0.826 (-4.5 to -13 C, two lose their relay result), and **`big_underpowered_top` 1101.3 C (hold 0.836, -1.5 C, result worse, five e3q checks fail)**. A kiln whose true hold at dev's level is 0.82 to 0.85 is exactly the case the design called "a hold of 0.80 to 0.85 which HR-C lowers by up to 40 C": 0.85 reduces it to about 1 to 22 C but does not remove it.
- Neither value passes as the gate is written. 0.88 or 0.90 was not measured (at 0.85 nom already stops at 1000 C with true hold 0.922; a higher threshold moves nom beyond the useful range, see 2a). Whether 0.85 is accepted with the listed rows or the gate wording is relaxed for deliberately weakened kilns is a ruling, not a measurement.

## 4. Thermocouple tube lag (task 2d)
The rule uses the slope of the reading. Rows with the same plant and k' but a different thermocouple model (`KILN_OWNERREAL_CFG`, committed harness switch): on `ownerkiln` bare and tube-tau-0 are the SAME plant (the plant has its own tube; `own_defaults` only changes the compensation), so the comparison is uncompensated lag (15 min at 100 C, 2.5 min at 600 C) against the tau 60 compensation, nom, 936 to 992 C (`u_vs_true_tables.txt`):
| mean reading | U uncompensated lag | U tau 60 compensation | true mean hold |
|---|---|---|---|
| about 938 C | 0.599 | 0.596 | 0.608 / 0.607 |
| about 985 C | 0.649 (at 985.1) | 0.642 (at 981.1) | 0.644 / 0.641 |
U differs by 0.003 to 0.007 between the two (under 1 %) and sits 0.009 under to 0.005 over the truth: **the lag does not bias h_k on the climb** (a steady climb's slope is not shifted by a lag, as the design argued). The firing level differs between the two rows only through the rest of the run.
A bare plant: the stock owner kiln (variant 0, nominal) with the bare reading (cfg 0), tube without compensation (cfg 1) and tau 60 (cfg 2), default level 948 C (T_cp about 700 C): U (kp_use) against the true mean hold at about 800 C and 900 to 930 C: bare 0.280 / 0.404 against 0.323 / 0.389 (-0.043, +0.015), tube tau 0 0.319 / 0.398 against 0.329 / 0.382 (-0.010, +0.016), tube tau 60 0.318 / 0.403 against 0.328 / 0.382 (-0.010, +0.021). The bare plant shows the larger error at 800 C, so the lag is not what moves U; this plant is far from the rail (hold 0.3 to 0.45), so it only checks the arithmetic of U, not the rule.
Not measured: lag when the climb starts at low temperature (HR-C starts 20 min into the climb above T_cp, where the lag is under about 5 min).

## 5. The low bracket and its dwell (task 3)
Low, cone 6, HR-C 0.80 (sensor on and off identical): fires 9 h 24 min at 1011.8 C (the oracle level); SETTLE 9 h 24 min to 12 h 28 min (3 h 04 min, the designer's `low_995` proxy: 3 h 20 min); DWELL 12 h 28 min to the 16 h limit (3 h 32 min, `dwell 13000 s` counted to the dwell end at 16 h 00 min).
**It does not become stationary and soaked in time.** The engine's per-zone verdicts at the dwell end (`HRC DWELL_FINISH`, `rows/low_t80_dwellprint.txt`): bottom ok, soaked, NOT converged (u_inf 0.798 from an unconverged fit); middle ok, soaked, converged (0.243); top ok, NOT soaked, NOT converged (u_inf 0.863, the true top hold is 0.850: no headroom). Run flag not_soaked, all REFUSED [refused_not_soaked], stop reason "whole-run limit of 16 h reached in the dwell". So two things stop it: the 16 h limit (the dwell had run 3 h 32 min of its 4 h) and two zones that have not converged (top: not soaked).
The zone duties at the end are still drifting: bottom +0.002 to +0.006 per h (0.782), middle -0.009 to -0.011 per h (0.23), top +0.002 per h (0.836); reading slopes are under 0.005 C/min.
**Separate note, what P3 (wide settle) would do on this row (an estimate from the timeline, not run):** every zone is within 3 C of 1011.8 C and flat (slope under 0.05 C/min over 30 min, duty between 0.01 and 0.95) from 10 h 22 min (the 3 C band as the prompt states it; with the design's 9.4 C band from 9 h 32 min, 8 min after the start of the settle). The dwell would then start 2 h 06 min earlier than the band's 12 h 28 min and the full 4 h dwell would end at 14 h 22 min, 1 h 38 min inside the limit. At that moment the duties' drifts are bottom +0.005 to +0.010 per h, middle -0.002 to -0.009 per h, top +0.002 to +0.010 per h. Whether the zones would then be converged and the top soaked is NOT known: that needs P3 (and the top zone's 0.863 hold is within 2 % of the 0.85 level), so it is a prediction that the wide settle removes the 16 h cut, not that the result becomes saveable.
At 0.85 low goes to 1059.8 C and never settles in 4 h (no dwell result).

## 6. The one-zone form (task 4)
`size_20min_1z` (in `sim_at_m1` and `sim_at_e3q`) and `size_1h_1z_b20` (`KILN_M1_ONLY=atswrev1z`): the per-zone form at 0.85 is judged on every 10 min window of the climb but never fires: the zone's commanded duty stays under 0.95 (rail 0 in all 14 windows of `size_1h_1z_b20`/`size_20min_1z`, P up to 0.40) and the true hold at the nominal level is 0.42. Results identical to the base on every one-zone row in m1 and e3q, at 0.80 and 0.85. No large one-zone plant exists (ONEZ-PLANT is not built), so a one-zone kiln that pins its zone was not tested; all fires of the harnesses (55 `HRC FIRE` lines) are of the multi-zone form.

## 7. What is not known
- The TRUE k' (the plant refuses linearisation); only its effect on U is measured, up to 1000 C.
- The true hold duty above 1000 C on this plant (`m1_hold_u` does not converge): the level-chosen holds come from the harness `m1_truth` at the level, one point per row.
- Whether a threshold between 0.85 and 0.90 passes the gate; 0.88 was not run.
- Everything about the kiln beyond the sim: the four brackets only bound the unknown loss above 600 C; the split bias (0.04 to 0.06) may differ on the real kiln.
- Whether the low bracket's dwell would be soaked with a 4 h dwell from 10 h 22 min (P3).
- No-checkpoint form (HR-R region): nom and asrun rows with one zone, the 1355 C nom row of the design are not run (ownerkiln one-zone is a harness artefact).

## Data and scripts
`data/atheadroom/hrc_scratch_not_adopted.patch.txt` (the scratch engine patch; apply with `git apply`), `data/atheadroom/p4pre/rows/` (`t1_*` no-fire k' rows, `r_*` the HR-C rows, `lag_*` the lag rows, `low_t8*_dwellprint`), `fire/`, `healthy/`, `u_vs_true_tables.txt`, `true_hold_table_nom.txt`, `scripts/` (row driver `row.ps1`, `runexe.ps1`, `fire_row.py`, analysis `an_*.py`, `trim.py`; paths are those of the run on this machine).
Reproduce a row: build `sim_tube_study` with the patch applied (`build_host_tests.ps1 -Only '^sim_tube_study '` with `KILN_TUBE_PART=zzz` to build without running the default part), then `scripts/row.ps1 -Exe <exe> -Bracket nom -Ct on -Tag x -Extra 'KILN_HRC=1;KILN_HRC_THR=0.80;KILN_TUBE_KP=1;KILN_TUBE_TL=1'`.
