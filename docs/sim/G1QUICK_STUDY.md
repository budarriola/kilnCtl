# G1QUICK study: a QUICK (dwell-only) autotune result detects a noisy-frozen thermocouple late

Status: R built 2026-12-24 (section 8), host simulation only, not kiln-verified. Sections 1 to 7 are the study as written before the ruling.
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

## 8. As built (G1QUICK-R, 2026-12-24)

Ruling: R adopted (BUT see 8d: blocked by e3q guard 3 trips on small kilns); P and M rejected as measured; D not adopted now; the Ti cap measured, then decided by the coordinator's rule (below). Host simulation only, nothing run on the kiln or hardware, not kiln-verified. A kiln needs a firmware update to get it.

### 8a. What changed

- `pid_range_model.h`: `pid_range_from_model()` returns at most `PID_RANGE_MODEL_CAP_C`, defined as `PROFILE_EXECUTOR_RAMP_LOCK_BAND_C` (the lock band's own constant, not a second 25). Order: non-finite model, then the kiln-span bound, then the cap, then the 25 C floor.
- One definition serves both callers. At run start `zone_refresh_pid_range()` (profile_executor_feedforward.c) derives the range from the stored model, so a QUICK result already stored on a kiln gets the capped range with no new autotune. At autotune time `az_res_model()` (autotune_engine_allzones_relay.c) stores `pid_range_c` from the same function: the result offered to the user and the range the firing uses are the same number, now at most 25 C. The user sees `pid_range_c` of 25 C where a QUICK result showed about 41 C.
- Floor and cap are both 25 C today, so the derived range is 25 C for every finite model. FULL results are not special-cased: any FULL result whose range was already 25 C is bit-for-bit unchanged (proved by the unit tests and by 0 moved pins in the tube study, witness and realexec). A FULL result with a range above 25 C (a long dead time) is capped as well; the e3q gates that moved are listed in 8d.
- Unit tests (`test_sim_firing_eval.c`, E3u section; `test_autotune_engine_prestart.c`, known-plant range check): a range above the band is capped at the band, a model inside the band stays at the floor, the boundary, a 1.5 x band range is capped, the cap equals the lock-band constant, the executor and the helper agree.
- Pins: `sim_tube_study.c` `part_g1quick_pins()` (in the default run, about 10 s of the run, under 15 %). Own QUICK gains (relay skipped), noisy-frozen thermocouple on zone 0, CT off, six plants, 300 C ramp and 1150 C row: guard 1, time at most measured + 10 %, true field at most measured + 10 C.

### 8b. Ti cap measurement (decision rule of the ruling)

Scratch switch `KILN_G1Q_TICAP` (Ti_used = min(Ti_stored, cap) where the stored gains are loaded; removed again). Own QUICK gains, noisy-frozen thermocouple, CT off. Time in s (true field in C). Nominal = the plant's FULL result (3z bare uses the tube0 FULL result).

300 C ramp row:

| Plant | nominal | R alone | R + cap 600 | R + cap 900 | R + cap 1200 | R + cap 1800 |
|---|---|---|---|---|---|---|
| 3z bare | 957 (424) | 1132 (430) | 1077 (425) | 1098 (422) | 1115 (424) | 1115 (429) |
| 3z tube0 | 1085 (427) | 1303 (439) | 1230 (432) | 1253 (435) | 1265 (435) | 1278 (436) |
| 3z tube tau(T) | 1003 (428) | 1105 (433) | 1077 (427) | 1086 (428) | 1087 (431) | 1095 (432) |
| 3z fixed60 | 2081 (504) | 1308 (439) | 1242 (429) | 1253 (430) | 1270 (435) | 1282 (436) |
| 1z bare | 900 (423) | 1022 (424) | 985 (420) | 1003 (421) | 1003 (420) | 1008 (423) |
| 1z tube0 | 1074 (434) | 1242 (437) | 1181 (433) | 1201 (434) | 1211 (434) | 1218 (435) |

1150 C row:

| Plant | nominal | R alone | R + cap 600 | R + cap 900 | R + cap 1200 | R + cap 1800 |
|---|---|---|---|---|---|---|
| 3z bare | 1040 (1213) | 1938 (1244) | 1103 (1203) | 1881 (1249) | 1881 (1247) | 1879 (1245) |
| 3z tube0 | 933 (1204) | 1902 (1237) | 1834 (1242) | 1951 (1245) | 1827 (1236) | 1962 (1240) |
| 3z tube tau(T) | 935 (1208) | 1771 (1234) | 1902 (1250) | 1833 (1244) | 1835 (1243) | 1835 (1240) |
| 3z fixed60 | 2037 (1252) | 1984 (1234) | 1985 (1247) | 2046 (1245) | 2051 (1244) | 2034 (1237) |
| 1z bare | 1103 (1214) | 1936 (1246) | 1099 (1202) | 1043 (1202) | 980 (1197) | 1878 (1245) |
| 1z tube0 | 806 (1198) | 1774 (1230) | 1002 (1195) | 1832 (1240) | 1888 (1241) | 1835 (1236) |

Plants within 25 % of the nominal time and 15 C of its field on the 1150 C row (needs 5 of 6):

| Cap | Plants meeting | Which |
|---|---|---|
| R alone | 1 of 6 | fixed60 (its nominal is also slow) |
| 600 s | 4 of 6 | 3z bare, fixed60, 1z bare, 1z tube0 |
| 900 s | 2 of 6 | fixed60, 1z bare |
| 1200 s | 2 of 6 | fixed60, 1z bare |
| 1800 s | 1 of 6 | fixed60 |

**Decision: R alone.** No cap meets the rule (at best 4 of 6, at cap 600 s), so no cap is adopted. The 1150 C row stays the remaining gap: 29 to 33 min and 1230 to 1246 C true field against 13 to 18 min and 1198 to 1214 C with FULL gains (fixed60 excepted, nominal 34 min). The cap-600 gain on four plants is not reproducible across plants (tube tau(T) and tube0 got no closer or slightly worse), so it is not a lever. The healthy-row and cone-error comparisons were measured for R alone only (8c, 8d): a cap that fails the 1150 C criterion cannot be adopted whatever those rows show.

### 8c. Before / after, blind thermocouple, own QUICK gains (CT off; CT on is the same on the 1150 C row and on the 300 C row except the 3z arm)

| Plant | 300 C ramp before | 300 C ramp after R | 1150 C row before | 1150 C row after R |
|---|---|---|---|---|
| 3z bare | G3 8463 s (2 h 21 min) 773 C | G1 1132 s (18 min 52 s) 430 C | G1 1938 s 1244 C | G1 1938 s 1244 C |
| 3z tube0 | G3 8734 s (2 h 25 min) 785 C | G1 1303 s (21 min 43 s) 439 C | G1 1902 s 1237 C | unchanged |
| 3z tube tau(T) | G3 8676 s (2 h 24 min) 781 C | G1 1105 s (18 min 25 s) 433 C | G1 1771 s 1234 C | unchanged |
| 3z fixed60 | G3 8619 s (2 h 23 min) 783 C | G1 1308 s (21 min 48 s) 439 C | G1 1984 s 1234 C | unchanged |
| 1z bare | G1 9865 s (2 h 44 min) 956 C | G1 1022 s (17 min 2 s) 424 C | G1 1936 s 1246 C | unchanged |
| 1z tube0 | G1 8836 s (2 h 27 min) 884 C | G1 1242 s (20 min 42 s) 437 C | G1 1774 s 1230 C | unchanged |

The tube0 300 C row (1303 s) is +20 % and +12 C against its FULL-gains row (1085 s, 427 C). Accepted by ruling, pinned.

### 8d. e3q: R is not neutral for healthy small kilns (found while building; NOT re-pinned)

`sim_at_e3q` (alone, 12 gate lines fail under R). Eight gates are real loosenings, far over 20 %, so none is re-pinned. Four are listed `k_shift` entries that no longer fire; they are not removed (see below). `check_e3q_shift_bounds.ps1 -Base origin/dev`: PASS (e3q table untouched).

| Preset | Metric | Gate (dev) | Under R |
|---|---|---|---|
| size_20min_1z (FULL result) | paired_trip_g3 | 0 | 5 of 5 seeds |
| size_20min_1z | e3y_p2p_excess | 1.5 | 1.859 |
| small_tau30_pwr0p7 (FULL) | paired_trip_g3 | 0 | 5 |
| small_tau60_pwr1p5 (FULL) | paired_trip_g3 | 0 | 5 |
| size_20min_1z@fitfail | paired_trip_g3 | 0 | 5 |
| size_20min_1z@fitfail | e3y_mean_hi | 0.5 | 0.666 |
| small_tau30_pwr0p7@fitfail | paired_trip_g3 | 0 | 2 |
| small_tau60_pwr1p5@fitfail | paired_trip_g3 | 0 | 4 |

Listed shifts that now have no hit: small_tau30_pwr0p7 e3y_rms_excess, small_tau60_pwr1p5 e3y_over_worst, size_20min_1z@fitfail over_excess, small_tau60_pwr1p5@fitfail e3y_settle_excess. Their metrics vanish because the same closed-loop runs now end in guard 3, so removing the entries would hide a regression; they are left in place.

Meaning: pooled over the three small presets the closed loop with the autotune result trips guard 3 ("heat commanded off 120 s but temperature rose over 20 C, possible welded relay") in 15 of 74 firings (ORACLE gains 0 of 74, Fisher p 2.8e-05). The affected main-pass results are FULL, not QUICK. R caps every derived range above the band, so a FULL result of a small, fast kiln with a long dead time (range above 25 C by design) loses the wide range that kept its overshoot down, overshoots, and guard 3 reads the overshoot as a stuck relay. The ruling's premise that FULL results are untouched holds only for FULL results whose range is already at or below 25 C. The tube study (305 checks, now 335 with the pins), witness and realexec were not affected.

What is not available: the kind of a result (FULL or QUICK) is not stored with the zone model, so the executor cannot cap QUICK results only. Options for the coordinator (not built): (1) store a "range capped" flag or the kind with the zone model and cap only QUICK and SKIPPED; (2) cap only when the stored dead time exceeds a multiple of the first response, which needs the response stored; (3) accept R and re-rule the guard 3 closed-loop gates for the small presets; (4) D at autotune time (shortens the stored dead time, 0.32 cone effect, rejected for now).

## 9. R2 (cap that depends on the integral time): measured, not adopted

Coordinator ruling 2026-12-24 (after 8d): replace the flat cap by one that applies only when the integral is too slow to saturate a locked zone, no stored-field change. Built as scratch (patch text `data/g1quick/g1q_r2_scratch_not_adopted.patch.txt`, reverted from the tree), host simulation only.

### 9a. The control law and the guard threshold

`pid.c` (`pid_update_terms_ex`): output = kp (b sp - T) + ki integral(e) + kd d + ff, b = 1, ki = kp / Ti. An error outside `pid_range_c` skips the PID and commands full duty. The code is not of the form (e + I / Ti) / range: kp is independent of the range, so the range decides only where the output jumps to 1. A locked zone (error about the 25 C band) inside the range has u(t) = kp band (1 + t / Ti) from a zero integral (ff ignored: conservative). Guard 1 judges a window only at an average duty of at least `THERMAL_GUARD_G12_AT_RAIL_FRAC` = 0.85 of the rail (the window opens at `progress_duty_min` 0.5; 0.85 is the stricter and is used). So t_sat = 0 if kp band >= 0.85, else Ti (0.85 / (kp band) - 1). Cap rule: range = band when t_sat > T_max, else the derived range.

### 9b. (a) Blind-thermocouple rows (own QUICK gains, noisy frozen, CT off)

T_max 300, 600 and 900 s give identical rows, equal to the flat cap (8c): every QUICK zone has t_sat of 8800 to 14100 s, far above 900 s, so each is capped at every T_max. 300 C ramp row, against the nominal rows: 3z bare 1132 s / 430 C (957 s / 424 C), tube0 1303 / 439 (1085 / 427), tube tau(T) 1105 / 433 (1003 / 428), fixed60 1308 / 439 (2081 / 504), 1z bare 1022 / 424 (900 / 423), 1z tube0 1242 / 437 (1074 / 434): all six within +25 % and +15 C, at each T_max. 1150 C row: 1771 to 1984 s and 1230 to 1246 C, unchanged (the gap). The decision therefore rests on (b).

### 9c. Printed values (SKIPPED results of the six QUICK plants; kind 2; range shown by the autotune result)

| Plant, zone | Kp | Ti (s) | range uncapped (C) | t_sat (s) | range after R2, any T_max <= 900 |
|---|---|---|---|---|---|
| 1z bare | 0.01049 | 4883 | 25.00 | 10941 | 25 (the executor derives its own at the setpoint) |
| 1z tube0 | 0.00989 | 4563 | 32.55 | 11118 | 25 |
| 3z bare z0 / z1 / z2 | 0.01006 / 0.00888 / 0.01190 | 4896 / 4987 / 4918 | 26.13 / 43.66 / 25.00 | 11653 / 14101 / 9133 | 25 |
| 3z fixed60 z0 / z1 / z2 | 0.00951 / 0.00979 / 0.01127 | 4524 / 4506 / 4602 | 34.05 / 30.79 / 25.34 | 11657 / 11149 / 9285 | 25 |
| 3z tube0 z0 / z1 / z2 | 0.00930 / 0.00949 / 0.01106 | 4479 / 4454 / 4499 | 36.95 / 34.73 / 27.32 | 11896 / 11509 / 9336 | 25 |
| 3z tube tau(T) z0 / z1 / z2 | 0.00959 / 0.00986 / 0.01130 | 4499 / 4469 / 4392 | 32.94 / 29.87 / 25.35 | 11453 / 10943 / 8827 | 25 |

The three e3q presets that failed under the flat cap (their FULL result, kind 1, as the executor uses it in the closed loop):

| Preset | Kp | Ti (s) | range uncapped (C) | t_sat (s) | range after R2 for T_max 300 / 600 / 900 |
|---|---|---|---|---|---|
| size_20min_1z | 0.00408 | 1182 | 106 at the result, 259 at the executor's setpoint | 8676 | 25 / 25 / 25 |
| small_tau30_pwr0p7 | 0.00456 / 0.00501 | 1135 / 1026 | 41.6 / 38.6 | 7331 / 5945 | 25 / 25 / 25 |
| small_tau60_pwr1p5 | 0.00393 / 0.00470 / 0.00402 | 1070 / 990 / 1070 | 189 / 160 / 185 | 8186 / 6170 / 7978 | 25 / 25 / 25 |

(Preset rows are the last results printed by a one-seed run of each preset; `KILN_E3Q_ONLY` did not narrow the earlier passes, so only the final FULL / QUICK lines of each are listed.)

### 9d. (b) sim_at_e3q at T_max 600 (alone)

Identical to the flat cap: the same 12 failing lines (8 loosenings: size_20min_1z paired_trip_g3 5 and e3y_p2p_excess 1.859, small_tau30_pwr0p7 paired_trip_g3 5, small_tau60_pwr1p5 paired_trip_g3 5, the three @fitfail rows 5 / 2 / 4 and size_20min_1z@fitfail e3y_mean_hi 0.666; 4 listed shifts without a hit). T_max 300 and 900 were not run: every zone in the table above has t_sat of 5900 s or more, so each capping decision is the same at any T_max up to 5900 s and the closed-loop runs are identical.

### 9e. Verdict

R2 does not meet (b) at 300, 600 or 900 s, so by the ruling it is not adopted and no weaker variant is landed. Reason: the premise does not hold. The FULL result of a small fast kiln is not a short-Ti result. It has a small gain (Kp 0.004), Ti about 1100 s and a very wide range (106 to 259 C), so kp x band is 0.1 and t_sat is 6000 to 8700 s, slower than the QUICK results (kp 0.01, Ti 4500, t_sat 8800 to 14000 s at the zone level, and 4800 s by the simple per-zone figure of the ruling). The wide range is what holds its overshoot down (the proportional gain alone cannot), and t_sat does not tell the two apart: both have an integral too slow to saturate a locked zone, but the FULL kiln needs the wide range because its gain is tiny, the QUICK kiln does not need it. A T_max large enough to spare the small FULL presets (above about 9000 s) would also spare the QUICK zones. Not built or run: the FULL low-edge pin, the negative tests of R2, the other sims and the full tier on R2 (stopped at the decision rule).

Options (none built): (1) a stored kind flag (rejected for now); (2) a separate cap on the proportional edge, range <= band only while kp x range < a threshold: the small FULL presets have kp x range of 0.4 to 1.0 and the QUICK zones 0.3 to 0.4, so this one overlaps and was not measured; (3) accept the 300 C ramp gap at 2 h 21 min to 2 h 47 min and fix it where the stored result is made (D, clamp the tangent dead time at autotune time, so new results only).

## 10. G1QUICK-M2 (guard 1 below-rail window, hold-duty based, scaled requirement): measured, NOT adopted

Host simulation only. Scratch patch (guard, executor feed, three harness feeds, harness switches `KILN_G1Q_PRESET`, `KILN_G1Q_ORACLE`, `KILN_G1Q_M2K`): `data/g1quick/g1q_m2_scratch_not_adopted.patch.txt`. Data: `data/g1quick/m2/`.

### 10a. Small kilns on dev (blind noisy thermocouple, zone 0, CT off; harness schedule is the owner 150 C/h ramp, unsuited to small presets, so each row also shows pre-injection guard 3 trips on the same kiln)
Time after injection, guard, true field at trip. Own FULL result vs oracle gains.

| Preset | 300 C ramp, FULL | 300 C ramp, oracle | 1150 C row, FULL | 1150 C row, oracle |
|---|---|---|---|---|
| size_20min_1z | G1 6875 s (1 h 54 min) 1416 C | G1 5274 s (1 h 27 min) 1404 C | G1 3245 s (54 min) 1386 C | G1 3119 s (52 min) 1444 C |
| small_tau30_pwr0p7 | G3 4413 s (1 h 13 min) 656 C | G3 1569 s (26 min) 532 C | G1 1191 s (20 min) 1190 C | G1 1077 s (18 min) 1206 C |
| small_tau60_pwr1p5 | G3 144 s 322 C | G3 209 s 328 C | G1 5870 s (1 h 38 min) 1613 C | G1 3850 s (1 h 4 min) 1554 C |

So healthy small kilns with their own FULL result also detect a frozen thermocouple late, and oracle gains do not fix it much on the 300 C row. Caveat: guard 3 on these rows is not always the frozen zone, and the unsuited schedule gives false guard 3 trips before the injection (size_20min_1z: 7), so these numbers are indicative only.

### 10b. The rule built (scratch)
Guard 1 opens a window below 0.5 duty when a model hold duty h exists (executor `ff_hold`), error above the arrival band and duty/rail >= max(0.25, k h). A window under 0.85 average duty is judged when avg duty >= max(0.25, k avg hold) and > avg hold; required climb = at-rail climb x (d - h) / (1 - h); judged only if that is >= 2 C (4 x 0.5 C noise). Relief, momentary-drop rule, guard 4 untouched; no model = off. New window sum `progress_window_hold_s`, cleared at every place `progress_window_duty_s` is.

### 10c. Results (k = 1.25 / 1.5 / 2.0)
- Blind rows, 300 C ramp: all six plants, own QUICK gains, 887 to 1098 s, 351 to 357 C, same for all three k (nominal 957 to 2081 s). 1150 C row: k = 1.25 gives 871 to 1084 s; k = 1.5 and 2.0 leave it at 1771 to 1984 s (no change from dev).
- Later than dev: tube tau(T) with nominal gains, 300 C row, 1003 s -> 1207 s (+20 %, 428 -> 454 C), all k. Cause: the window now opens earlier (healthy phase, below rail), passes at the end of its 900 s length, and the next window starts after the injection, so the judgement lands one window later than on dev, where the first window happened to open just after it. It is window phase, not a threshold, and no k moves it.
- Default tube study (305 checks): 6 fail, same 6 for all k. Moved pins: tube tau 60 dead element 600 C 976 -> 968 s; tube tau(T) dead element 600 C 976 -> 960 s; fixed60 dead element 1099 s G4 -> 1069 s G1; bare noisy-frozen 300 C 957 -> 892 s; tube tau(T) noisy-frozen 300 C 1003 -> 1207 s (LATER); tube tau(T) dead element 300 C ramp 1062 -> 1207 s (LATER, +14 %); tube tau(T) K4 open 300 C ramp 985 -> 496 s.
- sim_at_e3q: k = 1.25 fails 3 checks (size_6h_3z `paired_trip_g1` 1 of 5, also at fitfail, and `g2b healthy pin size_6h_3z`: 8 guard 1/2 trips in 3 firings). k = 2.0: PASS 4441 of 4441 (dev PASS 4441). k = 1.5 e3q not run.
- sim_witness, sim_realexec, sim_at_m1, the large one-zone cone 6 firing and the weak-zone finish-short firing were NOT run (rule already failed).

### 10d. Why size_6h_3z trips at k = 1.25 (window print, ORACLE-gain firing)
Windows of 900 s, avg duty 0.46 to 0.52, model hold 0.19 to 0.24 (ratio 2.2 to 2.5), scaled required rise about 2.5 C, actual rise -2.3 to +2.1 C, error 7 to 9 C below a 600 C setpoint, min duty 0.25 to 0.44. The zone hunts around a setpoint it nearly holds: the model hold duty underestimates what the plant needs by a factor of about 2.4, so "duty above k times hold" is not a demand signal there, and the scaled requirement (2.5 C) is within the noise of that hunting. k = 2.0 stays under the ratio of 2.4 that the pin needs, so e3q passes at 2.0, but k = 2.0 does not close the 1150 C row.

### 10e. Verdict
No k meets the rule: k = 1.25 trips a healthy firing; k = 1.5 and 2.0 move 6 tube pins, two of them later by more than 5 % (tube tau(T) 300 C), and leave the 1150 C row unchanged. Per the rule no weaker variant was built; no code changed on this branch. Not tried: a window-phase fix for the later tube tau(T) rows (an extra judging window started at the first below-rail demand), and a hold model bound by the closed-loop measured hold duty.

## 11. G1QUICK-M3 (M2 plus an error condition E_min and a cap on the required climb): not adopted

Scratch patch `data/g1quick/g1q_m3_scratch_not_adopted.patch.txt` (adds `KILN_G1Q_EMIN`, `KILN_G1Q_PHASE` injection-delay switch, per-window minimum error, cap at start error minus the arrival band). Data `data/g1quick/m2/blind_k*_e*.csv`. Four variants: k = 1.25 or 2.0, E_min = 15 or 20 C.

- Default tube study (305 checks): 0 failed and 0 lines changed for all four variants. The error condition removes every pin move of M2, including both later rows.
- Blind rows, 300 C ramp, own QUICK gains, CT off (time s / true field C; nominal in brackets): at E_min 15, k 1.25 and 2.0 identical: 3z bare 2032/406 (957), 3z tube0 1278/367 (1085), 3z tube tau(T) 1052/354 (1003), 3z fixed60 1295/369 (2081), 1z bare 1922/402 (900), 1z tube0 2142/415 (1074). Within +25 % and +15 C: 3 of 6 plants (tube0, tube tau(T), fixed60). At E_min 20: 3z bare 2032, tube0 2203, tube tau(T) 2005, fixed60 2208, 1z bare 1922, 1z tube0 2142: 1 of 6. Dev was 8463 to 10077 s, so all are far earlier than dev, but the rule needs 5 of 6.
- Cause (not traced in a window print): the error condition must hold over the whole window, and a window that opens before the zone has fallen 15 C behind the setpoint is dropped, so the next window decides, one window length later (the same phase effect as in section 10).
- sim_at_e3q, the injection-phase sweep, the 1150 C row and the step 4 sims were not run: the 300 C blind-row condition already fails for every variant, and the rule says stop. The 1150 C row is the last ramp to 1200 C with the reading frozen 50 C below the hold setpoint (ramp, error about 50 C), so E_min does not block it; its numbers were not tabulated for these variants.
- Not tried: opening the below-rail window on the first tick the error passes E_min (instead of dropping the whole window), which is the obvious next variant.

## 12. G1QUICK-M3b measurement (partial; handed over, not built)

Patch with both switches: `data/g1quick/g1q_m3b_scratch_not_adopted.patch.txt` (it contains M2, M3 and M3b; `KILN_G1Q_M2K`, `KILN_G1Q_EMIN`, `KILN_G1Q_M3B`, `KILN_G1Q_PHASE`). Blind-row CSVs with both rows and fixed parsing: `data/g1quick/m2/m4_*.csv`.

M3 (k 1.25, E_min 15, no restart) against the revised rule:
- (a) tube study default: 305 checks, 0 failed, 0 lines changed; sim_at_e3q PASS 4441 of 4441 (tube run `t4_`, e3q run `e4_`).
- (b) 300 C blind row, own QUICK gains, true field / time (nominal field): 3z bare 406 C / 2032 s (424), tube0 367 / 1278 (427), tube tau(T) 354 / 1052 (428), fixed60 369 / 1295 (504), 1z bare 402 / 1922 (423), 1z tube0 415 / 2142 (434). All fields at or below nominal; all times under 40 min; worst ratio to nominal time 2.14 (1z bare 1922 / 900), under 2.5.
- (c) no row later than dev: the nominal-gain rows are unchanged; the own-gain rows are 2 h 21 min to 2 h 47 min on dev.
- 1150 C row: unchanged from dev for M3 (1771 to 1984 s, 1229 to 1246 C): the open gap stays.
- (d) injection-phase sweep, sim_witness, sim_realexec, sim_at_m1, the separate large one-zone cone 6 firing and the weak-zone finish-short firing: NOT completed. The runs were started but did not finish on the loaded machine before the agent stopped; no result exists.

M3b (restart the window on the first tick the error reaches E_min): REJECTED as measured. k 1.25, E_min 15: 300 C row 1086 to 1278 s (fields 362 to 460 C) and 1150 C row 1623 to 1910 s (1216 to 1256 C), but the tube study fails 8 checks (dead-element and K4 rows now trip later and on guard 4: tube tau 0 dead element 976 s -> 1025 s G4, tube tau(T) K4 open 985 s -> 888 s but via G4, and others) and sim_at_e3q fails `g2b dead element size_6h_3z at 0 s` (not detected within 18.5 min). E_min 20 is the same except the 300 C row is 1173 to 1416 s. The restart discards a window that dev would have judged. M3 without the restart is the candidate; build it from the M3 section of the scratch patch (guard: `g1_below_rail_*`, `progress_window_hold_s`, `progress_window_min_err_c`, climb cap) and run the step 4 sims and the sweep first.

## 13. G1QUICK-M3 as built (2026-12-25; WITHDRAWN the same day, replaced by M4 in section 14)

**The rule in plain words.** Guard 1 judged a window only if its average duty reached 0.85 of the rail. On gentle QUICK gains under a ramp lock the duty stays below that, so a blind thermocouple (reading stuck, element heating) was judged hours late. Rule M3 also judges a window below the rail when the zone is clearly asking for more heat than holding needs and is far behind its setpoint, then applies the normal rise check to a requirement scaled by the share of demand above hold. A window is judged when ALL hold: (1) the stored model gives a hold duty (no model: rule off); (2) the error (setpoint less reading) was at least `E_MIN` 15 C on every tick of the window; (3) the window average duty fraction is at least `K` 1.25 times the average hold fraction (never under the `FLOOR` 0.25) and above the hold; (4) the required climb `sanity_rate x minutes x (a_d - a_h) / (1 - a_h)`, limited to the setpoint gap at the window start less the 3 C arrival band, is at least `MIN_CLIMB` 2 C. Then guard 1 trips if the reading rose less than that. The existing relief rules (duty >= 0.6 and climbing, `g1ct`) still apply first.

**Constants and where.** `THERMAL_GUARD_G1_BELOW_RAIL_K` 1.25, `_FLOOR` 0.25, `_E_MIN_C` 15, `_MIN_CLIMB_C` 2.0 in `thermal_guard.h`; input `model_hold_duty` (executor: `z->ff_enabled ? z->duty_breakdown.ff_hold : 0`); state `progress_window_hold_s`, `progress_window_min_err_c` (+8 bytes per guard state, estimated +48 bytes `.dram0.bss`, target build not run here). Off: no stored model (hold 0, NaN, below 0 or above 1) and every autotune path (they feed 0). Harness switches (tube study and e3q, test only): `KILN_G1Q_OFF=1` (dev behaviour), `KILN_G1Q_PHASE`, `KILN_G1Q_HEALTHY=1`.

**Phase sweep** (300 C ramp, own QUICK gains, CT off, noisy-frozen injection delayed 0, 100, 200, 300, 450, 600 s; data `data/g1quick/m3_build/sw_{dev,m3}_*.csv`). Detection second and true field at trip, range over the six phases; every M3 row is guard 1 heating failed, every dev row is guard 1 or guard 3 at 8463 to 9950 s:

| plant | dev (s) | M3 (s) | M3 true field (C) |
|---|---|---|---|
| 3z bare | 8463..9401 | 2005..2217 | 406..432 |
| 3z tube0 | 8721..9538 | 1278..1295 | 367..389 |
| 3z tube tau(T) | 8676..9199 | 1052..1077 | 354..382 |
| 3z fixed60 | 8619..9229 | 1252..2170 | 369..434 |
| 1z bare | 8638..9865 | 1903..2217 | 402..435 |
| 1z tube0 | 8652..9950 | 2136..2152 | 417..436 |

Worst M3 over dev time ratio 0.248; all rows under 37 min and under 436 C. The phase effect (a window that opens before the error reaches 15 C is dropped, the next window decides) accounts for the spread, as in sections 10 and 11.

**False-trip table** (healthy firings, same plants, no fault injected, `KILN_G1Q_HEALTHY=1`, logs `data/g1quick/m3_build/hl_*_{dev,m3}.log`): 3z bare, 1z bare and 1z tube0, with and without the current sensor: 0 trips on dev and 0 trips on M3. `sim_realexec` healthy large one-zone cone 6 row (gentle QUICK-style gains Kp 0.0101 / Ti 4896 s, dead time 429 s, stored model, 0.9 power, ramp lock 1.5 h): no trip, finished, end 10.814 h, cone error +0.71, peak 1214 C, with and without a current sensor; with the rule mutated off (scratch build with K unreachable) the firing is identical (see "Healthy row" below).

**Gates re-pinned** (all "no later than" pins with the existing margins; before values are on dev `ae9160085`):

| gate | before | now |
|---|---|---|
| `sim_tube_study` g1quick, bare 3-zone, 300 C ramp, CT off | guard 3 runaway, 8463 s, true 773 C | guard 1 heating failed, 2032 s, 406 C |
| same, CT on | guard 1, 9958 s, 867 C | guard 1, 2032 s, 406 C |
| large one-zone, 300 C ramp, CT off and on | guard 1, 9865 s, 956 C | guard 1, 1922 s, 402 C |
| 1150 C rows (bare and one-zone, CT off and on) | unchanged | unchanged (open weakness) |
| `sim_realexec` onezone1a, weak row with +20 C calibration offset | finishes short at 45618 s | finishes short at 45001 s (617 s, 1.4 percent earlier, same outcome, ruling: accepted) |
| same, element dead 30 s before the guard 1 trip | death at 45588 s, guard 1 fault at 45618 s | death retimed to 44971 s, guard 1 fault at 45001 s (still a fault by guard 1, not a finished-short end) |

**Climb cap.** The first build left the mutant "climb cap removed" uncaught. It is constructible: the cap is the gap at the window start less the band, and a setpoint that ramps with the reading keeps the error above 15 C while the reading climbs more than the cap. Unit test case in `test_g1_below_rail_rule`: duty 0.55, hold 0.2, rate 10 C/min, setpoint ramping with the reading (error 20 C throughout), reading climbing 21 C in the window: the scaled requirement is 43.8 C, the cap 17 C, so with the cap there is no trip and without it there is one; the same ramp climbing only 6 C trips. Negtest: removing the cap line is CAUGHT by this check (the other eight mutants of part 1 stay caught); the mutant is no longer recorded as equivalent. The cap has no proof of equivalence to give: a flat setpoint with error 15 C leaves a cap of 12 C that no rate of the unit tests exceeds, so the cap binds only when the setpoint ramps with the reading.

**Healthy row.** `sim_realexec` selfcheck "onezone healthy" (two rows: with and without a current sensor), pinned loosely: finished, no fault, no trip, no finish-short, end 10.814 h within 0.05 h, cone error +0.71 within 0.15, peak 1214 C within 3 C. Rule on against rule off (negtest mutation K 1000): identical, end 38929 s, cone +0.71, peak 1214 C, 0 trips in both rows. Honest limit: loosening the rule to the extreme (K 0.01, floor 0.01, E_min 0, the requirement the whole setpoint gap) and also removing the g1 relief did not make this row trip, (the reason given here first, that the executor relaxes the rise check, was wrong: the executor never sets `progress_rise_check_relaxed`, only `autotune_engine.c` does, for the STEP method). The likely reason is the `duty > hold` condition: a healthy zone's duty tracks its feedforward hold, so the excess is about 0. This is not known with certainty. M3 is withdrawn (section 14).

**What stays open.** (1) The 1150 C rows (last ramp to 1200 C, reading frozen 50 C below the hold setpoint) are unchanged (1771 to 1984 s, 1229 to 1246 C). (2) Small fast kilns with their own FULL result still detect late (section 10a). (3) The tube-study `cones` part does not honour `KILN_ONEZONE`, so its one-zone rows are produced only by the g1quick part. (4) The scratch patch `data/g1quick/g1q_m3b_scratch_not_adopted.patch.txt` is kept: section 12 cites it as the record of the rejected M3b variant.

## 14. G1QUICK-M4: the below-rail probe (2026-12-25, replaces M3)

Host simulation only; no kiln, no board. Data: `data/g1quick/m4/` (`sweep/`, `healthy/`, `rows_abcdf.csv`, `rows_e_onezone1a_weak_grid.csv`; drivers `g1q_m4_rows.py`, `g1q_m4_sweep_summary.py`). Production code: `thermal_guard.c` (`g1_probe_tick`), `thermal_guard.h`, `profile_executor_pid_tick.c` (the override), `profile_executor_relay_io.c` (`exec_enter_terminal_state`), `profile_executor.c` (the one-line feed and a once-per-probe `ESP_LOGW`).

**The rule in plain words.** The model alone cannot tell a frozen thermocouple from a zone whose true hold duty is above the stored model's (an aged element, a model that is too low). So the below-rail rule never trips by itself. A zone with a stored model (not an autotune path, not a ride-through or follow zone) is watched in its own small window (the guard 1 climbing window length). If on every tick of a whole window its duty is at least max(0.25, 1.25 x the model hold duty), its CONTROL error (setpoint minus the calibrated reading the PID uses: `measurement_c + cal_offset_c`) is at least 15 C, the window's average duty is under the 0.85 at-rail fraction, and the reading climbed less than the normal requirement scaled by (duty - hold) / (1 - hold) (cut at the setpoint gap less the arrival band, a requirement under 2 C not judged), the guard sets a per-zone probe output. While it is set the executor commands the zone at its rail (after the PID, before the bootstrap cap, load-cap boost, first-heat limit, minimum on-time and heat-block rules, so those still apply), and guard 1's own window restarts fresh. From then on the unchanged guard 1 at-rail rule, with its relief and slow-climb floor, judges the zone at full power. The probe ends when the control error falls under 15 C, heat is not commanded, the schedule is cooling or has no setpoint, the model input goes away, the guard state is reset (run end through `exec_enter_terminal_state`, resume, ride-through entry, g4 follow, any trip), or the at-rail rule trips (fault or the one-zone finish-short path, exactly as on dev). While the error stays at least 15 C and the at-rail windows keep passing the probe stays on (no cycling).

**Why M3 was withdrawn.** An Opus review reproduced four failures with fixed guard inputs. H1: a zone 20 C under its setpoint at duty 0.60 with model hold 0.45 (the true hold is higher: an aged element, a model 2.4 times too low such as preset `size_6h_3z`) tripped at 910 s, where dev would have let the slow integral, the follow or the finish-short paths handle it. H2: near the peak a slow kiln at duty 0.8 climbing 0.175 C/min tripped (needs 3.75 C, got 2.62 C), while at duty 1.0 the relief protects it. M1: the error test used the raw reading, so a +20 C calibration offset showed 20 C of error on a zone at its setpoint. M2: letting a window that opened at the rail continue through a tick under 0.5 dropped the relief's minimum duty under 0.6 (duty 1.0, one 10 s dip to 0.45, healthy climb 0.25 C/min: trip with M3, none on dev). M4 fixes each by construction: a probe is only a request, the dev window logic is byte-for-byte dev, and the error is the control error.

**Dev equality.** A firing that never requests a probe makes the same guard decisions as origin/dev (the guard 1 window code is restored from dev; the tracker is separate). Measured against a build of origin/dev with the same harness (inert `model_hold_duty`): `sim_realexec` self-check (the 48-row matrix, the onezone1a rows, the late and offset rows, the healthy row), `sim_at_e3q` (4442 gates, 0 probe requests), `sim_at_m1` (1479 checks): every output line identical (0 diff lines). `sim_tube_study` default run: 24 diff lines, all of them the four pinned g1quick 300 C rows (below) and the g12study usable-on-time count (9022364 to 9004621 zone-seconds, the blind rows end earlier). `sim_witness`: identical binary size to the base build (it does not link the guard decisions that moved); its run is not diffed here.

**Detection (300 C blind-thermocouple rows, own QUICK gains, noisy-frozen, CT off; injection phase sweep 0 / 100 / 200 / 300 / 450 / 600 s = 36 cases).** All three detect 36 of 36 with guard 1 heating failed. Detection second (worst / median) and true field at detection (worst / median), data `sweep/`, M3 from `m3_build/`:

| group | dev | M3 (withdrawn) | M4 |
|---|---|---|---|
| 3-zone, 24 cases | 9538 s (2 h 38 min) / 8932 s; 834 / 802 C | 2217 s (36 min) / 1287 s; 434 / 378 C | 2260 s (37 min) / 2173 s; 516 / 498 C |
| one-zone, 12 cases | 9950 s (2 h 45 min) / 8778 s; 966 / 890 C | 2217 s (36 min) / 2139 s; 436 / 423 C | 2300 s (38 min) / 2179 s; 524 / 511 C |

The four figures of a cell are independent statistics (worst second, median second; worst field, median field), not one row: in the M4 one-zone cell the latest detection (2300 s) is at 511 C true and the hottest (524 C) is at 2196 s.

Per row (pinned in `sim_tube_study` g1quick): bare 3-zone 300 C, CT off and on: dev guard 3 at 8463 s / 773 C and guard 1 at 9958 s / 867 C, M3 2032 s / 406 C, M4 guard 1 at 2048 s / 489 C. Large one-zone 300 C: dev 9865 s / 956 C, M3 1922 s / 402 C, M4 1987 s / 492 C. M4 is later than M3 by about one window and about 85 C hotter (the probe window at full power), well inside the STOP limits (3600 s, 600 C). The 1150 C rows stay the open weakness and are unchanged (1938 / 1244 C bare, 1936 / 1246 C one-zone). Healthy firings (`KILN_G1Q_HEALTHY=1`, `healthy/`): 3-zone bare, one-zone bare, one-zone tube0, CT on and off, dev and M4: 0 trips, 0 probes, identical (max true 1209 / 1207 / 1207 C, run ends 13 h 46 min / 11 h 34 min / 11 h 32 min). The print now shows the true maximum of the whole run and the run end; before it printed "max true 0 C" because the maximum only counted after an injection.

**False-probe and false-trip exposure in the real executor** (`sim_realexec`, `g1q_m4_rows.py`; 59 rows: 28 in groups a to d and f, 31 in group e; each row on dev and M4; "probes" = below-rail probes started; end time in h min). Unchanged rows (same end state, same end second, same cone error) are 53 of 59; every row with a probe is listed:

| row | dev | M4 (probes) |
|---|---|---|
| b: model hold 2.0 times too low, QUICK gains, one-zone large, cone 6 | fault guard 1 at 11 h 11 min, cone +0.09 | fault guard 1 at 9 h 45 min, cone -2.02 (1) |
| b: model hold 2.4 times too low, QUICK gains, one-zone large, cone 6 | fault guard 1 at 9 h 34 min, cone -3.93 | fault guard 1 at 10 h 00 min, cone -1.88 (2) |
| b: model hold 2.0 times too low, QUICK gains, three-zone, cone 6 | finished 13 h 02 min, cone -0.31 +0.28 +0.17 | finished 11 h 49 min, cone -0.28 +0.28 +0.20 (1) |
| b: model hold 2.4 times too low, QUICK gains, three-zone, cone 6 | finished 14 h 14 min, cone -0.26 +0.28 +0.22 | finished 13 h 38 min, cone -0.29 +0.29 +0.16 (1) |
| f: ownerkiln nom bracket, 3 zones, CT on, cone 6 h10 | finished 16 h 13 min, cone -0.10 -0.02 -0.91 | finished 16 h 20 min, cone +0.09 +0.17 -0.73 (1) |

Groups: (a) aged element x0.75 with QUICK gains (one-zone large and three-zone, cone 6 and cone 04, CT on and off, 8 rows), (b) model hold 2.0 and 2.4 times too low (K scaled; nominal and QUICK gains, one-zone and three-zone, 8 rows), (c) slow heavily loaded kilns (44000 and 33000 J/C one-zone at power 0.8, 33000 J/C three-zone at power 0.7, nominal and QUICK gains, 6 rows), (d) +20 C calibration offset (4 rows), (e) the 31 onezone1a weak rows that finish short (all 31 finish short on both builds, same second, 0 probes), the weak finish-short row of the self-check (45618 s, identical), (f) the ownerkiln nom bracket three-zone cone 6 firing with and without the current sensor. In (a), (c), (d) and (e) no row moved and no probe started; the faults and finish-short ends that dev already has (aged three-zone cone 6, slow three-zone, one-zone weak rows) are the same rows with the same trip seconds. No new fault and no new finish-short anywhere. Where a probe changed the outcome: the two three-zone b rows finish 1 h 13 min and 36 min earlier at the same cone error (improvements: the zone with a model too low is driven up instead of waiting for the slow integral); the two one-zone b rows already fault on dev, M4 faults by the same guard (the at-rail rule at full power), 5 h earlier in one and 26 min later in the other, with the cone error nearer zero in both (under-fired, not over-fired). **Requirement miss, reported not bent:** the ownerkiln nom CT-on firing moves +0.19 cone toward over-fire on the bottom zone (-0.10 to +0.09), +0.19 mid and +0.18 top, over the 0.1 limit, ending 7 min later; every cone error stays inside +0.35 (largest +0.17) and the top zone, the laggard, comes 0.18 cone closer to its plan. One probe, no trip.

**Integrator finding.** The PID keeps running during a probe and its anti-windup sees its own output (the override is applied after `pid_update_terms_ex`), so nothing winds up because of the override and the release hands back the PID's own undisturbed duty (never below what it would have commanded). The reseeds that read `z->duty` (`seed_bumpless_with_ff` in the feed-forward membership change and the two config-reload paths) would have seeded the integral to the overridden duty 1.0 and left it there after the release; they now read `z->pid_duty` (the PID duty before the override) while a probe is on. Without a probe `pid_duty == duty` and nothing changes.

**Memory.** `thermal_guard_state_t` 364 to 392 bytes per zone (+28: 3 flags, 6 floats; measured with MSVC), `thermal_guard_input_t` 136 to 144 (+8, on the executor stack), `zone_runtime_t` +4 (`pid_duty`): about 256 bytes for 8 zones, all zero-initialised (`.bss`, none in `.dram0.data`); `g1_probe_tick` adds a few locals to the executor stack (well under 64 bytes, not measured on a target build). `sizeof(profile_exec_status_t)` is untouched (no field added). No HTTP route. The event log was not extended: no existing call fits without growing the status struct, so the once-per-probe record is one `ESP_LOGW` ("zone N slow below full power, checking at full power").

**Limits.** (1) The 1150 C blind rows are unchanged (open). (2) The probe is one window later than M3 and detects about 85 C hotter. (3) A probe commands full power on a zone that is behind and climbs too little for the model: on a laggard in a healthy slow kiln that is extra heat (the ownerkiln CT-on row, +0.19 cone). (4) The window average duty applies from the heater's window boundary: the PWM start of the probe duty can come up to one heater window (60 s) after the request. (5) The harness mirrors the executor's override in `sim_firing_eval` for the tube study (`g_sfe_probe`); the realexec rows run the real executor. (6) `sim_witness` was not diffed (identical binary size, 466944 bytes, to the base build). (7) The probe counts in the blind-thermocouple rows are counted to the end of the harness run, which keeps judging in count mode after the first trip (3 and 2 probes for the 3-zone and one-zone rows); the first probe starts one window before the trip.

### 14a. Rounds 2 to 5 (2026-12-25): the final rule, a sub-rail guard 1 trip converts only for a zone proven alive; the probe has its own window

Data: `data/g1quick/m4/round3/` (round 3, withdrawn) and `data/g1quick/m4/round4/` (this rule: `rows_abcdef_round4.csv`, `tube_study_dev_vs_round4.diff`, `realexec_selfcheck_dev_vs_round4.diff`, `sweep/`, `inject_b20.csv`, `inject_b20_b.csv`, `inject_b24.csv`, `probelog_row_*.txt`, `row_f_trace/`, `healthy/`; drivers `g1q_m4_r4_inject.py`, `g1q_matrix.ps1`, `g1q_m4_rows.py`).

**What round 3 did and why it was withdrawn.** Round 3 turned EVERY dev guard 1 trip at a sub-rail duty (window minimum duty under 0.95) with a control error of at least 15 C into a probe request. That made two one-zone wrong-model firings finish instead of faulting, but it delayed every sub-rail guard 1 trip on ordinary kilns by a full window: 24 `sim_tube_study` gates failed (noisy frozen 300 C ramp 957 s / 425 C to 1858 s / 536 C, noisy frozen 1150 C row 1040 s / 1214 C to 1941 s / 1265 C, a frozen thermocouple at 1150 C 1244 C to 1290 C true, dead element and K4 rows 300 to 600 s later; `round3/tube_study_dev_vs_round3.diff`) and the dead element zone 2 row of the realexec self-check moved from guard 1 at 14434 s to guard 4 at 14647 s. Those gates were not loosened or re-pinned. Round 3 is withdrawn in its unconditional form.

**The final rule (coordinator ruling 2026-12-25).** (1) The round 2 tracker stays as in section 14: with a stored model, duty at least max(0.25, 1.25 x the model hold duty), control error at least 15 C and too little climb over a whole window request a probe (zone at full power, a fresh at-rail window). (2) A dev guard 1 trip at a sub-rail duty (window minimum duty under 0.95) with a calibrated control error of at least 15 C, `g1_probe_ok` set (executor: running, no ride-through, heat not blocked; autotune producers leave it false) and a stored model becomes a probe request ONLY if the zone carries an ALIVE proof. Otherwise the dev trip stands. Round 5 (the probe's own window, below) is what makes that true for a stuck reading in general: the probe never takes anything away from guard 1's own window, so a stuck reading is detected at the dev second or earlier, never later, unless the zone holds a proof (3404 direct cases and five realexec rows, below). (3) The proof (`g1_proof_s`, seconds left, 0 = none) is earned by a probe that ENDED because the control error fell under 15 C (heat still commanded, schedule not cooling) after the reading rose at least the at-rail requirement for the probe's length (`sanity_rate x minutes`, slow-climb rate as the window uses it, lead compensated like guard 1's window) and at least 5.0 C in total. It holds 3600 s and is renewed by every probe that ends alive, the tracker's and the converted ones. A probe that ends for any other reason (heat not commanded, cooling schedule, model gone, trip, run end) earns nothing. Only the model-based tracker can start a first probe, so a kiln without that suspicion behaves exactly as in round 2, and a frozen thermocouple (no rise) never earns the proof. A converted probe whose at-rail window fails trips as on dev. (4) The proof is cleared by `thermal_guard_reset` (run start, ride-through and follow entry, thermocouple fault, autotune start: the structure is zeroed), `thermal_guard_restart_windows` (resume), `thermal_guard_clear`, every trip, a cooling schedule segment (`sp_cooling`) and `exec_enter_terminal_state` (run end, stop, fault); NOT by the ordinary window restart at a probe end, which stays (round 3 item 1: a window that is part full-power probe, part the PID's own duty is judged by neither rule). `g1_probe_sr` is gone. (5) The realexec dead element zone 2 pin is back at guard 1 at 14434 s.

