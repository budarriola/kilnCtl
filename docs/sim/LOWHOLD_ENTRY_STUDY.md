# LOWHOLD-ENTRY study: why a ramp that ends in a low hold overshoots (2026-12-25)

Measurement and remedy proposal only. No shipped source changed. Host simulation only, no kiln. Effects under 0.5 C or 0.02 cone are noise.
Scratch switches (not shipped) are in `docs/sim/data/lowhold_entry/entry_remedies_R1_R2_R3_scratch.patch.txt`
(R1 = `KILN_LHE_R1_C`, `KILN_LHE_R1_RATE`, `KILN_LHE_R1_MAXC`; R2 = `KILN_LHE_R2_KEEP`, `KILN_LHE_R2_MAXC`; R3 = `KILN_LHE_EASEMULT`),
plus the LOWHOLD-MINON switch `KILN_LHM_MINON_MS` (see LOWHOLD_MINON_STUDY.md). Drivers: `firmware/KilnFW/App/test/sim_lowhold_entry.c` (mirror loop), `docs/sim/data/lowhold_entry/run_entry.py`,
`scan_cutoff.py`, `run_rx.py` (real executor rows), `run_cones.py` (side effects). Data: `docs/sim/data/lowhold_entry/*.csv` (mirror loop) and `rx/*.csv` (real executor).
Water boils at 100 C: a 90 C candle or drying hold that passes 100 C can crack ware, so the number that matters is the reading and the hottest section passing 100 C.

## Code locations (checked against HEAD)
- Ramp-to-hold corner: `firmware/KilnFW/App/drivers/control/profile_executor.c:1856` (`s_exec.dwelling = true`, right after `s_exec.target_c == seg->target_c` at :1855).
- Integral clear and anti-windup: `pid.c:117` (first tick), `pid.c:149` (out-of-range excursion), conditional-integration freeze `pid.c:189-200`, hold floor `pid.c:205-221` (`i_floor = -fmaxf(ff_hold, 0)`).
  The loop never clears the integral at the corner; it can only be lowered by the floor, which binds only when the hold feed-forward is large.
- Feed-forward climb taper: `profile_executor_feedforward.c:341` (`zone_taper_climb_rate`), called at `profile_executor_pid_tick.c:237` and `profile_executor_feedforward.c:720`; its climb term is already 0 at arrival.
- Bootstrap-only unwind: `autotune_boot_pi_wire.c:24` (`at_bp_wire_unwind`), called from `profile_executor_at_boot_pi.c:91` only for a zone whose gains are bootstrap gains and only when a real hold follows. Stored (autotuned) gains never take it.

## Q1. Cause split (mirror loop, oracle gains, exact heater; peak of the reading over the level in the first 20 min of the hold)
- Bare thermocouple: 3.0 to 5.7 C, of which 1.0 to 2.3 C is slow (integral and lag) and the rest is pulse ripple of the 60 s window at a raised entry duty: the reading lags the setpoint 5 to 8 C at arrival, so the P term is about 0.067 against a hold feed-forward of 0.024.
- Tube plants: all slow, 0.8 to 2.1 C at 60 C/h and 1.9 to 5.6 C at 150 C/h. A ramp-tracking integral of 0.023 to 0.077 is carried into a hold that needs about 0.0002.
- Small fast plants: 0.4 to 1.7 C slow plus 0.3 to 1.1 C ripple. With the 10 s minimum on-time the ripple dominates everywhere on bare plants.
- Ideal early cut-off (relays forced off in a window before arrival, `cutoff_scan.csv`): own_tube 5.6 to 2.9 C, one_x1 4.26 to 0.23 C (90 C, 150 C/h); no gain on bare or small plants. No controller can beat this.

