# Ride-through over-fire study ("rtfall", phase 1: measure and explain, 2026-12-21)

> Note 2026-12-22: the summed 900 s ride-through cap built from this study (rtlimit, section 13) was removed by owner decision ("no cap, use the working thermocouple"). The measurements below stand; the "with the limit" rows describe behaviour that no longer exists, the "as built" rows are the current behaviour.

Question: a zone thermocouple that is lost or falls 200 C low enters ride-through (the zone copies a neighbour's duty scaled by the stored model). The real
executor harness (`sim_realexec.c`, docs/sim/REALEXEC_HARNESS.md) shows the top zone ending 70 C above the others with nothing measuring it. Why, how wide is
it, what protects the kiln, what could be done. No production file was changed. Everything here is the REAL executor code on the owner_real tube plant
(3 zones, tube tau 60 declared, noise 0.3 C, power divided by the CT rise), one firing per process, rehearsal gains and stored model (RX_FILE from the
`rehearse` part, files copied unchanged from the other agent's output: R_0_1 nominal, R_1_1 fast, R_2_1 slow, plant x1). Zone order everywhere: bottom,
mid, top = code zones 0, 1, 2. The mid zone reads the safety board's thermocouple (J7).

Raw data: `docs/sim/data/rtfall_matrix.csv` (504 fault rows plus 6 undisturbed rows, 10 variants: the harness as given, the harness with the production
K(T) model, and every candidate). Harness changes (test side only): `firmware/KilnFW/App/test/sim_realexec.c` (fault switches, tick logs, candidates) and a
three-line hook in the `zone_model_at` stub of `test_profile_executor_prestart.c` (default NULL, so that test is unchanged).

## 0. Harness fidelity finding (read first)

The prestart stub `zone_model_at()` (test_profile_executor_prestart.c:1449) is a passthrough that ignores the temperature. The production function
(`drivers/persist/zones_config_accessors.c:3106`) applies the loss model, `zone_cfg_model_at()`, so K(T) moves with temperature. Every consumer of the model
(feed-forward, the ride-through ratio) therefore sees a constant K in the harness as given. `RX_MODELAT=1` installs the production body (same
`zone_cfg_model_at`, built from the RXZ loss fields). Result: the headline row moves from +4.54 to +4.86 cone (1287 to 1292 C), the undisturbed baseline moves by at
most 0.03 cone, and the 504-row picture is the same (section 2). Both variants are in the CSV ("stub" and "KT" columns). Numbers below are the harness as
given unless marked K(T).

Also: the undisturbed hold-10 cone 6 row is itself +0.64 to +0.77 cone on the nominal and fast plants (known systematic gap of the harness, docs/sim/REALEXEC_HARNESS.md),
so "outside +/-0.35 cone" is already true of the baseline; the table shows the change against the same plant's undisturbed row as well.

## 1. Mechanism (nominal x1, cone 6 hold 10, top zone, reading stepped 200 C low when the true field first reaches 600 C)

Reproduced exactly: injected at 13797 s (3.83 h), finish 9.321 h, no trip, cone +0.28 / +0.31 / +4.54, true peaks 1215 / 1220 / 1287 C.

Tick account (`RX_TICKLOG=13790,13822`):
- 13797 to 13811 s: the reading falls from about 590 to 391 C (200 C in one sample). `tc_hold_threshold_c` (tc_reading_hold.c:13) is max(50 C, 200 x natural cooling rate x 5 s), 50 C
  here (the stored model exists); the zone's value is the highest trusted value of the last 5 s (TC_HOLD_WIN_S), so the fall is 200 C, above the threshold,
  and the other channels did not fall, so it is not "shared" (a lid). The hold (tc_reading_hold.c:120-122 and the not-yet-expired branch below it) serves the last trusted value, so the PID
  keeps seeing about 595 C for 15 s (TC_HOLD_S, tc_reading_hold.h:33). The top zone's PID duty is 0.604 to 0.644 and rising (the setpoint is rising), the relay is
  on for part of the window.
- 13812 s (+15 s, hold spent): trigger B accepts the low reading and raises the `dropped` latch (tc_reading_hold.c:160-161). `ridethru_tc_hold_tick` sees the latch, the zone is
  not a J7 zone, so `ridethru_try_enter` runs (profile_executor_ridethru.c:269, :114): at least one other heating zone has a working reading, so the zone enters with
  `rt_by_fall` true and `rt_last_duty` = the PID duty (0.644). Entry path: fast fall (trigger B), not the invalid-reading path.
- In the same tick `ridethru_pass1` (profile_executor_ridethru.c:173) takes over: neighbour = `ridethru_pick_neighbor` (:190), the lower index first, so the
  mid zone (zone 1). Ratio = `ridethru_ratio_clamp(u_hold_top, u_hold_mid)` (:151, :33), where u_hold = (setpoint - ambient) / K from the stored model; with the stored
  K 2095.8 (top) and 2436.5 (mid) that is K_mid / K_top = 1.163, inside the clamp 0.5 to 1.5. Duty = `ridethru_duty(mid z->duty, 1.163)` (:204, :42), capped at 1.0, rendered by
  the same `heater_output_duty` (:210). The window payback (rtct) never engaged (`owed` 0 all run: no CT evidence in the harness). First ride-through duty 0.563 = 0.485 x 1.163,
  a 13 percent step down from the PID's 0.644 (the PID had been running at 1.33 times the mid zone's duty).
- The zone stays in ride-through to the end: the recovery needs the reading within 75 C (TC_HOLD_RECOVER_BAND_C) of the working neighbours' median for 30 s, and the
  reading stays 200 C low. The "0.5 h" in the report is not what the harness shows: the flag is set at +15 s (first timeline row at +0.03 h shows `rt 001`); I could not reproduce a 0.5 h entry.
- True top minus mid temperature: +3 C at 600 C (honest run +3.6), +17 C at 850 C, +44 C at 1070 C, +72 C at the end. Growth is steady, no event.

Why the top runs ahead. The ride-through duty is not computed from duties inflated by the PID (the PID's duty is not used at all after entry). It is the
neighbour's instantaneous PID duty times a CONSTANT ratio from the stored model. Three terms add up (duty = the zone duty field, on = the share of ticks the relay is on; windows of 900 s,
top over mid, `RX_DUTYLOG`):

| setpoint C | honest closed loop: duty ratio / on-time ratio | ride-through: duty ratio / on-time ratio | true top minus mid C |
|---|---|---|---|
| 544 | 1.28 / 1.29 | 1.28 / 1.29 (not yet in ride-through) | 2.6 |
| 619 | 1.26 / 1.29 | 1.19 / 1.27 | 2.3 |
| 769 | 1.16 / 1.20 | 1.16 / 1.34 | 8 |
| 919 | 1.15 / 1.27 | 1.16 / 1.44 | 28 |
| 1031 | 1.15 / 1.24 | 1.16 / 1.48 | 43 |
| 1120 | 1.12 / 1.24 | 1.16 / 1.52 | 50 |
| 1210 | 1.09 / 1.19 | 1.15 / 1.54 | 71 |

1. The stored model ratio is a constant 1.163 (the harness stub; with the production K(T) it climbs from 1.14 at 620 C to 1.18 at 1210 C), while what the closed loop
   actually needs falls from 1.26 to 1.09 (the top zone loses relatively less heat at the hot end). At the hot end the ratio is 6 to 9 percent too high.
2. The neighbour's `duty` is a PID output, not delivered power. The mid zone's PID output swings 0.56 to 0.72 inside one 60 s window, phase locked to its own
   PWM window, and `heater_output_duty` latches the on-time at the first tick of a window (heater_output.c:106). The mid zone latches at the low point of its own
   swing (tick log: mid window starts 20020 s at duty 0.589 while the same swing is at 0.715 twenty seconds earlier), so its relay is on 0.07 to 0.13 LESS than its reported duty
   at high temperature even in the honest run (on minus duty: mid -0.12, top -0.06 at 1195 C; its PID integral absorbs that). The follower's window is
   staggered by 20 s, so it latches the neighbour's duty at a high point: top on minus duty is +0.07 to +0.10 in ride-through. Net: top on-time over mid on-time is 1.54 where the
   honest loop needs 1.19.
3. No feedback of any kind: the error of a few percent integrates over 5.7 h (3 h above 600 C). 29 percent too much heat at the hot end is 70 C.

Evidence that terms 1 and 2 are the whole story: replacing, in the plant drive only, the production ride-through output by (60 s mean of the neighbour duty) x
(model ratio) lowers the top result from +4.54 to +2.90 cone (term 2 removed, term 1 left); with ratio 1.0 it gives -0.39 cone (1214 C), i.e. the neighbour's smoothed duty
is nearly right for the top zone on its own.

The model ratio is also wrong in other zones, with either sign: bottom copies mid with K_mid / K_bottom = 0.98, but the honest bottom duty is 1.33 to 1.6 times the mid duty
(the bottom zone loses more heat). Bottom ride-through therefore under-fires at 600 C (cone -1.43; K(T) -2.59) and over-fires when entered at 1000 C (+0.88; the 1000 C K(T) row -0.26).
The mid zone (J7) copies the BOTTOM zone, which is the weak zone at duty 0.9 to 1.0: mid over-fires +4.22 cone (1276 C; K(T) +5.05, 1292 C).

## 2. Scope (all on the real executor; full matrix in the CSV)

Matrix: 7 fault types, 3 zones, 3 injection moments (true field 600 C, 1000 C, setpoint 10 minutes before the peak), 3 plants, 2 profiles (cone 6 hold 10
min, peak 1212.8 C; cone 10 plain hold 0, peak 1285 C); the mid zone twice (Pico not ready, Pico ready). 504 fault rows. Fault types: permanent OPEN
(`open_perm`), permanent false-low step of 50, 100, 200 C (`step50`, `step100`, `step200`), a -200 C step that recovers after 60 s (`step200_60s`) and after 600 s
(`step200_600s`), a 300 s OPEN dropout (`open_300s`).

Mid zone, what the harness models. Default (Pico not ready, `RX_J7PICO` unset): `ridethru_j7_pico_ready()` is false (no DRDY provider, no safety link in the stubs), so a J7 loss
faults at the third invalid read after the hold (G7, all zones, abort at +17 s, cone -70 at 600 C: the pre-j7ride behaviour). `RX_J7PICO=1` installs a DRDY provider on the harness bus and a non-NULL link
with peer protocol 20, so `ridethru_j7_pico_ready()` is true and OPEN on J7 rides through ("Pico ready" rows, marked `*` below). Either way a false-low STEP on the J7 zone is not detected as a fall
(`!ridethru_zone_uses_j7`, profile_executor_ridethru.c:269): the PID chases the wrong reading. The Pico side is not modelled.

Worst rows (finished firings only; true peaks in C; target = profile peak; "*" Pico ready; K(T) = production model body):

| plant, profile | fault, zone, when | cone bottom / mid / top | true peak bottom / mid / top | note |
|---|---|---|---|---|
| fast, cone 10 | step100, mid, 600 C | -0.08 / +7.59 / -0.06 | 1285 / 1387 / 1288 | no ride-through, PID chases the 100 C error, no trip, +102 C |
| fast, cone 10 | step100, top, 600 C | -0.08 / -0.06 / +7.57 | 1285 / 1289 / 1385 | ride-through, +100 C |
| fast, cone 10 | step100, bottom, 1000 C | +7.14 / +0.09 / +0.05 | 1385 / 1289 / 1288 | ride-through, +100 C (K(T): +0.92, 1300 C) |
| nominal, cone 6 | step100, top, 600 C | +0.00 / +0.03 / +6.03 | 1215 / 1220 / 1314 | +101 C over the plan, 1314 C |
| nominal, cone 6 | step100, mid, 600 C | -0.05 / +6.03 / -0.04 | 1214 / 1316 / 1218 | no ride-through, no trip |
| nominal, cone 6 | open_perm, mid*, 600 C | +0.26 / +4.22 / +0.27 | 1215 / 1276 / 1218 | K(T) +5.05, 1292 C |
| nominal, cone 10 | open_perm, mid*, 600 C | +0.03 / +4.67 / +0.04 | 1285 / 1342 / 1287 | K(T) +6.10, 1362 C |
| nominal, cone 6 | step200, top, 600 C | +0.28 / +0.31 / +4.54 | 1215 / 1220 / 1287 | the reported row (K(T) +4.86, 1292 C) |
| nominal, cone 6 | open_perm, top, 600 C | +0.26 / +0.29 / +4.51 | 1215 / 1220 / 1287 | OPEN gives the same as the step |
| nominal, cone 10 | step200, top, 600 C | +0.02 / +0.04 / +5.39 | 1284 / 1288 / 1350 | +65 C over |
| nominal, cone 6 | step50, mid, 600 C | +0.70 / +3.81 / +0.70 | 1216 / 1268 / 1219 | under the 100 C fall threshold: undetected |
| nominal, cone 6 | step50, top, 600 C | +0.32 / +0.34 / +3.43 | 1215 / 1220 / 1267 | undetected, no trip |
| nominal, cone 6 | step200, bottom, 600 C | -1.44 / +0.49 / +0.46 | 1206 / 1219 / 1218 | under-fire (K(T) -2.59) |
| nominal, cone 6 | open_perm, mid, 600 C (Pico not ready) | -70.4 / -70.2 / -70.2 | 596 / 602 / 600 | G7 abort at +17 s, whole firing lost, safe |
| nominal, cone 6 | step200, mid, 600 C | -68.5 / -58.9 / -68.2 | 599 / 670 / 605 | G4 drift abort at about +600 s, safe |

Counts over the 504 fault rows: 326 finished, 178 ended by a trip (safe aborts, a lost firing). Of the 326 finished rows, 109 have a true peak more than 15 C above the profile peak, 240 have a
zone outside +/-0.35 cone (the baseline itself is outside on the nominal and fast plants for cone 6 hold 10, so this count overstates) and 145 differ from the same plant's undisturbed row by more than
0.35 cone. Finished rows by fault and zone (harness as given), maximum cone / maximum true excess over the profile peak / rows over +15 C:

| fault, zone | rows | finished | trip | max cone | max C over peak | rows over +15 C |
|---|---|---|---|---|---|---|
| open_perm, bottom | 18 | 18 | 0 | +2.85 | 45 | 6 |
| open_perm, top | 18 | 18 | 0 | +5.87 | 77 | 11 |
| open_perm, mid, Pico ready | 18 | 18 | 0 | +5.88 | 80 | 14 |
| open_perm, mid, Pico not ready | 18 | 0 | 18 | abort | | |
| step100, bottom or top | 36 | 35 | 1 | +7.57 | 104 | 17 |
| step100, mid | 36 (2 variants) | 8 | 28 | +7.59 | 105 | 8 |
| step200, bottom | 18 | 18 | 0 | +2.88 | 45 | 6 |
| step200, top | 18 | 18 | 0 | +5.86 | 78 | 11 |
| step200, mid | 36 | 0 | 36 | abort (G4 at about +600 s) | | |
| step50, any zone (mid counted twice) | 72 | 34 | 38 | +4.31 | 57 | 31 |
| step200 recovering after 60 s / 600 s, bottom or top | 72 | 71 | 1 (G5) | +0.87 | 20 | 2 |
| open_300s, bottom or top | 36 | 36 | 0 | +0.82 | 16 | 1 |
| open_300s, mid, Pico ready | 18 | 16 | 2 | +0.76 | 20 | 2 |

Reading the table: every permanent loss of a non-J7 thermocouple that survives the hold ends in ride-through; 6 of 18 (bottom), 11 of 18 (top) and 14 of 18 (mid, Pico ready) OPEN rows finish more than 15 C over the profile peak; the sign of the error follows the ratio error of that zone and temperature. Cone result depends on WHEN: a loss at 1000 C or 10 minutes before the peak costs less than at 600 C
(top step200 pre-peak: +1.11 cone, 1246 C), because less time is left to integrate the error. Recovering faults (60 s, 600 s step, 300 s OPEN) on bottom or top are nearly harmless: the cone differs from the same plant's undisturbed row by a median 0.02 and at most 0.38 (fast, cone 6, 300 s OPEN on top at 600 C), the peak by at most 13 C.
The false-low steps of 100 C and 50 C are the worst on the J7 zone and on any zone below the 100 C threshold, because the PID itself closes on the wrong reading.
The K(T) variant has the same shape (maximum +7.6 cone, 104 C over; mid Pico-ready OPEN +7.45, 97 C); one row flips sign (step50 bottom 600 C: trip in the stub variant, +3.10 cone in K(T)), so marginal rows are not stable.

## 3. Earlier studies versus the real executor

docs/sim/TC_DROP_STUDY.md (hand mirror, sim_tube_study.c) tested permanent loss only on the BOTTOM zone (OPEN, stale, -200 C / ambient step at 300 C ramp, 900 C ramp, peak hold, 1250 C): ride-through at 3 to 17 s,
no fault, cone +0.3 (ramp), +0.02 (hold), +0.08 / +0.11 (1250 C), peak 1223 C. It never ran a permanent loss on the TOP zone, and its J7 rows are faults (pre-j7ride) or 5 to 300 s dropouts
(docs/sim/REHEARSAL_2026-12-21.md section C and the J7RIDE follow-up: cone change at most 0.13). Real executor, same zone and kind: bottom open_perm +1.01 (pre-peak), +0.90 (1000 C) and -1.43 (600 C) cone for
cone 6 hold 10 nominal, up to +2.85 and -1.72 over all plants; i.e. the mirror's "no problem" for the bottom zone is not reproduced (an order of magnitude more error, either sign), and the
other two zones were not studied. Short faults roughly agree: dropouts of 300 s and steps recovering after 60 s or 600 s change the cone by a median 0.02 and at most 0.38 (the mirror: at most 0.13). So the earlier claim for a permanent loss does not
hold in the real executor; the earlier claim for momentary loss does. The over-fire is NOT specific to the false-low step: permanent OPEN gives the same result (top +4.51 vs +4.54). What the step adds is the detection
gap (steps of 50 C and any step on J7 are not ride-through at all and over-fire by the step size). Why the mirror was optimistic is not isolated; likely the mirror's relay is a continuous or window-mean duty (no
latched-window sampling of an oscillating neighbour duty) and bottom/mid had a matched ratio; I did not run the mirror.

