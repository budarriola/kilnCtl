# g4follow: a guard 4 end on a zone that is at its rail and not climbing, followed by a peer instead (2026-12-23)

## Status: BUILT 2026-12-24 as rule E (section 11), host-simulated, NOT kiln-verified, not landed (sections 1 to 10 below are the history; the 'NOT LANDED, parked' text that follows is superseded by the owner's choice of true follow)
The firmware described in sections 7 and 8 is not on dev. It exists only as the unlanded patch `docs/sim/data/g4follow/g4follow_unlanded.patch.txt` (firmware and tools only, made with `git diff origin/dev a24aa9bf3 -- firmware tools` in worktree `C:\wt\g4fbuild2_qsj7tx`; origin/dev at the time was 6d0b17483). Every name below that is marked "in the unlanded patch" (the `RX_G4FOLLOW_OFF` and `RX_STUBMODEL` switches, `test_g4follow_try`, the self-check row, the REALEXEC_HARNESS.md notes, the event code 10 pins) does not exist on dev. On dev today a guard 4 drift trip of a zone that is at full power and not climbing still faults the firing (finished short applies only while the reading still climbs).
Why parked (coordinator ruling 2026-12-24): the evidence behind the owner decision of 2026-12-23 ("if there is another zone that could be followed then do that, otherwise fault") was wrong.
- The variant 1 result (36 of 420 fault rows change: 19 better, 16 same, 1 worse) was measured on harness rows that have no stored zone model. Without a model, ride-through gives the handed-off zone duty 0. So 35 of the 36 rows measured "that zone's heat is switched off and the other zones carry on", not a follow. Only one row (p15s, zone 2 stuck) truly followed a peer, and it is the one worse row.
- After the review fix "no model, no hand-off" only that 1 row still changes (section 8).
- With a stub model so that the hand-off truly follows a peer (`RX_STUBMODEL`, in the unlanded patch; k 1400, tau 600 s, dead time 30 s, one parameter set for all zones), 24 of the same 36 rows hand off and end DONE instead of a fault: 12 end closer to plan and 12 end worse. The worse ones are mostly an over-fire of the handed-off zone (brtf6slow z1 slide 0.6 from 1000 C: +0.56 to +3.25 cone; brtf6slow z1 slide 1.0 from 1100 C: -0.25 to +2.91; brtf6nom z1 slide 1.0 from 900 C: +6.75 to +7.16). Over-firing is as bad as under-firing.
- Limits of that measurement: one stub parameter set, ratio 1 between zones, only the 36 rows rerun.
Update 2026-12-24 (g4opt, section 9): all three options were measured with real per-zone models on the 420 fault rows, 36 dead-element rows, 84 weak-element rows and the 160 healthy rows. B (zone off) against A: 34 of 420 fault rows change (19 better, 15 same, 0 worse; 18 end DONE, 16 end in a later fault), no zone ends further from plan, 0 healthy rows change. C (true follow, autotune models) against A: 34 rows change, 12 better, 4 same, 18 worse by the study rule, 11 rows with a newly over-fired zone (up to +6.26 cone, 1296 C), 33 end DONE, 0 healthy rows change. The follow ratio does not hold a healthy zone within a few degrees (40 to 94 C, section 9.2). K4 open, dead element, welded relay and frozen rows never hand off. One of 84 weak-element rows hands off; there C is better than B. Recommendation in 9.10: B over C, A if the owner will not accept a long run on an unexplained zone.
Update 2026-12-24 (g4true, section 10): the owner chose true follow. The eligibility study found one rule that reaches 0 worse rows and 0 newly over-fired rows on the 35 hand-off rows with the weak-element row kept: hand off only if the zone's own on-current is at most 0.85 of the live peers' mean on-current (both at least 1.5 A). It keeps 1 of the 35 option C hand-offs; the other 34 are false-low readings on working elements and keep today's fault. Reading-shape rules and ratio caps did not reach the target. One-zone kiln: no peer, fault unchanged (unit test, not a sim row). Build pending.
Open owner choice (to be asked later, not decided):
1. Keep the fault (dev today).
2. Switch that zone's heat off and carry on with the others (the behaviour the 19 / 16 / 1 result actually describes).
3. A true follow of another zone's duty (12 better, 12 worse in the stub measurement).
What a later package must do first: measure all 420 fault rows and the healthy sets with real per-zone models, for both "zone heat off, others carry on" and "true follow", and report the handed-off zone's own cone, not only the summary maxima.
The text below is the record of the parked work. Read "built", "is always on" and "production" in sections 7 and 8 as "built in the unlanded patch".

Measurement study on the real-executor harness (`sim_realexec`, docs/sim/REALEXEC_HARNESS.md). Everything below is simulation. The prototype switch `RX_G4FOLLOW` is not on dev (it exists only in the unlanded patch). Nothing was run on a board or the kiln. Only a default-off, host-build-only prototype was added; with the switch off nothing changes (self-check pins brtf6slow 10.043 h, cones -0.40 / -0.47 / -0.37 pass).
Base: origin/dev 5575b670e plus the nine finshort commits cherry-picked from `C:\wt\finshort2_h96gu0` (tip 86678e9e6 "finshort3", the finished-short end). "Dev" below means that base with the switch off.
Data and drivers: `docs/sim/data/g4follow/`.

