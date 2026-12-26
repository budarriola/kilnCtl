# ATDWELL2: a second chance for the autotune dwell stop rule, and an early relay

Study of 2026-12-26, measurement only, nothing shipped. No kiln was contacted. The real run's log (`logs/kiln_runs/autotune_2026-12-25/readings.csv`) was only read, at 3:24 AM local, while it was still being written. Follow-up to `docs/sim/ATDWELL_STUDY.md` (same host builds and prototype hooks, plus the new ones listed in section 6). Data, scripts and patch texts are in `docs/sim/data/atdwell2/`.

## Answer in plain words

1. **Candidate A (second chance on the last 60 min after 120 min of dwell) qualifies, and is the only one that does.** Today's rule runs first and is unchanged. Only if it fails after 120 min of dwell do the same fit, stationarity and convergence tests run on the last 60 min alone, and only if every zone passes by one of the two routes, and a slow-trend floor holds, is the dwell accepted. Simulated, six draws per plant: it saves 0.3 to 0.9 h (mean 0.47 h over the owner-kiln plants and both levels) without disturbance, 0.3 to 1.3 h (mean 0.79 h) with a disturbance like the one of 1:34 to 1:52 AM, and turns 16 of the 22 disturbed runs that today's rule refuses (it runs to the 4 h limit; 5 of the other 6 are as-run at cone 6, stopped by reach) into accepted ones with gains within 3 % of the undisturbed run. Over 110 paired runs it never lengthened one and never turned an accepted run into a refusal; guard trips in the firings did not change; no cone error is worse than today's by more than the noise band.
2. **Real log (measured data, replayed through a port of the rule):** A with 120 min and 60 min would have accepted at **2:41 AM** (130 min of dwell samples after the 12:24 AM dwell start), with hold duties top / middle / bottom 0.739 / 0.325 / 0.843 (130 samples-minutes of dwell; the log has poll gaps, so the clock reads 2:41), which are -1.7 / +1.4 / +0.3 % from the final values in the log as read at 3:24 AM (0.752 / 0.320 / 0.841). Today's rule had still not accepted at 3:24 AM (the middle zone fails). A with 150 min would have accepted at 3:24 AM.
3. **What does not hold up:** "never lengthens a run" holds on the owner-kiln plants (0 of 110) but not on the 759 e3q preset runs: 2 runs (one preset, two seeds) end 0.4 h later, because the earlier acceptance leaves time for a relay test that today's rule skips for lack of time (the run then has a relay result in place of a dwell-only one). And A fails 6 of the 4448 e3q checks (4 pins to today's behaviour, 2 closed-loop quality gates on the one-zone `size_20min_1z` preset by a small margin, 1.519 against 1.5 and 0.80 against 0.5 in its fit-failure variant). Those pins and gates need a ruling or a re-pin.
4. **Candidate B (relay early, 30 or 45 min) does not qualify; C (A plus B) inherits that.** B saves a lot (1.1 h mean on the ownerkiln plants, up to 2.9 h; 0.7 to 1.1 h on the one-zone plant) and its cone errors are inside the noise band, but on the e3q presets it makes 87 of 759 runs end with a refused result (kind 4) where today's rule gives gains, or, if it falls back to a Quick result from the early mean, it fails 68 e3q accuracy checks; the middle zone's K is 7 to 11 % below the 4 h-dwell value (a slow zone is not soaked after 50 min of dwell and the relay's own mean duty does not correct that). Details in section 4.
5. **Recommendation:** ship A at 120 min / 60 min as patch text `recommended_change.patch.txt` after the coordinator rules on the 6 e3q checks. Not B, not C. The 16 h cap and the settings-free wizard use are unchanged (all constants, no setting).

## Measured and simulated are kept apart

| item | source |
| --- | --- |
| duty series of the dwell of 2026-12-26, replay of rules, final values | **measured**, owner's 3-zone kiln, log read only (port of the firmware fit, `fit.py`, not the firmware) |
| noise band, candidates A / B / C on ownerkiln plants, one-zone plant, disturbed runs, e3q presets | **simulated**, host sim, not kiln-verified |
| the disturbance itself | **simulated**: a shape taken from the stated numbers (top zone, 18 min, steps up to 15 C, mean 3 to 4 C, lasting 2 C step), not a recording; the real one also moved the middle zone's duty by 8 % (box opened), not modelled |

## 1. Noise band (today's rule, C0, no candidate)

Harness variation added, default off (`KILN_ATD_SEED`, `KILN_ATD_T0OFF`, `KILN_TUBE_PWR` / `RX_PWR_X`): per seed a start temperature 0 to 3 C above ambient, the power scaled by +/-2 % (a mains variation of +/-1 %), and another draw of the 0.3 C reading noise (the same factors in the autotune and in the firings). Seed 0 is the old deterministic row; seeds 1 to 5 are the variation. Six draws per plant and level (`results/noise_band_compact.txt`; sd = population standard deviation over the six; the cone columns are the sd of the per-row mean absolute cone error over the zones, accepted rows only):

| plant, level | accepted | run hours | dwell min (range) | K sd % bot / mid / top | cone 04 sd | cone 6 sd | cone 10 sd |
| --- | --- | --- | --- | --- | --- | --- | --- |
| nominal, default | 5/6 | 14.80 sd 0.65 | 168 (100..240) | 1.3 / 3.6 / 1.3 | 0.01 | 0.02 | 0.07 |
| nominal, cone 6 | 4/6 | 14.59 sd 1.10 | 187 (100..240) | 0.8 / 5.4 / 1.0 | 0.01 | 0.02 | 0.20 |
| low, default | 3/6 | 15.15 sd 0.40 | 217 (160..240) | 1.2 / 0.8 / 1.0 | 0.02 | 0.28 | 0.00 |
| low, cone 6 | 4/6 | 15.47 sd 0.62 | 194 (140..224) | 1.7 / 2.7 / 0.9 | 0.06 | 0.30 | 0.01 |
| high, default | 3/6 | 15.29 sd 1.11 | 166 | 0.3 / 1.2 / 0.1 | 0.01 | 0.13 | 0.37 |
| high, cone 6 | 4/6 | 13.64 sd 1.04 | 173 | 1.4 / 2.2 / 1.1 | 0.03 | 0.26 | 0.95 |
| as-run, default | 5/6 | 13.69 sd 0.55 | 217 | 0.9 / 1.1 / 0.7 | 0.18 | 0.39 | 0.47 |
| as-run, cone 6 | 0/6 | 9.84 sd 0.09 | stopped by reach | | | | |
| one-zone ownerkiln, default | 6/6 | 12.65 sd 0.56 | 92 (90..100) | 1.3 (one zone) | 0.00 | 0.15 | 0.04 |
| one-zone ownerkiln, cone 6 | 6/6 | 14.59 sd 0.16 | 90 | 1.3 | 0.00 | 0.06 | 0.14 |

Reading: the middle zone's K moves 3.6 to 5.4 % (sd) between draws on the nominal plant, the others 1 to 2 %; the run length moves 0.4 to 1.1 h and the dwell length 100 to 240 min from the draw alone, so a single row is useless for judging hours. Cone errors at cone 6 vary by 0.13 to 0.39 (sd) on `low`, `high` and as-run, by 0.02 on nominal. At cone 10 and on `high` and as-run the baseline cone error is -5 to -38 cones (the kiln cannot reach the profile at its maximum; baseline, not caused by any candidate), so those columns say little about control quality and move by whole cones with a 5 % change in K (seed 4 and 5 of nominal at cone 6 level: cone 10 error -2.1 and -6.0 against -7.1 and -7.1). Judgement below uses the paired difference per row against a band of max(sd of the base rows, 0.05 cone).

## 2. Candidate A (second chance, OR rule)

Prototype: `KILN_ATD2_D` (minutes of dwell before the second chance, 120 or 150), `KILN_ATD2_W` (window, 60 or 90), trend floor 3 % over 2 h (`KILN_ATD2_TREND`), floor span S = 0.3 x the checkpoint tau, 15 min to W/2. All-or-nothing: if any zone fails both routes, today's per-zone state is restored and the dwell goes on, so the stop can only come earlier. Patch text of the prototype: `prototype_hooks_atdwell2.patch.txt` (it also contains the ATDWELL hooks). The production form (constants, no environment) reproduced the prototype exactly on the 8 seed-0 rows of the four plants (8 of 8 identical hours, K, gains and cone errors).

Hours saved (positive = shorter than today's rule), mean over the six draws of each cell, ownerkiln plants nominal / low / high / as-run, both levels (as-run at cone 6 is stopped by reach in all rows: 0 change). A cell that includes a row that today's rule refuses (it ran the 4 h limit) counts that row against the earlier accepted one. Full rows: `results/verdict_clean_3zone.txt`, `results/verdict_disturbed_3zone.txt`.

| candidate | clean: mean of 7 cells (range) | disturbed: mean of 7 cells (range) | one-zone clean / disturbed | new refusals | longer runs | cells worse than the band | firing trips changed |
| --- | --- | --- | --- | --- | --- | --- | --- |
| A 120 / 60 | +0.47 h (+0.31 .. +0.86) | +0.79 h (+0.27 .. +1.31) | 0.00 / +0.24 h | 0 | 0 | 0 | none |
| A 150 / 60 | +0.29 h (+0.11 .. +0.58) | +0.61 h (+0.27 .. +1.09) | 0.00 / not run | 0 | 0 | 0 | none |
| A 120 / 90 | +0.13 h (0 .. +0.28) | not run | not run | 0 | 0 | 0 | none |
| A 150 / 90 | +0.13 h (0 .. +0.28) | not run | not run | 0 | 0 | 0 | none |

One-zone plant: today's rule already stops at the 90 min minimum (6 of 6 clean draws), so A cannot save anything clean; with the disturbance it saves 0.48 h at the default level (0 at cone 6 where today's rule still accepted at 90 min).

Per zone, K / tau / dead time / gains change (mean percent change against today's rule, rows accepted in both; `results/params_clean_3zone.txt`): A 120 / 60 K bottom +0.4, middle -1.1 (nominal default) to -2.5 (cone 6 nominal, low), top +0.1 to +0.6; tau follows K; Kp +0.5 to +3 % in the middle zone; the dead time L is unchanged (0.0 %). That is inside the 1.3 to 5.4 % noise sd of the middle zone's K. Disturbed runs: K within 3 % of the undisturbed run of the same draw (`results/disturbed_k_vs_clean.txt`: A 120 / 60 -0.7 to -2.7 % middle, under 1.1 % elsewhere), against today's rule which refuses most disturbed runs.

Cone error: mean change of the per-row mean absolute error against today's rule, all within the band (largest +0.04 at cone 04 on `low` cone 6 with a band of 0.06; the cone 10 column moves up to -1.6 on nominal, in the good direction, in the unreachable region).

Accepted or refused (accepted rows out of six or five, today's rule then A 120 / 60): clean nominal default 5 to 6, cone 6 4 to 5, low 3 to 5 and 4 to 5, high 3 to 5 and 4 to 6, as-run 5 to 6; disturbed (five draws) nominal default 2 to 5, cone 6 0 to 5, low 1 to 5 and 2 to 5.

e3q presets (759 run lines, 26 presets, five seeds each, `results/e3q_compare.txt`): A 120 / 60 changes 43 runs, 41 shorter (mean -0.65 h over the changed runs, best -1.20 h, mean over all runs -0.04 h), 2 longer by 0.4 h (explained in answer 3), no state change (no new abort), no new refusal; 4442 of 4448 checks pass. The six failures: `asym_unc_toploss` "exactly 2 fired runs Accept would refuse (got 1)" (two lines of the same kind), `k_shift asym_unc_toploss K_i has a hit` and `k_shift size_3h_3z_b20@fitfail e3y_settle_excess has a hit` (a listed shift now resolved: remove the entry), `size_20min_1z e3y_p2p_excess 1.5191 within its gate 1.5000` and `size_20min_1z@fitfail e3y_mean_hi 0.8034 within its gate 0.5000` (quality gates of a closed loop firing with the changed result). The last two are the ones that need a look; they are on the small one-zone preset and the first is 1.3 % over its gate. Not examined further.

### Replay of A on the real log (measured data)

Zones in the log: z0 top, z1 middle, z2 bottom. Dwell clock start 12:24 AM; log read at 3:24 AM (1023 samples, 170 min); disturbed top samples excluded from the final values (rule of the ATDWELL study). `results/replay_A_real_log.txt`, script `replay_A.py` (uses the port `fit.py` of the firmware's fit; its stationarity floor assumes a checkpoint tau of at most 1000 s, which the log does not contain).

| rule | first accepting check | hold duty top / middle / bottom | against final (last 30 min) |
| --- | --- | --- | --- |
| today's rule | none by 3:24 AM (middle fails; top and bottom pass) | | |
| A 120 / 60 | 2:41 AM (130 min of dwell, 50 min after the disturbance end) | 0.7389 / 0.3248 / 0.8429 (top and bottom by today's fit, middle by the window) | -1.7 / +1.4 / +0.3 % |
| A 150 / 60 | 3:24 AM (170 min) | 0.7406 / 0.3206 / 0.8419 | -1.5 / +0.1 / +0.2 % |
| A 120 / 90, A 150 / 90 | not accepted by 3:24 AM | | |

Final values in the log now: 0.7519 / 0.3204 / 0.8405 (mean of the last 30 min), 0.7494 / 0.3206 / 0.8386 (last 60 min). The middle zone's trend is still negative, so these will move; the replay says what the rule would have done, not what the true asymptote is.

## 3. The one-zone plant

The true one-zone variant of the owner kiln (`--zones 1 --tc mid`, three sections on one relay and one thermocouple, `docs/sim/OWNERKILN_MODEL.md`) is the large one-zone plant of this study; the e3q presets add `size_20min_1z` (small). Today's rule stops at the 90 min minimum there, so the only hours to win come from B (section 4). With the disturbance (zone 0 disturbed, five draws) A saves 0.48 h at the default level and 0 at cone 6, no refusal, cone errors unchanged (`results/verdict_disturbed_onez.txt`).

## 4. Candidate B (relay early) and C (A plus B)

Prototype: after 30 or 45 min of dwell, every 10 min, the relay starts when every zone's last 20 min mean duty differs by under 5 % from the 20 min before it (for 30 min only 10 min of "before" exist); the relay is centred on the recent 20 min mean (not the fitted asymptote); if the relay cannot be sized on that centre (the high-level duty plus the minimum step would pass 1) the dwell simply goes on under today's rule. After the relay, each zone's hold duty is taken from the relay's own mean delivered duty over whole cycles (first to last rising edge), corrected for the mean offset of the reading from the target (the loss model's slope du/dT) and for the remaining trend (slope / k'), then K and the two-point loss model are recomputed from it.

**What happened.** Starts: the relay started early in 6 of 6 draws on `low` and on nominal at the default level, 3 of 6 on nominal at cone 6, 6 of 6 on the one-zone plant, and 0 of 6 on `high` and as-run (centre too high to size: dwell continued, result identical to today's, so no loss there). Hours saved (mean of 7 cells): B 45 +1.06 h clean (up to +2.58, B 30 +1.23 h, up to +2.91), +1.15 h disturbed, one-zone +0.72 h clean and +1.08 h disturbed; C (A 120 / 60 plus B 45) +1.44 h disturbed (A fills in where B cannot start). Cone errors inside the band in every cell, no new refusal and no trip on the ownerkiln plants.

**What it costs.**

- K bias in the slow zone: against today's rule the middle zone's K is -7.1 % (nominal default), -6.5 % (cone 6), -9.0 % (`low` cone 6), +17.3 % (`low` default, large scatter); against the K of a forced 4 h dwell (`results/k_vs_4h_dwell.txt`, three rows) -11.4 % and -10.6 % on nominal, while today's rule is -4.3 % and A -5.5 %. The correction by offset and trend does not remove the part of the middle zone's duty that is still falling after 50 min of dwell (the relay lifts that zone's mean temperature error, but the slow load mass is not in its reading slope). The ATDWELL Q1 table says a 5 to 10 % error on one zone's hold duty costs 0.01 to 0.3 cone at cone 04 to 10 on the nominal plant, so this is inside the cone target but no longer inside the noise sd.
- Relay off centre (21 early starts, centre duty against the relay's own corrected hold duty): bottom -0.8 % mean (-6.6 to +1.9), top -0.6 % (-3.1 to +2.5), middle +6.0 % (-2.8 to +40.1): the slow zone's recent mean is still well above its settled value when the relay starts, and in the worst draws the centre is far off. Where the centre is too high for the relay's duty headroom (`high`, as-run, the nominal plant at cone 6 in 3 of 6 draws) the relay is not started and the dwell continues as today (the fall-back works, results identical to today's).
- On the e3q presets: with the policy "a relay that ends without a finished result refuses" (the safe one, because the early mean is not a soaked value) **87 of 759 runs end with a refused result** (261 zone checks "finite gains ... never a refusal after a measured dwell"), mostly runs that today give a Quick result because the relay stops at its limit; with the policy "Quick result from the early mean" no refusal remains but 68 other e3q checks fail (K_i accuracy gates such as 0.0551 against 0.0500, the 90 min minimum pins) and 33 runs get the MISMATCH flag (the measured hold duty differs from the model's by more than 15 %). The mean saving on e3q is 0.59 h over all 759 runs (0.91 h over the 492 changed runs, best -3.2 h, 29 runs up to 0.3 h longer).
- Disturbed runs: B starts its relay before the 60 to 80 min disturbance, so the disturbance lands in the relay phase; the result is accepted in all draws where the relay started, with the K bias above (`results/params_disturbed_3zone.txt`).

By the rule (adds no refusals) B fails on the e3q presets (87 refused) or fails the K accuracy gates; C fails the same way because every run B starts is B's. Neither is recommended.

## 5. Verdict against the rule

| candidate | saves time on disturbed or owner-like plants | cone error within max(noise sd, 0.05) | no new refusal or guard trip | qualifies |
| --- | --- | --- | --- | --- |
| A 120 / 60 | yes (+0.47 clean, +0.79 disturbed, real log 2:41 AM) | yes, 0 of 14 cells worse | yes on the owner plants (0 of 110 paired runs); e3q: no refusal, no abort, 2 runs 0.4 h longer, 6 checks need a ruling | **yes, with the 6 e3q checks to rule on** |
| A 150 / 60 | yes, smaller (+0.29 / +0.61) | yes | yes | yes, smaller saving, same caveats |
| A 120 / 90, A 150 / 90 | little (+0.13) | yes | yes | yes but not worth it (real log: not accepted by 3:24 AM) |
| B 30 / B 45 | yes (+1.1 to +1.2 clean, +1.15 disturbed) | yes | no: 87 e3q runs refused, or 68 e3q checks fail with the Quick policy | **no** |
| C | yes (+1.44 disturbed) | yes | no (B's refusals) | **no** |

## 6. Method and limits

- Builds: `build_host_tests.ps1 -Only 'sim_tube_study|sim_realexec'` and `-Only sim_at_e3q` through the gate, from a scratch worktree at the ATDWELL commit with the ATDWELL prototype hooks (`atdwell/prototype_hooks.patch.txt`) applied plus: `sim_plant.c` variation hooks (`KILN_ATD_SEED`, `KILN_ATD_T0OFF`) and a windowed top-zone reading disturbance (`KILN_ATD2_DIST="zone,start_min,dur_min,amax,lastC,seed"`: raw reading higher by amax x u^2 (a draw per relay edge, largest step amax 15 C, mean about 4 C at 0.75 duty) while the zone's relay is closed, from start_min of dwell for 18 min, and a lasting two-level step of 2 C from start_min on; two-level shape as in `docs/sim/TCNOISE_STUDY.md` section 8), candidate A (`KILN_ATD2_D/W/TREND`), candidate B (`KILN_ATD2_B`, `KILN_ATD2_BTOL`, `KILN_ATD2_BQUICK`, `KILN_ATD2_KOFF`). All default off, MSVC-only. The built exes' own run step was stopped (by PID) after linking; the study runs were started separately. Baseline row C0 reproduced the ATDWELL baseline exactly (K 1214 / 4062 / 1115 nominal default).
- Runs: `run5.py CAND BRACKETS SEEDS OUTDIR` (autotune at both levels, h10 firings at cone 04, 6, 10 through the real executor harness, the gains of that autotune), `summ.py spread | cmp | verdict | params`, `e3q_cmp.py`, `replay_A.py`. Seeds: clean 0 to 5 on nominal, low, high, as-run, and on the one-zone plant; disturbed 1 to 5 with the disturbance start at 60, 65, 70, 75, 80 min of dwell for seeds 1 to 5 and the disturbance's edge draw = the seed. e3q: the suite's own 5 seeds per preset, one run per candidate (deterministic). The disturbance start is a number of seconds into the dwell clock, set by the engine through a global.
- Disturbed comparison rows (`new accepts`): a row refused by today's rule that A accepts is counted as hours saved against the 4 h-limit run; cone errors are compared only on rows both accept, so the cone columns say nothing about those rows' quality (their K is close to the undisturbed K, section 2).
- "Guard trips": firing guard trips (cone 04, 6, 10) and trips during the autotune. The `high` plant has 4 to 8 firing trips at cone 6 in rows that both today's rule and A accept: baseline, not caused by A.
- Not done: the sim_at_e3q presets under the disturbance (the disturbance hook is in the tube-study harness only); B with the trend correction switched off or other tolerances (`KILN_ATD2_BTOL`, tested only at 5 %); the relay test started at 30 min on the e3q presets (B 30 only on the ownerkiln rows); A 150 / 60 and the 90 min windows on the disturbed and e3q runs; plant truth for K (the table "K id / true" is not printed by the harness part used, so the K bias in section 4 is against the 4 h dwell fit and against today's rule only); a re-check of the 6 failing e3q checks one by one.
- Limits: the real-log replay uses a port of the rule, not the firmware, at 10 s samples, on a log still being written; the real disturbance is not reproduced (box opened, the middle zone moved too); the one-zone plant is the owner kiln as one zone, not a measured one-zone kiln; all hours are in a simulation whose cold first response is about 3x too fast (`project_real_kiln_measured_2026_12_19`: the real kiln is slower, so the real relative dwell saving is probably smaller); the cone errors at cone 10 and on `high` / as-run are dominated by reach, not control.

## Reproduce

Apply `data/atdwell2/prototype_hooks_atdwell2.patch.txt` (it contains the ATDWELL hooks too) to a worktree at the ATDWELL commit, build `sim_tube_study`, `sim_realexec` and `sim_at_e3q` with `build_host_tests.ps1 -OutDir <d> -Only <name>`, set `ATD_BUILD=<d>` and `ATD_OK=<path of docs/sim/data/ownerkiln/ownerkiln_rows.py, with ATD2 lines kept in AT_KEEP>` and run `run5.py`. The recommended change as patch text, not applied: `data/atdwell2/recommended_change.patch.txt` (candidate A, 120 min, 60 min window, 3 % floor; the fit gets a range variant so the window is fitted without moving data).
