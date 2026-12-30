# CANDLE-OVER: how far a candling hold (82 to 105 C) is overshot

Host simulation only (`sim_realexec`, base commit dbff772ae on origin/dev 2750975d7). Nothing was run on a board or the kiln. Not kiln-verified. Data and scripts: `docs/sim/data/candle/` (`cn_gen.py` adds profiles, `cn_run.py` runner, `cn_tab.py` table, `cn_trace.py` second by second, `cn_gen2.py` candle + cone 6 gate profiles, `candle_proto.patch.txt` the prototype, never committed applied). Harness change: `RX_TRACE3` has two more columns `elem` (element-side node E) and `ware` (soak mass L).

## 1. Answer first
- **The overshoot is real on kilns that have a stored model fitted hot, and it grows with the first ramp.** First ramp 150 C/h to a 93 C hold, start 20 C, middle zone: ok3_3z with its autotune result reads **+16 C**, its true thermocouple node **+25 C** (118 C for 21 min), ware -1 C; nom_3z with the large-kiln autotune result reads **+27 C**, node +27 C. At 30 and 60 C/h the same rows are +2 to +9 C (table 3). With bench gains and no model: ok3_3z +26 reading, +36 node (and one guard 3 false trip at 30 C/h, start 5 C, 3661 s, the known G3EARLY2 row); ownerkiln plants +10 reading but the element side +50 to +70 C and **ware +8 to +20 C** over a 82 to 105 C hold (the mass takes the cold-start over-drive).
- **Step 3 does not pass; nothing ships.** The simplest rule (climb feedforward taper window times 3 on the approach to a hold under 150 C) takes ok3_3z at from +25 to +5.5 node and nom_3z at from +27 to +6, but it makes kilns that never overshot (large_3z, large_1z) reach the hold 16 to 18 min later than the base (gate: 10 min), and it does not touch the small kiln (+8 C, a different cause). A rule that acts only when the zone climbs faster than planned (observed rate above 1.2 times the plan) does not trigger early enough: ok3_3z stays +17, nom_3z +25.

## 2. Step 1: measurement (base)
Programs: first ramp 30, 60, 100, 150 C/h to a hold of 82, 93, 105 C (also 120 and 600 C as comparison), hold 1 h (all rows), 8 h (rate 150, hold 82 and 93, 36 rows, same worst values), then 100 C/h on; stop after hold + 30 min. Start 20 and 5 C. Plants ok_3z, ok_1z (ownerkiln), ok3_3z, ok3_1z, own2_3z (ok2), nom_3z, large_3z, large_1z, small_3z (size_90min_3z). Gains: stored / autotune result with model (`L`, `L_oz`, `at_ok3`, `at_large`, `at_small`), bench gains without model (`B`, `B_oz`, `preset_large`, `preset_small`). Declared sheath lag 60 s. Seed 5. Columns per row and zone in the csv: max reading, true thermocouple node, element-side node, ware over the target, seconds above 100 C (until the setpoint leaves the hold), undershoot after arrival, arrival time minus the ideal arrival. Table: worst over rates, starts and zones (ownerkiln plants: node and element side are the same node, the section face):

