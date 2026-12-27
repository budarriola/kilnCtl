# C10G4: why a cone 10 firing on `ownerkiln3` faults on guard 4, and the smallest rule change

Host simulation only (`sim_realexec`: the real profile executor and guards, one tick per simulated second; no kiln, board or hardware was touched). Every number is a measurement in the sim, none is verified on a kiln. Base: origin/dev `aceedec24` plus the unlanded OKREFIT3 plant commit (`ownerkiln3`, variant 5, `docs/sim/OWNERKILN3_MODEL.md`). Candidate D is built into the firmware since 2026-12-26 (section 11; host simulation only, no kiln run); sections 1 to 10 are the study as measured before the build.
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

## 11. Built (2026-12-26)

Host simulation only (`sim_realexec`, no kiln, no board). Base of the comparison: dev with STALLEND (`00a544af6`) and the study (`700addb56`); the "new" side is the same tree plus the change below. Every row below was run on both sides in this session (fresh baseline, 4 workers), result CSVs in `docs/sim/data/c10g4/rows_built/` (`<set>_base.csv`, `<set>_new.csv`). Nothing here is verified on a kiln.

### 11.1 The rule as built

`plateau_shape_ok_peers()` in `firmware/KilnFW/App/drivers/control/profile_executor_plateau.h` (the old `plateau_shape_ok()` is the same function with no peers). Today's test is tried first, unchanged: reading at least 600 C, full 45 min history, heating proven (a 10 C climb seen), last climb under 10 C, the last two climbs not under -1.0 C per 10 min (fall clause), no abrupt stop (a climb above 1.0 C followed by under 0.25 of it). If it accepts, the answer is yes. If only the fall clause or the abrupt-stop clause refuses, and the executor passed the peers' mean climbs for the same four 10 minute windows, it accepts when both hold:

- (a) each of the zone's last two climbs is at most `PLATEAU_PEER_WORSE_C` (0.25 C per 10 min) below the peers' mean climb of that window, and at least `PLATEAU_PEER_FLOOR_C` (-3.0 C per 10 min);
- (b) every abrupt stop it shows is shared: the peers' climb fell by at least `PLATEAU_PEER_STOP_SHARE` (0.5) of what the zone's own fell over the same two windows.

The 600 C, history, heating-proven and still-climbing clauses are never relaxed. Without usable peers the answer is exactly today's.

The peers are chosen in `plateau_peer_climbs()` (`profile_executor_relay_io.c`), called from `finish_short_plateau_end()` only, so only a guard 4 or guard 1 trip that already passed `plateau_trip_ok` (rail, current rule) and `plateau_peers_ok` (no peer in ride-through, none 150 C below) reaches it. A peer counts when it is active, driving (not on/off, not monitor-only), not faulted, not in ride-through or a g4follow hand-off (`rt_active`), its reading is not a held one (`tc_held`) and valid this tick, and its history is full. Reasons: a held reading or an open-loop (ride-through, follow) zone climbs or falls for reasons that are not the kiln's, so its climb is no evidence of what the kiln does; a flat held peer would also push the mean up and refuse a true shared sag, a following peer's duty is scaled down and would make a sagging zone look average. A zone released by the weak-zone release is kept: its reading is real and it is still driven. A peer on its lead back-off (the middle zone of the repro rows, duty 0.00) is kept: it is the kiln's own reading and it sags with the others. If the tripping zone's own reading is held or the zone is faulted (a suspect thermocouple), the peer rule is not offered at all: today's test only. The plateau end has no cone-flag input; the gross cone-flagged thermocouple rule of the owner decision 2026-12-16 acts at the next start (`no start with a faulted thermocouple`), not here, so nothing was added for it.

No new persistent state: the executor builds a stack array of four floats, `plateau_hist_t` and `profile_exec_status_t` are unchanged, `.dram0.data` unchanged (section 11.5).

### 11.2 Verdicts: fresh baseline against the build

| Set | Rows | Changed | What changed |
|---|---|---|---|
| 9 repro rows (ok3, cone 10, bracket nom/low/high x seeds 0..2; the 9 ok2 comparison rows ride along) | 18 | 9 | the 9 ok3 rows: fault guard 4 -> finished short, at the same second (17.03 to 17.86 h); the ok2 rows (6 finished, 3 finished short) unchanged |
| injected faults (`c10g4_run.py --set faults`) | 128 | 0 | |
| g4climb / g4follow fault rows (`g4climb_rows.py`) | 96 | 0 | |
| slide ladder 0.05 to 0.30 C/min, zones 0..2, ok2/ok3, sensors on/off, 600 C and hold | 96 | 0 | |
| width matrix | 216 | 2 | the two ok3 cone 10 100 % rows (sensors on and off): fault guard 4 -> finished short at 17.478 h |

