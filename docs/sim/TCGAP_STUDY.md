# TCGAP (built 2026-12-27, section 5): what a momentary thermocouple dropout does to a firing (host simulation, 2026-12-27)

Host simulation only (`sim_realexec`: the real profile executor, guards, ride-through and `tc_reading_hold.c`, one tick per simulated second; no kiln, board or device was touched). Base: origin/dev `b155c9cc5`. Every number is a sim measurement. The remedies exist only as scratch patch text (`data/tcgap/tcgap_proto.patch.txt`, switch `TG_MODE`, default 0 = today); no shipped source changed (the patch was reverted with `git apply -R`). Data, runners, tables: `docs/sim/data/tcgap/`.

## Answer

A dropout of 30 s or more on a zone puts that zone into ride-through, and when it comes back the executor re-seeds the zone's PID at the duty it was copying from its neighbour (`ridethru_recovery_tick`, `seed_bumpless_with_ff`) while the zone's commanded setpoint is momentarily raised by the lead back-off that released during the gap; the integral is thrown away (ownerkiln3 mid zone: 151 k to -27 k), the zone then runs at duty 0.44 instead of 0.63 for hours, and a kiln at its power limit cannot make that up, so everything sags (-7 to -10 C in 25 minutes) until guard 1 / guard 4 or the finish-short verdict ends the firing. The smallest remedy is rule B: on return from a gap of at most 600 s keep the zone's PID state as it was when the gap began (only re-base the derivative), which restores the exact no-dropout result on ownerkiln3 cone 6 for 30, 60, 120 and 300 s (18.04 h, cones -0.26 / +0.18 / -0.84, the same as without a dropout), leaves every healthy row and every gap of 900 s or longer bit-identical to today, and with a one-zone hold (rule F) and a flapping-latch relief (rule G) turns 22 of 22 faults on a one-zone kiln with an independent safety thermocouple and 15 of 20 flicker faults into finished firings. Recommendation: build rule B plus the one-zone hold F now (small); do not build G as measured (it over-fires six flicker rows by +0.36 to +0.52 cone); the sag of a power-limited bottom or top zone at the plan knee on ownerkiln3 (5 of 12 rows) and the INTEGRAL pause row are not closed by it.

## 1. Mechanism (question 1)

Row: ownerkiln3, cone 6, mid zone (the safety-board zone) loses its thermocouple at true 1100 C (the slow 60 C/h tail, kiln at its power limit: bottom and top at duty 1.00, mid at 0.63, mid back-off -15.7 C). Trace: `data/tcgap/trace/trace_today_{5,30,60,120}.txt` (per minute from 5 min before to 30 min after the end of the gap, every zone), `tg_trace.py`.

Timeline of a 60 s gap, seconds from the loss (`tcdrop` constants from `docs/sim/TC_DROP_STUDY.md`):

| s | what happens |
|---|---|
| 0 to 15 | the reading is held (`tc_reading_hold.c`, 15 s); the PID runs on the held value; nothing visible. A 5 s gap ends here: 0 of 31 rows change (trace 5 s identical to the no-dropout run). |
| 16 to 18 | the reading is invalid, guard 6 counts 3 ticks, `ridethru_try_enter`. The mid PID is frozen (integral 151 k, PID duty 0.634 kept in `pid_duty`). The zone's duty becomes bottom/top duty x ratio: 1.00 x clamp 0.50 = 0.50 (the zone needs 0.63; the clamp `RT_RATIO_MIN` and a neighbour that is saturated at 1.00 give a copy that is meaningless near the power limit). The three-zone coupled model changes membership: the neighbours' integrals are re-seeded (bottom 0 to -61 k; harmless while they sit at 1.00). The mid zone leaves the lead back-off candidates, so its back-off releases at 3 C/min (-15.7 to -11.4 C) and its commanded setpoint climbs 1098.5 to 1103.4 C. |
| 60 | the reading returns. The 30 s recovery debounce (`RT_RECOVER_DEBOUNCE_S`) starts; the zone keeps copying (0.50). |
| 90 | `ridethru_recovery_tick`: `seed_bumpless_with_ff(z, zi, rt_last_duty = 0.50)` with the commanded setpoint still at 1103.4 C, i.e. 4.4 C above the reading, so the seed makes duty = ff + P(+4.4 C) + I equal 0.50 by pushing the integral to -27 k; the guard windows are reset (`thermal_guard_reset`). |
| 91 | the back-off snaps back to -16 C (it only releases slowly, it engages at once): the commanded setpoint falls to 1098.6, the P term disappears, duty falls to 0.438 and stays at 0.43 to 0.45. The integral takes hours to rebuild (Ki is small). |

| min from the loss | run | mid zone: rt / duty / integral (k) / back-off C / commanded setpoint C / true C | bottom: duty / true C | top: duty / true C |
|---|---|---|---|---|
| -1 | no dropout | 0 / 0.629 / 151 / -15.7 / 1098.4 / 1099.2 | 1.000 / 1096.3 | 1.000 / 1090.3 |
| -1 | 60 s open | 0 / 0.629 / 151 / -15.7 / 1098.4 / 1099.2 | 1.000 / 1096.3 | 1.000 / 1090.3 |
| +0 | no dropout | 0 / 0.645 / 151 / -15.7 / 1098.7 / 1099.3 | 1.000 / 1096.5 | 1.000 / 1090.5 |
| +0 | 60 s open | 1 / 0.500 / 151 / -13.4 / 1101.0 / 1099.3 | 1.000 / 1096.5 | 1.000 / 1090.5 |
| +1 | no dropout | 0 / 0.624 / 151 / -15.8 / 1098.7 / 1099.7 | 1.000 / 1096.7 | 1.000 / 1090.7 |
| +1 | 60 s open | 0 / 0.438 / -27 / -16.0 / 1098.6 / 1098.9 | 1.000 / 1096.5 | 1.000 / 1090.6 |
| +2 | no dropout | 0 / 0.623 / 150 / -15.9 / 1098.9 / 1099.8 | 1.000 / 1096.9 | 1.000 / 1090.9 |
| +2 | 60 s open | 0 / 0.435 / -27 / -16.1 / 1098.6 / 1098.5 | 1.000 / 1096.6 | 1.000 / 1090.6 |
| +5 | no dropout | 0 / 0.635 / 150 / -15.7 / 1099.7 / 1100.3 | 1.000 / 1097.4 | 1.000 / 1091.4 |
| +5 | 60 s open | 0 / 0.445 / -27 / -16.4 / 1098.8 / 1097.4 | 1.000 / 1096.4 | 1.000 / 1090.4 |
| +10 | no dropout | 0 / 0.629 / 150 / -15.9 / 1100.5 / 1101.2 | 1.000 / 1098.3 | 1.000 / 1092.3 |
| +10 | 60 s open | 0 / 0.433 / -27 / -17.3 / 1098.1 / 1096.1 | 1.000 / 1095.7 | 1.000 / 1089.8 |
| +20 | no dropout | 0 / 0.622 / 149 / -16.5 / 1101.8 / 1102.9 | 1.000 / 1100.0 | 1.000 / 1093.9 |
| +20 | 60 s open | 0 / 0.432 / -26 / -19.2 / 1096.2 / 1094.2 | 1.000 / 1094.0 | 1.000 / 1088.2 |
| +30 | no dropout | 0 / 0.627 / 148 / -16.5 / 1103.5 / 1104.5 | 1.000 / 1101.6 | 1.000 / 1095.5 |
| +30 | 60 s open | 0 / 0.437 / -24 / -20.4 / 1095.0 / 1092.8 | 1.000 / 1092.6 | 1.000 / 1086.9 |
Left column "no dropout" is the same firing without the gap (identical to the minute until the gap). The mid zone is 0.19 duty (30 percent of its heat) short from minute 1 on; bottom and top are at 1.00 and cannot cover it, the kiln falls 5 to 8 C below the undisturbed run in 30 minutes (true bottom/mid/top at +30: 1092.6 / 1092.8 / 1086.9 against 1101.6 / 1104.5 / 1095.5), the lead back-off reference follows the falling reading (LEADBACK) and the firing ends finished short at 9.99 h with -6.5 cones (guard 4 or 1 deadline; the margin is about 0.2 C/min, so every C lost is 5 minutes).

Dependence on the gap length (same row): 30 s: integral +4 k, duty 0.47; 60 s: -27 k, 0.44; 120 s: -51 k, 0.41; the longer the gap, the more the back-off has released at the return, the larger the P term the seed absorbs. 5 s: nothing happens (held). Which step does it: the re-seed at the return, not the gap. Prototype decomposition (`rows/decomp.txt`, same row, one prototype at a time):

