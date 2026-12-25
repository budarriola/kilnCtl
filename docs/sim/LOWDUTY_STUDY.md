# LOWDUTY study (2026-12-24)

Study. No firmware change landed (carry not adopted, see Decision). Source: `origin/dev` (worktree `C:\wt\lowduty_ufs2op`, base `ae1d36cbc`) and the log `logs/kiln_runs/autotune_2026-12-24/` (not copied; derived tables in `docs/sim/data/lowduty/`, scripts `analyze.py`, `predict.py`, `phases.py` there; run them with `uv run --with pandas --with numpy python <script> <readings.csv> <outdir>`).

All paths below are under `firmware/KilnFW/App/drivers/` unless stated.

## Decision (2026-12-25): not adopted

The heater carry-over accumulator (packages HOUT-ACC and LOWDUTY) is not adopted. Four measurement rounds in a study worktree (base origin/dev 703cedead, never pushed) showed the following. Plain carry helps the small fast one-zone kiln at a 90 C hold (peak 104.7 C to 99.8 C) but makes kilns with bare thermocouples worse (three zones 102.8 C to 107.7 C staggered; one zone 98.8 C to 103.6 C), because carried on-time is merged into a window that already fires. With thermocouples in tubes (the owner's kiln) nothing changes. Remedy R1 (pulse only while below setpoint) is not clean. Remedy R2 (no merge: a carried pulse only as a standalone minimum pulse, cleared when a window fires on its own command) leaves bare rows equal to dev and the small fast kiln at 96.7 C, but it moves 13 `sim_at_e3q` gate lines on the small presets, four `sim_tube_study` floor pins and several threshold-sensitive `sim_realexec` rows (finish-short end second +12 %, a slow-kiln hold end 10 h 32 min against 10 h 03 min, one fault row that finishes instead) through seconds of on-time difference; four rounds did not explain those rows one by one.

The exact (ideal) rendering shows where the real gain is: with no minimum on-time the small fast kiln peaks at 91.3 C, and one 10 s full-power pulse moves a bare sensor 6 to 9 C at 90 C (tube: 1.1 to 1.4 C). The lever is the minimum on-time itself, not a carry. Also found: on bare-thermocouple kilns even the exact rendering overshoots a 90 C hold at entry by 6 to 11 C, which belongs to the control loop.

Reasons for not adopting: no change on tube kilns, no change on bare kilns under R2, the gain on small fast kilns is better reached through the minimum on-time, and the carry perturbs threshold-sensitive firings in ways not explained. The code is kept as text in `docs/sim/data/lowduty/hout_acc_carry_code_not_adopted.patch.txt`. The sections below record the measurements; where they say "as built" the build was not adopted.

### Follow-ups

- LOWHOLD-MINON: study the minimum on-time by relay type. Kilns with solid-state relays do not need a 10 s minimum; measure the 90 C and 120 C hold rows (bare one and three zones, tube, small fast kiln) at minimum on-times of 10, 5, 2 and 1 s, check which default the setup wizard stores for each relay type, and propose defaults for new setups only (stored settings of existing kilns are never changed without the owner).
- LOWHOLD-ENTRY: bare-thermocouple kilns overshoot a low hold at entry by 6 to 11 C even with an exact heater; find the loop cause (ramp-to-hold hand-over, integral) and a remedy.
- FINSHORT-SENS: the weak-kiln finish-short firing's end moves by -7 % to +12 % and its cone by 0.5 under seconds of on-time difference (ramp lock toggling every 80 to 190 s with rotating lead back-off). The row is a threshold crossing; relates to the lead back-off weakness G4LEAD.

## Short answers

| Question | Answer |
|---|---|
| Is a small duty delivered? | No. A duty below 1/6 (10 s min-on / 60 s window) renders as relay OFF. Not rounded up, not carried over. |
| Is the reviewer right? | Yes, and the log matches the rule exactly. |
| Zone 0 normal 7.636 A? | Stale. The start snapshot had 7.636 A; the end snapshot and both stop snapshots have 13.924 A. Pico `i_present_a` went 3.818 A to 6.962 A. The log inference (6.7 to 7.2 A) was right for the end state. |
| Unsafe? | Nothing unsafe found. One weakness: guards that read commanded duty see "heating" while the relay is off. |

## Q1a: log measurement

Log: 3008 polls, one row per 10.3 to 11.3 s (median 10.6 s). Poll phase against the 60 s window is uniform (`elapsed_s mod 60`, 10 bins: 290 to 304 each), so the polls are a fair random sample of the pulses. The run state is "bringup" for the whole log (`autotune_phases.csv`): the bring-up runs as an executor firing, not the relay phase.

Relay-on fraction by commanded duty band (file `duty_band_on_fraction.csv`, Wilson 95 % interval; empty cells: no polls):

| Band | Zone | polls | mean duty | relay-on | 95 % CI |
|---|---|---|---|---|---|
| 0 to 0.05 | 0 / 1 / 2 | 16 / 27 / 23 | 0.02 / 0.01 / 0.01 | 0 / 0 / 0 | up to 0.19 / 0.13 / 0.14 |
| 0.05 to 0.10 | 0 / 1 / 2 | 12 / 39 / 12 | 0.07 / 0.09 / 0.07 | 0 / 0 / 0 | up to 0.24 / 0.09 / 0.24 |
| 0.10 to 0.15 | 0 / 1 / 2 | 45 / 67 / 12 | 0.14 / 0.13 / 0.12 | 0 / 0 / 0 | up to 0.08 / 0.05 / 0.24 |
| 0.15 to 0.1667 | 0 / 1 / 2 | 212 / 281 / 98 | 0.159 / 0.159 / 0.162 | 0.014 / 0.011 / 0 | 0.005 to 0.04 |
| 0.1667 to 0.2 | 0 / 1 / 2 | 377 / 437 / 305 | 0.176 / 0.177 / 0.179 | 0.172 / 0.174 / 0.184 | 0.14 to 0.23 |
| 0.2 to 0.3 | 0 / 1 / 2 | 224 / 37 / 203 | 0.22 / 0.22 / 0.27 | 0.23 / 0.22 / 0.29 | 0.18 to 0.35 |
| 0.3 to 0.5 | 0 / 1 / 2 | 52 / 115 / 245 | 0.46 / 0.45 / 0.33 | 0.44 / 0.45 / 0.34 | 0.28 to 0.54 |
| 0.5 to 0.8 | 0 / 1 / 2 | 232 / 671 / 116 | 0.65 / 0.62 / 0.71 | 0.65 / 0.62 / 0.72 | 0.59 to 0.79 |
| 0.8 to 1.0 | 0 / 2 | 504 / 660 | 0.89 / 0.98 | 0.89 / 0.97 | 0.86 to 0.98 |

The break is a step at 0.1667, not a gradual loss. Below 1/6 nothing is delivered. At and above it the relay-on fraction equals the duty.

The few relay-on polls in 0.15 to 0.1667 (1 % of 591 polls) are the PI duty crossing 1/6 inside a window, between two polls.

Per 10 minute block (file `block10_duty_vs_on.csv`), the hold stretch:

| Minutes | Z0 duty / on | Z1 duty / on | Z2 duty / on |
|---|---|---|---|
| 90 | 0.161 / 0.056 | 0.109 / 0.000 | 0.170 / 0.093 |
| 100 | 0.168 / 0.107 | 0.161 / 0.054 | 0.194 / 0.196 |
| 110 | 0.166 / 0.073 | 0.160 / 0.036 | 0.180 / 0.164 |
| 120 | 0.164 / 0.071 | 0.159 / 0.036 | 0.174 / 0.143 |
| 130 | 0.163 / 0.055 | 0.161 / 0.018 | 0.169 / 0.109 |
| 140 | 0.164 / 0.056 | 0.157 / 0.037 | 0.178 / 0.185 |
| 150 | 0.164 / 0.073 | 0.163 / 0.055 | 0.170 / 0.109 |

Whole stretch 90 to 150 min (`predicted_vs_observed.csv`): zone 0 duty 0.164, relay-on 0.070; zone 1 duty 0.151, on 0.030; zone 2 duty 0.178, on 0.148. Zone 1 delivered 20 % of its command, zone 0 43 %, zone 2 83 %.

Size of the loss in the hold: the controller commanded a mean 0.164 / 0.151 / 0.178 and the zones got 0.070 / 0.030 / 0.148 of 3600 W. That is 250 W / 108 W / 533 W delivered against 590 W / 544 W / 641 W asked for, per zone. Outside the 0.15 to 0.18 stretch (warm-up under 70 min above 0.17, and the climb above 160 min) the duty is delivered one to one (obs 0.788 against duty 0.785 for zone 0 after 160 min).

## Q1b: the code

Rule (`control/heater_output.c`):

- Line 106: `on_ms = (uint32_t)(duty * (float)cfg->window_ms)`; truncated, computed once at the window start (line 98).
- Lines 107 to 109: `if (on_ms < min_on_ms) { on_ms = 0; /* unachievably short -- render as off, not rounded up */ }`. Dropped. The remainder is not kept.
- Lines 79 to 82: the effective min-on is `max(cfg->min_on_ms, HEATER_MIN_ON_MS_FLOOR)`; the floor is 10000 ms (`control/heater_output.h:49`).
- Lines 126 to 131 (hold comment 117 to 125): the running hold keeps an ON relay on until 10 s of continuous on-time. It only extends a pulse. It never makes a missing one.
- There is no accumulator or carry-over anywhere in the file.

Kiln settings (`pre_stop/api_zones`, all three zones): `heater_window_ms` 60000, `heater_min_on_ms` 10000, `heater_min_off_ms` 100. Clamp at use (`persist/zones_config_accessors.h:434`) does nothing: 60 s is not above the use limit.

Smallest rendered duty is 10 s / 60 s = 0.1667. Prediction against the log:

| Commanded duty | on_ms | Rendered | Predicted relay-on fraction | Observed band |
|---|---|---|---|---|
| 0.05 | 3000 | OFF | 0 | 0 (0 of 51 polls in 0.0 to 0.1) |
| 0.10 | 6000 | OFF | 0 | 0 |
| 0.16 | 9600 | OFF | 0 | 0.014 / 0.011 / 0 |
| 0.1667 | 10000 | 10 s pulse | 0.167 | 0.17 to 0.18 |
| 0.25 | 15000 | 15 s pulse | 0.25 | 0.23 / 0.22 / 0.29 |

Block prediction with the rule applied to each poll duty (`predicted_vs_observed.csv`, `pred_rule` against `obs_on`): zone 0 hold 0.076 against 0.070; zone 1 0.029 against 0.030; zone 2 0.144 against 0.148; climb 0.785 / 0.594 / 0.925 against 0.788 / 0.595 / 0.921. The rule explains the log within 0.01.

Autotune path. The bring-up in this log runs as a firing: `control/profile_executor_pid_tick.c:377` calls `heater_output_duty()` with the boosted duty. The all-zones relay phase uses the same function (`control/autotune_engine_allzones_relay.c:1029`, `heater_output_duty(&zr->heater_state, &zr->heater_cfg, duty, 1000u)`). The single-zone engine uses `heater_output_duty_relay_step` (`control/autotune_engine.c:291`), the same body (`heater_output.c:58-62`). So every path has the same dead zone. Existing awareness in the code: `autotune_engine_internal.h:376-377` ("0.15 x 60 s = 9 s < 10 s, so the bare probe never heated"), probe and identify floors (`autotune_engine_internal.h:386-401`, floor 0.2083 at 60 s / 10 s), `autotune_engine_allzones_relay.c:928` (`relay_held_off`, guard 3 arms while the window renders OFF) and `:1581` ("the PI cannot render the 1/6 duty quantum").

## Q1c: who believes the commanded duty

| Consumer | Uses | At commanded duty under 1/6 | Size |
|---|---|---|---|
| PID integral (executor) | commanded duty | Winds up while the plant gets 0: the I term raises the duty until it crosses 1/6, then a full 10 s pulse arrives. Duty limit-cycles around 1/6. | Hold: zones commanded 0.15 to 0.18, delivered 0.03 to 0.15. Temperature was held, so the integral did compensate. Cost: pulses of 10 s at 100 % (3600 W) instead of a smooth trickle, a sawtooth in the element power. |
| Autotune identification (all-zones relay phase, single-zone step) | duty as plant input | Floored above 1/6 by design (`autotune_engine_internal.h:386-401`, 0.2083 minimum). Not exposed. | None found; the all-zones relay levels `u_lo` come from the level planner; the loop-weak refusal at `autotune_engine_allzones_relay.c:1581` covers the PI case. I did not check the level planner for a low level under 1/6 (not determined). |
| Bring-up PI (this log) | commanded duty | The case seen in this log (hold at 120 C needs 0.15 to 0.18). | See hold above. |
| Feed-forward / hold-duty model | stored model (`k_dc`) | Not measured here. If a model is fitted from commanded duty during a hold under 1/6, its gain is overstated by commanded / delivered, up to 5x for zone 1 (0.151 / 0.030). I did not read the fit code. | Not determined. |
| Guard 1 (heating progress) | `commanded_duty >= progress_duty_min` (default 0.5), `thermal_guard.c:490, 576` | Not armed under 0.5. Not affected. | None. |
| Guard 1 relief / window duty | `progress_window_min_duty >= relief min` (`thermal_guard.c:835`) | Relief counts commanded duty. A window at 0.6 relief with a relay-off command is not possible: above 1/6 duty is delivered. | None. |
| Frozen-reading guard | `commanded_duty > 0` (`thermal_guard.c:541-549`) | Treats duty 0.16 with a relay that is off as "heat commanded". A stuck reading at a steady hold is checked while the element is mostly off. | Possible false trip at a flat hold; none happened in 90 min of hold. Not measured further. |
| Guard 3 (runaway with heat off) | `commanded_duty <= 0 || relay_held_off` (`thermal_guard.c:373`) | Relay path sets `relay_held_off` (`autotune_engine_allzones_relay.c:928`). Whether the executor sets it the same way: not checked. | If not, guard 3 is blind at duty under 1/6. |
| Energy estimate `run_energy` | relay shadow (`persist/run_energy_feed.c:107-119`: "the relay shadow: the post minimum-on-time, post load-cap, post-PWM state") | Correct: counts the real on-time. | None. |
| Dashboard duty display, history `duty_pct`, whole-kiln average duty (`history_slot_t`, `control/profile_executor_internal.h:346-360`) | commanded duty | Shows 0.16 when the heater delivers 0.03 to 0.15. | Display overstates by up to 5x on a zone at a low hold. The cost estimate fed by `power_w` is right; one fed by duty would be wrong. |

## Q1d: recommendation (not implemented)

Option A, carry-over accumulator (sigma-delta). Per window, add duty x window to a per-zone accumulator. Render a pulse when the accumulator holds at least min-on (10 s), subtract it, keep the rest. Every pulse still honours min-on and min-off.

Option B, report "effective duty" next to the commanded one (the rendered on_ms / window). Changes nothing in control. Fixes the displays only.

Switches per hour with a 60 s window (a window gives at most one pulse, so at most 60 per hour):

| Commanded duty | Today | Option A | Option B |
|---|---|---|---|
| 0.05 | 0 (never fires) | 18 per hour (one 10 s pulse every 200 s) | 0 |
| 0.16 | 0 (never fires) | about 58 per hour (a 10 s pulse in 24 of 25 windows) | 0 |
| 0.1667 | 60 per hour | 60 per hour | 60 per hour |
| 0.5 | 60 per hour | 60 per hour | 60 per hour |

Option A never exceeds today's worst case of 60 per hour. It turns a zero into up to 58, only where today's behaviour is wrong. Relay type per `pre_stop/api_zones`: all three heater relays are type 0; `api_status` `relay_life` lists relays 1 to 4 as `ssr` and the K4 relay as `contactor` (rated 100000 cycles), so mechanical wear at the zone outputs is not the limit on this kiln. Owners with mechanical zone relays would see up to 58 switches per hour at 0.16.

Recommendation: A for the control loop, B as well for the display and history. A removes the PI sawtooth (the integral stops fighting a dead zone) and the false overstatement in every duty reader. Cost of A: one float per zone, one place (`heater_output.c`), but the accumulator must be cleared on force_off, window reseed, trip, resume (the reset-one-side bug class), and the tests that pin "duty under min-on renders OFF" and the sim stub must be re-pinned. It changes the delivered heat in every sim row with a duty under 1/6 (ATLOW, hold rows), so the e3q gates need a re-measure. Do not change before the owner rules. Cheaper interim: report effective duty (B) and make the autotune and guard code that reads duty use the rendered duty.

## Q2: stored normal currents

### Q2a: snapshots

Files: `snapshot_start.json` (17:59:59Z, before the run), `snapshot_end.json`, `pre_stop/api_zones`, `post_stop/api_zones`, `pre_stop/api_status`.

| Zone | CT mask | Channel | ESP `normal_current_a` start | ESP end / pre_stop / post_stop | Pico `i_normal_a` start | Pico end |
|---|---|---|---|---|---|---|
| 0 (Top) | 2 | 1 | 7.636 | 13.924 | `i_normal_a[0]` 7.6365 | 13.924 |
| 1 (Mid) | 1 | 0 | 15.218 | 15.253 | `i_normal_a[1]` 15.2175 | 15.2525 |
| 2 | 4 | 2 | 15.533 | 15.404 | `i_normal_a[2]` 15.533 | 15.404 |

Pico `i_present_a`: start 3.81825 (half of 7.6365), end 6.96198 (half of 13.924). The end snapshot's `last_diff` lists the four changed fields together (`snapshot_end.json` about line 836): they were written in one commit.

Channel map: `ct_mask` 2 = bit 1 = channel 1 (zone 0); 1 = channel 0 (zone 1); 4 = channel 2 (zone 2). The reviewer's map is right. Check with `pre_stop/api_status` `ct_current_a` [0.023, 13.529, 14.676]: with zone 0 on, channel 1 reads 13.5 A.

### Q2b: on-current in the log (file `on_current_by_100c.csv`, relay on, amps above 1 A)

| Zone | Band (C) | n | p05 | median | p95 |
|---|---|---|---|---|---|
| 0 | 100 / 200 / 300 / 400 / 500 | 27 / 52 / 83 / 99 / 100 | 2.28 / 4.92 / 13.39 / 13.86 / 7.65 | 14.45 / 14.21 / 14.34 / 14.34 / 14.25 | 14.74 / 14.40 / 14.56 / 14.45 / 14.38 |
| 1 | 100 / 200 / 300 / 400 / 500 | 17 / 50 / 78 / 94 / 109 | 13.33 / 3.39 / 12.59 / 13.20 / 7.68 | 13.49 / 13.20 / 13.36 / 13.32 / 13.27 | 13.69 / 13.39 / 13.51 / 13.45 / 13.42 |
| 2 | 0 / 100 / 200 / 300 / 400 / 500 | 112 / 186 / 129 / 144 / 176 / 168 | 15.29 / 14.57 / 14.38 / 14.46 / 14.50 / 14.46 | 15.46 / 14.90 / 14.61 / 14.70 / 14.70 / 14.68 | 15.64 / 15.59 / 14.80 / 14.92 / 14.90 / 14.87 |

The low p05 values (2 to 8 A) are polls just after a switch edge (envelope rising, about 1 s time constant). The median is flat with temperature. Zone 0 draws 14.3 A (stored 13.924 A, 3 % low); zone 1 13.3 A (15.25 stored, 13 % high); zone 2 14.7 A (15.40 stored, 5 % high). At 240 V and 3600 W, 15.0 A is the nameplate; elements draw 13.3 to 14.7 A.

### Q2c: how 7.636 A was measured, and what it is

Sweep code (`control/zones_current_sweep_engine.c`, `control/zones_current_sweep_task.c`):

- Each zone is energised alone, all other relays forced off: mask 0xFF write (`zones_current_sweep_engine.c` about 1130, "N9").
- Settle 10000 ms, then average 4000 ms (about 8 polls at 500 ms): `zones_current_sweep_engine.c:66-68`. The settle is about ten envelope time constants (`:47-52`).
- Per-zone topology: `zone_sweep_task_record_normal` (`zones_current_sweep_task.c:269-283`) persists the averaged current of the zone's `ct_mask` channels with `zone_normals_set`. Summed or shared channel: delta of the shared channel against the idle baseline (`:449-459`, `zone_sweep_summed_normal_a`, `zones_current_sweep_engine.c:529`).
- So the sweep takes one zone, whole element, after a 10 s settle. A rising envelope is excluded by the settle. A zone with two elements (a second relay on the zone) is measured whole; relays are probed alone only for the channel map.

7.636 / 13.924 = 0.548. A sweep as written would not give half the current of this element. Candidates:

| Candidate | Fits? |
|---|---|
| Envelope caught rising | Not with a 10 s settle. A short settle would give a random fraction, not a stable 0.548. |
| One of two elements measured | Possible only if zone 0 once had a different wiring. Not known. |
| Per-leg current | The sweep reads one CT; not a per-leg quantity. |
| Stale value from an earlier setup (different element, bench fixture, or an earlier calibration scale `k_ct`) | Fits best: the value was replaced as a set (all four fields changed together, `last_diff`) and the new value matches the live current. |

Verdict: stale, not a wrong sweep. Zone 1 and 2 values stayed within 1 % (15.2175 to 15.2525, 15.533 to 15.404), so the replacement was a re-measurement of all three channels (a sweep or a backup restore), and only zone 0 had been far off. The log does not show who or what wrote it: `events.log` has no sweep line and `poll.jsonl` has no sweep status, so the write happened outside the logged window or outside the logger's watch. Not determined: the cause of the old 7.636. Ask the owner whether zone 0's element or CT was changed or a backup restored (`persist/backup_import.c:3487` writes `normal_current_a` from a backup).

### Q2d: consumers of a normal that is half the real current

| Consumer | Use | With stored 7.636 A on a 14 A element |
|---|---|---|
| Pico `i_present_a` (`SaftyFW/src/config_params.c:1134-1190`) | half of the smallest normal, shared scalar | 3.82 A instead of 6.96 A. Threshold lower: the zone still reads "conducting" with a real element. A lower threshold is the safe direction for "heat present" and the wrong direction for detecting a lost heater: a heater at 40 % of its current (about 5.6 A) still reads present. Also `current_sense.c:285` compares `amps > i_present_a`. |
| Pico S14 over-current (`SaftyFW/src/safety_guards.c:1779-1783`) | `amps > i_normal * overcurrent_pct / 100`, default 150 % | Threshold 11.45 A against a real 14.3 A: S14 warns on zone 0 every time it is on. `s14_warn` is a warning flag in these lines; I did not trace whether it trips. |
| Pico S15 under-current (`safety_guards.c:1756, 1880`) | `deficit > i_normal * 0.7` | Threshold 5.3 A: a lost half of the zone would not warn. |
| ESP CT mapping mismatch (`zones_current_sweep_task.c:2902-2915`, ratio 0.4 to 2.5, min delta 0.3 A) | live against normal | 14.3 / 7.636 = 1.87, inside the band: no warning. |
| ESP drift advice `ctnormdrift` (`control/profile_executor.c:417-460`, set above 25 %) | window mean on-current against normal | Set (advice only, "never gates a start, trips or writes the stored value", `:421`). |
| ESP guard 3 and the no-current notice (`control/profile_executor.c:302, 368, 558`) | normal only says a calibrated sensor exists | "never used as a ratio" (`:558`). Correct per the project rule. |
| ESP sweep verdict (`zones_current_sweep_engine.c:316-375`) | 0.5 x normal as respond threshold, floored by noise | Threshold 3.8 A: a zone at 4 A would pass. |

Project rule check: no ESP guard uses the stored normal as a ratio for a trip decision; the exceptions found are advice (`ctnormdrift`), the map mismatch warning, and the sweep verdict. On the Pico the normal is used as a ratio for S14, S15 and `i_present_a`. With the corrected 13.924 A (end snapshot) these are sound: S14 at 20.9 A, S15 at 9.7 A, `i_present_a` 6.96 A. Nothing found that trips or is unsafe; the start state gave a persistent S14 warning on zone 0 and a loose S15.

## Defects and severity

| ID | Defect | Severity |
|---|---|---|
| L1 | Duty under 1/6 renders OFF, no carry-over; the PI integral winds against a dead zone; hold at 0.15 to 0.18 delivered 20 to 83 % | Medium: the hold still held temperature; heat is delivered in 10 s full-power pulses, and every reader of commanded duty overstates |
| L2 | Commanded duty shown in dashboard, history and the average-duty line without the rendered one | Low |
| L3 | Guards reading commanded duty (frozen-reading guard; guard 3 on the executor path not checked) treat a relay-off window as heating | Low to medium, unverified |
| L4 | Stale zone 0 normal (7.636 A) held a loose S15 and an S14 warning until replaced; cause of the stale value unknown | Low (fixed in the end snapshot) |

## Not determined

- Who or what rewrote the Pico and ESP normals between 17:59:59Z and the pre-stop snapshot, and why zone 0 held 7.636 A.
- Whether the feed-forward and model fit read commanded duty.
- Whether the executor sets `relay_held_off` for guard 3 as the autotune relay path does.
- The all-zones relay level planner's lowest level against 1/6.
- Whether S14 `s14_warn` escalates to a trip.
- Whether any ruling already exists on a carry-over accumulator.

## As built (HOUT-ACC, 2026-12-24)

Not adopted (decision 2026-12-25, see top): this section describes the study build, which was never pushed.

### Round 3 scope: firings only (read this first)

The carry-over is a per-state switch, `heater_output_state_t.carry_enabled` (set with `heater_output_set_carry()`, kept by `heater_output_reset()`, default OFF). OFF renders bit-identically to dev (proven by the PWM drift check run in both modes, 74292 ticks, and by a unit test running the dev table against a carry-off state). ON is the carry rule below. It is ON for the profile executor's zone outputs of a firing and its ride-through shadow (the shadow copies the executor's state, so both compare like with like), and OFF for every autotune output (single-zone autotune, all-zones bring-up, dwell and relay phases, and an autotune run through the executor, `s_exec.at_run`). The switch fits in the padding after the two bools: `heater_output_state_t` stays 40 bytes (28 before HOUT-ACC), nothing in `.dram0.data`.

