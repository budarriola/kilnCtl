# ONEZONE-G1: false guard 1 ends on one-zone kilns (host-simulated, not kiln-verified)

## Answer

- **A (healthy or weak one-zone kiln at its power limit ends in a guard 1 fault).** Cause: the plateau shape test of `finish_short_plateau_end` refuses a kiln at a hard power ceiling because its last climbs stop abruptly (a climb above 1.0 C per 10 min followed by one under a quarter of it). A kiln at its element limit stops like that (2.57, 2.36, 1.24, -0.06 C per 10 min). Fix, one combined condition: on a kiln with ONE zone and no peers (a separate safety thermocouple does not change this, see M3 below) the abrupt-stop floor is 8.0 C per 10 min (`PLATEAU_ONEZONE_DECAY_FLOOR_C`) instead of 1.0, and a zone whose finish-short verdict was already justified in the run (the LEADBACK deferred verdict) needs no plateau shape at all. Everything else of the plateau end is unchanged (heating proven, reading at least 600 C, window not falling, not falling over 10 min, plateau_trip_ok, peers, and J7 testimony). Three-zone kilns use the old floor.
- **B (one-zone autotune with constant 5 to 15 C heater steps in the reading trips guard 1 at 8.9 to 9.6 h).** Cause: the reading steps by 5 to 15 C when the heater relay switches; a window that closes with the heater off reads one step low, the sheath-lead compensation turns an edge into a pulse, and the arrival band (3 C) is then judged on the low reading. Fix in `thermal_guard.c` (the code runs on every zone of every kiln, not on one-zone kilns only; a reading that never jumps by 2.5 C in one tick, as in every noise-free run, is untouched; noise of 3 C peak to peak reaches that size and can earn the arrival allowance, see the three-zone rows below):
  1. A one-tick jump of 4 C per second of tick or more (up to 30 C) is summed; a net fall is given back to the window rise, at most the LARGEST SINGLE step down (review H1: the sum of steps could pay a real stall back), a rise is never taken away (review M4).
  2. No lead credit within 90 s of an edge (and for a window that started within 90 s of one).
  3. Arrival (review M1): while edges of BOTH directions were seen within 90 s (jumps of 2.5 C or more, `THERMAL_GUARD_G1_PAIR_C`), the arrival band is judged on the window's best reading, never by more than the smaller of the last two steps. A single drop (a stuck or detached thermocouple is one step, not a heater edge pair) gets nothing; step sizes are zeroed when their 90 s memory runs out.

## Review rulings and the final rule