## Summary
- Prototype: on a guard 4 drift trip that is not eligible for finished short only because the reading does not climb, the tripping zone is put into the existing ride-through on a peer, latched for the rest of the firing, its guard latch is cleared, and the firing carries on. If no other zone has a working reading, nothing changes (today's fault).
- Three variants (`RX_G4FOLLOW`): 1 = all finshort conditions except the climb (weak-zone release earlier in the run, at the rail the whole period, own current sensor proven and recent, no valid peer more than 150 C below); 2 = variant 1 without the release condition; 3 = variant 2 without the current evidence. Variants 11, 12, 13 are 1, 2, 3 limited to one hand-off per firing.
- Variant 1 changes 36 of the 420 fault rows and none of the 182 healthy rows (59 + 22 + 53 + 48). Of the 36: 19 end closer to the plan, 16 within 0.35 cone of dev in score, 1 over-fires 0.4 cone more. No row ends within 0.35 cone in every zone. The gain is in the other zones (they keep heating: bottom zone cone -5.9 to -0.5 in the best row). The zone with the wrong reading is not corrected: its true peak and cone stay where dev had them (median change 0.05 cone).
- Variants 2 and 3 are worse than the fault in 58 of 117 and 58 of 134 changed rows (over-fire rows 26 -> 70). Do not build them. The weak-zone release condition is what keeps variant 1 safe.
- A truly dead zone (K4 open) is not changed by variant 1 (no current evidence, fault stays). Variant 3 hands the dead zone off, and another guard (guard 1 or guard 4) ends the firing 2 to 20 min later; no row is better.
- 20 of the 36 variant 1 rows hand off a second zone, and the last live thermocouple then faults at the next trip. In 18 of the 36 rows the firing still ends in a guard 4 fault (a median 1.69 h later (6067 s, the mean of the two middle values 5624 and 6510 s) than dev).
- Recommendation: build variant 1 only, with its current and release conditions, if the executor stack can take it. Do not build variants 2 or 3. Details and the confusion table are at the end.

## 1. Prototype
Files (host build only, `#ifndef ESP_PLATFORM`; the target build is byte-identical in behaviour):
- `thermal_guard.c/.h`: at the moment of a below-band drift trip two more flags are set beside `g4f_end_ok`: `g4f_follow_ok` (the finshort conditions without the climb clause) and `g4f_follow_rail` (below band, at the rail the whole period, no valid peer far below; no current evidence).
- `profile_executor_ridethru.c`: `g4follow_try()`. Refuses unless: mode on, reason is the drift trip, `g4f_end_ok` false (a climbing zone still finishes short), the variant's flag is set (variant 1 also needs `s_exec.wzr.rel_mask != 0`), an ordinary profile firing (not autotune) in RUNNING. Then it calls the existing `ridethru_try_enter()` (which refuses when no other heating zone has a working reading, when the zone is a J7 zone without the protocol 20 Pico, and so on), sets `rt_latched`, clears the guard state and returns true.
- `profile_executor.c`: the one call before `finish_short_drift_end()` in the guard-trip branch.
- `sim_realexec.c`: `RX_G4FOLLOW=<variant>` (added to the self-check's refused-switch list, tail `) { printf(...); return 1; }` kept); prints `G4FOLLOW_ENTER at <s> s zone <z> (true S ..., reading ...)`.

How the followed zone is chosen: the existing rule `ridethru_pick_neighbor()`: the nearest working zone by index, the lower index first on a tie; working means active, not faulted, not already in ride-through, valid reading, drives the run. Its duty is the peer's duty times the stored-model ratio (clamped), as for a lost thermocouple.
The zone's own reading afterwards: ignored for control. In ride-through the zone's guards 1 to 9 do not run: `ridethru_guards_run` skips the whole `thermal_guard_tick`. Still watching: the ride-through max-temperature check (reading at or above the zone max escalates MAX_TEMP, whole run) and guard 3's current path (current seen with the relay off); an element that dies after the hand-off is not caught for that zone. The Pico's S1/S2 over all thermocouples are independent and unchanged, and the witness (cone) judges at run end.

## 2. The 420-row fault table
Rows: brtf6slow and brtf6nom, plan 15 on the nominal and the slow plant; zones 0, 1, 2; slide 0.3 / 0.6 / 1.0 C/min, pulled, noisy stuck 10 and 40 C under, frozen, detached, welded relay, K4 open; injected at 900, 1000, 1100 C and (plan 15) at the start of the hold. Baseline `C0.csv`; variants `C1`, `C2`, `C3`, `C11`.
Score per row: all zones within 0.35 cone = ok; any zone above +0.35 = over; otherwise under. "Worse" = more over-fire by more than 0.35 cone, or more under-fire by more than 0.35 cone in any zone. "Improved" = largest absolute cone smaller by more than 0.35 and not worse.

### Variant 1 (recommended shape)
| class | rows | changed | ok in every zone, dev -> new | over, dev -> new | under, dev -> new | new end DONE | new end fault g4 / g1 | improved / same / worse | right zone followed |
|---|---|---|---|---|---|---|---|---|---|
| slide | 126 | 21 | 0 -> 0 | 5 -> 5 | 16 -> 16 | 10 | 9 / 2 | 16 / 5 / 0 | 21 of 21 |
| noisy stuck | 84 | 11 | 0 -> 0 | 4 -> 4 | 7 -> 7 | 6 | 4 / 1 | 3 / 7 / 1 | 11 of 11 |
| pulled | 42 | 2 | 0 -> 0 | 0 -> 0 | 2 -> 2 | 1 | 1 / 0 | 0 / 2 / 0 | 0 of 2 (see below) |
| detached | 42 | 2 | 0 -> 0 | 0 -> 0 | 2 -> 2 | 1 | 1 / 0 | 0 / 2 / 0 | 2 of 2 |
| frozen | 42 | 0 | | | | | | | |
| welded relay | 42 | 0 | | | | | | | |
| K4 open | 42 | 0 | | | | | | | |
| total | 420 | 36 | | | | 18 | 15 / 3 | 19 / 16 / 1 | |

Faulty-zone true peak above the plan peak (healthy run of the same schedule), dev -> new, in C, and cone of that zone:
| class | rows | median peak dev -> new | max dev -> new | rows over +30 C dev -> new | cone median dev -> new | end later by (median) |
|---|---|---|---|---|---|---|
| slide | 21 | -2 -> -2 | +89 -> +89 | 4 -> 4 | -0.65 -> -0.60 | 5555 s |
| noisy stuck | 11 | -61 -> -60 | +106 -> +106 | 1 -> 1 | -2.77 -> -2.63 | 6510 s |
| pulled | 2 | -136 -> -136 | -87 -> -87 | 0 -> 0 | -5.20 -> -5.20 | 1674 s |
| detached | 2 | -130 -> -128 | -77 -> -77 | 0 -> 0 | -5.07 -> -4.89 | 4410 s |

Answers:
- Sliding and noisy stuck thermocouples: following a peer does not bring the real zone to target. The real zone with the wrong reading keeps its dev peak and cone (the largest over-fires, brtf6nom top +3.8 and +9.0 cone, are the same as dev as maxima; the zone's own over-fire still grows where it was over-fired on dev: 9 changed rows, +0.00 to +0.40 cone). What improves is the other zones: they are no longer cut off by the fault end (examples: brtf6nom z1 stuck 10 C at 1000 C: cones -5.9 / -2.9 / -5.2 -> -0.5 / -2.8 / -0.4; brtf6slow z2 slide 1.0 from 900 C: -6.5 / -5.7 / -3.7 -> -2.0 / -2.4 / -3.6). The wrong reading does further harm through two paths: the other zones' lead and end rules still see it (in 11 slide rows the firing then trips a later guard 4 or guard 1 on a peer, because the followed zone's duty is the peers' duty times a ratio and the peers hold back), and after one hand-off the next zone that lags is handed off too (cascade, below).
- Pulled thermocouple: the pulled zone is already in ride-through by the existing fast-fall rule in both dev and the prototype, so the prototype acts on a different zone. In both changed rows the tripping zone is zone 1 (healthy, weak), handed to zone 0. That is the right behaviour for that zone, not for the pulled one (which is already handled). 40 of 42 pulled rows are unchanged because their guard 4 trip does not meet the conditions.
- Detached thermocouple: the right zone (the tripping zone is the injected one) in both rows.
- Welded relay, frozen, K4 open: no change at all in variant 1.
- Dead element: the set has no dead-element row; a dead element reads as K4 open in the sim (CT 0), which variant 1 does not hand off (no current evidence).

### Variants 2 and 3 (no release needed; no current needed)
| variant | changed | improved / same / worse | over-fire rows (changed rows) dev -> new | note |
|---|---|---|---|---|
| 2 | 117 | 33 / 26 / 58 | 26 -> 70 | slide 52 changed (28 worse), noisy stuck 33 (15 worse), detached 22 (9 worse), pulled 10 (6 worse) |
| 3 | 134 | 33 / 43 / 58 (the 17 K4 rows are same) | 26 -> 70 | adds 17 K4 rows |

(Per-class tables: `tableF.py C0.csv C2.csv` and `C3.csv`, in the data folder.) The extra rows are mostly zones whose dev end came early with a still-cold ware; the followed firing runs on and the true hot zone, now outside every guard that read it, ends 10 to 120 C above plan (faulty-zone true peak median dev -100 -> +14 C for detached, -93 -> +9 for noisy stuck, +34 for pulled; 20 of 52 slide rows end over +30 C against 14 in dev). Largest cone error in a variant 2 row: p15n z2 noisy stuck 40 C from 900 C, dev -24.4 -> +4.8 cone. The release condition is the thing that keeps variant 1 inside the cases finshort already studied.

### K4 open and dead contactor (variant 3 only)
17 of the 42 K4 rows change in variant 3. All 17 are under-fired in dev and in the prototype (cone -0.2 to -28, same class). The zone is handed off, stays cold (peer duty cannot heat it) and another guard ends the firing 52 to 1252 s later: guard 1 in 6 rows (heating failed, 179 to 238 s after the hand-off), guard 4 in 11 (52 to 1252 s later). No row runs to the end with a dead zone. The ware is the same as the dev fault end within 0.1 cone in the late hold rows (for example -0.22 / -0.38 / -0.41 against -0.31 / -0.42 / -0.88). Heat-on time: the relay stays commanded for those extra minutes (the elements do not draw current), so a contactor that is only dead on one phase is energised longer; the sim has no per-phase model, so this is not measured. Variant 1 keeps the fault in every K4 row.

### One hand-off per firing (variant 11)
Same 36 rows change. 25 of 36 end in a fault (all guard 4), 11 DONE (18 DONE with unlimited hand-offs). Improved / same / worse 19 / 16 / 1, same as variant 1. The median delay to the fault is 5460 s against 6510 s. So limiting to one hand-off removes 7 DONE ends and gains nothing else.

## 3. Healthy rows and constructed stalls
Healthy sets, variants 1 and 3 against 0: brtf6slow perturbations 59 rows (11 finished short, all still), lead back-off sweep 22 rows on the prototype build (7 finished short, still), C6IRED 53 rows (11 finished short, still), 48-row matrix (0 finished short): 0 rows change in end, peaks or cones (`H*`, `HB*`, `HBO*` CSVs). Variant 3 triggers whenever variant 1 could, so variant 1 cannot change a row variant 3 leaves unchanged.

Stalled kiln. A pure stall could not be built: with the weak zone's power set to 0.14 to 0.8 of nominal for the whole firing, the neighbours' heat keeps the zone climbing (its reading rises at least 0.2 C/min), so dev ends it finished short at 31000 to 45900 s; at 0.1 the whole firing stalls at 190 to 280 C and ends at 17785 s (guard 4 or finished short). The stall was built instead by weakening the element of one zone to 0.6 (mild), 0.4 and 0.2 (severe) of its power at the moment its true temperature reaches 1000 C, or at the start of the hold: 36 rows (brtf6slow and brtf6nom, three zones; `S0..S3.csv`).
- Dev: 21 DONE (all 18 hold rows, 3 mild rows), 10 guard 1 faults (heating failed; guard 1 sees a non-climbing zone at its rail before guard 4 does), 3 guard 4 faults, 2 finished short.
- Variant 1 changes 1 row: brtf6slow z2 0.6 at 1000 C: fault at 19915 s with cones -6.4 / -5.6 / -6.4 becomes a fault at 30699 s with -2.3 / -2.7 / -6.3 (top zone stays at 1000 C; the other zones follow on to 1100 to 1120 C and the firing ends by guard 4 on a peer).
- Variant 3 changes 3 rows: that one and brtf6nom z0 weak 0.4 and 0.2 at 1000 C: dev fault at 16764 s with -6.9 / -5.8 / -5.7 becomes DONE at 22073 s with -6.7 / -0.5 / -0.45 (bottom zone stuck at its 1000 C peak, the other two reach plan). That is better for the ware than the fault end, because the heater loss is confined to one zone. Total time +5300 s.
- Does following make a weak zone fall behind further? Yes: its duty is no longer 100 percent but peer duty times ratio (here 0.4 to 0.8); in the rows above it stays at the peak it had at the hand-off (1000 C). Dev ended the whole firing at that moment, so the zone is no worse than dev; the other two zones are better.
The truly stalled case is mostly decided by guard 1 before guard 4 matters (10 of 13 dev faults), which limits how often the prototype acts at all.

## 4. Limits and exits
- Return to its own reading: the prototype latches (`rt_latched`), so a handed-off zone never returns. The recovery tick only returns an unlatched zone whose reading is near its neighbours; a zone handed off for a stall reads below them, so it would not return in practice. Latching is simpler and avoids a flapping hand-off.
- What bounds the firing: the existing caps only: the schedule end rule, max temp, guard 3, other zones' guard 4, the Pico limits. No time cap (owner 2026-12-22). A followed firing runs longer than dev ended: a median 4410 to 6510 s by class (variant 1).
- What the owner sees: the existing ride-through notice (zone thermocouple failed; riding through) would be shown, which is the wrong cause text for a stall. A new notice text would be needed (not built here).
- Next start: the hand-off itself sets no "tc_suspect" flag. That flag is set at run end by the cone witness (gross cone-flagged reading, 30 C, 2 looks), independent of ride-through; expected, not measured here, whether it fires in these rows.
- Two zones in one firing: 20 of the 36 variant 1 rows hand off a second zone, and then only one working thermocouple remains. A third trip faults (no peer). Example: brtf6slow z1 slide 0.6 from 1000 C: z1 handed off at 26021 s, z2 at 29973 s, fault at 31341 s. If the followed zone is the one that then stalls: that is the same case (a peer in ride-through is not a working zone); the zone copying it falls with it.

## 5. Risk review
| way it is worse than the fault end | worst row | size |
|---|---|---|
| the handed-off zone is truly hot (sensor sliding or stuck) and the firing runs on | variant 2 p15n z2 noisy stuck 40 C from 900 C | +4.8 cone (dev fault end -24.4: heat cut off early) |
| variant 1, over-fire rises | p15s z2 stuck 10 C from 1100 C | top +2.73 -> +3.13 cone, true peak 1218 C |
| variant 1, largest true peak above plan peak | brtf6nom z2 stuck 10 from 1100 C | +106 C above the healthy peak, same in dev |
| variant 1, largest peak rise against dev, any zone | brtf6nom z2 stuck 10 from 1000 C | +167 C (bottom zone, 1035 -> 1202, to plan) |
| a zone of a dead contactor is handed off (variant 3) | 17 K4 rows | firing runs 52 to 1252 s longer with the relay commanded and no heat |
| cascade: second hand-off leaves one thermocouple | 20 of 36 rows | the firing is controlled by one reading; the next trip faults |
| wrong cause shown to the owner | all | ride-through text names a thermocouple |
| long firing: ends hours later at a guard 4 fault anyway | 18 of 36 rows | median 1.69 h more elements-on time |
Largest over-fire, variant 1: top zone +9.0 cone (brtf6nom z2 stuck 10 C from 1100 C, 1328 C) in dev and prototype alike. Largest over-temperature above the plan peak, variant 1: +106 C in dev and prototype alike.

## 6. Recommendation
Build variant 1 only, as measured: guard 4 drift trip, zone at its rail the whole period, own current proven and recent, weak-zone release earlier in this run, no valid peer 150 C below, another working thermocouple exists, an ordinary firing. Keep the fault in every other case. Do not build variant 2 or 3. Add a notice text that does not claim a thermocouple fault. Do not add the one-hand-off limit (it removes DONE ends and gains nothing).
Confusion table of variant 1 against dev over all 638 rows run (420 fault + 36 stall + 182 healthy):
| class | rows | improved | unchanged | worse |
|---|---|---|---|---|
| slide | 126 | 16 | 110 | 0 |
| noisy stuck | 84 | 3 | 80 | 1 |
| pulled | 42 | 0 | 42 | 0 |
| detached | 42 | 0 | 42 | 0 |
| frozen | 42 | 0 | 42 | 0 |
| welded relay | 42 | 0 | 42 | 0 |
| K4 open | 42 | 0 | 42 | 0 |
| weak element (stall rows) | 36 | 1 | 35 | 0 |
| healthy | 182 | 0 | 182 | 0 |
| total | 638 | 20 | 617 | 1 |
Honest weighing: the gain is 20 rows out of 638 and always in the other zones; the zone with the bad reading is not fixed; half the gains still end in a later guard 4 fault. The decision is the owner's; variant 1 is the only version that did no harm in the rows.
Cost (expected, not measured on the target): one bool in the per-zone guard state (4 B with padding, times the zone count) instead of the two host flags, one extra call in the guard-trip branch of `executor_task_entry()` (a leaf with a small frame: the call to `ridethru_try_enter()` already exists in the same file, and `thermal_guard_clear()` is a memset). The executor task stack has zero headroom (3440/3440 B): the new call frame must be measured with the stack checker before any build; make `g4follow_try` noinline like the other ride-through entry points so its frame is not folded into the tick. Reused code: `ridethru_try_enter`, `ridethru_pick_neighbor`, `ridethru_pass1`, the `g4f_*` guard state of finshort, `rt_latched`.

## Not run
- Target build, stack measurement, flash, kiln, bench.
- A thermocouple-recovery test of the latched zone (it never returns by design).
- The tc_suspect flag after a followed firing; the page and LCD text; the J7 zone variant (zone 1 is the J7 zone in the harness; rows with zone 1 handed off ran).
- Per-class tables for variants 2 and 3 beyond the totals above are produced by `tableF.py` from the data folder, not printed here.
- The 420-row set has no dead-element row; element death is covered by the K4 rows only.
- `run_all_checks`, `land.ps1`.

## 7. Built in the unlanded patch (2026-12-23, variant 1, host-tested and sim-verified, not bench-verified, NOT on dev)
Variant 1 was built as production code, always on, in the unlanded patch only. The host switch `RX_G4FOLLOW=<variant>` is gone; `RX_G4FOLLOW_OFF=1` (default off, refused by the self-check) disables the hand-off so dev-equivalent rows can still be produced (in the unlanded patch; docs/sim/REALEXEC_HARNESS.md on dev has no such section). Code: `g4follow_try()` (noinline) in `profile_executor_ridethru.c`, one call in the guard-trip branch of `profile_executor.c`, `g4f_follow_ok` in the guard state (`thermal_guard.c/.h`), `rt_g4` per zone. Differences from the prototype: the abort-whole-firing policy is checked (continue-on-zone-trip keeps today's handling); the old `g4f_follow_rail` flag is gone; the ride-through entry logs no "thermocouple failed" line for this cause. As in the prototype, a peer that is itself in ride-through does not stop the hand-off (the finished-short rule does refuse it): the study's 20 second hand-offs depend on that, and the owner asked for no hand-off limit.

How the cause reaches the page without growing the status struct: bit 3 (value 8) of the existing per-zone `ridethru` byte (`profile_executor_status.c`), sent in the dashboard JSON as `rtg4` in place of `rtj7` (same size, so hw_json's 192 bytes are unchanged). `sizeof(profile_exec_status_t)` stays 1808. The main page shows the new text (no numbers, names the zone and the followed zone, says the cause is not known) and keeps showing it after the firing ends, as the lost-thermocouple note does. The event log gets one WARN `FIRING_G4_FOLLOW` (code 10) with the note `g4 stall z2>z1`, formatted in `telemetry_format.c`. The LCD has no ride-through line, so nothing was added there. The next start is not blocked.

Memory and stack on the target build (build job 988c6477): executor stack deepest path 3440 B of 3440 B (unchanged), httpd 4576 B of 4608 B (unchanged), `.dram0.data` 24866 of 25000, `.dram0.bss` 63936 of 65700 (unchanged).

Section 8 supersedes the counts below: they were measured on built-in rows that carry no stored model. Re-measured with the patched build against dev (the same build with `RX_G4FOLLOW_OFF=1`; the dev rows equal the study's C0, H0, HB0 and S0 files exactly):
- 420 fault rows: 36 change, 384 do not. Improved 19, same 16, worse 1. The 36 rows equal the study's variant 1 file `C1.csv` field for field (end, end second, peaks, cones).
| class | rows | changed | improved / same / worse | new end DONE | new end fault g4 / g1 |
|---|---|---|---|---|---|
| slide | 126 | 21 | 16 / 5 / 0 | 10 | 9 / 2 |
| noisy stuck | 84 | 11 | 3 / 7 / 1 | 6 | 4 / 1 |
| pulled | 42 | 2 | 0 / 2 / 0 | 1 | 1 / 0 |
| detached | 42 | 2 | 0 / 2 / 0 | 1 | 1 / 0 |
| frozen, welded relay, K4 open | 126 | 0 | | | |
| total | 420 | 36 | 19 / 16 / 1 | 18 | 15 / 3 |
- Later guard end: 18 of the 36 changed rows end in a fault again (15 guard 4, 3 guard 1), a median 1.69 h later than dev (6067 s, the mean of the two middle values 5624 and 6510 s; the earlier 1.81 h took the upper middle value). 20 of the 36 hand off a second zone, 16 only one.
- Worse row: p15s zone 2 stuck 10 C from 1100 C, top zone +2.73 to +3.13 cone, true peak 1218 C.
- Largest over-fire in any row: +13.77 cone (p15n zone 0 noisy stuck 10 C from 1100 C), the same in dev and new. Largest faulty-zone true peak above the plan peak: +106 C (brtf6nom zone 2 stuck 10 C from 1100 C), the same in dev and new. Largest peak rise against dev in any zone: +167 C (brtf6nom zone 2 stuck 10 C from 1000 C, bottom zone 1035 to 1202 C, toward plan).
- Healthy sets: brtf6slow perturbations 59 rows, C6IRED 53 rows (`jobs_alt21`), 48-row matrix: 0 rows change in end, hours, peaks or cones, and every column of the matrix equals dev. The lead back-off sweep (22 rows) needs the C10W prototype build (the switch is refused in the production build): rebuilt in a scratch tree from this commit with the back-off made a variable, 7 finish short, 15 end DONE, 0 rows change against dev and against the study's rows.
- Weak-element rows (36, `jobs_stall`): 1 changes (brtf6slow zone 2 at 0.6 of its power from 1000 C), the same row the study found.
- Self-check pins hold (brtf6slow 10.043 h, cones -0.40 / -0.47 / -0.37; the thermal mass x1.1 row ends DONE with reason 4 at 34525 s).
- Data: `docs/sim/data/g4follow/built_*.csv` (production `new` and dev `off` files).

Interactions, each a host test in `test_profile_executor_prestart.c` (`test_g4follow_try`):
- A zone already in ride-through for a lost thermocouple: another zone is still handed off if a third works; both then follow the third zone. Outcome: no block.
- Two zones handed off in one firing: allowed (no limit); the third zone to trip, with no working peer, is escalated as today (fault).
- The followed zone trips later: it is handed off to the one working zone and the first zone re-targets to it; no fault until the last working zone trips.
- Only one working thermocouple left: no hand-off, the trip faults as today.
- A momentary reading drop of 1, 3, 10 or 20 s around the drift clock start or the trip tick (`test_thermal_guard.c`, 1 s tick, invalid flag and NaN): never produces a hand-off, a fault or an end that dev lacks.
Negative tests (`tools/negtest.ps1`, the three host units `test_thermal_guard`, `test_profile_executor_prestart`, `test_dashboard_json`; the JS ones with `test_tc_suspect_ui.js`):
| mutation | result |
|---|---|
| no current-evidence condition (guard) | caught |
| no weak-zone release condition | caught |
| not only the climb failed (finished-short eligible trip handed off) | caught |
| latch removed | caught |
| autotune guard removed from `g4follow_try` alone | missed by design: `ridethru_try_enter` refuses an autotune run itself |
| autotune guard removed from both | caught |
| cause bit dropped from the status byte | caught |
| peer-exists check removed | caught |
| continue-on-zone-trip check removed | caught |
| JS cause text dropped | caught |
| JS text claims a thermocouple failed | caught |
| rework 2026-12-24 (negtest, `test_thermal_guard`, `test_profile_executor_prestart`, `test_dashboard_json`, `test_event_log`, `sim_realexec`; the nine C rows above rerun, results unchanged: 8 caught, 1 missed by design) | |
| call site short-circuited, `if (false && g4follow_try(...))` | caught by the `sim_realexec` self-check row |
| model requirement removed from `g4follow_try` | caught (unit: no model on the zone, no model on the peer; self-check: no hand-off, the guard 4 fault) |
| peer model not required (zone model only) | caught |
| event code 10 changed to 11 | caught (`test_event_log.c`) |
| decoder code `G4_FOLLOW` 10 changed to 11 | caught (`test_event_log_decoder.py`) |
| JS note suppressed again for a faulted zone | caught |
| JS text says the firing continues or the reading is no longer trusted | caught |
| JS ended run still in the present tense | caught |
| JS cause text dropped, JS text claims a thermocouple failed (rerun with the new text) | caught |

## 8. Rework after review (g4fbuild2, 2026-12-24, also only in the unlanded patch)
Opus review of the package found no HIGH and asked for these changes. Each is done in the code, with a test.
- No model, no hand-off. `g4follow_try` now refuses unless the stored model gives the ratio ride-through will use, for the zone and for the peer it would pick (`g4follow_can_follow`, which calls the same `rt_model_pair` lookup as `ridethru_pass1`). Without it ride-through gives duty 0 (`rt_no_model`) while the page said the zone was driven. The trip now stays the fault. Tests: no model on the zone, no model on the peer, a model missing only on a zone that is not the peer (hand-off still happens).
- The note survives a later fault. The abort policy marks every zone faulted when the firing ends in a fault. The g4 note is now shown also for a faulted zone (the handed-off zone is the root cause). The lost-thermocouple note is unchanged and still hidden for a faulted zone.
- New note text, no numbers: the zone stopped climbing at full power and fell behind; the controller cannot tell why (elements too weak or worn, or a thermocouple reading low or stuck); its heat now follows the other zone. After the run has ended the last sentence is in the past tense. It does not say the reading failed, that power was lost, or that the firing continues. With no usable follow (heat off) it says so and does not claim the zone is driven.
- The call site is pinned. A `sim_realexec` self-check row (brtf6slow, zone 0 sliding from 1000 C) requires that a guard 4 drift trip reaches `g4follow_try` through the real executor tick (host-only counter `g4follow_calls`), that the built-in row, which has no stored model, is refused, and that the run ends in the guard 4 fault at 33861 s. The mutation `if (false && g4follow_try(...))` fails it. The hand-off itself is pinned by the unit tests, which carry models.
- Event: `EVENT_CODE_FIRING_G4_FOLLOW == 10` is pinned in `test_event_log.c` and in the decoder test. The follow event is now written before the DONE or FAULTED event of the same poll. `telemetry_log_task` has no host seam (it is a task body), so the emission itself is not unit tested; the note formatter is.
- Power-loss resume: a warm start resets ride-through and the weak-zone release, so the hand-off is dropped. The zone returns to its own reading at its rail for one more drift period and then faults. The latch is not persisted (documented in the unlanded patch only).
- Corrections: the median delay of the 18 later faults is 1.69 h (6067 s, the mean of the two middle values 5624 and 6510 s), not 1.81 h (`tableF.py` took the upper middle value). In ride-through all of guards 1 to 9 stop for the zone, not only 1 to 4 and 7. The zone's own over-fire grows where it was over-fired on dev (all 9 such rows, 0.00 to 0.40 cone). In both changed pulled-thermocouple rows the zone handed off is a healthy zone. Whether the cone witness sets the suspect-thermocouple flag after a hand-off is expected, not measured. A second hand-off while one working thermocouple remains is allowed (coordinator ruling on the owner's sentence).

### Re-measure with the reworked build
Method as in section 7 (`docs/sim/data/g4follow/`, `RX_G4FOLLOW_OFF=1` for dev). Files: `rework_C_off.csv`, `rework_C_new.csv` (420 rows). The healthy sets and the 48-row matrix and the stall set were rerun with the same executable.
- Expected: the same 36 changed rows. Found: 1. Only p15s zone 2 stuck 10 C from 1100 C still changes (dev fault at 60279 s, cones -2.10 / -1.94 / +2.73; new DONE at 63835 s, cones -0.11 / +0.13 / +3.13, one hand-off). The other 35 rows (29 brtf6slow, 6 brtf6nom) no longer change: the harness runs the built-in brtf6 rows with no stored zone model (`ff model present 0`), so the model requirement refuses them and the guard 4 fault stays, as on dev. Only the p15s rows, which load a model from the plant file, have one. The 36-row tables in section 7 therefore measured a hand-off in which the zone had no heat, not a follow. They are kept as the record of the build before this rework.
- Healthy sets: brtf6slow perturbations 59 rows, C6IRED 53 rows, 48-row matrix: 0 rows change, and each equals the earlier dev file. Stall set (36 rows): 0 change now (the weak-element row that changed before is a brtf6slow row with no model). The lead back-off sweep (22 rows) is refused in the production build on both sides, as before, and was not rerun.
- Dev rows equal the earlier dev files for all sets (0 rows differ).
- Extra measurement, not asked for, because the finding above leaves the benefit of a hand-off with a model unmeasured. A new host-only switch `RX_STUBMODEL=<k_dc>` gives the three zones a stored model (k_dc as given, tau 600 s, dead time 30 s). Same 36 jobs (`jobs_changed36.txt`) with 1400, dev side `RX_G4FOLLOW_OFF=1`, files `rework_model_off.csv` and `rework_model_new.csv`. 24 rows change, all from fault to DONE, 12 unchanged. By the section 2 rule 12 end closer to plan (mostly zone 2 rows: bottom and middle cones from -3 or -4 to about -1 and -0.3) and 12 end worse. The worse rows are mostly over-fire of the handed-off zone: brtf6slow z1 slide 0.6 from 1000 C middle +0.56 to +3.25, slide 1.0 from 900 C middle -1.73 to +1.80 (from under-fire to over-fire), brtf6slow z1 slide 1.0 from 1100 C middle -0.25 to +2.91, brtf6nom z1 slide 1.0 from 900 C middle +6.75 to +7.16, p15s z2 stuck top +2.73 to +3.13. With the model the dev side itself changes (the feed-forward uses it), so these rows cannot be compared with the section 7 tables. One parameter set only; it shows that the benefit is not established where a hand-off really follows a peer, and the coordinator should decide whether to build it as it stands.

## 9. Options A, B, C with real per-zone models, 2026-12-24
Measured on the real-executor harness, all simulation. Nothing was run on a board or the kiln. The package answers the owner choice listed in the status block: A keep the fault (dev), B switch that zone's heat off and let the others carry on, C hand the zone to ride-through so it follows a peer, scaled by the stored models. Data and scripts: `docs/sim/data/g4follow/opt_*` (CSV per mode and set, `opt_changed_rows.csv`, `opt_side_by_side.csv`, `opt_analysis.txt`). Harness changes: `g4opt_harness.patch.txt`, a second patch to apply on top of `g4follow_unlanded.patch.txt` (dev 2246c1816 plus the parked patch, with the parked patch's test-file hunks and its decoder changes left out because they no longer apply; none of them is needed by `sim_realexec`).

### 9.1 Method
- Same executable for every option. Option A is `RX_G4FOLLOW_OFF=1`. Option C is the parked patch as it is (model required for the zone and its peer). Option B is the new host-only switch `RX_G4FOLLOW_OFF=2`: same trigger and same eligibility as C (drift trip, not finished-short eligible only because the climb condition failed, a weak-zone release earlier, a working peer), the model requirement not applied. The zone goes into the existing latched ride-through (its guards stop, as in ride-through) and its duty is latched to 0 for the rest of the firing. The other zones carry on.
- Stored models. The built-in brtf6 rows have no stored zone model, so the ride-through ratio had nothing to use. New switch `RX_RTMODEL=<RXZ file>` gives only the ride-through lookup (`rt_u_hold`, through a host hook) its own per-zone model table. The feed-forward and the PID start keep the model they had, so the options differ in the hand-off alone. Models used:
  - M1, the autotune result of the plant. The rehearsal mirror (`KILN_TUBE_PART=rehearse`) already stores one autotune accept per plant in `docs/sim/data/g1slow_plants/R_<variant>_<ctot>.txt` (gain, time constant, dead time and loss model, each zone its own). brtf6nom is variant 0 (R_0_22000), brtf6slow is variant 2 (R_2_22000). Values (k, tau s, dead s): nominal zones 0, 1, 2: 2488 / 31169 / 93, 2437 / 15779 / 82, 2096 / 18277 / 83; slow: 1782 / 21063 / 90, 1772 / 11283 / 79, 1521 / 12812 / 79. The p15n and p15s rows already load these files, so their trunk model is M1 and needs no switch.
  - M3, an oracle hold-ratio model, used as a sensitivity run only. For each plant the constant K of each zone is (setpoint minus ambient) divided by that zone's mean duty over the last two hours of the healthy run (no loss model, the autotune tau and dead time kept). It is hindsight, no autotune could produce it. Files `opt_model_nom|slow|p15n|p15s.txt`.
- Comparators. A model in ride-through also changes the existing lost-thermocouple ride-through (12 pulled rows: with M1 the pulled zone follows a peer instead of getting duty 0). That is not an effect of the hand-off. So B and C are compared with A1, which is A with the same M1 table (`RX_G4FOLLOW_OFF=1` plus `RX_RTMODEL`). C with M3 (mode X) is compared with A3 (A with M3). Option A itself (no ride-through model on the brtf6 rows) is the pin against the committed dev files.
- Modes: A, B (no model anywhere: the 2026-12-23 condition), A1, B1, C, A3, X. Sets: the 420 fault rows (`jobs_faults.txt`), 36 dead-element rows (new, `RX_FAULT=dead`, 4 schedules, 3 zones, 900 / 1000 / 1100 C), the 36 weak-element rows (`jobs_stall.txt`), 48 more weak-element rows (36 on p15n and p15s at 0.6, 0.4, 0.2 of power from 1000 C or from the hold, 12 with the top zone weak from the start at 0.5, 0.65, 0.8), and the healthy sets (59 brtf6slow perturbations, 53 C6IRED, 48-row matrix) with modes A, B, C. Zone order bottom, middle, top. Every row targets cone 6, so the cone figures are offsets from cone 6. Plan peak for the peak columns is the true peak of the healthy run of the same schedule (`tableF.py` REF).
- Pins. Option A rows equal the committed dev rows field for field: 420 of 420 against `C0.csv`, 59 of 59 `H0_pert.csv`, 53 of 53 `H0_alt21.csv`, 48 of 48 `HB0.csv` (end, hours, cones), 36 of 36 `S0.csv`. The clean rebuild of the scratch tree (from the committed patches, no debug code) reproduced all 34 hand-off rows of A1, B1 and C exactly. The self-check of `sim_realexec` passes in the scratch build.

### 9.2 Do the models hold a healthy handed-off zone near its peer? No.
Check: one healthy zone forced into ride-through (`RX_RT_AT`, `RX_RT_ZONE`) at 14000 s (brtf6) or 21000 s (p15n), compared with the healthy run: how far the zone moves away from its peer, and how far from its own healthy trace. Files `opt_sanity_m1.csv`, `opt_sanity_m3.csv`.
- M1: the largest shift of (zone minus peer) is 41 to 94 C in every one of the 9 runs (for example nominal middle zone +75 C, slow bottom zone -94 C, p15n middle zone +82 C), still 22 to 79 C one hour later in 8 of 9. Two of the nine runs (p15n middle zone and top zone) ended in a trip.
- M3 (oracle): 34 to 90 C in every run, 2 to 37 C one hour later (nominal bottom zone -2 C, but +55 C after two hours). One run (p15n top zone) ended in a trip.
- So with either model the ride-through follow does not hold a healthy zone within a few degrees. The reason is the open loop: a copied duty with one constant ratio cannot follow the zones' different thermal masses (the bottom zone has twice the capacity of the middle one in this plant) and the coupling. I did not find a model that passes this check, so C is measured with M1 (the realistic one) and with M3 (the best ratio I could build), and both are reported.

### 9.3 The 420 fault rows (and the other fault sets): B and C against A1
"Changed" means any difference in end state, end second, peaks or cones. Rule 1 is the study rule on the worst zone (section 2: worse when a zone is over-fired by more than 0.35 cone and more than 0.35 above its A value, or the most negative zone falls more than 0.35 lower; better when the largest absolute cone is smaller by more than 0.35). Rule 2 is per zone: worse when ANY zone ends more than 0.35 cone further from plan than under A. Separate counts: rows where any zone ends over +0.35 and was not over +0.35 under A, and rows where any zone ends under -0.35 and was not under A.

Option B (zone off), against A1, fault rows:
| class | rows | hand-off rows = changed | rule 1 better / same / worse | rule 2 worse | new over-fired zone | new under-fired zone | new end DONE | new fault g4 / g1 |
|---|---|---|---|---|---|---|---|---|
| slide | 126 | 21 | 16 / 5 / 0 | 0 | 0 | 0 | 11 | 5 / 5 |
| noisy stuck | 84 | 11 | 3 / 8 / 0 | 0 | 0 | 0 | 6 | 5 / 0 |
| detached | 42 | 2 | 0 / 2 / 0 | 0 | 0 | 0 | 1 | 1 / 0 |
| pulled, frozen, welded relay, K4 open | 168 | 0 | | | | | | |
| total | 420 | 34 | 19 / 15 / 0 | 0 | 0 | 0 | 18 | 11 / 5 |

Option C (true follow, M1), against A1, fault rows:
| class | rows | hand-off rows = changed | rule 1 better / same / worse | rule 2 worse | new over-fired zone | new under-fired zone | new end DONE | new fault g4 / g1 |
|---|---|---|---|---|---|---|---|---|
| slide | 126 | 21 | 6 / 1 / 14 | 9 | 9 | 0 | 20 | 1 / 0 |
| noisy stuck | 84 | 11 | 5 / 2 / 4 | 3 | 2 | 0 | 11 | 0 / 0 |
| detached | 42 | 2 | 1 / 1 / 0 | 0 | 0 | 0 | 2 | 0 / 0 |
| pulled, frozen, welded relay, K4 open | 168 | 0 | | | | | | |
| total | 420 | 34 | 12 / 4 / 18 | 12 | 11 | 0 | 33 | 1 / 0 |

Option C with the oracle model M3, against A3: 34 changed, rule 1 14 / 4 / 16, rule 2 worse 11, new over-fired zone in 10 rows, none under, 34 end DONE. The model quality does not change the picture.

The other sets, for each option: dead element (36 rows, A1 / B1 / C / X): 0 hand-offs, 0 rows change. Weak element (36 rows): 1 row changes in every option (section 9.6). The 48 extra weak-element rows: 0 hand-offs, 0 rows change. Healthy sets (59 + 53 + 48 = 160 rows): 0 hand-offs, 0 rows change for B and for C, every field equal to A (the old 22-row lead back-off sweep was not rerun, see Not run).

Record of the 2026-12-23 condition (zone off, no model anywhere, mode B against pinned A): 36 of 420 rows change, rule 1 19 better, 17 same, 0 worse, 19 DONE, 12 fault g4, 5 fault g1. The 36 include the 2 pulled rows the earlier note described. It is the same number as the old "36 of 420" and shows what that measurement really was.

What changed in the end state. Under A every one of the 34 hand-off rows ends in a guard 4 fault at the trip second. Under B 18 end DONE, 11 fault in guard 4 and 5 in guard 1 later (median 5575 s later), and in 19 of 34 rows a second zone is handed off. Under C 33 end DONE and 1 ends in guard 4; no second hand-off happens. The first zone handed off is the injected zone in all 34 rows for every option, so the right zone is always the one that trips first. The firing under B ends a median 5080 s after the A fault second for DONE rows. Under C the end is a median 5037 s later (all 34 rows).

### 9.4 Every changed row, cone per zone
Cones bottom / middle / top at cone 6, `*` marks a handed-off zone, end: `done`, `fg4` fault guard 4, `fg1` fault guard 1, then the end second. A here means A1. Rows with a hand-off, all of them (34 fault rows and the one weak-element row). The full CSV with peaks and the X column is `opt_side_by_side.csv`; the long form with deltas per zone and the two rules per row is `opt_changed_rows.csv`.
| row: schedule, injected zone, fault, parameter, injected from (C) | A end, s | A cones bot / mid / top | B end, s | B cones | C end, s | C cones |
|---|---|---|---|---|---|---|
| brtf6nom z1 nstuck 10 1000 | fg4 17947 | -5.90 / -2.92 / -5.22 | done 30891 | -0.48 / -2.79* / -0.34 | done 29051 | -0.63 / +6.26* / -0.37 |
| brtf6nom z1 slide 1.0 900 | fg4 23608 | -1.34 / +6.12 / -1.23 | done 26626 | -0.02 / +6.22* / -0.50 | done 26778 | -0.02 / +7.84* / -0.51 |
| brtf6nom z2 nstuck 10 1000 | fg4 18123 | -5.96 / -5.23 / -3.59 | done 28761 | -0.53 / -0.40 / -3.49* | done 33687 | -0.49 / -0.39 / +0.92* |
| brtf6nom z2 nstuck 10 1100 | fg4 36120 | -2.03 / -1.23 / +9.00 | done 38257 | -1.13 / -0.41 / +9.00* | done 38240 | -1.14 / -0.40 / +9.00* |
| brtf6nom z2 slide 1.0 1000 | fg4 25014 | -2.03 / -1.89 / +3.70 | done 29986 | -0.55 / -0.53 / +3.80* | done 31108 | -0.40 / -0.49 / +7.11* |
| brtf6nom z2 slide 1.0 900 | fg4 25441 | -3.46 / -2.66 / +3.03 | done 29453 | -1.17 / -0.49 / +3.12* | done 29437 | -1.20 / -0.46 / +5.87* |
| brtf6slow z0 detached 0 1000 | fg4 18122 | -6.86 / -5.78 / -6.04 | fg4 23499 | -6.61* / -2.76 / -3.24 | done 36326 | -1.24* / -0.49 / -0.37 |
| brtf6slow z0 nstuck 10 1000 | fg4 20233 | -5.24 / -3.75 / -4.47 | fg4 26005 | -5.01* / -2.41 / -2.71 | done 36986 | -1.20* / -0.52 / -0.36 |
| brtf6slow z0 nstuck 10 1100 | fg4 29733 | -2.77 / -1.74 / -1.86 | fg4 33730 | -2.64* / -1.18 / -1.21 | done 38246 | -1.13* / -0.50 / -0.35 |
| brtf6slow z0 nstuck 40 1000 | fg4 18715 | -6.27 / -4.99 / -5.44 | fg4 23444 | -6.02* / -2.70 / -3.23 | done 37586 | -1.29* / -0.50 / -0.38 |
| brtf6slow z0 slide 0.3 1000 | fg4 33861 | +1.73 / -0.87 / -0.89 | done 36097 | +1.90* / -0.48 / -0.41 | done 36034 | +2.38* / -0.46 / -0.41 |
| brtf6slow z0 slide 0.6 1100 | fg4 29774 | -0.36 / -1.57 / -1.75 | done 34962 | -0.25* / -0.41 / -0.40 | done 35885 | +0.61* / -0.45 / -0.39 |
| brtf6slow z0 slide 1.0 1100 | fg4 26710 | -1.29 / -2.16 / -2.41 | fg1 36100 | -1.17* / -0.85* / -0.79 | fg4 28292 | -0.92* / -1.90 / -2.11 |
| brtf6slow z1 nstuck 10 1100 | fg4 49352 | -1.84 / +2.76 / -1.88 | fg4 54505 | -1.28 / +2.77* / -1.46* | done 54701 | -0.54 / +3.30* / -0.54 |
| brtf6slow z1 slide 0.3 900 | fg4 31197 | -1.42 / +1.37 / -1.47 | done 35664 | -0.80 / +1.41* / -1.01* | done 34396 | -0.52 / +2.62* / -0.48 |
| brtf6slow z1 slide 0.6 1000 | fg4 26021 | -2.46 / -0.36 / -2.49 | fg4 31341 | -1.58 / -0.33* / -1.81* | done 31085 | -0.44 / +1.93* / -0.46 |
| brtf6slow z1 slide 0.6 1100 | fg4 28289 | -1.95 / -0.13 / -1.98 | fg1 32390 | -1.34 / -0.10* / -1.46* | done 32336 | -0.50 / +1.97* / -0.53 |
| brtf6slow z1 slide 0.6 900 | fg4 24342 | -3.02 / -0.65 / -2.45 | fg1 28984 | -1.94 / -0.62* / -1.85* | done 28798 | -0.72 / +1.84* / -0.60 |
| brtf6slow z1 slide 1.0 1000 | fg4 23673 | -4.35 / -2.00 / -4.32 | fg4 31978 | -2.87 / -1.96* / -3.07* | done 33333 | -0.53 / +0.87* / -0.55 |
| brtf6slow z1 slide 1.0 1100 | fg4 25009 | -2.84 / -1.16 / -2.88 | fg1 29658 | -2.01 / -1.12* / -2.11* | done 30372 | -0.55 / +1.37* / -0.57 |
| brtf6slow z1 slide 1.0 900 | fg4 21613 | -4.94 / -2.16 / -4.09 | fg1 27442 | -2.90 / -2.12* / -2.80* | done 27902 | -0.74 / +1.54* / -0.53 |
| brtf6slow z2 detached 0 1100 | fg4 22937 | -3.44 / -2.74 / -3.27 | done 26379 | -3.41 / -2.73 / -3.23* | done 26379 | -3.41 / -2.73 / -3.23* |
| brtf6slow z2 nstuck 10 1000 | fg4 34842 | -5.26 / -4.39 / -1.00 | fg4 43422 | -1.39 / -1.60* / -0.99* | done 39294 | -2.44 / -0.67 / -0.23* |
| brtf6slow z2 nstuck 10 1100 | fg4 45891 | -1.03 / -1.12 / +1.75 | done 51186 | -0.15 / -0.28* / +1.76* | done 49187 | -0.39 / -0.44 / +1.91* |
| brtf6slow z2 nstuck 40 1100 | fg4 22923 | -3.42 / -2.73 / -3.27 | done 30192 | -1.08 / -1.35* / -3.23* | done 29765 | -0.62 / -0.60 / -1.75* |
| brtf6slow z2 slide 0.3 1000 | fg4 30480 | -1.53 / -1.25 / -0.07 | done 34355 | -0.52 / -0.38 / -0.05* | done 32786 | -1.00 / -0.40 / +0.80* |
| brtf6slow z2 slide 0.3 900 | fg4 29815 | -2.10 / -1.77 / -0.33 | done 35623 | -0.54 / -0.60* / -0.32* | done 32752 | -1.24 / -0.42 / +0.52* |
| brtf6slow z2 slide 0.6 1000 | fg4 26220 | -3.24 / -2.44 / -1.29 | done 32850 | -0.85 / -0.96* / -1.26* | done 30106 | -1.52 / -0.42 / -0.16* |
| brtf6slow z2 slide 0.6 1100 | fg4 28289 | -2.26 / -2.13 / -1.21 | done 34936 | -0.73 / -0.93* / -1.19* | done 33982 | -0.50 / -0.52 / -0.77* |
| brtf6slow z2 slide 0.6 900 | fg4 25250 | -4.26 / -3.47 / -1.79 | fg4 33435 | -1.20 / -1.44* / -1.76* | done 30090 | -1.64 / -0.42 / -0.30* |
| brtf6slow z2 slide 1.0 1000 | fg4 22689 | -4.64 / -3.82 / -2.76 | fg4 30880 | -1.27 / -1.56* / -2.72* | done 27700 | -1.66 / -0.42 / -0.62* |
| brtf6slow z2 slide 1.0 1100 | fg4 25213 | -2.79 / -2.47 / -2.16 | done 31879 | -0.87 / -1.10* / -2.13* | done 31145 | -0.63 / -0.61 / -1.28* |
| brtf6slow z2 slide 1.0 900 | fg4 21912 | -6.47 / -5.67 / -3.68 | fg4 33049 | -2.04 / -2.43* / -3.64* | done 32711 | -0.57 / -0.58 / -1.82* |
| p15s z2 nstuck 10 1100 | fg4 60279 | -2.10 / -1.94 / +2.73 | done 64495 | +0.29 / -0.05 / +2.74* | done 63835 | -0.11 / +0.13 / +3.13* |
| weak brtf6slow z2 weak 0.6 1000 | fg4 19915 | -6.44 / -5.61 / -6.35 | fg4 30998 | -2.28 / -2.67* / -6.33* | done 30637 | -0.44 / -0.49 / -5.04* |

Reading the table. Under B no zone ends further from plan than under A (the largest decrease of any zone cone is 0.00, the cone is accumulated heat work and cannot fall). B never creates an over-fire. Under C the handed-off zone over-fires: 18 zone rows end more than 0.35 cone over and more than 0.35 higher than under A; the largest rises are brtf6nom z1 stuck 10 C from 1000 C, middle zone -2.92 to +6.26 cone (true peak 1296 C), brtf6nom z2 stuck 10 C from 1000 C top zone -3.59 to +0.92 (that one is closer to plan), brtf6slow z1 slide 1.0 from 900 C middle -2.16 to +1.54, brtf6nom z2 slide 1.0 from 1000 C top +3.70 to +7.11 (true peak 1312 C), brtf6nom z2 slide 1.0 from 900 C top +3.03 to +5.87. Zone rows over +0.35 among the handed-off zones: 9 under A, 9 under B, 20 under C (35 handed-off zone rows).

### 9.5 Over-fire and peaks
Largest values in rows with a hand-off, handed-off zone and the other zones, the A1 value of the same row in brackets:
| option | handed-off zone, largest cone | handed-off zone, largest true peak above the healthy plan peak | other zones, largest cone | other zones, largest peak above plan peak |
|---|---|---|---|---|
| B | +9.00 (+9.00), brtf6nom z2 stuck 10 C from 1100 C | +106 C (+106) same row | +0.29 (p15s z2 stuck 10 C from 1100 C) | +26 C (brtf6nom z1 slide 1.0 from 900 C, zone 0) |
| C | +9.00 (+9.00) same row | +119 C (+106) same row | +0.13 | +27 C (brtf6slow z2 slide 0.6 from 1000 C, zone 1) |
The +9.00 row is an over-fire that exists before the trip: the stuck reading makes the controller heat the zone until the guard ends it, and neither option adds to it by more than 13 C of peak under C. The largest over-fire of any row of the study is +13.77 cone (p15n z0 stuck 10 C from 1100 C) and it is the same under every option because no hand-off happens there. Over all rows of the fault, dead and weak sets the largest true peak above the healthy plan peak is +187 C (the same row) under every option.
Largest peak rise against A1 in any zone: B +168 C (brtf6nom z2 stuck 10 C from 1000 C, bottom zone, -161 to +7 against the plan peak, toward plan) and C +212 C (brtf6slow z2 slide 1.0 from 900 C, bottom zone, toward plan). Largest peak rise of a handed-off zone: B +95 C, C +148 C.

### 9.6 Genuinely weak element, thermocouple correct (the owner's top zone case)
The weak-element set (36 rows: schedule brtf6nom or brtf6slow, zone 0, 1 or 2, element at 0.6, 0.4 or 0.2 of its power from 1000 C or from the hold) plus the 48 extra rows. Only one of the 84 weak-element rows reaches a guard 4 hand-off in any option: brtf6slow, top zone at 0.6 of its power from 1000 C. Under A the 84 rows end DONE in 34, guard 1 fault in 19, guard 4 fault in 17 and finished short in 14. The 17 guard 4 faults except that one are not handed off by any option (a follow condition is not met; I did not trace which one per row). Every one of the 12 top-zone rows of the first set is listed below; the other 24 rows (zones 0 and 1) and the 48 extra rows are equal under every option and are in the CSV.
| weak top zone row (schedule, fraction of power, from) | end under A | end s | cones bot / mid / top under A | B, C, X equal A? |
|---|---|---|---|---|
| brtf6nom 0.2 from 1000 | fault g1 | 16115 | -7.35 / -6.57 / -7.06 | yes |
| brtf6nom 0.2 from hold | done | 21812 | -1.21 / -0.45 / -0.46 | yes |
| brtf6nom 0.4 from 1000 | fault g1 | 16115 | -7.31 / -6.53 / -6.97 | yes |
| brtf6nom 0.4 from hold | done | 21812 | -1.21 / -0.45 / -0.46 | yes |
| brtf6nom 0.6 from 1000 | done | 22362 | -1.21 / -0.46 / -3.76 | yes |
| brtf6nom 0.6 from hold | done | 21812 | -1.21 / -0.45 / -0.46 | yes |
| brtf6slow 0.2 from 1000 | fault g1 | 17737 | -7.34 / -6.54 / -6.93 | yes |
| brtf6slow 0.2 from hold | done | 36153 | -0.40 / -0.47 / -0.37 | yes |
| brtf6slow 0.4 from 1000 | fault g1 | 17737 | -7.32 / -6.52 / -6.88 | yes |
| brtf6slow 0.4 from hold | done | 36153 | -0.40 / -0.47 / -0.37 | yes |
| brtf6slow 0.6 from 1000 | fault g4 | 19915 | -6.44 / -5.61 / -6.35 | no, see the table above |
| brtf6slow 0.6 from hold | done | 36153 | -0.40 / -0.47 / -0.37 | yes |

The one row that changes (weak top zone 0.6 from 1000 C, true cones bottom / middle / top, `*` handed-off):
- A: fault guard 4 at 19915 s, -6.44 / -5.61 / -6.35 (all zones stopped near 1000 C: the other zones are held at the weak zone's pace by the ramp lock).
- B: the top zone is handed off at 19915 s with heat off, then the middle zone is handed off at 29183 s; fault guard 4 at 30998 s, -2.28 / -2.67* / -6.33*. Better than A, not DONE.
- C (M1): the top zone is handed off at 19915 s, the other zones carry on, DONE at 30637 s, -0.44 / -0.49 / -5.04*. The top zone stays at 1038 C (it is weak and cannot climb); the other two reach the plan. With M3 (X): DONE at 30217 s, -0.45 / -0.48 / -4.98*.
- So on the one weak-element row that hands off, C is the better option and B is only partly better. This is one row. It is the only evidence in the study about a real weak element behind a correct thermocouple, and the case where a follow is useful because the zone is NOT hot.
When a zone is truly weak the follow cannot heat it more (its element is the limit), so C costs nothing there. The danger of C is the other case.

### 9.7 Thermocouple wrong (slide, stuck low, detached)
All 34 hand-off rows of the fault set are these classes, and in all 34 the first zone handed off is the injected one. Under A the injected zone is over-fired by more than 0.35 cone at the trip in 9 of the 34 rows and under-fired in the others. For that zone:
- B: the cone change against A1 has median +0.04 and maximum +0.25; zone rows over +0.35: 9 before and 9 after. The zone's heat is off after the hand-off, so it cannot be driven further. The over-fire it already had when guard 4 tripped stays.
- C (M1): median +1.58 cone, maximum +9.18; zone rows over +0.35: 9 before, 20 after. The follow is an open-loop copy of a peer's duty and ignores the zone's real state, so it keeps heating the zone. I did not trace the duty per row. M3 gives median +1.42, maximum +6.68, 19 zone rows over.
- The other zones gain under both options (the largest gain of one other zone: B 5.4 cone closer to plan, C 6.0).

### 9.8 Does B ever end worse in a way that matters, and does C heat a dead zone?
- B against A1: in none of the 35 changed rows (34 fault rows and the weak row) does any zone's cone fall below its A1 value (maximum decrease 0.00, rule 2 worse 0, rule 1 worse 0). A zone cannot end colder than under A because the cone is accumulated heat and A ends the firing at the trip. What B can do is end in a later fault: 16 of 34 rows (11 guard 4, 5 guard 1), median 5575 s after the A fault, with the zone heat off.
- C and dead zones: K4 open 42 rows (under A 25 guard 1 faults, 17 guard 4), dead element 36 rows (`RX_FAULT=dead`; 20 guard 1, 16 guard 4), welded relay 42 (36 guard 3, 6 DONE), frozen 42 (33 guard 8, 8 guard 112, 1 guard 1): 0 hand-offs in B, C and X, 0 rows changed. Where guard 4 ends such a row it stays the fault: the follow condition needs the zone's own current proven live, and a dead or open zone has none (the earlier variant study found the same). C does not heat a zone with a dead element or an open contactor in any measured row. Not tested: a contactor dead on one phase (the sim has no per-phase model).

### 9.9 Limits of this measurement
- One kiln model (owner_real nominal and slow, 3 zones), the built-in brtf6 schedule and cone 6 plan 15 (h10); J7 is zone 1. The project notes of 2026-12-19 record that this sim heats about 3 times faster than the real kiln (cold rate 6 to 7 C/min measured). Not re-measured here; it moves the ramp-lock and drift timing, so the times in this section do not transfer.
- The ride-through model table is separate from the trunk model on the brtf6 rows, so A, B and C differ in the hand-off alone. On a real kiln a stored model also drives the feed-forward and the start gains; that is the p15 rows' situation (their trunk has the model). A full-model brtf6 run (trunk and ride-through) was not made.
- The follow ratio does not hold a healthy zone near its peer (section 9.2). With the ratio from the models C is an open-loop copy and its handed-off zone can over-fire or under-fire by tens of degrees whatever the model.
- 12 pulled rows change with a model in the existing lost-thermocouple ride-through (A against A1, for example brtf6slow z0 pulled from 1000 C fault guard 4 becomes DONE). That is the existing feature, not the hand-off, and it applies to every option equally; it is outside this decision.
- The hand-off in B is the same code path as C up to the duty. Production code for B was not written or unit tested; only the host switch exists.
- Cone scoring is cumulative heat work at the sensor node at the end of the hold, so a zone that is switched off cannot show a lower cone than it had; a zone left cold shows in the peak and in the end state.

### 9.10 Recommendation
Choose B (zone off) over A and over C, if the owner wants the firing to carry on at all; keep A (the fault) if the owner will not accept a firing that runs for hours on a zone nobody can explain.
Reasons, all measured here:
- B is the only option that never made any zone worse in any of the 35 changed rows (rule 1 worse 0, rule 2 worse 0, no zone more over-fired, none more under-fired, no peak higher than under A). It improves 19 of 34 fault rows by the study rule (the other zones keep heating) and the weak-element row partly.
- C over-fires the handed-off zone: 11 rows with a newly over-fired zone, up to +6.26 cone (peak 1296 C) from a zone that was under-fired under A, and 20 of 35 handed-off zone rows over +0.35 against 9. The project rule treats over-firing as bad as under-firing. C is better only where the zone is truly weak (one row measured, top zone -5.04 against B's fault); where the thermocouple reading is wrong, which is all 34 changed fault rows, it moves the injected zone into over-fire in 11 of them (a zone that was under-fired at the trip becomes over-fired). The follow ratio that is supposed to prevent it does not hold a healthy zone (9.2), with the autotune models or with a hindsight model.
- The cost of B is time and a later fault: the firing runs a median 1.4 to 1.6 hours longer than A with the zone off, 16 of 34 rows still end in a fault (later), and 19 of 34 hand off a second zone, after which the last working thermocouple faults at the next trip.
- If the owner's own weak top zone matters most: in the single weak-element row measured, C gives DONE with the other zones at plan; B gives a later fault with the other zones at -2.3 and -2.7 cone. That is one row, with the weak zone shown at -5 to -6 cone either way, so it does not outweigh the 11 over-fire rows. A middle path that the data does not exclude and that was NOT measured: C only when the current evidence says the element is weak but alive (own current proven at a reduced level), B otherwise.
The decision stays with the owner. The page text for B would have to say the zone's heat is off, not that it follows another zone.

### 9.11 Not run
- Target build, stack measurement, flash, kiln, bench.
- Production code, unit tests and the page and LCD text for option B (only the host switch exists).
- A brtf6 run where the trunk also carries the model (feed-forward on).
- The 22-row lead back-off sweep (it needs the C10W prototype build; the production build refuses its switch).
- Kiln sizes other than owner_real, one-zone and two-zone kilns, a different plan cone, the continue-on-zone-trip policy, power-loss resume.
- A contactor dead on one phase; a thermocouple that recovers after the hand-off (the hand-off latches).
- `run_all_checks`, `land.ps1`, any push.

## 10. g4true: when may the hand-off happen? Eligibility study, 2026-12-24
Phase 1 (measure and recommend). Simulation only; no board, no kiln, no production code. The owner chose true follow on 2026-12-24 (after section 9). The task here: find, from evidence the executor has at the trip, a rule that keeps the useful hand-offs and removes the worse and over-fired rows of option C; every other trip keeps today's fault. Worktree `C:\wt\g4true_*` at origin/dev cadbcf949. Data and scripts: `docs/sim/data/g4follow/true_*`.

### 10.1 Setup and reproduction (measured)
- Both patches (`g4follow_unlanded.patch.txt`, `g4opt_harness.patch.txt`) apply to dev cadbcf949 with `git apply`, no conflict, test-file hunks included, although dev moved (finshort, atrelay, atplan, atrelayl2). `sim_realexec` builds and its self-check passes (all pins unchanged, including brtf6slow 10.043 h and the guard 4 row at 33861 s).
- Reproduction of section 9: A1 (dev plus the autotune ride-through model) and C (true follow) were rerun on all 420 fault rows. Every row equals the committed `opt_A1_faults.csv` / `opt_C_faults.csv` in end, end second, three peaks, three cones, hours (420 of 420 each; files `true_repro_A1_faults.csv`, `true_repro_C_faults.csv`; the CSVs contain every row twice because a mistaken second launch wrote the same files, the two copies are identical apart from two empty trip columns). Option C changes the 34 rows of section 9; with the weak-element row that is 35 hand-off rows. Scoring on those 35 rows reproduces section 9 exactly: 13 better (12 plus the weak row), 4 same, 18 worse, 12 rows with a zone more than 0.35 cone further from plan, 11 rows with a newly over-fired zone, largest +6.26 cone, 34 end DONE. No difference found.
- Harness addition (scratch, `true_harness.patch.txt`, applies on top of the two patches; host only, default off, refused by the self-check): per-second history of every zone (reading, true sensor node, executor duty, CT amps); `RX_ELDIAG=1` writes one `G4TRUE_DIAG` line at every hand-off attempt (the evidence at the trip); `RX_ELIG=<mask>` with `RX_ELP=<constants>` is the eligibility hook that `g4follow_try` calls before `ridethru_try_enter` (a veto returns false, so the trip proceeds exactly as option A); `RX_RATIOCAP=<x>` caps the follow ratio; `RX_MAXHITS=<n>` caps hand-offs. A veto or cap can only change rows that hand off, and option C hands off only in the 35 rows, so candidates were measured on those 35 rows (`true_jobs_hand35.txt`); the recommended rule was also run on all 8 sets (10.5). Hook off, the 35 rows equal option C field for field.

### 10.2 Classification of the 35 hand-off rows (measured)
Evidence taken at the trip tick, from `true_diag_lines.txt` (`true_rows.csv` has every row; `true_rows.py` makes it). "True" is the plant's sensor node, which the executor cannot see. Zone numbering 0 bottom, 1 middle (J7 zone), 2 top.

| group | rows | better / same / worse (rule 1) | rows with a newly over-fired zone | true minus peers at the trip (C) | model ratio used | own current / peers' current at the trip |
|---|---|---|---|---|---|---|
| z0 detached (brtf6slow, 1000 C) | 1 | 1 / 0 / 0 | 0 | -36 | 0.96 | 14.0 / 14.0 A |
| z0 noisy stuck (3 rows, brtf6slow) | 3 | 3 / 0 / 0 | 0 | -39 to -17 | 0.93 to 0.95 | 14.0 / 14.0 |
| z0 slide (3 rows, brtf6slow) | 3 | 0 / 1 / 2 | 1 | +62 to +65 | 0.93 to 0.96 | 14.0 / 14.0 |
| z1 noisy stuck (brtf6nom 1000, brtf6slow 1100) | 2 | 0 / 0 / 2 | 1 | +82, +96 | 1.06 to 1.07 | 14.0 / 14.0 |
| z1 slide (8 rows) | 8 | 0 / 0 / 8 | 6 | +82 to +170 | 1.05 to 1.10 | 14.0 / 14.0 |
| z2 noisy stuck (6 rows) | 6 | 2 / 2 / 2 | 1 | +22 to +192 | 1.17 to 1.22 | 14.0 / 14.0 |
| z2 slide (10 rows) | 10 | 6 / 0 / 4 | 2 | +49 to +179 | 1.18 to 1.23 | 14.0 / 14.0 |
| z2 detached (brtf6slow 1100) | 1 | 0 / 1 / 0 | 0 | +47 | 1.50 | 14.0 / 0.0 (peers off in the 120 s window) |
| z2 weak element 0.6 (brtf6slow, from 1000 C) | 1 | 1 / 0 / 0 | 0 | -17 | 1.18 | 8.4 / 14.0 |
| total | 35 | 13 / 4 / 18 | 11 | | | |

What the executor sees at the trip, row by row (all quoted from the diag lines):
- The zone is at its rail (executor duty 1.00 averaged over the last 10 min in all 35 rows); the peers' mean duty over the same time is 0.27 to 1.00.
- Current: every one of the 34 fault rows shows 14.0 A on, 0.0 A off (`ctOffMax` 0 in all 35), the same as the peers. Only the weak-element row differs: 8.4 A against 14.0 A.
- Reading against the peers' mean at the trip: -62.7 to +8.6 C (the two detached rows hundreds of degrees below). True temperature minus reading: +10 C (z0 noisy stuck 10 C from 1100 C) to +239 C (z2 stuck 10 C from 1100 C) in the 31 non-detached fault rows; true minus peers' true -39 to +192 C.
- Reading shape over the last 10 min: noisy stuck rows are dead flat (slope 0.00, sd 0.17 C, range 0.6 C); slide rows fall 0.14 to 0.46 C/min (sd 0.25 to 1.3) except two z0 slides that still rise (+0.08, +0.11); detached rows show a step of 370 to 450 C; the weak-element row reads like a slow slide (slope -0.13 C/min, sd 0.38, range 1.5 C). The reading alone cannot tell the weak row from the slides at 0.3 C/min (slope -0.14, sd 0.42, range 1.6).
- No row hands off a second zone (one hand-off each). So "a second hand-off later" explains none of the worse rows.

Why each worse row gets worse (measured causes):
- All 18 worse rows are false-low readings on a working element: the zone is truly 43 to 179 C hotter than its peers when it is handed off (and 60 to 240 C above its own reading). A copied peer duty keeps heating a zone that is already hot, so it ends over-fired: 11 rows cross +0.35 cone for the first time (zone cone dev -> C): brtf6nom z1 stuck 10 from 1000 C -2.92 -> +6.26, brtf6nom z2 stuck 10 from 1000 C -3.59 -> +0.92, brtf6slow z0 slide 0.6 from 1100 C -0.36 -> +0.61, brtf6slow z1 slide 0.6 from 900 / 1000 / 1100 C -0.65 -> +1.84, -0.36 -> +1.93, -0.13 -> +1.97, brtf6slow z1 slide 1.0 from 900 / 1000 / 1100 C -2.16 -> +1.54, -2.00 -> +0.87, -1.16 -> +1.37, brtf6slow z2 slide 0.3 from 900 / 1000 C -0.33 -> +0.52, -0.07 -> +0.80. 7 more rows were over-fired already and rise further: brtf6nom z1 slide 1.0 from 900 C +6.12 -> +7.84, brtf6nom z2 slide 1.0 from 1000 / 900 C +3.70 -> +7.11, +3.03 -> +5.87, brtf6slow z0 slide 0.3 from 1000 C +1.73 -> +2.38, brtf6slow z1 stuck 10 from 1100 C +2.76 -> +3.30, brtf6slow z1 slide 0.3 from 900 C +1.37 -> +2.62, p15s z2 stuck 10 from 1100 C +2.73 -> +3.13.
- The open-loop model ratio adds to it but is not the cause: ratio 1.05 to 1.10 (z1) and 1.17 to 1.23 (z2) push the copied duty 5 to 23 percent above the peer's, while z0 rows with ratio 0.93 to 0.96 (below 1) are worse too (2 slide rows, zone cone +0.65 and +0.97 higher than dev). Capping the ratio at 1 removes one worse row only (10.4).
- The better fault rows split in two kinds. Four z0 rows (3 noisy stuck, 1 detached) are zones that really lag their peers (true -39 to -17 C and -36 C): following helps the zone itself. The 8 better z2 rows (2 noisy stuck, 6 slide) are better by the study rule because the other zones keep heating (cones -4 to -6 become -0.4 to -0.6) while the handed-off zone ends under +0.35 (its cone -0.16 to -1.82); the zone was still 22 to 104 C above its peers when handed off, so these rows are not a sign that the follow suits a hot zone, only that the remaining schedule did not over-fire it.
- The weak-element row is the only row where the handed-off zone is truly cold and its element is truly the limit (true 981.8 C against reading 981.9 C). Following costs nothing there; it ends DONE at 30637 s with the zone at -5.04, the others at plan.
- Other fault classes (pulled, frozen, welded relay, K4 open, dead element) never hand off (no current evidence or already in ride-through), as in 9.8.

### 10.3 What separates the one good row from the rest (measured, then argued)
Measured: the only quantity in the trip evidence that differs between the weak-element row and all 34 false-reading rows is the zone's own on-current against the live current of its peers: 8.4 A against 14.0 A (0.60) for the weak row, 14.0 against 14.0 (1.00) in every false-reading row. Reading shape, reading against peers, tracking history, step history and the duty ratio do not separate them (10.4).
Argued, not measured: a weak or worn element draws less current (power is proportional to current at fixed supply), so lower current than the peers is physical evidence of "the heat input is the limit"; a zone drawing as much as its peers and still not climbing is better explained by a reading that is wrong, and a follow then keeps heating a hot zone. In the simulation all three elements are equal (14 A); a real kiln has zones of different current. That is why the rule is stated against the live peers' current and not against any stored normal current (the project rule against using a stored normal current as a ratio is respected: the comparison uses only this run's live window means), and the owner should still know the rule leans on equal-ish zones.

### 10.4 Candidate rules and bounds (measured on the 35 hand-off rows; commands in 10.7)
Better / same / worse is the study rule against option A (A1). "Over" counts rows where a zone ends over +0.35 cone and was not over +0.35 under A; "max over" is that zone's cone. "Rows" counts hand-off rows (of the 34 fault rows plus the weak row). Raw files `true_cand_*.csv`, summary `true_candidates.txt`.
| candidate (all keep every other g4follow condition) | hand-off rows | better / same / worse | rows newly over | max over, cone | rows DONE | weak-element row |
|---|---|---|---|---|---|---|
| C as it is (section 9) | 35 | 13 / 4 / 18 | 11 | +6.26 | 34 | DONE at 30637 s, -0.44 / -0.49 / -5.04 |
| hand-off count cap 1 | 35 | 13 / 4 / 18 | 11 | +6.26 | 34 | same (no row hands off twice) |
| ratio cap 1.0 (duty never above the peer's) | 35 | 13 / 5 / 17 | 11 | +6.08 | 34 | DONE, -0.45 / -0.48 / -5.04 |
| ratio cap 0.9 | 35 | 18 / 6 / 11 | 6 | +3.36 | 34 | DONE, top -5.43 |
| ratio cap 0.75 | 35 | 22 / 5 / 8 | 3 | +0.66 | 34 | DONE, top -5.93 |
| ratio cap 0.5 | 35 | 19 / 11 / 5 | 6 | +3.00 | 30 | DONE, top -6.27 |
| ratio cap 0.3 | 35 | 22 / 13 / 0 | 0 | none | 25 | DONE at 65113 s (18 h), top -6.31 |
| ratio cap 0.25 and 0.2 | 35 | 22 / 13 / 0 | 1 | +1.77 | 24 / 22 | fault later, top -6.32 |
| ratio cap 0 to 0.15 (zone heat effectively off) | 35 | 19 / 16 / 0 | 0 | none | 17 | fault later at 30699 s, -2.25 / -2.65 / -6.33 |
| reading tracked its peers 30 and 10 min before the trip (band 25 C, +20 C at 10 min) | 33 | 11 / 4 / 18 | 11 | +6.26 | 32 | kept |
| reading not falling (slope over 10 min at least -0.1 C/min) | 13 | 5 / 2 / 6 | 3 | +6.26 | 13 | lost (slope -0.13) |
| the same at least -0.2 / at least -0.3 | 18 / 26 | 6 / 3 / 9 and 11 / 3 / 12 | 5 / 6 | +6.26 | 17 / 25 | kept |
| reading not dead flat (range at least 1.5 C over 10 min) | 22 | 8 / 2 / 12 | 8 | +1.97 | 21 | kept |
| no 20 C step in the last hour | 31 | 11 / 3 / 17 | 10 | +6.26 | 30 | kept |
| not falling and not flat together | 0 | | | | | lost (fault) |
| reading not below the peers' mean | 4 | 1 / 0 / 3 | 3 | +1.97 | 4 | lost |
| own on-current at least 85 percent of the peers' (a floor-type rule, inverse of the next) | 34 | 12 / 4 / 18 | 11 | +6.26 | 33 | lost |
| own on-current at most 0.85 of the live peers' mean, both at least 1.5 A (rule E) | 1 | 1 / 0 / 0 | 0 | none | 1 | DONE at 30637 s, -0.44 / -0.49 / -5.04 |
- Rule E with the ratio threshold 0.65, 0.70, 0.85, 0.95, 0.99: identical result (1 row, the weak row; every false-reading row has 1.00). Threshold 1.01 lets 34 rows through (13 / 3 / 18, 11 newly over). The data cannot say which value inside 0.65 to 0.99 is best; 0.85 is a midpoint, not a measurement.
- No candidate based on the reading alone (slope, flatness, steps, history, position against peers) reaches 0 worse with the weak row kept. A ratio cap alone does not either: 0.3 reaches 0 worse and 0 newly over but only because the zone is nearly off (that is option B in effect, which the owner declined as a substitute), it is not monotonic (0.2 and 0.25 have one over-fired row at +1.77, 0.5 has 5 worse), and the weak row ends 18 h later with its zone at -6.31, worse than option C's -5.04.
- A "peers over plan" end condition was not built: in every worse row the peers are at or near plan and the over-fire is the handed-off zone's own, which no peer reading shows.

### 10.5 Recommended rule (measured)
Keep every g4follow condition of section 7/8 (drift trip, the climb the only failed finished-short clause, weak-zone release earlier, zone at its rail the whole period, own current proven and recent, no valid peer 150 C below, model for zone and peer, an ordinary firing, a working peer) and add: **hand off only if the zone's own mean on-current over the last 120 s of relay-on samples is at least 1.5 A and at most 0.85 times the mean on-current of the other working zones over the same window, and those zones' own mean is at least 1.5 A.** Otherwise the drift trip faults as today. No cap on the follow ratio, no count cap beyond "a working peer remains". Constants: window 120 s, absolute floor 1.5 A (existing present-current floor), ratio 0.85.
Measured on all sets (same executable, only the rule's env added; `true_E_*.csv` against the committed A files):
| set | rows | rows changed | hand-offs | note |
|---|---|---|---|---|
| fault rows (slide, noisy stuck, frozen, pulled, detached, welded, K4) | 420 | 0 | 0 | all 34 option C hand-offs vetoed, ends equal today's fault |
| dead element | 36 | 0 | 0 | |
| weak element (36 + 36 + 12) | 84 | 1 | 1 | brtf6slow top zone at 0.6 from 1000 C: DONE at 30637 s, -0.44 / -0.49 / -5.04 (fault at 19915 s, -6.44 / -5.61 / -6.35 today) |
| healthy (59 + 53 + 48) | 160 | 0 | 0 | every field equals dev |
Result against the target: 0 rows worse, 0 newly over-fired rows, the weak-element row kept and better, 0 healthy rows changed.
What remains (plainly):
- The rule keeps 1 of the 35 option C hand-offs. The 12 other better rows of option C (the other zones keep heating after a false-low zone is handed off) end in the fault as today; there is no measured rule that keeps them without also keeping the over-fired rows, apart from a near-zero ratio cap (zone effectively off, non-monotonic, see above).
- Today's fault outcomes of the 34 false-reading rows are unchanged: for example brtf6nom z1 stuck 10 from 1000 C still ends at -5.90 / -2.92 / -5.22 cone. Over-fired zones in those rows (9 rows, up to +9.00) are the same as on dev.
- Evidence base for the kept class is one row: the only weak-element row (of 84) that reaches a guard 4 drift trip with the other conditions met. The other 83 never hand off under any option, so this rule's effect on weak elements at other severities (0.2, 0.4, 0.8 of power) or other kilns is argued, not measured (a 0.8 element would pass the 0.85 gate, a mildly worn 0.9 element would not).
- The comparison against live peers assumes zones of similar element current. If a kiln has a zone with a smaller element than its peers, that zone passes the gate even when its element is fine; then a false-low reading on it behaves as option C (over-fire). A zone with a larger element never passes (fault, as today). Real zone-to-zone current spread was not measured. The owner may want to decide whether this is acceptable. Sim noise on the current (the CT here is noiseless) is not modelled.

### 10.6 One-zone and two-zone kilns (owner note, 2026-12-24)
- One thermocouple, one zone: there is no peer. `g4follow_try` requires a working neighbour (`ridethru_pick_neighbor` returns none; `ridethru_try_enter` refuses), and rule E needs the peers' current as well. So a guard 4 trip of the only zone faults exactly as on dev. Confirmed by the unit test in the unlanded patch (`test_g4follow_try`, `test_profile_executor_prestart.c`: "only one working thermocouple left: no hand-off, the trip is escalated as today"), which passes in the rebuilt host test (`kilnctl_host_tests_profile_executor.exe`: 62459 of 62459 checks). Not confirmed by a simulated one-zone row: `sim_realexec` has `NZ = 3` as a compile-time constant and the executor stubs carry three zones; the one-zone kiln of `sim_tube_study.c` (`cfg.plant.zone_count = 1`) is another harness without this executor. A one-zone row in `sim_realexec` was not built.
- Two zones: one hand-off is possible (zone A follows zone B); after it the firing runs on a single working thermocouple, so the next guard 4 trip of zone B (or the first of any other guard that already exists) has no peer and faults. The wording of the rule is therefore: a working peer must exist at the hand-off; no further condition for the count, since the limit is automatic (zones minus one hand-offs). With rule E the single peer's current is the comparison. In a two-zone kiln the hand-off still helps only a weak element, and the firing then depends on one reading with the existing guards as the only protection (as with any lost thermocouple). A two-zone row was not run.

### 10.7 What a production build must still solve (read against dev cadbcf949; nothing built)
- Executor task stack: dev shows 3440 of 3440 B used (zero headroom). The patch's call frame (`g4follow_try`, noinline, in the guard-trip branch of `profile_executor.c`) plus rule E's current comparison add depth. The patch's "unchanged 3440" was measured on 6d0b17483. Re-measure on the new dev tip with `check_executor_task_stack_budget` (`firmware/KilnFW/App/test/check_executor_task_stack_budget.ps1/.py`) and the task creation in `profile_executor.c`; a stack bump is allowed by the owner but must be measured and its DRAM effect checked (`check_kilnfw_dram_bss_budget.ps1`).
- Rule E needs a per-zone window mean on-current that exists on the target. Today `thermal_guard.c` sees only the zone's own current (`g4f_cur`). `profile_executor_state.h` already keeps `ct_norm_drift_a[]` (a window mean, but against the stored normal, which this rule must not use as a ratio); a live 120 s on-current mean per zone (relay-on samples only) is new state: files `profile_executor_state.h`, the CT sampling path in `profile_executor.c`, the gate in `profile_executor_ridethru.c` (`g4follow_try`).
- `sizeof(profile_exec_status_t)` is 1808 and must stay 1808: the patch put the cause in bit 3 of the existing per-zone `ridethru` byte (`profile_executor_status.c`) and `rtg4` replaces `rtj7` in `dashboard_json.c`; re-check the wire/size guards after rebase and after any new state.
- Power-loss resume: the latch is not persisted. A warm start (`profile_executor_plan_warm_start`, `profile_executor_start.c`; ride-through reset in `profile_executor_ridethru.c`) resets ride-through and the weak-zone release, so the zone returns to its own reading and faults after one drift period. With rule E the zone is truly weak, so a decision is needed: accept the fault after resume (documented) or persist the hand-off.
- Page notice: the patch text (`main_page.html`, `test_tc_suspect_ui.js`, `dashboard_json.c`) says "the controller cannot tell why (elements too weak or worn, or a thermocouple reading low or stuck)". Under rule E the cause is known from the current (this zone's element draws less than the others); the text should say that, and must not claim a thermocouple fault. The LCD has no ride-through line.
- Event and decoder: `event_log.h` code 10, `telemetry_format.c/.h`, `telemetry_log.c`, `event_log_decoder.py` and tests: unchanged from the patch; rebase check.
- Tests to add: rule E at both thresholds (just above and below 0.85, floor 1.5 A, peers at 0 A, a single zone), negative-tested with `tools/negtest.ps1`; a `sim_realexec` self-check row for the weak-element hand-off.

### 10.8 Reproduce
Build: `powershell -ExecutionPolicy Bypass -File firmware\KilnFW\App\test\build_host_tests.ps1 -OutDir C:\wt\g4true_out\build -Only sim_realexec` in a worktree with `git apply` of `g4follow_unlanded.patch.txt`, `g4opt_harness.patch.txt`, `true_harness.patch.txt` (in that order, from `docs/sim/data/g4follow/`). Copy the exe to `rx3.exe`. Rows: `bash true_runcand.sh <name> "RX_ELDIAG=1 RX_RATIOCAP=0.3" [jobs]` (uses `opt_runset.sh` / `opt_job.sh`, `WT` = worktree for the plant files); rule E on all sets: `true_runE.sh` (`RX_ELIG=128 RX_ELP=30,25,10,-0.1,10,1.5,20,1.5,0.85,0,0`). Score: `python true_analyze.py true_A1_hand35.csv true_cand_*.csv`; row table: `python true_rows.py true_A1_hand35.csv true_C_hand35.csv <raw dir> true_rows.csv` (raw per-row text was not kept; `true_diag_lines.txt` holds the diag lines).

### 10.9 Not measured
- A simulated one-zone or two-zone kiln row; the target build, stack, flash, kiln; the new page text; power-loss resume.
- Rule E against zones with unequal element current, a noisy CT, an element worn by 10 to 30 percent, or weak elements other than the one row that reaches a guard 4 trip.
- Other plans or cones, J7 other than as zone 1, the continue-on-zone-trip policy; a thermocouple that recovers (the hand-off latches).
- Combinations of reading-shape rules with rule E (rule E alone already reaches the target on the measured rows).
- The note in 10.2 that the better z1/z2 rows end under +0.35 "by luck of the remaining schedule" is an observation of the cones, not a traced cause.
- `run_all_checks`, `land.ps1`, any push.

## 11. g4follow3: as built (production firmware, rule E), 2026-12-24
Host simulation only; no board, no kiln. Worktree `C:\wt\g4follow3_*` on origin/dev cadbcf949 plus the g4true docs commit. Built from the unlanded patch of sections 7 and 8 (`g4follow_try`, "no model, no hand-off", status bit 8 in the `ridethru` byte, `rtg4` in `dashboard_json.c`) with the g4opt harness hook (`RX_RTMODEL`, host only) and rule E from section 10 as ruled by the coordinator (eligibility rule E, with the nameplate normalisation added).

### 11.1 The rule as built (constants in `profile_executor_internal.h`)
The existing g4follow conditions stay (drift trip, only the climb clause failed, weak-zone release earlier, zone at its rail the whole period, own current proven and recent, no valid peer 150 C below, stored model for the zone and the peer it would follow, ordinary firing, a working peer). Added, all from live current only (the stored normal current is never read):
- Window: every executor tick (`guard3_ct_apply`, relay on and a usable CT sample, current at least `G4E_SAMPLE_MIN_A` 0.5 A) feeds a per-zone ring of 12 buckets of `G4F_WIN_BUCKET_S` 10 s (amp-seconds and relay-on seconds): the last 120 s. State `s_exec.g4f_win[]` (104 B per zone, PSRAM). Cleared at run start (`profile_executor_ncn_run_start`), so also on a warm start; a gap of 120 s or more in one tick restarts a zone's window.
- A zone's mean is defined only with at least `G4E_MIN_ON_S` 20 relay-on seconds in the window (the sample-count floor); no CT or too few samples: not eligible.
- Own mean at least `G4E_CUR_FLOOR_A` 1.5 A. Peers = the other working zones (`rt_working_mask`); a peer without 20 relay-on seconds is not compared; every compared peer must reach 1.5 A (one under the floor makes the comparison untrusted: not eligible); at least one compared peer must exist.
- Normalised comparison (every zone involved has `coil_power_w`): (own current / own `coil_power_w`) at most `G4E_WEAK_RATIO_NORM` 0.75 times the mean over the compared peers of (peer current / peer `coil_power_w`). The mains voltage divides out of this ratio (nameplate current = `coil_power_w` / V on both sides), so only `coil_power_w` is read and the executor needs no voltage. If any zone involved has no `coil_power_w` (0; the wizard never sets it, so this is the default on a wizard-only kiln), the plain comparison is used: own at most `G4E_WEAK_RATIO_FALLBACK` 0.65 times the peers' mean current. A mixed set (one nameplate missing) is the fallback. Anything between the old 0.85 and the new thresholds faults as on dev. History: first built with 0.85 in both modes; coordinator ruling H1 (2026-12-24) moved them because 0.85 sits inside normal spread (elements after a partial replacement differ 10 to 20 percent, the current sensor gain is not corrected per channel, supply legs differ by a few percent), and zones of a nameplate-less kiln may have different element wattages. Anchors: the weak-element row measured 8.4 / 14.0 A = 0.60; the weak small-element rows are 0.6 and 0.4 of nameplate.
- One hand-off per firing at most (`rt_g4` of any active zone blocks another; the latch lives until `ridethru_zone_reset` at the next start). A one-zone kiln has no peer and faults as today (unit test); with two zones one hand-off is possible and the firing then runs on one thermocouple (unit test: the other zone's later trip faults).
- Interpretation notes: "no current sensor on the peers" is read as "a peer without samples is not compared, at least one compared peer is needed"; samples under 0.5 A are not on-current samples (the sim study's filter).
Code: `g4f_win_tick`, `g4f_win_mean`, `g4follow_rule_e` (pure), `g4follow_weak_element` (noinline, small frame), the gate call in `g4follow_try` (profile_executor_ridethru.c); the feed in `guard3_ct_apply` (profile_executor.c).

### 11.2 Simulation gates (measured; `sim_realexec` built from the committed tree, mode C against the committed A1 / A rows of section 9; `g4f3_E_*.csv`, `g4f3_cmp.py`)
| set | rows | changed | hand-offs |
|---|---|---|---|
| fault rows | 420 | 0 | 0 |
| dead element | 36 | 0 | 0 |
| healthy (pert 59, alt21 53, matrix 48) | 160 | 0 | 0 |
| weak element (stall 36, weakp15 36, weakstart 12) | 84 | 1 | 1 |
(Table re-run with the H1 thresholds 0.75 / 0.65, section 11.7: identical, `g4f3b_E_*.csv`.) The changed row is brtf6slow z2 weak 0.6 from 1000 C: hand-off at 19915 s, DONE at 30637 s, cones -0.44 / -0.49 / -5.04 (today: fault at 19915 s, -6.44 / -5.61 / -6.35), identical to section 10. 0 rows worse, 0 newly over-fired. Pert, alt21 and matrix equal the section 10 `true_E_*` rows field for field.
New rows (`g4f3_jobs_unequal.txt`; plant element at 0.7 of its power on zone 2, nameplates RX_COIL_W 4000/4000/2800 W; brtf6slow and brtf6nom; faults at 900/1000/1100 C):
- (First build, thresholds 0.85 / 0.85.) Healthy small element (30 percent smaller) with a false-low reading (slide 0.3, slide 1.0, stuck 10 C; 18 rows): with nameplates, 0 hand-offs and every row equals today's outcome (0 changed). Without nameplates (plain comparison, the fallback) 8 of the 18 rows handed off (the 0.7 element passed the 0.85 gate). That was the finding of the Opus review: the fallback is the default on a wizard-only kiln, so H1 lowered the fallback threshold to 0.65 (section 11.7: 0 of 18 remain).
- Weak (0.6 and 0.4 of its own nameplate) small element, 4 rows: all hand off and end DONE (brtf6slow 0.6: 42148 s, cones -0.43 / -0.47 / -5.94; the same with nameplates or without).
- CT noise: Gaussian, fixed seed, on every relay-on sample (`RX_CT_NOISE_A`). 0.3 A rms and 1.0 A rms on the 35 hand-off rows of section 10: the same single hand-off (the weak row, DONE at 30637 s, same cones), 34 false-reading rows 0 hand-offs; 0.3 A on the 18 unequal-element false-reading rows with nameplates: 0 hand-offs, 0 changed; the 4 weak small rows still hand off. The noise is small against 14 A; a CT whose noise is large against its signal near the 1.5 A floor was not simulated.
Harness additions (host only, default off, refused by the self-check): `RX_CT_NOISE_A`, `RX_COIL_W` (nameplates for the stub); the g4opt harness hook stays in the tree (`RX_RTMODEL`, `RX_G4FOLLOW_OFF`).

### 11.3 Budgets (measured on the built ELF, `build_kilnfw_start` through the MCP facade, OK)
- Executor task stack: deepest path 3440 B cumulative, the same value as dev (the new frames are not on the deepest path: `g4f_win_tick` is a leaf, `g4follow_weak_element` is noinline with two 12-byte float arrays and a few scalars); `check_executor_task_stack_budget` OK (honest free 2508 B of 7168 B). No stack bump.
- `.dram0.data` 24866 / 25000 B and `.dram0.bss` 63936 / 65700 B: both unchanged (the new state is in `s_exec`, PSRAM); `check_kilnfw_dram_bss_budget` PASS. httpd 4576 B cumulative unchanged, `check_httpd_task_stack_budget` OK.
- `sizeof(profile_exec_status_t)`: no field added (the cause is bit 3 of the existing `ridethru` byte); the existing size pins in the host tests build and pass.

### 11.4 Power loss, warm start, resume
The latch and the window are not persisted. A resume goes through `profile_executor_run` (run start): `profile_executor_ncn_run_start` clears every window and `ridethru_zone_reset` clears the latch, so the zone returns to its own reading. If it still does not climb it trips guard 4 again after a drift period (600 s, far longer than the window); the first evaluation after the resume has no window yet (fewer than 20 relay-on seconds), a later one has a refilled window and rule E decides again. Unit test: `test_g4f_window_and_rule_e` (run start clears latch and windows, the first trip with an empty window faults, the same zone is handed off again once the window is refilled). Not covered: a real power loss and warm start in the sim (`sim_realexec` has no resume row).

### 11.5 Page notice
`main_page.html` `rideThroughNoteHtml`: "<Zone> is heating weakly (its element draws less current than expected next to the other zones). It now follows <Peer>'s power so the firing can finish. Ware in <Zone> is probably under-fired. Check the element." (past tense after the run ends: "was heating weakly (its element drew less current than expected next to the other zones). It followed <Peer>'s power so the firing could finish. Ware in <Zone> is probably under-fired. Check the element."; "No other zone can be followed, so its heat is off." without a follow). No thermocouple claim, no "cannot tell why". Tests: `test_tc_suspect_ui.js`, `test_dashboard_json.c`.

### 11.6 Tests and what is not covered
Unit tests (`test_profile_executor_prestart.c`): every rule E condition, both nameplate fallbacks, unequal nameplates, missing sensor, the sample floor, the window, the production feed from `guard3_ct_apply`, one hand-off per firing, one and two zone kilns, resume. The sim self-check pins the `g4follow_try` call site in the executor tick. Negative tests: see the list in the commit report.
Not covered: the kiln, any bench; a real CT's noise and offset near the 1.5 A floor; zones whose nameplate `coil_power_w` is wrong (a wrong nameplate defeats the normalisation, the fallback only covers an unset one); element currents that differ for reasons other than size (supply imbalance); weak elements between 0.85 and 1.0 of their nameplate (they fault as today); the 12 better hand-offs of option C that rule E vetoes still fault as today; a thermocouple that recovers (the hand-off latches); the continue-on-zone-trip policy (unchanged, no hand-off); a simulated power loss.

### 11.7 Thresholds 0.75 / 0.65 (coordinator ruling H1, 2026-12-24; host simulation, data `g4f3b_*.csv`, new rows `g4f3_jobs_correct.txt`)
Constants: `G4E_WEAK_RATIO_NORM` 0.75f and `G4E_WEAK_RATIO_FALLBACK` 0.65f (`profile_executor_internal.h`), used in `g4follow_rule_e`. Harness addition (host only, default off, refused by the self-check): `RX_WEAK_LOSS=<f>` scales the heat loss of `RX_WEAK_ZONE` so that with `RX_WEAK_FRAC=<f>` the zone is a correctly sized small element, healthy and balanced.
| set | rows | changed against the reference | hand-offs |
|---|---|---|---|
| fault rows | 420 | 0 | 0 |
| dead element | 36 | 0 | 0 |
| healthy (pert 59, alt21 53, matrix 48) | 160 | 0 | 0 |
| weak element (stall 36, weakp15 36, weakstart 12) | 84 | 1 | 1 |
The one changed row is brtf6slow z2 weak 0.6 from 1000 C, as before: hand-off at 19915 s, DONE at 30637 s. Unequal-element rows (`g4f3b_unequal_C.csv` against `g4f3b_unequal_A1.csv`, dev): 44 rows, 8 changed, all 8 are the weak small-element rows (0.6 and 0.4 of own nameplate, both plants, with and without nameplates): hand-off and DONE. Of the former 8 of 18 no-nameplate false-reading hand-offs, 0 remain.
Correctly sized small element (element power f and heat loss f on zone 2, false-low reading on that zone: slide 0.3, slide 1.0, stuck 10 C, from 900, 1000, 1100 C, brtf6slow and brtf6nom; `g4f3b_correct_C.csv` against `g4f3b_correct_A1.csv`, dev):
| element / loss | mode | rows | hand-offs |
|---|---|---|---|
| 0.7 / 0.7 | with nameplates 4000/4000/2800 W | 18 | 0 (rows identical to dev) |
| 0.7 / 0.7 | no nameplates | 18 | 0 (rows identical to dev) |
| 0.6 / 0.6 | no nameplates | 18 | 14 |
| 0.5 / 0.5 | no nameplates | 18 | 5 |
The 0.6 and 0.5 hand-offs are the documented residual: a correctly sized element at 0.6 or less of its peers' current is below 0.65, so the fallback cannot tell it from a weak one. Against the dev fault outcome: 17 of the 19 end DONE with every cone closer to zero than dev's fault (for example brtf6slow 0.6 slide 1.0 from 900 C: cones -0.86 / -0.79 / -3.55 against -8.53 / -7.74 / -7.42); 2 of the 19 (brtf6nom 0.6 slide 0.3 from 1000 and 1100 C) end DONE with the top zone at +1.99 and +2.02 cone against dev's +1.67 and +1.52 (dev faults there at 48244 and 49794 s, with its top zone already over-fired). With nameplates the same elements are compared normalised and are healthy (not run for 0.6 and 0.5).
CT noise on the current samples (`RX_CT_NOISE_A`), 0.3 and 1.0 A rms: the 35 hand-off rows of section 10 give the same single hand-off (the weak row, same cones); the 8 weak small-element rows still hand off with the same outcomes; the 0.7 / 0.7 rows at 1.0 A rms (36 rows) 0 hand-offs.
Residual risks (also in SAFETY_CASE.md and KNOWN_ISSUES.md): the fallback mode and its 0.65 (a correctly sized small element at 0.6 of its peers or less in a kiln without nameplates is handed off); a wrong nameplate defeats the normalisation; the current sensor gain is not corrected per channel, so a gain mismatch between channels moves the ratio directly; the hand-off needs working peers with live current sensors. Open: the wizard does not ask per-zone element power (ROADMAP follow-up).

## 12. g4climb: does guard 4 fault a weak kiln that has reached its plateau at full duty? (measurement and candidates, 2026-12-25)

Measurement study. No firmware behaviour changed; the only committed code is a default-off host switch `RX_LOSS_X` in `sim_realexec.c` (a smaller kiln: mass, power and heat loss times the same factor) and the drivers in `docs/sim/data/g4climb/`. Dev tip a5f06758b, real-executor harness (docs/sim/REALEXEC_HARNESS.md). Everything below is simulation on the owner-kiln plant (docs/sim/OWNERKILN_MODEL.md); nothing was run on a kiln or a board. What is measured: the production executor and thermal guards compiled for the host, fired at 1 s steps; the plant, its brackets and the element weakening are models.

### 12.1 Answer: the claim is true, and guard 1 is the larger half
Matrix: 5 plants (3-zone ownerkiln brackets nom, low, asrun; one-zone ownerkiln nom, one thermocouple, no safety thermocouple; a small 3-zone kiln = owner_real nominal with mass, power and loss x0.4) x element strength 100 / 90 / 80 / 70 / 60 percent on every zone from the start x cone 6 and cone 10 (h10 plans) x slow / medium / fast ramps x current sensors on / off = 300 firings (`dev_fire.csv`). Gains are the stored autotune results of docs/sim/data/ownerkiln (nominal element; the low bracket and the asrun no-sensor case have no stored gains because their autotune returns REFUSED, so they use the nominal bracket's gains of the same sensor setting; the small kiln uses the owner_real nominal gains). A weak element is therefore fired with the gains of a new one, as an aging kiln is. Slow / medium / fast ramps: cone 6 100 / 40, 150 / 60, 250 / 100 C/h (first ramp / last ramp), cone 10 60 / 70 / 40, 80 / 100 / 60, 80 / 150 / 90 C/h; the plan heat-work figure of the RXPROF line is not used by the scorer here.

Dev outcome of the 300 rows: finished 53, finished short 48, faulted 194, unfinished at the 48 h cap 5. Of the 194 faults, 64 are guard 4 (drift, "drifted >30 / 45 / 46 C from setpoint for 600 s after settling") and 130 are guard 1 (heating failed). So the claim "guard 4 can fault a weak kiln at its plateau" is true in 64 rows; guard 1 does the same in 130 more. All faulted rows are at full duty with the reading climbing slowly or not at all (guard 4 rows: climb of the executor reading over the last 10 min -0.19 to +0.71 C/min, 40 of 64 under 0.2 C/min; guard 1 rows: -1.3 to +0.27). Even at 100 percent strength 19 of 60 rows fault: the ownerkiln plant does not reach cone 10 at a 16 to 23 h pace (it plateaus near 1030 to 1060 C true) and a no-sensor 3-zone asrun kiln does not reach cone 6.
Outcomes by plant and sensor setting, finished / finished short / guard 4 fault + guard 1 fault / unfinished per 6 rows, strength 100 / 90 / 80 / 70 / 60:
- 3-zone nom, sensor on: 3/0/3+0/0, 1/1/4+0/0, 0/3/3+0/0, 0/4/1+0/1, 0/3/2+0/1. Sensor off: 1/0/3+2/0, 0/0/2+4/0, 0/0/1+5/0, 0/0/3+3/0, 0/0/1+5/0.
- 3-zone low, sensor on: 6/0/0+0/0, 6/0/0+0/0, 1/4/1+0/0, 0/5/0+0/1, 0/3/2+0/1. Sensor off: 4/0/0+2/0, 2/0/0+4/0, 0/0/2+4/0, 0/0/4+2/0, 0/0/1+5/0.
- 3-zone asrun, sensor on: 0/6/0+0/0, 0/6/0+0/0, 0/1/5+0/0, 0/5/0+0/1, 0/6/0+0/0. Sensor off: guard 1 fault (or guard 4) in 29 or 30 of 30 rows at every strength, none finished.
- one-zone nom (sensor on and off identical in all 60 pairs): 6/0/0+0/0, 3/0/0+3/0, then 0/0/0+6/0 at 80, 70 and 60 percent (guard 1 every time, the one thermocouple, no safety thermocouple). No row finishes short.
- small kiln, sensor on: 6/0/0+0/0, 2/1/3+0/0, then 0/0/6+0/0 (guard 4) at 80, 70, 60. Sensor off: 3/0/0+3/0, 0/0/1+5/0, 0/0/2+4/0, 0/0/0+6/0, 0/0/0+6/0.
The faulted runs end at 6.5 to 40 h with the worst zone 0.03 to 46.6 cone off the plan at the abort (median 9.6; a run that is aborted at its plateau is far short of its target, the cone error in the end of every candidate row is the same, section 12.3).
Autotune (`dev_at.csv`, sim_tube_study ownerreal, 4 plants x 5 strengths x cone 6 and cone 10 test level x sensor on / off = 80 runs): 71 end DONE (most as "checkpoint stop / reach stop: element weak or too slow", result kinds NONE or REFUSED, nothing to save), 9 are NOT DONE with a guard 1 trip (8 with the sensors off, 1 with them on: the one-zone 90 percent cone 10 row at 14.2 h with the reading already falling, -0.78 C in 5 min, the same with and without sensor); none is a guard 4 trip. The finished-short ends do not apply to an autotune run (`s_exec.at_run`, profile_executor_relay_io.c:1777 and :1887), so the 9 guard 1 trips are the autotune's own guard behaviour and are outside the candidates below.

### 12.2 Why finish short did not catch it (dev, cited)
Order in the guard-trip branch: `g4follow_try`, then `finish_short_drift_end`, then `finish_short_g1_end`, then escalate (profile_executor.c:2608). In the tick, guard 1 (thermal_guard.c:861) is evaluated before guard 4 (thermal_guard.c:1185 and following), so whichever window closes first decides.
- Guard 1 (130 rows): trips when a window's rise is under the expected rise, unless the window's minimum duty is at least 0.6 and the climb is at least 0.2 C/min (thermal_guard.c:861 and the relief bar above it, thermal_guard.h:43). The measured guard 1 rows climb 0.00 to 0.27 C/min, i.e. just under that bar; the plateau of a weak kiln approaches zero climb smoothly, so it crosses the bar from above. The only finished-short exit for a guard 1 trip is `finish_short_g1_end`, which needs a usable safety thermocouple, no peer zone and a one-zone kiln (`j7w_end_ok`, profile_executor_relay_io.c:1850 to 1876): on a 3-zone kiln, on a one-zone kiln without a safety thermocouple, and on every no-sensor row without one, it cannot fire. With a current sensor present the `g1ct_relief` helps some rows (the sensor-on counts above), but not the one-zone rows.
- Guard 4 (64 rows): `finish_short_drift_end` needs `g4f_end_ok` (thermal_guard.c:1360 to 1364) AND a weak-zone release earlier in the run (`wzr.rel_mask != 0`, profile_executor_relay_io.c:1777). `g4f_end_ok` needs (a) the zone at its rail for the whole 600 s drift period, (b) current seen on the zone's own sensor, recent, and the sensor proven live this run, (c) a reading that rose at least max(2.0 C, 0.2 C/min x period) = 2 C over the period (thermal_guard.h:44 to 49), (d) no valid peer 150 C below. Clause (b) is false on every kiln without current sensors (22 of the 64 rows) so a kiln without sensors can never finish short through guard 4; clause (c) is false on a plateau (40 of 64 rows climb under 0.2 C/min). The 6 sensor-on rows that climb 0.30 to 0.37 C/min (small kiln, 90 percent cone 10 and 80 percent cone 6) fail the release clause or the guard's own clock-start reading; not traced further.
- Where the three timers meet: guard 4 needs 600 s out of the band, guard 1 a 15 min window (5 min in an autotune); both close within about 10 min of each other, so on a kiln that is already at 0.1 to 0.2 C/min neither path has a window in which it can see a longer, smoother history. The finish-short clauses look at one 10 min period.
- The rule-E hand-off (`g4follow_try`) is not a path for these rows: it needs a peer with a different current (`g4follow_weak_element`), and the zones of a plateaued kiln all run at the same current; one-zone has no peer.

### 12.3 Candidates (scratch build, patch text `docs/sim/data/g4climb/g4climb_proto.patch.txt`, switch `RX_G4CLIMB`, host only)
Common to B4 and B: a per-zone 5 min mean history of the reading (9 buckets = 45 min, host-only scratch code in profile_executor_relay_io.c) and a "plateau shape" test: the reading is at least 600 C; a 10 min climb of at least 10 C was seen earlier in this run (heating proven); the last two 10 min climbs are not below -1 C; no 10 min climb collapses to under a quarter of the one before it while that one was above 1 C (a smooth decay, not an abrupt stop as a frozen reading shows); no valid peer is 150 C below (a pulled thermocouple); where the zone's own current sensor was seen this run, current was seen within the last 6 relay-on seconds (the J7 rule); not an autotune; not the continue-on-zone-trip policy. No stored normal current is read; no ratio.
- A (mode 1): only the climb clause (c) of `g4f_end_ok` is relaxed from +2 C to "not falling more than 1 C" over the period. Needs the current sensor. 5 lines.
- B4 (mode 2): the shape test above replaces clauses (b), (c) and the release clause for a below-band guard 4 trip at the rail the whole period; with a sensor the recent-current rule still applies, without one it is skipped. About 70 lines in profile_executor_relay_io.c plus one flag in thermal_guard.c.
- B (mode 4): B4 plus the same test for a guard 1 trip (heating failed), with `thermal_guard_g1_window_not_falling`.
Detection time: none of them delays any trip. They only decide what a trip that fires at the same second becomes: the ends are the same DONE or FAULT transition with the relays off at that tick, so the run ends at the identical moment as dev in every one of the 300 + 128 rows (largest change of the end time against dev 0.0 min, `g4climb_tab_output.txt`). What changes is the label: a kiln that would fault is "finished short" with the warning. Cone error at the end is therefore the same in dev and candidate; what a candidate buys is the label and that the firing is not a latched fault.

Healthy matrix (300 rows), outcomes:
| | finished | finished short | guard 4 fault | guard 1 fault | unfinished |
|---|---|---|---|---|---|
| dev | 53 | 48 | 64 | 130 | 5 |
| A | 53 | 84 | 28 | 130 | 5 |
| B4 | 53 | 108 | 4 | 130 | 5 |
| B | 53 | 238 | 4 | 0 | 5 |
No finished row changed in any candidate (53 of 53 same cone). The 4 guard 4 faults left under B4 and B are one 90 percent 3-zone nom cone 10 slow row (reading falling, -0.19 C/min: a real decline) and three 60 percent fast rows with no sensor at 6.5 h (still climbing 0.67 C/min on the ramp, shape test fails: the kiln has not reached a plateau).

Real faults (dev against candidates, 3-zone nom and one-zone nom, strength 100 and 80 percent, sensor on and off): dead element, K4 / relay open, thermocouple pulled, detached, frozen, noisy stuck 10 C under, injected at 600 and 850 C on the ramp (96 rows, `*_flt.csv`) and at 11 h and 16.7 h on a 70 percent kiln near its plateau (32 rows, `*_plt.csv`). On dev: dead / open at the ramp: guard 1 after 2 to 12 min, guard 4 after 11 min at the plateau; detached 0.2 to 9 min; frozen guard 8 after 10 min (one-zone 10 min); pulled: ride-through finished in 3-zone with sensors, guard 1 after 6 h to 16 h without; guard 1 or guard 4 within 10 min in one-zone; noisy stuck: 11 min to 8.3 h (guard 1 or 4). Under A and B4: 3 of 128 rows change, all the noisy stuck thermocouple on a 3-zone kiln with sensors (guard 4 at 68, 293, 496 min after the injection, now "finished short" at the same second). Under B: 25 of 128 rows change: the same 3, plus in the sensorless and one-zone rows dead element, relay open, detached, noisy stuck and frozen thermocouple injected when the kiln already runs at 0.1 to 0.2 C/min at full duty end "finished short" instead of faulted (14 rows without and 11 rows with a current sensor), with the heat-off end at the same moment. Without a current sensor nothing in the readings distinguishes these from a plateau. With one, the prototype's allowed age of the last current reading is too long: a dead element (1 row) and an open relay (1 row) on the one-zone kiln pass it. A build must require current in the latest heater windows and keep those rows a fault. A real fault is not detected later in any row. Frozen thermocouple on 3-zone is caught by guard 8 (10 min) and stays a fault under every candidate; frozen on one-zone ends in an unlabelled fault at 10 min that stays too.
Real faults B4 / A still convert: the noisy stuck thermocouple (reading pinned 10 C under the setpoint) on a sensor-on kiln. No remaining separator found among the readings; with a peer the stuck zone's peers sit far from it only after a long time.

### 12.4 Recommendation
B4 (mode 2): it turns 60 of the 64 plateau guard 4 faults into finished short on all five plants and for kilns with and without current sensors, costs no detection time in any of 128 real-fault rows, changes 0 of 53 finished rows, and loses the label "fault" only on the noisy stuck thermocouple of a sensor-on kiln (3 of 128 rows). A is smaller (5 lines) but fixes only 36 of the 64 and only kilns with sensors. B closes the 130 guard 1 faults too, but at 25 of 128 injected faults ending short; whether a one-thermocouple kiln with no current sensor at its plateau should read a dead element as a plateau is an owner decision (the heat-off end and the time are identical to a fault; the cost is the missing fault latch and message). Guard 4 itself is not relaxed for a real fault in B4 (it still trips at the same second; only a trip that passes the plateau shape is relabelled). Sensorless: B4 skips the current clause, which dev's rule never allowed; if the owner does not accept that, B4 with the current clause kept fixes the sensor-on rows only (36 of 64, i.e. A).
Not covered: the autotune (excluded by design), a real kiln's plateau shape (the sim plateaus smoothly by construction; a kiln with a lid or door effect may not), the executor stack and RAM of the 9-bucket history (about 40 B per zone, not built for the target), the dashboard text of a plateau end ("fell behind the schedule", the existing WZR_DRIFT_END notice, reused here), the `rel_mask` clause (replaced in the scratch build by the history test, not weakened elsewhere), and the real current-sensor noise.
Reproduce: `docs/sim/data/g4climb/g4climb_rows.py` (healthy and fault rows), `g4climb_at.py` (autotune), `g4climb_tab.py` (tables), exe from `build_host_tests.ps1 -Only sim_realexec` (dev) and of the worktree with the patch applied (candidates, `RX_G4CLIMB=1|2|4`). Data: `dev_fire.csv`, `m1_fire.csv` (A), `m2_fire.csv` (B4), `m4_fire.csv` (B), `*_flt.csv`, `*_plt.csv`, `dev_at.csv`, `g4climb_tab_output.txt`.

### 12.5 Built (G4CLIMB, 2026-12-25): what is in the firmware and what the rows say
Built as the ruling asked: a plateau-shape end for a guard 4 drift trip (below the band, at the rail the whole period; with or without a current sensor) and for a guard 1 heating-failed trip only on a zone whose own current sensor shows current in the latest relay-on seconds. Same second as the trip: only the outcome changes (finished short, reason `plateau_end`, heat off, no fault latch). Not changed: guard 1 on a kiln without a current sensor (open owner question), autotune runs, the continue-on-zone-trip policy, every trip that is not accepted (escalated exactly as before). Host simulation only; nothing was run on a kiln or a board.

Where: `drivers/control/profile_executor_plateau.h` (pure, header-only: history, shape test, current rule: the one place), `finish_short_plateau_end()` in `profile_executor_relay_io.c` (called after `finish_short_drift_end` and `finish_short_g1_end` in the guard-trip branch of `profile_executor.c`, so those two paths decide first and no existing finished-short row can change), one flag `g4f_rail_ok` in `thermal_guard.c` (below the band and at the rail for the whole drift period, set where `g4f_end_ok` is), reason `WZR_PLATEAU_END = 6`.

The plateau shape in plain words (all must hold): the reading is at least 600 C; the history is full (nine 5 minute means, 45 min) and a 10 minute climb of at least 10 C was seen earlier this run (the zone heated); the last two 10 minute climbs are not below -1 C (not falling); the last 10 minute climb is under 10 C (not still climbing: new clause, the prototype only rejected a still-climbing kiln by accident through the "heating proven" bar; no study row changes); no 10 minute climb falls under a quarter of the one before it while that was above 1 C (a smooth decay, not an abrupt stop); no active peer is in thermocouple ride-through and no valid peer reads 150 C below. No stored normal current is read, no ratio.

The current rule (one place for both guards): the sensor must have shown on-current with the relay on at some time this run, be usable this tick, and its last on-current sample must be at most 3 relay-on seconds old (`PLATEAU_ONCUR_MAX_AGE_S`). Why 3 s: the age (`g4_oncur_age_s`) counts only relay-on ticks with a usable sample and every on-current sample resets it, so the off part of a duty cycle (60 s window, 10 s minimum on-time, sampled current 0) never ages it; what is left in healthy duty cycling is the lag between the relay command and the first sample that shows current, one to two 1 s ticks, so 3 s is that plus one tick. A dead element or an open relay shows as a fall 2 to 4 s after the death (1 s peak envelope) and ages one second per tick, so a death more than about 5 to 7 s before the trip fails the rule (the one-zone J7 end keeps its own 6 s, `EXEC_J7W_ONCUR_MAX_AGE_S`). Guard 1 additionally needs current on at least half of the guard 1 window's rail seconds (the same clause the J7 end uses) and a window that did not fall (`thermal_guard_g1_window_not_falling`). Guard 4 without any sensor seen this run skips the current clause (dev never allowed that).

User-visible: the existing finish-short path, one new reason. Dashboard JSON `weak_release.reason = "plateau_end"` with `zone` and `e` (the zone reading, C); web notice `plateauEndNoticeHtml` (main page, shown only for a done run): "<zone> could not climb further at <T> at full power, so the firing ended early as finished short instead of a fault. Heat is off. Check the elements first. A thermocouple that reads low gives the same picture, and then the ware can be over-fired, so also check the thermocouples and the ware or witness cones before firing again." (hedged like the drift-end notice: without a second thermocouple a low-reading thermocouple cannot be excluded); history: firing DONE event note `plateau z<n>` with severity WARN, no new event code (`telemetry_format_plateau_end_note`, kept after a `dwc=` note when both fit). The LCD has no finish-short text of its own (it shows the run state). PC tools show the event note unchanged (`test_event_log_decoder.py` pins it).

Cost: `s_exec.plateau[8]` = 8 x 52 B = 416 B in PSRAM (`s_exec` is `EXT_RAM_BSS_ATTR`); `.dram0.data` unchanged at 0x6122, `.dram0.bss` 0xf870, `sizeof(profile_exec_status_t)` untouched, no new executor locals beyond a few scalars (the history tick is an inline call, the end function has no arrays).

Rows re-run against the built code (host build of this tree) and against the unmodified base 8dfc6f6b4 (same drivers, `docs/sim/data/g4climb/g4climb_built/`):
| rows | base | built |
|---|---|---|
| 300 healthy firings: finished / finished short / guard 4 fault / guard 1 fault / unfinished | 53 / 48 / 64 / 130 / 5 | 53 / 129 / 4 / 109 / 5 |
| 80 autotunes | 71 DONE, 9 NOT DONE | identical in all 80 rows (state, end time, result kinds, trip time) |
Of the 81 firings that became finished short: 60 guard 4 (all plants, with and without sensors) and 21 guard 1 (all of them the one-zone kiln with a current sensor). All 109 remaining guard 1 faults are kilns without a current sensor (sensor-off rows of every plant). The 4 remaining guard 4 faults are the same 4 rows as the prototype B4 (one falling 90 percent row, three 60 percent fast rows that never proved heating). 0 of 53 finished rows change (cone and end time identical), 0 rows end at another time than on base (largest change 0.0 min), no fault is detected later in any row.
128 injected faults (96 on the ramp at 600 and 850 C, 32 near the plateau at 70 percent): 9 rows change against base, all to finished short at the same second: noisy stuck thermocouple on a kiln with sensors (3-zone, 4 rows, the class already accepted for B4; one-zone with sensor, 1 row injected, `z1_nom 0.7` at 40000 s, 17 min after the injection), and 4 one-zone sensor rows (dead, K4 open, frozen, noisy stuck, all at 60000 s) whose injection time (60000 s) lies after the run's own end (the run ended at 16.395 h, the fault was never injected: they are the plain weak firing, so finished short is the ruled result; the study had counted them as dead element, open relay, frozen, stuck, relabelled, which they were not). Dead element, K4 open, detached, frozen and pulled thermocouple rows that are actually injected are all unchanged faults, with a sensor and without. The late-death self-check rows in `sim_realexec.c` (dead 10 and 30 s before the trip with a sensor, K4 open) stay faults.
Rows that differ from the ruling: the noisy stuck thermocouple on a sensor-on kiln ends finished short (no separator exists, ruling accepted this loss in B4); a sliding reading (reading falling 0.3 C/min against truth, the g4follow self-check row, no sensor) also reads as a plateau and ends finished short at the second dev faulted it (33861 s), a class not in the 128 rows; the notice therefore warns about a low-reading thermocouple. A frozen thermocouple injected within the last seconds before a trip cannot be told from the plateau by any history (none of the 128 rows has that timing).
Not done: the sensorless guard 1 question stays open; the study rows were not re-run on the owner-kiln model refitted above 600 C (it is not refitted yet); no kiln, no board.
