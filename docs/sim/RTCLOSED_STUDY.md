# Closed-loop ride-through study ("rtclosed", measure only, 2026-12-22)

Question (owner 2026-12-22, ride-through time cap removed): "if there is another thermocouple that is working then use that, hopefully keeping the temperature
model difference so the lost zone fires as expected in relation to the nearest one." Today (commit 117c1089c, `profile_executor_ridethru.c`) the dead zone runs open
loop at the nearest live neighbour's commanded duty times u_ff(dead)/u_ff(neighbour) (clamped 0.5..1.5), and while `ridethru_mask() != 0` the end rule's +0.30
lead cap and equal-miss end are off (`profile_executor_ramp_assist.c`, the end gate in `weak_release_exec_tick`, KNOWN_ISSUES WT-RIDETHRU). This study measures a closed-loop alternative and two
neighbours of it. NO firmware behaviour was changed: everything below is in the sim harness (`firmware/KilnFW/App/test/sim_realexec.c`, env switches `RX_EST`, `RX_EST_N`,
default off, the pinned self-check still passes), on the REAL executor, Pico guards and CT feed of that harness.

## Modes (RX_FAULT=open permanent on one zone; `RX_EST` selects)

| mode | what the dead zone does |
|---|---|
| 0 | as built: ride-through, duty = neighbour duty x model ratio (no `RX_EST`). End rule off while it lasts. |
| 1 | closed loop on an ESTIMATED reading: the harness publishes `neighbour reading + offset` as the dead zone's (valid) reading; the offset is the trailing mean of (dead - neighbour) over the last 10 one-minute samples before the loss, frozen at the loss. The real executor then runs the zone's own PID, guards and the end rule on it (no ride-through entered, `rt_active` never set). The Pico still sees the real open reading. |
| 2 | same, multiplicative: `ambient + (neighbour - ambient) x ratio`, ratio = trailing mean of (dead - ambient)/(neighbour - ambient) (the model-difference idea in its simplest form: the rise above ambient scales with the zones' gain ratio). |
| 3 | not asked for, added because it is the natural "learning" alternative: still ride-through (end rule off), but the duty ratio dead/neighbour is LEARNED (trailing 10 minute mean of the executor's commanded duties before the loss, frozen) instead of the model's u_ff ratio. Open loop. The harness drives that zone's relay (60 s window at that duty); the CT feed follows the executor's own relay command for this zone so guard 3 is not exercised there (artefact, see Limits). |
| 4 | mode 3 times the change of the model ratio u_ff(dead)/u_ff(neighbour) since the loss (clamped 0.5..1.5): "keep the model difference as the setpoint moves". |

Neighbour = `ridethru_pick_neighbor` (lower index first): bottom -> mid, mid -> bottom, top -> mid. The mid zone is the J7 zone (Pico protocol 20, DRDY provider on, so it rides through).

Matrix: 6 plants (the `rehearse` part's own autotune gains and stored model for variant 0/1/2 = nominal/fast/slow, ctot 22000 and 33000, files in `data/rtclosed_plants/`,
generated unchanged by `KILN_TUBE_PART=rehearse KILN_OWNERREAL_VARIANTS=<v> KILN_TUBE_CT=1 [KILN_TUBE_CTOT=33000] KILN_REH_ROWS=B`) x 2 profiles (h10 cone 6, peak 1212.8 C
= RXPROF 15, loss at true 600 / 1000 / 1150 / 1205 C; plain cone 10 hold 0, peak 1285 C = RXPROF 2, loss at 600 / 1000 / 1220 / 1275 C) x 3 zones x 5 modes = 720 rows;
7 of the 144 (plant, profile, zone, time) cells per mode never reach their loss temperature (injected 137 per mode, the rest are NOINJECT lines in the CSV). Loss times map to
early ramp (600), mid (1000), near the peak (1150 / 1220) and in the hold or at the peak (1205 / 1275). Undisturbed reference rows for every plant and profile:
`data/rtclosed_undisturbed.csv` (no trip anywhere; the slow plants sit at -0.6 .. +0.3 cone and the nominal plants at 0 .. +0.35 by themselves, so cone columns below are the CHANGE from
the undisturbed row of the same plant, profile and zone, + = over-fired). "Dead zone true peak over plan" is the true sensor-node peak of the lost zone minus the plan peak (rows that finished only).

Raw data: `data/rtclosed_matrix.csv` (720 rows), runner `data/rtclosed_run.ps1`, tables `data/rtclosed_agg.py`.

## Findings

1. An estimate built from the neighbour is not a closed loop on the dead zone. The dead zone's own power never changes the neighbour's reading (coupling is small), so
   the PID in mode 1/2 sees `setpoint - (neighbour + offset)`, which is about 0 whenever the neighbour is on target: the zone's duty is then the feed-forward u_ff(setpoint)
   plus its frozen integral, i.e. open loop again, with the same unknown (how much heat the dead zone's element really needs at this temperature) deciding the outcome. The
   measurements agree: dead-zone true peak over plan averages +20.2 C in mode 0 and +20.6 / +20.7 C in modes 1 / 2, mean absolute 41 / 41 / 43 C, and the extremes are WORSE
   (mode 0 -134 .. +108 C, mode 1 -171 .. +186 C, mode 2 -217 .. +191 C). The learned offset is a fact about one temperature (the loss temperature), and the loss at 600 C is the
   case where the offset says least about 1200 C.
2. Dead zone cone vs undisturbed, finished rows, share inside +/-0.35: mode 0 23 of 134, mode 1 29 of 118, mode 2 31 of 116, mode 3 32 of 128, mode 4 31 of 129. Nothing gets
   near "fires as expected in relation to the nearest one" for early losses (loss 1: 2-4 rows of 33 in every mode, mean abs 3.0-4.2 cone). Only a loss in the hold or at the
   peak is benign in every mode (15-21 of 29 inside, mean abs 0.33-0.47 cone, peak error mean abs 14-17 C).
3. What the closed-loop reading does buy is the END RULE for the LIVE zones: worst live-zone cone change is 0.89 (modes 1/2) against 2.69 (mode 0, rule off), and 96 of 118 (mode 1) / 97 of 116 (mode 2)
   live zone sets stay within 0.35 against 87 of 134 (mode 0; 83-85 of 128-129 in modes 3/4, which keep the rule off). That is the WT-RIDETHRU +2.2 cone lead growth, removed. It
   does not need the estimate to be right: it needs the rule to keep running on the live zones and to ignore (or not be fooled by) the dead one.
4. Cost of feeding a made-up reading to the real guards: 19 / 21 of 137 rows end in a run fault in modes 1 / 2 against 3 in mode 0 (undisturbed: 0). First faults: guard 4
   (drift, 11 rows in mode 1, 12 in mode 2), guard 1 (6 / 7) and guard 3 (2 / 2, on the J7 zone) on the estimated zone. The estimated reading looks like a zone that does not answer to its own heater,
   which is exactly what those guards judge, so they must be masked for an estimated zone, as they are for a ride-through zone today (`ridethru_guards_run`).
5. Modes 3 and 4 (learned duty ratio, open loop) lower the spread for bottom and mid (bottom -6 .. +161 C, mid -70 .. +75 C instead of -134 .. +34 and +15 .. +108) but not for the weak top
   (mean +36.8 / +38.0 C against +28.6 C) and they run into guard 1 on the slow-plant weak top 8-9 times (3 in mode 0). The model ratio change (mode 4) adds a little for mid and bottom
   and costs a little on top; neither is a clear win. They are an alternative to mode 0's ratio, not a closed loop.
6. Net: no variant makes the dead zone fire "as expected" over a permanent early loss, because after the loss nothing measures that zone's own temperature. What the data supports:
   keep the neighbour-copy for the dead zone's duty (mode 0, or mode 3/4 if the learned ratio is preferred), and let the end rule of the LIVE zones run through a ride-through (finding 3).

## Recommendation

1. Do not build the estimate as a reading for the dead zone's PID (modes 1/2): it is the same open loop with a harder failure mode (guards judging a made-up reading) and wider extremes.
2. Build the part that does help: let the lead cap and the equal-miss end run while a zone rides through, judged on the working zones only, with the dead zone excluded from the forecast
   and the ride-through zone's heat work taken from the neighbour-offset estimate only for display (it must not hold the end back, and it must not trigger it). Measure first with the
   harness: a sim-only switch that keeps `weak_release_exec_tick` running with the `rt_active` zone masked out of the cone set (about 20 lines, `profile_executor_ramp_assist.c`: the `participates` line and the end gate in `weak_release_exec_tick`),
   to separate "rule on" from "PID on the estimate", which this study could not do (modes 1/2 change both at once; modes 3/4 change neither).
3. For the dead zone's duty, the model ratio (mode 0) and the learned ratio (mode 3/4) have the same size of error; the learned one has lower spread on bottom and mid and higher on top, so there is
   no reason to add the learning state for the gain measured here.
4. If the owner wants the dead zone itself bounded, the only information left is its element power (CT) and the neighbour's reading: an observer that runs the zone's stored model on its own measured
   duty/CT and is pulled toward `neighbour + offset` with a slow gain. Not built or measured here; it will inherit the model error (K(T), tube lag) that decides mode 0's errors.

## Stack and DRAM cost (estimate, not a target build)

- Estimate state per zone: ring of 10 one-minute samples (40 B) + frozen offset, ratio, write index, frozen flag: about 56 B. Put it in `zone_runtime_t` next to `rt_win`, i.e. in `s_exec` in PSRAM
  (not stack, not internal DRAM); 8 zones = 448 B PSRAM. If it were file-scope `.bss` instead: 448 B against the 65700 B ceiling with 63600 B used (docs/sim/G4DRIFT_STUDY.md), so it
  would fit, but PSRAM is the right place for something touched once a second.
- Per-tick work: one subtraction/sum per second per estimated zone; sampling once a minute; locals are scalars. It would sit in `ridethru_pass1` / the reading path, not in the deepest executor path.
  The executor task stack sits at 3440 of 3440 B on the path through `exec_halt_impl` (ENDRULE2_STUDY, G4DRIFT_STUDY); the rule path is about 1664 B and `ridethru_pass1` is a small noinline leaf-like
  frame, so the new code does not touch the 3440 B path. Nothing needs to move off-stack for the estimate as long as it stays in `s_exec` and the helper is `noinline` with scalar locals; a
  10-float ring must NOT be a stack local (40 B per frame is enough to push a checked path over its ceiling). `check_executor_task_stack_budget.py` would have to be run on the real change; this study did not build the target.
- The mask-the-dead-zone change in recommendation 2 adds no state.

## Limits

- One kiln model (owner_real, 3 zones, J7 mid), 2 profiles, 6 plants; one injection per row; a permanent OPEN only. A loss at a given true temperature happens at the same plant state in every mode.
- Mode 1/2 are fed through the harness reading path; in firmware the J7 zone's reading comes from the safety link and the guards' dead-zone masks would differ. Modes 3/4 drive the plant relay from the harness
  and feed the CT from the executor's command for that zone, so guard 3 cannot see a mismatch there (any guard 3 count for modes 3/4 is therefore 0 by construction).
- The "closed-loop PID with the end rule still off" variant (PID on the estimate, `rt_active` set) was not built: it needs a firmware change behind a sim flag (the end-rule gate calls `ridethru_mask()` itself).
  Finding 3 therefore compares "rule on, PID on estimate" with "rule off, ratio copy"; recommendation 2 is the measurement that separates them.
- Cone is the harness' heat-work score at the end of the hold (`RESULT` line), not the mirror's; 7 cells per mode never reached their loss temperature and are excluded.
- Undisturbed baselines are single runs; the sim is deterministic (fixed noise seed).



## Result: the end rule on the working zones (built 2026-12-22, mode 5)

Coordinator ruling after this study: no estimated reading for the dead zone's PID; keep the model-ratio copy for its duty; build recommendation 2. Change (firmware,
`profile_executor_ramp_assist.c`): the weak-zone rule's cone set (`s_wzr_fc.participates`) excludes a zone with `rt_active`, and the gate that refused a
lead-cap / equal-miss end while `ridethru_mask() != 0` now refuses only when fewer than two zones are in the set (`wzr_working_count`, a small `static` noinline helper in
`profile_executor_ramp_assist.c`; the sim executables link ramp_assist without ridethru.c). Choice for "all but one zone ride through": the rule stays OFF, because with one working zone there is no lead and no laggard to compare. No new
state (no s_exec field), so no PSRAM/DRAM cost; the helper has scalar locals only.

Mode 5 = mode 0 (as built ride-through, model-ratio copy) with that change, same matrix (137 injected cells, 6 plants, 2 profiles, 3 zones, 4 loss times):

| mode | injected | finished | run faults | dead zone peak over plan C, min / mean / max | dead zone cone within +/-0.35 | worst live-zone cone change | live zones within 0.35 |
|---|---|---|---|---|---|---|---|
| 0 before | 137 | 134 | 3 | -134 / +20.2 / +108 | 23 of 134 | 2.69 | 87 of 134 |
| 5 after | 137 | 137 | 0 | -134 / +16.2 / +108 | 23 of 137 | 0.90 | 114 of 137 |

By zone lost, worst live-zone change before -> after: bottom 2.69 -> 0.46, mid(J7) 1.75 -> 0.75, top 1.91 -> 0.90. The three guard 1 faults (zone 2, slow x1.5 plant) are gone and the
live zones of that plant go from 0 of 17 to 10 of 20 inside 0.35. The dead zone itself is not improved. Paired comparison (each mode 0 row with its mode 5 row: same plant, profile, zone and loss point; 134 pairs, the 3 mode 0 rows that faulted have no
finished partner): the dead zone's cone changed in 62 pairs, in all of them toward colder (no pair moved warmer). 26 got worse by |cone| (summed +27.2 cone), 36 got better (summed -15.1); 7 pairs moved
from inside to outside +/-0.35 and 4 from outside to inside. The worst single shift is -3.63 cone (slow x1.5, c10h0, bottom zone lost at 600 C: -1.54 -> -5.17). The paired mean peak shift is
-10.7 C on the slow x1.5 plant (17 pairs; -5.9 C on the slow x1.0 plant, 21 pairs; at most -1.1 C on the others). Total absolute cone error over all three zones, same 134 pairs: 451.6 -> 408.9
(all finished rows: 451.6 over 134 before, 419.9 over 137 after). The shift is always colder because the rule now ends the firing on time; before, the long firing kept heating the dead zone,
which copies a neighbour's duty, so it ran warmer. The unpaired table row (-9.9 -> -24.9 C) compared 17 finished rows with 20 and overstated it; use the paired figures.
Dead zone in the hold: 19 of 29 rows within +/-0.35 (was 15). Early losses are unchanged (1 of 36 inside, mean abs cone 4.3).

Undisturbed runs: 72 rows (6 plants x RXPROF 3, 5-13, 15, 16, no fault) compared RESULT and TRIP lines before and after: 72 identical. The sim_realexec self-check (four pinned rows including
brtf6slow, finish at 10.043 h, no trip) passes with the change. Mode 5 rows are in `data/rtclosed_matrix.csv` (mode column 5).

## Tables (generated by `python data/rtclosed_agg.py data/rtclosed_matrix.csv data/rtclosed_undisturbed.csv`)

## All rows (finished rows for the peak and cone columns)

| mode | injected rows | finished | tripped | dead zone true peak over plan C, min / mean / max | dead zone cone vs undisturbed, min / max | mean abs | within +/-0.35 | worst live zone abs cone change, rows within 0.35 |
|---|---|---|---|---|---|---|---|---|
| 0 open-loop follow (as built) | 137 | 134 | 3 | -134.0 / 20.2 / 108.2 (mean abs 41.3) | -11.75 / +7.28 | 2.52 | 23 of 134 | 2.69, 87 of 134 within 0.35 |
| 1 estimated reading, additive offset | 137 | 118 | 19 | -171.0 / 20.6 / 186.0 (mean abs 40.7) | -13.06 / +13.27 | 2.36 | 29 of 118 | 0.89, 96 of 118 within 0.35 |
| 2 estimated reading, ratio above ambient | 137 | 116 | 21 | -217.0 / 20.7 / 191.0 (mean abs 42.6) | -17.86 / +13.93 | 2.50 | 31 of 116 | 0.89, 97 of 116 within 0.35 |
| 3 learned duty ratio (open loop) | 137 | 128 | 9 | -69.8 / 22.2 / 161.2 (mean abs 37.5) | -5.37 / +11.27 | 2.17 | 32 of 128 | 2.49, 83 of 128 within 0.35 |
| 4 learned duty ratio x model ratio change | 137 | 129 | 8 | -95.0 / 24.7 / 165.2 (mean abs 35.5) | -8.24 / +11.41 | 2.08 | 31 of 129 | 2.14, 85 of 129 within 0.35 |
| 5 as built + end rule on the working zones (rtclosed firmware change) | 137 | 137 | 0 | -134.0 / 16.2 / 108.2 (mean abs 42.6) | -11.75 / +7.28 | 2.58 | 23 of 137 | 0.90, 114 of 137 within 0.35 |

## By zone lost

| mode / zone | injected rows | finished | tripped | dead zone true peak over plan C, min / mean / max | dead zone cone vs undisturbed, min / max | mean abs | within +/-0.35 | worst live zone abs cone change, rows within 0.35 |
|---|---|---|---|---|---|---|---|---|
| 0 / bottom | 46 | 44 | 2 | -134.0 / -22.0 / 34.2 (mean abs 31.1) | -11.75 / +1.18 | 1.96 | 12 of 44 | 2.69, 28 of 44 within 0.35 |
| 1 / bottom | 46 | 38 | 8 | -171.0 / -20.0 / 37.0 (mean abs 25.8) | -13.06 / +2.34 | 1.69 | 12 of 38 | 0.65, 34 of 38 within 0.35 |
| 2 / bottom | 46 | 38 | 8 | -217.0 / -23.0 / 44.0 (mean abs 29.8) | -17.86 / +2.95 | 1.99 | 12 of 38 | 0.65, 34 of 38 within 0.35 |
| 3 / bottom | 46 | 42 | 4 | -6.0 / 29.4 / 161.0 (mean abs 30.3) | -0.69 / +11.27 | 1.91 | 12 of 42 | 1.98, 28 of 42 within 0.35 |
| 4 / bottom | 46 | 43 | 3 | -10.0 / 25.8 / 151.0 (mean abs 27.3) | -0.70 / +10.51 | 1.79 | 12 of 43 | 1.99, 28 of 43 within 0.35 |
| 5 / bottom | 46 | 46 | 0 | -134.0 / -27.7 / 34.2 (mean abs 36.1) | -11.75 / +1.01 | 2.36 | 10 of 46 | 0.46, 45 of 46 within 0.35 |
| 0 / mid(J7) | 46 | 45 | 1 | 15.0 / 53.1 / 108.2 (mean abs 53.1) | +0.31 / +7.28 | 3.50 | 2 of 45 | 1.75, 30 of 45 within 0.35 |
| 1 / mid(J7) | 46 | 38 | 8 | -16.0 / 53.1 / 186.0 (mean abs 55.4) | -1.25 / +13.27 | 3.18 | 6 of 38 | 0.74, 33 of 38 within 0.35 |
| 2 / mid(J7) | 46 | 37 | 9 | -20.0 / 52.9 / 191.0 (mean abs 55.6) | -1.01 / +13.93 | 3.15 | 7 of 37 | 0.69, 32 of 37 within 0.35 |
| 3 / mid(J7) | 46 | 41 | 5 | -69.8 / -1.1 / 75.0 (mean abs 32.8) | -5.37 / +4.53 | 2.00 | 8 of 41 | 2.49, 26 of 41 within 0.35 |
| 4 / mid(J7) | 46 | 41 | 5 | -95.0 / 8.9 / 78.0 (mean abs 28.7) | -8.24 / +4.73 | 1.77 | 7 of 41 | 2.14, 28 of 41 within 0.35 |
| 5 / mid(J7) | 46 | 46 | 0 | 2.0 / 50.3 / 108.2 (mean abs 50.3) | +0.18 / +7.28 | 3.23 | 4 of 46 | 0.75, 38 of 46 within 0.35 |
| 0 / top | 45 | 45 | 0 | -33.0 / 28.6 / 83.0 (mean abs 39.6) | -0.57 / +5.94 | 2.07 | 9 of 45 | 1.91, 29 of 45 within 0.35 |
| 1 / top | 45 | 42 | 3 | -51.0 / 27.8 / 121.2 (mean abs 40.8) | -2.02 / +8.00 | 2.23 | 11 of 42 | 0.89, 29 of 42 within 0.35 |
| 2 / top | 45 | 41 | 4 | -49.0 / 32.2 / 133.2 (mean abs 42.8) | -1.70 / +8.44 | 2.39 | 12 of 41 | 0.89, 31 of 41 within 0.35 |
| 3 / top | 45 | 45 | 0 | -35.0 / 36.8 / 161.2 (mean abs 48.4) | -0.80 / +11.24 | 2.56 | 12 of 45 | 1.91, 29 of 45 within 0.35 |
| 4 / top | 45 | 45 | 0 | -35.0 / 38.0 / 165.2 (mean abs 49.4) | -0.80 / +11.41 | 2.64 | 12 of 45 | 1.91, 29 of 45 within 0.35 |
| 5 / top | 45 | 45 | 0 | -47.0 / 26.0 / 83.0 (mean abs 41.5) | -1.65 / +5.94 | 2.15 | 9 of 45 | 0.90, 31 of 45 within 0.35 |

## By profile

| mode / profile | injected rows | finished | tripped | dead zone true peak over plan C, min / mean / max | dead zone cone vs undisturbed, min / max | mean abs | within +/-0.35 | worst live zone abs cone change, rows within 0.35 |
|---|---|---|---|---|---|---|---|---|
| 0 / c6h10 | 71 | 71 | 0 | -116.8 / 23.8 / 108.2 (mean abs 42.0) | -8.70 / +6.76 | 2.31 | 9 of 71 | 1.49, 39 of 71 within 0.35 |
| 1 / c6h10 | 71 | 59 | 12 | -50.8 / 25.3 / 171.2 (mean abs 36.0) | -3.86 / +7.60 | 1.68 | 17 of 59 | 0.75, 41 of 59 within 0.35 |
| 2 / c6h10 | 71 | 58 | 13 | -65.8 / 26.1 / 172.2 (mean abs 37.4) | -4.72 / +7.71 | 1.74 | 18 of 58 | 0.72, 42 of 58 within 0.35 |
| 3 / c6h10 | 71 | 71 | 0 | -69.8 / 23.2 / 161.2 (mean abs 37.4) | -4.65 / +8.13 | 1.87 | 17 of 71 | 2.07, 35 of 71 within 0.35 |
| 4 / c6h10 | 71 | 71 | 0 | -89.8 / 26.1 / 165.2 (mean abs 35.1) | -5.83 / +8.34 | 1.76 | 19 of 71 | 2.14, 37 of 71 within 0.35 |
| 5 / c6h10 | 71 | 71 | 0 | -121.8 / 21.7 / 108.2 (mean abs 42.9) | -9.21 / +6.54 | 2.30 | 12 of 71 | 0.75, 54 of 71 within 0.35 |
| 0 / c10h0 | 66 | 63 | 3 | -134.0 / 16.1 / 97.0 (mean abs 40.6) | -11.75 / +7.28 | 2.74 | 14 of 63 | 2.69, 48 of 63 within 0.35 |
| 1 / c10h0 | 66 | 59 | 7 | -171.0 / 15.8 / 186.0 (mean abs 45.4) | -13.06 / +13.27 | 3.05 | 12 of 59 | 0.89, 55 of 59 within 0.35 |
| 2 / c10h0 | 66 | 58 | 8 | -217.0 / 15.3 / 191.0 (mean abs 47.8) | -17.86 / +13.93 | 3.26 | 13 of 58 | 0.89, 55 of 58 within 0.35 |
| 3 / c10h0 | 66 | 57 | 9 | -64.0 / 21.0 / 161.0 (mean abs 37.5) | -5.37 / +11.27 | 2.54 | 15 of 57 | 2.49, 48 of 57 within 0.35 |
| 4 / c10h0 | 66 | 58 | 8 | -95.0 / 23.0 / 158.0 (mean abs 35.9) | -8.24 / +11.41 | 2.47 | 12 of 58 | 1.99, 48 of 58 within 0.35 |
| 5 / c10h0 | 66 | 66 | 0 | -134.0 / 10.2 / 97.0 (mean abs 42.3) | -11.75 / +7.28 | 2.88 | 11 of 66 | 0.90, 60 of 66 within 0.35 |

## By loss time (1 early ramp 600 C, 2 1000 C, 3 near the peak, 4 in the hold)

| mode / when | injected rows | finished | tripped | dead zone true peak over plan C, min / mean / max | dead zone cone vs undisturbed, min / max | mean abs | within +/-0.35 | worst live zone abs cone change, rows within 0.35 |
|---|---|---|---|---|---|---|---|---|
| 0 / loss 1 | 36 | 36 | 0 | -134.0 / 17.1 / 108.2 (mean abs 57.8) | -11.75 / +7.28 | 4.06 | 3 of 36 | 2.69, 21 of 36 within 0.35 |
| 1 / loss 1 | 36 | 34 | 2 | -103.0 / 17.6 / 185.0 (mean abs 43.5) | -8.42 / +13.27 | 2.97 | 2 of 34 | 0.89, 27 of 34 within 0.35 |
| 2 / loss 1 | 36 | 33 | 3 | -217.0 / 15.9 / 191.0 (mean abs 49.2) | -17.86 / +13.93 | 3.32 | 3 of 33 | 0.89, 27 of 33 within 0.35 |
| 3 / loss 1 | 36 | 33 | 3 | -69.8 / 24.5 / 161.2 (mean abs 65.3) | -5.37 / +11.27 | 4.22 | 2 of 33 | 1.98, 20 of 33 within 0.35 |
| 4 / loss 1 | 36 | 33 | 3 | -95.0 / 32.3 / 165.2 (mean abs 58.4) | -8.24 / +11.41 | 3.75 | 4 of 33 | 2.14, 21 of 33 within 0.35 |
| 5 / loss 1 | 36 | 36 | 0 | -134.0 / 13.2 / 108.2 (mean abs 60.1) | -11.75 / +7.28 | 4.27 | 1 of 36 | 0.90, 29 of 36 within 0.35 |
| 0 / loss 2 | 36 | 35 | 1 | -103.0 / 26.1 / 102.2 (mean abs 49.6) | -8.30 / +6.89 | 3.28 | 3 of 35 | 1.97, 21 of 35 within 0.35 |
| 1 / loss 2 | 36 | 25 | 11 | -171.0 / 21.8 / 186.0 (mean abs 58.7) | -13.06 / +13.27 | 3.78 | 4 of 25 | 0.88, 19 of 25 within 0.35 |
| 2 / loss 2 | 36 | 24 | 12 | -179.0 / 24.5 / 187.0 (mean abs 60.6) | -13.78 / +13.35 | 4.01 | 4 of 24 | 0.88, 19 of 24 within 0.35 |
| 3 / loss 2 | 36 | 33 | 3 | -33.0 / 30.7 / 132.0 (mean abs 40.6) | -1.11 / +9.30 | 2.36 | 7 of 33 | 2.07, 20 of 33 within 0.35 |
| 4 / loss 2 | 36 | 33 | 3 | -33.0 / 32.3 / 134.0 (mean abs 40.1) | -0.91 / +9.46 | 2.40 | 6 of 33 | 1.98, 20 of 33 within 0.35 |
| 5 / loss 2 | 36 | 36 | 0 | -103.0 / 20.0 / 102.2 (mean abs 52.0) | -8.30 / +6.89 | 3.42 | 1 of 36 | 0.89, 30 of 36 within 0.35 |
| 0 / loss 3 | 36 | 34 | 2 | -43.0 / 22.2 / 74.0 (mean abs 36.5) | -2.07 / +4.46 | 1.84 | 2 of 34 | 1.98, 22 of 34 within 0.35 |
| 1 / loss 3 | 36 | 30 | 6 | -47.0 / 29.6 / 171.2 (mean abs 47.5) | -2.77 / +8.21 | 2.46 | 2 of 30 | 0.71, 25 of 30 within 0.35 |
| 2 / loss 3 | 36 | 30 | 6 | -48.0 / 29.6 / 172.2 (mean abs 47.8) | -2.81 / +8.62 | 2.49 | 3 of 30 | 0.71, 26 of 30 within 0.35 |
| 3 / loss 3 | 36 | 33 | 3 | -35.0 / 19.7 / 80.2 (mean abs 27.3) | -0.80 / +4.53 | 1.46 | 5 of 33 | 2.49, 21 of 33 within 0.35 |
| 4 / loss 3 | 36 | 34 | 2 | -35.0 / 20.1 / 80.2 (mean abs 27.2) | -0.80 / +4.73 | 1.56 | 4 of 34 | 1.99, 22 of 34 within 0.35 |
| 5 / loss 3 | 36 | 36 | 0 | -65.0 / 17.2 / 74.0 (mean abs 37.2) | -2.07 / +4.46 | 1.84 | 2 of 36 | 0.76, 29 of 36 within 0.35 |
| 0 / loss 4 | 29 | 29 | 0 | -8.0 / 14.6 / 37.2 (mean abs 16.6) | -0.24 / +2.02 | 0.47 | 15 of 29 | 1.48, 23 of 29 within 0.35 |
| 1 / loss 4 | 29 | 29 | 0 | -5.8 / 13.7 / 80.2 (mean abs 14.8) | -0.77 / +1.92 | 0.33 | 21 of 29 | 0.72, 25 of 29 within 0.35 |
| 2 / loss 4 | 29 | 29 | 0 | -5.8 / 13.7 / 80.2 (mean abs 14.8) | -0.77 / +1.93 | 0.33 | 21 of 29 | 0.72, 25 of 29 within 0.35 |
| 3 / loss 4 | 29 | 29 | 0 | -6.8 / 12.8 / 37.2 (mean abs 13.7) | -0.31 / +1.75 | 0.43 | 18 of 29 | 1.49, 22 of 29 within 0.35 |
| 4 / loss 4 | 29 | 29 | 0 | -6.8 / 12.8 / 37.2 (mean abs 13.8) | -0.31 / +1.75 | 0.43 | 17 of 29 | 1.49, 22 of 29 within 0.35 |
| 5 / loss 4 | 29 | 29 | 0 | -8.0 / 13.7 / 37.2 (mean abs 16.0) | -0.26 / +1.16 | 0.35 | 19 of 29 | 0.50, 26 of 29 within 0.35 |

## By plant

| mode / plant | injected rows | finished | tripped | dead zone true peak over plan C, min / mean / max | dead zone cone vs undisturbed, min / max | mean abs | within +/-0.35 | worst live zone abs cone change, rows within 0.35 |
|---|---|---|---|---|---|---|---|---|
| 0 / R_0_22000 | 24 | 24 | 0 | -37.0 / 34.5 / 79.2 (mean abs 42.7) | -3.51 / +5.84 | 2.70 | 5 of 24 | 0.46, 23 of 24 within 0.35 |
| 1 / R_0_22000 | 24 | 24 | 0 | -110.0 / 29.1 / 111.2 (mean abs 42.0) | -7.42 / +7.89 | 2.43 | 5 of 24 | 0.24, 24 of 24 within 0.35 |
| 2 / R_0_22000 | 24 | 24 | 0 | -124.0 / 28.6 / 111.2 (mean abs 42.7) | -8.39 / +7.95 | 2.47 | 4 of 24 | 0.24, 24 of 24 within 0.35 |
| 3 / R_0_22000 | 24 | 24 | 0 | -57.8 / 32.6 / 99.2 (mean abs 43.0) | -4.34 / +6.41 | 2.57 | 6 of 24 | 0.41, 23 of 24 within 0.35 |
| 4 / R_0_22000 | 24 | 24 | 0 | -35.8 / 34.6 / 100.2 (mean abs 40.5) | -2.58 / +6.09 | 2.40 | 5 of 24 | 0.41, 23 of 24 within 0.35 |
| 5 / R_0_22000 | 24 | 24 | 0 | -37.0 / 34.5 / 79.2 (mean abs 42.7) | -3.51 / +5.84 | 2.70 | 5 of 24 | 0.46, 23 of 24 within 0.35 |
| 0 / R_0_33000 | 24 | 24 | 0 | -134.0 / 11.2 / 108.2 (mean abs 53.0) | -11.75 / +7.28 | 3.60 | 3 of 24 | 0.32, 24 of 24 within 0.35 |
| 1 / R_0_33000 | 24 | 22 | 2 | -36.0 / 13.0 / 75.2 (mean abs 24.1) | -2.74 / +3.68 | 1.58 | 6 of 22 | 0.09, 22 of 22 within 0.35 |
| 2 / R_0_33000 | 24 | 21 | 3 | -31.0 / 14.2 / 75.2 (mean abs 23.4) | -2.45 / +3.69 | 1.54 | 6 of 21 | 0.08, 21 of 21 within 0.35 |
| 3 / R_0_33000 | 24 | 24 | 0 | -64.0 / 7.6 / 68.2 (mean abs 20.7) | -5.08 / +3.82 | 1.27 | 9 of 24 | 0.32, 24 of 24 within 0.35 |
| 4 / R_0_33000 | 24 | 24 | 0 | -10.0 / 15.1 / 68.2 (mean abs 16.9) | -0.70 / +3.85 | 1.01 | 10 of 24 | 0.33, 24 of 24 within 0.35 |
| 5 / R_0_33000 | 24 | 24 | 0 | -134.0 / 10.1 / 108.2 (mean abs 52.9) | -11.75 / +7.28 | 3.56 | 5 of 24 | 0.18, 24 of 24 within 0.35 |
| 0 / R_1_22000 | 24 | 24 | 0 | -4.8 / 49.2 / 97.0 (mean abs 49.6) | -1.92 / +7.12 | 2.62 | 3 of 24 | 0.75, 16 of 24 within 0.35 |
| 1 / R_1_22000 | 24 | 24 | 0 | -171.0 / 47.7 / 186.0 (mean abs 78.2) | -13.06 / +13.27 | 4.61 | 4 of 24 | 0.75, 12 of 24 within 0.35 |
| 2 / R_1_22000 | 24 | 24 | 0 | -217.0 / 42.9 / 191.0 (mean abs 84.9) | -17.86 / +13.93 | 5.17 | 4 of 24 | 0.72, 12 of 24 within 0.35 |
| 3 / R_1_22000 | 24 | 24 | 0 | -59.8 / 59.6 / 161.2 (mean abs 68.6) | -4.65 / +11.27 | 3.85 | 4 of 24 | 0.75, 16 of 24 within 0.35 |
| 4 / R_1_22000 | 24 | 24 | 0 | -34.8 / 61.3 / 165.2 (mean abs 65.6) | -2.94 / +11.41 | 3.62 | 5 of 24 | 0.75, 16 of 24 within 0.35 |
| 5 / R_1_22000 | 24 | 24 | 0 | -4.8 / 49.2 / 97.0 (mean abs 49.6) | -1.92 / +7.12 | 2.62 | 3 of 24 | 0.75, 16 of 24 within 0.35 |
| 0 / R_1_33000 | 24 | 24 | 0 | -81.8 / 31.3 / 89.2 (mean abs 43.6) | -6.75 / +6.16 | 2.91 | 3 of 24 | 0.45, 17 of 24 within 0.35 |
| 1 / R_1_33000 | 24 | 21 | 3 | -50.8 / 31.1 / 116.2 (mean abs 44.1) | -3.86 / +7.21 | 2.60 | 4 of 21 | 0.33, 21 of 21 within 0.35 |
| 2 / R_1_33000 | 24 | 21 | 3 | -65.8 / 32.8 / 116.2 (mean abs 47.5) | -4.72 / +7.90 | 2.81 | 4 of 21 | 0.32, 21 of 21 within 0.35 |
| 3 / R_1_33000 | 24 | 24 | 0 | -62.8 / 30.1 / 117.2 (mean abs 41.5) | -5.37 / +7.43 | 2.43 | 4 of 24 | 0.46, 17 of 24 within 0.35 |
| 4 / R_1_33000 | 24 | 24 | 0 | -95.0 / 28.5 / 134.2 (mean abs 46.4) | -8.24 / +8.04 | 2.79 | 2 of 24 | 0.45, 18 of 24 within 0.35 |
| 5 / R_1_33000 | 24 | 24 | 0 | -81.8 / 30.7 / 89.2 (mean abs 43.4) | -6.75 / +6.01 | 2.81 | 3 of 24 | 0.32, 24 of 24 within 0.35 |
| 0 / R_2_22000 | 21 | 21 | 0 | -44.8 / -7.2 / 38.2 (mean abs 23.4) | -3.30 / +2.97 | 1.22 | 6 of 21 | 1.99, 7 of 21 within 0.35 |
| 1 / R_2_22000 | 21 | 17 | 4 | -41.0 / -8.6 / 13.2 (mean abs 13.2) | -1.75 / +1.55 | 0.68 | 7 of 17 | 0.89, 13 of 17 within 0.35 |
| 2 / R_2_22000 | 21 | 17 | 4 | -41.0 / -8.6 / 9.2 (mean abs 12.2) | -1.64 / +1.34 | 0.57 | 10 of 17 | 0.89, 15 of 17 within 0.35 |
| 3 / R_2_22000 | 21 | 17 | 4 | -69.8 / -5.0 / 25.0 (mean abs 19.5) | -3.63 / +4.49 | 1.11 | 5 of 17 | 1.98, 3 of 17 within 0.35 |
| 4 / R_2_22000 | 21 | 18 | 3 | -42.8 / -2.5 / 25.0 (mean abs 16.3) | -1.65 / +4.47 | 1.09 | 5 of 18 | 1.99, 4 of 18 within 0.35 |
| 5 / R_2_22000 | 21 | 21 | 0 | -53.0 / -13.2 / 38.2 (mean abs 26.8) | -4.10 / +2.40 | 1.56 | 5 of 21 | 0.90, 17 of 21 within 0.35 |
| 0 / R_2_33000 | 20 | 17 | 3 | -61.0 / -9.9 / 38.2 (mean abs 30.1) | -3.20 / +3.70 | 1.63 | 3 of 17 | 2.69, 0 of 17 within 0.35 |
| 1 / R_2_33000 | 20 | 10 | 10 | -51.0 / -20.9 / 14.2 (mean abs 23.7) | -2.02 / +1.46 | 0.89 | 3 of 10 | 0.79, 4 of 10 within 0.35 |
| 2 / R_2_33000 | 20 | 9 | 11 | -49.0 / -17.2 / 14.2 (mean abs 20.4) | -1.70 / +0.99 | 0.66 | 3 of 9 | 0.79, 4 of 9 within 0.35 |
| 3 / R_2_33000 | 20 | 15 | 5 | -62.8 / -12.3 / 19.2 (mean abs 19.3) | -2.86 / +2.78 | 1.05 | 4 of 15 | 2.49, 0 of 15 within 0.35 |
| 4 / R_2_33000 | 20 | 15 | 5 | -33.0 / -7.5 / 21.2 (mean abs 14.2) | +0.13 / +2.67 | 0.89 | 4 of 15 | 2.14, 0 of 15 within 0.35 |
| 5 / R_2_33000 | 20 | 20 | 0 | -87.0 / -24.9 / 34.2 (mean abs 37.6) | -5.38 / +2.30 | 2.03 | 2 of 20 | 0.79, 10 of 20 within 0.35 |

## Run faults by mode (first fault: zone and guard)

- mode 0: zone 2 guard 1 x3
- mode 1: zone 0 guard 1 x1, zone 0 guard 4 x6, zone 1 guard 1 x1, zone 1 guard 3 x2, zone 2 guard 1 x4, zone 2 guard 4 x5
- mode 2: zone 0 guard 4 x7, zone 1 guard 1 x1, zone 1 guard 3 x2, zone 1 guard 4 x1, zone 2 guard 1 x6, zone 2 guard 4 x4
- mode 3: zone 2 guard 1 x9
- mode 4: zone 2 guard 1 x8
- mode 5: none
