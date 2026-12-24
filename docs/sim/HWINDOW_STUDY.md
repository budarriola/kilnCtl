# HWINDOW study: the heater window against kiln speed and relay kind

Owner request (2026-12-24): "consider the time period that the duty cycle is applied over based on how fast or slow the kiln. 1 min may be too short for large kilns causing excessive element wear".
Package hwindow. Measure and recommend only; no production code changed. Marks: MEASURED = host sim or the live log, ARGUED = reasoning or a model I wrote, UNMEASURED = said so.

## Summary for the owner

1. Your kiln's relays are stored as `ssr` (`relay_life` in `/api/status`). A solid-state relay has no contacts to wear, so for you the window is only a control question, not a wear question. MEASURED: a 30 s window (already allowed today, 30 s is the smallest the config accepts) halves the temperature ripple at the thermocouple and gives the same cone error as 60 s. A 60 s window is not harmful, 30 s is slightly better.
2. "1 minute is too short" is TRUE for mechanical relays and contactors and not for element wear. Each heating pulse is two contact operations; at 60 s a zone does about 1000 to 1400 operations per cone 6 firing (MEASURED in sim, 1020 to 1100 transitions; the live log runs at the ceiling of one pulse per window). Doubling the window halves that. It does NOT hold for the element wire (ARGUED, model below): the wire swings tens of kelvin per cycle, against about 1200 K for the one cold start of every firing.
3. The window cannot just be made long. MEASURED: 120 s still fires correctly on the fast plant, at twice the ripple; 180 s faults in 4 of 18 rows (and 1 of 18 on a plant three times slower), 300 s in 18 of 18; the rows I opened were guard 3 false trips. Windows under 30 s are impossible with the 10 s minimum on-time (9 of 18 rows fail at 10 s).
4. Recommendation: keep 60 s as the default. Add a rule that picks the window from the measured full-power heating rate and the relay kind (section 6). For your SSR kiln the rule returns 30 to 60 s: a settings change you can make today (30000), no build. For a mechanical relay on a slow big kiln it returns 90 to 120 s. A build is only needed for the rule itself and, if you want windows under 30 s on SSRs, to lower the owner-set 10 s floor for the SSR type (not recommended: the gain below 30 s is small, see 4.2).

## 1. Where the window lives (code, file:line on origin/dev cadbcf949)

- Defaults: `HEATER_DEFAULT_WINDOW_MS 60000`, `HEATER_DEFAULT_MIN_ON_MS = HEATER_MIN_ON_MS_FLOOR 10000`, `HEATER_DEFAULT_MIN_OFF_MS 2000` (`drivers/control/heater_output.h:84-86`). Your kiln reads min_off 100 ms: stored per zone, the code default is 2000.
- Floor: `HEATER_MIN_ON_MS_FLOOR 10000u` (owner 2026-08-28), `heater_output.h:49`. Raised to in `heater_output_duty_ex` (`heater_output.c:76-81`), clamped to the window (`:95-97`). Running hold: once on, an off decision waits for 10 s of continuous on-time (`:117-130`). `heater_output_force_off` (every trip) ignores the floor.
- Duty to on-time: `on_ms = duty * window_ms`; below min_on it renders OFF for the whole window (dropped pulse); within min_off of the window it renders full on (`heater_output.c:100-112`).
- Config rule: `window_ms >= HEATER_MIN_WINDOW_MULTIPLE (3) * max(min_on, 10 s)` so 30 s minimum, `ZONE_HEATER_WINDOW_MS_MAX 600000`, `ZONE_HEATER_MIN_ON_OFF_MS_MAX 60000` (`persist/zones_config_accessors.h:271-272, 378-397`; enforced in `zones_config_set_heater_cfg_no_save`, `zones_config_accessors.c:2013-2037`, `zones_http` parse, backup import `backup_import.c:2054`).
- Stored PER ZONE: `zone_cfg_t::heater_window_ms / heater_min_on_ms / heater_min_off_ms` (0 = default). `timing_profiles` is NOT the heater window: `zone_timing_profile_t` holds guard timing (`guard_progress_duty_min`, `progress_window_s`, drift, frozen, cross-zone period, bang-bang hysteresis, cooling-limited, `ramp_lock_band_c`; `zones_config_accessors.c:2100-2300`).
- UI: zones page inputs "Window (>= 3x min on)" min 30000, "Min on" min 10000 (`zones_page.html:1725-1726`); the setup wizard only passes the stored values through (`setup_wizard_page.html:844-845`): it does NOT size the window from the kiln size, although `zones_cfg_t::kiln_volume_dl` exists. PcTools: `config_presets.py:520`.

