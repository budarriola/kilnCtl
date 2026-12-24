# One-zone large kiln audit (simulation only)

Status: measured in host simulation on origin/dev cadbcf949 plus default-off harness switches (no production code changed). No bench kiln exists, so every number is simulated; real-kiln rates are not measured here. Measured and argued statements are kept apart below.

## 1. Plant

Measured setup. The whole owner-size kiln as ONE zone: total power 10.49 kW (sum of the three zones), three times the per-zone loss (q_w 1750 nominal, 2400 slow, 1400 fast), capacity c_tot times the summed zone multipliers (97 kJ/C at mass x1 = 22000, ideal cold rate about 6.5 C/min), one tube thermocouple at mid height (sensor bias 0.7161, tube wire 2.549 mm, tube lag model as in ATHIGH). Variants: mass x1, x1.5, x2 (22000, 33000, 44000 J/C per zone unit; x3 = 66000 as the "real-rate bracket"), power 1.0 and weak 0.7. First response (own relay to +1 C) 138 s (raw 166 s). The hold duty model matches the plant truth (for example 0.605 vs 0.602 at 1200 C).

What the existing one-zone switch really models. `KILN_TCD_ONE_ZONE` in `sim_tube_study.c` sets `zone_count = 1` on the owner preset, which keeps zone 0 ALONE: the bottom zone, about 3.72 kW (35 percent of 10.5 kW), one third of the loss and capacity (owner_real: zone_c_mult 2.11, bias 0.40). It is a third of a kiln, not a whole kiln, and only the TC-drop rows use it. The only one-zone autotune preset in the stress sims is the small fast `size_20min_1z`. New switches added here: `KILN_ONEZONE=1` (mirror harness, `sim_tube_study`) and `RX_ONEZONE=1` (`sim_realexec`, production executor), plus `RX_PWR_X` (aged elements from the start) and `RX_J7_SAME`.

## 2. Wizard-only settings

Measured by code reading. For a one-zone kiln the wizard stores thermo_mask, tc_type, cal_offset, tc_sheath_tau_s (60 s for a protected TC), relay_mask, ct_mask, max_temp_c, max_ramp_c_per_hr (owner 300) and optional kiln volume. No PID or model. The harness runs confirm: every run started with bootstrap PI on the zone (1), zones 1, checkpoint tick set, and a start estimate printed.

Problem found by reading: `wizardAzRecommend` (setup_wizard_page.html:1470) recommends "Autotune all zones" only for two or more heater zones. For one zone, step 9 (line 1553) links to "Run autotune on this zone" on /settings/zones, where both the old single-zone card (posts `zone=...`, handled by `autotune_start_single`) and the all-zones card (`scope=all`, dashboard_autotune_http.c:692-760) exist. So the old `autotune_engine.c` path is reachable for a one-zone kiln. It was NOT simulated here.

## 3. All-zones autotune on one zone

Mirror harness grid: 2 plants (nominal, slow) x mass 22000/33000/44000 x power 1.0/0.7 x T_test 910/1000/1100/1200/1250 x CT on/off = 120 rows (`onezone_main.csv`). Real-rate x3: 40 rows (`onezone_real.csv`). Fast plant x1/x2: 40 rows (`onezone_fast.csv`).

Main grid, per unique run (60): accepted at the stated level 28; accepted at a lowered test 4; finished but blocked by flags 6; checkpoint stop, no result 22. CT and no-CT results are identical in 60/60 pairs (real 20/20, fast 20/20). Zero guard trips during any autotune. Completed runs took 8.8 to 15.5 h, never above the 16 h cap. Examples, nominal 22000 power 1.0, accepted at all T (8.8, 9.5, 10.3, 11.3, 12.6 h); nominal 44000 power 1.0 accepted at 910 and 1000 (14.2, 15.3 h), checkpoint stop from 1100; power 0.7 at x1.5 and x2 checkpoint stop from 1000. Real-rate x3: no accepted result at all (13 checkpoint stops, 7 blocked of 20; even 910 C power 1.0 is blocked at 15.7 h). Fast plant: 11 of 20 accepted.

Start estimate: the start estimate (10.09/10.49/10.93/11.37/11.59 h at 910/1000/1100/1200/1250) is 1.7 to 3.0 h short of the engine's own estimate at start (11.8/12.5/13.3/14.2/14.6 h), and actual hours exceeded the start estimate in places (15.5 h actual vs 11.4 h at 1200). Gains versus oracle (ultimate-point rule): Kp ratio 0.42 to 0.57 (median 0.48), Ti ratio 0.77 to 1.05 (median 0.85): conservative proportional gain.

## 4. Firings with the autotune result

Mirror harness (60 gain rows, 360 firings; CT equals no-CT): 109 outside +-0.35 cone. Cone 04 hold 0 reads -0.42 to -1.16 everywhere: a mirror artifact (no dwell phase), the real executor gives +0.01 to +0.26. 22 count-mode G1 "heating failed" trips, all on weak (power 0.7) slow-plant rows, kiln stalls near 1050-1075 C, first trip 12.6-18.5 h, cones -1.46 to -4.41. Hold-10 overshoot at power 1.0: peak minus target up to +5.0 C (cone 04), +4.2 (6), +3.8 (10).

Real executor (`sim_realexec`, production code), 6 plants (nominal and slow x 22000/33000/44000), gains from a 1000 C autotune, elements aged 1.0/0.9/0.8 from the start, 6 profiles, one zone vs a three-zone control on the same plants; CT vs no CT identical in 108/108 pairs.