| plant | gains | H | reading | node | element side | ware | s node above 100 | undershoot | latest arrival s |
|---|---|---|---|---|---|---|---|---|---|
| ok3_3z | at | 82 | 18.9 | 29.8 | 29.8 | 1.0 | 761 | -6.9 | 2763 |
| ok3_3z | at | 93 | 16.4 | 25.2 | 25.2 | 1.7 | 1291 | -7.4 | 3887 |
| ok3_3z | B | 82 | 28.7 | 39.1 | 39.1 | 9.1 | 1336 | -3.9 | 282 |
| ok3_3z | B | 93 | 26.2 | 35.9 | 35.9 | 8.3 | 2231 | -3.2 | 318 |
| ok_3z | L | 82 | 6.4 | 54.8 | 54.8 | 11.1 | 1193 | -6.5 | 3232 |
| ok_3z | L | 93 | 6.4 | 50.9 | 50.9 | 11.4 | 1699 | -6.8 | 3121 |
| ok_3z | B | 82 | 11.5 | 70.4 | 70.4 | 19.0 | 1304 | -2.5 | 92 |
| ok_3z | B | 93 | 11.5 | 66.2 | 66.2 | 19.6 | 2470 | -2.5 | 77 |
| own2_3z | L | 82 | 4.1 | 35.0 | 35.0 | 1.8 | 869 | -6.4 | 3194 |
| own2_3z | L | 93 | 3.6 | 31.4 | 31.4 | 0.5 | 1270 | -6.5 | 2643 |
| own2_3z | B | 82 | 11.0 | 55.7 | 55.7 | 9.2 | 1042 | -2.2 | 122 |
| own2_3z | B | 93 | 11.3 | 51.8 | 51.8 | 9.7 | 1497 | -2.3 | 109 |
| ok_1z | L | 82 | 2.5 | 56.4 | 56.4 | 7.3 | 907 | -14.6 | -130 |
| ok_1z | L | 93 | 2.6 | 53.4 | 53.4 | 8.1 | 1278 | -14.9 | -164 |
| ok_1z | B | 82 | 10.0 | 66.4 | 66.4 | 15.2 | 1173 | -2.3 | 59 |
| ok_1z | B | 93 | 10.0 | 62.9 | 62.9 | 15.8 | 1902 | -2.5 | 66 |
| ok3_1z | L | 82 | 8.9 | 20.5 | 20.5 | -8.0 | 164 | -15.5 | -201 |
| ok3_1z | L | 93 | 7.7 | 17.7 | 17.7 | -7.6 | 689 | -15.8 | -138 |
| ok3_1z | B | 82 | 17.5 | 37.1 | 37.1 | 0.5 | 645 | -2.7 | 170 |
| ok3_1z | B | 93 | 17.8 | 30.7 | 30.7 | 1.8 | 1423 | -2.9 | 197 |
| nom_3z | at | 82 | 24.5 | 24.3 | 40.6 | 3.8 | 102 | -19.0 | -683 |
| nom_3z | at | 93 | 26.8 | 26.7 | 42.8 | 4.0 | 401 | -12.0 | -561 |
| nom_3z | B | 82 | 7.8 | 7.7 | 27.2 | 0.3 | 0 | -17.0 | 278 |
| nom_3z | B | 93 | 10.5 | 10.5 | 29.8 | 0.5 | 64 | -17.2 | 418 |
| large_3z | at | 82 | 5.0 | 4.9 | 15.7 | -0.0 | 0 | -16.7 | -173 |
| large_3z | at | 93 | 4.9 | 4.7 | 12.0 | 0.1 | 0 | -17.5 | -163 |
| large_3z | B | 82 | 5.2 | 5.0 | 10.5 | 0.3 | 0 | -8.1 | 2036 |
| large_3z | B | 93 | 5.6 | 5.5 | 10.8 | 0.8 | 0 | -7.3 | 1680 |
| large_1z | at | 82 | 4.3 | 4.2 | 14.0 | 0.2 | 0 | -16.7 | -196 |
| large_1z | at | 93 | 4.5 | 4.4 | 10.3 | -0.0 | 0 | -17.4 | -146 |
| large_1z | B | 82 | 5.0 | 5.0 | 10.1 | 0.9 | 0 | -10.6 | 1954 |
| large_1z | B | 93 | 5.3 | 5.1 | 10.9 | 1.1 | 0 | -10.3 | 1936 |
| small_3z | at | 82 | 7.9 | 7.8 | 24.8 | 2.5 | 0 | -9.4 | 397 |
| small_3z | at | 93 | 7.9 | 7.9 | 22.7 | 2.4 | 91 | -11.5 | 201 |
| small_3z | B | 82 | 24.5 | 24.4 | 46.2 | 3.6 | 70 | -27.0 | 2491 |
| small_3z | B | 93 | 15.9 | 15.8 | 40.2 | 3.7 | 162 | -19.1 | 2781 |

Arrival (here: reading first within 2 C of the hold) is a weak number: a zone that creeps up from -2.2 C counts as late. Hold of 120 C and 600 C (1 h, `c_base.csv`): ok3_3z at +9 / +0 reading, nom_3z at +19 / +15, ok_3z L +6 / +0.5 reading with the face +45 / +8; the same tendency, smaller on the 600 C hold (the ramp ends in a regime the model was fitted in). Time above 100 C on the 93 C hold: 0 for large and small kilns with the autotune result, 344 to 1291 s for ok3_3z / nom_3z at, up to 5800 s of the 8 h hold for ownerkiln bench gains.