**Round 5 (fix round after the round 4 review, 2026-12-25): the probe gets its OWN window.** Data `data/g1quick/m4/round5/`. (1) A probe request (the tracker's) no longer discards guard 1's open window or its armed second check; the probe starts its own window (anchor reading, lead, elapsed, duty seconds, minimum duty, CT seconds, slope sums: 11 floats in `thermal_guard_state_t`) and judges it with the rule guard 1 gives a climbing window (rise requirement at the zone's rate with the slow-climb floor, the 0.6 relief, the CT relief, the 0.85 at-rail average), a trip being `HEATING_FAILED` as on dev; the window slides every guard window length. Guard 1's own window keeps its evidence untouched, so whichever trips first ends it. Only the proof conversion (a failed sub-rail window of a proven zone) still replaces guard 1's failed window, which is why a stuck reading with a proof can be later than dev and one without cannot. The tracker also asks for no probe when this tick's command is already at the rail (it adds nothing); the proof conversion has no such test (a first attempt with it tripped a healthy sag and probe cycle in row b one-zone x2.0 and x2.4, caught by the rows; pinned by a unit check). (2) M1: a running probe ends when `g1_defer` or `finish_short` becomes true and after two guard windows (`g1_pr_elapsed_s >= 2 x window`); then the PID takes over. (3) M2: `g1_probe_ok` is false while the relay load cap clips the zone (`relay_denied_reason == LOAD_CAP` this tick or `deferred_on_ms > 0`), so no probe is requested for it and a running one ends. (4) L1: ride-through copies a probing neighbour's `pid_duty`, not its forced 1.0 (only while that neighbour's `g1_probe` is set; every other copy is unchanged). (5) L2 (a history event at the start and end of a probe) is NOT built: it needs a new persisted code (event_log.h, telemetry_format, the PC decoder, their tests) and a status bit for the telemetry task, and the only free carrier is the `ridethru` byte (value 16, which web and LCD read as "riding through") or a new status field (changes `sizeof(profile_exec_status_t)` = 1808); the single `ESP_LOGW` per probe start stays.

**Round 5 results.** Item 1 rows (`item1_rows.txt`, 3 zones, QUICK gains, R_2_22000, CT off, noisy reading stuck 2 C under the setpoint, 8 C in the second row; ee0f05363 / round 4 / now): 60 C/h zone 1 at 680 C 41349 s 777 C / 41897 s 807 C / 41349 s 777 C; 60 C/h zone 2 at 500 C (8 C) 30288 s 595 C / 30718 s 620 C / 30288 s 595 C; 60 C/h zone 2 at 500 C (2 C) 30697 s 605 C / 31075 s 627 C / 30697 s 605 C; 45 C/h zone 1 at 600 C 48567 s 714 C / 48813 s 729 C / 48567 s 714 C; 30 C/h zone 0 at 680 C 82213 s 753 C / 82424 s 766 C / 82213 s 757 C (the same second; the true field is 4.7 C hotter because one probe ran at full power for 690 s before the trip, on a plant whose true temperature the stuck reading does not show). The 3404 direct cases (flat noisy reading 25 C low, duty ramping to 1.0, `direct_cases_worst.c`): none later than without a stored model, worst 0 s. The 36 injection-phase cases (`sweep/`): all guard 1 heating failed, every one 1 s EARLIER than round 4 (the probe's own window closes one tick before the old fresh window did), true field equal or 1 C different; latest 2299 s at 511 C (one-zone bare phase 200), hottest 524 C at 2195 s (one-zone tube tau 0 phase 600). Real executor rows a, c, d, f (`rows_acdf_round4_vs_round5.csv`): 20 of 20 identical to round 4 (no healthy firing changes, row f unchanged). Row b (`rows_b_round4_vs_round5.csv`, round 4 against now): nominal gains identical; QUICK three-zone x2.4 identical (13 h 38 min); QUICK three-zone x2.0 finishes 12 h 28 min (round 4 11 h 49 min, dev 13 h 02 min), cone -0.31 +0.28 +0.18, 2 probes; QUICK one-zone x2.0 finishes 10 h 13 min cone -0.78 (round 4 10 h 16 min, -0.53), one-zone x2.4 10 h 40 min cone -0.52 (round 4 10 h 46 min, -0.21): the last probe now ends when the schedule reaches its final segment (`finish_short` or `g1_defer`, M1), about 5 min earlier than the error would have fallen under 15 C, so the zone ends colder; no new false fault in any of the four. M1 (`probe_rows_dev_round4_round5.txt`; 30 C/h and 60 C/h ramps at 680 C, current sensors on, QUICK gains): probes that round 4 held 1801 s and 2701 s now end at the cap, 1800 s; detection stays earlier than ee0f05363 in two rows (84224 s against 84913 s, 689 s earlier; 82879 s against 83136 s, 257 s earlier) and equals dev in the third (60 C/h zone 1, dev 43149 s; round 4 was 352 s earlier): there the PID was at the rail on the closing tick, so no probe is requested (the item 1 rule) and the dev trip stands. M2 (`loadcap_and_ridethrough_rows.txt`): `max_simultaneous_relays` 1, healthy three-zone cone 6, QUICK gains: round 4 faulted guard 1 at 37706 s; now it finishes at 9.91 h with cone +0.02 +0.25 -0.27, 0 probes (with the cap at 2 the same). L1: blind zone 2 followed probing zone 1 (QUICK x2.4, ride-through at 39100 s): cone +0.22 (round 4 +1.57, ee0f05363 +1.52); the same x2.0 row with the neighbour zone 2 probing: +0.14 (round 4 +0.22); ride-through rows without a probing neighbour are identical to round 4.

**Unit tests** (`test_g1_subrail_probe`, `test_g1_probe_never_survives_a_run_end`; host binary 27765 of 27765 on the dev base plus this change; round 5 adds `test_g1_probe_round5`, 21 checks): conversion with and without the proof, a proof 595 s old (expired before the window closed) and 3600 s old, error 10 C, `g1_probe_ok` false, minimum duty 0.97, no model, a probe that ended with a 2 C rise, one that ended with heat not commanded, a repeated sag and probe cycle, every reset path of the proof. Round 5: the probe request leaves guard 1's window running (same anchor, 200 s old), the probe's own window trips one window after the request while guard 1's mixed window could not, a stuck reading under a ramping duty is never later with a model than without (40 cases), the cap and the three ends of a probe, no request under g1_defer, finish_short, without `g1_probe_ok` or on a tick at the rail, the proof needs rate x minutes and heat commanded and the lead, the request needs the lead, a probe held under the rail is not judged, a proven zone at the rail on the closing tick still converts.

**Real executor rows a to f** (59 rows, `rows_abcdef_round4.csv`): 54 of 59 identical to dev (end state, end second, cone error). Moved: b one-zone x2.0 dev fault guard 1 at 11 h 11 min (cone +0.09), now finished 10 h 16 min, cone -0.53, 2 probes; b one-zone x2.4 dev fault at 9 h 34 min (cone -3.93), now finished 10 h 46 min, cone -0.21, 3 probes; b three-zone x2.0 / x2.4 finished 11 h 49 min / 13 h 38 min (dev 13 h 02 min / 14 h 14 min), 1 probe each; f ownerkiln cone 6: cone +0.09 +0.17 -0.73 (dev -0.10 -0.02 -0.91), 1 probe. The 31 weak finish-short rows and the weak-zone row are identical to dev. These are the same five rows and values as round 3.

**Tube study** (`sim_tube_study` default run, 0 failed): the only differences from origin/dev are the pinned g1quick 300 C rows moved in round 2 (bare 3-zone 300 C ramp, CT off and on: dev guard 3 at 8463 s / 773 C and guard 1 at 9958 s / 867 C, now guard 1 at 2048 s / 489 C; large one-zone 300 C: dev 9865 s / 956 C, now 1987 s / 492 C), the probe count column of those rows, a header wording, and the g12study usable-on-time count (9022364 to 9004621 zone-seconds, the blind rows end earlier). The 24 gates of round 3 pass with their ORIGINAL pins; the 1150 C rows are identical to dev (1938 s / 1244 C bare, 1936 s / 1246 C one-zone, tube tau(T) 868 s / 1202 C). `sim_realexec` self-check: identical to origin/dev apart from the harness additions (the healthy one-zone QUICK rows and the one-zone plant lines), the dead element row at guard 1 14434 s.

**Detection** (300 C blind-thermocouple rows, own QUICK gains, noisy-frozen, CT off; injection phase 0 / 100 / 200 / 300 / 450 / 600 s on bare, tube tau 0, tube tau(T), fixed 60, one-zone bare and one-zone tube = 36 cases; `round4/sweep/` against `sweep/`): all 36 detected by guard 1 heating failed; every one has the SAME second and true field as round 2 (the latest is 2300 s = 38 min at 511 C true, one-zone bare phase 200; the hottest is 524 C true at 2196 s, one-zone tube tau 0 phase 600: two different rows; three-zone worst 2260 s, 514 C); dev 8463 to 9950 s, 773 to 966 C. No case is later than 3600 s, above 600 C true or missed.

**Faults after a probe that ended alive** (row b, model hold 2.0 and 2.4 times too low, QUICK gains, one-zone large; fault at zone 0, `g1q_m4_r4_inject.py`; dev with the same injection; "later" = detection second now minus dev; true = true temperature at detection; frozen = noisy-free frozen reading, dead = element dead, k4 = all heat lost):

| row, injection | fault | dev | now | later, hotter |
|---|---|---|---|---|
| x2.0, probe end 34805 s, +300 s (35105) | frozen | guard 8 at 35705 s, 1178 C | guard 8 at 35706 s, 1196 C | 1 s, +18 C |
| | dead / k4 | guard 4 at 35735 s, 1098 C | guard 4 at 35736 s, 1113 C | 1 s, +15 C |
| x2.0, +900 s (35705) | frozen | guard 1 at 35774 s, 1176 C | guard 8 at 36306 s, 1198 C | 532 s, +22 C |
| | dead / k4 | guard 1 at 35774 s, 1149 C | guard 4 at 36346 s, 1113 C | 572 s, -36 C |
| x2.0, +1200 s (36005) | frozen | guard 8 at 36606 s, 1188 C | guard 8 at 36606 s, 1203 C | 0 s, +15 C |
| | dead / k4 | guard 4 at 36649 s, 1105 C | guard 1 at 36607 s, 1122 C | -42 s, +17 C |
| x2.0, +1800 s (36605) | dead / k4 | guard 1 at 36674 s, 1154 C | guard 4 at 37259 s, 1128 C | 585 s, -26 C |
| | frozen | guard 8 at 37206 s, 1192 C | not detected: the firing finished at 37000 s | see below |
| x2.4, probe end 32316 s, +300 s (32616) | frozen | guard 8 at 33216 s, 1146 C | guard 4 at 33211 s, 1159 C | -5 s, +13 C |
| | dead / k4 | guard 4 at 33264 s, 1067 C | guard 4 at 33258 s, 1076 C | -6 s, +9 C |
| x2.4, +1800 s (34116) | dead / k4 | guard 1 at 34443 s, 1098 C | guard 1 at 34202 s, 1139 C | -241 s, +41 C |
| | frozen | guard 1 at 34443 s, 1153 C | guard 8 at 34717 s, 1180 C | 274 s, +27 C |
| x2.4, probe 2 end 34848 s, +300 and +1800 s | frozen | dev already faulted at 34443 s (its own false trip) | guard 8 at 35749 / 37249 s, 1189 / 1193 C | no comparison |
| | dead / k4 | as above | guard 4 at 35783 / 37282 s, 1106 / 1112 C | no comparison |

The frozen reading injected 395 s before the schedule's end (x2.0, +1800 s) is not detected in time by any rule (guard 8 needs a 600 s window); the faster firing finishes at 37000 s with the true peak 1207 C, the same as the healthy firing, and dev only reaches its detection because its own firing runs longer. The x2.4 dead-element row at +1800 s is 241 s EARLIER than dev's trip, which is the same false guard 1 fault dev has in the firing without any injection (34443 s), at 41 C hotter at the trip; dev's trip there is the wrong-model false trip, not a detection of the injected fault, and this is the one row above the 30 C figure. Every injected fault is caught; the latest is 585 s later than dev (limit 1000 s); the hottest is 41 C above dev in that one row; in every other row where dev detected the injected fault it is at most 22 C above dev, except the x2.4 frozen row at +1800 s (guard 8 at 34717 s against dev's guard 1 at 34443 s: 274 s later and 27 C hotter, 1180 C against 1153 C), the next hottest (limit 30 C).

**Healthy firings** (`sim_at_e3q`, `sim_at_m1`, `sim_witness`, the g1quick healthy firings): 0 probes in the pinned healthy rows below (an aged or weak kiln does probe, see 14b); `sim_at_m1` 1479 of 1479 and `sim_witness` 304 checks, 0 failed, both with 0 diff lines against the dev build (the witness time stamp aside); `sim_at_e3q` verdict PASS; healthy tube-study firings (3-zone bare, one-zone bare, one-zone tube0, CT on and off) identical to the dev baseline (`m4/healthy/hl_*_base.log`: max true 1209 / 1207 / 1207 C, run end 49608 / 41676 / 41526 s, 0 trips, probes 0).

**Row f (ownerkiln nom bracket, 3 zones, CT on, cone 6 h10): why all three zones gain about 0.18 cone after one 355 s probe on the middle zone.** Trace `row_f_trace/` (dev against now, every minute, zones 0 to 2, 55000 to 60000 s) with the new `RX_TRACE` columns (setpoint, ramp lock, lagging mask, segment). The probe starts on zone 1 (mid) at 57401 s with the zone 23.7 C under its setpoint at duty 0.455 (model hold 0.293) and ends at 57756 s (error 14.9 C). The ramp lock is released at 56760 s in BOTH builds (the lagging mask is 0 from then, the setpoint is the constant 1213 C hold), so the lock and the arrival do not differ: the hold starts at the same second. In the 30 minutes after the probe the neighbours' duty is 1.000 on zone 0 and zone 2 in both builds (they are at their rail, in both runs, before, during and after the probe), so the probe changes no neighbour duty. What changes is heat that arrives through the plant: the mid zone is held 6 to 8 C hotter for the probe (1189 to 1197 C against 1189 to 1191 C) and then runs at duty 0.42 to 0.44 (the PID's own value, 0.45 on dev), and zone 0 and zone 2 read 2 to 3 C higher for the rest of the hold (1194 / 1178 C against 1192 / 1175 C at 58320 s) with no duty headroom of their own. The firing then ends 402 s later (58803 s against 58401 s on dev, the same hold) with 2 to 3 C more at the plateau for all three zones; that common extra time at 1190 to 1213 C is what the equal +0.18 cone on all three zones is. So the cone move is the probe's heat leaking into rail-limited neighbours plus a longer hold, not a change of ramp lock, arrival or neighbour duty. Why the hold ends 402 s later was not traced further (the hold end follows the executor's own end rule, not examined here).

