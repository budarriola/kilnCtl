# ownerkiln: the owner's real kiln as a named sim plant (2026-12-24, round 2)

Host simulation only. No board or kiln was touched; every input is the logged run `logs/kiln_runs/autotune_2026-12-24/` (read-only copy made once per fit).
Plant = variant 3 of `sim_kiln_owner_params_real` (`SIM_OWNER_REAL_OWNERKILN`, also `sim_kiln_preset_by_name("ownerkiln")`): `sim_realexec` with `RX_VARIANT=3`,
`sim_tube_study` with `KILN_OWNERREAL_VARIANTS=3`. Existing plants and gates are unchanged (see "Existing plants stay bit-identical"). Zone order in the sim: 0 bottom, 1 middle (J7), 2 top (log z2 / z1 / z0).

## What round 2 changed
Round 1 fitted the three-node plant (element, load, tip) with a hand-pinned radiative coefficient. Its heating RMS was 7 to 10 C and the 120 C hold did not fit. Round 2 adds:
1. **An outer wall node** (per zone, ownerkiln only). The load node is the hot face. It is coupled to a large outer insulation node, and the loss to ambient leaves from the outer node.
2. **A conductivity law instead of a free coefficient.** Both wall conductances are scaled by the insulating firebrick conductivity at the mean temperature of their segment. The radiative coefficient is gone (pinned at 0).
3. **A moisture sink** (per zone). The load node loses power while it is above an onset temperature, until a fitted energy has been absorbed. The log needs it: see "The 120 C hold".
4. A refit on the whole log: the full heating run and the cool-down logged up to the moment of copying.

## Data used (timestamps checked)
| item | value |
|---|---|
| `readings.csv` copied | 2026-12-25 01:14 UTC, 2441 rows |
| first row | 2026-12-24 17:59:59 UTC (elapsed 0 s) |
| last row | 2026-12-25 01:14:12 UTC (elapsed 26053 s, 7 h 14 min) |
| heat stopped by the owner | 2026-12-24 23:00:05 UTC (elapsed 18006 s), at 584 / 600 / 595 C bottom / mid / top |
| cool-down used | 23:00:05 to 01:14:12 UTC, 2 h 14 min, ending at about 340 / 370 / 372 C |

Round 1 said the fit used cool-down "to 01:25 UTC". That was wrong. Its last bin was at 25485 s, which is about 01:05 UTC, and a log cannot hold rows from after the time it was copied. The kiln was still above 335 C at the end of this data.
Warm-up ramp 80 C/h to 120 C, a 120 C hold, a climb to 598 C, then heat off.
Cool-down rows (run_state idle) have empty zone columns. They come from the raw channels: top = `ch2_temp_c`, middle = `safety_tc_c` (J7), bottom = `ch1_temp_c`,
plus a per-channel offset measured on the heating rows above 200 C (zone minus raw: 3.51 / 3.53 / 3.40 C top / mid / bottom).
Binned to 30 s: `docs/sim/data/ownerkiln/ownerkiln_replay.csv` (868 bins: 601 heating, 267 cooling; 201 of the heating bins are the "late climb" used as a hold-out).

## Heat input
Input per zone = commanded duty x measured element current x 240 V, current taken per zone and temperature (hot on-current bottom / mid / top 14.68 / 13.38 / 14.34 A, 5 percent higher cold).
Heat input is not fitted. The heater window phase is one parameter (`heater_delay_s`, replay only; the real executor models its own window).

## Plant structure
Per zone: element node E and load node L (the hot face) as before, plus the outer wall node W and the moisture sink on L. Tip node and protection tube as before.
```
heater -> E --g_el--> L --g_lw(k)--> W --g_wa(k)--> ambient        E --g_ea--> ambient
                      |  (moisture sink)         zones exchange heat through E
```
`g_lw` and `g_wa` are the fitted values (at the conductivity of K-23 at 300 C) times k(T) / k(300 C), where T is the mean temperature of the segment: (L + W) / 2 for `g_lw`, (W + ambient) / 2 for `g_wa`.

