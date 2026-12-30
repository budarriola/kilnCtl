# AGEWATCH: how strongly do the elements heat, and what to tell the user (phases 1 to 1c)

Simulation study and Python prototype. No shipped firmware file is changed. Test code only: `firmware/KilnFW/App/test/sim_agewatch.c` (driver, prints its usage without `AW_*`)
and the mains and sensor model in `sim_realexec.c` (`rx_mn_*`, default off). Scripts: `docs/sim/data/agewatch/proto/` (phase 1 temperature method) and
`docs/sim/data/agewatch/proto1c/` (phase 1c: `cur.py` estimator, `rules.py` thresholds, `eval_main.py`, `warn1c.py`, `selfcheck1c.py`, job lists). Result tables:
`docs/sim/data/agewatch/results_1c.md`. Scratch paths in the scripts are set with `AW1C_ROOT`.
Owner decision 2026-12-28: replace continuous tuning by (1) a measurement in every normal firing, (2) a figure for the power the elements have lost, (3) a warning before a start
that would come up short, (4) a slow adjustment only if simulation shows it helps. The present `adaptive_tune*` code stays until the replacement is accepted.

## Short answer: what to build

**Heater elements age by losing power (their resistance rises). From temperatures alone that loss cannot be separated well from a heavier load (the figure hides about 10 points).
At the same mains voltage the element power is proportional to the current while the relay is on, so where current sensors are fitted the current is the main evidence.**

1. **With current sensors (build this).** Per zone and firing take the median on-current in 200 C wide temperature bands (a sample 4 s after each relay-on and every 30 s while the relay stays on).
   Compare with the same zone's own first three valid firings (never with a stored normal current, never used in a guard, trip, refusal, duty or gain). The part common to all zones
   is the kiln figure (median of the zones' ratios); one zone against the others is the zone figure. Simulated results (mains -5/+3 percent, sensor gain error up to 10 percent per zone,
   noise and resolution, 6 plants):
   - mean error of the shown figure: 2 points or less once the loss has been steady for two firings; 6 points in the one firing while the loss is still growing (median of 3 lags);
   - a 15 percent loss (all zones, growing over three firings) is found within five firings in **30 of 30 series**;
   - **no false alarm in the 216 healthy series** (and none in 24 long healthy series, none under persistent supply changes of -5 to +3 percent);
   - one zone ageing alone (30 percent) is named correctly in **24 of 24**; one of several parallel elements failing (zone drops to 75 or 50 percent) is shown after that firing in **20 of 20**;
   - new elements after weak ones (+22 percent) are shown as "stronger than when measured" in 12 of 12 after two firings, never as ageing;
   - events: new autotune and changed heater window keep the record; sensor added later starts that zone's own record; sensor removed pauses it; swapped sensors and rewired relay show up as steps, and "Measure again" restarts cleanly.
2. **Without current sensors (build this too, text only).** From the temperature method: only the sentence "weaker than when new", no number, shown when the temperature figure is at or below 0.88.
   It appears from about 25 percent loss: 0 of 216 healthy series, 60 percent of 20 to 25 percent loss, 91 percent of 25 to 30 percent loss (see the table below). Below 20 percent loss nothing is claimed.
3. **Warning before a start (build, as "may").** Needs the current record: learned duty near the top temperature of earlier firings that reached it, moved to the present power with the zone's ratio;
   warn when a zone would need 5 percent more than full power. On the 173 firings: 20 hits, 9 false alarms, 53 misses, 91 quiet and fine (of 73 that really came up short); the phase 1 rule on the same firings: 14, 14, 59, 86.
   No shortfall number is stated (the predicted size does not follow the real one: correlation 0.22).
4. **Slow adjustment of the model and gains: do not build** (verdict from phase 1, below). Build measurement, figures and warnings only.

### Thresholds (all in `proto1c/rules.py`)

