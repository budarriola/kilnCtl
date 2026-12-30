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
| C1 (built; narrowed by gates G-T, G-F, G-P in section 9) | relief when the zone's own CT read >= 1.5 A for >= half of the window's duty seconds AND a valid comparable peer is within 35 C | 0 | 0 | 10 | clears all rows |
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
- With current flowing, a zone whose thermocouple has gone wrong but still sits within 35 C of a peer gets no guard 1 trip while the element runs and the gates (section 9) hold. **Guard 4's drift period and the Pico do NOT cover a low reading within 35 C**
  (earlier text said so; wrong): guard 4 only acts outside its 30 C drift band, and the Pico's guards are absolute limits. Inside the drift band nothing on this zone trips; the bound is the peer condition (a peer within 35 C),
  the gates (reading at least 600 C, not falling, no over-fired peer) and the coupling into the peers (an over-firing zone heats its neighbours, which G-P reads). Measured worst cases (section 9): a reading stuck 10 C under setpoint with noise ends no firing
  in any variant, dev included (up to +95 C true over plan on the nominal plant); a reading sliding 1 C/min under truth on a ramp ends in guard 4 1.4 to 2.1 ks later and 19 to 31 C hotter than dev (worst +171 C true over plan); the pulled-at-start class is closed (identical to dev).
  Frozen (guard 8 in the harness names, about 600 s), detached (guard 4, 633 / 619 s; guard 1 509 s at 1000 C on v2) and welded rows are caught at the same times.
- Units: the window's CT seconds are wall seconds, the duty seconds are rail-normalised (duty / rail x dt). A zone whose duty rail is below 0.5 can never reach half and gets no relief (it fails safe, keeps today's guard 1).
- Zones without a current sensor keep the false trip (5 to 7 of 9 grid cells in every no-CT variant measured). Follow-up: a slope-based guard 1 that needs no current sensor (the window slope is now computed for G-F).
- A half-power element: the run continues with the relief and still ends in a guard 4 FAULT (not "finishes short"; 34203 s v0, 1158 s v2 at 1000 C; with the slope gate the v2 element at 1000 C falls back to guard 1 at 509 s); making that a finish-short is a separate change.
- The ripple itself (reading swings 15 to 20 C inside 10 minutes at kp 0.025 on the slow plant) is a tuning property of those gains, not changed here.
- Executor stack and DRAM budgets (round 3): measured on a target build, see section 9.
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

## 9. Third round: narrowing the relief (gates G-T, G-F, G-P), 2026-12-22
An Opus review found the code correct but the relief opens a fault class: with current flowing and a peer within 35 C, a low reading gets no guard 1 trip. Measured on the
real-executor harness (new rows below, `g1slow_faults2.sh`, data `g1slow_r3_*.csv`; harness study switch `G1SLOW_GATES`, patch `g1slow_study_gates.patch`, applies to the commit
that built g1ct). Variants: dev = today (no relief), built = g1ct as first built, T / F / P = one gate each on top of built, all = T + F + P (what is kept).
Gates (all must hold on top of conditions (a) own CT and (b) a peer within 35 C): **G-T** this zone's reading is at least 600 C; **G-F** the least-squares slope of the guard 1
window's reading is at least -0.5 C/min (running sums, `g1s_*`, five floats per zone in the guard state in PSRAM, one static noinline leaf at the judge point, no arrays);
**G-P** no valid, non-exempt, non-ride-through peer reads 8 C or more above its OWN effective setpoint (`zone_commanded_setpoint_c`: trim and lead back-off included, so a lowered
or released zone is judged against what it is actually driven to; the executor stores it in `s_exec.guard_sp_c[]`, one float per zone).

### Existing rows per variant
| variant | brtf6slow grid false trips | matrix guard 1 runs | matrix rows faulted or outside +/-0.35 | C10RPL slow rows (user x1, x1.5, built-in x1.5; matrix C10RPL slow x1, x1.5) | existing fault rows vs built |
|---|---|---|---|---|---|
| dev | 7 / 9 | 2 | 12 | guard 1 at 33.273, 34.306, 34.306 h | (reference for the table in section 4) |
| built | 0 / 9 | 0 | 10 | finish | reference |
| T | 0 / 9 | 0 | 10 | finish | identical |
| P | 0 / 9 | 0 | 10 | finish | identical |
| F (-0.5 C/min) | 0 / 9 | 0 | 10 | finish | identical except v2 half-power at 1000 C: guard 1 at 509 s (as dev) instead of guard 4 at 1158 s |
| all | 0 / 9 | 0 | 10 | finish | as F |
G-F margin: the delta form ("window delta >= -5 C") breaks the grid (4 of 9 cells trip: window deltas -5.1 to -8.5 C, the min of raw and lead-compensated reading is far from the
ripple-free rise). The slope form: worst grid window slope -0.37 C/min (kp 0.025 / Ti 600 and kp 0.03 / Ti 900). Threshold -0.3: 2 of 9 cells trip; -0.5, -0.75, -1.0, -1.5: 0 of 9
(`g1slow_r3_grid_slope*.csv`). Kept -0.5: margin 0.13 C/min to the worst measured window. This margin is thin and measured on the 9 grid cells only; the matrix and the C10RPL rows
(0 faulted by guard 1) do not narrow it.
G-P: no false denial on the grid, the matrix or the C10RPL rows (identical rows to built).

