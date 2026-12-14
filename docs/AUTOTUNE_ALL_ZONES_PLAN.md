# Autotune all zones: plan

Status: design only, nothing built. Reviewed against the code at `df3d8e379` (2026-12-13).

Owner input (2026-12-13):
- Should PID autotune run all zones at once on a large multi-zone kiln?
- "With single-zone tuning I'm sure it will never reach temp." Instead, heat all zones together, start every
  zone from the same gains, and use data near the top to find how much the zones differ. All zones always
  target the same temperature.
- Limit the heating rate. Candle a little past boiling for a while, then rise at a reasonable rate. Kiln
  furniture will be inside as a partial load.

Answer: add an all-zones mode beside the single-zone autotune, which stays. M1 (section 2) is the
primary candidate. The host simulation (section 7) decides between M1, the older open-loop method M2,
and today's one-zone-at-a-time method (ISO) before any engine work. It also decides whether the
coupling-matrix add-on (Phase B) is built at all. The owner's answers are in section 11.

Scope: the run is started and watched from the web UI only, with no new LCD screens (owner). The UART
bridge (13) and kilnlink (17) protocols do not change. Every temperature and rate the user sees or
enters follows the C/F unit setting. Storage and the API stay in °C.

## 1. What the code does today (verified)

- **One zone per run.** `s_at` has one `zone_index` and one heater, guard and settle state. STEP settles
  every zone at duty 0 for 180 s, then steps one zone while logging its peers (`zone_trace[3][1440]`,
  10 s samples, 0.1 C packing, PSRAM). A RELAY method (`autotune_engine_run_relay`) also exists:
  - single zone, centred on a fixed duty of 0.5 ± d
  - Ziegler-Nichols or Tyreus-Luyben gains only (SIMC is refused; there is no FOPDT model from Ku/Tu)
  - confirmed on the bench hardware on 2026-09-02 (firmware/KilnFW/docs/PID_EXPANSION_PLAN.md sec 3.6)
- **Start needs a rested kiln.** Every zone must drift at most 0.003 C/s and be no more than the
  minimum-rise margin above the coolest zone. N single-zone runs therefore need N cooldowns.
- **Budgets and detectors.** Each phase has a 4 h budget, and the whole-run cap is two settles plus the
  probe plus 4 h. In practice the settle detector is the absolute 0.003 C/s floor on 0.1 C-quantised
  50 s windows, and onset needs 0.009 C/s (comment in autotune_engine_internal.h). On a big kiln
  (tau of hours), a step from rest ends on the backstop, unsettled. Its cross cells then never persist,
  because they need a fit that is settled, converged and tau-consistent.
- **The owner's expectation holds.** Zones are sized to work together, so one zone alone tops out low.
  On the bench, zones 1 and 2 reach about 52 C alone, while all three together reach 108/88/72 C
  (`effective_k_dc()` comment in profile_feasibility.c). A single-zone step only measures near ambient.
  A single-zone target or relay run at working temperature is unreachable for a zone that needs its
  neighbours. S4 checks this on the big-kiln presets (section 7.4).
- **Isolated steps did not predict the all-zones hold on hardware.** The bench matrix (with the
  `model_k_dc` diagonal) under-predicts settled three-zone holds by 11/18/30% per row, flat over
  62-75 C. A per-row scalar fits all nine holds to about 2%
  (docs/audits/cplval75_coupling_verdict_2026-09-10.md sec 2). Holds at several temperatures are
  collinear in duty space (cond 730): they identify each row's total gain along the firing direction and
  nothing finer.
- **`model_k_dc` already has two meanings.**
  - Autotune writes the isolated step gain.
  - adaptive_tune (adaptive_tune_model.c) writes its learned dwell gain. That is the effective
    all-zones gain. It keeps the step's tau and re-derives SIMC.
  - Effect on a coupled kiln: over a few firings (at most 20% per move), Kp falls by up to the coupling
    ratio. `k_dc_ratio` (learned / isolated baseline) sits at about 1.6-2.3 when healthy, so the weak
    (0.7) and freeze (0.6) alerts only fire after a 60-75% power loss.
- **Consumers that assume `model_k_dc` is the solo gain.** Two consumers add the coupling row to it:
  - `effective_k_dc()` in profile_feasibility.c, with no provenance gate
  - s8_rate_guard_estimate.c, which uses k_dc plus the coupling sum, provenance-gated

  With an effective `model_k_dc`, both count the coupling twice. Feasibility then over-promises, and the
  suggested S8 threshold becomes looser. This already happens after adaptive_tune moves an isolated model.
- **Coupled feedforward.** It uses `G = diag(coupling_diag_k_dc) + coupling_coeff`, guarded by a
  MIXED_PROVENANCE refusal. When the guard refuses, it falls back to `(T_sp - T_amb)/k`, where k is
  `coupling_diag_k_dc` if that is set, else `model_k_dc`. The bench has `coupling_diag_k_dc = 0`, so the
  1x1 path runs.