## 4. What protects the kiln today in the bad rows

- A ride-through zone has no ESP guards of its own: `ridethru_guards_run` is false (profile_executor_ridethru.c:315, used at profile_executor.c:2535), so guards 1, 2, 4, 5, 6, 7 never look at it; only the CT path of guard 3 runs
  (and the harness has no CT evidence). Guard 5 (max temperature) on the ride-through zone runs only when its reading is valid (`ridethru_maxtemp_trip`, :378): an OPEN zone has no value; a stepped zone reads 200 C low
  (1087 C against a 1300 C limit), so it never reaches it.
- Guard 4 (drift) on the OTHER zones sees nothing: their own temperature is on setpoint (peaks 1215 / 1220 C). Guard 1 (heating failed) on the other zones: they heat normally.
- Guard 8 cross-zone: off by default (`cross_zone_max_delta_c` 0, thermal_guard.h:103-112); and even on, its peers exclude ride-through zones (`peer_ok`, profile_executor.c:1505), so it cannot compare the zone it should.
  The harness has it off; I did not run it on.
- Where guards DO fire: J7 step of 200 C (and 100 C when the error exceeds the guard 4 band for 600 s): G4 drift at about +600 s, whole run aborted (safe). Step 50 on bottom: G1 at +15 min (stub variant; the K(T) variant finishes it +3.10 cone instead). Pico-not-ready J7 OPEN: G7 at +17 s.
- Pico (SaftyFW, reasoned from `safety_guards.c`, model not linked): S1 compares the hottest WORKING thermocouple with the absolute ceiling (:280-305), S2 the hottest working thermocouple with the max setpoint + 75 C for 120 s (:263); a ride-through
  zone's thermocouple is OPEN or reads low, so it is not the hottest working one; the working zones read 1218 to 1220 C. The Pico does not trip in any ride-through row (true 1287 to 1387 C on a zone whose thermocouple
  does not show it). For a J7 step the Pico's own thermocouple is the stepped one, reading 100 or 200 C low; S1 would only trip when that false reading reaches the ceiling, i.e. when the true zone is about 100 C higher still
  (not reached in the 1387 C row; I did not model the ceiling value).

