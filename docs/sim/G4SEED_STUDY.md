# G4SEED: a healthy cone 6 firing on the owner's kiln model faults on guard 4 under some noise seeds (2026-12-28)

Host simulation only; no kiln access. Base: origin/dev f6ff8fde1 (`sim_realexec`, plant `ownerkiln3` = `RX_VARIANT=5`, bracket nominal, reading noise 0.3 C). Data and runner: `docs/sim/data/g4seed/` (`gs_run.py`, job lists `*.txt`, results `*.csv`). Status: sections 1 to 6 are the first package (A and B, both rejected: they lose a real-fault row). **Section 7 (G4SAG) is the fix that was built instead**: the plateau ending, not the guard, now ends a stalled kiln finished short. The seed rows are in the self-check.

## 1. Result in one paragraph

With the gains the owner's kiln stores today (Kp 0.0371, Ki 0.0001, Kd 0.7476, no model, "B") the cone 6 firing from 18 C ends in a guard 4 fault in **8 of 29** noise-seed / start combinations (seeds 1 to 13 at 18 C, 1 to 8 at 30 C and at 60 C; the review's exact seed list is not in its file, this set gives the same 8 of 29). The cause is neither over-fire nor sensor lag nor wrong arithmetic in the guard: the kiln really sags 3 C at full power on a plateau at about 1100 C while the ramp target stands still 30 C above the zone. With the log-derived gains and model that will be entered (set L) there is **no fault in 90 of 90** firings (cones 04, 6, 10; holds 0, 10, 30).

## 2. Mechanism, one annotated trace (seed 2, start 18 C, cone 6, stored gains)

`RX_G4DBG` rows of the executor's own guard 4 inputs (top zone = zone 2; limit = 25 C drift band + 5 C while the ramp lock holds = 30 C; clock = 600 s sustained outside the band):

| t (s) | what happens | zone 2 reading | target | gap | zone 2 duty / CT |
|---|---|---|---|---|---|
| 28800 | climb at 150 C/h, all zones at their rail | 1072.0 | 1100.3 | 28.3 | 1.00 / 14 A |
| 30600 | middle zone reaches its target and is backed off (lead back-off, duty 0.5); the laggard zones stay at their rail, the ramp lock holds | 1092.5 | 1112.8 | 20 | 1.00 / 14 A |
| 32000 | the stretch advances the target while the gap cap (reading + 30 - 2 = reading + 28) allows it | 1102.0 | 1128.1 | 26.1 | 1.00 / 14 A |
| 32400 | the target stops at the cap: reading 1102.6 + 28 = 1130.8 C. **Margin to the guard: 2 C.** | 1102.6 | 1130.8 | 28.2 | 1.00 / 14 A |
| 33000 to 34200 | the kiln, with its middle zone held back, cannot hold what it just reached: the top zone sags 0.09 C/min at 100 % duty. The target is never lowered, so the gap grows by the sag | 1101.9, 1101.2, 1100.7, 1100.2, 1099.9 | 1130.8 | 28.9 ... 30.9 | 1.00 / 14 A |
| 33600 | the gap passes 30 C, the 600 s clock starts (zone 2 `inband 0`, elapsed 4 s) | 1100.7 | 1130.8 | 30.2 | 1.00 / 14 A |
| 34317 | 600 s outside the band: guard 4 trips, zones 0 to 2, 9.53 h, about 5.5 cones short | 1099.9 | 1130.8 | 30.9 | 1.00 / 14 A |

The true plant nodes at the trip are 1108 / 1109 / 1101 C against readings 1108.0 / 1109.6 / 1099.9, so the reading is right (the 60 s tube lag is about 1 C here): the sag is real. Seeds that do not fault stop at the same place with a different noise sample: seed 4 holds zone 2 at 1093.7 C against a target of 1123.3 C, a gap of 29.5 C, **0.5 C under the limit**, for 6.7 h until the weak-zone release lets the whole kiln climb on (finished at 18.9 h, -0.28 / +0.17 / -0.86). Seeds 1, 11 and others release earlier (12.6 to 14.9 h). Whether a firing faults is decided by 1 to 3 C, which the noise at the moment the cap was computed (`ramp_assist_stretch_cap_c`, one reading, 2 C margin) and the sag decide.

Classification: a **control swing / stall at the power limit**, aggravated by a guard-side margin of 2 C that is smaller than the sag the plateau produces. Not over-fire (the kiln is 30 C under its target), not sensor lag, not the guard's arithmetic (it measures exactly what it is told: reading against commanded setpoint, 30 C, 600 s).

## 3. How wide (setting x cone x hold; 10 seeds per cell, starts 18 / 30 / 60 C by seed)

Faults / firings (healthy kiln, nothing injected). Holds 0, 10, 30 min give identical counts for the stored gains because the fault comes before the hold.

| plant, setting | cone 04 | cone 6 | cone 10 |
|---|---|---|---|
| `ok3_3z`, (a) stored gains B, no model | 0 / 30 | **12 / 30** (8 / 29 in section 1) | **30 / 30**, guard 4 at 14.2 to 14.8 h, 9 cones short |
| `ok3_3z`, (a) gains L without model (`Ln`) | 0 / 30 | 0 / 30 | 0 / 30 (4 and 6 of 10 finish within 40 h at holds 10 and 30; the rest still running) |
| `ok3_3z`, (b) log-derived gains and model (L) | 0 / 30 | 0 / 30 | 0 / 30 |
| `ok3_3z`, (c) simulated all-zones autotune, power 1.00 (set AT0) | 0 / 30 | 0 / 28 | 0 / 30 |
| `ok3_3z`, (c) autotune, power 1.02 (AT2) | 0 / 30 | 0 / 30 | 0 / 30 |
| `ok3_1z`, B | 0 / 30 | 0 / 30 | 0 / 30 |
| `ok3_1z`, Ln | 0 / 30 | 6 / 30, **guard 1** | 0 firings finished in 40 h (no fault) |
| `ok3_1z`, L | 0 / 30 | 0 / 30 | 0 / 30 |
| `large_3z` (preset gains) | 0 / 30 | 0 / 30 | 0 / 30 |
| `small_3z` | 0 / 30 | 0 faults, none finishes in 24 h | 0 / 30 |
| `large_1z` (preset gains) | **24 / 30** guard 1 | **18 / 30** guard 1 | **9 / 30** guard 1 |

**Answer for (b): the owner's kiln model does not fault with the log-derived settings in 90 of 90 firings** (three zones; one zone: 0 of 90). It faults only with the settings stored today; entering (b) removes this case. (c): the two autotune results that stored cleanly (of three seeds; one seed's result was not storable) also give 0 of 178. Limits: (c) was reused from the AT_OWNERKILN3 rows (`at_rows.jsonl`, default test level, nominal bracket, seeds 0 and 2), not re-run; other plants have no (c) row because a simulated autotune takes hours per plant.

Two other healthy-fault classes appeared and are not guard 4: `large_1z` (one zone, 6 h kiln, preset gains without a model) faults on **guard 1** in 51 of 90 firings (all cones), and `ok3_1z` with gains and no model faults on guard 1 in 6 of 30 cone 6 firings. These need their own row in ROADMAP; the same `large_1z` guard 1 pattern is in the INTBAND reviews (30 s pause at 800 C). Not examined further here.

## 4. Fix candidates, measured side by side (cone 6, stored gains, 29 combinations)

