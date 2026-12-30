# owner_real: the owner kiln fitted to the 2026-12-19 cold trace (host sim, 2026-12-20)

**Guard 1 trip status, stated plainly (rerun on the guards 1 / 2 package, g12_land 48ccdba2b, 2026-12-21):** 16 of the 18 rows of the matrix below end DONE with zero guard trips (count mode keeps evaluating, so a count of zero is zero trips in a real run). Two rows trip once each, both bias 1.0: nominal at 4.75 h and fast at 4.68 h, ESP zone 0, guard 1 "heating failed, rose only -5.53 C (-4.65 C) in 5.0 min (need >=2.50 C)", in the checkpoint HOLD (the setpoint just stopped ramping and the reading falls); a real run would end there. Those two rows are open and untuned. The earlier trip at about 7.0 h in the settle (T_test 910 C, Top zone) no longer occurs on any row. The totals and Kp/Ti below were measured with the trips counted.

Purpose: one calibrated plant for rehearsing the owner's all-zones autotune and firings, replacing the improvised scalings of other packages.
Measurement only: no production source changed. Test fixture, never shipped.

## Data and what the fit is
- Source: `logs/kiln_autotune_abort_2026-12-19/trace.csv` (copied unchanged to `docs/sim/data/owner_real_trace_2026-12-19.csv`: 38 samples at 40 s, 0..1480 s, degrees F, zones 0/1/2 = Top/Mid/Bot).
  The sim zone order is bottom/mid/top, so trace z2 -> sim zone 0. Start 19 C. The duty column is an instantaneous staggered pattern; it is replayed as a 3-sample moving average (1 and 5 samples give the same parameters within 3 %).
- Power is the measured current x 240 V: bottom 15.5 A, mid 15.2 A, top 13 A (not the stored 7.6 A). Readings are compared relative to their own start (the Top zone has a -2.2 C calibration offset).
- Fit: Nelder-Mead over 9 parameters (3 zone capacity multipliers, coupling ratio, 3 TC biases, transport delay, tube wire diameter) inside a physical box (bias 0.4..0.95, transport 10..40 s, coupling 0.1..2). Without the box it parks on non-physical corners (bias > 1, transport 0 s).
- Code: `sim_kiln_owner_params_real()` and `sim_kiln_preset_by_name("owner_real" | "owner_real_fast" | "owner_real_slow")` in `firmware/KilnFW/App/test/sim_kiln_presets.[ch]`; new field `sim_kiln_owner_params_t.zone_c_mult[]` (0 = 1: every existing preset is unchanged). Fit and rehearsal are parts of `sim_tube_study.c`.

## Fit quality (committed preset, replayed over the whole 1480 s)
| zone (sim order) | RMS (C) | max error (C) | first response sim / trace-derived / autotune.json (s) |
|---|---|---|---|
| bottom (trace Bot) | 0.18 | 0.49 | 234 / 246 / 227 |
| middle | 0.085 | 0.26 | 134 / 120 / 141 |
| top (trace Top) | 0.11 | 0.26 | 148 / 138 / 137 |

(The stock owner preset on the same trace: RMS 6.4 / 0.9 / 1.5 C.) Fitted values: capacity multiplier on c_tot 22000 J/C per zone 2.11 / 1.06 / 1.24 (46 / 23 / 27 kJ/C), TC bias 0.40 / 0.72 / 0.95 (bottom sits on the lower bound: the floor slab), transport 12.3 s, tube wire 2.55 mm, coupling 1.0 (pinned, see below).

## What the 25 minute cold trace identifies, and what it does not
- Identified: the effective capacity per zone at low temperature, the first responses, and the lag of the reading (bias, transport and tube wires only as a combination).
- NOT identified: coupling (0.3, 1.0 and 2.0 fit equally: RMS within 0.01 C), so 1.0 is a pin, stock was 0.5; radiation share; every loss at temperature; the total (deep wall) capacity, because 25 min at about 0.3 duty only warms the first part of the wall.
- High-temperature loss is therefore bracketed by q_w (loss per zone at 1105 C), nothing else differs between the variants. Full power from 19 C (all zones duty 1, element resistance 5 % up at 1105 C as in every all-zones run, middle zone reading):

| variant | q_w (W) | 1000 C | 1100 C | 1200 C | 1250 C | 1300 C | plateau (30 h run) |
|---|---|---|---|---|---|---|---|
| fast | 1400 | 2.6 h | 3.0 h | 3.4 h | 3.7 h | 4.0 h | about 1700 C |
| nominal (the stock owner loss) | 1750 | 2.8 h | 3.3 h | 3.9 h | 4.3 h | 4.7 h | about 1560 C |
| slow | 2400 | 3.4 h | 4.2 h | 5.4 h | 6.4 h | 8.2 h | about 1340 C |

Slow is the weakest kiln that still reaches cone 10 (1285 C) at near full duty; fast is a well insulated kiln. Real hot capacity may be larger than the model's (slower than all three), which would only lengthen the autotune further.

## Rehearsal (unmodified origin/dev code, wizard settings only: tube tau 60, no stored model)
`KILN_TUBE_PART=ownerreal [KILN_OWNERREAL_VARIANTS=0,1,2] kilnctl_host_tests_sim_tube_study.exe`. Guard trips are counted, not acted on (a real run ends at the first): none occurred anywhere.

