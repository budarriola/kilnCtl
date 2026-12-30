# COLDDRIVE: a zone is over-driven at the cold start of a firing

Host simulation only (`sim_realexec`, base origin/dev 2750975d7). Nothing was run on a board or the kiln. Not kiln-verified. Data and scripts: `docs/sim/data/colddrive/` (`cd_gen.py` adds first-ramp profiles to a gains directory, `cd_run.py` first-two-hours survey, `cd_gate.py` whole-firing gate, `cd_tab.py`, `cd_md.py` tables, `colddrive_proto.patch.txt` the prototype, never committed applied). New harness switches, default off: `RX_TRACE3=<csv>` (one row per second and zone: ramp rate, reading, true node, P, I, D, FF, PID duty, relay state) and `RX_SHEATH_S=<s>` (the declared sheath lag setting of the harness, default 60; 0 = compensation off).

## 1. Answer first
**No rule passes the gate; nothing ships.** The over-drive is real and has two different sources (section 2): the climb feedforward of a stored model fitted hot (FFBOUND), and the integral wind-up of a zone with no model while its reading lags (G3EARLY2). A peer bound on the feedforward (rule a) cannot work: the over-driven zone has the same feedforward as its peers. A cold-start factor on the climb term (rule b1) and a held integral while the reading is under 200 C (rule b2) each remove most of the over-shoot of its source, but both cost finish time on a large part of the healthy rows (up to 62 min and up to 171 min), and the first also finishes one healthy row 3 cones short.

## 2. Step 1: second by second (ok3_3z, no current sensor, seed 5)
Zone terms are the executor's own (`last_pid_terms`), duty-seconds are summed over the first 900 s.

**G3EARLY2 row** (gains B, no model, cone 10 profile 80 C/h, start 23 C, middle zone):

| | P | I | D | FF | total duty-s |
|---|---|---|---|---|---|
| first 900 s | 120 | 150 | -15 | 0 | 255 |

The reading lags the node by the tube (reading 25.2 C at 420 s, plan 32.3 C, true node 37 C). P is +0.25 at 420 s, I grows to +0.34 at 840 s (7 to 9 C of error for 14 min x ki 1e-4), so the integral is the larger part. The relay window (60 s) renders duty 0.39 to 0.46 from 420 s on (a 10 s trace shows "1.0" only because the window is on for most of a 10 s average: the earlier G3EARLY2 text "duty 1.0" meant the on-part of the window). Heat goes off at about 940 s with the plan at 44 C and the true node at 85 C (41 C above the plan, the reading 45 C); the reading then climbs 3.0 C/min for 8 more minutes because the tube catches up, which is what guard 3 sees. Which term over-drives: **integral wind-up first (150 duty-s), P on the lag error second (120)**; D is slightly negative; there is no feedforward.

**FFBOUND row** (at_ok3 own result, cone 6 150 C/h, start 18 C):

| zone | P | I | FF | total duty-s |
|---|---|---|---|---|
| bottom | 190 | 22 | 374 | 586 |
| middle | 21 | 1 | 428 | 450 |
| top | -9 | 7 | 407 | 405 |

The feedforward is 95 percent of the duty in the middle and top zone. The model (K 3698, tau 41828 s) says 5.3 C/min per unit duty; the cold plant gives about 10 C/min per unit duty (node 46 C at 300 s, 99 C at 900 s at mean duty 0.52), so a feedforward duty of 0.47 drives the node 43 C above the plan at 900 s while the reading, which lags by the tube, sits on the plan (57.1 C against 55.6 C). The reading then catches up and is 16 C above the plan at 1380 s (91.9 against 75.6). The middle zone's feedforward is only **1.05 to 1.11 times the median of its peers'** over the first 1500 s (0.47 against 0.41 to 0.46): **all three zones are over-driven**, the middle one is not far from its peers. Rule (a) of the brief (bound a zone by a factor of its peers' median or of the kiln's learned ratio) therefore binds nothing at any sensible factor (it would need under 1.05) and was not prototyped. A kiln-wide learned ratio is the same thing as rule b1 below.

