# G1QUICK study: a QUICK (dwell-only) autotune result detects a noisy-frozen thermocouple late

Status: study done 2026-12-24, fix pending ruling. Host simulation only; nothing was run on the kiln. No firmware behaviour is changed by this commit.
Data, scripts and scratch patch text: `docs/sim/data/g1quick/`.

## 1. Is it on dev today

Yes. Reproduced on dev (`ae1d36cbc`) on six plants: 3-zone bare, 3-zone tube (tau 0 and tau(T)), 3-zone fixed60, 1-zone bare, 1-zone tube (`KILN_ONEZONE=1`). The default tube study with the harness switches off is byte-identical to dev (305 checks, 0 failed).

Rows: noisy-frozen thermocouple (+0.3 C noise) on zone 0, in the 300 C ramp (CT off and on) and in the 1150 C row. Time is the guard trip, then true field temperature.
"Nominal" = the plant's own FULL result (Kp 0.0162 / Ti 257 for tube0, Kp 0.0128 / Ti 855 for fixed60), or the tube0 FULL gains where the plant's own relay aborts.
"Own gains" = the result a skipped relay stores (the no-relay SIMC formula; a fit failure stores the same gains on these plants).

| Plant | Gains | 300 C ramp, CT off | 300 C ramp, CT on | 1150 C row |
|---|---|---|---|---|
| 3z bare | nominal Kp 0.0162 Ti 257 | G1 957 s (0:15) 424 C | same | G1 1040 s (0:17) 1213 C |
| 3z bare | own Kp 0.0101 Ti 4896 | G3 8463 s (2:21) 773 C | G1 9958 s (2:45) 867 C | G1 1938 s (0:32) 1244 C |
| 3z tube0 | nominal | G1 1085 s (0:18) 427 C | same | G1 933 s (0:15) 1204 C |
| 3z tube0 | own Kp 0.0093 Ti 4479 | G3 8734 s (2:25) 785 C | G1 10077 s (2:47) 868 C | G1 1902 s (0:31) 1229 C |
| 3z tube tau(T) | nominal | G1 1003 s (0:16) 428 C | same | G1 935 s (0:15) 1208 C |
| 3z tube tau(T) | own Kp 0.0096 Ti 4499 | G3 8676 s (2:24) 781 C | G1 10077 s (2:47) 869 C | G1 1771 s (0:29) 1234 C |
| 3z fixed60 | nominal Kp 0.0128 Ti 855 | G1 2081 s (0:34) 504 C | same | G1 2037 s (0:33) 1252 C |
| 3z fixed60 | own Kp 0.0095 Ti 4524 | G3 8619 s (2:23) 783 C | G1 9091 s (2:31) 814 C | G1 1984 s (0:33) 1234 C |
| 1z bare (large one-zone) | nominal Kp 0.0163 Ti 237 | G1 900 s (0:15) 423 C | same | G1 1103 s (0:18) 1214 C |
| 1z bare | own Kp 0.0105 Ti 4883 | G1 9865 s (2:44) 956 C | same | G1 1936 s (0:32) 1246 C |
| 1z tube0 | nominal | G1 1074 s (0:17) 434 C | same | G1 806 s (0:13) 1198 C |
| 1z tube0 | own Kp 0.0099 Ti 4563 | G1 8836 s (2:27) 884 C | same | G1 1774 s (0:29) 1230 C |

The 3z bare relay aborts on its own, so its "fit" arm has no result. The 3z rows with CT off end on guard 3 on zone 1 (the healthy neighbour), not on the stuck zone.

## 2. Mechanism (3z bare, own gains, 300 C ramp, zone 0; trace in `data/g1quick/logs/`)

