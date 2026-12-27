# TCGAP: what a momentary thermocouple dropout does to a firing (host simulation, 2026-12-27)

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

## What was not checked

- Cool-down rows (no heating, the harness ends at the end of the hold). Cones other than 04, 6, 10; sets other than L and the preset gains (the "own gains" column was not crossed with L). ownerkiln3 cone 10 (finishes short without any dropout), small cones 6 and 10 (do not finish), a large one-zone plant at cone 10, three-zone plants with a thermocouple dropout on two zones at once. Dropouts of 5 s outside the last 100 C. Gaps between 120 and 300 s and between 300 and 900 s except 300 s; B's 600 s limit is a choice, not a measured edge. The A prototype on the whole grid (decomposition only; its first version held a duty of 0 and was discarded). Real-fault rows beyond the 144; faults with two simultaneous gaps. The target build (stack, DRAM), the wire protocol, the web and LCD notices, the safety processor model beyond what `sim_realexec` includes (its S5 blind rule is in). A quantitative check of B on ownerkiln2/3 with sensor noise seeds other than the default. The knee rows of ownerkiln3 cone 6 (cause of the finish-short flip not found).
- Everything is host simulation; no kiln, no bench.

## Data (`docs/sim/data/tcgap/`)

- `tg_run.py` (runner: `--set grid|faults|long|pause|pauseonly`), `tg_sum.py`, `tg_cmp.py`, `tg_tables.py`, `tg_faults.py`, `tg_trace.py`, `tg_seeds.py`, `tg_decomp.sh`.
- `tcgap_proto.patch.txt`: scratch patch (apply to a copy, build `sim_realexec` with `build_host_tests.ps1 -Only sim_realexec`, run with `TG_MODE=<bits> TG_N=300 TG_NB=600 TG_NF=30`; never commit it applied).
- `rows/`: `grid_today.csv`, `grid_BF.csv` (B+F), `grid_BFG.csv` (B+F+G, F 30 s), `grid_BFG_nf100_1z.csv`, `faults_*.csv`, `long_*.csv`, `pause_*.csv`, `pauseonly_*.csv`, `seeds_today.csv`, `decomp.txt`, tables (`tables_*.md`, `faults_table*.md`, `summary_3z.txt`, `mech_table_60.md`), `trace/` (minute traces).
- Gains: `G3_ROOT=<dir> python docs/sim/data/g3nomodel/scripts/g3nm_gen.py`, then append `grep "^RXPROF 1[456] " <dir>/g/L.txt` to every `<dir>/g/preset_*.txt` (as in `docs/sim/data/leadback/README.md`).
