# AT-C6 part 1: why the cone 6 autotune stores nothing on `ownerkiln` (diagnosis by measurement)

Note (2026-12-25): the folder `rows_r5b` this study cites was replaced by `docs/sim/data/ownerkiln/rows_r6/` (kiln maximum 1355 C, current-sensor relief on). This study ran at the harness kiln maximum of 1300 C; at 1355 C the nom cone 6 row ends in the AT-BUDGETDEAD abort instead of the test stop (see `OWNERKILN_MODEL.md`).

Host simulation only. Nothing was changed in production code in the commit (scratch patches are kept as text, see Data). No hardware touched. Every number is a sim prediction on the `ownerkiln` brackets
(`docs/sim/OWNERKILN_MODEL.md`: everything above about 675 C is extrapolation, brackets disagree on the reach). Written from the Opus correction of 2026-12-25: the sensor-on rows MUST run with
`KILN_ATHIGH_RELIEF=1` (the executor always sets the guard 1 current relief on the autotune heat-up).

## What was run
- `sim_tube_study` (built from this tree plus a test-only per-30 s timeline print, `KILN_TUBE_TL=1`, committed in `firmware/KilnFW/App/test/sim_tube_study.c`), the driver environment of `ownerkiln_rows.py`:
  `KILN_OWNERKILN_BRACKET`, `KILN_TUBE_PART=ownerreal`, `KILN_OWNERREAL_VARIANTS=3`, `KILN_TUBE_REAL_STOP=1`, `KILN_TUBE_TTEST=1222.2`, `KILN_TUBE_CT=1`, plus `KILN_ATHIGH_RELIEF=1` (corrected rows). Script `data/atc6/runat.sh`.
- Scratch production diagnostics (printf only, `ATC6 ...` lines; patch `data/atc6/atc6_all_scratch_prod.patch.txt`, reverted, not committed): checkpoint plan inputs, dwell soaked/converged per zone, reach stop, budget hold, climb detector, `az_res_bound` inputs.
- **Kiln maximum: the harness uses 1300 C (the owner device has 1355 C and a default test level of 948.5 C). There is no switch for it in `sim_tube_study`; every row here is at 1300 C and the default level row is 910 C (not 948.5).** The explicit 1222.2 level is the same.
- Without the relief (the sensor-on rows of rows_r5b) the runs are identical to the old table: nom guard 1 trip 13 h 06 min, asrun guard 1 trip 8 h 58 min (kept as `*_NOSENSORRELIEF*` files; they are also the no-sensor rows).
- No one-zone row was used.

## 1. Sensor on, relief on, cone 6 (1222.2 C): no trip in any bracket, nothing stored
Phases (RAMP / HOLD at T_cp 918.8 C / CLIMB / SETTLE / DWELL), times, reading per zone bottom/mid/top at the phase change (full 5 min tables in `data/atc6/*_r_tl300s.txt`, summaries `*_r_summary.txt`):

| Bracket | RAMP to | HOLD (checkpoint) | CLIMB | SETTLE | End |
|---|---|---|---|---|---|
| nom | 7 h 08 min, 912.6/918.5/911.7 | 55 min, 918.8 | 8 h 03 min to 12 h 44 min, 921/925/922 up to 1210/1219/1195 | 12 h 44 min to 13 h 48 min | DONE 13 h 49 min, test_stop |
| low | 7 h 05 min | 51 min | 7 h 56 min to 12 h 03 min | 12 h 03 min to 14 h 30 min | DONE 14 h 30 min, budget then reach stop at 1219.9 C |
| high | 7 h 23 min | 59 min | 8 h 22 min, climb detector fires at 931 C after 20 min | 8 h 42 min to 10 h 36 min | dwell 10 h 36 min to 14 h 31 min (4 h max), DONE not soaked |
| asrun | never leaves RAMP | none | none | none | DONE 9 h 58 min, projection reach stop |

