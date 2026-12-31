# HOLD60-COLD: a 60 min peak hold ended 0.3 to 0.7 cone cold (2026-12-30)

Host simulation only (`sim_realexec`, real executor and Pico guards), not kiln-verified. Base = local commit 3c50634ae (dev tip of 2026-12-29 plus the ONEZONE-OVER study). Rows and runner: `docs/sim/data/hold60/` (`hr_run.py`, `rows_*.csv`, `matrix_base.csv` / `matrix_fix.csv`, `fault_base.csv` / `fault_fix.csv`, `frac_base.csv` / `frac_fix.csv`, `pk_solve.py`). The instrumented build that prints the dwell end (`H60END`, applied credit, spend, elapsed seconds) was a temporary local edit, not committed.

## Cause (traced row: `okn_nom_L`, cone 6, hold 60, peak 1190 C, plan factor 1.000)
Not (a), (b) or (d). The judge compares with the program's own goal (the peak is lowered to 1190 C for the hold so the plan including the hold is exactly cone 6, `planf` 1.000; hold 0 peaks at 1221 C and ends -0.01); the controller's plan heat work is right; the ware does not lag (section mid -0.64, the sensor face reads 1190.4 C at the end).

It is **(c): credit for time below the peak**. The peak dwell began at 35390 s and ended at 37357 s: `elapsed 1966 s` of `nominal 3600 s`. Timed end `exec_dwell_done`: `elapsed >= nominal - credit`. Credit at the end 1635 s (344 s banked at dwell entry plus 1291 s of live top-up during the hold). The ramp assist dwell credit (PID_EXPANSION_PLAN sec 7.3 / 7.6, owner 2026-09-03, cap 50 percent of the hold) accrues `weight * dt` every tick while a zone is "behind schedule at all" (reading under the setpoint) and within half a cone step under the segment target, and the accrual deliberately does not stop in the dwell. A healthy kiln sits 0.5 to 1.5 C under its setpoint through the whole hold, so credit grows about one second per second until the 50 percent cap. That credited end skips everything the heat-work end has: no 75 percent floor, no 0.98 of the plan's heat work. The 0.98 rule (hh end) never ran (`hhend` 0): the hold ended on credit at 54.6 percent of its length. A 60 min hold at 1190 C 27 min short is the -0.64 cone. Credit also counts the approach heat work twice: the cone solver already lowered the peak for it. Hold 10 loses at most 300 s (+0.06 to +0.20, on target); hold 0 has no credit (cap 0).

Proof: the same row with the credit scaled to 0: hold ran 3481 s (hh end, `hhend` 3552 s), cone -0.03, end 10.798 h.

## Which firings were affected
A witness segment exists only after the user has placed witness cone sets in the running firing (`profile_executor_witness_setup`, web page), never by itself. So the credit was spent in **every ordinary firing** with "Stretch heating to reach targets" on (the default): cone firings, bisque, any program with a hold between about 590 C and the end of the cone table, on the peak and on every other hold. A healthy kiln lost up to half of each hold; a kiln that never quite reaches its setpoint lost nothing (a credited end needs every zone at the setpoint).

## Fix (review round, what the code does now)
`exec_credit_suppressed()` (profile_executor.c) is true for the whole of every firing: no hold spends dwell credit. The peak hold ends by its own heat work (75 percent floor, then 0.98 of the plan) or its time, every other hold by its programmed time. This **replaces the owner decision of 2026-09-03** (bounded in-dwell credit, PID_EXPANSION_PLAN sec 7.6.2a). The first version, described next, left the credit on holds away from the peak, on a peak without a cone set and after a weak-zone release; its test ran a schedule hash every tick and could change its answer in mid-hold. It is gone. The remaining time on the dashboard and the LCD now shows the programmed hold (before, it left out the credit gained during the hold, so the firing ended up to 27 min earlier than shown).

## Fix (first version, superseded)
`exec_hold_heat_owns_end()` (`profile_executor_ramp_assist.c`, noinline leaf): true on the dwell of the profile's peak segment when `hh_peak_dwell` holds, no weak-zone release, and the plan has a cone set and heat work to the end of the hold. `exec_credit_suppressed()` (profile_executor.c) now returns true there as on a witness segment, so the dwell credit is neither applied at entry nor topped up. The hold then ends by its own rule: 75 percent floor counted from the median zone's arrival, then 0.98 of the plan's heat work (median zone, equal miss), the time end as the upper bound. Rulings on the hold end unchanged (floor 75 percent, median/odd-zone end, plus/minus 0.35, weak kilns finish short, no over-fire). Autotune runs, programs without a cone set (peak below the table), witness segments and holds after the peak keep the old credit. No new state, no stack frame in the executor task path, no `.dram0.data` byte.

