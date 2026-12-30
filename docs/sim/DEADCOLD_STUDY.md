# DEADCOLD: a dead heating element from the start of a firing (study, 2026-12-26)

Measurement only. Host simulation (`sim_realexec`, the real profile executor and the Pico guards on the `ownerkiln2` plant, `docs/sim/REALEXEC_HARNESS.md`), no kiln access, no shipped code changed. Scratch harness changes and the rule prototypes are patch text or scripts only (`docs/sim/data/deadcold/`). Settings as in LOGTUNE2 (set L gains, guard 8 on at 150 C for 1800 s, max ramp 300 C/h, cone 04 = profile 14, cone 6 = profile 15, `RX_FAULT=dead` = the top zone's element delivers nothing). The rows are simulated; the plant above 954 C is extrapolated (`LOGTUNE2_STUDY.md`).

## The answer in plain words

1. **A dead top element from the start does not end the firing and does not trip a guard, as long as the zones have per-zone current sensors.** The firing stays in the first fast ramp, held by the ramp lock for 57.2 of 60 h, then sits at 981 C (target 1056.8 C) with every element on at full duty. It never reaches the hold, never ends. Heat work keeps adding (cone error of the bottom zone -0.71 at 60 h, -0.31 at 100 h, -0.04 at 150 h, so the over-fire limit of +0.35 is reached after roughly 200 h or more, extrapolated, if nobody stops it).
2. **Why no guard acts:** the two working zones show current, so guard 1 reads their stalled window as "heating works" (current relief, `thermal_guard.c:1086`); the dead zone is released by the weak-zone rule at 12.4 h, which marks it finish-short and "held by a peer", and guard 1 skips both for it (`thermal_guard.c:590`, `:1086`, `profile_executor_pid_tick.c:195`, `profile_executor_ramp_assist.c:536`); guard 4 never sees more than 41 C of lag (band 46 C). The plateau end (`profile_executor_relay_io.c:1952`) only runs from a guard trip, so nothing ends the firing.
3. **It is partly a harness artefact, and the artefact hid the one notice that does tell the user.** The "relay is on but no current flows" notice (G12, `profile_executor.c:533`) needs "K4 closed for 3 s", and that timer is only advanced by `watchdog_task_entry` (`profile_executor.c:3223-3228`), which the harness does not run. With the timer fed, G12 names the dead zone **208 s after the start (88 s after the fault)**, 37 s after the same fault at 600 C and 22 s after it at the hold start. So for the common case (per-zone sensors) the dead element is reported within a minute or two; what is wrong is that the firing then goes on for ever.
4. **With a shared sensor or none, nothing reports it and a dead zone ends in a FAULT:** guard 1 aborts the firing at 16.0 h (13.2 h of ramp lock first). The same abort hits a healthy weak element (50 %: 13.7 h; 25 %: 11.7 h), which is against "a weak kiln finishes short". No heat-only rule I tried (two prototypes) separates a dead zone from a weak or underpowered one without reporting healthy weak kilns.
5. **Recommendation (one rule, M): STALLEND.** When every driving zone has been at full duty under the ramp lock for 3 h and no zone's reading rose 2 C, the kiln has stopped climbing; finish short through the existing plateau-end path (text already on the dashboard and LCD). Replayed on all healthy ownerkiln2, one-zone, small, large and weak-0.6 rows: zero reports; it reports the dead-top firing at 27.3 h (60 h run) and every underpowered row (70, 50, 35 % power) that otherwise runs 80 h without ending. It does nothing for the per-zone-sensor kiln's early warning (G12 already does that) and nothing for the no-sensor dead zone before guard 1's abort at 16 h.

## 1. What really happens during the 60 h (cone 04, per-zone sensors, dead top element from 120 s)

Timeline (`data/deadcold/results/dead_start_ct_timeline.txt`, hourly rows of the trace):

| time | what the kiln and the user see |
|---|---|
| 0 to 2.0 h | candle: 60 C/h to 90 C then a 1 h hold. The top zone's duty is 0 for the first hour, so the dead element is invisible. G12 appears at 208 s (the zone's first relay-on). |
| 2.0 h | the 150 C/h ramp begins; the top zone's duty goes to 1.00 and stays |
| 2.64 h (9495 s) | ramp lock first held, mask = top only. Dashboard row "Ramp-lock held, waiting on Top" (`main_page.html:2702`); 170 s later the banner "Kiln is falling behind schedule ... normal ramp-lock behaviour, not a fault - the schedule is being stretched" (`main_page.html:3019`); LCD "Waiting on Top to catch up -- setpoint paused" (`ui_page_home_refresh.c:637`). This is the first visible hint without G12 and it says "not a fault". |
| 2.0 to 12.4 h | the shared setpoint creeps at the pace of the dead zone, which only follows its neighbours (15 to 22 C behind them). The ramp stretch uses its whole budget: planned lower bound 35004 s x 100 % |
| 12.37 h (44533 s) | weak-zone release (hold-back cap): the top zone is dropped from the lock. From now on guard 1 skips it |
| 12.4 to 24 h | bottom and middle at full duty lag the setpoint by 25 to 29 C and keep the lock held; the stretch gap cap keeps the setpoint at the lagging zones' lowest reading + 28 C |
| 24 h on | plateau at 981.3 / 981.3 / 971.9 C (true face), setpoint frozen at 1009.6 C, `dwell 0` (the hold never starts), every zone at duty 1.00, bottom and middle CT 14 A, top CT 0 A. Nothing changes until 60 h (and 150 h) |

