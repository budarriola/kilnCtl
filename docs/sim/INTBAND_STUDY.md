# INTBAND study (2026-12-28, round 2): a kiln with PID values and no heating model after an ordinary event

## Answer
- Cause: a zone without a stored model has a PID range of 25 C (`PID_FUNCTIONAL_RANGE_C`), equal to the ramp lock band (25 C). The lock holds the zone at the range edge, every crossing cleared the integral, and a resume cleared it again. Without a model there is no feedforward, so the integral is the zone's only knowledge of its holding power: losing it left the zone at `kp x range` for hours. On the c6h10 plant (Kp 0.02, Ti 900 s, undisturbed 9.13 h) a 30 s pause at 800 C took 17.43 h, a 30 C low reading for 10 s 17.54 h, an open thermocouple for 60 s 14.76 h, a start at 1000 C 10.55 h.
- Rule (built as `pid_cfg_t.keep_integral`, set by `zone_refresh_pid_range` for a zone with no model):
  1. More than 25 C below the setpoint: full output as before, the integral is **not cleared**.
  2. Within 15 C beyond that edge it follows the full output the zone really gets (back-calculation, 900 s), up to `1 - Kp x 25`, so P + I never exceeds full output at the edge. Farther below it stands still: a long climb winds nothing up.
  3. More than 25 C above the setpoint (a cooling segment): cleared as before (CL-04).
  4. A resume keeps it (`profile_executor_resume`).
  Zones with a model and autotune runs are untouched (60 matrix rows with a model: identical to dev).
- Same rows after the rule (nom_3z cone 6, Kp 0.02 Ti 900): pause 9.139 h, glitch 9.136 h, open 9.173 h, start at 1000 C 2.860 h.
- Not clean against the owner gate, stated openly: more rows end over +0.35 cone than on dev (62 of 900, dev 7), caused by the arrival gate (section 4); nine rows end worse than dev, each with a cause (sections 4 and 9); the lead cap ends brtf6slow 0.4 cone shorter (section 5).

## 1. Round 1 and why it was replaced
Round 1 (a 40 C clear range, forced full on/off between 25 and 40 C, a legacy-range hook in five self-check rows) left the resume clearing the integral (104 of 290 short events still cost more than 15 minutes), had a second path through the PID and a static assert tied to the default lock band. The review (`intband_review1`) compared six rules on 16 to 28 rows and recommended the rule above; it is built here with the hook, the 40 C constant, the static assert and the second path removed. Rejected: range 28 to 50 C (new guard 4 faults on weak kilns, +3.09 cone one-zone over-fire at 35 C), keeping the integral while locked (undisturbed rows worse), a hysteresis for all zones (model rows changed), normal PID output between 25 and 40 C (guard 4 fault on large_1z), a bleed (pauses still cost 4 h), a frozen integral that a resume still clears (a pause still cost hours at default gains).

