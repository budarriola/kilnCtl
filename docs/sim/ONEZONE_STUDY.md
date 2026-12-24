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

## 9. Safety thermocouple (Pico J7) as the second reading on a one-zone kiln (package onezone1, 2026-12-24)

Status: measured in host simulation on origin/dev cadbcf949 plus the audit's default-off harness switches plus a scratch patch (`docs/sim/data/onezone/fs_scratch.patch.txt`, never applied to production). No bench kiln, no board touched; every number is simulated. Measured and argued statements are kept apart: sections 9.4 to 9.7 are measured, 9.1 to 9.3 are code reading, 9.8 to 9.10 are argued from both.

Owner context (2026-12-24): many kilns of the owner's size have a single thermocouple, so one zone. Decisions in force: a stalled, weak or aged kiln finishes short (ends DONE with a notice, not a fault); a healthy kiln is never faulted; a momentary thermocouple drop never faults; over-firing is as bad as under-firing (0.35 cone); no decision may use a stored normal current as a ratio.

### 9.1 What the executor knows about the safety thermocouple today (code reading)

- The Pico's own J7 reading reaches the ESP in the link status frame (`safety_link_status_t`: `tc_temp_c`, `tc_fault`, flags, `borrowed`/`borrowed_known`, age). The executor already receives it every tick: `thermo_channels_read()` fills a virtual channel 3 (`THERMO_J7_CHANNEL`) of `ThermoChannelSnapshot` (`raw_c[3]`, `ok[3]`) from the safety link provider (`thermo_channel_read.c:103-110`, registered at control bring-up). `ok[3]` is `thermo_j7_sample_ok()`: link up, peer protocol at least 19, TEMP_VALID set, TC_NOT_INSTALLED and TC_INJECTED clear, finite, age at most 3000 ms (`MAX31856_CONTROL_MAX_AGE_MS`). The snapshot has no age and no "borrowed" bit, and `profile_executor.c:1506-1555` only reads channels named by a zone's `thermo_mask`, so with a one-zone kiln on channel 0 the J7 value sits in the snapshot and nothing looks at it.
- The comment at `profile_executor_ramp_assist.c:559-561` ("The Pico TC reading is not available to the executor") is out of date since the A2 virtual channel (ZONE_SENSOR_RELAY_FLEX_PLAN).
- Separate sensor or not: `safety_tc_is_separate_physical_sensor()` (`safety_link.h:1942`) is true unless a V3 frame confirmed `borrowed` (the Pico reads a zone's forwarded reading instead of its own J7). It is used by the dashboard (`safety_tc_is_separate_sensor` in `/api/status`) and the LCD, not by the executor. It is not in `thermo_j7_sample_t`, so the executor cannot tell a borrowed J7 (identical to the zone reading, no second opinion) from a separate one today.
- J7 as a zone: `ridethru_zone_uses_j7()` (`profile_executor_ridethru.c:95`) is true when a zone's `thermo_mask` has bit 3. Then it is that zone's only sensor and cannot also be the second opinion for the same zone. For a one-zone kiln the J7-as-zone case means there is no second reading at all.
- The Pico itself: S1/S2 (75 C over setpoint for 120 s, `CHAMBER_AGREED` placement only), S10 safety-vs-zone disagreement is WARN only with defaults 200 C / 300 s (`safety_guards.h:250`). Nothing the Pico does ends or relaxes a firing on a one-zone kiln. `tc_placement_mode` (CHAMBER_AGREED or EXTERNAL_OVERHEAT) is Pico configuration; the ESP does not read it into the executor today.
- Placement relation to the zone thermocouple: unknown to the firmware. Nothing records where J7 sits, its tube, or its lag. In the simulation the two sensors share one chamber, so the relation is a free parameter (section 9.3); the healthy offset is bounded only by the measurements in 9.4, not by anything physical known about a real kiln.

Verdict: yes, J7 is usable as a corroborating second reading, in a kiln where it is a separate, installed, in-chamber sensor, valid and fresh. It carries value (and a 3 s validity age), not its own history, so a rate (not climbing) needs a small ring in the executor (the same 10 x 30 s ring `arrival_settle_tick` uses). It is the only second reading a one-zone kiln has, and it is the same signal a multi-zone kiln could fall back on when its peers are unavailable (all peers faulted, in ride-through, or on/off). It is not a substitute where J7 is borrowed, the zone itself, absent, EXTERNAL_OVERHEAT placement, or not valid.

### 9.2 Every site that needs a peer, and what a safety-thermocouple substitution must guarantee

| # | site (file:line on origin/dev) | what needs the peer | one-zone result today | a J7 substitution must guarantee |
|---|---|---|---|---|
| 1 | `profile_executor_ramp_assist.c:562-575` `arrival_finish_short_corroborated` | EA-11: another valid zone within 35 C that is itself stalled or in the arrival band | never latches | J7 separate, valid, fresh, within the band of the zone and itself not climbing; evaluated per tick, never from a stale sample |
| 2 | `ramp_assist.c:579-587` `arrival_finish_short_peer_near` | a latch spanning segments keeps the cross-check alive | latch dropped | the same predicate; a J7 that went invalid drops the latch exactly like a lost peer |
| 3 | `ramp_assist.c:1186-1211` `weak_release_candidates` | hold back a weak zone only if another driving zone is healthy | returns 0 | none needed: with one zone there is nothing to release or hold back; the finish-short end must not depend on a release (site 4) |
| 4 | `profile_executor_relay_io.c:1773-1795` `finish_short_drift_end` | guard 4 drift end needs `wzr.rel_mask != 0` (a weak release earlier in the run) | never true, a drift trip faults | an end that does not need a release when J7 corroborates, with the same current and climb evidence guard 4 already demands |
| 5 | `thermal_guard.c:440-471` `g1ct_relief`/`g1ct_between` | guard 1 relief needs a peer within 35 C (or two within 50 C) plus own current | CT does nothing | J7 as the corroborating peer; the 600 C floor, the not-falling slope gate and the current evidence stay |
| 6 | `thermal_guard.c:78-86` `g4f_peer_far_below` | the "odd one out" check of the guard 4 finish-short end | passes (no peer far below) | J7 far below the zone must veto |
| 7 | `thermal_guard.c:1342-1360` guard 8 cross-zone | disagreement between zones (threshold not set by default) | inert | an optional J7 versus zone comparison (candidate d) |
| 8 | `profile_executor_ridethru.c:115-126` `ridethru_try_enter` (line 126) | a heater zone rides through only if another heating zone works; the ride-through then follows that neighbour's duty (`ridethru_pass1`, `ridethru_pick_neighbor`) | refuses: guard 7 faults at the 15 s reading-hold expiry (`TC_HOLD_S`) | a reading to control on while the zone sensor is gone (J7 plus offset), valid and fresh; the offset learned while both were healthy; a bound on how long it may last |
| 9 | `ridethru.c:317` `tcstep_peer_moved` and the step notice | a reading step is real only if no peer moved with it | notice only (advice), no action | J7 not moving with the zone is the evidence for a false step |
| 10 | `profile_executor.c:1519-1555` peer arrays | guard 1 and guard 8 peers are indexed by zone (size `MAX31856_CHANNEL_COUNT`) | one entry | an extra entry, or separate `j7_c`/`j7_ok` inputs (cheaper on the stack) |

Argued, not measured: sites 6, 7, 9 and the multi-zone fallback (all peers gone) are not simulated here.

### 9.3 Method (what was run)

Harness: `sim_realexec` with the audit's `RX_ONEZONE=1` (the whole 10.5 kW kiln as one zone) built with the scratch patch `docs/sim/data/onezone/fs_scratch.patch.txt` (production executor code plus harness, on origin/dev cadbcf949 and the audit commit; never applied to production, sources restored in this worktree after the runs). The patch registers the J7 provider for a one-zone kiln (`RX_J7SRC=1`), runs the Pico's J7 as a second sensor chain on the same chamber (`RX_J7_SHADOW=1`, its own noise, stepped with the same duty and the same element faults; thermocouple faults hit only the zone's chain) and carries the candidate rules behind the bit mask `RX_J7R` (1 latch corroboration, 2 guard 1 relief with J7 as the peer, 4 direct finish-short end at the guard 1 trip, 8 current evidence for that end, 16 ride-through on J7, 32 disagreement fault, 64 disagreement hold, 128 guard 4 end without a release, 256 statistics only). Defaults are off; the self-check passes with the patch applied.

Sensor scenarios for J7 (what its placement could be; the real relation is unknown, section 9.1): `s0` same design as the zone's (own noise); `s1` bias 0.4 (sits farther from the elements); `s2` bias 0.9 (close to them); `s3` bare fast junction, no tube; `s4` heavy slower tube (20 mm, 4 mm wire); `twin` reads the zone's own pre-fault reading; `borrowed` the Pico borrows the zone's reading (not a separate sensor); `none` no J7 for the executor (today). Grids: weak/aged = 6 plants (nominal and slow, 22000/33000/44000 J/C) x elements 0.9/0.8/0.7 x CT or no CT x 6 profiles (cones 04, 6, 10; hold 0 and 10 min) = 216 firings per candidate (audit gains from a 1000 C autotune); healthy = the same plants at power 1.0 (36 firings); fault = plant v0 x1.5, h10 cone 6, 19 fault kinds injected at the true 1000 C on the ramp or in the peak hold (38 firings; the audit's rows plus detached, dead element, welded relay, weak element, K4); band = 72 firings per sensor scenario at powers 1.0 and 0.8; j7fault = a fault of J7 itself with a healthy zone.

### 9.4 Measured: the healthy disagreement band

Over 72 whole firings per sensor scenario (every plant, profile, power 1.0 and 0.8), at readings of 300 C and above, zone minus J7: `s0` -0.3 to +0.3 C; `s1` +4.8 to +17.2; `s2` -10.1 to -2.7; `s3` -7.6 to +6.4; `s4` -1.1 to +1.3 (files `fs_band_s*.csv`). So a healthy pair differs by up to 17 C in this model, mostly a constant that scales with the temperature, plus a ramp-lag term of at most a few C. The statistic the detector uses, the 30 s mean of the difference minus its own mean 60 to 120 minutes earlier, stays at or below 6.1 C (s1), 3.5 (s2), 5.0 (s3), 1.3 (s4) over every healthy and weak firing (0 alarms in 252 healthy firings and 864 weak/aged firings). The 35 C peer band of the multi-zone rules therefore fits the absolute difference with room (17.2 C worst); a fixed absolute band cannot detect a -30 C step on a pair that may differ by 17 C healthy, a difference from its own earlier history can (limit set at 20 C, 3.3 times the worst healthy statistic). The weak point: all of this is the model's sensor bias and tube lag; the vertical gradient of a real kiln, a lid or door effect, or a J7 mounted in the lid are not in it.

### 9.5 Measured: weak and aged kiln (ONEZONE-1), candidates (a) and (b)

Baseline on the same 216 firings (the audit's, reproduced): 31 of 108 CT firings fault by guard 1 (0.9: 6, 0.8: 12, 0.7: 13 of 36 each); CT and no-CT rows are identical (CT does nothing without a peer). "Fixed" = ends DONE (finished short) instead of a fault. Cone error is at the end of the firing.

| candidate | what it is | guard 1 faults left (0.9 / 0.8 / 0.7, of 36 each) | outcome of the 31 | healthy rows changed |
|---|---|---|---|---|
| today | no J7 | 6 / 12 / 13 | fault | - |
| A0.15 | direct end at the guard 1 trip when the zone is below target, not falling, J7 within 35 C and J7 rise under 0.15 C/min | 2 / 10 / 0 | 19 fixed, 12 still fault: J7 rises 0.15 to 0.21 C/min on the same plateau (the same crawl the zone has), so a 0.15 floor on J7 is a coin flip | 0 |
| A (stall 0.3) | the same with J7 rise under 0.3 C/min (twice the guard's floor) | 0 / 0 / 0 | 31 of 31 finish short, ended at the very tick guard 1 would have tripped (end time minus today's fault time = 0.0 h in all 31); 24 are under-fired, cone errors 0.9: -2.2 to -0.8, 0.8: -10.3 to -1.5, 0.7: -19.9 to +0.6 (median -2.1 / -6.7 / -9.8) | 0 |
| A, band 15 or 50 C | | 0 / 0 / 0 | identical to 35 C (the plateau offset is well inside 15 C in all scenarios) | 0 |
| A on s0, s2, s3, s4, borrowed-gated, none | other J7 placements | 0 / 0 / 0 for s0-s4; unchanged from today for `borrowed` (gated off) and `none` | 216 of 216 firings identical to today when J7 is absent or borrowed | 0 |
| B = A + current evidence | where a current sensor exists the window must show current (at least half of the rail seconds, the absolute 1.5 A floor, no stored normal) | 0 / 0 / 0 | identical to A (all the weak rows show current); without a sensor the gate is skipped and the rows equal A, so no-CT rows are fixed too | 0 |
| C = latch + guard 1 relief with J7 as the peer (mode 3), plus guard 4 end (mode 131) | the "substitute J7 for the peer" reading of the existing multi-zone rules | 0 | NOT a fix: the run never ends. 27 of 31 firings are still running at the 40 h cap (cone +3.3 to +5.7 on the 0.8/0.9 ramps, -1.2 to -11 on the 0.7 rows), 4 finish over-fired (+1.0 to +2.3) | 0 |
| A + plateau P (1, 2, 4 h) | hold guard 1 off for P hours of agreed plateau, then end | 0 | P = 1 h: 0.9 cone10 cone error -2.2 to +0.06, 0.8 cone6 -2.4 to -0.9; P = 4 h: up to +2.28 over-fired; "over" rows rise 10 to 14 at 0.9 and 8 to 10 at 0.8; the cone moves about +0.6 to +1.3 per hour on cone 6 and 10 plateaus, so a time-only plateau cannot hit +-0.35 across plants | 0 |

Reading: the existing relief and latch need an end. With the peer replaced by J7 they only postpone the problem to the 40 h cap and over-fire (negative result, kept as the reason for rule A). Rule A is the smallest thing that works: it keeps guard 1's own judgement (15 min at the rail, rise below the bar) and replaces "fault" by "finish short" when a second sensor agrees that the kiln really sits there. Over-firing is not made worse in any firing (cone rise over today's non-faulted rows: 0 of 216 for every candidate). The one firing that ends over (0.7, cone 10, hold 0, plant 44000, +0.61) was over-fired before the stall (the audit's ONEZONE-2); finishing it short is still better than its fault.

### 9.6 Measured: thermocouple lost (ONEZONE-3), candidate (c)

Rule: while the zone reading is invalid (after the 15 s reading hold) and J7 is usable, the executor controls on J7 plus an offset, learned from the last up to 10 one-minute means of (zone - J7) at 300 C and above (3 needed). Plant v0 x1.5, h10 cone 6, power 1.0, open for 3, 18, 30, 60, 300 s and permanent, on the ramp or in the hold (the audit's rows): today 3 s rides through (the reading hold), 18 s and longer fault by guard 7 at the hold expiry (ramp: end 6.56 h, cone -18; hold: -0.52). With the rule all 12 firings finish: cone error -0.11 for every duration up to 60 s, -0.11 / -0.21 at 300 s and -0.50 (ramp) / -0.21 (hold) when permanent on s1; on s2 +0.11 / -0.05, s3 -0.06 / -0.07, s4 -0.15 / -0.15. Offset rule: additive and ratio (rise above ambient) are equal for every duration up to 300 s and the additive is better for the permanent loss on s1 (-0.50 against -0.71); additive is kept (simpler, no ambient needed). Note this substitutes a reading and lets the existing PID, guards and end rule run closed loop on it; the production ride-through follows a neighbour's duty open loop (`ridethru_pass1`) and there is no neighbour here, so the production form is a different mechanism, not measured. Below 300 C or with fewer than 3 minutes of agreed history the rule does not apply (fault as today).

### 9.7 Measured: false-low step and slide (ONEZONE-4), candidate (d)

Rule: reference = mean of the 5 minute means of (zone - J7) from 60 to 120 minutes ago (readings of 300 C and above; 2 h of history needed); deviation = the 30 s mean of (zone - J7) minus the reference; alarm when it is below -20 C for 120 s, or the instantaneous value is below -100 C for 5 s. Action fault (mode 52) or hold (control on J7 plus the reference offset for the rest of the firing, latched). Fault rows (same 38 firings, today -> hold; D = ends DONE, F = fault, end hour, cone):

| fault | today | hold on J7 (R2) |
|---|---|---|
| step -30 ramp / hold | D 9.56 h +1.77 / F +0.59 | D -0.47 / D -0.10 |
| step -50, -100 ramp | F 6.68 h, -16.7 | D -0.48 |
| step -50, -100 hold | F +0.22 | D -0.12 / -0.24 |
| slide ramp (0.3 C/min) | D +2.66 | D -0.51 (alarm after about 3600 to 4400 s) |
| stuck low (nstuck) ramp / hold | F -13.9 / D +0.54 | D -0.48 / D +0.28 |
| pulled (reads ambient) ramp / hold | F -16.7 / +0.22 | D -0.48 / -0.24 |
| detached ramp / hold | F -16.7 / +0.24 | D -0.50 / -0.22 |
| step +50 (false HIGH) ramp / hold | D -3.46 / -0.40 | same (a zone higher than J7 never triggers) |
| frozen | F (guard 8, 10 min) | same (guard 8 acts first) |
| dead element, welded relay, K4 open | F | same, correctly (a real fault, not a sensor one) |
| weak element 50 % ramp | F -11.65 | D -11.65 (rule A) |
| open 3 s | D | same |

Totals over 38 firings: hold better 24, same 14, worse 0, newly over-fired 0 (on s1; s2/s3/s4 24 each; dth 10: 25; ratio offset: 24; J7 absent or borrowed: 38 same; borrowed with the separate flag ignored: 2 rows turn into a quiet "finished short" instead of the fault, the reason the flag must gate). Fault action (mode 52) turns the -30 ramp step (D +1.77) and the +50 steps into faults at 6.6 h and is worse in 5 rows: the owner rule "never abort a running firing while one thermocouple works" and the cone numbers both favour hold. Detection time after the injection (resolution 36 s): large steps and pulled or detached junctions under 30 s (the 5 s path), -50 and -100 steps 114 to 140 s, -30 step 139 to 160 s, stuck 490 to 540 s, 0.3 C/min slide 61 to 73 min. False alarms: 0 in 252 healthy and 864 weak/aged firings (s1, s2, s3, s4, twin, and limits of 10 and 20 C).

A fault of J7 itself with a healthy zone (j7fault grid, J7 steps or slides low or high from 1000 C; the Pico's own copy of J7 keeps its true value in this harness): if the rule acts on either sign of disagreement it follows the wrong sensor: J7 low by 20 C: +0.79 cone, by 30 C: +1.45, by 50 or 100 C or a 0.3 C/min slide: a guard 1 fault at 6.7 or 8.3 h. Acting only when the zone falls AWAY from J7 (zone lower) removes all four low cases (today's -0.11 in every row). The residual: J7 reads 50 C HIGH: -3.87 cone (under-fired, healthy zone; the same as a zone false-high today), never over-fired. This asymmetry is part of the recommendation; it means the rule can never make the control reading lower than the zone's own.

### 9.8 Recommendation

One rule set, all behind the same gate G: "the safety thermocouple is usable" = link up, peer protocol at least 19, J7 sample ok (TEMP_VALID, not NOT_INSTALLED, not INJECTED, finite, age at most 3 s), confirmed separate (not borrowed, and the Pico placement is CHAMBER_AGREED), not itself used as a zone. Anything else: today's behaviour exactly (measured: 216 of 216 weak firings, 36 of 36 healthy, 38 of 38 fault rows identical with J7 absent or borrowed).

1. ONEZONE-1, finish short (candidates A and B). At the tick guard 1 would trip HEATING_FAILED on a one-zone ordinary firing (not autotune, `continue_on_zone_trip` off): all of: G; the zone reading at least 600 C and more than the progress band (3 C) below its arrival reference; the guard 1 window's own least-squares slope at least -0.5 C/min (not falling; the existing g1ct gate); |zone raw - J7| at most 35 C (`EXEC_FINISH_SHORT_PEER_C`); J7's 300 s rise under 0.3 C/min (twice `THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN`); if the zone has a proven-live current sensor, current at or above the absolute floor for at least half of the window's rail seconds (the existing g1ct on-fraction), no condition otherwise. Then end DONE with heat off and a "finished short" notice instead of the fault. Do not wait for a weak release (site 4); do not use the latch. No plateau extension (a time-only one over- and under-fires the same plants; see 9.9).
2. ONEZONE-3 (candidate c): zone reading invalid after the reading hold, G, at least 3 minutes of one-minute (zone - J7) at 300 C and above in this firing: control on J7 plus the mean of the last up to 10 of those offsets (additive), until the zone reading is valid again; J7 unusable: fault as today; no time cap (the owner's no-cap decision for lost thermocouples); notice.
3. ONEZONE-4 (candidate d, hold, asymmetric): reference and deviation as in 9.7; alarm when the zone is more than 20 C BELOW the reference for 120 s, or 100 C below for 5 s; action: control on J7 plus the reference offset for the rest of the firing, latched, with a notice naming both readings. Never act on the zone reading above J7.

Measured result with the combined set (R2 = 4 + 16 + 64, stall 0.3, deviation 20, big 100): weak/aged 31 of 31 baseline faults finish short, 0 new over-fire, no healthy firing changed (0 of 252 changed, 0 of 864 alarms); thermocouple faults 24 of 38 better, 14 same, 0 worse, 0 newly over-fired; with or without a current sensor the same rows (the current gate removed no row here, so its value is protection against a kiln that shows a flat plateau without current, not measured).

### 9.9 What remains

- A kiln with no separate usable J7 (borrowed, not installed, placed outside the chamber, used as the zone, link down): unchanged, so a weak one-zone kiln there still faults at guard 1 and a lost or false-low thermocouple behaves as today. The setup wizard cannot fix that; a notice can say so (9.10).
- Under-fire of the finish-short end is large for weak elements (cone 6: -1.5 to -9.8; cone 10: down to -19.9): the kiln really cannot go further, but ending at the first guard 1 tick leaves heat work on the table that a plateau would still deliver (about +0.6 to +1.3 cone per hour). A time-only plateau overshoots on some plants (+2.3 at 4 h); a heat-work-aware plateau (end when the estimator reaches the target, or after a cap) is the better design and is NOT measured here (`exec_hold_heat_end` exists only for the peak hold, not on a ramp).
- Step +50 and a false-high zone, a J7 that reads 50 C high (-3.9 cone), frozen readings below 10 minutes: unchanged (under-fire only, never over-fire). A thermocouple lost below 300 C or in the first 3 minutes of agreement: fault as today. A zone reading that is wrong by the same amount as J7 (both low): the Pico's absolute ceiling is the only guard, as today.
- The multi-zone fallback (all peers gone, in ride-through, or on/off) is argued, not measured.
- ONEZONE-2 (over-fire +0.5 to +2.2 on slow or heavy plants) is not touched by any of this.

### 9.10 Production to-do (code reading only, no code written)

1. `thermo_channel_read.h:56-64` / `main_control_bringup.c` provider: add `borrowed`, `borrowed_known` (from `safety_link_get_status`, `safety_link.h:1942` predicate) and the Pico `tc_placement` (Pico config, read it where safety_cfg is cached; EXTERNAL_OVERHEAT means not corroborating) to the sample, plus its age; keep the ok rule. One reader function `exec_j7_usable()` returning value and usable, called once per tick in the pre-lock read (never under `s_exec.lock`, `thermo_channels_read` already is).
2. Executor state: `j7_c`, `j7_ok`, a 10 x 30 s ring (as `settle_ring`), the 10 one-minute offsets, 24 five-minute means, a few counters and latches: about 400 B of zero-initialised state in `s_exec` (PSRAM or bss; no initialised data: `.dram0.data` is 24866 of 25000 B, G1SLOW study). Per zone only if the rules are ever enabled for a multi-zone fallback.
3. Stack: the executor deepest path is 3440 of 3440 B (zero headroom, ENDRULE2 study; path through `exec_halt_impl`, `executor_task_entry` frame 688 B on every path). Every new function `noinline`, locals only in leaf helpers (the `g1ct_*` pattern); the tick-loop call sites add no locals; add one input bool `j7_corrob` to `thermal_guard_input_t` (not two floats). Expect to raise the task stack by 128 to 256 B (owner decision: stack bumps allowed) and verify with a target build, which was not done here.
4. Sites: `profile_executor.c:1506-1555` (take J7 from the snapshot, apply the 9.6 and 9.7 substitution to `combined` before `raw_c[zi]`), `thermal_guard.c:455-471` (J7 corroboration input for `g1ct_relief` is NOT needed for rule 1; the end is in the executor), a new `finish_short_g1_end` next to `finish_short_drift_end` (`profile_executor_relay_io.c:1773`), `profile_executor_ridethru.c:115-126` untouched (the J7 substitution is upstream of it so the zone never goes invalid), `profile_executor_ramp_assist.c:562-587` unchanged (rule A does not use the latch). The finish-short end shares the guard 4 end's DONE path and its refusals (autotune, continue-on-trip).
5. `sizeof(profile_exec_status_t)` is 1808 B: do not grow it. Use existing carriers: `finish_short` plus `weak_reason` for the notice, and a new value in the zone `ridethru` byte (`profile_executor_status.c:791-792`, bit 2 already means J7 zone) for "controlling on the safety thermocouple" and a bit for "zone fell away from the safety thermocouple".
6. Link data freshness: J7 sample ok already requires age at most 3000 ms (`MAX31856_CONTROL_MAX_AGE_MS`) and link up; the rules must read it every tick, treat a stale sample as "no J7" (today's behaviour), and the substitution must drop back to today's fault if J7 stays unusable (measured only with a continuous J7). A Pico older than protocol 20 does not prove its forwarded readings live; for a one-zone kiln the J7-based rules need protocol 19 or later (same minimum as the virtual channel).
7. Tests: sim_realexec rows (weak kiln finishes short with J7 and faults without, borrowed J7 does not corroborate, J7 false-low ignored) plus a negtest per gate (separate flag, band, stall, slope, current, asymmetry). The harness's J7 shadow sensor (`RX_J7_SHADOW`) is the fixture.
8. What the page should say. Finished short: "Finished short. The kiln stopped climbing at <T> C, <D> C below the target. The safety thermocouple reads <J> C and agrees." Controlling on the safety thermocouple: "The zone thermocouple was lost (or read <X> C lower than the safety thermocouple). The firing continues on the safety thermocouple with the offset it had before. Check the zone thermocouple before the next firing." Setup (one-zone kilns only): "No separate safety thermocouple: a kiln that cannot reach its target will stop with a fault instead of finishing short." Do not show these as setup-incomplete items (owner 2026-12-18: a runtime condition is a notice, not a setup item).
9. Owner decision needed before code: hold versus fault for rule 3 (measured: hold is better in every row; a fault ends the firing under-fired), and whether a J7-sourced end may run without a current sensor (measured: no difference in these rows).

### 9.11 Not measured

Real kiln rates (every number is simulated; the sim cold rate is about 3 times too fast, owner 2026-12-19 measurement); a real J7 placement, lag or gradient; a J7 mounted in the lid or door; J7 noise and Pico link latency beyond 100 ms; the Pico's own S1/S2/S10/S5 reacting to the substituted control (the harness keeps the Pico's J7 true); the production form of ride-through (duty follow); a heat-work-aware plateau; the multi-zone fallback; target build, stack and DRAM; autotune with J7 (the rules are off for autotune runs by construction in the end rule, the substitution is not gated and is not measured there); the single-zone old autotune engine; ONEZONE-2 and 5 and 6.

### 9.12 Reproduce

Apply `docs/sim/data/onezone/fs_scratch.patch.txt` to a worktree at origin/dev cadbcf949 plus the audit commit (`git apply`), build `powershell -ExecutionPolicy Bypass -File firmware\KilnFW\App\test\build_host_tests.ps1 -OutDir <dir> -Only sim_realexec` (about 30 s on an idle machine; the exe is `kilnctl_host_tests_sim_realexec.exe`), then
`python docs/sim/data/onezone/fs_run.py <exe> <outdir> <csv> --grid weak|healthy|fault|band|j7fault --cfg none|twin|s0|s1|s2|s3|s4|borrowed|borrowed_ign --env RX_J7R=84 --env RX_J7_STALL=0.3 --env RX_J7_BIG=100 --env RX_J7_DTH=20 --env RX_J7_ASYM=1` (add `--fct 0` for no current sensor, `--fpwr 0.8` for aged elements in the fault grid). Recommended set = `RX_J7R=84` with those values (R2); A alone = `RX_J7R=4 RX_J7_STALL=0.3`; B = `RX_J7R=12`; C = `RX_J7R=3` or `131`; plateau = `RX_J7_PLATEAU_S=<s>`; fault action = `RX_J7R=52`; ratio offset = `RX_J7_OFFRULE=1`; J7's own fault = `--grid j7fault`. Tables: `fs_sum.py` (weak), `fs_ftab.py` (fault), `fs_tab.py` (counts). Data: `docs/sim/data/onezone/fs_weak_*.csv` (R2_* = recommended; none = today), `fs_fault_*.csv`, `fs_healthy_*.csv`, `fs_band_s*.csv`, `fs_j7fault_*.csv`. The files `fs_weak_s1_m*`, `_band*`, `_plat*`, `_st0.15` are the candidate variants of 9.5. Note: an earlier run of the fault table without the pulled-junction path (RX_J7_BIG) left pulled and detached rows at fault; they are in the table above with it on.

### 9.13 As built (package onezone1a, rule 1 only)

Candidate A+B of 9.5 is in production, host-simulated only (no kiln, no board). Where: `finish_short_g1_end()` / `j7w_end_ok()` / `j7w_tick()` in `profile_executor_relay_io.c`, called from the tick loop next to `finish_short_drift_end()`; J7 sample facts in `thermo_channel_read.c` (`thermo_j7_witness_ok`, `thermo_j7_witness_usable`), provider in `main_control_bringup.c`. Conditions: guard 1 HEATING_FAILED, ordinary firing, continue-on-zone-trip off; J7 witness usable (sample rule of 9.1, borrowed confirmed false by a V3 frame, Pico placement 0x0103 cached and CHAMBER_AGREED, not a held value) with a full 300 s window; no other active zone drives the run (any such zone, working or not, keeps the peer paths in charge) and no active zone uses J7 as its thermocouple; zone at least 600 C and more than the progress band below its target; guard 1 window slope at least -0.5 C/min; |zone - J7| at most 35 C; J7 rise under 0.3 C/min; with a usable current sensor, current for at least half of the window's rail seconds. End: DONE, finish_short, `weak_reason` 5 (`j7_end`, `weak_release.e` = zone C, `.s` = J7 C), heat off the same tick. Deviations from the scratch patch: unknown borrowed or unknown placement means not usable; a rail-second count of 0 with a current sensor refuses. Tests: `test_finish_short_g1_end` (prestart), sim_realexec self-check rows (end at 46215 s with a separate J7; fault at 46215 s with J7 borrowed or placed outside the chamber). Rules 2 and 3 are not built. The scratch `RX_J7R` modes and the band/fault/j7fault grids of 9.12 need the scratch patch; the weak and healthy grids run on the production code with `--cfg` only (no `--env RX_J7R`).
