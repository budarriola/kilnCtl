# Step faults, models, low holds: what the real executor does (STEPFAULT_STUDY)

Measure only, 2026-12-22, on origin/dev 565cd07f6 plus the harness switches below. No firmware behaviour changed. Three questions from the ROADMAP row
"Real-executor harness" and `docs/KNOWN_ISSUES.md`: Q1 a permanent step on one zone's reading, Q2 a zone without a stored model, Q3 why the real executor ends hold-0 and
low-hold rows later than planned. Data: `docs/sim/data/stepfault_*.csv`; runners `stepfault_study.py` (Q1, Q2), `stepfault_q3.py` (Q3), tables `stepfault_report.py`.

## Setup (all three questions)
- Harness: `sim_realexec` (docs/sim/REALEXEC_HARNESS.md), six plants = owner_real variants 0 nominal / 1 fast / 2 slow x ctot 22000 (x1) / 33000 (x1.5), plant files
  `docs/sim/data/rtclosed_plants/R_<variant>_<ctot>.txt` (autotune gains and models of that plant), `RX_MAX_RAMP=1000`, CT feed and Pico guards in the loop.
- Guards that were ON in every firing: the executor's thermal guards 1 to 7 as they are on dev (including g4below, g4ct, the 10-minute no-sensor grace), WT-COOL-G12, the
  hold-end rule and the weak-zone rule, ramp assist (stretch, arrival gate, ramp lock, dwell credit), the thermocouple drop check with ride-through (a fall of more than max(50 C, a model-based value) in 5 s,
  100 C with no model; J7 zone never rides through), and the Pico guards (S1, S2 and the rest the harness feeds, as in REALEXEC_HARNESS.md). Guard 8 (cross-zone) is OFF:
  the harness stub answers "not configured", so it is evaluated offline from the trace (below) at 50 / 75 / 100 / 150 C with the production period of 600 s.
- Study switches added to the harness (all default off, self-check refuses them, brtf6slow pin 10.043 h unchanged, self-check: 0 failed): `RX_STEP_C=<C>` step size with sign
  (default -200), `RX_TRACE=<csv>` one row per 10 s, `RX_WEAK_FRAC=<f>` / `RX_WEAK_ZONE` weaker element, `RX_NOMODEL=<mask>` / `RX_NOLOSS=<mask>` drop the stored FF model
  (and loss model) / only the loss model of the zones in the mask (1 bottom, 2 middle, 4 top), `RX_NORAMP=1` ramp assist off.
- Profile set. The prompt named profiles 11 12 13 18 19 20 21 23; the plant files only carry indices 0 to 17 (18 and up exist only when the rehearsal is run with
  `KILN_REH_BUILTIN`, and those runs were not available). The no-fault matrix here is 11, 12, 13 (C10COOL60, C10COOL150, C10RPL) plus 15, 16, 6, 7, 8 (h10 cone 6, h10 cone 10,
  BRTS6, C6PLST, C10COOL): 8 profiles x 6 plants = 48 rows, same shape as asked. The fault matrix is the same 48 plant/profile rows per (zone, step).
- Fault: the step is applied to the zone's reading when its true sensor reaches 600 C (about 3.8 h in), permanent, on the executor's and the Pico's reading. Ware result =
  cone offset of the stepped zone at the end of the hold, as the difference to the same plant/profile without a fault (rows whose own no-fault firing trips, C10RPL on the two
  slow plants, are left out of cone comparisons; they stay in the detector counts).
- Weak-Top: top element x0.95 / 0.90 / 0.85 / 0.75 of its own power on the two slow plants (64 rows). These plants trip guard 1 or 4 in their own no-fault firing in 50
  of 64 rows with healthy-plant gains, so they serve as a false-alarm substrate (detectors judged up to the trip or hold end), not as a clean cone baseline.

## Q1. Permanent step on one zone's reading

### Candidate detectors (offline, 10 s trace, judged up to the end of the hold)
- JUMP: a reading changes by 25 C or more between two samples 10 s apart (the kiln moves at most about 1 C per 10 s; noise 0.3 C). Equivalent to the existing drop check but symmetric.
- GUARD 8: production rule (thermal_guard.c:1227), worst |reading - peer| above delta for 600 s consecutive.
- RAIL: CT-measured duty at least 0.97 for 30 min (duty rail); RAILLOW adds a reading at least 40 C under the mean of the other zones (CT power high while the reading is low).
- The witness-cone gross check was not measured: the harness has no witness unless `RX_WITNESS=1` and the check needs a user-placed cone; the nearest offline stand-in is the guard 8 row.

| detector | false alarms, 48 no-fault rows | false alarms, 64 weak-Top slow rows |
|---|---|---|
| executor ride-through (existing drop check) | 0 | 0 |
| JUMP: a reading moves 25 C or more between two 10 s samples | 0 | 0 |
| guard 8 at 75 C / 600 s | 0 | 0 |
| guard 8 at 100 C / 600 s | 0 | 0 |
| guard 8 at 150 C / 600 s | 0 | 0 |
| guard 8 at 50 C / 600 s | 0 | 1 |
| RAIL: CT duty >= 0.97 for 30 min | 28 | 64 |
| RAILLOW: RAIL and reading 40 C under the other zones | 0 | 1 |

Largest cross-zone reading spread: no-fault 37.3 C (longest time above 50 C: 0 s), weak-Top 75.8 C (above 50 C 2550 s, above 75 C 80 s, above 100 C 0 s).

| detector | -200 / -100 (ride-through size), zone 0 and 2 | -200 / -100, middle (J7) | -75 / -60 / -50 | +50 / +60 / +75 | +100 |
|---|---|---|---|---|---|
| executor ride-through (existing drop check) | 184 of 184, median 20 s | 0 of 92 | 185 of 414, median 20 s | 0 of 414 | 0 of 138 |
| JUMP: a reading moves 25 C or more between two 10 s samples | 184 of 184, median 4 s | 92 of 92, median 4 s | 414 of 414, median 4 s | 414 of 414, median 4 s | 138 of 138, median 4 s |
| guard 8 at 75 C / 600 s | 184 of 184, median 594 s | 46 of 92, median 594 s | 46 of 414, median 596 s | 0 of 414 | 0 of 138 |
| guard 8 at 100 C / 600 s | 173 of 184, median 596 s | 46 of 92, median 594 s | 40 of 414, median 1930 s | 0 of 414 | 0 of 138 |
| guard 8 at 150 C / 600 s | 129 of 184, median 596 s | 16 of 92, median 593 s | 28 of 414, median 4154 s | 0 of 414 | 0 of 138 |
| guard 8 at 50 C / 600 s | 184 of 184, median 594 s | 62 of 92, median 594 s | 70 of 414, median 594 s | 30 of 414, median 593 s | 1 of 138, median 594 s |
| RAIL: CT duty >= 0.97 for 30 min | 112 of 184, median 9567 s | 20 of 92, median -7474 s | 236 of 414, median 1895 s | 242 of 414, median 4936 s | 32 of 138, median -7523 s |
| RAILLOW: RAIL and reading 40 C under the other zones | 0 of 184 | 0 of 92 | 0 of 414 | 0 of 414 | 0 of 138 |

