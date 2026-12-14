# Autotune all zones: plan

Status: design only, nothing built. Owner question (2026-12-13): on a large multi-zone kiln, should PID
autotune run all zones at once instead of one at a time? Answer: yes, as a new mode beside the existing
single-zone autotune, which stays. Validate the method in the host simulation (section 7) before any
engine work. Section 9 lists the work packages. Section 10 lists the owner questions, each with a
recommendation.

Scope limits: the run is started and watched from the web UI only. There are no new LCD screens (owner,
2026-12-13). The LCD work is limited to keeping today's behaviour correct while an all-zones run is
active (section 6.4). The UART bridge protocol (13) and kilnlink (17) do not change.

## 1. What the code does today (evidence)

- One zone per run. `s_at` (autotune_engine_internal.h) has one `zone_index`, one `heater_state`/
  `guard_state`, and one set of element-proof and settle-detector fields. The STEP method settles
  every zone at duty 0 for 180 s, then steps one zone. The other zones stay at duty 0 and their
  temperatures are logged (`zone_trace[3][1440]`, 10 s samples, PSRAM).
- On a valid fit, `autotune_finalize_fit()` fits each peer trace against the same duty step. That
  fills one column of the coupling matrix (`coupling_coeff[affected][stepped]`). The cells persist
  through the flash worker only when the direct fit is settled AND converged AND tau-consistent.
  Accept writes the zone's model (`model_k_dc/tau/L`), its gains (SIMC from that model),
  `coupling_diag_k_dc`, the fit context and `autotune_baseline_k_dc`. On the first accepted model it
  also enables adaptive_tune (C6).
- Start requires a rested kiln. `check_thermal_readiness_locked()` refuses if any zone is drifting
  faster than 0.003 C/s, or sits more than about 15% of span above the coolest zone. So N runs need
  N cooldowns to ambient.
- Phase budget is 4 h (`AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S`). A big kiln whose tau runs to hours
  ends on the backstop, unsettled. Its cross cells then never persist, and the matrix stays
  incomplete.
- The coupled feedforward (`zone_coupling_solve_hold/_climb`) solves `G u = dT` with
  `G = diag(coupling_diag_k_dc) + coupling_coeff`. The provenance gate (MIXED_PROVENANCE) refuses a
  matrix with a missing diagonal. When the gate refuses, or a zone has no qualifying neighbours, the
  1x1 formula `(T_sp - T_amb) / model_k_dc` is used.
- Bench matrix, measured 2026-09-02 (firmware/KilnFW/docs/PID_EXPANSION_PLAN.md sec 3.2,
  `[affected][stepped]`):
  `[[38.1, 27.3, 21.7], [14.3, 35.9, 22.2], [8.3, 12.4, 35.3]]`. The row sums (87.2, 72.4, 56.1) are
  1.6-2.3x the diagonal. When every zone fires together, each zone sees about twice its isolated
  static gain. If the coupled solve falls back to 1x1 with the isolated K, the feedforward asks for
  about 2x the hold duty.
- adaptive_tune learns K_dc from firing dwells in which all zones are driven together, so it learns
  the effective gain. It bounds drift, and judges element aging (`k_dc_ratio`, freeze below 0.6,
  weak below 0.7), against `autotune_baseline_k_dc`, which today is the isolated gain. The baseline
  and the learner therefore measure different quantities.
- `sim_kiln` (test/sim_plant.h) couples zones by additive SOURCE gain: power into zone i per unit of
  zone j's duty. It has no heat flow on `T_j - T_i`; the exchange model was retired 2026-09-10 to
  match the firmware's model class. In this sim, an isolated test and a common-mode test measure
  the same self gain by construction. **The sim cannot test the owner's question until an exchange
  mode is added (WP S1).**

### 1.1 The coordinator's analysis, checked

