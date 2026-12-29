# HWINDOW study: the heater window against kiln speed and relay kind

Owner request (2026-12-24): "consider the time period that the duty cycle is applied over based on how fast or slow the kiln. 1 min may be too short for large kilns causing excessive element wear".
Package hwindow. Measure and recommend only; no production code changed. Marks: MEASURED = host sim or the live log, ARGUED = reasoning or a model I wrote, UNMEASURED = said so.

## Summary for the owner

**CORRECTION (atwin, 2026-12-28).** Below, "30 s is a settings change you can make today" was true for firings only. The all-zones autotune always failed with a heater window under 60 s: its cold duty cap 0.17 gave 0.17 x 45 s = 7.7 s of on-time, under the 10 s minimum, so the relay never closed and guard 7 ended the run after 30 min (by arithmetic the same at 60 s with a minimum on-time above 10.2 s). The sims hid it (`sim_autotune_ab.c` scaled the minimum on-time with the window, the fake executor of the autotune sims always ran 60 s / 10 s). Fixed by package atwin: the cold cap is at least the smallest duty that renders for the zone's own window and minimum on-time ((minimum on-time + 1 ms) / window; 0.1667 at 60 s / 10 s, so the owner's 60 s / 10 s kiln keeps 0.17 bit for bit), and an autotune start whose timing cannot render any partial pulse is refused in words. Allowed timings are window >= 3 x minimum on-time (30 to 60 s, minimum on-time 10 to 20 s); every allowed combination now runs the all-zones autotune to its end without guard 7 stopping it (`sim_at_m1`, `case_atwin_timing`; 30/10, 45/10, 60/10, 60/20 on a 1-zone and a 3-zone kiln). It does NOT always end with a result you can save: measured in the host sim over 7 to 14.5 h runs, the small and the load-heavy plants at 30/10, 45/10 or 60/20 often ended refused or saveable on request only (for example a 15 min lag small kiln at 30/10 and 60/20, a 3-zone kiln with a 3x load at every timing), and the 3-zone `big_uncoupled` kiln at 30/10 ends with a relay limit quick result that cannot be saved; 60/10 behaves as before the change. The start text now says so in plain words for the timings that need the harder first heating, and the heater window settings are unchanged. The relay type is not an input of any controlling code (it only feeds the wear count), so SSR and contactor behave the same here. Cost: at 30 s / 10 s the first heating runs at duty 0.333 instead of 0.17 until the first response is measured (45 s / 10 s: 0.222; 60 s / 20 s: 0.333); the first-heat limit acts on small fast kilns (over 20 C/min), not on big ones, so a big kiln gets the full harder first heating.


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

## 7. HWINDOW-G3: why a long window faults a healthy kiln (traced and measured 2026-12-24)

Question: the config accepts a heater window of 30 s to 600 s, but section 3 showed rows ending in a fault from 180 s. Marks: MEASURED = real executor in `sim_realexec` (selfcheck "all passed" on the unmodified build and on the candidate build); READ = code reading only, not run. Base: origin/dev `cadbcf949` plus the study commit. Scripts `data/hwindow/hwg3_run.py` (rows, parallel), `hwg3_tables.py`; data `base_*.csv` (dev), `candA_*.csv` (candidate A), `fault_weld_*.csv`, `g3dbg_*.csv` (first coarse run with the overshoot trace); candidate patch `g3_window_wait_candA.patch.txt` (not applied). Plants: nom = the three g1slow plants (nominal, fast, slow) x 6 profiles = 18 rows; x3 = the same with 3 times the thermal mass (`RX_CTOT_X=2`, 18 rows); oz = the large ONEZONE kiln (`RX_ONEZONE=1`, `reh_v{0,2}_c{22000,33000,44000}`, 6 plants x 6 profiles = 36 rows; the switch is on this base).

### 7.1 The mechanism (MEASURED trace, 180 s and 300 s on the nominal plant, cone 04)

`heater_output_duty_ex` (`heater_output.c:100-112`) fixes the on-time of a window when the window starts and never revisits it. A PID duty that falls to 0 in the middle of a window therefore leaves the relay ON for the rest of the window (up to W seconds; at duty 0.97 the whole window). Guard 3 judges the PID duty, not the relay: its heat-off window opens when `commanded_duty <= 0 || relay_held_off` (`thermal_guard.c:373, 902`), with the relay still on and drawing current. Trace at the trip tick (180 s window, zone 1): `commanded duty 0.000, relay_on 1, on_ms_this_window 173984, window elapsed 168 s, CT 14.0 A (threshold 3.0 A), off_window_elapsed 80 s, ct_weld_s 51 s`; at 300 s: `on_ms_this_window 300000, window elapsed 298 s, off_window_elapsed 84 s, ct_weld_s 55 s`, measured temperature 495 C against a setpoint of 479 C. No weld exists: the relay is doing what the window quantizer told it to.

