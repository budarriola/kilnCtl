# NOCTHOT: guard 1 aborts a hot kiln that has no current reading (study, 2026-12-26)

Measurement and one recommended rule. No shipped code changed. Host simulation only (`sim_realexec`: the real profile executor and the Pico guards on the `ownerkiln2` plant, `docs/sim/REALEXEC_HARNESS.md`, `docs/sim/OWNERKILN2_MODEL.md`), no kiln access of any kind. Base: origin/dev a8f02ff87. Settings as in `docs/sim/LOGTUNE2_STUDY.md` (set L gains and model, guard 8 on at 150 C for 1800 s, max ramp 300 C/h, kiln maximum 1355 C, cone 04 = profile 14, cone 6 = 15, cone 10 = 16, heater window 60 s). The plant above 954 C is extrapolated. The harness reads `RX_NOCT=1` as "no current sensor", `DC_CTSHARED=1` as "one sensor shared by all zones" (the executor answers `G3CT_NONE` for it, `profile_executor.c:371`, so it behaves like none; every shared row below equals its none row), and per-zone sensors are the default.

The DEADCOLD study (a worktree note and its data, not on dev; its harness patch and runner are reused here, copies under `data/nocthot/`) found the same four effects as symptoms; this study explains them and measures rules.

## Answers in plain words

1. **Real or artefact?**
   - a) Healthy cone 6 aborts on guard 1: **real firmware behaviour, but the rows are not "healthy" in the sense of reaching the programmed temperature.** The plant's ceiling at full power is 1202 / 1204 / 1201 C (nominal), 1193 to 1196 C (as-run) and 1159 to 1162 C (high loss) per zone, below the cone 6 peak setpoint of 1212.8 C; only the low-loss bracket gets past 1272 C (and it does not trip). The elements are fine; every zone sits at duty 1.00 and climbs 0.13 to 0.19 C/min near its ceiling. With any current sensor the same firing ends by heat work at 13.9 to 14.6 h (nominal and as-run) or 17.6 to 18.5 h (high loss) with cone -0.07 / +0.15 / -0.07 at worst. Without one it aborts at 9.9 to 13.7 h with cone -0.37 to -7.1. So the abort is a **false stop of a kiln that is merely at its limit**.
   - b) Weak but working kilns: **real**. 50 % power, three zones: FAULT at 13.7 h without a reading, finish 13.9 h at cone +0.05 / +0.12 / -0.10 with one. 25 %: FAULT 11.7 h against finish 21.2 h at -0.02 / +0.02 / -0.28. One zone: 50 % FAULT at 12.3 h without a reading against a finish-short with one. **One zone at 25 % faults at 14.5 h with sensors too, and that is a different thing:** its ceiling is 450 to 457 C, under the 600 C floor of every plateau and current-relief rule, so no rule that keeps a floor can end it short. I did not lower the floor (a dead element at 450 C looks the same).
   - c) As-run cone 04 on guard 3 at 0.4 to 0.9 h: **real, same family but a different cause**. The stored heating model **was present** (the gain file carries K, tau, dead time and the loss curve, `RX_NOMODEL` unset). Removing the model makes the trip earlier (a hand run of the as-run seed 0 row: 0.32 h without the model, 0.67 h with it), so a missing model is not the cause. The cause is the missing current: guard 3's weld test ("heat commanded off 808 s but temperature rose 13.7 C, 1.00 C/min") is saved by the current veto when a sensor shows 0 A with the relay off; the as-run bracket's candle ramp at 60 C/h makes the zones climb 1 C/min with the relay off (warm walls, tube lag), exactly the shape of a welded relay. With per-zone sensors the same row finishes at 10.9 to 11.0 h. Not touched by the rule below; the other agent's guard 3 rows (no stored model) are likely the same family and a worse case of it.
   - d) A dead zone ends as a FAULT at about 16 h: **real**, and it is the same abort as a), only fired by a dead zone. No harness artefact remains here (the DEADCOLD K4 timer artefact only hid the G12 notice for per-zone sensors; it does not change guard 1). Values: dead from 120 s 15.96 h, dead at 600 C 16.02 h, dead at 600 C in a cone 6 firing 14.26 h.
