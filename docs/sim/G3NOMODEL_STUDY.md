# G3NOMODEL: guard 3 for a zone that has PID gains but no stored heating model

Measurement plus a recommended rule. No shipped code change: the prototype is patch text under `docs/sim/data/g3nomodel/`, never committed applied.
Host simulation only (`sim_realexec`, the real profile executor and the real SaftyFW guards on the simulated plant); no kiln access of any kind.
Date 2026-12-26. Base `origin/dev` ac4bad81d. Scripts, data, patches: `docs/sim/data/g3nomodel/` (section 8).

## 1. Summary

- **Cause.** A zone with gains and no model gets a PID output of 0.01 to 0.1 at a 60 C/h start. Below the 10 s minimum on-time of the 60 s window that renders the relay OFF
  (`profile_executor.c:2574`, SR-10), so guard 3 sees "heat commanded off" for the whole start while the neighbours' pulses and the plan's own ramp warm the zone at about 1 C/min.
  Guard 3 compares that rise with two constants that know nothing about the plan: 1.0 C/min (rate path, `thermal_guard.c:29`) and 20 C (margin path, `:30`). A 60 C/h ramp IS 1.0 C/min, and
  20 C is 20 minutes of it. With a stored model the feed-forward duty (about 0.17 on this plant, tau / K x ramp rate, an estimate) is above the minimum on-time, the relay pulses, every pulse restarts the window, the CT
  latch (`ct_veto`) is set and the rate path stands down.