Window-dependent assumptions in guard 3 (file:line, all verified in the code):
1. CT path: `GUARD3_CT_WAIT_S` 30 s then `GUARD3_CT_SUSTAIN_S` 60 s of current (`thermal_guard.h:640-644`, used in `guard3_ct_step`, `thermal_guard.c:342-364`). The design holds only if the committed on-time left after the PID reaches 0 is under 30 + 60 = 90 s. At W = 60 s the leftover is at most 60 s (margin 30 s); the margin is gone at about W = 90 s and the trip needs the leftover to be that long, which is why 120 s passed by luck (see 7.3). The trip text is "relay is off but element current is flowing".
2. Temperature path: `RUNAWAY_MARGIN_C 20 C` (`thermal_guard.c:30`, `:985`): rise above the baseline taken when the PID duty hit 0, after `off_settle_s`. Heat that is still committed raises the zone by (leftover on-time x heating rate); at about 5 C/min full power that is 20 C at a leftover of 4 min. Trip text "heat commanded off 124s but temperature rose 36.0C" (fast plant, 240 s window). Both are absolute seconds or degrees with an assumed window of at most about 60 s.
3. The rate path (`GUARD3_RATE_WINDOW_S 60`, `:35`, `:1007-1030`) is blocked by a CT that has shown on-current (`ct_veto`) and did not trip in any row.
4. Guard 4 above-band uses the same `GUARD3_CT_WAIT_S` for a window of current evidence (`thermal_guard.c:1202-1206`): same assumption, not seen to trip.

Same kind of assumption elsewhere (READ unless noted): guard 1 and guard 2 judge window-average commanded duty against a rail (`g12_window_at_rail`, `thermal_guard.c:705-735, 854`) over a 2 to 15 minute window, while the delivered heat lags the command by up to a window: MEASURED, this is the second failure class (7.2). Guard 5 (max temp) trips on real overshoot of the hold limit cycle (MEASURED, two rows). Ramp lock band 25 C (`profile_executor_ramp_assist.c`) and the first-heat cap (`boot_pi_window_cap`, `profile_executor_at_boot_pi.c:103`) take the window or are temperature bands; no trip seen in the rows (not isolated). Zone staggering (`profile_executor_run.c:1435-1446`): offsets are `rank x W / n`, so with W = 300 s zones start 100 s apart, no trip seen. Load-cap credit (`profile_executor.c:2267-2300`): a denied zone's credit is repaid within one window; long windows lengthen the debt, not measured separately. All-zones autotune relay step (`autotune_engine_allzones_relay.c:154, 212, 347, 1231`): reads the window; NOT run with another window.

### 7.2 False or real

Guard 3 at 180 s (CT path): FALSE as a weld verdict (no weld, no stuck relay), measured by replacing the wait by (30 + W - 60) s, which clears all 4 nominal rows. At 240 s and above the temperature path fires and the overshoot behind it is REAL: with the PID demanding 0 and the relay still on, the measured temperature stood 19 to 31 C above the setpoint in the failing nominal rows (median 24.8 C at 240 s, 36 C in one fast-plant row), and healthy rows that did not trip reached 40 C at 180 s and 33 C at 120 s (max over the rows; setpoint overshoot during a ramp, `g3dbg_nom.csv`). So the guard is wrong about the cause and right that the loop is far from controlling the kiln: a ramp that overshoots by 25 to 40 C is not what the owner configured. Second class, guard 2 (wrong direction) at 65 to 150 s and guard 1 / guard 5: the held cone-10 and cone-04 plateaus oscillate (a 90 s window gives a +-4 C swing at the sensor, hold ripple rms 5.8 C against 2.7 C at 60 s); a dip of 6 C over the guard's 2 minute second window with commanded duty at rail trips guard 2 (trace: 90 s, slow plant, cone 04 hold 10: duty 1.0 for 40 s, temperature 1056.8 down to 1049 C, "falling 3.03 C/min (2nd window)"); at 105 s and 140 s the plateau peak reached the 1300 C ceiling (guard 5, measured 1301 C against a setpoint of about 1285 C). These are real limit cycles caused by the window delay in the loop, not false trips; they happen on the fast plants and rarely on the slow ones.

### 7.3 The missing windows, 21 windows, dev build (failed rows, dev / candidate A)