## 3. Step 1: how large is the over-shoot of the plan, healthy kilns, first two hours
Survey: plants ok3_3z, own2_3z (ok2), ok_3z (ownerkiln nominal), nom_3z (`size_3h_3z`), large_3z, ok_1z, ok3_1z, large_1z; gains autotune (`at`: ok3 own result, large preset result), the stored result L, bench gains B, each with and without the stored model (`_nomodel`); first ramps 40, 60, 150, 250 C/h; starts 5, 20, 60 C at 150 C/h and 20 C at the others; declared sheath 60 s and 0 s; current sensors on, first 2 h, rows with a trip left out. Table: the worst **reading minus plan** (C) while the reading is under 200 C (the control quantity; the true node leads it by the tube lag, 18 C at 150 C/h cold, which no controller can remove). Columns: base / climb x cold (rule b1) / climb x cold + integral held (rule b1+b2).

| plant | gains | sheath 60: base / climb x cold / + I held | sheath 0: base / climb x cold / + I held |
|---|---|---|---|
| ok3_3z | at | 27 / 10 / 5 | 30 / 13 / 9 |
| ok3_3z | at_nomodel | 0 / 0 / -2 | 1 / 1 / -2 |
| ok3_3z | L | 28 / 8 / 7 | 32 / 13 / 11 |
| ok3_3z | B | 22 / 22 / -1 | 34 / 34 / 4 |
| ok_3z | L | 15 / 8 / 5 | 20 / 12 / 9 |
| ok_3z | L_nomodel | -2 / -2 / -3 | -1 / -1 / -3 |
| ok_3z | B | 4 / 4 / -3 | 13 / 13 / -3 |
| own2_3z | L | 13 / 5 / 3 | 18 / 9 / 6 |
| own2_3z | L_nomodel | -2 / -2 / -2 | -2 / -2 / -2 |
| own2_3z | B | 5 / 5 / -2 | 13 / 13 / -2 |
| nom_3z | at | 34 / 20 / 20 | 37 / 23 / 23 |
| nom_3z | at_nomodel | 6 / 6 / 9 | 6 / 6 / 12 |
| nom_3z | B | 10 / 10 / 10 | 4 / 4 / 0 |
| large_3z | at | 23 / 6 / 6 | 26 / 8 / 8 |
| large_3z | at_nomodel | 2 / 2 / 2 | 1 / 1 / 2 |
| large_3z | B | 0 / 0 / -1 | -2 / -2 / 0 |
| ok_1z | L | 10 / 1 / -2 | 15 / 4 / 0 |
| ok_1z | L_nomodel | -3 / -3 / -3 | -3 / -3 / -3 |
| ok_1z | B | 3 / 3 / -3 | 10 / 10 / -3 |
| ok3_1z | L | 16 / -2 / -3 | 21 / -0 / -3 |
| ok3_1z | L_nomodel | -3 / -3 / -3 | -3 / -3 / -3 |
| ok3_1z | B | 17 / 17 / -3 | 26 / 26 / -2 |
| large_1z | at | 23 / 6 / 6 | 25 / 7 / 6 |
| large_1z | at_nomodel | -0 / -0 / -3 | 0 / 0 / -3 |
| large_1z | B | -0 / -0 / -3 | -2 / -2 / -3 |

Reading of it: **with a stored model the over-shoot is 10 to 37 C** (largest on the nominal-size preset with the large-kiln result, 34 to 37), **bench gains -2 to 34 C** (largest ok3 three-zone and one-zone: 17 to 34), **no model with the autotune or L gains 0 or below** (the loop is slow and under-drives the cold start instead: -3 to -21 C at 250 C/h). Over-shoot grows with the first ramp rate and with the sheath setting 0 (no compensation). It is the same two mechanisms in every plant, with and without the third zone.