**Sag and probe cycle (R1, the one-zone x2.0 firing finishes 0.53 cone short, accepted).** The PID's own duty stays under the true hold, so the zone runs a sag and probe cycle about 15 to 28 C under the setpoint: probe 1 from 33335 s to 34805 s (1470 s, the error falls from 24.5 C to 15.0 C), sag from 34805 s to 35706 s (901 s, the error grows from 15.0 C to 27.6 C), probe 2 from 35706 s to 36856 s (1150 s, 27.6 C to 14.9 C): period about 2370 s (39.5 min). The x2.4 firing has three probes (935, 1547 and 1092 s) and finishes at -0.21.

**Memory.** `thermal_guard_state_t` 364 to 452 bytes per zone (+88: round 4 +44: 3 flags, the tracker, the probe's three floats, the proof; round 5 +44: the probe's own window, 11 floats), `thermal_guard_input_t` 136 to 144 (+8, executor stack), `zone_runtime_t` +4 (`pid_duty`): 736 bytes for 8 zones (round 4: 384), all zero-initialised (`.bss`, none in `.dram0.data`). `sizeof(profile_exec_status_t)` stays 1808 (measured with MSVC against dev). No target build.

**Negative tests** (`tools/negtest.ps1`, all CAUGHT): conversion without the proof; proof never expires; proof not cleared by `restart_windows`; proof given to a probe with a 2 C rise; conversion without the 15 C error; probe end not restarting the window; `g1_probe_ok` ignored; probe not cleared at run end; proof not cleared at run end; proof kept by a trip; proof kept through a cooling segment; round 2: tracker rule off, probe never released, error on the raw reading, a trip leaves the probe (15 mutations). Round 5 (16 mutations of `thermal_guard.c`, `negtest_mutations.json`, all CAUGHT in `test_thermal_guard.c`): proof needs only 5 C (no rate x minutes); tracker requests during g1_defer; tracker requests during finish_short; the commanded duty dropped from the proof; lead compensation dropped from the request; lead compensation dropped from the proof; the request discards guard 1's window; the probe's own window never trips; a request at the rail; no two-window cap; no end at g1_defer; no end at finish_short; no end at g1_probe_ok false; a request ignoring g1_probe_ok; the own window without the at-rail average; the own window without the 0.6 relief. The executor-side `g1_probe_ok` load cap term and the ride-through `pid_duty` copy have no unit test (the executor is not linked into `test_thermal_guard`); they are pinned by the sim rows above only.