Reading the detector table. JUMP fires in every step run within one sample and never in 112 no-fault firings (48 + 64). Guard 8 never fires in the no-fault matrix at 75 C or more, but
the natural spread there is 37 C (76 C on a weak Top), so it only ever sees steps of -100 and larger on a zone that is not riding through already; -50, +50 to +100 are invisible to
any cross-zone threshold that has no false alarms. The duty rail is useless alone (28 of 48 no-fault rows trip it); with the low-reading condition it is quiet but detects nothing
(a stepped zone is back near the others within the 30 minutes because the PID rails it).

### Outcome with a stored model (what exists today)
| step C | zone | rows | DONE / capped / FAULT | first trip (guard: count, median s after the step) | fault zone cone vs its no-fault row, DONE rows: median [min..max] | worst other zone | existing drop check entered ride-through |
|---|---|---|---|---|---|---|---|
| -50 | bottom | 46 | 8 / 1 / 37 | g1: 33 (819 s), g4: 4 (600 s) | +3.19 [+2.11..+4.76] | +0.84 | 0 of 46 |
| -50 | middle (J7) | 46 | 39 / 4 / 3 | g1: 3 (883 s) | +3.56 [+2.09..+4.77] | +1.04 | 0 of 46 |
| -50 | top | 46 | 26 / 4 / 16 | g1: 15 (822 s), g2: 1 (15324 s) | +3.42 [+1.98..+4.70] | +0.80 | 1 of 46 |
| -60 | bottom | 46 | 36 / 4 / 6 | g1: 6 (57661 s) | +3.78 [-9.84..+4.69] | +0.86 | 46 of 46 |
| -60 | middle (J7) | 46 | 32 / 4 / 10 | g1: 10 (895 s) | +4.27 [+2.50..+5.28] | +0.89 | 0 of 46 |
| -60 | top | 46 | 29 / 4 / 13 | g1: 10 (42638 s), g4: 3 (31273 s) | +4.10 [+2.35..+5.42] | +0.77 | 46 of 46 |
| -75 | bottom | 46 | 38 / 4 / 4 | g1: 4 (59144 s) | -3.30 [-11.52..+5.94] | +0.37 | 46 of 46 |
| -75 | middle (J7) | 46 | 25 / 4 / 17 | g1: 14 (14962 s), g4: 3 (614 s) | +5.65 [+2.97..+6.44] | +0.90 | 0 of 46 |
| -75 | top | 46 | 28 / 4 / 14 | g1: 9 (40667 s), g4: 5 (31844 s) | +4.79 [+2.88..+6.00] | +0.65 | 46 of 46 |
| -100 | bottom | 46 | 42 / 4 / 0 | - | -4.00 [-11.52..+7.68] | +0.53 | 46 of 46 |
| -100 | middle (J7) | 46 | 12 / 2 / 32 | g4: 30 (614 s), g1: 2 (850 s) | +7.52 [+3.95..+7.88] | +0.67 | 0 of 46 |
| -100 | top | 46 | 35 / 4 / 7 | g1: 7 (37978 s) | +5.98 [-1.55..+7.86] | +0.47 | 46 of 46 |
| -200 | bottom | 46 | 42 / 4 / 0 | - | -4.00 [-11.52..+2.83] | +0.53 | 46 of 46 |
| -200 | middle (J7) | 46 | 0 / 0 / 46 | g4: 46 (614 s) | - | - | 0 of 46 |
| -200 | top | 46 | 42 / 4 / 0 | - | +3.46 [-2.09..+6.97] | +0.01 | 46 of 46 |
| +50 | bottom | 46 | 42 / 4 / 0 | - | -4.16 [-4.55..-2.25] | +0.28 | 0 of 46 |
| +50 | middle (J7) | 46 | 35 / 4 / 7 | g1: 7 (58058 s) | -3.52 [-4.46..-2.24] | +0.60 | 0 of 46 |
| +50 | top | 46 | 42 / 4 / 0 | - | -3.75 [-4.42..-2.18] | +0.21 | 0 of 46 |
| +60 | bottom | 46 | 42 / 4 / 0 | - | -5.06 [-5.49..-2.71] | +0.31 | 0 of 46 |
| +60 | middle (J7) | 46 | 33 / 4 / 9 | g1: 8 (57753 s), g4: 1 (26205 s) | -4.13 [-5.69..-2.71] | +0.50 | 0 of 46 |
| +60 | top | 46 | 42 / 4 / 0 | - | -4.52 [-5.34..-2.65] | +0.21 | 0 of 46 |
| +75 | bottom | 46 | 42 / 4 / 0 | - | -6.42 [-6.94..-3.42] | +0.37 | 0 of 46 |
| +75 | middle (J7) | 46 | 34 / 4 / 8 | g1: 8 (58356 s) | -5.24 [-7.00..-3.43] | +0.71 | 0 of 46 |
| +75 | top | 46 | 42 / 4 / 0 | - | -5.68 [-6.76..-3.36] | +0.23 | 0 of 46 |
| +100 | bottom | 46 | 6 / 0 / 40 | Pico S2: 40 (192 s) | -6.92 [-7.01..-6.32] | +0.26 | 0 of 46 |
| +100 | middle (J7) | 46 | 0 / 0 / 46 | Pico S2: 46 (192 s) | - | - | 0 of 46 |
| +100 | top | 46 | 8 / 0 / 38 | Pico S2: 38 (192 s) | -6.96 [-7.24..-6.09] | +0.05 | 0 of 46 |