## Table by hold length (cone error at the thermocouple section, base -> fix; held = share of the programmed hold counted from the median arrival)
One-zone ownerkiln brackets (autotune gains with model, 100 percent power, all finished, none faulted):

| plant / cone | hold 0 | 10 | 30 | 60 | 120 | 180 |
|---|---|---|---|---|---|---|
| nom cone 04 | +0.01 | -0.02 -> -0.01 | -0.22 -> +0.02 | -0.23 -> -0.02 | -0.07 -> 0.00 | -0.02 -> 0.00 |
| nom cone 6 | -0.01 | +0.06 | -0.34 -> -0.02 | -0.64 -> -0.03 | -0.39 -> -0.02 | -0.23 -> -0.02 |
| nom cone 10 | +0.04 | +0.20 | +0.09 -> +0.11 | -0.37 -> +0.02 | -0.09 -> -0.03 | -0.14 -> -0.03 |
| high cone 6 | -0.02 | +0.20 | +0.25 | -0.37 -> -0.03 | -0.29 -> -0.02 | -0.18 -> -0.02 |
| high cone 10 | +0.21 | +0.19 | -0.01 | +0.05 | -0.06 -> **+0.22** | -0.50 -> -0.03 |
| low cone 6 | 0.00 | 0.00 | -0.45 -> -0.02 | -0.65 -> -0.03 | -0.38 -> -0.02 | -0.23 -> -0.02 |
| low cone 10 | +0.05 | +0.02 | -0.28 -> -0.01 | -0.68 -> +0.02 | -0.33 -> -0.03 | -0.26 -> -0.03 |

Held fraction, nom cone 6 (base -> fix): hold 30 0.59 -> 0.91, 60 0.55 -> 0.97, 120 0.74 -> 0.96, 180 0.83 -> 0.96 (credit 900 / 1635 / 1906 / 1828 s base, 0 now). Hold 0 and 10 rows: unchanged in every cell but one that moved by 0.01 (nom cone 04 hold 10, inside noise). Largest value after the fix: +0.25 (high cone 6 hold 30, unchanged from the base, no credit reached); the only cell that rose is high cone 10 hold 120 (-0.06 -> +0.22, inside 0.35, not over before).

Three-zone kilns `ok3_3z` (ownerkiln3), `ok2_3z`: cone 6 holds 0 / 10 / 60 / 180, cone 10 and 04 hold 60 (ok3 only): every row identical to the base but `ok2_3z` cone 04 hold 60 (-0.14 -> -0.08, held 0.61 -> 0.72). These kilns end `finished short` (weak zone rule owns the hold, `wzr.rel_mask != 0`) at -0.07 to -0.35 at the same second, as before; the hold-60 cold end is not visible there because the weak-zone rule, not the credit, ends the hold. `ok3_1z_L` cone 6 holds 10 and 60 finish short (-0.18 / -2.16) in base and fix alike (plant too weak). `nom_3z` and `ok2_3z` cone 10 / 04 and holds 30 / 120 were not run (3 h to 5 h a row, see Not covered).

Holds without a cone goal: a hold below the cone table (500 C, 60 min) keeps the old credit rule and holds in full in both builds (3600 of 3600 s, no credit banked). A hold inside the table but with no named cone (peak 950 C and 1050 C, 60 min) was cut by the credit to 64 and 54 percent of the hold (2315 and 1953 s); with the fix 93 and 96 percent (3360 and 3444 s, end by the 0.98 rule). So hold programs without a cone goal were not always held in full either; those with a cone set now end at 0.93 to 0.99.

## Fault rows (one-zone `okn_nom_L`, cone 6, hold 60, fault injected 1800 s into the hold, zone 0; with and without current sensor)
| fault | base | fix |
|---|---|---|
| dead element | guard 1 fault at 38039 s (38043 s without sensor), end 10.566 h, peak 1191 | identical |
| slide 0.3 C/min | finished, end 10.831 h, +0.08, peak 1198 | identical |
| slide 1 C/min | finished, +0.28, peak 1212 | identical |
| frozen (with sensor) | clean end 10.381 h at -0.64 (the credit ended the hold before the fault was seen) | guard 8 fault at 37707 s, end 10.474 h, peak 1192: the same trip second as the base without sensor (base -0.48, 10.474 h) |
| frozen (no sensor) | guard 8 fault at 37707 s | identical |
| welded on | finished 10.381 h, -0.62, peak 1195 (10.366 h, -0.65, 1194 without sensor) | finished 10.646 h, -0.01, peak 1209 |

