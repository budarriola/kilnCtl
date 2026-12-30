# ATDWELL: can the autotune dwell at the test temperature be shorter?

Study of 2026-12-26, measurement only, nothing shipped. The real run's log (`logs/kiln_runs/autotune_2026-12-25/readings.csv`) was only read; it was still being written, and the part read here ends at 11:00 UTC (3:00 AM local). No kiln was contacted. Data, scripts and the prototype hook patch are in `docs/sim/data/atdwell/`.

## Answer in plain words

1. **How accurate must a zone's hold duty be?** In the simulation a 5 % error in one zone's stored hold duty moves the cone result by at most 0.00 to 0.18 cone at cone 04 (0.04 or less except the as-run plant), 0.03 to 0.15 at cone 6 and 0.02 to 0.30 at cone 10 (three plants). That is inside the 0.35 cone target everywhere, so the 2 % tests are stricter than the firing needs. At 10 % one plant (nominal, cone 10) leaves the target (0.56). The cost is NOT below 0.05 cone at 5 % on the nominal plant: even a 2 % error already moves cone 6 by 0.13 and cone 10 by 0.11 there, so those rows are a noise floor of about 0.1, not a proportional effect. The direction matters more than the size: a stored hold duty that is too LOW (K too high) tripped guards on the nominal plant at cone 10 from 5 % on; too high (K too low, which is what an unsoaked kiln gives) did not trip up to 15 % except one pattern at 15 %.
2. **Real log.** One disturbance does spoil today's rule: with all samples kept, today's fit has not accepted the middle zone at all in 2.6 h of dwell (replay; section 2). Estimators that ignore old data reach the final hold duty (within 5 %) much earlier than the rule accepts: the bottom zone at once, the middle at about 3.2 h after arrival with a plain 20 min mean, the top at 3.5 h (the top is the disturbed zone). Reference values and their uncertainty are in section 2.
3. **Candidate stop rules.** Measured on four ownerkiln plants and the 26 e3q presets, nothing saves hours on the ownerkiln plants without costing something: a 60 min minimum dwell saves 0 h on three of four ownerkiln plants (they accept after 110 to 240 min anyway), 0.25 h on average over the e3q runs (up to 3 h on a few) and turns one refused plant (`low`) into an accepted one. Rolling windows, per-zone freezing and a 5 % tolerance each cause new refusals or move a cone result by 0.13 to 0.75 cone. A 30 min minimum causes 4 guard trips on `high`.
4. **Recommendation by your rule** (fewest hours, no plant worse by more than 0.05 cone, no new refusal or guard trip, a disturbed run not longer): **nothing qualifies cleanly.** The only candidate that passes the letter of the rule is the 60 min (or 45 min) minimum dwell, and its saving is zero on the owner kiln's plants. Its one visible effect (`low` accepted at 60 min instead of refused at 4 h) is exactly a kiln that has not soaked being called soaked, which you said must not happen. I do not recommend shipping it. The patch text is in `data/atdwell/recommended_change.patch.txt` for you to decide; it is not in the tree.
5. **What would help and was not tested:** a heat-balance correction of the duty (section 2 shows it is not better than a plain mean) is no help; the real gain on the real kiln would be dropping the disturbed stretch, which cannot make an unfinished dwell shorter than the time it takes to collect a clean 45 to 60 min after the disturbance. Not simulated (section 6).

## Measured (real kiln) and simulated are kept apart

| item | source |
| --- | --- |
| duty and temperature series of the dwell of 2026-12-26, estimator replays, reference values | **measured**, owner's 3-zone kiln, log read only |
| hold-duty perturbation (Q1), stop-rule candidates on ownerkiln plants, e3q presets | **simulated**, host sim, not kiln-verified |

## 1. Q1: how accurate must the hold duty be (simulated)

Method: autotune on the standard ownerkiln plant (`docs/sim/data/ownerkiln/ownerkiln_rows.py`), then fire the h10 profiles (cone 04, cone 6, cone 10 with a 10 min top hold) through the real executor harness (`sim_realexec`) with the stored result edited per zone: the model gain K divided by (1 + e) and, where the result carries a stored loss model, its alpha and beta multiplied by (1 + e), so e is the percent error of the stored hold duty. e = 2, 5, 10, 15 %, both signs, all zones together and each zone alone (9 patterns per magnitude and profile). Plants: nominal (cone 6 level result), high (default level result), as-run (default level result, 779 C test). `low` has no result at either level (refused, not soaked), so it has no row. One deterministic run per cell. Table: largest change of any zone's cone error against the unperturbed result; `+` = stored duty too high, `-` = too low; `T` = guard trips in some pattern of the cell (`q1_summary.txt`, `q1_all.csv`).