| Claim | Verdict |
|---|---|
| Isolated tuning measures the wrong plant | **Partly.** For a linear plant, N isolated steps with peer logging identify the full G exactly (superposition), and the common-mode gain is the row sum. What goes wrong is using the diagonal alone: SIMC, the 1x1 feedforward fallback, feasibility, the adaptive baseline and the aging ratio. On big kilns the matrix is often incomplete (persist gate, 4 h budget), so the diagonal-only path is what runs. |
| SIMC gains come out too aggressive | **Smaller than claimed.** SIMC with lambda = 3L gives `Kp = tau/(K*4L) = 1/(4 k' L)`, where `k' = K/tau` is the initial slope, about P/C. Neighbour help arrives through a cross path with extra dead time and lag, so isolated and common-mode steps share the initial slope, and Kp barely changes. `Ki = Kp/min(tau, 16L)` differs only while `tau < 16L`, and the common-mode tau is the larger one. The bigger effect is feedforward over-duty. Section 7 has to quantify both effects. |
| N multi-hour runs plus cooldowns | **Confirmed, and worse.** The rested-kiln check means one cooldown per zone; on a big kiln that is a day each. |
| Data near ambient, gains matter hot | **Partly.** k' and L are fairly insensitive to temperature, and Kp depends on them. K_dc and tau fall with radiation, which moves the feedforward and Ki. Phase B below measures at temperature. |
| Simultaneous identical steps cannot separate self gain from cross gain | **Confirmed.** One input direction gives N steady-state equations for N^2 unknowns (section 2.3). |

## 2. Method

Phase A is a balanced common-mode step from a rested kiln. Phase B, optional, is an open-loop
ascending staircase at the operating temperature. Together they take one heat-up and one cooldown.

### 2.1 Phase A: balanced common-mode step (the "Quick" result)

1. **Rest check.** SETTLING at duty 0 for 180 s, same readiness check as today, applied to every tuned
   zone.
2. **Probe.** Every tuned zone runs at duty 0.15 together, for up to 600 s. The probe ends early when
   the gain estimate converges, as today. Fit a rough `K_i`, `tau_i` per zone with
   `pid_autotune_fit_fopdt`. These numbers are already common-mode-ish.
3. **Re-settle** for 180 s. This keeps the existing target-mode bias, which is documented; the sim
   measures it.
4. **Identify.** Each zone gets its own duty, `u_i = (T_A - T_i0) / K_i`, so that all zones aim at the
   same `T_A`. The run is refused, naming the zone and its reachable maximum, if any `u_i > 1`.
   Same-duty steps were rejected: in a firing the controllers keep zones at equal temperature, and
   equal duties would measure inter-zone flow that a firing never has.
5. **Fit.** Fit a FOPDT per zone on `T_i(t) - T_i0` against `u_i`. This gives
   `K_i^A = (G u)_i / u_i`, the effective gain along the balanced firing direction. It applies the
   same settled, converged and tau-consistent flags and the same (B)/(C0)/(C) refusals as today. The
   (C) reachability check uses the row sums directly.

Phase A alone is a complete tuning: effective per-zone model plus gains. It does not produce the
coupling matrix. When no measured matrix exists, the 1x1 fallback runs with the effective K, which
is correct for balanced duties.

### 2.2 Phase B: open-loop ascending staircase at temperature (the "Full" result)

Phase A ends at an open-loop equilibrium near `T_A`, so no PID hold is needed. Each zone k in turn
gets a bump: its duty rises by `D_k = R / K_k^A` (default rise R = 15 C, scaled with the existing
`autotune_scale_threshold_c` logic). Every other duty stays frozen. The next bump starts once the
bumped zone's settle detector fires AND every peer's trailing slope is below
`SETTLE_ABS_SLOPE_FLOOR_C_PER_S`, or when the per-bump budget runs out (5 x tau estimate, capped).

The decision is **open loop, ascending, no return to the hold**:

- Holding the neighbours closed-loop would cancel their temperature response, because their
  controllers back off their duty. The cross gain would then have to be read from duty signals,
  which is closed-loop identification: biased by the controller and needing persistent excitation.
- With only upward bumps, every zone's temperature stays monotone non-decreasing for the whole run.
  The existing step-guard semantics stay valid unchanged: ceiling-placeholder setpoint, the
  element-proven latch, and the running-peak death check that stands in for guard 2. Down-bumps or
  doublets would trip guard 2 (falling at more than 1 C/min while heating), or need new guard
  semantics. This is the main reason for choosing up-bumps.
