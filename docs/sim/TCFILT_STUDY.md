# TCFILT: can a low-pass filter on the temperature reading help control and safety?

Study of 2026-12-26, measurement only. No shipped code changes. No kiln contact: `logs/kiln_runs/autotune_2026-12-25/poll.jsonl` was only read (the columns used are copied to `data/tcfilt/real_top_hold.csv`, no address or credentials). Everything marked **measured** comes from that log of the owner's kiln; everything marked **simulated** comes from the host sims (ownerkiln plant, `sim_at_e3q` presets) with the disturbance model of `TCNOISE_STUDY.md` (the two-level raw offset of the cphold branch, commit 206871e3d).

## The answer in plain words

**Update 2026-12-26 (section 5): the build was tried with raw guards and only the PID input filtered, and it is NOT SHIPPED: no improvement of the cone error or of the duty the heater gets (the 60 s window latch removes what the filter smooths), one new trip, faults detected 40 s to 2 min later. Guard 1 with 60 s means (section 6): does not remove the false trips. The sections below are the earlier study with the guards filtered too.**

1. **For the control input, a small low-pass is worth it on a zone whose reading follows its own heater.** On the real top reading a 20 s low-pass cuts the noise the PID sees by 62 % (measured data replayed through a port of the lag correction: 2.33 C spread to 0.88 C; the tube lag correction alone turns the raw 1.0 C into 2.3 C) and costs 0.5 C of lateness on a 75 C/h climb (0.04 to 0.1 cone in the simulated firings). In the simulated autotune it turns a result that cannot be saved into one that can (one-zone kiln, decaying disturbance: 0 of 5 saveable without a filter, 5 of 5 with 10, 20 or 30 s; three zones: 4 of 5 without, 5 of 5 with 20 s). It cannot remove the average offset a constant step leaves, and at constant 15 C steps nothing rescues the autotune.
2. **How big: 0.1 times the measured dead time, never above one third of the heater window, never above 30 s.** The owner kiln (dead time about 200 s, window 60 s) gets 20 s. The small fast presets of `sim_at_e3q` (dead time 112 to 136 s) get 11 to 14 s: there 20 s (0.16 of the dead time) wrongly refuses 2 of 6 clean and 4 of 6 disturbed autotunes ("element weak or dead, or too slow"), 10 s does not. 30 s (0.15) already degrades the three-zone autotune. Off when the dead time is unknown or the result is under 5 s.
3. **For the safety side: no.** Filtering the guards would not prevent any false trip that can really happen: no guard fired in the 12.5 h of real data, and at 30 C offsets (twice the real worst) none of the ESP guards tripped on the raw reading in the simulated firing at any margin down to 11 C. A filter in front of the guards created false trips: 10 false "reading unchanged" trips in the three-zone cone 6 firings that ran, and a false "wrong direction" trip from a 60 s average at 30 C. It delays the frozen-reading trip by 15 to 155 s (measured in the sim) and any over-temperature trip by filter time times rate of rise (arithmetic). Guards and the Pico stay on the raw reading; where a false trip is plausible (guard 1 inside the autotune at large constant offsets, an over-temperature check within about 20 C of its limit) the remedy is persistence or margin, not smoothing.
4. **Before or after the lag correction does not matter for noise or lateness** (both are linear: measured replay, section 2.1). The difference: in front of it the correction's "jump above 10 C" reset never fires (4 resets in the 34 min after the box was opened, 0 with the filter in front, still 4 with it behind). Put it in front.
5. **A weaker lag correction during a hold** (factor from 1 on a ramp down to 0.25 in a hold, taken from the difference of two slow low-passes so it never steps) cuts the replayed noise a further 35 to 40 %, but changed no closed-loop cone result and on its own made the simulated autotune worse (more guard trips, fewer saveable results), because the lead is also what the guards add to the raw reading. Not recommended.

## 1. What was measured on the real kiln