### New fault rows (true over plan = true sensor-node temperature minus the plan setpoint at the end, C; peak = true peak of the faulted zone)
Plants v0 nominal and v2 slow, zones Top (2) and Bottom (0). Profiles: h30 cone 6 (30 min hold, plan peak 1212.8 C), h15 cone 10 (plan peak 1276.2 C), C6PLST (55 C/h candle) and
h10 cone 04 (60 C/h) for pulled. Full per-row data: `g1slow_r3_f2_<variant>.csv`; summary script `g1slow_f2sum.sh`.
Pulled at start (reading = ambient + 0.3 C noise from t = 0; peers follow the plan), end / guard / true over plan:
| plant, zone, profile | dev | built | T | P | F | all |
|---|---|---|---|---|---|---|
| v0 Top C6PLST | 1365 s g1, +110 C | 4812 s g3, +365 C | as dev | 3165 s g1, +252 C | as built | as dev |
| v0 Top h10 cone 04 | 1330 s g1, +109 C | 4243 s g3, +332 C | as dev | 3130 s g1, +254 C | as built | as dev |
| v0 Bottom C6PLST | 1365 s g1, +63 C | 5198 s g4, +290 C | as dev | 3165 s g1, +174 C | as built | as dev |
| v2 Top C6PLST | 1332 s g1, +98 C | 3969 s g3, +283 C | as dev | 2232 s g1, +166 C | as built | as dev |
| v2 Top h10 cone 04 | 1293 s g1, +96 C | 3982 s g3, +288 C | as dev | 2193 s g1, +167 C | as built | as dev |
| v2 Bottom C6PLST | 1332 s g1, +58 C | 4593 s g3, +242 C | as dev | 3132 s g1, +164 C | as built | as dev |
G-T is what closes it (identical to dev); G-P alone only shortens it (the peers heat to 8 C over their setpoint first); G-F does nothing for it (the reading is flat, not falling).
Noisy stuck reading in the peak hold (reading sticks at setpoint - 10 C, +/-0.3 C noise), 30 min hold cone 6 and 15 min hold cone 10: **no variant ends 6 of the 8 rows; dev ends 2**
(guard 1 does not judge a reading 10 C under a setpoint it sits near, guard 4's band is 30 C, the frozen-sensor guard 7 does not see the noise). True peak of the faulted zone (plan peak
1212.8 C for h30 cone 6, 1276.2 C for h15 cone 10), identical in dev, built and all: v0 Top 1283 / 1313 C (+70 / +37 C), v0 Bottom 1308 / 1325 C (+95 / +49 C), v2 Top 1217 / 1252 C (+4 / -24 C),
v2 Bottom 1237 / 1259 C (+24 / -17 C). The two rows dev ends are v2 Top h15 cone 10 (guard 1 at 58531 s, true -24 C) and v2 Bottom h30 cone 6 (guard 1 at 35067 s, true +10 C); built and all let them finish
(true peaks 1252 and 1237 C). So the stuck-reading gap is an existing one (no guard sees a reading frozen 10 C under its setpoint with noise; up to +95 C true over plan on the nominal plant),
and g1ct widens it by those two rows only (bounded by +24 C true over plan).
Slide (reading falls against truth at 0.3 or 1.0 C/min), from 1000 C on a ramp and from the start of the peak hold:
- hold, 0.3 C/min: no variant ends any row. hold, 1.0 C/min: identical to dev in every variant except v2 Bottom h30 cone 6 (dev guard 1 at 35067 s, +9 C; built and all finish, true peak 1236 C); v2 Top rows end in guard 4 (36589 s, 58323 s) in every variant.
- ramp from 1000 C, 0.3 C/min: identical to dev except v2 Top h15 cone 10 (dev guard 1 at 50431 s, +25 C; built, T, P, F and all guard 4 at 53512 s, +37 C) and v2 Bottom h15 cone 10 (dev guard 1 at 53166 s, +56 C; others guard 4 at 59087 s, +65 C).
- ramp from 1000 C, 1.0 C/min (the reading stays flat while the truth climbs, so G-F sees no fall): dev guard 1 -> built and all guard 4, **1.4 to 2.1 ks later and 19 to 31 C hotter** at the end, in 7 of 8 rows
  (v0 Top h30 cone 6 is guard 4 at 32924 s in every variant): v0 Top h15 cone 10 48032 s +109 C -> 49780 s +133 C; v0 Bottom h30 33417 s +138 -> 35462 s +167; v0 Bottom h15 49993 s +140 -> 52105 s +171;
  v2 Top h30 27723 s +41 -> 29161 s +60; v2 Top h15 43591 s +36 -> 45355 s +60; v2 Bottom h30 29600 s +65 -> 31186 s +87; v2 Bottom h15 45367 s +65 -> 46967 s +87.
The slide-on-a-ramp class therefore stays in all gated variants: guard 4's 30 C drift band is the bound, measured worst case +171 C true over the plan setpoint at the end (nominal plant, Bottom zone,
h15 cone 10, reading 1 C/min under truth while the ramp climbs; the reading itself is then 30 C under its setpoint).

### Decision
Kept all three gates. G-T is necessary (closes the pulled-at-start class completely, identical to dev). G-F (-0.5 C/min) and G-P have no effect on any new row; they cost no grid, matrix or
C10RPL row, G-F returns the half-power v2 element at 1000 C to guard 1 (509 s) and thus closes the case of a reading that falls while current flows; G-P covers an over-firing
neighbour (measured only on the pulled rows, where it shortens the run). Their margins: G-F 0.13 C/min to the worst grid window; G-P nothing near 8 C measured on a legitimate row.
Recommendation: keep T, F, P as built; revisit F's threshold if a grid at other gains shows a worse ripple. Stack: executor deepest path still 3440 B (budget unchanged), `.dram0.data` 24866 B
unchanged, thermal_guard_tick frame 144 B.

### Verification (round 3)
- Host: `build_host_tests.ps1 -Only test_thermal_guard` passes; full tier 127 of 127 built and passed. `test_g1ct` has 30 checks (gates, L2, per-window CT and slope reset).
- Negative tests (`tools/negtest.ps1`, one run, 11 mutations, ALL CAUGHT): CT seconds not reset at the slide, at the window start (MED-3), slope sums not reset at the slide, G-T off, G-T floor 300, G-F off, G-F slope -5, G-P off, G-P margin 80,
  an on/off peer allowed to deny (G-P), weld-threshold fallback restored (L2). The first round's 8 mutations (peer, fraction, evidence) were not rerun.
- Target build (build_kilnfw_start, this tree): `check_executor_task_stack_budget` OK, deepest path 3440 B (unchanged, budget not raised); `check_all_task_stack_budgets` OK but INDETERMINATE for all tasks (unresolved indirect calls, lower bounds; autotune_engine 3136 B of 5632 B);
  `.dram0.data` 24866 B (unchanged, limit 25000), `.dram0.bss` 63936 B; `thermal_guard_tick` frame 144 B (the dev frame was not measured); guard3_fill_input and the leaves `g1ct_relief`, `g1ct_tick`, `g1ct_not_falling` 48 B frames.
- Harness self-check passes unchanged (brtf6slow pin 10.043 h).

## 10. G1NOCT: wider grid and a slope test for zones without a current sensor, 2026-12-23
Dev tip 21f9791be, `sim_realexec`, RX_MAX_RAMP=1000, RX_MAX_H=24. Data `docs/sim/data/g1noct_*`; runners `g1noct_grid.sh` (new `RX_CTOT` switch for the RX_ROW rows), `g1noct_faults.sh`, `g1noct_faults2.sh`, `g1noct_weak.sh`, `g1slow_matrix.sh`;
study patch `g1noct_study_modes.patch` (G1WIN printout of every window that would trip, and the G1NOCT candidate switch; not built into firmware).

### Part A: extended healthy grid (4 plants x 6 kp x 6 Ti x current sensors on / RX_NOCT = 288 runs)
kp 0.01 0.02 0.025 0.03 0.04 0.06 (half to double of 0.02..0.03), Ti 300 600 900 1200 1800 2400 s; plants: slow x1, slow x1.5 (RX_CTOT 33000), nominal, fast (the tube-lag variants 2 / 2 / 0 / 1). `g1noct_grid_dev.csv`.
| plants, mode | cells | guard 1 trips | other ends |
|---|---|---|---|
| slow x1, sensors | 36 | 0 | 1 guard 4 (kp 0.01 Ti 300, 31030 s, an unstable low gain) |
| slow x1.5, sensors | 36 | 1 (kp 0.025 Ti 1800, 26679 s) | 1 guard 4 (kp 0.01 Ti 600) |
| nominal / fast, sensors | 72 | 0 | 0 |
| slow x1, RX_NOCT | 36 | 16 | 1 guard 4 |
| slow x1.5, RX_NOCT | 36 | 9 | 1 guard 4 |
| nominal / fast, RX_NOCT | 72 | 0 | 0 |
Slope of the windows g1ct relieved (24 of 144 sensor cells had one): worst (most negative) **-0.366 C/min** (slow x1, kp 0.025 Ti 600), next -0.355, -0.138, -0.112, -0.09; median of the per-cell worst +0.02, 13 of 24 below +0.05, 4 below -0.1.
The 9-cell figure (-0.37) is therefore the worst of 144 cells too: margin to -0.5 is 0.13 C/min, the same. **The data supports leaving the gate at -0.5.** (A tighter -0.4 would leave 0.03 C/min and no cell has a window between -0.366 and -0.5, so nothing here supports moving it either way.)
New finding with sensors on: slow x1.5 kp 0.025 Ti 1800 trips guard 1 (7.411 h, slope of the window +0.83, so not the slope gate): g1ct denied for another reason (CT seconds, peer span or G-P; not traced). Same result on dev, so it is not caused by this study.