## 5. Candidates (prototyped in the harness plant drive only; `RX_CAND`, `RX_CAND_N`; the production executor still runs and its output is replaced for a ride-through zone)

Tested on the full matrix (stub variant; K(T) for two of them). Columns: permanent OPEN or step of 100 or 200 C on bottom or top (108 rows): finished rows, aborts, worst cone, worst true excess over the peak, rows over +15 C. "Momentary" = the 108 recovering rows (60 s and 600 s step, 300 s OPEN, bottom or top): number of aborts (the as-built run has 1, a G5 at 600 s).

| candidate | permanent loss, bottom or top (108 rows) | OPEN only, top (18 rows) | momentary: aborts (of 108) | mid (Pico ready) OPEN, 18 rows |
|---|---|---|---|---|
| as built | 107 finished, +7.57 cone, 104 C over, 51 rows over +15 C (under-fire down to -1.75) | +5.87 cone, 77 C | 1 | +5.88 cone, 80 C |
| 1. ratio from the pre-fault duty history (600 s before the fault) on the 60 s mean neighbour duty | WORSE: +13.76 cone, 187 C | +6.84, 92 C | 0 | +2.0 / -3.67, 24 C, 2 aborts |
| 2. model ratio on the 60 s mean neighbour duty (removes only term 2) | 108 finished, +7.58, 104 C, 32 rows (under-fire to -2.85) | +4.37, 59 C | 1 | +5.17, 72 C (K(T): top +4.57) |
| 3. ratio 1.0 on the 60 s mean neighbour duty ("copy the neighbour") | 108 finished, +2.57 cone, 15 C over, 2 rows over +15 C (under-fire to -2.35) | +1.58, 15 C | 0 | +5.17, 71 C (still: weak neighbour) |
| 4. abort when a FALL-entered ride-through lasts 300 s | 36 finished (the OPEN rows unchanged), 72 aborts; worst of the finished rows is the OPEN one | +5.87 (OPEN unchanged) | 36 (the 600 s steps; the 60 s and the 300 s OPEN are unaffected) | unchanged |
| 5. abort when ANY ride-through lasts 900 s | 12 finished, 96 aborts, worst +0.54 cone, 19 C | +0.52, 19 C | 1 (as built) | 16 aborts, +0.62, 23 C |
| 5b. same, 1800 s | 25 finished, 83 aborts, +7.57 cone, 104 C (rows entered with under 30 min to the peak) | +0.91, 30 C | 1 | 14 aborts, +0.84 |
| 6. fall-entry that discards the PID's last seconds | not prototyped: the hold already keeps the PID on the trusted value for 15 s and the duty is replaced at entry (13 percent step down), so the PID's last seconds are not what the zone runs on afterwards | | | |