| Rule | Value |
|---|---|
| Reference | the zone's own first 3 valid firings (per band median); a firing with a fault or trip is not used |
| Bands | 150-350-550-750-950-1150-1350 C, at least 8 samples in a band, at least 2 bands shared with the reference |
| Kiln figure shown | median of the last 5 ratios, rounded to 5 points, from the 3rd firing after the reference (before: "measuring") |
| "Weaker than when new" | median of the last 3 kiln ratios at or below 0.92 (8 points) |
| "Stronger than when measured" | median of the last 3 at or above 1.10 (was 1.08: a supply that sits at 0.95 for the reference firings and 1.03 afterwards gives 1.084 and must show nothing) |
| One zone weaker than the others | its ratio against the others (median of its last 2 firings) at or below 0.90 (two zones: against the stronger one, which cancels the supply; the mean of two zones alone hides a loss of 20 to 30 percent in one of them behind a higher supply; needs 2 zones with a record) and the zone's last firing at or below that level too (after a repair it is not called weak for one more firing) |
| Step in one zone, shown after that firing | ratio against the others in one firing at or below 0.85; with one or two zones the own ratio at or below 0.88 and at least 12 percent under the earlier ratios (slow ageing does not become a step; once reached it stays shown while the zone stays low) |
| Reference | the first 3 valid firings of a zone; the odd one of the three is dropped. Second and third both at or below 0.88 of the first: the loss came right after the first firing, which is then the reference (a current is not too high by chance; the supply alone gives 0.92) |
| Wiring changed | two zones move in opposite directions, both beyond 0.85 / 1.18 and the product within 0.12 of 1, and one zone's own ratio rose by 8 percent or more: sensor wiring, not a fault (two zones that lost by different amounts are no swap) |
| Warning before a start | predicted duty at the program's top temperature at or above 1.05 in any zone |
| Without sensors | temperature figure at or below 0.88 |

### Texts (plain words; temperatures in the user's unit)

Dashboard card "Elements", with sensors:
- Measuring: "Measuring your elements: 2 of 6 firings done. The first result comes after 6 firings." (three to measure, three to compare, counted as one row)
- Normal: "Elements heat as when they were measured."
- Weaker: "Your elements draw about 15 percent less current than when they were measured, so they heat about 15 percent less. That usually means they are wearing out. A low mains voltage can account for up to 5 of it." (Measured from the last 3 firings.)
- One zone: "The top zone heats about 30 percent less than the others. One of its elements may be worn or broken. Check it before the next firing."
- Step: "The middle zone drew 40 percent less current in the last firing than before. One of its elements may have failed, or a wire or sensor was changed. If you changed it, press Measure again."
- Wiring: "Two current sensors changed in opposite directions. They may have been swapped. If so, press Measure again."
- Stronger: "Your elements heat about 20 percent more than when they were measured. New elements? Press Measure again to start from here."
- No result for a zone: "Zone 2: no measurement in the last firing."

Without current sensors: "Your elements look weaker than when they were new." (no number; no text below the threshold). "Fit current sensors to see how much."
Before a start (profile page, next to the plan check; informs, never refuses): "Your last firings reached this temperature with almost all the heating power this kiln has. This one may come up short."
LCD (one line on the firing summary page, no scrolling): `Elements OK`, `Elements weaker ~15%`, `Zone 3 weak`, `Measuring 2/3`; before a start `May come up short`. Without sensors: `Elements weaker` only past the threshold.

## The sim models (item 1)

`rx_mn_*` in `sim_realexec.c`, switched on per firing by the driver (`AW_MAINS=1`, `AW_GAIN=1`):

| Part | Model |
|---|---|
| Mains voltage v (per unit) | firing mean drawn between firings (0.965 to 1.015) + slow swing (1 percent, period 5 to 9 h) + slow walk (limited to 1 percent) - 2 percent times the share of zones on (drop under load); clamped 0.95 to 1.03 |
| Heating power | plant supply multiplier = v squared (set every second) |
| Element current | rated 14 A x element fraction x v x 1/(1 + 0.03 T/1100) (resistance rising with temperature) x gain of the zone |
| Gain error | constant per zone and series, uniform 0.90 to 1.10 |
| Noise, resolution | 0.15 A rms and 0.05 A; the front end is a 12-bit ADC (3.3 V, 16 times oversampled, 100 Hz) behind a peak envelope with 1 s decay (`current_sense.c`); no measured noise figure exists in the repository (CT not yet commissioned in the code), so the noise is an assumption, stressed to 2 A rms below |
| Sampling | one sample 4 s after each relay-on (the envelope has settled; on-times start at the 10 s minimum) and one every 30 s while the relay stays on |

