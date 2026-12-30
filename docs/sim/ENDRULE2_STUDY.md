# endrule2: end rule v2 and the guard 1 crawl (host sim, 2026-12-21)

## endrule4 (2026-12-22): drop-and-hold over-fire (C6DHSC) fixed in the real-executor matrix

Starting point: dev tip 565cd07f6 (S2-COOL in), real-executor matrix, 6 plants x 8 profiles, RX_MAX_RAMP=1000, scored in the CONE_TAIL frame. Rerun of endrule3's table: 11 of 48 outside +/-0.35 (the round 3 table said 11 too; four slow-plant rows differ from it because dev moved: slow x1 C10RPL now ends in a guard 1 fault at 33.27 h, slow x1 C10COOL60 / C10COOL150 no longer fault). Full rows before and after: `docs/sim/data/endrule4_matrix.txt`. Plant files: `KILN_TUBE_PART=rehearse KILN_TUBE_CT=1 KILN_OWNERREAL_VARIANTS=<0|1|2> KILN_TUBE_CTOT=<22000|33000> KILN_REH_ROWS=B KILN_REH_BUILTIN=C6DHSC,C5DHSC,QICA,C6IRED,FSCG1 KILN_REH_RXONLY=1` (RXPROF 18..22 = those five built-ins, 11/12/13 = C10COOL60 / C10COOL150 / C10RPL).

Outside the band before (11): the five C6DHSC over-fires (nominal x1.5 +0.37 mid, fast x1 +0.42, fast x1.5 +0.52, slow x1 +0.51, slow x1.5 +0.60), slow C6IRED x1.5 -0.48 (top), and the five slow-plant C10 rows (C10COOL60 / C10COOL150 x1 top -0.55 / -0.62, C10COOL60 / C10COOL150 x1.5 top -0.53 / -0.62, C10RPL x1.5 fault, top -0.51). Those C10 rows and the C6IRED x1.5 top zone are the under-fire of the slow plant's weak top zone (WT-COOL-G12 / weak-zone class), not drop-and-hold, and are NOT touched here.

### Cause (drop-and-hold, C6DHSC: 60 to 121 hold 1 h, 194 to 1148 hold 15 min, 60 to 1204 hold 10 min, 500 to 1148 hold 30 min, 83 to 760)

1. During the peak segment the forecast was on plan: E +0.013 against S +0.012 at the last evaluation (nominal x1), the tail (the 30 min hold at 1148 C and the cool from 1148 C) counted. The peak ran to its end (the rule ends it a few minutes early at most).
2. The first tick of the NEXT segment (the 500 C/h drop to 1148 C, a plan-tail segment, so the rule still judges it) the forecast no longer counts that segment's own hold (the rule's end skips the current segment): E jumped from +0.013 to +0.442 (slow x1 +0.672, fast x1 +0.628). It is above the 0.30 cap, so the rule ENDED THE DROP SEGMENT one second after it began. The executor then went straight to the 83 C/h cool, started from the lowered target (1199 C), skipping the 6 min drop and the 30 min hold at 1148 C: the whole cool from 1199 C down to 1048 C (1.8 h at 83 C/h) runs hot instead of from 1148 C. That is the extra heat work. Not the peak ending late, not a slow drop, not the hold itself: the programmed hold is NOT run at all in the failing rows.
3. fast x1.5 C6DHSC (+0.52) is a second mechanism: all three zones had been a hold-back candidate at some time in the 5 h ramp lock (`wzr_cand_seen` = 7, never cleared), so every zone was "weak", `wzr_forecast` had no healthy lead, E was invalid for the whole peak and the rule never ended anything; the leads sat +0.135 over the plan at the peak end and the tail added the rest (+0.52).

Heat work as a fraction of the whole plan's heat work (frac) and cone offset against the whole plan, from `RX_PHASE=1` (new, prints one line per segment change; the executor segment index is the one the line names):

| plant, C6DHSC | peak end (seg 3 starts) bot/mid/top | drop + hold end (cool starts) | run end | scored (tail frame) |
|---|---|---|---|---|
| nominal x1 before | 0.875 / 0.907 / 0.890 (-0.22 / -0.16 / -0.19) | drop and hold SKIPPED (segment 3 lasts 1 s), cool starts at once from 1199 C | 1.248 / 1.279 / 1.250 (+0.37 / +0.41 / +0.37) | +0.30 / +0.34 / +0.30 |
| nominal x1 after | 0.875 / 0.907 / 0.890 (same) | 1.074 / 1.051 / 1.027 (+0.12 / +0.08 / +0.04), t 38753 s | 1.117 / 1.096 / 1.070 (+0.18 / +0.15 / +0.11) | +0.11 / +0.08 / +0.04 |
| slow x1 before | 0.958 / 0.987 / 0.821 (-0.07 / -0.02 / -0.33) | skipped | 1.402 / 1.420 / 1.244 (+0.56 / +0.58 / +0.36) | +0.49 / +0.51 / +0.29 |
| slow x1 after | 0.958 / 0.987 / 0.821 (same) | 1.127 / 1.125 / 0.958 (+0.20 / +0.19 / -0.07), t 40878 s | 1.171 / 1.167 / 1.000 (+0.26 / +0.26 / -0.00) | +0.19 / +0.19 / -0.07 |
| fast x1 before | 0.851 / 0.889 / 0.878 (-0.27 / -0.20 / -0.22) | skipped | 1.295 / 1.343 / 1.328 (+0.43 / +0.49 / +0.47) | +0.36 / +0.42 / +0.40 |
| fast x1 after | same | 1.078 / 1.049 / 1.032, t 37350 s | 1.119 / 1.093 / 1.076 | +0.12 / +0.08 / +0.05 |

The 30 min hold plus the 6 min drop add only 0.20 frac (nominal) to a plan that is on its line; the skipped cool from the peak adds 0.37.

### The fix (three small changes, no new locals, no new data)

