# PAUSEKEEP: the PID integral over a pause (INTEGRAL, PAUSE1200)

Host simulation only (`sim_realexec`, the real executor); nothing here is run on a kiln or the target build. Base: origin/dev `cd99ce136`. Built (section 5): the integral part alone, b0, after the coordinator accepted the two worse rows. Variants a, b and c are not built.
Data and runner: `docs/sim/data/pausekeep/` (`pk_run.py` rows, `pk_cmp.py` gate, CSVs: `base*`/`fin*` are the base and the final code). Gains: `g3nm_gen.py` files, the RXPROF 14/15/16 lines appended to the preset files (as in `docs/sim/data/leadback/README.md`); Kp 0.02 = every `RXZ kp` set to 0.02.

## 1. Re-measure of the base (dev `cd99ce136`)
Matrix (`base_grid.csv`, 450 rows; `base_kp02.csv`, 108 rows): plants `ok3_3z` with and without model, `ok3_1z` with and without model, `ok2_3z`/`ok2_1z` (model, no model), `large_3z`, `large_1z`, `small_3z`, `small_1z`, `nom_3z`; cone 6 on all, cones 04 and 10 on `ok3_3z`, `ok3_1z`, `small_3z`, `large_1z`; pause at 600 C, 1000 C, peak - 60 C, peak - 15 C (peak = plan end 1057 / 1213 / 1276 C) and 120 s into the peak hold, lengths 1, 5, 30 min (15 min only at 1000 C and peak - 60 C); Kp 0.02 on `large_3z`, `large_1z`, `nom_3z`, `ok3_1z`, `small_3z`, cone 6. Not run: cone 04 and 10 on the other plants, Kp 0.02 at cone 04 and 10, 15 min everywhere, `ownerkiln3` gains other than the model file `L.txt`. "sep" (safety thermocouple separate) is the sim default. 92 of these paused rows never paused (empty `pause_t`): the kiln did not reach that temperature, or the peak hold ended before its 120 s were over (`ok3_3z` and `large_1z` at cone 6: the hold ends in under 20 s because the cone is already done on arrival). They count as "identical" below and prove nothing.

Result, base: 84 of the 429 paused grid rows are flagged in `base_table.txt` (finished short, or more than 0.1 cone off the same firing without a pause; most are `ok3_1z` and `large_1z` cone 10, which end short without a pause too); no fault in any paused row of the grid or the Kp 0.02 set except in the repeated-pause set (section 4); `ok3_1z` is a kiln that ends short even without a pause (cone 10 -3.95, cone 6 -0.18 as "finished short").
The three rows of the roadmap do NOT reproduce on dev: `size_90min_3z` cone 10 at 600 C for 60 s ends -0.00 (no pause +0.10), `ok3_1z` 5 min at 1153 C ends +0.02 (no pause -0.18, finish-short flag as without a pause), `large_3z` Kp 0.02 30 min at 1198 C ends +0.24 (no pause +0.05). What remains on this plant set:

| Row | Paused | No pause |
|---|---|---|
| `large_3z` cone 6, 1198 C, 5 min | **+0.55** (over) | -0.02 |
| `large_3z` cone 6, 1198 C, 30 min | +0.28 | -0.02 |
| `large_1z` cone 6, 1153 C, 30 min | +0.32 | +0.08 |
| `nom_3z` cone 6, 1198 C, 5 / 30 min | +0.24 | +0.04 |
| `ok3_1z` cone 04, 600 C, 1 / 5 / 30 min | -0.55 / -0.46 / -0.54 | -0.22 |
| `ok3_1z` cone 10, 600 C, 1 min | -10.37 (finished short) | -3.95 |
| `large_1z` cone 10, 600 C, 30 min | -7.35 | -6.39 |
| `large_3z` Kp 0.02 cone 6, 1198 C, 30 min | +0.24 | +0.05 |

