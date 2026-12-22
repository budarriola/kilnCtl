# Guard 1 false trips of a healthy slow kiln (G1SLOW, 2026-12-22)

Two recorded rows (KNOWN_ISSUES: "Guard 1 false trip of a healthy slow kiln that guard 4 used to hide" and WT-WEAKTOP-G1; ROADMAP row of the same name) said that guard 1
("heating but rose only X C in N min") aborts a healthy slow kiln. Reproduced on the real-executor harness at dev tip 565cd07f6, explained, and fixed by one narrow
guard 1 relief ("g1ct"). All numbers are `sim_realexec` (docs/sim/REALEXEC_HARNESS.md), RX_MAX_RAMP=1000, owner_real plant, CT and Pico model in the loop.
Data and scripts: `docs/sim/data/g1slow_*` (plant files `g1slow_plants/`, runners `g1slow_grid.sh`, `g1slow_matrix.sh`, `g1slow_faults.sh`).

## Result in one table
| | today (dev tip) | g1ct |
|---|---|---|
| brtf6slow gain grid (kp 0.02/0.025/0.03 x Ti 600/900/1200), guard 1 false trips | 7 of 9 | 0 of 9 |
| 48-row matrix (6 plants x 8 profiles), runs ended by guard 1 | 2 (C10RPL slow x1, x1.5) | 0 |
| 48-row matrix, rows faulted or outside +/-0.35 cone (tail frame) | 12 | 10 (the same 10 that were outside before) |
| built-in C10RPL slow x1.5 (free cool) | guard 1 at 34.306 h | finishes, tail cones +0.21 / +0.20 / -0.20 |
| fault rows (dead element, K4 open, frozen TC, detached TC, welded relay), detection time | table below | identical to the second |
| self-check pin brtf6slow | finish 10.043 h | finish 10.043 h (unchanged, pinned gains) |

## 1. Rows reproduced (dev tip 565cd07f6)
**brtf6slow gain grid** (`RX_ROW=brtf6slow RX_KP RX_TI_S`, `g1slow_grid_base.csv`): 7 of 9 cells end in a guard 1 run fault (the record says 6 of 9; at this tip
kp 0.02 / Ti 600 also trips, at 10.306 h with "rose only 1.04C in 10.0min", 5 minutes before the end of the hold). The other six: kp 0.025 and 0.03, all Ti, at 5.60 to 5.93 h,
rose only -2.1 to -3.7 C, zone 2 (zones 0 and 1 carry the abort copy). Cones at the trip -3.1 to -4.8.

**WT-WEAKTOP-G1** (`g1slow_matrix_base.csv`): the C10COOL60 and C10COOL150 slow rows (x1 and x1.5) no longer trip at this tip (19.347 / 18.962 h and 20.996 / 20.471 h, no trip;
the weak-zone work landed since the record's tree 5113a8647). The C10RPL rows still do: user C10RPL (150 C/h programmed cool, profile 13) slow x1 at 33.273 h (0.52 C in 15 min,
need 2.25) and x1.5 at 34.306 h (0.44 C in 15 min); built-in C10RPL (free cool, profile 23) slow x1.5 at 34.306 h (0.44 C), slow x1 finishes. The record's 31.0 and 31.6 h are
the earlier tree; the mechanism is the same.

## 2. Root causes
**brtf6 cells: the reading ripples, the 10 minute window samples the ripple, the zone is not failing.** Zone 2 of the slow plant at kp 0.025 / Ti 900, 18000 to 21000 s
(`RX_G1DBG`, one line per minute): the mean reading per 10 minutes climbs 1038.8, 1054.0, 1056.9, 1064.1, 1071.4 C, that is 0.3 to 0.7 C/min against the 0.15 C/min floor
(1.5 C per 10 min); the mean duty is 0.78 to 0.92 (never commanded off or low-and-stopped: the PID output follows error x kp, 0.68 to 1.00). But the reading swings 15 to 20 C
peak to peak inside each 10 minutes: the sensor node is 15 to 20 s fast at this temperature, the relay is time-proportioned on a 60 s window, and at kp 0.025 the loop
limit-cycles (reading falls 15 C when the relay is off for the 19 s of a 0.68 duty minute, error rises, duty goes to 1.0, reading rises). Guard 1 compares two single samples
10 minutes apart; a window that starts on a crest and ends in a trough reads -2.8 C (the guard also takes the smaller of raw and lead-compensated delta). Average duty is
within a few hundredths of the 0.85 judging gate, so the window is judged. So: not commanded off, not a real fall; a healthy zone climbing at 3 to 4 times the floor,
read through a ripple larger than the bar.

