# Guard 1/2 false-trip study (g12study, 2026-12-20)

Data behind the ROADMAP rows. Host sims only, no hardware. Patch of the Phase 1 experiment: `g12_guard_experiment.patch` (not applied).

## Rule shipped
Guards 1 and 2 judge a window only when its AVERAGE commanded duty (duty / rail, time-weighted over every tick of that guard's own window) is at least 0.85
(`thermal_guard_input_t.duty_rail`, `THERMAL_GUARD_G12_AT_RAIL_FRAC`; window average since 2026-12-21, the first version judged the closing tick alone). Guard 2 applies it on arming (its first window) and on the second window (its own 120 s window). The sum restarts wherever the window does.

### Window average (2026-12-21, package attime follow-up)
Why: the closing-tick gate judged windows that were mostly below the rail. Owner-real bias 1.0 nominal and fast tripped guard 1 once each at 4.75 h and 4.68 h in the checkpoint hold of the all-zones autotune ("rose only -5.53C / -4.65C in 5.0 min"): zone 0 sat at duty 0.57 to 0.66 for two of the five minutes and the closing tick was 0.91. With the window average those two rows run to the end with no trip and the hours of the other 16 rows are unchanged (9.18 to 12.06 h, all DONE).
Fault rows measured against the closing-tick gate (stock plant, full default run; the real-rate run moves the same two rows by the same amount): a dead element (fixed60 plant, 600 C) is caught by the drift guard 31 s after guard 1 used to catch it; a half-power zone held at the peak is caught 600 s later (size_90min_3z 524 -> 1124 s, size_3h_3z 411 -> 1011 s; both still cut, peak 1003 / 1002 C, unchanged). Ruling (coordinator, 2026-12-21): the fault on those rows is a lack of heat, not an excess, and both rows are still cut at the same peak, so ten minutes later costs nothing in temperature or cone. The acceptance line is two guard windows for lack-of-heat rows only (600 s at the 300 s window these rows use; with the climb floor at its 900 s maximum it is 1800 s, and it scales with an operator progress window); no excess-heat fault row (welded relay, runaway, frozen thermocouple) moves at all (the stock-rate pins for those rows are unchanged).
Rail producers: `profile_executor_guard_duty_rail()` (boot-PI cap, 0.17 while no k' exists); autotune producers pass their fixed duty.

## Sweep (stock tube plant, tau(T))
| metric | base | gate |
|---|---|---|
| false g1/g2 trips (e3q, abort off / first) | 110 / 48 | 3 / 3 (all big_uncoupled@fitfail) |
| dead element detection | 976 s, true 554 C | identical |
| K4 open | 898 s, 553 C | identical |
| noisy blind TC 300 C ramp | 1003 s, 427 C | identical (stock rate only) |
| noisy blind TC 1150 to hold | 868 s, 1203 C | identical |

## big_uncoupled@fitfail
Genuine no-progress: reading falls 607 to 585 C over 160 s (supply walk) while duty climbs 0.65 to 1.0 against setpoint 615.8. Guard 1 trips at duty 1.000. Correct trip.

## Half-power zone (one of two elements open)
| preset | injected | gate | base |
|---|---|---|---|
| size_90min_3z | ramp | G4 drift 26874 s | same |
| size_90min_3z | hold | G1 1124 s | G1 524 s (two windows later, accepted) |
| size_3h_3z | ramp | no trip, run finishes short (964 C) | G1 475 s, true 308 C |
| size_3h_3z | hold | G1 1011 s | G1 411 s (two windows later, accepted) |
| small_tau30 | both | G6 at 1 s (preset artifact) | same |

On size_3h_3z the half-power zone keeps up with the ramp below 0.85 of its rail: not failing.

## Real-rate plant (KILN_TUBE_CTOT=66000, 3x slower; first response 218/189/198 s vs real 227/141/137 s)
| row | gate | base (KILN_G12_NOGATE=1) |
|---|---|---|
| dead element 600 C | G4 889 s | not rerun (stock: G1 976 s) |
| K4 open | G4 705 s | not rerun |
| noisy frozen TC, 300 C ramp, bare | G1 23722 s, true 771 C | G1 8422 s, true 445 C |
| noisy frozen TC, 1200 hold, bare | Pico S2 7961 s, true 1248 C | G1 1116 s, true 1197 C |
| noisy frozen TC, 1150 to hold | G1 928 s | G1 928 s |
| bare cone 6/10 holds | no false trip | false G1 x2 / x3 (4.4 h / 15.7 h) |

Flat-reading rule: tried and DROPPED from this package (2026-12-20). Idea: guard 1 does not judge a zone below 0.85 of its rail, so at the real kiln rate a noisy-frozen thermocouple (reading below the setpoint, duty never at the rail) ran for hours (real-rate ramp row 23722 s, true 771 C, then Pico S2). The rule: per 5 minute bin the mean reading more than 5 C under the mean effective setpoint, at or above 150 C, mean duty under 0.90 of the rail; six such bins (30 min), window mean duty at least 0.3, rise first bin to last bin under 1.0 C; unusable samples pause it, a ki gate (ki x 5 C x 1800 s >= 0.1) keeps a PI without an integral out. Real-rate frozen rows it caught (whole-run `KILN_TUBE_CTOT=66000`, delay s / true C): bare ramp 2522 / 347, tube ramp 2322 / 339, 1150 hold 928 / 1173 and 1108 / 1177, 1200 hold 1413 / 1199 and 1602 / 1204. Stock rate: unchanged (guard 1 at the rail first).

Why it was dropped: it false-trips a healthy real-rate firing. Tube tau(T) plant, real-rate bring-up gains, zone 1 at 16200 s: first-bin reading 610.4 C, last-bin 609.8 C (rise -0.66 C), effective setpoint 629.3 C, window mean duty 0.56 rising to 0.81 in the last bin; the same window is in every tube row of the real-rate pass ("false trips before = 1"). Explanation (5 minute bins, all three zones, `KILN_G12_DUMP=1`): this is a ramp-lock plateau, not a sensor fault. From 14100 s the schedule is held for the lagging zone 2 (ramp lock and auto-stretch on, setpoint creeping 593 to 625 C). All three zones go flat for 30 minutes at 601 to 610 C (true sensor-node temperature equals the reading: z0 607 to 610, z1 601 to 606, z2 587 to 599 rising slowly). The leading zones cut their duty from 0.94 to 0.30 to 0.40 while zone 2 runs at only 0.60 to 0.73, so the kiln as a whole gains almost no heat; zone 1's own extra power goes nowhere because its duty is throttled, not because its element is weak. At 16200 s the lock releases (lock 0, duty 0.79 to 0.99) and the ramp resumes at 12 C per 5 minutes. The run with the rule switched off (`KILN_G12_NOFLAT=1`) is bin for bin identical: the plateau ends only through the lock release. A frozen noisy ramp row at real rate shows the same shape (lock 1, stretch 1, setpoint held, the frozen zone 0 reading flat at 291 C while the peers sit at 290 to 305 C and fall), so duty, setpoint and peer movement cannot tell the two apart.

Candidates measured offline on every window of the tube study (stock pass and whole-run real rate; e3q produced no qualifying window at all, 0 of 0 healthy and 0 fault windows, so it adds nothing): C1 = another zone's mean reading rose 2.0 C or more first bin to last bin (single zone: C2), C2 = this zone's effective setpoint rose 2.0 C or more, C3 = C1 or C2. Healthy window that passes the base rule (rise under 1.0 C, duty at least 0.3): exactly one distinct window (reported 8 times), with peer rise +8.9 C and setpoint rise +12.7 C. C1, C2 and C3 all fire on it, by margins of 6.9 C and 10.7 C, so no threshold near 2 or 3 C separates it; the fault rows have peer rises of -55.9 to +7.8 C and setpoint rises of 0.0 to 2.6 C, so a threshold that excluded the healthy window (above 8.9 C peer, or an upper bound on the setpoint rise) would exclude the 1200 hold fault row (peer +7.8) and be tuned to this one window. Result under the package rule: no candidate has zero false fires, so the flat rule, its state, its input fields and its producer wiring are removed; the web headline is as on origin/dev. The noisy-frozen real-rate rows stay the documented gap (guard 1 at the rail, Pico S2), ROADMAP.

Not shipped (M2): judging a window only if every tick of it was at 0.85 of the rail. Measured against the closing-tick gate (stock plant): noisy frozen ramp 965 to 1865 s (bare) and 1003 to 1903 s (tube); 1150 hold 978 to 1878 s and 868 to 1768 s; half-power hold 524 to 2024 s and 411 to 1311 s (a fault row got worse by more than one window, which fails the acceptance rule). A 0.70 threshold still added 600 s to the half-power rows. Superseded 2026-12-21: the window-average gate (this package) is what ships; the half-power hold rows are two windows later and every excess-heat row is unchanged.

Autotune: the all-zones closed-loop phases (ramp, checkpoint, climb, settle, dwell) run in the executor and already pass `profile_executor_guard_duty_rail` as the rail (1.0, or the 0.17 bootstrap cold cap); only the fixed-duty producers pass their own duty. No phase needed a change. Pinned in `test_thermal_guard.c`: a zone settling at moderate duty and rising slowly is not tripped, the same zone at the rail with a dead element is.

## Later than origin/dev (G12-01, real-rate plant, 2026-12-21)
Same exe, KILN_TUBE_CTOT=66000, KILN_TUBE_PART=faults; "origin/dev" = KILN_G12_NOGATE=1 (the unmodified guards 1 and 2). Delay in seconds, true temperature at the stop.

| row | window-average gate | origin/dev guards |
|---|---|---|
| noisy frozen TC, 300 C ramp, bare | guard 1, 866 s, 345 C | guard 1, 8422 s, 445 C (unmodified guards, measured on the closing-tick commit) |
| noisy frozen TC, 300 C ramp, tube | guard 1, 951 s, 348 C | guard 1, 7204 s, 428 C |
| noisy frozen TC, 1150 C last ramp, bare | guard 1, 1031 s, 1177 C | guard 1 at the rail, same |
| noisy frozen TC, 1150 C last ramp, tube | guard 1, 994 s, 1177 C | guard 1 at the rail, same |
| noisy frozen TC, 1200 C hold, bare | Pico S2, 5553 s, 1227 C | guard 1, 1116 s, 1197 C |
| noisy frozen TC, 1200 C hold, tube (CT off / on) | guard 3, 5422 s, 1240 C / Pico S2, 5698 s, 1230 C | guard 1, 456 s, 1195 C |
| exact frozen TC (all three rows, bare and tube) | guard 7, 600 s, 333 / 1196 / 1167 C bare, 332 / 1201 / 1167 C tube | same |
| half-power size_90min_3z, hold at the peak | guard 1, 1124 s, 1003 C | guard 1, 524 s, 1003 C |
| half-power size_3h_3z, hold at the peak | guard 1, 1011 s, 1002 C | guard 1, 411 s, 1002 C |
| half-power size_3h_3z, 300 C ramp | no trip, finishes short (964 C) | guard 1, 475 s, 308 C |

Real rate (`KILN_TUBE_CTOT=66000`, same exe, built code, 2026-12-21). The window-average gate judges the mid-ramp noisy frozen reading at real rate (the zone runs at the rail there, the window average is above 0.85), so it is now stopped by guard 1 at 866 / 951 s and 345 / 348 C; the earlier closing-tick table (23722 s / 771 C and 21604 s / 746 C) no longer applies. The two mid-ramp rows are pinned in `sim_tube_study.c` (guard 1, 3 percent + 20 s, +15 C) behind the real-rate env: `KILN_TUBE_CTOT=66000 KILN_TUBE_PART=faults sim_tube_study.exe` (about 25 min; the default run pins the stock-rate rows). The 1200 C hold noisy frozen rows are the known gap (a ESP guard 3 or the Pico stops them, true 1227 to 1240 C). Half-power hold rows: two guard windows later (lack of heat, accepted).

Gate input: a follow-up commit (the attime package) changes the gate from the closing-tick duty to the window-average duty (same 0.85), because a window in which the zone ran at 0.57 to 0.66 duty for two of five minutes was judged since the last tick was at 0.91.


## Tube without a model: 600 s climbing-window floor (frozentc, 2026-12-21)
Guard 1's climbing branch and the relay-stalled check take the climbing window from `progress_window_s`, then `wrong_dir_window_s`, then `PROGRESS_WINDOW_S` (300 s), lifted to `climb_window_floor_s` when that is larger. The floor was 0 without a stored model. It is now `max(derived, CLIMB_WINDOW_FLOOR_TUBE_S)` (600 s, next to `CLIMB_WINDOW_FLOOR_MAX_S`) when a tube is declared (`tc_sheath_tau_s` > 0) and no operator window is set (`thermal_guard_climb_window_floor_s`), with or without a stored model; a bare zone keeps its derived floor (0 without a model); an explicit operator `progress_window_s` switches the tube floor off. Numbers and the false-trip rows: `docs/sim/FROZENTC_STUDY.md`. During an all-zones autotune run the bring-up, climb, checkpoint and dwell are executor runs with `ff_enabled` forced false, so every tubed zone gets 600 s there. The all-zones relay phase (`autotune_engine_allzones_relay.c`) uses its own floor, `clamp(60 + tau_climb, 120, 900)`. The single-zone STEP / RELAY engine (`autotune_engine.c:97-101`) calls the derive helper directly and does not inherit the floor.