### Part B: slope test for zones without a current sensor (measurement only)
Candidate 1 ("fit"): with no usable CT, guard 1 compares the window's least-squares fitted rise (slope x minutes, min with the lead-compensated form) with the same bar, instead of two single samples. Fails closed to dev if the slope is undefined.
Candidate 2 ("fit -0.5"): as 1 but the bar is slope >= -0.5 C/min (the with-sensor G-F value), i.e. what the fitted slope alone can separate.
**Healthy, RX_NOCT** (grid 144 cells, `g1noct_grid_*.csv`; matrix 48 rows, `g1noct_matrix_*_noct.csv`):
| | grid guard 1 trips | grid other faults | matrix guard 1 runs | matrix not finished |
|---|---|---|---|---|
| dev | 25 | 2 (guard 4, low gain) | 2 (C10RPL slow x1, x1.5) | 9 |
| candidate 1 | 19 | 2 | 2 | 9 |
| candidate 2 | 0 | 2 | 0 (the two rows run past the 40 h cap) | 9 |
Candidate 1 does NOT reach 0: a healthy slow zone does not always have a positive fitted slope. The same window that sets the sensor-path margin (zone 1, slope -0.366 C/min, fitted rise -3.7 C against a bar of +1.5 C) trips it at 7.127 h on slow x1 kp 0.025 Ti 600 (the dev trip was at 5.821 h). A ripple with a period of minutes leaves a negative fitted slope in some windows; 6 of 25 cells clear, 19 remain.
With sensors the grid and matrix are identical in all three (the candidate acts only where `ct_evidence` is false).
**Faults, RX_NOCT** (profile 15 rows, `g1noct_faults_*`; 28 rows: dead, k4, frozen, detached, weld, weak, tcstep at 600 / 1000 C, plants v0 / v2; and the 48 rows of `faults2`: noisy stuck, slide, pulled):
- Candidate 1: every row has the same detection second and guard as dev except slide 1.0 C/min on a ramp from 1000 C, v2 Top h15 cone 10: guard 1 at 43591 s -> 44491 s (+900 s, more than one 600 s window). Weak element, dead, k4, frozen, detached, weld, tcstep, pulled, stuck: identical.
- Candidate 2: later or lost: weak element v0 / v2 at 600 C guard 1 -> guard 4 +1369 s / +11421 s; pulled at start (guard 1 at 1293 to 1365 s) -> guard 3 at 1954 to 3075 s (+620 to +1800 s) in all 8 rows; slide on a ramp from 1000 C: guard 1 -> guard 4 +1.7 to +5.9 ks in 8 rows; stuck reading in the hold: v2 Top h15 cone 10 and v2 Bottom h30 cone 6 are no longer ended by guard 1 (they finish). No class is wholly lost in the sensor-free rows beyond those (dead, k4, frozen, detached, weld unchanged, as guard 4 / 8 / 3 act first), but the delays are far over one window.
**Weak zone, RX_NOCT** (`g1noct_weak_*.csv`, Top zone at 0.5 / 0.6 / 0.75 of its power, profiles 15, h30 cone 6, C10RPL, plants v0 / v2): dev already does not finish 16 of 18 rows (guard 4 or guard 1; only v0 h10 / h30 cone 6 at 0.75 finish); candidate 1 changes 5 of 18 by a few hundred seconds and finishes none more; candidate 2 turns the v2 rows into guard 4 faults 1.8 to 2.2 h later and the C10RPL rows into runs capped at 40 h (not finished either). No candidate lets a weak kiln finish: a weak zone without a current sensor is not a guard 1 problem alone (guard 4 ends it as well).

### Decision (Part C condition)
Not met: candidate 1 leaves 19 of 144 false trips and delays one fault row by 900 s; candidate 2 reaches 0 healthy false trips but delays or loses six fault classes by far more than one window and does not make the weak rows finish. **Nothing was implemented in firmware.** Reading of the data: a fitted-slope bar equal to the rise bar cannot separate this ripple from a stall; a bar low enough to clear the ripple (-0.5 C/min) is also what a pulled or sliding reading looks like for the first half hour. A sensor-free fix needs a different signal (window length longer than the ripple period, or duty-weighted evidence), not tuning of this slope.
Not run: weak-zone rows with sensors; candidate behaviour at other RX_FAULT_FRAC; the full host tier and target build (no firmware change was made).

## 11. G1CELL: why slow x1.5 kp 0.025 Ti 1800 trips guard 1 with current sensors, 2026-12-23
Measurement only; no firmware change. Base 48b485880 (dev 21f9791be + G1NOCT study commits). Throwaway build: `g1noct_study_modes.patch` plus `g1cell_study_debug.patch` (a `G1ALL` line for every climbing guard 1 window with all inputs of the decision and of `g1ct_relief`; `G1OFF` skips the guard 1 trip). Data `docs/sim/data/g1cell_*` (`_cells.csv` 18 cells, `_ctwindows.csv` every window that needed the current relief, `_trip_windows.txt` the raw lines of the cell below, `_study_debug.patch`). Environment exactly as `g1noct_grid.sh`: `RX_ROW=brtf6slow RX_VARIANT=2 RX_CTOT=33000 RX_MAX_RAMP=1000 RX_KP=0.025 RX_TI_S=1800 RX_QUIET=1 RX_MAX_H=24`, current sensors on. Reproduced: guard 1, zone index 2 (reported "zone 3"), t=26679 s = 7.411 h, rise -0.92 C against a bar of 1.50 C.

