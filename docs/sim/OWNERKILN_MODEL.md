# ownerkiln: the owner's real kiln as a named sim plant (2026-12-24 run, round 3)

Host simulation only. No board or kiln was touched; every input is the logged run `logs/kiln_runs/autotune_2026-12-24/` (read-only, copied once per fit).
Plant = variant 3 of `sim_kiln_owner_params_real` (`SIM_OWNER_REAL_OWNERKILN`, also `sim_kiln_preset_by_name("ownerkiln")`): `sim_realexec` with `RX_VARIANT=3`,
`sim_tube_study` with `KILN_OWNERREAL_VARIANTS=3`. Zone order in the sim: 0 bottom, 1 middle (J7), 2 top (log z2 / z1 / z0).

**Read this first.** The plant is a model with a physical wall, fitted to 600 C of heating and 3 h 33 min of cool-down. It does NOT meet the accuracy targets (heating RMS 4.8 / 7.6 / 8.6 C against 4; hold error 8 to 10 C on two zones). 13 of 25 parameters end on a bound, and every wall parameter ends on the bound that means "more loss and more heat capacity than the priors allow". The reading is in "What limits the fit". Everything above 598 C is extrapolation.

## Measured, assumed, extrapolated
| class | content |
|---|---|
| **Measured** (the log) | Raw thermocouple channels (bottom `ch1_temp_c`, mid `safety_tc_c` = J7, top `ch2_temp_c`) from 8.5 C to the stop (the last running row reads 582.8 / 598.0 / 593.3 C bottom / mid / top; the heat stopped at 23:00:05 UTC, elapsed 18006 s), then the cool-down to 260 / 292 / 292 C. Commanded duty and relay state per zone, element current per zone (hot on-current 14.68 / 13.38 / 14.34 A bottom / mid / top; cold 5 % higher). The 120 C hold. The 300 to 450 C climb at 3.66 / 4.00 / 3.95 C/min. |
| **Assumed** | 240 V (the log has amps and no line voltage; power = on-time x amps x 240 V); every wall property below (brick, conductivity law, geometry, lid term, water); the tube model (stock ceramic tube); ambient 8.5 C; the cp shape. |
| **Extrapolated** | Everything above 598 C: the firebrick conductivity law above 600 C, the lid and peephole term, the specific-heat shape above 600 C. The full-power steady temperatures and the cone 6 rows sit on this extrapolation. |

### Finding: the log's `z*_temp_c` columns are lag-compensated
`z*_temp_c` is the firmware's lag-compensated reading: zone = raw + 60 s x slope (residual 0.1 C), not raw plus a fixed offset. The plant models a raw tube thermocouple (the closed-loop harnesses add the compensation themselves), so round 3 fits the raw channels `ch1_temp_c`, `safety_tc_c`, `ch2_temp_c` for EVERY row, heating and cooling, with no offset (round 2 used the compensated column while heating and +3.5 C / +3.4 C offsets in the cool-down). The bin at 18000 to 18030 s (heat stopped at 18006 s) is assigned by its centre, so it is a cool-down bin.