- No return periods means N settles instead of 2N.
- Cost: every zone ends about `R * (row sum / diagonal)` above `T_A`, around 2R on the bench matrix.
  So `T_A = T_op - 2R`, and `T_op` must leave headroom to the ceiling (section 4).

Identification for column k, using the asymptotes extrapolated by the same peer-fit loop
`autotune_finalize_fit()` already runs:
`g_k = (T^(k) - T^(k-1)) / D_k`. Each cell also stores tau and L, exactly like today's coupling
cells. After N bumps the incremental matrix `G_inc` (at T_op) is complete.

Feedforward uses an absolute model, while the bumps measure incremental gain, which is lower than
secant gain under radiation. Make the two consistent by row-scaling to the measured hold:
`G_sec = diag(s) G_inc`, with `s_i = (T_i^(0) - T_amb) / (G_inc u^A)_i`. Then `G_sec u^A = dT` holds
exactly at T_op, and the cross ratios are preserved. Before offering the matrix, check that
`cond(G_sec) < 1e4` (the solver floor) and that it passes the plausibility rule in
`adaptive_tune_matrix_plausible()`. That function is `static` in adaptive_tune_model.c today; expose
it rather than copy it.

### 2.3 Identifiability: decentralised plant or full matrix

- One balanced step identifies `G u^A`: N numbers. The only other information is in transients
  (cross dead time and lag), and with 0.1 C trace quantisation and MAX31856 noise that is
  ill-conditioned. Staggered starts and distinct amplitudes in a single phase add almost nothing.
  PRBS would need bit lengths around tau/3 over many bits, which means days of runtime and heavy
  relay wear, and a fitter that does not exist. **Rejected.**
- What each consumer needs:

| Consumer | Needs |
|---|---|
| Decentralised PID (SIMC) | Per-zone loop plant along the firing direction: phase A, or the phase B synthetic model |
| 1x1 feedforward fallback, feasibility, S8 rate-guard estimate, max-ramp ceiling, adaptive baseline | Per-zone effective model: phase A |
| Coupled hold/climb solve, RGA, ceiling reachability with unequal duties | Full G: phase B, N+1 equilibria and N independent difference vectors |

- **Gain rule, to be decided by the sim (S4):**
  - R-A: SIMC on the phase A model.
  - R-B: SIMC on a synthetic common-mode model at T_op. For each zone,
    `y_i(t) = sum_k g_ik * (1 - exp(-(t - L_ik) / tau_ik))`, fitted with `pid_autotune_fit_fopdt`.
    This is the local plant the loop sees at temperature.

  Default to R-B if it is no worse than R-A on every S4 metric. Show both sets of gains in the
  result.

## 3. Run sequence and engine changes

- **Entry point:**
  `autotune_engine_run_all(float t_op_c, autotune_scope_t scope /*QUICK|FULL*/, autotune_rule_t rule, err, cap)`.
  The existing single-zone entry points keep their behaviour.
- **Tuned set.** Every zone that is a heater, has relays, has exactly one thermocouple (J7 allowed),
  and has control mode PID or PID_FUZZY. Excluded with a reason shown at start:
  - on/off zones (no thermocouple)
  - monitor-only aux zones (relay-less heater); their thermocouple is still logged as a peer
  - OFF and BANGBANG zones

  Refuse if fewer than 2 zones qualify; the single-zone method covers that case.
- **States.** No new `autotune_engine_state_t` values. A run uses SETTLING and STEPPING plus new
  fields `scope`, `az_phase {PROBE, IDENTIFY, BUMP}` and `bump_index`. `state_is_running()`,
  `is_active()`, the wizard's busy check (`settling`/`stepping` names) and screen_idle all keep
  working unchanged. `is_active_on_zone(z)` returns true for every zone in the set.
- **Per-zone runtime.** Move `heater_cfg/state`, `guard_cfg/state`, `step_element_proven`, running
  max, death-floor ticks, onset and peak-slope fields, `blocked_during_measure`, `cycles_reported`
  and `zone_baseline_*` into `s_at.zr[MAX31856_CHANNEL_COUNT]`. Single-zone mode uses
  `zr[zone_index]` only. This refactor must be bit-identical for single-zone runs (E1 golden).