## Q2. Mirror loop against the real executor
Real executor rows: `sim_realexec`, one segment (rate, level, 7200 s hold), production 60 s window and 10 s minimum on-time, 6 replicates (reading-noise seed and start temperature, `run_rx.py`).
Plants: 3-zone ownerkiln nom bracket with stored gains (`rows_r6/rxfile_fire_nom_cton.txt`; env `KILN_OWNERKILN_BRACKET=nom RX_VARIANT=3 RX_KILN_MAX=1355 KILN_TUBE_KILNMAX=1355`),
one-zone ownerkiln (`rows_onez/rxfile_fire04_autotune_nom_cton_1z_mid.txt`, plus `RX_ONEZONE=1 KILN_ONEZONE=1 KILN_OWNERKILN_ONEZ_TC=mid`), owner stock tube plant (`g1slow_plants/R_0_22000.txt`).
Bare plants cannot run in `sim_realexec` (its plant is the tube / ownerkiln family); they stay mirror-loop only.
The rebuilt exe contains the switches; R1 and R2 rows differ from base (R1 changes arrival by +10 to +17 min and the peak; R2 changes the hottest section peak).

### Reading peak over the level in the first 20 min, mean / worst of 6 (C)
| Plant, level, rate | base | R1a (10 C at 30 C/h) | R1b (5 C at 15 C/h) | R2 (keep 0) |
|---|---|---|---|---|
| 3z 90, 60 | 1.9 / 2.5 | -1.0 / -0.6 | 0.0 / 0.5 | 1.9 / 2.5 |
| 3z 90, 150 | 10.7 / 12.0 | 7.3 / 8.0 | 7.2 / 8.5 | 10.7 / 12.0 |
| 3z 120, 60 | 2.0 / 2.5 | -1.0 / -0.9 | 0.0 / 0.6 | 2.0 / 2.5 |
| 3z 120, 150 | 11.9 / 12.7 | 8.0 / 8.5 | 7.8 / 8.3 | 11.9 / 12.7 |
| 1z 90, 60 | -2.8 / -2.7 | -6.1 / -5.6 | -6.3 / -5.7 | -2.8 / -2.7 |
| 1z 90, 150 | 1.2 / 1.7 | -1.8 / -1.1 | -2.4 / -1.7 | 1.2 / 1.7 |
| 1z 120, 60 | -3.4 / -3.0 | -5.8 / -5.6 | -5.9 / -5.5 | -3.4 / -3.0 |
| 1z 120, 150 | -0.4 / 0.0 | -5.3 / -4.7 | -5.7 / -5.3 | -0.4 / 0.0 |
| stock 90, 60 | 0.9 / 1.3 | 1.2 / 1.7 | 1.0 / 1.6 | 0.7 / 1.0 |
| stock 90, 150 | 4.0 / 5.0 | 1.2 / 1.6 | 2.4 / 3.5 | 4.0 / 5.0 |
| stock 120, 60 | 0.9 / 1.0 | 1.1 / 1.6 | 1.0 / 1.2 | 0.8 / 1.1 |
| stock 120, 150 | 0.9 / 1.0 | 0.9 / 1.1 | 1.2 / 1.6 | 0.9 / 1.4 |
Arrival is later by 10 min (R1a) to 15 min (R1b) at 60 C/h and by 16 to 17 min at 150 C/h (`t_arr_s` in `rx/*.csv`).

What holds from the mirror loop:
- The tube overshoot at 150 C/h is real (stock 4.0 / 5.0, mirror own_tube up to 5.6) and R1 removes most of it (stock 90/150: 4.0 to 1.2, R1b to 2.4).
- At 60 C/h the real executor overshoots only 0.9 to 2.0 C (the mirror said 0.8 to 2.1) and R1 gains nothing or goes negative; on the one-zone plant the reading never reaches the level in 20 min at 60 C/h (-2.8 base) and R1 deepens that to -6 C.
What does not hold:
- R2 (integral bleed at the corner) does nothing to the reading on the 3-zone and one-zone ownerkiln (identical numbers, same seeds) and only 0.2 C on stock 90/60; the mirror loop said 3.11 to 2.12. Not instrumented why; the likely cause is that the integral is already near the hold floor or frozen at the corner in the real executor (`pid.c:189-221`) but this was not measured.
- 3-zone 150 C/h is a different problem: the reading is 12.6 C above the setpoint BEFORE the corner (`ramp_read_over_setpoint_max`, rx csv): the mid zone leads the ramp (stored gains from a 948 C autotune are far too hot for a cold 20 to 90 C ramp, first-hour duty 1.0 pulses). The hold only inherits it. R1 does not fix this (the ramp part is 16.5 after R1, higher because the segment is longer).
- The mirror loop's bare plants are not reproduced here at all.