The prototype of the review (window-bounded largest step down as the arrival allowance) fixed the review's rows but cost ownerkiln2 as one zone (cone 10, 7 C steps: -10.55 against -5.83 on dev, window phase) and one autotune draw (5 C, seed 11: the window closed with the heater off, error 3.19 against the band 3.0, allowance 0). The final rule (3 above) passes both. A simpler rule was measured on the same rows: judge guard 1's rise from exponential means (tau 60 s) of the reading and the lead instead of single steps. REJECTED, numbers (trips in 12 one-zone autotune draws, seeds 1 to 12, steps 3 / 5 / 8 / 15 C; scratch draws of the author on builds that were not kept, the draw files are NOT committed, so these counts are history, not gate data; the committed gate for the autotune is the unit tests and the second review's 36 draws: this build 0 trips, dev 23):

| Rule | 3 C | 5 C | 8 C | 15 C |
|---|---|---|---|---|
| dev (before) | 1 | 10 | 11 | 11 |
| prototype | 1 | 1 | 0 | 0 |
| means rule | 0 | 9 | 10 | 8 |
| final | 1 | 0 | 0 | 0 |

The means rule fixes the ownerkiln2 row (-5.83 as on dev) but a mean cannot see that the window closed on a heater-off reading, so the autotune gets worse than the prototype. The 3 C seed 5 draw trips on dev too (steps under the 4 C edge size). Twelve other seeds (20 to 31) with uneven edges (the step up reaches only 0.8 or 1.2 of its size in the first second, reviewer-like 4.4 against 3.5 C): final 0 trips of 12 at 4.4, 5 and 8 C in both directions; prototype 8 and 6 at 4.4 and 5 C; dev 6 to 10. An artificial half-split edge (the step reaches half in the first second) at 5 C: final 6 of 12, prototype 9, dev 12 (the dev draws trip at the same place; not a step size a real kiln showed). Without the arrival allowance 5 C trips 8 of 12, 8 C 6 of 12, 15 C 2 of 12.

## What separates the cases (A)

| Case | Evidence | Outcome |
|---|---|---|
| Current present at full duty, J7 independent, agrees, below target | element works, reading true | finish short (rule 1, unchanged) |
| J7 at or above target, or 35 C or more from the zone | zone reads false-low | fault |
| Current present, J7 absent or following the zone | element works; reading may be low | smooth stop or small climb: finish short; falling, sliding or an abrupt stop from a ramp above 8 C per 10 min: fault |
| Current sensor present but no current at full duty | dead element, K4 or relay | fault |
| No current sensor, J7 independent | J7 decides | as row 1 or 2 |
| No sensor, no J7, window falling | dead element cools the kiln | fault |
| No sensor, no J7, flat window | a dead element within about 150 to 210 s of the trip looks the same as a weak kiln | finish short, heat off; notice on the LCD and the web (text in the next section) |
| Partly dead element (25 or 50 percent left), with a current sensor, in the last 180 s before the trip | looks like a weak kiln | finished short (second review L5; the row above is the same case without sensor) |
| Open door or lid (heat loss up 20 percent) | the kiln really cannot climb | finished short in 10 of 12 rows (fault only when opened 600 s before on `ok2z1`); the notice names elements, relay and thermocouple, not the lid |
| Thermocouple stuck (near the ceiling, in the hold, or at 900 C in the climb) | not separable from a weak kiln by reading alone | label becomes finished short, no trip stays on record; heat is cut on the same second in 16 of 19 rows, 7 s earlier to 110 s later in the other 3 (see M5) |

Where nothing separates the cases the firing ends short with heat off: the heat is cut on the same tick as a fault (or within 110 s of dev, M5).

## M5 ruling: the end as "finished short", and what the user is told

Ruling (coordinator, second review M5): ending as finished short is accepted, because the heat is cut within 110 s of dev, but the user must be told that the thermocouple can be the cause. The text that existed said "Finished short, heat off. Check elements + thermocouples" on the LCD and "Check the elements and the thermocouples" after a reboot: no mention that the kiln stopped getting hotter and no mention of the relay. Now (`ui_page_home_stall_end_text`, one short sentence, one-zone ends only: release reasons J7 end and plateau end on one zone; the all-zones and drift texts are unchanged):

| Where | Text |
|---|---|
| LCD, live (55 chars, one strip line, no scrolling) | "Not getting hotter. Check elements, relay, thermocouple" |
| LCD after a reboot (56 chars) | "Last firing stalled. Check elements, relay, thermocouple" |
| Web page, live | "...Heat is off. The kiln stopped getting hotter at full power: check the elements, the relay and the thermocouple. A thermocouple that reads low gives the same picture, and then the ware can be over-fired ..." |
| Web page, after a reboot | "The last firing finished short: it was ended early because the kiln stopped climbing at full power. The kiln stopped getting hotter at full power: check the elements, the relay and the thermocouple. This was not a fault." |

Tests: `test_ui_page_home_graph.c` (live and boot text, length, the three words), `test_lead_end_notice.js`, `test_boot_finish_short.js`. The 59 characters of the boot line were not measured in pixels (the test bound for the strip is 58 characters at 458 px; the boot line is one character over that bound and carries no extra wide letters, but the strip itself was not photographed).

Cost, stated (second review M5, rows in `second_review.md`, heater-timing sheet `ok3z1`, `ok2z1`, cone 6, no current sensor, steps 5 and 8 C, no noise): of 48 stuck-thermocouple rows dev ends 38 as a fault and this build 19. Of the 19 that changed, 16 are stuck in the hold (true temperature 1174 to 1179 C), and **three are stuck at 900 C in the climb** (`ok2z1`, 5 C steps, window 60/10, 60/20 and 120/20; the last two are the same case): injected at about 21618 s, run ends at 23047 s on both builds, true temperature 937 C against a target of 1222 C (-23 cone), dev "guard 1" fault, this build "finished short, no trip". Nothing gets hotter (heat goes off on the same second in 16 of the 19 rows, 7 s earlier to 110 s later in the other three), but no trip stays on record for a stuck thermocouple that stopped the run 285 C below its target; the user is told by the text above that the thermocouple can be the cause.

## M3: the floor with a separate safety thermocouple (decision)

The floor condition is one zone, no peers, no peer J7; it is TRUE with a separate J7 too (earlier text said "no J7", wrong). Measured on the final build against a build with the floor off whenever a usable J7 exists: healthy one-zone rows with an independent J7 (ok3z1, ok2z1, large1z, cones 04/6/10, steps 0 and 8 C, power 1.0 and 0.85; 36 rows) and fault rows with an independent J7 (ok3z1, ok2z1, cone 6, sensor on/off, dead, 25 % element, slide 3 C/min, detached, pulled, stuck, at 900 s and hold; 48 rows): all 84 rows identical (label, end tick, cone), 0 new faults. J7 testimony (`j7w_testifies_against`: J7 at or above target or 35 C or more from the zone) still refuses the end, so the floor with a separate J7 neither relaxes a fault nor changes a healthy row. Decision: the code stays (one floor rule for every one-zone kiln, fewer states); the documents now say so, and prestart tests pin both cases (J7 at 1025 C agrees short: ends; J7 at 1200 C: fault).

## Traces

A1 ok3z1, cone 6, 100 % power: trip 41875 s (11 h 38 min) on the base of that first measurement, "rose only -0.76 C in 15.0 min (need 2.25 C)", true nodes 1179/1186/1170, peak 1187, -0.19 cone. Climbs 2.57, 2.36, 1.24, -0.06: abrupt-stop clause refused. Current 14 A, duty 1.0. That base is old: on origin/dev b26376203 and later this row without steps already finishes short (40998 s, -0.49 cone), as does cone 04 at 80 percent without steps (second review L4); the trace shows the cause, not today's dev.
A2 ok3z1, cone 04, 80 % power: trip 47872 s (13 h 18 min), "rose only 0.60 C in 15.0 min", nodes 1018/1029/1017, peak 1031, -0.69 cone. Climbs 3.55, 3.32, 3.11, -0.35. Now finishes short.
B ownerkiln3 one zone autotune, step 8 C, seed 5: base trip 8.94 h, window 5.0 min, raw 4.80 C, compensated 0.39 C of 2.5, reading 1023.0 against setpoint 1029.9. Now finishes.
B2 autotune 5 C seed 11 (review): arrival, the window closed with the relay off, error 3.19 against the band 3.0; the prototype allowance was 0. The pair-edge allowance covers it.

## Floor choice

The floor 8.0 C per 10 min was chosen above the largest pre-stop climb of a healthy weak row seen in the first measurement (6.74 C per 10 min). The rows of that choice (a base of an older dev, floors 3.5, 6, 8 and 10 compared on 262 healthy and 872 fault rows) were scratch files from superseded builds and are NOT committed; no count of that comparison is quoted here. What is committed and pins it: `test_shape_onezone_floor` (`test_plateau_shape.c`) and the final-build matrices below, where the fault rows (stuck, slide 3 C/min, 25 % element) behave as stated.

## Gate results (`docs/sim/data/onezone_g1/final/`, final build against `origin/dev` b26376203, merged with ecdd7b5cc)

The full matrices of an earlier build (750 healthy and 972 fault rows) were removed (review M3: the committed files were of the first version of the rule, with 4 new faults and 22 FAULT to SHORT that the final rule does not have). Every count below comes from a committed file in `final/`; `cmp2.py base new [--fault]` prints them. The cap-restructuring commits and the merge of ecdd7b5cc (TCGAP) leave 20 healthy and 20 fault rows of `final/` bit-identical in label, end second and cone (see "Rows rerun on the merged build" below).

Reduced matrices on the FINAL build (`final/`; `cmp` = same label, end time and cone against dev b26376203):
- Healthy with steps (96 rows: ok3z1, ok2z1, large1z, s90z1; cones 04/6/10; power 0.85; sensor on/off; noise 0 and 3 C; steps 5 and 8 C with noise-steps): 92 identical, SHORT to DONE 4 (ok3z1 cone 04, noise 3: -4.35 to -0.79 and -4.88 to -0.70 cone, heat cut 8 000 to 10 000 s later: dev ended early), new FAULT 0, colder 0.
- Faults with steps (96 rows: ok3z1, ok2z1; cone 6; sensor on/off; dead, 25 % element, slide 3, detached, pulled, stuck; at 900 s and hold; steps 5 and 8 C): 84 identical; 12 rows (ok2z1, 8 C, hold) dev ended SHORT at -8.83 cone at 31147 s BEFORE the injected fault; now the firing runs on (-0.93 to -1.04 cone, ends at 43747 s) and the fault is found at a true temperature of 1130 to 1175 C (target 1222 C): 10 SHORT to FAULT, 2 stuck-thermocouple rows SHORT to DONE. No fault found earlier-missed in the other direction; none ends more than 20 C hotter than dev because dev never reached the fault.
- Faults found later: none other than those 12 rows.
- Three-zone rows (108 rows: ok3, ok2, s6h, s90; cones 04/6/10; sensor on/off; noise 0 and 3 C; 8 C steps; dead, 25 % element, detached, slide 3; `z3h_*`, `z3f_*`): 107 identical in every column; one row (`ok3_6_1_2_0_1_detached_700`) differs in the printed window rise of the trip text (-537.68 against -533.37 C, a 4.3 C step given back), same trip tick, zone and decision. **That sentence was too narrow** (second review M4): the step code has no one-zone condition, and on the review's own sheet (`ok3`, 56 rows, noise together with steps, in `second_review.md`) **9 of 56 rows changed** in end time or result, two of them with noise only and no steps. All 9 are better or earlier, none is worse: cone 04 at 80 % power, noise 3, steps 8: dev guard 2 fault at 44920 s (-3.47 cone), this build finishes (-0.29), with and without current sensor (2 rows); a thermocouple stuck at 900 C found up to 1829 s earlier (4 rows); 3 rows end 55 s earlier. So the decisions of three-zone kilns are NOT always equal to dev: they change, for the better, wherever the steps or 3 C noise reach the guard windows.
- J7 independent (M3, above): 84 rows identical.
- `sim_at_e3q` and `sim_tube_study` self-checks on the final build merged with ecdd7b5cc: see "Self-checks" below.

## Rows rerun on the merged build, self-checks

Rows rerun on this tree (final build merged with origin/dev ecdd7b5cc, TCGAP): every 5th row of `final/hr_fin.csv` (20 healthy, `merged_h20.csv`) and of `final/fr_fin.csv` (20 fault, `merged_f20.csv`): label, end second, trip second and cone identical in all 40. Their cmp file is the row key.

Self-checks on the merged tree, each run with a 3000 s timeout: `sim_realexec` (self-check, strength_pct=0 bit-exact contract PASS), `sim_at_e3q`, `sim_tube_study` and `sim_witness` ran to completion with no failing check; the only failing host-test line of the runs was the boot-text test `test_ui_page_home_graph.c:567` (the new line did not start with "Last firing"), fixed in the final text. Target build of this tree: `.dram0.data` 24866 of 25000 B; `check_executor_task_stack_budget` OK (the review measured the executor frame of this package alone at 688 B and 3440 B total; merged with the pause package the `g4r_pad` of that package must be re-picked, review M1: 16 has room on both sides, and whichever lands last re-runs the check on its own ELF).

Autotune (one-zone, ownerkiln3, tube study draws with steps), trips: see the table above; uneven-edge draws and the arrival-allowance ablation in the same section.

## Limits

- The 4 `ok3z1` rows above (15 C steps) end 0.3 cone colder than dev: accepted cost.
- An artificial half-split 5 C edge still trips 6 of 12 autotune draws (dev 12 of 12); 3 C seed 5 trips on dev too.
- s6h1z and s90z1 are third-of-kiln plants and fail at full power with no fault; not gate rows.
- A stuck thermocouple ends as finished short instead of a fault in 19 of 48 heater-timing rows (dev 38 faults, this build 19): 16 stuck in the hold, and three stuck at 900 C in the climb that stop 285 C below their target (cost, accepted by the coordinator, M5 above; the text tells the user the thermocouple can be the cause).
- A weak `ok2z1` kiln (cone 04, 80 percent power) with 8 or 15 C heater steps still ends in a guard 1 fault (-0.72 and -1.33 cone, dev -0.97 and -1.33): ROADMAP row `ONEZONE-G1-LIMIT` (the plateau history takes the reading with its steps).
- A loose contact that swings the reading by 15 C each minute, 20 C low, from 900 C (`ok3z1`, no noise): over-fire +0.77 cone, dev +0.52 (second review L7); cost of the arrival allowance.
- A dead element with 8 C steps and noise 3 is found 120 s later (451 to 571 s, 325 to 445 s); the latest fault found by a loose contact in the hold is at 183 to 1083 s, reading 20 C low, true temperature 1175 C against 1222 C.
- Separate finding on origin/dev, not from this package: a healthy `ok3z1` kiln can end in a false guard 3 fault, ROADMAP row `ONEZONE-G3`.
- With no current sensor a dead element within about 150 to 210 s of the trip tick looks like a weak kiln.
- Guard 2's second check and the probe window with steps were examined: no healthy row in the matrices above trips there, so nothing was changed.
- Dead element during autotune: not re-run beyond the host suite pins and the unit test `g1_edge_stall_run`.
- Not kiln-verified.

## Tests

`test_g1_edge_steps` (`test_thermal_guard.c`: even and uneven edges, noise with steps, detach, single drop, arrival in noise, an old pair then a lone drop), `test_shape_onezone_floor` (`test_plateau_shape.c`), `G4C_ENDS` / `G4C_FAULT` rows in `test_g4climb_executor`, `test_profile_executor_prestart` (M2 deferred verdict on one zone, M3 separate J7 agrees/disagrees, `j7w_end_ok` give-back like guard 1). Host-only switch `KILN_TCNOISE_UNEVEN` in `sim_plant.c` for uneven edges. Negative tests (`tools/negtest.ps1`): give-back uncapped, no give-back, no arrival allowance, allowance without the cap, step sizes outliving their memory (caught by `test_sim_kiln.c:216`), floor off with a separate J7, `j7w_end_ok` without give-back, lead credit near an edge: all caught.
