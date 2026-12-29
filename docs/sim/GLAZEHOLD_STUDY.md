# GLAZEHOLD-G1: guard 1 faults a healthy kiln in a glaze hold (host simulation, 2026-12-27)

## Answer

Reproduced on dev 0dadf6a11 (sim_realexec self-check: all passed). ownerkiln3 (cone 6, 20 min hold, drop of 60 to 80 C, 90 min hold) trips guard 1 (or guard 2 at 60 C free fall) in the second hold; ok3L at 60 C likewise. large, ok2 and the one-zone plant never fault.

Cause: the hold after a drop is entered from above. A zone released in hold 1 (mask 5) sags at full duty at -0.5 to -0.75 C/min; the window slope is below the -0.5 floor of the CT relief, and every finish-short end (arrival gate, latch, plateau, J7) is heating-segment only or needs a slope of at least -0.5. Nothing acts, guard 1 reports "rose only -11 C".

**The rule built (commits 87504dd03, d5e4d220f, 4e54a69be on this branch) cures all 6 healthy fault rows of the 161-row map with identical final cones, but it FAILS the "real faults found no later than before" gate and must not ship as is.** Not pushed.

## Rule tried

In a segment with a falling target (`sp_cooling`), the guard 1 trip and the guard 2 arming were relieved with the existing `g1ct_relief_core` evidence (peer within 35 C, 600 C, element current, no over-fired peer) but with the slope floor at -1.5 C/min and, finally, current measured for 90 % of the window; a never-sampled zone got no relief.

## Gate results (fix5 = final build against base 0dadf6a11)

- Map (fix3 build, 161 rows plus extras): 6 FAULT to FINISHED, 5 FAULT rows unchanged (guard 4 drift at t2 300 C drop / 300 C/h, small climb row), 150 other rows identical, 20 over +0.35 rows identical.
- Fault gate (120 injections at absolute times in the second hold): 41 differ. On the clean plants, base is found by the real guard and the fix is later or lost:
  - ok2 dead zone 1 at 50700 s: guard 2 at 14.318 h became guard 1 at 14.845 h (31 min later).
  - ok2 dead zone 1 at 52800 s: base guard 1 at 14.779 h; fix FINISHED (not found).
  - ok2 dead zone 2 at 52800 s: 9 min later.
  - ok3L dead zone 2 at 71580 s: 4 min later.
  - t2 and ok3L rows are confounded (base trips earlier through the spurious fault); the weld rows there finish in the fix.
- Unit tests (test_thermal_guard, 40755 checks) pass; 5 negtest mutations caught on the earlier 0.5 version, not re-run after the final edit.
- Not run on the final build: map rerun, plain-profile identity, host tests of all executables, sim self-check, target build (DRAM margin was 134 B).

## Why it fails

A dead or detached element sags exactly like a weak one at this slope, and the dead-zone window still holds current seconds from before the death for up to 15 min; current evidence does not separate them fast enough. A slope floor cannot distinguish them; a rule needs a signal that does (for example current present now, not over the window, or an end rule in the cooling hold that finishes short before guard 1 fires).

## ASSIST-RESIDUE on 0dadf6a11 (measurement)

large: cone 6 100 % +0.53 (still over), 95 % +0.22 (cured), cone 10 100 % +0.44 (still over), 90 % +0.18 (cured). Both still-over rows end by the programmed hold timer: WZR reason 0, no release, no candidate; the ramp lock held cone 6 for 2.55 h. The hold-heat end (HOLD_HEAT_FRAC 0.98, 75 % wall-time floor) did not fire early.

## Limits

Reduced map, not the full factorial. `small` rows use at_small.txt gains. RX_NOCT rows on t2 are invalid (guard 3 at 0.355 h in both builds). Fault injections are absolute times (RX_FAULT_HOLD only fires in the peak segment). Data and runner: `docs/sim/data/glazehold/`.

## Round 2: current-now clause (also failed, code reverted)