### Step 2: the tripping window and the two before it (zone 2, setpoint = every peer's effective setpoint)
| | window 1 | window 2 | window 3 (trip) |
|---|---|---|---|
| window (end time) | 24879..25479 s | 25479..26079 s | 26079..26679 s |
| reading start / end | 1019.93 / 1034.08 | 1034.08 / 1048.09 | 1048.09 / 1050.03 |
| setpoint (end) | 1062.7 | 1076.4 | 1083.0 |
| window length, duty seconds (rail-normalised) | 600, 600.0 | 600, 600.0 | 600, 564.4 (min duty 0.59) |
| progress figure, bar (rate 0.15 C/min x 10 min) | +14.08 vs 1.50 | +14.02 vs 1.50 | **-0.92 vs 1.50** |
| rule (d) g1_relief (min duty >= 0.6 and rise >= 0.2 C/min) | yes | yes | no (rise negative; min duty 0.59 also under 0.6) |
| current-sensor seconds vs bar (0.5 x duty seconds) | 600 vs 300 | 600 vs 300 | 555 vs 282.2 (pass, 1.97 x) |
| reading >= 600 C | 1034 pass | 1048 pass | 1050 pass |
| window slope (bar -0.5 C/min) | +1.435 pass | +1.373 pass | +0.828 pass |
| peer 0: reading, valid, on/off, distance, vs own setpoint | 984.5 ok no, 49.6, -78.2 | 999.4 ok no, 48.7, -77.0 | 1013.6 ok no, **36.4**, -69.4 |
| peer 1: reading, valid, on/off, distance, vs own setpoint | 1061.8 ok no, **27.7**, -0.9 | 1075.5 ok no, **27.4**, -0.9 | 1085.5 ok no, **35.5**, +2.5 |
| peer within 35 C | peer 1 yes | peer 1 yes | **none** (36.4, 35.5) |
| no peer 8 C or more over its own setpoint | pass | pass | pass (+2.5 worst) |
| g1ct_relief | true | true | **false** |
Result: the relief WAS consulted (window at rail, not relaxed, not finish-short, not deferred, rise under the bar, rule (d) false). Every condition passes except the peer corroboration: the zone sits between a lagging peer 36.4 C below and a leading peer 35.5 C above, both just outside the 35 C limit (0.5 C miss). Two windows earlier the leader was 27.7 C away. The other 12 conditions are met with margin (CT 1.97 x its bar, slope +0.83 against -0.5, peers not over-fired).
Why the rise is negative although the fit slope is +0.83: the zone climbed 1.3 C/min to 1059.1 C at 26588 s, then the reading fell 9 C in the last 90 s (relay off at 26580 s, ramp lock back on at 26612 s, true sensor node S down 14 C to 1045 C, then recovering) and ended the window at 1050.03, 2 C above the window start. The bar compares two single samples.

### Step 3: false trip?
Yes. G1OFF run (guard 1 skipped, all else identical): the firing finishes at 10.225 h, 0 trips, cones -1.00 / -0.56 / -0.92 (bottom/mid/top), the same result as the neighbour cells (kp 0.025 Ti 2400: 10.224 h, -1.00 / -0.55 / -0.90; Ti 1200: 10.212 h, -1.02 / -0.61 / -0.97). With the trip: 7.411 h, cones -6.39 / -4.14 / -4.97, firing aborted. The zone was climbing (+0.83 C/min fitted, +1.3 C/min in the last quiet minutes) and all three zones were within 70 C of each other.

### Step 4: how wide (kp 0.02 / 0.025 / 0.03 x Ti 1200 / 1800 / 2400, slow x1 and x1.5, sensors on: 18 cells)
2174 climbing windows; 52 needed the current relief (rule (d) did not clear them). Flags: CT seconds under 1.2 x bar, peer distance 28 C or more, slope -0.4 or lower, peer over its own setpoint 6.4 C or more. No window of the 52 had any flag except the peer distance:
| cell | zone 2 reading | peer distances | outcome |
|---|---|---|---|
| s15 0.025 / 1800 | 1050.0 | 36.4, 35.5 | trip (this cell) |
| s15 0.025 / 1200 | 1047.9 | 34.7 (leader 1086.2) | relieved, 0.3 C inside the limit (99 percent) |
| s15 0.03 / 2400 | 1058.2 | 31.1 (leader 1089.3) | relieved (89 percent) |
| s15 0.025 / 2400 | 1054.2 | 28.5 (leader 1090.0) | relieved (81 percent) |
All four: zone 2 at 1048 to 1058 C, setpoint 1083 to 1088 C, leader (peer 1) already at its setpoint, laggard (peer 0) 1014 to 1026 C: the spread of the other two is 70 to 77 C. Only slow x1.5, only zone 2, all in the 1047..1058 C arrival at the first plateau, none for slow x1 (worst peer distance of its 18 current-relief windows below 14 C) and none at kp 0.02. 3 of 18 cells have a window within 20 percent besides the tripped one; the tripped cell is 1 of 18.
Every other limit is far from tripping: CT seconds at least 1.74 x bar (445 vs 255.4), slope at least -0.09 (bar -0.5), peers over setpoint at most +3.2 C (bar +8).

### Step 5: candidate changes (not implemented)
1. Widen the peer corroboration from "some peer within 35 C" to "some peer within about 50 C, or the zone lies between its two valid peers' readings". A zone between a lagging and a leading peer is by construction not the lone outlier the rule exists to catch. Weakens: a lone slipped or frozen thermocouple reading 35 to 50 C low while the element runs (G-T / lone low reading class, small magnitude), and a weak zone in a spread kiln (the weak-zone rows at 0.5 to 0.75 power) would also be relieved for a larger lag. Needs the faults grid rerun (pulled, slide, stuck, weak) before use.
2. For zones with proven element current (the CT seconds condition already met), judge the window by its fitted rise (slope x minutes, same 1.5 C bar) instead of the two end samples, as the G1NOCT candidate 1 does for zones without a sensor; here it would be +8.3 C against 1.5 C, no trip. Weakens: a reading that ripples upward while the true kiln stalls (a slow slide up, a TC being pulled in a rising direction), and any sample-noise robustness the two-sample test gave; part B showed this fit does not separate ripple from stall without a sensor, with a sensor it is untested here.
Not run: the faults grid (g1noct_faults*.sh) with either candidate; nominal and fast plants in this neighbourhood; RX_NOCT cells (the earlier section 10 covers them); a build of the study patches on target; the full host tier.

## 12. G1PEER: peer condition for a zone between a laggard and a leader, 2026-12-23
Base: section 11 (dev 21f9791be). Study build: `g1peer_study.patch` (env switch `G1PEER` = 0 dev, 1 "Between", 2 "Wider"; not firmware). Runner `g1peer_all.sh` (grid `g1noct_grid.sh`, matrix `g1slow_matrix.sh`, faults `g1noct_faults.sh`, `g1noct_faults2.sh`, new `g1peer_mid.sh`), comparison `g1peer_diff.py`; all CSVs and the diff in `docs/sim/data/g1peer/` (`_0` dev, `_1` Between, `_2` Wider). Current sensors present.
Candidate A "Between": the peer condition also passes when the reading lies between (inclusive) the readings of two valid, non-exempt, non-ride-through peers and the nearer is within 50 C; the 35 C rule is unchanged for every other case. Candidate B "Wider": the limit 35 C -> 50 C.

### Healthy (sensors on; 144 grid cells = 4 plants x 6 kp x 6 Ti, 48 matrix rows)
| | grid guard 1 trips | grid cells changed | matrix guard 1 / rows changed |
|---|---|---|---|
| dev | 1 (slow x1.5 kp 0.025 Ti 1800, 7.411 h) | | 0 / |
| A Between | 0 | 1 (that cell: 10.225 h, cones -1.00 / -0.56 / -0.92, no trip) | 0 / 0 |
| B Wider | 0 | 1 (the same cell, same result) | 0 / 0 |
The RX_NOCT half of the grid (not part of this question) is identical for dev, A and B: 25 guard 1 trips in each, no row moves.