| W s | nominal (18) | 3x mass (18) | large one-zone (36) | guards of the dev failures | nominal hold ripple rms (median) | nominal \|cone error\|, hold 10 rows (median) |
|---|---|---|---|---|---|---|
| 30 | 0 / 0 | 0 / 0 | 0 / 0 | - | 1.54 | 0.14 |
| 45 | 0 / 0 | 0 / 0 | 0 / 0 | - | 2.10 | 0.03 |
| 50 | 0 / 0 | 0 / 0 | 0 / 0 | - | 2.22 | 0.03 |
| 55 | 0 / 0 | 0 / 0 | 0 / 0 | - | 2.51 | 0.09 |
| 60 | 0 / 0 | 0 / 0 | 0 / 0 | - | 2.72 | 0.14 |
| 65 | 3 / 3 | 0 / 0 | 0 / 0 | g2 x3 | 3.44 | 0.12 |
| 70 | 2 / 2 | 0 / 0 | 1 / 1 | g2 x3 | 3.43 | 0.10 |
| 75 | 4 / 4 | 0 / 0 | 0 / 0 | g2 x4 | 3.74 | 0.13 |
| 80 | 2 / 2 | 0 / 0 | 0 / 0 | g2 x2 | 4.10 | 0.22 |
| 90 | 2 / 2 | 0 / 0 | 0 / 0 | g2 x2 | 5.81 | 0.22 |
| 100 | 0 / 0 | 0 / 0 | 1 / 1 | g2 x1 | 5.26 | 0.31 |
| 105 | 3 / 3 | 0 / 0 | 0 / 0 | g2 x2, g5 x1 | 7.97 | 0.35 |
| 110 | 4 / 4 | 0 / 0 | 0 / 0 | g2 x4 | 8.41 | 0.31 |
| 120 | 0 / 0 | 0 / 0 | 0 / 0 | - | 6.57 | 0.32 |
| 130 | 0 / 0 | 0 / 0 | 0 / 0 | - | 7.12 | 0.27 |
| 140 | 1 / 1 | 3 / 3 | 1 / 1 | g2 x4, g5 x1 | 7.81 | 0.31 |
| 150 | 1 / 1 | 0 / 0 | 0 / 0 | g2 x1 | 9.30 | 0.32 |
| 180 | 4 / 0 | 1 / 1 | 0 / 0 | g3 x4, g2 x1 | 6.64 | 0.75 |
| 240 | 12 / 3 | 1 / 0 | 0 / 0 | g3 x13 | 4.00 | 0.27 |
| 300 | 18 / 2 | 4 / 0 | 2 / 0 | g3 x24 | - | - |
| 600 | 18 / 13 | 13 / 10 | 16 / 10 | g3 x44, g1 x3 | - | - |

Ripple is the rms of the true tip temperature about its 10 minute centred mean in the 10 minute holds above 600 C, the same measure as section 3 (hold ripple of the 3x mass plant is about 0.8 to 1.3 C up to 120 s, of the large one-zone kiln 0.3 to 0.6 C). Findings: (1) the failures are NOT monotonic in the window: 120 s and 130 s pass all 72 rows while 65, 70, 75, 80, 90, 105, 110 fail on the nominal plants, so the study's "120 s is safe" was luck of the phase. (2) The largest window with 0 failures on every plant and every window below it is 60 s (30, 45, 50, 55 and 60 s measured, 0 of 360 row-runs failed); 65 s already fails 3 of 18 nominal rows. (3) The 3x mass and the large one-zone kiln fail later (the first failures are at 140 s and 70 s respectively, 300 s for guard 3), consistent with a cause that scales with heating rate times window. (4) The single-thermocouple one-zone kiln is the most tolerant to guard 3 (0 of 36 up to 240 s), has the smallest hold ripple, and still fails guard 2 in one row at 70, 100 and 140 s; it does not behave differently in kind.

### 7.4 Pico side (READ, not run)

No SaftyFW guard has a maximum relay on or off time that a 180 to 600 s window would break. S3 "load active with nothing commanded" (`safety_guards.c:1560-1585`, `stuck_on_time_s` 20 s default, 120 s max `config_params.h:172`) is armed by `relay_commanded_recently` = any relay commanded on within `correlation_window_s` 150 s (`safety_core.c:1084-1090`); a relay that is on is commanded on, and one that is legitimately off for 600 s draws no current, so a long window neither arms nor suppresses it (a weld is still seen 20 s after the relay command goes quiet for 150 s). S4 (heat commanded but load inactive) is WARN-only and uses continuous relay-on time against the same 150 s (`link_task.c:1477-1490, 3833-3840`; `safety_core.c:1090-1091`); a long window at high duty keeps the relay on longer than 150 s, only a warning if current is absent, never a trip. S14 over-current (30 s, per channel, `safety_guards.c:1646`) and S15 (WARN) compare current to a stored normal and have no on or off time input. No heat-rise or relay-stuck-off guard was found in `safety_guards.c` by search. The ESP guard 3 is the only guard with the window coupling.

