# Stuck reading in the peak hold: does the peers' duty separate it from a weak element? (stuckhold, 2026-12-23)

Measurement study on the real-executor harness (`sim_realexec`, docs/sim/REALEXEC_HARNESS.md), dev tip 21f9791be. Harness and docs only: no firmware behaviour changed, every new switch is default off, the self-check pin brtf6slow is unchanged (10.043 h, cone -0.40 / -0.47 / -0.37).
Everything below is simulation; nothing was run on the kiln or the bench. Data and scripts: `docs/sim/data/stuckhold_*` (listed at the end). The per-row 10 s traces (about 300 MB) are not committed; `stuckhold_run.py` regenerates them in about 5 minutes.

## Result in one paragraph
No candidate separates a stuck reading from a weak element robustly. The peer duty sign test (candidate X) is real but small: in a settled hold a stuck zone's peers lower their duty by about 0.006 (10 min), 0.022 (20 min) and 0.023 (28 min) at the median, while a weak element appearing in the same hold leaves them at 0.00 to +0.01, so the sign does differ. The size is one to two hundredths of a duty. At the plant gain (model K about 2400 to 2500 C per unit duty) that is the duty change of a zone that is already 25 to 50 C hot. The best variant (X4n below) has 0 false positives in every required must-not-fire set and in the extra weak-element-in-the-hold set, but it only detects a stuck reading that starts at least 10 minutes after the hold began (24 of 36; 4 of 72 when the reading sticks at the start of the hold), it fires at a median of 15 minutes and +36 C true over plan, and under 1 C sensor noise plus a 3 percent mains walk it false-fires on 4 of 144 weak-element rows. Even a perfect detection followed by ride-through from that moment ends with the stuck zone at a median of +0.9 cone (target +-0.35), because the open-loop copy of a neighbour's duty is off by the same hundredths of duty. Recommendation: do not build a hold-time detector from the peers' duty; see the last section.

## What was already tried (candidates P, M, R, D, E, F)
Read in docs/sim/FROZENTC_STUDY.md. None was this, but two are close:
- D (duty divergence: zone A mean duty rises over the last half window while the others' falls, all zones within 5 C of setpoint, under 2 C net) is the nearest relative of X. It needs a RISE of the suspect's duty, which is zero when the zone already sits at the rail, and needs the zone within 5 C of its setpoint, which a reading stuck 10 or 20 C under is not. It measured 10x margin on a bare kiln and 1x on the tube kiln. X here uses the saturated duty LEVEL, the zone's own current sensor (absolute 1.5 A) and an error of at least 2 C, and X2 below is D's peer statistic (fall against the previous window).
- E (wind-up without response: duty rise over the window, reading change under 1 C, error not shrinking) is the own-zone gate used here (E0). Its measured weakness (fires on healthy weak-zone plants) is reproduced.
- F (zero duty at a hold) and P, M, R do not use the peers' duty and are unrelated.
Not previously tried: the peers' duty referenced to a window inside the same hold, the executor's own peer back-off as a gate, and a weak element injected into a settled hold as the (b) test.

## Method
Plants: nominal (v0) and slow (v2), 22000 J/C (the owner's tubed kiln is the slow kind), owner_real, CT feed and Pico model in the loop, RX_MAX_RAMP=1000. Autotune gains and models from `docs/sim/data/g1slow_plants`, copied to `docs/sim/data/stuckhold_plants` with two added profiles (26 = h60 cone 6, 27 = h60 cone 10: the 60 minute peak holds the coordinator asked for; planf computed with RX_PLANF_CALC). Existing 30 min (24) and 15 min (25) holds are used too.

Detector inputs are exactly what the executor holds per zone: the PID duty `s_exec.zones[z].duty` (10 s means), the reading it sees, the zone's commanded setpoint, the zone's CT current (the absolute 1.5 A test, never a stored normal current), the model hold duty `(sp - ambient) / K(T)`. A new harness trace (`RX_TRACE2`) writes them every 10 s; the detectors are scanned offline over those traces (`stuckhold_scan.py`, `stuckhold_report.py`). Before a detection the run is identical with or without the response, so the response prototype (`RX_RT_AT`) re-fires the row and forces the zone into ride-through at the detection second.

Own-zone gate G (shared by all candidates, 15 minute window W): inside a hold (dwelling, commanded setpoint >= 600 C), the zone not in ride-through, mean PID duty >= 0.95, mean current >= 1.5 A, mean (commanded setpoint - reading) >= 2 C, reading rise over the window under 1 C. Candidates add a peers' test (peers = the other two zones):
| id | peers' test |
|---|---|
| E0 | none (G alone; the old candidate E) |
| X1 | peers' mean duty fell by at least theta against their mean over the first 10 minutes of the hold |
| X2 | peers' mean duty fell by at least theta against the previous window (D's statistic) |
| X3 | peers' mean duty is below the model hold duty |
| X4 | peers' mean duty fell by at least theta against the 10 minutes before this zone last had a 1 minute duty under 0.9, reference required to lie inside the same hold (a zone that is saturated from the first 10 minutes of the hold has no reference and cannot fire) |
| n suffix | no peer's commanded setpoint was more than 1 C under the shared setpoint during the window (the executor's weak-zone lead back-off is not a heating effect) |

