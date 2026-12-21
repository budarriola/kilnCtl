# G4DRIFT: guard 4 false trips on a slow tubed kiln (phase 1, measure and recommend; 2026-12-21)

Production behaviour is unchanged. The candidates live behind `#ifdef KILN_G4DRIFT_PROTO` in `thermal_guard.c` (defined only for the `sim_tube_study` and `sim_cooldown_g4` host executables in `build_host_tests.ps1`; no target or default host build defines it) and are selected at run time by env `KILN_G4_PROTO` (bit 1 = tail rule above the band at any temperature, 2 = drift period doubled while above and off, 4 = below-band "climbing at the rail" exemption, 8 = catch-up grace). `KILN_G4_BELOW_RISE` (default 6 C per window) sets bit 4's rise. Harness additions: `KILN_G4_DUMP=t0,t1` (60 s rows per zone: setpoint, raw reading, compensated reading, element E, sensor node S, duty, guard 4 clock), `KILN_G4_ONLY=1` (guard 3 and 8 masked), `KILN_G4_NOPICO=1` (Pico trips not recorded, so guard 4's own delay shows), `KILN_G4_BRTF6=1` (BRTF6 row in `KILN_TUBE_PART=ownerreal`), and a port of the weak release into `sim_firing_eval` (`KILN_SFE_WZR=1`, default off).

## 1. Reproduced rows (origin/dev 1c38361b9)

Row 1, sim row B (first response 301/274/291 s: `KILN_TUBE_ZOD=40,40,40 KILN_TUBE_ZWIRE=5,5,5`, CT on, tau(T) config): "hold 90 C 2 h full rate" and "hold 120 C 2 h full rate" each give three guard 4 trips ("heat off but temperature is not falling", fell -19.8 / -11.8 / -3.7 C, needs 1.0 C). The 150 C/h ramp does not trip in the tau(T) config (it does with tau 0).

Timeline, hold 90 C, 60 s means (C; duty 0 on every zone from t = 1140 s; bottom zone z0, top z2):

| t (s) | sp | z0 raw / cmp / E / S / duty | z2 raw / cmp / E / duty |
|---|---|---|---|
| 1020 | 90 | 88.6 / 97.3 / 169.1 / 161.1 / 0.20 | 78.9 / 86.3 / 136.5 / 0.11 |
| 1140 | 90 | 104.7 / 112.4 / 150.2 / 150.3 / 0 | 91.8 / 97.9 / 125.0 / 0 |
| 1320 | 90 | 122.4 / 127.4 / 147.9 / 148.3 / 0 | 105.2 / 108.9 / 123.5 / 0 |
| 1560 | 90 | 135.7 / 138.2 / 146.0 / 146.4 / 0 | 114.8 / 116.6 / 122.3 / 0 |
| 1920 | 90 | 143.0 / 143.6 / 143.2 / 143.6 / 0 | 120.1 / 120.5 / 120.5 / 0 |
| 2220 | 90 | 143.9 / 143.8 / 141.0 / 141.4 / 0 | 120.8 / 120.8 / 119.0 / 0 |
| 2460 | 90 | 143.2 / 142.9 / 139.2 / 139.6 / 0 | 120.4 / 120.3 / 117.8 / 0 |

Cause: a true overshoot of the full-rate climb (element 169 C, 79 C above the 90 C setpoint when the heat cut), all zones at duty 0 (no neighbour heating), the reading is far below the stored heat and catches up to it (bottom reading peaks 143.9 C at 2200 s, 54 C over setpoint). The reading rises for 700 to 1100 s after the cut while the element is already falling. Guard 4's window demands a fall of 1.0 C within 600 s, which a catching-up tube cannot show. The reading is truly above the band; the zone is cooling; the guard's test is the artefact (no guard 3 or lead effect: the compensated reading follows the raw one).