Candidate 3 is the winner on over-fire for non-J7 zones but only by coincidence of this kiln (top needs about 1.1 of the mean mid duty, bottom needs 1.3, so bottom under-fires by up to 2.35 cone) and it is not a rule; for the mid
zone, copying the weak bottom zone's duty over-fires whatever the ratio. A copy rule cannot be safe in both signs because the true ratio drifts by 15 percent over the firing (section 1). Candidates 4 and 5 remove the over-fire by converting it to an abort (under-fire, safe stop; the load is lost); 4 keeps every
momentary row except the 600 s step (a false-low step lasting 10 minutes is not momentary), 5 keeps all momentary rows up to 900 s; the cost of 5 is that a permanent single-thermocouple loss anywhere in a ramp ends the firing
15 minutes later (owner rule: a momentary drop never faults; 15 minutes is a judgement call). Candidate "fault instead of ride-through for a step with a still valid reading" is candidate 4 with N = 0; N = 30 s (`matrix_c4z`, in this study's
scratch only) faults even the 60 s recovering step rows (36 of 36), which the owner rule forbids, so N must exceed the recovery time one wants to ride out.

Not prototyped: (a) a temperature-dependent ratio from the loss model on both sides (the production `zone_model_at` already does this, section 0: the ratio then moves the wrong way for the top zone, 1.14 to 1.18 while the loop needs 1.26 to 1.09, so it is not enough);
(b) a model observer anchored on the neighbours' readings that bounds the unobserved zone's temperature estimate (needs a forward model, not a duty copy; would give a real bound, cost: new code in the executor); (c) offset-corrected closed loop on a false-low reading (valid for a pure
offset only; a shorted thermocouple reads a different temperature, not an offset).

