# ATSETTLE-REPLAY: the real autotune of 2026-12-25 replayed against a shorter settle, the dwell rules, a behaviour-based checkpoint hold

Study of 2026-12-26, measurement only, no shipped code change, no kiln access. One run of one kiln (the owner's 3-zone kiln, level 948.5 C): every number below is a replay of that one log, not a statistic. The log (`logs/kiln_runs/autotune_2026-12-25/`, read only) ends in "not soaked": dwell done, no result, relay skipped. Zones: top = z0 = MAX31856 channel 2, middle = z1 = safety thermocouple, bottom = z2 = channel 1. Clock times are UTC ("Z"); local time (PST) is UTC minus 8 h and is given in brackets where it helps. Scripts, decoded series and result text are in `docs/sim/data/atsettle_replay/` (set `KILN_RUN_DIR` to the run folder; the decoded series are included so the dwell and hold replays run without the log).

## Answers in short

1. **Timeline** of the 14 h 41 min run: candle 1 h 58 min (ramp 1 h 13 min, hold 45 min), climb to the checkpoint 3 h 20 min, checkpoint hold 52 min, climb to the test level 2 h 29 min, settle 1 h 59 min, dwell 4 h 03 min. Section 1 gives clock times and code.
2. **A shorter settle rule on the real settle:** the rule (after 20 min, every 5 min mean within 10 C of 948.5 C, every 10 min least-squares slope at most 3 C/h) would have ended the settle after **44 min** (07:08Z) with the engine's top reading as it is, after **43 min** judged on middle and bottom only, after **55 min** with the top averaged over whole heater windows and **69 min** with the raw top channel (raw, or raw averaged over heater windows). Today's rule ended it after 119 min (08:23Z). The top reading's 10 min slope cannot be judged (10th to 90th percentile -46 to +32 C/h against a limit of 3), so the "44 min" is a lucky draw of the top noise; middle and bottom alone give a usable entry at 43 min. Levels at entry in section 2; the stored level would have been 1.4 to 2.2 C above the stated one.
3. **Dwell from the earlier start:** today's stop rule accepts at no check (it refuses until the 4 h store is full, 11:02 to 11:28Z, "not soaked", same refusal as the real run). The rolling 90 min window accepts at **10:43 to 10:52Z**. The reviewed second chance (120 min, last 60 min, 3 % per 2 h) accepts at **10:28 to 10:44Z** with hold duties within -0.9 / +0.3 / +0.3 % of 0.7988 / 0.3384 / 0.8390 (K within 1 % of 1156 / 2729 / 1101). Time saved against the real end (12:26Z): **1 h 42 min to 1 h 58 min** with the second chance, 1 h 34 min to 1 h 43 min with the rolling window. The second chance from the real start (08:23Z) already gives 10:28Z, 1 h 58 min: **the earlier settle adds 0 to -15 min**, because the middle zone's duty is not flat for the fit before about 4.1 h after arrival, whatever the start.
4. **Checkpoint hold:** 52 min 24 s. The fitted hold duty of each zone is within 5 / 2 / 1 % of its final value from minute 30 / 39 / 44 (top), 37 / 43 / 46 (middle), 30 / 41 / 45 (bottom). A stop on "fit within 0.02 duty of the fit 10 min earlier" would have ended it at minute 37, with hold duties 0.015 / 0.011 / 0.017 above the final (2.7 / 4.9 / 2.6 %), inside the +-0.02 the plan needs. Effect on the plan in section 4.
5. **Climb:** no waiting the result does not need; the bottom zone is at full duty for 63 % of the first climb and 82 % of the second, and the sensors lag the setpoint by 12 to 18 C there. At most about 10 min in the first hour of the first climb (bottom duty 0.81).
6. **Ranking** in section 6. The only saving that moves the end of this run is the dwell second chance (ATDWELL-A, not on dev): 1 h 58 min. The shorter settle saves 50 to 76 min of settle but 0 min of the whole run. Recommended next package: land ATDWELL-A after the ruling on its two open e3q gates, then simulate early entry together with it.

## What is measured and what is simulated

| item | source |
| --- | --- |
| timeline, readings, duties, settle and hold replays, dwell replays of sections 1 to 4 | **measured** (real log, read only), replayed through Python ports of the firmware rules (`dwell.py`, `fitport.py`) |
| heater series for the dwell and hold | **decoded** from the 40 s device trace into the engine's own 60 s on-tick series (`docs/sim/ATDWELL2_STUDY.md` section 10, decoder in the ATDWELL-A package, not yet on dev when this was written, files `real_windows_decoded.csv`, `real_sd60_hold.csv` here) |
| statements "already holds in the simulated presets" | **simulated** by earlier studies (cited per row in section 6); not re-run here |
| the Python port | reproduces `ATDWELL2_STUDY.md` section 10 exactly for the dwell (hold duty 0.8215 / 0.2282 / 0.8431 at 90 min, 0.7988 / 0.3384 / 0.8390 and middle trend -1.1 % at 130 min); it does NOT reproduce the device's checkpoint decision (section 4) |

## 1. Timeline of the real run (Q1)

Status clock and trace clock agree to a few seconds (trace seconds + 21:44:52Z). `autotune_trace_end.csv` labels the settle from the hold-now event at 06:20:12Z; the status shows the dwell phase (settle and dwell are one status phase, `autotune_engine_allzones.c:1107`) from 06:24:15Z, which is the arrival time all earlier studies use. Settle length below is counted from 06:24:15Z (the trace label gives 2 h 03 min).

| phase | UTC | local | length | what ended it | code |
| --- | --- | --- | --- | --- | --- |
| candle: ramp at 80 C/h to 120 C, then hold | 21:44:56 to 23:42:55 (setpoint at 120 C from about 22:58) | 1:44 PM to 3:42 PM | 1 h 58 min (ramp 1 h 13, hold 45 min) | every zone within 3.5 C of 120 C with a 5 min change of at most 0.15 C/min, hold at least 10 min (rule H1a, shipped on the kiln); the cap is 60 min | `az_on_sample` calls `az_ws_candle_settle` and `profile_executor_at_end_hold`, `autotune_engine_allzones.c:1258`; constants `autotune_engine_internal.h:1130-1138` |
| climb 1 to the checkpoint level 717.2 C (0.75 of the span) | 23:42:55 to 03:03:17 | 3:42 PM to 7:03 PM | 3 h 20 min | the executor reached the checkpoint setpoint and began the hold | `AUTOTUNE_AZ_CP_FRACTION` `autotune_engine_internal.h:1142`; `az_on_sample` ph RAMP to HOLD `autotune_engine_allzones.c:1253` |
| checkpoint hold | 03:03:17 to 03:55:41 | 7:03 PM to 7:55 PM | 52 min 24 s | every zone's hold fit converged (lag test 2 % and two taus) at the once-a-minute check, not the 60 min cap; flags show no `cp_unconverged` | `az_hold_conv_tick` `autotune_engine_allzones.c:1365-1370` then `az_checkpoint_decide` `:1146`; `az_ws_hold_conv_step` `autotune_engine_allzones_fit.c:185`; `AZ_CP_*` `autotune_engine_internal.h:1205-1209` |
| climb 2 to 948.5 C | 03:55:41 to 06:24:15 | 7:55 PM to 10:24 PM | 2 h 29 min | hold-now at the test level (flag `climb_done`) | `az_enter_settle` `autotune_engine_allzones.c:1186` |
| settle | 06:24:15 to 08:23:32 | 10:24 PM to 12:23 AM | 1 h 59 min | the middle zone's 5 min mean came within 1.5 C from above (+1.49 C at the transition, bottom -1.48, top -0.4; all zones within 1.5 C for 5 min) | `az_settle_sample` `autotune_engine_allzones.c:1196`; `az_ws_band_step` `autotune_engine_allzones_fit.c:745`; `AZ_BAND_C`, `AZ_BAND_SAMPLES` `autotune_engine_internal.h:1224-1225` |
| dwell | 08:23:32 to 12:26:16 (store starts 5 min earlier, the in-band stretch) | 12:23 AM to 4:26 AM | 4 h 03 min | the 4 h store was full and the zones were not soaked: `not_soaked`, then no relay (no dwell result to centre it on) | `az_dwell_fit_step` `autotune_engine_allzones.c:1339-1360` (`dwell_n >= AZ_DWELL_N`, line 1354), `az_dwell_finish` `:1228-1236`; `az_relay_begin` `autotune_engine_allzones_relay.c:246-262`; `AZ_DWELL_N` `autotune_engine_internal.h:1237` |
| total | 21:44:56 to 12:26:16 | | 14 h 41 min | | cap 16 h `AUTOTUNE_AZ_RUN_CAP_S` `autotune_engine_internal.h:1153` |

The settle at the real kiln: at arrival the three zones read -5.5 / -3.7 / -12.4 C (top / middle / bottom); after 30 min the top and middle were +5 / +4 C and the bottom -4 C; the bottom needed 2 h to come within 1.5 C, the middle (from +4 C) 2 h as well. The middle zone entered the band by 0.01 C (its 5 min mean was +1.49 C), a sub-0.1 C difference in the reading would have moved the transition by 5 min.

## 2. The shorter settle rule replayed on the real settle (Q2)

Rule (`ATSETTLE_STUDY.md` section 6, patch `data/atsettle/recommended_change.patch.txt`): from 20 min after arrival, every zone's 5 min mean within 10 C of 948.5 C and every zone's 10 min least-squares slope at most 3 C/h (either sign). Replayed on the log's 10 s readings with time-based windows (`settle.py`). Entry = the first 10 s step where it holds. "Engine reading" is `zN_temp_c` of the log (the lag-compensated reading the engine uses, which makes the top's steps about 2.5 times larger than the raw ones, `TCNOISE_STUDY.md` section 7); "raw" is the channel (ch2, safety, ch1); "window" = the top zone averaged over whole heater windows (rising edge to rising edge of its relay, about 66 s) before the 5 min mean and the slope.