**C10RPL rows: a weak top zone parked 9 to 10 C under the lowered setpoint at full duty.** Zone 2 sits at 1264 C (setpoint 1273.4 after the heating end, duty 1.00, rising 0.03 C/min)
in the 30 minute hold of segment 4 for 25 minutes; guard 1 then reads 0.52 C against 2.25 C. The zone is stalled, weak-released and its peers are within 35 C, but the owner's
finish-short latch (EA-11, `arrival_gate_tick`) is only evaluated in HEATING segments (segment 4 is the 1300 to 1280 falling segment with a dwell), so nothing marks the zone and
guard 1 trips. The element is alive (CT 14 A).

## 3. Candidates measured (all on the same rows)
Study selector `G1SLOW_MODE` (temporary, patch kept as `g1slow_study_modes.patch`), same exe, one switch per candidate.
| candidate | rule | grid false trips | matrix: guard 1 runs | matrix rows faulted or outside +/-0.35 | verdict |
|---|---|---|---|---|---|
| C0 | today | 7 | 2 | 12 | |
| C1 (built) | relief when the zone's own CT read >= 1.5 A for >= half of the window's duty seconds AND a valid comparable peer is within 35 C | 0 | 0 | 10 | clears all rows |
| C2 | C1 without the peer condition | 0 | 0 | 10 | same rows, but loses guard 1 on a detached TC at 1000 C (509 s -> guard 4 at 618 s) |
| C3 | judge only when the window-average duty is >= 0.95 and the setpoint is not falling | 2 | 2 | 12 | clears 5 of 7 cells (the ripple lowers the average duty), not C10RPL |
| C4 | trip only if the window's best reading is also below start + bar | 4 | 2 | 12 | clears 3 cells, not C10RPL, and makes the guard blind to a falling reading that touched the start value |
| C5 | bar scaled by half the zone's own full-power rate (`full_power_rate_c_per_min`) | 7 | 2 | 12 | no effect: no model on the fixed-gain cells (rate 0), and not enough on C10RPL (not examined further); also trusts a model that an aged kiln has outgrown |
Fault rows were run for C0, C1, C2 only (C3 to C5 do not clear the rows, so their fault timing was not measured).

Why C1: only the current sensor separates "element alive but the kiln is weak" from "element dead" (a dead element, an open relay and K4 open read no current: unchanged), and
the peer condition keeps the cases the current cannot judge (a thermocouple that no longer sees the heat while the element runs) on today's rule. It uses the zone's own CT against
the ABSOLUTE 1.5 A floor (`ct_g4_threshold_a`, the executor passes `GUARD3_CT_MIN_ABS_A`): no stored normal current, no ratio, no Pico i_present. A zone with no usable CT
(none installed, shared, uncalibrated, link stale) keeps today's guard 1 exactly: checked with RX_NOCT=1, kp 0.025 / 0.03 grid cells and the C10RPL row trip as before.

