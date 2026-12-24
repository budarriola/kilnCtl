# ATLOW: the all-zones autotune when the kiln cannot reach the stated temperature in time (host sim, 2026-12-23)

Measurement and recommendation only. No firmware behaviour changed in the committed tree. Base: ATHIGH study commit 5a505d528 (origin/dev 6d10f2de8 plus the ATHIGH study). Drivers and data in `docs/sim/data/athigh/` (`atlow_*`). Scratch (raw per-row logs, the exe builds) in `C:\wt\atlow_out`, not committed. Plants, row classes (A accepted at the stated level, L accepted but lowered, B blocked by a flag, S checkpoint stop, N not done) and the cone scoring are those of `ATHIGH_STUDY.md` sections 1 and 2; all numbers below come from its 126 main rows and 56 x2/x3 rows plus the new runs named in each section. The engine code run is the real `autotune_engine_allzones*.c` on the sim plant (the hand-mirror harness `sim_tube_study ownerreal`), as in ATHIGH.

Scoring: cone offsets are the h10 arm of the cone 6 and cone 10 firing sims, per zone (bottom / middle / top); target +/-0.35 cone; a firing with count-mode guard trips is called out. "Control" = the same plant at the 910 C default.

## 0. Summary
1. Lowering by the climb detector does NOT spoil the measurement. On the slow plant with the weak top element (0.70), the gains from the stated-1220 run lowered to 1031 C fire cone 6 at +3.35 / +3.36 / +1.36 and cone 10 at -0.32 / -0.31 / -1.55 with 65 and 114 guard 1 trips (count mode). The run stated at 1031 C (taken there by intent) gives the same numbers to 0.01 cone, and so does the 910 C default run. The fault is the plant: the top zone's true hold duty is 0.979 at 1200 C and 1.5 at 1285 C, so a cone 6 firing (1222 C) needs about 1.1 (interpolated), more than full power; no gains can fire that kiln. The same holds for the other lowered plant (slow, stock top, lowered to 1136 to 1139 C): identical cone offsets to the 910 C control (cone 6 -0.07 / +0.18 / -0.20, cone 10 +1.14 / +1.42 / -0.37, the known slow-kiln cone 10 over-fire).
2. Acceptance rules for a lowered result (section 2): over the 126 main rows 8 lowered results are accepted today; none is better or worse than its own 910 C control by more than 0.21 cone. Three rules and their tables are below; the cheapest correct one is "accept, with a plain notice" (R0 plus text), the most selective is R3 (refuse only a zone whose loss model needs more than 0.95 of full power at 1200 C). The checkpoint stop with no result is a different stop from the one the owner decision bans, but 30 of its 38 rows (2 of 9 main, 28 of 29 x2/x3) were decided from an UNCONVERGED checkpoint, so the decision's intent is partly violated.
3. The start estimate is short by 2.7 h on average (worst -5.9 h) and is blind to the plant. The estimate re-made at the checkpoint has a mean absolute error of 1.4 h; the start estimate with the remaining legs scaled by the first leg's measured slowness, 1.2 h. No pre-start estimate from wizard size and power could be measured (section 3). Planned lowering at the first checkpoint (c, spliced from the grid, not simulated) turns 22 of the 63 no-result main rows into accepted results; refusing at the start with a perfect plant-aware estimate (a, an upper bound no real estimate reaches) saves the hours but no results.
4. x2 and x3 (section 4): nothing makes a well-firing accepted result on these plants. The best combination (dwell floor 45 min only when the full dwell no longer fits, plus accepting relay-skipped and budget-lowered results) turns 1 accepted result of 24 rows into 4 (conditional dwell alone) and 9 of 24 with the budget window opened 4 h earlier; 0 of them fire within 0.35 cone, and the 4 h window changes 75 of 126 main rows, 28 of them accepted ones. Recommendation: the conditional dwell floor and accepting the relay-skipped result, the earlier budget window not.
5. Guard 4 in the settle (section 5): not reproducible in the engine's own schedule. 0 guard 4 trips in the autotune of any of the 252 mirror rows (126 plain, 126 with the guard 1 current relief), including slow and nominal x1 plants at 1100, 1200 and 1250 C. The real executor could not be driven with the engine's heat-up (not supported by the sims); the finding stays open for the real executor only.

## 1. Question 1: quality of a lowered test (defect 3)
Reproduced. Method: `sim_tube_study` part `ownerreal`, slow variant, mass 22000 J/C (x1), three Top element ratios (stock 0.855, 0.70, 1.0), stated T_test 910 (control), 1025, 1031, 1033 (the levels the climb detector ended at), 1100, 1136, 1138, 1139, 1200, 1220, 1250, 1290: 36 rows, `atlow_run.py --grid q1 --firing` (~25 s a row), data `atlow_q1.csv`. The three runs asked for, slow x1 Top 0.70:

| | (i) stated 910 (default) | (ii) stated 1031 (taken there by intent) | (iii) stated 1220, lowered to 1031 by the climb detector |
|---|---|---|---|
| flags | none blocking | none blocking | HR_FIRED (T_taken 1031) |
| run time | 12.02 h | 13.19 h | 13.00 h |
| checkpoint at (tick) | 21231 s | 23791 s | 28171 s |
| settle length | 7523 s | 6396 s | 5590 s |
| dwell | 6000 s | 5400 s | 5400 s |
| longest stretch at the duty rail | 2530 s | 5630 s | 5080 s |
| top zone alpha / beta (loss model) | 6.02e-4 / 9.22e-14 | 6.03e-4 / 8.9e-14 | 6.21e-4 / 8.3e-14 |
| top zone hold duty at 1200 C: model / true | 1.144 / 0.979 | 1.131 / 0.979 | 1.124 / 0.979 |
| top zone hold duty at 1285 C: model / true | 1.304 / 1.500 | 1.288 / 1.500 | 1.275 / 1.500 |
| bottom / middle hold duty at 1285 C model vs true | 0.981 / 0.926; 0.960 / 0.965 | 0.923 / 0.926; 0.928 / 0.965 | 0.905 / 0.926; 0.934 / 0.965 |
| cone 6 (h10 arm) bot / mid / top | +3.35 / +3.36 / +1.36 | +3.35 / +3.36 / +1.36 | +3.35 / +3.36 / +1.36 |
| cone 10 (h10 arm) | -0.32 / -0.31 / -1.55 | -0.32 / -0.32 / -1.55 | -0.32 / -0.32 / -1.55 |
| guard 1 trips in the firings (count mode) | 64 and 113 | 65 and 114 | 65 and 114 |
| first firing trip | cone 6 firing at 11.8 h, zone 3 (top) | 11.60 h, zone 3 | 11.59 h, zone 3 |

(ii) is as bad as (iii) and (i) is as bad as both. Over the 12 levels of this plant the cone 6 offsets are +3.35 / +3.36 / +1.36 and cone 10 -0.32 / -0.31 / -1.55 on every row (the 910 C row and every lowered row), and the loss model's top zone is high by 0.15 (1200 C) in every row. So the lowering does not move any measured quantity by more than 0.04 in hold duty (the spread of the top zone's 1200 C model across the 12 levels is 1.106 to 1.144); settle (5.6 to 7.5 ks), dwell (5.4 to 6.0 ks) and the time spent at the rail are the same order in all three. The cause is in the plant and is not the lowering: the top element is 0.70 of the middle, the plant's true hold duty of the top zone is 0.979 at 1200 C and 1.5 at 1285 C (more than full power; about 1.1 at the cone 6 peak of 1222 C by interpolation, not measured there). A cone 6 firing cannot be held by the top zone at any gains: it ends in guard 1 "heating failed" trips from 11.6 h on, the firing takes 27 h and the other zones sit hot for hours, which is the +3.35 cone. The loss model sees it: its top zone hold duty at 1200 C is 1.12 to 1.14 (above 1) in all rows.