## 6. Not run

Pico guard model (not linked); CT evidence (no per-zone CT in the harness, so the rtct forced window never opens; it removes on-time and repays it, not modelled); guard 8 switched on; the fixed ceiling values of the real kiln; plants x1.5; pause and resume during
ride-through; more than one fault per firing; the hand mirror re-run of the top-zone permanent loss; candidates on the K(T) variant other than 2 and 3 (matrix columns KT_c2 and KT_c5); a zone count other than three; ratio clamp variations; one-zone kiln.

# Phase 2 (2026-12-21): error growth, options A / B / C, guard 8, evidence for a blind zone

All rows: K(T) model variant (`RX_MODELAT=1`), permanent OPEN, mid with `RX_J7PICO=1`, true field of the blind zone at 200 / 600 / 900 / 1100 C or setpoint 10 minutes
before the peak, 6 plants (nominal / fast / slow, x1 and x1.5 through the CTOT in each RX_FILE), cone 6 hold 10 and cone 10 plain: 180 rows, 177 entered ride-through (3 slow rows
never reached the point). New harness switches: `RX_FAULT_AT` list as above, `RTERR` line (true blind minus mean of the two measuring zones at 1, 2, 5, 10, 15, 20, 30, 60 min after entry, and the
same at the injection tick), `RX_CAND=7` (option B), `RX_CAND_SUM=1` (summed ride-through time for candidate 6), `RX_XZONE=<C>` (guard 8 on; stub in the prestart file, default off).

## 7. Item 1: how fast the blind zone leaves the measuring zones (change since the injection tick, C; true blind minus mean of the two measuring zones)

| minutes in ride-through | rows | worst plus | worst minus | median |
|---|---|---|---|---|
| 1 | 177 | +16.9 | -35.6 | +0.4 |
| 2 | 177 | +15.5 | -22.4 | -0.4 |
| 5 | 177 | +37.4 | -27.9 | -2.5 |
| 10 | 169 | +50.5 | -26.4 | -2.1 |
| 15 | 165 | +57.0 | -32.1 | -1.3 |
| 20 | 164 | +70.4 | -38.3 | -1.0 |
| 30 | 152 | +82.3 | -46.9 | -4.5 |
| 60 | 148 | +130.9 | -80.7 | -3.2 |

