# ATOK2: why the all-zones autotune on ownerkiln2 ends without gains, and what helps

Study of 2026-12-26, measurement and patch text only, nothing shipped. No kiln access of any kind. Real-run facts come from the read-only log `logs/kiln_runs/autotune_2026-12-25/` (firmware 5fed8ab5c). Everything else is host simulation on plant `ownerkiln2` (commit 3e6c0599b = cherry-pick of d5ee04643) on origin/dev 0163f1ad4. Second-chance rule: C:\wt\skipdwell_lxa5ff at 3876a10b1 for the runs, 04363923f (newer) for the trace analysis only; the new floor was not built.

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
| dev tip plus second chance 3876a10b1 | identical to dev tip | identical |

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

Built rule (3876a10b1) gives no change in the sim (rows above). The newer floor (04363923f) was not built. On the real run's middle zone, three views of the same dwell (dwell start taken as 38300 s of the log, 10 h 38 min; `mid_trend_real.txt`, script `mid_trend.py`, readings.csv at 10.8 s):

| window end (min of dwell) | commanded duty trend %/2 h | relay-on fraction trend %/2 h | mean commanded / on |
| --- | --- | --- | --- |
| 100 | -26.3 | -18.4 | .331 / .354 |
| 120 | -9.2 | +1.0 | .323 / .345 |
| 150 | -0.3 | -5.0 | .321 / .343 |
| 170 | -0.9 | +7.3 | .321 / .346 |
| 190 | -1.6 | +4.1 | .320 / .342 |
| 210 | -7.2 | -34.0 | .318 / .333 |

Judgement: the **commanded duty is the reliable view**. It is continuous (PID output, 10 s) and its 60 min trend is within -0.3 to -1.6 %/2 h between 150 and 190 min, under the 3 % floor. The relay-on fraction from 10 s polls has a standard error of about 7 % of the level per hour (0.35 mean, 330 samples), so its trend scatters +/-5 to 7 % even when nothing moves; the 40 s delivered trace aliases the same way and is not a trend measurement. The -10 to -18 % seen on the delivered trace is that noise, plus real steps at 60 to 80 min (commanded .346 to .315) and after 200 min (.309 to .286, end of the log).
So a rule fitted to the **commanded duty** (or to whole latched heater cycles) over the last 60 min would have accepted the real run between about 120 and 190 min, with the middle zone at .320 to .323 against .31 to .29 later (3 to 8 % high for the middle zone only; bottom and top flat). It stays safe against a creeping zone because a real creep moves the commanded duty by the same amount (the integral must follow it). Caveats: only one run; the window ends at 100 and 210 min fail by real steps, so the rule needs the 3 % floor and a minimum of 120 min; not built or run on e3q, so the two gates (asym_unc_toploss K_i, small_tau60_pwr1p5@fitfail e3y_over_worst) are untested with this variant. Recommendation: build the trend on the commanded duty and re-run the e3q gates before landing.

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
| second chance 3876a10b1, any of the above | no extra row | - | - | - |

(d) The simplest finding: the dwell acceptance, not the band alone, decides. With the band at 3.0 the dwell stops at its 90 min minimum on 7 rows and runs the 4 h limit on 11. The same dwell on the real kiln was ended by the 4 h limit "not soaked" after the 2 h entry. A recommended pair, both small: (1) the commanded-duty second chance above, (2) the 3.0 C band as a second tier, after the e3q ruling. Only (1) has real-run evidence.
The default 90-min stops in the sim are suspicious: the middle zone still falls 0.04 duty/h at that point (K of the middle zone 2350 against 1200 for the others); the firings are still accurate, so the stop is not wrong in effect, but it is not proof of a soaked kiln.

## Method and limits

- Builds: `build_host_tests.ps1 -Only 'sim_tube_study|sim_realexec|sim_at_e3q'` into private dirs under C:\wt\atok2_scratch (deleted at the end): b0 dev tip, b_sc second chance, b_old = dev tip with the autotune_* files of 5fed8ab5c restored (profile_executor and thermal_guard kept at tip: reversing them did not compile), b1/b2 with the prototype hooks. Hooks (default off, host only, in `data/atok2/atok2_proto_hooks.patch.txt`): KILN_ATOK_BAND, KILN_ATOK_BAND_W / _T, KILN_ATOK_TI, KILN_ATOK_TIKEEP, KILN_OK2_OFFADD. The hook patch is not applied to the commit; it is text only. Scripts in `data/atok2/*.py` use absolute scratch paths (C:/wt/atok2_scratch, C:/wt/atok2_833emw) and need editing to rerun.
- Run per row: 4 s autotune; firings (sim_realexec, h10 profiles 14 and 15) with the autotune's own gains on the same plant. Cone 10 not run. 3 power variations are not independent seeds; the stop rule differs by row at 2 % power (p102 fails where v0 passes), so single rows prove little.
- The e3q comparison (data/atok2/e3q/*_partial.txt) stopped before the gate verdict (process ended early); only the per-preset end lines of the first seed (26 presets) were compared. No gate verdict, no pass/fail count, no check on the 759 run lines. Not done: a negative test of any check (none added); the one-zone presets of e3q.
- Sim is about 3x too fast on the cold first response and its middle zone settles slower than the real kiln: sim hours are not predictions. Real-run numbers (settle table, trend table) are measured from the log; the dwell start (38300 s) is read from the log phase column and the dwell clock of the engine may differ by minutes.
- Hash citations: 5fed8ab5c (real run firmware), 0163f1ad4 (dev tip used), 3e6c0599b (ownerkiln2, cherry-pick of d5ee04643), 3876a10b1 (second chance built), 04363923f (newer floor, analysis only). Source byte checks: the AZ_BAND_C = 1.5, AZ_BAND_SAMPLES 30, AZ_SETTLE_MAX_SAMPLES 1440 values were read from autotune_engine_internal.h in both 5fed8ab5c and the tip (identical); BOOT_PI constants from autotune_boot_pi.h.