### Conductivity law (an assumption, not data)
No data sheet is in the repo. The values below are typical for a 2300 F class insulating firebrick (K-23 class) and are written from memory, **not checked against a manufacturer's sheet**:
| mean temperature C | 200 | 400 | 600 | 800 | 1000 | 1200 |
|---|---|---|---|---|---|---|
| conductivity W/mK | 0.12 | 0.14 | 0.17 | 0.21 | 0.26 | 0.32 |
Linear between points. Only the ratio to the value at 300 C (0.13) is used, so a wrong absolute value is absorbed by the fit; a wrong growth is not.
**Everything above 598 C is extrapolated on this assumption.**
Bracket: `KILN_OWNERKILN_HILOSS=0.7` or `1.3` multiplies the conductivity growth above 600 C (k minus k at 600 C) by that factor. Below 600 C nothing changes, so the replay gate is the same for every bracket. The gated plant is the nominal one (no variable).
A small radiative or convective skin loss at the outer node was not added: the cool-down does not identify it, so it would be a free parameter without data.
`KILN_OWNERKILN_DRY=1` turns the moisture sink off (a dried-out kiln, used for the standard rows).

### Existing plants stay bit-identical
The outer wall is a new field set (`c_w_j_per_c`, `g_lw_w_per_c`, `wall_hi_scale`, plus the moisture sink fields) in `sim_plant_cfg_t`. Zero (every other plant) bypasses it with a branch that does the old arithmetic exactly.
Proof run: `check_e3q_shift_bounds.ps1 -Base 663a8d1e8` PASS (111 entries, 0 loosened); host build and run of `sim_realexec` (self-check "all passed (0 failed)") and of the main host-test executable (includes `test_sim_plant_three_node` and `test_sim_kiln`, exact-value checks): unchanged.
Limits of the new node: it is stepped by `sim_kiln_step` only (the single-zone `sim_plant_three_node_step` ignores it), the linearisation functions use the series conductance at reference conductivity and ignore the wall node, and `sim_kiln_steady_state` solves the wall chain exactly.

## The 120 C hold
The logged temperature is flat at 117 to 119.5 C for about an hour while the duty is a steady 0.17. That is 600 W per zone going somewhere at 118 C. Sensible heat and loss cannot do it: round 1's plant drifted up by more than 20 C over the hold, and so did the first round 2 fit without the sink.
The likely cause is water boiling out of new brick, wash and ware (a latent-heat sink). Round 2 models it as energy the load node can still give away while above an onset temperature. The fit says 0.78 / 3.18 / 6.15 MJ (bottom / mid / top), 10.1 MJ in all, onset 113.2 C.
That is about 4.5 kg of water at 2.26 MJ/kg. It is a fitted number for this one run, not a measurement, and the cause is an inference. A dry second firing has none of it. The conductance of the sink sits on its upper bound (400 W/K): it behaves like a clamp.

## Fit method
Free parameters (33, bounded, log scale where positive): per zone total capacity, outer-wall conductance to ambient, element-load conductance, hot-face-to-wall conductance, outer-wall capacity, moisture energy, tip weight, tube wire diameter;
element share, element-ambient fraction, two zone-to-zone exchange conductances, transport delay, heater delay, moisture onset temperature and conductance. The radiative coefficient is pinned at 0.
Optimiser: Levenberg-Marquardt, finite-difference Jacobian, six starts (the committed values plus five splits of heat between a light element node and a heavy wall node), in `sim_ownerkiln.c` (`OK_FIT=1`).
**One command:** `python docs/sim/data/ownerkiln/fit_ownerkiln.py <run folder>` (about 5 minutes: data, build, three fits in parallel, `.inc` files, rebuild, replay test, `fit_report.txt` next to the data).
It copies `readings.csv` first (the logger may still be appending). **Re-run it when the whole cool-down is logged** (same command, same folder): it picks up the new rows and rewrites the replay data, plant values, tolerances and report. `--no-write` leaves the committed files alone.
The three fits: (1) the late climb above 255 C held out (hold-out = that climb), (2) the whole cool-down held out, (3) every bin (the committed plant).
The committed values are the start of the next fit, so a re-run refines them. The first round 2 fits from a neutral start ended in worse local optima (heating RMS up to 7 C); the committed values descend from the best of those runs.
The outer-wall capacity is bounded to a physical range (3e4 to 4e5 J/K per zone: about 120 kJ/K of K-23 for the whole kiln plus jacket and lid). With a free capacity (up to 5e7) the fit was better by about 1 C RMS, but then the wall never warms and is an ambient tie, not a wall.