The stored dead time of a QUICK result is too long (cold tangent, scaled). The derived PID functional range is max(25, 2 k' (1-u)(L - w/2)) and comes out near 41 C, larger than the 25 C ramp-lock band. A locked zone (error 25 to 28 C) therefore stays in the linear PI region at duty about 0.4 and does not saturate to full duty. Ti is 0.3 tau (about 4500 s), so the integral lifts the duty by only about 0.34 per 6000 s. Guard 1 waits for two reasons. First, its progress window opens only while the commanded duty is at least 0.5 (`progress_duty_min`); during the lock the duty is 0.35 to 0.45, so the window resets every tick until the integral passes 0.5 at about t+2700 s. Second, a window is judged only if its average rail-normalised duty is at least 0.85 (`THERMAL_GUARD_G12_AT_RAIL_FRAC`), which is reached at about t+8700 s. Guard 3 waits because it judges only heat-off windows, and the stuck zone is never heat-off; the 8463 s G3 trip is on zone 1, a healthy neighbour held at low duty by the lock while the runaway zone 0 (771 C true) heats it by more than 20 C. So guard 3 is not a model-duty check, and candidate M is not a duplicate of it. In the 1150 C row the lock is not held (error under 25 C) and the duty climbs 0.70 to 0.98 through P only. The first 900 s window averages 0.78 (under 0.85) and is not judged; the next window averages 0.90 and trips at 1938 s. Nominal gains trip at the first window end (about 1040 s).

## 3. Candidates (scratch patches, all env-switched, off = bit-identical to dev)

- P (lock push): duty ramps to full in at most P seconds while the zone is locked and lagging, outside the PI integral. Patch in `g1q_drivers_candidates_PMDR.patch.txt` (executor) and `g1q_all_scratch_and_harness.patch.txt` (harness copy).
- M (model duty threshold): guard 1 judges and opens its window when duty exceeds k times the model hold duty (floor 0.25), only while error is above the arrival band.
- D (clamp the cold tangent dead time to max(90 s, 1.5 x first response) before the QUICK gain formula).
- R (new): cap the derived PID functional range at the ramp-lock band (25 C). Direct fix of the cause in section 2.

### 3a. Blind-TC rows with own gains (300 C ramp / 1150 C row; CT on equals CT off)

Target: time within 20 % of nominal, field within 15 C of nominal.

| Candidate | 300 C ramp (s, true C) | 1150 C row (s, true C) | Meets target |
|---|---|---|---|
| none (dev) | 8463..10077 s, 773..956 C | 1771..1984 s, 1229..1246 C | no |
| P600 | 1407..1644 s, 450..466 C | unchanged | 300 row: near; 1150: no |
| D | 3z bare 1122/429, tube tau(T) 1089/431, tube0 1623/475, fixed60 1282 | unchanged | 3 of 4 plants on 300 row; 1150 no |
| R (cap 25 C) | 1022..1308 s, 424..439 C | unchanged | 300 row: yes (tube0 1303 s is +20 % and +12 C vs 1085 s); 1150 no |
| M k=1.25 | 887..1098 s, 351..357 C (earlier than nominal) | 871..1084 s, 1181..1195 C | yes, both rows |

M k=2 gives the same blind rows on the 300 C ramp; the 1150 C row needs k near 1.25 (threshold 0.69).

### 3b. False trips on healthy kilns

The default tube study runs every healthy g12study row, the weak and slow C10RPL rows, the aged near-peak rows, the momentary thermocouple drop rows (tcdrop) and the large one-zone rows. The e3q run covers the QUICK presets and the healthy FULL presets (g2b healthy pins).

| Candidate | Default study (305 checks) | New false trip | e3q healthy pins |
|---|---|---|---|
| P600 | 0 failed; 20 lines differ (small_tau30 hold-at-peak: G1 939 s becomes Pico S8 1087 s) | no | 1 gate group: forced-window check (72 of 100) fails |
| D | 0 failed, 0 lines differ | no | no healthy trip |
| R (cap 25 C) | 0 failed; 4 lines differ (fixed60 dead-element G4 1099 s becomes G1 1071 s, earlier) | no | no healthy trip; several of the 12 failed gates are `paired_trip_g3` (2 to 5 runs) on small and fit-failed presets |
| M k=1.25 or 2 | 6 pins fail; 18 lines differ (dead element and K4 rows earlier, e.g. 939 to 860 s; tube tau(T) 300 C row 1003 to 1207 s) | no (a first, over-broad version tripped guard 2 at 19.21 h on a weak row; the arrival-band refinement removed it) | yes: one healthy guard 1/2 trip on `size_6h_3z` (check `g2b healthy pin`) |

No candidate moved the weak-kiln must-finish-short rows, the aged near-peak rows or the momentary-drop rows to a trip. Not run separately per candidate: a large one-zone healthy firing under P, D, R, M beyond the rows inside the default study and the e3q 1-zone presets.

### 3c. Firing accuracy (e3q fit-failed and healthy presets, M1 over/under worst)

| Candidate | Largest change in over or under (cone-equivalent C, 19 preset rows) | Trip count change |
|---|---|---|
| D | 0.32 | 0 |
| R | 0 | 0 |
| P | 0 | 0 |
| M | 0 | +1 (`size_6h_3z`) |

All within the 0.35 target. The table covers only the preset rows that report "closed loop ... M1 over/under"; cone error per zone and duration were not tabulated for every preset.

### 3d. Pins moved

Counts are failed checks against the dev baseline run of the same exe (baseline: 0 failed everywhere). Pins were not re-pinned.

| Gate | P600 | D | R | M |
|---|---|---|---|---|
| sim_tube_study | 0 | 0 | 0 | 6 (noisy-frozen pinned rows, tube tau(T) 300 C ramp row) |
| sim_at_e3q | 32 | 22 | 12 | 1 |
| sim_witness | 0 | 0 | 0 | 0 |
| sim_realexec | 0 | 0 | 0 | 0 |

## 4. Recommendation

Adopt R (cap the PID functional range at the ramp-lock band) as the fix, not a guard change. Reason: it removes the cause (a QUICK stored dead time makes the range exceed the lock band, so the locked zone never saturates). It moves 0 tube-study pins, 0 witness, 0 realexec, 12 e3q gates, adds no false trip, and brings the 300 C row to 1022..1308 s (nominal 957..2081 s). It needs no peer zone and no current sensor, and the thermocouple-drop rule is untouched.
Cost: 12 e3q gates move and need a ruling and re-pin (fit-failed small presets, `paired_trip_g3` shows 2 to 5 runs); tube0 is borderline (+20 %, +12 C).
The 1150 C row stays at 29..33 min and 1229..1246 C true for R, D and P (nominal 13..18 min, 1198..1214 C). Only M closes it, at the cost of 6 tube pins and one healthy false trip on `size_6h_3z`, so M is not recommended as measured.
D is the second choice (0 tube pins, 22 e3q gates, tube0 misses the target at 1623 s and 475 C). P is not recommended (32 e3q gates, 1150 row unchanged).

## 5. Open questions for the coordinator

1. Accept the 1150 C row at about 30 min (about +30 C true field over nominal) under R, or fund a signal for it (M needs the false trip on `size_6h_3z` resolved first).
2. Rule the 12 e3q gate moves under R.
3. The QUICK Ti (0.3 tau, about 4500 s against 257 s FULL) is untouched by any candidate; a Ti cap was not measured.

## 6. What could not be measured

- No kiln and no hardware. Everything is host sim on a plant model.
- Per-candidate runs of a separate large one-zone healthy firing, and per-zone cone error for every preset, beyond the rows listed above.
- The CT-on and CT-off rows are identical on the 300 C ramp except the 3z own-gain arm, so a plant with no current sensor is covered only through the CT-off column.
- M was re-measured on the blind rows and the default study after the arrival-band refinement; the earlier unrefined M numbers are not in the tables.
- Exes were taken from builds at 18:47; the candidate switches exist only in scratch patch text (`g1q_*.patch.txt`).

## 7. Harness switches kept (default off)

`KILN_G1Q_TRACE` (trace of setpoint, lock, error, P/I/duty and guard 1/3 state), `KILN_G1Q_GAINS=fit|skip`, `KILN_G1Q_GAINSFROM`, `KILN_G1Q_CFGS`, `KILN_G1Q_ROWS`, `KILN_TUBE_PART=g1quick`, and the `sfe_probe` PID-term fields. Scripts: `g1q_matrix.ps1`, `g1q_run.ps1`, `g1q_summ.py`.