Why: the autotune bootstrap controller and its bring-up guard allowance were tuned for "duty under 1/6 delivers nothing". With the carry on everywhere, the small-tau bring-ups abort (guard 3 RUNAWAY at about 551 s, duty exactly 0, "heat commanded off 168s but temperature rose 20.0C") and the m1 no-fit dwell never settles. With autotune off the carry: sim_at_m1 5390/5390 as on dev; sim_witness identical and green; sim_at_e3q 4431/4441 (was 4134/4243); sim_tube_study 5 failing rows (was 56), the 44 false guard 3 trips came from a stale sim mirror (`relay_held_off = duty*60 < 10`, now the rendered state through `heater_output_window_rendered_off()`, which production and every sim mirror now share).

Open (HOUT-ACC-AT): autotune still drops duty below the minimum on-time (the warm-up hold delivers less than commanded). The fix needs the bootstrap controller and the bring-up guard allowance re-measured.

Bare-plant caveat, stated plainly: with ORACLE gains on the bare owner-type plant (no tubes) the 90 C hold peak got WORSE with the carry, 101.7 C to 110.4 C (entry overshoot +11.7 C to +20.4 C). The owner's kiln has tubes; on the tube plants and the large one-zone plants no 90 C hold crosses 100 C before or after, and `size_20min_1z` improves (104.7 / 103.7 C to 99.8 / 99.0 C).