### Everything that assumes or depends on the window (the coupling list)

| # | Where | Dependence | Status |
|---|---|---|---|
| 1 | `profile_executor_run.c:1435-1446` | Zone i starts its window at `rank*window/n_active` (staggering); each zone's own window length | follows the window; with different windows per zone the offsets drift |
| 2 | `profile_executor.c:2267-2300`, `profile_executor_pid_tick.c:359-369` | max-simultaneous-relays cap: a denied zone books `deferred_on_ms` and is repaid in its next window (credit capped by `at_bp_cap_duty`, scaled by window) | longer window means longer debt delay |
| 3 | `profile_executor_at_boot_pi.c:103`, `autotune_boot_pi.h:25` | first-heat limit `boot_pi_window_cap(duty, window_s, min_on_s)` uses the window; the boot PI's own blocks are a fixed `BOOT_PI_BLOCK_S 60` and a 300 s slope window (5 blocks) | blocks are not tied to the window; a 120 s window means only 2.5 pulses per slope window |
| 4 | `autotune_engine.c:393, 1788, 1867`; `autotune_engine_allzones_relay.c:154, 212, 347, 1231` | autotune relay step, persistence ("one heater window: ticks at 1 Hz = window_ms/1000, up to 600 s"), relay heater_cfg, dead-time measurement in window seconds | all take the zone's window (fallback 60 s); NOT measured with another window (see 8) |
| 5 | `profile_executor_feedforward.c:137-143` | `pid_range_from_model(..., window_s, ...)` | uses the window |
| 6 | `profile_executor.c:2560-2562`; `thermal_guard.c:373, 902, 1177, 1143, 1261-1270`; `thermal_guard.h:641-644` | guard 3 ("relay held off": positive duty rendered off for a whole window, `on_ms_this_window == 0`) arms the CT evidence after `GUARD3_CT_WAIT_S` 30 s and trips after 60 s of current; guard 4 below-band relief and the at-rail logic treat held-off ticks as off | the false trips at 180 s and 300 s (MEASURED) are in this area; mechanism NOT traced |
| 7 | `ridethru_window.c:34-86`, `profile_executor_ridethru.c:474-475` | ride-through duty band from window, min_on, min_off | uses the zone's values |
| 8 | `heater_output.c:16`, `relay_cycles` (`persist/relay_cycles.h:71`), `dashboard` relay_life | cycle counter counts EVERY transition (on and off), and `RELAY_RATED_LIFE_CONTACTOR 100000` is compared with that count: one pulse is 2 counts | conservative by 2 against a datasheet "operations" figure (an operation is one close or one open on most sheets: then equal) |
| 9 | `ramp lock` (`profile_executor_ramp_assist.c`, band 25 C) | not tied to the window (temperature band, absolute seconds) | no coupling found (ARGUED from reading, not run) |
| 10 | Pico S14/S15 current checks (`SaftyFW/src/safety_guards.h:268-330`) | per-channel normal current against relay command | no window constant found; UNMEASURED with a long window (guard 3 in the ESP is what trips in the sim) |
| 11 | Guard windows 1, 2, 4 | absolute seconds (G4 600 s etc.) and rates, not window multiples | no coupling found except via held-off ticks (6) |

## 2. Physics: what wears with switching

### 2.1 Contacts (ARGUED, textbook plus the firmware's own budget)
A mechanical relay or contactor wears per operation (arcing at make and break, contact erosion): wear is proportional to operations, so fewer operations per hour is strictly better. Solid-state relays have no contact wear; they have a thermal life that depends on heatsinking and on the on-time average, not on switching count. The firmware budget uses 100000 operations for a contactor (`relay_cycles.h:71`, no datasheet in the tree, "mercury" 1000000). Resistive 15 A loads at 240 V are the hard case for a small contactor; the real rating of the part you buy is the unknown.

