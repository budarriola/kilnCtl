# ATHIGH: the all-zones autotune at normal firing temperatures (host sim, 2026-12-23)

Measurement only. No firmware behaviour changed. Base origin/dev 6d10f2de8. One sim switch added behind a default-off environment variable (section 6). Data and drivers in `docs/sim/data/athigh/`. Scratch (raw per-row logs, builds) in `C:\wt\athigh_out`, not committed.

Owner requirement (2026-12-23): "Autotune should run to the level I state, not a cold 900 C" and "make sure I can still autotune up to normal firing temps" (cone 6 about 1220 C, cone 10 about 1290 C, kiln maximum 1300 C).

## 0. Summary (read this first)
1. The start is never the problem. A stated test temperature up to the kiln maximum (1300 C) is accepted; above it the start is refused with "T_test 1320.0C is above the kiln maximum 1300.0C (zone 1 max_temp_c)". The start estimate is 10.1 h at 910 C and only 11.8 h at 1290 C (the refusal bound is 17.5 h, the AT-FIT warning 13.6 h), while the runs themselves take 13 to 16 h on owner-like plants. The estimate cannot protect the owner at the top end.
2. A stated level completes only in some cases, and the outcome is not smooth in the stated temperature. Main grid, 108 rows at 1000 to 1290 C (3 variants, mass x1 and x1.5, Top element 0.855 / 1.0 / 0.70 of Mid, six stated levels): 38 complete accepted at the stated level, 8 are accepted but the test was taken LOWER than stated (climb detector; shown only as a terse note), 34 finish but are blocked from storage by a flag (relay skipped for time, reach stop at the 16 h limit, test budget), 9 end in a checkpoint stop (run estimate over 16 h: 9.5 to 11 h of heating, no result), 19 end NOT DONE (the all-zones relay swing guard trips a healthy zone with the swing at 0.93 to 0.99 of the bar).
3. Real-rate plants (mass x2 and x3, the sims' "3 times slower"): at x3 even the 910 C default does not complete (reach stop at 14.5 h or a checkpoint stop). At x2 only the slow variant at 910 C completes (15.4 h, 0.6 h of the 16 left); from 1000 C up nothing does. If the real kiln is that slow, the owner's stated level is not reachable inside 16 h; the run says so, but not in words that name a level that would work.
4. Guards on the way up (real executor, autotune-shaped profile; a harsher stand-in than the engine's own adaptive heat-up): guard 1's current relief holds the windows from stated 1200 C on slow plants and at any level with a weak Top (without it 56 of 96 mass x1 / x1.5 rows end in a guard 1 trip, with it 28); guard 4 then ends 19 of 96 rows in the settle. In the autotune mirror (which can now see the relief) the relief changes 3 of 126 rows and no outcome.
5. Over-temperature: one row (fast, Top 1.0, stated 1290 C, mass x1) peaks at 1297 C against the 1300 C kiln maximum and counts 463 guard 5 "max temp" trips in count mode (a real run would be FAULTED). A stated 1290 C leaves 10 C to the maximum and the dwell overshoot uses it up.
6. Page: the default (910 C on this kiln) is not shown before the start, the temperature the run was really taken at is shown only from the settle on and never next to the stated one, and a test lowered by the climb detector is not announced (only the budget lowering has a plain sentence).

Ranked defects and fixes are in section 7.

## 1. Question 1: can the owner start and complete a stated level? (main grid)
Method. `sim_tube_study` part `ownerreal` (the real engine code on the sim plant, wizard-only settings: tube tau 60, no stored model, wizard max ramp 300 C/h, cold start 19 C), one process per row, `KILN_TUBE_TTEST=<stated C>`. Plants: preset variants nominal / fast / slow (q_w 1750 / 1400 / 2400 W), thermal mass 22000 and 33000 J/C (x1, x1.5), Top element at 1.0 (`KILN_G1AT_TOPRATIO=1.0`), stock 0.855 and 0.70 of Mid. 7 stated temperatures x 18 plants = 126 runs, each with the cone 04 / 6 / 10 firings of the same gains (hold 0 and hold 10 arms). Driver `athigh_run.py --grid main --firing`, data `athigh_main.csv` (flags, phases, T taken, results, hold-duty model against truth, trips, cone offsets). 910 C is the control (the engine default on this kiln).

Note (ATEST 2026-12-23): the 1290 C rows of `athigh_main.csv` are now refused at the start by the 20 C margin rule (a stated level above the lowest tuned maximum minus 20 C), and the relay-swing "N" rows are superseded by `atswing_grid_c7.csv` (19 of them became completions).

Classes: A accepted at the stated level; L accepted but the test was taken lower (flag HR_FIRED, no blocking flag); B finished but a blocking flag keeps it out of storage (AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS); S checkpoint stop; N not done. The cell shows hours and, for B, the blocking flags, for L the temperature actually taken.

| plant (variant, mass J/C, Top element) | 910 | 1000 | 1100 | 1200 | 1220 | 1250 | 1290 |
|---|---|---|---|---|---|---|---|
| nominal 22000 stock | A 9.32h | A 9.88h | A 12.55h | A 13.89h | N 14.34h | N 14.23h | B 14.05h RELAY_SKIPPED |
| nominal 22000 1.0 | A 9.30h | A 10.02h | N 10.36h | N 14.36h | N 13.73h | B 15.40h RELAY_SKIPPED,RELAY_TIME | B 13.54h RELAY_SKIPPED |
| nominal 22000 0.7 | A 11.81h | A 12.63h | A 13.42h | A 14.42h | N 14.58h | B 14.36h RELAY_SKIPPED | N 14.15h |
| nominal 33000 stock | A 15.26h | A 14.75h | B 16.00h RELAY_SKIPPED | B 14.50h REACH_STOP,T_TEST_BUDGET | B 14.50h REACH_STOP,T_TEST_BUDGET | A 14.77h | B 14.94h RELAY_SKIPPED |
| nominal 33000 1.0 | A 14.99h | A 13.65h | A 15.04h | A 13.95h | N 13.83h | N 14.27h | B 14.72h RELAY_SKIPPED |
| nominal 33000 0.7 | A 14.48h | B 15.33h RELAY_SKIPPED,RELAY_TIME | B 16.00h RELAY_SKIPPED | B 14.50h REACH_STOP | B 14.50h REACH_STOP | B 14.50h REACH_STOP,T_TEST_BUDGET | S 9.56h |
| fast 22000 stock | A 11.23h | A 9.59h | A 12.90h | A 13.09h | N 12.90h | N 13.24h | B 14.04h RELAY_SKIPPED |
| fast 22000 1.0 | A 11.36h | A 9.54h | A 12.42h | A 13.11h | N 10.73h | N 10.95h | B 13.29h RELAY_SKIPPED |
| fast 22000 0.7 | A 9.05h | A 12.06h | A 12.81h | N 13.76h | N 13.39h | N 14.67h | B 14.14h RELAY_SKIPPED |
| fast 33000 stock | A 13.08h | A 14.08h | A 14.73h | B 16.00h RELAY_SKIPPED | B 15.81h RELAY_SKIPPED,RELAY_TIME,T_TES | B 14.50h REACH_STOP,T_TEST_BUDGET | B 14.50h REACH_STOP,T_TEST_BUDGET |
| fast 33000 1.0 | A 13.16h | A 14.66h | B 15.93h RELAY_SKIPPED,RELAY_TIME | A 15.62h | B 16.00h RELAY_SKIPPED | A 13.70h | B 14.50h REACH_STOP,T_TEST_BUDGET |
| fast 33000 0.7 | A 10.73h | B 15.20h RELAY_SKIPPED,RELAY_TIME | A 15.46h | B 14.50h REACH_STOP,T_TEST_BUDGET | B 14.50h REACH_STOP | B 14.50h REACH_STOP | B 14.50h REACH_STOP |
| slow 22000 stock | A 10.05h | A 14.91h | A 13.41h | N 13.27h | L 13.44h 1139 | L 15.76h 1136 | L 14.27h 1138 |
| slow 22000 1.0 | A 10.76h | A 10.51h | A 13.04h | A 13.04h | A 13.28h | N 13.04h | N 13.19h |
| slow 22000 0.7 | A 12.02h | A 13.07h | L 13.11h 1031 | L 13.10h 1033 | L 13.00h 1031 | L 12.65h 1031 | L 12.46h 1025 |
| slow 33000 stock | A 11.35h | A 15.07h | A 14.10h | B 15.58h RELAY_SKIPPED,RELAY_TIME,T_TES | S 9.52h | S 9.79h | S 10.20h |
| slow 33000 1.0 | A 12.62h | A 14.89h | A 14.31h | B 15.80h RELAY_SKIPPED,RELAY_TIME,T_TES | B 14.50h REACH_STOP,T_TEST_BUDGET | B 14.50h REACH_STOP,T_TEST_BUDGET | S 9.74h |
| slow 33000 0.7 | B 15.14h RELAY_SKIPPED,RELAY_TIME | A 15.53h | B 14.50h REACH_STOP,T_TEST_BUDGET | S 10.03h | S 10.23h | S 10.70h | S 11.10h |

Start decision: in all 126 rows the start was accepted. The estimate is a function of the stated temperature only (candle 2.26 h, ramp to T_cp at 240 C/h, checkpoint hold 55 min, climb at 195 C/h then 150 C/h over the last 100 C, settle 45 min, dwell 90 min, relay 60 min): 910 C 10.1 h, 1000 10.5, 1100 10.9, 1200 11.4, 1220 11.5, 1250 11.6, 1290 11.8, 1300 11.8 h. Actual run time against the 16 h cap (accepted x1 rows): 9.3 h at 910 C, 9.6 to 14.9 h from 1000 to 1290; blocked rows ended at 14.5 h (reach stop, "the 90 min dwell no longer fits the 16 h limit") or 16.0 h (cap). At the 910 C control, mass x1.5 rows already take 13.1 to 15.3 h (nominal 15.26 h: 0.7 h left).

What the runs did, by cause (main grid, T >= 1000):
- Relay swing guard (N, 19 rows; mass x1 plants 1100..1290 C and nominal x1.5 Top 1.0 at 1220 and 1250): "zone 1: relay guard tripped: relay cycling but only 8.23C swing in 15.0min (need >=8.85C)". At 1220 to 1290 C the swing is 0.93 to 0.99 of the bar. The result is lost after 10.4 to 14.7 h of heating. Whether a stated level between 1100 and 1250 C completes on one plant flips from one stated temperature to the next (`athigh_fine.csv`, nominal x1, stock Top: A at 1120, N at 1130, A at 1140 to 1170, N at 1180, A at 1200 and 1210, N at 1220).
- Relay skipped (B): at 1290 C on x1 plants the dwell ends late and the relay stage does not fit (RELAY_SKIPPED, sometimes RELAY_TIME): only the dwell measurement exists, the result is not accepted.
- Reach stop / test budget (B): mass x1.5 from 1100 to 1250 C. T_TEST_BUDGET lowers the test to the lagging zone's reading (1198 for 1200 stated; 1037 for 1100 on slow x1.5 Top 0.70) and the result is not accepted.
- Checkpoint stop (S, 9 rows; slow x1.5 at 1200 or 1220 and up, nominal x1.5 Top 0.70 at 1290): the engine re-estimates the whole run at the checkpoint, finds it over 16 h and stops with a flagged checkpoint result (CP_STOP, CP_ESTIMATE). Cost 9.5 to 11.1 h of heating, no gains.
- Climb detector (L, 8 rows, slow x1, Top 0.855 or 0.70): accepted with the test taken at 1025 to 1139 C when 1100 to 1290 C was stated (flag HR_FIRED only; the Notes line reads "climb detector fired").

Quality of what was produced (accepted rows, A and L, 63 rows over the main grid):
| stated C | accepted rows | max hold-duty error of the loss model at 1285 C (model minus truth) | cone 6 offset (hold 10 arm), all zones | cone 10 offset (hold 10 arm) |
|---|---|---|---|---|
| 910 | 17 | 0.27 | -0.64 .. +3.36 | -1.55 .. +2.13 |
| 1000 | 16 | 0.23 | -0.60 .. +3.36 | -1.66 .. +2.12 |
| 1100 | 13 | 0.22 | -0.60 .. +3.36 | -1.55 .. +2.13 |
| 1200 | 8 | 0.24 | -0.17 .. +3.36 | -1.55 .. +0.02 |
| 1220 | 3 | 0.23 | -0.20 .. +3.36 | -1.55 .. +1.42 |
| 1250 | 4 | 0.21 | -0.06 .. +3.36 | -1.55 .. +1.43 |
| 1290 | 2 | 0.25 | -0.18 .. +3.36 | -1.55 .. +1.42 |

The extremes belong to the slow plants with a weak Top element (the known weak-Top and cone 10 findings of WEAKTOP_STUDY / C10WEAK_STUDY; the same rows at 910 C) and do not depend on the stated level. On every accepted nominal and fast row (Top 0.855 or 1.0) cone 6 and cone 10 come within 0.1 cone in both arms at every stated level with no guard trip in the firing sim: raising the level to 1200 to 1290 C neither improves nor degrades the result. The loss model is within 0.27 duty fraction of the truth at 1285 C everywhere. Two accepted-but-lowered cases matter: slow x1, Top 0.70, stated 1100 to 1290 C: the test was taken at 1025 to 1033 C and the gains fire cone 6 at +3.35 and cone 10 at -1.55 with 64 to 114 guard 1 "heating failed" trips (count mode) in the firings; slow x1, Top 0.855, stated 1220 to 1290 C (taken at 1136 to 1139 C): cone 10 +1.15 / +1.42 (the known slow-kiln cone 10 over-fire).

Guard trips inside the autotune (count mode, mirror guards): none in 122 of 126 rows. Four rows have trips: slow x1.5 Top 0.70 at 1100 C: 9 (guard 1 "heating failed", first at 47601 s, zone 3, in the dwell); slow x1 Top 0.70 at 1200 and 1220 C: 4 and 1 (guard 1, 35228 and 35173 s, zone 3); fast x1 Top 1.0 at 1290 C: 463 (guard 5 "max temp", first at 35037 s, zone 3: reading 1295.4 C against 1300.0 C, the dwell of a 1290 C test overshooting by 5 C).

## 2. Question 2: the real-rate plant
Which preset matches which measurement (OWNER_REAL_PRESET.md, GUARD12_STUDY.md "Real-rate plant"): the committed owner_real fit (mass 22000 J/C, x1) reproduces the 2026-12-19 cold trace: first responses 203 / 138 / 123 s (slow variant; real 227 / 141 / 137) and a full-power cold rate k' of 4.2 / 6.9 / 5.7 C/min bottom / middle / top (real 6 to 7 C/min), so on those two measurements x1 already is the real kiln. "The sims are about 3 times too fast" refers to the long climb and the whole run, which a 25 minute cold trace cannot identify (deep wall capacity). The sims' standing real-rate bracket is mass x3 (`KILN_TUBE_CTOT=66000`: first responses 305 / 183 / 172 s, cold rate 1.4 / 2.8 / 2.0 C/min, slower than the measured cold rate); x2 (44000) lies between (264 / 155 / 152 s, 2.2 / 4.2 / 3.3 C/min). No preset reproduces the measured cold rate and a 3 times slower climb together; the two columns below bracket it.

Rows (nominal and slow variants, Top 0.855 and 0.70, stated 910 to 1290 C), `athigh_run.py --grid real --firing`, `athigh_real.csv`, classes as above:

| plant (variant, mass J/C, Top element) | 910 | 1000 | 1100 | 1200 | 1220 | 1250 | 1290 |
|---|---|---|---|---|---|---|---|
| nominal 44000 stock | B 15.18h RELAY_SKIPPED,RELAY_TIME | B 16.00h RELAY_SKIPPED | B 14.50h REACH_STOP | B 14.50h REACH_STOP,T_TEST_BUDGET | B 14.50h REACH_STOP,T_TEST_BUDGET | S 10.66h | S 11.06h |
| nominal 44000 0.7 | B 16.00h RELAY_SKIPPED | B 14.50h REACH_STOP | B 14.50h REACH_STOP | S 10.78h | S 10.98h | S 11.28h | S 11.68h |
| nominal 66000 stock | B 14.50h REACH_STOP | B 14.50h REACH_STOP,T_TEST_BUDGET | B 14.50h REACH_STOP | S 13.11h | S 13.96h | S 14.35h | B 11.21h REACH_STOP |
| nominal 66000 0.7 | B 14.50h REACH_STOP | S 11.35h | S 12.50h | S 13.71h | S 13.96h | S 14.35h | B 11.21h REACH_STOP |
| slow 44000 stock | A 15.42h | B 14.50h REACH_STOP | S 10.02h | S 11.02h | S 11.22h | S 11.52h | S 11.93h |
| slow 44000 0.7 | B 14.50h REACH_STOP | B 14.50h REACH_STOP,T_TEST_BUDGET | S 10.72h | S 11.72h | S 11.93h | S 12.31h | S 12.92h |
| slow 66000 stock | B 14.50h REACH_STOP,T_TEST_BUDGET | S 11.94h | S 13.27h | B 12.42h REACH_STOP | B 11.12h REACH_STOP | B 9.31h REACH_STOP | B 8.05h REACH_STOP |
| slow 66000 0.7 | S 10.87h | S 11.98h | S 13.31h | B 11.53h REACH_STOP | B 10.57h REACH_STOP | B 9.25h REACH_STOP | B 8.05h REACH_STOP |

Time against 16 h at 1220 and 1290 C: nominal x2: 14.5 h, reach stop with the test lowered to 1179 C (1220 stated), checkpoint stop at 1250 and 1290 C after 10.7 to 11.1 h (nothing stored). Nominal x3: checkpoint stop after 13.1 to 14.4 h at 1200 to 1250 C; at 1290 C a reach stop at 11.2 h with the peak at 810 C. Slow x3: reach stop with the peak at 540 to 840 C after 8 to 12.4 h. At the 910 C default on mass x3 the run is already at the cap (14.5 h reach stop). The checkpoint stops leave no time and no result. If the real kiln is as slow as mass x2 to x3, the all-zones autotune at normal firing temperature does not complete within 16 h; the owner then needs another route (section 7, fix 5).

## 3. Question 3: guards on the way up (real executor, autotune-shaped profile)
Method as G1SLOW_STUDY.md section 13: `sim_realexec` (the real `profile_executor_run`, real guards, CT evidence and Pico model in the loop) on a build with `docs/sim/data/g1at/g1at_study_thermal_guard.patch` applied in a scratch worktree (the patch only adds the `G1AT_LOG` window lines and the `G1AT_NORELIEF` switch; not committed). Plants nominal and slow, mass 22000 / 33000 / 66000, Top stock and 0.70 (`RX_WEAK_FRAC 0.819`), stated 1000, 1100, 1200, 1220, 1250, 1290; bootstrap PI (kp 0.028, Ti 3600 s, no stored model). Profile A: candle 80 C/h to 120 C + 1 h, 300 C/h to T_cp = 19 + 0.75 (T - 19) + 55 min, 300 C/h to T - 100, 150 C/h to T, 2 h at T. Profile B: the same, then 150 C/h from T_cp to T. Relief on and off, 288 planned rows (two, profile B slow x3 Top 0.70 relief on at 1100 and 1250 C, did not finish in the tool limit and are blank). Driver `athigh_g1.py`, data `athigh_g1.csv`: per row the end (done / fault / capped at 20 h), the first guard trip with zone, second and phase of its setpoint, the smallest guard 1 margin (window rise minus the 5 C bar, windows judged at the rail) per phase, windows saved by the current relief, and the largest guard 4 clock (trip at 600 s) per phase.

Limits of this stand-in, before the numbers: the engine's own heat-up adapts its rate (Q4 duty cap, hold-now detector, ramp assist) and never demands a fixed 300 C/h; this profile does, with a bootstrap PI that does not follow it on the slow and weak plants, so some trips are partly an artifact of the demanded ramp. It is the harshest reading of the real guards, not a prediction.

Smallest guard 1 margin per phase, stock Top, relief on, profile B (C of rise above the bar; climb / settle):
| stated | nominal x1 | nominal x1.5 | slow x1 | slow x1.5 |
|---|---|---|---|---|
| 1000 | 20.4 / 16.6 | 6.2 / 5.5 | 17.9 / 6.5 | 11.2 / 10.6 |
| 1100 | 17.1 / 18.6 | 6.5 / 4.8 | 15.0 / 4.5 | 7.9 / 9.2 |
| 1200 | 19.3 / 4.8 | 7.6 / 8.3 | 4.8 / -5.9 (guard 1 trip) | 9.6 / -12.6 (relief held 7 windows) |
| 1220 | 14.7 / 8.8 | 10.1 / 4.5 | 5.6 / -16.6 (guard 1 trip) | 7.5 / -11.7 (guard 1 trip) |
| 1250 | 17.1 / 6.2 | 9.9 / 6.7 | 11.8 / -10.7 (guard 1 trip) | 7.0 / -7.6 (guard 1 trip) |
| 1290 | 9.0 / -6.3 (relief held 1) | 11.6 / -5.7 | 9.9 / -9.9 (capped; relief held 21) | 5.5 / -0.4 (guard 4 trip) |
(First leg below T_cp: margins +5 to +29 C on x1 and x1.5 plants in every row; negative only on some x3 rows.)

Findings.
- The margin is spent in the settle above about 1150 C and in the climb of weak plants. On healthy nominal plants the smallest margin stays positive until the stated level reaches 1290 C; on slow plants it goes to -6 .. -17 C from 1200 C (a negative margin is a window short of the bar: the run lives on rule (d) or the relief, otherwise guard 1 trips).
- Guard 1's current relief WAS what held a window, from 1200 C on slow plants and at any level on weak-Top plants. Pairs relief on / off, mass x1 and x1.5 (48 per profile): profile A 26 differ, 28 end in a guard 1 trip without the relief, 14 with it (12 guard 4, 2 guard 1); profile B 28 differ, 28 without, 14 with (7 guard 4, 7 guard 1). Mass x3 (24 per profile): 4 and 6 differ; 6 and 5 end in guard 4 with the relief on (bottom zone, clock 591 to 599 s: the plant cannot keep the planned rate).
- Guard 4: on rows without trips the largest clock stays under 5 s on x1 and x1.5 plants up to 1100 C; on slow and weak-Top plants at 1200 C and above the clock reaches 592 to 600 s in the settle on the Top zone. A guard 4 trip in the settle replaces the guard 1 trip that the relief prevented; the relief does not touch guard 4.
- The autotune mirror: `sim_tube_study` never saw the relief. With the new switch (section 6) the same 126 ownerreal rows ran three ways (`athigh_main.csv` plain, `athigh_mirror_ct.csv` with `KILN_TUBE_CT=1`, `athigh_mirror_relief.csv` with `KILN_TUBE_CT=1 KILN_ATHIGH_RELIEF=1`): plain and CT identical in all 126 rows; the relief changes 3 rows, all slow with Top 0.70 and a lowered test (trips counted 9 to 2, 4 to 1, 1 to 0; same state, end second and flags). In the engine's own heat-up the relief matters little; the stand-in profile exaggerates it.
- No Pico trip in any row of either harness (the sims set the Pico absolute maximum equal to the 1300 C kiln maximum; the commissioned value was not read).

## 4. Question 4: what limits the highest usable test temperature
Highest stated temperature that completes accepted at the stated level (class A) on each plant, from the main, fine (every 10 C from 1120 to 1300) and real grids; the first non-A at or above 910 C is shown with its class:
| plant | highest A | first non-A | behaviour above |
|---|---|---|---|
| nominal x1, stock Top | 1210 | 1130 (N) | alternating A / N, N and B (relay skipped) from 1260 |
| nominal x1, Top 1.0 | 1000 | 1100 (N) | N, then B from 1250 |
| nominal x1, Top 0.70 | 1200 | 1220 (N) | N / B |
| fast x1, stock Top | 1200 | 1210 (N) | N 1210..1250, B from 1260 |
| fast x1, Top 1.0 | 1200 | 1220 (N) | N, B at 1290 |
| slow x1, stock Top | 1120 | 1130 (N) | N / L: from 1150 the climb detector lowers the test to 1136..1141 |
| slow x1, Top 1.0 | 1220 | 1250 (N) | N |
| slow x1, Top 0.70 | 1000 | 1100 (L) | L: test taken at 1025..1033 whatever is stated |
| nominal x1.5, stock Top | 1250 | 1100 (B) | B (budget, reach stop 14.5 h) with isolated A |
| slow x1.5, stock Top | 1160 | 1170 (B) | B (relay skipped, budget), S from 1220 |
| slow x1.5, Top 0.70 | 1000 | 910 (B) | S from 1200 |
| slow x2, stock Top | 910 | 1000 (B) | B then S from 1100 |
| nominal x2, x3 and slow x3 | none | 910 | B / S |

The limiting factors, in the order they bite (measured):
1. The 16 h cap inside the run, from mass x1.5 up: climb and settle take 8 to 11 h at 1000 to 1100 C and 11 to 13.5 h above. When the budget hold fires the test is lowered to the lagging zone's reading (T_TEST_BUDGET, blocked from storage); when the checkpoint estimate is over 16 h the run stops there (S). Neither the start estimate nor the AT-FIT warning sees it: both are blind to the plant (11.8 h at 1290 C for every plant).
2. The relay swing guard on x1 plants from about 1100 C: the 15 min swing falls to 0.93 to 0.99 of the 2 x rl_h bar as the hold duty approaches 1.0. This, not heat or time, is why a nominal x1 kiln does not complete at 1220 and 1250 C.
3. The relay skipped for time (B) at 1290 C on x1 plants.
4. The climb detector on a slow or weak zone: ends the climb at 1025 to 1141 C and silently lowers the test (class L).
5. Element power near the top: not the limit here (hold duty at 1285 C is 0.66 to 0.99 of full power; the weak Top reaches 0.99, so a Top weaker than 0.70 of Mid would hit it first). The kiln maximum check refuses only above 1300 C. The 1300 C maximum is the hard limit: stated 1290 C leaves 10 C and one row overshoots by 7 C (fast, Top 1.0: peak 1297 C, guard 5 count 463).
6. The Pico absolute maximum: no trip in any sim row.

Above the highest A what happens is a lowered test (L, or T_TEST_BUDGET), a blocked relay (B), a checkpoint stop (S) or the relay guard (N). Refusal exists only above the kiln maximum; a level the plant cannot reach in 16 h is not refused at the start.

## 5. Question 5: what the page and the status show
Read from `zones_page.html`, `dashboard_autotune_http.c`, `autotune_engine_allzones.c`.
- Default shown before the start? No. The field `azTTest` shows the placeholder "default"; the value it stands for (910 C on a 1300 C kiln, `autotune_az_default_t_test_c`) appears nowhere before the start. The hint says nothing of the 16 h limit or a maximum; the field accepts up to 1400 C and the server refuses above the kiln maximum (message in section 0).
- Is the temperature the test was really taken at shown? Only from the settle on: `az_t_test_c` is NaN until the climb ends (set when the phase reaches SETTLE or on a reach stop), then the status line reads "test 1139 C". The stated value is never shown beside it. A checkpoint stop shows no temperature (T_test is NaN).
- Is a lowered test announced in plain words? Only the budget lowering: `t_test_budget` has a full sentence ("the test temperature was lowered to the slowest zone's reading because the climb was too slow for the 16 hour limit ... the result is not accepted"). The climb detector lowering (`hr_fired`) has no sentence, is not in the flagged list, and the result is accepted: class L above, 8 accepted rows with the test 100 to 250 C below the stated level. `cp_stop` reads "the checkpoint stopped the run (checkpoint stop)" with no reason (the run estimate was over 16 h at that level) and no level that would fit.
- Start warning: AT-FIT warns when the predicted total reaches 13.6 h. With no stored model the prediction equals the start estimate (11.8 h at most), so no warning appears at any stated level; no run of this study that ended at the cap or in a checkpoint stop was warned about.

## 6. Sim switch added (default off) and checks
- `KILN_ATHIGH_RELIEF=1` in `firmware/KilnFW/App/test/sim_tube_study.c` (the guard mirror of the autotune sims): gives `thermal_guard_input_t` the executor's relief inputs, `ct_g4_threshold_a = 1.5 A` and `peer_setpoint_c` = each channel's own setpoint. Effective only together with `KILN_TUBE_CT=1` (CT evidence). Default off: output unchanged (plain and `KILN_TUBE_CT=1` runs identical in all 126 rows).
- Checks run on this tree: `sim_tube_study` default run (no environment): 301 checks, 0 failed (the 301 of G1SLOW_STUDY section 13); `sim_realexec` self-check: all passed (0 failed). `sim_at_m1` and `sim_at_e3q` were not changed (no source or shared header touched) and were not run.
- The G1AT patch was used in a throwaway worktree only.
- Reproduce: build `sim_tube_study` and `sim_realexec` with `build_host_tests.ps1 -OutDir <dir> -Only 'sim_tube_study|sim_realexec'` (set `KILN_TUBE_PART=ownerfit KILN_OWNERFIT_ITERS=0` so the build's own run is quick), then `python athigh_run.py <sim_tube_study.exe> <out> <csv> --grid main|real|fine [--firing]`, `python athigh_g1.py <patched sim_realexec.exe> docs/sim/data/g1slow_plants <work> <csv> --both`, `python athigh_tables.py main.csv real.csv fine.csv g1.csv`.

## 7. Defects found, ranked, with proposed fixes (not implemented)
1. HIGH (lost run): the relay swing guard trips a healthy relay at high T. Evidence: 19 NOT DONE rows, swings at 0.93 to 0.99 of the `2 x rl_h` bar after 10.4 to 14.7 h of heating. Fix: scale the bar by the headroom the relay really has (its high level is capped at duty 1.0 and the hold duty near 1285 C is 0.8 to 1.0), or lower the bar to about 1.5 x rl_h above 1000 C. Cost: one expression in `az_rl_guard_zone` (autotune_engine_allzones_relay.c:829), the pinned relay-guard tests and one host row; expected effect: the nominal x1 rows at 1220 to 1250 C complete (needs a rerun of this grid).
2. HIGH (over-temperature): stated 1290 C leaves 10 C to the 1300 C maximum and the dwell overshoots by up to 7 C (fast plant: guard 5 trips, peak 1297 C). Fix: at the start refuse or lower a level above `kiln_max - 20 C` with a plain message, or hold the dwell setpoint 10 C under the maximum. Cost: one comparison in `az_check_t_test`, one message, one host test row.
3. HIGH (misleading): the climb detector lowers the test silently (class L, 100 to 250 C) and the result is accepted; the over-fire of such gains reaches +3.35 cone 6. Fix: for an explicit stated level, treat HR_FIRED with a test more than 10 C under it as a flagged result in plain words ("the test was taken at 1139 C instead of the stated 1220 C because a zone stopped climbing") and decide with the owner whether it is also blocked from storage. Cost: a flag text entry, a `t_test_stated_c` status field; the blocking choice is an owner decision.
4. HIGH (the start estimate is blind to the plant): 11.8 h at 1290 C for every plant; runs take 13 to 16 h or stop. Fix: scale the climb, settle and dwell terms by the cold rate measured in the candle and ramp-1 legs, and at the checkpoint refuse with a plain reason naming the highest level that fits 16 h ("at this heating rate about N C fits"); let AT-FIT's warning use the same estimate. Cost: medium (an estimate term, a message); the checkpoint decision already computes the run estimate.
5. MEDIUM: nothing above the default completes if the real kiln is x2 to x3 slower; the 16 h stays by owner decision. Options for the owner: (a) accept a flagged result from a budget-lowered test (T_TEST_BUDGET results are blocked today), (b) end the dwell early and fit the loss model from the climb, (c) a "highest level that fits" start. Cost: needs a design decision.
6. MEDIUM (page): default not shown before the start; stated against taken not shown; the 1300 C maximum not mentioned. Fix: show "default 910 C (70 % of the lowest zone maximum)" under the field, "stated X, taken Y" in the status, name the maximum in the start refusal and in the hint. Cost: page text, one status field, pinned UI tests.
7. MEDIUM (open): guard 4 in the settle ends healthy slow weak-Top runs from 1200 C in the fixed-profile stand-in (19 of 96 rows); the engine's own heat-up showed no guard 4 trip in the mirror, so the finding is open pending a real-executor run with the engine's schedule. No fix proposed before that.
8. LOW (docs): `autotune_engine.h` near line 678 says the default T_test is "85 % of the lowest tuned zone max_temp_c"; the code (`autotune_az_default_t_test_c`, constant 0.70, floor `min(0.85 x max, 800 C)`) gives 910 C on this kiln. Stale comment; suggested text "max(0.70 x max, min(0.85 x max, 800 C))". The comment at `AUTOTUNE_AZ_T_TEST_DEFAULT_FRACTION` is correct.

Proposed wording for KNOWN_ISSUES (not applied): "All-zones autotune at a stated test temperature: the start accepts any value up to the kiln maximum and estimates 10 to 12 h whatever the plant; on kilns heavier than the committed owner_real fit (mass x1.5 and up) the 16 h limit ends the run above about 1100 C (checkpoint stop, reach stop or a lowered, unaccepted test); on lighter ones the relay swing guard trips a healthy zone between 1100 and 1250 C. A test lowered by the climb detector is accepted and shown only as a note. A stated 1290 C overshoots to within 3 C of the 1300 C maximum on one plant."

## 8. What was not run
The real kiln and any hardware; the engine's own heat-up through the real executor (the stand-in profile was used for guards, section 3); stored-model second runs (every row is a first autotune, wizard settings only); the single-zone autotune; kiln maximums other than 1300 C; mismatch plants (`KILN_MM`); two profile B guard rows (slow x3, Top 0.70, relief on, 1100 and 1250 C); every fix above; `sim_at_m1`, `sim_at_e3q`, SaftyFW and the full check suite (agents do not run them). The Top-weaker-than-0.70 plants and a measured loss at 1250 C and above on the real kiln are the main open uncertainties: the loss model is the sims' and the real kiln's hot capacity may be larger, which lengthens every row.

## ATLOW follow-up (2026-12-23)
The quality of a lowered test, acceptance rules, the start estimate, x2/x3 and guard 4 in the settle are measured in `ATLOW_STUDY.md` (data `docs/sim/data/athigh/atlow_*`).

## 9. atswing (2026-12-23): the relay swing bar at normal firing temperatures
Package "atswing", defect 1 of section 7. Base 5a505d528 (dev 6d10f2de8 plus the study). Prototype and tracing: `docs/sim/data/athigh/atswing_proto.patch.txt` (not applied; `ATSW_CAND`, `ATSW_TRACE`, host builds only). Drivers `atswing_trace.py`, `atswing_grid.py` (the athigh main grid, only rows whose dev run reached the relay: 82 of 126, the others cannot change), `atswing_faults.py`, `atswing_faultcmp.py`, `atswing_margin.py`; data `atswing_grid_c<n>.csv`, `atswing_f_c<n>_T<default|1200>.csv`, `atswing_margin_c4.txt`, `atswing_margin_c5.txt`, `atswing_trace_nominal.txt`. All grid rows with `KILN_TUBE_CT=1` (current sensor on every zone; identical to the CT-off rows of section 1). The dev rows reproduce exactly (candidate 0: 19 swing trips, 0 rows differ from `ct.csv`).

### 9.1 Reproduction and cause (nominal x1, stock Top, first tripping zone = zone 1)
| test C | rl_h C | bar 2 h C | first 15 min swing zone 1 C | swing / bar | u_hold (mean of zones, model) | d_max | hi level time / lo level time per half cycle | mean amplitude a at d = 0.1 |
|---|---|---|---|---|---|---|---|---|
| 910 | 2.66 | 5.32 | at least 9.97 (all 3 zones) | at least 1.9 | 0.383 | 0.383 | 115 s / 141 s | 3.3 C |
| 1100 | 4.33 | 8.66 | 11.53 | 1.33 | 0.524 | 0.386 | 145 s / 118 s | 7.0 C |
| 1220 | 4.42 | 8.85 | 8.23 (trips) | 0.93 | 0.627 | 0.283 | 149 s / 171 s | 7.5 C |
| 1250 | 4.37 | 8.75 | 8.46 (trips) | 0.97 | 0.655 | 0.254 | 150 s / 172 s | 6.9 C |
Hold duty per zone from the stored model (`athigh_main.csv`, nominal x1 stock Top): 1200 C 0.53 / 0.58 / 0.68 (true 0.59 / 0.60 / 0.63), 1285 C 0.59 / 0.66 / 0.78 (true 0.66 / 0.68 / 0.72). The relay starts at d = 0.1 and grows d only at a completed cycle (0.1, 0.19, 0.28 at 1220 C), so the first 15 min window holds just the first two to three half cycles. Later windows are not always safer. In the row nominal x1, Top 0.7, stated 1290 C, taken at 1227 C, the relay amplitude d is held at d_max 0.119 from the first relay edge, and both windows sit at 0.95 and 0.96 of 2 x h. Three other rows have a later window at 1.11 to 1.12. The low swing there comes from the Top zone's headroom (d_max), not from the ramp of d. That is why a temperature taper was chosen over a "first window only" rule. Cause: the bar is 2 x rl_h, the width of the relay's own hysteresis band for the MEAN reading, while the guard judges ONE zone (the zone that follows the mean least). rl_h is three times the dwell noise sigma and rose from 2.7 C at 910 C to 4.3 to 4.4 C from 1100 C; the swing the first small-d cycles give a single zone stays about 8 to 9 C, so swing / bar fell from 1.9 (910 C) through 1.33 (1100 C) to 0.93 (1220 C). The zone's headroom is NOT what shrinks: min(u_hold, 1 - u_hold) is 0.38 at 910 C and 0.37 at 1220 C (the study's explanation by headroom is not borne out); the high temperature mainly shrinks d_max (0.38 to 0.28 to 0.25, set by the Top zone, whose hold duty reaches 0.72) and lets rl_h grow.

### 9.2 Candidates, healthy grid (82 relay-reaching rows of the 126; 910 C rows: identical to dev in every candidate)
| # | bar | swing trips (dev 19) | rows changed vs dev | x1 rows 1000 to 1250 C ended by swing | 910 C rows changed |
|---|---|---|---|---|---|
| 0 | dev: 2 h | 19 | 0 | 15 | 0 |
| 1 | (a) 2 h x clamp(d_max / 0.38, 0.5, 1), all T | 9 | 10 | 7 | 0 |
| 2 | (a) the same, only above 1000 C | 9 | 10 | 7 | 0 |
| 3 | (b) 1.5 h above 1000 C | 1 (fast, stock Top, 1250 C: swing 8.18, bar 9.3 at h 6.2) | 18 | 0 | 0 |
| 4 | (b) 1.0 h above 1000 C | 0 | 19 | 0 | 0 |
| 5 | (c) first window 1 h, later 0.5 x the largest earlier window swing of the same zone | 0 | 19 | 0 | 0 |
| 6 | reference: swing check off (bar 0.001 C) | 0 | 19 | 0 | 0 |
| 7 | (b') 2 h to 1000 C, falling linearly to 1 h at 1100 C, 1 h above | 0 | 19 | 0 | 0 |
Candidate (a) does not meet the bar because the headroom measure from the model barely moves (see 9.1); scaling by d_max helps only the rows with a small d_max. Smallest swing / bar over every window of every row from 1000 C: candidate 4 or 7 at 1 h: 1.32 (fast stock Top 1250 C); at the dev bar the same windows give 0.66 (`atswing_margin_c4.txt`); rows with a window under the dev bar: 19 of 60 traced rows; a window at 1000 C has margin 1.11 at the dev bar (slow, x1.5, Top 1.0), unchanged by any candidate, so 1000 C is the thin edge of the taper.
The 19 rows that changed (the same 19 for every candidate that passes): all end DONE instead of NOT DONE 10.4 to 14.7 h in, 0.3 to 0.45 h later than the swing trip had ended them; 18 are storable (no blocking flag), 4 of those with the test taken lower than stated by the climb detector (HR_FIRED: slow stock 1200 -> 1140 C, slow Top 1.0 1250 -> 1221 C, nominal Top 0.7 1290 -> 1227 C, slow Top 1.0 1290 -> 1225 C); one (fast, Top 1.0, 1250 C) ends with RELAY_LIMIT and MISMATCH (blocked, not a swing matter). No stored gains changed in any other row. Rows are listed in `atswing_grid_c7.csv` against `athigh_main.csv`.

### 9.3 Candidates, relay-phase faults (84 rows per temperature and candidate: plants nominal and slow x1, 7 fault classes, 3 zones, injected 300 and 900 s into the relay; `KILN_G1AT_RLFAULT`)
At the default 910 C: candidates 3, 4, 5, 7 give the same end, the same text and the same true peaks as dev in all 84 rows (dead element 9 of 12 ended by guard 4, open contactor 12, welded relay 12 by guard 3 by current, pulled 12, stuck exact 7, slides 0: the known gaps).
At 1200 C dev cannot be the reference: 28 of its 84 rows (26 of the 42 slow-plant rows, 2 nominal) are ended by the false swing trip of a healthy zone, in the first window, before the injected fault shows. Against dev these rows end later (up to 2565 s) and the true peak is up to 30 C higher (the real guard needs its own 600 to 1250 s after the injection), and the 12 slide rows that dev ends falsely run on to a Quick result with the slide undetected, as they do at 910 C. Taken literally the stated bar cannot be met by any candidate that cures the healthy defect. The fair reference is candidate 6 (swing check off): candidates 4 and 7 equal it in every one of the 84 rows (same guard, same second, same peaks), so the 1 h (taper) bar loses nothing the other guards did not already hold. Candidate 3 equals it in all 84 rows; candidate 5 equals it except two welded-relay rows on the slow plant where it ends about 1000 s earlier (it still judges a window the others skip). Guards that end the 1200 C rows with candidate 7: guard 4 drift 42, guard 3 by current 7, guard 7 frozen 12, no end (12 slide 0.3 and 11 slide 1.0) 23; with the new bar at 1200 C all 12 dead-element rows are ended by guard 4; worst true peak 1245 C (setpoint 1200 C), dev's own worst 1245 C. The swing guard at 1 h buys nothing over guard 4, 3 and 7 in these classes at 1200 C; at 910 C its dev bar also never decided a fault row.

### 9.4 Built: candidate 7
Why: it is the only one that is both smooth in the test temperature (no step at 1000 C), has the largest healthy margin at the high end (1.32) while keeping dev's bar up to 1000 C (910 C bytes identical: no outcome and no fault row changed), needs no per-run state (candidate 5 needs 36 B of state and window alignment with the guard), and takes only `t_test_c` and `rl_h`. Fail closed: a test temperature that is not a number, or at most 1000 C, gives dev's 2 h. Code: `az_rl_swing_bar()` in `autotune_engine_allzones_relay.c`, constants `AZ_RL_SWING_TAPER_LO_C` / `_HI_C` in `autotune_engine_internal.h`. Tests (test_autotune_engine_prestart.c): the bar table (900, 1000, 1050, 1100, 1300 C, NaN, -50 C, plus infinity), 1220 C with a 5 C swing not ended and the run still running, 1220 C with a 0.6 C swing ended, 910 C with the 5 C swing ended as before. Negative tests with `tools/negtest.ps1` (5 of 5 CAUGHT): taper removed, taper to zero, NaN not failing closed, taper starting at 900 C, no taper (1 h above 1000 C).

### 9.5 Residual: drifting stalled reading
The reviewer built a fault the grid does not have. The zone reading stops following the zone and drifts down with 0.3 C noise. Guard 7 (frozen) does not fire because the reading is not bit-exact. Guard 4 (drift) does not fire because the reading stays within 25 C. Plant nominal x1, stock Top, stated 1200 C. Raw data: `docs/sim/data/athigh/atswing_review_q2.txt` and `atswing_review_b.txt` (the reviewer's instrumented copy of the tree was scratch and is not kept).

| case | old bar (2 h = 8.74) | new bar (1 h = 4.37) | swing check off |
|---|---|---|---|
| no drift, injected at 900 s | ended 1800 s, swing 0.30 | ended 1800 s | not ended, result accepted |
| 0.25 C/min, at 900 s | ended 1800 s, swing 3.96 | ended 1800 s | not run |
| 0.4 C/min, at 900 s | ended 1800 s, swing 6.19 | not ended: DONE 2069 s; peaks 1212/1214/1214 | same as new |
| 0.4 C/min, at 300 s | ended 900 s; peaks 1206/1210/1211 | not ended: DONE 2229 s; peaks 1211/1213/1221 | same as new |
| 0.5 C/min, at 900 s | ended 1800 s, swing 7.68 | not ended: DONE 1999 s | not run |
| 0.6 C/min, at 900 s | not ended | not ended | not run |
| middle zone, 0.4 C/min, nominal Top 1.0, stated 1220 C | false trip at 900 s, before the fault | not ended: DONE 2719 s; peaks 1238/1242/1246 (26 C over setpoint) | same as new |

Above 1100 C the new bar no longer ends a stalled zone whose reading drifts about 0.27 to 0.56 C/min. The old bar ended it one window after the stall. A missed stall is accepted with no blocking flag (flags 0x4010C). It stores gains about 18 % high (Kp 0.0208/0.0209/0.0242 against 0.0177/0.0177/0.0205 healthy), and the faulted zone's dead time reads 124 s instead of 18 s. Over-temperature is up to +10 C over the old bar in these rows (26 C over setpoint in the worst row). A flat noisy stuck reading is still ended at the same second as before.

The old bar is not kept. It falsely ends healthy runs at 1220 C and above (19 of 108 main-grid rows). The coordinator accepts the gap as a documented residual. A check that the zone reading reverses direction after each relay flip would close it. That is the follow-up (ROADMAP ATSWING-REV). Two small notes: with rl_h at its 0.1 C floor the bar above 1100 C is 0.1 C (was 0.2 C), and the single-zone relay path in `autotune_engine.c` still uses 2 x h (unchanged).

### 9.6 What is not done
Not bench-verified; the real kiln's rl_h and first-window swing are unknown (the real kiln is about 3x slower than these sims). 1000 C is the thin edge (margin 1.11 at the dev bar on one slow row). The other defects of section 7 (climb detector lowering the test silently, the 16 h limit, the 1290 C overshoot) are unchanged. The rows above are the main grid only: the real-rate and fine grids were not rerun.

## 10. atpage (2026-12-23): start check and page text (defects 2, 6, 8 and the announcement half of 3)
Changed (host-tested; target build and stack figures in the commit report):
- Defect 2: a STATED test temperature above (lowest tuned max_temp_c - 20 C) is refused at the start: "Test temperature 1290 C is too close to the kiln maximum 1300 C (zone 2). The highest allowed is 1280 C." (user's unit; exactly max - 20 C is accepted; the blank default is never refused; the refusal above the maximum is unchanged and is checked first). Constant `AUTOTUNE_AZ_T_TEST_KILN_MARGIN_C` in `autotune_engine_internal.h`, with a 0.06 C tolerance (the page sends 0.1 C steps: rounding adds at most 0.05 C; 0.01 C for float). Both refusals (above the maximum, and within the margin) use one message and name the highest allowed value, floored to a whole degree in the user's unit so the number shown typed back is accepted and one more degree is refused (checked for every whole-degree C and F maximum from 900 to 1400 C, both units).
- Defect 6: the status document (every scope, so the idle page has it) carries `t_test_default_c` (the value a blank field uses, from `autotune_az_default_t_test_c`, not a second copy of the rule) and `t_test_max_c` (the highest stated value); the form shows "Blank = 910 C on this kiln. Highest allowed: 1280 C." in the selected unit.
- Defect 3 (announcement only): the status carries `t_test_stated_c` (stated or default used, set when the start is accepted) and `t_test_defaulted` (boolean: the stated value was the default, a blank field; not persisted) beside `t_test_c` (where the test was taken, or for a reach stop where the run stopped). The page, whenever stated and reached differ by more than 5 C, chooses the sentence by cause (flags in the status `az_flag_names`): `reach_stop`, or a finished run without `dwell_done`: "You asked for X. The run stopped at Y before a test was taken." (no test was taken; t_test_c is only the stop temperature); `dwell_done` + `t_test_budget`: "You asked for X. The kiln climbed too slowly to reach it in the time allowed, so the test was taken at Y."; `dwell_done` + `hr_fired`: "You asked for X. A zone stopped climbing before the kiln reached it, so the test was taken at Y."; a blank field (`t_test_defaulted`): "The default test temperature X was used." in place of "You asked for X". Nothing is said for a run still before its dwell, or a dwell with neither flag. The accept rule is untouched: `hr_fired` is not in `AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS` (a detector-lowered result is still accepted, class L), `t_test_budget` is (still blocked); a host test pins both. Whether a detector-lowered result should be blocked is still the owner decision of defect 3.
- Defect 8 (and an end-reason gap): the stale "85 %" comment in `autotune_engine.h` now states max(0.70 x max, min(0.85 x max, 800 C)). A checkpoint stop now says why when the status carries it (run estimate over 16 h: `cp_estimate`; no heater headroom: `cp_headroom`); an aborted run with no reason and no flag says the board gave none. Every other blocking flag already had its own sentence; the status carries nothing more usable (an abort reason string is shown as is). A result restored from flash has no stated value (the persisted layout is unchanged), so no sentence is shown for it.
Still open from this study (other packages): defects 1 (relay swing bar), 3 (quality and the blocking decision), 4 (start estimate blind to the plant), 5, 7.