### 7.5 Candidate A: guard 3 waits scale with the zone's window (`g3_window_wait_candA.patch.txt`)

Formula, `extra_s = max(0, W_s - 60)` with W the zone's own `heater_cfg.window_ms`, passed in a new input field `ct_wait_extra_s` (0 = old behaviour, all unit tests unchanged): CT wait = `GUARD3_CT_WAIT_S + extra_s` (guard 3 CT path and guard 4's evidence window); temperature margin = `runaway_margin + full_power_rate x extra_s / 60` (6 C/min when the rate is unknown). Rationale: after the PID reaches 0 the relay can stay on for up to one window, so the existing 30 s margin between "relay may still be on" and "judge the CT" is kept at every window. At W of 60 s or less nothing changes: MEASURED, rows 30, 60 and 120 s identical to dev (end, hours, cone error, hold ripple, pulses, delivered / commanded) on all 72 rows each.

Result (table in 7.3, column "A"): the guard 3 CT trips at 180 s are cleared (4 to 0); 240 s 12 to 3, 300 s 18 to 2 (nominal), 3x mass 4 to 0, large one-zone 2 to 0; the remaining guard 3 rows are the temperature path on the fast plant, whose real overshoot is 30 to 38 C (7.2). 600 s still 13 of 18 nominal fail. A does NOT touch the guard 2, 1 and 5 failures at 65 to 150 s (the second class): with A the largest all-zero window is still 60 s. Weld detection (fault `RX_FAULT=weld`, zone 2, profile cone 6 hold 10, 3 nominal plants, seconds from injection to the guard 3 trip; dev / A):

| W s | injected at 600 C | injected at 1000 C |
|---|---|---|
| 60 | 175 / 177 / 225 = same | 634 / 284 / 4455 = same |
| 120 | 217 / 186 / 357 / A 277 / 246 / 417 | 973 / 211 / 4517 / A 1033 / 271 / 4577 |
| 180 | 101 / 107 / 281 / A 221 / 159 / 401 | 342 / 163 / 4142 / A 462 / 283 / 4262 |
| 240 | 131 / false trip before injection / 154 / A 311 / 108 / 334 | false trip / false trip / 4795 / A 570 / 392 / 4975 |
| 300 | false trip x3 / A 347 / 91 / 396 | false trip x3 / A 669 / 498 / 5814 |

The weld is detected at every window and level with A (one slow-plant row at 600 s shows a pre-injection trip); detection is later by exactly W - 60 s (60, 120 s at 120, 180 s, as the table shows), the price of the formula. On dev a weld could not even be tested at 240 s and above because the healthy run had already tripped.

### 7.6 Candidate B: cut the accepted range

Cut `ZONE_HEATER_WINDOW_MS_MAX` (`zones_config_accessors.h:271`, 600000) to 60000 (60 s; 30 to 60 s remains, 0 failures in all 360 row-runs measured). Healthy rows at 30 to 60 s do not change at all (no code path differs). A stored value above the new maximum on load: options and what the code does today. (a) Refuse at write only (`zones_config_set_heater_cfg_no_save`, `zones_config_accessors.c:2019`; `zones_http_post_parse.c:576`; `backup_import.c:2054`): old stored values stay and keep running at the unsafe window; do not use alone. (b) Clamp on load: today the load validator `zones_config_json_validate_load_tolerant` (`zones_config_json.c:430`, bound at `:719`) REFUSES a blob whose window exceeds `ZONE_HEATER_WINDOW_MS_MAX` and `zones_config_migrate.c:680` then returns CORRUPT, so `zones_config_store.c:398-410` logs "REJECTED ... falling back to defaults": simply lowering the constant would throw away the whole stored zones config of any kiln with a window above 60 s. The existing mechanism for a bound that is tightened later is tolerant load (the "load-tolerant" split already exists for cross-zone checks, `zones_config_json.c:412`): keep the load bound at 600000 (a separate constant) and use 60000 only for writes. (c) Clamp at use: `zones_config_get_heater_cfg` is the single reader for the executor (`profile_executor_run.c:1436`, `profile_executor_config_reload.c:166`), autotune (`autotune_engine.c:1786, 1865`, `autotune_engine_allzones_relay.c:153, 211, 346, 1230`) and backup export; one `min(window, 60000)` there covers every consumer, and the stored value is untouched in the zones store until the owner next saves (the backup export reads the same getter, so it carries the clamped value; see section 8). Recommended: write limit 60000, load limit 600000, clamp in the getter. No persisted layout, no `ZONES_CFG_VERSION` bump, no blob CRC or golden change (a validation constant, as `ZONE_MAX_TEMP_C_MAX` was changed without a bump, `zones_config_accessors.h:240-246`); the web UI inputs (`zones_page.html:1725`) and `config_presets.py:520` need the new max and the `test_zones_http` row that sets `ZONE_HEATER_WINDOW_MS_MAX` (`:8788`) and `test_heater_output.c:481` follow the constant. Cost of B: no window above 60 s, so the mechanical-relay recommendation of section 5 (90 to 120 s to halve contact operations) is withdrawn. B alone leaves guard 3 as it is, and does not change any behaviour at or below 60 s.