### 2.2 Element wire (ARGUED, a model I wrote: `data/hwindow/element_swing.py`, output `element_swing.txt`)
FeCrAl (Kanthal A1) wire life is dominated by oxidation and creep at the wire temperature (a hotter wire is shorter lived), with an additional loss from thermal cycling that cracks the alumina scale (damage grows with the size of the temperature swing, and with cycles). I recall the manufacturer's standard life test cycles the wire 2 minutes on, 2 minutes off (recalled, not verified here). I did no web search; no source is cited for the exponent below.

Model: round wire, first order, `tau_w = rho*c*d/(4*h_eff)`, steady rise above the chamber at full power `dT_full = q''/h_eff`. Assumptions: AWG 11 (2.3 mm), 3600 W at 240 V, 44 m of wire, 0.319 m2, surface load 1.13 W/cm2, rho 7100, c 700, emissivity 0.7. Straight wire gives tau_w 24 s at 600 C, 8 s at 1000 C, 5 s at 1220 C. A coiled wire in a groove sheds heat worse, so the real tau_w is larger: sensitivity 20, 45 and 90 s is in the output. Peak-to-peak wire swing per cycle (K), straight wire:

| chamber | duty | 2 s | 10 s | 30 s | 60 s | 120 s | 300 s |
|---|---|---|---|---|---|---|---|
| 600 C | 0.2 / 0.8 | 1.3 | 6.3 | 18.6 | 35 | 59 | 86 |
| 600 C | 0.5 | 2.0 | 9.9 | 28.7 | 52 | 80 | 93 |
| 1000 C | 0.2 / 0.8 | 1.3 | 6.2 | 16.4 | 25 | 31 | 33 |
| 1000 C | 0.5 | 2.0 | 9.6 | 23.6 | 31 | 33 | 33 |
| 1220 C | 0.2 / 0.8 | 1.3 | 6.0 | 14.1 | 18.7 | 20.6 | 20.8 |
| 1220 C | 0.5 | 2.0 | 9.2 | 18.5 | 20.7 | 20.8 | 20.8 |

Sensitivity (any chamber temperature, tau_w with dT_full scaled to it), duty 0.5: tau 20 s: 2.0 / 9.8 / 28 / 50 / 72 / 79 K; tau 45 s: 2 / 10 / 29 / 57 / 104 / 166 K; tau 90 s: 2 / 10 / 30 / 59 / 114 / 243 K (windows 2 / 10 / 30 / 60 / 120 / 300 s). The swing saturates at `dT_full` once the window is much longer than tau_w, and falls roughly linearly with the window when it is shorter.

What this means: a window of seconds (SSR) keeps the wire within a few kelvin of constant. 60 s gives 20 to 60 K, 120 s gives 20 to 115 K. The comparison that matters is the one cold start per firing, about 1200 K. With damage per cycle proportional to swing^m (m unknown, 2 to 4 is the usual range for thermal fatigue): 1000 cycles of 40 K cost 1.1 cold starts at m = 2, 0.04 at m = 3, 0.001 at m = 4 (table in `element_swing.txt`). So at m = 2 the cycling could matter at the long end, at m of 3 or more it is negligible. Unknown: the exponent, the real wire tau_w, whether a temperature swing at 1200 C has a threshold below which scale does not crack, and the chamber ripple adds to the wire swing.

### 2.3 Verdict on "1 minute is too short"
- Mechanical relay or contactor wear: yes, a longer window helps in proportion (halves operations per doubling). 
- Element wear: no evidence from this model that 60 s is harmful; shortening to seconds helps only if m is about 2; lengthening to 120 s adds swing for no gain on elements. If anything the element argument points the other way (shorter).
- Your SSR kiln: neither concern applies at 60 s.
Unknowns: relay rated life of the part actually fitted, element wire diameter and tau_w, the exponent m, how much real element failures come from switching at all (cold starts and peak temperature probably dominate).

## 3. Control effect (MEASURED, host sim, real executor)