## Validation (committed plant; C)
Heating = 601 bins from 17:59:59 to 23:00:05 UTC. Cooling = 267 bins to 01:14:12 UTC. Hold = the 120 C hold, binned seconds 5800 to 9500 (124 bins).
| zone | heating RMS / worst | 120 C hold: mean error / worst / drift | cool-down RMS / worst | hold-out (a) late climb RMS / worst | hold-out (b) cool-down RMS / worst |
|---|---|---|---|---|---|
| bottom | 1.5 / 3.5 | -0.4 / 1.7 / -1.1 | 1.7 / 4.4 | 3.5 / 5.6 | 38 / 53 |
| mid | 4.0 / 8.3 | -0.7 / 3.0 / +1.1 | 4.8 / 14.9 | 19.8 / 34.2 | 63 / 82 |
| top | 4.0 / 9.3 | +1.3 / 2.7 / +2.5 | 2.7 / 13.0 | 27.8 / 49.7 | 66 / 85 |
Drift = mean error of the last 10 hold bins minus the first 10. Hold-outs are predictions of a fit that never saw those bins (fits 1 and 2 of `fit_report.txt`); the other columns are the committed fit (fit 3, every bin).
| target | result |
|---|---|
| heating RMS at most 4, worst at most 10 | met on bottom; mid 4.02 and top 3.995 are at the limit; worst met everywhere |
| hold drift at most 3 | met (1.1 / 1.1 / 2.5) |
| cool-down RMS at most 4 | bottom and top met, **mid 4.8 not met**; worst 14.9 C (mid) and 13.0 C (top) just after the stop |
| hold-out RMS at most 6 | **not met**: (a) bottom 3.5 met, mid 19.8 and top 27.8 not; (b) 38 to 66, not met |
What limits it:
- Hold-out (b): the heating data leave the two wall conductances loose, and a fit that never sees the cool-down predicts the cooling 35 to 62 C too fast. The cool-down is the data that fixes the wall conductances; it cannot also be a clean prediction test of them.
- Hold-out (a): the plant trained on the heating below 255 C extrapolates the climb badly on mid and top (bias -16 and -23 C): heat capacity and loss at higher temperature are not constrained by the low-temperature part. Bottom predicts well.
- Mid cool-down: the mid simulated reading is 9 to 15 C too hot from the end of the climb until about 12 minutes after the stop (the end of the climb carries into the cool-down). The mid fit also pushes its element-load conductance to the bound (600 W/K): the mid thermocouple (J7, the safety channel) does not follow the same node structure as the other two.
- The fit is a local optimum: the six starts end at RMS 3.4 to 36 (`fit_report.txt`, `FITSTART` lines). The best start is the previous solution refined.

### Parameters on a bound (committed fit)
| parameter | value | bound | acceptable? |
|---|---|---|---|
| element-load conductance, mid | 600 W/K | upper | no: the mid element and load are one node in effect; the model class is stretched there |
| exchange mid-top | 60 W/K | upper | partly: the zones are tightly coupled; more would change little |
| tip weight on the element, mid and top | 0.98 | upper | acceptable: the thermocouple reads the element side; the cap is the limit of the tip model |
| tube wire diameter, bottom / mid / top | 1.0 mm | lower | no: the fit wants less sensor lag than the tube model gives and the free transport delay (12 s) absorbs the rest. The tube lag is not identified |
| heater delay | 60 s | upper | yes: it is one heater window; more would be a thermocouple lag, not a relay phase |
| outer-wall capacity, all three | 400000 J/K | upper | yes, deliberately: the physical cap. The fit would take more (an ambient tie) |
| hot face to wall, mid | 0.503 W/K | lower | yes: 0.003 above the bound, nothing else limits it |
| moisture conductance | 400 W/K | upper | yes: a clamp at the onset temperature; a stiffer value changes nothing visible |
The radiative coefficient is pinned at 0, not fitted. Counting per value: 13 of the 33 sit on a bound (mid element-load, mid-top exchange, 2 tip weights, 3 wire diameters, heater delay, 3 wall capacities, mid hot-face-to-wall, moisture conductance); the ones that matter are the mid element-load conductance and the tube lag.