Row 2, slow owner_real BRTF6 (`KILN_TUBE_PART=ownerreal KILN_OWNERREAL_VARIANTS=2 KILN_SFE_WZR=1 KILN_G4_BRTF6=1`): guard 4 "drifted >46C from setpoint for 600s after settling", zone 0, t = 19032 s (5.29 h), reproduced exactly. Zone 0 (weakest, duty 1.00 throughout) climbs 1.96 C/min at full power (raw 974.5 at 17040 s to 1063 at 19800 s); the plan is 316 C/h = 5.3 C/min. The ramp lock held the schedule to the laggard (setpoint rises 2 C/min) until the stretch cap released it at about 18200 s, the setpoint then jumps to the plan (1048 at 18240, 1069 at 18480 s) and the gap passes the released band of 46 C at 18420 s (raw 1022 against 1069). Not a fault and not an overshoot: a healthy zone at the rail that cannot follow a ramp the release let run away. Guard 4 is the only guard that sees it (guard 1 sees a rising zone).

Row 3, heat cut above the switch point (`sim_cooldown_g4 KILN_CD_PART=catchup`, no model, owner_real, l437, l300): 49 of 72 rows trip "not falling" 600 to 1020 s after the cut (cuts at 170 and 220 C; also 60 C with a model). Same mechanism as row 1: the reading rises 15 to 21 C after a full-power cut for 8 to 14 minutes.

## 2. Candidates

| id | change | row 1 (tau(T), hold 90/120) | row 2 BRTF6 | row 3 catch-up trips (of 72) |
|---|---|---|---|---|
| 0 | dev | 3 trips each | 1 trip 5.29 h | 49 |
| 1 | tail rule (two rising windows trip, the second at least half the first; flat passes) used above the band at every temperature | 0 | 1 | 0 |
| 2 | drift period 1200 s while above and heat off | 3 (unchanged), hold rows | 1 | worse (new trips) |
| 4 | below the band at duty >= 0.5: window passes if the 60 s mean rose >= 6 C in 600 s | 3 | 0 | 49 |
| 8 | catch-up grace: first rising window passes, the next flat or falling window passes once, a second rise >= half the first or a second non-falling window trips | 0 | 1 | 38 |
| 8+4 | both | 0 | 0 | 38 |