Harness: `sim_realexec` (real `profile_executor_run`, owner-real tube plant, tube lag, noise 0.3 C, CT feed and the Pico model in the loop), the g1slow plants `R_0/1/2_22000` (nominal, fast, slow variants), profiles cone 04 / 6 / 10, hold 0 and hold 10 min, 3 zones, `RX_MAX_RAMP=1000`. Test-side change only: `HW_WIN_MS`, `HW_MINON_MS`, `HW_MINOFF_MS` env hand every zone that timing (stub in `test_profile_executor_prestart.c`), and `HWSTAT` counters in `sim_realexec.c` (edges, pulse lengths, commanded versus delivered duty, centered-moving-average ripple of the true sensor node S and of the element node E; hold ripple counts only dwelling above 600 C). The harness cannot run `RX_ONEZONE` / `KILN_ONEZONE` (not on this base) and there is no small fast kiln preset in `sim_realexec`: the "fast" variant (variant 1) is the fastest plant measured. The host sim is about 3 times faster than your kiln in response lag; heating rate K/tau in these plants is 4.8 C/min (zone 0 of variant 0).

Minimum on-time: two variants. (a) Mechanical: kept at the 10 s production floor for every window (the floor is what protects the contacts, and sub-10 s pulses do not exist in production). Windows under 30 s are then refused by the config; the harness bypasses that check to show why. (b) SSR: prototype with the floor made a variable (`hw_floor_proto.patch.txt`, scratch build, never committed applied) at 1 s, min_off 100 ms.

Nominal-mass plants, 18 rows per window (3 variants x 6 profiles). "failed" = ended in a fault. Pulses = heating pulses per zone per cone 6 firing (median). Ripple = rms of the true tip temperature about a 10 minute centered average during the 10 min peak holds (3 profiles x 3 variants); max-dev the largest.

Mechanical, floor 10 s (`data/hwindow/summary_mech_floor10s_nominalmass.txt`):

| window | failed | pulses/zone cone 6 | cone error median / max | hold ripple rms median / max | delivered / commanded |
|---|---|---|---|---|---|
| 10 s | 9/18 | 339 | 0.29 / 0.53 | 5.7 / 6.5 | 0.48-0.75 |
| 30 s | 0/18 | 1025 | 0.14 / 0.63 | 1.5 / 1.9 | 0.91-1.03 |
| 60 s | 0/18 | 528 | 0.14 / 0.77 | 2.7 / 3.5 | 0.93-1.00 |
| 120 s | 0/18 | 248 | 0.32 / 0.74 | 6.6 / 9.3 | 0.94-1.01 |
| 180 s | 4/18 | 165 | 0.75 / 1.37 | 6.6 / 17.9 | 1.01-1.06 |
| 300 s | 18/18 | - | - | - | - |

Failures (reasons read on one row each, cone 04 nominal plant; the other failing rows were not opened): 10 s, guard 2 (wrong direction), because a 10 s window with a 10 s floor can only deliver 0 or full (delivered is about half of commanded); 180 s and 300 s, guard 3 ("relay off but element current flowing"). All 18 rows fault at 300 s. Cone error is the largest absolute of the three zones, cones 04 / 6 / 10. "Dropped pulses" show up as delivered/commanded below 1: at 30 s a duty under 0.33 renders off, at 60 s under 0.17, at 120 s under 0.083; the PID makes it up (delivered/commanded 0.91-1.03).

SSR, floor 1 s, min off 100 ms (`summary_ssr_floor1s_nominalmass.txt`):

| window | failed | pulses/zone | cone error median / max | hold ripple rms median / max | delivered / commanded |
|---|---|---|---|---|---|
| 5 s | 0/18 | 5948 | 0.06 / 0.64 | 1.3 / 1.75 | 1.14-1.23 |
| 10 s | 0/18 | 3149 | 0.05 / 0.64 | 1.2 / 1.4 | 1.07-1.13 |
| 20 s | 0/18 | 1593 | 0.09 / 0.63 | 1.3 / 1.5 | 1.03-1.06 |
| 30 s | 0/18 | 1065 | 0.10 / 0.63 | 1.5 / 1.9 | 1.02-1.05 |
| 60 s | 0/18 | 532 | 0.11 / 0.62 | 2.7 / 3.4 | 0.95-1.01 |