**Harness correction (2026-12-26, section 12.5):** the three preset plants (`large_3z`, `large_1z`, `small_3z`, 72 of the 216 rows) ignored `RX_PWR_X`, so their 100, 90, 80 and 70 % rows were one firing each (18 firings, not 72). The counts below are from that harness; the corrected counts are in section 12.5.

Width matrix, baseline then built: finished 67 / 67, finished short 56 / 58, fault guard 1 69 / 69, fault guard 3 12 / 12, fault guard 4 2 / 0, unfinished at the cap 10 / 10. The 34 firings that never ended in the study (before STALLEND): on dev with STALLEND 24 of them now end (23 finished short, 1 finished), 10 still run to the cap; the built rule changes none of those 34. The 66 sensorless guard 1 faults and the 12 early guard 3 faults are untouched.

### 11.3 Noise sweep (`RX_NOISE_C`, 0.3 is the harness default and the rows above)

Same rows, baseline and built at the same noise (the 0.3 C row of each table is section 11.2):

| Noise (p2p C) | repro rows ok3 fault -> finished short | repro baseline faults | slide rows changed (of 96) | injected-fault / g4climb rows |
|---|---|---|---|---|
| 0.3 | 9 of 9 | 9 | 0 | not rerun (0 of 224 changed above) |
| 0.6 | 9 of 9 | 9 | 1 | not rerun |
| 1.0 | 9 of 9 | 9 | 0 | not rerun |

The one slide row that changes at 0.6: ok3 cone 6, zone 0 thermocouple sliding at the slowest rate (0.05 C/min) from 600 C; baseline fault guard 4 at 11.206 h, built finished short at the same second, true cones -5.74 / -5.54 / -6.22 (a kiln that is anyway 5.5 cones under: this plant peaks at 1106 C). It does not change at 0.3 or at 1.0 (the same noise sequence is not shared across levels), so it is the thin margin the study predicted (a 0.05 C/min slide is 0.5 C per 10 min below truth; the limit is 0.25 against the peers). No row moved from a slide fault to finished short at the faster rates (0.10, 0.15, 0.30), and the 9 repro rows stayed finished short at every noise level.

One alternative measured: relative limit 0.15 instead of 0.25 (same floor and stop share; scratch build, not shipped). Result: identical to 0.25 at all three noise levels (repro 9 of 9, the same single slide row at 0.6, none at 0.3 and 1.0; `rows_built/alt015_n*.csv`). It is not better, so 0.25 stays. A tighter value than 0.15 would eat the 0.35 margin the repro rows have; not measured.

### 11.4 Common-cause rows (all zones lose heat together, current flowing)

`RX_LID_AT_S=<s> RX_LID_FRAC=<f>` (sim only, default off): from that second every zone loses an extra f x (element power at 1100 C) per C above ambient (on the ownerkiln plants as extra air flow through the kiln, the same heat). Cone 6, gains L, lid at 50 % and 85 % of the control run's length, f = 0.15 and 0.30; runner `c10g4_lid_run.py`, rows `rows_built/lid_*.csv`.

| Plant | sensors | control | lid rows | baseline verdicts | built verdicts |
|---|---|---|---|---|---|
| ownerkiln2 | on | finished 13.9 h | 4 | 1 finished short (already), 2 fault guard 4, 1 fault guard 1 | the same 4 |
| ownerkiln3 | on | finished 18.1 h | 4 | 4 fault guard 4 (9.3 to 15.6 h) | the same 4 |
| size_6h_3z | on | finished 23.3 h | 4 | 4 fault guard 1 (19.7 to 22.6 h) | the same 4 |
| size_6h_3z | off | finished 23.3 h | 4 | 4 fault guard 1 (12.9 to 20.6 h) | the same 4 |
| ownerkiln2 / ownerkiln3 | off | fault on their own (guard 1 at 13.5 h / guard 3 at 0.38 h; 13.6 h / 15.3 h with the no-model gains) | none run | | |

Result of the first 16 rows: none changes (the plateau end did not accept any of them; the guard 1 rows meet a falling window, which `plateau_trip_ok` refuses regardless of the shape). **Corrected by the review of 2026-12-26 (section 12):** a larger set of slower or later lid rows (120 rows) shows the cost: 14 of 120 change from fault to finished short, 12 of them `ownerkiln3` cone 10, a firing that already ends finished short with no lid. Clear cases: `ownerkiln3` cone 6, lid at 45000 s, fraction 0.08, ends finished short at 12.98 h; `ownerkiln2` cone 10, lid at 56000 s, fraction 0.08, ends at 16.14 h. A slow common-cause loss that every zone shares inside the limits therefore does end finished short; that is the accepted cost (the dashboard text tells the user to check elements, thermocouples and witness cones). Weak elements: 14 of 324 weak-element rows changed; 8 were sudden losses of half an element's power 16 to 25 min before the trip (fixed by the own-climb limit of section 12.1), the other 6 had been fading for longer (5 for hours) and stay finished short.