Tube tau 0 (uncompensated) keeps one trip each in the 150 C/h ramp and pause rows under 1 and 8 (not the owner's setting).

## 3. Cost on the true-fault rows (guard 4 alone: guard 3/8 masked, Pico not recorded; delay s after injection / true field C at the trip)

Default rate, tube tau 60, weld at 13 / 600 C during a firing: dev 1184 / 219, 900 / 718. Candidate 1 and 8: 1784 / 301, 1500 / 783 (+600 s, +65 to +80 C at 600 C). Weld at 1250 C: guard 5 at 865 s, unchanged. Weld at the start of a programmed cool from 600 C (full / half): 734 / 755 s at 707 / 639 C on dev, 1334 / 1355 s at 769 / 661 C with 1 and 8; from 1250 C full weld 703 s / 1295 C on dev, guard 5 at 825 s / 1301 C with 1 (candidate 1 half weld: guard 8 at 4024 s / 1165 C, i.e. not caught by guard 4 within hours; candidate 8: 833 s unchanged). Real rate (`KILN_TUBE_CTOT=66000`): weld 600 C in firing 5490 (bare) / 6543 (tube) s to 6090 / 7143 s (+600 s, +21 / +20 C); weld at cool start from 1250 C full 734 s to 1334 s at 1273 to 1283 C; half weld at 1250 C not detected by guard 4 on dev nor with any candidate (CT or guard 3 catches it at 89 s). Cool-down weld table (`sim_cooldown_g4`, owner_real, target 150 C): 700 s / 220 C to 1300 s / 266 C with 1, unchanged with 8 (700 / 188); targets 100 / 60 / 25 C unchanged. Thermocouple pulled / shorted (600 s class) and dead element / K4 open: identical in every candidate (those are the below-band or guard 1 paths). Partial weld hidden in a cool from 1250 C (analytic, w 0.5 / 0.3 / 0.1): dev 0.22 / 3.40 / 10.26 h; candidate 8 identical; candidate 1 never trips (loses the cooling-exemption's partial-weld net above the switch point); candidate 2 doubles them. Guard 3, CT, guard 5, guard 8 and the Pico S1 to S3 are untouched; these rows are the last net only where guard 3 has no CT and the Pico has not tripped (the Pico S2/S3 took the 600 C weld at 969 s / 726 C in the full-guard run).

Over-fire and under-fire in cone units: not measured. No firing in these rows completes with a different outcome: candidates only change when guard 4 aborts, and the three false-trip rows that aborted now complete (row 2 completed in count mode in both). A false abort at 5.29 h means no cone at all.

## 4. Recommendation

Ship 8 + 4 (both are inside existing state fields: cool_* window sums and cool_rise_prev_c; no new bytes; no stored current):
- 8 fixes the tube catch-up trips (row 1 in the tau(T) setting) without touching partial-weld detection; it adds 600 s to guard 4's own delay for a full weld whose reading is rising (the second rising window), +65 to +80 C at 600 C, and nothing where guard 3 or the Pico trips first. State the +600 s in SAFETY_CASE.
- 4 fixes row 2 and costs nothing measured: dead element, K4 open and pulled thermocouple rows are unchanged because those zones are not climbing. Open: a half-power zone at the rail that still climbs 0.6 C/min passes guard 4's below-band clock (guard 1 judges it); and the better fix for row 2 is likely in the release (the stretch cap letting the setpoint run away from a laggard at the rail).
- Not recommended: 2 (does not fix the hold rows, adds trips), 1 (removes partial-weld detection above the switch point).
Residual: row 3 still trips 38 of 72 (cuts above the switch point whose first post-cut window is flat); closing it needs candidate 1's flat-window pass, so partial-weld detection there would be the price. Not run: row 1 in the real-rate row C (guard 3 package says it passes), under-fire cone numbers, a target (ESP) build, host tests of the candidate (it is ifdef-only).

## 5. Reproduce
Build `build_host_tests.ps1 -Only '^sim_(tube_study|cooldown_g4)'` (set `KILN_TUBE_PART=ownerfit` so the build's own run is short). From `build/`: row 1 `KILN_G4_PROTO=8 KILN_TUBE_CT=1 KILN_TUBE_CTDECAY=10 KILN_TUBE_ZOD=40,40,40 KILN_TUBE_ZWIRE=5,5,5 KILN_TUBE_AT_RAW=1 KILN_TUBE_SCHED_CAP=60 KILN_TUBE_PART=fr KILN_TUBE_CFG=1,3 KILN_G4_DUMP=1000,2500`; row 2 as in section 1 (`KILN_G4_DUMP=17000,19800`); row 3 `KILN_CD_PART=catchup` on `sim_cooldown_g4`; fault rows `KILN_G4_ONLY=1 KILN_G4_NOPICO=1 KILN_TUBE_PART=faults KILN_TUBE_CFG=0,2` (add `KILN_TUBE_CTOT=66000` for real rate). Raw output: C:\wt\g4drift_out (not committed).

## 6. Phase 1b (coordinator rulings; candidates 4b and 9)

Candidates 1 and 2 are rejected. Env bits: 16 = candidate 4b, 32 = candidate 9 (`KILN_G4_DECEL` fraction, default 0.6; `KILN_G4_GRACE` windows, default 3).

**4b** (below the band: the drift clock restarts when the window's average duty fraction duty/rail is at least `THERMAL_GUARD_G1_RELIEF_DUTY_MIN` 0.6 AND the 60 s-mean rise is at least `THERMAL_GUARD_G1_RELIEF_RATE_C_PER_MIN` 0.2 C/min x 600 s = 2 C; the duty sum reuses `cool_need_c`, 0 new bytes). Against candidate 4 (6 C per window, duty >= 0.5), stock preset default rate, tube tau 60, guard 4 alone:

| row | dev | 4 | 4b |
|---|---|---|---|
| row 2 BRTF6 slow owner_real | trip 5.29 h | 0 | 0 |
| dead element 600 C, K4 open 600 C | G1 977 / 901 s | identical | identical |
| TC pulled out 600 C / 1000 C | G4 637 / 625 s | identical | identical |
| TC shorted at head 600 C / 1000 C | G4 600 s, 679 / 1054 C | identical | G8 1800 s at 805 C / G1 882 s at 1074 C (later, hotter) |
| half-power zone, frozen readings (Part 2b4, 2b8) | | identical | identical |
| row 1 (tau(T)), row 3 | 3 trips each / 49 | unchanged | unchanged |

4b FAILS the "must still trip" requirement for a shorted-head thermocouple: its reading creeps up at duty 1.0 and satisfies the existing relief criterion, so guard 4 waits for guard 8 / guard 1 (+282 to +1200 s, +40 to +125 C true). Candidate 4 has no such cost on these rows. The existing constants therefore do not suffice for guard 4's below-band clock; a rise floor that separates a shorted head (small, slow creep) from a slow healthy zone is needed, which is what the 6 C per 600 s (0.6 C/min) is. Permanent false-low step (tcdrop part): not run.

**9** (deceleration test above the band, heat off, no model rule: a window with a rise of at least 1 C passes only if the 60 s mean around the window middle shows second-half rise <= f x first-half rise, first-half rise > 0; the first non-rising window after a grace window passes once; at most 3 grace windows, then the dev fall test; the middle sum reuses `cool_start_c`, the count reuses `cool_rise_prev_c`: 0 bytes if those slots are reused, 4 bytes per zone for a separate mid-sum field).

| f | row 1 tau(T) hold 90/120 | row 3 trips of 72 | full weld 600 C in a firing, default | cool-start weld 600 C full |
|---|---|---|---|---|
| dev | 3 / 3 | 49 | 900 s / 718 C | 734 s / 707 C |
| 0.6 | 0 | 38 | 2700 s / 899 C | 2534 s / 879 C |
| 0.5 | 0 | 38 | 2700 s / 899 C | 2534 s / 879 C |
| 0.35 | 0 | 38 | 900 s / 718 C | 734 s / 707 C |
| 0.2 | hold 90 trips x1 | 38 | 900 s / 718 C | 734 s / 707 C |
| candidate 8 | 0 | 38 | 1500 s / 783 C | 1334 s / 769 C |

At f = 0.35 and 3 grace windows, side by side (delay s / true C at trip; dev, 8, 9):

| preset, row | dev | 8 | 9 (0.35) |
|---|---|---|---|
| stock default: weld 13 C / 600 C in firing | 1184/219, 900/718 | 1784/301, 1500/783 | same as dev |
| stock default: cool-start 600 C w 1.0 / 0.5 | 734/707, 755/639 | 1334/769, 1355/661 | 734/707, 2555/699 |
| stock default: cool-start 1250 C w 1.0 | G4 703/1295 | G5 825/1301 | G5 825/1301 |
| stock CTOT=66000 (bare / tube): weld 600 C | 5490/816, 6543/853 | 6090/837, 7143/873 | 7290/878, 8343/913 |
| stock CTOT=66000: cool-start 600 C w 1.0 | 688/650, 744/653 | 1288/674, 1344/676 | 2488/718, 2544/720 |
| stock CTOT=66000: cool-start 1250 C w 1.0 | 720/1273 | 1320/1283 | G5 2446/1300 |
| owner_real nominal (no CTOT, tube): weld 600 C | 2414/737 | 3014/767 | 4214/826 |
| owner_real nominal: cool-start 600 C w 1.0 / 0.5 | 748/654, 764/619 | 1348/684, 1364/630 | 2548/739, 2564/647 |
| owner_real nominal: cool-start 1250 C w 1.0 | 736/1272 | 1336/1283 | 2536/1299 |
| owner_real slow: cool-start 600 C w 1.0 / 0.5 | 752/644, 770/612 | 1352/670, 1370/618 | 2552/714, 2570/627 |
| owner_real slow: cool-start 1250 C w 1.0 | 765/1255 | 1965/1253 | 2565/1249 |
| all presets: partial weld analytic w 0.5 / 0.3 / 0.1 | 0.22 / 3.40 / 10.26 h | identical | identical |

Finding: a weld near the end of a heat-off cool also decelerates (the reading approaches the weld's equilibrium and the setpoint is falling), so the deceleration test passes the weld for up to 3 windows in the cool-start, owner_real and CTOT rows: delay +1800 s, true temperature up to +100 C, the opposite of the intent, and worse than candidate 8 (+600 s) there; only the stock default firing rows keep dev's delay at f = 0.35. The catch-up rows still leave 38 of 72 (the flat first window after a cut above the switch point is not a rising window). The coordinator's premise that a weld holds its slope is not true in these rows. Reading noise (0.3 C default; 0.6 and 1.0 C, one run each, the stock fault rows): 9 passed no extra weld and tripped no healthy row beyond the delays above; counts of the 72 catch-up rows are noise-independent (the sim reading noise is the plant's deterministic one; no random seeds exist, so "several seeds" were the noise amplitudes). Not run: 8/9 on the bare owner_real rows without tube, owner_real with CTOT=66000 (3x bracket), the permanent false-low step, a seeded noise statistics run.

**Recommendation (revised).** Candidate 4 (not 4b) for row 2. Row 1/3: neither 8 nor 9 is good enough: 8 costs +600 s on every full weld and 9 up to +1800 s; if a catch-up fix is wanted, restrict it to the cases where guard 4's delay is not the last net (CT live and healthy) or accept 8's +600 s. 9 needs 0 to 4 bytes per zone.

## Phase 2: candidate 4c (landed as g4below)

Rule: guard 4's below-band drift clock restarts when, over one drift period, the commanded duty was at or above 0.85 of the duty rail (`THERMAL_GUARD_G12_AT_RAIL_FRAC`) on every tick, the relay was never held off, and the 60 s end mean of the reading rose at least 6 C (`G4_BELOW_RISE_C`). Any tick below the rail restarts the period sums. The `cool_*` sums are reused; the rule adds state of its own, about 14 B per zone (listed in SAFETY_CASE; the first draft's "no new state" was wrong).

Pre-build measurement (stock preset, tube tau 60, the prototype with the every-tick 0.85 test):
- Row 2 (BRTF6, slow owner_real): dev 1 guard 4 trip at 5.29 h, 4c 0 trips (finished at 6.95 h). Fourth review: this row finishes only at the pinned gains; at 6 of 9 gain cells around them a guard 1 false trip ("rose only -2.77C in 10.0min", 5.6 to 10.3 h) remains, hidden on dev behind its guard 4 trip (KNOWN_ISSUES).
- Fault tables (cfg 2, TC shorted at head 600 and 1000 C, TC pulled, dead element, K4 open, frozen, half power): identical to dev. Same for CTOT=66000 (cfg 0 and 2) and owner_real slow.
- Permanent false-low reading step (-50 C) and the other `tcdrop perm` rows: the first draft claimed identical to dev. WRONG: the harness paired each reading with the duty computed from the previous reading (the firmware pairs it with the duty computed from the same reading), so the guard's first out-of-band tick saw the pre-fault duty. In the firmware's order, a -200 C step on the J7 zone tripped guard 1 at 819 s (dev: guard 4 at 615 s) and on a one-zone kiln only the Pico at 784 s (dev: guard 4 at 601 s). The final rule adds a fall latch (the reading at the tick the zone leaves the band is more than 5 C under its 20 s average: no relief for that excursion) and needs the zone at its rail on the tick before; with both, the two rows trip guard 4 at 615 s and 601 s as on dev (default-run pins). Accepted: a reading that drifts low gradually is not separable from a weak zone.

Why 6 C per period: a shorted-head thermocouple reads a creeping junction value, which has to keep failing guard 4 at the same time as before; 6 C per 600 s (0.6 C/min) is far above that creep and far below a healthy zone at the rail climbing slower than planned (1.96 C/min in row 2).

Open: row 1 (heat-cut catch-up of a slow tubed kiln) and row 3 (heat cut above the switch point, 49 of 72 catch-up rows trip on dev) are not touched by this rule.

Second review (g4below): the fall test also runs on every below-band tick and latches no relief for the rest of the excursion (H1; step-time sweep over two periods, 0 escapes). The change adds 8 B of state per zone (an earlier note said none). Weaktop pin note: the slow BRTF6 dead element in a non-candidate zone is caught by guard 1 at +317 s with the relief forced off and at +170 s with it on; window timing, not faster detection (dev's count-mode guard 4 trip at 19047 s clears the zone's guard state and shifts guard 1's 900 s window).

## Phase 3a: third review of g4below (LOW-noise, MED-3, M2; 2026-12-21)

Fall test persistence (LOW-noise). The per-tick fall test of the second review lost relief on healthy climbs under ripple and noise. It now needs the reading more than 5 C under its 20 s average on 3 consecutive finite ticks (`G4_BELOW_FELL_TICKS`), at the exit tick and during the excursion alike; while a fall is only a candidate (fewer than 3 ticks) the average is held, so a step cannot pull it down before the count completes (matters at 10 s ticks, not at the executor's 1 s). A fall that is confirmed at most two ticks after a period boundary that granted relief revokes that grant (`g4b_since`): the step began no later than the boundary, so the period is judged as it would have been there (without this, a step landing in the last two ticks of a period escaped for one more period: 76 of 30000 runs). Sweep harness `test_g4below_persistence` in `test_thermal_guard.c` (1 s ticks, guard 4 alone, setpoint 60 C above the true reading, which climbs from 200 C; reading = true + ripple + gaussian noise; seeds 1..100: `KILN_G4_SWEEP_SEEDS=100 KILN_G4_SWEEP_STRIDE=1 KILN_G4_SWEEP_VERBOSE=1`; the default test run uses 20 seeds and stride 7 plus every step time in the last ticks of a period).

(a) Healthy climbs at 1, 2 and 4 C/min, 1.0 C noise, sine and sawtooth ripple of 4 and 5 C PEAK TO PEAK at 60 and 75 s, 100 seeds each (2400 runs of 2 h): persistence 3: 3 runs lose relief, all in one cell (5 C sawtooth, 75 s, 1 C/min: 3 of 100); persistence 2: 76 of 2400 (cells: sawtooth 5 C 60 s 1 C/min 18, 2 C/min 3; sawtooth 4 C 75 s 1 C/min 3; sawtooth 5 C 75 s 1 C/min 38, 2 C/min 14); fall test off: 0. So the losses are the sawtooth edge, which is itself a 5 C false-low step. With the ripple read as amplitude (peak to peak 8 and 10 C) nearly every run loses relief at any persistence; that is not a healthy zone's ripple (the reviewer's autotune gains give 3 to 5 C). Not 0 of 100 in the worst cell: reported, not pushed further (ruling: 3 ticks, then 2, then ask).

(b) False-low steps of 10, 15, 20, 60 and 200 C, climb 0.5, 1, 2, 4 and 8 C/min, every step time 1..1200 s (two periods), 30000 runs: persistence 3 with the revoke: 0 escapes (each trips by the end of its period plus at most the 2 ticks the fall needs to be confirmed). Without the revoke 76 escapes (steps at 599, 600, 1199, 1200 s, tripping one period late); persistence 2 without the revoke 38. Largest single persistent false-low step that keeps relief: 5.25 C at 1 C/min, 5.75 at 2, 6.5 at 4, 8.0 at 8 (about 5 C plus the average's lag behind the climb; at 0.5 C/min no relief is ever granted, the climb is under 6 C per period). Pins: a persistent 6 C step ends the relief and a 4 C step does not (a fall threshold of 7 C is caught), one and two consecutive 8 C dips keep it, three end it.

MED-3 (accepted by the coordinator, SAFETY_CASE): ramp-shaped false-low falls (at 2 C/min a 10 C fall over 30 s or longer: 172 of 172 onsets; 30 C over 30 min: all; at 8 C/min 200 C over 30 min: all) and a staircase of 4.9 C every 300 s (59 C in an hour) are not seen by the fall test and keep the relief. Reasoning: relief applies only while the zone is at its rail, so a false-low reading cannot add heat during the excursion; the harm is the offset left when the zone is back in band, the same undetected case as slow thermocouple drift in band. No cap on relieved periods.

M2 (owed from the previous round): `KILN_TUBE_PART=wtop KILN_WT_SECTIONS=8`, slow owner_real kiln with its weak zone, own autotune gains, ramp assist and the weak-zone release (WP-WZ) on, profile 100 C/h to 600 C then a step segment (1000 C/h) to a 1222 C peak, hold 0, cone 6, `g4_no_relief` fed (production) and not fed:

| g4_no_relief | cone offset S bottom / mid / top | peak S (C) | end of hold (h) | dwell lock, gate wait (h) | guard 4 trips | all trips |
|---|---|---|---|---|---|---|
| fed | +1.43 / +1.55 / +0.87 | 1224 / 1226 / 1219 | 11.52 | 0.08, 0.69 | 0 | 0 |
| not fed | +1.43 / +1.55 / +0.87 | 1224 / 1226 / 1219 | 11.52 | 0.08, 0.69 | 0 | 0 |

The rows are identical and no guard trips: the rule did not change the outcome here (while the arrival gate waits, 0.69 h, the input is false by its own definition, and the dwell lock lasted only 0.08 h). The leads end the hold 0.9 to 1.6 cone over (S offsets, positive = hotter than the cone), the step-peak over-fire the owner accepted with a warning (2026-12-17); the wait itself is the gate wait of 0.69 h at the peak. Not measured: a profile on which the dwell lock holds long enough for the rule to act.

## Phase 3b: third review of g4ct (HIGH-1, MED-1, MED-2; 2026-12-21)

HIGH-1. The below-band measured-current rule (M3) read `ct_veto`, which the executor drops after 30 s of relay-on time without current, so a dead element with a live sensor got relief about 30 s into the excursion (reviewer's probe: no trip in 3600 s, dev 600 s). It now reads the run-level proof `ct_live_run` (new executor bit `g4_seen_mask`: on-current seen with the relay on this run, cleared at run start): for a period, relief needs current at or above the absolute threshold on at least one tick of that period. Tests drive the real latch (veto dropped at 30 s) and, in `test_profile_executor_prestart.c`, the real `guard3_fill_input()` plus the real guard: dead element with a live sensor trips at 600 s, a healthy element with a live sensor and a zone without a sensor keep the relief (no trip in 3600 s).

MED-1. Current left over at the heat cut: a tick of the above-band window younger than `GUARD3_CT_WAIT_S` (30 s) neither counts as showing current nor clears the proof. Tested at 1 s and 10 s ticks with 3 s and 10 s leftovers (live class trips at 1800 s as for a clean cut, not 600 s) and with current persisting 40 s (a real weld: no grace, trip within 600 s).

MED-2. The two-window class needs `ct_live_stretch`, the sensor read on-current during the most recent relay-on stretch: executor bits `g4_stretch_mask` (set by current at or above the threshold with the relay on, cleared by the first relay-on tick of each stretch, untouched while off) and `g4_prevon_mask`. A sensor that died while the relay was off and then meets a shorted relay reads its last stretch (no current) and gets one window of grace, not two. Cost: 3 bytes in `s_exec` (three masks, one bit per zone), 2 bools in `thermal_guard_input_t`, about 14 bytes per zone of guard state across both commits. Executor test: 40 s of relay-on time without current drops `ct_veto` but keeps both bits; 30 minutes of relay off changes neither; a new stretch with a dead sensor clears the stretch bit.

Known limit pinned by a test: with no sensor, strictly alternating rising and flat windows above the band never trip (a rise passes, the flat window after it passes once).

Budgets (target build of this tree, `build_kilnfw`): `.dram0.data` 24866 B (limit 25000, unchanged), `.dram0.bss` 63600 B (ceiling 65700), executor task stack path 3440 B (ceiling 3440, unchanged; honest free 2508 B), `check_e3q_shift_bounds -Base origin/dev` pass. Negative tests (`tools/negtest.ps1`, all caught): M3 ignoring the no-current period, M3 judged by `ct_veto`, settle time removed, first-tick leftover clearing the proof, two-window class judged by the run-level proof, fall persistence 1, 2 and 4 ticks, fall threshold 7 C, the late-fall revoke removed, last-stretch bit not cleared by a new stretch, run-level proof from the 30 s latch, last-stretch bit never set, `g4_no_relief` with `||`.
