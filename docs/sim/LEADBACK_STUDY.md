# LEADBACK: the lead back-off follows a falling laggard down (host sim, 2026-12-26, measurement only)

Host simulation only (`sim_realexec`: the real profile executor and guards, one tick per simulated second; no kiln, board or hardware was touched). Base: origin/dev `f4fac06b1`. Every number is a sim measurement. The candidates exist only as scratch patch text (`data/leadback/leadback_proto.patch.txt`, switch `LB_MODE`); no shipped source changed.
Data, runners, tables: `docs/sim/data/leadback/` (`lb_run.py` runner, `lb_width.sh` / `lb_sub.sh` drivers, `lb_groups.py` / `lb_cmp.py` / `lb_tab.py` tables, `lb_trace.py`, `rows/` every result CSV and table). Gains and presets as in `docs/sim/data/c10g4/c10g4_run.py` (gains L, kiln maximum 1355 C, `RX_MAX_H` 60 h, large 40 h, small 24 h).

## Answer

The pull-down is real and reproduced: with the lowest zone 9 to 12 C low (or weak) the back-off reference `wzr_low_c` follows the laggard down, the leads are cut 18 to 22 C and the kiln cools; today 20 of 270 firings fault (guard 4 or 1) and 91 under-fire a non-slipped zone by more than 0.35 cone. The best candidate is (d), a floor under the reference at the shared setpoint minus the ramp-lock band (25 C): it cures 32 of today's out-of-band rows (14 fault rows end, ownerkiln2 cone 6 and cone 10 at 8 to 12 C included), causes no new lead over-fire and about 3 percent more relay edges, but it also moves 15 rows materially the wrong way and creates 3 new faults on one weak-top plant, so it is not ready to land and ownerkiln3 (cone 6 and 10) stays 3 to 8 cones short with every candidate.

## 1. Reproduction and mechanism (today, `rows/trace_mechanism.md`)

Slip = `RX_FAULT=tcstep` from the first second, top zone reading X C low (constant). Cones are true heat work, bottom/middle/top; the slipped zone carries its own error (a reading 12 C low is about +0.8 cone at cone 6) which no back-off rule can remove, so all scoring below uses the two non-slipped zones.

| Row (100 % power) | today | trace |
|---|---|---|
| ownerkiln2 cone 6, -12 C | guard 4 at 11.41 h (top) | setpoint 1112.8 reached at 10.8 h; leads cut -18.7, -19.4, -20.8, -21.6 C (hourly 0.2); bottom 1097 -> 1094 C, top 1084 -> 1081 C, top 31 C under at the trip |
| ownerkiln2 cone 6, -8 / -9 C | finishes -0.12 / +0.05 / -0.12 (release at 14.4 h) | the same cut, the kiln recovers |
| ownerkiln2 cone 10, -8 / -10 / -12 C | guard 4 at 18.0 / 18.8 / 20.2 h | plant tops out near 1160 C |
| ownerkiln3 cone 6, -8 / -10 / -12 C | guard 4 at 11.07 / 11.68 / 12.78 h | |
| ownerkiln3 cone 10, no slip | guard 4 at 17.48 h (the C10G4 row) | back-off -18.0 at 17.0 h, -20.4 at 17.3 h, top 1148 -> 1145.9 -> 1144.8 |
| ownerkiln2 cone 04, -12 C | finishes short (-0.97 / -0.89 / -0.85) | |

Mechanism (from the `lock`, `bo*`, reading columns): near the plan peak, `weak_release_lead_tick` takes `low = wzr_low_c`, the lowest reading among the held-back candidates (`profile_executor_ramp_assist.c:1465`, rewritten on every tick that has a candidate), and sets each lead's setpoint to `low + 10 C` (`:1488`). The leads are cut, the coupled heat to the laggard drops, the laggard reading falls, `low` follows, the cut deepens (the offset only returns at 3 C/min). Nothing in the rule limits the depth.

## 2. How wide (270 firings per variant, `rows/width_*`, sensors on)

Plants: `ok2` ownerkiln2, `ok3` ownerkiln3, `large` size_6h_3z, `small` size_90min_3z, `ok2_wt85` / `large_wt85` the weak-top plants of WEAKTOP_STUDY (top element at 85 % power, `RX_WEAK_FRAC`); cones 04, 6, 10; element power 100, 90, 80 %; top reading 0, 5, 8, 10, 12 C low from the start.

Today, by outcome (k = both non-slipped zones within 0.35 cone, u = under by more, o = over, F = fault, U = unfinished at the cap; the finished-short count is inside k/u):