Self-check (`selfcheck1c.py`, known cases, all pass): current equals rated x fraction x v (deviation 0.005 A); power fraction equals fraction x v squared; at v 0.97 the same climb needs duty x1.059
(1/0.97 squared = 1.063); gains 1.10 / 0.90 / 1.00 read back exactly; noise sd 0.153 A and samples on the 0.05 A grid; drop under load 1.4 percent mean at 2 percent full sag; default range 0.95 to 0.981 inside -5/+3;
current per volt 2.2 percent lower above 900 C than below 300 C. The executor's own current feed stays ideal (the model feeds only the log), so no guard sees it.

## Estimator evidence (with sensors)

Data: `docs/sim/data/agewatch/results_1c.md`. Six plants (owner kiln variants 2 and 5, large, small, one-zone 22 and 44), mixed cones 04/6/10, holds, loads, one process per series on the real executor.

**Healthy, mains model on** (reference firings 0 to 2): 132 mixed series (131 later firings: kiln ratio per firing sd 0.018, lowest 0.968), 72 disturbance series (lid, stop, thermocouple drop, +5 C reading: lowest 0.985),
6 with 60 s tubes, 24 long series of 8 firings (median of 3: lowest 0.982, none shown), plus 6 without sensors (no figure by design). With a reference of 2 firings: 263 firings, lowest 0.962. **No text in any series.**
A zone against the others stays within 0.99 to 1.01 in all of them. The disturbances do not touch the current (a lid or a wrong reading changes temperatures, not element current), so they are no false alarms here.

**Slow ageing against supply changes** (the rule for a change shared by all zones). Healthy spread of the kiln figure over 72 long-series values: single firing sd 1.2 points (0.980 to 1.021), median of 3: sd 1.1 (0.982 to 1.020), median of 5: sd 1.0.
Ageing 15 percent in all zones, 5/10/15 percent at firings 3/4/5 then steady (30 series, error in points, + = loss under-stated):

| Firing | True loss | last firing | median of 3 | median of 5 | "weaker" shown (median of 3 at or below 0.92) |
|---|---|---|---|---|---|
| 3 | 5 % | +0.5 | +0.5 | +0.5 | 0 of 30 |
| 4 | 10 % | +1.2 | +3.4 | +3.4 | 0 of 30 |
| 5 | 15 % | +1.5 | +6.2 | +6.2 | 22 of 30 |
| 6 | 15 % | +0.6 | +2.2 | +4.2 | 30 of 30 |
| 7 | 15 % | +1.6 | +1.4 | +2.3 | 26 of 26 |
| 8 | 15 % | +0.3 | +0.7 | +1.5 | 30 of 30 |

Found within five firings of the loss starting: 30 of 30 (large, ok2, ok5, oz22, oz44, small: 5 of 5 each). The rule that separates slow ageing from the supply: the supply is a change that comes and goes between firings
(modelled -5/+3 percent), ageing stays, so the decision uses the **median of the last 3** and the threshold 0.92 sits 3 points under the worst supply (0.95). Checks on the recorded currents:
- a persistent supply factor (current x 0.95, 0.97, 1.00, 1.03 from firing 3 on): 0 of 24 healthy series shown weaker or stronger at every factor; 15 percent ageing still found 30 of 30 at every factor;
- an extra independent factor per firing, uniform 0.95 to 1.03 on top of the model (5 repeats): 0 of 120 healthy long series shown weaker (lowest median of 3: 0.937); 149 of 150 ageing series found; error at firing 7 +1.2 mean, 2.2 mean absolute;
- extra sensor noise 1 A and 2 A rms on the recorded samples: results unchanged (30 of 30, 24 of 24, 20 of 20, healthy lowest single firing 0.959).
So a shared drop of 8 percent or more is called ageing; the card says that the supply can account for up to 5 points of it, and the number is rounded to 5. Below 8 percent nothing is said: ageing and supply cannot be told apart there. A supply that stays 8 percent
low for three firings is outside the -5 percent the model allows and would be named ageing (it is, in effect, indistinguishable from it).