Added one state float (`g1_nocur_s`: commanded-on seconds since the element last showed current) and required it at most 180 s, then 60 s, for the post-drop relief. Fault rows on ok2 and ok3L (60 injections) were identical to round 1: ok2 dead zone 1 at 50700 s still found 31 min later (guard 1 instead of guard 2), ok2 dead zone 1 at 52800 s still not found (the run finishes). A debug print showed the relief called once, at the window end, with `g1_nocur_s` 902 s and the relief correctly denied, yet no trip followed: the firing's trips are not decided by that call alone (the window boundary and the guard 2 arming path differ from base once the relief has acted on an earlier window). This was not traced further. Decision: gate failed, code reverted to origin/dev (no shipped change), study and data kept. Not done in this round: the no-sensor finish-short end, the map re-run, host tests, target build, negtest, SAFETY_CASE, GUARD_TEST_MATRIX, KNOWN_ISSUES (nothing shipped to document).

## Round 3: act only at the trip (2026-12-28, built, host simulation only)

**Why rounds 1 and 2 lost the dead element (the open question of round 2).** Rows ok2 dead zone 1 at 52800 s: dev does not find the dead zone 1 itself. A dead zone that runs under its rail (the hot middle zone balances at 0.66 to 0.76 duty) is not judged by guard 1 at all (guards 1 and 2 judge only at the rail). Dev's trip at 14.779 h is guard 1 of the neighbour zone 0 (and zone 2), a healthy zone at its rail that sags because the dead zone no longer heats it, with current in every period. A debug print of the new rule confirmed it: the two windows it was asked about on that row were zones 0 and 2, not 1. Round 2's current-now clause was evaluated on zone 1 (denied, as printed) while the trip that finds the firing's fault is the bystander's, which the relief of rounds 1 and 2 (current, a peer within 35 C) passed. The relief cannot tell a weak kiln from a bystander of a dead neighbour by the zone's own signals; only a neighbour's missing current can.

**Rule built.** Nothing in how guard 1 or guard 2 arm, slide, count or judge changed. The guard 1 trip condition got one last term, `!g1g_consume()` (`thermal_guard.c`): where guard 1 would trip, the window is consumed (the zone slides to a fresh window exactly as after a passed window) when all hold:
- executor context `g1_glaze_ctx` (`exec_g1_glaze`, `profile_executor_ramp_assist.c`): a running profile (not an autotune run), the current segment is after the last segment that reaches the program's highest target and is below it, the schedule is a programmed fall or a hold, and the zone reads at most the weak-zone lag under its setpoint (the released-zone guard 4 band: lock band 25 C + 20 C);
- no driving peer shows no current (`g1_glaze_peer_nocur`): another active, non-exempt, unfaulted zone whose own sensor delivered a sample this run and whose relay-on time since current last read exceeds 6 s (`EXEC_J7W_ONCUR_MAX_AGE_S`) keeps every trip. This is the term the gate forced (first build without it: ok2 dead zone 1 at 52798 s finished, not found);
- the zone's own sensor: usable sample, no relay-on stretch of the window had more than 6 relay-on seconds without current (3 s sensor settle at the start of a stretch), nor the last one, and current flowed for at least half of the window's rail seconds (the g1ct ratio);
- the reading is at least 600 C and a valid, non-on/off peer's rise over the window is within 15 C of this zone's (peer readings are kept at each window start);
- the seconds consumed in this segment stay within the segment's programmed hold + 600 s (`g1_glz_s`, restarted per segment). A frozen or slipping thermocouple is therefore consumed for at most the hold, and the slip is also bounded by the lag clause.
Not built: the no-sensor "finished short" end. Without a current sensor a dead element and a weak kiln are the same signal, so no row could be gated; dev behaviour (fault) stays.