### Round 3 remaining differences (carry on in firings; nothing re-pinned)

Row table of round 3 (before = `KILN_HACC_NOCARRY=1`, after = carry; traced in "Round 4a" below, which found the shifts are not an early cut-off near the peak):

| row | metric (the e3y_over_worst rows are degrees C of smoothed hold overshoot, not cone) | before | after |
|---|---|---|---|
| sim_at_e3q size_90min_3z | e3y_over_worst (C) | 0.6741 | 0.8892 |
| size_90min_3z@fitfail | e3y_over_worst (C) | 0.9126 | 1.1244 |
| small_tau60_pwr1p5@fitfail | e3y_over_worst (C) | at most 0.5 | 0.6933 |
| small_tau30_pwr0p7 | e3y_under_worst and e3y_mean_lo (C) | 0.5585 | 0.6742 |
| size_20min_1z | e3y_settle_excess (s), p2p_excess (C) | 3231 | 5747, 1.7718 |
| small_tau60_pwr0p7 | e3y_settle_excess (s) | 5518 | 7128 |
| pooled | e3y_pooled_over_excess (C, gate 0.3) | | 0.3735 (not reproduced in round 4a: not printed, at most 0.3) |
| sim_realexec | g4follow fault second (s) | 33861 | 35252 |
| sim_realexec | finshort end second (s) | 34525 | 32073 |

Summary of the same round: sim_at_e3q: 10 failing checks, all e3y rows (a firing with stored gains): size_20min_1z, small_tau30_pwr0p7, small_tau60_pwr0p7, size_90min_3z, small_tau60_pwr1p5@fitfail. Two rows move more than 0.10 cone toward over-fire (size_90min_3z e3y_over_worst 0.674 to 0.889; small_tau60_pwr1p5@fitfail e3y_over_worst under 0.5 to 0.693): stop condition, ruling needed. sim_realexec: the same 5 guard 4 rows as round 2 (the real executor). sim_tube_study: 4 noisy-frozen pins (guard 1 trips about 60 to 70 s earlier) and K4 open 600 C (444 s against 557 s). A before/after for any e3q row is reproducible in one binary with `KILN_HACC_NOCARRY=1` (the dev rendering inside sim_firing_eval).

Fixed in source, host-simulated, NOT kiln-verified. A kiln needs a KilnFW update to get it. No firmware was flashed.

### The rule (`heater_output.c`, `heater_output.h` header table)

At each window start: `want_ms = duty x window_ms + carry_ms`. If `want_ms >= min_on` the window fires `min(want_ms, window_ms)` (the near-1 rule unchanged: within `min_off` of the window it renders full on) and `carry_ms = want_ms - on_ms`. Otherwise the window is OFF and `carry_ms = want_ms`. `carry_ms` is bounded to `min_on` (at most one deferred pulse). The running hold (a started pulse lasts 10 s) is unchanged. Each window still has at most one ON and one OFF, so the switch count per window never exceeds the old maximum.

Carry is cleared by: duty at or below 0 or NaN (on every call), `heater_output_reset` (run start, run stop, autotune start and stop), `heater_output_force_off` (trip, latch, halt, pause, stop), `heater_output_seed_phase`, a window reseed (`heater_output_duty_relay_step` with `level_changed`), and a change of the effective window or minimum on-time (two stored keys). `heater_output_note_denied` leaves it alone: a load-cap denial is repaid through the executor's `deferred_on_ms`. The header holds the full table. The PC mirror `plant_sim.py _pwm_render` is updated the same way; `check_heater_output_pwm_drift.ps1` passes (65 vectors, 37146 ticks, exact).

State added: three `uint32_t` (12 bytes) in `heater_output_state_t` (`carry_ms`, `carry_window_ms`, `carry_min_on_ms`). The state lives in `zone_runtime_t` (`heater_state` and the ride-through `rt_win.shadow`, in `s_exec`) and `s_at.zr[]` (autotune), all `EXT_RAM_BSS_ATTR` (PSRAM): 3 zones x 3 states x 12 bytes = 108 bytes of PSRAM, nothing in `.dram0.data`. `profile_exec_status_t` is untouched.

### Unit result (60 s window, min on 10 s, min off 100 ms, 60 min, 100 ms ticks)

| duty | relay-on fraction | pulses per hour | switches per hour | shortest pulse |
|---|---|---|---|---|
| 0.01 | 0.0085 | 3 | 6 | 10.2 s |
| 0.03 | 0.0300 | 10 | 20 | 10.8 s |
| 0.05 | 0.0500 | 15 | 30 | 12.0 s |
| 0.10 | 0.1000 | 30 | 60 | 12.0 s |
| 0.16 | 0.1600 | 30 | 60 | 19.2 s |
| 0.1667 | 0.1683 | 60 | 120 | 10.1 s |
| 0.25 | 0.2500 | 60 | 120 | 15.0 s |
| 0.5 | 0.5000 | 60 | 120 | 30.0 s |
| 0.9 | 0.9000 | 60 | 120 | 54.0 s |
| 1.0 | 1.0000 | 1 | 2 | full |

At 0.16 the rule fires every second window with 19.2 s, so 30 pulses per hour, not one per window. Never more than 60 pulses (120 switches) per hour. The 0.01 row is one pulse short of the exact fraction (a pulse of 10 s is 0.0028). Top-end rule with min off 100 ms: duty above 1 - 100/60000 = 0.9983 renders full on; a loss of 0.0017 at most, negligible. Not changed.

### Closed loop: 60 C/h ramp, then a 60 min hold at 120 C (`sim_hout_acc_hold.c`, `build_sim_hout_acc_hold.ps1`, bootstrap PI, 60 s window)

| plant, zone | duty before | delivered before | duty after | delivered after |
|---|---|---|---|---|
| tube 3z, z0 / z1 / z2 | 0.153 / 0.145 / 0.151 | 0.028 / 0.024 / 0.040 | 0.041 / 0.029 / 0.044 | 0.044 / 0.033 / 0.044 |
| bare 3z, z0 / z1 / z2 | 0.153 / 0.132 / 0.129 | 0.053 / 0.037 / 0.051 | 0.062 / 0.037 / 0.056 | 0.067 / 0.043 / 0.062 |
| tube 1z (whole kiln, one TC) | 0.149 | 0.034 | 0.039 | 0.042 |
| large 1z (size 2) | 0.161 | 0.114 | 0.116 | 0.123 |
| large 3z (size 2), z0 / z1 / z2 | 0.161 / 0.161 / 0.160 | 0.114 / 0.108 / 0.109 | 0.116 / 0.115 / 0.116 | 0.123 / 0.120 / 0.122 |

Before the change the commanded duty is about 0.15 and the delivered fraction is a quarter of it (the owner's kiln defect, reproduced). The integral wound up to 0.15 to get 0.03 delivered. After the change the commanded duty falls to the true hold duty (0.03 to 0.12) and equals the delivered fraction within one pulse.

Ripple and error, same runs (reading peak-to-peak over the whole hold, over the last 30 min, over the hold after the first 20 min; mean error is mean reading minus 120 C):

| plant, zone | whole hold before / after (C) | after 20 min before / after (C) | hold-entry overshoot before / after (C) | mean error before / after (C) |
|---|---|---|---|---|
| tube 3z z0 | 2.27 / 6.28 | 1.81 / 1.71 | -0.7 / +3.6 | -1.37 / +2.58 |
| tube 3z z1 | 3.69 / 3.79 | 2.55 / 1.37 | +0.1 / +2.3 | -1.88 / +1.26 |
| tube 3z z2 | 3.77 / 4.18 | 2.72 / 1.06 | -0.5 / +1.8 | -2.16 / +1.29 |
| bare 3z z0 | 6.29 / 10.50 | 3.74 / 4.38 | +0.3 / +4.2 | -1.49 / +1.67 |
| bare 3z z1 | 11.89 / 16.06 | 10.09 / 11.59 | +5.5 / +10.1 | -1.62 / +1.28 |
| bare 3z z2 | 13.52 / 18.95 | 9.66 / 13.87 | +5.7 / +12.1 | -0.92 / +2.88 |
| tube 1z | 3.89 / 4.08 | 3.11 / 1.17 | -1.1 / +2.0 | -2.13 / +1.53 |
| large 1z | 10.56 / 10.23 | 8.90 / 4.57 | +0.3 / +1.6 | -0.24 / +1.48 |
| large 3z (z0 / z1 / z2) | 10.6 / 10.1 / 10.5 -> 10.2 / 9.9 / 9.8 | 8.9 / 7.9 / 8.2 -> 4.6 / 4.5 / 4.8 | +0.3 / +0.5 / +0.4 -> +1.6 / +1.5 / +1.3 | -0.2 / -0.1 / -0.1 -> +1.5 / +1.4 / +1.5 |

Reading: on the tube plants and the large plants the settled ripple (after 20 min) improves, by up to 4.3 C on the large kiln. The whole-hold ripple is worse by 0.1 to 4.0 C on tube zone 0 and by 4 to 5 C on the bare plant. The cause is the hold-entry overshoot (up to 3.6 C on the tube, 12 C on the bare plant): before, the integral was starved by the dead zone and the plant coasted in under the setpoint; now the integral and the heat are real and the bootstrap PI overshoots the 120 C hold entry as it does on every other hold. The bare plant also settles worse (z2 +4.2 C after 20 min); it is a plant the owner's kiln does not have (the owner's kiln has a tube) and its limit cycle is a controller effect (see the `sim_firing_eval.h` note on bootstrap gains). **These rows exceed the 0.5 C ripple limit of the package, so no pin was re-pinned; see the report.**

### Relay wear, full cone 6 firing (150 C/h to 600, 300 C/h to 1100, 120 C/h to 1222, 10 min hold; bootstrap PI), pulses (relay OFF to ON) per hour

| plant | before z0 / z1 / z2 | after z0 / z1 / z2 | peak C before / after |
|---|---|---|---|
| tube 3z (7.7 h) | 33.1 / 59.7 / 59.5 | 33.4 / 59.7 / 59.6 | 1224 / 1224 |
| bare 3z | 33.1 / 59.5 / 59.4 | 33.1 / 55.6 / 59.4 | 1225 / 1225 |
| tube 1z | 45.1 | 45.2 | 1225 / 1225 |
| large 1z (9.7 h) | 26.0 | 26.1 | 1222 / 1222 |

The highest value is 59.7 pulses per hour (119.4 switches), at the old maximum of one per window. The cone 6 firing is almost all above 1/6 duty, so the carry changes the count by under 1 percent.

### Guards (item 5: do guards see the rendered state)

| guard | file:line | finding |
|---|---|---|
| Frozen reading (guard 7) | `thermal_guard.c:541-549` | Counts commanded duty above 0 as heating. A rendered-off window does not hide a stuck sensor (it stays stuck on or off) and a window that is off cools the kiln, so the reading moves (needs +-0.05 C for 600 s to trip). Harmless; no change. |
| Guard 3, executor path | `profile_executor.c:2562-2564` | Already feeds `relay_held_off = duty > 0 && window_started && on_ms_this_window == 0 && !relay_on`. With the carry a deferred window has `on_ms_this_window == 0`, so guard 3 arms exactly while the window renders OFF. Correct; no change. |
| Guard 3, all-zones autotune relay | `autotune_engine_allzones_relay.c:928` | Same rule. No change. |
| Guard 3, single-zone autotune | `autotune_engine.c:665-700` | Does NOT pass `relay_held_off` (as before); guard 3 stays unarmed while the duty is above 0. It can hide a welded relay during a rendered-off window; no false trip. The step duty has a floor of 0.2 (`AUTOTUNE_STEP_MIN_DUTY`), which always renders on, and the relay low branch is nonzero. Not changed: unchanged exposure, tiny. |
| Guards 1, 2, 4 | `thermal_guard.c:576, 902, 1177` | Use commanded duty and `relay_held_off`; a deferred window is the same state as the dropped window of today, so nothing new. |
| Ride-through shadow | `ridethru_window.c:51` | Renders the copied duty through the same `heater_output_duty`, so the shadow now carries too and the debt accounting compares like with like. |

### Inexpressible configs and single-zone autotune guard 3

A config whose window is shorter than the minimum on-time (not expressible) now fires carried pulses, and it over-delivers during the running hold's 10 s extension (the extension is not credited against the carry). Such a config is policed at the config layer: `heater_output_cfg_expressible` and the window rule `window_ms >= 3 x max(min_on, 10 s)` in `zones_http.c` / `zones_config_accessors.h`, and use is clamped by `zone_heater_cfg_clamp_for_use`; only a cfg built outside that policing reaches it. No code change. The single-zone autotune does not pass `relay_held_off` to guard 3 and stays as it is: its step duty has a floor of 0.2 (`AUTOTUNE_STEP_MIN_DUTY`), which always renders on in a 60 s window.

### Tests rewritten

`test_heater_output.c`: the 2000 ms window / duty 0.4 test used to pin "never closes the relay"; it now pins "closes once the carry reaches the minimum". The 0.02 and 0.2 / 20 s single-window tests still pass unchanged (first window is off). New: unit table, alternating 0.3 / 0.0, every reset path, the `>=` boundary, 20 s and 600 s windows.

### Hold with the gains a firing really uses (round 2)

Gains: ORACLE = the e3q "nominal" gains (Tyreus-Luyben on the exact ultimate point, exact feedforward and loss model, fitted at a 1000 C hold); QUICK = the engine's no-relay result gains (e3q `case_no_relay_hold`). Plants: the e3q presets that have them, plus the owner and large plants (ORACLE only: e3q has no QUICK run for them). 60 C/h approach, 60 min hold, supply walk seed 1, 0.3 C sensor noise (as the e3q firings). Harness `sim_hout_acc_gains.c`, `build_sim_hout_acc_gains.ps1`; raw output `docs/sim/data/lowduty/hold_real_gains_before.txt` and `_after.txt`. The bootstrap PI table above describes the autotune warm-up only (a firing is refused without stored PID constants).