## 3. Step 2: the cause in time order (150 C/h to 93 C, start 20 C, middle zone, `cn_trace.py`)
**ok3_3z, autotune result.** The duty is the climb feedforward term alone for the first 20 min: FF 0.47 to 0.48 duty (hot-fitted K 3698 / tau 41828 s says 5 C/min per unit duty, the cold plant gives about 10) at mean relay duty 0.5; the integral stays under 0.005 (not the cause). P turns negative from 840 s (-0.03) to -0.14 at 1440 s because the reading is already ahead of the compensated plan, but FF stays at 0.48 until the taper starts at about 1320 s (taper window 2 x dead time 230 s = 460 s) and reaches 0.19 only at 1440 s. The relay window then stops at 1560 s. At that time the reading is 102.8 (plan 85) and the element-side node 117: the node peaks at 117.6 C at 1440 s, the reading peaks at 109.7 C at 1920 s (the tube lag of 60 s and the sensor mass pass the node heat on 8 min later). The hold then needs duty 0.02: the kiln coasts down and the reading is back on 93 C at 3360 s. Causes in order: (1) feedforward over-size at the cold start (about 2 times the cold gain), (2) the taper starts too late for a plant that gains 10 C/min (window 460 s = 77 C at the cold gain against the 20 C the plan needs), (3) the tube lag hides the node from the reading for 8 min, (4) the integral is not involved, (5) minimum on-time not involved (duty 0.5).
**nom_3z, autotune result.** Same shape with FF 0.85 duty (K 2034 / tau 42908): the middle zone's reading is 114 at 1680 s against the plan 90 (+21 on the way, +27 later), the node (element 125 at 1440 s) peaks earlier. FF is about 0.85 in the on part of the window; minimum on-time and the window are not the cause.
**ownerkiln, no model (B) and stored (L).** The face runs +50 to +70 C because the cold start duty stays 0.45 (stored FF) or P+I (bench) while the plan is 150 C/h; the ware (mass) follows at +11 C (L) to +19 C (B): its reading is the mass-coupled sensor, which stays within +11 of the hold. This is the same FF over-size; on the bench gains the integral and P on the lagging reading take the place of FF.
**small_3z at.** Duty is FF 0.03 to 0.06 plus I 0.08 (total 0.14): the relay window is 60 s with a minimum on-time, so the heater is on for 12 to 20 s per 60 s window and the element side jumps +10 C per pulse; reading overshoot +8 C is the pulse (cause: minimum on-time / heater window at a duty under 0.2, not the feedforward). A taper rule cannot reach it.

## 4. Step 3: prototype (`candle_proto.patch.txt`, `CAND_MULT`, `CAND_T`, `CAND_RR`)
Only acts when the segment target is at most 150 C (`CAND_T`) and the segment holds (`dwell_min > 0`): the taper window of the climb feedforward is multiplied by `CAND_MULT` (the segment target seen by the taper is pulled closer by that factor). Every other ramp is bit-identical by construction (not run through the whole gate: it already fails below). Candidate rows (1 h hold, the five autotune kilns, rates 30 to 150, starts 5 and 20, `a_*.csv`): worst reading / node over the target, worst arrival minus the ideal arrival, base first:

| kiln, hold 93 C | base | x2 | x3 | x4 |
|---|---|---|---|---|
| ok3_3z at | 16.4 / 25.2 / -77 s | 8.6 / 16.3 / +66 s | 3.8 / 5.5 / +1416 s | 3.7 / 6.3 / +584 s |
| nom_3z at | 26.8 / 26.7 / -614 s | 13.1 / 13.0 / -588 s | 6.1 / 6.0 / -890 s | 6.2 / 6.1 / -384 s |
| large_3z at | 4.9 / 4.7 / -240 s | 4.8 / 4.7 / +951 s | 5.0 / 4.9 / +979 s | 5.7 / 5.6 / +972 s |
| large_1z at | 4.5 / 4.4 / -251 s | 4.5 / 4.4 / +1050 s | 5.1 / 5.0 / +1089 s | 5.8 / 5.7 / +1033 s |
| small_3z at | 7.5 / 7.9 / -139 s | 8.0 / 7.9 / -1062 s | 7.9 / 7.8 / -43 s | 8.5 / 8.5 / +158 s |

