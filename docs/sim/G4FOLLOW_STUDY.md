# g4follow: a guard 4 end on a zone that is at its rail and not climbing, followed by a peer instead (2026-12-23)

## Status: NOT LANDED, parked 2026-12-24 for an owner decision
The firmware described in sections 7 and 8 is not on dev. It exists only as the unlanded patch `docs/sim/data/g4follow/g4follow_unlanded.patch.txt` (firmware and tools only, made with `git diff origin/dev a24aa9bf3 -- firmware tools` in worktree `C:\wt\g4fbuild2_qsj7tx`; origin/dev at the time was 6d0b17483). Every name below that is marked "in the unlanded patch" (the `RX_G4FOLLOW_OFF` and `RX_STUBMODEL` switches, `test_g4follow_try`, the self-check row, the REALEXEC_HARNESS.md notes, the event code 10 pins) does not exist on dev. On dev today a guard 4 drift trip of a zone that is at full power and not climbing still faults the firing (finished short applies only while the reading still climbs).
Why parked (coordinator ruling 2026-12-24): the evidence behind the owner decision of 2026-12-23 ("if there is another zone that could be followed then do that, otherwise fault") was wrong.
- The variant 1 result (36 of 420 fault rows change: 19 better, 16 same, 1 worse) was measured on harness rows that have no stored zone model. Without a model, ride-through gives the handed-off zone duty 0. So 35 of the 36 rows measured "that zone's heat is switched off and the other zones carry on", not a follow. Only one row (p15s, zone 2 stuck) truly followed a peer, and it is the one worse row.
- After the review fix "no model, no hand-off" only that 1 row still changes (section 8).
- With a stub model so that the hand-off truly follows a peer (`RX_STUBMODEL`, in the unlanded patch; k 1400, tau 600 s, dead time 30 s, one parameter set for all zones), 24 of the same 36 rows hand off and end DONE instead of a fault: 12 end closer to plan and 12 end worse. The worse ones are mostly an over-fire of the handed-off zone (brtf6slow z1 slide 0.6 from 1000 C: +0.56 to +3.25 cone; brtf6slow z1 slide 1.0 from 1100 C: -0.25 to +2.91; brtf6nom z1 slide 1.0 from 900 C: +6.75 to +7.16). Over-firing is as bad as under-firing.
- Limits of that measurement: one stub parameter set, ratio 1 between zones, only the 36 rows rerun.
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