`data/tcfilt/real_stats.txt` (`real_stats.py` on `extract_real.py`'s output; rows 10.5 s apart, local time is UTC minus 8):

| item (measured) | value |
|---|---|
| top raw reading (channel 2), hold 00:00 to 01:30 local, spread about its 15 min median | sd 1.01 C, peak to peak 5.6, largest 4.8 (bottom channel sd 0.16, middle 0.21) |
| raw step at the top heater's edges in that hold (10 s rows) | closing +1.7 median (0.7 to 4.6), opening -2.2 median (-5.4 to +0.2) |
| top reading relative to its trend, heater on / off | +0.12 / -1.97 C |
| 01:40 to 02:13 local (box open) | sd 1.85, steps up to +15.4 and -15.5, cold junctions 44.7 to 36.7 C, bottom and middle sd still 0.2 |
| relay edges per hour of the top zone | 120 (hold), 114 (box open) |
| no trip, fault or guard line | events.log has none; `safety_tripped` false in every row |
| port of `tc_lag_comp` against the log's own `tc_lag_corr_c` (top zone) | correction sd 1.42 in the log, 1.61 in the replay (`validate_port.txt`; sample correlation only 0.24 because the replay holds each 10 s row) |

The first replay's raw spread of 1.00 C is confirmed (1.01). The 10 s rows cannot show edges inside one row: the replay is a model of the disturbance, not the 1 Hz reading.

## 2. Part A: control input

### 2.1 Size, placement, lateness (measured data, port of the real lag correction; `data/tcfilt/replay_filters_tau60.txt`)

PV = what the PID sees (reading, filter, lag correction with the configured 60 s tube, effective 28 s at 950 C). Spread = sd of PV about its own centred 15 min mean. Lateness = PV minus the true kiln temperature on a clean 75 C/h ramp.

| filter | place | PV spread, hold (C) | PV spread, box open (C) | predicted duty sd (Kp 0.0182) | lateness at 950 C (C) | lag-comp resets, box window |
|---|---|---|---|---|---|---|
| none | - | 2.33 | 2.36 | 0.042 | -0.06 | 4 |
| low-pass 10 s | before | 1.38 | 1.43 | 0.025 | -0.26 | 0 |
| low-pass 10 s | after | 1.38 | 1.42 | 0.025 | -0.26 | 4 |
| low-pass 20 s | before | 0.88 | 0.92 | 0.016 | -0.47 | 0 |
| low-pass 20 s | after | 0.88 | 0.91 | 0.016 | -0.47 | 4 |
| low-pass 30 s | before | 0.65 | 0.67 | 0.012 | -0.68 | 0 |
| low-pass 60 s | before | 0.36 | 0.38 | 0.007 | -1.30 | 0 |
| moving average 30 s | before | 1.18 | 1.23 | 0.021 | -0.36 | 0 |
| moving average 60 s (one heater window) | before | 0.43 | 0.44 | 0.008 | -0.68 | 0 |
| median 7 s / 15 s | before | 2.32 / 2.32 | 2.36 / 2.36 | 0.042 | -0.12 / -0.21 | 4 |
| low-pass 20 s + weaker lead in a hold | before | 0.55 | 0.69 | 0.010 | -0.47 | 0 |

The first replay's lateness figures are checked: a first-order filter is late by T times the rate (0.021 C/s at 75 C/h): 10 s 0.21, 20 s 0.42, 30 s 0.62, 60 s 1.25 (here 1.30), the 60 s average 0.62 (here 0.68). A median does nothing against a two-level offset (the heater is on or off for longer than the window).

### 2.2 Closed loop (simulated)

Method: `data/tcfilt/tcfilt_matrix.py` (results `results_1z.jsonl`, `results_3z.jsonl`, tables `summary_tables.md`, hooks `prototype_hooks.patch.txt`). One configuration = autotune at the cone 6 level (tube study, real guard mode, current sensors on) then three h10 firings (cone 04, 6, 10) through the real profile executor with that autotune's gains. The filter sits on the plant reading before the lag correction, so the executor, the guards and the autotune see the same signal (a limit: the guards are filtered too; Part B separates that). Disturbance on the zone that cycles (one-zone plant: its only zone; three zones: the middle zone): `decay` = raw offset 8 C falling to 1.5 C over 2 h from 940 C (the owner's description), `c8` = constant 8 C, `c15` = constant 15 C (the box-open episode), each while that zone's own relay is closed. Seeds 77, 5, 9, 13, 21 for every disturbed row; the clean row is deterministic. `+h` = weaker lead in a hold. Plants: ownerkiln one zone (large, one thermocouple) and ownerkiln three zones. Small presets: section 2.4.

Read first: (a) the clean one-zone cone 10 error is +1.14 and the three-zone cone 10 is -7.6 (the profile is out of reach of that plant) in the sim itself, same with and without a filter, so cone 10 is judged relative to the clean row on one zone and not at all on three; (b) the clean one-zone cone 6 error is +0.34, so the plus or minus 0.35 target is judged as the change against the clean row; (c) "saveable" = the result the firmware lets the owner save (on request or automatic).

One-zone plant, means over 5 seeds, cone error of the thermocouple's section:

| disturbance | filter | autotune saveable (of 5) | autotune guard trips (of 5) | K | dead time s | cone 04 | cone 6 | cone 10 | hold rms C | duty sd | relay edges/h |
|---|---|---|---|---|---|---|---|---|---|---|---|
| none (1 run) | none | 1 of 1 | 0 | 1403 | 198 | +0.08 | +0.34 | +1.14 | 0.40 | 0.054 | 58 |
| none | low-pass 20 | 1 of 1 | 0 | 1403 | 203 | +0.11 | +0.38 | +1.15 | 0.44 | 0.058 | 58 |
| decay | none | **0** | 0 | 1410 | 198 | +0.01 | +0.21 | +0.97 | 0.24 | 0.052 | 57 |
| decay | low-pass 10 | 5 | 0 | 1406 | 201 | +0.01 | +0.27 | +1.01 | 0.35 | 0.054 | 58 |
| decay | low-pass 20 | 5 | 0 | 1405 | 203 | +0.02 | +0.27 | +1.02 | 0.37 | 0.054 | 58 |
| decay | low-pass 30 | 5 | 0 | 1405 | 204 | +0.01 | +0.27 | +1.02 | 0.39 | 0.055 | 58 |
| decay | moving average 60 | 5 | 0 | 1409 | 204 | +0.01 | +0.27 | +1.03 | 0.43 | 0.057 | 58 |
| decay | none + weaker lead | 0 | 2 | 1403 | 199 | +0.01 | +0.20 | +0.99 | 0.24 | 0.052 | 57 |
| c8 | none | 1 | 4 | 1379 | 198 | -0.13 | -0.26 | +0.25 | 0.12 | 0.047 | 55 |
| c8 | low-pass 10 | 1 | 3 | 1422 | 201 | -0.17 | -0.39 | +0.16 | 0.19 | 0.049 | 57 |
| c8 | low-pass 20 | 3 | 1 | 1428 | 203 | -0.23 | -0.31 | +0.34 | 0.27 | 0.051 | 58 |
| c8 | low-pass 30 | 4 | 0 | 1425 | 204 | -0.24 | -0.31 | +0.31 | 0.27 | 0.047 | 58 |
| c8 | moving average 60 | 2 | 0 | 1425 | 177 | -0.22 | -0.28 | +0.37 | 0.23 | 0.040 | 57 |
| c15 | none | 0 | 5 | no result | | | | | | | |
| c15 | low-pass 10 / 20 / 30 / MA 60 | 1 / 0 / 0 / 0 | 4 / 4 / 5 / 5 | only low-pass 10 and 20 reached a firing: cone 6 -0.76 / -0.80 | | | | | | | |

Reading: the disturbance alone moves the cone 6 result by -0.13 to -0.6 cone depending on the mean offset it leaves (constant 8: -0.6 against the clean row), a 20 to 30 s filter changes the cone result by 0.04 to 0.07 cone against the unfiltered row at the real (`decay`) size and brings the autotune from 0 of 5 saveable to 5 of 5. Hold rms, duty sd and relay edges per hour are not made better in this plant (its simulated duty sd is already 0.05; the sim has no heater-edge reading on the on-level at cone 6 hold except the disturbance itself); edges per hour stay 55 to 58. At constant 15 C nothing works: guard 1 ends nearly every autotune with or without a filter (cone 6 firing error -0.8 where one was reached; over-fire and under-fire are both outside 0.35 there).

Three-zone plant (middle zone disturbed), cone 04 and 6 only, 5 seeds per row:

| disturbance | filter | autotune saveable (of 5) | AT trips | dead time s | cone 04 | cone 6 | duty sd | relay edges/h | firings stopped by a false trip |
|---|---|---|---|---|---|---|---|---|---|
| none (1 run) | none / lp10 / lp20 | 1 / 1 / 1 | 0 | 214 | +0.10 / +0.12 / +0.11 | +0.03 / +0.10 / +0.20 | 0.198 / 0.140 / 0.193 | 117 | 0 |
| none | lp30 / MA 60 | 0 / 0 | 0 / 1 | - | - | - | - | - | - |
| decay | none | 4 | 0 | 214 | +0.07 | -0.01 | 0.135 | 115 | 0 |
| decay | low-pass 10 | 4 | 0 | 214 | +0.10 | +0.07 | 0.082 | 117 | 0 |
| decay | low-pass 20 | **5** | 0 | 215 | +0.10 | +0.07 | 0.081 | 117 | 0 |
| decay | low-pass 30 | 2 | 1 | 217 | +0.08 | +0.07 | 0.098 | 117 | 0 |
| decay | MA 60 | 0 | 5 | - | - | - | - | - | - |
| c8 | none | **0** | 0 | no result | | | | | |
| c8 | low-pass 10 | 2 | 0 | 214 | +0.04 | -0.21 | 0.045 | 116 | 0 |
| c8 | low-pass 20 | 4 | 0 | 215 | +0.01 | (-3.30) | 0.039 | 118 | **3 of 4: false "frozen reading" trip** |
| c8 | low-pass 30 | 1 | 3 | 217 | +0.02 | (-4.68) | 0.031 | 120 | 1 of 1 |
| c8 | MA 60 | 0 | 5 | - | - | - | - | - | - |
| c15 | all but low-pass 20 + weaker lead | 0 | 0 to 5 | no result | | | | | |
| c15 | low-pass 20 + weaker lead | 4 | 0 | 215 | -0.04 | -0.36 | 0.020 | 116 | 0 |