Row sets (every row is a separate firing; `stuckhold_run.py` builds the exact environment):
- Must fire: `stuck` 72 rows = nstuck at hold start x {nominal, slow} x profiles 24 25 26 27 x zone 0 1 2 x stuck 3 / 10 / 20 C under setpoint, +-0.3 C noise; `stuckdelay` 36 rows = the same injected 30 minutes into a settled hold (profiles 26 27).
- Must not fire (required): `matrix` 48 (6 plants x 8 profiles, profile numbers as G1SLOW_STUDY), `grid` 9 (brtf6slow kp x Ti, fixed gains; note this row has no hold, so hold-gated candidates cannot fire on it by construction), `weak` 108 (RX_WEAK_FRAC 0.5 / 0.6 / 0.75 on the Top zone from the start, 6 plants x profiles 15 16 24 25 26 27), `weakother` 48 (the same on the Bottom and Middle zone, nominal and slow, holds 24-27), `drop` 64 (hold-start open-circuit 5 / 15 / 30 / 120 s and -200 / -60 C steps of 15 / 60 s, zones 0 and 2), `stuckclean` 8 (no fault).
- Extra (my addition, the cleanest (b) test): `weakhold` 144 rows = an element going weak (0.5 / 0.6 / 0.75) at the start of the peak hold or 30 minutes into it, every zone, healthy history, same timing as the stuck rows.
- Stress variant (`_N` sets): the same rows with 1.0 C peak-to-peak sensor noise (3x the default) and a 3 percent mains random walk (the harness has none by default).
Counting rule: a hit is a candidate firing on any zone of the row at any time while the gate holds; each distinct row counts once.

