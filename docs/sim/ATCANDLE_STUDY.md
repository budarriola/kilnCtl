# ATCANDLE: the built-in candle (warm-up ramp and hold) of the all-zones autotune (host sim, 2026-12-24)

Measurement and recommendation only. No production code changed. Measured on `a5da337b5` (origin/dev at the time the worktree was minted; the committed docs are rebased onto the newer origin/dev, which does not touch the autotune). Scratch code (host builds, all knobs are environment variables, defaults identical to dev): `docs/sim/data/atcandle/atcandle_scratch.patch.txt` (apply with `git apply`; touches `autotune_engine_internal.h`, `autotune_engine_allzones.c`, `autotune_engine_allzones_fit.c`). Drivers, per-row CSVs and tables are in `docs/sim/data/atcandle/` (`atcandle_grid.sh` + `atcandle_run.py` + `atcandle_tables.py` for the tube grids, `atcandle_e3q.py` for the e3q presets, `real_log_candle.py` and `real_log_h1.py` for the owner's log). Scratch builds and raw logs in `C:\wt\atcandle_out` (removed).

Harness self-check on the scratch build with every knob unset (dev behaviour): `sim_tube_study` "done (2 harness checks, 0 failed)", `sim_at_e3q` "E3Q verdict: PASS (1071/1071 checks passed)", `sim_at_m1` ran clean in the build step (its output has no FAIL line). Every candidate row below comes from that same build with a knob set. Control: `KILN_AC_HOLD_S=3610` (10 s longer) changes nothing (the dwell is whole minutes); `3660` (one minute longer) is the noise floor reported as `ctl1min`.

## 0. Summary
1. The candle is 80 C/h to 120 C, then a 60 min fixed dwell (`autotune_engine_internal.h:1128-1130`). The dwell is a profile segment timer, not a measurement: nothing in the engine reads data taken during the hold. k', the first-response time and the cold-start tangent are all taken on the ramp (section 1). The hold exists for moisture (the owner's own 2026-12-13 wording: "candle a little past boiling for a while", furniture inside as a partial load) and as a soak before the climb.
2. On the owner's run the candle took 157.3 min: ramp 85.1 min, hold 72.2 min (60 min dwell plus 12.2 min arrival wait). The zones sat 1 to 4 C below 120 C for the whole hold (readings 117.2 / 117.8 / 118.7 C mean), duty 0.16 to 0.18. They were never within 2 C of 120 C together before the hold ended; all three were within 4 C from minute 106 and within 3 C from minute 123.5.
3. Best candidate: H1, hold ends when every zone is settled. Rule H1b (all zones within 4 C of 120 C and each moved less than 0.2 C/min over 5 min, hold at least 10 min, at most today's 60 min): on the owner's log it would have ended the hold at 111.2 min instead of 157.3 (46 min saved); in the 126-row main grid the checkpoint starts 47 min earlier on average, in the one-zone kiln grid 53 min; no new abort or trip beyond the noise floor; `sim_at_e3q` changes 5 of 26 rows (4 for H1a), none of them a small kiln.
4. Fixed shorter holds (H2) save exactly their length (15 min hold: 45 min, 30: 30, 45: 15, none: 60 to 72) but change more results on the small e3q kilns than the settle rule (section 3.3).
5. A faster warm-up ramp (R1) is the wrong lever: 120 C/h saves 16 min on average and 5 rows become unsaveable, 150 C/h saves 7 min and loses 11 saveable rows (and 17 lower tests), 200 C/h and "no candle segment" make k' unmeasurable and end every row in a reach stop (section 3.4).
6. The 16 h cap: every shortened hold rescues budget-lowered rows (REACH_STOP rows 12 to 1-6 of 126; budget-lowered rows reaching a higher test level: 12 to 13 of 13; noise floor 0 of 13).

## 1. What the warm-up is for (read from the code)
Constants: `AUTOTUNE_AZ_CANDLE_RATE_C_PER_HR 80`, `_TARGET_C 120`, `_HOLD_S 3600` (`autotune_engine_internal.h:1128-1130`, "plan section 2.1"). The ramp rate is `min(wizard max ramp, 80)` and the candle exists only when the coldest tuned zone starts below 120 C (`autotune_engine_allzones.c:100-104`). The profile is built in `az_ws_build` (`autotune_engine_allzones_fit.c:553-565`): a ZONE_RAMP segment to 120 C at the candle rate with `dwell_min = 60`.

| purpose | needs the hold? | where |
|---|---|---|
| Moisture boil-off of furniture, lining and kiln wash (no ware: the card says "furniture only, no ware, kiln empty and attended", `zones_page.html:540`; owner input 2026-12-13, `docs/AUTOTUNE_ALL_ZONES.md:10`) | yes, this is the only reason for time at 120 C. Time needed is a physical question the sim cannot answer (section 4) | none in code |
| k' (heating rate per duty) for the bootstrap gains and lifting the 0.17 cold cap | no. k' is fitted from 5-block (60 s) windows while the reading is under ambient + 100 C (`BOOT_PI_K_DONE_C`, `autotune_boot_pi.h:35`; `boot_pi_close`, `autotune_boot_pi.c:75-111`); the cap lifts as soon as k' exists (`boot_pi_cap_duty`, `autotune_boot_pi.c:171-176`). Real log: duty leaves 0.17 at minute 15, in the ramp | ramp only |
| First response / dead time (`l_meas_s`) | no. It ends at the first +1 C after the zone's own first pulse (`boot_pi_resp_tick`, `autotune_boot_pi.c:120-126`), minute 8 to 10 | ramp only |
| Cold-start tangent L (ATTIME/ATRELAYL2 fallback for a dwell-only result) | no. Read off the first readings (`az_res_tangent_l`, `autotune_engine_allzones_relay.c:1438-1447`) | ramp only |
| Checkpoint criteria, current-sensor and relay checks | no. `seg_cand` is read only to count hold ticks for the remaining-time display (`autotune_engine_allzones.c:1084, 1225`; `autotune_engine_allzones_fit.c:327, 512-514`); the hold-time `dwell_ticks` feeds no decision | none |
| Soak / settling before the climb | indirectly: the PI integral and the tube temperatures are at a steady 120 C when the checkpoint ramp starts. No code requires it | none |

What ends the hold: a fixed 60 min segment dwell, whose timer starts when the executor's arrival gate opens (every driving zone within `progress_band_c`, default 3 C, of the segment target, or stalled; `profile_executor_ramp_assist.c:770-785`; dwell entry `profile_executor.c:1846`). It is not a settle criterion and not a slope criterion. Because the zones sag 1 to 4 C below the setpoint under the bootstrap PI (Ti 3600 s), the gate is what adds the 12 min on the owner's kiln.

Predicted run time: the start estimate and the remaining-time display both include the full 60 min (`autotune_engine_allzones.c:120-122, 152-154`; `autotune_engine_allzones_fit.c:328, 510-515`; the doc table gives the candle as about 2.3 h, `docs/AUTOTUNE_ALL_ZONES.md:439`). A normal firing's candle is the profile's own segment (the sim's cone 10 firing uses "80 C/h to 120, 1 h", `sim_tube_study.c:1756, 1805`); the autotune's is the same numbers built in.

## 2. What the real run shows (`real_log_candle_out.txt`, `real_log_h1_out.txt`)
| item | value |
|---|---|
| run start / setpoint reaches 120 C / hold ends | 18:02:21Z / minute 85.1 / minute 157.3 (20:39:41Z) |
| ramp tracking | the readings trail the setpoint by 5 to 7 C all the way (minute 80: setpoint 113.1, readings 107.9 / 109.5 / 105.2); duty rises 0.17 to 0.23 / 0.19 / 0.35 over the ramp |
| first within 2 C / last outside 2 C (zone 0, 1, 2) | 117.2 / 141.4; 86.2 / 156.8; 90.9 / 110.9 min |
| all three zones within 4 C | first minute 88.5, last outside minute 106.0 |
| all three within 3 C | first minute 89.6, last outside minute 123.5 |
| mean reading after hold start + 15 min | 117.8 / 117.2 / 118.7 C, sd 0.8 to 0.9 C |
| mean duty over the same time | 0.165 / 0.161 / 0.177 |
| learned during the hold | nothing the log shows; the hold changes no flag, phase or sub-phase (the log has `bringup` throughout) |

So on the owner's kiln the zones were "settled" in the 4 C sense about 20 min after the setpoint reached 120 C, and in the 2 C sense never before the hold ended. 72 min of the 157 were spent after the 4 C band was reached for good, of which 12 min were the arrival wait.

## 3. Candidates (host sim)
Plants: the main 126-row grid (`atbudget_run.py --grid main`: 3 variants nominal/fast/slow x mass 22000/33000 J/C x 7 test levels 910-1290 C x top ratio stock/1.0/0.7, owner_real tube plant, current sensors and guard 1 relief on, firings cone 04 / 6 / 10 with hold 0 and 10 with the resulting gains), the x2/x3 real-rate grid (56 rows), a large one-zone plant (`KILN_ONEZONE=1`, 18 rows: 3 variants x mass 22000/33000 x 910/1100/1220 C), and the 26 e3q presets (1 seed, table on). `sim_at_m1` was built but not run per candidate (its fixed scenarios do not depend on the candle; it passed in dev). Rows are paired with the dev row of the same plant. Gains "differ" when any Kp or Ti moves by more than 2 percent. The tube dwell/relay end is chaotic (ATFIRSTHEAT): the paired control `ctl1min` shows what a pure 1 min perturbation does. Differences within the control's size are not an effect.

### 3.1 Main grid (126 rows; dev: 108 accepted starts, 79 saveable, 12 REACH_STOP rows, 13 budget-lowered rows)
| candidate | saveable | newly blocked / newly saveable | gains differ | checkpoint starts earlier by (mean) | REACH_STOP rows | budget-lowered rows reaching a higher test | count-mode G1 trips (rows, dev 2) | firing cone: worst row increase / rows worse by 0.1 |
|---|---|---|---|---|---|---|---|---|
| ctl1min (control, hold 61 min) | 85 | 2 / 8 | 34 | -0.3 min | 9 | 0 | 4 | +0.07 / 0 |
| H2 15 min hold | 89 | 1 / 11 | 40 | 45.0 min | 4 | 13 | 3 | +0.04 / 0 |
| H2 30 min | 84 | 3 / 8 | 35 | 29.3 | 6 | 9 | 4 | +0.07 / 0 |
| H2 45 min | 83 | 2 / 6 | 38 | 14.9 | 9 | 6 | 3 | +0.02 / 0 |
| S1 no hold (ramp straight through) | 88 | 2 / 11 | 43 | 72.4 | 1 | 12 | 6 | +0.07 / 0 |
| H1a (3.5 C, 0.15 C/min, 5 min, min 10 min) | 84 | 3 / 8 | 37 | 41.4 | 3 | 13 | 5 | +0.01 / 0 |
| H1b (4 C, 0.2 C/min, 5 min, min 10 min) | 84 | 3 / 8 | 36 | 46.9 | 4 | 12 | 4 | +0.01 / 0 |
| H1c (5 C, 0.3 C/min, 5 min, min 10 min) | 85 | 3 / 9 | 40 | 54.2 | 5 | 12 | 3 | +0.07 / 0 |
| R1 120 C/h | 78 | 5 / 4 | 37 | 15.7 | 9 | 5 | 3 | +0.01 / 0 |
| R1 150 C/h | 74 | 11 / 6 | 31 | 6.8 | 18 | 0 (17 lower) | 1 | +0.01 / 0 |
| R1 200 C/h | 0 | 79 / 0 | - | - | 108 | 0 | 0 | - |
| S1 skip the candle segment | 0 | 79 / 0 | - | - | 106 | 0 | 0 | - |

No row ended other than DONE except two rows of the segment-skip run; no harness FAIL. "Firing cone": mean over the both-saveable rows of the largest absolute cone error over the six firings is 1.17 to 1.22 cone for dev and for every candidate alike (it is dominated by the known cone 04 hold 0 mirror artifact, ONEZONE_STUDY section 4); the paired change is at most +0.07 cone on any row, as large as the noise floor, and no row is worse by 0.1 or more. The 0.35 cone target is therefore not moved by any H1 or H2 candidate; it is not met in absolute terms by the dev harness either, so the absolute level is not a criterion here. No candidate produced a firing trip beyond the noise (one trip row in the main grid each for h1a, h1c, h2_0, r150 and ctl1min; dev none).

### 3.2 Real-rate grid (x2/x3 mass, 56 rows; dev: 1 saveable, 19 REACH_STOP, 5 budget-lowered) and one-zone kiln (18 rows)
| candidate | real grid: saveable, REACH_STOP, budget-lowered rows reaching a higher test, checkpoint earlier by | one-zone: saveable (dev 17), gains differ, checkpoint earlier by, mean end earlier |
|---|---|---|
| control 1 min | 0, 19, 0, -1.1 min | 14, 8, -0.4 min, 0.12 h |
| H2 15 min | 1, 14, 5, 45.2 min | 17, 7, 43.9 min, 0.74 h |
| H2 30 min | 1, 17, 5, 31.4 | 15, 7, 29.8, 0.49 h |
| H1b | 1, 17, 3, 20.3 | 18, 7, 53.1, 0.91 h |
| S1 no hold | 1, 14, 5, 71.8 | 18, 9, 62.9, 1.01 h |
On the real-rate plants the zones are slow to reach the band, so H1b ends the hold earlier only on some rows (20 min mean). Large kilns without a result at the stated level stay blocked (REACH_STOP) either way; the shorter candle only moves the level the budget allows. The one-zone kiln is the best case for H1b: 53 min earlier, saveable 18 of 18.

### 3.3 e3q presets (26 presets, 1 seed; `e3q_cmp1.md`, `e3q_cmp2.md`)
Dev: verdict PASS (1071/1071). Changes against dev (the control `ctl1min` changes 20 of 26 rows and fails two checks, 1749 and 1767: any timing perturbation shifts this table):
| candidate | rows changed of 26 | verdict | abort changes | largest M1 overshoot changes (dev -> cand, C) |
|---|---|---|---|---|
| control 1 min | 20 | FAIL 2 checks | none | small_tau60_pwr1p5 1.77 -> 2.77, small_tau30_pwr0p7 4.39 -> 5.50 |
| H2 15 min | 21 | FAIL 3 | none | small_tau30_pwr0p7 4.39 -> 10.35, size_20min_1z 2.09 -> 4.57 |
| H2 30 min | 21 | FAIL 3 | none | size_20min_1z 2.09 -> 7.83, small_tau60_pwr1p5 1.77 -> 8.83, small_tau30_pwr0p7 4.39 -> 9.69 |
| H2 45 min | 22 | FAIL 2 | none | small_tau60_pwr1p5 1.77 -> 3.53 |
| S1 no hold | 22 | FAIL 3 | none | size_20min_1z 2.09 -> 3.44, small_tau60_pwr0p7 1.9 -> 3.0 |
| H1a | 4 | PASS (1073/1073) | none | none of the small kilns changes |
| H1b | 5 | FAIL 3 | none | none of the small kilns changes |
| H1c | 13 | FAIL 2 | none | asym_unc_toploss 0.90 -> 1.74 |
| R1 120 C/h | 21 | FAIL 3 | none | size_20min_1z 2.09 -> 8.14, small_tau60_pwr1p5 1.77 -> 4.51 |
| R1 150 C/h | 24 | FAIL 8 | small_tau30_b50 aborts in dev (guard 3) and completes with 150 C/h | size_20min_1z 2.09 -> 12.15 (as ATFIRSTHEAT d) |
The settle rules never end the hold on the small e3q kilns inside the 4 C band (they keep their 60 min), so those results are unchanged; the fixed holds move them by as much as 1 to 6 C of overshoot in both directions (chaotic dwell end). The guard-3 aborts of the smallest presets (small_tau15, small_tau15_b20, small_tau30_b50, small_tau30_pwr1p5 without size entered) are identical in dev, H1 and H2. The failing e3q checks for H1b/H2/S1 are the three stop-rule pins `sim_autotune_e3q.c:2224, 2225, 2227` (the size_6h_3z seed set); with H1a nothing fails.

### 3.4 Why the warm-up ramp cannot be sped up (R1)
The bootstrap PI is capped at 0.17 duty until k' exists (`BOOT_PI_COLD_CAP`, `autotune_boot_pi.h:33`) and k' is only estimated while the ramp is slow enough that the duty stays unsaturated and the reading follows. At 120 C/h the first rows are rescued only partly (5 newly blocked); at 150 C/h 17 rows end with a lower test level and 11 become unsaveable; at 200 C/h no zone beyond the bottom one gets a k' (`k' x1e3 57.7 / 0.0 / 0.0`), the cold cap holds the duty, the setpoint runs away, and every row ends in a reach stop at 270 to 300 C ("too slow for the 16 h limit", `autotune_engine_allzones.c:1437`). Removing the candle segment altogether (the ramp then starts at the wizard rate, 300 C/h on the owner's settings) fails the same way (106 of 108 accepted rows). On the real kiln the ramp followed 80 C/h at 5 to 7 C lag with duty 0.17 to 0.35, so 150 C/h would need roughly double that duty before k' exists, which the cap forbids. The honest "no hold at all" option is therefore S1 as measured above (candle ramp kept, hold 0), not a missing candle segment. R1 combined with a shorter hold was not run: R1 alone loses more rows than it saves time.

## 4. Moisture (not in the sim)
General practice (not measured here): a candle near 100 to 120 C drives off free (mechanical) water so it leaves as vapour before the surface is hot enough to seal; wet ware that is heated fast steams and bursts, and it needs hours. For this run there is no ware: the autotune card tells the user "furniture only, no ware, kiln empty and attended" (`zones_page.html:540`), and the wizard's recommendation says "one run that tunes every zone together (empty kiln, furniture only)" (`setup_wizard_page.html:1539-1540`). What remains to protect is damp lining after storage or after rain, fresh kiln wash on shelves and posts, and new brick or new element grooves. Those absorb a little water, usually dry out in tens of minutes at 120 C in a kiln that is fired regularly, and take longer in a kiln that sat damp for weeks. Nothing breaks in an empty kiln if a little steam remains at 150 C/h later, the failure being flaking wash or a hairline in new brick, not lost ware. So a shorter built-in candle for the normal case is defensible, a settled-then-short hold more so than a blind fixed cut (it never ends while the zones are still climbing), and a "long candle (damp kiln, or ware inside)" choice that keeps today's behaviour is the right companion. A hold that ends because temperature is flat says nothing about water, so any such rule must keep a floor: the owner's log would have ended at the same minute with a 10 or 20 min floor (46 min saved) and at minute 115 with a 30 min floor (42 min saved).

Where the choice goes and what it costs. The start form is the autotune card, `zones_page.html:539-544`, next to the test-temperature field `azTTest`; the pending cone drop-down package adds a select there, a second select sits beside it. Start API: one more form field read next to `t_test_c` in `dashboard_autotune_http.c:735-741` and one more argument of `autotune_engine_run_all()` (declared at `autotune_engine.h:685`, defined at `autotune_engine_allzones.c:1479`, 42 call sites with the tests). State: one bool in the all-zones workspace (`az_ws_t`) that picks the hold rule in `az_ws_build` and the expected-time constants. Persistence: none required. Nothing in a result depends on the hold length (section 1), so the record is unchanged and `AZ_PERSIST_LAYOUT_FP` (0x47C3E517, `autotune_az_persist.h:27`, pinned by `test_autotune_az_persist.c:86`) stays; it changes only if the owner wants the used candle recorded in the saved result. Status: a field such as `"candle":"short|long"` (about 20 bytes) in the all-zones block of `GET /api/autotune`; the status buffer margin was not measured here. The start estimate and the remaining-time display must say "up to" for the short candle (the hold length is now data dependent; `autotune_az_displayed_remaining_s` already never lets the display fall at the first tick, so the estimate stays an upper bound and the display drops when the hold ends).

## 5. Recommendation
1. Build H1b with the 10 to 20 min floor (a floor of 20 min costs 0 min on the owner's log, 30 min costs 4): settled = every tuned zone within 4 C of 120 C and each zone's change over the last 5 min under 1 C (0.2 C/min), ended through the existing `profile_executor_at_end_hold()` from `az_on_sample` (the real executor honours `at_end_hold_req` in any dwell, ahead of the arrival-gate timer wait: `profile_executor.c:1939-1942`; the grids exercise the fake executor's equivalent `sfe_end_hold`) (the scratch code in the patch, which also runs on the fake executor through `sfe_end_hold`), never longer than today (60 min dwell plus the arrival wait). On the owner's kiln: hold ends at 111.2 min instead of 157.3, 46 min less of the 14.5 h (2 h 37 min of warm-up becomes about 1 h 51 min). The other rows: main grid 47 min earlier at the checkpoint on average, one-zone kiln 53 min, real-rate grid 20 min; 12 of 13 budget-lowered rows reach a higher test (control 0); REACH_STOP rows 12 -> 4. If a more cautious rule is wanted, H1a (3.5 C, 0.15 C/min) saves 38 min on the log, passes the whole e3q verdict unchanged, and rescues 13 of 13 budget-lowered rows.
2. Keep today's fixed 60 min as the "long candle" option on the start form (default short, per the card's own "kiln empty" text). Keep the ramp at 80 C/h: it is what lets k' form (section 3.4).
3. Do not build R1, the no-candle-segment skip, or a fixed shorter hold: R1 loses saveable rows, the skip breaks k', and the fixed holds move small-kiln results by up to 6 C of overshoot with no settle evidence behind them. The honest "kiln is dry" option is the long/short choice with the floor, not a missing hold.
4. Re-pin when built: `check_e3q_shift_bounds.ps1` and the e3q known-shift table (H1b: 5 rows move; the three stop-rule pins `sim_autotune_e3q.c:2224, 2225, 2227` fail and need re-derivation; H1a: none); `sim_at_m1` (rerun; not run per candidate here); `test_autotune_engine_prestart.c:13536` (it recomputes the bring-up leg with the 3600 s hold: becomes the upper bound); the start estimate text and `honest_total` display (`autotune_engine_allzones.c:120-122, 152-154`, `autotune_engine_allzones_fit.c:328, 510-515`) to say "up to"; the doc table `docs/AUTOTUNE_ALL_ZONES.md:439` and section 2.1; unit tests for the new hold rule (settled ends, unsettled keeps the 60 min, floor holds, the long option equals dev).
5. Risks: the settle rule is tuned on three families (owner_real tube plants, one-zone, e3q); on a kiln whose zones sag more than 4 C below 120 C (a weak element) it never fires and the hold runs its full time, which is today's behaviour; a rule that ends a hold when the temperature is flat tells nothing about water; the dwell end is chaotic, so a re-run of the e3q table after any change will move rows regardless of merit (control: 20 of 26 rows move for 1 min); the arrival-gate wait (12 min on the owner's kiln) is not shortened by H1 because the hold clock still starts only after the gate.

## 6. What was not measured
The real executor (the grids run the fake executor with the production engine and arrival-gate emulation; the owner's 12 min gate wait was reproduced as 12.4 min in the sim); the target build (stack, RAM, `.dram` budgets); H1 floors of 20 and 30 min and slopes other than 0.15 to 0.3 C/min on the grids (only on the owner's log); R1 combined with a shorter hold; more than one e3q seed; `sim_at_m1` per candidate; the size-entered (WIZSIZE) arm for the candidates; how much moisture a real damp kiln gives off; any real-kiln candle with ware inside.