| Group | k | u | o | F | U |
|---|---|---|---|---|---|
| slip 0 C (54) | 29 | 16 | 1 | 1 | 7 |
| 5 C | 30 | 16 | 0 | 3 | 5 |
| 8 C | 29 | 15 | 0 | 4 | 6 |
| 10 C | 22 | 20 | 0 | 5 | 7 |
| 12 C | 16 | 24 | 1 | 7 | 6 |
| ok2 (45) | 19 | 21 | 1 | 4 | 0 |
| ok3 | 7 | 31 | 0 | 7 | 0 |
| large | 33 | 12 | 0 | 0 | 0 |
| small | 18 | 1 | 0 | 0 | 26 |
| ok2_wt85 | 13 | 22 | 0 | 5 | 5 |
| large_wt85 | 36 | 4 | 1 | 4 | 0 |
| cone 04 (90) | 59 | 20 | 0 | 3 | 8 |
| cone 6 | 36 | 29 | 1 | 7 | 17 |
| cone 10 | 31 | 42 | 1 | 10 | 6 |

Faults grow with the slip (1, 3, 4, 5, 7 of 54), fall with power (15, 3, 2 at 100, 90, 80 %), and sit on ok2, ok3, ok2_wt85 and large_wt85. Most u rows at 80 and 90 % power and all `small` U rows are the plant (cannot reach the cone, or 24 h cap) with or without a slip; they do not move with any candidate. Not the slip's doing: `ok3` cone 04 at 12 C trips guard 3 at 2.05 h (2 rows, every variant); noted, not examined. Without current sensors (54 firings: ok2, ok3, large x 3 cones x power 100, 80 % x slip 0, 8, 12 C, `rows/nosensor_*`) 40 fault today on guard 1, 13 are within band, and no candidate changes that (13 / 10 / 10 / 10 within band, 40 / 40 / 40 / 41 faults for today, a, d, a+d): sensorless kilns are limited by something else (G4FOLLOW_STUDY 12.5).

## 3. Candidates (`rows/groups_table.txt`, `rows/cmp_table.txt`, `data/leadback/leadback_proto.patch.txt`)

Switch `LB_MODE` bits, all default 0 = today. (a) bit 1: while the back-off is engaged `wzr_low_c` only rises (ratchet, review prototype). (b) bit 2: it may fall at most `LB_RATE` 0.1 C/min. (c) bit 4: a lead's back-off setpoint is never below its own reading (no cooling of a lead, only no further climb). (d) bit 8: `low >= target_c - LB_FLOOR` (25 C = the ramp-lock band; the setpoint-side limit). (e) my own, bit 16: the back-off is released while the laggard is more than 5 C below its best reading since the engagement (the kiln is falling: the cut is only hurting) and returns when it is within 2.5 C. Combinations by adding bits.

Cured = today's non-slipped worst zone above 0.35 cone (or fault) and now within it; regressed = now above 0.35 and at least 0.25 cone worse than today (moves across the 0.35 line of less than 0.25 are not counted).

| Variant | rows | within 0.35 | under | over | fault | unfinished | cured | regressed | new faults | time h | relay edges | lead over (rows >+0.35, today 2) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| today | 270 | 126 | 91 | 2 | 20 | 31 | | | | | | 2 |
| a ratchet | 270 | 137 | 92 | 2 | 15 | 24 | 24 | 5 | 1 | -0.06 | +2.3 % | 2 |
| b fall 0.1 C/min | 270 | 129 | 99 | 2 | 16 | 24 | 15 | 5 | 1 | -0.06 | +0.9 % | 2 |
| c no cooling | 270 | 125 | 119 | 2 | 3 | 21 | 26 | 22 | 0 | -0.49 | +0.5 % | 2 |
| **d floor 25** | 270 | **141** | 100 | 2 | 9 | 18 | **32** | 15 | 3 | +0.13 | +2.8 % | 2 |
| d floor 15 | 270 | 131 | 116 | 2 | 2 | 19 | 26 | 31 | 0 | -1.38 | -5.6 % | 2 |
| d floor 35 | 270 | 132 | 93 | 2 | 18 | 25 | 9 | 2 | 1 | -0.06 | +0.1 % | 2 |
| a + c | 270 | 126 | 116 | 3 | 3 | 22 | 27 | 23 | 0 | -0.45 | +0.8 % | 3 |
| d25 + c | 270 | 129 | 119 | 3 | 2 | 17 | 30 | 26 | 0 | -0.56 | -0.7 % | 3 |
| a + d25 | 270 | 142 | 99 | 2 | 9 | 18 | 32 | 15 | 3 | -0.09 | +1.6 % | 2 |
| e release | 270 | 122 | 93 | 2 | 20 | 33 | 8 | 9 | 3 | -0.05 | 0 % | 2 |
| e + d25 | 270 | 141 | 102 | 2 | 8 | 17 | 30 | 10 | 2 | -0.37 | +0.7 % | 2 |