- **Relays.** One combined `kiln_io_owner_command_set_relay_mask_authorized_since()` per tick for the
  whole set, through `relay_authority_zone_blocked()` per zone. Under a load cap
  (`max_simultaneous_relays`), stagger each zone's PWM window phase by `i*W/N`. If `sum(u_i) > cap`,
  refuse at start; never defer duty silently, because a deferral corrupts the input the fit relies
  on.
- **Trace.** Keep 10 s sampling and 1440 samples per segment. The buffer is reused per segment
  (probe, identify, each bump), because each segment is fitted at its end. When the probe's
  `tau_rough` exceeds 1500 s, decimate to 30 s per sample, giving 12 h per segment with no RAM
  growth. Add a per-zone duty and segment marker to `trace.csv` (store the segment boundaries, not a
  duty trace). The unpack scratch stays on `persist_scratch_alloc` (PSRAM). The internal RAM floor
  (8 KB) is unaffected.
- **Budgets.** Phase A: `clamp(L + 5*tau_rough, 1 h, 8 h)`. Per bump: `clamp(L + 5*tau, 30 min, 4 h)`.
  The whole-run cap is an owner question (Q3); after the probe, refuse if the estimate exceeds the
  cap. Status reports the estimated remaining time.
- **Stack.** The task stays 4608 B on PSRAM. Fits run one at a time, so the stack does not grow; the
  per-task stack-budget check must stay green. Persistence goes only through the flash worker or the
  Accept caller's own stack, never from `task_entry`. Never hold `s_at.lock` across a producer call;
  the pre-lock snapshot pattern is unchanged.

## 4. Safety and abort

- The Pico ceilings, the S-trips and every thermal guard stay as they are. Nothing is disabled or
  loosened. Each tuned zone runs the full step guard suite with its own state and its own scaled
  sanity rate for its own duty.
- **Abort all.** Any guard trip on any zone aborts the run and forces every tuned relay off. The
  escalation rules are unchanged: a per-zone block on the tripped zone, the global source for global
  reasons. A guard trip offers no result.
- **Start refusals, all checked before heat.** Every refusal names the offending zone.
  - existing begin_run checks for every zone: relay mask, heat blocked or E-stop, OTA/update,
    current sweep, mode gate, external-write reservation
  - rested check on all zones
  - `T_op` at least `max(50 C, 3R)` below the lowest tuned ceiling, for 1 bump each plus margin
  - predicted common-mode climb rate (`sum` of probe `k' * u`, re-checked after the probe) below the
    Pico S8 rate-guard threshold with margin; if not, the duties are lowered and the operator is
    told
  - load cap, as in section 3
- **Mid-run.**
  - A profile start on any zone is refused while the run is active (the existing per-zone check
    covers every claimed zone). A profile that names only on/off zones is refused too, because a
    firing and autotune are mutually exclusive.
  - Relay and zone writes return 409 through the mode gate.
  - A Pico trip, or a heat block that drops heat during STEPPING, sets `blocked_during_measure`
    and causes an abort.
  - TC open or frozen trips guards 6/7 and aborts.
  - Element death trips the per-zone death check and aborts.
- **On/off devices (vents, fans) and aux outputs** are held OFF for the whole run (Q8), because a
  vent that changes state changes the plant.
- **Power loss or reboot.** The state is RAM-only, so the engine comes back IDLE with relays off and
  nothing persisted. A restart is refused until the kiln has rested. No resume in v1 (Q10).
- **User abort or time-out in phase B** keeps the phase A result offered as a Quick result (Q4).
- **Total power.** Every element on at once is the same load as a normal firing, and the duties stay
  at or below 1. The load cap rules apply as in a firing. CT supervision must treat the run as
  activity; `ct_leak_alarm_service` already does, and E3 checks the zone-current checks.

## 5. What gets persisted (on Accept only)

- **Accept is all-or-nothing for the set (Q9).** One batched zones_config call writes, for every
  tuned zone, the model, gains, fit context, `autotune_baseline_k_dc` and the C6 adaptive enable,
  then (FULL only) `coupling_diag_k_dc` and every `coupling_coeff` cell with its tau and L, as one
  config commit. `ack_unsettled` and `adopt_ceiling` keep their meanings and apply to the set.
  Coupling cells are **not** persisted at finalize, unlike today's single-zone path (left unchanged),
  so a refused accept leaves no half matrix behind.