- **SIMC** (pid_autotune.c): lambda = 3L, `Kc = tau/(K*4L) = 1/(4 k' L)`, `Ti = min(tau, 16L)`,
  `Td = L/2`.
  - On a big kiln (tau of hours, L of 1-5 min), Ti = 16L. The gains then depend only on k' (about P/C)
    and L, so isolated versus all-zones tuning changes them little. What does change is the feedforward,
    feasibility, the S8 basis and the aging baseline.
  - On the bench (tau about 270 s < 16L), Ti differs as well.
  - A 2026-09-02 sim campaign (PID_EXPANSION_PLAN.md sec 3.9) found SIMC from a cold empty-kiln step
    too weak at firing temperatures, while ZN/TL tracked. That result is extrapolated, not measured.
- **ramp_ident.c is a parked experiment.** Its header forbids wiring it into any control path: on
  well-tracked ramps it measures nothing. This plan does not use it.
- **sim_kiln couples by SOURCE only.** Power reaches zone i per unit of u_j, with the direct path's
  lag. Exchange on `T_j - T_i` was retired on 2026-09-10. Superposition is therefore exact, and the
  cross path has no extra lag: isolated and common-mode tests cannot disagree. **The sim cannot test the
  question until S1 adds an exchange mode.**
  - Already present: radiation, a three-node element/load/sensor model with `load_mass_mult` (soak and
    load), dead time, TC lag, noise, MAX31856 quantisation, relay lag, and the faults ELEMENT_DEAD,
    RELAY_WELDED, TC_DETACHED, TC_FROZEN and TC_OPEN.
  - It holds at most 3 zones, which equals `THERMO_CHANNEL_COUNT`.

## 2. Method

### 2.1 M1, primary candidate: common-mode tune at temperature

1. **Bring-up, through the normal firing machinery.** A built-in, RAM-only profile runs in the profile
   executor on every tuned zone. Ramp lock, thermal guards, the load cap, the mode gate and
   max_ramp all apply unchanged. Every zone runs its current gains; zones never tuned use the firmware
   default set, which is the same on every zone. adaptive_tune learning is suppressed for this run,
   because results are proposed, never applied. The schedule:
   - **Candle.** 80 C/h to 120 C, then hold 60 min to drive moisture out of bricks, shelves and posts.
     Skipped when every tuned zone is already above 120 C at start.
   - **Ramp.** At `min(150 C/h, every tuned zone's max_ramp_c_per_hr)`, up to `T_test`. There is no
     slow-down at 573 C.
   - **Defaults.** `T_test` is 85% of the kiln max temperature, which is the lowest tuned zone's
     `max_temp_c`. Every schedule value is editable in the start card (owner, section 11).
   - **Dwell at `T_test`** until every zone's duty is stationary: the mean delivered duty over
     consecutive 30 min windows moves less than 2%. Default 90 min minimum, 4 h maximum. If the
     maximum is reached first, the result is flagged "not soaked".

   `profile_feasibility` checks the schedule before heat. An unreachable `T_test` is refused, naming
   the zone and its reachable maximum.
2. **Balance.** The per-zone PID integrals settle each zone's own hold duty. Record the delivered duty
   `u_i` (after any load-cap deferral) over the last 30 min of the dwell. Then
   `K_i = (T_test - T_amb)/u_i` is the effective gain along the firing direction. A dwell is a DC-gain
   measurement (PID_EXPANSION_PLAN.md sec 5), with no asymptote to extrapolate. The balance factor
   `w_i = u_i / mean(u)` needs no new field: the feedforward `(T_sp - T_amb)/K_i` is exactly w_i times
   the common hold duty. This is the owner's "find how much they differ".
3. **Dynamics at temperature, two candidates (S4 picks one or both).**
   - **Climb estimate (no extra time).** During the ramp-locked part of the last ramp, the climb duty
     above the hold duty gives the initial slope: `k'_i = r / (u_i(T) - u_hold,i(T))`. This is a new
     pure function that averages over the tracked stretch. It is not ramp_ident. k' is about P/C and
     does not depend on losses. It includes the soak, which is exactly what `ff_climb` needs.
   - **Relay on the mean.** The engine takes over at dwell end. It drives `u_i = w_i*u_c`, with
     `u_c = u_hold,c ± d` on the mean of the tuned zones' temperatures. The relay is centred on the
     measured hold rather than 0.5, because an off-centre relay biases Ku.
     - Outputs: `Ku_c`, `Tu_c`, plus each zone's phase lag at `Tu_c`, which gives a per-zone L_i.
     - `Ku_c`, `Tu_c` and the climb k' give the incremental gain, tau and L. That is also a new pure
       function.
     - Do not use the secant `K_i` for this step. At 85% of max temperature, radiation puts the
       incremental gain well below the secant gain, and the relay sees the incremental plant.
     - On a big kiln Tu is about 4L, roughly 10-30 min, so 5 cycles take about 1-2.5 h.
     - **When the relay is skipped.** The result then takes L from the current value, and it is
       flagged. Two conditions skip it:
       - `T_test` is above the relay's setpoint headroom (`max_temp - 50 C`, or `0.25 × span` on small
         spans). On the bench this includes the 85% default: 68 C is above its 60 C relay maximum.
       - `d = min(0.35, 1 - u_hold, u_hold)` is below 0.05, which happens when the hold duty at
         `T_test` is near 0 or near 1.