**Checkpoints (all four kept the stated level; none lowered or stopped):** `az_ws_checkpoint_plan` (`autotune_engine_allzones_fit.c:388`) with `aaz_checkpoint_plan` (`autotune_allzones_ident.c:331`): stop only if a converged hold has a zone duty
at or over 0.85 (`AAZ_HEADROOM_DUTY`) or the run estimate is over 57600 s. nom: converged, u_plan 0.750/0.281/0.791, estimate 51324 s: kept. low: converged, 0.736/0.263/0.750, 52096 s: kept. high: NOT converged (flag cp_unconverged, can never stop),
0.777/0.300/0.851, 53706 s: kept. asrun never got to a checkpoint. The checkpoint measures the duty at T_cp (919 C), not the duty the zone will need at T_test; the fitted hold-duty curve is missing (flag `cp_no_curve`, 0x4) in nom, low and high.
The harness's oracle level where every zone's TRUE hold duty is at most 0.85 is T* = 947.7 (nom), 1011.8 (low), 887.5 (high), 830.9 (asrun) (`sim_autotune_m1.c:171`); the true hold duty of the top zone at 1200 C is already 0.838 (nom), 0.764 (low), 0.948 (high), 1.5 = cannot hold (asrun).
So cone 6 is above the headroom level in nom, high, asrun, and the checkpoint cannot see it (u 0.79 at 919 C).

**nom (13 h 49 min, run flags 0x8C = cp_no_curve + test_stop; all three REFUSED [refused_test_stop]).** In SETTLE (T_test 1222.2) the zones sit at 1220.5 / 1227.7 / 1210.3 C (bottom / mid / top) with mean duty 0.87 / 0.72 / 1.00.
The top zone is pinned at 1.00 and its 10 min slope falls to 0.05 C/min at the end (0.70 at 12 h 48, 0.47 at 12 h 58, 0.30 at 13 h 08, 0.20 at 13 h 18, 0.14 at 13 h 28, 0.07 at 13 h 38). The rule that ended it:
`az_settle_sample` (`autotune_engine_allzones.c:1179`) with `az_ws_pinned_out_of_band` (`autotune_engine_allzones_fit.c:715`): 10 min mean duty >= `AZ_PIN_DUTY` 0.99, mean reading more than `AZ_BAND_C` 1.5 C from T_test (top 11.9 C under), slope at or under `AZ_PIN_SLOPE_C_MIN` 0.05 C/min, 60 samples in SETTLE (391 reached). Nothing was measured by then: no dwell, no relay (dwell 0 s, relay ticks 0), the model fields are NaN, zone flags only `test_stop`.
Cause: the top zone cannot hold 1222.2 C (hold duty about 0.86 plus the neighbour coupling; it saturates at 1210), while the mid zone overshoots to 1227.7 on 0.72 duty; no common level exists.

**low (14 h 30 min, flags 0x80400C = cp_no_curve + climb_done + reach_stop + t_test_budget; all REFUSED [refused_reach_stop]).** SETTLE from 12 h 03 min: at 13 h 30 min the zones read 1222.4 / 1228.7 / 1219.4 (duty 0.82 / 0.56 / 0.96, slopes about 0): the spread is 9 C and the band is +/-1.5 C, so the band is never met
(top 2.8 C under at 0.96 duty, mid 6.5 C over). Budget: `az_guard_budget_hold` (`autotune_engine_allzones_guard.c`, SETTLE branch) fires when `elapsed + 1800 s + 5400 s >= 57600 s` (14 h 00 min): lowers to the lagging zone's reading 1219.9 C (flag t_test_budget);
then `az_guard_budget_out` (`...guard.c`, `elapsed + 5400 >= 57600`) ends the run at 52200 s: "the 90 min dwell no longer fits the 16 h limit". The reach_stop refuses every zone (`autotune_engine_allzones_relay.c:1305`, `AUTOTUNE_AZ_RF_REF_REACH`). No dwell, no relay.
The budget lowering came 90 minutes too late to be used: the dwell needs 90 min, the lowering decided at 14 h 00 min.

