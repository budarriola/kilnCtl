# Rehearsal 2026-12-21: all-zones autotune, then firings, on the dev tip (host sim, measurement only)

Rehearsed commit: origin/dev 908effa968f0039a26374d42c520158f7da00b1b (production code unmodified). Only change: env-gated, default-off harness part `rehearse` in `firmware/KilnFW/App/test/sim_tube_study.c` (`part_rehearse`, KILN_TUBE_PART=rehearse). Part A uses the existing `ownerreal` part unchanged.

## Limits of this rehearsal (read first)
1. Count mode. The sim does not stop at a guard trip (tube-study rows clear the guard and keep heating); the firmware ends the run at the first trip. Every row with a trip lists the first trip as the outcome; anything after it is not reachable on a real kiln. Rows in table C use the tcd harness, which does act on a trip (run ends; cone fields of such rows are meaningless).
2. Weak-zone release and lead rule: run in these rows because the part sets `s_wt_wzr = true` (cfg.weak_release_on) with finish mode 0 (the shipped rule). Part A (ownerreal firings) does NOT enable it; A's firing columns are not used.
3. One-tick order: the guard sees the duty from the previous reading (`trace_after_pid` is not on dev). Guard timing may be one tick off. Applies to every row.
4. Pause is not used anywhere.
5. relay_held_off is instantaneous duty*60<10 in the sim, window-latched in the firmware: guard 3/4 heat-off windows can differ by up to 60 s. Applies to every row; no guard 3 trip occurred, so no row depends on it visibly.
6. Guard 1 climbing-window floor: the sim declares a tube on every tube plant; the wizard sets tau 60 s so 600 s applies in the firmware too. Controlled (config 2, tube tau 60).
7. Hold-0 peaks: `s_dwell1s_seg` is set by the part (1 s dwell at the hold-0 peak), as the firmware enters the dwell. Controlled.
8. Dwell credit is not modelled. In table C the reading hold is the real `tc_reading_hold` bank applied between sensor and controller (tcd_post), but held readings are not passed to the guards or the lag filter (reading_held never set): only the hold + guard 6 ride-through + G7 path is exercised. Autotune rows (A) do not inject dropouts.
9. Current sensors (KILN_TUBE_CT=1): the "live" latch is true from t = 0. The stale 7.6 A normal current of the top zone cannot be expressed: nothing in the harness reads normal_current_a (see OWNER_REAL_PRESET.md 2c: code reading says one ct_drift advice notice for Top, no trip, no change of result).
10. Pico ticks at 1 s (real 0.1 s), no link latency. Placeholder PID is not stored before the autotune in A (autotune ignores stored gains: E3g).
11. Capacity x1.5 = KILN_TUBE_CTOT=33000 (x1 = preset 22000, with the fitted per-zone multipliers on top). docs/sim/CKPT_ESTIMATE_STUDY.md does not exist on dev; the factor was taken from ATSETTLE_STUDY.md.
12. The harness autotune takes the wizard max ramp 300 C/h, T_test default (910 C), tube tau 60, no stored model, CT path on. Accept is modelled by taking the run's own result as the firing gains (as `gains_for`).

## Commands
Build: `$env:KILN_TUBE_PART='ownerfit'; build_host_tests.ps1 -OutDir C:\wt\rehearsal_out\b -Only sim_tube_study`. Run (one variant per process, cwd firmware\KilnFW\App\test): `KILN_TUBE_PART=ownerreal KILN_OWNERREAL_VARIANTS=<0 nominal|1 fast|2 slow> KILN_TUBE_CT=1 [KILN_TUBE_CTOT=33000] exe` (A); `KILN_TUBE_PART=rehearse KILN_OWNERREAL_VARIANTS=<v> KILN_TUBE_CT=1 [KILN_TUBE_CTOT=33000] KILN_REH_ROWS=BD|C [KILN_REH_CPROF="h10 cone 6"] exe` (B, D, C). Timelines: add `KILN_TUBE_DUMP=t0,t1 KILN_REH_ONLY=<profile>` / `KILN_REH_CROW=<row>`. Raw outputs: C:\wt\rehearsal_out\A_*.txt, R_BD_*.txt, R_C*.txt, T_*.txt (scratch, not committed).

## A. Autotune (wizard settings only, count mode, 3 zones bottom/mid/top)
Start warning (engine text, `autotune_az_start_warning`, autotune_engine_allzones.c:159): none for any row (engine estimate 10.1 h < 0.85 x 16 h). No stored-model warning (no model). Actual runs were longer than the estimate by up to 5.2 h and the estimate is silent about it.
Guard trips during every autotune row: 0 (ESP + Pico), so no first-trip outcome in A.
Engine flags in all rows: 0x4010E = relay done, dwell done, climb done, checkpoint not converged, no checkpoint curve (user notes "checkpoint not converged", "no checkpoint curve", "climb done", "dwell measured", "relay measured", zones_page.html AZ_NOTE_TEXT). Result kind FULL (relay) on all zones.

| row | outcome / h | phases start (s): ramp/hold/climb/settle/dwell/relay | Kp bot/mid/top | Ti (s) | K (C) / tau (s) / L (s) bot,mid,top | result flags / user note |
|---|---|---|---|---|---|---|
| nominal x1 | DONE 9.32 | 1/17281/20874/25080/26431/31533 | 0.0223/0.0228/0.0265 | 250 | 2489,2437,2096 / 31169,15779,18277 / 33,22,23 | 0xA8000 (two-point, conservative, low confidence): "low confidence for zone 1,2,3 ... check how the firing tracks" |
| fast x1 | DONE 11.23 | 1/17181/20774/24801/33601/38703 | 0.0210/0.0210/0.0243 | 244 | 3022,3022,2613 / 38055,19632,22806 / 36,25,26 | 0xA8000 same note |
| slow x1 | DONE 10.05 | 1/18021/21614/27137/28221/33323 | 0.0252/0.0253/0.0295 | 240 | 1782,1772,1521 / 21063,11283,12812 / 30,19,19 | 0xA8000 same note |
| nominal x1.5 | DONE 15.26 | 1/21031/24624/30258/39031/53133 | 0.0274/0.0274/0.0317 | 256 | 2408,2408,2084 / 43005,23743,27143 / 37,28,30 | bottom 0x28001 (no loss model: "no loss model for zone 1 ... Accept saves one K"), mid/top 0xA8001 (secant K) |
| fast x1.5 | DONE 13.08 | 1/20581/24174/29300/39101/45403 | 0.0263/0.0263/0.0309 | 326 | 3021,3019,2575 / 59946,30752,35096 / 39,31,33 | 0x88000 (no low-confidence note) |
| slow x1.5 | DONE 11.35 | 1/21781/25374/33278/34301/39403 | 0.0257/0.0264/0.0308 | 280 | 1840,1786,1532 / 32112,17704,20123 / 31,18,19 | bottom 0x28001 (no loss model), mid/top 0xA8001 |