## 4. Fault rows (`g1slow_faults_*.csv`; profile 15 h10 cone 6, plan peak 1212.8 C, fault on zone 2 injected when its true node reaches 600 or 1000 C, 22000 CT total)
Detection delay after the injection and the guard that ended the run (g1 heating failed, g3 runaway/weld, g4 drift, g8 frozen sensor). Columns: today, g1ct (C1), C2.
| plant fault | at C | today | g1ct | C2 (no peer) |
|---|---|---|---|---|
| v0 dead | 600 | 861 s g4 | 861 s g4 | 861 s g4 |
| v0 dead | 1000 | 707 s g4 | 707 s g4 | 707 s g4 |
| v0 k4 | 600 | 842 s g4 | 842 s g4 | 842 s g4 |
| v0 k4 | 1000 | 704 s g4 | 704 s g4 | 704 s g4 |
| v0 frozen | 600 | 599 s g8 | 599 s g8 | 599 s g8 |
| v0 frozen | 1000 | 601 s g8 | 601 s g8 | 601 s g8 |
| v0 detached | 600 | 633 s g4 | 633 s g4 | 633 s g4 |
| v0 detached | 1000 | 619 s g4 | 619 s g4 | 619 s g4 |
| v0 weld | 600 | 175 s g3 | 175 s g3 | 175 s g3 |
| v0 weld | 1000 | 634 s g3 | 634 s g3 | 634 s g3 |
| v0 weak | 600 | 34218 s g1 | 35587 s g4 | 35587 s g4 |
| v0 weak | 1000 | 861 s g1 | 34203 s g4 | 34203 s g4 |
| v0 tcstep | 600 | no fault | no fault | no fault |
| v0 tcstep | 1000 | no fault | no fault | no fault |
| v2 dead | 600 | 899 s g4 | 899 s g4 | 899 s g4 |
| v2 dead | 1000 | 509 s g1 | 509 s g1 | 509 s g1 |
| v2 k4 | 600 | 856 s g1 | 856 s g1 | 856 s g1 |
| v2 k4 | 1000 | 509 s g1 | 509 s g1 | 509 s g1 |
| v2 frozen | 600 | 601 s g8 | 601 s g8 | 601 s g8 |
| v2 frozen | 1000 | 600 s g8 | 600 s g8 | 600 s g8 |
| v2 detached | 600 | 633 s g4 | 633 s g4 | 633 s g4 |
| v2 detached | 1000 | 509 s g1 | 509 s g1 | 618 s g4 |
| v2 weld | 600 | 225 s g3 | 225 s g3 | 225 s g3 |
| v2 weld | 1000 | 4455 s g3 | 4455 s g3 | 4455 s g3 |
| v2 weak | 600 | 23437 s g1 | 34237 s g1 | 34858 s g4 |
| v2 weak | 1000 | 509 s g1 | 1158 s g4 | 1158 s g4 |
| v2 tcstep | 600 | no fault | no fault | no fault |
| v2 tcstep | 1000 | no fault | no fault | no fault |
v0 is the nominal plant, v2 the slow one. Relay open has the same plant and CT signature as a dead element (no heat, no current) and is the dead row; K4 open is all three elements dead.
`tcstep` (-200 C step) is ridden through today and stays so. Nothing changes except the weak element row (half the delivered power, `RX_FAULT=weak`): today guard 1 aborts at
861 s (v0 at 1000 C) and 509 s (v2 at 1000 C); with g1ct the firing continues and guard 4 ends it at 34203 s / 1158 s (v0 / v2 at 1000 C; at 600 C: 34218 s guard 1 -> 35587 s guard 4,
23437 s -> 34237 s guard 1). A half-power element is the owner's finish-short case, which g1ct only half delivers (guard 1 is quiet, guard 4 still ends the firing). Dead element
(861, 707, 899, 509 s), K4, frozen (about 600 s), detached and weld times are identical to the second.

## 5. What was built (`thermal_guard.c/.h`, commit on this branch)
- `thermal_guard_state_t.progress_window_ct_s` (one float, the existing per-zone state in PSRAM `s_exec`): seconds of the guard 1 window with `ct_evidence` (calibrated, unshared, fresh
  CT) and `ct_current_a >=` the absolute threshold. Reset with the window, at the slide, in `thermal_guard_reset`.