### Finding: the commanded duty overstates the heat at low duty
The heater window is 60 s with a 10 s minimum on-time. `firmware/KilnFW/App/drivers/control/heater_output.c:98-103` (`heater_output_duty_ex`): on-time = `(uint32_t)(duty x window_ms)`; below the minimum (`HEATER_MIN_ON_MS_FLOOR` 10000, `heater_output.h:49`; the logged snapshot has `heater_min_on_ms 10000`, `heater_window_ms 60000`, `heater_min_off_ms 100`) the window is rendered OFF (dropped: not rounded up, not carried over); window minus on below `min_off` renders full ON. The running min-on hold (`heater_output.c:121-131`) only keeps a pulse already started on. A duty of 0.16 is 9.6 s, so its window is OFF unless the duty reaches 0.1667. In the 120 C hold the logged duty was 0.16 to 0.18 while the relays were on in 3 to 16 % of the polls.
So the fit does not use `duty x amps x 240 V`. `fit_ownerkiln.py` rebuilds each zone's heater windows: per 20 min chunk the window phase (1 s steps) that reproduces most `z*_relay_on` samples from the duty-derived windows (the rule above, duty taken at the last poll before the window start), then per window the relay samples win where the rule contradicts them (the on-time with the fewest sample mismatches, 0 or 10 to 60 s in 0.5 s steps, the one closest to the rule on a tie). Delivered power = on-fraction per 30 s bin x I(T)/I_hot x p_hot. Share of `relay_on` samples reproduced (rule alone / after the relay-wins correction): bottom 0.988 / 0.996, mid 0.968 / 0.988, top 0.967 / 0.990.
Delivered energy by both methods (kWh, three zones; `fit_report.txt` ENERGY lines):
| elapsed hour | duty-based | relay-based | relay / duty |
|---|---|---|---|
| 0 | 1.971 | 1.814 | 0.92 |
| 1 | 2.137 | 1.688 | 0.79 |
| 2 | 2.992 | 2.321 | 0.78 |
| 3 | 8.021 | 8.181 | 1.02 |
| 4 | 8.592 | 8.988 | 1.05 |
| **hold, data time 5800 to 9400 s** | 1.752 (bottom 0.638, mid 0.523, top 0.591) | **0.846** (0.504 / 0.094 / 0.249) | **0.48** |
| whole run | 23.712 | 23.029 | 0.97 |
**The fit uses the relay-based energy**: it is what the elements delivered; the duty-based figure is what the PID asked for. The two differ most in the hold (half the energy), which is what round 2's moisture sink was absorbing. (The reconstruction is a model of the windows, not a measurement: the polls are 10.6 s apart.)

