# ownerkiln2: the owner's kiln refitted to the complete autotune log of 2026-12-25/26 (OKREFIT)

Host simulation only. No kiln, board or kiln address was touched; the only input is the logged run `logs/kiln_runs/autotune_2026-12-25/` (read-only, copied once). Every statement is a sim prediction
or a fit to that log, none is verified on the kiln. The plant is test code (`sim_plant.c`, `sim_kiln_presets.c`), nothing ships.

## The answer first

- **The new plant follows the log.** Over the whole run (23 C to 948 C, 6 h at temperature, the first minutes of cooling) the raw thermocouple readings are reproduced to 4.6 / 3.9 / 3.8 C RMS (bottom / mid / top; worst 13.5 / 11.2 / 11.7 C; one reading per 30 s, 1764 bins).
  The old plant (round 6a) was fitted to a run that stopped near 600 C: on this log it is 24 to 37 C RMS (it is 40 to 64 C too hot at the 948 C dwell in its nominal bracket, or about 100 C too cold in its as-run bracket).
- **This kiln probably tops out near 1200 C at full duty, not near 1340 C.** Nominal: 1202 / 1205 / 1199 C (bottom / mid / top) after 60 h of full power, and it gets to 1150 C only after 8.5 h
  (948 to 1000 C at 1.5 C/min, 1000 to 1100 C at 0.96, 1100 to 1150 C at 0.5, then it flattens). Bracket range 1160 to 1305 C. **Above 950 C this is extrapolation** (the log ends at 954 C); the log only fixes the loss up to there.
  The old plant said 1367 / 1371 / 1345 C for its nominal bracket. Cone 6 (1222 C) is not reachable at full duty on any bracket except the low-loss one (1303 C); the nominal kiln needs the heat-work of a long final ramp to finish cone 6 (see the rows).
- **The autotune replays well.** Sim, default level, nominal: checkpoint hold from 5 h 02 min (log 5 h 19 min) to 6 h 02 min (log 6 h 11 min), level reached at 8 h 38 min (log 8 h 40 min), dwell duties
  0.82 / 0.31 / 0.80 bottom / mid / top (log, commanded: 0.84 / 0.32 / 0.75). Both end without gains: the log with `refused_not_soaked` x3 (dwell ended at the 4 h maximum without settling), the sim with
  REFUSED x3, "the zones did not settle within 4 h of the hold at T_test: no dwell result". The sim ends at 12 h 38 min, the log at 14 h 41 min (the log run started its 4 h dwell clock after about 2 h of settling, a phase the sim engine
  does not enter; the firmware build of the log, 5fed8ab, is older than the engine of this tree, so this difference is probably the engine, not the plant; not verified).
- **Cone 6 firing, top zone, sensor on** (h10 profile, foreign gains, see below): nominal -0.06 cone (bottom -0.06, mid +0.12), finished in 12 h 56 min, hottest sensor 1184 C; low -0.05, high -0.07, as-run -0.06.
  The old plant with the same gains faults on guard 4 at 11 h 15 min (-1.84 / -0.77 / -1.20 cone, top short); with its own shadow set it predicted -0.91 (top) with the bottom lagging. **The old "bottom zone lags" does not appear on the new plant**: all three zones finish within 0.12 cone.
  Cone 10 (1285 C) cannot be reached: nominal "finishes" after 31 h 53 min on a hottest sensor of 1202 C (heat work of a 31 h soak, not a real cone 10 firing), the high-loss bracket ends unfinished.

## What is measured, fitted and extrapolated

| Part | Status |
|---|---|
| Heat input per zone: relay on-time x the measured zone current x 240 V (relay state rebuilt from 10.6 s polls, 92 to 98 % of the samples matched; the sample mean of the current agrees within 2 to 8 % per hour at temperature) | measured; the 240 V is an assumption (an error of the line voltage scales every power) |
| Temperature response 23 to 948 C of the three raw thermocouples, checkpoint hold at 720 C, 6 h dwell | measured (the top reading above 940 C after 8 h 45 min moves with its own heater, 2 to 8 C: counted only beyond a 6 C dead band in the fit, never fitted as plant) |
| Cooling | only about 4 minutes were logged at the time of the fit: **not fitted**, only the first 4 minutes are compared (worst 12 C allowed by the gate) |
| The 17 fitted values (table below) | fitted; the zone coupling `hx` and the brick conductivity growth `hi` sit on a bound, the data does not fix the coupling |
| Loss growth above 600 C (`xgrow` 1.77) | fitted on 600 to 954 C |
| Everything above 954 C | **extrapolated**. The brackets low / high scale the growth of the infiltration and opening losses above 950 C by 0.55 / 1.33, the range in which the log's own fit (rms rising from 4.1 to 4.6 C) still accepts the growth law above 600 C (xgrow 1.0 to about 2.4). Not data. |