| elements | one zone (x1, x1.5) | three-zone control |
|---|---|---|
| 1.0 | 20 of 24 within 0.35 cone, 4 over (worst +1.65), 0 faults | 23 within, 0 over, worst -0.36 |
| 0.9 | 15 within, 5 over (worst +1.82), 4 faulted (G1) | 19 within, 3 under (worst -0.59), 2 faulted (G4) |
| 0.8 | 13 within, 3 over, 8 faulted (all G1 heating failed, 13-19 h) | 11 within, 5 under (worst -0.98), 8 faulted (G4 drift, 15-27 h) |

x2 one zone: power 1.0 5 of 12 over (worst +2.20), 0.9 2 faulted, 0.8 4 faulted (three-zone x2 control invalid: its autotune gave no gains). v2 33000 power 0.7 cone 6: faulted G1 at 15.9 h, peak 1059 C (-9 cones). Finish-short never latched in one zone; the three-zone control latched once (-0.41 vs one-zone +1.82).

## 5. Peer-zone rules with one zone

| rule | file:line | one-zone result |
|---|---|---|
| finish-short latch EA-11 | profile_executor_ramp_assist.c:562-575 (comment 556-559) | never latches (single-TC kiln) |
| weak release | ramp_assist.c:1211 | returns 0, nobody left to hold back |
| finshort guard 4 end | profile_executor_relay_io.c:1773-1795, thermal_guard.c:1297-1304 | needs `wzr.rel_mask != 0`, never true: never ends |
| guard 1 relief | thermal_guard.c:440-471 | needs corroborating peer (35 C / 50 C between, MIN 600 C): none, so CT does nothing |
| guard 4 below band | thermal_guard.c ~1275-1291 | no peer need, but G1 fires first |
| guard 8 cross-zone | thermal_guard.c:1342-1360 | inert |
| ride-through | profile_executor_ridethru.c:115-126 | refused: no other working zone |
| Pico J7 second reading | Pico S2 75 C/120 s, S10 warn only | never decided in the runs (J7 independent vs following gave identical rows) |

TC drop rows (real executor, 1.5x, hold 10, cone 6): one zone, open for 3, 10, 15 s no fault; 18, 22, 30, 60, 300 s and permanent all FAULT through guard 7 at the 15 s hold expiry (ramp loss cone -18, hold -0.52). Three-zone control rides through every duration. False-low step -30 C on the ramp is undetected and finishes +1.77 cone; -30 in hold ends in a G1 fault; -50/-100/-200 fault; +50 undetected (-3.46 cone); slide on ramp +2.66 cone undetected (three-zone +2.92); frozen reading caught.

## 6. Problems

| # | problem | severity | evidence | fix direction |
|---|---|---|---|---|
| 1 | weak or aged one-zone kiln faults by guard 1 where a 3-zone kiln finishes late | would fault a healthy kiln | rx power 0.8: 8 of 24 faulted; 0.9: 4 | owner wants finish short: peer-free finish-short path for a single zone |
| 2 | one-zone over-fire +0.5 to +2.2 cone on slow/heavy plants | over-fire beyond 0.35 cone | rx plants rows, x2 5 of 12 | heating-end/weak-release rule that needs no peer |
| 3 | TC open longer than 15 s faults (18 s measured) | would fault a healthy kiln | rx fault rows | one-zone hold-last-duty ride-through for short drops; permanent loss stays a fault |
| 4 | false-low step <= -30 C and slides undetected | over-fire +1.8 to +2.7 cone | rx fault rows | J7 plausibility check with lower margin than 75 C |
| 5 | wizard offers single-zone autotune for one zone | cosmetic until measured | wizard :1470 | recommend all-zones scope for one zone, simulate single-zone engine |
| 6 | autotune checkpoint stop on 37 percent of heavy/weak runs, none complete at x3; start estimate 1.7-3 h short | under-fire (no result) | main/real csv | estimate from engine start estimate; revisit cap |
| 7 | label G7 vs G8 "frozen" inconsistent in sim output | cosmetic | sim logs | rename |

## 7. Not measured
Single-zone `autotune_engine.c` path; vertical gradient, switched-load staggering and inrush of one big relay; real-kiln rates; guard 8 with a configured threshold; Pico J7 absent; clean-worktree full host tier run (the default `sim_tube_study` run was still going at commit time; no FAIL line had appeared; `sim_realexec` selfcheck passed).

## 8. Reproduce
Build: `tools\build_host_tests.ps1 -OutDir C:\wt\onezone_out\b -Only 'sim_tube_study|sim_realexec'` (set `KILN_TUBE_PART=ownerfit KILN_OWNERFIT_ITERS=0` so the build run is short).
Mirror: `python docs/sim/data/onezone/onezone_run.py <sim_tube_study.exe> <outdir> <csv> --grid main|real|fast`; tables with `onezone_tables.py`.
Gains: `KILN_TUBE_PART=rehearse KILN_ONEZONE=1 KILN_TUBE_CT=1 KILN_OWNERREAL_VARIANTS=<v> KILN_TUBE_CTOT=<c> KILN_TUBE_TTEST=1000 KILN_REH_ROWS=B KILN_REH_RXONLY=1` (outputs `reh_v*_c*.txt`, three-zone `reh3_*`).
Executor: `python docs/sim/data/onezone/onezone_rx.py <sim_realexec.exe> <outdir> <csv> reh_v0.txt reh_v2.txt --grid power|power3|plants|plants3|fault|fault3 [--threezone]`; tables `onezone_rx_tables.py`.