Columns are before / after. Overshoot = hottest zone's worst reading minus the level in the first 20 min of the hold; peak = highest reading of the whole run; "over 100 C" asks whether the peak crosses 100 C; settled p2p = worst zone's reading peak-to-peak after 20 min of the hold.

| plant | gains | level C | entry overshoot C | peak C | over 100 C | mean error C | settled p2p C |
|---|---|---|---|---|---|---|---|
| big_uncoupled | ORACLE | 90 | +4.15 / +2.45 | 96.2 / 93.5 | 96.1 / 93.5 | no / no | -1.15 / -0.27 |
| big_uncoupled | QUICK | 90 | -0.54 / +1.42 | 92.6 / 92.7 | 91.8 / 92.7 | no / no | -5.54 / -0.56 |
| big_uncoupled | ORACLE | 120 | +4.75 / +3.13 | 126.0 / 123.1 | 126.0 / 123.1 | YES / YES | -0.78 / -0.16 |
| big_uncoupled | QUICK | 120 | +0.27 / +1.80 | 122.8 / 122.7 | 122.3 / 122.7 | YES / YES | -5.10 / -0.26 |
| big_uneven_power70 | ORACLE | 90 | +3.73 / +2.08 | 96.4 / 92.9 | 96.2 / 92.9 | no / no | -1.01 / -0.22 |
| big_uneven_power70 | QUICK | 90 | +0.01 / +2.08 | 93.8 / 93.1 | 92.9 / 92.9 | no / no | -4.57 / -0.49 |
| big_uneven_power70 | ORACLE | 120 | +4.24 / +2.49 | 126.1 / 122.8 | 126.1 / 122.8 | YES / YES | -1.03 / -0.16 |
| big_uneven_power70 | QUICK | 120 | +0.69 / +1.91 | 123.4 / 122.7 | 122.7 / 122.7 | YES / YES | -4.00 / -0.14 |
| big_dead_time_x2 | ORACLE | 90 | +6.21 / +2.74 | 98.5 / 93.9 | 98.5 / 93.9 | no / no | -0.95 / -0.24 |
| big_dead_time_x2 | QUICK | 90 | +1.52 / +1.86 | 95.1 / 93.8 | 93.5 / 93.8 | no / no | -5.55 / -0.55 |
| big_dead_time_x2 | ORACLE | 120 | +7.05 / +2.70 | 128.1 / 124.0 | 128.1 / 124.0 | YES / YES | -0.96 / -0.22 |
| big_dead_time_x2 | QUICK | 120 | +2.48 / +2.50 | 124.3 / 123.4 | 124.3 / 123.4 | YES / YES | -5.07 / +0.38 |
| size_6h_3z | ORACLE | 90 | +1.45 / -0.09 | 94.5 / 92.6 | 94.3 / 92.5 | no / no | -1.88 / -0.69 |
| size_6h_3z | ORACLE | 120 | +2.12 / -0.38 | 124.9 / 122.6 | 124.9 / 122.6 | YES / YES | -1.72 / -0.70 |
| size_3h_3z_pwr0p7 | ORACLE | 90 | +2.55 / +1.95 | 94.2 / 92.5 | 94.2 / 92.5 | no / no | -1.02 / -0.16 |
| size_3h_3z_pwr0p7 | ORACLE | 120 | +2.34 / +1.10 | 123.9 / 122.6 | 123.9 / 122.6 | YES / YES | -1.07 / -0.05 |
| size_20min_1z | ORACLE | 90 | +13.44 / +9.84 | 104.7 / 99.8 | 104.7 / 99.8 | YES / no | -0.64 / +1.59 |
| size_20min_1z | QUICK | 90 | +11.62 / +4.13 | 103.7 / 99.0 | 103.7 / 99.0 | YES / no | -0.94 / +0.93 |
| size_20min_1z | ORACLE | 120 | +11.38 / +4.71 | 140.7 / 124.7 | 140.7 / 124.7 | YES / YES | +0.28 / +0.17 |
| size_20min_1z | QUICK | 120 | +10.84 / +3.32 | 141.5 / 127.4 | 141.5 / 125.6 | YES / YES | -0.22 / -0.21 |
| owner tube 3z | ORACLE | 90 | +2.61 / +1.58 | 92.6 / 91.6 | 92.6 / 91.6 | no / no | -0.18 / +0.25 |
| owner tube 3z | ORACLE | 120 | +2.68 / +1.02 | 122.7 / 121.1 | 122.7 / 121.1 | YES / YES | -0.10 / +0.10 |
| owner bare 3z | ORACLE | 90 | +11.66 / +20.39 | 101.7 / 110.4 | 101.7 / 110.4 | YES / YES | +1.26 / +1.69 |
| owner bare 3z | ORACLE | 120 | +12.05 / +20.51 | 132.0 / 140.5 | 132.0 / 140.5 | YES / YES | +1.68 / +2.15 |
| owner tube 1z | ORACLE | 90 | +3.12 / +0.49 | 93.1 / 91.1 | 93.1 / 91.1 | no / no | +0.37 / +0.02 |
| owner tube 1z | ORACLE | 120 | +2.55 / +0.58 | 122.6 / 120.6 | 122.6 / 120.6 | YES / YES | +0.07 / -0.04 |
| large 1z (size 2) | ORACLE | 90 | +1.42 / -0.23 | 94.4 / 92.5 | 94.4 / 92.5 | no / no | -1.89 / -0.63 |
| large 1z (size 2) | ORACLE | 120 | +1.96 / -0.09 | 124.5 / 122.5 | 124.3 / 122.5 | YES / YES | -1.84 / -0.69 |

Reading (the numbers are the table):
- With real gains the change makes every plant better or equal except the bare owner plant: entry overshoot and settled ripple fall (big presets: overshoot 4 to 7 C to 2 to 3 C, ripple 10 to 5 C; owner tube 2.6 to 1.6 C, ripple 3.9 to 2.2 C; large one-zone 1.4 to -0.2 C; QUICK gains: mean error -5 C to -0.5 C, the old dead zone left the kiln 5 C under).
- 90 C hold, peak over 100 C: no tube plant and no large one-zone plant crosses 100 C before or after. `size_20min_1z` (a 20 min kiln, one zone) crossed before (104.7 / 103.7 C) and does not after (99.8 / 99.0 C), still within 1 C of the line. The bare owner plant crossed before (101.7 C) and crosses after, higher (110.4 C): a bare thermocouple on this kiln has 12 to 20 C of overshoot with the ORACLE gains; the owner's kiln has a tube.

### Long sims and the full host tier, measurement only (round 2, nothing re-pinned)

Each long sim run alone with `-TestTimeoutSec 3000`, on this tree and on its base (ae1d36cbc, a separate worktree). No pin, bound or expectation was edited.

| sim | base | this tree | what moved |
|---|---|---|---|
| sim_at_e3q | PASS 4441/4441 | FAIL 4134/4243 (213 FAIL lines) | `small_tau30_pwr0p7`, `small_tau60_pwr1p5`, `small_tau60_pwr0p7` (5 of 5 seeds ABORTED by guard 3 in the bring-up, at about 550 s: heat commanded off 168 s, the reading rose 20 C and sat 17 C over the setpoint); also `size_20min_1z`, `big_dead_time_x2`, `size_90min_3z`, `size_3h_3z_b20`, `big_coupling_strong`, `big_coupling_vstrong`, `big_underpowered_top` rows and the coverage and checkpoint-decision pins |
| sim_at_m1 | PASS 5390/5390 | FAIL 4356/5162 (806 FAIL lines, mostly one cascade) | the "forced no-fit" run on `big_underpowered_top` does not finish inside the 16 h cap (state ALLZONES, dwell never completes; base: DONE at 15.3 h); the run is left active and 205 later starts are refused ("fake executor: no template or a bad profile"); the weak-top x0.55 to x0.78 rows fail the same way |
| sim_tube_study | PASS | FAIL (56 FAIL lines) | 44 "M4: no guard 3 false trip in a healthy cone firing", 5 "no guard 3 false trip in the low-temperature holds", 4 g12study pinned rows, 2 endrule2 pins (C10RPL, C10COOLIO) |
| sim_witness | PASS | PASS | output identical apart from build paths |
| sim_realexec | PASS | FAIL (5) | g4follow fault second 35252 vs 33861 (dev); g4follow weak element end 30150 vs 30637; g4follow veto 26043 vs 26021; g4follow small element veto 42594 vs 42832; finshort end 32073 vs 34525 |

Full host tier (this tree, `-Tier full -TestTimeoutSec 2400`): `RUN FAILURES (8)`: profile_executor_prestart, autotune_engine_prestart, sim_realexec, sim_autotune_szct, sim_firing_eval, sim_at_m1, sim_at_e3q, sim_tube_study. The `sim_firing_eval` pins (sweep reproduction, +-0.006) move by 0.1 to 0.9 C (for example ramp_max_err 3.27 to 2.88, low_T_overshoot 3.00 to 3.43).

Cause, as far as measured: the guard mirrors of these sims, and guard 3's heat-off window in the engine, were written for a relay that renders a duty under 1/6 as OFF. `sim_tube_study.c:597` builds `relay_held_off = duty > 0 && duty x 60 s < 10 s`, which is no longer the rendered state (a carried pulse fires in such a window), so a pulse is read as "relay held off, temperature rising": a false RUNAWAY. The production executor does not have that formula (it feeds the rendered state, `profile_executor.c:2562`), so the false trips in that sim are the mirror. The e3q bring-up trips are different: the commanded duty is exactly 0 (reading above the setpoint) and the kiln keeps rising from heat that is now delivered earlier at low duty; that one may apply to the production guard 3 (its non-CT runaway check allows for lag through `response_time_s`), and needs a ruling. The no-fit run that does not finish is an engine behaviour change, not a mirror.

## Round 4a: trace of the shifted rows and remedy R1

Measurement only. Nothing re-pinned, no production change committed. Binary: `sim_at_e3q` at `701c3448c` plus test-only trace hooks (`KILN_HACC_TRACE=<prefix>`, `KILN_HACC_TRACE_RUN=<comma list of sfe_open numbers>`, `KILN_HACC_RUNS=1` in `sim_firing_eval.c` and `sim_autotune_e3q.c`). Before = `KILN_HACC_NOCARRY=1` (reproduces dev exactly: sim_at_e3q PASS 4441/4441, sim_realexec 33861 / 34525 s). Traces: one row per second, per zone setpoint, measured, true element temperature, commanded duty, relay state, rendered on-time of the window, carry (ms). Raw traces (about 70 MB) are not kept; the per-minute trimmed traces (`*_c_*` carry, `*_n_*` dev) and every table below are in `docs/sim/data/lowduty/r4a/` (`task1_per_zone_report.txt` has every zone and phase; scripts `ana2.py`, `ana3.py`, `pp.py`, `md.py` there regenerate them from raw traces). Phases of every firing: ramp1 (20 to 600 C), hold600 (600 C dwell and arrival wait), ramp2 (600 to 1105 C), final hold (1105 C, 7200 s plus arrival wait).

### What the metrics are (correcting the round 3 labels)

The round 3 table calls the e3y_over_worst shift "+0.215 cone". It is not cone. `e3y_over_worst` is the worst seed of (M1 firing minus ORACLE firing) in degrees C of the largest 300 s smoothed error over the hold. `e3y_settle_excess` is seconds, `e3y_p2p_excess` and `e3y_mean_lo` degrees C. The cone numbers (cone firings, 900 s hold, same seed) are in the last table below and move by at most 0.09 cone, mostly downward.

### Task 1: the five rows, traced (worst seed, carry against dev)

Worst seeds: size_90min_3z seed 2 (and its @fitfail twin, M1 run 122 and ORACLE 123), small_tau60_pwr1p5@fitfail seed 3, small_tau30_pwr0p7 seed 1, size_20min_1z seed 5, small_tau60_pwr0p7 seed 1. I reproduced each metric from the trace (smoothed over reproduces 2.555 / 2.552, 1.666 / 1.878, 2.372 / 2.200, settle 4129 / 7708 s exactly).

Per firing (smoothed hold overshoot, C; dev then carry):

| row, seed | M1 over | ORACLE over | excess | M1 peak measured per zone, dev to carry (C) | ORACLE peak measured per zone, dev to carry (C) |
|---|---|---|---|---|---|
| size_90min_3z s2 | 2.552 to 2.555 | 1.878 to 1.666 | 0.674 to 0.889 | z0 1110.14 to 1110.13, z1 1109.97 to 1110.14, z2 1110.00 to 1110.16 | z0 1109.48 to 1109.53, z1 1109.34 to 1109.51, z2 1109.54 to 1109.95 |
| size_90min_3z@fitfail s2 | 2.790 to 2.790 | 1.878 to 1.666 | 0.913 to 1.124 | M1 trace bit-identical (0 of 491 windows below 1/6 in every zone) | as above |
| small_tau60_pwr1p5@fitfail s3 | 2.200 to 2.372 | 1.790 to 1.679 | 0.411 to 0.693 | z0 1112.97 to 1113.82, z1 1113.73 to 1114.30, z2 1112.15 to 1112.46 | z0 1116.62 to 1117.36, z1 1116.52 to 1117.27, z2 1117.27 to 1116.76 |
| small_tau30_pwr0p7 s1 | mean below setpoint 1.907 to 2.062 | 1.348 to 1.388 | under excess 0.559 to 0.674 | z0 1112.96 to 1112.75, z1 1113.00 to 1112.68 | z0 1115.21 to 1114.96, z1 1115.33 to 1115.03 |
| size_20min_1z s5 | settle 4130 to 7709 s | 1470 to 1962 s | settle excess 3231 to 5747 s | z0 1111.45 to 1111.68 | z0 1115.92 to 1115.40 |
| small_tau60_pwr0p7 s1 | settle 6827 to 7657 s | 1309 to 529 s | settle excess 5518 to 7128 s | z0 1109.55 to 1109.46, z1 1109.12 to 1109.23, z2 1109.57 to 1109.55 | z0 1112.92 to 1112.75, z1 1112.84 to 1112.47, z2 1112.13 to 1112.02 |