Time is the mean end-time change over rows that finish both ways; relay edges is the mean change of the on-edge count over rows that end (finish or finish short) both ways. Spread between zones (finished slip rows): mean 0.52 today, 0.54 for d, a+d and e+d25 (max 1.66 to 1.96, all on the slipped plants). Over-firing of the leads: none of the candidates adds a lead above +0.35 cone except the two with (c) (one row each); the largest lead error of any finished row is +1.18 for every variant. The leads do not over-fire because the heat-work end rule (`weak_release_exec_tick`) ends the heating when the lead excess meets the laggard's shortfall; the measured cost of every candidate is instead a bottom or middle lead that ends 0.1 to 0.4 cone lower, because the leads ran hotter earlier and the end rule fires sooner (large plant, cone 6, power 90 and 80 %: bottom -0.28 to -0.34 today, -0.40 to -0.66 with d).

Slip rows of the 29 groups that are healthy today (finished, within 0.35 at slip 0; 116 rows): within band 85 today, 90 a, 83 b, 84 c, 96 d25, 97 d15, 88 d35, 97 a+d25, 96 e+d25; fault 11 today, 8 a, 7 b, 2 c, 5 d25, 4 a+d25, 4 e+d25; regressed a 3, b 2, c 10, d25 4, d15 11, d35 0, a+d25 4, e+d25 1.

What each does on the reference rows (`rows/repro_table.txt`, 100 % power; fin = finished, short = finished short, F = fault):

| Row | today | a | b | c | d25 | a+d25 |
|---|---|---|---|---|---|---|
| ok2 cone 04, -12 C | short -0.97 | fin -0.06 | short -0.80 | fin +0.24 | fin +0.24 | fin +0.24 |
| ok2 cone 6, -12 C | F g4 11.41 h | short -5.0 | short -6.3 | fin -0.12 | fin -0.12 | fin -0.12 |
| ok2 cone 10, -8 C | F g4 18.0 h | short -7.6 | short -8.0 | short -7.1 | fin -0.09 / +0.13 / -0.13 | same |
| ok2 cone 10, -12 C | F g4 20.2 h | F g4 | F g4 | short -6.5 | short -7.2 | short -7.2 |
| ok3 cone 6, -8 C | F g4 11.07 h | short -6.0 | F g4 | short -3.0 | short -4.6 | short -4.6 |
| ok3 cone 6, -12 C | F g4 12.78 h | F g4 | F g4 | short -3.8 | F g4 12.86 h | F g4 |
| ok3 cone 10, no slip | F g4 17.48 h | F g4 | F g4 | short -6.9 | short -7.5 | short -7.5 |
| ok2_wt85 cone 6, -12 C | F g4 12.91 h | F g4 | F g4 | fin -0.10 | fin -0.08 | fin -0.08 |
| ok2_wt85 cone 04, -12 C | short -3.55 | fin +0.08 | short -3.35 | fin +0.01 | fin +0.12 | fin +0.12 |