### Faults (28 rows `g1noct_faults.sh`: dead, k4, frozen, detached, weld, weak, tcstep at 600 / 1000 C, v0 / v2; 48 rows `g1noct_faults2.sh`: nstuck, slide, pulled on Top and Bottom; 24 new rows `g1peer_mid.sh`: nstuck, slide, pulled on the MIDDLE zone with the Top element at 0.6 of its power)
| set | A: rows differing from dev | B: rows differing from dev |
|---|---|---|
| faults (28) | 0 | 1 |
| faults2 (48) | 0 | 0 |
| middle zone, weak Top (24) | 0 | 0 |
B's one row: v2 weak element at 600 C (RX_FAULT_FRAC 0.5): guard 1 at 48041 s (injected 13804 s, delay 34237 s) becomes guard 4 at 48662 s (delay 34858 s), +621 s (more than one 600 s window), true peak 889 / 893 / 845 -> 912 / 916 / 848 (+23 C bottom, +23 C middle). That is a finding against B; no tuning attempted.
Every detection second, guard and true peak of A equals dev in all 100 fault rows. Caveat on the middle-zone rows: with the Top element at 0.6 the run is often ended by guard 4 on the weak Top (dev too) or the fault is caught before the relief matters (pulled, guard 1 at 1.4 ks, reading under the 600 C gate), so these rows do not show the relief being exercised on the faulted middle zone; the unit tests cover the logic directly (below). Not measured: a middle-zone fault in a spread kiln that the weak Top does not pre-empt.

### Decision and build
A removes the false trip (0 of 144 cells, 0 of 48 rows) and no fault row moves. B removes it too but delays one weak-element row by 621 s and changes its guard. A built.
Firmware: `g1ct_between()` (noinline static leaf, no new state) called from `g1ct_relief` after the 35 C loop; the G-T, G-F, G-P gates, the current evidence and the peer validity flags all still apply first; `THERMAL_GUARD_G1CT_BETWEEN_PEER_C` 50. Fail closed: an invalid, exempt or ride-through peer (peer_ok false / on-off) is skipped; with fewer than two usable peers lo == hi so only an exact match passes, which the 35 C rule already covers. Tests: 11 new checks in `test_g1ct` (window relieved, 50 C boundary, below both, above both, on/off, invalid, single peer, G-P still applies, no current).
Residual risk: a lone thermocouple that reads low while the element runs is relieved when both peers straddle it more than 35 but at most 50 C away (previously tripped); that zone sits between two peers, one at or below and one at or above its reading, the nearer within 50 C, and guard 4 and the Pico are unchanged.
Budget (target build of this worktree, OK; recovery partition overflow warning as usual): `.dram0.data` 24866 B and `.dram0.bss` 63936 B (unchanged); app image 3755776 B (10 pct free). Xtensa frames: `g1ct_between` 32 B, `g1ct_relief` 48 B, `g1ct_not_falling` 48 B, `thermal_guard_tick` 144 B, `guard3_fill_input` 48 B; `g1ct_relief` calls `g1ct_between` and `g1ct_not_falling` as siblings, so the deepest path is the same 48 B leaf as before and the 3440 B executor figure stands (derived from the frames; the dev ELF frame of `g1ct_relief` was not compared). Host tier 127 / 127 passed, selfcheck brtf6slow 10.043 h cone -0.40 / -0.47 / -0.37. Negtest of the new checks (9 mutations CAUGHT: no call, no low bound, no high bound, no distance limit, limit 80, limit 40, peer_ok ignored, on/off counted, self counted; one MISSED: peer count >= 1 instead of >= 2, an equivalent mutant because with fewer than two peers lo == hi and an exact match is already inside 35 C, so the count was removed).
Not run: middle-zone faults not pre-empted by the weak Top; nominal and fast plants with a weak Top; a bench run.

### Review rows (2026-12-23)
Independent review of the G1PEER change (dev tip against the change, same executor, current sensors present); result CSVs `docs/sim/data/g1peer/review_res_*.csv` (column 2: 0 dev, 1 new), pair lists `review_diff_setA.txt`, `review_diff_setB.txt`.
- Set A (252 pairs, faults on the plant family around the slow x1.5 cell: nstuck, slide, pulled on each zone): 15 differ. 8 are the intended fix (a dev guard 1 trip on a healthy zone now finishes or ends later), 4 are the lagging-zone slide rows, 3 are the stuck between-zone rows.
- Lagging-zone slide (0.3 C/min from 1000 C, slow x1.5, kp 0.025, Ti 1200): dev guard 1 at 26632 s (591 s after the fault) on a healthy neighbour; new guard 4 on the faulted zone at 32407 s, 5775 s later, faulted zone 35 C under plan. At 1.0 C/min 375 s later. No over-temperature.
- Stuck between zone (40 C under setpoint from 1000 C): guard 1 at 150 to 190 s becomes guard 4 at 600 s (+417 to +454 s), true peak +11 C, still under plan.
- Set B (168 pairs requested, 166 with a result on both sides, 0 differ; the other 2 runs were killed and are not counted). Why none differ: on those plants a low middle reading is either within 35 C of a peer (the old rule already relieves it) or below both peers (not between, no relief).
- Not measured: the autotune relay path (`autotune_engine_allzones_relay.c` about line 821) also receives the relief, without the peer-over-setpoint gate and without the on/off array.

## 13. G1AT: guard 1 and its relief on the autotune path, 2026-12-23
Measurement only; no firmware behaviour change. Base dev 4a72314bb. Data `docs/sim/data/g1at/` (`g1at_*.csv`; drivers `g1at_run.py` heat-up rows on `sim_realexec`, `g1at_relay.py` relay rows on `sim_tube_study`, `g1at_summ.py`, `g1at_plants.py`; scratch firmware switch `g1at_study_thermal_guard.patch`, not built into firmware: `G1AT_NORELIEF=1` makes `g1ct_relief` return false, `G1AT_LOG=1` prints every guard 1 window decision and every relay swing window). Sim switches, all default off: `KILN_G1AT_TOPRATIO=<r>` (Top element = r x Mid element, `sim_tube_study`), `KILN_G1AT_ATONLY=1` (autotune only, no firing rehearsal), `KILN_G1AT_RLFAULT=<dead|k4|weld|pulled|slide|stuck>:<zone>[:<C/min>]` with `KILN_G1AT_RLAT=<s after the relay began, default 900>` (`sim_autotune_m1.c`; the CT hook reads 0 A for a dead element). Run: `KILN_TUBE_PART=ownerreal KILN_OWNERREAL_VARIANTS=<0 nominal|1 fast|2 slow> [KILN_TUBE_CTOT=33000] [KILN_G1AT_TOPRATIO=0.7] KILN_G1AT_ATONLY=1 sim_tube_study`.