What a fault does that finished short does not: (1) the zone latch and FAULTED state: after a fault the next start is refused until Stop is pressed, after finished short it can start at once (the difference that matters most); (2) the reboot record says DONE, not FAULTED; (3) the event log has "firing done", severity warning, note "plateau zN", instead of "firing faulted" with the guard reason; (4) no fault reason, guard number or error state on the LCD, and the zone-faulted flag sent to the Pico is not set from this state; (5) live profile editing is not offered. The same in both: relays, aux outputs, relay claims, and no safety-link fault for guards 1 and 4 (K4 not tested).

### 11.5 Tests, budgets, what was not done

Unit rows (`test_plateau_shape.c`, `test_shape_peers`): shared sag accepted; own sag against flat peers refused; sag against climbing peers refused; abrupt stop against climbing peers refused; stop shared accepted, at 1.19 and 1.21 of 2.4 (half) either side; no peers unchanged; non-finite peer climb refused; today's accepts unchanged; the 600 C, never-heated, incomplete-history and still-climbing clauses refuse whatever the peers do; the 0.25 limit at 0.24 / 0.26, on the last climb and on the one before; the -3.0 floor at 2.99 / 3.01, and one climb under it; `plateau_climbs` full and partial history. Executor rows (`test_profile_executor_prestart.c`, `test_c10g4_executor`, through the real `finish_short_plateau_end`): all zones sag, with and without a sensor, ends finished short with heat off and no fault; only the tripping zone sags (flat peers); one peer sags and one climbs; a peer without a full history is ignored; no peer with a full history; a one-zone kiln; a held peer ignored; a held tripping zone; an abrupt stop with climbing and with sharing peers; a shared sag with a dead element (current rule) stays a fault.

Not done: no kiln run; peers' climbs are not used for any other trip; a slow common-cause loss and a larger noise sweep (faults, g4climb rows) were not measured; section 9's open question (the lead back-off starving the laggard) is untouched; no change to guard 1 for zones without a current sensor (another package).


## 12. Review fixes (2026-12-26; host simulation only, no kiln)

Review of the build of section 11 (`c10fix_review.md`, findings M1, M2, L1, L2, L3, D1). Rows from `docs/sim/data/c10g4/c10fix_rows.py` (new) and `c10g4_run.py`, result CSVs in `docs/sim/data/c10g4/rows_fix/`. "Base" is the build of section 11, "new" the build with the fixes; same plants, gains L, 3 workers.

### 12.1 M1: the peer rule only near the ceiling

`plateau_shape_ok_peers()` offers the peer rule only when none of the zone's own four 10 minute climbs exceeds `PLATEAU_PEER_OWN_MAX_CLIMB_C` (2.5 C per 10 min): a kiln that was still climbing hard when one element lost power is not a kiln at its ceiling, and the neighbours' sag is no excuse. Unit rows at 2.49 / 2.51 on the oldest and the second own climb (`test_plateau_shape.c`), executor rows through `finish_short_plateau_end` (`test_c10g4_executor`). The abrupt-stop rows of the tests now use 2.4 -> 0.4 (they used 3.0 -> 0.6, which the new limit refuses).

| Check | Rows | Base | New |
|---|---|---|---|
| the 9 target rows (`ownerkiln3`, cone 10, nom/low/high x seeds 0..2) | 9 | 9 finished short | 9 finished short, same seconds |
| injected faults (`--set faults`) | 128 | | 0 changed |
| slide ladder 0.05 to 0.30 C/min, zones 0..2 | 96 | | 0 changed |
| width matrix | 216 | | 0 changed |
| sudden loss: element to half power (`RX_FAULT=weak`, `RX_FAULT_FRAC=0.5`) at 20 to 240 min (step 20) before the control run's peak-hold start, `ownerkiln2`/`ownerkiln3`, cone 6/10, each zone | 144 | 52 finished short, 65 fault guard 4, 19 fault guard 1, 8 unfinished | 42 finished short, 75 fault guard 4: 10 rows go back to a fault (all zone 1, cone 10, trips 16 to 43 min after the loss; 7 of them 16 to 25 min) |