Cone errors in brackets belong to firings that a false trip stopped early: not a control result. Reading: the filter halves the PID duty sd (0.135 to 0.081 at the real decaying size) and the 20 s filter is the only row where all five autotunes are saveable with no trips. The 60 s moving average ends the three-zone autotune by a guard in every disturbed seed and in the clean one.

### 2.3 Weaker lead in a hold, and how the hold is detected

Detection without a step: the slow rate is (low-pass 60 s minus low-pass 300 s) of the measured reading, divided by 240 s (a ramp of v gives the two a difference of 240 v); the lead factor is `0.25 + 0.75 x |rate| / (0.5 C/min)`, limited to 1 and smoothed with a 120 s low-pass. It is continuous; at the start of a run the factor is 1. Replay on the real data: noise 0.88 to 0.55 C with a 20 s filter, 2.33 to 1.42 without. In the closed loop it changed no cone result and on its own was worse (one-zone `decay`: 2 of 5 autotunes ended by a guard; three-zone `decay`: 0 of 5 saveable against 4 of 5; `c8` firings with false trips as with a filter). Not recommended.

### 2.4 Small fast presets (`sim_at_e3q`, preset `small_tau15`, 3 seeds, two slots each; `data/tcfilt/e3q_small_tau15.txt`)

Dead time of these presets: 112 to 136 s (the "E3p truth" lines in the e3q output), so the rule gives 11 to 14 s. Clean: no filter 6 of 6 normal results; low-pass 10 s 6 of 6; **low-pass 20 s refuses 2 of 6 early** ("element weak or dead, or too slow for the 16 h limit"). With a constant 8 C offset from 100 C: no filter 6 of 6 normal (this preset's autotune is not disturbed), low-pass 10 s 6 of 6 (2 take the dwell route instead of the quick result), low-pass 20 s refuses 4 of 6. So the filter must scale with the dead time. Firing rows of the small presets were not run (`KILN_E3Q_FIRE=0`); big and size presets not run.

### 2.5 The rule

`T_f = 0.10 x L_measured`, at most `W_heater / 3`, at most 30 s, off below 5 s, on only for a zone whose disturbance detector (`tc_noise_detect`) has latched. The numbers: owner kiln L 198 to 215 s, W 60 s gives 20 s, which gave 5 of 5 saveable at the decaying size on both plants and the best row on three zones; 30 s (0.15 L) degraded the three-zone autotune (2 of 5 saveable, 1 trip) and the false frozen trips; the small presets (L about 125 s): 10 s works, 20 s (0.16 L) refuses 2 to 4 of 6. Between 0.10 and 0.15 of the dead time the filter begins to cost more than it gives. The rule does not use kiln size.

## 3. Part B: safety

Rules held in every verdict: an over-temperature check is never later than today; open, short and range faults of the thermocouple act on raw data; a filter never hides a dead or frozen sensor; the Pico stays independent (raw or its own filter); a momentary drop never faults; guard 4 is not relaxed.

Guard names follow the trip events (G1 heating failed, G2 wrong direction, G3 runaway, G4 drift, G5 maximum temperature, G6 minimum temperature, G7 sensor invalid, G8 frozen reading, G9 cross-zone), which are one off from the numbering in the comments of `thermal_guard.c`.

Real faults in the simulated one-zone cone 6 firing, filter in front of every consumer including the Pico model (`guard_faults.jsonl`, `guard_faults.py`); time from injection to the first trip, injection at a fixed second:

| fault | none | low-pass 10 | low-pass 20 | low-pass 30 | moving average 60 |
|---|---|---|---|---|---|
| dead element from 36500 s | G1 +469 s | G1 +477 | G1 +436 | G1 +282 | **G4 +841** |
| frozen reading from 36500 s (1190 C) | Pico +600 | G8 +615 | Pico +666 | G8 +665 | G8 +644 |
| frozen reading from 20000 s (about 800 C) | Pico +600 | G8 +626 | G8 +679 | Pico +755 | G8 +651 |
| thermocouple open, permanent | G7 +17 | +17 | +17 | +17 | +17 |
| reading steps by -60 C | G1 +469 | +477 | +436 | +282 | **none in the 2227 s left** |
| reading slides down 3 C/min | G1 +469 | +477 | +436 | **none in the 2227 s left** | G1 +945 |
| welded relay (stuck on) from 20000 or 36500 s | no trip and no effect in any row: the zone is already at full duty there, **not exercised, no result** | | | | |

Open readings are not delayed (a bad reading passes through and resets the filter). The frozen trip is later by 15 to 155 s. Two faults went undetected in the remaining 2227 s with one of the filters. The weld rows say nothing; the over-temperature delay below is arithmetic.

False-trip rows (constant raw offset while the heater is closed; kiln maximum 1355, 1240 and 1225 C, i.e. margin to the 1213 C peak down to 12 C; the reading peaks at the setpoint because the controller lowers the true temperature): offsets of 0, 8 and 30 C, no filter: 0 trips in all nine rows (true peak 1214, 1208, 1189 C). With low-pass 10, 20 or 30 s: 0 trips. With a 60 s moving average at 30 C: a false G2 "wrong direction" trip at every margin.

| guard (KilnFW) | signal now | persistence or averaging it has | false trip on the real disturbance scaled to 30 C? | effect of a 10 / 20 / 30 s low-pass on the real fault | verdict |
|---|---|---|---|---|---|
| G1 heating failed (dead element, stuck thermocouple) | raw window rise and rise of raw plus lead, the smaller | 300 s window at duty at least 0.5, 2.5 C needed, 3 C arrival band | firing: no (0 of 9 rows). **Autotune, constant offsets: yes**: 4 of 5 one-zone autotunes ended by G1 at 8 C, 5 of 5 at 15 C, still 3 and 4 of 5 with a 10 s filter, 0 of 5 at 8 C only with 30 s | measured: dead element +8 / -33 / -187 s against unfiltered, a 60 s average +372 s (via G4); arithmetic: at most the filter time on a 300 s window | **better solved by persistence**: compare 60 s means at both window ends, as G4 already does (not tested here). Do not filter |
| G2 wrong direction | raw / raw plus lead, the larger fall | 120 s window and a second window | no at 30 C raw; **the 60 s average caused it** | adds about T to a fall | do not filter (it creates the trip) |
| G3 runaway, heat off (welded relay) | raw rate over 60 s, current path | 60 s rate window, current confirmation, settle after the relay opens | not run (needs a hot zone with the heat off) | rate delayed by T | do not filter |
| G4 drift at setpoint | raw / raw plus lead | 30 C for 600 s after settling, 60 s means at the window ends | no | a 60 s average made a dead element and a -60 C step later or undetected in the time left | do not filter: already averaged; not relaxed |
| G5 absolute maximum | raw plus max(0, lead) | none (immediate) | not at the margins tested (11 C and up, raw offset). A +19 C spike of the earlier study trips it only within about 20 C of the limit; the owner kiln has 130 C of margin | later by T times the rate: 1.7 C for 20 s at 5 C/min, 6 C at 0.3 C/s | **do not filter**. "Raw or filtered, whichever is more dangerous" equals raw on a rise, so it adds nothing |
| G6 minimum temperature | raw | none | no | not a fault the filter changes | do not filter |
| G7 sensor invalid (open, short, range) | chip flags, raw | 3 consecutive bad reads | no | measured +17 s for every filter (a bad reading resets the filter) | raw only, by rule |
| G8 frozen reading | raw, 0.05 C band for 600 s while duty above 0 | 600 s | not by the disturbance. **By the filter: 10 false trips** in the three-zone cone 6 firings that ran (3 of 4 firings at c8 with 20 s, 1 of 1 with 30 s, 2 `decay` with 30 s + weaker lead, 4 with 20 s + weaker lead): a smoothed quiet hold sits inside the 0.05 band | later by 15 to 155 s | **do not filter** (it needs the dither the filter removes) |
| G9 cross-zone | peers' raw | ships disabled; period 600 s | not run (disabled) | not measured | do not filter |

| guard (SaftyFW) | signal | persistence | false trip at 30 C? | effect of a filter on its real fault | verdict |
|---|---|---|---|---|---|
| S1 absolute over-temperature | hottest working thermocouple, raw | 3 consecutive readings (300 ms) | only if the peak is within the offset of `abs_max_temp_c`; the real peak is far below (code reading, not simulated) | later by T times the rate on a runaway | do not filter; more persistence cannot help (the offset lasts a heater window) |
| S2 sustained excess over setpoint | raw | 75 C for 120 s | no (30 C is below 75) | adds T to 120 s | persistence already there |
| S3, S4, S14 | current sensor | - | not affected | - | not applicable |
| S5 safety thermocouple invalid | chip flags and range, raw | graduated warn then trip | no | must stay raw | raw only, by rule |
| S6, S7, S9 | link health, E-stop, relay feedback | - | not affected | - | not applicable |
| S8 rate of rise (ships disabled) | raw | average over a 60 s window, two consecutive windows | a 30 C step inside one 60 s window is 30 C/min: would trip any threshold below that | a filter spreads the step over T | already averaged by its window; keep any commissioned threshold above 30 C/min. No filter |
| S10 safety thermocouple against zones | raw | 200 C for 300 s | no | adds T to 300 s | persistence already there |
| S11 frozen safety reading | raw, 600 s | 600 s | not by the disturbance (the Pico's own thermocouple, middle channel, sd 0.21 measured) | filter-induced false frozen as for G8; Pico trip +600 s unfiltered, +615 to +755 s filtered | do not filter |
| S12 cold junction / enclosure over-temperature | chip temperature, not the thermocouple | - | the box-open event moved the cold junctions 8 C in 20 min (measured) and the middle and bottom raw readings by 0.5 to 1 C | - | not applicable |
| S13 borrowed channel not updating | sample counter | - | not affected | - | not applicable |

**Does filtering the safety side prevent any false trip that can really happen? No.** The real log (12.5 h, three zones) holds no trip. The disturbance scaled to 30 C raw tripped no ESP guard in the firing at margins of 11 C or more. The false trips found are guard 1 inside the autotune at constant offsets of 8 and 15 C for the whole run (stress cases, larger than what the kiln showed after the first hour; a filter removed them only at 8 C with 30 s) and an over-temperature check within about 20 C of its limit (not the owner kiln); for those the answer is persistence (guard 1) and margin or fixing the thermocouple (limits). A median or a short persistence does not help a 30 s offset.

## 4. Method and limits

- Real data: 4244 poll rows 10.5 s apart; the disturbance is modelled from them and replayed with a zero-order hold, not at 1 Hz.
- The sim's disturbance is relay-driven on the zone that cycles; the real top zone cycled in the hold, in the sim the top zone of the three-zone plant is saturated at cone 6, so the middle zone was used.
- `c8` and `c15` apply for the whole run once the sensor passes 940 C; the real disturbance decayed. They are stress cases.
- The closed-loop filter sits on the plant reading: guards were filtered too. The separate guard facts come from the fault table and arithmetic; a run with raw guards and a filtered control input needs the executor change in `recommended_change.patch.txt` and was not run.
- The weld injection has no effect on this plant; no measured over-temperature or runaway detection time exists.
- The sim's clean cone errors on the one-zone plant (cone 6 +0.34, cone 10 +1.14) and on three zones (cone 10) are outside plus or minus 0.35 without any filter, so results are differences. Hold overshoot is reported as hold maximum (about 3 C in every row; no change).
- Not done: autotune default level rows, small-preset firings, big presets, closed-loop guard 3 and guard 9 rows, three-zone plant with the top zone disturbed, the latch condition of the rule, the Pico in a separate simulation (code reading only).
- Reproduce: `docs/sim/data/tcfilt/` (`replay_filters.py`, `tcfilt_matrix.py`, `guard_faults.py`, `e3q_run.py`, `summarize.py`, `real_stats.py`); hooks `prototype_hooks.patch.txt` (default off: `KILN_TCFILT`, `KILN_TCHOLD`, the two-level `KILN_TCNOISE_LEVEL`); recommended change as patch text: `recommended_change.patch.txt`.

## 5. Build attempt 2026-12-26 (TCFILT-BUILD): raw guards, filtered control input only. Result: NOT SHIPPED

Simulated (host, `ownerkiln2` variant 4, the real profile executor on the sim plant, guard 8 on at 150 C for 1800 s as the owner set it). **Nothing changed in the firmware: the build was written, unit tested (all pass) and then withdrawn, as patch text only** (`data/tcfilt/tcfilt_build_not_shipped.patch.txt`; the guard 1 prototype is `data/tcfilt/g1mean_prototype_not_shipped.patch.txt`). Data, scripts and every result file: `data/tcfilt/rawguards/`.

What was built for the test: `tc_ctl_filter.h` (the filter and the rule of section 2.5, exact), a SECOND tube-lag state fed by it, the PID (and its bumpless reseeds) reading `actual_c + pid_pv_off_c` (offset = filtered chain minus unfiltered chain, 0 when the filter is off, so the PID reads `actual_c` bit for bit), everything else (guards, display, cone and heat work, ramp lock, autotune, the Pico) on the unfiltered `actual_c`. It starts primed at the raw reading with the lag state copied (bumpless), restarts after a pause, unprimes on an invalid reading, freezes on a held sample and lets a leftover offset decay over 10 s when it stops. State is about 100 bytes per zone in the PSRAM executor state; `.dram0.data` and `profile_exec_status_t` were not touched. The detector's latch decides (nothing forced): in every disturbed row it latched and the filter ran (relay edges and results differ from the filter-off run; healthy rows do not).

**Settings of the log (L, `logtune2/gains/L.txt`) have a stored dead time (210 to 224 s: filter 20 s). The present settings (B) store no model: the rule gives "off", so every B row is byte-identical with and without the filter (checked on all 28 B pairs).**

Rows (variant 4, nominal bracket, filter on against off by `RX_TCFILT_OFF`; cone 04 and cone 6; top zone of three disturbed, and the large one-zone plant `L_oz`; healthy, falling 8 to 1.5 C over 2 h, constant 5 C and 8 C steps from 947 C; 6 seeds per disturbed cell; `rawguards/seeds_summary.txt`, `main_pairs.txt`):

| plant | cone | disturbance | filter | cone error of the disturbed zone (mean abs, C-cone) | hold duty sd (60 s window on-fraction) | hold PID duty sd | mean abs PID duty change per 10 s | relay edges/h | trip lines (6 runs) |
|---|---|---|---|---|---|---|---|---|---|
| 3 zones | 04 | c5 | off / on | 0.02 / 0.02 | 0.025 / 0.025 | 0.064 / 0.064 | 0.0095 / 0.0093 | 59 / 59 | 0 / 0 |
| 3 zones | 04 | c8 | off / on | 0.07 / 0.08 | 0.055 / 0.052 | 0.081 / 0.073 | 0.0163 / 0.0090 | 61 / 63 | 0 / 0 |
| 3 zones | 04 | fall | off / on | 0.02 / 0.02 | 0.048 / 0.048 | 0.075 / 0.070 | 0.0097 / 0.0063 | 59 / 59 | 0 / 0 |
| one zone | 04 | c5 | off / on | 0.71 / 0.74 | 0.176 / 0.176 | 0.194 / 0.169 | 0.0730 / 0.0555 | 79 / 80 | 0 / 0 |
| one zone | 04 | c8 | off / on | 0.81 / 0.81 | 0.177 / 0.179 | 0.193 / 0.189 | 0.0781 / 0.0555 | 79 / 79 | 0 / 0 |
| one zone | 04 | fall | off / on | 0.75 / 0.74 | 0.174 / 0.177 | 0.171 / 0.169 | 0.0633 / 0.0442 | 79 / 79 | 0 / 0 |
| one zone | 6 | c5 | off / on | 0.22 / 0.17 | 0.076 / 0.076 | 0.105 / 0.103 | 0.0267 / 0.0158 | 50 / 49 | **4 / 6** (guard 1 at 12.91 h, the end: 2 of 6 runs off, 3 of 6 on, different seeds) |
| one zone | 6 | c8 | off / on | 0.43 / 0.47 | 0.080 / 0.080 | 0.113 / 0.110 | 0.0270 / 0.0186 | 50 / 50 | 2 / 2 |
| one zone | 6 | fall | off / on | 0.06 / 0.06 | 0.075 / 0.075 | 0.107 / 0.107 | 0.0162 / 0.0162 | 49 / 49 | 0 / 0 |

(three zones, cone 6: the top zone is saturated at the end in this plant, so the disturbance never switches there; those 14 pairs are identical and are not in the table.) Healthy rows (3 zones and one zone, cone 04 and 6, L and B): **all 8 pairs byte-identical**, as required.

Reading:
1. **The cone error does not improve.** Differences of 0.00 to 0.05 cone between filter on and off, both signs, inside the seed spread (sd 0.06 to 0.14). The one-zone cone 04 error of 0.7 to 0.8 is the plant's own (clean row 0.62) and is untouched.
2. **The duty spread that matters does not improve.** The heater duty is latched once per 60 s window. The PID duty changes every second, but only its value at the window start becomes the heater on-time. The on-fraction the heater really got over 60 s has the same spread with and without the filter in every row (0.025 to 0.18 against 0.025 to 0.18). What the filter does remove is the tick-to-tick jitter of the PID output (mean change per 10 s down 25 to 45 percent on the rows that latch), and a smaller sd of the PID duty in some rows (0.194 to 0.169, 0.081 to 0.073): none of it reaches the heater. **Answer to the question whether the filter as specified helps the window-latched duty: no, measured; the window start samples the reading at one moment, and at that moment the reading is the heater-off level (the on edge has not happened yet) minus the memory of the last on phase; the filter moves that sample towards the mean by a few degrees (my estimate, not measured: a bias of 1 to 3 C for an 8 C offset at 50 percent duty, a duty change of 0.02 to 0.05 at Kp 0.0189 per C), not towards less spread.** The tick-to-tick jitter was the study's "duty sd" gain, and it was measured on the unlatched PID output.
3. **A new trip, and not a new detection.** One-zone cone 6 c5: guard 1 ended 3 of 6 filtered runs against 2 of 6 unfiltered ones (different seeds, all at the very end of the plant's unreachable cone 6 hold, 12.91 h; seed 4 and 6 off, seeds 1, 5, 6 on). The condition "no new trip" fails. (The same trip is in the baseline: this plant's cone 6 is borderline in guard 1 at the end of the hold with these settings and a disturbance; the filter moves which seeds hit it.)
4. **Fault detection with raw guards is later.** Dead element injected at 1000 C true in the cone 04 firing with the top zone disturbed (c8), three zones: guard 1 +2 min (9.955 h off, 9.989 h on); frozen reading, guard 8: +40 s (9.921 h, 9.932 h); slide 3 C/min, guard 4: +40 s (10.071 h, 10.082 h); thermocouple step: none in both. The guards read the raw reading; the later detection comes from the different heater history the filtered PID produces (a different on/off pattern before the injection), but the condition "no fault detected later" fails in all three detected rows. Injections at 900 C (before the disturbance starts, filter not latched) are identical (`fault.json`).

**Verdict: the condition to ship is not met on three of its four points (cone error or duty spread improve clearly: no; no new trip: no; no guard margin worse by 0.5 C: met, the maximum lag behind the target is the same to within 1 C in every pair; no fault detected later: no). Not shipped.** The study's earlier gain (section 2.2) came from the filter in front of the guards and the autotune, and from the PID duty before the window latch; with raw guards and only the PID input filtered, nothing is left that the heater can feel. The filter also cannot be tested on the present kiln settings (no stored dead time: off).

What would still be worth trying (not done): a filter on the *window-start sample only* (the value the 60 s latch really uses) or a duty computed from the window's mean reading; for this the reading has to be averaged over the window that is just ending, which is what a heater switching 8 C at its own edge asks for. Not built, not measured.

## 6. Guard 1 inside the autotune at constant steps: 60 s means at both ends of the window (prototype, NOT SHIPPED)

Prototype `data/tcfilt/g1mean_prototype_not_shipped.patch.txt` (host sims, env `KILN_G1MEAN`, default off): the window rise = trailing mean (30 s time constant, the lag of a 60 s boxcar) minus the mean of the first 60 s of the window, scaled to the window length, for windows of at least 150 s (otherwise the single readings as today). Autotune rows exactly as section 2.2 (the autotune at the cone 6 level, `ownerreal`, real guard mode, current sensors on), constant 8 C and 15 C steps, falling disturbance, healthy; seeds 77, 5, 9, 13, 21; `data/tcfilt/rawguards/g1m_false.json`.

| plant | disturbance | autotunes ended by a guard (of 5), today | with the 60 s means |
|---|---|---|---|
| one zone | c8 | 4 | **5** (seed 77 newly trips) |
| one zone | c15 | 5 | 4 (seed 21 no longer trips but ends at the 16 h limit with a flagged dwell result that cannot be saved) |
| one zone | falling, healthy | 0 | 0 |
| three zones | c8, c15, falling, healthy | 0 | 0 |

The false trips are not removed (4 of 5 become 5 of 5 at 8 C). Cause not investigated further: the window-start mean of a window that starts in a heater-on phase and the trailing mean still differ by the duty of the two phases, which the 60 s mean does not remove at a 60 s heater window. Dead-element detection (`g1m_dead.json`, `g1m_fault.json`, real executor, cone 04, `RX_FAULT=dead` at 120 s, at 600 C, at the start of the hold, with and without the disturbance; and the autotune relay-phase faults dead, pulled, slide, stuck at 300 and 900 s): identical trip times and guards in every row but one (three zones, dead element in the climb: 5.96 h with the means against 16.46 h today, earlier); the dead element injected at the very start of the run (120 s) is not detected in 60 h in either version, and the one-zone rows do not carry the fault (the harness injects into the top zone). **Not shipped: it does not fix the false trip and it adds one.**

## 7. Method of section 5 and 6, limits

Harness `sim_realexec` (variant 4, `RX_FILE` the L or B gains of `logtune2/gains`, scratch copies in `rawguards/`), runner `rawguards/lt2run.py` (the LOGTUNE2 runner with the window and PID duty columns of the trace), `rawguards/matrix.py` (`main`, `seeds`, `fault`), `rawguards/g1m_at.py` (autotune rows). The hooks to rerun are in the two patch files (`RX_TCFILT_OFF`, trace columns `w0..w2`, `a0..a2`, the guard 8 switch `RX_XZONE_C` of LOGTUNE2). Limits: cone 6 on three zones does not exercise the disturbance (top zone saturated); the one-zone plant rows rest on `RX_ONEZONE` with the zone numbering of the sim; no cone 10; faults were injected into the three-zone plant only; the window-latch duty is the trailing 60 s on-fraction of the relay as the plant got it.