2. **What guard 1 compares.** After a window (900 s at the shipped setting, 300 s floor on a tubed zone) in which the zone's average duty over rail is at least 0.85 (`g12_window_at_rail`, `thermal_guard.c:432`, `THERMAL_GUARD_G12_AT_RAIL_FRAC`), the reading must have risen by `rate x minutes` (0.5 C/min x 15 = 7.5 C; 0.15 C/min x 15 = 2.25 C when `slow_climb_ok` and the zone is at duty >= 0.95 and >= 900 C), `thermal_guard.c:1056` and `:1086`. Reliefs: (i) rule (d), minimum window duty >= 0.6 and climbing >= 0.2 C/min (`:1084`); (ii) `g1ct_relief` (`:688`): the zone's own current at or above the absolute floor for half the window's rail seconds, reading >= 600 C, window not falling, a peer within 35 C (or between peers within 50 C), no peer 8 C over its own setpoint; (iii) `progress_rise_check_relaxed`, `finish_short`, `g1_defer` (caller-set). Why none applies to a kiln at its ceiling: the climb is 0.13 to 0.19 C/min, under the 0.2 of (i) and, in the high bracket at 1100 C where `slow_climb_ok` is false, far under 7.5; (ii) needs a current sample, which a no-sensor or shared-sensor kiln never delivers; (iii) is only set by the executor on the weak-zone, arrival and stretch paths, which a kiln that is simply at its ceiling under the ramp lock does not take (finish-short latch formed at 9.9 to 10.1 h in the nominal rows but is not carried to the trip tick). The end that would have saved it is `finish_short_plateau_end` (`profile_executor_relay_io.c:1952`), but `plateau_trip_ok` (`:1937`) refuses guard 1 without a live current sensor ("guard 1 without a sensor stays a fault, owner question open").
3. **Candidates** (all measured, section 3): P1 = plateau end for a sensorless guard 1 trip (no new state, reuses the plateau history that is already kept per zone); R = guard 1's current relief without the current clause for a zone that never delivered a usable current sample, with its peer corroboration, slope, over-fired-peer and floor tests unchanged; rate relief only (0.08 C/min, duty >= 0.95, >= 1000 C); and combinations. Result: **the rate relief alone fixes only the nominal cone 6 rows and delays the others** (the climb keeps falling below 0.08 C/min: as-run seeds 1 and 2 and the high bracket still abort, 0.25 to 3.6 h later, and one-zone cone 6 aborts at +0.48 cone over-fired); P1 alone only relabels the abort as finish-short at the same second (cone unchanged, -0.4 to -7); R alone fixes the cone but leaves one-zone kilns faulting (no peer to corroborate); **R + P1 with a 600 C floor is the only combination that gives the sensor-kiln outcome.**
4. **Measured** (section 3): 205 rows per candidate, 7 candidates, 1435 firings. With R + P1 (600 C floor, called NOCTHOT here) 76 of 82 no-sensor rows and 35 of 41 shared-sensor rows end in the same state at the same time as the per-zone-sensor row (before: 40 and 19). The six that differ in each sensor class: the three as-run cone 04 guard 3 rows, the pulled-thermocouple row (0.001 h later), and the dead zone at 600 C in a cone 04 and in a cone 6 firing (section 3: runs on instead of a FAULT). All 82 per-zone-sensor rows are bit-identical to dev for every candidate.
5. **Recommendation: NOCTHOT = R + P1, floor 600 C, size S (about 15 lines of C in 3 files), no new state.** The one real cost: a dead zone in a no-sensor kiln, today a FAULT at 16 h, becomes a firing that runs on at full power until the general end for a stalled ramp (the other package) finishes it short at 24.5 h (dead from start) or 36 to 50 h (dead at 600 C). Same as a dead zone with per-zone sensors from the start today (runs on, 60 h row). Memory: .dram0.data +0 B (see section 5).

## 1. What happens in the firing (a), measured

Cone 6, no sensor, nominal / as-run / high, three seeds each (`data/nocthot/results/matrix_rows.csv`, `C0`). Window values from the trip text; node temperatures are the plant's true sensor nodes.