4. **Result per zone.**
   - Model: `K_i`, `tau_i`, `L_i`.
   - Gains: per-zone SIMC on that model, `Kp = 1/(4 k'_i L_i)` with `Ti = min(tau_inc, 16 L_i)`, or TL
     from `Ku_i = w_i*Ku_c`; S4 decides.
   - A user abort or time-out after the dwell still yields the Quick result: K from the dwell, tau from
     the climb, and L from the relay if it ran, otherwise the current value. That result is flagged.

**Run time, big kiln (1300 C max, so T_test = 1105 C; tau 2-4 h):**

| Step | Time |
|---|---|
| Candle (to 120 C at 80 C/h, hold 60 min) | about 2.3 h |
| Ramp, 120 to 1105 C at 150 C/h | about 6.6 h, plus 0.5-1.5 h if the kiln cannot hold 150 C/h near the top |
| Dwell | 1.5-4 h |
| Relay | 1-2.5 h |
| **Total** | **about 11.5-17 h, then one cooldown** |

The upper end exceeds the 16 h cap. The estimate uses the dwell maximum and the stretch that the
feasibility check predicts. When the estimate is over the cap, the start card offers a lower `T_test`,
a shorter dwell maximum, or skipping the relay, instead of only refusing.

ISO by comparison is N × (at least 4 h + about 1 day of cooldown), and it is unsettled on such a kiln.

**What 85% changes elsewhere:**
- **Hold duty is high.** Weak zones are more likely to be refused before heat by the feasibility check
  (reachable maximum named), or aborted mid-run by the full-duty-lag rule (section 4).
- **The load cap binds more often,** because `sum u` is larger at the hold.
- **Supply drift and radiation are larger,** which matters for Phase B.
- **The guard margin is about 15% of the span:** 195 C on a 1300 C kiln, but only 12 C on the bench.
  Dwell-entry overshoot (bench history about 5 C) stays below guard 5 there. The start card warns when
  `T_test` is within 50 C of the kiln max temperature.
- **The Pico ceilings are never needed.** `T_test` cannot exceed the kiln max temperature, which sits at
  or below the Pico abs_max. The Pico ceilings stay the backstop only.

**Tuning load.** The result describes the kiln as it was loaded, which per the owner is furniture, a
partial load. adaptive_tune later moves K toward the real ware load from firing dwells. It does not
correct tau, and on a big kiln Ti is set by L anyway. S4 reports the sensitivity: tuned with furniture,
then fired empty, with furniture, and full.

### 2.2 M2, sim arm only: open-loop balanced step from rest

This is the previous draft's Phase A:

1. 15% probe on all zones
2. per-zone duties `u_i = (T_A - T_i0)/K_i` aimed at an equal temperature
3. a per-zone FOPDT fit

It needs no closed loop in the engine, but it is weak on a big kiln:

- the 600 s probe extrapolates K about 10x, so the balance is a guess
- an open-loop settle from cold takes about 3 tau_local, which exceeds any sane cap

It stays an S4 arm and is built only if it beats M1.

### 2.3 Phase B, optional coupling matrix (build only if the S4 build gate passes)

Start from the M1 dwell. Freeze every duty at `u_hold` (open loop), then bump one zone at a time upward
by `D_k = R/K_k`. Findings from review:

- **Safe bound.** The self-rise per bump is `R*g_kk/K_k <= R`, because `g_kk <= K_k`. On the bench
  matrix it is about 0.45-0.65 R, and lower again under radiation (incremental gain is below secant
  gain). The cumulative rise of zone i is about `R * sum_k g_ik/K_k`, which is 0.9-1.2 R on the bench
  matrix, not 2R. Refuse at start unless `T_test + N*R <= max_temp - h`, where h is the relay headroom
  (50 C, or `0.25 Ã— span` on small spans). Guard 5 stays the backstop. At 1105 C on a 1300 C kiln, with
  R = 15 C, the peak is 1150 C against a 1250 C limit. On the bench, Full needs its own lower `T_test`
  (at most about 50 C with R = 3 C); the 85% default leaves no room.
- **Up-only bumps** keep every zone monotone, so the step-guard semantics hold. Down-bumps would trip
  guard 2.
- **No per-bump settle wait.** A 5-10 C bump on a big kiln never reaches the 0.009 C/s onset slope, and
  the 0.003 C/s settle floor is met at once, so neither detector works. Instead, run fixed segments of
  about 2 tau_local each, then make one joint multi-input FOPDT fit per zone over all segments, with a
  per-zone drift term. This keeps the whole Phase B record (PSRAM, decimated to 30 s).
