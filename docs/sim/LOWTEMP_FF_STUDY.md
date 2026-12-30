# LOWTEMP-FF study: where the feed-forward over-delivers at 20 to 120 C (2026-12-25)

Measurement and design only. No shipped source changed. Host simulation only, no kiln. Effects under 0.5 C or 0.02 cone are noise.
Scratch switches (default off, not shipped) are in `docs/sim/data/lowtemp_ff/lowtemp_ff_candidates_scratch.patch.txt` (apply to `profile_executor_feedforward.c` and `sim_realexec.c`; adds the trace `RX_TRACE3` and
`KILN_LT_CLIMB_X`, `KILN_LT_HOLD_X`, `KILN_LT_MAXC`, `KILN_LT_ZMASK`, candidate A `KILN_LT_A_SMIN`, candidate B `KILN_LT_B_MARGIN` / `KILN_LT_B_MULT`, candidate C `KILN_LT_C_GAIN` / `KILN_LT_C_BAND` / `KILN_LT_C_MIN`).
Rerun: build with `build_host_tests.ps1 -OutDir <dir> -Only sim_realexec` (patch applied), then in `docs/sim/data/lowtemp_ff/`: `run_split.py` (Q1), `q1_sweep.sh`, `q2.sh <base|A250|B250> <rates>` and `q2_table.py` (Q2, Q5), `cand_sweep.sh`, `cand_b.sh`, `cand_c.sh` (screens), `run_price.py` (Q4), `q1_table.py`.
Plants: ownerkiln 3-zone nom with stored gains (`rows_r6/rxfile_fire_nom_cton.txt`), high bracket, one zone (`KILN_ONEZONE=1`), and the three stock tube plants (`g1slow_plants/R_0_22000`, `R_1_22000` fast, `R_2_33000` slow). Rows: one segment (rate, level, 7200 s hold), 60 s window, 10 s minimum on-time, 2 replicates (3 for the first screens), reading noise seed and start temperature varied.

## Result in one paragraph
The excess is the climb part of the feed-forward (rate x tau / K), about twice what the ownerkiln plant needs between 20 and 90 C, delivered from the first minutes of the ramp; the mid zone's reading passes its setpoint from 20 to 40 C on and is 11 to 14 C ahead at 60 to 70 C. By the time the zone reaches the hold the heat is already stored: the hold itself adds about 1 C. Both candidates that fix this plant (A, B) make the stock, fast and slow tube plants 5 to 10 C worse at 100 and 150 C/h; candidate C fails the same way. No candidate passes the "helps by half without cost" test on every plant, so none is recommended. What the user should do today: ramp into a hold at or below 120 C at 60 C/h or slower.