State shown: "running", "ramping", segment 3 of 3. No trip, no finish-short notice. `RESULT trips 0`, `DIAG ramp lock 57.20 h`, `peakS 981 981 972`.

Which guard or rule should have acted, and why not:

| rule | file:line | why it does not act here |
|---|---|---|
| guard 1 (heating failed) bottom, middle | `thermal_guard.c:1086` | `g1ct_relief`: current flows with the relay on, so no failure |
| guard 1, top, before 12.4 h | `thermal_guard.c:1084` | rule (d) relief: duty >= 0.6 and climbing >= 0.2 C/min; the dead zone climbs on its neighbours' heat |
| guard 1, top, after the release | `thermal_guard.c:590`, `:1086`, `profile_executor_pid_tick.c:195` | `g1_held_by_peer` (a released zone counts as held although it lags) and `finish_short` (the released zone keeps its latch, `profile_executor_ramp_assist.c:536`) |
| guard 4 (drift) | `thermal_guard.h` band 46 C | lag at most 28 / 27 / 41 C (`DIAG`) |
| plateau end, finish short | `profile_executor_relay_io.c:1937`, `:1952` | only called from a guard trip; none occurs |
| G12 "no current" notice | `profile_executor.c:533` | **acts at 208 s once K4 is known closed**; advice only, by design (owner rule: never trips) |

## 2. Harness artefact or not

| suspect | verdict | evidence |
|---|---|---|
| K4-closed timer missing | **artefact, and it hid G12.** `watchdog_task_entry` (`profile_executor.c:3143`) feeds `k4_closed_s`; `sim_realexec` runs only `executor_task_entry`. Without it the notice can never appear: `NCNDBG k4_closed_s 0.0` for 3000 s. Scratch fix: advance `k4_seen`/`k4_closed_s` once a second (`patches/deadcold_harness_scratch.patch.txt`). | G12 at 208 s with it |
| fault before a start grace or baseline | not an artefact | guard 1 has no start grace; the top zone's duty is 0 until 1 h (candle), so a fault at 120 s and a dead element from the previous firing are the same input |
| CT model absent | not an artefact | CT per zone is on in the base rows (14 A, presence 3 A, stored normal 14 A measured); the zones 0 and 1 show 14 A, the top 0 A |
| one-zone rows did not carry the fault | **artefact of the old runs**: `RX_FAULT_ZONE` defaults to 2; rows below use `RX_FAULT_ZONE=0` | section 4 |
| start from hot (`RX_START_C`) | **artefact**: `RX_START_C` sets the tube chain only, not the plant's `ok4_t` nodes; a healthy 200 C start tripped guard 4 at 834 s. Scratch switch `DC_HOT_C` sets every node. | healthy hot rows finish at 8.0 h |
| no-sensor cone 6 rows trip healthy | not mine, a baseline fact: healthy `RX_NOCT=1` cone 6 firings of the nominal, high and as-run plant abort on guard 1 at 9.9 to 13.7 h (and as-run cone 04 on guard 3 at 0.4 to 0.9 h) with gains made for sensors on. These rows are listed, not used. | `results/healthy_rows.json` |

## 3. Per-zone sensors, a shared sensor, none (cone 04, dead top element from 120 s)

