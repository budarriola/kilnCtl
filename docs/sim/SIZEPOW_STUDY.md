# SIZEPOW study: do the kiln size and power inputs help the rules? (measurement and recommendation, 2026-12-23)

Owner question: "Are we using the kiln size and power rating inputs from the user to help apply rules in a way that makes sense to give the best results? We could make those things required if it helps."
No firmware behaviour was changed. Drivers and outputs: `docs/sim/data/sizepow/` (`sizepow_q2.py`, `sizepow_q3.py`, `sizepow_q4.py`, each with its `_out.txt`). All numbers below come from those scripts run on the existing ATHIGH, capg4 and owner-kiln data. No new simulation was run (see section 9).

## 1. Summary

* Today the size and power are used for one decision: whether the first heating of an all-zones autotune is done in short pulses (a small, fast kiln). The current-sensor sweep uses power and mains voltage for a plausibility check, and the Pico stores and displays them. Nothing else reads them. The pulse decision is measured and works (WIZSIZE_STUDY.md: 40 of 70 aborts on small fast presets become 0 of 70).
* Size and power are not a good predictor of the thing the owner fears, a slow kiln. In every sim grid the size and power are the same for all plants (only mass, variant and Top element change). So an estimate built from size, power and kiln maximum is, on these grids, a function of the stated temperature alone. I built one from first principles plus one calibrated constant. It cuts the mean error of the start time estimate from -2.65 h today (mean absolute 2.79 h) to -0.34 h (mean absolute 1.42 h) on the main grid. The best possible function of the stated temperature alone (leave one plant out) gets 1.44 h. So the size and power add nothing measurable beyond a correct temperature function. What is left (1.4 h on average, 3.7 h worst, and the 2 to 3 times slower real-rate plants) is mass, which no entered number gives.
* A warning before heating at "estimate over 13.6 h" (the 85 percent line of the 16 h cap) would have caught 79 of the 110 runs that end with no stored result at 10 h or later, and wrongly warned 17 of the 64 runs that stored a result. The same rule on today's estimate catches 0 and warns 0 (today's estimate never exceeds 11.8 h). Nothing can be refused: the estimate never exceeds the 16 h cap. A plain "stated level 1200 C or above" rule gives the same counts, because size and power do not vary.
* A firing warning before any autotune, from size, power and maximum, has no usable setting. Every threshold that catches a bad row also warns healthy rows, and the bad rows of the 48-row matrix are caused by the plant (slow mass) and by schedule length, not by schedule against power. No refusal is proposed.
* The bootstrap gains and the first leg do not use size or power, and the code says they would gain nothing: the first leg is schedule limited (candle 80 C/h, ramp 150 C/h, at most 40 percent of the owner kiln's full-power rate).
* The stale Top current (7.6 A stored, 13 A real) is 0.52 of the equal-share nameplate current and 0.58 of the Top's own current. A warn-only band of 0.6 to 1.4 flags it; today's band (0.2 to 5) does not. But the worst healthy combination (aging, sag, uneven split, sensor error, 208 V on 240 V entered) reaches 0.58 to 0.67, so a nameplate rule cannot be tight enough to find a stale value reliably. The existing drift advice, which compares the stored value with the live current of the same sensor, is the sharper tool.
* Recommendation in one line: keep size and power optional but ask them once in the wizard with an explicit "I do not know" answer that shows the plain consequence; do not make them hard-required; put the effort into the start time estimate (a correct temperature function, no new input) and a plain "this will probably not finish in 16 h" warning at the 13.6 h line.

## 2. Inventory (question 1)

| Input | Stored where | Read by | What it decides | If missing |
|---|---|---|---|---|
| Kiln inside volume | `kiln_volume_dl`, tenths of a liter, 0 = not entered, valid 10 to 50000 (1 to 5000 L), zones config v30 (`zones_config_json.h:2564`, `:2620`; accessor `zones_config_accessors.h:1334`; range check `zones_config_json.c:454`) | `autotune_engine_allzones.c:429` (`az_first_heat_rate_cpm`) only | With power: expected first-heat rate `120 x kW / liters` C/min (`autotune_boot_pi.c:41`). Above 20 C/min the first heating is done in short pulses (`autotune_boot_pi.c:47-50`, `profile_executor_at_boot_pi.c:47`) and the start warning gets one sentence (`autotune_engine_allzones.c:437-446`) | Rate 0, limit off, today's behaviour. No other effect |
| Per-zone coil power | `zone_cfg_t::coil_power_w`, 0 = not set, 0.1 to 100000 W (`zones_config_json.h:322-323`, check `zones_config_json.c:689`) | `az_kiln_power_w` (`autotune_engine_allzones.c:417`): sum when every zone has one. Sweep (`zones_current_sweep_task.c:2086`, `zones_current_sweep_engine.c:631`): expected amps | First-heat rate; sweep nameplate advisory | Falls back to the whole-kiln nameplate; then 0 (limit off) |
| Whole-kiln nameplate | Pico `max_expected_power_w`, param 0x0319, 0 to 1e6 W (`SaftyFW config_params.c:574`); asked on the safety commissioning page, "optional" (`safety_commissioning_page.html:350`) | ESP: `az_committed_f32` (`autotune_engine_allzones.c:422`), sweep (`zones_current_sweep_task.c:2074`). Pico: stores and echoes it; "no guard reads this" (`config_params.c:566`) | Same as per-zone power | Not set: no power, no first-heat limit, no sweep check |
| Mains voltage | Pico `mains_voltage_v`, param 0x030E; commissioning dropdown 120/208/240/277/380/400/415/460 V or other, "Not set" selectable (`safety_commissioning_page.html:967`, `:1035`) | Sweep (`zones_current_sweep_engine.c:511`, `:645`); Pico `current_sense.c:444-453` (watts display, NaN when unset) | Expected amps for the sweep calibration and the nameplate check; the displayed watts | Check skipped; watts shown as "--" |

Not read anywhere else: the web pages only show or edit the numbers (kiln size section `app.js:1659-1736`, zones page power field `zones_page.html:1705-1711`), the LCD reads none of them, SaftyFW reads no volume. There is no stored normal-current source in the first-heat power (removed by owner decision 2026-12-20, `autotune_engine_allzones.c:408-411`).

What the user sees. Wizard step 2 has a section "Kiln size (optional)" saying "You can skip it; autotune then uses its standard start", with an "I do not know" button (`app.js:1676-1686`). The section is not part of any readiness key, so a skipped size never blocks and never shows as incomplete. Accepted: 1 to 5000 L (0.04 to 177 cubic feet), shown in the selected unit. Power and mains voltage are not asked in the wizard. They are asked on the safety commissioning page (mains voltage dropdown; power "optional", "Used only to sanity-check wiring. No guard reads it.") and per zone on the zones page ("0 = split the safety page's whole-kiln nameplate"). The wizard says what it lacks: "Heater power is not set per zone here ..." (`app.js:1745`). A user who skips all of it gets autotune with no pulsed first heat and no sweep check, with no further message.

Consistency between the per-zone power and the whole-kiln nameplate: not checked anywhere. `az_kiln_power_w` takes the zone sum when all zones have one and ignores the nameplate; the sweep takes a per-zone value over the equal split. A sum that disagrees with the nameplate by any amount is never reported.

## 3. Current cross-check (question 2)

Driver `sizepow_q2.py`. Owner kiln: 10.5 kW, three zones, 240 V. Equal share 3500 W = 14.58 A. Measured (OWNER_REAL_PRESET.md): Bottom 15.5 A, Middle 15.2 A, Top 13.0 A.

| Zone | Measured A | Measured / equal share | Stored 7.6 A / equal share | Stored / measured |
|---|---|---|---|---|
| Bottom | 15.5 | 1.06 | 0.52 | 0.49 |
| Middle | 15.2 | 1.04 | 0.52 | 0.50 |
| Top | 13.0 | 0.89 | 0.52 | 0.58 |

With Top's real power entered (3120 W) the expected current is 13.0 A and the stale value is 0.58. The whole-kiln sum hides it: 38.3 A against 43.8 A is 0.88.

The existing check (`zone_sweep_check_nameplate_all`, `zones_current_sweep_task.c:2071`; band `ZONE_KCT_RATIO_MIN/MAX` 0.2 to 5.0, `zones_current_sweep_engine.c:180-181`) compares a freshly swept normal current with the nameplate, advisory only, shown on GET /api/zones. A stale 0.52 passes it. It also asks a different question: it runs at the end of a sweep on a fresh measurement.

Realistic multiplicative spread of a healthy zone (current over nameplate-implied current): element aging (resistance up 5 to 10 percent) 0.91 to 0.95; supply 5 to 8 percent low 0.92 to 0.95; a 208 V supply with 240 V entered 0.87; uneven zone split (the owner's own kiln) 0.89 to 1.06; sensor error 0.9 to 1.1. All adverse together: 0.67, with the voltage slip 0.58. These factors are engineering estimates, not measurements.

Proposed warn-only rule (no trip, no gate, no stored normal current used as a ratio in any decision): a dashboard notice "Zone N draws X A at full output; its heater power and the mains voltage imply Y A. Check the power entry, the voltage and the element." shown when the live on-current of the zone (the mean on-current the executor already collects for the drift advice) is below 0.6 or above 1.4 of the nameplate-implied current. It needs the mains voltage (already on the Pico; the dropdown may be "Not set") and a per-zone power, or the whole-kiln power plus the zone count. On the owner's numbers the healthy zones (0.89 to 1.06) do not fire and a Top at 7.6 A would (0.52). It would not fire reliably at 0.58, and a 208 V slip alone puts a healthy Top at 0.77. So the rule finds wrong entries (kW typed as W, 120 V on a 240 V kiln: ratios far outside 0.6 to 1.4) and failed elements, not a drift of a few tens of percent. The stale stored value is found better by the existing drift advice (stored against the live current of the same sensor: 13 A against 7.6 A is a deviation of 0.71 against a 0.25 threshold, OWNER_REAL_PRESET.md 2c).

## 4. Autotune time before the start (question 3)

Driver `sizepow_q3.py` (reads `athigh_main.csv`, 126 rows, and `athigh_real.csv`, 56 rows; classes by `cls` of `athigh_tables.py`). Classes of the 182 rows: main A 55, L 8, B 35, S 9, N 19; real x2/x3 A 1, B 26, S 29.

The size and power estimate: expected first-heat rate `R = 120 x 10.5 / 197 = 6.4 C/min`; heat capacity `C = P / R`; loss prior "rated power holds the kiln maximum (1300 C) at duty dmax", linear in temperature; the schedule parts (candle, ramp, checkpoint hold) as in the engine; climb at 0.6 of the net rate, capped at 150 C/h; settle plus dwell plus relay as `a x tau` with `tau = C (T-20) / q(T)`. One constant `a` (0.45) and `dmax` (0.6) were chosen on the main grid; the x2/x3 grid is the test. Example estimates, 910 / 1000 / 1100 / 1200 / 1250 / 1290 C: 11.7 / 12.3 / 13.1 / 14.0 / 14.5 / 14.9 h (today: 10.1 / 10.5 / 10.9 / 11.0 / 11.6 / 11.8 h).

| Estimate | Grid, runs that ran their course | Mean (estimate - actual) | Mean absolute | Worst |
|---|---|---|---|---|
| Today (stated temperature, constants) | main, n = 83 | -2.65 h | 2.79 h | -5.17 h |
| Size, power, maximum | main, n = 83 | -0.34 h | 1.42 h | -3.54 h |
| Best any function of temperature alone (leave one plant out) | main, n = 83 | 0.00 h | 1.44 h | +3.74 h |
| Today | real x2/x3, n = 4 | -5.46 h | 5.46 h | -5.91 h |
| Size, power, maximum | real x2/x3, n = 4 | -3.77 h | 3.77 h | -4.28 h |

"Ran their course" means a stored result, or a finished run blocked by a flag other than a reach stop. Nearly every x2/x3 row ends by the 16 h cap, a checkpoint stop or a reach stop, so its true run time is unknown and only n = 4 can be scored; those rows end at 8.1 to 16.0 h against today's estimates of 5.5 to 11.3 h.

Warning before heating, "estimate over X" (bad = no stored result and the run ended at 10 h or later, 110 rows; good = a stored result, 64 rows; main and real together):

| X (h) | Size and power estimate: warned | bad caught | good wrongly warned | Today's estimate: warned |
|---|---|---|---|---|
| 12.0 | 156 of 182 | 102 of 110 | 46 of 64 | 0 |
| 13.0 | 130 | 92 of 110 | 30 of 64 | 0 |
| 13.6 (85 % of 16 h) | 104 | 79 of 110 | 17 of 64 | 0 |
| 14.5 | 52 | 39 of 110 | 6 of 64 | 0 |
| 15.0 and above (refusal side) | 0 | 0 | 0 | 0 |

At 13.6 h, main grid alone: 72 warned, 51 of 59 bad caught, 17 of 63 good wrongly warned. Real grid alone: 32 warned, 28 of 51 bad caught, 0 of 1 good wrongly warned. A refusal (estimate over 16 h plus slack) never fires: zero false refusals, zero caught.

Plain limit. The three mass variants (x1, x2, x3), the nominal, fast and slow variants and the Top element all have the same size and power, so the estimate is the same for all of them. The only spread it explains is the spread with the stated temperature. At 1200 C the completed runs of the main grid take 13.0 to 16.0 h and 10 of the 18 rows have no result; the entered numbers cannot say which. The share of main-grid rows with no result per stated level is 1 of 18 at 910 C, 2 at 1000, 5 at 1100, 10 at 1200, 15 at 1220, 14 at 1250, 16 at 1290. That is the information the warning carries, and it is the stated level. How far size and power would help on a kiln that is not the owner's class (a small fast kiln, a very large one) is not measured here: no autotune grid has a size axis, and the first-principles estimate has a single calibration point.

## 5. Firing before any autotune (question 4)

Driver `sizepow_q4.py` on the 48-row capg4 matrix (`capg4_matrix_dev.csv`: 8 profiles x variants v0/v1/v2 x mass 22000/33000). Rule tested: warn when, in any heating step of the schedule, the planned rate exceeds 0.8 of the sustainable rate from the size and power prior (`R x 60 x (1 - dmax (T-20)/(Tmax-20))`).

Result with dmax 0.7 (the sims' hold duty at 1285 C is 0.65 to 0.72): worst plan over capability is 0.63 (C10COOL60, C10COOL150), 0.68 (C10RPL), 0.94 (QICA), 1.60 to 1.65 (C5DHSC, C6DHSC, C6IRED), 5.13 (FSCG1). The problem rows are the 15 that did not end (9: C10RPL on all six plants and QICA on three; schedules longer than the 30 h sim cap or a slow plant) or ended more than 0.35 cone off (6: C10COOL60 and C10COOL150 on v1 x33000 and v2). Every threshold from 0.8 to 1.5 catches 0 to 3 of the 15 and warns 24 to 27 healthy rows; the first threshold with no healthy row warned is above 5.2, which warns nothing. The prior is too cautious at the hot end (it calls a 194 C/h segment to 1148 C too fast; the sim does it healthy), and what makes the 15 rows bad is the plant (the slow v2 variant) and the schedule length, neither of which the inputs show. No warning and no refusal is proposed from size and power. Schedule length is a plan-only fact needing no input (C10RPL plans 38 h, QICA 30 h, the others under 22 h).

The stated autotune level is the same case as section 4: size and power give the same answer for every plant, so the useful warning is "this stated level took 13 h or more on most plants in the sims", which is a function of the level.

## 6. First heat and bootstrap gains (question 5)

Not built as a sim switch. The code and the existing data say why a measurable gain is not expected.

* `boot_pi_expected_rate_cpm` feeds only the pulsed first heat (`fh_budget_s`, `autotune_boot_pi.c:47-50`). The start gain is `kp_start = 1 / (0.04 x (Tmax - 20))` (`autotune_boot_pi.c:8-12`), a function of the kiln maximum only. After the first rate estimate the gain target is `1 / (k' x 450 s)` with ceiling `kp_start`, floor `kp_start / 30` and up-steps of at most 1.5 times (`:63-71`). For the owner's kiln the full-power rate 0.107 C/s gives a target of 0.0208 against a `kp_start` of 0.0195 at 1300 C (computed, assuming k' in C/s per unit duty): the start gain is already about the converged one. For a kiln three times faster the converged gain is a third of the start gain, but the cold cap (0.17 duty until k' exists, `:171-176`) bounds the first minutes.
* The first leg is schedule limited. Candle 80 C/h and ramp 150 C/h are 1.3 and 2.5 C/min against 6.4 C/min at full power; OWNER_REAL_PRESET.md records the ramp time as "NOT kiln power". Scaling the bootstrap by the expected rate cannot shorten a time the schedule fixes. The measured cost of the first-heat limit with a correct entry is bit-identical times on the owner presets and at most +1.69 C closed-loop overshoot on the small fast ones against the unlimited run (WIZSIZE_STUDY.md sections 5 and 6). A gain pre-scale would act only on kilns faster than about 7 C/min before k' exists, which are the kilns the pulses already cover.

No gain of more than 0.5 C or a few minutes is claimed; none was measured.

## 7. Fixed numbers that might want to scale (question 6)

Closed decisions are cited, not re-opened.

| Fixed value | Where | Existing evidence |
|---|---|---|
| Settle 2700 s, dwell 5400 s, relay 3600 s, checkpoint hold 3300 s, climb attain 195 C/h, ramp attain 240 C/h in the start estimate | `autotune_engine_internal.h:1136-1148` | Estimate short by 2.7 h on average, worst 5.9 h (ATLOW_STUDY.md section 3, ATHIGH_STUDY.md); section 4 above. A correct temperature function fixes the mean; the spread needs mass |
| Candle 80 C/h to 120 C, ramp 150 C/h, 55 min checkpoint hold | `autotune_engine_internal.h:1128-1131` | Same schedule on every kiln. OWNER_REAL_PRESET.md: the ramp time is schedule given. No data on a very large or very small kiln |
| Cold duty cap 0.17, first-heat gate 20 C/min, budget rise 6 C, `120 C min L/kW` | `autotune_boot_pi.h:33`, `:41-45` | The constant is calibrated on ONE kiln (197 L, 10.5 kW, 6 to 7 C/min). WIZSIZE_STUDY.md section 6: size wrong by 2x and 2.6x entry errors leave the owner presets bit-identical; a wrong entry on a slow kiln costs -1.1 to +1.5 h |
| Slow climb 0.15 C/min at duty 0.95 above 900 C; guard 1 relief duty 0.6 and climb 0.2 C/min | `thermal_guard.h:35-37`, `:42-43` | Closed by the owner (guard relief A+C, 2026-12-17). Tuned on the owner class and the sized presets |
| Guard 1 window 5 min with a 5 C bar; guard 4 clock 600 s; swing floor 4 C | `thermal_guard.c`; G1SLOW_STUDY.md, CAPG4_STUDY.md, SZFLOOR_STUDY.md | CAPG4: 11 of 59 small kiln changes abort on the over-fast slow-kiln row; ATSWING tapered the swing bar with temperature, not with size. A fixed number of minutes means different things on a 20 min and a 6 h time-constant kiln; the sized presets (`sim_kiln_presets.c`, `size_20min_1z` to `size_6h_3z`) are the ones those studies used |
| Estimate refusal at 16 h plus slack; AT-FIT 85 % warning | `autotune_engine_internal.h:1145`, AT-FIT text | Cap closed by the owner. The warning reads today's estimate, which never exceeds 11.8 h in the grids, so it never fires |

Only the first row misbehaves on the data we have (it under-predicts by hours on every plant). No study here shows a guard number failing because of size or power alone.

## 8. Recommendation (question 7)

Ranked by benefit.

1. **Fix the start time estimate and warn at 13.6 h (no new input).** Replace the constants by a function of the stated temperature that matches the grids (mean error 0, mean absolute 1.4 h) and let the existing 85 percent warning read it. Where: autotune start. The user reads the existing sentence "Predicted run time ... of the 16 h limit". Buys: 79 of 110 long no-result runs get a warning before heating, at the price of 17 of 64 good runs warned unnecessarily (the owner decides if that price is right). Size and power make no difference on these data. With them the estimate can be scaled for a kiln unlike the owner's, unverified.
2. **Whole-kiln power (or per-zone power): keep optional, ask once in the wizard with an explicit "I do not know".** Where: wizard step 2 beside the size. The user reads: "Heater power: not entered. Without it and the size, autotune cannot limit the first heating of a small, fast kiln." Buys: the measured pulsed first heat (40 of 70 aborts to 0 of 70 on small fast presets), nothing on the owner's kiln. Not required: a required field blocks every user who cannot read the nameplate, cannot be verified, and the owner rule is that autotune works with wizard settings only.
3. **Kiln inside size: keep optional, same explicit answer.** It is the input a person can measure and the one with the clearest benefit (small fast kilns); it is already asked.
4. **Mains voltage: no new field.** It exists on the commissioning page and "Not set" is selectable. The warn-only current notice (section 3) needs it and should say "set the mains voltage to enable this check" when unset. Buys: finds a wrong power entry or a dead element; does not find a stale stored current (the drift advice does).
5. **Per-zone against whole-kiln consistency: a warn-only sum check.** When every zone power and the nameplate are entered and differ by more than 15 percent (the owner's own zones differ from the equal share by up to 11 percent), show "the zone powers add up to X W; the whole-kiln value is Y W". Catches a unit slip. Not measured here; cheap.

Stays unknowable from these inputs: the wall and total thermal mass (the 2 to 3 times slower plants), the hot heat loss and element resistance at temperature, thermocouple tube lag, a partly loaded kiln, element aging and the true supply voltage under load. These decide the run time and whether a result is stored, and only a measurement during the autotune sees them.

## 9. Not run

No new simulation and no host test (no firmware or sim switch was changed; no default-off switch was added, so no self-check counts exist). The ATHIGH grids have no size or power axis, so the size and power estimate cannot be verified on a kiln of another size; the sized presets exist (`sim_kiln_presets.c`) but no autotune grid was run on them. Question 5 was answered by code reading and the WIZSIZE data, not by a sim switch. The healthy-zone spread factors in section 3 are estimates. The real-rate x2/x3 plants are the sims' bracket for the owner's long climb (OWNER_REAL_PRESET.md), not the real kiln. `run_all_checks` and `land.ps1` were not run; nothing was pushed.

## 10. ATEST (2026-12-23): the start estimate is fixed, the warning can fire

Built: `autotune_az_estimate_s(start, T_test, ramp, kiln max, first-heat rate)` (the fit of section 4 with the schedule part of the engine) feeds the 85 % warning and the displayed time. The old function is now `autotune_az_estimate_best_case_s` and still decides the start refusal, so no start accepted before is refused (best case never above 11.8 h against a refusal bound of 17.5 h). Nothing the engine decides during a run reads either estimate.

Changes after the first review. The fit is never lower than the best case and never above 10 times the 16 h cap. An unknown first-heat rate (size or power not entered) uses the default 6.4 C/min, the rate of every plant the fit was made on, so a user who skipped the optional size gets the same estimate and warning as the fit plants; entering size and power only refines it. Only an unknown or invalid kiln maximum falls back to the best case. The checkpoint leg follows the same net-rate limit as the climb, so the estimate no longer falls as the test level rises on a slow kiln with a warm start. The displayed remaining time is the larger of the in-run estimate and the honest total minus the elapsed time, so it does not drop by hours at the first tick (display only). One change against the study function: the last 30 C of the climb is one closed step, which moved the table by +0.06 to +0.11 h; the net-rate limit on the checkpoint leg adds up to +0.1 h at 1280 C. The firmware values were printed by `test_autotune_engine_prestart` (`ATEST_TABLE=1`, file `data/sizepow/atest_table.txt`) and joined with the ATHIGH rows by `data/sizepow/atest_measure.py`.

Owner kiln (1300 C, 197 L, 10.5 kW, wizard ramp 300 C/h), warning at 13.6 h. Entering size and power gives 6.4 C/min, which is the default, so the column is the same with and without them.

| Stated temperature | Old estimate | New estimate | Warning |
|---|---|---|---|
| 910 C | 10.09 h | 11.78 h | no |
| 1000 C | 10.49 h | 12.46 h | no |
| 1100 C | 10.93 h | 13.27 h | no |
| 1145 C | 11.12 h | 13.66 h | yes |
| 1200 C | 11.37 h | 14.17 h | yes |
| 1220 C | 11.46 h | 14.36 h | yes |
| 1250 C | 11.59 h | 14.65 h | yes |
| 1280 C | 11.72 h | 14.95 h | yes |

On a 1300 C kiln with the wizard defaults the warning starts at 1138 C.

The error of the firmware function against the actual end time, runs that ran their course, on current dev outcomes (the 19 rows that package atswing turned from relay-guard stops into completions are taken from `atswing_grid_c7.csv`): fit error n = 102, mean -0.04 h, mean absolute 1.34 h, worst -3.48 h (best case: -2.51 / 2.64 / -5.17 h). With the 1290 C rows left out: n = 91, mean -0.17 h, mean absolute 1.37 h. The x2/x3 plants: n = 4, firmware -3.70 h mean, best case -5.46 h.

Warning at 13.6 h, 1290 C rows left out (the start now refuses them by the 20 C margin rule). No result means no stored result and an end at 10 h or later.

| | No result, warned | No result, not warned | Stored, warned | Stored, not warned |
|---|---|---|---|---|
| all, firmware | 22 | 7 | 30 | 47 |
| best case (today) | 0 | 29 | 0 | 77 |

By stated level and plant mass (x1 is the fit plant, thermal mass 22000 J/C; x1.5 is 33000 J/C). Stored means a stored result; none means a run of 10 h or more without one.

| Level | Estimate | Warns | x1 stored | x1 none | x1.5 stored | x1.5 none |
|---|---|---|---|---|---|---|
| 910 C | 11.78 h | no | 9 | 0 | 8 | 1 |
| 1000 C | 12.46 h | no | 9 | 0 | 7 | 2 |
| 1100 C | 13.27 h | no | 9 | 0 | 5 | 4 |
| 1200 C | 14.17 h | yes | 9 | 0 | 2 | 7 |
| 1220 C | 14.36 h | yes | 9 | 0 | 1 | 7 |
| 1250 C | 14.65 h | yes | 6 | 3 | 3 | 5 |

The warning cannot tell a fit-plant kiln from one 1.5 times heavier. The fit plant stores a result at every level up to 1220 C in the sims (all nine runs at each of 1200 and 1220 C), while seven of nine x1.5 runs at 1200 C do not. The estimate sees no kiln mass. This is why the warning text is conditional: it says the run may not finish if this kiln heats slower than expected, not that it will fail. Over the 16 h limit the text says the level will probably not finish. The refusal count is 0 of 126 and 0 of 56 on the best case, which is the unchanged refusal code (the 1290 C rows are refused by the T_test margin rule, not by the estimate).

Outcomes unchanged: 8 rows (nominal variant, stock Top element, thermal mass 22000 and 33000, stated 910, 1100, 1200 and 1250 C) were run on this branch and on a clean dev build; class, end time, level taken, flags, phases, gains and trips are identical in all 8. Only the displayed remaining-time fields differ (the estimate at the start now shows the honest total, for example 14.6 h instead of 11.6 h at 1250 C, and the value sampled at the checkpoint tick). Residual: the estimate is blind to kiln mass; see KNOWN_ISSUES ATEST-MASS.
