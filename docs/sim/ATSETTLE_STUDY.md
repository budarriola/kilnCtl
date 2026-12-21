# Settle phase of the all-zones autotune (package atsettle, parked)

Record of a study on the long wait between the climb to the test temperature T_test and the 90 minute dwell. Host sim only, 2026-12-21, one seed per row, nothing on hardware. Result: the cause is understood, no candidate was good enough to land, the work is parked. The code that was built is kept at commit e3e196806, branch keep/atsettle-wip (not for landing); the harness and scripts of the study are at commit 80cacb8de on the same branch history.

Units: durations in hours (h), temperatures in C. "Cone units" are the cone-number offsets the closed-loop cone 6 firing reports (cone S); "peak S minus target" is the same firing in C. Phase 1 of this study printed the cone offsets with the unit C; they are cone units.

## Setup

The 18 owner_real rows: six plant variants (fitted, loss x1.3, loss x0.8, power x0.92, thermocouple bias 0.7, bias 1.0) times three bring-up variants (nominal, fast, slow). Plant heat capacity at x1 (the fit to the owner's cold trace, KILN_TUBE_CTOT 22000), x1.5 (33000) and x2 (44000). Natural runs: the 16 h cap and the checkpoint estimate stop were switched off so the total shows. Bootstrap gains that adapt, wizard settings only, T_test 910 C, 1300 C maximum, weak top zone, thermocouples in protection tubes. After each run a cone 6 firing (hold 10 min, 150 C/h) on the run's gains.

## What the settle is, on dev

The settle starts when the climb reaches T_test and every zone is held there; it ends when every zone's 5 minute mean reading has been within 1.5 C of T_test for 5 minutes (the dwell then counts from the start of that stretch). It is bounded by 4 h. Measured on dev:

| capacity | settle h, median / max | total run h, median / max | result kinds FULL / QUICK / partial / none | rows over 16 h |
|---|---|---|---|---|
| x1 | 0.48 / 3.07 | 10.0 / 12.1 | 18 / 0 / 0 / 0 | 0 |
| x1.5 | 2.56 / 3.67 | 13.1 / 15.3 | 17 / 0 / 1 / 0 | 0 |
| x2 | 3.09 / 3.96 | 16.1 / 18.3 | 9 / 0 / 9 / 0 | 10 |

It is bimodal: rows with the slow bring-up variant and the power rows settle in 0.2 to 0.5 h at x1; the other x1 rows take 2.2 to 3.1 h; at x1.5 and x2 nearly every row is long (2.4 to 4.0 h). Of 41 rows with a settle over 1 h, none differs in cause.

## Cause

After the climb, stored heat behind the tubes (walls and load) keeps arriving at the sensors after the heater has been reduced. Every zone overshoots T_test by 4.6 to 9.4 C, the peak coming 0.6 to 1.4 h into the settle (x2 and the bias rows are worst). The duty falls to the steady hold duty (0.27 to 0.37) and then sits there for 1 to 2 h while the readings cool back at 0.2 to 0.4 C per 10 minutes. The bootstrap PI's integral time is 3600 s before the module has measured otherwise, so a +4 C error is removed with a time constant of about an hour; that is the pace of the cool-back. The settle ends when the last zone drops under +1.5 C; the last zone out of band is always above the band (+1.4 to +2.4 C at the last 5 minute row, mostly the Bottom zone), never below, so nothing waits for a lagging zone and the ramp lock is not involved.

Example, x1 fit fast row (hours, reading C / duty, setpoint 910 C): 6.83 climb 886 / 0.91, 893 / 0.59, 893 / 0.74; 7.17 settle begins 911 / 0.46, 912 / 0.34, 910 / 0.46 (in band for 15 minutes, then out again); 7.50 917 / 0.33, 914 / 0.29, 914 / 0.38; 8.00 916 / 0.28, 914 / 0.28, 914 / 0.34; 9.17 912 / 0.28, 912 / 0.29, 912 / 0.34 (in band, dwell at about 9.5 h).

The climb itself: mean commanded duty over the climb 0.83 to 0.98 on the Bottom zone, 0.59 to 0.76 on the middle zone, 0.70 to 0.91 on the Top zone. The Bottom zone is at full duty from about half way (rail-limited), the other two are held to its pace by the ramp lock, and the commanded rate falls from 300 to 133 to 75 C/h through the Q4 backoff, the curve cap and the 150 C/h arrival cap. The achieved climb rate is 130 to 220 C/h at x1 and 77 to 117 C/h at x2. This is physics plus deliberate rate limiting, not unused power from a control fault.

## Candidates tried

Each was behind a sim-only switch, measured on the same 54 rows (settle median / max h, total median / max h, kinds FULL / QUICK / partial / none).

| candidate | x1 | x1.5 | x2 | verdict |
|---|---|---|---|---|
| dev | 0.48 / 3.07, 10.0 / 12.1, 18/0/0/0 | 2.56 / 3.67, 13.1 / 15.3, 17/0/1/0 | 3.09 / 3.96, 16.1 / 18.3, 9/0/9/0 | reference |
| in-band band 3 C | 0.31 / 0.45, 18 FULL | 1.78 / 2.93, 17/0/1/0 | 2.28 / 3.08, 9/0/9/0 | helps only where the cool-back is short; x1.5 and x2 still 2 to 3 h |
| band 3 C plus slope limit (rate criterion, 6 or 10 C/h) | settle 1.7 h median (longer than dev) | similar | 1.5 / 2.7, 3 rows lose FULL | slope stays over the limit; rejected |
| settle cap 90 min, dwell started anyway | 0.48 / 1.50 | 1.50 / 1.50, 18 FULL | 1.50 / 1.50, 9/0/9/0, total 15.8 / 16.9 | dwell starts while the kiln still cools; small gain |
| settle cap 60 min | 0.48 / 1.00 | 1.00 / 1.00, 18 FULL | 1.00 / 1.00, total 13.6 / 14.6, FULL 3 of 18 | loses FULL results at x2 (stationarity test refuses zones); rejected |
| slower arrival (60 C/h over the last 30 C, or 40 C/h over 40 C) | settle 2.2 to 2.4 h | 2.55 to 2.65 | 2.95 to 3.15 | the overshoot stays; settle not shorter; rejected |
| short integral time (300 s), whole settle, symmetric | 0.70 / 0.87, 18 FULL | 0.89 / 1.02, 18 FULL | 1.01 / 1.15, total 13.1 / 14.5, 9/0/8/1, 0 rows over 16 h | best on the owner rows; breaks e3q and m1 (below) |
| 600 s, or 300 s with band 3 C | 0.24 to 0.95 | 15 or 14 of 18 FULL at x1.5 | 8 FULL | loses FULL rows at x1.5 |
| 300 s from the start of the arrival (last 100 C) | 0.63 / 0.73 | 17 FULL, one row lost | 5 FULL | peak overshoot unchanged, so the overshoot is not integral built up in the climb; rejected |
| 300 s only while the reading is above the setpoint | 6 rows lose FULL (settle runs to the 4 h limit) | not run | not run | the integral falls fast above the setpoint and rises slowly below it: a biased integral that leaves the zones under the band; rejected |
| 300 s only while more than 1.5 C above the setpoint and only where the module's Ti is at its 3600 s ceiling (gated) | 0.41 / 2.03, 9.5 / 11.3 h total, 18 FULL | 0.86 / 1.58, 18 FULL | 1.12 / 1.65, total 14.5 h median, 0 rows over 16 h, 7 rows with gains on all zones (dev 9) | owner rows fine; breaks e3q and m1 (below) |

The overshoot itself was not changed by any of them: its peak (median / max over 18 rows, C) is 5.5 / 6.6 at x2 with the short integral time against 6.2 / 9.4 on dev. What the short integral time changes is how fast the duty falls while the reading cools back.

Quality of gains on the rows that finish (cone 6 firing, dev against the symmetric short integral time): worst-zone cone offset 4.21 / 3.94 / 3.47 cone units at x1 / x1.5 / x2 in both, every maximum being the loss 1.3 slow row that trips guard 1 (50 to 64 trips) in both; peak S minus target, maximum over rows 23.6 / 23.8 / 24.0 C in both, median 6.2 / 4.1 / 3.2 C on dev and 6.5 / 4.05 / 3.4 C with the short time; no row moves by more than 0.5 C.

## The bias 0.7 nominal row at x2

On dev the Bottom and middle zones are FULL and the Top zone is refused; with the short integral time all three are refused. The refusal is the over-fire bound (result flag 0x20, kind 4, "gains failed the over-fire bounds, withheld"), not a failed relay: the run ends with "relay measured: four settled cycles" in both. The identified Bottom-zone K moves from 2408 to 2468 C (time constant 60531 to 62057 s) because the dwell is a different one (5400 s against 7200 s on dev), and on the bias rows the bounds sit next to these numbers. FULL and partial swap in both directions across the matrix for the same reason (at x2 three rows lose FULL and three gain it; rows with a refused zone are 10 of 54 on dev and 9 of 54 with the short time): an identification at a bound edge changes sides when its inputs move by 2 to 3 percent.

## Why the build was stopped

The short integral time was built on the real executor path (a flag in the bootstrap run state, one shared gain routine used by the executor and the sim, the engine asking per sample and releasing on every ending, unit tests and sim pins). The default host simulations then regressed:

| variant | sim_at_e3q (default run) | sim_at_m1 (default run) |
|---|---|---|
| symmetric, whole settle | bring-up guard 1 aborts: big_top_loss_x1p5 4 of 5 runs, small_tau30_pwr0p7 4, asym_unc_power70 3, big_underpowered_top 3, big_uneven_power70 2; more than 40 unlisted shifts (dwell_short, gated_short, K_i, over_excess) | 18 checks fail |
| gated (above 1.5 C, Ti at ceiling) | still 1 to 3 of 5 guard 1 aborts on big_underpowered_top, big_top_loss_x1p5 and asym_unc_toploss; unlisted shifts on 9 presets; known-shift bounds exceeded | 48 checks fail (perturbed-L presets, hold-limited top x0.74) |

With the override off the default sim_at_m1 passes 5384 of 5384 checks. The presets overshoot after the climb as the owner rows do (68 of 205 m1 runs peak over 5 C in the settle; 70 of 205 settle for over 1 h), so no gate on overshoot size or settle length separates them from the owner kiln. The aborts end an autotune that dev completes; the presets with the weak Top zone are the owner kiln's class. The guard 1 aborts are not visible on the owner_real rows (one seed).

## Ideas not tested

1. The short integral time together with a duty floor at the checkpoint hold duty (from the checkpoint hold-duty curve), so the faster integral cannot take a zone below what it needs to hold and then trip guard 1 on the way back into the band. To be judged on the full e3q sweep (25 presets x 5 seeds), not only the owner rows.
2. Moving the test setpoint to where the zones settle instead of waiting for them to come down (the dwell would be measured at the temperature the kiln reaches rather than at 910 C, and the dwell would start earlier).
3. A hold-now target below T_test by the predicted overshoot (stop heating earlier); the overshoot is stored heat, so this is a root fix, not measured.

## Not run

Capacity x3; more than one seed; cones other than 6; e3q and stock presets for the candidates other than the two override variants above; the target build; hardware.