| bracket, seed | abort | zone | node T (bot/mid/top) | rise in window / need | rate | cone at abort |
|---|---|---|---|---|---|---|
| nom v0 | 13.49 h | 1 | 1180 / 1182 / 1180 | 2.12 / 2.25 C | 0.141 C/min | -0.50 / -0.32 / -0.50 |
| nom v1 | 13.73 h | 0 | 1180 / 1183 / 1180 | 2.02 / 2.25 | 0.135 | -0.37 / -0.18 / -0.37 |
| nom v2 | 12.80 h | 2 | 1169 / 1172 / 1169 | 2.20 / 2.25 | 0.147 | -1.38 / -1.20 / -1.38 |
| as-run v0..v2 | 12.79 to 13.59 h | 0 / 2 / 0 | 1165 to 1177 | 1.93 to 2.04 / 2.25 | 0.129 to 0.136 | -0.70 to -1.59 |
| high v0 | 12.34 h | 0 | 1140 / 1143 / 1140 | 2.10 / 2.25 | 0.140 | -3.29 |
| high v1 | 10.13 h | 2 | 1101 / 1102 / 1101 | 2.36 / **7.50** | 0.157 | -6.67 |
| high v2 | 9.91 h | 0 | 1098 / 1101 / 1099 | 2.88 / **7.50** | 0.192 | -7.14 |

All zones at duty 1.00 (window minimum 0.78 to 1.00), setpoint 12 to 26 C above the readings (the ramp lock stretches it; high v1 and v2 are at the 1112.8 C intermediate hold, 11 to 14 C below it, where `slow_climb_ok` is false and the bar is the full 7.5 C). With a current sensor `g1ct_relief` applies in every one of these windows. Which zone trips is whichever window closes first; all three zones read within 3 C of each other, which is what separates this from a dead element (section 3: a dead zone rides within 9 C of its neighbours too, so the spread cannot be used).

Plant ceilings at full power, profile 900 (setpoint 1330 C, 80 h): nominal 1202 / 1204 / 1201 C, as-run 1193 / 1196 / 1193, high 1159 / 1162 / 1158; the low-loss run ended by itself at 13.1 h at 1272 to 1274 C (not a ceiling measurement). The programmed cone 6 peak is 1212.8 C. So nominal, as-run and high cannot reach it at any duty; they reach cone 6 by heat work (LOGTUNE2 question 4).

## 2. Why the harness is not the cause

| suspect | verdict |
|---|---|
| start state | no: seeds 0..2 with starts 18 to 28 C and the 1 % mains walk give the same class (9 of 9 nominal / as-run / high no-sensor cone 6 rows abort, 0 of 9 with sensors) |
| missing contactor timer (`k4_closed_s`) | not involved: guard 1 does not read it; the timer only matters to the G12 notice |
| wrong gains | no: the same gains finish all 82 per-zone-sensor rows; the abort is the missing relief, not the gain |
| plant bracket unable to reach cone 6 | **yes, partly**: nominal, as-run and high cannot reach 1212.8 C (ceilings above). That makes the rows "kiln at its limit", not "healthy kiln that can finish", and it is exactly the case the owner rule "a stalled or weak kiln finishes short" covers |
| stored model absent | no: present in every row (checked for the as-run guard 3 row, finding c) |

## 3. Candidates and the matrix

Rows (one firing each, `sim_realexec`, seeds as LOGTUNE2): 3 zones, brackets low / nominal / high / as-run, cone 04, 6, 10, three seeds, sensors per zone / shared / none; one zone, cone 04, 6, 10, three seeds, per zone / none; power 0.7 / 0.5 / 0.25 on every element (cone 04 and 6, 3 zones and 1 zone); small (x0.4) and large (x2) kilns on the owner_real variant 0 plant; ramps: profile 98 (150 C/h, no candle) and 97 (300 C/h); faults on the nominal 3-zone and the one-zone plant: element dead from 120 s, at 600 C, at the start of the hold; pulled, slipped (0.3 C/min) and frozen thermocouple at 600 C; welded relay at 600 C; weak element 50 % and 25 % from 120 s; frozen reading at the hold. 205 rows per candidate.

Candidates (scratch switches in `data/nocthot/patches/nocthot_candidates_scratch.patch.txt`; the patch also holds the DEADCOLD guard 1 window print):

| id | what | switch |
|---|---|---|
| C0 | dev | none |
| C1 | P1: plateau end for a guard 1 trip of a zone that never delivered a current sample (window not falling, reading >= 900 C, plateau shape and peers as for guard 4) | `NH_P1` |
| C2 | R: `g1ct_relief_core` without the current clause for such a zone, reading >= 900 C | `NH_R` |
| C3 | R + P1, floor 900 C | both |
| C4 | rate relief only: such a zone at >= 1000 C, window minimum duty >= 0.95, climbing >= 0.08 C/min | `NH_RATE` |
| C5 | C4 + P1 | |
| **C6** | **R + P1, floor 600 C** | `NH_MINC=600 NH_P1MINC=600` |