**One zone ageing alone** (30 percent over two firings, 3 zones, 4 plants x 3 zones x 2 series): named correctly after at most 2 to 5 firings in 24 of 24; wrong zone 0.
**Parallel element fails** (zone keeps 75 or 50 percent from firing 4; 4 plants x 2 fractions x 2 series, zone 2 or 1, and 4 one-zone series): shown after that firing, right zone, 20 of 20 (one-zone kilns: the zone's own ratio at or below 0.88).
**New elements**: 12 series with elements 20 percent weak from the start, replaced before firing 6: median of 3 shows 1.22 to 1.24 from firing 7 on, text "stronger than when measured" 12 of 12, "weaker" 0. A kiln whose first firings were already
a little aged (4 percent) and then gets new elements reads 1.08 and is shown no text (6 series, 2 of 6 reach 1.08).
**Sampling matters**: with one sample per relay-on only (the first run), a zone that stays on through the climb (one-zone kilns, a zone at full power) gives no band: 15 percent found 28 of 30, zone named 16 of 24, 50 percent step 4 of 12.
The firmware must therefore sample the current while the relay stays on (every 30 s is enough).

**Events inside a series** (event before firing 4 of 8, reference firings 0 to 2, `EVS_*`):
| Event | What the record does | Result |
|---|---|---|
| New autotune accepted (model x1.3) | record stays (the current does not depend on the model) | no flags, ratio 1.01 to 1.04 |
| Changed heater window | record stays (samples are per relay-on, independent of the window) | by design; the on-time minimum of 10 s is in every firing |
| Sensor added later (zone 2 from firing 4) | that zone's own record starts, references at firings 4 to 6; the other zones continue | no flags |
| Sensor removed (zone 1 from firing 4) | that zone pauses; the kiln figure uses the others | no flags |
| Relay rewired to another element (zone 1 x0.7) | step in that zone shown after the firing (`step1`), stays until "Measure again"; after it new references at firings 5 to 7 and no further flags | as designed |
| Sensors swapped (replay, zone 0 x1.25 and zone 1 x0.80) | `wiring` text after the firing; a swap with the random gains of the series moves only 3 percent and is absorbed | as designed |
| Changed zone hardware map (relay, thermocouple or current channel of a zone) | that zone's hash differs: that zone starts again | by design (hash, not simulated) |
| Switch to a different kiln configuration (different kiln) | the configuration store deletes the file at once and posts a clear for the copy in memory, where it also clears the witness offsets: also without a firing, and a restart right after the switch cannot bring the record back |
| Restore of a backup | the backup has no section for the record: kept when the restored zones are the same kiln, deleted when they are another kiln | by design |
| "Save as", first named save, re-applying the active configuration | the record is kept (the configuration id is not in the hash) | by design |
A step in one zone is the same signature for a failed element and for a changed wire or sensor; the card states both causes and offers "Measure again". Only the temperature figure of that zone could tell them apart; it is too coarse to decide.

## Without current sensors (item 4)

The phase 1 temperature method re-run on the same series with the mains model on (all 216 healthy series; ageing series with 3 to 45 percent loss). The shown temperature figure is the better of the last two valid firings after the reference.

| Figure at or below | 0.92 | 0.90 | 0.88 | 0.85 | 0.80 |
|---|---|---|---|---|---|
| healthy series with the text (of 216) | 7 | 3 | 0 | 0 | 0 |
| true loss 3 to 10 % (59 firings) | 20 % | 15 % | 7 % | 3 % | 2 % |
| 10 to 15 % (32) | 44 % | 19 % | 6 % | 3 % | 3 % |
| 15 to 20 % (35) | 26 % | 20 % | 20 % | 11 % | 9 % |
| 20 to 25 % (5) | 80 % | 80 % | 60 % | 20 % | 20 % |
| 25 to 30 % (11) | 100 % | 91 % | 91 % | 64 % | 45 % |
| 30 to 45 % (9) | 33 % | 33 % | 33 % | 33 % | 33 % |

**Rule: text only, at or below 0.88.** No false alarm in 216 healthy series; it appears from about 25 percent loss (60 percent of the 20 to 25 percent firings, 91 percent of 25 to 30 percent); below 20 percent nothing. Above 30 percent loss it
finds only a third (the saturated zones carry no usable duty signal): the wording is a hint, not a test. With the supply at -5/+3 percent the 0.90 level gives 3 healthy false alarms, which is why the level is 0.88 and not 0.90.

## Warning before a start (item 5)

Per zone, from the zone's own readings: the most recent valid earlier firing in which that zone reached the program's top temperature (same or lower cone) gives the duty near that temperature (windows within 25 C below it, final ramp
and hold); the duty is moved to the present power by the ratio of that firing's zone ratio to the median of the zone's last 3 ratios. Warn when any zone's predicted duty is at or above 1.05 (more than full power).
173 firings (the phase 1 set again with the mains model, 73 of them really came up short: 0.35 cone under or not finished):

| Rule | hits | false alarms | misses | quiet and fine |
|---|---|---|---|---|
| Phase 1 (temperature, last firing) | 14 | 14 | 59 | 86 |
| **Current duty, warn at 1.05** | **20** | **9** | **53** | **91** |
| warn at 1.00 | 40 | 34 | 33 | 66 |
| warn at 1.00 or "hotter than recorded" | 47 | 40 | 26 | 60 |

Most real shortfalls are structural (a plant that cannot reach the cone, such as owner variant 5, comes up short in every firing at the same duty): the rule warns only where the power loss since the earlier firing pushes the need over full power,
so it announces 27 percent of the short firings with 9 false alarms in 100 fine ones. At 1.00 it announces 55 percent at 34 false alarms. The predicted size is not stated (stated against real shortfall: correlation 0.22).
**A program hotter than anything recorded for a zone** (15 of the 173 firings; 8 of them short, against 42 percent in the whole set): no duty can be predicted, so the rule says nothing from the duty; the only text then is the kiln line when the
elements are weaker than when measured. The warning is "may", never a refusal.

## Temperature method (phase 1 and 1b, kept for kilns without sensors)

Per zone and 5 minute window the applied relay duty `u`, the reading `T` and its slope give `u = s * l(T) + b * dT/dt`; `l(T)` is a table of 12 values (200 to 1300 C) learned from the first two valid firings; later firings fit `s` (power against the reference is `1/s`)
and the load term `b`. Windows with a reading step, a lost thermocouple, a run state other than running or duty at 0.97 or more (full power says nothing about the element) are dropped; a zone with fewer than 15 windows, a span under 250 C, a top under 600 C or more than 60 percent of
windows at full power has no measurement (a valid result). A firing with a fault, a stop, a lost thermocouple or a suspicious zone is not used. The step limit for a reading is about 4 sd of the zone's own step spread from the reference firings, bounded 3 to 12 C
(8 C peak to peak noise: a fixed 4 C rule gives no figure, 12 C gives 1.02 to 1.09 on a healthy kiln). Candidates tried and dropped: free linear fit and slow-window fit (sd 6 to 20 percent against 3 to 6), full-power windows included, the hot/cold climb-rate ratio
(unusable alone: the supply moves it as much as a 15 percent loss), a wall storage term. Its limits: mean error about +10 points (loss under-stated), a 15 percent loss recognised in 20 percent of series after three firings, a zone ageing alone is seen at half its size
(neighbours read above 1: never show "better than new" or a number per zone). That is why the temperature method only supplies the text above, and why the current is the main evidence.

**Real recorded data** (read only; the two autotune runs of the real kiln in the main tree's `logs/kiln_runs`, 10 s): plateau noise 0.011 to 0.046 duty is smaller than the signal of a 15 percent loss (0.05 to 0.12 duty); zone 0's reading steps 3.9 C sd when its heater switches
(hence the step limit from the zone's own noise); two runs of the same kiln did not repeat within 7 points (the zones ran at different test levels), so they cannot confirm accuracy. **Open: one ordinary recorded firing with the 10 s columns and the real CT samples** (real noise, gains and mains).

**Slow adjustment (verdict, phase 1; `docs/sim/data/agewatch/adjust_tables.md`):** with the estimator, with an oracle that knows the true power, and against off, the late-firing cone error was the same in every case (healthy, ageing 30 percent over 8 and 24 firings,
one zone, new elements, gains x1.3 and x0.7, ladder; break-it cases thermocouple bias, 10 percent leak, thermocouple drop: scales stayed at 1.0). Where the kiln cannot reach the cone (owner variant 2 and 5, large at 30 percent loss) the error is 2 to 5 cones with and without it; where it can, the executor
already copes. **Do not build the adjustment.**

## Firmware design (proposal for the ruling)

| Part | Where | When | Cost |
|---|---|---|---|
| Window accumulator (temperature method) and current sampler (4 s after relay-on, then every 30 s while on, band index from the reading) | executor tick (once per second) | during a firing | per zone: 6 band counters with a small sample ring or histogram (median by a 0.1 A histogram of 256 bins), PSRAM; `.dram0.data` has about 118 B left: all new state is heap or PSRAM, the module owns one pointer, one lock handle and a 16 B status block |
| Fit, gates, history, reference, rules, warning | one new task `agewatch_task` (stack 6 KB, priority below the web task), woken by a notification from the run-end hook | between firings only | a few ms of floating point |
| Persistence | `pref_cfg_fs` file `agewatch.bin`, written by the task after a firing, never during one | between firings | about 1.2 KB |

The executor adds only the accumulation and one event at run end (`agewatch_run_end(rec, clean, flags)`, next to `adaptive_tune_run_end()` in `profile_executor.c`); the run-end hook posts a notification with a pointer to the heap data (the executor stack is not touched).

**Record** (CRC32, version 1): header (zone count, configuration hash of zone count, relay map, thermocouple map); per zone: sensor fitted flag, 6 reference band medians (u16, 0.01 A), reference firing count; history up to 20 firings: time, valid flag, reason, per zone the kiln and zone ratios (u8, 0.01), the
duty at the firing's top (for the warning) and the top temperature; temperature method table per zone (12 x u8 + top) as before. The current record is never compared with a stored normal current. Cleared on: a change of a zone's hash (that zone), a switch to a different kiln configuration (all; "save as", the first named save and a re-apply keep it), a restore of another kiln's backup (as long as the backup has no section for it),
factory reset, "Measure again" (the zone or all zones). **Kept** on: accepted autotune, changed heater window. A new sensor starts that zone's own record. Backup and restore export the section without the sample data; import checks every range and the hash, otherwise drops it. Old backups import unchanged.
The old `adaptive_tune*` files and the zone page enable/revert block are removed in one change after acceptance (`zones_config` keeps the old field names as tolerated, ignored names); `profile_feasibility.c` keeps reading the model source.

**Tests**: host `test_agewatch_fit` (windows to figure on recorded firings: healthy, aged, saturated, thermocouple drop), `test_agewatch_current` (band medians, reference, steps, wiring flag, restart rules, sample at 4 s and every 30 s),
`test_agewatch_record` (round trip, CRC, bounds, clear rules, backup with and without section, wrong hash), `sim_agewatch` kept as the data generator, negative test for each gate with `tools/negtest.ps1`, and the order test
"run end hook, then task, then next start sees the record". Target: stack high-water mark of `agewatch_task`, `.dram0.data` and the executor stack check before landing.

## AGEFW-2 as built (readers of the published result)

- **Web:** the result joins the open `GET /api/dashboard_public` body as `elements` ({state, zone, percent, counted, needed, stage}; no key without a result, so no card on a kiln without current sensors). Every role sees the card (monitoring information); the sentences are `kcElementsText` in `app.js` (zone names are the user's, percent rounded to 5, every text ends with "This is a measurement of the heater current."). Only one zone weaker, a step and wiring changed take the warning bar. "Measure again" is `POST /api/elements/restart` (ADMIN tier, no body): a confirmation dialog first, refused with 409 and one plain sentence while a firing or an autotune run is under way.
- **LCD:** one line on the Relay Life page of the diagnostics pages (the page had 147 of 267 px used; the new row is 23 px plus a gap and is hidden, zero height, without a result): `Elements OK`, `Elements weaker ~15%`, `Zone 3 weak`, `Zone 2 current dropped`, `Sensors swapped?`, `Elements stronger`, `Zone 2 not measured`, `Measuring 2/6`. The home page is budgeted to the pixel (rail, strips, cooling banner) and its LVGL task stack is at its ceiling, so it was not touched.
- **Event log:** one SYSTEM entry (`EVENT_CODE_SYS_ELEMENTS` = 35) when the result enters or leaves a warning state (WARN) or returns to a non-warning state (INFO; "elements ok" only for a good result, else "all weaker -15%", "z2 no result", "measuring" or "record cleared"); the first look after boot only learns the state.
- All three readers are on the allow-list of `tools/check_element_watch_isolation.ps1`; the code that words the result for the LCD, the JSON and the event is `persist/element_watch_text.c`.

## Limits

- Checks run: `sim_realexec` self-check (3000 s timeout), `sim_adaptcmp` and `sim_agewatch` build and pass after the `rx_mn_*` addition (default off); `check_doc_citations.ps1` passes; `selfcheck1c.py` all pass. The self-check script is a study script and was not run under `negtest.ps1`.

- Simulation only. Real mains, real CT noise, gains and the real zone and element layout are not measured; the open item is one ordinary recorded firing with the CT samples.
- A shared change of up to 8 percent cannot be told from the supply; the card never shows below it.
- A step in one zone cannot tell an element failure from a changed sensor or wire (both texts are given).
- The warning announces 27 percent of the real shortfalls (9 percent false alarms): a hint, not a gate.
- Not simulated: the kiln configuration change (a hash, by design) and a changed heater window (relay timing is fixed in the executor; the sampler does not depend on it).

AGEFW-2 follow-up (after the second review of the measurement part): the "weaker" and "step" texts also name a changed mains supply or a moved kiln as a possible cause and point to "Measure again" (a step in several zones is named with the zone mask, a dead element reads "drew no current"). Saving the running configuration under a new name keeps the record; switching to a different kiln configuration clears it (no text says otherwise). After a firing that was not used (ended with a fault, too short or not hot enough, sensor settings changed, other) the result carries `last_use` (published as a word in the "elements" object): the card then drops "Elements heat as when they were measured", says an older result comes from an earlier firing and gives one plain sentence why; after a fault with a normal result only that sentence is shown. The LCD line reads "Elements not measured: fault", "Elements not measured: firing too short", "Elements not measured: sensors changed" or "Elements not measured last firing" in place of "Elements OK". When several zones stepped and the worst drew no current, only that zone is said to draw none; the others are named as having dropped. After "Measure again" the kiln has no result until the next firing; the page that pressed the button keeps the card at 0 of 6.

## AGEFW-3 (notice before a start)

Data and scripts: `docs/sim/data/agewatch/agefw3/` (`start_table.py` reads the sim output, `ew_replay.c` replays the sim current logs through the shipped measurement core). Four plants (three-zone owner-like variants 4 and 5, one-zone large, small three-zone) x loss 0/10/15/20/30 percent x cones 04, 6, 10; sudden loss at firing 3 and a gradual set; firings 6 and 7 judged on the state shown before the firing. "Short" = 0.35 cone under, not finished, or more than 10 percent longer than the healthy firings of the same series. About 230 of the planned series finished (the long cone 10 series of the two big plants are partly missing); the numbers below are from those.

Sudden loss, 332 firings judged (hits / false / missed / quiet and fine):

| Rule | hits | false | missed | fine |
|---|---|---|---|---|
| plain: shown loss >= 15 and top > 80 percent of stated maximum | 120 | 21 | 111 | 80 |
| plain: loss >= 15, top > 90 percent | 61 | 8 | 170 | 93 |
| plain: loss >= 10, top > 80 percent | 146 | 32 | 85 | 69 |
| model: steady duty at top / (1 - loss) >= 1.00 | 87 | 13 | 144 | 88 |
| model >= 0.90 | 103 | 14 | 128 | 87 |

The model rule is not better than the plain rule (fewer hits for the same false alarms), so the plain rule is used: shown percent 15 or more, program top above 75 percent of the highest stated maximum of its heating zones (measured with 80; lowered to 75 on 2026-12-29 so that cone 04 at 1060 C on a kiln with a 1355 C maximum is inside: with 15 percent loss nearly all such firings of the owner-like kiln ran short or late; cost: more needless notices on small fast kilns). `start_table.py` counted a sudden loss in every zone (state "step") as "weaker", so the first two rows describe a notice that also shows for a step. 90 percent (the first guess) misses cone 6. No peak-temperature history is stored, so the stated maximum is the only reference. The text says "may". Limits: part of the "short" firings of the owner-like three-zone plant are short even when healthy (the sim plant misses cone 6 and 10), so the second table (loss made the difference) shows more false alarms.

States (review, `start_states_onezone.txt`, 222 series of two cone firings each: firing 1 healthy, firing 2 with the loss; "bad" = 0.35 cone or more under firing 1, more than 10 percent longer, or stopped by a fault):

| Loss | owner-like and large kiln, one zone of three | the same, all zones (also one-zone kilns) | small kiln (one zone or all) |
|---|---|---|---|
| 15 percent, cone 6 and 10 | 15 of 18 | 12 of 12 | 0 of 12 |
| 30 percent, cone 6 and 10 | 18 of 18 | 11 of 11 | 7 of 12 |
| 15 percent, cone 04 | 8 of 9 | 6 of 6 | 0 of 6 |
| 30 percent, cone 04 | 9 of 9 | 6 of 6 | 0 of 6 |
| no current | 27 of 27 (all end with a fault) | 18 of 18 (all fault) | 18 of 18 (all fault) |

One weak zone costs a large kiln as much as three, so the notice also shows for the states "one zone weaker" and "step" with 15 percent or more, when a named zone heats in the program (it exists, is a heater, has a relay and is not switched off). A zone without any current ("step", 100 percent) ends every firing, a cone 04 too, so there the text says "will probably not reach" whatever the program's top. That state is rare: a firing that ended with a fault is not used for the measurement, so it needs an element that fails late in a firing which still finishes. Open: cone 04 is 78 percent of a stated maximum of 1355 C and gets no notice on the owner-like kiln, although it takes 1.1 to 2.9 times as long there; 75 percent would include it, at the price of a needless notice on a small fast kiln.

Shown: dashboard line under the program choice for everybody who is logged in (`GET /api/profile` carries `heat_zone_mask` and `heat_zone_max_c`, because the zone list with the maximum is for administrators only), and one red line on the LCD profile page ("Elements weak: may fall short", "Zone 2 weak: may fall short", "Zone 2 no current: likely too cool"). Display only; no start code reads it. A kiln without current sensors gets no extra card text (it would be shown to every admin on every visit on kilns that have no sensors on purpose, and needs a new public JSON flag; the setup page already says it).

L9: after "Measure again" the published result is "measuring 0 of 6" while a zone is eligible (RAM only, no flash write). L8: a backup restore of another kiln deletes the element record before the zones are saved, and puts it back when that save fails (the old zones are then still on flash).