| | nominal | fast | slow |
|---|---|---|---|
| autotune result | DONE 15.56 h, flags 0x40108 (RELAY_DONE, FULL result) | DONE 15.49 h, flags 0x410108 (RELAY_TIME: relay skipped, Quick result from the dwell) | DONE at the 16 h cap, flags 0x10108 (RELAY_SKIPPED, "whole-run limit of 16 h reached in the dwell: flagged dwell result") |
| phases (start s) RAMP / HOLD / CLIMB / SETTLE / DWELL / RELAY | 1 / 25841 / 29134 / 40225 / 47771 / 54073 | 1 / 26071 / 29484 / 38440 / 47061 / - | 1 / 26021 / 29014 / 42306 / 47601 / - |
| T_test chosen, peak reading, dwell | 1105 C, 1121 C, 6600 s | 1105, 1112, 9000 s | 1105, 1109, 10290 s |
| engine's own estimate at start | 12.1 h | 12.1 h | 12.1 h |
| stored result per zone bot/mid/top | Kp 0.0189 / 0.0189 / 0.0219, Ti 238 s, K 2172 / 2172 / 1872 C, L 25 / 13 / 15 s | Kp 0.0097 / 0.0088 / 0.0104, Ti 11202 / 5218 / 6143 s, L 611 / 551 / 569 s (tangent) | Kp 0.0153 / 0.0131 / 0.0158, Ti 6167 / 3058 / 3561 s, L 615 / 590 / 581 s (tangent) |
| first responses (s) bot/mid/top | 190 / 124 / 117 (raw 235 / 155 / 146) | 183 / 110 / 115 | 203 / 138 / 123 |