| plant, profile | 2 % +/- | 5 % +/- | 10 % +/- | 15 % +/- |
| --- | --- | --- | --- | --- |
| nominal cone 04 | 0.01 / 0.01 | 0.01 / 0.01 | 0.02 / 0.02 | 0.03 / 0.02 |
| nominal cone 6 | 0.13 / 0.08 | 0.15 / 0.01 | 0.17 / 0.11 | 0.42 / 0.08 |
| nominal cone 10 | 0.11 / 0.07 | 0.30 / 0.03 T2 | 0.56 / 0.05 T2 | 0.52 T1 / 0.14 T2 |
| high cone 04 | 0.00 / 0.01 | 0.00 / 0.01 | 0.01 / 0.02 | 0.02 / 0.02 |
| high cone 6 | 0.05 / 0.08 | 0.05 / 0.09 | 0.07 / 0.13 | 0.12 / 0.13 |
| high cone 10 | 0.02 / 0.02 | 0.02 / 0.02 | 0.04 / 0.03 | 0.05 / 0.03 |
| as-run cone 04 | 0.02 / 0.01 | 0.04 / 0.18 | 0.18 / 0.19 | 0.19 / 0.20 |
| as-run cone 6 | 0.01 / 0.04 | 0.03 / 0.03 | 0.03 / 0.33 | 0.27 / 0.33 |
| as-run cone 10 | 0.02 / 0.03 | 0.02 / 0.04 | 0.04 / 0.05 | 0.05 / 0.07 |

Reading: (a) at 5 % every cell is at or under 0.30 cone, so 5 % passes the 0.35 target; at 10 % the nominal plant at cone 10 (0.56) and, one-sided, the as-run plant (0.33) are at or past it. (b) The "5 % costs under 0.05" test is passed at cone 04 and on `high`, and failed on nominal cone 6 and 10 and as-run cone 04: but nominal cone 6 already moves 0.13 at 2 %, so that failure is plant sensitivity of the sim, not K accuracy. (c) Too-low hold duty is the dangerous direction (trips at cone 10, nominal); too-high is not.

## 2. Q2: how early could the hold duty be known (measured)

Real run, level 948.5 C, arrival 10:24 PM local (06:24 UTC), dwell clock of today's rule started 12:24 AM, disturbance of the top thermocouple 1:34 to 1:52 AM (mean absolute 10 s step in the top reading 2.1 C in 1:35 to 1:45, 15.5 C largest step; electronics box opened about 1:40, enclosure 44.9 to 37 C). Checked in the log:

- The top reading is noisy in the whole run, not only in that stretch: the mean absolute step is 1.4 to 3.1 C between 10:34 and 11:27 PM (largest steps 40 C at 10:51 PM and 11:17 PM), 0.5 to 1.0 C from 12:10 to 1:24 AM, 2.1 C at 1:35 AM, back to 0.8 to 1.0 C at 2 AM. So the settle itself was disturbed more than the dwell was.
- The middle zone's commanded duty also fell about 8 % at 1:35 to 1:45 AM (0.337 to 0.313), the same time as the box opening, so the disturbance is not only the top zone's.
- Commanded duty (10 min means): top 0.766 at 12:52 AM, 0.68 at 1:35, 0.70 at 1:45, 0.73 at 2:00; middle 0.35, 0.32, 0.31, 0.32; bottom 0.850 at 1 AM, 0.836 at 2 AM.
- My port of today's fit (`data/atdwell/fit.py`, same grid and golden-section search, same stationarity and convergence tests, 10 s samples) on the dwell store from 12:24 AM: at 1:24 AM (60 min in) all three zones pass; at 1:54 AM (the first 90 min check) top 0.53 and middle 0.21 at the grid edge, reproducing your nonsense. A cleaned series (disturbed samples of the top replaced by interpolation) does not rescue it, because the middle zone's step is also in the store. At the end of the log the top is accepted and the middle is still not.