- **Present rule, cold start, log-derived gains L without a model (Ln), ownerkiln2 three zones, four loss brackets, 5 seeds:** cone 04, cone 10 and ramp 60 C/h: 60 of 60 trip (guard 3 at 1081 to 4148 s; of
  all 77 present-rule trips, Ln and B together, 40 are rate path and 37 margin path); cone 6, 150, 300 C/h and unlimited: 0 of 80. Stored gains B (no model): 0 of 105 per bracket on nominal, low and high loss; on the
  as-run bracket 15 of 15 slow starts (cone 04, cone 10, ramp 60) plus 1 of 5 cone 6 and 1 of 5 ramp 150. The e3q presets with generic IMC gains (small, large, weak, tube, no-tube, one-zone): 0 of 300 (negative control: the problem needs gains as small as the log's).
- **Recommended rule (G3NM 176): the plan's own rise is allowed.** For a zone WITHOUT a model, while the schedule has a real setpoint, the heat-off window accumulates the plan's rise (setpoint rise, each
  tick capped at 300 C/h). The margin path trips when `reading rise - plan rise > 20 C`; the rate path trips when the span rate exceeds `1.0 C/min + plan rise / elapsed minutes`. Result: 0 of 1000 false trips
  (was 77), a zone with a model byte-identical (70 rows, 0 differences), no weld lost with a sensor; the price is a later no-sensor weld verdict (+30 s to +25 min) and a 25 percent leaky weld at the start
  that is no longer seen without a sensor (section 6). Size: about 25 lines in `thermal_guard.c`, 8 bytes per zone state, 0 bytes `.dram0.data`, `profile_exec_status_t` untouched.
- **Rejected:** wider fixed rate, persistence, "wait for own estimate", "neighbour at any duty": each moves the trip from the rate path to the margin path or leaves the as-run B trips (section 5).

## 2. What guard 3 compares, and why the fallback is wrong (question 1)

Guard 3 runs only while the zone is "heat off": `commanded_duty <= 0 || relay_held_off` (`thermal_guard.c:1166`; the executor sets `relay_held_off` at `profile_executor.c:2574`). It never looks at the setpoint.
Every on-tick (duty > 0, relay not held off) ends the window (`thermal_guard.c`, the `else` after the rate section, and `guard3_span_reset`).

| path | what it compares | threshold | where |
|---|---|---|---|
| current (CT) | current >= `ct_weld_threshold_a` with the relay commanded off, after 30 s fully off, sustained 60 s | 3 A (Pico presence) or 0.5 A | `thermal_guard.c:358-380`, `thermal_guard.h:687-689` |
| margin | reading now minus the reading at the START of the heat-off window, after `off_settle_s` 120 s | 20 C (`:30`); +40 C when a CT seen working reads open | `:1252` |
| rate | slope of the reading over the last three 60 s windows (180 s span), judged at each window close, not decaying, after the rate settle | 1.0 C/min (`:29`) | `:1281-1330` |

Reference without a model, exactly:
1. The rate path's neighbour test (`:1281-1287`): when the other zones' mean duty is at least 0.3 the rise must exceed 0.5 x this zone's own full-power rate; that rate comes from the stored model
   (`profile_executor.c:398`, 0 without `ff_enabled`), so with no model a coupled window can never trip the rate path. With the neighbours under 0.3 duty (any slow ramp) the zone is judged against the bare
   1.0 C/min constant.
2. The margin has no reference at all: 20 C from the window start, whatever the schedule did in between.
3. The rate settle without a model is `GUARD3_UNKNOWN_SETTLE_S` 300 s (`:31`, `:1191`); with a model it is 2 x max(measured first response, dead time), 436 s for L, capped 900 s, falling to 120 s between 600 and 900 C.
   The cold tube lag is about 437 s at 50 C (`:1203` comment, 66 s at 600 C): the no-model settle ends before the tube has finished delivering the heat of the start.

Why this is wrong at a cold start with tubes: the thermocouple tube (60 s declared, first response 137 / 141 / 227 s on the real kiln, cold rate 6 to 7 C/min at full power) delays and smooths what the reading shows,
so a zone whose element is idle still reads the plan's ramp through the neighbours and the walls. Cone 04 and cone 10 start with 60 C/h (1.0 C/min, the constant itself), the stored-gain zone is held off by the
minimum on-time, and nothing in guard 3 is scaled by the plan. The margin trips after 20 minutes of the plan (1900 s measured, margin path) or the rate path at 1.05 C/min (1201 s, one run printed:
`heat commanded off 1200s but temperature rose 7.3C (rate 1.05C/min)`). A real weld at the same moment is 6 to 7 C/min cold.

## 3. What guard 3 catches that nothing else does (question 2)

Measured by switching guard 3 off (G3NM bit 256: every trip path of guard 3, current included) in the fault grid of section 4; the other guards (executor 1, 2, 4, 5, 8 and the RP2040 S1, S2, S3, S9) stay on.
Detection time = first trip of any guard minus the injection second. Ramp 150 C/h to 400 C, hold 1200 s, three seeds, zone 0 (bottom). "Ln" = L gains without a model, "L" = with the model. `-` = no guard ended the run.

| fault | sensor | guard 3 on, Ln (no model) | guard 3 on, L (model) | guard 3 OFF, Ln | guard 3 OFF, L |
|---|---|---|---|---|---|
| welded relay from the start | CT | 85 s (CT) | 865 s (CT) | - | guard 4 2022 to 2029 s |
| | none | 476 s (rate) | 1043 to 1047 s (margin) | - | guard 4 2622 to 2629 s |
| welded relay at 300 C true | CT | 3467 s (CT) | 2747 s (CT) | guard 4 3701 s (zone 2); zone 0: - | guard 4 4076 s |
| | none | 3361 s (rate) | 3273 s (rate) | - | - |
| welded relay at the 400 C hold | CT | 1067 to 1073 s | 649 to 705 s | - | - |
| | none | 1019 to 1075 s | 627 s | - | - |
| thermocouples 0 and 2 swapped, start | CT / none | 3272 to 3361 s / 2442 to 2513 s (margin) | 2078 s / 1425 s (margin) | guard 4 5391 s / 4191 s | guard 4 3994 s / 3394 s |
| thermocouples swapped at 300 C | CT / none | not detected | 6244 s (guard 4) / 4948 s (margin) | - | guard 4 6244 s / 5644 s |
| element at 25 percent stuck on ("heater hotter than commanded") from the start | CT | 85 s (CT) | not detected | - | - |
| | none | not detected on 3 zones (476 s on the one-zone plant, 476 to 536 s on the tube and weak presets, 1 of 3 on the large preset; rate path) | not detected | - | - |

Reading it:
- **Without a current sensor guard 3 is the only detector of a welded relay.** With guard 3 off, 34 of the 40 no-sensor weld and leak cells (six plants, three seeds each) are never ended by anything: the firing goes on with
  an element stuck on. The six that are: guard 4 at 849 s (large preset, leak at 300 C), 1667 to 1760 s (large and weak preset, weld at the start) and 2577 to 2629 s (L three zones, weld at the start and zone 2 at 300 C).
- **With a sensor** the CT path decides (85 s with no model at the start; the model slows it to 865 s because the feed-forward duty keeps the relay pulsing, and each pulse restarts the off-window). Guard 4 is a
  slow second line (20 to 100 minutes) that uses the same CT evidence.
- The Pico does not appear: S1 (absolute) and S2 (75 C over the highest setpoint for 120 s, `safety_guards.c:21`) need a real excursion, S3 (current present with nothing commanded on for 20 s,
  `safety_guards.c:1575-1583`) needs every relay off, and S9 is the K4 contactor. None ended any of these runs (the trips seen with guard 3 off are guard 4 and guard 1 only). Guard 8 (cross-zone) is NOT enabled in this harness (REALEXEC_HARNESS.md); it is not measured here.
- A wrong thermocouple or heater mapping shows as a zone that rises while its own relay is off (or does not rise while on): guard 3's margin catches it first (1425 to 2513 s no sensor), guard 4 / guard 1 later.
- A zone that runs with the plan is not a fault to guard 3: the weld at 300 C on three zones is seen 45 to 58 minutes after the injection even with a sensor, because the neighbours are shut off and the lagging
  bottom zone's PID keeps asking for heat (commanded duty 0.5 to 0.7 with 14 A flowing, relay-off stretches of 18 to 38 s inside each 60 s window, shorter than the 30 s wait plus 60 s sustain). That is an existing gap (G3WELD-NOCT's with-sensor cousin), not made worse here.