### Outcome with no stored model (autotune gains kept, FF and loss model removed on all three zones)
| step C | zone | rows | DONE / capped / FAULT | first trip (guard: count, median s after the step) | fault zone cone vs its no-fault row, DONE rows: median [min..max] | worst other zone | existing drop check entered ride-through |
|---|---|---|---|---|---|---|---|
| -50 | bottom | 46 | 6 / 0 / 40 | g1: 40 (508 s) | +3.90 [+3.67..+3.97] | -0.22 | 0 of 46 |
| -50 | middle (J7) | 46 | 25 / 4 / 17 | g1: 17 (21482 s) | +3.77 [+1.96..+4.15] | +0.95 | 0 of 46 |
| -50 | top | 46 | 15 / 2 / 29 | g1: 29 (548 s) | +3.57 [+1.96..+3.99] | +0.03 | 0 of 46 |
| -100 | bottom | 46 | 0 / 0 / 46 | g1: 46 (514 s) | - | - | 0 of 46 |
| -100 | middle (J7) | 46 | 9 / 2 / 35 | g1: 19 (528 s), g4: 16 (601 s) | +7.53 [+3.94..+7.86] | -0.03 | 0 of 46 |
| -100 | top | 46 | 4 / 0 / 42 | g1: 39 (522 s), g4: 3 (601 s) | +7.58 [+7.55..+7.76] | -0.12 | 0 of 46 |
| -200 | bottom | 46 | 12 / 2 / 32 | g1: 31 (28819 s), g4: 1 (25401 s) | -73.97 [-80.90..-35.69] | +0.34 | 46 of 46 |
| -200 | middle (J7) | 46 | 0 / 0 / 46 | g4: 29 (614 s), g1: 17 (528 s) | - | - | 0 of 46 |
| -200 | top | 46 | 18 / 2 / 26 | g1: 24 (33902 s), g4: 2 (24122 s) | -55.51 [-70.13..-31.00] | +0.81 | 46 of 46 |
| +50 | bottom | 46 | 36 / 4 / 6 | g1: 6 (26726 s) | -4.28 [-4.76..-2.22] | +0.24 | 0 of 46 |
| +50 | middle (J7) | 46 | 28 / 4 / 14 | g1: 14 (36814 s) | -4.15 [-4.77..-2.23] | +0.33 | 0 of 46 |
| +50 | top | 46 | 41 / 4 / 1 | g1: 1 (13383 s) | -3.89 [-4.76..-2.23] | +0.63 | 0 of 46 |
| +100 | bottom | 46 | 21 / 0 / 25 | Pico S2: 21 (167 s), g1: 4 (43373 s) | -9.18 [-9.50..-6.36] | +0.31 | 0 of 46 |
| +100 | middle (J7) | 46 | 0 / 0 / 46 | Pico S2: 46 (192 s) | - | - | 0 of 46 |
| +100 | top | 46 | 6 / 0 / 40 | Pico S2: 38 (192 s), g1: 2 (17802 s) | -6.93 [-7.18..-6.61] | +0.39 | 0 of 46 |

### Top zone weak, slow plants
| step C | rows | DONE / capped / FAULT | top cone vs weak-Top no-fault: median [min..max] | other zones max | ride-through |
|---|---|---|---|---|---|
| -200 | 7 | 7 / 0 / 0 | -1.58 [-3.10..-0.91] | -0.02 | 7 |
| -100 | 7 | 7 / 0 / 0 | -1.58 [-3.10..-0.91] | -0.02 | 7 |
| -50 | 7 | 0 / 0 / 7 | - | - | 0 |

### Fixed gains, no model (the 2026-12-21 record), 48 h cap
`RX_ROW=tcstep600 RX_MAX_H=48`, top zone -200 C at 600 C: finishes DONE at 14.203 h (the record said 17.077 h; the weak-zone release now ends it earlier: mask 2, ramp lock 5.39 h,
stretch 5.18 h), top zone 9 cones short (cone -9.00), no trip, no fault: the recorded finding reproduces, the hours moved. Same row, other zones and sizes (fixed gains, 1000 C/h gate):

| zone | -50 | -100 | -200 | +50 | +100 |
|---|---|---|---|---|---|
| bottom | DONE 19.56 h, bottom +3.37 | g4 at 4.03 h | DONE 15.90 h, bottom -9.00 | DONE 9.11 h, bottom -1.48 | Pico S2 at 3.91 h |
| middle (J7) | DONE 20.59 h, mid +3.52 | DONE 16.35 h, mid +6.79 | g4 at 4.01 h | DONE 9.19 h, mid -1.49 | Pico S2 at 3.88 h |
| top | DONE 19.95 h, top +3.39 | g1 at 3.98 h | DONE 14.20 h, top -9.00 | DONE 9.13 h, top -1.49 | DONE 9.14 h, top -2.98 |

### What the numbers say
1. Falls of 60 C or more on the bottom and top zone (stored model): the existing drop check enters ride-through in 20 s in every row (-50 is under its floor: 0 of 46 on bottom, 1 of 46 on
   top). The run finishes DONE; the stepped zone ends -4.0 cones (bottom, under-fired) or +3.5 cones (top, over-fired) against its no-fault row, neighbours within +0.5. There is no
   fault and no warning. This is the recorded "+4.9 cone over" (+3.5 median, up to +7.0 here). The size of the step does not matter once ride-through is entered (-100 and -200 identical).