### 7.7 Recommendation

1. Do B now (write limit 60 s, clamp in the getter). It is the only change that the data supports as safe: every window up to 60 s is clean on 3 plant families, 18 + 18 + 36 rows each, and 65 s already fails. It also fixes the wording of section 5: the guard 3 fix is not enough to allow 120 s, because the guard 2, 1 and 5 failures from 65 s are real limit cycles of the loop.
2. Keep A as a follow-up only if the owner wants windows above 60 s again: it is correct (a pure scaling that keeps the existing margin, identical at or below 60 s, weld detection still works) but it clears only the guard 3 half of the problem, and the window delay in the loop (hold ripple 5.8 C at 90 s, plateau overshoot into the 1300 C ceiling at 105 s) needs a control change first (for example re-rendering the remaining on-time of a window when the PID duty collapses, `heater_output.c`), which was not measured here.
3. Note that the default 60 s is the edge of the safe range on the fast nominal plant (65 s fails 3 of 18). The sim is about 3 times faster in response than the kiln (section 3) and the 3x mass plant and the large one-zone kiln pass to 130 s, so the real kiln has more margin than the fast plant, unmeasured on the kiln.

### 7.8 Not measured
Guard 3 temperature-path overshoot for relay types other than the plants given; a window that differs between zones (staggering with unequal W); the all-zones autotune with a window other than 60 s; any real kiln; candidate A with the guard 2 / 1 / 5 failures; re-rendering the remaining on-time (a candidate for the second failure class); windows between the measured ones on the 3x mass and one-zone plants other than those listed; SSR floor-1 s builds at long windows; the Pico guards (read only). Process: the build used for the dev columns carries two environment-gated trace prints in `profile_executor.c` (scratch, reverted; behaviour identical, selfcheck passed); the candidate columns come from a second scratch build with `g3_window_wait_candA.patch.txt` applied. No PIDs were left running; no board or kiln was touched.

## 8. HWINDOW-CTL: can a control change make a longer window safe? (measured 2026-12-24)

Question: section 7 showed every window above 60 s faults a healthy kiln somewhere. Can the output stage or the tuning change that? Marks: MEASURED = real executor in `sim_realexec` (selfcheck "all passed (0 failed)" on the two scratch builds used: `b` with C1 to C3 switches, `b2` with C1 to C4 switches; both with every switch off = dev). Base: origin/dev `cadbcf949` plus the two study commits. Candidates are env-gated in a scratch build, patch text `data/hwindow/hwctl_candidates.patch.txt` (not applied, production reverted: `git status` clean, no diff under `drivers`). Data `data/hwindow/ctl_*.csv`, tables `ctl_tab_*.csv` (`hwctl_tables.py`), row diffs `hwctl_rowdiff.py`, scripts `hwctl_dense.sh`, `hwctl_c4.sh`, runs `hwg3_run.py`.

Candidates as built: **C1** early off (`heater_output.c`): while the relay is inside its committed on-time, if the PID duty now implies an on-time not longer than what has been delivered (duty below the minimum on counts as 0), the on-time is cut to the elapsed time (the 10 s running minimum hold still applies; no cut in the last `min_off` of the window); one pulse per window, never a second. **C2** = C1 plus extend: while the relay is still on and the duty now implies a longer on-time, the one pulse is extended to it. A window that rendered off stays off. **C3** = C1 plus guard 3 judging the commanded relay: guard 3's heat-off window (CT path and temperature baseline) opens only while the relay is not commanded on (new input `relay_cmd_on`), on top of the existing 30 s wait; C2+C3 measured as well. **C4** = no heater change, PID gains scaled as a stand-in for "the window is dead time": `RX_KP_X`, `RX_KI_X` on every zone (0.7/0.7, 0.5/0.5, 0.5/0.25), harness-only. A clean small production place for C4 exists in principle (`profile_executor_feedforward.c:143` already feeds the window into `pid_range_from_model`), but the gains come from the autotune result, not the model, so a gain rule would be a new schedule: not built, only the scaling effect measured.

