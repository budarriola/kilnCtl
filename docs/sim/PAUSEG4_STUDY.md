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