## Replay gate
`sim_ownerkiln` (host test) replays the recorded input and requires every simulated reading to stay inside the tolerance of the recorded one, separately for heating and cooling, per zone.
Tolerances, generated into `sim_ownerkiln_tol.inc` (same rule as round 1: RMS x 1.25 + 0.3 C, worst x 1.25 + 1.0 C of the committed residuals):
| | bottom | mid | top |
|---|---|---|---|
| heating RMS / worst | 2.2 / 5.5 | 5.4 / 11.5 | 5.3 / 13.0 |
| cooling RMS / worst | 2.5 / 6.5 | 6.3 / 20.0 | 3.7 / 17.5 |
Round 1 allowed 9 to 12 C heating RMS; the bottom zone is 4 times tighter now.
Negative test (`tools/negtest.ps1 -Mutations`, plant builder in `sim_kiln_presets.c`, baseline passes, real tree unchanged):
| mutation | result |
|---|---|
| heat capacity x1.3 | CAUGHT (all 12 checks fail) |
| heat capacity x0.7 | CAUGHT |
| loss x1.3 on the hot-face-to-wall conductance | CAUGHT |
| outer wall capacity x0.5 | CAUGHT (cooling bottom RMS and worst, cooling top RMS) |
| moisture energy x0.5 | CAUGHT |
| outer wall removed (capacity 0) | CAUGHT |
| **outer-wall-to-ambient conductance x1.3** | **MISSED** (RMS moves by 0.01 C) |
The last one is a limit of the data, not a bug: with a 4e5 J/K wall that the log does not distinguish from an ambient tie, the outer-skin loss is not constrained, so no replay tolerance can see it. It is the term that matters on a long hot firing.
The round 1 loss mutation (the single load-to-ambient conductance) has no direct equivalent now; the loss path is the two wall conductances.

## Standard rows (report only; no gate above 598 C)
Plant variants: nominal conductivity law, and the 0.7 (low) and 1.3 (high) brackets on its growth above 600 C. Moisture sink off (dry kiln). Cone 6 = 1222.2 C. Autotune on wizard settings, 16 h limit.
The 3-zone autotune stores no gains on any bracket ("zone 2 above the band, heater off for 30 min (neighbours heat it)", result kind 0). The 1-zone autotune ends with kind 4 (relay measured: K 1519 C, tau 16385 s, L 19 s) but **no PID constants (Kp nan)**.
So the firings use the nominal owner_real autotune gains (3 zones `docs/sim/data/g1slow_plants/R_0_22000.txt`, 1 zone `docs/sim/data/onezone/reh_v0.txt`): **a deviation, because this plant's own autotune stored no usable gains.**
| row | end state | duration | T_test used | guard trips | cone error bottom / mid / top C | peak |
|---|---|---|---|---|---|---|
| autotune, 3 zones, all three brackets | DONE, no result kept | 11 h 39 min | 810 C (lowered from 1222.2 by measurement) | 18 counted, none stopped it; the 6 listed are ESP guard 1 (heating failed) on zone 0 at 8.64, 8.72, 8.89, 9.05, 9.14, 9.22 h | n/a | 840 C |
| autotune, 1 zone, all three brackets | DONE, kind 4, no PID | 10 h 17 min | 910 C | 0 | n/a | 915 C |
| cone 6 firing, 3 zones, nominal | finished | 16 h 28 min | n/a | 0 | -7.3 / +0.04 / +0.02 | 1110 / 1216 / 1214 C |
| cone 6 firing, 3 zones, low 0.7 | finished | 16 h 28 min | n/a | 0 | -7.0 / +0.05 / +0.02 | 1114 / 1216 / 1214 C |
| cone 6 firing, 3 zones, high 1.3 | finished | 16 h 28 min | n/a | 0 | -7.5 / +0.04 / +0.02 | 1106 / 1216 / 1214 C |
| cone 6 firing, 1 zone, nominal | finished | 10 h 32 min | n/a | 0 | +0.31 | 1213 C |
| cone 6 firing, 1 zone, low 0.7 | finished | 10 h 22 min | n/a | 0 | +0.11 | 1213 C |
| cone 6 firing, 1 zone, high 1.3 | finished | 10 h 46 min | n/a | 0 | +0.56 | 1213 C |
The autotune rows do not differ between brackets because the autotune never takes the hot face above where the brackets act (T_test 810 and 910 C). The bottom zone of the 3-zone firing ends 7 C short of cone 6.
Round 1 for comparison (different plant): the 3-zone firing tripped guard 3 at 7.75 h with the cone 30 C short; with the wall node and the conductivity law the firing finishes.

Full power from cold, three zones at duty 1 (`OK_REACH=1`):
| bracket | steady reading bottom / mid / top C | time to 1222 C bottom / mid / top | climb at 1222 C, next 5 min, bottom / mid / top |
|---|---|---|---|
| low 0.7 | 1813 / 2028 / 2024 | 8 h 13 min / 5 h 45 min / 5 h 47 min | 0.72 / 1.64 / 1.63 C/min |
| nominal | 1727 / 1942 / 1939 | 8 h 25 min / 5 h 45 min / 5 h 47 min | 0.60 / 1.63 / 1.62 C/min |
| high 1.3 | 1665 / 1880 / 1876 | 8 h 39 min / 5 h 45 min / 5 h 47 min | 0.50 / 1.62 / 1.62 C/min |
The steady temperatures are far above any real firing (the plant has no ware load, lid or floor loss beyond the wall), so read the climb rate at 1222 C and the time to reach it, not the steady value.