- **`model_k_dc/tau/L`** become the phase A effective model (Q6). This makes the autotune baseline the
  same kind of quantity adaptive_tune learns from co-driven dwells, so drift bounds and the aging
  ratio compare like with like. One trade-off: a profile that drives a single zone alone gets a
  feedforward under-estimate (K too high, duty too low). That errs on the safe side, under-heating
  rather than overshooting, and the integral term catches up.
- **Coupling matrix** becomes `G_sec`, with diagonal and off-diagonal cells from the same run, so the
  provenance gate passes by construction.
- **New provenance fields** (zones config version bump through the migration chain, backup
  export/import, `/api/zones`): `model_source` (0 unknown, 1 single-zone, 2 all-zones),
  `coupling_source` (same codes) and `coupling_t_op_c`.
- **A later single-zone accept on a zone whose matrix came from an all-zones run** writes that zone's
  model and gains only. It leaves `coupling_diag_k_dc` and the cells alone, to avoid mixed provenance
  (Q5).

## 6. HTTP, web UI, wizard, LCD

### 6.1 API (HTTP only, no UART change)

- **`POST /api/autotune/start`:** new optional `scope=all_quick|all_full` and `t_op_c`. The API stays
  in °C; the web converts from the user's unit with the existing `data-tkind` helpers.
  - Refusals name the zone and convert temperatures with `unit_pref`.
  - 409 when the mode gate refuses.
- **`GET /api/autotune`:**
  - existing top-level fields stay
  - new `scope`, `az_phase`, `bump_index`/`bump_count`, `est_remaining_s`
  - new `zones[]`: per tuned zone `actual`, `duty`, `baseline`, model, both gain sets,
    confidence flags, `excluded_reason`
  - legacy single-zone fields describe the first tuned zone, documented as legacy
- **`GET /api/autotune/matrix`:** adds `source` and `t_op_c`. The wire orientation is unchanged.
- **`POST /api/autotune/accept`:** accepts the whole set when the scope is all.
- **`GET /api/autotune/trace.csv`:** one column per tuned zone plus `duty_z*` and `segment`.
- **MCP** (optional, PC side, through HTTP): `autotune_start_all`. No UART protocol change.

### 6.2 Zones page

A new "Autotune all zones" card goes above the single-zone controls. It contains:

- the zones included, and the zones excluded with reasons
- a Quick or Full choice, with a duration estimate after the probe
- `T_op` in the user's unit
- the note "every element heats together, the same load as a firing; kiln empty, attended, vents
  closed"

The status table has one row per zone (temperature, duty, phase, bump k of N). Below it: Abort, a
results table with both gain sets, the matrix with source and `T_op`, and Accept all.

Fix the stale hint "Not persisted or used by the controller" on the coupling matrix: the cells are
persisted, and the coupled solve uses them.

### 6.3 Wizard step 10

On a kiln with 2 or more heater zones, recommend "Autotune all zones (one heat-up, rested kiln,
about N h)". Keep the single-zone link for re-tuning one zone, and keep the line that hand-entered
gains complete the step. The readiness `autotune` item keeps its semantics.

### 6.4 LCD: no new screens

Verify only:

- screen_idle stays awake (via `is_active`)
- the `ui_page_temperature` relay-refusal text appears for every claimed zone's relay
- any existing run-state indication still shows

## 7. Simulation test plan (before any engine code)

Everything runs on the host. The data-generating harnesses build through `build_host_tests.ps1`
under the build gate. The pass/fail suites are TEST_CHECK executables run by `-Only`.

### 7.1 Plant extensions (extend test/sim_plant.c, `sim_kiln`)