Second lowered plant, slow x1 stock Top (stated 1220 / 1250 / 1290 lowered to 1139 / 1136 / 1138): cone 6 -0.07 / +0.18 / -0.20 and cone 10 +1.14 / +1.42 / -0.37 in all rows including the 910 C control and the runs stated at 1138 (cone 6 within 0.05 of the control except two rows, stated 1136 and 1139: middle zone +0.31 and +0.35 ; stated 1136 ended with the relay skipped for time at 15.7 h, stated 1139 at 14.4 h). The lowered 1250 row has +0.41 in the middle zone (control +0.20): the worst difference caused by a lowering is 0.21 cone. Cone 10 over-fires +1.4 at every level on this plant (known slow-kiln finding). Stated-1138 and stated-1220 (lowered to 1139) rows differ only in when the checkpoint was done (24891 s against 26441 s, a 918 C against a 788 C checkpoint temperature).

Slow x1 Top 1.0 (control for a healthy top): stated 910 to 1220 all fire -0.17 / 0.00 / 0.00 (cone 6), -0.77 / -0.01 / -0.01 (cone 10); at 1136 to 1139 and 1250 to 1290 the run is not accepted (relay swing guard, relay skipped; defect 1 of ATHIGH).

Answer: (ii) is bad exactly where (iii) is bad and where the control is bad, so the fault is testing on that plant, not the lowering. No quantity measured differs because of the lowering (zones were settled and the dwell not cut in every lowered row; the loss model is the same within 0.04 hold duty). What the lowering does cost is time (a higher checkpoint, 0.4 to 1.5 h) and an unannounced result.

Recommendation 1: do not change how a lowered test is measured. Keep the plain-words notice of ATHIGH defect 3 (stated X, taken Y), because the owner asked for the stated level; the proposed wording is below. Additionally, when a zone's model predicts a hold duty above 1.0 at 1200 C (the sim's weak-top case), say so, because no gains fire such a kiln; this is a plant warning, independent of lowering (it also appears at 910 C: the control row of this plant has +3.35 too). Cost: one text entry and one comparison in the result text; no change to the measurement.

## 2. Question 2: which lowered results should be accepted
Rules (measurable at the end of the run, none uses a stored normal current): R0 accept, as today (with the plain notice of Q1); R1 accept only when the lowering (stated minus taken) is at most 100 C; R2 never accept a lowered result (the notice names the stated and taken levels); R3 accept when every tuned zone's own loss model gives a hold duty at 1200 C of at most 0.95 (no zone is at its rail at the cone 6 level), else not. "Lowered" = HR_FIRED with the taken level more than 10 C under the stated one. Script `atlow_rules.py` (data: the main and x2/x3 grids of ATHIGH). "Worse than control" = the same plant at 910 C accepted and the lowered row worse by more than 0.35 cone.


### main grid (126 rows): 126 rows, 63 accepted today, 8 of them lowered by more than 10 C

Accepted and not lowered: 55 rows; cone 6 within 0.35 on 45, cone 10 within 0.35 on 33.

| rule for a lowered result | lowered accepted | of those cone 6 within 0.35 (all zones) | cone 10 within 0.35 | firing trips | worse than the same plant at 910 C by > 0.35 cone (cone 6 / cone 10) | accepted in total |
|---|---|---|---|---|---|---|
| R0 today (accept) | 8 | 2 | 0 | 5 | 0 / 0 | 63 |
| R1 lowering <= 100 C | 2 | 1 | 0 | 1 | 0 / 0 | 57 |
| R2 never (lowered = not accepted, plain warning) | 0 | 0 | 0 | 0 | 0 / 0 | 55 |
| R3 every zone's loss model hold duty at 1200 C <= 0.95 (no zone at its rail at the cone 6 level) | 3 | 2 | 0 | 0 | 0 / 0 | 58 |

### x2 / x3 grid: 56 rows, 1 accepted today, 0 of them lowered by more than 10 C

Accepted and not lowered: 1 rows; cone 6 within 0.35 on 0, cone 10 within 0.35 on 0.

| rule for a lowered result | lowered accepted | of those cone 6 within 0.35 (all zones) | cone 10 within 0.35 | firing trips | worse than the same plant at 910 C by > 0.35 cone (cone 6 / cone 10) | accepted in total |
|---|---|---|---|---|---|---|
| R0 today (accept) | 0 | 0 | 0 | 0 | 0 / 0 | 1 |
| R1 lowering <= 100 C | 0 | 0 | 0 | 0 | 0 / 0 | 1 |
| R2 never (lowered = not accepted, plain warning) | 0 | 0 | 0 | 0 | 0 / 0 | 1 |
| R3 every zone's loss model hold duty at 1200 C <= 0.95 (no zone at its rail at the cone 6 level) | 0 | 0 | 0 | 0 | 0 / 0 | 1 |

### the lowered rows

| plant | stated | taken | lowering | hold 1200 model (max zone) | worst cone 6 / cone 10 (h10) | firing trips | same plant at 910: cone 6 / cone 10 |
|---|---|---|---|---|---|---|---|
| slow x22000 Top 0.7 | 1100 | 1031 | 69 | 1.13 | 3.36 / 1.55 | yes | 3.36 / 1.55 |
| slow x22000 Top 0.7 | 1200 | 1033 | 167 | 1.11 | 3.36 / 1.55 | yes | 3.36 / 1.55 |
| slow x22000 Top stock | 1220 | 1139 | 81 | 0.92 | 0.20 / 1.42 | no | 0.20 / 1.42 |
| slow x22000 Top 0.7 | 1220 | 1031 | 189 | 1.12 | 3.36 / 1.55 | yes | 3.36 / 1.55 |
| slow x22000 Top stock | 1250 | 1136 | 114 | 0.92 | 0.41 / 1.43 | no | 0.20 / 1.42 |
| slow x22000 Top 0.7 | 1250 | 1031 | 219 | 1.13 | 3.36 / 1.55 | yes | 3.36 / 1.55 |
| slow x22000 Top stock | 1290 | 1138 | 152 | 0.92 | 0.22 / 1.42 | no | 0.20 / 1.42 |
| slow x22000 Top 0.7 | 1290 | 1025 | 265 | 1.11 | 3.36 / 1.55 | yes | 3.36 / 1.55 |

Reading: all 8 lowered results sit on two plants (slow x1 with Top 0.70, 5 rows, taken at 1025 to 1033 C; slow x1 stock Top, 3 rows, taken at 1136 to 1139 C), lowered by 69 to 265 C. None is worse than its own 910 C control by more than 0.21 cone, so the lowering never costs quality; the 5 weak-top rows all fire cone 6 at +3.36 and trip guard 1 in the firings, as their 910 C control does. No lowered result exists on the x2/x3 plants (every x2/x3 end is a reach stop, a budget stop or a checkpoint stop; section 4).
- R0 accepts all 8: 2 fire cone 6 within 0.35 (two of the three stock-top rows; the third is 0.41) and 0 fire cone 10 within 0.35 (the slow-kiln cone 10 over-fire, +1.4, also at 910 C); 5 trip guard 1 in the firing (the weak-top rows). Accepted in total 63.
- R1 (<= 100 C) accepts 2 (one of each plant: the stock-top 1220 row lowered by 81 C, and the weak-top 1100 row at 69 C): 57 accepted in total; the rule is arbitrary: the 69 C weak-top row fires like the 265 C one.
- R2 accepts none: 55 accepted in total; it throws away 3 results that fire like their controls.
- R3 accepts 3 (the stock-top rows, loss model hold duty 0.92 at 1200 C) and refuses the 5 weak-top rows (1.11 to 1.13): 58 accepted in total, none with firing trips. It is the only rule that separates the good from the bad lowered rows, because the cause of the bad ones is the plant's top zone at its rail; the same comparison applied to every result (not only lowered ones) would also flag the weak-top 910 C control row (1.14), which today is accepted and fires +3.35.
- x2 / x3: no lowered result, so the rules change nothing there.