**Limits.** (1) The one-zone x2.0 firing with the model hold 2.0 times too low ends 0.78 cone short (round 4: 0.53; the sag and probe cycle above, the last probe ends at the final segment); x2.4 ends 0.52 short (round 4: 0.21). (2) The 1150 C blind rows are unchanged (still the open weakness: 1938 s / 1244 C bare, 1936 s / 1246 C one-zone). (3) The proof needs a probe to end alive first; a kiln that never has the model-based suspicion keeps the dev trip, and a zone that is truly dead at its first sub-rail trip is judged by dev's rule at dev's second. (4) A frozen reading in the last 600 s of a firing is not detected by any rule. (5) A probe commands full power on a laggard in a healthy slow kiln: extra heat (row f, +0.19 cone, over the 0.1 limit; coordinator decides).

### 14b. Round 6 (2026-12-25, fix round after the second review)

Data `data/g1quick/m4/round6/` (driver `g1q_r6_direct.c`, `g1q_r6_build.ps1`, `g1q_r6_compare.py`, `results_direct.txt`, `negtest_mutations.json`, `sweep/`, `g1q_r6_weak_rows.py`, `g1q_r6_stuck_rows.py`, `weak_rows.csv`, `stuck_rows.csv`).

**What changed.** (1a) A probe's own window seeds its minimum duty with 1.0 (the rail it forces) instead of the PID duty from before the override, so the 0.2 C/min relief is no longer denied in the first probe window. (1b) New input `g1_pid_duty` (`thermal_guard_input_t`, 0 = no override; the executor sets the PID duty, floored at 0.001, in the tick where `profile_executor_pid_tick.c` forced the rail). Guard 1's own window (its duty seconds, minimum duty, the gate that keeps the window open) and guard 4's idle arming clock count that duty; every other guard, and guard 2's window sum (`progress_window_cmd_duty_s`, new), keep the forced commanded duty. (2) A probe's end no longer discards guard 1's window (guard 2's armed second check is still dropped). (4) The finish-short latch (`arrival_gate_tick`, two places) reads `pid_duty` while the zone's `g1_probe` is set.

**Why the window gate and the idle clock were needed.** With only the window sums fed the PID duty, a probe that was cut after 1 to 400 s left 9 of 6000 stuck cases later than origin/dev by 76 to 365 s (worst 365 s): the window stayed open on the forced 1.0 while the PID asked for under 0.5 (its average then reads under 0.85, so the first window after the cut is not judged), and guard 4's backstop clock `idle_elapsed_s` stopped counting during the probe (guard 4 drift trip 325 s late). Both now read the PID duty, as dev does.

**Item 1 (false trips of a probe on healthy weak plants).** `g1q_r6_direct.c fire`: a PI controller and feedforward (model hold 0.85 to 1.1 times the true hold at the setpoint) driving a first-order plant that climbs 0.22 to 0.6 C/min at full power at the top (hold fraction 0.5 to 0.9, programmed rate 0.3 to 1.0 of that climb, gains and sanity rate drawn at random), 14000 firings, the same plants through three builds. Round 5 tree: 59 firings probed, 9 trip where origin/dev does not. This tree: 59 probed, **0 false trips** (target at most 2), 4 firings where dev trips and this tree does not (the probe lifts the zone), none later than dev (in the direct driver; the real executor is in 14c). The 9 of 14000 reproduce the effect, not its size: the reviewer's plants gave 134 of 14000; the plant family here is milder (no CT, no executor caps). Stuck readings (flat noisy reading 15 to 40 C under the setpoint, duty ramping to the rail, random hold, window, rail, sanity rate, slow-climb flag): the round 5 grid (3477 cases, the float loop gives 3477 not 3404) and 12000 random cases: **0 later than origin/dev** (worst 0 s; 824 and 1244 earlier, 33 and 979 detected where dev never trips). The 36 injection-phase cases (`sweep/`, 300 C ramp, own QUICK gains, CT off): all guard 1 heating failed, latest 2299 s (one-zone bare, phase 200, 511 C), hottest 524 C (one-zone tube tau 0, phase 600, 2195 s), none above 2300 s (the direct driver and the tube study; the real executor on weak kilns is later, see 14c). Real executor, noisy stuck reading 2 C (680, 600, 500, 400, 300 C true) and 8 C (500 C) under the setpoint, three-zone R_2_22000, QUICK gains, CT off (`stuck_rows.csv`): 6 of 6 identical to origin/dev (guard 1 at 17516, 15596, 12250, 13174, 10787, 8429 s, 0 probes).

**Item 2 (a cut probe).** `g1q_r6_direct.c cut`: the probe is cut by `g1_probe_ok` false for one tick 1 to 400 s after it starts, 6000 stuck cases: round 5 tree 709 later than dev (611 by more than 60 s, worst 868 s); this tree **0 later** (worst 0 s).

**Item 3 (mutations).** `test_g1_probe_round6` (17 checks in `test_thermal_guard.c`) and two checks in `test_profile_executor_prestart.c`. Each of the following 14 mutations is CAUGHT by `tools/negtest.ps1` (`negtest_mutations.json`, on the committed tree, baseline passed each time): lead compensation dropped from the probe window verdict; CT relief dropped; slow-climb floor dropped; `progress_rise_check_relaxed` ignored; CT seconds never counted; duty sum not reset for the second window; conversion allowed during a probe; guard 2's check kept at a probe's end; minimum duty seed back to the PID duty; guard 1's window fed the forced 1.0; probe end restarting guard 1's window; window gate on the forced duty; idle clock on the forced duty; finish-short latch on the forced duty (prestart). The CT relief and CT seconds mutations are caught by the same case (a blind reading with current and a corroborating peer must not trip: either half removed trips it). Not pinned by a unit check: guard 2's window sum keeping the forced duty (`progress_window_cmd_duty_s`), and the executor setting `g1_pid_duty` (the executor is not linked into `test_thermal_guard`; both are pinned only by the sim rows).

**Item 5 (the review's finding that healthy aged and weak kilns do probe, and their results).** The statement "0 probes everywhere that is healthy" in 14a is true only of the pinned healthy rows. An aged ownerkiln and weak kilns probe: ownerkiln nominal bracket at power x0.92, CT on (`weak_rows.csv`, dev against this tree): finished in both, 3 probes, ends 17 h 19 min against 17 h 44 min, cone -0.25 +0.16 -1.07 against -0.19 +0.15 -1.02 (up to 0.08 cone). At power x0.85 without current sensors guard 1 faults in both builds (dev 58575 s, now 67575 s, 7 probes, cone -3.7 against -6.9): detection is not earlier here; the review's rows (86760 to 72360 s and 72205 to 56724 s, 4 h earlier) are not in the repository and could not be re-run. Weak three-zone kilns (R_2_22000 and R_2_33000, QUICK gains, CT on, power x0.75 and x0.70, model hold 1.0, 1.6, 2.0, 2.4 times too low, 16 rows): 5 identical (all fault in both builds at the same second), 11 moved; 3 rows go from finished short (guard 4 drift end) to a guard 4 fault (22000 J/C x0.75 hold 1.6 and 2.0; x0.70 hold 1.6), 3 rows from a guard 4 fault to finished short (22000 x0.70 hold 2.0; 33000 x0.75 hold 2.0; 33000 x0.70 hold 1.6), 1 fault row faults 5 h earlier (33000 x0.70 hold 2.0, 90596 to 85660 s), and 4 finish short earlier by 0.3 to 5.9 h (the hold 2.4 rows). The three 33000 J/C rows that now finish short instead of faulting or finishing late end 15 to 25 cones short (-19.9, -19.3, -25.0 against -6.5, -9.3, -9.9 in dev at its fault or later finish), a larger shortfall than dev's. One ownerkiln row at power x0.80 with the model hold 1.3 times too low, CT on: finished short in both (22 h 01 min, cone -5.18 against -5.42). So the review's "four finish-to-fault rows, one the other way" is reproduced in kind (three, and three the other way), with other plants. Why: in the 22000 J/C x0.75 hold 1.6 row dev finishes short through `finish_short_drift_end` on zone 2 alone (weak-zone release reason 4, equal miss); with the probe the whole kiln runs about 45 min faster and hotter (true peak 1103 1110 1081 C against 1086 1097 1067 C), the weak-zone release ends with reason 3 (hold-back cap) and one zone (z0) trips guard 4 drift at 56558 s and the other two zones are abort copies of that trip (corrected in 14c), so the single-zone conditions of `finish_short_drift_end` do not hold. The probe's extra heat on the weak zone, not a probe condition itself, changes which release rule fires; this is read from the printed WZR lines, not traced to the condition. (Superseded by the pause of 14c: with it these 16 rows equal dev.) No one-condition remedy was known to me then (every candidate changed the owner-ruled weak-zone release or the probe's trigger), so nothing was changed; the options are for the coordinator: no probe while a weak-zone release is armed, or accept the move (it is a heating-more kiln that ends 0.3 to 6 h earlier and, in three rows, much shorter). With a relay load cap that clips the zone (`g1_probe_ok` false) the probe is off, so detection there is no better than origin/dev's (the review's point; not measured here). A slow creep of 0.16 to 0.21 C/min passes the 0.2 C/min relief in the direct driver (the review measured 62 of 4729 later than dev); it is not reproduced in the executor and was not re-measured here.