## Fit quality, before and after

RMS (C) of model minus the logged raw reading, 30 s bins up to the heat stop (52922 s), top zone with a 6 C dead band after 31500 s. Per temperature band: RMS / mean error (positive = model hotter).
Full table with first response, climb rates and hold errors: `data/ownerkiln/refit2/evalfinal.txt` (`evalfinal.py`).

| Plant | Zone | all | 0-100 C | 100-300 | 300-600 | 600-800 | 800-900 | 900-1000 |
|---|---|---|---|---|---|---|---|---|
| old, as shipped (ambient 8.5 C, so it starts 15 C cold) | bottom | 31.5 | 15.1 / -15.0 | 12.5 / -11.8 | 2.5 / +0.3 | 16.6 / -16.0 | 14.4 / -13.9 | 44.9 / +37.9 |
| | mid | 30.1 | 17.5 / -17.5 | 11.6 / -10.9 | 2.1 / -0.7 | 16.9 / -16.4 | 17.8 / -17.6 | 42.0 / +33.9 |
| | top | 23.5 | 19.2 / -19.1 | 12.9 / -12.4 | 3.5 / +0.9 | 20.3 / -19.7 | 21.4 / -21.3 | 29.9 / +21.4 |
| old, ambient and start set to the log's 23.2 C | bottom | 36.8 | 1.8 / -0.1 | 5.3 / +3.0 | 13.6 / +13.4 | 5.6 / -3.6 | 3.8 / -1.4 | 54.6 / +49.3 |
| | mid | 34.5 | 3.2 / -3.0 | 4.8 / +2.9 | 11.2 / +11.1 | 6.5 / -5.3 | 6.7 / -6.2 | 50.8 / +44.5 |
| | top | 25.9 | 5.1 / -4.8 | 3.5 / +0.8 | 11.9 / +11.4 | 10.4 / -9.5 | 10.9 / -10.6 | 37.3 / +30.2 |
| **new, nominal** | bottom | **4.6** | 3.1 / -1.1 | 4.7 / -1.6 | 4.3 / +2.6 | 9.0 / +8.7 | 4.1 / +3.8 | 1.5 / -0.6 |
| | mid | **3.9** | 2.1 / -1.6 | 3.4 / -0.5 | 4.1 / -3.3 | 5.8 / +3.7 | 2.1 / -0.1 | 3.5 / -0.9 |
| | top | **3.8** | 2.9 / -2.8 | 3.0 / -0.0 | 4.6 / +4.1 | 6.9 / +6.2 | 2.5 / +0.7 | 2.0 / -0.9 |
| new, as-run bracket | bottom / mid / top | 5.6 / 3.7 / 3.8 | | | | | | |

(Low and high are the nominal values with a different growth above 950 C: in the log they are the same fit.) Mean error at the 948 C dwell (38000 to 52000 s): old plant, nominal bracket +64 / +60 / +50 C (its as-run bracket: about -98 C); new nominal +0.1 / +1.5 / -0.1 C.
Checkpoint hold at 720 C (20400 to 21600 s): new nominal +9 / +5 / +6 C (the largest band error, the plant is that much hot while the log holds; the 600 to 800 C band above). Climb rate 850 to 940 C: log 1.23 / 1.32 / 1.31 C/min, model 1.12 / 1.20 / 1.15 (it arrives about 5 to 10 minutes late); 600 to 700 C: log 2.4 to 2.5, model 2.4 to 2.5.
First responses (own first relay-on to a 1 C rise) in the sim autotune: bottom / mid / top 221 / 137 / 187 s raw against the measured 227 / 141 / 137 s of the 2026-12-19 trace (the top zone is about 50 s slow).

