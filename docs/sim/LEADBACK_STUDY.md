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

## Round 2 (2026-12-27, host simulation only; base origin/dev `b043a7a03`; nothing shipped changed)

Data and scripts: `docs/sim/data/leadback/rows2/` (every result CSV, `at3_*.csv`, the ceiling runs `ceil_*.txt`), `leadback2_proto.patch.txt` (scratch patch against `b043a7a03`, reverted by hand: switch `LB_MODE` bits 8 floor, 32 G, 64 H, 128 J, ceiling switch `RX_CEIL` / `RX_CEIL_SP`, a diagnostic print), `lb_run.py` (new options `--slipzone`, `--changed`, column `inj`), `lb_at3.py`, `lb_ceil*.py`, `lb_climbs.py`, `lb_rows.py`, `lb2_*.sh` (drivers; paths are the scratch folders of that day). The base moved since round 1: `c0243fb04` (the plateau end now also accepts a sag the peers share) turned many of today's guard 4 faults into finished short, so round 1's "today" and its 3 new faults no longer exist; every number below is re-measured on the new base (today: 20 faults, 106 under, 23 unfinished of 270; floor 25 now cures 26, regresses 14, makes 6 new faults).

### Answer

No candidate passes the gate, so nothing is built: floor 25, and the three new candidates G, H and J, each cure 17 to 30 of the 270 rows and each make 5 to 9 new guard faults, all on `large` and `large_wt85` at cone 10 (or cone 6 at 80 to 90 % power) and on ownerkiln3 cone 6 and 10 at a top slip. The faults are not the back-off: a candidate that keeps the leads warm keeps the laggard climbing slowly or sagging unlike its peers, and the rules that end such a firing as "finished short" (plateau end, `finish_short_g1_end`) refuse it, so guard 4 or guard 1 fires instead. The ownerkiln3 shortfall is partly the plant: at full power from the start of the near-peak window ownerkiln3 reaches cone 6 only 4.5 to 5.5 h later and cone 10 not within 12 h (bottom -0.35 at +14.7 h, top at +20.5 h), but the back-off is the reason the 10 of 21 autotune-gain cone 6 firings that stop at 1092 C stop: floor 25, G and J take all 10 to the cone (-0.2 / +0.15 / -0.8, 20 to 21 h instead of 12.3 h).

### 1. The new faults and the regressions (the mechanism)

New faults of floor 25 on the new base (6 of 270, seed 1: 3 of 142 changed rows): `ok3` cone 6 100 % slip 12, `large` cone 6 80 % slip 12, `large` cone 10 90 % slip 5, `large_wt85` cone 10 90 % slip 12, `large_wt85` cone 10 80 % slip 10 and 12. Round 1's 3 `large_wt85` faults (weak top duty 0 at 7.7 h, guard 1 at 7.87 h) do not reproduce on this base (that row now finishes at 18.28 h); the "duty 0" in the old table was a sampled relay state at the 10 s trace point, not a decision, and the row is not a fault any more. What the four traced rows show (`RXPLATEAU` line, scratch print in `finish_short_plateau_end`: which of the three conditions of the plateau end fails):

| Row (floor 25) | today | with the floor | plateau end condition that fails |
|---|---|---|---|
| `large_wt85` cone 10 80 % slip 12 | finished short, shape ok (own climbs -3.3 4.7 1.9 1.8, peers -0.4 7.8 7.1 5.0 C/10 min) | guard 4 at 26.34 h | shape: the top stops abruptly (3.5 -> 0.4) while the leads, no longer cut, climb 7.6 C/10 min: the stop is not shared with the peers |
| `ok3` cone 6 100 % slip 12 | finished short at 12.78 h | guard 4 at 12.86 h | shape: top falls 1.56 C/10 min, peers 1.24: worse than the peers by 0.32 against the 0.25 allowed (`PLATEAU_PEER_WORSE_C`) |
| `large` cone 6 80 % slip 12 | finishes (25.2 h) | guard 1 at 22.67 h, top rose 1.45 C in 10 min (needs 1.50) | `plateau_trip_ok`: guard 1's current evidence fails; shape is ok |
| `large_wt85` cone 10 80 % | see row 1 | | |

Mechanism: the back-off cuts the leads to the laggard + 10 C, which is exactly what makes the laggard's sag look like a sag every zone shares (the plateau end accepts it as "finished short"). A floor keeps the leads 15 C below the setpoint at most, the laggard then keeps climbing slowly (1.3 to 3.8 C/10 min) or falls on its own, the peers no longer share it, and guard 4 (30 C band, 600 s) or guard 1 (1.5 C per 10 min at full duty) fires with no escape. The rules for that case (`plateau_shape_ok_peers`, `finish_short_g1_end`, guard 1) are not this package's; any candidate that stops the pull-down lands on them.

