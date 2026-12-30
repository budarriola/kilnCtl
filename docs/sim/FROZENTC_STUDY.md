# Frozen-thermocouple detection study (frozentc) - record

Status: CLOSED, nothing in production. Candidate P (probe to the duty rail) was built, then dropped by ruling and removed. What stays is the
env-gated study harness (`firmware/KilnFW/App/test/ftc_study.h`, `sim_tube_study.c`, `KILN_TUBE_PART=frozentc`, default off) and this record.

## Why P was dropped
After rebasing onto the window-average gate (6f62c974c) P changes no real-rate row and worsens two half-power rows:
- small_tau30 half-power hold: overshoots to 1079 C true against 1020 C (3 probes before the injection, guard 3 runaway at 48 s).
- size_90min_3z: the fault is caught 1500 s later (2624 s against 1124 s).

## Attribution: the mid-ramp rows were closed by the gains, not by the gate (real rate, P off)
2x2 over {closing-tick gate, window-average gate} x {gains of c1ec91253, gains of ef61298e5}. Closing-tick versus window-average gives identical
results at equal gains; the change is the autotune-time gains (bare Kp 0.0116 / Ti 14446 s old, Kp 0.0288 / Ti 265 s new; tube Kp 0.012 / Ti about
14000 s old, 0.0257 / 332 s new).
- Old gains, window-average duty in the tripping window 0.869-0.870 (just over the 0.85 gate): bare 300 C ramp guard 1 at 23722 s (771 C true),
  bare 100 C guard 3 at 14574 s (397 C), bare 250 C guard 3 at 22166 s (701 C), tube 300 C at 21604 s (746 C), tube 100 C 13747 s, tube 250 C 21135 s.
- New gains: bare 300 C 866 s (345 C), 100 C 977 s (156 C), 250 C 905 s (297 C), 1150 C 1031 s; tube 300 C 951 s (348 C), 100 C 1379 s, 250 C 1259 s.
  Window-average duty 1.000 in every tripping window.
- Robustness on the window-average gate: half gains 870-1417 s, double gains 696-1260 s, nothing later than 1800 s. Placeholder PID (kp 0.0371,
  ki 0.0001): bare 325-379 s, tube 68-401 s but with false guard 1 trips before the injection (7 in the 300 / 1150 / 250 rows, 1 in the 100 row).

## Open part: noisy frozen 1200 C hold (G12-01)
New gains, window-average gate: bare Pico S2 at 5553 s (1227 C true, tripping zone mean duty 0.000 over 300 s, 0.254 over 900 s), tube guard 3 at
5422 s (1240 C true, 0.482 over 900 s). Old gains: bare 7961 s (1200 C). The pre-g12 guards stopped at 1195-1197 C in 456-1116 s. The duty at the
trip is low because the integrator has wound down, so no duty-gated guard sees it.

## Placeholder PID, tube, plain 1200 C hold 1 h, window-average gate
Seven false guard 1 trips (1740, 2326, 2962, 3575, 4176, 4777, 5378 s; zone 2 once, then zone 1). First trip: window-average duty 0.865 over 300 s,
0.722 over 900 s, last tick 1.000. The later trips sit at 0.87-0.95 over 300 s. With the autotuned gains the same row has no false trip.

## Shadow candidates for the hold rows (statistics only, not built)
D: duty divergence (zone A mean duty rises by dA over the last W/2 against the first W/2 while the other zones' mean falls by dP, all zones within 5 C of
setpoint and under 2 C net over W). Value is min(dA, -dP). E: wind-up without response on one zone (mean duty rise over W, reading change under 1 C,
error not shrinking). Shadow values over W = 10 / 15 / 20 min:
- Noisy frozen 1200 C hold, D: bare 0.030 / 0.039 / 0.051, tube 0.011 / 0.005 / 0.004 (dA 0.011 / 0.005 / 0.004 limits). The 1150 C rows never gate in
  (D undefined, the zone is not within 5 C of its setpoint). Exact-frozen, dead element, K4 open, TC detached and TC short rows: D never gates in.
- Healthy rows (real and stock rate, 1 h and 6 h holds, cone 6 / 10, half-power presets): D max 0.005 (gated in only in plain holds and cone 10); the
  value is negative (-0.024) in the tube cone 10 soak. So margin is 10x bare and 1-2x tube at best; the tube row is not separable by D.
- E, noisy frozen: bare 1200 C 0.054 / 0.080 / 0.107, 1150 C 0.098 / 0.065 / none; tube 1200 C 0.073 / 0.108 / 0.141, 1150 C 0.123 / 0.088 / none.
  Healthy E max 0.43 (small_tau30 half-power hold, W 15), 0.137 (W 20), 0.111 (tube cone 10), 0.081 (size_90min_3z). E is not separable.