## 4. Method (question 4)

Harness: `sim_realexec` with the patches of section 8 (two scratch edits to `sim_realexec.c`: `RX_PRESET` / `RX_SENSOR_TAU`, `RX_FAULT=swap`, `RX_WELD_FRAC`; the plant, the real executor, the Pico guards and the CT feed as
`docs/sim/REALEXEC_HARNESS.md`). Noise 0.3 C, heater window 60 s, minimum on 10 s, max ramp 300 C/h.

False-trip matrix (`scripts/g3nm_false.py`, 11 000 rows in `results/false_trips.csv`): ownerkiln2 (variant 4) three zones at nominal / low / high / as-run loss with gain sets Ln and B, one zone nominal with Ln and B (each without
a model); e3q presets small (`size_90min_3z`), large (`size_6h_3z`), weak (`size_3h_3z_pwr0p7`), tube (`size_3h_3z`, 60 s sensor), no-tube (same, sensor 2 s), one-zone (`size_20min_1z`) with generic IMC gains
(Kp = 0.4 tau / (K L), Ti = 0.3 tau, no model). Profiles: cone 04, cone 6, cone 10 (the h10 programs) and ramps 60 / 150 / 300 C/h and unlimited (a jump) to 400 C with a 20 minute hold. Starts: cold and
200 C. Five seeds (reading noise and supply). First three simulated hours of every row (the false trips of this problem all come within 70 minutes).

Fault matrix (`scripts/g3nm_fault.py`, 1590 rows in `results/faults.csv`): welded relay of zone 0 at second 5, at 300 C true and in the hold; zones 1 and 2 at 300 C; a 25 percent leaky weld (`RX_WELD_FRAC`); thermocouples of zones 0 and 2 swapped
at the start and at 300 C; with and without CT; plants ownerkiln2 Ln three zones, L (model) three zones, Ln one zone, presets tube / weak / large; three seeds. Identity (`scripts/g3nm_ident.py`): model rows with every candidate bit on.

Not clean in this harness (stated, not hidden): (a) `RX_START_C=200` on the ownerkiln plants ends every row on guard 1 at about 735 s in every mode (350 of 350; all nodes start at 200 C including the walls, the kiln cools 5 C/min; a
harness artifact, e.g. 735 s, the same with the present rule), so the 200 C start is only a result on the presets (0 trips in every mode); (b) the hot cone 6 hold rows did not reach the injection (Ln runs 20 h without reaching the hold, L ends on guard 1 or
finishes first) so "weld at the cone 6 hold" is not measured; the 400 C hold is; (c) the leaky weld is the only partial-power fault; (d) presets use my gains, not an autotune result.

## 5. Candidates (question 3)

G3NM is a bit mask in the scratch build (0 = production). Every rule acts only for a zone without a model (`full_power_rate_c_per_min == 0`), so a zone with a model cannot change.