Regressions (round 1's "bottom or middle lead ends 0.1 to 0.4 cone lower"), worst 5 of the 14 of floor 25 (`rows2/width_m8_c*.csv` against `width_m0`): the six new faults above, `large_wt85` cone 10 90 % no slip (finished -> finished short -2.4 / -2.4 / -3.8, guard 4 drift end), `ok3` cone 6 90 % slip 10 (-3.5 -> -5.2), then the healthy `large` and `large_wt85` rows at 90 to 100 % power ending 0.3 to 0.4 cone lower (`large` cone 6 90 % slip 0: -0.18/+0.21/-0.18 -> -0.52/+0.27/-0.54). Traced on the last: the lead cap of `weak_release_exec_tick` (E >= `WZR_BACKSTOP_EXCESS_CONE` 0.30, reason 2) ends the heating 1017 s earlier (88096 s, E +0.30, S +0.59) than today's equal-miss end (89113 s, E = S = +0.23): the floor keeps the middle lead warmer, its excess reaches the cap before the laggards catch up, and the heating ends with bottom and top 0.3 cone short.

### 2. How much of the ownerkiln3 shortfall is the plant (ceiling, `rows2/ceil_*.txt`)

Ceiling run: from the second the shared setpoint first reaches the start of the back-off window (peak minus 100 C: 1012 C for cone 6, 1076 C for cone 10) all three elements at full duty, no back-off, no guard, no Pico, the run kept going. Cone 6 with an 8 C low top, ownerkiln3 nominal 100 %: window start at 7.4 h. Cone 10, no slip: start 12.6 h. True heat-work cone of bottom / middle / top (negative = short):

| after window start | cone 6 rule on today | cone 6 floor 25 | cone 6 ceiling | cone 10 rule on today | cone 10 ceiling |
|---|---|---|---|---|---|
| +1 h | -12.5 / -12.1 / -12.7 | same | -10.8 / -10.1 / -11.2 | -16.9 / -16.3 / -17.4 | -15.6 / -14.7 / -16.2 |
| +2 h | -9.2 / -8.8 / -9.5 | same | -6.4 / -5.8 / -6.9 | -13.4 / -12.8 / -14.1 | -11.2 / -10.4 / -12.0 |
| +3 h | -7.0 / -6.7 / -7.4 | same | -3.5 / -2.9 / -4.1 | -11.0 / -10.4 / -11.7 | -8.4 / -7.6 / -9.2 |
| +4 h | (ended +3.65 h: -6.2 / -5.9 / -6.5) | -5.7 / -5.6 / -6.2 | -1.6 / -1.0 / -2.1 | -9.1 / -8.5 / -9.8 | -6.4 / -5.7 / -7.2 |
| +6 h | | -4.6 / -4.5 / -5.0 (ended +6.0 h) | +0.8 / +1.3 / +0.2 | (ended +4.85 h: -7.9 / -7.4 / -8.7) | -4.0 / -3.3 / -4.8 |
| +8 h | | | +2.1 / +2.6 / +1.5 | | -2.5 / -1.9 / -3.5 |
| first at cone -0.35 | | | +5.0 / +4.5 / +5.5 h | | +14.7 / +12.2 / +20.5 h |

Read as cones per zone. At the time today's rule ends the firing the ceiling is 4.0 / 4.3 / 3.8 cones ahead on cone 6 (-6.2 / -5.9 / -6.5 against -2.1 / -1.6 / -2.7) and 2.8 / 2.9 / 2.6 on cone 10 (-7.9 / -7.4 / -8.7 against -5.2 / -4.5 / -6.1): that much, at the most, is the rule's doing; the rest (2.1 / 1.6 / 2.7 cones on cone 6, 5.2 / 4.5 / 6.1 on cone 10) is the plant's within that time. If the firing may go on, ownerkiln3 cone 6 reaches the cone at +4.5 to +5.5 h at full power with every zone at 1181 to 1189 C; cone 10 needs 12 to 20 h at 1196 to 1213 C. The leads are not ahead of the plan anywhere in these rows (middle -5.9 cone), so the back-off holds back heat the plan still needs: the lead excess E is negative the whole time, the end rule cannot fire (`E >= 0`), and the back-off serves nothing (candidate J below).

### 3. Candidates (the new ones; switch bits in `leadback2_proto.patch.txt`)

- **G (bit 32), latch release.** The back-off ends for the rest of the segment when every held-back candidate has been at full duty with its reading up less than 1 C in 10 min for 5 min (`LB_GWIN` 600 s, `LB_GRISE` 1 C, `LB_GHOLD` 300 s). Why it should work: a laggard at full duty that no longer rises is not helped by holding the leads at its reading + 10 C; the leads at their plan setpoint give it their heat through the coupling, and the lead cap still ends the heating if they run ahead.
- **H (bit 64), lead frozen at its engagement reading.** A lead's back-off setpoint is never below its own reading at the start of that back-off. Why: leads keep heating the laggard at a constant level and are not cooled further as the laggard falls (round 1's (c) never cooled a lead at all and over-ran the end rule; this one only stops the deepening).
- **J (bit 128), no back-off while the leads are behind the plan.** No engagement while the lead excess `E` (cones, latest evaluation of the end rule) is below 0. Why: with the leads behind the plan the end rule cannot fire, so withholding their heat gains nothing, and it is the part of the back-off that starves the laggard; the back-off keeps its old effect once the leads are ahead.
- Floor 25 (round 1's (d)) re-run on the new base. Floors 20 and 30 were not run (nothing is tuned).

### 4. Matrix and gate (270 rows, 3 workers; seed 1 on the 142 rows that changed under floor 25 or G; slip on bottom and middle: 64 rows, ok2 / ok3 / large / large_wt85, cone 6 and 10, 100 and 90 %, slip 8 and 12; real faults: 96 rows, 56 of them really injected)

| Variant | within 0.35 | under | over | fault | unfinished | cured | regressed | new faults | mean end time h | relay edges |
|---|---|---|---|---|---|---|---|---|---|---|
| today | 120 | 106 | 1 | 20 | 23 | | | | | |
| floor 25 | 140 | 90 | 1 | 15 | 24 | 26 | 14 | 6 | -0.49 | +0.7 % |
| G | 140 | 82 | 2 | 21 | 25 | 20 | 8 | 5 | -0.27 | -1.3 % |
| H | 129 | 97 | 4 | 18 | 22 | 17 | 11 | 6 | -0.37 | +1.6 % |
| J | 136 | 85 | 4 | 23 | 22 | 30 | 23 | 9 | -1.05 | -3.1 % |

Healthy groups (slip rows of the 27 groups that finish within band without a slip): within band 83 today, 97 floor 25, 101 G, 91 H, 94 J; regressed 4 / 0 / 0 / 7; new faults 1 / 0 / 0 / 2.

| Check (floor 25, G; the two best by cures minus regressions minus faults) | floor 25 | G |
|---|---|---|
| seed 1, 142 changed rows: cured / regressed / new faults | 24 / 9 / 1 | 20 / 6 / 3 |
| slip on bottom or middle, 64 rows: cured / regressed / new faults (today 3 faults) | 4 / 12 / 3 | 4 / 1 / 0 |
| real faults, 56 injected rows: same verdict and time within 10 min | 38 | 53 |
| real faults: same verdict, time differs | 13 (up to 4.1 h earlier) | 3 (`ok3` weld at 600 C finishes 1.7 h earlier; `large` pulled at 600 C guard 1 at 16.30 h -> guard 4 at 19.07 h; `large` detached at 600 C guard 1 16.60 -> 16.19 h) |
| real faults: verdict changes | 5: `large` dead element, welded relay and frozen at the start of the hold go from guard 4 / guard 3 / guard 8 faults to FINISHED (22.8 h) | 0 |

Gate result: no new fault or trip: failed by all four (5 to 9). No non-slipped zone over +0.35 cone that was not before: failed by G (1 new row), H (3), J (3); floor 25 passes (0). No healthy row worse by 0.25 cone: failed by floor 25 (14), G (8), H, J. At least 20 cured: floor 25 26, G 20, J 30, H 17. Real faults keep verdict and time within 10 min: failed by floor 25 (5 verdicts) and G (3 times). Nothing was built, no unit test, no target build.

### 5. The 1092 C stop of the autotune-gain cone 6 firings (coordinator's extra rows; `rows2/at3_m0.csv`, `at3_cand.csv`)

The 21 nominal autotune-gain rows of AT_OWNERKILN3 (variant 5, nominal bracket, nominal supply, seed 0 of the firing, gains from `at_ownerkiln3/results/at_rows.jsonl`) plus set L with start 18 C. Today: 5 reach (-0.2 / +0.15 / -0.8, 20.1 to 20.7 h), 10 stop at 1092 to 1096 C as finished short at 11.9 to 12.9 h (-5.9 to -6.1 cones, "plateau end"), 6 (levels 018, 022) fault (ended 18.9 to 22.5 h); set L start 18 C stops at 1109 C, 14.96 h (-3.3 / -3.1 / -3.8).

Trace of `default` seed 0 (12.32 h) and set L start 18 C (14.96 h), last 2 h (`lb_trace`, 10 min steps; mean duty from the 10 s trace):

| | default gains, seed 0, 10.3 to 12.3 h | set L, start 18 C, 12.9 to 14.9 h |
|---|---|---|
| shared setpoint | 1112.8 (segment end, hold 0), ramp lock held | 1129.4, ramp lock held |
| readings bottom / middle / top | 1092 -> 1090 / 1095 -> 1091 / 1085 -> 1082 | 1108 / 1111 / 1100, falling 0.3 C per 10 min at the end |
| mean duty bottom / middle / top | 1.00 / 0.53 / 1.00 | 1.00 / 0.58 / 1.00 |
| back-off | middle -18 to -20 C (from 11.0 h), bottom and top 0 | middle -18 to -20 C |
| end | plateau end (guard 4 band, shape ok: own -0.38 -0.32 -0.29 -0.25, peers -0.39 -0.34 -0.29 -0.27 C/10 min) | the same shape (own -0.29 -0.27 -0.42 -0.23) |

The kiln was not at full power: bottom and top are at duty 1.00, the middle at 0.5 to 0.6 because the lead back-off holds it at the top's reading + 10 C (its setpoint 1092 C against a reading of 1091 C), with the top at 1082 C and falling. Before the back-off (6 to 10 h) the middle already runs at 0.62 with the autotune gains against 0.83 with set L (its fitted K is 3.5 times the other zones' in the autotune result), which is why the autotune-gain kiln is 17 C colder at the same hour; with L's start of 18 C the same happens 2.6 h later. Rule that ends the firing: the plateau end, because the top, 30 C under the held setpoint, sags at the pace of its peers. Rule that makes the sag: the lead back-off (ramp lock only holds the setpoint; the shared setpoint is never lowered). Candidates on these rows: floor 25 and G reach on all 10 stop rows (-0.23 / +0.14 / -0.80, 19 to 21.7 h) and on set L start 18 C (-0.25 / +0.17 / -0.84, 15.5 to 17.7 h); J reaches on all 10 and on set L (-0.22 / +0.20 / -0.81, 14.4 h); H reaches on 8 of 10 (not `04` seed 0 and `06` seed 0). None of them changes the 6 guard 4 faults of levels 018 and 022 (floor 25 ends them 0.5 to 2.8 h earlier, J within 0.1 h, G and H identical); the firing time of the reaching rows rises from 12.3 h to 19 to 21.7 h. No candidate passed the gate, so these are information, not a fix.

### 6. Not measured

Floors 20 and 30; any seed beyond 1 and slip rows with the new faults' neighbours; K4 and the small plant for the real faults; a second ceiling run with the slip at the bottom or middle zone and ownerkiln2; the ceiling on a plant with Pico (the ceiling run has Pico off; the rule-on rows have it on, identical until the window starts); why guard 1's current evidence fails in the `large` cone 6 80 % row (`plateau_trip_ok`, only the failing condition was named); a candidate that also changes `plateau_shape_ok_peers` (not this package); any kiln. The pulled-thermocouple row of round 1 (floor 25, sensors on): now guard 1 at 16.30 h today and guard 4 at 21.6 h with floor 25 (same verdict).

## Round 3 (2026-12-27, host simulation only; base origin/dev `babb8a499`; built, gate passed on the rows below)

Data and scripts: `docs/sim/data/leadback/rows3/` (`<set>_base.csv` is today, `<set>_new.csv` is the rule; sets `width` 270 rows, `seed1` 270, `slipz` 64, `fault` 96, `new` 36, `nosensor` 36, `at3_*` the 22 ownerkiln3 autotune rows, `post_*` 84 faults injected after a deferral could have happened, `v2_width_new.csv` the first variant), `lb3_all.sh` (driver), `lb3_cmp.py` (gate per row), `lb3_extra.py`, `lb3_sum.py`, `lb3_post.py`. Gains directory as in the README (`g3nm_gen.py`, RXPROF 14 to 16 appended).

### The rule as built