**high (14 h 31 min, flags 0x10346; all REFUSED [refused_not_soaked]).** Why 931 C: at 8 h 22 min the climb detector (`az_climb_detect`, headroom gone, `aaz_headroom_gone`) fires on zone 2 at a reading of 931.1 C (hr_fired) because the top zone had no headroom (true hold duty 0.92 at 931).
The dwell then ran the 4 h maximum (`AZ_DWELL_N` 1440 samples) and `az_ws_dwell_soaked` (`autotune_engine_allzones_fit.c:809`) compares per zone: fit ok, stationary (`aaz_stationary`, last window vs the one before within `AAZ_STATIONARY_TOL`), and u_inf converged (`aaz_exp_fit_converged_with`, `AZ_CP_TOL`).
Measured: zone 0 ok 1, stationary 1, **converged 0** (u_inf 0.8084); zone 1 ok, stationary, converged (u_inf 0.2095); zone 2 ok, stationary, converged (u_inf 0.9229). One zone's u_inf fit did not converge, so the run flags not_soaked, relay is skipped (relay_skipped) and every zone is REFUSED (result `refused_not_soaked`, `autotune_engine_allzones_relay.c` near 1259).
Could a 931 C result have been valid? The two other zones were soaked and converged, the readings were within 0.5 C of 931.1 and slopes under 0.04 C/min for 3 h: the data were nearly as good as a valid result; only the bottom zone's u_inf fit tolerance failed. The level itself is above T* = 887.5 (top duty 0.92 at that level), so even a valid result there identifies at no control headroom.
Smallest change would be per-zone acceptance of soaked and converged zones; it was NOT measured.

**asrun (9 h 58 min, flags 0x4000 = reach_stop, T_test 887 C; all REFUSED [refused_reach_stop]).** Still in RAMP (never reached T_cp 918.8; setpoint 915.3, reading 915.2 / 917.2 / 887.1). Rule: `az_guard_sample` -> `azg_projection` (`autotune_engine_allzones_guard.c:~178`, `AZG_PROJ_SUSTAIN` 30 samples = 5 min): `(t_cp - tm) / rate > left_s`
with the rate over a 20 to 40 min anchor (top zone 0.094 C/min at the end, 31.9 C to go = about 20400 s) against `left_s = 57600 - elapsed - AZ_CP_HOLD_MIN_S - 5400` (about 16350 s less the hold minimum). Top zone at duty 1.00 the whole time, slope 0.21 at 8 h 58 falling to 0.09 at 9 h 58. Nothing measured (no checkpoint, no hold, no dwell): all zone fields NaN.
(With the 16 h limit unchanged, the early stop is correct arithmetic: the top zone cannot reach 919 C in the time left.)

## 2. What "stores something" would take (point 3)
Common cause in nom, low, high: the stated level 1222.2 C is above the level where the weakest zone still has control headroom (T* 947.7 / 1011.8 / 887.5), and the checkpoint rule judges the duty at T_cp. The existing rules (test_stop, budget, reach stop, not soaked) only end the run.
Measured scratch candidates for nom (sensor on, relief on):
- **R1** (`ATC6_R1`): on test_stop from one pinned zone, plan the lagging zone's reading (1210.6 C) and continue (the budget-hold mechanism in SETTLE). Result: run ends NOT DONE at 14 h 05 min, flag 0x80000C, reason "zone 3 or a neighbour: element weak or dead, or TC out of place" (the AT-FIT (c) rule `az_ws_pinned_low_above_band`, heater off 30 min above the band: the mid zone sits 17 C above the lowered level, its heater off, heated by neighbours), all REFUSED. **R1 does not work as is.**
- **Plan the level T* from the start** (`KILN_TUBE_TTEST=947.7`, what a headroom-aware plan would pick; the firmware cannot compute T* today): DONE 14 h 23 min, soaked, dwell 7800 s, relay measured four settled cycles. But the result is again withheld by ATBOUND (below): bottom and top REFUSED [secant_k, gains_out_of_bounds, conservative, low_confidence], only the mid zone FULL (Kp 0.0388, Ti 302 s). A lowered level alone does not make a storable result.
- So the smallest change that would store gains is **ATBOUND (S2)**: when the relay gains of a zone are out of bounds, keep the dwell-only SIMC gains of the same zone (flagged, `kind` SKIPPED) instead of REFUSED. Data at 947.7: shadow (dwell-only) gains Kp 0.01807 / 0.006387 / 0.01979, Ti 3893 / 14398 / 3692 s, all inside the bounds (kp x span 17 / 6 / 18).
  Combined with a lowered level for nom/high this would store a result at the lowered level; it is NOT a result at cone 6, and per the owner it is shown and saved by the owner. Not built here (task 5 only measured the numbers); firing with the same-plant dwell-only set: the existing rows_r5b row (nom, dwell-only set of the 910 C autotune, `fire_3z_nom_cton.txt`): finished 16 h 47 min, cone error +0.11 / +0.16 / -0.69, no trip. I did NOT re-fire with the 947.7 set (it was not produced as a storable set).
