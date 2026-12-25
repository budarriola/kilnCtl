# Safety Case — the argument that this kiln controller is safe enough

> **Status:** first pass, synthesized from existing docs · **Last reviewed:** 2026-09-04 (topology/H3 pass)
>
> **Superseded 2026-09-24:** every `ceiling = min(abs_max_temp_c, firing_max_c
> + firing_margin_c)` formula quoted below describes code that has since been
> reverted (owner decision: "the safty limits should be the same the safty
> processor is a backup incase the esp fails" — SET_FIRING_CEILING/0x09 and
> the Pico-side tightening it drove are removed). S1's ceiling is now
> unconditionally `abs_max_temp_c`, with no `firing_max_c`/`firing_margin_c`
> term at all — the formula text below is historical, not current behavior.
> **Keep this file current.** A safety case that lags the code is worse than no
> safety case, because it invites trust it has not earned. If this file cannot
> be kept honest, delete it rather than let it drift.

## Why this file exists

`firmware/SaftyFW/docs/SAFETY_MODEL.md` (main-board rule) and
`firmware/SaftyFW/docs/GUARD_TEST_MATRIX.md` (safety-processor guards) each
describe a mechanism. This file makes the cross-cutting claim: that the
mechanisms, taken together and given everything known to be missing, reduce
the risk of an unattended kiln to something acceptable — and says plainly
where that claim does not hold yet.

Nothing below is a new finding. It is assembled from the sources cited inline;
where two documents disagreed, both readings are given and flagged rather than
silently resolved.

---

## 1. Hazard list

| # | Hazard | Category |
|---|---|---|
| H1 | Uncontrolled overheat of the chamber (element stuck on, runaway ramp, ceiling not enforced) | Fire / equipment damage |
| H2 | Fire from a heating element left energized with nothing progressing (dry-fire, disconnected/miswired sensor) | Fire |
| H3 | A relay/contactor welds closed and stays closed after a trip commands it open | Fire — trip-ineffective |
| H4 | Electric shock during service (mains-side work while a board is live) | Electric shock |
| H5 | A trip fails to interrupt power at all (both processors agree nothing is wrong when something is) | Fire |
| H6 | Loss of the ESP↔Pico link goes unnoticed and heating continues unsupervised | Fire |
| H7 | Operator cannot stop a firing (E-stop path broken, cut, or misread) | Injury / fire |
| H8 | A firmware update (OTA on either processor) leaves the board in an unsafe or unknown state | Fire / availability |
| H9 | Single-point failure downstream of both relays (a hazard neither processor can see or interrupt) | Fire |
| H10 | A guard exists in code but never actually runs against real inputs on this board (masked/unreachable), so its coverage is illusory | Fire (latent) |

10 hazards. This list is deliberately short and mechanism-oriented — it maps
onto the guards below rather than trying to be an exhaustive top-down FMEA.

---

## 2. Hazard → protection mapping, with residual risk

**Legend:** G = software guard (S1–S14, `SaftyFW`), R = relay-authority gate
(`KilnFW`), P = physical measure, A = accepted risk (nothing currently
mitigates it beyond operator diligence).

| Hazard | Guard(s) / measure | Residual risk |
|---|---|---|
| H1 overheat | **G:** S1 (`abs_max_temp_c` ceiling), S2 (overshoot-sustained), S8 (rate-of-rise). **KilnFW:** thermal_guard guards 1,2,4,5,7 (per-zone, only while `profile_executor` runs that zone) | **Verified live 2026-09-04 (`GET /api/safety/commissioning`, read-only): S1 is ARMED, `abs_max_temp_c`=80, `set:true`, `commissioned:true` on the current bench board — this has changed since the 2026-08-28 note below and in `firmware/KilnFW/TODO.md`, which described `abs_max_temp_c`=0 (never-trip).** S8 (`max_rate_c_per_min`) remains at 0 = disabled, deliberately, pending a measured full-power ramp (see §3.2). With S1 armed, a runaway is independently backstopped: `safety_guards.c` (`SAFETY_TRIP_OVERTEMP`, ~line 603) computes `ceiling = min(abs_max_temp_c, firing_max_c + firing_margin_c)` and trips on the 3rd consecutive over-ceiling reading (~300ms), which de-energizes K4 on the RP2040 side — independent of the ESP32-S3 regardless of what the ESP keeps commanding. Today that ceiling (80°C) equals, not undercuts, the ESP-side zones' own `max_temp_c` (also 80), so S1 is real protection against a runaway but not a *tighter* independent limit — see the owner-decision recommendation in §3.1. KilnFW's per-zone guards only run while a profile is actively driving that zone — a direct `THERMO_CMD_READ`/dashboard-only session outside a running profile gets no thermal protection from KilnFW at all (`SAFETY_MODEL.md`, "What does NOT enforce it yet"). |
| H2 dry-fire / disconnected sensor | **G:** S5 (sensor validity, graduated WARN→TRIP), S11 (frozen sensor + heat commanded). **KilnFW:** thermal_guard guard 6 (per-zone, profile-running only) | **Corrected 2026-09-04 — S11 is currently INERT, not merely unverified.** `safety_guards.c:657`'s gate is `in->tc_valid && in->heat_commanded`, and `heat_commanded` is wired straight from `any_current_present` (`safety_core.c:1090`), which `safety_core.c:1020-1024` forces to `false` whenever `ct_installed = no`. **Live-confirmed the same day** (`safety_get_status`, `dc39b09`): `ct_installed = 0`, all three channels reading `0.00 A`. So on the bench rig **today**, S11's elapsed-time accumulator never starts, regardless of how long a reading sits frozen — this is not "reachable in source, awaiting a hardware pass," it structurally cannot fire while CTs are absent. S5 is unaffected by this (its gate is `tc_valid`/read-freshness only, no current dependency) and remains armed. KilnFW's guard 6 only covers the profile-running window, same gap as H1. See `GUARD_TEST_MATRIX.md` §9's now-added S11 row for the full trace. |
| H3 welded contactor | **G:** S9 (`TRIP_INEFFECTIVE`, unconditional, never operator-clearable). **Topology:** the line contactor sits electrically upstream of the per-zone SSRs (`mains → line contactor → SSRs → elements`), so K4 (RP2040) and K1/K2/K3/K5 (ESP) gate two *different, staged* points rather than one shared point — see §3 item 4a for the full topology finding | **No active detection today, but the topology tolerates a single weld of the wrong device.** S9 is gated on `current_sensing_disabled`/`current_sensing_commissioned` (`safety_guards.c:405-416`) — inert on a CT-less board (§9 of the matrix), and **live-confirmed inert on the bench rig 2026-09-04**: `safety_get_status` reports `ct_installed = 0`, currents `0.00 A, 0.00 A, 0.00 A`. `safety_core.c:1020-1024` forces `any_current_present` false, so S9's block at `safety_guards.c:403-416` takes the `current_sensing_disabled` branch every tick — streak held at 0, no warn, no path to `TRIP_INEFFECTIVE`, ever, until CTs are fitted and commissioned. No other guard substitutes for it (S3/S4/S14 are equally CT-gated; nothing else observes contactor state), and KilnFW provides no independent check — its own `current_a[]` (`safety_link_frames.c:632-634`) is decoded from the *same* RP2040 CT telemetry over the link, not a separate ESP-side sense path (no ESP-side current ADC exists; `hardware/mainBoard/CurrentSense.kicad_sch`'s ADC0/1/2 feed the RP2040's `current_task.c`, not the ESP32-S3). **But this hazard row's title is narrower than the real finding.** A welded *contactor* alone does not, by itself, put current through an element — the per-zone SSRs (ESP-driven) still individually gate each element downstream of it, so heat only flows if an SSR is also on. What a welded contactor actually does — silently — is disable the *entire* independent RP2040 veto: every SaftyFW guard (S1 overtemp, S2, S6a/b link/main-fault, S7 e-stop, all of them) acts by de-energizing K4, and K4 dropping only opens the contactor; if the contactor's own contacts are welded, dropping K4 achieves nothing. See §3 item 4a for the full single-failure table. **Plainly, in order of how bad it actually is:** (1) if K4 (the pilot relay) welds, or the contactor coil path sticks, the contactor stays closed regardless of firmware — SaftyFW's entire trip-actuation path becomes cosmetic (still logs/reports, stops nothing) until an operator notices or a second failure (a stuck SSR, a runaway the ESP itself doesn't catch) turns that into real heat with zero independent backstop; (2) nothing today detects either half of that on this CT-less rig. Also **never provoked with a genuinely welded contactor on real hardware** even when armed — ROADMAP.md M4 flags this as blocked on a hardware jig that injects real AC current through the CT loop; no such jig exists in this repo. Argued (schematic + `firmware/SaftyFW/docs/HARDWARE.md` §3, itself schematic-traced 2026-08-16) and host-tested only; the topology claim was cross-checked against `hardware/mainBoard/kiln.kicad_pro` via the KiCad MCP server this pass (`get_kicad_component_connections` on K1/K4) but the live netlist returned no populated nets for either reference (likely a stale/unbuilt netlist, not evidence against the schematic-documented topology) — so the topology claim rests on the cited schematic-derived documentation, not on a netlist this pass independently re-derived. |
| H4 shock during service | **P:** physical isolation, TVS/current-limiting on input rails (`hardware/mainBoard/Power.kicad_sch`), K4 mechanical contactor | Standard practice, not re-verified as part of this pass — hardware review, out of scope here. Accepted as adequately covered by physical design, not by firmware. |
| H5 both processors agree falsely | **G:** dual-processor design itself — KilnFW's relay-authority gate (`relay_authority_on_blocked()`) and SaftyFW's independent guard set are separate codebases reading separate sensors | **A (accepted risk).** No cross-check exists that either processor's "healthy" verdict is *correct* rather than merely self-consistent — e.g. both could be reading a shared, physically-faulted thermocouple wire (H9). Not designed against; documented, not solved. **Owner decision 2026-10-04: an ESP-vs-Pico thermocouple cross-check is REJECTED, and none is built.** The "thermocouple out of the chamber / reading low while heating" case is instead covered by KilnFW `thermal_guard` guard 1 (`THERMAL_GUARD_TRIP_HEATING_FAILED`, ESP side only, nothing added for it): while commanded duty is at/above `progress_duty_min` (default 0.5) the measurement must rise at least `sanity_rate_c_per_min` over a rolling window (default 300 s), or the zone trips. A TC pulled out of the chamber reads flat ambient while the element is at full duty, so it trips within one window ONLY while it is below 600 C or the zone shows no current or no peer within 35 C: guard 1's current relief (g1ct) needs a reading of at least 600 C, so a TC pulled out at the start trips at the same second as before (measured 1.3 to 1.4 ks, true +58 to +110 C over plan); a TC that slips out above 600 C while the element carries current and a peer is within 35 C is NOT stopped by guard 1 (see the g1ct paragraph for the measured bounds) (host-tested in `test_thermal_guard.c`, defaults only, dithered so guard 8 cannot be the one that fires). **Precisely what that does NOT cover:** (a) a TC that reads low but still TRACKS the real rise (sheath partly out, thermally lagged mount) climbs at a healthy rate and guard 1 correctly stays quiet -- it is a rate check, blind to absolute error, pinned by a second host test so this row cannot claim more than the code does; (b) on/off zones (`zone_type` 1) have guard 1 disabled by design (a bang-bang zone legitimately idles near setpoint), and the owner rule is that no thermal-guard disable is ever built to paper over that; (c) guard 1 only runs while `profile_executor` drives the zone (see H1); (d) SaftyFW has NO equivalent -- its S8 is a MAXIMUM rate of rise and S1/S2 are over-temperature, so a low-reading Pico TC trips nothing on the Pico side. A Pico-side minimum-heat-rise or absolute-plausibility check is the only way to close (a)/(d); it is NOT implemented (the owner rejected the cross-check, and SaftyFW is not changed or flashed by this work). |
| H6 link loss unnoticed | **R:** KilnFW's link-loss watchdog drops relays and asserts `SAFETY_FAULT_SRC_PC_LINK` (opt-in, default OFF for the PC link; unconditional relay-drop). **CommonFW link protocol:** SaftyFW's own liveness split — soft trip at 1.5s (blocks new heat-on), hard 30s firing-abort (`LINK_PROTOCOL.md` §8, wired 2026-09-04, `profile_executor.c:1201-1236`, pinned by `test_safety_link.c:77-92`) | The 30s firing-abort is **host-test-pinned but not hardware-verified** — nobody has held the link down on the bench and watched it with a stopwatch (ROADMAP.md, "Blocked on hardware that does not exist yet": "Time the link-staleness ceiling... Code is flashed; nobody has held the link down"). SaftyFW cannot react to a *live* E-stop/fault report from the Pico either way — that path is one-directional today (`SAFETY_MODEL.md`, "Nothing on the main board reacts to a safety-processor-reported E-stop or fault"). |
| H7 E-stop unreachable | **G:** S7, GPIO9 debounced 50ms, normally-closed wiring (cut cable/pulled connector/press all read as stop); firmware also independently commands `relay_owner` into TRIPPED on assertion, pinned end-to-end by `firmware/SaftyFW/test/test_estop_deenergizes_relay.c` | **Resolved in code and closed by owner decision on wiring.** The E-stop *polarity* bug (S7 inverted, shipped and fixed 2026-08-24, `discrete_pin_policy.c`) is closed and negative-tested. A contact is physically fitted on this bench board (GPIO9 confirmed LOW/healthy 2026-09-08, superseding the earlier "no jumper fitted" note — `HARDWARE.md` §5). The double-pole design's pole 1 (hardware-interrupting the line contactor coil, `HARDWARE.md` §5.1) will **not** be wired on this fixture — owner decision 2026-09-10, "consider it closed so long as the signal is checked and acted on" — so the E-stop here is **firmware-mediated only**: it depends on the safety processor running and reaching the trip path, unlike a wired pole 1 which cuts power regardless of firmware state. Immaterial on this ~4 W/120 V fixture (`HARDWARE.md` §5.1); a real kiln installation should still wire pole 1. |
| H8 bad OTA leaves unsafe state | **R:** both update paths refused unless idle and cool (`SAFETY_MODEL.md`-adjacent update interlocks); `flash_firmware()`'s post-flash verify (tooling, not firmware) | The specific item "link-loss heating block **not** bypassed during a Pico update" is **pinned in CI (2026-09-04) but still OPEN as a hardware-exercise item** — "a test suite is not a substitute for running a real update while heat is nominally blocked and confirming it stays blocked" (ROADMAP.md M8/M13). Argued + host-tested only, not hardware-verified. |
| H9 downstream-of-both-relays SPOF | none identified as closed | **A (accepted risk) — now concretized (§3 item 4a).** The relay stages are not literally one shared point; they are staged in series (contactor, then per-zone SSRs) and each is genuinely single-point for a different reason. The line contactor is the single point whose failure disables K4's *entire* real-world effect (every SaftyFW guard trip becomes cosmetic, not just S9's), while each per-zone SSR is the single point downstream of *both* authorities for that zone's element specifically (a stuck SSR keeps that element hot regardless of the ESP's own command, and is normally still caught by K4/contactor dropping — unless the contactor has *also* welded). Neither failure alone routinely causes uncontrolled heat; a welded contactor plus a welded/stuck SSR (or an ESP-side command left on with no independent overtemp backstop) does. No specific mitigation beyond K4 itself is documented, and this system's evidence for K4→contactor actually being wired as documented is schematic-derived, not bench-proven (§3 item 4a). **H9 CT alarm (owner decision 2026-10-04): an ALARM, not an interruption.** (A NaN CT reading is treated as unknown and skipped; an infinite reading with every relay off counts as above the floor.) KilnFW now latches a loud alarm when CT current stays above the noise floor while EVERY relay is commanded off (`ct_leak_alarm.c`, run from `safety_poll_task`'s service block; no new task, route or stack buffer). It cannot cut power -- the stuck device is downstream of every authority the ESP has -- so the residual risk is unchanged: a welded contactor/SSR still conducts until a human opens the disconnect. What the alarm adds is that the fault is no longer silent: it shows on the dashboard (`ct_leak`) and the LCD trip strip, as the `ct_leak_alarm` item in `/api/readiness`, in the device log at error level, and it REFUSES a new firing (readiness gate `ct_leak_alarm`) while active. Definitions: "every relay off" is the FULL relay shadow (`kiln_io_relays_off_ms()`: all four relays, zone, manual and aux alike), so a vent or fan on a spare relay never false-alarms; any relay on, or a profile/autotune/CT-sweep running (relays chop), suspends evaluation. The shadow must have read all-off for 5 s before a sample counts (relay-release decay), current must stay above `ZONE_SWEEP_NORMAL_NOISE_FLOOR_A` (0.045 A, shared via `ct_noise_floor.h` and rescaled by live `k_ct`) for 10 s to raise, and the latch clears only after 30 s below the floor with relays still off. It respects `ct_installed` (0 = no CT, never alarms; unset reads installed) and `ct_topology`. **Limits:** it is only as good as the CT path. On this rig `ct_topology` is summed and only the channel-2 clamp is fitted and fed, so the alarm is on a SUMMED-CT path: it can say current flows with all relays off but cannot attribute it to a zone or relay, and a leak on a branch the clamp does not enclose is invisible. The floor is also a trade-off: a leak below 0.045 A (bench zones draw about 50 mA each, so one stuck bench element is only just above it) is not seen. Everything depends on the Pico's CT telemetry over the link; link-down holds the latch but evaluates nothing. Never exercised with a genuinely welded device on real hardware (same missing jig as H3). |
| H10 guard masked / unreachable | **Process, not a guard:** `GUARD_TEST_MATRIX.md` §6/§6a/§6c/§10 — an explicit, repeatedly-recomputed reachability audit | This is the one hazard with strong process evidence: as of §6c (2026-09-03), 11 of 14 implemented guards are structurally reachable; S1/S13/S14 are deliberately configured off (not bugs); S8 exists but is excluded from the denominator pending a measured ramp. S6a is reachable in source but **cannot be provoked by any current host fixture** (`virtual_dut`/SimFW were both removed 2026-08-28) — bench hardware is the only way to exercise it. See §5 below for the full evidence table. |
| H11 the two processors silently hold different configurations | **G/R:** the standing config-divergence invariant — the ESP compares its saved snapshot of the Pico's commissioning parameters against the Pico's live ones (format version + hash identity) and, on any mismatch, raises an alarm and disables the heaters. The two-processor apply is transactional (`kiln_cfg_swap.c`), with a persisted marker so a crash mid-apply is detected and recovered at the next boot rather than being left half-applied | **Detection is designed and latched, but the dangerous *precursor* is a different row's problem.** Divergence is deliberately un-dismissable: there is no operator control to acknowledge it, only re-pushing a config until the halves genuinely agree, so it cannot be clicked away and forgotten. The residual risk is scope, not mechanism: this compares the config the Pico *reports*, so it catches a failed/partial push and a stale Pico, but not a Pico whose stored config is itself wrong (a bad value correctly pushed and correctly echoed reads as perfectly converged — that is H1/§3.1's problem, not this one). An **UNCONFIGURED** Pico is the worst case here, because `abs_max_temp_c` defaults to `0.0f` which S1 reads as "never trip" (§3 item 1): such a board is a missed-trip state that *looks* quiet, and the re-push on a detected Pico reboot is what closes it. Host-test and source evidence only; not provoked on hardware by desynchronizing the two processors and watching the heaters actually go down. |

---

## 3. Residual risks and non-protections — stated plainly

This system does **not** protect against, or protects only partially against,
the following. Each was checked against code/docs before being written down
here; none is copied from an unverified summary.