Reading it. (d) and (c) fix the ownerkiln2 and weak-top rows; (a) and (b) are weaker (the reference is still lowered by the first drop). On `ok3` nothing reaches a firing within band: the faults become "finished short" at -3 to -7 cones, which is the plant (ownerkiln3 tops out near 1160 C above 951 C extrapolated, the middle zone is off), not the back-off alone; (c) is the least bad there (-3.0, -3.8) because the leads are not cooled at all. (c) costs the most elsewhere (26 and 22 regressed: leads that are never cooled over-run the end rule's balance, -0.5 h, large_wt85 cone 10 at 80 % goes from +0.29/+0.25/-0.62 to +0.27/-1.25/-2.16). (e) alone does little (the flip-flop of the release); with (d) it has the fewest regressions of the cures (10) but 2 new faults, not clearly better than (d).

New faults of (d) (3 of 270, all `large_wt85`, `rows/width_m8_c*.csv`): cone 6 at 100 % with a 5 C slip: guard 1 at 7.87 h (today finishes at 17.05 h, +0.01 on the leads); cone 10 at 90 % with a 12 C slip: guard 4 at 15.71 h; cone 10 at 80 % no slip: guard 1 at 24.9 h. In the cone 6 trace the shared setpoint stays at 1112.8 C while the top (weak, 85 %) sits at 1090 to 1099 C; top duty goes to 0 at 7.7 h with the leads backed off to the floor depth (-13 to -15 C); the guard 1 deferral covers the held-back candidate only, and I did not trace why the zone is no longer deferred. This must be understood before a landing.

## 4. Real faults against today, with (d) floor 25 (`rows/fault_m0.csv`, `rows/fault_m8.csv`, `rows/fault_compare.txt`)

ok2, ok3, large at cone 6; dead element, welded relay, thermocouple pulled, detached, slid 0.3 / 0.1 / 0.05 C/min, frozen; at 600 C and at the start of the peak hold; sensors on and off: 96 rows. The 16 ok3 "hold" rows never inject (the fault clock needs a dwelling peak segment, none exists), so 80 are informative.

| | rows |
|---|---|
| identical verdict and trip time (within 0.02 h) | 83 |
| same verdict, time within 0.03 h (ok2 slid 0.05 C/min, guard 4 11.149 -> 11.177 h, on and off) | 2 |
| same verdict (finished), run ends 0.5 h earlier (8 ok3 sensors-on hold rows, which never inject, and the ok3 welded relay at 600 C, which finishes unharmed both ways: the unaffected firing is just faster) | 9 |
| same verdict, later: `large` thermocouple pulled at 600 C, sensors off, guard 1 at 7.93 h -> 8.77 h | 1 |
| **verdict changes: `large` thermocouple pulled at 600 C, sensors on** | **1** |

The verdict change: today guard 1 at 13.73 h (top -38.9 cone); with (d) the run ends FINISHED at 11.93 h with the top still at 763 C (-40.5 cone). The pulled thermocouple is not noticed earlier (guard 1 needs 9 h after the injection today); the leads reach the plan before that guard can act. Dead, welded, detached, frozen and the slides are unchanged. Detail not measured: K4 open and the small plant.

## 5. Recommendation

Do not land a candidate yet. If the owner wants the pull-down closed, the candidate to finish is **(d)**, in `weak_release_lead_tick` (`firmware/KilnFW/App/drivers/control/profile_executor_ramp_assist.c:1465`):

```
if (cand_low < 1.0e8f) { float ref = cand_low; const float fl = ex->target_c - PROFILE_EXECUTOR_RAMP_LOCK_BAND_C; if (ref < fl) ref = fl; ex->wzr_low_c = ref; ex->wzr_nocand_s = 0.0f; }
```

(the scratch version in the patch file uses an env floor of 25 C; the ramp-lock band is the constant `PROFILE_EXECUTOR_RAMP_LOCK_BAND_C`, `profile_executor.h:384`; the zone-specific `EXEC_RAMP_LOCK_BAND_C(zi)` would need a zone). Effect: a lead is never held more than 15 C below the shared setpoint by a laggard (25 C band minus the 10 C back-off).
Before it can land:
1. Trace and fix the 3 new `large_wt85` faults (guard 1 / guard 4 on the weak top itself).
2. Decide the bottom or middle lead that ends 0.1 to 0.4 cone lower (under-fire is as bad as over-fire); a floor of 20 may trade this against the cures (floors 15 / 25 / 35 behave very differently: 31 / 15 / 2 regressed, 26 / 32 / 9 cured; not swept at 20 or 30).
3. Rule on the pulled-thermocouple row (finished instead of guard 1 at the plan's end).
Unit tests (`test_profile_executor_prestart.c` next to `test_wzr_review_delta`, lines 16958 to 17169): (i) a falling laggard cannot pull the reference below `target - 25 C`; (ii) a laggard above the floor behaves exactly as today (reference = laggard); (iii) the offset at the floor equals `floor + 10 - setpoint`; (iv) the stale-reference test keeps passing (no candidate for a long time); (v) edge: laggard exactly at the floor; each negative-tested with `tools/negtest.ps1`. Host check: the 270-row matrix (`lb_width.sh`) must show 0 new faults and 0 rows regressed by 0.25 cone or more on the healthy groups.
Relevance to the real kiln's 5 to 8 C top-thermocouple step: at 5 and 8 C today 3 and 4 of 54 rows fault, none of them ownerkiln2 cone 6 or cone 04 (they finish); the faulting 5 to 8 C rows are ownerkiln3 cone 6 and 10, ownerkiln2 cone 10, the weak-top ownerkiln2 at cone 10, and two large weak-top rows (cone 04 at 80 % power, cone 10 at 90 %; guard 1).

## 6. Not measured

Seeds beyond 0 (sensor noise off in these rows except the plant's own 0.3 C), slip on the bottom or middle zone, steps that reverse, a pause (the PAUSEFIX case), power below 80 %, floors between the three swept, the autotune run (`at_run` skips the back-off), one-zone kilns (the back-off needs two zones), real current-sensor faults with (d), K4 and the small plant for the real-fault set, the e3q presets other than large and small, and anything on a kiln: ownerkiln3 above 951 C is extrapolation. The large plant's lead over-fire of +1.18 cone (top, slipped, `large` cone 10 at 12 C) is the slip itself, not the back-off.