(Rows shrink with elapsed time because the firing or the peak ends first.) By zone at 10 / 20 / 60 min, worst plus / worst minus: bottom +5.6 / -20 , +11 / -38, +16 / -81 (it under-fires: the model ratio is 0.98, the loop needs 1.3
to 1.6); mid (copies the weak bottom zone) +50 / +70 / +131, never negative (median +22 / +30 / +55); top +15 / +22 / +45 and -26 / -30 / -40.
Longest ride-through that keeps the blind zone within 10 C of where it was relative to the measuring zones, in every row: under 1 minute (15 of 177 rows are already beyond 10 C at 1 minute, 46 beyond 5 C); the
first exceedance by position and moment is 1 to 2 minutes for every cell except bottom and top at 200 C and bottom pre-peak (5 minutes). The 0.2 cone criterion is not met by any time: the final blind-zone cone error versus the undisturbed
row, as built, is -12.6 to +7.3 for a loss at 200 C, -11.8 to +7.3 at 600 C, -9.7 to +7.2 at 900 C, -6.3 to +6.5 at 1100 C and -0.38 to +2.5 for a loss 10 minutes before the peak (the ride-through is integrated over the rest of the firing wherever it starts).
Cone work below about 700 C does not accrue, but the deviation does carry forward, so a longer N below 700 C is not supported (see A).

## 8. Option A: abort when a ride-through exceeds N (`RX_CAND=6`; counts over the 180 permanent rows; 216 recovering rows per N)

| N | rows finishing | worst blind cone on finishing rows (plus / minus) | worst blind true excess over the plan peak, finishing | worst blind true excess over the plan peak at an abort | recovering dropouts that abort |
|---|---|---|---|---|---|
| as built | 175 of 180 | +7.47 / -12.6 | +108 C (blind 104 C above the hottest measuring zone; 101 rows more than 10 C above) | 15 C (5 G1 trips) | 20 (the J7 steps, G4, as built) |
| 300 s | 3 of 180 | +0.28 / -0.59 | -29 C (the 3 rows are entered near the end) | 22 C | 300 s OPEN: all 72 abort (it is as long as N plus the hold), 60 s step 0, 600 s step 68 |
| 600 s | 11 of 180 | +0.80 / -0.59 | +28 C | 28 C | 300 s OPEN 0, 60 s step 0, 600 s step 68 |
| 900 s | 15 of 180 | +0.80 / -0.59 | +28 C | 29 C | 0, 0, 20 (the as-built J7 G4 rows only; every bottom/top 600 s step finishes) |
| 1200 s | 16 of 180 | +0.80 / -0.62 | +28 C | 31 C | 0, 0, 20 (same) |

So with a permanent loss the firing ends in all but the rows where the fault lands in the last 10 to 20 minutes (finishing share 2 to 9 percent); the over-fire is cut from +108 C to +29 C at N = 900 s (at most +31 C at 1200 s), because the blind zone has about N seconds
of drift (item 1: up to +50 C at 10 minutes in the worst row, so N = 600 still lets one row reach +28 C over the plan peak with +0.8 cone). Recovering dropouts: N = 300 breaks the 300 s OPEN dropout (the owner rule), N >= 600 keeps every 60 s step and 300 s OPEN
dropout, N >= 900 keeps every bottom/top 600 s step (N = 600 loses 68 of 72 of those, and a false-low step lasting 10 minutes is not momentary in my judgement). Temperature dependent N: item 1 does not support it. The error at the end of the firing is as large for a loss at 200 C as at 600 C, so
a longer N when cold buys cone error without buying any extra ability to ride out a real dropout (all real dropout rows are 300 s or less).
Single ride-through or summed per zone per firing: I recommend the SUM (`RX_CAND_SUM=1`, implemented, not run on a flapping fault): the executor already latches ride-through after 3 re-entries (RT_MAX_FAULTS), so a connector that makes and breaks every 14 seconds is blind for the rest of the firing
with every single stretch under N; a per-ride limit would never fire on it. With a sum, a zone that is blind for more than N in total faults. Cost: a firing with many short real dropouts totalling more than N faults, which is the intended meaning of "not momentary".
Recommendation inside A: N = 900 s summed.

## 9. Option B: after N s of ride-through the blind zone's duty is k x the 60 s mean of the measuring neighbours' duty (`RX_CAND=7`, N = 600 s unless noted; edge zone: the middle zone; middle zone: both)

| k | rows finishing / stopped (of 180) | blind cone, worst over (plus) / under (minus) vs the undisturbed row | rows over +0.35 cone | rows with the blind zone more than 10 C above the hottest measuring zone | worst added firing time | guard trips (stopped rows) |
|---|---|---|---|---|---|---|
| 0 (zone off), N 600 | 125 / 55 | +0.80 / -92 | 4 | 11 | +6.9 h | G1 (heating failed) and G4 |
| 0 (zone off), N 300 | 125 / 55 | +0.28 / -92 | 0 | 3 (17 C above) | +6.9 h | G1 46, G4 9 |
| 0.5 | 147 / 33 | +0.80 / -38 | 8 (bottom 0, mid 2, top 0 over the undisturbed; the rest are rows entered late) | 11 (mid 8, top 3) | +4.1 h | G1, G4 |
| 0.7 | 164 / 16 | +0.88 / -24 | 13 (bottom 1, mid 4) | 11 (mid 8, top 3) | +2.8 h | G1, G4 |
| 0.8 | 170 / 10 | +2.14 / -18.5 | 41 (mid 25) | 27 | +2.0 h | G1, G4 |
| 0.9 | 167 / 13 | +4.31 / -13.7 | 57 (mid 46) | 43 | +0.8 h | G1 |

