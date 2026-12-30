# AT-HEADROOM P3b / P4 measurement: stationarity tolerance for a low-duty zone, and a time-aware headroom threshold

Study only: no shipped code changed, no harness print committed, nothing here is kiln-verified. Base = origin/dev at ee0f05363 (this worktree's HEAD). Every number about a level above about 600 C on the `ownerkiln` plant is
extrapolation (four loss brackets, `OWNERKILN_MODEL.md`; the plant's own true-hold table converges only up to about 900 C, see section 3). Effects under 0.5 C or 0.02 cone are noise; the firing target is +-0.35 cone.
Durations of an hour or more are written "h min". The coordinator makes the design decisions; this file measures and ranks.

## 0. Method and files
One scratch engine build (a second worktree, removed at the end), switched by environment variables, so one build serves as the base and as every candidate (unset = bit-identical base; checked: `sim_at_m1` output of A1, A2, A3 equals base byte for byte, the `ownerkiln` rows that no candidate touches equal base):
- Part A, `KILN_STAT=1|2|3` in `aaz_stationary` (`autotune_allzones_ident.c`); A3 needs the mean of all zones' last window means, set in `az_ws_dwell_fit_one` (`autotune_engine_allzones_fit.c`) from `w->dwell_u` of every zone with the window length of the zone being judged (the zones' own windows differ by their tau; the engine has no single "all zones window", so this is my choice). `KILN_STAT_LOG=1` prints each judgement.
  `aaz_stationary` is the only stationarity test: `az_ws_dwell_fit_one` calls it (the mirror), and so does `aaz_dwell_balance`; one change covers both. The P2 window mean `dz_wmean` is unchanged.
- Part B, the HR-C scratch patch (`data/atheadroom/hrc_scratch_not_adopted.patch.txt`; its last hunk needed a one-line re-apply by hand because `az_dwell_finish` gained a line) plus `KILN_HRC_RULE=2|3|4` choosing the multi-zone threshold: B2 0.80 if the elapsed time at the judged window (n_samples x 10 s) >= 8 h else 0.85; B3 0.85 falling linearly to 0.80 between 6 h and 9 h; B4 0.80 if elapsed + `az_ws_est_remaining_s(w, mean last good reading, false, false)` > `AUTOTUNE_AZ_RUN_CAP_S` (16 h), else 0.85. B1 = `KILN_HRC_THR=0.85`; `hr80` = `KILN_HRC_THR=0.80`. The per-zone (one-zone) form keeps its 0.85 in every rule.
- Patch texts (LF): `data/atheadroom/p3b/stationarity_A1_A2_A3_scratch.patch.txt` (Part A only), `data/atheadroom/p3b/p3b_p4_scratch_engine_all.patch.txt` (everything, on top of origin/dev).
- B4 estimate used, exactly: `az_ws_est_remaining_s` (the display/start estimate, `autotune_engine_allzones_fit.c`): the climb from the current mean reading to the nominal T_test at the commanded rate with the checkpoint curve cap and the arrival cap, plus the expected settle (`az_ws_settle_expected_s`), `AUTOTUNE_AZ_DWELL_EXPECTED_S` (4 h) and `AUTOTUNE_AZ_RELAY_EXPECTED_S`. It is not the stop-decision estimate (`az_ws_est_decision_s`, which has no settle term and uses the checkpoint rate); that one was not tried.
- Scripts (regenerate): `data/atheadroom/p3b/scripts/run_rows.py` (ownerkiln `at`/`at,fire` rows for a config list, parallel), `run_std.py` (the three standard harnesses), `detail.py` (one row with the scratch prints and the plant's true hold table), `an_std.py` (row-by-row harness diff with the HR-C fire window), `an_hold_err.py` (accepted hold duty against plant truth), `summ.py` (compact row table). Build: `build_host_tests.ps1 -Only '^(sim_tube_study|sim_realexec|sim_at_e3q|sim_at_m1) '` with `KILN_TUBE_PART=zzz KILN_E3Q_ONLY=zzz KILN_M1_ONLY=zzz` (builds, runs nothing real; the build "fails" on those filters, the exes are fine).
- Data: `data/atheadroom/p3b/rows/<config>/` (row summaries of every ownerkiln row, plus the HR-C and dwell prints of the Part B rows), `fire/` (sim_realexec rows, sensors on), `fire_ctoff/`, `onezone/`, `detail/` (true hold, dwell verdicts, `stat_log_A1_high_cone6.txt`), `std/` (verdicts, FAIL lines, diffs, changed-row TSVs with fire windows).

## 1. Part A: stationarity tolerance (rule P3b)
Candidates: A1 tolerance max(2 % of the last window mean, 0.005 duty); A2 max(2 %, 0.010 duty); A3 max(2 %, 2 % of the mean of all zones' last window means).

### 1.1 What changes (all runs of `sim_at_e3q`, `sim_at_m1`, `sim_tube_study` default, 3-zone and 1-zone ownerkiln, sensors on)
| where | A1 | A2 | A3 |
|---|---|---|---|
| `sim_at_m1` | byte-identical to base (1479 / 1479) | identical | identical |
| `sim_at_e3q` | byte-identical to base (4450 / 4450 PASS) | no result kind or flag changes; 6 rows end their dwell 600 s to 1200 s earlier (`small_tau30_pwr1p5` x3, `small_tau60_pwr1p5` x3), K_i err 0.037 -> 0.037, 0.026 -> 0.024, 0.030 -> 0.031, 0.021 -> 0.022, 0.025 -> 0.024, 0.037 -> 0.037 (all noise) | 10 blocks of `asym_unc_power70` (the same seeds in several sections) change, the dwell 600 to 1200 s shorter; the run that hit the 16 h cap in the relay (kinds 3/3/3, flags 0x80108, 16.0 h; two blocks) now ends at 15.8 h "relay measured" (flags 0x40108); K_i err 0.025 -> 0.033 and 0.034 -> 0.037 (gate 0.050); w_i err 0.002 -> 0.001 |
| `sim_tube_study` default | byte-identical (385 checks, 0 failed) | 1 row changes (`atswing2` dead element 910 C: dwell 7800 s -> 6000 s, the run now ends by "no response to heater switching in 3 relay cycles" instead of the "drifted >25C" check); **1 gate fails** | identical (385, 0 failed) |
| ownerkiln 1-zone rows (`--zones 1`, 4 brackets x 2 levels) | identical | identical | identical (the one zone is a high-duty zone; the one-zone rows end by the relay) |
| ownerkiln 3-zone, nom / low, both levels; asrun cone 6; high default | identical | identical | identical |
| ownerkiln 3-zone **high, cone 6 level** | **REFUSED x3 -> SKIPPED x3, saveable on request** | same, 30 min earlier | same as A2 |
| ownerkiln 3-zone **asrun, default level** | 14 h 56 min -> 14 h 26 min (still SKIPPED x3, on request) | same | same |

Gates that move (not re-pinned; `std/`): A1 none. A2: `sim_tube_study.c:4853` (`atswing2: dead element, reading noise 2.0 C, 910 C: ended by the "drifted >25C from setpoint" check`; was passing, now reason "no response to heater switching in 3 relay cycles"; 385 / 0 failed -> 385 / 1 failed); e3q: only a KNOWN FAIL value shifts (`small_tau60_pwr1p5 e3y_over_raw_abs` 9.4844 -> 9.4922, bound 11.3813, status unchanged). A3: `sim_autotune_e3q.c:1394` and `:1371` (`asym_unc_power70` and `@fitfail`: "exactly 2 fired runs Accept would refuse", got 2 -> 1), `:1648` (`k_shift asym_unc_power70 cap_runs` "has a hit: remove the entry"); e3q verdict PASS 4450 / 4450 -> FAIL 4446 / 4449. The A3 movement is an improvement of the run (16 h cap -> done at 15.8 h) that the pinned counts do not know.

### 1.2 The high-bracket middle zone and the cone 6 row it belongs to
Base: the middle zone's last two window means 0.22421 and 0.21929 (a fall of 0.00492 duty in 51 min) fail 2 % of 0.21929 = 0.00439. The cone 6 row of the high bracket is itself a run at 931 C (the production HR (`hr_fired`) stops the climb at 931 C, not at cone 6's 1222 C).
- A1 accepts it: tolerance max(0.00439, 0.005) = 0.00500 against 0.00492, a margin of 0.00008 duty (`detail/stat_log_A1_high_cone6.txt`): the acceptance of this row is that thin. A2 and A3 accept with a wide margin and also stop the dwell 30 min earlier (3 h 30 min, all three zones then stationary and converged).
- Cone 6 level row, high, sensors on: REFUSED x3 [refused_not_soaked], 14 h 36 min -> SKIPPED x3 [tangent_l], flags cp_unconverged|cp_no_curve|hr_fired|dwell_done|relay_skipped, **saveable on request**: A1 14 h 36 min, A2 and A3 14 h 06 min. Kp/Ti bottom/mid/top A1 0.0192/4019, 0.0061/19543, 0.0196/2514.
- Cone 6 firing of that set through `sim_realexec` (h10, sensors on): A1 cone error bottom/mid/top **-5.66 / -5.81 / -6.98, 15 h 07 min, trips 0, finished short (guard 4 drift end, peak 1108 C)**; A2 and A3 -5.77 / -5.94 / -7.09, 15 h 08 min, trips 0. The same row in base fires the saveable default-level set: -5.01 / -5.04 / -6.34, 14 h 46 min. So the new cone 6 set is saveable but the high bracket cannot reach cone 6 either way (the top zone's true hold reaches about 1.0 duty near 1000 C, extrapolated: a plant limit, not a gain limit); the cone 6 set fires 0.65 cone (A1) to 0.75 cone (A2/A3) shorter than the default-level set already saveable. Sensors off: the cone 6 set (931 C) faults at 13 h 03 min (A1) / 13 h 06 min (A2, A3) on guard 1 "heating failed" at about 1080 C with 4 trips, like the base default-level set (13 h 35 min).
- nom cone 6 is an abort at 14 h 17 min (never reaches the settle), low cone 6 ends at a reach stop: Part A cannot change them (identical in all three).

### 1.3 Accuracy of the accepted hold duty (u_inf stored) against plant truth
Truth = the plant's `m1_hold_u` table at the run's T_test, linear between the two nearest converged points (800 and 900 C for the 931 C row, 700 and 800 C for 805 C; extrapolated beyond 900 C on this plant, so 931 C is a 31 C extrapolation). `scripts/an_hold_err.py`, `detail/`.
| row, zone | truth | base u_inf (error) | A1 | A2 / A3 |
|---|---|---|---|---|
| high cone 6 (931 C), bottom | 0.801 | 0.8048 (+0.0040) | 0.8048 (+0.0040) | 0.8067 (+0.0059) |
| middle | 0.211 | 0.2052 (-0.0058, -2.7 %) | 0.2052 (-0.0058, -2.7 %) | **0.2016 (-0.0094, -4.4 %)** |
| top | 0.916 | 0.9260 (+0.0103) | 0.9260 (+0.0103) | 0.9340 (+0.0183, +2.0 %) |
| asrun default (805 C), middle | 0.168 | 0.1673 (-0.0011) | 0.1626 (-0.0058, -3.4 %) | 0.1626 (-0.0058) |
| asrun default, top | 0.994 | 1.0033 (+0.0094) | 1.0028 (+0.0089) | same |
Reading: in both rows the zone that is now accepted earlier stores a hold duty 0.004 to 0.009 duty lower than the base fit (the run stops while the fit is still rising toward its asymptote). Worst found: **-0.0094 duty (-4.4 %) on the middle zone, A2 and A3 (A1: -0.0058)**; in `sim_at_e3q` the K_i error worst is 0.037 (A3, `asym_unc_power70`, gate 0.050; base 0.034). The base row itself already carries -0.0058 (-2.7 %) in the high row and +0.0103 on the top zone (plant truth is itself extrapolated there).
Analytic ceiling: for a duty that decays toward its asymptote with the window 0.3 tau, the last window mean is still 2.9 x (the accepted window difference) from the asymptote, so the accepted window mean can be off by up to 0.014 duty (A1), 0.029 (A2); and A3's tolerance is 0.013 (2 % of a 0.645 mean) for every zone, up to 0.037 on a 0.21 zone (17 % of its hold). The engine stores the fitted u_inf when it converged, the midpoint with the window mean when it did not (P2), so the real error is smaller than this ceiling; it was not reached in any run measured.
Meaning for the feed-forward: the hold duty is the zone's feed-forward at the hold level. For the middle zone K = (931 - 8.5) / 0.211 about 4370 C per unit duty, so an error X is X x 4370 C open loop (0.0058 -> 25 C; 0.0094 -> 41 C). The closed loop removes most of it through the proportional term (Kp 0.0061 duty/C: steady offset X / (Kp + 1/K) = 0.9 C for 0.0058, 1.5 C for 0.0094) and the rest through the integrator (Ti 19 500 s, slow). The firing rows cannot show it (the plant never reaches the cone), so it is an estimate, not a measurement; the 0.1 cone difference between the A1 and A2 firings of the same row (-5.66 vs -5.77) is the only measured trace.

### 1.4 Ranking, Part A
1. **A1** (max(2 %, 0.005 duty)): accepts the high-bracket middle zone, changes nothing else anywhere in m1, e3q, tube study or the one-zone rows, moves no gate; worst stored-duty error found equals base's (-0.0058, -2.7 %); ceiling 0.014 duty. Risk: the row it fixes passes by 0.00008 duty; any small move of the plant makes it fail again. The absolute floor is the same for every zone, so a 0.2-duty zone gets a 2.3 % tolerance and a 0.8-duty zone is unchanged.
2. A2: accepts with margin, but moves one tube-study gate (`sim_tube_study.c:4853`), shortens six e3q dwells, ends the high row 30 min earlier at -0.0094 duty (-4.4 %) on the middle zone; ceiling 0.029 duty.
3. A3: also accepts with margin, moves three e3q gates and the e3q verdict, and its tolerance grows with the kiln's total duty, not the zone's: 0.013 on a 0.21 zone (6 %), the largest ceiling. Not recommended.
Which of them makes nom or low saveable at cone 6: none (they do not reach a settle at the cone 6 level, section 2).

## 2. Part B: a time-aware headroom threshold
### 2.1 Where HR-C fires, per rule: the standard harnesses (base = KILN_HRC unset)
Rows that move (T_test by more than 0.5 C, or state or flags), fire window = elapsed time at the firing 10 min window; "hold" = true hold max at the level, from the harness. Full rows with each firing: `std/<harness>_<config>_changed_rows.tsv`.
| preset (harness) | base T_test (true hold) | fire window | 0.80 / B2 / B3 | 0.85 / B1 | B4 |
|---|---|---|---|---|---|
| `size_3h_3z_pwr0p7` (e3q, 5 rows; healthy) | 1105.0 (0.819) | 13 h 20 min | -18.7 C | unchanged | -18.7 C |
| `hold_0p86` (e3q, 10 rows; healthy) | 1086 to 1101 (0.836 to 0.855) | 13 h 20 to 27 min | -21 to -24 C | unchanged | -21 to -24 C |
| `ATSWID 22000 J/C` owner row (tube study; healthy) | 1138.6 (0.837) | 9 h 29 min | -18.0 C | unchanged | unchanged |
| `big_underpowered_top` (e3q 10 rows, m1 6 rows; weak element) | 1098 to 1101 (0.832 to 0.836), m1 905 to 968 (0.859 to 0.877) | e3q 11 h 00 to 12 min; m1 9 h 48 min to 11 h 14 min | e3q -11.5 to -26 C; m1 -28 to -53 C | e3q -1.5 C (5 rows), m1 -6.8 to -39 C | as 0.85 |
| `big_uncoupled` E3r fault rows (e3q 6 rows) and weak middle x0.50 (m1) | 890 to 926 (0.817 to 0.868); m1 913 (0.849) | 9 h 46 min to 10 h 24 min | -39 to -71 C; m1 -60 C | -4.5 to -28 C; m1 -22 C | as 0.85 |
| `big_coupling_strong` weak top x0.62 (m1) | 1103 (0.922) | 11 h 15 min | -47 C | unchanged | unchanged |
**B2 and B3 are identical to 0.80 on every standard row** (31 / 8 / 1 changed rows in e3q / m1 / tube study): every firing of the harnesses is between 9 h 29 min and 13 h 27 min, so B2's 8 h switch and B3's 6 h to 9 h ramp are always on the 0.80 side. **`size_3h_3z_pwr0p7` and `hold_0p86` (healthy) fire latest (13 h 20 to 27 min), the ownerkiln nom (8 h 59 min) and low (9 h 24 min) earlier, the weak-element rows in between (9 h 46 min to 11 h 15 min), and the healthy ATSWID row at 9 h 29 min (also moved by 0.80, B2 and B3):** a threshold that falls with elapsed time cannot protect the healthy rows and move nom; the order is the reverse. B4 spares the tube-study row and the weak-element rows (budget fits at 0.85 there) but not `size_3h_3z_pwr0p7` and `hold_0p86` (at 13 h 20 min the estimate says the remaining climb, settle, 4 h dwell and relay do not fit in 16 h, though those runs end within the cap in base: the estimate is conservative).
Gates (harness verdicts, vs base e3q 4450 / 4450 PASS, m1 1479 / 1479, tube 385 / 0): 0.80, B2, B3: e3q FAIL 4436 / 4441 (`big_underpowered_top false_trigger`, `size_3h_3z_pwr0p7` x2 "exactly 2 fired runs Accept would refuse (got 1)" at :1394 and :1371, :1550 pinned coverage, :1648 k_shift entry resolves); 0.85: e3q FAIL 4446 / 4452 (`big_underpowered_top` at :1392 "at least 5 gated firings (got 4)", :1394, :1369, :1371, two :1091 gates); B4: FAIL 4434 / 4443 (the union of those, 9 failing checks). m1 and the tube study pass everywhere.

### 2.2 ownerkiln rows (3 zones, cone 6 level 1222.2 C stated, sensors on and off; `rows/`)
Fire window (n x 10 s), level, end state, run time, kinds, saveable. Sensors on and off are identical on nom, low and high; asrun differs only in being NOT DONE at 8 h 59 min with sensors off in every config (as base).
| bracket | base | 0.85 (B1) | 0.80 = B2 | B3 | B4 |
|---|---|---|---|---|---|
| nom | NOT DONE (t_test_budget, abort), 14 h 17 min, 1210 C, REFUSED x3, no | HR-C at 9 h 35 min, 1000.1 C (P 0.862): DONE 16 h 00 min (cap), REFUSED x3 not soaked, no | 8 h 59 min, 962.5 C (P 0.815): DONE 14 h 31 min, SKIPPED x3, **on request** | 9 h 01 min, 964.5 C (P 0.818, thr 0.80): DONE 14 h 44 min, SKIPPED x3, **on request** | as 0.80 (8 h 59 min, 962.5 C): 14 h 31 min, **on request**; the estimate at the first window 8 h 32 min: 8 h 32 min + 7 h 30 min = 16 h 02 min, over the cap by 134 s |
| low | DONE 14 h 30 min, 1220 C, reach_stop, REFUSED x3, no | 10 h 06 min, 1059.8 C (P 0.861): DONE 14 h 06 min, dwell_none, REFUSED x3, no | 9 h 24 min, 1011.8 C (P 0.813): DONE 16 h 00 min, not soaked, REFUSED x3, no | same as 0.80 | as 0.85: 10 h 06 min, 1059.8 C, 14 h 06 min, REFUSED, no (estimate 15 h 49 min < cap at that window) |
| high | DONE 14 h 36 min, 931 C (production HR), REFUSED x3 not soaked, no | same | same | same | same |
| asrun | DONE 9 h 59 min, 887 C reach_stop, REFUSED x3, no; sensors off NOT DONE | same | same | same | same |
Default level rows (948.5 C) also move (HR-C fires there too): nom 14 h 32 min SKIPPED -> 0.80/B2 908.2 C at 8 h 14 min (14 h 19 min, on request), B3 920.9 C (QUICK x3, on request, 15 h 09 min), B4/0.85 unchanged; low default REFUSED -> SKIPPED on request under 0.80/B2 (932.9 C, 14 h 23 min) only; high default 948.5 -> 873 C (0.80), 900 C (B2), 890 C (B3, REFUSED not soaked), 920 C (0.85, B4); asrun default 805 -> 773 C (0.80, on request), 787 C (B3, on request, 14 h 23 min), NOT DONE under 0.85/B2/B4 (13 h 32 min, 793 C, REFUSED). Not part of the cone 6 requirement, listed in `rows/*/*_default_hrc.txt`.
**Verdict for the ownerkiln cone 6 rows:** only the 0.80 level gives nom a saveable set (0.80, B2, B3, B4); no rule gives low one (0.80 reaches the cap at 16 h 00 min not soaked, 0.85 leaves it unconverged).
Cone 6 firing (sim_realexec, h10, sensors on) of each saveable cone 6 set (all are nom): 0.80 = B2 = B4: cone error bottom/mid/top **-0.03 / +0.04 / -0.85, 16 h 40 min, trips 0**; B3 -0.04 / +0.03 / -0.86, 16 h 36 min, trips 0. Sensors off: the same numbers, trips 0. The top zone is 0.85 cone short (target +-0.35). Reference: the base's own saveable set for nom is the default-level one (948.5 C), fired -0.10 / -0.02 / -0.91, 16 h 13 min, trips 0 with sensors on; **with sensors off that set faults at 10 h 34 min (guard 1, 4 trips, -7.2 cone)** (`fire_ctoff/`): so with sensors on the HR-C cone 6 set gains 0.06 cone on the top zone (above the 0.02 noise, below the 0.35 target), with sensors off it turns a faulted firing into a finished one. (Part of the gain is that the sensors-off default-level run fails on a plant limit that the lowered T_test avoids; this is extrapolation above 600 C.) For the other rows the set fired is the default-level one (low: +1.22 / +1.12 / +0.76 cone, 13 h 54 min, over-fired; high: -5.0 to -5.3 cone; asrun -22.4 cone); not new sets.

### 2.3 Combined rows (A1 or A2 with B2 or B3; sensors on and off; `rows/A1B2`, `A1B3`, `A2B2`, `A2B3`)
| combination | nom cone 6 | low cone 6 | high cone 6 | asrun cone 6 |
|---|---|---|---|---|
| A1 + B2 | as B2 (962.5 C, 14 h 31 min, on request); fired -0.03 / +0.04 / -0.85, 16 h 40 min | as B2 (REFUSED, 16 h 00 min) | **saveable on request**, 14 h 36 min, fired -5.66 / -5.81 / -6.98, 15 h 07 min (sensors off: faults 13 h 03 min, 4 trips) | as base |
| A1 + B3 | as B3 (964.5 C, 14 h 44 min); fired -0.04 / +0.03 / -0.86, 16 h 36 min | as B3 | as A1 + B2 | as base |
| A2 + B2 / A2 + B3 | as A1 + B2 / B3 | same | saveable on request, 14 h 06 min, fired -5.77 / -5.94 / -7.09, 15 h 08 min | as base |
In the combined rows A and B do not interact: nom and low are unchanged by A, high is unchanged by B (its production HR fires first).

### 2.4 Ranking, Part B (against the hard requirement "no healthy preset moves")
1. **B1 (0.85 always)** is the only rule that keeps `size_3h_3z_pwr0p7`, `hold_0p86` and the ATSWID row still; it moves only weak-element rows (-1.5 to -39 C) and does not make nom saveable (16 h cap).
2. B4 (budget): keeps the tube-study row and every weak-element row at 0.85's result, gives nom its saveable set, but still moves two healthy presets by -18.7 and -21 to -24 C, because its estimate over-predicts the remaining time at 13 h 20 min; and nom passes by 134 s of estimate (0.4 % of the 16 h cap), a fragile decision. It is the only rule that separates nom from low, but not healthy from weak.
3. B3, B2: identical to 0.80 on every row measured; fail the requirement the same way; B3 fires at a slightly higher level on nom (964.5 vs 962.5 C, run 13 min longer).
No time-based rule measured can both move nom and spare the healthy presets: two of the three healthy rows fire at 13 h 20 to 27 min, later than nom (9 h), so a threshold that falls with time gives them 0.80; the third (ATSWID, 9 h 29 min) fires about when nom does, so no time threshold separates it from nom either. A rule that only lowers the threshold early (not measured, not in the brief) would spare them; whether that is meaningful is a design call, not mine.

## 3. Limits
- Everything above 600 C on `ownerkiln` is extrapolation; its true hold table (`HOLD true at ... C`) does not converge above about 900 C (NOCONV), so the hold errors at 931 C are 31 C beyond the last converged point; nom's 962.5 C is beyond it as well.
- Part A's A3 uses the window length of the zone being judged for every zone's mean; a different convention would change its numbers.
- B4 used the display estimate (`az_ws_est_remaining_s`); the stop-decision estimate (`az_ws_est_decision_s`) was not tried. The multi-zone threshold only was varied; the one-zone form (0.85) was not, and no one-zone Part B row was run (no large one-zone HR-C case exists).
- The std harness runs of Part B used the first scratch build; the ownerkiln rows of Part B and the combinations used a second build that only changes the scratch print prefixes (same engine decisions: base rows of both builds agree).
- Sensors-on and -off rows of Part A were run with sensors on only (per the brief) plus the sensors-off `fire` rows for the A candidates.
- Hand re-apply: the HR-C patch's `az_dwell_finish` hunk was re-applied by hand; the dwell print now also shows `wmean`.
- No target build, no stack or DRAM measurement, no negative test (nothing shipped).

## 4. P3b was built, reviewed and NOT ADOPTED (2026-12-25)
Built: stationary when the window means differ by at most max(2 % of the last mean, 0.005 duty). Patch text: `data/atheadroom/p3b_build/p3b_floor_not_adopted.patch.txt`; floor scan 0.0050 to 0.0090: `data/atheadroom/p3b_build/ownerkiln_3zone_scan_summary.txt`. The standard sims were byte-identical at 0.0050 and the high bracket's cone 6 level result (test at 931 C) became saveable on request. An independent review then fired that result, which the measurement above had not done. Host-simulated, extrapolated above 600 C. Cone error bottom / mid / top:

| High bracket, set | Sensors | Cone 6 | Cone 04 |
|---|---|---|---|
| cone 6 level, newly saveable | on | -5.66 / -5.81 / -6.98 | +0.12 / 0.00 / -0.22 in 18 h 51 min |
| default level (saveable today) | on | -5.01 / -5.04 / -6.34 | +0.22 / +0.14 / -0.11 in 17 h 24 min |
| cone 6 level, newly saveable | off | guard 1 fault at 13 h 03 min | **guard 1 fault at 17 h 36 min** |
| default level (saveable today) | off | guard 1 fault at 13 h 35 min | finishes in 17 h 24 min, +0.22 / +0.14 / -0.11 |

Reasons for the ruling:
1. The refusal protects the user. The new set is worse than the default-level set in every column, and without current sensors it faults a cone 04 firing that the default-level set finishes. The accepted middle zone's whole model is poor (tau 65,145 s against 48,341 s), not only its hold duty.
2. The zone was not settled: it counted as converged with its last window mean (0.2193) and its fit (0.2052) 6.9 % apart and was still falling. The 3 % agreement test is applied only to unconverged zones.
3. The result depends on noise: refused again at 0.1 C reading noise, accepted at 0 and 0.3 C.
4. Low test levels get worse. Over 16 presets at 150 to 700 C, 41 of 576 rows change; the worst-zone K error grows by more than 0.5 point in 19 and improves in 3, and these results are stored without a request (`size_6h_2z` at 400 C: dwell 3 h 30 min to 2 h 10 min, K error +4.5 % to +8.3 %). The standard sims test only high levels and did not show it.

If this is taken up again: let a floor act only at the 4 h dwell maximum or the 16 h cap, require the 3 % agreement of any zone that passes through it, and fire the result before proposing it.