1. **An uncommissioned board has no temperature ceiling — but this board is
   now commissioned.** `abs_max_temp_c` DEFAULTS to 0, which
   `safety_guards.h`'s own convention reads as "not commissioned, never
   trip" — a deliberate design choice (fail loud at commissioning time, not
   fail dangerous with a guessed default). That was this bench board's
   documented state on 2026-08-28 (`firmware/KilnFW/TODO.md`, and this
   file's own hazard row above, both said `set: true, value: 0`). **Verified
   live 2026-09-04, read-only, via `GET /api/safety/commissioning`
   (`firmware/KilnFW/App/drivers/http/safety_cfg_http.c`'s
   `commissioning_get_handler`) against the running board: `abs_max_temp_c`
   is now `{"set":true,"value":80}`, `commissioned:true`, config CRC
   matched (not stale).** Confirmed against source, not assumed: reading
   `firmware/SaftyFW/src/safety_guards.c` (READ ONLY) shows S1's trip test
   is gated on `cfg->abs_max_temp_c > 0.0f`
   (`SAFETY_TRIP_OVERTEMP`/`abs_max_temp_c`, ~line 603-631) — with the value
   now 80, S1 is live: it computes
   `ceiling = min(abs_max_temp_c, firing_max_c + firing_margin_c)` and trips
   on the 3rd consecutive tick over that ceiling, de-energizing K4
   independently of the ESP32-S3. The commissioning-gate interlock
   (`GUARD_TEST_MATRIX.md` §8, closed 2026-08-28) is presumably what caused
   this to get set, though this pass did not trace exactly when/how it was
   commissioned — only that it now is. The
   commissioned ceiling (80°C) is identical to, not tighter than, the
   ESP-side zones' own `max_temp_c` (80°C) — real backstop against the ESP
   continuing to command heat, but not a second, lower line of defense.
   **Decided by the owner, 2026-09-05: `abs_max_temp_c` STAYS at 80°C, by
   design.** Intent stated directly: the Pico's ceiling is meant to be the
   same as or looser than the ESP's — a second set of eyes on the same
   limit, never a tighter envelope of its own. This closes the item; do not
   re-raise it as a gap that S1 "only mirrors" the ESP — that is the
   intended relationship, not an oversight.

2. **S8 (rate-of-rise), S13 (borrowed-TC-stale) and S14 (overcurrent) remain
   commissioned OFF today**, confirmed by the same live read: `max_rate_c_per_min`=0
   (S8, disabled, same 0-means-never-trip convention as S1 used to be),
   `tc_source`=0/`OWN_J7` (S13's BORROWED_ZONE/BOTH gate, not engaged), and
   `ct_installed`=0 with `i_normal_a[0..2]` unset (S14 — WARN-only by design
   regardless, not a trip guard, `safety_guards.c` ~line 930-960). These are
   dormant by design/commissioning gap, not defects — see
   `GUARD_TEST_MATRIX.md` §6/§9 for the existing analysis, unchanged by this
   pass.

3. **Stale as of 2026-09-10 — superseded, see H7 above.** This item
   originally read: "the E-stop input is not exercised by a physical stop
   action on a freshly-built board... present and quiet, not press-tested."
   That premise ("no jumper or button... documented as fitted") was itself
   corrected 2026-09-08 (`HARDWARE.md` §5: a contact is physically fitted),
   and `firmware/SaftyFW/README.md`'s bench verification procedure plus
   `estop_verification.c`'s durable operator record now give pole 2 an actual
   demonstrated press-to-open test, not an assumption. Pole 1 (the physical
   interlock) will not be wired on this fixture — owner decision 2026-09-10,
   see H7 — so it is never press-tested here by design, not by oversight;
   that is the firmware-mediated-only consequence H7 states.

4. **Current sensing can be disabled entirely** (`ct_installed = no`), a
   first-class, ASKED commissioning state (`GUARD_TEST_MATRIX.md` §9). On a
   CT-less board, S3 (load-stuck-on), S4 (load-inactive WARN), S9
   (trip-ineffective), S11 (frozen-sensor — added to this list 2026-09-04,
   see below), and S14 (overcurrent) are all **structurally inert**,
   and S6b's soft current-gated tier degrades to the unconditional 120s
   backstop only. Four of these five (S3, S4, S9, S14) are deliberately
   held inert, reported as such via `ct_guards_disabled`, with the reasoning
   recorded at `GUARD_TEST_MATRIX.md` §9. **S11 is different: it is a real
   side effect (`heat_commanded` is wired from the same `any_current_present`
   these guards share, `safety_core.c:1090`), not a decision anyone recorded
   — until this pass it was not even listed here or in §9's table, and H2's
   row above described it as merely "not yet hardware-verified" rather than
   "cannot fire in the current configuration." That gap in the documentation,
   not the underlying behavior, is the unintentionally-dormant finding.**
   **Live-confirmed 2026-09-04** (`safety_get_status`, `dc39b09`):
   `ct_installed = 0`, currents `0.00 A, 0.00 A, 0.00 A` on the bench rig
   right now — every guard in this paragraph is inert today, not
   hypothetically. This is a real reduction in coverage that an operator can
   select, and on this rig it is currently selected.

   **The practical consequence, stated plainly: with no CTs fitted, nothing
   in this system detects a welded contactor today.** S9 is the guard H3's
   hazard row rests on, and it cannot fire while `current_sensing_disabled`
   is set. KilnFW provides no independent backstop — its `current_a[]` is
   relayed RP2040 CT telemetry, not a second sensor (`safety_link_frames.c:632-634`;
   `hardware/mainBoard/CurrentSense.kicad_sch`'s ADC feeds the RP2040 via
   `current_task.c`, not the ESP32-S3). **Owner decision, not acted on here:**
   arming S3/S4/S9/S11/S14 requires (a) physically fitting CTs per
   `hardware/mainBoard/CurrentSense.kicad_sch`/`CURRENT_SENSE.md`, (b) running
   the one-relay-at-a-time channel mapping check (`CURRENT_SENSE.md` §5 step
   2 — the gate `GUARD_TEST_MATRIX.md` §3.3 already documents), and (c)
   commissioning: setting `ct_installed = 1`, a valid `ct_channel_map`, and
   loading a real per-channel calibration via `safety_set_ct_cal` (the
   read-only counterpart, `safety_get_ct_cal`, and the calibration record
   itself, `config_store.h`'s CT-cal fields, already exist as the intended
   commissioning path — neither was called or written as part of this
   verification pass, per this task's own read-only constraint).

   **Owner decision, framed against the topology, not fear:** the case for
   fitting CTs should not rest on "an undetected weld exists" alone — item 4a
   below shows the series topology already tolerates a *single* weld of
   either device without immediate uncontrolled heat. What CTs concretely add
   is (a) S9 — direct detection of "K4 was just dropped and current is still
   flowing," which is exactly the residual case the topology admits it cannot
   defend against (a welded contactor), and (b) S3 — detection of a stuck SSR
   with no heat commanded, closing the *other* half of the double-failure
   pair before it becomes double. That is a precise, load-bearing addition,
   not a hedge against an unquantified fear — it is the one check this board
   structurally cannot perform any other way, because nothing on either
   processor can otherwise tell "the relay/contactor did what I asked" from
   "it didn't."

4a. **Topology finding, added this pass (2026-09-04): the two relay
   authorities gate two different, staged points, not one shared point** —
   `firmware/SaftyFW/docs/HARDWARE.md` §3 (schematic-traced 2026-08-16,
   `SSD.kicad_sch`, cross-checked this pass against
   `hardware/mainBoard/kiln.kicad_pro` via the KiCad MCP's
   `get_kicad_component_connections`; that live query returned no populated
   nets for K1 or K4, so it neither confirms nor contradicts the documented
   topology — the netlist appears stale/unbuilt, not evidence of anything).
   Every relay on the board (K1, K2, K3, K5 on the ESP; K4 on the RP2040) is
   a **pilot relay only** — none carries element current:

   ```
   mains ──> [ line contactor ] ──> [ SSRs, one per zone ] ──> heating elements
                    ^                        ^
                    │ coil                   │ control
              K4 (RP2040, pilot)      K1/K2/K3/K5 (ESP, pilot, one per SSR)
   ```

   K4 energized = contactor coil energized = contactor closed; K4 dropping is
   *supposed to* open the contactor and kill power to the entire SSR stage,
   independent of what the ESP is commanding. The ESP's K1–K3 separately gate
   each zone's own SSR downstream of the contactor. **Single-failure table**
   (argued from this schematic-derived topology, not bench-proven):

   | Failure | Does heat flow? | What (if anything) stops it | Detected today? |
   |---|---|---|---|
   | K1 (or K2/K3) welds closed, K4/contactor healthy | Only if that zone's SSR also conducts, same as normal commanded-on operation | **Yes** — SaftyFW cannot see K1's coil state, but it *can* see the downstream effect (overtemp via its own thermocouple → S1; or current-with-no-context via S3 if CTs were fitted) and drop K4, which cuts power to the whole SSR stage including the stuck channel. This is the series protection working as designed. | Overtemp path yes (S1, CT-independent); S3's more specific signature is CT-gated, currently inert |
   | K4 welds closed (or its coil-drive path sticks), contactor coil stuck energized, SSRs healthy | Not by itself — SSRs still individually gate their elements | **Nothing.** SaftyFW's every guard trip (S1, S2, S6a/b, S7, all of them) still computes and still commands K4 off, but that command no longer has any real-world effect once the contactor is welded. This is the finding that matters most: it is not "S9 doesn't fire," it is "the entire independent veto authority is silently disabled while every other guard keeps reporting as if it still worked." | **No** — no guard checks that a K4-off command actually opened the contactor; that check *is* S9, and S9 is CT-gated |
   | Line contactor's own mains contacts weld (the contactor itself, not K4) | Same as the K4-welds row — contactor stuck closed regardless of K4's state | Same as above — nothing, until a second failure (a stuck SSR, or the ESP alone running past its own limits) turns it into real uncontrolled heat with zero independent backstop | **No** — same gap; this and the K4-weld row are operationally indistinguishable from SaftyFW's point of view |
   | A per-zone SSR welds/shorts closed, contactor healthy | Yes, for that zone, regardless of ESP command | **Yes** — K4/contactor dropping cuts input power to the whole SSR stage; this is explicitly why the contactor sits upstream of the SSRs (`HARDWARE.md` §3: "It does defeat a welded/shorted SSR... the reason guard S3 exists") | S1 overtemp path yes; S3's specific "current with no heat commanded" signature is CT-gated, currently inert |
   | Contactor welded **and** a per-zone SSR also welded/stuck (or ESP commands heat with no independent ceiling) | **Yes, uncontrolled** | **Nothing independent of the ESP.** This is the true double failure the series topology is meant to make rare — one authority alone failing is tolerated, both failing (or one failing plus the surviving authority never being asked to intervene) is not | **No** on this rig — S9/S3 (the guards that would catch exactly this) are both CT-gated and inert |
   | Safety link lost (UART/isolator failure) | No new heat commanded; a running firing continues until ESP-side 1.5s/30s timers act (H6) | K4 defaults to whatever SaftyFW's own guards decide independently — link loss does not by itself change K4/contactor state, it changes whether the ESP will *ask* for more heat | Covered by H6, not a new SPOF for H3 |

   **The corrected headline:** "nothing detects a welded contactor" (established
   `8955763`) is true and unchanged. It is also incomplete on its own — a
   welded contactor in isolation does not immediately cause uncontrolled
   heat, because the SSR stage downstream still individually gates each
   element. What it *does* do is quietly convert this board from a
   dual-authority system into a single-authority (ESP-only) one for every
   hazard SaftyFW's guards address — S1 overtemp, S2, S6a/b, S7 included —
   because their only real-world effect runs through the contactor. The
   genuinely single-point failure is therefore twofold, not one thing: the
   **line contactor's own contacts** (whose failure disables the *entire*
   RP2040 veto, not just H3's guard) and **each zone's own SSR** (whose
   failure is normally still caught by that same veto, unless the contactor
   has independently failed too). A fire requires the double failure, not
   the single one — but today, on this CT-less rig, there is no independent
   signal that the first half of that pair has already happened, so an
   operator has no way to know they are one failure away from the double
   case rather than two.

   **What this pass verified versus inferred:** the topology (contactor
   upstream of SSRs, all relays pilot-only) is read from
   `firmware/SaftyFW/docs/HARDWARE.md` §3, which cites its own schematic
   trace (`SSD.kicad_sch`, 2026-08-16) and includes the schematic's own
   "not rated for use with heaters" annotation on K4 as corroboration. This
   pass did not independently re-derive the mains-side wiring from the
   netlist (the KiCad MCP query above came back empty) and, per this task's
   constraints, did not and could not touch a real contactor or SSR to
   confirm the failure modes above on hardware. **Open question for the
   owner, not answered by any document in this repo:** what contactor and
   SSR model numbers are actually wired at J8/J3/J4/J11/J10 on this specific
   physical rig, and has either ever been inspected for contact condition?
   Nothing in the schematic or firmware can answer that — it is a fact about
   the owner's own external wiring.

   **Detection options beyond CTs, assessed 2026-09-04:**
   `docs/CONTACTOR_FEEDBACK_OPTIONS.md` — owner decision, no recommendation.
   Headline: every K1–K5 pilot relay (K4 included) is DPDT with one entire
   Form-C contact set wired to nothing (schematic-confirmed, `SSD.kicad_sch`),
   and the ESP already has a spare opto-isolated input landed on an external
   screw terminal (`IO_1`/J24) doing nothing today — either could carry a
   contactor auxiliary-contact signal if the physically fitted contactor has
   one (unverified — owner question). Also confirms
   `relay_owner_is_energized()` (`firmware/SaftyFW/src/tasks/relay_owner.c`)
   is a software mirror of the command, never a pin read-back, so it cannot
   itself detect a weld. CTs and contactor feedback are argued as
   complementary, not alternatives: CTs catch a welded SSR (via the current
   symptom) and confirm after the fact; contactor feedback catches the
   contactor specifically and can do so before any current-based symptom
   appears — neither substitutes for the other, and landing a feedback
   signal on the ESP rather than the RP2040 trades away the independence
   that makes it valuable in the first place.

5. **S9's welded-contactor escalation has never been provoked with a
   genuinely welded contactor.** It is argued from code inspection
   (`safety_guards.c:363-389`) and reachable in source (§6c), but the only way
   to test it for real needs a hardware jig injecting AC current through the
   CT loop while confirming K4's coil drive is de-energized — no such jig
   exists in this repo (ROADMAP.md M4). This is the single most safety-load-
   bearing guard in the system (the backstop against "the trip fired and
   nothing happened") and it carries the thinnest evidence.

6. **The safety processor's own E-stop/fault report does not affect the main
   board's relays.** The isolated fault line is one-directional (ESP → Pico
   only, via GPIO6/U1). If the Pico independently detects a fault or E-stop,
   KilnFW does not react to it beyond what it can observe over the telemetry
   link — `SAFETY_MODEL.md` states this plainly: "Today: no."

7. **A live thermocouple fault outside a running profile is invisible to
   KilnFW's relay gate.** `SAFETY_FAULT_SRC_THERMO` is only live-asserted
   while `profile_executor` is actively driving that zone; a raw
   `THERMO_CMD_READ` or the dashboard's idle status view reports the fault
   byte but nothing downstream acts on it.

8. **No cross-check exists that the two processors' "healthy" verdicts are
   independently correct** rather than merely self-consistent (H5/H9 above).
   A thermocouple physically shared or routed through the same failure point
   for both processors is not designed against. H5 is covered by the existing thermal_guard guard 1 (`THERMAL_GUARD_TRIP_HEATING_FAILED`, no disable, tests pinned in `91f974d0`), with the residual gaps listed in the H5 row above: (a) a low-reading TC that still tracks the rise, (b) on/off zones have guard 1 off by design, (c) it runs only while the executor or autotune drives the zone, (d) the Pico has no minimum-rise check. The H9 CT-current-while-all-relays-off alarm is implemented (see H9 above).

9. **RESOLVED, corrected 2026-09-04 (was stale, not open).** This item
   previously claimed `SAFETY_FAULT_SRC_APP` latches forever on a transient
   control-task stall recovering on its own (guard 9, "found on the bench
   2026-08-25" — that bench-discovery claim was already retracted elsewhere
   in this document as unsupported). Re-checking the underlying claim itself
   against the current tree shows it is also stale: the fix
   (`guard9_assert_stale_tick_fault()` ORing into `s_exec.global_fault_source`,
   cleared by `profile_executor_halt()` → `clear_this_runs_faults()`) landed
   in `0d85dbb` on 2026-08-27, two days after this item was written, and this
   document was never revisited. It is host-tested against the real
   functions (`App/test/test_profile_executor_prestart.c`, "the operator's
   halt deasserts `SAFETY_FAULT_SRC_APP`, closing the loop this defect left
   open"). The remaining behavior — the fault requires an operator halt to
   clear rather than self-clearing the instant the tick resumes — matches
   every other `thermal_guard` trip's acknowledgment-required pattern and is
   not treated as a defect elsewhere in this document; see
   `firmware/KilnFW/docs/SAFETY_MODEL.md` for the full correction.

10. **`/api/readiness` is a REAL interlock, on both firing and autotune, for
    five of its items; advisory for the rest** (owner decision 2026-09-09,
    firing gate implemented first, autotune gate extended the same day, a
    fifth item — `safety_ceiling_match` — promoted into the same blocking set
    2026-09-14; supersedes this item's previous text, which stated that
    readiness gated nothing at all — that was accurate when written and is no
    longer, and a version of this item that named only the firing path would
    itself now be stale).

    - **What changed.** `App/drivers/safety/readiness_gate.h` turns five
      checklist items into a refusal on every firing-start path AND every
      autotune-start path: `recovery_mode`, `safety_trip`, `crash_report`,
      `estop_verified` and `safety_ceiling_match`. There is exactly one decision function
      (`readiness_gate_refuses_start()`), called from two choke points:
      - `profile_executor_run()` — the single choke point all firing-start
        paths funnel through (POST `/api/profile_exec/start`, both LCD start
        buttons, and the benchproto RUN command).
      - `autotune_begin_run_locked()` — the single choke point all
        autotune-start paths funnel through (the step-test, target-step and
        relay-feedback entry points all call it before doing anything else,
        which in turn are reached from POST `/api/autotune/start` and the
        benchproto AUTOTUNE command; there is no LCD autotune-start button).
      Autotune commands heat through the same relays a firing does, so a gate
      on firing alone left a second, equally capable path to heat completely
      unguarded — an unverified E-stop or an unacknowledged crash report
      blocked a firing but not an autotune run until this extension.
      `profile_exec_start_post_handler()` and `autotune_start_post_handler()`
      each additionally check it before reading the request body, purely so
      the HTTP client gets a `409` naming the item rather than a generic
      `400` — a legibility duplicate of the same call, not a second rule.
    - **The rest of the board's heat-causing surface — checked, NOT fully
      covered.** Firing and autotune are not the only ways this board can
      energize a heater relay. `kiln_io_owner.c`'s `relay_on_blocked()` names
      itself "the ONE choke point every MANUAL relay-ON command reaches":
      `kiln_io_owner_command_set_relay()`/`_set_relay_mask()`, reached from
      the LCD's manual override (`ui_page_temperature.c`), the benchproto
      `SET_RELAY`/`SET_RELAY_MASK` commands (`uart_bridge_io.c`), and — only
      while danger mode is armed — POST `/api/diagnostics/danger/relay`
      (`diagnostics_http.c`).

      **Re-verified 2026-09-15, one route name corrected.** This bullet
      previously named POST `/api/relay` as a live manual-relay route. That
      endpoint does **not** exist at HEAD: `relay_post_handler()` was deleted
      2026-08-27 together with its only caller `manual_page.html`
      (`dashboard_http.c`, the comment block where the handler used to be).
      The shared gate + write it called, `dashboard_set_relay()`, is
      untouched and still shared — only the HTTP door is gone. The surviving
      manual-relay surface is the three callers named above. `zones_current_sweep_engine.c`'s CT-calibration
      sweep (`zone_sweep_hw_energize()`) also drives relays directly, through
      `kiln_io_owner_command_set_relay_mask()`, outside both
      `profile_executor_run()` and `autotune_begin_run_locked()`.
      **Neither path calls `readiness_gate_refuses_start()`.** Both are gated
      only by `relay_authority_on_blocked()` (a latched safety trip — one of
      the five items, enforced here independently of the readiness checklist)
      and the OTA-update interlock — `recovery_mode`, `crash_report` and
      `estop_verified` do not block either one. Manual relay control is
      additionally the one place `danger_mode_active()` (the diagnostics
      page's explicit-accept bench-test mode) deliberately bypasses even
      that safety-trip/OTA gate, by design, so an operator can bench-test a
      relay/contactor with nothing fighting the test — this is pre-existing,
      documented behavior (`danger_mode.h`), not a gap introduced here.
      This was a real gap, **re-confirmed in code at HEAD 2026-09-15**: an
      unverified E-stop or an unacknowledged crash report would refuse a
      firing or an autotune run but would NOT refuse a manual relay-ON (LCD
      override, benchproto `SET_RELAY`, or the danger-mode route) or a
      CT-sweep write. Raised in
      `docs/audits/manual_relay_readiness_gating_options_2026-09-15.md`,
      which laid out four options; **the owner chose Option B the same day,
      and it has now been implemented.** `relay_on_blocked()` gains a fourth
      check, `crash_report_has_unacknowledged()` — a cached, no-I/O flag
      (`App/drivers/safety/crash_report.c`/`.h`) kept valid from
      `crash_report_init()` in early boot (before `boot_guard_init()`, before
      `kiln_io_owner_start()` — including throughout RECOVERY MODE) and
      refreshed by `crash_report_acknowledge()`/`crash_report_clear()`. It
      refuses with a distinct `KILN_IO_OWNER_RELAY_ERR_CRASH_UNACK` /
      `DASHBOARD_RELAY_ERR_CRASH_UNACK` result (same pattern as
      `..._ERR_UPDATING`) so callers do not misreport it as a live safety
      fault, and covers the LCD, benchproto and CT-sweep paths in this one
      choke point. Danger mode still bypasses it, logged the same way it
      already logs bypassing the OTA-update interlock. **`recovery_mode` and
      `estop_verified` remain deliberately ungated on manual control** — the
      owner's stated reasoning (option doc §8): `recovery_mode` names the
      exact situation manual control exists for, and gating
      `estop_verified` risks locking an operator out of the procedure that
      sets it. Relay-OFF is never blocked by any of this.
    - **NO OVERRIDE.** There is deliberately no password bypass, no
      confirm-dialog escape and no `force` parameter. If the E-stop interlock
      is unverified, the board does not fire. This was the owner's explicit
      instruction, not an implementation default.
    - **One definition of each rule.** The gate does not decide, for itself,
      what "tripped" or "unverified" means. Each item is decided by calling
      the SAME `readiness_*_status()` pure predicate `readiness_http.c`'s JSON
      handler calls to render that item, and blocks on exactly one condition:
      *the gate blocks item X iff item X's displayed status is
      `READY_NOT_DONE`*. That makes the page and the interlock structurally
      incapable of disagreeing — the failure this repo has hit four times as
      the "reset one side of a pair" class. Held in place by
      `test_readiness_gate.c` (the biconditional, over all 64 fact
      combinations) and `check_readiness_gate_display_agreement.ps1` (that
      both files still route each item through the same predicate and the same
      item key).
    - **What is genuinely NEW enforcement.** Only `estop_verified`. The other
      three were already refused on the start path or just before it, and
      making them explicit here removes surprise rather than adding
      protection — with one real gap closed: an unacknowledged
      **`crash_report`** was previously enforced ONLY by the PC-side
      `capability_preflight`, so a start from the LCD or the web UI on a
      crashed board was accepted. It is now refused by firmware too.
      Per item, as verified 2026-09-09:
      - `recovery_mode` — already enforced: `main_control_bringup.c` never
        calls `profile_executor_start()` in recovery mode, so `s_exec.lock` is
        NULL and every entry point refuses; plus the explicit, shared-wording
        refusal in `system_mode_gate.c` (docs/SYSTEM_MODE_GATE.md slice 2,
        2026-09-27 -- formerly a separate, HTTP-only `recovery_start_refusal.h`).
      - `safety_trip` — already enforced: `profile_executor_run()`'s
        `relay_authority_on_blocked()` check refuses a start while heat
        authority is blocked, which a latched trip does; and the Pico refuses
        to enable heat regardless.
      - `crash_report` — was **not** enforced in firmware (only
        `tools/PcTools/src/kilnctrl/capability_preflight.py`). Now enforced.
      - `estop_verified` — was enforced **nowhere**. Now enforced. Pole 1 of
        the E-stop (in series with the external contactor coil) is wiring
        firmware structurally cannot observe, so the honest coverage is a
        documented bench procedure plus a durable operator record
        (`estop_verification.h`); this gate is what makes that record matter.
    - **What stays advisory, deliberately.** `guard_max_temp`, `hardware`,
      `safety_context`, `cfg_fs`, `network`, `commissioning` and the rest do
      NOT block. `guard_max_temp` in particular already has a better refusal
      deeper in `profile_executor_run()` (the guard-5 zone-ceiling check) that
      knows which zones the profile actually uses; the checklist item is a
      whole-board summary and would refuse firings guard 5 correctly allows.
      Adding an item to `readiness_http.c` does not add it to the interlock.
    - **Operator legibility.** A refused start names the single blocking item
      and the action that clears it, front-loaded so a truncating LCD dialog
      still shows which item refused. The HTTP `409` carries the item's
      `/api/readiness` key as `readiness_item`, and the dashboard shows the
      message and links straight to that row on the readiness page, for both
      the firing and the autotune start endpoints. The readiness page itself
      states which five items refuse a firing (not yet reworded to also
      mention autotune explicitly — the wording predates this extension).
    - **Interaction with the reboot/S6a sequence.** Rebooting reliably latches
      an S6a main-fault trip (see `sw_reset_http.c` and the Reboot section of
      `settings_page.html`). With `safety_trip` a hard gate, a reboot now
      leaves the board unfirable AND unable to start autotune until the
      operator clears the trip. That is correct, and the sequence — reboot,
      clear trip, start — is stated in the reboot copy and repeated in the
      refusal message itself.
    - **Not hardware-verified.** Implemented and host-tested only (the
      autotune extension's own coverage:
      `test_autotune_engine_prestart.c`'s `test_begin_run_refused_by_
      readiness_*` tests and `test_begin_run_passes_the_readiness_gate_
      when_ready()`, driving the real `readiness_gate_refuses_start()` the
      same way `test_profile_executor_prestart.c`'s equivalent tests do); no
      board
      was flashed for this change.

11. **Refusal of a relay-on command is invisible on the wire** — a refused
    `SET_RELAY` produces no reply; a GUI infers it only from state not
    changing within one report period. No explicit "refused, and here is why"
    signal exists today.

12. **On/off zones (`ZONE_TYPE_ON_OFF`) have no welded-contactor detection on
    the ESP — accepted coverage gap, added 2026-09-14.** Guard 3 (`RUNAWAY`)
    infers a welded output from "temperature rising while the zone is
    commanded off"; an on/off zone's channel cannot express that signature
    (it may be driving a vent/damper/fan with no rise-while-off relationship
    to its own duty at all), so guard 3 is disabled outright for this zone
    type (`docs/ON_OFF_ZONE.md` sec 1's guard table, guard 3 row). No
    replacement runs on the ESP. The only welded-contactor coverage that
    could apply to this output is CT-based (S14/S15 on the Pico) or physical
    contactor feedback, both out of scope for this feature and, per item 4
    above, **already structurally inert on this bench rig today**
    (`ct_installed = 0`). This is an accepted, argued gap, not a defect: a
    correctly-working on/off device's whole operating signature ("duty high,
    measurement flat or falling") is indistinguishable from guard 3's own
    trip condition, so no correct implementation of guard 3 could run on
    this zone type without false-tripping on ordinary use. **Argued only —
    no host test proves an absence, and no board on this bench has ever run
    an on/off relay.**

13. **`max_temp_c == 0` no longer unconditionally means "uncommissioned,
    refuse to start" — the one relaxation ever made to that settled
    semantics, added 2026-09-14.** For a `ZONE_TYPE_HEATER` zone, `max_temp_c
    == 0` still means exactly what it always has: an unmeasured heating
    ceiling is lethal, so the executor refuses to start
    (`profile_executor_start.c`/`profile_executor_run.c`'s existing
    `zone_needs_ceiling()` check). For a `ZONE_TYPE_ON_OFF` zone with **no
    thermocouple assigned** (`thermo_mask == 0`, legal only for this zone
    type per `docs/ON_OFF_ZONE.md` sec 2), `max_temp_c == 0` does
    **not** block the run — there is no measured channel for a ceiling to
    apply to, so treating an unmeasured fan/damper the same as an unmeasured
    heater would refuse a legitimate, harmless configuration for no safety
    reason. The single predicate `zone_needs_ceiling(zi) = (zone_type ==
    HEATER) || (thermo_mask != 0)` is the one place this distinction is
    made, so a TC-equipped on/off zone (recommended whenever a temperature
    trigger is used) is unaffected and still gets a ceiling requirement like
    any measured channel. **Host-tested**: `test_zones_http.c:7174`'s
    `test_zone_is_on_off_and_zone_needs_ceiling()` exercises `zone_needs_
    ceiling()` directly for all three cases (HEATER always needs one, on/off
    WITH a TC still needs one, on/off with NO TC does not). Not
    hardware-verified — no on/off zone has ever actuated a physical relay
    (step 9 of `docs/ON_OFF_ZONE_PLAN.md`, still open).

---

14. **Aux (spare-relay on/off) loads must NOT be on the CT path -- owner
    decision 2026-10-04, `docs/SPARE_RELAY_ONOFF_PLAN.md` sec 14 item 11.**
    The relay masks the ESP sends the Pico are the whole relay shadow, so an
    aux relay cycling would suppress S3's "current with no relay commanded"
    for the correlation window and could hide a welded heater contactor.
    Decision: aux loads are wired outside the CT (a commissioning assertion;
    firmware cannot verify it), S3/S4/S14/S15 stay fully active with no aux
    suppression, and the ESP strips aux-bound relays from the relay masks it
    sends the Pico (WP-9), so the Pico never sees an aux relay as a commanded
    relay (no link field, no protocol bump, no Pico change). If an aux load is miswired onto a CT
    the expected outcome is a nuisance S3 or S4 trip, which fails safe.
    **Host-tested, not hardware-verified.** WP-9 landed (`bc21b218`): the single
    helper `safety_pico_relay_mask()` (`safety/safety_pico_relay_mask.h`) strips
    the enabled aux bits live on every PUSH_CONTEXT, before the
    `relay_recent_mask` update; host tests are in `test_aux_outputs_store.c`.
    No aux relay has ever actuated on a board. Residual: PUSH_CONTEXT per-zone
    fields still derive from zone `relay_mask` only. The "outside the CT" wiring
    rule is a commissioning assertion; firmware cannot verify it.

15. **Aux (spare-relay) outputs: no welded-contact detection, no K4 dependency,
    no guard change -- `docs/SPARE_RELAY_ONOFF_PLAN.md` sec 4, 5 and 14.**
    (a) Same accepted gap as item 12: the ESP has no welded-contactor detection
    for an aux output, and the Pico cannot see one (item 14 strips aux from its
    masks). (b) Aux is not behind K4 in firmware: the aux path takes no
    `heat_enable` claim of its own and is gated only by
    `relay_authority_on_blocked()` (link loss, Pico trip/fault source), the
    global check, so a Pico trip or E-stop drops aux on the ESP side. Whether
    the load has power with K4 open is wiring: ahead of K4 it stays live, behind
    K4 it is dead (owner decision 2026-10-04: varies per install, document both).
    Firmware cannot tell which. (c) Aux itself has no guard of its own, adds no
    guard disable or exemption, and never relaxes `max_temp_c`. A zone freed by
    converting an ON_OFF zone to aux (a HEATER zone with `relay_mask == 0`) is
    monitor-only (owner decision 2026-10-05, implemented via the single
    predicate `zone_is_monitor_only()`): no PID output, no ramp lock, no
    start-time ramp-rate-ceiling (guard 9) check, and the same `thermal_guard`
    exemption an ON_OFF zone has (guards 1/2/3/4 and the cross-zone guard off).
    Guards 5 (over/under temperature), 6 (sensor fault) and 7 (frozen sensor)
    stay live, and its `max_temp_c` still applies at start. The zone has no
    relay, so the exempted guards have no heater output to supervise. Its
    coupling row and column are masked out of feedforward, the S8 estimate and
    feasibility (`docs/SPARE_RELAY_ONOFF_PLAN.md` sec 10).
    (d) Aux fail-safe is fixed OFF on run end, abort and fault.
    **Host-tested only (`test_aux_outputs_store.c`, executor prestart tests,
    `test_zones_http.c`'s monitor-only coupling test, and
    `test_monitor_only_zone_tick_wiring()` driving the real executor tick:
    no PID output, no ramp-lock hold, no lag accrual, no guard-3 trip, and
    guard 5 still trips); no aux relay has ever actuated a physical relay.**

## 4. Evidence classification

Every claim above and every guard in the summary table is one of:
**argued** (code inspection only), **host-tested** (a specific host test
pins it), or **hardware-verified** (exercised on real silicon; commit/date
given).

| Guard / claim | Class | Evidence |
|---|---|---|
| S1 ceiling clamp (incl. NaN/-Inf property) | host-tested | `test_safety_guards.c::test_s1_ceiling_properties()`, 2026-08-19 |
| S1 reachability (structural) | argued | `GUARD_TEST_MATRIX.md` §6c, source-read against `safety_core.c:333` |
| S1 hardware trip | **not done** | no bench provocation on record for S1 in this repo |
| S2 overshoot-sustained | host-tested | `test_safety_guards.c` (119s/121s boundary, 2026-08-19) |
| S2 reachability + `virtual_dut` cross-check | argued + tooling (removed) | `virtual_dut` evidence existed but the tool was deleted 2026-08-28; source-reachability re-confirmed §6c |
| S3 load-stuck-on | host-tested | §2 provocation table |
| S3 reachability | argued | `current_sense_set_cal()` confirmed called, `current_task.c:243` (line drifted from a prior `:197` citation, re-confirmed 2026-09-17) |
| S3 hardware trip | **not done** | §3.4 rows unexecuted — "no hardware was touched to write this" |
| S4 load-inactive WARN | host-tested | §2 provocation table |
| S5 sensor validity (incl. per-tc_type band, CR1 readback) | host-tested | `test_max31856_tc_range_policy.c`, `test_max31856_decode.c` |
| S5 hardware fit (safety TC physically present) | **hardware-verified** | 2026-08-24, live link read "30.20 C (CJ 28.08 C)", `GUARD_TEST_MATRIX.md` §6a |
| S5 masking-before-fit finding | hardware-verified | same bench session; explains why no other guard had ever transitioned on this board before that date |
| S6a main-fault trip | argued | reachable in source (`safety_guards.c:459-462`, the S6a check itself — line drifted from a prior `safety_core.c:1073` citation, which is a different backstop entirely; re-confirmed 2026-09-17) since the wiring commits; **cannot be provoked by any current host fixture** — needs bench hardware, permanently (no I2C-expander/opto emulation exists or is planned) |
| S6b link-dead (both tiers) | host-tested | §2 provocation table (10s soft, 120s hard) |
| S6b hardware | **not done** | §3.4 row unexecuted |
| S7 E-stop trip logic | host-tested, negative-tested | `test_discrete_pin_policy.c`; polarity-inversion bug reintroduced and confirmed to fail 4+2 assertions, then restored (2026-08-24); relay-deenergize end-to-end pinned by `firmware/SaftyFW/test/test_estop_deenergizes_relay.c` |
| S7 pole 2 (telemetry) press-test | bench-verified procedure + durable record | `firmware/SaftyFW/README.md` "Bench verification procedure"; `estop_verification.c`, gated by `estop_verified` on `/api/readiness` |
| S7 pole 1 (physical interlock) | **not applicable to this fixture — closed by owner decision, not a gap** | owner, 2026-09-10: pole 1 will not be wired here; E-stop is firmware-mediated only on this fixture, `HARDWARE.md` §5.1 |
| S8 rate-of-rise (pure logic + config wiring) | host-tested | `test_s8()`, `test_safety_core_s8_wiring.c`, 2026-09-03 |
| S8 hardware / real threshold | **not done, and cannot be until a ramp is measured** | ROADMAP.md M3 |
| S9 trip-ineffective escalation logic | host-tested | §2 provocation table |
| S9 reachability | argued | `safety_core.c:1278` (`.relay_deenergized = !relay_owner_is_energized()` input wiring; line drifted from a prior `:1109` citation, which is the unconfigured-armed backstop, not S9 — re-confirmed 2026-09-17) |
| S9 hardware (real welded contactor) | **not done — no jig exists** | ROADMAP.md M4, explicit |
| S10 chamber-disagreement WARN | host-tested | §2 provocation table |
| S11 frozen-sensor trip | host-tested | §2 provocation table |
| S11 hardware | **not done** | §3.4 row unexecuted |
| S12 cold-junction WARN | argued + host-tested (ungated) | reads real snapshot, unconditional |
| S13 borrowed-zone staleness | host-tested | reachable in source (`context_borrowed_sample_counter_advancing()`); commissioning-gated off by default |
| S14 per-channel overcurrent WARN | host-tested | new guard 2026-08-28, `test_ct_disabled_guards()` pair-tested |
| S15 shared-CT commanded-sum-vs-measured deficit WARN | host-tested | new guard 2026-09-06, `test_s14_s15_summed_topology()` in `firmware/SaftyFW/test/test_safety_guards.c`; inert unless `ct_topology = summed`, which this board has not commissioned (`GUARD_TEST_MATRIX.md` §3.3/§3.4) |
| Relay-authority gate (KilnFW, all three callers) | argued + host-tested per caller | `relay_authority.{c,h}`; UART bridge, diagnostics HTTP, profile executor all confirmed routed through it |
| KilnFW thermal_guard guards 1,2,4,5,7 | **host-tested, not hardware-verified** | `App/test/test_thermal_guard.c` exercises the real `thermal_guard_tick()` (not a stub) for each of these, including override/arming/regression cases (e.g. `"guard 1 trips when commanded heat produces far less than sanity_rate_c_per_min"`, `"guard 4 eventually trips a zone that starts hot and never settles"`); no bench provocation of any of these five is on record (`SAFETY_MODEL.md` summary table, corrected 2026-09-04 — a previous pass of this row read "not yet live-tested" as "not tested at all" and understated the coverage; see `SAFETY_MODEL.md`'s own disagreement note) |
| KilnFW thermal_guard guard 6 (sensor validity) | hardware-verified | live-verified end to end, no TC attached, trip fired after exactly 3 bad reads, board relay stayed off (`SAFETY_MODEL.md`); also host-tested against the real function (`App/test/test_thermal_guard.c`) |
| KilnFW thermocouple reading hold (`tc_reading_hold.c`, 2026-12-20) | host-tested (`test_tc_reading_hold.c`, `test_profile_executor_prestart.c`), sim-measured (`docs/sim/TC_DROP_STUDY.md`); not hardware-verified | Changes what guard 6 and ride-through see, not what they decide. An invalid or stale zone reading, or a valid reading that fell by more than max(50 C, 200 x natural cooling rate x 5 s) in 5 s (100 C with no model) while the other heating zones did not, keeps its last trusted value while the channel's hold allowance lasts. The allowance is a leaky bucket per channel: full 15 s, every held second spends 1 s, every good live second refills 0.25 s, back to full at run start. When it is empty the reading passes through unchanged, so guard 6 (3 consecutive invalid ticks), the J7-zone / no-working-TC fault and ride-through then behave exactly as before. **Time to the old behaviour for a dead thermocouple goes from about 3 s to about 18 s** (15 s of hold plus guard 6's 3 ticks); for a flapping one it is bounded by the allowance (2 s out every 20 s is held for ever, 14 s out per 15 s reaches guard 6 on the second cycle, 10 s out every 20 s reaches it in the second cycle). A momentary dropout therefore no longer faults the kiln and no longer spends one of the 3 ride-through entries. **The value given to guard 5 (over-temperature) is never below the last trusted reading:** the held value is the last trusted one, which is at least the live reading in both triggers, a rising live reading is used on the very tick; but during an invalid-reading hold the true temperature can move unseen for up to 15 s per episode (the Pico still watches it), and the hold never touches the Pico's context frame (it reads the raw readings; its own S5 still trips at 60 s of a dead J7). Start gates read the live readings, never the hold (the profile start, both autotune starts and the current sweep start, which resets the bank). A fast fall that outlasts the allowance sends a non-J7 zone with a working neighbour to ride-through (it returns after 30 s within 75 C of the neighbours' median); the J7 zone and a zone with no working neighbour accept the reading as real (guard 4 stays the backstop). Guard 7 pauses its frozen timer and guard 3's rate path measures windows between live ticks over the real elapsed time and never resets because of a held tick (the CT path is unchanged). The bank is shared by three tasks and is guarded by one short critical section. Not closed: a permanent false-low smaller than the threshold (a -50 C offset), a permanent false-low on the J7 zone or a one-zone kiln (still faults or runs on after the hold), and a J7 zone that loses its thermocouple for more than the allowance. |
| KilnFW thermal_guard guard 3 (relay welded, thermal sanity) | host-tested, not hardware-verified | `App/test/test_thermal_guard.c`, including a named hardware-motivated regression case ("found on hardware 2026-08-12 against the simulated…") and the `runaway_margin_c` override; the only hardware contact this guard has had is the false-positive it was tuned against, not a genuine positive trip |
| KilnFW thermal_guard guard 9 (control-task stall) | host-tested (trip/priority AND fault-clear), not hardware-verified | the tick-stale fault path itself is a real-function test, not a stub (`App/test/test_safety_watchdog.c::test_tick_stale_still_faults_running_and_takes_priority`); the `SAFETY_FAULT_SRC_APP` fault-clear path is also a real-function test, not a stub (`App/test/test_profile_executor_prestart.c`, "the operator's halt deasserts `SAFETY_FAULT_SRC_APP`, closing the loop this defect left open") — the "never clears" defect this row used to describe was fixed in `0d85dbb` (2026-08-27), before this table's most recent correction pass, but that pass missed it; corrected 2026-09-04. No commit or bench record around 2026-08-25 (or any other date) shows a genuinely provoked control-task stall on real hardware — see `SAFETY_MODEL.md`'s own correction, which resolves the "found on the bench" wording the same way |
| KilnFW thermal_guard guard 8 (cross-zone plausibility) | **implemented, disabled by default; host-tested only** | `thermal_guard_tick()` in `App/drivers/control/thermal_guard.c` trips `THERMAL_GUARD_TRIP_CROSS_ZONE` after `CROSS_ZONE_PERIOD_S_DEFAULT` (600 s); inert until `cross_zone_max_delta_c` is set (default 0 = off, no measured cross-gain matrix exists); excludes on/off zones; cross-zone cases in `App/test/test_thermal_guard.c`; not hardware-verified |
| Link-loss 30s firing-abort (KilnFW side) | host-tested | `test_safety_link.c:77-92`, pinned 2026-09-04 |
| Link-loss 30s firing-abort, real bench | **not done** | ROADMAP.md: "Code is flashed; nobody has held the link down" |
| OTA interlock vs link-loss heating-block | host-tested (CI-pinned) | 2026-09-04 |
| OTA interlock vs link-loss, real bench | **not done** | ROADMAP.md M8/M13, explicitly still open |
| E-stop polarity fix itself | hardware-relevant, negative-tested at unit level | fixed 2026-08-24; "nothing in the host suite or this fixture could have caught it" before the pure-policy extraction — worth noting the *original* bug shipped invisibly for a time |
| `virtual_dut`/SimFW cross-check evidence generally | **withdrawn** | tool deleted 2026-08-28; every "Yes" reachability verdict that cited it now rests on source-reading alone (method 1), re-confirmed independently in §6c |

**Rollup (guard-level rows above, S1–S15 plus the two KilnFW-side items called
out separately):** roughly 21 discrete claims tracked here — **21
host-tested** (S1–S15's logic rows plus KilnFW guards 1,2,3,4,5,6,7, and
guard 9's trip/priority path **and** its fault-clear path, corrected
2026-09-04 — see the guard 9 row above), **3 hardware-verified** (S5's
hardware fit, S5's masking-before-fit finding, and KilnFW guard 6 — the
three rows in the table above actually labeled "hardware-verified"; the
E-stop polarity fix is deliberately excluded here, since its own row is
labeled "hardware-relevant, negative-tested at unit level," not
"hardware-verified"), and the remaining
**~8 explicitly marked "not done"** for hardware. What remains **argued
only** is narrower than a previous pass of this table claimed, and now
narrower still: S7's pole-2 press test is bench-verified (not argued), and
S7's pole 1 is not a gap at all — closed 2026-09-10 as not applicable to this
fixture (owner decision). What's left argued-only is S6a's permanent
hardware-only status. Guard 9's
fault-clear path is no longer argued-only — the underlying "never clears"
defect it used to describe was fixed in `0d85dbb` (2026-08-27) and is now
host-tested against the real function. KilnFW guards 1/2/3/4/5/6/7 are
**not** argued-only — see the corrected rows above. No claim in this
document is stronger than its weakest supporting sentence in the source
docs; where a source hedges, this table hedges identically.

---

## 5. Cross-check against `GUARD_TEST_MATRIX.md`

Reviewed section by section (§1–§10) against this file's claims above.

**Agreement:**
- The four-state reachability model (not reachable / reachable-not-
  commissioned / reachable-not-provokable-by-fixture / reachable-and-
  exercised) is adopted here without modification.
- S1/S13/S14's "deliberately configured off" framing is used verbatim — this
  file does not describe them as bugs.
- The `virtual_dut`/SimFW removal and its effect on evidence strength (every
  "Yes" now rests on source-reading, method 1, not a running cross-check) is
  carried through here as a downgrade on every guard that previously cited
  `virtual_dut`.

**Disagreements found — reported, not silently resolved:**

1. **S6a's status is described two different ways depending on which section
   of the matrix you read.** §6c's per-guard table calls it "**reachable in
   source; (b) not exercisable by any host fixture**". §6a's narrative
   re-derivation calls it "Reachable on real hardware now" (after the TC fit)
   but still "not provokable through `virtual_dut`". These are consistent
   readings once you separate *reachable in source* from *reachable on real
   hardware* from *provokable by the deleted host fixture* — but the matrix
   itself does not always keep the three straight in prose, only in its
   table columns. This safety case uses the strictest of the three
   ("bench hardware is the only way," per §6c) for S6a's row above.

2. **This safety case's own precondition statement is now stale.** The
   original stub said: "This cannot be written honestly until `SaftyFW`
   exists and its guards have been exercised on hardware." `SaftyFW` exists
   and is running on real silicon (ROADMAP.md), and several guards *have*
   been hardware-exercised (S5's fit, KilnFW guard 6, the E-stop polarity
   fix) — but the *majority* of guards' hardware trip rows in §3.4 of the
   matrix are still unexecuted ("no hardware was touched to write this...
   every row above is still unexecuted"). Writing this file now is
   deliberately a **partial** safety case: real, but with hardware evidence
   still thin in exactly the places §3.4 says it is thin. This is stated
   here rather than silently proceeding as if the precondition were fully
   met.

3. **No disagreement found** between `GUARD_TEST_MATRIX.md` and
   `SAFETY_MODEL.md` on the KilnFW-side claims (per-zone guards, the
   relay-authority gate) — the two documents describe non-overlapping layers
   and were consistent everywhere checked.

4. **`LINK_PROTOCOL.md`'s 30s firing-abort item** is marked `[x]` complete in
   that document's own checklist (host-tested, CI-pinned) but ROADMAP.md
   independently lists "time the link-staleness ceiling... with a stopwatch"
   as still blocked on hardware that has not been touched. Both are correct
   simultaneously — `[x]` there means the *code path exists and is
   host-pinned*, not that it has been observed on the bench — but a reader
   skimming only `LINK_PROTOCOL.md`'s checkbox could reasonably conclude more
   than that. Flagged here so this file does not repeat the same
   overstatement.

5. **Corrected 2026-09-04:** this file's own §4 previously classified KilnFW
   `thermal_guard` guards 1, 2, 4, 5, 7 as "argued + code-reviewed only, not
   yet live-tested" and read that as "not tested at all"; it also classified
   guard 3 as "argued only" and guard 9 as flatly "argued via code
   inspection". `firmware/KilnFW/App/test/test_thermal_guard.c` demonstrably
   host-tests guards 1, 2, 3, 4, 5, 6, 7 against the real `thermal_guard_tick()`
   function (override, arming and regression cases included, none of them
   inert in the tested configuration or driven by a stub); guard 9's
   trip/priority path is likewise host-tested (`test_safety_watchdog.c`), with
   only its separate fault-clear defect remaining argued-only. Both this
   file's §4 rows and `firmware/KilnFW/docs/SAFETY_MODEL.md`'s summary table
   (already corrected in `ecdad62`) now agree: host-tested, not
   hardware-verified, for guards 1–7; host-tested + argued for guard 9.
   Separately, `SAFETY_MODEL.md`'s claim that guard 9's fault-latch defect was
   "found on the bench 2026-08-25" is retracted — no commit or status-doc
   entry near that date records a genuine bench-provoked control-task stall;
   the defect was found by code inspection, corrected in `SAFETY_MODEL.md`
   alongside this pass.

6. **Corrected again 2026-09-04 (same day, later pass):** the above still
   treated guard 9's `SAFETY_FAULT_SRC_APP`-never-clears defect as open and
   argued-only. It is not — the fix landed in `0d85dbb` on 2026-08-27, two
   days *before* this file's original hazard-list item 9 was even written,
   and is host-tested (`App/test/test_profile_executor_prestart.c`, "the
   operator's halt deasserts `SAFETY_FAULT_SRC_APP`, closing the loop this
   defect left open"). Every prior correction pass re-litigated the "found
   on the bench" phrasing without re-checking whether the underlying defect
   still existed in code; it did not. See §3 item 9 and the §4 guard 9 row,
   both corrected in this same pass, and `SAFETY_MODEL.md`'s matching
   correction.

---

## Completion checklist

- [x] Hazard list written (§1, 10 hazards)
- [x] Each hazard mapped to a guard, a physical measure, or an accepted risk (§2)
- [x] Residual risks and non-protections stated explicitly (§3)
- [x] Evidence classified: argued / host-tested / hardware-verified (§4)
- [x] Reviewed against [`../firmware/SaftyFW/docs/GUARD_TEST_MATRIX.md`](../firmware/SaftyFW/docs/GUARD_TEST_MATRIX.md) (§5) —
      reviewed through §10 as it stood 2026-09-04; four disagreements recorded above
      (items 1, 2, 4 pre-existing, item 5 a self-correction made this pass), none
      requiring a code change, all requiring careful reading rather than a
      single number.

**What would most improve this document next:** a real bench session against
§3.4's still-unexecuted rows (S2–S6b, S7, S9–S12 hardware trips) and, above
all, a hardware jig for S9's welded-contactor case — it is the guard this
document's own evidence table is thinnest on, and the one the system's whole
trip-ineffective story depends on.

## Zone J7 safety thermocouple as a control sensor (ZONE_SENSOR_RELAY_FLEX_PLAN A1-A5)

A zone's `thermo_mask` is either ESP MAX31856 channels (bits 0..2) or exactly bit 3 =
`THERMO_MASK_SAFETY_TC`, the safety processor's own J7 thermocouple. Rules, enforced in every
validator and converter (`persist/zones_thermo_mask.h` is the single copy):

- J7 is never mixed with an ESP channel in one zone, and at most one zone may use it. Bit 3 does not
  widen `thermo_count`.
- The ESP reads J7 as virtual snapshot channel 3 (`thermo_channels_read`), valid only when the link is
  up, the peer speaks protocol >= 19, TEMP_VALID is set, NOT_INSTALLED and INJECTED are clear, the value
  is finite and `age_ms <= MAX31856_CONTROL_MAX_AGE_MS`. Anything else is a sensor fault for that zone,
  handled like a faulted channel.
- No per-zone calibration: `cal_offset_c` must be 0 on a J7 zone (POST, import and setters refuse), the
  reading passes through `zones_config_apply_cal` unchanged, and the zone's tc_type is the global
  `safety_tc_type`. Calibrate J7 on the safety processor.
- **J7 loss during a firing (owner 2026-12-20, j7ride; replaces the MED-1 "J7 zone has no ride-through" rule).** With a protocol >= 20 ESP the Mid zone may ride through a J7 loss like the other zones, on one hard condition: the Pico proves a forwarded thermocouple live. A forwarded zone is proven only while its true conversion counter (zone byte 13, DRDY-based) advanced within 3 s and, while heat is requested, its value changed within 60 s. The proven set decides ONLY whether a lost own thermocouple may be tolerated (K4 stays closed, no S5 trip at `blind_grace_s`, S5 warning kept; needs one proven zone and `s5_own_ok_in_run`); S1/S2/S8/SR-33 keep judging every WORKING zone at unchanged limits, proven or not, so an unproven hot zone still trips S1. No proven zone: 10 s no-zone grace, then S5. With a protocol >= 20 ESP the older "own thermocouple fault keeps firing while one zone works" case also needs one proven zone. A new start with J7 lost stays refused (the allowance `s5_own_ok_in_run` ends with the run); the inherited resume window (within 120 s after a Pico reboot that interrupted a firing, an enable with J7 faulted is accepted) is kept, and after such an enable the tolerance still needs a proven zone, otherwise S5 trips. An ESP reboot or any announce (Pico reboot, ESP boot, a lost-announce retry) starts a new proof generation; the latch is cleared when the first frame of the new generation arrives (the counter baseline always comes from a frame received after the announce), and during a J7-zone ride-through S5 then trips within one tick once the blind grace has passed (fail-safe, the same outcome as origin/dev); the ESP never resumes a firing across its own reboot (run_state.h: no auto-resume), so that fail-safe loses nothing. With an older ESP or Pico: MED-1 as before. **The proof depends on the DRDY provider, which the kiln ESP installs only when the expander is ready at boot (main_boot_early.c:687-693). Two rules keep a board without it exactly as before j7ride: (1) the ESP rides a J7 zone through only when the peer reports protocol >= 20 AND the thermocouple bus has the DRDY provider installed; otherwise a J7 zone dead faults at once, as on origin/dev. (2) The Pico's `proof_capable` is true only when the peer announced protocol >= 20 AND at least one zone's conversion counter has advanced since the current link session's announce (the latch is cleared on every announce / new ESP session, so capability is re-earned per ESP boot). While not capable every rule is the pre-20 rule (`guard_zones_work`, MED-1 refusal for a J7-sourced zone), identical to origin/dev: a J7 open where J7 is not a zone is tolerated indefinitely (AT-10), a J7-sourced zone trips S5 at 60 s. Once capable, a later stop of every counter means zero proven zones: the 10 s grace, then S5.** Residual risk: the Mid zone is then unwatched by any thermocouple of its own (its duty is the neighbour copy times the model ratio), and the 60 s window is not yet measured on a kiln: confirm it against the longest-identical-run diagnostic (a Pico accessor with no reply field yet, so it needs a debug probe) after the first real firing.
- Residual risk: control and the Pico's over-temperature check (S1/S2/S10) then share ONE sensor, so a
  fault in it is common-cause. The zones page says so next to the choice. The safety processor's own
  limits are unchanged and still independent of the ESP's decision to use J7 for control.

## S2 during a cool (S2-COOL)

The Pico's S2 trips when the hottest working thermocouple stays above `max_zone_setpoint_c + 75 C` for 120 s while there is heat evidence (a relay commanded within the 150 s correlation window, `CORRELATION_WINDOW_S_DEFAULT`; K4 energized). The setpoint the ESP sends is the live ramped target, which drops at once for a ramp-0 free cool and lags below a programmed cool when one zone trails the others by more than 75 C, so a normal cool read as an overshoot (C10RPL 1280 to 30: "S2 1267.9C > max setpoint 30.0C + 75.0C for 120s").

What the ESP sends now (`s2_cool_floor.c`, called from the context frame builder at 2 Hz; it changes only the setpoint in the frame to the Pico, never an executor, PID or ESP guard setpoint): for every active zone `max(normal setpoint, M - 5 C)`, capped at that zone's ceiling, where M is the largest of the per-zone trailing minima of the zones' readings since the floor armed (a J7 zone through the J7 value the ESP already reads). The floor arms when the live target is more than 37.5 C below the hottest reading. There is no further arm gate: when the kiln rises in a hold the floor arms at the crossing (target + 37.5) and the rise drop removes it again at about target + 47.5, which is below target + 75, so the Pico's S2 keeps its dev timing for a rise (hold +1 C/min: S2 trip at 77.0 min, same as dev). The floor is dropped, and arming blocked until the hottest reading is back within 37.5 C of the target or the run ends, when (a) the hottest reading is more than R = 10 C above M, or (b) any single zone with a valid reading is more than R above ITS OWN trailing minimum while above target + 37.5 C (a welded zone that is not the hottest). The floor also clears on re-convergence, when a heating segment starts (live target more than 2 C above its minimum), when the run is not RUNNING or PAUSED, and when the run elapsed time goes backwards (a stop and start inside one poll; a status without that signal cannot tell two runs apart). The minima are kept per zone and updated only on that zone's valid frames, so a 3 s thermocouple dropout of the hottest zone cannot make the returning reading look like a rise. A zone without a valid reading when the floor arms takes, at its first valid frame later, the lower of its value and the hottest reading at arming as its minimum, so a zone that rose while its thermocouple was out is judged when it returns (probe: hold 900, zone 1 creeping, zone 0 out 60-90 min while rising to 1000: S2 trip at 92.0 min, same as dev). The 5 C slack is a noise allowance below the trailing minimum, not J7 coverage. R = 6 was the smallest whole-degree value with zero S2 faults on the 48-row real-executor matrix (5 C: 1 fault; 4: 3; 3 and 2: 4), i.e. the simulation edge; R = 10 also gives zero and adds margin for a real kiln relay-pulse rebound.

Coverage during a cool that remains: a welded or runaway zone that rises more than 10 C above its trailing minimum is judged by the unchanged Pico S2 again, so the trip comes later than before by about `10/r - 37.5/(r + c)` min for the hottest zone (r = rise, c = cooling rate of the target, both C/min), only when r < 0.364 c; at r >= 0.364 c the floor never holds the setpoint above the dev one for long. Measured (2 Hz model, S2 trip minute, dev vs new): cool -2.5 with weld +3: 15.6 vs 15.6; +1: 23.4 vs 23.4; +0.5: 27.0 vs 34.6; +0.3: 28.8 vs 48.7; weld flat: 32.0 vs never; zone still cooling at -0.5: 39.5 vs never; cool -1.67 with weld +0.3: 40.1 vs 54.3. A welded zone that is not the hottest, in a free cool 1280 to 30 with the top thermocouple dead, trips 5 min after dev (62.0 vs 67.0), not never. ESP guard 3 (a zone commanded fully off whose temperature keeps rising) is the main welded-relay catch during a cool; guard 4, guard 8 and S1 are unchanged. S3 (stuck current) is not an independent backstop here: it needs a current sensor and no relay commanded in its window, so it is blind while other zones' relays still pulse.

What is lost: a welded zone that stays FLAT or keeps cooling slower than the target while the others cool away is no longer caught by S2 during that cool (the floor follows its reading). A zone rising less than 10 C in total during a cool is also not caught by S2. On a kiln without a current sensor S3 does not exist, so for such cases only ESP guard 3 and S1 remain. The Pico's S2 also counts inactive working zones and its own J7 when J7 is not a zone, which the ESP floor does not see: that can only produce a false S2 trip if such a sensor is the hottest and climbs more than 70 C over the floor during a cool. Residual false-trip case: a full-power ramp into a step-down of more than 75 C with a large tube tau, where the hottest reading rebounds by more than R after the target has fallen, drops the floor and the Pico's S2 acts as before this change.

## Thermocouple sheath-lag lead on S1/S2 (capped by temperature)

With `tc_sheath_tau_s` (param 0x010B) above 0, S1/S2 judge `raw + max(0, lead)`, where the lead is `tau_eff x slope` and
`tau_eff = min(60, setting, cap(T) x clamp(setting / 60, 1, 1.5))`. `cap(T)` is 60 s up to 600 C, 31 s at 900 C, 20 s at 1100 C, 15 s from 1250 C,
linear in between. For a setting up to 60 s this is exactly `min(setting, cap(T))`. From 60 to 90 s the hot lead scales linearly with the setting, and 90 s
and above all act as 90 s: 60 s to 600 C, 46.5 s at 900 C, 30 s at 1100 C, 22.5 s at 1250 C. The lead is never more than 1.5 x the curve and never more than 60 s.
Settings to enter: 0 for a bare or thin-sheathed thermocouple, 60 for a thermocouple in a protection tube, 90 for a heavy-walled tube; never a cold step time
measured through a tube (about 437-476 s for the owner tube), which would only act as 90. The ESP (KilnFW) and the
Pico (SaftyFW) compile the same `tc_lag_comp.c`; the ESP pins it with `test_tc_lag_comp.c` and the Pico with `test_thermo_task_faults.c`.

Invariant, on both processors: the guards judge `raw + max(0, lead)`, so the compensated trip is never later than the trip with no compensation at all.
The cap does not remove that. What it changes, compared with the old fixed lead, is the margin: near the ceiling the lead is shorter, so a welded-on kiln
trips S1 and guard 5 later by the reduced lead. Sim (all SSRs stuck on from a 1250 C hold, production `tc_lag_comp` stepped): no lead 1301.7 C true at the
trip (33 s after true 1300 C); capped lead, setting 60 s: 1300.9 C (18 s after, lead about 0.8 C at the trip); the old fixed 60 s lead: 1298.6 C (before
true 1300 C). A tube that lags more than the curve when hot (a heavy tube of 17 mm OD / 2.5 mm wall / 8 AWG, 93 / 43 / 28 / 21 s at 600 / 900 / 1100 / 1250 C) gets closer to the
uncompensated trip at setting 60 s; raising the setting to 90 s (rule above) recovers part of it (heavy tube, setting 90: trips earlier and at a lower true
temperature than setting 60; both rows are in `test_tc_lag_sim.c` and `test_thermo_task_faults.c`).

This is a trade-off accepted by the coordinator on 2026-12-20, pending owner confirmation. The raw reading is still checked against the same ceiling.

Mixed pair during an update: a new ESP with an old Pico means the Pico keeps the old fixed lead, so the old nuisance S1 trips near the ceiling can persist
until the Pico is updated. That is the safe direction (earlier trip), and the update flow updates both sides.

## Guard 3 (welded relay, heat off) after the 2026-12-19 false positive

First all-zones autotune on the large tubed-TC kiln: guard 3 faulted a healthy run 160 s after heat-off ("temperature rose 4.2C, 1.41C/min"). Heat already delivered keeps arriving at a tubed thermocouple for minutes (first responses 137/141/227 s) and neighbour zones were still heating. Guard 3 now judges two things on two different delays (`thermal_guard.c`, `profile_executor.c`):

- **Absolute margin** (`RUNAWAY_MARGIN_C`, 20 C above the reading when heat went off): judged from the configured `off_settle_s` (default 120 s) exactly as before. A fast weld is never made to wait for a slow zone's lag. This path is unchanged.
- **Rate path** (rise rate above 1 C/min): its settle is `off_settle_s + (long - off_settle_s) x w`, where long = min(900 s, max(`off_settle_s`, 300 s, 2 x the zone's response time)) and w = clamp((900 C - T) / 300 C, 0, 1), T being the zone's measured temperature at the start of the heat-off window (`GUARD3_SETTLE_BASE_ABOVE_C` 900, `GUARD3_SETTLE_FULL_BELOW_C` 600). So the full long settle applies at or below 600 C, the configured `off_settle_s` (the pre-change behaviour) at or above 900 C, linear between: the tube lag and the coast that caused the false trip only exist cold (about 437 s at 50 C, 66 s at 600 C, 31 s at 900 C). The settle is latched at the start of each heat-off window, temperature included (a response time that lands mid-window takes effect at the next window). The response time is the larger of this run's measured first response (autotune) and the identified dead time. After the settle two complete 60 s windows are needed; it trips only if the later rate is above the threshold and not decaying (the later window is at least 0.8 x the earlier). Rise and rate use the measured reading only (no sheath-lead term). `off_settle_s` is therefore the margin delay and only a floor for the rate path.
- **Neighbour heat:** with the other guarded zones driven (mean duty >= 0.3; on/off and monitor-only zones are not counted) the rate must also exceed half the zone's own full-power rise rate at its current temperature, 60 x max(K - (T - Tamb), 0.05 K) / tau. With NO model the rate path is off while the neighbours are driven: only the margin and the CT can then trip.
- **CT evidence** (calibrated CT, `ct_installed` set, the zone has an unshared ct_mask, topology not summed, link data no older than 3 s). The current path: after the zone has been fully off for max(3 x CT decay, 30 s) (decay taken as 10 s, owner-observed; the Pico peak envelope is about 1 s plus a 0.5 s filter and a 0.5 s push, about 5 s by the numbers) the zone trips if the current stays at or above max(`i_present_a`, 1.5 A) for a further 60 s. The threshold deliberately does not use the stored normal_current_a (stale after an element swap). A stale link tick neither counts nor resets the 60 s sustain; a stale stretch over 10 s resets it. The CT may also stand the rate path down, but only after it has proved itself: during THIS run the zone's CT must have read at or above the threshold while that zone's relay was on (latched per zone, cleared at run start), and the threshold must not be above that observed on-current. The latch expires: once the zone's relay has been on for 30 s in total (accumulated across time-proportioned pulses, because production windows are 60 s with a 10 s minimum on-time, so low-duty pulses are shorter than 30 s) with fresh link data and the current below the threshold, the latch is cleared and the rate path is no longer vetoed; it re-latches when on-current is seen again. Current at or above the threshold while on resets the accumulation; stale-link and relay-off ticks neither count nor reset it. A CT that fails mid-run (sense wire breaks, Pico current frozen at 0 on a fresh link) therefore stops vetoing within 30 s of relay-on time. A broken CT wire, a CT on the wrong conductor, or an `i_present_a` above the real element current therefore cannot silently turn the rate path off; the CT can still trip, but cannot veto.

- **Margin CT veto (G3MARGIN, 2026-12-20).** Owner rule: "It has CT sensors, it should have known it didn't weld." The 20 C absolute margin gets the same veto the rate path has: when `ct_evidence && ct_veto` (the zone's CT is calibrated, unshared, fresh, and showed on-current with the relay on this run) and the current now reads below the weld threshold, the margin is the configured margin plus `THERMAL_GUARD_MARGIN_CT_EXTRA_C` (40 C; 60 C at the default; additive because the tube catch-up does not scale with the user margin, and a disabled margin stays disabled), `thermal_guard.c`. A rise above 20 C is then heat still arriving (a tubed reading, a coast), not a weld verdict. The current path above is unchanged and is the weld detector for these zones (same times as before: row A 505 s / 230 s / 199 s at 13 / 300 / 600 C). **Behaviour on CT loss (M1):** once widened the margin stays widened through a stale CT for no longer than `GUARD3_CT_STALE_RESET_S` (10 s, the same reset the current path uses) and through current at or above the threshold until that current has been sustained 10 s (`ct_weld_s`), so one stale tick or one spike does not drop it back to 20 C; a CT lost for longer, a CT sustained at the threshold, a CT not yet proven live this run, and a zone without a CT keep exactly the configured margin (host tests: tick-exact). In the all-zones relay phase the margin already follows the relay band (`max(configured, band + 2 h)`, plus the 40 C while widened; `rl_g3_used` reports the margin in force) and the verification window is the weld judge, with the current path. **What the veto trusts: a current sensor that was seen working this run.** It cannot tell a sensor that later reads 0 A while the element conducts; the extra-40-C backstop is the bound for that (a weld with the CT stuck at zero is caught at 60 C of rise at the default margin, `docs/sim/TUBE_LAG_STUDY.md` section 11, not at 20 C). The veto never touches guards 1, 2, 4, 5, 7, 8 or the Pico (a frozen reading is caught at the same tick). The autotune relay phases and the single-zone engine use the same `thermal_guard_tick` through `guard3_ct_apply()`, so they get the veto too. Zones without a per-zone CT: unchanged, see the ROADMAP row (tubed kilns without CT).

  **Autotune relay drive (atrelayct, 2026-12-20).** The all-zones relay phase (`az_rl_guard_zone`) and the single-zone autotune engine (`autotune_engine_tick_locked_impl`) switch their own relays outside the executor tick; they now get the executor's CT evidence rules: one implementation, `guard3_ct_apply()` in `profile_executor.c` (probe, latch, expiry, drift advice, the five `ct_*` guard input fields), called by the executor fill and by `profile_executor_at_g3_evidence()`; the constants, wait, sustain and stale rules above are not copied. What the engines pass in is the relay state the PREVIOUS tick wrote (the all-zones phase: the zone's heater state before this tick's write; the single-zone engine: the state `autotune_apply_relay()` actually wrote last tick, which differs from the heater decision while an authority block holds the relay open), the same meaning as the executor's `relay_commanded_on`; the relay phase counts time in ticks of 1.0 s. The engine reads one safety-link snapshot per tick through `profile_executor_at_g3_refresh()` into its own snapshot (`s_g3_at`, engine task only, never the executor's). Where each path is armed: all-zones relay phase, a zone whose duty is above 0 but whose window renders fully off (`relay_held_off`), and the verification window (every relay commanded off); a CT reading current there trips after the 30 s wait and 60 s sustain, the same time as in a profile run (host test: same tick on both paths; 10 stale ticks only delay it by 10 s; 160 s off stretches with the CT's 10 s fall never trip, the same stretches with the CT stuck on do). Single-zone engine: guard 3 (and so the CT path) is armed only at commanded duty 0, that is the settling and cool-down states and held-off windows; the relay METHOD's low branch, which renders fully off for part of each cycle at a nonzero duty, does not arm it there (follow-up row in ROADMAP.md). At a partly-on low level neither guard 3 path (temperature or CT) is armed: a window with any on-time is heating by the guard's definition. A weld there is covered by the relay band limit, which opens the verification window (every relay commanded off), where the CT trips after 90 s, and by the kiln limit. Hand-over of the per-run state at the executor-to-relay phase change (`profile_executor_at_g3_phase_begin(mask, carry)`): the latch `g3_on_a`, the accumulation `g3_noi_s` and the drift window carry unchanged, because it is one autotune session on the same CTs: a CT that showed on-current during the bring-up is still plausible, and relay-on time already counted without current keeps counting towards the 30 s expiry. Limit of carrying: the latch only expires on relay-on time with a fresh link and no current, so a latch carried from bring-up does not expire in a relay phase whose high level renders fully off (no relay-on time to count); there the margin path and the verification window remain. Only the on-stretch settle clock restarts (the relay is switched at the hand-over; the 2 s skip applies again). A fresh single-zone engine session clears that zone's latch, accumulation and drift state, as a run start clears the zones of that run (and only those: a profile start on another zone leaves an engine session's state alone). Writers: the executor task and the autotune engine task both write per-zone CT state, for different zones (a single-zone autotune beside another zone's profile run is reachable); the drift mask is updated bit-atomically and no lock is taken across the two. The drift notice shares the executor's per-zone state, so a notice raised in bring-up or in the relay phase is the same notice in the status snapshot, held and cleared by the same rule (a stale stored normal, 13 A real against 7.6 A stored, raises it in the relay phase after 60 s of qualifying on-time).

**What got slower.** Detection delay (no CT, sim_tube_study owner-kiln preset, tube TC, production guard; delay s from the weld to the trip, true field temperature C at the trip, and the path that made the detection). Old = before this change (coordinator's numbers). "Model" rows are a kiln with an accepted autotune result (response time and full-power rate known); "wizard" rows have neither. Columns: tube tau 0, tube tau 60 (the configured tc_sheath_tau_s 60 with the capped lead of the sheath-lag section), and tau(T) = the capped-60, engine-on-raw configuration of the study. Exact invocations (sim_tube_study, part g3; the wizard and model rows are k = 0 and k = 1 of the same run; the production mapping is the default, KILN_TUBE_G3K unset): tau 0 and tau 60 columns, no CT: `KILN_TUBE_PART=g3 KILN_TUBE_CFG=1,2`; tau(T) column, no CT: `KILN_TUBE_PART=g3 KILN_TUBE_CFG=3 KILN_TUBE_AT_RAW=1 KILN_TUBE_SCHED_CAP=60`; the with-CT column is the same two invocations with `KILN_TUBE_CT=1` added. Run 2026-12-20 on this tree after the rebase onto the sheath-lag cap (before the cap the tau 60 column read 401 / 206 / 764 s and a model 626 s).

| weld at | old, no CT | new, no CT, wizard: tau 0 / tau 60 / tau(T) | new, no CT, model: tau 0 / tau 60 / tau(T) | with CT: tau 0 / tau 60 / tau(T) |
|---|---|---|---|---|
| 13 C | 467 s, 115 C | 467 s, 115 C / 398 s, 104 C / 398 s, 104 C (margin) | same (margin) | 410 s, 106 C / 321 s, 92 C / 321 s, 92 C (current) |
| 600 C | 257 s, 643 C | 257 s, 643 C / 206 s, 637 C / 205 s, 637 C (margin) | same (margin) | 218 s, 639 C / 175 s, 633 C / 174 s, 633 C (current) |
| 1250 C | 473 s, 1281 C | 686 s, 1292 C / 815 s, 1299 C / 815 s, 1299 C (margin) | 553 s, 1285 C / 671 s, 1292 C / 671 s, 1292 C (rate) | 402 s, 1277 C / 405 s, 1278 C / 408 s, 1278 C (current) |

The 1250 C weld is the one real slowdown, because the rate path is the only fast detector there. Because the rate-path settle falls to the configured 120 s at or above 900 C, a kiln with a model is caught by the rate path at 553 to 671 s (1285 to 1292 C, 8 to 15 C below the 1300 C guard-5 limit; old 473 s, 1281 C). A wizard-only kiln has no full-power rate, and with the neighbours driven the rate path is off, so its 1250 C weld is caught by the 20 C margin at 686 to 815 s (1292 to 1299 C, 1 to 8 C below guard 5). With a CT the weld is caught 22 to 23 C below the guard-5 limit. Stuck-on at peak with every zone welded is caught by guard 5 at 1301 to 1302 C in every configuration.

**Single-zone relay autotune, CT evidence in the low half-cycles (szct, 2026-12-20).** The relay method's low branch is commanded 0.15 but the heater renders it fully OFF (0.15 of 60 s is 9 s, under the 10 s minimum on-time), so for 144 to 474 s per half-cycle the relay is physically off while `commanded_duty` stays positive and guard 3 (and its CT path) never opened. The engine now sets `thermal_guard_input_t.relay_written_off` on every tick where the relay was WRITTEN off (`!s_at.relay_written_on`, the previous tick's write, never the commanded duty; relay method only). In `thermal_guard_tick` that flag opens ONLY the CT path, through the same `guard3_ct_step` with the same constants (30 s wait, 60 s sustain, 1.5 A threshold): no baseline, margin or rate is armed, because a kiln coasts upward after its heat is cut (the reason the low branch is nonzero at all). Any written-on tick restarts the wait; a heat-off window or an on/off zone clears the stretch. A CT weld verdict is the existing RUNAWAY trip ("relay is off but element current is flowing (X A) -- possible welded relay") through `autotune_escalate_and_abort`, so the run ends ABORTED with that text and the global fault route, as in the executor. With no per-zone CT (`ct_evidence` false) nothing counts and nothing trips: behaviour is identical to before (guard 4 stays the catch). Measured in `sim_autotune_szct` (single-zone relay, setpoint 800 C, weld injected at the start of a low half-cycle, 10 A weld current, CT falling to the threshold in 10 s):

| preset | before (guard 4 drift, same with or without CT) | after, CT present (CT path) |
|---|---|---|
| small | 620 s, +587 C | 91 s, +104 C |
| small + tube | 617 s, +596 C | 91 s, +118 C |
| medium | 758 s, +122 C | 91 s, +12 C |
| medium + tube | 768 s, +123 C | 94 s, +12 C |
| large | 1022 s, +49 C | 93 s, +4 C |

| owner-kiln scale (cold 6.4 C/min, first response 201 s, tubed, h 1.0, setpoint 500 C) | 942 s, +57 C | 91 s, +7 C |

The weld threshold is absolute (`max(committed i_present_a, 1.5 A)`), never a ratio of the stored normal current: tested with a stored 7.6 A against a real 13 A and a stored value 40 percent too high (healthy run no trip, same tuning result, weld caught at about 90 s). Not covered: a 227 s first response (x0.5 power, 3.5 C/min, tried at relay h 1.0) cannot be run through the single-zone relay at all, because guard 1/2's 4 C swing floor stops a healthy run at 1.5 C swing, with or without CT (pre-existing, not changed here).

Honest note: a small kiln still rises about 100 C in the 90 s (it is the 30 s wait plus 60 s sustain, unchanged); that is the same CT time as everywhere else. Healthy relays with a CT falling in 10 s, 20 s and with 0.4 A and 1.0 A noise never trip and give the same stored gains as the undisturbed run; a 30 s fall also does not trip in the sim (see KNOWN_ISSUES if a slower sensor appears). The all-zones relay phase already opens the whole guard 3 for a zone whose window renders OFF (`relay_held_off`), so it never had this gap. Residual: the low branch renders fully off only while (0.5 - d) x window is under the 10 s minimum on-time; otherwise it pulses with an off-stretch of (0.5 + d) x window, and the CT verdict needs about 92 s. At d = 0.35 the uncovered range is about 66.7 s <= window < about 108 s (60 s and 120 s windows are covered); at a 60 s window any relay_d below 1/3 is uncovered (ROADMAP).

**Ride-through zones (g3gate, 2026-12-20).** `ridethru_guards_run()` skips every guard for a zone in thermocouple ride-through, which also skipped the CT path although the zone's relay still switches and its current evidence is valid. `thermal_guard_ct_tick()` (via `ridethru_ct_guard_tick()` in the executor tick's else-branch) now runs guard 3's CT path alone for such a zone: relay commanded off, a 30 s wait, then current at or above the weld threshold for 60 s sustained (a trip at about 90 s), same stale-data rules as the full tick; no temperature path runs for it. A zone enters ride-through through guard 6's SENSOR_INVALID trip, which leaves `is_tripped` set, so the tick runs through that one latched reason (and no other); it was chosen over resetting the guard state on entry because the latch is what the history record and the status code show for the zone and what recovery clears (`thermal_guard_reset` on the 30 s of valid readings), so no displayed reason and no recovery behaviour change. A CT trip replaces the reason with RUNAWAY (welded relay), which `escalate_guard_trip` treats as a global trip: the whole run faults, every relay goes off. That is intended: current flowing with the relay commanded off is a hardware fault whatever the thermocouple does. Host-tested: the ride-through entry runs through the real path (guard 6 trip, then `escalate_guard_trip`); the CT tick and the escalation of its trip are then driven directly by the test. Known gap: a ride-through zone that is never fully off is not judged by the current path, because each off-stretch is shorter than the 30 s wait plus 60 s sustain (ROADMAP follow-up).

**Blind-zone hazard, no ride-through time cap (rtlimit overruled by owner 2026-12-22; study `docs/sim/RTFALL_STUDY.md`).** A zone in thermocouple ride-through fires open loop on the nearest working zone's duty times a model ratio (0.5..1.5) and nothing measures it, so its error grows with time (a permanent loss over-fired the blind zone by up to +108 C over the plan peak and +7.5 cone, section 8 "as built" row of the study). The 900 s summed limit of 2026-12-21 was removed by owner decision: "no cap, if there is another thermocouple that is working then use that". What still protects the kiln: the working zones keep every guard, the Pico watches every working thermocouple, a reading at or above the zone's max temperature escalates MAX_TEMP (also for a ride-through zone whose reading is back), all thermocouples dead stops the firing, and guard 3 CT checks run on the ride-through zone. The weak-zone rule's lead cap and equal-miss end keep running on the working zones while a zone rides through (rtclosed, 2026-12-22; the ride-through zone is masked out of the cone set; with fewer than two working zones the rule stays off), so with three zones and one dead a ride-through no longer lets the live zones over-fire (measured on a 3-zone matrix). With a 2-zone kiln and one dead zone, or 3 zones with two dead, fewer than two zones work and the rule stays off: the old residual remains there (the weak zone's lead can grow), unmeasured because the matrix is 3-zone. Accepted residual: the blind-zone drift above, bounded only by those. A thermocouple that reads steadily wrong but plausible is detected by no guard (guard 8 included); witness cones are the only check for that.

**Ride-through forced CT window (rtct, 2026-12-20).** The earlier "known gap" was wider than first written: guard 3's CT path arms only on `commanded_duty <= 0 || relay_held_off`, and `relay_held_off` is true only when duty*window is under the minimum on-time (default 60 s window, 10 s floor: duty < 0.167). At every duty from there up the CT path never ran for a ride-through zone, however long its natural off-stretch (longest off per default window at duty 0.3/0.5/0.7/0.8/0.9/0.95/1.0: 42/30/18/12/6/3/0 s; the 90 s the rule needs would not fit at any of them). The same arming limit applies to an ordinary zone's CT path (own ROADMAP row); only a forced off stretch fixes it, done here for ride-through zones. `ridethru_window.c` (state `zone_runtime_t.rt_win`, PSRAM; one executor call, `ridethru_window_apply()`) holds a ride-through zone's relay off for one stretch of WAIT + SUSTAIN + 5 s (95 s, from the guard 3 constants) with `relay_held_off` presented, so the unchanged CT rule runs; no new rule or threshold. During the hold the heater state is rewound with `heater_output_note_denied()` (as the load cap does), so no phantom on-pulse reaches the min-on hold, the cycle count, or the CT plausibility latch, and the status shows `relay_denied_reason` 5 (CT_CHECK). It stays inside the load-cap count (that count is taken before the per-zone loop; moving it is not a one-line change).
Rules. Only while RUNNING, with valid per-zone current evidence (no per-zone CT: no window, nothing changes). A window may OPEN only when the copied duty is inside the band [min_on/window, min(0.95, 1 - min_off/window - 0.01)) of the zone's OWN heater timing (default timing: 0.167 to 0.95). An open window runs to its verdict or the healthy early end whatever the duty does; the interval timer keeps counting outside the band; the debt is kept; state is zeroed only on ride-through entry or exit, a trip, or the run's end (a pause ends an open window without a verdict and keeps the debt). Spacing: after any window the next cannot open before N = clamp(4 d W / (1 - d), 5 min, 30 min) (d at opening). The first window opens at the first natural off once the duty is in the band. A healthy relay ends the window on two consecutive fresh CT samples below the threshold, whatever the elapsed time (a welded relay never reads below it, so a below-threshold reading proves the relay opened; a stale tick is no sample and breaks the run; guard 3's own wait and sustain, and so the weld verdict, are unchanged). Mean healthy window in the sim: 13 to 18 s at CT decay 10 s, 27 to 34 s at 20 s (95 s at most). A single stale CT tick does not end it (same 10 s tolerance as guard 3), and stale seconds do not count down the window's remaining time either (guard3_ct_step accumulates nothing on them); the 10 s bound on a continuous stale run still ends the window. The on-seconds removed are a debt, repaid at once: while it is owed the rendered duty is raised by as much as the headroom allows (render at most 1.0) but by no more than the debt needs in one PWM window (the heater fixes a window's on-time when the window starts), and a raise that would still render under the minimum on-time waits until the debt is a whole minimum pulse. Repayment is counted on the heater's decision (after the load cap, before any authority block) against a shadow heater that renders the plain copied duty in the same PWM phase, tick by tick: `owed -= (heater on - shadow on) * dt`. Comparing against the average duty instead would add the window-end phase error to the debt every window (measured +89 / +325 / +657 s of extra on-time over 10 h at CT decay 10 / 15 / 20 s and the 1.5 A threshold floor). Only held ticks count as removed. Ticks on which the load cap denied this zone's relay (deferred_on_ms owns that time) or heat is blocked (K4 open, authority) move no debt, count no on-time as removed and give no CT sample; an authority block during repayment is therefore not repaid. The debt is carried across windows and out of the band: it is never dropped, and the cumulative on-time never exceeds plain rendering by more than one minimum pulse (12 s in the test), on every pattern including the random one near saturation (tested on duty flipping across the band top, a 0.9 to 1.0 ramp followed by a 0.6 hold, and constant duties). A verdict is the existing RUNAWAY trip. The window applies to every entry into ride-through (hard fault; the tcdrop fast-fall entry too), keyed on `rt_active`.
Accepted limits. Timings with no natural off at the copied duty get no window: duty at or above the band top (0.95 by default; with min_off 10 s and a 60 s window the top is 0.823) and, by the same rule, any zone whose configured window/min-on/min-off leave no band. In those cases a weld on a blind zone is judged only by the Pico's own limits; the closed-loop firing below shows this is hours, not minutes, when the copied duty sits near full power through the ramp.
Before/after, weld on a ride-through zone (sim, medium/large presets, 600/1000/1250 C): d 0.30/0.50/0.70/0.80/0.90 first-window detection after 108/120/132/138/144 s (before: never at any duty >= 0.167; d 0.10 and 0.15: 90 s, unchanged). Worst case, weld right after a window closed (1000 and 1250 C alike): detection after 366/445/964/1624/1864 s with the welded zone 38/32/33/33/17 C (medium) or 29/24/23/21/11 C (large) above its healthy twin at that moment. Honest latency: N + one PWM window (waiting for a natural off) + about 90 s, not N + 95 s. Closed-loop neighbours (PID, cone 6 firing, fault at 0.75 x peak): detection 4286 s after the fault on the medium preset and 11482 s on the large one, because the copied duty (0.94 and 0.91 then) sat above the band top for most of the ramp; the extra rise at detection was +1.6 C and 0 C (near full power the weld adds almost nothing). d >= 0.95 and 1.0: no window (blind); when the duty falls to 0.6 the weld is caught within one window. Healthy relay, CT decay 10/20/35 s, 0.4/1.0 A noise, 3 h: zero trips. Heat cost: the on-time over 4 h of duty flipping across the band edge stays within 1 % of plain rendering. Cone effect with a ride-through zone in a closed-loop cone 6 / cone 10 firing, windows on minus windows off (same relay rendering), final design (shadow-relay accounting, two-sample end, carried debt repaid at once). Every number below is measured at the production weld threshold floor of 1.5 A (the simulations and the host tests all use 1.5 A; earlier text in this history quoted 3 A runs): CT decay 10 s (the owner's sensors): every zone within 0.06 cone: large -0.009 / 0.000, medium +0.017 and +0.020 (cone 6), -0.003 and +0.013 (cone 10), owner-kiln scale (the stock owner preset with 3x the capacity, about 6 to 7 C/min at full power) +0.003 (cone 6) and +0.058 (cone 10, peak +3.5 C); other zones within 0.006. The one cell above the 0.05 over-fire limit is owner scale cone 10 on the ride-through zone (+0.058 cone, +3.5 C peak): (0.058 was accepted by the coordinator on 2026-12-20: the owner tolerance is 0.35 cone and ride-through is a degraded mode; sim_tc_ridethrough gates every ride-zone cell at 10 s decay to within -0.20 and +0.07 cone) the zone runs slightly HOT, by the repayment landing on the ramp; it is reported, not tuned. Mean healthy window 20 to 26 s (the 1.5 A threshold lengthens it); owed at the end of the firing 0 to 16 s. CT decay 20 s: medium +0.067 and +0.032 (cone 6), -0.028 and -0.041 (cone 10), large -0.027, owner scale +0.006 and +0.069 (peak +3.7 C); mean healthy window 41 to 48 s; owed at the end up to 36 s. Why no window at or above the band top: a weld while the copied duty sits at or above it adds almost no heat until the duty drops (the closed-loop rows: +1.6 C medium, 0 C large at detection), so forcing an off stretch there would cost heat and buy nothing. Owner-kiln scale row, weld: first-window detection 108-144 s at d 0.3-0.9; worst case 366/445/964/1624/1864 s with +40/+30/+27/+26/+17 C over the healthy twin; closed-loop weld detected 142 s after the fault (the upper-zone cone row is uninformative: the plant model is 3.3 cone off in both arms). The window, its verdict and the payback never read the stored normal current (the threshold is the absolute max(committed present current, 1.5 A)): tests with a real 13 A element against a stored 7.6 A and against a stored value 40 % too high give zero healthy trips over 3 h and a caught weld, with zero reads of the stored value. Open item. The Pico's own over-temperature limits remain the backstop.

**Model-free neighbour gate: considered 2026-12-20, not built.** The idea was to keep the rate path for a no-model zone at least as hot as every driven neighbour less 5 C. It is unsound: a neighbour's true temperature leads its tubed reading (about 18 C cold at 2.5 C/min), calibration offsets act as extra allowance, a hotter neighbour that just turned off is ignored, and a zone carried by its neighbours on a ramp would get the rate path at settle + 120 s instead of only the 20 C margin. A relative-rate (divergence) test is the only sound form and is not worth its false-trip risk for the no-CT, no-model case, which the 20 C margin, guard 5 and the Pico cover.

**Tubed kilns without per-zone current sensors (g3noct, 2026-12-20).** A fast tubed kiln without current sensors can false-trip guard 3 after heat-off below about 600 C (the tube keeps the reading rising past the 20 C margin); fitting per-zone current sensors removes it (G3MARGIN). No change was made: the candidates cured only part of it and delayed welded-relay detection (`docs/sim/TUBE_LAG_STUDY.md` section 12).

**Wizard-only kilns (no model, no autotune response time).** The response time is unknown (the cold rate settle is the 300 s floor) and with neighbours driven the rate path is off: only the margin (20 C from the configured off_settle_s), guard 5 or the CT can trip. The cold and 600 C welds above are identical to the model rows (the margin made every detection). A weld on a zone whose neighbours are driven at mean duty >= 0.3 and whose rise stays under the margin is not caught by guard 3.

**Non-zero duty (what guard 3 does NOT cover).** Guard 3 is armed only while the zone is commanded fully off for a whole window (duty 0, or a positive duty below the minimum on-time that renders as OFF for the whole window). Whenever the duty is at or above the minimum on-time fraction guard 3 is disarmed, so a relay welded on a zone that never goes fully off is not a guard 3 case. It is covered by guard 4 (drift above the setpoint, 25 C for 600 s), guard 8 (cross-zone), guard 5 (max temp) and the Pico S1/S2, and, when all zones are commanded off, by Pico S3 (stuck-on current, 20 s). A welded zone at duty 0.95 usually gets its duty lowered by the PID as it overshoots; once the zone is commanded fully off the CT path catches the weld (host-tested: weld at 0.95, duty to 0, trip). There is no duty-versus-current consistency check.

Pico S3 is kiln-wide: it compares total current against the zones commanded, so it cannot see one welded zone while other zones are legitimately commanded on. The per-zone ESP CT path closes that gap (it needs a calibrated, unshared per-zone CT; on a summed-CT topology guard 3 falls back to the temperature path).

**Guard 4 and a cool faster than the kiln can cool (g4cool, 2026-12-20).** Rule: a zone ABOVE the drift band is not a guard 4 fault while, for the whole drift window (600 s), (a) its heat is off on every tick, (b) its raw (not lead-compensated) reading is lower at the end of the window than at its start by at least the required fall, where (c) the required fall is `max(0.5 C, 0.25 x (T - Tamb) / tau x window)`, fixed when the window starts. "Heat off" is guard 3's notion: commanded duty 0, or the relay rendered OFF for the whole window (`relay_held_off`: a duty below the minimum on-time). Only a tick on which the relay is really commanded on voids the window; the drift clock keeps running then, exactly as before. When all hold, the drift clock restarts and the window repeats; the moment one fails the normal timing applies: a zone above the band, off and flat for a full drift period trips with "heat off but temperature is not falling", one falling too slowly with "heat off but temperature fell only X C in 600 s (needs Y C)". A zone above the band with the relay really on, the cold side, and every other guard are unchanged. `thermal_guard_restart_windows` (pause/resume) clears the window, so the first window after a resume measures its own fall. The passed windows are counted in the guard state (`cool_exempt_windows`, `cool_exempt_now`), a non-latching diagnostic.

Which tau: `thermal_guard_natural_cool_rate(T, Tamb, tau)` = 60 x (T - Tamb) / tau, filled by every producer of the guard input. A zone with a usable model passes its tau; no model (no model at all, an executor autotune run, a tau that is non-finite or under 60 s) uses the slowest assumed kiln time constant `THERMAL_GUARD_TAU_MAX_S` = 43200 s, so the requirement then grows with temperature (4.3 C per window at 1250 C) instead of a flat 0.5 C. Details: `ff_k_dc` only gates the presence of the model; there is no separate feed-forward switch (`ff_enabled` means a validated model is present, and it is false during an executor autotune run, so the no-model rule applies there); for a loss-model zone `zone_refresh_ff_model_at` replaces `ff_tau_s` with the tau at the setpoint, which during a cool is the tau of a lower temperature than the zone's, a larger tau, so a looser requirement than the zone's own. The single-zone autotune engine and the all-zones relay phase carry no model and pass the no-model rate with a 20 C ambient. The ambient is the executor's `s_exec.ambient_c`.

Why this is safe, and what it does NOT catch. A zone that is off and falling cannot be made safer by opening the safety relay: the heat is already off. A welded relay adds heat. A full weld shows as a rise (guard 3: margin, rate or the CT path) and is caught as before (sim_tube_study Part 2b2: guard 3 at 225 s / 1272 C from a 1250 C cool, 108 s / 634 C from 600 C, bare; the rule changes none of it). A PARTIAL weld (fraction w of full power) lets the zone keep falling, at (T - Tamb - K w) / tau, which is at or above a quarter of natural cooling until T - Tamb has dropped to about (4/3) K w, so guard 4 does not see it until then. Measured with the real `thermal_guard_tick` on a first-order plant (K 2200 C, tau 14600 s, heat off, setpoint falling 500 C/h from 1250 C to 100 C, sim_tube_study Part 2b3), time to the guard 4 trip and the true temperature then:

| weld fraction w | exact model | model tau x3 | no model (tau 43200 s) |
|---|---|---|---|
| 0.5 | 0.22 h, 1243 C | 1.22 h, 1216 C | 1.05 h, 1220 C |
| 0.3 | 3.90 h, 898 C | 9.23 h, 738 C | 9.23 h, 738 C |
| 0.1 | 10.76 h, 311 C | 15.93 h, 260 C | 15.93 h, 260 C |

(The previous flat 0.5 C floor without a model took 9.2 / 14.6 / 17.6 h for w 0.5 / 0.3 / 0.1. A weld of w 0.1 keeps the zone above 240 C for ever, so guard 4 is the last, slow net there.) What bounds the rest: the zone is falling the whole time, never rising or flat (a rising or flat zone is guard 3 or the 0.5 C floor); the heat-enable is released at the end of the run; Pico S3 (stuck-on current with all zones commanded off) catches a partial weld of any size once the schedule commands every zone off, measured in the full 3-zone sim at 168-172 s (cool from 600 C) and 614-633 s (cool from 1250 C) for w 0.5 and w 0.2 with no CT; guard 8 (cross-zone) sees a zone that stays far above its neighbours; and guard 3's CT path, on a kiln with a calibrated per-zone current sensor, trips on current flowing while the zone is commanded off regardless of temperature: measured (the production CT path in the sim, 3 A presence floor, 14 A zone current) a half-power weld is caught by guard 3 at 89 s (cool from 1250 C and 600 C, bare and tube tau 60), a full weld at 77-89 s; a w 0.2 weld (2.8 A) is under the 3 A floor so the CT path does not see it and Pico S3 does (172 s / 629 s).

Zero guard 3 false trips in the bring-up (autotune), the low-temperature schedule and the cone firings (06, 04, 6, 10) for tube tau 0, tau 60 and tau(T), with the production response-time and full-power-rate mapping (checked by the default, no-env sim_tube_study run: 123 harness checks, 0 failed, byte-identical output on two runs; the firing parts run with the production mapping on by default). The part g3 runs above show no guard 1 bring-up trips for tau 0, tau 60 or tau(T).

**Guard 4 at the tail of a cool-down (coolend, 2026-12-20; review fixes 2026-12-21).** The g4cool rule above is unchanged wherever the model term (0.25 x natural fall over the window, from the stored model tau or the 43200 s no-model default) is 0.5 C or more: `need = max(0.5 C, model term)`. Below that point (`thermal_guard_g4_tail`: model term under 0.5 C, i.e. T - Tamb under tau/300) the model says the kiln cannot reliably fall a measurable amount in 600 s, so the heat-off above-band requirement becomes "not rising". **Bound on the switch point**: `thermal_guard_natural_cool_rate_tail` clamps a stored tau to the no-model default (43200 s) for the switch-point decision ONLY (which rule judges), so a stored model can only LOWER the switch point below ambient + 144 C (164 C at ambient 20 C), never raise it; `need` in the fall rule is computed from the UNCLAMPED stored tau as before this package (review M1: clamping `need` as well tripped 9 of 85 model-fed cool-downs on size_12h_3z at 0.5 C p-p noise), and the fall rule compares the 60 s means at the window ends (as `g4_tail_rise` does), not single samples (review M1: at 1.0 C p-p the size_12h_3z false trips fall from 27 rows to 12, at 0 and 0.5 C p-p there are none, with or without a stored model) (a tau of 86400 s would have put it near ambient + 288 C). A finite reading at or below ambient returns a tiny positive rate: always the tail rule (a kiln flat at room temperature is never judged by the fall rule); a non-finite input or a rate of 0 keeps the 0.5 C fall rule. **The tail rule**: a window rises when the 60 s mean at its end exceeds the 60 s mean at its start by `G4_TAIL_RISE_C` (1.0 C; means, not single samples, one function `g4_tail_rise`). It trips only on TWO consecutive rising windows, the second at least `G4_TAIL_KEEP_FRAC` (0.5) times as steep as the first: a tube catch-up decays (each window rises less than half of the one before), real heating does not. A flat, slowly falling or single rising window passes and restarts the clock; a rising window is not counted as an exempt (slower-than-programmed) window. A heat-on tick or a band entry between two windows forgets the first. Text "heat off but temperature rose again". Measured with the real thermal_guard_tick on the sim presets (sim_cooldown_g4.c, "before" = origin/dev): cool-down tails to 150/100/60/40 C and ambient + 5 C at ambient 13/20/35 C on a small, medium, 2x, 4x, owner 23x29 and owner_real kiln, with and without a fed model, 0.3 C noise: zero trips; the two size_6h_3z trips (40 h and ambient 35) are gone. 200 simulated hours of flat and slowly falling (0.1 and 0.5 C/h) tails with and without a model: zero trips at uniform 0.3, 0.5, 1.0 C p-p and gaussian sigma 0.3 and 0.5 C (the 60 s means removed the once-per-2-to-68-h trips of the single-sample rule at sigma 0.5). Welds (owner_23x29, zone 0 welded when the reading first falls within 40 C of the target, delay after the weld, heat off): guard 3 without CT 80-130 s, with CT 50 s, unchanged. Guard 4 alone, no model, before / after: above the switch point identical (310 s with a 150 C target); below it slower (960 s with a 60 C target, 770 s with a 25 C target; two windows). Partial welds, owner_23x29, target 25 C: 0.20 of full power guard 3 at 240 s (unchanged), guard 4 alone 1370 s (before: 170-670 s); 0.05 at 1370 s (before 480-960 s); 0.02 of full power (75 W, equilibrium about 60-65 C above a 20 C ambient, 80 C above 35 C) is not caught below the switch point (before: 670-1080 s on the stall): the zone sits flat at a harmless temperature and the 30 min no-progress bound of the too-hot wait ends the wait; the CT paths still catch it at 50 s. **What the tail rule no longer catches**: a small leak (a welded element delivering under about 3 percent of full power, or any heat source of that size) that leaves a zone flat, falling, or rising by under 1 C per 600 s, anywhere up to the switch point (ambient + 144 C with no model, ambient + tau/300 with one). **Known limit (review L2)**: on a kiln with a time constant under about 866 s and no stored model, the keep-fraction test lets a weld below the switch point climb to the switch point (164 C in the reviewer's probe) before the fall rule sees it; guard 3's rise check and the current-sensor path cover a weld long before that. **Band flag (review L1)**: guard 4 exports `drift_in_band` (zone inside its drift band this tick); the executor's too-hot wait bound skips such a zone instead of blocking on it (a positive calibration offset or a configured band above 25 C used to hold the wait forever). Weld rows (guard 4 alone, delay s, ambient 20 C, no model, targets 150/100/60/25 C) after the M1 round, identical to before it: owner_23x29 310/890/960/770, owner_real 700/1320/910/1190, size_45min_2z 380/1270/1200/1290, size_3h_3z 270/840/1170/930. Its temperature is harmless (it cannot exceed its equilibrium of ambient + K x w). **Joint gap with the guard 3 margin package**: when a live current sensor reads below the weld threshold guard 3's margin path is widened, so a leak too small for the sensor and below the switch point is caught only by that widened margin or by the Pico guards; guard 4 will not trip on it. **Owner's real kiln (owner_real, owner_real_l437, owner_real_l300 rows)**: owner_23x29 scaled to the measured kiln: heat capacity x2 (full-power cold rate 4.6-6.7 C/min against 8.8-10.2, cooling time constant x2) and bottom tip weight 0.03 (bottom first response 219 s against 227 s measured; top and mid 103-108 s against 137-141 s measured, a little fast). The `_l437` / `_l300` rows scale the tube (wall and wire diameter together) so the cold tube lag is 437 s / 300 s. Table A zero trips. Welds (no model): guard 3 220-290 s, CT 50 s, guard 4 alone 700-1400 s (owner_real). Partial welds, target 25 C: owner_real_l437 0.20 at 1220 s, 0.05 at 1820 s; owner_real_l300 0.20 at 1320 s, 0.05 at 1920 s; 0.02 not caught (CT 50 s). Target 60 C: a 5 percent weld that settles at its 60 C equilibrium is caught only when the reading reaches the setpoint again (9.4 h on l437): harmless temperature. **Tube catch-up** (heat cut at full power during a climb the moment the reading reaches the listed value, setpoint 60 C, the zone leaves the band 0, 200 or 400 s after the cut so the windows start before, inside or after the rise; the zone rises 8-23 C for 8-14 minutes): guard 4 alone never trips for a cut at 140 or 110 C on any of owner_23x29, owner_real, l437 and l300, with no model, and not for a cut at 45 C with a stored model (tau 14600 s); guard 3 does trip on the 20 C rise with heat off after 400-570 s (its own rule, unchanged). Above the switch point (cuts at 170-220 C, or 60 C with a stored model when the catch-up carries the reading over its switch point) the legacy fall rule judges and trips on both kilns after 600-1020 s ("not falling"), exactly as on dev. Guard 3, its CT path, guard 5 and the Pico guards are untouched; a weld above the switch point is detected exactly as on dev. The headline weld times above are gated in the default run of sim_cooldown_g4.

**Guard 4 below the band at the rail (g4below, 2026-12-21).** Below the band, the drift clock restarts when, over one drift period (600 s), the zone was at its rail on every tick (commanded duty / duty rail at least `THERMAL_GUARD_G12_AT_RAIL_FRAC`, 0.85, the same gate as guards 1 and 2; relay not held off) and its reading rose by at least `G4_BELOW_RISE_C` (6 C; 60 s means at both ends, as the cool-down tail measures). Any tick below 0.85 of the rail, or with the relay held off, restarts the period sums, so a zone that is not at its rail gets no relief; the above-band rules are untouched. Relief is also refused for a whole excursion that did not begin as a slow zone: at the tick the zone first leaves the band, the reading is compared with its own 20 s moving average (`G4_BELOW_FELL_TAU_S`), and a reading more than 5 C under it on `G4_BELOW_FELL_TICKS` (3) consecutive finite ticks (`G4_BELOW_FELL_C`; third review LOW-noise: a single noisy tick or the edge of a relay ripple must not end the relief, and while a fall is only a candidate the average is held so a step cannot pull it down before the count completes; the noise is under 1 C, a healthy zone at its rail never falls, and a setpoint running away from a climbing zone shows no fall) latches no relief until the zone is back inside the band; the same fall test also runs on every later tick of the excursion and ends the relief for the rest of it (second review H1: a false-low step landing near a period boundary escaped the per-period rise check in 14 to 300 of 1200 step times in the reviewer's probe; with the per-tick test the sweep of the step time over two periods for 200, 60 and 30 C has 0 escapes, `test_thermal_guard.c` `test_g4below_h1`, and a healthy noisy climb at 0.3 and 1.0 C noise keeps its relief); relief also needs the zone at its rail on the last tick inside the band (a fault whose first out-of-band tick is not at the rail gets none). A zone that has not been inside the band since a reset or resume gets no relief either. It reuses the `cool_*` window fields (the heat-off window never runs below the band) and adds about 14 bytes of per-zone state (the first commit's "no new state" note was wrong): `g4b_slow_c`, the flags `g4b_slow_valid`, `g4b_prev_rail`, `g4b_relief_ok`, `g4c_proof`, `g4c_cur`, `g4b_judged`, `g4b_cur`, and the counters `g4c_grace`, `g4b_fall_n`, `g4b_since`. The stack sentence of the first draft ("no new stack local") was wrong: `thermal_guard_tick` gains several `const bool` locals (the current-sensor evidence flags, the fall flag) and `thermal_guard_input_t` gains `ct_live_run` and `ct_live_stretch`; the executor task stack path was re-measured on a target build (see G4DRIFT_STUDY, phase 3) and does not grow past its ceiling. The period sums are zeroed whenever a period starts, on a resume, and on a step from above the band to below it only while a heat-off window was active (`cool_active`); other crossings carry no sums because the above-band branch only accumulates inside a heat-off window and a period start zeroes them. After a pause or resume in the middle of a ramp there is no relief until the zone has been back inside the band, so the false trip of row 2 can return 600 s after a resume. Relief is also refused while the executor's hold timer is frozen waiting on this zone with no bounded wait (`g4_no_relief` in `thermal_guard_input_t`: a dwell, this zone holds the ramp lock, the arrival gate is not waiting; it sits in existing padding, no new stack): a frozen hold can never wait without bound on a laggard that climbs 0.6 C/min; the rule is the shared helper `exec_g4_no_relief()` (the executor, the sim guard trace and the test use the same one; its truth table is a test, and a scan pins the executor's call with the live dwelling flag, lagging mask, zone and arrival wait). Known limit: a ramp whose target is frozen by the lock keeps relief only while the reading keeps climbing 6 C per period. The row-2 pin finishes only at the pinned gains of the sim (see KNOWN_ISSUES, guard 1 false trips in 6 of 9 neighbouring gain cells, hidden on dev behind guard 4's trip). Why: a healthy laggard at the rail that cannot follow a ramp the ramp lock has released (slow owner_real BRTF6, zone 0 climbing 1.96 C/min against 5.3 C/min planned) sat more than 46 C under its setpoint for 600 s at duty 1.00 and aborted a firing at 5.29 h. Why 6 C and not guard 1's 0.2 C/min relief: a thermocouple shorted at the head creeps up at duty 1.0 and must still trip at 600 s; with the 0.6 duty and 0.2 C/min relief the sim delayed it to 882 to 1800 s (+40 to +125 C true), with 6 C per period it is unchanged (sim_tube_study Part 2b: every fault row, bare and tube, default rate, CTOT 66000 and owner_real slow, identical; the permanent false-low rows of the tcdrop part identical). Dead element, K4 open and a pulled thermocouple do not climb and trip at the unchanged times. Finished short, not latched (finshort, owner decision 2026-12-23): guard 4's drift check ends the firing at the same second as before, and the end is not a fault and latches no trip, on the ESP or the Pico, only when all of these hold at that second: the zone is below its setpoint, a weak-zone release happened earlier in the run, the zone was at its rail (0.85) on every tick of the drift period with its own current sensor proven live in this run and showing current at or above the absolute floor on a tick at most 75 s before the end, and the run is a profile firing (not autotune) under the abort-whole-firing policy, the zone's reading rose over the drift period by at least the larger of 2.0 C and 0.2 C/min times the period (finshort2, floor added in finshort3), no valid peer reads more than 150 C below it, and no other active zone is in thermocouple ride-through at the trip (finshort3: a pulled thermocouple puts its zone into ride-through, so it is not counted as a peer and the notice would name the healthy zone; only the ride-through state counts, not a momentarily invalid reading); heat is off on the same tick and the run ends done with reason drift_end; any other case, and any missing or invalid input, is the unchanged fault. Which real sensor-fault rows still get the label after finshort3 (420 fault rows of capg4b set c): 7, all of them thermocouple slides (7 of 59 slide rows); the 19 pulled-thermocouple rows, and the noisy stuck, detached, welded relay, frozen and K4 open rows, all stay faults. One of the 7 is over-fired: z0 slide 0.3 C/min from 900 C ends at a true bottom peak of 1229 C, +1.47 cone, and clears the climb bar by only 0.14 C. The other 6 are under-fired (-0.5 to -4.5 cone). The page notice tells the owner that the cause is not known, that the ware can be over-fired, to check the ware or witness cones, and to check the thermocouples (starting with the named zone) before firing again. A peer in ride-through keeps the fault. A K4 opening or a dead element 30 s before the trip still finishes short (the reading had risen +7.4 C; the window depends on how fast the kiln cools and the tube lag); 45 s and more before the trip faults. That welded relay, K4 open and frozen readings stay faults is a result for the sampled rows (420 fault rows, `docs/sim/CAPG4_STUDY.md`), not true by construction: a weld on the tripping zone 500 s before the trip still finishes short because a weld is invisible while the zone sits at its rail; the 75 s current age leaves a residual. The label is not a fault: no acknowledgement is needed before the next start, the event is a warning, the status shows no fault zone or guard, and no per-zone relay block is set; the next start is not blocked. Kilns without a calibrated per-zone current sensor never get the label. Sim harness order (matched to the firmware): `sim_firing_eval` now delivers the guard trace of reading k with the duty computed FROM reading k (`sfe_cfg.trace_after_pid`, set by `sim_tube_study`'s firing runs; the executor sets `z->duty` at `profile_executor.c` about 2192 from the same tick's reading before it builds the guard input at about 2370 and 2471). Alone this moves delays by one second or so (60 of 94 fault-row delays differ, by -1 to +19 s, no pin or bound moves; measured on dev's guard, `KILN_SFE_OLD_ORDER=1` restores the old order). Pinned in the default run: the permanent -200 C step on the J7 zone trips guard 4 at 615 s and on a one-zone kiln at 601 s, equal to dev. Correction of the first draft of this entry: the permanent false-low rows were NOT identical to dev. The sim harness computes the duty from the previous tick's reading, so the guard's first out-of-band tick saw the pre-fault duty; in the firmware the PID sets the duty from the same tick's reading first. With the firmware's order a permanent -200 C step on the J7 zone tripped on dev by guard 4 at 615 s and, without the latch above, by guard 1 only at 819 s (a one-zone kiln: dev guard 4 at 601 s, the draft only the Pico at 784 s). The fall latch restores dev's guard 4 time for a step that happens inside the band or during a relieved excursion (tested: the step time swept over two periods, 200/60/30 C, each trips by the end of its period; the J7 and one-zone false-low pins equal dev). Accepted residuals, stated plainly (third review MED-3, coordinator ruling): (1) a reading that is falsely LOW while the zone is at its rail keeps the relief when the fall test does not see it. Measured: the largest single persistent false-low step that keeps relief is about 5 C plus the 20 s average's lag behind the climb (5.25 C at 1 C/min, 5.75 at 2, 6.5 at 4, 8.0 at 8; below 0.6 C/min no relief is granted at all); a ramp-shaped false-low fall escapes (at 2 C/min a 10 C fall over 30 s or longer, 172 of 172 onsets; 30 C over 30 min: all; at 8 C/min 200 C over 30 min: all) and a staircase of 4.9 C every 300 s reaches 59 C in an hour with no trip. Reasoning for accepting it (corrected at the fourth review, LOW-4: the first wording said no heat is added, which is wrong): a ramp-shaped falsely-low reading keeps the zone at full power past its true setpoint, the relief removes dev's 600 s stop, and there is no cap on relieved periods. The remaining nets are guard 8 if configured, the Pico absolute maximum and the Pico S1 over all thermocouples. The coordinator accepts it as a documented residual (no cap now); the offset that remains when the zone is back in band is the same undetected case as any slow thermocouple drift in band. (The first draft said guard 1 and the Pico judge it: that is not true for a climbing reading on the same thermocouple, and the sentence is withdrawn.) There is no cap on relieved periods. (2) Relief needs the zone at its rail from the tick it leaves the band; a zone that leaves the band at lower duty gets none (dev behaviour). (3) A zone with a dead element that its neighbours heat at 0.6 C/min or more passes both guard 4's relief and guard 1's relief, so nothing trips and the zone under-fires silently; the g4ct commit closes it only where a live current sensor exists (see below). (4) A half-power zone at the rail that climbs at least 0.6 C/min passes guard 4's below-band clock; guard 1 (window-average duty, stall window) judges lack of heat. Not covered by this change: the heat-off catch-up trips of a tube reading (rows 1 and 3 of docs/sim/G4DRIFT_STUDY.md), still open.

**Guard 4, a zone at its rail that does not climb, and a weak element (g4follow, 2026-12-24; host-simulated, not kiln-verified).** When guard 4's drift check trips a zone that is below target, was at its rail for the whole drift period, shows live element current, has no valid peer far below it and was not saved by the finished-short climb test (its reading does not climb), the zone is not faulted if and only if rule E says its element is weak: its mean on-current over the last 120 s of relay-on samples (own `g4f_win`, 12 buckets of 10 s, at least 20 relay-on seconds, samples from 0.5 A) is at least 1.5 A, every other working zone that has samples in the same window also averages at least 1.5 A and at least one such zone exists, and (own current / own nameplate) is at most 0.75 times the mean of (peer current / peer nameplate) over those peers (nameplate = `coil_power_w`; the mains voltage cancels in the ratio). If any zone involved has no `coil_power_w` (the wizard never sets it, so this is the default on a wizard-only kiln) the plain currents are compared and own must be at most 0.65 times the peers' mean. No current sensor on the zone, too few samples, or no peer with samples: not eligible, the guard 4 fault stands as before. The stored normal current is never used. An eligible zone is put into the existing thermocouple ride-through (follows the nearest working zone's duty times the stored-model ratio; no stored model for either zone: no hand-off), latched for the rest of the firing, with its guard latch cleared; one hand-off per firing at most; with a single zone there is no peer and the trip faults as before; with two zones the firing continues on one thermocouple. The dashboard says the zone "is heating weakly (its element draws less current than expected next to the other zones)", that it follows the other zone's power, and that ware in the zone is probably under-fired. Not persisted: after a power-loss resume the window is empty and the latch cleared, the zone runs on its own reading and, if it trips guard 4 again, rule E is evaluated again from a new window. Evidence: `docs/sim/G4FOLLOW_STUDY.md` sections 10 and 11 (one of 84 weak-element rows reaches the hand-off; 420 fault, 36 dead-element and 160 healthy rows unchanged). A weak element whose current is not under the threshold (a mildly worn 0.9 element) still faults. Residual risks, stated plainly: (1) the fallback mode (no `coil_power_w` on some zone) compares plain currents with 0.65, so a correctly sized small element at 0.6 of its peers' current or less is handed off (sim 14 of 18 rows at 0.6, 5 of 18 at 0.5; with a false-low reading the zone is then driven by a peer instead of faulting, and its own thermocouple error is not detected. Of those 19 hand-offs, 17 end DONE with every zone closer to target than on dev; 2 (brtf6nom 0.6, slide 0.3 from 1000 and 1100 C) end DONE with the top zone at +1.99 and +2.02 cone where dev faults at +1.67 and +1.52, so the "probably under-fired" notice is wrong in those two); (2) a wrong nameplate defeats the normalised comparison; (3) the current sensor gain is not corrected per channel, so a gain mismatch between two channels moves the ratio directly; (4) the hand-off needs working peers with live current sensors, otherwise the guard 4 fault stands. Anything between 0.65 / 0.75 and 1.0 faults as on dev.

**Guard 4 and the current sensor (g4ct, owner decision 2026-12-21; third review fixes).** Three classes per zone decide how the above-band, heat-off drift window judges a zone that is not falling fast enough. (C) A sensor showing current (usable evidence, current at or above the absolute floor `GUARD3_CT_MIN_ABS_A`, 1.5 A, passed as `ct_g4_threshold_a`; fourth review MED-1: never a ratio of a stored normal, and not guard 3's threshold either, which can be the Pico's `i_present`, half the smallest stored normal: a stored normal of 20 A with a real current of 6 A keeps guard 4's proof and period evidence, tested) on a settled tick of the window: no grace, the window is judged as before (a rising or slow-falling zone trips). A tick is settled when the window is at least `GUARD3_CT_WAIT_S` (30 s) old: current left over from the heat just cut (a CT sample can be several seconds old and the element's current takes a few seconds to die) neither counts as showing current nor clears the proof (MED-1; tested at 1 s and 10 s ticks with 3 s and 10 s leftovers, and a real weld whose current persists past the wait gets no grace). (L) A proven-live sensor that shows no current on any settled tick of the window: two windows of grace (`G4C_LIVE_GRACE_WINDOWS`), because no current with a live sensor means no welded element. Proven live means usable evidence and `ct_live_stretch`: the sensor read on-current during the zone's most recent relay-on stretch (MED-2; the executor's `g4_stretch_mask`, set by current at or above the threshold with the relay on, cleared by the first relay-on tick of each new stretch, untouched while the relay is off; 3 bytes in `s_exec` for the three zones: `g4_stretch_mask`, `g4_prevon_mask`, `g4_seen_mask`; updated bit-atomically like the drift mask, because the autotune engine task also clears them; the relay-was-on bit is cleared by a resume so a pause does not carry the last-stretch bit over, fourth review LOW-1/LOW-2). A sensor that died while the relay was off and then meets a shorted relay therefore reads the stretch it died in (no current) and is judged as without a sensor, not as live. (U) No proven-live sensor (none fitted, fitted but not seen reading current in the last relay-on stretch, stale): the 10 minute grace: a first rising window above the band with heat off passes; one flat or falling window directly after a rise passes once; two rising windows where the second keeps its rise trip. Guard 4 does not read `ct_veto`: the executor drops that latch after `GUARD3_VETO_EXPIRE_S` (30 s) of relay-on time without current. **Accepted cost (owner decision 2026-12-21):** on a zone without a proven-live sensor a real stuck relay is caught about 10 min later (sim: weld at the start of a 500 C/h cool from 600 C, +735 s to +1335 s), about 65 to 80 C hotter at 600 C, and 38 of 72 catch-up rows (slow tubed kilns coasting down after a ramp) still trip falsely. The remedy is a working per-zone current sensor. Below the band (M3, third review HIGH-1): whenever the zone's sensor has been proven live in this run (`ct_live_run`, the executor's `g4_seen_mask`: on-current at or above the threshold seen with the relay on in this run, cleared at each run start; not the 30 s latch and not the G12 notice state), the g4below relief of a period requires measured current at or above the absolute threshold on at least one tick of that period; no current in the period means no relief and guard 4 trips as on dev (600 s). A sensor not usable in a period (stale link) gives no evidence either way and keeps the relief, as does a zone with no sensor or a sensor never proven live. Tested with the executor's real latch behaviour (the 30 s expiry) and through the real `guard3_fill_input()`: dead element with a live sensor trips at 600 s (the reviewer's probe: no trip in 3600 s before the fix), a healthy element with a live sensor and a zone without a sensor keep the relief.

**Guard 1 climbing window and relay-stalled check on a tubed kiln (frozentc, 2026-12-21).** When a thermocouple tube is declared for a zone (`tc_sheath_tau_s` above 0) and no operator `progress_window_s` is set, the guard 1 climbing window (and the relay-stalled check; guard 2 has no climbing branch) is floored at `max(derived floor, CLIMB_WINDOW_FLOOR_TUBE_S)` (600 s; the derived floor is 0 without a stored plant model, a kiln fired on the wizard's placeholder PID before its first autotune) instead of the 300 s default (`thermal_guard_climb_window_floor_s`, called at `profile_executor.c` where the model floor was). Reason: 300 s is shorter than the cold tube lag (about 437 s); at the real heating rate the placeholder-PID plain 1200 C / 1 h row false-tripped guard 1 seven times (window-average duty 0.865 over 300 s) and has none at 600 s. Cost: every lack-of-heat fault on such a zone is caught about 300 s later, and so is the noisy frozen 1150 C row (tube, placeholder PID, real rate, seconds after the fault: dead element at 600 C 273 -> 573, K4 open at 600 C 228 -> 437, dead element at a 1200 C hold 331 -> 631, half power at a 1200 C hold 331 -> 631, noisy frozen 1150 C 401 -> 701; true temperature at the trip moves by 30 C at most). A tubed zone with a stored model keeps at least 600 s too (the derived floor, dead time plus tau clamped to 120 to 900 s, applies when it is larger). During an all-zones autotune run the bring-up, climb, checkpoint and dwell are executor runs with `ff_enabled` forced false, so every tubed zone gets 600 s there. The all-zones relay phase uses its own floor, `clamp(60 + tau_climb, 120, 900)`. The single-zone STEP / RELAY autotune (`autotune_engine.c:97-101`) calls the derive helper directly and still runs a 300 s climbing window on a tubed zone without a model (ROADMAP row S). Unchanged: bare thermocouples, a zone with an explicit operator `progress_window_s` (the operator's value is honoured), guard 2's falling-rate window. The zone that reads the safety processor's thermocouple (J7) is an ordinary zone index below `thermo_count`, so `zones_config_get_tc_sheath_tau` answers true with its stored tau and it gets the floor. Pinned in `test_thermal_guard.c` and `sim_tube_study` (part `tubefloor`); study in `docs/sim/FROZENTC_STUDY.md`.

**Stored normal current drift notice (ctnormdrift, 2026-12-20).** Several checks scale from the stored `normal_current_a` (Pico S14 over-current at 150 percent; S15 under-current at 70 percent of normal, which is a deficit check on shared or summed CT channels only and is inert with per-zone CTs; the zones page CT mapping warning), and the value goes stale when an element is replaced. During an executor run (a profile run, and the bring-up/executor part of an autotune run) the executor therefore compares it with what the zone's own CT measures. Usability is exactly guard 3's rule (`ct_installed`, unshared ct_mask, topology not summed, calibrated, link data no older than 3 s) plus a stored, measured normal above 0. It accumulates the zone's CT current only while the relay is applied on: `relay_commanded_on`, the state `apply_relay()` settled on the previous tick (the fill runs before this tick's `apply_relay()`), which is the interval a CT sample taken now covers. The heater decision alone would also count time an authority block kept the relay open, where the CT reads about 0 A. The first 2 s of each on-stretch are skipped (the sensor rises in under 10 ms and decays in about 1 s per `CURRENT_SENSE.md`; 2 s is a margin), stale-link ticks are ignored, and a pause clears the on-stretch clock so a resume gets the 2 s settle again. After each 60 s of qualifying on-time it compares the window mean with the stored normal: more than 25 percent off in either direction sets the zone's notice, back within 20 percent clears it (in between it holds and shows the latest mean). The notice is advice only: it never blocks a start, trips, changes control or writes the stored value. It is cleared at every run start, kept across pause and resume, and kept after Stop or DONE (the status snapshot carries it in every state) until the next run starts or the operator re-measures: the page hides a zone's line once the normal it holds for that zone is within 20 percent of the shown mean. It is the `ct_drift` zone bitmask plus `ct_drift_a` (the window mean behind each bit, 1 decimal, 0 when clear) in GET /api/profile_exec, and a line in the dashboard run card. The line quotes that stored window mean, never a live reading ("Zone <name> draws X A; the stored normal is Y A."), and its advice depends on direction: above normal, "If the element was replaced, run Measure Normal Current on the Zones page."; below normal, "Check the element and its wiring. Run Measure Normal Current only after replacing an element." Limits: on-stretches under 10 s are never counted (the heater's minimum on-time), so a zone below about 1/6 duty is not judged; changes of 25 percent or less are not flagged. Scope (atrelayct, 2026-12-20): the all-zones autotune relay phase and the single-zone autotune engine run the same accumulation (same code, `profile_executor_at_g3_evidence()`, see guard 3 CT evidence above), so the notice is raised, held and cleared there by the same rule and the status snapshot keeps reporting it; the notice is read by no start, control, guard or trip path (the never-gates source scan covers the engine files too). Constants: `CTN_*` in `profile_executor.c`. No event-log record is written (the log has no generic notice event type, and its format is not changed for this).

**Guard 1 and a weak kiln whose element carries current (g1ct, 2026-12-22, narrowed 2026-12-22).** Guard 1 (heating failed) does not trip a window when ALL hold: (a) the zone's own current sensor (calibrated, unshared, fresh link and sample, `ct_evidence`) read at or above the ABSOLUTE 1.5 A floor (`ct_g4_threshold_a`, the executor passes `GUARD3_CT_MIN_ABS_A`; never a ratio of a stored normal current, never the Pico's i_present; no absolute floor supplied means no relief) for at least half of the window's rail-normalised duty seconds (the CT seconds are wall seconds, so a zone whose duty rail is below 0.5 gets no relief), (b) another valid, comparable (not on/off) zone reads within 35 C of this zone's reading (the EA-11 cross-check applied to guard 1), or (b2, G1PEER 2026-12-23) this zone's reading lies between the readings of two valid, non-exempt, non-ride-through peers and the nearer of them is within 50 C (a zone in the middle of a spread kiln is not the lone outlier the cross-check exists to catch; with fewer than two usable peers the between test can only pass for a reading exactly equal to the one peer, which the 35 C rule already passes, so it never relieves anything the 35 C rule does not), (c) G-T: this zone's reading is at least 600 C, (d) G-F: the least-squares slope of the window's reading is at least -0.5 C/min, (e) G-P: no valid, non-exempt, non-ride-through peer reads 8 C or more above its OWN effective setpoint. The relief suppresses that window's trip only, never clears a latch, and touches no other guard. Why: a weak or aged kiln (23x29 in tubed kiln, 10.5 kW, weak top zone) climbs slower than the 0.15 C/min floor at full duty, or its reading ripples 15 to 20 C inside the 10 minute window from the 60 s relay window, and guard 1 read both as a dead element (7 of 9 brtf6slow gain cells; slow C10RPL rows, docs/sim/G1SLOW_STUDY.md). What is still caught, measured on the real executor with the CT and the Pico model: a dead element, an open relay and K4 open read no current, so guard 1 and guard 4 stop them at the same second as before (dead 861 / 707 / 899 / 509 s, K4 842 / 704 / 856 / 509 s); a frozen thermocouple (about 600 s, frozen-sensor guard), a detached thermocouple (633 / 619 / 509 s), a welded relay (175 to 4455 s, guard 3) and a thermocouple pulled out at the start of a firing (1.3 to 1.4 ks, guard 1, true +58 to +110 C over plan) are unchanged; a zone with no usable current sensor and a single zone kiln keep today's guard 1 exactly. **Residual, stated exactly:** guard 4's drift period and the Pico do NOT cover a low reading within 35 C of a peer, or between two peers with the nearer within 50 C; inside the 30 C drift band nothing on this zone trips. The bound is the peer condition, the gates and the coupling into the peers. Measured worst cases: a reading stuck 10 C under setpoint with noise ends no firing in 6 of 8 measured rows in any variant, dev today included (true peak up to +95 C over plan, nominal plant), and in the other 2 rows (slow plant) dev ends the firing by guard 1 where g1ct lets it finish, bounded at +24 C true over plan; a reading sliding 0.3 C/min under truth on a ramp moves two slow-plant rows from guard 1 to guard 4, 3.1 to 5.9 ks later and 9 to 12 C hotter, and one slow-plant slide of 1 C/min in a hold that dev ends by guard 1 (+9 C) now finishes; a reading sliding 1 C/min under truth on a ramp ends in guard 4 1.4 to 2.1 ks later and 19 to 31 C hotter than dev (worst +171 C true over the setpoint at the end); a half-power element continues with the relief and still ends in a guard 4 FAULT (34203 s nominal, 1158 s slow at 1000 C; the slow plant at 1000 C returns to guard 1 at 509 s because its reading falls), it does not finish short. Review residuals (G1PEER review 2026-12-23, measured, `docs/sim/G1SLOW_STUDY.md` section 12 "review rows"): (a) a thermocouple on a lagging zone that slides low (0.3 C/min from 1000 C, slow plant at 1.5 times thermal mass, kp 0.025, Ti 1200): before, the firing was ended after 591 s by a guard 1 trip on a healthy neighbour; now that neighbour is relieved and guard 4 ends it on the faulted zone 5775 s later (375 s later at 1.0 C/min); no over-temperature (the faulted zone ends 35 C under plan); (b) a reading on the between zone itself stuck 40 C under setpoint from 1000 C: guard 1 at 150 to 190 s becomes guard 4 at 600 s (+417 to +454 s), true peak +11 C, still under plan; (c) the autotune relay path (`autotune_engine_allzones_relay.c`, about line 821) also receives the relief, there without the peer-over-setpoint gate and without the on/off array; this was not measured. Host tests: `test_g1ct` in `test_thermal_guard.c` (43 checks; 22 mutations negative-tested and caught: the 11 earlier, 9 on the between path, and on the final text "no between call", "between evaluated before the 600 C gate" and "between evaluated before the slope gate"; one equivalent mutant, peer count >= 1 instead of >= 2, was removed with the count). Target build: executor deepest path 3440 B (unchanged), `.dram0.data` 24866 B (unchanged); no bench run.

**Guards 1 and 2 judge only at the zone's rail (G12 phase 2, 2026-12-20).** Guard 1 (heating failed) and guard 2 (wrong direction, both its windows) trip or arm only when the window's AVERAGE commanded duty (time-weighted over every tick of that guard's own window: the progress window for guard 1 and for guard 2's first window, the armed 120 s window for its second check) is at least 0.85 of the zone's effective upper duty limit (`thermal_guard_input_t.duty_rail`, divided tick by tick; unset reads as 1.0). The average restarts wherever its window does (window start, slide, relay-branch slide, `thermal_guard_restart_windows`, full reset). Everything else is unchanged: the window-minimum duty condition, the 0.6 climb relief, the sanity rate and the band. The first G12 version judged on the window's closing tick alone and tripped a healthy autotune checkpoint hold twice (owner-real bias 1.0 rows, 4.7 h: the zone sat at 0.57 to 0.66 for two of five minutes and the closing tick was 0.91). A zone whose loop is regulating below its rail is not failing to heat, and a falling or flat reading there is ripple or supply walk (the false trips on the small fast presets); a zone that is failing drives its duty to the rail, so it is still judged. Measured against the unchanged guards (`docs/sim/GUARD12_STUDY.md`): a dead element is caught by the drift guard (guard 4) 31 s later than by guard 1; a half-power zone held at the peak is caught two guard windows later (the window that is under 0.85 on average is skipped; at the 300 s window 600 s, with the climb floor at its 900 s maximum 1800 s, and it scales with an operator progress window); exact frozen readings, the welded relay and the 1150 C blind rows are unchanged; a noisy frozen reading in mid-ramp is caught by guard 1 at real rate at 866 s / 345 C (bare) and 951 s / 348 C (tube), and at a 1200 C hold only by the Pico or guard 3 (known gap). Windows whose average duty is under 0.85 of the rail are not judged. The caps that hold a zone's intended duty below 1.0 and set the rail: the bootstrap cold cap (`at_bp_cap_duty`, `BOOT_PI_COLD_CAP` 0.17 until k' exists, 0 when refused); the PID output clamp, the load cap and the PWM window do not lower it (no per-zone duty cap field exists). Producers that command a fixed duty (autotune engine, all-zones relay phase) pass that duty as the rail. Residual: a failing zone whose window-average duty stays under 0.85 of its rail (a half-power zone whose loop stays below it) is not judged by these two guards in that window, and a lack-of-heat fault may be caught up to two guard windows later (accepted, owner ruling 2026-12-21); an excess-heat fault is never delayed; the thermal guards 3, 4, 5, 7, 8 and the Pico limits are unchanged.

**Guards 1 and 2 and a falling setpoint (WT-COOL-G12, 2026-12-21).** Each guard 1/2 window also keeps the zone's commanded setpoint at the window start (`progress_window_start_sp_c`; the armed second window keeps its own, `g2_start_sp_c`; both are re-set wherever the window starts or slides, the relay-cycling slide included). When the setpoint FELL during the window by `drop` (> 0) the reading is judged against it. Guard 1's bar moves smoothly: with `allow = wrong_dir_rate x window minutes` and `f = min(1, max(drop / allow, sp_fall / wrong_dir_rate))` (`sp_fall` = the setpoint's fall over the last COMPLETED 60 s block in C/min, `sp_fall_c_per_min`, from a block mark and its age so it does not depend on the tick period; a window that has only just entered a cool at 1 C/min is therefore relaxed fully) the expected rise becomes `expected - drop - (expected + allow) x f`, i.e. the old bar (rise `sanity_rate x minutes`) at drop 0 and "the reading fell by no more than `allow + drop`" once the setpoint falls 1 C/min or more. Guard 2's fall rate (first window and armed second window) is reduced by `drop / window minutes`. A window with a constant or rising setpoint is byte-identical to before. The relaxation applies ONLY while the executor reports a falling schedule segment (`thermal_guard_input_t.sp_cooling`, `exec_guard_sp_cooling()`: the current segment's target is below the previous ramp segment's target or the run start, AND the zone's weak-zone `lead_backoff_c` is exactly 0 (engaged or still releasing both count as a back-off: fail closed), AND the run is not an autotune run through the executor; every other producer leaves it false) and never for `no_setpoint`. A setpoint that falls for another reason is therefore not excused: the weak-zone back-off (it sets a lead's setpoint from the laggard's noisy reading plus 10 C every tick, including in a falling segment such as the built-in C10RPL step 1300 -> 1280 with a hold) is excluded by the `lead_backoff_c` gate, autotune by the `at_run` gate, a live edit by the segment test. Side effects: a hold is dwell inside the same segment, so a cooling segment's hold keeps `sp_cooling` true; a window that straddles the end of the ramp is relaxed (its setpoint fell during the window), and a window entirely inside the hold has `drop` 0 and gets the old bar. A heating end that steps to a falling segment (the end-step advanced in the same tick) is counted as a drop and relaxes about two windows; negligible, because after the step every zone reads at or above its setpoint (guard 2 overshoot exemption). Reason: on the slow x1 plant a weak top zone sat 22 C below a 1285 C hold at full duty rising 0.13 C/min; at the hold end the arrival-wait and ramp-lock slow-climb allowance ended, the zone was judged at 0.5 C/min against a setpoint falling 1 to 2.5 C/min that it would meet in about 20 min, and guard 1 aborted a healthy firing (C10COOL60 and C10COOL150, 18.609 h); with that fixed guard 2 would have tripped the same zone on its own fall that tracks the programmed cool.

*What is still caught, and the bound.* A dead element falls at its natural cooling rate. If that exceeds the setpoint's fall plus 1 C/min, guards 1/2 trip at the old time (dead element at the cool start of the slow x1 row: guard 1 at the same 66993 s). If it does not (in band, setpoint 1.2 C/min, reading 2.0 C/min: old guard 2 at 4.2 min), guards 1/2 no longer see it and guard 4 (drift, about 25 C band, plus its 600 s) catches it later (same scenario: guard 4 at 41.0 min, pinned in `test_cool_setpoint_drop`); the cost is under-heat only. *Accepted residual (WT-COOL-G12-RES, coordinator ruling 2026-12-21).* A failed thermocouple reading flat or slowly falling BELOW a falling setpoint with the zone at the rail is no longer caught by guards 1/2: a reading tracking the setpoint 10 C below it at 1.2 or 0.5 C/min (old trip 5.2 min) and in band at 2 C (old guard 2 at 4.2 min) are not tripped by them at all (measured, 150 min cap); an exactly flat reading is caught by guard 8 (frozen, 10.2 min); a noisy frozen reading 30 C below a setpoint falling 1.2 C/min by guard 4 at 56.0 min; a flat reading 25 C below a setpoint creeping down 0.006 C/min is NOT relaxed (old time 5.2 min, the blend). This is over-firing risk (the zone heats at the rail against a reading that is wrong), bounded by the setpoint reaching the reading (about 25 min at full power for a 30 C gap at 1.2 C/min), the Pico over-temperature guard S1 over all thermocouples and J7, the Pico S2 over-setpoint guard and the witness cones. Limits: the setpoint passed to `thermal_guard_input_t.setpoint_c` must stay the schedule's own setpoint; a separate package that floors the setpoint SENT TO THE PICO (`safety_link_frames.c`) must never reach this field. A mid-window setpoint step down inside a falling segment (a rate-0 cool step) relaxes that one window: the step lowers the setpoint by `drop`, the block that contains it reads `drop` C/min, so f = 1 for the windows that end while that block is the last completed one (at most about two windows); outside a falling segment (live edit up or down, weak-zone finish, autotune lowering its test temperature) nothing is relaxed. Under-heat only. Pinned by `test_cool_setpoint_drop` in `test_thermal_guard.c`.

**"Relay is on but no current flows" notice (G12 phase 2, 2026-12-20).** For a zone with a usable per-zone current sensor (calibrated, unshared, fresh link and sample), 20 usable seconds with the relay commanded on (3 s in a row), K4 known closed for 3 s and the current below the weld threshold set a per-zone status bit, provided the sensor showed current at or above the threshold earlier this run or the zone has a measured stored normal current above 0 (an element dead from the start; the stored value only says a calibrated sensor exists, it is never compared with the live current or used as a ratio, so a stale stored normal cannot change any decision). Any usable second at or above the threshold clears the count; 20 such seconds in a row clear the bit. When every zone with a usable sensor shows it (at least two) the page names the main contactor and the supply (and the emergency stop as the likely cause when the safety E-stop flag was set). A run start clears the notice for every zone. It is advice only: it never trips, never gates a start and never suppresses, relieves or delays guard 1, 2, 7, any other guard or the Pico; a source scan pins that no guard or start path reads it. When guard 1 trips a zone whose bit is set, the trip text adds "no element current is flowing" (the decision is unchanged). **Current flowing never excuses a thermocouple that does not move.** A sensor showing current does not prove the thermocouple sees the heat; the counterfactual in which current relieved guard 1 let a frozen thermocouple at 1150 C run to about 1497 C undetected, so the guard 1/2 paths take no current input (pinned by `test_g12_at_rail`).

## Guard 1 deferred for a laggard the weak-zone rule manages (weaktop, 2026-12-21)

While the weak-zone rule has a lead back-off engaged or a heating end pending, the zones it is holding the schedule for (while a back-off is engaged only the CURRENT held-back candidates; while an end is pending also the laggards it remembers; never a released zone, a lead, or any zone in an autotune run) are passed `g1_defer` (`weak_release_g1_defer_tick`, `profile_executor.c` guard input). Guard 1 then does not judge the climb of that zone only. Guards 4, 7, every excess-heat guard, guard 2 and the Pico are unchanged. The deferral ends on the tick the rule disengages and is capped at `WZR_G1_DEFER_MAX_S` (6 h) as a per-zone TOTAL for the whole run (deferred seconds only accumulate; a gap resets nothing; a pause does not count), after which it is dropped for the rest of the run; the rule's own bounded end (equal miss, lead cap +0.30 cone) normally ends it first (measured worst 13765 s, STRESS witness row). Reason: the rule already manages a zone it knows to be weak and ends the firing by its own bounded end. Guard 1 read the crawl (0.139 C/min at full duty against the 0.15 C/min need) as a heating failure and aborted two witness-look firings that otherwise finish: the stall case of the owner decision of 2026-11-19 (a stalled zone finishes short without a guard 1 trip). Cost, stated plainly: a dead element in a CURRENT laggard during a back-off is caught by the drift guard (guard 4) instead of guard 1 (slow cone 10: guard 4 at +627 s, the same as with the rule off); a zone that is not a current candidate keeps guard 1 (slow BRTF6 dead element: guard 1 at +316 s, unchanged); half power is unchanged (guard 4, +710 s). Pinned by the wtop harness (section 7b) and `test_wzr_g1_defer`.

Endrule2 (2026-12-21): the rule's end is also taken before a rate-controlled cool. The plan and every zone's forecast run through the first falling segment after the plan tail, down to the higher of the cool target and 150 C under the peak, adding each zone's cool heat work in place of the natural coast. At the end the cool starts from the highest lead's commanded setpoint (its schedule setpoint plus back-off, never above its own reading), floored at the lowest reading and never a rise; the lowered-target latch bounds every later segment. A held or missing thermocouple reading adds nothing to the forecast and is not a lead; a momentary dropout cannot fault. Deferral margin: on slow C10RPL the end comes after 4.67 h of the 6 h total; a slower weak zone reaches the cap and then trips guard 1 as before.

Endrule2 review fixes (2026-12-21, reworked by endrule3), safety content. Forecast: the cool work is the larger of the free-coast work and the work at the programmed rate, where the zone stays near its reading for a trail time (3 x its stored dead time `ff_dead_time_s`, 300 s when none is stored, limited so the setpoint falls at most 40 C meanwhile) and then follows the cool down from the reading. A blocking RELAY_IO dwell between the tail and the cool adds its heat work, at the temperature the executor will hold after a rule end (the lowered target: the highest lead's commanded setpoint before a rate-controlled cool, else the lowest reading, never above the tail target), so the leads are not over-fired by a held dwell. NOT in this change (removed after the second review, the guard-side changes depended on the lowered-target latch, which `exec_eff_seg()` clears on the first tick of every cool, so they were inert in the executor): no guard 1 deferral and no guard 2 exemption in the cool that follows a rule end, no exclusion of the zone the rule left short from that cool's ramp lock. Guards 1, 2 and 4 judge that zone in the cool exactly as before. Open: the weak zone can be tripped falsely by guard 1 or 2 in that cool (a zone under a falling setpoint judged against its reading); see docs/KNOWN_ISSUES.md WT-COOL-G12.

Endrule3 round 3 (2026-12-21), safety content. (1) The rule ends only the CURRENT heating segment or dwell. The plan tail is no longer skipped: programmed holds after the peak (drop-and-hold glaze holds, crystal-growth holds, the 1280 C hold after a 1300 C peak) and every blocking relay/IO dwell run as programmed, at min(programmed target, the lowered target); the forecast counts their heat work and starts the cool from the last tail target. A run therefore keeps its programmed glaze or growth hold, and the Pico S2 race of an early 960 C hold after an end no longer exists. (2) The end never raises any zone's setpoint: the shared target after an end is at most every eligible zone's own schedule target plus back-off, at most the hottest lead's reading less its full trim, and at least the lowest usable reading (a negative trim no longer drives a lead below its reading). (3) The forecast for a cool faster than a zone can follow is the trail work plus the free coast (it was the larger of the two); measured forecast against the lead's result per end: the lead finished over the forecast by at most 0.19 cone (fast x1.5 C6IRED), at most 0.07 elsewhere, and under it on every other row. The lead cap +0.30 cone is a bound on the forecast, not on the result; a drop-and-hold plan (C6DHSC) still ends late (first judgement E +0.44..+0.75) and finishes +0.30..+0.60 over, dev-class over-firing, not fixed. Details: docs/sim/ENDRULE2_STUDY.md round 3.

Worst case, recorded and not fixed (Opus check 2026-12-21): the laggard's element dies while the leads are backed off. Coupled heat from the leads can hold its reading level, so no guard sees a climb to judge and nothing trips; the firing ends "finished short" with no fault. The guard 4 catch at +627 s is specific to the slow cone 10 row. The effect is under-heat only (the kiln ends colder, never hotter): it is bounded by the rule's own bounded end and by the 6 h total. When current sensors are fitted the current-drift warning shows the dead element.

## One-zone guard 1 stall finishes short on the safety thermocouple (onezone1a, 2026-12-24)

On a kiln with no other driving zone, a guard 1 HEATING_FAILED trip ends the firing as finished short (DONE, not FAULTED) when the Pico's separate J7 corroborates a stall: J7 fresh (3 s), confirmed not borrowed, placement CHAMBER_AGREED and not any zone's thermocouple; raw zone reading at least 600 C and not falling faster than 0.5 C/min; |zone - J7| at most 35 C; J7 rising under 0.3 C/min over 300 s; and, where a current sensor exists, element current present for half the window's rail seconds. Any missing, stale, borrowed, unknown or wrongly placed J7 gives exactly the previous behaviour (fault). Why it is safe: the end is taken at the same tick the fault would have been, heat is turned off by the same calls (relays off, claim released), so the kiln is no hotter than under the fault; only the label and the follow-up differ (no trip latch, no manual clear). The Pico's own S1/S2 over-temperature guards on J7 are unchanged. Residual risks: J7 placement configured wrongly (a J7 outside the chamber set to CHAMBER_AGREED would corroborate a low zone), and both sensors wrong together (the end then hides a fault the guard would have shown; the ware is under-fired, never over-fired by this rule). Dead element during the window: with a current sensor an element that dies inside the 15 minute guard 1 window, except in the last 7 to 10 s before the trip tick (residual below), is a fault, never a finished-short end. The end therefore also requires the window's own end-to-end change at least -1.0 C (the guard's own delta: raw reading, smaller of raw and lead-compensated, so a calibration offset of any size cannot change it), J7 not falling faster than 0.5 C/min over 300 s nor more than 0.75 C over the last 90 s, and, with a current sensor, on-current measured within the last 6 relay-on seconds (`EXEC_J7W_ONCUR_MAX_AGE_S`, the executor's `g4_oncur_age_s`; the earlier 'current in the latest stretch' bit stays set after the current falls to 0 A at full demand, 30 s cannot refuse a death 15 or 30 s before the trip, and 10 s was set on an instant sim reading). Residual, accepted (owner-visible, ruling 2026-12-24): WITHOUT a current sensor the thermocouples cannot see an element that dies in the last 15 to 35 s before the trip tick, because of their lag (about 35 s in the sim; the real kiln's first response is 137 to 227 s, so the blind spot there is probably 2 to 3 times longer): measured on 31 weak rows, a dead element 15 s before the trip finishes short in 31 of 31, 30 s in 29 of 31, 35 s in 13 of 31, 40 s in 2 of 31, 60 s in 0 of 31 (docs/sim/data/onezone/onezone1a_late_death_sweep.csv; with a sensor 0 of 31 at every distance). It is accepted because the trip itself was earned by 15 minutes of stall before the element died, heat ends on the same tick either way, and the next firing faults: no heat, and the rule refuses a falling zone or one below 600 C; a current sensor seen working this run that is stale on the trip tick refuses the rule (fault as before). A zone thermocouple reading up to 35 C low with J7 at or near the target no longer qualifies (J7 must itself be more than the progress band below the target), so a false-low thermocouple is not turned into a 'probably under-fired' end that invites an over-fire on a re-fire; detecting a false-low thermocouple is a later package (ONEZONE-4). A stale Pico config cache does not count as a known placement. Residual WITH a current sensor (fix round 3, measured with the safety processor's 1 s peak-envelope current reading, `onezone1a_late_death_sweep.py` data `onezone1a_late_death_sweep_env14.csv` and `_env48.csv`, 31 weak rows): an element that dies in about the last 7 to 10 s before the guard 1 trip tick is still recorded as finished short. That is the age limit of 6 relay-on seconds plus the 2.2 s (14 A) to 3.5 s (48 A) the envelope needs to fall under the 1.5 A presence threshold, plus one tick. Measured: in the late-death sweep (31 weak rows) 31 of 31 finish short at 5, 6 and 7 s and 0 of 31 at 8, 9, 10, 12, 15, 20, 30 and 60 s, at 14 A and 48 A alike (K4 open: 31 of 31 finish short at 5 s, 0 of 31 at 15 and 30 s); in the self-check row with the default J7 placement the boundary is 9 s at 14 A and 10 s at 48 A. The consequence is the same as without a sensor: the firing is over either way, heat is off on the same tick, and the next firing faults (no heat, and the rule refuses a falling zone or one below 600 C). The 10 s and 30 s limits of the first two rounds were set on an instant current reading in the sim (the board's reading takes 2 to 4 s to fall), and the 'down to the last 15 s' and '0 of 31 at every distance' statements made with it are superseded by these numbers. Sim (envelope on): 120 of 120 dead-element rows fault at 14 A and at 48 A; the 62 weak rows all finish short, the 36 healthy rows are unchanged. Host-simulated only.

Autotune relay swing bar (ATSWING, 2026-12-24, host-simulated): a thermocouple-drift fault during the all-zones autotune relay can end up to about 18 minutes later and the true plant peak can be up to 7 C higher than before (limit 10 C), because the swing bar is now 0.3 x h and false aborts of a healthy slow-bottom kiln were the larger risk. The autotune runs with an empty kiln (furniture only, no ware, attended), every drift row is still ended except two at 1200 C (variant 2, 0.5 C/min, zones 1 and 2) that end DONE with a Quick result through the relay limit, the same as on dev, and the safety processor's own ceiling is unchanged. See `docs/sim/ATCANDLE_STUDY.md` section 8.

Guard coverage under QUICK gains (G1QUICK, open, HIGH, 2026-12-24, host-simulated): when a kiln's autotune result is a QUICK (dwell-only) one (low Kp, Ti of thousands of seconds), a noisy-frozen thermocouple with the element heating is detected late: on a 300 C ramp up to about 2 h 45 min late (guard 3 at 8463 s, the kiln 771 C true; one-zone kiln 956 C), near 1150 C about 15 min later and about 30 C hotter than with nominal gains. Tube plants are not affected when the autotune stores a FULL result, as the tube plant of this harness does. They are affected like the others when it stores a QUICK result: tube0 with its own QUICK gains gives guard 3 at 8734 s (2 h 26 min) / 785 C and guard 1 at 10077 s (2 h 48 min) / 868 C. This weakness exists on dev today for every kiln that stores a QUICK result. The safety processor's own ceiling is unchanged. Pinned as a must-not-get-worse bound in `sim_tube_study`; see `docs/KNOWN_ISSUES.md` G1QUICK.