## 2. Dependents
- `pid.c` (the rule; `PID_KEEP_FOLLOW_BAND_C` 15, `PID_KEEP_FOLLOW_TAU_S` 900), `profile_executor_feedforward.c` (the flag is set before the "unchanged" test, whose cache outlives a firing), `profile_executor_status.c` (resume: the seed's zero is undone for a zone without a model). `pid_cfg_t` keeps its size.
- Not touched: the ramp lock band, guard 4's band, the autotune (its runs never set the flag), the arrival gate.
- The lock band is configurable per zone; the rule reads only `pid_range_c`, so no constant has to track it.

## 3. Tests
- `test_pid.c`: keep, follow to `1 - Kp x 25`, stand still far below, clear above, no negative follow, flag off = old clearing.
- `test_profile_executor_prestart.c`: real start, real refresh, real pause and resume with and without a model (a model zone restarts from the feedforward, a zone without one keeps its integral); the two-firings test of round 1 stays.
- `sim_realexec` self-check (all pass). The five rows that kept the old behaviour through the hook are re-chosen without it; each reaches the place it is for (the harness prints the counters as `G4FOLLOW_COUNTS`):

| Row (brtf6slow, no model unless stated) | Reaches | Second |
|---|---|---|
| finshort: zone 0 reading slides 0.6 C/min from 1000 C | guard 4 drift end, finished short (end reason 4), no trip, bottom zone | 24108 |
| g4follow call site: zone 2 slides 0.3 C/min from 1000 C | plateau end (reason 6), call 1, hand-off 0 | 29996 |
| weak element hand-off: zone 2 element at 0.6 from 1150 C, stored models | rule E hand-off of zone 2, DONE | 26513 (hand-off 1) |
| weak element from 1000 C (ruled pin) | guard 1 fault, hand-off 0 (dev: guard 4 at 19915 s) | 17734 |
| veto: zone 1 slides 0.6 C/min from 1000 C, models | guard 4 fault, call 1, hand-off 0 | 25751 (dev 26021) |
| small element veto: zone 1 element and loss at 0.7, slides 0.6 C/min from 1000 C, models | rule E refuses (0.7 over 0.65), guard 4 fault | 25057 |

  The old small-element row (zone 2, 0.3 C/min from 900 C) now ends finished short without a trip, so it no longer reaches the veto.
- Pins accepted as ruled: `brtf6nom` 6.059 h, bottom -1.21 to -0.76 cone (better); weak element from 1000 C: guard 1 at 17734 s, the element has 60 percent of its power, a real fault found 36 minutes before dev; `brtf6slow` 7.177 h, -0.86/-0.38/-0.70 (dev 10.04 h, -0.43/-0.50/-0.39), section 5. The hours pin of the 30 s pause at 800 C is now 9.139 h (was 9.227 h): round 1 cleared the integral at the resume, which cost 5 minutes; now the pause costs nothing (undisturbed 9.134 h).
- Negative tests of the new tests: `tools/negtest.ps1` on the committed tree, 13 mutations, all CAUGHT with a pattern naming the intended check: pid.c (clears always, never follows, follows a negative gap, follow band 0, follow band unlimited, kept above the setpoint) by the `INTBAND` lines of `test_pid.c`; flag always on, always off, resume does not restore, resume keeps with a model (pattern "with a model the resume restarts from the feedforward", which round 1 of the prototype missed with a wrong pattern) by the prestart test; flag off by the self-check hours pin; call site of `g4follow_try` removed by the g4follow rows.

## 4. Gate result (data in `docs/sim/data/intband/`, repeatable: its `README.md`)
900 rows without a model: nominal, large, small, ownerkiln2 and ownerkiln3 plants, one and three zones, cones 04, 6 and 10 on three plants, six gain sets, undisturbed, pauses of 30 s, 10 min and 1 h at 400/800/1100 C, glitch, open contact, start at 600 and 1000 C. Dev rows: the 820 of round 1 plus the 230 that were missing (dev run here with the same harness). The `model` rows of the nominal, large and small plants cannot be repeated (their model files are gone); the 60 model rows of ownerkiln2 and ownerkiln3 are identical to dev.

| 900 rows | dev | round 1 | final |
|---|---|---|---|
| ended in a fault | 45 | 25 | **9** |
| not finished in 40 h | 38 | 1 | **0** |
| more than 3 cones short | 40 | 20 | **12** |
| over +0.35 cone | 7 | 35 | **62** |
| undisturbed (90): fault, unfinished or over 3 cones short | 13 | 3 | **0** |
| short events (30 s pause, glitch, open) costing over 15 min | 178 of 397 | 137 of 427 | **11 of 446** |
| short events, 90th percentile / worst, min | 397 / 1439 | 101 / 518 | **5 / 52** |
| long pauses (10 min, 1 h; the pause subtracted) over 15 min | 131 of 161 | 168 of 177 | 145 of 179 |
| long pauses, 90th percentile / worst, min | 445 / 868 | 108 / 362 | 82 / 127 |
| mean time, 803 rows finished in all three | 15.84 h | 11.98 h | 11.71 h |

Long pauses cost the pause plus the reheating (about 1 h more than the pause in every design, also with a model), so they stay over 15 minutes. End of hold in hours, nom_3z cone 6 Kp 0.02 Ti 900 (dev / round 1 / final): pause 30 s at 800 C 17.43 / 9.23 / 9.14; at 1100 C 14.55 / 9.66 / 9.15; pause 10 min at 800 C 9.64 / 9.64 / 9.64; glitch 10 s 17.54 / 9.14 / 9.14; open 60 s 14.76 / 9.17 / 9.17; start at 1000 C 10.55 / 2.86 / 2.86.

### Rows worse than dev: 10 rows, 4 causes (round 2; round 3: section 9)
A row counts when dev finished it within 3 cones and the final code faults or ends over 3 cones short.
- **large_1z cone 6 Kp 0.04 Ti 900, start at 1000 C** (dev 9.38 h, -2.11; final guard 1 at 761 s). Existing hot-start fault: the zone heats at about 70 percent duty and rises 4.19 C in 10 min where guard 1 needs 5. Dev faults the same row in 5 of the 6 gain sets (guard 1 at 1207 to 18123 s), final in 4 of 6; which sets pass changed, the fault did not. ROADMAP G1-HOTSTART-1Z.
- **own2_1z default gains: pause 30 s at 800 C, start at 600 C, start at 1000 C** (dev +0.05, -0.57, -0.67; final -7.26, -7.17, -7.53 at 9.3, 5.7, 1.8 h). The kiln is at its power limit (full duty, 0.3 to 0.5 C/min near 1100 C). The ramp lock is shorter (start row: 0.93 h against 4.96 h on dev), the plan runs ahead, and the plateau end (reason 6) reads the slowly climbing reading as flat at 1102 C and finishes short. The same kiln ends 5 of 10 dev rows over 3 cones short (-4.2 undisturbed) and 3 of 10 final rows: a knife edge at the power limit that moved to other rows.
- **ok3_3z Kp 0.02 Ti 300: pause 30 s at 400 and 800 C, pause 10 min at 800 C, open 60 s** (dev finishes at 19.8 to 21.8 h, -0.35/+0.17/-0.89; final guard 4 at 35149 to 36896 s, about -5 cones). Same kind of kiln: the undisturbed final row spends 5.94 h in the ramp lock and ends at 13.06 h; the pause row spends 2.85 h, so the plan runs ahead and the last ramp ends 28 to 32 C behind at full duty, and guard 4 (30 C for 600 s) trips. Dev faults this kiln the same way undisturbed with Kp 0.04 (36099 s, review) and ends its own undisturbed Ti 300 row 2.9 cones short after 18.2 h.
- **ok3_3z default gains: pause 30 s at 1100 C** (dev 21.0 h, -2.25/-1.76/-2.75; final guard 4 at 38212 s, -7.2): the same guard 4 knife edge (lock 5.98 h, lag 30/25/31 C). **Start at 1000 C** (dev -1.74/-1.28/-2.30; final -5.44/-5.02/-5.89 at 6.47 h): the weak-zone rule ends the heating (end reason 4) at 1127 to 1135 C where dev ended it at 1160 to 1176 C; the top zone lags up to 47 C. The plan outruns the weak kiln sooner, the cause of section 5.

### More rows over +0.35 cone: known, accepted, not fixed here
62 rows end over +0.35 cone against 7 on dev (round 1: 35). 44 are the one-zone ownerkiln3 kiln (worst +0.57; dev ends the same rows mostly short, -0.3 to -3.4 cone), 16 nominal three-zone rows (worst +0.75), one large (+1.23, start at 1000 C), one small (+0.51). Cause: the **arrival gate** (`arrival_gate_tick`) stops the hold clock while a zone reads more than 3 C under its target, and all zones keep collecting heat; the kiln now arrives at the peak on time, so the wait shows. nom_3z cone 10 Kp 0.04: programmed hold 10 min, ran about 23 min, arrival wait 933 s against 136 s in the Kp 0.02 row that ends at +0.01; ok3_1z default: arrival wait 4429 s. The integral is not the cause: freezing it in the 25 to 40 C band gives the same row to the last digit, and with the witness hold (`RX_WITNESS=1`) the nom_3z rows fall to -0.10 .. +0.13 (review, section 1). Dev shows the same on kilns with a model (nom_3z cone 10 with a model +0.95/+0.31/+0.76). Package ARRGATE works on the gate; `arrival_gate_tick` is not changed here. KNOWN_ISSUES carries it.

## 5. brtf6slow (lead cap)
The plan outruns this kiln. Dev spent about 3 h more in the ramp lock at part power (the bug) and ended at 10.04 h, -0.43/-0.50/-0.39. Now the lead cap (0.30 cone, end reason 2) ends the heating at 7.18 h with the bottom zone 0.86 short (-0.86/-0.38/-0.70). "Three hours less" is a reason a potter would accept, 0.4 cone more under-fire is not: ROADMAP LEADCAP-SLOW. The pin stays with that row.

## 6. Real faults without a model (64 rows, `faults_final_round2.csv`)
Dead element, detached and frozen thermocouple, welded relay, at 600 and 900 C, on nom_1z, nom_3z, ok3_1z and ok3_3z with Kp 0.02 Ti 900 and default gains. 60 of 64 end in a fault; none is found later than dev by more than 3 minutes (nom_3z default dead and detached at 900 C: guard 4 at 22175 and 22109 s against guard 1 at 22009 s); most are found earlier (ok3_1z default dead at 900 C: 22491 s, dev 35421 s).
- **Welded relay not found** (4 rows): ok3_1z default at 600 C finishes +0.44 (round 1: guard 3 at 20310 s, dev 19530 s); at 900 C +0.46 (dev guard 3 at 42570 s); ok3_1z Kp 0.02 at 900 C +0.29 (dev guard 3 at 29790 s); ok3_3z default at 900 C finishes in all three designs. The undisturbed row of this kiln ends at +0.44 as well: it needs full power to the end, so a weld changes nothing until then. ROADMAP WELD-1Z-NOMODEL.

## 7. The pause package
The pause package (`pauselim`) touches the same resume. Its `exec_resume_keep_integral` gives a zone at its rail the pre-pause integral back as `max(integral, saved)`; a zone without a model never loses it here, so for those zones the two agree and that package only has to act for zones with a model. The hunks do not overlap (`profile_executor_status.c`: here the seed line in the zone loop, there the guard windows and the end of `profile_executor_resume`). Its reviewer's finding M-2 stands for the pair: with both, large_1z pauses of 30 s at 800 C end at +1.03 to +1.12 cone.

## 8. Open
LEADCAP-SLOW, G1-HOTSTART-1Z, WELD-1Z-NOMODEL (ROADMAP); the arrival gate (ARRGATE). Not run: the kiln itself; a programmed cooling segment in the simulation (unit test only); faults on small or large plants; the `model` rows of the nominal, large and small plants.

## 9. Round 3: the limit below 800 C (second review, data in `docs/sim/data/intband/`, README)
Review 2 found a HIGH: with the log-derived gains the follow learned the full output of a fast climb as holding power and a low first hold (candling, 90 to 400 C) ran 20 to 33 C too hot (up to 2 h). Built from its prototype: below `PID_KEEP_FULL_C` (800 C) the kept integral, and the level the follow aims at, are at most (T / 800)^2 of full output; from 800 C up the rule of round 2 is unchanged. The limit is a continuous function of the reading (a pause cools the zone slowly, a borrowed reading moves it as that reading moves, a momentary thermocouple gap does not call the PID, the integral stands); `test_pid.c` pins the step size from 800 to 600 C. Where the numbers come from: the square lies between the conduction (T) and radiation (T^4) growth of the heat loss; 800 C was the best of the knees the review tried (600 C and 600 / 1000 C bring back 7-cone-short rows or keep +15 C).

**First holds** (240 rows per program: nom_1z, large_1z, small_1z, own2_1z, ok3_1z; four gain sets (log-derived, the kiln's stored Kp 0.037 / Ti 370 s, Kp 0.01 / Ti 900, Kp 0.02 / Ti 900); climb 300 C/h to a 2 h hold of 90, 120, 200, 400 C; three noise seeds; figure = hottest true zone temperature above the hold):

| 240 rows | dev | d64944f98 | final |
|---|---|---|---|
| faults | 1 | 0 | 0 |
| unfinished | 0 | 0 | 0 |
| first hold more than 10 C too hot | 142 | 211 | 144 |
| more than 20 C too hot | 85 | 151 | 83 |
| more than 5 min above +5 C | 138 | 228 | 145 |

The final code is back at dev's level: the worst rows of d64944f98 (nom_1z log-derived 200 C +31.4, ok3_1z Kp 0.01 / Ti 900 200 C +32.8) are +7.7 and +10.1. The rows that remain over 10 C are on dev as well (the kiln's stored gains alone give +15 to +84 C at 90 to 400 C on every plant, `own2_1z` at 90 C +84 C, identical on all three programs): an old gain problem that is not this package's. The largest rows above dev (worst of three seeds): ok3_1z log-derived 400 C -1.8 against -7.3 (+5.5), own2_1z log-derived 400 C +4.2 against -0.2, nom_1z Kp 0.01 / Ti 900 400 C +9.5 against +5.3, own2_1z Kp 0.02 / Ti 900 120 C +58.2 against +55.7; by the worst of three seeds no row is more than 5.5 C above dev; seed by seed 5 rows go over 10 C that dev kept under it (worst own2_1z Kp 0.02 / Ti 900 400 C seed 2 +27.9 against +6.4; dev's worst seed of that row is +27.8).

**The 900 matrix, final code** (nominal, large, small, ownerkiln2 and 3 plants, six gain sets, `mid_final_round3.csv`):

| 900 rows | dev | d64944f98 | final |
|---|---|---|---|
| ended in a fault | 45 | 9 | **8** |
| not finished in 40 h | 38 | 0 | **0** |
| more than 3 cones short | 40 | 12 | **8** |
| over +0.35 cone | 7 | 62 | **62** |
| undisturbed (90) fault, unfinished or over 3 short | 13 | 0 | **1** |
| short events costing over 15 min | 178 of 397 | 11 of 446 | 18 of 447 (worst 256 min, d64944f98 52) |
| long pauses over 15 min (worst) | 131 of 161 (868 min) | 145 of 179 (127) | 141 of 179 (291) |
| mean time, 811 rows finished in all three | 15.82 h | 11.72 h | 11.81 h |

The limit costs time on Kp 0.01 kilns (the follow is slower to refill below 800 C): large_3z cone 6 Kp 0.01 Ti 900 10.1 h to 13.6 h, nom_3z Kp 0.01 +17 min, nom_1z log-derived +40 min; no row ends worse for it. Faults: the 8 left are the same 8 as before (4 large_1z starts at 1000 C = G1-HOTSTART-1Z, 4 ok3_3z Ti 300 guard 4 rows). Rows worse than dev: 9 (round 2: 10); the undisturbed row that is now bad is `own2_1z` log-derived cone 6, -0.22 to -7.26 at 10.1 h, and the same plateau-end knife edge moved again (section 4: dev ends this kiln -4.2 undisturbed): `own2_1z` log-derived start 600 and 1000 C, `ok3_1z` log-derived pause 30 s at 800 C and `large_1z` log-derived start 600 C changed places, 5 rows end 7 cones short for it that did not, 6 rows that did are fine. The cause is the plateau end (end reason 6) reading a zone that still climbs 0.3 to 0.5 C/min at its power limit as flat at 1105 C; the ramp lock is 2.4 h shorter in the bad rows than in the good ones (ok3_1z log-derived: 6.30 h undisturbed, 3.87 h with a 30 s pause at 400 C, -7.34). Not changed here (the end rule is another package); a small change to the limit cannot reach it because the limit is full from 800 C and the end comes at 1105 C.

**Weld rows and real faults** (64 rows, `faults_final_round3.csv`): 61 end in a fault (d64944f98 60, dev 63 of its 64 with one not finished). Welded relay: `ok3_1z` log-derived at 600 C is found again (guard 3 at 20430 s, dev 19530, d64944f98 not found), at 900 C still not found (+0.44, d64944f98 +0.46, dev guard 3 at 42570 s), `ok3_1z` Kp 0.02 at 900 C not found (+0.29, dev 29790 s), `ok3_3z` log-derived at 900 C not found by any program (-0.48). All other weld rows are found at the dev time or earlier. Frozen thermocouple: `nom_3z` at 600 C guard 8 at 14827 s as dev (d64944f98 ended without a fault), `ok3_1z` at 900 C and `ok3_3z` at 600 / 900 C end in a fault of the run without a named guard as dev. No fault is found later than dev by more than 5 minutes except the weld rows above.

**The owner's kiln** (`ok3_3z`, `ok3_1z`; cones 04 and 6; start 18 and 300 C; kiln gains (Kp 0.037, Ti 370 s), log-derived, Kp 0.04 / Ti 900; none, pause 30 s at 400 / 800 / 1000 / 1100 C, pause 10 min at 800 / 1000 / 1100 C, open contact 60 s at 700 / 900 C; 168 rows per program):

| 168 rows (start 18 + 300 C) | dev | d64944f98 | final |
|---|---|---|---|
| ended in a fault | 9 | 2 | **2** |
| more than 3 cones short | 5 | 4 | **2** |
| 0.35 to 3 short | 48 | 40 | 40 |
| over +0.35 (arrival gate, at most +0.49) | 7 | 21 | 26 |

The two rows that end badly in both starts: `ok3_3z` cone 6 kiln gains pause 10 min at 1100 C (guard 4 at 30551 s from 300 C, 37304 s from 18 C; dev 30672 / 37388 s, d64944f98 finishes): the existing guard 4 coin toss on this kiln (COUPLING-G4 / the guard 4 package), the package neither causes nor cures it; `ok3_1z` log-derived cone 6 pause 30 s at 400 C (-7.34 / -6.96, plateau end above, dev -2.91 / -2.66). **`ok3_1z` cone 6 from 300 C** (the rows round 2 left out), log-derived gains, 7 rows: dev -2.6 to -3.5 cones (one guard 1 at 48005 s), d64944f98 four rows -6.5 to -7.4, final six rows +0.16 to +0.46 and one -7.34. With the kiln's stored gains all 7 rows end +0.15 to +0.46 (dev -0.26 to -0.37, one +0.32).

**The two costs the review named.** `large_1z` log-derived, 30 s pause at 800 C ends in guard 1 in the review's tree; on this tree (merged with dev f6ff8fde1) it finishes: cone 6 19.55 h, -1.24 (d64944f98 14.02 h, -6.85; dev -47 on its harness), cone 4 14.05 h, -0.12; six more noise seeds, cone 6 -0.81 to -1.24 and cone 4 -0.09 to -0.22, no fault. The pause at 1000 C that faulted d64944f98 (guard 1 at 44864 s, cone 4) ends -0.19. The weak plant is a knife edge for guard 1 (it faulted d64944f98 and dev in other rows) and the merge moved it; nothing was changed for it. `ok3_3z` log-derived 10 min pause at 1000 C from 300 C: -0.00/+0.13/-0.13 to +0.02/+0.13/-0.13 (9.47 h, d64944f98 8.97 h; 4.5 cones short is not reproduced); with kiln gains the guard 4 row above is the only bad one.

**Checks.** sim_realexec self-check, test_pid, the prestart test: pass. Negative tests (`tools/negtest.ps1` on the committed tree, 5 mutations): CAUGHT by `test_pid.c`: the kept integral not limited, the limit linear instead of square, the limit in steps of 50 C (the new smoothness check), the follow aiming at full output below 800 C. The mutation the second review missed (flag set only when the range inputs changed) is MISSED again and cannot be caught: `zone_runtime_t` is zeroed at every start (`profile_executor_run.c` `memset(s_exec.zones, ...)`), so the range cache is cold at each firing and the mutant is equivalent to the code; the comment that said the cache outlives a firing was wrong and is corrected. The prestart test now starts a firing without a model, a second one without a model, a third with a model saved in between and a fourth after it was cleared; each flag is checked after the per-tick refresh. Target build: `.dram0.data` 24866 of 25000, executor stack 3440 B (ceiling 3440, no reserve).

## 10. Third review: programmed cooling and guard 4 (2026-12-28)

A firing told to cool at 300 C/h, faster than the kiln can, ended in a guard 4 fault more often with the kept integral: a relay pulse is then often still on when the zone leaves the band, and the drift clock ran out before the heat-off window that excuses a slow cooling. The clock now waits up to 120 s for that window (`G4_COOL_PULSE_S`, `thermal_guard.c`).

| Faults | before INTBAND | without the fix | with the fix |
|---|---|---|---|
| 1000 C, 300 C/h down to a 760 C hold (27 rows, 7 plants, 4 gain sets) | 4 | 10 | 0 |
| 700 C, cool to 400 C, up to a 500 C hold (24 rows) | 0 | 9 | 0 |

At 150 C/h no program faults (16 rows). The 64 fault rows of section 6 are unchanged. Of 96 welded-relay rows 94 fault with and without the fix; four differ, two of them later.

Not cured, also measured: holds at 550 to 700 C end up to 27.5 C hotter than before (-16.4 to +11.1 C; worst +19.3 C against -7.9 C), while the mean error of these holds is much smaller than before; `large_1z` with Kp 0.01 and double heat loss ends cone 6 in guard 1 at 8 to 9 h where it finished 10 cones short before; a model removed just below a hold overshoots it by 30 to 37 C, the same before.

Together with ARRGATE the pause rows of `docs/sim/data/pauselim/round5` (49 + 3 + 3 + 10) are identical to those before, except one undisturbed row (`large`, full power, cone 6): 23.3 h to 10.2 h, 0.33 cone lower, inside the band.

**Fourth review, on the merged tree (2026-12-28).** With a negative calibration offset the raw reading leaves the guard's band minutes before the PID stops heating, so the 120 s wait did not help. Healthy rows ended by a fault, 57 rows (5 plants, one and three zones, A 200 and 300 C/h, B 300 C/h): offset -8 C before INTBAND 9, with the wait only 26, final 0; offset -4 C 7, 6, 0. Now the band above the setpoint is widened by the downward correction (at most 30 C), and a window the clock waited for gets no grace. Without an offset 295 rows (150 to 600 C/h, stored models too) have no fault. LOW, open: a pause of 30 min at 1200 C, 13 C below a cone 6 peak, ends `large_3z` with Kp 0.02 at +0.60 cone (+0.15 before), because the climb is repeated on plan.