| sensors | first report of the dead zone | firing |
|---|---|---|
| one per zone | G12 notice 208 s | runs for ever (60 h, 100 h, 150 h rows), no trip |
| one shared by all zones (`DC_CTSHARED`, the executor's own test calls it "summed or overlapping" and answers `G3CT_NONE`, `profile_executor.c:371`) | none; the lag banner at 2.7 h says "normal" | guard 1 aborts, FAULT, 15.96 h |
| none (`RX_NOCT`) | none | guard 1 aborts, FAULT, 15.96 h |

Without a current reading the executor cannot tell the dead zone from a plateau (`profile_executor_relay_io.c:1932-1935`: "guard 1 without a sensor stays a fault, owner question open").

## 4. More rows (`data/deadcold/results/fault_rows.json`, `rows3_hot_long.json`)

| row | per-zone sensors | shared / none |
|---|---|---|
| 3 zones, dead from start | never ends (section 1); G12 208 s | abort g1 15.96 h |
| 3 zones, dead at 600 C (injected 20573 s) | G12 37 s later; abort g1 at 16.46 h | abort g1 16.02 h |
| 3 zones, dead at the hold start (injected 38157 s) | G12 22 s later; guard 4 trip 10.86 h | guard 4 trip 10.86 h |
| 3 zones, no-candle profile 98, dead from start | G12 162 s; never ends | abort g1 14.0 h |
| 1 zone, dead from start (`RX_FAULT_ZONE=0`) | G12 193 s; abort g1 0.80 h | abort g1 0.80 h |
| 1 zone, dead at 600 C (injected 20850 s) | G12 37 s later; guard 4 trip 6.07 h | guard 4 trip 6.07 h |
| weak 50 % from 120 s, 3 zones | no report, finishes 13.9 h, cone +0.05 / +0.12 / -0.10 | abort g1 13.7 h (FAULT on a healthy weak kiln) |
| weak 25 %, 3 zones | no report, finishes 21.2 h, cone -0.02 / +0.02 / -0.28 | abort g1 11.7 h |
| weak 50 % and 25 %, 1 zone | 50 %: finishes 12.3 h; 25 %: abort g1 14.5 h | both abort g1 (12.3 h, 14.5 h) |
| relay stuck open | same rows as "dead": the element draws 0 A and heats nothing; the harness has no separate contact model | same |
| start from hot 200 C, dead from 120 s (profile 98) | G12 162 s; abort g1 13.0 h | abort g1 12.8 h |
| start from hot 200 C, healthy / weak 50 % | finishes 8.0 h / 10.6 h | healthy 8.0 h |

A dead element at 600 C or at the hold start is reported by G12 in under a minute whenever the sensor is per zone; the guards then end the firing (guard 1 or 4, as a FAULT) at 16.5 h or 10.9 h, 11 to 10 h after the fault. The 120 s case is the only one that neither trips nor ends.

## 5. Owner rules and how the options meet them

| rule | G12 today | STALLEND (recommended) | heat-only dead-zone rules tried |
|---|---|---|---|
| stalled or weak kiln finishes short, no fault | notice only | yes: ends through the existing plateau end, "finished short instead of a fault" | rule B reports weak kilns |
| a momentary thermocouple drop never faults | not involved | not involved (readings must be valid all window) | not involved |
| never abort while one thermocouple works | advice only | finish short, not an abort | notice only |
| no stored normal current as a ratio | uses the absolute 1.5 A floor and "ever saw current or a measured normal exists", never a ratio | not used | not used |
| over-firing as bad as under-firing | n/a | ends the plateau instead of adding heat work for ever (cone -0.71 at 60 h, rising, over +0.35 after roughly 200 h) | n/a |
| no per-zone sensor: silent for autotune, but a dead zone told in a firing | cannot (no current) | tells it as "kiln could not climb", not as "dead" | cannot tell dead from weak |

## 6. Recommendation: STALLEND, size M

Rule (executor, advice-free end, uses only readings and duty, no model, no stored current):

> Ramp (not dwelling), `ramp_lock_held` for the whole window, every driving zone's duty at the rail (window mean >= 0.95; ride-through zones excluded), over the last **3 h** no driving zone's reading has risen by **2 C** or more, and the shared setpoint is more than **15 C** above the mean reading: end finished short through `finish_short_plateau_end`'s path (`WZR_PLATEAU_END`, heat off, notice already in `main_page.html` and on the LCD).

Size M: one state block in the executor tick (about 40 lines), reuse of the existing end and notice, a host test, a negative test, a doc row. Not built; replayed offline on the executor's own 10 s trace (`scripts/stall.py`, `evalA.py`; the replay checks the rule's condition on the trace, it does not run the end).