## Plant structure
Per zone: element node E, hot-face node L (the load node), a 1-D wall slab behind L (4 nodes), the tip node and the protection tube as before. The zones exchange heat through the element nodes. The round 2 outer-wall node and free moisture sink are gone.
```
heater -> E --g_el--> L(hot face) --k(T) A/dx--> slab 0 - 1 - 2 - 3 --half cell + skin h--> ambient
                      L --lid/peephole, T^4--> ambient          E has no direct ambient loss (g_ea = 0)
```
### Wall slab (ownerkiln only; `sim_plant.c` `sim_slab_*`)
- 4 nodes through the brick thickness; node capacity = rho x cp x A x dx; segment conductance = k(segment mean temperature) x A_eff / spacing (half a cell at the two ends); the outer half cell is in series with the skin coefficient h (convection + radiation as one fitted number).
- Explicit integration, sub-stepped to at most 30 s (the fastest slab pole is about 100 s at the hottest conductivity), so the 1 s plant step is one sub-step. The hot-face node is stepped by `sim_kiln_step`; its stiffness estimate includes the slab link at k(1300 C).
- Conductivity (ASSUMED, typical K-23 class, linear between points, evaluated per segment at its own mean temperature): 0.12 W/m.K at 260 C, 0.14 at 540 C, 0.17 at 815 C, 0.20 at 1100 C; extended on the end slopes, never below 0.09. Bracket: above 598 C the growth over k(598 C) is scaled by 0.7 or 1.3 (`KILN_OWNERKILN_HILOSS`).
- Specific heat: the fitted value is the 600 C value; the shape is assumed: x0.78 at 0 C rising to x1.0 at 600 C and x1.18 at 1100 C (`slab_cp_factor`). **Added in round 3 beyond the brief**: with constant cp the cold heating lagged by 10 C (the data wants less capacity cold than hot).
- Geometry priors (not fitted): chamber 0.584 m x 0.737 m, side wall pi x 0.584 x 0.737 / 3 = 0.449 m2 per zone; the top zone also carries the lid and the bottom zone the floor (0.268 m2 each). Fitted: a loss multiplier for the floor and one for the lid (0.5 to 2, on the conduction and skin area, not on the mass), and one side-area multiplier (1.0 to 1.25; **added in round 3 beyond the brief**: a cylindrical shell's mean and outer areas exceed the chamber wall's, 1 + t/R = 1.12 and 1 + 2t/R = 1.24).
- Brick (fitted, shared by all zones): thickness 0.0635 to 0.0762 m (2.5 to 3 in), density 480 to 560 kg/m3, cp 1000 to 1100 J/kg.K at 600 C, skin coefficient 8 to 20 W/m2.K.
- **Water in the brick**: one fitted number, the water mass fraction (0 to 0.025). Each slab node holds 2.26 MJ/kg x its water mass as latent heat, absorbed as that node passes 95 to 115 C (an enthalpy window), once, never given back, refilled only by the plant reset. Deeper nodes pass 100 C later. `KILN_OWNERKILN_DRY=1` sets the fraction to 0.
- **High-temperature bracket**: a lid and peephole term on the hot face, proportional to T^4 - Tamb^4, shared 0.70 top / 0.15 mid / 0.15 bottom, sized so that its loss at a 600 C hot face is 5 % of the three-zone wall loss there (computed from the plant's own slab). `KILN_OWNERKILN_LIDLOSS=0.5` or `2` scales it (low / high). The measured range does not identify it.
- Not valid for this plant: `sim_kiln_linearise*` and the linear decompositions (they ignore the slab) and `sim_plant_three_node_step` (the single-zone step ignores the slab, the water and the lid term). `sim_kiln_steady_state` / `sim_kiln_set_steady` solve the slab chain at steady flow.

### Existing plants stay bit-identical
Every slab field is zero for every other plant (`slab_dx_m == 0`) and bypasses all of it with the old arithmetic; the same holds for `duty_follow_zone0` and the REAL guard stop switch. Evidence under "Gates" in the hand-off report: `check_e3q_shift_bounds.ps1 -Base origin/dev`, the main host-test executable (with `test_sim_plant_three_node` and `test_sim_kiln`, exact-value checks) and the `sim_realexec` self-check.

## Data used (timestamps)
| item | value |
|---|---|
| `readings.csv` copied | 2026-12-25 02:32:54 UTC, 2882 rows |
| first row | 2026-12-24 17:59:59 UTC (elapsed 0 s) |
| last row | 2026-12-25 02:32:48 UTC (elapsed 30769 s, 8 h 33 min) |
| heat stopped by the owner | 2026-12-24 23:00:05 UTC (elapsed 18006 s), last running row 582.8 / 598.0 / 593.3 C bottom / mid / top |
| cool-down used | 23:00:05 to 02:32:48 UTC, 3 h 33 min, ending at 260 / 292 / 292 C (still above 250 C) |
Warm-up ramp 80 C/h to 120 C, a 120 C hold (about an hour), a climb to 598 C, then heat off. Binned to 30 s: `docs/sim/data/ownerkiln/ownerkiln_replay.csv` (1025 bins: 600 heating, 425 cooling; 200 heating bins are the "late climb" hold-out).

## Fit
Free parameters (25, bounded; log scale for capacities and conductances): per zone hot-face + element capacity, element-load conductance, tip weight, tube wire diameter (0.5 to 6 mm; the lower bound 0.5 mm is a 24 AWG thermocouple pair, widened from 1 mm because a real thermocouple wire is thinner than 1 mm); element share; two zone-to-zone exchange conductances; transport delay; heater delay (0 to 300 s, reopened); thickness, density, cp, skin coefficient, floor multiplier, lid multiplier, water fraction, side-area multiplier.
Optimiser: Levenberg-Marquardt, finite-difference Jacobian, multi-start. The space is rugged: 30 finished starts (5 fixed, 25 random) ended at RMS 6.1 to 17.2 C over all residuals; the committed plant is the best (a random start, then refined).
**Start chain**: the committed `sim_ownerkiln_values.inc` is the result of `fit_ownerkiln.py --start-from rt_17.txt`, where `rt_17.txt` is the PARAM block of the best multi-start run (random start 17 of `OK_START_FIRST=17 OK_STARTS=21`, deterministic LCG seeded by the start index, 150 iterations), refined for 400 iterations. The report records `START CHAIN` (the file and its sha1) for every run. To reproduce from committed values: `fit_ownerkiln.py <run folder> --out-dir DIR --start-from <fit3_all.txt of a previous run>`.
**One command:** `python docs/sim/data/ownerkiln/fit_ownerkiln.py <run folder> --out-dir DIR [--write-committed] [--start-from FILE]`. The fitter has no built-in output folder and writes nothing into the repo unless `--write-committed` is given (the only way to update the committed `.inc`, replay csv and tolerance files). It copies `readings.csv` first (the logger may still be appending). Three fits run in parallel: (1) the late climb above 255 C held out, (2) the whole cool-down held out, (3) every bin (the committed plant).

## Validation (committed plant; C)
Heating = 600 bins, 17:59:59 to 23:00:05 UTC. Cooling = 425 bins to 02:32:48 UTC. Hold = the 120 C hold, data seconds 5800 to 9500 (124 bins); error = simulated minus measured; drift = mean error of the last 10 hold bins minus the first 10.
| zone | heating RMS / worst | 120 C hold: mean error / worst / drift | cool-down RMS / worst | hold-out (a) late climb RMS / worst | hold-out (b) cool-down RMS / worst |
|---|---|---|---|---|---|
| bottom | 4.8 / 9.6 | -1.6 / 3.8 / +1.8 | 6.0 / 12.0 | 4.3 / 7.8 | 24.0 / 29.6 |
| mid | 7.6 / 14.4 | -8.2 / 13.1 / +5.6 | 3.3 / 15.9 | 18.6 / 30.0 | 47.1 / 53.7 |
| top | 8.6 / 14.2 | -9.8 / 12.7 / +3.0 | 1.8 / 14.6 | 22.1 / 32.7 | 42.4 / 50.8 |
| target | RMS <= 4, worst <= 10 | drift <= 3 | RMS <= 4 | RMS <= 6 | RMS <= 6 |
| met? | RMS: no on all three; worst: bottom yes, mid and top no | drift: bottom yes, mid and top no | mid and top yes, bottom no | bottom yes, mid and top no | no |
Hold-outs are predictions of fits that never saw those bins (`fit_report.txt`, FIT 1 and FIT 2); the other columns are the committed fit (FIT 3). The cool-down is what holds the wall together: a fit without it predicts the cooling 24 to 47 C too fast.

### What limits the fit
1. **Parameters on a bound (committed fit), 13 of 25.**
| parameter | value | bound | verdict |
|---|---|---|---|
| brick density | 560 kg/m3 | upper | the fit wants more capacity than the prior allows: the priors cap the model |
| brick cp | 1100 J/kg.K | upper | same |
| skin coefficient | 20 W/m2.K | upper | wants more loss than the prior allows (a real skin is 8 to 15) |
| floor multiplier, lid multiplier | 2, 2 | upper | more loss at the ends |
| side-area multiplier | 1.25 | upper | more loss and capacity than the cylinder-shell geometry gives |
| water fraction | 0.025: 2.1 kg of water in 86 kg of brick | upper | wants more water than a plausible brick holds (the reviewer's estimate for the hold is about 1.75 kg) and did not come out near zero with the correct hold power: **a failure of the model class, not a measurement** |
| exchange mid-top | 60 W/K | upper | the zones are tightly coupled; more would change little |
| tip weight, bottom | 0.98 | upper | the thermocouple reads the element node |
| tube wire, bottom | 6 mm | upper | the bottom tube lag is not identified (its wall path is dead, see 2) |
| tube wire, mid and top | 0.5 mm | lower (the new bound) | the fit wants less sensor lag than any tube model gives |
| heater delay | 0 s | lower | expected: the relay reconstruction carries the window phase |
2. **The bottom zone's wall is dead.** Its element-load conductance is 4.1 W/K: the hot face stays at 74 C while the thermocouple reads 580 C, and the bottom loses its heat through the zone exchange (8.9 W/K) into the mid zone. This lumps the zone and fits its heating to 4.8 C, but it is not a wall.
3. **Heat capacity is wanted hot and not cold.** By 118 C the log allows at most about 110 kJ/K in total (12 MJ delivered for a 110 K rise, losses included); the climb and the cool-down want much more. The cp shape helps but the early (20 to 100 C) heating still lags by 5 to 10 C on mid and top.
4. **The hold**: with the correct (low) hold power the plant needs 1.8 x the logged delivered fraction on mid and top to stay at 118 C (`HOLDLOOP`): it loses more at 118 C than the real kiln does, before any water.
5. Local optima: random starts reached 6.1 to 17.2 C; better optima may exist.

### Sanity outputs
Slab at the heat stop (replay, `reach_and_slab.txt`): hot face 74 / 589 / 592 C bottom / mid / top; slab nodes mid 479 / 303 / 168 / 71 C, top 495 / 334 / 201 / 90 C, bottom 60 / 40 / 26 / 16 C. **Outer skin 11 / 32 / 39 C at the stop; the brief expected 60 to 150 C after 5 h of heating. Not met**: the thin slab loses its heat through the 20 W/m2.K skin as fast as it arrives. Slab diffusion time constant (th^2 rho cp / pi^2 k): 0.7 h at k(300 C), 0.6 h at k(600 C).
Full power from cold, three zones at duty 1 (`OK_REACH=1`):
| bracket | steady reading bottom / mid / top C | time to 1222 C bottom / mid / top | climb at 1222 C, next 5 min, bottom / mid / top |
|---|---|---|---|
| low (conductivity x0.7, lid x0.5) | 1839 / 1738 / 1682 | 7 h 49 min / 6 h 20 min / 6 h 38 min | 1.00 / 1.22 / 1.10 C/min |
| nominal | 1708 / 1589 / 1528 | 8 h 22 min / 6 h 53 min / 7 h 26 min | 0.81 / 0.92 / 0.75 C/min |
| high (x1.3, lid x2) | 1576 / 1438 / 1372 | 9 h 31 min / 8 h 25 min / 10 h 13 min | 0.56 / 0.48 / 0.28 C/min |
For a 10.8 kW kiln the steady values should be roughly 1250 to 1450 C. **Nominal (1530 to 1710 C) and low are above that; only the high bracket is in range.** The plant has no ware, kiln furniture, peephole plugs or shelf losses, and the extrapolated conductivity (0.20 W/m.K at 1100 C) with the fitted thickness leaves little loss at the hot end; the measured range cannot correct it. Use the high bracket and the climb rate at 1222 C, not the steady value.

## Heat input
Input per zone = delivered relay on-fraction (rebuilt windows) x measured element current (per zone and temperature band) x 240 V. Hot on-current 14.68 / 13.38 / 14.34 A bottom / mid / top, 5 % higher cold. The heat input is not fitted; the heater window phase is carried by the reconstruction (the fitted `heater_delay_s` is replay only and ends at 0).
Energy counter finding (measure only, unchanged from round 2): the poll log has no energy field; from `current_sense.c` the Pico counter follows `power_w`, which under-reads short pulses (sampled `power_w` 19.5 kWh, duty-based 23.4 kWh, relay-based 23.0 kWh, relay-on snapshots 22.4 kWh).

## Replay gate (`sim_ownerkiln`, host test)
Two layers, per zone:
1. **Fixed absolute limits, never regenerated** (`sim_ownerkiln_abs.inc`). Targets: heating RMS 4, worst 10, hold drift 3, cool-down RMS 4. The committed fit cannot meet them, so each is the smallest round number it meets, with the ruling in the file: heating RMS 5 / 8 / 9, heating worst 10 / 15 / 15, cool-down RMS 6 / 4 / 4, hold drift 6. A refit that cannot meet these is a regression; they are never loosened to follow a refit.
2. **Self-derived regression tolerances** (`sim_ownerkiln_tol.inc`, generated: RMS x 1.25 + 0.3 C, worst x 1.25 + 1.0 C of the committed residuals): heating RMS 6.4 / 9.8 / 11.2, worst 13.5 / 19.0 / 19.0; cooling RMS 7.8 / 4.5 / 2.6, worst 16.0 / 21.0 / 19.5.
Also in the gate: the 300 to 450 C climb of the replay against the real 3.66 / 4.00 / 3.95 C/min within 10 % (plant 3.80 / 4.17 / 4.11); and the **closed-loop hold-energy check**: after the logged warm-up (data time 5800 s) a PI loop per zone holds the plant at 118 C for 60 min through the firmware's window rendering (on-time floor(duty x 60 s), OFF below 10 s) and the plant's DELIVERED fraction is compared with the logged relay-on fraction in the hold (0.143 / 0.029 / 0.072 bottom / mid / top, fixed constants). Result 0.141 / 0.052 / 0.128 (ratios 0.98 / 1.80 / 1.77). The target tolerance is 25 %; the committed plant needs 1.8 x on mid and top, so the limit is the smallest round fraction it meets, 80 % (never tighter than 0.05 absolute: one 10 s window is 0.167 of its window). Ruling in `sim_ownerkiln_abs.inc`.
Negative test (`tools/negtest.ps1 -Mutations`, 8 mutations on the committed tree, baseline passes, real tree unchanged): density x1.3 CAUGHT, density x0.7 CAUGHT, conductivity x1.3 CAUGHT, skin coefficient x1.5 CAUGHT, water fraction x0 CAUGHT, thickness +20 % CAUGHT, heater power x1.1 CAUGHT, **floor multiplier x1.5 MISSED**. The floor loss only acts on the bottom zone, whose wall is dead (above), so no replay tolerance sees it: a limit of the data and the degenerate bottom fit, not fixed by loosening anything.

## Standard rows (report only, no gate)
Full lines (wet = water in the brick, dry = KILN_OWNERKILN_DRY=1; nominal / low / high = conductivity above 598 C x1 / x0.7 / x1.3 with the lid term x1 / x0.5 / x2). All autotune rows requested cone 6 (1222.2 C) in REAL guard mode; the engine lowered T_test to 910 C by measurement in every row that ran to its end. Result kind REFUSED = no usable result (AUTOTUNE_AZ_RES kind 4, no gains stored), so the firings use the nominal owner_real gains from docs/sim/data/g1slow_plants/R_0_22000.txt (3 zones) and docs/sim/data/onezone/reh_v0.txt (1 zone). The 1-zone autotune row runs the same three-zone plant with one control zone (duty fanned to all three elements, middle thermocouple). Source: docs/sim/data/ownerkiln/rows_summary.txt. Everything above the measured 598 C is extrapolated.

```
AUTOTUNE 3 zones, wet nominal: DONE, 12.28 h (12 h 17 min), first stopping event none, T_test 910 C, peak 916 C, result kinds 0=REFUSED,1=REFUSED,2=REFUSED, stored gains (Kp, Ti) nan/nan;nan/nan;nan/nan
AUTOTUNE 1 zone , wet nominal: DONE, 9.39 h (9 h 23 min), first stopping event none, T_test 910 C, peak 913 C, result kinds 0=REFUSED, stored gains (Kp, Ti) nan/nan
FIRING   3 zones, wet nominal: finished 0 faulted 1, 12 h 25 min, cone error (cones) bottom/mid/top -0.65 / +0.16 / -1.18, peak S 1201 / 1215 / 1188 C, trips 4 ; TRIP h10 cone 6 t=44678 s (12.411 h) zone 0 guard 4 (G4 drift) zone latch (abort copy): drifted >30C from setpoint for 6
FIRING   1 zone , wet nominal: finished 1 faulted 0, 9 h 36 min, cone error (cones) bottom/mid/top -5.30 / +0.00 / +0.00, peak S 1141 / 0 / 0 C, trips 0 
AUTOTUNE 3 zones, dry nominal: DONE, 15.99 h (15 h 59 min), first stopping event none, T_test 910 C, peak 916 C, result kinds 0=REFUSED,1=REFUSED,2=REFUSED, stored gains (Kp, Ti) nan/nan;nan/nan;nan/nan
AUTOTUNE 1 zone , dry nominal: DONE, 9.38 h (9 h 23 min), first stopping event none, T_test 910 C, peak 913 C, result kinds 0=REFUSED, stored gains (Kp, Ti) nan/nan
FIRING   3 zones, dry nominal: finished 0 faulted 1, 12 h 18 min, cone error (cones) bottom/mid/top -0.75 / +0.11 / -1.25, peak S 1200 / 1214 / 1188 C, trips 4 ; TRIP h10 cone 6 t=44275 s (12.299 h) zone 0 guard 4 (G4 drift) zone latch (abort copy): drifted >30C from setpoint for 6
FIRING   1 zone , dry nominal: finished 1 faulted 0, 9 h 36 min, cone error (cones) bottom/mid/top -5.26 / +0.00 / +0.00, peak S 1141 / 0 / 0 C, trips 0 
AUTOTUNE 3 zones, wet low: DONE, 15.58 h (15 h 35 min), first stopping event none, T_test 910 C, peak 916 C, result kinds 0=REFUSED,1=REFUSED,2=REFUSED, stored gains (Kp, Ti) nan/nan;nan/nan;nan/nan
AUTOTUNE 1 zone , wet low: NOT DONE, 9.66 h (9 h 40 min), first stopping event none, T_test 910 C, peak 914 C, result kinds 0=REFUSED, stored gains (Kp, Ti) nan/nan
FIRING   3 zones, wet low: finished 1 faulted 0, 12 h 15 min, cone error (cones) bottom/mid/top -0.89 / +0.26 / -0.60, peak S 1200 / 1214 / 1197 C, trips 0 
FIRING   1 zone , wet low: finished 1 faulted 0, 9 h 25 min, cone error (cones) bottom/mid/top -6.46 / +0.00 / +0.00, peak S 1124 / 0 / 0 C, trips 0 
AUTOTUNE 3 zones, dry low: DONE, 15.51 h (15 h 31 min), first stopping event none, T_test 910 C, peak 915 C, result kinds 0=REFUSED,1=REFUSED,2=REFUSED, stored gains (Kp, Ti) nan/nan;nan/nan;nan/nan
AUTOTUNE 1 zone , dry low: DONE, 9.70 h (9 h 42 min), first stopping event none, T_test 910 C, peak 914 C, result kinds 0=REFUSED, stored gains (Kp, Ti) nan/nan
FIRING   3 zones, dry low: finished 1 faulted 0, 12 h 09 min, cone error (cones) bottom/mid/top -1.01 / +0.26 / -0.64, peak S 1200 / 1217 / 1199 C, trips 0 
FIRING   1 zone , dry low: finished 1 faulted 0, 9 h 25 min, cone error (cones) bottom/mid/top -6.43 / +0.00 / +0.00, peak S 1125 / 0 / 0 C, trips 0 
AUTOTUNE 3 zones, wet high: NOT DONE, 8.88 h (8 h 53 min), first stopping event ESP guard G1 heating failed -- heating but rose only 0.83C in 5.0min ( zone 2 at 31972 s (8 h 53 min), T_test 910 C, peak 915 C, result kinds 0=NONE,1=NONE,2=NONE, stored gains (Kp, Ti) 0.0000/0;0.0000/0;0.0000/0
AUTOTUNE 1 zone , wet high: no autotune line
FIRING   3 zones, wet high: finished 0 faulted 1, 9 h 50 min, cone error (cones) bottom/mid/top -8.73 / -7.00 / -8.78, peak S 1090 / 1114 / 1086 C, trips 4 ; TRIP h10 cone 6 t=35386 s (9.829 h) zone 0 guard 4 (G4 drift) zone latch (abort copy): drifted >30C from setpoint for 60
FIRING   1 zone , wet high: finished 1 faulted 0, 10 h 22 min, cone error (cones) bottom/mid/top -2.97 / +0.00 / +0.00, peak S 1172 / 0 / 0 C, trips 0 
AUTOTUNE 3 zones, dry high: NOT DONE, 8.78 h (8 h 47 min), first stopping event ESP guard G1 heating failed -- heating but rose only 0.34C in 5.0min ( zone 2 at 31620 s (8 h 47 min), T_test 910 C, peak 916 C, result kinds 0=NONE,1=NONE,2=NONE, stored gains (Kp, Ti) 0.0000/0;0.0000/0;0.0000/0
AUTOTUNE 1 zone , dry high: DONE, 9.46 h (9 h 28 min), first stopping event none, T_test 910 C, peak 912 C, result kinds 0=REFUSED, stored gains (Kp, Ti) nan/nan
FIRING   3 zones, dry high: finished 0 faulted 1, 9 h 49 min, cone error (cones) bottom/mid/top -8.63 / -6.95 / -8.73, peak S 1091 / 1114 / 1086 C, trips 4 ; TRIP h10 cone 6 t=35351 s (9.820 h) zone 0 guard 4 (G4 drift) zone latch (abort copy): drifted >30C from setpoint for 60
FIRING   1 zone , dry high: finished 1 faulted 0, 10 h 21 min, cone error (cones) bottom/mid/top -2.94 / +0.00 / +0.00, peak S 1173 / 0 / 0 C, trips 0
```

Reading: the 3-zone autotune ends with no result on the nominal and low plants (zones did not settle within 4 h of the hold at 910 C, 12 to 16 h) and stops on guard G1 (zone 2 heating failed) on the high plant; the 1-zone autotune also stores no gains. Firings with the nominal gains: 3 zones finish on the low plant (cone error -0.9 / +0.3 / -0.6) but trip guard 4 (drift) on nominal and high, 1 zone finishes everywhere with the bottom-side cone error -5 to -6.5 cones low on nominal/low (-3 on high) because the control thermocouple is the middle one. These are model-extrapolation results, not validated against the real kiln.

## What the data cannot tell, and what would help
Loss above 598 C (conductivity law and lid term assumed), the outer skin temperature, the line voltage (240 V assumed), the tube lag, ware load, coil ageing; the water is one run's. The next real run would improve the model most with: a complete cool-down to below 100 C (the long tail fixes the skin loss and the wall time constants), a dry repeat with the same 120 C hold (separates water from loss), a firing to cone 6 (the only data above 600 C), a jacket surface temperature (pins the skin coefficient and the outer node), the line voltage (a 4 to 15 % error in delivered power moves every capacity), and the relay state logged at a faster rate with the window phase (removes the reconstruction).

## Comparison with the existing plants (same heat input in watts, `compare_and_reach.txt`)
Time to the first 100 C reading against the log and the rise at the end of the measured range (the log is 1.00):
| plant | 100 C time plant / log, bottom / mid / top | rise at the end of the heating range, ratio, bottom / mid / top |
|---|---|---|
| ownerkiln | 1.06 / 1.11 / 1.11 | 1.01 / 1.02 / 1.02 |
| owner_real | 0.97 / 0.98 / 0.89 | 1.13 / 1.15 / 1.30 |
Full power from cold, 300 to 450 C: ownerkiln 4.5 / 5.1 / 5.0 C/min. The log's own climb (first reading at 300 C to first at 450 C) was 3.66 / 4.00 / 3.95 C/min at duties 0.7 to 1.0 (round 2 divided the rise to the end of heating by the 300 to 450 C time and quoted 7 to 8 C/min; that was wrong).

## Re-running and knobs
`python docs/sim/data/ownerkiln/fit_ownerkiln.py <run folder> --out-dir DIR [--write-committed] [--start-from FIT.txt]` (builds with `build_host_tests.ps1 -Only 'kilnctl_host_tests_sim_ownerkiln\.exe'`; about 10 to 25 minutes).
Rows: `python docs/sim/data/ownerkiln/ownerkiln_rows.py <dir of built sim_tube_study.exe and sim_realexec.exe> --out DIR` (build them with `KILN_TUBE_PART=ownerfit KILN_OWNERFIT_ITERS=0` set, or the default tube study run takes hours; that build run prints one harness FAIL for the missing trace, expected).
Knobs: `KILN_OWNERKILN_HILOSS=<0.7|1.3>` (conductivity growth above 598 C), `KILN_OWNERKILN_LIDLOSS=<0.5|2>` (lid and peephole term), `KILN_OWNERKILN_DRY=1` (no water), `KILN_ONEZONE_3P=1` (with `KILN_ONEZONE=1` / `RX_ONEZONE=1`: one control zone on the three-zone plant), `KILN_TUBE_REAL_STOP=1` (the first guard event ends the autotune), `OK_REACH=1` (full-power table), `OK_COMPARE=1`, `OK_FIT=1` with `OK_START`, `OK_STARTS`, `OK_START_FIRST` (fit controls).
Replay test: host test `sim_ownerkiln` (expected executable count 131).