## 2. Variants (grid: 450 rows, `a_grid.csv`, `b_grid.csv`, `b0_grid.csv`; Kp 0.02: `b0_kp02.csv`)
- a) the step back after any resume as after a thermocouple gap (reading + 10 C, when the reading is more than 10 C under the setpoint): `lagging` and the offset no longer depend on `s_solo_step` (2 lines changed). **Fails the gate**: two new faults, `large_1z` cone 04, pause at 1042 C of 1 or 5 min, guard 1 "heating failed" about 20 minutes after the resume (the setpoint 10 C over a reading that fell 10 to 25 C leaves the kiln no demand it can hold; before, no step below the 25 C band); ok3_1z cone 6 1153 C 15 min goes from finished to finish-short; `ok3_1z` cone 6 600 C 1 min worse by 0.20, `small_3z` cone 04 1042 C 5 min +0.12 worse (`large_3z` 1198 C 5 min improves from +0.55 to +0.42, still over +0.35).
- b) a) plus the integral kept, limited to the hold duty of the curve 0.4 x (T / 1000)^1.5 (the HOTSTART curve): same two faults as a), because they come from a); `b_grid.csv` differs from a only in the 600 C and hold rows below.
- c) not run: b) already fails through a); a decay with the length of the pause cannot keep the rows below better and the two worse rows (a short pause keeps most of the integral) at once.
- b0) (off the brief's order: the integral part of b) WITHOUT the step back; 7 lines: `exec_resume_keep_integral` caps the restored integral of a kiln WITH reserve (not at the limit) at the curve duty and the keep mask is armed after every resume instead of only at the limit). 450 grid rows: 437 identical, 13 changed, **2 worse by more than 0.1**; 7 end nearer the no-pause row (one unchanged in cone), the other 6 end 0.08 to 0.19 cone away from it, 5 of those 6 nearer the target than the base row (peak-hold rows -0.32 to -0.04 against -0.22 without a pause; `ok2_1z` cone 6 600 C 1 min +0.04 to -0.07, no pause +0.12, is the sixth), 0 faults, no-pause rows identical, nothing new over +0.35. Kp 0.02: 108 of 108 identical.

| Row | base | b0 | no pause |
|---|---|---|---|
| `ok3_1z` cone 04, 600 C, 1 min | -0.55 | -0.21 | -0.22 |
| `ok3_1z` cone 04, 600 C, 30 min | -0.54 | -0.22 | -0.22 |
| `ok3_1z` cone 04, hold, 1 / 5 / 30 min | -0.32 / -0.30 / -0.18 | -0.04 / -0.04 / 0.00 | -0.22 |
| `ok3_1z` cone 10, 600 C, 1 min | -10.37 | -3.71 | -3.95 |
| `ok2_1z` cone 6, 600 C, 1 min | +0.04 | -0.07 | +0.12 |
| `ok3_1z` cone 6, 600 C, 1 min (WORSE) | +0.01 | -0.16 | -0.18 |
| `ok3_1z` cone 10, 600 C, 30 min (WORSE) | -3.69 | -3.92 | -3.95 |

The two worse rows are base rows that happened to end nearer the target than the same firing without a pause; b0 returns them to the no-pause value. `large_3z` +0.55 and the other over-fire rows (`large_*`, `nom_3z` at 1153 to 1198 C) do NOT change with any keep variant: they are not an integral problem (the cooled kiln climbs the last degrees twice).

## 3. Gate
| Gate item | a) | b) | b0) |
|---|---|---|---|
| rows without a pause identical | yes | yes | yes |
| no paused row more than 0.1 cone worse | no (7 rows) | no (7 rows) | no (2 rows, 0.16 and 0.23, toward the no-pause value) |
| nothing over +0.35 that is not over without a pause | `large_3z` +0.42 stays | same | `large_3z` +0.55 stays (as base) |
| no new fault in healthy rows | **no (2)** | **no (2)** | yes |
| repeated pauses (5 x every 20 min, 60 rows, `*_rep.csv`) do not add up | not run | not run | yes: 7 of 60 rows differ from base (-0.52 to +0.12 cone), none over, no new fault; the one base fault (`large_1z` cone 04, 1000 C, 60 s: guard 1, also a)) is unchanged |
| real faults after a pause found within 10 minutes (dead, weld, pulled, detached, frozen, slide 0.3 C/min, slip -15 / -40 C; `ok3_3z`, `ok3_1z` with and without model, `large_3z`, `large_1z`; 1000 C, 5 min, sensor on and off; 96 rows) | not run | not run | 96 of 96 rows identical to base (34 at 10 min or less, 43 later, 13 finished, 6 finished short); the late ones are the base's (PAUSE-NEARLIMIT pending, a dead element after a resume is caught by guard 1) |

## 4. Answer of the first round (replaced by section 5)
Nothing passed the gate by its letter (a: two new guard 1 faults; b0: two rows 0.16 and 0.23 cone worse). The coordinator ruled that b0 is built because those two rows land on the no-pause result.