x3 removes the overshoot of the two kilns that have it (to under 6.1 C) and the large kilns arrive 16 to 18 min later than the base (they were at 4.5 to 5 C over without it; gate 10 min); ok3_3z arrives 6 to 24 min late at x3 (creeping at -4.5 C). The rate-gated variant (only when the observed reading rate over 60 s is above 1.2 times the plan rate, `b_m3r12.csv`, `b_m4r12.csv`) leaves ok3_3z at +17 / +19 node and nom_3z at +25. Not run: the whole-firing gate (finish time, cone, weld and dead rows), because the arrival gate fails first; a rule that separates nom_3z from large_3z needs a signal the stored model does not hold (both use the same `at_large` result) and a per-zone state.

## 5. What it means
- Candling at 30 to 60 C/h (the usual) is fine on every autotune kiln (reading +2 to +9, node +3 to +9). The cases over 5 C need a first ramp of 100 C/h or more into a hold under 105 C.
- The cause is the same hot-fitted feedforward that COLDDRIVE named; the ware itself stays within +3 C on the autotune kilns (the mass lags); on ownerkiln plants the ware does go +8 to +20 C over.
- Open: a rule must know the cold response of the zone; a first-heat calibration (the observed rise per duty in the first 10 min) would give it, but it is new per-zone state and a change of the cold start, which COLDDRIVE showed moves welds and finish times. Not built.

## 6. Coordinator ruling (arrival up to 20 min later accepted for a hold at or under 150 C): x3 against a floor variant
Patch `candle_proto2_floor.patch.txt` (`CAND_MULT`, `CAND_FLOOR`: the climb feedforward is never tapered below that fraction of its pre-taper rate; no new per-zone state). Rows `v_*.csv`: holds 82, 93, 105, rates 30 to 150, starts 5 and 20, 1 h, kilns ok3_3z at, ok_3z L, ok3_1z L, nom_3z at, large_3z at, large_1z at, small_3z at, arrival threshold target - 4 C. Worst over rates and starts, node / ware over the target / latest arrival after the ideal (s), hold 93:

| kiln | base | x3 | x3 floor 0.33 | x3 floor 0.6 |
|---|---|---|---|---|
| ok3_3z at | 25.2 / 1.7 / 2028 | 5.5 / 1.4 / 1416 | 6.4 / 1.2 / 1400 | 20.1 / 1.3 / 285 |
| ok_3z L | 50.9 / 11.4 / 665 | 38.3 / 2.3 / 2674 | 42.6 / 4.0 / 2703 | 51.3 / 11.3 / 1079 |
| ok3_1z L | 17.7 / -7.6 / -269 | -2.6 / -7.1 / never | -2.5 / -7.3 / never | 11.2 / -7.2 / 334 |
| nom_3z at | 26.7 / 4.0 / -588 | 6.0 / 0.6 / -557 | 7.4 / 0.5 / -557 | 15.0 / 1.8 / -557 |
| large_3z at | 4.7 / 0.1 / -226 | 4.9 / 0.2 / 1028 | 5.1 / 0.3 / 984 | 4.9 / 0.1 / 65 |
| large_1z at | 4.4 / 0.0 / -251 | 5.0 / 0.3 / 1091 | 5.2 / 0.5 / 1030 | 4.8 / 0.0 / 82 |

Zone rows later than the base by more than 20 min (or never arriving), out of 72 / 72 / 24 / 72 / 72 / 24 / 72: x3: ok3_3z 3, ok_3z 35, ok3_1z 20, nom_3z 0, large_3z 12, large_1z 6, small_3z 0. Floor 0.33: 2, 16, 19, 0, 12, 6, 0. Floor 0.6: 0, 0, 10, 0, 0, 0, 0, but then the node of ok3_3z is +20 to +25 and nom_3z +15 to +18 (target +8). **The rule fails on the overshoot / arrival pair, no variant passes both:** the floors trade one for the other monotonically (0.33 keeps the overshoot only on nom_3z, 0.6 loses it on ok3_3z); ok3_1z (one zone, stored result) under-heats to -7 C with x3 and never arrives in the hour (its P gain is small and the heater window pulses), nom_3z and large_3z share one stored model, so no model-based gate separates them. Rows of the old target not run (whole firings with a candling hold, 12 bit-identical firings without, weld / dead / open-thermocouple rows): the first gate failed.

## 7. Advice (ownerkiln ware +8 to +20 C, at which first ramp)
Worst over holds 82 to 105 C and starts 5 and 20 C, base, by first ramp rate (reading / node / ware over the hold; ownerkiln-type kilns are the five ownerkiln plants, node there is the element face, ware the soak mass):

