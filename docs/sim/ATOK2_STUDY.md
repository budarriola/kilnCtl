# ATOK2: why the all-zones autotune on ownerkiln2 ends without gains, and what helps

Study of 2026-12-26, measurement and patch text only, nothing shipped. No kiln access of any kind. Real-run facts come from the read-only log `logs/kiln_runs/autotune_2026-12-25/` (firmware 5fed8ab5c). Everything else is host simulation on plant `ownerkiln2` (commit 26822c6f5) on origin/dev 0163f1ad4. Second-chance rule: the ATDWELL-A branch, first build for the runs, its fix round (newer) for the trace analysis only; the new floor was not built.

## Answer in plain words

1. **Why the sim never gets gains.** The run waits in the SETTLE phase until all three zones' 5 min mean reading is within 1.5 C of the test level (AZ_BAND_C). The middle zone sits 1.7 to 5 C ABOVE the level for the whole 4 h, because its neighbours heat it and its own bootstrap PI (Kp 0.0187, Ti 3600 s) lags the slowly falling hold duty (0.51 down to 0.32 over 4 h): an integrator following a ramp keeps an error of about drift / Ki = 0.03 duty/h / 0.0187 duty/h per C = 1.6 C. After 4 h the engine gives up ("no dwell result"). 24 of 24 rows (4 brackets x 2 levels x 3 power variations) end that way, middle zone out of band 3.9 to 4.0 h of 4.0 h.
2. **Real kiln versus sim.** Not the engine, not the gains. Engine of 5fed8ab5c rebuilt against the same plant gives the identical default-level rows (12.63 h, same settle, same reason; only the cone 6 level differs, 1040 to 1100 C instead of 981 C, because the planning rules came later). The harness uses the same bootstrap PI as the kiln: the real log shows bd_kp_effective 0.01873 on all zones = 1/(0.04 x 1335), the bootstrap start gain; the stored bench gains (Kp 0.0371) are never used in this run. The difference is the plant: in the real run the middle zone's duty flattened after about 1 h (0.42, 0.36, 0.34, 0.34, 0.34 per 30 min) and its offset fell below 1.5 C after 2 h, while in the sim it is still 2.4 C after 3 h. The real kiln also passed only barely (bottom sat at -1.3 to -1.5 C, the lower band edge, for hours). A band of 1.5 C is a coin flip on this kiln, not a rule it meets.
3. **What fixes it (in the sim).** A wider band (3.0 C) lets the run enter the dwell after 15 min instead of never. It then gives gains in 7 of 18 rows (all default-level rows except one power variation), run 10.2 to 11.0 h instead of 12.6 h with no gains; firings with those gains finish within 0.15 cone on cone 04 and cone 6 (as good as the foreign-gains rows of OWNERKILN2_MODEL.md). It does not work at the lowered cone 6 level (0 of 6 rows) and the other 11 rows still end "dwell at 4 h not soaked". **Not ready to ship**: 19 of 26 e3q presets change their end time or flags with it (comparison incomplete), and the dwell stop rule is the real obstacle (below).
4. **What does not help.** Shorter Ti in the settle (1800 to 600 s): overshoot to 959 to 964 C, and at 1200 / 900 s the run ends "element weak or dead". Lower default level (880 to 930 C): no settle either (0 of 9), and with the wide band at those levels the dwell never stops (0 of 9). The second-chance rule changes nothing on any of 54 rows here: it never gets a dwell that settles.
5. **Expected next real autotune** (estimates, not measured): with today's build about 14.7 h again (entry after about 2 h, dwell 4 h not soaked, relay skipped). With the second chance alone: the real duty replay accepts at 170 min (ATDWELL2 correction), about 13.5 h. With a wide band added: the dwell would start at the level instead of 2 h later, 11.5 to 12 h.

## Q1: where the run ends and why (measured on the sim)

`data/atok2/q1_base.json`, `q1_sc.json`, `q1_old.json`; script `q1.py`. Rows: brackets nom / low / high / asrun, default level and cone 6 level, power x1.00 / 0.98 / 1.02 (the harness has no seed knob; this is the small variation).

| build | default level rows | cone 6 level rows |
| --- | --- | --- |
| dev tip | 12 of 12: DONE 12.3 to 12.7 h, "did not settle within 4 h", no dwell, kinds REFUSED x3 | 12 of 12: level lowered to 980 to 984 C, 12.9 to 13.1 h, same end |
| 5fed8ab5c engine (autotune_* files reversed) | identical to dev tip, hour for hour | 11 of 12 same end; level planned 1029 to 1100 C, 3 rows "90 min dwell no longer fits 16 h" |
| dev tip plus second chance as first built | identical to dev tip | identical |