The checkpoint stop with no result (9 main rows; 29 more on x2/x3). The path: `az_checkpoint_decide` (autotune_engine_allzones.c:1039) computes the run estimate `el + az_ws_est_decision_s(...)` and calls `az_ws_checkpoint` -> `az_ws_checkpoint_plan` -> `aaz_checkpoint_plan` (autotune_allzones_ident.c:331). That returns `stop` in two cases: (1) a CONVERGED hold with a zone's duty at or over the headroom limit (line 343, `hold_converged && u >= AAZ_HEADROOM_DUTY`), and (2) the run estimate over the 16 h cap or not finite (line 345), which does not look at `hold_converged`. `autotune_engine_allzones.c:1333` then ends the run with `az_finish(w, true, "checkpoint stop: no headroom measured (or the run estimate is over 16 h); flagged checkpoint result")`. All 38 stops in the ATHIGH grids carry CP_STOP | CP_ESTIMATE, none CP_HEADROOM. The owner decision ("an unconverged checkpoint prediction is flagged and can never trigger the stop; only a converged hold does", comment at line 342) is about case (1) and is kept. Case (2) is a different stop: the 16 h cap, which stays by owner decision (the run really would not fit). It is a real conflict only in part: 30 of the 38 stops (2 of 9 main, 28 of 29 x2/x3) also carry CP_UNCONV, i.e. the estimate that stopped the run was made from a checkpoint hold that had not converged (60 min cap hit, u_inf not stable within 2 %), so a prediction the owner said may never stop the run did. Expected answer to the owner: the run estimate stop is the cap, not a headroom stop; but it should not be taken from an unconverged hold: continue and let the budget hold or reach stop (which have a plain sentence) decide at cap - 90 min, or hold the stop until the estimate is converged. Not run: a change that does that (a firmware behaviour change); the effect cannot be read from the grids (the stops end at 9.5 to 14.4 h; the same plants end in a reach stop at 14.5 h or a budget lowering in the neighbouring rows).

Recommendation 2: choose R0 plus the notice (nothing is lost, the lowering is not the fault) or R3 (adds a result-level warning for a model with a hold duty above 0.95 at 1200 C; zero cost in accepted rows on the grid: 58 against 63, all 5 lost ones fire +3.35). Cost: R3 is one comparison over three numbers the result already carries (`alpha`, `beta` through `zone_loss_u_hold`) and a text entry. Do not use R1 (arbitrary) or R2 (loses good results).