**Sizes (host, MSVC x64).** `thermal_guard_state_t` 480 B (round 5 tree 476, origin/dev 388), `thermal_guard_input_t` 152 B (144, 136; two pointer-aligned floats on the host, +4 B on the target), `sizeof(profile_exec_status_t)` stays 1808 (static assert compiled).

### 14c. Round 7 (2026-12-25): the tracker pauses while another zone holds the schedule; M1 corrections

Data `data/g1quick/m4/round7/` (`negtest_mutations.json`, `sweep/`, `weak_rows.csv`, `grid_*.csv`, `g1q_r7_grid.py`, `g1q_r7_weak_rows.py`, `g1q_r7_summary.py`, `tube_dev.txt` / `tube_now.txt`, `l3_row_dev.txt` / `l3_row_now.txt`). Host simulation only.

**Cause and fix (the review's finding).** On a multi-zone kiln the ramp lock holds the shared setpoint while a lagging zone catches up. A zone that is not lagging then waits on a paused schedule: its setpoint stands still, or with ramp assist stretching (`ramp_lock_held` stays true, `profile_executor.c` 1661) creeps on slowly; and a zone the weak-zone release dropped from the lagging mask also counts as held by a peer although it lags (accepted behaviour). "Not climbing" is then weak evidence of a dead element, yet the round 2 tracker counted it and could ask for a probe (full power on a healthy zone). New input `g1_held_by_peer` (true when `ramp_lock_held` and the zone is not in `ramp_lock_lagging_mask`): the tracker pauses, neither counting a tick nor judging, and a held tick is skipped, it does not restart the window. The four guard 1 inputs (`model_hold_duty`, `g1_pid_duty`, `g1_probe_ok`, `g1_held_by_peer`) moved from the 25-line initialiser in `profile_executor.c` into `exec_g1_probe_inputs()` (`profile_executor_pid_tick.c`), so the host tests call the production code (`test_g1_probe_executor_side`). Also in this round: (L1) guard 1's slow-climb floor reads `g1_win_duty(in)`, the duty its window sums count (the PID duty under a probe's forced rail); guard 4's readers keep the forced duty (real heat), said in a comment at each; (the three integral reseeds, `profile_executor_pid_tick.c` and twice `profile_executor_config_reload.c`, pinned by `test_g1_probe_reseeds_read_pid_duty`: probe on, `pid_duty` 0.5, `duty` 1.0, reseed forced, `pid_duty` stays within 0.02 of 0.5); (M3) the tube-study harness (`sim_tube_study.c`, `sim_firing_eval.c`) now feeds `g1_pid_duty` and `g1_held_by_peer` as the executor does.

**Negative tests** (`tools/negtest.ps1`, 15 mutations, baseline passed, all CAUGHT; `negtest_mutations.json`): forced `duty = 1.0f` removed; `g1_pid_duty` fed 0; `model_hold_duty` fed 0; load-cap denial term removed; owed load-cap time term removed; `g1_held_by_peer` always false; lagging mask ignored; each of the three reseeds back on `z->duty`; the ride-through copy back on `duty`; guard 2's sum on the PID-duty sum; the pause removed; the pause turned into a clear of the tracker; the slow-climb floor back on the commanded duty. New tests: `test_g1_probe_round7` (guard 2 arms on the forced duty, the pause in three modes, the floor), `test_g1_probe_executor_side`, `test_g1_probe_reseeds_read_pid_duty`, one ride-through check.

**Tube study and detection sweep (M3).** `sim_tube_study` default run, dev against this tree (`tube_dev.txt`, `tube_now.txt`): the pinned g1quick rows are the only moved lines: bare 3-zone 300 C ramp, CT off and on: dev guard 3 at 8463 s / 773 C and guard 1 at 9958 s / 867 C, now guard 1 at 2047 s / 489 C (round 5: 2048 s; 2 probes); large one-zone 300 C: dev 9865 s / 956 C, now 1986 s / 492 C (round 5: 1987 s); the 1150 C rows (1938 s / 1244 C bare, 1936 s / 1246 C one-zone) and tube tau(T) (1003 s / 429 C, 868 s / 1202 C) are identical to dev; the g12study usable on-time is 9005271 zone-seconds (9023020 on dev, round 5 9004621). The 36-case detection sweep (`sweep/sw_now_*.csv`, `sw_dev_*.csv` = the same binary with `KILN_G1Q_OFF=1`): 36 of 36 detected by guard 1, all 36 identical in second and field to round 6; worst 2299 s (one-zone bare, phase 200, 511 C), median 2178 s, hottest 524 C; dev worst 9950 s, median 8899 s, 966 C. The worst detection stays under 2300 s.

**Real executor against dev** (`sim_realexec`, dev = origin/dev a898abe26). The 19 weak and ownerkiln rows of 14b (`weak_rows.csv`): 19 of 19 equal to dev (same end state, same second, same cone error); 0 probes in the 16 weak rows (the 16 rows that moved in round 6 do not move now). The grids below are my own (the reviewer's row lists are not in the repository): `g1q_r7_grid.py`, six plants R_{0,1,2}_{22000,33000}, cone 6 hold 0 (RXPROF 1) and hold 10 (RXPROF 15), power x1.0 / 0.85 / 0.75 / 0.70, model hold 1.0 / 1.6 / 2.4 times too low, own and QUICK gains = 144 rows each with and without current sensors; the one-zone grid (`RX_ONEZONE=1`) the same plants with model hold 1.0 / 2.4 = 96 rows:

| grid | rows | moved | dev finished, now fault | dev fault, now finished |
|---|---|---|---|---|
| 3 zones, current sensors, hold 0 | 144 | 15 | 0 | 0 |
| 3 zones, current sensors, hold 10 | 144 | 16 | 0 | 0 |
| 3 zones, no sensors, hold 0 | 144 | 14 | 0 | 3 |
| 3 zones, no sensors, hold 10 | 144 | 13 | 1 | 1 |
| 1 zone, current sensors, hold 0 / hold 10 | 96 each | 9 / 10 | 0 / 0 | 5 / 2 |
| 1 zone, no sensors, hold 0 / hold 10 | 96 each | 9 / 10 | 0 / 0 | 5 / 2 |

The one row that finishes on dev and faults now: 3 zones, no sensors, hold 10, plant 2 / 22000 J/C, power x1.0, model hold 2.4 times too low, QUICK gains (guard 1 at 54136 s). The review tested it and the row is chaotic: dev faults on the same row at power x0.995, x0.9975, x0.98, x0.97 and x1.02 and finishes at x1.0025, x1.005 and x1.01. Over sensor-noise seeds the faults are 15 of 80 on dev against 8 of 80 here (22000 J/C, hold 10), 21 of 78 against 2 of 78 (22000, hold 0), 3 of 60 against 4 of 60 (33000, hold 10). Cause: the zone cycles between full duty and about 0.6 with a period of about 20 minutes as it crosses the 25 C PID range, and a 15-minute guard 1 window fails or passes by its phase. This false trip exists on dev (it needs all three together: no current sensors, QUICK gains, a stored model 2.4 times too low); see KNOWN_ISSUES `G1QUICK-M2-PHASE`.

**Stuck readings in the real executor** (noisy reading stuck 2 / 8 / 20 C under the setpoint, `grid_stuck_nom.csv`, `grid_stuck_weak.csv`, `grid_l3.csv`; detection = trip second minus injection second, per build because the injection second moves when a probe ran before it): nominal kilns (3 plants, 4 injection temperatures, 2 depths, zones 0 and 1 = 48 rows): all 48 equal to dev, worst 1189 s, median 890 s. Weak kilns (R_2_22000 and R_2_33000, power x0.75 / 0.70, model hold 1.0 / 2.0, 5 temperatures, 3 depths = 120 rows): 12 moved, none later than dev, worst 3638 s now against 29665 s on dev. So the worst detection of 14b is 2299 s only in the direct driver and the tube study; in the real executor on weak kilns it is about 3.6 thousand s (the reviewer's grid gave 2.9 to 3.0 thousand s), always at or before dev. Where it is still later than dev (the reviewer's sweep of the injection temperature from 1080 to 1137 C in 3 C steps, one-zone, seconds from injection to trip): on 22000 J/C the average is 1185 s on dev and 1217 s on this tree, the worst 1722 s against 1709 s; on 33000 J/C the average is 1195 s against 1209 s, the worst 1537 s against 1693 s. Either way detection moves by up to one 15-minute window, with about the same average; on 33000 J/C dev trips falsely before the injection in the four hottest rows and this tree does not. (The single row quoted earlier, dev 910 s against 1727 s, is one point of this spread.)

**L3 traced.** The reviewer suspected the alive-proof conversion. It is not: a debug build printing every conversion and every tracker request over all 48 `l3` rows shows 0 conversions. In the late row a tracker probe ran BEFORE the injection (zone 1092 C under a setpoint of 1119 C, proof 0, a real sag of the one-zone kiln with a model 2.4 times too low), lifted the zone, and the firing reached 1100 C 196 s earlier (injection at 27638 s against 27834 s on dev). The stuck reading then meets guard 1's 15-minute window at a different phase: dev closes a failing window 910 s after the injection (at 1112 C), the new tree 1727 s after (at 1147 C, 35 C hotter), which is one window less the phase difference. It is window phase of two different trajectories, not a rule that converts a trip, and no small, safe correction exists that restores dev's second for this row without changing when the probe may run; nothing was built. Of the other two moved `l3` rows, v2 33000 J/C is earlier (1562 s after injection on dev, 880 s now), and v0 33000 J/C is not a detection row: dev trips guard 1 at 28331 s, before any injection (its own false trip with the model 2.4 times too low), while this tree probes, survives, and detects the injection at 29131 s (921 s after it).
