# Second review of ONEZONE-G1 (tip e84352a30, origin/dev b26376203 merged)

Verdict: **FIX (small).** The firmware rule can land as it is. The documents, the data files, one test assertion and the removed ROADMAP row need work, and
the stack budget fails once this package, pause and TCGAP are all merged. No HIGH finding.

"dev" = b26376203, "tip" = e84352a30. All rows are host simulation, my own runs. "Steps" = the reading steps when the heater relay switches.
`onez1_review2_proto.diff` (applies to the tip): the test assertion and the wrong code comments, no behaviour change.

## MEDIUM

**M1. The merged tree fails the executor stack check.** Tip alone: 3440 B, exactly the ceiling (author's ELF). Tip + pause (9d19f52d9) + TCGAP (ecdd7b5cc),
target build in my own worktree: **3456 B, FAIL**. Frame of `executor_task_entry` by compiling `profile_executor.c` alone:

| Tree | Frame |
|---|---|
| tip; tip + TCGAP; tip + pause (`g4r_pad[8]`) | 688 B |
| all three, `g4r_pad[8]` as committed in the pause package (`thermal_guard.h:638` there) | **704 B** |
| all three, pad 12, 16, 20, 24, 28, 32, 40, 52, or no pad | 688 B |
| all three, pad 4 or 64 | 704 B |

So whichever package lands last must change that pad (16 has room on both sides) and run the check on its own ELF. Memory check of the merged build
passes: `.dram0.data` 24866 of 25000 B.

**M2. A weak one-zone kiln with steps still ends in a guard 1 fault, and nothing says so any more.** `ok2z1`, cone 04, 80 % power, with and without current sensor:

| Steps | dev | tip | last four 10 min climbs on tip |
|---|---|---|---|
| none | FAULT -0.53 cone | finished short -0.53 | 2.55 2.38 1.39 0.04 |
| 8 C | FAULT -0.97 | **FAULT -0.72** | 0.83 1.07 **-1.16** 0.54 |
| 15 C | FAULT -1.33 | **FAULT -1.33** | 3.66 3.46 3.26 **-3.10** |

Cause: the plateau history (`profile_executor_plateau.h`, `plateau_hist_tick`) takes the reading with its steps, so a change of the relay pattern looks like a
fall and the fall limit of -1.0 C refuses. The guard window is corrected for steps, this history is not. Not worse than dev, but the owner rule is that a weak
kiln finishes short. The author's own first matrix has these 4 rows; the study does not name them. Put a ROADMAP row back for this case.

**M3. The committed full matrices are not from the build the study names.** `ONEZONE_G1_STUDY.md:56` says "build 89e5bb16c ... new FAULT 0" for healthy rows and "FAULT to
SHORT 18" for fault rows. `new_healthy_none.csv`, `new_healthy_j7.csv` and `new_fault.csv` were last written in 00bb57edd, the first version of the rule. They contain 4 new faults
(`s90z1` cone 04 0.9 with 8 C steps, twice; cone 6 1.0 with 5 and 8 C) and 22 FAULT to SHORT. I ran the 4 rows on the tip: all as on dev, so the claim
looks right and the files are wrong. Commit the real files or remove these and quote only `final/`.

**M4. The step code runs on every kiln, and three-zone decisions do change.** There is no one-zone condition in `thermal_guard.c:777-804` or `:1073-1131`; only the plateau floor has one. The study
says 107 of 108 three-zone rows are identical and the last differs in text. My sheet (`ok3`, 56 rows, noise together with steps): **9 differ** in end time or result, two of them
with noise only and no steps. All are better or earlier:
- cone 04, 80 % power, noise 3, steps 8: dev guard 2 fault at 44920 s (-3.47 cone), tip finishes (-0.29), with and without sensor.
- a thermocouple stuck at 900 C: found up to 1829 s earlier (4 rows).
- 3 rows end 55 s earlier.

No row is worse. Correct the text: "the measured decisions are equal" is not true in general, and the change is not limited to one-zone kilns.

**M5. A stuck thermocouple is relabelled "finished short" more often than the study says, and not only near the ceiling.** Heater-timing sheet (`ok3z1`, `ok2z1`, cone 6, no current
sensor, steps 5 and 8 C, no noise): of 48 stuck rows, dev ends 38 as a fault, tip 19. The 19 changed rows: 16 stuck in the hold (true 1174 to 1179 C) and **3 stuck at 900 C in the climb** (`ok2z1`, 5 C steps,
window 60/10, 60/20 and 120/20; the last two are the same case): injected at about 21618 s, end 23047 s on both builds, true temperature **937 C against a 1222 C target**, -23 cone, dev "guard 1", tip "finished short, no trip".
Heat goes off on the same second in 16 of the 19 and 7 s earlier to 110 s later in the other 3, so nothing gets hotter. But no trip stays on record, and `ONEZONE_G1_STUDY.md:35`, `:73` ("near the ceiling") and
`:52` ("stuck 19 ... stay FAULT at floors 3.5 to 10") do not hold for this case. At least correct the study and the safety text. Whether a run that stops 285 C below its target may be called finished short is a decision for the coordinator; I did not
measure a rule that separates it from a weak kiln.

## LOW

- L1. Comments describe old rules: `thermal_guard.c:778-780` and `thermal_guard.h:44-45` ("taken out of its rise"; "noise up to 3 C is untouched": the pair size is 2.5 C, so 3 C noise earns the arrival
  allowance) and `thermal_guard.c:1074` (names EDGE_C, the code uses PAIR_C). The study says "without edges nothing changes": same error. In the prototype.
- L2. The mutation "sizes outlive their memory": no new unit test is needed. `g1_drop_run(8.4, 0, 900, 8)` in `test_thermal_guard.c` already sees it (301 s, 700 s with the mutation) but only asks for `> 0`. Ask for `== 301` (prototype).
- L3. Dangling references to the removed row ONEZONE-G1-LIMIT: `ROADMAP.md:332` ("below"), `SAFETY_CASE.md:917`, `LEADBACK_STUDY.md:291` and `:374` (the last still says the row faults).
- L4. Study trace A1 (trip at 41875 s) is from the old base. On dev b26376203 this row already finishes short (40998 s, -0.49), as does cone 04 at 80 %.
- L5. Study, dead element: with a current sensor a **partly** dead element (25 or 50 % left) in the last 180 s before the trip ends finished short. The table names only the case without sensor. An open door or lid (heat loss up 20 %) also ends finished short in 10 of 12 rows (fault only when opened 600 s before on `ok2z1`), and the notice names only elements and thermocouples.
- L6. `ONEZONE_G1_STUDY.md:64` refers to "the hand-back" for `sim_at_e3q` and `sim_tube_study`. State the result.
- L7. A loose contact that swings the reading by 15 C each minute, 20 C low, from 900 C (`ok3z1`, no noise): over-fire +0.77 cone, dev +0.52.

## The questions

1. **First review.** H1 closed (one-step limit). M1 closed. M2 closed (one combined condition, both rules tested). M3 closed (text and tests). M4 closed (detach test, and the
   4 rows of H1's kind are as dev). L1, L2, L3 closed; L4 examined, no change; L5 closed; L6 only partly (M4 above).
2. **Arrival allowance.** 192 fault rows (`ok3z1`, `ok2z1`; dead, stuck, slip in two steps of 10 C, slip with bounce, loose contact, slide; at 900 C and in the hold; noise 0, 3, 5; steps 0, 8, 5 uneven; sensor on and off):
   no fault missed. FAULT to SHORT: 2 rows (stuck near the ceiling, same second). With other heater timings and even steps there are 19 more: see M5. A dead element with 8 C steps and noise 3 is found 120 s later (451 to 571 s, 325 to 445 s). The latest found is a
   loose contact in the hold: 183 to 1083 s, reading 20 C low, true temperature 1175 C against 1222 C. On `ok2z1` dev had ended 3 h too early (-9.62 to -6.51 cone); tip runs on to -1.81 to -1.16.
   Two noise jumps: a guard-only harness with a stuck reading 5 to 12 C low (20 seeds) always trips in 301 to 601 s with noise 3; with noise 5 the worst case goes from 901 to 3001 s.
   **Heater window: 120 s cannot occur.** The window in use is limited to 60 s (`zones_config_accessors.h:283`, `zone_heater_cfg_clamp_for_use`), so an on and off pair always fits in 90 s. Minimum on-time 10 or 20 s changes nothing in that argument.
   Measured (144 rows: 30/10, 60/10, 60/20, 120/20 s; dead, stuck, healthy; steps 5, 8, 8 uneven): 120/20 is identical to 60/20 in every row. Dead element: no result changes, found at most 110 s later (30/10 window, 604 to 714 s).
   Healthy rows: all 48 identical on dev and tip.
3. **Autotune.** 36 healthy draws with new seeds (3, 5, 8 C, even and uneven): tip **0 trips**, dev 23. Dead or 25 % element injected at 700, 960, 1040, 1100 C and later (50 rows, sensor on): where dev got as far as the fault, the
   same second except 8 C steps at 960 C: 316 s and 386 s later (1178 to 1494 s, 1178 to 1564 s). The kiln is cooling then, so this is harmless. Where dev had tripped falsely before the fault, tip finds it in 984 to 1451 s.
4. **Plateau floor.** 72 rows, element dead, at 50 % or 25 %, or lid open, 60 to 900 s (lid to 1800 s) before the trip of a weak kiln: tip ends on **the same second with the same cone result as dev in all 72**; only the label changes. Dead element
   without sensor: finished short up to 180 s before the trip, fault from 300 s. With sensor: always a fault. Heat goes off on that tick, so the true temperature is harmless.
5. **Removed row.** 36 rows without steps: 0 faults on tip (dev 4: `ok3z1` cone 6 at 85 %, `ok2z1` cone 04 at 80 %), the 4 finish short. `ok2z1` cone 04 at 85 %: fault to short. `large1z` cone 10 at 85, 80, 70 %: no fault on dev or tip.
   With steps: M2. `s6h1z` still faults, 40 to 85 cones short (a plant with a third of the power; the study says so).
6. See L2 and M4.
7. **Merges.** TCGAP: no text conflict. Pause: conflicts only in ROADMAP and GUARD_TEST_MATRIX. `thermal_guard_reset_keep_drift` clears the new step memory, and that is right: the gap itself is no heater edge, the guard 1 window restarts too, and new edges come
   back within one heater window. Add the step fields to the "cleared on purpose" list there. It must still keep the pause package's `g4r_*` fields, as its own comment asks. Stack: M1.
8. Documents: M2 to M4, L3 to L6. `check_doc_citations` passes on the merged tree.

## Outside this package, same on dev

Healthy `ok3z1`, cone 04, 85 % power, no current sensor: **false guard 3 fault ("possible welded relay") at 6195 s with a 20 s minimum on-time and at 6315 s with a 30 s window** (heat commanded off 314 and 374 s, reading up 20.1 C, true temperature about
90 C). With 60/10 it finishes. The steps in these rows start at 940 C, so they are not the cause. Needs its own ROADMAP row.

## Not checked

Real kiln. `sim_at_e3q` and the full `sim_tube_study` self-check on the tip (stopped, to stay within 4 sims; `sim_realexec` self-check passed). The host tests of the merged tree. The full 750 and 972 row matrices on the tip. Autotune faults without a current
sensor and with three zones. Prototype: applies to the tip and the assertion was tried in a small harness; the host test suite was not run with it.