- **Exchange coupling.** Add `coupling_mode` (SOURCE is the default and stays bit-identical; EXCHANGE
  adds `exchange_w_per_c[i][j]`, a conductance on `T_j - T_i`) and an optional per-zone extra
  lid/top loss. The following already exist: radiation (`radiative_coeff_w_per_k4`), per-zone power,
  dead time, TC lag, noise, MAX31856 quantisation, relay lag, and the `ELEMENT_DEAD`, `TC_OPEN` and
  `TC_FROZEN` faults. Add an `ELEMENT_WEAK(fraction)` fault.
- **Ground truth.** `sim_kiln_steady_state(cfg, u, T_out)` (Newton) and
  `sim_kiln_ground_truth_gain(cfg, u_hold, G_inc, G_sec)` (finite difference around the hold).
- **Plant presets.**
  - "bench": tau about 270 s, the measured matrix
  - "big kiln": tau 2-4 h at ambient, max 1300 C, L 60-300 s
  - coupling g_c/g_loss of 0.1 (weak), 0.5, or 1.5 (strong)
  - uneven power: one zone at 70%
  - top zone with x1.5 loss
  - radiation share 5% or 30% at the reference temperature

### 7.2 Method prototype without the engine (S2)

Write the identification as pure production functions in `drivers/control/autotune_allzones_ident.c`:
balanced duty choice, phase A fit, column extraction, the synthetic CM model, row scaling, and
gains. Test them in `test_autotune_allzones_ident.c` against open-loop scripted runs of `sim_kiln`.
Gates:

| Check | Gate |
|---|---|
| Phase A effective K vs ground truth `(G_sec u)_i/u_i` | <= 5% |
| `G_inc` cells that are >= 20% of the diagonal | <= 15% relative error |
| Smaller `G_inc` cells | <= 0.05 x diagonal absolute error |
| Row sums | <= 5% |
| `G_sec u_hold` vs `dT` | <= 1 C |

Each gate is checked at noise 0.3 C with quantisation on. A sensitivity sweep reports error curves
over noise (0-0.5 C), R (5/10/15/20/40 C) and the pre-bump residual drift; it picks the default R.

### 7.3 Closed-loop firing evaluator (S3)

`test/sim_firing_eval.c/.h` is an N-zone closed loop built from real `pid.c`, `heater_output.c`,
`zone_coupling_solve.c` and `profile_executor_feedforward.c`. Its fakes follow the
`sim_credibility_gate_closedloop.c` pattern. It takes the feedforward path the firmware would take:
the coupled solve when the provenance gate passes, otherwise the 1x1 formula.

The standard profile:

1. 150 C/h to 600 C, hold 30 min
2. 300 C/h to the high point (bench: 60 C scaled; big kiln: 1000 C), hold 15 min

Metrics come from `firing_score.c`:

- dwell-entry overshoot
- ramp RMS tracking error
- zone-to-zone spread on ramp and on hold
- settling time to +/-2 C and +/-0.5 C
- relay cycles
- energy

### 7.4 A/B decision gate (S4): `test/sim_autotune_ab.c`, `run_sim_autotune_ab.ps1`, `check_sim_autotune_ab.ps1`

- **Arms.**
  - ISO: N single-zone runs, using today's math and persist gates, with the simulated cooldown time
    counted.
  - ALL-A: Quick.
  - ALL-AB with gain rule R-A.
  - ALL-AB with gain rule R-B.

  Every arm's outcome is mapped to the config the firmware would hold, then evaluated in S3.
- **Scenario grid.** The plant presets from 7.1 x coupling x dead time (30/120/300 s) x noise.
- **Pass, per scenario, against ISO.**

  | Metric | Allowed versus ISO |
  |---|---|
  | Overshoot | <= +0.5 C |
  | Ramp RMS | <= +10% |
  | Spread | <= +0.5 C |
  | Relay cycles | <= +10% |
  | Wall time | <= 50% |

  Required overall: better than ISO on at least one of overshoot, spread or RMS in the
  strong-coupling scenarios. If that fails, report and stop: the owner decides whether time alone
  justifies the mode.
- **Outputs.** The gate also fixes R-A vs R-B and the default R. Results go to
  `docs/audits/autotune_all_zones_sim_<date>.md`. Numbers above the measured bench range are
  labelled extrapolation, as `sim_wide_temp_sweep` does.
- **Check script.** `check_sim_autotune_ab.ps1` runs a fixed 4-scenario subset that is fast enough
  for `-Fast`.