- **Supply drift.** Open loop at temperature is exposed to mains drift. P scales with V², so a 2% sag
  is about 4% power, or about 15-20 C at 800 C, which is larger than the bumps. S1 models this. S2
  sizes R against it. Where a zone has a CT channel, the fit uses the measured power `u*(I/I_ref)^2` as
  its input.
- **Secant map.** Row-scale `G_sec = diag(s) G_inc`, with `s_i = ΔT_i/(G_inc u_hold)_i`. This is exact
  at `T_test` along the firing direction and keeps the cross ratios. The bench per-row scalar result
  supports this shape. S2 reports the error at `T_test` ± 200 C. Before the matrix is offered, require
  `cond(G_sec) < 1e4` and `adaptive_tune_matrix_plausible()`, which is `static` today: expose it.
- **Rejected:** simultaneous equal steps (one direction gives N equations for N² unknowns), doublets
  (they trip guard 2), and PRBS (days of runtime, and no fitter exists).

## 3. Run sequence and engine changes

- **Orchestrator.** `autotune_engine_run_all(t_test_c, scope /*QUICK|FULL*/, err, cap)`.
  - Sequence: it starts the built-in profile through the profile executor's normal start, watches it,
    reads the dwell duties, then starts the relay (and Phase B for FULL) on the same zones.
  - Locks: profile executor calls are made without `s_at.lock` held, keeping the existing lock order
    (s_exec before s_at) and the pre-lock snapshot pattern.
  - Hand-over: the relay must start within a few seconds of the dwell end, through a hand-over entry
    that skips the rested check but keeps every other refusal. If another claimant wins the zones in
    that gap, the run ends with the Quick result.
  - The single-zone entry points keep their behaviour.
- **Tuned set.** Zones that are heaters, have relays, have exactly one TC (J7 allowed), and run PID or
  PID_FUZZY. The start screen excludes, with reasons:
  - on/off zones
  - monitor-only aux zones (their TC is still logged)
  - OFF and BANGBANG zones

  Refuse the run if fewer than 2 zones qualify.