**Gate** (dev 2a0bb9dac, sim_realexec built from this tree; gains `docs/sim/data/couplingg4/gains/`, `L.txt`; runner `docs/sim/data/glazehold/gl_run.py` now writes one gains file per job: two jobs of one plant ran at once and rewrote the file the other was reading, which changed cones in rows with identical outcome in the first attempt; both builds were rerun):
- Map, 184 rows (161 + 23 extra, state, end time and cones compared): 2 rows change, both FAULT to FINISHED with identical cones (t2 80 C free fall, ok3L 60 C free fall); ok3L at 66 C (outside the map) likewise. All other 182 rows are bit-identical in state, end time and cones, including the 20 rows over +0.35 cone. Still faulting: the guard 2 rows (t2 60 and 66 C free fall, t2 60 C with 30 and 240 min holds): guard 2's second check trips them, and guard 2 is untouched by this design.
- Injections (225 per build: ok2, large, ok3L; dead, breaker off (k4), detached, frozen, weld; zones 0 to 2; at 150 and 330 s after the peak hold (the fall) and 1500, 2430, 3600 s (the second hold)): ok2 75 of 75 and large 75 of 75 identical in state, trip, second and cones, so dead and breaker-off elements are found at the same second as on dev. ok3L: 37 of 75 identical, 38 differ. On ok3L dev faults the healthy kiln itself at 20.338 h (73216 s), so 30 of the 38 are rows where dev's trip came before the injection; there the new build finds the injected fault by its own guard within 976 s (guard 1, 4, 8 or 2) or, for 11 weld rows, ends finished (a weld on a zone that sags at full power anyway changes nothing observable; guard 3 still finds the weld rows where it did on dev: ok3L zones 0 and 1 63 s after the fall injection). Of the 38, 8 are real: dev found the injection at 477 to 2187 s but only because its 73216 s healthy fault came first (5 weld rows, which now finish, and detached z0, frozen z0 and z1 at 72740 s, found 122 to 129 s later by guard 4 or 8).
- Plain profiles (RXPROF 14 to 16 on ok2, ok3L and the one-zone plant, dev against this tree, whole sim output compared except the wall time): 9 of 9 byte-identical (`round3/plain.py`; large and small have no RXPROF 14 to 16 in their gains file, their 6 comparisons say nothing).

**Build and tests.** Target build OK (3 minutes of the incremental link): `.dram0.data` 24850 B (ceiling 25000), `check_executor_task_stack_budget` 3440 B (ceiling 3440; the first form of the context call, with seven arguments and a float in the guard input, reached 3456 B and failed: the call now takes the guard input and writes the segment and a 10 s unit budget into it). `test_thermal_guard` 40788 checks, `test_profile_executor_prestart` 64224 checks, all 134 host test executables built and passed (tier full, 3000 s timeout), sim_realexec self-check passed.

**Limits.** Two plants carry the injection gate cleanly (ok2, large); ok3L is confounded by dev's own healthy-kiln fault. The guard 2 healthy rows stay faults (owner scope: guard 2 not changed). One-zone kilns: no peer, so the rule never acts (the ONEZONE-G1 end stays). The consume budget is a rule of thumb (hold + 600 s), not measured against a slipping thermocouple row.

## Round 4: the simple rule replaces the first rule (review and build, 2026-12-28, host simulation, not kiln-verified)

The first rule above (peer climb comparison with consumed-seconds budget) is NOT built. The review found: it never helps a one-zone kiln (it needs a peer that moves alike), it keeps a sagging hold in 3 of 7 pre-trip fault rows only by running a welded relay on for 0.27 to 0.83 h, and merged with the pause package it takes the executor stack to 3456 B (ceiling 3440 B). The built rule is smaller: past the program's highest peak (a later or equal peak means it is not behind us), in a ramp segment of the program (the programmed fall or hold below the peak), a guard 1 or 2 trip of a zone at 600 C or more whose own current sensor proved current (`plateau_current_ok`), with no peer that is faulted, riding through, far below, or showing no current in its relay-on time, ends the firing as finished short (`WZR_GLAZE_END`, 11 after the merge with dev, where 10 is `tclost_end`; the sim rows below were measured with it numbered 10) on the same tick; the heat goes off at the second dev turns it off. About 40 lines in the finish-short chain, no new guard state. The result names the zone and says in plain words that the hold after the peak was cut short and what to check (elements and relays, which look the same here, and the thermocouple). One-zone kilns with a current sensor are covered; without one the fault stays.