### 7.5 Engine-in-the-loop (E2 builds the harness; E3/E4 add cases): `test/sim_autotune_engine.c`

Includes the real `autotune_engine*.c`, the same way `test_autotune_engine_prestart.c` does, with
the stubs extracted into a shared `autotune_engine_host_stubs.h`:

- `MAX31856_read_all` is fed from `sim_kiln`
- relay mask writes go to `sim_kiln` duty through the real `heater_output.c`
- a fake tick clock
- fakes for `zones_config`, `relay_authority`, the safety link and `bx_worker_stub`

TEST_CHECK cases:

1. Single-zone STEP and target mode on a SOURCE plant match the golden K/tau/L/gains captured before
   E1. Regression: this must stay bit-identical.
2. All-zones Quick and Full on each preset meet the 7.2 accuracy gates through the real state machine.
3. Element dead on zone 1 from the start: abort in phase A naming zone 1, all relays off, nothing
   persisted.
4. Element weak (50%): completes. If `T_A` is unreachable, the refusal names the zone and its
   reachable maximum.
5. Element dies mid phase A, and mid bump: death-check abort and per-zone block, as today.
6. TC open, and TC frozen, mid-run: guard 6/7 abort.
7. An on/off zone and a monitor-only aux zone are configured: excluded with reasons, their relays
   never written, the aux zone's thermocouple logged as a peer.
8. A J7 zone is tuned. When the Pico link drops, sensor-invalid causes an abort.
9. A profile start mid-run (a heater zone, then an on/off-only profile) is refused, and the run
   continues.
10. User abort in each phase: relays off within 1 tick and no persist. Phase B abort keeps the
    phase A result.
11. A Pico trip or heat block during STEPPING: `blocked_during_measure` causes an abort, no result.
12. Reboot (engine re-init): IDLE. The restart is refused while the kiln is hot.
13. `T_op` too close to the ceiling is refused before heat. A forced misprediction trips guard 5,
    which aborts.
14. Load cap: `sum(u) > cap` is refused. With `sum(u) <= cap`, the staggered windows deliver duty
    within 1%, and the cap is never hit.
15. Update in progress: start refused. Update request during a run: refused (existing gates).
16. One zone is warm: the not-rested refusal names it.
17. Unit F: refusal and abort temperatures appear in F.
18. Accept with an injected persist failure on zone 2 commits nothing (all-or-nothing), and the
    status says so.
19. A single-zone accept after an all-zones accept leaves the matrix and its diagonal untouched.

## 8. Bench and kiln validation (needs an owner go-ahead; current grant is web/backend only, heaters unplugged)

- **V1, bench (4 W fixture, tau about 270 s).** Run Quick, then Full, at about 50 C.
  - Phase A row sums against the 2026-09-02 matrix row sums: within 10%.
  - Full-mode cells against the same matrix, for cells >= 20% of the diagonal: within 20%.
  - One standard bench profile with the accepted set, compared with the last recorded firing on
    the same profile: no worse than the 7.4 bars.
- **V2, kiln.** Quick at a modest `T_op` (about 300 C) first, then Full at the working `T_op`, then one
  ordinary firing compared with the previous firing record (overshoot, spread, ramp error).
  Then watch the adaptive_tune `k_dc_ratio` over the next firings; it should stay near 1.

## 9. Work packages

Each package is sized for one Sonnet agent. Each lands on dev with targeted checks, and each new
check is negative-tested with `tools/negtest.ps1`. **Gate: E-packages start only after S4 passes.**