### 1. What the relief can and cannot do, by phase (code reading, then confirmed)
| phase (engine) | who calls `thermal_guard_tick` | guard 1 rise test and relief reachable | relief conditions |
|---|---|---|---|
| RAMP, HOLD (checkpoint), CLIMB, SETTLE, DWELL | the profile executor, `guard3_fill_input`, the same call as a firing | yes, in full | all met as in a firing: CT absolute 1.5 A, peers with their own setpoints (peer-over-setpoint gate active), on/off array, the executor's own duty rail. Reading >= 600 C: cannot be met below 600 C (the whole first leg from ambient: no relief, plain guard 1 and rule (d)); met from 600 C up, i.e. in the climb to T_test 910 C and in the settle (T_test default max(0.70 x max, min(0.85 x max, 800)): 910 C on the owner's 1300 C kiln; a lowered T_test under 600 C would never get the relief) |
| RELAY cycles (`az_rl_guard_zone`) | the engine | **no** | `relay_min_swing_c = 2 x rl_h` (rl_h at least 0.1 C) is always above 0, so `thermal_guard_tick` takes the relay swing branch (`RELAY_STALLED`, swing below 2 h over the window) and never reaches the guard 1 rise test or `g1ct_relief` |
| single zone engine (`autotune_engine.c`) | the engine | RELAY: no (swing branch). STEP: guard 1 reachable, relief not (`peer_c` is NULL, `g1ct_relief` returns false at once) | not measured here |
Duty rail = commanded duty in the relay: `g12_duty_frac` is then 1.0 for any commanded duty above 0, so the at-the-rail test is vacuous there (every tick counts as at the rail); with no peer setpoints the peer-over-setpoint gate is off and with no on/off array no peer is exempt. All three would make the relief more permissive than in the executor, but none of them is reachable: **the relay path's relief is dead code.** Confirmed: no `g1ct_relief` call with `relay_min_swing_c > 0` in 8 relay runs (`RELIEF_IN_RELAY` lines 0); full program output byte-identical with the relief on and off in those 8 runs (healthy and dead / weld / slide faults, plants nominal and slow); and identical state, end second, true peaks and end text in 36 healthy and 168 fault relay rows (below). The guard 1 family in the relay is the swing check: healthy minimum swing / needed = 1.63 (13 of 18 rows had a completed window; 4 relays ended inside the first window; 1 row never reached the relay).
Note on the existing autotune sims: the guard mirrors of `sim_autotune_e3q` / `sim_tube_study` pass no `ct_g4_threshold_a` and no peer setpoints, so in their heat-up the relief is inert; their "0 guard trips" says nothing about the relief. The measurement below therefore uses the real executor (`sim_realexec`) on an autotune-shaped profile.

### 2. Healthy runs
Heat-up (executor, real guards, CT evidence and Pico model in the loop): plants owner_real nominal (control), fast, slow, plant heat capacity 22000 and 33000 J/C (x1, x1.5), Top element 0.85 of Mid (the stock owner_real is 0.855) and 0.70 (x0.819 of the stock Top), bootstrap PI (kp 0.028 = 1 / (0.04 x 891 C), Ti 3600 s, no feed-forward or loss model), profile 0 = 300 C/h to 910 C + 90 min, profile 1 = the same with a 15 min checkpoint at 600 C. 48 rows x relief on/off, plus a gain grid (nominal and slow, both capacities, Top 0.70, profile 1, kp 0.01 .. 0.06 x Ti 1800 / 3600 / 7200: 60 cells x on/off).
| | rows | finished | guard trips of any number | relief decided a window | windows judged at the rail (short of the bar) | on vs off |
|---|---|---|---|---|---|---|
| heat-up rows (48) | 48 | 48 | 0 | 0 | 960 (2) | identical to the second and the true peak |
| gain grid (60) | 60 | 45 (15 capped at the harness 14 h: kp 0.01 and some 0.02, the PI is too slow, no trip) | 0 | 0 | 2051 (8) | identical |
Smallest margin (window rise minus the 5 C bar at 0.5 C/min) over windows at the rail: first leg below 600 C +12.5 C (slow x1.5, 36 C at 809 s); climb 600..905 C +1.9 C (slow x1, Top 0.70, 864 C at 19791 s); settle approach -4.6 C (slow x1.5, Top 0.70, 882 C at 26734 s, protected by an executor deferral, not by the CT relief). The 2 short windows of the 48 rows: one held by rule (d), the other not judged because of an executor deferral or relaxation flag (`g1_defer`, `finish_short`, relaxed; not told apart); none of the 8 short windows of the grid reached a trip decision either (would-trip count 0). **No guard of any number trips in any healthy heat-up, with or without the relief; the CT relief is never what saves a window.**
Relay (wizard-only autotune, `sim_tube_study`, 3 variants x 2 capacities x Top stock / 0.85 / 0.70 x on/off = 36 rows): all 36 end DONE with no mirror trip, relief on = off (state, end second, flags, relay start, swing ratio); 34 of 36 reach the relay (slow x1.5 Top 0.70 ends at 15.14 h on the 16 h limit with the dwell result, as before). Hours 9.05 .. 15.26.

### 3. Faults during autotune (relief on / relief off)
Heat-up: executor rows on profile 1, plants nominal x1 (control), slow x1, slow x1.5, fault on one zone injected when its TRUE sensor node reaches 300 / 700 / 880 C: dead element, K4 open (all three elements), welded relay, thermocouple pulled (reads ambient), sliding low 0.3 and 1.0 C/min, frozen reading (exact) and noisy stuck reading (setpoint - 10 C): 8 faults x 3 zones x 3 points x 3 plants x on/off = 432 rows (`g1at_faults_heatup.csv`, `g1at_faults_heatup_detail.csv` with the end guard, trip zone, second and the true peak S of every zone).
| fault | rows | ended on / off | rows that differ | on: undetected (off ended on the faulted zone) | on: later by > 600 s | on: hotter by > 5 C true | worst delay added | worst extra true peak | worst true peak on / off |
|---|---|---|---|---|---|---|---|---|---|
| dead element | 27 | 27 / 27 | 2 | 0 | 0 | 2 | 579 s | 8 C | 914 / 914 |
| K4 open | 27 | 27 / 27 | 7 | 0 | 0 | 0 | 596 s (guard and trip zone change) | 0 | 903 / 903 |
| welded relay | 27 | 27 / 27 | 0 | 0 | 0 | 0 | 0 | 0 | 930 / 930 |
| frozen reading | 27 | 27 / 27 | 5 | 0 | 0 | 4 | 231 s | 13 C | 927 / 927 |
| noisy stuck reading | 27 | 18 / 23 | 14 | 5 | 8 | 14 | 7200 s | 300 C | 1186 / 1186 |
| slide 0.3 C/min | 27 | 3 / 9 | 9 | 6 | 3 | 7 | 9000 s | 54 C | 1099 / 1061 |
| slide 1.0 C/min | 27 | 21 / 24 | 11 | 3 | 8 | 11 | 8800 s | 291 C | 1210 / 1151 |
| pulled thermocouple | 27 | 9 / 15 | 6 | see below | 0 | 6 | | | 928 / 928 |
Pulled: a thermocouple reading ambient is ridden through by design in both columns (`ride-through seen`); with the relief off 6 of the rows end by a guard 1 trip of a HEALTHY zone (trip zone 1), with it on those rows run on or reach the cap. That is the relief preventing a false trip of a healthy neighbour, not hiding the faulted zone; the faulted zone never ends the run in either column for the Bottom and Top zone (the 9 rows with the pulled thermocouple on the Middle zone end identically, guard 4 or 1).
**Findings (relief makes the end later by more than one guard window, hotter by more than 5 C, or undetected), all on heat-up rows, none on relay rows:** noisy stuck reading at 700 C on the nominal and the slow x1 plant: guard 1 at 441 .. 932 s after the injection with the relief off, at 6691 .. 7658 s with it on (slow x1.5: guard 4 at 1134 .. 1814 s against guard 1 at 691 .. 886 s), true peak of the faulted zone 928 .. 1034 C against 728 .. 774 C (the largest single difference, +300 C: nominal, Top zone, 1034 against 734 C); stuck at 880 C and slides: the run finishes undetected (on) against a guard 1 end (off) in 14 rows, true peaks up to 1210 C (slide 1.0 on the bottom zone, 1102 C with the relief off: the fault is bad in both columns); the extra true temperature caused by the relief reaches +291 C (slide 1.0, middle zone, injected at 300 C: guard 4 at 17959 s, peak 1098 C, against guard 1 at 9141 s, peak 807 C). The mechanism is the known residual risk of section 6/12: a zone whose reading is flat or sliding while the element shows current, with both peers within 35 C (or between them), is not a lone outlier for the relief, in the climb to T_test above 600 C. The small differences (dead element up to +579 s and +8 C, frozen +231 s and +13 C, K4 up to +596 s and 0 C; for example dead element or K4 on the Top zone at 700 C: guard 1 at 164 .. 175 s becomes guard 4 at 655 .. 743 s) are each under one 600 s window in time and are listed in the CSV.
Not a relief effect: with the relief off the sliding and stuck reading rows are also caught late (9 of 27 slide 0.3 rows end at all, 17.3 .. 35.8 ks after the injection, true peak 974 .. 1061 C; 24 of 27 slide 1.0 rows end); the plain guards leave a slow slide largely undetected on this kiln during the heat-up.
Relay (healthy plant nominal and slow x1, wizard settings, fault `KILN_G1AT_RLAT` s after the relay began, 300 and 900 s, 3 zones x 7 faults x on/off = 168 rows, `g1at_faults_relay_*.csv`): relief on = off in every row (state, end second, true peaks, end text).
| fault | rows | run ended | ended by | delay from injection | worst true peak S | not detected |
|---|---|---|---|---|---|---|
| dead element | 12 | 9 | guard 4 drift (> 25 C for 600 s) | 758 .. 1250 s | 945 C | 1 finished, 1 Quick result (relay limit) |
| K4 open | 12 | 12 | guard 4 drift | 742 .. 802 s | 929 C | 0 |
| welded relay | 12 | 12 | guard 3 by current (relay off, element current) | 123 .. 771 s | 965 C | 0 |
| pulled | 12 | 12 | guard 4 drift | 600 s | 957 C | 0 |
| slide 0.3 and 1.0 C/min | 24 | 0 | | | 933 C | 24 (relay ends first and takes the slid data: gains stored) |
| stuck (exact) | 12 | 7 | guard 7 (frozen, 600 s) | 599 .. 600 s | 953 C | 5 (nominal plant, low half-cycle duty 0: the frozen timer resets) |
These relay-phase detection gaps (slide, stuck on the nominal kiln, a dead element late in a short relay) are NOT caused by the relief (identical with it off); they are only recorded.

