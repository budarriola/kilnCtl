# Thermal Guard Test Matrix

One row per guard: what it catches, how it is provoked deliberately, how long
it should take to trip, how it escalates, and what the operator actually sees.
This is TODO.md 6A.8's third bullet ("a test matrix, written down, one row per
guard"). `docs/PID_CONTROL.md` is the shorter narrative companion to the whole
control/guard stack; TODO.md section 6A remains the authoritative design doc
and change log. If this file and the code
(`App/drivers/control/thermal_guard.c`, `App/drivers/control/profile_executor.c`,
`App/test/sim_plant.c`) disagree, check the code and fix whichever is wrong.

**HARDWARE STATUS**: as of **2026-08-12** the matrix has been walked for the
first time on the real ESP32-S3 bench unit, running a `CONFIG_KILNCTL_SIM_PLANT`
build with the PC joined to the board's fallback AP, injecting faults over
`POST /api/sim` and reading the trip back over `GET /api/profile_exec`. **Four
guards have now tripped on-target: 6, 5, 3, and 1**, each with the observed
time and `fault_reason` recorded in the matrix below. Guards **2, 4, 7, 8 and 9
remain unobserved on hardware** — but for 2, 4 and 7 the reason is now measured
rather than assumed: two further experiments on the same day injected the
physical failures those guards are usually credited with, and **guard 1 fired
first in both cases** (481 s on a frozen sensor, 478 s on a swapped pair of
thermocouples). They are *preempted*, not broken. See "Guard precedence: which
guard actually fires" below.

Two caveats keep this short of "verified on a kiln". First, the plant is
simulated: the trips prove the guard logic, the escalation path, and the HTTP
surface on real firmware, but no thermocouple daughterboard or relay expander
has ever been attached to the bench unit, so no guard has yet seen a real
sensor or a real relay. (Guard 6's earlier 2026-08-11 trip — TODO.md 6A.3, with
no thermocouple attached so every read was invalid; see
`docs/PROJECT_STATUS.md` — remains the only trip caused by genuinely absent
hardware rather than by the sim path.) Second, a host test passing is still
evidence about the *logic*, not about the kiln.

The walk was not merely confirmatory: it **found and fixed a real guard-3 bug**
that no host test had caught — see "What the 2026-08-12 on-target walk found"
below.

Guard 8 (cross-zone plausibility) is a further exception in the other
direction: it was implemented 2026-08-12 and is host-tested both ways, but it
is **disabled until an operator arms it** — its threshold defaults to 0, which
means off, because the number belongs to a measured kiln rather than to the
firmware. It became settable from the zones page the same day and was then
**observed firing on the board at 600 s**, so the mechanism is proven; a kiln
whose field is left at 0 still has no cross-zone protection. See its row below.

## Reading the `fault_guard` number

`/api/profile_exec` reports `fault_guard` as the raw `thermal_guard_trip_t`
enum value, not the guard number. `THERMAL_GUARD_TRIP_NONE = 0` occupies slot
zero, so the numbering shifts by one past the guard numbers used everywhere
else — guard 6 (`SENSOR_INVALID`) reports `fault_guard: 7`, as documented in
TODO.md 6A.3's guard-6 note. Full mapping:

| Enum value | `thermal_guard_trip_t` | Guard |
|---|---|---|
| 0 | `TRIP_NONE` | — (not faulted) |
| 1 | `TRIP_HEATING_FAILED` | 1 |
| 2 | `TRIP_WRONG_DIRECTION` | 2 |
| 3 | `TRIP_RUNAWAY` | 3 |
| 4 | `TRIP_DRIFT` | 4 |
| 5 | `TRIP_MAX_TEMP` | 5 (ceiling) |
| 6 | `TRIP_MIN_TEMP` | 5 (floor) |
| 7 | `TRIP_SENSOR_INVALID` | 6 |
| 8 | `TRIP_FROZEN` | 7 |
| 9 | `TRIP_CROSS_ZONE` | 8 (added 2026-08-12, appended after `TRIP_FROZEN`) |

Guards 5 and 7 therefore do *not* report `fault_guard: 5` / `fault_guard: 7`
meaning "guard 5" / "guard 7". Guard 5 reports 5 or 6 depending on which limit
was crossed; guard 7 reports 8; guard 8 reports 9; and `fault_guard: 7` means
guard **6**. (Guard 9, control-tick liveness, is not a `thermal_guard_trip_t`
value at all and still reports `fault_guard: 0` — so `fault_guard: 9` means
guard 8, never guard 9.) This
is a known wart of exposing the enum directly and is the reason
`fault_reason` (free text, e.g. `"sensor invalid for 3 consecutive reads"`) is
the field a human should actually read.

## The matrix

Thresholds below are the firmware-wide **defaults** at the top of
`App/drivers/control/thermal_guard.c`. Since 2026-08-16/08-27 essentially every one of
them is per-zone config instead (Settings > Zones, `GET/POST /api/zones`), and
a configured zone uses its own number, not the default quoted here — read the
zone's config before concluding a guard "should have" fired at the time in this
table. The 0-means-not-configured convention applies throughout: 0 selects the
firmware default, it does **not** disable the guard. The one exception is guard
8's `cross_zone_max_delta_c`, where 0 genuinely disables the check and is the
shipped default.

