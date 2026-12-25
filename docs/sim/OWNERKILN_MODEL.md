# ownerkiln: the owner's real kiln as a named sim plant (2026-12-24)

Host simulation only. No board or kiln was touched; every input is the logged run `logs/kiln_runs/autotune_2026-12-24/` (read-only copy).
Plant = variant 3 of `sim_kiln_owner_params_real` (`SIM_OWNER_REAL_OWNERKILN`, also `sim_kiln_preset_by_name("ownerkiln")`): `sim_realexec` with `RX_VARIANT=3`,
`sim_tube_study` with `KILN_OWNERREAL_VARIANTS=3`. Existing plants and gates are unchanged. Zone order in the sim: 0 bottom, 1 middle (J7), 2 top (log z2 / z1 / z0).

## Data used
`readings.csv`, 18:00 to 01:25 UTC (25485 s): warm-up ramp 80 C/h to 120 C, 120 C hold, climb to 598 C (stopped 23:00 UTC by the owner), then 2.1 h natural cool-down with all heat off.
Cool-down rows (run_state idle) have empty zone columns: they come from the raw channels, top = `ch2_temp_c`, middle = `safety_tc_c` (J7), bottom = `ch1_temp_c`,
plus a per-channel offset measured on the heating rows above 200 C (zone minus raw: 3.51 / 3.53 / 3.40 C top / mid / bottom; the zone value reads about 3.5 C above the raw one).
Binned to 30 s: `docs/sim/data/ownerkiln/ownerkiln_replay.csv` (43 KB, 850 bins, 601 heating, 249 cooling, 201 held out).

## Heat input and the power discrepancy
Input per zone = commanded duty x measured element current x 240 V, current taken per zone and temperature (hot on-current bottom / mid / top 14.68 / 13.38 / 14.34 A, 5 percent higher cold).
Over the whole log: duty x I x 240 V **23.4 kWh**, sum of the sampled CT amps x 240 V **23.2 kWh** (independent measurement, 1 percent apart), relay-on snapshots 22.4 kWh, sampled `power_w` **19.5 kWh**.
So the duty-based figure is right and `power_w` under-reads: it is a 120 s moving average of power (coordinator note), and its ratio to the duty-based power rises with load: 0.20 (under 1.5 kW), 0.55 (1.5 to 5 kW), 0.82 (5 to 7 kW), 0.93 (7 to 9 kW) (`fit_report.txt`).
The earlier 13.6 against 10.1 kWh gap (by 21:51) is this same effect, strongest at the low duty of the warm-up and hold. Minimum on-time rounding is not the cause: the amps sum agrees with duty.