- Detection by grid (bare, W 15): E 0.05 fires at 824 s / 1198 C on the 1200 C hold and 821 s / 1172 C on the 1150 C row, and also fires on a healthy
  half-power row (size_3h_3z hold, 329 s / 988 C); D fires at no grid value 0.05-0.30 on any noisy row. No mains sag exists in the harness.
- State: D needs per-zone ring of duty means (about 2 x float per zone per half window, 8 B per zone) and needs 2 or more zones; E works on one zone
  alone (same 8 B). Neither candidate has a usable constant: D is blind where it counts (tube), E fires on healthy weak-zone plants.

## Candidate F: zero duty at a hold with the reading at setpoint (shadow, negative result)
Idea: a zone that holds its temperature on no power is heated by a hotter neighbour. Statistic: setpoint flat 10 min, reading within 3 C of the setpoint and
not falling more than 1 C over W (W = 5 and 10 min), window-average duty at or below f (0.00 / 0.02 / 0.05), kiln with two or more zones; the relative form is
the zone's average divided by the mean of the others. A relaxed form (reading may sit any amount above the setpoint) was run as well.
- Faults, real rate, autotuned gains: F never fires at any f, any W, bare or tube, strict or relaxed. Noisy frozen 1200 C hold: lowest average duty of any
  zone that qualifies 0.610 / 0.613 (bare, W 5 / 10, zone 1, relative 0.70) and 0.600 / 0.601 (tube). The 1150 C rows end by guard 1 at about 1000 s,
  before any 10-minute flat setpoint, so F is never evaluated. Exact frozen, dead element, K4 open and half-power 1200 C holds: F does not fire (lowest
  0.67-0.78; K4 open never qualifies).
- Why: the premise does not hold in the sim. During the flat hold every zone keeps a duty of about 0.6 or more. The 0.000 duty of the stuck zone seen at the
  Pico trip is the cool-down after the hold: at the Pico trip the setpoint has already fallen (1190 to 1107 C over the last 10 min), all three zones sit
  at zero duty, the stuck zone reads 1198 (frozen) and its true value is 1227. The stuck zone is not named by "highest duty" either (zone 1 is the lowest
  during the hold, the stuck zone is not the extreme).
- Healthy rows: lowest qualifying average duty 0.027 (real rate, tube cone 10 hold), 0.033 (stock rate), 0.019 (placeholder PID), relative 0.25 / 0.23 / 0.13-0.17,
  at W 5; at W 10 0.069 / 0.072 / 0.069. So F with W 5 and f 0.05 would false-fire on a healthy cone 10 soak; the "within 3 C and not falling" condition is
  not enough there (a zone legitimately idles on soak heat). Half-power presets never qualify.
- Overshoot first minutes: the cone 10 minima are those soak minutes; they pass at W 10 and f up to 0.05 (margin 0.069 against 0.05, about 1.4x), which is
  too thin to ship and detects nothing anyway.
- State: per zone one float sum, one elapsed counter and a setpoint-flat timer, about 16 B per zone. Needs 2 or more zones.
- Guard 3 on the tube row (noisy frozen 1200 C hold) is the same physical event caught at 5422 s with the true temperature 1240 C; F gains nothing in time or
  temperature because it never fires.

## Guard 1/2 window for a tube with no stored model (measured with a harness override; built afterwards as the 600 s floor)
Measured with a harness override (the climbing window floor set to 600 or 900 s only for a tube declared and no stored model, placeholder PID), real rate:
- Placeholder-PID tube plain 1200 C hold 1 h: false guard 1 trips 7 (300 s) -> 0 (600 s) -> 0 (900 s). All healthy tube rows: 0 false trips at 600 and 900 s
  (28 false-trip lines at 300 s in the same run set).
- Faults, tube, delay of the guard 1 trip in seconds after the start (300 s / 600 s / 900 s window): dead element 1200 C hold 331 / 631 / 899 (900 s: guard 4
  drift); half power 1200 C hold 331 / 631 / 931; dead element 600 C 273 / 573 / 873; K4 open 600 C 228 / 437 / 561; noisy frozen 300 C ramp 85 (a false
  trip before injection) / 685 / 685; noisy frozen 1150 C 401 / 701 / 1001; noisy frozen 250 C 68 / 668 / 968; noisy frozen 100 C 371 / 717 / 417; exact frozen
  300 C ramp 385 / 599 (guard 7) / 599. Noisy frozen 1200 C hold unchanged (Pico S2 5584 s, 1244 C true). The true temperature at the trip moves at most
  about 30 C (half power hold 1188 -> 1187 -> 1186 C; dead element hold 1167 -> 1158 -> 1150 C).