Time against the start estimate (10.09 h): nominal x1 -0.8 h, fast x1 +1.1, slow x1 0, nominal x1.5 +5.2, fast x1.5 +3.0, slow x1.5 +1.3. The ownerreal part's own checks FAIL on the x1.5 rows (11.5 h bound and the estimate window) and on fast x1: that is the harness stating the estimate is wrong for a heavier kiln. Model L (22 to 39 s) is far below the measured first response (110 to 275 s); the stored dead time is the relay-matched one.
Hold-duty model against truth (nominal x1): model 0.528/0.576/0.682 against true 0.586/0.597/0.633 at 1200 C.

## B. Firings with each row's own gains (shipped weak-zone rule, 1 s dwell at hold-0 peak, guards counted)
Scoring frame: cone offset of the TRUE field S at the end of the hold, ln(F_S / F_plan) divided by ln F per cone of the plan's own firing cone (local cones; + = over-fired); plan = the schedule's own heat work, so designed offsets (C10RPL 1280 C hold, design-peak hold-10 rows) are scored against the plan. Hours: end of hold against planned ramp+hold time (the programmed final cool of C10COOL and C10RPL is not run, so their plan hours include it: not comparable). "peak" = peak true S per zone (worst zone minus plan peak). Profile names: plain = harness schedules hold 0; h10 = design peak with 10 min hold; DRY6 = cone 6 with a 120 C 1 h hold at 500 C/h first. BTFB04/BTSB04 = fast/slow bisque 04, BRTF6/BRTS6 = fast/slow glaze 6, C6PLST, C10COOL, C10RPL from profiles_builtin_table.inc (no medium/slow/fast triplet exists for cone 10: one entry C10RPL plus C10COOL and the plain schedule).

#### nominal x1