"Never delivered a current sample" is `g4_sample_mask` clear and no usable sample now (`profile_executor.c:496`, `:512`); a zone with a sensor whose element died has delivered samples (0 A), so it is not in this class. That is what keeps the per-zone-sensor rows bit-identical.

**Per-zone sensors: 82 rows, identical to dev for every candidate** (end state, time, cone, trips; `matrix_rows.csv`).

No-sensor and shared-sensor healthy rows (H, P, S, R groups, 63 none + 30 shared), end states:

| cand | none: FAULT / SHORT / DONE / RUN | shared: FAULT / SHORT / DONE / RUN | false stops (FAULT where the per-zone-sensor row does not fault) of 93 |
|---|---|---|---|
| C0 | 39 / 0 / 24 / 0 | 18 / 0 / 12 / 0 | 51 (6 of them guard 3) |
| C1 P1 | 11 / 28 / 24 / 0 | 7 / 11 / 12 / 0 | 12 |
| C2 R | 19 / 6 / 35 / 3 | 7 / 0 / 21 / 2 | 20 |
| C3 R+P1 900 | 11 / 14 / 35 / 3 | 7 / 0 / 21 / 2 | 12 |
| C4 rate | 35 / 0 / 28 / 0 | 14 / 0 / 16 / 0 | 43 |
| C5 rate+P1 | 12 / 23 / 28 / 0 | 7 / 7 / 16 / 0 | 13 |
| **C6 R+P1 600** | **7 / 16 / 35 / 5** | **5 / 0 / 21 / 4** | **6, all guard 3** |
| per-zone sensors (any) | 4 / 16 / 38 / 5 of 63 | | |

(C6 FAULT remainders: the six guard 3 rows and the four 25 % power rows, which fault with sensors too; RUN rows never end before 60 or 80 h, as with sensors.) Cone 6 outcome, nominal / as-run / high, three seeds, no sensor: C0 aborts at 9.9 to 13.7 h, cone -0.37 to -7.14. C6: DONE at 13.9 to 14.2 h (nominal), 14.3 to 14.6 h (as-run), 17.6 to 18.5 h (high), cone -0.06 / +0.11 / -0.07 (nominal), -0.05 / +0.12 / -0.07, -0.04 / +0.15 / -0.07: **identical to the per-zone-sensor rows to the second**. One-zone cone 6 and 10 (no sensor): FAULT 12.5 to 19 h in C0, SHORT at the same second in C6 as with a sensor (cone -0.08 / -0.42 / -0.68 for cone 6).