Reading: below 30 s the ripple stops improving (1.2 to 1.3 C: the tube and noise floor), cone error does not change, and the SSR's operation count does not matter. So windows under 30 s buy nothing measurable.

Plant three times slower in thermal mass (`RX_CTOT_X=2` on the 1.5x files, real executor, floor 10 s; `summary_mech_floor10s_mass_x3.txt`, heating rate K/tau 1.6 C/min): ripple scales with window and heating rate, as the first-order estimate says (chamber peak-to-peak about R*W*D*(1-D)).

| window | failed | pulses/zone | hold ripple rms median / max |
|---|---|---|---|
| 60 s | 0/18 | 461 | 0.9 / 2.1 |
| 120 s | 0/18 | 229 | 1.2 / 2.5 |
| 180 s | 1/18 | 151 | 2.0 / 4.8 |
| 240 s | 1/18 | 105 | 2.9 / 6.0 |

The cone error medians in that table (1.7) are dominated by zone 0, which is power-limited on that plant (it cannot hold the ramp at any window) and are not a window effect; zones 1 and 2 stay at 0.1 to 0.3 for 60 to 240 s. The one failure at 180 s and 240 s is a fault (v2 C10 and v1 C10); trip reason not extracted.

Autotune: NOT measured. The all-zones autotune and the boot PI take `window_ms` from the zone config (couplings 3 and 4), so a different window changes the relay step shape and the dead time it measures. A study would need `sim_autotune_*` rows with `heater_window_ms` set; I did not run any.

## 4. The real kiln log (MEASURED, read only)

Source `logs/kiln_runs/autotune_2026-12-24` (`poll.jsonl` `status.relay_cycles`, `readings.csv`), script `data/hwindow/kiln_log_ops.py`, output `kiln_log_ops.txt`. Bringup phase of the 14 h autotune, 1.07 h since the first cycle, duty 0.15 to 0.27 at 100 C:
- Cycle counter (counts both edges): zone relays +128 / +114 / +126 in 1.07 h = about 120 / 107 / 118 transitions per hour per zone = 60 / 53 / 59 pulses per hour: one pulse per 60 s window, the ceiling at W = 60 s. Relay 0 (the spare) +0.
- On-time distribution (readings.csv sampled every 10.6 s, run length in samples): zone 0 56 of 64 pulses are one sample, 8 two; zone 1 55 / 2; zone 2 18 / 45. Pulses are 10 s (the floor) to about 20 s; mean on-fraction 0.18, 0.15, 0.27.
- Counter mapping: zone 0, 1, 2 land on relay_life index 1, 2, 3 (type `ssr`, no budget); index 4 is the contactor K4 (69 cycles, safety relay, unchanged through the run).

Extrapolation to a cone 6 firing (assumptions: 60 s window, pulse every window while duty is between 0.17 and 0.97, continuous on otherwise): at most 60 pulses per hour per zone, so 10 to 12 h gives 600 to 720 pulses at most, 1200 to 1440 transitions per zone. Sim cone 6 rows give 500 to 550 pulses (1000 to 1100 transitions) in about 9.2 h. At 120 s: half. For a contactor at 100000 operations that is about 70 to 100 firings at W = 60 s counting transitions the firmware way (140 to 200 counting a pulse as one operation), double at 120 s. Your zone relays are SSRs: no contact life budget applies.

## 5. Recommendation

Keep 60 s as the default. Choose the window from the measured heating rate and the relay kind:

R = k_dc / tau in C per minute: the full-duty heating rate the autotune measures (stored model; the reference plant above is 4.8 C/min, your cold first rate 6 to 7 C/min).