1. When a finish-short verdict (guard 4 drift end, guard 1 end of a one-zone kiln, plateau end, stall end) would end the firing while the lead back-off holds a zone back (offset of 1 C or more, zone reading under its setpoint, and that zone has not yet the heat work at which the hold-heat end finishes the firing) the firing is not ended: the back-off is latched off for the rest of the segment, the plateau histories, the stall window and the tripping zone's guard state restart, the trip is cleared. At most once per segment (`leadback_defer_end`, `lb_seg`).
2. The verdict is remembered (`lb_verdict_mask`: the tripping zone and every other zone that read validly, for the rest of the run). A later guard 4 or guard 1 trip on such a zone ends finished short exactly as the old verdict would have, with the plateau shape clause not asked; the current, rail, peer and safety-thermocouple evidence is asked again. Guard 1 on such a zone: with no usable current sensor no current is asked (the old guard 4 verdict had none either); with a sensor, current on half of the window's rail seconds; the "window did not fall" clause is not asked.
3. Lead cap, guard 2, guard 3, Pico unchanged. Rows in which no verdict comes while the back-off is active are byte-identical to today (241 of 270, 241 of 270 on seed 1, 57 of 64, 96 of 96, 36 of 36, 35 of 36).

Holes found and fixed (each a measured new fault of the first build): (a) the deferral usually moves the firing from the ramp segment into the hold segment, and a latch or verdict tied to the segment was gone (3 new faults, ok2 cone 10 slip rows): the verdict is kept for the run, only the back-off latch is per segment; (b) the later guard 1 trip failed "window did not fall" (large_wt85 cone 10 80 % slip 5): not asked for a remembered verdict; (c) a kiln without a current sensor: the old verdict was guard 4, the later trip guard 1, which always needs current (ok3 cone 10 no sensor): not asked for a remembered verdict; (d) the later trip came on another zone than the one that reached the verdict (ok3 cone 6 90 % slip 12 bottom): the verdict stands for every zone that read validly; (e) a deferral on a kiln whose withheld zones already have the heat work only over-fired it (ok3 cone 04 slip 10: +0.04/+0.07 to +0.20/+0.23): a zone that has the hold-heat figure is not counted as withheld.

### Gate (270 rows + seed 1, 64 slip rows, 96 fault rows, 36 healthy rows 100/90/80/70 % on `ok3_1z`, `large`, `small` cones 04/6/10, 36 rows without current sensor on `ok3`, `ok3_1z`, `large`, `small`)

| set | rows | changed | cured to within 0.35 | new fault | within 0.35 worse by more than 0.1 | zone over +0.35 not before (not slipped) |
|---|---|---|---|---|---|---|
| width | 270 | 28 | 17 | 0 | 0 | 0 |
| seed 1 | 270 | 29 | 19 | 0 | 0 | 0 |
| slip bottom/middle | 64 | 7 | 2 | 0 | 0 | 0 (1 slipped zone, below) |
| real faults (600 C, hold) | 96 | 0 | | 0 | | |
| healthy 100 to 70 % | 36 | 0 | | 0 | | |
| no current sensor | 36 | 1 (+0.25 h, still finished short) | | 0 | 0 | 0 |

Row classes today to now: width within 0.35 119 to 136, short under -0.35 99 to 80, fault 18 to 18, seed 1 119 to 138 / 96 to 75; none of the rest moves. The 56 really injected faults of the `fault` set have identical verdict and time (no deferral happens before them). Faults injected after a deferral (`post_*`, 84 rows, 56 really injected in the new run that base never reached, so no pairs): dead element, frozen and pulled thermocouple on zone 0 still end as faults (guard 1 21.3 to 25.1 h, guard 4, guard 8), a sliding thermocouple (0.1 and 0.3 C/min) and a detached one end finished short or as a fault depending on the zone, never over +0.35 on a healthy zone; this is the cost of the waived shape clause and is listed, not hidden. The slipped (low-reading) thermocouple row that over-fires more than today: `large_wt85` cone 10, 90 %, slip -8 on the bottom: true cones +0.94 / +0.28 / -0.50 (today finished short -7.33 / -8.07 / -10.44 at 18.17 h; now finished at 23.99 h). Every other slip row is within +0.35 on all three zones or short.

ownerkiln3, 21 autotune-gain cone 6 firings plus set L (`rows3/at3_*.csv`): the 10 that stopped at 1092 C (-5.9 to -6.1 cones, 11.9 to 12.9 h) now all end at -0.22 to -0.25 / +0.14 to +0.15 / -0.78 to -0.82 (19.8 to 21.7 h, 7.4 to 8.9 h later); set L start 18 C -3.3 / -3.1 / -3.8 at 14.96 h now -0.26 / +0.17 / -0.85 at 18.0 h. The 6 guard 4 faults of levels 018 and 022 and the 5 that reached before are unchanged. 10 of 10 within 1 cone (gate: 8).

### How long may a firing run on

Rows that end finished short anyway: +0.25 to +11.9 h (largest: `ok3` cone 04 80 % slip 12 +11.9 h, `ok3` cone 6 90 % +11.7 h, seed 1 +11.65 h, cone 10 slip 5 +8.2 h; true cones then -1.5 / -1.2 / -1.5, -2.1 / -1.6 / -2.6, -2.4 / -1.8 / -3.3). Rows that now finish: up to +20.7 h (`ok2` cone 10 slip rows, 18 to 20 h today at -7 cones, 36 to 41 h now at -0.1 cones). Rows that do not end inside the harness limit: `ok2_wt85` cone 10 slip 5 (60 h, true cones -0.81 / -0.61 / -0.94, climbing slowly; seed 0 and seed 1) and `large_wt85` cone 10 90 % slip -8 on the middle (40 h limit, today finished short at 38.9 h). So 5 to 9 h is the typical case, not the bound. Opinion: it needs a cap. Suggest the deferral has a time limit of about 12 h after it (the plateau window is restarted, so a kiln that really cannot climb ends by itself at once; the cap only bounds a kiln that creeps), after which the old verdict stands; that would turn the three long rows above into a finished-short end at about -3 cones, still better than today's -7 to -8. Not built: the owner decides the number.

### Not checked

Cone 6 firings with real hardware or a real kiln; ownerkiln2; set `small` and `large` rows with a slip on the middle zone beyond the 64; the cap itself; a deferral during a pause or a power-cut resume in the simulation (only the unit test pins the resets; a resume starts a new run with no latch and the back-off acts as today); the Pico's S-limits are unchanged by construction and were not stressed.

## Round 3 review fixes (2026-12-27, host simulation only; base origin/dev `b155c9cc5` = PAUSEFIX + NOCTHOT; every number below is a new run on the merged tree)

Reviewer's findings, `C:/wt/coord_tools/leadb3_review.md`; rulings of the coordinator. Data: `docs/sim/data/leadback/rows3/` (`<set>_base.csv` origin/dev, `<set>_new.csv` the tree; scripts `lb3_all.sh`, `lb_run.py --set slide1000|step`, `lb4_post.py`, `lb4_brtf.py`, `lb_at3.py`). The study text above (Round 3) is the first build; where it differs, this section wins (the table of 241 identical rows is 242 in its own CSV, and "never over +0.35 on a healthy zone" is replaced by the slide table below).

### The rule as finally built

1. The verdict (guard 4 drift end, guard 1 one-zone end, plateau end, stall end) is deferred only while the lead back-off withholds heat from a zone under its setpoint, and only if no weak-zone release has happened in this run (after a release the schedule no longer waits for the lowest reading, so a low-reading thermocouple is not bounded). Once per run, not per segment: the back-off stays off for the rest of the run.
2. One hour after the deferral (running seconds; pauses and reading gaps do not count) the zone of the verdict must read at least 3 C more (10 minute means); else the verdict stands and the firing ends finished short. The measured gain of good releases and of sliding rows is in the sets below. Asked only while the ramp lock or the arrival wait holds, never in a timed hold or a cool-down.
3. The remembered verdict waives the plateau shape, not the reading: at least 600 C, at most 5 C under the zone's last 5 minute mean, its own last 10 minutes at least -1.5 C, or within 0.5 C of its peers and at least -5 C. The current, rail, peer and one-zone safety-thermocouple evidence of the old verdict is unchanged. Editing the running plan clears the remembered verdict (it was about the old plan); the latch stays.
4. Run-on limit: counted from the deferral in running seconds. From 12 h on, once an hour, the slowest needed zone's missing heat work divided by what it collected in the last hour: more than 24 h ends the firing finished short. Asked only while the ramp lock or the arrival wait holds. No plain 36 h stop (rows in the gate sets run to about 37 h).
5. The deferral is an event (`LEADBACK_DEFER`, code 11, WARN, zone of the verdict, note `lb off z2`), a boolean `deferred` in the `weak_release` object of `/api/profile_exec` (no new field in `profile_exec_status_t`, which stays 1808 B) and one line on the dashboard while the firing goes on ("The kiln is close to its power limit. All zones now get full heat, so the firing takes longer."). The equal-miss end after a deferral also tells the user to check the thermocouples.

### Gate against origin/dev (all rows `*_base.csv` against `*_new.csv`)