| | faults | hours (finished) | cone error |
|---|---|---|---|
| dev | 8 / 29 | 12.6 to 14.9 h and 18.3 to 18.9 h (two modes) | -0.28 ... -0.32 / +0.17 / -0.86 ... -0.95 |
| A: the held, capped stretch target follows a sagging zone down at most 0.2 C/min, never below the cap (`ramp_assist_stretch_target_c`, leaf function, no new stack) | **0 / 29** | 18.3 to 19.1 h (one mode) | -0.27 ... -0.28 / +0.17 / -0.85 ... -0.87 |
| B: the cap margin 2 C -> 4 C (`ramp_assist_stretch_gap_cap_c`) | **0 / 29** | 13.0 to 19.0 h (two modes) | -0.27 ... -0.31 / +0.17 / -0.86 ... -0.93 |

A applied to all 30 cone 6 firings of the width table: 0 faults; cone 10 with stored gains still 30 / 30 (the kiln cannot reach cone 10 at about 1190 C, and the fault there is a different, deterministic stall).

### Real-fault comparison (96 rows: dead, weld, detached, pulled, frozen, tcstep -40 C, weak 0.5, slide; zones 0 and 2; injected at 600 / 1000 / 1100 C; stored gains B and set L; seed 1)

Compared with dev, same row, trip time and peak temperature (`flt_0.csv` dev, `flt_1.csv` A, `flt_2.csv` B):

- **Peak temperature: identical to 1 C everywhere** (the faulted zone never over-fires). The 20 rows that finish without a fault on dev (weld rows and weak at 600 C) are unchanged.
- **A loses 2 detections:** `pulled` at 1000 C zone 2 (stored gains) and `slide` at 1100 C zone 2 end DONE with no trip instead of a guard 4 fault. B loses 2 (weak at 1000 C zone 2, slide at 1100 C zone 2).
- **Both delay detection 5.7 h** (about 20000 s) for 6 stored-gains rows injected at 1100 C on zone 2 (dead 36547 -> 57348 s, detached 36017 -> 56783, pulled 37231 -> 57926, frozen 36509 -> 57196, tcstep 36017 -> 56783, weak 36581 -> 57383): on dev a faulted zone sags the same 3 C and trips guard 4 on exactly the arithmetic that false-trips the healthy kiln; guard 4 by gap alone cannot tell a dead element from a healthy kiln at its power limit in this state.
- **The existing self-check loses a real-fault row under both:** "g4follow small element veto: the run ends in the guard 4 fault dev gives" (A and B), 14 pins move under A (the slow-kiln rows `brtf6slow` +1.1 h, the finish-short, g4follow, weak-element and noct rows), 8 under B (the real-fault row fails in both). Unit tests (`test_ramp_lock_onesided`, `test_sim_firing_eval`) were adapted for A and pass; the fault row is the stop.
- Third design tried and dropped: C, finish short at a guard 4 trip when the zone at its rail shows current and fell at most 4 C (relaxing the climb clause of `g4f_end_ok`): 8 / 29 faults unchanged, the other conditions of that path do not hold in this state.