## 5. Built: b0 (2026-12-31, host simulation, not kiln-verified)
Code (`profile_executor.c`, `profile_executor_feedforward.c`, `profile_executor_internal.h`): every pause arms the mask that gives the pause's PID integral back at the resume (before: only for a kiln at its limit, `s_pause_at_rail`). The return of a sole thermocouple after a gap is not a pause and does not arm it (section 7). A kiln at its limit gets the whole integral back exactly as before. A zone with reserve (and `ki > 0`) gets back at most `exec_hold_duty_curve(setpoint) / ki`, the duty 0.4 x (T / 1000 C)^1.5; the curve is one shared function, also used by `exec_hot_start_seed` (no new constants). The setpoint of the pause (`s_pause_seg_c`) is kept per zone, together with the zone's integral (section 7).
Cases read in the code: `ki = 0`: no cap, the integral comes back whole (it has no effect on the duty). A zone WITHOUT a stored model: `seed_bumpless_with_ff` is followed by INTBAND's `integral = max(integral, i0)` in `profile_executor_status.c`, so it already kept all of it; the cap changes nothing for it (the loop's `fmaxf` never lowers the integral). A zone WITH a model: the seed leaves 0 and the feedforward carries the hold duty; the kept integral is the PID correction on top of it, capped at one whole curve duty, so feedforward plus integral can reach about twice the hold duty at most; measured on the plants with a stored model `ok3_3z`, `ok2_3z` (`large_*`, `small_*` and `nom_*` have none in this matrix): cones and states identical to the base in every grid and gap row; only the one-zone model plants `ok3_1z` and `ok2_1z` change (section 2). The doubling is therefore a bound, not a measured effect; section 7 adds the large and small plants with a stored model. Autotune: read, not run: the loop only serves PID-mode zones that are not in ride-through (`rt_active`) of a profile run, and `exec_hot_start_seed` (the other user of the curve) already skips `at_run`; a zone that follows another (`rt_active`): its bit is cleared and nothing is restored; a zone marked as slipped (`s_pf_fell`) gets the capped integral like any zone, it was held to its marks as before; a second pause while a zone still waits for its integral keeps that zone's older integral and setpoint and takes new ones for every other zone; a new start clears the mask; a skip to a lower segment during the pause: the loop's ramp-segment test (`target < s_pause_seg_c - pid_range`) withholds the integral as before; resume in a cooling segment: same test; `keep_integral` zones of INTBAND: unchanged (their integral is already whole, see no model above).
Tests (`test_profile_executor_prestart.c`): `test_pausekeep_arms_after_resume_and_caps` (a zone with a stored model and reserve gets its integral back, capped; the mask is armed after an ordinary resume; a kiln at its limit gets the whole integral back), `test_pausekeep_gap_return_keeps_own_integral` (the return of a sole thermocouple leaves the zone's own integral alone, and a new firing starts with an empty mask), `test_pausekeep_second_pause_setpoint_per_zone`; `test_pauselim_keeps_integral_at_limit` pass 1 now expects the integral back instead of the seed. Negative test (`tools/negtest.ps1`): 7 mutations, all caught (cap removed; cap also at the limit; armed only at the limit; a gap return arms too; setpoint taken only when nobody waits; a waiting zone overwritten; a start arms).

Final-code gates (gap rows `fin_*.csv` against the base `base2_*.csv`, same exe as the shipped code):
- Cones 04 and 10 on the plants left out (`ok2_3z`, `ok2_1z`, `large_3z`, `small_1z`, `nom_3z`, with and without model; 224 rows): no-pause rows identical, no new fault (the one fault, `small_1z` cone 10 1216 C 1 min, is the base's too), nothing newly over +0.35, 2 rows more than 0.1 cone worse: `ok2_1z` cone 04, 600 C, 5 and 30 min: -0.51 to -0.68 and -0.71, the no-pause row is -0.69 (the base ended 0.18 above its own no-pause value, b0 lands on it).
- Kp 0.02 at cones 04 and 10, `large_1z` and `large_3z` (64 rows): identical to the base (`large_3z` cone 10 1261 C 5 min +0.68 is over in the base too, no pause +0.10, unchanged; not an integral problem).
- Second noise seed (`RX_SEED=2`), the 13 changed rows plus `large_1z` cone 04 at 1042 C and their no-pause rows (22 rows): 1 row worse by more than 0.1, `ok3_1z` cone 10 600 C 30 min -3.70 to -3.92 (no pause -3.95); no fault.
- Repeated pauses, 5 pauses 20 minutes apart (60 rows): 3 rows differ by more than 0.1: `ok3_1z` cone 04 at 1000 / 997 C, 1 min: -0.16 / -0.20 to +0.12 / +0.11 (no pause -0.22; the step is up toward and over the target, 0.12 over, below 0.35); `large_3z` +0.45 is the base's, unchanged; no new fault, no row over +0.35 that was not over in the base.
- The 450-row grid and the 108 Kp 0.02 rows (section 2) ran on the earlier build of the same code (b0 before the shared helper; the expression is the same); the 96 fault rows too.

## 6. Checks
Host tests `profile_executor` group (all `profile_executor*` executables): all passed; `profile_executor_prestart` 62004 of 62004. Target build with its budgets (data segment 24882 of 25000 B, executor stack 3376 of 3440 B): passed.

## 7. Independent review (2026-12-31, host simulation; every row: `data/pausekeep/review_rows.csv`)
Plants added: the large, small and tube plants with a stored model (their plant's own power and time constant), one-zone kilns with a separate safety thermocouple.
Names in the file: exe `base` = the base, `cand` = as built first, `fix` = final, `fix2` = final plus no seed at the first tick (HOTSTART-MODEL, not built); plants `o3`/`o2` = ok3/ok2, `lg`/`sm`/`nm` = large/small/tube, then the number of zones or `o` (one zone), `z` (three), `s` (separate safety thermocouple), `m` with and `n` without a model; `pk60` = peak - 60 C.

**Found and fixed, HIGH: the return of a sole thermocouple also gave a pause integral back.** The mask was armed wherever the step back is used up, and that also happens when a one-zone kiln gets its only thermocouple back after a gap. The zone then lost the correction it had learned in this firing (often negative) and got an old or empty pause integral instead. `ok3_1z` with a separate safety thermocouple, cone 6, thermocouple gone for 300 s at 60 C under the peak: base -0.06, as built first +0.45, now -0.06 again; worst +0.81 (cone 04). The mask is now armed by a pause only. Dropped thermocouples, 189 rows: every row without an earlier pause is identical to the base; faults 13 to 9.

**Found and fixed, LOW: one pause setpoint for all zones.** With a second pause while one zone still waited for its integral, the other zones were tested against the older setpoint. It is now kept per zone.

**Life of the mask.** Cleared at every start (profile and autotune). A zone that is faulted, off, follows another zone or is not in PID control loses its bit at the next tick. A halt leaves it, but nothing reads it before the next start clears it. A bit stays set for long only on a zone that stays outside its PID range; it then gets the older integral, capped by the curve.

| Question | Pairs (base against final) | Result |
|---|---|---|
| Pause during or right after a dropped thermocouple | 72 (67 really paused) | 25 identical; faults 12 to 4; nothing newly over +0.35; largest change to colder 0.21 (`ok3_1z` cone 6, +0.09 to -0.12) |
| Slipped thermocouple (-9, -16, -25, -40 C) before, during, after a pause, 1 and 3 zones, with and without a model | 238 (155 really paused) | every plant but one identical |
| the one: small one-zone kiln with a model, cone 04 | 32 | 13 identical, faults 22 to 9, rows newly over +0.35, see below |
| Heater power 0.8 and 1.2 of the stored model, pause at peak - 60, peak - 15 C and in the hold, cones 04, 6, 10 | 180 (36 without a pause; of the other 144, 101 really paused) | 154 identical, faults 10 to 6, nothing newly over +0.35 (the highest changed row +0.36 to +0.41, over in the base too) |
| Rows of section 2 and 5 run again | 90 on the final code, 6 also on the base and on the first build | all equal to the tables |

**The small one-zone kiln with a model** (`small_1z` plus model, cone 04): on the base a plain healthy pause of 5 minutes at 60 C under the peak or in the hold ends in a false guard 4 stop about 20 minutes later; with the integral given back it finishes at +0.03 and +0.02 (no pause +0.02). A slipped thermocouple after such a pause was "found" on the base only by that false stop. Now it ends as it does without a pause: -9 C +0.38 (no pause +0.40), -16 C +0.65 (+0.68), -25 C +1.03 (+1.03). On a one-zone kiln nothing can see such a slip; that is older than this package.

**Autotune:** by reading, a user pause is refused during an autotune, one paused by the safety processor cannot be resumed, and the return path of a sole thermocouple is not entered, so its result cannot change.

**The test's start and halt before its first pass** was caused by the test's own stubs (model and gains left changed while its readings followed the setpoint, so guard 3 was right to stop it). The stubs are now saved and put back and the workaround is gone; no state of the shipped code was involved.

**Found, not from this package, open:** a zone with a stored model starts the first firing after a power-up without its hold feedforward (KNOWN_ISSUES HOTSTART-MODEL).
