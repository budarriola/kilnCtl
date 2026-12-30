# PAUSEG4: a pause during a firing trips guard 4 ten minutes after the resume

Host simulation only (`sim_realexec`, the real executor); nothing here is verified on a kiln or on the target build. Base: origin/dev `673dfe098`.
Data, runner and patches: `docs/sim/data/pauseg4/` (`pg_run.py`, `pg_summary.py`, `mk_gains.sh`, `pauseg4_harness.patch.txt`, `pauseg4_proto.patch.txt`, the CSVs).

## Answer

True on the shipped code, for any pause long enough to cool the kiln by more than the slack it has below its setpoint (a few C to tens of C, so 2 to 5 minutes at 1050 C and above on a cone 6 firing; 15 minutes from 900 C on a cone 04 firing). The trip is always guard 4, always 10.0 minutes after the resume, and the harness is not the cause. The smallest fix is a bounded recovery allowance inside guard 4 that starts at the resume (below).

## Is the harness the cause?

`sim_realexec` runs one real executor iteration per simulated second, so a pause is simply a paused executor and a plant that cools with the relays off; the Pico model and the S2 floor already treat PAUSED as a live run (`sim_realexec.c` S2 floor block). I added two switches (`RX_PAUSE_AT_C` / `RX_PAUSE_HOLD`, `RX_PAUSE_S`) that call exactly `profile_executor_pause()` and `profile_executor_resume()`. Those are the only calls the three front ends make: the HTTP handlers (`dashboard_exec_http.c:896`, `:906`) and the LCD button (`ui_page_home_actions.c:410`) call them with nothing else around them, and the UART path calls the same pair. Read, not measured: the web page and LCD only differ in what they do before the call. The unchanged harness self-check still passes with the switches in the build and off.

## What the code does at pause and resume (read, with the measured setpoints)

| Item | Behaviour | Where |
|---|---|---|
| Setpoint during the pause | frozen: the executor does not tick, `target_c` is untouched; measured: setpoint at the pause equals the setpoint at the resume in every row | `profile_executor_status.c:366`, `:448` |
| Setpoint after the resume | still the frozen value, not stepped back to the kiln's temperature; ramp lock holds it while a zone lags | `profile_executor_status.c:448` |
| Relays, K4 | pause forces all relays off and releases K4; resume re-asks | `profile_executor_status.c:366` |
| PID | bumpless: each zone restarts at its feedforward duty | `profile_executor_status.c:448` |
| Guards on resume | `thermal_guard_restart_windows()` clears the windows but keeps the "settled" latch and any trip | `thermal_guard.c:261`, `profile_executor_status.c:539` |
| Plan time | segment clock stops during the pause (no time shift) | `profile_executor_status.c:448` |
| Hold clock | re-armed (peakfix part H, B2) | `profile_executor_status.c:448` |

No pause or resume case appears in `docs/SAFETY_CASE.md` or the guard test tables, so the intended behaviour is only what the resume comments say: "the guards stay fully armed (same thresholds)". The intent (AUDIT_CONTROL_EXECUTOR MED-1 comment) was a clean window restart, not a fall relative to a frozen setpoint.

## Why guard 4 trips and does not see the climb back

1. The zone sits close to the below-band edge before the pause (ramp lag 23 to 36 C against the 25 C band). A pause of a few minutes pushes it outside; the setpoint is frozen, so the error is 40 to 60 C.
2. The existing below-band relief (g4below) is decided only on the tick a zone *leaves* the band while it was in band and at its rail (`thermal_guard.c:1458`). The resume resets `drift_in_band` and `g4b_prev_rail` to false (`thermal_guard.c:276`, `:280`), so a zone that is already outside at the first tick never gets the relief. The drift clock starts on the first tick and trips at 600 s. That is the 10.0 minutes.
3. Even with the relief, a period is only credited if the zone rises 6 C in 600 s (`thermal_guard.c:64`, `:1590`), which a kiln near its power limit cannot do while climbing back (measured 3.4 C in 560 s, about 0.4 C/min, in the one-zone cone 6 hold).
4. In a frozen hold the executor sets `g4_no_relief` (`thermal_guard.c:1569`), which refuses the relief outright (the hold-timer-bound design of g4below; read from the header comment, and the trace of a one-zone hold shows the relief flag set with the period clock stuck at 0).
5. Guard 1 relief, follow (`g4follow`) and the climbing relief do not apply: they act on a zone that stalls at its rail with current, not on one that was stopped by the operator. Guard 4's heat-off branch (g4cool) is for zones above the band.

## Measured: production code, pause with heat off, cone 6 profile (15), 3-zone ownerkiln2 with model and sensors

Rows are the pause start, columns the pause length. `G4@10` = guard 4 trip 10.0 min after the resume, `ok` = finished.

| Pause at | 1 min | 2 min | 5 min | 15 min | 60 min |
|---|---|---|---|---|---|
| 200 C | ok | ok | ok | ok | ok |
| 600 C | ok | ok | ok | ok | G4@10 |
| 900 C | ok | ok | ok | G4@10 | G4@10 |
| 1050 C | ok | ok | G4@10 | G4@10 | G4@10 |
| 1150 C | ok | G4@10 | G4@10 | G4@10 | G4@10 |

Cone 04 profile (14), same plant: 200 C ok everywhere; 600 C only 60 min; 900, 1000 C and the peak hold fault at 15 and 60 min and are ok at 1, 2, 5 min.

Counts (paused rows that faulted; every fault is guard 4 at +10.0 min unless noted):