- low: even at the default level 910 C the dwell is not soaked (below), so no lowering helps low; high: per-zone acceptance (above).

## 3. ATBOUND numbers (sensor on, relief on, default level 910 C; the `az_res_bound` print)
Bound (`az_res_gains_ok`, `autotune_engine_allzones_relay.c:1319`): kp x span at most `AZ_RES_KP_SPAN_MAX` 40 (a FULL result is clamped only when over by at most 1.5 x, `AZ_RES_KP_CLAMP_RATIO`), Ti at least L, Ti at most 16 h. Span 1096.5 C (defaulted level uses 0.85 x 1300 - ambient).

| Bracket / level | zone | Ku | Tu | Kp from relay | Ti | kp x span | verdict |
|---|---|---|---|---|---|---|---|
| nom, 910 | bottom | 0.630 | 118.3 s (1.97 windows) | 0.1267 | 342.5 | 138.9 (limit 40, 3.5x) | refused: over-fire band; not clampable (over 1.5x) |
| nom, 910 | mid | 0.630 | 118.3 s | 0.0358 | 342.5 | 39.25 | accepted, FULL |
| nom, 910 | top | 0.630 | 118.3 s | 0.1341 | 342.5 | 147.1 (3.7x) | refused |
| low, 910 | bottom / mid / top | 0.7255 | 137.8 s (2.3 windows) | 0.2381 / 0.0621 / 0.2342 | 303.1 | 261.1 / 68.1 / 256.8 | all refused (6.5 / 1.7 / 6.4 x) |
| nom, 947.7 | bottom / mid / top | 0.6461 | 110.4 s | 0.1348 / 0.0388 / 0.1479 | 302.5 | 126.6 / 36.4 / 138.9 | bottom, top refused, mid FULL |