Reference values: no final value exists because the run was not over. I used the middle of (a) the mean of the last 20 min with the top's disturbed samples removed and (b) a heat-balance estimate over the last 40 min (`u - slope/k' + du/dT (T_target - T)`, k' regressed from this dwell 2.5, 1.9, 0.73 C/min per unit duty for top, middle, bottom, du/dT = 1.4 u / (T - ambient)): top 0.746, middle 0.322, bottom 0.836 duty. Uncertainty: the estimators agree within 1 % (k' 0.5x to 1.5x changes them by less than 1 %), but the middle zone is still creeping down slowly (about 0.002 duty per hour), so the true asymptote may be 1 to 3 % lower; use +-3 %. This means the "2 %" column below is not resolved by this reference; 5 % and 10 % are.

Minutes after arrival (10:24 PM) after which each estimator stays within the stated percent of the reference until the end of the log (`q2_out.txt`, `q2_series.csv`; the dwell-clock rows start at 12:24 AM = 120 min):

| estimator | top 5 / 10 % | middle 5 / 10 % | bottom 5 / 10 % |
| --- | --- | --- | --- |
| today's fit, from the dwell clock | 240 / 230 (2:38 / 2:28 AM) | never / never | 160 / 160 |
| today's fit, from arrival (settle included) | 150 / 30 | 220 / 70 | 30 / 30 |
| mean of last 20 min | 210 / 80 | 190 / 70 | 30 / 30 |
| mean of last 30 min | 220 / 30 | 190 / 80 | 30 / 30 |
| mean of last 20 min, disturbed samples dropped | 100 / 100 | 190 / 70 | 30 / 30 |
| heat balance, 20 min window | 210 / 210 | 220 / 160 | 210 / 60 |
| robust fit (disturbed samples dropped, from arrival) | 110 / 70 | 220 / 70 | 30 / 30 |

At 2 %: only the robust fit gets the top (140 min) and the plain means the bottom (100 to 120 min); the middle never reaches 2 % within the reference's uncertainty. Reading: the heat-balance correction is not better than a plain trailing mean here (it is later for the bottom and middle: the 20 min slope is dominated by noise, 0.1 C over 20 min); dropping the disturbed top samples is what helps the top (210 to 100 min); the slow middle needs about 3.2 h from arrival whatever the estimator.

Replay of the acceptance rule on the real series (`q3_out.txt`; error = estimated hold duty / reference - 1, top / middle / bottom, if the run had stopped at the first accepting check):

| rule | stops at (min after arrival, clock) | duty error |
| --- | --- | --- |
| minimum 90 min (today), dwell clock from 12:24 AM | not accepted by 3:00 AM | - |
| minimum 60 min | 183 (1:27 AM) | +1.6 / +5.3 / +3.8 % |
| minimum 45 min | 178 (1:22 AM) | +2.2 / +6.4 / +4.1 % |
| minimum 30 min | 173 (1:17 AM) | +3.4 / +8.0 / +4.1 % |
| dwell clock from arrival, min 90, disturbed samples dropped | 117 (12:21 AM) | -1.2 / +5.5 / -0.5 % (the "dwell from arrival" variant of ATSETTLE; the stored level is then about 3 to 8 C off the stated one) |

All early stops read the middle zone's duty 5 to 8 % too high (K 5 to 8 % low): the slow middle has not soaked, which is the effect warned about. By section 1 that costs 0.15 to 0.3 cone at cone 6 / 10 on the nominal plant, inside the target but not free.

## 3. Q3, Q4: stop-rule candidates (simulated)

Prototype hooks (host build only, default off; `data/atdwell/prototype_hooks.patch.txt`, not committed in the tree): minimum dwell minutes `KILN_ATD_MIN`, rolling window minutes `KILN_ATD_WIN` (the oldest 10 min fall off when the check fails; the 4 h total limit is kept), tolerance percent `KILN_ATD_TOL`, per-zone freezing `KILN_ATD_PERZ=1` (a zone that alone passes stationary and converged keeps its value from then on). With every variable unset the baseline row reproduces the ATSETTLE baseline gains exactly (nominal default: Kp/Ti 0.0182/4004, 0.0066/14703, 0.0198/3873) and the full e3q suite with the hooks compiled in passes 4450 of 4450 checks, so default-off is behaviour-identical on those runs. Candidates: C1 min 60; C2 min 45; C3 min 30; C4 min 60 + window 60; C5 min 45 + window 45; C6 window 90; C7 min 60 + tolerance 5 %; C8 min 60 + per-zone; C9 min 45 + window 60 + per-zone; C10 min 60 + window 90 + per-zone. Heat-balance start during the settle, relay-test refinement and disturbance detection are NOT in the prototype (section 6).

### Ownerkiln plants, default level 948.5 C, current sensors on (one deterministic run per row)

Baseline C0: nominal accepts at 110 min dwell (14.54 h run, K 1214 / 4062 / 1115), `low` refused not soaked at the 4 h maximum (15.27 h), `high` accepts at 170 min (15.20 h), as-run (779 C test) 240 min flagged unconverged (14.24 h). Columns: change of run hours against C0, change of the stored K of bottom / middle / top, largest change of any zone's cone error against C0 at cone 04 / cone 6 / cone 10 (h10 profiles, `cand_table.txt`), new refusal (a zone kind "refused" that C0 does not have), guard trips in the firings.

| cand | nominal dh | low | high dh, dK, dcone | as-run dh, dK, dcone | notes |
| --- | --- | --- | --- | --- | --- |
| C1 min 60 | 0 | -2.6 h, newly accepted | 0 | 0 | no change elsewhere |
| C2 min 45 | 0 | -2.8 h, newly accepted | 0 | 0 | |
| C3 min 30 | 0 | -2.9 h, newly accepted | -2.3 h, middle K -11 %, cone 6 changes 0.55, cone 10 1.56, 4 firing guard trips | 0 | trips |
| C4 min 60, win 60 | -0.02 h | -2.6 h newly accepted | +0.8 h, NEW REFUSAL | NEW REFUSAL | refusals |
| C5 min 45, win 45 | -0.20 h | -2.8 h newly accepted | -0.3 h, middle K -5 %, cone 10 0.56 | NEW REFUSAL | refusal |
| C6 win 90 | -0.02 h | -1.2 h newly accepted | -0.3 h, middle K -4.8 %, cone 10 0.53 | NEW REFUSAL | refusal |
| C7 min 60, tol 5 % | 0 | -2.6 h newly accepted | 0 | -0.34 h, middle K +3.9 %, cone 0.13 / 0.16 / 0.19 | cone moves |
| C8 min 60, per-zone | +0.03 h, middle K +2.4 %, cone 6 0.22, cone 10 0.13 | -2.6 h newly accepted | 0 | -0.67 h, no cone change over 0.02 | nominal cone 6 changes 0.22 |
| C9 min 45, win 60, per-zone | -0.02 h | -2.8 h newly accepted | -0.8 h, middle K -4.2 %, cone 10 0.47 | -2.84 h, middle K -11.8 %, cone 0.24 / 0.57 / 0.75 | cone moves |
| C10 min 60, win 90, per-zone | -0.05 h | -2.6 h newly accepted | -0.3 h, middle cone 10 0.53 | NEW REFUSAL | refusal |

At the cone 6 level (1222 C, `cand_table.txt` second half) the same pattern: C1 to C3, C7 change nothing on the nominal plant (13.64 h), C4/C9 save 0.33 h, C5 lengthens it by 2.2 h and adds 4 firing trips; `high` changes from refused to accepted in 7 of 10 candidates and `low` in 3, as-run stays stopped by reach (9.98 h) in all.

### The 26 e3q presets (5 seeds each, 390 runs per candidate)

Run once per candidate with the sim's own table (`e3q_full_*.txt` not kept, the comparison is in this section). C0 passes its 4450 checks.

| cand | mean run change per run | best / worst | new refusals | newly accepted | guard trips in firings | checks failing |
| --- | --- | --- | --- | --- | --- | --- |
| C1 min 60 | -0.25 h | -3.0 h / +0.5 h | 0 | 4 | no change in the 74 comparable firings | 257: 207 are the tests that pin "the dwell lasted the 90 min minimum", 50 are other pins to today's behaviour (counts of fired runs Accept would refuse, "a budget dwell ... relay skipped"); not examined one by one |
| C9 min 45, win 60, per-zone | -0.69 h | -4.3 h / +0.6 h | **81** | 3 | - | 379, including 5 aborted runs on `small_tau60_pwr1p5` (0 today) |

C1 on the e3q firings: 11 of 74 comparable firings have a larger overshoot by 0.06 to 0.15 C (sub-0.5 C, ignored by your rule), 2 a larger undershoot by 0.06 and 0.14 C; no trip changes.

## 4. Verdict against your rule

| candidate | hours | worse by more than 0.05 cone | new refusal | guard trip | disturbed run |
| --- | --- | --- | --- | --- | --- |
| C1 min 60 | 0 on ownerkiln (3 of 4), 0.25 h e3q, `low` newly accepted | none (identical results where it changes nothing) | none | none | stops at 1:27 AM on the real series but the middle is 5.3 % high |
| C2 min 45 | same | none | none | not run on e3q | stops 1:22 AM, middle +6.4 % |
| C3 min 30 | - | high changes 0.55 / 1.56 | none | 4 trips on `high` | - |
| C4, C5, C6, C10 (windows) | small | 0.53 to 0.56 on `high` | on `high` or as-run | C5: 4 at cone 6 level | - |
| C7 (5 %) | - | 0.19 on as-run | none | none | - |
| C8, C9 (per-zone) | small | 0.22 nominal (C8), 0.24 to 0.75 as-run (C9) | 81 on e3q (C9) | none | - |

Only C1 and C2 pass the letter of the rule, with nothing saved on the owner kiln's plants. I therefore report: **no candidate in this set shortens the autotune dwell without a price in the simulated plants.** The hours are in a different place: the dwell on the ownerkiln plants stops when the slow middle zone's stationarity and convergence tests pass (110 to 240 min), not at the 90 min minimum.

## 5. What the data do not say

- The rolling-window and per-zone candidates were meant to rescue a disturbed run; on a plant with no disturbance they add refusals (as ATSETTLE found for its rolling window), and the disturbed case itself was not simulated. On the real series they would stop only after the disturbance has left the window: 45 to 60 min after 1:52 AM, i.e. at 2:40 to 3:00 AM, which is later than the 1:27 AM stop of the 60 min minimum.
- Unsoaked kiln called soaked: C1 gives `low` an accepted result at 60 min whose middle K is 5 % below the 90 min window's (K 4031 against 4246), the K bias the study was told to avoid.

## 6. Method and limits

- Hooks and builds: `sim_tube_study` and `sim_realexec` built with the hook patch through `build_host_tests.ps1` (the gated path); the build's own run step of `sim_tube_study` reported a run failure that I did not investigate; the rows I used reproduce the ATSETTLE baseline, and e3q with hooks compiled in passes 4450 of 4450.
- Plants: `ownerkiln` brackets low / nominal / high / as-run as `ownerkiln_rows.py` (not the `ownerreal` fast / nominal / slow variants), current sensors on, one deterministic draw per row. Seeds: the e3q presets carry 5 seeds; the ownerkiln rows have none to vary in this harness. The task asked for at least 5 seeds where noise is random: done for e3q only.
- Not done: the large one-zone plant (`--zones 1`), a simulated disturbance like the real one (needs the corrected noise model of the cphold worktree injected into the autotune harness), heat-balance start of the dwell during the settle, running the relay test before the hold is soaked and refining K from its mean duty, tolerance 3 %, e3q for C2 to C8 and C10, K / tau / dead time / gains by candidate beyond the stored K (gains Kp, Ti are in `cand_all.csv` per row), the `low` plant's firing (no accepted result in C0), seeds on the ownerkiln plants.
- Real-log replays use the readings log as written at 03:00 AM; reference values will move with more data. The port of the fit (`fit.py`) reproduced the nonsense value you saw; its stationarity floor assumes a checkpoint tau of at most 1000 s (the true value is not in the log).
- Q1 uses the executor harness's firing with edited stored results, not a new autotune per perturbation, so tau, dead time and gains are unchanged in those rows by construction.

## Reproduce

Apply `data/atdwell/prototype_hooks.patch.txt` to a worktree, build `sim_tube_study|sim_realexec|sim_at_e3q` with `build_host_tests.ps1 -OutDir <d>`, run `cand.py` (ownerkiln rows per candidate), `cand_parse.py` and `cand_tab.py` (tables), `q1.py <plants> 2,5,10,15 14,15,16 <csv>` (hold-duty perturbation), `q2.py`, `q3.py` (real-log replays; set the log path in `load.py`), and the sim_at_e3q exe with `KILN_ATD_*` set for the e3q comparison. Recommended change as patch text (not applied): `data/atdwell/recommended_change.patch.txt` (the 90 min minimum becomes 60; the planning and guard budget constants use the same macro and shift too).