By position, finishing rows only, rows over +0.35 cone: bottom (one neighbour): k = 0.5: 0, 0.7: 1, 0.8: 2, 0.9: 3; top: 0.5: 0, 0.7: 0, 0.8: 0, 0.9: 2; middle (two neighbours, one of them the weak bottom zone): 0.5: 2, 0.7: 4, 0.8: 25, 0.9: 46, and 8 rows more than 10 C above the hottest
measuring zone at every k from 0.5 to 0.8. Largest factor passing +0.35 cone and 10 C in every row: bottom 0.5 (0.7 fails one row), top 0.7 (but 3 rows are over 10 C above the hottest measuring zone at every k, because the top reads higher than the middle zone even undisturbed),
middle: none below 1 (k = 0.5 still fails 2 rows on cone and 8 on temperature; k = 0 with N = 300 passes cone but is the zone off). The honest summary: no k below 1 is safe for the middle zone, and only k = 0 with a short N holds the cone for every zone.
The price is large: with the blind zone at 0 to 0.7 of the neighbour duty the blind zone under-fires by -17 to -92 cone for a loss at 200 to 1100 C (k = 0, N 300: -92 / -79 / -42 / -17 cone at 200 / 600 / 900 / 1100 C, worst row; -1.4 at 10 minutes before the peak), 0.7: -24 / -21 / -15 / -9.7 cone.
The measuring zones: their cone stays within -0.59 to +2.9 (the same as built; +2.9 is the mid-zone-copy rows' effect on the weak bottom zone, not new), but the firing takes up to 6.9 h longer in the worst row (the median is 0) and 55 of 180 rows end in a G1 or G4 trip
at k = 0 (46 G1, 9 G4: the measuring zones carry the blind zone's load, or the arrival gate keeps waiting), 33 at 0.5, 16 at 0.7, 10 at 0.8. So B never meets "certain not to over-fire AND the firing continues for the other zones" together: the safe k gives an unusable blind zone and most firings still stop.

## 10. Option C: estimate with feedback (not built)

The estimate needs the coupling between the blind zone and its neighbours (how much a measuring neighbour's temperature rises per unit of the blind zone's power). The harness' stored result carries no coupling row:
`rx_configure_zones` sets `g_stub_coupling_present = false` because an all-zones autotune accept stores none ("an autotune accept stores no coupling row"), and the model has per-zone K, tau, L and the loss model only. A heat balance of the blind zone alone
(duty, loss K(T), capacity from tau and K) drifts without anchor (the model error behind term 1 of section 1 is the same error). I stopped here, as instructed.

## 11. Item 5: false-low steps that are not a ride-through, guard 8 on

Guard 8 has no firmware default: `cross_zone_max_delta_c` is a per-zone stored field, 0 = off (thermal_guard.h:103-112; the wizard marks 0 as "uncommissioned"; every backup in logs/ reads 0). I could not find the owner's value; WITNESS_CONE.md T5 sweeps 30 to 16 C and the period default is 600 s (CROSS_ZONE_PERIOD_S_DEFAULT).
I ran 30 C and 60 C with the default period. Rows: step 50 on any zone and step 100 on the mid zone (96 rows: the 2 of 6 plants x1 and x1.5 x 2 profiles x 2 moments, mid also with Pico ready).

| guard 8 limit | rows | tripped guard 8 | other trips (G1, G4, ...) | finished anyway | worst finished blind true excess over the plan peak |
|---|---|---|---|---|---|
| off | 96 | 0 | 59 | 37 | +105 C |
| 30 C | 96 | 28 | 33 | 35 | +105 C |
| 60 C | 96 | 6 | 53 | 37 | +105 C |

Guard 8 does not catch the worst rows: the PID controls the false reading to the setpoint, so the reading agrees with the peers (delta near zero) while the true zone is 50 or 100 C hotter. It fires only on rows where the PID cannot close the gap in time; the blind zone's true peak when
it fires is below the plan peak (-60 C at 30 C limit; -90 C at 60 C), i.e. it catches the cases that were already losing. Healthy rehearsal table B style rows (14 profiles x 6 plants, no fault, count mode off, so the first trip ends the run): at 30 C, 9 of 84 runs trip guard 8 (BRTF6 x1.5, C10RPL, DRY6 x1.5 slow...) and 13 trip anything; at 60 C and 80 C, 4 of 84 trip guard 8 (C10RPL on nominal and fast, x1 and x1.5: the weak top zone lags beyond the limit for the 600 s period) and 12 trip something. So a limit low enough to see any step also trips healthy
firings; a limit that clears all healthy rows (above 80 C, not found) is above the 50 and 100 C steps.

## 12. Item 6: evidence that could bound a blind zone

What the firmware has: (1) per-zone CT current: the `rtct` window already uses it for a weld check on a ride-through zone; it gives delivered energy only if the CT is commissioned (a summed-CT kiln cannot attribute per zone; the harness has none), and energy delivered is
what the executor already knows (its own duty); the unknown is how much is lost, not how much is put in. (2) The Pico: sees working thermocouples only, trips at S1 / S2 on the hottest working one. (3) The neighbours' own duty.
Item (3) on the +4.5 cone row (K(T), `RX_DUTYLOG=300`, mid zone duty in the fault run minus the undisturbed run; window means of 300 s; honest noise of one window 0.009 duty):

| setpoint C | true top minus mid C | mid duty drop vs undisturbed |
|---|---|---|
| 620 | 2 | 0.000 |
| 770 | 6 | -0.002 |
| 810 | 9 | -0.016 |
| 920 | 26 | -0.018 |
| 1030 | 42 | -0.017 |
| 1120 | 50 | -0.032 |
| 1150 | 63 | -0.037 |
| 1210 | 77 | -0.040 |

The signal is 0.016 to 0.04 of duty (2 to 5 percent of the neighbour's duty) at 10 to 77 C of excess: about 1.5 sigma of a 300 s window at +26 C, and above 3 sigma (0.027) only beyond about +50 C. Averaging three windows (15 minutes) divides the noise by 1.7 (0.005), so a +20 to +25 C excess would be separable from window noise IF the undisturbed duty were known. It is not: the firmware would have to predict the mid zone's duty from its model, and the model ratio error behind this whole study is 6 to 9 percent of duty,
bigger than the signal (2 to 5 percent), and the same sign confusion (the mid zone's duty also moves with its own plant: a 5 percent change in the bottom zone's heat loss changes it as much). So the neighbours' duty is a measurement of the blind zone's excess in principle but not separable from model error within 15 minutes,
nor within an hour, without a per-firing calibration of the pre-fault duty ratio, which candidate 1 of section 5 showed to be worse (+13.8 cone), not better.

## Ranking (my reading; the owner decides)

1. Option A, summed ride-through time per zone per firing, N = 900 s: over-fire cut from +108 C to +29 C, no recovering dropout up to 600 s on bottom/top is lost, no model needed; the cost is that a permanent loss ends the firing (97 percent of rows); the J7 zone is unchanged (it already faults at once or on a Pico-not-ready link).
2. Option B at k = 0 with N = 300 (zone off): holds the cone on every row but loses the blind zone's load (-17 to -92 cone) and 55 of 180 firings still trip; for the middle zone no k below 1 works. Not recommended.
3. Option C: not buildable from the stored model (no coupling).
Guard 8 does not substitute: it does not see a controlled false reading and trips healthy weak-zone firings at 30 C.

## Not run in phase 2

Candidate 6 with the summed counter on a flapping fault (the switch exists); guard 8 at the owner's real value (not found; 30 and 60 C only, period 600 s); a temperature-dependent N (not supported by item 1); zones with a stored coupling row; Pico model; plants x1.5 for the recovering rows (recovering rows ran on the 6 plants too, but only at 600 C and 1100 C); the x1.5 rows of option B beyond the matrix above.

## 13. Closing: option A built as package rtlimit (2026-12-21)

Built in the production executor (not the harness): per zone a summed ride-through time (`rt_total_s`, heating ride-through only, RUNNING only, cleared at run start), `RT_MAX_TOTAL_S` = 900 s, then `escalate_guard_trip(zi, SENSOR_INVALID, "Zone N: thermocouple lost 15 min in total. ...")` from `ridethru_maxtemp_tick()`. The real-executor harness with the production patch gives the same numbers as the harness-side prototype of section 7 (RX_CAND=6, N=900, summed):

| Case | Result |
|---|---|
| 180 permanent OPEN rows | 15 finish, 165 stopped by the limit (trip type SENSOR_INVALID); finishing rows blind-zone cone +0.80 / -0.59, worst true over-temperature +28 C; at an abort +29 C |
| Recovering rows, open 300 s and tcstep 60 s | 0 of 72 stopped each |
| Open 600 s, bottom / mid / top (36 rows each) | 0 stopped, all finish, worst blind-zone cone 0.74 / 0.80 / 0.79 |
| tcstep 600 s false-low (fall entry) | 20 of 72 stopped, identical to as built (those are unchanged guard trips, not the limit) |

Neighbour duty averaged over one PWM window (RX_CAND=2) on top of the limit: finishing-row blind cone max 0.80 to 0.88, worst single row 0.09 cone worse (the rule was 0.05), abort peak +29 to +30 C, so it is NOT included. The duty law is unchanged.

What the limit does not cover: a thermocouple that reads steadily wrong but plausible (50 or 100 C false-low step) is chased by the PID and detected by no guard (guard 8 included); the witness cones are the only check (SAFETY_CASE.md, KNOWN_ISSUES RTL-01).

## 14. Reconciled residual bounds (as quoted in SAFETY_CASE.md and KNOWN_ISSUES RTL-01)

Residual bounds (all measured on the real executor, study `docs/sim/RTFALL_STUDY.md` sections 7, 8 and 13; true temperatures, 180 permanent OPEN rows: 6 plants, cone 6 with a 10 minute hold and cone 10 plain, 3 zones, 3 fault moments): (1) Drift while blind, as built with no limit (section 7): the blind zone's true temperature minus the mean of the measuring zones, change since entry, worst row: +57 C / -32 C at 15 minutes, +131 C / -81 C at 60 minutes. (2) As built, a permanent loss with no limit (section 8 row "as built", 175 of 180 rows finish): worst blind-zone true temperature over the plan peak +108 C (that row's blind zone is 104 C above the hottest measuring zone) and worst blind-zone cone error +7.5 (+7.47); the 108-row bottom/top matrix of section 5 gives +7.57 cone and 104 C. (3) With the 900 s limit (sections 8 and 13): worst true over-temperature over the plan peak +29 C at the stop (165 stopped rows) and +28 C on the 15 firings that finish, whose worst blind-zone cone error is +0.80 / -0.59. Worst under-temperature at the stop: not measured (the study measures the under-fire only as cone error on finishing rows, -0.59; the -32 C of (1) is relative to the measuring zones, not to the plan). Why (3) is below (1)'s +57 C: they are different quantities, (1) is a difference to the measuring zones' mean and (3) a true temperature over the plan peak, and the measuring zones are below the peak for any stop before the peak; the study does not tabulate both on the same row, so the relation is not measured.