Evidence that keeps the fault (the rule's own addition): a driving zone (the tripping one or a peer) with guard 3's weld seconds above 0 (current while commanded off), or an unchanged reading for 300 s or more (guard 7's frozen window under way).

**The 7 real cases of the review (ok3L, drop 66, faults injected before the trip at 73217 s), measured on this build** (30 ok3L weld and frozen rows of `round3/faults3.txt`, result `round3/f4_ok3L_wf.csv`):
- 2 frozen thermocouples (injected 72740 s, zones 0 and 1; plus zone 2 which dev already finds by guard 8): all three stay FAULT, at the same second as dev (20.338 h, 20.372 h). Told apart by what the code already knows: the frozen window (`frozen_elapsed_s` of guard 7, at least 300 s) is running in the zone when guard 1 trips. Not separate from dev.
- 5 welded relays (zone 0 and zone 1 at 72740 s, zone 2 at 71390, 71570 and 72740 s): all five become finished short (state label FINISHED, WZR glaze end, then numbered 10) at the same second as dev's fault (20.338 h to 20.438 h). They CANNOT be told apart with what the code knows: the weld seconds of guard 3 stay at 0 because the zone's duty is never commanded off long enough in the hold, and the current of a stuck relay looks like the current of a working one. Cost: the label (finished short, not fault) and the text on the result; the heat is off at the same second and the heat enable (K4) drops as for a fault (`release_profile_relay_claim()`), so a welded relay loses its supply in both. The result text says to check elements, relay and thermocouple. Welds found earlier (guard 3 at 71390 and 71570 s in zones 0 and 1) stay faults.
- The other rows (frozen or weld injected after the trip, 37 rows on the review's count) end finished short at the second dev faults: dev never saw those faults before the end.

**Healthy and weak kilns in a hold after the peak** (`gl_run.py`, cone 6 hold 20, drop 66 and 80 C, 90 min hold; results `round3/f4_oz_ok2.csv`):
- one zone (`oz`), power 0.8 to 1.05: finished short by the existing plateau end before the peak (10 to 13 h), never reaches the hold after the peak; power 1.1: guard 1 FAULT at 9.54 h before the peak (existing behaviour, KNOWN_ISSUES ONEZONE-1). The rule does not apply to this plant; the unit test covers a one-zone kiln in the hold after the peak.
- two zones (`ok2`): power 1.0 and 0.9: the firing ends in the hold after the peak by the rule at power 0.9 (glaze end, then numbered 10, 28 h, cones -0.22/-0.02/-0.20) or runs to the end at power 1.0 (15.4 h); power 0.8: finished short by the plateau end at 21.7 h.

Merge, memory, stack: no conflict with the pause package; `.dram0.data` 24866 B (ceiling 25000); executor stack check OK at 3440 B or below.

## Round 4 review fixes (ATWIN-FIX, 2026-12-28, host simulation, not kiln-verified)

Four bounds from the second review, all in the code now: (1) guard 7 pauses its frozen timer for a held-off relay only while the reading is under 60 C (`FROZEN_PAUSE_MAX_C`); (2) the glaze end never asks the lead back-off for a deferral (before, an engaged back-off turned the end into a fault); (3) a fall of more than 25 C per 10 minutes over the guard's window stays a fault (`GLAZE_FALL_MAX_C`; measured at the trip: tired kiln 6 to 11 C, one weak element up to 22 C, thermocouple sliding at 5 C/min or more from 51 C, open lid from 36 C); (4) the rule acts only while the hold is running (`dwelling`), not in a programmed fall or climb. So "fall or hold" in round 4 above means: the hold itself.

Re-run on this build (`sim_realexec`, `gl_run.py`; plants ok3L three zones, oz one zone, ok2 two zones, cone 6 unless noted):

| rows | result |
|---|---|
| 120 C hold of 10 h, frozen thermocouple (1 zone: 24000 s and 27000 s; 3 zones: 22000, 27000, 29000 s) | guard 8 fault 600 or 601 s after the injection in all 5 rows (package before the fix: up to 20841 s) |
| healthy tired kiln at the hold after the peak (ok3L power 1.0 drop 66; ok2 power 0.9 drop 66 and 80; ok3L power 0.95 drop 66 and 80; ok2 power 0.95 drop 66) | 7 rows finished short by the glaze end, same end as before (20.338, 28.354, 27.989, 27.857, 27.908, 17.938 h); the rows where the plant does not reach the rule end as before (normal end or lead cap end) |
| thermocouple sliding out, ok3L drop 66, from 72740 s | 5 C/min: fault guard 2 at 20.243 h; 20 C/min: fault guard 1 at 20.338 h; 2 C/min: finished short (cannot be told from a tired kiln) |
| lid open (all readings fall together) | not simulated (the plant has no lid); the fall at the trip is 36 to 85 C per 10 min, over the bound: covered by the unit rows 24 C / 26 C and 40 C in 15 min |

Unit rows: reading 59 and 61 C (guard 7), 24 and 26 C per 10 min and 40 C in 15 min, dwelling off and on, lead back-off engaged and not engaged (`test_thermal_guard.c`, `test_profile_executor_prestart.c`).
