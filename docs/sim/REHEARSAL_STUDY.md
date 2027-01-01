# REHEARSAL: the first pottery firing on the new firmware and measured settings (2026-12-31, host simulation, not kiln-verified)

Base 0423f8ad1. Real executor (`sim_realexec`), runner `data/rehearsal/reh_run.py` (rows `rows_A..E.csv`, tables `reh_doc_tab.py`), gains `data/rehearsal/gains/L.txt` (the measured set L: the values of the kiln settings write, with models and loss models) and `B.txt` (today's bench PID, kp 0.0371 ki 0.0001 kd 0.7476, no models). Plants: `ok3` = ownerkiln, `ok5` = ownerkiln3, brackets low / nom / high / asrun (ownerkiln3 has no asrun bracket: its preset refuses it, the 18 "ERR" rows of A, 18 of B, 5 of C are that, not a result). Three zones, current sensors on, declared tube lag 60 s, maximum 1355 C, max ramp 300 C/h, run limit 36 h (no row reached it; longest 33.9 h), 0.3 C sensor noise. Programs: normal = 150 C/h to peak-100, 60 C/h to the peak, **10 min hold** (assumption: I could not find a hold the editor proposes; 10 min is the harness standard); slow = 60 C/h to 100 C, **1 h candling hold with the vent open**, vent closed, 100 C/h to peak-100, 50 C/h to the peak, 10 min hold; started at 200 C the slow program has no candling. Peak per cone solved so the plan's heat work is the cone. Starts 15, 25, 200 C are pooled per cell. Loads: RX_CTOT_X (whole thermal mass, x1.25 / 1.5 / 2.0 = ware added) and new sim-only `RX_ZMASS_X` (one zone's mass and slow store x1.5), one zone in turn. Cells: cone offset of the true ware node, worst zone low / worst zone high; hours; sp = largest spread between zones (cone); ov = largest peak minus the programmed peak (C).

## A. Programs (144 rows, settings L)
| row | ok3_low | ok3_nom | ok3_high | ok3_asrun | ok5_low | ok5_nom | ok5_high |
|---|---|---|---|---|---|---|---|
| 04 normal | -0.02/+0.12; 8-9 h; sp 0.14; ov +7 | -0.11/+0.21; 8-9 h; sp 0.32; ov +6 | -0.43/+0.28; 9-11 h; sp 0.49; ov -1 | -6.85/-5.10; 11-13 h; sp 1.58; ov -118; **3/3 short** | -0.12/+0.12; 8-9 h; sp 0.24; ov -1 | -0.12/+0.12; 8-9 h; sp 0.24; ov -1 | -0.12/+0.13; 8-9 h; sp 0.25; ov -1 |
| 04 slow | +0.07/+0.12; 10-14 h; sp 0.05; ov +6 | -0.08/+0.19; 10-14 h; sp 0.27; ov +5 | -0.19/+0.28; 12-15 h; sp 0.47; ov -1 | -6.42/-4.76; 16-23 h; sp 1.37; ov -117; **3/3 short** | -0.10/+0.10; 11-14 h; sp 0.20; ov -2 | -0.10/+0.10; 11-14 h; sp 0.20; ov -2 | -0.10/+0.11; 11-14 h; sp 0.21; ov -2 |
| 6 normal | -0.52/+0.23; 10-11 h; sp 0.75; ov +2 | -0.55/+0.28; 12-13 h; sp 0.83; ov -27 | -1.64/+0.26; 14-16 h; sp 1.84; ov -12 | -23.33/-20.08; 12-14 h; sp 2.84; ov -270; **3/3 short** | -0.83/+0.15; 16-18 h; sp 0.98; ov -21 | -0.85/+0.18; 16-18 h; sp 1.03; ov -22 | -0.86/+0.20; 16-18 h; sp 1.05; ov -24 |
| 6 slow | -0.40/+0.23; 12-16 h; sp 0.63; ov +3 | -0.48/+0.28; 15-19 h; sp 0.76; ov -30 | -1.34/+0.29; 19-23 h; sp 1.61; ov -16 | -22.20/-18.88; 18-25 h; sp 2.63; ov -269; **3/3 short** | -0.81/+0.14; 22-29 h; sp 0.95; ov -18 | -0.82/+0.17; 23-30 h; sp 0.99; ov -19 | -0.83/+0.19; 23-28 h; sp 1.02; ov -21 |
| 10 normal | -0.89/+0.24; 11-12 h; sp 1.12; ov -1 | -1.38/+0.26; 14-17 h; sp 1.64; ov -9 | -8.19/-5.72; 13-15 h; sp 2.41; ov -79; **3/3 short** | -37.69/-33.27; 12-15 h; sp 3.98; ov -332; **3/3 short** | -1.29/+0.21; 21-22 h; sp 1.50; ov -54 | -1.77/+0.22; 22-25 h; sp 1.53; ov -63; **2/3 short** | -2.29/-0.29; 22-25 h; sp 1.54; ov -69; **3/3 short** |
| 10 slow | -0.81/+0.24; 13-17 h; sp 1.04; ov -1 | -1.13/+0.28; 20-25 h; sp 1.41; ov -17 | -2.35/+0.21; 23-29 h; sp 2.56; ov -24 | -36.42/-32.02; 18-25 h; sp 3.62; ov -332; **3/3 short** | -1.30/+0.21; 24-28 h; sp 1.51; ov -51 | -1.31/+0.21; 27-31 h; sp 1.52; ov -60 | -1.33/+0.22; 30-34 h; sp 1.55; ov -66 |

Candling hold (slow rows, peak of the true node above 100 C): ok3 +27..+30 C, ok5 +4..+5 C.

## B. Loads (144 rows, cone 04 / 6 / 10, normal ramp, 25 C; full table `rows_B.csv`)
Nominal brackets (ok3 / ok5) worst zone low to high: cone 04: x1.25 -0.15..+0.25 / -0.16..+0.16, x1.5 -0.20..+0.27 / -0.19..+0.19, x2.0 -0.26..+0.27 / **-0.95..-0.50**; uneven +50 % in one zone: within -0.16..+0.26 on both. Cone 6: x1.25 -0.64 / -0.84, x1.5 -0.89 / -0.87, x2.0 -1.15 / **finished short -8.0** (guard 4 drift end, 12.6 h); uneven -0.61..-0.68 / -0.81..-0.88. Cone 10: ok3 -1.3..-1.6 every load; ok5 nom finished short on every load (plateau end, -1.4..-2.1; x2.0 -4.7). Doubling the mass is the edge: cone 04 x2.0 on ok5 fires 0.5..1.0 cone low, cone 6 x2.0 on ok5 is short by 8 cones. A +50 % zone moves the spread by at most 0.1 cone (cone 04) and changes no ending except cone 10 zone 2 on ok3 nom (short, -4.0).

## C. Noise seeds (40 rows, 2 extra seeds cone 04 and 6, 1 extra cone 10)
Cones within 0.21 and hours within 0.23 of the base seed everywhere (`rows_C.csv`); one cone 10 row on ok5 flips between done and plateau end with the same cones.

## D. Today's bench PID, no models (nominal brackets, 36 rows)
| row | ok3_nom | ok5_nom |
|---|---|---|
| 04 normal | -0.15/+0.24; 7-9 h; sp 0.39; ov +6 | -0.19/+0.18; 7-8 h; sp 0.37; ov +4 |
| 04 slow | -0.11/+0.20; 10-13 h; sp 0.31; ov +6 | -0.16/+0.15; 10-13 h; sp 0.31; ov +4 |
| 6 normal | -0.96/+0.20; 10-12 h; sp 1.15; ov -1 | -0.94/+0.17; 13-19 h; sp 1.10; ov -21 |
| 6 slow | -1.03/+0.20; 13-16 h; sp 1.23; ov +4 | -0.94/+0.16; 14-17 h; sp 1.10; ov -17 |
| 10 normal | -1.66/+0.19; 12-13 h; sp 1.85; ov -3 | -1.32/+0.21; 22-23 h; sp 1.53; ov -63 |
| 10 slow | -1.68/+0.18; 13-17 h; sp 1.86; ov -0 | -1.33/+0.21; 24-28 h; sp 1.54; ov -60 |

Versus L: cone 04 equal (bench is about 1 h faster, offsets within -0.19..+0.24); cone 6 worse on ok3 (-0.96 / -1.03 against -0.55 / -0.48) and equal on ok5 (-0.94 against -0.85); cone 10 ok3 -1.66 against -1.38, ok5 equal. The measured settings help on ok3 above cone 04 and otherwise change little.

## E. Real-life events (cone 04 and 6, nominal, settings L, 20 rows)
| row | ok3_nom | ok5_nom |
|---|---|---|
| 04 lid2min@300C | -0.11/+0.21; 9-9 h; sp 0.32; ov +6 | -0.12/+0.12; 9-9 h; sp 0.24; ov -1 |
| 04 mains-6pct-2h | -0.12/+0.22; 10-10 h; sp 0.34; ov +7 | -0.13/+0.14; 9-9 h; sp 0.27; ov +0 |
| 04 pause10min@500C | -0.12/+0.22; 9-9 h; sp 0.34; ov +6 | -0.12/+0.12; 10-10 h; sp 0.24; ov -1 |
| 04 tcout3min_z0 | -0.11/+0.21; 9-9 h; sp 0.32; ov +6 | -0.12/+0.12; 9-9 h; sp 0.24; ov -1 |
| 04 tcout3min_z2 | -0.11/+0.21; 9-9 h; sp 0.32; ov +6 | -0.12/+0.12; 9-9 h; sp 0.24; ov -1 |
| 6 lid2min@300C | -0.53/+0.28; 13-13 h; sp 0.81; ov -28 | -0.84/+0.18; 18-18 h; sp 1.02; ov -23 |
| 6 mains-6pct-2h | -0.59/+0.27; 13-13 h; sp 0.86; ov -24 | -0.83/+0.17; 17-17 h; sp 1.00; ov -24 |
| 6 pause10min@500C | -0.56/+0.28; 13-13 h; sp 0.84; ov -25 | -0.84/+0.18; 18-18 h; sp 1.02; ov -23 |
| 6 tcout3min_z0 | -0.53/+0.28; 13-13 h; sp 0.81; ov -28 | -0.84/+0.18; 18-18 h; sp 1.02; ov -23 |
| 6 tcout3min_z2 | -0.53/+0.28; 13-13 h; sp 0.81; ov -28 | -0.84/+0.18; 18-18 h; sp 1.02; ov -23 |

Every event finishes: pause 10 min at 500 C, lid open 2 min at 300 C (0.2 of the element power at 1100 C, the harness default), mains 6 % low for 2 h from hour 3 (power x0.8836), one thermocouple out 3 min (top or bottom zone, at 600 C; ride-through), time limit 36 h in place. Cone offsets move by at most 0.06 and the time by at most 0.7 h (mains low +0.2..-0.7 h, pause +0.1..+0.4 h) against the event-free row; the thermocouple-out rows equal it. No fault, no finished short.

## Endings
**No row ended in a fault.** Finished short, every one by the executor's rules and none a trip: **guard 4 drift end** (a zone the schedule outran cannot follow: ok3 asrun every cone, ok3 high cone 10 and cone 6 with extra load, ok5 cone 6 x2.0) and **plateau end, guard 4 or 1** (the kiln sits on its maximum at full power below the peak: ok5 cone 10 mostly, ok3 nom uneven z2). Full list with cause: `rows_*.csv`, columns `state`, `cause`.

## Answers
- **Safest first firing: cone 04, the slow (bisque style) program, started cold (15 or 25 C)**, 13-14 h on the nominal brackets. Every ok3 low / nom / high and ok5 low / nom / high row ends inside +-0.35 (worst -0.19..+0.28, spread at most 0.47), no short, no fault, events change it by under 0.1 cone. The normal-ramp cone 04 is also inside on five of six plants (ok3 high -0.43) and 8-9 h. Watch the candling hold: ok3 overshoots 100 C by 27-30 C, ok5 by 4-5 C. With damp ware set that hold near 82 C (180 F), not at 100 C (not simulated here; from the overshoot above).
- **Cone 6 is reachable but not accurate:** the top zone ends 0.5-0.9 cone low on nominal (ok3 -0.5, ok5 -0.85), -1.3..-1.6 on ok3 high; 12-18 h normal, 15-30 h slow. Not within 0.35 in any row (closest ok3 low slow, -0.40).
- **Cone 10 is not reachable:** best -1.1..-1.4 on nominal, ok5 peak 1196-1213 C and a plateau end in two of three normal rows; ok3 high and asrun finish short by 6-37 cones. ok3 asrun does not reach cone 04 either (-5..-7, guard 4 drift end).
- **Witness cones** (one below / at / above): cone 04 firing 05 / 04 / 03 (expected to read true within 0.3); cone 6 firing 5 / 6 / 7 (expect the top zone about 0.85 cone cool, so the 6 cone bends late; do not read it as a fault); a cone 10 attempt 8 / 9 / 10 (the 10 will not bend).

## Limits
Min-on 10 s is not in the harness (the executor falls back to its default window); ownerkiln and ownerkiln3 disagree above cone 04 (ownerkiln3 is the later fit to the whole cooldown and its candle overshoot is 5x smaller); bench webcam and real ware are not modelled; the hold length and the lid size are assumptions. Only change outside data: `RX_ZMASS_X` in `sim_realexec.c` (default off).

## Cone 6 recipe (measured only, no firmware change)
82 rows (`data/rehearsal/rows_R1.csv`, `rows_R2.csv`), settings L, 25 C start, cone error against cone 6 per zone (bottom / middle / top). "Peak solved" = peak lowered so the plan's heat work is cone 6 (1212.8 C at 10 min); "same peak" = that peak kept, only the hold longer.

**Why the top is cool.** Its heater runs at 100 % duty through the whole last ramp and ends 28 C (ok3) to 40 C (ok5) below the plan. The hold then ends early on the median zone's heat work (40 s of 10 min on ok3, 0 s on ok5), so a longer hold with a solved peak changes nothing. The zone spread stays 0.8 (ok3) to 1.0 (ok5) cone in every recipe: a power limit, not a program setting.

| recipe | ok3 nom bot/mid/top | h | ok5 nom | h | ok3 high top | ok3 low top |
|---|---|---|---|---|---|---|
| 10 min, peak solved (today) | +0.05 +0.28 -0.53 | 13.4 | -0.26 +0.18 -0.84 | 18.0 | -1.56 | -0.52 |
| 60 min, peak solved | +0.07 +0.27 -0.53 | 13.7 | -0.20 +0.20 -0.77 | 19.4 | -1.45 | -0.29 |
| last ramp 25 C/h, 10 min | +0.13 +0.25 -0.65 | 13.8 | -0.17 +0.20 -0.74 | 17.6 | -1.40 | -0.13 |
| 12 min, same peak | +0.14 +0.37 -0.43 | 13.6 | -0.17 +0.27 -0.75 | 18.1 | -1.47 | -0.42 |
| **15 min, same peak** | +0.27 +0.50 -0.30 | 13.8 | -0.04 +0.40 -0.63 | 18.3 | -1.41 | -0.27 |
| **20 min, same peak** | +0.47 +0.70 -0.09 | 14.1 | +0.15 +0.60 -0.44 | 18.5 | -1.21 | -0.06 |
| 30 min, same peak | +0.82 +1.04 +0.26 | 14.6 | +0.50 +0.95 -0.11 | 19.1 | -0.83 | +0.23 |

**No recipe puts all three zones within 0.35 on both nominal plants.** Best is the plain change "same peak, hold 15 min": worst zone 0.50 (ok3) / 0.63 (ok5) against 0.53 / 0.84 today, 0.3 h longer, middle zone 0.2 cone hotter. 20 min trades the top for the middle (+0.6..+0.7). Load x1.25 / x1.5 at 15 min: worst 0.41 / 0.67 (ok3), 0.63 / 0.65 (ok5); seeds within 0.01. A cone 5 plan has the same spread and ends 1.6-1.8 cone below cone 6. A slower last ramp does not help.

**Potter sees** (15 min, nominal): cone 6 in the top zone bends 0.3 (ok3) to 0.6 (ok5) cone late, the middle 0.4-0.5 early; cone 7 stays upright. On ok3 high the top stays 1.4 cone cool. Limits: one start, no real ware.