Plants: nom (18: g1slow variants nominal, fast, slow, tubed), x3 (18: 3x thermal mass, the slowest plant, closest to the real kiln's lag: first response 137 / 141 / 227 s), oz (36: large one-zone kiln). No plant has the real kiln's 6 to 7 C/min cold rate together with its lag; nominal heats at 4.8 C/min cold and lags 3x too little, x3 heats at about 1.6. Profiles cone 04 / 6 / 10, hold 0 and 10 min. Peak over = true tip peak minus the cone's target (1060 / 1222 / 1285 C), median / max over finished rows.

### 8.1 Grid, failed rows (of 18 / 18 / 36) and nominal-plant quality at 90 and 120 s

| W s | dev | C1 | C2 | C3 (=C1) | C2+C3 | C4 0.5/0.5 | C4+C2 |
|---|---|---|---|---|---|---|---|
| 30 | 0/0/0 | 0/0/0 | 0/0/0 | 0/0/0 | 0/0/0 | 0/0/0 | 0/0/0 |
| 60 | 0/0/0 | 0/0/0 | 0/0/0 | 0/0/0 | 0/0/0 | 0/0/0 | 0/0/0 |
| 90 | 2/0/0 | 3/0/0 | 1/0/0 | 3/0/0 | 1/0/0 | 0/0/0 | 1/0/0 |
| 120 | 0/0/0 | 0/0/0 | 0/0/1 | 0/0/0 | 0/0/1 | 0/0/0 | 0/0/0 |
| 180 | 4/1/0 | 1/4/0 | 4/4/1 | 1/4/0 | 4/4/1 | 2/2/1 | 2/6/2 |
| 240 | 12/1/0 | 0/4/0 | 1/5/0 | 0/4/0 | 1/5/0 | 6/1/0 | 1/5/0 |

Guards of the failures: 90 to 120 s all guard 2 (loop limit cycle), 180 s dev guard 3 x4 + guard 2, C1 guard 2 (nom) / guard 2 (x3), 240 s dev guard 3 x12, C1 guard 1 on x3. C3 is identical to C1 row for row: with C1 the leftover on-time is cut at once, so the commanded relay and the PID duty agree except for the 10 s minimum hold, which is under guard 3's 30 s wait; C3 adds nothing measurable. Nominal plant at 90 / 120 s (median hold ripple rms C, median / max peak over C, median / worst cone error): dev 4.1 / 4.9, 4.5 / 8.0 and 16 / 18, 0.24 / 0.30 and 0.59 / 0.74; C1 3.9 / 4.7, 3.0 / 2.0, 12 / 12, 0.32 / 0.24, 0.59 / 0.63; C2 3.5 / 4.7, 4.0 / 2.5, 14 / 12, 0.22 / 0.29, 0.60 / 0.58; C4 0.5/0.5 3.8 / 4.2, 4.0 / 7.0, 14 / 15, 0.30 / 0.21, 0.64 / 0.62. dev at 60 s: ripple 2.7, peak over 3.5 (max 9), cone 0.26 / 0.77. So cone error is no worse than dev at 60 s for any candidate (all under 0.35 median), but the hold ripple at 90 and 120 s is 1.0 to 2.2 C above dev at 60 s on the fast plant for every candidate: that is the half-window delay in the loop, no candidate removes it. The x3 and oz ripple is 0.2 to 1.2 C, flat. x3 cone error median 1.95 at every window including dev 30 s is a property of that plant file (not window related; ignore as before).

Dense scan (65, 70, 75, 80, 100, 105, 110, 130, 140, 150 s, 72 rows each, 720 rows per candidate, failed rows nominal of 180 / x3 of 180 / oz of 360): dev 20 / 3 / 3, C1 25 / 5 / 4, C2 14 / 2 / 2, C4 20 / 0 / 4, C4+C2 19 / 0 / 2. No candidate removes the failures, they are scattered over every window from 65 s (guard 2 on the fast plant, 6 to 14 percent of nominal rows); C2 and C4 move the count by chance-sized amounts (a different seed of the phase changes which windows fail: dev 90 s fails 2, C4 0, C4+C2 1, C2 1). Stated plainly, the grid's 0-of-72 cells at 90 and 120 s for C4 are phase luck, the dense scan has C4 failing at 70, 75, 100, 105, 110, 130, 140 and 150 s.

### 8.2 What changes at 30 and 60 s versus dev (`hwctl_rowdiff.py`)

C1 differs from dev in 71 of 72 rows at 30 s and 72 of 72 at 60 s, C2 in 72 / 72 at both: any deviation inside a window changes the trajectory, so no row stays bit-identical. Size (C1 at 60 s): hold rms -1.05 to +0.43 C, worst |cone| -0.71 to +0.13, peak -1 to +6 C, on-pulses per zone -2.1 to +4.1 percent. C2 at 60 s: hold rms -1.17 to +0.28, |cone| -0.71 to +0.08, peak -2 to +7 C, pulses -2.3 to +3.0 percent. All under the project threshold except single rows (+6 / +7 C peak); medians improve slightly (nominal hold ripple 2.7 to 2.5 / 2.3 C). These candidates therefore do disturb the working windows a little; guard 3 candidate A (section 7.5) did not.

### 8.3 Relay operations per firing (HWSTAT on-pulses per zone, median over finished rows)

C1 and C2 do not add operations by construction (one on, one off per window). Measured, nominal plant: 60 s dev 528, C1 535, C2 534; 120 s dev 254 (the 6 finished rows only), C1 287, C2 275: the differences come from different trajectories and failed rows, not from extra edges (max 1 pulse per window is enforced; on-pulses per window cannot exceed 1). The saving of a longer window stays as in section 3 (about half per doubling).

### 8.4 Weld detection (guard 3, zone 2, cone 6 hold 10, 3 nominal plants, seconds from injection to the trip; dev / C1+C3 / C2+C3)

| W s | injected at 600 C | injected at 1000 C |
|---|---|---|
| 60 | 175 177 225 / 174 176 227 / 174 177 226 | 634 284 4455 / 582 286 4458 / 578 289 4392 |
| 120 | 217 186 357 / 217 188 357 / 162 149 267 | 973 211 4517 / 964 491 4572 / 969 482 4569 |
| 240 | 131, false trip, 154 / 181 165 420 / 180 165 419 | false trips, 4795 / 732 462 4238 / 733 463 4932 |

Detection is intact at every window with C1+C3 and C2+C3, and the dev false trips at 240 s (healthy run tripped before the injection) are gone. C3 alone (guard change without C1) detects the weld too (390 / 212 / 4795 at 1000 C, 240 s) but the C1 half is what removes the false trips. Times at 60 s change by under 60 s in one row (634 to 582).

### 8.5 Staggering, load cap, autotune, stack

Zone staggering: the phase offset is applied through `heater_output_seed_phase` at window start; C1 and C2 act only after the window has started, so offsets and the load-cap credit repayment (one window) are unchanged; the early off frees the load sooner (a cut pulse repays credit earlier), not measured separately. The all-zones autotune relay step calls the same `heater_output_duty` (`autotune_engine_allzones_relay.c:917`, window 1000 ms ticks): its duty is 0 or the relay level, so a cut would apply at a level change within a window: not measured, `sim_at_e3q` and `sim_at_m1` must be re-run if production adopts C1 or C2 (the e3q shift bounds were measured with dev output stage). The Pico is unchanged. Stack: `heater_output_duty_ex` runs in the executor task (tick) and the autotune engine task; C2 adds three locals (about 16 B) to the deepest executor path (stack 3440 of 3440 B, no headroom): a bump or a restructure is required before C2 can land; C1 needs two.

### 8.6 Answers

1. No candidate gives 0 failed rows at both 90 and 120 s on every plant in a way that survives the dense scan. In the grid C4 0.5/0.5 reaches 0 / 0 at 90 and 120 s with cone error and ripple at dev-60 s level (cone 0.30 / 0.21 median, ripple 3.8 / 4.2 against 2.7), but the dense scan fails 20 of 180 nominal rows with the same gains. The failures are a property of the loop with a half-window delay, not of the stale on-time.
2. A rule from kiln speed is plausible but not proven: the temperature swing per window `R x W` (R = rate at full power, C/min) at the first failure is 5.2 C on the nominal plant (4.8 C/min, 65 s fails) and about 3.7 C on x3 (about 1.6 C/min, 140 s fails; 120 s passes): a bound `W <= 4 C / R` would give 50 s nominal, 150 s x3 (measured 120 passes, 140 fails first). The one-zone kiln fails singly at 70 to 140 s without a stable constant. Only two plants support the constant; it is ARGUED, not a rule I would build on.
3. For the owner's kiln (6 to 7 C/min cold at full power, tube lag 137 to 227 s): nothing above 60 s is shown to pass. The rule above would give 40 to 45 s. The sim plant that is closest in lag (x3) passes 90 and 120 s on dev, but its heating rate is a quarter of the kiln's, so it says nothing safe about the kiln. Answer: no.
4. Best candidate would be C2 (14 versus 20 nominal failures, guard 3 false trips gone at 180 / 240 s with C3): files `heater_output.c` (about 15 lines), `thermal_guard.c/.h` and `profile_executor.c` for C3, tests `test_heater_output.c` (cut, extend, one pulse per window, min-on hold, window-rolls), `test_thermal_guard.c`, new `sim_realexec` window rows, `check_sim_scenarios`; risks: executor stack 3440 of 3440 B, changed behaviour at 30 and 60 s (8.2), the cut interacting with `heater_output_note_denied`. Re-validate: `sim_at_e3q`, `sim_at_m1`, e3q shift bounds, witness sims, the pwm drift check (`heater_output_pwm_drift_check.py`), the weld matrix.
5. Keep the 60 s limit as final. No control change measured makes windows between 65 and 150 s safe, and every candidate perturbs the 30 to 60 s rows that work. The owner's concern is real only for mechanical relays and contactors; the cheaper answers are the SSR statement of section 5 and a zone-level choice of 60 s with the minimum on-time. If the owner still wants more than 60 s later: first measure the real kiln's rate with a long window under supervision, then C2 with C3 and a rule `W <= 4 C / R` capped at 120 s, behind a per-zone opt-in.

### 8.7 Not measured
The all-zones autotune with C1 / C2 (no run); the load-cap credit under a cut; a kiln-like plant (6 to 7 C/min with 137 to 227 s lag) because no preset combines them; C4 as a model-based gain rule (only scaling); C1 with relays other than the sim's min-on 10 s; different seeds per row (the phase luck above); Pico guards. PIDs: none left running (all runs were foreground or `nohup` Python jobs that finished; no other process started).
## 9. As built (2026-12-24): candidate B (60 s use limit)

Candidate B is built; candidate A is not. The largest accepted and used heater window is 60 s.

- Two limits in `zones_config_accessors.h`: `ZONE_HEATER_WINDOW_MS_LOAD_MAX` 600000 (what a stored config may hold, so an older stored window still loads; lowering it would make the load validator reject the whole stored config) and `ZONE_HEATER_WINDOW_MS_USE_MAX` 60000.
- Clamp at use in `zones_config_get_heater_cfg` (every consumer goes through it). When the clamp fires, min on and min off are cut to window/3 (20 s), so window >= 3 x max(min_on, 10 s floor) still holds. A pulse of a third of the window renders, but `heater_output.c:107` drops a pulse shorter than min on: with 60 s / 20 s a duty below one third does not fire in that window. For a kiln stored at 180 s / 30 s the smallest duty that fires rises from 0.167 to 0.333, and a stored min on above 20 s (for example one chosen to protect a contactor) becomes 20 s.
- Write refusal ("Heater window must be between 30 and 60 seconds"): HTTP POST (zones page, wizard, safety page re-post), `zones_config_set_heater_cfg`, presets. A restore (`zones_config_set_heater_cfg_no_save`) of an older backup accepts up to the load limit and keeps the stored value, clamped at use.
- The backup export reads the same clamped getter, so a kiln stored at 180 s / 30 s / 45 s exports 60 s / 20 s / 20 s (ruling: the backup carries the values the kiln uses; pinned by `test_export_heater_cfg_is_the_clamped_value`). A restore of that backup therefore does not bring the long stored window back, and a downgrade to firmware without the clamp finds 60 s / 20 s in a backup but the stored 180 s in an unsaved zones store.
- The zones page shows "Stored value N s is above the limit; the kiln uses 60 s, and minimum on and off times are limited to 20 s. Save to keep 60 s." and the input max is 60000; `/api/zones` serves `heater_window_ms_max` and still reports the stored window.
- Section 5's advice of 90 to 120 s for mechanical relays is WITHDRAWN until a control fix exists (section 7.7). At 60 s a mechanical relay makes about 60 pulses per hour per zone (the wear trade stays).
- `docs/sim/data/hwindow/hwg3_run.py` rows for a stored 180 s window now end identical to the 60 s row (`docs/sim/data/hwindow/hwmax_rows.csv`).


Evidence (`docs/sim/data/hwindow/hwmax_rows.csv`, `hwg3_run.py --plants nom --windows 30000,60000,180000`, the sim stub of `zones_config_get_heater_cfg` calls the same `zone_heater_cfg_clamp_for_use`): the stored 180 s rows end `done` on all 18 nominal rows (the study's dev rows faulted 4 of 18) and every column equals the 60 s row; the 30 s and 60 s rows equal the study's `base_nom.csv` rows column for column (18 of 18 each). `HW_NO_CLAMP=1` in the sim reproduces the unclamped behaviour.

Stored 180 s window with a 30 s min on (`HW_MINON_MS=30000`, `hwg3_run.py --plants nom --windows 180000 --minon 30000`, `docs/sim/data/hwindow/hwmax_rows_minon30.csv`): all 18 nominal rows end `done` (0 of 18 failed) and every compared column (end, end_s, hours, cones, peakS, trips, ons_mean, deliv_over_cmd, hold and ripple rms) equals the 60 s / 20 s rows (`--windows 60000 --minon 20000`, `hwmax_rows_w60_minon20.csv`, 18 of 18 done). The clamp turns a stored 30 s min on into 20 s, as designed; these rows differ from the 60 s rows with the default min on (section 8 evidence above) because that min on is 10 s, not 20 s.
