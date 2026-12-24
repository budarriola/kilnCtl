# capg4: the cap path and the guard 4 abort on a slow tubed kiln (2026-12-23)

Measurement study. No firmware behaviour changed; the harness (`firmware/KilnFW/App/test/sim_realexec.c`) got default-off study switches, listed in REALEXEC_HARNESS.md. Base: commit 3da7df8a2 (dev 21f9791be plus the c10weak study). Real-executor harness, sim only: no target build, no bench, no real kiln. Prototype patch `docs/sim/data/capg4_proto.patch.txt` (combined with the c10weak prototype, applies to a clean tree at 3da7df8a2; never commit it applied). Data and scripts: `docs/sim/data/capg4_*`.

The row is "brtf6slow" with `RX_MAX_RAMP=400`: a 316 C/h cone 6 schedule on the slow tubed plant. The plant climbs about 50 C/h near 1150 C at full power; the owner's kiln has a 300 C/h max ramp, which the start gate would refuse for this plan, so the row only exists for a user who typed a larger max ramp. At dev (10 C) the row finishes at 10.043 h at cone -0.40 / -0.47 / -0.37, which is already outside the +/-0.35 band: the schedule is far over what the plant can follow, so "finishes" here means "finishes short".

## 1. Reproduction

- Self-check row (unpatched build): 10.043 h, -0.40 / -0.47 / -0.37, no trip. The c10weak prototype build with no switch gives the same line.
- `C10W_BO=7`: first release at 17199 s (4.777 h), reason 3, E -16.689, S +19.774, then guard 4 at t=28163 s (7.823 h), cones -2.13 / -1.96 / -2.18. Reproduced exactly. `C10W_BO=4`: guard 4 at 29664 s, 8.240 h. Reproduced.
- A finer sweep of the back-off (`capg4_bo_sweep.csv`, 22 values from 3 to 15 C): aborts at 3, 3.5, 4, 4.5, 5.5, 7, 7.5 C (7 of 22, all guard 4); finishes at 5, 6, 6.5, 8, 8.5, 9, 9.5, 10 and everything from 10.5 to 15 C. The outcome is not monotonic in the constant (5 finishes, 5.5 aborts). 10 C sits in a run of finishing values (8 to 15 C), 2.5 C above the nearest abort value.

## 2. Mechanism

Traces: `capg4_trace_bo10.csv` / `capg4_trace_bo7.csv` (every 60 s, 13200 to 28200 s), `capg4_g4dbg_bo7.txt` / `capg4_g4dbg_bo10.txt` (guard 4 state per zone), `capg4_g4dbg_ctot1.1.txt` (the dev abort, section 3).

**The cap path is taken at every back-off value, not only at 7 and 4 C.** The 10 C, 7 C, 6 C, 5 C and 4 C runs have an identical first release: 17199 s, seg 0, reason 3 (WZR_CAP), zone mask 1 (bottom), E -16.689, S +19.774. The arithmetic: the schedule was held for the laggard 16629 s of the first 17199 s; the stretch budget `cap_s` is the plan's planned lower bound (16628 s) times the stretch percent (100), and `held_s >= cap_s` is the whole test in `wzr_decide`. So the bottom zone is released the moment the hold-back has spent the whole budget, 1 s over, 4.777 h in, at 1000 C, with the bottom 28 C behind. This is a property of the row (the plant needs more than twice the plan time), the back-off size has no part in it. The first difference between the 10 C and 7 C traces is at 22060 s, the size of the lead back-off offset on the middle zone (-9.7 vs -12.7 at 22600 s); everything before is bit-identical. After 22060 s the two runs are different firings.

**Why 7 C aborts and 10 C does not.** The tripping zone is the top zone (zone 2), alone: zones 0 and 1 are latched as abort copies of its trip (`zone latch (abort copy)`, whole firing aborted per policy). Not all three zones drifted: at the trip the bottom and middle errors were 24 and 32 C and the clock of zone 1 was 24 s. Sequence at 7 C, from `capg4_g4dbg_bo7.txt`:

1. The top zone is a lead held back by the back-off: its own setpoint is the lowest laggard reading plus 7 C, 34 C under the shared target at 27120 s, its relay is off for stretches (CT 0 A) and its reading sags.
2. At about 27560 s the held-back offset has been released upward (3 C/min, `WZR_LEAD_RELEASE_C_PER_S`) to 13 C and the top zone's reading falls 13.3 C in 60 s (1118.9 to 1105.6 C, relay off). Its own setpoint (shared 1158.1 plus the remaining offset) gives an error of 42 C. Guard 4's band for it is 30 C (25 C plus the lock widening; the executor's actual is 0.3 C above the raw reading, so 30.3 C). The zone leaves the band on that tick.
3. Guard 4's below-band relief is decided on the tick the zone leaves the band. Its conditions, as the trace shows them for the top zone: at the rail on the tick before (yes, duty 1.00, `prev_rail` 1); current proven live and seen (yes, 14 A on the sensor, absolute threshold only); climbing at least 6 C per 600 s (yes, about 8 C: 1118.9 at 27540 s to 1127.3 at 28160 s); not in a dwell lag (yes); **entered-band rule: failed**. The reading was more than 5 C under its 20 s mean for three ticks at the exit (`G4_BELOW_FELL_C`, `G4_BELOW_FELL_TICKS`), so relief was refused for the whole excursion (`relief 0`, `cool_el 0` for 600 s). The fall was caused by the executor's own back-off hold, not by the element.
4. The zone sat at the rail, duty 1.00, current 14 A, climbing 0.8 C/min, while its own setpoint stayed 31 to 36 C above it. The error was 30.8 C at the end of the 600 s window; the reading was gaining about 0.1 C per 10 s, so it would have entered the band about 40 s later. The clock (`at_setpoint_elapsed_s`) reached 600 s and the firing was aborted.

So guard 4 does not trip "every zone although all are at the rail": one zone trips, at the rail and climbing, by under 1 C of band, because a refusal built to catch a falling (failed) reading was triggered by the executor's own back-off cooling of that zone.

At 10 C the same events happen in different places: the largest guard 4 clock that ran without relief was 2 / 148 / 124 s (bottom / middle / top) over the whole firing, nowhere near 600. The bottom zone's clock reaches 599 s in every run, which is not a near miss: it is the below-band relief working (period boundary reset one tick before the trip check); `RX_G4PEAK` therefore also reports the clock counted only while relief is not running (`u` figures).

The cause is not the back-off value. A held-back lead that is released at 3 C/min returns to a shared target that, in a row like this, has run ahead of what the lead can follow (0.8 C/min at full power at 1150 C), and a reading fall during the hold-back disables the only guard 4 relief that could cover the gap. Which minute the fall lands in is set by the dynamics, which is why 1 C of back-off flips the row.

## 3. Is dev fragile at 10 C: yes

Perturbation set on brtf6slow, dev firmware (`capg4_pert_dev.csv`; `RX_G4PEAK` and `RX_PHASE` in every row). 44 rows, of which `ramp350..500` are four copies of the base (the ramp ceiling has no effect above the plan's 316 C/h; `ramp300` is refused by the start gate and is not counted), so 40 distinct perturbations. All 40 take the cap path as their first release (release reason 3, `RX_PHASE` WZRCOMMIT).

| outcome at 10 C dev | rows |
|---|---|
| finishes, all zones inside +/-0.35 | 0 (the base row itself is outside: -0.40 / -0.47 / -0.37) |
| finishes, out of band | 34 |
| aborted by guard 4 | 6 |
| other fault, capped, refused | 0 |

Aborted rows (guard 4 on the zone named, whole firing aborted; cones bottom / middle / top):

| perturbation | abort second | cones |
|---|---|---|
| thermal mass x1.1 (top zone) | 34525 | -0.94 / -1.00 / -1.06 |
| top weak element 0.7 of power on the bottom zone | 30653 | -5.43 / -2.38 / -2.65 |
| weak 0.7 on the middle zone | 36460 | -1.72 / -1.94 / -1.46 |
| weak 0.7 on the top zone | 39524 | -0.85 / -0.83 / -4.24 |
| weak 0.8 on the bottom zone | 30074 | -3.68 / -2.39 / -2.80 |
| weak 0.8 on the top zone | 36874 | -2.46 / -1.90 / -2.68 |

Finishing rows: thermal mass x0.8, 0.9, 0.95, 1.05, 1.2, 1.5; weak 0.95 (three zones), 0.9 (three), 0.8 on the middle; the nine gain cells; ten noise seeds; start 20 and 40 C; the nominal plant (6.059 h, -1.21 / -0.45 / -0.46) and the fast plant (`RX_VARIANT=1`, 6.064 h, -1.24 / -0.47 / -0.47; both take the cap path as well, so the cap path alone is not what makes a row abort). The only pure-kiln abort is the thermal mass +10% row (1.05 and 1.2 finish); the five others are a deliberately weakened element on a plant that was already unable to follow.

Closest approach among the 38 finishing rows (largest guard 4 clock without relief): 457 s (start 20 C), 428 (kp 0.025 Ti 900), 416 (weak 0.95 bottom), 408 (start 40 C), 387, 387, 364, 349; 8 rows at 300 s or more, none at 500. In about one finishing row in five (8 of 38) the clock without relief passes half of the 600 s a trip needs.

The same mechanism trips the dev abort at thermal mass x1.1 (`capg4_g4dbg_ctot1.1.txt`): the top zone, a held-back lead, sags 13.6 C at 33940 s (1157.9 to 1144.3), no relief, error 33 to 35 C for 600 s, ending 30.7 C at the trip (34525 s).

Nominal 48-row matrix on dev (`capg4_matrix_dev.csv`, identical to `c10weak_baseline.csv` in every column compared): 16 rows have no release at all, 24 end by an equal miss, 7 by the lead cap (reason 2); exactly one row takes the cap path: slow x1.5 FSCG1 (release at 39416 s, reason 3, E -3.058, S +4.493; held 27969 s against `cap_s` 27968 s), then the lead cap ends it (reason 2, E +0.300) at 12.800 h, finished, cones -0.14 / +0.31 / -0.32, no trip. List: `capg4_matrix_dev_releases.txt`. So in the matrix as it stands the cap path is rare (1 of 48) and benign; it becomes the whole story only on a schedule far over the plant, which the start gate normally prevents.

## 4. Candidates

All measured in scratch builds (`CAPG4_MODE` bit mask; the patch is `capg4_proto.patch.txt`). Perturbation set = the 44 rows of section 3; back-off sweep = the 22 values of section 1; matrix = 48 rows (`RX_MAX_RAMP=1000`); fault rows = `g1slow_faults.sh` rows (dead, k4, frozen, detached, weld, weak, tcstep) plus slide, nstuck, pulled, at 600 / 1000 C, plants 0 and 2 (profile 15, 40 rows), and the same faults injected AFTER the release on brtf6slow, bottom and top zone, at 1050 and 1100 C (36 rows; `capg4_relfaults_*.csv`).

| candidate | perturbation aborts | back-off sweep aborts | matrix | fault rows, plan 15 | fault rows after release |
|---|---|---|---|---|---|
| dev | 6 | 7 | 4 outside band, 0 faults | reference | reference |
| a1: after a release the schedule never advances past any unreleased zone's guard 4 limit (actual + 28 C) | 6 aborts and 19 rows never reach the peak in 12 h | not run | not run | not run | not run |
| a2: same, pulling the target back to that limit | 0 aborts, 43 of 44 rows never reach the peak in 12 h | not run | not run | not run | not run |
| b1: relief ignores the fall once a release happened (rise 6 C kept) | 5 | not run | 0 rows change | 0 rows change | 1 row later: top slide 1100 C, +1836 s, true top 1111 to 1129 C |
| b2: b1 and the rise needed is 0 C | 0 | not run | 0 rows change | 2 rows change (50% element no longer aborts, finishes), see below | 5 rows later, up to +10008 s, true temperature up to +80 C |
| b3: b1 and the rise needed is 2 C per 600 s (0.2 C/min) | 0 | 0 | 0 rows change | same 2 rows as b2 | 2 rows later: bottom pulled 1100 C +5053 s (true temperature +0 to +4 C), top slide 1100 C +10008 s (true top 1111 to 1191 C) |
| c: lead back-off released at 1 or 0.5 C/min instead of 3 | 7 or 5, plus 1 never reaching the peak | not run | not run | not run | not run |

- a1 and a2 are rejected: with the schedule held at every unreleased zone's limit the plant paces the firing and it does not arrive in 12 h on 19 to 43 of 44 rows. The stretch budget the cap path exists to bound is exactly what this removes.
- c is rejected: no fewer aborts, new aborts at two gain cells at 1 C/min (kp 0.025 Ti 900, kp 0.03 Ti 600) and a never-arriving row (thermal mass x0.8).
- b1 removes only the thermal-mass abort; the five weak-element aborts need the rise condition relaxed as well (b2, b3).
- b3 (`CAPG4_MODE=18`): `thermal_guard.c`, three lines: after any weak-zone release (`rel_mask != 0`, new input `g4_post_release`) the fall at the exit tick does not refuse relief, and the period rise needed is 2 C instead of 6 C. All other relief conditions stay (at the rail on every tick of the period, current seen on the zone's own sensor against the absolute threshold when the sensor is proven live, not in a dwell wait). No stored normal current is used. Perturbation set: 44 of 44 rows finish, the six dev aborts at thermal mass x1.1 (-0.37 / -0.45 / -0.39, 10.526 h) and weak 0.7 bottom (-2.31 / -0.43 / -0.45, 11.741 h), 0.7 middle (-0.37 / -1.19 / -0.35), 0.7 top (-0.59 / -0.58 / -4.05), 0.8 bottom (-0.69 / -0.47 / -0.36), 0.8 top (-1.27 / -0.69 / -2.23): the weak zone ends where it can reach, the firing completes. Back-off sweep: 22 of 22 finish, -0.37 to -0.48 cone for every value. Matrix: no row changes (cones, hours, trips identical). Plan-15 fault rows: identical to dev except plant 0 with the 50% element (`weak`, 600 and 1000 C): dev aborts at 49381 s and 57678 s (delay 35587 s and 34203 s, guard 4 at the 45 C band, whole firing cones about -10); b3 finishes the firing with the leads at +0.22 / +0.23 and the weak top at -8.71 (it reaches 1080 C against 1215 C). That is the owner's "slow kiln finishes short" outcome, not a regression.
- **Findings against b2 and b3, to report, not to tune away.** After a release the relief now stands down for a zone that is at the rail, showing current and climbing at 0.2 C/min or more. A sliding or pulled reading looks exactly like that: the true temperature is rising and the reading, though low, is rising too. Rows that detect later than dev (`capg4_relfaults_dev.csv` against `_m18.csv`, `_m6.csv`): top zone sliding thermocouple at 1100 C, dev guard 4 at 24025 s (delay 1702 s, true top 1111 C), b3 at 34033 s (delay 11710 s, true top 1191 C, the plan peak is 1187 C); bottom zone pulled thermocouple at 1100 C, dev 28474 s (6085 s), b3 33527 s (11138 s), true peak unchanged. b2 (rise 0) adds three more: bottom slide at 1050 C (dev guard 4 at 37176 s with the bottom at 1248 C; b2 never detects it, firing ends at 10.49 h, bottom 1252 C), bottom noisy-stuck at 1050 C (dev 23072 s at 1114 C, b2 25349 s at 1156 C by guard 1), top noisy-stuck at 1050 C (+489 s, true +3 C). Both are later by more than one guard window (600 s). The existing detection of a sliding or stuck reading by guard 4 is already slow in dev (17664 s and 12270 s for the bottom and top slide at 1050 C) and relies on guard 5 and the Pico S1 ceiling as the absolute backstops; none of those were changed or tested here beyond the rows above.

## 5. Recommendation

No candidate qualifies as it stands. The fault rows are the finding: any rule loose enough to let a zone that is slow at the rail ride through an excursion also lets a sliding or pulled thermocouple ride through the same excursion, because guard 4 alone cannot tell a weak element from a low-reading sensor. b3 is the smallest change that removes every abort in this study (6 of 40 perturbations and 7 of 22 back-off values to 0, nothing moves in the 48-row matrix) and its cost is two measured later detections after a release, 5053 s and 10008 s, one of them with the true temperature 80 C higher at the moment the dev firing would have stopped (but equal to the plan peak). Whether that trade is acceptable is the owner's decision (it contradicts "a sliding sensor is a fault guard 4 exists to catch" for firings that already had a cap release; it follows "a slow kiln finishes short"). If the owner accepts it, the change is the three lines of b3 plus one wiring line in `profile_executor.c` and a host test that a post-release fall at the exit tick still grants relief and that a zone with no current seen does not. If not, the alternatives not measured here: a neighbour check (a zone whose reading falls against its neighbours while its current is live is a sensor fault, guard 8 territory) so that relief can be granted without an owner trade, and a start-gate warning when the plan's ramp is more than twice what the zones' stored models say they can follow.

The cause is fixed by none of the measured back-off values either: 10 C is 2.5 C above the lowest aborting back-off and eight consecutive values finish, but a kiln 10% heavier aborts at 10 C, so choosing the constant is not a protection.

## 6. Not run

- No target build, no bench, no real kiln, no host unit tests of guard 4 or of the executor with the prototype.
- Candidate sweeps a1, a2, c: perturbation set only (no matrix, faults, back-off sweep). b1, b2: no back-off sweep.
- No second plant in the perturbation set beyond the nominal and fast controls; no real-kiln lag values (the sim climbs about 3 times faster than the real kiln).
- Fault rows were run at the plan-15 temperatures of the g1slow study and at 1050 / 1100 C after the release only; slide at the default 0.3 C/min only. "True temperature at detection" in the fault tables is the peak true sensor temperature of the run up to the stop (`peakS`), which equals the temperature at detection when a fault stops the firing.
- The perturbation set used one plan (brtf6slow); the other profiles with short peak holds were covered only through the 48-row matrix (the cap path is taken in 1 of them at the matrix ramp ceiling).
- Guard 4 relief with a neighbour comparison, a change to the stretch budget and a start-gate warning were not measured.
- Noise seeds: ten, plus the nominal sequence; no seed sweep for the faults rows.

## 7. Files

`capg4_proto.patch.txt` (prototype, combined with c10weak), `capg4_pert_*.csv` (perturbation sets: dev, m2 = b1, m6 = b2, m18 = b3, c1 / c05 = c at 1 and 0.5 C/min, m1 / m8 = a1 / a2), `capg4_bo_sweep*.csv`, `capg4_matrix_{dev,m2,m6,m18}.csv`, `capg4_faults_*.csv`, `capg4_relfaults_*.csv`, traces and guard 4 dumps, `capg4_run1.sh`, `capg4_runjobs.sh`, `capg4_jobs_*.txt`, `capg4_matrix.sh`, `capg4_faults.sh`, `capg4_relfaults.sh`, `capg4_cmpm.py`, `capg4_classify.py`. The `g4_clock_max_and_unrelieved_u` column holds "largest guard 4 clock bottom/mid/top, then u and the largest clock without relief".

## capg4b: two relief variants measured over a wider fault set (2026-12-23)

Measurement only; no firmware behaviour changed and nothing was built. Base: the capg4 study tip (00d7fdc30). Result: **neither variant meets the building bar; stop.** Data and scripts: `docs/sim/data/capg4b_*` (`capg4b_proto.patch.txt` = the scratch prototype with the V2 switches; `capg4b_v2_unbuilt.patch.txt` = the production-form change and its unit tests that were drafted and then removed again; both are text, never to be committed applied).

### Variants

- V1 = b3 exactly (`CAPG4_MODE=18`): after a weak-zone release the fall does not refuse the relief and the rise needed is 2 C per 600 s.
- V2 (`CAPG4_MODE=192`, `CAPG4_RISE_C` 2 / 3 / 4): the fall is excused when the executor held the zone off on a tick of the fall. Signal chosen (one executor bit, `g4_held_back = lead_backoff_c < 0`, plus what guard 4 already has): a tick of the fall counts as "driven" unless the lead back-off offset is in force, or the commanded duty is under 0.05 of the rail, or the relay is held off; if any tick of the current fall (reading more than 5 C under its 20 s mean) was driven the relief is refused as on dev. Not gated on a release. The lower rise bar applies only after a release (second bit, `g4_post_release`).
- First attempt at the signal (commanded duty alone) did not excuse the dev abort: the lead's duty is 0.45 to 0.55 in pulses and 1.0 again while the reading is still falling (tube lag), so the executor's offset is the signal that matches the mechanism.

### Table a: aborts (guard 4 or other fault) on the over-fast schedules

| set (rows) | dev | V1 | V2 (2 C) | V2 3 C | V2 4 C |
|---|---|---|---|---|---|
| brtf6slow, the 44 study rows plus thermal mass x1.1 with each weak element (59) | 11 | 0 | 0 | 3 | 5 |
| brtf6slow back-off sweep (22) | 7 | 0 | 0 | 0 | 0 |
| C6IRED on the slow plant 33000, RX_MAX_RAMP=400, same 53 perturbations | 13 | 4 | 4 | 9 | 11 |

Notes. Two rows of the first set (thermal mass x1.1 with weak 0.7 top, 0.8 bottom) do not finish inside the harness's default 12 h at V1 and V2; rerun with 30 h they finish (12.29 h, 12.57 h). The four C6IRED aborts left at V1 and V2: weak 0.95 and thermal mass x1.1 with weak 0.9, both on the bottom zone, are guard 2 trips at 11.033 h, identical to dev to the second (no release involved, not this mechanism); weak 0.7 on the top zone, with and without x1.1, are guard 4 at the 45 C band with the top zone flat at 1080 C (a 0.7 element at its ceiling, rise under 2 C per 600 s): dev ended them at 13.0 h and 12.7 h with all zones 12 to 17 cones under, V2 ends them at 16.2 and 16.5 h with the other two zones at 0.0 and the top 8 cones under. That trip is the flat-reading rule, not the fall flag. The 3 C and 4 C columns show the margin: at 3 C three brtf6slow rows abort again (weak 0.7 bottom and middle, x1.1 with weak 0.7 middle), at 4 C five; 2 C is not roomy.

### Table b: the 48-row matrix (`RX_MAX_RAMP=1000`, plants x thermal mass x 8 profiles)

Dev, V1, V2, V2 3 C, V2 4 C: no row differs in any column (end, hours, cones, trips, first trip). The 15 rows outside the band or not finished at 12 h (cooling-profile rows, C10RPL and QICA capped, plant v2 C10COOL rows over-fired) are the same at dev and at every variant. No row leaves the band, none faults.

### Table c: faults (420 rows per build: brtf6slow and brtf6nom, plan 15 on the nominal and the slow plant; zones 0, 1, 2; slide 0.3 / 0.6 / 1.0 C/min, pulled, noisy stuck 10 and 40 C under, frozen, detached, welded relay, K4 open; injected at 900, 1000, 1100 C and (plan 15 only) at the start of the peak hold)

185 of the dev rows had a weak-zone release before the end of the run, 235 none (a release after the injection counts as none at the time). Rows that differ from dev in any of end, detection, guard, peaks, cones: V1 10, V2 10, V2 3 C 9, V2 4 C 8. V1 and V2 (2 C) are identical in every one of the 420 rows. Every other row, including every fault on rows without a release, is identical to dev. Changed rows (zone = faulted zone; detection second and guard; true peaks bottom/mid/top; PLAN peak 1187 C for brtf6, 1215 C for plan 15; cones):

| row | dev | V1 = V2 (2 C) | V2 3 C | V2 4 C |
|---|---|---|---|---|
| z0 K4 open at 1000 | 18122 g4 | 18310 g1 (same peaks) | same as V1 | 18122 g4 (= dev) |
| z0 pulled at 900 | 23042 g4, 903/1085/1111 | 25442 g4, 903/1095/1142 | = dev | = dev |
| z0 pulled at 1000 | 23478 g4 | 29416 g4, top 1117 (dev 1104) | same | same |
| z0 pulled at 1100 | 28474 g4 | 33527 g4, top 1132 (dev 1128) | same | same |
| z0 slide 0.6 at 900 | 22859 g4, 1131/1126/1109, cones -2.9/-2.7/-3.4 | **never detected**, finishes at 7.775 h, true bottom **1216** (plan 1187), cones -0.09/-0.38/-0.68 | 27059 g4, bottom 1203 | 25259 g4, bottom 1175 |
| z0 slide 0.6 at 1000 | 22322 g4, bottom 1121 | 25516 g4, bottom 1172 | 24316 g4, bottom 1155 | same as 3 C |
| z0 slide 1.0 at 900 | 21032 g4, bottom 1087 | 23304 g1, bottom 1136 | 22832 g4, 1128 | 22232 g4, 1116 |
| z0 slide 1.0 at 1000 | 21122 g4, bottom 1094 | 22704 g1, bottom 1128 | 22322 g4, 1121 | same as 3 C |
| z1 slide 0.3 at 1000 | 28363 g4, middle 1194 (plan +7), cones -1.84/-0.51/-1.83 | 33352 g4, middle **1226** (plan +39), cones -1.00/**+1.93**/-1.04 | same as V1 | same as V1 |
| z2 slide 0.3 at 1100 | 24025 g4, top 1111 | 34033 g4, top 1191 (plan +4), cones -1.29/-1.29/-0.12 | same | same |

Against the bar: V1 and V2 each fail on two rows, the same two: the z0 slide 0.6 at 900 row (dev detects, variant never; true bottom 29 C over the plan peak, 85 C over dev) and the z1 slide 0.3 at 1000 row (middle 32 C beyond what dev shows, cone +1.93 against dev's 0.0). V2 at 3 C fails the z1 row the same way and the z0 slide 0.6 at 900 row with the bottom 16 C over the plan peak (detected, at 27059 s); V2 at 4 C still fails the z1 slide row, so raising the rise bar does not remove it. Attribution on the z1 slide row, by switch (`CAPG4_MODE=64` fall excuse only, 130 = 128 + 2 with the rise bar only after a release): the fall excuse alone gives the later detection at 33352 s (middle 1226 C); the rise bar plays no part in it. On the z0 slide 0.6 at 900 row the excuse alone is dev, and the lower bar is the cause. The 0.3 C/min slide at 1100 C on the top zone (the study's row) also moves with the fall excuse alone (25861 s, top 1129 C) and with the lower bar added (34033 s).

### Conclusion

The excuse "the fall was the executor's own hold" is as good a rule as the executor can state, and it removes every abort of the study with the unchanged 6 C bar on brtf6slow (the lower bar is needed only for the weak-element rows). But a slowly sliding thermocouple on a lead that is being held back sags the same way and sits at the rail climbing, so the fault rows that dev ends at 1700 to 7600 s after the injection run on to 34033 s, and one of them over-fires the middle zone by 1.9 cones. Two rows breach the bar for V1 and V2 alike. Not built; no firmware, test or SAFETY_CASE change. KNOWN_ISSUES.md, ROADMAP.md and SAFETY_CASE.md unchanged. Options for the owner: accept the row-by-row table above as the cost; or keep the capg4 recommendation (a neighbour comparison so that relief can be granted without trading a sliding sensor, or the start-gate warning); a gentler change that keeps the slide rows (the 3 C and 4 C figures) brings the weak-element aborts back.

### Not run

No target build, no stack frames, no budget checks, no negtest, no full host tier, and the unit tests drafted for the production form (`capg4b_v2_unbuilt.patch.txt`, test_thermal_guard.c) were compiled and run once in the first form (the held-back cases failed because a fall stays 5 C under its mean for about 60 ticks and the test's hold was too short; corrected in the patch, not rerun). Fault rows at slide rates 0.3, 0.6 and 1.0 only, noise seed default; plans: brtf6 on slow and nominal, plan 15 on both plants; the real kiln's lag is about 3 times slower than the sim. Plan peak for "peak versus plan" is the plan's programmed peak (1187 C for brtf6, 1215 C for plan 15), the value the fault-free dev runs reach within 2 to 4 C.

## capg4c: four executor-side lead back-off candidates (2026-12-23)

Measurement only; no firmware behaviour changed and nothing was built. Base: capg4b tip (599619583). **No candidate meets the building bar; stop.** Guard 4 untouched. Data and scripts: `docs/sim/data/capg4c_*` (`capg4c_proto.patch.txt` = the scratch prototype: the capg4b prototype plus the switches below, never committed applied). Dev figures are the capg4b dev files (same harness, same sim).

### Candidates (`CAPG4_MODE` bits, `weak_release_lead_tick`)

- d = 256: the lead back-off offset is applied at 3 C/min instead of at once.
- e = 512: while the offset is released, the zone's own setpoint is never more than 20 C above its reading; the follow ends after (offset / 3 C/min) + 1200 s, then the old rate.
- f = 1024: no new lead back-off once a cap-path release (reason 3) happened; an offset in force still releases at 3 C/min.
- g = 2048: f, and the offset in force goes to 0 at once.
- d+e = 768 (extra row).

P1 = a dev abort that the fall excuse alone (capg4b `CAPG4_MODE=64`, rise bar 6 C kept) clears; P2/other = everything else. By that definition dev has: brtf6slow 59 rows 11 aborts (P1 2: thermal mass x1.1, x1.1 with weak 0.9 on the middle zone; P2/other 9); back-off sweep 7 aborts (P1 7); C6IRED 53 rows 13 aborts (P1 0, all P2/other: the fall excuse does not clear any).

### Table a: aborts (P1 / P2 and other), new aborts, final cones

| set | dev | d | e | f | g | d+e |
|---|---|---|---|---|---|---|
| brtf6slow (59): aborts | 11 (P1 2) | 6 (P1 0) | 23 (P1 1) | 6 (P1 0) | 6 (P1 0) | 6 (P1 0) |
| brtf6slow: new aborts | | 0 | 13 (gain cells, seeds, start 20, weak 0.9 to 0.95) | 0 | 0 | 0 |
| back-off sweep (22) | 7 (P1 7) | 0 | 9 (P1 3, 6 new: 6, 6.5, 9, 9.5, 13, 14) | 0 | 0 | 0 |
| C6IRED 33000 (53) | 13 (P1 0) | 12 | 13 | 13 | 13 | 12 |
| self-check pin brtf6slow base (dev 10.043 h, -0.40 / -0.47 / -0.37) | | 7.776 h, -0.64 / -0.38 / -0.69 | 10.591 h, -0.43 / -0.47 / -0.31 | 7.357 h, -1.17 / -0.40 / -1.21 | same as f | 7.776 h, -0.64 / -0.38 / -0.69 |

- d, f, g clear the P1 rows (and all 7 sweep aborts) but move almost every finishing brtf6slow row: d and d+e finish about 2.3 h earlier with the outer zones at -0.65 to -0.70 (dev -0.40, -0.37); f and g finish early with the outer zones at -1.17 / -1.21. The pin moves by design in every candidate except e; in d and f/g it is worse than dev (outer zones further under, middle zone better in d). Only the run-end frame was measured; the tail frame was not.
- e adds 13 aborts on brtf6slow (the offset held up longer sags the lead the same way) and one row that is capped at 12 h finishes in 30 h (`capg4c_cap_rerun.txt`: 12.860 h, +0.28 / -0.44 / -0.09). Rejected.
- The one P2 row d, d+e clear is weak 0.95 on the bottom zone of C6IRED (not this mechanism, not chased); the brtf6slow rows with weak elements that abort at dev stay aborted at d, f, g (6 rows: P2).
- Rows that do not finish in the harness cap: only the e row above.

### Table b: the 48-row matrix (`RX_MAX_RAMP=1000`)

| | d | e | f | g | d+e |
|---|---|---|---|---|---|
| rows outside +/-0.35 (dev 6) | 7 | 7 | 7 | 7 | 8 |
| faults (dev 0) | 0 | 0 | 0 | 0 | 0 |
| rows that move | 13 | 2 | 1 | 1 | 13 |
| worst row | FSCG1 plant 1 22000 mid +0.10 to +0.24; FSCG1 plant 2 33000 top -0.32 to -0.36 (leaves the band) | FSCG1 plant 2 33000 top -0.32 to -0.36 (leaves the band) | FSCG1 plant 2 33000 -0.14 / +0.31 / -0.32 to -1.08 / +0.29 / -1.00 | same as f | FSCG1 plant 2 33000 top -0.43 |

All other moves are 0.02 to 0.20 cone toward plan or tiny. Bar failed by every candidate (a row leaves the band; f and g by 0.7 cone).

### Table c: the 420 fault rows (rows differing from dev / detection later than dev / rows breaching the bar)

| | d | e | f | g | d+e |
|---|---|---|---|---|---|
| rows differing | 130 | 34 | 46 | 48 | 130 |
| detects later than dev | 29 | 11 | 22 | 22 | 30 |
| bar violations | 14 | 3 | 18 | 18 | 13 |

Representative breaches (peak = true faulted-zone peak; plan peak 1187 C): brtf6slow z1 slide 0.3 at 1000: dev middle 1194 C, cone 0.0, detected; d 1243 C, +2.23 cone, never detected; f and g 1244 C, +2.69, never detected. z0 and z2 welded relay at 1100: dev detects with peaks 1114 and 1118 C; d never detects (1209 and 1194 C); f and g never detect (z0 at 900, 1000 and 1100). z2 slide 0.3 at 1100: dev detects with top 1111 C; d, f and g reach 1207 / 1197 C and finish. e breaches: z0 slide 0.3 at 1000, top 1253 vs dev 1232 C, +3.91 cone vs dev +1.73; z0 slide 0.3 at 900 +1.67 vs +1.47; z2 noisy stuck 10 at 1100 +2.09 vs +1.75. Full list: `python capg4c_cmpC2.py 256 512 1024 2048 768`. The lead back-off protects against more than the abort: an offset applied slowly or dropped after the release lets a leading zone fire at its own setpoint, so a sliding or welded zone is no longer held and detected sooner.

### Conclusion

The executor can remove the P1 aborts (d, f, g all clear the 7 sweep aborts and the 2 brtf6slow P1 rows), but only by changing how the leads are fired on every cap-path or back-off row: the 48-row matrix leaves the band, the pin row moves 0.3 to 0.8 cone, and the fault set loses detections (welded relay, 0.3 C/min slides) with the true peak 25 to 100 C over dev's. e (follow the zone) is the least invasive on the faults but adds 13 aborts on the perturbation set. P2 (weak elements climbing under 6 C per 600 s after a release) is unchanged by every candidate. Nothing built; no firmware, test, KNOWN_ISSUES, ROADMAP or SAFETY_CASE change.

### Not run

No candidate g beyond f's immediate-zero variant; no tail frame of the pin; no target build, frames, budget checks, negtest or host tier (nothing built). Fault rows only the 420 of capg4b set c; the P1 definition uses the capg4b fall-excuse switch (`capg4c_P1_*_m64.csv`) because the capg4 study's b1 isolates only 1 of the first 6. The real kiln's lag is about 3 times slower than the sim.

## startwarn: a start warning for a schedule far above the stored models (2026-12-23)

Owner decision 2026-12-23: advice before the firing starts, never a refusal (a start above the stored max ramp is refused as before), nothing changes in the firing. Page-side change only (`main_page.html`, Start popup); no firmware, executor, guard or safety-case change. Measurement on the capg4 data with the page's own function (`docs/sim/data/startwarn_eval.js` slices `computeSlowKilnWarn` out of `main_page.html` and runs it on each row's stored models). Nothing in the executor was re-run: the outcomes (cap-path release yes or no, end, cones) are the dev rows already recorded in `capg4b_A_pert_dev.csv`, `capg4b_A_alt21_dev.csv`, `capg4_matrix_dev.csv` and `capg4_matrix_dev_releases.txt` (same dev firmware; the harness self-check pin brtf6slow 10.043 h, -0.40 / -0.47 / -0.37 was rerun in the host tier, see Not run).

### What existed

- The profile detail response carries a per-segment feasibility verdict (`profile_feasibility.c`): TOO_FAST when the planned rate is above 0.9 of the model's open-loop rate `(K(target) - (target - ambient)) / tau(target)`, UNREACHABLE above the steady-state ceiling, UNKNOWN for a zone with no model. It says nothing about time and knows no stretch budget; the Start popup shows it as "not achievable as written".
- The AT-FIT start warnings ("Predicted run time ... of the 16 h limit", the 85 pct threshold, the model-based start total) are all autotune start text (`autotune_engine_allzones.c`); they predict an autotune run, not a profile firing.
- The profile Start popup had one model warning: a PID zone with gains and no stored model (`computeNoModelZones`).

So there was no prediction of the time a profile firing will wait for the kiln. The extension answers "will the firing spend its stretch budget waiting".

### What was added

`computeSlowKilnWarn(zones, diags, profile, thermoCount, stretchPct, startC)` in the Start popup code. For each zone of the profile that has a stored model (K, tau and dead time above 0, a relay, zone type heater, control mode PID or PID_FUZZY, a thermocouple; others, including a zone that is off or bang-bang with a stale model, are neither judged nor named) and each heating ramp, in 5 C steps from the previous target: the zone's follow rate is `0.8 * (K(T) - (T - ambient)) / tau(T)` (K and tau scaled with temperature by the stored loss model after the executor's `zone_cfg_model_at` (an approximation, not a mirror: the differences are listed below); ambient = the model's fit ambient, 20 C when unknown). Where the planned rate is above the follow rate, the schedule is held back by the ramp lock for as long as the zone needs at its own rate, so the predicted hold-back is the sum of `dT / follow rate` over those steps. The executor's budget is `cap_s = arrival_planned_lower_bound_s * stretch_max_pct / 100`, where `arrival_planned_lower_bound_s` is every rate-limited ramp at its rate (a step segment adds 0) plus the dwell of every ramp segment plus the dwell of every BLOCKING IO segment (a non-blocking IO segment adds nothing and never moves the prior temperature); the page mirrors it line for line, and the cap path releases when the held time reaches it, so the prediction is compared with the same budget (the page reads `stretch_max_pct` and the enabled flag from `/api/ramp_assist`, the loss model from `/api/zones_diag`; the two reads are made only when a zone of the profile can be judged, quietly (`__kcCallerHandlesAuth`: a user-role session gets a 403 and no login prompt, and its empty zones cache could never produce a warning anyway), and each is abandoned after 3 s; a refused, failed, malformed or slow answer means no warning and the popup exactly as without this feature; a missing stretch percentage means 100; ramp assist off = no warning). The warning shows when the largest zone's hold-back reaches `SLOWKILN_BUDGET_FRAC` times the budget; the temperature named is the step with the largest ratio of planned to follow rate. No stored normal current is used. Text: "This schedule is faster than this kiln can follow near <temperature> (<zone name>). The firing will wait for that zone as long as its limit allows, then go on without it; that zone may under-fire and the firing may end early. Consider a slower ramp." (temperature in the selected unit). When the popup already shows the firmware's TOO_FAST or UNREACHABLE verdict for the same segment, the sentence is placed directly under that bullet instead of as its own paragraph. The loss model is used when the fit temperature is at most the loss ceiling plus 0.01 C (`/api/zones_diag` prints the two floats with `%.2f` and `%.9g`, so the same value can compare 912.30 against 912.299988).

#### Known differences from the firmware's feasibility verdict and the executor

This is an estimate, not a mirror of `zone_cfg_model_at` or of the feasibility verdict: it has no coupling row for an isolated model; it uses the model's fit ambient, not the verdict's; it samples 5 C step midpoints with a 0.8 margin on the open-loop rate where the verdict compares the segment target with a 0.9 margin; it starts at a fixed 20 C (a hot start is ignored by the page); and it uses a single zone's own model, not the executor's cross-zone state.

The first version counted only the EXTRA time over the plan (`dT/follow - dT/plan`). It reached only 0.6 of the budget on the brtf6slow rows, which spend it: the ramp lock holds the schedule for nearly the whole of the rate-limited stretch (the capg4 reproduction holds 16629 s of the first 17199 s), not only for the extra. The time at the zone's own rate is the quantity the held time follows.

Fixed constants: rate fraction 0.8 (follow rate = 0.8 of the open-loop rate; the feasibility verdict uses 0.9), 5 C steps, start temperature 20 C (the page does not read the live temperature; a start from a hot kiln over-counts both the prediction and the budget).

### Rows and what "stored model" means

- brtf6slow rows (58: the 59 rows of `capg4b_A_pert_dev.csv` without the refused ramp300 row): the phase 1 row has no stored model of its own (fixed gains), so the stored model is that of the unperturbed slow plant (`g1slow_plants/R_2_22000.txt`, plan RXPROF 5 = BRTF6, 316 C/h to 1083 C then 111 C/h to 1222 C); the nominal row uses `R_0_22000`. The perturbations (thermal mass, weak element, gains, seeds, start) change the plant, never the stored model, which is the stale model of a real kiln. All 58 take the cap path.
- C6IRED400 rows (53, `capg4b_A_alt21_dev.csv`): `R_2_33000`, profile 21, `RX_MAX_RAMP=400`. 18 take the cap path, 35 do not (the base row finishes at -0.13 / +0.33 / -0.32 without one).
- matrix48 (`capg4_matrix_dev.csv`, ramp ceiling 1000): each row's own plant file and profile. One row takes the cap path (slow x1.5 FSCG1). "Normal" rows = finished inside +/-0.35 cone with no cap-path release: 32 of the 47 rows that start.
- Cap path = release reason 3 in the row's release list.

### Predicted hold-back as a fraction of the budget (rate fraction 0.8)

| rows | prediction |
|---|---|
| brtf6slow, 57 rows | 1.80 |
| brtf6slow nominal plant | 1.38 |
| C6IRED400, all 53 rows (identical: same stored model and plan) | 1.11 |
| matrix FSCG1 slow x1.5 (the one cap-path row) | 2.95 |
| matrix normal rows, highest | FSCG1 slow x1 1.56, FSCG1 fast x1.5 1.29, FSCG1 nominal x1.5 1.22, C6IRED slow x1.5 1.11, C10COOL150 slow 0.94 |
| every other matrix row | under 0.9 |

### Confusion tables (rate fraction 0.8; `startwarn_tables.txt`; yes / no = cap-path release, W / N = warned / not warned)

| threshold | brtf6slow yes W/N | C6IRED400 yes W/N | C6IRED400 no W/N | matrix yes W/N | matrix no W/N | matrix normal rows warned |
|---|---|---|---|---|---|---|
| 1.0 | 58 / 0 | 18 / 0 | 35 / 0 | 1 / 0 | 4 / 43 | 4 of 32 |
| 1.25 | 58 / 0 | 0 / 18 | 0 / 35 | 1 / 0 | 2 / 45 | 2 of 32 |
| 1.5 | 57 / 1 | 0 / 18 | 0 / 35 | 1 / 0 | 1 / 46 | 1 of 32 |
| **1.7 (chosen)** | **57 / 1** | **0 / 18** | **0 / 35** | **1 / 0** | **0 / 47** | **0 of 32** |
| 2.0 | 0 / 58 | 0 / 18 | 0 / 35 | 1 / 0 | 0 / 47 | 0 of 32 |

Sensitivity to the rate fraction (`startwarn_tables.txt`): at 0.9 the best threshold is 1.5 (same counts as 1.7 here, but the highest normal row is 1.39 against 1.60 for brtf6slow, a 0.2 margin); at 0.7 a threshold of 1.7 warns a normal row (FSCG1 slow x1, 1.79). 0.8 / 1.7 has the widest gap between the highest normal row (1.56) and the lowest warned row (1.80), 0.24.

### Chosen: rate fraction 0.8, threshold 1.7

- Warns: 57 of 58 brtf6slow rows (every perturbation, including the ones that abort, which are the over-fast rows the owner wants named) and the one cap-path matrix row.
- Zero warnings on the 32 normal matrix rows and on every one of the 47 matrix rows that do not release by the cap path. The margin is small: the highest normal row is 1.56, a 0.14 gap to the threshold; the lowest warned brtf6slow row is 1.80.
- Misses: the brtf6slow nominal-plant row (1.38; it takes the cap path too, so a miss), and all 18 C6IRED400 cap-path rows. The C6IRED rows cannot be separated by a model-only prediction at all: the 18 cap-path rows and the 35 without one (the base row finishes inside the band) have the same stored model and plan, so the prediction is identical (1.11); any threshold that warns the 18 warns the 35 and the base row. A threshold of 1.0 does that (rows C6IRED400 18 / 0 and 35 / 0 above) and also warns 4 normal matrix rows; rejected, a needless warning on a normal firing is the worse error. At this threshold a C6IRED start on that kiln gets no warning and behaves as today.
- Needless warnings: none on the 48 rows. Not covered by the rows: a real kiln's stored model is not that of the harness plant; the threshold is a measurement against the harness plants, whose model tau is far above the plant's true response (the stored model is a poor description of the plant at the high end of the schedule), which is why the prediction has to exceed the budget (1.7) before the cap path happens.
- The warning never refuses a start. A refused, failed, malformed or slow read (3 s timeout) gives no warning and the popup as without it; the only delay it can add is that timeout when the reads do not answer. Any throw in the computation is caught and the popup is shown without the line.

### Sensitivity to a stored model that is off (`startwarn_sens.js`, output `startwarn_sens.txt`)

The warning is approximate. The table gives the predicted hold-back fraction (threshold 1.7) when the stored model is perturbed (K, tau, the start temperature, the loss model dropped, a stretch of 150):

```
case | base | K-10% | K+10% | K-10% tau-10%(tau with K) | tau+10% | start40 | start200 | start600 | noLoss | pct150
brtf6slow (R_2_22000,p5) | 1.80 | 3.48 | 1.42 | 3.05 | 1.98 | 1.81 | 1.90 | 2.22 | 1.78 | 1.20
brtf6 nominal (R_0_22000,p5) | 1.38 | 1.83 | 1.15 | 1.60 | 1.67 | 1.38 | 1.37 | 1.27 | 1.31 | 0.92
FSCG1 slow x1 (R_2_22000,p22) | 1.56 | 2.68 | 0.73 | 2.41 | 1.72 | 1.61 | 2.04 | 1.35 | 0.95 | 1.04
FSCG1 fast x1.5 (R_1_33000,p22) | 1.29 | 1.53 | 1.12 | 1.38 | 1.42 | 1.32 | 1.68 | 1.12 | 1.22 | 0.86
FSCG1 nom x1.5 (R_0_33000,p22) | 1.22 | 1.44 | 1.05 | 1.30 | 1.34 | 1.25 | 1.58 | 1.05 | 1.22 | 0.81
C6IRED slow x1.5 (R_2_33000,p21) | 1.11 | 2.79 | 0.86 | 2.46 | 1.28 | 1.12 | 1.12 | 0.87 | 1.03 | 0.74
FSCG1 slow x1.5 (R_2_33000,p22) | 2.95 | 3.43 | 1.27 | 3.09 | 3.25 | 3.03 | 3.85 | 2.56 | 1.44 | 1.97
```

A stored gain K 10 percent low takes the highest normal row (FSCG1 slow x1) from 1.56 to 2.68, a needless warning; K 10 percent high takes the over-fast row (brtf6slow) from 1.80 to 1.42, a missed warning; a time constant 10 percent high takes the normal row to 1.72, also over the threshold. A start from a hot kiln (start 200 C or 600 C) moves rows by up to 0.9 either way (FSCG1 slow x1.5 3.03 to 3.85, a normal row 1.56 to 2.04) and the page ignores it. A stored model about 10 percent off is therefore enough to flip the warning in either direction; read it as a hint, not a verdict.

### Not run

The page is embedded in the firmware image, so the image size check is a build gate (run after the target build, see the report), no real kiln, no new executor rows (outcomes are the recorded dev rows; the matrix `done` / cones come from `capg4_matrix_dev.csv`). The rows have one stored model per plant file, so the perturbation sets differ only in the outcome, not in the prediction; a perturbation of the STORED model (an aged or mis-fitted model) was not measured. A start from a hot kiln, ramp assist with a stretch percentage other than 100, and plans with relay or IO segments were not measured (the budget arithmetic follows the executor's, but only 100 pct was run). The data files: `startwarn_eval.js`, `startwarn_table.js`, `startwarn_rows.csv` (every row with its prediction per zone), `startwarn_tables.txt`.

## finshort (2026-12-23): a guard 4 drift end the kiln cannot follow finishes short

Owner decision 2026-12-23. Guard 4 is not relaxed and still ends the firing at the same second. In one case the end is a finished-short end, not a fault: no trip is latched on the ESP, none is requested from the Pico, nothing has to be cleared, and the main page shows a plain notice. The case needs all seven conditions below at the second the drift check would trip (1 to 4 are the owner's, 5 and 6 came from the first review, 7 from the second); anything else, or missing input, is today's fault.

1. The trip is guard 4's drift check with the zone below its setpoint (`g4f_end_ok`: not a cool-down failure, not above, finite reading below the setpoint).
2. A weak-zone release happened earlier in this run (the executor's existing `s_exec.wzr.rel_mask`, no second record).
3. The tripping zone was at its duty rail (0.85 of the rail, relay not held off) on every tick of the drift period, its own current sensor is proven live in this run (`ct_live_run`) and showed current (the absolute floor, no stored normal or ratio) on a tick no more than 75 s before the trip. No current evidence means fault.
4. The run is an ordinary profile firing, not autotune, and the abort-whole-firing policy is in force (`continue_on_zone_trip` off).
5. (finshort2, review MED-1) The tripping zone's reading still climbs: at the trip it is the larger of `THERMAL_GUARD_G4F_CLIMB_MIN_C` (2.0 C, finshort3) and `THERMAL_GUARD_G4F_CLIMB_RATE_C_PER_MIN` times the drift period (0.2 C/min, the guard 1 relief rate; 2.0 C over the default 600 s) above its reading on the first tick of the drift clock. The floor stops a short configured period (60 s would need only 0.2 C, inside sensor noise) from passing on noise. The start reading lives in the per-zone guard state (`g4f_start_c`, `g4f_start_valid`); it is overwritten on the first drift tick of each clock and cleared where a whole period is credited (the late false-low step case). A missing or NaN start reading means fault.
6. (finshort2, review MED-1) No other zone with a valid reading (not on/off) reads more than `THERMAL_GUARD_G4F_PEER_FAR_BELOW_C` (150 C) below the tripping zone. An invalid peer reading is not far below and does not block the label; only a validly far-below peer keeps the fault.
7. (finshort3, second review MED) No other active zone is in thermocouple ride-through (`rt_active`) at the trip tick. A pulled thermocouple puts its zone into ride-through, so that zone is not counted as a peer and condition 6 cannot see it; the notice would then name the healthy zone. The rule uses only the ride-through state, not a momentarily invalid reading: readings are held for up to 15 s and a momentary thermocouple drop on a peer must not change the outcome. It is checked in `finish_short_drift_end`, once, at the trip.

Why 5, 6 and 7: a zone at full power whose reading still climbs is a weak kiln. A zone at full power whose reading does not climb is a sensor, element or true-stall case and keeps today's fault. A zone far above a peer names the wrong zone (a pulled thermocouple); a peer in ride-through is the same case seen from the other side. Known consequence, not fixed: a truly stalled zone at its rail (rise under 0.2 C/min) keeps today's guard 4 fault. This is unchanged from dev and is an open owner question (ROADMAP).

What the end does: heat off on the same tick (`force_all_relays_off`, `io_segs_force_all_off(false)`, relay claim released), the run ends DONE (not FAULTED) with `weak_release.reason` `drift_end` (new `WZR_DRIFT_END` = 4, in the existing field; `profile_exec_status_t` stays 1808 B) and `weak_release.zone` the tripping zone, the guard latch is cleared, no zone fault, no fault reason, no safety link fault source. The event log records the DONE end at warning severity with the note `g4 short z<n>` and the executor logs zone and guard. The existing finish-short paths (per dwell, per zone) keep heating through later segments, so they could not be reused. Page text (first version, replaced in finshort2 by the text below): "<zone name> fell too far behind the schedule and the firing ended early. This is not a fault. The schedule asks for more than this kiln can do at that temperature. If this kiln normally keeps up, check that zone's thermocouple and element." No LCD change.

Defect found and fixed during measurement: a first version asked for "any current seen in the drift window". A K4 contactor opened 149 s before the trip (brtf6slow z0 k4) changed label because pre-injection ticks satisfied it. The condition is now a recent-current age of at most 75 s. Residual (documented limit): an element or contactor that dies in the last 75 s of a drift window can still be excused.

Data: `docs/sim/data/finshort_*` (dev and new CSVs for each table, `finshort_cmpA.py`, `finshort_cmpC.py`, `finshort_labelchanges.txt`). Harness: `sim_realexec`; dev is plain origin/dev, new is this change; the lead back-off sweep uses prototype builds of both.

### Review result and rework (finshort2)

The Opus review found one HIGH: the first page text stated a weak kiln as fact, but in the reviewer's data 10 of the 46 relabelled sensor-fault rows were over-fired (+1.37 to +9.0 cone). The text is now: "<Zone> stayed far below its setpoint with its element on full, so the firing was ended early. Heat is off. This is not counted as a fault, but the cause is not known: either the kiln cannot keep up with this schedule at this temperature, or a thermocouple is reading low, and then the ware can be over-fired, not under-fired. Check the ware or witness cones, and check the thermocouples (start with <Zone>) before firing again." The last-run summary (`/api/profile_exec` `last_run.weak_release_reason`) is emitted as a number, but no page renders it for any reason (1 to 3 included), so no display was added.

Conditions 5 and 6 above are the MED-1 fix. Other rework: the executor breadcrumb reads the DONE state under the lock; the event note formatter lives in `telemetry_format.c` and is host-tested (an existing "dwc=" note is kept only when both fit in the 15 character note field, which they never do, so the g4 note wins); the state and the release are read in one lock section.

What the owner loses against a fault end: no acknowledgement is needed before the next start, the event is a WARN not an ERROR, no fault zone or guard shows in the status, no LCD error wake, no per-zone relay block. The next start is not blocked. Kilns without a calibrated per-zone current sensor never get the label (no current evidence means fault). Residual: an element or contactor that dies in the last 75 s of a drift window can still be excused (below, K4 open 60 s and 74 s before the trip now ends as a fault because the reading does not climb; the 75 s age limit alone would have excused it).

"Welded relay, K4 open and frozen stay faults" is a result for the sampled rows, not true by construction.

### Review result and rework (finshort3)

The second Opus review (verdict fix first, no HIGH) found: MED, three pulled-thermocouple rows still got the label with the notice naming the healthy zone (condition 7 now keeps them as faults); LOW, the climb bar had no floor (2.0 C floor added); MED, missing tests (added: the credited-period start clear, the on/off peer exclusion, the ride-through rule in both directions, the floor, and the 1200 s period). The redundant start clear on band entry was removed: the start reading is captured on the first drift tick of every clock, which overwrites it, and a drift trip can only come after that tick. The `RX_FAULT_T` harness switch used for the adversarial rows is committed in `sim_realexec.c` (default off, refused by the self-check, documented in `REALEXEC_HARNESS.md`).

### Current tables (finshort3 build, code commit 86678e9e6; data in `docs/sim/data/finshort_*`)

Table a: capg4 perturbation sets. The bar is 11, 7 and 11 rows still finished short, nothing else changed.

| set | rows | dev guard 4 faults | now finished short (same second, same true temperatures, same cones) | other rows |
|---|---|---|---|---|
| brtf6slow small kiln changes | 59 | 11 | 11 | identical |
| lead back-off sweep (3, 3.5, 4, 4.5, 5.5, 7, 7.5; prototype build with the finshort3 firmware changes) | 22 | 7 | 7 | identical |
| C6IRED (the 13 dev faults are 11 guard 4 and 2 guard 2) | 53 | 13 | 11 | identical; the other 2 (element 0.95 z0, thermal mass 1.1 with weak 0.9 z0) are guard 2 trips at 39717 s and stay faults |

Table b: the 48-row matrix. Identical to dev in every column (48 rows, 0 finished short).

Table c: the 420 fault rows of capg4b set c (brtf6slow and brtf6nom, plan 15 on the nominal and the slow plant; zones 0, 1, 2; slide 0.3 / 0.6 / 1.0 C/min, pulled, noisy stuck 10 and 40 C under, frozen, detached, welded relay, K4 open; injected at 900, 1000, 1100 C and, plan 15 only, at the start of the peak hold). End second, true peaks, cones and hours are identical to dev on all 420 (only labels change). Dev: 318 fault, 101 done, 1 capped. Now: 311 fault, 7 finished short, 101 done, 1 capped; each finished-short row is at dev's trip zone, guard 4 and second. The first version relabelled 46, finshort2 10.

| class | dev faults | still faults | now finished short (finshort2) |
|---|---|---|---|
| slide | 59 | 52 | 7 (7) |
| noisy stuck | 78 | 78 | 0 (0) |
| pulled thermocouple | 19 | 19 | 0 (3) |
| thermocouple detached | 42 | 42 | 0 (0) |
| welded relay | 36 | 36 | 0 (0) |
| frozen | 42 | 42 | 0 (0) |
| K4 open | 42 | 42 | 0 (0) |

True peak and cone error of the 7 remaining rows (positive = over-fired; list in `finshort_labelchanges.txt`): 6 are under-fired in every zone (-0.5 to -4.5 cone). One row is over-fired: z0 slide 0.3 C/min from 900 C, bottom true peak 1229 C, +1.47 cone on the bottom zone; it clears the climb bar by only 0.14 C. So 1 of the 7 is over-fired and still carries the label; the notice text says so. A sliding thermocouple is a real sensor fault that this label still excuses in 7 of 59 slide rows: the notice tells the owner that the cause is not known, that the ware can be over-fired, and to check the cones and the thermocouples (start with the named zone) before firing again.

No welded relay, K4 open, frozen, detached, noisy stuck or pulled row changes label. The set has no dead-element row (a dead element stays a guard 1 fault).

Self-check pins (held on the finshort3 build): brtf6slow stays 10.043 h, cone -0.40 / -0.47 / -0.37. A fifth self-check row (brtf6slow, thermal mass x1.1) pins the end: DONE, reason 4, 0 trips, relays off, second 34525.

### Adversarial rows on the pinned row (brtf6slow, thermal mass x1.1, top zone trips at 34525 s)

First version (reviewer): K4 open 60 s and 74 s before the trip finished short; 80 s before faulted; dead element 60 s before finished short, 120 s before faulted; welded relay on the tripping zone 500 s before finished short (a weld is invisible while the zone sits at its rail); welded relay 3000 s before finished normally with no trip.

finshort3 build (`RX_FAULT_T`): K4 open and dead element 45, 60 and 75 s before the trip: fault. K4 open and dead element 30 s before the trip: still finished short. Base row: finished short at 34525 s. Earlier finshort2 rows, unchanged by finshort3: welded relay 500 s before finished short; welded relay 3000 s before finished normally (35683 s) with no trip; a thermocouple open for 1 s, 3 s or 10 s changes nothing.

Measured residual: K4 open or a dead element 30 s before the trip still finishes short, because the reading had risen +7.4 C by the trip (the kiln was still coasting up). The window depends on how fast the kiln cools and on the tube lag. At 45 s before the trip the reading rose +0.74 C and the row faults; beyond 45 s the rise is negative and the row faults. The 75 s current-age limit alone would excuse all of these; the climb bar is what separates them.