| set | rows | changed | cured to within 0.35 | new fault | within 0.35 worse by more than 0.1 | zone newly over +0.35 |
|---|---|---|---|---|---|---|
| 270 rows | 270 | 28 | 17 | 0 | 0 | 0 |
| seed 1 | 270 | 29 | 19 | 0 | 0 | 0 |
| 64 slip rows | 64 | 5 | 2 | 0 | 0 | 0 |
| 96 real faults | 96 | 0 | | 0 | | |
| 36 healthy | 36 | 0 | | 0 | | |
| 36 without current sensor | 36 | 2 (both finish: -0.38 / +0.23 / -0.86 at 24.9 h, -0.38 / +0.22 / -1.31 at 30.4 h) | 2 | 0 | 0 | 0 |
| slide from 1000 C (4 plants x cones 6, 10 x 100/90 % x 0.1/0.2/0.3 C/min x 3 zones) | 144 | 7 | 0 | 0 | 0 | 1 (misread table, Round 3 second review) |
| step 35 C low, 60 C under the peak (54 rows) | 54 | 7 | | 0 | 0 | 0 |
| brtf6slow x1.0 / x1.1 (2 healthy, 24 slides from 1000 C, 12 slides in the hold) | 38 | 0 | | 0 | 0 | 0 |
| 22 ownerkiln3 autotune-gain cone 6 | 22 | 11 | 10 of 10 stopping rows within 1 cone (-0.22 to -0.25 / +0.14 / -0.78 to -0.82, 18.8 to 21.1 h; before 11.9 to 12.9 h at -5.9 to -6.3); set L start 18 C: -0.26 / +0.17 / -0.85 at 18.0 h (before -3.3 / -3.1 / -3.8 at 15.0 h) | 0 | 0 | 0 |

The condition "no deferral after a release" cost the ownerkiln3 rows nothing, so it was not narrowed. No row runs on at the harness limit that did not before (the 53 UNFINISHED rows of the width, seed 1, slip and healthy sets are the same rows as on origin/dev, short plants with a 24 h or 40 h harness limit). The longest ends in the 270 rows are about 37 h. Pause rows (`ok3` cone 6 90 %, a 2 h and a 4 h pause 1 h after the deferral; pauses of 5 and 10 minutes were NOT measured here and fault, see Round 3 second review): no fault; both end finished short at -5.2 / -4.6 / -5.5 cones (origin/dev: finished short at -6.3 / -5.7 / -6.7 at 12.5 h).


## Round 3 second review (2026-12-27, host simulation only; base origin/dev `b155c9cc5`, tip of the first review fixes `6811b49f6`; every number below is a new run)

The second review (`C:/wt/coord_tools/leadb3_review2.md`, with a measured prototype) found two HIGH, five MEDIUM and five LOW points. Rulings of the coordinator: H1, H2, M1, M3 adopted, M2 not built, M4 and M5 and the LOW points done. Data: `docs/sim/data/leadback/rows3s/` (`<set>_dev.csv` origin/dev `b155c9cc5`, `<set>_tip.csv` the first review fixes, `<set>_new.csv` this tree; the old sets `width`, `seed1`, `slipz`, `fault`, `new`, `nosensor`, `slide1000`, `step`, `brtf`: origin/dev is `rows3/<set>_base.csv`, this tree `rows3s/<set>_new.csv`, and the tip is identical to this tree on every row of them). New scripts: `gate_extra.sh` (H2 dropout rows, pause rows), `gate_h1.sh` (H1 rows), `post_cmp.py` and `tabs.py` (comparison tables); the harness has a new switch `RX_DROP_PERIOD_S` / `RX_DROP_LEN_S` / `RX_DROP_ZONE` / `RX_DROP_FROM_S` (a thermocouple that gives no reading for a few seconds every period, default off). Where this section differs from the sections above, this one wins.

### What was changed

1. H1 (a healthy kiln over-fired by up to +1.2 cones after a deferral). Built as ruled: while the firing waits after a deferral (ramp lock held, a hold that waits for a zone, or a hold the ramp lock has stopped; not in a timed hold, not in a programmed cool), every 10 minutes the heat work of each driving zone is compared with the plan's (the same figures as the stall end); when any driving zone is 0.30 cone or more over the plan the firing ends finished short, named for the zone that is furthest behind. `leadback_exec_tick`, constants `LB_OVER_LOOK_S` 600 s and `LB_OVER_CONE` 0.30. It is the lead cap's number; it is measured on the reported temperature, so a zone that reads low can still go over (the accepted misread class below).
2. H2 (a thermocouple that drops for 2 s once an hour switched rule 2 and rule 4 off for good). Built as ruled: only a reading gap of more than 60 s restarts the one hour response clock and the hourly heat-work look, at most 3 times between two judgements (the response test or the hourly look gives the three back). A shorter gap restarts nothing. `LB_GAP_MIN_S`, `LB_GAP_RESTARTS`.
3. M1 (the rules were blind in a hold that the ramp lock has stopped). Built as in the prototype: the lock counts as waiting in a hold too; the response test is taken at the first tick at which it can be judged (the zone reads validly, the firing waits) and is marked done only then, never used up unjudged; it is not judged while the lock stops a hold (a kiln at its limit gains under 3 C an hour there; rule 4 and the over-fire end watch it). Effect on pause rows: see the pause table (six of 24 healthy `ok3` rows end earlier than the tip, still finished short).
4. M3 (after a pause the clocks waited for the old temperature without a limit). Built as in the prototype: at most 3 h of waiting (`LB_REHEAT_MAX_S`), then the clocks go on. **Wrong, replaced in the third review (see "Round 3 third review"): the 3 h cap ended healthy firings while the kiln was still 100 to 200 C under its old temperature.**
5. M4 (the thermocouple hint was lost when the firing ended). `weak_release.deferred` is now a run flag (`lb_deferred_run`): set at the deferral, kept after the end, cleared at the next run start; the live latch `lb_seg` still ends with the run. A second, short-lived flag `deferred_wait` (`lb_wait`) is sent only while the firing is running and still climbing or waiting for a zone; the dashboard line "The kiln is close to its power limit. All zones now get full heat, so the firing takes longer." shows only then (not in the timed hold, not in a programmed cool, not while paused, not after the end). The equal-miss notice after the end keeps its "also check the thermocouples" hint. `test_lead_end_notice.js` now feeds only states the firmware sends (running with `deferred_wait`, running without it in a hold, paused, done with `deferred` only).
6. LOW points. L1: the event 11 `LEADBACK_DEFER` is written once per deferral, not again after each pause (`telemetry_leadback_event_due`, host test in `test_telemetry_format.c`). L2: a cone-offset change between two hourly looks (a witness look) gives no rate in the 12 h rule (`lb_off_prev`), so it can no longer read as "never". L3: see item 5. L4: the log lines of the one hour rule, the 0.30 cone rule and the 12 h rule each name their own reason (`finish_short_stall_end_why`), no longer "no zone climbed in 3 h". L5: not from this branch, see below; fixed for the rows without heater steps by ONEZONE-G1 (`docs/sim/ONEZONE_G1_STUDY.md`), the rows with steps stay in the ROADMAP row `ONEZONE-G1-LIMIT`.
7. Not built (M2): a pause of 5 to 10 minutes after a deferral ends the firing as a guard 1 or guard 4 fault. See the pause table and the ROADMAP row `PAUSE-NEARLIMIT`.
8. Read critically: no flaw found that changes a result. One redundant check of mine (a zone must also drive the run) was dropped again, because the executor's `exempt` flags are exactly "not driving"; the one change beyond the prototype in the rules is the offset guard of item 6 (L2).

### Gate (all rows run again with this tree and compared with origin/dev and with the tip `6811b49f6`)

| set | rows | changed against origin/dev | cured to within 0.35 | new fault | within 0.35 worse by more than 0.1 | zone newly over +0.35 (correct thermocouples) | changed against the tip |
|---|---|---|---|---|---|---|---|
| 270 rows (seed 0) | 270 | 28 | 17 | 0 | 0 | 0 | 0 |
| seed 1 | 270 | 29 | 19 | 0 | 0 | 0 | 0 |
| 64 slip rows | 64 | 5 | 2 | 0 | 0 | 0 | 0 |
| 96 real faults | 96 | 0 | | 0 | | | 0 |
| 36 healthy | 36 | 0 | | 0 | | | 0 |
| 36 without current sensor | 36 | 2 | 2 | 0 | 0 | 0 | 0 |
| slide from 1000 C | 144 | 7 | 0 | 0 | 0 | 1 (accepted row, misread zone) | 0 |
| step 35 C low | 54 | 7 | | 0 | 0 | 0 | 0 |
| brtf6slow | 38 | 0 | | 0 | 0 | 0 | 0 |
| 22 `ownerkiln3` cone 6 rows (autotune result levels and set L) | 23 | 11 (the rows origin/dev ended finished short at 11.9 to 15.0 h at -3.3 to -6.1 cones) | | 0 | 0 | 0 | 0 |
| H1: ownerkiln3 cone 6 and 10, power 86 to 90 percent in 0.25 percent steps, all thermocouples right | 34 | 10 | | 0 | 0 | 0 | 1 (the over-fire row, cured) |
| H2 dropouts, 2 s every 120 to 3500 s (12 rows) and slides with a 2 s dropout (10 rows) | 22 | see below | | 0 | | | 12 rows end (tip: none inside 60 h) |
| 5 and 10 minute, 2 h and 4 h pauses | 24 | see below | | see below | | | 6 end earlier |
| faults after a deferral (270 rows, new against tip) | 270 | not rerun | | 0 | | | 3 |