Settle phase, nominal default level (`settle_real_vs_sim.txt`; offsets are the 30 min mean of the raw reading minus 948.5 C, duty is commanded):

| half hour in settle | real bot / mid / top | real duty | sim bot / mid / top | sim duty |
| --- | --- | --- | --- | --- |
| 1 | -2.6 / +3.8 / +5.8 | .81 .36 .69 | +1.5 / +5.1 / +2.2 | .77 .42 .77 |
| 4 | -1.4 / +1.1 / -0.8 | .84 .34 .74 | -0.4 / +2.8 / +0.1 | .79 .36 .78 |
| 7 | 0.0 / +0.9 / -0.4 | .84 .32 .74 | -0.9 / +1.9 / -0.5 | .82 .32 .80 |

Per-zone out-of-band time (nominal default, 4.0 h settle): bottom 0.45 h, middle 3.92 h, top 1.06 h; end offset -0.8 / +1.9 / -0.5 C. Middle zone minimum offset over the whole settle +1.66 C. What holds it: coupling plus the integral lag above; feed-forward is off (bootstrap zones), no coupling correction (bd_coupling_correction 0 in the real log), minimum on-time not involved (duty 0.3).
Sensitivity: adding 1.5 C to the middle reading offset (hook KILN_OK2_OFFADD) still needs 3.75 h in the settle, so a reading offset alone does not explain the real 2 h; the sim's middle zone has a longer slow transient than the real one (plant error, cause not found; OWNERKILN2_MODEL.md already lists a missing slow mass).

## Q3: relay room and level

- Sim hold duty at explicit levels with the wide band, mean of the last 30 min (`room.py`): 948 C .77/.39/.77, 981 C .80/.45/.81, 1000 C .81/.49/.83, 1030 C .87/.48/.90. Room (1 - largest zone duty) 0.23 / 0.19 / 0.17 / 0.10. In the sim the relay ran and finished on every accepted row at 948 to 1000 C. So **on the sim relay room is not what ends the run**; at 1030 C the room is 0.10, the minimum amplitude, and the dwell did not stop.
- The real run's relay skip came from the top zone's fitted hold duty 0.96 (noisy top reading), not from the true duty (delivered about 0.80 / 0.34 / 0.83). The sim has no top-zone noise in these rows, so the skip is not reproduced here (limit).
- A level of 0.12 room (about 1000 C here) is above the default 948 C, so a "highest level with 0.12 room" rule would raise, not lower, this kiln's default. A lower default level does not give a faster or complete run: levels 880, 910, 930 C all end without a dwell (0 of 9) at the 1.5 C band and 0 of 9 at the 3 C band. Candidate (b) is rejected on this kiln by measurement.
- At the cone 6 request the level is planned to 981 C. With the wide band the dwell there never stops (0 of 6 rows ... 0 of 6 on high and as-run too), while the same level given explicitly (stated 981 C) is accepted at 90 min. So the planned-level path differs; not resolved (limit).

## Q2 / coordinator points: second chance and the real trace

Built rule (first build) gives no change in the sim (rows above). The newer floor (fix round) was not built. On the real run's middle zone, three views of the same dwell (dwell start taken as 38300 s of the log, 10 h 38 min; `mid_trend_real.txt`, script `mid_trend.py`, readings.csv at 10.8 s):

| window end (min of dwell) | commanded duty trend %/2 h | relay-on fraction trend %/2 h | mean commanded / on |
| --- | --- | --- | --- |
| 100 | -26.3 | -18.4 | .331 / .354 |
| 120 | -9.2 | +1.0 | .323 / .345 |
| 150 | -0.3 | -5.0 | .321 / .343 |
| 170 | -0.9 | +7.3 | .321 / .346 |
| 190 | -1.6 | +4.1 | .320 / .342 |
| 210 | -7.2 | -34.0 | .318 / .333 |