| first ramp | ownerkiln-type, stored result | ownerkiln-type, bench gains | tube kilns, stored | tube kilns, bench |
|---|---|---|---|---|
| 30 C/h | 4.0 / 26.6 / 2.6 | 11.5 / 30.3 / 5.4 | 7.9 / 7.8 / 2.5 | 7.8 / 7.6 / 2.5 |
| 60 C/h | 4.3 / 29.5 / 2.8 | 19.4 / 34.3 / 8.0 | 10.6 / 10.5 / 2.5 | 9.0 / 8.9 / 3.7 |
| 100 C/h | 8.5 / 38.8 / 7.6 | 26.2 / 47.5 / 13.6 | 15.5 / 15.4 / 3.8 | 24.5 / 24.4 / 1.3 |
| 150 C/h | 18.9 / 56.4 / 11.4 | 28.7 / 70.4 / 19.6 | 26.8 / 26.7 / 4.0 | 23.5 / 23.4 / 1.1 |

Advice to the owner: for a hold at or under 105 C use a first ramp of **60 C/h or less** (ware +3 C or less with a stored result; bench gains +8 C at 60 C/h and +5 C at 30 C/h) and **30 C/h** for the first ramp of an ownerkiln-type kiln without an autotune result; air and thermocouple stay within +11 C at 60 C/h and +8 C at 30 C/h on every kiln. At 100 C/h and more the ware goes +8 to +20 C over on ownerkiln-type kilns and the air +15 to +27 C on the tube kilns.

## 8. Variant S: slower setpoint for the last D C of a ramp into a hold (`candle_s_setpoint.patch.txt`, `CAND_D`)
Rule tried (study switch in `profile_executor.c` where `exec_ramp_step_target_c` is called): a rising segment with a hold and a target of 150 C or less climbs at the programmed rate until D C below the target, then at 60 C/h at most. Nothing is tapered, the feedforward follows the setpoint. Rows `s_d0/25/35/45.csv` (D 0 = base): 196 rows each, seven kilns (ok3_3z at, ok_3z L, ok3_1z L, nom_3z at, large_3z at, large_1z at, small_3z at), holds 82, 93, 105 at rates 30 to 150, plus 120 and 150 at 150 C/h, starts 5 and 20 C. Worst node / ware over the target over all rows (base, D 25, D 35, D 45):

| kiln | base | D 25 | D 35 | D 45 |
|---|---|---|---|---|
| ok3_3z at | 29.8 / 1.7 | 24.8 / 2.2 | **15.7** / 1.9 | 10.4 / 2.2 |
| nom_3z at | 26.7 / 4.0 | 15.5 / 2.2 | 10.5 / 1.3 | 10.5 / 1.1 |
| ok_3z L (face / ware) | 54.8 / 11.4 | 52.5 / 2.8 | 51.0 / 2.8 | 46.4 / 2.9 |
| ok3_1z L | 20.5 / -7.2 | 12.1 / -7.2 | 3.0 / -7.2 | 3.5 / -7.2 |
| large_3z, large_1z, small_3z | 4.2 to 7.9 | unchanged | unchanged | unchanged |

Zone rows later than the base by more than 25 min, or never arriving where the base arrived (arrival = reading within 4 C of the hold), of 84 / 84 / 28 / 84 / 84 / 28 / 84 rows: D 35: ok3_3z 7, ok_3z 3, ok3_1z 13, others 0; D 45: 29, 20, 10, 20, 29, 10, 0 (the extra time at 150 C/h is 31 min, over the limit).
**Stage one fails.** D 35 leaves ok3_3z at +15.7 C node (limit +12) and 13 of 28 ok3_1z rows never arrive; D 45 reaches +10.4 C but costs 31 min at 150 C/h and fails the arrival limit on 108 zone rows. D 40 would sit near +13 C on ok3_3z by interpolation (not run). ok3_1z is no rule failure: its hold sits 7 C under the target on the base too (it arrives on the base only through its overshoot). The ownerkiln ware stays within +3 C with every D (base +11); the element face stays +46 to +52. Not run (stage one fails): whole firings, bit-identical rows, fault rows, build. The planned time of a segment is computed in at least five places (`profile_executor_ramp_assist.c:733`, `profile_executor_status.c:614`, `profile_executor_start.c:475`, the start gate `profile_executor_run.c:799`, `exec_ramp_step_target_c`) plus the web and LCD preview; a slower tail would need all of them changed.