| bits | rule | needs | false guard 3 trips (11 plants, 1000 runs, cold + 200 C) | verdict |
|---|---|---|---|---|
| 0 | present | - | 77 (own3 Ln 60, own3 B 17) | the problem |
| 2 | rate threshold x2 below 600 C | - | 77 | moves the trip to the margin path (1901 s), no cure |
| 4 | neighbours count as coupled from 0.02 duty | - | 77 | same |
| 8 | persistence: 10 consecutive rate verdicts | 1 byte | 77 | same (the margin path is not rate based) |
| 1 | rate path waits until the zone has been on once ("own estimate") | 1 bit | 77 | same; the margin still trips |
| 16 | rate threshold + 1.0 x plan rate over the window | setpoint at window start | 77 | the margin still trips |
| 32 | margin + 1.0 x plan rise | same | 45 | the rate path still trips (Ln) |
| 65 | margin and rate wait for the zone's own first on-pulse | 1 bit | 17 (B as-run) | rejected: leaves B; a weld at the start is never judged until the zone has pulsed (no sensor: 9575 s on Ln, 0 of 3 on the tube preset) |
| 49 | 48 + wait on the rate path | 1 bit + setpoint | 0 | no gain over 48, margin weld at start 2183 s instead of 596 s |
| **48** | **rate threshold + plan rate, margin + plan rise (both, uncapped)** | setpoint at window start | **0** | works |
| **176** | **48 with the plan rise accumulated per tick, each tick capped at 300 C/h** | 8 bytes | **0** | **recommended** (same numbers as 48; the cap stops a setpoint step from opening the margin) |

Size of the allowance: `scripts/g3nm_ksweep.py`, Ln and B cold, cone 04 / cone 10 / ramp 60 / ramp 150, 5 seeds, plus no-sensor weld at the start and at 300 C (`results/ksweep.csv`):

| K (x plan rise and rate) | 0 | 0.25 | 0.5 | 0.75 | 1.0 | 1.5 |
|---|---|---|---|---|---|---|
| false trips Ln (of 20) | 15 | 15 | 10 | 5 | **0** | 0 |
| false trips B (of 20) | 0 | 0 | 0 | 0 | 0 | 0 |
| weld at the start, no sensor (s, ownerkiln2 Ln three zones) | 476 | 476 | 476 | 476 | 596 | 9575 |
| weld at 300 C, no sensor (s) | 3361 | same | same | same | 3361 | 3361 |

K = 1.0 is the smallest tested value with no false trip and it has no margin to the cliff (0.75 still trips 5 of 20); K = 1.5 almost loses the weld at the start. The rule is exactly "the zone may rise as much as the plan asked,
plus the usual 20 C and 1 C/min".

By profile (present rule, all plants, `results/false_trips_tables.md`): cone 04 25 of 160, cone 10 25 of 100, ramp 60 25 of 160, cone 6 1 of 100, ramp 150 1 of 160, ramp 300 and unlimited 0; candidate 176: 0 in every row.

## 6. Cost of the recommended rule (G3NM 176 against present)

No-sensor detection of a welded relay in a zone without a model (CT rows unchanged except the swap):

| row | present | rule 176 |
|---|---|---|
| ownerkiln2 Ln, zone 0 at the start | 476 s | 596 s |
| zone 1 at 300 C / zone 2 at 300 C | 545 s / 1636 s | 1054 s / 3150 s |
| one zone, at the start / at 300 C | 376 s / 394 s | 476 s / 604 s |
| tube preset: start / 300 C | 200 s / 456 s | 235 s / 606 s |
| weak preset: start / 300 C | 230 s / 1627 s | 322 s / 2332 s |
| large preset: start | 236 s | 309 s |
| thermocouples swapped at the start, Ln, none / CT | 2442 s / 3272 s | 2558 s / 4187 s |
| 25 percent leaky weld at the start, no sensor | 476 s on one-zone, tube, weak, 1 of 3 large | NOT detected |

Worst added delay 25 minutes (zone 2 at 300 C, 1636 to 3150 s, 25 minutes of a 150 C/h plan). A hold (zero plan rise) is unchanged: the 400 C hold rows are identical. The leaky weld at the start is physically the
neighbours' ramp: 25 percent of the element is about 1.5 C/min, below 1 + 2.5 at a 150 C/h plan, and the rows that "detected" it at 476 s were the same rate path that false-trips the stored-gain zone. With a sensor it is caught at 85 s as before.
Zones with a model: 70 rows (L and L one-zone, four brackets, five profiles, no fault / weld / swap), `G3NM=0` against `G3NM=255`, whole stdout compared with the wall clock token removed: 0 differences (`results/identity_rows.txt`).
The identity test can see a change: the same rows with Ln differ (cone 04 trips at 1201 s present, finishes with the rule).

## 7. Recommendation (question 5)

Adopt candidate 176. Constraints of the owner checked one by one:
- *PID constants required to start*: unchanged. *Autotune with wizard settings only*: the rule is off for a caller without a real setpoint: the single-zone engine sets `no_setpoint` for STEP (its `setpoint_c` tracks the reading plus a headroom, an allowance
  from it would disable the margin) and a constant setpoint for RELAY (`autotune_engine.c:572-584`); the all-zones relay phase passes a constant `t_test_c` (`autotune_engine_allzones_relay.c:925`). Production code must test `!in->no_setpoint` (or take an
  explicit input flag set by `guard3_fill_input`), not rely on the constant setpoint. The e3q autotune host test was NOT run with the rule (not measured).