| top reading | zones judged | entry (after arrival, UTC) | top: level C / slope C/h | middle | bottom | mean level offset |
| --- | --- | --- | --- | --- | --- | --- |
| engine, per sample | all 3 | 44 min (07:08Z) | +5.6 / -0.3 | +3.9 / -0.1 | -2.7 / +2.4 | +2.2 C |
| engine, whole heater windows | all 3 | 55 min (07:19Z) | +4.0 / -2.4 | +3.5 / -0.7 | -2.3 / +1.8 | +1.6 C |
| raw channel | all 3 | 69 min (07:32Z) | +3.3 / +2.5 | +3.2 / -1.3 | -1.9 / +1.9 | +1.6 C |
| raw channel, whole heater windows | all 3 | 69 min (07:33Z) | +2.8 / -2.9 | +3.2 / +0.2 | -1.8 / +2.3 | +1.4 C |
| any | middle and bottom only | 43 min (07:07Z) | not judged | +3.8 / -2.8 (raw +3.9 / -2.5) | -2.8 / +2.7 (raw +2.9) | +0.5 C of the two (+1.9 C with the top's level) |
| today's rule (1.5 C band, 5 min) | all 3 | 119 min (08:23Z) | -0.4 | +1.5 | -1.5 | |

Reading the table:

- **The top zone cannot be judged on its slope.** The 10 min slope of the engine reading has a 10th to 90th percentile of -46 to +32 C/h between 50 and 117 min; whole heater windows bring it to about +-15 C/h and the raw channel to the same order (`results/settle_trajectory.txt`: 50 min -14 / 60 min +34 / 90 min +55 C/h on the window means). With all three zones the rule fires on a chance low-noise moment (the later checks pass only 39 % of the time after the first, 51 % for the raw window variant); with middle and bottom only it passes 74 % of later checks (`results/settle_sensitivity.txt`).
- **The slope limit is binding for the slow zones.** Middle -2.8 C/h and bottom +2.7 C/h at entry against a limit of 3: at 2 C/h the middle-and-bottom entry moves from 43 to 55 min and the whole-window variant to 123 min; at 4 C/h 40 min, at 5 C/h 38 min.
- **The stored level** (mean of the zones' 5 min means) would have been 948.5 plus 1.4 to 2.2 C; that moves K by +0.2 %, nothing against the hold duty errors below.
- Where the settle goes after entry: middle +3 to +4 C for 90 min, then +1.5 C at 120 min (slope -1 to -5 C/h), bottom -2 to -1.3 C, top within noise of the level from 100 min (`results/settle_trajectory.txt`).

Settle time saved against 119 min: 75 min (44 min entry), 64 min (55 min), 50 min (69 min), 76 min (43 min, middle and bottom).

## 3. The dwell rules from the earlier start (Q3)

Method: the dwell store starts 5 min before the entry (the in-band stretch the engine pre-loads, 30 samples), then one sample per 10 s; checks every 10 min from 90 min of store; one-zone-per-tick details are irrelevant to the decision. Series = the decoded 60 s on-tick mean of each heater (engine's own `s_d`). Today's rule: fit, stationarity and convergence on the whole store (`az_ws_dwell_fit_range`, port `zfit`). Rolling window (ATSETTLE recommendation): the same test on the last 90 min only, every 10 min, 8 h elapsed limit. Second chance (`ATDWELL2_STUDY.md` sections 8 to 10, code `az_ws_sc_begin` / `az_ws_sc_step`, `autotune_engine_allzones_fit.c:900-960` in the read-only worktree `skipdwell_lxa5ff`): from 120 min of store, the zones that fail today's rule are fitted on the last 60 min alone and must pass fit, stationarity, convergence and a least-squares trend of at most 3 % of the window mean over 2 h; all or nothing. `results/dwell_entries.txt`, `results/second_chance_checks.txt`.

Reference for "how far": the prompt's 0.7988 / 0.3384 / 0.8390 (the hold duties the second chance stores on the real series at 130 min; K = (948.5 - 25) / u = 1156 / 2729 / 1101). A second reference from the log itself: the mean of the decoded series 10:23 to 11:53Z (flat stretch before the late top step) is 0.7966 / 0.3349 / 0.8333 (K 1159 / 2758 / 1108); the real 4 h end value is not defined (the run never accepted; the last 60 min of the log contain the late disturbance, 0.831 / 0.322 / 0.829).

| entry (after arrival) | today's rule | rolling 90 min window | second chance 120 / 60 |
| --- | --- | --- | --- |
| 44 min (07:08Z), all 3, engine | never; store full 11:03Z, middle not stationary (u_inf 0.167), refused | 10:43Z, u 0.7774 / 0.3376 / 0.8324 (-2.7 / -0.2 / -0.8 %), K 1188 / 2736 / 1109 | 10:43Z, u 0.7932 / 0.3391 / 0.8400 (-0.7 / +0.2 / +0.1 %), K 1164 / 2723 / 1099 |
| 55 min (07:19Z), top window | never; full 11:14Z, refused | 10:44Z, -2.6 / -0.2 / -0.8 % | 10:44Z, u 0.7925 / 0.3394 / 0.8390 (-0.8 / +0.3 / 0.0 %) |
| 69 min (07:33Z), raw top | never; full 11:28Z, refused | 10:48Z, -2.4 / -0.2 / -0.7 % | 10:28Z, u 0.7918 / 0.3384 / 0.8396 (-0.9 / 0.0 / +0.1 %), K 1166 / 2729 / 1100 |
| 43 min (07:07Z), middle and bottom | never; full 11:02Z, refused | 10:52Z, -2.4 / -0.2 / -0.7 % | 10:32Z, u 0.7933 / 0.3385 / 0.8414 (-0.7 / 0.0 / +0.3 %) |
| 119 min (08:23Z), real start | refuses at every check (as the device) | 10:48Z, -2.4 / -0.2 / -0.7 % | 10:28Z, 0.7988 / 0.3384 / 0.8390 (the reference) |

(percent = against the 0.7988 / 0.3384 / 0.8390 reference; against the flat-stretch mean 0.7966 / 0.3349 / 0.8333 the second chance at 44 min is -0.4 / +1.3 / +0.8 %.) Check times move with the 10 min grid: any entry shifts an acceptance by up to 10 min.

**Time saved against the real end (12:26:16Z, no result):** second chance 1 h 42 min (10:43Z), 1 h 42 min (10:44Z), 1 h 58 min (10:28Z), 1 h 54 min (10:32Z); rolling window 1 h 43 min, 1 h 42 min, 1 h 38 min, 1 h 34 min. From the real start the second chance already ends at 10:28Z, 1 h 58 min earlier. **So the earlier settle does not shorten the run: the end is set by when the middle zone's duty is flat enough for a fit.** After the box-opening disturbance (09:34 to 09:52Z, `ATDWELL_STUDY.md` section 2) the middle zone's last-hour trend is -19 to -25 % per 2 h until 10:03Z and -5 % at 10:23Z, passing the 3 % floor only at 10:28 to 10:43Z for every entry (`results/second_chance_checks.txt`); the rolling window needs 90 min of flat series after that, hence 10:43 to 10:52Z.

**A hazard of the early start (not a saving):** with the entry at 07:08Z, at the checks 09:03 to 09:23Z the top and middle zones already pass today's rule (stationary and converged) and only the bottom zone, whose duty was still rising 6 to 7 % per 2 h, blocks the stop. Had the bottom been flat, today's rule would have accepted the middle at 0.365 (a plateau from 07:08 to 09:30Z), about +9 % above the later flat stretch (0.335, K 8 % too low). The plateau ended at the disturbance (the middle's duty fell 0.365 to 0.34 with the box opening and to 0.30 by 11:53Z), so whether it was the true hold duty cannot be said; the 3 % trend floor and the 20 min of stationarity are what stand in the way, and neither saw more than the middle's own history. This real-run plateau is the only evidence for the risk the ATSETTLE rule takes on a slow zone (ATPLAN-SOAK, `ATPLAN_SOAK_STUDY.md`, found the same creep in the simulated middle zone).

## 4. The checkpoint hold (Q4)

Real hold: 03:03:17Z to 03:55:41Z (trace rows 474 to 551, 312 decoded 10 s samples), the engine's own 60 s on-tick series. The hold duty decays from 0.757 / 0.400 / 0.816 (first 10 min, top / middle / bottom) to 0.551 / 0.217 / 0.617 (last 10 min); the whole-hold exponential fit gives u_inf 0.5543 / 0.2182 / 0.6302 with tau 578 / 608 / 450 s (the values `ATDWELL2_STUDY.md` section 10 reports for the engine's fit).

**How long and why:** 52 min 24 s; the stop is the all-zone convergence test (`az_ws_hold_conv_step`, `autotune_engine_allzones_fit.c:185`): u_inf of the first n-60 samples within 2 % of u_inf of all n, and n x 10 s at least 2 tau, checked once a minute from 20 min. **Port discrepancy:** my port of that test on the decoded series passes top at about 48 min (n 287 to 290) and bottom at 51 min (n 305 to 306) but the middle zone's lag deviation stays 0.0061 against 0.0044 allowed at n = 306 and it never passes inside the 52 min. `ATDWELL2_STUDY.md` section 10 reports the C test converging at 306 samples; I could not build the C test here (no host compiler outside the gate) and cannot say which of the two is off. The device did stop at 52.4 min with no `cp_unconverged` flag, so the C rule passed; treat my "no stop" for today's rule as unresolved and the other numbers (all independent of that test) as measured.

**When each zone's hold duty was within X % of its final value** (u_inf of the whole fit up to that minute against u_inf at the end, and it stays inside from then on; `results/hold_report.txt`):

| tolerance | top | middle | bottom |
| --- | --- | --- | --- |
| 5 % | 30 min | 37 min | 30 min |
| 2 % | 39 min | 43 min | 41 min |
| 1 % | 44 min | 46 min | 45 min |
| 0.02 duty absolute | 33 min | 29 min | 35 min |
| 0.01 duty absolute | 40 min | 38 min | 43 min |

Error of the fit at fixed minutes (duty, top / middle / bottom): minute 20 +0.059 / +0.035 / +0.059; 25 +0.039 / +0.024 / +0.042; 30 +0.027 / +0.017 / +0.029; 35 +0.017 / +0.012 / +0.019; 40 +0.009 / +0.007 / +0.014; 45 +0.004 / +0.003 / +0.006. The estimate is always too high while the hold is still decaying.

**What a behaviour-based stop would have used** (stop = first once-a-minute check from 20 min where every zone passes; on this one hold, `hold_report.py`):

| rule | stop | u_inf at the stop, error against final (duty; percent) |
| --- | --- | --- |
| lag test within max(2 %, 0.01 duty) plus two taus (CPHOLD mode 1) | 51 min | 0.0 / 0.0 / 0.0 |
| lag test within 5 % plus two taus | 39 min | +0.011 / +0.008 / +0.014 (1.9 / 3.5 / 2.3 %) |
| lag test within 0.02 duty plus two taus (the plan's +-0.02) | 37 min | +0.015 / +0.011 / +0.017 (2.7 / 4.9 / 2.6 %) |
| first check at 20 min, no rule | 20 min | +0.059 / +0.035 / +0.059, outside +-0.02 |

**What that error does to the plan.** `CPHOLD_STUDY.md` section 2 (simulated, 45 e3q rows, ownerkiln plant): the stored u_cp must be right to about +-0.02 (+-0.01 to stay inside 0.35 cone with margin). At +0.02 (the sign and size of the 37 min stop) the sweep showed: 2 of 45 rows changed result kind, T_test moved by more than 1 C in 4 rows (mean 5.8 C, max 9 C), `MISMATCH` set in 3 rows, run time +0.17 h on average (-0.62 to +1.94 h); on the nominal ownerkiln plant +0.05 moves Ti by -18 to -24 % and the firing cone error by up to 0.2 cone, so about +0.015 would be roughly a third of that (Ti about -6 %, cone error about 0.06: **interpolated, not simulated**). u_cp feeds the loss curve anchor, the T_test mismatch check and the ramp-2 rate cap, not the stop decision at 0.85. On this real kiln the hold duties are 0.55 / 0.22 / 0.63, far from 0.85, so no headroom stop is at risk; the error that matters is the curve anchor.

## 5. The climb (Q5)

`results/climb_report.txt`. Climb 1 (120 to 717 C, 3.34 h): setpoint rate 222 / 178 / 157 / 120 C/h in the four hours, mean 179 C/h; the bottom zone is at 0.98 duty or more for 63 % of the time (from 00:43Z on), the sensors trail the setpoint by 12 / 7 / 19 C (top / middle / bottom) on average. The middle zone sits at about 0.58 because the ramp lock holds it to the bottom zone's pace (the lock changed state 64 times between 23:48Z and 01:03Z). Climb 2 (717 to 948.5 C, 2.47 h): setpoint 113 / 82 / 75 C/h, bottom at 0.98 or more for 82 % of the time, top 48 %, sensors 7 / 4 / 12 C behind. Both climbs are limited by the weakest element, not by a rate setting. The only slack: in the first hour of climb 1 the bottom zone is at 0.81 and the setpoint rate 222 C/h could be about 20 % higher, a saving of at most 10 min; and 45 min of the candle hold, which is already the shortened rule (60 min cap before ATCANDLE) and is the owner's own decision (`ROADMAP.md`, ATCANDLE row).

## 6. Ranked savings and risk to the result (Q6)

One run, one kiln. Minutes are on this run; "sim" columns are earlier simulated studies.

| rank | saving | on the real run | already holds in the simulated presets | risk to the result | needs new simulation |
| --- | --- | --- | --- | --- | --- |
| 1 | dwell second chance (ATDWELL-A: 120 min, last 60 min, 3 % per 2 h), not on dev (`skipdwell_lxa5ff`) | 1 h 58 min (accepts 10:28Z at hold duties 0.7988 / 0.3384 / 0.8390; K within 1.1 % of the flat stretch) | yes: +0.35 h clean, +1.10 h disturbed (mean of the cells) of the ownerkiln plants, 0 new refusals (`ATDWELL2_STUDY.md` sections 8, 10); e3q: two gates open (K_i 0.0531, e3y_over_worst 0.5336) | middle zone 1 % high against the flat stretch; a fading creep passes with an error up to about 4.5 % (section 9 of the study); one real disturbance in the data | no, ruling on the 2 open e3q gates |
| 2 | shorter settle (stationary entry, rolling window) | 50 to 76 min of settle, **0 min of the run** (end 10:28 to 10:52Z whatever the start) | yes: nominal ownerkiln default level 112 min, low 227 (refused becomes stored), high 19, cone 6 0, as-run 0 or refused; e3q mean 19 min per run (`ATSETTLE_STUDY.md` section 3); the as-run row can become refused | the top slope cannot be judged; middle plateau at +8 % for 2 h would pass an early start; stored level offset +1.4 to +2.2 C here (+6 in the sim); e3q pins to re-rule | yes, together with ranking 1 and on `ownerkiln2` (`ROADMAP.md` line on repeating older studies) |
| 3 | checkpoint hold by behaviour (lag within 0.02 duty) | 15 min (52 to 37 min), u_cp +0.011 to +0.017 | no: 0.2 min saved in the sim for the only safe rule (candidate 7), 1 to 16 min with worse rows for the others, errors up to 0.29 at 15 to 17 min on slow kilns (`CPHOLD_STUDY.md` section 3) | u_cp too high by 0.015 (Ti about -6 % interpolated, T_test and `MISMATCH` rows in the e3q sweep); a slow kiln stopped before its curve has shown | yes: the 0.02 absolute rule on the e3q presets and ownerkiln2, and the open port question of section 4 |
| 4 | candle hold | 0 more (already 45 min, was 60 min) | yes (`ATCANDLE_STUDY.md`) | | no |
| 5 | climb | at most 10 min (first hour of climb 1) | not studied | not studied | yes, not worth it |

Nothing in the dwell or the settle goes below about 4.1 h after arrival on this kiln: that is when the middle zone's duty is flat enough for any fit. A shorter autotune on this kiln therefore needs a rule that decides earlier from the physics of the slow zone (a heat-balance or a two-time-constant fit of the settle's own tail), not an earlier start.

**Recommended next package: land ATDWELL-A** (ruling on its two e3q gates, then the production form that is already built and reviewed in `skipdwell_lxa5ff`). It is the only saving that moves the end of this run (1 h 58 min), has 110 paired simulated runs of the first build without a longer run (one 0.3 h longer run in the built rule's 68 rows, a relay that now fits), and costs no new simulation. After that, one package "ATSETTLE + ATDWELL-A together on `ownerkiln2` and e3q" (early entry plus second chance, with the middle zone's plateau test of section 3), because the two rules were never run together and the real-run replay says the first adds nothing on top of the second here.

## 7. What is not covered

- One run of one kiln with one box-opening disturbance (09:34 to 09:52Z) and a late top step (about 11:53Z); the steady hold duty is not known, the references are the 130 min second-chance values and a flat-stretch mean.
- The Python port of the checkpoint convergence test does not reproduce the device's stop (section 4); the dwell port reproduces the C test to four digits.
- Readings are the log's 10.8 s polls (gaps up to 30 s), not the engine's 10 s samples; the settle entry times are good to about +-1 min, and the entry decision sits on 0.01 C at the engine's own band.
- Delivered duty is decoded for the 4 h of dwell and the hold; the settle's heater series (needed only by the dwell store's pre-load) comes from the same decode.
- Firing, relay time after the dwell (an earlier acceptance leaves time for a relay test, 1 h expected `AUTOTUNE_AZ_RELAY_EXPECTED_S`, so the run's end moves by that much later, not the result), guard behaviour, and the closed-loop result of the stored gains were not simulated.
- The settle rule's behaviour on the top reading's two-level offset is a replay, not a model of the fault.

## 8. Files and reproduction

`docs/sim/data/atsettle_replay/`: `settle.py` (settle rule, variants), `settle_traj.py`, `settle_sensitivity.py`, `band_check.py`; `sd.py` (rebuilds the 60 s on-tick series from `real_windows_decoded.csv`), `dwell.py` (port of the stop rule and second chance, validated against `ATDWELL2_STUDY.md` section 10), `entries.py`, `second_chance_checks.py`, `store_full.py`; `hold.py`, `hold_report.py` (reads `real_sd60_hold.csv`); `climb_report.py`; `fitport.py` (copy of `data/atdwell/fit.py`); `load.py` (readings, needs `KILN_RUN_DIR`); `results/*.txt` the printed outputs. Reproduce: `KILN_RUN_DIR=<run folder> python entries.py` (and the other scripts, plain `python`, from that folder).