### Does the reading or the hottest true section pass 100 C from a 90 C hold (real executor)
| Plant | reading >= 100 C, base (first 20 min, of 6) | with R1a | with R1b | with R2 | hottest section node >= 100 C, base |
|---|---|---|---|---|---|
| 3z 90, 60 | 0 | 0 | 0 | 0 | 6 |
| 3z 90, 150 | 4 (worst +12.0) | 0 (worst +8.0, 98 C) | 0 | 4 | 6 |
| 1z 90, 60 | 0 | 0 | 0 | 0 | 6 |
| 1z 90, 150 | 0 | 0 | 0 | 0 | 0 |
| stock 90, 60 | 0 | 0 | 0 | 0 | 5 |
| stock 90, 150 | 0 | 0 | 0 | 0 | 3 |
The reading passes 100 C only on the 3-zone ownerkiln at 150 C/h (4 of 6, and then within the ramp, see above). The section node (`sensor_node_c`, the plant node that carries the thermocouple, hence includes the 60 s window pulse ripple) passes 100 C in most rows,
but its last-hour hold peak is +10 C (stock) to +20 to +25 C (ownerkiln) over the level in every row and variant, so that crossing is steady pulse ripple of the kiln wall at the thermocouple, not an entry effect, and no entry remedy changes it.
Whether ware sees that ripple is not answered by this model (the ware sits behind more mass than the sensor node).

## Q3. Ownerkiln stored gains, minimum on-time 10 / 2 / 1 s (90 C hold, 8 replicates, reading peak mean / worst in first 20 min, last-hour reading peak over the level)
| Plant | rate | 10 s | 2 s | 1 s |
|---|---|---|---|---|
| 3z | 60 | 1.9 / 2.5, last hour -0.4 | 6.4 / 6.8, +1.5 | 6.5 / 6.8, +1.6 |
| 3z | 150 | 10.2 / 12.0, -0.1 | 11.9 / 13.4, +3.2 | 11.9 / 13.4, +3.2 |
| 1z | 60 | -2.8 / -2.5, -1.3 | 0.0 / 0.5, 0.0 | 0.2 / 0.7, 0.0 |
| 1z | 150 | 1.1 / 1.7, -1.8 | 2.8 / 3.2, +0.2 | 2.9 / 3.2, +0.1 |
| stock | 60 | 0.9 / 1.3, +1.2 | 0.7 / 0.9, +0.5 | 0.8 / 1.1, +0.4 |
| stock | 150 | 4.3 / 5.3, +1.2 | 4.8 / 5.9, +0.6 | 4.8 / 5.9, +0.5 |
So the worsening of +0.9 to +1.2 C seen earlier on bootstrap gains remains and is larger on stored gains: +1.6 to +4.5 C on the 3-zone plant (60 C/h: 1.9 to 6.4), +1.7 to +2.8 C on the one-zone, about 0 to +0.5 on the stock plant.
Why (one 3z row, mean of the last 3 h of the 60 C/h hold): commanded duty is the same (0.090 / 0 / 0.04 against 0.090 / 0 / 0.036) but the reading mean is 1.0 to 1.7 C higher at 2 s than at 10 s (89.6 / 90.7 / 89.5 against 88.7 / 88.9 / 88.3).
At the 10 s minimum a sub-10 s pulse is not delivered at the commanded rate, which in these rows under-delivers heat; at 2 s the stored feed-forward (fitted at 948 C, too high at 90 C) is delivered in full and the hold sits 1 to 2 C above the level for the whole hold, and the entry peak adds to it.
This is an inference from one trace and the duty means, not a bisected cause (the heater counters were not compared). It also shows that the 10 s minimum is currently masking a stored-gain feed-forward error at low temperature, not only costing accuracy.