**Does the structure follow the log, and what was not found.** The first-generation structure (hot face, internal mass, 8-node wall, floor and lid slab, exchange, plume, infiltration, top opening, two-stage tube) follows the log to the figures above; it needed no new
physics. Two things it did need: (1) a second set of fixed priors freed (wall thickness 73.6 mm instead of 76.2, wall density x0.65, hot face capacity 3.2 kJ/K, floor conductivity x0.59), which is what lets the plant settle at the 948 C hold as fast as the log does (with the old fixed values the mid duty drifted from 0.37 to 0.25
over 4 h while the log's stays at 0.32 to 0.35); (2) the extrapolation knob `xg950` (below). A free power scale per zone (three more fitted values) stayed at 1.000 / 1.000 / 1.000, so the reconstructed power is consistent with the plant, and a refit
with the hot face capacity, floor and lid freed alone did not lower the RMS (4.04 C). **Not found:** a physical reason for the 600 to 800 C bias (+9 bottom, +6 top, +4 mid) or the late arrival at 940 C; a heat capacity that changes with temperature, a second slow mass and drying of the lining were not tried (time).
The residual shape could be one of them.

## The fitted values (nominal)

Zone order bottom / mid / top. `refit2/final_params2.json` is the source, `sim_ownerkiln2_values.inc` is generated from it (`refit2/export2.py`).

| Value | Nominal | Old plant | Note |
|---|---|---|---|
| internal mass M (at 600 C) | 94.7 kJ/K | 81.4 | |
| bottom share of M | 0.410 | 0.365 | |
| convective zone exchange `hx` | 80 W/m2K | 23.0 | **on its upper bound**; the coupling is not determined (the old plant's value was also a bound-dependent compromise) |
| radiative exchange factor | 2.13 | 0.226 | |
| plume share | 0.425 | 0.317 | |
| infiltration | 1.92 W/K | 2.45 | |
| top opening | 0.00652 m2 | 0.0269 | |
| tube capacity term | 7207 kg/m3 | 9694 | effective, not a material density |
| loss growth above 600 C `xgrow` | 1.775 | 0.18 (nominal bracket, not fitted) | fitted now |
| brick conductivity growth above 600 C `hi` | 0.05 | 1.0 | **on its lower bound**: the log wants no growth of the brick conductivity above 600 C |
| thermocouple offsets (bottom, mid, top) | 0 / -1.07 / +1.76 C | 0 / 0 / 2.45 | reading = bead - offset; the mid (safety) thermocouple reads high in this run |
| wall thickness | 73.6 mm | 76.2 | freed |
| wall density multiplier | 0.646 | 1 | freed; lighter than any K-23 brick: effective |
| hot face capacity | 3173 J/K | 1500 | freed |
| floor / lid conductivity multiplier | 0.595 / 1.01 | 0.5 / 1 | freed |
| ambient and start temperature | 23.2 C | 8.5 | the log's start reading; the run's enclosure sensor read 20.3 C |
| zone current at 0 C | 14.88 / 14.63 / 13.55 A | 15.2 / 15.0 / 13.9 | slope 0.0003 / 0.0005 / 0.0002 A/C, 240 V assumed |

## The brackets (variant 4, plant `ownerkiln2`, `_low`, `_nom`, `_high`, `_asrun`)

| Bracket | What it is | RMS bottom / mid / top | Full-duty reach (60 h) bottom / mid / top | Hours to 1000 / 1100 / 1150 C |
|---|---|---|---|---|
| low | nominal values, growth of the infiltration and opening losses above 950 C x0.55 | same as nominal (4.6 / 3.9 / 3.8) | 1303 / 1306 / 1301 C | 5.0 / 6.4 / 7.4 h |
| **nom** | the best fit (default) | 4.6 / 3.9 / 3.8 | 1202 / 1205 / 1199 C | 5.0 / 6.8 / 8.5 h |
| high | same, x1.33 | same | 1159 / 1163 / 1157 C | 5.0 / 7.1 / 11.4 h |
| asrun | refit with the loss growth pinned to the T^4 law (`xgrow` 1), the wall, offsets and capacities of nom | 5.6 / 3.7 / 3.8 (it fits the 300 to 800 C bands worse; coupling, plume and `hi` on bounds) | 1193 / 1197 / 1191 C | 5.0 / 6.7 / 8.6 h |

`reach_table.txt` has the hours to 600 to 1300 C and the rates. The low and high brackets are not independent fits: they differ from the nominal only in the growth above 950 C, which the log cannot see. They are a width, not a probability.
The growth factors 0.55 and 1.33 turn the fitted growth 1.775 into 0.98 and 2.36 above 950 C. They were chosen from pinned refits of the first fit round (before the wall values were freed, so only indicative): with the growth above 600 C pinned to 1.0 the RMS rose from 4.04 to 4.60 C, pinned to 0.6 it was 5.15 C, to 0.25 it was 8.1 C and to 3.0 it was 7.4 C (the last three refits were stopped before they converged and sat on several bounds).
For comparison, a straight line through the three measured hold powers (0.88 kW at 118 C, about 5.0 kW at 720 C, 6.63 kW at 948 C) would reach about 1400 C; the brick conductivity grows with temperature, so a line is the optimistic end, which is why the nominal is far below it and the low bracket is not the nominal.
`xg950` (new, test code only, default 0 = off for every other plant) is the only structural addition: a factor on the growth of the two extra losses above 950 C. The first generation (variant 3) does not set it and its rows are byte identical.

## Replay of the autotune on the new nominal plant (step 3)

Default level, sensor on, kiln maximum 1355 C, real guard mode (`rows2/at_nom_3z_default.txt`, `KILN_TUBE_TL=1` timeline in the same run):

| | Log (firmware 5fed8ab) | Sim, new nominal | Difference |
|---|---|---|---|
| checkpoint hold | 5 h 19 min to 6 h 11 min (19143 to 22286 s) | 5 h 02 min to 6 h 02 min (18141 to 21731 s) | 17 min early, 9 min shorter |
| level 948.5 C reached | 8 h 40 min (31201 s) | 8 h 38 min (31073 s) | 2 min |
| dwell duties at the end, commanded, bottom / mid / top | 0.84 / 0.32 / 0.75 | 0.82 / 0.31 / 0.80 | mid -0.01, top +0.05 |
| end | DONE 14 h 41 min, `refused_not_soaked` x3, "dwell ended at the 4 h maximum without settling" | DONE 12 h 38 min, REFUSED x3 (`refused_dwell_none`), "the zones did not settle within 4 h of the hold at T_test: no dwell result" | same outcome, no gains; the sim never enters the dwell phase |
| first responses (raw) bottom / mid / top | not in the log | 221 / 137 / 187 s | |

At the cone 6 level the engine lowers the level to 981 to 982 C on every bracket (it judges 1222 C unreachable in the budget) and ends the same way; the one-zone variant (thermocouple mid) ends DONE with a relay-measured set (SKIPPED, Kp 0.0159, Ti 5070 s at the default level, 10 h 40 min; storable on request), so the one-zone kiln gets gains where the three-zone one does not.

## Short standard set (step 4), sensor on

`ownerkiln2_rows.py`, rows in `rows2/rows_summary2.txt`. Kiln maximum 1355 C, h10 profiles (cone 04 = profile 14, cone 6 = 15, cone 10 = 16), the real profile executor.
**The three-zone autotune returns no gains on any bracket**, so every firing uses FOREIGN gains: the relay autotune result of the stock `owner_real` nominal plant (variant 0), the harness's own good-gains source. The rows therefore isolate the plant, not the autotune. The cone error is in cones (negative = short).

| Plant (variant) | Cone 04 bottom / mid / top | Cone 6 bottom / mid / top | Cone 10 bottom / mid / top | Hottest sensor cone 04 / 6 / 10 (C) |
|---|---|---|---|---|
| old nominal (3), same gains | +0.09 / +0.24 / -0.12, 10 h 45 min | **FAULTED** guard 4 at 11 h 15 min: -1.20 / -0.77 / -1.84 | **FAULTED** guard 4 at 14 h 18 min: -8.55 / -7.99 / -9.30 | 1062 / 1195 / 1174 |
| new low (4) | -0.20 / -0.07 / -0.11, 10 h 09 min | -0.09 / +0.09 / -0.05, 11 h 01 min | -0.06 / +0.13 / -0.06, 17 h 30 min | 1061 / 1209 / 1259 |
| **new nom (4)** | -0.18 / -0.04 / -0.11, 10 h 10 min | -0.06 / +0.12 / -0.06, 12 h 56 min | -0.02 / +0.19 / -0.07, 31 h 53 min | 1061 / 1186 / 1204 |
| new high (4) | -0.13 / +0.01 / -0.07, 10 h 12 min | -0.04 / +0.15 / -0.07, 16 h 48 min | **unfinished**: -2.31 / -2.06 / -2.36 (the 48 h run limit) | 1061 / 1160 / 1162 |
| new asrun (4) | **FAULTED** guard 3 at 1 h 05 min (heat commanded off 3366 s but +60 C; probably a plant artefact of this bracket's bound values, not examined) | -0.04 / +0.13 / -0.06, 13 h 15 min | guard 3 at 55 min, same | - / 1183 / - |

Reading: a cone 6 firing "finishes" on the nominal plant although its hottest sensor reaches only 1184 C, because the h10 profile's last 60 C/h segment runs on until the heat work reaches cone 6; the longer the kiln lags, the longer the firing takes (11 h on the low plant, 17 h on the high one).
Cone 10 on the nominal plant is a 31 h 53 min firing on a 1202 C sensor: not a usable result, a real cone 10 is out of reach of this model of the kiln. The old plant's rows differ from the new ones mostly because the old plant stalls (guard 4).
One-zone variant (`--zones 1`, thermocouple mid): see above; its firings were not re-run.

## Highest temperature at full duty (what the zones can reach)

All three elements on from cold, 240 V, 60 s steps (`refit2/reach_table.txt`). The zones end within 6 C of each other (the mid zone is hottest).

| Bracket | Reach after 60 h bottom / mid / top | Rate 948 to 1000 / 1000 to 1100 / 1100 to 1150 C (C/min) |
|---|---|---|
| low | 1303 / 1306 / 1301 C | 1.53 / 1.18 / 0.85 (1150 to 1200: 0.62) |
| nom | 1202 / 1205 / 1199 C | 1.49 / 0.96 / 0.49 (never 1200 C on the hottest-zone minimum) |
| high | 1159 / 1163 / 1157 C | 1.44 / 0.79 / 0.19 |
| asrun | 1193 / 1197 / 1191 C | 1.49 / 0.94 / 0.46 |

The log's own full-duty climb (second climb, 600 to 948 C): 2.4 to 2.5 C/min at 600 to 700 C, 1.8 C/min at 750 to 850 C, 1.2 to 1.3 C/min at 850 to 940 C, measured (the mid zone was throttled in part of it).
**Above 954 C the figures are extrapolation.** The hold power of the log (6.6 kW at 948 C against 10.1 kW available) is the only fixed point.

## Replay gate `sim_ownerkiln2`

`sim_ownerkiln2.c` replays `data/ownerkiln/ownerkiln2_replay.csv` (30 s bins: delivered power, logged raw readings, the Python replay of the same input) through the C plant: it must match the Python replay within 1 C
(actual max 0.14 / 0.11 / 0.00 C), meet fixed limits against the log for each bracket (heating RMS at most 6 C, 6.5 C for as-run; worst error at most 20 C, cooling 12 C), keep the 30 h full-power reach of every bracket within 3 C of Python and inside its stated range, and keep the first generation's `xg950` off.
The first generation's gate `sim_ownerkiln` is unchanged and passes (71 checks). Refit from a run folder: see `data/ownerkiln/refit2/README.md`.

## Not done, uncertain, and which studies deserve a re-run

- **Cooling is not fitted** (about 4 minutes logged); **hx and hi sit on bounds**; the 600 to 800 C band is 4 to 9 C hot; the late arrival at 940 C. The residual shape (hot in the middle, cold at the end of the climb, hot in the dwell) suggests a temperature-dependent capacity or a second slow mass; not tried.
- The foreign gains in the firing rows are not the plant's own; the autotune on this plant has no gains to offer, so a firing on its own autotune result cannot be run (the old plant's `ATBOUND` what-if has no counterpart).
- The three-zone sim autotune ends without a dwell where the log's engine entered one: the settle phase of this tree's engine may differ from firmware 5fed8ab (probable, not verified).
- The as-run bracket is a worse fit with a plume share of 1.0 and `hi` of 3 on bounds; its cone 04 and cone 10 firings fault on guard 3. Do not read it as a prediction of the kiln.
- **Studies that used the old plant and should be re-run on variant 4:** `ATSETTLE_STUDY` (the new plant never settles within 4 h: the settle rule matters more than it looked), `ATC6_STUDY` and `C6SLOW_STUDY` (cone 6 reach: the old plant reached cone 6 on its nominal bracket, the new one only by heat work), `ATHEADROOM_*` and `ATHIGH_STUDY` (the 948 C hold now needs 0.82 / 0.31 / 0.80 duty),
  `LOWHOLD_*` and `LOWTEMP_FF_STUDY` (118 C hold: the new plant's 118 C hold error is -4.5 / -0.4 / -1.6 C), `G1QUICK_STUDY`, `G3NOISE_STUDY`, `CPHOLD_STUDY`, `G4FOLLOW_STUDY` (the old plant stalls and trips guard 4 on the cone 6 firing with foreign gains; the new one does not) and the rows of `OWNERKILN_MODEL.md` itself. Variant 3 stays selectable; nothing was re-run here.
- The noisy top reading (`KILN_TCNOISE_LEVEL`) is a separate switch and was not combined with this plant.