| WP | Content | Acceptance | Negtest target |
|---|---|---|---|
| S1 | `sim_kiln` EXCHANGE mode, lid loss, `ELEMENT_WEAK`, steady-state and ground-truth helpers, presets; `test_sim_kiln.c` cases | SOURCE path bit-identical (existing pinned sim outputs unchanged); exchange conserves energy at equilibrium; ground-truth G matches a long-run finite difference within 1% | flip exchange sign; perturb SOURCE path -> pinned test fails |
| S2 | `autotune_allzones_ident.c/.h` (pure) + `test_autotune_allzones_ident.c` | 7.2 gates pass; sensitivity table in the audit doc | drop row scaling; swap row/column orientation -> gates fail |
| S3 | `sim_firing_eval.c/.h` | reproduces `sim_wide_temp_sweep` numbers on its config within float noise; feedforward path selection matches the provenance gate | force the 1x1 path -> selection test fails |
| S4 | `sim_autotune_ab.c` + run/check scripts + audit doc | verdict printed with its exit code; R-A/R-B and default R decided | relax a bar in the check -> check must fail on a doctored CSV |
| E1 | `s_at` per-zone runtime refactor (no behaviour change) | `test_autotune_engine_prestart` all pass; golden from E2 case 1 unchanged; stack budget green | mis-index `zr[]` -> prestart tests fail |
| E2 | Engine-in-the-loop harness + stub extraction + golden capture (7.5 case 1) | single-zone golden stable over 3 runs | perturb fit input -> golden fails |
| E3 | `autotune_engine_run_all` phase A: tuned set, refusals, probe, balanced identify, multi-zone relays with staggered windows, abort-all, budgets | 7.5 cases 2 (Quick), 3-4, 6-17 | remove the per-zone guard tick for zone 2 -> case 6 fails |
| E4 | Phase B staircase, column extraction, synthetic CM model, row scaling, decimation | 7.5 cases 2 (Full), 5, 10 | skip the peer-settle wait -> accuracy gate fails |
| E5 | Persistence: batched atomic accept, config version + provenance fields, migration, backup round trip, single-zone-after-all rule, coupling not persisted at finalize for scope=all | 7.5 cases 18-19; migration and backup host tests | non-atomic write -> case 18 fails |
| E6 | HTTP: start/status/matrix/accept/trace.csv, 409s, unit conversion | `test_dashboard_autotune_http_*` extended | drop the mode-gate check -> 409 test fails |
| E7 | Web: zones page card, Accept all, wizard step 10 text, stale coupling hint fixed | JS tests (`test_autotune_poll_gating.js` pattern); existing UI sweep green | break the busy-state parse -> JS test fails |
| E8 | LCD regression only (no screens): screen_idle, relay-refusal text, run-state indication with an all-zones run active | host tests of those predicates | make `is_active_on_zone` single-zone -> refusal test fails |
| E9 | Docs: ROADMAP row, `PID_CONTROL.md`, `autotune_engine.h` header (stale "coupling NOT built"), this plan pruned to pending | doc checks green | n/a |
| V1/V2 | Bench and kiln validation (section 8) | section 8 bars | n/a |

## 10. Open questions for the owner (recommendation first)

1. **Default `T_op`.** Recommend 60% of the lowest tuned zone's `max_temp_c`, editable in the user's
   unit, refused above ceiling minus `max(50 C, 3R)`.
2. **Quick or Full by default.** Recommend Full on kilns with 3 or more zones and Quick on 2-zone
   kilns. Both are offered every time.
3. **Whole-run time cap.** Recommend 16 h, shown as an estimate after the probe; refuse when the
   estimate is over the cap.
4. **Partial result.** Recommend: on a user abort or time-out in phase B, offer the phase A result.
   After any guard trip, offer nothing.
5. **Single-zone re-tune after an all-zones run.** Recommend it writes that zone's model and gains
   only, and leaves the all-zones matrix as it is. Re-run all zones to refresh the matrix.
6. **`model_k_dc` meaning.** Recommend the effective (all zones heating) gain, accepting that a lone-zone
   profile gets slightly low feedforward. That is the safe direction.
7. **Load cap smaller than the number of tuned zones.** Recommend staggered windows when
   `sum(duty) <= cap`, refusal otherwise, never a silent deferral.
8. **Vents, fans and aux outputs during the run.** Recommend all held OFF, stated in the start dialog.
9. **Accept granularity.** Recommend all-or-nothing for the set; hand-edit afterwards if needed.
10. **Reboot mid-run.** Recommend no resume in v1; the kiln must rest before a new run.
11. **Proceed if the sim shows only a time win** (S4 required-better clause fails). Recommend yes,
    if it is no worse on any metric: for a big kiln, one day instead of N days is the main benefit.