**[SUPERSEDED by ATDWELL2_STUDY section 10 (decoded delivered duty, the engine's own series): the second chance accepts the real run at 130 min, hold duty 0.7988 / 0.3384 / 0.8390. The judgement and the accept minutes below are for the commanded duty and the 10.8 s polls, which the engine does not fit.]** Judgement: the **commanded duty is the reliable view**. It is continuous (PID output, 10 s) and its 60 min trend is within -0.3 to -1.6 %/2 h between 150 and 190 min, under the 3 % floor. The relay-on fraction from 10 s polls has a standard error of about 7 % of the level per hour (0.35 mean, 330 samples), so its trend scatters +/-5 to 7 % even when nothing moves; the 40 s delivered trace aliases the same way and is not a trend measurement. The -10 to -18 % seen on the delivered trace is that noise, plus real steps at 60 to 80 min (commanded .346 to .315) and after 200 min (.309 to .286, end of the log).
[Superseded, see above.] So a rule fitted to the **commanded duty** (or to whole latched heater cycles) over the last 60 min would have accepted the real run between about 120 and 190 min, with the middle zone at .320 to .323 against .31 to .29 later (3 to 8 % high for the middle zone only; bottom and top flat). It stays safe against a creeping zone because a real creep moves the commanded duty by the same amount (the integral must follow it). Caveats: only one run; the window ends at 100 and 210 min fail by real steps, so the rule needs the 3 % floor and a minimum of 120 min; not built or run on e3q, so the two gates (asym_unc_toploss K_i, small_tau60_pwr1p5@fitfail e3y_over_worst) are untested with this variant. Recommendation: build the trend on the commanded duty and re-run the e3q gates before landing.

## Q4: candidates

| candidate | accepted result | hours (accepted rows) | firing cone error | regressions |
| --- | --- | --- | --- | --- |
| today (band 1.5) | 0 of 24 | 12.3 to 13.1, no gains | n/a | - |
| (a) band 2.0 / 2.5 | 0 of 18 each | 13 to 16 | n/a | worse (dwell to the 16 h limit at 2.0) |
| (a) band 3.0 from the start | 7 of 18 (all default level, one power variation fails) | 10.6 to 11.0 | cone 04 -0.07/+0.03/-0.01, cone 6 -0.06/+0.12/-0.07 (nom); high cone 6 run 17.6 h, -0.04/+0.15/-0.07 | 19 of 26 e3q presets change end time or flags (first seed; run did not finish, no gate verdict); one-zone ownerkiln2: identical (10.62 vs 10.66 h, same gains) |
| (a) band 3.0 only after 1 h or 2 h of settle | 0 of 12 | 13.6 to 15.1 | n/a | worse: late entry never passes the dwell stop |
| (a2) shorter Ti 3000 to 900 s in settle | 0 | - | - | overshoot 959 to 964 C, "weak or dead" stop at 1200 / 900 s: rejected |
| (b) lower or room-based level | 0 of 18 | 11.5 to 14.6, no dwell | - | rejected |
| (c) relay-free dwell result (NORELAY, band 3) | 5 of 12 (same rows as with relay) | 9.95 to 10.4 (0.5 to 0.6 h shorter) | identical to the relay result, to 0.01 cone | the relay changed nothing here; on the real kiln it was skipped anyway |
| second chance, first build, any of the above | no extra row | - | - | - |

(d) The simplest finding: the dwell acceptance, not the band alone, decides. With the band at 3.0 the dwell stops at its 90 min minimum on 7 rows and runs the 4 h limit on 11. The same dwell on the real kiln was ended by the 4 h limit "not soaked" after the 2 h entry. A recommended pair, both small: (1) the commanded-duty second chance above, (2) the 3.0 C band as a second tier, after the e3q ruling. Only (1) has real-run evidence.
The default 90-min stops in the sim are suspicious: the middle zone still falls 0.04 duty/h at that point (K of the middle zone 2350 against 1200 for the others); the firings are still accurate, so the stop is not wrong in effect, but it is not proof of a soaked kiln.

## Method and limits

- Builds: `build_host_tests.ps1 -Only 'sim_tube_study|sim_realexec|sim_at_e3q'` into private dirs under C:\wt\atok2_scratch (deleted at the end): b0 dev tip, b_sc second chance, b_old = dev tip with the autotune_* files of 5fed8ab5c restored (profile_executor and thermal_guard kept at tip: reversing them did not compile), b1/b2 with the prototype hooks. Hooks (default off, host only, in `data/atok2/atok2_proto_hooks.patch.txt`): KILN_ATOK_BAND, KILN_ATOK_BAND_W / _T, KILN_ATOK_TI, KILN_ATOK_TIKEEP, KILN_OK2_OFFADD. The hook patch is not applied to the commit; it is text only. Scripts in `data/atok2/*.py` use absolute scratch paths (C:/wt/atok2_scratch, C:/wt/atok2_833emw) and need editing to rerun.
- Run per row: 4 s autotune; firings (sim_realexec, h10 profiles 14 and 15) with the autotune's own gains on the same plant. Cone 10 not run. 3 power variations are not independent seeds; the stop rule differs by row at 2 % power (p102 fails where v0 passes), so single rows prove little.
- The e3q comparison (data/atok2/e3q/*_partial.txt) stopped before the gate verdict (process ended early); only the per-preset end lines of the first seed (26 presets) were compared. No gate verdict, no pass/fail count, no check on the 759 run lines. Not done: a negative test of any check (none added); the one-zone presets of e3q.
- Sim is about 3x too fast on the cold first response and its middle zone settles slower than the real kiln: sim hours are not predictions. Real-run numbers (settle table, trend table) are measured from the log; the dwell start (38300 s) is read from the log phase column and the dwell clock of the engine may differ by minutes.
- Hash citations: 5fed8ab5c (real run firmware), 0163f1ad4 (dev tip used), 26822c6f5 (ownerkiln2); the second chance as first built and its newer floor (analysis only) were branch commits squashed into the ATDWELL-A landing. Source byte checks: the AZ_BAND_C = 1.5, AZ_BAND_SAMPLES 30, AZ_SETTLE_MAX_SAMPLES 1440 values were read from autotune_engine_internal.h in both 5fed8ab5c and the tip (identical); BOOT_PI constants from autotune_boot_pi.h.

## ATFINISH follow-up (2026-12-26): replay both views, entry rule, planned-level reason

Tree: a branch commit (dev tip 0163f1ad4 + ATDWELL-A fix round + the two study commits). Nothing in the firmware was changed by this round: the evidence below does not support a safe change that can be verified here. No kiln access.

**Correction (2026-12-26, `ATDWELL2_STUDY.md` section 10).** The replays of this section used the wrong series: the device trace holds `s_on` (the raw on fraction of each 40 s row), the stop rule reads `s_d` (the on-ticks of the trailing 60 s, one whole heater window). The trace was decoded back to the on-seconds of every 60 s window (residual 0.08 s per row) and the engine's s_d rebuilt; today's real C stop rule refuses at every check from 90 to 230 min on it (as the device did), and the second chance (3 % or 2 % floor) **accepts at 130 min** with hold duties 0.7988 / 0.3384 / 0.8390 (K_i 1156 / 2729 / 1101 against 1183 / 2725 / 1112 from the log). So "the second chance accepts nothing on the real run", "not decidable from the polls" and the commanded-duty accept minute below (160 to 190 min) are withdrawn; the commanded-duty table is kept as the measurement it was.

**1. Which duty series (replay of the real log, `data/atfinish/replay.py`, output `replay_real.txt`).** Dwell start 38300 s, trend = least-squares slope over the last 60 min carried over 2 h, as a percent of the window mean (floor 3 %).

| window end (min) | bottom cmd | middle cmd | top cmd | all three under 3 % |
| --- | --- | --- | --- | --- |
| 150 | +5.9 | -0.1 | +0.2 | no (bottom) |
| 160 | +2.3 | -2.0 | -0.0 | yes |
| 170 | +0.8 | -1.1 | +0.7 | yes |
| 180 | +1.4 | -0.4 | +1.7 | yes |
| 190 | +1.4 | -1.3 | +2.1 | yes |
| 200 | +0.5 | -3.1 | +1.8 | no (middle) |
| 210 | -1.4 | -7.0 | +0.8 | no (disturbance) |

[Superseded by ATDWELL2_STUDY section 10: the engine fits the delivered duty and accepts at 130 min.] On the COMMANDED duty the floor is met from 160 to 190 min (the bottom zone has a +20 %/2 h bump at 130 to 140 min, which is why the expected window starts later than the middle zone alone suggests). Commanded means: .75 / .32 / .84. The relay-on state of the 10.8 s polls (even as a 60 s boxcar, the nearest copy of the firmware's series) gives trends scattered from -43 to +36 %/2 h and means .79 / .34 / .83: the log cannot say what the firmware's own exact on-tick series did. Facts and limits:
- The firmware already uses the LATCHED series (`acc_on`: heater-on ticks per 10 s sample, 60 s trailing mean, `az_ws_feed`), not the commanded one. It averages exact ticks, so the 7 %/h poll noise belongs to the log, not to the engine. What the engine series does carry is one-tick quantisation of a 60 s heater window (1/60 = 1.7 % absolute per window). Estimated standard error of a 60 min slope carried over 2 h from that alone, if the quantisation did not average out: about 2.5 % of the middle zone's level (.34), 1.1 % of the others: so the middle zone could fail a 3 % floor on a flat kiln about a quarter of the time. Not measured (no tick-exact log exists); if the heater's duty accumulator carries the remainder between windows the figure is much smaller.
- Delivered runs above commanded by .03 to .04 on the bottom and middle zones (and not on the top): the heat that arrives is not the PID output. A rule on the commanded duty would describe the wrong K_i for those zones, so the level stays latched. A commanded trend would be safe as a SECOND test (a creep must move the command too), but it needs a new 60 min commanded store per zone (about 4 KB in the PSRAM workspace, no internal DRAM) and it does not rescue the two e3q gates, which fail because the earlier acceptance is genuinely less converged, not because of noise. Not built.
- Expected accept minute on the real log: 160 to 190 min of dwell on the commanded series (before the 210 min disturbance). **Superseded:** on the decoded delivered series the second chance accepts at 130 min (3 % and 2 % floor).

**2. Entry within 3 C when only the slow loop holds the zone (not built).** Sketch checked against the numbers: a zone enters if it has been within 3 C for 30 min, its 30 min temperature slope is under 0.5 C/h and its commanded duty trend is not rising, and only after 60 min of settle (so every preset that enters today in under an hour is byte identical). The study's own measurement is the reason it was not built: "a wide band only after 1 or 2 h" gave 0 of 12 gains on ownerkiln2 (the dwell then never stops, the middle zone's hold duty is still creeping 0.04 duty/h), and 3.0 C from the start changed 19 of 26 e3q presets with no gate verdict. The new rule would sit between the two, so it can only reproduce the 0 of 12. A change that cannot show a gain on the plant, and shifts e3q, is a risk with no verified benefit; the sim plant's middle zone is slower than the real kiln (OWNERKILN2_MODEL.md), so the real kiln may behave better, which is untestable here. The offset correction is small in any case: 3 C at 948 C is 0.33 % of (T_test - T_amb).

**3. Relay phase after the hold.** On ownerkiln2 the explicit 981 C run reached the relay at 38133 s and finished at 11.2 h (relay ticks 2119); room is 0.19 at 981 C (ATOK2 Q3). With a 120 to 190 min hold accept the relay would start at about 12.5 to 13.5 h of the 16 h; the relay needs 0.4 to 1.2 h, so there is room on time. If the relay is skipped the hold-only result is produced and saveable on request as today (unchanged). The real run's skip came from the noisy top zone's fitted hold duty 0.96, not from true room.

**4. Why the planned cone 6 level never stops (answer: not a bug in the planned path).** `data/atfinish/planned_vs_explicit.py`, nominal bracket, 3.0 C band hook (scratch build, not committed), same plant:

| | planned (request 1222 C, planned 981 C) | explicit 981 C |
| --- | --- | --- |
| u_cp at the checkpoint | .76 / .40 / .72 (checkpoint at a fraction of 1222 C, about 950 C) | .55 / .28 / .46 (about 740 C) |
| climb after the checkpoint | 29174 to 32761 s (1.0 h, only about 30 C) | 21774 to 31917 s (2.8 h, 240 C at the arrival rate) |
| duty in the dwell, bottom | .778 to .843 over 3.5 h (rising 8 %) | .823, .786, .784, .792 (flat) |
| duty in the dwell, middle | .498 to .362 (falling 27 %) | .544, .502, .475, .467, .456 |
| result | 4 h maximum, not soaked, 13.3 h | stop at 90 min, relay, 11.2 h |

The planned run starts its dwell 30 C above a level it had just held for 48 min, so the kiln's slow mass is not soaked: the duties creep for the whole 4 h and the stationarity test correctly refuses. The explicit run climbs for 2.8 h at the arrival rate and enters the dwell soaked. So the refusal is right for a not-soaked kiln, and the explicit run's 90 min stop is the suspicious one (the middle zone is still falling 0.04 duty/h, as ATOK2 noted). A possible remedy (not built): after a plan lowering, start the dwell clock only after a soak at the planned level of about the checkpoint's own lag, or plan the checkpoint hold at a lower fraction. It changes the planning rules and needs the e3q runs, so it is left for a ruling.

**5. Gates and checks.** Nothing was shipped, so no gate moved. The baseline build of this tree runs sim_at_e3q to the same two known failing gates (`asym_unc_toploss` K_i, `small_tau60_pwr1p5@fitfail` e3y_over_worst, see ROADMAP). The two gates still need a ruling. **Update (ATDWELL2 section 10):** the 2 % floor was run through the full e3q and does not clear them (it adds count-pin failures: exactly 1 fired run Accept would refuse, got 2, on two presets), and neither does a start at 150 min nor an acceptance at the second passing check in a row; the pins are not to be re-set upward, so the gates stay open.

**6. Expected hours of the next real autotune (estimate).** Entry about 2 h; on the real run's decoded delivered series the hold is accepted at 130 min (the second chance), about 13.3 h in all against the real run's 4 h refusal (about 14.7 h), if the next run behaves like the last until the 130 min check (the late disturbance of the real run started near 210 min).