Rule-by-rule findings: C4 fixes the nominal cone 6 rows and as-run seed 0 but only moves the other aborts by 0.25 to 3.6 h (high bracket cone -2.1 to -3.0 instead of -3.3 to -7.1, as-run seeds 1 and 2 -0.2 instead of -0.7 to -1.6, still FAULT; one-zone cone 6 faults at +0.02 to +0.48 cone, an over-fire); C1 only relabels (the cone at the end is the abort's cone, -0.37 to -7.1); C2/C3 with the 900 C floor leave the 50 %-power kilns (ceiling 770 C) as FAULT, C6 with 600 C does not (ends the same as with sensors); one-zone rows have no peer so C2 alone does nothing for them (C3 and C6 fix them through P1).

Fault rows, nominal 3-zone cone 04 unless noted (`inject` = injection time; "+h" after it), none sensors, C0 against C6; the shared rows are equal to none:

| fault | C0 (dev) | C6 | per-zone sensors (dev) |
|---|---|---|---|
| dead from 120 s | FAULT g1 15.96 h | runs on; stalled-ramp end replays at **24.47 h** (60 h row: cone -0.71 / -0.70 / -1.13) | runs on (60 h) |
| dead at 600 C (20573 s) | FAULT g1 16.02 h (+10.3 h) | runs on; stalled-ramp end at **50.3 h** | FAULT g1 16.46 h |
| dead at 600 C, cone 6 firing | FAULT g1 14.26 h | runs on; stall end at **36.2 h** | FAULT g1 14.26 h |
| dead at the hold start | FAULT g4 10.86 h (+0.26 h) | same | same |
| weak 50 % / 25 %, from 120 s | FAULT g1 13.71 / 11.73 h | DONE 13.93 / 21.23 h, cone +0.05 / +0.12 / -0.10 and -0.02 / +0.02 / -0.28 | same as C6 |
| slipped thermocouple (0.3 C/min) | FAULT g1 7.96 h | FAULT g1 8.21 h (+0.25 h) | 8.21 h |
| frozen thermocouple at 600 C / at the hold | FAULT g8 5.88 h / 10.77 h | same | same |
| pulled thermocouple at 600 C | DONE 11.40 h | same | same |
| welded relay at 600 C | DONE 11.18 h | same | same |
| one zone: dead from start / at 600 C / at hold | FAULT g1 0.80 h / g4 6.07 h / g4 10.93 h | same | same |
| one zone: pulled / frozen / slipped | FAULT g1 5.93 h / g8 5.96 h / FAULT 11.56 h | same | same |
| one zone: weak 50 % | FAULT g1 12.27 h | SHORT 12.27 h (same as with a sensor) | SHORT |
| one zone: weak 25 % | FAULT g1 14.49 h | FAULT g1 14.49 h (ceiling 451 C) | FAULT g1 14.49 h |

Detection time of every real fault other than the dead element is unchanged, except the slipped thermocouple, 0.25 h (one window) later: its reading is above 600 C and still within 35 C of both peers when the first window closes, so the relief takes that window; it faults on the next one (the same time as with per-zone sensors). The dead-element rows at 600 C are the ones that move: from a FAULT at 16 h to a firing that is stopped by the general stalled-ramp end of the other package.

The stalled-ramp end replay (`data/nocthot/results/stallend_replay_C6_run_rows.json`, the DEADCOLD condition: ramp, ramp lock held, every driving zone at the rail, 3 h, rise under 2 C, setpoint more than 15 C above the readings) on the 21 rows that never end by themselves in C6: reported at 19.2 to 22.3 h for the 70 % / 50 % power kilns, 21.2 h for the high-loss cone 10 row, 24.5 h for the dead top from start, 36.2 h and 50.3 h for the dead zone at 600 C. Same replay results for the per-zone-sensor rows of the same plants. The replay checks the condition on the trace; the end itself was not run (the other package builds it).

## 4. Owner rules

| rule | NOCTHOT (C6) |
|---|---|
| a stalled or weak kiln finishes short, not a fault | yes: weak 50 / 25 % kilns and the cone 6 ceiling kilns end DONE or SHORT; the dead zone ends short at the stalled-ramp end |
| real faults are not relaxed | slipped thermocouple 0.25 h later; frozen, pulled, welded, k4, hold-dead rows unchanged. **The dead element at 600 C in a kiln with no current reading is relaxed: FAULT at 16 h becomes a finish-short at 36 to 50 h.** This is the one row against this rule and it is not detectable without current (DEADCOLD: no heat-only rule separates dead from weak); the user sees "kiln could not climb", as for any stalled kiln |
| never abort while one thermocouple works | no abort added; the guard 1 abort of a hot no-sensor zone is converted |
| a momentary drop never faults | untouched (the relief and the plateau end only act on valid readings; the plateau history already ignores non-finite samples) |
| no stored normal current as a ratio | none used; the new clause removes a current test, adds no ratio |
| over-firing as bad as under-firing | the cone 6 rows end at -0.07 to +0.15 (inside 0.35); the dead-zone rows run to the stalled-ramp end at about -3 cone (60 h value -0.7 to -1.6, still under, over-fire limit about +0.35 is more than 150 h away per DEADCOLD) |
| one-zone kilns with one thermocouple and no sensors | covered through P1: end state and time equal to the per-zone-sensor one-zone rows (cone 6: SHORT 12.5 to 12.9 h) |

## 5. Recommendation and size

**NOCTHOT: for a zone that never delivered a usable current sample this run,** (R) let `g1ct_relief_core` (`thermal_guard.c:688`) skip its first clause (current on for half the window's rail seconds) and keep every other clause (reading >= 600 C, window not falling, a peer within 35 C or between peers, no peer 8 C over its setpoint); and (P) let `plateau_trip_ok` (`profile_executor_relay_io.c:1937`) accept a guard 1 trip of such a zone when the window is not falling and the reading is >= 600 C (the plateau shape, peers and one-zone J7 testimony tests that `finish_short_plateau_end` already applies stay). Everything else, the at-rail gate, the window, the slow-climb bar, per-zone sensors, is unchanged.

- **Size S.** About 12 lines of C: one `bool g1_no_ct` in `thermal_guard_input_t` (`thermal_guard.h`, set once in `guard3_ct_apply` from `ok` and `g4_sample_mask`), 3 lines in `g1ct_relief_core`, 3 lines in `plateau_trip_ok`. A host test (a hot sensorless window relieved; the same window with a sample showing 0 A still trips; the plateau end for a sensorless trip) and a negative test per clause are needed before landing; not written here.
- **Memory.** `.dram0.data` +0 B: the new field lives in the input struct that `profile_executor.c:2541` builds on the stack every tick; no state added to `s_exec`, the guard state or NVS. Code about 100 to 150 B of flash (estimate, not built for the target). The 134 B `.dram0.data` headroom is untouched. The probe input builder (`exec_g1_probe_inputs`, `profile_executor_pid_tick.c:189`) leaves the field false, so the probe window's relief is unchanged.
- **Prototype.** `data/nocthot/patches/nocthot_candidates_scratch.patch.txt` (environment switches instead of constants; the production version drops the `getenv` calls and fixes the floor at 600 C) on top of `nocthot_harness_scratch.patch.txt` (the harness switches of the DEADCOLD scratch patch: K4 timer feed, shared sensor, hot start; and the guard 1 window print). Not for landing.
- **Alternatives rejected by the data.** Rate relief at 0.08 C/min: fixes the nominal rows, delays the others by 0.25 to 3.6 h and over-fires a one-zone kiln by up to +0.48 cone before its abort (C4). Plateau end alone: relabels, the cone stays at -0.4 to -7 (C1). Floor 900 C: leaves weak 50 % kilns faulting (C3). A longer window: the slow-climb bar is already 0.15 C/min and the failing windows are 0.13 to 0.19 C/min, a longer window does not move it.

## 6. Not covered

- Everything is simulated, the plant above 954 C is extrapolated and the sim is about 3 x too fast against the kiln (`project_real_kiln_measured_2026_12_19`); the near-ceiling climb rates (0.13 to 0.19 C/min) are those of the extrapolated part. Needs a real slow-kiln check before it ships.
- The stalled-ramp end of the other package was replayed on the trace, not run; so the end state of the "runs on" rows and the cone at that end are not measured (cone at 60 h is). With no such end the dead-zone rows would run to the 60 h limit.
- The shared-sensor case is the harness's "executor refuses to attribute" model, not a summed sensor with relay-edge attribution.
- Guard 3 (finding c) is not changed; whether the other agent's no-model rows share the cause is not measured here.
- 25 % power kilns (ceiling about 450 C) fault with and without sensors below the 600 C floors; not touched.
- No host test, no negative test, no target build of the candidate; no unit test of the new clause. The harness's own self-check was not rerun on the patched tree beyond the build.
- Seeds: three per cell; mains walk 1 %; no thermocouple disturbance rows.
- The tooling pass-through rows (`pulled`, `welded`) are the harness's: the zone finishes with neighbours' heat in this plant.

## 7. Reproduce

Apply `data/nocthot/patches/nocthot_harness_scratch.patch.txt` and `nocthot_candidates_scratch.patch.txt` in a scratch worktree of origin/dev (`git apply`), build `sim_realexec` (`firmware\KilnFW\App\test\build_host_tests.ps1 -Only sim_realexec -OutDir <dir>`), copy the LOGTUNE2 gains (`data/logtune2/gains/`) to `<scratch>/g` and append `results/extra_profiles_rxprof_lines.txt` to copies as `L97.txt` and `L98.txt`; `R0.txt` = the `RXPLANT`/`RXZ` lines of `docs/sim/data/g1slow_plants/R_0_22000.txt` plus the `RXPROF` lines of `L.txt`. `scripts/mkrows_nh.py <rows.json> C0,C6` writes the rows, `scripts/nh.py <exe> <rows.json> <out.json> 11` runs them (11 workers, about 1.5 min per candidate), `scripts/ana.py C0,C6 diff` compares. Single firing: `scripts/one.sh <tag> <bracket> <profile> <gains> VAR=val ...`. The full-power ceiling rows used profile 900 of `data/logtune2/gains/Lq4.txt` with `RX_MAX_H=80`. The per-row results of all seven candidates are in `data/nocthot/results/matrix_rows.csv`.