- `g1ct_tick` and `g1ct_relief`: leaf functions (the second only called where the trip is decided, on the path that otherwise calls `trip()`/snprintf). Relief when
  `progress_window_ct_s >= 0.5 x progress_window_duty_s` (half of the window's rail-normalised duty seconds carried current; an element that died inside the window fails this) and
  another valid, non-on/off peer reads within 35 C. Guard 1 only; guard 2, 3, 4, 7, 8 and the Pico are untouched. The relief suppresses one window's trip, never clears a latch (as the 0.6 duty / 0.2 C/min relief).
- No executor change: `ct_evidence`, `ct_current_a`, `ct_g4_threshold_a` and the peer arrays are already filled by `guard3_fill_input` and the guard input literal. No new locals on the executor path,
  no initialised data (two `#define`s), `thermal_guard_state_t` +4 B in PSRAM. The 3440/3440 stack budget and the 24866/25000 `.dram0.data` figure were NOT remeasured (no target build here).
- Host tests: `test_g1ct` in `test_thermal_guard.c` (14 checks: alive and corroborated no trip; no CT, no current, 1.4 A, died mid-window, single zone, peers 35.1 C away, invalid peer, on/off peer,
  below the rail all behave as stated; 1.5 A and a peer exactly 35 C away count). Negative tests (tools/negtest.ps1, build_host_tests -Only test_thermal_guard, 8 mutations, all CAUGHT): drop the relief call, peer span 1000 C, on fraction 0, any current counts, no ct_evidence needed, self counts as peer, invalid peer counts, on/off peer counts.
- `sim_realexec.c`: `RX_FAULT=frozen|weld|detached|k4|weak` (`RX_FAULT_FRAC`) and `RX_G1DBG=<t0,t1>` / `RX_G1SEC=<zone>` per-minute and per-second study printouts. Default behaviour and the four self-check pins are unchanged.

## 6. Residual risk, stated plainly
- A zone whose CT is absent or unusable keeps the false trip (no change by design).
- With current flowing, a zone whose thermocouple has gone wrong but still sits within 35 C of a peer gets no guard 1 trip while the element runs. Frozen (the frozen-sensor guard, trip 8 in the harness names, about 600 s), detached
  (guard 4, 633 / 619 s; guard 1 509 s at 1000 C on v2) and welded rows are caught at the same times; a thermocouple that reads low but alive within 35 C of a peer is guard 4's job (drift period) and the Pico's.
- A half-power element still ends in a guard 4 trip (see section 4); making that a finish-short is a separate change.
- The ripple itself (reading swings 15 to 20 C inside 10 minutes at kp 0.025 on the slow plant) is a tuning property of those gains, not changed here.
- Executor stack and DRAM budgets unmeasured on target. Only the sim and host tests were run.
- Matrix cones: 10 of 48 rows outside +/-0.35 before and after (C6DHSC x4 plants over by 0.33 to 0.60, slow C10COOL60 / 150 top zone -0.53 to -0.62, slow C6IRED x1.5 top -0.48): unrelated to guard 1, listed in `g1slow_matrix_final.csv`.

## 7. Rerun
`build_host_tests.ps1 -OutDir <dir> -Only sim_realexec`, then `bash docs/sim/data/g1slow_grid.sh <exe> out.csv`, `g1slow_matrix.sh <exe> out.csv`, `g1slow_faults.sh <exe> out.csv`
(each takes a few minutes; `RX_NOCT=1` as a trailing argument of the grid script gives the no-current-sensor rows). Profile numbers in the plant files: 11 C10COOL60, 12 C10COOL150,
13 C10RPL (150 C/h cool), 15 h10 cone 6, 18 C6DHSC, 19 C5DHSC, 20 QICA, 21 C6IRED, 22 FSCG1, 23 built-in C10RPL (free cool); 18 to 22 come from
`KILN_REH_BUILTIN=C6DHSC,C5DHSC,QICA,C6IRED,FSCG1 KILN_REH_RXONLY=1 KILN_TUBE_PART=rehearse`. The candidate
selector patch is `g1slow_study_modes.patch` (applies to the commit before this change).

## 8. Second round: fixing the measurement (averaged endpoints), 2026-12-22
Candidate C6: guard 1's rise is the mean of the last N..2N s of the window minus the mean of the first N s (running sums in the guard state, bar unchanged). C7 = C6 + g1ct. C8 = C6 +
g1ct only when the window-average duty is >= 0.95. N = 60 s (one heater window) and 120 s. Same exe, selector patch `g1slow_study_modes_c6c8.patch`; data `g1slow_*_c6n60 ... c8n120.csv`
(`grid`, `gridnoct` = RX_NOCT=1, `faults`, `matrix`).
| candidate | grid false trips (of 9) | grid, no current sensor | matrix guard 1 runs | matrix rows faulted or outside +/-0.35 | C10RPL slow x1 / x1.5 | half-power element v0 / v2 at 1000 C |
|---|---|---|---|---|---|---|
| C0 today | 7 | 7 | 2 | 12 | guard 1 33.273 / 34.306 h | g1 861 s / g1 509 s |
| C1 g1ct (built) | 0 | 7 | 0 | 10 | finish | g4 34203 s / g4 1158 s |
| C6 N=60 | 6 | 6 | 2 | 13 | guard 1 | g1 861 s / g1 509 s |
| C6 N=120 | 5 | 5 | 2 | 12 | guard 1 | g1 861 s / g1 509 s |
| C7 N=60 | 0 | 6 | 0 | 11 | finish | as C1 |
| C7 N=120 | 0 | 5 | 0 | 10 | finish | as C1 |
| C8 N=60 | 5 | 6 | 0 | 11 | finish | as C1 |
| C8 N=120 | 5 | 5 | 0 | 10 | finish | as C1 |
Dead element, K4 open, frozen thermocouple and detached thermocouple at 1000 C (slow plant, guard 1 at 509 s) have the same detection times in every candidate as today and as C1 (the faults csv files).
Findings: averaging the endpoints alone clears only 1 to 2 of the 7 cells and none of the C10RPL rows: the ripple is a limit cycle with a period of minutes, so a 60 to 120 s mean at each
end does not remove it, and the parked C10RPL zone is a real near-stall (0.03 C/min), not aliasing. It keeps the half-power element on guard 1 (861 / 509 s), at the price of leaving the false trips.
C8 clears the parked rows (the brtf6 cells run at 0.78 to 0.92 duty, below its 0.95 gate) but not the grid, and sends the half-power element to guard 4 exactly like C1. C7 only adds the
averaging cost (more state) to C1 for a 1 to 2 cell gain with no current sensor. Recommendation: keep C1 (g1ct) unchanged. Where no current sensor exists the false trip remains in all candidates (5 to 6 of 9 with averaging, 7 of 9 without).