- Bare placeholder rows are byte-identical (same table hash) and the half-power presets are unchanged (they carry a model).
- Where the window is chosen: `thermal_guard.c:16` (`PROGRESS_WINDOW_S` 300), picked at `thermal_guard.c:574-578` (guard 1 climbing branch: explicit
  progress window, then wrong-dir window, then 300 s); a model floor lifts it at `thermal_guard.c:598-600` (`climb_window_floor_s`), derived by
  `thermal_guard_derive_climb_window_floor_s` (`thermal_guard.c:90`, bounded by `CLIMB_WINDOW_FLOOR_MAX_S` 900 s at `:88`) and passed per tick at
  `profile_executor.c:2450`, where `ff_enabled == false` makes it return 0.
- A production change would touch `profile_executor.c:2450` (when no model and a tube is declared, pass a floor of 600 or 900 s), the derive helper or a
  sibling in `thermal_guard.c` with its host test, a test for the no-model tube case and one for the bare case staying unchanged, and the docs. Cost: guard 1
  on a tube without a model is 300 to 600 s slower on dead element, K4 and half power.

## Historical: candidate P (removed)
Probe: X 10 C, N 15 min, Y 1 C, 960 s limit, early end at +3 C on a one-minute mean, 150 C reading floor, one zone at a time. Details below are from the
phase 2 build; production code and tests are gone, the harness copy (`KILN_FTC_P=1`) remains.

## Problem

A thermocouple that sticks with small noise (a noisy-frozen reading) while its zone runs below the duty rail is never judged by guard 1 or 2: both judge a
window only when the closing-tick duty is at 0.85 of the rail, and the ramp lock / auto-stretch hold the schedule for a lagging (frozen) zone so its duty stays
under the rail. At the real kiln's heating rate (`KILN_TUBE_CTOT=66000`) guard 1 stopped such a ramp only at 746-771 C true (G12-01, `GUARD12_STUDY.md`).
Constraints: a momentary drop of up to 15 s must never fault; a running firing is never aborted while one TC works; no decision uses the stored normal current
as a ratio; per-zone CTs may be absent; a wizard-only kiln has no zone model.

## Method

`sim_tube_study` (parts `frozentc`, rows pinned in the default run, `KILN_TUBE_PART=faults`), bare kiln and tubed kiln, stock rate and real rate. Candidates:
P (probe to the rail), M (energy balance), R (response correlation). Production P runs in the sim through `ftc_study.h`, which calls the production state
machine (`probe_step`); the sim is a mirror of the executor, not production code, so the executor glue is covered by `test_profile_executor_prestart.c`.

## Candidate P