The final setpoint is 1105.0 C, so overshoot of the measured peak is the table value minus 1105.0 (4.2 to 12.4 C over the setpoint in both renderings; the peaks differ by 0.01 to 0.85 C, 0.85 only on small_tau60_pwr1p5 zone 0). The time of every peak, the true element peak (14.5 to 56.4 C over the setpoint, within 1.2 C between renderings) and every zone are in `task1_peaks_table.txt`.

Where the two renderings first differ, and how far apart they are at the end of each phase (measured temperature, carry minus dev, each run read at its own phase end; range over the zones):

| row | first rendered on-time difference (s) | first true-temperature difference above 0.5 C (s, C) | ramp1 end | hold600 end | ramp2 end | final hold end |
|---|---|---|---|---|---|---|
| size_90min_3z M1 | 421 (ramp1) | 422 s, +2.2 C | -0.2 to -0.0 | -1.4 to -1.1 | +1.3 to +1.6 | -0.4 to +0.4 |
| size_90min_3z ORACLE | 361 (ramp1) | 362 s, +2.2 C | -0.9 to +0.0 | -0.2 to +0.3 | -0.3 to -0.1 | -0.3 to -0.1 |
| small_tau60_pwr1p5@fitfail M1 | 121 (ramp1) | 122 s, +10.2 C | -16.3 to -1.8 | -10.2 to +10.0 | -8.9 to -8.5 | -9.2 to -7.2 |
| small_tau60_pwr1p5@fitfail ORACLE | 121 (ramp1) | 122 s, +10.2 C | -29.1 to -14.3 | -5.9 to +13.5 | -8.0 to -6.2 | +1.2 to +4.7 |
| small_tau30_pwr0p7 M1 | 121 (ramp1) | 122 s, +9.5 C | +0.3 to +0.5 | +2.0 to +2.6 | +0.2 to +0.4 | +0.6 to +0.7 |
| small_tau30_pwr0p7 ORACLE | 121 (ramp1) | 122 s, +9.5 C | -2.1 to -1.4 | +2.9 | -1.6 to -1.4 | -1.9 to -1.8 |
| size_20min_1z M1 | 121 (ramp1) | 122 s, +9.7 C | -1.3 | -3.9 | -5.4 | -3.5 |
| size_20min_1z ORACLE | 121 (ramp1) | 122 s, +9.7 C | -1.2 | +1.4 | -3.9 | -0.5 |
| small_tau60_pwr0p7 M1 | 61 (ramp1) | 62 s, +4.8 C | -0.3 to +0.2 | -1.1 to -0.4 | -0.1 to +0.2 | -1.0 to -0.2 |
| small_tau60_pwr0p7 ORACLE | 61 (ramp1) | 62 s, +4.8 C | -0.5 to +1.0 | -3.2 to -2.8 | +0.7 to +1.1 | -1.5 to -0.4 |

Every row diverges in ramp1, 1 to 7 minutes after the start (the first carried pulse; the first different on-time is the minimum over the zones). The end-of-phase differences at the ends of the ramps are inflated by timing: the carry run's phases start and end up to 150 s apart from dev (the arrival wait and ramp lock differ), and a ramp moves 0.04 C/s.

Windows below 1/6 and what the carry delivered there (range over the zones, per phase; "pure carry pulses" = windows whose commanded on-time is below 10 s but which rendered a pulse; "added" = rendered on-time above the commanded duty times 60 s, in kJ at the zone power; the phase energy of carry and dev is nearly equal; windows per zone, dev in brackets, the carry run can have one more or less because the ramp ends at a different second):

| row, phase | windows per zone | below 1/6: dev | below 1/6: carry | pure carry pulses (count, kJ) | added by carry (kJ, share of phase energy) | pulses with measured at or above setpoint (count, kJ) |
|---|---|---|---|---|---|---|
| size_90min_3z M1 ramp1 | 232 (dev 232) | 1 to 2 (0 to 1 %) | 1 to 2 (0 to 1 %) | 0 to 1, 0.0 to 41.9 | 20.8 to 21.5, 0.2 % of 8932 to 8936 kJ | 0 to 1, 0.0 to 41.9 |
| size_90min_3z M1 hold600 | 32 (dev 32) | 0 (0 %) | 0 (0 %) | 0, 0.0 | 0.0, 0.0 % of 1021 to 1026 kJ | 0, 0.0 |
| size_90min_3z ORACLE ramp1 | 232 (dev 232) | 3 to 4 (1 to 2 %) | 6 to 7 (3 to 3 %) | 1, 39.5 to 40.1 | 101.0 to 122.4, 1.1 to 1.4 % of 8914 to 8917 kJ | 1, 39.5 to 40.1 |
| size_90min_3z ORACLE hold600 | 33 (dev 33) | 0 (0 %) | 0 (0 %) | 0, 0.0 | 0.0, 0.0 % of 1066 to 1069 kJ | 0, 0.0 |
| small_tau60_pwr1p5@fitfail M1 ramp1 | 232 (dev 234) | 115 to 116 (49 to 50 %) | 199 to 201 (86 to 87 %) | 70 to 71, 297.4 to 301.8 | 240.3 to 245.3, 45.9 to 46.6 % of 523 to 527 kJ | 20 to 21, 75.7 to 82.2 |
| small_tau60_pwr1p5@fitfail M1 hold600 | 35 (dev 35) | 9 to 10 (26 to 29 %) | 17 to 19 (49 to 54 %) | 0 to 2, 0.0 to 11.4 | 44.8 to 47.4, 42.6 to 43.7 % of 105 to 109 kJ | 0, 0.0 |
| small_tau60_pwr1p5@fitfail ORACLE ramp1 | 232 (dev 233) | 122 (52 %) | 196 to 197 (84 to 85 %) | 66 to 67, 274.7 to 280.1 | 232.0 to 234.8, 44.1 to 44.9 % of 523 to 526 kJ | 18 to 19, 69.4 to 74.9 |
| small_tau60_pwr1p5@fitfail ORACLE hold600 | 34 (dev 33) | 13 to 15 (39 to 46 %) | 17 to 19 (50 to 56 %) | 0 to 2, 0.0 to 10.6 | 41.6 to 42.0, 39.5 to 39.9 % of 105 kJ | 0, 0.0 |
| small_tau30_pwr0p7 M1 ramp1 | 232 (dev 233) | 54 (23 %) | 97 (42 %) | 37, 29.2 to 29.3 | 21.9, 13.3 % of 164 kJ | 9, 6.8 |
| small_tau30_pwr0p7 M1 hold600 | 32 (dev 33) | 0 (0 %) | 0 (0 %) | 0, 0.0 | 0.0, 0.0 % of 37 kJ | 0, 0.0 |
| small_tau30_pwr0p7 ORACLE ramp1 | 232 (dev 233) | 68 (29 %) | 96 to 97 (41 to 42 %) | 32 to 33, 24.1 to 25.1 | 23.0, 14.0 % of 165 kJ | 5 to 6, 3.4 to 4.2 |
| small_tau30_pwr0p7 ORACLE hold600 | 32 (dev 30) | 0 (0 %) | 0 (0 %) | 0, 0.0 | 0.0, 0.0 % of 37 to 37 kJ | 0, 0.0 |
| size_20min_1z M1 ramp1 | 232 (dev 233) | 69 (30 %) | 133 (57 %) | 50, 214.4 | 164.1, 23.0 % of 713 kJ | 13, 51.8 |
| size_20min_1z M1 hold600 | 33 (dev 32) | 0 (0 %) | 0 (0 %) | 0, 0.0 | 0.0, 0.0 % of 149 kJ | 0, 0.0 |
| size_20min_1z ORACLE ramp1 | 232 (dev 233) | 92 (40 %) | 135 (58 %) | 46, 198.5 | 173.4, 24.3 % of 713 kJ | 13, 53.4 |
| size_20min_1z ORACLE hold600 | 31 (dev 30) | 0 (0 %) | 0 (0 %) | 0, 0.0 | 0.0, 0.0 % of 142 kJ | 0, 0.0 |
| small_tau60_pwr0p7 M1 ramp1 | 232 (dev 232) | 27 to 29 (12 to 12 %) | 60 to 61 (26 to 26 %) | 20 to 21, 43.9 to 46.4 | 44.9 to 45.3, 8.5 to 8.6 % of 527 to 527 kJ | 2 to 3, 3.6 to 5.7 |
| small_tau60_pwr0p7 M1 hold600 | 32 (dev 32) | 0 (0 %) | 0 (0 %) | 0, 0.0 | 0.0, 0.0 % of 99 to 99 kJ | 0, 0.0 |
| small_tau60_pwr0p7 ORACLE ramp1 | 232 (dev 232) | 46 to 49 (20 to 21 %) | 60 to 63 (26 to 27 %) | 16, 33.8 to 34.2 | 47.3 to 52.0, 9.0 to 9.9 % of 527 kJ | 1, 1.8 to 1.9 |
| small_tau60_pwr0p7 ORACLE hold600 | 32 (dev 32) | 0 (0 %) | 0 (0 %) | 0, 0.0 | 0.0, 0.0 % of 97 kJ | 0, 0.0 |

### Cause per row, from the traces only

- **size_90min_3z (0.6741 to 0.8892) and @fitfail (0.9126 to 1.1244).** The firing under test did not change: its smoothed overshoot is 2.552 to 2.555 C (peaks within 0.17 C in every zone), in the @fitfail twin it is bit-identical (the zone never commands below 1/6 in any of 491 windows). The metric moved because the ORACLE reference firing improved by 0.21 C (1.878 to 1.666): the carry gives it 6 to 7 sub-minimum windows in the first minutes of ramp1 against 3 to 4, one extra 40 kJ pulse, 1.1 to 1.4 % of the ramp energy; all zones are back within 0.9 C by the end of ramp1 and within 0.4 C after the final-hold entry. Nothing below 1/6 occurs near the peak. Effect size 0.21 C, under the 0.5 C noise floor, and the cone offsets of the cone firings hardly move (M1 +0.214 to +0.226, ORACLE +0.214 to +0.216; @fitfail M1 +0.308 both).
- **small_tau60_pwr1p5@fitfail (at most 0.5 to 0.6933).** Both firings change: M1 smoothed overshoot 2.200 to 2.372 (+0.17 C), ORACLE 1.790 to 1.679 (-0.11 C), sum +0.28 C. The carry is large here but only in the cold phases: 86 % of ramp1 windows and 49 to 56 % of hold600 windows sit below 1/6 (dev: 49 to 52 % and 26 to 46 %), and the carry delivers 44 to 47 % of the energy of those phases at a different time, while the total phase energy stays equal (526.8 against 523.9 kJ). In ramp2 and the final hold nothing is below 1/6. The firing enters the final ramp in a different state (measured -8.9 to -8.5 C at the ramp end for M1) and peaks 0.31 to 0.85 C higher in the three zones. Both rendering hold a 14 C peak-to-peak limit cycle. The traces show where the difference enters (the cold ramp and the 600 C dwell, through a different state at ramp2 entry); they do not isolate which of those states sets the 0.17 C. The cone offsets fall: M1 +0.413 to +0.387 (hi), +0.336 to +0.299 (lo), ORACLE +0.270 to +0.249.
- **small_tau30_pwr0p7 (under 0.5585 to 0.6742).** Carry only in ramp1 (42 % of windows below 1/6 against 23 %, 13 % of the phase energy moved earlier; the total is equal, 164.5 against 164.6 kJ). The final hold has zero sub-minimum windows. The M1 mean error in the second half of the hold falls from -1.907 to -2.062 C (0.155 C lower) while ORACLE moves -1.348 to -1.388: excess 0.559 to 0.674. Peak differences 0.2 to 0.3 C. Both renderings ripple 11 C peak-to-peak. A 0.12 C shift of a mean taken over a 11 C ripple; below the noise floor. Cone M1 +0.223 to +0.195 (lower).
- **size_20min_1z (settle 3231 to 5747 s; p2p excess to 1.7718).** The settle time is the last moment the smoothed error leaves plus or minus 2 C. The hold is a limit cycle of 14.4 C (dev) and 14.75 C (carry) measured peak-to-peak with 3 against 6 excursions beyond the band; dev's last excursion was at 4129 s of a 9582 s hold, carry's at 7708 s of a 7728 s hold. Amplitude unchanged, the position of the last band crossing moved. Smoothed overshoot 1.587 to 1.720 (+0.13 C). The p2p excess (error range after half the hold) moves 1.31 to 1.77 C: M1 4.65 to 4.76, ORACLE 3.34 to 2.99. Carry is below 1/6 in 57 % of the ramp1 windows (30 % in dev) and nowhere later. Cone M1 +0.322 to +0.234: the cone result improves.
- **small_tau60_pwr0p7 (settle 5518 to 7128 s).** Same character: carry only in ramp1 (26 % of windows against 12 %, 8.6 % of the phase energy), nothing below 1/6 afterwards. M1's last excursion moved from 6826 s to 7656 s with a 6.7 to 6.9 C ripple (6 against 5 excursions); ORACLE's moved the other way, 1308 to 528 s. Both are the placement of a band crossing in a persistent ripple; amplitudes (M1 6.72 to 6.87 C, ORACLE 5.90 to 5.73 C) do not change.

