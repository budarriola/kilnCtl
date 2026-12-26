# ownerkiln3: the owner's kiln refitted with its whole cooldown (OKREFIT3)

Host simulation only. No kiln, board or kiln address was touched; the only input is the logged run `logs/kiln_runs/autotune_2026-12-25/` (read-only, copied once), now including the 5.9 h cooldown to 290 C that `OWNERKILN2_MODEL.md` did not have. Every statement is a sim prediction or a fit to that log, none is verified on the kiln. The plant is test code (`sim_plant.c`, `sim_kiln_presets.c`), nothing ships. `ownerkiln2` (variant 4) is unchanged; the new plant is variant 5 (`SIM_OWNER_REAL_OWNERKILN3`, `RX_VARIANT=5`, `KILN_OWNERREAL_VARIANTS=5`, preset `ownerkiln3[_low|_nom|_high]`).

## The answer first

- **The slow part of the old plant was wrong, not the engine.** The cooldown shows a kiln that stores about 110 kJ/K in total and loses it with a time constant of 4.2 h (900 C) rising to 5.4 h (300 C): every brick-wall mass the old plant carried (about 50 kJ/K in the slabs, 150 kJ/K in all) is too much. The old plant, which fitted the climb and hold to 4 C, is 45 to 62 C too hot in the first part of the cooldown and 85 to 111 C too hot at 300 C. The new fit puts no mass in the wall at all (density multiplier on its lower bound), 42 kJ/K in the internal mass, 54 kJ/K in the three hot-face nodes and a 11 kJ/K store with a 28 min time constant (total about 107 kJ/K at 600 C).
- **Fit on the whole run** (30 s bins, 2474 bins, climb + hold + cooldown): RMS 4.4 / 2.8 / 4.4 C bottom / mid / top (worst 10.7 / 8.3 / 13.3 C). Fitted without the cooldown below 500 C and without a climb piece (held out): the climb piece is predicted within 2.2 / 3.8 / 3.2 C RMS, the cooldown below 500 C within 3.8 C for the bottom but **15.3 / 14.4 C too cold for the middle and top zone** (worst 18 / 20 C): the held-out tail is not predicted, it needed the data. The installed plant is the all-bins fit.
- **The middle zone creeps less, but it does not match.** In the engine's autotune hold the sim middle duty falls by 6 to 15 percent per 2 h at 60 to 180 min (old plant 14 to 32, mostly 15 to 19); the decoded log falls fast in the first 2 h (0.408 at 60 min to 0.353 at 120 min) and then stays at 0.34 to 0.36. The new plant's middle duty is also **too low** (0.25 to 0.29 against 0.33 to 0.41).
- **Effective power** (free scale per zone, rest fixed): 1.003 / 0.998 / 0.998, so the logged current x 240 V is consistent with the plant: 3582 / 3504 / 3243 W at 20 C, that is 99.5 / 97.3 / 90.1 percent of the 3600 W nominal. The scale and the heat capacity are not independent; the cooldown gives the capacity, so this is a consistency check, not a power measurement.
- **Above 951 C everything is still extrapolation**, and the new plant is slower there: 1000 / 1100 / 1150 C after 4.8 / 6.4 / 8.0 h at full power (old 5.0 / 6.8 / 8.5), 30 h reach 1206 / 1214 / 1194 C. A cone 10 firing faults on guard 4 (drift) after 17 h on a plant that cannot follow the ramp above 1150 C; the old plant needed 33 h to finish it at 1202 C.

## Target series (step 1)