- *Momentary thermocouple drop never faults / one thermocouple keeps the firing*: untouched (no new trip path, only a larger allowance on two existing ones).
- *No stored normal current as a ratio*: not used. *Real faults not relaxed*: they are, for a zone without a model, by the plan's own rise only; a hold, a cool and a weld in a zone that is above its plan are unchanged; the losses are listed in section 6.
- *One-zone kilns*: the one-zone plant (own1, Ln and B) had no false trip in the first three hours in any mode its no-sensor weld delay is +100 to +210 s.

Size and cost (not built, not measured on a target):
- `thermal_guard.c`: about 25 lines in the heat-off branch (the per-tick allowance; the margin comparison `delta - allow > margin`; the rate threshold `rate_cfg + allow / elapsed_min`; the gate `full_power_rate_c_per_min <= 0 && !no_setpoint`). The prototype is `docs/sim/data/g3nomodel/g3nomodel_proto.patch.txt` (it carries the dead candidate bits; the production form is bit 16 + 32 + 128 only).
- State in `thermal_guard_state_t`: `allow_c` and `sp_prev_c`, 8 bytes per zone (the prototype's other new fields are not needed). The executor's three states sit inside `s_exec` (`EXT_RAM_BSS_ATTR`, `profile_executor.c:104`, PSRAM);
  the autotune engines' own `thermal_guard_state_t` instances are internal bss, +8 bytes each. **`.dram0.data`: 0 bytes** (no initialised statics, the constants are `#define`); `.dram0.bss` at most +8 bytes per autotune instance
  if those are in internal RAM; `profile_exec_status_t` (pinned 1808 B, `test_profiles_http.c:697`) does not change because the allowance is not published. Flash: well under 300 bytes (unmeasured; check `check_kilnfw_dram_bss_budget.py` on the target build).
- A start warning ("no stored model: a slow start can stop on a heat-off alarm") would cost nothing and fix nothing (the firing still ends); recommended only as an addition, not instead.
- Tests to write when built: the unit test of the allowance (a heat-off window that follows a 60 C/h setpoint does not trip with and does trip at +21 C over it; a model zone unchanged; `no_setpoint` zone unchanged), the sim row (Ln cone 04 cold must not trip), and
  a `test_thermal_guard` negative test via `tools/negtest.ps1` on the allowance line.

## 8. Not covered, and files

Not covered: the e3q autotune host test and any change to the autotune bring-up with the rule; setpoint steps in the plan (the cap is argued, no row has a step); a real target size (`.dram0.data` / bss are the source-level reading above);
the cone 6 hot hold weld; welds above 300 C in the three-zone no-sensor rows (G3WELD-NOCT's data stands); 200 C starts on the ownerkiln plants (harness artifact); gains from an actual autotune on the presets; zones 1 and 2 as the injection
zone at the start; more than 5 seeds.

Files under `docs/sim/data/g3nomodel/`:
- `g3nomodel_proto.patch.txt`: scratch patch to `thermal_guard.c/.h` (the candidate bits; bit 256 = guard 3 off, used only in section 3). `g3nomodel_harness.patch.txt`: scratch patch to `sim_realexec.c` (`RX_PRESET`, `RX_SENSOR_TAU`,
  `RX_FAULT=swap` with `RX_SWAP_WITH`, `RX_WELD_FRAC`). Apply both in a scratch copy, build `sim_realexec` with `firmware/KilnFW/App/test/build_host_tests.ps1 -Only sim_realexec -OutDir <scratch>/build` (heavy build slot). Never commit them applied.
- `scripts/`: `g3nm_lib.py` (runner), `g3nm_gen.py` (gains and profile files into `<G3_ROOT>/g`, from `docs/sim/data/logtune2/gains`), `g3nm_false.py`, `g3nm_fault.py`, `g3nm_ksweep.py`, `g3nm_ident.py`, `g3nm_agg.py` (tables).
  `G3_ROOT` (default `C:/wt/g3nomodel_scratch`) is the scratch folder with `build/` and `g/`; `G3_EXE` overrides the exe.
- `results/`: `false_trips.csv`, `false_trips_tables.md`, `faults.csv`, `faults_tables.md`, `faults_guard3_off.csv`, `ksweep.csv`, `identity_rows.txt`.