Firings with the stored result (cone offsets of the true field S, bot/mid/top; the thermocouple-reading column is within 0.05 cone of it; "hold 0" = ramps only to the chart temperature, "hold 10" = peak designed for a 10 min hold; schedules are the harness's, the wizard defaults were not available):

| firing | nominal hold 0 | nominal hold 10 | fast hold 0 | fast hold 10 | slow hold 0 | slow hold 10 |
|---|---|---|---|---|---|---|
| bisque cone 04 (60 C/h to 90, 1 h, 150 C/h) | -0.46/-0.44/-0.45 | -0.02/+0.02/0.00 | -0.87/-0.83/-0.87 | -0.11/-0.06/-0.11 | -1.20/-0.61/-0.69 | -0.04/-0.04/-0.05 |
| glaze cone 6 (150 C/h) | +0.06/+0.08/+0.07 | -0.01/+0.02/0.00 | -0.02/+0.02/-0.03 | -0.08/-0.04/-0.09 | -0.25/+0.06/-0.35 | -0.01/+0.32/-0.12 |
| cone 10 (80 C/h to 120, 1 h, 100 C/h) | +0.05/+0.07/+0.06 | -0.01/+0.01/0.00 | +0.01/0.00/-0.03 | -0.04/-0.03/-0.08 | +1.57/+1.90/-0.20 | +1.07/+1.43/-0.38 |
| total to end of hold (h) cone 04 / 6 / 10 | 8.7 / 9.0 / 14.6 | 9.8 / 9.1 / 14.7 | 10.2 / 9.0 / 16.1 | 11.3 / 9.1 / 16.2 | 9.3 / 9.3 / 16.3 | 10.4 / 9.5 / 16.2 |
| peak S per zone cone 10 hold 0 (C) | 1285/1289/1287 | | 1280/1285/1283 | | 1285/1285/1257 | |
| largest zone spread (C), cone 04 / 6 / 10 | 17 / 10 / 17 | | 23 / 12 / 18 | | 22 / 29 / 31 | |

All 18 firings finished; no trip, pause or notice appeared in the sim. Within 0.35 cone on every zone: all nominal rows; fast except bisque hold 0 (-0.87); slow only the hold-10 bisque and the hold-10 glaze (middle +0.32). Slow fails bisque hold 0 (-1.20), glaze hold 0 (-0.35 top), and cone 10 in both arms (+1.9 / +1.4 middle).

## Rehearsal 2c: stored normal current 7.6 A against a real 13 A for Top
The sim cannot show a difference, by construction: nothing in the autotune or the harness plant reads `normal_current_a` (the sim CT hook uses 10 A and the guard 3 threshold max(i_present, 1.5 A)). Reading the code, the only consumers during an autotune are:
- `profile_executor.c:422-470` (ctnormdrift): mean on-current 13 A against 7.6 A is a deviation of 0.71, over the 0.25 set threshold, so after the first 60 s of qualifying on-time the Top zone sets its `ct_drift` bit: an advice notice on the dashboard (`dashboard_json.c:379`), "never gates a start, trips or writes the stored value". Fed in the all-zones relay phase too (`guard3_ct_apply`).
- `zones_ct_mapping_mismatch` (`zones_current_sweep_task.c:2896-2913`): ratio 13 / 7.6 = 1.7 is inside 0.4..2.5, so no `ct_warn` (matches `ct_warn_mask 0` in the 2026-12-19 `zones.json`).
- Guard 3's CT path deliberately ignores the stored value (`profile_executor.c:299-302`). So: no trip, no change to the result; one drift notice for Top.

## Verdict, problems, how to rerun
See the report that came with this package; rerun with
`build_host_tests.ps1 -OutDir <dir> -Only sim_tube_study` (set `KILN_TUBE_PART=ownerfit` so the build's own run is the 3 s fit instead of the whole study), then `KILN_TUBE_PART=ownerfit KILN_OWNERFIT_TRACE=<csv> exe` (refit; `KILN_OWNERFIT_ITERS=0` scores the committed preset, `KILN_OWNERFIT_COUPLING=x` pins coupling, `KILN_OWNERFIT_QSWEEP=1` prints the full-power table, `KILN_OWNERFIT_DUMP=1` the measured / simulated curves) and `KILN_TUBE_PART=ownerreal exe`. `KILN_TUBE_OWNER=real|real_fast|real_slow` selects the preset for every other part (for example `KILN_TUBE_PART=cones`). The default run (no env) is unchanged: 212 checks, same rows.

## Phase 2: where the 15.5 h goes (2026-12-20; harness-only prototypes, patch NOT applied: `owner_real_autotune_time_proto.patch.txt`)
Phase durations (h) with what ends each (`autotune_engine_internal.h` constants):
| phase | nominal | fast | slow | set by |
|---|---|---|---|---|
| ramp (candle 80 C/h to 120 C, 1 h hold, then 150 C/h to T_cp = 19 + 0.75 x (T_test - 19) = 833 C) | 7.18 | 7.24 | 7.23 | configured rate `AUTOTUNE_AZ_RAMP_RATE_C_PER_HR 150` (:1123), candle :1120-1122, T_cp fraction :1124; NOT kiln power (full power does 1100 C in 3.3 h). Ramp-1 measures the k' window (10 min), 2 min gain-bin means and the ramp store for the loss curve |
| checkpoint hold | 0.91 | 0.95 | 0.83 | 20 min minimum, u_inf converged to 2 % (`AZ_CP_HOLD_MIN_S` 1200, `AZ_CP_TOL`), 60 min cap :1159-1163 |
| climb to T_test | 3.08 | 2.49 | 3.69 | the 150 C/h rate and the Q4 duty cap (0.8 k' (0.9 - u_hold), :1169) on the slow zone; detector needs 2 x 10 min windows (:1174) |
| settle into band | 2.10 | 2.39 | 1.47 | every zone's 5 min mean within 1.5 C of T_test (`AZ_BAND_C`, :1175), 4 h max (:1177); the bootstrap-gain PI of the slowest zone sets it (not in the estimate at all) |
| dwell | 1.75 | 2.42 | 2.78 | 90 min minimum then u_inf convergence 2 % checked every 10 min (:1184-1189), 4 h max |
| relay | 0.54 | none | none | four settled cycles, needs >= `AZ_RELAY_MIN_S` 2700 s left under the cap (:1215) |

Start estimate `autotune_az_estimate_s` (autotune_engine_allzones.c:106-122) = candle 2.26 + ramp 4.75 + hold 0.75 + climb 1.81 + dwell 1.5 + relay 1.0 = 12.1 h. Wrong terms vs the run (nominal / fast / slow): climb +1.3 / +0.7 / +1.9 h (it assumes the full 150 C/h), settle missing (+2.1 / +2.4 / +1.5 h), hold +0.2 h, dwell +0.25 / +0.9 / +1.3 h (it assumes the 90 min minimum), relay -0.5 h when run and the whole 1 h counted when skipped. Corrected estimate for this kiln class: candle 2.3 + ramp 4.75 + hold 0.9 + climb 2 x the 150 C/h time + settle 2 h + dwell 2.5 h + relay 0.6 h = about 15.3 h, i.e. the 16 h refusal bound would have to fire (or the schedule shortened). A fixed settle term and a climb at 0.6 x the rate are the two minimum corrections.

Prototypes (all three variants run to DONE with the relay reached and FULL gains, no trips; firing rows identical to the nominal run within 0.03 cone for fast and nominal):
| option | nominal / fast / slow total (h) | relay | stored gains (Kp, Ti) |
|---|---|---|---|
| unmodified | 15.56 / 15.49 / 16.0 (cap) | yes / no / no | 0.019, 238 s / 0.009, 11200 s / 0.014, 3000-6000 s |
| A: ramp 300 C/h (the wizard max_ramp is 300; estimate becomes 8.8 h) | 13.27 / 12.32 / 14.70 | yes / yes / yes | 0.019-0.022, 238 / 0.019-0.022, 240 / 0.023-0.027, 240 |
| B: A + T_test fraction 0.70 (T_test 910 C) | 10.18 / 9.73 / 10.05 | yes x3 | 0.023-0.026, 253 / 0.021-0.024, 247 / 0.025-0.030, 240 |
Option B meets the targets (nominal < 11 h, slow < 13 h, relay always reached). Cost: the loss model (K, alpha, beta) is fitted up to 910 C and extrapolated to 1285 C; in the sim the loss law has the same form so the cone rows do not degrade, a real kiln's radiation and element-resistance deviation is not tested. Option A alone leaves slow at 14.7 h (1.3 h margin). Not prototyped: relay before the dwell, shorter settle/dwell (their criteria are convergence tests, not fixed times; no unmet-criterion slack was found).

Firings with B (cone of S bot/mid/top, hold 10 min designed peak): bisque -0.01/+0.02/+0.01 (nominal), -0.01/+0.03/+0.02 (fast), -0.01/+0.01/0.00 (slow); cone 10 -0.00/+0.02/+0.00, -0.01/+0.02/0.00, slow +1.15/+1.41/-0.37 (hold 0: +1.65/+1.87/-0.19). The slow cone 10 over-fire is NOT the gains (same with FULL relay gains in A and B).

D (fallback L): the no-relay SIMC `az_res_simc_calc` (autotune_engine_allzones_relay.c:1354-1362) is dominated by tau, not L: tc = max(L, 0.034 tau) = about 1270 s and Ti = max(8 L, 0.3 tau) = about 11000 s whatever L is. Replacing L = 611 s by a hot L of 90 s changes Kp 0.0097 -> 0.0102 and Ti not at all (computed, not re-run), so option (1) does nothing for this kiln; the weak gains come from `AZ_RES_SIMC_TAU_FRAC` and `AZ_RES_SIMC_TI_TAU` against a tau of 20000-37000 s. Recommendation: with B the relay is always reached; keep the no-relay result but REFUSE it (plain reason) when its Ti > 3000 s or Kp x K < the loop-weak bound, because it under-fires by -0.9..-1.2 cone.

E (slow, cone 10): TC bias 0.7 / 1.0 for all zones (unmodified engine): the relay IS reached (14.3 / 15.6 h) but the over-fire bounds withhold gains (flags 0x22, kind 4, Kp NaN) for mid (bias 0.7) and for mid and top (bias 1.0), so no firing can start; the bias parameter is the fraction of the reading that follows the element rather than the soak mass (0.4 = reads mostly the wall, 1.0 = reads the element). The cold trace cannot pin it; Bot sits on the 0.4 bound. Causes of the +1.9: not gains (A, B), not bias alone; the Top zone (13 A, 3.1 kW) peaks at 1257 C while Bot/Mid sit at 1285 C and the run lasts 1.7 h longer: the final segment waits for the lagging zone, so the others soak extra (offsets are against the true field S; the controller's own reading column differs by < 0.05 cone, so it believed the cone was where it ended). Not isolated by a run: whether the wait comes from the dwell lock or the ramp lock.

F: no wizard default schedules exist in `templates/` or the HTTP sources; only the read-only catalogue `profiles_builtin.h` (published schedules). Not rerun.

## Phase 3 (2026-12-20): test fraction under plant mismatch, withheld gains, estimate
Plant mismatch knob (default off, `sim_kiln_set_mismatch(loss_hi, power_hi)` in sim_plant.c, `KILN_MM=loss,power`): total loss x(1 -> loss_hi from 900 to 1300 C), element power x(1 -> power_hi from 20 to 1300 C). Settings: A = ramp 300 C/h, fraction 0.85; B = 0.70; B2 = 0.78 (`docs/sim/owner_real_autotune_time_proto.patch.txt`, constants only). Rows: worst-zone cone offset of the true field S, bisque 04 / cone 6 / cone 10, 10 min hold arm; `wh` = zones with withheld gains; `top15` = slow variant with Top's current set equal to the middle zone's (Top-zone lag removed). Raw logs: C:\wt\ownerreal_logs\mm_*.txt (not committed).
```
mm=none      v0       | 13.3h R1 wh0 [+0.02 +0.01 -0.01] | 10.2h R1 wh0 [+0.02 +0.02 +0.02] | 10.0h R1 wh0 [+0.02 +0.02 -0.01]
mm=none      v1       | 12.3h R1 wh0 [+0.02 +0.02 +0.02] | 9.7h R1 wh0 [+0.03 +0.02 +0.02] | 11.3h R1 wh0 [+0.03 +0.02 +0.02]
mm=none      v2       | 14.7h R1 wh0 [-0.01 -0.20 +1.42] | 10.1h R1 wh0 [-0.01 +0.19 +1.41] | 12.6h R1 wh0 [-0.01 -0.20 +1.41]
mm=none      v2top15  | 14.3h R1 wh0 [-0.01 -0.17 -0.77] | 11.0h R1 wh0 [-0.01 -0.17 -0.77] | 12.1h R1 wh0 [-0.01 -0.17 -0.76]
mm=1.3,1.0   v0       | 12.5h R1 wh0 [-0.01 +0.01 -0.31] | 10.2h R1 wh0 [-0.02 -0.01 -0.29] | 10.1h R1 wh0 [+0.02 -0.01 -0.29]
mm=1.3,1.0   v1       | 10.5h R1 wh0 [+0.02 -0.01 -0.01] | 9.7h R1 wh0 [-0.02 -0.01 -0.02] | 12.2h R1 wh0 [-0.02 -0.01 -0.01]
mm=1.3,1.0   v2       | 12.6h R1 wh2 [nofire] | 9.9h R1 wh0 [-0.01 +4.21 -1.10] | 12.6h R1 wh0 [-0.01 +4.22 -1.10]
mm=1.3,1.0   v2top15  | 12.1h R1 wh0 [-0.00 +1.01 +2.78] | 11.5h R1 wh0 [-0.01 +1.00 +2.78] | 13.8h R1 wh0 [-0.01 +1.01 +2.78]
mm=0.8,1.0   v0       | 14.7h R1 wh0 [+0.02 +0.02 +0.02] | 10.5h R1 wh0 [+0.02 +0.03 +0.03] | 10.0h R1 wh0 [+0.02 +0.02 +0.03]
mm=0.8,1.0   v1       | 13.5h R1 wh0 [-0.02 +0.02 +0.03] | 9.7h R1 wh0 [+0.02 +0.02 +0.03] | 11.4h R1 wh0 [+0.02 +0.03 +0.03]
mm=0.8,1.0   v2       | 13.4h R1 wh0 [-0.01 +0.02 +0.02] | 9.9h R1 wh0 [-0.01 -0.01 +0.02] | 13.0h R1 wh0 [-0.01 +0.02 +0.01]
mm=0.8,1.0   v2top15  | 13.2h R1 wh0 [-0.01 -0.01 -0.00] | 11.0h R1 wh0 [+0.01 +0.02 +0.01] | 12.1h R1 wh0 [+0.01 +0.02 -0.01]
mm=1.0,0.92  v0       | 13.0h R1 wh0 [-0.01 -0.01 +0.01] | 11.1h R1 wh0 [-0.01 -0.01 +0.01] | 10.2h R1 wh0 [-0.01 -0.01 -0.01]
mm=1.0,0.92  v1       | 10.6h R1 wh0 [+0.02 +0.02 -0.01] | 9.9h R1 wh0 [+0.02 +0.02 -0.01] | 13.6h R1 wh0 [+0.02 -0.01 -0.01]
mm=1.0,0.92  v2       | 15.6h R1 wh0 [-0.01 +1.01 +6.36] | 9.9h R1 wh0 [-0.01 +1.01 +6.36] | 14.7h R1 wh0 [-0.01 +1.01 +6.36]
mm=1.0,0.92  v2top15  | 11.8h R0 wh3 [nofire] | 10.3h R1 wh0 [-0.01 -0.64 +1.51] | 15.0h R1 wh0 [-0.00 -0.64 +1.51]
```
Model minus true hold duty at 1200 / 1285 C per zone (A | B | B2), the loss model fitted up to T_test:
```
mm=none      v0 err(model-true) z0 z1 z2 at 1200/1285: A -0.02/-0.03 -0.02/-0.03 +0.04/+0.04 | B -0.02/-0.03 -0.01/-0.01 +0.05/+0.07 | B2 -0.04/-0.06 -0.02/-0.03 +0.04/+0.04
mm=none      v1 err(model-true) z0 z1 z2 at 1200/1285: A -0.02/-0.03 -0.02/-0.02 +0.03/+0.03 | B -0.04/-0.06 -0.01/-0.01 +0.04/+0.05 | B2 -0.02/-0.03 -0.01/-0.01 +0.03/+0.04
mm=none      v2 err(model-true) z0 z1 z2 at 1200/1285: A -0.01/-0.01 -0.02/-0.02 +0.05/+0.05 | B -0.11/-0.16 -0.06/-0.08 +0.03/+0.03 | B2 -0.02/-0.03 -0.03/-0.03 +0.05/+0.06
mm=1.3,1.0   v0 err(model-true) z0 z1 z2 at 1200/1285: A -0.03/-0.05 -0.03/-0.04 +0.02/+0.02 | B -0.13/-0.19 -0.13/-0.18 -0.09/-0.13 | B2 -0.07/-0.11 -0.06/-0.09 -0.01/-0.03
mm=1.3,1.0   v1 err(model-true) z0 z1 z2 at 1200/1285: A -0.03/-0.06 -0.02/-0.04 +0.02/+0.01 | B -0.12/-0.18 -0.11/-0.15 -0.07/-0.11 | B2 -0.04/-0.07 -0.04/-0.06 -0.01/-0.02
mm=1.3,1.0   v2 err(model-true) z0 z1 z2 at 1200/1285: A -0.03/-0.37 -0.54/-0.37 -0.40/-0.20 | B -0.26/-0.70 -0.72/-0.63 -0.58/-0.46 | B2 -0.07/-0.43 -0.58/-0.43 -0.44/-0.26
mm=0.8,1.0   v0 err(model-true) z0 z1 z2 at 1200/1285: A nan/nan -0.02/-0.01 +0.04/+0.05 | B +0.05/+0.07 +0.07/+0.11 +0.15/+0.20 | B2 nan/nan -0.00/+0.01 +0.07/+0.08
mm=0.8,1.0   v1 err(model-true) z0 z1 z2 at 1200/1285: A nan/nan -0.01/-0.01 +0.04/+0.04 | B +0.02/+0.03 +0.05/+0.08 +0.11/+0.15 | B2 +0.00/+0.01 +0.02/+0.04 +0.06/+0.08
mm=0.8,1.0   v2 err(model-true) z0 z1 z2 at 1200/1285: A -0.01/-0.01 -0.02/-0.01 +0.06/+0.07 | B -0.01/-0.01 +0.04/+0.07 +0.16/+0.21 | B2 +0.01/+0.02 +0.01/+0.03 +0.10/+0.12
mm=1.0,0.92  v0 err(model-true) z0 z1 z2 at 1200/1285: A -0.03/-0.05 -0.03/-0.03 +0.03/+0.03 | B -0.06/-0.08 -0.03/-0.03 +0.04/+0.04 | B2 -0.06/-0.09 -0.03/-0.04 +0.03/+0.03
mm=1.0,0.92  v1 err(model-true) z0 z1 z2 at 1200/1285: A -0.04/-0.06 -0.02/-0.03 +0.02/+0.03 | B +0.00/+0.01 +0.01/+0.02 +0.06/+0.09 | B2 -0.01/-0.01 -0.01/-0.01 +0.04/+0.05
mm=1.0,0.92  v2 err(model-true) z0 z1 z2 at 1200/1285: A -0.01/-0.01 -0.02/-0.51 +0.05/-0.37 | B -0.08/-0.11 -0.06/-0.56 +0.05/-0.38 | B2 -0.01/-0.01 -0.02/-0.52 +0.06/-0.36
```
Reading: wherever A fires, B is within 0.1 cone of A in every firing (the feedback absorbs the extrapolation: the model-minus-true hold duty is up to 0.19 (B) against 0.06 (A) in the nominal kiln with 1.3x loss, but the cone rows do not move). Where A fails (slow with 1.3x loss: two zones withheld; slow with Top at the middle's current and 0.92 power: relay not reached), B completes. The large offsets in the slow rows (+1.4, +4.2, +6.4) are the same under A, B and B2 (a kiln that cannot reach 1285 C or the Top-zone lag), not the fraction. B2 is not faster than B (9.8-13.6 h against 9.7-11.5 h). Recommendation: fraction 0.70.

Withheld gains (all with unmodified code, bias on all zones): the bound is `az_res_gains_ok` (autotune_engine_allzones_relay.c:1174-1181): `ti_s < l_s` ("integral faster than the dead time") with the L the result carries. For the zones that were withheld, the relay-matched FOPDT gave no positive L (`aaz_fopdt_at_w`, autotune_allzones_ident.c:721-730: phase lag at the relay frequency below atan(w tau); the relay found Tu 3-14 s, a fast mode, Ku 1-3.7), so `az_res_full` (relay.c:1457-1461) fell back to the cold-start tangent L (flag TANGENT_L 0x2): 591 s (bias 0.7 middle), 549 and 577 s (bias 1.0 middle and top). Ti is 2.2 Tu floored at the measured relay period = about 300 s, so Ti 300 < L 549-591: refused, flags 0xA8022, Kp and Ti NaN. The operator sees an autotune that ends DONE after 14-15 h with those zones refused (BOUNDS) and no PID constants. The bound is right in principle but is applied to the wrong L: the cold tangent is the tube lag at ambient (437 s cold), not the dead time at 1105 C (10-30 s in the same run's relay zones). Prototype (`owner_real_bounds_proto.patch.txt`: do not compare Ti with a tangent L): all zones get gains (Kp 0.0144-0.030, Ti 245-302 s) with bias 0.7 and 1.0, bisque -0.03..+0.01, cone 6 within 0.5, slow cone 10 +1.5..+1.8 (the Top lag, separate package). Occurrence: unmodified code withholds on slow at bias 0.7 (1 zone) and 1.0 (2 zones), none on nominal; A withholds slow bias 1.0 (2 zones); B and B2 withhold none at bias 0.7, 1.0 or the fit (0.4/0.72/0.95). Bias physically: the share of the reading that follows the element rather than the soak mass; a tube tip a few cm from the coil in a 3-zone kiln plausibly sits at 0.5 to 0.9; 0.4 (mostly wall) and 1.0 (touching the element) are the edges.

Start estimate (`owner_real_estimate_proto.patch.txt`: checkpoint hold 3300 s, climb at half the rate, settle 10800 s, dwell 12600 s, relay 3600 s), start estimate minus actual (h):
| setting | nominal | fast | slow | small_tau60 | size_3h_3z | size_6h_3z |
|---|---|---|---|---|---|---|
| A (ramp 300, 0.85) | +1.60 | +2.55 | +0.17 | +4.59 | +4.28 | -0.95 (the run stops at the checkpoint, flags 0x25) |
| B (0.70) | +3.87 | +4.33 | +4.00 | +4.81 | +4.77 | -0.37 |
| B2 (0.78) | +4.45 | +3.18 | +1.88 | +4.62 | +4.27 | -0.87 |
No under-prediction above 30 min except size_6h_3z (the tau-6 h kiln needs 14.5-15.4 h): a start estimate without measurements cannot track a kiln time constant 2x the owner's; it should be re-made at the checkpoint from the measured tau. No kiln here is refused that finishes (all estimates are under 14.9 h). The previous formula (12.1 h) under-predicted by 3.4-3.9 h.

## Phase 4 (2026-12-20, package attime): the rules as built
Built in the engine (host and sim only, nothing run on hardware):
- The all-zones ramp follows the wizard max ramp (`AUTOTUNE_AZ_RAMP_RATE_C_PER_HR` 150 is now the fallback, used when the max ramp is absent, zero, negative, NaN or over 1000 C/h; 601 to 1000 clamps to 600 C/h). The candle (80 C/h to 120 C, 1 h hold) is unchanged.
- The default T_test is max(0.70 x kiln max, min(0.85 x kiln max, 800 C)) (`autotune_az_default_t_test_c`, was 0.85 x max): 910 C on the owner's 1300 C kiln, 765 C on 900 C, 800 C on 1000 C. The checkpoint T_cp = T_start + 0.75 (T_test - T_start) follows it.
- `az_res_gains_ok` keeps `ti_s < l_s` for a relay-matched L only; a FULL TANGENT_L result is not compared with Ti and stores 0.25 x tangent as `ff_l_s`.
- No refusal for a slow no-relay Ti (withdrawn in review). An Accept-blocked run names its cause on the dashboard (relay done but fit failed, skipped for time, over the limit) and what to do.
- Max ramp 601..1000 clamps to 600; the S8 start check clamps the ramp (0.8 x S8 limit) instead of refusing.
- Start estimate = candle + (T_cp - T_start)/min(rate, 240) + 3300 s + (T_test - T_cp)/min(rate, 195) + settle 2700 s + dwell 5400 s + relay 3600 s. Live estimate: settle counts down; climb at 195 C/h before the checkpoint, commanded rate after; after the fit settle = clamp(0.10 tau, 1200, 10800) s and the Q4 curve-cap climb.
- Start refusal only over the cap + 1.5 h; any estimate over the cap warns in words. The checkpoint stop rule is origin/dev's, unchanged (`az_ws_est_decision_s`).

Guard-1 trips in count mode (rerun of the owner matrix before the guards package g12): 1 trip on fit nominal, bias 0.7 nominal, bias 1.0 nominal and fast, loss 1.3 nominal and fast, loss 0.8 nominal, power 0.92 nominal and fast; 0 on the other rows. Acceptance after g12 is zero on every row. After g12 (rerun, ARM1ONLY): 0 trips on 16 rows; 1 trip on bias 1.0 nominal (4.75 h) and bias 1.0 fast (4.68 h), zone 0 in the checkpoint hold; all 18 rows DONE, longest 12.06 h (loss 0.8 fast).

Result table (`sim_tube_study` part ownerreal, wizard settings only, ramp 300 C/h, fraction 0.70, start estimate 9.94 h on every row). Total time, relay reached (R1 on every row), Kp / Ti of the zones (Bottom, Middle, Top), kinds: all FULL, no refused zone. Cone offsets: worst-zone offset of the true field S, hold arm 10 min, Bottom / Middle / Top, bisque 04 | cone 6 | cone 10.
```
fit       nominal 10.18 h Kp 0.0226/0.0226/0.0262 Ti 253 | bisque -0.01/+0.02/+0.01 | cone6 -0.00/+0.02/-0.00 | cone10 -0.00/+0.02/+0.00
fit       fast     9.73 h Kp 0.0208/0.0209/0.0242 Ti 247 | -0.01/+0.03/+0.02 | -0.01/+0.02/+0.00 | -0.01/+0.02/-0.00
fit       slow    10.05 h Kp 0.0252/0.0253/0.0295 Ti 240 | -0.01/+0.01/-0.00 | -0.06/+0.19/-0.19 | +1.15/+1.41/-0.37
loss 1.3  nominal 10.19 h Ti 272 | -0.02/+0.01/-0.00 | -0.01/+0.00/-0.01 | +0.07/+0.19/-0.29
loss 1.3  fast     9.71 h Ti 275 | -0.02/+0.02/+0.00 | -0.01/+0.01/-0.00 | -0.02/-0.00/-0.01
loss 1.3  slow     9.93 h Ti 242 | -0.01/+0.00/-0.01 | +4.20/+4.21/+2.23 | +0.26/+0.26/-1.10
loss 0.8  nominal 10.48 h Ti 274 | -0.01/+0.02/+0.01 | -0.00/+0.03/+0.01 | -0.01/+0.03/-0.00
loss 0.8  fast     9.71 h Ti 245 | -0.01/+0.02/+0.01 | -0.01/+0.02/+0.01 | -0.01/+0.03/+0.02
loss 0.8  slow     9.95 h Ti 240 | -0.01/+0.01/+0.00 | -0.01/+0.01/-0.00 | -0.00/+0.01/+0.02
power 0.92 nominal 11.06 h Ti 259 | -0.01/+0.01/+0.00 | -0.01/+0.01/-0.00 | -0.00/+0.01/-0.00
power 0.92 fast     9.92 h Ti 284 | -0.01/+0.02/+0.00 | -0.01/+0.02/-0.00 | -0.01/+0.01/-0.01
power 0.92 slow     9.88 h Ti 255 | -0.01/+0.00/-0.00 | +0.28/+1.01/-0.29 | +6.36/+6.36/+3.83
bias 0.7  nominal 11.22 h Ti 254 | -0.01/+0.03/+0.01 | -0.01/+0.02/+0.00 | -0.01/+0.02/+0.00
bias 0.7  fast    10.92 h Ti 275 | -0.01/+0.03/+0.01 | -0.01/+0.02/+0.00 | -0.01/+0.03/+0.00
bias 0.7  slow    11.63 h Ti 248 | -0.01/+0.01/-0.00 | -0.08/+0.00/-0.47 | +1.80/+1.81/-0.20
bias 1.0  nominal 13.80 h Ti 243 | -0.02/+0.04/+0.01 | -0.01/+0.01/-0.00 | -0.02/+0.01/+0.00
bias 1.0  fast    12.05 h Ti 267 | -0.02/+0.04/+0.01 | -0.01/+0.03/-0.00 | -0.02/+0.02/-0.01
bias 1.0  slow    13.24 h Ti 245 | -0.02/+0.01/-0.01 | -0.05/-0.00/-0.41 | +1.53/+1.54/-0.32
```
The hold-0 arm of bisque 04 reads about -0.45 on the nominal and fast variants (the zero-hold arm only reaches the chart temperature); slow reads -1.21 / -0.42 / -0.68. Over-fires that remain are the same plant effects as in phase 3, none from the fraction or the ramp: slow cone 10 (+1.15 .. +1.80 fit and bias rows, +6.36 with 0.92 power) comes from the weak Top zone (a separate package); slow with 1.3x loss over-fires cone 6 by +4.2.
Rerun: `KILN_TUBE_PART=ownerreal`, `KILN_OWNERREAL_VARIANTS=0|1|2`, `KILN_TUBE_BIAS`, `KILN_MM="loss,power"`. `KILN_TUBE_TTEST=<C>` and `KILN_TUBE_MAXRAMP=<C/h>` replay the phase 3 setting A (`KILN_TUBE_TTEST=1105 KILN_TUBE_MAXRAMP=300`). `KILN_TUBE_PART=stockest` prints the stock-kiln estimates.

Estimate against actual (hours, start estimate / actual): owner nominal 9.94 / 10.18, fast 9.94 / 9.73, slow 9.94 / 10.05; small_tau60 10.01 / 9.33; size_3h_3z 10.01 / 9.36. The gate: never short by more than 0.5 h, not long by more than 1.5 h. size_6h_3z (a 6 h time constant) is re-made at the checkpoint from the measured tau.

Finding, not fixed here (guards are another package): every owner nominal run, and several mismatch rows, count one guard 1 trip in the study's count mode at about 7.0 h, in the settle at T_test 910 C, on the Top zone ("heating failed: rose only 0.81 C in 5.0 min, need 2.50 C"). A real run would end at the first trip. It is in the prototype logs of phase 3 too.

### E3Q defaults pass (report only, shipped defaults: T_test max(0.70 x max, min(0.85 x max, 800 C)), wizard max ramp 300 C/h, last 100 C at 150 C/h)
Relay arm (hours, kinds): big_uncoupled 11.6 h, top_loss 11.5, size_3h_3z 11.5, size_6h_3z 14.4 (no dwell), size_90min_3z 8.7, small_tau30_b50 10.3 (zone 2 kind 0), small_tau60_pwr1p5 10.2, all FULL on the 1300 C kilns (T_test 910 C). Low-maximum kilns: 900 C size_3h_3z 10.1 h (T_test 765 C), 900 C small_tau60_pwr1p5 10.7 h (765 C), 800 C size_90min_3z 7.7 h (T_test 680 C), all FULL. Fit-failed arm: Ti 2.9x to 12.2x the oracle on the large kilns (Kp 0.5-0.86x), kinds QUICK.
Why the floor: the first defaults (T_test 0.70 x max on every kiln) gave a 900 C small_tau60_pwr1p5 kiln T_test 630 C, and every zone was REFUSED there ("zones did not settle within 4 h of the hold at T_test"; origin/dev at 765 C and ramp 150 gave FULL gains). T_test was the cause, not the ramp (630 refused at ramp 150 and 300; 765 FULL at both).

### Tangent ff_l, before and after (bias 1.0, slow variant, T_test 1105, ramp 300)
Zones 1 and 2 are FULL + TANGENT_L. ff_l_s 609 / 637 s before, 197 / 204 s after; zone 0 unchanged (68 s). Kp and Ti unchanged. Cone 10 hold-10 offsets +1.52/+1.55/-0.32 before, +1.51/+1.55/-0.32 after; bisque and cone 6 within 0.02 (cone 6 Top -0.41 both). 0 trips either way.

### Checkpoint estimate error (E3Q sweep, stop disabled, 5 seeds, both arms)
Estimate (checkpoint time + live estimate - relay) minus the 16 h cap, runs that finished with a dwell result (min / median / max, h): big_top_loss_x1p5 -7.0 / +0.32 / +0.64 (actual 11.4-15.8 h); asym_unc_toploss -0.91 / +0.40 / +0.64 (14.4-16.0); size_6h_3z -1.31 / +0.41 / +2.42 (14.4-15.8, 17 of 27 runs dwell); hold_1p20 +6.5 (5 usable of 25, actual 15.6); hold_1p10 and hold_1p20 estimate 21-22 h against 14.5-15.6 h (REACH_STOP). All other presets are 0.1-9 h under the cap. Seeds 4 and 5 of size_6h_3z: settle estimated 5190 s, actual 310 s; climb estimated about 20300 s, actual 14977 s (the climb ended at 1068 C, below the nominal 1111); dwell 5400 against 5100. Settle length is bimodal on the big kilns (300-500 s when the zones are already in band, 5-10 ks when not) and not tau-driven, so no margin of 1.5 h or less avoids stopping kilns that would finish. The stop decision therefore stays origin/dev's; a better settle predictor is open work (ROADMAP).

### Low-maximum kilns at the shipped defaults (relay arm, seed 1; NEW = default T_test, ramp 300; OLD = 0.85 x max, ramp 150)
small_tau60_pwr1p5: 900 C NEW 10.9 h FULL, OLD 12.8 h FULL; 1000 C NEW 10.7 h (T_test 800) FULL, OLD 11.5 h FULL; 800 C NEW 9.3 h all zones REFUSED (no dwell result, T_test 680), OLD (ramp 150) 14.0 h FULL. size_90min_3z: 800/900/1000 C NEW 8.0/8.2/8.0 h, OLD 9.4/10.0/10.7 h, all FULL. size_3h_3z: NEW 7.9/10.2/10.6 h, OLD 9.3/13.5/13.3 h, all FULL. Open: small_tau60_pwr1p5 on an 800 C kiln (T_test 680) does not settle at ramp 300 but does at 150; at 900 C with T_test 630 it fails at either ramp.