### 4. Recommendation (not implemented)
1. The relay path: nothing to pass and nothing to exclude. The relief is unreachable there (the swing branch owns the relay), so passing peer setpoints, an on/off array or a real rail would only change dead code. Leave as is.
2. The autotune heat-up: the relief is active (it is the executor) and in this measurement it buys nothing and costs detection. Healthy: 0 trips in 108 heat-up rows (48 rows + 60 grid cells) with the relief off, so it is not needed on the slow tubed kiln at wizard settings (bootstrap gains kp 0.01 .. 0.06). Faults: it delays a stuck or sliding reading above 600 C by up to 9000 s and 291 C. Recommend **excluding the autotune executor run from the relief** (a flag on `thermal_guard_input_t` set by the executor while an autotune run is active, relief returns false). Hold this against the earlier firing rows of sections 9 to 12 (the relief is needed for a FIRING with stored gains; the autotune has no such rows: bootstrap gains and no feed-forward).
3. The sims: give the autotune guard mirrors the executor's relief inputs (`ct_g4_threshold_a`, peer setpoints) or document that they cannot see the relief.
Proposed wording for KNOWN_ISSUES (not applied): "The all-zones autotune's heat-up inherits guard 1's current-sensor relief. On a slow tubed kiln the relief is never needed during the heat-up (0 guard trips in 108 rows without it) and delays the end of a stuck or sliding reading above 600 C by up to 9000 s (true peak up to 291 C higher). The relay phase does not reach the relief (relay swing check)." Proposed SAFETY_CASE note: "Guard 1 relief is not part of the autotune's protection: the relay phase never evaluates it, and in the heat-up it is a firing-only mechanism."

### 5. Not run
Real kiln and any hardware; the single zone autotune (STEP method has guard 1 without relief); the engine's real heat-up (Q4 back-off, hold-now detector, arrival cap, ramp assist stretch differ from the 300 C/h profile used; the profile is a stand-in on the real executor); fault rows at other injection times in the relay (only 300 and 900 s) and at a Top element under 0.70; a stuck reading below 600 C (the relief is unavailable there by its own gate); candidate 2 / 3 builds (none made); the full host tier (re-run on the final tree: `sim_at_m1` 5384 / 5384, `sim_at_e3q` 4464 / 4464 (alone; it timed out at the 300 s tier limit when built and run next to two other builds), `sim_tube_study` 301 checks 0 failed; `sim_realexec` self-check all passed in the patched build).

### 6. RLDEAD: a dead element in the relay phase (2026-12-29, host-simulated, not kiln-verified)

Found by the ONESETUP review (`onesetup_review1.md`, "Older, not this package"): on stock settings a heating element that dies during the relay phase of the all-zones autotune can still end DONE with a FULL result, because four settled cycles can finish before guard 4's 600 s drift period. Rows reproduced on `sim_tube_study` (`KILN_TUBE_PART=ownerreal KILN_G1AT_ATONLY=1 KILN_G1AT_RLFAULT=dead:<zone 0-based>:0 KILN_G1AT_RLAT=<s>`; scan drivers and data `docs/sim/data/rldead/`):

| row (fault 900 s into the relay) | stock end | stored result of the dead zone | healthy run |
|---|---|---|---|
| fast kiln, zone 1 | DONE 829 s after the fault, relay measured, FULL 1/1/1 | Kp 0.0233, Ti 250 s | Kp 0.0210, Ti 244 s |
| own3 kiln, zone 2 | DONE 1179 s after the fault, FULL 1/1/1 | Kp 0.0142, Ti 440 s | SKIPPED, Kp 0.0067, Ti 13258 s |

**Scan** (`faults_stock.csv`): dead element in each zone x 5 fault instants (300 s, 40 %, 70 % of the healthy relay, 250 s and 30 s before its end; the last is inside the closing edge and the verification wait) x nominal, fast, slow, own3, one zone, slow bottom 1000 C, slow bottom 1100 C (bottom bias 0.06, 33000 J/C) x with and without current sensors = 190 rows each. On stock the run still ends DONE with a result for the dead zone in 19 rows of the 7 kilns (fault 210 to 2459 s before the end; fault_to_end under 30 s is the healthy measurement and is not counted): fast 8, nominal 4, own3 4 (all zone 2), slow bottom 1000 C 2, slow bottom 1100 C 1, slow and one zone 0. Without any rule 2 of the fast rows (zone 2 and 3 dead at 300 s) end DONE with a Quick result from the relay limit ("901 C is over the relay limit"). The stored numbers of the rows that ended DONE differ from the healthy ones by -3 % (Kp 0.0223 against 0.0215, Ti 232 against 240 s; nominal zone 1, 230 s before the end) to a third (nominal zone 3, 580 s: Kp 0.0085 against 0.0255, Ti 620 against 240 s).