Dwell-only set of the same plant (nom, 910): Kp 0.01814 / 0.00634 / 0.01940, Ti 3789 / 14426 / 3759 s, L 605 / 607 / 577 s (tangent), kp x span 19.9 / 7.0 / 21.3: inside every bound (and it fired cone 6 in rows_r5b). low, 910: dwell not soaked (zone 0 not stationary and not converged, u_inf 0.7603; zones 1 and 2 ok), so the dwell-only set is REFUSED [refused_not_soaked]: nothing to fall back to.
The relay Kp is 3.5 to 6.5 times above the bound because the relay measures a short L (20 to 45 s against the tangent's 600 s); the bound cannot clamp that. `az_ws_dwell_soaked` is the same function as in high.

## 4. No-sensor case and scratch S1 (point 2 of the correction: the gap exists only on a kiln WITHOUT current sensors)
Without the relief (kiln without current sensors) guard 1 trips (rows_r5b, reproduced here):
- **nom, 13 h 06 min**, ESP zone 0 (bottom), reading 1217.6 vs setpoint 1222.2, window 300 s mean duty 0.89 (min 0.88), rise 0.91 C in 5 min, required 2.50 C: `thermal_guard.c:~795-830`: the slow-climb allowance (0.75 C) needs duty >= 0.95 (`THERMAL_GUARD_SLOW_CLIMB_DUTY_MIN`), the relief needs min duty >= 0.6 and rise >= 0.2 C/min (`THERMAL_GUARD_G1_RELIEF_*`): 0.91/5 = 0.18 C/min is under. SETTLE phase.
  `azg_pinned` is NOT evaluated there (SETTLE returns false, `autotune_engine_allzones_guard.c:123`); the settle's own test_stop needs duty 0.99 and slope <= 0.05, and the pinned zone was the TOP (duty 1.00, slope 0.35 C/min at the trip, 0.05 only 42 min later). The bottom zone that tripped is not at the rail (duty 0.88, PI) and was still converging (slope 0.18 falling).
  Run to the end without REAL_STOP (count mode): three more guard 1 counts, then test_stop at 13 h 49 min, REFUSED: the same end as with the sensors, 43 min later.
- **asrun, 8 h 58 min**, ESP zone 2 (top), reading 879.2 vs setpoint 907.4, duty 1.00, rise 0.75 C in 5 min (0.15 C/min), required 2.50 C (the slow-climb allowance applies only at 900 C and above: `THERMAL_GUARD_SLOW_CLIMB_MIN_C`), RAMP phase, never at T_cp. `azg_pinned` has no RAMP case either (`autotune_engine_allzones_guard.c:119-125`).

**The hypothesis (gap between `azg_pinned` and the guard 1 relief) holds in shape, not in detail.** The numbers fit a band (0.05 to 0.2 C/min) between the autotune's reach rule and guard 1's relief, but (a) `azg_pinned` only runs in HOLD below T_cp, whereas both trips are in SETTLE (nom) and RAMP (asrun);
(b) in nom the tripping zone is not pinned (duty 0.88 under the 0.95/0.99 gates) and another zone is the pinned one; (c) with the current sensors on, the guard 1 relief closes it and the run ends cleanly by test_stop / reach stop instead.

**S1** (`s1_scratch_not_adopted.patch.txt`, env `ATC6_S1`, not adopted): `azg_pinned` slope limit 0.25 C/min instead of 0.05 and RAMP (past 35 % of the way to T_cp) / CLIMB judged too (same `AZG_REACH` path = reach stop); `az_ws_pinned_out_of_band` (SETTLE test_stop) at duty 0.95 and slope 0.25. Sensor off, no relief:

| Bracket | End | Result / flags | Level | Duration | Trip |
|---|---|---|---|---|---|
| nom (no sensors) | NOT DONE, identical to baseline | none stored | 1222.2 | 13 h 06 min | guard 1, ESP zone 0, same second: S1 did not fire (bottom duty 0.88 < 0.95; top slope 0.35 > 0.25 at that time) |
| asrun (no sensors) | DONE, reach stop at 8 h 44 min (14 min before the baseline trip) | all REFUSED [refused_reach_stop], flags 0x4000 | 875 C (top zone reading) | 8 h 44 min | none |

S1 therefore ends asrun cleanly (a refused result, nothing stored) and does nothing for nom. It stores no gains, so no cone 6 firing was run with it. Harm check on the S1 binary: `sim_at_e3q` verdict PASS (4442/4442) and the KNOWN FAIL line set identical to the baseline build (167 lines, diff empty), `sim_at_m1` 1479/1479 passed. Both are weak evidence (these tests run mostly healthy kilns; S1 would only act on a flat full-duty zone).

## 5. Not known / not done
- Whether the real kiln behaves like any bracket above 675 C; every row is one bracket's extrapolation.
- Harness kiln maximum 1300 C, not 1355 C (no switch); the default level row is 910 C, not 948.5 C. Whether 1355 C changes the headroom level T* was not measured.
- S2 (dwell-only fall-back at the default level) was not built; only the existing dwell-only numbers are given. No firing with a candidate result was run (the lowered-level relay results are all REFUSED, R1 ends NOT DONE).
- The bottom-zone u_inf convergence failure in high (and low): not analysed past the flag.
- Several rule values (`AZ_CP_HOLD_MIN_S`, `AAZ_STATIONARY_TOL`, `AZ_CP_TOL`) were cited by name, not re-read.

## Data (`docs/sim/data/atc6/`)
`runat.sh`, `tl.py`, `an1.py`, `an2.py` (timeline analysis); `*_summary.txt` (autotune lines and `ATC6` diagnostics), `*_tl300s.txt` (every 300 s timeline: phase, setpoint, reading, raw, duty, sensor node); names: `<bracket>_r` = sensor on with relief (the answer rows), `<bracket>_c6_..._NOSENSORRELIEF...` = relief off, `nom_R1`, `nom_947`, `nom_def`, `nom_def_nr` (dwell-only), `low_def`, `low_def_nr`, `*_S1_noct`; `s1_sim_at_*_tail.txt`;
patches: `s1_scratch_not_adopted.patch.txt` (S1, its `fit.c` hunk also carries the diag prints), `atc6_all_scratch_prod.patch.txt` (diagnostics, S1 and R1; reverted).
