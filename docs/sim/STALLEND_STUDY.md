# STALLEND: a ramp that has stopped climbing under the ramp lock ends finished short (built 2026-12-26, review fixes 2026-12-26, host simulation, not kiln-verified)

Host simulation only (`sim_realexec`, the real profile executor and the Pico guards on the `ownerkiln2` plant, `docs/sim/REALEXEC_HARNESS.md`), no kiln access. The rule is the coordinator decision of 2026-12-26 that follows `docs/sim/DEADCOLD_STUDY.md` section 6. The plant above 954 C is extrapolated, and the sim is about 3 times too fast against the real kiln (cold rate 6 to 7 C/min, first response 137 to 227 s, bottom zone 2.7 C/min at 600 C), so every threshold below needs a slow-kiln check before it is trusted.

Scripts, row lists and result tables: `docs/sim/data/stallend/` (section "Data and scripts" at the end).

## The rule (code: `profile_executor_stall_end.h`, `stallend_exec_tick()` in `profile_executor_relay_io.c`)

While running, in a ramp or in a hold that the ramp lock keeps from starting (not in a cooling segment, not in an autotune run), with the lock held for more than half of every 10 minutes of a 3 h window (holds and short releases since HOLDSTAND, section below):

- every driving zone's duty averaged at least 0.90 over the window (driving = active, heater, not on/off, not monitor-only, not riding through on a neighbour). It was 0.95; gentle gains put a zone at 0.91 to 0.94 at the rail (section "Duty 0.90");
- no driving zone's reading rose by 2 C: the mean of the last 10 minutes against the mean of the 10 minutes 3 h earlier (means, so a thermocouple that jumps by several degrees at its heater's edges is judged by whole 10 minute buckets, not single readings);
- the shared setpoint is more than 15 C above the mean reading of the driving zones;
- and the heat work decides. The firing ends when it would still need more than 100 h to reach the heat work at which the existing heat-work end (`exec_hold_heat_end`, 98 percent of the plan's heat work to the end of the peak hold, each zone at its own cone offset, same cone cache) finishes it, at the rate of heat work of the same 3 h window; the slowest driving zone decides. A zero or falling rate is never. **It also ends when every driving zone is already at that goal (needs 0 h):** the cone's heat work is collected, the peak temperature is not reached, and the ramp lock holds the ramp for ever (the heat-work end only runs in a hold), so the kiln over-fires without limit (section "H1"). When any driving zone has no heat-work figure (a profile without a cone schedule, no goal for the zone, a non-finite value) the rule ends the firing only after the base conditions held for 6 h instead of 3 h. The heat work is read once per 10 minute bucket (`exec_stall_heat_work()` in `profile_executor_ramp_assist.c`) and kept per bucket in the PSRAM window state; no status field and no `.dram0.data` was added.

**The 100 h limit is a choice, not a gap in the data** (section "The 100 h limit"): a firing that at its present rate needs more than about four further days at full power ends short. The data has no natural gap between a slow kiln and a stalled one; sweeping the element power fills every value between 62 h and 435 h.

Then the firing ends through the plateau end (`finish_short_stall_end()`, state done, heat off, `finish_short`, no fault):

- a stalled firing short of its heat work: reason `plateau_end`, the plateau end's dashboard text ("<zone> could not climb further at full power, so the firing ended early as finished short instead of a fault. Heat is off. Check the elements first.") and its LCD finished-short line;
- a stalled firing that already has the heat work of its cone: reason `heatwork_end` (release reason 7), because "could not climb" and "check the elements" would be untrue for it (the ware is probably at its cone). Dashboard: "The kiln stopped climbing at <T> with the heaters at full power, but the firing had already collected the heat work of its cone, so it ended early as finished short instead of a fault. Heat is off. The ware is probably at its cone: check the witness cones." LCD: "Cone heat work reached, peak not. Heat is off" (45 characters). History note: `hwend z<n>`.

The window restarts on pause and resume (`profile_executor_resume()` empties it; the executor loop never ticks it while paused), on a live edit of the plan (`profile_live_pickup_plan_changed()`: the segments or the per-zone peak trims changed, so the stored heat work no longer belongs to the firing cone; an identical re-save does not restart it), on power recovery (the state is RAM only), a segment change, any active zone's reading becoming invalid or valid again (a held last value counts as invalid) and any change of the set of driving zones. A change of a driving zone's cone offset between two bucket closes (a look, an undo, a reset of a learned offset) also restarts it (`stallend_note_offsets()`), because the oldest and the newest bucket would otherwise be measured at different offsets and the rate would look negative (never). A thermocouple lost and riding through on a neighbour's duty is not a driving zone: it is no evidence of a stall and never causes an end or a fault. A momentary drop only restarts the window. State: one `stallend_t` in the PSRAM executor state (about 2.5 KB: 8 zones times 19 buckets of reading mean, duty mean and heat work, doubles for the heat work); no `.dram0.data` and no `profile_exec_status_t` change.

**With `continue_on_zone_trip` on, the rule does not end the firing** (`finish_short_stall_end()` refuses it, as the plateau end and the other finished-short ends do): the firing runs on, as before the rule. The window still runs and the refusal repeats at every tick.

The lag banner and the LCD lag line: when the "relay is on but no current flows" notice names a zone, the web banner shows that notice first (with "Only check the element and wiring with the kiln cold and the breaker off.") and no longer says "This is normal ramp-lock behaviour, not a fault"; the LCD line says "<zone>: no current. Breaker off, check element" (the zone name cut to 8 characters; 48 characters at most, 47 with a 6-letter name, the strip's safe length is 55) instead of "Waiting on <zone> to catch up". The first version's line was about 67 characters with a 6-letter name and lost its end. A contactor-only or emergency-stop notice (no zone named) leaves the banner as it was.

Harness: `sim_realexec` advances the 3 s contactor timer of `watchdog_task_entry` (`exec_k4_timer_tick()`, the same function the watchdog calls), so the no-current notice can appear in simulations; and `RX_START_C` sets the ownerkiln plant nodes (the old runs started a hot plant with cold walls).

## What was tried first, and why it changed (coordinator decision 2026-12-26)

The first version had only the three base conditions (3 h, 2 C, 15 C, duty 0.95). Measured on the real executor it ended 22 of 378 healthy ramp rows and 3 of 96 standard candle rows early (all cone 10 or high-bracket cone 6 three-zone rows at the edge of the plant), kilns that the baseline finishes cleanly at 21 to 44 h with flat zones. A longer window (4, 5, 6 h) or a smaller limit (1 C) removed some of them but delayed every weak-kiln end by the same hours and never reached zero (6 h and 2 C still ended 6). So the coordinator added a condition on the thing that differs between a kiln at its ceiling and a dead or far too weak one: how far the firing still is from the heat work at which the existing heat-work end finishes it, at the present rate.

## TIMELIMIT (2026-12-31): the 100 h stays

The owner asked for a longest firing, default 36 h (`docs/TIME_LIMIT.md`), which ends every firing finished short at 36 h of its own running time. The design asked this rule to use "what is left of the limit" instead of the fixed 100 h (end early when, at the window's rate, the firing cannot finish before the limit), with the gate that no healthy firing that finishes inside 36 h ends earlier than today. **Measured on this study's own rows, it fails the gate, so the bound is unchanged (100 h).** `data/stallend/scripts/stallend_limit_check.py` reads `results/healthy_rows.csv` (`max_need_h_while_flat`, the largest need the rule saw while its flat window held; `rule_off_end_h`): the rule fires at a bucket when need > left, and left is at most 36 h - 3 h = 33 h at the first full window, so any healthy row with a flat-window need over 33 h is ended. Result: **5 of 104 healthy rows**, all finishing inside 36 h with the rule off: `H|edge|c10|r60|high|v1` (finishes 31.4 h, need 76.7 h), `H|edge|c10|r150|high|v1` (22.4 h, 85.7 h), `H|std|c10|high|v1` (23.3 h, 96.9 h) are new ends; `H|edge|c10|r300|high|v1` and `v2` (22.4 and 21.3 h, 145 and 179 h) are ended today by the 100 h bound already. Rows with a smaller need (up to 30 h) may also be ended, depending on the hour of the flat window; they were not measured (the raw per-bucket observations of the first study were not kept). The rate over the window under-estimates the later climb of these kilns by a factor of 3 to 4, so any bound under 100 h ends healthy firings. A stalled firing that the 100 h bound does not catch now runs until the limit ends it (finished short, 36 h at the latest, default).

## The 100 h limit (owner-level choice; review M3)

The first expectation was a gap between healthy kilns (up to about 23 h) and dead ones (over 100 h). It was wrong, and the first measurement that picked 270 h as "the middle of a gap from 179 h to 413 h" was an artefact of which powers had been sampled. Sweeping the element power of the standard profiles, and re-running all rows, gives no gap:

| row | largest need while flat (h) | rule off | final rule (100 h) |
|---|---|---|---|
| cone 6 at 0.85 power | 62 | finishes at 73.2 h, cone -0.07 / +0.16 / -0.02 | same |
| cone 10 at 0.95 power | 63 | finishes at 82.5 h, cone -0.02 / +0.21 / -0.04 | same |
| cone 04 at 0.70 power | 106 | finishes at 97.7 h, cone -0.09 / +0.08 / -0.00 | **ended at 24.3 h, cone -1.54 / -1.37 / -1.44** |
| cone 10, high bracket, full power | 119 | finishes at 121.4 h, cone -0.00 / +0.25 / -0.06 | **ended at 23.7 h, cone -5.46 / -5.21 / -5.51** |
| cone 6 at 0.82 power | 180 | finishes at 171.3 h, cone -0.07 / +0.17 / +0.00 | **ended at 21.6 h, cone -5.21 / -4.97 / -5.14** |
| cone 6 at 0.80 power | 365 | finishes at 325.8 h | ended at 21.7 h, cone -6.34 / -6.08 / -6.25 |
| cone 10 at 0.90 power | 373 | finishes at 347.4 h | ended at 27.9 h, cone -6.99 / -6.72 / -6.96 |
| cone 04 at 0.68 power | 437 | finishes at 325.8 h | ended at 24.1 h, cone -2.29 / -2.10 / -2.17 |
| cone 6 at 0.75 power | 2357 | no finish in 400 h, cone -2.78 / -2.49 / -2.65 | ended at 21.9 h, cone -9.44 / -9.14 / -9.29 |

("Rule off" is the observation run in which the rule logs and never ends the firing, so it is the baseline trace; the first fire time of any limit is then exact. Cap 400 h.) The question the limit answers is how many further days at full power are acceptable. The decision (coordinator, 2026-12-26) is **100 h: a firing that at its present rate needs more than about four further days at full power ends short.** The rows between 62 h and 435 h are healthy-but-slow kilns that the rule-off firing would finish in 3 to 14 days; the choice ends them early at the cost of 1.5 to 5.5 cones under-fire in the rows above.

Which rows the 100 h ends that the 270 h left alone (replay of all 104 healthy rows, 12 dead-top rows and 72 weak rows, duty 0.90):

| limit L (h) | healthy rows ended early (of 104) | dead-top rows ended (of 12) | weak rows ended (of 72) |
|---|---|---|---|
| tip rule (duty 0.95, 270 h, a zone at its goal never ends) | 0 | 5 | 66 |
| 36 | 10 | 5 | 70 |
| 60 | 10 | 5 | 70 |
| **100 (chosen)** | **6** | 5 | 69 |
| 150 | 1 | 5 | 67 |
| 180 | 0 | 5 | 67 |
| 270 | 0 | 5 | 66 |
| 400 | 0 | 5 | 66 |

The 6 healthy rows ended early at 100 h are all **cone 10, high bracket** three-zone rows (the plant bracket at the edge of what the elements can do at cone 10): `H|edge|c10|r60|high|v0` (end 28.9 h instead of the 80 h cap), `r150 v0` (19.3 h), `r300 v0` (17.3 h), `H|std|c10|high|v0` (23.7 h), these four still running at the 80 h cap with cone -0.8 to -1.2 and finishing at about 121 h in the full-power high-bracket row above; and `H|edge|c10|r300|high|v1` and `v2`, which the baseline ends finished short through a guard plateau end at 22.4 and 21.3 h with cone -4.0 / -4.6 (now 15.1 and 15.1 h, cone -6.2 / -6.7). The weak rows ended by the choice alone (not by the 270 h) are three cone 04 rows at 70 percent power: nominal seed 0 (rule off finishes at 97.7 h with cone -0.09 / +0.08 / -0.00, now ended at 24.3 h with -1.54 / -1.37 / -1.44), high bracket seed 0 (no finish in the 100 h cap, cone -0.37 there; now 22.8 h, -1.87 / -1.69 / -1.77) and high bracket seed 1 (a guard plateau end at 23.6 h, -1.62; now 22.0 h, -1.76). No row at cone 6 other than power at or below 0.82 is touched; no row away from the edge (cone 04 ramps, standard profile 14 at the low, nominal and high brackets, one-zone, large kiln, disturbed thermocouple) is touched.

The claim of the first version that such kilns "are left to the existing ends (time end, guards)" was wrong: in a ramp that the ramp lock holds there is no time end, and guards act only when current or readings contradict the picture. A kiln that is flat and at full duty under the lock, with its heat work still accumulating slowly, is ended by this rule or by nothing.

## H1: a stalled kiln that has the heat work of its cone (review H1)

The tip version returned "never ends" for a zone already at its goal (a firing "about to finish"), but in a ramp that cannot happen: the heat-work end runs only while dwelling, and the ramp lock keeps the firing in the ramp. Standard cone 6 profile, nominal plant, three zones, seed 0, element power 0.88 or 0.89 (low line voltage or aged elements): every zone sits flat at full duty about 31 C under the setpoint, the heat work collects slowly from 4.9 h on, and the goal is reached at 36 to 40 h. No guard acts. Rule off and tip rule: still running at the 200 h cap, over-firing (cone +3.4 to +3.9 and growing). Now the firing ends finished short as `heatwork_end` as soon as the slowest zone is at its goal (and the window is flat):

| row | tip rule (and rule off) | final rule |
|---|---|---|
| cone 6, power 0.88, seed 0 | running at 200 h, cone +3.39 / +3.59 / +3.41 | ended at 40.0 h, cone +0.11 / +0.32 / +0.14, reason 7 |
| cone 6, power 0.89, seed 0 | running at 200 h, cone +3.88 / +4.08 / +3.90 | ended at 33.5 h, cone +0.11 / +0.32 / +0.14, reason 7 |
| cone 6, power 0.90, seed 0 | finishes at 27.2 h, cone -0.06 / +0.14 / -0.04 | same (never stalls here) |
| cone 6, power 0.91, seed 0 | finishes at 24.0 h | same |
| cone 6, power 0.90, seed 3 | finishes at 31.0 h | same |
| large one-zone kiln, power 0.9 | finishes at 9.2 h | same |

The review's own rows (0.90 and 0.91 seed 0 stuck, and 0.90 seed 3 ended by a guard) did not reproduce in this harness: its 0.88 and 0.89 rows did, cone for cone. The behaviour is chaotic around the edge (a few percent of power or the in-process state decides whether the lock ever releases), which is why the pinned self-check row is power 0.87 (section "Pins").

**Result wording.** A firing that has the heat work of its cone but not the peak temperature is not "too weak to fire", and the elements are not the first suspect: the ware is probably fired to its cone. So it has its own release reason, text, LCD line and history note (above). A stalled firing short of its heat work keeps the plateau end's text.

### The tighter alternative (measured, not adopted)

In the ramp to the final peak with the ramp lock held and every driving zone at full duty (last 10 minute bucket at least 0.90), end as soon as every driving zone has 98 percent of its goal, without waiting for the flat 3 h window. Evaluated on the observation traces (first bucket close at which it would fire):

| set | rows | alternative fires | window rule (final) fires |
|---|---|---|---|
| healthy rows | 104 | 0 | 6 (the cone 10 high bracket rows above, by the limit) |
| dead-top rows | 12 | 0 | 5 |
| weak rows | 78 | 0 | 69 |
| H1 rows 0.88 / 0.89 | 2 | 40.03 h and 33.46 h | 40.03 h and 33.46 h |
| sweep rows | 9 | 0 | 5 |

(With and without the setpoint gap of 15 C the numbers are the same.) No healthy row's cone result changes (it fires on none), and none ends under-fired because of it. It also gains nothing: on the H1 rows the heat work reaches its goal at the same bucket at which the flat window rule fires (the kiln has been flat for hours before the heat work completes, so the window is long full), so the end hours are identical to the second. It adds a second code path in a safety-adjacent rule for no measured gain, so it was **not adopted**.

## Duty 0.90 (review M2)

The dead-top cone 10 seed 0 row (standard profile 16, top element dead from 120 s): the middle zone averages 0.91 to 0.94 duty with these gentle gains although it is 26 C under the setpoint, so "every zone at least 0.95" failed and nothing ended the firing before 82.4 h (80 h cap: never). With 0.90 it ends at 31.0 h (cone -26.3 / -26.3 / -27.5; the zones are 20 to 27 cones short, a dead element). Re-run of the 104 healthy rows: the same 6 rows end early at duty 0.95 and at 0.90 at every limit from 36 h to 400 h (table above, replay); lowering the duty added no healthy early end, so 0.90 stays. The unit test of a zone at 0.9 duty uses 0.85 now (never ends) and 0.91 (ends).

## Measured with the final rule (real executor, ownerkiln2 plant, variant 4, limit 100 h, duty 0.90)

Row sets (reconstructed 2026-12-26, the first study's row list was not kept; `data/stallend/scripts/stallend_rows.py`): cone 04, 6 and 10 (peaks 1057, 1213, 1276 C), ramps 60, 150, 300 C/h and the standard candle profiles 14, 15, 16; three-zone kiln with per-zone sensors; brackets low, nominal, high, as-run of the ownerkiln2 variant 4 plant; seed sets 0 (unvaried), 1 and 2 (start temperature and supply wobble) and, for the dead rows, 3. Large one-zone kilns (twice the mass, loss and power), a no-sensor kiln and one-zone rows are in every set.

Healthy rows, final rule against the rule-off trace (end hour, finished flag, fault flag and the cone score at the end all compared):

| set | rows | identical | ended by the rule |
|---|---|---|---|
| edge: cone 6 and 10 ramps 60 / 150 / 300, four brackets, seeds 0 to 2 | 72 | 67 | 5 (cone 10 high bracket, ramps 60, 150, 300; the 100 h limit; above) |
| edge: standard candle profiles 15, 16, nominal and high brackets, seeds 0 to 2 | 12 | 11 | 1 (`H|std|c10|high|v0`) |
| away from the edge: cone 04 ramps (three brackets), standard profile 14 (three brackets), one-zone cone 04 and 6 | 14 | 14 | 0 |
| large kiln (x2), large one-zone kiln, no-sensor kiln, cone 04 and 6 | 6 | 6 | 0 |

(The no-sensor cone 6 row is a guard 1 fault at 13.8 h in the baseline and now.) All other rows are bit-identical in end hour, flags and cone. The first version of the rule (duty 0.95, no heat-work condition) ended 22 of 378 such rows; the tip rule none of these 104.

Dead and weak rows, tip rule against the final rule (end hour and cone score at the end):

| row | rows ended: tip -> now | of rows run | ended at (h): now | cone bot / mid / top at the end, median (worst): now |
|---|---|---|---|---|
| power 70 % (cones 04, 6, 10, three brackets, two seeds) | 12 -> 15 | 18 | 20.8 to 31.7 | -13.2 / -12.8 / -13.0 (-24.2) |
| power 60 % | 18 -> 18 | 18 | 22.3 to 25.6 | -20.8 / -20.3 / -20.5 (-34.9) |
| power 50 % | 18 -> 18 | 18 | 22.4 to 26.6 | -31.2 / -30.6 / -30.7 (-49.0) |
| power 35 % | 18 -> 18 | 18 | 23.8 to 30.8 | -53.1 / -52.1 / -52.0 (-79.0) |
| small kiln (x0.4) at 35 %, cones 04 and 10 | 0 -> 0 (guard 1 fault at 7.9 to 8.2 h) | 4 | - | - |
| one-zone at 50 %, cones 04 and 6 | 0 -> 0 (finish at 12.2 and 10.4 h by themselves) | 2 | - | - |
| dead top from 120 s, standard profiles 14, 15, 16, seeds 0 to 3 | 5 -> 5 | 12 | 23.5 to 31.0 | cone 04 -1.75 / -1.75 / -2.18 at seed 0 (27.4 h) |

"Ended" counts rows in which the rule fires before the rule-off run ends (first fire in the replay of the rule-off trace, confirmed by the final-rule runs): tip 66 of 72 weak rows, now 69 of 72, and 5 of 12 dead-top rows both times (cone 10 seed 0 at 82.4 h under the tip rule, 31.0 h now; at the study's 80 h cap the tip rule left it running). The dead-top not ended rows: cone 6 (4 rows) is a guard 1 fault at 15.8 to 17.3 h, cone 10 seeds 1 to 3 a guard fault at 1.6 to 2.9 h. The seed 0 cone 04 row (the defect run) ends at 27.447 h through the same in-process path in the self-check (27.556 h as a single process run).

Speed: with 6 simulation workers the 78 weak rows (up to 100 h each) take about 2 minutes, the 104 healthy rows about 2.5 minutes.

## HOLDSTAND: a kiln at rest just under a hold (2026-12-30, host simulation)

The ramp lock (25 C) stops a hold's clock. Guard 4 judges a zone from 30 C under the setpoint (lock band plus 5 C). A kiln that comes to rest between the two, with every thermocouple working, stood there: the rule looked at ramps only. The gap is about 5 C, that is 0.3 to 0.6 percent of the element power, so the rows were found by bisecting the power and then scanning it in steps of 0.002 (`docs/sim/data/stallend/holdstand/stand_rows.csv`). Cone 6, hold 30:

| kiln, element power | at rest | before | now |
|---|---|---|---|
| ownerkiln2, 0.8096, plain program (first ramp to 1101 C, no hold there) | 1070..1075 C under 1101 C | stood 217 h, end after 238 h, cone -0.08/+0.17/0.00 | finished short after 21.7 h, -5.8/-5.5/-5.7 |
| ownerkiln2, 0.8116, same | 1071..1076 C | end after 25.8 h, -4.9/-4.7/-4.9 | 21.7 h, -5.7/-5.4/-5.6 |
| ownerkiln2, 0.6811, 2 h hold at 1001 C | 971..976 C | stood 180 h, still there when the run was cut at 200 h | 22.4 h, finished short |
| ownerkiln2, 0.6831, same | 971..976 C | 137.6 h | 22.5 h, finished short |
| ownerkiln2, 0.6844, same | 971..976 C, on the edge of the band | 97.9 h: the noise of one reading releases the lock for single ticks, the 2 h hold took about 80 h | 21.5 h, finished short |
| large three-zone and two-zone kiln (`size_6h`), 0.4711, same | 974..977 C | stood 6.4 h, end after 55.7 h | 45.1 h, finished short |
| ownerkiln2, 0.8703, 2 h hold at 1145 C | 1114..1119 C | stood 24 h, collected the heat work of the cone, 45.5 h, -0.08/+0.13/-0.04 | the same (it needs less than 100 h) |

Change: a hold counts while the lock holds it, and the lock may be released for up to 5 minutes in a 10 minute bucket (`stallend_held()`). A hold that runs closes the window within 5 minutes. Without the second part the row at 0.6844 stayed at 97.9 h.

**Where else it was looked for** (`stand_rows.csv`; the column `code` says whether a row ran with the change, rows that end as before were not all repeated): nine powers in steps of 0.002 around the one at which the kiln just reaches the hold; a 2 h hold 50 C or 200 C under the peak, and plain programs with a peak hold of 0, 30 or 120 minutes.

| kilns | longest time a hold was blocked | how those firings end |
|---|---|---|
| one-zone (ok3, ownerkiln2, large; also without a current sensor and with the safety thermocouple as the zone), cone 6 | 0.7 h | guard 1's plateau end, finished short |
| nom_3z, cone 6 | 0.2 h | finished short |
| ownerkiln2 and large three-zone, cone 6 hold 0 / 30 / 120, no hold before the peak | 2.3 h | by themselves |
| ok3 three-zone, cone 6, hold at 1145 C | 4.6 h | existing ends, unchanged |
| ownerkiln2 and large two-zone, cone 04, hold at 998 C | 3.4 h | finished short |
| large two- and three-zone, cone 6, hold at 1145 C | 17 h | heat work of the cone, 58 h, 0.00 cone |
| ownerkiln2 and large two-zone, cone 10, hold at 1210 C | 26 h and 20 h | heat work of the cone, 56 h and 65 h, -0.07 to +0.19 cone |

So every hold that still stands longer than 6 h is one within about 60 C of the peak in which the kiln collects the heat work of its cone, needs less than 100 h for it, and ends at its cone.

**Healthy firings.** The 36 firings of the hold study are the same to the second. Rows that end through this window can move by up to one bucket (10 minutes), because the window now opens at another second: the dead-top pin ends 9 minutes later.

Left as it is: with a lock band set under 15 C a kiln can rest nearer to its setpoint than this rule asks for (15 C) and still have its hold blocked. The standard band is 25 C; not simulated.

## Pins (review L5)

`sim_realexec.c` self-check (the host-test tier runs it), one row through the real executor: the dead-top cone 04 seed 0 row (end 27.568 h, cone -1.73 / -1.73 / -2.17, reason plateau_end, finished short, no fault, no trip, heat off; 27.41 h before HOLDSTAND). HOLDSTAND added the 0.80963 power row of its table (end 21.6 h, plateau_end, no trip). A second row, an H1 row (cone 6 at 0.87 of the element power: end 49.290 h, cone +0.11 / +0.33 / +0.15, reason heatwork_end), was measured but is **not pinned**: the two rows together added 63 s to the 75 s self-check, over the 60 s budget and too close to the 300 s per-exe timeout under load. The H1 end is pinned by the unit tests instead. (The H1 rows the review named, 0.90 power, finish by themselves in this harness, and the 0.88 and 0.89 rows that stall in a fresh process finish by themselves in the self-check's process because executor statics are not reset between firings.) The unit tests: `test_stall_end.c` (the rule, goal reached, 90 h and 110 h against the 100 h limit), `test_profile_executor_prestart.c` (`test_stallend_pause_resume` through the real pause and resume calls, `test_stallend_goal_reached_wiring` through `stallend_exec_tick()` with the real heat-work figures, `finish_short_stall_end` with both reasons), `test_live_profile.c` (`profile_live_pickup_plan_changed`), `test_ui_page_home_graph.c` (the two LCD lines, reason 7 an early end), `test_telemetry_format.c`, `test_dashboard_exec_http_handlers.c`, `test_lead_end_notice.js`.

## Data and scripts

`docs/sim/data/stallend/`: `scripts/` (`stallend_run.py` one firing per row with at most 6 workers, `stallend_rows.py` the row sets, `stallend_replay.py` the first-fire replay of each candidate rule on the observation traces, `stallend_csv.py` the tables, `stallend_gains.py` builds the gains file from `data/logtune2/gains/L.txt`), `patches/stallend_observation_scratch.patch.txt` (the observation switch `SE_OBS`: the rule logs one `SEOBS` line per bucket close and never ends the firing; not for landing), `results/*_rows.csv` (for the healthy rows the tip column equals the rule-off run, the tip rule ending none of them; rule off, tip rule and final rule per row: end hour, finished, faulted, release reason, cone, the largest need while flat) and `results/*_replay.csv` (first fire hour of each candidate: tip, 100 h and 270 h limits at duty 0.90 and 0.95, the tighter alternative). Build `sim_realexec` with the patch applied to the stall-end sources as they were before this change (the patch touches `stallend_exec_tick` and the `stallend_tick` observation point; with the final header, add the new `goal_reached_out` argument and the 100 h limit by hand), copy `data/logtune2/gains/` to `<scratch>/g`, run the scripts with `SE_SCRATCH=<scratch>`; the tip rule is the same binary without `SE_OBS`.

## What it does not do

- It cannot distinguish a dead element from a weak kiln, by design (finish short both).
- A dead zone with seeded supply wobble, or on a no-sensor kiln, is a guard 1 fault first (14 to 18 h).
- With `continue_on_zone_trip` on it never ends anything (above).
- A kiln that would still reach its goal in more than about four days at full power is ended (the 100 h choice, above), including healthy cone 10 high-bracket kilns and cone 04 kilns at 70 percent power; one that would need less is left to finish.
- When a driving zone has no heat-work figure (no cone schedule) the rule needs 6 h flat instead of 3 h; that path is covered by unit tests only, no sim row takes it.
- A pause during a long stall restarts the 3 h window; a firing paused over and over never ends this way.
- No real-kiln check of any threshold; the sim is about 3 times too fast. Not host-tested: the LCD wording on the target (the text functions are).
