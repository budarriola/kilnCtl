# Checkpoint stop decision: estimate against actual (package ckptest, phase 1)

Measure and recommend only. Nothing in production code changed; the harness (sim only) gained a pass-through hook. Measured on origin/dev 1c38361b9 (2026-12-21), host sim, plant at the default owner_real capacity (c_tot 22000, fitted to the owner's cold trace) unless a row says capacity x3 bracket (`KILN_TUBE_CTOT=66000`: three times the wall capacity on top of owner_real; the 25 minute cold trace does not identify the deep capacity, so the real kiln may be slower hot than owner_real). Not run on hardware.

## What the decision is on dev

`az_checkpoint_decide` (autotune_engine_allzones.c) calls `az_ws_checkpoint(w, converged, el + az_ws_est_decision_s)`. The decision estimate (`az_ws_est_decision_s`, called c0 below) is: (T_test - T_cp) / commanded rate, plus 5400 s dwell, plus 3600 s relay, with NO settle term and the commanded rate (300 C/h, or the Q4-backed-off rate), not a measured one. The run stops (CP_STOP + CP_ESTIMATE) when that total exceeds 16 h. The re-fitted estimate (`az_ws_est_remaining_s`: curve-capped climb, 150 C/h arrival cap, settle 0.10 tau clamped 1200..10800 s) is display only (called c1). The ROADMAP row and OWNER_REAL_PRESET.md "checkpoint estimate error" describe an over-prediction of the re-fitted estimate; the shipped decision c0 has no settle term and does not over-predict on any row measured here.

## Method

Harness switches (all in `sim_autotune_m1.c`, defaults leave the production call untouched; `sim_tube_study.c` gained `KILN_OWNERREAL_ATONLY=1` to skip the firing rehearsal and a tag):

| env | meaning |
|---|---|
| `KILN_CKPT=1` | one parseable `CKPT\|...` line per run: elapsed at the checkpoint, decision climb, re-fitted climb and settle, the six candidate totals, phase start ticks, mean reading 0..50 min after the checkpoint |
| `KILN_CKPT_NOSTOP=1` | the run estimate cannot stop the run (the headroom stop u >= 0.85 stays) |
| `KILN_CKPT_CAPH=40` | lifts the whole-run cap the all-zones files read, so the run shows its natural total; the candidates still compare with 16 h |
| `KILN_CKPT_PRED=<0..5>` | candidate n decides the estimate stop instead of c0 (checked: PRED=1 on the capacity-x3 bias 1.0 nominal row stops at 10.4 h, flags 0x27) |

Ground truth is the natural total (cap lifted, no estimate stop). "False stop" = the predictor stops (prediction over 16 h) and the natural total is 16 h or less. "Missed stop" = it does not stop and the natural total is over 16 h; "hard" = over 17 h. Rows: the 18 owner rows (the six plant variants fit / loss 1.3 / loss 0.8 / power 0.92 / bias 0.7 / bias 1.0 times nominal / fast / slow, bias applied as `KILN_TUBE_BIAS=b,b,b`), run at the default rate and at capacity x3; the 3 stock presets (`KILN_TUBE_PART=stockest`); and the e3q S4 sweep (21 presets x 5 seeds, relay arm; includes high top loss, size_6h_3z, hold_0p86 / 1p10 / 1p10_6h / 1p20). Reproduce: `docs/sim/ckpt_study_report.py` reads the logs.

Candidates (totals, s): c0 production; c1 the display estimate; c2 el + re-fitted climb + 9000 s (the climb, with the rest a fixed 2.5 h allowance); c3 as c2 + 2700 s settle; c4 as c1 with the settle bounded to 5400 s; c5 as c2 + 1800 s. The late looks (L) are computed offline from the recorded readings, not enforced in the engine: Lk(settle) = elapsed at 10 k min after the checkpoint + remaining climb at the climb rate measured over the last 20 min (the last 100 C at min(rate, 150 C/h), rate floor 5 C/h) + settle allowance + 9000 s.

## (a) Dev: predicted, actual, decision

Owner matrix, default rate (all 18 rows finish, relay reached; hours):

| row | variant | checkpoint at | c0 predicted | actual | error | c1 predicted | decision on dev |
|---|---|---|---|---|---|---|---|
| fit | nominal | 5.80 | 9.04 | 9.32 | -0.28 | 10.33 | continue |
| fit | fast | 5.77 | 9.01 | 11.23 | -2.22 | 10.51 | continue |
| fit | slow | 6.00 | 9.25 | 10.05 | -0.80 | 10.22 | continue |
| loss 1.3 | nominal | 5.80 | 9.04 | 9.33 | -0.29 | 10.33 | continue |
| loss 1.3 | fast | 5.77 | 9.01 | 11.96 | -2.95 | 10.51 | continue |
| loss 1.3 | slow | 6.00 | 9.25 | 9.93 | -0.68 | 10.22 | continue |
| loss 0.8 | nominal | 5.80 | 9.04 | 9.33 | -0.29 | 10.33 | continue |
| loss 0.8 | fast | 5.77 | 9.01 | 12.06 | -3.05 | 10.51 | continue |
| loss 0.8 | slow | 6.00 | 9.25 | 9.95 | -0.70 | 10.22 | continue |
| power 0.92 | nominal | 5.87 | 9.11 | 9.53 | -0.41 | 10.34 | continue |
| power 0.92 | fast | 5.79 | 9.04 | 9.18 | -0.14 | 10.61 | continue |
| power 0.92 | slow | 6.11 | 9.48 | 9.88 | -0.40 | 10.40 | continue |
| bias 0.7 | nominal | 5.68 | 8.92 | 11.17 | -2.25 | 10.20 | continue |
| bias 0.7 | fast | 5.41 | 8.66 | 11.15 | -2.49 | 10.28 | continue |
| bias 0.7 | slow | 5.84 | 9.55 | 11.63 | -2.07 | 10.36 | continue |
| bias 1.0 | nominal | 5.68 | 8.93 | 9.24 | -0.31 | 10.19 | continue |
| bias 1.0 | fast | 5.60 | 8.84 | 12.04 | -3.20 | 10.44 | continue |
| bias 1.0 | slow | 5.70 | 9.63 | 11.99 | -2.37 | 10.32 | continue |

The totals differ from the attime table (10.18 h nominal) because dev has moved since (AT-FIT). c0 under-predicts every row (median -0.75 h, worst -3.20 h); no stop is wanted or taken: 0 false stops, 0 missed stops.

Owner matrix, capacity x3 bracket (`KILN_TUBE_CTOT=66000`). Every row is over 16 h naturally (16.7 to 23.3 h); on dev the capped run ends at 14.5 h with "the 90 min dwell no longer fits", no dwell, no gains, on 16 rows; 2 rows stop at the checkpoint:

| row | variant | checkpoint at | c0 predicted | natural actual | error | c1 predicted | decision on dev |
|---|---|---|---|---|---|---|---|
| fit | nominal | 9.79 | 13.03 | 20.76 | -7.73 | 14.35 | continue |
| fit | fast | 9.55 | 12.79 | 16.66 | -3.87 | 14.03 | continue |
| fit | slow | 10.55 | 13.80 | 20.00 | -6.20 | 15.27 | continue |
| loss 1.3 | nominal | 9.79 | 13.03 | 19.11 | -6.08 | 14.35 | continue |
| loss 1.3 | fast | 9.55 | 12.79 | 16.66 | -3.87 | 14.03 | continue |
| loss 1.3 | slow | 10.55 | 13.80 | 22.09 | -8.30 | 15.27 | continue |
| loss 0.8 | nominal | 9.79 | 13.03 | 20.68 | -7.65 | 14.35 | continue |
| loss 0.8 | fast | 9.55 | 12.79 | 16.66 | -3.87 | 14.03 | continue |
| loss 0.8 | slow | 10.55 | 13.80 | 21.81 | -8.01 | 15.27 | continue |
| power 0.92 | nominal | 10.02 | 13.26 | 19.74 | -6.47 | 14.67 | continue |
| power 0.92 | fast | 9.76 | 13.00 | 17.09 | -4.09 | 14.27 | continue |
| power 0.92 | slow | 11.08 | 15.26 | 23.28 | -8.02 | 16.35 | continue |
| bias 0.7 | nominal | 10.16 | 15.39 | 17.14 | -1.75 | 18.29 | continue |
| bias 0.7 | fast | 9.99 | 15.21 | 16.82 | -1.60 | 18.21 | continue |
| bias 0.7 | slow | 10.55 | 16.02 | 18.08 | -2.06 | 17.57 | STOP |
| bias 1.0 | nominal | 10.40 | 15.87 | 17.37 | -1.50 | 18.42 | continue |
| bias 1.0 | fast | 10.26 | 15.73 | 17.23 | -1.50 | 18.73 | continue |
| bias 1.0 | slow | 10.53 | 16.00 | 17.91 | -1.91 | 17.60 | STOP |

Capacity x3: 0 false stops, 16 missed stops (the run reaches the cap with no dwell result; 12 of them hard, natural over 17 h).

Stock presets (default rate, hours; checkpoint at / c0 / actual / error / c1): small_tau60 4.66 / 7.91 / 9.06 / -1.15 / 8.61; size_3h_3z 5.67 / 9.20 / 9.35 / -0.15 / 10.05; size_6h_3z 8.97 / 14.21 / 18.62 / -4.41 / 15.64 (continue on dev, the capped run ends 14.5 h with no dwell: 1 missed stop).

e3q S4 sweep, relay arm, 5 seeds, 110 runs (105 reach a checkpoint decision; the 5 hold_1p10_6h runs end by REACH_STOP before it in the capped run): natural total 12.0 to 29.5 h (median 15.1 h), 37 over 16 h. On dev: 12 correct stops (hold_1p10 x5, hold_1p20 x5, hold_0p86 x1, size_6h_3z x1), 0 false stops, 20 missed stops (18 end with a flagged dwell result at about the cap, 2 size_6h_3z seeds end with no dwell result). Per preset (natural h min / median / max; c0 predicted median; c0 error median): asym_unc_toploss 15.2 / 16.0 / 16.3, 12.2, -3.84; big_top_loss_x1p5 15.1 / 15.7 / 16.3, 12.2, -3.47; size_6h_3z 15.8 / 17.8 / 19.0, 15.4, -2.03; size_3h_3z_pwr0p7 16.4 / 16.8 / 17.2, 14.6, -2.09; hold_0p86 17.1 / 17.3 / 18.0, 15.6, -2.20; hold_1p10 17.0 / 17.5 / 18.0, 22.1, +4.56; hold_1p20 16.5 / 17.3 / 17.8, 22.8, +5.49; hold_1p10_6h 25.9 / 28.5 / 29.5, 30.5, +1.98; every other preset 11.9 to 15.3 h with c0 error -0.2 to -2.0 h.

Totals on dev, all 149 decided runs: 0 false stops, 37 missed stops (22 hard).

Where the error comes from (c0 actual minus predicted, medians / worst, hours):

| set | n | climb | settle (c0 has none) | dwell (vs 1.5 h) | relay (vs 1.0 h) | total error median / min / max |
|---|---|---|---|---|---|---|
| owner x1 rate | 18 | +0.40 / +0.84 | 0.48 / 3.07 | -0.08 / +0.75 | -0.44 / -0.21 | -0.75 / -3.20 / -0.14 |
| owner x3 rate | 18 | +2.37 / +3.02 | 3.77 / 3.95 | +1.50 / +2.08 | -0.35 / -0.07 | -3.98 / -8.30 / -1.50 |
| stock | 3 | +0.26 / +0.29 | 0.51 / 2.82 | +0.08 / +1.58 | 0.00 / +0.27 | -1.15 / -4.41 / -0.15 |
| e3q relay arm | 110 | +0.41 / +4.19 | 0.14 / 2.50 | -0.08 / +2.42 | -0.12 / +0.47 | -1.82 / -4.77 / +6.35 |

The settle is bimodal (median 0.1 to 0.5 h, worst 2.5 to 3.9 h, at capacity x3 near the 4 h in-band limit) and is the one term c0 leaves out; the climb is next (commanded rate against the achieved rate: 2.4 h at capacity x3), the dwell third (a long stationarity wait at capacity x3), the relay never matters (shorter than 1 h). Cool phases are not in the run. The worst c0 over-predictions (+4 to +7 h) are the hold_1p10 / hold_1p20 rows (c0 22 h against a natural 17 h; the zones are at the limit and the natural total is still over 16 h, so the stop is correct).

## (b) Candidates, all 149 runs (owner x1 18, owner x3 18, stock 3, e3q relay arm 110; headroom stops excluded)

| predictor | error min / median / max (h) | mean abs (h) | false stops, margin 0 / +1 h | missed stops, margin 0 / +1 h | hard missed (over 17 h), margin 0 / +1 h |
|---|---|---|---|---|---|
| c0 production | -8.30 / -1.89 / +6.35 | 2.52 | 0 / 0 | 37 / 41 | 22 / 25 |
| c1 display (settle 0.10 tau) | -6.92 / -0.32 / +6.81 | 1.81 | 10 / 6 | 21 / 31 | 13 / 19 |
| c2 re-fitted climb + 2.5 h | -8.02 / -1.06 / +6.35 | 1.93 | 7 / 0 | 32 / 40 | 21 / 24 |
| c3 + 2700 s settle | -7.27 / -0.31 / +7.10 | 1.81 | 9 / 6 | 22 / 36 | 13 / 23 |
| c4 settle bounded to 5400 s | -6.92 / -0.37 / +6.81 | 1.77 | 10 / 6 | 21 / 33 | 13 / 20 |
| c5 + 1800 s settle | -7.52 / -0.56 / +6.85 | 1.83 | 9 / 6 | 27 / 38 | 17 / 24 |
| L2, settle 1800 s (20 min after the checkpoint) | -5.43 / -0.13 / +15.83 | 2.39 | 1 / 1 | 8 / 20 | 1 / 9 |
| L3, settle 1800 s (30 min) | -5.85 / -0.70 / +9.29 | 1.95 | 1 / 0 | 12 / 26 | 2 / 11 |
| L3, settle 3600 s | -5.35 / -0.20 / +9.79 | 1.81 | 1 / 0 | 9 / 18 | 1 / 4 |

All c1 to c5 false stops are e3q rows with a natural total of 15.2 to 16.0 h (big_top_loss_x1p5, asym_unc_toploss, big_underpowered_top, big_uneven_power70, size_6h_3z): the over-prediction the ROADMAP row names, 0.2 to 1.9 h over the cap. A settle term from the refit (c1, c3, c5) always costs false stops on those rows; with no settle (c2) they vanish at a 1 h margin but c2 then catches little more than c0. The checkpoint's own information cannot see the capacity-x3 climb (c1 to c5 predict 13 to 16 h for runs that take 17 to 23 h): the commanded rate and the curve cap (absent on the capacity-x3 rows: CP_NO_CURVE) say 300 C/h, the plant gives about 70. The late looks measure that rate.

Combining c0 (kept at the checkpoint) with a late look that can only add stops, rule "c0, or Lk(settle) > 16 h + margin":

| rule | owner x1 | owner x3 | stock | e3q relay arm | false stops | missed | hard missed |
|---|---|---|---|---|---|---|---|
| c0 (dev) | 0 / 0 / 0 | 0 / 16 / 12 | 0 / 1 / 1 | 0 / 20 / 9 | 0 | 37 | 22 |
| c0 or L2(1800) > cap | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 / 0 | 1 / 8 / 1 | 1 | 8 | 1 |
| c0 or L3(3600) > cap | 0 / 0 / 0 | 0 / 0 / 0 | 0 / 0 / 0 | 1 / 9 / 1 | 1 | 9 | 1 |
| c0 or L3(1800) > cap + 0.5 h | 0 / 0 / 0 | 0 / 3 / 0 | 0 / 1 / 1 | 0 / 14 / 3 | 0 | 18 | 4 |
| c0 or L3(3600) > cap + 1 h | 0 / 0 / 0 | 0 / 3 / 0 | 0 / 1 / 1 | 0 / 14 / 3 | 0 | 18 | 4 |

(cells: false / missed / hard missed.) The single false stop in the first three rules is size_6h_3z seed 2 (natural 15.8 h, late look predicts 16.7 to 17.7 h, 0.9 to 1.9 h over).

## (c) Recommendation

1. Keep c0 as the checkpoint decision. It has never stopped a run that would have finished (0 of 149), its only error is under-prediction, and it already catches the gross cases (hold 1.10 / 1.20, 6 h kilns at the margin). Do not switch the decision to the re-fitted estimate (c1) or any settle-term variant: 10 false stops in 149 for 16 fewer misses, and the false stops are 10 hour runs. The settle is bimodal and not predictable at the checkpoint; no settle allowance between 0 and tau-based is safe (c2 to c5 above).
2. If the 16 missed capacity-x3 runs matter, add a second look 30 minutes after the checkpoint instead of improving the settle term: "stop if elapsed + (T_test - T) / measured climb rate (last 100 C at 150 C/h, rate over the last 20 min) + 3.0 h allowance > 16.5 h" (the allowance is a fixed 0.5 h settle + 1.5 h dwell + 1.0 h relay; the decision uses only the climb, which is predictable once measured, and treats the rest as a fixed allowance). Measured: 0 false stops in 149, missed 18 of 56 (4 hard) against 37 (22) on dev; 13 of the 16 capacity-x3 runs that dev lets run into the 14.5 h no-result end are stopped at about 10.5 h instead (about 4 h saved on a run that gives no gains); the owner x1 rows are not touched; the stock size_6h_3z run is still missed. A zero-margin variant (L2 or L3 over 16 h) catches 8 to 9 of 56 misses at the price of 1 false stop (size_6h_3z seed 2, natural 15.8 h) and is not recommended.
3. RAM: the second look needs two floats (mean reading at the checkpoint and 20 min later) and a flag; `az_ws_t` is `heap_caps_malloc(SPIRAM)` per run, so .dram0.data (24866 / 25000) and .dram0.bss (63760 / 65700) are unchanged. Code size not measured (small).
4. The owner's rule that an unsettled checkpoint only flags is not touched.

## Not run, and limits

- The late look was prototyped offline from the recorded readings, not enforced in the engine (no sim-only switch for it); only c0 to c5 have the enforcing switch (`KILN_CKPT_PRED`). A phase 2 implementation needs the second look inside the engine, a host test pinning the rule on the capacity-x3 rows and a negative test.
- The capacity bracket exists only in the owner rows (`sim_tube_study`); the e3q presets and stock presets have no capacity-x3 mode, so the 3x slower plant is covered by 18 runs of one kiln. Bias rows use `KILN_TUBE_BIAS=b,b,b` (an assumption: the attime rows' exact bias vector is not recorded).
- Single seed per owner row; the e3q sweep used 5 seeds relay arm only (the fit-failed and no-relay arms re-run the same checkpoint and are excluded); closed-loop firings were off (`KILN_E3Q_FIRE=0`).
- The natural total with the cap lifted differs from the capped production run after about 14.5 h (the budget hold and reach stop); rows near 16 h are borderline for the cap.
- Nothing on hardware; no run_all_checks or land.ps1 (landing rule).

## Phase 1b: margin sweep, timeline, candidates B / C / A (coordinator ruling: c0 stays, no settle term)

Switches added (sim only, phase 1c; the phase 1c prototype `#ifdef AZ_CKPT_FALLBACK` block and its `KILN_CKPT_C/D/WIDEN` switches no longer exist: candidate C was later dropped, see the closing section): `KILN_CKPT_C=1` (candidate C), `KILN_CKPT_B=<allowance s>` and `KILN_CKPT_A=1` (harness side, every 5 min of the climb), `KILN_OWNERREAL_FI=<n>` (one firing only). Scripts: `docs/sim/ckpt_sweep_job.sh` (one row), `docs/sim/ckpt_sweep_report.py` (tables). Rows: the 18 owner rows at c_tot 22000 / 33000 / 44000 / 66000 (x1 / x1.5 / x2 / x3), one seed, then a follow-on cone 6 firing (hold 10 min, 150 C/h) on the gains of each run.

### a. Margin: capacity factor against outcome on dev (18 rows each)

| capacity | natural total (h, min / median / max) | dev outcome (cap 16 h) |
|---|---|---|
| x1 | 9.2 / 10.0 / 12.1 | 18 FULL gains, ends 9.2-12.1 h |
| x1.5 | 11.3 / 13.1 / 15.3 | 17 FULL, 1 row with one zone refused (bounds); ends 11.3-15.3 h |
| x2 | 14.7 / 16.1 / 18.3 (10 rows over 16 h) | 8 rows with gains on all zones (2 FULL, 6 QUICK), 4 more with 2 zones; 6 rows end at the 16 h limit inside the dwell with every zone refused (not soaked); ends 14.7-16.0 h. The natural run would give FULL gains on 9 rows |
| x3 | 16.7 / 18.0 / 23.3 (all over) | 0 of 18 gains: 16 end at 14.5 h (reach stop, no dwell), 2 stop at the checkpoint (10.5 h). The natural run also gives none: zones do not settle in 4 h or relay gains fail the bounds |

So the kiln stops getting gains between x2 (half the rows lose them to the cap) and x3 (all rows, cap or not).

### b. Timeline, nominal fit row (hours from start; readings are mean zone readings)

| phase | x3 (T_test 910 C) | x2 |
|---|---|---|
| ramp + candle to the checkpoint hold | 0 to 9.37 | 0 to 7.01 |
| checkpoint hold at 687 C | 9.37 to 9.79 (0.41 h) | 7.01 to 8.01 (1.0 h) |
| climb 687 to 910 C | 9.79 to 13.14 (3.35 h; readings 675 / 684 / 694 / 705 / 717 / 729 C at 0 / 10 / .. / 50 min after the checkpoint, about 70 C/h against 300 commanded) | 8.01 to 10.11 (2.1 h; 687 -> 779 C in the first 50 min) |
| settle | 13.14 to 17.09 (3.95 h, the 4 h limit) | 10.11 to 13.10 (3.0 h) |
| dwell | 17.09 to 20.17 (3.1 h) | 13.10 to 15.19 (2.1 h) |
| relay | to 20.76 | to 15.76 |
| capped dev run | ends 14.5 h in the settle (reach stop, no dwell) | ends 15.2 h with a flagged QUICK result |

T_test stayed 910 C in both (the T_test rule is `max(0.70 x max, min(0.85 x max, 800))`, fixed before the run). The E3v budget hold ("lowered T_test found while climbing", `az_guard_budget_hold`) did not engage on the x3 nominal row: it can fire only between cap - 2 h and cap - 1.6 h (14.0 to 14.4 h elapsed); the x3 climb ended at 13.1 h, so the only branch left is the settle one, which needs the lagging zone's 10 min slope to say it cannot reach the band by cap - 90 min, and it said it was getting there; at 14.5 h the reach stop ended the run. On the x3 slow rows it does engage (flag T_TEST_BUDGET, 0x800000) and still ends with no dwell. Of 16 h, 9.4 go to the ramp and candle, 3.4 to the climb and 4 to the settle: the hours are lost in a ramp the plant cannot follow and a settle that is bounded only by the 4 h limit.

### c. Candidates (18 rows per capacity, cone 6 firing on each run's gains)

C: when the run ends at the reach stop, at an unsoaked 16 h dwell limit, or at a checkpoint stop with a usable hold duty, give flagged QUICK gains from what exists at the checkpoint: the converged hold duty u_cp at T_cp (secant K = (T_cp - T_amb) / u_cp), the ramp-1 k' (tau = K / k'), the hold-duty curve, and the cold-start tangent L (scaled 0.25, floored 90 s); the SIMC arithmetic and the over-fire bounds are the engine's no-relay rule (kind QUICK, flag NO_DWELL). Not measured: the dwell, the relay, the K at T_test (K at T_cp is longer than at T_test, so Kp comes out smaller: under-aggressive by construction). B: during the climb, every 5 min, stop the climb (hold at the reading, flag T_TEST_BUDGET) when elapsed + 5 h allowance would pass 16 h and the reading is at least T_cp + 100 C; stop at once (reach stop) when T_cp + 100 C cannot be reached in the time left; run with C. A: the phase 1 late look (30 min after the checkpoint, stop when the total passes 16.5 h), run with C.

| capacity | candidate | rows with gains on all zones | FULL / QUICK | end h (all rows, min / median / max) | cone worst-zone offset, max abs over gain rows (cone units) | rows with a guard trip | difference to the natural run |
|---|---|---|---|---|---|---|---|
| x1 | dev / C / B / A | 18 / 18 / 18 / 18 | 18 / 0 | 9.2 / 10.0 / 12.1 for all | 4.21 (1 trip row, same in the natural run) | 1 | none: C, B and A are identical to dev on 18 of 18 rows (flags, kinds, end, cone) |
| x1.5 | dev / C / B / A | 17 for all | 17 / 0 | 11.3 / 13.1 / 15.3 | 3.94 | 1 | none |
| x2 | dev | 8 | 2 / 6 | 14.7 / 15.7 / 16.0 | 1.76 | 1 | natural: 9 rows FULL |
| x2 | C | 12 | 2 / 10 | 14.7 / 15.7 / 16.0 | 3.30 | 4 | 4 more rows get gains; where natural also has gains the cone offsets agree within 0.5 cone units except 2 rows; the two worst rows (loss 1.3 slow +3.3, power 0.92 slow +2.0) over-fire and trip guard 1, as the natural run does on loss 1.3 slow (+3.5, 50 trips) |
| x2 | B + C | 11 | 2 / 9 | 14.7 / 15.7 / 16.0 | 3.30 | 4 | one row less than C (cause not examined) |
| x2 | A + C | 12 | 2 / 10 | same as C | 3.30 | 4 | same as C |
| x3 | dev | 0 | - | 10.5 / 14.5 / 14.5 | - | - | natural run: also 0 |
| x3 | C | 12 | 0 / 12 | 10.5 / 14.5 / 14.5 | 2.45 | 5 | no natural gains to compare. 6 rows: worst cone offset within 0.6 cone units, no trips; 6 rows over-fire +0.7 to +2.5 cone units (the 3 slow rows with the weak Top zone +1.1 to +2.5), 5 of them with guard 1 trips (1 to 36); the 4 bias rows of the nominal and fast variants stay refused (bounds) and the 2 bias slow rows stop at the checkpoint with no usable hold duty (u_cp of one zone is negative) |
| x3 | B + C | 12 | 0 / 12 | 9.9 / 10.5 / 11.5 | 2.45 | 5 | same gains as C (the gains come from the checkpoint either way), 3 to 4.6 h earlier |
| x3 | A + C | 12 | 0 / 12 | 10.5 / 11.1 / 14.5 | 2.45 | 5 | same gains; ends 10.5 / 11.1 / 14.5 h (median 11.1, so most rows end early) |

B's allowance matters: with 3 h (10800 s) the x3 run still climbs to 891 C and ends at 14.5 h like dev (the settle alone is 4 h); with 5 h the budget stop fires at the first look and the run ends at 10 to 11.5 h. A 5 h allowance would also stop kilns that finish (not measured outside the owner rows).

### d. Recommendation

1. c0 stays at the checkpoint.
2. (Phase 1c recommendation, later withdrawn: C was dropped, see the closing section.) Add C. It is the only candidate that turns no gains into gains (x2: 8 to 12 rows of 18; x3: 0 to 12), costs nothing where the run would have finished (0 of 36 rows at x1 and x1.5 differ), and on the rows without a weak Top zone its cone 6 error is within 0.6 cone units (not degrees C). It must carry the flag (kind QUICK + NO_DWELL) and the dashboard words should say "gains from the checkpoint hold only, not verified at the test temperature"; the over-fire rows (+1 to +3.5 C, guard 1 trips) show it is no substitute for a dwell.
3. B and A only decide when to end: with C attached they save 3 to 4.6 h on x3 rows, with the same gains. A 5 h allowance fixed in B is a guess and was tuned on one kiln; A (phase 1) is simpler and has no tuning constant but ended most rows early. If an end-early rule is wanted, A + C is the smaller change; B should wait for a settle predictor.
4. Not solved: the cap itself. At x2 the natural run needs 14.7 to 18.3 h, so 6 rows still end at 16 h with a not soaked dwell and, with C, QUICK gains instead of FULL.

### Not run in phase 1b

The host test suites beyond the two sim exes; closed-loop firings other than cone 6 (bisque, cone 10); more than one seed; the x1.5 / x1 firing comparisons beyond the equality of outcomes; B with other allowances or minimum offsets; C or B on the e3q presets; any hardware. The natural (cap lifted) runs differ from the capped runs after 14.5 h.

## Phase 1c: refusals, widen, forced dwell (sim only)

Scope statement. The capacity x3 bracket is not a plausible owner kiln: it needs about 14 h at full power to reach 1300 C. The plausible range is x1 to x2, so the x2 rows are the ones that matter. All x3 numbers below are a stress bracket only.

Sim-only switches of the phase 1c prototype (an `#ifdef AZ_CKPT_FALLBACK` block that no longer exists; C was dropped and only the clamp shipped, see the closing section): `KILN_CKPT_C` (candidate C), `KILN_CKPT_WIDEN` (clamp kp x span to the limit and flag LOW_CONF instead of refusing), `KILN_CKPT_D` / `KILN_CKPT_DMIN=<samples>` (forced dwell). Sweep: 4 capacities x 7 configs x 18 owner rows, cone 6 firing only; every output checked for an `autotune: state` line (none truncated). Scripts: `ckpt_sweep_job.sh`, `ckpt_sweep_report.py`.

### Correction to phase 1b
The four x3 bias rows left refused under C are REF_REACH (flag 0x100), not BOUNDS: C declines when a zone's `u_cp` is not positive (bias rows, zone 0 `u_cp` about -0.04). That is a data-quality refusal.

### Refusal groups
| group | check | where | seen at | kind of bound |
|---|---|---|---|---|
| G-kp | BOUNDS: kp x span 41.5-49 > 40 on FULL relay gains (Ti 300-340 s, L 33-36 s, so not the Ti or L checks) | relay.c `az_res_gains_ok` (about line 1210), limit `AZ_RES_KP_SPAN_MAX` line 1170 | x1.5: 1 zone; x2: 4-9 zones; x3 nat: 24 | gain-range (over-fire) bound hit by a fast relay mode on a slow kiln; mixed: the kiln is slow, but the gain is a model fit, so a flagged clamp is defensible |
| G-unsoaked | REF_UNSOAKED: dwell cut by the cap before it soaked | relay.c `az_res_refusal` (about lines 1180-1198) | x2 prod: 6 rows, all zones | time bound a slow kiln legitimately exceeds |
| G-reach | REF_REACH: run ended by `az_guard_budget_out` ("90 min dwell no longer fits") | allzones.c about line 1270, guard.c line 220 | x3 prod: 48 zones | time bound |
| G-dwellnone | REF_DWELLNONE: zones not settled within 4 h | allzones.c line 1037, `AZ_SETTLE_MAX_SAMPLES` 1440 (internal.h 1196) | x3 nat: 30 zones | time bound |
| G-ucp | REF_REACH from C: a zone `u_cp` not positive | relay.c C hook | x3 C: 4 bias rows | data quality, not fixable by widening |
| G-nodwell | kind 0 / NO_DWELL: stop at checkpoint | checkpoint stop | x3 C: 6 zones (2 slow bias rows) | run stop |

### Widen switch (clamp kp x span)
| capacity | prod | W | WC |
|---|---|---|---|
| x1 | 18 | 18 | 18 |
| x1.5 | 17 | 18 | 18 |
| x2 | 8 | 12 | 16 |
| x3 | 0 | 0 | 12 |

(all-zone gain rows of 18). x1 unchanged; x1.5 changes 1 row (the refused zone now clamped). At x2 the 4 rows rescued by WC beyond C are FULL results with cone 6 worst-zone offset 0.11 / 0.22 / 0.64 / 0.12 cone units, no guard trips. W at x2 keeps cone max 1.76 cone units. Clamped gains are the proper fix for G-kp: the over-fire risk is bounded by construction.

### C / D / D+C (all-zone gain rows of 18, end h median over gain rows, cone 6 worst-zone offset max abs cone units, rows with guard trips, rows within 0.6 cone units)
| capacity | prod | C | D | DC | D270C | 
|---|---|---|---|---|---|
| x1 | 18 / 10.0 / 4.21 / 1 / 16 | same | same | same | same |
| x1.5 | 17 / 13.1 / 3.94 / 1 / 12 | same | same | same | same |
| x2 | 8 / 15.7 / 1.76 / 1 / 6 | 12 / 15.9 / 3.30 / 4 / 6 | 14 / 16.0 / 3.36 / 5 / 8 | 14 / 16.0 / 3.36 / 5 / 8 | 14 / 16.0 / 3.36 / 5 / 8 |
| x3 | 0 | 12 / 14.5 / 2.45 / 5 / 6 | 0 | 0 | 13 / 16.0 / 2.53 / 6 / 4 |

x1 and x1.5 are identical to prod for C, D, DC, D270C (0 of 18 rows differ). D with its default minimum (540 samples = 90 min, the production minimum) does nothing at x3: the forced dwell never has 90 min left. D270C (minimum 270 samples = 45 min) gives 13 rows at x3, ending at 16.0 h.

Key question, unsoaked dwell vs checkpoint-only fallback: on the 12 x2 rows both have, mean worst-zone offset is 1.09 cone units (cone units) vs 1.13 cone units (D); x3, 12 shared rows 0.86 vs 0.89 cone units. D does not give better gains than C where C works; it adds 2 rows at x2 (0.45 and 0.47 cone units, the two rows C leaves REF_UNSOAKED) and 1 row at x3 (0.99 cone units). Both D and C produce QUICK kinds there. The over-fire rows are the same (loss 1.3 slow, power 0.92 slow).

### x2 rows still without gains under C
- 2 rows (power 0.92 v1, bias 1.0 v0): all zones REF_UNSOAKED (0x80); the C hook did not take them (cause not isolated). D and DC rescue both.
- 4 rows (fit v1, loss 0.8 v0, power 0.92 v0, bias 0.7 v1): zone 2 (top) is REFUSED on G-kp (kp x span 41.5-42.8), zones 0 and 1 are FULL. WC rescues all four (FULL gains, cone within 0.64 cone units). DC alone does not (kind 4 stays); DC+W was not run.

### What the user sees today in a no-gains ending
The run ends with the engine's reason text, one of: "the 90 min dwell no longer fits the 16 h limit: the run ends at the reachable maximum, no dwell result"; "whole-run limit of 16 h reached in the dwell: flagged dwell result"; "the zones did not settle within 4 h of the hold at T_test: no dwell result"; "checkpoint stop: no headroom measured (or the run estimate is over 16 h); flagged checkpoint result". REFUSED zones carry no gains. That the stored PID constants are kept on a REFUSED result was NOT verified in code (dashboard Accept path not read).

### Recommendation for phase 2
Ship WC (clamp-and-flag for G-kp, flagged "not verified at test temperature" C fallback for REACH/UNSOAKED) plus A (late look, only together with C). Add D only if the unsoaked-dwell rows (2 at x2) matter: it adds little over WC and needs a minimum dwell of about 45 min. WC at x2: 16 of 18 rows with gains; the remaining 2 are the unsoaked-all-zone rows that D rescues. Production files touched: `autotune_engine_allzones_relay.c` (C hook, clamp in `az_res_bound`, flags), `autotune_engine_allzones.c` (A late look, optional D at the budget-out and cap branches), `autotune_engine_allzones_guard.c` (if the late-look stop lives with the budget logic), `autotune_engine_internal.h` / `autotune_engine.h` (flag, constant), dashboard text (`dashboard_autotune_http.c`, `main_page.html`) for the "checkpoint only" label.

### Not run
Target (ESP32) build; `run_all_checks`; DC+W combination; x3 widen with D; the x3 uncapped run with W+D; any hardware; dashboard/Accept code path review. Guard-trip rows are sim firings of cone 6 only, not other cones.

## Phase 2: what was built (C and W), and what stays open

**Superseded: candidate C was dropped (see the closing section); only W (the clamp) shipped. The numbers in this section describe the phase 2 build with the looser eligibility.**

**Superseded in part by the fix round below:** the eligibility rules, the clamp ratio and the checkpoint-only pooling changed after review; the x2 numbers in this section (16 of 18, the four fallback rows and their per-zone table) were measured with the looser phase 2 eligibility and no longer describe the code. The fix-round section at the end of this file has the current numbers.

Built in phase 2 (only the clamp W survived; it is described in docs/AUTOTUNE_ALL_ZONES.md, "CKPT W"; C was dropped, see the closing section): candidate C as production code (checkpoint-only QUICK gains on the reach stop, the 4 h no-settle ending, an unsoaked cap-cut dwell and the estimate checkpoint stop; flag CKPT_ONLY, plain reason text, run flags REACH_STOP / DWELL_NONE / CP_STOP dropped so Accept takes the result) and W (clamp kp x span to 40, flag low confidence). Not built: A (late look: deferred, it only helps the x3 range and its false-stop risk was measured on one kiln and one seed), B, D.

Why the two x2 rows (power 0.92 v1, bias 1.0 v0) were not taken by the phase 1c hook: both have a zone whose checkpoint input u_cp is negative (-0.110 and -0.050 in zone 0; the checkpoint hold fit gave a negative steady input, so the secant K is meaningless). The hook correctly declines; they are bad checkpoint data, not a time bound, and they keep the refusal. The x3 bias rows are the same case. No change was made to take them (a per-zone fallback that borrows the neighbours' u_cp was not measured).

Measured with the production code (owner_real matrix, cone 6 firing, same harness as phase 1c): x1 18 of 18 rows with gains, identical to dev in all 18 (flags, kinds, end, cone); x1.5 18 of 18, identical to dev in 17 rows, the other row is the one with a kp x span refusal, now clamped; x2 16 of 18 (end median 15.7 h, cone worst-zone offset max 3.30 cone units, 9 rows within 0.6 cone units); x3 12 of 18 (end median 14.5 h, cone max 2.45 cone units). Against the phase 1c WC prototype the only differences are two x2 rows whose cone offsets move by 0.01 cone units (the clamp is now the largest float under the bound instead of 0.999 of it).

Guard trips in the cone 6 firing at x2 (4 rows; count mode, a real run ends at the first trip; recorded, not fixed). Hours are into the firing.
| row | trips | first trip | same row with natural gains (cap lifted) |
|---|---|---|---|
| loss 1.3 v2 | guard 1 heating failed x64 | 15.31 h, zone 2 (top) | trips too: guard 1 x50, 15.15 h, zone 2 |
| power 0.92 v2 | guard 1 heating failed x2 | 12.18 h, zone 1 (middle) | no trips |
| bias 1.0 v2 | guard 1 x1, guard 4 drift x3 | 2.79 h, guard 4, zone 0 (bottom) | no trips |
| bias 0.7 v0 | guard 4 drift x2 | 2.90 h, zone 0 (bottom) | no trips with natural gains, but dev's own gains for this row (also QUICK) trip identically, so this row is unchanged by the package |
So three of the four rows trip because of the fallback gains (one of them also trips with natural gains), one is unchanged from dev.

Still open: the two negative-u_cp x2 rows; the guard trips above; at x3 six rows (four negative-u_cp bias rows, two slow bias rows stopped at the checkpoint); the late look; the settle predictor (package atsettle). Pins (phase 2, since removed): the unit tests in test_autotune_engine_prestart.c (ckpt_fallback_cases).

### Unit correction and the per-zone cone error of the fallback rows
Every "cone 6 worst-zone offset" in this document (4.21, 3.94, 3.30, 2.45, the 1.09 / 1.13 means and the per-row values) is the harness column "cone S bot/mid/top": the firing's offset on the cone scale, in cone units with sign (positive = over-fired), NOT degrees C. The labels above were corrected from "C" to "cone units". The degrees-C column ("cone @C") is separate and is given below for the rows that matter.

x2 rows that end with the fallback result, cone 6 firing, per zone bottom / middle / top (cone units; the @C column in brackets), against the same row with natural gains (cap lifted):
| row | fallback gains | natural gains | guard trips |
|---|---|---|---|
| loss 1.3 v2 | +3.07 / +3.30 / +1.40 (+3.19 / +3.02 / +0.85 C) | +3.40 / +3.47 / +1.52 (+3.52 / +3.20 / +0.97 C) | both: guard 1 x64 (fallback), x50 (natural) |
| power 0.92 v2 | +1.00 / +1.97 / +0.21 (+1.12 / +1.65 / -0.20 C) | +1.13 / +2.09 / +0.36 (+1.25 / +1.78 / -0.13 C) | fallback only: guard 1 x2 |
| bias 0.7 v2 | +0.58 / +1.60 / +0.16 (+0.19 / +1.29 / -0.08 C) | +0.59 / +1.59 / +0.10 (+0.16 / +1.28 / -0.11 C) | neither |
| bias 1.0 v2 | +0.09 / +1.13 / -0.14 (-0.40 / +0.40 / -0.50 C) | +0.54 / +1.56 / +0.11 (-0.21 / +0.84 / -0.31 C) | fallback only: guard 1 x1, guard 4 x3 |
The fallback gains over-fire by about the same amount as the natural gains on the three slow rows that fire at all, and slightly under-fire the bottom zone of bias 1.0 relative to natural. Only loss 1.3 v2 trips with both gains.

## Closing: candidate C was dropped, W shipped

What C was: when the 16 h cap (or its budget) ended a run before a usable dwell result, build a QUICK result from the checkpoint hold alone (K = (T_cp - T_amb) / u_cp, the SIMC gains of the no-relay path), flagged checkpoint-only, with the blocking "no dwell" run flags dropped so Accept would take it.

What it needed to be honest (review of the phase 2 build): only for an ending the cap itself caused (reach stop "dwell no longer fits", the 4 h settle limit, a dwell cut by the cap, a finite estimate over the cap), only from a converged checkpoint hold, never with the headroom stop, with every checkpoint input u_cp in [0.03, 0.85), the checkpoint temperature stored as the fit temperature (K is a secant there), no two-point loss model, and the cause kept in a non-blocking flag.

What it then covered: none of the owner rows. With those rules the owner matrix (18 rows, one seed, compared with a build of origin/dev 908effa96) gave 0 checkpoint-only rows at capacity x1, x1.5 and x2. The six x2 rows that stay refused end "whole-run limit of 16 h reached in the dwell" with an unconverged checkpoint hold, which the converged-only rule declines. Its only firings were in sim_at_e3q: 14 base runs (hold_1p10 5, hold_1p20 5, hold_0p86 1, size_6h_3z 1, big_dead_time_x2 1, big_uncoupled 1). Pooled with the gated runs they failed the firing gates on five presets (nothing loosened). "over" below is the harness column "over": the peak of the 5-minute smoothed reading above the setpoint during the hold, in degrees C (sim_autotune_e3q.c, e3q_trace), per seed in order; the checkpoint-only gains fire at the checkpoint temperature (835 C), the natural gains (cap lifted, `KILN_CKPT_NOSTOP=1 KILN_CKPT_CAPH=40`) at the full test temperature:
| preset | checkpoint-only over (C) | natural-gains over (C) | gates failed by the checkpoint-only gains |
|---|---|---|---|
| hold_1p10 (5 of 5) | 0.56 1.13 1.73 1.54 0.61 | 1.13 1.39 1.32 1.02 1.29 | over_worst 0.90, mean_hi 1.15, rms_excess 1.01, cone_over 0.43 |
| hold_1p20 (5 of 5) | 0.79 1.62 1.33 1.56 0.77 | 1.10 1.11 1.16 0.95 1.17 | over_worst 0.77, mean_hi 0.91, cone_over 0.69 |
| hold_0p86 (seed 1) | 0.56 | 1.27 | cone_over 1.12 |
| size_6h_3z (seed 3) | 2.15 | 2.81 to 3.30 | settle_excess 5202 s, mean_lo 1.28, p2p_excess 3.68, cone_over 2.65 |
| big_dead_time_x2 (seed 4) | 4.00 | 3.36 | settle_excess 5090 s, mean_hi 2.92, rms_excess 2.54, cone_over 0.79 |
(The cone_over gate is in cone units.) The checkpoint-only firings fail by up to 2.6 cone units, so C was not built; the ruling is that it is dropped and not taken to the owner. The late look (A) was deferred earlier for the same kind of reason (a false-stop risk measured on one kiln and one seed).

What shipped: W, the kp x span clamp up to 1.5 times the bound (own flag and note). On the owner matrix against origin/dev: x1 18 of 18 rows with gains, all identical; x1.5 18 of 18 (dev 17), 17 identical, the other is the clamped zone; x2 12 of 18 (dev 8), the four extra rows are the clamp. The time-bound endings are exactly as on origin/dev. The remaining lever is the settle time (parked, docs/sim/ATSETTLE_STUDY.md).

Sweep scripts: the scripts that produced the phase 1 to 2 sweeps (ckpt_sweep_job.sh, ckpt_sweep_report.py, ckpt_study_report.py) drove study-only switches (`KILN_CKPT_*`, `KILN_OWNERREAL_FI`) in the harness that were removed with candidate C, so they are not kept in the tree and the fallback sweeps cannot be reproduced from it.

### Cone evidence for the rows the clamp rescues (final build)
Rows where the clamp changes the result against origin/dev: x1.5 power 0.92 v0 and x2 fit v1, loss 0.8 v0, power 0.92 v0, bias 0.7 v1. In every one the clamped zone is zone 2 (top); zones 0 and 1 are FULL and unclamped. One seed, owner_real, hold 10 min at the designed peak. Signed cone offset per zone bottom / middle / top (positive = over-fired; the clamped zone is the third value), guard trips in count mode, and the hold overshoot "peak S - target" in degrees C (worst zone). Any value outside +/-0.35 cone is marked with *.
| row | cone 6 offset bot / mid / top (cone units) | trips | overshoot C | cone 10 offset bot / mid / top (cone units) | trips | overshoot C |
|---|---|---|---|---|---|---|
| x1.5 power 0.92 v0 | -0.25 / +0.02 / -0.00 | 0 | +3.7 | -0.68* / +0.16 / +0.00 | 0 | +3.3 |
| x2 fit v1 | -0.12 / +0.01 / -0.00 | 0 | +3.2 | -0.37* / -0.01 / -0.02 | 0 | +2.9 |
| x2 loss 0.8 v0 | -0.22 / -0.01 / -0.01 | 0 | +3.1 | -0.44* / -0.01 / -0.02 | 0 | +3.1 |
| x2 power 0.92 v0 | -0.63* / +0.27 / +0.22 | 0 | +2.7 | -0.64* / +0.69* / +0.41* | 0 | +2.9 |
| x2 bias 0.7 v1 | -0.11 / +0.02 / +0.01 | 0 | +3.2 | -0.32 / -0.00 / -0.01 | 0 | +2.9 |
Reading: the clamp is not the cause of the large offsets. Re-fired with the natural gains (bound raised in a scratch build, same plant and seed) the x1.5 and x2 power 0.92 v0 rows give the same signed offsets to within 0.01 cone and the same trips (none). In the other four rows the clamped top zone is within 0.02 cone of its target. In the x2 power 0.92 v0 row the bottom zone under-fires (-0.64 on cone 10) and the middle and top over-fire (+0.69 and +0.41); the same with natural gains. That firing ended on the schedule's 10-minute hold timer with the bottom zone about 16 C short of the cone. The weak-zone release is not run in this harness path, so the row is a plant-limited case for the weak-zone rule, not a clamp effect. The bottom zone under-fires by 0.37 to 0.68 cone on cone 10 in four rows for the same plant reason. No tuning was done.
