# C10G4: why a cone 10 firing on `ownerkiln3` faults on guard 4, and the smallest rule change

Host simulation only (`sim_realexec`: the real profile executor and guards, one tick per simulated second; no kiln, board or hardware was touched). Every number is a measurement in the sim, none is verified on a kiln. Base: origin/dev `aceedec24` plus the unlanded OKREFIT3 plant commit (`ownerkiln3`, variant 5, `docs/sim/OWNERKILN3_MODEL.md`). The candidate exists only as scratch patch text, nothing shipped was changed.
Data, runner and patch: `docs/sim/data/c10g4/` (`c10g4_run.py` matrix runner, `c10g4_trace.py` last-hour table, `c10g4_tab.py` / `c10g4_cmp.py` tables and diffs, `c10g4_proto.patch.txt` the scratch patch, `rows/` every result CSV).

## Answer

The firing faults because the plateau end (which turns exactly this guard 4 trip into "finished short") refuses it: the top zone, at full duty and full current, sags 1.2 C per 10 minutes and its climbs stop abruptly (1.8, 0.6, -1.2, -1.2 C per 10 min), and the shape test (`profile_executor_plateau.h:81` falling limit -1.0 C per 10 min, `:84` abrupt-stop clause) reads that as a failing thermocouple; on `ownerkiln2` the same firing is saved only because its lag stays under the 30 C guard band until the weak-zone release at 26.4 h. The smallest change that fixed every row without moving any fault row is to judge the fall and the abrupt stop of the tripping zone **against its peers** (a sag the peers share is the kiln, not a thermocouple; the zone's own limits stay as they are): 9 of 9 cone 10 rows now end finished short at the second they fault today, 0 of 320 fault and slide rows change.

Worktree `C:\wt\c10g4_zumoan` (branch detached at the plant commit, one commit on top, not pushed).

## 1. Reproduction (cone 10, gains L of `LOGTUNE2_STUDY.md`, kiln maximum 1355 C, sensors on)

| Plant | bracket | seeds 0 / 1 / 2 | end | cone bottom / mid / top (seed 0) | hottest reading |
|---|---|---|---|---|---|
| ownerkiln3 (v5) | nom | fault g4 zone 3 (top) at 17.48 / 17.51 / 17.49 h | aborted | -7.93 / -7.43 / -8.70 | 1159 / 1165 / 1150 C |
| ownerkiln3 | low | fault g4 top at 17.03 / 17.16 / 17.12 h | aborted | -8.02 / -7.59 / -8.82 | 1159 / 1164 / 1150 |
| ownerkiln3 | high | fault g4 top at 17.86 / 17.86 / 17.83 h | aborted | -7.85 / -7.30 / -8.61 | 1159 / 1165 / 1150 |
| ownerkiln2 (v4) | nom | finished 32.97 / 33.02 / 33.03 h | DONE, weak-zone release at 26.4 h | -0.02 / +0.19 / -0.07 | 1202 / 1204 / 1201 |
| ownerkiln2 | low | finished 18.7 to 18.8 h | DONE | -0.07 / +0.12 / -0.07 | 1257 / 1259 / 1257 |
| ownerkiln2 | high | still firing at the 60 h cap, no trip | unfinished | -1.73 / -1.48 / -1.78 | 1159 / 1162 / 1158 |

9 of 9 on `ownerkiln3` fault, always the top zone, always guard 4 ("drifted >30C from setpoint for 600s after settling"). The TRIP list prints two zones first ("abort copy" lines); the zone that tripped is the one on the `zone latch:` line.

## 2. The last hour, per zone (ownerkiln3 nom seed 0; `rows/trace_last_hour_ok3_nom.md`, 10 min steps)

| t (h) | shared setpoint | zone | reading C | own setpoint | duty | A | ramp lock lag mask | g4 relief | g4 clock s | climb per 10 min, 30..0 min ago |
|---|---|---|---|---|---|---|---|---|---|---|
| 16.48 | 1170.9 | bottom | 1152.9 | 1170.9 | 1.00 | 14.0 | 4 (top lags) | 0 | 0 | +2.7 +2.6 +2.3 +2.0 |
| | | middle | 1159.6 | 1170.9 | 0.20 | 3.6 | | 0 | 0 | +3.0 +2.9 +1.7 +2.2 |
| | | top | 1142.7 | 1170.9 | 1.00 | 14.0 | | 0 | 0 | +2.6 +2.5 +2.3 +1.9 |
| 16.98 | 1176.2 (segment end, hold 0) | bottom | 1158.6 | 1158.1 (lead back-off) | 1.00 | 14.0 | 4 | 0 | 0 | +2.0 +2.2 +1.9 +1.8 |
| | | middle | 1164.5 | 1158.1 (back-off) | 0.00 | 0.0 | | 0 | 0 | +2.2 +2.4 +1.9 +1.4 |
| | | top | 1148.1 | 1176.2 | 1.00 | 14.0 | | 0 | 0 | +1.9 +2.1 +1.8 +1.7 |
| 17.31 | 1176.2 | bottom | 1156.3 | 1156.1 | 1.00 | 14.0 | 4 | 0 | 0 | +1.9 +1.8 -0.5 -1.3 |
| | | middle | 1160.8 | 1156.1 | 0.00 | 0.0 | | 0 | 0 | +1.9 +1.4 -2.7 -1.4 |
| | | top | 1146.0 | 1176.2 | 1.00 | 14.0 | | 0 | 0 | +1.8 +1.7 -0.4 -1.2 |
| 17.48 (trip) | 1176.2 | bottom | 1155.0 | 1176.2 | 1.00 | 14.0 | 4 | 0 | 0 | +1.8 -0.5 -1.3 -1.2 |
| | | middle | 1159.6 | 1176.2 | 0.00 | 0.0 | | 0 | 0 | +1.4 -2.7 -1.4 -1.2 |
| | | top | 1144.8 | 1176.2 | 1.00 | 14.0 | | 1 (set, no 6 C rise) | **600** | +1.7 -0.4 -1.2 -1.1 |

Facts read off the run (`RX_G4DBG`, `DIAG`, `LEADSW`): follow state none (`g4follow_try` needs the own current at most 0.65 of the peers' mean; all three zones read 14.0 A, no ride-through flag set); weak-zone release mask 0 (`WZR n_rel 0`), so the zones are held by the ramp lock (6.43 h in the run) and the lead back-off (bottom and middle held to the top reading plus about 10 C, middle fully off at 17 h); plateau-end state at the trip: guard half true (`g4f_rail_ok` 1, current seen), peers half true, **shape false** (section 3); plateau history n 9, best climb 31.5 C (the zone did heat). Zone 3 (top) is the only one past the band: error 31.4 C against the 30 C limit.

What happens: the shared setpoint stops at the end of the first heating segment (1176.18 C, hold 0) at 16.98 h while the top reads 1148; the neighbours are backed off to follow it and the middle is switched off, so the top, at the rail, no longer gets their heat and sags 1.2 C per 10 min; its error crosses 30 C at about 17.3 h, 600 s later guard 4 trips.

## 3. The exact condition

Reading order of the executor (`profile_executor.c:2618-2622`): `g4follow_try` -> `finish_short_drift_end` -> `finish_short_g1_end` -> `finish_short_plateau_end` -> `escalate_guard_trip` (fault).

| Step | Where | Result here |
|---|---|---|
| guard 4 drift clock runs | `thermal_guard.c:1506` (`at_setpoint_elapsed_s += dt`), relief only on a rise of 6 C per 600 s (`:65` `G4_BELOW_RISE_C`, rise test in the period block before `:1635`) | relief flag set at the band exit, but the top falls, so no period is credited; clock reaches 600 s |
| trip | `thermal_guard.c:1635` (`at_setpoint_elapsed_s >= drift_period_cfg`), message at `:1662` | trip, zone 3 |
| follow | `g4follow_try`, `profile_executor.c:2618` | not eligible: current ratio 1.0 |
| drift end | `finish_short_drift_end`, `profile_executor_relay_io.c:1775` | needs an earlier weak-zone release (`wzr.rel_mask != 0`) and a climb: neither |
| plateau end | `finish_short_plateau_end`, `profile_executor_relay_io.c:1952`, call `:1956`; guard half true, peers true | **`plateau_shape_ok` false** |
| shape clauses | `profile_executor_plateau.h:81` (`climb[3] < PLATEAU_FALL_LIMIT_C || climb[2] < PLATEAU_FALL_LIMIT_C`, limit -1.0 C per 10 min, `:36`) and `:84` (a climb above 1.0 C followed by under 0.25 of it), constants `:36-38` | top climbs 1.83, 0.57, -1.20, -1.17 (seed 0): fall clause fails (-1.20, -1.17); other seeds fail the `:84` clause (1.69 then -0.54, 1.22 then -0.91, 1.61 then 0.37) |

The ramp lock caps the guard-4 band at 30 C (`profile_executor_ramp_assist.c:1216`, `profile_executor_guard_drift_band_c`); the lock itself holds the setpoint up to the laggard plus its band but never lowers it, so a laggard that falls instead of climbing crosses the guard's band while the lock cannot help. The tripping zone is always the top zone (the lagging one).

## 4. Why `ownerkiln2` finishes

Its kiln keeps climbing slowly to 1199 to 1205 C (nominal), so the laggard stays inside the band: largest setpoint minus reading on the top zone 28.2 to 28.4 C from 15 h to 26.4 h (readings 1140 to 1199 C, still rising); at 26.4 h the weak-zone release (WZR, reason 1 equal miss, mask 5 = bottom and top, E = S = 0.269 cone) widens guard 4's band below the setpoint for the released zones (error then 30 to 32 C and `inband 1`) and the firing ends on heat work at 32.97 h. `ownerkiln3` tops out at about 1160 C, the top zone cannot hold even 1148 C once its neighbours are backed off, and the guard trips at 17.5 h, long before the release (stretch spent 5.9 h of the run when it trips). So it is a race between a weak-zone release at 26 h and a 30 C band, and `ownerkiln2` wins it by a hair (28.4 against 30).

## 5. How wide is it (production code, `rows/width_dev.csv`, 216 rows, 4 workers)

Rows: plant x cone 04 / 6 / 10 x element power 100 / 90 / 80 / 70 % x current sensors on / off x stored model with / without (presets have no model file, so one value). Gains L (model) or Ln (no model), cap 60 h (large 40 h, small 24 h). `ok2` = ownerkiln2, `ok3` = ownerkiln3 (three zones), `ok3_1z` = ownerkiln3 as one zone with one thermocouple, `large_3z` / `large_1z` = `size_6h_3z` three zones / one zone, `small_3z` = `size_90min_3z`. "short" = finished short (plateau end or drift end), "g3 early" = guard 3 trips at 0.25 to 1.4 h before any heat shortfall.

| Plant, sensors | rows | finished | short | fault g1 | fault g3 (early) | fault g4 | unfinished at cap |
|---|---|---|---|---|---|---|---|
| ok2, on | 24 | 11 | 0 | 0 | 0 | 0 | 13 |
| ok2, off | 24 | 3 | 0 | 21 | 0 | 0 | 0 |
| ok3, on | 24 | 7 | 5 | 0 | 0 | **1** | 11 |
| ok3, off | 24 | 3 | 1 | 15 | 4 | **1** | 0 |
| ok3_1z, on | 24 | 3 | 15 | 3 | 0 | 0 | 3 |
| ok3_1z, off | 24 | 3 | 0 | 18 | 0 | 0 | 3 |
| large_3z, on / off | 12 / 12 | 12 / 12 | 0 | 0 | 0 | 0 | 0 |
| large_1z, on | 12 | 0 | 12 | 0 | 0 | 0 | 0 |
| large_1z, off | 12 | 0 | 0 | 12 | 0 | 0 | 0 |
| small_3z, on | 12 | 8 | 0 | 0 | 0 | 0 | 4 |
| small_3z, off | 12 | 4 | 0 | 0 | 8 | 0 | 0 |
| **all** | **216** | **66** | **33** | **69** | **12** | **2** | **34** |

By cone (finished / short / g1 / g3 / g4 / unfinished): 04: 40 / 7 / 17 / 2 / 0 / 6; 6: 12 / 13 / 27 / 5 / 0 / 15; 10: 14 / 13 / 25 / 5 / 2 / 13. By element power 100 / 90 / 80 / 70 %: finished 25 / 18 / 14 / 9, short 6 / 11 / 8 / 8, g1 14 / 15 / 21 / 19, g3 4 / 3 / 2 / 3, g4 2 / 0 / 0 / 0, unfinished 3 / 7 / 9 / 15. By model with / without: finished 49 / 17, short 22 / 11, g1 43 / 26, g3 11 / 1, g4 2 / 0, unfinished 17 / 17.

Reading it: the guard 4 fault of this question is **2 of 216 rows** (ok3, cone 10, 100 % power, model; with and without sensors, the same trip second 17.478 h; the same plant without a stored model ends short at 31.2 h). It needs a plant that reaches the plan's first segment end only 30 C above a falling laggard, which only the cone 10 profile on this plant does. The much larger group of "healthy but too weak kiln faults" is **guard 1 on kilns without a current sensor** (66 of the 69 g1 faults, the known open owner question of `G4FOLLOW_STUDY.md` 12.5; with a sensor the plateau end ends them short) and 3 g1 faults on the one-zone `ok3_1z` with a sensor; and 34 rows run to the cap without ever ending (the case of the stall-end package, section 8). The 12 g3 rows are a separate early false trip (all 12 without a current sensor, 0.25 to 1.4 h, before the climb); not examined here. The rows are what this sim does; ownerkiln3 above 951 C is extrapolation.

## 6. Candidates, what each relaxes, what it costs (all on the same 9 repro rows, then the fault sets)

| Candidate | What it relaxes | cone 10 rows fixed | Cost measured |
|---|---|---|---|
| A. fall limit -1.0 -> -2.0 or -3.0 C per 10 min (`:36`) | every zone's allowed sag | 3 of 9 (the other 6 fail the abrupt-stop clause `:84`) | not run further: it cannot be enough alone |
| B. only the part of the fall the peers did not share counts (fall clause only) | the fall clause | 3 of 9 | same: the abrupt-stop clause still refuses 6 |
| C. fall and abrupt stop judged on the zone's climb minus the peers' mean climb, limit -1.0 C per 10 min (first version) | both clauses, against peers | 9 of 9 | **rejected**: 6 of 24 slow-slide rows (zone 1 thermocouple sliding 0.05, 0.10, 0.15 C/min) turn from fault to finished short, because the peers fall with a falsely low zone (`rows/slides_rel_minus1_rejected.txt`) |
| **D. as C, with a relative limit of -0.25 C per 10 min and an absolute floor of -3.0 C per 10 min, and an abrupt stop counts only when the peers did not collapse with it (their climb fell by at least half as much)** | falls and stops the peers share | **9 of 9** | **0 of 128 injected-fault rows, 0 of 96 g4climb fault rows, 0 of 96 slide rows, 2 of 216 width rows change (the two targeted ones)**; rows end at the same second as the fault did |
| E. let the weak-zone release act before guard 4 (shorter stretch cap) | the 20 h wait | not tried | changes every weak firing and the hold-back time of healthy ones; not a smallest change |
| F. make the guard 4 band follow the lock's falling laggard (band 30 -> 35 C) | the guard | not tried | delays every real guard 4 trip; moves a fault verdict, which is what the owner asked not to do |

The separation D relies on (`rows`, `c10g4_dbg_climbs.py`): the tripping top zone's climb minus its peers' mean, last two 10 min windows, in the nine cone 10 rows is +0.05 to +0.35 (it sags with its neighbours); the slow slides are -0.30 to -0.49. Margin 0.35 C per 10 min against five-minute means of 0.3 C noise (about 0.1 C): thin. Faster slides (0.15 and 0.3 C/min) are refused by the absolute floor or by the existing clauses (their zone falls 2 to 9 C per 10 min or the shape fails). A slide slower than about 0.025 C/min relative to its peers passes, as it already passes the production fall clause.

## 7. Real faults keep verdict and time (production against D)

Injected at 600 C and at 850 C or the start of the hold, cone 6; compared row by row on state, guard, zone, trip time and cones:

| Set | Rows | Changed |
|---|---|---|
| `c10g4_run.py --set faults`: ok2, ok3, ok3_1z, large_1z x sensors on/off x dead element, welded relay, K4 open (all elements off), thermocouple pulled out (reads ambient), detached, slid at 0.3 C/min, frozen, noisy stuck | 128 | 0 |
| the g4climb / g4follow fault rows (`g4climb_rows.py`: z3_nom, z1_nom, strength 1.0 and 0.8, dead, K4, pulled, detached, frozen, stuck at 600 and 850 C) | 96 | 0 |
| slide ladder 0.05, 0.10, 0.15, 0.30 C/min x zone 0, 1, 2 x ok2, ok3 x sensors on/off x at 600 C and at the hold | 96 (24 of them ok3 rows with an early g3 trip, so 72 live slide rows) | 0 |

A dead element, K4 open and a "relay stuck open" are the same plant state in this sim (no current, no heat); relay stuck open is therefore covered by the dead and K4 rows, not a separate row. A welded relay still ends where it did (guard 3, or finished short for the 3 plateau rows that already did). The cost the candidate adds is only: a **common cause that makes every zone sag together, with current flowing** (a lid or door left open on a sensorless kiln, a lost phase on a kiln without a sensor) now ends "finished short, could not climb" instead of a guard 4 fault. Heat is off at the same second in both. The fault verdicts the candidate must not touch (thermocouple pulled, detached, frozen) were in the 128 + 96 rows and did not change; sensitivity of that check was shown by candidate C, which the slide rows caught (6 of 24 changed).

## 8. The two packages in work

- **STALLEND (`C:\wt\stallend_hc1t8x`, commit on its branch, not on dev):** a rule that ends a ramp under the ramp lock after 3 h without progress with the heaters at 0.90 duty and a heat-work shortfall of 100 h. It does not cure this case. Replayed offline on the trace of this run (the plant is not in that tree, so not built): at the guard 4 trip (62920 s) the 3 h window is not met (lock and dwell flags change inside it, the middle zone's mean duty is 0.83, every zone rose 37 to 40 C in 3 h), and the base conditions never hold anywhere in the run; had the firing run on, the rule would fire three hours after the zones flatten, long after guard 4 (10 min after the error crosses 30 C). It remains the right tool for the 34 rows that never end (unfinished at the cap). Do not propose a second timer for them.
- **PAUSEFIX (`C:\wt\pausefix_cfxxzz`, uncommitted):** steps the shared setpoint back to the coldest zone on the first tick after a resume. This run has no pause; the change is a no-op for it. Not a cure.

## 9. Recommendation

Candidate D, in `profile_executor_plateau.h` and the one call at `profile_executor_relay_io.c:1956`: `plateau_shape_ok()` receives the peers' last four 10 minute climbs (mean over active, driving, not-riding-through peers with a full history; absent on a kiln without peers, then today's test only) and accepts a zone that fails the fall clause or the abrupt-stop clause when (a) every one of its last two climbs is at most 0.25 C per 10 min worse than the peers' mean and at least -3.0 C per 10 min, and (b) any abrupt stop it shows is shared (the peers' climb fell by at least half as much). It only adds acceptances (the current test is tried first), only for guard 4 and guard 1 trips that already pass the current evidence, the rail and the peers-far-below checks, and it changes the label, not the time or the heat. Before building it, the unit tests need rows for: shared sag accepted; own sag against flat peers refused; sag with climbing peers refused; abrupt stop with climbing peers refused; no peers (one-zone) unchanged; and the 0.25 and -3.0 limits at their edges, each negative-tested with `tools/negtest.ps1`. The scratch version is `c10g4_proto.patch.txt` (environment switches `C10G4_MODE=3`, `C10G4_RELLIM`, `C10G4_ABSLIM`; never commit it applied).

The harder question the sim leaves open is the one under it: the lead back-off holds the neighbours at the laggard plus 10 C, which here switches the middle zone off and starves the top of its coupled heat; a firing that sags at full power because the back-off follows the laggard down is a rule interaction, not only a label. That was not changed or measured.

## 10. Not measured

Any kiln or target build; reading noise other than the harness 0.3 C (the D margin of 0.35 C per 10 min needs a noise sweep, `RX_NOISE_C`); other brackets for the width and fault matrices (nominal only; low and high only for the nine cone 10 rows); element power on ownerkiln3 below 100 % for the guard 4 case (it ends in other ways at 90 % and below, see the table); common-cause rows (lid open, lost phase) for the cost in section 7; the stall-end package built on ownerkiln3; seeds above 2; the one-zone kiln with the candidate beyond the 12 + 24 + 12 rows run; a stored model on the presets. The 12 guard 3 early trips and the 66 sensorless guard 1 faults were counted, not examined.
