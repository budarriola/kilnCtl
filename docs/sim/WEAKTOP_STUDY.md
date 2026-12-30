# weaktop: why a lagging zone makes the other zones over-fire (host sim, 2026-12-20, phase 1: measurement only)

No production source changed. Harness changes (default behaviour bit-identical): `sim_firing_eval.[ch]` gains `weak_release_on` (runs the real `weak_release_exec_tick()`; env `KILN_SFE_WZR=1`), `lead_backoff_c` (prototype B), `sfe_probe()` (reads the executor state); `sim_tube_study.c` gains `KILN_TUBE_PART=wtop` (`KILN_WT_SECTIONS` = digits of 1 timeline, 2 catalogue, 3 sensitivity, 5 fixes, 6 catalogue with fix).
Rerun: `build_host_tests.ps1 -OutDir <dir> -Only sim_tube_study` (set `KILN_TUBE_PART=ownerfit KILN_OWNERFIT_ITERS=0` for the build's own run), then `KILN_TUBE_PART=wtop KILN_WT_SECTIONS=1 kilnctl_host_tests_sim_tube_study.exe`. Raw outputs (full 5 min timelines, every row): `docs/sim/data/weaktop_*.txt`.
Zones in sim order: bottom / middle / top. Gains: "nominal FULL" = the nominal owner_real relay autotune result, used for every plant so rows differ only in plant and mechanism (slow's own gains give the same result within 0.1 cone).

## Which harness is right, and what is real
- `sim_firing_eval` (sfe) is the only one that runs the real executor pieces (pid.c, feedforward, `ramp_assist_*`, `arrival_gate_tick`, `hold_clock_wait_tick`, `arrival_settle_tick`, and with `weak_release_on` the real `weak_release_exec_tick`). Its per-tick loop that wires them together (lock mask, stretch, gate) is a MIRROR of `profile_executor.c` lines 1450-1500 and 1730-1780, not the executor itself.
- NOT modelled in sfe: `dwell_arrived_hot` / `ramp_assist_dwell_too_hot` (the too-hot dwell reset never runs), dwell credit, the witness look/trim (`witness_trim`, `witness_learn`), guard 1/4 relief of a released zone (`exec_guard_wire`; trips are counted, not acted on), per-zone `trim_applied_c`. Before this study sfe did not run WP-WZ weak release at all, so every earlier cone-offset table in this folder is "release off".
- `sim_witness` has its own schedule stepper and no executor; `sim_tube_study` drives sfe (it is the harness for the owner_real plant). Use sfe via sim_tube_study.
- The wizard: witness hold clock needs `profile_executor_witness_setup` (user places cones), so the default wizard firing has `witness_seg = NONE` (all-zones gate); ramp assist, dwell lock and WP-WZ are on (stretch 100 %). A hold-0 peak enters a dwell in production, so "1 s dwell at the peak" is the production arm; the rehearsal harness (no dwell phase) ends at the end of the ramp.

## 1. Slow variant, cone 10 plain (80 C/h to 120, 1 h, 100 C/h, 60 C/h to 1285, hold 0)
Reproduced exactly (own gains, no dwell phase, release off): +1.57 / +1.90 / -0.20, 16.32 h. With the production 1 s dwell: +2.40 / +2.62 / +0.36, 16.76 h. With nominal FULL gains: +1.66 / +1.88 / -0.19 (so not the gains). With WP-WZ release on: +1.49 / +1.84 / -0.23 (dwell) and 15.74 h with FULL gains (+1.63 / +1.85 / -0.20).
Timeline, production dwell, release off, own gains (every 30 min; full 5 min table in `weaktop_s1_timeline.txt`). cone = heat-work offset of the true field, [reading based] differs < 0.03:
| t h | setpoint | reading | duty | cone S | seg | state |
|---|---|---|---|---|---|---|
| 13.83 | 1205 | 1186/1206/1180 | 1.00/0.96/1.00 | -3.96/-3.33/-4.10 | ramp | no lock |
| 14.33 | 1233 | 1216/1232/1204 | 1.00/0.96/1.00 | -2.68/-2.00/-2.99 | ramp | lock mask 4 (Top), auto-stretch on, Top lag held 1417 s |
| 14.83 | 1252 | 1241/1251/1224 | 1.00/0.96/1.00 | -1.58/-1.02/-2.07 | ramp | same |
| 15.33 | 1266 | 1261/1268/1238 | 0.99/0.94/1.00 | -0.63/-0.20/-1.32 | ramp | same |
| 15.83 | 1277 | 1275/1277/1249 | 0.97/0.95/1.00 | +0.31/+0.88/-0.70 | ramp | same |
| 16.33 | 1285 | 1285/1285/1257 | 0.94/0.95/1.00 | +1.59/+1.92/-0.19 | dwell | dwell lock (Top 28 C low), arrival_wait 8617 s counter of lag |
| 16.75 | 1285 | 1287/1287/1262 | 0.90/0.93/1.00 | +2.38/+2.60/+0.34 | dwell | lock released (Top within 25 C), arrival gate waiting; ends 16.76 h |
Rules that kept Bot/Mid at temperature, in order:
1. Ramp lock, band 25 C (`PROFILE_EXECUTOR_RAMP_LOCK_BAND_C`, profile_executor.h:379; loop at profile_executor.c:1450-1494). Top is 100 % duty (power limited) and lags 25-28 C from 14.0 h (setpoint 1214); lock held 2.39 h.
2. Auto-stretch (`ramp_assist_stretch_rate_c_per_s`, profile_executor_ramp_assist.c:199, after `EXEC_SUSTAINED_LAG_S` 30 s): the setpoint then advances at the lagging zone's OWN achieved rate, about 30 C/h instead of 60. The last 71 C take 2.33 h instead of 1.18 h; Bot and Mid (duty 0.95: the slow kiln barely holds 1285 at all) follow the crawling setpoint. Stretch gap cap: setpoint stays within Top's reading + guard 4 band - 2 C (max gap 28.3 C). The ramp stretch itself has no time limit (`stretch_total_s` only uses up the gate budget below).
3. Dwell lock (same lock held in the dwell: 0.25 h) then the arrival gate (`arrival_gate_tick`, :772; Top must be within `progress_band_c` 3 C or stalled, rise < `EXEC_ARRIVAL_STALL_RATE` = `THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN` 0.15 C/min over 300 s): waits until Top stalls at 1262 (23 C short), 0.2-0.8 h. Budget `arrival_budget_s` = `stretch_max_pct` (default 100 %, ramp_assist_cfg.h:73) x the planned lower-bound time, about 14.6 h here, total cap 2x: no real bound.
4. What ended it: Top stalled at 1262 C (rise under 0.15 C/min over 300 s: `arrival_zone_ok` with `settle_stalled`), the gate opened and the 1 s dwell ran out (no finish-short latch was set at the last sample).
One hour at cone 10 temperature is worth about +2.4 cone, so 0.4 h of waiting at the peak is +1 cone: the 0.35 band is about 8 minutes at the peak.

## 2. Catalogue profiles (`profiles_builtin_table.inc`; there is exactly one cone 10 entry, C10RPL), release ON as in firmware; rows with release off are identical except where noted
Scoring: cone offset of S at the end of the hold, chart cone at the rate of the ramp reaching the peak. Plain = the rehearsal's schedules, hold 0.
| profile | nominal | fast | slow (release off -> ON) |
|---|---|---|---|
| plain cone 04 (hold 0) | -0.46/-0.44/-0.45 | -0.45/-0.43/-0.44 | -0.20/+0.34/+0.22 (same) |
| BTFB04 (fast bisque 04) | -0.07/-0.05/-0.06 | -0.07/-0.05/-0.05 | -0.07/-0.06/-0.07 |
| BTSB04 (slow bisque 04) | -0.27/-0.25/-0.25 | -0.27/-0.25/-0.25 | -0.27/-0.26/-0.27 |
| plain cone 6 | +0.07/+0.08/+0.07 | +0.07/+0.08/+0.08 | -0.26/+0.07/-0.35 (same) |
| BRTF6 (fast glaze 6) | -0.63/-0.40/-0.41 | -0.40/-0.39/-0.39 | +0.83/+1.71/+0.65 -> -0.10/+1.35/-0.05 (cap release of Bot) |
| BRTS6 (slow glaze 6) | -0.04/-0.03/-0.04 | -0.04/-0.03/-0.03 | -0.24/-0.04/-0.37 |
| C6PLST (cone 6, 10 min hold) | -0.20/-0.15/-0.16 | -0.21/-0.17/-0.19 | -0.14/+0.25/-0.13 |
| plain cone 10 (+ 1 s dwell) | +0.05/+0.07/+0.06 | +0.08/+0.11/+0.10 | +2.33/+2.49/+0.25 -> +1.63/+1.85/-0.20 |
| C10RPL | +2.27/+2.28/+2.26 | +2.27/+2.29/+2.28 | +4.83/+4.84/+2.90 -> +4.62/+4.63/+2.68 |
C10RPL peaks at 1300 C and holds 1280 C for 30 min on purpose: its design offset against the chart is +2.27 on a healthy kiln (not an error; the slow-kiln excess is +2.4 on Bot/Mid, +0.4 on Top). BRTF6 slow over-fires on Mid (+1.35 to +1.71): the 316 C/h first segment cannot be followed by this kiln, the whole ramp is stretched 6.5 h. Totals and every notice/stretch figure: `weaktop_s235_catalogue_sensitivity.txt` (columns lock ramp/dwell, stretch, gate wait). No other notice class is modelled.

## 3. Sensitivity (cone 10 plain, 1 s dwell, release ON; off in brackets when different)
| plant | offsets bot/mid/top | end h |
|---|---|---|
| slow, Top = Mid power | -0.07/+1.47/+1.47 (off: +0.66/+1.98/+1.98) | 15.06 |
| slow, owner 0.855 | +1.63/+1.85/-0.20 (off: +2.33/+2.49/+0.25) | 15.74 |
| nominal, Top x1.00 / 0.90 / 0.85 / 0.80 / 0.75 of Mid | +0.08..+0.07 / +0.10..+0.07 on bot/mid, Top +0.10 / +0.06 / +0.07 / +0.05 / +0.00 | 14.6 |
| fast, Top x0.80 / 0.75 | +0.09/+0.11/+0.10 ; +0.08/+0.10/+0.08 | 14.6 |
| size_3h_3z, one element 0.85 (Top or Bot) | +0.03/+0.04/+0.05 | 14.65 |
| size_6h_3z, Top 0.85 | +1.85/+1.84/-0.18 (off: +2.82/+2.82/+1.07) | 16.47 |
| size_6h_3z, Bot 0.85 | -0.18/+1.83/+1.84 (off: +1.08/+2.83/+2.83) | 16.48 |
Finding: the problem is not Top's 15 % and not the nominal kiln: nominal owner_real is fine even at Top x0.75 (Top peaks 1282 C, +0.00). It appears when the kiln has little power margin at 1250-1285 C (slow: 2400 W loss per zone, element needs duty 0.95; size_6h) and ANY zone cannot follow the last ramp. With Top = Mid on slow the laggard is Bot (capacity x2.11, thermocouple bias 0.4) and Mid/Top over-fire +1.5 to +2.0 instead.

## 4. The existing rules, what each did in the slow run
| rule | engaged? | effect |
|---|---|---|
| ramp lock 25 C | yes 14.0 h, 2.39 h ramp + 0.25 h dwell | freezes or, with stretch, paces the whole schedule by the laggard; no limit on duration |
| auto-stretch | yes, 2.38 h | slows the final ramp to Top's own 30 C/h; the cause of about +1.1 cone |
| arrival gate (budget 100 % x 14.6 h, cap 2x) | yes 0.2-0.8 h | holds the 1 s dwell for Top until stalled; about +0.5..+0.9 cone |
| WP-WZ release (weak_release_exec_tick, :1000) | candidate yes (lag sustained from 14.0 h, held_s counts 8300 s); the equal-miss test first passes at the very end of the ramp (E~ meets S~ at about 16.3 h); the release mask read 0 in the slow cone 10 rows ( reason 3 cap or 1 equal-miss only in the BRTF6, C10RPL and pct-5 rows) | the equal-miss test `E >= S` compares the healthy zones' forecast over-fire in GUARD-cone F (cone 11, limit 0.612) with the weak zone's shortfall `1 - F`; with the assumed 6 C cone lag E reaches 0.36 only when the healthy zones are already +1.4 cone over cone 10 (E~ column in `weaktop_s1_timeline.txt`: -0.61 at 13.3 h, +0.36 at 16.25 h, S 0.43). The 1-cone backstop (E >= 1.0, `WZR_BACKSTOP_EXCESS_F`) is unreachable on the guard-cone scale. Cap: 100 % of the planned time |
| weak-zone band 45 C / peer 35 C (guard 4 below band, finish-short) | the finish-short latch ended the run: Top stalled 23 C short, inside both | no trip, run finishes short (as the owner rule) |
| guard 1 relief | no trip occurred (counted trips 0) | n/a |
| stall rule (settle_stalled, 0.15 C/min over 300 s) | ended the wait at 16.76 h | only after the lead zones had soaked |
Why none prevents it: every rule decides by the WEAK zone's state (lag, stall, shortfall) or by a budget of 100 % of the planned time; nothing watches the lead zones' accumulated heat work against the target cone until the guard-cone excess E is large, and E is measured on the wrong (guard cone) scale for a bound this tight.

## 5. Fixes prototyped (harness only, not applied; all with WP-WZ release ON)
- F: "end the firing when the two hottest zones' reading heat work reaches the planned cone, but only while the schedule is held by a lagging zone (ramp lock, auto-stretch or arrival gate)". `s_fix_mode 3`, `s_fix_gate`. Target must be the PLANNED heat work of the schedule (witness_forecast_f of the full schedule, exactly the quantity `wzr_build_schedule` already forecasts), not the chart cone: C10RPL plans +2.27.
- B: "leading zones back off": while the schedule is held, a zone more than 10 C above the lowest reading is controlled to (lowest reading + 10 C) (`lead_backoff_c`). Alone it is not enough for cone 10 (slow +1.08/+0.96/+0.34, run 1.2 h longer; helps cone 04/6: slow bisque -0.20/+0.00/+0.02).
- P: lowering `ramp_assist_stretch_max_pct` to 5: slow cone 10 +0.20/+1.27/-0.73 (the cap released only Top, mask 4; Mid then waited for Bot), size_6h cone 4 bisque -1.00/-1.31/-3.65: rejected (bisque under by 3.6 cone).
- F alone (ungated, thr 0 / -0.10, or median-zone variants): ends the firing too early on rows with no waiting at all (slow bisque Bot -0.44, -0.56) or leaves a +0.55 / +0.39 lead zone; gated mean-of-two-hottest (F3g) is the best single rule but alone leaves Top -0.98.

Recommendation: F3g thr 0 + B10 together (rows below; "none" = today with release on):
| row (cone 10, 1 s dwell) | none | F3g + B10 |
|---|---|---|
| slow owner | +1.63/+1.85/-0.20, 15.74 h | +0.05/-0.02/-0.32, 16.12 h |
| slow Top = Mid | -0.07/+1.47/+1.47 | -0.65/+0.04/+0.02 (Bot is the laggard and ends short) |
| size_6h Top 0.85 | +1.85/+1.84/-0.18 | +0.11/+0.12/-0.32 |
| size_3h Top 0.85, nominal, fast, nominal Top x0.75 | unchanged (+0.03..+0.11) | unchanged within 0.02 |
| slow plain cone 04 / cone 6 | -0.20/+0.34/+0.22 / -0.26/+0.07/-0.35 | -0.20/+0.00/+0.02 / -0.23/+0.06/-0.40 (Top 0.05 worse) |
| size_6h cone 04 / cone 6 | +0.64/+0.64/-0.16 / +0.44/+0.44/-0.63 | +0.07/+0.08/-0.19 / -0.33/-0.33/-0.54 |
| catalogue slow BRTF6, C6PLST, BRTS6 | -0.10/+1.35/-0.05, -0.14/+0.25/-0.13, -0.24/-0.04/-0.37 | +0.01/+0.04/-0.18, -0.11/+0.15/-0.22, -0.22/-0.04/-0.40 |
| catalogue slow C10RPL (plan +2.27) | +4.62/+4.63/+2.68 | +2.31/+2.24/+1.62 (plan +-0.05 on Bot/Mid, Top -0.65 vs plan) |
| catalogue nominal, fast (all 6 profiles) | as listed in section 2 | BRTF6 nominal -0.63/-0.40/-0.41 -> -0.37/-0.21/-0.22 (better), all others identical |
No currently good row is worse by more than 0.1 cone (largest: slow cone 6 Top 0.05, BRTS6 Top 0.03); the one row that moves a good zone is slow with Top = Mid, where Bot goes from -0.07 to -0.65 while Mid/Top go from +1.47 to +0.04/+0.02 (worst zone 1.47 -> 0.65). Nothing over-fires. Top (or the laggard) still ends short: -0.32 on slow (cone 10), -0.65 Bot on slow with Top = Mid, -0.65 vs plan on C10RPL; that is the physical limit of a zone that plateaus at 1262 C.
Not tried: a per-zone setpoint written to the executor (B needs a per-zone target in `profile_executor_pid_tick.c`; the witness trim `trim_applied_c` is the existing carrier), equal-miss on the firing cone instead of the guard cone, the real witness trim, guard-1/4 behaviour of a backed-off lead zone (sfe counts trips, the real guards were not run on the backed-off zones: counted trips were 0 in every F3g + B10 row except where noted in the raw files).

## 8. Phase 2: what shipped (owner ruling 2026-12-20)

Production code (`profile_executor_weak_release.[ch]`, `weak_release_lead_tick` in `profile_executor_ramp_assist.c`):
- **Lead back-off B10.** While a lagging zone holds the schedule (`wzr_cand != 0`, at least 2 eligible zones, not an autotune run) a zone reading more than `WZR_LEAD_BACKOFF_C` (10 C) above the lowest eligible reading is controlled to lowest + 10 C. Eligible = active, not faulted, drives the run, valid reading, not ride-through. The offset only lowers, never raises a setpoint, and is carried in `zone_commanded_setpoint_c` (PID, feed-forward and guards 1, 2, 4 read it). It returns to 0 at `WZR_LEAD_RELEASE_C_PER_S` (3 C/min): a jump back to the schedule made guard 1 trip on the leads (the zone was 19 C under the released setpoint and had not yet started to rise).
- **Equal-miss heating end (replaces the guard-scale test).** Lead excess E = ln(F of the hottest healthy zone / F of the planned schedule) per cone (section 8.3: the first build used the mean of the two hottest), plus the zone's forecast coast (`wzr_coast_f`, section 8.1/8.2) and the floor `WZR_COAST_CONE` (0.02; the first build used a fixed 0.06 and no per-zone forecast). S = shortfall of the laggard (forecast vs plan). End when E >= S, hard end at E >= `WZR_BACKSTOP_EXCESS_CONE` (0.30), never while E < 0. The plan is the schedule up to the last segment within `WZR_PLAN_TAIL_C` (100 C) of the peak, so C10RPL keeps its designed offset. Ending = `wzr_finish_req`: dwell on, `at_end_hold_req` (existing end-hold path), lowered shared target, offsets cleared. No trip, no abort.
- Two zones use the hotter zone; one zone: rule off.

Section 7 of `sim_tube_study` (`KILN_TUBE_PART=wtop KILN_WT_SECTIONS=7`, data in `docs/sim/data/weaktop_s7_two_variants.txt`) scores offsets against the PLANNED heat work: off / A zero-excess (phase 1) / B shipped (equal miss + cap 0.30). `*` marks a row where the rule ended the heating.

Rows B moves (bot / mid / top, plan-scored). THIS TABLE IS ROUND 1 (fixed 0.06 coast, mean of the two hottest, no tail skip) and is kept for the record only; the current numbers are in section 8.3.

| row | off | A | B |
|---|---|---|---|
| slow plain cone 04 | +0.25/+0.79/+0.67 | -0.25/+0.11/+0.05 | -0.15/+0.21/+0.13 |
| slow plain cone 10 | +2.30/+2.46/+0.22 | +0.03/+0.07/-0.40 | +0.27/+0.29/-0.29 |
| slow BRTF6 | +1.25/+2.12/+1.07 | -0.03/+0.10/-0.17 | +0.00/+0.13/-0.14 |
| slow C6PLST | +0.15/+0.54/+0.17 | -0.15/+0.17/-0.25 | -0.03/+0.25/-0.14 |
| slow C10RPL (designed +2.25) | +2.58/+2.59/+0.65 | +0.49/+0.51/-0.32 | +0.93/+0.94/+0.11 |
| slow cone 10, own gains | +2.37/+2.59/+0.33 | +0.02/+0.05/-0.43 | +0.26/+0.28/-0.31 |
| slow cone 10, Top x1.00 of Mid | +0.63/+1.95/+1.95 | -0.31/+0.66/+0.64 | -0.31/+0.65/+0.63 |
| size_6h cone 10, zone 2 at 0.85 | +2.79/+2.79/+1.04 | +0.43/+0.43/-0.24 | +0.43/+0.43/-0.24 |
| size_6h cone 10, zone 0 at 0.85 | +1.05/+2.79/+2.79 | -0.24/+0.44/+0.44 | -0.24/+0.44/+0.44 |

Nominal, fast and size_3h rows: within 0.03 of off in both variants (nominal BRTF6 Bot -0.21 to -0.21, mid/top +0.01; the hold ends 0.6 h later). Slow cone 6 and BRTS6: no change (Top -0.47 / -0.38 is a zone that cannot reach the cone).

Honest limits. (1) B is inside +0.35 on slow cone 10 (+0.27/+0.29/-0.29), slow cone 10 own gains, slow BRTF6 and C6PLST. (2) Over +0.35: slow C10RPL (+0.93/+0.94, scored against plan), slow Top x1.00 (+0.65, where the three zones reach the plan together and the rule only ends it) and size_6h (+0.43/+0.44: the larger kiln coasts further than the fixed 0.06 allowance). The ruled cap cannot hold these: the excess builds after the heating end. (3) Laggard beyond -0.35: slow cone 6 Top -0.47 and BRTS6 Top -0.38 (no change, off is -0.40/-0.32), cone 10 plain Top -0.29 is inside. (4) `wzr_finish_req` end is "finishes short", no fault. (5) Slow BRTF6 shows one guard trip in A and B (0 off); C10RPL trips 64 / 9 / 12 (64 are pre-existing in off).

### 8.1 Round 2 (coordinator review 2026-12-20) -- numbers superseded by 8.4 (round 5)

Changes: (1) The fixed coast constant is replaced by a per-zone coast forecast `wzr_coast_f` (cone kinetics `k(T0)/(gamma*R)`, R = (T0 - 20 C)/tau, tau = the zone's stored plant tau when it is at least 1 h, else 10 h; a small floor `WZR_COAST_CONE` 0.02 stays). The round 2 version over-estimated the coast on purpose; the tau handling of the shipped code is the 60 s floor, x 0.2 and 7200 s default of section 8.2 (this sentence and the table below are the round 2 state). (2) The rule keeps being judged after the laggard stops holding the schedule (`wzr.held_s > 0` or a release earlier in the run): without it Top x1.00 and C10RPL ran on to the natural end. (3) [REMOVED in endrule3 round 3: an end ends only the current segment, programmed tail holds run] A heating end also skipped the rest of the plan tail (`weak_release_skip_tail`: the 1280 C hold after C10RPL's 1300 C peak): ending only the current dwell left those segments running on top of the cap. That is the "end those segments too" answer: the plan the rule judges ends at the last segment within `WZR_PLAN_TAIL_C` of the peak, so the run goes on at the first segment after it.

Round 2 table (offsets vs plan, bot / mid / top; `docs/sim/data/weaktop_s7_two_variants.txt`; superseded by section 8.3):

| row | off | A zero-excess | B shipped |
|---|---|---|---|
| slow cone 04 | +.25/+.79/+.67 | -.30/+.05/+.00 | -.31/+.04/-.01 |
| slow cone 10 | +2.30/+2.46/+.22 | +.03/+.07/-.40 | +.08/+.12/-.38 |
| slow cone 10 own gains | +2.37/+2.59/+.33 | +.02/+.05/-.43 | +.16/+.18/-.36 |
| slow BRTF6 | +1.25/+2.12/+1.07 | +.17/+.32/-.01 | -.14/+.01/-.26 |
| slow C6PLST | +.15/+.54/+.17 | -.04/+.24/-.16 | -.34/+.04/-.42 |
| slow C10RPL | +2.58/+2.59/+.65 | +.49/+.51/-.32 | +.93/+.95/+.12 |
| slow Top x1.00 | +.63/+1.95/+1.95 | -.33/+.62/+.60 | -.62/+.11/+.09 |
| size_6h zone 2 at .85 | +2.79/+2.79/+1.04 | +.37/+.36/-.29 | -.12/-.12/-.52 |
| size_6h zone 0 at .85 | +1.05/+2.79/+2.79 | -.29/+.36/+.37 | -.52/-.12/-.12 |

Nominal, fast and size_3h rows are unchanged within 0.01 cone (some end of hold 0.1 to 0.6 h later: BRTF6, BRTS6, C6PLST).

C10RPL (+0.93 in this scorer) is a unit effect, not an over-fire: the rule counts cones of the FIRING cone the witness engine picks for the plan (firing 35 to 36, ln F per cone 1.293), the scorer counts temperature offsets in units of the label cone 10 spacing (plain cone 10: ln F per cone 0.517). The same lead excess is 2.5 times larger in the scorer's unit. The rule's own reading at the end is E 0.23 plus coast 0.03 = 0.26 (the laggard's shortfall S 0.26: equal miss). The zero-excess variant A ends earlier (E >= 0 without coast) so it is lower here; B waits for the laggard's shortfall, which is what "split the miss" asks for.

Trips: slow BRTF6 (A and B, 1): guard 4 "drifted >31 C for 600 s after settling", zone 0 (the laggard), t = 20247 s, 35.7 C below its setpoint (band 30.7). Reproduces with the end rule ignored and the back-off off (`KILN_WT_A1=1 KILN_WT_NOBACKOFF=1`) and is absent when the WP-WZ release is off: it is the existing weak-release hold of the laggard against guard 4's band, not the new rule. C10RPL: the 64 in "off" and the 1884 per-tick repeats are guard 5 (the plan's own 1300 C peak equals `max_temp_c` 1300 C) plus the Pico ceiling, pre-existing; the 9 / 12 in A / B are guard 1 on zone 2 (the Top laggard 28 C under its setpoint, "rose only 1.90 C in 15 min, need 2.25 C", first at t = 110654 s) and three guard 2 trips on zone 1 / 2 at t = 118427 s and later; they reproduce with the back-off off (11 with the end rule ignored), so they come from the hold-back of a very slow laggard on the 50 C/h last ramp, not from the new rule.

### 8.2 Round 3 (owner unit ruling, coast as best estimate, trips)

- The table now reports the LOCAL cone: offsets x (ln F per cone of the label cone / ln F per cone of the plan's own firing cone); the cone-10 value of variant B is printed beside it. Plain plans: factor 1. C10RPL: 0.40.
- Coast is a best estimate: `wzr_coast_f` uses the stored plant tau x `WZR_COOL_TAU_FRAC` (0.2; the stored tau is the heating constant, the sim plant's cool-down measured about a fifth of it) and `WZR_COOL_TAU_DEFAULT_S` 7200 s when no model is stored (the value that centres the no-model error). `COAST` lines in `docs/sim/data/weaktop_s7_round3_*.txt` print forecast and actual (true field, after the end) per zone. The fractions are fitted on the sim tube plant: a real kiln's cool-down must be measured before they are trusted.
- slow BRTF6 guard 4 trip: harness mirror gap, not firmware. Zone 0 was released by the stretch cap at about 5.4 h; production gives a released zone guard 4 a band of lock band + 20 C + lead below its setpoint (`exec_guard_wire`, 45 C and more), the mirror used 30.7 C. The mirror now takes the production band; the row has 0 trips.

### 8.3 Round 4 (reviewer round, 2026-12-21) -- its table is superseded by 8.4: the back-off now acts only within 100 C of the peak

Changes (all in `profile_executor_ramp_assist.c`, `profile_executor_weak_release.[ch]`, `profile_executor.c`):
- **MED-1, back-off against the ramp lock.** A lead the back-off holds is judged at the ramp lock against its OWN commanded setpoint (`weak_release_exec_tick`, only for zones in `wzr_backoff_mask`, the zones `weak_release_lead_tick` engaged on the previous tick): it is not lagging and never a hold-back candidate. The laggard stays judged against the schedule. A zone is newly held back only while it keeps up with the shared target itself (a zone that lags the target is a laggard), and one already held back stays held until it is within 5 C (half the back-off) of the lowest reading, so it does not let go and re-engage; the lowest zone itself is never held back. Without these two conditions the first fix excused every zone of a kiln that lags 100 C behind (the lowest zone had a stale offset and the lock released): slow BRTF6 tripped guard 4 on its laggard; with them it has 0 trips. Prestart test: laggard 30 / 44 / 58 C under for 2 h: exactly one engagement each, `held_s` advances every tick, the stretch-cap release comes at the same second with and without the back-off.
- **MED-2, the plan tail.** The end rule also judges every ZONE_RAMP segment between the peak and the last segment within `WZR_PLAN_TAIL_C` of it; an end there skips the rest of the tail. It never acts in a programmed cool-down outside that span. An end BEFORE the peak now skips the peak ramp too (`weak_release_skip_tail`: at once, not after the peak ramp).
- **MED-3, the hottest lead, per-tick near a threshold.** E is the hottest participating lead (the cap and the equal miss are per zone: hottest lead against the coldest laggard). Once E is within `WZR_NEAR_CONE` (0.10) of the cap or of S the rule is judged every tick (cone cache reused), not every 60 s; the cap ends within 0.01 cone of 0.30 in the unit test.
- **MED-4, witness offsets.** The heat work uses the same per-zone offsets as the witness engine (`weak_release_zone_offset_c`: own observed `dt_use`, else the median of the observed zones, else the learned start offset L_z0, else the 6 C assumed lag) for both the zone's F and its own plan heat work (`wzr_cone_cache_refresh_z`: f_plan per zone offset). f_plan follows the live plan (no freeze at run start).
- **LOW.** A suppressed end (autotune run, a zone riding through) commits nothing (no release, no `n_rel`). The post-hold judging arms only after `WZR_ARM_HELD_S` (300 s) of real hold-back or a release: a 60 s corner lag leaves the run as with the rule off. `weak_release_record_end` is the rule's own short-end record (cause in `weak_release.reason`, not the median rule). A terminal state and a run start clear the finish request and the lead offsets (tests in `test_profile_executor_prestart.c` and `test_profile_executor_store_link.c`). The dwell-done path is `weak_release_take_end` + `weak_release_advance_segment` (behavioural test: flag, end-of-hold, tail skip, normal end state). Page: "Bot is held at 1190 C (10 C below its setpoint) while Top catches up" from `zones[].own_setpoint_c`, `target_c` and the lagging mask (`leadBackoffNoticeHtml`, web only).
- **Harness.** The two `tube tau 60` relay checks of the autotune harness (RELAY_DONE, sheath lead) are not applied to the owner_real study variants: the slow variant ends its autotune on the 16 h whole-run limit (flags 0x10108) before the relay phase completes, which is the finding, not a regression. The data files now end "done (4 harness checks, 0 failed)" (round 3 data: 8 checks, 2 failed, for that reason).

Table, B = shipped rule, local cones, bot / mid / top, round 3 (before) -> round 4 (after, stored model; no-model within 0.05 except where noted). Full tables: `docs/sim/data/weaktop_s7_round4_stored_model.txt`, `weaktop_s7_round4_no_model.txt`.

| row | before | after |
|---|---|---|
| nominal BRTF6 | -.21/+.01/+.01 | +.04/+.22/+.21 |
| nominal C6PLST | +.11/+.14/+.13 | +.12/+.15/+.14 |
| slow plain cone 04 | -.12/+.23/+.15 | -.17/+.18/+.13 |
| slow plain cone 6 | -.31/+.00/-.47 | -.16/+.29/-.35 |
| slow plain cone 10 | +.26/+.29/-.29 | +.24/+.28/-.29 |
| slow BRTF6 | -.01/+.12/-.14 | -.12/+.05/-.22 |
| slow BRTS6 | -.20/+.01/-.38 | -.19/+.01/-.38 |
| slow C6PLST | -.03/+.25/-.15 | -.23/+.11/-.33 (no model -.29/+.07/-.38) |
| slow C10RPL | +.38/+.39/+.06 | +.38/+.39/+.06 |
| slow cone 10 own gains | +.28/+.30/-.30 | +.26/+.28/-.30 |
| slow Top x1.00 | -.51/+.30/+.28 | -.53/+.21/+.25 (no model -.58/+.14/+.16) |
| size_6h zone 2 / zone 0 | +.27/+.27/-.30, -.31/+.26/+.26 | +.24/+.23/-.31, -.31/+.24/+.24 |

Every other row (nominal / fast / size_3h) is within 0.05 of round 3; fast BRTF6 ends 0.15 h later, nominal BRTF6 mid/top move +0.2 (inside +/-0.35, the hold-back now lasts as long as the laggard really lags). 0 trips in every row except the pre-existing slow C10RPL guard 5 / Pico ceiling (64 / 9 / 12).

C10RPL re-measured (`KILN_WT_DBG=1 KILN_WT7=C10RPL`, `weaktop_s7_round4_c10rpl_debug.txt`): the heating ends in segment 3 (the 50 C/h ramp to the 1300 C peak, setpoint 1292 C, equal miss at E = S = 0.243 rule cones), BEFORE the 1280 C tail, so the MED-2 tail leak is not the cause of +0.38 / +0.39 and the fix leaves the row unchanged. True field minus the rule's reading basis stays about +0.13 local cone (rule E 0.243 + coast forecast 0.005 vs scored +0.38); see KNOWN_ISSUES.

New rows (slow cone 10, weak Top, B, local cones against the ORIGINAL plan; stored model / no model):
- (a) witness trim +5 C on the Mid lead from the start: +0.18/+0.28/-0.32 / +0.13/+0.23/-0.35 (without the trim +0.24/+0.28/-0.29): inside +/-0.35, the rule does not move.
- (b) a witness look extends the peak dwell by 20 min (the plan the rule follows is the longer one from the start; the score keeps the original plan): +1.94/+1.96/+1.12 against the original plan, rule off +2.85/+2.97/+0.83. Against the EXTENDED plan: off +1.67/+1.79/-0.36, B +0.76/+0.78/-0.06. The leads end +0.77 above the extended plan although the rule's cap is 0.30 (E at the end 0.300, S 0.613, `WZRFIN` in `weaktop_s7_round4_witness_extension_debug.txt`): beyond +/-0.35, so NO fix is built here; numbers for a ruling. Caveat: the extension is applied from the start, not at the ramp look 30 min before the peak.

Stack: `weak_release_exec_tick` deepest static path 976 B, `weak_release_lead_tick` 192 B (`check_executor_task_stack_budget.py --root`), called from `executor_task_entry` (688 B frame): about 1664 B against the 3440 B ceiling, so the chain has about 1776 B of headroom; the deepest path overall (3440 of 3440 B) is elsewhere and unchanged.

### 8.4 Round 5 (diagnosis, 2026-12-21): the back-off near the peak only, firing-cone scoring

- Nominal BRTF6 went longer (6.67 h) and 0.25 cone hotter in round 4 although the rule never ended anything (E stayed near -1.9 cones until the natural end). Cause (ablations): the lead back-off. Held 17 C below the schedule for 3 h at 760 to 830 C it saved no heat work but starved the bottom laggard of coupled heat, so the schedule ran 0.65 h later. Ruling: the back-off acts only while the schedule's commanded temperature is within WZR_BACKOFF_NEAR_PEAK_C (100 C) of the plan's highest setpoint; an engaged zone stays until 60 s without a held-back candidate; the reference is the lowest usable reading among the held-back candidates only.
- Open (needs a ruling): two slow rows lose the round 4 benefit because their hold-back sits far below the peak. Slow cone 6 holds at 1040 to 1128 C (peak 1222), slow BRTF6 across the whole ramp (203 to 1222 C). B, label-cone old unit (bot/mid/top), by span: slow cone 6 60/100/150/unlimited C: -0.31/+0.02/-0.40, -0.32/+0.01/-0.45, -0.31/+0.00/-0.47, -0.16/+0.29/-0.35; slow BRTF6: -0.32/+0.11/-0.19, -0.28/+0.11/-0.17, -0.28/+0.11/-0.17, -0.06/+0.11/-0.16. At 150 C nominal BRTF6 starts to engage (9 events, -0.18 bottom); unlimited gives 6.55 h and 96 events.
- Scoring: the main columns are now the true-field excess in the plan's own firing cone (ln F over the plan's F in that cone, divided by that cone's ln F per cone); the old label-cone unit column is kept at the end. The rule and the scorer agree to 0.01 ln F in the same cone; the earlier gap (C10RPL 0.22 against 0.38, extension row 0.27 against 0.76) was the cone frame.
- Property: the rule measures the laggard on its thermocouple. In the sim the reading-based shortfall overstates the ware's by 0.3 to 0.55 cone (slow cone 10: 0.60 against 0.29), which is why the +0.30 cap, not the equal-miss test, ends most rows. Whether the real kiln's weak zone does the same is to be checked against witness cones at the first firing.

Span decision (coordinator ruling 2026-12-21): the span stays at WZR_BACKOFF_NEAR_PEAK_C = 100 C. B, label cone (old unit), bot / mid / top, by span (60 / 100 / 150 C / no limit):

| row | 60 | 100 | 150 | no limit |
|---|---|---|---|---|
| nominal BRTF6 | -.21/+.02/+.01 (0 events) | -.21/+.02/+.01 (0) | -.18/+.02/+.01 (9) | -.17/+.02/+.01, 6.55 h (96) |
| slow cone 6 | -.31/+.02/-.40 | -.32/+.01/-.45 | -.31/+.00/-.47 | -.16/+.29/-.35 |
| slow BRTF6 | -.32/+.11/-.19 | -.28/+.11/-.17 | -.28/+.11/-.17 | -.06/+.11/-.16 |
| slow BRTS6 | -.20/+.01/-.32 | -.20/+.01/-.32 | -.10/+.18/-.29 | -.20/+.00/-.37 |

No span serves both groups. The no-limit variant buys slow cone 6 and slow BRTF6 their round 4 numbers by starving the laggard on healthy kilns (nominal BRTF6 6.55 h, 96 events). At 100 C every row is inside 0.35 except the slow cone 6 top at -0.45 (leads -0.32 / +0.01); slow BRTF6 is inside the band on all three zones. Slow cone 6 is exactly the case of the ROADMAP follow-up "extend the end when the leads sit on plan and a laggard is more than 0.35 cone short" (the next package).

Nominal C6PLST (superseded by 8.6): rule off +0.21 / +0.32 / +0.29 at 9.57 h, rule on +0.20 / +0.26 / +0.24 at 9.59 h (firing cone, 20 engagements); the later rounds end it at 9.49 h on the plan, see 8.6.

Final table at 100 C (firing-cone local cones, true field, original plan; label cone old unit last; engagements = lead back-off engagements in the B run). Data: `docs/sim/data/weaktop_s7_round5_stored_model.txt`, `weaktop_s7_round5_no_model.txt` (4 harness checks, 0 failed each).

| row | rule off (firing cone) | B firing cone, stored model (h) | B firing cone, no model | B label cone (old unit) | engagements (B) |
|---|---|---|---|---|---|
| nominal plain cone 04 | -0.02 / +0.02 / +0.00 | -0.02 / +0.02 / +0.00 (8.67) | -0.02 / +0.02 / +0.00 | -0.01 / +0.01 / +0.00 | 0 |
| nominal plain cone 6 | +0.01 / +0.03 / +0.02 | +0.01 / +0.03 / +0.02 (9.02) | +0.01 / +0.03 / +0.02 | +0.01 / +0.03 / +0.02 | 0 |
| nominal plain cone 10 | +0.02 / +0.04 / +0.03 | +0.02 / +0.04 / +0.03 (14.63) | +0.02 / +0.04 / +0.03 | +0.02 / +0.04 / +0.03 | 0 |
| nominal BTFB04 | +0.01 / +0.03 / +0.02 | +0.01 / +0.03 / +0.02 (10.34) | +0.01 / +0.03 / +0.02 | +0.00 / +0.02 / +0.02 | 0 |
| nominal BTSB04 | +0.01 / +0.03 / +0.03 | +0.01 / +0.03 / +0.03 (13.44) | +0.01 / +0.03 / +0.03 | +0.01 / +0.02 / +0.02 | 0 |
| nominal BRTF6 | -0.50 / +0.04 / +0.03 | -0.50 / +0.04 / +0.03 (6.02) | -0.60 / -0.05 / -0.07 | -0.21 / +0.02 / +0.01 | 0 |
| nominal BRTS6 | +0.01 / +0.03 / +0.02 | -0.01 / +0.01 / -0.00 (7.98*) | -0.08 / -0.06 / -0.07 | -0.01 / +0.00 / -0.00 | 0 |
| nominal C6PLST | +0.21 / +0.32 / +0.29 | +0.20 / +0.26 / +0.24 (9.59) | +0.20 / +0.26 / +0.24 | +0.09 / +0.12 / +0.11 | 20 |
| nominal C10RPL | +0.01 / +0.02 / +0.01 | +0.01 / +0.02 / +0.01 (29.94) | +0.01 / +0.02 / +0.01 | +0.01 / +0.01 / +0.00 | 0 |
| fast plain cone 04 | -0.00 / +0.02 / +0.01 | -0.00 / +0.02 / +0.01 (8.71) | -0.00 / +0.02 / +0.01 | -0.00 / +0.02 / +0.01 | 0 |
| fast plain cone 6 | +0.02 / +0.03 / +0.03 | +0.02 / +0.03 / +0.03 (9.02) | +0.02 / +0.03 / +0.03 | +0.02 / +0.03 / +0.03 | 0 |
| fast plain cone 10 | +0.05 / +0.08 / +0.06 | +0.05 / +0.08 / +0.06 (14.65) | +0.05 / +0.08 / +0.06 | +0.05 / +0.08 / +0.06 | 0 |
| fast BTFB04 | +0.01 / +0.03 / +0.03 | +0.01 / +0.03 / +0.03 (10.34) | +0.01 / +0.03 / +0.03 | +0.01 / +0.02 / +0.02 | 0 |
| fast BTSB04 | +0.01 / +0.03 / +0.03 | +0.01 / +0.03 / +0.03 (13.44) | +0.01 / +0.03 / +0.03 | +0.01 / +0.03 / +0.02 | 0 |
| fast BRTF6 | +0.04 / +0.07 / +0.06 | -0.03 / -0.00 / -0.01 (5.75*) | -0.08 / -0.04 / -0.05 | -0.01 / -0.00 / -0.00 | 0 |
| fast BRTS6 | +0.02 / +0.04 / +0.04 | -0.00 / +0.01 / +0.01 (7.77*) | -0.07 / -0.06 / -0.06 | -0.00 / +0.00 / +0.00 | 0 |
| fast C6PLST | +0.20 / +0.27 / +0.25 | +0.20 / +0.27 / +0.25 (9.34) | +0.20 / +0.27 / +0.25 | +0.09 / +0.12 / +0.11 | 0 |
| fast C10RPL | +0.01 / +0.03 / +0.02 | +0.01 / +0.03 / +0.02 (29.94) | +0.01 / +0.03 / +0.02 | +0.01 / +0.02 / +0.01 | 0 |
| slow plain cone 04 | +0.32 / +0.90 / +0.78 | -0.20 / +0.21 / +0.17 (8.90*) | -0.26 / +0.16 / +0.12 | -0.16 / +0.17 / +0.13 | 5 |
| slow plain cone 6 | -0.61 / +0.02 / -0.81 | -0.63 / +0.01 / -0.91 (9.25) | -0.63 / +0.01 / -0.91 | -0.32 / +0.01 / -0.45 | 7 |
| slow plain cone 10 | +2.27 / +2.43 / +0.22 | +0.25 / +0.28 / -0.57 (16.12*) | +0.19 / +0.23 / -0.63 | +0.24 / +0.28 / -0.29 | 31 |
| slow BTFB04 | +0.00 / +0.02 / +0.01 | +0.00 / +0.02 / +0.01 (10.34) | +0.00 / +0.02 / +0.01 | +0.00 / +0.01 / +0.01 | 0 |
| slow BTSB04 | +0.00 / +0.02 / +0.01 | +0.00 / +0.02 / +0.01 (13.44) | +0.00 / +0.02 / +0.01 | +0.00 / +0.02 / +0.01 | 0 |
| slow BRTF6 | +1.77 / +2.59 / +1.60 | -0.67 / +0.26 / -0.41 (7.18*) | -0.86 / +0.13 / -0.55 | -0.28 / +0.11 / -0.17 | 18 |
| slow BRTS6 | -0.43 / +0.01 / -0.71 | -0.43 / +0.01 / -0.71 (8.57) | -0.43 / +0.01 / -0.71 | -0.20 / +0.01 / -0.32 | 0 |
| slow C6PLST | +0.34 / +0.89 / +0.36 | -0.52 / +0.25 / -0.69 (10.34*) | -0.66 / +0.15 / -0.81 | -0.24 / +0.11 / -0.31 | 23 |
| slow C10RPL | +1.20 / +1.20 / +0.09 | +0.22 / +0.23 / -0.23 (33.21*) | +0.22 / +0.23 / -0.24 | +0.38 / +0.39 / +0.06 | 12 |
| slow cone 10, slow's own autotune gains | +2.34 / +2.55 / +0.33 | +0.27 / +0.28 / -0.59 (16.69*) | +0.21 / +0.23 / -0.65 | +0.26 / +0.28 / -0.30 | 17 |
| slow cone 10, witness trim +5 C on the Mid lead from the start | +2.35 / +2.93 / +0.40 | +0.19 / +0.28 / -0.64 (16.00*) | +0.13 / +0.23 / -0.69 | +0.18 / +0.28 / -0.32 | 25 |
| slow cone 10, STRESS: a witness look extends the peak dwell by a fixed 20 min (plan scored without it) | +2.56 / +2.63 / +0.42 | +1.44 / +1.45 / +0.58 (17.55*) | +1.41 / +1.43 / +0.55 | +1.95 / +1.97 / +1.12 | 31 |
| slow cone 10, a production-sized witness look (extension = the measured shortfall, at most 45 min; plan scored without it) | +2.36 / +2.44 / +0.17 | +0.90 / +0.91 / +0.03 (16.98*) | +0.94 / +0.95 / +0.06 | +1.36 / +1.39 / +0.54 | 31 |
| slow cone 10, Top x1.00 of Mid | +0.63 / +1.93 / +1.93 | -1.09 / +0.24 / +0.25 (14.82*) | -1.19 / +0.16 / +0.16 | -0.54 / +0.24 / +0.25 | 16 |
| nominal cone 10, Top x0.90 of Mid | +0.02 / +0.04 / +0.03 | +0.02 / +0.04 / +0.03 (14.63) | +0.02 / +0.04 / +0.03 | +0.02 / +0.04 / +0.03 | 0 |
| nominal cone 10, Top x0.85 of Mid | +0.03 / +0.05 / +0.04 | +0.03 / +0.05 / +0.04 (14.60) | +0.03 / +0.05 / +0.04 | +0.03 / +0.05 / +0.03 | 0 |
| nominal cone 10, Top x0.80 of Mid | +0.02 / +0.04 / +0.02 | +0.02 / +0.04 / +0.02 (14.60) | +0.02 / +0.04 / +0.02 | +0.02 / +0.04 / +0.02 | 0 |
| nominal cone 10, Top x0.75 of Mid | +0.04 / +0.06 / -0.03 | +0.04 / +0.06 / -0.03 (14.60) | +0.04 / +0.06 / -0.03 | +0.04 / +0.06 / -0.03 | 0 |
| fast cone 10, Top x0.80 of Mid | +0.05 / +0.08 / +0.07 | +0.05 / +0.08 / +0.07 (14.65) | +0.05 / +0.08 / +0.07 | +0.05 / +0.08 / +0.07 | 0 |
| fast cone 10, Top x0.75 of Mid | +0.04 / +0.07 / +0.05 | +0.04 / +0.07 / +0.05 (14.61) | +0.04 / +0.07 / +0.05 | +0.04 / +0.07 / +0.05 | 0 |
| size_3h_3z cone 10, zone 2 at 0.85 | +0.00 / +0.01 / +0.02 | +0.00 / +0.01 / +0.02 (14.65) | +0.00 / +0.01 / +0.02 | +0.00 / +0.01 / +0.02 | 0 |
| size_3h_3z cone 10, zone 0 at 0.85 | +0.00 / +0.01 / +0.01 | +0.00 / +0.01 / +0.01 (14.65) | +0.00 / +0.01 / +0.01 | +0.00 / +0.01 / +0.01 | 0 |
| size_6h_3z cone 10, zone 2 at 0.85 | +2.75 / +2.75 / +1.04 | +0.24 / +0.24 / -0.58 (16.49*) | +0.24 / +0.24 / -0.58 | +0.24 / +0.24 / -0.29 | 2 |
| size_6h_3z cone 10, zone 0 at 0.85 | +1.05 / +2.75 / +2.75 | -0.57 / +0.24 / +0.25 (16.49*) | -0.57 / +0.24 / +0.25 | -0.29 / +0.24 / +0.25 | 2 |

### 8.5 Round 6 (delta review of eb04e20ae, 2026-12-21)

- HIGH-1: the heating end set the shared setpoint from the back-off reference (`wzr_low_c`, the lowest candidate reading of the last tick that had a candidate), which in post mode can be hours old or 0. It now uses this tick's lowest usable reading and is not taken when no zone is usable. New sim row C10COOL (slow cone 10 ramp, then a controlled cool to 1000 C at 80 C/h): the setpoint after the end is the lowest reading (1252.2 C, schedule 1280.3 C), never a rise.
- MED-1: a zone still carrying a back-off offset is excused against its own setpoint whether or not the bit is set, is never a candidate and never enters `wzr_cand_seen`; the hottest lead therefore stays in E. Rows it legitimately changes (B, firing cone, bot/mid/top, stored model): nominal C6PLST +0.20/+0.26/+0.24 to -0.04/+0.04/+0.01 (the cap now sees the hottest lead and ends the hold at 9.49 h, no model -0.09/-0.00/-0.03); slow plain cone 04 -0.20/+0.21/+0.17 to -0.22/+0.22/+0.14 (0.03). All other rows are within 0.02 of round 5.
- Trips: the earlier "64 guard trips" on the C10RPL rows were the cap of the harness event buffer (64) and the harness kiln maximum of 1300 C against a plan peak of 1300 C (guard 5 and the Pico ceiling). The harness now counts from the counters (">=" if the stored events fall short), prints trips before the end of the hold in brackets, and runs plans whose peak reaches 1295 C or more with the kiln maximum 30 C above the peak (a real setup sets its ceiling above the highest programmed setpoint). Slow C10RPL: off 8 (8), A 9 (9), B 12 (12); nominal and fast C10RPL 0. The remaining trips are guard 1 "heating but rose only ..." on the weak top at the 1280 to 1300 C end of the ramp, before the end of the hold. All earlier C10RPL trip counts of 64 were this artifact.
- Data: `docs/sim/data/weaktop_s7_round6_stored_model.txt`, `weaktop_s7_round6_no_model.txt` (5 harness checks, 0 failed each).

### 8.6 Round 7 (second review of c62109862, scorer through the tail, 2026-12-21)

**Scorer.** The main columns now integrate BOTH sides over the same span ("tail"): the plan through all its programmed segments down to peak - 150 C (the last one clamped to it), the run's true field from the start until every zone's sensor node is below peak - 150 C (programmed cool or natural coast, whichever happened; cap 40 h). The second column ("hold") cuts both sides at the end of the hold (the plan without its final programmed cool, the run at the end the sim detects); it replaces the old scorer, which put the plan's cool on one side only (a 0.89 cone shift on C10COOL). Coast on the plan side: where the plan ends above peak - 150 C, or a falling segment has no rate (free cool), the plan side adds the heat work of the OFF run's own natural coast of that zone (end of hold to the floor); the A and B runs differ from it only by where they start to cool. Rows with no programmed cool move by the coast the off run gains, so tail and hold differ by a few hundredths on the rows where the rule does not act. Data: `docs/sim/data/weaktop_s7_round7_stored_model.txt`, `weaktop_s7_round7_no_model.txt`.

**Rows (stored model; bot / mid / top, firing-cone local cones; tail ; hold).**

| row | off | A | B |
|---|---|---|---|
| nominal C6PLST | +0.18 / +0.29 / +0.28 ; +0.21 / +0.32 / +0.29 | +0.16 / +0.24 / +0.22 ; +0.19 / +0.26 / +0.23 | -0.04 / +0.04 / +0.01 ; -0.04 / +0.04 / +0.01 (9.49 h) |
| fast C6PLST | +0.16 / +0.25 / +0.23 ; +0.20 / +0.27 / +0.25 | same | same |
| slow C6PLST | +0.29 / +0.86 / +0.35 ; +0.34 / +0.89 / +0.36 | -0.75 / +0.04 / -0.90 ; -0.79 / +0.06 / -0.90 | -0.50 / +0.23 / -0.67 ; -0.52 / +0.25 / -0.67 |
| nominal C10COOL | -0.03 / +0.01 / -0.03 ; +0.03 / +0.05 / +0.04 | same | same |
| fast C10COOL | -0.03 / +0.04 / -0.00 ; +0.03 / +0.07 / +0.05 | same | same |
| slow C10COOL | +1.52 / +1.57 / -0.34 ; +2.13 / +2.18 / -0.11 | -1.02 / -0.81 / -3.13 ; -0.27 / +0.04 / -2.28 (study variant) | +1.52 / +1.57 / -0.34 ; +2.13 / +2.18 / -0.11 (interim gate, WT-COOL; before it -0.58 / -0.57 / -1.52 ; +0.25 / +0.29 / -0.65) |

**Ruling (coordinator 2026-12-21), nominal C6PLST.** It is not a kiln without a laggard: the bottom zone held the schedule 23 times; with the rule off the firing finishes +0.21 / +0.32 / +0.29 over the plan. With the rule it ends by the equal-miss end at -0.04 / +0.04 / +0.01 (9.49 h). The +0.30 cap was not the trigger (the 8.5 explanation that the cap now sees the hottest lead is wrong for this row). Accepted: a firing that stretches on a nominal kiln now ends on the plan instead of about 0.25 cone over it, which is the rule's stated goal. This replaces the earlier "accepted" line.

**Finding (end rule on a plan with a controlled cool).** Through the tail, slow C10COOL B leaves the leads 0.58 / 0.57 cone UNDER the plan (more than 0.35), and the top 1.52 under (off: -0.34): the programmed cool starts from the lowest reading (1252 C) instead of 1280 C and delivers about 0.8 cone less than the plan counts on. The hold column hides this (+0.25 / +0.29). The rule's own E and S span the peak and the tail within 100 C (WZR_PLAN_TAIL_C) only; a programmed cool outside it is excluded, and the coast is the per-zone forecast (stored cool tau x 0.2 or 7200 s default) plus the 0.02 cone floor. The proper fix (forecast through the programmed tail on both sides and start the cool from the leads' commanded setpoint) is the next package, ROADMAP "end rule v2". Interim built here (WT-COOL): when the first segment after the plan tail is falling with a rate above 0, the rule takes no early end and no lead back-off. Measured (stored model, through the tail): with the end gated but the back-off still on, slow C10COOL B was +1.09 / +1.10 / +0.29 with 13 trips (6 before the end of the hold) and slow C10RPL B +2.23 / +2.24 / +1.77 with 151 trips in 68 h (rule off +1.15 / +1.16 / +0.07), so the back-off is off there as well. Final: slow C10COOL B = rule off (+1.52 / +1.57 / -0.34 ; hold +2.13 / +2.18 / -0.11), slow C10RPL B = rule off (+1.15 / +1.16 / +0.07 ; hold +1.20 / +1.20 / +0.09), nominal and fast rows unchanged (the gate never acts there). Plans with a rate-controlled cool after the tail in the table: C10COOL and C10RPL (its 150 C/h cool is a free cool, 0 C/h, in the catalogue, so the production C10RPL keeps the full rule; the harness substitutes 150 C/h). C6PLST and the BRT plans have none (the peak is the last segment). The A column is the study's zero-excess variant, not shipped, and is not gated.

**Guard 1 on the slow rows.** Guard 1 (thermal_guard.c:645-647): window 900 s, the relief needs duty >= 0.6 and a climb of 0.2 C/min or more; the slow-climb need is 0.15 C/min (2.25 C in 15 min). First trips (all the weak top, zone 2, duty 1.00): slow C10RPL off 1.90 C (0.127 C/min) at 30.74 h, reading 1267.2 C, setpoint 1295.3 C; slow C10RPL B 2.07 C (0.138) at 30.24 h, 1253.3 C / 1281.2 C; slow C10COOL B 2.04 C (0.136) at 18.64 h, 1251.8 C / 1280.0 C. The relief is reached and refuses: every rate below 0.15 is below the relief's 0.2. The harness feeds finish_short and g1_defer as production does. The finish-short latch in the off run formed 1.53 h after its first trip (in the dwell stage), never in B (the heating end lowers the setpoint to the weak top's own reading, so no shortfall below the band is left to latch).

**Rows that would abort before the end of the hold: cones not reached.** slow C10RPL off and, with the interim gate, B (identical to off): would abort at 30.74 h, 1267.2 C (setpoint 1295.3 C); cones not reached. (Before the gate, B aborted at 30.24 h, 1253.3 C; slow C10COOL B at 18.64 h, 1251.8 C; the gate removes the second.) The scores printed for the slow C10RPL rows are what the harness measures with the trip ignored, not a result a kiln would reach. Slow C10COOL off has one trip after the end of the hold.

**Lowered-target latch (second Opus check, 2026-12-21).** The earlier "skip the segments above the lowered target" is replaced: once a rule end has lowered the shared target in a run (`wzr_lowered`, `wzr_lowered_c`), every later ZONE_RAMP segment runs with an effective target of min(programmed, lowered) and its programmed dwell, until the first segment whose programmed target is at or below the lowered target; the plan is followed normally from there. RELAY_IO segments run as programmed, no segment is dropped and no rise is commanded; a capped zone's base setpoint is not raised by its cap after an end. The latch resets at run start and in the terminal state and survives pause and resume. No event-log line was added (it needs buffers). With the gate true the rule's forecast is not computed either. No wtop row moves with these changes (see the data files).

**Rebase onto the autotune-time package and the window-average guard gate (origin/dev 0aaabdc52).** The tube study's gains come from the new autotune and guards 1 and 2 gate on the window-average duty, so the table was rerun (data files updated; 5 harness checks, 0 failed in both modes). The table does not print the gains. Rows that moved by more than 0.02 cone against the pre-rebase table (largest column): slow BRTF6 off tail +1.44 / +2.43 / +1.50 became -0.86 / +0.70 / -0.62 (7.83 h became 7.11 h; A and B now have 1 trip each, before 0); slow plain cone 6 A and B (+0.32 at most); slow plain cone 10 (+0.13); slow cone 10 Top x1.00 (+0.14); fast plain cone 04 (+0.25); nominal C6PLST (+0.05) and slow C6PLST (+0.08); fast BRTF6 and BRTS6 (0.03 to 0.04); the two witness-extension rows (+0.05, with 2 to 5 trips instead of 0 to 4); the remaining rows by 0.02 to 0.06. Slow C10COOL: off and B +1.51 / +1.56 / -0.35 tail (was +1.52 / +1.57 / -0.34), 1 trip after the end of the hold in both, unchanged. Slow C10RPL: off and B +1.15 / +1.15 / +0.08, trips 9 (9) in both (8 (8) before). The interim gate result (B equals off on every C10COOL and C10RPL row) holds.

### 8.7 Guard trips before the end of the hold, and the laggard deferral of guard 1 (2026-12-21)

**Slow BRTF6, A and B: would abort at 5.29 h (guard 4 drift on the bottom laggard); cones not reached.** Zone 0 reads 1041.3 C against its setpoint 1094.2 C (53 C under, drifted over 46 C for 600 s), duty 1.00, window-average duty 1.00, mid-ramp (more than 100 C under the 1222 C peak, so no back-off is engaged). The weak release alone (no heating end) trips at the same tick; the release is on origin/dev; it came with the new autotune gains (Kp 0.0226 / 0.0227 / 0.0263, Ti 253 s against Kp 0.0189 / 0.0189 / 0.0219, Ti 238 s before). Not caused by this package; ROADMAP row under the guard 4 drift follow-up.

**Witness rows.** Both witness-look rows aborted before the end of the hold in A and B by guard 1 on the weak top (zone 2) at 16.32 h: 2.08 C rise against the 2.25 C need over 900 s at duty 1.00 (0.139 C/min, relief needs 0.2), 0.67 h (production-sized) and 1.24 h (STRESS) before the rule's own end. The rule was holding the schedule for that zone with the leads backed off. Fix built: the managed laggards are passed `g1_defer` while the rule is engaged, capped at 6 h (SAFETY_CASE, section "Guard 1 deferred for a laggard ..."). Both rows now have 0 trips (pinned in the harness); no cone or hour in any row moves (stored and no-model tables, 48 rows, 8 harness checks, 0 failed). Longest continuous deferral measured: 13765 s (STRESS B), 11737 s (production-sized), 9100 s (size_6h rows).

**Cost.** A dead element in the laggard while a back-off is engaged (fault at 1150 C in slow BRTF6, at 1220 C in slow cone 10, section 7b of the table): slow cone 10 (the dead zone is a CURRENT candidate): guard 4 at +627 s, as with the rule off; slow BRTF6 (the zone is no longer a current candidate, so after the review fix it is not deferred): guard 1 at +316 s, unchanged. With the first version of the deferral (remembered laggards also deferred) BRTF6 was caught by guard 4 at +663 s; that reach was removed. Half power unchanged (guard 4, +710 s).

### 8.7 Correction after endrule2 (2026-12-21)

The "0.8 cone lost" recorded for slow C10COOL in section 8.6 was a natural coast, not a controlled cool. The simulator used to stop the schedule at a rule end, so the heaters were off and the plant coasted. The programmed cool was never run. With the harness now continuing the programmed cool after a rule end, and the rule itself forecasting through the cool (docs/sim/ENDRULE2_STUDY.md), slow C10COOL ends +0.18 / +0.20 / -0.61 and the modified slow C10RPL (150 C/h cool) +0.20 / +0.20 / -0.25, both with 0 trips in the B column over the whole run (mirror numbers; the trip counts were withdrawn by endrule3, see ENDRULE2_STUDY). The WT-COOL gate described in 8.6 no longer exists.