Measured (`results/ruleA_replay_table.txt`; window 3 h, rise < 2 C, gap > 15 C):

| set | rows | reports |
|---|---|---|
| ownerkiln2 healthy cold starts: brackets low / nom / high / as-run, cone 04 and 6, 3 to 4 seeds each (60 three-zone rows) and the one-zone default, cone 04 and 6, 3 seeds (12 rows); sensors per zone and none | 72 | **0** (a 90 min window reports the high bracket cone 6 at 14.7 to 17.1 h, a climb under 1.3 C/h, and that firing then finishes at 17.6 to 18.4 h: that is why the window is 3 h, which needs under 0.67 C/h and reports none) |
| nominal 3-zone and 1-zone at power 1.0, 1-zone at 50 %, small (x0.4) and large (x2) kilns on the cone 04 and the 300 C/h profile, weak 0.6 plant | 9 | 0 (all finish) |
| underpowered ownerkiln2 (70, 50, 35 % power on every zone) | 6 | 6, true: none of them ends in 80 h (cone -0.1 to -20) |
| dead top from the start, sensors per zone, 60 / 100 / 150 h | 3 | reported at 27.3 h (1.9 C in 3 h) |
| dead top from the start, shared or none | 2 | not reached (guard 1 aborts at 16 h first) |

Two heat-only dead-zone rules were also replayed and **not recommended** (`scripts/lowrail.py`): rule B "zone at the rail for 20 min, lagging the setpoint by more than the lock band, below 500 C" finds the dead zone at 2.9 h (1.0 to 3.7 h across the fault rows) but reports healthy kilns that cannot follow the ramp at full power (nominal plant at 300 C/h, 70 % power, 1 zone at 50 %, small and large kilns at 300 C/h, weak 0.6), because the bottom zone of the real plant lags at full duty. Requiring the zone to also lie 8 to 12 C below every peer (B2) does not remove them. Rule A with a 90 min window reports the healthy high-bracket cone 6.

## 7. Not covered

- Everything is simulated; the older plants were about 3 x too fast against the real kiln (cold rate 6 to 7 C/min); `ownerkiln2` is fitted to the real log and follows it within 5 C RMS. The slow tube-lag start (first response 137 to 227 s) is not a separate plant here: the `ownerkiln2` tube lag is the fitted one, and the low / high brackets and 35 % power rows stand in for slower kilns. A rule that depends on the 2 C per 3 h threshold needs a real slow-kiln check before it ships.
- STALLEND was not built, so the end itself (cone score after the end, status text, the trace after) was not run; only its condition was replayed.
- The shared sensor was modelled as "the executor refuses to attribute it" (`DC_CTSHARED`); a summed current with relay-edge attribution (a step of the sum at the zone's own relay edge) was thought through, not built or measured. It could name a dead zone without a stored normal and would be size L; not measured.
- Healthy rows with no sensors and cone 6 abort on guard 1 at baseline (section 2); not investigated.
- Relay stuck open is the same input as a dead element in this plant. One-zone cone scoring (`cone -17` for weak 50 %, one zone, finished) is the harness's bottom-section number and was not examined.
- The weak-zone release time (12.4 h), the hold-back cap and the shared-setpoint cap are read from the run, not varied.
- Heat runs and the real kiln: none touched.

Data and scripts: `data/deadcold/` (`scripts/` runner `dcrun.py`, rows `mkrows*.py`, replays `stall.py` `lowrail.py` `evalA.py`; `results/` all rows as JSON, the timeline and the rule table; `patches/` the scratch harness changes: K4 timer feed, `DC_HOT_C`, `DC_CTSHARED`, event print, and a guard 1 window debug print; extra profiles `results/extra_profiles_rxprof_lines.txt`). To rerun: apply `patches/deadcold_harness_scratch.patch.txt` and `logtune2/patch/logtune2_harness.patch` (its `test_profile_executor_prestart.c` part) in a scratch copy, build `sim_realexec` with `tools/build_host_tests.ps1 -Only sim_realexec -OutDir <scratch>`, copy the LOGTUNE2 gains into `<scratch>/g` (add the two extra profile lines to `L.txt` copies as `L97.txt`, `L98.txt`), run `scripts/dcrun.py <exe> <rows.json> <out.json> 12`.