The first nine sets: this tree is identical to the tip on every row (the second review changes only rows with a deferral and a long wait, a reading gap, or a lock-stopped hold, and none of the 1008 rows has one); against origin/dev the counts are the same as in the review fixes above. No row is UNFINISHED that is not on origin/dev: the UNFINISHED rows of the width, seed 1, slip and healthy sets are the same 23, 23, 2 and 5 rows as on origin/dev (short plants with a 24 h or 40 h harness limit). Real faults and the 270 faults after a deferral: verdicts not worse than the tip (below).

#### H1 rows (a healthy kiln, mains up to 14 percent low, ownerkiln3, nothing misread)

Cone 6, 17 rows: power 86 to 87.5 percent: all three builds finish short at 23.7 to 24.6 h (-3.1 to -3.6 cones). Power 87.75 percent is the over-fire row: origin/dev finished short at 13.3 h (-6.29 / -5.64 / -6.63), the tip ran on to 48.8 h and finished at +0.58 / +1.24 / +0.15, this tree ends it at 33.9 h finished short at -0.39 / +0.27 / -0.82. Power 88 to 90 percent: the tip and this tree finish at 24.9 to 32.2 h with -0.38 to -0.41 / +0.23 to +0.24 / -0.85 (origin/dev: finished short at 12.5 to 13.1 h, -6.3 to -6.4). Cone 10, 17 rows: all three builds end finished short at 27.3 to 29.0 h at -6.8 to -10.3 cones (ownerkiln3 cannot reach cone 10): identical. No zone newly over +0.35: the worst zone is +0.27.

#### H2 rows (thermocouple that drops for 2 s every few minutes)

`ok2_wt85` cone 10, 5 C slip on the top, 2 s without reading every 120, 300, 600, 900, 1800, 3500 s on zone 0 or zone 2 (12 rows): origin/dev finishes short at 19.4 to 19.5 h at -7.8 cones; the tip never ends (UNFINISHED at the 60 h limit, -0.75 / -0.55 / -0.87 cones, creeping); this tree finishes short at 31.4 to 31.5 h at -3.15 / -2.94 / -3.27, the same second as the run without dropouts. `large_wt85` cone 10 at 90 percent power with a 0.2 C/min slide from 1000 C on zone 0 or 1 (misread zone) and a 2 s dropout (10 rows): the dropouts change nothing against the run without them (+5.54 on zone 0 and +2.67 on zone 1, the same as the slide table below); the tip with dropouts: +6.96 and +4.02 to +4.05; origin/dev +4.60 and +1.61.

#### Pause rows (healthy kiln, no thermocouple fault; the pause starts when the hottest reading first reaches the given temperature on the way up)

`ok3` cone 6, 90 percent power. State, end hour, true cones bottom / middle / top.

| pause at, length | origin/dev | tip `6811b49f6` | this tree |
|---|---|---|---|
| 1105 C, 5 min | short 12.5 h -6.30/-5.74/-6.66 | FAULT 13.9 h -5.68/-5.11/-6.03 | FAULT 13.9 h -5.68/-5.11/-6.03 |
| 1105 C, 10 min | short 12.5 h -6.30/-5.74/-6.66 | short 25.8 h -1.71/-1.09/-2.15 | short 17.3 h -5.45/-4.90/-5.79 |
| 1105 C, 2 h | short 12.5 h -6.30/-5.74/-6.66 | short 22.1 h -5.24/-4.62/-5.59 | short 19.1 h -5.77/-5.19/-6.13 |
| 1105 C, 4 h | short 12.5 h -6.30/-5.74/-6.66 | short 26.1 h -5.25/-4.63/-5.61 | short 21.1 h -5.77/-5.20/-6.13 |
| 1115 C, 5 min | short 12.5 h -6.30/-5.74/-6.66 | FAULT 14.1 h -5.25/-4.65/-5.61 | FAULT 14.1 h -5.25/-4.65/-5.61 |
| 1115 C, 10 min | short 12.5 h -6.30/-5.74/-6.66 | short 26.1 h -1.58/-0.97/-2.03 | short 26.1 h -1.58/-0.97/-2.03 |
| 1115 C, 2 h | short 12.5 h -6.30/-5.74/-6.66 | short 32.4 h -1.31/-0.69/-1.77 | short 32.4 h -1.31/-0.69/-1.77 |
| 1115 C, 4 h | short 12.5 h -6.30/-5.74/-6.66 | short 38.5 h -1.34/-0.72/-1.80 | short 31.8 h -4.61/-3.98/-4.97 |
| 1135 C, 5 min | short 12.5 h -6.30/-5.74/-6.66 | FAULT 16.1 h -3.59/-2.96/-3.99 | FAULT 16.1 h -3.59/-2.96/-3.99 |
| 1135 C, 10 min | short 12.5 h -6.30/-5.74/-6.66 | FAULT 16.2 h -3.60/-2.97/-4.01 | FAULT 16.2 h -3.60/-2.97/-4.01 |
| 1135 C, 2 h | short 12.5 h -6.30/-5.74/-6.66 | short 32.2 h -1.63/-1.00/-2.08 | short 29.8 h -2.52/-1.87/-2.94 |
| 1135 C, 4 h | short 12.5 h -6.30/-5.74/-6.66 | short 37.7 h -1.90/-1.27/-2.34 | short 31.8 h -3.58/-2.94/-3.98 |

Reading: origin/dev ends the `ok3` cone 6 firing finished short at 12.5 h, before it ever reaches 1105 C, so its pause rows are all the same row. The tip and this tree reach 1105 to 1135 C because they run on after the deferral. A pause of 5 minutes (and of 10 minutes at 1135 C) ends it as a guard 1 or guard 4 FAULT in both (13.9 to 16.2 h; true -3.6 to -5.7 cones): this is the weakness of finding M2 and it is NOT fixed (a kiln at its power limit loses 40 to 50 C in a pause and the guard windows do not start again until it has its old temperature back; origin/dev has the same guard windows, a longer firing only exposes them for hours more). The sentence of the review fixes above that no pause row faults was measured with 2 h and 4 h pauses only; it is corrected there. The `ok2_wt85` cone 10 rows are the same on all three builds (a 5 minute pause: guard 1 fault at 18.6 to 22.5 h; the others run to the 60 h harness limit at -1.0 to -1.8 cones, also on origin/dev). Six healthy `ok3` rows (1105 C 10 minutes, 2 h and 4 h; 1115 and 1135 C 4 h; 1135 C 2 h) end earlier than the tip and 0.5 to 3.8 cones shorter, still finished short with no fault. **The reason given here at the time ("the response test is no longer used up unjudged, and the kiln gains under 3 C an hour at its limit") was wrong; the third review found the cause: the 3 h cap on the wait after a pause. After 3 h the clocks started while the kiln was still 100 to 200 C under its old temperature; three rows were ended by the response test (it compared a climbing kiln with the temperature from before the pause), three by the 12 h rule (its run clock counted the reheating).** No row runs on at the limit that did not before.

#### The misread rows (a thermocouple that reads low, true cones next to origin/dev; changed rows of the slide, step and slip sets)

A zone that reads low makes the firing wait for a zone that is not behind, so a longer firing over-fires the misread zone more than origin/dev did, which stopped the kiln early. These are the rows that differ from origin/dev (the tip and this tree are identical on them, so this is also the first table that the review fixes above promised). Cones are bottom / middle / top, true readings, `short` = finished short, hours of the end of the run.

| row | origin/dev | this tree |
|---|---|---|
| `large` cone 10 90 %, slide 0.2 C/min from 1000 C, zone 0 | short +6.98 / -0.61 / -0.67, 22.1 h | short +7.91 / +0.10 / +0.05, 23.1 h |
| same, slide 0.3 C/min, zone 0 | +4.25 / -4.89 / -4.94 | +5.28 / -4.47 / -4.52 |
| same, slide 0.3 C/min, zone 1 | -5.33 / +1.72 / -5.33 | -4.78 / +2.84 / -4.78 |
| `large_wt85` cone 10 90 %, slide 0.1 C/min, zone 1 | short -8.18 / -6.05 / -10.53 | finished +0.26 / +3.16 / -1.94, 22.3 h |
| same, slide 0.2 C/min, zone 0 | +4.60 / -4.28 / -5.64 | +5.54 / -3.95 / -5.39 |
| same, slide 0.2 C/min, zone 1 | -5.04 / +1.61 / -6.49 | -4.53 / +2.67 / -6.08 |
| `ok3` cone 04, step 35 C low, zone 1 | short -0.37 / +0.44 / -0.31 | finished +0.11 / +0.78 / +0.16 |
| `ok3` cone 6 90 %, step | short -6.30 / -5.74 / -6.66, 12.5 h | finished -0.38 / +0.23 / -0.86, 24.9 h |
| `ok3` cone 10, step | short -7.93 / -7.43 / -8.70, 17.5 h | finished -0.38 / +0.22 / -1.31, 30.4 h |
| slip `ok2` cone 6, 12 C, zone 0 | short -6.17 | finished -0.06 / +0.11 / -0.06, 17.0 h |
| slip `ok2` cone 10, 8 C, zone 0 | short -7.82 | finished -0.02 / +0.19 / -0.07, 35.2 h |
| slip `ok3` cone 6, 12 C, zone 0 | short -5.07 | finished -0.20 / +0.20 / -0.78 |
| slip `ok3` cone 10, 8 C, zone 0 | short -7.94 | finished -0.38 / +0.22 / -1.31 |
| slip `large_wt85` 8 C, zone 0 | short -7.33 / -8.07 / -10.44 | short -5.05 / -5.78 / -8.25 |