## Q1. Cause split (3-zone ownerkiln nom, stored gains from a 948 C autotune, real executor, replicate 0)
Per zone, mean over the 60 s windows of the ramp (readings above 25 C) and of the first 30 min of the hold. Terms are the controller's own breakdown (`last_pid_terms`, `duty_breakdown`); the plant's true hold need is the duty at which the plant's steady state holds that zone at its current reading (`sim_kiln_steady_state`). Full table `q1_table.py` (`split_*.txt`, `split/*.csv`).
Mid zone (zone 1, the J7 zone; the one that runs ahead):
| hold, rate | P | I | FF hold | FF climb | duty | true hold need | hold 0-30 min duty (true need) | reading over level at arrival, peak in 30 min |
|---|---|---|---|---|---|---|---|---|
| 90 C, 60 C/h | -0.036 | -0.005 | 0.008 | 0.192 | 0.160 | 0.053 | 0.008 (0.066) | +1.6, +1.6 |
| 90 C, 100 C/h | -0.068 | -0.004 | 0.009 | 0.311 | 0.248 | 0.064 | 0.000 (0.091) | +7.5, +7.8 |
| 90 C, 150 C/h | -0.073 | -0.002 | 0.009 | 0.440 | 0.375 | 0.066 | 0.000 (0.102) | +10.9, +12.0 |
| 120 C, 60 C/h | -0.037 | -0.007 | 0.012 | 0.195 | 0.163 | 0.065 | 0.009 (0.085) | +1.9, +1.9 |
| 120 C, 100 C/h | -0.075 | -0.007 | 0.012 | 0.319 | 0.249 | 0.082 | 0.000 (0.107) | +7.1, +7.3 |
| 120 C, 150 C/h | -0.090 | -0.005 | 0.013 | 0.461 | 0.379 | 0.086 | 0.000 (0.128) | +12.2, +12.7 |
- Which part: the FF climb (0.19 to 0.46). P is already cutting 0.04 to 0.09 of it (the reading is ahead); I is about 0 (not the cause, as the earlier study found for R2). The FF hold part is 0.01 against a true need of 0.05 to 0.13: it UNDER-delivers (stored K from 948 C, no loss model on zones 0 and 1). Raising it (hold x2, x3) makes the overshoot worse (3.8 and 5.9 at 60 C/h, 13.1 and 14.6 at 150 C/h, against 1.9 and 11.3), so the hold part is not the cause.
- Size of the climb excess (oracle sweep, climb part multiplied below 250 C, 90 C hold, 3 replicates, `q1_sweep.out`): x1.0 gives +1.9 / +11.3 C at 60 / 150 C/h (ramp lead 5.3 / 13.6 C); x0.75 gives -2.3 / +3.8; x0.6 -1.3 / +0.2; x0.5 -0.5 / -0.1 (ramp lead -0.1 / -0.4); x0.4 +0.3 / +0.7. The plant needs about half the stored climb term between 20 and 90 C.
- From what temperature: the mid reading is first above its setpoint at 20 to 40 C (300 to 720 s into the ramp) in all three rates; the lead peaks at +4.9 / +11.6 / +14.1 C (60 / 100 / 150 C/h) around a 60 to 70 C reading, then falls as the taper and P cut the duty.
- Neighbours (mask test, climb x0.5, 150 C/h, 90 C; `split_mask*.txt`): halving only the mid zone's climb leaves the mid at -3.0 C; halving only the bottom and top leaves the mid at +10.9 C against +12.0 with nothing halved. Neighbour heating adds about 1 C; the mid zone's own climb term is the rest. No coupling coefficients are stored for this plant (coupling correction 0.000).
- Delay: in the mid zone the commanded duty is 0.000 for the whole first 30 min of the 100 and 150 C/h holds and the reading still peaks 0.3 to 1.1 C above its value at arrival. About 90 to 95 percent of the peak is already in the reading when the setpoint arrives; the part after arrival is heat in elements and bricks. The root is the ramp, not the corner (this agrees with the earlier study's R1/R2/R3 negative results).
- The bottom zone is the other way: reading 3 to 4 C below the level at arrival, hold duty 0.13 to 0.17 against a true need 0.08 to 0.12.
Limit: the plant is fitted only to 598 C and its cold behaviour to one run; the "true need" is the plant's, not the kiln's.

## Q2. Is it general? (overshoot of the reading over the level in the first 20 min, mean of 2, worst in brackets, base = today)
| plant | 90 C 60 | 90 C 100 | 90 C 150 | 120 C 60 | 120 C 100 | 120 C 150 |
|---|---|---|---|---|---|---|
| ownerkiln 3z nom | +2.0 (2.5) | +8.1 (8.2) | +11.7 (12.0) | +2.0 (2.1) | +7.5 (7.6) | +12.4 (12.7) |
| ownerkiln 3z high | +0.7 (0.8) | +6.4 (6.4) | +9.8 (10.2) | +0.9 (1.5) | +6.5 (6.6) | +10.6 (10.9) |
| ownerkiln one zone | -3.0 (-2.9) | -1.6 (-1.6) | +1.3 (1.5) | -3.4 (-3.3) | -2.4 (-2.3) | -0.6 (-0.2) |
| stock tube (R_0_22000) | +0.8 (1.0) | +0.9 (1.0) | +2.2 (2.3) | +1.3 (1.4) | +0.8 (0.8) | +1.1 (1.2) |
| small fast tube (R_1_22000) | +1.1 (1.2) | +1.2 (1.3) | +1.4 (1.8) | +1.1 (1.5) | +1.2 (1.3) | +1.6 (1.7) |
| large slow tube (R_2_33000) | +0.6 (0.6) | +0.8 (0.8) | +4.4 (4.6) | +0.7 (0.7) | +1.3 (1.4) | +1.3 (1.4) |
Negative = the reading has not reached the level 20 min after the setpoint did (the one-zone plant arrives 2 to 3 C low, no overshoot). All plants use autotune-stored gains from the rows files; the reading reached 100 C only in the 90 C rows of the 3-zone nom plant at 150 C/h (2 of 2). The over-delivery is specific to the two 3-zone ownerkiln plants (zones 0 and 1 have no loss model). Full rates 30 to 150 in `q2_base.out`.
Not covered: a small fast BARE-thermocouple kiln (the real executor's plant is the tube or ownerkiln family; bare plants are mirror loop only, and the mirror loop does not carry these candidates) and a set autotuned at a low level (300 C): no such stored set exists in the repository and no autotune at 300 C was run; candidate A's anchor is the stored fit temperature, so a 300 C set would move its shape (not measured). The "small fast" and "large slow" rows are the stock fast and slow tube presets. Rows with 30 C/h on the 3-zone nom plant did not arrive within the 6 h cap (NA).

## Q3. Candidates (each below 250 C only in the price rows; no new user setting)
- A, fixed shape: climb x (smin + (1 - smin) x u), u = (T - ambient) / (fit temperature - ambient) clamped 0..1, smin 0.45 (1.0 at the fit temperature, 0.5 at 90 C, 0.6 at 300 C on a 948 C fit).
- B, predicted overshoot: cut the climb to 0 while the reading, carried on at its present rate through the zone's stored dead time, would pass the setpoint by more than 1 C. Uses K, tau (via the climb), dead time, reading and its filtered rate.
- C, learned: a per-zone scale of the climb term shrinks while the reading is ahead of the setpoint (gain per C s) and grows back when behind.
Rejected early: widening the taper window (R3 of the earlier study, worse in the mirror loop); C with gain 5e-5 (90 C 150 C/h: +3.2) and 2e-4 (-3.0 then +1.6 at 120 C), non-monotone, ramp lead 5.9 to 9.5 C remains, and with band 2 C / gain 3e-4 it worsens the stock plant (+4.3 / +4.8 at 100 / 150 C/h against +0.9 / +2.2); A smin 0.30 (3.8 at 120 C 150 C/h, one 60 C/h row never arrived).
Reading peak over the level, first 20 min, mean of 3 (3-zone nom): A smin 0.45: 90 C -0.4 / +0.2, 120 C +1.3 / +2.3 at 60 / 150 C/h. B (1 C, x1): 90 C -1.0 / +0.2, 120 C +0.5 / +1.6.
Across plants (2 replicates, restricted below 250 C):
| plant, rate | base 90 C | A 90 C | B 90 C | base 120 C | A 120 C | B 120 C |
|---|---|---|---|---|---|---|
| 3z nom, 100 / 150 | +8.1 / +11.7 | -0.5 / +0.1 | -0.1 / +0.4 | +7.5 / +12.4 | +1.7 / +2.2 | +1.1 / +1.7 |
| 3z high, 100 / 150 | +6.4 / +9.8 | 0.0 / +0.7 | +0.6 / +1.4 | +6.5 / +10.6 | +2.1 / +3.0 | +2.1 / +2.8 |
| one zone, 100 / 150 | -1.6 / +1.3 | -3.9 / -2.4 | -2.8 / -1.9 | -2.4 / -0.6 | -2.1 / -1.6 | -1.4 / -1.1 |
| stock, 100 / 150 | +0.9 / +2.2 | +6.8 / +4.2 | +7.8 / +11.6 | +0.8 / +1.1 | +1.4 / +5.3 | +7.5 / +11.0 |
| small fast, 100 / 150 | +1.2 / +1.4 | +5.3 / +2.2 | +7.2 / +11.0 | +1.2 / +1.6 | +1.7 / +5.3 | +7.5 / +10.8 |
| large slow, 100 / 150 | +0.8 / +4.4 | +2.2 / +11.2 | +8.4 / +7.0 | +1.3 / +1.3 | +6.9 / +7.3 | +9.2 / +7.7 |
Both fix the two 3-zone plants (11.7 to 0.1 or 0.4) and hurt every tube plant at 100 and 150 C/h by +2 to +10 C: the tube plants' stored climb term is about right, and cutting it leaves the zone behind, so the integral and P catch up and overshoot. The 60 C/h rows (not shown, `q2_A250.out`, `q2_B250.out`) are within 1.5 C of base except big slow (A +1.7, B +4.2 at 90 C).

## Q4. Price (candidates restricted to targets up to 250 C, 2 replicates; `price/price2.csv`, `price1.out`, `price2.out`)
Cone error per zone bottom / mid / top (cone), end time, trips, first-2-h largest lag (setpoint minus reading, C):
| plant, profile | base | A | B |
|---|---|---|---|
| 3z nom (sensors on or off, identical), cone 04 + candle 90 | +0.18 +0.11 -0.08, 12 h 09, 0, 5.6 | +0.18 +0.14 -0.07, 11 h 51, 0, 11.7 | +0.18 +0.13 -0.07, 11 h 42, 0, 4.9 |
| 3z nom, cone 6 | -0.08 0.00 -0.89, 16 h 14, 0, 8.4 | -0.06 +0.02 -0.85, 16 h 14, 0, 15.5 | -0.07 +0.01 -0.86, 16 h 12, 0, 11.5 |
| 3z high, cone 04 + candle 90 | +0.22 +0.14 -0.11, 17 h 24, 0, 5.4 | +0.22 +0.17 -0.11, 16 h 22, 0, 12.3 | +0.22 +0.16 -0.11, 16 h 23, 0, 5.0 |
| 3z high, cone 6 | -5.11 -5.15 -6.45, 14 h 39, 0, 8.5 | -4.91 -4.93 -6.17, 14 h 42, 0, 15.5 | -4.96 -4.97 -6.20, 14 h 41, 0, 11.6 |
| one zone, cone 04 + candle 90 | 0.00, 10 h 46, 0, 7.9 | -0.01, 10 h 34, 0, 8.1 | -0.01, 10 h 29, 0, 4.6 |
| one zone, cone 6 | +0.07, 10 h 21, 0, 5.9 | +0.07, 10 h 20, 0, 11.6 | +0.07, 10 h 20, 0, 11.2 |
The cone 6 first-2-h lag and ramp lock seconds of the first segment (3z nom base 20250 s, A 18940, B 18645; one zone 5940, 5850, 5810) are the guard margins to watch: guard 4 trips on a 30 C drift for 600 s and no trip occurred. Cone errors moved by at most 0.04 cone except 3z high cone 6 (+0.2 cone in the better direction; that plant misses cone 6 by 5 cones in base, a limit of the stored set, not of this study). The first-2-h lag grows by 3 to 7 C for A and for B on cone 6 (more climb is withheld), B is unchanged on the candle profile. Not restricted to 250 C, A and B moved cone 6 up to +0.25 cone and tripped guard 4 four times per replicate on the 3z high plant (`price1.out`), so the scope limit is needed.
Wrong K (3z nom, 90 C hold, 2 replicates, `kwrong.out`), reading peak over the level at 60 / 150 C/h: K x0.67 (FF too large): base +12.5 / +18.5 (reading at 100 C or more in all 4 rows), A -1.2 / +4.2, B -0.5 / +1.6. K x1.5: base -2.4 / +1.2, A +0.4 / +0.7 (one 60 C/h replicate never arrived), B -1.2 / -0.2. So B protects against an over-estimated K very well, but see Q3 for the tube plants.
Switch off: the `sim_realexec` self-check passes (0 failed) with the patch applied and no switch set; every multiplier is exactly 1.0 and the other branches are skipped. The other standard sims were not rerun (nothing is shipped).

## Q5. Advice for the user today (reading peak over a 90 C or 120 C hold, first 20 min, base)
At 60 C/h or slower the worst overshoot on every plant is 2.5 C (3-zone nom 90 C) and the 3-zone peak is 92.5 C; at 80 C/h the 3-zone plants reach +5.9 C (95.9 C) and at 100 C/h +8.2 C (98.2 C); the stock, fast and slow tube plants stay under 3 C up to 120 C/h (slow: +4.4 at 150). So one sentence holds for all plants: "Ramp into a hold of 120 C or lower at 60 C/h or slower; faster ramps can overshoot the hold by 5 to 12 C on a three-zone kiln, and water in the ware boils at 100 C". The one-zone plant stays 1 to 3 C low at 60 C/h (it arrives late, no overshoot). Cost of the rule: a ramp from 8 C to 90 C takes 80 min at 60 C/h against 33 min at 150 C/h. Per kiln size, tube kilns tolerate 100 to 120 C/h (peak under 100 C and overshoot under 3 C except the slow preset at 150).

## Recommendation
No candidate is built. A and B fix the plants that have the fault and break the plants that do not; the stored model does not say which kind a kiln is (the 3-zone ownerkiln zones 0 and 1 carry no loss model, the stock plants' zone 0 does not either). Options for the owner: (1) documentation sentence above only (no code); (2) cap the setpoint rate to 60 C/h for the last part of any ramp whose target is at or below 120 C (the 60 C/h rows are the measured result: all plants under 2.5 C, +47 min on an 8 to 90 C ramp); (3) a loss model fitted at the low level (a low-level autotune stage) so that the climb term is scaled with data instead of a shape; not measured here.

## Limits
Host simulation; plant fitted only to 598 C, its cold behaviour to one run; 2 to 3 replicates varying reading noise and start temperature (heater window phase not independent); the true hold need is the plant's steady state at the current reading, the climb need is inferred from the oracle sweep, not measured directly (sim_kiln_slowest_tau does not apply to the ownerkiln plant). Small fast bare thermocouple kiln and the 300 C autotune set not run (see Q2). The high-bracket cone 6 rows miss the cone by 5 in base. The `kilnctl_sim_credibility_gate_closedloop` host test failed to build in this worktree (a compile signal, unrelated to the study files, cause not investigated).