2. -50 sits at the drop check's floor (a 50 C fall needs to be strictly more); -60 is caught. -50 steps end +3.2 to +3.6 cones over on the stepped zone, DONE in 25 to 40 of 46 rows. In
   the others guard 1 faults the run about 14 min after the step, but that is a side effect of its 10-minute rise window containing the step (log: "heating but rose only -45.15C in
   10.0min"): it fires only when the planned rise in the window is smaller than the step (150 C/h ramps, holds), so it is not a detector. The middle (J7) zone shows it in only 3 of 46
   rows; I did not find why.
3. The J7 middle zone never rides through (known gap, ROADMAP). -200 and -100 end in guard 4 at +614 s (all rows with -200; 30 of 32 faults at -100): a firing aborted; -75 to -50 mostly DONE
   with +3.6 to +5.7 cones on the middle zone and no warning.
4. A reading that steps HIGH has the opposite ware result: the zone is under-fired: -3.5 to -4.2 cones at +50, -5.2 to -6.4 at +75, about -7 at +100. Nothing sees +50 to +75
   (no guard, no ride-through, no fault in any of the 46 bottom and 46 top rows at +50, +60 or +75). +100 is a Pico S2 run fault at +192 s in 124 of 138 rows (a high step looks like an over-setpoint rise);
   in the 14 rows that finish DONE the stepped zone is -7 cones.
5. No stored model with autotune gains: falls of -50 to -100 trip guard 1 in about 500 s in most rows, an abort (it is the same window artefact). -200 enters ride-through with heat
   off (no ratio without a model): on the bottom zone 14 of 46 rows end DONE or capped with that zone at -36 to -81 cones (cold, almost no heat work) and 32 fault in guard 1, median 28819 s (8 h) after the step;
   top zone 20 DONE and 26 faults (median 33902 s). So a missing model turns "+3.5 cones over, silent" into a cold zone or a fault hours later.
6. Weak top x0.95, slow plants, -200 / -100: ride-through, the top ends -1.6 cones against its no-fault row; -50 faults in all 7 rows (guard 1, the window artefact of point 2).

### Recommendation Q1
- Fix, small: a persisting-step notice. JUMP (25 C between samples 10 s apart; a persistence of about 60 s so a momentary spike stays the drop check's business is suggested, not measured) has 0 false alarms in 112 no-fault firings and sees all 1242
  usable step runs in about 4 s, including -50 and every high step that nothing else sees. Raise a runtime notice (zone, size, "reading may be wrong, check the thermocouple"), not a fault, in line with
  the decisions "a momentary drop never faults" and "never abort while one thermocouple works". Lowering the fall floor from 50 C to about 30 C is the same idea for falls (ride-through
  then also covers -50); that has a cost (more ride-through entries on lid-style falls) which this study did not measure.
- Fix, separate: ride-through's ware result (-4.0 bottom / +3.5 top cones silent) comes from the duty copy and ratio, not from detection; RTCLOSED_STUDY covers it.
- Accept: guard 8 as a detector. At 100 C / 600 s it is clean here and sees -200/-100 in about 10 minutes, but it would turn a firing that ride-through now saves into an abort, and it cannot see
  50 to 75 C steps at any threshold with no false alarms (natural spread 37 C, weak Top 76 C). Leave it off.
- Accept: the duty rail and CT-power checks (28 of 48 false alarms, or no detections).
- Warn: a start warning does not apply; this is a mid-firing fault.

## Q2. A zone without a stored model, no fault

Model removed per zone (`RX_NOMODEL`: FF model and loss model; `RX_NOLOSS`: loss model only), autotune gains kept. Today there is no start warning for it: the start path refuses only a zone with no
PID constants (profile_executor_run.c:493-509, decision 71); neither it nor profiles_validate.c looks at the FF or loss model (grep of both; I did not read the web or LCD readiness text).

| kiln | missing | zone mask | rows | new FAULTs (baseline trips excluded) | missing-zone cone shift vs all-stored: median / max abs | hours shift: median / max | cone shift of the other zones: min .. max |
|---|---|---|---|---|---|---|---|
| x1 | FF model + loss model | bottom (1) | 24 | 3 of 23 | 0.04 / 0.69 | -0.05 / +2.18 | -0.43 .. +0.84 |
| x1 | FF model + loss model | middle (2) | 24 | 0 of 23 | 0.03 / 0.63 | -0.03 / +0.26 | -0.47 .. +0.62 |
| x1 | FF model + loss model | top (4) | 24 | 2 of 23 | 0.02 / 0.67 | -0.05 / +0.13 | -0.72 .. +0.02 |
| x1 | FF model + loss model | all three (7) | 24 | 6 of 23 | 0.20 / 0.85 | -0.06 / +2.73 | - |
| x1 | loss model only | bottom (1) | 24 | 0 of 23 | 0.01 / 0.19 | +0.00 / +0.07 | -0.01 .. +0.19 |
| x1 | loss model only | middle (2) | 24 | 0 of 23 | 0.01 / 0.36 | +0.00 / +0.05 | -0.34 .. +0.22 |
| x1 | loss model only | top (4) | 24 | 0 of 23 | 0.01 / 0.31 | +0.00 / +0.06 | -0.33 .. +0.21 |
| x1 | loss model only | all three (7) | 24 | 0 of 23 | 0.01 / 0.36 | +0.00 / +0.07 | - |
| x1.5 | FF model + loss model | bottom (1) | 24 | 1 of 23 | 0.05 / 0.36 | -0.01 / +2.03 | -0.28 .. +0.73 |
| x1.5 | FF model + loss model | middle (2) | 24 | 0 of 23 | 0.02 / 0.09 | -0.03 / -0.00 | -0.19 .. -0.00 |
| x1.5 | FF model + loss model | top (4) | 24 | 0 of 23 | 0.01 / 0.33 | -0.01 / +0.22 | -0.34 .. +0.21 |
| x1.5 | FF model + loss model | all three (7) | 24 | 2 of 23 | 0.07 / 1.44 | -0.08 / +0.93 | - |
| x1.5 | loss model only | bottom (1) | 24 | 0 of 23 | 0.00 / 0.23 | +0.00 / +0.08 | +0.00 .. +0.25 |
| x1.5 | loss model only | middle (2) | 24 | 0 of 23 | 0.01 / 0.08 | -0.00 / +0.08 | -0.02 .. +0.09 |
| x1.5 | loss model only | top (4) | 24 | 0 of 23 | 0.01 / 0.03 | +0.00 / +0.01 | -0.02 .. +0.03 |
| x1.5 | loss model only | all three (7) | 24 | 0 of 23 | 0.01 / 0.24 | +0.00 / +0.08 | - |

Per profile, slow x1.5 plant (R_2_33000), bottom zone model missing (m1), bottom loss model missing (l1), all three models missing (m7):

| profile | all stored | bottom no model | bottom no loss model | all no model |
|---|---|---|---|---|
| BRTS6 | done 11.74 h -0.49/+0.24/-0.79 | done 12.39 h -0.49/+0.26/-0.40 | done 11.74 h -0.49/+0.24/-0.79 | done 12.67 h -0.51/+0.20/-0.39 |
| C6PLST | done 13.20 h -0.38/+0.26/-0.50 | done 14.08 h -0.33/+0.26/+0.23 | done 13.20 h -0.38/+0.26/-0.50 | done 13.94 h -0.43/+0.23/+0.17 |
| C10COOL | done 20.80 h +0.94/+0.94/+0.07 | done 20.79 h +0.93/+0.94/+0.06 | done 20.80 h +0.94/+0.94/+0.07 | done 20.95 h +0.92/+0.93/+0.04 |
| C10COOL60 | done 21.00 h +1.10/+1.11/+0.23 | done 20.99 h +1.10/+1.10/+0.22 | done 21.00 h +1.10/+1.11/+0.23 | done 21.14 h +1.09/+1.09/+0.21 |
| C10COOL150 | done 20.47 h +0.65/+0.65/-0.23 | done 20.47 h +0.65/+0.65/-0.23 | done 20.47 h +0.65/+0.65/-0.23 | done 20.63 h +0.64/+0.64/-0.24 |
| C10RPL | fault 34.31 h -0.01/-0.01/-0.46 (t=123501 zone 0 g1) | fault 34.24 h -0.01/-0.01/-0.46 (t=123250 zone 0 g1) | fault 34.31 h -0.01/-0.01/-0.46 (t=123501 zone 0 g1) | fault 34.79 h -0.04/-0.04/-0.49 (t=125247 zone 0 g1) |
| h10c6 | done 11.51 h -0.33/+0.25/-0.63 | done 13.54 h -0.55/+0.03/-0.04 | done 11.51 h -0.33/+0.25/-0.63 | fault 12.88 h -1.63/-0.97/-1.01 (t=46354 zone 0 g1) |
| h10c10 | done 17.85 h +0.22/+0.28/-0.58 | fault 18.58 h -0.53/+0.19/-0.45 (t=66873 zone 0 g1) | done 17.85 h +0.22/+0.28/-0.58 | fault 16.37 h -4.25/-3.44/-3.98 (t=58940 zone 0 g1) |

Reading it: a missing loss model alone changes nothing that matters (at most 0.36 cone, 0.08 h, no new fault). A missing FF model costs: with the bottom zone missing, 3 of 23 firings on the x1 plants and 1 of 23 on x1.5
end in a guard 1 fault on the bottom zone 8 to 19 h in (BRTS6 and C6PLST on x1; h10 cone 10 on slow x1.5), up to +2.2 h longer, other zones up to +0.84 cone over / -0.43 under. A missing top model
costs 2 of 23 on x1, the middle none. All three missing: 6 of 23 and 2 of 23. The "heat off on ride-through" part is the Q1 no-model result (a zone with no model that loses its thermocouple gets duty 0).
On the slow x1.5 plant the bottom model missing gives h10 cone 6 +2.0 h (13.54 h against 11.51 h) with the top moving from -0.63 to -0.04; the per-profile rows are above.

Recommendation Q2: warn. At start, when a participating zone has PID constants but no FF model, show a notice (not a refusal): "zone N has no feedforward model: a lost thermocouple on it cannot ride through, and
the firing may run longer or fault late; run autotune". Do not warn for a missing loss model alone. Whether it should be a refusal is the owner's call; the data does not support one (most firings finish).

## Q3. Why hold-0 and low-hold rows end later than the plan

Method: every plant file profile (0 to 17) x 6 plants = 108 no-fault firings with `RX_TRACE`; the real hold end (start of the final cool, the harness definition) against the plan's own time to
the same point, and per segment the executor's counters: stretch (ramp assist, `stretch_total_s`), arrival wait, ramp lock, lead back-off; then the same firings with ramp assist off (`RX_NORAMP=1`).

| plant | profile | plan h | real h | extra h | of which arrival gate wait h | ramp-lock h | stretch h | lead back-off h | cones bot/mid/top | assist OFF: extra h | cones |
|---|---|---|---|---|---|---|---|---|---|---|---|
| R_0_22000 | plain cone 04 (60 C/h to 90, 1 | 8.65 | 8.773 | +0.121 | 0.103 | 0.003 | 0.003 | 0.000 | +0.32/+0.38/+0.33 | +0.017 | -0.01/+0.01/-0.01 |
| R_0_22000 | plain cone 6 (150 C/h, hold 0) | 9.02 | 9.156 | +0.141 | 0.139 | 0.000 | 0.001 | 0.000 | +0.20/+0.22/+0.21 | +0.001 | +0.01/+0.02/+0.02 |
| R_0_22000 | plain cone 10 (80 to 120, 1 h, | 14.57 | 14.756 | +0.189 | 0.184 | 0.000 | 0.000 | 0.000 | +0.25/+0.27/+0.25 | +0.005 | +0.01/+0.03/+0.02 |
| R_0_22000 | BTFB04 | 10.33 | 10.589 | +0.261 | 0.247 | 0.000 | 0.000 | 0.000 | +0.10/+0.13/+0.12 | +0.014 | +0.00/+0.03/+0.02 |
| R_0_22000 | BTSB04 | 13.42 | 13.589 | +0.169 | 0.140 | 0.000 | 0.000 | 0.000 | +0.01/+0.04/+0.03 | +0.029 | +0.01/+0.03/+0.03 |
| R_0_22000 | h10 cone 04 | 9.78 | 9.904 | +0.125 | 0.224 | 0.003 | 0.003 | 0.000 | +0.01/+0.04/+0.03 | +0.015 | -0.01/+0.02/+0.00 |
| R_0_22000 | h10 cone 6 | 9.12 | 9.231 | +0.112 | 0.230 | 0.000 | 0.001 | 0.000 | +0.02/+0.05/+0.03 | +0.001 | -0.02/+0.01/-0.01 |
| R_0_22000 | h10 cone 10 | 14.64 | 14.781 | +0.136 | 0.246 | 0.000 | 0.000 | 0.000 | +0.03/+0.05/+0.04 | +0.005 | -0.02/+0.00/-0.02 |
| R_0_22000 | DRY6 (cone 6, 120 C drying hol | 8.55 | 8.973 | +0.426 | 0.306 | 0.247 | 0.248 | 0.000 | -0.25/+0.25/+0.19 | +0.114 | -0.54/+0.01/-0.08 |
| R_1_33000 | plain cone 04 (60 C/h to 90, 1 | 8.65 | 9.078 | +0.426 | 0.208 | 1.000 | 0.967 | 0.000 | -0.18/+0.13/+0.10 | +0.207 | -0.87/+0.10/+0.05 |
| R_1_33000 | plain cone 6 (150 C/h, hold 0) | 9.02 | 9.625 | +0.610 | 0.310 | 1.456 | 1.420 | 0.000 | -0.05/-0.03/-0.03 | +0.324 | -0.01/+0.02/+0.02 |
| R_1_33000 | plain cone 10 (80 to 120, 1 h, | 14.57 | 14.804 | +0.237 | 0.226 | 0.006 | 0.006 | 0.000 | +0.34/+0.36/+0.35 | +0.010 | +0.02/+0.02/+0.02 |
| R_1_33000 | BTFB04 | 10.33 | 10.689 | +0.361 | 0.340 | 0.006 | 0.005 | 0.000 | +0.14/+0.17/+0.15 | +0.014 | +0.00/+0.01/+0.01 |
| R_1_33000 | BTSB04 | 13.42 | 13.755 | +0.335 | 0.296 | 0.008 | 0.007 | 0.000 | +0.09/+0.11/+0.10 | +0.036 | +0.01/+0.02/+0.01 |
| R_1_33000 | h10 cone 04 | 9.78 | 10.190 | +0.411 | 0.503 | 0.111 | 0.082 | 0.000 | -0.03/+0.01/-0.01 | +0.043 | -0.04/-0.01/-0.02 |
| R_1_33000 | h10 cone 6 | 9.12 | 9.721 | +0.602 | 0.452 | 1.369 | 1.336 | 0.000 | -0.05/-0.01/-0.03 | +0.302 | -0.05/-0.01/-0.02 |
| R_1_33000 | h10 cone 10 | 14.64 | 14.841 | +0.196 | 0.301 | 0.006 | 0.006 | 0.000 | +0.10/+0.13/+0.10 | +0.010 | -0.05/-0.02/-0.03 |
| R_1_33000 | DRY6 (cone 6, 120 C drying hol | 8.55 | 9.776 | +1.229 | 0.397 | 2.819 | 2.769 | 0.000 | -0.15/+0.10/+0.05 | +0.821 | -0.46/+0.23/+0.22 |
| R_2_33000 | plain cone 04 (60 C/h to 90, 1 | 8.65 | 10.159 | +1.507 | 0.136 | 3.783 | 3.737 | 0.000 | -0.21/+0.21/+0.10 | +1.341 | -0.63/+0.40/+0.36 |
| R_2_33000 | plain cone 6 (150 C/h, hold 0) | 9.02 | 11.537 | +2.522 | 0.459 | 5.031 | 4.893 | 0.000 | -0.29/+0.26/-0.57 | +2.167 | -1.02/+0.51/-0.79 |
| R_2_33000 | plain cone 10 (80 to 120, 1 h, | 14.57 | 17.848 | +3.281 | 0.537 | 5.144 | 5.076 | 0.000 | +0.21/+0.28/-0.59 | +2.367 | +0.12/+0.76/-1.30 |
| R_2_33000 | BTFB04 | 10.33 | 10.735 | +0.407 | 0.398 | 0.000 | 0.000 | 0.000 | -0.01/-0.00/-0.01 | +0.014 | +0.00/+0.01/+0.01 |
| R_2_33000 | BTSB04 | 13.42 | 13.540 | +0.120 | 0.090 | 0.000 | 0.000 | 0.000 | +0.01/+0.02/+0.01 | +0.029 | +0.00/+0.01/+0.01 |
| R_2_33000 | h10 cone 04 | 9.78 | 10.858 | +1.079 | 0.442 | 2.419 | 2.382 | 0.000 | -0.01/-0.00/-0.01 | +0.728 | -0.03/-0.01/-0.02 |
| R_2_33000 | h10 cone 6 | 9.12 | 11.511 | +2.392 | 0.733 | 4.619 | 4.505 | 0.000 | -0.33/+0.25/-0.63 | +1.960 | -1.28/+0.24/-0.99 |
| R_2_33000 | h10 cone 10 | 14.64 | 17.851 | +3.206 | 0.505 | 5.094 | 5.026 | 0.000 | +0.22/+0.28/-0.58 | +2.289 | +0.15/+0.79/-1.27 |
| R_2_33000 | DRY6 (cone 6, 120 C drying hol | 8.55 | 12.126 | +3.579 | 0.276 | 6.917 | 6.918 | 0.000 | -0.11/+0.13/-0.14 | +3.389 | +0.08/+0.81/+0.17 |

All 108 firings: extra h (assist on) by plant, hold-0 / short-hold rows only (profiles 0-4, 14-16):

| plant | extra h min / median / max | arrival gate h min / median / max | assist off extra h median |
|---|---|---|---|
| R_0_22000 | 0.112 / 0.139 / 0.261 | 0.103 / 0.204 / 0.247 | 0.009 |
| R_0_33000 | 0.236 / 0.453 / 1.031 | 0.182 / 0.327 / 0.462 | 0.128 |
| R_1_22000 | 0.169 / 0.298 / 0.539 | 0.156 / 0.246 / 0.418 | 0.073 |
| R_1_33000 | 0.196 / 0.386 / 0.610 | 0.208 / 0.305 / 0.503 | 0.039 |
| R_2_22000 | 0.079 / 0.450 / 1.529 | 0.057 / 0.301 / 0.568 | 0.154 |
| R_2_33000 | 0.120 / 1.950 / 3.281 | 0.090 / 0.451 / 0.733 | 1.651 |

R_0_22000, plain cone 6 (150 C/h, hold 0) (planned rate C/h, target C, hold s):

| seg | rate | target | hold s | plan start s | actual start s | plan ramp s | actual ramp s | actual dwell s | stretch s | arrival wait s | ramp-lock s | gate s |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 0 | 150 | 1122 | 0 | 0 | 0 | 26453 | 26470 | 300 | 5 | 293 | 0 | 300 |
| 1 | 60 | 1222 | 0 | 26453 | 26770 | 6000 | 5980 | 210 | 0 | 209 | 0 | 210 |

R_0_22000, BTFB04 (planned rate C/h, target C, hold s):

| seg | rate | target | hold s | plan start s | actual start s | plan ramp s | actual ramp s | actual dwell s | stretch s | arrival wait s | ramp-lock s | gate s |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 0 | 66 | 121 | 0 | 0 | 0 | 5509 | 5550 | 0 | 0 | 0 | 0 | 0 |
| 1 | 166 | 537 | 0 | 5509 | 5550 | 9022 | 9030 | 290 | 0 | 289 | 0 | 290 |
| 2 | 83 | 593 | 0 | 14531 | 14870 | 2429 | 2430 | 160 | 0 | 161 | 0 | 160 |
| 3 | 100 | 923 | 0 | 16960 | 17460 | 11880 | 11890 | 250 | 0 | 256 | 0 | 250 |
| 4 | 60 | 1062 | 0 | 28840 | 29600 | 8340 | 8330 | 180 | 0 | 175 | 0 | 180 |

R_0_22000, DRY6 (cone 6, 120 C drying hold 1 h at full rate (500 C/h) first, then 150 C/h to 1222 C) (planned rate C/h, target C, hold s):

| seg | rate | target | hold s | plan start s | actual start s | plan ramp s | actual ramp s | actual dwell s | stretch s | arrival wait s | ramp-lock s | gate s |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 0 | 500 | 120 | 3600 | 0 | 0 | 720 | 1120 | 4420 | 869 | 816 | 860 | 820 |
| 1 | 150 | 1222 | 0 | 4320 | 5540 | 26448 | 26470 | 290 | 25 | 285 | 30 | 290 |

R_1_33000, plain cone 6 (150 C/h, hold 0) (planned rate C/h, target C, hold s):

| seg | rate | target | hold s | plan start s | actual start s | plan ramp s | actual ramp s | actual dwell s | stretch s | arrival wait s | ramp-lock s | gate s |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 0 | 150 | 1122 | 0 | 0 | 0 | 26453 | 27520 | 1220 | 5112 | 1116 | 5240 | 1120 |
| 1 | 60 | 1222 | 0 | 26453 | 28740 | 6000 | 5900 | 0 | 0 | 0 | 0 | 0 |

R_2_33000, plain cone 04 (60 C/h to 90, 1 h, 150 C/h, hold 0) (planned rate C/h, target C, hold s):

| seg | rate | target | hold s | plan start s | actual start s | plan ramp s | actual ramp s | actual dwell s | stretch s | arrival wait s | ramp-lock s | gate s |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 0 | 60 | 90 | 3600 | 0 | 0 | 4200 | 4250 | 3600 | 0 | 0 | 0 | 0 |
| 1 | 150 | 1063 | 0 | 7800 | 7850 | 23347 | 28080 | 640 | 13454 | 490 | 13620 | 500 |

Low-temperature holds (target under 700 C) whose dwell ran over the planned hold by more than 60 s: 23 of 36 such segments in 108 firings; in all of them the cause is arrival wait (stretch 0) except DRY6 (ramp lock and stretch).

Findings.
1. Mechanism on the nominal and fast x1 plants: the arrival gate. At every segment end that has a dwell (a hold-0 vertex too, where production uses a 1 s dwell) the timer waits until every driving zone's
   reading is within `progress_band_c` (3 C default, profile_executor_ramp_assist.c) of the target, or stalled for 300 s. The bottom zone sits 7 to 8 C under the vertex at the moment the setpoint
   stops (the PID is at the rail), and creeps the last 4 C at about 0.8 C/min. R_0_22000 plain cone 6: seg 0 gate 300 s (the log shows the bottom zone 1114.7 C against 1122.2 C, gate open when it read 1118.5 C),
   seg 1 gate 210 s: 509 s = 0.141 h, matching the +0.141 h. BTFB04 gates 290 + 160 + 250 + 180 s = 880 s. On the real kiln the figures may differ; this is a sim effect of the bottom zone lagging.
   The mirror has no gate (0 s), which is the 0.1 to 0.4 h of the ROADMAP row; "arrival gate 550 to 730 s" is the total of such waits over a multi-vertex plan (here 370 to 890 s).
2. With ramp assist off the same rows end within 0.001 to 0.03 h of the plan (R_0_22000 median +0.009 h). So the gate and the family around it are the whole difference on x1.
3. Cone effect. The gate waits while the zones sit at the vertex temperature, which adds heat work: plain cone 6 +0.20 / +0.22 / +0.21, plain cone 04 +0.32 / +0.38 / +0.33, plain cone 10 +0.25 / +0.27 / +0.25,
   BTFB04 +0.10 / +0.13 / +0.12 on nominal x1, against 0.00 to +0.03 with assist off. Rows with a planned 10 minute peak hold (h10) show ++0.01 to +0.05: the dwell credit pays most of the wait back.
   On the fast plant a cone-6 h10 row shows +0.74 / +0.77 / +0.75 (extra +0.54 h, R_1_22000; the part of it that is lock and stretch was not split). So the executor over-fires hold-0 rows by 0.1 to 0.35 cone against a plan that assumes no wait;
   whether the wait should be credited to the plan (shorter last ramp or a plan-aware dwell) is the open design question.
4. Slow and x1.5 plants add the ramp lock (25 C band): +0.1 to +3.6 h. The lock does not need ramp assist: with assist off (stretch 0, gate 0) the slow x1.5 rows still end 0.7 to 2.4 h late with
   ramp lock hours equal to that (plain cone 6 +2.17 h, lock 2.21 h; h10 cone 6 +1.96 h, lock 2.03 h). With assist on the lock and stretch hours are larger than the extra hours (5.0 h against +2.5 h on plain cone 6): they are flag durations, not added time. The stretch budget caps it at 2 x the planned time (not reached here); lead back-off is 0 s in
   all 108 firings (it needs a weak laggard), so it is not a cause; no "peak-hold floor" by that name exists in the executor, and the hold end rule does not move the time here (it scores at the start of the final cool).
   Assist off on slow x1.5 leaves a median 1.65 h of the 1.95 h; the assist adds about 0.3 h (gate and stretch) on top of the lock.
5. Low-temperature holds: 23 of the 36 low holds (target under 700 C, hold above 0) in the 108 firings ran more than 60 s over the planned hold. Cause is arrival wait (stretch 0), 105 to 300 s on the 90 C / 120 C hour
   holds. Exception DRY6 (120 C reached at 500 C/h): the ramp stretch is 785 to 1356 s and the dwell waits another 404 to 1050 s: a 1 h plan hold becomes 4010 to 4700 s.

Recommendation Q3: accept the gate (it is the EA-02 intent: do not count the hold while a zone is 25 C low; here the band is 3 C), but fix the plan comparison: either score hold-0 rows against a plan that includes the expected
gate time, or let the gate credit the planned dwell time of the next segment. If the owner wants hold-0 rows to land on the plan cone, the cheapest knob is the 3 C band for hold-0 vertices (a hold-0 dwell exists only to
make the segment change event-driven). No firmware change made here.

## Result: the two notices built (2026-12-22, tcstep and the no-model start warning)

Both are notices, never a fault or a stop. Data: `docs/sim/data/tcstep_*.csv`, runner `tcstep_study.py`, tables `tcstep_report.py`. Same six plants, profiles and 600 C injection point as Q1; guards unchanged.

### What was built
- tcstep (executor, `profile_executor_ridethru.c tcstep_tick`, per-zone state in `zone_runtime_t`): per zone, every 10 s the reading is compared with the sample before. A change of 25 C or more is a candidate when the
  sample before it was smooth (it moved 10 C or less; a fall or rise already under way is a fast excursion, not a step). The candidate latches a per-zone notice for the rest of the firing when, for the next six samples (60 s), the
  reading stays on the same side of where the pre-jump trend would be, at least 15 C away, and its offset stays between 0.5 and 1.5 times the offset at the jump (the plant answers a step: a high step makes the PID cut the heat and the
  true temperature falls about 4 C per 10 s at 1200 C, so the offset may shrink by half). A spike or excursion that fails this goes to a suppress state in which the return itself is not a candidate (up to 10 minutes, ended
  as soon as the reading is back within 15 C of the old trend). Readings only count in a RUNNING firing; an invalid or open reading, a ride-through zone or an autotune run restarts the sampling (they have their own notes); a pause skips the executor's control block, so `profile_executor_resume()` restarts the sampling (the kiln cools while paused; the first sample after resume is not compared with the one before the pause; a latched notice is kept); a reading held by the
  15 s dropout hold only pauses it (without that, the hold hid the start of every step of 50 C or less: 0 of 48 rows at first). The setpoint is never an input.
- Lid / door discriminator (review fix M2): a real thermocouple step affects one zone, a lid or door event moves every zone. A candidate is dropped (suppress state) when another valid running zone (not in ride-through, not held, valid reading) moved 10 C or more the same way over the same 10 s sample. All zones sample on ONE shared 10 s clock (`s_exec.ts_clock_s`, `tcstep_clock()` once per executor tick): a zone with a dropout hold skips a sample and keeps its pre-hold previous sample, so no zone's phase shifts. With one clock a peer's move for this sample is its stored `ts_dmv_c` for zones earlier in the loop (already sampled this tick) and its raw reading minus its previous-sample value for later ones. A peer counts only when it is active, not faulted (a zone that tripped under continue_on_zone_trip keeps a valid reading but its tick stops), not in ride-through, not held, not latched, valid now, and it took the previous shared sample (and, for an earlier peer, this one too, consecutively). During the 60 s confirm window the same test is repeated at every sample: a lid fall that straddles two samples (zone -26 C while the peers moved -9, then the peers -20) goes to the suppress state. A single-zone kiln keeps the plain rule. Two consequences: a zone whose notice has latched is excluded as a peer (on a 2-zone kiln, after one zone latched a real step, a later lid left open can latch the other); and a genuine common-mode step on every zone at once is treated as a lid and is not reported.
- Output: `/api/profile_exec` `tc_step`, per zone the signed size in C (0 none), present only when a zone has one; kept after the run ends until the next start, like the other advice notes; one log line when it latches.
  Main page run card text, the size converted as a DIFFERENCE (x 9/5 in F, no +32): "Zone N: reading jumped by -60 °C; check the thermocouple. The firing continues." No LCD line: no existing LCD notice line carries the dropout, current-drift or no-current notes either, and a new one would not fit 320x480 without scrolling. No firing-event log exists for notices; the firing log line above is the record.
- Start warning (page side, no httpd or C change): the Start button opens its confirm popup (same one as the feasibility notice, the "Start firing anyway" button still starts) with
  "Zone N has no heating model; run autotune for best results." for each zone of the profile that is a heater zone in PID or PID_FUZZY mode, has gains, and has no stored model with K, tau and dead time all above 0 (the executor's own feed-forward test).
  A zone without gains keeps the start refusal; a missing loss model alone is not checked (Q2: no effect); the autotune start never goes through the Start button, so it never shows it. It is computed from `/api/zones` and the profile's `zone_mask` that the page already holds.

### Measured (sim_realexec, real executor, 1296 step runs + 48 no-fault + 64 weak-Top + 324 spikes + 54 lid-style falls + 36 all-zone falls + 162 hold steps; re-run after the review fixes and the shared sample clock: identical counts, latch times 1 to 3 s later in places; the first shared sample after a gap (invalid reading, ride-through exit) only primes, which removed 3 false notices on 50 s spikes that the shared clock alone had let through)
False notices: 0 of 48 no-fault firings, 0 of 64 weak-Top firings (2 and 50 of those end in a trip, judged up to it), 0 notices on any zone other than the stepped one.

| step C | zone | rows | notice | ride-through entered (own note) | neither | median s after the step |
|---|---|---|---|---|---|---|
| +50 / +60 / +75 / +100 | bottom, middle (J7), top | 48 each | 48 each | 0 | 0 | 64 to 66 |
| -50 | bottom, middle (J7) | 48 each | 48 each | 0 | 0 | 67, 69 |
| -50 | top | 48 | 47 | 1 | 0 | 66 |
| -60 / -75 / -100 / -200 | bottom, top | 48 each | 0 | 48 each | 0 | (the existing drop check, about 20 s) |
| -60 / -75 / -100 / -200 | middle (J7) | 48 each | 48 each | 0 | 0 | 80 (15 s dropout hold, then the 60 s) |

Totals: 911 notices, 385 ride-through entries (which carry their own "reading dropped" note), 0 silent: every step of every size on every zone is announced one way or the other (before: nothing saw +50, +60 or +75, 0 of 414 rows, and the J7 zone never rides through, 0 of 92 at -100 and -200).
Latch time 61 to 87 s after the step (10 s sample phase + 60 s persistence, +15 s on a fall the hold bridged). Reported size within 8 C of the injected step (median 1 C).

| case (6 plants x 3 profiles x 3 zones) | rows | notices |
|---|---|---|
| spike of +80 or -80 C for 2 s | 54 + 54 | 0 |
| spike for 30 s | 54 + 54 | 0 |
| spike for 50 s | 54 + 54 | 0 |
| lid-open style fall, -80 C in 20 s, linear recovery over 5 min | 54 | 0 |
| every zone falls 30 or 40 C in 10 s and stays (RX_STEP_ALL=1, a lid left open) | 36 | 0 |
| step in the peak hold (8 C under the profile's own peak): -40 C | 54 | 54 |
| step in the peak hold: -60 C | 54 | 31 (the other 23 rode through, 2 of them ended FAULT later) |
| step in the peak hold: +60 C | 54 | 34 (18 end FAULT within 1 to 2 s: the step puts the reading over the ceiling, 2 end at the hold end less than 70 s later) |

What the lid case does: a fast fall that a sample lands in the middle of is not a step (the sample before it already moved more than 10 C), and one it lands cleanly on does not stay within 0.5 to 1.5 times its first offset while the fall continues, so
nothing latches at any phase of the sampling (the unit test runs 10 phases). A fall that is complete within one 10 s sample and recovers over 5 minutes WOULD latch (the offset shrinks about 16 C of 80 C in 60 s, inside the 0.5 band); that is a reading that fell 80 C in under 10 s,
which is what a thermocouple fault looks like, not a lid, and the note is advice only.
Two earlier persistence rules were measured and replaced: offsets within 15 C of the jump offset latched 1 of 54 lid rows (a sample pair that landed mid-fall, size -22), and all offsets within 12 C of each other left the lid at 0 of 54 but saw only 23 of 54 hold steps of +60 C (the plant's own cooling moves the offset 24 C in 60 s); the final rule above gives 0 of 54 and 34 of 54 (the other 20 end within 18 s).

### Limits
- Under 25 C, or a drift that arrives over several samples, is not seen (nor is it a step).
- A zone in ride-through, or a step right at a hold-bridged dropout that does not stay, is not reported by this note.
- A zone that tripped and a zone whose notice already latched are no peers; a common-mode step on every zone at once reads as a lid and is not reported. A fall that straddles more than two samples with the peers moving under 10 C per sample is not recognised.
- It says the reading moved and stayed, not that it is wrong. On a one-zone kiln a step the kiln really made (a door that was left open and stays open) also latches; with two or more zones it is dropped by the peer test when the others move 10 C or more with it (36 of 36 all-zone falls silent).
- Ware results of the steps are unchanged (this is a notice); the ride-through duty copy is RTCLOSED_STUDY's.
- Budgets (target build of the fix tip; the figures before the shared clock were executor_task_entry frame 688 B, deepest executor path 3440 of 3440 B, httpd 4576 of 4608 B, `.dram0.data` 24866 of 25000 B, `.dram0.bss` 63936 of 65700 B; the final figures are in the commit message): `tcstep_tick` is a leaf-like noinline function with scalar locals plus one log call, the web change is page-only, and the JSON adds at most about 40 B to a document that has 256 B of margin at the real worst case (checked by the host test).

## Not verified
- Profile indices 18 to 23 (built-ins) were not run; the matrix substitutes 5 profiles of the available 0 to 17.
- Guard 8 was not run inside the executor (the stub has it off); its rows are an offline replay of the production rule on the 10 s readings. The witness-cone gross check was not measured.
- JUMP was not tested against real thermocouple spikes, relay-switching noise or a lid fall; only the sim's noise (0.3 C) and the 112 no-fault firings.
- One injection point (600 C on a ramp). A step during a hold or the peak is not covered (guard 1's window artefact would not appear in a hold-0 plateau the same way).
- Ride-through behaviour for rows ending FAULT after the step: the fault cause was taken from the first TRIP line (guard number), not traced further.
- The J7 middle zone's guard 1 asymmetry at -50 (3 of 46 against 33 of 46 on the bottom) is not explained.
- The recorded 17.077 h fixed-gain result moved to 14.203 h at this tip; I did not bisect which change moved it.
- The sim is the owner_real plant with no real-kiln data; real lag and the real guard-8 spread may differ.