Hypothesis (a command below 1/6 delivers nothing on dev, which acts as an early cut-off while the PID output decays near the peak or at a zone the neighbours heat; with carry the same command delivers pulses): **refuted for all five rows.** In all 24 zone runs, ramp2 and the final hold hold zero windows with a commanded duty in (0, 1/6) in either rendering, so there is no sub-minimum command near the peak to cut off. The carry acts in ramp1 (the cold ramp, 0.4 to 86 % of windows) and, on small_tau60_pwr1p5 only, in the 600 C dwell. Its total energy per phase equals dev's within 1 %; it moves delivery earlier. Pulses arriving with the measured temperature at or above the setpoint: 0 to 21 per zone, all in ramp1, almost all within the first 80 minutes while the setpoint is below about 100 C and the reading sits 1 to 10 C above it (outliers at 6601 s and 9121 s), 1.8 to 82 kJ per zone, none in any hold. What the data support instead: the carry changes the cold-phase trajectory, the state entering ramp2 differs, and the e3y metrics (maxima, last crossings, means over a ripple, taken on a worst seed against a reference that also moved) move by 0.1 to 0.3 C or by the position of a band crossing. In two rows (size_90min_3z, both) it is the ORACLE reference that moved, not the firing under test.

Cone results of the cone firings (900 s hold, same seed; dev to carry, hi / lo):

| row | M1 hi | M1 lo | ORACLE hi | ORACLE lo |
|---|---|---|---|---|
| size_90min_3z s2 | +0.214 to +0.226 | +0.212 to +0.222 | +0.214 to +0.216 | +0.212 to +0.213 |
| size_90min_3z@fitfail s2 | +0.308 to +0.308 | +0.277 to +0.277 | +0.214 to +0.216 | +0.212 to +0.213 |
| small_tau60_pwr1p5@fitfail s3 | +0.413 to +0.387 | +0.336 to +0.299 | +0.270 to +0.249 | +0.266 to +0.227 |
| small_tau30_pwr0p7 s1 | +0.223 to +0.195 | +0.208 to +0.184 | +0.205 to +0.204 | +0.201 to +0.204 |
| size_20min_1z s5 | +0.322 to +0.234 | +0.322 to +0.234 | +0.230 to +0.240 | +0.230 to +0.240 |
| small_tau60_pwr0p7 s1 | +0.108 to +0.118 | +0.093 to +0.094 | +0.202 to +0.192 | +0.193 to +0.184 |

No cone offset moves toward over-fire by more than 0.012; the largest shift is 0.088 cone downward.

### Task 2: scratch remedy R1 (not adopted)

R1: a carry pulse is emitted only while the zone's control error is positive (commanded setpoint minus reading above 0 C, decided at each window start); at or above the setpoint a sub-minimum command renders as on dev and the carry is cleared. Wiring: `heater_output_state_t.carry_gate_off`, set by the executor before each `heater_output_duty()` call (`profile_executor_pid_tick.c`), by the sim harness the same way, and copied into the ride-through shadow every tick (`ridethru_window.c`). Patch text: `docs/sim/data/lowduty/r1_scratch_not_adopted.patch.txt` (it also holds the measurement switches `KILN_HACC_R1`, `KILN_HACC_NOCARRY` in `heater_output.c`, and a gate-call counter). Wiring check: in `sim_realexec` the gate closed in 225222 of 1581857 calls, yet R1 gave the same seconds as carry.

| row | metric | dev rendering | carry | carry with R1 |
|---|---|---|---|---|
| size_90min_3z | e3y_over_worst (C) | 0.6741 | 0.8892 | 0.6741 |
| size_90min_3z@fitfail | e3y_over_worst (C) | 0.9126 | 1.1244 | 0.9126 |
| small_tau60_pwr1p5@fitfail | e3y_over_worst (C) | 0.41 | 0.6933 | 0.8123 |
| small_tau30_pwr0p7 | e3y_under_worst, e3y_mean_lo (C) | 0.5585 | 0.6742 | 0.5223 |
| small_tau30_pwr0p7 | e3y_over_worst (C) | 4.594 | 5.3693 | 5.7099 |
| small_tau30_pwr0p7 | e3y_p2p_excess (C) | 1.8319 | 2.2121 | 1.8949 |
| size_20min_1z | e3y_settle_excess (s) | 3231 | 5747 | 3165 |
| size_20min_1z | e3y_p2p_excess (C) | 1.31 (seed 5, under the 1.5 gate) | 1.7718 | 1.9040 |
| small_tau60_pwr0p7 | e3y_settle_excess (s) | 5518 | 7128 | 6661 |
| all presets | normal pass pooled mean M1 - ORACLE smoothed overshoot (C, limit 0.30) | +0.149 | +0.178 | +0.122 |
| all presets | e3y_pooled_over_excess, fit-failed pass | not printed (at most 0.3) | not printed (at most 0.3); the round 3 value 0.3735 is not reproduced at this commit | not printed (at most 0.3) |
| sim_at_e3q | verdict | PASS 4441/4441 | FAIL 4431/4441 | FAIL 4429/4438 |
| sim_realexec | g4follow fault second (s) | 33861 | 35252 | 35252 |
| sim_realexec | finshort end second (s) | 34525 | 32073 | 32073 |
| sim_realexec | g4follow weak element end / veto fault / small element veto (s) | 30637 / 26021 / 42832 | 30150 / 26043 / 42594 | 30150 / 26043 / 42594 |
| sim_tube_study | failed checks of 328 | 1 (owner_real start estimate, present on dev) | 6 | 2 |
| sim_tube_study | guard 3 false trips | 0 | 0 | 0 |
| sim_tube_study | K4 open 600 C trip delay (s, pin 557) / noisy-frozen 1150 C (pin 701) | 557 / 701 | 444 / 706 | 444 / 701 |

Hold study, 90 C level, ORACLE gains, ramp 60 C/h then 60 min (`sim_hout_acc_gains`; peak C / entry overshoot C / settled peak-to-peak C), dev, carry, carry with R1:

| plant | dev | carry | carry with R1 |
|---|---|---|---|
| size_20min_1z ORACLE | 104.7 / +13.44 / 29.7 | 99.8 / +9.84 / 15.0 | 102.8 / +8.18 / 21.1 |
| size_20min_1z QUICK | 103.7 / +11.62 / 28.8 | 94.5 / +4.49 / 9.8 | 99.6 / +7.66 / 17.5 |
| owner bare 3z | 101.7 / +11.66 / 10.8 | 110.4 / +20.39 / 13.1 | 103.9 / +13.34 / 14.7 |
| owner tube 3z | 92.6 / +2.61 / 3.9 | 91.6 / +1.58 / 2.2 | 93.0 / +3.05 / 2.3 |
| owner tube 1z | 93.1 / +3.12 / 3.5 | 91.1 / +0.49 / 2.0 | 92.1 / +2.08 / 2.2 |
| large 1z (size 2) | 94.4 / +1.42 / 9.2 | 92.5 / -0.23 / 4.1 | 94.1 / -0.26 / 7.0 |

(The carry column here differs from the round 2 table in the QUICK 20 minute row, 94.5 against 99.0 C, and one big_uncoupled row: the tree moved after round 2.) All 28 rows are in `docs/sim/data/lowduty/r4a/hold_gains_{dev,carry,r1}.txt`.

Reading of R1: it removes the size_90min_3z shift exactly (the only pulse there was the one at the ramp start, with measured at the setpoint), brings the 20 minute settle and the small_tau30 under-fire back to dev, and brings the owner bare plant from 110.4 C to 103.9 C (dev 101.7 C). It makes four things worse than carry: small_tau60_pwr1p5@fitfail over 0.6933 to 0.8123 C, small_tau30_pwr0p7 over 5.3693 to 5.7099 C, the tube plant peak (91.6 to 93.0 C) and the 20 minute hold ripple (15.0 to 21.1 C). realexec and the tube floor pins (K4 open 600 C) do not move at all. R1 is not a clean remedy. No equally small R2 was found in the traces: the shifts enter in the cold ramp, where a gate on the sign of the error does not separate harmful from useful pulses (pulses with the measured temperature at or above the setpoint are a minority and sit in the first 80 minutes of ramp1). R2 was not measured.

### Not done in this round

Task 3 (the small_tau30_pwr0p7 bring-up guard 3 abort, the big_underpowered_top no-fit dwell, the temperature rise of one 10 s pulse per sim preset) was skipped for context; nothing about it was measured. HOUT-ACC-AT follow-up stays open.

## Round 4b: ideal rendering, pulse rise, finish-short row

