# Autotune all zones: plan

Status 2026-12-17: M1 (all-zones autotune) is built and on dev through E3z. Work packages E1-E7 and E3c-E3z are implemented (E4 dropped by owner decision 12; the E3z-F1 throttle dropped, only `l_meas_s` landed). E8 and E9 are done except the prune and rename of this plan, which follows the batch. E3z-F2c (unwind skipped while behind the band) was measured and will NOT land (see its note at the end). Future design item, not work in this plan: a ramp feed-forward from k' in the production bootstrap PI (underpowered or aged-element kilns can get false g1 aborts after a ramp end; KNOWN_ISSUES AUZ-02). The 16 h cap is decided: kept (owner 2026-12-15). Reviewed against origin/dev through `0d3a5dde9`. A0 (section 1.2) made today's single-zone autotune safe on big kilns.

Owner input (2026-12-13):
- Should PID autotune run all zones at once on a large multi-zone kiln?
- "With single-zone tuning I'm sure it will never reach temp." Instead, heat all zones together, start every
  zone from the same gains, and use data near the top to find how much the zones differ. All zones always
  target the same temperature.
- Limit the heating rate. Candle a little past boiling for a while, then rise at a reasonable rate. Kiln
  furniture will be inside as a partial load.
- "Maybe we stop three quarters of the way so we have some estimate of what it will do." This became
  the checkpoint (section 2.1).
- "Think more on how to make this autotune PID work with kilns of different sizes." This became
  section 1.3 and the S4 size-sweep gate.

Answer: add an all-zones mode (M1, section 2) beside the single-zone autotune, which stays and is made
safe by A0. The host simulation (section 7) decides between M1, the older open-loop method M2, and an
oracle before any engine work. The coupling-matrix add-on (Phase B) was dropped by owner decision 12 (section 11a).
The owner's answers are in section 11; open questions are in section 12.

Scope: the run is started and watched from the web UI only, with no new LCD screens (owner). The UART
bridge (13) and kilnlink (17) protocols do not change. Every temperature and rate the user sees or
enters follows the C/F unit setting. Storage and the API stay in °C. Validation is host simulation;
the 4 W bench fixture is gone (section 8).

## 1. Today's single-zone autotune

### 1.1 Facts and bugs (verified at origin/dev)

- **One zone per run.** `s_at` has one zone and one heater, guard and settle state. STEP settles every
  zone at duty 0 for 180 s, then steps one zone while logging its peers (`zone_trace[3][1440]`, 10 s
  samples, which is 4 h). RELAY is single zone, centred on duty 0.5 ± d, ZN/TL only.
- **The plant is two-path.** On a three-node kiln the element-load fast pole carries about 24% of the
  rise; the soak mass carries the rest with tau of hours. On every big S1 preset the two-point
  28.3/63.2 fit gives a strongly negative L, clamped to 0 (`pid_autotune.c:164-168`).
- **A1, settle fires early.** The settle test (`autotune_engine_step_identify.c:850-851`; constants
  `autotune_engine_internal.h:254-285`) compares a 6-sample (50 s) two-point slope with 4% of the peak
  slope found in the first 300 s after onset, which is the fast path's slope. Under 0.3 C noise it
  fires at 0.5-0.7 h on the big presets. Result: K 0.35-0.41 of true, tau 490-710 s against 10800 s,
  and every confidence flag true, so Accept needs no ack (`autotune_engine_guard.c:410-413`). Hold
  feedforward ends about 2.5x high and the suggested max_ramp about 7x high.
- **A2, SIMC is discontinuous at L = 0.** With L clamped to 0, lambda falls back to tau
  (`pid_autotune.c:493-496`): Kp = 1/K and Ti = tau, which is sluggish and not at setpoint after 6 h.
  A small noisy L (15-180 s) gives a huge Kp and a limit cycle. thermal_guard's progress floor is 0
  when L <= 0 (`thermal_guard.c:77`).
- **A3, target mode overshoots.** Probe convergence (`autotune_engine_step_identify.c:888`) fires on the
  fast plateau, K_rough 0.22-0.32 of true. The default target is then refused with a wrong "est max"
  (`autotune_engine_step_identify.c:634`), and a low target is accepted and overshoots by hundreds of C.
  The STEP guard setpoint is `max_temp_c` (`autotune_engine.c:506-510`), and the target miss is only
  logged (`autotune_engine_step_identify.c:107-114`). `autotune_scale_threshold_c()`
  (`autotune_engine_guard.c:25`) scales by K_rough/41.7 unclamped.
- **A4, asymptote slope.** LS over 6 samples, 50 s (`pid_autotune.c:54`): ±15-50% on K.
- **A5, rested check.** Drift limit 0.003 C/s (`autotune_engine_step_identify.c:1043-1044`) exceeds a
  slow kiln's late step slope. The spread limit is the 15%-of-span minimum rise, 192 C on a 1300 C
  kiln, so it never refuses (`autotune_engine_step_identify.c:1064-1066`).
- **A6, derivative.** SIMC Td = L/2 (`pid_autotune.c:505`) is IMC-PID. With the 30 s derivative filter
  (`profile_executor_internal.h:308`) and 0.3 C noise it dithers duty by about 4%.
- **Isolated steps do not predict the all-zones hold.** One zone alone tops out low; zones are sized to
  work together. The retired bench under-predicted three-zone holds from the isolated diagonal by
  11/18/30% per row (docs/audits/cplval75_coupling_verdict_2026-09-10.md sec 2).
- **`model_k_dc` has two meanings.** Autotune writes the isolated step gain; adaptive_tune writes the
  effective dwell gain. C1 adds `model_source` so consumers stop double-counting coupling.
- **adaptive_tune replaces the rule (fixed by C2).** It used to re-derive SIMC, replacing accepted TL gains
  at the first adaptive move; it now rescales Kp/Ki/Kd by K_old/K_new. A relay Accept used to write gains
  only, leaving a stale model; it now also writes an ISOLATED model when the run supports one.
- **No bring-up gains exist.** Untuned zones have kp = 0 (readiness treats that as untuned,
  `readiness_http.c:524`). Outside the 25 C band pid.c is bang-bang (`pid.c:131`).
- **ramp_ident.c is a parked experiment.** This plan does not use it.

### 1.2 A0: make today's autotune safe on big kilns (first work)

**A0a, detect a slow kiln and stop early.** Owner question: "is there a way to detect the rise time so
we know it is a large kiln and stop early?" Yes:

- **Estimator.** After onset, wait until the fast path has passed: at least 15 min, extended until
  the windowed slope stops falling faster than a single pole would (on S1 presets this is 15-45 min).
  Then every 5 min take LS slopes over two adjacent windows of W = max(10 min, 60 samples). The
  estimate is tau_est = W / ln(s_old/s_new); this equals slope / |d slope/dt| for an exponential.
  At 0.3 C noise a 10 min LS slope has sigma of about 2e-4 C/s, so on a big kiln (slow-path slope
  about 0.04-0.07 C/s) tau_est is within about ±10% from the first pair.
- **Stop rule.** Stop when three consecutive estimates have their 1-sigma lower bound above
  phase_budget/3 (80 min at today's 4 h budget), or when a provisional fit gives L_raw < -0.05 tau.
  Probe-phase signals count too: a probe tau_fit below a tenth of the expected tau (the stored model
  tau, or tau_est) means the probe saw only the fast path.
- **Action.** Relays off at once, state ABORTED, nothing persisted, and the message "kiln too slow for
  a one-zone test (time constant about X h); use the all-zones autotune". M1 accepts a single tuned zone
  (section 3), so the advice also holds on a one-zone kiln.
- **Detection time.** Decision at about onset + 35-75 min (fast-path wait, two windows, three
  agreeing estimates). The sim must show every big preset stopped by onset + 75 min.
- **False-stop risk.** Residual fast-path curvature biases tau_est low, which is the no-stop direction.
  Drift biases it high by about d/s (ambient or supply drift d against slope s); 0.002 C/s against a
  small kiln's 0.03 C/s slope is 7%. A small kiln at tau 60 min sits 1.33x below the threshold. The
  lower-bound requirement and the three-estimate run cover noise. The size sweep (section 1.3) must
  show zero stops on small and medium kilns. **Which tau.** A0a measures tau_est early in a cold-start
  step, where radiation is weak and the plant is 1.7-2.3x slower than at T_test (about 5x at rad 60%).
  The generator's size labels are tau at T_test; the A0a truth is the local linearisation at 300 C
  (`sim_kiln_size_tau_at_s`), and the A0 presets `small_tau15/30/60` are labelled by that value. A0a's
  own test must assert on the tau_est it MEASURES for small_tau60 (for example <= threshold/1.2), not
  lean on the label: the powered step's local tau is smaller than the hold linearisation's.
- **Target mode checkpoint.** At 75% of the target rise, project T_inf = T + s * tau_est. If it exceeds
  target + margin (max(10 C, 5% of the rise)), end the step with the same message. At any time a
  reading above target + margin aborts. In target mode the STEP guard setpoint becomes target + margin,
  not `max_temp_c`. Clamp the `autotune_scale_threshold_c()` ratio to [0.25, 4]. Replace the wrong
  "est max" refusal with the slow-kiln message when the probe tau test fires.
  *A0a as built (safer readings).*
  - Estimator: `pid_autotune_slow_kiln_update()`; slope sigma from each window's own LS residual (no fixed sigma);
    threshold = phase budget / 3. Stop: three agreeing lower bounds; between any two agreeing estimates exactly one
    dip (an estimate whose lower bound is under the threshold) is tolerated, a second dip in a row resets, and so does
    a plateau or an accelerating slope (l <= 0, never a tolerated dip). Zero false stops in the 50-seed spot check.
    The message names the median of the last three agreeing lower bounds ("over 24 h" past a day).
  - Deviation: the fast-path wait is a fixed 15 min after onset, not "extended until the slope stops falling faster
    than a single pole". It errs toward no-stop (residual fast-path curvature biases tau_est low), and it is one of the
    fixed constants named in the exceptions below.
  - Stop numbers (sim, 10 seeds, 0.3 C noise): all 14 big presets stop by onset + 75 min at duty 1.0, 0.5 and 0.3
    (45-65 min). Lower duty is slower: at 0.2 only `big_coupling_vstrong` misses (6/10 by +75, 9/10 by +125); at
    0.15 vstrong 4/10 by +75; at 0.1 eleven presets stop on 5-9 of 10 by +75 (most reach 10/10 by +125), vstrong on none; at 0.05
    most do not stop (the slow mode barely shows in the slope). The engine and the UI accept any duty in (0, 1]
    (UI default 0.5), so the asserted bound is duty >= 0.3 by +75 min. Below 0.2 a STEP tune is refused (floor bullet).
  - Settle gate (rounds 3-4, H-A): in STEP mode (identify phase; the probe phase and relay runs are untouched) a
    settle hit is ignored, and finalize refused, until the estimator has LATCHED "not slow" (`slow_kiln.not_slow`,
    never cleared inside a run). The latch needs a measured bound, never the latest estimate alone: (1) a 1-sigma UPPER
    bound of tau (W / (l - dl)) under threshold/1.2 on the 4th or later estimate, or (2) a true small-kiln plateau:
    the new window's slope is under 4 sigma while the old window's was over 10 sigma, which bounds tau from above
    the same way (new slope taken as at least 1 sigma). A plateau after a weak slope, which is what a big kiln's
    fast-path knee at low duty looks like, never latches. When the 4 h phase budget ends without the latch the run is
    refused with the slow-kiln message (naming the threshold, 1.3 h, when there is no usable estimate) and no fit is
    offered. The settle detector keeps RUNNING while the gate holds (only its verdict is ignored), so the peak-slope
    tracking is intact: skipping it froze the peak at the onset slope and left small kilns finalizing 25-65 min late
    (`size_45min_2z` duty 0.5 and `size_1h_3z_b50` duty 1.0 ended unsettled at the budget on 5/5).
    Evidence (real tick, 0.3 C and 0.05 C noise, 5 seeds, `t.c` harness): with only the latest tau_est as the gate,
    duty 0.2 settled `big_coupling_vstrong` 2/5 and `big_load_3x` 1/5, duty 0.1 settled 14 of 15 big presets 1-5/5,
    duty 0.05 almost all 4-5/5. With the latch, every big preset at duties 0.3 and 0.2 ends in the slow-kiln message on
    5/5 seeds at both noise levels; duty 0.1 still leaks (`big_coupling_vstrong` 4/5, 0.3 C) and 0.05 leaks widely.
    Small kilns: `small_tau15` / `_b20` at duty 1.0 plateau before the first estimate (onset + 35 min); the plateau
    latch makes them settle at onset + 50 min on 5/5 (they were budget-refused 3/5 under the plain latch).
  - Duty floor `AUTOTUNE_STEP_MIN_DUTY` = 0.2 (lowest duty at which the latch leaves zero settled big-preset fits at both
    noise levels, and every small/medium kiln with tau300 <= threshold/1.2 still settles with no budget refusal at
    duties 1.0, 0.5, 0.3 and 0.2). STEP: `autotune_engine_run()` refuses below it ("step duty below 0.20 is refused ...").
    Target mode: when the probe's K gives an identify duty under 0.2 the run is refused ("target too low for a
    target-mode tune (duty D under 0.20); raise it or use a step tune"); the duty is never raised above what the
    target needs. Host tests that probe the thermal guards at 0.15 and lower start runs through
    `autotune_engine_run_unfloored()`.
  - Small/medium: zero stops on every point with measured tau at 300 C <= threshold/1.2, 20 seeds at duties
    1.0 / 0.5 / 0.3 / 0.2 / 0.15, under 60 s PWM ripple and from the warm start after the probe. The points above
    that (`size_45min_2z`, `size_1h_*`, tau300 5.7-7.6 ks) are stopped by design. small_tau60's measured tau_est is
    the median over runs (2353 s; single estimates scatter to 3x).
  - 75% checkpoint (H1): a FRESH two-window estimate at the checkpoint (windows shortened to tau/8 on fast kilns,
    floor 12 samples) projects the 2-sigma LOWER bound of T_inf = T + slope * tau; the step ends only when even that
    exceeds target + margin. The first design (windowed tau_est, 1 sigma) aborted 20/20 seeds on size_20min_1z and
    small_tau15 because tau shrinks as the kiln heats (radiation) and the windows lag it. Final sweep (target = the
    asymptote at the identify duty, duties 1.0/0.5/0.3, 20 seeds, every small/medium point whose asymptote is
    <= 1300 C): zero checkpoint aborts, zero overruns; a target at 70% of the way to the asymptote ends on every
    seed (the checkpoint itself on the slower kilns, the anticipatory overrun on the fastest). The median of agreeing
    estimates was not needed (it carries the same lag, worse). The projection starts on 12-sample windows (24 samples
    of data) and doubles the window up to the full 60 samples while the estimate is not informative (dl > l / 2), so a
    fast kiln is projected after 4 min and a slow one on the long windows. It latches only after a projection is
    computed. The 12-sample start is an exception to the "no fixed constants" rule of section 1.3: the window growth
    is derived from the measured per-window sigma, and 12 is the minimum below which an LS slope pair has too few
    degrees of freedom to trust the sigma itself.
  - Overrun: any reading above min(target + margin, max_temp_c) aborts ("target overrun"), margin = max(10 C,
    5% of max(rise, 0)), no rise precondition. The target-mode guard setpoint is the same limit. Anticipatory
    (round 3, M-A; it also runs in the target-mode probe phase, which is fail-safe: a low target may end the probe
    early): it also aborts when T + max(0, 8-sample LS slope) * t_coast > limit, t_coast = max(180 s,
    measured onset delay) (`pid_autotune_overrun_anticipated`). The kiln coasts about 120-190 s after the heat is cut,
    so a bare "reading above the limit" ended the run 28-66 C (realistic chain) to 286 C (fixed duty 1.0, low target)
    too late. 180 s rather than 120 s and 8 rather than 12 samples were chosen from the sweep (12/120 left +94 C on
    the fastest kiln). Sim table (size points and A0 `small_tau*`, target at 50-95% of the asymptote at duties
    1.0/0.5/0.3, plus the probe-first realistic chain; 10 seeds), coast peak minus (target + margin), worst case:
    fixed duty before +229 C / after -0.4 C (the 95% targets at asymptote x 0.95 end earlier, 49 more aborts of 1285);
    low-target fixed-duty before +286 C / after +10.7 C (`small_tau15` at duty 1.0, target 469 C, asymptote 1516 C);
    realistic chain before +66 C / after -17 C. Target = asymptote: zero aborts of either kind. Where the abort comes late the TC still peaks only +10.7 C over the
    limit, but the load node (the kiln's thermal mass behind the sensor) peaks +56 C over it.
  - Probe tau test: only the zone's STORED model tau can feed it (the 600 s probe ends before any tau_est exists),
    so a first-ever run, or a zone with no stored model, still shows the "est max" refusal.
  - Known limitation (M4): in target mode the probe K_rough comes out low on small kilns, so the identify duty is
    too high and the run ends in "target overrun". That follows the spec; the run now ends before the reading passes the margin (worst coast peak +10.7 C over
    target + margin, fixed duty 1.0 on the fastest kiln; within the margin on the realistic chain) instead of 28-66 C
    over. The probe K is fixed by
    S2, not A0b or here.
  - The provisional-fit `L_raw < -0.05 tau` stop arrived with A0b (below).

**A0b, settle, slope and L fixes.**
- Settle by remaining rise: LS slope over the last max(20% of tau_fit, 10 min) times tau_fit is at most
  2-3% of the rise, and elapsed >= 3 tau_fit. Refuse tau_fit > budget/3. A fit that settled only by the
  old rule is marked unsettled, so Accept needs the ack.
- L: max-slope tangent L, floored at the transport estimate (at least 60 s and 2 samples). Refuse
  L_raw < -0.05 tau. Remove the lambda = tau fallback. thermal_guard uses that floor instead of 0.
- Asymptote slope LS over max(6 samples, 15% of the trace).
- Rested check: drift * tau_expected <= 2% of the expected rise, with the LS window long enough to
  resolve that drift (about 10 min at 0.3 C on a 3 h kiln; today's 180 s cannot). Spread limit fixed at
  max(5 C, 10 sigma).
- SIMC default becomes PI (Kd = 0). S4 tests PID with Td = tau2 and filter Td/8 as an arm.

*A0b as built (safer readings).*
- Settle (`autotune_settle_by_remaining_locked`, identify and probe, onset required, not while the A0a latch holds): elapsed
  (trace samples x period, not the tick clock) >= 3 tau_fit and |LS slope over max(20% tau_fit, 10 min)| x tau_fit <= 2% of
  the rise (the strict end of 2-3%). tau_fit and the rise are the asymptote-corrected fit's; a packed-trace two-point
  prefilter (twice the bound) keeps the heap fit off most samples. The old 6-sample / 0.003 C/s / 4%-of-peak rule is gone, so a
  budget-end fit is `settled = false` and Accept needs the ack. Peak-slope tracking stays as a diagnostic only. Finalize
  refuses tau_fit > budget/3 with the slow-kiln message. Sim consequence: the 600 s window makes small kilns settle later
  than A0a's 50 s rule (small_tau15 onset + 50 min, small_tau30 63, small_tau60 114, size_20min_1z 69, duty 0.5 and 0.2
  runs 90-111); `size_45min_2z` (tau300 5.7-7.6 ks) never settles inside 4 h and is offered unsettled.
- L: tangent L over an LS window of max(6 samples, tau_fit/6) (not of the trace length), floored at max(60 s, 2 sample
  periods) (`pid_autotune_l_floor_s`). The "transport estimate" has no firmware source yet, so the floor is the plan's
  stated minimum. L_raw = t63 - tau of the final rise estimate; < -0.05 tau is refused as a fast pole ("not first order").
  The lambda = tau fallback is gone: SIMC with L <= 0 and no explicit lambda is refused. SIMC is PI (Kd = 0); the old PID is
  `pid_autotune_tune_simc_pid` (explicit arm for S4 and the sim scenarios, with the old L = 0 fallback). thermal_guard's
  climb window raises a dead time under 60 s to the floor; a negative or non-finite one still disables it.
- Provisional L_raw stop (the A0a deferral): at each new tau estimate, a packed-trace two-point fit; L_raw < -0.05 tau with a
  rise past max(5 C, 10 sigma) on two looks in a row stops with the slow-kiln message.
- Asymptote slope: LS over max(6, 15% of the trace), evaluated at the END of the window (`slope x exp(-half_window / tau)`,
  because an LS slope over a long window is the slope at its centre; without it K ran 3-5% high on truncated traces).
- Rested: the SETTLING phase records its samples into the trace; the check judges the LS drift over the whole rest trace
  against drift x tau_expected <= 2% of the expected rise (stored model K x duty and tau, else the run's probe K and
  budget/3/1.2, never under the minimum rise). SETTLING lasts at least the 180 s hold and is extended until the LS slope
  sigma is at most limit/3, capped at a twelfth of the phase budget (20 min); at the cap the point estimate is judged.
  Exceptions to the no-fixed-constants rule, recorded: the 180 s minimum is the pre-existing hold
  (`AUTOTUNE_ENGINE_SETTLE_S`), kept because a rest window under three samples at the 10 s period cannot measure noise at
  all; the budget/12 cap is the longest the operator is made to wait for a window that still cannot resolve the limit
  (at which point the point estimate is judged, never silently passed).
- Noise (review fix H1): sigma = median(|first difference|) / 0.6745 / sqrt(2) (a robust estimator: one 20 C glitch moves
  two differences, not the median), floored at the 0.1 C quantum's own sigma. The rest trace is despiked before the drift
  check (a sample more than max(8 sigma, 0.5 C) from the median of itself and its neighbours is replaced by that median).
  The run is refused ("thermocouple too noisy") when 10 sigma exceeds HALF the smallest rise the run accepts (min rise,
  15% of span): 10 sigma is the spread limit, the other half is the headroom the 2% settle test and the shape tests need.
  Spread limit max(5 C, 10 sigma).
- Onset: the statistic is the LS slope over a window of w samples and the threshold is 4 sigma of that same statistic plus two
  quanta over the span; w grows with sigma (w >= (4 sqrt(12) x 3 sigma / alive_rise)^2, 6..60 samples: the noise term stays
  under a third of the element-alive rise) and must be confirmed by the medians of the window's last and first three samples (a
  glitch moves the slope, not the medians). Fallback for a sensor too noisy for any window: the last three samples all above the
  baseline by min(element-alive rise, spread limit). The budget end with no onset refuses (fails closed, "could not
  measure"). The slow-kiln messages say what was measured (the estimate, "fast pole, then a slow tail", or "not measurable"),
  never the threshold.
- Settle with a tail (review fix M1): a first-order fit of a two-pole trace reads a low K once the fast pole is done (a 30%
  slow pole of 5 h: K 0.76 of true at 55 min). The tau the settle test trusts is max(tau_fit, tau_est of the A0a
  estimator) for the 3 tau term, and the slope term is judged at the run cap (4 h: a tail slower than the run cap cannot be
  identified by this run at all) on the slope's 1-sigma upper bound: remaining rise <= (slope + sigma_slope) x 4 h <= 2% of the
  rise. A trace that cannot show that is not settled and is offered unsettled (Accept needs the ack) at the budget end, or is
  stopped as slow by the A0a estimator. Consequence, measured: small kilns settle later (small_tau15 50 min, small_tau30 duty 1
  113, small_tau60 204, size_20min_1z 103 after onset), and a noisy trace on a small rise (under about 150 C at 0.3 C noise)
  stays unsettled. The 3 tau term is subsumed by the cap bound (the cap bound implies about 6 tau for every tau the budget
  admits); it stays as the unit-level rule. The confirming heap fit runs on every 6th sample only (once a minute, after
  the packed prefilter), not every sample under the lock; its 11.5 KB block is allocated and freed per confirm (holding it for the
  whole phase would cost more RAM than a malloc a minute).
- L_raw is judged only on a rise of at least 100 sigma (sigma of the trace tail, floored at the quantum sigma; 2.9 C at the
  quantum): L_raw carries two crossing-time errors of about sigma tau / (0.37 rise) each, so below that the shape is noise (a 5-quanta
  peer step is no longer refused as "not first order"). The provisional stop uses the same floor on top of the spread limit.
- Phase budget (plan 1.3, review fix M3): min(run cap, 10 tau_est) once the not-slow latch has fired (before it the 4 h run cap
  stands); the A0a budget refusal and the budget/3 stop are unchanged. Relay cycling timeout: after two closed cycles
  k x the measured cycle period with k = 2 x `AUTOTUNE_RELAY_TARGET_CYCLES`, still under the 4 h cap that applies
  before a period exists. The multiplier is 10, not the plan's 5: the settle test needs about 7 tau after onset, so 5 tau_est would end
  every small kiln unsettled before its own test could pass. The relay approach cap (4 h, a reach-the-setpoint timeout, not a cycle count) is unchanged.
- thermal_guard takes the 60 s dead-time floor from the leaf header `ident_floor.h` (no dependency on pid_autotune).
- Left to S2 (explicitly, no A0b/S2 ambiguity): the probe K for target mode, the probe ending on the A0a tau test with the 3%
  K stability change, and the fixed 15 min fast-path wait. Not done in A0b: trace decimation for tau over 6 h, and the
  min-rise (B) refusal (still 15% of span: only the cross-zone spread limit was replaced). The Cohen-Coon tiny-L path was
  not touched.

A0 needs S1's presets plus the size generator (section 1.3). It changes today's firmware but not its
persisted format.

### 1.3 Working across kiln sizes

**Physics.** Capacity scales with volume, losses with wall area, so tau grows roughly with linear size.
Sensor and transport delay stay roughly fixed (TC sheath, element-to-tip distance). L/tau therefore
shrinks as kilns grow: a small test kiln (tau 10-30 min) is delay-significant, a large kiln (tau 3 h+)
is lag-dominant. Power-to-mass varies independently, and so do zone count (1-3: three ESP channels,
one zone may use J7 instead, `MAX31856_CHANNEL_COUNT = THERMO_CHANNEL_COUNT = 3`) and coupling.

**Rule: no fixed time or temperature constants in identification.** Every window, settle test, drift
limit, abort timer and budget is expressed in quantities measured on this kiln: TC noise sigma
(measured at rest before heat), the initial heating rate k' (C/s per duty, from the cold start's
tangent), and the running tau_est. Today's constants and their replacements:

| Constant today | Breaks at | Replacement |
|---|---|---|
| peak-slope search 30 samples (300 s), `PEAK_SLOPE_SEARCH_SAMPLES` | big: finds the fast path | settle no longer uses the peak (A0b) |
| 6-sample (50 s) slope, `SETTLE_CHECK_SAMPLES`, `ASYMPTOTE_SLOPE_WINDOW_SAMPLES` | big: noise-dominated | LS over max(20% tau_fit, 10 min) / max(6, 15% trace) |
| 0.003 C/s floor, `SETTLE_ABS_SLOPE_FLOOR_C_PER_S` (settle and rested) | big: above the real late slope | drift * tau_expected <= 2% of rise; window sized from sigma |
| onset 0.009 C/s, `RESPONSE_ONSET_SLOPE_C_PER_S` | small/noisy | 4 sigma of the LS slope at the window used |
| 180 s rest window, `AUTOTUNE_ENGINE_SETTLE_S` | big: cannot resolve the drift limit | window from sigma and tau_expected |
| 600 s probe, `AUTOTUNE_ENGINE_PROBE_DURATION_S`; 3% K stability | big: fast plateau | probe ends on the A0a tau test, not K stability |
| 4 h phase budget, `AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S` | big: too short; small: too long | min(run cap, 5 tau_est) (tau_est = the early-step value, see Size class); A0a stop when 3 tau_est exceeds the cap |
| 15% of span spread, `AUTOTUNE_MIN_RISE_FRACTION_OF_SPAN` | big: 192 C never refuses | max(5 C, 10 sigma) |
| K_ref 41.7 C/duty scaling, `AUTOTUNE_REFERENCE_K_C_PER_DUTY` | big: unclamped x24 | thresholds from the measured rise, ratio clamped |
| 30 s D filter, `PID_D_FILTER_TAU_S` | everywhere with Td | PI default; if PID, filter Td/8 |
| relay 4 h caps, `AUTOTUNE_RELAY_CYCLE_MAX_S` | big | fixed cycle count, timeout k x Tu estimate |
| 10 s sample, 1440-sample trace | tau 6 h | decimate to keep >= 100 samples per tau |
| M1 fixed 30 min windows, 15 min full-duty timer | small/big | fractions of tau_est and L (sections 2.1, 4) |
| **Exception (2026-12-14, owner ruling d, S2c):** the grey-box detector's tau grid 10 min .. 27 h (`AAZ_GB_TAUS_S`), 5 min bin (`AAZ_GB_BIN_S`), 10 min window (`AAZ_GB_WIN_S`), 0.3 start fraction (`AAZ_GB_START_FRAC`), 0.33 tau cap fraction (`AAZ_GB_TAU_CAP_FRAC`), a3 bound 12 (`AAZ_GB_A3_MAX_X_KCOLD`) | fixed research values: a fit domain, not a tolerance | named defines in the module header, in seconds and derived from the 10 s control sample (`AAZ_GB_SAMPLE_S`), used by the code AND the harness; like the 12-sample start (section 2.1) they are not scaled to the kiln |

**Size class.** From k' and tau_est after warm-up start, refined at the checkpoint. The bounds are the
EARLY-step tau (cold plant, about 300 C): small about 15-60 min (about 8-30 min at T_test), medium 1-2 h,
large 3 h+. Tau at temperature is about 2.3x smaller (radiation), so M1 re-estimates tau at the
checkpoint before it sizes its windows. The class picks method and budgets: a small single-zone kiln
uses the classic step or relay, which is fast and fine there; a large kiln uses all-zones with the
checkpoint and the relay at temperature. The class is reported to the user, never asked.

**Scale-free identification.** The relay adapts its period Tu to the kiln: run a fixed number of
cycles, not a fixed time; size d from the target swing and h from sigma (section 2.1). Gains come from
normalised rules (Kc*Ku, Ti/Tu, or SIMC on a matched FOPDT), which hold whether L/tau is large or
tiny. The size sweep (S1 generator, S4 gate) proves this over the whole range.

## 2. Method

### 2.1 M1, primary candidate: common-mode tune at temperature

1. **Bring-up, through the normal firing machinery.** A built-in, RAM-only profile runs in the profile
   executor on every tuned zone. Ramp lock, thermal guards, the load cap, the mode gate and max_ramp
   apply unchanged. adaptive_tune learning is suppressed for this run. Zones with accepted gains run
   them; zones never tuned run bootstrap PI, RAM-only: Kp = 1/(0.1 (max_temp - 20)) per C, Ti = 1 h,
   Kd = 0, pid_range_c 25 C as first written. **S3 found this limit-cycles** (the duty at the range edge is
   below the hold duty and pid.c clears the integral outside the range). **Decision A, superseded by the round-4 default (coordinator, 2026-12-14,
   section 10):** the bootstrap zone is RAM-only with a wide `pid_range_c` (10 x (max_temp - 20)), Kp = min(1/(0.04
   (max_temp - 20)), 1/(k' x 450 s)) with k' the in-loop warm-up tangent (re-estimated every 5 min until 100 C above ambient, bumpless re-seed), Ti 3600 s x min(1, 0.15/k') floored at 600 s, duty capped at 0.17 until the first k' estimate,
   Kd 0, and at each ramp-to-hold transition 0.3 x the climb duty r/k' is subtracted from the integral. For E3:
   (1) at the checkpoint switch restore `PID_FUNCTIONAL_RANGE_C` and never persist the wide range (Phase-3b bounds a
   neighbour by its own `pid_range_c`, `profile_executor_feedforward.c:528`); (2) M1 bring-up needs a stall/budget
   stop for a dead or very weak zone: every option stalls on the ramp lock until the 3x timeout. The gain adaptation
   beyond A (owner decision B) is measured in section 11. The schedule:
   - **Candle.** 80 C/h to 120 C, then hold up to 1 h (ATCANDLE1 2026-12-24: the hold ends early once every tuned zone has settled, see "ATCANDLE1 as built"; the start form's long warm-up option keeps the fixed 1 h). Skipped when every tuned zone is above 120 C.
   - **Ramp** at the smallest tuned zone's wizard `max_ramp` (ATTIME 2026-12-20: it used to be `min(150 C/h, max_ramp)`; 150 C/h is now only the fallback when no tuned zone has a plausible max_ramp, 0 < max_ramp <= 600), and the achievable rate from k' with
     margin if the owner agrees (section 12, Q3). No slow-down at 573 C.
   - **Checkpoint** at `T_cp = T_amb + f (T_test - T_amb)`, f = 0.75 by default (689 C at the default T_test of 910 C on a 1300 C
     kiln from 25 C; 834 C when T_test is 1105 C). Skipped when `T_cp` is within 100 C of the candle or of the start temperature.
   - **Ramp** on toward the nominal `T_test` (default 70% of the kiln max temperature since ATTIME 2026-12-20, was 85%; the lowest tuned zone's
     `max_temp_c`) and **find it while climbing** (owner 2026-12-14, section 11): the first zone whose power headroom runs
     out ends the climb, judged by the online two-node grey-box detector (b') (owner 2026-12-14, section 11, "S2c"), the reading
     of that zone is `T_test`; then **dwell** (step 2).

   `profile_feasibility` checks the schedule before heat, but only to warn: a bring-up leg the stored model calls unreachable or too fast never refuses the start (the tune measures the real kiln and replaces the model). The start warning then reads "The stored model says zone N cannot reach X on the bring-up schedule; the tune measures the real kiln and replaces it." (UNREACHABLE) or "The stored model says zone N cannot keep up with the bring-up schedule to X; ..." (TOO_FAST), with " (N more zones)" when other zones fail too. Every schedule value is editable in the start
   card (owner, section 11).
2. **Checkpoint.** Hold `T_cp` until the fitted hold duty has converged (owner decision 7: `u_inf` stable within 2%
   across two successive fits, at least 2 fitted tau_u, bounded 15-60 min; the 60 min cap is kept, owner 2026-12-14).
   The duty need not settle: fit `u_i(t) = u_inf + B e^(-t/tau_z)` per zone. Measure:
   - **Hold-duty curve** (built, S2a; this replaces `u_hold,i(T) = u_i(T) - r/k'_i`, which is biased on big kilns because
     the ramp element runs hotter than a soaked hold). Bins of 10-15 min over the ramp-locked stretch are fitted with a free
     constant: `u_b = c + alpha (T - T_amb) + beta (T_K^4 - T_amb,K^4)` (c absorbs r/k' and the ramp's element offset).
     The shape (alpha, beta) is anchored on the soaked checkpoint hold `u_inf,i` at `T_cp`. A fit with alpha < 0 or
     beta < 0 is not a loss curve: no prediction is made. The free constant assumes the element conductance is linear in
     temperature.
   - `k'_i = r / (mean u_i over the last 10-15 min of the ramp - u_hold,i(T_window))`, with the hold duty read from the
     anchored curve at the window's own temperature (B9). Flagged unreliable when r/k' is under 3x the curve's rms.
   - Predicted `u_hold,i(T_test)`, remaining climb time (stretch included) and run time.
   - **Unconverged checkpoint (owner 2026-12-14).** When the hold reached the cap without converging (kilns whose tau_z
     exceeds the cap), the fitted `u_inf` is an extrapolation: the checkpoint prediction is flagged unconverged and can never
     trigger the stop or the relay skip (decision 11, section 11a; a round-4 draft let it stop, 2 false stops of 5 on
     hold_1p10_6h, and was corrected 2026-12-14 round 5). A failed curve fit costs only the run-time estimate.

   Uses:
   - **First-estimate gains.** Zones on bootstrap gains switch to gains from the checkpoint model,
     RAM-only, for the rest of the climb. Every zone's feedforward uses the predicted hold curve.
   - **Stop with a result.** Only when headroom is already gone at the checkpoint: some zone's MEASURED hold duty there
     (the fitted `u_inf` of a CONVERGED hold; an unconverged one is flagged and never stops) is >= 0.85, or the run estimate
     exceeds the 16 h cap. A NaN measurement, no zones or no measurement fail closed (stop). Stop with relays
     off and offer a flagged checkpoint result: K_i at `T_cp`, k'_i, the loss model, gains. No prediction decides the stop or
     `T_test` (owner 2026-12-14, section 11); the prediction feeds only the run-time estimate.
   - **Relay planning.** The relay skip is decided at `T_test` from the measured hold (d_max < 0.1); a hold above about 0.9
     skips it.
   - **Check at `T_test`.** Compare the measured hold duty with the prediction. A difference above 15%
     is flagged "model mismatch", and the loss model is refitted exactly from the two hold points.
3. **Dwell at `T_test` and balance.** Fit `u_i(t) = u_inf + B e^(-t/tau_z)`; stationarity (consecutive
   windows of 0.3 tau_z moving less than 2%) is the verification, not the wait. Minimum 90 min (S2a
   decides whether the checkpoint prior allows 60), maximum 4 h; at the maximum the result is flagged
   "not soaked". `K_i = (T_test - T_amb)/u_inf,i`, using delivered duty (after any load-cap deferral)
   normalised by the realised supply factor `(I/I_ref)^2` of the zone's own CT (I_ref latched at run start). A zone without
   a commissioned per-zone CT runs silently with factor 1 (nominal): no refusal and no accuracy flag (owner 2026-12-14).
   A kiln with ONE CT for the whole kiln and several zones has a safety-only CT: it gives no per-zone power, so every zone
   uses factor 1 and no zone factor is ever derived from it. A ±2% supply walk is about ±4% power, which nearly uses the 5% K gate.
   Stationarity windows are floored on the checkpoint hold's fitted tau (window = 0.3 max(tau_z, tau_checkpoint)): a 6 h
   kiln's fast mode would otherwise set a short window and call an unsoaked dwell soaked (K_i then reads LOW by 3-7%). `w_i = u_i / mean(u)`. The
   feedforward `(T_sp - T_amb)/K_i` is w_i times the common hold duty: the owner's "find how much they
   differ".
4. **Dynamics at temperature (S4 picks the rule).**
   - **Climb (no extra time).** k'_i at the checkpoint and again at the ramp-to-dwell transition,
     same formula. tau_climb = K_i/k'_i.
   - **Relay on the mean.** The engine takes over at dwell end and drives `u_i = w_i u_c`,
     `u_c = u_hold,c ± d`, on the mean of the tuned zones' temperatures, centred on the measured hold.
     - Sizing: start d = 0.1 and grow it until the amplitude a >= 3h, aiming at ±10-15 C. h >= 3 sigma
       (2 C is fine at 0.3 C noise). Clamp per zone `w_i (u_hold,c + d) <= 1`. On S1-like plants Tu is
       about 10 min; d = 0.35 would swing ±44 C. Five cycles take about 1 h. Relay switching stays
       within the normal PWM window, so no extra relay wear.
     - Outputs: Ku_c, Tu_c, and each zone's own describing-function gain `Ku_i = 4 w_i d / (pi a_i)`
       and phase at Tu_c, giving L_i. (`Ku_i = w_i Ku_c` is wrong: the zones' amplitudes differ.)
     - Do not use the secant K_i here: the relay sees the incremental plant.
     - **Skipped** when `T_test` is above the relay headroom (`max_temp - 50 C`, or 0.25 x span on
       small spans) or d < 0.1 is forced by the clamp. L then comes from the tangent L at the cold
       bring-up start, flagged.
5. **Result per zone.** Model K_i (with the loss model), tau = K_i/k'_i, a valid L_i; gains from the S4
   rule. A FULL, QUICK or SKIPPED zone result can be accepted (Accept needs state DONE and no
   run flag in AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS: BLOCKED, SHORT, LIMIT, WINDOW, TIME and the dwell/reach
   stops). An operator Stop (or any abort) during the relay phase ends the run ABORTED and discards the dwell
   result: the no-relay gains rest on sim-derived constants, so they are never accepted. The page warns before
   Stop in the relay phase, shows such gains as "for information, cannot be accepted" with the flag's reason,
   and says why Accept is unavailable after an abort.

   **Saveable on request (atrelay, owner decision 2026-12-23: "show it, I choose to save").** A finished run
   whose only blocking flags are RELAY_SKIPPED or RELAY_TIME, with the dwell done (DWELL_DONE) and the
   plant soaked (NOT_SOAKED clear), is shown with its gains and a note, and Accept is offered. The engine
   rule is `autotune_az_flags_save_on_request()`; Accept and the persist step use
   `autotune_az_flags_accept_ok()`, which allows the same flags. The server checks again, so a page that
   offers the control wrongly gets a 409. `AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS` is unchanged, so the saved
   result layout and its fingerprint are unchanged. Nothing is ever applied by itself: the operator
   presses Accept or Discard. The status field `az_save_on_request` is true exactly when the result is in
   this class. The result is persisted like any other, so it survives a reboot and the field stays true
   after a restore. An old stored result loads as before. Any other blocker set with these two flags
   (RELAY_BLOCKED, SHORT, LIMIT, WINDOW, T_TEST_BUDGET, PINNED_LOW and the dwell and reach stops) still
   blocks, and so does a result with no dwell or an unsoaked plant. The per-zone refusals still apply, so a
   zone whose own result is refused is not written. What saving writes is what any accepted result writes:
   the model K, tau and L per zone (L is `ff_l_s` when finite, else `l_s`), the gains, and the loss model
   only when the run had two points. The note says the relay step did not run (most often because the
   run ran out of time), that the values come from the hold alone and were not cross-checked, and that the
   operator may save or discard and run again at a lower test temperature.
   Which causes reach "saveable": the run ran out of time before the relay step (RELAY_TIME), the 16 h cap was reached in the dwell, the test
   temperature was too close to the kiln maximum for a relay step, and the relay sizing failed for headroom. The scope is wider than "ran out of
   time" because the dwell data is the same in every case: the hold at the test temperature was measured and the plant was soaked, only the relay
   cross-check is missing. The 16 h cap case and the time case are told apart by the relay_time flag and the QUICK kind. A saveable result of
   kind SKIPPED is persisted too (the persist step counts SKIPPED when the result is saveable on request; a result that is not saveable is
   persisted exactly as before).
   *Dwell-only dead time (atrelay review, built as atrelayl2 2026-12-24).* A dwell-only result stores 0.25 x the cold tangent dead time plus one
   heater window as the model dead time (`ff_l_s`): 200 to 216 s on the sim plants, where it used to store the whole tangent plus the window (620 to
   684 s). A relay-checked result stores 68 to 100 s and the true value is 43 to 75 s. The scale is the one package ATTIME applies to a relay result
   that fell back to the tangent: `az_res_simc` builds the model with `az_res_model(w, k, l, true)`. The result field `l_s` keeps the raw tangent, the
   gains path is unchanged (it already used 0.25 x the tangent, floored at 90 s), and a result with a measured dead time is unchanged. Why: the cold
   tangent carries the tube lag at ambient (437 s cold on the owner kiln against 15 s hot), so it overstates the dead time at the test level. Who
   trusts the stored value: the executor's derived PID range (the result's `pid_range_c` and the executor's own derivation use the same formula on
   the same stored value), the feed-forward dead time, and guard 3's rate settle (2 x L, capped at 900 s below 600 C); guard 1's climb floor is
   dominated by tau. A dwell-only result saved by an older build keeps the dead time it was saved with. Measured effect in the e3q sim: pooled hold
   overshoot excess over the oracle on the saveable relay-off runs +1.40 C before, -0.03 C after (ATLOW_STUDY section 13.9). Caveats from the review: the tube-sim firings show no new guard trip only with a current sensor on every zone (the owner's kiln has one); without it one guard 1 trip appears at cone 10 on the x2 plant. On the tube plants the change is better at cone 04 and neutral to slightly worse (over-fire up to +0.23 cone) at cone 6 and 10; the case for it is the e3q hold behaviour and a stored dead time near 3 times the truth instead of 8 to 16 times.
   *Why the note says "less accurate, more so on a small, fast kiln".* The relay-off stress sim shows dwell-only gains overshoot the hold more
   than relay-checked ones, mostly on small fast kilns (table in docs/sim/ATLOW_STUDY.md section 12). "They are usually close" is not supported
   in general, so the note no longer says it.

**Run time, big kiln (1300 C max, T_test 1105 C, T_cp 834 C):**

| Step | Time |
|---|---|
| Candle (to 120 C at 80 C/h, hold up to 1 h; the start estimate counts the full hour, a settled kiln finishes it sooner) | up to about 2.3 h |
| Ramp 120 to 834 C at 150 C/h (fallback ramp; at the owner's 300 C/h and T_test 910 C the owner_real kilns take about 2.5 h from 120 C to T_cp 689 C, 4.8 h with the candle) | about 4.8 h |
| Checkpoint hold | 0.5-0.75 h |
| Ramp 834 to 1105 C | about 1.8 h, plus 0.5-1.5 h stretch near the top |
| Dwell | 1.5-4 h |
| Relay | about 1 h |
| **Total** | **about 12-15.5 h with a 3 h dwell cap; 16.6 h with 4 h, then one cooldown** |

The checkpoint costs 0.5-0.75 h. When the estimate is over the 16 h cap, the start card offers a lower
`T_test`, a shorter dwell maximum, or skipping the relay; the checkpoint re-checks the estimate with
measured data. ISO is N x (a stopped or unsettled step + about 1 day of cooldown).

**What 85% changes:** hold duty is high (weak zones refused before heat or stopped at the checkpoint);
the load cap binds more; supply drift and radiation are larger; the guard margin is about 15% of span
(195 C on 1300 C); the start card warns when `T_test` is within 50 C of the kiln max. The Pico ceilings
stay the backstop only.

**Tuning load.** The result describes the kiln as loaded (furniture, partial load). adaptive_tune later
moves K toward the real ware load. S4 reports the sensitivity: tuned with furniture, fired empty, with
furniture and full.

### 2.2 M2, sim arm only: open-loop balanced step from rest

15% probe on all zones, per-zone duties `u_i = (T_A - T_i0)/K_i` aimed at one temperature, a per-zone
fit. The probe extrapolates K about 10x and an open-loop settle takes about 3 tau, so it is weak on a
big kiln. It stays an S4 arm and is built only if it beats M1.

### 2.3 Phase B (coupling matrix): dropped

Superseded by owner decision 12 (section 11a): autotune measures each zone's own response only (M1). The measured result is in section "S2b result (not adopted)".

## 3. Run sequence and engine changes

- **Orchestrator.** `autotune_engine_run_all(t_test_c, err, cap)`. It starts the
  built-in profile through the executor's normal start, watches it, runs the checkpoint (RAM-only gain
  and feedforward override for the rest of the profile), reads the dwell, then starts the relay. Executor calls are made without `s_at.lock` (order s_exec before s_at). The relay
  starts within a few seconds of the dwell end through a hand-over entry that skips the rested check and
  keeps every other refusal; if another claimant wins the gap, the run ends with the Quick result.
- **Handover to the hold (find it while climbing, section 11).** Past the checkpoint the engine keeps climbing to the nominal
  `T_test`, with the 25 C ramp lock applied unchanged (the setpoint waits while any zone lags it by more than 25 C). Every tick, once
  two 10 min windows of the climb exist, the climb detector (owner 2026-12-14, section 11; record in section 10) runs per zone: the online
  two-node grey-box detector (b'): `u = a1 (T - Ta) + a2 (T^4 - Ta^4) + a3 r + a4 Y_tau` refitted every 10 min on 5 min bins from 30% of
  the way to `T_cp` through ramp 1, the checkpoint hold and the climb so far, judged only at the current reading (no forward prediction):
  gone when `mean(u_commanded, 10 min) - a3 r - a4 mean(Y) >= 0.85`. Every control sample is fed to `aaz_gb_tick` (about 15 lowpass updates
  per zone, cheap); `aaz_gb_refit` (about 70 k flops per zone) runs every 10 min on the autotune worker OUTSIDE the control tick and never
  on the 2960 B `autotune_engine` stack. State per zone `aaz_gb_zone_t`, about 18 kB (float bins 192 x 18 = 13.8 kB, ring 60 x 17 floats = 4.1 kB; three zones
  about 55 kB), allocated once in PSRAM. A zone without a usable fit uses the detector (i) for that zone (`aaz_headroom_gone`; its flat 10 min
  windows of temperature, delivered duty and commanded duty are unrolled from the caller's ring buffer). When one zone reports "gone" the engine rewrites the REMAINING
  ramp into a hold, RAM-only (nothing persisted), for ALL zones at once: the setpoint becomes that zone's reading, which is `T_test`
  (the fired zone's reading, not the mean of the zones), and the profile holds there. The PI then falls from saturation to the hold
  and the dwell begins. If no zone fires the climb ends at the nominal `T_test`; a zone then pinned at full command (mean command
  >= 0.99 over 10 min and out of band) ends the run at `T_test` (test_stop, tested).
- **Tuned set.** Heater zones with relays, exactly one TC (J7 allowed), PID or PID_FUZZY. Excluded with
  reasons: on/off zones, monitor-only aux zones (TC still logged), OFF and BANGBANG zones. One tuned zone
  is enough: M1 then degenerates to a single-zone tune at temperature (w = 1, no coupling).
- **States.** Bring-up shows as the firing; relay uses RELAY_APPROACH/RELAY_CYCLING.
  New fields `az_phase {BRINGUP, CHECKPOINT, DWELL, RELAY}`, `size_class`.
  `is_active_on_zone(z)` is true for every tuned zone from hand-over on.
- **Per-zone runtime.** Heater, guard, element-proof, death-check, onset, `blocked_during_measure`,
  `cycles_reported` and baseline fields move to `s_at.zr[MAX31856_CHANNEL_COUNT]`. Single-zone runs use
  `zr[zone_index]`; outside the A0 changes they stay bit-identical (E1 golden, captured after A0).
- **Relays and load cap.** One combined relay-mask command per tick with `relay_authority_zone_blocked()`
  per zone. Under a cap below the tuned count, phase-offset by cumulative duty
  (`offset_k = W sum_{j<k} u_j`, through `heater_output_seed_phase()`). Refuse the relay if
  `sum u` at the high branch exceeds the cap. Never defer duty silently during identification.
- **Trace.** Decimated so tau fits (section 1.3); per-zone duty and a segment marker in `trace.csv`. The
  8 KB internal RAM floor is unaffected.
- **Budgets.** Bring-up bounded by its schedule plus the checkpoint and dwell caps; relay by cycle
  count with a Tu-scaled timeout. Whole run 16 h (owner).
- **Stack.** Task stays 4608 B on PSRAM; fits run one at a time; persistence only through the flash
  worker or the Accept caller.

## 4. Safety and abort

- **Nothing is loosened.** Pico ceilings, S-trips and thermal guards unchanged. Single exception (E3b): in the target re-settle after the probe, guard 3's off-settle is raised (cap 300 s); its 20 C margin is not loosened. Bring-up keeps the
  firing's guards; relay has per-zone guard state.
- **Abort all.** Any guard trip on any zone aborts and forces every tuned relay off. No result.
- **Start refusals** (before heat, naming the zone): the existing begin-run checks for every zone; every
  tuned zone below `T_test - 100 C`; `T_test` above the kiln max temperature (not the Pico ceiling);
  run estimate over 16 h; schedule feasibility; the load cap (checked in E3o, Q14: not in E3f).
- **Climb rate** stays below the active Pico S8 threshold with margin.
- **Weak or dead element** (replaces the "u = 1 for 15 min" rule, which both misses a dead zone held up
  by its neighbours and false-trips an underpowered top that legitimately runs at 1):
  - Ramp: duty-scaled rate test. Abort when a zone's dT/dt stays below 30% of
    `k'_i (u_i - u_hold,i(T))` for max(10 min, 3 L). Before the checkpoint k' comes from the cold
    start tangent; after it, from the checkpoint.
  - Checkpoint, dwell and relay: abort on any `u_i >= 0.95` sustained for max(10 min, 0.1 tau_est).
  - CT current confirms the zone where configured.
  - Message "zone i or a neighbour: element weak or dead, or TC out of place". A detached TC that reads
    low drives full duty and hits the same abort; the Pico all-TC check is the backstop.
- **Mid-run.** Any profile start is refused while an all-zones run is active (new board-wide check).
  Relay and zone writes return 409. A Pico trip or heat block while measuring aborts. TC open or frozen
  trips guard 6/7.
- **Vents, fans and aux** OFF by default; a start-card option leaves them on their rules (counted toward
  the load cap, segment marker per change, a change restarts the dwell window, result flagged).
- **Reboot.** RAM-only state: IDLE, relays off, nothing persisted; E3 verifies the bring-up profile
  cannot resume or hand over. No resume in v1.
- **S8.** Accept never writes the Pico S8 threshold.

## 5. What gets persisted (on Accept only)

- **DONE result survives a restart (2026-12-18).** The engine writes the unaccepted DONE result once, from the engine task via `bx_flash_worker`, to cfg file `at_az_res.bin` (`persist/autotune_az_persist.h`: CRC32 header, tuned set, signatures, flags, per-zone results). Boot restores it only if the signatures and tuned set still match; the same Accept rules apply, status says `az_restored` + `az_saved_at_s`, and Accept, a new start and the zones page "Discard result" button (the existing abort POST with no run active) erase it. Zone config is still written only by Accept.
- **Persisted result, review fixes (2026-12-19).** The restore runs once on the engine task's tick, only after `autotune_engine_boot_config_ready()` (called by `main_network_http.c` right after `kiln_cfg_store_init()`), a valid zones config with a thermocouple count and no pending kiln-config swap; nothing is erased before then. The record also carries the active kiln_cfg id, a per-tuned-zone hash (tc type, cal offset, gains, model) and a layout fingerprint (sizeof az_result_t, accept-block flags, refused-RF mask; never the firmware version, so it survives OTA). Restore and Accept both require the same hashes (the kiln_cfg id is stored for logs only: saving the live config as a new kiln changes the id but not the zones, so it keeps the result; a swap or import dismisses it); a record failing size, version, fingerprint, CRC or any match is erased. A firing with adaptive tune between DONE and Accept changes the tuned zones and invalidates the result, so Accept before firing or the result may be refused. A kiln-config swap or backup import dismisses it (`autotune_engine_az_dismiss`). A result with a blocking flag or no FULL/QUICK zone is not stored. The store carries an erase generation: a save queued before an erase or a factory reset is dropped on `bx_flash_worker`.
- **All-or-nothing for the set.** `_no_save` setters, then one save: model, gains, fit context
  (`fit_temp_c = T_test`), `autotune_baseline_k_dc = K_i`, the C6 adaptive enable. `ack_unsettled` and
  `adopt_ceiling` apply to the set. Accept also CLEARS the tuned set's coupling cells and diagonal
  (E5, decision 12 note): `zone_coupling_solve_hold/climb` use `coupling_diag_k_dc` and the cells with no
  `model_source` check, so a stale matrix from older STEP coupling runs would override the new effective K
  (11-30% hold under-prediction, cplval75 audit).
- **Every Accept persists a valid model.** tau = K_i/k'_i and a valid L, also for relay Accepts.
- **Single-zone relay model (C2).** Over the last 4 whole cycles (the first after the approach is always
  dropped, so 5 are needed): K = (T_mean - T_ref)/u_mean from the DC means, the secant gain from the absolute
  rise, with u the DELIVERED duty (ticks the heater was on; the min-on floor makes the 0.15 branch 0). tau and
  L come from a MEASURED frequency-response point, not a describing function: with w = 2 pi/Tu (Tu from the
  cycle edge times) the Fourier sums at w of the delivered relay state (on-ticks per 10 s trace sample, one
  byte a sample) and of the stored temperature trace give G = Y1/U1, KN = K/|G|, tau = sqrt(KN^2-1)/w,
  L = (-arg G - atan(w tau))/w, arg G unwrapped into (-2 pi, 0]. Exact for any waveform, hysteresis or duty
  split (sim, delta 0.3/0.43/0.5: K 0%, tau and L within 1%; engine test tau/L within 2%). Refused: arg G outside (-3 pi/2, -pi/4) (not a
  relay limit cycle), KN <= 1, L <= 0, cycle-mean temperature or duty drift above 2%, K/tau/L beyond the zones
  bounds. A model the store rejects still lands the gains. Written ISOLATED with fit context, adaptive
  baseline K and coupling diag K; the C6 adaptive auto-enable stays STEP-only.
  Owner 2026-12-13: saved by default only when T0 (first approach reading) < 40 C
  (`AUTOTUNE_RELAY_MODEL_MAX_START_C`), T_ref = T0. From 40 C up Accept writes gains only unless the
  HTTP accept carries `save_warm_model=1` (zones page box "Save the model anyway (kiln was warm at
  start)", unchecked, never gates Accept); K is then referenced to the cold-junction ambient. Status:
  `relay_model_ok`, `relay_model_needs_confirm`, `relay_t0_c`, `relay_model_note`. The UART accept has
  no override.
- **`model_k_dc` is the effective gain** (technical decision): adaptive_tune already writes it there.
  The old claim that a single effective K is "the safe direction" for other temperatures is wrong: it
  over-predicts hold duty at lower temperatures (+27% at 600 C on rad30, +72% on rad60), and adaptive
  dwell harvests at different temperatures confound `k_dc_ratio`. Fix (C3): persist the two-term loss
  model (alpha_i, beta_i) from the checkpoint and dwell, served through `zone_model_at()`'s unused T_c
  (`zones_config_accessors.c:2887`) to feedforward, feasibility and adaptive_tune.
- **Consumer basis fix (C1, implemented).** `model_source`: 0 unknown, 1 isolated step, 2 effective. All-
  zones Accept and adaptive writes set 2; `effective_k_dc()` and the S8 estimate add the coupling row
  only for 1. Feasibility subtracts the rows of configured zones outside the profile mask from an
  EFFECTIVE gain, floored at
  0.5 x `model_k_dc`. A model always has a source: the setter and validate refuse NONE with k > 0, and a
  backup `"model_source":0` on a model is coerced to ISOLATED. Re-sending the stored k/tau/dead-time
  triple keeps its source (one rule, `zones_config_model_triple_unchanged`).
- **adaptive_tune keeps the accepted rule (C2).** It rescales the current gains by K_old/K_new (Kp goes
  as 1/K under every rule; Ti, Td unchanged) instead of re-deriving SIMC.
- **Coupling provenance.** `coupling_source` (same codes) and `coupling_t_op_c`. The all-zones Accept clears
  the tuned set's cells and diagonal (above); a later single-zone Accept writes that zone only, `model_source = 1`.
- **Migration.** C1 is `ZONES_CFG_VERSION` 27 -> 28; the migration and tail-version backfill label a
  zone ISOLATED when `model_k_dc > 0`, else NONE (not keyed on `tuning_valid`). C3 and coupling provenance take the next version
  through the chain, with backup export/import and `/api/zones`.

## 6. HTTP, web UI, wizard, LCD

- **API.** `POST /api/autotune/start`: `scope=all`, `t_test_c`, checkpoint fraction,
  candle and rate settings, in °C on the wire; optional `long_warmup=1` keeps the fixed 1 h warm-up hold. `GET /api/autotune`: `scope`, `az_phase`, `size_class`,
  `est_remaining_s`, checkpoint predictions, and `zones[]` (actual, duty,
  `w_i`, model, gains, flags, `excluded_reason`); legacy fields describe the first tuned zone.
  `POST /api/autotune/accept`: the whole set.
  `trace.csv`: a column per tuned zone, `duty_z*`, `segment`. Refusals name the zone in `unit_pref`.
- **Zones page.** "Autotune all zones" card: included and excluded zones with reasons;
  `T_test`, checkpoint fraction, candle, rate cap in the user's unit; the estimate; the aux option; the
  note "every element heats together like a firing; furniture only, no ware"; per-zone status, the size
  class, checkpoint predictions, Abort, results with `w_i` and gains, Accept all. Fix the
  stale hint "Not persisted or used by the controller".
- **Wizard step 10.** Recommend all zones on 2+ heater zones and on any large-class kiln.
- **LCD.** No new screens. Regressions only: screen_idle stays awake, the relay-refusal text for every
  claimed relay, the run state while bring-up runs as a firing.

## 7. Simulation plan (before any engine code)

Everything runs on the host through `build_host_tests.ps1`; pass/fail suites are TEST_CHECK
executables. Use S4 for mechanism and ranking; magnitudes wait for the kiln (V2).

### 7.1 Plant (S1: test/sim_plant.c, `sim_kiln`)

**Implemented (worktree `C:\wt\wps1_6d7g8h`, reviewed, not on dev):** EXCHANGE coupling (SOURCE default,
bit-identical), lid loss, supply walk, `ELEMENT_WEAK`, steady state, G_inc/G_sec, and
`sim_kiln_linearise()` with tau_iso, l_apparent, l_raw (from a simulated step and the pid_autotune.c
two-point fit), transport_s and tau_dom. Big presets in `sim_kiln_presets.c`: 3 zones, three-node, tau_dom
3 h, ware 25% of capacity, element-side loss 0.9, sensor delay 120 s + 60 s tip, sensor_bias 0.833,
medium coupling (r = 0.5) on every variant, vstrong r = 10; names `big_uncoupled` (control), `big_rad30`,
`big_rad60`, `big_coupling_weak/medium/strong/vstrong`, `big_underpowered_top`, `big_uneven_power70`,
`big_top_loss_x1p5`, `big_dead_time_x2` (zone delays 120/240/120 s, off the phase fold the x3 delays sat on; `big_dead_time_x3` kept as an alias), `big_load_1x/1p5x/3x`. `bench_source` is a sim sanity case only,
never an acceptance target.

**In progress (S1 ground truth, from the linearised plant's exact frequency response, A + tip filter +
delay):**
- K_dir along a duty direction (the firing direction for M1)
- Ku/Tu at -180° for each zone's own loop and for the w-weighted common mode
- matched FOPDT `tau_u = sqrt((K Ku)^2 - 1)/wu`, `L_u = (pi - atan(wu tau_u))/wu`
- each zone's phase at the common-mode wu
- climb truth `k'_i = P_i w_i/(C_e + C_l)`, `tau_climb = K/k'`

Reference, `big_coupling_medium`: own loop Ku K 12.3, Tu 542 s, tau 1057 s, L 143 s; common mode Ku K
16.1, Tu 552 s, tau 1412 s, L 143 s; k' 0.1353 C/s per duty; tau_climb 8852 s common, 6491 s own. Across
rad60, load_3x and vstrong: Tu 480-580 s, tau 0.8-1.4 ks, L 127-153 s. The two-point step fit is
diagnostic only.

**S1 GT checks (`test_sim_kiln.c`).** `test_frequency_truth` pins the reference numbers above (2%). `test_fopdt_analytic_truth`: one-node plant K 400, tau 1000 s, L 100 s gives Tu 385.0 s, Ku K 16.351; with a 30 s sensor lag Tu 490.3 s, Ku K 13.773 (hand solutions of atan(w tau) + atan(w lag) + w L = pi, 1%). `test_sine_sweep_vs_truth` drives the nonlinear sim with a 0.01-duty sine (dt 1 s, midpoint-sampled input, mean+drift+sin+cos fit): own loops at the truth Tu must show gain K/(Ku K) within 1.5% and phase -pi within 0.02 rad (measured 0.2-0.6%, 0.001-0.002 rad on reference_medium, big_dead_time_x2, both FOPDTs); the common mode at wc with weights (unit and 1/0.8/1.2) must give every zone phase_wc_rad (mod 2 pi, within 0.02 rad, measured 0.002; zone 1 of big_dead_time_x2 is -4.1155), and the mean reading k_common/ku_k_common within 1.5% (0.4-0.5%) at -pi. All in the default run (milliseconds of sim); `KILN_SIM_FULL` adds big_coupling_medium, big_rad60, big_load_3x and big_coupling_vstrong.

**Load node.** `load_c` is the soak mass (refractory plus ware), not ware temperature. S3 must not score
it as ware.

**Implemented (S1b):** `sim_kiln_preset_sized` in `sim_kiln_presets.c`: capacity ~ size^3, loss ~ size^2,
sensor delay and tip fixed, zone count 1-3 (each zone owns 3/zones of walls and mass, so tau does not
depend on it), power-to-mass, coupling (relative to the zone's own loss), load and radiation knobs.
25 named points span a 20 min 1-zone kiln to a 6 h kiln.
- **Labels.** The size labels are tau at T_test (1105 C). Local tau is larger when cold
  (`sim_kiln_size_tau_at_s`: 1.7-2.3x at 300 C for rad 30%). A0a's truth is the 300 C value, so the A0
  presets `small_tau15/30/60` (and pwr 0.7/1.5, bias 0.2/0.5 variants) are labelled by tau at 300 C.
- **Fast-pole share.** The internal conductance stays g_el = 20 g_inc at every size (area-proportional),
  so the element pole C_e/g_el shrinks with size (about 2 s on the 15 min A0 kiln, 9 s on the 60 min one, below the 10 s sample);
  `sim_kiln_step` sub-steps when dt exceeds half the pole (big presets, 54 s pole, take one sub-step, bit
  identical). `sensor_bias` (0.2 / 0.5 / 0.83) is the only fast-pole-share knob. At every hold the soak
  mass sits within 40 C below the reading.
- **Conditioning.** Every preset and size point has own and common phase margin >= 0.2 rad before the
  crossing and |d ln Tu / d ln L| <= 3 for +-2% on all delays and +-2..8% on each zone alone (default run:
  -8/-4/+4/+8% per zone, and the full per-point scan, tau at 600 C and every point's scan only with the
  manual opt-in env `KILN_SIM_FULL`, which nothing sets: default section about 40 s, full about 90 s).
- Common mode accepts per-zone input weights (`sim_kiln_linearise_weighted`) for M1's u_i = w_i u_c.

### 7.2 Identification as pure production functions (S2a: M1, checkpoint, M2)

Functions in `drivers/control/autotune_allzones_ident.c`: the u(t) dwell fit and K_i/w_i; the
checkpoint k', hold curve, two-term loss fit and predictions; the relay-on-mean fit with per-zone
describing-function gains and phases; tangent L; the M2 balance and fit. Tested in `test_autotune_allzones_ident.c` on scripted `sim_kiln` runs, at least 5 seeds,
0.3 C noise, quantisation and supply walk; seed spread reported with every number.

| Estimate | Truth (S1) | Gate |
|---|---|---|
| K_i (dwell, supply-normalised) | K_dir along the firing direction | <= 5%; unsoaked reported |
| w_i | ratio of true hold duties | <= 3% |
| k'_i (checkpoint and dwell entry) | `P_i w_i/(C_e + C_l)` | <= 10% |
| predicted u_hold(T_test) at the checkpoint | true hold duty | <= 10% |
| Tu_c | exact common-mode Tu | <= 10% |
| Ku_c | noise-free sim relay with the same d, h | <= 10%; describing-function bias against exact Ku reported |
| L_i (relay phase or tangent) | L_u; tangent L also against transport + tip | <= max(30 s, 25%) |
| tau | tau_u, tau_climb | reported, no gate |
| Proposed gains on the exact linearisation (own loops and common mode) | n/a | Ms <= 1.7 (or GM >= 2) |

Every gate is run across the size sweep. The sensitivity sweep (noise, supply walk, R) picks the
default R.

*S2a as built (`autotune_allzones_ident.c/.h`, `test_autotune_allzones_ident.c`).* Pure double functions on caller
arrays: `aaz_exp_fit` (u_inf + B e^(-t/tau), optional prior tau), `aaz_dwell_balance` (K_i, w_i, stationarity with a window
floor), `aaz_hold_curve_fit_offset` (sign-checked, with rms) + `aaz_loss_anchor` + `aaz_kprime`,
`aaz_loss_two_point` (T_test refit), `aaz_checkpoint_plan` (round 4: stops only when a MEASURED checkpoint hold is >= 0.85 or the run estimate is over the cap; NaN stops), `aaz_headroom_gone` (the find-it-while-climbing detector, three selectable candidates, section S2a round 4), `aaz_fopdt_from_ku_tu`, `aaz_fopdt_at_w`, `aaz_ultimate_point`, `aaz_step_fit` + `aaz_m2_balance_duties` (M2). Duty is
DELIVERED duty (`aaz_delivered_duty`: commanded x supply factor, the factor is an input). Harness: scripted `sim_kiln` runs
(rest, duty step with tangent L, PI ramp to T_cp at 150 C/h with a duty backoff (x0.85 per 5 min while the mean duty is above 0.85, floor 25%), checkpoint hold
20-60 min, climb past it until the headroom detector ends it or the nominal T_test is reached (from the second ramp on the rate is also capped at 0.8 k'_ramp (0.9 - u_hold(T)) from the running curve, `KILN_SIM_NOCAP` removes the cap), dwell >= 90 min until stationary and converged, relay on the mean), 0.3 C noise, MAX31856
quantisation, +-2% supply walk, 5 seeds, all 25 size points, 14 big presets and 9 chosen-hold presets (hold 0.70 .. 1.50 at the nominal T_test; the full sweep is the default, about 30 s for both supply cases; `KILN_SIM_QUICK` runs a subset; `KILN_SIM_TABLE` prints every row, `KILN_SIM_SEEDS` every seed, `KILN_SIM_ONLY=<substring>` filters presets, `KILN_SIM_DETECT=i|ii|iii` picks the detector, `KILN_SIM_REPORT` skips the gates,
`KILN_SIM_GEN` prints the known-miss entries the numbers need). The PI takes its gains from the exact linearisation (it
stands in for the bring-up controller; S3 verifies the real one). Gated in TWO supply cases, each against its own table
(`k_miss`, `k_miss_noct`): a per-zone CT model (each CT reads I = g I0 sqrt(supply) + 0.1 A offset + 0.1 A noise, 0.1 A
LSB, I_ref latched over the first 12 on-readings of the CHECKPOINT HOLD, 3 min filter, restart after a long off period;
factor = (I/I_ref)^2; R(T) rising 5% to 1300 C and an ADC reference drift 0.3%/sqrt(h) (clamp 1%) in the reading) and no CT
(factor 1). R(T) is in the plant too (round 4): delivered power is V^2/R(T), the truth hold duties are COMMANDED duties
(plant duty x Ct), and the CT-derived factor tracks the true delivered-power ratio to the latch within 3.9% at a 5% walk (bound
4.7%). The CT model parameters are harness choices (sim only; production reads the real CT, nothing to build).

Deviations from the text above, from the sim (all built as listed in production; confirmed 2026-12-17):
- **Hold curve** (section 10). The literal `u - r/k'` per bin is biased: k' reads 12-17% low on big presets and predicted
  u_hold(T_test) is +28..+76%. Built: free-constant bins anchored on the soaked checkpoint hold (`aaz_hold_curve_fit_offset` + `aaz_loss_anchor`, `autotune_engine_allzones_fit.c:242`). The literal `u - r/k'` form is `aaz_hold_curve_fit`, used by `aaz_checkpoint_solve` and the host test; `upred_lit` / `kp_lit` exist only in `test_autotune_allzones_ident.c`. The sign check (alpha, beta >= 0)
  now refuses the fit on long-tau kilns and on loaded ones where the free constant absorbs the curve (size_6h: the old
  +53..93% predictions were this). No prediction means no stop and no relay skip.
- **Tu_c.** The relay's oscillation period differs from the exact Tu by 1-32% (`Tu_raw`, median 6.5%). Tu_c is the ultimate period of the
  FOPDT matched at the measured gain/phase with the incremental K from the two-point loss model. The Ku_c gate compares the
  relay's own 4d/(pi a) with the noise-free relay (as written); it differs from the exact Ku by 3-28% (`DFbias`, median 9%), the
  matched Ku (`aaz_ultimate_point`) by 0.1-9% with the CT model (`Ku_vs_exact`, median 2%, gate 10%; no CT: 3 presets 10-16%, in `k_miss_noct`). **S4 must use the
  matched Ku and Tu, not `ku_c_df`.**
- **K_i for L_i.** The relay phase fixes L only given the INCREMENTAL gain, from the loss model, never the secant.
- **Dwell minimum stays 90 min** (K@60: free worst 31%, with the checkpoint tau as prior worst 21%; median 2.8% / 2.2%).
  Stop rule: stationarity AND u_inf convergence (2% across 10 min), median dwell 90-130 min.
- **Stationarity window floor.** `aaz_stationary` windows are 0.3 max(tau_z, floor); the window is never under 5 min (tau floor 1000 s). Measured on K_i (signed; the plan's
  "reads high" was wrong, the 6 h kilns read LOW): no floor, size_6h_3z K -4.2% mean (worst -6.7%, 6.7% over the gate, dwell
  92 min); floor = checkpoint hold tau (built, the default): same; floor = climb tau K_secant/k'_cold (`KILN_SIM_FLOOR_CLIMB`):
  size_6h_3z -3.0% (worst -4.3%), size_6h_2z -2.6% (-3.7%), big_load_3x -3.6% (worst -5.5%, still over), dwell 118-120 min.
  Neither reports "not soaked" on the 6 h kilns within the 4 h cap. The climb tau was recommended but NOT adopted: as built the floor is the checkpoint hold tau (`hold_tau_s` in `autotune_engine_allzones_fit.c`, with a 5 min span floor); kilns that stay unsoaked inside the cap end flagged, not stopped.
- **Checkpoint hold.** 20-60 min, until u_inf is stable within 2% across fits and 2 fitted tau_u have passed (the
  turning-point detector is not built). Cap kept (owner 2026-12-14). Round 4: the stop at the checkpoint is decided on the
  MEASURED hold (>= 0.85) of a CONVERGED hold; an unconverged hold (6 h kilns, load 3x, rad60) is flagged and never stops (owner,
  decision 11; round 5; the round-4 draft let it stop: hold_1p10_6h 2 false stops of 5). Counted as `cp_deferred_stop` (by design).
- **Small-kiln k'.** The reliability flag (r/k' >= 3x the curve rms) flagged nothing and was removed: du/rms is 20-50 on
  the small kilns that miss by 15-60% (the error is the anchor offset, not the fit rms). The alternative named by the fix
  list, the cold-start tangent k' (plan 1.3), agrees with k'(T_test) with a median error of 200% (worst 620%) on this
  sweep, so it is not a substitute. No third rule built (as built: the small-kiln k' misses stay listed and are accepted; the bring-up side is KNOWN_ISSUES AUZ-01).
- **Ramp rate (decision 9)** is built in the harness as a duty backoff (rate x 0.85 per 5 min while the mean duty is above 0.85,
  floor 25% of 150 C/h) on the whole climb, plus on the second ramp a cap 0.8 k'_ramp (0.9 - u_hold(T)) from the running hold
  curve (never under 20% of 150 C/h). The k'_cold cap of the first design never bound (k'_cold is 1.5-3x the hot k') and is gone.
- **Sample arrays.** `sizeof(aaz_dwell_t)` = 240 B, `aaz_relay_fit_t` 160 B, `aaz_loss_t` 40 B (MSVC x64). The harness trace
  buffer is 0.86 MB (12000 samples x 3 zones x 3 arrays of double). Float arrays were not measured. As built: production keeps float stores and double fit scratch (`dscr[2][500]`, `dwd[1440]`, about 11.5 kB) both in the PSRAM workspace (`autotune_engine_allzones.c:464`).

*S2a gate results* (5 seeds per preset, worst zone; full sweep, 42 presets; "median" = median over presets of the seed mean,
"worst" = the worst single seed of any preset; "over" = presets with at least one seed over the gate):

| Gate | CT model: median / worst / over | No CT (factor 1): median / worst / over |
|---|---|---|
| K_i <= 5% | 1.3% / 7.2% / 3 (size_6h_3z, size_6h_2z, big_load_3x) | 1.5% / 8.6% / 4 (size_6h_3z, size_6h_3z_load3x, big_top_loss_x1p5, big_load_3x) |
| w_i <= 3% | 0.2% / 0.7% / 0 | 0.0% / 0.8% / 0 |
| k' checkpoint <= 10% | 6.4% / 63% / 12 | 5.2% / 64% / 16 |
| k' dwell entry <= 10% | 5.9% / 30% / 12 | 8.3% / 282% / 19 |
| predicted u_hold(T_test) <= 10% | 7.2% / 91% / 10 | 11.5% / 81% / 29 |
| Tu_c <= 10% | 4.2% / 8.2% / 0 | 4.3% / 13.6% / 5 (size_6h_3z/2z, pwr0p7, 6h_load3x, hold_0p94) |
| Ku_c <= 10% (vs noise-free relay) | 1.6% / 8.4% / 0 | 2.0% / 8.1% / 0 |
| L_i relay <= max(30 s, 25%) | 17.5% of gate / 86% / 0 | 17.6% / 81% / 0 |
| L tangent <= max(30 s, 25%) | 79% of gate / 215% / 18 | 78% / 152% / 15 |
| M2 K <= 5% where it settles | 1.8% / 5.0% / 0 (settles on 16 of 42) | same |
| CT factor tracking | 1.8% / 6.0% | n/a |

The factor-1 case is hurt where the supply walk matters: u_hold prediction (29 of 42 presets over, the anchor carries the
supply level), Tu_c, k' at dwell entry. K_i and w_i barely move at a +-2% walk (the median K stays at 1.5%).
Per-preset known misses with numbers (not loosened; both tables assert each still misses and each NOMEAS stays unmeasured):
`k_miss` (CT, 59 entries) and `k_miss_noct` (90 entries) in `test_autotune_allzones_ident.c`. Tangent L entries carry the
sign and a bound in gates: big kilns +1.0..1.2 gates (conservative, +25..30% of L_u), small kilns -1.1..-1.6 gates
(aggressive; small_tau15_b20 -1.49). Others: small-kiln k' (15-64%), predicted hold on 6 h kilns and load 3x (unconverged),
K_i on 6 h and load 3x, the pred error on rad60 / pwr1p5 / load 1.5x (10.6-15%). Every seed ends in one of: reached `T_test`,
stopped at the checkpoint, stopped at `T_test`; and in one of: k' measured, flagged, ramp saturated, no curve. The commanded-duty
dwell fit has a median error of 1.8% and a worst seed of 24% under +-2% (it misses the 5% gate under a 5% walk), so the
supply factor is load-bearing: with no CT a 5% walk misses K on some seed (`test_supply_normalisation`).

### 7.3 Closed-loop firing evaluator (S3: `test/sim_firing_eval.c/.h`)

An N-zone loop from the real `pid.c`, `heater_output.c`, `zone_coupling_solve.c` and
`profile_executor_feedforward.c`, following the `sim_credibility_gate_closedloop.c` fakes and the
firmware's feedforward path. Profile: 150 C/h to 600 C, 30 min hold, then 300 C/h to the peak (1000 C
and 1220 C on big presets, scaled on the size sweep), 15 min hold. Metrics from `firing_score.c` plus:
reaches peak and time to peak, dwell-entry overshoot, ramp RMS, zone spread on ramp and hold, settling
to ±2 C, relay cycles, energy. All scored on the readings, never on `load_c`. S3 also verifies the
bootstrap PI (section 2.1) and the checkpoint gain switch.

**Implemented (S3, `test/sim_firing_eval.c/.h`, `test_sim_firing_eval.c`, own host-test executable
`sim_firing_eval`, default run about 10 s).** `sfe_run(cfg, &result)`: `sfe_cfg_t` holds the `sim_kiln_cfg_t`, per
zone `{pid_cfg, FF model k/tau/L, coupling row, coupling diagonal}`, a segment list (ramp rate, target, hold),
fidelity switches (taper, Phase-3b correction, bumpless re-seed on neighbour-set change; firmware defaults on),
an optional ramp lock (25 C, one-sided, as `profile_executor.c`), a per-tick trace callback, and the checkpoint
hook (`cp.t_cp_c`; when the MEAN reading first reaches it, the zone set is replaced by `cp.after` and/or edited by
`cp.cb(ctx, info, zones)`, then each zone is re-seeded bumpless). It links the real `zone_runtime_t`/`s_exec`
(`profile_executor_internal.h`), `zone_feedforward()`, `zone_taper_climb_rate()`, `pid_update_terms()`. Metrics
are on the quantised readings: reached peak and time to peak (smoothed 300 s reading within 2 C), ramp max err
and RMS, entry overshoot per hold, zone spread on ramp and hold, settle to 2 C, relay cycles, energy, max rate,
FF infeasible ticks and which FF path ran, `firing_score` sub-scores. A smoothed (300 s) reading is used for the peak test and the bound checks. Raw swing is a controller effect,
not plant ripple: a PID range narrower than the error the hold duty needs clears the integral and limit-cycles.
- **Sweep reproduction.** `sfe_cfg_sweep_compat()` (no taper, no 3b, no re-seed) reproduces three
  `sim_wide_temp_sweep` scenarios (BASELINE 60 C, the 90 C infeasible extrapolation, the 110 C power_scale 5
  radiative run): ticks, per-zone ramp_max_err, dwell_offset, low_T_overshoot, ff_hold, max rate, infeasible tick
  count and first tick all equal the sweep exe's printed values (2 decimals).
- **FF path.** Measured diagonal: coupled matrix on every tick, hold duty equals an independent 3x3 solve (2e-4);
  diagonal not persisted: `MIXED_PROVENANCE`, duty `(T-Tamb)/K`; one zone: `NO_NEIGHBORS`, 1x1.
- **Checkpoint switch** (one-node plant, K 1200 C, tau 1500 s, hand-computed SIMC gains): two triggers,
  `SFE_CP_ON_REACH` (mean reading reaches T_cp) and `SFE_CP_END_OF_HOLD` (end of the checkpoint hold segment: the
  plan's real timing, the callback gets the whole run trace with `hold_begin` marking the hold, so S2a's fit can
  run on it). Identical to the bootstrap run before the switch; FF hold `(T-20)/1200` and climb
  `rate tau/K = 0.052083` after it; post-switch tracking RMS 3.46 C vs 7.02 C. Zones are re-seeded through the
  firmware's `seed_bumpless_with_ff()`.
- **Firmware paths proven live:** the taper, the Phase-3b correction and the neighbour-set re-seed each have a
  counter in the result and an A/B test (taper and Phase-3b change the result; the membership re-seed happens only
  at tick 0 of a standard profile, where u_ff = 0 and the bumpless seed is a no-op, so its A/B asserts an IDENTICAL
  result; a differing result needs a scripted mid-run membership change, listed for S4); the ramp lock zeroes the FF climb on locked ticks (0 such zone-ticks).
  Ramp lock defaults to 25 C. **Limitation:** auto-stretch and the arrival-gated hold (on by default in the
  firmware, `ramp_assist_cfg.c`) are not modelled, so lock and total times are freeze-only upper bounds.
- **Bootstrap PI** on the M1 bring-up to T_cp = 834 C (candle, 150 C/h, 45 min hold), ramp lock 25 C, on
  `big_uncoupled`, `big_dead_time_x2`, `big_top_loss_x1p5`, `big_uneven_power70` (the last three asymmetric;
  `KILN_SIM_FULL` adds `big_coupling_medium`, `big_rad60`, `big_load_3x`, `big_coupling_vstrong`,
  `big_underpowered_top`, all green). The plan's gains (25 C range, Kp 0.0078) limit-cycle: 44 C p-p at the
  hold, 17% of ticks out of band, 38 C lag. Measured fixes (lag / overshoot / hold p-p):
  (a) wide range only 25 / 27 (32 on rad60, load_3x) / 12-16 C (integral windup);
  (b) re-seed on range re-entry: same as (a) where the error never leaves the range, -23 C short and 28 C lag on
  `big_uneven_power70`; (c) Kp 1/25 with the 25 C range: lag <= 25 C but 33-48 C p-p; (e) (a) + Kp 1/25: 37-52 C p-p;
  **(d) = the start gains of coordinator decision A (section 10): (a) + Kp = 1/(0.04 span): lag <= 14, overshoot <= 15 (16.5 FULL), p-p <= 7 C, ends within 15 C of
  T_cp, no ramp lock needed, 7.8 h, max rate 14 C/min.** Bootstrap alone is not meant to hold a hot peak: the
  checkpoint switch takes over.
- **S4 wiring.** Build one `sfe_cfg_t` per arm. For the checkpoint use `SFE_CP_END_OF_HOLD` with `hold_seg` = the
  checkpoint segment and a `cb` that runs the S2a checkpoint fit on `info->trace` (the fit happens at the END of
  the checkpoint hold, as in 2.1) and writes gains and the FF model into `zones[]`; `cp.after` takes a
  precomputed set. Score with `ramp_rms_c`, `final_entry_overshoot_c`, `ramp_spread_max_c`/`hold_spread_max_c`,
  `relay_cycles`, `reached_peak`; the sweep scenarios are the falsifiability anchor.

### 7.4 Decision gate (S4: `test/sim_autotune_ab.c`, run and check scripts)

- **Arms**, each mapped to the config the firmware would hold, then fired in S3:
  - ORACLE: the same rule on the exact linearisation (the reference)
  - M1-SIMC with L = tangent L + tau_fast/2; M1-SIMC half-rule; M1-TL from the relay; M1 climb only;
    M1 PID with Td = tau2, filter Td/8 (A6)
  - M2
  - ORACLE-B: M1 plus the exact `G_sec` from the sim truth (one arm; closes decision 4's build gate formally;
    expected to fail, per the S2b research)
  - ISO, today's and after A0 (informational)
- **Prior from the review** (linear check, fast share 0.24, L 180 s): SIMC on climb k' PI 44% overshoot;
  PID Td 90 s 13%; TL relay PI 6%, 31 min; SIMC half-rule L = 322 s PI 2%, 60 min. Sweep sensor_bias
  0.2/0.5/0.83.
- **M1 passes against ORACLE, per scenario** ("s" = seed spread):

  | Metric | Allowed |
  |---|---|
  | Overshoot | <= ORACLE + max(0.5 C, s) |
  | Ramp RMS | <= ORACLE + 10% |
  | Spread | <= ORACLE + max(0.5 C, s) |
  | Relay cycles | <= ORACLE + 10% |
  | Reaching peak | wherever ORACLE does |

  The gate picks the gain rule and whether the relay step is kept. Tuning wall time and the ISO
  comparison (owner decision 6) are reported. ISO fails on big kilns for identification reasons, so it
  cannot serve as the control.
- **Size sweep.** The same code and constants pass the 7.2 and S4 gates on every generator point, and
  A0a's slow-kiln stop never fires on small or medium kilns (20 seeds each).
- **Owner's claim, reported** for ISO on every big preset: whether steps settle, whether each zone alone
  reaches `T_test`, whether single-zone target/relay at `T_test` is refused, and how the config fires.
- **Asymmetric coupled presets required.** The gate runs on asymmetric coupled presets (unequal zone power, loss
  or dead time: `big_uneven_power70`, `big_top_loss_x1p5`, `big_dead_time_x2`, `big_underpowered_top`). On
  symmetric presets every zone behaves identically and coupling is invisible (`big_uncoupled` and
  `big_coupling_medium` give bit-identical S3 runs). S4 asserts that a coupled and an uncoupled asymmetric preset
  give different results, so a gate that cannot see coupling fails.
- **Guards.** S4 links the real `thermal_guard.c` (guards 1, 2, 4) into the evaluator run and asserts no trip;
  S3's rate and overshoot bounds are proxies only.
- **Falsifiability.** Negative control on `big_uncoupled` with equal power: M1 within s of ORACLE, and
  the own-loop and common-mode oracles agree within s; a "win" there voids the gate. Unequal dead
  times: reported, no guard trip.
- **Phase B build gate (decision 4, dropped by decision 12).** ORACLE-B must beat M1 by more than s on spread or
  overshoot in the strong-coupling presets; the S2b consumer check says it will not, so this arm only closes the gate.
- **Load sensitivity.** Tuned with furniture, fired empty, furniture and full.
- **Outputs.** `docs/audits/autotune_all_zones_sim_<date>.md`; `check_sim_autotune_ab.ps1` runs a fixed
  4-scenario subset fast enough for `-Fast`.

### 7.5 Engine-in-the-loop (`test/sim_autotune_engine.c`; E2 builds it, E3 adds cases)

Real `autotune_engine*.c` with stubs extracted to `autotune_engine_host_stubs.h`; `MAX31856_read_all`
reads `sim_kiln`; relay writes through the real `heater_output.c`; fake tick; the executor faked at its
start, status and stop API. Cases:

1. A single-zone STEP and target run match the post-A0 golden; A0a stops every big preset and no small
   one; target mode aborts on projected overrun and on reading > target + margin.
2. M1 meets the 7.2 gates on each preset; a one-zone kiln runs M1 cleanly.
3. Hand-over within 5 s; a claimant in the gap ends the run with the Quick result.
4. Checkpoint: `big_underpowered_top` stops at the checkpoint with a flagged result; an estimate over
   16 h stops there; checkpoint gains are RAM-only and never persisted on abort; a forced 20% loss
   change after the checkpoint raises the mismatch flag at `T_test`.
5. Dead element in zone 1 aborts naming zone 1, relays off, nothing persisted; an underpowered top at
   u = 1 still rising does not abort; 50% weak completes or is refused/stopped with the reachable max.
6. Element dies mid-relay: abort with the per-zone block.
7. TC open, frozen or detached mid-run: guard 6/7 or the rate-test abort.
8. On/off and monitor-only aux zones excluded, relays never written, aux TC logged.
9. A J7 zone is tuned; the Pico link drops: sensor-invalid abort.
10. A profile start mid-run (tuned-zone and non-tuned-only profile) is refused; the run continues.
11. User abort in each phase: relays off within 1 tick, no persist; after the dwell, the Quick result.
12. Pico trip or heat block while measuring aborts, no result.
13. Reboot: IDLE, no hand-over, nothing persisted.
14. `T_test` above the kiln max or an estimate over 16 h is refused before heat.
15. Load cap below the zone count: cumulative offsets never exceed the cap, duty within 1%; `sum u` over
    the cap refused.
16. Update while running refused; start during an update refused.
17. Unit F: every refusal and abort temperature in F.
18. Accept with an injected persist failure on zone 2 commits nothing.
19. All-zones Accept clears the tuned set's coupling cells and diagonal (stale matrix seeded first; hold feedforward
    uses the new effective K); single-zone accept after all-zones writes that zone only, `model_source = 1`.
20. Aux-on option: rules followed, dwell window restarted on change, result flagged; off: never written.

## 8. Validation

- **V1 (bench) dropped.** The 4 W fixture is gone. Bench-derived data survives only as the
  `bench_source` sim sanity preset, never an acceptance target.
- **V2, kiln (needs the owner's go-ahead).** Quick at about 300 C, then at the working `T_test`, then one
  ordinary firing against the previous record (overshoot, spread, ramp error). Compare the checkpoint
  prediction with the measured `T_test` hold. Watch `k_dc_ratio` over the next firings.

## 9. Work packages

Each package is one Sonnet agent, lands on dev with targeted checks, and negative-tests every new check
with `tools/negtest.ps1`. **E-packages start only after S4 passes.** Order: S1 land, S1b, A0a, A0b (same
files, sequential), C1 land, C2, S1 ground truth, S2a, S2b (measured, not adopted), S3, S4, C3, E1-E9 (E4 dropped).

| WP | Content | Acceptance | Negtest target |
|---|---|---|---|
| S1 | **implemented** (`C:\wt\wps1_6d7g8h`): plant, presets, linearisation | land on dev | as built |
| S1b (implemented; the FULL run `KILN_SIM_FULL=1` is manual, opt-in) | size generator + small-kiln presets (section 7.1) | generator points hit tau_dom = size x 3 h within 2% at every size; A0 presets hit their tau at 300 C within 2%; soak mass within 40 C of the reading | swap the area/volume exponents -> tau test fails |
| A0a **(implemented)** (must add the small_tau30/60 pwr0p7/pwr1p5 and small_tau15_b20 / small_tau30_b50 variants it relies on to its default set, or run them itself) | tau estimator, slow-kiln stop (STEP, target, probe), target 75% projection, overrun abort, target-mode guard setpoint, scale clamp | big presets stopped by onset + 75 min, relays off, message; small/medium sweep points 20 seeds, zero stops, asserting on the measured tau_est of small_tau60 (<= threshold/1.2), not its label; target overrun cases | threshold / 30 -> small-kiln no-stop test fails; disable stop -> big-preset test fails |
| A0b **(implemented)** | settle by remaining rise, flags, tangent L + floor, refuse L_raw < -0.05 tau, no lambda = tau, thermal_guard floor, LS asymptote window, rested check, PI default, the scaled constants of section 1.3 | `test_pid_autotune.c` on S1 traces: no big preset ends settled with all flags true; small kilns still tune; Ms gate on the result | restore the 50 s window -> big-preset settle test fails |
| C1 | **landed** 4504e4c75: `model_source`, 27->28, consumers | land on dev | as built |
| C2 | **implemented**: adaptive_tune rescales gains by K_old/K_new; relay Accept writes an ISOLATED model (K from whole-cycle DELIVERED-duty means, tau/L from a measured Fourier frequency-response point, duty and temperature drift gate, paired writes, saved by default only below 40 C start, override above) | adaptive keeps TL gains; relay Accept writes a model | re-derive SIMC -> rule-kept test fails |
| S1 GT **(implemented)** | frequency-response ground truth (section 7.1) | reference numbers reproduced | perturb the delay term -> Tu test fails |
| S2a **(implemented)** | M1, checkpoint and M2 pure functions + tests | 7.2 M1 and checkpoint gates over the size sweep | commanded instead of delivered duty; drop the hold centring -> gates fail |
| S2b | **measured, not adopted (owner 2026-12-14, decision 12).** Result: section "S2b result (not adopted)"; code not landed | n/a | n/a |
| S2c **(implemented)** | the climb detector (b') (`aaz_gb_*`, owner 2026-12-14, section 11): per-sample lowpass bank, 5 min bins, 10 min refit, measured-duty metric, (i) as the no-fit fallback; sweep gates, regenerated k_miss tables | pooled sweep outcome (false triggers 0, MAE, mean, early/late, hold at `T_test` <= 0.91), no fallback in the sweeps, the (i) fallback test | drop the tau cap, Y as lowpass of bin means, drop a3 > 0, fire on predicted duty, never fall back to (i) -> tests fail |
| S3 **(implemented)** | `sim_firing_eval.c/.h`, bootstrap PI check | reproduces `sim_wide_temp_sweep` within float noise; FF path matches the provenance gate | force the 1x1 path -> selection test fails |
| S4 **(implemented; gate not met, see "S4 result")** | A/B harness with ORACLE and one ORACLE-B arm (M1 + exact `G_sec`; no M1+B), size sweep (S4 must pull the small pwr/bias variants into its sweep; the FULL conditioning run is opt-in), scripts, audit doc | verdict with exit code; negative control passes | make the control show a win -> check fails on a doctored CSV |
| C3 **(implemented)** | zones 28->29 (`loss_*` per zone, tail), kiln store 3->4 (blob cap 896->1152), `zone_model_at(T_c)` serves it; consumers: FF (re-read at the setpoint each tick), feasibility (at the segment target), adaptive_tune (dwell rise normalised to the fit temperature); validated setter, backup, `/api/zones_diag` read; no producer (E3/E5) | FF hold duty at 600 C (plumbing, plant's own law): loss model -0.0% vs single K +26.7% (rad30) / +72.8% (rad60); non-circular (+-2% noisy hold duties, fit at 829/1105, eval 600): -4.8% / -5.8%, close fit points 900/1000: -12.4% / -15.3%, extrapolated 750/1000 -> 1250: -6.4% / -5.2%; a plant with an extra T^3 term: see `test_sim_firing_eval.c` output; feasibility 600 C verdict matches plant | ignore T_c -> 600 C test fails |
| C3 choices **(decided, coordinator 2026-12-14)** | (1) **DECIDED: extrapolate** above `loss_t_hi_c` up to the zone's `max_temp_c`, clamp beyond it, never fall back to the single K (fallback was 10-50% off and jumped at t_hi; extrapolation <= 12% at 1285 C); below ambient+5 evaluate at ambient+5; a loss model whose `model_fit_temp_c` is unknown or outside [ambient+5, t_hi] is refused (setter, config validator, backup import) and the fit-temperature setter refuses to move out of that range; (2) `model_k_dc` is the gain at `model_fit_temp_c` and the loss model gives only the shape (alt: absolute K from alpha/beta); (3) tau scales with K; (4) a changed single-K write clears the loss model, adaptive/same-triple keeps it; (5) feasibility coupling rows not scaled with temperature; (6) adaptive_tune K_old/K_new rescale unchanged, coupled/joint refine not normalised; (7) no POST key, read-only on `/api/zones_diag` (zones page headroom); (8) **DECIDED: keep** the store bump and the loss model inside the zones config; `ZONES_CONFIG_BLOB_MAX_SIZE` raised to 1152 (E3/E5 headroom; the swap record handles every size, `docs/CONFIG_MIGRATION_CHAIN.md` 4.1a); (9) bounds alpha <= 0.5, beta <= 1e-9, K(t_hi) in [1, 5000]. Choices (2) (3) (4) (5) (6) (7) (9) accepted as written (5: scale feasibility coupling rows once E3 data exists) | | |
| E1 **(implemented)** | `s_at` per-zone runtime refactor (`s_at.zr[]` of `at_zone_rt_t`, `AT_ZR()` = `zr[zone_index]`; zone baseline arrays and `per_zone_blocked` left as they were) | prestart tests; golden unchanged; stack budget green | mis-index `zr[]` -> prestart tests fail |
| E2 **(implemented)** | `test/sim_autotune_engine.c` + `autotune_engine_host_stubs.h` (stubs extracted from the prestart test, shared): real engine vs the S1 plant (4-stage distributed sensor lag, noise 0.1 C) at 1 s ticks, relay writes feed the plant; golden STEP fits on `small_tau15_b20` / `small_tau30_b50` (DONE, settled, K within 2% of the plant steady state), pure-delay sensor case (settles since E3a); A0a stops 7 big presets; ~10 s. Not covered (E3): relay runs. **E3a (hardening, implemented):** (iii) target probe duty floored at effective min_on x 1.25 / window (0.208 at 60 s / 10 s, cap 0.5, `autotune_probe_duty_for_cfg`); (ii) element-death relative drop must persist one heater window (real death detected 60 s after the drop reaches 5 C, pinned); (i) settle slope on a heater-window boxcar mean (`pid_autotune_settled_by_remaining_cap_win`; dist golden re-pinned 5820 -> 5880 ticks, pure-delay golden now settles at 5820). |
| E3 | **split into E3c-E3q, see "E3 split (2026-12-15)" below.** M1 orchestrator: bring-up with bootstrap PI, checkpoint, dwell fit, hand-over, relay sizing, rate-test and u >= 0.95 aborts, board-wide profile refusal, offsets | 7.5 cases 2, 3-5, 6-17, 20 | remove the board-wide profile refusal -> case 10 fails |
| E3a **(implemented, review fixes)** | target probe duty floored at effective min-on; refused (no run) when the floored duty cannot render a partial duty (on_ms < min_on or window - on_ms < min_off; the old 0.5 cap rendered OFF); element-death drop persists one heater window (counter reset on recovery; up to 600 s at ZONE_HEATER_WINDOW_MS_LOAD_MAX; used as 60 s); STEP settle slope on heater-window boxcar means (sigma scaled by sqrt(k)). Open for the next E3 package: guard-3 post-probe trip, identify-duty floor at min_on | prestart + `sim_autotune_engine` (probe K within 10 %, death reset/exact-need, refusal) | negtest: probe fit duty back to 0.15 (x2), counter never reset, min_off refusal removed, boxcar sqrt(k) removed |
| E3b **(implemented, review fixes)** | (1) guard 3 post-probe false trip: in the target re-settle only, `off_settle_s` floored at L + tau ln(max(1, A/(tau r))) from the probe fit, cap 300 s (normal case unchanged; stuck heat trips at 300 s, 73.8 C of rise on the 0.2x-power sim plant, was 190.9 C at a 600 s cap); the 20 C margin check is delayed too, **guard 3's margin is NOT loosened (coordinator decision)**; covered in that window only by guard 5 (max_temp_c > 0) and Pico S1 absolute max (autotune sends no setpoint context, so S2 does not tighten; S8 ships disabled; A0a runs in STEPPING only); (2) identify/step duty floored at effective min-on and checked against min-off (`autotune_identify_duty_for_cfg`): plain runs floor/clamp (0.2 -> 0.417 at 20 s / 60 s; the floored duty is logged), target runs refuse (a changed duty moves the asymptote), unrenderable cfg refused; (3) probe ends when the rise is 25 % of (target - baseline) on 2 consecutive samples; an unconverged fit at that point is refused 'too strong for target mode at this target' (a 25 % cut gives K ~25x low). **Open, E3 designs the high-gain probe (impulse or initial-slope identification):** high-gain plants (K ~2500 C/duty) are refused today; also the 180 s re-settle after a 33 C probe ends on the readiness drift refusal (pinned). **Probe study 2026-12-15 (scratch harness, S1 presets):** a rise-bounded open-loop probe reads K 90-97 % low on every lagged preset (a 120-150 s sensor delay stores most of the heat before the reading moves); a single min_on x 1.25 pulse with K from the response area and tau from a log-linear decay fit gives K and tau within +1-3 % (small, medium, high-gain, weak; big kilns need observation to ~15 % of peak or adaptive extra pulses); at K/tau >= ~2.9 C/s any min_on pulse coasts > 20 C (guard 3 margin) and guard 3's rate check fires on nearly every preset. **Decision:** target mode stays latent (no production caller); the M1 orchestrator does not use the open-loop probe. If target mode is ever exposed: adaptive pulses with area/decay identification, a pre-heat coast prediction from the stored model that refuses before any pulse when the coast would exceed the guard 3 margin, never loosen the margin. `probe_tau_s`/`probe_dead_time_s`/`probe_rise_c` are globals on `s_at`; E3 moves them into `at_zone_rt_t` | `sim_autotune_engine`, prestart | negtest: floor in every state, cap 300 -> 600, ln term -> 3 tau, identify floor removed (plain + target), rise bound removed, too-strong refusal removed, despike removed |
| E4 | **dropped (owner 2026-12-14, decision 12)**: Phase B orchestration | n/a | n/a |
| E5 **(implemented, see "E5 as built")** | atomic Accept, no finalize persist, single-after-all rule, **Accept clears the tuned set's coupling cells and diagonal** (new test seeds a stale matrix and asserts cells/diagonal are cleared and the hold feedforward uses the new K) | 7.5 cases 18-19 | non-atomic write -> case 18 fails; skip the clear (tools/negtest.ps1) -> case 19 fails |
| E6 **(implemented, see "E6 as built")** | HTTP (start/status/matrix/accept/trace.csv, 409s, units; `dashboard_json.c:406` reports ALLZONES as "step": add it) | `test_dashboard_autotune_http_*` extended | drop the mode-gate check -> 409 test fails |
| E7 **(implemented, see "E7 as built")** | zones-page card, wizard step 10, stale hint | JS tests (`test_autotune_poll_gating.js` pattern); UI sweep green | break the `az_phase` parse -> JS test fails |
| E8 **(implemented, `87a8abf99`, `05b4c686a`, reworked in the review fix commit; `test_ui_e8_lcd_regressions.c`)** | LCD regressions | host tests of those predicates | make `is_active_on_zone` single-zone -> refusal test fails |
| E9 **(done 2026-12-17 except the prune and rename of this plan, which follows the batch)** (`firmware/KilnFW/docs/PID_CONTROL.md` gained an "As built (2026-12)" section, the `autotune_engine.h` header was refreshed; no ROADMAP row by design: ROADMAP tracks none) | ROADMAP row, `PID_CONTROL.md`, `autotune_engine.h` header, this plan pruned | doc checks green | n/a |

### E3 split (2026-12-15)

Each package is one Sonnet implementer (1-3 h), one review, lands on dev and retires. Rules for every package: the
`sim_autotune_engine` goldens and the prestart tests stay unchanged; executor calls are never made under `s_at.lock`
(s_exec before s_at); every new buffer is PSRAM (`s_at`, `s_exec` are `EXT_RAM_BSS_ATTR`), internal RAM does not grow;
nothing is persisted (E5 owns Accept); no LCD screens; target mode is touched only by the field move in E3f; no guard
margin changes. New code goes in new files so packages can run side by side: engine `autotune_engine_allzones.c`
(entry, tuned set, phases), `_allzones_fit.c` (stores, checkpoint, climb, dwell), `_allzones_guard.c`,
`_allzones_trace.c`, `_allzones_relay.c`; executor `profile_executor_autotune.c`; bootstrap `autotune_boot_pi.c/.h`.
Additions to `autotune_engine_internal.h` / `profile_executor_internal.h` are append-only blocks, one per package. Stack
today: `autotune_engine` 4608 B declared (PSRAM), 2960 B measured worst path, 1348 B honest free.

| WP | Content | Deps | 7.5 | Acceptance | Negtests | Stack / RAM |
|---|---|---|---|---|---|---|
| E3c **(implemented; review fixes: `sfe_hold_now(t_c, hold_s, seed_u)` open-ended when hold_s <= 0, `sfe_end_hold`)** | Stepwise S3 evaluator: `sfe_open/sfe_step/sfe_hold_now/sfe_end_hold/sfe_set_rate/sfe_close` (`sfe_run` locals into a session struct; `sfe_run` becomes a loop over them), `test/sim_firing_eval.c/.h` | none | harness | every `test_sim_firing_eval` check and the S4 baseline (`check_sim_autotune_ab.ps1`) bit-identical; hold-now and set-rate unit checks | ramp lock skipped in `sfe_step` -> S3 reproduction fails; hold-now ignored -> its check fails | host only |
| E3d | **Done 2026-12-15 (Q13 ruled: no change; audit `docs/audits/autotune_e3d_boot_g1_2026-12-15.md`).** **Guard-1 investigation, owns the open issue** (measurement, no firmware change). BOOT trips guard 1 in the final hold: S4 RA=1 166 of 520 seeds, RA=0 343. (1) Classify each BOOT g1 trip (segment, zone, error, duty, Kp/Ti/integral, time since hold entry, reached setpoint or not). (2) Rerun BOOT on M1's own schedule (candle, 150 C/h with the Q4 rate rules, checkpoint hold, climb with the b' detector, `sfe_hold_now` at the fired zone's reading, >= 90 min dwell), 26 S4 presets x 20 seeds, RA=0 and RA=1, counting g1 and g3 (coast after hold-now) per phase. (3) Measure controller-side fixes only: (a) hold-entry bumpless seed so each zone's output equals its b' hold estimate, (b) Ti at hold entry from the climb tau, (c) unwind fraction 0 / 0.3 / 0.5, (d) nothing if the M1-schedule count is 0 (the S4 profile's 300 C/h to a 1220 C peak above T* would then be the cause) | E3c | informs 2, 5 | audit section in `docs/audits/autotune_all_zones_sim_2026-12-14.md`: trips by cause and phase, per candidate, with seed counts and S4 metrics; a recommendation; the coordinator picks | only for a pinned count it adds | host only |
| E3e (implemented) | Production bootstrap PI `autotune_boot_pi.c/.h`, pure per-zone state: `SFE_BOOT_ADAPT_DEC` (Kp_d = 1/(0.04 span), range 10 span, 60 s blocks, a k' every 5 blocks from a 5-block (300 s) window slope over the mean relay duty, until 100 C above ambient, none from saturated (mean duty >= 0.98) or locked blocks, only windows with ubar > 0.004 and at least 4 windows (o_n >= 4), Kp floor Kp_d/30, a gain change only when Kp or Ti moves 5 % or more, init fails closed (non-finite or <= ambient+1 max temp, kp_start <= 0), a NaN reading or duty taints its block and is skipped, Kp = min(Kp_d, 1/(450 k')), up-step <= 1.5x, Ti = 3600 min(1, 0.15/k') floor 600 s, cold cap 0.17, unwind 0.3 r/k' at ramp-to-hold) + the E3d fix if it is a bootstrap rule. `sim_firing_eval.c` DEC path calls it (other experimental flags stay sim-only) | E3d decision | feeds 2 | unit test per rule; S3 bootstrap tests and S4 baseline identical (re-pinned only for the E3d fix, with a before/after table) | up-step bound, cold cap, Ti floor removed -> unit tests fail; sim DEC on a private copy with one constant changed -> S3 bootstrap test fails | 120 B per zone in `s_exec` (accepted: `s_exec` is in PSRAM, so 360 B for 3 zones); callee frames < 100 B |
| E3f **(implemented)** | Engine skeleton: `probe_tau_s` / `probe_dead_time_s` / `probe_rise_c` into `at_zone_rt_t`; `AUTOTUNE_METHOD_ALLZONES`; status `scope`, `az_phase`, `tau_climb_s` (Q18), `est_remaining_s` (zero until filled); `autotune_az_tuned_set()` with reasons (on/off, monitor-only aux, OFF, BANGBANG, no relay, TC count != 1; J7 allowed); `autotune_engine_run_all()` refusals before heat: begin-run checks per zone, `T_test` above the kiln max, any tuned zone at or above `T_test - 100 C` (Q19), estimate over 16 h (Q9), commanded rate over 0.8 x an enabled S8 threshold, update in flight; all in `unit_pref`; `is_active_on_zone()` true for every tuned zone. No heat path: past the refusals it returns "not available" | none | 8 (exclusion), 14, 16 (start in update), 17 (refusals) | prestart test per refusal and per reason; E3b target tests unchanged | J7 excluded -> tuned-set test fails; `T_test` over max accepted -> case 14 fails; C text under unit F -> case 17 fails; probe fields read from `zr[0]` -> E3b test on zone 1 fails | `s_at` +about 100 B PSRAM; prestart runs on the caller, locals <= 128 B. Built in `autotune_engine_allzones.c`; begin-run checks split into `autotune_prestart_global_checks` / `_zone_checks`; start estimate uses an expected 45 min checkpoint hold (named constant) |
| E3g **(implemented)** | Executor autotune run, `profile_executor_run_autotune()`: RAM-only `profile_t` built in the existing heap candidate (not in the store, no live-profile pickup, no firing-stats record, live history ring kept, Q16), per-zone RAM `pid_cfg` override (gains, `pid_range_c`), FF model and coupling off (Q3), adaptive_tune suppressed, aux/vents off unless the option is set, board-wide refusal of every other profile start while an all-zones run is active (keyed on the engine flag, so the hand-over gap is covered), pause/resume refused (stop = abort, Q15), never resumed or replayed after a reboot | none | 10, 13 (executor), 16 (update while running) | `test_profile_executor_prestart.c` cases; normal runs unchanged | board-wide refusal removed -> case 10 fails; warm-start resume allowed -> case 13 fails; adaptive_tune left on -> fails; pause allowed -> fails | `s_exec` +about 150 B PSRAM; executor stack +<= 128 B |
| E3h **(implemented, `b7a03db03`; review fixes `511627af2`)** | Executor API: `profile_executor_at_hold_now(t_c)` rewrites the rest of the schedule into an open-ended all-zone hold (RAM-only, entered at once even while the ramp lock holds, no seed (Q13); the engine owns the dwell end and the 16 h timeout), `profile_executor_at_end_hold()` ends the current hold and moves to the next phase (checkpoint hold ending on convergence); `profile_executor_at_set_rate(r)` (current and later ramps); `profile_executor_at_snapshot(out)` per zone: setpoint, reading, commanded duty, delivered on-ticks since the last call (after min-on and load cap), segment index/kind, lock/stretch, fault; `profile_executor_at_stop_for_handover()` (relays off, no fault, engine flag keeps the refusal) | E3g | feeds 2, 3 | prestart tests for each call | hold-now on zone 0 only -> fails; snapshot returns commanded as delivered -> fails | `s_exec` +about 32 B; snapshot written to a caller PSRAM struct, never a stack local (`check_no_exec_status_stack_locals.py`) |
| E3i **(implemented)** | Executor PID-tick wiring of `autotune_boot_pi` for the run's bootstrap zones: block accumulation, k', bumpless re-seed (`seed_bumpless_with_ff`), cold cap, unwind, the E3d fix; wide range RAM-only | E3e, E3h | feeds 2 | parity test: executor tick and `sfe` on the same scripted plant give the same Kp / Ti / duty sequence (float noise); normal runs unchanged | adaptation on a normal profile zone -> fails; executor unwind fraction changed -> parity fails; any `zones_config_set_*` on the path -> fails | executor stack +about 100 B (PSRAM stack), plus about 48 B margin (the stack walker counts soft-double helpers as 0 B, L4); measured: the PID-tick seed chain is +96 B on the deepest path (executor honest free 1628 B, deepest path 3296 B); `at_bp_start_check` (48 B frame plus `snprintf`) also runs on the httpd start path (httpd honest free 1832 B); state per E3e. Pass a fixed nominal dt to `boot_pi_tick`, not the measured tick dt (L5), and a validated max temperature to `boot_pi_init` (it refuses a bad one) |
| E3j **(implemented: `test/sim_autotune_fake_exec.c`, own exe `sim_at_fake_exec`)** | `sim_autotune_engine` fake executor implementing the E3g/E3h API over the E3c session (real pid.c, heater_output, ramp_assist, thermal_guard; bootstrap from `sfe`); the stub executor in `autotune_engine_host_stubs.h` keeps serving the prestart test | E3c, E3h header | harness | self-test: built-in schedule reaches T_cp on `big_uncoupled` and `small_tau30_b50`; hold-now / stop as in E3h; E2 goldens unchanged | fake ignores hold-now -> self-test fails | host only |
| E3k **(implemented, review fixes in E3o `5773954e5`, `6f652ae88`)** | Bring-up and checkpoint (`_allzones.c`, `_allzones_fit.c`): PSRAM workspace at start (Q10), schedule (candle and its skip rule, min(150 C/h, max_ramp), Q4 rate rules through `at_set_rate`, T_cp, nominal T_test), executor started outside the lock; per tick snapshot -> float stores and `aaz_gb_tick` for every tuned zone from the start (T_amb = cold junction, k'_cold per Q17); `aaz_gb_refit` every 10 min from `task_entry` after the tick, outside the lock (Q12); checkpoint hold 20-60 min with `aaz_exp_fit_converged` (Q6), `aaz_checkpoint_plan` (converged >= 0.85, NaN, estimate over 16 h: stop with a flagged checkpoint result), `tau_climb_s`, `est_remaining_s`; abort-all on executor fault, guard trip, Pico trip, heat block, sensor-invalid (relays off, no result); user abort; 16 h whole-run timeout; reboot -> IDLE; gate `is_active_on_zone` on the hand-over phase (section 3 says "from hand-over on"; `profile_executor_run.c:446` refuses starts on active zones) through one shared locked helper behind `is_active_on_zone` and `reserve_zone_for_external_write` (`autotune_engine.c`) | E3f, E3h, E3j | 4 (checkpoint stop, over 16 h, bootstrap never persisted), 9, 11 (bring-up, checkpoint), 12, 13 | `sim_autotune_engine` M1 cases on `big_uncoupled`, `big_underpowered_top`, `small_tau30_b50`, a one-zone size point; prestart unit cases | stop on an unconverged hold -> owner-rule case fails; refit under `s_at.lock` (lock-depth assert) -> fails; NaN hold does not stop -> fails; abort leaves a relay on -> fails | workspace about 75 kB PSRAM (gb 55.3 kB, ramp/checkpoint stores about 20 kB float); fit scratch about 3 kB transient; refit peak about 1.6 kB from `task_entry`, under the 2960 B worst path; raise the task to 5632 B (PSRAM, 0 internal), re-measure in `check_all_task_stack_budgets.py` |
| E3l **(implemented, see "E3l as built")** | Climb and dwell (`_allzones_fit.c`): per zone `aaz_gb_metric`, (i) fallback on the unrolled ring with k'_ramp from ramp 1 against the checkpoint hold, fire at `!(metric < 0.85)`, `T_test` = fired zone's last finite reading, `at_hold_now` for all zones ; nominal end; `test_stop` (mean command >= 0.99 for 10 min out of band); dwell 90 min-4 h, `aaz_dwell_balance` (floor = checkpoint tau), stationarity + u_inf convergence, "not soaked", K_i, w_i, `aaz_kprime` at dwell entry, mismatch flag and `aaz_loss_two_point`; dwell window restart on an aux change | E3k | 2 (K_i, w_i, T_test), 4 (forced 20 % loss change), 11 (climb, dwell), 20 (restart) | K_i <= 5 %, w_i <= 3 % against S1 truth on the E3k presets; a hold-limited preset fires inside the S2c bounds | T_test = mean of zones -> fails; fire on predicted duty -> fails; dwell minimum 60 min -> fails; no (i) fallback -> forced-no-fit case fails | dwell store 1440 x 3 float = 17.3 kB (workspace); scratch 11.5 kB per zone transient, fits every 5 min |
| E3m **(implemented, see "E3m as built")** | Weak/dead element aborts (`_allzones_guard.c`): ramp rate test (dT/dt < 30 % of k'_i (u_i - u_hold,i(T)) for max(10 min, 3 L)); u_i >= 0.95 for max(10 min, 0.1 tau_est) in checkpoint, dwell, relay; message "zone i or a neighbour: element weak or dead, or TC out of place"; CT confirm only where a zone owns a CT channel | E3k | 5, 7 (rate path; guards 6/7 stay the executor's) | dead zone 1 aborts naming zone 1, relays off; underpowered top at u = 1 still rising completes; 50 % weak completes or stops with the reachable max | "u = 1 for 15 min" rule -> underpowered-top case fails; wrong zone in the message -> fails | about 100 B PSRAM; stack < 100 B |
| E3n **(implemented, see "E3n as built")** | M1 trace (`_allzones_trace.c`): decimated so 16 h fits the 1440-sample trace with >= 100 samples per tau, per-zone duty byte and segment marker per sample; est_remaining updated per phase | E3k | (E6 trace.csv) | a 16 h sim run stays within 1440 samples, a marker at every phase change | decimation off -> overflow case fails | about 5.8 kB PSRAM static in `s_at` |
| E3o (implemented, see "E3o as built") | (E3k review) The checkpoint compares DELIVERED u_cp against 0.85, so a zone limited by a real load cap may never trip the headroom stop; the E3j fake has no load cap, so test that case on the real executor. Hand-over and relay drive (`_allzones_relay.c`): `at_stop_for_handover`, engine claims the tuned zones within 5 s through an entry that skips only the rested check; a zone blocked at the claim -> Quick result; `aaz_relay_levels` centred on the measured hold, h >= 3 sigma, d from 0.1 grown by `aaz_relay_next_d`, skip when d_max < 0.1 or T_test > max - 50 C (0.25 span on small spans); one relay-mask command per tick with `relay_authority_zone_blocked()` per zone, per-zone guard state; load cap: cumulative-duty offsets via `heater_output_seed_phase()`, Q14; excluded zones never written | E3l | 3, 6, 8 (relay phase), 15 | sim and prestart case for each | per-zone relay_authority check removed -> case 6 fails; offsets not cumulative -> case 15 fails; hand-over > 5 s -> case 3 fails | relay store 720 x 8 float = 23 kB (workspace); per-tick stack < 200 B |
| E3p (implemented, see "E3p as built") | Relay fit and result (`_allzones_relay.c`): `aaz_relay_fit`, matched FOPDT with the incremental K from the loss model (`aaz_fopdt_at_w`, `aaz_ultimate_point`), refused refit -> single-point secant FOPDT, flagged; gains TL from the matched Ku/Tu (S4); relay skipped -> SIMC on the secant K with the cold-start `aaz_tangent_l`, flagged; per-zone `pid_range_c = max(25, 2 k'(1 - u_hold)(L + window/2))`, FF dead time L + one heater window; `az_result_t` per zone (K, alpha/beta, tau = K/k', L, gains, range, flags, aux flag) and the Quick result (abort or timeout after the dwell); DONE | E3o | 2 (Tu_c, Ku_c, L_i), 11 (Quick result) | Tu_c, Ku_c <= 10 %, L_i <= max(30 s, 25 %) against S1 truth on the E3k presets; Quick result only after the dwell, never after a guard trip | describing-function Ku -> Ku case fails; secant K for L -> fails; Quick result after a guard trip -> fails | `aaz_relay_fit_t` 160 B (workspace); double scratch about 46 kB transient; fit frame measured from `task_entry` (budget 1 kB) |
| E3q (implemented, see "E3q as built") | End-to-end acceptance in `sim_autotune_engine`: M1 over the S4 presets x 5 seeds (20 opt-in) through the real engine and the E3j executor: 7.2 gates with the S2a known-miss tables as bounds, a one-zone kiln, guard trips per guard against the S4 ORACLE counts (Fisher rule), detector outcomes against the S2c bounds, unit F on every abort, aux on/off | all | 2, 17, 20, re-runs 3-15 | default subset inside the host-test time budget, full sweep opt-in; verdict with exit code | K gate loosened -> doctored-result check catches it; one-zone case dropped -> fails | host only E3j fake caveat: its `hold_now` checks one global max_temp, not the lowest max_temp of the driving zones; model per-zone limits if E3q relies on them. |

**E3g as built.** `profile_executor_run_autotune(prof, cfg, ...)` (`profile_executor_autotune.c`) posts the request and starts through `profile_executor_run(PROFILE_EXEC_AT_PROFILE_ID = 0xFF)` (one start body, no wrapper frame on the httpd path). The board-wide refusal is `s_exec.at_board_lock`, set at start, cleared by `halt()` of the run or `profile_executor_at_board_lock_set(false)`; E3h/E3k must clear it at the end of the run (until then it also covers the hand-over gap). Operator pause refused, a reasoned (safety) pause still lands, resume always refused (reason in `profile_executor_resume_refusal`). The request is bound to the posting task and cleared by the poster; no run_state breadcrumb, no FD-02 trace, fuzzy frozen. Stack: executor honest free unchanged (1628 B); httpd start path see the E3g commit.

**E3i as built.** `profile_exec_at_zone_cfg_t.bootstrap` marks a bootstrap zone (zero default = fixed gains); the wiring is `profile_executor_at_boot_pi.c` (noinline hooks, gated on `s_exec.at_bp[zi].enabled`, cleared by every start, so normal runs never reach the module) over the shared `autotune_boot_pi_wire.c` that `sim_firing_eval.c` now also calls (gain apply + bumpless re-seed + unwind are one body). `at_bp_pre_tick` (called in pass 1 before the control-mode switch, so a gain change lands before `pid_fuzzy_prepare_gains` copies the gains; `fuzzy_prev_effective_ki` follows every re-seed) pairs this tick's reading with the previous tick's applied relay and duty (sfe's post-plant sample), feeds the module with the nominal dt (`PROFILE_EXECUTOR_TICK_MS`), applies the ramp-to-hold unwind edge (last real |ramp rate|); `at_bp_cap_duty` is the cold cap. The start is refused (reason, nothing claimed) when a bootstrap zone's max temperature fails `boot_pi_args_ok`. Gains are RAM only (`z->pid_cfg`, `s_exec.at_zone[]`). Review fixes: the unwind only fires into a dwell with `dwell_min > 0` (sfe's ramp-to-hold rule); the module owns a bootstrap zone's ki (`kp / BOOT_PI_TI_S`) and range; the cold cap is applied after the load-cap credit boost too; the cap lifting with no gain change re-seeds bumplessly (shared `at_bp_wire_tick`, so sfe too). Parity: `test/at_bp_parity.h` + a golden printed by a real `sfe_open`/`sfe_step` session (SFE_BOOT_ADAPT_DEC on a one-zone legacy plant); the executor runs the same first-order plant closed loop; Kp/Ti within 1e-4/1e-3 and duty within 3e-3 while the two relay sequences agree (about 1500 ticks: the executor re-seeds at the start of the next tick, sfe at the end of its own, a 2.4e-4 duty phase that eventually flips a heater window near the 1/6 minimum on-time). Cost: `s_exec` +~390 B PSRAM; executor honest free unchanged (1628 B); the PID-tick branch gains two 48 B frames.

**E3k additions (from the E3g review).** The executor refusal predicate becomes `at_board_lock && engine_allzones_active()`; the engine has a single exit funnel that clears the lock (negtest: remove the clear -> a profile start after the run is still refused). An autotune run found `PAUSED` (a reasoned safety pause lands, resume is refused) means abort: halted within one tick, with an acceptance case and a negtest (drop the check -> the run sits PAUSED). **From the E3h review:** the engine's abort on an executor fault must NOT call `profile_executor_halt()` (it clears the latched trip); it leaves FAULTED latched and clears only the board lock (`profile_executor_at_board_lock_set(false)`). `profile_executor_at_stop_for_handover()` accepts RUNNING and DONE (IDLE is a no-op) and refuses FAULTED and PAUSED. Never call any `profile_executor_at_*` function with `s_at.lock` held: the executor tick takes `s_at.lock` under `s_exec.lock` (`profile_executor_relay_io.c`) and stop_for_handover waits on the flash worker. The snapshot carries `state` (DONE, FAULTED, PAUSED, IDLE).

**E3k as built.** New engine state `AUTOTUNE_ENGINE_ALLZONES` ("allzones"); `autotune_engine_allzones.c` has the launch, the single exit funnel (`az_finish`) and the 1 Hz tick (`autotune_az_task_tick()`, called from `task_entry` before the locked body), `_allzones_fit.c` the PSRAM workspace (`az_ws_t`, one `heap_caps_malloc`, about 100 kB, refused when it fails), the sample/gb/fit work and the schedule builder. Terminal behaviour until E3l: a checkpoint stop ends DONE with `AUTOTUNE_AZ_FLAG_CP_STOP`; the climb to the nominal T_test ends DONE with `FLAG_CLIMB_DONE` (E3l replaces that end with the climb detector and dwell); every abort ends ABORTED with no model; DONE offers nothing to `accept()`. An unconverged checkpoint sets `FLAG_CP_UNCONVERGED` and never stops (owner 2026-12-14); a hold with no fit curve sets `FLAG_CP_NO_CURVE`. The executor snapshot gained `zone[].kprime_c_per_s` (Q17, the bootstrap's k'). `is_active_on_zone` and `reserve_zone_for_external_write` share `autotune_az_zone_claimed_locked()`; the executor's board-wide refusal is `at_board_lock && autotune_engine_allzones_active()`. Delivered duty is the on-ticks fraction over a 60 s boxcar; gb and the Q4 backoff use the commanded duty. Test limits handed on: the E3j fake checks one global max_temp in `hold_now`, has no load cap, and reports the S3 phase's segment as `segment_index` (E3o/E3q).

**E6 as built.** All in `dashboard_autotune_http.c` (no new route, so the route-tier table and URI cap are unchanged; the old `/api/autotune/matrix` stays, the Phase B matrix is gone with Phase B). `POST /api/autotune/start` takes `scope=all` (+ optional `t_test_c`, degrees C, 0 = default) and calls `autotune_engine_run_all`; `scope` other than `zone`/`all` is 400. Every start (any scope or method) first asks `relay_authority_heat_run_active` and answers 409 (`readiness_item":"run_active"`) while a profile or an autotune runs, before the engine. `GET /api/autotune` appends, when `scope==ALL`: `scope`, `az_phase`, `az_phase_name`, `az_flags`, `az_flag_names`, `temp_unit`, `trace_period_s`, `az_dwell_s`, `est_remaining_s`, `t_test_c`, `t_test_stated_c` (atpage: the stated T_test, or the default that was used; null for a restored result), `t_test_defaulted` (atpage: boolean, the stated value was the default; false for a restored result), `az_tuned_zones`, and `az_k_i`, `az_w_i`, `az_kprime_dwell` (`t_test_default_c` and `t_test_max_c`, atpage: the value a blank field uses on this kiln and the highest stated value the start accepts, floored to a whole degree in the user's unit by the page and in the refusal message; they are appended to every status, any scope, null when no zone can be tuned; wire: one entry per tuned zone in zone order, NaN as null; the engine status stores them by ZONE NUMBER, see E6b). **Unit convention (coordinator 2026-12-15): the JSON stays Celsius throughout with `temp_unit` naming the user's unit; the front end (E7) converts. `trace.csv` is a user-facing file and is in the selected unit, the unit in the column names.** `trace.csv` of an all-zones run: `elapsed_s` (index x `trace_period_s`, 40 s), `temp_z<z>_<unit>` and `duty_z<z>` per tuned zone, `phase`, `segment`, `events` (change|hold_now); `autotune_az_trace_row_t` gained `reading_dc[3]` for the readings. `method` now reports `allzones` (was `step`). `POST /api/autotune/accept` answers 501 "not available yet (E5)" for a finished all-zones result (E5 not built; never falls into the single-zone accept). Status buffer 2048 -> 3072 (PSRAM heap). Stack: the start handler holds no body buffer (one PSRAM scratch block carries the form body and the error text; the legacy start moved to a noinline `autotune_start_single`), so `check_httpd_task_stack_budget` reads autotune_start_post_handler at 4560 B of the 4608 B ceiling, honest free 1832 B; `.dram0.data` headroom still 150 B. Tests: both `test_dashboard_autotune_http_*`; negtest: dropping the run-active check fails the 409 cases (CAUGHT).

**E5 as built.** `POST /api/autotune/accept` on a finished all-zones result calls `autotune_engine_accept_allzones` (`autotune_engine_allzones_accept.c`; the 501 is gone, the single-zone accept is never reached). **Gate:** `SYS_ACTION_WRITE_ZONES_CONFIG` (`az_acc_gate`, on the call-site allowlist), read after the result snapshot: no write while a profile or autotune runs, an adaptive-tune write is in flight, the heat claim is held at the setter, or a kiln-config rollback journal is pending (all 409 with the reason). The engine must be DONE with scope ALL and no external-write reservation, else 400; during the commit the engine holds its external-write reservation (slot names the first tuned zone) and releases it on every exit. **Commit:** `autotune_az_accept.c`, no engine state. Pass 1 (nothing written): every tuned zone must be acceptable (FULL, or QUICK/SKIPPED, finite kp, Ti, K, tau, L, no BOUNDS / NO_L; REFUSED and NONE never) and inside every store bound (K <= min(`ZONE_MODEL_K_MAX`, `ZONE_AUTOTUNE_K_DC_MAX`), tau and L <= `ZONE_MODEL_TIME_MAX_S`, kp and ki <= `ZONE_PID_GAIN_MAX`); one bad zone refuses the whole set with a 400 naming the zone (and quantity and value). Then one `zones_cfg_t` snapshot (PSRAM scratch, taken under `zones_cfg_lock`), `_no_save` setters only, ONE `zones_config_save_now()` (`zones_config_save_now` -> `nvs_save` -> `cfg_fs_write_atomic`: a temp file plus a rename of ONE file, which is where the all-or-nothing across power loss comes from; the kiln-package autosave, the Ki-baseline clear and the adaptive enable are persisted separately afterwards, not inside that atomic step), and on a failure the snapshot is restored; a failed save whose file reads back as the new set keeps RAM as the new set and answers 200 with `warning` "saved (readback warning)". **Per zone:** model K, tau, L (`ff_l_s` = the measured L + one heater window when finite, else `l_s`; `model_source` EFFECTIVE), gains kp, ki = kp / Ti, kd = 0, fit context (T_test, ambient), `autotune_baseline_k_dc` = K, the DWELL loss model only when the dwell's two-point refit succeeded (result flag `two_point`; otherwise no loss model, the old one cleared, and the page shows a note before Accept), and the coupling cleared for every pair that includes a tuned zone, both directions (row, column, diagonal; owner decision 2026-12-14 dropped the Phase B matrix, this removes stale data). After the save: `adaptive_tune_clear_ki_baseline` on the tuned zones and the C6 first-model adaptive enable. The engine goes IDLE; a later single-zone Accept writes that zone only (ISOLATED, tested). `s_at` gained `az_t_amb_c`, `az_t_cp_c`. **Known limits:** (1) measured cells between UNTUNED zones are kept, and the hold solve refuses to assemble a matrix whose qualifying members lack a measured diagonal, so while a tuned zone (diagonal now 0) qualifies beside such a pair the pair is solved uncoupled; the response carries `coupling_note` and the page says so (tested: not silent); autotuning those zones too removes it. (2) `pid_range_c` and `ff_k/tau/l` are not persisted as such (no zone field): the executor derives the range from the stored model (E3u, `pid_range_model.h`). (3) `adopt_ceiling` and `ack_unsettled` are not sent by the zones card and not applied. (4) The reservation is one slot, so it names the first tuned zone; a single-zone start on another tuned zone is stopped by the heat-claim check at the setter, not by the slot. (5) No LCD screen. (6) **Feasibility and feed-forward basis (LOW6):** for an EFFECTIVE model `profile_feasibility.c` subtracts the coupling cells of zones outside the profile mask; Accept zeroes the tuned rows, so that subtraction is 0 and a profile that drives only some zones is judged on the full all-zones K (optimistic), and its hold feed-forward dT / K_eff under-fires while the neighbours are off. Adaptive coupled refinement (`adaptive_tune_model.c`) can refill the cells later from a prior of 0. (7) **Stored dead time (LOW9, resolved in E3u):** Accept stores the FF dead time `ff_l_s` (the measured L + one heater window), the L the engine's feed-forward taper and range formula consume, for FULL and no-relay results alike; the gain-design L' of a no-relay result (`l_use_s`) lives only implicitly in the stored kp/ki. The executor derives its PID range from the stored model with the engine's own formula (see E3u). **JSON/UI:** 200 `{ok,zones_written[,warning][,coupling_note]}`; 409 text/plain reason; 400/500 `{ok:false,error}` naming the zone, "nothing was written"; the card shows the count ("1 zone was saved"), keeps the message over the idle polls until a new run starts, and keeps the LOW_CONFIDENCE and no-loss-model notes. Stack: `autotune_az_accept_respond` is a noinline frame, `check_httpd_task_stack_budget` honest free unchanged at 1816 B. **Tests:** `test_autotune_az_accept.c` (own fake zones store with a RAM and a flash image: case 18 a rejected zone 2 and a failed save leave RAM and flash untouched, readback, journal, every bound, unacceptable kinds; case 19 rows, columns and diagonals cleared, untuned kept, the real `zone_coupling_solve_hold` gives dT / new K, the untuned-neighbour variant reports the residual pair), `test_e5_accept_wrapper` in the prestart test (gate, adaptive-write and reservation refusals, reservation held during the commit, Ki baseline on the tuned zones only and only on success, C6 only for a first model, case 19 second half), the HTTP handler test, and `test_autotune_all_zones_ui.js` (message behaviour over polls). Every new test was negtested with `tools/negtest.ps1`.

**E7 as built.** Web only apart from one name in `dashboard_autotune_http.c` (no LCD). Zones page: an "Autotune all zones" card inside the PID Autotune section: T_test entered in the selected unit (validated 0..1400 C after conversion, sent as C, blank = default), Start, Abort (reports non-2xx), Accept all, status line, flag lines, a K / w / K' dwell table (K and K' are C-deltas, converted x1.8 in F with the unit in the headers), and a "Download trace CSV" link (`/api/autotune/trace.csv`, shown when the run has trace data). Everything redraws on `kcunitchange`. `pollAutotune()` hands every status to `azUpdate()`; an all-zones status never reaches the single-zone rendering and clears its leftover refusal and checkbox state; leaving all-zones resets the card. Pure helpers sit between `AZ_PURE_BEGIN/END`. **Flags:** the UI uses the server's lowercase names (`k_az_flag_names`; 0x4000 is now `reach_stop`, was `guard`, using `AUTOTUNE_AZ_FLAG_REACH_STOP`). `reach_stop`, `test_stop`, `dwell_none`, `cp_stop`, `hold_refused` print "Result flagged, not a normal success" and keep Accept off; the other names (climb_done, hr_fired, dwell_done, cp_estimate, ...) print as neutral "Notes"; unknown names print neutrally by name. Accept all is enabled only for state done, not flagged, not in flight, not already accepted; the 501 "not available yet (E5)" is shown and writes nothing. **Stale hint:** the coupling-matrix hint is reworded. **Crash fix:** `INFO_HTML` called `kgU()` (needs `kcUnit` from the deferred `app.js`) at page load and threw, so the zones page never defined it; the unit label is now an `@@KGU@@` placeholder filled in `infoDetailsHtml`. `diagnostics_page.html` `#rampAssistPct` got `min-height:32px` (sweep touch target). The sweep gained 480 px and `az_running` / `az_done_flagged` zones fixtures. Wizard: the PID-gains step recommends the card on 2+ heater zones (the large-class trigger is not built; no size-class field in the API). Not built: checkpoint, candle and rate inputs, per-zone excluded reasons (not in the E6 API). Tests: `test_autotune_all_zones_ui.js` reads the real names from the C file; negtest with uppercase flag keys CAUGHT.

**E6b as built (Opus re-review of E6/E7).** MED-1: the page sends `t_test_c` to one decimal (`c.toFixed(1)`), `tt_val` is 24 bytes. MED-2: `az_k_i/az_w_i/az_kprime_dwell` are zone-number indexed in the engine status (`autotune_engine.h` comment fixed); the HTTP layer prints `v[z]` for each zone in the run's mask, so the wire arrays stay compact (entry k = k-th tuned zone) but now carry the right zone's value (a tuned set {1,2} used to print slots 0,1). MED-3: `autotune_engine_status_t.az_tuned_mask` is the RUN's stored set; status, trace.csv and the Accept button use it, never the live zones config. At `az_claim` the engine records `autotune_az_zone_sig(z)` per tuned zone in `s_at.az_sig[]` (relay mask | thermocouple mask << 8 | control mode << 16 | on/off and monitor-only meaning << 22, bit 31 set so a signature is never 0): it changes when a zone is rewired and not on name, PID, model or limit saves. `autotune_engine_accept_allzones` compares them after the gate and refuses with `AZ_ACC_ZONES_CHANGED` (HTTP 409 "zones changed since the run"); an untuned zone's rewire is ignored. MED-4: `az_claim` no longer clears the previous result (flags, K_i table, per-zone results, trace); `az_commit_start` does, after the executor accepted the start, and `az_unclaim` restores the claim's saved state/scope/set so a DONE unaccepted result survives a refused Start. LOW-1: aborted status line shows `abort_reason` (textContent). LOW-2: T_test must be > 0 (also after rounding to 0.1), blank sends nothing. LOW-3: validation text names the selected unit only. LOW-4: the 409 flag list is built into the 200 B message buffer (all 12 names fit). LOW-5: every operator-visible zone number in the all-zones engine texts is 1-based; the CSV column names stay machine names (`temp_z<z>_<unit>`, `duty_z<z>` with z the 0-based zone index; no PC-side parser reads them). LOW-6: Accept during an all-zones run is 409 "all-zones run in progress". Tests: `test_dashboard_autotune_http_{get_,}handlers`, `test_autotune_engine_prestart` (`test_e6b_claim_and_signature`), `test_autotune_all_zones_ui.js`.

**E3n as built.** New `autotune_engine_allzones_trace.c`. The engine's 10 s samples are decimated by `AZ_TRACE_STRIDE` = 4 (one stored sample per 40 s, so 16 h = 1440 samples exactly, 540 samples per 6 h tau; `trace_period_s` in the status, `get_trace` t_s uses it). Stored per sample: every tuned zone's mean reading (the existing `zone_trace`, 0.1 C), its mean delivered duty as a byte in 1/255 (`s_at.az_trace_duty[3][1440]`) and a segment marker byte (`s_at.az_trace_seg[1440]`): bits 0-2 phase (0 ramp, 1 checkpoint hold, 2 climb, 3 settle, 4 dwell), bits 3-5 executor segment index (7 = 7 or more), 0x40 CHANGE (a phase or segment change fell inside the sample; the first sample too), 0x80 HOLD_NOW (the E3l hold-now was accepted inside it). Events are OR-ed into the sample being built, so a change inside a stride is never lost; the settle and dwell entries are phase changes (the dwell entry is seen at the next 10 s sample, so its marker can sit one sample late). `az_finish` flushes the partial last sample. A full trace sets `AUTOTUNE_AZ_FLAG_TRACE_FULL` 0x8000 (E3m has 0x4000) and later samples are not stored. `s_at` +5.76 kB (it is `EXT_RAM_BSS_ATTR`, PSRAM; nothing in .dram0.data); the accumulator is 56 B in the workspace; no new engine-path locals. Getters: `autotune_engine_get_status` (+`trace_period_s`; `sample_count`, `est_remaining_s` as before), `autotune_engine_get_trace` (the lowest tuned zone's readings) and one sibling `autotune_engine_get_az_trace` for the duty and marker columns (no HTTP route or LCD change; E6 does trace.csv). est_remaining_s is already refreshed every tick per phase by E3k (`az_ws_est_remaining_s`: ramp, hold, climb, settle, dwell tables); E3n added tests only (reported at the first tick, falling, dwell within its expectation). Tests (`sim_autotune_m1.c`): `case_trace_16h` (5760 samples through the real writer: within 1440, covers 57600 s, >= 100 per tau, a CHANGE at every phase change, one HOLD_NOW, duty mean) and `m1_trace_checks` on big_uncoupled and the hold-limited runs (real sim). HOLD_NOW is raised after the last CLIMB sample is pushed (production order: `az_on_sample`, then `az_climb_end_check`), so it lands in the stored sample that carries the first SETTLE phase; the tests use that order and assert the two share a sample. An event with no sample behind it is flushed as a sample at the run's end; readings are clamped to +-3276.7 C before the int16 cast; `autotune_begin_run_locked` zeroes the duty and marker columns, so a single-zone run never offers the previous all-zones run's. **Consumers must use `trace_period_s`:** `status.sample_count` counts stored samples, which are 40 s apart in an all-zones run (10 s in a single-zone run). Negtests: `AZ_TRACE_STRIDE` 4 -> 1 and 4 -> 8, the overflow guard (`>=` -> `>`), the event-only flush and the begin_run reset are each caught.

**E3l as built.** `_allzones_fit.c` gained the rolling 10 min window (`az_ws_win_push`: reading, delivered and commanded duty per zone, every sample), `az_ws_climb_gone` (per zone `aaz_gb_metric`, fires at `!(metric < 0.85)`, a NaN metric fires; a zone with no model uses `aaz_headroom_gone` (i) HOLD_EST on the unrolled window with `kp_use[k]`, the k' of ramp 1 against the checkpoint hold, no k' degrades to the saturated-duty test), the settle (`az_ws_band_step`, `az_ws_pinned_out_of_band`) and the dwell (`az_ws_dwell_fit_one`, `_soaked`, `_result`, `az_ws_note_aux`). The final bring-up segment is now an OPEN-ended hold: the engine ends the climb with `profile_executor_at_hold_now` at the fired zone's last finite reading (`HR_FIRED`) or, when the ramp arrives and the open hold begins first, at the nominal T_test (`CLIMB_DONE`); an executor DONE before the dwell is an abort. Detection starts after two 10 min windows of the climb (120 samples after `end_hold`); a refused hold-now is retried every tick (the fired reading is clamped to the nominal T_test; 30 refusals in a row abort the run, flag `HOLD_REFUSED` 0x2000). With no checkpoint segment the single ramp to the nominal T_test is the climb and the detector runs on it too. Phases `AZ_P_SETTLE` / `AZ_P_DWELL` (status phase DWELL for both): the dwell starts when every zone's 5 min MEAN reading is within 1.5 C of T_test for 5 min and counts from the start of that stretch (the instantaneous reading is not used: heater switching moves a small kiln's reading by more than the band); `test_stop` = a zone with mean command >= 0.99 over 10 min, out of band during the settle, and a 10 min least-squares slope of its reading <= 0.05 C/min (a lagging zone that is still rising can get there) (DONE, `TEST_STOP`, no dwell); 4 h without getting in band = DONE, `DWELL_NONE`. Dwell: delivered duty store 1440 x 3 float, stop rule checked every 10 min from 90 min (never earlier), `aaz_dwell_balance` per zone (one zone per tick, floor = the longest checkpoint hold tau `hold_tau_s`, an edge tau included, and never under 5 min: a window shorter than 6 samples cannot be judged and a 4-sample window is noise on a one-zone kiln), `aaz_exp_fit_converged_with` (2 % across 10 min, reusing the balance's all-n fit); max 4 h then DONE with `NOT_SOAKED`; the 16 h cap inside the dwell past the 90 min minimum ends DONE flagged (the zones' fits again one per tick), before it ABORTED. **CPU per tick (watchdog):** `exp_lsq` carries the decay by recurrence, one `exp` per LS pass instead of one per sample (about 97 passes per fit); every fit runs one zone per tick everywhere (the checkpoint convergence `az_ws_hold_conv_begin/_step` too, and the checkpoint reuses its all-n fit). Every 8 passes the fit calls `AAZ_FIT_YIELD()` (`autotune_allzones_ident.h`; `vTaskDelay(1)` on target, a counter on host), always on the engine task with no lock held (`s_at.lock` and the executor lock are never held at a fit call, `AZ_OUTSIDE_LOCK` at every caller), so the longest stretch without a yield is about 8 passes = 8 x 1440 x about 12 soft-double operations, estimated 0.25 s. A tick's total is unchanged: one zone's dwell fit = two fits at n = 1440, about 200 passes x 1440 samples x about 12 soft-double operations, estimated 1.5-3 s on the ESP32-S3 but now yielding about 25 times (estimates, no hardware) (the old per-sample exp was an estimated 3-6 s per zone and up to three zones in one tick on the cap path; the task watchdog is 5 s); the checkpoint step is two fits at n <= 400, under 1 s. Host tests: `aaz_ident_exp_calls` counts exp passes per tick and must stay under 260; `aaz_exp_libm_calls` counts every libm `exp()` in the ident file (one per pass plus about 33 per fit, never per sample); one 1440-sample fit makes at least 10 yield calls. The dwell stationarity floor is the checkpoint tau, an at-edge tau included (a lower bound, what a slow kiln needs). Results go to `s_at` (`az_t_test_c`, `az_k_i[]`, `az_w_i[]`, `az_kprime_dwell[]`, `az_dwell_s`, status fields of the same names; indexed by zone like `az_u_cp`, an untuned zone stays NaN): K_i, w_i, the checkpoint model's prediction at T_test against the measured hold (`MISMATCH` over 15 %), `aaz_loss_two_point` refit (RAM), k' at dwell entry (`aaz_kprime` on the last ramp window against the two-point curve; 0 for a saturated ramp). `az_flags` is a bitmask (uint32 since E3m; `HR_FIRED` 0x40, `TEST_STOP` 0x80, `DWELL_DONE` 0x100, `NOT_SOAKED` 0x200, `MISMATCH` 0x400, `DWELL_NONE` 0x800, `AUX_RESTART` 0x1000). The aux restart polls `profile_executor_aux_claim_mask()` only when `cfg.aux_enabled` (never set until the aux start option exists; tested by setting it). Workspace +about 35 kB PSRAM (dwell store 17.3 kB, double scratch 11.5 kB, rings). Open (plan silent, reported, nothing invented): a climb on a weak kiln that fires but cannot finish the dwell inside 16 h (top element x0.62: fires at 831 C, 16 h abort before the dwell); weakening EVERY element makes ramp 1 itself back off under Q4 and the checkpoint estimate stop the run (E3m / E3q fixtures); (the one-zone kiln that ran 4 h NOT_SOAKED is resolved by the 5 min window floor: it now soaks cleanly, K_i within 0.1 %).

**E3m as built.** New `autotune_engine_allzones_guard.c` (host test TUs and CMake list it): `az_guard_sample` once per completed 10 s sample, after the window push, engine task, no lock held; `az_guard_budget_out` per tick. Everything reads the E3l `cw_*` rolling window; workspace state is `gd_*` (about 80 B PSRAM), locals are scalars. Flag `AUTOTUNE_AZ_FLAG_REACH_STOP` **0x4000** (0x8000 is E3n's); `az_flags` and the workspace `flags` are uint32. **Rate test** (ramp, `!dwelling`, off while `fire_pending`, off for a zone that is still rising (>= 0.05 C/min) with grey-box metric >= 0.80): a zone's 10 min least-squares slope under 30 % of `k' (u_d - u_hold(T))` for 6 consecutive samples, `u_d` the delivered window mean, `k'` the checkpoint's `kp_use`, else the latched cold tangent, else the bootstrap's live `kprime_c_per_s`; before the checkpoint `k'` is at least half the best neighbour's, and the zone must ALSO rise under 30 % of its best neighbour's rise per unit of duty (the warm-up `k'` is a peak tangent: a healthy zone ramping slowly at low duty rises far under `k' u`). `u_hold` from the checkpoint's hold-duty curve, else 0 in the cold part of ramp 1; judged only when driven (`u_d` >= 0.1), 5 C or more under its setpoint, and after 10 min of ramp. The plan's `3 L` term is 0 (no dead time is measured). **Pinned duty**: window-mean commanded duty >= 0.95 AND not rising (10 min slope under 0.05 C/min), sustained `max(10 min, 0.1 tau_est)`, judged only over a window that lies inside the phase (`gd_ph`, `gd_inph`, `gd_pin`, `gd_fall` and `gd_pre` restart at every phase entry, judged after 60 in-phase samples). Checkpoint hold: only flat BELOW T_cp is a verdict (the reachable max, flagged `REACH_STOP`, DONE, no dwell); at or near T_cp the E3k checkpoint plan decides (CP_STOP at u_cp >= 0.85). Settle: no verdict (out of band is E3l's `test_stop`; in band the settle goes on and the dwell exempts a zone that was pinned at its entry, `gd_pre`, so a slow saturated-fire settle does not lose the dwell). Dwell: an abort, only for a zone that was not already pinned at dwell entry. **Falling while pinned** (every phase, same in-phase window): commanded >= 0.95, 5 C or more under the setpoint, 10 min slope <= -0.05 C/min, sustained the same way: an element that died after the cold part of ramp 1, ABORT naming the zone. Abort message "zone i or a neighbour: element weak or dead, or TC out of place"; the reach stops say "zone i: element weak or dead, or at its reachable maximum ..." and the projection stop "zone i: ... too slow for the 16 h limit: early stop on the projected run time"; `TEST_STOP` names its zone too. **CT confirm** is skipped silently (no per-zone CT yet; E3o wires it where a zone owns one). **Early stops** (all DONE with `REACH_STOP`, no dwell result): (1) the ramp-1 projection, per zone (`gd_anc_s/c`, `gd_proj`): its 10 min mean against an anchor 20-40 min old, stops when T_cp, its hold and the 90 min dwell cannot fit before the cap at that rate, 30 samples in a row, past 35 % of the way to T_cp; (2) the checkpoint-hold case above; (3) the budget (`az_guard_budget_out`, also for a run with no checkpoint segment): the climb or the settle still running at cap - 90 min. `az_reach_stop` leaves `ph` alone (the E3n trace shows no false SETTLE) and `az_finish` copies T_test when REACH_STOP is set. **Accepted known limit** (owner/coordinator 2026-12-15): without a per-zone CT a dead element in a strongly coupled kiln, past 30 % of the way to T_cp, ends as a flagged DONE (the neighbours' heat keeps the reading rising), not an ABORT; E3o's CT confirm closes it where a zone owns a CT channel. **Use-after-free fixed on the way**: `az_climb_end_check` could end the run (30 refused hold-nows, `az_finish` frees the workspace) and the tick kept reading it; it now returns true and the tick returns (host tests release the workspace through `AZ_WS_RELEASE`, which zeroes it so a stale read is observable). **E3p note:** gains and Quick results must be refused (no write) when `REACH_STOP`, `TEST_STOP` or `DWELL_NONE` is set in `az_flags`: those runs have no dwell result. **Presets** (sim_at_m1; all DONE unless noted): big_underpowered_top top x0.78 15.88 h T_test 968.3 (dwell measured), x0.74 15.53 h 936.4, x0.70 15.79 h 906.2, x0.62 14.50 h 831.1 (REACH_STOP), x0.58 12.86 h flagged checkpoint stop (CP_STOP|CP_HEADROOM|CP_ESTIMATE, no T_test), x0.55 11.46 h 761.9 (REACH_STOP), x0.50 9.50 h 646.2 (REACH_STOP); big_coupling_strong with top x0.62 15.83 h 1105 (dwell measured, flagged); big_uncoupled dead zone 1 (x0, x0.05) ABORTED at 0.26 h naming zone 1; zone 1 x0.20 ABORTED at 4.24 h naming zone 1 (a healthy zone 0 was judged at 0.71 h before the neighbour rise-per-duty term: the cold warm-up k' overstated its slow low-duty ramp); zone 1 x0.50 DONE flagged 0x4046 14.50 h; element dying at 600 C in ramp 1 (zone 1) ABORTED 12 min after the death (5.74 h); healthy big_coupling_strong 11.54 h, big_coupling_vstrong 11.54 h, big_dead_time_x2 14.41 h, big_uneven_power70 14.23 h, big_load_3x 15.25 h, big_top_loss_x1p5 15.29 h: all DONE, no abort. Measured: `autotune_engine` path total 3424 B of 3520 B (96 B headroom; the run exit's text buffer is the shared `az_ws_t.msg[128]` in PSRAM, not a stack local; 3440 B before the review fixes) (`check_all_task_stack_budgets`, a lower bound like every task there). Host tests: `test_autotune_engine_prestart.c` `test_e3m_guards` (pinned rule per phase and in-phase window, rising exemption, `0.1 tau_est` timing, falling rule incl. its in-phase gate, grey-box and `fire_pending` gates, per-zone projection, budget, reach_stop phase, scripted dead zone 1), the restored E3l hold-now-retry test (no extra hold-now call after landing, the saturated settle is neither a verdict nor an abort), `sim_autotune_m1.c` `case_weak_top_presets`, `case_dead_and_weak`, `case_e3m_healthy`. Negtests: every rule above has a mutation that fails a test.

**E3o as built.** New `autotune_engine_allzones_relay.c`; phase `AZ_P_RELAY` (trace phase 5, "relay"), flags `RELAY_SKIPPED` 0x10000, `RELAY_BLOCKED` 0x20000, `RELAY_DONE` 0x40000, `RELAY_SHORT` 0x80000 (names in `k_az_flag_names`); `REACH_STOP`/`TEST_STOP`/`DWELL_NONE` untouched for E3p. `az_dwell_finish` calls `az_relay_begin`; every exit still goes through `az_finish`, which calls the idempotent `az_relay_release` (relays off, per-zone claims, board heat claim, K4). `az_launch` gained `kiln_max_c`. **Load-cap checkpoint fix:** `u_plan[k]` = the larger of the delivered fit and the mean COMMANDED duty over the last 10 min of the hold (used when the command exceeds the delivery by more than `AZ_CP_CMD_GAP` 0.05; a NaN delivered fit stays NaN); the plan and `CP_HEADROOM` use `u_plan`, `u_cp` stays delivered. Tested on the real executor (`test_profile_executor_prestart.c` `test_e3o_load_cap_commanded_vs_delivered`: with `max_simultaneous_relays = 1` commanded stays >= 0.95 while the delivered on-fractions sum to <= 1.05) and on the engine (`test_e3o_loadcap_checkpoint`); the E3j fake still has no load cap. **Hand-over:** `at_stop_for_handover`, then per-zone `relay_authority_zone_claim_begin(AUTOTUNE)` plus the board heat claim and the same second looks a single-zone run takes (update, restore, danger mode, factory reset, zones-config generation), K4 via `heat_enable_claim_epoch`/`acquire_since`; retried each tick, and at 5 s (`AZ_HANDOVER_MAX_S`) a blocked zone ends DONE with the Quick result and `RELAY_BLOCKED`; `s_at.az_phase = AUTOTUNE_AZ_RELAY` keeps `is_active_on_zone` true. **Relay:** on the MEAN of the tuned zones' readings against T_test +- h, h = max(3 sigma, 0.1 C), sigma from the last 10 min of the dwell (robust); levels from `aaz_relay_levels` centred on `mean(u_inf)` with `w_i`; d starts at 0.1 and grows by `aaz_relay_next_d`, restarting the settled-cycle count; 4 settled cycles = `RELAY_DONE`; the 720 x 8 float store (10 s samples, 2 h) full or the 16 h cap = `RELAY_SHORT`; skipped (`RELAY_SKIPPED`, dwell result kept) when d_max < 0.1, T_test > max - 50 C (0.25 of the span on small spans), or no usable levels/noise. One relay-mask command per tick, tuned zones' relays only (an excluded zone is never in a mask); per tick: global `relay_authority_on_blocked`, then per zone `relay_authority_zone_blocked` and its own `thermal_guard_tick` state (`s_at.zr[z]`): a global trip raises the safety fault source, a zone trip blocks that zone and ends the run. **Q14 load cap:** d_max = cap / sum(w) - u_hold; zone k's on-interval starts at the cumulative sum of the earlier zones' high-level duties at d_max, seeded with `heater_output_seed_phase(offset)` (the first window is truncated and off, so offset = (W - start) mod W); windows change level only at window boundaries so the offsets survive edges; a runtime safety net drops the highest slot when too many zones are on and counts it in `rl_cap_sup` (0 in the tests). **Tests/hooks:** `AZ_RELAY_ENABLED()` (true in firmware; the host TUs define it off so pre-E3o goldens are unchanged, E3o cases turn it on). `test_autotune_engine_prestart.c` `test_e3o_*` (cases 3, 6, 8, 15, skip rules, growth, 2 h store); `sim_autotune_m1.c` `case_e3o_relay` runs the relay on a harness-owned plant copied out of the fake session at the hand-over (`sfe_plant_copy`, `fx_gap_plant`): big_uncoupled relay 2652 ticks RELAY_DONE; cap 2 with 300 s windows max 2 relays on; dead element 2 ends ABORTED by the zone guard. Negtests (`tools/negtest.ps1`): zone check removed -> case 6 fails; non-cumulative offsets -> case 15 fails; `AZ_HANDOVER_MAX_S` 500 -> case 3 fails. Measured: `autotune_engine` path 3472 B (was 3424, +48 B; lower bound), `check_kilnfw_dram_bss_budget` .dram0.data 24850 of 25000 B. Message text lives in `az_ws_t.msg[128]` (`abort_reason` holds 96 chars). **E3o review fixes.** **H1** an operator Stop (LCD, web and PC all end in `profile_executor_halt()`) now also asks a live all-zones engine to end (`autotune_engine_abort`, the flag the engine task consumes within a tick) and the engine ends "stopped by the operator" when the board lock is cleared, in the claim and in the drive; the Stop clears the lock only with the engine on its way out. **M1** `profile_executor_at_engine_heartbeat()` every relay tick; the executor's idle branch forces the autotune-owned relays off and releases the claims and K4 after 120 s of silence (`exec_at_engine_dead_off`). **M2** the off-epoch is read at the top of `az_rl_drive`, before the guards, and passed to the write. **M3** the guard input carries the RAW reading and `cal_offset_c`, the peers, `relay_held_off` (guard 3 arms while the window renders OFF) and a climb-window floor from the climb tau (dead time not measured: 0); lead_c is 0 (no sheath-lag state in the engine). **M4** per-zone relay limit: a zone over T_test + max(3a, 10 C, 2 x its own rise inside one heater window) or over kiln max - margin/2 ends the run (all relays off) with the Quick result and `RELAY_LIMIT` 0x100000; if the other zones are more than 1.5 bands below it, the cold zone is named and the run is ABORTED (weak or dead element); the relay's zones are reported ACTIVE at T_test in the executor status (`profile_executor_at_set_relay_zones`) so the Pico's S2 covers them (single-zone relay: not changed, it needs the same status hook and its own review). The E3m pinned/falling rules are not run in the relay phase: the duty swings between its two levels by design, so a pinned-duty rule would misfire; a dead element is caught by the zone guards, the spread rule and the limit. **M5** the checkpoint plan adds the commanded-minus-delivered gap over the SAME 10 min window to the delivered fit (a settling healthy hold has no gap and never stops), and with a load cap a kiln whose summed delivered holds reach 0.85 of the cap stops flagged `CP_HEADROOM`. **M6** a zone latched at the hand-over ends ABORTED naming it; only a busy claimant gives the Quick result. **M7** `AZ_RELAY_ENABLED` is on by default in the host test sources (opt-outs: the dwell-only E3l cases); cases added for the operator Stop, heartbeat, epoch race, global block, invalid TC, max_temp trip, limits, latched zone and the capped checkpoint; the sim cases assert RELAY_DONE and the dead element's ABORTED naming zone 1, and slow presets (`big_dead_time_x2`, `big_coupling_strong`) run the relay without a guard abort. LOW: AUTOTUNE K4 taken before the stop; the OFF write is retried three times at release and the zones are latched blocked if it still fails; `heater_output_note_denied` on suppressed zones; `rl_cap_sup` is in the result text and logged (the sim cap-2 run shows a few suppressions: slot 0 starts at 0 by construction, the zones' own d growth and differing windows are what the net catches); an invalid TC writes its relay off at once; dead `az_rl_all_mask` removed; `aaz_robust_sigma` uses an insertion sort; helpers return a verdict and `az_relay_tick` calls `az_finish` once; guard and heater configuration are written straight into the zone state. `autotune_engine` stack path 3408 B (was 3424 B before E3o, 3472 B in the first E3o commit). **Second review.** MED-1: `abort_locked` ignores the abort once the exit funnel is finishing, so `az_finish`'s own `profile_executor_halt()` cannot overwrite the abort reason. MED-2: the relay-limit allowance falls back from `dw_kp` to `kp_use`, the bootstrap k', then the observed per-window swing (`rl_obs`); the band is 3 x swing (unknown until the first full window). m1 healthy check tightened. Follow-up for E3p, not implemented: the budget stop does not reserve relay time (`AUTOTUNE_AZ_RELAY_EXPECTED_S` exists). UI: `relay_skipped`, `relay_blocked`, `relay_short`, `relay_limit` are flagged, `relay_done` is a note ("relay measured").

**atswrev2 (2026-12-24, host-simulated, not kiln-verified).** The relay step also ends a zone that shows no response to the relay (`az_rl_phase`, `az_rl_resp_close`, `az_rl_resp_amp`, `autotune_engine_allzones_relay.c`; constants `AZ_RL_RESP_*`). Per zone the 10-sample mean is kept every 5 valid ticks over each full relay cycle (up to 400 points); at the close of a cycle a constant, a line and a sine and cosine at the cycle period are fitted together and the amplitude A of the sine pair is compared with 0.07 x h (floor 0.02 C), whatever its phase. Three no-response cycles in a row, after 2 arming cycles, end the zone as RELAY_STALLED ("no response to heater switching in 3 relay cycles"); a cycle that is not judgeable (overflow, fewer than 12 points, under 80 % covered by valid points) neither counts nor resets. Armed at every test temperature (ATSWING 2026-12-24; it was armed only above 1000 C while the swing bar was tapered); off during the verification window. No stored normal current, no current sensor, no half-cycle timeout. State: about 7.2 KB in the PSRAM workspace. It replaces the first atswrev rule (per half cycle direction test), which ended healthy runs whose slowest zone lags 1.7 times the middle one or more. Measured: 0 of 2640 healthy lag rows and 0 healthy-grid cells differ from dev; all 156 drift rows at 1200 and 1220 C end at both noise levels (dev accepted 98 and 133), drift at 1000 C and below, in a one-zone kiln, and drift that starts late in the relay phase (from about 1500 s) is as on dev; at 1.0 C reading noise the single-cycle A/h of weak healthy zones and of drift overlap, the three-in-a-row rule carries it. Measurements: `docs/sim/ATHIGH_STUDY.md` section 11.

**E3p as built.** `autotune_engine_allzones_relay.c` (`az_result_build` from `az_finish` after `az_relay_release`; results in `s_at.az_res[3]`, PSRAM, zone-indexed; `profile_exec_status_t` untouched). **Relay data:** per-zone delivered boxcar = max(6, ceil(heater window / 10 s)) samples (cap 60), a commanded-level column (col 8), and `rl_et[]` = rising-edge times since the last change of d. The relay ends once five rising edges (four whole cycles) follow the last d change (the first cycle after a change is a transient), plus two samples so the closing edge is stored. **Fit:** `aaz_relay_fit_ex` finds cycles on the COMMANDED level; phase and gain are corrected for each zone's own boxcar (sinc of the mean length); sanity gate: fitted Tu under two heater windows, or more than 25 % off the engine's timed cycle, gives NO_RELAY_FIT (QUICK from the dwell). **Kinds:** FULL, QUICK (blocked, short, cap, unfittable fit, RELAY_LIMIT, operator Stop), SKIPPED, REFUSED, NONE (NO_DWELL). **FULL gains:** least aggressive of Tyreus-Luyben on the matched ultimate point (kp_i = w_i Ku / 2.2, Ti = 2.2 Tu), SIMC on the matched FOPDT (kp_i = w_i tau / (2 K max(L, 30))) and the relay point (kp_i = w_i / (|G_c| 2.2), Ti = 2.2 x relay period); CONSERVATIVE marks a replaced set; LOW_CONFIDENCE (accepted, UI note) when the candidates differ by more than 2x or w_i max/min exceeds 1.3. Dropping SIMC leaves a 0.01 margin (Kp 1.09 at 120 s windows), so it stays. **No-relay (SKIPPED/QUICK) gains:** SIMC kp = tau / (K (tc + L)), L = the cold tangent (flagged TANGENT_L; it runs about 5x long on the sim plants) floored at 90 s (every sim plant's true L is 110-190 s), tc = max(L, 0.053 tau), Ti = 13 L (no tau term: 12 L gave worst Ti 0.91 on dead_time_x2, 13 L gives 0.99; a tau term made Ti 6-15x the oracle on the 3-zone kilns, leaving the hold offset uncorrected for hours); no tangent or a tangent under 30 s gives REFUSED with NO_L (gains withheld, model fields kept). The three constants are the smallest that pass every perturbation case of `case_simc_l_sweep` (L x0.25 / x0.35 / x0.5 / x0.75 of the true L, tau x0.5 / x2 / x3, on every preset: Kp <= 1.10 and Ti >= 0.95 of the oracle, a 0.05 margin over the 0.90 gate; an L under 30 s is withheld as NO_L; before: Ti 0.48-0.58 at L x0.5, Kp 1.15 / 1.56 at tau x2 / x3 on size_20min_1z). Cost: no-relay Kp is more cautious (0.45-0.62 of the oracle at the true L on the 3-zone presets, 0.31-0.44 at the tangent L; true-L Kp floor 0.4 instead of 0.5); Ti is 1.5-2.1x the oracle at the true L (7x at the tangent L), worst Ti over the sweep 0.99 (dead_time_x2, L floored at 90 s). **Refusals:** REACH_STOP, TEST_STOP, DWELL_NONE, HOLD_REFUSED and every fault abort; an operator Stop only counts when it comes from a live run (`autotune_engine_abort_operator`, called by exec halt only from RUNNING/PAUSED/IDLE with no fault source; fault halts, the snapshot watchdog and the relay heartbeat watchdog use `autotune_engine_abort`); a fault asserted while the stop is refused (`late_fault`) is REFUSED even on an ok run. **Bounds:** finite and positive, kp x (T_test - T_amb) <= 40 (the S4 oracle spans 7-25), Ti <= 16 h, Ti >= L; out of bounds withheld (BOUNDS); since CKPT W a FULL result over the kp x span bound by at most 1.5 times is clamped to it instead (see the end of this file); a SIMC result is never clamped. **Oracle ratios (Kp / Ti vs Tyreus-Luyben on the exact ultimate point; gated Kp <= 1.10, Ti >= 0.90):** FULL big_uncoupled / big_coupling_strong 0.84 / 1.30, big_dead_time_x2 0.79 / 1.22, big_uneven_power70 0.86 / 1.28, size_20min_1z 0.64 / 1.37; windows 45 / 75 / 90 / 120 / 150 s: 0.84 / 1.23, 0.83 / 1.34, 0.85 / 1.21, 0.80 / 0.95, 0.84 / 1.34; cap 2, 300 s: 0.69 / 2.13. No-relay, tangent L / true L: big_uncoupled 0.52 / 5.5 and 0.87 / 1.15; big_dead_time_x2 0.37-0.46 and 0.69-0.78; big_load_3x 0.63 and 0.93; big_top_loss_x1p5 0.37-0.60 and 0.91-1.01; size_20min_1z 0.14 and 0.57. **Long heater windows (MED-C):** ONE period multiple m = 3 of the longest heater window is used three times: the fit gate (fitted Tu under m windows: NO_RELAY_FIT, QUICK), the backstop and the prediction. m was measured (3 presets x 13 windows 45-600 s x cap none / cap = zones): m 2.0 and 2.5 leave a FULL outside the gates (big_dead_time_x2 at 200 s, Kp 1.28 / Ti 0.94), m 3.0 / 3.5 / 4.0 leave none (FULL results 42 / 42 / 34 of 78, 46 at m 2). Before the relay starts the period is predicted from the dwell FOPDT (mean tau, k' by `az_res_kprime`, L = 100 s + half the window; the ultimate period of K e^{-Ls}/(tau s + 1)); under m x the window the relay is SKIPPED up front (`RELAY_WINDOW` 0x200000 / result flag `relay_window` 0x40000, no-relay gains, no heating). The model prediction cannot place the sim boundary (it skips size_20min_1z only above about 300 s), so an explicit window limit of 230 s is used as well (no preset gives a FULL inside the gates above 220 s). When the load cap really limits the levels (d_max reduced by the cap, cap 2 on the 3-zone presets) the model prediction and the 230 s limit do not apply, only a looser 400 s window limit: capped big_uncoupled is FULL up to 300 s and SKIPPED (RELAY_WINDOW, 0 relay ticks) at 450 / 600 s, which used to heat 3722 / 4104 s for nothing; capped big_dead_time_x2 is SKIPPED at every window because d_max is under 0.1. A cap that does not bind keeps the normal rules. Backstop: judged once per change of d, at the third rising edge, on the mean of the two cycles after the transient one; under m windows the relay ends QUICK with `NO_RELAY_FIT` and `RELAY_WINDOW` (same cause). Sim outcomes at m = 3: 165 / 180 / 200 s: big_uncoupled QUICK by the backstop (670-1000 s of relay), big_dead_time_x2 FULL at 165 / 180 and QUICK at 200 (2739 s of relay), size_20min_1z FULL at all three; 240 s and above skipped with 0 relay ticks. The result also carries `l_use_s`, the L the no-relay rule used (l_s floored at 90 s).
**E3q item (tangent-L gains) (superseded by E3u, which scales the tangent L by 0.25):** the tangent L is not scaled (its bias on a real kiln is unknown and scaling it down risks over-fire): the no-relay gains at the tangent L are 0.3-0.4 of the oracle Kp and about 7x its Ti on the sim kilns, and the feed-forward carries most of the hold. Measure the closed-loop hold error and settle time with the no-relay tangent-L gains plus feed-forward; revisit if the hold offset is too large. **Common-mode boxcar (LOW-3):** the correction of the common input is the complex mean of the zones' own (gain, lag) boxcars (unequal 60/60/300 s windows: Ku within 2 %), and each zone's own ku_i is divided by its own boxcar gain; the conservative DONE-handover label is unchanged.
**Budget reserve NOT implemented (accepted).** **JSON/UI:** status `az_result` (zone, kind, flags, flag_names, k, kprime, tau_s, l_s, alpha, beta, w, ku, tu_s, kp, ti_s, pid_range_c, ff_*), buffer 5120 B (worst case 3403 B, tested); result table and a low-confidence note on the zones page; Accept: see "E5 as built". **For E5:** ki = kp / Ti, and kp is in duty fraction per deg C (K and k' are in deg C per duty, deltas in F). **Tests:** prestart (`test_e3p_refusals_and_bounds`, `test_e3p_result`, `test_e3o_review_cases`: abort sources, boxcar per window, d-change restart, late fault), `test_profile_executor_prestart` (halt labelling, heartbeat watchdog abort), `sim_autotune_m1.c` (gain ratios, window cases, SIMC sweep at the tangent L, true L and no L), JSON and JS UI tests; every branch above has a mutation that fails a test (`tools/negtest.ps1`).
**E3q as built.** `test/sim_autotune_e3q.c` (own executable `sim_at_e3q`, host count 119): `#include`s `sim_autotune_m1.c` (main renamed; two hooks wrap `fx_set_template` and `fx_tick`, `sim_autotune_fake_exec` gained `fx_set_aux_mask`) and runs the engine over the 25 S4 presets x 5 seeds (seed = +-2 % supply walk, 0.3 C noise; `KILN_E3Q_SEEDS=20` and `KILN_E3Q_SET=quick` opt in/out, `KILN_E3Q_TABLE=1` rows, `KILN_E3Q_GEN=1` prints the shift table; about 17 s; exit code = verdict). **Gates:** K_i <= 5 % / w_i <= 3 % (the S2a known-miss bound where listed) on soaked dwells, S2c bounds (-60..+40 C of T*, hold <= 0.91, no false trigger), one-zone relay Ku/Tu/L, finite gains, relays off / lock free every run; closed-loop firing of the engine gains next to ORACLE through `sim_firing_eval` with the real guards (overshoot, undershoot, 2 C reach, per-guard first trips by Fisher, pooled and per preset); bring-up trips counted per guard against the E3d rates; unit F on every abort text and a refusal; aux on/off (mask change mid-dwell restarts the window and flags, off never reads it); `big_uneven_power70` (LOW_CONFIDENCE) gated closed loop both ways; no-relay tangent-L gains + feedforward fired closed loop with the offset at 5/10/20/30/45/60/90 min (report only, not retuned). **Known shifts** (S2a convention: measured, listed, never loosened; `k_shift[]`): the engine on its own bring-up, with noise and walk, misses the S2a / S4 bounds on these (5 seeds): runs at the 16 h cap (QUICK result) on 5 presets, 3 aborts on healthy kilns at 5 seeds (big_top_loss_x1p5, big_coupling_strong, small_tau60_pwr1p5; small_tau30_b50 joins at 20 seeds; see the engine findings handed to the coordinator), unsoaked dwells on 2 presets, K_i 5.0-8.2 % on 6 presets, M1 overshoot above ORACLE + 0.5 on 8 presets (worst +1.24 C, size_3h_3z_pwr0p7), undershoot on 4 kilns (worst +0.93 C, small_tau30_pwr0p7), guard 4 closed-loop trips on both small_tau15 kilns (5 of 5 against ORACLE 0) and 25 of 130 bring-ups tripping guard 3 first (E3d rate 15 %). 20 seeds (report only): pooled closed-loop guard 1 M1 24 / ORACLE 2 of 381 (p 8e-6), guard 4 34 / 0. No-relay hold flags (offset over 5 C 60 min after the setpoint reached the peak): small_tau30_b50 +12.1 C, size_20min_1z -5.6 C; not retuned. **Limited coverage:** the hold_0p86 / hold_1p10 / hold_1p20 / hold_1p10_6h presets have 0 dwell runs by design (checkpoint or reach stop, a refusal), size_3h_3z_pwr0p7 has 2 and size_6h_3z 1: the K_i / w_i / detector gates see nothing there, so the per-preset dwell and gated counts are pinned in `k_exp[]` (a shortfall fails; unsoaked and no-truth runs are count metrics). big_coupling_vstrong now has truth (m1_hold_u falls back to a full-Jacobian Newton). Unit F: abort reasons carry no temperature (nothing to convert), so the F check is real only on the two start refusals; the text checker rejects C units in every spelling and requires an F where a temperature appears. The doctored-result check goes through the live `e3q_judge` path; a NaN metric fails. A shift needs a coordinator call. Negtests: `tools/negtest.ps1`, see the E3q commit.

**E3s as built (E3q findings a-d, measured at KILN_E3Q_SEEDS=20, before -> after).** (a) `hold_1p10_6h` ends REACH_STOP at T_test ~323 C: CORRECT for that plant, not changed. With the ramp-1 projection off the same run goes on to the 16 h cap and ends with no result (3 of 3 seeds), so the early stop only saves the wasted hours; a 6 h kiln with power 1.10 times its T* hold duty cannot reach T_cp in time. The stop reads low because the Q4 backoff is a one-way ratchet (duty above 0.85 for the lag of a slow kiln drives the rate to its floor; the rate never rises again) and the projection extrapolates that backed-off rate; a release rule (x1/0.85 per 5 min block under 0.70 mean command) moves the stop 323 -> 373 C and the 16 h caps 49 -> 45 but not the verdict, so it is left as an option (the plan's Q4 as written). The `T_test` shown for a reach stop is the reading at the stop, not a test temperature (no result is built). (b) Budget REACH_STOPs (`size_3h_3z_pwr0p7`, `size_6h_3z`, `hold_0p86`, 14.5 h, T_test 1055-1101 C of T* 1097-1105): CORRECT behaviour for slow kilns, not changed. Timeline of one run: candle and ramp to 120 C 2.5 h, ramp 1 to T_cp at 150 C/h 5 h, checkpoint 0.7 h, climb 8.5 -> 14.5 h at the ramp-2 floor (20 % of 150 = 30 C/h, `0.8 k'_ramp (0.9 - u_hold)` is smaller near T*), so the climb is still 4 C short of the nominal when `az_guard_budget_out` fires at cap - 90 min. The nominal T_test is T* here (hold duty 0.85), so the climb approaches it asymptotically and the detector (metric >= 0.85) does not fire first. Options, recommendation first: (1) at cap - (settle 30 min + dwell 90 min) hold-now at the lagging zone's reading and measure a dwell at that lowered T_test, flagged (the owner's lowered-by-measurement rule; turns a no-result 14.5 h run into a flagged result, relay then skipped by E3s); (2) AZ_RATE_CAP_MARGIN 0.8 -> 1.0 and AZ_RATE_CAP_DUTY 0.9 -> 0.95 (a faster climb, more time at high duty, shifts S2c); (3) the Q4 release above. (c) 9 of 125 (49 of 500 at 20 seeds) runs at the 16 h cap: two causes. BUG 1 (fixed): the relay was started with less time than it can finish in (the shortest relay in the sweep is 2720 s, typical 2800-3400 s) and ran into the cap as RELAY_SHORT, an hour of heating for the same Quick result; `az_relay_begin` now skips it, after its other skip rules (so a relay skipped anyway keeps SKIPPED and its own reason), when `az_relay_time_short(elapsed, az_relay_need_s())`: the need is the predicted Tu x (`AZ_RELAY_CYCLES` + 2) + hand-over, floor `AZ_RELAY_MIN_S` 2700 s, ceiling 7200 s (the 2 h store); flag `RELAY_TIME` 0x400000 (`relay_time`, flagged in the UI with its reason text), kind QUICK. BUG 2 (fixed): a dwell cut by the 16 h cap, or ending at the 4 h maximum, without soaking built gains from an extrapolated K_i (big_dead_time_x2 seed 4: 22 % off, its dwell was flagged `not_soaked` (a neutral note) and the QUICK gains were offered, Accept on); `az_res_refusal` now refuses it (`AUTOTUNE_AZ_RF_REF_UNSOAKED` 0x80000, `refused_not_soaked`) unless a relay finished AND its fit held: a RELAY_DONE whose fit failed (NO_RELAY_FIT) on an unsoaked dwell is refused too (whole run, all or nothing like E5), and a FULL result built on an unsoaked dwell carries LOW_CONF. At 20 seeds the runs at the cap went 49 -> 14 (size_3h_3z_pwr0p7 10 -> 0, size_6h_3z 9 -> 1, big_top_loss_x1p5 7 -> 1, asym_unc_toploss 9 -> 3, asym_unc_power70 4 -> 1, big_uneven_power70 3 -> 2, big_dead_time_x2 4 -> 3, big_underpowered_top 3 -> 3); 7 unsoaked dwells refused, 36 relays skipped for time. Of the 14 remaining caps 5 are relays that started with the predicted time and still ran into the cap (RELAY_SHORT), the other 9 are dwells ending at the cap (the slow climb, option 1 of (b)). (d) K_i 5-10 % (`size_6h_3z` 8.2-8.8 %): CORRECT but poor, not changed. Every K_i over 5 % is a soaked, converged dwell that stopped at the 90 min minimum: the stop rule (two 0.3 tau windows within 2 %, u_inf of n and n - 10 min within 2 %) bounds the remaining tail only to about 3 x 2 %, and on a tau of 1.5-6 h a 10 min lag agrees with the full fit whatever the asymptote does (fitted u_inf 0.527 against 0.583 true at n = 540; at n = 780-840 the same dwell reads 0.576-0.579). Options: scale the convergence lag with the fitted tau (0.1 tau, floor 10 min), or tighten `AAZ_STATIONARY_TOL` to 0.5 %; both lengthen the dwell by 0.5-1 h and so push more slow kilns into (b)'s cap, so they belong after option 1 of (b). Tests: `test_autotune_engine_prestart` (refusal rows, `az_relay_time_short` boundary, the engine case with 1500 s left, the never-settling dwell refused), `sim_at_e3q` gates (RELAY_TIME never at the cap and never with RELAY_SHORT/DONE, an unsoaked dwell without a relay is REFUSED in every zone); `k_shift[]` regenerated (big_dead_time_x2 over_excess 0.8984 -> 1.4493 because the unsoaked run left the fired set; cap_runs asym_unc_power70 2 -> 1, asym_unc_toploss and size_3h_3z_pwr0p7 entries removed). No new engine state (one function, three flag bits).
**E3v as built (E3s items b and d, 20 seeds, before -> after).** (b) `az_guard_budget_hold` (guard.c): in the climb (or the single no-checkpoint ramp), or in a settle whose lagging zone reads more than the 1.5 C band under the nominal T_test (once), at cap - (30 min settle + 90 min dwell) = 50400 s the engine sets `fire_pending` at the lagging zone's last reading and flags `T_TEST_BUDGET` 0x800000 (`t_test_budget`, flagged in the UI, blocks Accept like the other flagged results); the existing hold-now path ends the climb and the normal settle and dwell follow. The lowered T_test must pass the T_test rules: finite, not above the nominal T_test or the kiln maximum, more than `AUTOTUNE_AZ_T_TEST_MARGIN_C` (100 C) above the coldest start reading, above the checkpoint temperature; otherwise nothing changes and the REACH_STOP at cap - 90 min stays. The predicted relay need is NOT added to the trigger: a relay that no longer fits is skipped for time by E3s (adding it would give up T_test for a relay on every slow kiln). Result at 20 seeds: reach stops 54 -> 25, results with a dwell 401 -> 430, flagged budget dwells 0 -> 45 (`size_3h_3z_pwr0p7` 10 reach stops -> 0 and 10 -> 20 dwells, `hold_0p86` 17 -> 0, `size_6h_3z` 7 -> 5), runs at the cap 14 -> 15 (b alone 13). Still reach-stopping: `hold_1p10_6h` 20 (correct, E3s a), and 5 `size_6h_3z` seeds (4 at 14.5 h with the zones 1-4 C ABOVE the nominal T_test, so the dwell never starts because the settle band is missed from above, not because the climb is slow; one at 10.1 h; a lowered T_test cannot help them and is not offered). (d) `az_dwell_conv_lag(tau, n)` (fit.c): the u_inf convergence lag is max(60 samples, 0.1 x the fitted tau), at most n/2; the 4 h maximum is unchanged. Cap impact: runs with a dwell over 90 min 183 -> 183, mean dwell 109.5 -> 110.1 min, runs at the cap +2 (`big_dead_time_x2` 3 -> 4, `size_3h_3z_b20` 0 -> 1), one more unsoaked dwell (`small_tau30_b50`), worst K_i error per preset improved on 6 presets (`asym_unc_toploss` 6.2 -> 5.2 %, `small_tau15_b20` 5.2 -> 4.5, `size_90min_3z` 6.9 -> 6.4, `size_3h_3z_b20` 5.2 -> 4.3, `small_tau30_b50` 6.9 -> 6.5, `small_tau60_pwr0p7` 6.2 -> 6.0) and did not move `size_6h_3z` (8.8 %, seed 7: that dwell still stops at the 90 min minimum, the 2 % u_inf test passes at the longer lag too, so the lag alone does not catch it; the tighter `AAZ_STATIONARY_TOL` option of E3s (d) is still open). Closed loop (M1 over / under worst, 20 seeds): `size_6h_3z` over 5.06 -> 7.50 (now has gains from the budget dwells, flagged; before there were none), `size_3h_3z_pwr0p7` 5.16 -> 5.17, `hold_0p86` none -> 5.02, `size_3h_3z_b20` 1.14 -> 2.71 (one run at the cap through (d), the others unchanged); under unchanged except `size_6h_3z` 1.21 -> 0.82. `k_shift[]` / `k_exp[]` regenerated at 5 seeds: `size_3h_3z_pwr0p7` dwell 2 -> 5, `size_6h_3z` 1 -> 2, `hold_0p86` 0 -> 4 (now measured dwells); added `hold_0p86` over_excess 1.7497, `size_3h_3z_pwr0p7` 1.4888 -> 1.5161, `size_6h_3z` over_excess 1.0290 -> 2.3088 (budget dwells at the lowered T_test fire over; they are flagged and Accept is off), `size_3h_3z_b20` cap_runs 1 (the (d) lag), `pooled_guard_g1` 11 (report); removed `asym_unc_toploss` K_i 0.0742 -> 0.0625, `size_20min_1z` K_i (-> under_excess 0.6096), `small_tau15_b20` K_i (gone) and under_excess 0.7813 -> 0.6909, `small_tau15` guard_g4 5 -> 4, `pooled_guard_g4` 10 -> 9, `size_3h_3z_b20` K_i and over_excess 0.6013 -> 1.0668. A budget dwell is gated on T_test <= nominal and no relay; it is left out of the S2c detector counters (its T_test is the lagging zone's reading, not the detector's), K_i / w_i gates still apply. Tests: `test_autotune_engine_prestart` exact boundaries of the budget hold (cap - 2 h, the nominal T_test, kiln maximum, checkpoint temperature, start margin, pending, settle once, phases) and of the scaled lag; `sim_at_e3q`; JS flag list. Negtests (14 mutations, -Only prestart): 13 caught; `isfinite(lo_c)` removed is an equivalent mutant (NaN fails the other comparisons, infinity fails the nominal bound). No new engine state beyond `T_TEST_BUDGET`; no stack change. **E3v review fixes (coordinator rulings).** (1) Accept is enforced by the server: `AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS` (autotune_engine.h, the twelve flags the page's AZ_FLAGGED lists, `t_test_budget` and `relay_skipped` .. `relay_time` included) is read by `autotune_engine_accept_allzones`; a run carrying one answers NOT_ACCEPTABLE (info.zone 0xFF, `blocked_flags`), HTTP 409 `the run is flagged (<names>): its result is not accepted; nothing was written`, result kept. test_autotune_all_zones_ui.js compares the page list with the C macro. (2) Budget runs (T_TEST_BUDGET) are counted apart in sim_at_e3q (closed loop and bring-up, report only: `E3Q preset .. E3v:` line), so `k_shift`/`k_exp` of the unflagged runs are back to the old values (`pooled_guard_g1` gone, `size_6h_3z` over_excess 1.0290, `size_3h_3z_pwr0p7` 1.4888, `hold_0p86` over_excess gone). Budget runs fire worse than ORACLE (20 seeds, worst M1 over / ORACLE over, closed-loop guard trips M1 of fired): `hold_0p86` 5.02 / 1.68, 11 of 17; `size_3h_3z_pwr0p7` 5.17 / 1.69, 7 of 14; `size_6h_3z` 7.50 / 4.51, 2 of 6; `big_top_loss_x1p5` 2.75 / 3.07, 2 of 2; `asym_unc_toploss` 2.71 / 2.91, 2 of 2 (ORACLE trips 0): that is why Accept is blocked. COORDINATOR RULING: `size_3h_3z_b20` over_excess 0.60 -> 1.07 and cap_runs 1 from the (d) lag are accepted as a trade (about 0.5 C of hold overshoot is negligible against the cone of +-0.35). (3) The settle trigger fires only from cap - 2 h, after 10 min of settle (`settle_n >= AZ_PIN_SAMPLES`), with the lagging zone more than the band under T_test and its 10 min slope projecting it short of T_test - 1.5 C before cap - 90 min (an earlier version without the time bound lowered 20 of 20 `size_20min_1z` runs). (4) Too late: no budget hold when elapsed + 10 min + 90 min >= the cap. (5) A budget hold enters the settle without HR_FIRED (CLIMB_DONE instead). (6) The lowered T_test must be at least half way from the checkpoint to T_test, and Q19 is judged on the hottest zone's start reading (`start_hot_c`, set at launch). (7) The settle never starts the dwell while a hold-now is pending. Result at 20 seeds after the fixes: reach stops 54 -> 25, results with a dwell 401 -> 430, flagged budget dwells 41, runs at the cap 14 -> 15, unsoaked 11 -> 11. Negtest output (tools/negtest.ps1, `-Only prestart`, ExpectPattern `(?m)^\s+FAIL \S+\.c:\d+:`): `CAUGHT  accept check removed`, `CAUGHT  mask drops budget`, `CAUGHT  mask drops relay_skipped`, `CAUGHT  settle needs no 10 min`, `CAUGHT  settle ignores trend`, `CAUGHT  late rule dropped`, `CAUGHT  late margin gone`, `CAUGHT  halfway rule dropped`, `CAUGHT  coldest start used`, `CAUGHT  pending dwell`, `CAUGHT  budget sets HR_FIRED`; `MISSED  settle trend negative slope` was an equivalent mutant (a negative slope projects short either way), the clamp was removed; JS (`node test_autotune_all_zones_ui.js`, pattern `FAIL: E3v`): `CAUGHT  JS list drops a flag`, `CAUGHT  C list adds a flag`, `NEGTEST: all 2 mutation(s) CAUGHT; baseline passed; real tree unchanged`.

**E3r as built (noise-robust guards, welded-relay verification window).** E3q's false aborts on healthy kilns (0.3 C sensor noise) had two causes. (1) The ramp rate test (`_allzones_guard.c`) judged a 10 min least-squares slope against `k'(u - u_hold(T))` with `k'` a bootstrap peak tangent and `u_hold` a curve extrapolated from the noisy checkpoint hold; 6 consecutive verdicts are the same 10 min of data, and in the climb `u - u_hold` is a difference of two near-equal numbers. Fix: `AZG_RATE_SUSTAIN` = `AZ_WIN_N + 6` with a LEAKY count (a healthy judgment takes one off, never restarts), the 5 C lag gate reads the window mean, and `u_hold` is judged with a margin `min(0.15 u_hold + 0.05, 0.5 (1 - u_hold))`. Blind zone (documented): a zone whose delivered duty exceeds `u_hold` by less than that margin is not judged by the rate test (its stuck case is the pinned / falling rules). (2) Relay guard 3 (margin 20 C from where the off window began) tripped on a zone at its low level coasting and taking neighbour heat 20-30 C inside the relay's own M4 band. Guard 3's margin now follows the band (`max(configured, band + 2 h)`, a per-tick copy of the guard config; the stored one is not written; `az_rl_band`, `rl_g3_base[]`). **Welded-relay verification window (`az_rl_limit`, `az_relay_verify_begin`).** The engine cannot tell a high-level overdrive from a weld while it is commanding the zone on. When a zone crosses its band and nothing is latched, the engine commands EVERY zone OFF (forced; the relay phase is ending anyway), keeps K4 and the claims, and watches all zones for `AZ_RL_VERIFY_S` = the configured guard-3 settle (floor `AZ_RL_SETTLE_S` 120 s) + `AZ_RL_VF_WATCH_S` 300 s = 420 s. Verdict: the least-squares slope of EVERY zone over the last `AZ_RL_VF_FIT_S` 120 s of the window; any zone at or above `AZ_RL_WELD_SLOPE_C_MIN` 0.2 C/min is welded: ABORTED, `THERMAL_SANITY` latched, that zone named ("possible welded relay or SSR"); otherwise the normal RELAY_LIMIT Quick result. Inside the window the guard input carries commanded duty 0 (guards 1/2 must not trip a zone that is cooling with everything off) and guard 3's margin and rate are lifted (the window is the weld judge; guard 3's 1 C/min rate rule trips a healthy dead-time kiln still coasting after the 120 s settle). The kiln limit never waits: a zone commanded off for at least the settle (floor 120 s) that has also risen `AZ_RL_KILN_RISE_C` 1 C since its OFF writes began latches at once; otherwise K4 and the claims are released immediately and the run ends unlatched ("at the kiln limit"). The 16 h cap lets a running window finish. Why 420 s and the last 120 s: the first design (180 s window, whole-window slope) measured healthy `big_dead_time_x2` windows at +0.3..+1.8 C/min (the zone keeps climbing on heat that was already on its way; the engine measures no L) against a weld at 0.4-0.5 C/min, so no threshold separated them. With the window covering the dead time and the fit on its tail the healthy zones fall 3.6 to 69 C/min and a weld still rises (x0.68 power 0.38-0.43 C/min, full power 2.2-2.3), so the threshold was LOWERED to 0.2 (4 sigma of the 0.05 C/min noise on the slope; gates healthy max <= 0.5 x 0.2, weld min >= 1.5 x 0.2 hold; it was never raised). Cost: more true rise before the verdict. Sim, 20 seeds, noise 0.3 / 0.5: weld latched and named 20 of 20 and 20 of 20 at both power levels, 0 unlatched; worst extra TRUE element rise 60.9 / 63.2 C (13.4 min, 4.5 C/min) full power, 28.4 / 30.5 C (39-41 min, 0.7 C/min) x0.68 power; smallest in-window weld slope 2.26 / 2.15 (full) and 0.43 / 0.38 (x0.68) C/min. Forced-window sweep (`case_forced_window`: a window forced on every healthy preset at the first high-to-low flip and at the hottest zone's peak after it; 20 seeds, 25 presets; the 6 presets whose relay the engine skips never flip; 361-375 windows of 520 runs per mode, the rest end before a flip): healthy 120 s slope min -68.8, mean -19.7, max -3.58 C/min at noise 0.3, max -3.58 at 0.5; 0 latched. Healthy kilns, closed loop on: 0 aborted runs, 0 latches at both noise levels. Negtests (`tools/negtest.ps1`, ExpectPattern `(?m)^\s+FAIL \S+\.c:\d+:`, logs `C:\wt\e3r_neg2.log`, `e3r_neg3.log`, `e3r_neg3b.log`, `e3r_neg4.log`, `e3r_neg4b.log`, `e3r_neg5.log`, `e3r_neg5b.log`): the 8 earlier window rules (window length, threshold never/always/0.9 met, zones left on, kiln limit never latching, slope sign) CAUGHT; N1 (only the crossing zone judged) CAUGHT, N2 (guard input keeps the commanded duty) CAUGHT, kiln limit without a rise CAUGHT, window shortened CAUGHT, threshold never met CAUGHT (unit and sim), guard 3 left armed in the window CAUGHT by the sim, window too short for the dead time CAUGHT by the sim, forced window never opening CAUGHT by the sim. The 16 h cap letting a running window finish (X1) and the `az_rl_status` call inside the window (X2) have unit cases and are CAUGHT (`C:\wt\e3r_neg6.log`: "NEGTEST: all 2 mutation(s) CAUGHT; baseline passed; real tree unchanged"). **Delta-review fixes:** the configured settle is clamped to 120..300 s for the window length and the kiln-limit rule (`off_settle_s` up to 7200 s would have lifted guard 3 and the 16 h cap for hours); the kiln limit judges ANY tuned zone (off >= settle AND risen 1.5 C by 10-sample means against the 10-sample mean before its OFF writes began, only when the relay wrote it OFF), naming that zone; the test seam (`az_relay_verify_begin`, the `az_rl_vf_last_*` globals) is `#ifndef ESP_PLATFORM`; the status publishes duty 0 inside the window. Healthy kiln-limit false latches at noise 0.5, 20 seeds: 0 (no aborted run, forced windows 0 latched; weld 20 of 20 latched, worst extra true rise unchanged at 63.2 C full power, 30.5 C x0.68). Negtests (`C:\wt\e3r_neg7.log`, `e3r_neg7b.log`): Y1 settle not clamped, Y3 rise threshold 0, Y4 single sample instead of the mean, Y5 hottest zone only, Y6 status duty, Y7 raw settle in the window length CAUGHT; Y2 (rise judged without an off baseline) was MISSED until a case with a long guard off window and off_s 0 was added, then "NEGTEST: all 1 mutation(s) CAUGHT; baseline passed; real tree unchanged". **Early latch measured and NOT added:** the forced healthy windows (20 seeds, 25 presets, both modes, noise 0.3 and 0.5) reach a 60 s slope after the settle of up to 26-28 C/min (small_tau15_b20, small_tau30_pwr1p5: small fast kilns whose element heat keeps arriving) and a rise of up to 56 C above the reading at window open, while a full-power weld's own max 60 s slope after the settle is 2.6 C/min and its max rise 17 C (x0.68 power: 0.5-0.6 C/min, 3 C). 1.5 x the healthy maximum (39 C/min, 84 C) is far above anything a weld reaches inside the window, so an early latch with an absolute threshold would never fire on a weld; a plant-relative threshold needs a measured L or k', which the engine does not have. An earlier design (latch on the guard-3 off window or a 60 s OFF plus 4 C rise, bounded 300 s wait) latched only 2 of 3 fast and 1 of 3 slow seeds. Results, 25 presets x 20 seeds, closed loop on: false aborts 21 (13 rate test + 8 relay guard 3) -> 0 at noise 0.3 and 0 at 0.5. Real faults (big_uncoupled, noise 0.3 and 0.5, worst latency before -> after; gates in `case_faults_noisy`): dead from start 15.8 -> 25.8 min, element dies at 600 C 12.2 -> 12.2, TC out of place at 600 C 8.2 -> 10.8 (true element overshoot over 600 C 65 -> 78 C), partly displaced TC (coupling 0.4) a flagged DONE at 8.8 min both (overshoot 68 C both), x0.20 element 250 -> 286 min; the executor's guard 1 first trips at 20.2-20.4 ks on the TC and death cases, before the engine's own abort. A x0.50 element is a flagged reachable-max DONE before and after. At noise 0.5 the closed-loop gate `uneven closed loop overshoot` (M1 1.99 vs ORACLE 1.46 + 0.5) fails: gain quality, not a guard, not touched.
**E3u as built.** Gain fixes from the E3t study (`autotune_engine_allzones_relay.c`; feed-forward and guards untouched). **FULL:** Kp = the MIDDLE of the three candidates (Tyreus-Luyben on the matched point, SIMC on the matched FOPDT, relay point; the lower of two when only two exist), capped at the relay point (gain margin 2.2 on the measured loop); Ti = TL 2.2 Tu, floored at the measured relay period (a load-capped relay fits a Tu 0.6x off: 2.2 Tu was 0.39x the oracle). Compared with three constructions (median Kp + TL Ti; plain TL; scalar 1.5 / 0.5 reference), median + TL Ti kept every firing and landed nearest the scalar result; plain TL refuses size_3h_3z_b20 (kp x span > 40). **No-relay:** L' = `AZ_RES_TANGENT_SCALE` (0.25, SIM-DERIVED: the tangent runs 3.4-3.8x the true L on every sim plant, the real kiln's bias is unknown) x the cold tangent (the NO_L test reads the raw tangent; floor 90 s), Ti = max(8 L', 0.3 tau), tc = max(L', 0.034 tau) (0.053 before: the tc floor, not Ti, removed the size_3h_3z_b20 over-fire; 0.032 is the smallest that keeps Kp <= 1.5 x oracle at tau x3, 0.01 refuses firings on the kp x span bound). The tau term cannot grow (0.4 tau: size_6h_3z guard 1 trips; 0.2: big kilns over-fire). **Gates:** the static ratio gate (Kp <= 1.10, Ti >= 0.90) is replaced by a hard sanity cap Kp <= 1.5, Ti >= 0.5 of ORACLE (sim_at_m1, `case_simc_l_sweep`); sim_at_e3q gates closed loop: overshoot <= ORACLE + 0.5, undershoot <= ORACLE + 0.5, pooled Fisher per guard. E3q known shifts shrank (all over/under_excess entries, small_tau15 guard 4, pooled g4 removed); left: size_6h_3z over_excess 1.52 (one firing). E3t harness, 8 seeds, 152/153 firings (before -> after, ORACLE): FULL over 2.32 -> 2.34 (2.18), under 0.37 -> 0.16 (0.12), g1/g2/g4 17/3/13 -> 4/7/0 (2/7/0); no-relay over 2.71 -> 2.26 (2.17), under 1.80 -> 0.14 (0.11), reach 111 -> 153 of 153, g1/g4 51/37 -> 3/14 (2/0). Open: no-relay g4 on the small kilns (start-up crawl, 14) and size_6h_3z guard 1 (QUICK at the 16 h cap, E3s area). **Known (E3u, 8 seeds, no-relay path; FULL has none):** per-preset over-excess above ORACLE + 1.0: size_3h_3z_b20 +1.73, small_tau60_pwr1p5 +1.41, size_90min_3z +1.27, small_tau15 +1.23, small_tau30_pwr1p5 +1.18; no undershoot above +0.5. **Start-up crawl (no-relay small kilns, guard 4 on small_tau15 6/7, small_tau15_b20 7/7):** investigated inside the gain rule, no fix: tc = f x L' (f 0.5 / 0.3 / 0.15) lifts Kp but trades g4 for g2 (small_tau15 g4 6 -> 5 / 5 / 3 with g2 0 -> 0 / 0 / 1, small_tau30_pwr0p7 g2 0 -> 5 / 3 / 3) and over-fire 4.3 -> 3.4-4.6; Ti 6 L' / 4 L' (Kp unchanged or raised) raises over to 4-6 C and moves g4 to g2/g3. ORACLE itself trips g2 on these kilns. A Kp floor tied to the 1/6 duty quantum would need Kp x 25 C >= 1/6 (Kp 0.0067, 3x the oracle, beyond the 1.5x sanity cap). What would work is outside the gain rule: an integral preload at the first-ramp start (executor) or no-relay results refused on kilns with loop gain Kp K under 1. **Loop-weak refusal (owner ruling):** a no-relay result whose loop gain Kp x K = tau / (tc + L') is under `AZ_RES_LOOP_MIN` 2.6 is REFUSED with `REF_LOOP_WEAK` (JSON `refused_loop_weak`, `AUTOTUNE_AZ_RF_REF_LOOP_WEAK` 0x100000; model fields kept, no gains; the zones page says the zone needs the relay test, run with a shorter heater window). Threshold from the 8-seed sweep: every result under 2.5 tripped guard 4 in the first ramp, the healthy ones start at 2.73, big kilns sit near 24. Presets and seeds that lose gains (14 of 153 no-relay firings; before: over/under, trips): small_tau15 seeds 1, 2, 3, 5, 6, 8 (6 of 7; 4.33/0.50 over all 7, g4 6; seed 4 at 2.73 stays), small_tau15_b20 seeds 1-6, 8 (7 of 7; 3.49/0.56, g4 7), small_tau30_pwr1p5 seed 3 (2.45, g4; the other 6 seeds 3.25/0.17 -> 2.49/0.20). Pooled no-relay over the remaining 134 firings: 2.04 / 0.11, g1/g2/g4 3/1/0 (ORACLE 0/3/0 on those). **Review fixes (MED-1..4, LOW-5..8).** **MED-2 (the sim fires what Accept stores):** Accept persists K, tau, L = `ff_l_s`, kp, ki; it does not persist `pid_range_c`, and before this change the executor ran every persisted zone at the fixed `PID_FUNCTIONAL_RANGE_C` (25 C) while the e3q sim fired the engine's own range. Measured (E3t harness, 8 seeds, FULL 151 / no-relay 134 firings, over / under, first trips g1/g2/g4): reference (result range, L + window) 2.34/0.16, 4/7/0 and 2.04/0.11, 3/1/0; stored fields with range 25 C: 8.5/2.5 and 5.6-6.0/0.5-0.7 (over-fire 4x, gates fail either L choice). The ruling: (a) the stored L is `ff_l_s`, and the executor derives the range from the stored model through ONE shared pure function, `pid_range_model.h` (`pid_range_from_model`, `pid_range_hold_duty`): range = max(25, 2 k' (1 - u) (L_ff - window / 2)), k' = K / tau, u = (setpoint - ambient) / K clamped 0..1 at the zone's commanded setpoint, the window the zone's heater window. The engine result calls the same function. It applies only when the persisted model is valid (K, tau, L finite and > 0, else 25 C), is recomputed in `zone_refresh_ff_model_at` only when the setpoint or K changed (a few flops, no heavy math), never in an autotune run (E3g override) and never for a host-sim pinned zone. **BEHAVIOUR CHANGE: every zone that already has a persisted model now runs with a derived range wider than the 25 C it had before** (a few tens of C on a slow kiln at a high setpoint, 25 at the floor): the integral term and the feedforward correction clamp at a wider band. e3q now builds its firing config only from the persisted fields (`e3q_zones_from_result`) and flags the zone `derive_range`, so the production `zone_refresh_ff_model_at` runs the same code the executor does (u at the commanded setpoint, not at T_test). Result: sim_at_e3q gates pass with this config (1913 checks). **MED-1 (no-relay gate):** sim_at_e3q now has a relay-off pass (the same presets and seeds, `s_m1_relay = false`, same over / under / reach / per-guard Fisher gates, metrics tagged `@norelay` in `k_shift`); pinned cases: small_tau15 seeds 1, 2, 3, 5 are REFUSED with `REF_LOOP_WEAK` and fire nothing, seed 4 (loop gain 2.73) is kept. `sim_autotune_e3t` stays a study (the file `sim_autotune_e3t.c` was later removed, nothing gated on it; recover it from commit 39db67f9a). **MED-3 (overshoot gate):** the base gate is ORACLE + 0.5 C again (the 1.0 is reverted); every preset above it is an explicit `k_shift` entry at measured x 1.2. **MED-4:** `REF_UNSOAKED` moved to 0x0080 (it shared 0x80000 with `TWO_POINT`); a host test checks every `AUTOTUNE_AZ_RF_*` is a single bit and pairwise disjoint. **LOW-6:** the loop-weak hint names the cause (shorter heater window only for relay window; operator stop, blocked relay, relay limit, relay time have their own text) and always says no zone is saved. **LOW-7:** the FULL Kp pick is a pure function (`az_res_kp_pick`) with exact tests for one, two (lower) and three (middle, capped) candidates and the no-relay-point path; the hysteresis sweep requires all 7 widths to fit and compare; an Accept case covers SKIPPED + REF_LOOP_WEAK. **LOW-8 / first-kiln diagnostic:** the zones-page L column is "L stored" (`ff_l_s`) with the raw cold tangent as its own column; the result JSON carries `tangent_l_s`, `tangent_ratio` (tangent L / relay-matched L, FULL only) and `shadow_kp` / `shadow_ti_s` (the no-relay SIMC gains the same run's tangent would have given, FULL only, never used), so the first real FULL run shows whether the 0.25 scale is right.
**Re-measured on the stored-field firing config (E3t harness, 8 seeds; ORACLE in parentheses):** FULL 151 firings over 2.35 (2.17), under 0.16 (0.12), first trips g1/g2/g4 4/7/0 (2/7/0); no-relay 134 firings over 2.04 (2.12), under 0.11 (0.11), g1/g2/g4 4/1/0 (0/3/0). It reproduces the "result range" reference row (u at the commanded setpoint instead of at T_test moved nothing but one no-relay g1 trip, 3 -> 4). **Per-preset FULL overshoot above ORACLE after E3u (sim_at_e3q, 5 seeds; M1 / ORACLE; listed shifts are measured x 1.2):** big_uncoupled 5.08 / 4.28 (+0.80), big_dead_time_x2 4.69 / 3.60 (+1.09), big_coupling_strong 5.02 / 4.31 (+0.71), big_coupling_vstrong 4.99 / 4.28 (+0.71), small_tau15_b20 3.77 / 3.07 (+0.70), small_tau30_pwr0p7 1.81 / 0.99 (+0.82), size_3h_3z 4.83 / 4.27 (+0.56), size_6h_3z 5.30 / 4.03 (+1.27), size_3h_3z_b20 0.66 / 0.28 (+0.38, inside the gate); every other preset is inside ORACLE + 0.5. Pre-E3u FULL over was 2.32 pooled (8 seeds) against 2.35 now (+0.03); the per-preset increase above ORACLE comes from the Kp x1.5 / Ti x0.5 of the new rule on the big kilns. Relay-off pass (5 seeds) listed shifts: size_20min_1z +0.78, small_tau30_b50 +0.80, small_tau30_pwr0p7 +1.01, small_tau60_pwr0p7 +1.02, small_tau60_pwr1p5 +0.93, size_90min_3z +1.18, size_3h_3z_b20 +1.66; pooled relay-off guards g1 1/0, g2 1/1 of 89 firings (Fisher p 1). **Negtests re-run AFTER the rebase on 550e89c6d (tools/negtest.ps1 via -Command build_host_tests.ps1 -Only, all CAUGHT, baseline passed, real tree unchanged): host 11 of 11, e3q 6 of 6 (the five below plus "e3q pools results Accept would refuse, gating removed"), JS 6 of 6; the older first-round and loop-weak lines in this paragraph are from before the rebase (same mutations, not re-run):** host, first round (prestart, 10 mutations): Kp least aggressive CAUGHT; Kp = top candidate MISSED (equivalent, below); no relay-point cap, no relay-period Ti floor, tangent scale 1.0, Ti 13 L', no tau term in Ti, tc floor 0.053, static cap 1.0, e3q overshoot allowance 0 CAUGHT. Loop-weak (5): "NEGTEST: all 5 mutation(s) CAUGHT; baseline passed; real tree unchanged" (no refusal, threshold 3.0, threshold 2.4, flag not set, gains kept when refused). Loop-weak JS (2): "NEGTEST: all 2 mutation(s) CAUGHT; baseline passed; real tree unchanged" (hint dropped, hint on the wrong flag). Review fixes, host (11, re-run post-rebase): "NEGTEST: all 11 mutation(s) CAUGHT; baseline passed; real tree unchanged" (range helper floor only, window subtracted twice, REF_UNSOAKED back on 0x80000, accept stores l_use_s, accept lets a loop-weak result through, Kp pick two candidates give the higher, no relay-point cap in the pick, executor invalid model keeps the derived range, pinned zone overwritten, autotune-run range overwritten, shadow_kp dropped from the JSON). Review fixes, e3q (5): "NEGTEST: all 5 mutation(s) CAUGHT; baseline passed; real tree unchanged" (range helper returns 25 C always makes the e3q gate fail; pin seed 4 flipped; pin seed 1 flipped; loop-weak threshold 2.0; overshoot gate base 0.1). Review fixes, JS (6): "NEGTEST: all 6 mutation(s) CAUGHT; baseline passed; real tree unchanged".
**E3u on top of E3v / E3r (rebase, final table regeneration).** Rebased onto origin/dev (E3v 90e08f13f, E3r dc75c223b, decision 70): `AUTOTUNE_AZ_RF_REF_LOOP_WEAK` is a per-result term in `autotune_az_result_acceptable` beside E3v's run-flag `AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS` refusal (both kept); the MED-4 move of `REF_UNSOAKED` to 0x0080 still collides with nothing (the disjoint-bits test passes with E3r/E3v's bits). `k_shift` was regenerated (`KILN_E3Q_GEN=1`) on the relay-off pass, the base 0.5 overshoot gate and the derived-range firing config, and every change against E3v's table is justified: REMOVED (the E3u gains made them unnecessary; a removed entry is a tightened gate, never a loosened one): big_top_loss_x1p5 aborted_runs, big_coupling_strong aborted_runs and small_tau60_pwr1p5 aborted_runs (no longer measured at 5 seeds after the rebase; cause not isolated, plausibly E3r's guard changes); asym_unc_power70 over/under_excess, size_20min_1z under_excess, small_tau15 under_excess and guard_g4, small_tau15_b20 under_excess and guard_g4, small_tau30_pwr0p7 under_excess, small_tau30_b50 over_excess, size_3h_3z_pwr0p7 over_excess and pooled_guard_g4 (the old tangent L and the lowest-Kp FULL rule; the new rule measures inside ORACLE + 0.5 / +0.5 and no pooled g4 at 5 seeds). CHANGED: big_coupling_vstrong over 0.6536 -> 0.8527, size_3h_3z over 0.6291 -> 0.6679, size_6h_3z over 1.0290 -> 1.5198 (the new FULL Kp x1.5 / Ti x0.5 rule overshoots more on the big kilns, measured x 1.2; E3v's numbers were the old FULL rule); size_3h_3z_b20 over 1.0668 -> 0.8192 (tighter). ADDED: big_coupling_strong over_excess 0.7775 and small_tau30_pwr0p7 over_excess 0.9782 (FULL, new rule); and the relay-off pass, all over_excess (the loop-weak refusal and the SIMC L' = 0.25 x tangent leave these presets above ORACLE + 0.5, measured x 1.2): size_20min_1z 1.3441, small_tau30_b50 0.9598, small_tau30_pwr0p7 1.2061, small_tau60_pwr0p7 1.2204, small_tau60_pwr1p5 1.1172, size_90min_3z 1.4177, size_3h_3z_b20 1.9808 (all `@norelay`). **Pooled table, 20 seeds (sim_at_e3q `KILN_E3Q_SEEDS=20`, 11007 checks pass; report mode, over/under mean C over all fired seeds, M1 vs ORACLE):** FULL 404 firings over 2.63 vs 2.35, under 0.19 vs 0.14, pooled g1 9 vs 2 (Fisher p 0.064), g2 20 vs 25 (p 0.54); relay-off 361 firings over 2.18 vs 2.32, under 0.10 vs 0.09, pooled g1 9 vs 0 (p 0.0037, the 5 of those 9 are size_6h_3z, QUICK at the 16 h cap, the known E3s-area item), g2 6 vs 8 (p 0.79), g3 1 vs 0. The 20-seed pooled g1 on the relay-off path is significant and is a report, not a gate (the 5-seed gate passes). **"uneven closed loop" at noise 0.5:** E3r's agent saw M1 1.99 vs ORACLE 1.46 + 0.5 fail. With the E3u gains it PASSES: overshoot M1 1.70 vs ORACLE 1.46 (allow max(0.5, seed sd)), undershoot 0.00 vs 0.00, seeds M1 0.99 / 2.09 / 2.03 vs ORACLE 1.05 / 1.66 / 1.68. At noise 0.5 the rest of the 5-seed e3q (tables are the 0.3 C measurement) shows 14 non-listed failures, of which the gain-related ones are big_dead_time_x2 over_excess 1.3089 (bound 1.3027), size_3h_3z over_excess 0.8209 (bound 0.6679), small_tau15 over_excess 0.5827 (gate 0.5) and small_tau60_pwr1p5@norelay over_excess 1.5542 (bound 1.1172); not loosened.
**Accept-only pooling and the g1 breakdown (review round 3).** The e3q pooled closed-loop metrics (over/under, guard counts, Fisher, the per-preset gates) now count only results Accept would take: run flags free of `AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS` and every zone `autotune_az_result_acceptable` (the predicate is now the inline `autotune_az_result_acceptable_inl` in `autotune_az_result_ok.h`, used by `autotune_az_accept.c` and the sim). The rest, with the E3v budget runs, goes to a report-only line (5 seeds: 9 unacceptable FULL firings, 0 relay-off). k_shift effect: `size_3h_3z_b20 over_excess` dropped, `big_dead_time_x2 over_excess` 1.3027 -> 1.9049 (LOOSER, a sample change: the one unacceptable firing that was excluded had a low overshoot, the remaining 3 seeds measure x 1.2 = 1.90; the 5-seed gate had to follow the measured number, it is a finding about that preset's gains, not a gate relaxation). **g1 at 20 seeds, accept-only (M1 vs ORACLE), derived range vs a fixed 25 C range for the M1 firing (diagnostic, `KILN_E3Q_FIXRANGE=1`, no code change):** FULL 367 firings: g1 M1 3 / ORACLE 2 (Fisher p 1.0; small_tau15 seed 1, small_tau15_b20 seeds 1 and 11, each also tripped by g3 with 25 C); with a fixed 25 C: g1 0, but g2 4 vs 25 (p 8e-5) and g3 129 vs 0 (p 3e-45): the derived range removes 129 g3 (runaway) trips and does not cause FULL g1. Relay-off 361 firings: g1 M1 9 / ORACLE 0 (p 0.0037, STILL SIGNIFICANT): big_uneven_power70 3 (seeds 5, 6, 13), asym_unc_toploss 1 (seed 6), size_6h_3z 5 (seeds 9, 10, 11, 16, 17); with a fixed 25 C: big_uneven_power70 seed 5 and size_6h_3z seeds 9, 10, 11, 16 go away (5 of 9), the other 4 stay (g1 4 vs 0, p 0.124) and g3 goes to 79 vs 0 (p 3e-26). So the derived range causes about 5 of the 9 relay-off heating-failed trips (`size_6h_3z`, QUICK at the 16 h cap, mostly) while removing 79 runaway trips. Per the ruling, nothing was tuned; it is reported to the coordinator.
**Equivalent mutant:** "Kp = top candidate" is not caught because with the relay-point cap min(top, relay point) equals the median on every plant the sim reaches (the relay point is never the highest candidate).
**Order.** Wave 1 in parallel (disjoint files): E3c (`test/sim_firing_eval.*`), E3f (`autotune_engine*`, engine prestart
test), E3g (`profile_executor*`, executor prestart test). Wave 2: E3d (after E3c) with E3h (after E3g). Wave 3, after
the coordinator rules on E3d: E3e (new module + `sim_firing_eval.c`) with E3j (`sim_autotune_engine.c`, stubs). Wave 4:
E3i (executor) with E3k (engine). Wave 5: E3l (`_fit.c`), E3m (`_guard.c`), E3n (`_trace.c`) together. Then E3o, E3p,
E3q in sequence. E6 can start on E3f's status fields; E5 after E3p (`az_result_t`). The only shared edits across a
wave are one-line `CMakeLists.txt` / `build_host_tests.ps1` entries and append-only header blocks: rebase, never
edit the same block in two packages.

**Design questions (the coordinator decides; recommendation first).**
- Q1 Sim of the bring-up. Rec: fake executor on the stepwise S3 evaluator (E3c/E3j; real pid.c, ramp_assist,
  thermal_guard), with contract tests on the real executor (E3h) and the E3i parity test. Alt: link the real executor
  into the sim (about 10 k lines plus NVS, history and firing-stats stubs); scripted fake only (no fidelity).
- Q2 Gains for zones that already have accepted gains. Rec: bootstrap on every tuned zone (owner "start every zone from
  the same gains"; S4 measured BOOT-only; an old STEP fit can be 2.5x too hot on a big kiln). Alt: plan 2.1, accepted
  gains where present.
- Q3 FF and coupling in the bring-up. Rec: off on every tuned zone (as the S4 BOOT arm, which has no model). Alt: the
  stored model's FF (stale matrices feed the hold solve, E5 note).
- Q4 Ramp rate. Decision 9 as written never binds (cold k' is 1.5-3x the hot one, S2a). Rec: the S2a harness rules the
  7.2 and S2c gates were measured with: duty backoff x0.85 per 5 min while the mean duty is above 0.85 (floor 25 % of the
  rate) plus, from ramp 2, 0.8 k'_ramp (0.9 - u_hold(T)) from the running curve; E3q re-measures. Alt: ramp lock and
  ramp_assist only; backoff only.
- Q5 ramp_assist in M1. Rec: firmware default on (stretch cap landed; normal machinery); E3d and E3q measure RA=1. Alt:
  off, as the S4 gate (RA=0).
- Q6 Checkpoint hold length (turning-point detector of decision 7 not built). Rec: as S2a: 20-60 min until u_inf is
  stable within 2 % and 2 fitted tau_u have passed (inside the owner's 15-60). Alt: build the turning-point detector
  (new, unmeasured).
- Q7 Gains at the checkpoint and T_test. Rec: per S4, no gain or FF change anywhere in the run; bootstrap and the wide
  range run through the dwell and end with the executor run at hand-over, never persisted; the result only proposes
  gains (E5). Case 4's "checkpoint gains" text becomes "bootstrap gains and the wide range are never persisted"; the
  restore-the-range note of 2.1 is moot; E9 prunes 2.1's "first-estimate gains".
- Q8 Supply factor. Rec: factor 1 on every zone in v1 (owner decision 10; S4 gated no-CT); delivered duty = relay
  on-ticks. A per-zone CT factor is a later package. Alt: CT factor now for zones that own a CT channel.
- Q9 Pre-heat 16 h estimate. Upper bounds put a default 1300 C big kiln at about 16.2 h (2.3 + 4.8 + 0.75 + 3.3 + 4 + 1)
  and refuse it. Rec: schedule time at the commanded rates + checkpoint cap + 90 min dwell + 1 h relay; the checkpoint
  re-checks with measured rates (`aaz_checkpoint_plan`); a hard 16 h timeout ends in the Quick result after the dwell,
  no result before. Alt: upper bounds; informational only.
- Q10 Workspace. Rec: one `heap_caps_malloc(MALLOC_CAP_SPIRAM)` at start (about 120 kB with E3l/E3o), start refused
  if it fails, freed when the result has been copied into `s_at`. Alt: static `EXT_RAM_BSS_ATTR` (always resident).
- Q11 Float stores vs the double `aaz_*` API. Rec: float stores, double scratch per fit (transient PSRAM), API and S2a
  tables unchanged. Alt: float API (re-run every S2a/S2c gate).
- Q12 Where fits run. Rec: autotune `task_entry` after the tick, outside `s_at.lock` (same task as `aaz_gb_tick`, the gb
  contract), gb refit every 10 min, exp/dwell fits every 5 min, relay fit once; each logs its duration; split per zone
  across ticks if one exceeds 200 ms. Alt: a separate worker task (needs a snapshot or lock for the gb state).
- Q13 Guard-1 fix placement. Rec: decided on E3d's numbers; prefer the hold-entry seed to the b' hold estimate (E3h
  API, E3l call: measured data, no guard change); a bootstrap rule goes into E3e. Guards are never loosened.
  Ruled 2026-12-15: no change, see the rulings paragraph below.
- Q14 Relay vs load cap (sum u_hi over the cap). Rec: shrink d until it fits, skip the relay below d = 0.1 (stage-2
  result, flagged). Alt: abort with the Quick result; skip at once.
- Q15 Pause during M1. Rec: pause/resume refused, stop = abort. Alt: allow (identification corrupted).
- Q16 Bring-up records. Rec: no firing-stats record and no adaptive harvest; live history ring kept for the graph. Alt:
  record as a firing.
- Q17 k'_cold for the a3 bound. Rec: the bootstrap's warm-up k' (scatter 0.36-1.6x stays inside 12 / 5.41); E3q
  asserts no refit hits the bound. Alt: 0 (no clamp).
- Q18 `size_class`. It branches nothing, and the early-step tau its section 1.3 bounds use has no source in M1. Rec:
  report `tau_climb_s = K_cp / k'_cp` and drop `size_class` from v1. Alt: label from tau_climb with the bounds scaled.
- Q19 "every tuned zone below `T_test - 100 C`" (section 4). Rec: refuse when any tuned zone reads at or above it.

**Coordinator rulings (2026-12-15).** Q1-Q8 and Q10-Q19: the recommendation is adopted as written. Q9: the
estimate before heat counts expected phase times: the schedule at commanded rates, the expected checkpoint (the 45 min hold the S3/S4 harnesses use, not the 60 min cap), a 90 min dwell and 1 h of relay. The start is refused only when that expected
total is over 16 h; the hard 16 h timeout stays, with the Quick result after the dwell. Whether to raise the
16 h cap for big kilns is an open owner question. Q13 (decided on E3d's numbers,
`docs/audits/autotune_e3d_boot_g1_2026-12-15.md`): no change, candidate (d). On M1's schedule the BOOT dwell guard-1
count falls to 9/520 (RA=1) and 18/520 (RA=0); the S4 final-hold count is an artefact of the S4 profile and is no longer
a bootstrap measure. The hold-entry seed is dropped: seeding the b' hold estimate trips guard 1 on 309/520 and ends 254
seeds over 2 C under. No Ti rule (adds nothing). E3e keeps DEC unwind 0.3 (0 trades hold aborts for 3x more dwells over
5 C; 0.5 the reverse). E3h/E3l add no hold-entry seed. The remaining aborts (climb guard 1 on hold-limited kilns, candle
guard 3 on small fast kilns) are counted in E3q; the candle guard 3 belongs with E3e's cold cap.

**Risks.**
- The bring-up is validated on a model of the executor; real-executor drift (lock, stretch, arrival gate, guard inputs)
  is caught only by the E3h contract tests and the E3i parity test.
- Guard 1 may also trip in the climb on under-powered kilns below the 900 C slow-climb relief (hold_1p10_6h type) and
  guard 3 on the coast after hold-now; margins stay, so a kiln may end in an abort with no controller-side fix (E3d
  measures both).
- The detector and 7.2 gates were measured with a harness PI and RA=0; the firmware runs bootstrap PI with ramp_assist
  on. E3q must re-measure; a shift needs a coordinator call, not a looser bound.
- Soft-double fits on the ESP32-S3 (no double FPU) may take hundreds of ms on 1440 samples x 3 zones; a 1 Hz task stall
  delays guard checks. Q12's cadence and logged durations are the control.
- Autotune stack: 2960 B worst of 4608 B; every package must keep fits off the tick path and re-measure.
- Lock order: snapshot and hold-now must never be called under `s_at.lock`; the sim's lock-depth asserts are the check.
- Sensor model unvalidated (pure delay vs 4-pole; size_6h trips unresolved), real-kiln effects of S2c (drying,
  burnout, quartz, vents) not in the plant: empty-kiln wording belongs to E7.
- Reboot: executor warm-start/replay must never pick up the RAM profile (E3g case 13).
- 15 packages share two internal headers; append-only blocks and the wave order keep rebases trivial.

## 10. Decided in this plan (not owner questions)

- `model_k_dc` is the effective gain, with `model_source`; the loss model (C3) covers other temperatures.
- Accept is all-or-nothing for the set, and always persists a valid model.
- adaptive_tune keeps the accepted rule by rescaling gains.
- A user abort or time-out after the dwell offers the Quick result; a guard trip offers nothing.
- No resume after a reboot in v1.
- Under a load cap: cumulative-duty offsets, refuse when `sum u` exceeds the cap, never defer silently.
- A single-zone re-tune writes that zone only.
- M1 runs with one tuned zone, so the slow-kiln stop always has somewhere to send the user.
- Identification constants are scaled to the measured kiln (section 1.3); the size class is reported,
  never asked.
- S2a round 4 (coordinator, 2026-12-14): the stationarity window floor is the checkpoint-hold tau (built default). Floor windows
  are 7-22 min against 180-360 min for the slowest tau, so the 90 min dwell minimum does the work and **must never be
  shortened**. A refused two-point refit falls back to the single-point secant-K FOPDT, flagged; the refusal is counted as its
  own gated quantity. The gamma-term hold fit (u = c + alpha x1 + beta x2 + gamma r, gamma = 1/k') is NOT adopted: the
  prediction feeds only the run-time estimate now (round-3 reviewer experiment, hold_0p94: gamma 12.4-15.0 against the true
  1/k' 15.2, 1-18% low).
- Bootstrap PI for never-tuned zones (S3, 2026-12-14): **DECIDED by the coordinator, round 4: `SFE_BOOT_DEFAULT` =
  `SFE_BOOT_ADAPT_DEC`**, one algorithm for every kiln size: wide `pid_range_c` (10 x (max_temp - 20)) on RAM-only
  bootstrap zones + start Kp_d = 1/(0.04 (max_temp - 20)) lowered to Kp = 1/(k' x 450 s) from the in-loop warm-up
  tangent (bumpless re-seed; k' is re-estimated every 5 min until the reading is 100 C above ambient, Kp follows each
  estimate, a single upward step is at most 1.5x and Kp never exceeds Kp_d) + Ti = 3600 s x min(1, 0.15/k') with a 600 s
  floor + duty capped at 0.17 until the first k' estimate + Kd 0 + at the ramp-to-hold transition 0.3 x the climb
  duty r/k' subtracted from the integral. Decision A (T 300 s, full unwind) is kept as `SFE_BOOT_ADAPT`, and the
  pre-Ti `SFE_BOOT_ADAPT_REC`, as printed measurements only. E3 notes are in section 2.1 (restore
  `PID_FUNCTIONAL_RANGE_C` at the checkpoint switch, never persist the wide range, stall/budget stop for a dead or
  weak zone). **Why not A as decided (measured with the k' estimated in the loop):** the in-loop tangent scatters
  0.36-1.6x of the plant's k' (not a constant bias), so the full r/k' unwind over-subtracts whenever the estimate
  lands low: on `big_dead_time_x2` hold p-p is 24.7 C under A against 6.0 C under the default (the four default
  presets give p-p 3.5-6.0 C, lag <= 16 C, no S8 trip); 0.3 is the smallest-ratio-justified fraction (0.36 x r/k'
  is the most the integral may lose when the estimate is at its lowest). The 30 C hold p-p loosening that hid this
  ring is gone: the bootstrap test bounds hold p-p at 10 C again. Table in section 11. The earlier Kp = 1/(0.1 (max_temp - 20)) with the 25 C range limit-cycles
  (pid.c clears the integral outside the range); the options below were measured (the evaluator runs each through `sfe_bootstrap_zone_ex`); (d) scores best on every
  metric on every preset among the fixed-gain options. Worst case over the four default presets (`big_uncoupled`,
  `big_dead_time_x2`, `big_top_loss_x1p5`, `big_uneven_power70`), T_cp 834 C, ramp lock 25 C; lag and overshoot are
  smoothed/raw (C), p-p and offset over the last 30 min of the 45 min hold:

  | Option | lag | overshoot | hold p-p | offset | out of band | lock | run total (incl. 45 min hold; T_cp reached at about 7.0 h) | max rate |
  |---|---|---|---|---|---|---|---|---|
  | plan (25 C range, Kp 0.0078) | 38 / 55 | 10 / 11 | 44.5 | -3 | 17% | 4.3 h | 12.0 h | 19.7 |
  | (a) wide range | 24.5 / 25.5 | 26.6 / 28.2 | 16.1 | +21 | 14% | 0.1 h | 7.9 h | 10.8 |
  | (b) re-seed on re-entry | 27.7 / 34.5 | 23.7 / 25.3 | 29.8 | +20 (-23 end, uneven) | 1% | 2.0 h | 9.8 h | 19.2 |
  | (c) Kp 1/25, range 25 | 24.9 / 40.0 | 10.2 / 26.3 | 47.5 | -8.5 | 12% | 1.7 h | 9.5 h | 18.8 |
  | (e) (a) + Kp 1/25 | 16.9 / 31.9 | 13.8 / 32.4 | 51.7 | +5 | 5% | 0.6 h | 8.4 h | 18.8 |
  | **(d) (a) + Kp 1/(0.04 span)** (start gains of decision A) | **13.9 / 18.8** | **12.9 / 14.0** | **6.1** | **+10** | **0%** | **0.0 h** | **7.8 h** | **14.1** |
  | (f) (d) + re-seed on re-entry | same as (d) | | | | | | | |

  (a) and (b) leave the integral windup (Ti 1 h against a 5 h ramp at a P-only lag of 22 C); (c) and (e) use too
  much gain for a 60 s PWM window plus sensor delay and swing 40-50 C; (d) is the only option inside the 25 C
  band on both smoothed and raw lag with no limit cycle. Re-entry re-seed never fires once the range is wide
  (f = d), so it is not built. The remaining +10 C hold offset is windup still decaying; the checkpoint switch
  takes over at the end of the hold. FULL set (`big_rad60`, `big_load_3x`, `big_coupling_vstrong`,
  `big_coupling_medium`, `big_underpowered_top`) with (d): lag <= 14.3, overshoot <= 15.5, p-p <= 5.0, 7.8 h.

- **Climb headroom detector (owner 2026-12-14, S2c): the online two-node grey-box detector (b') replaces (i) as the default; (i) stays selectable
  (`KILN_SIM_DETECT=i`) for comparison and is the per-zone no-fit fallback.** Definition, numbers, risks and open choices: "S2c" at the end. Record of the
  round-4 choice that (b') replaces:
- **Climb headroom detector (round 4, coordinator 2026-12-14; superseded by (b') above): (i) HOLD_EST was the default.** `u_hold_est = mean(u_delivered) - r / k'_ramp`
  over a 10 min window, gone at >= 0.85 (`AAZ_HEADROOM_DUTY`), k' from the last window of ramp 1 against the measured checkpoint hold; no k'
  (NaN or <= 0) falls back to (ii), the saturation test. Round-4 table (40 kilns that reach nominal, 200 runs; 7 / 8 hold-limited kilns, CT / no CT):
  (i) 0 / 0 false triggers, mean T_test - T* -10.6 / -16.8 C [-110..+37], 11 / 16 early, 4 / 0 late, max true hold at T_test 0.90 / 0.97;
  (ii) 10 / 10 false triggers (big_underpowered_top, big_uneven_power70 stop 226-230 C short), -49 / -40 C, 23 / 25 early, 0 late;
  (iii) 0 / 0 false triggers, +7.6 / +9.4 C, 5 / 5 early, 15 / 15 late, hold 0.92 at T_test (edge of the relay skip). Full per-preset table in
  "S2a round 4". Known bounded miss of (i): the 6 h kiln with hold 1.10 (hold_1p10_6h) fires early with a true hold of 0.71-0.80, up to about
  100 C below `T*`; this is on the safe side (a lower `T_test`, never a saturated hold) and stays in the known-miss tables. Cheap fixes tried by
  the round-4 reviewer did not help: caps or floors on k', arming delays, a longer window, a confirmation window.
- S2a hold-duty curve: free-constant bins anchored on the soaked checkpoint hold, not `u - r/k'` per bin (section 2.1
  step 2; numbers in section 7.2). As built (`aaz_hold_curve_fit_offset` + `aaz_loss_anchor`; the literal form `aaz_hold_curve_fit` stays for `aaz_checkpoint_solve` and the host test, `upred_lit` only in `test_autotune_allzones_ident.c`).
- S2a measured alternatives, as built: stationarity window floor on the checkpoint tau (built; the climb tau K_secant/k'_cold was measured, not adopted); small-kiln k' handling (no third rule, misses accepted); CT harness model parameters (sim only); float stores plus double fit scratch (about 11.5 kB) in the PSRAM workspace in production (`autotune_engine_allzones.c:464`).

## 11. Owner decisions 2026-12-13

1. **`T_test`.** Default max(70% of the kiln max temperature, min(85% of it, 800 C)), the kiln max being the lowest tuned zone's
   `max_temp_c` (910 C on 1300 C, 765 C on 900 C, 800 C on 1000 C). Editable. Refused above the kiln max temperature, which is not the Pico shutdown
   ceiling. The 85% consequences are in section 2.1.
2. **Warm-up.**
   - candle at 80 C/h to 120 C, hold 60 min
   - then the slowest tuned zone's wizard max_ramp (150 C/h when none is plausible; ATTIME 2026-12-20, was `min(150, max_ramp)`)
   - no slow-down at 573 C
   - all values editable
3. **Run cap.** 16 h. The estimate is shown at start; the run is refused when the estimate is over
   the cap by more than 1.5 h, and a plain warning is shown whenever it is over the cap at all.
4. **Full mode (coupling matrix)** is built only if the S4 build gate proves it.
5. **Vents, fans and aux outputs.** Optional, default off. A start-card option leaves them on their
   normal rules, and the result is then flagged.
6. **If S4 shows only a time or reach-temperature win,** proceed, provided no firing metric is worse
   than ISO beyond the seed spread.

7. **Checkpoint.** At 75% of the way to `T_test` (editable). The hold length is not fixed: the
   checkpoint hold starts when the ramp reaches `T_cp`; the firmware detects the turning point, the
   moment the reading stops moving the way the ramp drove it and starts moving back (overshoot peak,
   confirmed by a least-squares slope of the opposite sign beyond 3 sigma of the measured noise; if the
   approach has no overshoot, the moment the fitted hold duty starts settling). From that turning point
   it measures for a time derived from this kiln's own response: long enough for the fitted duty decay
   `u(t) = u_inf + B e^(-t/tau_u)` to converge (u_inf stable within 2% across two successive fits),
   expressed as a multiple of the time from ramp end to the turning point and of the fitted `tau_u`,
   bounded 15-60 min. The run-time estimate uses the upper bound until the turning point is seen.
8. **SUPERSEDED 2026-12-14 by "find it while climbing" below.** *(Old text: `T_test` out of reach or over the cap at the checkpoint. Continue automatically to a lowered
   `T_test` (highest temperature where every zone's predicted hold duty is at most 0.85 and the run fits
   the cap), flagged, when it is at least `T_cp + 50 C`; otherwise stop at the checkpoint and offer the
   flagged checkpoint result.)*
9. **Warm-up ramp cap from k'.** The warm-up ramp is min(150 C/h, slowest tuned zone's max_ramp, 80% of
   the k'-predicted rate at 0.9 duty), so a slow kiln never runs the ramp lock at full duty.

### Owner decision 2026-12-14 (replaces decision 8): find it while climbing

"Find it while climbing." No prediction decides the lowered T_test. Keep climbing past the checkpoint; if a zone runs out of
power headroom on the way up (measured duty), that temperature becomes T_test and the tune runs there. Stop at the checkpoint
only if headroom is already gone there (measured at the checkpoint hold). Works without a CT. Consequences: the checkpoint
prediction no longer drives the stop or decision 8; it feeds only the run-time estimate. The relay skip stays decided at T_test
from the measured hold (d_max < 0.1). Built (S2a round 4): `aaz_checkpoint_plan` stops on the measured hold only; the margins m
and m_u and `aaz_lowered_t_test` are removed; `aaz_headroom_gone` is the detector (candidates and numbers: section "S2a round 4").

### Owner ruling 2026-12-23 (atplan): the checkpoint may plan a lower level, only instead of a stop

Exception to "find it while climbing" above, and only that: where the run would otherwise stop at the checkpoint with no result, it may be aimed at a lower test level instead. Everywhere else the 2026-12-14 decision stands, and the climb detector still lowers by measurement, also below the planned level.

Rule (`az_ws_checkpoint_replan`, `az_ws_plan_level_c`): the origin estimate is over the 16 h cap, the stop is on the estimate alone (CP_HEADROOM not set, estimate finite). The planned level is the highest one that is under the stated level whose estimate fits 16 h minus 0.5 h. The estimate is the first-leg-scaled total, multiplied by max(1, origin estimate divided by the scaled total at the stated level). This anchor means the stated level never fits and the plan is never more optimistic than the rule that stopped the run. The level is not below the kiln's default test temperature and not within 50 C of the checkpoint temperature. If one exists the run goes on at it with full settle and dwell and sets `AUTOTUNE_AZ_FLAG_T_TEST_PLANNED` (0x4000000). If none fits, it stops as before (CP_STOP and CP_ESTIMATE). The run never goes on at the stated level: that was tried (flag CP_CLEARED) and removed, because it is outside the ruling and heated 6.5 h longer than dev on one e3q seed. The flag does not block Accept and is not in the save-on-request list; the persisted layout fingerprint is unchanged. A run that the origin rule lets finish is untouched. The planned hold triggers when the highest setpoint over the tuned zones reaches the planned level (an approach-rate cap on one zone does not hide the others). A planned run that ends before the settle (abort, trip, cap) publishes no test level.

Margin and evidence: 0.5 h. Measured with the anchored estimate: margin 0 plans 4 of the 5 main-grid stops and one ends at 15.73 h with RELAY_TIME and RELAY_SKIPPED, so margin 0 is not used. Margin 0.5 h plans 2, which end at 13.77 h and 13.47 h with the relay done, about 2 h before the 15.5 h aim. On the two main-grid rows the anchor, not the margin, keeps the plan conservative: they end 1.7 and 2.0 h before the aim. Three other planned runs end close to it, so there the margin does real work: e3q size_6h_3z seed 4 (981 C) 14.5 h, e3q hold_0p86 seed 1 (1009 C) 15.4 h, m1 big_underpowered_top (963 C) 15.2 h, the last two only 0.1 to 0.3 h before the 15.5 h aim. All are relay-checked and accepted. Main grid: 2 rows change from stop to accepted, all 103 rows that finish on dev are identical, none passes 16 h; x2/x3 grid unchanged (ATLOW_STUDY section 11). Known limits, not fixed here: the remaining time shown after a plan is the unscaled in-run estimate; the start warning does not say the checkpoint may test lower; an unconverged checkpoint with high duty is still planned.

### Owner decision 2026-12-14 (climb detector): the online two-node grey-box detector (b') replaces (i)

Replace the climb headroom detector (i) (`u - r/k' >= 0.85`) with the online two-node grey-box detector (b'). The owner accepted that slow kilns
climb about 2.5-3 h longer after the checkpoint (to land near the real limit) and fast/medium kilns 5-20 min longer. No probe holds. The detector judges
only at the current reading (no forward prediction). Built in S2c (section "S2c"): `aaz_gb_init/tick/refit/metric`, default in the harness; (i) stays selectable for
comparison only and as the per-zone fallback while a zone has no fit.

### Owner decision 2026-12-14 (decision B): bootstrap on every kiln size

Owner wording: "all-zone autotune runs on EVERY kiln size, no size refusal; the starter gains must continuously
watch the temperature rate and adjust the gains as necessary." Then: "I prefer to have one algorithm that works
for all." Then: "Can we start with the same gains and have it auto-adjust based on the temperature rise rate?" And:
"If it detects that it's rising slowly, I do want it to adjust to rise faster; it should not wait until the first
checkpoint to do this." So: one bootstrap algorithm, the same code and constants on every kiln (no size classes, no
branch on size or tau), every zone starting from the same fixed gains, adjusting gains from the measured rise rate
(rise per unit delivered duty, k') from early in the bring-up, no updates while k' is unobservable (saturated duty,
ramp lock). **The choice among the candidates below is the coordinator's; S3 only measured and recommends.**

Measured by S3 in the closed-loop evaluator (`sim_firing_eval`, candidate harness `sim_boot_table.h`, run with
`KILN_SIM_BOOT_TABLE=<set>`; every candidate is one `sfe_adapt_t` configuration of the same evaluator code):
25 S1b generator points (size 20 min .. 6 h, bias/power/coupling/load/radiation variations, `small_tau15/30/60` and
their pwr/bias variants) + the 9 big presets; T_cp 834 C, 45 min hold, ramp lock 25 C, k' estimated in the loop.
`cost` = sum of violations of lag(smoothed) <= 25, overshoot(smoothed) <= 20, overshoot(raw) <= 20, hold p-p <= 10,
total <= 12 h, end error <= 15, 1 s rate <= 33.3 (the cost keeps the old 1 s rate; the S8 verdict below uses the S8 window metric) (weights in `bt_cost`); `ORACLE` = the best FIXED Kp (grid 0.0006 ..
0.0195) chosen per kiln with hindsight, i.e. what a perfect one-shot tuner of a fixed PI could do. Small = 14 points
(tau <= 1 h), big = the other 20.

| Candidate (all start at Kp_d = 0.0195, wide range, Ti 1 h unless noted) | small mean cost | small worst: lag sm/raw, over sm/raw, p-p | big mean cost | big worst: lag sm/raw, over sm/raw, p-p |
|---|---|---|---|---|
| d: fixed gains, no adaptation | 230 | 25/151, 179/305, 380 | 1.7 | 25/29, 17/27, 33 |
| A, T 300 s, full unwind (decision A) | 39.6 | 41/94, 51/81, 131 | 2.5 | 31/37, 4.5/22, 30 |
| A, T 450 s, full unwind | 27.8 | 47/65, 51/81, 24 | 2.5 | 31/37, 4.9/12, 31 |
| A, T 450 s, unwind 0.5 | 25.6 | 47/66, 51/81, 22 | 0.5 | 31/38, 6.3/12, 15 |
| **A, T 450 s, unwind 0.3 (`SFE_BOOT_ADAPT_REC`)** | **24.3** | 47/66, 51/81, 19 | **0.2** | 26/29, 10.8/12, 14 |
| A, T 450 s, no unwind | 23.7 | 47/66, 51/81, 16 | 0.3 | 25/25, 17/18, 14 |
| A, T 450 s, unwind 0.3, Ti = 3600 x min(1, 0.15/k') floor 600 s (REC + Ti) | 21.0 | 32/69, 51/81, 17 | 0.2 | 26/29, 11/12, 14 |
| **Decided default `SFE_BOOT_ADAPT_DEC`: REC + Ti scaling + duty cap 0.17 until the first k'** | **13.9** | 32/67, 37/60, 18 | **0.2** | 26/29, 11/12, 14 |
| DEC + ramp feedforward u_ff += 0.5 x r/k' (`SFE_BOOT_ADAPT_DEC_FF`, measured only) | 16.3 | 34/67, 37/60, 21 | 0.8 | 27/30, 6.3/13, 15 |
| A, T 600 s, unwind 0.5 | 30.0 | 51/64, 51/81, 20 | 0.5 | 32/38, 6.3/11, 14 |
| A with Kp allowed above the start (cap 0.04) | 39.6 | same as A | 20.4 | 25/34, 14/35, 45 |
| 1. running k' (LS of 5 min rate vs duty, bounded 0.6..1.6 x tangent), T 450 | 58.4 | 88/140, 51/81, 112 | 2.7 | 31/37, 5/24, 32 |
| 2. A + oscillation cut (6 C p-p, 3 crossings) | 191 | 174/266, 51/81, 237 | 22.7 | 64/66, 1.1/7, 14 |
| 3. A + rate clamp (duty clamp on the 5 s rate) | 152 | 133/178, 51/81, 54 | 2.7 | same as 1. |
| kick start (0.2 duty until +6 C, start Kp 0.002, cap 0.0195), tangent | 49.8 | 46/115, 50/137, 235 | 1.9 | 25/28, 22/25, 29 |
| kick start + running k' | 117 | 35/126, 108/227, 327 | 1.5 | 28/32, 12/25, 31 |
| fixed low start 0.002, no kick, running k' | 14 of 14 fail | stalls on the ramp lock 4-7 h | 20 of 20 fail | 31/37, 1.5/8.8, 25 (4.0 h lock, 11.7 h total) |
| ORACLE (best fixed Kp per kiln) | 9.1 | 37/84, 23/50, 16 | 0.3 | 25/25, 17/18, 14 |

What the numbers say (one algorithm, same constants, every size):
- **Decided (coordinator, round 4): `SFE_BOOT_ADAPT_DEC` = REC + Ti scaling + cold-start duty cap 0.17.** Same start
  gains for every zone of every kiln (Kp_d = 1/(0.04 span), wide range), one k' tangent measured in the warm-up (origin
  ratio of the 5 min reading rate to the 5 min mean relay duty while the reading is within 100 C of ambient,
  re-estimated every 5 min until 100 C above ambient; an estimate is not used when the blocks are saturated or
  ramp-locked, so Kp may go up as well as down by at most 1.5x per step and never above Kp_d), Kp = min(Kp_d, 1/(k' x
  450 s)), bumpless re-seed, Ti = 3600 s x min(1, 0.15/k') floored at 600 s (Ki stays near its start value on the fast
  kilns), duty <= 0.17 until the first k' exists, 0.3 x r/k' removed from the integral at ramp to hold. Small mean cost
  24.3 (REC) -> 21.0 (+Ti) -> 13.9 (+cold cap; ORACLE 9.1), big 0.2 (ORACLE 0.3); small worst raw overshoot 81 -> 60
  C, smoothed 51 -> 37 C; no S8 trip. The decided A (T 300 s, full unwind) is the same algorithm with two constants
  chosen differently; the in-loop k' estimate scatters 0.36-1.6x of the true k' (measured per kiln, not a constant
  bias), so the full r/k' unwind over-subtracts when it lands low (`big_dead_time_x2` p-p 24.7 C) and 0.3 is what the
  smallest ratio (0.36) allows; T 300 s is too aggressive for the fastest kilns.
- **Not adopted (coordinator 2026-12-14): ramp feedforward u_ff += 0.5 x r/k' (`SFE_BOOT_ADAPT_DEC_FF`, measured
  only).** It shortens the gain-limited lag on big kilns but fails more sec-10 bounds (5 big kilns vs 1, small cost
  16.3 vs 13.9), adds a 0.11 duty step at switch-on, and big kilns already keep schedule without it (their remaining
  lag is under the 25 C lock and costs no time; `size_6h_3z_load3x` is power-limited). Revisit in S4 if the firing
  scores show lag costing time.
  Small mean cost 16.3 (vs 13.9), big 0.8 (vs 0.2: `size_6h_3z_load3x` goes to 30 C raw lag). `size_6h_3z`: smoothed
  lag 19.6 -> 14.8 C, gain-limited lag time 167 -> 37 min, overshoot 10.7 -> 2.4 C. Worst gain-limited lag time over
  the BIG kilns 167 -> 97 min; small kilns unchanged (207 vs 208 min, limited by the 25 C lock band, not the gains).
  The S8 window max rises 27.2 -> 27.9 C/min, no trips. The FF turns on at the first k' estimate, a one-tick duty step
  of up to 0.11 by design (every later re-seed is bumpless). The worst-lag-time definition here: minutes with reading
  more than 10 C below the setpoint, duty < 0.98 (`gain_lag_min`) or >= 0.98 (`power_lag_min`), worst zone.
- **Where Kp may not go.** A zone is stable while Kp x k' <= about 0.003 (`small_tau15`, k' 1.14 C/s: stable at Kp
  0.0024, p-p 306 C at 0.0048; big kilns, k' 0.16: best at 0.0195). Raising Kp above the start value for a slow kiln
  hurts (cost 20.4 above), so "start at Kp_d and only lower it" already is the fastest safe rise; the start value is
  the largest gain known safe on the slowest kiln and the tangent lowers it where k' is large. No upward step above
  Kp_d, and any single upward step <= 1.5x per 5 min (`up_step_max`), were the bounds measured safe.
- **Starting low and adjusting up (owner's refinement) works only with a kick.** The relay needs duty >= 1/6 (10 s
  minimum on-time in a 60 s window); at start Kp 0.002 the duty is zero until the integral alone reaches it, so a
  never-tuned big kiln sat at ambient for 9000 s (the first estimate then comes at 4500-9600 s, ramp lock 4 h). A
  0.2-duty kick until the reading has risen 6 C gives the first k' in 130-260 s and the first upward Kp step at the
  same moment (`SFE_AD_KICK`), but the kick tangent is noisier than the warm-up tangent (0.76-2.9 x the true k') and
  costs more (1.9 vs 0.2 on big, 49.8 vs 24.3 on small), so it is not recommended unless the owner wants the low
  start; the fastest kiln forces start gains <= 0.0024 while any kiln that must fire through the relay minimum
  within the 25 C lock band needs >= 0.0068, so no single fixed low start serves every size.
- **Continuous k' re-estimation does not beat the frozen warm-up tangent.** There is no duty excitation during a
  steady ramp or hold, the 5 min regression dilutes towards low k', and Kp climbs back to the cap and rings
  (small mean 58 vs 28). Lag boost (`SFE_AD_LAGBOOST`, bounded to 1.5 x the k' mapping, never before k' is known) acts
  on the kick variants only; a zone at 100% duty that still lags is counted separately (`adapt_power_limited_ticks`:
  `size_6h_3z` 2340 zone-s, `size_6h_3z_load3x` 58 000 zone-s): power-limited, not gain-limited.
- **Oscillation detector: not usable as built.** Block means over a 30 min window false-trigger on the ramp-lock and
  PWM swings and cut Kp to its floor (lag 174 C, ramp lock 20 h). It would need a redesign (e.g. only in a hold, only
  against the fitted duty ripple).
- **Rate limiter: not needed, and a duty clamp cannot change the 1 s rate.** The earlier text judged S8 on the 1 s
  |dT| of the readings, which counts every relay-on pulse of a small kiln (full-power rise at 300 C: 124 C/min
  `small_tau15`, 70 `small_tau30`, 51 `size_20min`) and falls. SaftyFW S8 does not work that way
  (`safety_guards.c`): it averages over a whole 60 s window, counts rises only (a fall resets the streak) and trips on 2
  consecutive windows above `max_rate_c_per_min`. The evaluator now computes exactly that (`s8_window_max_c_per_min`,
  `s8_trips`, per zone, consecutive windows). Measured over the 14 small kilns at the 150 C/h profile: S8-window max
  and trips: d (fixed gains) 117.6 C/min, **340 trips**; A 36.7, 4 trips; REC 36.7, 0; REC + Ti 36.7, 0; **decided default
  27.2, 0**; default + ramp FF 27.9, 0; ORACLE 31.7, 0. Big kilns: 10-17 C/min, 0 trips for every candidate. So S8 trips
  only under a controller limit cycle (d, and A's ring), never for the decided default or the oracle; the Opus review's
  sweep at 150-999 C/h found the same (no trip for REC/oracle). No rate clamp is built (the `SFE_AD_RATE` experiment
  stays for the record: it left the 1 s rate at 82.5 C/min and cost 152 vs 24.3).
- **Bounds not met by anything.** Even the ORACLE has smoothed lag 37 C and raw overshoot 50 C on the fastest kilns
  (PWM sawtooth and a 3.5 h ramp lock); `small_tau15` under A (T 450, 0.3) has lag 47/66 C, p-p 19 C, 11.3 h total.
  No size is refused; the 25 C lock band simply costs time there.

No owner questions are open.

## 11a. Owner decisions 2026-12-14

10. **No commissioned CT.** A zone without a commissioned per-zone CT runs silently with supply factor 1 (nominal), with no
    refusal and no accuracy flag. A kiln with one CT for the whole kiln and several zones has a safety-only CT: every zone
    uses factor 1, a zone factor is never derived from it. The identification functions take the factor as an input.
11. **Checkpoint cap.** The 60 min checkpoint hold cap (decision 7) stays. An unconverged checkpoint prediction is flagged and
    can never trigger the stop or the relay skip; the `T_test` hold decides later.

    *Note 2026-12-14 (coordinator, not owner text):* with "find it while climbing" (section 11) the checkpoint stop is decided on
    the MEASURED hold, not a prediction. The rule of this item is kept and applies to it: a measured hold that had not converged
    (cap reached, `u_inf` an extrapolation) is flagged and never stops the run. Only a converged hold >= 0.85, a NaN measurement,
    or a run estimate over the cap stops at the checkpoint. A kiln whose hold is over 0.85 but unconverged climbs on; the headroom
    detector and the `T_test` hold decide (the stop-short count is `cp_deferred_stop`, by design).

*Note 2026-12-14 (S2c):* the detector named in the note above is now the grey-box detector (b') (section 11, "S2c"); the rule is unchanged: the measured
checkpoint stop applies to converged holds only, and `T_test` is the fired zone's reading.

12. **Drop Phase B (decision 4 closed).** Owner 2026-12-14: drop Phase B (FULL / coupling-matrix mode) from all-zones
    autotune. Autotune measures each zone's own response only (M1). S2b is recorded as measured, not adopted.
    Reason: S2b missed every 7.2 gate on all 39 presets (big-cell error median 48 / worst 115 gate units with CT,
    204 / 381 without; the uncoupled control fitted off/diagonal 1.5 / 7.2, truth 0); research found the limit is a
    common multiplicative duty error no design removes (best reachable about 25% per cell with a CT, 75% without);
    the real S3 evaluator with the exact matrix never beat M1 beyond seed spread (worse by 4.6 C on
    `top_loss_x1p5`); any design adds 9-12 h to M1's 12-15.5 h, over the 16 h cap (decision 3). Section "S2b result
    (not adopted)". S4 keeps one ORACLE-B arm to close decision 4's gate. E5: the all-zones Accept clears the tuned
    set's coupling cells and diagonal (stale matrices would override the new K in the hold feedforward).

No other owner questions are open.

## S2b result (not adopted)

Owner 2026-12-14 dropped Phase B (decision 12). S2b built a joint fit on an open-loop staircase (bumps `D_k = R/K_k`,
R 15 C, segment min(2 tau, 3 h), per-row fit with a drift term and one lag). Code not landed. Results (gate units, 7.2):

| Result | Value |
|---|---|
| Big-cell error, all 39 presets, median / worst | 48 / 115 with CT; 204 / 381 without (every 7.2 gate missed) |
| Uncoupled negative control, off/diagonal fitted (truth 0) | 1.5 with CT; 7.2 without |

Research designs (8 presets, 5 seeds; median / worst gate units, CT | no CT; time on the 3 h kiln):

| Design | CT | no CT | Time |
|---|---|---|---|
| OL staircase + drift, R15 | 22.5 / 72 | 92 / 279 | 9.3 h |
| OL rotating, R45 | 7.0 / 18 | 26 / 60 | 12.3 h |
| Closed-loop rotating (PI holds all zones, one zone setpoint +R per segment), R15 | 30 / 979 | 37 / 481 | |
| Closed-loop rotating, R45 | 4.3 / 19 | 17 / 81 | |
| Closed-loop rotating, R90 | 1.6 / 14 | 4.9 / 28 | 12.3 h |
| Closed-loop rotating, exact power (clean) | 0.45 / 1.9 | | |
| Open-loop steps to steady state | | | 27-45 h (infeasible) |

Findings:
- The drift term is collinear with a monotone staircase: exact-duty 90 min / 3 h / 6 h kilns give 7.7 / 8.9 / 10.0 gate units with it, 2.0 / 2.9 / 4.3 without.
- The real limit is a common multiplicative error in the duty regressor (CT ADC-reference drift about 0.6 %/sqrt(h), or the +-2% supply walk with no CT). Best reachable: about 25% per cell with a CT (R 90), about 75% without.
- Consumer check (real S3 evaluator and `zone_feedforward`, 7 presets, 3 seeds): with the plan's secant row scaling and one shared setpoint the coupled hold solve reduces to M1's effective-K diagonal. Even the exact matrix never beat M1 beyond seed spread (hold spread M1 vs exact, C: medium 0.53/0.75, strong 0.37/0.55, vstrong 0.47/0.48, uneven_power70 1.27/1.35, top_loss_x1p5 1.51/6.11, dead_time_x2 2.19/2.49, underpowered_top 1.39/1.39); cell errors up to +-50% were indistinguishable from exact. The 15% gate was not derived from need.
- Time: any Phase B design adds 9-12 h to M1's 12-15.5 h on a big kiln, over the 16 h cap (decision 3).

## S2a round 3 (coordinator decisions and measurements, 2026-12-14)

*Round 4 supersedes the margin rule, decision 8, the lowered T_test and the ramp-2 stop below (find it while climbing).*

Coordinator decisions (recorded in section 10): stop at the checkpoint only if the prediction converged and
pred >= 0.95 x (1 + m), m = 0.15 with a per-zone CT, 0.30 without; the relay skip is decided at T_test from the measured
hold (d_max < 0.1), the checkpoint prediction only feeds the run-time estimate; decision 8 lowers T_test to the highest T
with pred x (1 + m_u) <= 0.85 (m_u 0.12 / 0.27); the sign refusal stands; accumulators stay double (float-quantised T/U
arrays pass the gates, so E3 may store the arrays as float); small-kiln k' misses stay listed and are bounded (each MISS
entry carries an upper bound of 1.2 x the measured worst). S4/E must guard tau = K/k'_cp feeding checkpoint gains: on
small kilns k'_cp reads up to 2.8x off.

Harness changes: ramp 1 and ramp 2 back off duty (scale x 0.85 per 30 samples while mean duty > 0.85); ramp 2 additionally
caps the rate at 0.8 x k'_ramp x (0.9 - u_hold(T)) from the running curve. The CT model latches I_ref at the START of the
checkpoint hold (not cold), models element R(T) as Kanthal A1 rising linearly 5% to 1300 C (assumption: datasheet 1.03-1.05),
a random-walk unregulated ADC reference drift (0.3% per sqrt hour, clamped 1%, SaftyFW CURRENT_SENSE.md sec 0 assumption)
and keeps the real LSB (24 mA) and noise (3.8 mA). Known misses of the new model (accepted, bounded by the tests): K_i from the
CT-delivered duty under a 5% walk misses 5% on 2 of 5 seeds (worst 0.092, was inside on all); CT factor tracking is 4.9%
worst (was 3.2%). The tests bound these at 0.11 and 6%.

Measured (as built: checkpoint-tau floor, no ramp oracle; the missed-stop counts below stand as known limits):
- The measured-cap ramp does not remove saturation for kilns whose hold is >= 0.9: hold_0p94 gives no curve on 5 of 5 seeds,
  hold_1p10 (3 h) 4 of 5, hold_1p10_6h 1 of 5 with 4 of 5 saturated. A constant true-cap ramp (oracle, measurement only,
  `KILN_SIM_ORACLE_RAMP`) does give curves (hold_0p94 5 of 5, u_hold prediction about 2% off) but is not realisable.
  Margin-rule counts over the full sweep (CT case): false stops 0, false skips 0, decision-8 violations 0, missed stops 19 seed-runs over both supply
  cases (hold_1p10 and hold_1p10_6h, 4-5 of 5 seeds each: no curve means no stop; the T_test hold still stops the run;
  hold_1p10 lowered T_test found on 0 of 1 stops).
- Window floor (a), CT case, K error mean / worst and dwell, size_6h_3z: checkpoint-tau default 1.1% / 3.5%, 96 min; climb
  `K_secant/k_cold` 2.0% / 3.9%, 116 min; ramp `K_secant/k'_ramp` 0.2% (one soaked run of five), 110 min. size_6h_2z:
  3.9% / 5.6% 94 min; 3.5% / 6.0% 114 min; 3.4% (1 of 5 soaked). big_load_3x: 3.2% / 4.9% 94 min; same; 2.8% (4 of 5 soaked).
  big_rad60: 4.5% / 6.3% 90 min; 4.5% / 6.5% 112 min; none soaked in 5 of 5 (not soaked, +108 min median). The ramp floor
  leaves 6 h, rad60 and load_3x kilns not soaked inside the cap; climb floor soaks all and costs about +20 min. Recommendation:
  climb floor was the sim recommendation; not adopted, the checkpoint-tau floor is built.
- Refused two-point refit (size_6h_3z_load3x, size_6h_3z and big_load_3x, 1-4 of 5 seeds): now a MISS (Tu_c/L_i/Ku 9.99/9.0), never
  NOMEAS. Fallback options measured but not chosen: raw relay Tu/Ku with the measured correction bound (Tu_raw 0.10-0.14 off,
  Ku_raw 0.12-0.18 off), or a single-point secant-K FOPDT (Tu_sp 0.4-0.7%, Ku_sp 4.5-7.3% off on size_20min_1z; see the
  `Tu_sp`/`Ku_sp` columns of `KILN_SIM_TABLE`). Recommendation: single-point FOPDT.
- Known-miss table sizes: 138 entries (CT), 121 (no CT), each with a 1.2 x worst bound.

## S2a round 4 (2026-12-14): find it while climbing, harness fixes

*(2026-12-14, S2c: the default detector below, (i), is replaced by the grey-box detector (b'); the tables in this section are the (i) / (ii) / (iii) comparison and stay as the record.)*

**Owner decision implemented** (section 11, replaces decision 8). `aaz_checkpoint_plan(u_meas, nz, run_est, run_cap, converged)`
stops at the checkpoint only on a MEASURED hold >= 0.85 (`AAZ_HEADROOM_DUTY`) in some zone or a run estimate over the cap; NaN
stops; an unconverged hold is flagged. Removed: `AAZ_STOP_MARGIN_*`, `AAZ_LOWER_*`, `aaz_lowered_t_test`, per-zone has-pred, the
stop and decision-8 tests. New: `aaz_headroom_gone(cfg, temp, u_deliv, u_cmd, n, dt, kprime, rate_cmd, &metric)` with three
selectable candidates (`KILN_SIM_DETECT=i|ii|iii`; window 10 min, evaluated each tick once two windows of the climb exist). The harness
re-derives the truth (hold duties, K_i, w_i, linearisation, Ku/Tu) at the temperature the climb ended on, and scores the chosen
`T_test` against `T*`, the true highest T in [T_cp, nominal] where every zone's COMMANDED hold is <= 0.85.

**Candidates.** (i) HOLD_EST: `u_hold_est = mean(u_delivered) - r / k'_ramp` over the window (r = LS slope), gone at >= 0.85;
`k'_ramp` is measured per zone on the last window of ramp 1 against the measured checkpoint hold (`aaz_kprime`, no curve needed,
saturated ramps allowed; the cold-start tangent k' is 1.5-3x the hot one and is NOT usable: it first made `big_underpowered_top`
fire at 890 C with a true hold of 0.6). (ii) SAT_DUTY: mean commanded duty over the window >= 0.95. (iii) RATE_SHORT: mean commanded
duty >= 0.95 AND measured rate < 0.7 x the commanded ramp rate. (i) without a k' degrades to (ii). Sweep: 25 size points, 14 big
presets and 9 chosen-hold presets (hold 0.70/0.80/0.86/0.90/0.94/1.10/1.20/1.50 at the nominal T_test, 1.10 on a 6 h kiln), 5 seeds,
both CT cases. Tolerance for "found": +-20 C of T*. Counts are seed-runs.

| Candidate (CT model / no CT) | false triggers on kilns that reach nominal (40 kilns, 200 runs; early by > 20 C) | hold-limited kilns (7 / 8 kilns): mean T_test - T* [min..max] | early (> 20 C short) | late (> 20 C over) | max true hold at chosen T | climb after the checkpoint, limited kilns |
|---|---|---|---|---|---|---|
| **(i) hold estimate** | 0 / 0 | -10.6 [-110..+37] / -16.8 [-93..+16] C | 11 / 16 | 4 / 0 | 0.90 / 0.97 (hold_1p50 only, stopped at T_cp) | 266 / 214 min |
| (ii) saturated duty | 10 / 10 (big_underpowered_top, big_uneven_power70: 226-230 C short, true hold 0.57-0.58) | -49.4 [-214..+9] / -39.6 [-215..+9] C | 23 / 25 | 0 / 0 | 0.86 / 0.97 | 196 / 179 min |
| (iii) rate short at saturation | 0 / 0 | +7.6 [-110..+50] / +9.4 [-92..+48] C | 5 / 5 | 15 / 15 | 0.92 / 0.97 | 295 / 261 min |

(The 0.97 is hold_1p50 under no CT: its checkpoint hold of 0.97 was read under 0.85 on one seed, so the climb ran 20 min and stopped:
one missed checkpoint stop; with the CT model all five stop at the checkpoint.) Without the hold-curve cap on the climb
(`KILN_SIM_NOCAP`) the picture is the same for (i) and (iii) and worse for (ii) (-73 C mean). Per chosen-hold preset, T_test - T* mean
[min..max] C and the true hold at the chosen T (CT model; the no-CT numbers are within 20 C of these, see `KILN_SIM_TABLE`):

| Preset | T* | (i) | (ii) | (iii) |
|---|---|---|---|---|
| hold_0p70, hold_0p80 | 1105 | 0 (no fire), hold 0.70 / 0.80 | same | same |
| hold_0p86 | 1097 | 0 [-30..+8], 0.85 | -23 [-38..-11], 0.82 | +8, 0.86 |
| hold_0p90 | 1068 | +2 [-41..+37], 0.85 | -20 [-42..+4], 0.82 | +34 [+26..+37], 0.90 |
| hold_0p94 | 1041 | +1 [-29..+21], 0.85 | -53 [-174..-12], 0.78 | +38 [+15..+50], 0.90 |
| hold_1p10 | 943 | -3 [-28..+12], 0.85 | -49 [-85..-19], 0.79 | +24 [+6..+39], 0.88 |
| hold_1p20 | 891 | -13 [-30..+6], 0.83 | -45 [-49..-43], 0.79 | +26 [+6..+46], 0.89 |
| hold_1p50 | 834 | stop at the checkpoint (true hold 0.97) | same | same |
| hold_1p10_6h | 943 | -70 [-110..0], 0.79 | -103, 0.72 | -85 [-110..-41], 0.76 |

**Saturating zone to a hold.** At the call the setpoint is set to the mean reading and the PI holds it; the duty falls from 0.97-1.0
to the hold (0.85 under (i)). Every seed that left the checkpoint reached the band and soaked, on every preset and candidate (no
T_test stop, none unholdable). The 6 h kiln with hold 1.10 (cp hold unconverged on 5 of 5, ramp 1 saturated) is the one failure of
(i): 4 of 5 seeds stop 40-110 C short (hold 0.72-0.79) and 2 false checkpoint stops (an extrapolated u_inf over 0.85). It stays in the
known-miss tables.

**Recommendation: (i) hold estimate**, window 10 min, threshold 0.85, k' from the last window of ramp 1 against the measured
checkpoint hold. It is the only candidate that is both unbiased (-11 C mean, hold at T_test 0.85) and free of false triggers; (iii)
has no false triggers either but sits 25-50 C late (hold 0.90-0.92, at the edge of the relay skip) and (ii) false-triggers on the two
rate-limited big presets. Cost of (i): needs a measured k' per zone (when ramp 1 gave none, e.g. r <= 0, it degrades to (ii)'s
saturation test: 1 run on this sweep, no CT hold_0p94). **Default in the harness and the function selection: (i) (decided by the coordinator
2026-12-14, section 10).** Open: a zero-fire kiln (hold <= 0.85 at the nominal T_test) climbs to the nominal and pays the full climb; the
climb after the checkpoint costs 177 min on the 40 kilns that reach nominal.

**Fixes (B).**
1. K_i reference: the CT normalises to the supply of the checkpoint latch (mean 0.91-1.06 of nominal after the walk), so the
   dwell K is compared against `K x latch supply`. Under a 5% walk K_i from CT-delivered duty is inside 5% on all 5 seeds (worst 2.8%,
   was 9.2% against the nominal K); commanded duty still misses on 3 of 5. The sweeps use the same reference.
2. R(T) is in the plant: delivered power = V^2/R(T), the truth hold duties are commanded duties (plant duty x Ct), Ku per commanded
   duty is scaled by Ct, the chosen-hold presets are defined in commanded duty. CT factor tracking against the true delivered-power
   ratio to the latch: worst 3.87% under a 5% walk (R(T), ADC drift, 3 min filter, gain error); bound 4.7% = 1.2 x worst, replaces the 6%.
   Side effect: with no CT the K_i bias from R(T) (about -4% at T_test) is in the `k_miss_noct` numbers.
3. Sentinels removed: refused seeds no longer add 9.99 / 9.0 entries. Refusals are a gated count per preset (`refit_refused`,
   `fit_failed`), measured seeds are gated normally; presets that refused every seed carry NOMEAS entries only for u_hold_pred.
4. Window floor stays the checkpoint-hold tau (section 10): floor windows are 7-22 min against 180-360 min for the slowest tau,
   so the 90 min dwell minimum does the work and is never shortened.
5. Refused-refit fallback is the single-point secant-K FOPDT, flagged. On refused runs (CT model: size_6h_3z 3 of 5, size_6h_2z 3 of 5,
   size_6h_3z_load3x 5 of 5, big_load_3x 1 of 5, hold_1p10 1, hold_1p20 2, hold_1p10_6h 3; no CT: 2, 2, 5, 1, hold_0p94 2, hold_1p20 3, hold_1p10_6h 5) the
   fallback is Tu 4.4-12.0%, Ku 0-15.3% (raw relay Tu up to 20.4%, Ku up to 20.7%), excluding hold_1p10_6h (Tu up to 45%, Ku up to 123%).
   The plan's earlier size_6h_2z "refused 5 of 5" is 3 of 5 with the new model; size_6h_2z stays on the refused list.
6. Gamma-term hold fit: not adopted (section 10); recorded as a measured option.
7. Stale text fixed: the "CONSTANT rate" comment and the unused `freeze_above_c` (gone), `kp_cp_state` states, run time (30 s), the
   as-built ramp cap and CT model paragraphs of section 7.2.

**Known-miss tables:** `k_miss` 129 entries (CT), `k_miss_noct` 159 (was 138 / 121; round 5: see below). New kinds of entry: `hr_early`, `hr_late`, `hr_over`,
`cp_false_stop`, `cp_missed_stop` (renamed `cp_deferred_stop` in round 5), `refit_refused` (counts). Full default sweep about 30 s.
Note: the T_test-stop path of the harness (`test_stop`: a zone pinned at full command when it cannot reach `T_test`) is not
exercised by any preset now that the climb ends where headroom ends.
Note (round 5, 2026-12-14): the `T_test` stop path IS exercised now: `test_ttest_stop` (detector off, hold 1.05 at the nominal `T_test`)
asserts `test_stop` on 5 of 5 seeds with no checkpoint stop and no dwell. With the 25 C ramp lock a kiln whose hold at `T_test` is 1.08
or more and with the detector off stalls its climb below `T_test` and has no outcome; the detector ends such runs, so it only occurs in
that measurement setting.

## S2a round 5 (2026-12-14): owner-rule fixes, handover presets, count bounds

*(2026-12-14, S2c: the known-miss table counts below are superseded by the S2c regeneration, `k_miss` 149 / `k_miss_noct` 179.)*

1. **Owner decision restored.** An unconverged checkpoint hold never stops (`aaz_checkpoint_plan` stops only on a converged hold >= 0.85, a NaN
   measurement, nz < 1, a NULL array, or an over-cap run estimate). `cp_missed_stop` is renamed `cp_deferred_stop` (by design).
2. **Plan text.** Decision 11 is restored verbatim with a dated note; sections 2 and 7.2 and the header comment say the measured stop applies to
   converged holds only.
3. **Multi-zone handover.** Uneven hold-limited presets `asym_1p10`, `asym_1p30`, `asym_1p10_6h` (zone 0 alone at 1.10 / 1.30, the rest at 0.80);
   the harness ramp has the 25 C lock; `T_test` is the fired zone's reading (was the mean of the zones). Description in section 3.
4. **Counts.** `hr_over` excludes checkpoint stops. Count-type known-miss bounds are measured + 1 (1.2 x of at most 5 seeds could never fail);
   value bounds stay 1.2 x the measured worst.
5. **Code.** NaN `hold_duty` / `sat_duty` / `rate_frac` config fails closed (gone). A NaN k' falls back to (ii). E3 note: window arrays are flat, a
   ring buffer must be unrolled first.
6. **Tables.** Regenerated after the harness changes: `k_miss` 146 entries (CT), `k_miss_noct` 179.

## S2c (2026-12-14): the online two-node grey-box climb detector (b')

**Owner decision** (section 11): (b') replaces (i). Slow kilns climb about 2.5-3 h longer after the checkpoint, fast/medium kilns +5-20 min, no probe holds,
no forward prediction (only the current reading is judged).

**Definition (per zone).** Every 10 min refit on 5 min bins (30 samples) from 30% of the way from `T_amb` to `T_cp` through ramp 1, the checkpoint hold and the
climb so far: `u = a1 (T - Ta) + a2 (T^4 - Ta^4) + a3 r + a4 Y_tau`, `Y = T - lowpass_tau(T)`. `r` is the bin's LS slope, `T^4` in K x 1e-9. Constraints
`a1, a2, a4 >= 0`, `a3 > 0` (active set: drop the most negative of a1, a2, a4 and refit; no fit when a3 <= 0). `tau` from the grid 10 min, 15, 22.5, 30, 45,
60, 90, 120, 180, 240, 360, 480, 720, 1080, 1620 min (10 min .. 27 h), **capped at 0.33 x the record length, about the record / 3** (the record = samples since the autotune start;
without the cap one seed lands +90 C and the hold reads 0.985); the tau with the smallest residual wins. `Y` per bin is the MEAN of the per-sample
`T - lowpass(T)`, never a lowpass of the bin means (that reads +25 C late). `u` is the COMMANDED duty (the CT-delivered duty changes units at the checkpoint latch and was
worse). Fire (per zone, every tick once two climb windows exist): `mean(u, 10 min) - a3 r - a4 mean(Y) >= 0.85` over the last 10 min. The metric is at most the measured
duty while the reading is not falling (r >= 0 and Y >= 0), so a zone below 0.85 cannot fire then; with a FALLING reading the metric can exceed the duty and ends the climb early (the safe side). No fit (no bins yet, no usable fit, a refit that failed: a refit with no valid tau, a singular solve or the a3 plausibility bound CLEARS the zone's model): that zone uses (i) (0 times in 24 936 research refits; 0
of 24 867 refits and 0 of 1 456 456 judgements in the gated sweeps). The old (i) false triggers (5 of 600 no-CT runs over 20 seeds) are gone.

**Code.** `aaz_gb_zone_t` (state kept by the caller, one per zone): per-sample lowpass bank (15 double states), the 10 min window ring (T, commanded duty, 15 Y per
sample, floats), the bin store (float mean T, mean u, LS slope, 15 mean Y per bin, 192 bins), the current fit. `aaz_gb_init` (bad arguments refused), `aaz_gb_tick` (every control sample),
`aaz_gb_refit` (every 10 min), `aaz_gb_metric` (false = no model, the caller falls back to (i); true with a NaN metric = a NaN sample disabled the model, headroom is gone and the climb ends at the last finite reading, ruling c). Float storage, double lowpass states and accumulators. When the 192 bins
are full neighbouring bins merge exactly (mean, mean, LS slope of the merged samples): a 6 h kiln's record at the checkpoint is already about 24 h, so the bins are 5 min up to
16 h, 10 min to 32 h, 20 min after (the research used 5 min bins without a limit; see open choices). The harness (`test_autotune_allzones_ident.c`) feeds the trace through
`aaz_gb_tick` per sample and refits every 60 samples; `KILN_SIM_DETECT=i|ii|iii` selects the old detectors, `KILN_SIM_SEED0/SEED1` the seed range (research: 20 seeds), `KILN_SIM_KRS=1` prints one
`KRS` line per run for the research summary script.

**E3 notes (contract, also in the module header).** (1) `aaz_gb_tick`, `aaz_gb_refit` and `aaz_gb_metric` of one zone must run in the same task, or under one lock, or on a snapshot: the merge rewrites the bins in place.
(2) `sizeof(aaz_gb_zone_t)` is 18 440 B (the S2a test prints it): three zones (`AAZ_MAX_ZONES` = 3) 55.3 kB, `EXT_RAM_BSS_ATTR` storage like `s_at` (or one PSRAM heap allocation), never static DRAM, never on a stack (not on the 2960 B
`autotune_engine` stack). (3) `aaz_gb_tick` costs about 15 lowpass updates per zone per sample and may run in the control tick. (4) `aaz_gb_refit` runs every 10 min on a worker OUTSIDE `s_at.lock`; its frame is about 0.8 kB, about 1.2 kB at peak with the `gb_solve` callee (size the stack bump to 1.2 kB) (15 x 5 double column sums
+ the base block), so the task that runs it needs a stack bump. (5) Refit cost, counted from the code (not measured on the target): the tau-independent 3 x 3 Gram block, h and y.y are built once per bin, per tau only the Y column is added (5 sums)
and the SSE comes from the Gram matrix with no second pass: about 40 kflop per zone (the earlier per-tau 4 x 4 Gram plus second pass: about 264 kflop; the first header text said 70 k). The ESP32-S3 has no double FPU (a double operation is a libgcc call, about 60-100
cycles): about 13 ms per zone, about 40 ms for three zones, every 10 min. (6) A NaN sample ends the model; `aaz_gb_metric` then returns true with a NaN metric: E3 must abort the autotune on a persistent sensor NaN and must never use a NaN reading as
`T_test` (it is the last finite reading of the fired zone). Feed EVERY control sample from the autotune start (the lowpass bank must be warm and the tau cap counts the record). (7) a3 plausibility: see "Measured a3" below.

**Measured a3 (L7, 20 seeds, every preset, both supply cases).** The product `a3 x k'_cold` (a3 = inverse climb gain in duty per C/s, `k'_cold` the cold-start tangent gain of the zone, C/s per duty): means 1.5-2.2 on the fast/medium kilns (the cold k' is 1.5-3x the hot
one), 0.2-1.1 on the small kilns, per-preset maximum 0.4-3.8 on all but the 6 h hold-limited kilns (4.7-5.4), overall maximum **5.41** (CT, hold_1p10_6h; no CT 5.11, hold_1p10_6h too; asym_1p10_6h 4.94). `a4` (duty per C of Y) maximum 0.062 (the 6 h kilns), up to 0.03 elsewhere. The bound
`AAZ_GB_A3_MAX_X_KCOLD` = **12** (2 x the maximum, rounded up): a refit whose best fit exceeds it counts as failed (the zone goes to (i)). The 20-seed summary is unchanged by it (no refit in the sweeps reaches it). `KILN_SIM_GBFIT=1` logs a3, a4, tau at every refit.

**Numbers (20 seeds, CT model / no CT; categories as in the research summary).** Research (cand.inc) vs the production functions in the harness:

| | research (b') | production (b') |
|---|---|---|
| false triggers, 40 nominal kilns x 20 seeds | 0 / 0 | 0 / 0 |
| fast/medium hold-limited (160 runs): MAE, mean | 15.7, -2.0 / 15.6, -2.1 | 16.0, -2.0 / 15.7, -2.2 |
| 6 h hold-limited (40 runs): MAE, mean, worst | 13.5, -2.7, -34 / 12.4, -1.2, -48 | 13.9, -2.1, -34 / 13.3, -3.4, -48 |
| max true hold at the chosen `T_test` | 0.902 / 0.903 | 0.902 / 0.904 |
| (i) for comparison: fast/medium MAE, 6 h MAE | 16.3, 69.2 / 22.1, 59.2 | |

(The small differences: float storage, bins aligned from the first bin start instead of the record end, merged bins on the long records.) Gated at 5 seeds (both supply cases):
false triggers 0, MAE (fast/medium 11.7 / 10.8, 6 h 12.3 / 13.0) and mean within 1.2 x measured, early/late counts measured + 1, hold at the chosen `T_test` <= 0.91, no fallback and no failed refit in the sweeps; plus a
test that forces every zone to have no fit and requires the (i) fallback to end the climb on every seed (hold 1.10, within 40 C).
Known-miss tables regenerated (value bounds 1.2 x the measured worst, counts measured + 1): `k_miss` 149 entries (was 146), `k_miss_noct` 179 (was 179).

**Risks (real kiln versus the fit window).** The fit sees the whole record from 30% of the way to `T_cp`; anything that makes the early part of the record unlike the late part biases the
metric: water loss (drying) and burnout in the ware at low temperature (extra power that is not a hold loss), the 573 C quartz inversion (heat absorption), open vents or a door (a loss that changes mid-run),
element ageing (R(T) moves the delivered power for a given commanded duty; the harness has R(T) in the plant), and a supply sag (the commanded duty then buys less power: the metric reads higher and the climb ends earlier, the SAFE side). The
tau cap and the sign constraints are the guards; a fit that cannot satisfy them gives no model and the (i) fallback carries the zone. None of these are in the sim plant except R(T) and supply walk.

**Risks addition.** The autotune must be run on an EMPTY kiln: organic burnout and water in the ware at low temperature are extra power that is not a hold loss; they inflate the fit toward over-climb. (The user-facing wording belongs to the E steps, not now.)

**Coordinator rulings (2026-12-14, on the Opus review of S2c).**
(a) **Keep the 192-bin merge** (not 512 fixed bins). At 20 seeds 512 bins = 4096 bins, the merge costs only the 6 h kilns (MAE 13.9 / 13.3 against 13.2 / 12.7 without it), errs early, saves 69 kB (512 bins would be +23 kB per zone, +69 kB for three zones: 125 kB against 55 kB), and
512 bins would need the merge past 42.7 h anyway.
(b) **0.33 kept** for the tau cap fraction: identical to 1/3 on all 2040 runs (the owner text says about the record / 3).
(c) **NaN sample: headroom gone.** `aaz_gb_metric` returns true with a NaN metric, the climb ends at the last finite reading and the zone is NOT handed to (i). The harness never reports a NaN `T_test`.
(d) **The research constants are named header defines in seconds** (tau grid, bin, window, start fraction, tau cap fraction, a3 bound), derived from the 10 s sample, used by code and harness; recorded as a dated exception in the section 1.3 table.
Also: `u` is the commanded duty, so a CT-less and a CT kiln run the same metric; the CT only matters to the rest of the identification.

**H1 (coordinator ruling 2026-12-14: keep the 0.85 fire threshold and accept the small tail effect below; relay identification quality on hold-limited kilns is scored by S4): the fire threshold and the identification on hold-limited kilns.** (b') ends the climb where the measured hold reads 0.85, so on a hold-limited kiln `T_test` sits where the true hold is 0.85-0.90 (max 0.90), and the
relay is skipped when the hold exceeds 0.90 (`d_max` < 0.1; 26 skips in 360 runs of nine hold-limited presets with (b'), 27 with (i)). The `k_miss` / `k_miss_noct` growth on the hold-limited presets in the S2c regeneration (Ku_vs_exact, Tu_c, k'_cp, ...) reflects this trade (ruled above); the bounds are 1.2 x the measured worst at 5 seeds (counts measured + 1) and were not loosened further. Measured at 20 seeds (CT / no CT), fire threshold varied through `KILN_SIM_HR_THR`:
(b') 0.85: fast/medium hold-limited MAE 16.0 / 15.7, mean -2.0 / -2.2, early 32 / 31, false triggers 0 / 0, max hold at `T_test` 0.902 / 0.904; 0.80: MAE 35.3 / 35.6, mean -35 (all early: 118 / 123 of 160), 46 / 45 false triggers of 800, max hold 0.853;
0.75: MAE 68.3 / 68.2, 118 / 118 false triggers, max hold 0.853 (these 0.80 / 0.75 rows are scored against a truth defined at hold 0.85, so their MAE and false-trigger counts are circular and do not bear on the identification question). A threshold under 0.85 only stops the climb short of the 0.85 the truth is defined by (the early count is the whole shift); (i) 0.85: MAE 16.3 / 22.1 (6 h kilns 69.2 / 59.2). The median Ku error
over the hold-limited relay runs does NOT rise with the hold at `T_test` (0.083 below 0.80, 0.065 at 0.80-0.85, 0.036 at 0.85-0.88, 0.034 at 0.88-0.92), the median relay amplitude is `AAZ_RELAY_MIN_D` = 0.1 in every preset (never limited by the headroom except the skip), and the per-preset
median Ku error of (b') and (i) mostly agree within 0.02 (exceptions: no CT hold_1p10 0.112 against 0.079, no CT hold_1p20 0.111 against 0.090, CT hold_1p10_6h 0.099 against 0.079, no CT hold_1p10_6h 0.16 against 0.14). Over all hold-limited relay runs at 20 seeds (review re-run): (b') 343 runs median 0.051, p75 0.099, p90 0.212, 84 over the 10 % gate, 38 over 20 %; (i) 350 runs median 0.050, p75 0.095, p90 0.162, 83 over 10 %, 29 over 20 %: the gate-failure count is unchanged and the upper tail is heavier with (b'), on the hold 1.10 / 1.20 presets only (no CT hold_1p10 p90 0.39 against 0.15). The worst-of-20 values (gate 10%) are single-seed relay outliers that move between variants (no CT hold_0p86 3.50 (b') against 0.35 (i), hold_1p10_6h 1.09 against 1.14), so the
review's worst-case rise on hold-limited kilns is not reproduced as a systematic effect. An asymmetric relay (hi amplitude = the headroom, lo amplitude larger) would raise the fundamental amplitude but breaks the symmetric describing-function fit; estimate only, not built.
Negtest record for the no-model fallback gate (`near == N_SEEDS`): the product mutation `gone = false` in the no-fit branch gives 0 of 5 fired and fails the fallback test; the `a3 > 0` check is covered by two unit checks (a record that needs a3 < 0 gives no fit, and no metric), not by the seed-19 gate.

## S4 result (2026-12-14, after the fix round)

Harness `test/sim_autotune_ab.c` (host test 112), `check_sim_autotune_ab.ps1` (5 scenarios incl. the uncoupled twin, baseline in `test/baselines/`), audit `docs/audits/autotune_all_zones_sim_2026-12-14.md` (full per-preset table, bring-up table, negtest list). Real `thermal_guard.c`, matched Ku (`aaz_fopdt_at_w` + `aaz_ultimate_point`), `SFE_CP_END_OF_HOLD`, ramp lock 25 C, no CT (owner decision 10).

**Coordinator rulings 2026-12-14 (S4 fix round), implemented:** (1) gate metrics: smoothed (300 s EMA) whole-hold peak overshoot per zone, zone-mean spread over the second half of the final hold, per-zone reach (old metrics kept as info). (2) ORACLE+1%K reference arm, allowance covers it, control-win check against exact ORACLE; own-loop vs common-mode oracle agreement reported, not gated (different tunings: 7.02 vs 5.25 C over). (3) per-zone `pid_range_c = max(25, 2 k' (1 - u_hold(peak)) (L + window/2))` in both arms, never a blanket 50; NA is FAIL. (4) checkpoint K mix-up fixed (same secant K for the gain and tau); no tau guard; stage-2 seeds counted (6 of 130). (5) FF dead time = matched L + 60 s (ORACLE: transport + 60 s), TL rule kept, window delay 0 s on T_test gains. (6) guard rule: Fisher exact p < 0.05 on 20 seeds, healthy-ORACLE canary on all control seeds. (7) gate on no-CT, CT alongside. (8) TAU ablation fixed, doctored-CSV negtest, check script takes a light build-gate slot.

**Verdict (exit 1):** 5 seeds 25 pass / 1 fail; 20 seeds 24 pass / 2 fail; CT supply 26 / 0 (5 seeds); SIMC rule 23 / 3 (TL is better in absolute terms). ORACLE-B never beats M1 beyond seed spread (decision 4 gate not met, no full coupling mode). Remaining 20-seed failures: big_uneven_power70 (guard trips 11 vs 4 seeds, Fisher p = 0.048, metrics pass; left as is, **pending the separate investigation whether thermal_guard guard 2 trips at hold entry are a sim-plant artefact**) and small_tau15_b20 (ramp RMS 28.42 vs 28.39, stage-2 seeds). 5 seeds: small_tau15_b20 only.

**Coordinator rulings 2026-12-14 (round 2):** (1) reach is judged like the guard trips: two-sided Fisher exact test of M1 vs ORACLE seed counts, fail only at p < 0.05 (ORACLE misses seeds on small kilns too); (2) bring-up is BOOT-only: no checkpoint gain switch and no checkpoint FF update (the FF update rings 120-364 C p-p on small kilns); CP variants stay as opt-in info runs (`KILN_SIM_AB_CPRUNS=1`); (3) Fisher threshold stays p < 0.05.

**Conclusions:** SIMC: TL better in absolute terms. Window delay: 0 s. Tau guard: none (the K mix-up caused the ringing). size_6h_3z: ramp dephasing plus the same-tick reach rule, not M1 (passes). hold_0p86: metric artefact (passes). Bring-up (3 seeds, final-hold p-p median / worst): BOOT-only 7.2 / 14.2, CP-M1 gain switch 8.5 / 46.4, CP-FF-only 5.1 / 363.8, CP-ORACLE 7.6 / 14.4: bootstrap-only is best.

**Firmware implications for the E-packages:** per-zone `pid_range_c` from the identified model (formula above); FF dead time = identified L + one heater window; **E3: no gain or FF change at the checkpoint; gains and FF are set once at the T_test hand-over (bootstrap until then)**; stage-2 (no relay) must still get a gain rule (S4 uses SIMC on the secant K).

**Open:** NA-as-FAIL kept; optional load-sensitivity row not built. The guard-2 investigation is answered by the fidelity round below.

**S4 fidelity round (2026-12-14, `docs/audits/autotune_all_zones_sim_2026-12-14.md` "Fidelity round").** The evaluator runs the real ramp_assist (stretch, arrival-gated hold; dwell credit not modelled), the unconditional dwell lock, the lock-keyed guard-4 band and the executor's guard inputs; `sensor_dist_stages` adds an N-pole sensor lag option (default 0 = the notes' pure delay). **The gate runs RA=0** (`KILN_SIM_AB_RA`, default 0): with RA=1 at 300 C/h guard 4 fires in every arm (339 / 311 / 332 / 331 / 441 seeds of 520) and the Fisher guard test cannot fail. A scenario whose ORACLE trips a guard on > 50 % of seeds is INVALID; the canary pins the known gap (RA=1, 300 C/h: guard 4 on every seed). Gate counts (ORACLE / +1%K / M1 / ORACLE-B / BOOT, seeds of 520): 33 / 33 / 35 / 33 / 431 (before the round 111 / 112 / 92 / 95 / 431; the drop is dev's guard-2 rewrite). Verdicts: big_uneven_power70 guard 2 = artefact of the unfollowable 300 C/h test profile (0 trips in all arms at 100 C/h; at 300 C/h M1 11 vs ORACLE 4 before the rewrite); hold_1p10_6h guard 1 = real with assist off (kiln climbs 0.48-0.50 C/min at 820 C), not removed by the C7 relief with assist on (relief needs >= 900 C); size_6h_3z = model-dependent, unresolved (rests on the unvalidated sensor model). **Real finding for the owner:** with ramp_assist on a kiln that cannot follow its ramp trips DRIFT (stretch rate overestimated from lagging-ticks-only `lag_held_s`, not clamped to the commanded rate): clamp the stretch and count gap time, or widen guard 4 while stretched (separate firmware package). Open: whether the guard comparison should run at a followable second-ramp rate.

**E3w (follow-up to the E3u review; sim_autotune_e3q.c, autotune_az_result_ok.h, one test hook).** **MED-1 (the relay-off pass carried flags production never produces):** production's `az_relay_begin` sets `RELAY_SKIPPED` before any skip return, and RELAY_SKIPPED / RELAY_TIME / RELAY_WINDOW are in `AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS`, so Accept refused EVERY relay-off run when this was written (since package atrelay a relay-off run whose only blockers are RELAY_SKIPPED or RELAY_TIME, with the dwell done and the plant soaked, is saveable on request, and the sim classifies each stress run by the production predicates); the old pass (0x00708 instead of 0x10708) pooled them. Now: the relay-off pass ORs `RELAY_SKIPPED` into the run flags, is labelled a report-only STRESS test of the no-relay gain rule (metrics `@norelay`, printed as "STRESS REPORT", never gated; the old `@norelay` k_shift entries are removed, which relaxes nothing production can store), and a check pins that all its firings are refused. The population Accept CAN store with tangent gains: a relay that ran to RELAY_DONE whose fit failed (`NO_RELAY_FIT`, QUICK, run flags without any blocking bit). An operator Stop in the relay is NOT one: the engine ends ABORTED and `autotune_engine_accept_allzones` needs DONE (a stopped run's QUICK result is only displayed). New gated pass "fit-failed" (metrics `@fitfail`): relay on, the relay fit forced to fail by the host hook `AZ_RES_RELAY_FIT_FAIL()` (default `false` in autotune_engine_allzones_relay.c, defined by sim_autotune_m1.c; production never defines it), same over / under / reach / Fisher gates; vacuity check (storable NO_RELAY_FIT results exist). k_shift `@fitfail` over_excess (measured x 1.2, same numbers as the old `@norelay` except size_3h_3z_b20 2.0180 vs 1.9808, one more run is storable): size_20min_1z 1.3441, small_tau30_b50 0.9598, small_tau30_pwr0p7 1.2061, small_tau60_pwr0p7 1.2204, size_90min_3z 1.4177, size_3h_3z_b20 2.0180; small_tau60_pwr1p5 has no fit-failed entry (its K exceeds the store bound, below). **LOW-5:** `autotune_az_bounds_inl` / `autotune_az_stored_l_inl` / `autotune_az_result_storable_inl` now live in `autotune_az_result_ok.h`; Accept's pass 1 and the sim both call them. Effect on the MAIN pass: small_tau30_pwr1p5 and small_tau60_pwr1p5 (K 2700-2900 > `ZONE_AUTOTUNE_K_DC_MAX`) were gated before although Accept refuses them with a 400 naming K; they now go to the report line (those 10 runs left the gated pool: 20-seed FULL firings 404 -> 327). **LOW-4:** `k_exp` gained `fired` (floor on gated firings) and `unacc` (exact count of fired runs Accept would refuse) per preset, 5-seed; an all-flagged regression (nf 0) now fails. **Item 2 (g1, measure only; no production or guard change).** 20 seeds, population Accept can store (main FULL/storable 327 firings + fit-failed 289): g1 M1 6 vs ORACLE 2 of 616 (Fisher p 0.29); main 3 vs 2 of 327 (p 1; small_tau15 seed 1, small_tau15_b20 seeds 1 and 11), fit-failed 3 vs 0 of 289 (p 0.25; all big_uneven_power70 seeds 5, 6, 13). Relay-off stress (not storable): 9 vs 0 of 361 (p 0.0037; size_6h_3z 5 of 8 at the 16 h cap, big_uneven_power70 3, asym_unc_toploss 1). Not significant on the storable population, so the diagnostic was run only on the two presets that carry the trips (big_uneven_power70, size_6h_3z; KILN_E3Q_SCALEDL=1, KILN_E3Q_G1LOG=1 env hooks, host only; the SCALEDL hook was removed 2026-12-24 by atrelayl2, a dwell-only result now stores the scaled dead time itself). Mechanism confirmed at every logged trip: minimum commanded duty over the guard window 0.55-0.78 (relief needs >= 0.95) with the reading 4-17 C under the setpoint, i.e. the wide derived PID band keeps the lagging zone unsaturated. Raw tangent vs scaled L' (0.25 x tangent, floor 90 s, + window) for the feed-forward L: big_uneven_power70 fit-failed g1 3 -> 8 of 17, under 0.03 -> 0.42 C (worse), over 1.29 -> 1.27; size_6h_3z stress g1 5 -> 1 of 8, over 2.10 -> 2.04 (better, but not storable). g3: fit-failed 1 vs 0 of 289. **Recommendation:** no change; g1 on the storable population is not significant, scaling the FF L trades g1 and undershoot on big_uneven_power70, and the large stress g1 is the known size_6h_3z QUICK-at-cap area. Revisit only with a real-kiln tangent ratio (the `tangent_ratio` JSON diagnostic). **Checks:** sim_at_e3q 5 seeds 3737 checks PASS; 20-seed report 14796 checks PASS; prestart, sim_at_m1, az_accept, profile_executor_prestart, sim_firing_eval, sim_at_fake_exec, sim_autotune_ab all pass (8/8 executables); check_sim_autotune_ab PASS. **Negtests (tools/negtest.ps1, all CAUGHT, baseline passed, real tree unchanged):** e3q 8 of 8 (stress pass without RELAY_SKIPPED, fit-fail hook off, fitfail bound lowered, every run flagged unacceptable, unacceptable pin off by one, nf floor raised, sim ignoring the store bounds, shared K bound removed); az_accept 3 of 3 (K, tau, Ki bound removed from the shared header).

**E3x (follow-up to the E3w review; K bound, @fitfail floors, tests).** **Design call (owner 2026-12-14, all kiln sizes):** `ZONE_AUTOTUNE_K_DC_MAX` is now `ZONE_MODEL_K_MAX` (5000), was `ZONE_MAX_TEMP_C_MAX` (2500): K is the EXTRAPOLATED rise at 100% duty, not a reachable temperature, so an overpowered small kiln (small_tau30_pwr1p5 / small_tau60_pwr1p5, K 2700-2900) legitimately exceeds it and Accept refused every tune of it; the constant is a garbage filter only. User audit, each fine with 5000 and no stored config becomes invalid (a load bound only rose): Accept bounds (`autotune_az_result_ok.h`, min of the two, now 5000), `ADAPTIVE_TUNE_K_DC_ABS_MAX` (is the constant; only gates a blend, ratio guards unchanged), `zones_config_accessors.c` baseline setter and `zones_config_json.c` load (looser), backup import (already `ZONE_MODEL_K_MAX`), `cfg_convert.py` mirror (check_cfg_convert_field_mirror_drift OK), no UI/doc text quoted 2500 as a K limit; downstream K only divides (feedforward u_ff = dT / K, `pid_range_model` k' = K / tau, blend ratios), a larger K lowers them and nothing assumes K <= 2500. Test_autotune_az_accept's over-bound K went 4000 -> 6000. **Measured (5 / 20 seeds, over / under mean C, M1 vs ORACLE):** main pass small_tau30_pwr1p5 over 2.37 / 2.17 and 2.44 / 2.20, under 0.20 / 0.11 and 0.32 / 0.22; small_tau60_pwr1p5 over 1.24 / 1.09 and 1.25 / 1.14, under 0.16 / 0.13 and 0.11 / 0.11 (both inside the gates, 5 of 5 fired, 0 unacceptable). Fit-failed pass: small_tau30_pwr1p5 over 2.15 / 1.85 and 2.66 / 2.07, under 0.15 / 0.13 and 0.35 / 0.21 (inside the 5-seed gate; 20 seeds +0.59 is a report); small_tau60_pwr1p5 over 2.07 / 1.14 (+0.93, over its 0.5 gate) and 2.00 / 1.17 at 20 seeds, under 0.22 / 0.16 and 0.12 / 0.12; new k_shift `small_tau60_pwr1p5@fitfail` over_excess 1.1172 (0.9310 x 1.2, the same shift as the old @norelay entry, same class as the other fit-failed small kilns). `k_exp`: both presets now fired 5, unacc 0. **MED-1:** `k_exp_ff[]` (per preset fired floor and exact unacceptable pin for @fitfail, 5 seeds, `KILN_E3Q_GEN=1` prints `GEN_EXP_FF`); a missing row or a shortfall fails. **LOW-1:** `test_e3o_relay_skip_rules` (prestart) now drives `az_relay_begin` with the relay enabled through cap_fin, no DWELL_DONE, no valid dwell and kiln max 0 (and the margin cases already there) and asserts RELAY_SKIPPED set, the going case clear; the e3q stress message says it pins block-flag membership. **LOW-2:** `#error` guards for `ESP_PLATFORM` with each of the four host hooks in `autotune_engine_allzones_relay.c`. **LOW-3:** the sim asserts every zone carries a result (it loops all zones as Accept loops tuned_mask). Checks: sim_at_e3q 5 seeds 4124 PASS, 20 seeds 16046 PASS; the 16 selected host executables PASS; check_cfg_convert_field_mirror_drift and check_sim_autotune_ab PASS.
**E3x release note:** a stored baseline K in (2500, 5000] is refused on load by older firmware (a rollback leaves the zone config undecided); put this in the release note. Review follow-ups: the all-zones result check now sits right after the DONE / DWELL_DONE gate (before any result filter), `AZ_RELAY_ENABLED` has the same `ESP_PLATFORM` `#error` guard, new K 3000 cases (az_accept, zones setter and blob load in test_zones_http, adaptive tune at the ceiling), and the stale "physical ceiling" comments are fixed.

E6b review follow-ups (as built): Accept also refuses ZONES_CHANGED (409) when the live tuned set differs from the run's set (an excluded zone now PID, a zone added) and when the zones generation moves during Accept; the wiring signature holds a tunable-mode class (PID and PID_FUZZY are one class); `az_claim` refuses when the zones generation moved since `autotune_engine_run_all` began; trace invalid bits are per zone; the claim saves/restores `abort_reason` and an abort landing inside the claim window keeps its reason and request on an accepted start; the saved previous state lives in `s_at` (PSRAM); prestart zone messages are 1-based; the page's lower bound text uses the selected unit.

**E3y (Opus re-review of the E3q acceptance sweep; sim_autotune_e3q.c, check_e3q_shift_bounds.ps1; sim/test code only, no production change, no engine fix).** The gates were too weak; they are stronger now and M1 FAILS several of them. Every failing gate is a `KNOWN_FAIL` k_shift entry (bound = measured x 1.2, note "KNOWN_FAIL E3y ... TODO coordinator ruling"), printed at the end of the run as "E3Q KNOWN FAIL list" (97 entries at 5 seeds, main + fit-failed passes); nothing was loosened. **HIGH-1:** a bring-up mirror-guard trip now faults the fake executor (`fx_inject_fault`), as production's `az_tick_body` aborts on a faulted zone (KILN_E3Q_GUARD_ABORT=0 = count only; on inside the sweep, off in the fault/weld cases). Pinned per-preset ABORTED counts (`k_exp.abort`, 5 seeds): small_tau15 / small_tau15_b20 / small_tau30_b50 / small_tau30_pwr0p7 / small_tau30_pwr1p5 5 of 5 by guard 3, small_tau60_pwr0p7 5 of 5 by guard 1, hold_1p10_6h 4 of 5 by guard 1 (20 seeds: 20/20/20/20/20 g3, 19 g1, 16 g1; also big_underpowered_top 4 g1, asym_unc_toploss 1 g2, size_20min_1z 1 g2). The pooled `bringup_g3` count is gone; per-preset `bringup_gN` counts are listed k_shift entries. **HIGH-3:** the Fisher guard / reach gates are replaced by the paired rule (`paired_trip_gN`, `paired_reach_miss`: per seed M1 trips / misses the 2 C reach where ORACLE does not, listed per preset), no ORACLE-saturation exemption (counts printed); Fisher p stays a printed report. **HIGH-2 / MED-4 / LOW-8:** per firing, worst seed (not the seed mean): `e3y_over_worst` (smoothed, vs max(0.5, s)), `e3y_over_raw_abs` (raw `final_entry_overshoot_c`, 5 C), `e3y_over_raw_excess` (1.5 C over ORACLE), `e3y_under_worst`, `e3y_settle_excess` (+1200 s), `e3y_mean_hi/lo` (second-half signed mean, +-0.5 C), `e3y_rms_excess` (+0.75), `e3y_p2p_excess` (+1.5), `e3y_cone_over/under` (+-0.35 cone from a 15 min hold firing, M1 vs ORACLE, hottest / coldest zone). The cone scale is the production `heatwork_estimator.c` read on the witness scale (offset 0 where a 60 C/h ramp from 400 C reaches F = 1 for the firing cone, +-1 at the neighbours, cone_table.c). sim_witness.c's own cone_offset helpers are static there, so the E3q file rebuilds the same mapping on the same estimator (a shared helper would be the follow-up). **MED-5:** `check_e3q_shift_bounds.ps1` diffs the k_shift table against `origin/dev` and fails on any raised bound without a note; the pooled `e3y_pooled_over_excess` (mean M1 - ORACLE smoothed overshoot, limit 0.3) is gated (main 0.54, KNOWN_FAIL). Three existing @fitfail bounds had to be raised (size_20min_1z 1.3441 -> 5.4329, size_90min_3z 1.4177 -> 3.6895, size_3h_3z_b20 2.0180 -> 5.5405) and carry the MED-7 note: with `KILN_E3Q_NOLOSS=1` the old numbers reproduce exactly, so the rise is the loss model, not a regression. Why six @fitfail values equalled the old @norelay ones: the fit-failed and relay-off passes fire the same tangent-SIMC gains and the same feed-forward on the same seeded plant (the forced-failed relay changes only the flags), so for a run in both populations the closed-loop numbers are identical; they differ only where the storable population differs. Three small_tau @fitfail entries are dropped (those presets now abort in the bring-up and fire nothing). **MED-6:** presets with no gated firing are printed ("ungated presets") and pinned (14 of 26 presets have gated firings at 5 seeds; ungated: the 6 aborting small_tau presets, small_tau60_pwr1p5 and size_3h_3z_pwr0p7 whose results Accept refuses, and the 4 hold presets with their checkpoint / reach stops). **MED-7:** the TWO_POINT loss model Accept stores (alpha, beta, t_amb, t_cp, t_test, validated by `zone_loss_params_valid`) is handed to the M1 firings (long and short hold) through the fake zone record, so the production feed-forward runs `zone_refresh_ff_model_at` as on the kiln; pinned (every loss-carrying run hands it to both M1 firings). Done in the sim file, not as a shared Accept helper (that would be a production change): the loss-model construction mirrors `az_accept_write_zone` and is the place a shared helper should replace. Effect: M1 over-excess rises on every preset that carries a loss model (e.g. size_20min_1z fit-failed 1.34 -> 5.43 C). **Run time:** sim_at_e3q 5 seeds about 135-180 s on a loaded machine (3603 checks; the short-hold cone firings add about 25 %); the 20-seed report about 500 s (13729 checks), exit 0.

**E3y review fixes (Opus review of E3y: 1 HIGH, 4 MED, 5 LOW; sim/test code only).** H1: `check_e3q_shift_bounds.ps1` compares the k_shift table to a base ref (default `origin/main`; use `-Base origin/dev` until the file is promoted: a missing file fails closed) and fails any raised bound unless its note carries `RULING:<id>` (GEN never writes it; a KNOWN_FAIL note does not satisfy it); NULL notes and concatenated literals are reported, not skipped; negtested (raise with no note, KNOWN_FAIL note, note "x" all caught). The unruled raises stay failing for the coordinator: size_20min_1z/size_90min_3z/size_3h_3z_b20 @fitfail, big_coupling_vstrong over_excess (0.853 -> 0.865), small_tau60_pwr1p5@fitfail over_excess (1.117 -> 3.868, newly fires after E3x). M1: the fit-failed aborted-run pin is evaluated outside the `if (!s_nr)` block. M2: `s_fake_zc` is cleared per call and every zone carries K, tau, L with loss source NONE unless a valid TWO_POINT model. M3: ORACLE is handed the true plant loss curve as feed-forward (`KILN_E3Q_ORC_SINGLEK=1` restores the old single-K ORACLE; `KILN_E3Q_NOLOSS=1` hands M1 no loss model, to separate the loss feed-forward finding). M4: each KNOWN_FAIL entry counts hits and an entry with no hit at 5 seeds over the full set fails (resolved-but-listed). L1: per-zone max and min signed mean tracked and gated separately. L2: cone mapping uses `witness_neighbour_cone` and the firing's own rate. L3: `ncone == nf`. L4: the paired guard rule compares per-guard masks. L5: preset count printed (26). Rebase onto the E3x/E3w sim edits keeps `k_exp_ff`, the host-hook `#error` guards and the all-zones-carry-a-result assertion; with guard-abort the small_tau* fit-failed presets now abort in bring-up (g3) instead of firing, so their `k_exp_ff` floors are 0; small_tau60_pwr1p5 now fires (gated, covered presets 15).

**E3y round 3 (second Opus review; sim/test code only).** The shift check now (H1) accepts a raise only with `RULING:C-YYYY-MM-DD[a-z]@<bound>` (case sensitive, anchored; the new value must be <= the ruled bound; the five C-2026-12-16a entries carry their current bound), (M1) compares against the pinned bootstrap commit 7a864db40 when the file is missing at the base (`git cat-file -e` separates a missing path from other git failures, which fail closed), and (M2) also compares every `E3Q_*` limit define, `E3Q_COVERED_PRESETS`, `k_km` and the `k_exp`/`k_exp_ff` floors (a loosening needs the same token on its line; a floor may fall by as much as the exactly pinned abort column rose); removed k_shift keys fail unless the preset is gone or the key is in the `E3Q_REMOVED` ledger comment (six resolved keys of the presets that now abort in bring-up). Sim: (M3) pooled `e3y_pooled_under_excess` (limit 0.30, measured +0.050) and an absolute persistent undershoot per firing `e3y_mean_lo_abs` (signed mean of the hold's second half below -1.0 C; only size_20min_1z fails it, KNOWN_FAIL 1.41 / fit-failed 1.57); (M4) resolved-but-listed applies to every k_shift entry, not only KNOWN_FAIL; `k_exp_ff` pins the fit-failed aborts exactly (abort column); the default run prints the pooled with/without loss-model finding (+0.356 C with, +0.178 C without the stored loss model, ORACLE on the true curve in both); a unit case pins that a result without TWO_POINT after one with it leaves loss NONE. The k_shift note convention is now: NULL = measured shift (not raisable), KNOWN_FAIL = failing gate (not raisable), RULING token = raise up to the ruled bound.

**E3z-F3 (PID integral freeze during the dwell-arrival wait).** Rule: `pid_update_terms_ex(..., hold_schedule, freeze_min_rate_c_per_min)` freezes (does not clear) the integral while the dwell-arrival wait holds the schedule (`exec_schedule_held_for(autotune_run, arrival_waiting)`, one helper for the executor and the firing-eval sim, never an autotune run, NEVER the ramp lock) and the error is positive, but only while the GAP is closing: the 60 s low-passed closing rate -(d error/dt) = measurement rise rate minus setpoint rate (a zone tracking a rising target under an approach cap or a trim slew with constant lag is not closing). The freeze latches when closing >= 1.5 x need and releases below 1.25 x need, need = max(floor, error / 60 min); floor = the zone thermal guard's slow-climb requirement (`thermal_guard_climb_floor_rate_c_per_min()`, 0.5 C/min = 7.5 C per 15 min when unset; default is one constant, `THERMAL_GUARD_DEFAULT_SANITY_RATE_C_PER_MIN`). The margin keeps the freeze from steering a zone onto guard 1's boundary (guard 1 wants >= the sanity rate over 300 s after the first 300 s of the wait); the 60 s filter ripple under relay cycling (about +-0.5 C/min) is accepted given that margin. A non-finite or > 1 C/s sample counts as not closing; the reseed/bumpless seeds zero the estimator and the latch with `d_filtered`. `check_schedule_held_parity.ps1` pins the helpers, both call sites (both arguments, no conditional wrapper) and that no other code writes `schedule_held`. Tests: `test_pid` drives the estimator with ramping measurements and setpoints (frozen / integrating / hysteresis band / moving setpoint with constant lag / NaN / reseed); `case_f3_decel_arrival_pin` (e3q) fires four big presets to 600 C with the guard mirror and asserts no trip and no frozen tick after 300 s of the wait while the true 300 s rise is under the floor (non-vacuous: it requires mid-duty arrival ticks and frozen ticks). Why not the ramp lock (owner ruling 2026-12-17): freezing there starved the lagging zone (big_top_loss_x1p5 plan(25C): lock 4.3 -> 9.0 h, end error +9.5 -> -20 C). Result at 5 seeds: pooled over-excess +0.356 -> +0.137 C with the loss model (+0.178 -> -0.033 without), M1 over about 5 -> 2.5 C on the big presets, plan(25C) line bit-identical to dcfb78522, A/B 25 pass / 1 fail (small_tau15_b20) as before. Guard trips are knife-edge in the sim: a 1% change of the supply-walk amplitude at dcfb78522 itself produces paired g2/g1 trips (asym_unc_power70, size_6h_3z@norelay), and the margin trips seen (e3q big_underpowered_top g2, A/B small_tau30_pwr0p7 ORACLE-B seed 5) occur in the final ramp with the freeze inactive; margin 2.0/1.5 removes the e3q one, adds two A/B ones (one M1, big_top_loss_x1p5 seed 4) and costs about +0.06 C pooled over more (+0.193); `PID_FREEZE_ENTER_MARGIN` / `PID_FREEZE_EXIT_MARGIN` in pid.h are the switch. Ruling C-2026-12-17c: margin 1.5/1.25 kept; the eleven remaining @fitfail loosenings (3 over_worst, small_tau60_pwr1p5 over_raw_abs, size_6h_3z cone_over, 6 settle_excess) are tagged `RULING:C-2026-12-17c@<bound>` at their measured bounds, and the new paired_trip_g2 KNOWN_FAIL pin (big_underpowered_top) is accepted as measured. Open item (E3z-G2, separate investigation): final-ramp guard 2 trips are chaotic; at dcfb78522 itself changing supply-walk 0.020 -> 0.021 produces paired g2/g1 trips; example big_underpowered_top at 28239 s, reading 1080.6 against setpoint 1087.8, duty cycling 0.55/0.86, freeze not active.

E3z-F3 ruling C-2026-12-17b: the 10 loosenings versus origin/dev (7 @fitfail settle_excess keys, big_uncoupled@fitfail over_worst, size_6h_3z@fitfail mean_lo, size_90min_3z@fitfail over_raw_excess) are accepted as measured and tagged `RULING:C-2026-12-17b@<bound>` in the e3q pins; the new KNOWN_FAIL keys (including small_tau60_pwr1p5 settle 10834.8) are accepted as measured.
**E3z-F1 (bring-up first-response measurement only; drivers/control/autotune_boot_pi.c/.h).** The relay-on throttle tried here was dropped and no control code changed (e3q, m1, sfe, prestart, witness and A/B host outputs are bit-identical to dd794537d apart from the added checks and fields). Kept: `l_meas_s` = first-response time, from this zone's own first relay-on to the first 1 C rise (0 until seen; not a pure dead time; heat before the zone's own relay-on never counts; non-finite readings ignored). One implementation `boot_pi_resp_init/tick` (in `boot_pi_t.resp`, and in the legacy sim_firing_eval path). It flows snapshot zone `l_meas_s` -> `az_ws.l_meas` -> status `az_l_meas_s[3]` (NaN while unseen, mirrored at run end like `az_kprime_dwell`) and `az_result_t.l_meas_s` -> JSON `az_l_meas_s` and result `l_meas_s` (worst-case status JSON 4024 of 5120 B). **Why the throttle (5 s relay-on budget, 120 s wait, answered-round cap) was dropped:** it removed the g3 trips on the small presets (10 to 0 in 10 seeds) and cut hold_1p10_6h g1 8 to 1, but the cost is the first ~2 minutes without heat on every kiln, and no gate can tell big from small before paying it (a 40 s wait costs far less but brings g3 back). Measured against dd794537d with the noise band from supply-walk 0.019 / 0.021 (10 seeds): @fitfail pooled over +0.6 to +1.0 C against bands of 0.06 to 0.48 C (asym_unc_toploss +0.79, big_top_loss_x1p5 +0.96, size_3h_3z +0.58, big_uneven_power70 +0.62, big_coupling_vstrong +0.69); main asym_unc_toploss cone +0.14 against a 0.04 band; settle mostly inside a ~1000 s noise band. Most small presets still aborted through g1/g2 (small_tau30_b50 9 of 10, small_tau60_pwr0p7 9, small_tau30_pwr0p7 8, small_tau15_b20 5). **Parked with F2:** the bring-up aborts of the small and underpowered presets (g3 on small_tau15, small_tau15_b20, small_tau30_b50, small_tau30_pwr0p7, small_tau60_pwr0p7, and the g1 trips on hold_1p10_6h) stay open; they need a different fix than a start-up relay throttle.

**E3z-F2 open (g1 aborts in the long underpowered bring-up climb; investigation only, no code, owner decision).** Presets: small_tau30_pwr0p7 (5/5 g1, 26.8-36.0 ks), small_tau60_pwr0p7 (5/5 g1, 26.9-34.1 ks), small_tau30_b50 (1 g1, 2 g2). These are guard stops, not hazards, and the real kiln is a large 3-zone one. **Cause:** the bring-up has no feed-forward (u_ff = 0) and the bootstrap PI gains are Kp = 1/(450 k') (0.00785 at k' 0.283 C/s per duty), Ti about 1900 s (ki 4.1e-6): too slow for the loss load of a fast small kiln. P share is Kp x 13 C = 0.10, the integral creeps about 0.19 duty per hour, so duty sits at 0.4-0.6 under an 8-13 C lag (about 7.5 C of it is sensor delay and TC tau at 150 C/h) and never saturates; the ramp-to-hold unwind adds a 0.044 dip. Guard 1 then sees an error over its 3 C band with a rise under 0.5 C/min (flat setpoint) or the ramp rate (ramp 2), minimum duty 0.50-0.72. **g1 relief cannot apply** below duty 0.95 over the whole window (rise >= 0.2 C/min); g1 is not to change, and g1_defer / slow_climb_ok exist only with ramp_assist_on. **Failed experiments (5 seeds, three presets):** unwind off: partial (pwr0p7 5 to 4 g1, tau60 5 to 3, b50 loses its g1 but keeps a g2); lag-proportional duty above 3 C (Kp x4 equivalent or +0.05 per C) and hard duty 1 above 5 C: g3 / g4 trips at 1-13 ks on every preset, because early lag is mostly sensor delay and the boost overshoots in the candle and early ramp; boost only while the setpoint is flat above 500 C (soft or duty 1): g1 stays (most trips are in the final ramp, setpoint still moving) and a new g3 appears at about 19.4 ks. The gain horizon 450 to 200 s test was invalid (sfe cfg still 450, fell onto the legacy path). **Candidate directions (not tried):** (1) a bring-up loss feed-forward from the measured k' and the climb; (2) gains from the measured L_meas (and k') instead of the fixed 450 s horizon, changing the module and the sfe cfg horizon together; (3) a slower bring-up ramp (60-100 C/h) so the lag stays under about 3-5 C, at hours of cost on long runs. Each changes every preset's closed loop and needs a full e3q before/after for over-fire on big kilns.

**E3z-F2c: unwind skipped while behind the band (measured, NOT landed).** Skipping the ramp-to-hold integral unwind (0.3 r/k') removes the false g1 aborts (hold_1p10_6h 8 to 0, small_tau60_pwr0p7 10 to 2) but every variant cost elsewhere: skipping whenever the zone is behind the band gave +0.11 cone over on big_top_loss_x1p5@norelay; skipping only above a gap of 2x the band left three healthy autotune seeds NOT_SOAKED with no gains (big_underpowered_top, small_tau60_pwr1p5, size_90min_3z) and small_tau60_pwr0p7@fitfail firings over-firing 3.6 to 3.8 C against the oracle's 0.8 to 1.4; deferring the unwind to arrival caused new g2 trips; a scaled unwind widened the settle spread. Patch kept at `logs/e3z_archive_2026-12-17/f2c_V1_not_landed.patch`. The unwind stays as built, applied at every ramp end. The false g1 aborts after a ramp end on underpowered or aged-element kilns are a known limit (KNOWN_ISSUES AUZ-02); the cure is a ramp feed-forward from k' in the production bootstrap PI, a design change and an open future item, not work in this plan. E3z-F2 phase 1 (g1 relief duty gate 0.6, `9b0dc9801`) had no effect on these aborts; the pre-response heat budget was rejected for big-kiln over-fire (KNOWN_ISSUES AUZ-01).

**E8 as built (2026-12-17).** `test_ui_e8_lcd_regressions.c` (host tests, registered in `build_host_tests.ps1` and `test_main.c`): (a) both owner relay-ON paths map the gate verdict to `RELAY_ERR_RUNNING`, `dashboard_http.c` maps `KILN_IO_OWNER_RELAY_ERR_RUNNING` to `DASHBOARD_RELAY_ERR_RUNNING`, and `ui_page_temperature.c` shows exactly "Relay %u refused -- firing/autotune/restore active" (the three causes, a firing, an autotune run and a backup restore, are covered at the gate by `test_system_mode_gate.c`); (b) `ui_page_home_refresh.c` keys the progress bar, Stop and Pause on the executor state and contains no "autotune" token at all, so a bring-up run shows as a firing. Negtested through `tools/negtest.ps1` (kilnfw-host, all CAUGHT): text drops restore, owner mapping changed, Home bar ignores RUNNING, an autotune token in the Home refresh, the dashboard map changed. Earlier coverage: screen_idle awake (`test_display_power_wiring.c`) and `is_active_on_zone` (`test_autotune_engine_prestart.c`). No production code was missing.

**AT-FIT as built (2026-12-19, big-kiln feasibility; owner rules: no size refusal, unsettled checkpoints flag and never stop).**
(a) *Start warning.* `autotune_engine_run_all` leaves warning text in the caller's text slot: first, when a stored model says a bring-up leg is UNREACHABLE or TOO_FAST (a stale or bench model must never block the tune that replaces it; the worst leg is named: UNREACHABLE over TOO_FAST, the T_test leg on a tie, the lowest zone, " (N more zones)" for the rest; the verdict-less no-model case is silent), then, after a space, when the predicted run time is at least 85 % (`AUTOTUNE_AZ_WARN_FRAC`) of the 16 h cap; each is one sentence ending in a period; the run-time sentence is about 200 characters, and the worst joined text (model warning, over-cap sentence, first-heat note) measures 589 characters. The HTTP handler passes a 640 B slot (`AZ_WARN_CAP` = `AUTOTUNE_AZ_START_TEXT_MAX`, a test builds the worst case and checks it fits whole) from one heap block that also holds the 193 B request body and the reply area; `POST /api/autotune/start` then answers `{"ok":true,"scope":"all","warning":"..."}` (one `httpd_resp_sendstr` of a reply joined with memcpy in the block's reply area, no new URI, no added httpd stack). The warning text is built without libc (`az_w_str`/`az_w_uint`, integers only, no `%f`): any `snprintf` called first from `autotune_engine_run_all` changes the memoised cycle cuts of the httpd stack walker and raised `autotune_start_post_handler` from 4560 B to 5008 B against the 4608 B ceiling (measured); with the hand-rolled formatter, and the feasibility check plus the warning compose in one noinline helper (`az_finish_start_warning`) called after `az_launch` (so its structs are not in `autotune_engine_run_all`'s frame during the launch descent), `autotune_start_post_handler` measures 4560 B and the deepest path is `profile_exec_start_post_handler` at 4576 B (ceiling 4608 B). A stored model predicts a relay under the flat 1 h allowance (Tu is bounded by about 4 L), so the start total is usually lower than the old estimate, not higher and the zones page shows it on the status line while the run is active. The predicted total is the estimate with its flat 1 h relay allowance replaced by `az_relay_need_start_s` (the same Tu prediction as `az_relay_need_s`, from the tuned zones' STORED model tau and the heater windows; no stored model keeps the flat allowance). It never refuses; the existing estimate refusal over 16 h is unchanged.

(b) *Store and caps scale with Tu.* `rl_store` is 1440 rows (4 h, 52 kB in the PSRAM workspace, nothing in `.dram0`); the run's limit `rl_ncap` is 2 x the predicted relay time in 10 s samples, floored at the old 720 (every relay predicted under 60 min is unchanged) and capped at 1440. `AZ_RELAY_MAX_S` is 14400. The window cap is `max(230 s, Tu / 4)` (and `max(400 s, Tu / 4)` under a binding load cap). The dead time of the prediction is the 100 s default unless the cold-start tangent (x 0.25, as the result code scales it) is over 150 s. Measured (m1 case `case_atfit_slow_loops`, `big_slowL_x2/x3` = every sensor delay x2/x3): FULL results 2 of 6 before and after, K/Tu error of the two FULL runs unchanged (x2: Ku 0.223, Tu 0.097; x3: Ku 0.073, Tu 0.029); the 150 s-window rows end RELAY_SHORT both ways, but at the old 2 h store (7199 s) before and at the 16 h cap now (relay 7477 s and 11877 s): on these plants the 16 h cap binds, not the store, so the change gains FULL results only for a kiln that reaches the relay with time to spare. The 200 s-window rows end RELAY_WINDOW from the in-relay period backstop (period under 3 windows), unchanged. The 25-preset x 5-seed E3Q sweep prints byte-identical lines before and after (PASS 4166/4166, same cone numbers, same KNOWN_FAIL list); `check_e3q_shift_bounds.ps1 -Base origin/dev` passes with no bound touched.
(c) *Pinned-low early exit.* In the settle, a zone whose 10 min mean commanded duty is at most 0.01 while it reads above the band (1.5 C) of T_test and is not falling faster than 0.05 C/min, for 180 samples (30 min) in a row, ends the run with `AUTOTUNE_AZ_FLAG_PINNED_LOW` ("pinned_low"), the message naming the zone, no dwell, relays off: DONE, not a trip, and the firing logic is not touched. 30 min is three of the 10 min windows the other pin tests use and over the longest heater window (600 s), so one PWM off-phase never counts; a zone that is only coasting down falls faster than the slope limit and arrives on its own. Without it the settle waited the full 4 h and ended DWELL_NONE. PINNED_LOW blocks Accept like TEST_STOP.
**ATEST (2026-12-23), the honest start estimate.** The start has two estimates. `autotune_az_estimate_best_case_s` is the old sum of fixed constants (candle, ramp at the configured rate, 45 min settle, 90 min dwell, 1 h relay); it is short by 2.5 h on average on the sim grids (never above 11.8 h), and the start REFUSAL stays on it, so no start accepted before is refused now. `autotune_az_estimate_s(start, T_test, ramp, kiln max, first-heat rate)` is the SIZEPOW fit: the same candle, ramp and checkpoint hold with the ramp at no more than 150 C/h, a checkpoint leg and a climb at 0.6 of the net rate the kiln's expected first-heat rate leaves after a heat loss that rises linearly with temperature (rated power holds the kiln maximum at duty 0.6), the last 30 C at 30 C/h, plus settle, dwell and relay as 0.45 x tau, tau = 60 (Tmax - 20) / (R x 0.6) seconds. It is never lower than the best case and never above 10 times the 16 h cap. With no size or power entered (rate 0) it uses the default rate 6.4 C/min, the rate of every plant the fit was made on, so the estimate and the warning are the same as for the fit plants (entering size and power only refines them); only an unknown or invalid kiln maximum returns the best case. It feeds the 85 % warning (through `autotune_az_predicted_total_s`, which still swaps in the relay time of the stored models) and the displayed `est_remaining_s`. The displayed value is `max(in-run estimate, honest total - elapsed)`, never negative (`autotune_az_displayed_remaining_s`, called only from `az_status_update`): the honest total of the launched run is kept in the workspace (`honest_total_s`, 0 for a run without one, which shows the in-run estimate exactly as before), so the value does not drop by hours at the first 10 s tick and then contradict the warning. `az_ws_est_remaining_s`, `az_ws_est_decision_s`, the budget and the reach stop are untouched: the shown value is read only by the status and the dashboard. The warning text is conditional. Near the limit (85 % or more): predicted run time about X h of the 16 h limit; if this kiln heats slower than expected the run may not finish, and a run that does not finish stores nothing; a lower test temperature leaves more margin. Over the cap: the level will probably not finish on this kiln. The estimate cannot see kiln mass: in the sims a fit-plant kiln stores a result up to 1220 C while one 1.5 times heavier mostly does not above 1100 C, so the text does not claim a failure. It is a warning, never a refusal. Measured: docs/sim/SIZEPOW_STUDY.md section 10.
(d) *The relay-skip prediction uses L = 100 s (`AZ_RL_PRED_L_DEFAULT_S`).* No dead time is measured before the relay, so the prediction (skip when the predicted Tu is under 3 heater windows, and the time a relay needs) assumes 100 s plus half the heater window, the value the sim plants' true L (110-190 s) suggests. On a real kiln whose L is longer (a heavy element sheath, a TC in a thick wall) the true Tu is longer than predicted: the skip is then too eager (a window of 200 s or more can be skipped on a loop that could carry it), and the time need is too small (a relay can start and run into the cap or the store). The FOPDT Tu is bounded by 4 L whatever tau, so L is the whole prediction. AT-FIT only corrects this where the cold tangent measures a clearly longer L (over 150 s after the 0.25 scale); the tangent tracks L weakly (543 s at L 120 s, 783 s at 360 s on the sim), so the margin on the store (x 2) carries the rest. A kiln whose first relay ends RELAY_SHORT or RELAY_TIME has an L the prediction missed.

**Sheath-lag identification (A1/A2/A5, 2026-12-19).** One series identifies, another controls. Every identification path reads the MEASURED temperature `actual_cal_c` (offset-corrected, not lag-compensated): the autotune snapshot's `reading_c` (so the all-zones fit, the bootstrap k' and `l_meas`, and the cold tangent L), `adaptive_tune`, the witness first reading, the relay phase and the single-zone engine (which already read raw + offset). The lag compensation (`tc_sheath_tau_s`, `tc_lag_comp`) stays a control input only: PID, feed-forward, ramp lock, guards. Heat-work (A2) integrates `actual_cal_c` in the running and the cooling-tail phase alike, so `peak_c` is one series. The relay phase (A5) keeps a per-slot `tc_lag_comp_state_t` in the PSRAM workspace (`rl_tcl`, `rl_lead_c`, nothing in `.dram0`) and passes the lead to the guards the same way the executor does (measurement stays raw; the lead is a separate input).
*Lead time constant capped by temperature (2026-12-19).* A protection tube lags less the hotter it is (about 177 s at 300 C, 66 s at 600 C, 31 s at 900 C, 20 s at 1100 C, 15 s at 1250 C; the hot values are model estimates, `docs/sim/TUBE_LAG_STUDY.md`), so one configured tau overstates the lead 2 to 4 times at cone 10. `tc_lag_comp_step` therefore uses effective tau = min(60, configured, cap(T) x clamp(configured / 60, 1, 1.5)) for the lead and for its derivative filter, with cap(T) = 60 s up to 600 C, 31 s at 900 C, 20 s at 1100 C, 15 s from 1250 C, linear in between. Up to a setting of 60 s that is exactly min(configured, cap) (a configured 20 s stays 20 s; 0 stays off); from 60 to 90 s the hot lead scales with the setting, and 90 s and above all act as 90 s (46.5 s at 900 C, 30 s at 1100 C, 22.5 s at 1250 C); never more than 1.5 x the curve and never more than 60 s (2026-12-20 review). A move of the effective tau along the temperature never resets the filter. The executor and the relay phase both go through the same step, so guards 1, 2, 3, 5, the guard 4 band offset and the other lead readers get the capped lead with no change at their call sites. In the owner-kiln sim with 60 s configured, the all-zones autotune now completes (before: relay guard abort after two guard 1 trips), and the cone 10 firing has no guard 5 or Pico S1 false trips. The price is a shorter lead for the ceiling guards near 1300 C: with every SSR stuck on from a 1250 C hold, the capped lead (setting 60) trips S1/guard 5 at a true 1300.9 C, 18 s after true 1300 C (production estimator stepped; with no lead 1301.7 C, 33 s after; the old fixed 60 s lead 1298.6 C, before true 1300 C). The compensated trip is never later than the uncompensated one. A schedule larger than the cap when cold (the physical tau, 437 s cold) was tried and made things worse, so only the 1.5 x allowance for settings of 60 to 90 s exists.

*Tuning rule chosen: no subtraction.* The identified dead time now includes the sheath lag (L_app ~ L_true + tau_s), which is what the controller sees through the thermocouple. The compensation recovers part of that lag only when its tau matches the real tube, so the SIMC/tangent constants (scale 0.25, L floors 30/90 s, derived with compensation off) use L_app unchanged; subtracting `min(tau_s, 0.5 L_app)` would raise the gains back to the pre-A1 aggressiveness and turn a wrong configured tau into an over-fire. The compensation therefore acts as extra phase margin in the loop; it is not a gain boost. Identified gains can still rise: tau = K/k' with a smaller measured k' (the measured reading rises more slowly than the compensated one did) gives a longer tau and a larger Kp (the review measured +28 % on one seed), so the claim is about L, not about every gain. Sim (`sim_at_e3q`, quick set, `KILN_SFE_TC_TAU` configured tau, `KILN_SFE_TC_LEGACY=1` = the pre-A1 wiring, `KILN_E3Q_SENSOR_TAU` physical sheath/tip tau; target cone +-0.35, sub-0.5 C ignored), pooled mean M1 - ORACLE smoothed overshoot / undershoot:
| scenario (configured / physical tau) | before (legacy wiring) | after |
|---|---|---|
| 0 / 60 s (compensation off) | +0.358 / +0.059 C (17 firings) | unchanged (same wiring) |
| 60 / 60 s (the wizard's tubed setup) | +0.324 / +0.012 C (8 firings); worst accepted over-fire 0.73 C (big_uncoupled) | +0.107 / +0.013 C (8 firings); no accepted preset beyond the 0.5 C limit |
| 60 / 2 s (compensation configured, no real tube) | no gated firing (bring-up mirror guard aborts); uneven closed-loop overshoot 8.41 C | no gated firing (same aborts); uneven closed-loop overshoot 3.26 C |
Both columns: metrics and the sim's guard copy read the MEASURED reading with the sheath lead handed to the guards (guards 1/2 min, guard 3 max, guard 5 raw + lead, guard 4 band + lead), exactly like production; only identification differs.
No accepted result over-fires more than before. Open (not caused by this change, present before and after): with a configured tau the bring-up mirror guard (g1/g3) aborts `big_dead_time_x2` and `size_20min_1z` (5 of 5) and, at 60 / 2 s, every quick-set preset; the E3q shift bounds are pinned for tau 0 and are not re-derived here. Models do not yet record the tau they were identified with (the zones-config version bump and the "model measured with a different lag setting" readiness warning are NOT part of this commit).

**Identification and heat-work readers (A1/A2/L4, 2026-12-19).** Measured series (`actual_cal_c`): the autotune snapshot `reading_c` (all-zones fit, bootstrap k' and `l_meas`, cold tangent L), the bootstrap PI wire (`at_bp_pre_tick`), `adaptive_tune_zone_tick`, the witness first reading and hot-start test, heat-work (`heatwork_accumulate`, running and cooling tail) and its `peak_c`, the dwell credit (`ramp_assist_dwell_credit_tick`), the all-zones relay phase and the single-zone engine (raw + offset). Compensated series (`actual_c`, a control input): PID, feed-forward, ramp lock and stretch, arrival/settle logic, the thermal guards (which also get the lead separately), firing stats and the firing shadow score. Readers that PAIR the two and are therefore slightly inconsistent while a tube lag is configured: the witness snapshot `mean_c` (compensated temperature next to measured heat-work) and the weak-release `start_c` (compensated). They are left as they are on purpose (their consumers compare against other compensated control values); the lead is a few C at ramp rates and zero at a hold. Witness offsets learned on a tubed zone before this change used the compensated heat-work series: the meaning hash carries a salt for `tc_sheath_tau_s > 0`, so they are dropped on tubed zones only. A finished-but-not-accepted all-zones result saved by an older build is dropped too (`AZ_PERSIST_VERSION` 3).

**ATTIME as built (2026-12-20, package `attime`; study `docs/sim/OWNER_REAL_PRESET.md`).** The all-zones autotune on the owner's kiln (3 zones, tubed thermocouples, wizard max ramp 300 C/h) used to end at 15.5-16 h (cap). Now 9.7-10.2 h on the three owner_real variants. (1) The ramp (candle excepted) follows the smallest tuned zone's wizard `max_ramp` (`autotune_az_ramp_rate_c_per_hr`): 601..1000 clamps to 600, a value that is absent, <= 0, NaN or over 1000 falls back to 150 C/h. The S8 start check clamps the autotune ramp to 0.8 x the S8 limit instead of refusing (`az_clamp_ramp_to_s8`). (2) The default T_test is max(0.70 x max, min(0.85 x max, 800 C)) (`autotune_az_default_t_test_c`; was 0.85 x max): 910 C on the owner's 1300 C kiln, 765 C on a 900 C kiln (630 C refused every zone of the 900 C small_tau60_pwr1p5 kiln: no dwell result), 800 C on a 1000 C kiln; an explicit T_test is unchanged; the `kp*span` bound keeps its old 0.85 x kiln max reference. (3) `az_res_bound_l_s`: a FULL result whose L is the cold tangent (TANGENT_L) is not held to `Ti >= L`; the other bounds are unchanged. Its `ff_l_s` (feed-forward dead time) stores 0.25 x the tangent (plus the heater window), not the raw tangent (bias 1.0 slow row: ff_l 609/637 s -> 197/204 s, firmware offsets unchanged within 0.02 cone). (4) No refusal of a no-relay result for its Ti (the 3000 s rule was withdrawn). When a run ends Accept-blocked with REF_LOOP_WEAK the dashboard says what happened (relay done but fit failed, skipped for time, over the limit) and what to do. (5) Estimates: start = candle + (T_cp - 120)/min(rate, 240) + checkpoint 3300 s + (T_test - T_cp)/min(rate, 195) + settle 2700 s + dwell 5400 s + relay 3600 s: 9.94 h for the owner kiln (9.7-10.2 h measured). The live estimate counts the settle down, uses the attainable 195 C/h for the climb before the checkpoint and the commanded rate after it, and once the checkpoint fitted tau uses a settle of 0.10 x tau_climb (1200..10800 s) and the Q4 curve cap rate (`az_ws_cap_rate_at`, summed over 8 slices). The live estimate can jump up at the checkpoint (+0.6 h owner nominal, up to +2.3 h); that is the measured tau replacing the start guess, not a fault. (6) The start is refused only when the estimate exceeds the 16 h cap by more than `AUTOTUNE_AZ_ESTIMATE_SLACK_S` (5400 s); any estimate over the cap shows the plain warning that the run may stop at the checkpoint. The checkpoint STOP rule is unchanged by this package: it is origin/dev's (run estimate = commanded-rate climb + dwell 5400 s + relay 3600 s against the 16 h cap, `az_ws_est_decision_s`); the re-fitted estimate (settle from tau, Q4 curve cap, 8 slices) is shown to the operator and used at the start only, because the re-made estimate over-predicts finishing runs (up to +0.64 h top-loss kilns, +2.4 h size_6h_3z, 5-8 h hold_1p10/1p20; the settle is bimodal, 0.3-0.5 ks or 5-10 ks, not tau-driven). The sim harness default max ramp (`s_max_ramp`) is 150.

**CKPT W: the Kp clamp (package ckptest).** The checkpoint stop decision is unchanged and has not over-predicted a finishing run in the sweeps. One change: in `az_res_bound` a FULL (relay) result whose Kp x span is over `AZ_RES_KP_SPAN_MAX` (40) but at most 1.5 times it (`AZ_RES_KP_CLAMP_RATIO`) is clamped to the bound (the largest float whose kp x span does not exceed it) and flagged `kp_clamped`. The clamp sets neither `low_confidence` nor `conservative`; both pages show one note for the zone: "Gains limited for zone N: the measured gain was above the safe limit, so a lower gain is stored. The zone may respond a little more slowly. No action needed." A no-relay (SIMC, QUICK or SKIPPED) result is never clamped, and beyond 1.5 times the old refusal (gains out of bounds) stands, as do the Ti and L bounds. kp x span exactly at the bound is untouched. Ki is derived from the stored Kp and Ti at accept, so it follows the clamped value. On the owner matrix (kiln with 1, 1.5, 2 times the fitted heat capacity) this gives 18, 18 and 12 of 18 rows with gains (origin/dev: 18, 17, 8); the signed cone offsets of the five rescued rows are in docs/sim/CKPT_ESTIMATE_STUDY.md. The sim gates (sim_at_e3q, sim_at_m1) assert that no default preset is clamped (KP_CLAMPED == 0 beside BOUNDS == 0).
**WIZSIZE first-heat limit as built (2026-12-21, package `wizsize`; study `docs/sim/WIZSIZE_STUDY.md`).** Owner decision 2026-12-21: the setup wizard (step 2) and the Zones page ask the kiln's inside size, optional, stored as `kiln_volume_dl` (zones config 30, tenths of a liter, 0 = not entered, 1..5000 L accepted). At the all-zones launch (`az_launch`) the engine computes an expected first-heat rate R = 120 x kW / liters (C per minute). Power comes from the zones' own `coil_power_w` (every zone must have one), else the Pico nameplate power (no source uses the stored normal current: it is not trusted). Only when R is above 20 C/min is the bring-up PI held to an on-time budget B = max(1 s, 6 C / (R/60)) per 120 s round (allowed on-seconds = B x (1 + whole rounds since the first pulse)); the limit arms only on a cold start (the zone's first reading within 40 C of ambient) and ends as soon as the reading has risen 1 C above its running minimum since arming, or the dead time is known; the on-time cap also applies inside the heater window (duty at most remaining seconds / window, floored at the minimum on-time). The start text gets one added sentence saying the first heat is gentle because the kiln looks small. No size, no power, or R at or under 20 C/min: nothing changes, bit for bit. A wrong entry costs time (hours change by a few tenths on average) rather than safety: sizes 2x too small and power errors of 30 percent aborted nothing in the sim. Not covered: the first minimum pulse can still overshoot a tiny kiln, and a kiln much faster than its entered size is unprotected, as it always was. The question never blocks a start or a readiness item. Applying a kiln-size slot or backup that carries no size leaves the size not entered.

**ATBUDGET2 (2026-12-24, built, host-simulated, not kiln-verified).** `T_TEST_BUDGET` joins RELAY_SKIPPED and RELAY_TIME in `AUTOTUNE_AZ_ACCEPT_REQUEST_FLAGS`: a run that lowered its own test temperature for the 16 h budget (and skipped the relay for time) is saveable on request when the dwell is done and soaked and no other blocking flag is set; never automatic. The note on the zones page and the dashboard names the stated and the used level in the user's unit and says the relay step did not run. Measured in `docs/sim/ATBUDGET_STUDY.md` (the lowering does not change the gains). Main grid: blocked 19 -> 16, saveable 7 -> 10.
**WEBAT as built (2026-12-24, host-tested, not kiln-verified).** The all-zones start form on the Thermocouples & Zones page has no temperature box: a drop-down lists the cones with their temperatures in the selected unit ("Cone 6 (2232 F)"), the option posted is the cone temperature in C (`t_test_c`, one decimal; storage and API unchanged). The cone table is the firmware's own `cone_table.c`: `GET /api/autotune` carries `cones` (`[label, C]`, 38 entries, before `t_test_default_c`/`t_test_max_c`; status buffer 5120 -> 6144, PSRAM). Options are the cones above 0 C and at most `t_test_max_c`; the first option, pre-selected, is "Default for this kiln (T)" with an empty value: leaving it alone posts exactly what the old blank box posted (no `t_test_c`), so the firmware still treats the level as defaulted (`t_test_defaulted`, the wider `az_res_bound_span_c` bound and no 20 C kiln-margin check apply as before); choosing a cone posts its table value in C, a stated level. With no `cones` in the body (older firmware, truncated body) or no cone at or below `t_test_max_c` the list holds only the default option. The setup wizard has no all-zones start box. The LCD has no test-level entry for this run.

**ATCANDLE1 as built (2026-12-24; study `docs/sim/ATCANDLE_STUDY.md`, rule H1a).** The 120 C warm-up hold of the schedule above ends early when every tuned zone is settled, and never lasts longer than before: the 1 h segment timer (`dwell_min` 60) stays as the cap. Settled means, on each 10 s sample of the hold (`az_ws_candle_settle`, `autotune_engine_allzones_fit.c`, called from `az_on_sample`): the zone's sample mean is within 3.5 C of 120 C and its reading was valid and not held, for 30 samples (5 min) in a row; the zone's reading moved by at most 0.15 C/min (0.75 C) over those 5 min (newest sample against the one 29 samples earlier in the existing 10 min `win_t` ring); the hold has lasted at least 10 min (counted from the first dwelling sample, so it includes any arrival wait, as in the study). When every tuned zone qualifies the engine calls `profile_executor_at_end_hold()` once (a refusal is retried on the next sample). An invalid reading (thermocouple fault, momentary drop) or a held (ride-through) reading restarts that zone's 5 min and can never end the hold; it never faults the run (the existing invalid-reading abort rule is unchanged). Only the tuned zones take part (monitor-only and on/off zones are not in the set; a one-zone kiln and a kiln with the Mid zone on the safety processor's thermocouple use the same rule). State: four workspace fields (`long_warmup`, `cd_ended`, `cd_inv`, `cd_run[]`), no new locals on the executor tick path, `AZ_PERSIST_LAYOUT_FP` unchanged (the workspace is not persisted). The long option: `POST /api/autotune/start` field `long_warmup=1` (absent or anything else: settle-ended), engine entry `autotune_engine_run_all_opt()` (`autotune_engine_run_all()` is the settle-ended default); `GET /api/autotune` reports `long_warmup` (true when chosen) next to `t_test_defaulted`; the zones page card asks "Does the kiln need a drying hold (candling)?" with two radio choices, "No, kiln and shelves are dry" (default, posts nothing) and "Yes, damp kiln or fresh kiln wash" (posts `long_warmup=1`), each with a hint in the operator's unit (120 C is 248 F), and a line that the slow climb to 120 C always runs (the all-zones start is only on the zones page; the dashboard run card and the setup wizard do not start it), and the status line says "Long warm-up chosen." while the run is in flight. The estimate keeps counting the full hour as the cap and the start warning now reads "Predicted run time is up to X h of the 16 h limit" (and "Predicted run time up to X h is over the 16 h limit"); when the hold ends early the displayed total (`honest_total_s`) drops by the hour not spent, so the remaining time does not keep a stale 50 min. Not changed: the 80 C/h ramp, the 120 C target, the arrival gate, the relay and dwell phases, the checkpoint plan's first-leg scaling was changed in atswing2 fix round (M3, then round C): the model leg now uses the candle dwell time that actually ran, at most the full hour (`min(dwell_ticks, 3600 s)`; `dwell_ticks` counts from the setpoint reaching the target, so it includes the arrival wait inside a settle-ended hold) instead of the constant full hour. With a shorter real hold (a settle-ended one) the scale (measured / model first leg) is larger and the planned level moves UP (the old constant was 6 to 11 percent optimistic in the scale and planned too low a level after an early end); a full hold keeps the model of the full hour as on dev (its arrival wait beyond the hour is not counted: the two cases are not exactly alike; counting it, uncapped, is the more faithful model but moves the pinned `sim_at_e3q` row size_6h_3z@fitfail e3y_mean_lo from its bound 1.3899 to 1.5290, a coordinator ruling, not taken here). Safety neutral: the planned level stays strictly below the stated level (the anchor), and the 16 h cap and the budget logic still apply.

**ATSWING relay swing bar (2026-12-24, host-simulated, not kiln-verified).** The relay swing guard's bar is 0.3 x h (h is 3 x the robust first-difference sigma of the 10 s zone-mean reading over the last 10 min of the dwell, one value for all zones, floored at 0.1 C; the guard's swing is max minus min of each zone's raw 1 Hz reading over at least 900 s, so the bar only catches a reading flat to within max(0.3 h, 0.1 C); the response check cannot see cycles under 60 s or a relay that stopped switching), never under 0.1 C, at every test temperature; it was 2 x h up to 1000 C tapering to 1 x h at 1100 C, which falsely ended a healthy kiln with a slow bottom zone (7 of 11 healthy matrix rows on dev). The relay response check is armed at every level. Cost, accepted by the coordinator: a thermocouple-drift fault in the relay can end up to about 18 minutes later with a true plant peak up to 7 C higher (measured over the drift sweep, limit 10 C); the autotune runs with an empty kiln, attended, and the safety processor's ceiling is unchanged. Details and tables: `docs/sim/ATCANDLE_STUDY.md` section 8.

**Wide settle (rule WS), measured 2026-12-25, not adopted:** see `sim/ATHEADROOM_P3.md` (patch text kept in `sim/data/atheadroom/p3/ws_not_adopted.patch.txt`).

**Rule C, borrowed dead time (atswing2 round 3, 2026-12-24, host-simulated, not kiln-verified).** In a FULL result a zone whose relay gave no dead time (only the cold-start tangent, which carries the tube lag at ambient: 581 to 590 s against 27 to 30 s true) takes the median of the other zones' relay dead times when at least one of them is under a third of the tangent; the zone carries the result flag `l_borrowed` (`AUTOTUNE_AZ_RF_L_BORROWED` 0x800000) and not `tangent_l`, so the feed-forward dead time, guard 1's climb floor and guard 3's response time read about 57 s plus the heater window instead of about 207 s. The borrowed value is floored at the SIMC dead-time floor of 30 s (`AZ_RES_L_FLOOR_S`; the source zones' relay dead time is often 0.1 to 16 s against about 30 s true). A one-zone result, a QUICK or SKIPPED result and a zone with its own relay L are untouched; the gains do not change, but `pid_range_c` is recomputed from the new `ff_l_s` (the derived PID range reads the feed-forward dead time). The persisted layout is unchanged (`flags` was already a 32-bit field). The zones page ignores the new flag name. See `docs/sim/ATCANDLE_STUDY.md` section 9.1.

**Relay fall-back as built (ATBOUND rule FB, package AT-HEADROOM P1, 2026-12-25; host-simulated, not kiln-verified).** In `az_result_build` (`autotune_engine_allzones_relay.c`, `az_res_fallback`, called after `az_res_full`): when the relay phase completed and ANY zone's relay result is REFUSED with `gains_out_of_bounds`, and the dwell soaked (`NOT_SOAKED` clear), ALL zones are rebuilt together from the hold alone (the no-relay SIMC set, the same arithmetic and checks as a skipped relay): kind SKIPPED, each zone flagged `relay_fallback` (`AUTOTUNE_AZ_RF_RELAY_FALLBACK` 0x1000000, name in `k_az_res_flag_names`; not in `AZ_PERSIST_REFUSED_RF_MASK`, so the persisted fingerprint is unchanged), and the run flagged `RELAY_SKIPPED` (RELAY_DONE stays set because the relay did run; RELAY_SKIPPED carries the meaning that no relay result is used for the gains). The result is then saveable on request through the existing rule (`autotune_az_flags_save_on_request`): the owner presses Save, nothing is stored automatically. Zones are never mixed. Never built: a dwell that did not soak (the relay alone stood behind the result: stays refused), and a hold-only set that is itself refused for some zone (no dead time, loop too weak, out of bounds): then the relay result is kept untouched. The zone result keeps the relay's own Ku and Tu (information). No new route, setting, `az_result_t` field or blocking flag. The zones page and the dashboard show one note for such a result: "The relay test gave gains outside the safe range for at least one zone, so all zones use gains from the hold measurement only. They were not cross-checked by the relay test and can be less accurate. Save them if you want to use them." (an unknown flag from newer firmware is just listed). Measured on `ownerkiln` (sensors on, relief on): nominal at the default level (910 C) now ends SKIPPED x3 [relay_fallback, tangent_l] with Kp 0.0181 / 0.0063 / 0.0194 (Ti 3789 / 14426 / 3759 s), and at 947.7 C with Kp 0.0181 / 0.0064 / 0.0198, where it was REFUSED on bottom and top and FULL only on the middle zone (Kp 0.0358, Ti 342 s) before; low is unchanged (its hold does not soak: refused). The cone 6 firing quoted here is the existing row that fired the dwell-only set of a separate relay-skipped run (`KILN_TUBE_NORELAY`), whose gains are identical by construction to the fall-back set; the firing was the same with the current sensor off. Result of that firing (`sim_realexec`, nominal): cone error +0.11 / +0.16 / -0.69, 16 h 47 min, no trip, peak 1192 / 1193 / 1178 C; the top zone's relay is on in every 10 min sample from 4 h on (77 of 77), so its -0.69 is the reach limit of that element, not the gains. `sim_at_e3q` and `sim_at_m1` print byte-identical output to the base build (no preset has a soaked relay result refused on bounds), so no preset gained a saveable result and no new accuracy measurement was needed. Second trigger of the design (matched ultimate period under 3 heater windows): measured, not built; in `sim_at_m1` it would turn 20 runs (48 zone results) of the window sweeps from near-oracle relay gains (Kp 0.7 to 0.95, Ti 0.7 to 1.0 times the oracle) into hold-only gains with Ti 4.3 to 5.5 times the oracle (one-zone `size_20min_1z`: Kp ratio 0.37 to 0.46 becomes 0.55); none in `sim_at_e3q`. See `docs/KNOWN_ISSUES.md` ATBOUND. Caution: this set is the same kind as the dwell-only sets already saveable on request (AUZ-04, where 2 of 7 fired outside 0.35 cone at cone 6); a very long integral time (4 h 0 min on the mid zone here) means a feed-forward error at the peak shows as a steady offset corrected only over hours; the firing evidence is one plant bracket at one cone.