| Plant / profile | paused rows | production | with fix |
|---|---|---|---|
| ownerkiln2 3 zones, model, sensors, cone 6 | 25 | 10 | 0 |
| ownerkiln2 3 zones, no stored model, cone 6 | 25 | 6 | 0 |
| ownerkiln2 1 zone, model, cone 6 | 30 | 15 | 3 (hold at the kiln's limit) |
| `size_6h_3z` (large), cone 6 | 30 | 2 | 0 |
| ownerkiln2 3 zones, with and without sensors, cone 04 | 25 + 25 | 7 + 7 | 1 + 1 (60 min in the hold) |
| ownerkiln2 1 zone, model with and without sensors, cone 04 | 25 + 25 | 7 + 7 | 1 + 1 |
| ownerkiln2 1 zone, no model, cone 04 | 25 | 8 | 1 |
| `size_6h_3z`, cone 04 | 25 | 3 | 0 |

Ramps (cone 04 shape at 60, 150, 300 C/h, ownerkiln2 3 zones, pauses at 600, 900 C and in the hold, 2, 5, 15 min): production 6 of 27 faulted (hold 5 and 15 min at 60 C/h; hold 15 min and 900 C 15 min at 150 and 300 C/h; the 900 C ones end 7.6 to 7.9 cones short, the hold ones 0.6 to 1.0), fix 0 of 27.

Fall and recovery (production, 3 zones, cone 6, pause at 900 C): 1, 2, 5 min fall 2, 5, 15 C and the kiln is back at its pre-pause reading after 138, 258, 501 s (about 1.7 times the pause), never inside the 25 C band in that time. At 1150 C a 1 min pause (fall 4 C) needs 17848 s to regain the pre-pause reading: the plant is at its limit there. Cone 04 pauses of 60 min fall 150 to 190 C and need 3900 to 6000 s to come back.

The kiln's own limit matters: ownerkiln2 reads at most 1183 to 1186 C at cone 6 (plan peak 1212.8), so a hold there is already a weak-kiln finish. `small` (`size_90min_3z`) did not finish cone 6 in 24 h even without a pause, so it has no rows. The no-sensor 3-zone cone 6 row faults without any pause (guard 1), so no pause rows from it are quoted. Pause rows from the no-model one-zone cone 6 plant are not quoted either (its no-pause row faults).

## The fix tested in scratch

Two parts, both in `thermal_guard` and the resume (patch `pauseg4_proto.patch.txt`, behind an environment switch only for the study; production behaviour is the default and the harness self-check is unchanged):

1. `thermal_guard_restart_windows()` (`thermal_guard.c:261`): after a resume treat the zone as having left the band at its rail with a reading that had not fallen (`drift_in_band = true`, `g4b_prev_rail = true`, i.e. do not clear them at `:276`, `:280`), so the g4below relief decides on current evidence and the sensor proof instead of on a band-exit tick that never happens.
2. A recovery allowance per zone, set in `profile_executor_resume()` next to `thermal_guard_restart_windows()` (`profile_executor_status.c:539`): `g4r_left_s` (3600 s here) and `g4r_ref_c` (the zone's pre-pause reading minus 3 C), two floats in `thermal_guard_state_t`. While the allowance is on and the zone is below that reference and below the setpoint, guard 4 ignores `g4_no_relief` (`thermal_guard.c:1569`) and needs a rise of 2 C per 600 s instead of 6 C (`thermal_guard.c:1590`). It ends when the zone reaches the reference, enters the band, or the time runs out. Everything else (rail every tick, relay not held off, `judged && !cur` refuses the relief, drift clock) is unchanged, so a zone that is not climbing at its rail with current trips at 600 s as before.

Bit 1 alone (part 1, earlier build): cone 6 3 zones 10 to 2 faults, 1 zone 15 to 7; the rest are the near-limit and frozen-hold cases that part 2 handles (`fix_bit1only_cone6.csv`).

## Measured effect of the fix

- False faults in the matrix: cone 6 3 zones 0 of 25 (was 10), cone 04 3 zones 1 of 25 (was 7); the remaining one is a 60 min pause in the hold, which hits the 3600 s cap at +70 min (recovery of that fall needs about 5000 to 6000 s: the cap must be longer).
- Cone and time of finished rows (cone 04, own 3 zones): change in cone at most 0.01 against the no-pause firing, extra time beyond the pause up to 97 min (the climb back). One zone: 0.19. `size_6h_3z` cone 04: 0.17.
- Cone 6 at 1150 C and above, pauses of 5 min or more: the firing now ends with "finished short, plateau end" (no fault) at about -3.0 to -3.4 cones (own 3 zones and 1 zone). That is the existing finish-short rule acting on a kiln that is at its power limit and cannot get back; before the fix the same rows were guard 4 faults 10 minutes after the resume. A 5 minute pause at 1150 C costs 3 cones on this plant; this is outside the plus or minus 0.35 target and the fix does not change that, it only avoids the fault.
- `size_6h_3z` cone 6 rows that did finish without the fix already carry +0.8 to +1.2 cones over-fire after a pause (identical rows with and without the fix; not caused by it, not investigated).

### Real faults after a resume (cone 04, 3 zones and 1 zone, pause 2, 5, 15 min, fault injected at the pause; 108 rows, production against fix)

| Fault | Result, both builds | Differences |
|---|---|---|
| Dead element, with sensor | guard 4 +10.0 min (900 C, hold); +34 min at 1050 C 2 min; guard 1 +15 min (hold 2 min) | none |
| Thermocouple detached or pulled to ambient | guard 4 +10.0 min in every row where the pause happened | none |
| Welded relay | 3-zone: finishes (guard 4 does not see it in either build); 1-zone: guard 3 at +112 to +130 min | 3 zones hold 15 min: production G4@+10 (the pause artifact), fix finishes like the other weld rows |
| Dead element, no sensor | guard 4 +10 min / guard 1 +30 min | 3 zones 900 C 15 min: production G4@+10, fix finishes (the documented no-sensor residual, as without a pause) |

The delay for a real fault with sensor evidence or a flat reading is the same as now (+10.0 min). The only rows that differ are three where the production trip came from the pause artifact, not from the fault.

## Interrupted firing resumed after a power cut

Read, not measured. A restart is a new run: `profile_executor_run()` plans the warm start (`profile_executor_start.c:389`, applied at `profile_executor_run.c:1580`), entering the plan at the kiln's temperature (`entry_target_c = current_c`), with fresh guard windows and fresh run flags; the setpoint starts at the reading, so guard 4 sees no excursion. The harness row (`RX_START_C` at 400 to 1050 C) was not a valid test: it does not warm start and trips guard 4 at about 610 s on the first segment (that is the harness, not the firmware). `docs/sim/G4FOLLOW_STUDY.md` already records that the harness has no resume row. The documented consequence of a warm start is the loss of the ride-through and weak-zone latches, not guard 4.

## Recommendation

Implement the two-part change above in `thermal_guard.c` (`:261` and the guard 4 block at `:1417`, `:1569`, `:1590`), `thermal_guard.h` (two floats beside `g4c_grace`) and `profile_executor_status.c:539`, with the allowance cap raised (3 h, for example; the 3600 s tested cap is too short for 60 min pauses) and the 2 C per 600 s rise as a named constant. Add unit tests in `test_thermal_guard.c` (a resume outside the band with and without current evidence, the cap, an exit at the reference) and negative-test them with `tools/negtest.ps1`.

Alternative not tested: step the setpoint back to the kiln's temperature at the resume and ramp at the plan's rate. It needs a new executor state for dwell segments, moves the plan clock and heat-work accounting, and does not remove the need for the guard to know a resume happened; it is larger than the guard change.

## Risks

- A weak or dead element without a per-zone sensor now finishes short after a resume instead of faulting at +10 min if its reading climbs 2 C in 10 min from a neighbour's heat: that is the same documented no-sensor behaviour as in a firing without a pause.
- The 2 C per 600 s rise is smaller than the 6 C used elsewhere; a very slow plant could stay in the allowance up to the cap; the cap bounds it.
- Over- and under-fire after a long pause at the kiln's limit (cone 6, 1150 C and above) is unchanged by the fix and needs a separate decision: finish short at -3 cones, or advise against pausing near the peak.
- The tube lag (sensor lag) is in the plants; a real tube kiln may fall and climb differently.

## Not measured

Target build, the HTTP/LCD/UART pause path itself (only the shared function), a kiln, power-cut warm start with guards, a pause with the heat off but the fault arising during a long pause, pause lengths over 60 min and the allowance cap above 3600 s, other brackets of ownerkiln2 (only `nom`), the sim `small` preset, both mid-run `Stop` after a pause, and the effect on the end rules of the fix at cone 10. Sensor-less cone 6 rows (the baseline faults).

# PAUSEFIX: what was built (2026-12-26, host simulation only)

Commits: see the PAUSEFIX commits on the worktree branch (`C:\wt\pausefix_*`). Harness and runner: `docs/sim/data/pauseg4/` (`pg_run.py` now takes `--durs`, `--levels`, `--prof 14|15|16`; the pause switches are committed in `sim_realexec.c`, the B prototype stays a patch file).

## Design comparison (same harness, base origin/dev `aceedec24`)

Matrix: ownerkiln2 3 zones (model + sensors, model without current sensors, no model), ownerkiln2 1 zone (same three), `size_6h_3z` 3 zones and 1 zone; cone 04 (profile 14), cone 6 (15), cone 10 (16); pauses of 1, 2, 5, 15, 60 and 180 min at 200, 600, 900, 1050 and 1150 C (cone 04: 1000 C; cone 10: 600, 900, 1100, 1250 C) and in the hold. 768 paused rows per design. Production = unchanged code, A = built, B = the study prototype with its allowance cap raised to 3 h.

Paused rows that faulted, and rows whose cone differs from the same firing without the pause by more than 0.35 (only where that firing reaches its cone; the table shows the middle zone, the bottom zone for one-zone plants):

| Profile | Plant | paused rows | no-pause firing | faults prod | faults A | faults B | cone off >0.35: prod | A | B | worst A (cone) |
|---|---|---|---|---|---|---|---|---|---|---|
| cone 04 | ownerkiln2 3 zones, model, sensors | 30 | reaches cone +0.02 | 11 | 0 | 1 | 0 | 0 | 0 | +0.01 |
| cone 04 | ownerkiln2 3 zones, model, no current sensors | 30 | reaches cone +0.02 | 11 | 0 | 1 | 0 | 0 | 0 | +0.01 |
| cone 04 | ownerkiln2 3 zones, no model | 30 | reaches cone -0.10 | 12 | 0 | 1 | 0 | 0 | 0 | +0.27 |
| cone 04 | ownerkiln2 1 zone, model, sensor | 30 | finishes short -0.62 (cone rows not comparable) | 11 | 0 | 0 | 0 | 0 | 0 | +0.00 |
| cone 04 | ownerkiln2 1 zone, model, no sensor | 30 | finishes short -0.62 (cone rows not comparable) | 11 | 0 | 0 | 0 | 0 | 0 | +0.00 |
| cone 04 | ownerkiln2 1 zone, no model | 30 | reaches cone -0.04 | 13 | 0 | 1 | 0 | 0 | 0 | -0.07 |
| cone 04 | size_6h_3z (large) 3 zones | 30 | reaches cone +0.06 | 7 | 0 | 0 | 0 | 0 | 0 | -0.22 |
| cone 04 | size_6h_3z, 1 zone | 30 | finishes short -18.66 (cone rows not comparable) | 10 | 10 | 10 | 0 | 0 | 0 | +0.00 |
| cone 6 | ownerkiln2 3 zones, model, sensors | 36 | reaches cone +0.11 | 14 | 0 | 0 | 0 | 0 | 3 | -0.05 |
| cone 6 | ownerkiln2 3 zones, model, no current sensors | 36 | faults without a pause (rows not comparable) | 36 | 36 | 33 | 0 | 0 | 0 | +0.00 |
| cone 6 | ownerkiln2 3 zones, no model | 36 | reaches cone +0.06 | 10 | 0 | 0 | 5 | 2 | 5 | +1.67 |
| cone 6 | ownerkiln2 1 zone, model, sensor | 36 | reaches cone -0.08 | 20 | 0 | 3 | 0 | 0 | 5 | +0.32 |
| cone 6 | ownerkiln2 1 zone, model, no sensor | 36 | faults without a pause (rows not comparable) | 36 | 30 | 30 | 0 | 0 | 0 | +0.00 |
| cone 6 | ownerkiln2 1 zone, no model | 36 | faults without a pause (rows not comparable) | 26 | 17 | 21 | 0 | 0 | 0 | +0.00 |
| cone 6 | size_6h_3z (large) 3 zones | 36 | reaches cone +0.05 | 5 | 0 | 0 | 13 | 10 | 10 | +1.12 |
| cone 6 | size_6h_3z, 1 zone | 36 | finishes short -47.36 (cone rows not comparable) | 11 | 9 | 10 | 0 | 0 | 0 | +0.00 |
| cone 10 | ownerkiln2 3 zones, model, sensors | 30 | reaches cone +0.19 | 9 | 0 | 0 | 0 | 0 | 0 | +0.00 |
| cone 10 | ownerkiln2 3 zones, model, no current sensors | 30 | faults without a pause (rows not comparable) | 30 | 30 | 30 | 0 | 0 | 0 | +0.00 |
| cone 10 | ownerkiln2 3 zones, no model | 30 | faults without a pause (rows not comparable) | 9 | 0 | 0 | 0 | 0 | 0 | +0.00 |
| cone 10 | ownerkiln2 1 zone, model, sensor | 30 | finishes short -6.07 (cone rows not comparable) | 9 | 1 | 0 | 0 | 0 | 0 | +0.00 |
| cone 10 | ownerkiln2 1 zone, model, no sensor | 30 | faults without a pause (rows not comparable) | 30 | 30 | 30 | 0 | 0 | 0 | +0.00 |
| cone 10 | ownerkiln2 1 zone, no model | 30 | faults without a pause (rows not comparable) | 9 | 0 | 1 | 0 | 0 | 0 | +0.00 |
| cone 10 | size_6h_3z (large) 3 zones | 30 | reaches cone +0.08 | 12 | 0 | 2 | 1 | 2 | 1 | +1.05 |
| cone 10 | size_6h_3z, 1 zone | 30 | finishes short -55.94 (cone rows not comparable) | 2 | 0 | 2 | 0 | 0 | 0 | +0.00 |

Reading the table. A: no paused row of any ownerkiln2 plant that reaches its cone faults, at any level and any pause up to 3 h, and every finished row of those plants is within 0.35 cone of the unpaused firing (largest +0.32 one zone, +0.27 three zones cone 04 without model; the A column counts rows above 0.35 only on the plants named below). B: 1 and 3 zone plants still fault (cone 6 one zone at its limit 3 rows, cone 04 1 row on three plants at 3 h), and cone 6 rows at 1150 C and above end "finished short, plateau end" 2.4 to 3.4 cones low (3 rows on the model plant, 5 on the no-model plant, 5 on the one-zone plant). The rows that are not comparable are firings that fault or finish far short without any pause (no current sensors at cone 6 and 10, one zone without model, `size_6h_3z` on one zone); they stay as they were.

Exceptions in A, all measured: ownerkiln2 3 zones without model, cone 6, 2 rows (+1.67; the 200 C pause of 60 s gives +1.57 in production and in A: the plant is sensitive to any shift); `size_6h_3z` 3 zones cone 6 has 10 rows 0.4 to 1.2 cones over (production 13 rows, B 10 rows) and cone 10 two rows; the same plant already moves by about 1 cone for a 60 s pause at 200 C (ownerkiln2 without model: 1.57 cone for that pause in production and in A), so on those plants the cone is sensitive to any timing change and the 0.35 target is not reachable by any design. One row faults in A and not in B: ownerkiln2 1 zone cone 10, pause at 600 C for 15 min, guard 1 at the very end of the climb (the kiln is at its limit, finishes 6 cones short without a pause); its neighbours (13, 14, 16, 17, 20, 25 min) finish, two of them 4 cones earlier than the unpaused firing. Not investigated beyond the guard 1 and plateau-shape values (`plateau_shape_ok` false at the trip).

## Why A

A reaches goals 1, 2 (apart from the sensitive plants above), 4, 5 and 6, and changes no guard. B keeps guard 4 relaxed for 3 h per zone, still faults 5 rows and ends 3 cones short at 1150 C and above. The decisive difference at 1150 C: the "finished short, plateau end" is not a rule firing wrongly, it is the conversion of a guard 4 (or 1) trip into a finish for a kiln that is flat at its limit (`finish_short_plateau_end`, `profile_executor_relay_io.c`); with the frozen setpoint the trip comes 10 minutes after the resume for a kiln that would have finished, the plateau test passes because the kiln at its limit is flat, and the firing ends. A never produces that trip (the setpoint is where the kiln is), so there is nothing to convert and the rows finish at the unpaused cone (+-0.06). The plateau history is not reset by a resume and was not changed.

Goal 3 is NOT met by A, see below; B meets it. The residual is for the owner.

## What A does (code)

`profile_executor_resume()` sets `s_exec.resume_step` (one bool, with `resume_climb` in `s_exec_state_t`, PSRAM `s_exec`, no new status field). The first RUNNING tick (`exec_resume_step_back()`, `profile_executor.c`) takes this tick's readings: if some driven, valid, not ride-through zone is colder than the setpoint by more than its ramp-lock band, the setpoint becomes the coldest such zone's lock-equivalent reading (a negative trim counts), but never more than 50 C under the hottest driven zone (`EXEC_RESUME_SPREAD_C`, under the Pico's 75 C over-setpoint margin) and never higher than it was. Ramp (heating or cooling): nothing else; the segment goes on from there at its own rate and the ramp lock still holds the setpoint for a zone that cannot follow, so the setpoint stays below the pause value until the old point is passed. Hold: `resume_climb` makes the dwell branch raise the setpoint from there at the segment's ramp rate (the rate of the ramp before the hold, which the start gate already bounds by the stored maximum ramp) and the dwell timer waits meanwhile (the time already held is kept; `exec_hold_heat_tick` and the other hold ends are unchanged, so heat work done before and during the pause counts). A hold with a zero ramp rate climbs at the lowest stored maximum ramp of the driving zones (else 100 C/h) since the review fixes below; a fresh start with rate 0 still jumps. Cooling segment: the setpoint is only ever lowered, to a zone that cooled below the plan; a kiln above the plan is left alone. `profile_executor_run()` clears both flags. `profile_plan_remaining_ex()` adds the climb of a hold whose setpoint is below its target, so the remaining time, the finish clock, the cost estimate and the LCD plan line (all from that one function) include it; a ramp needs nothing because they already start from the present setpoint. Autotune: an operator pause of an autotune run is refused and a safety-paused one is never resumed, so the autotune path is unchanged.

Zones that cooled differently (goal 4): the shared setpoint is the coldest driven zone with a valid reading, floored 50 C under the hottest. The hotter zones sit above the setpoint, their PID commands 0 duty and they coast down to it (measured in `test_pausefix_step_back_ramp_and_short_pause`: the zone 30 C above the new setpoint has duty 0); when the spread exceeds 50 C the coldest zone stays outside its band and holds the ramp lock and guard 4 exactly as today.

## Real faults after a resume (goal 3), 108 rows (cone 04, 3 zones with and without current sensors, 1 zone; dead element, welded relay, thermocouple detached, thermocouple pulled to ambient; pause at 900 C, 1050 C, hold; 2, 5, 15 min; fault injected at the pause)

| Fault (rows) | Design | faulted | by guard | minutes after the resume: min / median / max |
|---|---|---|---|---|
| dead element (27) | production | 22 | G1 x3, G4 x19 | 10.0 / 10.0 / 34.0 |
| dead element (27) | A (built) | 24 | G1 x21, G4 x3 | 15.0 / 32.2 / 249.8 |
| dead element (27) | B (prototype, cap 3 h) | 22 | G1 x4, G4 x18 | 10.0 / 10.0 / 255.0 |
| welded relay (27) | production | 5 | G3 x3, G4 x2 | 10.0 / 112.5 / 129.5 |
| welded relay (27) | A (built) | 3 | G3 x3 | 112.5 / 126.5 / 129.5 |
| welded relay (27) | B (prototype, cap 3 h) | 3 | G3 x3 | 112.5 / 126.5 / 129.5 |
| thermocouple detached (27) | production | 24 | G4 x24 | 10.0 / 10.0 / 10.0 |
| thermocouple detached (27) | A (built) | 24 | G4 x24 | 10.0 / 10.0 / 12.9 |
| thermocouple detached (27) | B (prototype, cap 3 h) | 24 | G4 x24 | 10.0 / 10.0 / 10.0 |
| thermocouple pulled to ambient (27) | production | 24 | G4 x24 | 10.0 / 10.0 / 10.0 |
| thermocouple pulled to ambient (27) | A (built) | 24 | G4 x18, other x6 | 2.0 / 10.0 / 10.0 |
| thermocouple pulled to ambient (27) | B (prototype, cap 3 h) | 24 | G4 x24 | 10.0 / 10.0 / 10.0 |

Row by row (production against A, listing a fault that is later by more than 3 minutes or gone): 24 of 108 differ, all dead-element rows plus the welded-relay rows of the hold 15 min case. Dead element: production guard 4 at +10.0 min in 19 rows (guard 1 at +15 min in 3, none in 5); A guard 1 at +15.0 to +249.8 min in 21 rows (median 32 min) and guard 4 at +16 min in 3 rows. The same dead element in a firing without any pause is tripped by guard 1 2.6 h after it dies (ownerkiln2 3 zones, cone 04, element dead from 900 C: trip at 38456 s), so A restores the behaviour of a firing without a pause; the +10 min of today is the frozen-setpoint artifact that also faults healthy kilns. Welded relay: the rows where production tripped guard 4 at +10 min (3 zones, hold, 15 min: pause artifact) now finish like the other weld rows; guard 3 rows unchanged. Detached thermocouple: all 24 at +10.0 min (one at +12.9). Pulled thermocouple: 18 at +10.0 min, 6 earlier at +2 min by the Pico over-setpoint check (a one-zone kiln whose only thermocouple reads ambient gets setpoint = ambient). Without the 50 C floor the setpoint of a 3-zone kiln was dragged to the pulled zone's ambient reading and the Pico tripped S2 (over setpoint) 2.8 min after the resume while the two healthy zones sat 850 C above it: that is why the floor exists (the unfloored first build, pulled row 900 C / 5 min). A dead element is not a hazard (the firing idles under the ramp lock), but it is later than the "no later than a few minutes" asked for. The smallest addition that would restore +10 min is a per-zone regain watch (a zone at its rail with no current that does not regain its pre-pause reading); it is not built (ROADMAP H).

Ramps (cone 04 shape at 60, 150, 300 C/h, ownerkiln2 3 zones, pauses at 600, 900 C and in the hold, 2, 5, 15 min, plus one-zone cone 6 at 600 and 1050 C): production 8 of 33 paused rows faulted, A 0, B 0.

## Tests

`test_profile_executor_prestart.c` (`test_pausefix_*`, through the real `profile_executor_run`, `_pause`, `_resume` and `executor_task_entry`): ramp with a long pause (stepped back to the coldest zone, continues at its own rate, below the pause setpoint, the hotter zone not heated), short pause (nothing changes), hold (time kept, climb at the ramp rate, timer waits, counts again at the hold), cooling segment (kiln above the plan not lifted, zones that differ, mixed far below and far above never lifted), thermocouple lost in the pause (the zone with a reading decides; both lost: still running, never lifted), pulled thermocouple (the 50 C floor), pause twice during the climb, segment end and a stale climb flag after a resume, a resume that was never ticked does not leak into the next run. Every case checks that the run is still RUNNING and no zone tripped before it asserts the "nothing happens". `test_ui_page_home_graph.c` pins the remaining-time climb. `sim_realexec.c` self-check pins a paused firing (c6h10 paused 1 h at 600 C, 3.7 s): finishes, no trip, cone equal to the unpaused one, 10.850 h (before: guard 4 fault 10 min after the resume).

Negative tests (`tools/negtest.ps1`, nine mutations of the step back, spread floor, never-lift rule, short-pause rule, hold climb, hold timer wait, stale-flag clear and the plan-remaining climb time): all nine caught after two tests were strengthened (the hold timer is now also checked with the arrival gate off, the stale-flag clear after setup).

## Not measured

Target build behaviour and the HTTP/LCD pause path (only the shared functions), a kiln, the web graph code of the packages in flight (`webgraphc`, `cooling`), a zero-rate step peak after a pause (jumps as at a fresh start), the sim `small` preset, pauses combined with a thermocouple fault of a zone that is the coldest.

# PAUSEFIX review fixes (2026-12-26, host simulation only)

Review 2 (`pausefix_review2.md`, tip 1055777a6) found that the 30 s sample below is wrong (the real sample is 1 s); see the section PAUSEFIX round 2 at the end, which replaces the H1 numbers, the margin and the slip table below. Review: `pausefix_review1.md` at tip 632997a4b (H1, M1 to M4, L1, L2). Rows below are from the final code (`pg_run.py --set healthy|slip|faults|main`, data in `docs/sim/data/pauseg4/a_*.csv`, "off" = the same executable with only the step back disabled by `RX_PF_OFF=1`, which clears `resume_step` right after the resume).

## What changed

- H1: a driving zone whose valid reading falls between two paused shared samples (about 30 s apart in this round 1 description; WRONG, see round 2: the sample is every 1 s; the first against the last reading before the pause) by more than 12 C + 12 C/min x the time between them (gap over 180 s: not judged) is marked "fell in the pause". Cleared when the reading is back up by half of the fall, never by time; reset at every pause and start. State: five small file statics in `profile_executor.c` (.bss), nothing in `profile_exec_status_t`. At the resume a marked zone gets no step back and the existing reading-step notice (`ts_step_c`, `tcstep_mark_pause_fall`); other unmarked valid driving zones step back to the coldest unmarked zone; with none the setpoint stays and guard 4 acts as before the package. Design B (any marked zone: no step at all) was run on three zones: it equals "off" in every row (all zones fault at +10 min), so A (leave only the marked zone out) is better or equal in every row and stays.
- M1: released weak zones are skipped. Zones in ride-through (which includes follow and g4follow, `rt_active`) were already skipped; both have tests.
- M2: a blocking relay/IO segment that follows a heating segment remembers the setpoint, climbs back to it at the last ramp rate (fallback as M3) and holds its timer meanwhile; after a cooling segment nothing is climbed.
- M3: climb rate of a hold without a ramp rate = lowest stored maximum ramp of the driving zones, else `EXEC_RESUME_FALLBACK_RATE_C_PER_HR` 100 C/h (no such named constant existed). The remaining-time estimate (`profile_plan_remaining.h`) still assumes no climb for a rate-0 hold (it underestimates by a few minutes).
- M4: the too-hot reset (`ramp_assist_dwell_too_hot_tick`) does not run while the climb is active.
- L1: the step stays pending until a driving zone had a valid reading. L2: a monitor-only zone's valid reading counts for the hottest-reading limit only.

## Margin of the fall test

Largest fall of any reading between two 30 s paused samples (heater switching step included): 7.6 C (`size_90min_3z`, cone 04, pause at 1050 C), 5.5 C (large), 3.2 C (ownerkiln3), 2.7 C (ownerkiln2) against 18 C allowed, so the worst healthy case uses 42 percent; the 12 C/min stays. (Round 2: this 30 s measure is not the executor's test; with the real 1 s sampling and the 30 to 60 s old reference the worst is 2.9 C of 12 C, see round 2.) (`size_90min_3z` cone 6 and `size_20min_1z` do not finish, so they have no pause rows.)

## Slip table

Pause 5 min at 900 C, a permanent offset injected at the pause (`RX_FAULT=tcstep`), true peak = highest node temperature, cone = offset of the true heat work at the end. G4 +10.0 min = guard 4 10 minutes after the resume. Three-zone slips are on the top zone (independent thermocouple).


One zone, independent safety thermocouple, cone 04:

| Slip | With the fix | Off (no step back) | Same slip, no pause |
|---|---|---|---|
| -5 C | finished, true peak 1048.0 C, cone -0.30 | finished, true peak 1038.0 C, cone -0.54 | finished, true peak 1038.0 C, cone -0.45 |
| -8 C | finished, true peak 1051.0 C, cone -0.20 | G4 +10.0 min | finished, true peak 1051.0 C, cone -0.15 |
| -10 C | finished, true peak 1043.0 C, cone -0.25 | G4 +10.0 min | finished, true peak 1043.0 C, cone -0.28 |
| -12 C | finished, true peak 1045.0 C, cone -0.18 | G4 +10.0 min | finished, true peak 1055.0 C, cone -0.02 |
| -15 C | G4 +10.0 min | G4 +10.0 min | finished, true peak 1048.0 C, cone -0.08 |
| -20 C | G4 +10.0 min | G4 +10.0 min | finished, true peak 1053.0 C, cone +0.19 |
| -30 C | G4 +10.0 min | G4 +10.0 min | G4 (8.1 h) |
| -40 C | G4 +10.0 min | G4 +10.0 min | G4 (8.1 h) |
| -60 C | G4 +10.0 min | G4 +10.0 min | G4 (8.1 h) |
| -100 C | G4 +10.0 min | G4 +10.0 min | G4 (8.1 h) |
| -150 C | G4 +10.0 min | G4 +10.0 min | G4 (8.1 h) |

One zone, independent safety thermocouple, cone 6:

| Slip | With the fix | Off (no step back) | Same slip, no pause |
|---|---|---|---|
| -5 C | finished, true peak 1184.0 C, cone -0.17 | finished, true peak 1184.0 C, cone -0.09 | finished, true peak 1184.0 C, cone -0.12 |
| -8 C | finished, true peak 1183.0 C, cone -0.24 | finished, true peak 1185.0 C, cone -0.04 | finished, true peak 1186.0 C, cone +0.10 |
| -10 C | finished, true peak 1183.0 C, cone -0.26 | G4 +10.0 min | finished, true peak 1185.0 C, cone -0.07 |
| -12 C | finished, true peak 1183.0 C, cone -0.26 | G4 +10.0 min | finished, true peak 1185.0 C, cone -0.08 |
| -15 C | G4 +10.0 min | G4 +10.0 min | finished, true peak 1185.0 C, cone -0.07 |
| -20 C | G4 +10.0 min | G4 +10.0 min | finished, true peak 1185.0 C, cone -0.06 |
| -30 C | G4 +10.0 min | G4 +10.0 min | G1 (6.2 h) |
| -40 C | G4 +10.0 min | G4 +10.0 min | G1 (6.2 h) |
| -60 C | G4 +10.0 min | G4 +10.0 min | G1 (6.2 h) |
| -100 C | G4 +10.0 min | G4 +10.0 min | G1 (6.2 h) |
| -150 C | G4 +10.0 min | G4 +10.0 min | G1 (6.2 h) |

One zone, safety thermocouple follows the zone, cone 04:

| Slip | With the fix | Off (no step back) | Same slip, no pause |
|---|---|---|---|
| -5 C | finished, true peak 1048.0 C, cone -0.30 | finished, true peak 1038.0 C, cone -0.54 | finished, true peak 1038.0 C, cone -0.45 |
| -8 C | finished, true peak 1051.0 C, cone -0.20 | G4 +10.0 min | finished, true peak 1051.0 C, cone -0.15 |
| -10 C | finished, true peak 1043.0 C, cone -0.25 | G4 +10.0 min | finished, true peak 1043.0 C, cone -0.28 |
| -12 C | finished, true peak 1045.0 C, cone -0.18 | G4 +10.0 min | finished, true peak 1055.0 C, cone -0.02 |
| -15 C | G4 +10.0 min | G4 +10.0 min | finished, true peak 1048.0 C, cone -0.08 |
| -20 C | G4 +10.0 min | G4 +10.0 min | finished, true peak 1053.0 C, cone +0.19 |
| -30 C | G4 +10.0 min | G4 +10.0 min | G4 (8.1 h) |
| -40 C | G4 +10.0 min | G4 +10.0 min | G4 (8.1 h) |
| -60 C | G4 +10.0 min | G4 +10.0 min | G4 (8.1 h) |
| -100 C | G4 +10.0 min | G4 +10.0 min | G4 (8.1 h) |
| -150 C | G4 +10.0 min | G4 +10.0 min | G4 (8.1 h) |

One zone, safety thermocouple follows the zone, cone 6:

| Slip | With the fix | Off (no step back) | Same slip, no pause |
|---|---|---|---|
| -5 C | finished, true peak 1184.0 C, cone -0.17 | finished, true peak 1184.0 C, cone -0.09 | finished, true peak 1184.0 C, cone -0.12 |
| -8 C | finished, true peak 1183.0 C, cone -0.24 | finished, true peak 1185.0 C, cone -0.04 | finished, true peak 1186.0 C, cone +0.10 |
| -10 C | finished, true peak 1183.0 C, cone -0.26 | G4 +10.0 min | finished, true peak 1185.0 C, cone -0.07 |
| -12 C | finished, true peak 1183.0 C, cone -0.26 | G4 +10.0 min | finished, true peak 1185.0 C, cone -0.08 |
| -15 C | G4 +10.0 min | G4 +10.0 min | finished, true peak 1185.0 C, cone -0.07 |
| -20 C | G4 +10.0 min | G4 +10.0 min | finished, true peak 1185.0 C, cone -0.06 |
| -30 C | G4 +10.0 min | G4 +10.0 min | G1 (6.2 h) |
| -40 C | G4 +10.0 min | G4 +10.0 min | G1 (6.2 h) |
| -60 C | G4 +10.0 min | G4 +10.0 min | G1 (6.2 h) |
| -100 C | G4 +10.0 min | G4 +10.0 min | G1 (6.2 h) |
| -150 C | G4 +10.0 min | G4 +10.0 min | G1 (6.2 h) |

Three zones, slip on the top zone, cone 04:

| Slip | With the fix | Off (no step back) | Design B (3 zones) | Same slip, no pause |
|---|---|---|---|---|
| -5 C | finished, true peak 1055.0 C, cone +0.04/+0.12/+0.10 | finished, true peak 1056.0 C, cone +0.04/+0.13/+0.10 | not run | finished, true peak 1057.0 C, cone +0.04/+0.13/+0.09 |
| -8 C | finished, true peak 1053.0 C, cone +0.26/+0.32/+0.31 | G4 +10.0 min | not run | finished, true peak 1054.0 C, cone +0.11/+0.18/+0.16 |
| -10 C | finished, true peak 1045.0 C, cone -0.06/+0.02/+0.03 | G4 +10.0 min | not run | finished, true peak 1048.0 C, cone +0.02/+0.10/+0.09 |
| -12 C | finished, true peak 944.0 C, cone -4.85/-4.68/-4.56 | G4 +10.0 min | not run | finished, true peak 1031.0 C, cone -0.17/-0.07/-0.06 |
| -15 C | G4 +110.5 min | G4 +10.0 min | G4 +10.0 min | G4 (11.3 h) |
| -20 C | G4 +157.2 min | G4 +10.0 min | G4 +10.0 min | G4 (8.2 h) |
| -30 C | G4 +25.8 min | G4 +10.0 min | G4 +10.0 min | G4 (8.2 h) |
| -40 C | G4 +10.0 min | G4 +10.0 min | G4 +10.0 min | G1 (8.1 h) |
| -60 C | G4 +10.0 min | G4 +10.0 min | G4 +10.0 min | G1 (8.1 h) |
| -100 C | G4 +10.0 min | G4 +10.0 min | G4 +10.0 min | finished, true peak 1054.0 C, cone -0.07/+0.02/-0.04 |
| -150 C | G4 +10.0 min | G4 +10.0 min | G4 +10.0 min | finished, true peak 1054.0 C, cone -0.07/+0.02/-0.04 |

Three zones, slip on the top zone, cone 6:

| Slip | With the fix | Off (no step back) | Design B (3 zones) | Same slip, no pause |
|---|---|---|---|---|
| -5 C | finished, true peak 1184.0 C, cone -0.12/+0.05/-0.12 | finished, true peak 1181.0 C, cone -0.11/+0.06/-0.11 | not run | finished, true peak 1178.0 C, cone -0.11/+0.06/-0.10 |
| -8 C | finished, true peak 1184.0 C, cone -0.12/+0.05/-0.12 | G4 +10.0 min | not run | finished, true peak 1183.0 C, cone -0.12/+0.06/-0.12 |
| -10 C | G4 +306.0 min | G4 +10.0 min | not run | finished, true peak 1101.0 C, cone -4.68/-4.51/-4.59 |
| -12 C | G4 +340.8 min | G4 +10.0 min | not run | finished, true peak 1101.0 C, cone -6.47/-6.28/-6.38 |
| -15 C | G4 +414.8 min | G4 +10.0 min | G4 +10.0 min | G4 (11.0 h) |
| -20 C | finished, true peak 1119.0 C, cone -5.54/-5.36/-5.47 | G4 +10.0 min | G4 +10.0 min | G1 (6.3 h) |
| -30 C | G4 +24.8 min | G4 +10.0 min | G4 +10.0 min | G1 (6.3 h) |
| -40 C | G4 +10.0 min | G4 +10.0 min | G4 +10.0 min | G1 (6.3 h) |
| -60 C | G4 +10.0 min | G4 +10.0 min | G4 +10.0 min | G1 (6.3 h) |
| -100 C | G4 +10.0 min | G4 +10.0 min | G4 +10.0 min | finished, true peak 1186.0 C, cone -0.13/+0.05/-0.13 |
| -150 C | G4 +10.0 min | G4 +10.0 min | G4 +10.0 min | finished, true peak 1186.0 C, cone -0.13/+0.05/-0.13 |

Reading (round 1, instant slips only; slips spread over 10 s or more were NOT caught at that tip, see round 2). One zone: every instant slip of -15 C or more faults at guard 4 at +10 min, with an independent and with a following safety thermocouple, in cone 04 and 6, as before the package (off); the unpaused slip faults hours later or not at all, so the pause makes detection earlier. Slips of -12 C and less stay hidden and finish within the unpaused spread (worst over-fire one zone +0.10 cone). Three zones: slips of -40 C or more fault at +10 min (as off); -15 to -30 C fault later (+26 to +415 min, cone 04 and 6) or finish short, never over-fired; hidden slips -8 and -10 C finish, worst +0.32 cone (-8 C, cone 04; same slip without a pause +0.18), inside the 0.35 limit. Worst remaining over-fire in the safety case (one zone, independent thermocouple): +0.10 cone, 0 C of true overshoot beyond the no-pause row. Not good: three zones, cone 04, -12 C finishes 4.6 cones short (true peak 944 C, plateau end) and cone 6 -10 and -12 C fault at guard 4 after 5 to 6 h; both are under-fires, off faults at +10 min in the same rows, no pause finishes. Previous finding (+1.1 to +5.2 cone on one zone, review H1) does not occur.

## Healthy matrix (final code, 260 paused rows)

Plants ownerkiln2 and ownerkiln3 (3 and 1 zone), `size_6h_3z` (3 and 1 zone), `size_90min_3z` (cone 04 only), cone 04 and 6, pauses 60 s, 5 min, 15 min, 1 h, 3 h at 600, 900, 1050 C and in the hold. No Pico trip, no guard 4 fault. Rows that break "no fault, no Pico S2, at most +0.35 cone against no pause":
- guard 1 faults with a pause that the same firing without a pause also has or that "off" has too: ownerkiln3 1 zone cone 6 (the unpaused firing faults at guard 1) 7 rows; `size_6h_3z` 1 zone cone 04 and 6, pause at 600 C (the unpaused firing finishes 18 to 47 cones short, a fixture, off faults at guard 1 too): 9 rows.
- cone over the unpaused firing by more than 0.35: `size_6h_3z` 3 zones cone 6, 9 rows (+0.36 to +1.17); the same plant has +0.8 to +1.1 in the off matrix (1050 C/60 s, hold/60 s, hold/300 s), the known sensitivity of that plant to any timing change.
- `size_90min_3z` cone 04: 4 rows (900 C 3 h; 1050 C 1 h and 3 h; hold 3 h) do not end within the 24 h simulation cap because the pause adds its length; at the cap the cone is -0.2 to -0.5.
- rows whose pause level is never reached (1050 C on cone 04 one-zone plants, hold on cone 6 where the unpaused firing is a different shape, all levels of `size_6h_3z` 1 zone): not a result.

## Faults after a resume

Cone 04 and 6, 108 rows each (`a_faults_*`): outcomes equal "off" except that a dead element is found by guard 1 as in a firing without a pause; welded relay finishes or guard 3 as off; pulled and detached thermocouple at guard 4, with the trip times shown in the CSV.

## Main matrix regenerated (design A, final code)

`a_main_cone04.csv`, `a_main_cone6.csv`, `a_main_cone10.csv` (`pg_run.py --set main`, 9 plants, pauses 1, 2, 5, 15, 60, 180 min at 200 to 1150 C and in the hold) and `a_ramps.csv`: 1056 paused rows, 217 faulted (cone 04 10, cone 6 106, cone 10 101; most of the cone 6 and 10 faults are plants whose unpaused firing also faults or finishes far short, not split per row here), none at guard 4 exactly +10.0 minutes after the resume, no Pico trip; ramps 0 of 36 faulted. Faults after a resume: `a_faults_cone04.csv`, `a_faults_cone6.csv`, with "off" `off_faults_cone04.csv`. Helper scripts `pf_hsum.py`, `pf_slipsum.py`, `pf_mdslip.py` (read the CSVs in a `res/` folder).

## Cone 10, one zone (extra question)

No code change. The text above "one row faults" stands corrected by the review's seed counts (40 seeds each): no pause 0 faults and 1 early end at the plateau point; 900 s with the fix 2 faults and 10 early ends; 900 s off 0 and 0; 60, 300, 600 s (24 each) 0 and 0; 1200 s 0 and 3; 1800 s 0 and 1; 3600 s 1 fault, 0. The mechanism is the plant's power limit and guard 1's 2.25 C per 15 min window across the last segment boundary, not the pause; see `docs/sim/C10G4_STUDY.md`.

# PAUSEFIX round 2 (second review `pausefix_review2.md`, 2026-12-26; host simulation only, not kiln-verified, not target-run)

Review 2 found that the paused sample really arrives every 1 s (`hw_live` is true for the whole firing, so the executor reads every tick), not every 30 s. The round 1 rule compared each sample with the previous one, so it only saw a fall of more than about 12 C inside one second. The text above (the "30 s" sample, 18 C allowed, "58 percent margin", "slips of -15 C and more are caught") describes that wrong picture; the numbers in this section replace it. The harness column `fall30` measures the largest fall over 30 s itself and never showed the 1 s reality; `fallref` (new) is the executor's own test.

## What was built

- **HIGH-1, fall test.** The executor keeps a reference reading per zone that is 30 to 60 s old (two slots, rotated every 30 s; a reference over 180 s old is not judged) and tests every 1 s sample against it: marked when the reading is under the reference by more than 12 C + 12 C/min x the age of the reference (`EXEC_PF_REF_MS`, `EXEC_PF_FALL_C`, `EXEC_PF_FALL_C_PER_MIN`). Slips slower than about 24 to 36 C a minute hide behind the allowance.
- **Lid rules (owner ruling).** (a) Two or more driving zones with a valid reading that ALL fell within 60 s of each other: real cooling, all marks ignored at the resume. (b) One zone: the mark also clears when, with the heat off in the pause, the reading rises by at least 10 C from its low, or by half of the first fall if that is less (a closed kiln's reading comes back, a slipped thermocouple keeps falling); after the resume (heater on) half of the first fall. The first fall grows only for 60 s after the mark (so natural cooling afterwards does not raise the bar, MEDIUM-1).
- **MEDIUM-1.** While a zone is marked the step stays pending for up to 60 s after the resume (`EXEC_PF_WAIT_MS`); the other zones step back meanwhile, the reading-step notice is raised only when that time ends, and a mark that clears inside it lets the zone count again. A dip across the resume tick no longer loses the firing.
- **HIGH-2.** `profile_executor_resume()` no longer clears `resume_climb`; a pause keeps `s_resume_goal_c` while a climb is active and the step never lowers it; the climb belongs to its segment (`s_resume_climb_seg`), a start clears everything, a flag of another segment is dropped by the hold and relay/IO branches.
- **LOW.** A thermocouple offset (calibration) changed during the pause resets that zone's references and mark. The remaining time (`profile_plan_remaining.h`) now includes the climb of a rate-0 hold at the 100 C/h fallback rate; the relay/IO climb is not included (the plan helper does not know the previous segment's rate; a few minutes).
- State: plain `.bss` statics in `profile_executor.c` (about 130 bytes more than round 1), nothing in `profile_exec_status_t`, `.dram0.data` unchanged (134 bytes left, ceiling 25000), `.dram0.bss` headroom 1764 bytes.

## Slip table (`pf_round2.py --set slip2`, `r2_slip2.csv`)

Pause 5 min at 900 C, a permanent offset reached linearly over the slip duration, starting at the pause; 180 rows: one zone with a following safety thermocouple, one zone with an independent one, three zones (top zone slips, independent thermocouple), cone 04 and cone 6, slips -40, -60, -100, -150, -250 C. Entries are the outcome of every row of that duration.

| Slip duration | Rows | Result |
|---|---|---|
| 0, 3, 10, 30, 60 s | 150 | all 150: marked, reading-step notice, guard 4 at +10.0 min after the resume (round 1 at tip 1055777a6 hid -40 C over 10 s and more: +1.13 to +5.2 cone on one zone) |
| 300 s, -150 and -250 C | 36 | marked (0.5 C/s beats 12 C + 12 C/min x 30 to 60 s), guard 4 at +10 min |
| 300 s, -40, -60, -100 C, one zone | 24 | **hidden** (never marked): the firing finishes on the false reading. Worst over-fire: cone 04 -40 C +1.13, -60 C +1.68, -100 C +3.01 cone (true peak 1073, 1093, 1132 C); cone 6 +0.03, -0.15, +0.22 cone (peak 1185 to 1187 C). With an independent safety thermocouple -100 C trips the Pico in the pause (2 of the 24 rows end that way). |
| 300 s, -40, -60, -100 C, three zones | 12 | not marked; the firing ends short by the other guards (guard 1 at +15 min for -40 and -60 C, guard 4 at +10 min for -100 C), never over-fired |

What stays hidden: a slip that is spread over about 2 minutes or more at 24 to 36 C a minute or less, on one zone. That is the same hiding as in a firing without a pause; it is not new. The rise rule cleared none of the 150 caught rows (all of them reached guard 4 at +10 min with the notice).

## Lid table (`--set lid`, `r2_lid.csv`, 216 rows, noise 0.3 and 1.0 C)

A lid: fall of -40, -70, -100 C over 10 or 60 s, recovery to normal over 2, 10 or 30 min (the harness adds the offset to the reading only), pause 5 or 15 min at 900 C, cone 04. Outcomes per 8 rows (2 falls x 2 pauses x 2 noise levels):

| Case | Size | Recovery 2 min | 10 min | 30 min |
|---|---|---|---|---|
| One zone | -40 C | 8 finish | 4 finish, 4 guard 4 | 8 guard 4 |
| One zone | -70 C | 8 finish | 8 finish | 8 guard 4 |
| One zone | -100 C | 6 finish, 2 Pico trip in the pause | 8 finish | 8 guard 4 |
| Three zones, all fall | -40, -70 C | 8 finish | 8 finish | 8 finish |
| Three zones, all fall | -100 C | 2 finish, 6 Pico trip in the pause | 8 finish | 8 finish |
| Three zones, one falls | -40 C | 8 finish | 8 finish | 8 finish |
| Three zones, one falls | -70 C | 8 finish | 8 finish | 4 finish, 4 guard 4 |
| Three zones, one falls | -100 C | 2 finish, 6 Pico trip in the pause | 8 finish | 4 finish, 4 guard 4 |

"Pico trip in the pause": a -100 C fall over 10 s with a 2 minute recovery trips the Pico while the kiln is still paused (before any resume), so it is not caused by the step back and not changed by it. Noise 1.0 C gave the same outcome as 0.3 C in every row.

**Does the rise test separate a lid from a slip on one zone?** Partly, and the answer depends on the recovery speed, not on the size. It separates when the reading comes back faster than the kiln cools: a recovery within 2 minutes always, within 10 minutes for -70 and -100 C (and -40 C with a 5 minute pause). A lid that recovers over 30 minutes (the reading rises less than 10 C net of the cooling during the pause) is the same as a slip for the rule, so a one-zone kiln gets guard 4 at +10 min, as the package does without any rise rule and as before the package. No slip row was cleared by the rise rule (above). On three zones the lid rule makes all-zones lids finish in every row except the Pico trips; a lid on only one of three zones with a slow recovery loses the firing (4 of 8 at -70 and -100 C, 30 min recovery).

## Healthy matrix with the real 1 s sampling (`--set healthy`, `r2_healthy.csv`)

273 rows, the same set as round 1 (`a_healthy.csv`): every row has the same finished/faulted status and the same cone (all three zones within 0.05 cone) as round 1. The exceptions are exactly the round 1 exceptions: 17 `ok3_1z` (cone 6) and `large_1z` (cone 04 and 6) rows that fault at guard 1 with and without a pause (`ok3_1z` unpaused included), and 4 `small_3z` cone 04 rows that end at the 24 h cap because the pause adds its length. No Pico trip, no guard 4 fault. The executor's own margin (`fallref`, `r2_margin.csv`, pause 300 s, 65 rows; round 3: this did not include cone 10 or the one-zone small kiln, see round 3): the largest fall beyond 12 C/min x the age of the reference was **2.9 C** (`size_90min_3z`, cone 04, 1050 C), 0.0 C on every other plant, against 12 C allowed: 24 percent used, 76 percent margin (the round 1 "58 percent" was for the wrong picture).

Two pauses (`--set twice`, 16 rows: ownerkiln2 3 and 1 zone, cone 04 and 6, at 900 C and in the hold, first pause 15 min, second pause 5 s 120 s after the first resume or 120 s 20 min after): all 16 finish, no fault, cones as with one pause. (Round 3 correction: in both three-zone cone 6 hold rows no pause happened at all, and in the one-zone cone 6 hold row with the 120 s second pause the firing ended before the second pause was due, so only 13 rows count; the runner now has a column `p2ran` that says whether the second pause ran.)

## HIGH-2 and the relay/IO probe

Unit tests (`test_pausefix_second_short_pause_in_the_climb`): hold and blocking relay/IO segment, two 5 s pauses 2 min into the climb (never jump to the hold target, the climb continues), a third pause that cools 40 C more (relay/IO: the goal stays at the first pause's setpoint, the climb reaches it). The review's 9 of 12 failing hold rows and the relay/IO probe were NOT repeated in the simulation harness (only the 16 two-pause rows above); the unit tests carry that finding.

## Pause and the PID integral (small_3z cone 10), measured, not built

`size_90min_3z` (`small_3z`) cone 10 ends 4 to 6 cones short or at the 24 h cap after a pause because the resume zeroes the PID integral (`profile_executor_status.c`, bumpless seed), with and without this package. Harness switch `RX_KEEP_I` puts back the integral the pause started with (optionally times exp(-pause / tau) or only for pauses up to a limit). 15 paused rows (600 C, 900 C, hold; 60 s, 5, 15, 60, 180 min):

| Variant | Finished (of 15) | Notes |
|---|---|---|
| Zeroed (now) | 1 | 4 guard 4 faults, 10 at the 24 h cap (4 to 50 cones short) |
| Kept for any pause | 9 | cone -0.34 to -0.32 (unpaused -0.25) in most; 3 guard 4 faults (two at 12 to 14 h, hold 60 s at 44 min), 3 at the cap |
| Kept with tau 600 s | 2 | worse than keeping |
| Kept only up to 5 min | 3 | worse than keeping |

The full healthy matrix with the integral kept for any pause (`r2_healthy_keepintegral.csv`, 273 rows) breaks the owner's rule (no plant worse by more than 0.1 cone): 9 finished rows are worse by more than 0.1 cone, among them `large_3z` cone 6 600 C/5 min and 3 h at +1.1 cone (unpaused +0.01 and -0.18), `own1_model_ct` cone 6 600 C/1 h -0.34 against +0.05, `large_3z` cone 04 600 C/15 min +0.19; 13 rows change status (`ok3_1z` rows flip both ways, noise). **Not built.** The gain on a plant that is already at its limit is real but not clean; the ROADMAP row INTEGRAL holds the follow-up (a decaying or clamped keep tested against `large_3z`).

## Not done / limits

Target build and host tests only; no kiln. The review's 9 of 12 hold rows and the relay/IO probe were not repeated in the harness (unit tests instead). Slips of 24 to 36 C a minute or slower on one zone stay hidden (worst +3.01 cone, cone 04, one zone). MEDIUM-3 (the lead back-off pulling a kiln at its power limit down, review 2 point 1) is another package: rows affected here are the small slips (-9 to -13 C) on three zones with a pause (`a_slip_small.csv`, `off_slip_small.csv`, `designB_slip_3z.csv`), tracked by the ROADMAP row LEADBACK.

# PAUSEFIX round 3 (third review `pausefix_review3.md`, 2026-12-26; host simulation only, not kiln-verified)

Review 3 (tip 931e664c3) found: HIGH-1 every pause forgot the mark (a second pause after the notice, or a pause shortly after a slip that came while running, over-fired a one-zone kiln +0.56 to +3.1 cone), MEDIUM-1 one upward spike cleared the mark for good, MEDIUM-2 the lid rule hid a common drop of all zones (no notice), MEDIUM-3 the stated 76 percent margin did not hold for small fast kilns, LOW the `r2_twice` text and the plan remaining time. Code: `profile_executor.c` (`exec_pausefix_reset`, `exec_pf_check`, `exec_pf_running`, `exec_resume_step_back`), `profile_plan_remaining.h`, `profile_executor_status.c`. Data: `docs/sim/data/pauseg4/r3_*.csv`, runner `pf_round3.py`, harness switches `RX_PAUSE_AFTER_FAULT_S`, `RX_STEP_ZONES`, `RX_STEP_STAG_S`, `RX_STEP_FALLS`, `RX_STEP_SIZES`, `RX_SPIKE_*`, `RX_HSTEP_C`, `RX_DIP_*` (all default off).

## What was built

- **HIGH-1.** A pause keeps the marks; each marked zone's low is set to its reading at the pause (the first fall is what it is from that low), so the slipped reading never becomes the reference of the next pause. Only a start clears the marks (besides the rise rules and an offset edit). The same fall test runs on every running tick (`exec_pf_running`, every tick that is not a pending resume step): a mark made while running changes nothing (no notice, no fault, no control change, no setpoint change); it only decides at a later resume that the zone gets no step back, and it clears by the same rise rules. A zone whose reading is above the setpoint by more than 5 C (a cooling segment) is not judged and loses its reference and mark; an autotune run is not judged. The unit test that pinned the fault ("a new pause starts with no mark") now pins the opposite.
- **MEDIUM-1.** A rise clears the mark only after the reading has been up from its low by the clearing amount (10 C in a pause, half of the first fall while running) for 30 s without a break (`EXEC_PF_UP_MS`).
- **MEDIUM-2.** When every driving zone with a valid reading is marked: marks 2 to 60 s apart are a lid (ignored, notice raised at once); marks within 2 s of each other (`EXEC_PF_COMMON_MS`) are a common electrical drop: kept, no step back, the notice comes with the 60 s wait, guard 4 acts as before the package. Only zones with a valid reading count; a driving zone without one does not make the single fallen remaining zone a lid (one zone is never a lid).
- **MEDIUM-3.** `EXEC_PF_FALL_C` 12 to 16 C (see the measurement below).
- **LOW.** `profile_plan_remaining_rate()` takes the executor's own climb rate (status field `resume_climb_rate_c_per_hr`: the lowest stored maximum ramp of the driving zones, else 100 C/h); the dashboard and LCD callers pass it. Round 2's two-pause text is corrected above (13 rows counted, not 16) and the runner has a `p2ran` column.

## Review rows repeated on the final code (`r3_*.csv`, 3 workers)

| Set | Rows | Result |
|---|---|---|
| One zone, cone 04 and 6, slip -30, -40, -60, -100 C at 900 C, independent and following safety thermocouple, scheme A (slip in the pause, second 5 s pause 180 s after the first resume), B (slip while running at 900 C, 5 s pause 300 s later), C (second pause 30 s after the resume, inside the 60 s wait) (`r3_one48.csv`) | 48 | 47 trip guard 4 (A at +13.1 min, B at +10.0, C at +10.6 after the first resume); the 48th (cone 6, -30 C, scheme B) finishes at -0.16 cone, the same as the pause-free firing. No row over-fires. |
| Spike rows: slip -25, -40, -60, -100 C in the pause, then a +15 C spike of 1 s or 5 s, or repeating +12 C 20 s every 40 s, +20 C 20 s every 40 s, +12 C 1 s every 10 s, pause 5 and 15 min (`r3_spike.csv`) | 40 | 39 trip guard 4 at +10 min; one (-25 C, +20 C for 20 s every 40 s, 5 min pause) finishes at +0.21 cone (a contact that jumps 20 C for 20 s at a time still escapes, as the review said). |
| Two-pause hold rows: first pause 900 s in the hold, second pause 5, 60, 120 s, 120 s, 5, 15, 30 min after the first resume, one and three zones, cone 04, cone 6, cone 04 after a 300 C/h ramp (`r3_twice72_final.csv`) | 72 | 54 rows had both pauses (the three-zone cone 6 hold never starts its first pause in the harness, and 6 one-zone cone 6 rows end before the second pause is due); 53 of the 54 finish; one (one zone, cone 6, 60 s pause 300 s after the first resume) faults at guard 1, a plant that faults at guard 1 without a pause in the healthy matrix (`ok3_1z`/`own1` cone 6). No guard 4 fault. |
| Relay/IO two-pause rows | 0 | NOT repeated: the harness has no relay/IO segment; `test_pausefix_second_short_pause_in_the_climb` (hold and blocking relay/IO) carries it. |
| Dip rows (a dip of every reading by -20 C across the resume tick: 3 s, and one that stays) (`r3_dip.csv`) | 2 | both finish (-0.61, -0.52 cone, as before); the dip is not marked in this plant (the executor's own sampling is tested by `test_pausefix_dip_across_the_resume_tick`). |
| Slip table of round 2 (0, 3, 10, 30, 60, 300 s; `r3_slip2.csv`) | 180 | identical to round 2 row by row (150 trip guard 4 at +10 min; the 300 s rows -40 to -100 C on one zone stay hidden exactly as before; worst +3.01 cone). |
| Healthy matrix (`r3_healthy.csv`) | 273 | identical to round 2 in finished/faulted status and in cone (all three zones within 0.05 cone) in every row, no exceptions: 252 finish, 17 `ok3_1z`/`large_1z` guard 1 rows as before, 4 end at the 24 h cap as before. |

Healthy marks: no healthy row of the 273 raised a notice or got marks.

## Owner-like wiring and a common drop (`r3_owner.csv`, 32 rows; cone 04 and 6, slip at the pause, 5 min at 900 C)

| Case | -30 C | -40 C | -60 C | -100 C |
|---|---|---|---|---|
| Zones 0 and 2 drop together or 5 s apart, zone 1 healthy (same rows either way: not all driving zones fell, so no lid or common rule applies) | finishes short (cone 04 -2.8, cone 6 -15.0) | guard 4 at +10 min | guard 4 at +10 min | guard 4 at +10 min |
| All three drop within the same second | guard 4 at +10 min (review 3 table: +1.2 to +3.8 cone over-fire at cone 04, +2.0 to +5.5 at cone 6) | guard 4 +10 | guard 4 +10 | guard 4 +10 |
| All three drop 5 s apart, permanent | +1.15 / +1.97 cone (04 / 6) | +1.53 / +2.65 | +2.32 / +4.02 | +3.81 cone 04, cone 6 still running at 40 h |

The last row is the price of the owner's lid ruling (2 to 60 s apart is a lid): a permanent common drop that arrives in 5 s steps is taken for a lid and over-fires as before round 3. The reading-step notice is raised in that case.

## How often is a real lid taken for a common drop (`r3_lid3.csv`, 126 rows, three zones, all fall, -40, -70, -100 C, recovery 120, 600, 1800 s, pause 5 and 15 min, cone 04)

| Fall times of the three zones | Rows | Finish | Guard 4 at +10 min | Pico trip in the pause |
|---|---|---|---|---|
| Same speed 10 / 10 / 10 s | 18 | 10 | 6 (all 1800 s recoveries) | 2 (-100 C, 120 s: as before) |
| Same speed 30 / 30 / 30 s | 18 | 11 | 7 (1800 s, and -40 C 600 s with the 15 min pause) | 0 |
| Same speed 60 / 60 / 60 s | 18 | 11 | 7 (same) | 0 |
| Different speeds 10 / 30 / 60, 10 / 20 / 40, 30 / 45 / 60, 5 / 20 / 60 s | 72 | 66 | 0 | 6 (2 in each of the three sets with a 10 s or 5 s fall: -100 C, 120 s) |

So a lid whose zones fall at exactly the same speed AND recovers slower than about 10 to 30 minutes (so the rise rule cannot clear the marks inside the pause) is taken for a common drop on three zones: 20 of the 54 identical-speed rows fault at guard 4 (37 percent: 18 of 18 with a 1800 s recovery, 2 of 18 with 600 s, none of 18 with 120 s, which the rise rule rescues entirely). With different speeds none of 72 rows is taken for it (6 of them are the Pico trip in the pause of the -100 C, 120 s rows, as in round 2). The mark times differ by about (difference of the fall times) x 16 C / (size of the fall): for a 70 C lid, fall times of 10 and 30 s are 6 s apart (a lid); only fall times within about 9 s of each other, or zones that start falling in the same second, are a common drop. The review's argument (sheathed thermocouples in an opened kiln never fall together that fast) holds for real kilns; a perfectly equal fall is what the simulator makes, so the table is the upper bound. Two zones: the rule is the same (unit test `test_pausefix_r3_common_drop_versus_lid` runs 2 and 3 zones with stagger 0 to 3 s); the harness has no two-zone plant, so the two-zone rate is NOT measured and is taken equal to the three-zone figure. No plausible lid (different speeds) faults.

## MEDIUM-3: the allowance (`r3_slipcost*.csv`, `r3_small1z*.csv`)

| Measure | 12 C | 16 C |
|---|---|---|
| One-zone small kiln (`size_90min_3z`), cone 04, 5 and 15 min pauses at 900, 1030, 1100 to 1180 C, hold, with and without an 8 C heater step | 24 rows each: no mark, no notice in any row, identical to 16 C | identical |
| Largest fall beyond 12 C/min x the age of the reference (`fallref`) | 7.7 C at 900 C, 8.9 C at 1030 C, 9.6 C hold (no row reaches 1100 to 1180 C at cone 04; the review measured 11.3 / 11.9 / 12.3 C there) | the same fall against 16 C: 3.7 C headroom at 12.3 C |
| Hidden slip -12 / -14 / -16 / -18 C, one zone, pause 5 min at 900 C, cone 04 against the unpaused firing with the same slip | -14 and -16 C marked: guard 4 at +10 min (firing lost); -12 hidden: -0.18 (unpaused -0.02) | -12: -0.18 (-0.02); -14: -0.07 (+0.07); -16: +0.15 (+0.19); -18: marked, guard 4 at +10 min |
| Same at cone 6 | -14, -16 marked, guard 4 | -12: -0.26 (-0.08); -14: -0.22 (-0.07); -16: -0.18 (+0.12); -18 marked |
| -20 to -30 C | marked, guard 4 | marked, guard 4 |

At 16 C no hidden slip costs more over-fire than the same slip in a firing without a pause (the worst difference is -0.04 cone, i.e. none); against 12 C the extra over-fire of a hidden slip is therefore 0.0 cone, under the 0.2 limit: **16 C kept**. The one-zone small kiln at cone 04 does not get above 1057 C, so the 11.3 to 12.3 C review figures at 1100 to 1180 C could not be reproduced; those rows need the cone 6 or cone 10 profile that this plant cannot finish (no pause row for it).

## Tests, negative tests, budgets

See the report of this package (final section of the commit message and ROADMAP row PAUSEFIX): unit tests `test_pausefix_r3_*` (prestart), `test_ui_page_home_graph` rows for the plan rate; negative tests with `tools/negtest.ps1`.