When a zone's reading is at least X = 10 C under its commanded setpoint, its reading rose less than Y = 1 C over N = 15 min (one-minute block means), its mean
duty is under 0.85 of the duty rail in force and the reading is at least 150 C, the zone is commanded to the rail (the boot-PI cap counts as the rail). A zone
whose thermocouple is alive follows the rail and the probe ends early when the one-minute mean reading has risen 3 C; a frozen one does not move, the zone
sits at the rail, and guard 1 judges it at the rail with its own rule (the verdict is guard 1's existing abort). During a probe the zone's PID is not stepped
(integrator, terms and feedforward state keep their values; the derivative is re-based on resume), one zone probes at a time.

Never probes: during autotune of any kind, while paused, in a segment whose setpoint is falling, a zone in ride-through or with a held reading
(accumulation suspended, nothing counted, nothing reset), an on/off zone, a monitor-only zone, a heat-blocked zone, a bang-bang zone. Every piece of probe
state resets at run start, resume, segment change, ride-through entry and exit, and every terminal state (each path is a prestart test).

### Why 960 s

Guard 1's progress window restarts when the duty falls below PROGRESS_DUTY_MIN 0.5, the window is 300 s by default and the climb floor from the model
`dead+tau` is clamped to 120..900 s (CLIMB_WINDOW_FLOOR_MAX_S 900). A 600 s probe never trips: the window closes after the probe (needed 12 probes, 15169 s).
960 s covers a full 900 s window.

### Why the early end (+3 C on a one-minute mean)

Without it a healthy `small_tau30` hold overshoots to 1356 C during the probe and trips guard 5. A live zone that follows the rail ends the probe after two to
three minutes.

### Why reading >= 150 C

Below 150 C the tube lag (437 s cold) makes a flat reading normal, and a cold plant at the first ramp would probe itself. Cost: a reading stuck under 150 C is
never probed; the measured row (real rate, noisy frozen at 100 C in the first ramp, probe on and off, identical): bare kiln guard 3 at 14574 s true 397 C,
tube kiln guard 3 at 13747 s true 395 C. The constant is not changed.

## Results (real rate, P at 10 C / 15 min / 1 C, 960 s, early end 3 C)

Noisy frozen 300 C ramp: bare guard 1 at 1818 s / 382 C true (without P 23722 s / 771 C; before g12 8422 / 445), tube 1826 s / 376 C (21604 / 746; 7204 / 428)
[FINAL]. Noisy frozen 1200 C hold: bare guard 1 at 1124 s after the freeze, 1215 C (was the Pico S2 at 7961 s), tube still the Pico S2 at 6961 s (was 7559 s):
the tube's reading sat 9 C under the setpoint, below X = 10. The 1150 C rows are unchanged (927 / 1111 s). The exact-frozen, dead, K4, TC-out, TC-short
and half-power rows are unchanged. Stock rate: no probe starts in any row, every row bit-identical to P off (a probe may start in the last seconds before a
trip that happens at 965 s).

Healthy real-rate rows: zero false trips, 27 probes in 10 firings, cone deviation <= 0.018, peak S change <= +1 C, durations within 0.04 h except the plain
1200 C hold rows (bare +0.22 h, tube -0.12 h, explained below). A 10 s stick that recovers: no trip, no probe.

Reading stuck within 10 C of its setpoint during a hold: not probed by design (a live zone at the hold setpoint is exactly there); caught by the Pico S2 at
the 1190-1197 C true level, about 7000 s after the freeze (rows above).

### Plain 1200 C / 1 h hold duration (+0.22 h bare, -0.12 h tube)

Traces (`KILN_FTC_TRACE`): probes are short (two to three minutes each, early end), zones 0 and 1 at about 15300-15660 s and 17700-18000 s (bare), similar in
the tube. Hold arrival (dwell start) shifts by only +53 s (bare) and +132 s (tube). The run-end difference comes from the programmed-cool tail after the hold
(500 C/h cool outrun by natural cooling): tail after hold, P off, bare 8217 s vs P on 8949 s; tube 7537 s vs 6998 s. Baseline sensitivity with P off: changing
the noise sigma from 0.298 to 0.302 moves the tail after the hold across 7078-8217 s, the dwell time by about 200 s and the run end by about -0.4 h to +0.2 h.
So the two deltas sit inside the spread that a 0.002 change of noise sigma produces with P off. Not chased further (coordinator ruling).

### Integrator freeze (sim, production PID state)

In the healthy real-rate rows that probe (bare 4 probes, tube 5), the probed zone's PID integral on the first tick after the probe equals its value on the last
tick before it exactly (max difference 0). The first PID duty after a probe is REPORTED, not pinned: it contains the schedule resuming (the lock that
held the setpoint for the lagging zone releases) and the climb feedforward, so it can differ from the pre-probe duty by more than the proportional change from
the reading (3 of 9 resumes in the bare and tube rows, excess up to 0.42 duty); it is not an integrator bump.

## Limits

- A flat window that spans a segment boundary restarts, so detection can take up to one N (15 min) longer; a plan whose segments are each shorter than 15 min
  never probes. Measured row (real rate, noisy frozen at 250 C, boundary at 265 C, P on): guard 1 at 1809 s bare / 1808 s tube against 1829 s / 1812 s with no
  boundary, i.e. no delay in this row (the boundary was not crossed inside the window).
- A reading stuck within 10 C of its setpoint, or under 150 C, is left to the Pico S2 / guard 3 (G12-01 in `docs/KNOWN_ISSUES.md`).
- The verdict is guard 1's abort. Handing a stuck reading to ride-through is not part of this package.

## Negative results: M and R

M (energy balance: the heat the duty put in against the heat the zone should have stored) separated healthy and frozen rows only by deficit 30-38 C
(healthy) against 43-45 C (frozen), and has no usable model fallback on a wizard-only kiln. R (correlation of the reading with the zone's own commanded duty)
showed no separation between a ramp-lock plateau and a frozen reading. Both dropped.

## Placeholder-PID row (wizard-only kiln before the first autotune)

[FINAL] The plain-1200 tube row fired with the wizard placeholder PID (kp 0.0371, ki 0.0001, no model) false-trips guard 1 ten times at real rate before the
window-average gate (six listed by `print_trips`); the window-average duty of the first tripping zone, the trip count with P off and on, and all ten trips are
filled in after the rebase.

## Budgets

No growth of `profile_exec_status_t` (1800 B) or `thermal_guard_input_t`; about 70 B of static state per zone in `profile_executor.c`; `.dram0.bss` and the
executor stack budget.