From `readings.csv` (10.8 s polls, 6938 rows, 0 to 74224 s after the logger start; no time of day is kept), the same reconstruction as `OWNERKILN2_MODEL.md` (`refit2/prep_data.py`): per 30 s bin the mean of the raw thermocouple reading (bottom = MAX31856 channel 1, middle = the safety processor's thermocouple, top = channel 2; C) and the delivered power per zone (relay state rebuilt from the polls x measured zone current x 240 V, W; relay match 97.9 / 96.3 / 97.2 percent after the CT correction). 2474 bins, **no empty bin** in any channel.

| Phase | Time (s) | What |
|---|---|---|
| climb | 0 to 31200 | 23 C to 948 C, candle and checkpoint hold at 720 C (20400 to 21600 s) included |
| hold | 31200 to 52922 | dwell at 948.5 C; heater duty per zone from the decoded series: bottom 0.81 to 0.85, middle 0.39 falling to 0.32, top 0.78 to 0.82 (30 min means) |
| cooldown | 52922 to 74224 (5.9 h) | all relays off, 951 C to 291 / 291 / 258 C (mid / top / bottom): -3.4 C/min at 890 C, -2.4 at 700, -1.9 at 550, -1.3 at 400, -0.85 at 300; (T - 23) / rate = 4.2 h at 900 C rising to 5.4 h at 300 C |

Excluded: everything after the controller was switched off (the logger's later rows are poll errors in `events.log`, not in `readings.csv`); the top reading's steps of 5 to 8 C when its own heater switches (counted only beyond a 6 C dead band while heating, from 31500 s to the stop; the cooldown has none); nothing else. The bottom thermocouple ends 33 C below the other two (12 C below the middle already 1000 s after the stop); the plant has to produce that.
A heat balance on the cooldown alone (loss at 900 C 6.4 kW from the hold) gives a lumped capacity of 113 to 125 kJ/K, and the same number follows from the climb at 700 C (2.4 C/min with 9.5 kW and 5 kW of loss).

## What was fitted (step 2)

Structure of `model2.py` (hot face, internal mass, 8-node wall, floor and lid slab, exchange, plume, infiltration, top opening, two-stage tube) **plus one optional node per zone**: a slow store (`cs` J/K split by the zones' mass shares, linked to the internal mass with time constant `taus`); the thermocouple lag, tube, offsets (-1.07 / +1.76 C) and the 240 V assumption are kept. Seventeen values were free (the 15 of ownerkiln2 without the two offsets, plus `cs`, `taus`); `kscale` and `gleak` of the Python model are not in the C plant and were pinned (1, 0). The split of the heat in the hold needed one more residual: **a replay of the logged power cannot see how the zones share the power** (they are coupled), so six numbers (the closed loop PI duty of each zone at the logged hold readings, two windows) were fitted against the decoded duty (`refit3/fit3.py`).

| Value | Old (ownerkiln2) | New (nominal) | Note |
|---|---|---|---|
| internal mass M at 600 C | 94.7 kJ/K | 42.3 kJ/K | |
| slow store / time constant | none | 11.1 kJ/K / 1708 s | the sum of all capacities is fixed by the data, this split is not (793 to 1708 s, 8.9 to 11.1 kJ/K over the fits) |
| hot face capacity per zone | 3.2 kJ/K | 17.9 kJ/K | |
| wall (side, floor, lid) density multiplier | 0.646 (about 50 kJ/K) | **0.005 (none)** | on its lower bound: no wall mass is wanted |
| wall thickness | 73.6 mm | 67.2 mm | |
| brick conductivity growth above 600 C `hi` | 0.05 (lower bound) | 5.21 (bound 6) | the wall loss grows with temperature, the infiltration and opening losses do not (`xgrow` 1.77 to 0.25) |
| floor / lid conductivity multiplier | 0.595 / 1.01 | 0.377 / 3.17 | the lid and the hot ends carry more of the loss, the side wall of the middle zone less than the log wants |
| convective / radiative zone exchange | 80 (bound) / 2.13 | 77 / 0.25 | the exchange is much weaker, so the zones can share the heat unevenly |
| bottom share of M | 0.410 | 0.268 | |
| plume share beta0 | 0.425 | 1.0 (bound) | weak at hold temperature (0.024 x beta0) |
| infiltration / top opening | 1.92 W/K / 0.0065 m2 | 2.60 W/K / 0.0042 m2 | |
| tube capacity term | 7207 | 3632 | effective |
| ambient and start | 23.2 C | 23.2 C | |

**Identifiability** (`rows3/fit_runs.txt`): six fits from different starts (with and without the slow store, with and without the held-out parts and the duty residual) end at the same total capacity, wall density at the bound, `hi` 2.6 to 5.2, `lid_k` 2.7 to 3.3, `mdot` 2.5 to 2.7, `xgrow` 0.23 to 0.35, but **`hx` (68 to 160), `Fx` (0 to 0.47), `msb` (0.26 to 0.31), `cs` (8.9 to 11.1 kJ/K) and `taus` (300 to 1708 s) are not determined**, and `rho_s`, `beta0` sit on bounds. Without the slow store the all-bins fit is 4.43 C against 3.95 C. A profile over `cs` and `taus` with the rest fixed shows only that the capacity sum is sharp (1 kJ/K more moves the RMS by about 1 C) and the time constant is not.
Tried on the way: the old structure with its old bounds and the cooldown in the fit ended at 12.7 C RMS (hx, beta0, offsets, rho_s on bounds); with wider bounds and the conductivity scale and a leak (not in the C plant) 4.25 C (kscale 1.07, leak 0.65 W/K); both pinned and continued 4.07 C, then the slow store and the duty residual (above).

## Fit quality, old against new against the log (step 3)

RMS / mean / worst (C) of model minus the logged raw reading, 30 s bins, per zone bottom / mid / top; top zone with the 6 C dead band while heating. Source: `refit3/rows3/eval_*.txt`.

| Phase | ownerkiln2 (old) | ownerkiln3, all-bins fit (installed) | ownerkiln3, fit WITHOUT the held-out parts |
|---|---|---|---|
| climb to 32400 s (without the held-out piece) | 4.8 / 3.7 / 4.0, worst 11.3 / 8.6 / 8.7 | 5.9 / 2.0 / 4.4, worst 10.7 / 4.5 / 9.2 | 3.9 / 2.3 / 3.7 |
| hold 32400 s to the stop | 1.5 / 3.0 / 1.2, worst 3.5 / 7.1 / 6.9 | 1.7 / 1.3 / 1.0, worst 4.2 / 3.5 / 5.3 | 1.6 / 1.5 / 1.0 |
| cooldown, readings at or above 500 C | **61.6 / 44.8 / 50.2**, worst 96 / 72 / 76 | 4.3 / 2.7 / 8.2, worst 9.2 / 4.6 / 13.3 (top +6 C hot on average) | 3.9 / 3.7 / 5.1 |
| cooldown below 500 C, **held out** in the last column | **111 / 85 / 86**, worst 116 / 90 / 89 | 4.6 / 5.6 / 4.2, worst 6.0 / 8.3 / 7.9 | **3.8 / 15.3 / 14.4, worst 4.4 / 18.4 / 19.9 (model too cold)** |
| climb piece 22000 to 28000 s, **held out** in the last column | 8.8 / 6.5 / 7.3 | 2.0 / 2.9 / 2.4 | 2.2 / 3.8 / 3.2, worst 3.4 / 5.8 / 5.6 |
| all bins | 48.6 / 36.9 / 38.0 | **4.4 / 2.8 / 4.4**, worst 10.7 / 8.3 / 13.3 | |

Where it does not fit: the first 300 C of the climb (bottom 5 to 8 C cold, top 4 C), the 300 to 600 C band of the top and bottom zone (4 to 7 C hot), the top zone in the first half of the cooldown (6 C hot), and the **whole tail below 500 C when it is not in the fit** (middle and top 15 C cold, the bottom is right: the zone split at the end, 33 C bottom against the others, is only produced when the data are in the fit). The old plant's climb and hold were as good (4 C); what it lacked is the cooldown.

**Hold duty** (closed loop PI at the logged hold readings, windows 38000 to 43000 and 47000 to 52000 s; the C plant gives the same numbers as Python):

| | bottom | middle | top |
|---|---|---|---|
| decoded log, window 1 / 2 | 0.841 / 0.837 | 0.357 / 0.327 | 0.805 / 0.805 |
| ownerkiln3 | 0.866 / 0.866 | **0.248 / 0.248** | 0.873 / 0.873 |
| ownerkiln2 (engine runs of `ATPLAN_SOAK_STUDY.md`) | about 0.8 | 0.46 falling to 0.37 | about 0.8 |

The middle duty is 0.08 to 0.11 low however the weight of the duty residual is raised (x10 moved it from 0.222 to 0.235): the structure cannot move wall loss between zones without losing the climb. The old plant's closed loop is not comparable (its exchange of 230 W/K between neighbours saturates a PI to the readings: bottom 1.0, middle 0).

**Creep of the middle zone**, last-60-min trend of the duty per 2 h, percent, minutes after the dwell clock started (the sim: this tree's engine, autotune at explicit 981 C, nominal; `rows3/results3.json`):

| min | 60 | 90 | 120 | 150 | 180 | 210 | 240 |
|---|---|---|---|---|---|---|---|
| decoded log (dwell from 31201 s; windows of about 100 samples, noise about +-15) | -46.7 | -29.9 | -2.8 | +6.5 | +2.8 | -22.8 | -12.2 |
| ownerkiln3 nominal | -14.6 | -6.3 | -11.2 | -11.0 | -7.4 | | |
| ownerkiln3 stated 1222 C (lowered to 985) | -12.4 | -9.2 | -9.6 | -10.4 | -5.4 | | |
| ownerkiln2 (ATPLAN_SOAK, other engine: ATDWELL-A, band hook; explicit / planned) | -31.9 | -18.9 | -14.0 | | | | planned -17 to -19 at every check 90 to 240 |

So the old plant's -17 percent per 2 h at 90 to 240 min becomes about -6 to -11 on the new plant, still falling at 3 h where the log has settled after 2 h. Not fitted away: the sim keeps a slow approach to equilibrium after the climb that the real kiln does not show after the first 2 h.

## Reach and brackets

The three brackets scale the growth of the infiltration and opening losses above 950 C by 0.55 / 1 / 1.33 as in ownerkiln2 (no as-run bracket). Because the fitted growth is only 0.25 they hardly differ: full power for 30 h reaches 1216 / 1223 / 1203 (low), **1206 / 1214 / 1194 (nom)**, 1200 / 1208 / 1188 C (high); hours to 1000 / 1100 / 1150 C at full power 4.8 / 6.4 / 8.0 (nominal). The real uncertainty above 951 C is larger than the bracket: the wall loss with `hi` 5.2 is a second unknown there. Rate at full power 600 to 700 C 3.2 C/min against the log's 2.4 to 2.5 (the log was at about 94 percent of full power, and the plant is quicker than a straight scaling of that).

## Replay gate (step 4)

`ok3_gate()` at the end of `sim_ownerkiln2.c` (same executable, `build_host_tests.ps1 -Only '^sim_ownerkiln2 '`, about 1 s): `data/ownerkiln/ownerkiln3_replay.csv` (60 s decimation of the target series: delivered power, raw readings, the Python replay; 1237 bins, no time of day, no names) is replayed through the C plant of every bracket. Checks: C against Python within 1 C every bin (actual 0.14 / 0.11 / 0.01 C); fixed limits against the log per phase (`sim_ownerkiln3_abs.inc`: heating RMS 5.5 and worst 13 C, cooldown at or above 500 C RMS 9.5 and worst 18, below 500 C RMS 7.5 and worst 11), the hold duty split (bottom and top within 0.10, middle within 0.14 of the log), the middle zone's creep at most 3 percent per 2 h between the two windows, the order of the brackets' reach and the nominal reach inside 1150 to 1250 C, the older generations without slow store, the preset names. The sha256 of the sources are in `data/ownerkiln/refit3/sources.sha256` (the run folder's files as read; the repository files are hashed in their LF blob form). Negative test with `tools/negtest.ps1` (8 mutations, all CAUGHT, baseline passed): the slow store link removed, the high bracket returning the nominal set, a corrupted Python column in the replay file, the restored wall mass, and the four limits (heating RMS, tail worst error, mid hold duty, creep) tightened below their measured values. The first and second generation gates pass unchanged (`sim_ownerkiln`, `sim_ownerkiln2` heating / cooling checks).

## The three results repeated on ownerkiln3 (step 5)

This tree's engine, kiln maximum 1355 C, sensor on, real guard mode, `refit3/run3.py`, rows in `rows3/`. **The autotune engine of this tree is not the engine of `ATPLAN_SOAK_STUDY.md`** (that study added the ATDWELL-A second chance and a 3.0 C band hook as patch text, not applied here), so ownerkiln2 was rerun with the same engine for the comparison.

| Result | ownerkiln2 (variant 4), this engine | ownerkiln3 nominal | low / high |
|---|---|---|---|
| Cone 6 firing, LOGTUNE2 gains `L`, final cone bottom / mid / top | 13 h 56, -0.06 / +0.11 / -0.07, 0 trips | **18 h 03, -0.26 / +0.18 / -0.84**, hottest 1183 / 1190 / 1173 C, 0 trips | 17 h 47, -0.23 / +0.15 / -0.82; 18 h 23, -0.27 / +0.20 / -0.84 |
| Cone 10 firing, same gains | finished, 32 h 58, -0.02 / +0.19 / -0.07, hottest 1202 C | **faulted** guard 4 (drift) at 17 h 29, -7.9 / -7.4 / -8.7 (aborted), hottest 1159 / 1165 / 1150 C | faulted 17 h 02 and 17 h 51 |
| Autotune at 981 C, does the hold accept its result? | no dwell result: the zones did not settle in 4 h, 12 h 52 | **no**: settle 3.9 h (32343 to 46361 s), dwell started at 12.9 h, 16 h whole-run limit reached 3.1 h into it, `refused_not_soaked` x3 | low: **accepted** (14 h 57, measured on the last 60 min, "stationary, u inf converged", K / Kp 0.0184 / 3102 s, 0.0074 / 11645, 0.0197 / 3229; middle trend -8.8 at 120 min); high: no dwell result, 12 h 59 |
| Autotune stated cone 6 (1222.2 C) | lowered to 982 C, no dwell result 13 h 06 | lowered to 985 C (HR_FIRED), dwell at 13.0 h, not soaked at the 16 h limit, x3 refused | same, 16 h limit |
| Middle zone creep at 60 to 180 min | see above | -15 to -6 | -15 to -7, -11 to -6 |

The cone 6 error of the top zone (-0.84) is new: the top zone loses more (duty 0.92 against the log's 0.80) and the L gains were worked out for the old plant. The new plant does what the real run did and the old one could not: it enters the dwell after a settle (real log about 2 h, sim 3.9 h).

**Statements that change.** `ATPLAN_SOAK_STUDY.md`: (1) "the sim middle zone creeps -15 to -19 percent per 2 h at every level" becomes -6 to -15 up to 180 min on the plant fitted to the whole cooldown, so about half of it was the old plant's slow wall; the open question "the plant, not the engine" is answered for half of it. (2) "the explicit 981 C run's 90 min stop accepts a creeping zone" could not be repeated: on this engine ownerkiln2 gives no dwell at all, ownerkiln3 nominal does not accept, the low bracket accepts on the stationary last hour with a middle trend of -8.8; the statement holds only where the run is accepted. (3) the stated and the explicit run now reach their dwell only at 12.5 to 13 h (ownerkiln2 here: no dwell at all; the log's dwell clock started 8.7 h after the start of the run) and end at the 16 h limit not soaked. `OWNERKILN2_MODEL.md`: "cooling is not fitted" is now fitted (that text stays true for ownerkiln2); "all three zones finish cone 6 within 0.12 cone" is false on ownerkiln3 (top -0.84, 18 h); "cone 10 finishes after 32 h on a 1202 C sensor" becomes a guard 4 fault at 17 h on 1160 C; "the bottom zone lags" does not appear and the top zone lags now; "this kiln probably tops out near 1200 C" stays (1206 to 1214 C, nominal).
**Older studies to repeat first on variant 5** (in this order): `ATSETTLE_STUDY` (settle length 3.9 h against the log's 2 h), `ATPLAN_SOAK_STUDY` (with its patched engine), `ATC6_STUDY` and `C6SLOW_STUDY` (cone 6 now 18 h with a short top), `LOGTUNE2_STUDY` (gains that fit the old plant), then `ATHIGH_STUDY`, `ATHEADROOM_*`, `C10WEAK_STUDY`; the low-temperature studies (`LOWHOLD_*`, `LOWTEMP_FF_STUDY`) because the first 300 C of the climb is 5 to 8 C cold.

## Not done, uncertain

- The middle zone's hold duty (0.25 against 0.33 to 0.36) and the length of its creep are not matched; `hx`, `Fx`, `msb`, the slow store split are not determined; `rho_s`, `beta0` and `hi` sit on or near bounds. A reason for the middle zone's higher wall loss in the real kiln (door, sight hole, element placement) is not in the structure.
- The held-out tail (below 500 C) is predicted 15 C cold for the middle and top zone by a fit without it; the installed plant has it in the fit, so the tail check is in-sample.
- The decimation to 60 s bins is for the C gate; the numbers above are 30 s fits. Repeats were not run with the witness, noise or one-zone variants, and only with the nominal engine gains `L`, not the plant's own autotune (which ends without gains or flagged).
- Everything above 951 C, and the 240 V assumption, are not data.