Over +0.35 on a zone with the right thermocouple that was not over before: none. Over +0.35 on the misread zone (the zone named in the row key, or the top zone of the slip rows): `large` cone 10 at 90 percent, slide 0.2 C/min on zone 0: +7.91 (origin/dev +6.98); slide 0.3 C/min: zone 0 +5.28 (+4.25), zone 1 +2.84 (+1.72), zone 2 +5.44 (+4.22); `large_wt85` 0.2 C/min zone 0 +5.54 (+4.60), zone 1 +2.67 (+1.61); `large_wt85` 0.1 C/min zone 1: origin/dev finished short at -8.18 / -6.05 / -10.53 at 18.2 h, now finished at +0.26 / +3.16 / -1.94 at 22.3 h (the accepted limit named above); `ok3` cone 04 step 35 C on zone 1: +0.78 (origin/dev -0.37 / +0.44 / -0.31). The 0.30 cone end bounds the correct zones (it reads the executor's own heat work, not the truth), not a zone whose reading is too low.

#### Faults after a deferral (270 rows, `post270_*`: 10 fault types on each zone, injected 0.5, 3 and 7 h after the deferral; `ok3` cone 6 at 90 percent, cone 10 at 100 and 95 percent)

270 rows against the tip (origin/dev has only the 85 old rows of `rows3/post_base.csv`, not rerun): verdicts tip 173 FAULT, 94 finished short, 3 finished; this tree 173 FAULT, 96 finished short, 1 finished. New faults: 0. Fault verdicts that went away: 0. Identical rows: 267. The three changed rows: `c6p90_drop15_z1_d0.5` (a 15 C drop on zone 1, 0.5 h after the deferral): tip finished +0.62 / +1.23 / +0.14 (the over-fire of H1), now finished short +0.35 / +0.96 / -0.13; `c6p90_slide02_z2_d0.5`: short -5.04 / -4.45 / -5.41 now short -5.40 / -4.83 / -5.77 (a misread zone ends 0.4 cone shorter); `c10p100_open60_z0_d0.5` (zone 0 open for 60 s, 0.5 h after the deferral, `ok3` cone 10, 100 %): tip finished -0.38 / +0.22 / -1.29 at 33.5 h, now finished short -5.92 / -5.46 / -6.71 at 20.7 h. This last row is a cost: the same kiln finishes with a 15 s drop (-0.37 at 32.8 h), the 60 s gap restarts the clocks (once) and the firing is then judged at the hourly look and ends at 20.7 h; the other 26 `open60` rows (60 s open on each zone, 0.5 / 3 / 7 h after the deferral, three plants) are identical to the tip: 23 finished short, 3 guard 1 FAULT (`c10p100_open60_z1_d3.0`, `c10p100_open60_z1_d7.0`, `c10p95_open60_z1_d3.0`; faults of the neighbour zone's guard 1 are the open item 1 of the ROADMAP row, same as the tip). **The cause given above ("the 60 s gap restarts the clocks") was wrong; traced in the third review: after about 13 to 15 s without a reading the zone goes into ride-through, the neighbour's PID is seeded again and `pid_seed_bumpless` limits the raw integral to 1e5; with ki 1.07e-6 the I term is at most 0.107 instead of 0.354, the middle zone's duty falls from 1.00 to 0.77, the kiln sags about 4 C, and the response test ends the firing. The cause is in `pid.c`, not in this branch (ROADMAP row `PIDSEED-CLIP`).** The dead, detached, frozen, drop30 faults are the same 173 FAULT rows as the tip.

#### Not changed, found again

One-zone kilns that ended as a guard 1 FAULT on origin/dev and on this tree alike (L5, not from this branch): `ok3` as one zone at cone 6 and 100 percent power. ONEZONE-G1 (`docs/sim/ONEZONE_G1_STUDY.md`) ends them finished short when the reading has no heater steps; with 8 or 15 C steps a weak kiln still faults, ROADMAP row `ONEZONE-G1-LIMIT`. A kiln without a cone set (no heat work): rule 4 and the over-fire end are blind, only the 6 h flat stall end or a guard is left. A pause of 5 to 10 minutes: M2 above.

### Not checked

Real hardware, a real kiln and the LCD; a browser (the dashboard line is a unit test of the page function); the target (a build only, budgets in the report); the cone-offset change (L2) in a running witness-look simulation (a unit test pins it); the log texts of the three rules (read from the code, not a test); pauses with other thermocouple faults; ownerkiln2 as a pause row.

## Round 3 third review (2026-12-27, host simulation only; base `d5a0e47c3` with origin/dev `2e5c56d58` merged, which changes no firmware file; every number below is a new run)

Third review: `C:/wt/coord_tools/leadb3_review3.md` (one HIGH, two MEDIUM, seven LOW) with a measured prototype. Rulings of the coordinator: HIGH 1 as the prototype (with the checks below), M1 not built here (ROADMAP row `PIDSEED-CLIP`, `pid.c` untouched), M2 built, L1, L2, L4, L5, L6, L7 built, L3 kept. Data: `docs/sim/data/leadback/rows4/`; new scripts `lb4_gate.py` (pause, power-loss, noise and plant rows) and `lb4_wait_mc.py` (Monte Carlo of the wait criterion); the harness has a new default-off switch `RX_PWRDROP_AFTER_DEFER_S` / `RX_PWRDROP_AFTER_RESUME_S` with `RX_PWRDROP_X` (every element's power is scaled once, that many seconds after the deferral or after the resume of the `RX_PAUSE_S` pause) and prints `FINSHORT` lines for the two new end reasons.

### What was changed

1. HIGH 1. After a pause the clocks (response test, hourly heat-work look, 12 h rule) wait while the zone climbs back: in each hour of the wait the mean of the last 5 minutes must be at least 10 C over the mean of the first 5 minutes (`LB_REHEAT_WIN_S`, `LB_REHEAT_MIN_C`, `LB_REHEAT_MEAN_S`). The wait ends at once when the zone reads its old temperature again. When an hour brings less than 10 C, the clocks go on and the response test asks for a climb from the present level (the mean of the last 5 minutes). The prototype compared two single readings; 5 minute means were built because noise and the steps of a reading at the zone's own heater switching can fake 10 C between two single readings (see the Monte Carlo below).
2. M2. The 0.30 cone end and the 12 h end have their own release reasons (`overfire_end` 8, `slow_end` 9 in the status JSON, `WZR_OVERFIRE_END`, `WZR_SLOW_END`), no longer `plateau_end` ("could not climb further ... check the elements first"). Web: "The firing was ended at X because one zone already had enough heat work while the kiln was still waiting for Y. ... The ware in the hotter zone is probably at its cone: check the witness cones." and "The kiln climbs too slowly to finish within a day, so the firing was ended ... Y was the slowest zone. The ware is probably under-fired: check the witness cones." LCD: "Enough heat work in one zone. Heat is off" and "Kiln too slow to finish in a day. Heat off" (at most 55 characters, no scrolling). Event note `hwcap zN` / `slow zN`. `profile_exec_status_t` is unchanged (the reason is the existing byte); the page is served as one file, the build makes the compressed copy from it.
3. L1. The over-fire look (0.30 cone) runs before the wait's return, so it also acts while the clocks wait after a pause. L2. `leadback_defer_end` defers only when the zone has a cone figure (`exec_stall_heat_work`): a schedule that maps to no cone set has no over-fire look and no 12 h rule, so no deferral and the old end stands. L3. `LB_GAP_RESTARTS` kept. L4. A live plan edit clears the last hourly heat-work samples (`lb_f_prev`, `lb_need_s`) as well as the remembered verdict. L5. One function `leadback_waiting()` is used by the executor's judgements and by the status line; a hold stopped by the ramp lock now counts as waiting for the dashboard line too. L6. Comments of `lb_seg`, `lb_verdict_mask`, `lb_gap`, `lb_reheat` corrected; the log line of the gap rule says what it does. L7. `finish_short_stall_end_why` logs zone + 1 in both branches; `telemetry_log.c` has one branch for the four end notes (`telemetry_format_end_note`).

### Corrections of earlier explanations

* The six shorter pause rows of the second review (table below) were not caused by "the response test is no longer used up unjudged and the kiln gains under 3 C an hour at its limit" but by the 3 h cap on the wait after a pause. The page text "could not climb further ... at full power" was shown for a kiln that climbed about 80 C an hour.
* The `c10p100_open60_z0_d0.5` row (zone 0 open for 60 s) ends because a gap of 15 s or more puts the zone into ride-through, the neighbour's PID is seeded again and its integral is limited to 1e5 (an I term of at most 0.107 instead of 0.354); the middle zone's duty falls from 1.00 to 0.77 and the kiln sags about 4 C, then the response test ends the firing. Not from this branch; ROADMAP row `PIDSEED-CLIP` with the reviewer's rows.
* The pause rows that ended short at about -5.2 cones (1105 C, 2 h and 4 h) are not the response test: guard 4's drift end ended them 46 C under the setpoint while the kiln still climbed 18 to 20 C an hour. Fixed in the fourth review, see the last section.

### Pause rows (healthy kiln, no thermocouple fault; the pause starts when the hottest reading first reaches the given temperature on the way up)


`ok3` cone 6, 90 percent power:

| pause at, length | d5a0e47c3 | this tree |
|---|---|---|
| 1105 C, 5 min | FAULT 13.9 h -5.68 / -5.11 / -6.03 | FAULT 13.9 h -5.68 / -5.11 / -6.03 |
| 1105 C, 10 min | short 17.3 h -5.45 / -4.90 / -5.79 | short 25.8 h -1.71 / -1.09 / -2.15 **changed** |
| 1105 C, 2 h | short 19.1 h -5.77 / -5.19 / -6.13 | short 22.1 h -5.24 / -4.62 / -5.59 **changed** |
| 1105 C, 4 h | short 21.1 h -5.77 / -5.20 / -6.13 | short 26.1 h -5.25 / -4.63 / -5.61 **changed** |
| 1115 C, 5 min | FAULT 14.1 h -5.25 / -4.65 / -5.61 | FAULT 14.1 h -5.25 / -4.65 / -5.61 |
| 1115 C, 10 min | short 26.1 h -1.58 / -0.97 / -2.03 | short 26.1 h -1.58 / -0.97 / -2.03 |
| 1115 C, 2 h | short 32.4 h -1.31 / -0.69 / -1.77 | short 32.4 h -1.31 / -0.69 / -1.77 |
| 1115 C, 4 h | short 31.8 h -4.61 / -3.98 / -4.97 | short 38.5 h -1.34 / -0.72 / -1.80 **changed** |
| 1135 C, 5 min | FAULT 16.1 h -3.59 / -2.96 / -3.99 | FAULT 16.1 h -3.59 / -2.96 / -3.99 |
| 1135 C, 10 min | FAULT 16.2 h -3.60 / -2.97 / -4.01 | FAULT 16.2 h -3.60 / -2.97 / -4.01 |
| 1135 C, 2 h | short 29.8 h -2.52 / -1.87 / -2.94 | short 32.2 h -1.63 / -1.00 / -2.08 **changed** |
| 1135 C, 4 h | short 31.8 h -3.58 / -2.94 / -3.98 | short 37.7 h -1.90 / -1.27 / -2.34 **changed** |

`ok2_wt85` cone 10, 100 percent power:

| pause at, length | d5a0e47c3 | this tree |
|---|---|---|
| 1160 C, 5 min | FAULT 18.6 h -8.00 / -7.77 / -8.10 | FAULT 18.6 h -8.00 / -7.77 / -8.10 |
| 1160 C, 10 min | unfinished 60.0 h -1.30 / -1.10 / -1.42 | unfinished 60.0 h -1.30 / -1.10 / -1.42 |
| 1160 C, 2 h | unfinished 60.0 h -1.28 / -1.07 / -1.40 | unfinished 60.0 h -1.28 / -1.07 / -1.40 |
| 1160 C, 4 h | unfinished 60.0 h -1.68 / -1.48 / -1.81 | unfinished 60.0 h -1.68 / -1.48 / -1.81 |
| 1168 C, 5 min | FAULT 20.4 h -6.42 / -6.21 / -6.53 | FAULT 20.4 h -6.42 / -6.21 / -6.53 |
| 1168 C, 10 min | unfinished 60.0 h -1.39 / -1.19 / -1.51 | unfinished 60.0 h -1.39 / -1.19 / -1.51 |
| 1168 C, 2 h | unfinished 60.0 h -1.32 / -1.11 / -1.44 | unfinished 60.0 h -1.32 / -1.11 / -1.44 |
| 1168 C, 4 h | unfinished 60.0 h -1.74 / -1.53 / -1.86 | unfinished 60.0 h -1.74 / -1.53 / -1.86 |
| 1172 C, 5 min | FAULT 22.5 h -5.27 / -5.06 / -5.39 | FAULT 22.5 h -5.27 / -5.06 / -5.39 |
| 1172 C, 10 min | unfinished 60.0 h -0.99 / -0.79 / -1.12 | unfinished 60.0 h -0.99 / -0.79 / -1.12 |
| 1172 C, 2 h | unfinished 60.0 h -1.34 / -1.13 / -1.46 | unfinished 60.0 h -1.34 / -1.13 / -1.46 |
| 1172 C, 4 h | unfinished 60.0 h -1.76 / -1.56 / -1.89 | unfinished 60.0 h -1.76 / -1.56 / -1.89 |

Six of the 24 rows changed (the six of the review) and equal the values of the first review's tip `6811b49f6` (1105 C 10 min 25.8 h -1.71, 1115 C 4 h 38.5 h -1.34, 1135 C 2 h 32.2 h -1.63, 1135 C 4 h 37.7 h -1.90, 1105 C 2 h 22.1 h -5.24, 1105 C 4 h 26.1 h -5.25). The other 18 rows are the same second to second as on `d5a0e47c3`: the 5 minute rows still fault (`PAUSE-NEARLIMIT`), and the `ok2_wt85` rows run to the 60 h harness limit at -1.0 to -1.8 cones as before. No zone is over +0.35 in any row.

### Does the supply fall after a pause?

`ok3` cone 6, 90 percent power, pause at 1115 C for 2 h, then every element's power x f two hours after the resume (the review used the time after the deferral; the order is the same).

pause, then the supply falls:

| row | d5a0e47c3 | this tree |
|---|---|---|
| `pwr_ok2wt85_c10_1168_7200_x0.50` | FAULT 24.5 h -6.44 / -6.23 / -6.55 | FAULT 24.5 h -6.44 / -6.23 / -6.55 |
| `pwr_ok2wt85_c10_1168_7200_x0.70` | short 42.3 h -6.44 / -6.22 / -6.55 | short 42.3 h -6.44 / -6.22 / -6.55 |
| `pwr_ok2wt85_c10_1168_7200_x0.93` | short 39.7 h -5.85 / -5.63 / -5.95 | short 39.7 h -5.85 / -5.63 / -5.95 |
| `pwr_ok3_c6_1115_7200_x0.50` | FAULT 18.1 h -5.27 / -4.67 / -5.63 | FAULT 18.1 h -5.27 / -4.67 / -5.63 |
| `pwr_ok3_c6_1115_7200_x0.60` | FAULT 18.1 h -5.27 / -4.67 / -5.63 | FAULT 18.1 h -5.27 / -4.67 / -5.63 |
| `pwr_ok3_c6_1115_7200_x0.70` | short 29.8 h -5.27 / -4.67 / -5.63 | finished 29.8 h -5.27 / -4.67 / -5.63 (**changed**) |
| `pwr_ok3_c6_1115_7200_x0.85` | short 29.8 h -5.20 / -4.58 / -5.55 | short 34.9 h -5.07 / -4.42 / -5.40 (**changed**) |
| `pwr_ok3_c6_1115_7200_x0.93` | short 29.8 h -4.53 / -3.86 / -4.87 | short 33.0 h -3.89 / -3.20 / -4.23 (**changed**) |

3 C noise, 8 C heater steps on the top zone:

| row | d5a0e47c3 | this tree |
|---|---|---|
| `noise_ok3_c6_1115_14400` | finished 42.1 h -0.39 / +0.23 / -0.86 | finished 42.1 h -0.39 / +0.23 / -0.86 |
| `noise_ok3_c6_1115_14400_x50` | FAULT 19.0 h -5.24 / -4.66 / -5.60 | FAULT 19.0 h -5.24 / -4.66 / -5.60 |
| `noise_ok3_c6_1115_600` | finished 27.8 h -0.38 / +0.23 / -0.86 | finished 27.8 h -0.38 / +0.23 / -0.86 |
| `noise_ok3_c6_1115_600_x50` | FAULT 14.9 h -5.23 / -4.65 / -5.58 | FAULT 14.9 h -5.23 / -4.65 / -5.58 |
| `noise_ok3_c6_1115_7200` | finished 36.0 h -0.38 / +0.23 / -0.86 | finished 36.0 h -0.38 / +0.23 / -0.86 |
| `noise_ok3_c6_1115_7200_x50` | FAULT 17.0 h -5.24 / -4.66 / -5.60 | FAULT 17.0 h -5.24 / -4.66 / -5.60 |

noise, steps, a 2 h pause, then the supply falls:

| row | d5a0e47c3 | this tree |
|---|---|---|
| `noisepwr_ok3_c6_1115_7200_x0.70` | short 32.8 h -5.24 / -4.66 / -5.60 | short 32.8 h -5.24 / -4.66 / -5.60 |
| `noisepwr_ok3_c6_1115_7200_x0.85` | short 33.3 h -5.05 / -4.42 / -5.37 | short 33.3 h -5.05 / -4.42 / -5.37 |
| `noisepwr_ok3_c6_1115_7200_x0.93` | unfinished 60.0 h -1.46 / -0.74 / -1.80 | unfinished 60.0 h -1.46 / -0.74 / -1.80 |

`large_wt85` cone 10, 90 percent, bottom zone reads 8 C low:

| row | d5a0e47c3 | this tree |
|---|---|---|
| `plus_large_wt85_c10_1170_14400` | FAULT 37.9 h -7.27 / -7.14 / -9.39 | FAULT 37.9 h -7.27 / -7.14 / -9.39 |
| `plus_large_wt85_c10_1170_600` | FAULT 32.7 h -0.67 / -1.35 / -1.47 | FAULT 32.7 h -0.67 / -1.35 / -1.47 |
| `plus_large_wt85_c10_1170_7200` | finished 37.2 h +0.67 / +0.70 / -0.47 | finished 37.2 h +0.67 / +0.70 / -0.47 |
| `plus_large_wt85_c10_1190_14400` | short 37.1 h -4.01 / -4.74 / -7.18 | short 37.1 h -4.01 / -4.74 / -7.18 |
| `plus_large_wt85_c10_1190_600` | short 22.8 h -4.60 / -4.93 / -6.91 | short 22.8 h -4.60 / -4.93 / -6.91 |
| `plus_large_wt85_c10_1190_7200` | finished 33.4 h +0.93 / +0.27 / -2.06 | finished 33.4 h +0.93 / +0.27 / -2.06 |

All 20 rows of the three tables with a power fall or noise equal `d5a0e47c3` except three: the power fall rows `pwr_ok3_c6_1115_7200_x0.85` and `x0.93` end 5.1 and 3.2 h later and 0.1 to 0.6 cone less short (the wait after the pause lasts as long as the kiln climbs); `x0.70` ends at the same second and the same cones as on `d5a0e47c3`, now by the 12 h end (`slow_end`) instead of the plateau end. No fault is new. `x0.60` and `x0.50` fault by guard 1 in both builds at the same second (18.1 h): a kiln that lost 40 to 50 percent of its power two hours after the pause is a heating fault for guard 1 on both builds; the review's rows (the fall timed from the deferral) end finished short at x0.60 (26.80 h); the difference is the time of the fall and is not in the rule of this round. `noisepwr_..._x0.93` runs to the 60 h harness limit at -1.5 / -0.7 / -1.8 cones, identical on `d5a0e47c3` (creeping kiln, not the wait: the wait ended long before). The `plus` rows put a bottom zone that reads 8 C low on `large_wt85` cone 10; they are identical on both builds; the +0.67 / +0.70 and +0.93 rows are over +0.35 on the misread zone and on a neighbour (the accepted limit of the misread rows, unchanged by this round).

**These noise rows say nothing about the wait (fourth review):** with this noise setting no verdict is deferred, so no LEADBACK rule runs in them. Rows with 1, 2 and 3 C of noise without the heater step do defer: there the wait goes on and ends as it should (6 of 6).

### Can noise keep the wait alive?

A kiln that no longer climbs (flat level under its old temperature) with the relay cycling (20 s) and a step added while the relay is on; every hour window is judged once. Share of windows that would keep the wait going (3000 windows per row, `lb4_wait_mc.py`):

```
noise_p2p step duty   P(window keeps the wait alive)   single      mean5
  0.3   0.0  0.25                                  0.0000    0.0000
  0.3   0.0  0.50                                  0.0000    0.0000
  0.3   0.0  0.75                                  0.0000    0.0000
  0.3   0.0  1.00                                  0.0000    0.0000
  3.0   0.0  0.25                                  0.0000    0.0000
  3.0   0.0  0.50                                  0.0000    0.0000
  3.0   0.0  0.75                                  0.0000    0.0000
  3.0   0.0  1.00                                  0.0000    0.0000
  3.0   8.0  0.25                                  0.0037    0.0000
  3.0   8.0  0.50                                  0.0027    0.0000
  3.0   8.0  0.75                                  0.0030    0.0000
  3.0   8.0  1.00                                  0.0000    0.0000
  6.0   8.0  0.25                                  0.0103    0.0000
  6.0   8.0  0.50                                  0.0133    0.0000
  6.0   8.0  0.75                                  0.0073    0.0000
  6.0   8.0  1.00                                  0.0000    0.0000
```

With single readings (the prototype) noise alone never does it (3 C: 0), noise with an 8 C heater step does it in 0.3 to 1.3 percent of the windows (a wait that lasts one more hour with that chance, so it ends after about 1.01 windows on average and cannot go on for ever). With 5 minute means it is 0 in all rows, which is why they are built. `test_leadback_review2` pins it with a seed for which the last single reading is 10.5 C over the first one and the means differ by 0.3 C (negtest `LB_REHEAT_MEAN_S` 1 is caught). In the simulation a kiln that really stops climbing after a pause is ended by a guard or the 12 h end, never by an endless wait: `x0.70` by the 12 h end at 29.8 h, `x0.85`, `x0.93` and the noise rows by the plateau end at 33 to 35 h, `x0.60` and `x0.50` by guard 1 at 15 to 19 h.

### Gate

* Rows without a pause: the 34 H1 rows (`ok3` cone 6 and 10, power 86 to 90 percent in steps of 0.25) and the 23 `ownerkiln3` cone 6 rows (autotune levels and set L; 17 finish, the same 6 fault at levels 018 and 022 as before) are identical to `d5a0e47c3` (state, end hour and the three true cones). The ten `ownerkiln3` cone 6 rows of the review that reach all still reach (-0.22 to -0.25 / +0.14 to +0.16 / -0.78 to -0.83, 18.8 to 21.1 h). No zone above +0.27 in these rows.
* Faults after a deferral (270 rows, `post270_r3.csv`): identical to `d5a0e47c3` on all 270 (173 FAULT, 96 finished short, 1 finished; same end hours, same cones), so every fault verdict comes at the same second.
* Pause rows: above. Six changed as intended; no row is worse than on `d5a0e47c3`.
* Highest zone after a deferral with right thermocouples and a cone set: +0.27 (H1 rows; pause, power and noise rows at most +0.23). Over +0.35 only on rows with a misread or faulted thermocouple (the `plus` rows and the non-fault rows of the 270 up to +0.96), all identical to `d5a0e47c3`.
* The `sim_realexec` self-check passes (all rows); the host tests `profile_executor_prestart`, `profile_executor_store_link` (`profile_exec_status_t` pinned at 1808 bytes), `test_ui_page_home_graph`, `test_dashboard_exec_http_handlers`, `test_telemetry_format`, `test_lead_end_notice.js` pass.

### Not checked

The target build is reported in the hand-back, not here; a real kiln, the LCD and the web page in a browser (the page function is a node test, the LCD line a unit test); pauses on other plants than `ok3`, `ok2_wt85` and `large_wt85` with a slip; one-zone kilns; a pause together with a live plan edit (the L4 clear is read from the code, no test); the PID change `PIDSEED-CLIP`; the supply fall timed from the deferral as in the review (a fall timed from the resume was run).

### Fourth review (2026-12-27)

* **A thermocouple drop ended the wait after a pause.** One tick without a reading in the first or last 5 minutes of an hourly window made its mean not a number, so the wait ended while the kiln still heated back up. Ticks without a reading are now left out, and when the zone's thermocouple is lost the lowest zone that reads shows the climb. `ok3` cone 6, 90 percent power, pause of 4 h at 1115 C, top zone open for 60 s after the resume: -5.17/-4.56/-5.53 before, -1.06/-0.44/-1.52 now; thermocouple lost for good: -5.06/-4.44/-5.42 before, finished at -0.38/+0.23/-0.86 now.
* **The drift end no longer ends a kiln that climbs.** After a deferral, guard 4's finish-short drift end is skipped while the zone's last 10 minutes rose by at least 1 C. The pause rows at 1105 C: 2 h ends at -0.35/+0.26/-0.83 (22.11 h -5.24/-4.62/-5.59 before), 4 h finishes at -0.38/+0.23/-0.86 (-5.25/-4.63/-5.61 before). The 270 fault rows after a deferral are identical; of 36 rows with a pause and then a fault all verdicts are the same. Without a deferral the end is unchanged (ROADMAP `PAUSE-NEARLIMIT`).
* The row left unfinished at the 60 h harness limit does end: finished at 89.84 h, -0.48/+0.25/-0.82. Nothing was deferred in it; the stall end allows a firing that still climbs up to 100 h more.
* "10 C an hour" is 10 C between two 5 minute means 55 minutes apart.