## Method
Plant structure = the existing one: three-node (element, load, tip) EXCHANGE-coupled zones with the two-stage temperature-dependent protection tube, sensor transport delay, radiative term (`sim_kiln_preset_ownerkiln_from`).
Free parameters (22, bounded, log-scale where positive): per zone total capacity, per zone load-to-ambient conductance, per zone element-load conductance, per zone tip weight, per zone tube wire diameter (tube lag as a function of temperature comes from the tube physics),
element share of capacity, element-ambient fraction, two zone-to-zone exchange conductances, transport delay, heater delay (relay window phase; replay only). The radiative coefficient is **pinned** at 1.5e-10 W/K^4 (the existing owner presets' value):
below 600 C it is under 40 W per zone, the log cannot identify it, and a free fit parks it on 0, which makes the plant reach 5000 C. Heat input is not fitted.
Optimiser: Levenberg-Marquardt with finite-difference Jacobian, six starts (the committed values plus five different splits of heat between a light element node and a heavy wall node), in `sim_ownerkiln.c` (`OK_FIT=1`).
Fit 1 uses the training bins only (the late climb, log elapsed 12000 s to the stop, 255 to 598 C, is held out) and reports the hold-out. Fit 2 uses every bin and is the committed plant.
One command: `python docs/sim/data/ownerkiln/fit_ownerkiln.py <run folder>` (about 8 minutes: data, build, both fits, `.inc` files, rebuild, replay test, `fit_report.txt`).

## Parameters (committed, `sim_ownerkiln_values.inc`)
| name | bottom | mid | top | unit |
|---|---|---|---|---|
| element power, hot (I x 240 V) | 3522 | 3211 | 3441 | W |
| total heat capacity | 20000 | 62825 | 62529 | J/K (element share 0.50) |
| load to ambient | 1.85 | 0.50 | 2.99 | W/K (element to ambient: 9 percent of load) |
| element to load | 15.2 | 6.88 | 5.67 | W/K |
| tip weight on the element node | 0.25 | 0.98 | 0.98 | - |
| tube wire diameter | 5.0 | 1.28 | 1.0 | mm |
| exchange bottom-mid / mid-top | 32.9 / 60 | | | W/K |
Ambient 8.5 C, transport 12 s (did not move from its start), heater delay 60 s, radiative 1.5e-10 W/K^4 (pinned).
**Nine of the 22 values sit on a bound** (bottom capacity, element share, mid load loss, tip weights, wire diameters, mid-top exchange, heater delay): the model class is stretched. Read them as a fit of behaviour, not as measured physics.

## Fit quality (every bin, C; `fit_report.txt`)
| zone | heating RMS / worst / bias | cooling RMS / worst / bias |
|---|---|---|
| bottom | 6.9 / 17.5 / -0.3 | 3.7 / 7.6 / -0.2 |
| mid | 9.8 / 25.4 / +0.5 | 5.1 / 8.6 / -1.3 |
| top | 9.5 / 23.5 / -1.6 | 3.4 / 8.4 / +0.7 |
Hold-out (fit 1, late climb never seen): RMS 4.6 / 8.5 / 10.1, worst 9.6 / 11.6 / 13.0, bias -3.7 / -8.1 / -9.9 C: the plant runs a few to ten degrees cold on the part it did not see.
The weak spot is the 120 C hold: the logged temperature stays flat at 118 C while the open-loop plant drifts, because the lumped model cannot hold both the cold ramp (heat goes into wall storage) and the hold with one load node.
**Replay tolerances** (generated into `sim_ownerkiln_tol.inc`): RMS x 1.25 + 0.3 C, worst x 1.25 + 1.0 C of these residuals: heating RMS 9.0 / 12.6 / 12.2, worst 23 / 33 / 30.5; cooling RMS 4.9 / 6.7 / 4.5, worst 10.5 / 12 / 11.5.
Negative test (`tools/negtest.ps1`, `-Mutations`): heat capacity x1.3, loss x1.3 and capacity x0.7 in the plant builder are all CAUGHT (every RMS and worst-error check fails); baseline passes, real tree unchanged.
The gate is wide: it catches tens of percent drift in capacity or loss, not a few percent.

## Comparison with the existing plants (same heat input in watts, `compare_and_reach.txt`)
Time for the reading to reach 100 C against the log (above 1 = the plant is faster) and rise at the end of the measured range (598 C):
| plant | 100 C bottom / mid / top | rise at 598 C range, bottom / mid / top (log = 1.00) |
|---|---|---|
| ownerkiln | 0.91 / 0.88 / 0.86 x | 1.00 / 1.01 / 1.00 |
| owner_real | 1.05 / 1.10 / 1.17 x | 1.17 / 1.20 / 1.37 |
| owner_real_fast | 1.07 / 1.14 / 1.21 x | 1.21 / 1.26 / 1.46 |
| owner_real_slow | 1.02 / 1.05 / 1.11 x | 1.10 / 1.10 / 1.24 |
So the owner_real family is not 3 times too fast against this run (that figure was the older big preset): cold it is 1.0 to 1.2 times, and by 600 C it has heated 1.1 to 1.5 times too much, worst on the top zone.
Full power from cold, 300 to 450 C: ownerkiln 4.4 / 4.6 / 4.5 C/min, owner_real 4.8 / 7.1 / 6.4. The log's own climb at duties 0.7 to 1.0 from 300 C to 584-600 C was 7.0 / 8.1 / 7.8 C/min (bottom / mid / top), faster than the fitted plant at full power from cold: the plant's wall storage is charged slowly from cold, the log's was charged. This is a known misfit of the stretch the plant was fitted on.

## What the data cannot tell (extrapolation above 598 C)
Radiation and temperature-dependent wall conduction are invisible below 600 C, so loss at 1000 to 1222 C is an assumption. Full-power steady reading of the committed plant against the radiative coefficient (`OK_REACH`):
1.5e-10 (pinned) 1304 / 1426 / 1402 C, 3e-10 1129 / 1233 / 1214, 4e-10 1058 / 1155 / 1137, 6e-10 960 / 1049 / 1032 (bottom / mid / top). **10.8 kW reaches cone 6 (1222 C) by this model only for a radiative coefficient up to about 3e-10; the bottom zone does not reach it above about 2e-10.**
Real kilns of this size usually fire to cone 10, which argues for the low end, but the log cannot say. Also unidentified: ware load, lid and floor losses, coil ageing, how the wall conduction rises with temperature, and the tube lag above the fit's range. Re-run `fit_ownerkiln.py` on a longer run; a run to 900 C would pin the radiative term and is the single most valuable data.

## Standard rows (report only, no gate; extrapolated far above 598 C; `rows_summary.txt`)
All-zones autotune on wizard settings, cone 6 requested (T_test 1222.2 C), and the h10 cone 6 firing through the real executor (`sim_realexec`, gains of the nominal owner_real autotune, a deviation: the ownerkiln autotune stores no usable result). 16 h autotune limit.
| row | fitted plant (k_rad 1.5e-10) | k_rad 3e-10 | k_rad 4e-10 |
|---|---|---|---|
| autotune, 3 zones | DONE in 11.46 h, T_test lowered to 782 C, peak 814 C, 22 guard trips counted, no result kept ("zone 2 above the band, heater off 30 min") | 11.32 h, T_test 748, 23 trips | 11.00 h, T_test 722, 23 trips |
| autotune, 1 zone | DONE 10.67 h, T_test 910, relay measured, 0 trips | 11.26 h, 0 trips | 11.46 h, 0 trips |
| cone 6 firing, 3 zones | does not finish: guard 3 trips at 7.75 h, peak 846 / 879 / 873 C, cone -31 / -28 / -28 | guard 3 at 9.63 h | finishes 15.76 h, cone -18.5 / -11.4 / -12.8, peak 975 to 1059 C, no trip |
| cone 6 firing, 1 zone | finishes 9.87 h, cone -0.06, peak 1213 C, no trip | guard 1 at 12.6 h, peak 1172 C | guard 1 at 11.6 h, peak 1100 C |
Read: the plant is a poor stand-in above its range. The 3-zone rows fail because the fitted bottom zone (20 kJ/K, tip weight 0.25) and the other zones' very different dynamics are not what the gains were made for; do not read the failures as a finding about the firmware without a better fit.
Peak against the 16 h limit: none of the 3-zone autotunes needed more than 11.5 h; the single-zone ones 10.7 to 11.5 h.

## Re-running
`python docs/sim/data/ownerkiln/fit_ownerkiln.py <run folder>` (needs the run's `readings.csv`; the fit step builds with `build_host_tests.ps1`). Rows: `python docs/sim/data/ownerkiln/ownerkiln_rows.py <dir of built sim_tube_study.exe and sim_realexec.exe>`
(build them with `KILN_TUBE_PART=ownerfit KILN_OWNERFIT_ITERS=0` set, or the default tube study run takes hours). Sweeps: `OK_KRAD_FIX=<x>` (fit with the radiative term pinned), `OK_REACH=1`, `OK_COMPARE=1`, `KILN_OWNERKILN_KRAD=<x in 1e-10>` (plant knob).
Replay test: host test `sim_ownerkiln` (expected executable count now 128).