| prototype | 30 s | 60 s | 120 s | 300 s |
|---|---|---|---|---|
| today | 10.174 h -6.35/-6.16/-6.78 short | 9.993 h -6.54/-6.33/-6.97 short | 9.907 h -6.64/-6.43/-7.07 short | 9.841 h -6.72/-6.50/-7.15 short |
| A hold own duty (300 s) | 18.430 h -0.26/+0.18/-0.85 | 18.433 h -0.26/+0.18/-0.85 | 18.554 h -0.26/+0.18/-0.85 | 9.861 h -6.66/-6.44/-7.09 short |
| B keep PID state | 18.047 h -0.26/+0.18/-0.84 | 18.045 h -0.26/+0.18/-0.84 | 18.038 h -0.26/+0.18/-0.84 | 18.044 h -0.26/+0.18/-0.84 |
| D freeze back-off | 10.520 h -6.04/-5.86/-6.47 short | 10.237 h -6.29/-6.10/-6.72 short | 10.374 h -6.16/-5.98/-6.60 short | 10.406 h -6.14/-5.96/-6.57 short |
| A+D | 18.430 h -0.26/+0.18/-0.85 | 18.433 h -0.26/+0.18/-0.85 | 18.428 h -0.26/+0.18/-0.85 | 10.311 h -6.16/-5.97/-6.59 short |
| E keep guard windows | 10.174 h -6.35/-6.16/-6.78 short | 9.993 h -6.54/-6.33/-6.97 short | 9.907 h -6.64/-6.43/-7.07 short | 9.841 h -6.72/-6.50/-7.15 short |
| B+E | 18.047 h -0.26/+0.18/-0.84 | 18.045 h -0.26/+0.18/-0.84 | 18.038 h -0.26/+0.18/-0.84 | 18.044 h -0.26/+0.18/-0.84 |
| A+B | 18.056 h -0.26/+0.18/-0.84 | 18.055 h -0.26/+0.18/-0.84 | 18.055 h -0.26/+0.18/-0.84 | 18.058 h -0.26/+0.18/-0.84 |
What each tells: B (do not re-seed, keep the frozen PID state, re-base only the derivative) restores the no-dropout firing for every length up to its 600 s limit (300 s measured); A (hold the zone's own last PID duty for 300 s instead of copying the neighbour) also works up to its limit but still re-seeds, so it fails at 300 s (the hold is used up) and is not smaller; D (freeze the back-off) and E (keep the guard windows) alone do nothing. Not responsible: the 15 s hold, the filters (none in this path), feed-forward (the ff only enters the seed), the ramp lock (a ride-through zone leaves it, the other zones are not delayed), windows restarting (E does nothing). Duty copied from a neighbour at lower duty matters (0.50 against 0.63) but only through the seed; the bumpy return is the seed; "lead back-off engaging on the held value" is the back-off snapping back one tick after the seed.

Power-limited zones (bottom or top at duty 1.00) behave differently: they have no integral to lose (anti-windup keeps it near 0), they lose heat during the copy (mid duty x clamp 1.5 = 0.83 to 0.85 for 90 s, about 15 s of full power = 54 kJ = 2.5 C of the zone, and at 0.2 C/min margin that is 12 to 15 minutes). On ownerkiln3 cone 6 at the knee of the plan (1112.8 C) that already flips the firing to finished short in 5 of 12 rows, and the trace shows zone 0's finish-short flag going 1 to 0 at the gap (`fs 111` to `011`); neither B nor A (own duty 1.00 held) cures those rows (open item, ROADMAP row TCGAP).

## 2. How common (question 2)

Grid (`tg_run.py --set grid`): 385 firings per variant (372 with a dropout, 13 baselines).
- Plants (the preset name of the task: `large` = `size_6h_3z`, `small` = `size_90min_3z`): ownerkiln2 (cones 04, 6, 10), ownerkiln3 (cones 04, 6; cone 10 finishes 8 cones short without any dropout and was left out), large (04, 6, 10), small (04 only: cones 6 and 10 do not finish), and a large one-zone plant (`size_6h_3z` with `RX_ONEZONE`, `RX_PWR_X=2`; with one third of the power the one-zone preset does not heat; cones 04 and 6) with the safety thermocouple independent (`sep`) and following the zone (`same`).
- Gains: set L (CT-on model) for the owner plants, the preset files (the plant's own gains) for large and small; the two were not crossed.
- Phases: ramp (zone at 700 C), last 100 C (plan peak minus 100 C, the 60 C/h tail), peak hold (600 s into the dwell; ownerkiln2 and 3 never start a dwell, their "hold" rows inject 30 minutes before the end of the no-dropout run). Cool-down: not run (the harness ends the firing at the end of the hold and there is no heat to lose).
- Gaps: once, 5 s (last 100 C only), 30, 60, 120 s (ramp and hold: 30 and 120 s); repeated: 30 and 60 s every 600 s from the injection to the end (a flickering contact; last 100 C and hold); every zone (three on three-zone plants, one on the one-zone plant).
- Per row: end reason, change of the true cone error per zone and of the firing time against the same firing without a dropout, any trip: `rows/grid_today.csv` (columns `cones`, `end_h`, `state`, `detail`, `fend_guard`, `peak`; baselines are the `none` rows). Verdict used below: ok = finished, every zone within 0.35 cone and time within 0.5 h of the no-dropout run; slow = finished, +0.5 h or more; worse = a zone moved by more than 0.35 cone; short = finished short; fault = guard trip (or unfinished at the cap).
- Noise band (`tg_seeds.py`, 5 sensor-noise seeds, no dropout): ownerkiln2/3, small and the one-zone plants vary by 0.0 to 0.1 h and 0.07 cone; the large plant varies by up to 0.5 cone and 9 h (cone 6: 15.6 to 24.6 h; cone 04: 13.6 to 15.4 h; cone 10: 19.2 to 21.6 h). Every "slow" and "worse" count on the large plant is inside its own noise (the 5 s rows on large cone 6, +0.84 cone with a 5 s gap, are the same coin flip) and carries no information.

Today (ok / slow+worse / short / fault), by cell group (`rows/tables_today_vs_BG.md`, left of each pair; the right pair is rule set B+F+G, section 3):

| plant | rows | today ok/slow+worse/short/fault | variant |
|---|---|---|---|
| large | 108 | 74/28/0/6 | 78/30/0/0 |
| large_1z_same | 24 | 2/0/0/22 | 9/0/0/15 |
| large_1z_sep | 24 | 2/0/0/22 | 9/0/0/15 |
| ok2 | 108 | 78/22/1/7 | 84/18/1/5 |
| ok3 | 72 | 49/5/12/6 | 55/7/9/1 |
| small | 36 | 15/18/0/3 | 21/15/0/0 |

| cone | rows | today ok/slow+worse/short/fault | variant |
|---|---|---|---|
| 04 | 168 | 114/29/0/25 | 125/29/0/14 |
| 10 | 72 | 39/27/0/6 | 46/20/1/5 |
| 6 | 132 | 67/17/13/35 | 85/21/9/17 |

| phase | rows | today ok/slow+worse/short/fault | variant |
|---|---|---|---|
| hold | 124 | 99/1/1/23 | 110/3/0/11 |
| last100 | 186 | 83/60/8/35 | 102/57/6/21 |
| ramp | 62 | 38/12/4/8 | 44/10/4/4 |

| dur | rows | today ok/slow+worse/short/fault | variant |
|---|---|---|---|
| 120 | 93 | 59/17/4/13 | 61/16/3/13 |
| 30 | 155 | 88/31/5/31 | 117/25/5/8 |
| 5 | 31 | 30/1/0/0 | 30/1/0/0 |
| 60 | 93 | 43/24/4/22 | 48/28/2/15 |

| zone | rows | today ok/slow+worse/short/fault | variant |
|---|---|---|---|
| 0 | 156 | 77/28/5/46 | 92/25/7/32 |
| 1 | 108 | 62/23/6/17 | 84/21/1/2 |
| 2 | 108 | 81/22/2/3 | 80/24/2/2 |

| rep | rows | today ok/slow+worse/short/fault | variant |
|---|---|---|---|
| 0 | 248 | 164/44/10/30 | 191/33/7/17 |
| 600 | 124 | 56/29/3/36 | 65/37/3/19 |
Reading today's columns: the damage is concentrated where the kiln is at its power limit and the dropout is on the middle zone in the last 100 C: ownerkiln3 cone 6 (all 36 mid-zone dropout rows of 30 s and longer end finished short or fault), ownerkiln2 cone 6 and 10 (flicker rows: guard 4), large and small (flicker rows). A single gap in a ramp is almost harmless except on ownerkiln3 cone 6 (8 of 12 ramp rows short, bottom and top zone) and the large plant (noise). One-zone kilns: every gap of 30 s or longer faults at guard 7 (17 s after the loss; 44 of 48 rows) on both safety-thermocouple variants, which breaks the owner rule; 5 s gaps are fine. Repeated gaps: 36 of 124 flicker rows fault (guard 4 or 1) or end short, because after the third entry the zone stays in ride-through for the rest of the firing (`RT_MAX_FAULTS`, owner 2026-12-22) and copies a neighbour. Counts for the task's two plants: 23 of 27 (finished short) and 3 (fault) of the original finding correspond here to ownerkiln3 cone 6 and ownerkiln2 cone 6 / 10, last 100 C, mid or flicker rows.

Over-fire today: one row (ownerkiln3 cone 04 hold, 120 s, bottom zone, +0.39 cone on one zone). No row over-fires by a gap other than that.

## 3. Remedies (question 3), measured on the same grid

Prototype switch `TG_MODE` bits (patch `tcgap_proto.patch.txt`, only in `profile_executor_ridethru.c` / `_ramp_assist.c` / `_relay_io.c`; the harness additions in `sim_realexec.c` are default off):

| bit | rule | lines |
|---|---|---|
| 2 B | at the return of a ride-through zone whose gap lasted at most `TG_NB` = 600 s: no `seed_bumpless_with_ff`, no `thermal_guard_reset`-free path change; only `pid_sensor_outage = true` (derivative re-based on the first live reading) | 6 |
| 32 G | a ride-through entry does not count towards the three-entry flapping latch | 1 |
| 16 F | a zone with no working neighbour (a one-zone kiln, or the last working zone) does not fault at guard 6/7: it holds its own last PID duty for `TG_NF` s (30 default, 100 for a zone whose thermocouple is not the safety board's), then the guard fault runs as today | 25 |
| 1 A | the ride-through zone holds its own last PID duty for `TG_N` = 300 s instead of copying a neighbour | 4 |
| 4 D / 8 E | freeze the zone's back-off during the gap / keep the guard windows across a short gap | 2 / 1 |

Measured on the grid (385 firings each, the same plants and seeds; three-zone plants only for B and G, the one-zone plants for F):

```
three-zone plants only (ownerkiln2, ownerkiln3, large, small): rows ok/slow+worse/short/fault+unfinished
rep 0 | today: 160/44/10/2 | B (rule 1): 175/33/7/1 | B+G (rules 1+2): 175/33/7/1 | rows 216
rep 600 | today: 56/29/3/20 | B (rule 1): 56/30/0/22 | B+G (rules 1+2): 63/37/3/5 | rows 108
rep all | today: 216/73/13/22 | B (rule 1): 231/63/7/23 | B+G (rules 1+2): 238/70/10/6 | rows 324

without the large plant (its own noise band is 0.5 cone and 9 h): ownerkiln2, ownerkiln3, small
rep 0 | today: 104/28/10/2 | B: 117/19/7/1 | B+G: 117/19/7/1
rep 600 | today: 38/17/3/14 | B: 38/18/0/16 | B+G: 43/21/3/5
rep all | today: 142/45/13/16 | B: 155/37/7/17 | B+G: 160/40/10/6
```
Today versus B alone (three-zone plants; F is inactive there; `rows/grid_BF.csv`), all groups: `rows/tables_today_vs_B.md`. Row-by-row (`tg_cmp.py`): B+F+G vs today: 70 rows better, 287 same, 15 worse (verdict rank; 8 of the 15 are `ok` to `slow` in flicker rows, 6 are the over-fire rows below, 1 is `ok` to `worse` on the large plant's noise).

- Healthy rows (the 13 no-dropout firings): bit-identical to today for B, B+G, B+F+G (state, end time, cones, peaks; also in the long and pause sets).
- Long gaps (`--set long`: 300, 900, 3600 s and permanent, 3 zones, 5 plant/cone pairs, 60 rows): 57 of 60 rows identical to today, bit for bit, including every row of 900 s and longer (ride-through is untouched by B above 600 s); the 3 that differ are the 300 s rows of ownerkiln2/3 cone 6 (all three improve: ownerkiln3 mid 300 s: fault at 11.6 h to finished at 18.05 h). A permanent loss of one zone still ends with -4 to -5 cones on that zone as today (the copy near the power limit, the same clamp; not part of this study).
- Pauses (`--set pause`: gap 30/60 s starting 30 s before a 120 s pause or 20 s into it, 2 zones, 6 plant/cone pairs, 48 rows): 46 same, 2 better (one-zone rows that fault at guard 7 today), 0 worse. A pause alone costs more than a gap: `rows/pauseonly_today.csv`: ownerkiln3 cone 6 pause 60 to 300 s at the last 100 C finishes short (-4.1 to -4.7 cones), ownerkiln2 cone 6 and small cone 04 lose 2 to 6 h. The gap rules do not touch the resume.
- Real faults that begin as a gap (`--set faults`, 144 rows per variant: pulled, detached, permanent open, 20 s or 60 s open plus a dead element on the same zone, 60 s open plus a welded relay on the same zone; zones 0 and 1; last 100 C and hold; ownerkiln2/3 cone 6, large cones 04 and 6, small 04, one-zone large; `rows/faults_table.md`, B+F+G against today): 124 identical to the second (end reason, time after the injection, true peak), 20 differ: 16 of them the one-zone kiln with F (permanent open: detected 17 s after the loss today, 51 s with F 30 s, 121 s with F 100 s; true peak +4 to +5 C at the last 100 C, +0 in the hold; dead element during the gap: guard 7 at 17 s today, guard 1 at 650 to 790 s with F, same true peak; welded relay during the gap on the one-zone plant: guard 7 at 17 s, peak 1069 C today against guard 3 at 271 s, peak 1086 C with F 100 s (+17 C, cone 04 hold; peak at plan 1057)), 2 `small` cone 04 welds during a gap on the bottom and middle zone (G3 at 179 s / 986 C today against 361 s / 1006 C: +20 C, still under the cone 04 plan peak 1057 C, but the weld is found 3 minutes later because the zone returns to its PID instead of the copy), 2 `large` cone 6 dead-element rows (guard 1 at 770 s against 768 s). The same 20 minus the one-zone rows if F is left out: the 3 three-zone rows are the ones to look at in a review.

One-zone kiln (rule F; `rows/grid_BFG*.csv`, `rows/tables_1z_nf100.md`): with F 30 s the one-zone plant with an independent safety thermocouple finishes 9 of 24 (gaps up to 30 s; 60 and 120 s gaps fault at guard 7 about 50 s after the loss), with F 100 s 24 of 24 (gaps of 5 to 120 s all finish, cone +0.0 to +0.1), and the plant whose safety thermocouple follows the zone finishes 12 of 24 with F 100 s (gaps up to 30 s; 60 s and longer: the safety processor's own 60 s blind rule trips S5, which F cannot and must not prevent). So F's limit is a rule of the safety processor, not of the executor.

Flicker rows (repeated gap every 600 s for the whole last 100 C or hold): B alone does not help (the latch after the third entry is the cause: 22 fault/unfinished against 20 today); G (no latch count) turns 15 of the 20 faults into finished firings (3-zone plants: fault+unfinished 20 to 5) but 6 rows over-fire (ownerkiln2 cone 04 flicker bottom and middle zone, ownerkiln3 cone 04 hold top zone: +0.36 to +0.52 cone on every zone, +0.4 to +0.7 h; today they are inside 0.1 cone), and the long flicker rows of ownerkiln2 cone 10 (40+ h of repeated gaps) run into the 60 h cap. G as built is therefore not an acceptable rule; the better question is why the held-open copy over-fires on a cone 04 firing (unmeasured).

## 4. Recommendation (question 4)

Build rule B, and rule F; do not build G; keep A, D, E out.

- Rule B (two sentences): when a ride-through zone returns from a thermocouple gap that lasted at most 600 s (the dropout hold, the debounce and the copy included), it resumes its own PID with the state it had when the gap began, re-basing only the derivative on the first live reading, and does not re-seed the integral at the duty it copied. A gap longer than 600 s re-seeds as today.
- Rule F (two sentences): a zone with no other working thermocouple does not fault at guard 6/7 at once; it holds its own last PID duty for 100 s, or for 30 s when its thermocouple is the safety board's (the safety processor trips S5 after 60 s blind). After that the guard fault runs as today, and a reading that returns inside the hold resumes through the normal recovery.
- Numbers: ownerkiln3 cone 6 mid-zone gaps of 30, 60, 120, 300 s: finished short at 9.8 to 10.2 h (-6.4 cones) becomes 18.04 h and the exact no-dropout cones; three-zone single-gap rows 160/216 ok to 175/216, short 10 to 7, fault 2 to 1 (large's noise included); one-zone kiln with independent safety thermocouple: 22 of 24 faulting rows to 0 of 24 (F 100 s); healthy rows and gaps of 900 s or more bit-identical; permanent-loss detection on a one-zone kiln 17 s to 51 s (F 30) or 121 s (F 100), true peak +4 to +5 C; weld during a gap: later detection in 4 of 144 rows, worst +20 C.
- Risks: (1) F runs a heater for up to 100 s with no reading of its zone (a one-zone kiln with an independent safety thermocouple only; the Pico keeps watching the safety thermocouple); a welded relay during the gap is found minutes later (above); this is the owner's "momentary drop must never fault" against "no heat unobserved", and 30 s for the safety zone is the conservative end. (2) B keeps a PID state up to 600 s old: measured to 300 s on ownerkiln3 (no over-fire, worst finished-row deviation +0.26 cone, ownerkiln2 cone 04 hold 120 s) and not on a ramp with a large setpoint move during the gap (the ramp rows of 30 and 120 s are all within 0.3 cone). (3) The lead back-off snap (-11 to -16 C in one tick at the return) remains; B makes it harmless for the integral, not for the mid zone's reading for one tick. (4) Not cured: the bottom/top zone at the ownerkiln3 knee (5 of 12 rows, power limit, `finish_short` flag cleared at the gap), the flicker latch (G), a permanently lost zone near the power limit (-4 to -5 cones: the copy clamp, same as today).
- Size: B about 10 lines in `ridethru_recovery_tick` plus one 4-byte gap-age field per zone (`zone_runtime_t` is PSRAM; `profile_exec_status_t` stays 1808 B); F about 40 lines (a solo state in `escalate_guard_trip` and `ridethru_pass1`, two flags per zone, one event line); tests: the host test for ride-through return (`test_profile_executor_ridethru*`) and a new row per rule; no wire change.
- INTEGRAL (resume after a pause): not closed. The cause class is the same (a reseed or zeroed integral after a stop), the code is not (`exec_resume` zeroes the integral). `RX_KEEP_I=1` (keep the integral over a pause) on 15 pause-only rows (ownerkiln2, ownerkiln3, large cones 04 and 6, small; pause 60, 120, 300 s at the last 100 C; `rows/pauseonly_keepI.csv`): ownerkiln2 cone 6: +2.4 to +2.5 h becomes +0.1 to +0.6 h, small cone 04: +2.0 / +5.7 / +6.4 h becomes -0.03 / +5.9 / +0.5 h, large cone 6 mixed (+0.2 to +0.4 cone on one zone at 60 and 120 s), ownerkiln3 cone 6 stays 4.5 cones short or faults. That matches PAUSEG4 round 2; a bounded keep (pauses up to 300 s) is the candidate and needs its own row.
- Also relevant for the LEADBACK work in `C:/wt/leadb3_pa9mco` (read, not run): its deferral of the end verdict would let a sagged kiln finish later instead of short, but the sag itself (integral loss at the return) is upstream of it; both are needed on a power-limited kiln, and B is independent of that design (it does not touch the back-off).

## 5. Built (2026-12-27, host simulation, not kiln-verified)

Rules B and F are in the executor, with two extensions (a neighbour shield and a larger rule B limit) and a change to the PID seed. Files: `profile_executor_ridethru.c` (rule B keep path, rule F hold, the shield), `profile_executor_relay_io.c` (guard 6/7 escalation tries the hold after ride-through entry fails), `profile_executor_pid_tick.c` (the shield), `profile_executor_status.c` and `profile_executor_config_reload.c` and `profile_executor_feedforward.c` (a pause, gain change or reseed during a gap forgets the frozen state), `pid.c`. Status field `ridethru` is 3 while a zone holds its own duty; the dashboard text for 3 reads "thermocouple failed; no other thermocouple works, holding its own heat for a short time". `profile_exec_status_t` stays 1808 B.

Rules as built:
- Rule B: a zone returning from a gap whose age is at most 3600 s (repeated gaps add up; 1 s of normal running repays 1 s) resumes with the PID state it had when the gap began; only the derivative is re-based. It is not kept when the reading returns more than the 75 C recovery band from the working neighbours (median), when a pause, a gain, model or mode change or a reseed happened during the gap (all call `ridethru_gap_forget`), or in PID mode other than the normal PID. A setpoint move, a segment change or a plan edit during the gap does not drop it: the PID resumes against the real error of the live reading (section 6.5).
- Neighbour shield (knee cause): while a zone's reading is invalid before entry, while it is in a gap rule B covers, and for 3 ticks after the return, the neighbours are not re-seeded by `ff_membership_changed`. Without it the working mid zone's integral fell 134,401 to 99,505 at the start of the gap (a bumpless re-seed when the dropped zone left the coupled solve), the back-off then drifted -18 to -21 C, and the bottom or top zone at the plan knee sagged. A longer gap, a forget or a latched zone re-seeds as before.
- Rule F: a zone with no other working thermocouple holds the mean of its own PID duty (time constant 180 s, never above what it used) for 100 s (30 s when its thermocouple is the safety board's), zero when the setpoint falls or the zone was above the setpoint; then guard 6/7 runs as before. Pico guards are unchanged.
- Limit sweep (96 rows each, last 100 C, gaps 300 to 5400 s, single zones, ownerkiln3, ownerkiln2, large, small; against today's re-seed): limit 600 s: 3 better, 91 same, 2 worse (ownerkiln3 cone 6 zone 0, 900 and 1200 s: finished short became a fault); 1800 s, 3600 s and no limit: 7 better, 89 same, 0 worse. 3600 s is built, the smallest limit that is as good as no limit. No gradual change past it was needed. 

Gate against origin/dev (0d1f33e8b), final build:

| Check | Result |
|---|---|
| healthy rows (13) | bit-identical |
| grid, 385 rows | better 63, same 303, worse 6 (see below) |
| rows newly over +0.35 cone | 4: ok3_6_hold_30_600_1 (a fault in both, repeated gaps), large_6_last100_120_0_0 and _2 (large plant noise band), large_1z_sep_6_last100_60_600_0 (a repeated gap that today faults) |
| long set (75 rows) | 28 differ, none worse (ok3_6 zone 0 300 and 900 s: fault to finished) |
| pause set (55 rows) | 14 differ, none worse (large one-zone: fault to finished) |
| fault set (144 real-fault rows) | 2 ended firings lost (ok3_6_last100_open60_weld, zones 0 and 1: today a guard 1 / finish-short end caused by the sag, new: finished at the plan cones with the stuck element); 21 later, 14 by more than 120 s |
| the worse rows | small_04_last100_60_600_0 (finished 4.6 cones short today, guard 4 drift fault now; zones 1 and 2 swap the other way), the other small and large_1z repeated rows are the same pairs |

Known costs (accepted by the owner's rulings): rule F finds a real fault later on a one-zone kiln: dead element 633 to 790 s, weld in a gap 166 to 376 s later at +14 to +19 C (small_04 +20 C), a permanent open about 100 s later; the two ownerkiln2 rows (+0.36 and +0.44 cone: an end rule flips, the PID is right); large-plant rows inside its noise band; the two flicker rows. ownerkiln2 three-zone dead-element rows are also later (ok2_6_last100_open60_dead and open20_dead, +159 and +199 s, +0 C, guard 4 instead of guard 1).

PID seed clip (`pid.c`, the back-off review): `pid_seed_bumpless` and `pid_rescale_integral_for_new_ki` limited the raw integral to 1e5; with ki 1.07e-6 the I term could be at most 0.107 where 0.354 was needed. They now limit ki x integral to the output range (|ki x integral| <= 1; rescaling keeps ki x integral; ki = 0 leaves the integral 0 and rescale untouched; a float-range backstop 1e12 for a practically zero ki). Rows (ownerkiln2 cone 10, last 100 C, 60 s drop of zone 0): today 33.695 h, clip alone 32.976 h, rule B and shield alone 32.972 h, both 32.972 h (no dropout 32.972 h). ownerkiln3 cone 10 at 100 percent ends short at -7.9 cones in this harness without any dropout and with every variant (identical rows), so the back-off review's rows could not be reproduced here. Healthy rows: bit-identical with the clip (13 of 13); with a drop, 16 grid rows move against rule B alone, all repeated-gap rows of ownerkiln2 and ownerkiln3 (two ownerkiln2 cone 10 faults become finished firings, the rest finish 1 to 2 h earlier or equal), none over +0.35 cone.

Open measurements: cool-down dropouts (an invented 100 C/h cool to 700 C on ownerkiln2 and ownerkiln3 is identical to today for single-zone gaps; all-zone gaps of 30 to 300 s fault today and finish now), two zones and all zones (all zones: 30 s finishes, 60 s and longer fault at guard 7), ownerkiln3 as a one-zone kiln (finishes up to 90 s), a large one-zone plant at cone 10 (finishes to 90 s with an independent safety thermocouple, 30 s when the safety thermocouple is the zone's). The small-plant row that ended in Pico S2 (guard 102) came with a hold that ended 0.15 h earlier than today; it follows the shifted hold end of an invented cooling profile, not the dropout rules directly (not conclusively traced).

## 6. Review fixes (TCGAP-BF, 2026-12-27, host simulation, not kiln-verified)

Review of the built rules (`tcgap_review.md`, two HIGH findings) and the rulings on it. Rows are `sim_realexec` runs; a dev row needs this branch's `sim_realexec.c` (it carries the switches `RX_OPEN_PERIOD_S`, `RX_ALSO`, `RX_OPEN_ZONES`), so build dev with that one file copied over. Row data: `data/tcgap/rows/review_*.csv` (small CSVs), runners `tg_run.py`, `tg_flick.py`, gate `tg_gate.py`, `tg_cmp.py`.

### 6.1 H1: a flickering contact must not hide a dead element

Cause: every return from a rule F hold reset all guard windows, and rule F may repeat without a limit, so on a one-zone kiln whose contact opens every 600 s or more often guards 1 and 4 never completed (a reviewed row ran 10 h at full heat and "finished" 8.5 cones short). Fix: after a hold (the return, and the used-up hold) `thermal_guard_reset_keep_drift` keeps guard 4's clocks (idle and at-setpoint clocks, the in-band answer, the below-band and fall-tail trackers) and clears everything else.

Test grid (`tg_flick.py`): one-zone kilns `large_1z_sep` (own safety thermocouple), `large_1z_same` (the zone reads the safety board's), `ok3_1z_sep` (ownerkiln3 as one zone), cone 6 and for two of them cone 04; contact open 15, 60 and 95 s, every 200, 600 and 900 s; no dead element, and a dead element from the start, at 300 C, at 700 C (ramp) and at the plan peak minus 100 C. 315 rows per tree.

| result | dev | fixed |
|---|---|---|
| dead-element rows (216 over the 6 kiln and cone combinations) that end the firing by a guard | 216 of 216 | 216 of 216 |
| ... by which guard | guard 7 at +17 s (24 of 36 per kiln: any gap of 60 s or more faults at once), else guard 1 / 3 | guard 4 or guard 1 (or Pico S5 for the safety-board zone), guard 3 for a weld |
| longest time to the end | +1075 s (from start, cone 6) to +2711 s | +2135 s (large, cone 6), +2517 s (ok3), +3820 s and +5217 s (cone 04 and ok3, element dead from a cold start, no heat at risk) |
| healthy flicker rows (contact flickers, element fine) that finish | 6 of 18 per kiln (the 15 s rows) | 18 of 18 |
| worst cone of a finished healthy flicker row | 0.06 to 0.24 | 0.20 to 0.71 (large, cone 6: 60 s every 200 s ends -0.71 cone short; dev faults there) |

`large_1z_sep`, cone 6, element dead from the plan peak minus 100 C, time to the guard: 15 s rows guard 1 at +784 to +787 s (any period); 60 s: guard 4 at +1376 (every 200 s), +905 (600), guard 1 +784 (900); 95 s: guard 4 +1535, +933, guard 1 +784. Reviewed rows: 60 s every 600 s, cone 6: guard 4 at +905 s (was "finished" after 37,867 s).

No row of any period stayed undetected, so rule F is not bounded by a count or a total hold time. The rows where the flicker is shorter than the 30 s debounce never entered a hold and are identical to dev.

Other thermocouple faults on the same kilns (`--set single`, 96 rows per tree: detached, frozen, pulled thermocouple and a dead element, injected at the start, 300 C, 700 C and the plan peak minus 100 C): identical to dev in every row (detached guard 4 at +721 s, frozen guard 8 at +601 s, pulled guard 4 at +600 s or guard 1; nothing there enters a hold, the reading stays valid). A detached or frozen thermocouple together with a flicker on the same zone was not run (the harness takes one fault kind per row).

### 6.2 H2: the new seed limit and the negative side

`pid_integral_neg_bound` keeps the old raw limit of 1e5 on the negative side (the -hold floor, a resume seeded at duty 0); the positive side keeps the duty-space bound. Pause-only rows (21 compared, ownerkiln2, ownerkiln3, large, small, 60/120/300 s at the plan peak minus 100 C): identical to dev, 0 differ (the reviewer's 44 of 51 changed). Healthy rows (13): identical. The rows with a pause and a gap (55, 48 compared) change as intended (14 differ, none worse: small_04 pause rows end 0.6 to 2.6 h earlier, ok3 cone 6 pause rows end later but still short: -5.3 to -4.5 cones, large one-zone faults become finished firings).

### 6.3 Gate against dev (same harness, current origin/dev with this branch's `sim_realexec.c`)

| check | result |
|---|---|
| healthy rows (13) | bit-identical |
| grid (385 rows) | better 63, same 303, worse 6 (the same counts as section 5) |
| rows newly over +0.35 cone | the same 4 as section 5 (`ok3_6_hold_30_600_1`, `large_6_last100_120_0_0` and `_2`, `large_1z_sep_6_last100_60_600_0`) |
| the 6 worse rows | `ok2_6_hold_60_600_1` and `ok3_6_last100_30_600_1`, `_60_600_1` (finished short today, guard 4 fault now), `large_6_last100_120_0_0` and `_2` (noise band), `small_04_last100_60_600_0` (the section 5 pair) |
| pause-only (21 compared) | 0 differ |
| pause with gap (48 compared) | 4 better, 44 same, 0 worse |
| long gaps (68) | 8 better, 60 same, 0 worse |
| real faults (144) | 2 ended firings lost (the two `ok3_6_last100_open60_weld` rows of section 5), 23 later (section 5: 21), 16 over the limits (14): the dead element 633 to 774 s later on the one-zone kiln, weld 166 to 376 s later at +14 to +19 C, permanent open about 100 s later |

Re-run after merging origin/dev with LEADBACK (merge tip): the 385-row grid against that dev gives 53 better, 313 same, 6 worse; healthy rows 13, none differ; newly over +0.35 cone: the same 4 rows as above; pause-only 21 rows, none differ. Against the pre-merge result of this branch all 372 compared rows are identical (0 better, 0 worse). The pause-with-gap, long-gap and faults sets and the flicker table were not re-run after the merge.

### 6.4 Replaying the swallowed membership edge: built, measured, left out

The shield swallows the one-tick membership edge when a zone drops out; a gap that later passes 3600 s, latches or is forgotten never re-seeded the neighbours for that start. A replay (remember the edge, re-seed once when the shield ends otherwise, drop it at a kept return) was built and run on 52 long-gap rows (3700, 7200, 100000 s; ownerkiln2, ownerkiln3, large, small): 8 rows differ from no replay, by at most 0.02 cone and 0.06 h, none better in cones. On the repeated 30 and 60 s gaps at cone 04 it cost: `ok3_04_last100_60_600_0` -0.11/+0.12/-0.12 became -0.58/-0.23/-0.32, `ok3_04_last100_30_600_2` third zone -0.34 to -0.48, `ok2_04_last100_*_600` +0.45 h. So the edge is not replayed; the comment in `profile_executor_pid_tick.c` says so and the unit test pins it. The row files of this measurement were in the author's scratch folder, which is gone; the numbers above are as the author recorded them and were not reproduced in the second round (the replay prototype is not in the repository).

### 6.5 Text, tests, what stays open

- A zone in a rule F hold with no other thermocouple shows "No temperature reading. Heat goes on for a short time at its last average and stops if the reading does not come back." on the web page (also when it reads the safety board's thermocouple, which used to show the connector text that says the firing goes on on the other thermocouples). The LCD shows no ride-through text, so nothing changed there.
- `SAFETY_CASE.md` and section 5: a setpoint move, segment change or plan edit during a gap does not drop the kept PID state (the code never did); a pause, gain, model or mode change, a reseed, or a return more than 75 C from the neighbours does.
- Tests added: surviving mutations (the 3-tick shield after the return and its length, the shield before the entry, rule F's 75 C check on both sides), a segment change during a gap, the membership edge inside a gap, the web text, H1 (executor and `thermal_guard_reset_keep_drift`), H2 (`test_pid.c`). The monitor-only exclusion at `ridethru_solo_enter` was a duplicate of `profile_executor_zone_drives_run` and was removed instead of tested.
- Still open (corrected by the second review, `tcgap_review2.md` M2; the first text said 600 s from 1.75 h on and that 60 and 300 s finish, which is true only in part): a gap of the MIDDLE zone after the lead back-off deferral, ownerkiln3, measured on the branch:

| middle zone, hours after deferral | 60 s | 300 s | 600 s | 900 s |
|---|---|---|---|---|
| cone 10: 0.5 / 1 | finish | finish | finish | short -7.2 / -6.8 |
| cone 10: 2 | finish | finish | short -5.8 | guard 1 fault |
| cone 10: 3 | finish | finish | guard 1 fault | guard 1 fault |
| cone 10: 4 | finish | short -4.0 | guard 1 fault | guard 1 fault |
| cone 6 at 92 % power: 0.5 | finish | finish | finish | short -4.6 |
| cone 6: 1 | finish | finish | short -4.6 | short -4.6 |
| cone 6: 2 | finish | short -3.9 | short -3.9 | guard 1 fault |
| cone 6: 3 | finish | short -3.1 | guard 4 fault | guard 4 fault |
| cone 6: 4 | finish | short -2.3 | guard 4 fault | guard 4 fault |

  Zones 0 and 2 finish at cone 10 (40 rows). At cone 6 zone 2 is unchanged (20 rows); zone 0 with 600 and 900 s at 2 h ends 8 h late as finished short, cones within 0.35. Dev is the same or worse in all 14 rows compared (short or faulting already at 60 s), so this is no regression, but a healthy kiln ends in a fault there, and cone 6 has no deferral at full power. Likely cause (not proven): the copied duty is clamped at 0.50 where the zone needs about 0.63; whether another duty for the lost zone cures it was not measured (ROADMAP row TCGAP-OPEN). A relay welded at the end of a firing heats nothing because K4 opens, and nothing tells the user (ROADMAP row WELD-REPORT).

## 7. Second review (TCGAP-BF round 2, 2026-12-27, host simulation, not kiln-verified)

Review `tcgap_review2.md` (two HIGH, four MEDIUM, eight LOW) and the rulings on it. Row data: `rows/review2_*.csv` (runners `tg_cool.py`, `tg_run.py`, `tg_flick.py`; `tg_cmp2.py` and `tg_flick_an.py` summarise). New harness switches in `sim_realexec.c`, all default off: `RX_COUPLING` (a stored coupling, ratio x K_dc), `RX_DROP_AT_INJ` (the periodic drop of `RX_DROP_*` starts with the injected fault; a stuck, pulled or sliding reading behind it stays open while the contact is open).

### 7.1 What changed
- H1 and H2 (prototype as reviewed): `thermal_guard_reset_keep_drift` also keeps the windows that excuse guard 4's clock (heat-off fall, at-rail rise, fall tail, the g4c fields) and the frozen-reading window (guard 7/8). One comment block there lists every kept and cleared field and why, and says the pause package must add its `g4r_*` fields (M4).
- M1: a latched zone with no other thermocouple (`rt_solo`) returns to its own reading after the 30 s debounce instead of holding blind heat for 100 s at every gap after the fourth.
- L7: the neighbour shield swallows only the membership change the gap caused. The solver records which signature bits changed (`ff_membership_diff`); a bit of the gap zone (and the gap zone's own qualification bit) is covered, any other bit (another zone's interlock) re-seeds as always.
- L2/L8 (`pid.c` comment: the negative limit is min(1/ki, 1e5), so for ki above 1e-5 it is 1/ki; owner and preset ki, 1.07e-6 to 5.5e-6, keep 1e5), L3 (web text now true for a zero held duty and for the 30 s return wait), L4 (SAFETY_CASE times and the "never faults" sentence), L5 (GUARD_TEST_MATRIX), M2 (6.5 and ROADMAP). L1: SAFETY_CASE names the exception (a gap that begins during a pause, or less than 18 s before it, and lasts past the resume keeps the pre-pause integral; about 0.03 cone). L6: the replay rows were in the author's scratch folder and could not be recovered (see 6.4).
- Tests: `test_thermal_guard.c` (hold inside the heat-off window: falling zone no trip, rising zone trips; frozen reading behind a flicker still found), `test_profile_executor_prestart.c` (latched solo zone returns after 30 s, latched zone with peers never; per-bit shield: gap zone covered, other zone's bit re-seeds). Negtest, 5 mutations all caught: keep_drift without `cool_active`, without `frozen_elapsed_s`, the latch condition, the shield returning true, the own-qualification bit.

### 7.2 Gate against dev (same harness; dev rows are the stored `review_*_dev.csv`, current dev re-run for the rows named)
| check | result |
|---|---|
| healthy rows (13) | bit-identical |
| grid (385) | better 63, same 303, worse 6: `ok2_6_hold_60_600_1`, `ok3_6_last100_30_600_1`, `_60_600_1` (finished short today, guard 4 fault now), `large_6_last100_120_0_0` and `_2` (noise band), `small_04_last100_60_600_0`; re-run on current dev: same verdicts |
| newly over +0.35 cone | 3 (`ok3_6_hold_30_600_1`, `large_6_last100_120_0_0`, `_2`); the fourth of 6.3 (`large_1z_sep_6_last100_60_600_0`) is gone |
| long gaps (68) | 8 better, 60 same, 0 worse |
| pause with gap (48) | 12 better, 36 same, 0 worse |
| pause only (21) | 3 better (ok3 cone 6, short against the stored dev row; the current dev build finishes those too, so the stored dev rows are older), 18 same, 0 worse |
| real faults (144) | 2 ended firings lost (the two `ok3_6_last100_open60_weld` rows, as in 6.3), 23 later, 16 over the limits (>120 s or >20 C), the same rows as 6.3 |
| one-zone flicker matrix (378 committed rows) | all 216 dead-element rows end by a guard (longest +6017 s: ownerkiln3 cone 04, element dead from a cold start, 60 s every 900 s; before +5217 s; cone 6 rows <= +2517 s); healthy rows with their own safety thermocouple 66 of 66 finish (worst -0.66 cone); healthy rows on a zone that reads the safety board's thermocouple finish for 25 s gaps and fault at +59 s (Pico S5, 60 s blind) for 60 s and longer gaps, as designed (dev faults at +17 s) |

### 7.3 Extra rows (fixed against dev)
- Flicker while cooling, one-zone plants, cone 6 then a 300 C/h cool to 700 C, a 100 C/h cool, and (large plant) a natural cool: dev faults every flicker row at +17 s; fixed finishes all separate-thermocouple rows (21 of 21 are committed in `rows/review2_cool.csv`; the larger run of 45 was not kept; 25 or 60 or 95 s gaps every 200, 600, 900 s), and the same-thermocouple plant finishes the 25 s rows and faults at Pico S5 for 60 s rows. Three zones, programmed 300 C/h cool, flicker on each zone: large plant 6 of 6 finish (dev 6 of 6); ownerkiln3 from mid cool 6 of 6 finish both trees. Started 60 C before the peak on ownerkiln3 the gap lands on the power-limited plateau and both trees fault in guard 4 in most rows (fixed 5 of 6, dev 4 of 6; `ok3_3z_c300_flick_30_200_z2` faults only at an injection of 1150.8 C and finishes at 1150.0 C: a knife edge of the plateau, not of the cool).
- Frozen, detached, pulled reading with flicker (25 s every 200 s, 60 s every 600 s, 80 s every 200 s; start at 700 C and at the plan peak minus 100 C; one-zone plants, cone 6): all 54 rows end by a guard or the Pico within 59 to 1364 s while heating (in a programmed cooling a frozen or stuck reading behind a flicker is found 1188 to 2205 s later than at 041dd57e4, at most 3748 s after the fault, the cones are unchanged at -0.59 and -0.64; the earlier time was the false trip itself), true peak at most 1215 C (dev: guard 7 at +17 s). A sliding reading (0.3 C/min) is found in 10 of 18 rows by S2 at true 1200 to 1283 C and finished in 8 (peaks 1250 to 1362 C); the same rows without the flicker end the same way (1281 C, 1379 C, S2 at 1285 C), so this is the unfound class of a slide, not the flicker.
- Frozen and sliding thermocouple on three zones, cone 04 (ownerkiln2, ownerkiln3, large; zones 0 to 2): 21 of 21 rows identical to dev.

### 7.4 M3 (long gap, one row worse than dev): closed, not this package
Review 3 reproduced it with a coupling that means something. `RX_COUPLING` is now a ratio of the heating zone's K_dc (`RX_COUPLING_ROW=1`: the receiving zone's); the earlier switch took 0.15 as C per unit duty (K_dc is 1112 to 2725 on ownerkiln3), a ratio of about 0.0001, so the run equalled one without coupling and "not reproduced" had no basis. ownerkiln3 cone 10, zone 2 open 5400 s at peak - 100 C (reviewer's table):

| stored coupling | no gap (dev = branch) | gap, dev | gap, branch |
|---|---|---|---|
| row 0.05 | finish 31.29 h | guard 4 fault 22.32 h | finish 31.28 h |
| row 0.15 | finish 32.64 h | guard 4 fault 23.33 h | finish 32.64 h |
| column 0.05 | finish 30.75 h | finished short | finish 30.75 h |
| column 0.10 | finish 30.86 h | finished short | finish 30.94 h |
| 167 C per duty | finish 31.22 h | guard 4 fault 22.10 h | finish 31.22 h |
| column 0.12 / 0.15 | guard 4 fault 17.85 / 17.90 h | same, gap never reached | same |
| 250 C per duty | guard 4 fault 18.22 h | same | same |
| row 0.25 | guard 4, finished short | same | same |

Where the gap really happens the branch finishes at the cones of the run without a gap and dev faults or ends short. With a stored coupling of about 0.12 or more the kiln faults in guard 4 near 17.9 h without any gap, on dev too: that is COUPLING-G4 (ROADMAP), not this package. Limit: the reviewer's exact earlier switch is unknown, and its dev result (finished short at 27.94 h) came up in no setting.


### 7.5 Two of three thermocouples open (review 3, same on dev)
ownerkiln3 cone 6, zones 1 and 2 open together at peak - 100 C: 30 s finishes on the branch (dev: guard 4 fault); 60 s and 120 s end in a guard 1 fault at 11.246 h on both trees (87 s after the drop, cones -4.97/-4.76/-5.43). Closed for gaps up to the bound by section 8 (TCGAP-TWO); longer gaps fault as before.
### 7.5 Build and tests
`build_host_tests.ps1 -Tier quick`: 131 of 131 executables pass (profile_executor 64150/64150, thermal_guard 40690/40690, store_link 148/148), including the `sim_realexec` self-check and `sim_at_e3q` (822 s). Target build OK: `.dram0.data` 0x6122 = 24866 B (ceiling 25000); `check_no_exec_status_stack_locals`, `check_psram_task_stacks`, stack table checks pass; doc citations pass.

### 7.6 Not checked
Fuzzy PID with the new rules; the LCD; the target on a board; sensor noise seeds other than the default; three-zone grids at cones 04 and 10 for the cooling flicker; the long, pause and pause-only dev rows were not re-run on current dev (only the worse and over rows were); the replay measurement of 6.4; M3 as the reviewer ran it.

## 8. TCGAP-TWO round 1 (2026-12-27): superseded by section 9

Round 1 held a failed guard 1 window for at most 100 s while another zone's thermocouple was in a gap (`g1_peer_gap`, `EXEC_G1_PEER_GAP_MAX_S`). The Opus review (`C:/wt/coord_tools/tctwo_review1.md`, kept by the coordinator) found it did not hold: repeated short drops latched ride-through at the 4th drop and left the hold, one gap age was kept for all zones, 90 and 100 s gaps still faulted (the real limit was between 80 and 90 s, not 100 s), and the executor half had no honest test. The rule, its map rows (`two/`) and its tests are removed; the round 1 data stays in `two/` as the dev side of the comparison. Two numbers in the round 1 text were wrong and are corrected here: the large plant cone 6 over-fire with a gap at peak - 100 C is 7 rows (cone 6 only, not cones 04 and 10), cured by HOLDCAP (`docs/sim/HOLDCAP_STUDY.md`), at most +0.18 cone: the row is closed; and the healthy gap rows that fault are not "none": the author's own map holds 25 healthy rows with gaps of 120 to 600 s that faulted on the round 1 build; the same map has no fault on the round 2 build (dev faults 25 of its 298 rows, section 9.2).

## 9. TCGAP-TWO round 2 (2026-12-28, host simulation, not kiln-verified)

### 9.1 Rule
`thermal_guard_input_t.g1_alone_ok` replaces the missing peer in `g1ct_relief_core` (the current, 600 C and "not falling" clauses stay). `exec_g1_alone_ok` (`profile_executor_relay_io.c`) says yes only when: this zone's reading is valid and not in ride-through, every other zone that drives the run is lost (invalid or in ride-through; none is faulted or handed off by guard 4), the run is not an autotune, the reading is at least 600 C, the plateau shape holds (the heat work of the cone is not yet reached, the zone is not on a ramp) and the zone's element showed current. A zone that never delivered a current sample (no current sensor) uses the ordinary no-sensor tests plus the same shape. What is remembered for 1 h after the others come back is the list of zones that were lost (`g1_alone_left_s`, `g1_alone_lost`, run start clears both), and since round 3 only those of them that are still lost are named and counted; the relief itself (the stand-in in guard 1) stops as soon as a peer reads.

When guard 1 or guard 4 still trips for the zone that is alone, `finish_short_plateau_end` ends the firing FINISHED SHORT with reason `WZR_TCLOST_END` (10, `tclost_end`), `last_mask` = the lost zones, `end_z1` = the working zone, heat off, no fault. It is refused (the fault stays) when the reading fell more than 15 C below its last 5 minute mean, when it has not moved for 300 s (frozen), when the window fell, or when the element showed no current (dead element, old current sample).

M1 of the test audit (`C:/wt/coord_tools/test_audit_link_lcd.md`): a zone that dropped four times is latched in ride-through for the rest of the firing (`RT_MAX_FAULTS`). When it was the last zone that reads and the other two then lost theirs, the firing ended 100 s later (the own-heat hold) although one thermocouple worked. Now a latched zone (not guard 4's hand-off) that has read plausibly and moving for 30 s is taken back inside `ridethru_try_enter` when no other thermocouple works; a reading that never moves stays latched.

### 9.2 Gate against dev (host simulation, `sim_realexec`, scripts and rows in `two2/`)
Dev = origin/dev 2a0bb9dac with this branch's `sim_realexec.c` (switches RX_OPEN_ZONES, RX_OPEN_PERIOD_S, RX_ALSO). Runner `two2/tg3.py`, comparison `two2/cmp3.py`; rows `two2/<set>_dev.csv`, `<set>_new3.csv`.

| Set | rows | dev | this build |
|---|---|---|---|
| no gap (base) | 24 | - | 24 of 24 bit-identical |
| single thermocouple lost | 78 | - | 78 of 78 bit-identical |
| permanent loss of two thermocouples, ok3/ok2/large/small, cones 04/6/10, peak - 300/-100/-30/hold | 132 | 82 finished, 50 faulted | 0 faulted; 38 end by `tclost_end`, 5 short by the older rules; the 82 dev-finished rows are bit-identical |
| gap map (gaps 15 to 600 s, three pairs, ok3/ok2/large/small, 90 percent) | 298 | 265 finished, 8 short, 25 faulted | 296 finished, 2 short, 0 faulted; 267 bit-identical; no row faults that did not fault on dev |
| flicker (20 s every 60 and 300 s, 60 s every 2 h, ok3/ok2/large) | 14 | 9 faulted | 0 faulted; the 5 finished rows are bit-identical |

Over +0.35 cone: permanent loss dev 33, now 36 (three rows that dev faulted now finish: ok3 cone 6 m300 pair 6 +0.51, ok2 cone 6 m300 pairs 5 and 6 about +0.43); gap map 50 and 50; flicker 4 and 4. Rows with every zone more than 1 cone low (finished short, ware lost): permanent loss 0 to 17 of the 43 short rows, gap map 2 to 5, flicker 0 to 4: see ROADMAP LOSTTC-DUTY (done by LOSTTC-HOLD, the rest is LOSTTC-REST).

### 9.3 Real faults of the working zone (132 rows: dead, frozen, detached element, welded relay; 11 plant and cone rows x peak - 100 and - 30 C and hold; zones 1 and 2 lost for good, same moment)
| Kind | rows | faults on dev | faults now |
|---|---|---|---|
| dead element | 33 | 29 | 29 |
| frozen reading | 33 | 29 | 29 |
| detached | 33 | 29 | 29 |
| welded relay | 33 | 17 | 7 |

111 rows are bit-identical and no row faults now that did not fault on dev. 11 fault rows are found later than on dev: dead element ok3 cone 6 peak - 100 C +709 s (dev +87 s), peak - 30 C +635 s (dev +26 s), ok2 cone 04 peak - 30 C +995 s (dev +221 s), ok2 cone 6 peak - 30 C +671 s (dev +193 s); frozen reading +600 s in 7 rows (dev +87 to +595 s). The latest extra delay is 774 s (ok2 cone 04 peak - 30 C: +221 s on dev, +995 s now).

### 9.4 Weld rows (cost)
10 of the 17 weld rows that dev faulted (guard 1, always a false trip: the same weld without a loss finishes on dev) now end FINISHED SHORT with `tclost_end`. Heat goes off at the end of the firing instead of at the dev fault: from 0 s (the smallest difference) to 3767 s later (the others 296 to 3239 s later). The peak is the same in dev and now (1110 to 1206 C on the three thermocouples); no guard tripped in these rows (`ntrips` 0), so guards 4 and 8 and the safety processor's overtemperature were not exercised by the rows; their code is not changed. A weld at a temperature that would reach those limits was not simulated here. Accepted as a cost of "a firing is never aborted while one thermocouple works".

### 9.5 Kilns without a current sensor (`nct`, 90 rows)
69 rows bit-identical; 9 rows that dev faulted now finish; 12 fault rows are found later (ok3 no sensor cone 04 dead +181 to +1008 s, ok2 no sensor cone 6 hold +276 to +868 s). Healthy rows with two thermocouples lost (18): dev faults 6, now 2 (ok2 no sensor cone 6, hold, pairs 3 and 6: guard 4 drift at about -0.3 cone). That is an open row (ROADMAP TCGAP-TWO); the review's "14 of 18" was the round 1 build.

### 9.6 Notice text
The text for `tclost_end` names the lost thermocouples: web page (`tclostEndNoticeHtml`, live and after a reboot: "The Middle and Top thermocouples stopped working, so the kiln was running on the rest ... finished short instead of a fault. Heat is off."), the LCD (`ui_page_home_tclost_end_text`: "Finished short, Middle, Top thermocouples lost", at most 53 characters; after a reboot "Last firing short: ...", at most 56; zone names cut to 8 characters, "Zone n" when unnamed; three or more lost zones: "See web page"; one line, no scrolling), the telemetry end note (tag `tclost`) and the status JSON (`weak_release.reason` "tclost_end", `mask`).

### 9.7 Tests, build
Honest unit tests in production call order: `test_thermal_guard.c` "alone:"; `test_profile_executor_prestart.c` `test_tctwo_alone` and `test_tclatch_taken_back`; `sim_realexec` self-check "TCTWO-ALONE" (5 rows); `test_dashboard_exec_http_handlers.c`, `test_ui_page_home_graph.c`, `test_cooling_text.c`, `test_boot_finish_short.js`. `tools/negtest.ps1`: 17 prestart mutations (three first found unpinned: another zone faulted, reading against its mean, guard 4 hand-off of a latched zone; tests added, caught on re-run), 4 main (thermal_guard, UI range, two refresh wirings), 2 JSON, 2 JS and 3 sim_realexec mutations caught (the run-start reset needs an earlier-run seed: see the self-check). Target build OK: `.dram0.data` 24866 B, `.dram0.bss` 63984 B (as before), `check_executor_task_stack_budget` 3440 B.

### 9.8 Not checked
Real faults that start 15 min to 2 h after the loss (the review's 150 rows, prototype: dead 25 of 25 found, frozen 25 of 25, detached 22 of 25, welded relay 8 of 25) were not re-run on this build. Two-zone kilns (a zone is "alone" when one is lost) were not simulated. Fuzzy PID, other seeds, the LCD on a board, a kiln.

### 9.9 Large-plant rows and gains
The `large` rows of 9.2 and 9.3 were made with a gains file that holds a stored model for the lost zones; that file is not in the repository and is not identified. With the README recipe (`ffon 0`, no model, `preset_large.txt`) a lost zone gets no heat and the large rows end 1 to 31 cones low in the lost zones, on dev the same (review 2, large cone 10 peak - 100 C pair 3: -6.86/-6.91/-0.54 against the committed +0.15/+0.04/+0.03, injection at 57547 s against 48986 s). The no-model large rows are therefore not comparable with the committed ones.

### 9.10 Round 3 (2026-12-28, host simulation, not kiln-verified)
Review 2 (`C:/wt/coord_tools/tctwo_review2.md`) found no HIGH. Applied: F1 the no-sensor sag end (`alone_sag_ok`, prototype of the review: window fall at most 7.5 C per 10 min, last 10 min at most 8 C, the 10 min before at most 3 C, reading at most 6 C under its last 5 min mean; only for guard 1 and guard 4 of a zone without any current sample); F4 tests for the -3 C floor, no relief once the heat work is reached and the 30 s clock restart at a drop-out, plus the sag rows; F5 notice text (over-fired, stuck relay and a working thermocouple that reads low are named); F7 the one-hour memory names only thermocouples that are still lost; F8 numbers above. Not applied: F2 (ROADMAP LOSTTC-DUTY (done by LOSTTC-HOLD, the rest is LOSTTC-REST), over-fires), F6 (KNOWN_ISSUES). F3 is in ROADMAP WELD-REPORT.

Gate against 5dec011af (host simulation, `sim_realexec`, runner `two2/tg3.py`, no-sensor set added as `nctg`, gains of section 6 without a stored model for large; rows in `two3/`):
| Set | rows | result |
|---|---|---|
| no current sensor, healthy (ok2/ok3/large, cones 04 and 6, peak - 100/-30/hold, three pairs) | 54 | faults 12 to 2; the two left are ok3 cone 6 hold rows whose harness hold position is invalid (fault at 60 s, identical on 5dec011af) |
| no current sensor, dead element, same grid | 54 | faults 50 to 49 (ok3 cone 6 peak - 30 C pair 5 now ends short: the review's 35 of 36) |
| permanent loss (perm) | 132 on the first build, 22 re-run on the final build | 132 and 22 of 132 and 22 bit-identical, 0 new faults |
| gap map | 298 | 298 of 298 bit-identical on the final build, 0 faults |
No new fault in any set; the only fault lost is the healthy row ok2 cone 6 peak - 30 C pair 3 (no sensor), the one the sag end exists for. The first F7 form (memory masked by the zones still lost, used also for the decision) refused the end after the zones had returned: 17 of the 298 map rows ended in guard 4 where 5dec011af ended short (ok3, ok2, ok3_90, large; gaps 120 to 600 s). The final form decides on the whole memory and only names the zones still lost (`alone_end_ok`); the 17 rows and all 298 were re-run on it. 336 rows re-run on the final build (298 map, 22 perm, 16 no-sensor); the first-build rows of the perm (132) and no-sensor (108) sets are not re-run in full. The permanent test is the F7 pair in `test_tctwo_alone` (all back within the hour: still `tclost_end` naming the lost; one back: names only the one still lost); negtest of the masked decision: caught.

## What was not checked

- Cool-down rows (no heating, the harness ends at the end of the hold). Cones other than 04, 6, 10; sets other than L and the preset gains (the "own gains" column was not crossed with L). ownerkiln3 cone 10 (finishes short without any dropout), small cones 6 and 10 (do not finish), a large one-zone plant at cone 10, three-zone plants with a thermocouple dropout on two zones at once. Dropouts of 5 s outside the last 100 C. Gaps between 120 and 300 s and between 300 and 900 s except 300 s; B's 600 s limit is a choice, not a measured edge. The A prototype on the whole grid (decomposition only; its first version held a duty of 0 and was discarded). Real-fault rows beyond the 144; faults with two simultaneous gaps. The target build (stack, DRAM), the wire protocol, the web and LCD notices, the safety processor model beyond what `sim_realexec` includes (its S5 blind rule is in). A quantitative check of B on ownerkiln2/3 with sensor noise seeds other than the default. The knee rows of ownerkiln3 cone 6 (cause of the finish-short flip not found).
- Everything is host simulation; no kiln, no bench.

## Data (`docs/sim/data/tcgap/`)

- `tg_run.py` (runner: `--set grid|faults|long|pause|pauseonly`), `tg_sum.py`, `tg_cmp.py`, `tg_tables.py`, `tg_faults.py`, `tg_trace.py`, `tg_seeds.py`, `tg_decomp.sh`.
- `tcgap_proto.patch.txt`: scratch patch (apply to a copy, build `sim_realexec` with `build_host_tests.ps1 -Only sim_realexec`, run with `TG_MODE=<bits> TG_N=300 TG_NB=600 TG_NF=30`; never commit it applied).
- `rows/`: `grid_today.csv`, `grid_BF.csv` (B+F), `grid_BFG.csv` (B+F+G, F 30 s), `grid_BFG_nf100_1z.csv`, `faults_*.csv`, `long_*.csv`, `pause_*.csv`, `pauseonly_*.csv`, `seeds_today.csv`, `decomp.txt`, tables (`tables_*.md`, `faults_table*.md`, `summary_3z.txt`, `mech_table_60.md`), `trace/` (minute traces).
- Section 6: `rows/review_{grid,pauseonly,pause,long,faults}_{dev,fixed}.csv` and `rows/review_flicker.csv` (dev rows need this branch's `sim_realexec.c` copied over origin/dev's: it carries `RX_OPEN_PERIOD_S`, `RX_ALSO`, `RX_OPEN_ZONES`), runner `tg_flick.py` (`--set flick|single`), `tg_run.py --set custom --jobfile` for the rows of 6.4.
- Section 9 (round 2): `two2/` (`tg3.py` runner, sets perm|real|nct|flick|single|map|base, `cmp3.py <set> [suffix]`, `<set>_dev.csv` and `<set>_new3.csv`, `base_end_s.csv`); needs the dev exe built from origin/dev with this branch's `sim_realexec.c` and the gains directory of section 6.
- Gains: `G3_ROOT=<dir> python docs/sim/data/g3nomodel/scripts/g3nm_gen.py`, then append `grep "^RXPROF 1[456] " <dir>/g/L.txt` to every `<dir>/g/preset_*.txt` (as in `docs/sim/data/leadback/README.md`).

Section 6 (review fixes) not checked: a detached or frozen thermocouple together with a flicker on the same zone (one fault kind per harness row); fuzzy PID with the new seed limit; the LCD (no ride-through text exists there); sensor-noise seeds other than the default; the target stack beyond the executor-stack scripts (no on-target measurement); a kiln.