Measurement only. Nothing re-pinned, no production code changed. Test-only additions: `KILN_HACC_IDEAL=1` in `sim_firing_eval.c` (the heater renders every window's commanded on-time exactly: a block of duty x 60 s rounded down to the 1 s tick, the remainder carried, the same window phase; the PID terms p, i, ff are added to the `KILN_HACC_TRACE` rows), `KILN_HG_LEVEL=<C>` and `KILN_HG_STAGGER=1` in `sim_hout_acc_gains.c`, `KILN_HACC_RXTRACE`, `KILN_HACC_FS_ONLY` and a harness-side `KILN_HACC_NOCARRY` (clears the carry flag the executor sets at run start) in `sim_realexec.c`, and the new `sim_hout_acc_pulse.c`. Data and the small analysis scripts: `docs/sim/data/lowduty/r4b/` (trimmed to 10 s rows; `hold90_*` = the 90 C hold study traces, `finshort_*` = 60 s traces of the finish-short row, `pulse_rise_10s.txt`, `an*.py`). Run the traces with `KILN_HACC_TRACE=<prefix> KILN_HACC_TRACE_RUN=1 KILN_HG_LEVEL=90 KILN_HG_ONLY="owner bare"` and `KILN_HACC_NOCARRY=1` / none / `KILN_HACC_IDEAL=1`.

Correction of the round 3 label: the e3y_over_worst shifts in the round 3 row table are degrees C of smoothed hold overshoot, not cone (the table header now says so; round 4a already measured the cone shifts, at most 0.09).

One finding about the study harness itself: `sim_hout_acc_gains` ran the three zones' 60 s windows in phase (no stagger); the real executor staggers PID zones by rank / n (39 s and 19 s phases, pinned in `sim_realexec`). Both are given below; the stagger rows are the realistic ones.

### Task 1: three renderings of the 90 C hold rows (ORACLE gains, 60 C/h then 60 min)

Hold entry (setpoint reaches 90 C) is at 4261 s (owner bare) and 4201 s (size_20min_1z). Peak = highest measured reading over the whole run; entry overshoot = highest reading minus 90 C in the first 20 min of hold (worst zone); min above 100 = minutes with the measured reading above 100 C (worst zone) and, in brackets, the element (true) node; ripple = peak-to-peak of the measured reading from 30 to 60 min of hold (worst zone).

| row | rendering | peak C | entry overshoot C | min above 100 C, measured (element) | ripple C, 30 to 60 min |
|---|---|---|---|---|---|
| owner bare 3z, in phase (round 4a harness) | dev | 101.7 | +11.66 | 0.5 (3.6) | 10.8 |
| | carry | 110.4 | +20.39 | 2.0 (4.7) | 13.1 |
| | ideal | 101.1 | +8.75 | 0.2 (0.8) | 3.9 |
| owner bare 3z, staggered (real executor) | dev | 102.8 | +12.77 | 0.8 (3.1) | 10.8 |
| | carry | 107.7 | +17.68 | 2.2 (4.9) | 13.3 |
| | ideal | 101.3 | +10.88 | 0.4 (0.8) | 4.5 |
| size_20min_1z | dev | 104.7 | +13.44 | 12.0 (13.0) | 29.7 |
| | carry | 99.8 | +9.84 | 0.0 (4.8) | 15.0 |
| | ideal | 91.3 | +1.32 | 0.0 (1.9) | 1.8 |
| owner tube 3z, staggered | dev / carry / ideal | 91.9 / 91.4 / 91.9 | +1.65 / +1.43 / +1.87 | none | 3.6 / 2.2 / 0.9 |

On the bare plant the peak of the carry run is the top zone (zone 2) in the first heat cycle after hold entry (4547 s in phase, 4562 s staggered; dev's peak is in the same cycle, 4558 s). The bare ideal "peak" of 101.1 / 101.3 C is the approach before the hold (4179 s, top zone) and not the hold; the ideal hold peak is 98.8 / 100.9 C.

**1. Does the ideal rendering also overshoot at entry? Yes on the bare plant, no on the 20 minute plant, so the answer is different for the two rows.**
- Owner bare: ideal overshoots +8.75 C in phase, +10.88 C staggered, against dev +11.66 / +12.77 C and carry +20.39 / +17.68 C. About 75 to 85 percent of the dev overshoot and 43 to 60 percent of the carry overshoot is there with a perfect heater. That part belongs to the control loop (gains, window quantisation, the bare sensor): with a 60 s window and a 0.2 to 0.3 duty the loop commands 12 to 19 s blocks, and one 10 s block moves the top zone's sensor by 8.4 C (task 2), so each cycle swings the reading by 8 to 10 C. The carry adds 6.8 C (staggered) to 11.6 C (in phase) beyond the ideal rendering, and 4.9 C (staggered) beyond dev; that part belongs to pulse timing. In the traces: top zone, staggered, window at 4460 s commands 7.7 s (below 10 s, nothing rendered, 7.7 s carried), the window at 4520 s commands 17.2 s and renders 24.9 s (dev 17.6 s; the ideal rendering delivers the 8.2 s in the window that commanded it); the 7.3 s of extra full power lands in the cycle that is already at its peak and the reading reaches 107.7 C instead of 102.8 C. In phase the same thing: carry 9.98 s plus base 19.3 s = a 29 s block, reading +22 C in 45 s (dev renders the 19 s base only).
- size_20min_1z: ideal is clean, +1.32 C (peak 91.3 C, ripple 1.8 C). Dev +13.44 C and carry +9.84 C are both far above it, so on this plant the overshoot is made by the rendering: sub-minimum commands are rounded to nothing (dev) or to one 10 s pulse (carry), and one 10 s pulse moves the sensor 9.1 C (task 2). Carry is better than dev by 3.6 C only because dev winds the integral further before its first pulse (dev integral term at entry 0.055, carry 0.006, ideal -0.002).

**2. Carry run on the bare plant, 30 minutes before hold entry (staggered; the in-phase run gives the same counts).** Zero pure carry pulses (no window renders a pulse whose commanded on-time was below 10 s) in any zone; the carry only adds to windows that fire anyway: zone 1 in 10 of 30 windows, about 2 s each, zones 0 and 2 never. Relay on-edges in the 30 minutes: 29 / 10 / 15 (dev 29 / 15 / 15, ideal 30 / 15 / 15), so the zones are not pulsing in the same window in the staggered run (window starts 20 s apart); in the in-phase harness all three start in the same second (4503 s: zone 0 renders 20.2 s, zone 2 29.0 s). The carry pulses begin after entry: 3 to 4 pure carry pulses per zone in the first 30 min of hold, 3 per zone in the second 30 min. Integral term at hold entry (zone 0 / 1 / 2): in phase dev 0.057 / 0.057 / 0.078, carry 0.054 / 0.067 / 0.086, ideal 0.022 / 0.069 / 0.090; staggered dev 0.071 / 0.048 / 0.087, carry 0.052 / 0.076 / 0.084, ideal 0.022 / 0.073 / 0.098. The three integrals are within 0.02 of each other in all renderings: the integral is not what separates carry from the others. Temperature rise at the sensor of one synchronous 10 s pulse (all three zones together, from a steady 90 C): zone 0 (bottom) 2.7 C, worst zone (top) 8.4 C; see the table.

**3. Why the 20 minute one-zone plant improves and the bare three-zone plant worsens.** Both plants share the cause: one 10 s pulse is large (9.1 C at the sensor of size_20min_1z, 8.4 C at the top zone of the bare plant). On the 20 minute plant the dev dead zone is the worse error: nothing is rendered until the commanded on-time reaches 10 s, the integral winds up to roughly 0.055, and the first pulse is 10 s or more at a 14.4 to 29.7 C hold swing; the carry spends the on-time earlier as one 10 s pulse and keeps the integral at 0.006, which removes the wind-up (+13.4 to +9.8 C, ripple 29.7 to 15.0 C), but each pulse is still about 9 C, so it falls short of the ideal +1.3 C. On the bare plant the loop is already in a cycle with 12 to 19 s blocks (commands above the minimum), where dev loses nothing; there the carry does not replace a dead zone, it moves 7 to 10 s of owed on-time into a later block, and merges it into a window that fires anyway. The block grows from 17 to 25 s (29 s in phase), the sensor of the small top zone rises 8.4 C per 10 s, and the cycle that was already at its peak ends 5 to 9 C higher. Three zones, coupling and the small thermal mass of a bare thermocouple make that cycle larger than on any plant where one pulse moves the sensor by 1 to 3 C.

Conclusion for the landing decision (measurement, not a decision): on the bare owner-type plant the carry makes the 90 C hold worse than dev by 4.9 C (staggered) to 8.7 C (in phase) and crosses 100 C for 2.2 minutes of reading instead of 0.8; with tubes (the owner's kiln) and on the 20 minute plant it is better or equal. The bare overshoot has two parts: about +10.9 C belongs to the loop with a perfect heater, and the carry adds 4.9 to 6.8 C on top by merging a carried pulse into an already firing block.

### Task 2: rise of the measured temperature from one 10 s full-power pulse

From a steady state (PI on the sensors, 6 h, noise and supply walk off), the state is copied; branch A keeps the settled duties, branch B adds 10 s at full duty on all zones together, or on one zone alone. Rise = largest difference (B minus A) of the reading of the pulsed zone within 1500 s. "all" and "one" give the largest over the zones; "z0" is the bottom zone. Presets are the sim_at_e3q presets with their power as sim_at_e3q scales it (heater power divided by the cold-to-test-temperature ratio) and the owner plants (nominal, no scaling). Rows marked * did not settle at the level (largest remaining error over 1 C; small kilns cannot hold 600 C with the sim_at_e3q power scaling) and are not a steady state.

| preset | zones | 90 C: all / one zone | 600 C: all / one zone | note |
|---|---|---|---|---|
| big_uncoupled | 3 | 3.18 / 3.18 | 2.47 / 2.47 | |
| big_uneven_power70 | 3 | 3.33 / 3.29 | 2.59 / 2.55 | z0 2.32 / 1.58 |
| big_top_loss_x1p5 | 3 | 3.20 / 3.16 | 2.48 / 2.45 | |
| big_dead_time_x2 | 3 | 3.18 / 3.14 | 2.47 / 2.44 | |
| big_underpowered_top | 3 | 3.34 / 3.30 | 2.59 / 2.56 | |
| big_coupling_strong | 3 | 3.18 / 3.06 | 2.47 / 2.37 | |
| big_coupling_vstrong | 3 | 3.18 / 2.58 | 2.47 / 2.01 | |
| asym_unc_power70 | 3 | 3.63 / 3.63 | 2.81 / 2.81 | |
| asym_unc_toploss | 3 | 3.18 / 3.18 | 2.47 / 2.47 | |
| size_20min_1z | 1 | 9.10 / 9.10 | 8.91 / 8.91 | |
| small_tau15 | 1 | 18.3 / 18.3 * | 21.8 / 21.8 * | not settled at 90 C (9 C) or 600 C |
| small_tau15_b20 | 1 | 22.8 / 22.8 * | 22.1 / 22.1 * | not settled |
| small_tau30_b50 | 2 | 12.3 / 11.2 * | 2.60 / 2.39 * | not settled |
| small_tau30_pwr0p7 | 2 | 8.48 / 7.78 | 8.45 / 7.78 * | 600 C not settled (19 C) |
| small_tau30_pwr1p5 | 2 | 18.5 / 17.0 * | 10.4 / 9.62 * | not settled |
| small_tau60_pwr0p7 | 3 | 4.67 / 4.54 | 3.15 / 3.07 | |
| small_tau60_pwr1p5 | 3 | 9.81 / 9.54 * | 10.3 / 10.0 * | 90 C 2.7 C off, 600 C not settled |
| size_90min_3z | 3 | 4.38 / 4.31 | 3.40 / 3.34 | |
| size_3h_3z | 3 | 3.17 / 3.13 | 2.46 / 2.43 | |
| size_3h_3z_b20 | 3 | 1.14 / 1.11 | 0.88 / 0.86 | |
| size_3h_3z_pwr0p7 | 3 | 2.20 / 2.17 | 1.49 / 1.47 | |
| size_6h_3z | 3 | 2.14 / 2.12 | 1.66 / 1.64 | 600 C 0.4 C off |
| hold_0p86 | 3 | 2.09 / 2.07 | 1.38 / 1.36 | |
| hold_1p10 | 3 | 1.65 / 1.63 | 0.92 / 0.91 | |
| hold_1p20 | 3 | 1.56 / 1.54 | 0.81 / 0.80 | |
| hold_1p10_6h | 3 | 1.12 / 1.11 | not valid * | 600 C not reached (65 C off) |
| owner tube 3z | 3 | 1.42 / 1.26 | 2.96 / 2.84 | z0 0.80 / 0.73 and 1.30 / 1.26; peak after 1500 s at 90 C |
| owner bare 3z | 3 | 8.42 / 8.32 | 6.86 / 6.78 | z0 2.73 / 2.70 and 2.22 / 2.20; the top zone is 3 times the bottom zone (smaller element and mass) |
| owner tube 1z | 1 | 1.13 / 1.13 | 2.42 / 2.42 | |
| owner bare 1z | 1 | 6.16 / 6.16 | 4.96 / 4.96 | |

A 29 s pulse on the bare top zone from 90 C gives 21.7 C (reproducing the +22 C of the carry trace), so the pulse rise scales almost linearly with the length. The rise is largest where the sensor is closest to a small element mass: the bare thermocouple plants, size_20min_1z and the small presets (4 to 12 C), smallest on the tube and big plants (1 to 3 C). No preset has a 10 s pulse rise below 0.5 C.

### Task 3: the finish-short row (sim_realexec brtf6slow with thermal mass x1.1, `finshort`)

Both renderings end the same way: reason 4 (guard 4 drift end, finished short, not a fault, no trip recorded, run state DONE), tripping zone = top zone (mask 4). The notice text is the same in both (`profile_executor_relay_io.c:1790`: "zone 2 fell behind the schedule: guard 4 (drift) ended the firing early, finished short, not a fault, no trip latched: <detail>"). Dev reproduces 34525 s inside the same build (`KILN_HACC_NOCARRY=1` clears the carry flag from the harness), carry ends at 32073 s (7.1 percent, 2452 s = 41 min earlier).

| | dev | carry |
|---|---|---|
| end second | 34525 (9.590 h hold end) | 32073 (8.909 h) |
| peak reading bottom / middle / top, C | 1170.8 / 1171.8 / 1165.0 | 1152.3 / 1155.5 / 1146.7 |
| peak sensor node bottom / middle / top, C | 1171.0 / 1172.7 / 1165.1 | 1152.6 / 1155.9 / 1146.9 |
| last setpoint, C | 1194.2 | 1175.8 |
| cone at end of hold (bottom / middle / top) | -0.94 / -1.00 / -1.06 | -1.44 / -1.49 / -1.54 |

Where the two runs differ (10 s trace, `RX_TRACE` columns): the sensor nodes first differ by more than 0.5 C at 90 to 150 s (the first pulses of the cold ramp, +1.7 to +4.9 C), the readings at 240 to 940 s; the difference then stays at 0.5 C or less (about 0.4 C at every half hour up to 16200 s). At 21600 s the middle and top zones differ by 0.6 and 3.7 C (carry ahead), and the arrival wait at the 1100 C dwell is 145 s in the carry run against 213 s in dev (observed, not shown to be the cause). Both runs track the same schedule (setpoint within 7 C of each other throughout, the carry run's 4 C ahead at 27000 s) with all three zones at full duty most of the time, 25 to 37 C behind it. The split is in the top zone at the end: it stops climbing in the carry run (1143.4 C at 30600 s, 1143.9 C at 32070 s) while the setpoint is raised to 1175.8 C (lag 32 C, guard 4 ends the firing at 32073 s), whereas in dev the top zone is at 1151.0 C at 31800 s (carry 1140.7 C) and keeps climbing to 1160 C; its lag reaches the same limit (34 C) 2452 s later. I did not isolate which carried pulse or window causes the top zone's plateau; the traces show only that the two runs diverge in the last hours of a saturated climb, not early.

In cone terms the firing under carry ends WORSE: 0.5 cone further under the plan in all three zones (-1.44 / -1.49 / -1.54 against -0.94 / -1.00 / -1.06), peak 18 to 19 C lower, 41 minutes shorter. Both are finished-short ends of a firing the kiln could not complete; the carry makes the same kind of end earlier.

### Not measured

Optional R2 (a variant that follows from the traces) was not measured; round 4b ran out of budget after tasks 1 to 3. Candidate that follows from the traces: do not merge a carried pulse into a window whose base on-time already reaches the minimum (carry only into windows that would otherwise render nothing, or spread the merged pulse across the next windows), and a stagger-aware variant. Both would have to be measured on the bare 90 C row, size_20min_1z, the tube plants and the sim_at_e3q verdict line.

## Round 4c: remedy R2 (no merge)

Measurement only. Nothing re-pinned, no production code changed, nothing adopted. R2 is a scratch patch on `heater_output.c` (`docs/sim/data/lowduty/r2_scratch_not_adopted.patch.txt`, switch `KILN_HACC_R2=1`, read with `getenv` in the host builds; production file back to HEAD): a carried pulse is only delivered as one standalone minimum-length pulse (10 s) in a window whose own command is below the minimum; the window's own on-time is carried in (own + carry >= 10 s renders exactly 10 s and the rest stays carried, capped at one minimum pulse); a window whose own command is at or above the minimum renders exactly its own command (dev rendering, near-1 rule included) and the carry is CLEARED. R2k (`KILN_HACC_R2K=1` on top) is identical but the carry is KEPT across such a window. Test-only additions kept in the tree: `owner bare 1z` as a fifth plant in `sim_hout_acc_gains.c`, and `KILN_HACC_WTRACE=<csv>` / `KILN_HACC_WTRACE_T0=<s>` in `sim_realexec.c` (one row per zone per window start: setpoint, reading, sensor node, commanded duty, rendered on-time, carry, ramp lock, lead back-off, lag, ride-through). Data and the small analysis scripts: `docs/sim/data/lowduty/r4c/` (hold traces trimmed to 10 s rows from 30 min before to 60 min after hold entry, `finshort_*_60s.csv` from 18000 s, `finshort_*_windows.csv` per window from 18000 s, log lines of every row; the `an_*.py` scripts read scratch paths and are kept as the record of the method).

### 1. The 90 C hold rows (staggered, ORACLE gains, same definitions as round 4b)

peak = highest reading; entry = highest reading in the first 20 min of hold minus 90 C; min > 100 = minutes with the measured reading above 100 C (worst zone), in brackets the element node; ripple = peak to peak of the reading from 30 to 60 min of hold (worst zone). The dev, carry and ideal rows reproduce round 4b to the digit.

| row | rendering | peak C | entry overshoot C | min above 100 C, measured (element) | ripple C |
|---|---|---|---|---|---|
| owner bare 3z | dev | 102.8 | +12.77 | 0.8 (3.1) | 10.8 |
| | carry | 107.7 | +17.68 | 2.2 (4.9) | 13.3 |
| | **R2** | 102.8 | +12.77 | 0.7 (2.9) | 9.3 |
| | R2k | 102.8 | +12.80 | 0.8 (2.9) | 9.3 |
| | ideal | 101.3 | +10.88 | 0.4 (0.8) | 4.5 |
| owner tube 3z | dev | 91.9 | +1.65 | 0.0 (4.5) | 3.6 |
| | carry | 91.4 | +1.43 | 0.0 (4.5) | 2.1 |
| | **R2** | 91.3 | +1.34 | 0.0 (4.3) | 1.8 |
| | R2k | 91.7 | +1.73 | 0.0 (5.2) | 2.1 |
| | ideal | 91.9 | +1.87 | 0.0 (5.8) | 0.7 |
| size_20min_1z | dev | 104.7 | +13.44 | 12.0 (13.0) | 29.7 |
| | carry | 99.8 | +9.84 | 0.0 (4.8) | 15.0 |
| | **R2** | 96.7 | +4.82 | 0.0 (3.9) | 14.5 |
| | R2k | 96.7 | +4.82 | 0.0 (3.9) | 14.5 |
| | ideal | 91.3 | +1.32 | 0.0 (1.9) | 1.8 |
| owner bare 1z | dev | 98.8 | +8.76 | 0.0 (1.7) | 7.9 |
| | carry | 103.6 | +13.61 | 0.5 (2.9) | 9.2 |
| | **R2** | 98.8 | +8.76 | 0.0 (1.2) | 6.8 |
| | R2k | 98.8 | +8.76 | 0.0 (1.2) | 6.8 |
| | ideal | 96.2 | +6.22 | 0.0 (0.7) | 2.9 |

On the bare rows R2 equals dev in peak and entry overshoot (the merge into a window at its peak is gone: the 7.7 s of carry that landed in the 17.2 s window no longer renders), and the ripple is 1.5 C (3z) and 1.1 C (1z) smaller than dev. On size_20min_1z R2 is 3.1 C lower than carry (the cause of the 5 C difference in the entry overshoot between carry and R2 on this row was not traced). R2k gives the same numbers as R2 on three of four rows: the kept carry is almost never delivered, because a carry can only be delivered in a window with a sub-minimum command, and once it is above the minimum it stays above; R2k differs on the tube row only (+0.4 C against R2 in the entry overshoot).

### 2. sim_at_e3q (dev 4441/4441)

| rendering | verdict | FAIL lines (name, value, bound) |
|---|---|---|
| carry (round 4a) | FAIL 4431/4441 | 10 lines, listed in round 4a |
| **R2** | **FAIL 4429/4442** | 13 lines, below |
| R2k | FAIL 4427/4440 | 13 lines, `r4c/e3q_r2k_fail_lines.txt` |

R2, every FAIL line (full text in `r4c/e3q_r2_fail_lines.txt`):
- size_20min_1z over_excess 0.5146 (gate 0.5000, not a listed shift)
- size_20min_1z e3y_under_worst 0.5896 (gate 0.5000, not listed)
- size_20min_1z e3y_settle_excess 6116 (known shift, bound 3877.2)
- size_20min_1z e3y_mean_lo 0.5896 (gate 0.5000, not listed)
- size_20min_1z e3y_mean_lo_abs 1.5896 (known shift, bound 1.4081)
- size_20min_1z e3y_p2p_excess 2.2861 (gate 1.5000, not listed)
- small_tau30_pwr0p7 e3y_over_worst 5.5201 (known shift, bound 5.5129)
- small_tau60_pwr0p7 e3y_over_worst 0.5375 (gate 0.5000, not listed)
- size_90min_3z e3y_over_worst 0.8118 (known shift, bound 0.8090)
- k_shift hits to remove (resolved-but-listed): small_tau30_pwr0p7 e3y_under_worst, small_tau30_pwr0p7 e3y_mean_lo, small_tau30_pwr0p7 e3y_rms_excess, small_tau60_pwr0p7@fitfail e3y_mean_lo_abs

Against dev (all pass) every one of these is new. Against carry R2 trades some failures for others: size_20min_1z over_excess, e3y_under_worst, e3y_mean_lo, e3y_mean_lo_abs and small_tau60_pwr0p7 e3y_over_worst are new compared with carry, and small_tau60_pwr1p5@fitfail e3y_over_worst and small_tau60_pwr0p7 e3y_settle_excess (carry) are gone.

### 3. sim_tube_study (dev: 328 checks, 1 failed)

| | dev | carry | R2 |
|---|---|---|---|
| harness checks, failed | 328, 1 | 328, 6 | 305, 4 |
| guard 3 false trips | 0 | 0 | 0 |
| K4 open 600 C trip delay (want 557 s) | 557 | 444 | 455 |
| noisy-frozen 1150 C pin (want 701 s) | 701 | 706 | 733 |
| dead element 600 C pin (want 573) | 575 | 575 | 596 |
| dead element 1200 C hold pin (want 631) | 632 | 640 | 545 |
| half power 1200 C hold pin (want 631) | 632 | 640 | 185 |

R2 fails four floor pins (K4 open, noisy frozen, dead element 1200 C hold, half power 1200 C hold; `r4c/tube_study_r2_pins.txt`); the half power row trips after 185 s instead of 631 s. The R2 run printed 305 checks: the sections "owner_real rehearsal" and "start estimate against the actual run" are absent from its output (not examined why). There are no false trips of guard 3 in any of the three runs; the false-trip lines of the long firings are guards 1 and 2 as in dev.

### 4. sim_realexec (full run; the pins are dev's seconds)

| row | dev | carry | R2 | R2k |
|---|---|---|---|---|
| finshort end second | 34525 | 32073 | 38648 | 35073 |
| finshort ends how | guard 4 drift end, finished short | same | no drift end, schedule finishes (hold end 10.736 h) | same as dev |
| finshort peak reading bottom / mid / top C | 1170.8 / 1171.8 / 1165.0 | 1152.3 / 1155.5 / 1146.7 | 1183.2 / 1185.2 / 1183.1 | 1172.2 / 1174.7 / 1167.1 |
| finshort cone at end bottom / mid / top | -0.94 / -1.00 / -1.06 | -1.44 / -1.49 / -1.54 | -0.40 / -0.47 / -0.39 | -0.86 / -0.88 / -0.91 |
| g4follow fault second (pin 33861) | 33861 | 35252 | 33839 | 33839 |
| brtf6slow (not finshort) end second, hold end h | 36153, 10.043 | 36146, 10.041 | 37951, 10.542 | 37951, 10.542 |
| g4follow weak element end (pin 30637) | 30637 | 30150 | 30614 | 30614 |
| g4follow veto fault (pin 26021) | 26021 | 26043 | 26025 | 26028 |
| g4follow small element veto (pin 42832) | 42832 | 42594 | finishes at 36073, no guard 4 fault | same as R2 |

R2 changes the finish-short row the other way: the firing is not ended by guard 4 at all and completes at 38648 s (+12 percent) with the cone 0.5 to 0.6 closer to the plan than dev. R2k ends at 35073 s (+1.6 percent), cone 0.08 to 0.15 closer. Neither is within 1 percent and 0.05 cone of dev. The non-finshort brtf6slow row also moves under both R2 variants (hold end 10.542 h against 10.043 h, cone -0.34 / -0.45 / -0.33 against -0.40 / -0.47 / -0.37), and the g4follow small element veto row changes outcome (the firing finishes instead of faulting).

### 5. sim_at_m1 and sim_witness under R2

sim_at_m1: 5390/5390 checks passed. sim_witness: 304 checks, 0 failed, 1 known MISS reported, 0 resolved-but-listed (`r4c/m1_r2_lines.txt`, `r4c/witness_r2_lines.txt`; the dev witness line was not re-run in this round).

### Trace: why the finish-short row ends worse under carry

Per-window traces of all three zones from 18000 s to the end (`finshort_*_windows.csv`: setpoint, reading, commanded duty, rendered on-time, carry, ramp lock, lead back-off, lag) and the 10 s trace (`finshort_*_60s.csv`):

1. The carry is almost never in play in the last hours. A rendered on-time that differs from the window's own command by more than 0.1 s appears in four windows of the carry run after 18000 s: zone 1 at 24100 s (+2.2 s into a 12.5 s window, back-off -26 C) and 24760 s (+6.0 s into a 21.1 s window), and at the very end zone 1 at 31960 s (+3.3 s) and zone 0 at 32041 s (+2.5 s). The top zone (zone 2, the one guard 4 ends the firing on) never receives a carried pulse after 18000 s; the net extra on-time is 2.5 s (zone 0), 11.5 s (zone 1), 0 s (zone 2) over 14 hours. Only 8 windows have a non-zero carry at all (zone 0: 2, zone 1: 6, zone 2: 0), six of them while the zone is backed off with a commanded duty of 0.002 to 0.10 (lead back-off -18 to -29 C), the other two are zone 1 windows at duty 1.0 (24700 s, 31900 s) that still carry 6.0 s and 3.3 s over. The carry is therefore not what keeps heat from the top zone.
2. So the first difference is not a carried pulse: the two runs are different trajectories from the cold ramp (round 4b: sensors differ by 1.7 to 4.9 C at 90 to 150 s), and in the late phase both are the same limit cycle. All three zones climb at about the same rate, 25 to 38 C behind the setpoint, with the ramp lock switching on and off every 80 to 190 s (dev 20490 s, carry 20480 s: the first lock switch is within 10 s in both) and the lead back-off passing from one zone to another: a zone that gets ahead of the slowest has its target lowered by 6 to 33 C for a few windows (duty 0 to 0.5), its reading drops 15 to 25 C, then it comes back. Windows with back-off: dev zone 0 / 1 / 2 in 26000 to 30000 s 27 / 35 / 47 percent, carry 15 / 58 / 15 percent; in 30000 to 32000 s dev 0 / 20 / 26, carry 3 / 47 / 31.
3. What differs first and decides the end: the setpoint runs ahead and the last back-off falls on the top zone. The setpoints differ by more than 2 C from 23530 s (dev 1119.7, carry 1117.4 C; 24100 s is the first carried delivery, so this is before any merged pulse), and from 29400 s the carry setpoint is 7 C ahead (1162.3 against 1155.0 C) while the zones' readings are the same (1136 / 1133 / 1126 against 1126 / 1125 / 1123 C within 10 C, carry ahead): the mean lag of the laggard zone in 26000 to 30000 s is 38.6 C against 39.4 C but in 30000 to 32000 s 37.8 against 32.9 C. At 31200 s the top zone enters a back-off episode (-29 C at 31200 s, -20 at 31380 s, -11 at 31560 s, duty 0.47 to 0.68 over the three minutes, reading 1140 -> 1121 C, lag 53 to 54 C) while the setpoint is at its cap of 1175.8 C and stays there; guard 4 ends the firing at 32073 s with the top zone 32 C behind (the guard's own progress window was not traced). In dev the top zone had the same kind of episode at 30300 to 30660 s (back-off -22 to -4 C, reading 1132 -> 1119 C, lag 46 C), but the setpoint was 1165.6 C and rising slowly, and the top zone was climbing again two windows later; its next episode is on zone 1 (30840 s), and the guard 4 limit is reached 2452 s later. The earlier statement of round 4b that the top zone "stalls at 1144 C while at full duty" is not what the windows show: from 30600 s the carry run's top zone averages duty 0.84 to 1.00 and reading 1139 to 1145 C, with back-off episodes in between, as the dev run does at 1128 to 1146 C.
4. What the same row does under R2 and R2k: with R2 no window after 18000 s renders anything but its own command (0 deliveries, 131 windows differ from the own rule by under 0.1 s only from float rounding), yet the run still differs from dev from the cold ramp (its renderings differ from dev only before 18000 s) and ends at 38648 s with the cone -0.40; R2k has one delivery after 18000 s (zone 0 at 26521 s, own 2.6 s rendered 10.0 s with 2.2 s kept) and ends at 35073 s. A change in the render of 14 s of on-time out of 14 hours moves the end second by -7.1 percent (carry), +12 percent (R2) and +1.6 percent (R2k).

Conclusion on the finish-short row: it is a threshold row. The end is decided by whether a lead back-off episode falls on the top zone while the plan is at its cap and the lag is above the guard limit; the carry does not remove heat from the top zone (it adds none to it either), it only shifts the phase of the back-off rotation, so the row ends at a different second under any change of the rendering of sub-minimum windows (R2 ends it 12 percent later, R2k 1.6 percent later, carry 7.1 percent earlier). The pin of 34525 s is a property of the dev trajectory and cannot be met by a change in the render that is neutral in heat. The cone numbers are not neutral: R2 delivers the cone to -0.4 (0.5 to 0.7 cone better than dev), carry is 0.5 worse.

### Does R2 meet the criteria?

- bare rows not worse than dev by more than 0.5 C: yes (owner bare 3z: peak +0.0, entry +0.00, ripple -1.5; owner bare 1z: +0.0 / +0.00 / -1.1; owner tube 3z better by 0.6 C peak).
- size_20min_1z not worse than carry by more than 0.5 C: yes, 3.1 C better (96.7 against 99.8 C).
- finshort end within 1 percent of dev and cone within 0.05: no (+12 percent, cone 0.55 to 0.67 closer; R2k +1.6 percent, 0.08 to 0.15).
- no new e3q or tube-study failure against dev: no (e3q 13 FAIL lines against none; tube study four failed floor pins, two sections absent).

So R2 fixes the bare-row harm of the carry and keeps the 20 minute plant gain, but it moves the weak-kiln rows (finish-short, brtf6slow, g4follow small element veto) and the autotune e3q and tube-study pins more than the carry does. Not measured: R2k on the tube study, sim_at_m1 and sim_witness (R2k e3q only); a stagger-aware variant.