## Baseline: what a stuck reading does today (72 rows, no response)
70 of 72 rows finish with no trip. The two exceptions are slow-plant cone 10 rows with the Middle zone stuck 3 / 10 C, ended by guard 4 on the Top zone at 58563 / 58785 s (the slow plant's Top zone lags 30 C in that hold on its own). True peak of the stuck zone over the plan setpoint, final cone against the plan (zones Bottom / Middle / Top):
| plant, hold | stuck 3 C | stuck 10 C | stuck 20 C |
|---|---|---|---|
| nominal h30 cone 6 | +43 / +79 / +54 C, +1.0 / +2.4 / +1.5 | +95 / +108 / +70, +4.2 / +4.6 / +2.6 | +94 / +108 / +71, +4.1 / +4.5 / +2.7 |
| nominal h15 cone 10 | +15 / +38 / +23, +0.3 / +0.9 / +0.6 | +48 / +62 / +36, +2.5 / +2.8 / +1.6 | +46 / +61 / +36, +2.4 / +2.8 / +1.6 |
| nominal h60 cone 6 | +86 / +121 / +90, +2.9 / +4.9 / +3.4 | +141 / +143 / +104, +6.6 / +6.8 / +4.4 | +140 / +143 / +104, +6.5 / +6.8 / +4.5 |
| nominal h60 cone 10 | +76 / +105 / +71, +3.5 / +5.6 / +3.5 | +126 / +119 / +81, +7.8 / +7.3 / +4.5 | +125 / +119 / +82, +7.8 / +7.3 / +4.6 |
| slow h30 cone 6 | +23 / +36 / +3, +0.6 / +1.1 / -0.2 | +24 / +41 / +4, +0.7 / +1.6 / -0.1 | +25 / +41 / +4, +0.8 / +1.6 / -0.1 |
| slow h15 cone 10 | -17 / -16 / -24, -0.1 / -0.1 / -0.6 | -17 / -16 / -24, 0.0 / 0.0 / -0.6 | -8 / -1 / -24, +0.3 / +0.5 / -0.6 |
| slow h60 cone 6 | +39 / +48 / +12, +1.2 / +1.9 / +0.1 | +41 / +50 / +12, +1.4 / +2.2 / +0.2 | +41 / +50 / +13, +1.4 / +2.3 / +0.3 |
| slow h60 cone 10 | -17 / -16 / -14, -1.5 / -1.6 / -0.6 | -5 / -16 / -14, -0.5 / -1.5 / -0.6 | +27 / +31 / -14, +1.9 / +3.1 / -0.6 |
(The coordinator's +37 to +95 C is the 15 and 30 minute rows; the 60 minute rows reach +143 C. A stuck 3 C zone is not harmless: +43 to +121 C on the nominal plant.) The nominal plant is the hard case; on the slow plant the true over-temperature is small or negative because that plant cannot hold the setpoint anyway.

## Results, plain plants
Distinct rows hit (must-not-fire sets) and hits with median detection delay in seconds after the injection and median true over-temperature at the detection second (must-fire sets). Full per-hit data: `stuckhold_cand_plain.csv`, summary `stuckhold_summary_plain.txt`.
| candidate | stuck 72: hits / delay s / true over C | stuckdelay 36: hits / delay s / true over C | matrix 48 | grid 9 | weak 108 | weakother 48 | drop 64 | clean 8 | weakhold 144 |
|---|---|---|---|---|---|---|---|---|---|
| E0 gate only | 64 / 890 / +21 | 36 / 735 / +19 | 2 | 0 | 9 | 2 | 2 | 1 | 76 |
| E0n gate, no back-off | 59 / 1140 / +24 | 34 / 740 / +22 | 2 | 0 | 0 | 0 | 0 | 1 | 49 |
| X1 theta 0.02 | 48 / 1210 / +29 | 28 / 690 / +23 | 0 | 0 | 0 | 0 | 0 | 0 | 67 |
| X1n theta 0.02 | 47 / 1140 / +29 | 27 / 690 / +23 | 0 | 0 | 0 | 0 | 0 | 0 | 40 |
| X2 theta 0.02 (D's statistic) | 58 / 890 / +23 | 16 / 740 / +11 | 0 | 0 | 9 | 2 | 1 | 0 | 59 |
| X3 below model hold duty | 0 | 0 | 0 | 0 | 9 | 2 | 1 | 0 | 25 |
| X4 theta 0.01 | 4 / 1490 / +27 | 26 / 930 / +36 | 0 | 0 | 0 | 0 | 1 | 0 | 6 |
| X4n theta 0.01 | 4 / 1490 / +27 | 24 / 925 / +36 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| X4n theta 0.02 | 4 / 1490 / +27 | 15 / 1620 / +52 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
Stress variant (1.0 C noise, 3 percent supply walk), same columns:
| candidate | stuck | stuckdelay | matrix | grid | weak | weakother | drop | clean | weakhold |
|---|---|---|---|---|---|---|---|---|---|
| E0 | 57 / 890 / +18 | 36 / 660 / +15 | 0 | 0 | 5 | 3 | 0 | 1 | 78 |
| X1 0.02 | 43 / 1220 / +29 | 23 / 740 / +28 | 0 | 0 | 0 | 1 | 0 | 0 | 67 |
| X2 0.02 | 55 / 890 / +18 | 26 / 740 / +17 | 0 | 0 | 3 | 2 | 0 | 1 | 63 |
| X4n 0.01 | 6 / 2750 / +15 | 21 / 750 / +30 | 0 | 0 | 0 | 0 | 0 | 0 | 4 |
| X4n 0.02 | 4 / 2075 / +15 | 16 / 1075 / +37 | 0 | 0 | 0 | 0 | 0 | 0 | 4 |
The four stress false positives of X4n are the slow plant with the Middle (J7) zone going weak 0.6 / 0.75 in the hold (h30 and h60 cone 6, detected at 36640 / 36650 s), and they stay at every theta up to 0.03.

### Reading the table
1. The own-zone gate alone (E0) is the old candidate E: it finds nearly every stuck reading (64/72, 36/36) at about 15 minutes and +20 C, and false-fires on the rows that matter most: 9 of the 108 weak-Top rows (nominal 0.6 on h10 / h15 / h60 cone 10 and slow 0.75 on h10 / h30 / h60 cone 6, plus fast 0.5 rows), the slow-plant C10RPL matrix rows (parked weak zone at 1264 C, 119100 and 126270 s), the Middle weak rows, a clean slow cone 10 row, and two `drop` rows (a -60 C step that returns). 17 row-zones. Not usable alone.
2. Peers' duty fall referenced to the hold start (X1) clears every required must-not-fire set (0 of 48 + 9 + 108 + 48 + 64 + 8), including the owner-like weak Top rows, at a price of 24 of 72 misses. It is not a physical result: the reference window is the hold's arrival transient, in which the peers' duty falls in every hold. The extra test shows it: when an element goes weak in a hold, X1 fires on 67 of 144 rows. The weak-Top rows are clean only because those rows start weak, so there is no healthy hold to compare against.
3. Peers' duty fall against the previous window (X2, the D statistic) has the same problem and also false-fires 9 weak-Top rows.
4. Peers below the model hold duty (X3): never, on any must-fire row. Peers' duty sits ABOVE the model hold duty by 0.006 to 0.2 in every row, healthy ones included (the stored model is up to 0.2 duty off at the hold in this sim; e.g. peer duty 0.62 / 0.73 against 0.54 / 0.59 in the healthy nominal h60 cone 6 row). The model gives no usable level.
5. The weak-element-in-the-hold rows show why the peers' duty is not a clean sign. On the nominal plant the sign is as the coordinator predicted: peers' duty is unchanged to slightly up (+0.00 to +0.01) when the Top zone goes weak, down -0.006 to -0.04 when it is stuck. On the SLOW plant the executor's own weak-zone logic (lead back-off, finish-short) lowers the peers' commanded setpoints by 28 to 40 C within 10 minutes of a weak element appearing, and their duty falls by 0.1 to 0.5, far more than a stuck zone typically causes (0.01 to 0.04, worst 0.16 at 28 minutes). Row `weakhold__v2__p26__z2__f0.5__d1800`: peers' duty 0.81 / 0.88 before, 0.13 / 0.55 ten minutes later, peers' setpoint 1212.8 to 1185.2 / 1173.2. A peer-duty fall is therefore commanded by the executor in case (b) on exactly the kiln the owner has (slow, weak Top), and its size is an order of magnitude over the stuck-zone effect.
6. Gating that out (n: no peer's setpoint backed off in the window) and requiring the reference inside the hold (X4n) clears all of it in the plain plants: 0 of 144 weakhold rows, 0 of 48 matrix, 9 grid, 108 weak, 48 weakother, 64 drop, 8 clean. That is the single best candidate measured. What it costs: it cannot fire on a reading that sticks in the first 10 minutes of the hold (4 of 72), only 24 of 36 settled-hold rows fire (the slow plant at 3 / 10 / 20 C: 3, 2 and 2 of 6), the median fires at 925 s with the stuck zone already +36 C over plan (up to +51 C; at theta 0.02 median +52 C, only 15 of 36). Its margin is not robust: theta 0.01 is one hundredth of a duty, and with 1.0 C noise and a 3 percent mains walk it false-fires on 4 of 144 weak-in-hold rows (the Middle zone, slow plant) at every theta up to 0.03. A kiln with more coupling or supply sag than this harness is not covered.

### Which false positives remain, row names
- E0, required sets (17 row-zones): matrix `v2_22000__p13`, `v2_33000__p13`; weak `v0_22000__p16 / p25 / p27 f0.6`, `v1_22000__p16 / p27 f0.5`, `v1_33000__p27 f0.5`, `v2_22000__p15 / p24 / p26 f0.75`; weakother `v0__p25 / p27 z1 f0.5`; drop `v2__p24__z2__step-60_60`, `v2__p25__z2__step-60_15`; clean `v2__p27` (zones 1 and 2).
- X4 (without the back-off gate) false-fires on the drop row `v2__p24__z2__step-60_60` (a 60 s, -60 C step that returns) and 6 weakhold rows; X4n removes both.
- X4n, stress: weakhold `v2__p24__z1__f0.6__d1800`, `v2__p24__z1__f0.75__d1800`, `v2__p26__z1__f0.6__d1800`, `v2__p26__z1__f0.75__d1800`.
A momentary thermocouple drop (open-circuit 5 / 15 / 30 / 120 s, -200 / -60 C steps of 15 / 60 s on the Bottom and Top zone in the hold, nominal and slow): X1 and X4n (and the n variants of X1 and E0) produce no hit; E0 hits 2 of the 64 drop rows, X2, X3 and X4 one each: the -60 C steps that recover. Every open-circuit drop puts the zone into ride-through (it is excluded from the gate), so none of them ever reached a detector decision.

## The response: ride-through from the moment of detection (PROTOTYPE, harness only)
`RX_RT_AT=<s> RX_RT_ZONE=<z>` calls the production `ridethru_try_enter()` for that zone at that second and latches it (so the 30 s recovery debounce does not hand it back to its stuck reading). It is not production code and decides nothing about what to build. Stuck zone final cone (against the plan), without the response and with it, for the hits of each candidate (`stuckhold_rt_plain.csv`, `stuckhold_rt_summary.txt`):
| candidate, set | hits | without response: median / max cone, rows within +-0.35 | with ride-through from detection: median / min / max, rows within +-0.35 | median change of the stuck zone's true peak |
|---|---|---|---|---|
| E0, stuck | 64 | +2.06 / +7.85, 7 | +1.10 / -1.43 / +4.15, 5 | -20 C |
| E0, stuckdelay | 36 | +1.10 / +5.41, 7 | +0.66 / -0.80 / +1.23, 7 | -15 C |
| X1 0.02, stuck | 48 | +2.59 / +7.85, 4 | +1.43 / -1.00 / +6.41, 1 | -20 C |
| X1 0.02, stuckdelay | 28 | +1.31 / +5.41, 6 | +0.72 / -0.11 / +1.23, 7 | -16 C |
| X4n 0.01, stuck | 4 | +1.95 / +3.47, 0 | +1.02 / -0.80 / +1.56, 0 | -24 C |
| X4n 0.01, stuckdelay | 24 | +1.51 / +5.41, 3 | +0.94 / -0.39 / +1.23, 4 | -18 C |
| X4n 0.02, stuckdelay | 15 | +2.01 / +5.41, 0 | +0.99 / +0.28 / +2.95, 1 | -16 C |
So the response roughly halves the over-fire (about 0.6 to 1.0 cone, 15 to 24 C on the peak) and almost never brings the zone inside +-0.35. Two reasons, both measured. (1) At detection the zone is already +20 to +50 C and stays hot (it holds heat). (2) The ride-through duty is the neighbour's duty times the model-hold-duty ratio, and an open-loop duty error of 0.01 is about 20 to 25 C at 1200 C: row `stuck__v0__p26__z2__b10` rides at 0.85 to 0.88 against the 0.82 the healthy top zone needs, and the true temperature still creeps from 1249 to 1278 C (+65 C over plan) in the next hour. The same rows without a detector end at +1317 C. A false positive costs a different thing: with E0, the weak-Top and weak-Middle rows (which end in a guard 4 / guard 1 fault today, so the numbers are not like-for-like: -2.1 to +2.5 cone for the Top rows, +2.4 to +3.3 for the Middle ones) enter ride-through and continue, the matrix, drop and clean false positives land after the hold and cost -0.02 to +0.12 cone. With X4n there is no false positive in the plain set to price.

## Recommendation
No candidate separates robustly, so I recommend not building a hold-time detector from the peers' duty. The closest, X4n at theta 0.01 (own gate G, peers' duty fell by 0.01 against the 10 minutes before the zone wound up, reference inside the hold, no peer backed off), has no false positive in the required rows (48 + 9 + 108 + 48 + 64 + 8) and none in the 144 weak-element-in-the-hold rows on the plain plants, but: 4 of 72 hold-start stuck rows and 24 of 36 settled ones are detected (median 15 minutes, +36 C true over plan), its margin is one hundredth of a duty (4 of 144 weak-in-hold false positives under 1 C noise and a 3 percent supply walk), and ride-through from its detection time ends with the stuck zone at a median +0.94 cone (4 of 24 within +-0.35). A false positive costs a ride-through of a weak zone on the owner's kiln; a miss leaves today's behaviour. If the owner wants the gap narrowed anyway, the response is the weaker half: an open-loop ride-through duty would have to be within about 0.005 of what the zone needs to stay within +-0.35 cone, and the stored model ratio is not that accurate in this sim (not measured: another response). Not measured: any change of the existing weak-zone back-off, any other response (hold the setpoint down, fault the zone), a real kiln, a kiln with no current sensors (the gate needs the 1.5 A test; with no usable sensor the candidates stay silent, as the existing g1ct relief does not apply), and noise or coupling larger than the stress variant.

## Limits and caveats
- The sim's mains walk is the plant's own random walk (std 3 percent after one hour); no real kiln trace was used. The peer coupling of the harness plant is its own `coupling_w_per_c`; a kiln with stronger coupling would show a larger peers' effect.
- The detector scans are offline over 10 s means; a production version would run on one sample per second with its own state, which this study does not size.
- The `grid` rows have no hold; hold-gated candidates are silent on them by construction. The required `weak` rows start weak (no healthy history), the `weakhold` rows (mine) are the realistic age-in case.
- `E0` hits in slow-plant must-fire rows often have a true over-temperature of -5 to +19 C (median -5 / 0): the same zone would hit in the clean row; counting by hits overstates the detection of a real excess there. Medians above mix both plants; per plant: nominal about +30 C, slow median -5 to 0 C (max +19 C).
- Counting hits per row on any zone makes the false positive counts conservative for candidates whose hit is in another zone of the same row.
- Scratch outputs: `C:\wt\stuckhold_out` (traces, builds), to be removed after landing.

## Data and scripts (docs/sim/data)
`stuckhold_run.py` (runs a row set in parallel), `stuckhold_scan.py` (the candidate statistics), `stuckhold_report.py` (candidate x row hits), `stuckhold_summary.py`, `stuckhold_rt.py`, `stuckhold_rt_summary.py`; plants `stuckhold_plants/R_<variant>_<ctot>.txt`; results `stuckhold_rows.csv` (all runs: end, cones, peaks, trips), `stuckhold_cand_plain.csv`, `stuckhold_cand_stress.csv` (every hit), `stuckhold_summary_plain.txt`, `stuckhold_summary_stress.txt`, `stuckhold_rt_plain.csv`, `stuckhold_rt_summary.txt`.
Rerun: `build_host_tests.ps1 -OutDir <dir> -Only sim_realexec`, then `python docs/sim/data/stuckhold_run.py <exe> <runs>/<set> <set> 8 [RX_NOISE_C=1.0 RX_SUPPLY_AMP=0.03 RX_SUPPLY_SEED=7]` for the sets stuck stuckdelay stuckclean matrix grid weak weakother drop weakhold, then `stuckhold_report.py <runs> out.csv [_N]`.