## Comparison with the existing plants (same heat input in watts, `compare_and_reach.txt`)
Time to the first 100 C reading against the log and the rise at the end of the measured range (the log is 1.00):
| plant | 100 C time plant / log, bottom / mid / top | rise at the end of the heating range, ratio, bottom / mid / top |
|---|---|---|
| ownerkiln | 1.01 / 1.06 / 1.05 | 1.00 / 1.02 / 1.02 |
| owner_real | 0.95 / 0.91 / 0.86 | 1.17 / 1.20 / 1.37 |
Full power from cold, 300 to 450 C: ownerkiln 4.7 / 5.3 / 4.7 C/min; the log's own climb at duties 0.7 to 1.0 from 300 C was 7 to 8 C/min, so the plant is still slower than the real kiln in that stretch.

## What the data cannot tell
Loss above 598 C (conductivity law assumed), the outer-skin loss (not identified, the replay gate cannot see it), the tube lag (wire diameter on its lower bound), ware load, lid and floor losses, coil ageing, and the moisture is one run's.
A run to 900 C or more, and a later dry firing, would pin the high-temperature loss and the moisture term. Re-run `fit_ownerkiln.py` on any longer log.

## Energy counter check (measure only)
- The poll log has no energy field: `poll.jsonl` carries `power_w` only (no `energy_wh`, no counter). The Pico counter's first and last values and their difference are therefore not in the log and cannot be reported.
- From the code (`firmware/SaftyFW/src/current_sense.c`, lines 436 to 480): the Pico's `energy_wh` adds `p_total_w x 0.05 s / 3600` every pass, and `p_total_w` is the sum of `p_avg_w`. So **its counter follows `power_w` (19.5 kWh by the sampled column), not the duty-based 23.4 kWh**, to the extent `power_w` is that same `p_total_w`. This is inferred from the code, not measured.
  The totals over the log: duty x current x 240 V 23.43 kWh, sampled amps x 240 V 23.15 kWh, relay-on snapshots 22.40 kWh, sampled `power_w` 19.50 kWh.
- Can `p_avg_w` under-read when the heaters cycle? Yes, from the code: `p_avg_w = V x i_conducting x conduction_fraction`.
  `i_conducting` is the **last filtered reading that was above `i_present_a`**, and the reading is a 0.5 s low-pass of the amps. On the falling edge of a pulse the filter passes through the threshold, so the held value is a sample just above `i_present_a`, not the plateau current. It stays at that low value until the next pulse.
  `conduction_fraction` counts samples with the filtered reading above the threshold over the last 120 s, so it also under-counts short pulses (the rise and fall of the filter eat time at both ends).
  The product therefore under-reads most when pulses are short and far apart (low duty, a few seconds on in the 60 s window) and approaches the truth at duty near 1 (no falling edges). That matches the measured pattern: `power_w` over the duty-based figure is 0.53 (under 1.5 kW), 0.55 (1.5 to 5 kW), 0.82 (5 to 7 kW), 0.93 (7 to 9 kW).
  A threshold that zeroes small currents is not the main cause (the sampled amps sum agrees with the duty figure within 1 percent), and the samples are evenly spaced (50 ms). The lowest-load ratio is 0.53 on this log with the cool-down rows included; round 1 quoted 0.20 for its binning.
Nothing in SaftyFW was changed.

## Re-running and knobs
`python docs/sim/data/ownerkiln/fit_ownerkiln.py <run folder>` (needs the run's `readings.csv`; builds with `build_host_tests.ps1 -Only 'kilnctl_host_tests_sim_ownerkiln\.exe'`).
Rows: `python docs/sim/data/ownerkiln/ownerkiln_rows.py <dir of built sim_tube_study.exe and sim_realexec.exe>` (build them with `KILN_TUBE_PART=ownerfit KILN_OWNERFIT_ITERS=0` set, or the default tube study run takes hours; that build run prints one harness FAIL for the missing trace, expected).
Knobs: `KILN_OWNERKILN_HILOSS=<0.7|1.3>`, `KILN_OWNERKILN_DRY=1`, `KILN_OWNERKILN_KRAD=<x in 1e-10>` (radiative coefficient, default 0), `OK_REACH=1` (full-power table), `OK_COMPARE=1`.
Replay test: host test `sim_ownerkiln` (expected executable count 128).