No trip is later or earlier than on the base where the base tripped. Two rows end later and one row hotter, both because the base cut the hold short: the frozen row now reaches its guard 8 trip (a fault where the base had ended clean), and the welded row runs the hold to its cone (peak 1209 C against 1195 C, cone -0.01 against -0.62: on target, not over). No guard was relaxed.

## Checks
`test_profile_executor_prestart`: new pins for `exec_hold_heat_owns_end` (peak dwell with cone set owns; witness, autotune, no cone set, released weak zone do not) and two WP7a credit checks reworded (the control for "credit is spent" now uses a non-peak segment; with the witness cleared the peak dwell spends 0). `sim_realexec` self-check: new row `hold60` (one-zone ownerkiln cone 6 hold 60, cone -0.03 +/- 0.15, was -0.64). Details in the commit message and the ROADMAP row.

## Not covered
The real kiln (no kiln access); target-build stack figures are in the commit message.

## Review round (2026-12-30): every hold, limits, faults
Rows and runner: `docs/sim/data/hold60/review_rows.csv` (mode 0 the old credit rule, 1 the first version, 2 what the code does now; `0=1=2` = the same result in all of them), `rev_run.py`. `@NN` in the last column = the hold's temperature, then seconds held / seconds programmed.

**Holds away from the peak** (60 min at 600, 1000 C, 50, 100 or 150 C under the peak, both; 60 or 180 min after the peak; the peak solved so the whole plan is the cone), healthy kilns:

| ownerkiln nominal, one zone | old / first version | now |
|---|---|---|
| cone 6, 60 min at 1000 C before a 60 min peak hold | plateau held about 38 min, cone -0.01 | 60 min, -0.01 |
| cone 6, 60 min 150 C under the peak | 30 min, -0.02 | 60 min, -0.01 |
| cone 6 without a peak hold, 60 min 50 C under the peak | 30 min, -0.11 | 60 min, +0.03 |
| cone 10 hold 10, 60 min 50 C under the peak | 30 min, +0.17 | 60 min, +0.31 |
| cone 6, 60 min at 1000 C after the peak | 38 min | 60 min |
| cone 6, 180 min at 1140 C after the peak | 135 min | 180 min |

133 pairs on seven plants (one-zone nominal, high, `ok3_1z`, `large_1z`; three-zone `ok2_3z`, `nom_3z`, `ok3_3z`): 86 the same, no fault, and the cone at the end moves by +0.14 at most, because the plan counts the plateau in full and the peak hold's own heat-work end takes up the rest. Largest value caused by the change +0.31. `nom_3z` cone 6 without a peak hold and 60 min 50 C under the peak was +0.39 before and is +0.41 (its bottom zone leads; there is no hold to shorten). A 600 C hold loses nothing on most plants (below the credit band); on `large_1z` and `ok2_3z` it lost 15 to 25 min.

**Kilns near their power limit** (`ok3_1z` at 0.9 to 1.25 power, `large_1z` 0.9 to 1.2, `ok2_1z`, `ownerkiln` low, `nom1`, `ok3_3z` up to 1.2; cones 6 and 10; holds 30 to 180): a kiln that stays under its peak never spent credit (a credited end needs every zone at the setpoint), so its rows are the same with and without the change and none over-fires through it. The rows that changed ended colder before and are on the cone now (`ownerkiln` low cone 6 and 10, `nom1`: -0.03 to -0.73, now -0.01 to -0.03; `large_1z` cone 10 hold 120 at 1.2 power: -0.46, now -0.01).

**Three zones, holds 30, 60, 120, cones 04, 6, 10** (`nom_3z`, no zone released; `ok2_3z`, `ok3_3z`): 26 of 27 the same, -0.12 -> -0.06 in the other. The median zone's heat work or the weak-zone rule ended these holds, not the credit. In the first version the answer of `exec_hold_heat_owns_end` flipped when a weak zone was released, each time in the same second in which the weak-zone rule ended the hold.

**Unhealthy cases in a 60 or 180 min peak hold** (pause 5 min, mains 60 percent for 10 min or off for 1 min, lost thermocouple for 1 min or for good, 2 C noise, wandering mains 5 percent, calibration 10 C wrong): 66 cases, no trip that the old rule did not have at the same second. One zone: up to 0.93 cone cold before, -0.03 to 0.00 now. A thermocouple calibrated 10 C wrong now shows its own error (+0.64 / -0.68 cone); the short hold hid the hot half of it.

**Faults inside a 120 min plateau** (dead, frozen, welded, sliding low 0.3 and 1 C/min; at 600 C, 1000 C and 50 C under the peak; with and without current sensor; `okn_nom_L`, `ok3_1z_L`, `nom_3z`): 90 pairs, every trip at the same second, 88 rows identical, in the two others the kiln ends 4 and 13 C cooler than before.