## 4. Step 2: prototypes (`colddrive_proto.patch.txt`, `CD_MODE` bit mask, study only)
- (a) peer bound on the feedforward: not built, see section 2.
- (b1) mode 1, **climb term x s(T)**, s = 0.4 at 20 C of the zone's own reading rising linearly to 1.0 at 200 C: the hold term stays. Physics: the model is fitted at 717 to 948 C; a cold kiln has less heat capacity per unit of power, so a hot-fitted climb term over-sizes at the cold start. Out of the picture above 200 C by construction (but not bit-identical later: the integral state differs).
- (b2) mode 8, **integral held** (`pid_state.integral` restored after the call) while the reading is under 200 C and the zone is below its commanded setpoint. Mode 9 = b1 + b2.
- Tried and dropped in the survey: P gain x cold factor (mode 2 / 3: P is the brake once the reading is over the plan, scaling it down makes the over-shoot larger at 150 C/h: ok3_3z B +22 -> +32, ok3_1z B +17 -> +25, ok_3z B +4 -> +12), I gain x the cold factor together with b1 (mode 5: ok3_3z B +22 -> +16, ok3_1z B +17 -> +9: weaker than b2).
Over-shoot (section 3 table): b1 takes the model rows from 10 .. 37 C to -2 .. 23 C and leaves the bench-gain rows alone; b2 takes the bench-gain rows from 0 .. 34 C to -3 .. 10 C, at the price of a cold start that lags the plan by 10 to 19 C at 250 C/h (reading below the plan).

## 5. Step 3: gate (whole healthy firings, no current sensor unless stated, 187 rows of 14 plant / gains pairs: cone 04, 6, 10 and cone 6 with first ramp 60, 150, 250 C/h at a 20 C start, cone 6 at 5 and 60 C, three profiles also with current sensors)
| | base | b1 climb x cold | b1 + b2 (mode 9) |
|---|---|---|---|
| healthy rows (187): guard faults | 15 (13 guard 3, 2 guard 1) | 11, none new, 4 fixed | 7, 9 fixed, **1 new** (nom_3z B 250 C/h) |
| finish later than the base by more than 5 min | | **11 rows**, up to +62 min (large_3z at 250 C/h) | **62 rows**, up to +171 min (large_1z at, cone 04) |
| cone error worse than the base by more than 0.05 | | 8 rows, up to 0.19 | 18 rows, up to 0.29 |
| row finished short that finished on the base | | **1**: ok3_3z L 250 C/h with sensors, 10.03 h, cone -3.04 / -2.54 / -3.57 | 0 |
| survey rows (2 h) with a guard 1 trip | 2 | 2 | 3 |
| weld / dead / weak rows (195, cone 6, relay welded at 100 and 300 C, element dead at 300 and 700 C, weak 50 percent at 100 C, each zone): faults found | 132 | 130 | 132 |
| ... found later by more than 60 s (rows where the base stops on its own false trip, nom_3z at, left out) | | **23**, median 528 s, up to 1868 s, 17 over 300 s | **46**, median 739 s, up to 7724 s, 33 over 300 s |
| ... found by the base only | | 3 (ok3_3z L weld 300 C: 9981 s -> finished; ok3_3z at weak: guard 4 -> short; ok_3z L weak: guard 1 -> finished) | 3 |

Both rules fail the gate: finish time later by more than 5 min on 11 and 62 rows, welds and dead elements found later by more than 60 s, one new short finish (b1). Gate asked: cone within 0.35 and not worse by more than 0.05; finish not later by more than 5 min; guard trips fewer, none new; welded, dead and weak rows not later by more than 60 s; no guard changed.

## 6. What it means
- The over-drive is real and has a clear cause per source; a rule from physics exists for each (hot-fitted climb term; integral wind-up under a lagging reading). Both remove their source's over-shoot by about two thirds (b1) or fully (b2).
- But cutting the cold-start drive changes the whole firing: the kiln reaches the ramp assist's regime later, the stretch and the arrival waits differ, and the finish time moves by tens of minutes in either direction on large kilns (the base's fast start is partly luck: its over-shoot is what finishes a power-limited ramp early). A rule that is tuned to leave the finish time alone would have to leave the over-shoot alone in the power-limited cases.
- G3EARLY2: b2 fixes 9 of the 15 guard faults of the survey rows (b1 4) but adds one new one (nom_3z B 250 C/h) and, on the weld rows, see section 5. The guard 3 stop of a healthy kiln without sensors and without a model stays a documented limit.
- Not done: noise 2 C, power 0.8 / 0.9, hot restart rows, tube lag by `RX_TCLAG_S` (the extra plant lag) and a tuning of s_min (0.4) and the 200 C limit. A milder b1 (s_min 0.7) would move less over-shoot and less finish time; it was not run because the weld and healthy gates take 45 min each and a rule that moves 20 min on a quarter of the rows is still not a pass.