- `weak_release_exec_tick` (profile_executor_ramp_assist.c): a falling plan-tail segment (`arrival_segment_is_cooling`, which skips RELAY_IO segments) is not judged (`in_tail` false), ramp and hold, when a rate-controlled cool follows the peak (`wzr_cool_follows_peak`). Rationale (corrected): an end during the drop leaves the drop and its programmed hold unfinished and starts the programmed cool from the lowered target, hotter than the plan assumed (also for a fast drop such as C6IRED's 555 C/h, where the hold is short). A free cool behind it, a level or rising tail segment stay judged as before.
- `wzr_forecast` (profile_executor_weak_release.c): when no participating zone is healthy (every zone has been a candidate at some time), a cool follows the peak and at least TWO zones participate, the hottest laggard's excess is E (held in `hi_e` until a healthy zone is seen). One participating zone is both lead and laggard (an equal miss would fire at E >= 0), so it stays invalid. Without a cool after the peak E stays invalid as before (brtf6slow pin 10.043 h unchanged).
- `RX_PHASE` statics reset per firing, and `WZRCOMMIT` lines (harness only).

### Judging the drop's dwell: measured and dropped (review MED-2)
The review asked to judge the drop segment again once it dwells (an end there only shortens the remaining hold). Measured (slow x1.5, the weak-top plant): the end fires on the FIRST tick of the dwell, reason 2 (lead cap), C6DHSC at t 48327 s E +0.331 S +0.339, C6IRED at t 45040 s E +0.300 S +0.397, so the whole 30 min hold is skipped again; the final cone is C6DHSC +0.02/+0.22/-0.38 and C6IRED -0.16/+0.27/-0.40 (both inside, +0.10/+0.33/-0.22 and -0.11/+0.33/-0.31, without it). Variant V2 (only a lead-cap end may fire in the dwell, an equal-miss end may not) changes nothing on these rows, because they are lead-cap ends: 7 of 48 outside, same two rows. So V1 (not judged, ramp or hold) is kept. Exposure left: a small drop with a long hold (peak 1222, 1212 hold 120 min, 100 C/h cool) with real lead excess is never ended inside the hold (KNOWN_ISSUES ENDRULE-DH).

### Result (full 48-row matrix, same plants and profiles, variant V1)

Outside +/-0.35: 11 of 48 -> 5 of 48 (V2: 7, the current review tree with the dwell judged: 7). Faulted rows are counted separately: slow x1 C10RPL (guard 1 at 33.27 h) faults before and after and is inside the band in the tail frame; slow x1.5 C10RPL faults before and after and is outside (inside the 11 / 5). Not OK (outside or faulted, each row once): 12 of 48 before, 6 of 48 after. Per row against before at 0.05 cone of max|offset|: 13 pulled in, 33 within 0.05, 2 grown by 0.05 (nominal x1 and fast x1 C6IRED, +0.08/-0.04/-0.09 -> +0.14/+0.08/+0.05 and +0.09 -> +0.14), none pushed out of the band. Every C6DHSC row is inside (worst +0.33 mid on slow x1.5). The five left outside are the slow-plant C10 under-fires (WT-COOL-G12 class): slow x1 C10COOL60 / C10COOL150 (top -0.55 / -0.62), slow x1.5 C10COOL60 / C10COOL150 (-0.53 / -0.62), slow x1.5 C10RPL (guard 1 fault, -0.51). Full rows: `docs/sim/data/endrule4_matrix.txt`. Self-check unchanged (brtf6slow 10.043 h, cone -0.40/-0.47/-0.37).

LOW-2 measured, NOT changed: with every zone a laggard and no tail hold, `wzr_end_target_c` is the lowest reading while the forecast cools each zone from its own reading. Unit level (wzr_forecast, 2 zones, 1290 C peak plan, cool to 1135 C, lag 94 s): hottest zone 10 / 15 C above the lowest: E biased high by 0.49 / 0.69 cone at an 80 C/h cool, 0.40 / 0.55 at 150 C/h. Making the forecast cool from the end target (cool_from_c = end target also without a tail hold) changes 29 of 48 matrix rows by up to 0.03 cone and pushes fast x1.5 FSCG1 out of the band (+0.13/+0.26/+0.08 -> +0.20/+0.37/+0.19), so it was reverted; the bias is documented in KNOWN_ISSUES (ENDRULE-DH).

## endrule3 round 3 (2026-12-21, Opus review rulings MED-1..3, L1..L7): READ THIS BEFORE THE TWO SECTIONS BELOW

Rebased onto dev 33b2e6681 (rtlimit, coolgate, peakfix landed). All real-executor numbers below: dev tip + the S2-COOL commits (5af0ffcb2, 691fe32fb, local only, NOT in this commit) against this change + the same two; 6 plants (variant 0/1/2 x ctot 22000/33000), 8 profiles, RX_MAX_RAMP=1000. Full rows: `docs/sim/data/endrule3_r3_matrix.txt`.

- MED-2 (the end ends only the current segment). `weak_release_skip_tail` is removed. A rule end now advances to the NEXT segment: programmed tail holds (drop-and-hold glaze holds C6DHSC / C5DHSC / C6IRED, FSCG1 crystal-growth holds, the C10RPL 1280 C hold) and every blocking IO dwell run as programmed, at min(programmed, the lowered target) (`exec_eff_seg`). Their heat work is in the forecast: `weak_release_tail_holds` lists them (target, minutes), each zone holds at the least of its reading, the hold's target and the end target; the cool starts from the last tail segment's target (`cool_from_c`), and the drop to it is the zone's own coast (`wzr_coast_f(reading) - wzr_coast_f(cool_from)`). This also removes the C6IRED early 960 C hold (Pico S2 race of round 2). Before the forecast knew the tail the matrix showed C6DHSC at -0.57 (nominal; end rule fired, the tail then ran): the forecast has to count what runs. The mirror (sim_firing_eval) still jumps over the tail to the cool (its own local helper); its slow C10RPL pin moved to +0.08 / +0.09 / -0.37 (the real executor row is +0.20 / +0.20 / -0.21).
- MED-1 (S2). With S2-COOL on both sides: guard 102 (Pico S2) in the matrix: dev 0, this change 0. Run faults: dev 5 (slow C10COOL60 / C10COOL150 x1 guard 1 at 18.61 h, slow x1.5 C10COOL60 / C10COOL150 guard 1 at 19.71 h, slow x1.5 C10RPL guard 1 at 34.31 h), this change 2 (slow C10COOL60 x1 guard 1 at 19.36 h, slow x1.5 C10RPL guard 1 at 34.31 h), all guard 1 on the weak top (WT-COOL-G12); no class that dev does not have.
- MED-3 (forecast direction). Retracted: "E never below actual by more than 0.01" is false. The coast branch of `wzr_cool_forecast_f` took max(work at the programmed rate, free coast); for a cool faster than the zone can follow the zone trails the setpoint and THEN coasts, so the margin is the trail work: the branch is now max(w, trail work + coast). Forecast E at the end against the actual lead (max of the 3 zones, scored frame) per row with an end (reason 1 or 2), 31 rows: actual minus E: median -0.09 (E over), worst under-forecasts +0.19 (fast x1.5 C6IRED, E +0.03, lead +0.22), +0.07 (fast x1.5 FSCG1, E +0.19, lead +0.26), +0.03 (nominal x1 C6IRED, nominal x1.5 C6IRED), +0.01 (slow x1.5 FSCG1); every other row E is above the lead (up to 0.36 over: slow x1 C10COOL60, E +0.31 against a lead -0.05). The rule's cap is therefore a conservative bound except on the two C6IRED / FSCG1 fast-plant rows, where the lead ended up to 0.19 over the forecast. Previous worst case fast x1.5 FSCG1: E +0.273, lead +0.37 (round 2); now E +0.19, lead +0.26.
- L1. `wzr_end_target_c` caps the shared end target at every eligible zone's own (target + back-off) (the trim cancels), so no zone's setpoint rises from the end; a lead is held at its reading less its FULL trim (a negative trim is no longer driven below its reading). Test: mixed trims and a back-off (`test_wzr_cool_start` area, prestart).
- L2. The forecast's hold target passes `ex->wzr_cand_seen` like the end does (one function, one argument list).
- L3. `test_wzr_cool_multizone`: the "no rise" loop now drives `weak_release_lead_tick` with falling then rising readings and a re-requested end (the real code path), and asserts the target fell at all; the first trim assertion is an inequality against the lead's reading (1216 C) instead of an always-true OR.
- L4. sim_tube_study pins: slow C10RPL B trips <= 1, slow C10COOLIO B trips <= 5, trips before the scored point == 0.
- L5. `WZR_COOL_DEFER_MARGIN_C` removed. L6. ROADMAP row fixed (the slow C10RPL B row has 0 trips only before the end; 1 in the cool).
- L7. `wzr_cool_work_f` is a closed form (nodes every 25 C, ln k linear between nodes, integral (ka - kb) dx / ln(ka/kb)): at most 9 exp() per zone instead of up to 100. Against the 2 C midpoint sum it replaces: worst relative difference 2.5e-3 over readings 1180..1340 C, rates 40..400 C/h, offsets 0..18 C (pinned < 5e-3; that is far under 0.01 cone since the cool work is a fraction of the zone's F). Host cost, `wzr_forecast`, 3 zones, worst case (reading 50 C over the peak): 0.40 us without the cool forecast, 6.20 us with it (round 2) -> 0.35 us / 1.30 us (quiet machine; 0.60 / 2.00 us under load).

Matrix summary (cone, outside +/-0.35): dev+S2-COOL 22 of 48, this+S2-COOL 11 of 48 (the rest, 37 rows, inside). Compared per row at 0.05 cone: 20 rows pulled in, 23 within 0.05, 5 pushed out (slow x1 C6DHSC +0.38 -> +0.49, slow x1 C5DHSC +0.03 -> +0.16, nominal x1.5 C6DHSC +0.29 -> +0.33 / +0.37 / +0.34, nominal x1.5 QICA +0.01 -> -0.17 (inside the band), fast x1.5 C6DHSC +0.43 / +0.35 / +0.34 -> +0.52 / +0.42 / +0.40). The drop-and-hold rows C6DHSC (nominal, fast, slow, both ctot) stay over the cap: the rule's first judgement already has E +0.44..+0.75 (it arms only after the laggard has been held 300 s, and the tail the plan counts is heat the leads have already banked), so the end comes late and the lead finishes +0.30..+0.60; this is dev-class over-firing, about a third smaller than dev on the nominal plants (+0.64 -> +0.30), NOT fixed here.

## endrule3 rework (2026-12-21, after the second review): round 2 (superseded where round 3 says so)

Everything below was measured on the hand-written MIRROR (sim_firing_eval.c / sim_tube_study.c) before this rework. The mirror never cleared the lowered-target latch during the cool, the real executor does (`exec_eff_seg()` on the first tick of every cool), so the cool deferral, the guard 2 exemption (`g2_defer`) and the ramp-lock exclusion described below were inert in production and are REMOVED; `thermal_guard.c/.h` are unchanged against dev. Claims below about those three, and every "0 trips in the cool" number, are withdrawn. The mirror now clears the latch as the executor does. `profile_executor.c` is touched (a comment only). Forecast changes: trail work is k(reading - dT) x trail time, then the cool from the reading down (no heat above the reading); the hold before the cool is forecast at the lowered target the executor will hold.

Real-executor numbers (sim_realexec, built from this tree and from dev 6c133fc80 / 06703c8b4; 6 plants, 8 profiles, RX_MAX_RAMP=1000; scoring in the tail frame when the plan has a programmed cool, else the end-of-hold frame): rows outside +/-0.35: dev 24 of 48, this change 10 of 48 [SUPERSEDED by round 3 below: with S2-COOL on both sides and the tail hold running, dev 22 of 48, this change 11 of 48; the 'dev-equal fast x1.5 C6DHSC' claim here was wrong: this change was +0.52 / +0.42 / +0.40 against dev +0.43 / +0.35 / +0.34, worse on every zone; 'only 1 pushed out' was wrong too, round 3 lists 5]. Slow C10COOL60 / C10COOL150 (x1 and x1.5): dev +1.05..+1.76 over, now -0.06..+0.23 with the weak top -0.53..-0.94. Forecast E vs the actual lead cone: [RETRACTED, round 3: false; fast x1.5 FSCG1 ended at E +0.273 while the lead finished +0.37, the coast branch had no margin]. Open findings, real executor: (1) FSCG1 slow x1.5: dev +4.8 (no rule), now guard 4 trips on the top zone at 11.2 h with the leads -2.4..-3.8 cone (the lead back-off and a released bottom zone; same in the pre-rework commit); (2) Pico S2 "over setpoint" run faults after the heating end in C6IRED (6 rows) and QICA slow x1.5, none in dev; (3) slow C10COOL60/150 x1: guard 1 / guard 2 on the top in the cool (dev: guard 1 at 18.6 h, now 19.4 / 19.1 h), the false trip KNOWN_ISSUES WT-COOL-G12; (4) trips on C10RPL / QICA / C6DHSC fast at the run end are in dev too. Mirror pins that moved (default sim_tube_study): slow C10RPL B trips 0 -> 1 and slow C10COOLIO B trips 0 -> 5 (cones unchanged: +0.20/+0.21/-0.24, +0.10/+0.12/-0.32); the "0 trips" clause was dropped from those two pins (round 3: now trips <= 1 / <= 5 with trips before the scored point == 0), C10COOL unchanged. Cost: wzr_forecast, 3 zones, worst case 0.90 us -> 10.95 us per call on the host (12x); reduced in round 3 (closed-form cool work).

## endrule3 round 2 (2026-12-21): FSCG1 guard 4, S2 class, pins, stack, bss

- FSCG1 slow x1.5 guard 4 (open finding 1) FIXED. Mechanism: the lead back-off (-18 C on the middle and top zones while the bottom zone holds the schedule, now also before a programmed cool) is judged by the ramp lock against the zone's OWN commanded setpoint. When the bottom zone is released (10.949 h) the back-off starts returning at 3 C/min, but the lock kept excusing the leads against their (still lowered) own setpoint, so the shared target ran at the programmed rate up to the released laggard + 50 C (stretch gap cap, 1207 C); the offset returned while the top zone could only climb 0.012 C/s, so it sat 40 C under its commanded setpoint for 600 s and guard 4 aborted the firing (the leads' scored -2.4..-3.8 cone was the abort frame, not an end). Fix (`profile_executor_ramp_assist.c`, ramp lock part of `weak_release_exec_tick`): only an ENGAGED back-off (zone in `wzr_backoff_mask`) is judged against the own setpoint; a returning offset is judged against the shared target again, so the lock holds the schedule until the leads catch up. Result slow x1.5 FSCG1: -0.14 / +0.31 / -0.32 cone, 0 trips (dev +4.78 / +5.22 / +3.67). Tests: `test_wzr_*` (returning offset holds the lock, engaged one does not).
- Pico S2 over-setpoint after the end (C6IRED 6 rows, QICA slow x1.5): the S2-COOL class, fixed by a separate package (ESP-side floor of the setpoint sent to the Pico). Measured values: C6IRED the bottom zone cools 130 C/h under the 555 C/h programmed cool; the end skips the 1148 C tail hold, so the 960 C hold starts about 2800 s earlier, the middle and top zones reach 960 C and pulse their relays while the bottom zone reads 1041-1044 C (> 960 + 75 for 120 s, relay commanded within 150 s) at 9.69-13.2 h. Dev has the same hazard but its timing clears it by about 100 s (bottom zone 1036 C when the others start to heat). No workaround here.
- Pins moved (default sim_tube_study): slow C10RPL B has exactly 1 trip (guard 2, zone 2, 33.42 h, in the programmed cool, rd 1249.2 sp 1249.3); slow C10COOLIO B has exactly 5 (guard 1 zone 2 at 20.57 / 20.82 h, sp constant 1261.9 = the lowered target held before the cool, rd 1254.7 / 1256.1, the saturated weak top, the off column has the same class: guard 1 zone 2 at 19.14 h; guard 2 at 21.09 / 21.16 / 21.26 h in the programmed cool). The counts are pinned exactly. The two guard 1 trips are not caused by the trail (the trail only enters the forecast); they are the weak top zone at duty 1.0 under a target 7 C above it, not fixed here (WT-COOL-G12).
- Executor task stack: deepest static path 3440 B of the 3440 B ceiling on this tree AND on dev 6c133fc80 (path through exec_halt_impl; executor_task_entry frame 688 B on both): no growth. `.dram0.bss`: dev 63600 B, this tree 63792 B (+192 B, budget 65700).

## What shipped (phase 2)

Items 1, 2 and 4 of the study are in production code, unconditional; the extension (item 3) was measured and dropped. The sections below the line "Phase 1 measurements" are the prototype study; its `g_wzr_v2` / `KILN_WT_V2` switch no longer exists.

1. Forecast through the programmed cool. When the first falling segment after the plan tail is rate-controlled (rate above 0), the plan and each zone's forecast run through it down to the higher of the cool target and 150 C under the peak (`wzr_cool_end_c`). A blocking RELAY_IO segment is skipped by the plan and the forecast (it runs through to the falling segment); its dwell is added to the hold of the previous segment, so the heat work of the held dwell is in the forecast. Each zone adds its cool heat work (`wzr_cool_work_f`, the integral of k(T-dt)/R dT in 2 C steps) in place of the natural coast, the laggard and the leads alike. A free cool (rate 0), a cool that ends above the floor (the plan ends at its own end), a reheat or second hold after the cool are not run through; the lowered-target latch bounds later segments. The plan copy lives in a .bss static (`s_wzr_plan`, 156 B), not on the executor stack.
2. The cool starts from the leads' commanded setpoint. After an end the shared target is the highest lead's min(schedule target plus back-off, own reading), floored at the lowest reading, never a rise, never NaN. A held or missing thermocouple reading adds nothing to the forecast and is not a lead, so a momentary dropout cannot fault.
4. The WT-COOL gate is removed: the rule, the forecast and the back-off no longer switch off before a rate-controlled cool.

Harness: after a rule end the simulator now continues the programmed cool (`sfe_jump_to_cool`, the setpoint shifted down by the difference between the cool start and the lowered target) instead of stopping the schedule. This alone moves only the zero-excess (A) column of slow C10COOL and slow C10RPL (dev A tail -1.02 / -0.81 / -3.13 and -0.03 / -0.03 / -1.23; now +0.05 / +0.04 / -0.87 and +0.02 / +0.02 / -0.45). No other existing pin or table number moved.

Final table (tail ; hold, hours, trips total (before hold end); `*` = ended on the rule):

| row | A tail | B tail | B hold | h | trips |
|---|---|---|---|---|---|
| slow C10COOL | +0.05 / +0.04 / -0.87 | +0.25 / +0.27 / -0.54 | +0.92 / +0.94 / +0.04 | 19.25* | 1 (0) |
| slow C10RPL | +0.02 / +0.02 / -0.45 | +0.22 / +0.23 / -0.23 | +0.25 / +0.25 / -0.21 | 33.33* | 0 (0) |
| nominal C10COOL | | -0.03 / +0.01 / -0.04 | | 17.23 | 0 |
| fast C10COOL | | -0.02 / +0.04 / -0.01 | | 17.23 | 0 |
| nominal C10RPL | | 0.00 / +0.02 / -0.01 | | 29.94 | 0 |
| fast C10RPL | | +0.01 / +0.03 / +0.01 | | 29.95 | 0 |

Every free-cool row of table a (slow cone 10, cone 6, C6PLST, nominal C6PLST, both witness rows, Top x1.00, size_6h) is identical to table a: none moved by more than 0.02 cone. Fault pins unchanged (slow BRTF6 dead zone 0 guard 1 +316 s; cone 10 dead zone 2 guard 4 +627 s; C10RPL dead guard 4 +626 s, half guard 1 +825 s, weld guard 3 +3828 s; C10COOL dead guard 4 +695 s, weld guard 3 +2335 s).

Pins: see Review fixes below (they run in the default sim_tube_study run).

Open: the guard 1 deferral margin on slow C10RPL is 4.67 h used of the 6 h total. A zone that stalls in a ramp with no weak-zone rule active still gets a guard 1 trip. The sim does not apply the executor's lowered-target latch to phases after the cool; the executor-level test `test_wzr_lowered_target_latch` covers it.

## Review fixes (second pass, 2026-12-21)

The first review found one HIGH, three MED and four LOW. What changed and what was measured (slow, B column unless stated; every number from the final code):

- HIGH: cool deferral for guards 1 and 2 (see SAFETY_CASE). Before: slow C10COOL B tripped "G1 heating failed: rose only -3.60C". Now the B column has 0 trips on C10COOL, C10RPL, C10COOL300, C10COOL60 and C10COOLIO.
- MED forecast: cool work = max(work at the programmed rate, free coast), started from reading + rate x 3 x stored dead time (93.6 s in the sim, so 281 s; capped at 40 C). Trail multiplier chosen by measurement: 1 and 2 leave the forecast 0.03 to 0.06 cone below actual on slow C10COOL; 4 over-forecasts C10COOL300 by 0.2.
- MED hold: tail hold and blocking IO dwell add their heat work (`wzr_hold_work_f`, `weak_release_tail_hold`). New row C10COOLIO (30 min blocking RELAY_IO dwell after the peak segment).
- LOW: positive witness trim is honoured in the lead cool start; the cool work cost is bounded (one exp per 2 C, about 100 iterations per zone, at most 3 zones per tick); a laggard no longer holds the ramp lock of the cool.

Forecast vs actual (local cones, bot / mid / top):

| row | forecast | actual |
|---|---|---|
| slow C10COOL B | +0.227 / +0.231 / +0.221 | +0.236 / +0.234 / +0.317 |
| slow C10COOL60 B | +0.272 / +0.285 / +0.257 | +0.290 / +0.288 / +0.392 |
| slow C10COOL300 B | +0.229 / +0.214 / +0.205 | +0.121 / +0.097 / +0.048 |
| slow C10COOLIO B | +0.261 / +0.308 / +0.195 | +0.149 / +0.146 / +0.182 |
| slow C10RPL B | +0.040 / +0.037 / +0.037 | +0.030 / +0.030 / +0.038 |

The top zone of C10COOL and C10COOL60 ends 0.09 to 0.14 above its forecast (the weak zone is the laggard, not a lead, and its forecast is a coast); the leads (bot, mid) are within 0.03 below the actual and below +0.30. C10COOL300 and C10COOLIO over-forecast (safe side). Nominal and fast rows never fire the rule, so they have no forecast line.

Final table, slow, B column (tail ; hold, hours, trips off / A / B as total before the end of the hold):

| row | B tail | B hold | hours | trips |
|---|---|---|---|---|
| slow C10COOL | +0.18 / +0.20 / -0.61 | +0.85 / +0.87 / -0.04 | 19.18 | 1 / 1 / 0 |
| slow C10COOL300 | +0.11 / +0.13 / -0.76 | +0.34 / +0.39 / -0.51 | 18.4 | 1 / 0 / 0 |
| slow C10COOL60 | +0.17 / +0.19 / -0.58 | +0.99 / +1.01 / +0.11 | 19.32 | 2 / 0 / 0 |
| slow C10COOLIO | +0.10 / +0.12 / -0.32 | +0.15 / +0.17 / -0.32 | 20.32 | 1 / 0 / 0 |
| slow C10RPL | +0.20 / +0.20 / -0.25 | +0.22 / +0.23 / -0.23 | 33.23 | 9 / 0 / 0 |

Trips listed (all false trips, a real kiln would abort on them): off column of C10COOL G1 zone 2 at 18.64 h; A column of C10COOL G2 zone 1 at 19.55 h (the zero-excess study variant, not shipped; the shipped B column has none); off C10COOL300 G1 zone 2 at 18.64 h; off C10COOLIO G1 zone 2 at 19.14 h; off C10COOL60 G1 zone 2 at 18.64 h and 18.89 h; off C10RPL 9 G1 trips (as on dev). Every other row in the full sweep (nominal, fast, size_3h, size_6h, Top ratios, witness rows) has 0 trips except slow BRTF6 A and B: one G4 drift trip, zone 0, 5.29 h (before the peak, the harness mirror gap recorded in WEAKTOP section 8; identical in the first phase-2 build).

Dead element in the laggard (zone 2) at the start of the cool, B column: C10COOL G4 +734 s, C10COOLIO +674 s, C10COOL60 +728 s, C10RPL +762 s, C10COOL300 no trip observed in the window (open observation). The earlier fault pins (dead / half / weld on BRTF6, plain cone 10, C10RPL, C10COOL) are unchanged: G1 +316 s, G4 +627 s, G4 +626 s, G1 +825 s, G3 +3828 s, G4 +695 s, G3 +2335 s.

Pins: the three rows (C10COOL +0.18 / +0.20 / -0.61, C10RPL +0.20 / +0.20 / -0.25, C10COOLIO +0.10 / +0.12 / -0.32, all tail, within 0.06, 0.06, 0.08, each with 0 trips) now run in the default sim_tube_study run (PINTIME). Nominal and fast rows are unchanged by the fixes to within 0.02 cone.

The crawl is closed on the modified C10RPL (150 C/h programmed cool, the catalogue row of that name is a free cool, which is not covered). The sim does not apply the latch to phases after the cool.

## Phase 1 measurements (prototype study)

Data files `docs/sim/data/endrule2_*` other than `endrule2_b_c10cool_v27.txt` and `endrule2_b_c10rpl_v27.txt` are prototype output (earlier code, some with FAIL lines of the prototype check); only those two were regenerated from the final code.


No production behaviour changed. Everything below is behind a sim-only switch: the global `g_wzr_v2` (`profile_executor_weak_release.c`, default 0) is set by the study harness from the env variable `KILN_WT_V2` for the B column only. Default 0 gives the dev results bit for bit (checked: slow C10COOL and slow C10RPL at `KILN_WT_V2=0` equal the dev tables below).

Bits of `KILN_WT_V2`: 1 forecast through the programmed cool (zones' heat work and the plan both run down to peak - 150 C); 2 the programmed cool starts from the leads' commanded setpoint (never above the hottest lead's reading, never a rise) instead of the lowest reading; 4 extension of the end of the plan tail (prototype of item 3); 8 the WT-COOL gate removed (end rule, forecast and lead back-off all on before a rate-controlled cool); 16 harness only: after a heating end the run continues with the programmed cool (see "What the sim did before"); 32 back-off and guard 1 deferral on before a cool while the end stays gated (the "B without the end rule" probe).

Rerun: `build_host_tests.ps1 -OutDir <dir> -Only sim_tube_study` (set `KILN_TUBE_PART=wtop KILN_WT_SECTIONS=7 KILN_WT7=zzzz` for the build's own run), then `KILN_TUBE_PART=wtop KILN_WT_SECTIONS=7 KILN_WT7="slow C10RPL" KILN_WT_V2=27 kilnctl_host_tests_sim_tube_study.exe`. `KILN_WT7` is a substring of the row name. `KILN_WT_TL2=1` prints the decision timeline (every 10 min of hold-back), `KILN_WT_FAULT=dead|half|weld KILN_WT_FAULT_ZONE=<z> KILN_WT_FAULT_AT=<C of the faulted zone's true field>` runs a fault row (the line `FAULTT` gives the true sensor temperature at the trip), `KILN_WT_TRIPLOG=1` prints the first two trips of each run. Raw outputs: `docs/sim/data/endrule2_*.txt`.

Units: cone = firing-cone local cone, true field, scored against the planned heat work (WEAKTOP_STUDY.md 8.6). Column order bot / mid / top (sim zone order; top is the weak zone). "tail" = both sides integrated to peak - 150 C; "hold" = both sides cut at the end of the hold (hides a programmed cool; for plans with a cool it is not a result). Signs: + over-fire, - under-fire. Hours = end of hold (first value), * = the rule ended the heating. Trips = guard trips in the whole run (in brackets before the end of the hold).

## What the sim did before this study (important for reading WEAKTOP 8.6)

On a heating end the harness ended the schedule and let the kiln coast with the heaters off (`wzr_fin` -> `done`). The programmed cool after the plan tail was never run after an early end. The WEAKTOP finding "the cool starts from the lowest reading and delivers 0.8 cone less" was therefore a natural coast (faster than an 80 C/h controlled cool), not the controlled cool the executor would run. Bit 16 makes the harness do what the executor does after an end: jump to the first segment after the plan tail (`weak_release_skip_tail`), with its setpoint shifted down to the lowered target (the executor's `wzr_lowered` latch: effective target min(programmed, lowered), the cool then runs at its programmed rate from there). Free-cool plans have no such segment and still coast (unchanged). Every v2 row below uses bit 16; the interim-gate numbers of WEAKTOP 8.6 were measured without it.

## a. Dev (origin/dev dcb906ce2) B column, the rows that matter

| row | off (tail) | B tail bot / mid / top | B hold | h | trips (before hold end) |
|---|---|---|---|---|---|
| slow C10COOL | +1.51 / +1.56 / -0.35 | +1.51 / +1.56 / -0.35 (= off, WT-COOL gate) | +2.13 / +2.18 / -0.12 | 18.58 | 1 (0) |
| slow C10RPL | +1.15 / +1.15 / +0.08 | +1.15 / +1.15 / +0.08 (= off) | +1.19 / +1.19 / +0.10 | 32.81 | 9 (9) |
| slow plain cone 10 | +2.18 / +2.45 / +0.34 | +0.05 / +0.20 / -0.57 | +0.25 / +0.28 / -0.56 | 16.14* | 0 (0) |
| slow plain cone 6 | -0.52 / +0.02 / -0.78 | -0.29 / +0.23 / -0.67 | -0.37 / +0.24 / -0.70 | 9.32* | 0 (0) |
| slow C6PLST | +0.23 / +0.81 / +0.29 | -0.47 / +0.24 / -0.66 | -0.50 / +0.26 / -0.66 | 10.33* | 0 (0) |
| nominal C6PLST | +0.14 / +0.26 / +0.24 | -0.06 / +0.02 / -0.00 | -0.05 / +0.03 / +0.00 | 9.46* | 0 (0) |
| witness STRESS (20 min look) | +2.41 / +2.60 / +0.46 | +1.26 / +1.38 / +0.57 | +1.44 / +1.44 / +0.58 | 17.56* | 0 (0) |
| witness production-sized | +2.22 / +2.42 / +0.22 | +0.73 / +0.84 / +0.02 | +0.90 / +0.90 / +0.03 | 16.99* | 0 (0) |
| slow cone 10 Top x1.00 | +0.56 / +1.86 / +1.86 | -1.10 / +0.20 / +0.20 | -1.06 / +0.25 / +0.25 | 14.82* | 0 (0) |
| size_6h zone 2 at 0.85 | +2.43 / +2.43 / +0.92 | +0.02 / +0.02 / -0.68 | +0.24 / +0.24 / -0.58 | 16.49* | 0 (0) |
| size_6h zone 0 at 0.85 | +0.93 / +2.43 / +2.43 | -0.67 / +0.02 / +0.03 | -0.57 / +0.24 / +0.25 | 16.49* | 0 (0) |

These reproduce WEAKTOP 8.6/8.7 (slow C10COOL +1.51 / +1.56 / -0.35, slow C10RPL +1.15 / +1.15 / +0.08, 9 trips, first G1 at 30.73 h). The witness rows (+0.73 .. +1.44 leads) and slow cone 6 / C6PLST (top -0.66 .. -0.67) are the rows that stay outside the +-0.35 band on dev; they are not touched by v2 (see b).

## b. End rule v2 against dev (B column, tail ; hold, h, trips)

Variants: dev = `KILN_WT_V2=0`. v1 ungated = 24 (gate removed, v1 forecast, programmed cool run after the end). v2 = 27 (items 1, 2, 4 + continuation). v2+ext = 31 (adds the extension prototype).

| row | dev | v1 ungated (24) | v2 (27) | v2+ext (31) |
|---|---|---|---|---|
| slow C10COOL tail | +1.51 / +1.56 / -0.35 | -0.46 / -0.44 / -1.30 | **+0.25 / +0.27 / -0.54** | same as 27 |
| slow C10COOL hold; h; trips | +2.13 / +2.18 / -0.12; 18.58; 1 (0) | +0.26 / +0.29 / -0.64; 18.68*; 0 (0) | +0.92 / +0.94 / +0.04; 19.25*; 1 (0) | same |
| slow C10RPL tail | +1.15 / +1.15 / +0.08 | +0.19 / +0.19 / -0.26 | **+0.22 / +0.23 / -0.23** | same as 27 |
| slow C10RPL hold; h; trips | +1.19 / +1.19 / +0.10; 32.81; 9 (9) | +0.22 / +0.23 / -0.23; 33.23*; 0 (0) | +0.25 / +0.25 / -0.21; 33.33*; 0 (0) | same |
| nominal C10COOL | -0.03 / +0.01 / -0.04 | not run | not run (gate never acts) | same as dev (17.23 h) |
| fast C10COOL | -0.02 / +0.04 / -0.01 | not run | not run | same as dev (17.23 h) |
| nominal C10RPL | 0.00 / +0.02 / -0.01 (29.94 h) | not run | same (0 trips) | not run |
| fast C10RPL | +0.01 / +0.03 / +0.01 (29.95 h) | not run | same (0 trips) | not run |
| slow plain cone 10, plain 6, C6PLST (v27), nominal C6PLST, Top x1.00, size_6h (both), both witness rows | table a | n/a | slow C6PLST at 27 equal dev; others not run at 27 (no code path in them differs; they have no cool after the tail) | all equal dev except: slow C6PLST top -0.66 -> -0.71 (-0.05), mid +0.24 -> +0.25, 10.33 -> 10.31 h |

Free-cool and no-cool plans (every other row): no cone moves by more than 0.02 under v2 (27); under the extension (31) the only move above 0.02 is slow C6PLST top -0.05 (worse). The v2 changes are inside `wzr_cool_follows_peak` paths; they cannot act on a plan without a rate-controlled cool.

Top still ends 0.54 (C10COOL) short: the leads sit at +0.25 / +0.27 at the end, close to the +0.30 cap; further heating would break the cap. That is the owner's split of the miss; it is not a flaw of the forecast.

### Timeline of the end decision

Slow C10COOL (peak 1285 C, 80 C/h cool to 1000 C), B with gate removed, back-off on (leads held 17 .. 18 C below the schedule from about 16.8 h, top = the weak zone, candidate mask 4). E = hottest lead's forecast excess if the heating ended now, S = the laggard's forecast shortfall, both in rule cones:

| h | schedule setpoint C | readings bot / mid / top C | E v1 ungated | E v2 | S v2 |
|---|---|---|---|---|---|
| 16.83 | 1252.9 | 1233.7 / 1236.1 / 1225.6 | -2.92 | -3.41 | 4.74 |
| 17.33 | 1263.7 | 1245.9 / 1247.4 / 1235.9 | -1.88 | -2.38 | 3.51 |
| 17.83 | 1271.4 | 1253.5 / 1254.7 / 1243.5 | -0.95 | -1.48 | 2.54 |
| 18.33 | 1277.1 | 1260.1 / 1260.9 / 1249.1 | -0.18 | -0.77 | 1.76 |
| 18.83 | 1281.5 | 1263.2 / 1264.3 / 1253.4 | (ended 18.68 h) | -0.15 | 1.12 |
| end | v1: 18.68 h, setpoint 1280.3; v2: 19.25 h, setpoint 1284.3 | | 0.300 (cap), S 0.666 | 0.300 (cap), S 0.650 | |

The forecast with the programmed cool puts E 0.5 cone lower, so the end comes 0.57 h later. What then happened (heat work after the end, in local cones of the plan, bot / mid / top): v1 forecast +0.025 / +0.012 / +0.015, actual +0.190 / +0.182 / +0.194 (the coast-only forecast misses the whole controlled cool, 0.17 cone, which is why v1 ungated ends 0.46 under); v2 forecast +0.164 / +0.177 / +0.158, actual +0.232 / +0.229 / +0.309 (under-forecast 0.07 / 0.05 / 0.15: the zones still heat while the shifted cool starts and the weak top is warmed by its neighbours). The shared target after the end: v1 1252.1 C (lowest reading 1252.2 C, schedule 1280.3 C), v2 1266.1 C (lowest reading 1256.2 C, schedule 1284.3 C; the leads' commanded setpoint is lowest + 10 C).

Slow C10RPL (peak 1300 C, 1280 C hold 30 min, 150 C/h cool; the 6 h tail), back-off engaged from 29.0 h (top 1239 C, leads 1249 / 1251 C, setpoint 1266 C):

| h | setpoint C | readings C | E v2 | S v2 |
|---|---|---|---|---|
| 29.00 | 1266.4 | 1248.9 / 1250.9 / 1239.2 | -1.79 | 2.48 |
| 30.00 | 1279.1 | 1261.8 / 1263.2 / 1251.5 | -1.06 | 1.61 |
| 31.00 | 1285.9 | 1268.7 / 1269.8 / 1258.0 | -0.53 | 1.04 |
| 32.00 | 1289.8 | 1272.0 / 1273.6 / 1262.0 | -0.14 | 0.63 |
| 33.00 | 1292.0 | 1274.2 / 1275.2 / 1263.7 | +0.16 | 0.33 |
| end 33.33 | 1292.5 | | 0.240 | 0.240 (equal miss) |

Forecast after the end: v2 +0.019 / +0.019 / +0.020, actual +0.030 / +0.029 / +0.037 (v1 ungated: forecast +0.004 / +0.002 / +0.003, actual +0.022 / +0.021 / +0.026). The end is by the equal miss, not the cap, so the leads end +0.22 / +0.23 and the top -0.23: all three zones inside +-0.35 (dev: leads +1.15). The harness unit note: the plan's firing cone here is 35 to 36 (ln F per cone 1.293, 0.40 of the label cone).

Item 3 (extension). Prototype: at the end of the last plan-tail segment, hold the schedule while the leads are under the cap and the laggard is more than 0.35 cone short, at most 7200 s; the rule's own equal-miss / cap test ends it. Measured: it acted on slow cone 6 (E 0.039, S 0.705 at the tail end), slow C6PLST (E -0.65, S 1.88) and slow cone 10, with no useful effect: slow cone 6 unchanged (the cap is reached about 4 min later and the top gains 0.01), slow C6PLST top -0.66 -> -0.71 (the extra dwell lets the rule end the heating later at a worse split). The +0.30 cap leaves no room: E rises from 0.04 to 0.30 within about 260 s at 1222 C. Not recommended unless the cap is changed. It never acts on C10COOL / C10RPL (the rule ends before the tail end).

Variant needed beyond v2? No. Items 1 and 2 are both necessary: gate removed alone (v1 ungated) leaves C10COOL leads -0.46 / -0.44 and top -1.30; item 1 alone is not separated here (item 2 moves the setpoint after the end by 10 C; the dominant effect is the forecast and the continued cool).

## c. Guard 1 crawl on slow C10RPL (B)

What happens on dev. The weak top crawls 0.13 C/min at 1267 C against a setpoint 1295 C that the ramp lock lets through (`window 900 s, rose 1.99 C, need 2.25 C, duty 1.00, g1_defer 0, finish_short 0`): first trip G1 zone 2 at 30.73 h (110638 s), reading 1267.1 C, setpoint 1295.2 C, then every 15 min (9 trips). The relief needs a climb of 0.2 C/min; the slow-climb need is 0.15 C/min, so a zone at 0.13 trips without relief.

Why neither takes it first.
1. Finish-short latch: it forms only when the arrival gate opens or, for a released zone, on a dwelling tick (`arrival_gate_tick`, `profile_executor_ramp_assist.c`). The crawl is in the last RAMP (50 C/h, setpoint 1295 C of 1300 C, lock plus stretch): there is no dwelling tick before the trip. Latch count at the trip: 0.
2. Weak-zone rule: the WT-COOL gate switches the end rule, the forecast and the lead back-off off before a rate-controlled cool, and the guard 1 deferral (`weak_release_g1_defer_tick`) needs an engaged back-off or a pending end, so no deferral exists. The cap release is 100 % of the planned time (about 28 h here), it can never come first.
3. Even with everything on, the rule's own end is at 33.2 h (E = S = 0.24), 2.5 h AFTER the dev trip (30.73 h). The deferral is what makes the rule first: the back-off engages at about 29.0 h (setpoint within 100 C of the peak), the deferral covers the top from then on.

Smallest change that works: remove the WT-COOL gate (bit 8; item 4 of the package). Measured (b): C10RPL B ends by equal miss at 33.23 h (v1 ungated) / 33.33 h (v2), setpoint 1292.3 / 1292.5 C, 0 trips, cones +0.19 / +0.19 / -0.26 (v1) and +0.22 / +0.23 / -0.23 (v2); dev +1.15 / +1.15 / +0.08 with 9 trips.

Probe without the end rule (bit 32: back-off and deferral on, end gated): 133 trips, run 68.07 h, +2.23 / +2.24 / +1.77, first B trip 34.73 h (G1: rose 0.14 C in 15 min, back-off engaged, deferral used up at 6 h). So the deferral alone only moves the abort 4 h later; the rule must be on.

Margin: the rule ends after 4.67 h of hold-back (held 16823 s on the v1 run, 17195 s on v2) against the 6 h deferral cap (21600 s): about 1.3 h of margin on this row. A slower weak zone would hit the deferral cap before the equal miss; the cap (WT-DEFER) is then the limit, with a G1 trip at that point as on the probe above. A phase 2 should state this limit and not raise the 6 h.

Not prototyped (not run): a finish-short latch on a stalled RAMP tick (the smaller change in code, but it would not by itself end the firing: the stretch keeps crawling to the arrival budget).

Dead element in the weak zone, detection before (dev) and after (v31 = all bits, B column), first trip after injection, true sensor temperature at the trip:

| row (zone 2, fault at C of true field) | dev | after |
|---|---|---|
| slow C10RPL dead, 1150 C | G4 +699 s, 1069 C | G4 +699 s, 1069 C |
| slow C10RPL dead, 1260 C (back-off engaged) | G4 +626 s, 1177 C (injected 30.01 h) | G4 +626 s, 1169 C (injected 31.47 h: the back-off delays the zone's climb) |
| slow C10RPL half power, 1150 C | G1 +825 s, 1112 C | same |

A dead top is caught by the drift guard G4 at +626 s in the engaged case: the 6 h guard 1 deferral does not hide it (WT-DEFER stays a risk only where the leads' coupling holds the reading level; not reproduced here).

## d. Fault rows (B column, dev -> v31)

| row | dev | v31 |
|---|---|---|
| slow C10COOL dead top, 1150 C | G4 +695 s, 1069 C | same |
| slow C10COOL half power top, 1150 C | G1 +828 s, 1111 C | same |
| welded relay in lead zone 1 at 1240 C, slow C10COOL (back-off) | G3 +4365 s, true 1290 C | G3 +2335 s, 1270 C (earlier, cooler) |
| welded relay in lead zone 1, slow C10RPL | G3 +3967 s, 1289 C | G3 +3828 s, 1284 C |
| slow BRTF6 dead zone 0 at 1150 C (study pin) | G1 +316 s, 1122 C | same |
| slow cone 10 dead top at 1220 C (study pin) | G4 +627 s, 1132 C | same |
| slow cone 10 half power top at 1220 C | G4 +632 s, 1178 C | same |
| slow cone 10 welded lead zone 1 at 1240 C | G3 +2516 s, 1275 C (A and B equal) | same (v0 not rerun, free-cool, no changed path) |

No fault row gets worse; the two welded-relay rows detect earlier and at a lower true temperature because the lead back-off now engages on a plan with a cool (and the weld was injected later in the ungated run).

## Recommendation

Build v2 items 1, 2 and 4 (the gate removal) in phase 2; do not build item 3 (extension) with the +0.30 cap: measured no benefit and one row slightly worse. The weak top on slow cone 6 / C6PLST / witness rows (-0.66 .. -0.67 top, witness leads +0.73 .. +1.44) stays outside the band; they need a cap or a plan-side decision, not this rule.

Phase 2 production files: `profile_executor_weak_release.c/.h` (`wzr_cool_work_f`, the plan through the cool in `wzr_cone_cache_refresh_z`, `cool_thru` in `wzr_forecast`), `profile_executor_ramp_assist.c` (the four `wzr_cool_follows_peak` gate uses removed: forecast, decide commit, near_peak; the cool parameters; the lowered target from the leads' commanded setpoint in `weak_release_lead_tick`), `test_weak_release.c` and `test_profile_executor_prestart.c` (WT-COOL gate tests become v2 tests), `docs/KNOWN_ISSUES.md` (WT-COOL removed, WT-DEFER margin noted), `docs/sim/WEAKTOP_STUDY.md`. Not touched: `profile_executor_status.c` (`profile_executor.c` gets a comment change only).

Budgets. Executor stack path 3440 / 3440 B: the deepest path is elsewhere; the rule path was 1664 B. `wzr_cone_cache_refresh_z` gains a 13-segment copy (156 B) in this prototype: in phase 2 make it a file-scope static in .bss like `s_wzr_full` (executor task only). `wzr_cool_work_f` is a leaf with a few doubles (under 64 B). `.dram0.data` 24866 / 25000 B: no initialised data added (constants are `#define`s; `g_wzr_v2` and the three `s_wzr_*` prototype statics are .bss and are removed in phase 2). `sizeof(profile_exec_status_t)` 1800 B: items 1, 2, 4 need no status field (the cool rate and floor are derived from the profile each evaluation; the plan heat work lives in the existing `wzr_cones.f_plan_z`). Item 3 (if ever built) needs last E, last S, elapsed extension seconds (12 B) in `s_exec_state_t`, not in the status struct, plus a dwell-hold hook in the dwell-done path.

## Not run

Full host-test suite (only the -Only build: `profile_executor` 62046 checks and `profile_executor_store_link` 144 checks, both passing with the switch at 0; the main host-test executable built with -Only, which includes `test_weak_release`: 26857 checks passed); nominal / fast C10COOL and C10RPL at v24; slow plain cone 10, cone 6, witness, Top x1.00 and size_6h at v27 (v31 run instead, which is a superset except the extension); A-column behaviour with the continued cool; any target (ESP32) build; any real-kiln data; a finish-short latch on a stalled ramp; plans with a cool that ends above peak - 150 C (the plan side then needs the coast term); the cool-tau fractions are the sim plant's.