The 42 finished-short sudden-loss rows left are fades whose trip comes 10 to 31 h after the loss (cone 6 rows 10 to 24 h), the ones the review called fair. Margin of the target rows to the limit, tripping zone's largest own climb (5 minute bucket means of the 10 s trace, as the executor's history): noise 0.3 C 1.86 (margin 0.64), 0.6 C 1.92 (0.58), 1.0 C 1.96 (0.54); over all three zones 1.99 / 1.94 / 2.07. All 9 rows end finished short at every noise level. Side effect: 4 of the 24 dropout rows of 12.2 that base ends finished short are faults now (10 -> 6 finished short).

### 12.2 M2: the neighbour choice is tested

`test_c10g4_executor`: four rows where the excluded neighbour is flat and the other sags with the zone, each ends finished short (on/off, monitor-only, no valid reading, faulted), and one row where the tripping zone is itself faulted (fault). `rt_active` cannot be tested at this place: `plateau_peers_ok` already refuses the whole trip for a neighbour in ride-through (comment at the function). Each exclusion was negative-tested with `tools/negtest.ps1` (section 12.6).

### 12.3 L1: the 20 minute sum, measured, not built

Variant (scratch build, not in the tree): compare the zone's sum of its last two climbs against the peers' sum (limit 2 x 0.25 below, floor 2 x -3.0) instead of each window. Rows: the 9 target rows, 24 dropout rows (`ownerkiln3` cone 10, one thermocouple dropout of 30 s or 120 s on each zone at 14.0, 15.0, 16.0 and 16.5 h, sensors on), the 96 slide rows, the 144 sudden-loss rows.

| Rows | new | variant |
|---|---|---|
| 9 target | 9 finished short | 9 finished short |
| 24 dropout | 6 finished short, 18 fault guard 4 | 17 finished short, 7 fault guard 4 (11 of the 18 cured) |
| 96 slide | 0 changed against base | 5 change from fault guard 4 to finished short (all 0.05 C/min, cone 6, from 600 C: `ownerkiln2` zone 0 and 2 with and without sensors, `ownerkiln3` zone 0) |
| 144 sudden loss | 42 finished short | the same 42 |

It cures most dropout rows and changes no sudden-loss row, but it changes 5 slide rows (a real sliding thermocouple would end finished short), so it is not built. ROADMAP row updated.

### 12.4 L2: histories ticked together

`plateau_hist_tick` now runs in its own loop in `profile_executor.c` (active and not faulted zones, before the guard loop), not inside the zone loop: a trip in an early zone on the tick a bucket closes no longer leaves its neighbours' windows one bucket old. Same condition as before (the zone loop skipped inactive and faulted zones too). One loop counter, no new buffer: the executor stack and `.dram0.data` budgets are in section 12.6. No dedicated test (the tick is inside the executor loop); the 128 + 96 + 96 + 216 rows are unchanged.

### 12.5 Harness: `RX_PWR_X` on the preset plants

With `RX_PRESET` set, `RX_PWR_X` was ignored (the preset's heater power is not in the owner parameters it scaled), so the 100, 90, 80 and 70 % rows of `large_3z`, `large_1z` and `small_3z` were the same firing. It now scales each zone's `heater_power_w` of the preset (default behaviour unchanged: the line only acts when both variables are set). The per-zone weak-element switches (`RX_WEAK_FRAC`, `RX_WEAK_LOSS`, `RX_FAULT=weak`) act on the plant after the preset is chosen and were never ignored; `RX_CTOT_X` is still ignored with a preset (thermal mass; not changed). Preset rows of the width set (72), before and after:

| | before (old harness) | after |
|---|---|---|
| distinct firings | 18 (each 4 times) | 72 |
| verdicts | 36 finished, 12 finished short, 12 fault guard 1, 8 fault guard 3, 4 unfinished | 24 finished, 5 finished short, 29 fault guard 1, 8 fault guard 3, 1 fault guard 4, 5 unfinished |

Base and new agree on all 72 rows. Corrected width matrix (216, new = base): finished 55, finished short 51, fault guard 1 86, fault guard 3 12, fault guard 4 1, unfinished at the cap 11. The 144 non-preset rows are unchanged from section 11.2 (31 / 46 / 57 / 4 / 0 / 6). The preset rows were not rerun on the firmware before C10G4, so the number of preset rows C10G4 itself changes is not known; the two changed rows of section 11.2 are `ownerkiln3` rows and stand.

### 12.6 Tests and budgets

See the commit messages and the final report of the fix; negative tests, host tests of the touched files, the target build, `.dram0.data` and the executor stack check were run on the commit that carries this section.

### 12.7 Not done

L3 (the neighbours' mean can hide one bad neighbour): nothing, as decided. No kiln run. L1 not built. `RX_CTOT_X` with a preset not changed. Cone 6 sudden losses 15 to 25 min before a trip were not found in this grid (the cone 6 rows that trip do so after 10 h or more); the review's own 8 rows are covered by the cone 10 rows above.