- **States.** Reuse the existing states, which the UI already names (zones page, main page, the
  wizard's busy check):
  - bring-up shows as the firing
  - the relay uses RELAY_APPROACH (a short re-centre) and RELAY_CYCLING
  - Phase B uses STEPPING

  Add the fields `scope`, `az_phase {BRINGUP, DWELL, RELAY, BUMP}` and `bump_index`.
  `is_active_on_zone(z)` is true for every tuned zone from hand-over on.
- **Per-zone runtime.** Move the heater, guard, element-proof, death-check, onset/peak-slope,
  `blocked_during_measure`, `cycles_reported` and baseline fields into `s_at.zr[MAX31856_CHANNEL_COUNT]`.
  Single-zone runs use `zr[zone_index]` and must stay bit-identical (E1 golden).
- **Relays and load cap.** One combined relay-mask command per tick, with `relay_authority_zone_blocked()`
  per zone. When `max_simultaneous_relays` is below the tuned count, phase-offset each zone's window by
  cumulative duty (`offset_k = W*sum_{j<k} u_j`, through `heater_output_seed_phase()`, re-seeded when
  duties change). That keeps at most `ceil(sum u)` relays on. Fixed offsets of `i*W/N` do not guarantee
  this. Refuse the relay or Phase B if `sum u` at the high branch exceeds the cap. Never defer duty
  silently during identification, because the fit's input would be wrong.
- **Trace.** The relay fits in today's 1440-sample segment. Phase B keeps its whole record in PSRAM,
  decimated. Add the per-zone duty and a segment marker to `trace.csv`. The internal RAM floor (8 KB)
  is unaffected.
- **Budgets.** The bring-up is bounded by its schedule plus the dwell cap. The relay uses
  `AUTOTUNE_RELAY_CYCLE_MAX_S`. Each Phase B segment is about 2 tau, capped at 3 h. Status shows the
  estimated remaining time. The whole-run cap is 16 h (owner); the start is refused when the
  estimate exceeds it (section 2.1).
- **Stack.** Task stays 4608 B on PSRAM; fits run one at a time; the per-task stack-budget check stays
  green. Persistence goes only through the flash worker or the Accept caller's stack.

## 4. Safety and abort

- **Nothing is loosened.** The Pico ceilings, S-trips and every thermal guard stay as they are. During
  bring-up, the firing's own guards and supervision apply unchanged. During the relay and Phase B, each
  tuned zone has its own guard state: the relay method's setpoint semantics for the relay, the step
  semantics for the bumps.
- **Abort all.** Any guard trip on any zone aborts the run and forces every tuned relay off, with the
  existing escalation. A guard trip offers no result.
- **Start refusals.** All are checked before heat, and each names the zone.
  - the existing begin-run checks for every zone: relay mask, heat blocked or E-stop, OTA/update,
    current sweep, mode gate, external-write reservation
  - every tuned zone below `T_test - 100 C`
  - `T_test` at most the kiln max temperature, the lowest tuned zone's `max_temp_c` (owner). The limit
    is not the Pico shutdown ceiling. For FULL, the Phase B margin in section 2.3 also applies.
  - the run-time estimate within the 16 h cap
  - feasibility of the built-in schedule
  - the load cap, as in section 3
- **Climb rate.** The bring-up ramp is rate-limited by the schedule. Before start, check that the ramp
  rate stays below the active Pico S8 threshold with margin.
- **Weak or dead element.** With every zone on, a dead zone still warms from its neighbours, so guards
  1 and 2 may stay silent.
  - Bring-up and dwell: abort when a zone's PID output sits at 1.0 for more than 15 min while the zone
    lags the setpoint by more than the ramp-lock band. The message names the zone and says "element weak
    or dead, or TC out of place".
  - Relay: the same rule on `u_i`.
  - Phase B: the running-peak death check on the bumped zone only. Frozen peers use a drift-tolerant
    absolute floor, because they can sag a few degrees with mains.
  - Where configured, per-zone CT current confirms the zone. A detached TC that reads low also drives
    its zone to full duty: the same abort applies, with the Pico all-TC over-temperature check as the
    backstop.
- **Attribution.** In co-heated phases, a per-zone trip may come from a neighbour's failure. The
  message says "zone i or a neighbour". Blocking the named zone is fail-safe.
- **Mid-run.**
  - **Profile starts.** Any profile start is refused while an all-zones run is active. This is a new
    board-wide check: today's check covers only the profile's own zones, so a profile naming only
    non-tuned zones would pass.
  - **Writes.** Relay and zone writes return 409 through the mode gate.
  - **Blocked heat.** A Pico trip or heat block while measuring sets `blocked_during_measure` and
    aborts.
  - **Sensors.** TC open or frozen trips guard 6 or 7 and aborts.
- **Vents, fans and aux outputs** are OFF by default, because a vent that changes state changes the
  plant. A start-card option leaves them on their normal rules (owner). Then:
  - they count toward the load cap as in a firing
  - each state change is a trace segment marker
  - a change during the dwell restarts the stationarity window
  - the result is flagged "taken with aux outputs on"
- **Reboot.** The run state is RAM-only, so the engine comes back IDLE with relays off and nothing
  persisted. Verify in E3 that the bring-up profile cannot resume on its own; if it can, it must not
  hand over. There is no resume in v1.
- **S8.** Accept never writes the Pico S8 threshold. The suggestion uses the corrected basis from
  section 5.

## 5. What gets persisted (on Accept only)

- **All-or-nothing for the set.** Use `_no_save` setters, then one save, for every tuned zone:
  - model, gains, fit context (`fit_temp_c = T_test`)
  - `autotune_baseline_k_dc = K_i`
  - the C6 adaptive enable
  - FULL only: `coupling_diag_k_dc` and every cell, with its tau and L

  `ack_unsettled` and `adopt_ceiling` apply to the set. Coupling cells are not persisted at finalize
  for this mode, so a refused Accept leaves no half matrix behind. The single-zone path is unchanged.
- **`model_k_dc` becomes the effective gain.** This is a technical decision, not an owner question:
  adaptive_tune already writes the effective gain there, so autotune must write the same quantity for
  the aging ratio and the adaptive bounds to compare like with like. A profile that drives one zone
  alone then gets low feedforward. That is the safe direction, and the integral term covers it.
- **Consumer basis fix (C1).** It lands before E5 and fixes today's adaptive double count too.
  - New field `model_source`: 0 unknown, 1 isolated step, 2 effective. Set it to 2 for an all-zones
    accept and for every adaptive_tune model write.
  - `effective_k_dc()` and the S8 estimate add the coupling row only when `model_source == 1`.
- **Coupling provenance.** Add `coupling_source` (same codes) and `coupling_t_op_c`.
  - QUICK leaves any existing matrix alone.
  - A later single-zone accept writes that zone's model and gains only, with `model_source = 1`, and
    leaves the matrix alone.
- **Migration.** `ZONES_CFG_VERSION` 27 -> 28 through the migration chain. Existing models get 1 if
  autotune-accepted (`tuning_valid`), else 0. Backup export/import and `/api/zones` carry the new
  fields.

## 6. HTTP, web UI, wizard, LCD

- **API.**
  - `POST /api/autotune/start`: add `scope=all_quick|all_full`, plus `t_test_c` and the candle and
    rate settings, all in °C on the wire.
  - `GET /api/autotune`: add `scope`, `az_phase`, `bump_index`/`bump_count`, `est_remaining_s`, and
    `zones[]` (per zone: actual, duty, `w_i`, model, gains, confidence flags, `excluded_reason`). The
    legacy single-zone fields describe the first tuned zone.
  - `GET /api/autotune/matrix`: add `source` and `t_op_c`.
  - `POST /api/autotune/accept`: accepts the whole set.
  - `trace.csv`: one column per tuned zone, plus `duty_z*` and `segment`.
  - Refusals name the zone and format temperatures with `unit_pref`.
- **Zones page.** Add an "Autotune all zones" card:
  - included zones, and excluded zones with reasons
  - Quick or Full
  - `T_test`, candle temperature and time, and the rate cap, all in the user's unit
  - the estimate shown at start
  - the "leave vents/fans/aux on normal rules" option (default off)
  - the note "every element heats together like a firing; furniture only, no ware"
  - one status row per zone, Abort, the results with `w_i` and the gains, the matrix (Full), and
    Accept all

  Also fix the stale coupling-matrix hint "Not persisted or used by the controller".
- **Wizard step 10.** On kilns with 2 or more heater zones, recommend all zones, and keep single-zone
  for re-tuning one zone.
- **LCD.** No new screens. Regression checks only:
  - screen_idle stays awake
  - the `ui_page_temperature` relay-refusal text appears for every claimed relay
  - the run state still shows while the bring-up runs as a firing

## 7. Simulation plan (before any engine code)

Everything runs on the host. The harnesses build through `build_host_tests.ps1`; the pass/fail suites
are TEST_CHECK executables. These sims have been wrong in both directions on magnitudes before
(PID_EXPANSION_PLAN.md sec 4). Use S4 for mechanism and ranking, and V1/V2 for magnitudes.

### 7.1 Plant (S1: test/sim_plant.c, `sim_kiln`)

- **Coupling and disturbances.**
  - `coupling_mode`: SOURCE stays the default and bit-identical. EXCHANGE adds
    `exchange_w_per_c[i][j]` on `T_j - T_i`.
  - per-zone extra lid/top loss
  - a supply-power random walk, ±2% at 1 h scale
  - an `ELEMENT_WEAK(fraction)` fault
- **Ground truth.**
  - `sim_kiln_steady_state()` (Newton)
  - secant and incremental G at a hold (finite difference)
  - the local linearisation (tau, L) at `T_test`
- **Presets.**
  - bench: the measured matrix, as SOURCE and as an EXCHANGE fit, with `T_test` of 68 C (the 85%
    default, relay skipped) and 55 C (relay runs)
  - big kiln: three-node with soak, tau 2-4 h, L 60-300 s plus TC sheath lag, 1300 C max,
    `T_test` 1105 C (85%), radiation share at `T_test` of 30% or 60%
  - underpowered top: full power cannot hold 150 C/h above 1000 C (stretch, run-time estimate)
  - coupling: weak, medium or strong
  - uneven power: one zone at 70%
  - top zone with ×1.5 loss
  - unequal dead times: ×3 on one zone
  - load (`load_mass_mult`): empty 1×, furniture 1.5×, full 3×

### 7.2 Identification as pure production functions (S2a: M1 and M2; S2b: Phase B)

Put the functions in `drivers/control/autotune_allzones_ident.c`:

- dwell stationarity and `K_i`/`w_i`
- the climb tau
- the relay-on-mean fit, centred on the hold
- Ku/Tu + K -> FOPDT
- per-zone phase lag -> L_i
- the M2 balance and fit
- the Phase B joint fit and row scaling

Test them in `test_autotune_allzones_ident.c` against scripted `sim_kiln` runs, with at least 5 noise
seeds, 0.3 C noise, quantisation and supply drift. Report the seed spread with every number.

| Check | Gate |
|---|---|
| `K_i` vs ground-truth secant along the balanced direction (soaked preset) | <= 5%; unsoaked reported |
| `w_i` | <= 3% |
| `L_i` | <= max(30 s, 25%) |
| tau from climb or relay vs local linearisation | <= 25% (describing-function error), reported |
| Phase B cells >= 20% of the diagonal / smaller cells | <= 15% relative / <= 0.05 × diagonal |
| Phase B `G_sec u_hold` vs `dT` | <= 1 C at `T_test`; error at ± 200 C reported |

The sensitivity sweep (noise, supply drift, R) picks the default R.

### 7.3 Closed-loop firing evaluator (S3: `test/sim_firing_eval.c/.h`)

An N-zone loop built from the real `pid.c`, `heater_output.c`, `zone_coupling_solve.c` and
`profile_executor_feedforward.c`, following the `sim_credibility_gate_closedloop.c` fakes. It takes the
feedforward path the firmware would take. The profile is 150 C/h to 600 C with a 30 min hold, then
300 C/h to the peak (bench: 60 C scaled; big kiln: 1000 C and 1220 C, around `T_test`) with a 15 min hold. Metrics, from
`firing_score.c` plus additions:

- reaches peak (y/n) and time to peak
- dwell-entry overshoot
- ramp RMS
- zone spread on ramp and on hold
- settling time to ±2 C
- relay cycles
- energy

### 7.4 Decision gate (S4: `test/sim_autotune_ab.c`, run and check scripts)

- **Arms.** Every arm's outcome is mapped to the config the firmware would hold, then fired in S3.
  - ISO: today's math and persist gates, with the simulated cooldowns counted
  - M1-SIMC, M1-TL, M1 without the relay (climb tau only)
  - M1+B
  - M2
- **The owner's claim, checked explicitly.** For ISO on every big-kiln preset, report:
  - whether each step settles inside 4 h
  - whether each zone alone can reach `T_test` (solo `g_ii >= T_test - T_amb`)
  - whether single-zone target or relay at `T_test` is refused
  - how the resulting unsettled config fires
- **M1 passes against ISO, per scenario**, where "s" is the seed spread:

  | Metric | Allowed |
  |---|---|
  | Overshoot | <= ISO + max(0.5 C, s) |
  | Ramp RMS | <= ISO + 10% |
  | Spread | <= ISO + max(0.5 C, s) |
  | Relay cycles | <= ISO + 10% |
  | Tuning wall time | <= 50% of ISO |
  | Reaching peak | wherever ISO does |

  The gate also picks the gain rule, and whether the relay step is kept.
- **Falsifiability.**
  - **Negative control:** on the weak-coupling, equal-power preset, M1 and ISO must agree within s on
    every firing metric. If M1 "wins" there, the evaluator is biased and the gate is void.
  - **Adversarial preset:** unequal dead times are reported, and M1 must trip no guard.
- **Phase B build gate.** M1+B must beat M1 by more than s on spread or overshoot in the
  strong-coupling presets. Otherwise Phase B is not built (E4 dropped).
- **Load sensitivity.** M1 tuned with furniture, then fired empty, with furniture and full, compared
  with ISO on the same loads.
- **Outputs.** `docs/audits/autotune_all_zones_sim_<date>.md`. Numbers above the measured bench range
  are labelled extrapolation. `check_sim_autotune_ab.ps1` runs a fixed 4-scenario subset fast enough
  for `-Fast`.

### 7.5 Engine-in-the-loop (`test/sim_autotune_engine.c`; E2 builds it, E3/E4 add cases)

It includes the real `autotune_engine*.c`, with the stubs extracted into
`autotune_engine_host_stubs.h`. `MAX31856_read_all` reads from `sim_kiln`. Relay writes pass through the
real `heater_output.c`. The tick is fake, and the profile executor is faked at its start, status and
stop API. TEST_CHECK cases:

1. A single-zone STEP and target run match the golden captured before E1, bit-identical.
2. M1 Quick and Full meet the 7.2 gates on each preset through the real state machine.
3. Hand-over: the relay starts within 5 s of the dwell end. A claimant wins the gap: the run ends with
   the Quick result.
4. A dead element in zone 1 aborts with "zone 1 ... element weak or dead", relays off, nothing
   persisted. At 50% weak, the run completes, or `T_test` is refused with the reachable maximum.
5. An element dies mid-relay, and mid-bump: abort, with the per-zone block as specified.
6. TC open, frozen or detached mid-run: guard 6/7 abort, or the full-duty-lag abort.
7. On/off and monitor-only aux zones are excluded with reasons, their relays are never written, and the
   aux TC is logged.
8. A J7 zone is tuned; the Pico link drops: sensor-invalid abort.
9. A profile start mid-run, on a tuned zone and on a non-tuned-only profile, is refused and the run
   continues.
10. A user abort in each phase: relays off within 1 tick and no persist. After the dwell, the Quick
    result is offered.
11. A Pico trip or heat block while measuring: `blocked_during_measure` aborts, no result.
12. Reboot: the engine is IDLE, no hand-over, nothing persisted.
13. `T_test` above the kiln max temperature, or a run-time estimate over 16 h, is refused before heat.
    At 85% on the bench, the relay is skipped and the result is flagged. A forced misprediction in
    Phase B trips guard 5.
14. Load cap below the zone count: cumulative-duty offsets never exceed the cap and deliver duty within
    1%. A `sum u` over the cap is refused.
15. An update while running is refused; a start during an update is refused.
16. Unit F: every refusal and abort temperature appears in F.
17. Accept with an injected persist failure on zone 2 commits nothing.
18. A single-zone accept after an all-zones accept leaves the matrix untouched and sets
    `model_source = 1`.
19. Aux-on option: aux relays follow their rules, a change during the dwell restarts the window, and
    the result is flagged. With the option off, aux relays are never written.

## 8. Bench and kiln validation (needs an owner go-ahead; current grant is web/backend only, heaters unplugged)

- **V1, bench (4 W fixture, 80 C max).** Run M1 at the 85% default (68 C, relay skipped), then at
  55 C so the relay runs. Compare each `K_i` with the cplval75
  settled hold points at the same rise (logs/coupling/cplval75_20260910_settled_hold_points.tsv,
  ambient-corrected): within 5%. Then fire one standard bench profile with the accepted set: no worse
  than the S4 bars against the last recorded firing of that profile.
- **V2, kiln.** Quick first at a modest `T_test` (about 300 C), then at the working `T_test`, then one
  ordinary firing compared with the previous firing record (overshoot, spread, ramp error). Watch
  `k_dc_ratio` over the next firings: it should stay near 1.

## 9. Work packages

Each package is one Sonnet agent and lands on dev with targeted checks. Every new check is
negative-tested with `tools/negtest.ps1`. **E-packages start only after S4 passes, except C1.**

| WP | Content | Acceptance | Negtest target |
|---|---|---|---|
| C1 | `model_source` field + migration 27->28 + backup/API; adaptive write sets 2; feasibility and S8 add the coupling row only for source 1 | migration and backup host tests; feasibility and S8 tests for each source | force source 1 on an effective model -> double-count test fails |
| S1 | EXCHANGE mode, lid loss, supply walk, `ELEMENT_WEAK`, ground-truth helpers, presets; `test_sim_kiln.c` cases | SOURCE path bit-identical; exchange conserves energy at equilibrium; ground truth matches a long-run finite difference within 1% | flip the exchange sign; perturb SOURCE -> pinned test fails |
| S2a | M1 and M2 pure functions + tests | 7.2 M1 gates | drop the hold centring; use commanded instead of delivered duty -> gates fail |
| S2b | Phase B joint fit, row scaling, plausibility export + tests | 7.2 Phase B gates | drop the drift term; swap row/column -> gates fail |
| S3 | `sim_firing_eval.c/.h` | reproduces `sim_wide_temp_sweep` on its config within float noise; FF path matches the provenance gate | force the 1x1 path -> selection test fails |
| S4 | A/B harness, run/check scripts, audit doc | verdict printed with its exit code; negative control passes | relax a bar, or make the negative control show a win -> check fails on a doctored CSV |
| E1 | `s_at` per-zone runtime refactor | prestart tests pass; golden unchanged; stack budget green | mis-index `zr[]` -> prestart tests fail |
| E2 | engine-in-the-loop harness + stub extraction + golden | golden stable over 3 runs | perturb the fit input -> golden fails |
| E3 | M1 orchestrator: built-in profile, dwell read, hand-over, relay on the mean, full-duty-lag abort, board-wide profile refusal, cumulative-duty offsets | 7.5 cases 2 (Quick), 3-4, 6-16, 19 | remove the board-wide profile refusal -> case 9 fails |
| E4 | Phase B (only if the build gate passes) | 7.5 cases 2 (Full), 5, 13 | drop the drift term -> accuracy fails |
| E5 | batched atomic Accept, coupling not persisted at finalize for this mode, single-after-all rule | 7.5 cases 17-18 | non-atomic write -> case 17 fails |
| E6 | HTTP (start/status/matrix/accept/trace.csv, 409s, units) | `test_dashboard_autotune_http_*` extended | drop the mode-gate check -> 409 test fails |
| E7 | zones-page card, wizard step 10, stale coupling hint | JS tests (`test_autotune_poll_gating.js` pattern); UI sweep green | break the `az_phase` parse -> JS test fails |
| E8 | LCD regressions | host tests of those predicates | make `is_active_on_zone` single-zone -> refusal test fails |
| E9 | ROADMAP row, `PID_CONTROL.md`, `autotune_engine.h` header, this plan pruned | doc checks green | n/a |

## 10. Decided in this plan (not owner questions)

- `model_k_dc` is the effective gain, with `model_source` (section 5).
- Accept is all-or-nothing for the set.
- A user abort or time-out after the dwell offers the Quick result. A guard trip offers nothing.
- No resume after a reboot in v1.
- Under a load cap, the plan uses cumulative-duty offsets during identification and refuses when
  `sum u` exceeds the cap. It never defers silently.
- A single-zone re-tune writes that zone only and leaves the matrix.

## 11. Owner decisions 2026-12-13

1. **`T_test`.** Default 85% of the kiln max temperature, which is the lowest tuned zone's
   `max_temp_c`. Editable. Refused above the kiln max temperature, which is not the Pico shutdown
   ceiling. The 85% consequences are in section 2.1.
2. **Warm-up.**
   - candle at 80 C/h to 120 C, hold 60 min
   - then 150 C/h, or the slowest tuned zone's max_ramp if lower
   - no slow-down at 573 C
   - all values editable
3. **Run cap.** 16 h. The estimate is shown at start, and the run is refused when the estimate is over
   the cap.
4. **Full mode (coupling matrix)** is built only if the S4 build gate proves it.
5. **Vents, fans and aux outputs.** Optional, default off. A start-card option leaves them on their
   normal rules, and the result is then flagged.
6. **If S4 shows only a time or reach-temperature win,** proceed, provided no firing metric is worse
   than ISO beyond the seed spread.

No owner questions are open.