## Q4. Side effects (R1 and R2 are scoped to targets up to 250 C)
- `sim_realexec` self-check, run three times (no switch, R1a on, R2 keep 0 on): 107 `ok` lines, 0 FAIL, outputs identical apart from wall time (diff empty).
- `sim_witness`: the built exe contains none of the switch strings (it does not link the executor or heater code), so it cannot move. Its three runs (no switch, R1, R2) were compared line by line while running: the first 971 output lines are byte-identical; the runs were stopped before their end (they take over 15 min), so no final verdict line was compared.
- Cone runs (3 replicates each, `rx/cones.csv`; cone error bot/mid/top, end time):
| Plant | Profile | base | R1a | R2 |
|---|---|---|---|---|
| 3z | cone 04 + candle 90 | +0.18 +0.11 -0.08, 12 h 08 min | same cone, 12 h 17 min | +0.18 +0.12 -0.08, 11 h 59 min |
| 3z | plain cone 04 | +0.18 +0.11 -0.08, 10 h 05 min | identical | identical |
| 3z | cone 6 | -0.10 -0.02 -0.90, 16 h 13 min | identical | identical |
| 1z | cone 04 + candle 90 | 0.00, 10 h 45 min | 0.00, 10 h 56 min | 0.00, 10 h 41 min |
| 1z | plain cone 04 / cone 6 | 0.00, 8 h 35 min / +0.07, 10 h 21 min | identical | identical |
| stock | cone 04 + candle 90 | +0.30 +0.35 +0.30, 8 h 45 min | same cone, 8 h 55 min | +0.29 +0.35 +0.30, 8 h 46 min |
| stock | plain cone 04 / cone 6 | +0.31 +0.37 +0.33, 7 h 04 min / +0.19 +0.22 +0.21, 9 h 10 min | identical | identical |
Only profiles with a low hold change, by construction. R1 adds 9 to 11 min to a candle firing, no cone change; R2 changes the end time by -9 to +1 min (3z candle 11 h 59 vs 12 h 08, one replicate-sized effect), no cone change.
The 3-zone cone 6 bottom zone -0.90 is the existing baseline, not an effect of the switches.

## Recommendation (ranked; for the coordinator to decide)
1. R1, setpoint easing over the last 5 to 10 C of a ramp into a hold at or below 250 C (30 C/h over 10 C, or 15 C/h over 5 C): the only remedy that works in the real executor, on the tube plants at 150 C/h (stock 4.0 to 1.2; 3z reading 10.7 to 7.3, no longer reaching 100 C), with identical results elsewhere and a cost of 10 to 17 min per candle hold. It is useless or harmful at 60 C/h (one-zone arrives 3 to 6 C low) and does not fix the 3-zone mid-zone ramp lead.
   Option: apply it only when the ramp rate exceeds the easing rate by a margin (150 C/h), which removes the 60 C/h cost and the one-zone undershoot.
2. Fix the 3-zone cold-start ramp lead on its own (reading 12.6 C above the setpoint before the corner at 150 C/h): this is the 100 C risk and it is a ramp problem (stored gains fitted at 948 C used at 20 to 90 C), not a hold-entry problem.
3. R2 (integral bleed): drop; no effect in the real executor on ownerkiln, 0.2 C on stock. R3 (wider feed-forward taper): drop, worse in the mirror loop.
4. Treat a smaller minimum on-time only together with a low-temperature feed-forward correction for stored gains (Q3): alone it is +1.6 to +4.5 C worse on the 3-zone plant.

## What no controller can fix
The ideal early cut-off still leaves 2.9 C on own_tube and the reading lags the section by 5 to 8 C at arrival on a bare thermocouple, so some of the first-20-min peak is the plant's stored heat. The sensor node ripple (+10 to +25 C over the level on every hold, entry or not) is the 60 s window at a pulse the plant sees; only a shorter window changes it (WINDOW-BY-KILN-SPEED row).

## Limits
- Host simulation, tube / ownerkiln family only in the real executor; bare thermocouple kilns are mirror-loop only.
- 6 replicates (8 for Q3) varying only reading noise and start temperature; the heater window phase is not independently randomised. A limit cycle can still hide a spread.
- The R2 null in the real executor and the Q3 cause are inferred, not bisected.
- `sim_realexec` build log of the previous builder (`hb_build2.log`) was not read; the new build (compile ok, the build script's 300 s self-check timeout, then the self-check was run directly and passed) is the one used.