**Rule (built, `autotune_engine_allzones_relay.c`; the author's first limits were replaced in the review of 2026-12-29).** The run ends not DONE, names the zone and leaves no result when:
- **the reading** (`az_rl_dead_zone`, judged once where the relay would finish, on the four whole cycles the fit uses): the zone's cycle mean fell from the first to the last cycle by more than `AZ_RL_FALL_BASE_C` 3.5 C + `AZ_RL_FALL_SWING` 0.35 x the zone's own swing (mean peak to peak of the four cycles), **and** at least `AZ_RL_FALL_LAST` 0.15 of that fall came in the last cycle. A settled relay repeats its cycles, a zone without its heater cools through them; a reading that stepped down once and stayed does not keep falling. Text: "zone 2: element weak or dead, or thermocouple moved (reading fell 6C): no result". **A zone whose own sensor shows that its element works is not judged by its reading** (second review): the sensor showed current earlier in the run (`ct_live_run`) and, within the last `AZ_RL_CT_ALIVE_S` 10 relay-on seconds, read at least `AZ_RL_CT_KEEP` 0.80 of the highest current it read in this relay phase. No stored normal current is used. A missing or stale sample counts neither as current nor as no current.
- **the zone's own current sensor** (`az_rl_no_current_slot`, asked in `az_rl_end_run`, the one place every exit with a result passes: finished, relay limit, kiln limit, period too short, store full, 16 h cap): the relay was on for `AZ_RL_CT_NONE_S` 60 s without current at guard 4's absolute floor (1.5 A; no stored normal current, no ratio), on a sensor that showed current earlier in the run (`ct_live_run`). A sensor that never worked, a shared, summed, uncalibrated or stale one is no evidence. A relay pulse is at least 10 s and link data at most 3 s old, so a healthy pulse always clears the count.
- With fewer than five rising edges in the store the reading test does not run; the relay fit fails on the same condition, so no measured result exists there either.
- Not used, measured and dropped: the mean level against the test level, the amplitude ratio of the cycles, the fall against the other zones' (a healthy fast kiln at 800 C reaches 9 C there), the zone's fitted gain against its model (0.3 to 10 dead, 0.7 to 8 healthy).

**Why the first limits were replaced.** They were a fall over 5.2 C and over 0.4 of the swing, and a no-current count on any usable sensor. Measured on 380 stressed healthy runs (`cycle_means_stock.csv`, 10 kilns: supply sag 6 and 14 %, room 20 C colder, one thermocouple 5 or 8 C lower from one moment on, thermocouple drift, dropouts of 5 and 12 s, noise 2 and 4 C, heater windows 30 to 300 s, test levels 500 to 1100 C, power x0.6 to x1.3):

| quantity | first limits | now |
|---|---|---|
| stressed healthy runs refused | 13: 12 with one step of 5 or 8 C (own3 zone 3, the owner kiln's top reading, among them), 1 drifting thermocouple | 1: the thermocouple drifting 0.3 C/min for the whole relay |
| nearest healthy run without a thermocouple fault | 0.38 of 0.40 of the swing (fast kiln, 800 C) | 0.70 of the limit |
| dead rows that change the stored gains by more than 7 % | from 5.34 C against 5.2 C (own3 zone 2, 435 s Ti, Kp x2.0) | from 1.30 of the limit; last-cycle share from 0.21 against 0.15 (steps: at most 0.12) |
| healthy kiln whose sensor reads 0 A all run | refused | keeps its result |

**Why a working current sensor overrules the reading** (450 runs with sensors, 7 kilns; hits = runs the reading test alone refuses, `ct_evidence.csv`):

| fault, 6 instants per zone | runs / hits | stored gains in the hit runs against healthy | with the rule |
|---|---|---|---|
| one step of 5 or 8 C (healthy kiln) | 180 / 13 (fast 2, own3 6, slow bottom 1100 C 5) | own3 identical; Kp x0.83 to x1.03, Ti x1.00 to x1.06, the same range as the step runs without a hit | keeps its result |
| 75 % element | 90 / 15 (own3 5, slow bottom 1100 C 10) | Kp x0.89 to x1.04, Ti x0.95 to x1.32; one own3 run Kp x1.9 to x2.0, Ti x0.03 to x0.15; slow bottom 1100 C also hold-only sets | refused (current 0.75 of the relay phase's highest) |
| 50 % element | 90 / 18 | Kp x0.92 to x1.23, Ti x0.94 to x1.15; slow bottom 1100 C also hold-only sets | refused |
| 30 % element | 90 / 25 | Kp x0.88 to x1.26, Ti x0.86 to x1.22; slow bottom 1100 C also hold-only sets | refused |

Refusing a late step costs the owner a run of 10 hours or more and protects nothing. A part of the element lost inside the relay phase changes the plant during the measurement, so the result belongs to neither state: it stays refused when the reading shows it. An element that was already weak before the relay phase is measured as it is and keeps its result; the notice about a current that drifted from the normal one tells the user. A thermocouple that slides 0.3 to 1.0 C/min with a working sensor also keeps its result: in the finished runs of the fast and the slow bottom kiln Kp x0.90 to x1.06, Ti x0.95 to x1.17, or the relay fit fails and the zone gets the set of the hold, measured before the fault, or the drift guard ends the run.

**Heater windows of 60 to 300 s** (healthy runs, and a dead element judged by the reading alone at 120 and 180 s; 6 kilns): with a window of 180 s and more, and at 120 s on all but the nominal and the slow bottom 1100 C kiln, the relay phase ends without a fit ("the relay period is too short for the heater window") or in a guard; the hold's own set it leaves there cannot be stored. On those two kilns at 120 s (cycles of 350 to 370 s) the nearest healthy fall is 0.39 of the limit, and every element that died before the last cycle was ended by a guard or by the short period.

**What stays open without a current sensor** (dead element at 8 to 17 instants per zone, 207 runs; on stock 53 of them finished their relay and 2 ended Quick): every run whose stored gains differ from the healthy ones by more than 7 % is refused. The rows that still end DONE store the healthy numbers (own1 and own3 zone 2, whose bounds send them to the hold's own set, and the two fast Quick rows, whose set is the hold's, measured before the fault) or numbers within 7 % of them (a death in the last cycle). They do not tell the user that the element is dead; the next firing's guards do. A step of a thermocouple that falls into the last one or two cycles cannot be told from a dead element and is refused (4 of 20 extra runs with one 8 C step at 45 to 90 % of the relay; the text names both causes).

Pins: the limits, on the nearest healthy and dead rows of every kiln (own3 among them), and every sensor case (never worked, missing, part of the current lost, none) are in `test_autotune_engine_prestart.c` (`test_rldead_rules`). Whole runs of the fast kiln are in `sim_tube_study` (`rldead_default_pins`, alone with `KILN_TUBE_PART=rldead`, about 15 s): healthy with a sensor that reads 0 A all run, with one 8 C step at 1031 s judged by the reading only and with a late 8 C step at 1461 s with a sensor; refused are zone 1 dead at 1203 s with and without a sensor, half of zone 2's element lost at 1031 s and zone 2 dead at 300 s (the relay-limit exit).