| profile | outcome | h run / plan | cone bot/mid/top | peak S bot/mid/top (C) | first trip | release |
|---|---|---|---|---|---|---|
| plain cone 04 | finished | 8.67 / 8.65 | -0.02 / +0.01 / -0.01 | 1060 / 1064 / 1062 (+1) | 0 (pre-end 0); - | mask 0 r0 |
| plain cone 6 | finished | 9.02 / 9.01 | +0.01 / +0.03 / +0.02 | 1222 / 1226 / 1224 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| plain cone 10 | finished | 14.63 / 14.57 | +0.01 / +0.04 / +0.02 | 1284 / 1288 / 1286 (+3) | 0 (pre-end 0); - | mask 0 r0 |
| BTFB04 | finished | 10.35 / 10.33 | +0.00 / +0.02 / +0.02 | 1062 / 1067 / 1065 (+5) | 0 (pre-end 0); - | mask 0 r0 |
| BTSB04 | finished | 13.44 / 13.42 | +0.00 / +0.03 / +0.02 | 1052 / 1057 / 1056 (+5) | 0 (pre-end 0); - | mask 0 r0 |
| BRTF6 | finished | 6.02 / 4.62 | -0.50 / +0.03 / +0.02 | 1214 / 1224 / 1221 (+2) | 0 (pre-end 0); - | mask 0 r0 |
| BRTS6 | finished | 7.98 / 7.66 | -0.01 / +0.01 / -0.00 | 1221 / 1226 / 1223 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| C6PLST | finished | 9.46 / 9.23 | -0.05 / +0.03 / +0.00 | 1206 / 1210 / 1209 (+6) | 0 (pre-end 0); - | mask 0 r0 |
| C10COOL | finished | 17.23 / 20.78 | +0.02 / +0.05 / +0.03 | 1285 / 1288 / 1286 (+3) | 0 (pre-end 0); - | mask 0 r0 |
| C10RPL | finished | 29.94 / 38.17 | +0.01 / +0.02 / -0.00 | 1300 / 1304 / 1301 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 04 | finished | 9.88 / 9.78 | +0.10 / +0.13 / +0.11 | 1060 / 1064 / 1063 (+7) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 6 | finished | 9.24 / 9.12 | +0.30 / +0.32 / +0.30 | 1215 / 1219 / 1218 (+7) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 10 | finished | 14.82 / 14.65 | +0.34 / +0.35 / +0.33 | 1279 / 1282 / 1281 (+6) | 0 (pre-end 0); - | mask 0 r0 |
| DRY6 (cone 6, 120 C drying hold 1 h at f | finished | 8.97 / 8.55 | -0.27 / +0.25 / +0.18 | 1208 / 1225 / 1222 (+3) | 0 (pre-end 0); - | mask 0 r0 |

#### fast x1

| profile | outcome | h run / plan | cone bot/mid/top | peak S bot/mid/top (C) | first trip | release |
|---|---|---|---|---|---|---|
| plain cone 04 | finished | 8.90 / 8.65 | +0.22 / +0.27 / +0.23 | 1060 / 1067 / 1066 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| plain cone 6 | finished | 9.17 / 9.01 | +0.01 / +0.03 / +0.02 | 1222 / 1227 / 1226 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| plain cone 10 | finished | 14.65 / 14.57 | +0.04 / +0.07 / +0.06 | 1285 / 1289 / 1288 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| BTFB04 | finished | 10.34 / 10.33 | +0.00 / +0.03 / +0.02 | 1062 / 1066 / 1066 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| BTSB04 | finished | 13.44 / 13.42 | +0.00 / +0.03 / +0.03 | 1052 / 1057 / 1056 (+5) | 0 (pre-end 0); - | mask 0 r0 |
| BRTF6 | finished | 5.75 / 4.62 | +0.03 / +0.06 / +0.05 | 1220 / 1225 / 1223 (+3) | 0 (pre-end 0); - | mask 0 r0 |
| BRTS6 | finished | 7.77 / 7.66 | -0.01 / +0.01 / +0.01 | 1222 / 1226 / 1225 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| C6PLST | finished | 9.35 / 9.23 | +0.21 / +0.27 / +0.24 | 1207 / 1211 / 1211 (+7) | 0 (pre-end 0); - | mask 0 r0 |
| C10COOL | finished | 17.23 / 20.78 | +0.02 / +0.06 / +0.05 | 1285 / 1289 / 1288 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| C10RPL | finished | 29.94 / 38.17 | +0.01 / +0.03 / +0.02 | 1300 / 1304 / 1303 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 04 | finished | 10.05 / 9.78 | +0.11 / +0.14 / +0.14 | 1060 / 1064 / 1064 (+7) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 6 | finished | 9.39 / 9.12 | +0.28 / +0.31 / +0.29 | 1216 / 1220 / 1220 (+7) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 10 | finished | 14.83 / 14.65 | +0.34 / +0.38 / +0.35 | 1279 / 1283 / 1283 (+7) | 0 (pre-end 0); - | mask 0 r0 |
| DRY6 (cone 6, 120 C drying hold 1 h at f | finished | 9.01 / 8.55 | -0.03 / +0.01 / +0.00 | 1218 / 1223 / 1221 (+1) | 0 (pre-end 0); - | mask 0 r0 |

#### slow x1

| profile | outcome | h run / plan | cone bot/mid/top | peak S bot/mid/top (C) | first trip | release |
|---|---|---|---|---|---|---|
| plain cone 04 | finished | 8.89 / 8.65 | -0.19 / +0.22 / +0.16 | 1052 / 1064 / 1060 (+1) | 0 (pre-end 0); - | mask 0 r0 |
| plain cone 6 | finished | 9.25 / 9.01 | -0.64 / +0.01 / -0.91 | 1212 / 1222 / 1203 (+0) | 0 (pre-end 0); - | mask 0 r0 |
| plain cone 10 | finished | 16.15 / 14.57 | +0.26 / +0.28 / -0.55 | 1260 / 1261 / 1250 (-24) | 0 (pre-end 0); - | mask 0 r0 |
| BTFB04 | finished | 10.34 / 10.33 | +0.00 / +0.02 / +0.01 | 1062 / 1065 / 1064 (+3) | 0 (pre-end 0); - | mask 0 r0 |
| BTSB04 | finished | 13.44 / 13.42 | +0.00 / +0.02 / +0.01 | 1052 / 1056 / 1054 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| BRTF6 | finished | 7.21 / 4.62 | -0.56 / +0.27 / -0.34 | 1200 / 1206 / 1196 (-16) | 1 (pre-end 1); 19032 s (5.29 h) ESP G4 drift zone 0: drift >46C for 600 s | rd 1040.6 sp 1093.9 duty 1.00; win | mask 1 r3 |
| BRTS6 | finished | 8.57 / 7.66 | -0.43 / +0.02 / -0.71 | 1213 / 1222 / 1203 (+0) | 0 (pre-end 0); - | mask 0 r0 |
| C6PLST | finished | 10.33 / 9.23 | -0.47 / +0.27 / -0.65 | 1203 / 1207 / 1197 (+3) | 0 (pre-end 0); - | mask 0 r0 |
| C10COOL | finished | 18.58 / 20.78 | +2.12 / +2.18 / -0.12 | 1286 / 1287 / 1262 (+2) | 1 (pre-end 0); 67031 s (18.62 h) ESP G1 heating failed zone 2: rose only 2.29C in 15.0min (need >=7.50C) | rd  | mask 0 r0 |
| C10RPL | finished | 32.84 / 38.17 | +1.20 / +1.20 / +0.11 | 1301 / 1301 / 1275 (+1) | 9 (pre-end 9); 110647 s (30.74 h) ESP G1 heating failed zone 2: rose only 2.03C in 15.0min (need >=2.25C) | rd | mask 0 r0 |
| h10 cone 04 | finished | 9.88 / 9.78 | +0.11 / +0.12 / +0.11 | 1059 / 1062 / 1061 (+6) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 6 | finished | 9.42 / 9.12 | -0.06 / +0.26 / -0.42 | 1215 / 1216 / 1207 (+3) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 10 | finished | 16.09 / 14.65 | +0.24 / +0.28 / -0.57 | 1259 / 1261 / 1249 (-15) | 0 (pre-end 0); - | mask 0 r0 |
| DRY6 (cone 6, 120 C drying hold 1 h at f | finished | 9.85 / 8.55 | -0.03 / +0.13 / -0.14 | 1202 / 1207 / 1193 (-15) | 0 (pre-end 0); - | mask 0 r0 |

#### nominal x1.5

| profile | outcome | h run / plan | cone bot/mid/top | peak S bot/mid/top (C) | first trip | release |
|---|---|---|---|---|---|---|
| plain cone 04 | finished | 9.38 / 8.65 | -0.19 / +0.19 / +0.10 | 1050 / 1064 / 1061 (+1) | 0 (pre-end 0); - | mask 0 r0 |
| plain cone 6 | finished | 9.70 / 9.01 | -0.09 / +0.02 / +0.01 | 1221 / 1224 / 1222 (+2) | 0 (pre-end 0); - | mask 0 r0 |
| plain cone 10 | finished | 14.63 / 14.57 | -0.03 / +0.05 / +0.04 | 1284 / 1286 / 1285 (+1) | 0 (pre-end 0); - | mask 0 r0 |
| BTFB04 | finished | 10.34 / 10.33 | +0.00 / +0.01 / +0.01 | 1061 / 1064 / 1064 (+2) | 0 (pre-end 0); - | mask 0 r0 |
| BTSB04 | finished | 13.44 / 13.42 | +0.00 / +0.01 / +0.01 | 1052 / 1055 / 1054 (+3) | 0 (pre-end 0); - | mask 0 r0 |
| BRTF6 | finished | 7.78 / 4.62 | -5.67 / +0.18 / -0.68 | 1136 / 1217 / 1207 (-5) | 1 (pre-end 1); 18173 s (5.05 h) ESP G4 drift zone 0: drift >46C for 600 s | rd 820.0 sp 889.9 duty 1.00; windo | mask 1 r3 |
| BRTS6 | finished | 9.93 / 7.66 | -0.05 / -0.01 / -0.02 | 1221 / 1223 / 1222 (+1) | 0 (pre-end 0); - | mask 0 r0 |
| C6PLST | finished | 11.39 / 9.23 | -0.25 / +0.23 / +0.18 | 1207 / 1209 / 1208 (+5) | 0 (pre-end 0); - | mask 0 r0 |
| C10COOL | finished | 17.23 / 20.78 | +0.03 / +0.04 / +0.03 | 1284 / 1286 / 1284 (+1) | 0 (pre-end 0); - | mask 0 r0 |
| C10RPL | finished | 29.94 / 38.17 | +0.01 / +0.01 / +0.00 | 1299 / 1302 / 1300 (+2) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 04 | finished | 10.03 / 9.78 | -0.01 / +0.01 / -0.01 | 1058 / 1061 / 1061 (+5) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 6 | finished | 9.77 / 9.12 | -0.07 / +0.01 / -0.00 | 1214 / 1217 / 1216 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 10 | finished | 14.80 / 14.65 | +0.27 / +0.30 / +0.28 | 1278 / 1280 / 1279 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| DRY6 (cone 6, 120 C drying hold 1 h at f | finished | 10.35 / 8.55 | -0.15 / +0.11 / +0.08 | 1203 / 1214 / 1209 (-8) | 0 (pre-end 0); - | mask 0 r0 |

#### fast x1.5

| profile | outcome | h run / plan | cone bot/mid/top | peak S bot/mid/top (C) | first trip | release |
|---|---|---|---|---|---|---|
| plain cone 04 | finished | 9.09 / 8.65 | -0.17 / +0.17 / +0.10 | 1051 / 1064 / 1061 (+1) | 0 (pre-end 0); - | mask 0 r0 |
| plain cone 6 | finished | 9.30 / 9.01 | -0.06 / -0.03 / -0.03 | 1221 / 1224 / 1223 (+2) | 0 (pre-end 0); - | mask 0 r0 |
| plain cone 10 | finished | 14.63 / 14.57 | +0.02 / +0.03 / +0.02 | 1284 / 1287 / 1286 (+2) | 0 (pre-end 0); - | mask 0 r0 |
| BTFB04 | finished | 10.35 / 10.33 | +0.00 / +0.01 / +0.01 | 1061 / 1064 / 1064 (+2) | 0 (pre-end 0); - | mask 0 r0 |
| BTSB04 | finished | 13.44 / 13.42 | +0.01 / +0.02 / +0.01 | 1052 / 1055 / 1055 (+3) | 0 (pre-end 0); - | mask 0 r0 |
| BRTF6 | finished | 7.30 / 4.62 | -6.11 / +0.16 / +0.07 | 1133 / 1222 / 1221 (+0) | 1 (pre-end 1); 18294 s (5.08 h) ESP G4 drift zone 0: drift >46C for 600 s | rd 850.4 sp 923.8 duty 1.00; windo | mask 1 r3 |
| BRTS6 | finished | 9.53 / 7.66 | -0.04 / -0.03 / -0.03 | 1221 / 1224 / 1223 (+2) | 0 (pre-end 0); - | mask 0 r0 |
| C6PLST | finished | 10.82 / 9.23 | -0.12 / +0.03 / +0.01 | 1206 / 1209 / 1208 (+5) | 0 (pre-end 0); - | mask 0 r0 |
| C10COOL | finished | 17.23 / 20.78 | +0.04 / +0.05 / +0.04 | 1284 / 1287 / 1286 (+2) | 0 (pre-end 0); - | mask 0 r0 |
| C10RPL | finished | 29.94 / 38.17 | +0.02 / +0.02 / +0.00 | 1299 / 1302 / 1302 (+2) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 04 | finished | 9.86 / 9.78 | -0.03 / +0.00 / -0.01 | 1058 / 1061 / 1061 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 6 | finished | 9.39 / 9.12 | -0.05 / -0.01 / -0.02 | 1213 / 1217 / 1217 (+5) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 10 | finished | 14.84 / 14.65 | +0.37 / +0.39 / +0.37 | 1278 / 1281 / 1280 (+5) | 0 (pre-end 0); - | mask 0 r0 |
| DRY6 (cone 6, 120 C drying hold 1 h at f | finished | 9.77 / 8.55 | -0.16 / +0.10 / +0.08 | 1207 / 1220 / 1214 (-2) | 0 (pre-end 0); - | mask 0 r0 |

#### slow x1.5

| profile | outcome | h run / plan | cone bot/mid/top | peak S bot/mid/top (C) | first trip | release |
|---|---|---|---|---|---|---|
| plain cone 04 | finished | 10.16 / 8.65 | -0.20 / +0.21 / +0.13 | 1048 / 1061 / 1056 (-2) | 0 (pre-end 0); - | mask 0 r0 |
| plain cone 6 | finished | 11.36 / 9.01 | -0.70 / -0.25 / -0.82 | 1202 / 1205 / 1194 (-17) | 0 (pre-end 0); - | mask 0 r0 |
| plain cone 10 | finished | 17.92 / 14.57 | +0.23 / +0.28 / -0.55 | 1255 / 1256 / 1245 (-29) | 0 (pre-end 0); - | mask 0 r0 |
| BTFB04 | finished | 10.34 / 10.33 | +0.00 / +0.01 / +0.01 | 1061 / 1064 / 1062 (+2) | 0 (pre-end 0); - | mask 0 r0 |
| BTSB04 | finished | 13.44 / 13.42 | +0.00 / +0.01 / +0.01 | 1052 / 1054 / 1053 (+2) | 0 (pre-end 0); - | mask 0 r0 |
| BRTF6 | finished | 9.75 / 4.62 | -2.36 / -0.30 / -1.06 | 1168 / 1197 / 1180 (-25) | 2 (pre-end 2); 18063 s (5.02 h) ESP G4 drift zone 0: drift >46C for 600 s | rd 775.0 sp 838.1 duty 1.00; windo | mask 5 r3 |
| BRTS6 | finished | 11.47 / 7.66 | -0.88 / +0.00 / -0.71 | 1198 / 1206 / 1194 (-16) | 0 (pre-end 0); - | mask 1 r3 |
| C6PLST | finished | 13.25 / 9.23 | -0.21 / +0.25 / -0.36 | 1199 / 1203 / 1192 (-1) | 0 (pre-end 0); - | mask 5 r2 |
| C10COOL | finished | 20.12 / 20.78 | +2.59 / +2.71 / +0.35 | 1286 / 1286 / 1261 (+1) | 2 (pre-end 1); 71967 s (19.99 h) ESP G1 heating failed zone 2: rose only 2.08C in 15.0min (need >=2.25C) | rd  | mask 0 r0 |
| C10RPL | finished | 35.33 / 38.17 | +1.49 / +1.49 / +0.36 | 1301 / 1301 / 1275 (+1) | 17 (pre-end 16); 112948 s (31.37 h) ESP G1 heating failed zone 2: rose only 1.86C in 15.0min (need >=2.25C) | rd | mask 0 r0 |
| h10 cone 04 | finished | 10.48 / 9.78 | -0.04 / +0.02 / +0.02 | 1059 / 1061 / 1060 (+4) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 6 | finished | 11.56 / 9.12 | -0.10 / +0.25 / -0.37 | 1209 / 1211 / 1199 (-2) | 0 (pre-end 0); - | mask 0 r0 |
| h10 cone 10 | finished | 17.91 / 14.65 | +0.24 / +0.28 / -0.55 | 1254 / 1255 / 1244 (-21) | 0 (pre-end 0); - | mask 0 r0 |
| DRY6 (cone 6, 120 C drying hold 1 h at f | finished | 12.13 / 8.55 | -0.11 / +0.13 / -0.14 | 1192 / 1198 / 1186 (-24) | 0 (pre-end 0); - | mask 0 r0 |
Trip rows (the real run ends at the first trip; the row after it is not reachable): see the "first trip" column. Rows where first trip is "-" ran to the end with zero trips.

### Problem timelines (10 s steps, columns sp / raw / reading / duty / true S; zones bottom mid top)
BRTF6 nominal... (x1.5 nominal, ESP G4 at 18173 s, zone 0 "drifted >46C from setpoint for 600s after settling", code thermal_guard drift guard): t 18140 sp 888.3, raw 818.8/874.8/859.0, rd 820.2/876.8/860.6, duty 1.00/1.00/1.00, S 820.8/877.7/861.1; t 18170 sp 889.7, rd 821.5/878.8/862.0, S 821.9/879.4/862.5, duty 1.00 on all; t 18210 sp 891.6, rd 822.9/881.3/863.8, S 823.4/881.8/864.3. Bottom is at full duty and 67 C under the setpoint (the 316 C/h first segment is about twice the kiln's rate); the setpoint keeps advancing while the weak-zone release (mask 1 = bottom, reason 3 = cap) has already released the bottom zone, and G4 fires.
C10COOL slow x1 (ESP G1 "heating failed" zone 2 at 67031 s, "rose only 2.29C in 15.0min (need >=7.50C)", thermal_guard.c): t 66990 sp 1282.9, rd 1279.6/1275.0/1261.2, duty 0.70/0.99/1.00, S 1282.0/1281.4/1261.4; t 67030 sp 1282.0, rd 1280.6/1282.0/1261.6, duty 0.67/0.79/1.00, S 1278.0/1273.9/1261.4; t 67060 sp 1281.3, rd 1278.2/1275.3/1261.5, duty 0.72/0.97/1.00, S 1280.6/1280.9/1261.4. Top sits at 1261 C at duty 1.00 (cannot go further), no weak-zone release engaged (mask 0), so G1 fires on a kiln that is simply at its limit.
C10RPL slow x1.5 (first G1 at 112948 s, 31.37 h, zone 2): t 112920 sp 1287.5, rd 1286.9/1286.4/1259.3, duty 0.90/0.95/1.00; Top flat at 1259.5, duty 1.00 throughout.
J7 (middle) 20 s dropout at 600 C, cone 6, nominal x1 (ESP G7 "sensor invalid for 3 consecutive reads", thermal_guard.c:371-373; the J7 refusal to ride through is relay_io.c about 1653, `profile_executor_relay_io.c:1653`, which production takes only when `ridethru_j7_pico_ready()` is false; THIS ROW IS A HARNESS ARTEFACT of the mirror default rule, sim_tube_study.c:661, see the j7ride section below, run FAULTED at 13788 s): t 13750 sp 591.9 rd 592.1/592.9/594.0 duty 0.74/0.45/0.55 S 591.6/588.7/588.9; 13780 sp 593.1 rd 592.9/591.7/593.6 duty 0.75/0.50/0.58 S 595.0/597.7/599.9; the open circuit begins about 13771 s, the 15 s hold (tc_reading_hold.h TC_HOLD_S) is spent, then three consecutive invalid reads fault at 13788 s. The J7 zone is excluded from ride-through (profile_executor_ridethru.c:269 `!ridethru_zone_uses_j7`), so the global run FAULTS. Peak true temperature at the abort 600 C.

## C. One open-circuit dropout (reading lost), h10 schedules, 18 plants/schedules (cone 04, 6, 10 x six plant rows), at 600 C mid-ramp and 60 s into the peak hold
Counts of 18 rows each (the two peak rows not reached are the slow cone 10 rows, which end at a G1 trip before the peak):
| where / zone / duration | faulted (run ended by a trip) | max cone change of the rows that finished |
|---|---|---|
| ramp, top, 5 s | 0 | 0.06 |
| ramp, top, 20 s | 0 (guard 6 ride-through entered, event "G7 ride-through entered") | 0.13 |
| ramp, top, 60 s | 0 (ride-through) | 0.04 |
| peak, top, 5 / 20 / 60 s | 0 / 0 / 0 | 0.02 / 0.07 / 0.06 |
| ramp, mid (J7), 5 s | 0 (held) | 0.00 |
| ramp, mid (J7), 20 s | 18 of 18 FAULT (G7, 3 reads) | n/a | (harness artefact, superseded by the j7ride section) |
| ramp, mid (J7), 60 s | 18 of 18 FAULT | n/a |
| peak, mid (J7), 5 s | 0 | 0.00 |
| peak, mid (J7), 20 s | 16 of 16 injected FAULT | n/a |
| peak, mid (J7), 60 s | 16 of 16 injected FAULT | n/a |
NOTE (2026-12-21 review): the J7 rows below are an artefact of the mirror's default rule (sim_tube_study.c:661: a J7 zone is never ridden through unless KILN_TUBE_J7RIDE=1), NOT a finding about the rehearsed commit 908effa96, which already has j7ride; the j7ride section supersedes them.
So the owner rule "a momentary dropout never faults" holds for 5 s anywhere and for the top zone at 20 s and 60 s (ride-through, cone effect at most 0.13), but NOT for the J7 middle zone at 20 s or more: the hold covers 15 s only, then the J7 zone cannot ride through and the run faults. Per-row detail: raw files R_C*.txt. Dropout rows exercise only the hold, guard 6 ride-through and G7 path (limit 8).

## D. Start with the placeholder PID and no autotune
Start gate: profile_executor_run.c:493-511 (decision 71) refuses a PID zone only when `zones_config_pid_is_set(zi)` is false; that function (zones_config_accessors.c:819) is `isfinite(kp) && kp > 0`. The placeholder kp 0.0371 is greater than 0, so the gate PASSES: the start is NOT refused; only a zone with kp 0 (fresh / erased) gets "zone N has no PID constants -- set them or run autotune ...". The existing host test (test_profile_executor_prestart, 62046 checks passed, run here) pins the refusal only with a stubbed predicate. Sim firings on the placeholder PID (kp 0.0371, ki 0.0001, no model, no feed-forward, `KILN_TUBE_PART=rehearse KILN_REH_ROWS=BD`): all 18 plain rows finished with zero trips; cone offsets (bot/mid/top): nominal x1 04 +0.01/+0.02/-0.09, 6 +0.01/-0.11/-0.05, 10 +0.01/-0.15/-0.04; fast x1 04 -0.42/+0.04/-0.34, 6 -0.23/+0.33/-0.49, 10 -0.18/+0.23/-0.48 (peak middle 1294 C, +9 C); slow x1.5 10 +0.20/+0.25/-0.60, 17.85 h; fast x1.5 04 -0.99/-0.58/-0.73.

## Ranked problems
1. (WITHDRAWN: harness artefact of the mirror default rule, sim_tube_study.c:661; superseded by the j7ride section; the rehearsed commit 908effa96 already rides a J7 zone through when the Pico is ready.) J7 (middle) thermocouple dropout of 20 s or more faulted the kiln in the default harness (G7, ride-through excluded for J7), all 36 injected rows.
2. A slow-end kiln at cone 10 (C10COOL, C10RPL, 2 of 6 plant rows each) ends in G1 "heating failed" on the top zone at ~1260 C with duty 1.0 (a real run ends there, 18 to 31 h in); no weak-zone release engages.
3. BRTF6 (316 C/h first segment) trips G4 drift on the bottom zone at ~5.0 h in 5 of 6 plant rows (x1 nominal and fast do not); the bottom zone is released (mask 1) but the setpoint runs away from it.
4. Start estimate (10.1 h) is wrong for a heavier kiln: x1.5 nominal takes 15.3 h; no start warning shown for any row; the estimate does not warn at 85 percent of 16 h.
5. Placeholder PID passes the "no start without PID constants" gate (kp 0.0371 > 0).
6. x1.5 nominal and slow: bottom zone gets no loss model (flag 0x28001), and the x1.5 nominal/slow bisque hold-0 bottom zone ends -1.2 cone / 1035 C peak (the user note says only that Accept saves one K).
7. Slow plant, plain cone 6 and 10 (hold 0): the top zone ends -0.6 to -0.9 cone / up to 29 C under the plan peak; times 2.5 to 3.3 h over plan.
8. "Cap" weak-zone release (reason 3) has no user notice (main_page.html leadEndNoticeHtml only shows equal_miss and backstop).
9. Dry-hold rows and hold-10 rows over-fire +0.1 to +0.35 cone on the nominal plant (design peaks).
10. Relay-matched L (22 to 39 s) stored against measured first response 110 to 275 s.

## Not run / not expressible
Stale normal current 7.6 A (limit 9); autotune with injected dropouts; Pico 0.1 s tick; real link; trace_after_pid ordering; Accept through the real commit path (gains taken from the result); C for every catalogue profile (only the three h10 schedules); a medium/slow/fast triplet for cone 10; the real executor's pause and resume; CKPT_ESTIMATE_STUDY.md (absent).

# Follow-up measurements (same commit rehearsed, 908effa96, plus harness switches)

New harness switches (env-gated, default off): `KILN_TUBE_J7RIDE=1` (sim_tube_study.c `tcd_on_sensor_invalid` and the Pico input: proof_capable = true, zone_proven_count = every forwarded zone with a reading), `KILN_REH_TL=<h0>,<h1>` (5 min timeline of a B row), per-row "AT ABORT" fields, `A-detail` lines. Raw outputs C:\wt\rehearsal_out\f2\*.txt.

## Correction to table B (item 5)
Every number in table B (hours, cone, peak, spread, trips, the word "finished") is COUNT MODE: the sim kept heating past the first trip. On a tripped row the real run ends at the first trip with heat off, and those numbers are not reachable. The numbers "if the trip did not happen" are the table-B values; the values at the abort (hours of the first trip, true S per zone from the nearest 5 min timeline row before it) are below. No cone score exists at an abort (the firing ended before the peak). Also corrected: BRTF6 trips on 4 of 6 rows (x1 slow, x1.5 nominal, fast, slow), not 5.
| row (first trip, ESP) | abort time (h) | true S at abort bot/mid/top (C) | "if the trip did not happen": h / cone bot,mid,top / peak S |
|---|---|---|---|
| BRTF6 slow x1 (G4 z0) | 5.29 | 1038/1077/1064 | 7.21 / -0.56,+0.27,-0.34 / 1200,1206,1196 |
| BRTF6 nominal x1.5 (G4 z0) | 5.05 | 816/869/855 | 7.78 / -5.67,+0.18,-0.68 / 1136,1217,1207 |
| BRTF6 fast x1.5 (G4 z0) | 5.08 | 841/897/884 | 7.30 / -6.11,+0.16,+0.07 / 1133,1222,1221 |
| BRTF6 slow x1.5 (G4 z0) | 5.02 | 775/824/809 | 9.75 / -2.36,-0.30,-1.06 / 1168,1197,1180 |
| C10COOL slow x1 (G1 z2) | 18.62 | 1286/1286/1261 | 18.58 / +2.12,+2.18,-0.12 / 1286,1287,1262 |
| C10COOL slow x1.5 (G1 z2) | 19.99 | 1285/1286/1259 | 20.12 / +2.59,+2.71,+0.35 / 1286,1286,1261 |
| C10RPL slow x1 (G1 z2, 9 trips counted) | 30.74 | 1296/1296/1267 | 32.84 / +1.20,+1.20,+0.11 / 1301,1301,1275 |
| C10RPL slow x1.5 (G1 z2, 17 trips counted) | 31.37 | 1288/1287/1259 | 35.33 / +1.49,+1.49,+0.36 / 1301,1301,1275 |
Note on C10COOL / C10RPL: the hold-end "cone" there is the +2 cone designed offset plus the slow plant's over-fire of bottom and middle; the run was already at its peak hold when G1 fired, so the abort costs the hold and the cool.
The tripped rows in table C (J7 fault rows) are different: that harness acts on the trip, so those rows are abort values.

## 1. J7 dropout with both firmwares updated (j7ride)
ESP side, from the code. A J7 zone faults at once only when `ridethru_j7_pico_ready()` is false (profile_executor_relay_io.c:1653; profile_executor_ridethru.c:102-113): true needs a safety link, a thermo bus with a DRDY provider installed, and a peer that is known, compatible and speaks protocol >= `KILNLINK_PROTOCOL_VERSION_CONV_COUNTER` (20). Then `ridethru_try_enter` (profile_executor_ridethru.c:116-) needs: run RUNNING or PAUSED, not an executor autotune run, the zone active and not already in ride-through, and for a heater zone at least one OTHER heating zone with a working thermocouple (`rt_working_mask() & ~(1<<zi)` non-zero; OFF-mode zones do not count; no minimum temperature is required in this function). More than RT_MAX_FAULTS = 3 entries in one firing latch the zone in ride-through to the end of the firing (profile_executor_internal.h:2111). A hold of 15 s (TC_HOLD_S) precedes it, and the zone recovers after 30 s of valid readings (RT_RECOVER_DEBOUNCE_S). The prestart test `test_j7ride_tcdrop_hold_interaction` (test_profile_executor_prestart.c:12483-12525) pins "hold-bridged J7 open: no ride-through, no fault; after the hold, with a ready protocol 20 Pico, the J7 zone rides through (no global fault)".
Harness (J7RIDE=1, tube study, 18 rows per cell: three h10 schedules x six plants), J7 zone, no fault in any cell, ride-through entered in every row where the dropout exceeded the 15 s hold:
| where | 5 s | 20 s | 60 s | 120 s | 300 s |
|---|---|---|---|---|---|
| 600 C ramp: faults / max cone change | 0 / 0.00 | 0 / 0.03 | 0 / 0.03 | 0 / 0.13 | 0 / 0.13 |
| peak +60 s (16 injected rows): faults / max cone change | 0 / 0.00 | 0 / 0.09 | 0 / 0.10 | 0 / 0.07 | 0 / 0.08 |
(Default harness, switch off, remains the table C result: 20 s and longer fault, G7 at 3 reads, because the mirror's default rule (sim_tube_study.c:661) excludes a J7 zone; the rehearsed firmware already has j7ride (the earlier wording "pre-j7ride firmware" was wrong).) So a 300 s J7 dropout has no stopping point in this harness; the ESP code has no maximum ride-through duration either, only the 3-entry latch.
Pico side, from SaftyFW. With proof_capable (ESP protocol >= 20, context valid, a conversion counter that really advanced this session, snapshots.h:551-560, 603-618) and zone_proven_count >= 1, an own-IC fault of OPEN/OVUV/TCRANGE that began while K4 was energised and the own TC had been good is tolerated: `guard_own_fault_tolerated` (safety_guards.c:233-244), `guard_tolerance_zones_ok` (:194-199), `guard_ride_candidate` (:209-223), and in the S5 block (:1230-1265) the "tolerated" branch skips the trip even though s5_bad_elapsed_s keeps accumulating past blind_grace_s (60 s). There is no time limit in the code: 20, 60 and 120 s trip nothing while a forwarded zone stays proven live. If every proof stops (counter stalled 3 s, value stuck 60 s) S5 trips after the 3 s proof window plus the 10 s no-zone grace (S5_RIDE_NO_ZONE_GRACE_S, safety_guards.c:217). Without a counter (pre-20 or no DRDY) S5 trips at about 60 s. Pins: test/test_safety_guards.c `test_j7ride_pipeline` (:3922-3970): "counter advancing: capable, both zones proven, J7 open tolerated past 200 s" (line 3962; the longest dropout any Pico test holds is 200 s, not 300 s), "J7 zone, no counter, J7 open: S5 at about 60 s" (:3950), "capable, then every counter stalls: S5 after 3 s + 10 s grace" (:3969).
What the tube-study Pico model can say: before this change it never set proof_capable (sim_tube_study.c:593, "MED-1: no tolerance"), so it modelled only the pre-20 Pico; with J7RIDE it sets proof_capable and counts every forwarded zone with a reading as proven (no counter, no stuck-value test, 1 s tick, no link latency), so it shows only that no S5 occurs while the forwarded zones read. Whether "a momentary J7 dropout never faults": proven by tests up to 15 s (reading hold, prestart test above) and, on the Pico alone, 200 s (test_safety_guards.c:3962); the 20 to 300 s ESP+Pico combination is proven only by the sim with the assumption above, not by a firmware test. A Pico that is not yet updated, or an ESP without the DRDY provider, still faults a J7 dropout of more than 15 s at once.

## 2. Why every x1 row carries "low confidence"
Set in autotune_engine_allzones_relay.c:1548-1552, per zone, when (a) the largest Kp candidate exceeds twice the smallest (`kp_cmax > 2.0 * kp_cmin`, line 1550), or (b) the zone weights differ by more than 1.3 (`wmax > 1.3 * wmin`, line 1551), or (c) the dwell did not soak (NOT_SOAKED, line 1552). Nominal x1: weights 0.935 / 0.955 / 1.110 (ratio 1.19), so (b) is not it; dwell soaked (flag set absent); so (a). The candidates are Tyreus-Luyben `w*ku/2.2` = 0.0471 / 0.0481 / 0.0560 against the final (middle, capped) Kp 0.0223 / 0.0228 / 0.0265: the largest candidate is at least 2.11 times the final, so cmax / cmin >= 2.11 > 2 (only the TL candidate and the final Kp are observable from outside; the SIMC and relay-point candidates are local variables). Fast x1 and slow x1 the same (ku-based TL 0.0459 vs 0.0210, 0.0829 vs 0.0252: ratios 2.2 and 3.3); the x1.5 fast row has TL/final 1.64 and no flag. Text the user sees (zones_page.html:4044/4053): "Note: low confidence for zone 1, 2, 3 (the three gain estimates disagree by more than 2x, or the zones heater weights differ by more than 1.3x). The gains are accepted and are the middle estimate, capped at the relay point; check how the firing tracks." The result still accepts; the flag is not in AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS.

## 3. x1.5 nominal and slow, bottom zone without a loss model
At the dwell, `az_ws_dwell_result` (autotune_engine_allzones_fit.c:733-746) refits the loss model with `aaz_loss_two_point(t_amb, t_cp, u_cp, t_test, u_inf, &m2)` (autotune_allzones_ident.c:313-326); it returns false when the solved alpha or beta is negative (`ok = ... a >= 0.0 && b >= 0.0`) and the zone keeps no model (`continue`), result flag SECANT_K (0x1), alpha/beta NaN. Values, recomputed from the printed outputs (T_cp = 19 + 0.75 x 891 = 687 C, T_test 910 C, u_inf = (910 - 19) / K; bottom K is the common secant K 2408 so its u_inf is approximate): nominal x1.5 bottom u_cp 0.293, u_inf 0.370 -> alpha +4.7e-4, beta -2.5e-5 (in units of 1e-9 scaling; negative); middle u_cp 0.250 -> beta +4.4e-5 (accepted); slow x1.5 bottom u_cp 0.380, u_inf 0.484 -> beta -2.7e-5. The bottom's checkpoint duty rose too little against the dwell duty, which the radiation term cannot explain with a non-negative coefficient (the heavier kiln was not stationary at the checkpoint). The user sees on the results page: "Note: no loss model for zone 1 (the dwell could not refit it exactly). Accept saves one K for that zone, used at every temperature, so its hold feedforward is less accurate away from the test temperature." (zones_page.html:4045-4046). The next firing loses the temperature dependence of the hold feed-forward for that zone only (it uses one K); the gains Kp/Ti are unaffected. In the sim this zone's bisque hold-0 firing on x1.5 nominal ends -1.17 cone (peak 1035 C), against -0.30/-0.32 for the zones with a model; I did not isolate the feed-forward from other causes.

## 4. Slow plant x1, plain cone 6 (-0.64 / +0.01 / -0.91): the weak-zone rule in the last 100 C
Timeline (5 min steps; sim zone order bottom/mid/top; the full 5 min table from 6.0 h is in C:\wt\rehearsal_out\f2\TL6_x1_v2.txt). Last 100 C (target 1122 C and above) and the hold:
| t (h) | setpoint (all zones) | reading | duty | lock mask | released mask / held s | lead excess E / laggard shortfall S (cone) |
|---|---|---|---|---|---|---|
| 7.58 | 1122/1104/1104 | 1095/1122/1109 | 1.00/0.89/1.00 | bottom (125-3125 s held, ended 7.75) | 0 / 2795 | -7.88 / 9.92 |
| 7.83 | 1137 x3 | 1116/1133/1124 | 1.00/1.00/1.00 | 0 | 0 / 3201 | -6.74 / 8.13 |
| 8.17 | 1157 x3 | 1143/1159/1148 | 1.00/0.90/1.00 | 0 | 0 / 3201 | -4.71 / 5.99 |
| 8.50 | 1177 x3 | 1167/1179/1167 | 1.00/0.92/1.00 | 0 | 0 / 3201 | -3.12 / 4.11 |
| 8.83 | 1197 x3 | 1189/1198/1184 | 1.00/0.93/1.00 | 0 | 0 / 3201 | -1.68 / 2.46 |
| 9.17 | 1217 x3 | 1208/1218/1199 | 1.00/0.95/1.00 | 0 | 0 / 3201 | -0.32 / 1.22 |
(The 7.58 to 7.67 h rows show a one-time 18 C drop of the middle and top setpoints from the schedule while the bottom was locked: cause not verified; it coincides with the segment change 0 to 1 and the lock release, and is probably the lead back-off, WZR_LEAD_BACKOFF_C 10 C below the lowest candidate, released at 3 C/min, rule in profile_executor_ramp_assist.c:1205-1260; from 7.75 h all three setpoints are equal.) The run ended at 9.25 h by the schedule reaching 1222 C, not by the heating-end rule: release reason 0, "fix" time none (`wzr_finish_req` never set; the end tests are equal_miss E >= S and backstop E >= 0.30, ramp_assist.c:1192, WZR_BACKSTOP_EXCESS_CONE profile_executor_weak_release.h:38). Why the middle zone ends at +0.01: E, the lead excess, was negative throughout (-0.32 at the last row; the leads are themselves below the plan, because bottom and top are at duty 1.00 from 6 h and the middle at 0.95 on a kiln whose element margin is almost zero at 1200 C), so the rule has nothing to allow: it never raises a lead above the schedule, it only holds leads down while a laggard is a candidate and ends the heating when the lead excess reaches the shortfall; with E < 0 and S = 1.22 neither end fires, and the run follows the setpoint to its end. Two laggards with one lead is not the reason by itself: the code takes the lowest candidate as the reference for all leads (ramp_assist.c:1226-1230), so two laggards give the same back-off as one; the lead is simply not ahead. The remaining question I could not answer from this timeline: the arrival gate waited 0 s at the end although the top zone is about 19 C short (gate 0.00 h in the row); why it did not wait or stall-test is not determined here.