**Guard 1's `sanity_rate_c_per_min` is the one that bites on a slow rig.** It
is the minimum rise rate, in °C/min, that commanded heat must produce; too
high a value false-trips a system that is genuinely — just slowly — heating,
too low a value lets a genuinely dead element run unnoticed for longer. The
bench fixture carried 5.0 (a real kiln's figure) with a 60 s
`guard_wrong_dir_window_s` and every firing died at t=62 s on `heating but rose
only 0.0C in 1.0min (need >=5.0C)`; it now runs **0.2** °C/min, commissioned
via `tools/PcTools/config_presets/bench_fixture.json`. The accepted range is
0..`ZONE_SANITY_RATE_MAX_C_PER_MIN` (20), enforced in `parse_zone_fields()`
and `validate_zones_cfg()`. Lowering it does not slow guards 2/3/4/5 — they
read their own separate thresholds (asserted in `test_thermal_guard.c`).
"Expected time to trip"
assumes the executor's control tick, i.e. one `thermal_guard_tick()` per tick
with `dt_s` equal to the tick period; the host tests use `dt_s = 10s`.

| Guard | What it catches | How it is provoked | Threshold / window | Expected time to trip | Escalation | What the operator sees |
|---|---|---|---|---|---|---|
| **1** `HEATING_FAILED` | Commanded heat producing no rise: dead/open element, thermocouple that fell out of the kiln body | Sim: `SIM_ZONE_FAULT_ELEMENT_DEAD` (relay closes, no heat) or `SIM_ZONE_FAULT_TC_DETACHED` (electrically fine, physically outside the body), duty 1.0, setpoint 300 °C. Unit: duty 1.0, setpoint 500 °C, measurement +0.01 °C/tick against `sanity_rate_c_per_min = 10` | Window starts when `commanded_duty >= PROGRESS_DUTY_MIN` (0.5) and measurement is below setpoint; after `PROGRESS_WINDOW_S` (300 s) the rise must be at least `sanity_rate_c_per_min × elapsed_min` | One full 300 s window after duty first reaches 0.5; the window then slides, so a marginal zone trips at a later 300 s boundary. `test_sim_kiln.c` asserts ≤ 600 s for a dead element. **Observed on-target 2026-08-12: 541 s** (`fault=element_dead`, 400 °C-target profile), inside that window | **Per-zone.** `relay_authority_set_zone_blocked(zone, true)`, that zone's relay forced off, run continues on the other zones. No global fault bit unless it was the last unfaulted zone | Zone row shows `— FAULTED` plus `fault_reason` `"heating but rose only X°C in Y min (need >= Z°C)"`; zone `fault_guard: 1`. Top-level `state` stays `"running"` unless every active zone has faulted. Red vertical mark on the dashboard graph at that sample |
| **1** (alone zone, TCGAP-TWO) | A slow working zone whose other thermocouples are all lost (no valid peer for the relief) | Unit: `test_thermal_guard.c` "alone:" rows (no trip with a live element; trips with no current, no sensor, below 600 C, a falling reading); `test_profile_executor_prestart.c` `test_tctwo_alone` (production call order: stand-in only when every peer is lost, 1 h memory, faulted/guard 4/autotune exclusions, end finishes short with reason 10 and mask, dead/frozen/falling stay faults, no-sensor branch). Sim: `sim_realexec` self-check "TCTWO-ALONE" (5 rows). | Stand-in for the missing peer while all others are lost; end FINISHED SHORT (`tclost_end`) when guard 1 or 4 still trips | A dead, frozen or detached element is still a fault, found later than dev on some rows (study 9.3) | As guard 1 | As guard 1 |
| **2** `WRONG_DIRECTION` | Heat commanded at or below setpoint, within the 3 C arrival band, while the reading falls fast for two consecutive 120 s windows — dead element at a hold, miswired TC (2026-12-14: never while the calibrated reading is above setpoint) | Sim: `sensor_map[0] = 1, sensor_map[1] = 0` (swapped connectors), zone 1 pre-heated to 500 °C and cooling, zone 0 commanded duty 1.0 against setpoint 300 °C: since 2026-12-14 this does NOT trip guard 2 (reading above setpoint); guard 1 catches it at ~5700 s once below setpoint (`test_sim_kiln.c` pins it). Realistic swap, zone 1 at 300 °C against setpoint 600 °C: guard 1 within 600 s. Unit: setpoint 600 C, measurement 600 C falling 0.1 C/tick at duty 1.0, rate 0.3 C/min (2026-12-14: strictly above setpoint is exempt, and a first failing window only arms a second 120 s check, so trip = first window end + 120 s) | Same shared progress window as guard 1, but with the shorter `WRONG_DIR_WINDOW_S` (120 s) because the error is negative; trips if the fall exceeds `WRONG_DIR_RATE_C_PER_MIN` (1.0 °C/min) | A first failing 120 s window only arms a second 120 s check (own start reading, evaluated even if the error leaves the band; trips only if it also falls faster than the threshold; same min(raw, lead-compensated) delta; no trip while the calibrated reading is above setpoint; armed state clears when the duty>=0.5 window drops or on `thermal_guard_restart_windows`): 240 s from duty-high to trip instead of 120 s. **Never observed firing, on hardware or otherwise — and the swapped-connector failure it is usually credited with is in fact caught by guard 1.** On-target 2026-08-12, `POST /api/sim` with `swap=0,1` (a new sim-only injection that exchanges which physical thermocouple two zones read) tripped **guard 1 at 478 s**, `fault_guard: 1`, reason `"heating but rose only 0.1C in 5.0min"` — at the trip, zone 0's element had climbed to 33.3 °C while zone 0 was reading zone 1's untouched 20.1 °C sensor. Guard 2 needs the reading to be *above setpoint and falling* while heat is commanded, which a PID loop makes rare by construction: above setpoint it commands zero duty. Guard 2 is therefore a backstop for a narrower, forced-duty case, not the miswire guard | **Per-zone**, same mechanism as guard 1 | `fault_reason` `"heating commanded but temperature falling X °C/min"`; zone `fault_guard: 2`; zone relay off; red graph mark |
| **3** `RUNAWAY` | Welded relay contact / shorted SSR: duty 0 commanded, temperature still rising | Sim: `SIM_ZONE_FAULT_RELAY_WELDED` (full power regardless of commanded duty), zone pre-heated to 200 °C, commanded duty 0.0. Unit: duty 0.0, measurement +3 °C/tick from 200 °C | `OFF_SETTLE_S` (120 s) of grace after duty goes to 0 (a real kiln coasts), then trips if rise rate exceeds `RUNAWAY_RATE_C_PER_MIN` (1.0 °C/min) **or** total rise exceeds `RUNAWAY_MARGIN_C` (20 °C) from the baseline latched at duty-0 | 120 s settle plus however long the rise takes to clear either limit — with a genuinely welded contact, the 20 °C margin dominates and trips shortly after the settle window. **Observed on-target 2026-08-12: 160 s** (`fault=relay_welded` at a satisfied setpoint — a 21 °C-target profile just above the sim's 20 °C ambient, so the PID commands zero duty), i.e. 40 s past the settle window | **GLOBAL.** `safety_link_set_fault_source(SAFETY_FAULT_SRC_THERMAL_SANITY)`, every active zone marked faulted and forced off, run state → `FAULTED`. The failure mode is board-wide by nature | Top-level `state: "faulted"`, `fault_reason` `"heat commanded off Xs but temperature rose Y°C (rate Z°C/min) — possible welded relay"`, `fault_guard: 3`; every zone row shows FAULTED with the same reason; red graph mark |
| **4** `DRIFT` | A zone that settled once, then sustained an excursion — slow loss of control that no rate guard sees | Sim: zone pre-settled at 300 °C = setpoint, then `SIM_ZONE_FAULT_ELEMENT_DEAD` injected while commanded duty is only 0.2 (below `PROGRESS_DUTY_MIN`, so guard 1 cannot claim it first). Unit: settle exactly at setpoint 500 °C, then hold measurement at 400 °C with duty 0.3 | Latches "settled" the first tick within `DRIFT_HYSTERESIS_C` (25 °C) of setpoint; then trips after `DRIFT_PERIOD_S` (600 s) of *continuous* time outside that band. Any tick back inside the band resets the timer (but not the settled latch) | 600 s of unbroken excursion after having settled. In the sim run this is longer, since the zone has to cool 25 °C past setpoint first. **Never observed firing, and preempted in practice**: the physical scenarios that would produce a sustained excursion are each caught first by a shorter-window guard — a dead element by guard 1 (`PROGRESS_WINDOW_S` 300 s vs. this guard's `DRIFT_PERIOD_S` 600 s, and no 25 °C band to cross first), a welded relay by guard 3 (120 s settle plus a 20 °C margin). Guard 4's reachable window is what is left over: an excursion at duty below `PROGRESS_DUTY_MIN` (0.5) with no runaway, which is why the host test has to inject the dead element at duty 0.2 to see it fire at all | **Per-zone** | Zone `fault_reason` `"drifted >25°C from setpoint for 600s after settling"`, zone `fault_guard: 4`, that zone's relay blocked; red graph mark |
| **5** `MAX_TEMP` / `MIN_TEMP` | The zone's configured absolute ceiling / floor on the **raw** (uncalibrated) reading | Sim: `max_temp_c` lowered to 200 °C, healthy zone driven at duty 1.0 to setpoint 400 °C so it simply heats through the ceiling. Unit: measurement 1301 °C against `max_temp_c = 1300`; measurement −25 °C against `min_temp_c = −20` | `measurement_c >= max_temp_c` or `measurement_c <= min_temp_c`. **No debounce, no window.** `max_temp_c == 0` means "not set" and disables the ceiling entirely (unit-tested at 5000 °C) | One tick — the first over-limit reading; on-target the wait is however long the zone takes to *reach* the limit, not the guard's own latency. **Observed on-target 2026-08-12: 283 s** with `max_temp_c` lowered to 25 °C on a heating zone | **GLOBAL.** `SAFETY_FAULT_SRC_THERMAL_SANITY`, all zones off, state → `FAULTED` | `state: "faulted"`, `fault_reason` `"1301.0C >= max_temp_c 1300.0C"` (or the `<= min_temp_c` form), `fault_guard: 5` for the ceiling, **6** for the floor; red graph mark |
| **6** `SENSOR_INVALID` | Electrically bad sensor: SPI failure, NaN, or MAX31856 `OPEN`/`OVUV`/`TCRANGE` fault bits (folded into `sensor_ok` by the caller) | Sim: `SIM_ZONE_FAULT_TC_OPEN` — `sim_kiln_reading_c()` returns NaN, and the test feeds `sensor_ok = !isnan(reading)` exactly as `profile_executor.c` does. Unit: `sensor_ok = false` repeatedly, plus a good-read-in-the-middle case proving the streak resets. **Also provoked on real hardware simply by running a profile with no thermocouple attached** | `SENSOR_FAULT_DEBOUNCE_TICKS` (3) consecutive bad reads. Any good read resets the streak to 0 | 3 ticks — `test_sim_kiln.c` asserts trip at 0-indexed step 2, exactly. At the executor's tick rate this is a few seconds. **Observed on-target 2026-08-12 via the sim path: 3 s** (`fault=tc_open`) | **GLOBAL**, and the one guard using a different bit: `SAFETY_FAULT_SRC_THERMO` (not `THERMAL_SANITY`) — a faulted sensor is a sensor-subsystem fault, not a plant-behavior one | `state: "faulted"`, `fault_reason` `"sensor invalid for 3 consecutive reads"`, **`fault_guard: 7`** (see the enum-offset note above), all relays off. This exact output was observed on the real board on 2026-08-11 (no thermocouple attached) and again on 2026-08-12 via `fault=tc_open` in a sim-plant build. Red graph mark |
| **7** `FROZEN` | A sensor that still answers on SPI but has stopped converting — a bit-identical reading forever | Sim: `SIM_ZONE_FAULT_TC_FROZEN` (latches the reading at injection time), duty 0.2 — deliberately below `PROGRESS_DUTY_MIN` so guard 1 cannot claim it first. Unit: duty 1.0, measurement pinned at 300 °C; plus a non-trip case where the reading moves 0.5 °C/tick | Reading bit-identical (`!=` on the float, no tolerance) for `FROZEN_WINDOW_S` (600 s) **while `commanded_duty > 0`**. Duty going to 0 clears the window | 600 s. `test_sim_kiln.c` asserts ≤ 620 s, i.e. at the window and not later. **On-target 2026-08-12 the frozen sensor was caught by guard 1, not this guard**: injecting `fault=tc_frozen` on a heating zone tripped **guard 1 at 481 s**, `fault_guard: 1`, reason `"heating but rose only 0.0C in 5.0min"`. That is correct behaviour — a frozen reading is flat while heat is commanded, which is exactly guard 1's no-progress signature, and guard 1's window (300 s) is half this guard's (600 s). Guard 7's reachable window is therefore narrow: a zone holding at setpoint with commanded duty above 0 but below `PROGRESS_DUTY_MIN` (0.5), where guard 1 does not engage. **Guard 7 has still never been observed firing** | **Per-zone** | Zone `fault_reason` `"reading unchanged at X°C for 600s while duty > 0"`, zone `fault_guard: 8`, that zone blocked; red graph mark |
| **8** `CROSS_ZONE` | One zone's reading implausible given its neighbors' — the thermocouple that fell out of the kiln body while its own elements really are heating, so guards 1 and 2 stay satisfied | Sim: two zones with inter-zone conductance 3.0, both driven at duty 1.0, `SIM_ZONE_FAULT_TC_DETACHED` on zone 0 — zone 1 climbs, zone 0 reads near-ambient. Peer arrays come from the same tick's snapshot (`profile_executor.c` passes `raw_c` / `sensor_ok` / `MAX31856_CHANNEL_COUNT` / this zone's index straight through). **Not reachable in a shipped build** — see the threshold column | `\|measurement_c − peer_c[i]\|` against the **worst** disagreeing peer (not an average: with three zones an average would let one badly wrong channel hide behind a healthy one), sustained past `cross_zone_period_s` (0 → `CROSS_ZONE_PERIOD_S_DEFAULT` = 600 s). Any tick back inside the band resets the timer. Peers with `peer_ok[i] == false` are skipped, and the zone's own slot (`peer_index_self`) is excluded. **`cross_zone_max_delta_c` has no default — 0 means off, and 0 is what ships**: `profile_executor.c` sets it to 0 explicitly because the threshold is supposed to come from a measured cross-gain matrix that no hardware has ever produced, and nothing on the settings page edits it. The guard is also inert with `peer_count == 0` (single-zone run) | 600 s of unbroken disagreement, once armed. Not asserted by time in the host test — only *which* guard fired. **Not observed on hardware, and not observable** while the threshold ships at 0 | **Per-zone.** `relay_authority_set_zone_blocked(zone, true)`, that zone's relay forced off, run continues on the other zones. No global fault bit (`escalate_guard_trip()` lists only RUNAWAY/MAX/MIN/SENSOR_INVALID as global) | **Nothing today, because the guard ships disabled.** If a threshold were configured: zone `fault_reason` `"X°C differs from zone N's Y°C by Z°C (>W°C) for 600s"`, zone `fault_guard: 9`, that zone blocked, red graph mark |
| **9** control-tick liveness | The control task itself dying or stalling | **Not a `thermal_guard` verdict at all.** `watchdog_task_entry()` in `profile_executor.c` — a second, independent FreeRTOS task, because "a control loop cannot be its own watchdog" (TODO.md 6A.3/6A.7). Not exercised by any host test; it needs FreeRTOS, which the pure-C host build deliberately does not link | Checks every `WATCHDOG_CHECK_PERIOD_MS` (2000 ms); fires when the control task's last tick is older than `WATCHDOG_TICK_DEAD_MS` (10 000 ms) | 10–12 s after the control task stops ticking. **Not yet observed on hardware** | **GLOBAL**, but via a different path and a different bit: `kiln_io_all_relays_off()` directly, plus `safety_link_set_fault_source(SAFETY_FAULT_SRC_APP)`. It does **not** go through `escalate_guard_trip()` | `state: "faulted"` with `fault_reason` `"control task tick stale for Nms"` — but **`fault_guard` stays 0** (`TRIP_NONE`), because no `thermal_guard_trip_t` value exists for this. No red graph mark either, since the history sampler is the dead task |

**Guard 3 rate path, G3NOISE-A (2026-12-25).** The 1.0 C/min rate verdict is the slope over the last three 60 s windows (180 s sliding span, evaluated at every window close; first verdict at the third close, so a rate-path trip comes 60 s later than the two-window rule: tick 46 to 52 at the 300 s settle for a 1.5 to 3 C/min weld, host tests `test_thermal_guard.c` g3lag (b)/(e)/(l)/(p)/(s)/(s2), `test_profile_executor_prestart.c` MED-1, `sim_cooldown_g4.c` gate_weld). The first verdict is held back when the three windows each fall under 0.8 x the one before (a coast); a tick with an invalid sensor restarts the span; a held tick does not. New tests: 2.0 and 3.0 C p-p noise over 2 h held off, 20 seeds, never trips (`test_g3noise_span`); a 1.5 C/min weld with 0.3 and 2.0 C noise trips by tick 54 and 66; the span history is cleared at heat-on, on/off zone, invalid sample and reset. Margin path, CT path and every row with a current sensor that showed current are unchanged. Evidence: docs/sim/G3NOISE_STUDY.md section 10.

**Guard 3 heat from driven neighbours, model zone (G3EARLY, 2026-12-27, two review rounds).** `test_thermal_guard.c` `test_g3early` (35 checks, host unit tests, 10 s ticks unless noted): (1) CT proof allowance: zone with a model, sensor live and reading 0 A, plan 60 C/h, reading 0.2 C a tick over the plan: no trip in 290 ticks (the allowance counts from the reading at the window start), a one-zone kiln trips at the 60 C margin (tick 163), a sensor not seen live or no evidence trips at 20 C (tick 55), a frozen setpoint gives none, the allowance earned stays when the neighbour input drops (tick 209), current at the weld threshold trips through the current path (about tick 9); (1b) the bound from both sides: 0.15 C a tick over the plan, 390 ticks no trip / 410 ticks trip at tick 400, 0.25 C a tick trips at tick 240; (1c) partial conduction: 2.0 A (under the 3.8 A weld threshold, over the 1.5 A floor) sustained 60 s trips at the 60 C margin (tick 163), 1.4 A keeps the allowance, current in the first 40 s (the relay's off delay) is not judged, no CT evidence keeps 20 C; (1d) a link stale for 300 ticks keeps the allowance earned and without the explanation trips at the plain margin (tick 102); (1e) the conduction time is cleared with the window; (2) neighbours at a mean duty 0.2, weld rise 0.9 C/min (under half of a stored 5 C/min) against a rising plan: no trip in 290 ticks, trip at tick 300 in 410 (15 C over the plan, no sensor proof; the veto is bounded), a frozen setpoint trips at 20 C (tick 200), neighbours under 0.1, no neighbour zone, a 3 C/min rise, a 1 C/min stored rate trip at the unallowed margin (ticks 134 / 40), no model keeps its plan allowance (tick 400); the neighbour sum and the allowance are cleared at a window restart; (2a) head start: a window that starts 100 C above the plan trips at the plain 20 C (tick 134), the same rise from a window on the plan does not trip, and with the sensor's proof the hot window trips at the 60 C margin (tick 300); (2a2) pickup: 2.0 A in a neighbour's 20 s pulses of every 60 s (1 s ticks) is not conduction (no trip in 90 min), the same 2.0 A without a break trips at 1 h; (2b) rate path: 1.5 C/min with neighbours at 0.2 and a model: no trip; neighbours at 0.05, no model, or 3 C/min: trip. Sim rows (not gated): `docs/sim/data/g3early/` healthy grid (432 rows), author weld rows (160), review rows (684 per build and per plan, 60 and 150 C/h), 40 C/h and 3 C noise rows (`data_review2/`). Negative-tested with `tools/negtest.ps1` (see `docs/sim/G3EARLY_STUDY.md` sections 7 and 10.6).

**Guard 3 neighbour heat, one-zone catch-up, rate-path slope (G3OWNRES, 2026-12-28, host-simulated).** `test_thermal_guard.c` `test_g3ownres`, `test_g3catch_span` and `test_profile_executor_prestart.c` (one-zone wiring checks), host unit tests, 10 s ticks unless noted: cold zone with a model, neighbours at 0.5, 3 C/min rise: trip at tick 63 (not 40); 250 C start, no model, no neighbours, neighbours under 0.1, a 5.4 C/min rise, conduction, and a usable sensor reading 0 A (never seen live): plain margin (tick 40); the cap of 12 C (tick 107); the sum is cleared at each window start: a second cold window after one heat-on tick trips 49 ticks into the window (55 if the first window's heat were kept); one-zone catch-up of 35 C never trips, the same rise with the flag off, from 250 C, or with a sensor trips at 20 C, a steady 3.6 C/min weld trips on the same tick with and without the rule, a 60 C rise trips (bound 20 C); rate path: 1.2 C/min with 3 C noise under driven neighbours, 20 seeds, no trip in 1 h, 3.2 C/min with the same noise trips in all 20; executor: `g3_one_zone` is set only without another guarded zone and outside an autotune run. Negative-tested with `tools/negtest.ps1` (see `docs/sim/G3OWNRES_STUDY.md` section 9). Sim rows (not gated): `docs/sim/data/g3ownres2/`.

**Guard 3 coast (G3COAST, 2026-12-27): not built.** No test added or changed; the decay-on-margin prototype (`docs/sim/data/g3coast/g3coast_prototype_v4.patch.txt`, with its own unit test) changed 0 healthy rows, so it was not shipped. The healthy-row and weld-row gate scripts are `docs/sim/data/g3coast/g3coast_gate.sh` and `docs/sim/data/g3early/g3coast_compare.py`.

**Guard 3 start-of-run sensor pulse (G3PULSE, 2026-12-27): not built.** The prototype's unit tests (`test_g3pulse` in `test_profile_executor_prestart.c`, in `docs/sim/data/g3pulse/g3pulse_prototype.patch.txt`: one pulse of 10 to 14 s, proof by current, proof gone at the first relay-on second below the threshold, no time expiry, no pulse for a proven / paused / autotune / above-setpoint / near-maximum / shared-relay / slow-relay / ride-through / no-sensor zone, none for a zone showing current with the relay off, the pulse read as a stale CT sample) pass but are not in the tree; no negative test was run (nothing shipped). Gate scripts: `docs/sim/data/g3pulse/`.

## Provoking a guard on the board (simulated-plant build)

The "How it is provoked" column above is host-side. A firmware build with
`CONFIG_KILNCTL_SIM_PLANT` set (`idf.py menuconfig` → **KilnCtrl Hardware
Configuration** → **Simulated plant (development only)**) compiles the same
`App/test/sim_plant.c` model into the image behind `App/drivers/sim/sim_backend.c`
and exposes fault injection over HTTP, which is how these same failure modes
are walked end to end on real firmware — start a profile, inject, watch the
trip escalate, reach the display, and be cleared. This is exactly how the
2026-08-12 walk was done: PC joined to the board's fallback AP, faults injected
over `POST /api/sim`, trips read back over `GET /api/profile_exec`.

Injection is a form-encoded POST:

```
POST /api/sim   zone=<n>&fault=none|element_dead|relay_welded|tc_detached|tc_frozen|tc_open
POST /api/sim   swap=<a>,<b>     exchange which physical thermocouple zones a and b read
GET  /api/sim   -> per zone: true element temperature, reported reading, relay state, injected fault
```

`swap=a,b` is a second, zone-pair form rather than a per-zone `fault=` value:
it was added 2026-08-12 because the per-zone fault list cannot express a
miswire — a miswire is a property of a *pair* of channels, not of one channel.
It exchanges the sensor mapping so zone `a` reports zone `b`'s reading and vice
versa, both readings otherwise untouched, which is the "two channels swapped at
the connector" failure. This makes guard 2's usual scenario provokable on target
for the first time; what it actually trips is guard 1 (see below).

### Preconditions — read this before blaming a guard

Anyone repeating this walk needs both of the following, or **no zone will ever
heat** and every heat-dependent guard (1, 3, 4, 5, 7) will look broken when in
fact the safety system is working correctly. The first 2026-08-12 test run
failed on exactly this and looked like a guard problem for a while.

1. **Keep the UART PC link alive.** Relay-on is blocked globally while the link
   is idle: an idle link asserts `SAFETY_FAULT_SRC_PC_LINK`, and the executor
   then commands zero duty, so nothing heats and no rise-dependent guard can
   ever be provoked.
2. **Both boot faults must be scoped to sim.** The bench unit has no SX1509
   (raises `SAFETY_FAULT_SRC_APP`) and no RP2040 peer (raises
   `fault_on_link_loss`). `App/main.c` now demotes both, but only under
   `#if CONFIG_KILNCTL_SIM_PLANT` — so this only works in a sim-plant build, by
   design. In a real build these remain hard faults, as they should.

### The provocations, and what the 2026-08-12 walk observed

| Guard | On-target provocation in a sim build | Observed on-target 2026-08-12 |
|---|---|---|
| **1** `HEATING_FAILED` | `fault=element_dead` (or `fault=tc_detached`) on a zone the running profile is driving at duty ≥ 0.5 | **Tripped, 541 s** on a 400 °C-target profile. `fault_guard: 1`, reason ending `"heating but rose only -0.5C in 5.0min"`. Run-level message `"every active zone individually faulted"` — the per-zone escalation reaching run level once the last unfaulted zone went, exactly as the escalation column describes |
| **2** `WRONG_DIRECTION` | `swap=0,1` — the new zone-pair injection above, exchanging which physical thermocouple zones 0 and 1 read while the profile drives them. (Previously this was compile-time only, needing a non-identity `sensor_map[]` and a rebuild) | **Attempted — and guard 1 fired instead, at 478 s.** `fault_guard: 1`, reason `"heating but rose only 0.1C in 5.0min"`; zone 0's element was at 33.3 °C while zone 0 read zone 1's untouched 20.1 °C. **Guard 2 remains unobserved**, and this is the expected outcome, not a failure: guard 2 needs the reading above setpoint *and falling* under commanded heat, which a PID loop rarely produces because it commands zero duty above setpoint |
| **3** `RUNAWAY` | `fault=relay_welded` on a zone, then let the profile command that zone's duty to 0. The cleanest way to get duty 0 is a profile targeting a setpoint the zone is already at — 21 °C against the sim's 20 °C ambient, so the PID commands zero duty from the start | **Tripped, 160 s.** `fault_guard: 3`, reason `"heat commanded off 160s but temperature rose 6.0C (rate 2.30C/min) -- possible welded relay"`. This is the post-fix result; the first attempt exposed a bug — see below |
| **4** `DRIFT` | `fault=element_dead` on a zone that has already settled at setpoint and is holding at low duty (below `PROGRESS_DUTY_MIN` = 0.5, so guard 1 cannot claim it first). Note the duty precondition is doing all the work here — at any normal duty this same injection is a guard 1 trip | **Not attempted — still unobserved on hardware, and preempted in practice.** The two physical failures that produce a sustained excursion are claimed first by shorter windows: a dead element by guard 1 (measured at 541 s), a welded relay by guard 3 (measured at 160 s). Guard 4 is what remains after both, not the first responder to either |
| **5** `MAX_TEMP` / `MIN_TEMP` | **Not injectable.** There is no fault that forces a limit crossing; lower the zone's `max_temp_c` on the zones page below the temperature the profile is driving it to, and it heats through the ceiling | **Tripped, 283 s** with `max_temp_c` lowered to 25 °C on a heating zone. `fault_guard: 5`, reason `"25.0C >= max_temp_c 25.0C"` |
| **6** `SENSOR_INVALID` | `fault=tc_open` — the reading goes NaN and the executor's `sensor_ok` goes false for three consecutive ticks | **Tripped, 3 s.** `fault_guard: 7` (the enum offset), reason `"sensor invalid for 3 consecutive reads"` — the same output as the 2026-08-11 absent-hardware trip, now reproduced through the sim path |
| **7** `FROZEN` | `fault=tc_frozen` on a zone held at duty > 0; the reading latches at its injection-time value. To reach guard 7 rather than guard 1, that duty must also be *below* `PROGRESS_DUTY_MIN` (0.5) — i.e. a zone holding at setpoint, not one ramping | **Attempted on a heating zone — and guard 1 fired instead, at 481 s.** `fault_guard: 1`, reason `"heating but rose only 0.0C in 5.0min"`. Correct behaviour: a frozen reading under commanded heat *is* guard 1's no-progress signature, and guard 1's 300 s window is half guard 7's 600 s one. **Guard 7 remains unobserved** |
| **8** `CROSS_ZONE` | Set `z<i>_xzone` (Settings → Thermocouples & Zones, *Cross-zone plausibility*) on every zone in the run — the guard is inert at 0 — then run a two-zone profile and `fault=tc_detached` on one of them. Since 2026-08-12 the threshold can also be armed **mid-run** — config reload while running (TODO.md 6A.7) picks it up on the next tick and logs it as an operator action — but arming it before the start is the honest test | **Tripped, 600 s** (2026-08-12, threshold deliberately tight at 2 °C so the gap opened in minutes). `fault_guard: 9` on **both** zones: `"28.5C differs from zone 1's 20.5C by 8.1C (>2.0C) for 600s"` and its mirror image. Run then escalated to `state: "faulted"` — see the two-zone note below |
| **9** control-tick liveness | Not provokable through `/api/sim`. It requires starving the control task, which nothing in the sim backend can do | **Not attempted — still unobserved on hardware** (not provokable) |

### Guard 8 on exactly two zones takes both of them down

Observed on-target 2026-08-12, and not something the host tests showed: guard 8
is symmetric. Zone 0 disagrees with zone 1 by exactly as much as zone 1
disagrees with zone 0, so on a **two-zone** kiln both zones trip on the same
tick, each naming the other:

```
zone 0: "28.5C differs from zone 1's 20.5C by 8.1C (>2.0C) for 600s"
zone 1: "20.5C differs from zone 0's 28.5C by 8.1C (>2.0C) for 600s"
```

Guard 8 is a per-zone guard and blocks only its own zone — but with no
unfaulted zone left, `escalate_guard_trip()`'s "every active zone individually
faulted" path took the whole run to `state: "faulted"`, `fault_guard: 9`. So
the *effect* on a two-zone kiln is a global stop even though the *mechanism*
stayed per-zone. That is the right outcome (with one thermocouple lying and no
way to tell which, continuing to fire would be guessing), but the guard cannot
identify the bad channel on its own until there are three or more zones, where
the worst-disagreeing-peer comparison isolates the outlier.

A second, practical note from that run: **the threshold is read once, when the
run starts.** Config reload while running is unbuilt (TODO.md 6A.7), so arming
guard 8 on the zones page mid-firing does nothing until the next start.

### Guard precedence: which guard actually fires

The matrix's "what it catches" column reads as though each guard owns a failure
mode. It does not. Several guards watch the same physical failures from
different angles, and the one that fires is simply **the one whose window
expires first**. Three measured examples from 2026-08-12:

| Physical failure | Guard usually credited | Guard that actually fired | Why |
|---|---|---|---|
| Sensor stops converting (`tc_frozen`) on a heating zone | 7 `FROZEN` (600 s) | **1**, at 481 s | A frozen reading is flat while heat is commanded — that is guard 1's exact no-progress signature, and its 300 s window is half guard 7's |
| Two thermocouples swapped at the connector (`swap=0,1`) | 2 `WRONG_DIRECTION` (240 s since 2026-12-14: two windows) | **1**, at 478 s | Guard 2 needs the reading *above setpoint and falling* under commanded heat; a PID commands zero duty above setpoint, so that state is rare by construction. The swapped zone instead reads a cold, untouched sensor and looks like no progress |
| Dead element / welded relay on a settled zone | 4 `DRIFT` (600 s) | **1** at 541 s / **3** at 160 s | Both windows are shorter than guard 4's, and neither has to wait for the reading to leave a 25 °C hysteresis band first |

Two consequences worth stating plainly:

- **A guard being unobserved is not the same as a guard being broken.** Guards
  2, 4 and 7 are implemented, host-tested with hand-fed inputs, host-tested
  against the physical model, and correct — they are simply out-competed on
  target by a faster guard watching the same event. Their reachable windows are
  the leftovers: for guard 7, a zone holding at setpoint with duty above 0 but
  below `PROGRESS_DUTY_MIN`; for guard 2, a forced-duty case a PID does not
  normally produce; for guard 4, an excursion at low duty that is neither a
  no-progress nor a runaway. This is why the host tests have to pin duty at 0.2
  to see guards 4 and 7 fire at all — that duty precondition is not incidental
  test setup, it is the guard's whole remaining territory.
- **A row claiming a guard "catches X" should name which guard catches X
  *first*.** Where this file says a guard catches a failure, read it as "this
  guard is one of the guards that would eventually catch it" unless an observed
  on-target time is recorded next to it. The recorded times are the ground truth
  about precedence; everything else is a claim about the arithmetic.

The practical reading for anyone debugging a trip: do not conclude the wrong
guard fired because the `fault_reason` names a different failure than the one
you injected. Check the windows first. Defence in depth means overlapping
coverage, and overlapping coverage means the shortest window wins.

### What the 2026-08-12 on-target walk found

The walk was not just confirmatory — it found a real guard-3 bug that no host
test had caught.

Guard 3's **first** on-target trip reported
`"rose 4.3C (rate 257.74C/min)"`. That rate is nonsense for a plant heating at
roughly 2.4 °C/min, and the cause was an interval mismatch: the guard measured
the rise from the **start of the off-window** but divided it by the time since
the **settle window ended**. On the first tick past the settle window that
divisor is a single `dt`, so an arbitrarily small rise produces an arbitrarily
large rate.

The consequence was not cosmetic. Any zone idling at duty 0 and drifting up
slightly — a dwell, a neighbour's heat arriving, ordinary coasting after a ramp
— would trip a welded-contact fault. The guard 1 test case hit exactly that:
it tripped **guard 3** instead of guard 1.

The fix in `thermal_guard.c` latches a **separate rate baseline** when the
settle window ends, so the rise and the elapsed time now cover the same
interval. The 20 °C margin check still references the original duty-0 baseline,
which is the interval that check wants. Two host regression tests were added;
the suite is now **125 checks, all passing**. Re-running the same guard 3 case
afterwards gave 2.30 °C/min — matching the simulated plant's actual 2.4 °C/min
heating rate, which is the number that says the arithmetic is now right.

## What is actually covered by an automated test

Everything below runs in `kilnctl_host_tests.exe`
(`App/test/build_host_tests.ps1`, MSVC, no ESP-IDF). The suite stands at
**125 checks, all passing**, including the two guard-3 rate-baseline
regressions added by the 2026-08-12 on-target walk.

**Guard arithmetic — hand-fed inputs** (`run_test_thermal_guard()` in
`App/test/test_thermal_guard.c`): guards 1, 2, 3, 4, 5 (ceiling and floor),
6, 7 — each with a trip case, and guards 1, 3, 4, 7 additionally with an
explicit **non-trip** case (healthy heating, normal cooldown, never-settled,
a reading that is still moving). Plus `max_temp_c == 0` disabling the ceiling,
the guard-6 streak reset, latching behavior, and `thermal_guard_clear()`.

**Failure mode → guard, via a physical model**
(`test_guard_provocations()` in `App/test/test_sim_kiln.c`): guard 1 from both
a dead element and a detached thermocouple, guard 2 from swapped connectors,
guard 3 from a welded relay, guard 4 from an element dying at low duty after
settling, guard 5 from a lowered ceiling, guard 6 from an open (NaN)
thermocouple, guard 7 from a non-converting sensor, and guard 8 from a
detached thermocouple in a *coupled* chamber (both zones at duty 1.0, inter-zone
conductance 3.0, so the healthy zone climbs away from the detached one) — with
the test supplying `cross_zone_max_delta_c = 100 °C` itself, since the firmware
supplies no threshold. Plus negative controls: 1 °C of sensor noise on a healthy
heating zone trips nothing, and guard 8 stays silent on a healthy coupled kiln
with both zones at equal duty. This is the difference between "the arithmetic
works" and "this failure mode trips that guard."

Worth recording from writing that guard-8 negative control: a first version
drove the two zones at 1.0 and 0.6 duty, and in steady state those two
*perfectly healthy* zones settle more than 100 °C apart in this model. That is
not a guard bug — it is precisely why the threshold cannot be a hand-picked
constant and must come from a measured cross-gain matrix, and why the firmware
asks the operator for the number instead of shipping one. Equal duty is the
honest "healthy" case against a fixed band this tight.

Timing is asserted, not just the trip reason, on three rows: guard 1 ≤ 600 s
for a dead element, guard 6 at exactly the third read (0-indexed step 2), and
guard 7 ≤ 620 s (i.e. at its 600 s window, not later). The other rows assert
only *which* guard fired, not when.

Supporting model checks in the same file: `test_coupling()` (a neighbor's
elements really do heat an idle zone, and with zero conductance they do not),
`test_radiative_loss()` (the radiative term costs real ceiling temperature —
the temperature-dependent plant gain behind TODO.md 6A.4's gain-scheduling
rationale), and `test_cross_gain_matrix()` (TODO.md 6A.5(b)'s cross-gain
capture, fitted off-target against a plant whose coupling is known by
construction).

**Reasoned about but not automatically tested:**

- **Escalation itself.** `escalate_guard_trip()` lives in
  `profile_executor.c`, which links FreeRTOS/ESP-IDF and is not in the host
  build, so the global-vs-per-zone column is still read off the source rather
  than asserted by any test. It is no longer unobserved, though: the 2026-08-12
  on-target walk exercised it five times — global escalation for guards 6, 5
  and 3, and per-zone escalation for guards 1 and 8, whose run-level
  `"every active zone individually faulted"` message is the per-zone path
  reaching run level once the last unfaulted zone went. Guards 2, 4, 7 and 9
  have had their escalation paths read but never run — and for 2, 4 and 7 that
  is because a faster guard escalated first, not because the scenario went
  untried.
- **Guard 9 entirely.** Same reason — it is a FreeRTOS task, and there is no
  host harness that can starve the control task.
- **Guard 8 on a kiln nobody armed.** The guard was walked on hardware
  2026-08-12 and trips exactly as designed, but only because the test set a
  threshold first. `cross_zone_max_delta_c` still defaults to 0, and at 0 the
  guard never evaluates. What remains untested is not the mechanism but the
  *number*: no measured cross-gain matrix exists, so no one yet knows what
  threshold a real kiln should carry, and a wrong one either nuisance-trips a
  firing or is too wide to catch anything.
- **The operator-facing column.** `fault_reason` strings are quoted from the
  `trip()` format strings in `thermal_guard.c`; the dashboard behavior is read
  from `drawHistoryChart()` and the exec-card renderer in
  `App/drivers/http/main_page.html` (the red vertical line is drawn for any history
  sample whose `guard` CSV field is non-zero). Five guards' end-to-end paths —
  trip → `state: "faulted"` (or per-zone FAULTED, for guard 1) → `fault_guard`
  and `fault_reason` over `/api/profile_exec` — have now been walked on
  hardware: guards 6, 5, 3, 1 and 8, on 2026-08-12. The observed `fault_reason`
  strings in the tables above are copied from that walk, not from the format
  strings. The dashboard rendering itself was not separately checked, and
  guards 2, 4, 7 and 9 remain quoted from source only — including the two
  whose failure modes *were* injected on target (2 and 7), since guard 1
  answered both and so guard 1's strings are what appeared.
- **Anything involving a real relay or a real thermocouple.** Every sim row is
  a statement about the model plus the guard logic — and this is still true of
  the on-target walk, which ran against `CONFIG_KILNCTL_SIM_PLANT`. The model
  was written to make these failures provokable, and it can be wrong about a
  real kiln in ways neither a host test nor a sim-plant bench run will ever
  notice.

**Coverage summary as of 2026-08-12:**

| Guard | Host test | On-target trip |
|---|---|---|
| **1** `HEATING_FAILED` | yes (arithmetic + model) | **yes — 541 s, 2026-08-12** |
| **2** `WRONG_DIRECTION` | yes (arithmetic + model) | no — **preempted**: `swap=0,1` injected on target, guard **1** fired at 478 s |
| **3** `RUNAWAY` | yes (arithmetic + model, + 2 new regressions) | **yes — 160 s, 2026-08-12** (and found a bug) |
| **4** `DRIFT` | yes (arithmetic + model) | no — **preempted in practice** by guard 1 (dead element, 541 s) and guard 3 (welded relay, 160 s); not separately attempted |
| **5** `MAX_TEMP` / `MIN_TEMP` | yes (arithmetic + model) | **yes — 283 s, 2026-08-12** |
| **6** `SENSOR_INVALID` | yes (arithmetic + model) | **yes — 3 s, 2026-08-12** (plus the 2026-08-11 absent-hardware trip) |
| **7** `FROZEN` | yes (arithmetic + model) | no — **preempted**: `fault=tc_frozen` injected on target, guard **1** fired at 481 s |
| **8** `CROSS_ZONE` | yes, but only with a threshold the test supplies | **yes — 600 s, 2026-08-12**, once the threshold became settable; still off (0) unless an operator arms it |
| **9** control-tick liveness | no — needs FreeRTOS | no — requires starving the control task |

So: five guards proven on real firmware (1, 3, 5, 6, 8); three implemented,
host-tested, and **preempted on target** by a shorter-window guard when their
failure mode was actually injected (2, 7) or when that failure mode's faster
claimant was measured (4); and one not provokable at all (9). The plant
underneath every on-target trip was simulated.

The distinction matters when reading this table: "no" in the on-target column
means two different things. For guards 2, 4 and 7 it means *another guard got
there first*, which is the safety system working. For guard 9 it means no
harness exists to starve the control task. Neither is a gap in coverage — but
guard 8 being *armable* is not the same as guard 8 being *armed*: a kiln whose
`cross_zone_max_delta_c` is left at 0 has no cross-zone protection, proven
mechanism or not.

### Guard 1 below-rail probe (G1QUICK-M4, 2026-12-25; replaces the withdrawn M3 trip rule)

Thermocouple gap rules B and F (TCGAP, 2026-12-27). Rule B keeps a zone's PID state over a gap of at most 3600 s and shields the neighbours from the membership re-seed; rule F holds the zone's own mean duty for 100 s, then keeps its heat off until 360 s in all (TCDROP-LATE; 30 s in all for the safety board's thermocouple), before the guard 6/7 fault. Tests: `test_profile_executor_prestart.c` (`test_tcgap_rule_b_keeps_pid_state`, `test_tcgap_neighbour_shield`, `test_tcgap_rule_b_source_pins`, `test_tcgap_rule_f_solo_hold`, `test_tcgap_rule_f_mean_duty_and_clear`: gap lengths up to and past the limit, setpoint move, pause, gain change, several gaps, a wrong returning value (no step back and no new guard 1 settle time), a return that begins just before 360 s, staggered gaps of two zones, the J7 30 s limit, the hold's mean duty and its zero on a falling setpoint, last-TC-lost still faults after the hold); `test_pid.c` (the seed and rescale limit ki x integral to the output range on the positive side; the negative side is min(1 / ki, 1e5), so 1 / ki for ki above 1e-5; ki = 0 and tiny ki); `test_thermal_guard.c` (`thermal_guard_reset_keep_drift`: the clocks and the windows that excuse them stay, the plain reset clears all; one hold inside guard 4's heat-off window of a slowly cooling zone is no fault and a rising zone still trips; a frozen reading behind a flickering contact is still found); `test_profile_executor_prestart.c` (a latched zone with no other thermocouple returns after 30 s, a latched zone with peers never; the shield swallows only the edge of the gap zone, another zone's interlock edge re-seeds). Negtest mutations, all caught: limit 3600 to 60, forget flag ignored, hold 100 to 200, J7 hold 30 to 60, setpoint fall keeps the duty, pause and reseed do not forget, shield removed from `pid_tick`, seed bound back to a raw 1e5, rescale unbounded. One mutation (derivative re-base removed from the keep path) is equivalent: `ridethru_try_enter` already sets `pid_sensor_outage`.

Guard 1 normally judges a window only when its average duty fraction is at least 0.85 of the rail (the `g12` rule). A zone on gentle (QUICK, dwell-only) gains under a ramp lock never reaches that, so a blind thermocouple was judged late (8463 to 9950 s on the 300 C ramp rows). The M4 tracker (`thermal_guard.c`, `g1_probe_tick`; constants `THERMAL_GUARD_G1_BELOW_RAIL_K` 1.25, `_FLOOR` 0.25, `_E_MIN_C` 15, `_MIN_CLIMB_C` 2.0) never trips. It sets the per-zone `g1_probe` output when, on EVERY tick of a window, including the opening tick, the duty fraction is at least max(0.25, 1.25 x the model hold duty) and the CONTROL error (setpoint less `measurement_c + cal_offset_c`, not the raw reading) is at least 15 C, and the climb is under the required `sanity_rate x minutes x (duty - hold) / (1 - hold)` (cut at the setpoint gap less the arrival band, at least 2 C). The executor then commands the zone at its rail (after the PID, so the limiters still apply); guard 1's own window keeps running untouched and the probe judges in its OWN window (same rule: rise requirement, 0.6 relief, CT relief, 0.85 at-rail average, trip = heating failed), whichever trips first ends it. A probe ends at g1_defer, finish_short, `g1_probe_ok` false (the relay load cap clipping the zone, a heat block) and after two guard windows; the tracker asks for none on a tick commanded at the rail. A probe never survives a run end, reset, resume, ride-through entry or trip. Round 4 adds one conversion: a dev guard 1 trip at a sub-rail duty (window minimum under 0.95) with a calibrated control error of at least 15 C, `g1_probe_ok` and a stored model becomes a probe request ONLY while the zone carries an ALIVE proof (`g1_proof_s`: a probe in this run that ended with the error under 15 C after the reading rose the at-rail requirement for its length and at least 5.0 C, at most 3600 s ago; renewed by every probe that ends alive; cleared by reset, restart_windows, clear, a trip, a cooling segment and the run end, not by a probe end). Without the proof the dev trip stands: a stuck reading is detected at the dev second or earlier. The conversion of round 3 without the proof was withdrawn (24 tube-study gates). Tests: `test_g1_subrail_probe` (conversion with and without the proof, expiry at 595 s and 3600 s, error 10 C, probe_ok false, minimum duty 0.97, no model, a 2 C rise and an end by heat not commanded earn no proof, every reset path, the repeated cycle), the proof pin in `test_g1_probe_never_survives_a_run_end`; 31 negative tests through `tools/negtest.ps1` (round 5 adds 16: the proof rate x minutes, tracker defer / finish_short, proof duty, lead in request and proof, the request not discarding guard 1's window, the own window, the at-rail request, the cap, three probe ends, probe_ok), all caught (`docs/sim/G1QUICK_STUDY.md` section 14a). Without a stored model, on every autotune path, on ride-through and follow zones the tracker is off. A firing that requests no probe makes the same guard decisions as origin/dev. Tests: `test_g1_below_rail_rule` in `App/test/test_thermal_guard.c` (26 checks: probe not trip, error on the calibrated reading, opening tick, dip, model gone, end variants, clear), `test_g1_probe_never_survives_a_run_end` in `test_profile_executor_prestart.c` (3 checks), the g1quick pins and healthy-run probe count in `sim_tube_study`, the healthy-row `g1_probe_starts == 0` check in `sim_realexec`, and the dev-equality runs in `docs/sim/G1QUICK_STUDY.md` section 14.

### Stall end (STALLEND, 2026-12-26)

A running ramp that the ramp lock held for the whole window, with every driving zone at full duty (window mean 0.90 or more), no driving zone's reading up by 2 C over 3 h, and the setpoint more than 15 C above the mean reading, finishes short through the plateau-end path (same state, not a fault), provided the firing would still need more than 100 h (a choice: about four further days at full power) to reach the heat work at which the heat-work end finishes it at the window's rate, or every driving zone already has that heat work (own reason `heatwork_end`, text and LCD line: the cone was reached, the peak was not) (6 h flat when a zone has no heat-work figure). The window restarts on pause and resume and on a live edit of the plan. With `continue_on_zone_trip` on it ends nothing. Measured in docs/sim/STALLEND_STUDY.md.

Tests: `test_stall_end.c` (window rule, each restart, whole-window means for a disturbed reading, eligibility, the heat-work condition: a zero or falling rate, a goal already reached (ends, reported as reached), 90 h and 110 h against the 100 h limit, overflow, a missing figure, the slowest zone deciding, a non-driving zone ignored, the 6 h fallback), `test_stallend_heat_work_figures` (the executor's figures equal the heat-work end's), `test_stallend_executor`, `test_stallend_exec_tick`, `test_stallend_pause_resume` (through the real pause and resume calls) and `test_stallend_goal_reached_wiring` (heatwork_end against plateau_end over the real figures) in `test_profile_executor_prestart.c` (executor wiring over real state for 3 h: hold, unheld lock, autotune run, duty 0.85, gap under 15 C, invalid and held readings, ride-through zone, restarts), `test_plan_changed_restarts_stall_window` in `test_live_profile.c`, the LCD lines in `test_ui_page_home_graph.c`, `test_lag_banner.js` group 6 (dead-zone notice first, no "not a fault" with it), `test_lead_end_notice.js` (heatwork_end notice), and one `sim_realexec` self-check row (dead top cone 04; the H1 row was dropped for time, see the study).

Negtest mutations, all caught: rule removed, no restart on pause, no restart on an invalid reading, duty condition removed, setpoint condition removed, rise limit inverted, hold not excluded, segment change and driving-set change not restarting, executor wiring removed, ride-through zone counted as driving, held reading counted valid, autotune guard removed, heat-work condition removed or inverted, a zero or falling rate treated as finished, the wrong zone deciding, a non-driving zone counted, a zone without heat work ending at 3 h, a missing figure treated as known, overflow not capped, a goal already reached not recognised, the goal ignored or taken at the wrong fraction, the autotune guard of the figures removed, banner phrase kept with the notice, banner phrase kept in the hold text.

### Guard 1 without any current sample (NOCTHOT, 2026-12-26)

For a zone that never delivered a usable current sample this run (`g4_sample_mask` clear), guard 1's current relief (`g1ct_relief_core`) skips only its current clause (`thermal_guard_input_t.g1_no_ct`, only while the HIGHEST peer's 900 s running mean commanded duty is at least 0.90 (second review M4; was the mean of the peers at 0.85), else `g1_peers_low` refuses the relief (H1); set by `nocthot_note()` in `guard3_fill_input`), for at most 30 h of RUNNING time at duty 0.85 or more and 600 C or more (`s_exec.g1nc_s`, `EXEC_NOCTHOT_LIMIT_H`); the plateau end accepts the guard 1 trip of such a zone when the window did not fall and the reading is 600 C or more (`plateau_trip_ok`). A zone with samples (also 0 A, also silent later) and every autotune run keep the current rule.

Tests: `test_g1ct` in `test_thermal_guard.c` (relieved without a sample; control without the flag; a sensor at 0 A trips; 599 C trips and 600 C relieved; falling window trips; no peer trips; peer 35.1 C away trips; peer 8 C over its setpoint trips). `test_nocthot_executor` in `test_profile_executor_prestart.c` (flag and count: only at the rail, 600 C and RUNNING; the limit edges (0.5 s before, the crossing tick, exactly at the limit, past it); pause and resume keep the count; run start and a fresh phase clear it, a carry keeps it; `at_run` never; a sensor that delivered a sample and then went silent, and a fresh sensor at 0 A, are not "never"), and the guard 1 rows of `test_g4climb_executor` (flat window ends short for one and three zones; no duty seconds, 599.9 C, no reading, falling window, peer far below, peer in ride-through, abrupt stop, J7 at the target on one zone, a sensor that delivered samples: each keeps the fault).

Second review (2026-12-27, `docs/sim/NOCTHOT_STUDY.md` section 10): the finished-short notice names the zone that really tripped (`wzr.end_z1`; `test_g4climb_executor` trips zones 0, 1 and 2 on a kiln without a sensor: zone and reading are that zone's, mask 7) and the stall end names every zone on a sensor-less kiln (`test_stallend_goal_reached_wiring`); `test_nocthot_executor` pins the 30 h limit, 0.90 and 900 s and has the highest-peer rows (peers 0.95 and 0.50 relieved, both at 0.85 not); LCD lines `test_ui_page_home_graph.c` (at most 58 characters, name the thermocouples) and `test_ui_e8_lcd_regressions.c`; `sim_realexec` self-check rows `noct` (ownerkiln2 without sensors at 80 and 70 % power finish short instead of a guard 1 fault). Negtest mutations: 16 (section 8) plus 17 for H1 and M3 (section 9) plus 12 for the second review (zone stored, status ignores it, stall end zone and mask, gate on the mean, lowest instead of highest, 0.85, 20 h, three LCD lines, flag not passed, relief gate always shut in the self-check), all caught; two further self-check mutations (the guard 1 and guard 4 plateau-end tests of a never-sampled zone) were MISSED: the pinned sim_realexec noct rows end by another path, so those two lines are pinned only by the unit tests. Listed in `docs/sim/NOCTHOT_STUDY.md`.

### Plateau end (G4CLIMB, 2026-12-25)

A guard 4 drift trip (below the band, at the rail the whole period) and a guard 1 heating-failed trip (with a live current sensor showing current in the last 3 relay-on seconds; for a zone that never delivered a current sample, the NOCTHOT rule above) end the firing as finished short, reason `plateau_end`, when the zone has the plateau shape (`profile_executor_plateau.h`). Heat is off at the trip second; no fault latch. Tests: `test_plateau_shape.c` (shape, history, current rule), `test_profile_executor_prestart.c` `test_g4climb_executor` (guard 4 with and without a sensor, guard 1 with a sensor, guard 1 sensorless = finished short unless the window fell, dead element = fault, shape/peer/run clauses), `sim_realexec.c` rows (`g4follow`, `onezone1a` veto and late-death rows), `test_dashboard_exec_http_handlers.c`, `test_telemetry_format.c`, `test_lead_end_notice.js`. Study rows: `docs/sim/G4FOLLOW_STUDY.md` 12.5. Review fixes (12.6, 2026-12-26): a zone that delivered usable current samples but never showed current is a fault, not a sensorless guard 4 end (`g4_sample_mask`; `test_g4climb_executor` rows and `test_g4climb_duty_cycle_age` in `test_profile_executor_prestart.c`); a usable safety thermocouple at the target, or one zone far from the zone, keeps the fault (`j7w_testifies_against`); on/off and monitor-only peers are skipped; the LCD line `ui_page_home_finish_short_text` (`test_ui_page_home_graph.c`, `test_ui_e8_lcd_regressions.c`). Peer-relative shape (C10G4, 2026-12-26, `docs/sim/C10G4_STUDY.md` section 11): when only the fall clause (-1.0 C per 10 min) or the abrupt-stop clause refuses a zone, `plateau_shape_ok_peers()` accepts it if each of its last two climbs is at most 0.25 C per 10 min below the mean climb of its peers (active, driving, not faulted, not held, not in ride-through or following, full history) and not under -3.0, and any abrupt stop is shared (the peers' climb fell by at least half as much); no usable peers, or a held or faulted tripping zone: today's test only. Tests: `test_plateau_shape.c` `test_shape_peers` (limits at their edges), `test_profile_executor_prestart.c` `test_c10g4_executor` (through `finish_short_plateau_end`). Review fixes (2026-12-26, `docs/sim/C10G4_STUDY.md` section 12): the peer rule is offered only when none of the zone's own four climbs exceeds 2.5 C per 10 min (unit rows at 2.49 / 2.51 in `test_shape_peers`, executor rows at 2.49 / 2.51); executor rows for the neighbour choice (on/off, monitor-only, invalid reading and faulted neighbours excluded, own faulted zone; a ride-through neighbour cannot be reached there, `plateau_peers_ok` refuses it first). Cost, measured: lid rows 14 of 120 and weak-element rows 14 of 324 changed from fault to finished short before the own-climb limit (12 of the lid rows are `ownerkiln3` cone 10, which ends that way without a lid; 6 of the weak-element rows are slow fades); a finished-short end sets no zone latch (the next start is not refused), the reboot record says DONE, the event log says "firing done" (warning, note `plateau zN`), the LCD shows no fault reason and no zone-faulted flag goes to the Pico. LEADBACK round 3 (2026-12-27): a finish-short verdict (this section, the drift end, the guard 1 one-zone end and the stall end) is deferred once per run (not per segment) while the lead back-off holds a zone back that is under its setpoint (back-off latched off for the rest of the run, windows restarted); the verdict then stays valid for the run, a later guard 4 / guard 1 trip on such a zone ends finished short without the shape clause (guard 1 also without the falling-window clause, and without current where the zone has no sensor); current, rail, peer and safety-thermocouple evidence stay. Tests: `test_profile_executor_prestart.c` `test_leadback_defer` (no back-off, a zone at its setpoint, deferral and latch, faulted zone, second verdict, other zone's verdict, new segment, current gone, rail lost, guard 1 with and without sensor, falling window, current under half, run end, engagement, stall end), `test_leadback_review` and `test_leadback_review2` (below); `sim_realexec.c` keeps its pins `finshort` (34525 s) and `g4follow` (33861 s) at the origin/dev values (no verdict is deferred there; the self-check also prints the end reason). Study: `docs/sim/LEADBACK_STUDY.md` Round 3.

### Deferral of a finish-short verdict (LEADBACK round 3 review fixes, 2026-12-27; host simulation only, `docs/sim/LEADBACK_STUDY.md`)

| Guard | Case | Expected result |
|---|---|---|
| **4** / **1** | Verdict while the lead back-off withholds heat; a weak-zone release happened earlier | No deferral, the verdict stands. Test `test_leadback_review` (prestart). |
| **4** | Verdict deferred; the zone gains less than 3 C in the following hour (10 minute means) | Verdict stands after the hour. Asked at the first tick it can be judged (the zone reads, the firing waits), never used up unjudged. Test `test_leadback_review`, `test_leadback_review2`. |
| **4** / **1** | A reading gap (a thermocouple of any driving zone is held, in ride-through or without a sample) after the deferral | Only a gap of more than 60 s restarts the response clock and the hourly heat-work look, at most 3 times between two judgements; a shorter gap restarts nothing. Test `test_leadback_review2` (30 s, exactly 60 s, 61 s, the 4th long gap, the judgement gives the restarts back). |
| **4** / **1** | A later trip with a remembered verdict | Waived only for a reading of at least 600 C, at most 5 C under the zone's 5 minute mean, own last 10 minutes at least -1.5 C (or within 0.5 C of peers and at least -5 C); not for a ride-through, held or invalid zone. |
| any | Over-fire end: while the firing waits (ramp lock held, or a hold that waits for a zone or is stopped by the ramp lock) a driving zone has 0.30 cone more heat work than the plan; looked at every 10 minutes | Ends finished short, no fault; 0.29 cone, a timed hold, an exempt zone and fewer than 10 minutes go on. Test `test_leadback_review2`. |
| any | HOLDCAP: the weak-zone hold-back reached its cap (`stretch_max_pct` of the planned time, 33000 to 35000 s), the weak zone was released, the other zones became laggards in turn, and no zone is a lead any more; the plan has no programmed cool | The hottest laggard's heat work (coast included) is the lead excess for the 0.30 cone lead cap only (never the equal miss): the firing ends finished short, no fault, instead of running its whole hold. Test `test_weak_release` (`wzr_forecast_lag_lead`, `wzr_decide` with `e_lag_only`); study `docs/sim/HOLDCAP_STUDY.md`. The equal-miss end also acts once E is valid (near_eval makes the rule look every tick): it needs E >= S and E >= 0, lands at +0.00 to +0.08 (+0.26 once); a slower evaluation would bring the over-fire back. |
| any | After a pause the clocks wait until the zone has its old temperature back, as long as it climbs: the mean of the last 5 minutes of each hour at least 10 C over the mean of its first 5 minutes (a kiln that heats back up gains 60 to 80 C an hour; the 3 h cap of the review fixes ended healthy firings while the kiln was still 100 to 200 C under its old temperature) | Test `test_leadback_review2`: 5 h at 12 C an hour waits, 9 C an hour goes on and the response test starts from the present level, a flat kiln with 3 C noise and 8 C switching steps is not kept waiting. |
| any | A thermocouple drop does not end that wait: ticks without a reading are left out of the means, and with the zone's thermocouple lost the lowest zone that reads shows the climb (fourth review) | Test `test_leadback_review2`: a drop in the first and in the last 5 minutes, a lost thermocouple, a kiln with no reading at all, a second pause inside the wait. |
| 4 | After a deferral the finish-short drift end is skipped while the zone's last 10 minutes rose by at least 1 C; at 3 C an hour, or without a deferral, it ends as before | Test `test_finish_short_drift_end`; 270 fault rows after a deferral identical. |
| any | The over-fire look (0.30 cone) also runs while the clocks wait after a pause (L1) | Test `test_leadback_review2`. |
| any | No deferral when the schedule maps to no cone set (L2): the over-fire end and the 12 h rule would be blind, the old end stands | Test `test_leadback_review2`. |
| any | GLAZEHOLD-G1 simple rule: a guard 1 or 2 trip after the program's highest peak, zone at 600 C or more with proven current and healthy driving peers, ends finished short (`glaze_end`, 10) naming the zone; faults before or at the peak, with no current, an old current, a faulted, riding-through or far-below peer, weld seconds, a reading unchanged 300 s, guard 4, autotune, continue-on-trip, paused. | `test_profile_executor_prestart.c` `test_glaze_end_rule` (1 to 3 zones, guard 1 and 2), `test_dashboard_json.c`, `test_ui_page_home_graph.c`, `test_lead_end_notice.js`, `test_boot_finish_short.js` |
| any | The 0.30 cone end and the 12 h end have their own release reasons `overfire_end` (8) and `slow_end` (9), not `plateau_end`: the page says one zone already had enough heat work / the kiln climbs too slowly to finish within a day, no "check the elements" (web `leadCapEndNoticeHtml`, LCD `ui_page_home_lead_end_text`, event note `hwcap zN` / `slow zN`) | `test_leadback_review2`, `test_lead_end_notice.js`, `test_ui_page_home_graph`, `test_dashboard_exec_http_handlers`. |
| any | Run-on limit: 30 h need ends, 20 h need goes on, 12 h before, never in a timed hold or programmed cool (asked while the firing waits: arrival wait or ramp lock, also a hold the lock has stopped); a cone offset change between two hourly looks gives no rate | `test_leadback_review`, `test_leadback_review2`. One deferral and one latch per run; run start clears it (`test_profile_executor_store_link`); a live plan edit clears the verdict. |
| any | Status and event | `weak_release.deferred` stays set until the next run start (the thermocouple hint of the end notice), `deferred_wait` only while the firing is running and still climbing or waiting (`test_dashboard_exec_http_handlers`, `test_leadback_review2`, `test_profile_executor_store_link`); event code 11 once per deferral, not again after a pause (`test_telemetry_format`, `test_event_log`, `test_event_log_decoder`); the dashboard line shows only while `deferred_wait` is set, the equal-miss thermocouple hint also after the end (`test_lead_end_notice.js`). `sim_realexec` pins `finshort` and `g4follow` are at the origin/dev values. |
| any | Log text of an end by rule | The log line of the one hour rule, the 0.30 cone rule and the 12 h rule names its own reason (not the 3 h of the stall end). |

### Pause and resume (PAUSEFIX, 2026-12-26; host simulation only, `docs/sim/PAUSEG4_STUDY.md`)

| Guard | Case | Expected result |
|---|---|---|
| **4** `DRIFT` | A pause that cooled a zone past its ramp-lock band, then resume | The first tick after the resume steps the shared setpoint back to the coldest driving zone, so guard 4 no longer trips 10.0 minutes after the pause; guard 4 itself is unchanged. Tests `test_pausefix_*` (prestart). |
| **1** `HEATING_FAILED` | A dead element after a resume | Found by guard 1 as late as in a firing without a pause (median 32 min, up to 250 min in the sim), no longer by the pause artifact at +10 min. |
| **4** / **1** | A thermocouple that slips during a pause, one zone (-40 C and more over 0 to 60 s; 1 s sampling against a 30 to 60 s old reference, 16 C + 12 C/min allowed; the same test runs while running) | No step back (marked "fell in the pause", reading-step notice after 60 s), guard 4 at +10 min as before the package (150 of 150 sim rows). A later second pause (5 s, 30 s or 180 s after the first resume) and a slip while running followed by a pause keep the mark: 47 of 48 one-zone rows trip guard 4 (the 48th, cone 6 at -30 C, finishes at -0.16 cone as without the pause). A +15 C spike of the contact for 1 or 5 s does not clear the mark (a rise must last 30 s). Tests `test_pausefix_r3_marks_survive_a_second_pause`, `test_pausefix_r3_rise_must_last_30s`, `test_pausefix_r3_allowance_16_and_low_reset_at_pause`. Slips of 24 to 36 C a minute or slower (5 minutes: -40 to -100 C) stay hidden as in an unpaused firing; a one-zone lid that recovers slower than the kiln cools is treated as a slip. Tests `test_pausefix_one_second_sampling`, `test_pausefix_dip_across_the_resume_tick`, `test_pausefix_offset_edit_in_the_pause`. |
| **4** | A second short pause during the climb back (hold or relay/IO) | The climb continues, the setpoint does not jump to the hold target; no guard 4 at +10 min. Test `test_pausefix_second_short_pause_in_the_climb`. |
| **4** / **1** | All driving zones fall within 2 s of each other (a common electrical drop), 2 or 3 zones | Marks kept, no step back, the reading-step notice is raised, guard 4 at +10 min as before the package (three zones, -30 to -100 C, cone 04 and 6: all 8 rows). Falls 2 to 60 s apart are a lid: marks ignored, the notice is raised, stepped back. Test `test_pausefix_r3_common_drop_versus_lid`. |
| **4** / **1** | The same slip on three zones | The marked zone is left out, the setpoint steps back to the coldest unmarked zone; the guards that watch the marked zone act as without the package (guard 4 at +10 to +415 min or a short finish). |
| **4** | A pause near the power limit, then a real fault (dead element, breaker off, detached, frozen, slide, weld) | Guard 4 allowance after the resume (armed only after a loss under 70 C, 6 h from the resume counted inside and outside the band and renewed by every new pause, calibrated floor follows the highest reading, spent within 3 C of the pre-pause reading, inside guard 4's band or with the full old reading back, only after the first 20 minutes, ends when the zone is the odd one out). Nothing found on origin/dev is lost in 192 fault rows; a slide of 0.3 C per minute after a 300 s pause trips 14 to 35 min later, a slide of 1 C per minute 5 to 10 min later. Tests `test_pause_allowance` (11 checks), `test_pauselim_at_limit_resume`, `test_pauselim_long_pause_sampled`, `test_pauselim_second_pause_keeps_reference`, `test_pauselim_recovering_and_peers`, `test_pauselim_wait_start_and_climb_rule`, `test_pauselim_plateau_end_waits`, `test_pauselim_one_zone_wait_only_under_old_reading`, `test_pauselim_put_off_end_runs_over_look` and the drift-end checks in `test_finish_short_drift_end` (the wait after a pause, the 20 minute settle, the climb rule); rows in docs/sim/PAUSELIM_STUDY.md |

### ONEZONE-G1 (2026-12-27)

One zone, no peers (separate J7 allowed, J7 testimony still refuses): plateau abrupt-stop floor 8.0 C per 10 min (`PLATEAU_ONEZONE_DECAY_FLOOR_C`), one combined condition with the LEADBACK deferred verdict. Guard 1 window: reading jumps of 4 C per second of tick or more (up to 30 C) are summed; a net fall is given back, at most the largest single step down; a rise is never taken away; no lead credit for 90 s after an edge; arrival allowance (window best reading over the current one, at most the smaller of the last two steps) only while edges of both directions are within 90 s (`g1_up_c`/`g1_down_c` zeroed when their memory ends). `j7w_end_ok` uses the same window rise. Tests: `test_g1_edge_steps` (`test_thermal_guard.c`: even and uneven edges, noise with steps, detach 6 C/s, single drop with and without an old pair, arrival in noise), `test_shape_onezone_floor` (`test_plateau_shape.c`), `G4C_ENDS`/`G4C_FAULT` one-zone rows in `test_g4climb_executor`, `test_profile_executor_prestart` (deferred verdict on one zone, separate J7 agrees/disagrees, give-back and lead credit in `j7w_end_ok`).