**Recommendation.** Do not land A or B: they remove the false fault but lose the "small element veto" row (a real fault the owner's rules keep) and delay six more by 5.7 h. Options for the owner: (1) enter the log-derived gains and model (b): 0 of 90, no code change, and the stored gains B stop being used; (2) if the stored gains must stay safe, a fix must separate "at the rail with current, sagging" (healthy power limit) from the dead or small element by current evidence relative to the zone's peers, not by gap; that is a `g4follow` extension (`G4FOLLOW_STUDY.md` rule E) and needs its own package. The unlanded A patch is `data/g4seed/g4seed_fixA_unlanded.patch.txt` (the host tests it changed: `test_ramp_lock_onesided.c`, `test_sim_firing_eval.c`; stack unchanged, leaf function, not target-built because not landed).

## 5. Seeds in the standing check

`g4seed_seedrow_proposed.patch.txt` adds to the `sim_realexec` self-check three rows (stored gains on `ownerkiln3`, cone 6 from 18 C, seeds 2, 3, 5: the three dev faults) asserting finished, no fault, no trip. Cost: three firings of 18 h simulated time, about 15 s each on an idle PC, under the 3 minute budget (the three pass with fix A in the full self-check). On dev these rows fail, so it can only land with a fix; once a fix exists apply it with the fix. The seed list is pinned to the three known faulting seeds plus (optionally) seed 1, which finishes, as the control.

## 6. Not checked

Exact seed set of the review (13 seeds named, the list of 29 is not); one-zone and the presets under the (a) gain sets other than `Ln`; (c) for the small, large and one-zone plants; other brackets (low, high loss); a mains walk (`RX_SUPPLY_AMP`); fixes for `large_1z` guard 1; the target build and the full host suite, because nothing was landed.

## 7. G4SAG: the plateau ending learns the stalled kiln (built 2026-12-28, host simulation, not kiln-verified)

Merged b67fd2c25 first (lost-thermocouple package, `WZR_TCLOST_END`, `alone_*`); the two failing cells fail identically on it (ownerkiln3 stored gains cone 6: 8 of 29; the guard 1 cells unchanged).

### 7.1 Which clause refuses (instrumented trip, seed 2, merged tree)

At the guard 4 trip (zone 2, 1099.7 C): `plateau_trip_ok` yes (rail judged, current proven: seen, sample, on-current age 0 s), `plateau_peers_ok` yes (no peer in ride-through or 150 C away), **`plateau_shape_ok` no**, also with the peers. The zone's 10 minute climbs are +4.40, -0.50, -0.96, -0.92 C, the peers' last two -1.21 and -1.02. Two clauses refuse it: (1) the abrupt-stop clause (4.40 then -0.50 is under a quarter of the climb); (2) the peer path that would excuse it is shut by M1 (none of the zone's four climbs above 2.5 C: the climb of 4.40 C 30 minutes ago, while the kiln was still on its ramp). The other two seeds that fault: 1.51 -> -0.66 (the same stop clause, M1 satisfied but the peers did not share the earlier climb) and 6.85, 0.96, -0.96, -1.15 (last climb under the -1.0 fall limit, M1). Why the third design of section 4 changed nothing: it relaxed the climb clause of `g4f_end_ok`, which is the guard's own earlier finish-short test; the verdict here is made later, in `finish_short_plateau_end`, and that refuses on the shape.

### 7.2 The extension (`plateau_shape_ok_limits`, `profile_executor_plateau.h`; the guard is untouched, the relays open at the same second)

New clause, after the existing ones refused and only with peers: **the kiln has stalled as a whole.** All of: (a peer that still climbs is already refused by the "not worse than the peers by 0.25" bound, so no separate peer bound is kept); the zone's last two climbs are both negative (a sag), neither is under -3.0 C, each is within [peers - 0.25, peers + 1.0]; and the zone's own three newest windows are at most +1.0 C (it stopped climbing at least 20 minutes ago; only the oldest window may be a climb). Heating proven, 600 C and history full stay required. The executor's current evidence stays as before (rail judged, current in the zone's own windows, peers not in ride-through and not 150 C away). The own-window bound is 1.25 C (`PLATEAU_STALL_OWN_MAX_C`; after INTBAND seed 3 had a window of 1.01). A second change, a one-zone fall limit of -2.5 C, was built and then DROPPED after the INTBAND merge (section 8.1). The existing C10G4 unit pins (a sudden loss on a climbing kiln, a stop that peers do not share, flat peers) stay refused and pass unchanged; an earlier, looser version of the clause broke four of them and was tightened to the form above.

### 7.3 Result

| cell | before | after |
|---|---|---|
| `ok3_3z` stored gains, cone 6, 29 combinations (section 1) | 8 / 29 guard 4 faults | **0 / 29**, finished short, cone -0.28 ... -0.33 / +0.16 / -0.86 ... -0.95 (the same endings the non-faulting seeds always had); 12.5 to 14.9 h and 18.3 to 18.9 h |
| same, 30 firings of section 3 | 12 / 30 | **0 / 30** |
| `ok3_1z` gains, no model (`Ln`), cone 6 | 6 / 30 guard 1 faults | **0 / 30**, the six end -0.29 and -0.31 cone, 15.5 and 15.8 h |
| `ok3_3z` stored gains, cone 10 | 30 / 30 guard 4 | **unchanged 30 / 30**: all three zones fall 3.8 to 4.9 C per 10 min at the rail (steeper than the -3 floor); a common fall that big is not a plateau; open |
| `large_1z` preset gains, no model, cones 04, 6, 10 | 51 / 90 guard 1 | **unchanged**: see 7.4 |
| every other healthy cell of section 3 | 0 faults | 0 faults |

Real faults (gate): the 96 three-zone rows of section 4 plus 96 one-zone rows (`ok3_1z`, gains `L_oz` and `Ln_oz`, with and without a current sensor; dead, weld, detached, pulled, frozen, tcstep -40 C, weak 0.5, slide; injected at 600, 1000, 1100 C on zone 0): **all 192 rows end the same as on the merged tree without the change: same guard, trip second within 60 s (`data/g4seed/fltall_*.csv`)**; no detection moved, no peak moved. Self-check: all passed, 0 failed, no pin moved; three new rows (stored gains, cone 6, seeds 2, 3, 5) finish with no trip, about 15 s each.

### 7.4 Guard 1 on one-zone kilns

The one-zone fall limit of -2.5 C is no longer in the code (section 8.1). `ok3_1z` no-model cells are identical with and without it on the INTBAND tree.

- `large_1z` (51 of 90): **no rule found, nothing changed.** At the trip (cone 04, 649 C) the guard window rose 3.0 C in 10 min against 5.0 needed, while the plateau history of 5 minute means still climbs 11.4 C per 10 min (13.9, 12.9, 7.9, 11.4): a healthy 6 h kiln that is still on its ramp, with preset gains and no model. The plateau shape refuses it correctly (still climbing, 600 C or more). The trip is the guard's window disagreeing with the history, not a plateau; extending the ending to it would excuse a zone that is climbing, which is not the principle. It needs its own study of guard 1's window on a slow kiln with no model (ROADMAP ONEZONE-LARGE-G1).

### 7.5 Tests and checks

Unit tests `test_plateau_shape.c` (`test_shape_stalled_kiln`: accepts, and one refusal per clause). Negtest: all mutations of the stalled clause CAUGHT (see 8.4 for the final set). Executor stack and DRAM: see 8.4.

## 8. After the INTBAND merge, and PLATEAU-KNIFE (2026-12-28, host simulation, not kiln-verified)

### 8.1 What of section 7 is still needed (merged 048c73d11, then 416efa72a)

| cell | INTBAND tree, no G4SAG | with stalled clause |
|---|---|---|
| `ok3_3z` stored gains, cone 6, 10 seeds | 6 / 10 guard 4 | 0 / 10 |
| same, 29 combinations | 11 / 29 (dev: 8 / 29) | 0 / 29 |
| `ok3_1z` B, Ln, L; cones 04, 6, 10 | 0 faults | identical, 0 faults |
| 192 real-fault rows | - | 0 differences |

The stalled-kiln clause is still needed (INTBAND made the stored-gains faults worse). The one-zone fall limit does nothing any more and was dropped; the ONEZONE-G1 pin (a fall of 1.2 C per 10 min is a fault) is back to its original 2.2 / 2.0 / 1.9 / -1.2 form. `ok3_3z` Kp 0.02 Ti 300 (guard 4 at 9.8 h, about -5 cones) is also fixed by the stalled clause, not by section 8.2. Cone 10 with stored gains: still 10 / 10 guard 4 (G4SAG-C10).

### 8.2 PLATEAU-KNIFE: mechanism and rule

`own2_1z`, cone 6, undisturbed: guard 1 trips at 36475 s at 1103 C (setpoint 1112.8, arrival-wait dwell). The kiln climbs 0.2 to 0.26 C/min at duty 0.9. The plateau shape accepts a slow climb by design, so the firing ended finished short at -7.26 cones.

Rule (`plateau_goes_on`, `profile_executor_plateau.h`; call in `finish_short_plateau_end`, same deferral as PAUSELIM and LEADBACK: guard cleared, the firing goes on). It runs with any number of zones (the first text of this section said "not for a zone with peers"; the code never had that condition, review M2, corrected in section 9). The smaller of the last two 10-minute climbs must be positive, and `(peak - measured) / (that climb rate)` must be at most `PLATEAU_GOON_NEED_MAX_S`. A stopped zone (last climb 0 or negative) still ends finished short.

**The allowance of 12 h (`PLATEAU_GOON_NEED_MAX_S`) is justified by measurement together with the heat-work stop of section 9.1, not alone.** 100 h broke the LEADBACK unit fixtures (creeping 1 to 2 C per 10 min with a peak; they need 15 to 28 h). The knife kiln needs about 8.7 h at the trip. The review's table (71 healthy one-zone rows with a deferral, one 48 h run per row, limit applied afterwards): with the heat-work stop 4 h rescues 1 row, 8 h loses the knife kiln, **12 h rescues 16 of 33 and over-fires none (longest extra time 6.7 h)**, 24 h rescues 21 (8.0 h), 48 h rescues 26 (9.7 h); without the stop 12 h over-fires 9 rows up to +1.35. 12 h keeps the knife kiln with margin (8.7 h needed); the 10 rows that only 48 h would rescue cost up to 3.0 h more firing time (9.7 h against 6.7 h longest extra time), and a longer wait for a kiln that creeps is the weaker bet.

### 8.3 Result

- Knife rows: `own2_1z` default gains undisturbed, glitch, open: -7.26 / -6.98 -> +0.12 (14.4 h); starts at 600 and 1000 C: -6.94, -7.53 -> +0.12; `ok3_1z` pause 30 s at 800 C -7.04 -> +0.11; `own2_1z` Kp 0.02 Ti 300 rows -0.1 ... -0.46 -> +0.12.
- 401-row matrix: 41 healthy rows changed, all better, none worse; 2 fault rows removed.
- 192 real-fault rows: 2 differences, both one-zone frozen at 1100 C (with and without a current sensor): finished short at 34426 s before; now a guard 8 FAULT at 35027 s. A real fault, found 601 s later than the wrongly-excused ending; no real fault is lost or delayed.
- Self-check: two onezone1a veto rows (J7 borrowed, J7 outside the chamber) moved from 46215 s to 51621 s (12.84 h to 14.34 h, still finished short, reason 6, no fault), re-pinned with the cause named. Three seed rows from G4SAG pass.
- Open: `large_1z` 51 / 90 guard 1 (not a plateau), cone 10 stored gains 10 / 10, one-zone kilns without any current sensor.

### 8.4 Tests

`test_plateau_shape.c`: `test_goes_on` and seed 3 pins. `test_profile_executor_prestart.c`: PLATEAU-KNIFE block (climbing: not ended, trip cleared, deferred; stopped: ends). Negtest: stalled-clause and goes-on mutations all CAUGHT (10 + 3 mutations); one MISSED, `c10 > 0` changed to `c10 >= 0`, is equivalent (division by zero gives +inf, still refused). Self-check all passed, 0 failed.

## 9. G4SAG-R1: the review of G4SAG and PLATEAU-KNIFE (2026-12-28, host simulation, not kiln-verified)

Review 1 found two HIGH findings in the deferral of section 8 (H1 it over-fires healthy kilns, H2 a disturbance during the deferral turns "finished short" into a fault) and eight MEDIUM and four LOW ones. Everything below is simulation (`sim_realexec`, the real executor on the plant models). Base: the package of section 8 (0cc82be3f, "package"); "before" is 416efa72a (without G4SAG); "now" is this package.

### 9.1 H1, H2, M1: the review prototype
- **H1 heat-work stop.** When the rule would go on, the firing ends instead (finished short, reason 7, `WZR_HEATWORK_END`) if the zone already has the cone's heat work (`exec_stall_heat_work`, `HOLD_HEAT_FRAC` 0.98 of the goal), or if a driving peer is already `LB_OVER_CONE` (0.30 cone) over. Healthy one-zone rows, cone 6 (review: package +0.39 to +1.35 on the neighbours): own2_1z at 0.98 / 0.96 power +0.04 / -0.06, mass x1.5 -0.06 / -0.07 / -0.23, mass x2 -0.04 / -0.01 / -0.62 (power 1.00 / 0.98 / 0.96), ok3_1z mass x1.5 -0.06 to -0.05, mass x2 +0.03 to +0.07; the knife kiln (own2_1z 1.00) +0.12 at 13.17 h.
- **H2 the verdict is remembered.** On "go on" the zone is put into `lb_verdict_mask` (the LEADBACK mechanism), so a later trip is judged as a finished-short ending only when its evidence of a real fault still holds. Real faults during the deferral stay faults: see 9.4.
- **M1.** `finish_short_g1_end` (a one-zone kiln with a separate safety thermocouple) asks the same rule (`plateau_goes_on_now`): -6.88 / -7.32 / -2.42 / -5.37 became -0.02 / -0.06 / -0.80 / -4.32 in the review; the `onezone1a` self-check rows are re-pinned (9.6).
- Matrix, 66 healthy one-zone rows (own2_1z and ok3_1z, cones 04 / 6 / 10, power 1.00 to 0.50, mass x1.5 / x2): 0 over-fired beyond +0.35 (largest +0.12), 0 faults, 29 rows with a deferral. Rerun on the final build: identical to the build before the last commit.

### 9.2 M3: two forms of "accept the G4SAG verdict"
Cone 6, `ok3_3z` with the stored gains, noise seeds 1 to 10, no fault injected. Form A (what the code does): the accepted verdict goes through LEADBACK, which defers it while a zone still climbs. Form B: the accepted verdict ends the firing at once (the relays open at the trip second).

| seeds | form A | form B |
|---|---|---|
| 1, 4 to 10 (no early trip) | 18.88 h, cones -0.28 / +0.17 / -0.86 | identical |
| 2 | 12.7 h, finished short, -0.33 / +0.16 / -0.94 | 9.49 h, finished short, -5.70 / -5.38 / -6.16 |
| 3 | 12.7 h, finished short, -0.33 / +0.16 / -0.94 | 9.57 h, finished short, -5.42 / -5.08 / -5.89 |

Form A brings the cones closer to the goal (about -0.3 against -5.5 for the two seeds that trip early), so it stays. In either form a stuck zone must not be deferred: `plateau_reading_stuck` (`profile_executor_plateau.h`) calls a reading stuck when all four 10-minute climbs of the zone are within 0.3 C (`PLATEAU_STUCK_FLAT_C`) and another zone moved 1.0 C or more in one of its last climbs (`PLATEAU_STUCK_PEER_MOVE_C`). The check sits in `finish_short_plateau_end` before the deferral and ends it with the fault as before. Limit: a stuck reading on a kiln whose other zones do not move, and a stuck reading with a flat window shorter than the history, are still deferred (the duty-based form, "flat while its own duty moves", is not built).

### 9.3 M4: fault rows on seeds 2 and 3 (and 1, 4)
144 rows on `ok3_3z`, stored gains, cone 6, injected 300 to 1000 s before the healthy trip (33300 to 34000 s) on seeds 2 and 3 (seeds 1 and 4 at 33800 s): slide 0.05 / 0.1 / 0.2 C/min on each zone, noisy stuck reading on each zone, element at 0.3 / 0.5 power, dead element, frozen and detached thermocouple. Before = dev (without G4SAG): every row ends in the healthy guard 4 trip at 9.49 to 9.57 h, about -5.5 cones. The merge base before R1 (ec45fab84, the package plus the dev tip fffc7f511) against now: 124 of 144 rows identical (outcome and end second within 60 s); the other 20 are stuck-reading rows (nstuck, seeds 1 to 4) that the package ended finished short with no fault and that are a fault again (guard 4, or guard 1 once; 9.5 to 25.2 h). On the early-trip seeds a stuck zone is found at 16.3 h, 6.8 h later than dev's trip at 9.49 h, because the zone inherits the remembered verdict of the zone that tripped first and its flat window is shorter than the 45 minute history; the deferral is not asked for it, which is the ruling.

| type (144 rows) | fault now | finished short now |
|---|---|---|
| slide (54) | 28 guard 4 | 26 |
| stuck noisy reading (30) | 28 (27 guard 4, 1 guard 1) | 2 (zone 2 injected at 34000 s, 300 s before the healthy trip: 10.5 h / 10.1 h, -4.2 to -4.7 cones) |
| weak element 0.3 / 0.5 (24) | 7 | 17 (9.5 to 10.5 h; the element fails about 170 s before the trip, so it is the G4SAG case: a stalled kiln) |
| dead (12) | 10 (5 guard 1, 5 guard 4) | 2 (zone 1 injected at 34300 / 34290 s, after the kiln's own trip: 9.66 h) |
| frozen (12), detached (12) | 24 (frozen: guard 8; detached: guard 4 or 1) | 0 |

Slide 0.05 / 0.1 in zone 1 finishes with the middle zone at +0.67 to +0.78 (healthy +0.16): the deferred zone 1 reads low and over-fires (review M3, known; also on seeds 1 and 4 before this package). Gate: the 192 real-fault rows of section 7 (96 three-zone, 96 one-zone, with and without current sensor) run on the merge base and on now: all 192 end with the same outcome and guard within 60 s. The older table `data/g4seed/fltall_*.csv` (made before the dev tip merge) differs in 91 rows because of other work merged since (mostly one-zone faults found earlier; a few welded-relay rows now finish short instead of faulting guard 3, from the INTBAND and ONEZONE work, not from R1); it is not the baseline of this package. The 144 new rows lose no fault against the merge base; 20 stuck-reading rows gain one.

### 9.4 H2 rows: a disturbance during the deferral
`ok3_1z` at 95 percent power (deferral from 44074 s) and `own2_1z` at 96 percent. A drop of the element power for 10 minutes (`RX_PWRDROP_*`), starting at 250 s steps:
- 17 starts of a 15 percent drop between 42500 and 46500 s: 4 finish short (reason 6, no fault, at 44074 / 44975 / 45876 / 46777 s), 13 end in a guard 1 or guard 4 fault within about 15 minutes. A fall steeper than -1.5 C per 10 minutes is refused by `leadback_reading_ok`, and an element that lost 15 percent cannot be told from a mains drop of 15 percent. The review's row (finished short with the prototype) is among the starts that finish short.
- Milder drops at 4 starts (43500 to 45000 s): 3 and 5 percent finish short at all 4, 8 and 10 and 15 percent at 2 of 4.
- A door open 30 minutes (lid 0.2, `RX_LID_*`), 13 starts between 44500 and 47500 s: 5 finish short, 8 fault.
Pinned rows (self-check): mains -5 % at 44000 s ends finished short at 44975 s; mains -15 % at 44500 s at 44975 s; the door at 45500 s at 45970 s; none faults.

### 9.5 M2: three zones
The rule runs with several zones (section 8.2 corrected). Rows on the owner kiln as three zones, `ok3n_3z` (Ln gains, no model), cone 6, seed 1: every element at 95 / 92 / 90 percent (21.5 h finished, cones -0.25 / +0.21 / -0.77; then -1.2 / -0.7 / -1.7; -2.5 / -1.9 / -2.9, reason 6), one zone weak at 95 / 90 / 85 percent (top zone: finished, -0.27 / +0.18 / -1.00 at 17.4 h; at 85 percent a guard 4 FAULT at 12.4 h, -6.4 cones, the same on the package and before). A slide with the stored gains and a calibration offset of -8 C (seed 2, zone 0, 0.2 C/min): finished short at 11.08 h, -1.70 / -1.18 / -2.29 (package 11.25 h). All identical to the package and to before except the last (11.08 h against 11.25 h): the deferral never fired in these rows because the zones have peers and the heat-work stop or the climb test ends it first. Unit tests (`test_g4sag_r1` in `test_profile_executor_prestart.c`) run three zones through the executor: one weak zone without a model deferred and ended by heat work; every zone weak; a slide.

### 9.6 Self-check re-pins (`sim_realexec`, `onezone1a`)
12 checks changed, all from M1 (the one-zone end with a separate safety thermocouple now runs the rule): the weak kiln ends finished short (reason 5) at 51621 s instead of 46215 s (cone -0.41), with offset -8 C at 50070 s (cone -0.70) instead of 44664 s, with offset +20 C by heat work (reason 7) at 47420 s (cone -1.28) instead of 45618 s; four rows (an element dead 30 s before the trip with no current sensor, an element dead 9 s or 10 s before it, K4 open 5 s before it) changed from the documented residual "finishes short at 46215 s" to a guard 4 FAULT at 46818 to 46842 s: a dead element is found 10 minutes later instead of being excused. They are re-pinned with the cone and the reason. Harness note (corrected in section 10): the order dependence was the test plant, not the firmware.

### 9.7 M6: finish time, cost, notice (not kiln-verified, host and page tests)
While the shape rule or LEADBACK defers, the finish time uses the measured climb rate up to the peak and the plan for the rest (`profile_plan_remaining_slow`; the rate is the smaller of the zone's last two 10-minute climbs, at least 0.5 C/h): the page and the LCD show the same figure (one function, `dashboard_plan_exec_fields`); the dashboard says "about" in front of it and shows the line about being close to the power limit with a plain reason ("A zone still heats, slowly, toward the peak"); the start of the deferral writes the event `LEADBACK_DEFER` with the note "creep zN". The cost estimate does not exist in the firmware yet (ROADMAP COST) and must take its time and energy from the same function.

### 9.8 L1 to L4
L1 the shape rule reads the calibrated reading (`zones_config_apply_cal`), not the raw guard reading. L2 the peak is the highest ramp target from the current segment onward (`exec_plateau_peak_c`), not of the whole program. L3 a sag counts only when it exceeds the zone's noise (`PLATEAU_STALL_SAG_MIN_C` 0.2 C), so a flat noisy reading no longer passes as a stall by chance. L4 stray braces removed, the test comment names `PLATEAU_GOON_NEED_MAX_S`, SAFETY_CASE.md and KNOWN_ISSUES.md mention the change.

### 9.9 Not done / known (KNOWN_ISSUES, ROADMAP)
M5 (the 1.25 bound is fitted to one row: `ok3_3z` stored gains at 92 / 90 / 88 percent power still faults, cone 10 faults) is recorded in the ROADMAP row G4SAG-C10. M7 (reboot during the deferral) and M8 (a thermocouple drifting low on a one-zone kiln without safety thermocouple, +0.40 to +1.43 at 0.05 C/min) are one line each in KNOWN_ISSUES.

## 10. G4SAG-R2: order dependence, sag during the put-off end, LCD "about" (2026-12-29, host simulation, not kiln-verified)
Base: 9fea155f9 merged with 23c4f5397 (G1FRAME, executor task function).

### 10.1 Order dependent rows: a test-plant defect, no firmware state
Method: the whole `.data`/`.bss` image at the start of the tick loop of a fresh process against the same moment of the second firing (map file for the names), then a bisect that restored address ranges from a pre-firing snapshot. The one-zone rows that faulted after an earlier firing were repaired by restoring only `s_j7_provider` (`thermo_channel_read.c`, a process-wide pointer). The harness set it for a three-zone firing and never cleared it, so a one-zone firing after it had a "safety thermocouple" (the stand-in read 0 C) that testified against the zone, the plateau end refused and the deferral faulted. On the kiln the pointer is set once at boot and the one-zone kiln either has the safety thermocouple or not; nothing to fix. Fixed in `rx_fire` (provider and `g_stub_peer_protocol` set or cleared per firing).
Field comparison of the executor (`s_exec`, 31176 B): the only differences at the start were the relay hold times of the on/off trigger (65536 s fresh, 0 s second: the relay-off tracker kept stamps of the old clock, which the harness had just set back; on the kiln the tracker holds the real time since the relay was last on, correct), counters and a run id. The harness now resets the tracker with the clock. Guard, plateau history, lead, `j7w` and the heat work state were identical. User-visible effect: none on the kiln; in the harness a second one-zone firing ended in a fault 12 to 19 h of kiln time earlier than the fresh one.
The child process is gone. The G4SAG-R1 rows run last in the self-check (after every other firing). New general check `rx_sc_order`: 8 pairs (three zones finished, faulted, stopped, finished short, then the one-zone row; one zone finished short, faulted, stopped, then the three-zone row; the three-zone row twice); the fresh reference of each target comes from a child process; end second (0.5 s), finished, faulted, reason, trips and the three cones (0.005) must be equal. The "stopped" firing uses the new harness switch `RX_STOP_AT_S` (the real `profile_executor_halt`).

### 10.2 H2: a sag after the zone qualified (`defer_sag_verdict`, `profile_executor_relay_io.c`)
Rule, one-zone kilns (no driving peer) whose zone is in `lb_verdict_mask`: when the plateau shape refuses a trip, the fall of the last 10 minutes against the natural cooling rate at that temperature (`exec_zone_natural_cool_rate`, 2.8 C/min at 1150 C here) decides. Ratio at most 0.42: finished short. At least 0.50: fault, as before. In between: the trip is cleared, the heat stays on, and if the previous 10 minutes fell as much it is a fault. Always a fault: a reading that fell at once (`LB_DROP_C` on top of the fall rate times 7.5 min), a frozen reading (300 s), no element current where a sensor was seen. The safety thermocouple test further down is unchanged. With peers the old peer-relative test stands (pinned by the LEADBACK unit test).
Measured ratios: healthy mains -10/-15/-20 % and door 0.08 to 0.33; half-dead element 0.51 to 0.66 (then 0.82); weak 0.6 to 0.8 of power 0.23 to 0.52; dead element 1.08 to 1.95; slipped thermocouple 8.3; slides of 0.3, 0.6, 1.0, 2.0 C/min 0.06, 0.11, 0.2, 0.4 to 0.7.
Rows (`ok3_1z` 0.95 and `own2_1z` 0.96, `docs/sim/data/g4seed/`-style sweep, scratch `C:\wt\g4sagr2_s\w`): 130 healthy rows (mains -10, -15, -20 % for 10 and 60 min at the 17 start times 42500 to 46500 s; door 10 and 30 min at the 13 start times 44500 to 47500 s; two undisturbed). Before: 93 faults. Now: **16 faults, 0 over-fire (largest cone -0.77), 113 finish short, one by heat work**. The 16 are all rows where the disturbance reaches the FIRST end decision (mains -15 and -20 % from 42500 s, -20 % from 43500 s, 43250 s for -10 to -20 %, door 30 and 10 min from 45000 and 45250 s): the zone has not qualified yet, so there is no verdict. Extending the rule to such a zone (tried: proven climb instead of verdict) broke 14 unit pins (a sliding thermocouple with flat or climbing peers) and was dropped. Open.
Real faults, same states (96 rows: dead, half-dead 50 %, pulled, slipped -40 C, sliding 0.3 C/min, frozen; with and without current sensor; injected 44100 to 46600 s; dead and half-dead also with a simultaneous 15 % drop): **90 rows identical to before (same guard, same second; half-dead found at the same second, 657 s after the injection)**. Lost: the sliding thermocouple at 0.3 C/min (6 rows, with and without sensor): guard 1 fault before, finished short now. Extra rows: slides of 0.6 and 1.0 C/min also finish short, 2.0 C/min still faults (guard 1 or 4, within 15 min). A slide this slow cannot be told from a mains drop on a one-zone kiln without a safety thermocouple (with one the existing testimony test faults it); the heat is off in the ending. Decision for the owner. Half-dead at 0.6 to 0.8 of power finishes short (a weak kiln).
Heat off in every ending: all rows end DONE or FAULTED (relays forced off).
Pinned in the self-check (`g4sag-r1` rows): mains -20 % 60 min, mains -10 % 10 min, door 30 min at 45750 s (all finished short, reason 6) and three real faults (half-dead, dead with sensor, slipped) at their old seconds. Gate rows moved by the merge: the three-zone slide row (stored gains, offset -8 C) - see 10.4.

### 10.3 LCD finish time
`ui_page_home_progress_text_about` (the old function calls it with false): "1 h 30 min elapsed, about 4 h 8 min left, done 4:53 AM" while `defer_slow` is set (the page's `deferred_about`); one line of the 464 px row, no scrolling (picture from `tools/ui_preview`, scenario `deferred_creep`; the preview stand-in now reads `run.deferred`). Unit test in `test_ui_page_home_graph.c`.

### 10.4 The three-zone slide row (answer to the question left open in 10.2)
Row: three zones, stored gains, calibration offset -8 C, the thermocouple of one zone slides. Head without 5fb529821 finished short at 39889 s; 23c4f5397, head, and head with the guard before G1FRAME end in guard 4 at 38143 s. Cause: the row has an 8 C calibration offset and guard 1's relief was wrongly denied in it before 5fb529821 (the relief compares in the raw frame). Right: the thermocouple really slides, so the fault is the correct ending and is what dev does without G4SAG. The same row without the slide does not fault.

### 10.5 G4SAG round 3: review 2 (host simulation, not kiln-verified)
Review 2 patch (applied unchanged): M1 (the allowed fall under the newest 5 minute mean is never less than 0.42 x natural rate x 7.5 min: a healthy one-zone kiln that had qualified faulted on a -20 % mains dip 285 to 330 s after the deferral; 7 rows now finish short), M2 (a hotter peer that ends the firing gives `overfire_end`, the heat-work text no longer claims the creep stopped), M3 (no heat-work figure: no deferral, the old ending), L1 (test plant: the return of the mains no longer cancelled before the deferral), L3 (6 unit cases of the limits 0.42 / 0.50), L5 (comment). L4: `plateau_end` also names low mains and an open door or lid, `j7_end` also a thermocouple that reads low.
M6 (fact): the hole before qualification is wider than the 16 of 130 rows of 10.2: one dip, plant repaired, starts 20000 to 42000 s, 32 rows: 9 fault (mains -15 % for 30 min at 30000, 36000, 41500 s on `ok3_1z`; 36000, 39000, 40000, 41500 s on `own2_1z`, the last by guard 4; mains -10 % for 10 min at 41500 s in both). ROADMAP G4SAG-PREQUAL.
M5 (accepted): the limits depend on the stored heating model (KNOWN_ISSUES).

### 10.6 M4: no put-off ending after a sudden fall that did not come back (`dropmark`, `profile_executor_ridethru.c`)
Rule (ruling of the coordinator): a zone whose raw reading (the one the guards see, every executor tick) falls 10 C or more below its trailing level and does not come back to within 5 C of the old level within 5 minutes is marked for the rest of the run. A marked zone gets the old ending instead of a deferral: no knife put-off (`plateau_goes_on_now` ends as before) and no sag put-off or sag end (`defer_sag_verdict` returns the fault). Nothing else reads the mark: no fault, no stop, no duty change; one log line when the mark is set. Reset at run start (`ridethru_zone_reset`) and at the end of the run; not reset by a plan edit (a slipped thermocouple stays slipped).
Choices: the trailing level is an exponential mean of 20 s, so a step of one tick shows at full size while noise of 5 to 8 C, a heater-switch step and a slow fall do not; a pause, a dropout, a held reading and a ride-through zone take the level again (no mark from the cooling in a pause or from a lost reading). On a ramp the reading climbs 20 C in 5 minutes and passes the old level by itself, so the old level moves on at the climb it had (mean of 2 minutes); the level is corrected for the lag of the mean. When the climb has stopped since the fall (a ramp that ended during it) the mark is not set: the reading must have climbed at least 0.75 of the old climb from 2 minutes after the fall to the decision. Without the moving level, slips of 10 to 20 C on a ramp were not marked; without the climb test a spike at the end of a ramp was marked.
Unit tests (`test_profile_executor_prestart`, 16 cases): steps of 14, 10 and 9 C, a 30 C fall that comes back or only half back, noise of 8 C, a 30 s dropout, a slow fall for 2 h, a pause, steps and spikes on a ramp, the two put-off endings, the reset. 11 mutations of the rule caught by them with `tools/negtest.ps1`.
Rows (`ok3_1z`, `large_1z`, one zone, no safety thermocouple, the reading steps down at 700 C and stays; true cone at the end, host simulation, three builds: 23c4f5397 / 58e46b4c9 / this):

| row | 23c4f5397 | 58e46b4c9 | now |
|---|---|---|---|
| ok3_1z, -10 C | +0.42 | +0.68 | +0.42 |
| ok3_1z, -14 C | +0.71 | +0.95 | +0.71 |
| ok3_1z, -20 C | +0.41 | +1.36 | +0.41 |
| ok3_1z, -28 C | +0.74 | +1.79 | +0.74 |
| ok3_1z, -34 C | +0.71 | +2.25 | +0.71 |
| large_1z, -10 C | -6.50 | +0.71 | -6.50 |
| large_1z, -14 C | -1.13 | +1.01 | -1.13 |
| large_1z, -20 C | -49.83 | -49.83 | -49.83 |
| large_1z, -28 C | -49.83 | -49.83 | -49.83 |
| large_1z, -34 C | -51.47 | -51.47 | -51.47 |

`large_1z` -20 C and more end in guard 4 or 1 in all three builds (-49.83 and -51.47); slips of 1050 C and three-zone rows are unchanged in all three.
Healthy rows (`ok3_1z`, `large_1z`, `own3z`: plain, noise 1.5 and 3 C, 5 to 8 C noise above 940 C, 30 s dropouts every 15 min, dips of -8 C for 120 s and -40 C for 5 s, a lid, mains -15 % for 30 min): identical to 58e46b4c9 except the mains rows (the repaired test plant, M1/L1) and one row: `large_1z` with a dip of -20 C for 60 s every 15 min ends -1.50 (the ending of 23c4f5397; 58e46b4c9: -0.50, no fault in either). Cause (traced): one of the dips falls at the end of a ramp into a hold at 320 C, the reading stays flat while the old level moves on, the decision sees a climb of the pulsing heater over the 3 minutes and marks the zone. That is the one place where the rule cannot separate a repeated momentary dip from a slip; the consequence is the old ending (finished short), never a fault. `ok3_1z` and `own3z` with the same dips are unchanged. 12 fault rows at 43950 s (dead, half-dead, pulled, detached, frozen, steps of 10, 25 and 40 C, slides of 0.3 and 1 C/min, stuck, weld), 8 healthy disturbances after the deferral and the M1 grid (+270 to +330 s, 11 rows): same endings as 58e46b4c9 with the review 2 patch; the 7 rows that faulted finish short; the 4 three-zone rows end at the cone (the test plant repair).

### 10.7 G4SAG-PREQUAL: a disturbance before the zone first qualifies (host simulation, not kiln-verified)
Rows: `ok3_1z` 0.95 and `own2_1z` 0.96 (gains `L_oz`), a dip of mains -15 % for 30 min or -10 % for 10 min at 13 starts from 20000 to 42000 s: 52 rows on d8c606890. 13 fault (guard 1 except `own2_1z` -15 % at 41500 s, guard 4): -15 %/30 min at 30000, 32000, 34000, 36000, 41500 s (`ok3_1z`) and 34000, 36000, 38000, 39000, 40000, 41500 s (`own2_1z`); -10 %/10 min at 41500 s in both. The 9 rows of review 2 are among them. State in the 60 minutes before the dip (every row): duty 1.00 (0.95 to 1.00), the setpoint 25 to 28 C above the reading (ramp lock), climb 0.2 to 0.9 C/min (0.2 at 41500 s, 0.9 at 30000 s), natural rate 2.2 to 2.35 C/min at 1060 to 1160 C (model tau 28806 s), distance to the plan peak 60 to 160 C. The trip comes 774 to 1175 s after the dip begins, with the zone 0 to 6 C under its pre-dip reading (fall of the last 5 minutes 0.0 to 0.21 of the natural rate). The trip is refused because `defer_sag_verdict` needs a remembered verdict, and the guard 1 window clause of `plateau_trip_ok` needs a window that did not fall.
Real faults at the same 13 starts, both plants, 9 injections (dead and half-dead 50 % with and without current sensor, thermocouple step -20 and -34 C, frozen, pulled, welded relay): 234 rows, every one ends in a fault except the weld (heats on, finishes). Fall of the newest 5 minutes against the natural rate at the trip (starts from 30000 s): **mains dips -0.21 to +0.19 (31 rows), half-dead element 0.63 to 1.04 (20), dead element 1.51 to 2.24 (20)**. Threshold 0.42 (the existing SAG_HEALTHY_FRAC): margin 0.21 to the dips and 0.21 to the half-dead. The 10 minute climb the sag rule uses is not enough: it is built from 5 minute means that are up to 10 minutes old at the trip, so a half-dead element shows a dip-sized fall there (ratio 0.14 to 0.56 in 8 rows). The slips (-20, -34 C) and the pulled thermocouple are marked by `dropmark` (10.6) before the trip, the frozen reading by the 300 s window.
Built (`defer_sag_unqualified_ok`, `defer_sag_fast_fall`, `SAG_PREQ_MIN_FALL_C` in `profile_executor_relay_io.c`): a zone without a verdict is judged by the sag rules of 10.2 when it is the only driving zone of a one-zone kiln, heating was proven once, its two oldest 10 minute climbs (30 to 40 and 20 to 30 minutes back) are positive and under 1 C/min, the fall of the newest minutes (open 5 minute bucket against the last closed one) is under 0.42 of the natural rate, and its newest 10 minute climb is at least 1.5 C below zero. Everything else of `defer_sag_verdict` is unchanged (current, frozen, dropmark, fell-at-once, 0.42 / 0.50).
Rows: dips 52: 13 fault before, **4 after** (9 finish short: -0.6 to -9 cone under, heat off); real faults 234: **0 rows changed** (same guard, same second); no row over-fires. Of the 9 rows of review 2: 5 fixed; open: `ok3_1z` -15 % at 30000 and 41500 s, -10 % at 41500 s, `own2_1z` -15 % at 40000 s (all with a newest 10 minute fall under 1.5 C).
Variant without the 1.5 C floor (not built): 12 of the 13 dip faults end finished short, the 234 real-fault rows unchanged, but two ONEZONE-G1 pins fail (`test_profile_executor_prestart.c` 3048 and 3360: a one-zone kiln whose zone falls 1.2 C in 10 minutes after a climb is a fault). A mains dip that small and a thermocouple sliding at 0.12 C/min look the same on a one-zone kiln without a safety thermocouple; keeping those a fault leaves the 4 rows open, ending them finished short is a decision for the owner (the same one as 10.2 took for slides of 0.3 C/min after the first verdict). The one row left by both variants (`ok3_1z` -15 % at 41500 s) is the guard 1 window clause.
Review (host simulation, 636 rows with an injected fault on 7 one-zone plants, stored model right, 2.5 times too fast, 2.5 times too slow, none): the 234 rows above had no slide and no slip under 20 C, and only a right model. 59 rows changed their name from fault to finished short, always at the same second. Dead (2 rows) and half-dead (14 rows) elements among them needed a stored model that is too fast for the kiln, or 2.5 times the normal load. Closed: the limit uses the slower of the stored model's and the no-model default's natural rate; one half-dead case is left (2.5 times the load, 45000 s, with and without current sensor). The 9 dips stay fixed; one harder dip (`ok3_1z` -20 % for 30 min at 36000 s) is a fault again. Left as they are: thermocouple slides of 1 C/min (sometimes 2) and slips of 8 C. Also closed: after a pause the new ending was put off for one more guard window (901 s of heat) and then became a fault; it now ends at once.
Finished short here means 2 to 9 cone under for a 30 minute dip hours before the top: the same ending the qualified zone already has, not a fault, but a restart of the dip handling (wait for the mains) would do better than ending.
Unit tests: 11 cases in `test_g4sag_r1` (a dip ends short; hard climb, no climb 20 to 30 minutes back, heating never proven, newest-minutes fall 1.2 C/min, current gone, three zones, 9.5 C under the mean, slow fall of 1.2 C per 10 minutes all stay faults; a remembered verdict skips the newest-minutes test).

### 10.8 G4SAG-WAIT: open door, heater step and mains dip put off the end, a slip keeps its mark (host simulation, not kiln-verified)
Built on 10.6 (`dropmark`, d8c606890) and 10.7. (a) `dropmark_withdraw_tick` (`profile_executor_ridethru.c`) withdraws the mark of a sudden fall when the reading comes back: a jump back (the 20 s mean is 0.6 of the fall, at least 5 C, below the reading) up to 60 minutes after the mark, or a return to within 5 C of the old level that moved on at its climb, up to 20 minutes after the mark. A slipped thermocouple stays parallel under the old level and keeps its mark. (b) `sagw_hold` (`profile_executor_relay_io.c`) puts the finished-short ending of a one-zone kiln near its ceiling off while the newest minutes fall under 0.20 of the natural cooling (a mains dip or an open door, not a sliding thermocouple), at most 3600 s in all per run; no wait for a marked zone, a zone that has the heat work of its cone, or a gap of 1790 s since the last judgement (then a new wait; the minutes used stay used and the wait before it costs one more guard window). Status `lb_dip`, JSON `deferred_dip`, a page text and the `deferred_dip` preview scenario. 60 minutes and 0.20 are the owner's rulings; 45 and 30 minutes were not tried.
All rows: `L_oz` gains, cone 6 from 18 C, seed 1, `base` = d8c606890 plus 10.7, `w8` = this change. Cone is the bottom/mid/top error of the zone (one zone: the first number).
**Dips** (mains -15 % for 30 min unless noted; `ok3_1z` 0.95, `own2_1z` 0.96, ends in seconds, `fs` finished short): ok3 at 32000 s base 33274 fs -7.45, w8 53983 fs +0.01; ok3 36000 base 36874 fs -4.80, w8 53983 fs -0.03; own2 34000 base 35170 fs -7.19, w8 57682 fs -0.04; own2 41500 base 42355 fs -3.24, w8 58566 fs +0.01; own2 -10 % for 10 min at 41500 base 42370 fs -3.21, w8 55880 fs -0.03. Unchanged: large 56000 fs -5.81, small 34000 guard 1, nom 46000 fs -28.59, ok3 with 1.5 times the load 42000 fs -5.61. **Limits, the same on base and w8: `ok3_dip0.90_600_41500` ends in guard 1 at 42274 s (cone -2.28) and `own2_dip0.85_1800_40000` in guard 1 at 40570 s (cone -3.95), also `ok3_dip0.85_1800_30000` (31474 s) and `ok3_dip0.85_1800_41500` (42274 s): these are the 4 open rows of 10.7 (newest 10 minute fall under 1.5 C), the wait needs a verdict or the 10.7 rule first.**
**Pauses** (pause at 1120 C for 20 or 120 s, then the dip 150 or 300 s after the resume): ok3 8 rows base fs -5.2 to -5.8 (35504 to 36405 s), w8 fs -0.08 to +0.06 (54413 to 55414 s); own2 4 rows base -5.2 to -5.6, w8 -0.08 to +0.05.
**Doors** (all zones -25 C for 420 s, falls in 20 s): ok3 at 12000 s base not run, w8 52029 s -0.01; large 20000 s +0.03; small 10000 s +0.05; ok3 at 36000 s (inside the 10.7 window) base 44074 fs -1.67 with the mark kept, w8 51282 fs -0.03 = the undisturbed firing (-0.03).
**Heater steps** (noise level 8 or 12 C steps from the switching heater, 1.5 C noise): ok3 8 C base 49689 -0.63 w8 same; ok3 12 C same; large same (-0.54, -0.56); small 8 C base 43652 fs -1.26 w8 46655 fs -0.35; small 12 C base 39336 -1.99, w8 43541 -0.53.
**Slips** (reading step -10/-14/-20/-28/-34 C at 12000 s ok3, 20000 s large, 10000 s small, with the 8 C heater steps; 21 rows, base against w8): 17 of 21 rows identical, among them every ok3 and large row (large -20/-28 guard 4 and -34 guard 1 at the same second, as before) and small -20/-28/-34 (+0.51, +0.52, +0.29). Differing rows: small hstep8 and hstep12 (above, better), small slip -10: base 41563 fs -1.45, w8 48172 fs **+0.35**; small slip -14: base 41734 fs -1.90, w8 51345 fs **+0.70**. In both the heater step that follows the slip ends with a jump back, the mark is withdrawn and the firing runs on to the reading's goal; the true kiln is 10 or 14 C hotter than the reading, which is the slip itself (-20 on the same plant ends +0.51 on base). **Over the 0.35 cone: small slip -14 (+0.70) and the small slip -10 at the limit; no firing faults.** Also over, on the same plants with a plain step of -8 C and no wait involved: `large_st8` base 54600 s fs -6.81, w8 79215 s fs +0.60 (the base ended 7 cone short at once; the +0.60 is the 8 C offset of the reading at 1178 C), `small_st8` +0.55 on both.
**Real faults during a wait** (10.7 injections after a dip at 36000 s): dead element, with and without current sensor, and half-dead 50 %: guard 1 at 36874 s on base and on w8 (the wait never holds back a fault). Sliding thermocouples 0.3/0.6/1.0 C/min, a frozen reading, dead and half-dead elements without a dip (36000 s ok3, 54000 s large, 37000 s small, 21 rows): identical on base and w8 except `ok3_st8` (base 36600 fs -4.85, w8 51008 fs -0.08) and `large_st8`, `small_st8` above.
**Review** (host simulation, about 700 rows; `h0` = the build above, `now` = after the fixes):
- Safety thermocouple: the wait was asked before `j7w_testifies_against`. A one-zone kiln with its own safety thermocouple, a zone thermocouple sliding 0.05 C/min from 6000 s and the dip at 36000 s: ok3 guard 1 at 36874 s without the wait, 45876 s on h0 (9002 s of full heat longer, true peak 1128 to 1159 C, cone -4.79 to -1.91); own2 42340 and 47742 s. The same with slides of 0.06 and 0.07 C/min and slow falls of 38 and 45 C. Now the second of the build without the wait in all six rows; when both thermocouples agree the wait works as before.
- Pause during a wait: a pause of 30 s at 37100 s restarts guard 1's window, the next judgement came 1127 s after the last one, over the gap limit of 1100 s, and the healthy kiln ended in guard 1 at 38031 s. The limit is now 1790 s (just under two windows): -0.02. Cost: a half-dead element without a current sensor and a pause of 1 h during the wait ends finished short 1802 s later than the h0 fault (43944 against 42142 s, cone -4.65).
- Pause and mark: `dropmark_tick` does not run while the firing is paused, so after the resume the cooled reading was held against the level from before the pause and marked 5 minutes later. 16 healthy one-zone rows (ok3, own2, small, large; a pause of 300 or 1200 s at 700 or 1050 C): 15 ended finished short at -0.79 to -1.99 on d8c606890, now -0.08 to +0.13. The resume starts the level again.
- Budget: a wait whose dip ended before the second judgement counted no minutes, so short waits had no limit; every new wait now costs one guard window (900 s), at most four per run.
- Stored model 2.5 times too fast: a slide of 1 C/min started a wait (own2 37689 finished short, h0 38590 s fault). The start limit is now also held under 1.5 times the rate of the no-model default.
- Real faults 1000 and 2200 s after the start of a dip, while the wait runs (74 rows: dead, half-dead, 75 percent, slides 0.3 to 3 C/min, steps -5 to -40 C, frozen, two at once, model 2.5 times off both ways): every one ends at the next judgement, at most 901 s later; a welded relay is not seen at full duty, with or without the wait.
- Small slips: the rule that withdraws the mark is not the cause. `small` with a slip of 14 C and no heater steps, no mark and no wait ends at +0.55, a slip of 10 C at +0.71: the kiln is as much hotter as its thermocouple reads low. Without the withdrawal by a heater step (a jump under 15 C does not withdraw) the slips of 10 and 14 C end at -1.45 and -1.90, but the healthy `small_hstep8` falls from -0.35 to -1.26. Not built. `large_st8` +0.60: the same step at 30000 s ends at +0.61 without any of this.

Unit tests: 6 cases in `test_profile_executor_prestart.c` for the mark (jump back at 15 min, creep back, a slip of 14 C stays, a jump after 70 minutes stays, 10 C with 8 C steps stays, a jump of 22 C after 29 minutes to 8 C under the old level), the wait rows (`wait:`), `test_dashboard_exec_http_handlers` for `deferred_dip`, `test_lead_end_notice.js`, `test_routes.py`; self-check rows in `sim_realexec` (door, dip, slip, dead element during a wait, slide with a safety thermocouple, pause).