- SSR (no contact wear): `W = clamp( round_to_10s(60 * 4.8 / R), 30 s, 60 s )`. Constants: 60 s reference at 4.8 C/min (the measured plant), lower bound 30 s (today's config minimum, measured no gain below), upper bound 60 s (nothing to gain from longer; ripple grows). For your kiln at R of 6 to 7: 40 to 50 s, so 60 s stays acceptable and 30 s is better. MEASURED gain 60 s to 30 s at R 4.8: hold ripple 2.7 to 1.5 C rms (max deviation 9.4 to 4.7 C), cone error median 0.11 to 0.10, no change in hours, operations irrelevant.
- Mechanical relay or contactor: `W = clamp( round_to_10s(60 * 4.8 / R * 2), 60 s, 120 s )` capped at 120 s because rows fault from 180 s (guard 3 on the rows opened; 1 of 18 even on the slow plant). That gives 120 s for R of 4.8 or less and 60 to 90 s above (the 90 s step is interpolated, not run). MEASURED gain 60 s to 120 s: pulses per firing 528 to 248, hold ripple rms 2.7 to 6.6 C on the fast plant (0.9 to 1.2 on the 3x slower plant), cone error median 0.14 to 0.32 (same on the slow plant for zones that can follow). So for a slow big kiln 120 s costs almost nothing, for a fast one it costs ripple and 0.2 cone.
- On the wear question the honest answer: contact wear halves per doubling of the window; the element wire does not benefit from a longer window (ARGUED).

Not recommended: windows under 30 s (no measured gain), above 120 s (guard 3).

### Production changes a build would need (NOT done)
1. Rule function, a pure function of `k_dc`, `tau`, relay type: place it in `drivers/control` (autotune result path) and in the setup wizard JS/`zones_http` suggestion, writing the existing `heater_window_ms`; no new storage (stored per zone today), so no `ZONES_CFG_VERSION` bump and no `.dram0.data/bss` growth. The executor path gets no new locals (executor stack 3440 of 3440 B), the rule runs in the autotune/HTTP path only.
2. Guard 3 at long windows (coupling 6): trace why a held-off window with the relay off reads current in the sim at 180 s; needed before any window above 120 s, and likely before 120 s on a plant faster than the one measured. Tests: new `sim_realexec` rows with `HW_WIN_MS` in `check_sim_scenarios`, `test_heater_output.c`, `test_zones_http` / `test_zones_blob_golden` only if a field is added, wizard `test_setup_wizard.js`.
3. Autotune with another window (coupling 4): rows with 30 / 120 s; boot PI blocks (coupling 3).
4. Optional, owner decision: a smaller floor for SSR-typed zones if windows under 30 s are wanted (floor is a safety/wear constant set by the owner on 2026-08-28; the data says it is not worth it).
5. Relay-life convention (coupling 8): say in the UI that the count is transitions.
6. Pair a mechanical-relay user with the zone "relay type" setting so the rule has an input (stored in `relay_cycles` types, ESP-only today).

## 6. Not measured
One-zone large kiln (`RX_ONEZONE` / `KILN_ONEZONE` not on this base); a small fast kiln preset; all-zones autotune with another window; Pico S14/S15 with a long window; guard 3's mechanism at 180 s; real contactor ratings; real element wire diameter, tau_w and fatigue exponent; per-zone differing windows; the 90 s window; window effect on a real kiln (sim is about 3x faster in response lag).

## Reproduce
Build (worktree with this change): `powershell -ExecutionPolicy Bypass -File firmware\KilnFW\App\test\build_host_tests.ps1 -OutDir <out> -Only sim_realexec -Tier quick`.
Mechanical matrix: `docs/sim/data/hwindow/hwindow_matrix.sh <out>/kilnctl_host_tests_sim_realexec.exe m.csv "10000 30000 60000 120000 180000 300000" ""` (min on empty = floor).
SSR: apply `hw_floor_proto.patch.txt` to `heater_output.h`, build into a second `-OutDir`, then `hwindow_matrix.sh <exe> s.csv "5000 10000 20000 30000 60000" 1000 HW_FLOOR_MS=1000 HW_MINOFF_MS=100`; revert the header.
Slow plant: `HW_CT=33000 hwindow_matrix.sh <exe> x3.csv "60000 120000 180000 240000" "" RX_CTOT_X=2`.
Summaries: `python summarize.py <csv>`; element model: `python element_swing.py`; log: `python kiln_log_ops.py <kiln_run_dir>`.
Data: `docs/sim/data/hwindow/*.csv, *.txt`.