## 3. Question 3: the start estimate (defect 4)
### 3.1 How wrong it is, per plant
Start estimate = `autotune_az_estimate_s(19, T, wizard max ramp 300 C/h)`, a function of the stated level only (10.1 h at 910 C to 11.8 h at 1290 C). Actual = the run time of the row, taken only from rows that reached a natural end (dwell measured; no reach stop, budget lowering or checkpoint stop): 103 of the 182 rows (a row that ended at the cap or was stopped has no actual; those are counted in the last column). Candidate 1, the checkpoint estimate: the elapsed time at the checkpoint plus the estimate the engine re-makes there (`est_cp`, the sim's printed value; the stop decision itself uses the older origin rule, the re-fit is display only). Candidate 2, first-leg scaled: the model's remaining legs scaled by the ratio of the measured first leg (time to the checkpoint) to the modelled first leg (candle, ramp to T_cp, expected hold). Errors are estimate minus actual in hours (mean, min..max). Script `atlow_q3.py` + `atlow_q3_tables.py`, data `atlow_q3_raw.csv`.

| plant (variant, mass, Top) | natural rows | start estimate error h (mean, min..max) | checkpoint estimate error h | first-leg-scaled estimate error h | rows where the run did not reach a natural end (cap bit) |
|---|---|---|---|---|---|
| fast 22000 0.7 | 7 | -1.8 (-3.1..+1.0) | -0.8 (-1.9..+1.5) | -1.1 (-2.4..+1.3) | 0 of 7 |
| fast 22000 1.0 | 7 | -0.5 (-1.7..+1.0) | -0.2 (-1.5..+1.3) | +0.0 (-1.1..+1.4) | 0 of 7 |
| fast 22000 stock | 7 | -1.3 (-2.2..+0.9) | -1.0 (-1.8..+1.2) | -0.7 (-1.5..+1.4) | 0 of 7 |
| fast 33000 0.7 | 3 | -3.3 (-4.7..-0.6) | +0.1 (-1.1..+1.8) | -0.6 (-2.1..+1.6) | 4 of 7 |
| fast 33000 1.0 | 6 | -3.9 (-5.0..-2.1) | -1.8 (-2.8..+0.2) | -0.9 (-2.1..+1.4) | 1 of 7 |
| fast 33000 stock | 4 | -3.8 (-4.6..-3.0) | -1.7 (-2.7..-0.6) | -1.1 (-1.4..-0.9) | 3 of 7 |
| nominal 22000 0.7 | 7 | -2.6 (-3.1..-1.7) | -1.4 (-1.8..-0.8) | -1.7 (-2.1..-1.2) | 0 of 7 |
| nominal 22000 1.0 | 7 | -1.3 (-3.8..+0.8) | -1.1 (-3.6..+1.1) | -0.4 (-2.8..+1.4) | 0 of 7 |
| nominal 22000 stock | 7 | -1.5 (-2.8..+0.8) | -0.9 (-2.1..+1.0) | -0.8 (-2.0..+1.3) | 0 of 7 |
| nominal 33000 0.7 | 3 | -4.8 (-5.1..-4.4) | -1.2 (-1.4..-1.1) | -1.6 (-1.7..-1.4) | 4 of 7 |
| nominal 33000 1.0 | 7 | -3.3 (-4.9..-2.3) | -1.4 (-3.5..-0.4) | +0.2 (-2.5..+1.5) | 0 of 7 |
| nominal 33000 stock | 5 | -4.2 (-5.2..-3.1) | -1.4 (-3.7..+1.9) | -1.0 (-2.8..+0.9) | 2 of 7 |
| nominal 44000 0.7 | 1 | -5.9 (-5.9..-5.9) | +0.0 (+0.0..+0.0) | -1.1 (-1.1..-1.1) | 6 of 7 |
| nominal 44000 stock | 2 | -5.3 (-5.5..-5.1) | -1.8 (-2.0..-1.6) | -0.5 (-0.6..-0.4) | 5 of 7 |
| nominal 66000 0.7 | 0 | - | - | - | 7 of 7 |
| nominal 66000 stock | 0 | - | - | - | 7 of 7 |
| slow 22000 0.7 | 7 | -2.2 (-2.6..-1.9) | +0.8 (-1.5..+3.6) | -0.5 (-1.5..+0.8) | 0 of 7 |
| slow 22000 1.0 | 7 | -1.4 (-2.1..-0.0) | -0.3 (-1.9..+1.1) | -0.1 (-0.8..+0.9) | 0 of 7 |
| slow 22000 stock | 7 | -2.8 (-4.7..-0.0) | -1.0 (-4.0..+0.2) | -1.4 (-3.5..+0.8) | 0 of 7 |
| slow 33000 0.7 | 2 | -5.0 (-5.0..-5.0) | -1.4 (-1.8..-0.9) | -1.1 (-1.3..-0.9) | 5 of 7 |
| slow 33000 1.0 | 3 | -3.4 (-4.4..-2.5) | -2.0 (-3.1..-1.1) | -0.3 (-1.2..+0.3) | 4 of 7 |
| slow 33000 stock | 3 | -3.0 (-4.6..-1.3) | -0.2 (-1.8..+1.1) | +0.2 (-1.4..+1.4) | 4 of 7 |
| slow 44000 0.7 | 0 | - | - | - | 7 of 7 |
| slow 44000 stock | 1 | -5.3 (-5.3..-5.3) | -2.3 (-2.3..-2.3) | -0.3 (-0.3..-0.3) | 6 of 7 |
| slow 66000 0.7 | 0 | - | - | - | 7 of 7 |
| slow 66000 stock | 0 | - | - | - | 7 of 7 |

start estimate: n 103, mean abs error 2.72 h, worst under-estimate -5.9 h, worst over-estimate +1.0 h
checkpoint estimate: n 103, mean abs error 1.43 h, worst under-estimate -4.0 h, worst over-estimate +3.6 h
first-leg scaled: n 103, mean abs error 1.24 h, worst under-estimate -3.5 h, worst over-estimate +1.6 h

Rows that ended without a natural end, predicted total at the checkpoint (E1) against 16 h:
  finished (state DONE) but blocked/lowered by budget or reach stop: E1 over 16 h on 54, under 16 h on 25

Reading: the start estimate is short on every plant (mean absolute error 2.7 h over 103 rows, worst under-estimate 5.9 h; the heavier the kiln the worse: mass x1 -0.5 to -2.8 h, x1.5 -3.0 to -5.0 h, x2 -5.1 to -5.9 h). It is right only on the light nominal and fast plants with a strong top at low levels. The estimate re-made at the checkpoint is better (mean absolute error 1.4 h, within +3.6 / -4.0 h) and the first-leg-scaled one best (1.2 h, +1.6 / -3.5 h): every candidate that uses the first heat beats the fixed one by a factor 2, but none is better than +/- 1.5 h.

Pre-start candidates (wizard size and power, a stored heating model, the stored max ramp): NOT MEASURED. The sim plants are defined by mass and element power (q_w), the wizard's size and power do not map to them in any committed fit, a stored model does not exist for a first autotune (this study, like ATHIGH, runs only first autotunes), and the stored max ramp is already an input (the start estimate uses 300 C/h and clamps the ramp; it cannot make the climb faster than the plant). What can be said from the data: the quantities the first heat measures do track the slowness: slow stock Top at 1000 C, mass x1 / x1.5 / x2: the middle zone's k' (x1e3 C per unit duty per s, the ramp-1 window) is 115 / 86 / 70, the first response 138 / 147 / 155 s, and the checkpoint is reached at 6.3 / 7.6 / 9.0 h; nominal x1 / x1.5: 126 / 92 and 6.1 / 7.3 h. So a measured cold rate is a usable predictor, but it exists only after ramp 1 (hours into the run, not at the start), and no estimator from k' alone was fitted here; candidate 2 uses the checkpoint time itself, which is the same information. The firmware already keeps a first-heat rate (`az_first_heat_rate_cpm`, in the engine's config); it was not examined as a pre-start input.

### 3.2 The decision point: (a), (b), (c) over the grid
(a) Refuse at the start and name the highest level that fits: needs a pre-start estimate, which does not exist (3.1). The table gives the upper bound with a PERFECT plant-aware estimate (a row is refused exactly when today's run would not end accepted; zero hours spent): the best any (a) can do. (b) today. (c) At the first checkpoint, predict the total for every level on the grid at or below the stated one with candidate 2 (continuing from the checkpoint already reached), aim at the highest level whose prediction is within 16 h - 30 min, and run to it with settle and dwell intact. (c) is SPLICED from the grid rows, not a new simulation: its outcome is the outcome of the run stated at the chosen level T' (class, gains, firing), its time is the elapsed time at the stated run's checkpoint plus the part of the T' run after its checkpoint plus the climb difference; if the splice is over 16 h the row has no result at 16 h. A true simulation needs an engine change (the climb would target T' from the checkpoint's hold; the flags would need a "planned lowering" tag) and was not written. Script `atlow_q3_behaviour.py`.


### main grid, 126 rows

| behaviour | rows ending with an accepted result | of those at the stated level | cone 6 within 0.35 | cone 10 within 0.35 | rows with no result | hours spent on rows with no result |
|---|---|---|---|---|---|---|
| (b) start anyway, lower by measurement (today) | 63 | 55 | 47 | 33 | 63 | 863 h |
| (a) refuse at the start (perfect estimate, upper bound) | 63 | 55 | 47 | 33 | 63 | 0 h |
| (c) planned lowering at the first checkpoint (spliced) | 85 | 55 | 63 | 46 | 41 | 595 h |

### real grid, 56 rows

| behaviour | rows ending with an accepted result | of those at the stated level | cone 6 within 0.35 | cone 10 within 0.35 | rows with no result | hours spent on rows with no result |
|---|---|---|---|---|---|---|
| (b) start anyway, lower by measurement (today) | 1 | 1 | 0 | 0 | 55 | 689 h |
| (a) refuse at the start (perfect estimate, upper bound) | 1 | 1 | 0 | 0 | 55 | 0 h |
| (c) planned lowering at the first checkpoint (spliced) | 1 | 1 | 0 | 0 | 55 | 606 h |

Reading, main grid: today 63 rows end with an accepted result (55 at the stated level, 8 lowered); 63 rows end with none, after 863 row-hours (13.7 h each on average), of which 19 are the relay guard (defect 1), the rest budget stops, relay skips and checkpoint stops. (a) with a perfect estimate accepts the same 63 and spends no hours on the others, but it also refuses the 63 rows without telling the owner a level (the highest fitting level is named: at most the highest A level in the grid for that plant, `ATHIGH_STUDY.md` section 4). (c) accepts 85 (22 more; 38 of the 41 remaining no-result rows aimed at a level whose own run did not end accepted, 3 found no level that fits), with 63 within 0.35 cone 6 (against 47) and 46 within 0.35 cone 10 (against 33), leaves 41 rows without result (595 row-hours, 14.5 h each) and changes the 55 stated-level results not at all. Real grid (x2 / x3): none of the three helps: even 910 C does not fit, so (c) finds no level that fits at the checkpoint for 40 of the 55 no-result rows and aims at a level that then does not end accepted for 15 (the one A row, slow x2 stock 910 C, is accepted today and fires +0.66 / +1.76 / +0.69 at cone 6).

Caveats: the splice assumes the climb from the stated run's higher checkpoint behaves like the T' run's climb (it ignores that the hold at 918 C measured a different segment of the curve); the candidate 2 prediction has +/- 1.5 h error, so a level chosen at the edge can fail (the splice scores that, since it takes the T' row's real class). Levels are the 7 grid levels, a finer choice would raise (c) a little.

Recommendation 3: do (c), not (a). A start refusal cannot be based on anything the firmware knows before the first heat, and a wrong refusal would stop an owner from running a level that fits (the fixed estimate is short by up to 5.9 h, a plant-aware guess from wizard data is not available). At the first checkpoint compute the highest level that fits with candidate 2 and aim there on purpose, saying so in plain words ("the kiln heats slower than this level allows within 16 h: testing at about N C instead of the stated M C") and keep the result as the stated-level-lowered kind (R0 or R3 of section 2). Cost: medium (one prediction at the checkpoint, a planned T_test change at the segment boundary, one status text and flag; the checkpoint decision already computes the run estimate). Keep the start estimate honest meanwhile: label it "about X h; it is checked again after the first heat" (text only).

## 4. Question 4: a kiln 2 to 3 times slower than the model (defect 5)
What was measured. Three prototypes, built into a scratch copy of the sim (`atlow_dwell_budget.patch.txt`, default off, never applied to the tree; with no variable set the scratch build reproduced the 24 x2/x3 rows of ATHIGH exactly: state, flags, end time, T taken, gains alpha, cones all equal):
- Shorter dwell when time is short: `ATLOW_DWELL_SHORT_S` = floor of the dwell minimum. The 90 min minimum is cut (down to the floor) only when, at dwell entry, the full 90 min no longer fits before cap - 10 min; the reach stop at cap - 90 min is moved to cap - floor. Rows that do not reach that point cannot change.
- Opening the budget hold earlier: `ATLOW_BUDGET_SETTLE_S` (default 1800 s). The budget hold (test lowered to the lagging zone's reading, settle and dwell intact, blocked from storage today) only fires in a 20 min window at cap - 120 min to cap - 100 min; a climb that is not at a usable level in that window ends in the reach stop at 14.5 h. 7200 s opens it 90 min earlier, 14400 s 3.5 h earlier.
- Relay skip: no engine change needed; the flags tell. Acceptance is the question: today RELAY_SKIPPED, RELAY_TIME and T_TEST_BUDGET block storage; the tables count a result as accepted if those three are NOT blockers (everything else still blocks: REACH_STOP, TEST_STOP, DWELL_NONE, CP_STOP, no gains).
Plants: x2 and x3 (nominal and slow variants, Top stock and 0.70), stated 910, 1000, 1100 C: 24 rows per setting (`atlow_run.py --grid list`), plus all 126 main rows for three settings (`atlow_q4_main.csv`) to check what changes where time is not short.

Table A: x2 / x3, 24 rows per setting. "accepted today" = DONE with no blocking flag; "accepted proposed" = dwell measured, gains present, no blocker other than the three above; "max hold-duty error" = the loss model against the truth at 1200 and 1285 C over the rows with a dwell (median, worst).

| config | rows | done today-accepted | accepted if relay-skipped / relay-time / budget are not blockers | of those cone 6 within 0.35 | cone 10 within 0.35 | max hold-duty error of the loss model (median / worst) | rows ending at the cap or reach stop |
|---|---|---|---|---|---|---|---|
| c0 | 24 | 1 | 2 | 0 | 0 | 0.14 / 0.14 | 13 |
| d60 | 24 | 1 | 3 | 0 | 0 | 0.14 / 0.14 | 12 |
| d45 | 24 | 1 | 4 | 0 | 0 | 0.13 / 0.14 | 11 |
| d30 | 24 | 1 | 4 | 0 | 0 | 0.13 / 0.14 | 11 |
| s2h | 24 | 1 | 2 | 0 | 0 | 0.14 / 0.14 | 13 |
| s4h | 24 | 0 | 8 | 0 | 0 | 0.31 / 0.66 | 9 |
| d45s2h | 24 | 1 | 6 | 0 | 0 | 0.14 / 0.22 | 10 |
| d45s4h | 24 | 0 | 9 | 0 | 0 | 0.31 / 0.66 | 9 |

Settings: c0 default; d60, d45, d30 dwell floor 60 / 45 / 30 min; s2h, s4h budget window 90 min / 3.5 h earlier; d45s2h, d45s4h both.

Table B: the same settings on the 126 main rows (x1 and x1.5, 910 to 1290 C; "base" = the ATHIGH run), to see what changes where time is not short (cap 16 h):

| config | rows | done today-accepted | accepted if relay-skipped / relay-time / budget are not blockers | of those cone 6 within 0.35 | cone 10 within 0.35 | max hold-duty error of the loss model (median / worst) | rows ending at the cap or reach stop |
|---|---|---|---|---|---|---|---|
| base | 126 | 63 | 80 | 60 | 45 | 0.08 / 0.27 | 19 |
| d45 | 126 | 63 | 83 | 63 | 48 | 0.07 / 0.27 | 16 |
| d45s2h | 126 | 59 | 89 | 63 | 49 | 0.08 / 0.27 | 10 |
| d45s4h | 126 | 35 | 94 | 69 | 52 | 0.08 / 0.27 | 3 |

Rows changed against base on the main grid (state, flags, end time, T taken, dwell, gains, cones): d45 15, d45s2h 30, d45s4h 75. The 15 of d45 are exactly rows that ended in a reach stop at 14.5 h in base (a 90 min dwell no longer fitted); the other 111 rows are identical, and the number of accepted-today rows is unchanged (63). The 30 and 75 of the earlier windows include rows that were accepted in base and now carry T_TEST_BUDGET with a lowered test (d45s2h: 4 of the 63; d45s4h: 28 of the 63; e.g. slow x1.5 stock at 1000 C, accepted at 1000 C, becomes 994 C; slow x1 Top 1.0 at 1220 C, accepted, becomes NOT DONE at 1191 C): the earlier window lowers tests that would have completed, so it does not meet "change nothing where time is not short", and at 4 h it costs half of today's accepted results.

What each buys on x2 and x3 (Table A):
1. Shorter dwell: a 60 min floor buys 1 result (2 to 3 accepted by the proposed rule), 45 min 1 more (4); 30 min buys nothing beyond 45 (the dwell stop rule, not the floor, ends most dwells: observed dwells are 3000 to 7800 s on these plants, with 3000 to 3600 s the shortest). The loss model does not degrade with the cut: median / worst hold-duty error 0.14 / 0.14 at 90 min against 0.13 / 0.14 at 45 and 30 min. The extra results fire no better than the 90 min ones do: the one cut dwell with gains (nominal x2 stock, stated 1100 C, dwell 3000 s) gives cone 6 -0.51 / +0.01 / -0.05 and cone 10 -0.44 / +0.68 / +0.56, outside 0.35, with no 90 min counterpart to compare (that plant's 1100 C row is a reach stop at 90 min).
2. Skip or shorten the relay: skipping loses nothing measurable in the firing: over both grids the 15 relay-skipped results with gains (no budget flag) fire cone 6 within 0.35 on 12 (80 %) and cone 10 on 11 (73 %), the 64 relay-done results 47 (73 %) and 33 (52 %); the skipped rows are the healthier plants (1290 C on x1), so this is not a controlled comparison. Dwell-only gains are kind 2 or 3, relay gains kind 1 or 3.
3. Test at the highest level reached with a full settle and dwell (the budget hold, opened earlier): s4h gives 8 results of 24, but the loss model degrades (median / worst hold error 0.31 / 0.66 against 0.14), because the test is then at 800 to 965 C and the model is extrapolated to 1285 C; and no row fires within 0.35 cone (best: nominal x2 stock stated 1000 taken 921 C, cone 6 -0.42 / +0.17 / +0.10, cone 10 -0.62 / +0.48 / +0.33).
4. Combination with the most rows: d45s4h, 9 of 24, but it fails the "change nothing elsewhere" test (Table B: 63 to 35 accepted today, 28 lost) and the model error (0.66 worst). d45s2h 6 of 24 changes 4 accepted-today rows on the main grid and keeps the model error at 0.22. d45 alone 4 of 24 (2 more than default), changes nothing where time is not short, and on the main grid turns 15 reach-stop rows into dwell results (Table B: 83 accepted by the proposed rule against 80).
No setting yields a well-firing accepted result on x2 or x3: 0 of 24 rows within 0.35 cone 6 for every setting, and the one row that is accepted today (slow x2 stock 910 C) fires +0.66 / +1.76 / +0.69. At x3 a result exists only with the 4 h window: slow x3 stock 910 C under d45s4h (taken at 799 C, dwell 3500 s, relay skipped; cone 6 -0.11 / +1.13 / -0.06, cone 10 +2.59 / +3.35 / +1.18); every other x3 row stops at the reach stop or the checkpoint stop. The cause is not the dwell: the climb and settle already take 14 h of the 16 at 910 C on these plants.

Recommendation 4: adopt the conditional dwell floor (45 min, only when the full 90 min no longer fits) and accept relay-skipped results when the dwell is measured and soaked (tables A and B: no change to any row that ends before the reach stop; +3 accepted results on the main grid, +2 on x2/x3 over the default), do not open the budget window earlier (it changes accepted results and degrades the model), and be plain with the owner that a kiln this slow cannot be autotuned inside 16 h at a level worth stating: the honest answer is the planned lowering of Q3(c), with the notice. "Nothing qualifies" for a well-firing accepted result on x2 and x3 in 16 h. Cost: the dwell floor is a constant and one comparison in two places (`az_guard_budget_out` and dwell entry, see the patch), the accept rule is the removal of two flag bits from `AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS`, which needs an owner decision because it stores gains from a result without the relay step (and the pinned accept tests change).

## 5. Question 5: guard 4 in the settle (defect 7)
What could and could not be reproduced. The engine's own heat-up, settle and dwell schedule is built and re-planned at run time (`autotune_az_*` hold-now, climb detector, Q4 duty cap, ramp assist) and the sims have no path that hands that schedule to the real `profile_executor_run`: `sim_realexec` takes a fixed segment list (the ATHIGH stand-in); `sim_tube_study ownerreal` runs the real engine code but its guards are the hand-mirror (the production `thermal_guard.c` with the executor's lock band, drift hysteresis, weak-zone release and, with `KILN_TUBE_CT=1` and `KILN_ATHIGH_RELIEF=1`, the CT relief inputs, wired by hand). So the real engine schedule through the real executor and real guards was NOT reproduced; the closest is the mirror, which uses the engine's own schedule and the production guard code.

What the mirror shows (the 252 ATHIGH rows: 126 plain, 126 with the CT relief inputs; slow, nominal and fast x1 and x1.5 plants, all Top ratios, stated 910 to 1290 C): in the autotune itself, 0 guard 4 trips and 0 guard 1 trips in 122 of 126 plain rows; the 4 rows with trips are guard 1 "heating failed" (slow x1 / x1.5 Top 0.70, taken at 1031 to 1033 C; 9, 4 and 1 trips; the x1.5 one in the dwell, the x1 ones in the settle, see below) and one guard 5 case (fast Top 1.0 at 1290 C). Owner-like plants at 1100, 1200 and 1250 C (nominal and slow, x1, Top stock and 0.70; table of ATHIGH data `athigh_main.csv` / `athigh_mirror_relief.csv`): no trip in 11 of 12 rows plain; the exception, slow Top 0.70 stated 1200 (taken 1033 C), trips guard 1 four times from 35228 s (once with the CT relief inputs), and the stated 1220 row once at 35173 s: both are in the settle of the lowered test (the stated-1220 row settles from 34211 s to 39801 s), top zone, "rose only -0.21 C in 5 min, reading 1027.8 against setpoint 1031, duty 0.82" (a guard 1 window, not guard 4). No guard 4 trip appears in any settle of the 252 rows. The longest stretch at the duty rail was 11740 s (slow x1 stock, stated 1220, lowered to 1139 C) without a guard 4 trip. The mirror does not print margins (guard 1 window rise minus the bar, guard 4 clock): they were not measured; adding that print needs the guard state to be read out in the harness and was not done.

Why the fixed profile and the engine differ (reasoned from the code, not measured): the stand-in profile holds the stated level for 2 h with the setpoint at T while a weak or slow zone is still below it at full command; the engine's climb detector ends the climb when a zone stops gaining and sets T_test to that zone's last reading (the HR_FIRED rows), so no zone sits below its setpoint at the rail for 10 min, which is what guard 4's clock needs; and when the climb reaches the stated level (CLIMB_DONE) every zone is in band. The 19 of 96 guard 4 trips in the stand-in were on slow and weak-Top plants from 1200 C, the same plants on which the engine lowers the test.

Answer: guard 4 in the settle is not seen in the engine's own schedule as far as the mirror can tell; open only as a statement about the real executor (that was not reproduced). What the mirror does show in the settle is a rare guard 1 trip (count mode) on the weak-top slow plant after the test was lowered. Margins at 1100, 1200, 1250 C: not measured (see above); trips in the settle at those levels: 0 guard 4, and guard 1 on 1 of the 12 owner-like rows (slow x1, weak Top, stated 1200 C, lowered to 1033 C: 4 trips plain, 1 with the relief inputs; the stated 1220 C row of the same plant has 1 plain, 0 with the relief inputs).

Recommendation 5: nothing qualifies for a fix. If the owner wants it closed, the cheap proof is a harness that records the executor's setpoint trace of a mirror run and plays it back through `sim_realexec` as a fixed profile; not built here (cost: one harness extension, about a day of work).

## 6. Recommendations (one per question, with cost)
1. Lowered-test quality: nothing in the measurement to fix; the lowering does not spoil it. Announce it in plain words ("stated X, taken Y because a zone stopped climbing"), and warn when a zone's loss model needs more than full power at 1200 C. Cost: text and one comparison.
2. Acceptance of lowered results: R0 with the notice, or R3 (refuse a lowered result when any zone's model hold duty at 1200 C is above 0.95); not R1 or R2. Checkpoint stop: the run-estimate stop is the cap, not the banned headroom stop, but 30 of 38 were decided from an unconverged hold; let it flag and continue to the budget hold or reach stop, or stop only on a converged estimate (owner decision on the wording of the earlier decision).
3. Start estimate: plant-blind and short by 2.7 h on average; use the first heat: re-make the estimate at the checkpoint scaled by the first leg (mean absolute error 1.2 h) and plan the lowering there (c). No pre-start estimate qualifies. Cost: medium.
4. x2 / x3: adopt the conditional dwell floor and accept relay-skipped results; do not open the budget window earlier. Nothing makes a well-firing result on x2 and x3 within 16 h. Cost: two constants, one accept-mask change (owner decision).
5. Guard 4 in the settle: nothing qualifies; not seen in the engine's own schedule in the mirror.

## 7. Proposed wording (not applied)
KNOWN_ISSUES: "All-zones autotune: a test lowered by the climb detector is accepted and shown only as a note; the lowering does not change the gains (measured, ATLOW_STUDY.md), but the stated level is not what was measured, and on a kiln whose weak zone needs more than full power at the cone 6 temperature no gains fire cone 6 (+3.3 cone, guard 1 trips). The start estimate (10.1 to 11.8 h) is short by 2.7 h on average and by up to 5.9 h on heavy kilns; the run estimate at the checkpoint (mean error 1.4 h) can stop the run (CP_STOP with CP_ESTIMATE) from a checkpoint hold that had not converged. On kilns 2 to 3 times slower than the model no level above the default completes inside 16 h; at x3 not even the default."
ROADMAP row: "ATLOW follow-ups: plain-words lowered notice; checkpoint plan with the first-leg-scaled estimate (planned lowering); conditional dwell floor 45 min and accept relay-skipped result (owner decision on storing gains without a relay); stop the run estimate stop from an unconverged hold (owner)."
SAFETY_CASE: nothing proposed (no guard behaviour changed or proposed).

## 8. What was not run
The real kiln and any hardware. The engine's own heat-up through the real executor and real guards (section 5); guard margins in the mirror. A pre-start estimate from wizard size and power (no mapping to the sim plants; stored-model second runs, every row is a first autotune). A real simulation of the planned lowering (c) (it is spliced from grid rows, section 3.2) and of the "refuse at the start" behaviour (upper bound with a perfect estimate only). The prototypes of section 4 are default-off patches applied to a scratch copy (`atlow_dwell_budget.patch.txt`), not to the tree, and their effect on the pinned engine tests (`sim_at_m1`, `sim_at_e3q`, the E3 host tests) was not run; the 126-row regression covers only `sim_tube_study ownerreal`. The x2 / x3 grid is 24 rows per setting (Top stock and 0.70, two variants, 910 / 1000 / 1100 C), not all levels. Levels between the grid's seven were not run for (c). No change to firmware, `SAFETY_CASE.md`, `ROADMAP.md` or `KNOWN_ISSUES.md`. The Top-weaker-than-0.70 plants and the real kiln's hot capacity remain the open uncertainties of ATHIGH section 8.

## 9. Checks run
`sim_tube_study` default run (no environment, the study's build of the same source, committed engine and sim files untouched by this package): 301 harness checks, 0 failed. `sim_realexec`, `sim_at_m1`, `sim_at_e3q`: sources not touched, not re-run (the study's run of `sim_realexec` in ATHIGH stands). The scratch build with the prototype patch and no variable reproduced the 24 x2/x3 ATHIGH rows exactly (24 compared, 0 differences).

## 10. Reproduce
Build `sim_tube_study` as in ATHIGH section 6 (for the prototype: apply `atlow_dwell_budget.patch.txt` in a scratch worktree first). `python atlow_run.py <exe> <out> <csv> --grid q1|list|main|real --firing` (`ATLOW_ENV="K=V,K=V"` passes extra environment, `ATLOW_JOBS="v:ct:top:T;..."` for `--grid list`); `python atlow_rules.py athigh_main.csv athigh_real.csv` (Q2); `python atlow_q3.py <raw dirs>` then `atlow_q3_tables.py` and `atlow_q3_behaviour.py main.csv real.csv q3_raw.csv` (Q3); `python atlow_q4_tables.py name=csv ...` (Q4). Data: `atlow_q1.csv` (36 rows), `atlow_q3_raw.csv` (182), `atlow_q4.csv` (192: 8 settings x 24), `atlow_q4_main.csv` (378: 3 settings x 126), `atlow_dwell_budget.patch.txt`.

## 11. atplan (2026-12-23): planned lowering and dwell floor, measured, not landed
Status: the firmware change was built, host-simulated and reviewed, and it is NOT landed. It is parked for two owner rulings (below). Dev carries only these measurements and the change as a patch text file, `docs/sim/data/athigh/atplan_unlanded.patch.txt` (made with `git format-patch` from the package's firmware and test commit). Built on 9cf4ea43f (atpage on top of ATHIGH). Data: `docs/sim/data/athigh/atplan_*` (`atplan_before_main.csv`, `atplan_after_main.csv`, the same for `real`, margin variants `atplan_margin0_main.csv` and `atplan_margin1h_main.csv`, driver `atplan_run.py`, tables `atplan_tables.py`). Same sim and switches as the study (`sim_tube_study ownerreal`, `--firing`, `KILN_TUBE_CT=1 KILN_ATHIGH_RELIEF=1`); "before" is a rerun of the base commit, which includes atpage's start refusal, so the 18 rows stated at 1290 C are refused in both (61 accepted, not the study's 63).

### Why it is parked
- Part A (planned lowering at the checkpoint) conflicts with the owner decision of 2026-12-14: a lowered test level is found by measurement while climbing, not predicted at the checkpoint. A predicts the lowered level from a first-leg-scaled time estimate. It only acts where dev stops with no result at all, and the climb detector still lowers by measurement below the planned level, but this is an exception that needs an owner ruling. Measured gain: accepted rows 61 to 63 of 126 (two rows). The study's splice had predicted 63 to 85.
- The plant of those two rows (slow variant, mass 33000, x1.5, Top stock) over-fires with any gains: cone 6 +0.30 / +1.33 / +0.28, cone 10 +1.59 / +2.13 / -0.06, identical to its 910 C control. The new results therefore add no over-fire risk beyond today's default run, but they are outside 0.35 cone anyway.
- Part B (dwell floor of 45 min, reach stop moved from cap minus 90 min to cap minus 45 min) cannot produce a stored result under today's accept rules. A shortened dwell ends at or after about cap minus 15 min, which leaves less than the 45 min the relay phase needs, so RELAY_TIME or RELAY_SKIPPED is always set, and both block storage.
- Of the 25 rows B changes across both grids: 15 just stop 45 min later with no dwell; 6 are NOT_SOAKED and refused; 4 give displayable but unstorable gains (nominal x1.5 stock 1200 and fast x1.5 stock 1250 fire within 0.14 cone but also carry T_TEST_BUDGET; slow x2 stock 1000 fires +1.80 cone 6 and +2.68 cone 10; nominal x2 stock 1100 fires +0.68 at cone 10). Cost: 0.75 to 1.5 h more heating; one row's peak rose from 984 to 1026 C; no new guard trips.
- B waits for the owner's decision on whether results whose relay phase was skipped for time may be stored.
- atplan changes nothing on a kiln 2 to 3 times slower: 55 of 56 rows still end with no stored result; the one stored result (slow x2, 910 C) over-fires +1.76 cone 6.

Owner rulings needed:
1. May the checkpoint plan a lower test level when the run would otherwise stop with nothing? (exception to the 2026-12-14 decision)
2. May results be stored when the relay phase was skipped for time? (needed before the dwell floor is worth landing)

### What the change did
- A. At the checkpoint, when the run estimate (the unchanged origin rule) is over 16 h and there is no headroom finding (CP_HEADROOM not set, estimate finite), `az_ws_checkpoint_replan` finds the highest level up to the stated one whose first-leg-scaled estimate (the study's candidate 2: elapsed time at the checkpoint plus the model's climb, settle, dwell and relay from the checkpoint, scaled by measured over modelled first leg) fits 16 h minus 0.5 h. The run goes on aiming at it (`w->t_test_c` is the level; the executor's ramp still aims at the stated one and the engine ends the climb with the hold-now when the setpoint reaches the planned level), with full settle and dwell. If the scaled estimate says the stated level fits, the run simply goes on at the stated level (dev stopped there). The later E3v budget hold stays the backstop.
- Margin 0.5 h. The first-leg-scaled estimate is short by 0.7 h on average (median 1.0 h, worst 3.5 h, over 103 runs). Measured on the 5 main-grid checkpoint stops: margin 0 planned 4 (3 accepted, 1 finished but blocked by RELAY_TIME at 15.7 h); 0.5 h planned 2 (both accepted, 13.8 h and 13.5 h); 1 h planned 1. No planned run in any setting ran over the cap.
- Usable level: not below the kiln's default test temperature (910 C on a 1300 C kiln, `autotune_az_default_t_test_c`) and not within 50 C of the checkpoint temperature. Evidence, the loss model's worst hold-duty error against the plant over every study row with a dwell, by taken level: under 900 C median 0.32 (n = 8, worst 0.66); 900 to 920 C 0.15 (n = 63); 960 to 1100 C 0.13; over 1100 C 0.04. When no level fits the run stops as today with CP_STOP and CP_ESTIMATE.
- Flag: new bit `AUTOTUNE_AZ_FLAG_T_TEST_PLANNED` 0x4000000, not in `AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS`. Correction to the first write-up: the az flags are not status only. `flags` is stored in `at_az_res.bin` (`drivers/persist/autotune_az_persist.h`); the new bit would ride in the same uint32 with no layout change. Correction on the page: `main_page.html` uses `az_flag_names` only to filter, so a non-blocking flag shows nothing; a sentence would have to be added in `rcAzNotes`.
- B. Dwell floor: at dwell entry, when the full 90 min no longer ends before cap minus 10 min, the dwell minimum is what is left up to that point, never under 45 min (270 samples). `az_guard_budget_out` (the reach stop) moved from cap minus 90 min to cap minus 45 min. Two new PSRAM workspace fields (`t_plan_c`, `dwell_short_n`); no persisted layout.

### Before and after
Main grid (126 rows):

| class | before | after |
|---|---|---|
| A accepted at the stated level | 55 | 55 |
| L accepted, taken lower | 6 | 8 |
| B finished, blocked by a flag | 25 | 25 |
| S checkpoint stop (no result) | 5 | 3 |
| N not done | 17 | 17 |
| R refused at the start | 18 | 18 |
| accepted total | 61 | 63 |

Rows whose outcome class changed: 2, from S to L. The 55 rows accepted at the stated level on dev are identical after (class, taken level, flags, end time, gains). No run over 16 h before or after. Guard trips in the autotune are unchanged (the same 2 rows). Largest worsening of any accepted row against its 910 C control: +0.21 cone (a row accepted on dev too); no row over 0.25.

The two changed rows (slow plant, mass 33000, stock Top), with the stated 910 control and the directly stated lowered levels for comparison:

| run | taken | end h | Kp (3 zones) | Ti s | result |
|---|---|---|---|---|---|
| stated 910 (control) | 910 | 11.35 | .0257 / .0264 / .0308 | 280 | stored |
| stated 1053 directly | 1053 | 13.65 | .0261 / .0267 / .0311 | 262 | stored |
| stated 1220, planned to 1053 | 1053 | 13.77 | .0245 / .0248 / .0288 | 300 | stored |
| stated 1033 directly | none | 16.0 | none | | NOT_SOAKED, RELAY_SKIPPED, no stored result |
| stated 1250, planned to 1033 | 1033 | 13.47 | .0295 / .0298 / .0347 | 242 | stored |

Cones are identical to two decimals under every gain set above.

x2/x3 grid (56 rows): 1 accepted before and after; 22 finished but blocked; 25 checkpoint stops; 8 refused at the start. Nothing changed class.

Why +2 and not the splice's +22: (1) the real trigger is the existing stop (origin estimate over 16 h), which fires on only 5 of the 126 main rows; the splice planned a lowering on every row without a result, including the 17 relay-swing failures and the 25 budget, reach and relay-blocked finishes; (2) the splice took the outcome of a lower stated run, with a lower and earlier checkpoint; the real run keeps its high checkpoint (75 % of the stated level) and cannot plan under checkpoint plus 50 C; (3) 3 of the 5 stops have their checkpoint at 10 h or later, where no level fits under the margin. On x2/x3 all 25 stops have the checkpoint at 10 to 14 h and even 910 C does not fit.

Rows changed by B on the main grid: 12 (the earlier count of 14 included the 2 rows changed by A). The split of all 25 rows across both grids is in the list above.

### Pinned sims, as built (not landed)
These were run on the unlanded package, not on dev.
- `test_autotune_engine_prestart` and `sim_at_m1` passed with edited expectations for the seed with the 94 C/h estimate-only case and the weak-top x0.62 row. `sim_at_e3q` passed only after adding `k_shift` entries for `size_6h_3z`; the review found that wrong (see below).
- Negtest on the prestart tier: 15 of 15 CAUGHT. The review found 3 further surviving mutations (listed below).
- Target build was OK in the package worktree. Not re-run for this docs commit.

### If this is taken up again
Review fix items:
- e3q: leave T_TEST_PLANNED runs out of `det_out` and `false_trigger` instead of adding `k_shift` entries for `size_6h_3z`.
- Page sentence order, merged into atpage2's `azStatedCause`: reach stop or no dwell first, then budget, then climb detector, then planned alone.
- Publish the planned level to the status during the climb.
- Stale "90 min" texts: the reach-stop message in `autotune_engine_allzones.c`, comments in `autotune_engine_allzones_guard.c` and `autotune_engine_internal.h`, and `sim_autotune_m1.c`.
- `docs/AUTOTUNE_ALL_ZONES.md` was not updated.
- The dwell entry shortens about 5 min more than needed.
- Three surviving mutations: the dwell stop-rule check reverted to 540 samples; the planned hold tolerance changed from 0.5 to 15 C; the CLIMB phase guard on the planned hold removed.
- A cleared checkpoint stop leaves no trace when the scaled estimate says the stated level fits.
- No sim pins "no level fits, still stops".

### Not run
The real kiln; the planned lowering through the real executor (the sim's fake executor honours the hold-now at the planned setpoint); a trigger on the scaled estimate instead of the origin estimate; the `main_page.html` note text.

## 12. Package atrelay, 2026-12-23: results with the relay skipped are saveable on request
Owner decision 2026-12-23: show the result when time runs out before the relay step, the owner chooses to save. Built: a result whose only blockers are RELAY_SKIPPED or RELAY_TIME, with the dwell done and soaked, is offered with Accept and Discard and a note, never saved by itself (see AUTOTUNE_ALL_ZONES.md, "Saveable on request"). Measured on the committed athigh grids with `data/athigh/atrelay_measure.py` (output `data/athigh/atrelay_measure_out.txt`); the main grid uses the atswing rows (c7 grid) in place of the old rows, and 1290 C rows are left out.

The earlier "34 of 108 blocked" figure was measured before package atswing. On current dev 31 of 108 are blocked.

| grid | rows | accepted today | saveable on request | still blocked |
|---|---|---|---|---|
| main (x1) | 108 | 77 | 7 | 24 |
| x2 and x3 | 48 | 1 | 1 | 46 |

Still blocked on the main grid: 5 checkpoint stops, 4 reach stops, 8 reach stops with a budget-lowered test, 1 relay limit, 3 relay skipped with no gains and not soaked, 3 relay skipped plus relay time plus budget-lowered test. If a budget-lowered test were not a blocker, 3 more main-grid rows would be saveable and none on x2 and x3.

Firing error of the 7 saveable main-grid rows (in cones, one value per zone, with a 10 min hold, cone 6 then cone 10):

| plant, capacity, Top power, stated C | flags | cone 6 | cone 10 |
|---|---|---|---|
| slow, 33000, 0.7, 910 | skipped, time | +2.94 / +2.89 / +0.90 | -0.46 / -0.46 / -1.69 |
| nominal, 33000, 0.7, 1000 | skipped, time | +0.22 / +0.11 / -0.63 | +1.10 / +0.85 / -0.61 |
| fast, 33000, 0.7, 1000 | skipped, time | +0.15 / +0.03 / +0.09 | +0.30 / +0.01 / -0.02 |
| nominal, 33000, stock, 1100 | skipped | -0.04 / +0.10 / +0.01 | -0.08 / +0.20 / +0.17 |
| fast, 33000, 1.0, 1100 | skipped, time | -0.01 / +0.05 / -0.04 | +0.02 / +0.14 / +0.13 |
| nominal, 22000, 1.0, 1250 | skipped, time | -0.01 / -0.03 / -0.04 | -0.07 / -0.03 / -0.04 |
| nominal, 22000, 0.7, 1250 | skipped | +0.09 / +0.16 / +0.04 | +0.10 / +0.16 / -0.39 |

Within 0.35 cone: cone 6 on 5 of 7, cone 10 on 4 of 7. Two rows fire outside at cone 6 (the slow row and the nominal 1000 C row), which is why the operator chooses. The one saveable row on the x2 and x3 grid (nominal, capacity 44000, stock, 910) fires -0.21 / +0.44 / +0.39 at cone 6 and is outside at cone 10.

**Why the note does not say "usually close" (relay-off stress sim, sim_autotune_e3q, report only).** The stress pass fires the dwell-only gains of every preset (5 seeds). By the production predicates the 89 fired runs are 0 plainly accepted, 81 saveable on request and 8 refused. The saveable runs overshoot the hold more than the ORACLE gains: pooled excess 1.44 C over the 81 runs (the gated stress pool of the same runs read 1.20 C against a 0.30 C gate; the stress pass is report only for that reason). The saveable population is kept out of every gated metric. Excess hold overshoot, M1 minus ORACLE, per preset, in C (the undershoot excess stays within 0.16 C):

| preset | saveable runs | mean | worst |
|---|---|---|---|
| big_uncoupled | 5 | +0.58 | +1.66 |
| big_uneven_power70 | 5 | +0.45 | +0.62 |
| big_top_loss_x1p5 | 5 | +0.46 | +1.02 |
| big_dead_time_x2 | 4 | +1.34 | +1.92 |
| big_underpowered_top | 5 | +0.82 | +1.34 |
| big_coupling_strong | 5 | +0.46 | +1.29 |
| big_coupling_vstrong | 5 | +0.71 | +1.55 |
| asym_unc_power70 | 5 | +0.78 | +1.41 |
| asym_unc_toploss | 5 | +0.36 | +1.07 |
| size_20min_1z | 5 | +3.52 | +6.70 |
| small_tau30_pwr0p7 | 5 | +4.25 | +8.81 |
| small_tau60_pwr0p7 | 5 | +2.58 | +4.25 |
| small_tau60_pwr1p5 | 4 | +2.61 | +4.10 |
| size_90min_3z | 5 | +2.08 | +3.15 |
| size_3h_3z | 5 | +0.26 | +0.77 |
| size_3h_3z_b20 | 5 | +3.12 | +4.09 |
| size_3h_3z_pwr0p7 | 2 | -0.02 | +0.06 |
| size_6h_3z | 1 | -1.34 | -1.34 |

Small, fast presets overshoot most (small_tau30_pwr0p7 4.25 C, size_20min_1z 3.52 C, size_3h_3z_b20 3.12 C, small_tau60 2.6 C, size_90min_3z 2.08 C); big kilns sit at 0.3 to 1.3 C. That is why the note says the values can be less accurate, more so on a small, fast kiln.

**The worst saveable firing row is the plant, not the dwell-only gains.** Slow x1.5 (33000 J/C), Top 0.7, stated 910 C fires cone 6 at +2.94 / +2.89 / +0.90. The same plant's relay-checked result at 1000 C fires +2.86 / +2.86 / +0.89, both firings never reach the cone 6 peak, and each logs 55 guard 1 "heating failed" trips.

Checks run: see the package report; the C negative test caught all 7 mutations (request list emptied, other-blocker check removed, soaked check removed, dwell-done check removed, server re-check removed, persist on the old rule, status field forced false).
