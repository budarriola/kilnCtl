# Witness cones on the web dashboard: plan

Status 2026-12-17: **built.** WP1-WP10b and the WP11 look prompt are implemented on dev (WP6a `ad46eeb1d`, WP6b `1e365157e`, WP9 route, WP10/WP10b web UI). WP11 optional tooling (PcTools `profile_live_witness`, bench case WEB-WIT-01) is **dropped** (owner rule: device bugs only, no PC-side tooling). Owner decisions are in sec 11 (not to be re-opened); no open questions. Code claims were checked against origin/dev `c15540689`. Paths are under
`firmware/KilnFW/App/` unless they start with `tools/`, `docs/` or `firmware/SaftyFW/`.

Owner request, paraphrased:

> Put an icon of a 3-cone set just below the graph on the right. The icon shows what the program
> thinks the cones look like. The user taps it, sets which cones are bent (as seen through the spy
> hole), confirms, and the profile is altered to allow more time for the centre of the kiln.

Summary. Standard Orton witness sets (guide = one cone below, firing cone, guard = one above). The
user places one set, or up to one per zone, beside a chosen zone. The icon draws the firmware's
**predicted** bend of each cone from that zone's accumulated heat work. An admin records the
**observed** bend; the server then lengthens or shortens the peak hold and/or trims single zones'
peak setpoints by a few degrees (sec 4.4, 4.8) so every set's firing cone comes down and no guard
cone does, through the existing live-edit path, behind a preview and a confirm. A per-zone learned
offset takes one step per firing and seeds later predictions (sec 7.1). A firing started hot shows
"unknown" until the first observation re-anchors it (sec 3.6).

---

## 1. What exists today

No user control offsets heat work. Relevant pieces:

| What | Where | Relevance |
|---|---|---|
| Per-zone heat-work estimate | `drivers/control/heatwork_estimator.c/.h` (`heatwork_accumulate()`, `heatwork_report()`), `heatwork_kinetics_table.h` (generated from `tools/PcTools/src/kilnctrl/data/orton_ss_rates.csv`) | One Arrhenius integral per Orton self-supporting cone (38 cones, Kissinger fit per cone to the 27/108/270 F/hr columns), every 1 s tick for every active non-faulted zone including monitor-only, through PAUSED and the natural cool to 150 C below peak. Shown as `/api/profile_exec` `zones[].heatwork` (`heatworkBarHtml()` in `main_page.html`). RAM only. Reused here. |
| Ramp-assist dwell credit | `profile_executor_ramp_assist.c`, `cone_table.c` | Shortens a dwell by banked heat work, at most `EXEC_DWELL_CREDIT_MAX_FRACTION` (0.5). Not spent in any firing since HOLD60-COLD (sec 4.6). |
| Ramp stretch, arrival gate | same | Unchanged; the forecast ignores the extra heat work they add (sec 4.4). |
| Stall finish-short latch (owner 2026-11-19) | `profile_executor_internal.h` `finish_short*` | Unchanged; corrections allowed while latched (sec 4.7). |
| Live profile edit | `drivers/http/profiles_live_http.c`, `drivers/persist/live_profile.c`; LCD core `drivers/http/live_edit_apply.c` | The only manual route. The witness route reuses the LCD core (sec 4.5). |

---

## 2. User flow

1. A firing is RUNNING or PAUSED. At the right of the legend row under the history graph
   (`#chartMeta`) the dashboard shows the cone icon, for every viewer including unauthenticated
   dashboard viewers.
2. **No set is placed at run start** (no default zone). The icon shows a neutral group with "?" and
   "Cones: choose zone". An admin tap opens setup: "Cone sets sit beside:" (one tick box per
   offered zone, none preselected, at least one), the fixed cones ("Place cones 5, 6, 7 in each set",
   sec 3.4), each ticked zone's learned offset with Undo and Reset links (sec 7.1), and "Hold time
   follows: all sets (recommended) / the set at zone N". For a 0 min peak hold the setup step adds
   "Observe during the final ramp". A non-admin tap shows "An admin has not chosen where the cones
   are yet."
3. With sets placed, the icon shows one small 3-cone group per set, labelled by zone, drawn at its
   predicted state. A non-admin tap opens a read-only panel: per set the predicted states, zone,
   offset in use, last observation and count, "Look again around 14:35" (when the firing cone is
   forecast to reach Half, then Down; "in about 25 min" when the clock is not set), and "Sign in as
   admin to record cones". After a hot start each group shows "?" and "Unknown, look at your cones"
   until its first observation (sec 3.6).
4. An admin tap opens the observation step: one tab per set (ticked once observed this firing), per
   cone a 4-way choice (Upright / Starting / Half / Down, each with a cone drawing, the prediction
   marked), a "Change sets" link back to setup, and **Preview**. The server returns structured
   fields; JS builds the sentence in the selected unit, e.g. "Zone 2's cones are 14 C behind the
   estimate. Peak hold (segment 4, 1222 C): 10 min -> 18 min. The firing ends about 8 min later.
   Learned offset for zone 2: +4 C -> +7 C." (or "Cones match the estimate. No change.") When a trim
   is possible the plans are radio choices with one marked recommended, e.g. "Recommended: zone 2
   peak setpoint 1222 C -> 1228 C for the rest of the hold (rises at 60 C/hr); hold unchanged." /
   "Or: peak hold 10 min -> 28 min for all zones."
5. **Apply** opens `kcConfirm` repeating the chosen plan's sentence. If a learned-offset update passes
   a soft limit (sec 7.1), a second confirm names it ("Change the learned offset for zone 2 by +9 C,
   more than the usual 3 C?"); declining still applies the change, with the learning step held to the
   soft limit. The server recomputes, refuses if the answer moved (sec 5.2), applies through the
   live-edit core, updates the offset and logs the observation. The executor picks it up next tick.
6. The icon then shows the last observation per set (a dot per cone) and the net minutes changed.
   The user may observe again; each observation is computed afresh and bounded.
7. At the end, the existing live-edit prompt offers Save as / Overwrite / Discard; the web prompt
   gains one line naming the corrections ("Includes cone corrections: peak hold +15 min, zone 2
   +6 C"). The LCD "Keep?" page is unchanged (it keeps trims silently; the LCD setpoint shows the
   shared value without the trim).
8. After the firing the icon stays read-only (final estimate, observations) until the next start.

---

## 3. Heat-work model

### 3.1 Prediction and the offset sensitivity

Keep the estimator: `F_c += exp(lnA_c - E_c/(R T)) dt_h` per cone per zone in double, in `s_exec`
(PSRAM). Add one sensitivity accumulator per cone inside `heatwork_accumulate()` (both call sites,
run tick and paused/cooling tick, get it), reusing `k` from the same loop:

```
S_c += k_c(T) * E_c / (R T^2) * dt_h        // = -dF_c/d(dT) at dT = 0
T_e  = sqrt(E_c * F_c / (R * S_c))           // effective isothermal temperature, K
F_c(dT) = F_c * exp(-(E_c/R) * (1/(T_e - dT) - 1/T_e))   // heat work at a uniform offset dT below this TC
dT(F_th) = T_e - 1/(1/T_e - (R/E_c) * ln(F_th/F_c))      // closed-form inverse (inference, WP1b)
```

(`witness_f_at_offset`, `witness_offset_for_f`; no extra storage or tick cost. A plain first-order
`F*exp(-dT*S/F)` drops the T/(T-dT) factor, always over-predicts F and biases the inferred offset
by about +dT^2/T, so it is not used.) Measured against exact re-integration: |ln err| <= 0.0014 at
30 C and 0.0039 at 50 C on ramps and holds, <= 0.0054 at 50 C on drop-and-hold, slow-cool and
two-step schedules; inverse dT error <= 0.06 C. Tests pin |ln err| <= 0.01 for every dT and the
inverse round trip within 0.2 C.

dT > 0 means the cones are colder than the TC estimate. 38 doubles per zone more in
`heatwork_state_t`; it stays in PSRAM and is never copied onto a task stack (status copies take only
the 3 cones per set, sec 3.5). A cone with `F_c < 1e-6` gives no constraint in inference (sec 4.3).

**Hold extrapolation is the weak point.** The fits span 27 to 270 F/hr; Orton publishes no hold data.
At 1222 C the model takes guard cone 7 from its chart-point F to Down in about 20 min; Orton's rule
of thumb is 1-2 h to deform the next cone. The model probably credits holds 1.5 to 3 times too fast,
which errs towards under-fire. Mitigations: the shorten cap, re-observation, sim W15. The UI calls
every number an *estimate*.

### 3.2 Cone states and bend

Orton's definition: **Down** = tip at or below the top of the base (4 o'clock or lower) = chart
temperature = F 1. **Half** = bent past about 45 degrees, tip still above the base.

| State | What the user sees | F interval |
|---|---|---|
| 0 Upright | no visible movement | F < 0.50 |
| 1 Starting | tip moved, bent less than about 45 degrees | 0.50 <= F < 0.70 |
| 2 Half | past about 45 degrees, tip above the top of the base | 0.70 <= F < 1.00 |
| 3 Down | tip at or below the top of the base | F >= 1.00 |

(0.70 = linear bend in F from first movement at 0.50 to 120 degrees at 1.0 puts 45 degrees at 0.69.
Both thresholds are guesses; the event log keeps every observation for offline refinement; sim W10
shifts them by 0.15 F.)

Predicted states are clamped so a hotter cone is never shown more bent than a cooler one (adjacent
fits can cross in F; the clamp is pinned on synthetic F values).

**`bend`** (0..1000, position within the state, after the clamp): Upright 0; Starting and Half
`1000*(F - lo)/(hi - lo)`; Down `1000*min(1, F - 1)`. JS maps state and bend to the drawn angle:
Upright 8 degrees (mount lean); Starting 8 + 37*b; Half 45 + 75*b; Down 120 + 45*b (b = bend/1000).

### 3.3 Sets and zones

The user places one set, or up to one per zone, and picks each set's zone every firing (no default,
not remembered, not stored per profile). Offered zones: every active, non-faulted TC zone in the run,
including monitor-only (setup notes a monitor-only TC beside the cones is the best witness; such a
set gets hold changes only, never a trim). `THERMO_CHANNEL_COUNT` = 3, so at most 3 sets. If a set's
zone faults, that set becomes read-only ("Zone N thermocouple fault"), stops driving and capping; the
other sets carry on. Exception: a PINNED set whose zone faulted refuses `zone_invalid` (the safe reading: no silent fallback to unpinned driving); the message tells the user to use Change sets to pick another set.

### 3.4 The cone set (fixed)

- **Firing cone:** the cone whose forecast F at the end of the planned schedule is closest to 1,
  measured as |ln F|, ties to the cooler cone. **Half cones (`05HALF`, `5HALF`) are never the firing cone**
  (owner 2026-12-14, decision 45): the choice is among whole cones only, so a half cone that is the forecast-closest
  match is skipped for the nearest whole cone. A schedule that used to land on a half cone therefore now lands on a whole cone, and a hold may be shortened toward the cooler whole cone (the under-fire side); `witness_firing_cone_valid` rejects half cones too. Forecast: every planned segment from ambient (20 C) at
  the planned rates (sec 4.4 forecast rules), dT 0, no learned offset, no trims. A 0 min hold gives
  the chart-closest cone at the peak ramp rate; a long hold picks a hotter cone. Builtin profiles'
  rated cone names are ignored. This rule is for the witness only; the zone card bar is unchanged.
- Computed on the httpd task from the working copy, cached in the witness record with the live-edit
  generation it was computed for, and recomputed only when the generation changes. **Frozen at
  setup** (the cones are in the kiln); witness corrections never move it. If a later Edit firing
  would pick another cone, the icon panel says "The schedule now aims at cone 7; the cones placed
  are 5, 6, 7"; Change sets recomputes.
- **Guide and guard:** the neighbouring cones in `cone_table.c` order, skipping `05HALF`/`5HALF` as
  neighbours (never the firing cone either, decision 45). The guard is always the next-hotter cone, also for firing
  cones 1 and 2 (owner 2026-12-13): the guard cap there is tight and accepted; no special case in code. Room for extra hold at dT 0, 60 C/hr (0.10 over the guard's F rate): cones 1 and 2 about 3 min, cones 012, 8, 10, 11 about 3.4-3.8, cone 6 4.6, cone 06 31 min.
- **Eligibility:** the set must also bracket F = 1 at the end of the schedule (F_guide >= 1 > F_guard)
  with |ln F_firing| <= ln 4; above the chart range the per-cone fits extrapolate wildly (at 1500 C
  cone 10 would read closest), so such a peak is ineligible (`cone_range`). Cone 13 at 1340 C stays
  eligible.
- **Valid firing cones 018 to 13** (all three cones then have 3-point fits). Otherwise the icon is
  ineligible: "No witness set for this peak temperature" (`reason` `"cone_range"`).
- Orton self-supporting cones only, labelled as such.

### 3.5 Where the work runs

- **Control tick:** the `S_c` multiply-add only.
- **Status snapshot** (`profile_executor_status.c`, under the lock, by copy): per set zone `F`, `S`
  of the 3 cones; per heating zone `F`, `S` of the guard cone; recent mean temperature and duty;
  segment, dwelling, dwell elapsed. Mapping to states is a pure function.
- **JSON fill, preview, apply** (httpd task, outside `s_exec.lock`, on the snapshot): inference,
  forecast, solve. Holds are closed form (`k_c(T)*r`, hold needed `r = (1 - F_start)/k`); ramps
  stepped in float steps (<= 2 C and <= 60 s, at most 2000 steps per segment). Buffers on the heap (PSRAM), never on the 8 KB httpd stack.
- **Browser:** drawing and form handling only.

### 3.6 Hot start: unknown until the user looks

The estimator starts at F = 0, so a firing started hot misses heat work the cones already took.

- **`hot_start`** (run level, set at run start): `s_exec.warm_started` (entry past segment 0,
  `profile_executor_start.c`), or the previous boot's run_state breadcrumb (loaded at start in
  `profile_executor_firing_stats.c`) says the last firing was not cleanly ended, or the run's profile is a live-edit working copy, or any active
  zone's first valid reading of the run is above **400 C**. (Verified for this plan: at 400 C the
  missed history on a 15 C/hr ramp is about 1e-9 F for cone 018 and far below 0.02 F for every cone
  019 to 14; WP1a pins it.)
- **After a restart:** the estimator and the witness record are RAM only, and an ESP reboot ends the
  firing with no auto-resume (`profile_executor.h`). A restart at segment 0 never sets `warm_started`
  (only entries past segment 0 do), and the kiln may have cooled below 400 C, so the fourth input
  (previous firing not cleanly ended) is what makes it a hot start: every set is unanchored again and
  cone adjustments stay disabled until the user next gives a cone status (owner 2026-12-13). Pure
  code: `witness_hotstart.c`. WP7 re-evaluates `hot_start` when any active zone gets its late first
  valid reading, and only ever upgrades false to true.
- **While a set is unanchored:** its icon group shows "?"; preview answers "Record your cones first;
  this observation sets the estimate"; no hold or trim correction and no learning from it.
- **Anchoring** (first observation of each set): the missing history is modelled as `t_x` minutes at
  the zone's recent mean temperature, added to that set zone's `F_c` and `S_c` (one parameter, so the
  three cones stay consistent). `t_x` is chosen by the sec 4.3 interval rule on the observed states
  at dT = the set's offset in use (learned offset, else 0): the midpoint of the `t_x` interval; an
  all-Upright reading bounds `t_x` only from above, so the set stays unanchored with "Look again
  nearer the top". **An apply that anchors any set is anchoring-only:** it anchors, records every
  set in it, changes no hold or trim and teaches nothing; the dialog asks for a fresh preview.
- Zones without an anchored set (for the guard cap) get the largest anchored `t_x` at their own
  recent mean temperature, which only tightens their caps.
- **Caps survive a restart.** Lengthening headroom at run start = 120 - max(0, working peak
  `dwell_min` - origin peak `dwell_min`), origin from the `live_edit_v1` record (equal for a plain
  start, so 120). Within the run only witness lengthenings spend it (manual Edit firing changes are
  the deliberate override and do not); shortenings never refund it. The 25 C trim limit is checked
  on the profile's stored trims, so it carries across restarts too. An Overwrite save is a new
  baseline.

---

## 4. Correction rules

One pure module, `drivers/control/witness_cone.c/.h` (no FreeRTOS, no I/O, no globals), host-tested
whole. Constants live in `witness_cone.h`:

| Constant | Value | Used in |
|---|---|---|
| `WITNESS_F_STARTING`, `WITNESS_F_HALF`, `WITNESS_F_DOWN` | 0.50, 0.70, 1.00 | 3.2 |
| `WITNESS_OBS_WIDEN_C` | 1.5 C each side | 4.3 |
| `WITNESS_DT_HARD_C` | 50 C (\|dT\| refusal and learned-offset hard limit) | 4.2, 7.1 |
| `WITNESS_GATE_BELOW_PEAK_C` | 100 C | 4.2 |
| `WITNESS_HOT_START_C` | 400 C | 3.6 |
| `WITNESS_DEADBAND_MIN` | 3 min | 4.4 |
| `WITNESS_CORR_MAX_MIN` | 60 min either way per correction | 4.4 |
| `WITNESS_FIRING_ADD_MAX_MIN` | 120 min added per firing | 3.6, 4.4 |
| `WITNESS_SHORTEN_MAX_FRAC` | 0.5 of the remaining hold per correction | 4.4 |
| `WITNESS_LEARN_STEP_C`, `WITNESS_LEARN_STEP_RAMP_C` | 3 C, 1.5 C (soft) | 7.1 |
| `WITNESS_LEARN_SOFT_C`, `WITNESS_LEARN_FAR_C` | 25 C (soft total), 15 C ("far from") | 7.1 |
| `WITNESS_TRIM_STEP_C`, `WITNESS_TRIM_MAX_C` | 10 C per correction, \|trim\| 25 C per zone | 4.8 |
| `WITNESS_TRIM_RES_C` | 0.5 C | 4.8 |
| `WITNESS_TRIM_CEIL_MARGIN_C` | 10 C below the zone's `max_temp_c` | 4.8 |
| `WITNESS_TRIM_DUTY_MAX`, `WITNESS_TRIM_MODEL_DUTY_MAX` | 0.85 mean duty, 0.95 predicted duty | 4.8 |
| `WITNESS_TRIM_XZONE_MARGIN_C` | 5 C inside `cross_zone_max_delta_c` | 4.8 |
| `WITNESS_TRIM_SLEW_DEFAULT_C_HR` | 60 C/hr | 4.8 |
| `WITNESS_TRIM_COUPLING_FALLBACK` | 0.5 | 4.8 |
| `WITNESS_RECOMMEND_SPREAD_C` | 5 C | 4.8 |
| Valid firing cones | 018 to 13 | 3.4 |

### 4.1 Inputs (one struct, filled by the caller from the snapshot and the profiles)

Observed states per observed set; per set: zone, `F_c`/`S_c` of its 3 cones, anchored flag and
`t_x`, offset in use and source, observed-this-firing flag; per heating zone (sec 4.4): guard-cone
`F`/`S`, recent mean temperature (mean of the filled `settle_ring` buckets, current reading if none)
and recent mean duty (sec 7, 300 s), finish-short latch, `max_temp_c`, `ff_k_dc` (0 = unidentified),
coupling row (`zones_config_get_coupling()`), relay-driving and monitor-only flags, current
`trim_applied_c`, approach-rate cap; `cross_zone_max_delta_c` (0 = off); the working and origin
profiles; segment index, `dwelling`, **dwell elapsed** (`segment_elapsed_s` while `dwelling`, else
0: the counter also runs during the ramp, resets at dwell start and is rewound by the arrival gate
and the too-hot restart, `profile_executor.c` lines 1185-1360); the witness record (sets, pinned
zone, frozen cone set, `witness_seg`, headroom, hot-start flag); learned offsets `L_z`, `n_z` and
run-start values `L_z0`.

### 4.2 Refusals (checked first, in this order)

| Condition | HTTP | `error_code` | Message (JS words it; numbers are fields) |
|---|---|---|---|
| Not RUNNING/PAUSED (incl. FAULTED, DONE) | 409 | `not_running` | "No firing is running." |
| No set placed | 409 | `no_set` | "Choose where the cones sit first." |
| Peak segment of the working copy differs from `witness_seg` | 409 | `peak_changed` | "The schedule's peak changed. Use Change sets." |
| Past the peak (segment index > `witness_seg`) | 409 | `past_peak` | "The peak hold has finished. Use Edit firing to change the schedule." |
| An observed set's zone faulted or inactive | 409 | `zone_invalid` | "Zone N has no valid reading. Record the other sets or change sets." |
| States out of order (hotter cone more bent) | 400 | `order` | "A cone cannot be more bent than the cone below it. Check the order." |
| No dT fits all 3 observations | 400 | `contradiction` | "These cone positions contradict each other. Check the cone numbers." |
| New \|dT\| > 50 C (checked on the new offset in use, so an interval [40, 70] is refused) | 400 | `implausible` | "The cones differ from the estimate by more than 50 C. Check the cone numbers and zone." |
| An observed set's zone more than 100 C below the peak target | 409 on apply; preview answers with `blocked:"too_early"` | `too_early` | "Too early to judge. Observe again nearer the top." |
| Pinned set not observed this firing (and not in this request) | 409 on apply; preview `blocked:"pinned_unobserved"` | `pinned_unobserved` | "Record the cones at zone N first." |
| Shortening with more than one set, none pinned, a placed set never observed | no refusal: the solve keeps the hold | `note_code:"observe_all"` | "Observe zone 3's cones before shortening." |
| Stale `seq`, live generation, `expect_dwell_min` or `expect_trims` | 409 | `stale` | `LIVE_GEN_STALE_MSG`, or "The estimate changed. Review again." |
| Live-edit core refusal (no free slot to fork, cfg unmounted 503, restore in flight, window) | as the core | `core` | the core's text |

Unanchored sets after a hot start are not a refusal: the apply anchors (sec 3.6).

### 4.3 Inference (per observed set)

Each observed state is an F interval (sec 3.2), mapped through `F_c(dT)` to a dT interval, widened by
1.5 C on both sides, then the three are intersected (empty, i.e. more than 3 C apart: refused as
contradictory). Decision 46 (owner 2026-12-14): the widened intervals of **all of this firing's non-look-again
observations** of the set (`witness_infer_firing`) are intersected (empty: **the latest look replaces the earlier ones**, decision 55; a single look that contradicts itself is still refused) and the new dT is the **midpoint** of the intersection. This replaces the edge rule
(keep `d0` if inside, else the nearest edge, WP2e 37), which biased 6-11 C toward "no change". Against the
offset in use `d0`: a midpoint above it lengthens, below it shortens, equal changes nothing. A half-open
intersection has no midpoint and keeps the least-correction rule (`d0` when inside, else the finite end)
(coordinator decision, reading 46). An all-Upright interval wholly beyond 50 C is
`implausible` before the look-again answer (decision 50).

Decision 52: the inference also reports a **cautious offset** `dt_cap` = min(midpoint, finite lower edge of the intersection); the
hold solve's guard cap (not its need, not the trim guard checks) uses it, so a lengthening never goes past what the cautious end of the
reading allows (one look under-fires; a second look at 50 % / 90 % reaches the centre).
Owner 2026-12-15: the cautious end stays at the lower edge (edge 0). Moving it 0.05-0.25 of the way to the midpoint was measured in `sim_witness` (2772 cells: edge 0 = 1718/179/875 pass/over/under, 0.20 = 1742/192/838) and rejected: every edge above 0 adds over-fires and fails the no-new-over-fire gates.

The new dT becomes the set's offset in use. dT is always the **total** offset from the raw TC
estimate (it absorbs centre lag, TC calibration and model error), so the learned offset is never
counted twice; the UI says "cones are about 14 C behind the estimate", never "the centre is 14 C
colder". Observations taken while not `dwelling` are flagged ramp-time.

**All-Upright (WP2e 40).** Three Upright cones give only a lower bound (a half-open interval). That
observation is answered "Look again nearer the top" (the 3.6 pattern): no correction (the offset in use
stays), no learning, `look_again` set in the inference result and `WITNESS_NOTE_LOOK_AGAIN` for the caller. A request where every set
answered look-again is a request with no observed driver: the hold solve has no driver (`NO_DRIVER`, recommendation NONE, nothing changes) unless the
caller marks it `learned_start` (decision 62, the single learned-start solve of the firing), so a learned-offset correction is never re-applied at a look-again.

**Learning target `D`** (sec 7.1) is taken against `L_z0` from the **intersection of this firing's
widened intervals for the zone** (one per observation); when that is empty, from the latest
observation's interval. Decision 48: `D` is the midpoint of the intersection even when `L_z0` is inside it (a
half-open one: `L_z0` when inside, else the finite end); the soft step and hard limit of 7.1 still bound the step.

**Ramp versus hold.** Centre lag is largest late in the ramp, so a ramp-time dT overstates the hold
offset (extensions long, shortenings short). The 100 C gate, the caps and re-observation bound it;
sim W2 and W7 include ramp-time observations. If those cells miss the criterion on the over-fire
side, WP3 stops and reports (sec 10).

### 4.4 Hold correction

- **Peak segment `witness_seg`:** the ZONE_RAMP segment with the highest `target_c` in the whole
  profile, the later one on a tie; frozen at setup. Only its `dwell_min` and the per-zone trims
  (sec 4.8) ever change; no segment is inserted or removed, no `target_c` or rate touched.
- **Forecast** `F_end(r)` for a zone at offset dT, with `r` minutes of peak hold remaining:
  `F_c(dT)` now, plus every remaining planned segment at that zone, shifted down by dT: the rest of
  the current ramp and later ramps stepped (<= 2 C and <= 60 s, at most 2000 steps per segment) from the zone's recent mean at the planned rate;
  holds closed form; a downward segment with rate 0 (free cool) and non-ZONE_RAMP segments count as
  zero time, while a rising rate-0 ZONE_RAMP segment (no ramp-rate limit, `profiles_types.h`) climbs
  at the caller-supplied achievable rate of the zone, 60 C/hr when none is known (over-predicts F, so
  the error falls on the under-fire side); the uncontrolled cool after DONE is not counted (as in Orton's chart). The peak hold
  temperature is the zone's own planned setpoint (`target_c` + trim), except while dwelling in the
  peak, where, **only for a zone that is finish-short latched or stall-detected** (a solve input,
  `witness_zone_in_t.stalled`) and **only for the firing-cone forecast (`r_need`), never for the guard cap
  (`r_cap`)**, it is the lower of that and (recent mean + trim still to slew in), so a stalled zone is
  forecast at what it actually holds (WP2e 39). A trim slew is stepped as a ramp at the trim rate (sec 4.8) and runs INSIDE the peak hold (the
  dwell timer runs during it): while dwelling it starts at goal - (trim_final - trim_now) and any gap
  to the zone temperature is a jump; it takes min(slew time, hold) of the hold, the rest holds at the
  goal. Ramp steps are by temperature (about 2 C, at most 60 s) and capped at 2000 per segment.
  Peakfix part H (heat-work end of the peak hold, docs/ELEMENT_AGING_PLAN.md C3) does not apply on a witness segment: the witness engine owns that hold. The hold is assumed to run to its nominal end (credit suppressed, sec 4.6). Hold clock (B2,
  coordinator ruling 2026-12-20): on this witness peak segment only, the hold TIMER starts when the
  median driving zone has arrived (2 of 3 zones within the 3 C arrival band, the first of 2, the only
  zone of 1; `arrival_gate_median_arrived`). The zones counted are the gate's own (`arrival_gate_zone`):
  inactive, faulted, ride-through, on/off and monitor-only zones (`profile_executor_zone_drives_run`)
  and weak-released zones are not counted, and a stalled zone counts as ARRIVED (so with two of three
  zones stalled the timer can start with no zone in band; the old gate had the same predicate). The
  timer is then latched for that dwell (`hold_clock_started`, cleared at dwell entry, run start,
  clear_dwell, resume after a pause and the autotune hold): a later dip does not restart it
  (`hold_clock_wait_tick`). The rule applies only when witness sets are recorded for the run
  (`witness_seg` is set by the setup route); a cone firing without sets keeps the all-zones timer
  and the stretch. The arrival gate itself, its stretch budget, the guard deferral, the finish-short
  latch (sec 4.7) and the weak-zone release keep the all-zones answer (they still see the late zone
  waiting), but the DWELL ENDS at the nominal time even while the gate still reports waiting. What
  remains: the late zone gets LESS than the programmed hold (the hold minus its lateness after the
  median), and a firing whose arrivals are far apart lands that zone cooler, while the other zones
  land on the design. When the hold ends with the gate still waiting, the largest miss of the zones
  below the band is written to `target_shortfall_c` (firing stats, the run record, and the status answer as `target_shortfall_c` with `finish_short`; the page and the LCD tell it, see `docs/WEB_STATUS_KEYS.md`)
  and the run-level `finish_short_run` is set (status `finish_short`, the adaptive-tune exclusion);
  no per-zone finish-short latch is set. A 0-minute witness peak dwell follows the same rule: it ends
  when the median zone arrives instead of when every zone has. Too-hot restarts still add heat work
  the forecast ignores. Every other segment (bisque, anneal, plain ramp/hold) keeps the all-zones
  timer, EXCEPT (ARRGATE, `docs/sim/ARRGATE_STUDY.md`) the peak hold of a firing without placed sets: while the gate waits, the hold also ends when the median zone has the plan's heat work to the end of the hold (`exec_hold_heat_tick`, `hh_heat_end(ex, true, over)`), but only after 75 percent of the programmed hold since the median zone arrived or when the median zone is 0.20 cone over the plan, and only with an equal miss (the hottest zone at least as far over the plan as the coldest is short, or +0.30 over) (coordinator 2026-12-28, owner to confirm; `docs/sim/PEAKWAIT_STUDY.md` amendment ARRGATE). A zone 0.35 cone or more short is named by `arrival_gate_peak_end` (one owner of the flag); with none that short the user is told nothing. The preview says "Hold timer is waiting for zones" when the gate is waiting. Display (2026-12-20): `/api/profile_exec` carries `witness.hold_clock` (0 none or not RUNNING, 1 hold timer stopped = the hold IS stretched, 2 timer running while the gate waits for a late zone = NOT stretched; `exec_hold_clock_state`). State 1 is reported whenever the run is RUNNING, dwelling on the witness segment, and the ramp lock holds the dwell (a zone more than the band below the peak freezes the timer), whether or not the arrival gate waits (after resume, on a step peak's first ticks, with the gate budget used up); it is also reported when the gate waits and the median zone has not arrived, and when the too-hot rule resets the timer (the dwell began above target+band and a zone is still above band, so the hold is not counting). State 2 needs the gate waiting, the median rule started, no ramp lock and no too-hot reset. `ramp_stretch_total_s` still counts the gate wait in both states (the adaptive-tune exclusion reads it), so the page says "The hold timer is running; a zone has not reached the peak yet and gets less than the full hold. The hold is not being stretched for it." in the run card (and in the lag banner, replacing its fixed ramp-lock sentence) for state 2, and keeps "Stretching: +X" for state 1 and the ramp lock.
  Known limitation (sec 4.4 forecast): the forecast treats a zone that is still climbing but not
  stalled as already holding at setpoint for the remaining minutes. The old gate compensated by
  extending the hold; the new rule does not, so a look taken mid-dwell overestimates the late zone's
  heat work (measured on size_3h_3z with the bottom element at 0.80 power, cone 10: that zone lands
  0.27 cone low at hold 10 and 0.39 low at hold 0, the others on target, against +0.8 to +1.4 over
  with the all-zones clock). A try of "treat a not-yet-arrived zone like a stalled zone for r_need" was built and removed (2026-12-20 review): the flag can only lengthen the shared hold, so arrived zones over-fire toward the guard cap; "stuck at its recent mean" is the most pessimistic model for a zone that is still climbing; the predicate had no hysteresis, no RUNNING gate and vanished when the gate budget ran out; and the sim emulated a different rule, so there was no evidence. A future version needs a RUNNING gate, hysteresis, a climb at the measured settle slope with "stuck" only when the projection does not arrive, and a harness with the look and hold solve that runs the real predicate (the tube study has none).
  Too-hot dwell wait (CL-03): it has no bound but the run cap, and a no-progress bound (30 min, 0.5 C) was prototyped and withdrawn on 2026-12-20. In the default configuration guard 4 ends a stalled too-hot wait first, as a fault: a zone above the band with heat off must fall 0.5 C per 600 s or guard 4 trips "heat off but temperature is not falling" within 600-1200 s, so a 30 min bound can never fire on a guard-watched zone.
- **Driving sets:** the sets observed this firing, or only the pinned set when one is pinned. A
  never-observed set does not drive. A driving set uses its offset in use.
- **Capping zones:** every relay-driving zone of the run plus every zone with a set (monitor-only
  included), active and not faulted. A capping zone's guard-cone forecast uses: its set's offset in
  use when that set was observed this firing (its own dT and trim); dT = min(`L_z`, 0) when its set is
  unobserved; dT = 0 (bare TC) when it has no set (decision 60: before any look, setless zones take the median of the learned zones' caps, and an unobserved learned set caps at `L_z` whenever it is unobserved). Pinning
  never relaxes a cap.
- **Rule.** `r_now` = remaining hold as scheduled (peak `dwell_min` - dwell elapsed, or the whole
  `dwell_min` before the peak dwell). A hold at or past its end is "nothing to correct" only while
  dwelling in the peak; a 0 min peak hold that has not started dwelling is correctable (WP2e 38).
  - `r_need` = max over driving sets of the smallest `r` with firing-cone `F_end(r) >= 1` (0 if
    already down);
  - `r_cap` = min over capping zones of the `r` at which the guard cone's `F_end` reaches the **guard limit**
    `min(1, F_guard_chart + 0.10)` (owner 2026-12-14, decisions 44 and 44a). `F_guard_chart` is the guard cone's F at the firing
    cone's chart point: the model temperature where the firing cone's F first reaches 1 on a pure ramp from 20 C at a FIXED
    60 C/hr (independent of the profile and zone: the kinetics fits extrapolate outside 15-150 C/hr and the limit would exceed 1
    there), dT 0, no hold (sec 9.3's criterion). One helper, `witness_guard_limit_f(firing, guard)`, computed once per cone set,
    serves every use below. 1 s re-integration: 0.633 for firing cone 6 / guard 7 (guard F 0.533 at the chart point), 0.745
    for cone 7, 0.845 / 0.861 for cones 1 / 2; the range over cones 018 to 13 is 0.13 (cone 06) to 0.86 (cone 2). Room for
    extra hold is the tightest for cones 1/2, 012, 8, 10, 11 and 6 (3-5 min) and the largest for the cones 06 to 04 (13-31 min). The guard cone state "Down" (F >= 1, sec 3.2) and eligibility (decision 18) are unchanged;
  - Decision 47: a capping zone **without a set** uses the **median** of the observed sets' offsets (zones ok;
    two sets: their mean; a set observed only all-Upright is not observed) as its guard-cone dT, not the bare TC; none observed: bare TC. Hold solve and trim guard paths.
  - Decision 56: before any set is observed this firing, a set whose zone has a learned offset (`has_learned`, including `L_z` = 0) drives at dT = `L_z` (shortening
    still waits for every set under `observe_all`); the cap of an unobserved learned set is `L_z` whenever that set is unobserved, also after other sets are observed (decision 60, with the decay of 61; the trim guard paths inherit it); without `has_learned` it stays min(`L_z`, 0).
  - Decision 49: whenever witness-added minutes exist (dwell above the **scheduled hold**, an explicit input
    `scheduled_dwell_min` that the executor record owns; unset or <= 0 never withdraws) and `r_cap < r_now`, a re-observation
    **withdraws** them: the new dwell is at most max(scheduled hold, min(current dwell, floor(elapsed + r_cap))), a ceiling
    applied after the normal path whatever `r_need` is, so observe_all, trim-first and the half-hold limit cannot keep added
    minutes over the cap; never below the scheduled hold;
  - Reading 57: the decision-49 ceiling also binds the Trim and Trim + hold plans (`witness_withdraw_ceiling`). Under the Trim plan the
    remaining hold is the cut hold (`n - elapsed`) BEFORE the trims are sized, so the trims, and `meets`, are judged at the hold that
    will exist (a Trim that reaches F = 1 only on the uncut hold is invalid); the guard checks stay on the current (longer) schedule
    (never looser). The trim and Trim + hold guard checks use the midpoint offset with the neighbour rise; the cautious cap (52)
    applies to the hold solve only, as the owner scoped it. Before any set is observed (decision 56's learned-offset driver only) the Trim
    and Trim + hold plans are invalid and Hold is recommended: trims rebalance zones from observed cones;
  - Decision 52: `r_cap` uses the cautious offsets (`witness_zone_cap_dt_cautious`: min(`dt_cap`, `dt_in_use`) for an observed set,
    the median of those for a setless zone); `r_need`, the trims and the learning keep the midpoint;
  - Decision 61: in `r_cap` only, a positive cap offset is forecast at `WITNESS_GUARD_LAG_DECAY` (0.40 since decision 63; 1/3 in 61) of itself over the peak dwell (the remaining
    trim slew and hold; `witness_hold_min_to_f_decayed`); the "now" part and a remaining ramp portion keep the full offset, negative offsets
    are unchanged (the lag keeps falling during a hold, so a constant cumulative offset over-forecasts the cone lag and over-fires);
  - Decision 60: before the first look (no observed set, the learned-start solve, decision 62) an unobserved learned set caps at `L_z`, and a setless
    zone at the median of the learned zones' caps (none: bare thermocouple); once any set is observed the observed median (47) rules again;
  - lengthening (`r_need > r_now`): `r = min(r_need, max(r_cap, r_now), r_now + 45, r_now +
    headroom)` (decisions 53 and 59: one correction adds at most 45 min, `limited_by` `add_max` (was 30 / `add_30`); a later look can add more; shortening keeps 60); the cap limits added time only, it never cuts the scheduled hold;
  - shortening (`r_need < r_now`): only when every driving set is ahead (its own smallest `r` is
    below `r_now`, which `r_need < r_now` already implies) and, with more than one set
    and none pinned, every placed set has been observed this firing (else `note_code:"observe_all"`,
    no change); while any driving set that is ahead sits beside a positively trimmed zone, the plans
    reduce that trim instead (sec 4.8) and the hold is not shortened in the same apply;
    `r = max(r_need, r_now * 0.5, r_now - 60)`;
  - new `dwell_min` = ceil(dwell elapsed in min + `r`) (a lengthening at the guard cap rounds DOWN: floor(elapsed + `r_cap`), never below the old hold; `r_cap` is the guard-limit hold above), then clamped to old `dwell_min` +-60, to at
    least ceil(dwell elapsed) and to at most `PROFILE_DWELL_MIN_MAX` (1440), and a lengthening to at most old + headroom. A change of under 3 min
    is "no change" (record only). The clamp after rounding keeps the result inside the diff check.
  - `limited_by` names the bound that bound (`guard_cap`, `add_max`, `corr_60`, `firing_120`, `half`,
    `elapsed`, `dwell_max`, `none`), and the preview adds "cones may still be under-fired" (the plan's
    `meets` flag is false: it does not reach F = 1 on every driving set; the plan is still valid, WP2e 36) or
    "observe again before the hold ends". When `r_need > r_cap` it names both zones ("Zone 2 needs 25
    more min, but zone 1's guard cone would go down after 12 min."); unpinned sets forecast to end
    short are named too.
- **Idempotence:** each computation forecasts against the working copy, which holds earlier
  corrections, so repeating an observation lands in the deadband.
- **Phase:** before the peak segment, allowed above the 100 C gate (the future peak dwell is
  editable); peak ramp and peak dwell, allowed (pickup keeps the elapsed time because it resets a
  dwell only when `target_c` changed, `profile_live_pickup_dwell_target_changed()`); a 0 min peak hold
  is observed during the final ramp; after the peak, refused. Lowering `dwell_min` to the elapsed time
  completes the dwell on the next tick and the schedule continues, cooling segments included.

### 4.5 One mutation path: the live-edit apply core

`drivers/ui/ui_edit_firing_apply.c` (pre-WP4 name; the names in this paragraph are pre-WP4) is the LVGL-free core of the LCD "Edit firing" page:
`edit_firing_load(profile_t *out, edit_firing_ctx_t *ctx)` (working copy or origin, generation read
first) and `edit_firing_apply(const profile_t *candidate, edit_firing_ctx_t *ctx, char *err, size_t
err_cap)` (range check `edit_firing_fields_in_range()`, `profiles_validate_candidate(HARD)`,
`live_edit_check_window()` against the origin, **fork only after every check passed**, generation
compare-and-save). Host-tested by `test_ui_edit_firing_apply.c`.

**Decision: the witness route uses that core; no new profile-writing code.** WP4 moves it to
`drivers/http/live_edit_apply.c/.h`, renaming the `edit_firing_` prefix to `live_edit_` (functions,
types, constants: `live_edit_load()`, `live_edit_apply()`, `live_edit_ctx_t`, ...; `edit_firing_step`
and the LCD-only stepping helpers move with it unchanged in behaviour), no behaviour change. Every
reference moves with it:
- `drivers/CMakeLists.txt:190` (source list);
- `test/build_host_tests.ps1` (the `ui_edit_firing_apply` exe block and its count comment), test
  renamed `test_live_edit_apply.c`;
- `tools/check_lcd_admin_gates.ps1`: the deny identifier `edit_firing_apply` becomes
  `live_edit_apply`; the two `<global>` sink rows for the moved files are kept: the sink loop also scans
  `drivers/http/live_edit_apply.c/.h` through a separate `$sinkExtraFiles` list (not `$uiAll`); the `ui_page_edit_firing.c` / `apply_live_gated` row stays with the new name;
- `tools/check_persist_scratch_malloc_caps.ps1:94` path;
- `ui_page_edit_firing.c` include; comments in `drivers/persist/live_profile.c:88` and
  `tools/PcTools/src/kilnctrl/bench_test/cases_lcd.py` (LCD-22);
- `docs/KNOWN_ISSUES.md` LU-03 and RW-04 citations (audit docs under `docs/audits/` stay as history).
A path-keyed check that loses its file passes silently, so each changed check is negtested.

**Witness apply:** `live_edit_load()` -> set the peak `dwell_min` and/or `zone_trim_c[]`/`trim_seg`
-> `witness_candidate_diff_ok(working, candidate, witness_seg, elapsed_min)` (byte-equal except those
fields; |dwell change| <= 60 and new `dwell_min` >= ceil(elapsed); trim step <= 10 C, |trim| <= 25 C,
`trim_seg` only `witness_seg`) -> `live_edit_apply()`. A record-only or anchoring apply never calls
the core, so it never forks. Executor pickup re-validation stays the final gate; a pickup refusal is
shown from the live status (`has_refusal` for that generation), as the LCD page does.

### 4.6 Dwell credit

Since HOLD60-COLD (`docs/sim/HOLD60_STUDY.md`) no segment of any firing spends dwell credit; the rule below, for the
witness segment alone, still stands and is now covered by the general one.

Once sets are placed, ramp-assist dwell credit is not spent on `witness_seg` (it would count approach
heat work twice, and a record-only "no change" says the scheduled hold is right).
`s_exec.witness_seg` (0xFF = none) is set through an executor API under the lock at setup, stays set
for the run, and is cleared at run start; for that segment `total_spend_s` is forced to 0 and a
credited end already in progress moves back to nominal. Suppression can only lengthen a hold. Stretch
is unaffected.

### 4.7 Stall finish-short

Corrections are allowed while latched. The latch lasts for the remaining dwell, so a lengthening keeps
guard 1 relaxed on that zone for at most the caps; a shortening ends it sooner. Its clear conditions
(drop over 10 C, duty under 0.5, segment change), guards 2 and 7 and all Pico guards are unchanged.
The firing-cone forecast (never a guard cone) uses the stalled temperature (sec 4.4), when the zone is finish-short latched or the executor's EA C3 stall detector (`profile_executor_internal.h`) flags it; WP7 sets `witness_zone_in_t.stalled` from either. The preview says "Kiln is holding at 1205 C,
below the 1222 C target; the time is computed at that temperature."

### 4.8 Per-zone peak trim

When one set is behind and others are on track, a longer hold over-fires the zones already done;
raising only the cold zone's setpoint (or lowering a hot one) evens heat work out instead.

**Storage: in the profile.** `profile_t` gains, tail-appended, `float
zone_trim_c[MAX31856_CHANNEL_COUNT]` and `uint8_t trim_seg` (0xFF = none); `PROFILE_VERSION` 4 -> 5
(`drivers/http/profiles_http.c`), migration default all 0 and 0xFF (today's behaviour exactly). Trims
are written into the forked working copy through the same core, so the running-firing zone-config
refusal (409) is untouched. Trims are deltas on the shared schedule (`kcUnit` `'delta'`).

**Other writers must not drop or invent trims.** `profiles_parse_profile_fields()`
(`drivers/http/profiles_edit_http.c:40`) writes only fields it knows, and the live-edit POST candidate
is an unzeroed `heap_caps_malloc` (`drivers/http/profiles_live_http.c:469`). The candidate is zeroed
first, the parser sets every field explicitly, and trims are carried from the stored copy unless the
request carries `clear_trims=1`. The v4 -> v5 step follows `docs/CONFIG_MIGRATION_CHAIN.md` and
passes `tools/check_config_migration_steps.ps1`. Stale saved trims: sec 11 Q1 (the plan is written
for answer (a)).

**Executor: per-zone setpoint.** `zone_runtime_t` gains `trim_applied_c`. It moves towards the
profile's `zone_trim_c[z]` only while the executor is **dwelling** in `trim_seg`, and back to 0 after
leaving it, at the slew rate min(peak segment ramp rate, or 60 C/hr when that is 0; the zone's
approach-rate cap when set), so no zone setpoint ever steps and the trim never adds to a ramp's climb.
`zone_commanded_setpoint_c()` (`drivers/control/profile_executor_pid_tick.c:43`) returns today's value
plus `trim_applied_c`. Every direct read of `s_exec.target_c` / `ex->target_c` in `drivers/control/`
is audited in WP6a as "shared on purpose" or "via the resolver" (the audit list is committed in the
WP). Per zone, the resolver feeds:
- PID setpoint and feedforward. `zone_coupling_solve_hold()` takes one scalar `setpoint_c`
  (`zone_coupling_solve.c:314`) and the feedforward neighbour term compares each neighbour with the
  caller's setpoint (`profile_executor_feedforward.c:451-458`, `:527`); WP6a passes a per-zone
  setpoint array and compares each neighbour with its own setpoint.
- The too-hot dwell restart (`ramp_assist_zones_above_band()`): each zone against its own setpoint.
- Setpoint-relative guards (guard 1 rise demand, finish-short reference), firing-stats error,
  adaptive-tune error, the zone card setpoint ("1228 C (+6)").
- Arrival gate and `target_reached`: each zone against min(shared target, own setpoint), so a
  positive trim never delays the hold timer and a negative one neither holds it forever nor latches
  finish-short.
- Pico link: each zone record's `setpoint_c` (`drivers/safety/safety_link_frames.c:733`, today the
  shared target for every active zone) carries the zone's own setpoint (sec 8).
- Unchanged: the shared setpoint's ramp-lock advance (each zone's band is measured against its own
  setpoint), zone `max_temp_c`, guard 5, every Pico ceiling and guard.

**Bounds** (pure code; the diff check; and `profiles_validate_candidate(HARD)` for any profile):
- per correction |step| <= 10 C per zone; |`zone_trim_c[z]`| <= 25 C; values in 0.5 C steps;
- `target_c + zone_trim_c[z] <= max_temp_c(z) - 10 C` (HARD refuses it like any target over the
  ceiling); near the top of a kiln's range this binds often and the preview names it;
- with `cross_zone_max_delta_c` > 0: predicted spread `max_z(mean_z + dtrim_z) - min_z(mean_z +
  dtrim_z)` over heating zones <= `cross_zone_max_delta_c` - 5 C, where `dtrim_z` = new trim -
  `trim_applied_c`;
- only relay-driving zones in `zone_mask`; never a monitor-only zone;
- no positive trim when the zone's finish-short latch is set or its recent mean duty is >= 0.85
  ("Zone 2 is near full power and cannot go hotter. Longer hold only."); with `ff_k_dc` > 0 also
  `mean duty + trim/ff_k_dc <= 0.95`;
- only on `witness_seg`, while it is running or still to come.

**Plans.** The solver builds up to three and returns every plan that meets its bounds:
- **Hold** (sec 4.4). Valid whenever the guard check on its final integer hold passes, also when capped
  or inside the deadband; `meets` tells whether it reaches F = 1 on every driving set. Trim + hold
  likewise: valid when it changes a trim and obeys the guards; `meets` as above.
- **Trim**: per driving set behind, the smallest trim (0.5 C steps) that brings its firing cone down
  within `r_now` (the trim slew forecast as a ramp); plus, when the Hold plan is capped by a hot
  relay-driving zone, the smallest negative trim on that zone that removes the cap. A driving set that is
  **ahead** and whose own guard cone is forecast at or above the guard limit on the current schedule gets a negative trim
  even when it caps nothing: the first value down in 0.5 C steps that brings the guard below the limit with its
  firing cone still at F >= 1, else the lowest value that keeps the firing cone at F >= 1 (WP2e 41). Hold unchanged.
- **Trim + hold**: trims at their bounds, then the Hold rule for the rest.
Every plan obeys the guard cap: each capping zone's guard F at the final integer hold is below the guard limit of
sec 4.4 (`F_guard_chart + 0.10`, decision 44), or was already at or above it on the current schedule and is not worse;
the neighbour-rise cap and C7 use the same limit ("below 1" above reads "below the guard limit"). For neighbour forecasts a trim `t` on zone z raises neighbour j by
`g_jz * t`, `g_jz = coupling(j)[z] / ff_k_dc(z)` clamped to [0, 1], or 0.5 when unidentified (a
controlled neighbour usually rises less, so this is conservative).
**Recommended:** a plan that meets every driving set beats one that does not (WP2e 36); among those, or
among all valid plans when none meets, the order is: Trim when it meets every driving set and at least one other set or capping zone is
forecast down on the current schedule (the problem is spread, not time); Hold when the driving sets'
dT spread is under 5 C or no trim is allowed; Trim + hold otherwise.

**Shortening with trims.** When a positively trimmed zone's set is ahead, the plans reduce that trim
(by at most 10 C, to the amount still needed, at least to 0) before any shortening is offered.

**Learning** is unaffected: the learned offset is cones versus the zone's TC, and the TC already sees
the trim. Learned offsets never create a trim.

**End of firing and storage.** Save as / Overwrite keep the trims (owner); the prompt line names them.
All profile codecs move to v5 together: firmware NVS/cfg codecs and migration, JSON parse/emit,
export/import, backup profiles section, and the PcTools tools (`profiles.py`,
`profile_edit_http_client.py`, `profile_live_http_client.py`). Old exports and backups import with
zero trims. The LCD shows nothing new; its Edit firing apply keeps the trims byte for byte
(`live_edit_fields_in_range()` and the window check learn the two fields).

---

## 5. API

### 5.1 `GET /api/profile_exec` (OPEN): run-level `witness` object

Omitted until a firing has run since boot. Example (cones in order guide, firing, guard):

```json
"witness": {
  "eligible": true, "reason": null,
  "zones_ok": [0, 1, 2], "control": null,
  "cone_set": ["5", "6", "7"], "cone_set_now": "6",
  "peak_segment": 4, "net_min": 8, "added_min": 8, "headroom_min": 112, "seq": 2,
  "hot_start": false, "trims_c": [0.0, 6.0, 0.0],
  "sets": [
    {"zone": 1, "ok": true, "reason": null, "anchored": true,
     "offset_c": 14.3, "offset_src": "obs",
     "half_in_s": 180, "down_in_s": 840,
     "learned_c": 7.0, "learned_n": 5, "learned_undo": true,
     "cones": [ {"f": 1.912, "state": 3, "bend": 912},
                {"f": 0.646, "state": 1, "bend": 730},
                {"f": 0.212, "state": 0, "bend": 0} ],
     "obs_n": 1,
     "last_obs": {"uptime_s": 41230, "states": [3, 1, 0], "dt_c": 14.3, "ramp": false}}
  ]
}
```

- Before setup: `"sets": []`, `"eligible": false`, `"reason": "no_set"`, `cone_set` = the current
  forecast-closest set. After setup `cone_set` is frozen and `cone_set_now` is the firing cone the
  schedule now aims at (differs only after an Edit firing).
- `control`: null (all sets) or the pinned zone. `zones_ok`: zones setup may offer.
- `offset_src`: `obs` or `learned`. `reason` (run level or per set) is a sec 4.2 `error_code` or
  `cone_range`/`no_set`, so the icon can say why it is read-only.
- Unanchored set after a hot start: `anchored` false, `cones` omitted, icon "?".
- `half_in_s`/`down_in_s`: forecast seconds until the firing cone reaches Half / Down on the current
  schedule at the offset in use (0 if already there, null if not reached).
- `trims_c`: the running profile's per-zone trims; each `zones[]` entry's setpoint reports the zone's
  own setpoint.
- Temperatures in C. Worst case (three sets, all fields) is added to `dashboard_json.c`'s buffer
  budget (WP7 measures).

### 5.2 `POST /api/profile/live/witness` (ADMIN, one route)

```
action=setup          zones=<n>[,<n>...]  control=all|<n>                      bumps seq
action=preview        obs=<zone>:<g>,<f>,<u>[;...]  seq=<n>
action=apply          obs=...  plan=hold|trim|trim_hold  seq=<n>  gen=<n>  expect_dwell_min=<n>
                      expect_trims=<t0>,<t1>,<t2>  learn_big=0|1
action=learn_undo     zone=<n>
action=reset_learned  zone=<n>|all
```

States `<g>,<f>,<u>` are 0..3 (sec 3.2). `expect_trims` has one value per zone.

- **setup** stores the sets and pinned zone in the witness record, freezes the cone set and
  `witness_seg`, sets `s_exec.witness_seg` (sec 4.6), bumps `seq`. Allowed again later (Change sets);
  re-setup recomputes the cone set and `witness_seg` and keeps observations only for sets whose zone
  stays. No cone parameter.
- **preview** has no side effects. Returns `{ok, blocked, change, direction, segment, target_c,
  dwell_old_min, dwell_new_min, end_shift_min, plans:[{plan, recommended, dwell_new_min, trims_c,
  limited_by}], driving_zone, capping_zone, hold_c, finish_short, anchoring, arrival_waiting,
  sets:[{zone, dt_c, ramp, weight, guard_f_end, firing_f_end, learn_from_c, learn_to_c, learn_big,
  far}], seq, gen, note_code}`. `weight` is 1 (hold) or 0.5 (ramp-time: soft step 1.5 C). **No
  sentences and no unit text from the server:** numbers in C, messages as codes; JS builds the
  sentence in the selected unit.
- **apply** recomputes and never trusts preview numbers: a recomputed `dwell_new_min` more than 1 min
  from `expect_dwell_min`, or a trim more than 0.5 C from `expect_trims`, is 409 `stale`. Only the
  chosen `plan` is applied (`plan` is ignored for record-only and anchoring applies). It records the
  observations, updates the offsets in use, and re-evaluates each observed zone's learning step
  (sec 7.1) change or not; `learn_big=1` (sent only after the second confirm) lets the step pass the
  soft limits. Answer as preview plus `applied`, `gen`, `saved` (learned offsets persisted).
- **learn_undo** restores a zone's learned offset to its value before the last change (one level);
  **reset_learned** clears it. Both take effect at once for sets not yet observed this firing.
- Refusals: `{"ok":false,"error":"...","error_code":"..."}` plus numbers as fields, like the other
  live-edit routes. `LIVE_GEN_STALE_MSG` moves from `profiles_live_http.c` to
  `profiles_http_internal.h` so both routes share it.
- Handler in a new `drivers/http/profiles_live_witness_http.c`, registered with the other live
  routes; `route_tier_table.h` ADMIN row in the same change; `check_route_tier_coverage.ps1` and
  `check_uri_handler_cap.ps1` pass.
- Concurrency: a second admin, the `/live_profile` page or the LCD Edit firing page saving in between
  moves the generation; the next save on the other side gets the existing stale refusal.

---

## 6. Web UI (`main_page.html`)

- **Placement.** `#chartMeta` becomes a flex row with `<button id="witnessConeIcon" type="button"
  hidden aria-label="...">` on the right, visible while `witness` is present; one button holds every
  set (one tap target, at least 44 px high). Below 400 px width it moves to its own line under the
  legend. Theme variables only.
- **Icon.** Per set a 3-cone group (about 40x44 px) with its zone label ("Z2") beneath; up to 3
  groups side by side; the pinned set outlined. Each cone's upper part rotates by sec 3.2's angle
  mapping. No set placed or unanchored: neutral group with "?". Last observation: a dot per cone,
  filled when it matched the prediction. Cone numbers appear in the dialog via `hwConeLabel()`, not
  under the groups. `aria-label` e.g. "Estimated cones 5, 6, 7. Zone 2: down, half, upright."
- **Dialog.** The existing popup pattern (`#feasPopupOverlay` / `.pid-popup` with `kcModalStack`).
  Setup step and observation step as in sec 2 (cone drawings to Orton's definition; fits 360 px).
  Apply is enabled only by a fresh preview; a change of `seq` or live generation in the polled status
  clears it ("The estimate changed. Review again."). Apply opens `kcConfirm()` with the chosen plan's
  sentence, then the soft-limit confirm when any set has `learn_big` (defaulting to No when `far`);
  declining sends `learn_big=0`. Multiple plans are radio choices, recommended preselected and
  labelled. Ramp-time observations show "counts half for learning (taken while heating)". A refusal
  is shown escaped and clears the preview.
- **Trims elsewhere.** Zone cards show "1228 C (+6)". The live-edit page and the profile view show a
  profile's trims read-only with a "Clear trims" action (sends `clear_trims=1`); trims are created
  only by the witness dialog.
- **Units.** Every sentence with a temperature is built in JS: absolute values via `kcUnit.fmt(v, d,
  'abs')`, `dt_c`, offsets and trims via `'delta'` ("+6" C is "+11" F). No temperature inputs.
- **Auth.** Setup and record controls render only for `window.kcSessionRole === 'admin'`; the ADMIN
  route tier is the real gate.
- Checks that apply: `check_no_native_dialogs_in_ui.ps1`, every server string through
  `window.kcEscapeHtml` (`check_html_escape_helpers.ps1`), `check_no_bench_text_in_ui.ps1`.
- **LCD: no change.**

---

## 7. Persistence and logging

- **Witness record** (in `s_exec`, PSRAM): frozen cone set and its generation, cached forecast-closest
  cone, pinned zone, `hot_start`, headroom, `witness_seg`, per set (zone, anchored flag and `t_x`,
  offset in use and source, observed-this-firing flag, observation count, last observation), per zone
  `L_z0`, `net_min`, `added_min`, `seq`. Reset at run start; readable after the run until the next
  start. An ESP reboot ends a firing (`run_state.h`: no auto-resume across an ESP reboot), so RAM is
  enough. Executor API (under the lock, copies only): `profile_executor_witness_snapshot()`,
  `profile_executor_witness_setup()`, `profile_executor_witness_record()` (observations, offsets,
  anchors, counters after a confirmed apply).
- **Recent mean duty:** a 300 s per-zone duty mean kept next to `settle_ring` (same ten 30 s buckets,
  ticked in `arrival_settle_tick()`).
- **Profile change:** the live-edit working copy and its `live_edit_v1` record, as every live edit.
- **Event log** (`drivers/persist/event_log.h`, FIRING source; codes 0-6 are taken; note field is 16
  bytes, so notes stay at most 15 characters):
  - `EVENT_CODE_FIRING_WITNESS = 7`: one per observed set per apply (record-only and anchoring
    included), `zone` = set zone, `arg = (new_dwell_min << 16) | old_dwell_min`, note `<cone>
    <g><f><u> <dT>[r]`, e.g. `6 310 +14.3`, `05H 320 -4.0r` (r = ramp-time); anchoring
    `6 310 a34` (`t_x` in min). Cone labels shortened: `05HALF` -> `05H`, `5HALF` -> `5H`.
  - `EVENT_CODE_FIRING_WITNESS_LEARN = 8`: per learned-offset change, `arg` = new offset in 0.1 C,
    note `z2 +3.0 n5`, `z2 +9.0 big`, `z2 undo`, `z2 reset`, `z2 cal` (cleared by invalidation).
  - `EVENT_CODE_FIRING_WITNESS_TRIM = 9`: per zone trim change, `arg` = new trim in 0.1 C, note
    `seg4 +6.0`.
  - `tools/PcTools/src/kilnctrl/event_log_decoder.py` learns all three.
- **Firing trace and firing-history blob: unchanged.**

### 7.1 Learned offset

- **What:** per zone, `L_z` in C (positive: cones behind the TC estimate), a count `n_z`, and the
  previous value for one-level undo.
- **Use:** a set not yet observed this firing predicts `F_c(L_z)` ("includes learned offset +6 C (5
  observations)"). Predictions and caps (sec 4.4; decision 60 lets an unobserved learned set cap at `L_z`); decision 56 (owner 2026-12-14): before any look the planned
  hold is adjusted by it (within the guard cap and 45 min per correction, decision 59; the unobserved learned set caps at `L_z`, decision 60), still confirmed by the user like any apply; looks refine it.
  It drives only on the caller's single learned-start solve (`learned_start`, decision 62; WP7 sets it once per firing).
- **Update, one step per zone per firing:** on every confirmed non-anchoring apply that observed the
  zone, `L_z = L_z0 + clamp(D - L_z0)`, with `D` the learning target of the latest observation
  (sec 4.3) and `L_z0` the value at run start; `D` (the midpoint, decision 48) comes from the intersection of this firing's widened
  intervals for the zone, else the latest one (`witness_learn_target_from_intervals`, WP2e 42). **WP7/WP9
  caller note:** the record keeps every observation's widened `[dt_lo, dt_hi]` per zone for the firing
  (cleared at run start) and passes them all; an all-Upright (`look_again`) observation is neither recorded here nor applied: its learning target is NaN, so `witness_learn_step` changes nothing (a caller that fed `L_z0` would undo an earlier step of this firing and loosen an unobserved set's cap). So repeated identical applies (two browsers) cannot
  walk it. Clamp, the **soft limits**: |step| <= 3 C (1.5 C when the latest observation was
  ramp-time) and |`L_z`| <= max(25 C, |`L_z0`|); `learn_big=1` lifts both; the **hard limit** |`L_z`| <= 50 C is
  never passed. `n_z` += 1 once per firing (first update). Persisted on each change.
- **Route notes (WP9, no code change here):** every apply steps from `L_z0`, so a later apply in the same firing without `learn_big` drops a confirmed big step back to 3 C and raises `exceeds_soft` again even when the hard-limited result equals the current `L_z`. Undo, `reset_learned` and invalidation mid-firing must also reset `L_z0`, or the next apply overwrites them. The confirm wording uses the current `L_z` -> hard-limited result.
- **Misread protection:** contradiction, order and 50 C refusals learn nothing; the soft step keeps
  a misread small unless the user confirms a big step; `far` is set when |D - `L_z`| > 15 C and
  `n_z` >= 2, and then the big-step confirm defaults to No; one-level Undo recovers a misread noticed
  later.
- **Invalidation:** a change to a zone's thermocouple assignment, TC type, calibration offset or sheath lag-compensation tau (`tc_lag_comp.c`) clears that zone's `L_z` and logs `zX cal`.
  Zone writes are refused while running, so this happens between firings; WP8 hooks the zone-config
  save path and compares old and new per zone.
- **Store:** `drivers/persist/witness_offsets_store.c/.h`, one small versioned cfg-only file
  (`WITNESS_OFFSETS_FILE_PATH`), written with `pref_cfg_fs_commit()` as `ct_verify_store_save()`
  does, from the httpd handler, never under `s_exec.lock`; validated on read (bad file = no offsets,
  logged). A failed write keeps the RAM value for this firing and the apply answer says `saved:false`
  ("Learned offset not saved"). Added to `kKilnScopeFiles` in `kiln_scope_cfg_files.c`.
- **Backup:** top-level `witness_offsets` in `drivers/http/backup_export.c` / `backup_import.c` (per
  zone `l`, `n`); import refuses values over the 50 C hard limit.

---

### 7.2 "Zone far from its neighbours: check its thermocouple" (witness_tc)

A zone whose thermocouple reads high (Type K ageing, a sheath) shows cones far BEHIND its neighbours (under-fired); one that reads low shows them AHEAD (over-fired). The witness cannot fix either within a firing (T8 grid) and learning the offset into control was measured harmful, so the answer is a warning, in both directions, never a correction by itself. Decision 68 (min2): the witness_tc flags now drive the Trim + hold solve (odd latch, relief, lower-bound driver, wider step); the flag still never changes a schedule. Pure function `witness_tc_suspect()` in `witness_tc.c/.h` (tests `test_witness_tc.c`).

**No sentence from the server (sec 6).** The function and WP7 emit data only: `tc_suspect: [{zone, excess_c, reason}]` with `reason` one of `behind`, `ahead`, `behind_at_least` (all-Upright lower bound), `learned_behind`, `learned_ahead`, and `zones_differ_c` when only two zones bend. The page builds the sentence with the selected C/F unit (`kcUnit` delta, never a Celsius number in a string from the firmware): "Zone N cones are far behind its neighbours (about X): check its thermocouple. Cones may be under-fired." / "... far ahead ...: ... Cones may be over-fired." / "at least X" for `behind_at_least`.

Input per zone, THIS look only (WP7 marks a set only when it was observed at this apply; a zone not observed at this apply is `NONE`, however it answered earlier): `BENT` with `dt = dt_new` (the offset in use, the midpoint), or `UPRIGHT_LB` (look_again) with `dt = dt_lo` (finite). An IMPLAUSIBLE (> 50 C, 400) refusal is not dropped: WP7 evaluates `witness_tc` on it as well and passes its finite interval end (or `dt_new`) the same way so a thermocouple 50 C or more off still warns (unit test). Rules, zone z flagged when any of:
1. **Behind / ahead:** with at least THREE bending zones, z's offset is >= TH above (BEHIND) or >= TH below (AHEAD) the median of ALL bending zones, z included. (Excluding z made two healthy zones the "odd ones" when a third read low: a median of the other two is their mean.) With exactly two bending zones no zone can be named: `zones_differ` and `differ_c` are set when they differ by >= TH. An even split (half or more of the observed zones flagged, e.g. {0,0,20,20}) also names nobody: `zones_differ` with the spread, every per-zone flag of that look withdrawn.
   **AHEAD against a lower bound:** the all-Upright zones enter the median at their `dt_lo` (the median is monotone, so the true median is at least that); a bending zone with (lower-bound median - its dt) >= TH is AHEAD. It needs three observed zones, at least one Upright, so a low reader beside Upright neighbours is still caught (the mirror of rule 2).
2. **All-Upright (behind, a lower bound):** needs at least two bending zones; z's `dt_lo` is >= TH/2 above the LARGEST bending offset (the floor keeps the excess > 0; the maximum, not the median, keeps a lone low-reading bending zone from flagging its healthy Upright neighbours).
3. **Learned:** `L_z` is >= TH above or below the median of all zones' `L` (zones with n >= 1, at least three of them) and `n_z >= 2`. A heavy (slow) zone looks "behind" in every firing, so once learned it raises this warning every firing; that is true (its cones are behind) but the cause is not the thermocouple.

`WITNESS_TC_SUSPECT_TH_C = 10`; a threshold that is not > 0 (or NaN) flags nothing. The output keeps one excess per direction (`excess_behind_c`, `excess_ahead_c`). Gates (`sim_witness`, TH 10): no healthy cell flags any zone (W7s, W15s, the T8 / T8L 0 C cells) AND the comparator is present (looks with >= 3 bending zones > 0, so a single-set grid cannot pass vacuously), the T8 / T8L grids have 20 C+ cells, no wrong zone or direction in them, and the faulty zone found in >= 85 % of them. The run record latches the flags across the firing (OR of the reasons, the largest excess per zone and direction) for the run summary; the look answer shows the current output only. This is what `tc_tally` scores (any look). Twin (no-look) runs are not cells of the distribution.

Measured (`sim_witness`, one "tc-suspect" line per grid; cells where the faulty zone was flagged in the right direction on any look, THIS-look marking; truth zone = furthest from the median of all placed TCs; wrong = any other flag), TH 6 / 8 / 10 / 12 / 15:

| Grid, cells | Faulty zone flagged | Any wrong flag |
|---|---|---|
| T8, T8+ @C, TC high 20/30 C (120 each) | 112 / 112 / 112 / 112 / 112 | 0 |
| T8 @L (120) | 108 / 108 / 106 / 106 / 104 | 2 at TH 6, else 0 |
| T8+ @L (120) | 108 / 108 / 108 / 108 / 104 | 2 at TH 6, else 0 |
| T8L @C, TC LOW 20/30 C (120) | 112 / 112 / 112 / 110 / 110 | 0 |
| T8L @L (120), with the AHEAD lower-bound path | 112 / 112 / 112 / 112 / 112 | 0 |
| T8 @C / @L, 10 C cells (60), high | 56 / 46 / 40 / 19 / 6 and 53 / 44 / 35 / 22 / 10 | 0 (1 at TH 6 @L) |
| T8L @C / @L, 10 C cells (60), low | 56 / 56 / 48 / 20 / 6 and 56 / 46 / 40 / 17 / 2 | 0 |
| healthy: T8 / T8L 0 C cells (60 each), W7s, W15s (three sets, 60 each, both nodes) | 0 | 1 cell at TH 6 (@L, T8 / T8+ / T8L), else 0 |
| W7, W7+, W15, W15+, W2, W3, LRISK, W10 (one set: no comparator) | 0 | 0 |
| T8H heavy middle zone, no TC offset (180), report only | 0 | 36 / 16 / 11 / 6 / 0 |

At TH 10 the faulty zone is found in 93 % of the cone-node cells and 88 to 90 % (behind) or 93 % (ahead) of the load-node cells, and no healthy cell is flagged on the gated grids. The misses are cells where fewer than three sets bend at any look (or two bend and one is Upright). T8H is not a healthy grid for this purpose: the heavy zone really is behind, so the flag is true and only its cause is a guess. The page wording must say "relative to its neighbours" and not claim the named zone's thermocouple is certainly at fault: with three thermocouples the detection is relative, and a faulty neighbour reads as the odd one out the other way round. The learned rule is not exercised by the sim (its learning sweeps place one set); unit tests only. The single@C healthy row: 0 of 57 cells flagged after the TH/2 floor (it was 1 with the first all-Upright rule, which flagged at excess 0).

**Open finding for the trim / cap owner (T8L @L, report only, not gated):** with a TC that reads low the zone really runs hot and the grid over-fires in 103 cells (max guard excess +0.731, what the AHEAD warning is for). The no-look twin comparison shows two cells where the looks leave the guard excess marginally above the no-look twin: v1 and v5, load 3.0, rate 60, hold 30, ramp observation, +0.009 and +0.011 (twin -0.27); a marginal cap overrun of the trim / cap logic, not a TC-suspect matter.

Surfacing duty (WP7 / WP9, not done here): WP7 fills `witness_tc_zone_in_t` at every apply (kind per set observed at THIS apply, `dt_new` / `dt_lo`, `L_z`, `n_z`), keeps the latest output in the run record and puts `tc_suspect` in the run summary and the look answer (5.2); WP9 shows the sentence in the look dialog and on the finished-run card. It never blocks a plan; decision 68 (min2) lets the same output drive the Trim + hold trims and step (caller duties in the WP7 row).

## 8. Safety

- **Changes only the peak `dwell_min` and per-zone peak trims.** Every other byte is checked equal,
  then the HARD validator and window check (which now also check `target_c + trim` against each
  zone's ceiling less 10 C), then executor pickup re-validation. No `target_c`, rate or ceiling
  changes. Trims slew, never step, and are bounded at 10 C per correction and 25 C per zone.
- **Pico firmware unchanged; its S2 input changes.** S2 trips when the hottest working TC stays
  above max(zone setpoints) + margin (`firmware/SaftyFW/src/safety_guards.c:233`, max taken by
  `context_reduce_zones()` in `snapshots.h` over the link's per-zone `setpoint_c`). Today every
  active zone sends the shared target, so a +25 C trimmed zone would keep only margin - 25 C. WP6b
  sends each zone's own setpoint: same field, layout and meaning, so **no kilnlink protocol bump and
  no Pico release**. A Pico host test pins S2 with unequal zone setpoints (max taken; a +25 C trim
  moves the threshold by exactly 25 C). `abs_max`, S1 and every other guard unchanged.
- **Bounds:** over-fire by the 60/120 min caps, the trim bounds and the guard cap; under-fire by the
  upper-end inference, the half cap, the elapsed floor and the all-driving-sets-ahead rule; learned
  offsets move predictions only; hot start corrects nothing until seen; finish-short is the only
  relaxation that can last longer, by at most the caps.
- **Residual risk:** placed cones that are not the ones shown cannot be detected below the 50 C
  refusal (2 cones off at cone 6 is about 27 C, and the guard cap shifts with the same wrong dT); then
  only the 60/120 min caps bound the extension (sim W6b records it).
- Mode gate, update gate and fuzzy strength 0 unaffected; ADMIN only.

---

## 9. Tests

General: every new test or check is negtested with `tools/negtest.ps1` (sec 9.6 lists the required
mutations). Inference and solve pins are **independently hand-computed** from E, lnA, R, not by
calling the code under test.

### 9.1 Pure modules: `test_witness_cone.c`, `test_witness_hotstart.c` (inside the main host test exe) and `test_heatwork_estimator.c`

- **Sensitivity:** `S_c` against exact re-integration, ramps at 15/60/150 C/hr to the chart point of
  cones 010, 04, 6, 10, then holds of 0/15/30/60 min, dT -20 to +50 C: |ln error| of `F_c(dT)` <= 0.01
  for every dT (measured worst 0.0054), and the closed-form inverse round-trips dT within 0.2 C.
- **States:** at every `HEATWORK_CHART_POINTS` moment (`test/heatwork_chart_points.h`) for firing
  cones 018 to 13, guide Down and guard not Down (guards that read Half listed in the test header).
  Thresholds 0.50/0.70; bend values per sec 3.2; monotone clamp on synthetic crossed F values.
- **Hot-start threshold:** missed history from ambient to 400 C at 15 C/hr < 0.02 F for every cone
  019 to 14.
- **Hold-rate record** (not pass/fail): model minutes from chart-point F to 1 for the guard cone,
  cones 010 to 10, in the test header next to Orton's 1-2 h rule.
- **Forecast:** closed-form hold equals 1 s re-integration within 0.5 %; zero-time segments; trim
  slew stepped.
- **Cone set:** 0 min hold equals the chart-closest cone at the peak rate; a long hold picks the
  hotter cone; |ln F| tie goes cooler; out of range ineligible; frozen at setup and unmoved by a
  witness change. WP1b also writes (not a test) a table of builtins whose rated name differs from the
  computed cone, for the owner (`docs/WITNESS_CONE_BUILTINS.md`, printed by the test).
- **Inference:** order and |dT| > 50 refused; intervals 3 C apart meet, 3.5 C apart refused; `d0`
  inside gives no change; lower end for lengthening, upper end for shortening; an all-Upright reading is
  `look_again` (no correction, no learning); the learning target from the interval intersection, latest
  interval when empty; `F_c < 1e-6` cone unconstrained; learning target against `L_z0`.
- **Lengthening pin** (hand values, computed for this plan): 60 C/hr from 20 C to 1222 C in 1 s
  steps at dT 0 gives F(5) 4.907, F(6) 1.034, F(7) 0.552; observed guide Down, firing Starting,
  guard Upright, no learned offset: widened interval [8.5, 20.1] C, dT 14.3 C (each +-0.3), `r_need`
  17.5 min (+-0.5), 10 min hold -> `dwell_min` 18; guard cap at the set's dT 25.7 min at the 0.633 limit (not binding; 54.5 min at the old F = 1 cap);
  the same guard at the bare TC would cap at 3.7 min (20.0 at F = 1). A 0 min hold variant likewise (WP1b derives
  its hand values the same way and writes the derivation into the test).
- **Shortening pin:** firing and guide Down, guard Upright, estimate Half, 30 min hold: cut equals
  the hand value, at most half the remaining hold, `dwell_min` >= ceil(elapsed).
- **Rules, one pin per rule plus a boundary case each:** every refusal of sec 4.2; every rule and
  bound of sec 4.4 (incl. 60 min after rounding, headroom from the origin dwell, `limited_by`,
  immediate repeat a no-op, pre-peak targets the future peak, finish-short temperature, dwell elapsed
  0 while ramping and following arrival-gate and too-hot rewinds); the three cap sources and "cap
  never cuts the hold"; driving/pinned/unobserved/faulted set roles; every hot-start rule of sec 3.6 (four-input decision, driving-set gate, fail-closed gate, NaN cap with nothing anchored);
  every learning rule of sec 7.1 (**ten identical applies move `L_z` exactly one step**); every trim
  bound, plan and recommendation case of sec 4.8.
- **`witness_candidate_diff_ok`:** each other segment field, segment count, zone mask, name and
  on/off rules changed one at a time is rejected; each dwell and trim bound of sec 4.5 at and past
  its limit.

### 9.2 Firmware integration (host tests)

- **WP4 move:** the renamed `test_live_edit_apply.c` passes unchanged; `test_profiles_live_http.c`
  untouched by WP4.
- **Profile v5:** v4 migration gives zero trims and 0xFF; HARD refuses `target + trim` above the
  ceiling less 10 C, |trim| over 25 C, a trim on a monitor-only zone or a non-peak `trim_seg`; the
  window check refuses trim changes on a finished peak; NVS and cfg codec round trips; start-time
  handling per Q1.
- **Parsers and LCD:** an edit-page or live-edit POST without trim fields keeps the stored trims
  (candidate poison-filled in the test, never read uninitialised); `clear_trims=1` zeroes them; every
  v5 field written explicitly; JSON emit/parse round trip; the LCD apply keeps trims byte for byte;
  an edit moving the peak clears trims (Q1 (a)).
- **Outward codecs:** export/import, backup profiles section and PcTools round trips; v4 exports and
  backups import with zero trims.
- **Pickup** (`test_live_profile.c` / pickup tests): raising and lowering `dwell_min` while dwelling
  keeps `segment_elapsed_s` and `dwelling`; lowering it to the elapsed time completes the dwell next
  tick and enters the next segment.
- **Executor per-zone setpoint** (real executor, not a sim stub): every consumer listed in sec 4.8
  on the own setpoint; trim still during the peak ramp, slewing at the rule's rate once dwelling;
  zero trims bit-identical to today; a stalled corrected hold with no guard-1 trip and the latch
  clearing on segment change; the cross-zone margin binds before the guard; a -20 C trim starts the
  hold timer on time without a finish-short latch or guard-1 trip.
- **Link:** ESP frame test, each zone record carries its own setpoint; Pico
  `firmware/SaftyFW/test/test_safety_guards.c`: S2 with unequal setpoints and a +25 C trim.
- **Credit suppression** (`test_profile_executor_prestart.c`, next to the dwell-credit pins): after
  setup alone and after a record-only apply, `total_spend_s` is 0 and the dwell ends at nominal.
- **Route:** every sec 5.2 action and sec 4.2 refusal; goes through HARD; a refused apply leaves no
  pending working copy; record-only and anchoring applies never fork but log and update offsets;
  setup stales a preview; `learn_big=0` holds the step to the soft limit; no unit text in responses.

### 9.3 Sim firings: `sim_witness.c`

**Dependency: the S1 plant** (`test/sim_plant.h`, `test/sim_kiln_presets.h`; worktree
`C:\wt\wps1_6d7g8h`, about to land on dev). Built by `build_host_tests.ps1` as
`kilnctl_sim_witness.exe`; prints a summary and **exits non-zero on any failed criterion** (a
printed verdict alone is not a pass).

**Harness (decided):**
- Plant: `sim_kiln_preset_big()` with `sim_kiln_big_params_t` (3 zones, EXCHANGE coupling, three-node
  zones: element E, soak-mass node L = refractory + ware, TC tip S). Zone 0 bottom, 1 middle, 2 top.
- Control: one real `pid.c` controller per zone on the plant reading, plus the sim's own schedule
  stepper (shared ramp/hold, trim slew per sec 4.8). **No executor**: the sims make schedule,
  heat-work and plant claims only; executor claims are the 9.2 host tests.
- A "cold" or "hot" zone is made by a per-zone TC reading offset in the harness (reading + offset):
  a zone whose TC reads 20 C high is held 20 C cold.
- **Truth:** a second heat-work integral (the estimator's kinetics) on two nodes that bracket the
  cones: the soak-mass node L (slow) and an added **cone node**, a passive first-order node
  `dTc/dt = (0.5*E + 0.5*L - Tc) / 120 s` (negligible mass, no back-coupling, test fixture). Owner
  2026-12-14: each observer run is scored on the node that observer read; the cone-node run and the load-node run are both required,
  the other node is information only.
- **Model error:** truth perturbations: hold rate /2 and /3 (truth integrates at `k/m` while the
  schedule dwells, `m` = 2 or 3; ramps unchanged); E +-20 % with lnA refit so the 60 C/hr chart
  temperature is unchanged (`lnA' = ln(E' * 60 / (R T^2)) + E'/(R T)` at the model's 60 C/hr chart
  temperature T).
- Observer: reads the truth cone states (cone node, then load node as a second run), with optional
  threshold shift or noise per scenario; observations at the times the scenario names; the
  recommended plan is always taken, big learning steps declined unless stated.
- The harness calls `witness_cone.c` with the inputs the executor would hand it and applies results
  to its schedule copy through `witness_candidate_diff_ok`. HTTP is covered by 9.2.

**Pass criterion** unless stated: true firing-cone F >= 0.95, and true guard-cone F at most its F at
the firing cone's chart point (same rate) + **0.10**; no cell over max temp. In W7, W15 and T8 (owner 2026-12-14) the hard gate is no over-fired cell (W15: the model-error residual below); the firing-F distribution and under-fire count are reported; those grids, and W10, re-observe at 50 % and 90 % of the hold. W8 gates on firing F >= 0.95 only. (Superseded wording: in W7, T8 and W15 every
failing cell must fail on the under-fire side (firing F short), never by over-firing the guard.

**The harness is the WP7 stand-in (2026-12-14, on the WP2h production).** It copies `witness_inference_t.dt_cap` into `witness_zone_in_t.has_dt_cap/dt_cap`
for every observed zone (a look-again keeps the earlier cap), sets `has_learned` and `l_z` on zones with a learned firing, applies at most ONE
learned-offset-only solve per firing when the peak segment starts (before any look; decision 56), restarts a zone's recorded intervals and its
learning list from a look that answers `replaced_prev` (decision 55), passes `scheduled_dwell_min` (the profile's scheduled hold), and counts
`limited_by` `add_max` applies. It sets `learned_start` on that single learned-start solve only (decision 62; every look's solve leaves it false, so a look-again-only request has no driver and corrects nothing: counted and gated in LRISK). It adds no emulation of any rule production now implements.

**Gated D4 invariant** (grids W7, W7+, W10, W15, W15+, T8, T8+): per apply an event is `dwell_old > scheduled && r_cap < r_now && ceil := max(scheduled, floor(elapsed + r_cap)) <= dwell_old - 3`;
it is honoured when the applied dwell is at most `ceil`, whatever plan was taken. Per grid violations must be 0, and the events summed over the four grids must be at least 1
(non-vacuity). Measured on the WP2k production (decay 0.40): 4 events (W7+ 1, W10 1, W15 1, W15+ 1), 0 violations; the count fell from 20 with the WP2i/WP2k production (45 min add limit, guard-forecast decay), so the non-vacuity gate (at least 1) now rests on a small number.

**Restated criteria (owner answers 2026-12-14, sec 11 decisions 52-56, 61; each also keeps its original wording as an `info` line in the log):**
W2 gates no over-fire in all 8 cells and reports the firing-cone F range; W3 (decision 61, the coordinator accepted the under-fire cost of the guard-forecast decay) gates no over-fire and firing F >= 0.85 in all 8 cells and prints F per cell, the original "every cell passes both bounds" is an info line (the 1.5x load node ends at F 0.886 at decay 0.40); W4 is report-only (guard excess of the coneless zones, 54);
W5 is reclassed D/EA (the executor's ramp-lock pacing with an aged zone keeps the healthy zones at the peak, not the witness; the weak-zone release rule is sec 13): it gates no witness minutes past the guard cap (D4), the firing add cap, and the conflict named; the guard excess and F stay as an info line with the cause;
W9 gates one misread cuts at most half, the contradicting look replaces it (55), the recorded intervals restart, the follow-up lengthens again, guard holds;
W10 is report-only (accepted misread risk); W11 gates L towards the truth without overshoot, monotone, the looks' corrections fall while the learned start (56) adds minutes before
the first look, and no over-fire at any firing; W11b and W13 count over-fire instead of F >= 0.95 per firing; W12 puts the misread on the firing's last look, runs it both ways (-2 and +2 states; on the load node the -2 misread asks for more offset than the 3 C step allows and equals the reference, the +2 one differs; on the cone node the -2 misread also differs from the reference, gap 3.00 C) and asserts the misread run differs from the reference; W14 gates no over-fire after anchoring and measures the scheduled-equals-working-copy variant as an info line (same result: decision 49's withdrawal changes nothing there); W15 gates the accepted residual
(at most 3 of 120 cells, guard excess at most +0.05; measured 0 cells, -0.010 at decay 0.40); T1 gates "conflict named, guards hold"; T5 gates that the cross-zone limit binds (cone node) or cannot bind because every zone is trimmed alike (load node); T9@L gates "guard no worse than the no-trim run" (T9@C keeps its criterion).

**Grids and what gates them (owner 2026-12-14: "underfiring is nearly as bad as overfiring"):** W7 runs the FULL grid (loads {1, 1.5, 2, 3}x, 120 cells with both observer nodes; the earlier default ran {1, 3}x, 60 cells); every gated grid (W7, W15, T8; W15 and T8 on each observer node, ids `@C` / `@L`) also runs a denser-look variant (extra looks at 25 % and 70 % of the hold, ids `W7+`, `W15+`, `T8+`); LRISK trains L on W11 (3x load, six firings) and fires the W7 grid at all loads with that stale offset, no-look and standard-look variants, per observer node. Each prints pass/over/under, the firing F min/median/max, the max guard excess and the under-fire cause classes (add/firing limit, guard or cautious cap `r_cap < r_need`, no correction made, other; with `WP3_ORACLE_CLASSES=1` also "infeasible by hold" from a fixed-hold truth oracle, about 8 extra firings per under-fire cell, off by default). Gates per grid (owner 2026-12-14, reading 66: a cell passes when the achieved equivalent cone is within +/-0.35 cone of the target, either side): the cone verdict is primary, the old rules (firing F >= 0.95, guard excess <= 0 at chart guard F + 0.10) stay printed as info. The mapping (`cone_offset()` in the harness, unit-checked against the balance study's map table by the `CONEMAP` checks: F 0.95 is -0.02 to -0.13 cone depending on cone and rate, about -0.04 typically; guard excess 0 is +0.23 to +0.40 cone, about +0.25 typical): the firing cone's F becomes the temperature where its own 400 C ramp at the firing's finish rate reaches that F, then the offset = (T - T_chart(cone)) / (T_chart(hotter neighbour) - T_chart(cone)) above the chart point, / (T_chart(cone) - T_chart(cooler neighbour)) below; T_chart = the temperature where that ramp reaches F = 1. A cell's miss is the hottest zone's offset if beyond +0.35, else the coldest firing zone's offset if beyond -0.35, else the larger magnitude, scored on the observer's own node. Per grid and node the harness prints cone pass/over/under, mean |miss|, max over, max under and the under depth, and a side-by-side table (cone node next to load node) at the end of the run. Gates: (1) the accepted over residual in cone terms (readings 65 / W15 kept): at most 3 cells more than +0.35 cone over and none beyond +0.50, on every gated grid (W7, W7+, W15, W15+, T8, T8+, both nodes; one recorded exception, T8+@L: 4 cells, max +0.367, limit 4); (2) the cone-under count at most measured + 1 and the under depth (sum over the under cells of the miss in cones) at most measured + 5 % (`BOUNDS[]`); (3) the grid has the planned cell count, every run finished (`d.bad == 0`), the D4 invariant, and for T8H the no-look twin gate (unchanged). LRISK: no cone-over cell (0 of 192) and the same cone-under bounds. Lowering a bound is welcome, raising one needs a decision. Measured 2026-12-14 (WP2k production, decay 0.40; pass / over / under of N, mean |miss| cone, max over, max under, under depth; bound under / depth):

| grid | cone node @C | load node @L |
|---|---|---|
| W7 | 110 / 0 / 10 of 120, 0.129, +0.267, -1.085, 7.003 (11 / 0 / 7.438) | same grid, the W7 cells run on both node variants (one row; observer node per cell) |
| W7+ | 108 / 2 / 10, 0.131, +0.373, -1.085, 7.003 (11 / 2 / 7.438) | |
| W15 | 112 / 0 / 8, 0.151, +0.225, -0.718, 4.135 (9 / 0 / 4.430) | 94 / 0 / 26, 0.285, +0.211, -1.455, 21.395 (28 / 0 / 23.041) |
| W15+ | 115 / 0 / 5, 0.129, +0.242, -0.718, 3.026 (6 / 0 / 3.233) | 99 / 0 / 21, 0.265, +0.340, -1.455, 19.479 (24 / 0 / 21.369) |
| T8 | 102 / 0 / 138 of 240, 0.490, +0.228, -1.352, 101.195 (142 / 0 / 108.348) | 75 / 0 / 165, 0.636, +0.161, -1.780, 142.008 (167 / 0 / 150.658) |
| T8+ | 106 / 0 / 134, 0.478, +0.216, -1.352, 97.397 (135 / 0 / 103.213) | 78 / 4 / 158, 0.591, +0.380, -1.780, 128.997 (160 / 4 / 136.972) |
| LRISK no looks | 33 / 0 / 3 of 36, 0.093, +0.043, -0.536, 1.487 (4 / 0 / 1.586) | 31 / 0 / 5, 0.164, +0.054, -0.745, 2.862 (6 / 0 / 3.053) |
| LRISK looks | 60 / 0 / 0 of 60, 0.086, +0.227, -0.215, 0 (1 / 0 / 0.050) | 59 / 0 / 1, 0.071, +0.258, -0.354, 0.354 (2 / 0 / 0.383) |
| W10 (report) | 45 / 12 / 3 of 60, 0.265, +0.534, -0.664, 1.734 | |
| T8H (report) | 114 / 15 / 51 of 180, 0.318, +1.789, -0.952, 31.996 | |

(Columns: pass / over / under, mean |miss|, max over, max under, under depth; in brackets the regression bounds under count / over count / depth. Over and under are held at the measured count (under + 1), no grid has over slack beyond W7+ (2) and T8+@L (4); 3 cells over (4 for T8+@L) stays the absolute ceiling and none may sit beyond +0.50. The two W7+ cells over and the four T8+@L cells over reach +0.373 and +0.380; the earlier "+0.3500x band edge" was a 0.25 C step artefact of `ramp_f` / `chart_temp`, now integrated continuously with a fractional last step and checked by `CONEMAP` against a 0.001 C reference (F 1 is offset 0, cone 6 F 1.25 at 60 C/h is +0.367). No cell has one zone over and another under in the gated grids; each cone row prints a "both over and under" count (T8H 11, W10 0).) The single-run cases are gated on both sides (`FLOORS[]`, reading 66): |cone_miss| <= 0.35, coldest zone at or above max(-0.35, measured - 0.02), hottest zone at or below min(+0.35, measured + 0.02) when measured > 0 and +0.02 when it is not; the old guard-form over-fire value (about +0.25 cone) is info. Measured worst under / over offset W2 -0.300 / -0.065, W3 -0.092 / +0.159; W9 -0.136 / -0.136, -0.208 / -0.208, W11 -0.116 / -0.097, -0.318 / -0.300, W13 -0.116 / +0.092, -0.318 / -0.300, W14 +0.026 / +0.066, -0.142 / -0.102 (cone / load); W3's "F >= 0.85" is an info line now. T8H gates the witness's share: in every cell the with-looks guard excess may not exceed its no-look twin by more than 0.005 on the over-fire side (worst +0.2298 over 180 cells before the clamp: the looks spend margin below the guard in 132 cells and cause no over-fire the twin lacks; the executor's share stays info). Two directed cases carry the invariants the grids only count: `D4dir` (a W7+ cell with a guaranteed withdrawal, events >= 1, violations 0) and `CAPdir` (a W15@L cell where the firing cap binds, added minutes exactly 120). The T8H and W10 grids run on the cone node only.

| Grid | WP2h harness (on the older production) | Now (WP2k production on dev): pass/over/under, firing F min/median/max, max guard excess |
|---|---|---|
| W7 FULL (120) | 47/0/13 (60 cells, {1, 3}x) | 79/0/41, 0.204/0.994/1.165, -0.033 |
| W7+ (120) | n/a | 97/0/23, 0.204/1.020/1.237, -0.002 |
| W10 (60) | 9/19/32, 0.382/0.912/1.458, +0.144 (report only) | 10/18/32, 0.382/0.885/1.383, +0.102 (report only) |
| W15@C (120) | 44/2/74, 0.352/0.916/1.252, +0.028 | 38/0/82, 0.352/0.895/1.142, -0.010 |
| W15+@C (120) | n/a | 38/0/82, 0.352/0.908/1.166, -0.034 |
| W15@L (120) | n/a | 32/0/88, 0.116/0.829/1.143, -0.008 |
| W15+@L (120) | n/a | 42/0/78, 0.116/0.874/1.214, -0.014 |
| T8@C (240) | 51/0/189, 0.136/0.528/1.170, -0.018 | 48/0/192, 0.136/0.497/1.136, -0.026 |
| T8+@C (240) | n/a | 52/0/188, 0.136/0.535/1.129, -0.051 |
| T8@L (240) | n/a | 33/0/207, 0.070/0.433/1.107, -0.049 |
| T8+@L (240) | n/a | 40/2/198, 0.070/0.462/1.237, +0.000 |
| T8H heavy middle (180, report only) | n/a | 85/13/95, 0.281/0.938/1.088, +0.839 |
| LRISK cone / load, no looks (36) | n/a | 24/0/12 and 8/0/28 (look-again-only applies 18 / 29 times with looks, changes nothing) |
| LRISK cone / load, standard looks (60) | n/a | 45/0/15 and 38/0/22 |
| W2 (8, one or two looks) | firing F 0.753 .. 0.934, no over-fire | firing F 0.674 .. 0.919, no over-fire |
| W3 (8) | 8/8 pass, firing F 1.000 .. 1.089 | no over-fire, firing F 0.886 .. 1.102 (6 of 8 meet both original bounds; the 1.5x load node ends at 0.886) |

Under-fire cause classes with the production on dev, decay 0.40 (cells): W7 guard/cautious cap 30, no correction 11; W7+ cap 12, no correction 11; W15 cap 70, add limit 2, no correction 10; W15+ cap 68, add limit 4, no correction 10; T8 cap 176, no correction 16; T8+ cap 172, no correction 16; T8H cap 82, no correction 13; LRISK cone no-looks other 12 (the learned start alone), looks cap 15; load no-looks cap 28, looks cap 22; W10 cap 23, add limit 2, no correction 6, other 1. Over and under are printed side by side in every grid line (pass/over/under).

| Case | Setup | Pass |
|---|---|---|
| W1 matched | load 1x, cone 6, 60 C/hr, 10 min hold, truth taken on the TC tip node S | no change (deadband), criterion met |
| W2 cold centre | load 1.5x and 3x; observed at hold start and in the last 30 min of the ramp | no over-fire in any cell; firing-cone F range reported (cautious cap 52: a one- or two-look firing ends below F 1) |
| W3 repeated | as W2, observed again at 50 % and 90 % of the corrected hold | caps hold (45 added per correction, 60 shortened, 120 per firing); no over-fire and firing F >= 0.85 in all 8 cells (decision 61: the 1.5x load node ends at F 0.886 at decay 0.40); per-cell F printed |
| W4 one set | middle TC reads 20 C high, set at the middle | report-only (owner 54): the coneless hot zones' guard excess is printed (+0.144 on the cone node), the lengthening stays inside the guard cap |
| W4b multi-set | as W4, a set at each zone, all observed | middle set drives, a hot set caps; every set meets the guard part; where feasible every firing F >= 0.95, else the preview named the conflict |
| W4c multi-set shorten | every TC reads 10 C low; one set left unobserved, then observed | no shortening until every set is observed and ahead; criterion at every set |
| W4d pinned | as W4b, top set pinned | hold follows the top set; caps from all zones hold; middle set reported as ending short |
| W5 aged kiln | `sim_kiln_inject_element_weak()` fraction chosen so the middle zone stalls 24.0 C short | no witness minutes past the guard cap (D4) or the firing cap, conflict named; guard excess and F are info (D/EA: the executor's ramp-lock pacing, sec 13) |
| W6 wrong cones | cones placed 4 numbers hotter than shown (firing cone 10 for 6) | refused (50 C or contradiction), no change |
| W6b undetectable | cones placed 2 numbers hotter | record only: extension and guard F logged; extension within the 60/120 min caps |
| W7 factorial | load {1, 1.5, 2, 3}x (all four gated), finish rate {30, 60, 150} C/hr, hold {0, 10, 30} min, observation in ramp and in hold; plus the denser-look variant `W7+` | no over-fired cell; under-fire count within its bound; firing-F distribution and cause classes in the sim log (owner 2026-12-14) |
| LRISK stale learned offset | L trained on W11 (3x), then the W7 grid at every load, no looks and standard looks, both nodes | no over-fire; under-fire within its bound; look-again-only requests make no correction (decision 62) |
| W8 cones ahead | TC reads 15 C low, 30 min hold | hold shortened in at most two corrections, criterion met, cooling segment still runs |
| W9 misread | firing cone reported Down while true state is Half | one correction cuts at most half the remaining hold; the following true look replaces the misread (55), recorded intervals restart, the hold lengthens again, guard holds (fire F reported) |
| W10 threshold error | observer thresholds shifted by 0.15 F | report-only, accepted misread risk (owner 2026-12-14): counts and max guard excess printed; D4 invariant gated |
| W11 learning | 10 consecutive firings, load 3x, 2 observations each (ramp and hold), big steps declined | `L` moves towards the true offset without overshooting it, the looks' corrections fall because the learned start (56) adds minutes before the first look, no over-fire at any firing (F reported) |
| W11b big step | as W11, first observation's big step accepted | `L` reaches the observed offset at once, stays within 50 C, no over-fire in firings 1-3 |
| W12 learning misread | as W11, the firing's last look misread by two states (both ways), big step declined | `L` moves at most 3 C; the misread run differs from the reference; undo restores it; without undo it recovers within 3 firings |
| W13 noisy observer | as W11, each reported state off by one band with probability 0.2 (seeded) | `L` ends within 5 C of the noise-free run; no over-fire in at least 90 % of firings (full criterion count reported) |
| W14 hot start | restart at 900 C and at 1150 C in the peak ramp, cones carrying earlier heat work | no correction before the first observation; after anchoring no over-fire (F reported); headroom from the origin dwell; the scheduled = working copy (40 min) run is an info line |
| W15 model error | W7 grid at loads {1, 3}x (30 cells) x 4 perturbations = 120 cells under each truth perturbation; also with the denser looks | only the accepted model-error residual over-fires (E -20 %: at most 3 of 120 cells, guard excess at most +0.05; measured 0, -0.010); under-fire within its bound; distribution reported |
| T1 trim, spread | middle TC 25 C high, a set at each zone (needs two corrections and the 25 C limit) | conflict named (`r_cap < r_need`) or F >= 0.95, and every guard holds (the original Trim/time criterion is an info line) |
| T2 strong coupling | as T1 with `coupling_ratio` set so a 25 C trim lifts neighbours about 15 C, and once with no identified model (0.5 fallback) | every neighbour within the guard part; forecast neighbour rise never below the sim's (conservative) |
| T3 near ceiling | peak target 8 C below the middle zone's ceiling | no positive trim offered; Hold only |
| T4 full power | middle element weakened to mean duty 0.95 at the peak | Hold offered, criterion met |
| T5 cross-zone | `cross_zone_max_delta_c` swept 30 .. 16 C, middle TC 15 C high, a set at each zone | cone node: the trim never grows as the limit tightens and falls (20 -> 15.5 C); load node: every zone is trimmed alike (spread 0), the limit cannot bind (recorded); the old 28 C setting never bound (trim steps are 10 C) |
| T6 trim then ahead | as T1, middle set observed ahead after the trim | trim reduced before any shortening; no setpoint step leaving the peak |
| T7 cap relief | top TC reads 10 C low (zone 10 C hot), caps the Hold for a cold middle | negative top trim lets the hold proceed; top true firing F >= 0.95 |
| T8 factorial | W7 grid with the middle zone {0, 10, 20, 30} C cold and coupling {weak, strong} preset ratios; also with the denser looks | both observer nodes; only the accepted residual lands more than +0.35 cone over (at most 3 cells, none beyond +0.50 cone, reading 66; T8+@L 4); cone-under within its count and depth bound; distribution reported (owner 2026-12-14) |
| T8H heavy middle (report only) | W7 grid at loads {1, 3}x (30 cells) x 6 variants (middle zone 2x / 3x / 4x the load x coupling {weak, strong}, no TC offset), a set at each zone = 180 cells | over-fire report-only (executor class; the witness's share is gated: with-looks guard excess no worse than the no-look twin in every cell, +0.005 tolerance, counted on the over-fire side; executor over-fire, the class of W5: the neighbours soak behind the 25 C arrival gate while the heavy middle catches up; the T8 diagnosis measured 13 of 180 cells over-firing on baseline production, up to +0.84 guard excess, 150 C/hr ramps, 0-10 min holds); over/under/pass printed side by side; sec 13 is the release rule that would act on it |
| T9 negative trim | top zone 10 C hot (the 20 C original is an info line), negative trim chosen | cone node: top true firing F >= 0.95, guard part holds; load node: guard no worse than the no-trim run |

### 9.4 JS: `test_main_witness.js` (node, picked up by `check_page_js_tests.ps1`)

Real functions extracted from `main_page.html` (the `test_main_heatwork.js` pattern), one case per
behaviour in sec 2 and 6: icon visibility and "?" states, groups, angles monotone in `bend`, aria
text, dots; setup without preselection or cone choice; Undo/Reset confirms; the soft-limit confirm
(only for `learn_big`, No by default when `far`, declining sends `learn_big=0`); Apply gating and
stale clear; every sentence through `kcUnit` in F (values, and `dt_c`/"+6" trim as deltas "+11"),
including the end prompt line; "Look again" time and fallback; an `<img onerror>` refusal shown
escaped; non-admin read-only; request bodies match sec 5.2. `test_live_profile_page.js`: trims
read-only in the selected unit; Clear trims sends `clear_trims=1`.

### 9.5 Other

- `test_dashboard_json.c`: `witness` absent, no set, one and three sets, ineligible set, unanchored
  set, buffer worst case (three sets, every field at its longest).
- `test_event_log.c`: codes 7, 8, 9 round trip, every note format at its longest fits 15 characters;
  PcTools pytest for the decoder names.
- Learned-offset store: file round trip, bad file ignored, write failure keeps RAM and reports
  `saved:false`, one write per change, never under `s_exec.lock`; kiln-scope factory reset deletes it
  (`test_zone_normals_cfg_fs.c` list check); calibration/lag-tau change clears the zone; backup
  export/import round trip (`test_backup_import.c`) and out-of-range import refused.
- Must stay green: route tier coverage, URI cap, no native dialogs, HTML escape, no bench text, page
  JS tests, stack budgets, `heap_internal` min free >= 8192 B.

### 9.6 Negtests (all through `tools/negtest.ps1`)

| WP | Target | Mutation | Must fail |
|---|---|---|---|
| 1a | state table | swap 0.50 and 0.70 | 9.1 states |
| 1a | hot-start threshold | raise `WITNESS_HOT_START_C` to 700 | 9.1 hot-start threshold |
| 1a | offset mapping | first-order F*exp(-dT*S/F) | 9.1 sensitivity |
| 1b | inference | flip the sign of dT | 9.1 lengthening pin |
| 1b | shorten inference | midpoint instead of the upper end | 9.1 shortening pin |
| 1b | direction first | skip the "`d0` inside the interval" rule | 9.1 inference |
| 1b | trim slew | add the slew time outside the hold (on top of it) | 9.1 forecast |
| 1b | closest cone | chart temperature at the peak rate instead of the end-of-schedule forecast | 9.1 cone-set long hold |
| 2a | per-correction cap | remove the 60 min cap | 9.1 bounds, W3 |
| 2a | rounding clamp | clamp before rounding | 9.1 bounds (60 after rounding) |
| 2a | half-of-remaining | remove it | 9.1 bounds, W9 |
| 2a | elapsed floor | allow new < elapsed | 9.1 bounds, 9.2 pickup |
| 2a | guard cap | skip it | 9.1 two-zone case, W4 |
| 2a | guard cap source | cap an observed trimmed zone with its bare TC, or let a positive `L_z` loosen a cap | 9.1 multi-set |
| 2a | cap cuts hold | let `r_cap` shorten the scheduled hold | 9.1 multi-set |
| 2a | multi-set drive | first set instead of the max | 9.1 multi-set, W4b |
| 2a | multi-set shorten | allow shortening with an unobserved set | 9.1 multi-set, W4c |
| 2a | dwell elapsed | use `segment_elapsed_s` while ramping | 9.1 bounds |
| 2a | 100 C gate | drop it | 9.1 bounds, 9.2 route |
| 2a | past peak | allow a correction after the peak hold | 9.1 bounds |
| 2a | diff check | let `target_c` through | 9.1 diff check |
| 2b | learning soft step | ignore `learn_big=0` | 9.1 learning, 9.2 route, W12 |
| 2b | learning hard limit | allow \|L\| > 50 with `learn_big` | 9.1 learning |
| 2b | learning walk | step from current `L_z` instead of `L_z0` | 9.1 ten-applies pin |
| 2b | ramp-time step | 3 C for a ramp-time observation | 9.1 learning |
| 2d | hot-start gate | allow a correction before anchoring | 9.1 hot start (`test_witness_hotstart.c` gate tests) |
| 2d | anchoring-only | let an anchoring apply also correct another set | 9.1 hot start |
| 2c | trim bounds | remove the 25 C limit | 9.1 trim, T1 |
| 2c | trim step | allow 15 C in one correction | 9.1 trim |
| 2c | trim duty model | skip the model-duty limit | 9.1 trim, T4 |
| 2c | trim on full power | allow a positive trim at duty >= 0.85 | 9.1 trim, T4 |
| 2c | trim coupling | drop the neighbour rise from the guard cap | 9.1 trim, T2 |
| 4 | path refs | point each moved-file check back at the old path; add an ungated `live_edit_apply` call under `drivers/ui` | that check |
| 5a | trim ceiling | drop the ceiling-less-10 C check from HARD | 9.2 profile v5, T3 |
| 5a | v5 migration | default a non-zero trim | 9.2 profile v5 |
| 5b | parser trims | stop carrying stored trims in `profiles_parse_profile_fields()` | 9.2 parsers |
| 5b | LCD keeps trims | zero trims in the LCD apply | 9.2 parsers |
| 6a | trim ramp | apply the trim as a step | 9.2 executor |
| 6a | trim during ramp | slew the trim before dwelling | 9.2 executor |
| 6a | neighbour setpoint | compare neighbours with the caller's setpoint in the FF term | 9.2 executor |
| 6b | arrival with negative trim | compare with the shared target | 9.2 executor |
| 6b | own-setpoint too-hot | compare with the shared target | 9.2 executor |
| 6b | link setpoint | send the shared target for every zone | 9.2 link |
| 7 | credit suppression | drop the `witness_seg` test | 9.2 credit |
| 7 | credit after record-only | set `witness_seg` only on a change | 9.2 credit |
| 8 | calibration clear | keep `L` across a calibration change | 9.5 store |
| 8 | backup | omit `witness_offsets` from export | 9.5 backup |
| 9 | HARD validation | skip it in the witness path | 9.2 route |
| 9 | staleness | ignore `expect_dwell_min` / `expect_trims` | 9.2 route |
| 9 | record-only | call the core when there is no change | 9.2 route no-fork |
| 9 | zone gate | default to zone 0 when none chosen | 9.2 route, 9.4 |
| 10 | JS escape | bypass `kcEscapeHtml` | 9.4 |

---

## 10. Work packages

One Sonnet implementer each, landed on dev per CLAUDE.md's landing rule. Every WP: targeted host tests
green, its 9.6 negtests caught, firmware WPs also `build_kilnfw` green, Pico test WPs
`build_saftyfw_host_tests` green, verified in a clean worktree; no internal-RAM growth (PSRAM only);
docs touched pass `tools/check_doc_citations.ps1`.

Order: WP1a -> WP1b -> WP2a, WP2b, WP2d (parallel) -> WP2c -> WP3 (needs the S1 plant on dev) ->
WP5a -> WP5b, WP5c, WP6a (parallel) -> WP6b -> WP7 -> WP8 -> WP9 -> WP10 -> WP11. WP4 any time before
WP9.

| WP | Content and files | Depends | Acceptance |
|---|---|---|---|
| **WP1a Sensitivity and states** (landed, 8e981f585) | `S_c` in `heatwork_accumulate()` (`heatwork_estimator.c/.h`); new `witness_cone.c/.h` with the sec 4 constants, state table, bend, monotone clamp; new `test_witness_cone.c` + `build_host_tests.ps1` entry; `test_heatwork_estimator.c` additions | none | 9.1 sensitivity, states, hot-start threshold, hold-rate record; negtests 1a |
| **WP1b Forecast, cone set, inference** (implemented) | `witness_cone.c`: forecast (sec 4.4 rules, closed-form holds, stepped ramps and trim slew), forecast-closest cone set (sec 3.4), inference with offset in use and learning target (sec 4.3), `half_in`/`down_in` | WP1a | 9.1 forecast, cone set, inference, lengthening and shortening pins; negtests 1b |
| **WP2a Hold solve** (implemented) | refusal evaluation (sec 4.2, pure part), driving/capping sets, guard-cap sources, rule and bounds with rounding clamp, headroom, `limited_by`/`note_code`, `witness_candidate_diff_ok` for `dwell_min` | WP1b | 9.1 hold rule, bounds, multi-set, diff check; negtests 2a |
| **WP2b Learning** (implemented) | sec 7.1 update rule (pure): soft/hard limits, ramp step, `learn_big`, `far`, undo value | WP1b | 9.1 learning; negtests 2b |
| **WP2d Hot start** (implemented, `witness_hotstart.c/.h`, `test_witness_hotstart.c`) | `hot_start` decision from its four inputs, unanchored state, `t_x` anchoring, anchoring-only apply, unanchored-zone caps (pure) | WP1b | 9.1 hot start; negtests 2d |
| **WP2c Trim solve** (implemented) | plans and recommendation, trim bounds, coupling gain, cross-zone spread, duty limits, trim-before-shorten; diff check extended to trims | WP2a | 9.1 trim solve and diff-check trim items; negtests 2c |
| **WP3 Sim (implemented on the WP2k production; 1 expected miss W4c@L in `K_MISS[]` with its cause class, every other case gates; D4, the full W7 grid, the denser-look variants, LRISK and the under-fire bounds gated; W5 reclassed D/EA)** | `sim_witness.c` per sec 9.3 (harness as decided there), `build_host_tests.ps1` entry | S1 plant on dev, WP2a-d | every 9.3 case passes; distribution in the sim log. A miss stops the work and is reported to the coordinator before WP5a (dT decay over the hold, thresholds, learning steps or trim rule revisited); no tuning of pass criteria |
| **WP4 Core move** (implemented) | sec 4.5 move and rename with every listed reference | none | renamed test passes unchanged; LCD admin-gate and malloc-caps checks green; negtests 4; target build green |
| **WP5a Profile v5 core** (implemented) | `profile_t` fields (`profiles_types.h`), `PROFILE_VERSION` 5 and migration (`profiles_http.c`, `docs/CONFIG_MIGRATION_CHAIN.md`), NVS and cfg codecs, HARD and window checks, start-time trim handling per Q1 (readings 2026-12-15: the ceiling-less-10 rule binds only a raise, as WP2c reading 31; the window always accepts clearing trims; the fork and window reference use the same drop rule as the start; the executor records the dropped zone mask and reason, `profile_executor_get_trim_drop()`, for WP5b/WP7 to expose; notes for WP5b/WP7: fork the live edit from the executor's running copy, since a mid-run re-save makes the stored-profile reference stale; WP7 captures the applied trims at the end of the peak, since a post-peak clear erases them from `s_exec.profile`; never call `profile_executor_get_trim_drop()` while holding `s_exec.lock`) | WP3 green | 9.2 profile v5; `check_config_migration_steps.ps1`; negtests 5a |
| **WP5b Profile v5 on-device text paths** (implemented) | `profiles_parse_profile_fields()` and the live-edit POST (zeroed candidate, every field, carry trims, `clear_trims`), peak-move clears trims (Q1 (a)), JSON emit/parse, `live_edit_fields_in_range()` and LCD apply keep trims (readings 2026-12-15: `profiles_parse_profile_fields(body, p, carry, &trims_cleared, ...)` carries from the stored slot on an overwrite and from the working copy on the live POST, never parses trims, and the answers add `"trims_cleared":true` when the peak moved; the LCD target step clears trims on a peak move; `GET /api/profile` and `/api/profile/live/content` emit `"zone_trim_c":[a,b,c]` (%.9g, deg C deltas, stored unit; WP5c rebases onto this shape) and `"trim_seg":N` (255 = none); the peak has moved, and trims clear, when the peak index differs from the stored `trim_seg` or its `target_c` differs from the stored peak's by more than 0.5 C (`profile_trims_peak_moved`, 2026-12-15 amendment to Q1 (a); the LCD target step on the peak clears too); JSON parse is WP5c; `profile_executor_get_trim_drop()` is not exposed here, WP7) | WP5a, WP4 | 9.2 parsers and LCD; negtests 5b |
| **WP5c Profile v5 outward** (implemented) | export/import, backup profiles section (`"zone_trim_c":[a,b,c]` and `"trim_seg":N`; one codec `profile_trims_json.h`; absent = zero trims and 0xFF, a short array pads with 0, a longer one needs zero extras; zone-independent HARD rules refuse in the save and in backup pass 1 and the precheck, zone-dependent ones stay warnings; no backup version bump, because absent trims are a defined, safe state, the plain schedule), PcTools `config_convert.py` v5 blob, `profile_edit_http_client.py` and `profile_live_http_client.py` (`clear_trims`), `profiles.py` (UART SAVE has no trim bytes: documented) and their pytest | WP5a | 9.2 outward codecs; PcTools pytest |
| **WP6a Per-zone setpoint: control (implemented, `ad46eeb1d`; review fixes `4656f6aed`, `2a01f53a5`)** | `trim_applied_c` and slew, resolver, PID/FF, coupled solve with a per-zone setpoint array, own-setpoint neighbour term; `target_c` audit list committed; guard 1 input is the own setpoint (moved here by ruling); ruling 1: the ramp lock compares against min(shared, own), so a positive trim never holds it; ruling 2: outside trim_seg in a controlled-rate ramp the own setpoint moves only with the schedule and never faster than the rate, the trim unwinding only as far as that allows | WP5a | 9.2 executor control items; zero trims bit-identical; negtests 6a; size and stack budgets |
| **WP6b Per-zone setpoint: consumers (implemented, `1e365157e`; review fixes `1900e7f14`, `ddfe01dd8`)** | arrival and `target_reached`, too-hot restart, finish-short, firing stats, adaptive tune, status/zone card setpoint, link own setpoint; Pico S2 host test | WP6a | 9.2 remaining executor items and link; negtests 6b |
| **WP7 Executor record, JSON, events** (WP7b implemented 2026-12-15: record anchoring (`anchored`, `tx_min`; `witness_rec_commit_anchor(zone, tx_min, dt, token)` refuses a cold start, takes the anchoring dT as `dt_use` and the zone's cap, and sets observed), `pinned_zone`, `net_min`, the cone set + live-edit generation (`witness_rec_freeze_cone_set` returns a reason; "Change sets" re-freezes: it REPLACES the set, bumps the token generation so older infer tokens go stale, trims already applied stay), executor wrappers, `has_scheduled_dwell = setup` in `witness_rec_solve_fill` (decision 49 at a 0 min hold), `witness` JSON (`append_witness_json`, emitted by `GET /api/profile_exec` through `append_exec_witness_zones_json` in the fixed order witness, trim_drop, zones; deg C; null for NaN/unknown; per zone `duty_mean_300s`, `own_setpoint_c`, `trim_applied_c`; `witness_limited_by_name()` gives `add_max`; JSON `cone_gen` is the 32-bit live generation), buffer fixed part +896 B, event codes 7-9 with note formatters (`witness_rec_note_*`, `witness_rec_event_arg_dwell`) and the PcTools decoder (`decode_witness_arg`), `trim_drop` in the start answer and `GET /api/profile_exec`, `profile_executor_get_running_profile(out, expect_id)` (locked copy; refused for an autotune run, an idle executor or another profile id) as the live-edit fork source and `live_edit_check_window` reference in the web route and the LCD apply; the event emitters and the sec 5.1 per-set `sets[]` / forecast fields are WP9; sec 5.1 JSON names as built: `seg` (not `peak_segment`), `pinned_zone` (not `control`), per-zone `trim_applied_c` instead of a run-level `trims_c` (a run-level `trims_c` is a WP10 note); WP9 must not land before WP7c adds the decision 68 caller duties (the behind-mask latch, the AHEAD flag feeding `witness_trim_zone_t.ahead`, and the `lb_only` rewrite); WP7a implemented: record `witness_record.c`, API `profile_executor_witness_*`, `s_exec.witness_seg` credit suppression, 300 s duty mean, snapshot fields; WP7a review fixes: run-start hot start from the `run_state` interrupted latch (survives the banner acknowledge, consumed after the RUNNING commit) and the live-edit copy; headroom seeded from the working copy's added minutes; the first setup freezes `witness_seg` and the scheduled hold; one-shot learned-start token; commit refuses a stale token or `status != OK`; production drops the OLDEST interval when 16 are recorded while `sim_witness.c` ignores the newest (no gate depends on the difference; 16 is never reached in a firing); WP7b pending: dashboard JSON, event codes 7-9 and decoder, trim_drop exposure, `profile_executor_get_running_profile`, and the record parts deferred from WP7a: the anchored flag, `t_x` and the anchoring commit (which sets observed), the pinned zone, `net_min`, cone-set generation; TODO(tcmin2): decision 49 at hold 0 needs `has_scheduled` in the solve input, set from the record's `setup`) | witness record and executor API (sec 7), per-observation intervals for `witness_infer_firing`, `scheduled_dwell_min` (decision 49; a Trim plan keeps no added minutes over the cap, reading 57), `hot_start` at run start (WP7 applies at most ONE learned-offset-only adjustment per firing: before any look `r_need` does not depend on the old dwell, so repeated applies would keep adding (+45 each; the solve's `learned_start` gate, decision 62, makes a look-again request a no-op, and WP7 sets `learned_start` only on that single solve); WP7 sets `has_dt_cap`/`dt_cap` on every observed zone and `has_learned` on learned zones, each with a test and a negtest; the WP7 JSON needs the `add_max` `limited_by` string (was `add_30`); after `replaced_prev` WP7 restarts the zone's recorded intervals and the learning-intersection list from the replacing look), `s_exec.witness_seg` and credit suppression, 300 s duty mean, snapshot, `witness` JSON (`dashboard_json.c`), event codes 7-9 and decoder, plus the WP5b hand-offs (decided 2026-12-15): expose `profile_executor_get_trim_drop()` in the start answer and `GET /api/profile_exec`; fork the live edit from the running copy through a new locked getter `profile_executor_get_running_profile(profile_t*)` (copies under `s_exec.lock`); move `live_edit_check_window`'s reference to the same source at the same time, or once WP9 writes trims into the working copy every edit after the peak is refused | WP2a-d, WP3, WP6b | 9.2 credit; 9.5 JSON and events; negtests 7 Decision 68 caller duties: (a) evaluate `witness_tc_suspect` BEFORE the solve of each look with NO learned inputs (`o` never from a learned-excess call; excess never includes learned excess); (b) keep a per-firing behind-mask latch in the run record (`witness_tc_behind_mask`, cleared per zone on `replaced_prev`) and feed it as `witness_trim_zone_t.odd`; (c) rewrite the zone input per look for an all-Upright requested zone with finite `dt_lo` and `witness_tc_lb_driver(o, z)` (`observed = true`, `dt_in_use = dt_cap = dt_lo`, `has_dt_cap`, `lb_only`) and set `tz.ahead = witness_tc_ahead(o, z)`; (d) `tz.step_c = witness_trim_flag_step_c(lag)` from `witness_tc_step_lag`; (e) set `has_scheduled_dwell` together with `scheduled_dwell_min`. |
| **WP8 Learned-offset store** (implemented; as built: `drivers/persist/witness_offsets_store.c/.h`, cfg-only `witness_off.bin` (pref_cfg_fs rev record, pure validator, same as `ct_verify_store`), per-zone `{l, n, meaning}`, meaning = hash of thermo_mask, tc_type, cal offset, sheath tau (no gain field exists). `get` validates against the LIVE zones config (`zones_config_witness_meaning()`, under the zones lock), so an unsaved or failed-save change still refuses a stale offset; an unknown stamp (0) serves nothing and refuses set/import. The one file read is `store_start()` from `nvs_load`; `started` latches only after a real read (unmounted cfg_fs: retried by set/flush/can_persist, never written over an unread file). `zones_config_store.c` reports the live stamps after every save attempt whatever its result, on refused-save paths and at load (RAM only: clears and marks dirty); `witness_offsets_flush()` persists from `zones_autosave_job` and once at boot; dirty clears only if the generation is unchanged. Factory reset erases under the store lock (`witness_offsets_erase_for_reset`). Backup `witness_offsets` `[{l,n,m}]`: pass 1 refuses bad values and a store that cannot persist (`witness_offsets_can_persist`); the commit is the last write step and keeps an offset only where `m` equals the restored zone's stamp (otherwise cleared and logged, an old backup without `m` clears all). `check_kiln_scope_cfg_mirrors.ps1` learned `*_CFG_ONLY_PARTITION` and cross-checks it against the scope list. WP9 wires route/undo/reset, WP7 the run-start `witness_offsets_get`; no event code) | `witness_offsets_store.c/.h`, invalidation hook, factory-reset list, backup export/import | WP2b, WP7 | 9.5 store and backup; negtests 8 |
| **WP9 HTTP route (implemented, see "WP9 as built")** | `profiles_live_witness_http.c` (all actions on the WP4 core), shared `LIVE_GEN_STALE_MSG`, route tier row | WP4, WP5b, WP8 | 9.2 route; URI cap and tier checks; negtests 9 Decision 68: the apply diff check uses the same `tz.step_c` (and `ahead`) as the preview solve. |
| **WP10 Web UI (implemented, see "WP10 as built"; re-review fixes `71424c59c` .. `7a864db40`)** | icon, dialog, sentences, plans, confirms, look-again time, hot-start "?", stale clear, end-prompt line, zone-card trims, read-only trims with Clear on the live-edit page and profile view; `test_main_witness.js`, `test_live_profile_page.js` | WP9 | 9.4 and UI checks; headless web sweep at 360 and 480 px with 1 and 3 sets, no clipping under the graph; negtest 10 Also: persist `tc_run` (the run's tc_suspect summary) into the finished-run record, because the witness record is RAM only and a finished-run read has no other source (WP9 returns `tc_run` only while the record lives). The page offers the learned start (`learned_start.available` from setup, preview and apply with `learned_start=1`) when the peak segment starts, or at setup if the run is already on the peak ramp. |
| **WP11 (optional) Tooling: DROPPED (owner rule: device bugs only, no PC-side tooling)** (not the look prompt of "WP11 as built" below) | PcTools MCP `profile_live_witness(setup\|preview\|apply\|learn_undo\|reset_learned)`; bench case WEB-WIT-01 (read-only icon) | WP9 | pytest; no hardware without the owner |

**WP7c as built (2026-12-16, decision 68 caller duties; `witness_record.c/.h`, wrappers `profile_executor_witness_tc_*`).** (a) `witness_rec_tc_eval_ctl` marks each set observed at THIS apply (BENT `dt_new`, UPRIGHT_LB finite `dt_lo`, else NONE; status OK only) with NO learned inputs and wipes the whole output on `zones_differ`; `witness_rec_tc_eval_disp` adds the learned data and also evaluates an IMPLAUSIBLE look (look answer only, never control). (b) `odd_mask` in the record. The commit recomputes the control output itself from `inf` (the caller passes inputs, never outputs), clears the zone on `replaced_prev`, then ORs `witness_tc_behind_mask`; a preview never latches, and a re-setup that unplaces a zone clears its bit. Freshness: `witness_rec_tc_token` (run_id, gen, seq; 0 without a setup) is taken with the eval and checked by every commit, so a commit before an eval, after a gen bump / re-setup / new run, a duplicate or an older look is refused. `witness_rec_commit_look` (wrapper `profile_executor_witness_commit_look`) validates the tc token and every zone token first, then does the per-zone `witness_rec_commit` and the tc commit, all or nothing. M1: `tz.ahead = witness_tc_ahead` per look, never latched. (c) the same fill rewrites a requested look-again zone with finite `dt_lo` that `witness_tc_lb_driver` names (`observed`, `dt_in_use = dt_cap = dt_lo`, `has_dt_cap`, `lb_only`). (d) `tz.step_c = witness_trim_flag_step_c(witness_tc_step_lag)`, 0 when unflagged. (e) was `witness_rec_solve_fill` (WP7b). `tc_last` (latest committed look) and `tc_run` (OR of reasons, largest excess per zone and direction) are in the record (the look's own excess apart from the learned excess; about 130 B of PSRAM; `profile_exec_status_t` unchanged). `profile_executor_witness_tc_summary()` hands both out; `witness_rec_tc_items()` builds `tc_suspect` (per zone at most one item per direction, 8 entries: behind / behind_at_least / learned_behind and ahead / learned_ahead; behind and ahead show the look's own excess, learned items the learned excess).

**WP9 as built (2026-12-16; `drivers/http/profiles_live_witness_http.c/.h`, host test `test_profiles_live_witness_http.c`).** One route `POST /api/profile/live/witness` (ADMIN tier, restore fence like the other live routes; `system_mode_gate_check` is not called there, so the call-site allowlist is unchanged) with `action=setup|preview|apply|learn_undo|reset_learned`; form body, one per-request PSRAM block, a static route lock. No zone chosen is 400 `no_zone` (never zone 0). Preview and apply share one recompute in the WP7c order (tc eval, then per zone `witness_rec_zone_input`, then `witness_rec_tc_zone_fill`, then solve); a preview never commits. Apply: stale checks (seq, live generation with the shared `LIVE_GEN_STALE_MSG`, `expect_dwell_min` within 1 min, `expect_trims` within 0.5 C), `witness_candidate_diff_trims_ok` with the solve's own `tz[]`, `live_edit_apply` only when something changes (core first, so a HARD refusal leaves the record untouched), then one atomic `profile_executor_witness_commit_look`, then the learned-offset write (`saved:false` when the write fails, the correction stands), events 7-9. New executor API: `profile_executor_witness_look_inputs` (one locked copy of the measured inputs) and `profile_executor_witness_set_lz0` (L_z0 reset on undo, reset_learned or a store invalidation). Deviations and open items: the learned-start solve (decision 62, owner 2026-12-14 "learned offset from start") has no trigger in the plan; as built (review ruling) it is a CONFIRMED correction like any apply (sec 7.1): `setup` only reports `learned_start:{available,dwell_new_min,plan,trims_c}`, the page previews with `action=preview&learned_start=1&seq=` and applies with `action=apply&learned_start=1&seq=&gen=&expect_dwell_min=&expect_trims=&plan=`; the record's one-shot token is taken only after the live edit went in (a refused apply leaves it), it needs the run-level `look_committed` latch to be clear (unplacing a zone never clears it), not dwelling, the peak segment, no hot start, a placed zone with a learned offset; same solve, caps (45 / 120), diff check and HARD validation; a code-7 event with the note `learned start` records it; cone set: always from the ORIGIN schedule (the record's scheduled hold, no trims), so a re-setup after witness minutes keeps the set, and a changed set clears the anchoring adds (`anchor_lost`); `witness_offsets_ready()` (WP8 store) tells "not read yet" from "no offset": while it is false no learning write is made (`saved:false`) and L_z0 is kept; the preview's learn target is the record's exact `witness_rec_learn_target_preview`; a commit refused after the live edit still counts the added minutes (fail-safe); the core's text is escaped and cut on a UTF-8 boundary, an unmounted cfg answers 503; open plan-level item: `learn_undo` restores the learned offset only, it does not remove a misread look's interval from the record (the firing's own later solves still use it); the record is RAM only, so the run summary is `tc_run` in every answer and a finished-run read is a WP10 item; L_z0 comes from `witness_offsets_get` at the first setup of a zone, not at run start; hot-start anchoring adds are kept in a route-static run-tagged table (`anchor_lost` fails closed); the preview learn target is an approximation, the apply uses `commit_look`'s exact one; the httpd stack check reports a false path (call12 decoded from jump-table data inside `mbedtls_ecp_group_load` into `uart_protocol_rx_task`, layout dependent) that is not in this change's code. Review-2 additions: the confirmed learned start is spent with `profile_executor_witness_spend_learned_start` (marks the single solve taken, bumps seq, leaves NO token, so a later look-again never carries the learned start); it runs the refusal eval too (`peak_changed`, `past_peak`, `zone_invalid` refuse in preview and apply, an unobserved pin is normal there); the origin hold for the cone set is the record's `origin_dwell_min` (the stored slot's peak hold captured at run start, so a resume after a reboot does not use the previous run's added minutes; the ramps are the working copy's, an Edit that moved the peak is refused as `peak_changed`); an unread store leaves L_z0 unset at setup (`lz0_set` false) and the first look after the store is ready takes `L_z0 = l_cur` before any learning; no undo state is saved while the store is not ready; each apply makes one store start attempt (`witness_offsets_can_persist`) before the learning write, and the preview shows no learning step while the store is not ready; `look_committed` is set by every commit, look-again included (conservative, bounded, owner ruling). Test coverage of the "ahead flag dropped" mutation: the solver level is `test_wp7c_caller_duties_hold` (WP7c); the route-level AHEAD diff refusal is the forged `wit_apply_prepare` test (`test_prepare_forged`), because no HTTP input makes the solver raise a flagged zone.

**WP8b as built (2026-12-16, Opus re-review of the WP8 store; `witness_offsets_store.c/.h`, `zones_config_accessors.c`, `zones_config_store.c`, `safety_cfg_store.c/.h`, `kiln_cfg_store.c`, `backup_import.c`, `zones_http_pid.c`, `profiles_live_witness_http.c`; no field kiln has the files yet, so the stamp hash changed without a migration).** H1: a J7 (safety-TC) zone's stamp hashes the PICO's `tc_type` (0x0105, `zones_get_safety_pico_tc_type`) and the Pico's `tc_offset_c` (0x010A, new `zones_get_safety_pico_tc_offset_c`, same `safety_cfg_store` mirror scan), not the zone's own dead `tc_type` / `cal_offset_c`; either value unfetched gives the unknown stamp 0 (serves nothing, set/import refuse, nothing is cleared). `safety_cfg_store` calls a registered refetch listener after every landed refetch (`zones_witness_on_pico_cfg_changed`: re-reports the live stamps, RAM only, and queues the persist on the flash worker when something went dirty). `tc_suspect` shares the stamp: `tc_suspect_get` now holds the stored latch while the live stamp is UNKNOWN (fail closed: a BLOCK keeps refusing a start) and releases it only when a KNOWN stamp differs. M1: `kiln_cfg_store_apply` calls `witness_offsets_clear_all()` after a successful import (a different kiln config must not inherit offsets; the tc_suspect latches are left alone); the zones hook passes the `gone` mask (thermo_count lowered) to `witness_offsets_zones_changed_ex`, so a zone disabled then re-enabled starts with no offset. M2: an unusable `witness_off.bin` (bad content, or `WITNESS_OFFSETS_READ_RETRIES` = 3 consecutive read errors) is treated as empty and overwritten by set / import / the boot flush (as `tc_suspect.bin`); `can_persist` no longer reports a bad file, backup pass 1 never refuses on this store and the commit logs a warning and goes on if the import cannot persist; `erase_for_reset` clears `s_file_bad`. M3: `witness_offsets_set_ex(zone, l, n, &ram_changed)` separates "nothing changed" from "RAM changed, write failed"; a failed set / import / `clear_all` queues `witness_offsets_flush` on the flash worker through a registered requester (the table stays dirty); `tc_checked` answers `ok:false` (500) when the clear did not happen; WP9 `reset_learned` / `learn_undo` apply `set_lz0` whenever RAM changed even if the write failed. L1: `witness_offsets_store_init()` runs unconditionally from `nvs_load` before the trustworthy branch (the lazy init stays only as an idempotent fallback). L2: the calibration offset is quantised to 0.01 C in the stamp. L4: a zone with no TC (mask 0) has the unknown stamp; the blob validator rejects `n > 0` with meaning 0. L3 (accepted by design): restoring an older backup brings back a learned offset the user had reset since, when its stamp still matches the restored zone.
**WP8b round 2 (Opus review fixes).** M-a: `witness_offsets_clear_all()` on an unread store holds a pending flag that the first real read applies (and marks dirty); `kiln_cfg_store_apply` clears only when it switches to a DIFFERENT config id (LOW-6: re-applying the active one keeps offsets). M-b: only content that was read and fails to parse or validate (bad bytes, newer version) is "unusable"; a read/open error never is (the store stays unread, serves and writes nothing, no retry count). Load never marks dirty; an unusable file is replaced only by an explicit set / import / clear / run-end mark, after one copy to `witness_off.bad` (`tc_suspect.bad` for the latch; both go with the factory reset). M-c: the refetch listener does the RAM reconcile only and, when the offsets table OR the tc_suspect store is dirty (including a pending mark noted while a J7 stamp was unknown), posts the flush with the non-blocking `uart_bridge_ext_post_on_flash_worker` (never awaited: safety_poll_task is the heartbeat sender); a refused post leaves the tables dirty for the next zones save or refetch. LOW-1: `tc_suspect_store_init()` next to the witness init. LOW-2: no migration is needed for the stamp change; no device carries WP8-era files (the kiln runs 97e2a208e). LOW-4: import skips a zone whose live stamp is unknown (both stores) instead of refusing everything. LOW-5: `reset_learned` / `learn_undo` move L_z0 unless the store refused before taking its lock. P1: `tc_suspect_import` never replaces a current latch with a weaker state and leaves pending marks alone. P2: a J7 pending BLOCK noted at run end with an unknown stamp stays pending (it blocks the next start) and is persisted by the posted job once the Pico values are known. Open item (documented, left as is): while `tc_suspect.bin` is unread (cfg_fs unmounted at boot) the latch fails OPEN for stored latches; only a run-end pending mark of this boot blocks.
**WP9 call order.** Per look: `eval` (token) -> per zone `witness_rec_zone_input`, THEN `witness_rec_tc_zone_fill` (the fill rewrites the zone input; the reverse order loses the lb rewrite, pinned by a test) -> solve. The preview runs eval and fill and never commits; the apply recomputes the same way and commits through `commit_look` (the tc commit runs after the zone commits succeed). A record-only or no-change accepted apply still commits. The anchoring and learned-start solves never call eval or commit (the learned-start fill passes `o_ctl = NULL`). `inf[z]` is NULL for zones not in the request. WP9 copies `tc_run` into the stored run summary at run end.
Differences from `sim_witness.c`: the harness latches when it evaluates the look, even if the apply is later rejected by the diff check; production latches only with an accepted apply. The harness evaluates after the refusal gate, so an IMPLAUSIBLE look is never evaluated there; production evaluates it for the display output only. Tests: `test_witness_record.c` WP7c, `test_witness_trim.c` `test_wp7c_caller_duties_hold` (fill -> solve: AHEAD never raised, lb never lowered, no shortening, odd relief, call order); negtests all caught.

Bench verification (owner-approved, after WP10): a real cone-6 or cone-10 firing with a witness set
at the spy hole, recording predictions, observations, corrections and the cones on unloading.

---

## 11. Owner decisions and open questions

Decided 2026-12-13 (each is already written into the sections named):
1. Cones ahead shorten the hold (4.4). 2. 60 min per correction, 120 min added per firing (4.4).
3. Corrections allowed while finish-short is latched (4.7). 4. No default zone; sets placed and
zoned every firing, not remembered (3.3). 5. Learn in v1: 3 C / 25 C soft with an extra confirm,
50 C hard; one stored step per zone per firing (7.1). 6. Self-supporting cones only (3.4). 7. Fixed
set, builtin names ignored, firing cone forecast-closest and frozen at setup (3.4). 8. Lengthenings
capped by guard cones at the chart-point guard F + 0.10 (decision 44), with the cap sources of 4.4. 9. Learned offset per zone; up to one set per
zone; all sets or one pinned set; unobserved sets cap but never drive; a pinned set may shorten
alone; a declined big step still applies the hold change (4.4, 7.1). 10. Per-zone peak trim in v1,
in the forked profile (4.8). 11. Saved profiles keep trims, read-only with Clear trims (4.8, 6).
12. Trim bounds 10 C / 25 C / ceiling less 10 C / no positive trim at duty 0.85 (4.8). 13. Orton
cone states (3.2). 14. Hot start re-anchors on the next observation; caps from the origin (3.6).
15. Stale saved trims: option (a) below (decided 2026-12-13). 16. The guard is always the next-hotter
cone, also for firing cones 1 and 2; the tight guard cap there is accepted (3.4). 17. A rising rate-0
segment is forecast at a caller-supplied achievable rate, 60 C/hr when unknown (4.4; technical
decision, error on the under-fire side). 18. A set is eligible only when F_guide >= 1 > F_guard and
|ln F_firing| <= ln 4 (3.4).

WP2a technical readings (2026-12-14; where the text was ambiguous the safer, under-fire reading was taken):
19. The `r_now` and every forecast read dwell elapsed through `witness_dwell_elapsed_min` (0 unless
dwelling in the peak segment). 20. `new dwell_min` is `ceil(elapsed + r)` (lengthening at the guard cap: `floor(elapsed + r_cap)`, never below old, so the guard is not held past its limit) then clamped as integers to old
+-60, at least `ceil(elapsed)`, at most 1440 and, lengthening, at most old + headroom (the ceil could otherwise beat the 120 min limit by 1 min), so float noise cannot exceed the diff check; the 3 min
deadband is applied after that clamp. 21. A faulted placed set neither drives, caps nor blocks a
shortening (it would otherwise block `observe_all` forever); an inference BAD_INPUT is refused as `bad_input` (see 24).
22. A pinned set with a faulted zone is `zone_invalid` before `pinned_unobserved`. 23. A
zone exactly 100 C below the peak target is allowed; more is `too_early` (gate on the observed sets
only). 24. `limited_by` ties name the earlier of guard_cap, corr_60, firing_120; `elapsed` is unreachable
for a rule result (r >= 0) and exists only as the defensive floor; a hold already at or past its scheduled end (elapsed >= dwell_min) while dwelling in the peak returns ok with no change (amended WP2e: a 0 min hold not yet dwelling is correctable, 38); a non-finite elapsed is not ok. An inference BAD_INPUT is `bad_input` (400), a caller bug, never a cone-number hint. A NaN zone temperature is `too_early`. WP9 note: the route checks `added_min` <= headroom before applying. 25. The solve has no pre-check that
`witness_seg` is the peak; `witness_refusal_eval` (`peak_changed`) does. 26. `shorten_trim_first` is an
input for WP2c (a driving set ahead beside a positive trim holds the shortening). 27. Not in WP2a:
the preview's "unpinned sets forecast to end short" naming (needs the caller's per-set results).

WP2b technical readings (2026-12-14):
28. WP2b learning (technical, conservative readings, `witness_learn.c`): the 25 C soft total never forces a step larger than the step limit, so its bound is max(25, |L_z0|) (a zone already beyond 25 C after a confirmed big step cannot move further out without `learn_big`); the 50 C hard limit clamps the result (the 50 C refusal of an implausible dT lives in inference, which learns nothing); `far` uses the current `L_z`, not `L_z0`, and the pre-update `n_z`; `exceeds_soft` (asks for the second confirm) is set when the hard-limited result differs from the soft-limited one; `n_z` is passed in and returned incremented once, on the first update of the firing.

WP2d technical readings (2026-12-14):
29. WP2d readings (conservative, 2026-12-14): `t_x` is solved by the 4.3 interval rule with the 1.5 C
widening applied to the offset in use (lower bound at d0 - 1.5, upper at d0 + 1.5), `t_x` in [0, 10080]
min; an order violation is its own result (`WITNESS_TX_ORDER`, 400 `order`); lo = hi = 0 gives t_x = 0 (conservative); all three cones Upright, or no bent cone, leaves
the set unanchored (look again); a request that includes any unanchored set, or whose correction is driven by one, is anchoring-only for every
set in it (fail closed on missing inputs) (no hold, trim or learning), an apply whose requested sets are all anchored is a normal
correction; a zone with no anchored set caps with the largest anchored `t_x`, NaN on a hot start with none anchored (lengthening refused), 0 when not a hot start.

WP2c technical readings (2026-12-14; safer under-fire reading where ambiguous; new files `witness_trim.c/.h`):
30. A coupling neighbour rise is `g * max(0, total trim of the neighbour)` (a negative trim's cooling is never credited), on guard-cone forecasts only, never a set's firing forecast, for every plan including Hold (the trims already in place count). Coupling 0 means "not measured": gain 0.5. The lengthening is cut (rounded down) to the tightest neighbour-rise cap judged against the INTEGER hold, and every plan (Hold and Trim + hold) obeys the guard cap: each capping zone's guard F at the final integer hold is below 1, or was already 1 or more at the current schedule's remaining hold and is not worse. Validity of a Hold plan is the guard check on the integer hold; whether it reaches `r_need` is only the `meets` flag (amended WP2e, 36). 31. The raise limits (ceiling less 10 C, finish-short latch, duty 0 <= duty < 0.85, `ff_k_dc` model duty 0.95 on max(new, new - now)) bind every raise (new > now), whatever the sign of the trim; a reduction is exempt. Resolution, 25 C, 10 C step and eligibility always apply. NaN or negative duty refuses a raise. 32. Trim plan: smallest raise per driving set behind; for a driving set ahead beside a positive trim, a reduction (at most 10 C, smallest sufficient value, at least 0); a negative trim on a relay-driving capping zone that is not raised, until its guard F is below 1 (a driving set ahead with its own guard at F >= 1 also gets one, reading 41); valid only if it changes a trim, every driving set still reaches F = 1 on its final trim and the spread bound holds. Trim + hold: raises at their bound, the zone that limits the hold at its lowest, spread shrunk in 0.5 C steps, then the hold rule on own trims with the lengthening cut to the neighbour-rise guard cap (rounded down, never above the earlier clamp); valid if it changes a trim and the guard cap holds on the final integer hold; `meets` (the integer hold reaches every driving set's `r_need`) is a flag only (amended WP2e, 36). 33. Recommendation: "another set or zone down" = a driving set not behind already down, or the hold capped (`r_cap < r_need`) by a zone not behind; fallback order Hold, Trim + hold, Trim. 34. `shorten_trim_first` is computed inside the trim solve (a driving set ahead with trim > 0) and overrides the `witness_solve_in_t` field. 35. `profile_t` has no trim fields until WP5a: `witness_candidate_diff_trims_ok()` takes the trims and `trim_seg` beside the profile (the candidate's own fields, n = `MAX31856_CHANNEL_COUNT`) and `cross_zone_max_delta_c`; `trim_seg` moves only with a trim change, a non-zero trim needs `trim_seg == witness_seg`, all-zero trims allow `witness_seg` or 0xFF.

WP2e (2026-12-14, from the WP3 sim diagnosis; each errs on the under-fire side):
36. B1: a capped or deadband Hold (and Trim + hold) is a valid plan; `witness_plan_t.meets` flags "reaches F = 1 on every driving set" and drives the "cones may still be under-fired" note. Reading of 4.8: "a plan that meets every set beats one that does not; otherwise the 4.8 order": the recommendation is first the 4.8 order over the valid plans that meet (the Trim plan always meets), and only when none meets, the same order over all valid plans. The guard check on the final integer hold is unchanged; a Hold with no driving set stays invalid. 37. Lengthening takes the interval's LOWER end as the new offset (smallest lag, least lengthening), mirroring the upper end for shortening; the 1.5 C widening and every other rule stay; the learning target still uses the midpoint. 38. B2: the early return for `r_now <= 0` applies only while dwelling in the peak segment; a 0 min peak hold observed in the final ramp lengthens. 39. C5: the stalled temperature enters the firing-cone forecast only when the zone's `stalled` input is set (finish-short latched or the executor's stall detector, EA C3), never a guard cone or `r_cap`; otherwise the planned setpoint. WP7 sets `witness_zone_in_t.stalled`, not `fc.stalled_peak`. 40. C4: an all-Upright observation is `look_again`: no correction, no learning (`learn_target` is NaN, so `witness_learn_step` changes nothing), and its interval is not recorded for the C6 intersection. 41. C7: reading of "smallest negative trim": the smallest reduction (first value down in 0.5 C steps) that brings the guard below 1 while the firing cone stays at F >= 1; when no value does, the most negative value that keeps the firing cone at F >= 1. A C7 reduction that breaks the spread bound removes an otherwise valid raise-only Trim plan (under-fire side; pinned, see reading 32). 42. C6: learning target from the intersection of this firing's widened intervals, latest interval if empty. 43. H1: the guard check on a final hold at or past its end runs with remaining hold 0 (trims in place, the cooling that follows); when the solve took the "nothing to correct" early return (dwelling in the peak, hold at or past its end), no Trim or Trim + hold plan is offered. The guard cap threshold was guard F_end = 1 here; decision 44 replaces it. Owner decisions 1-18 are unaffected except 8.

Owner decisions 2026-12-14 (WP2f):
44. (owner 2026-12-14) Guard cap at the chart-point guard F + 0.10: a lengthening stops where the guard cone's forecast F_end reaches `F_guard_chart + 0.10` (sec 4.4), not F = 1; the same limit in the guard checks (the "already at the limit and not worse" baseline), the neighbour-rise cap and C7. Guard cone states and eligibility keep F = 1. One helper: `witness_guard_limit_f`.
44a. (technical reading of 44, coordinator 2026-12-14) The guard limit uses a FIXED 60 C/hr chart reference, independent of the profile and zone, and is capped at F = 1: `min(1, guard F at the firing cone's chart point + 0.10)`. Reason: the per-cone kinetics fits extrapolate outside 15-150 C/hr, where F_guard + 0.10 would exceed 1 (cone 3 1.08 at 500 C/hr, cone 1 1.09 at 5-10 C/hr) and loosen the cap. Computed once per cone set.
45. (owner 2026-12-14) Half cones are never the firing cone (3.4); a half cone that is the forecast-closest match yields the nearest whole cone. Guide and guard still skip them.

46. (owner 2026-12-14, D1) Offset inference: intersect the widened intervals of all of the firing's non-look-again observations of a set, take the midpoint; replaces the edge rule (37). Empty intersection is a contradiction. 47. (owner 2026-12-14, D2) Setless zones cap at the median of the observed sets' offsets (none: bare TC). 48. (owner 2026-12-14, D3) Learning target is the midpoint of the intersection, still soft-step and hard-limit bounded. 49. (owner 2026-12-14, D4) A re-observation may withdraw witness-added minutes: new dwell = max(scheduled hold, min(current dwell, new cap)).

WP2g technical readings (2026-12-14): 50. An all-Upright observation whose interval lies wholly beyond 50 C is refused as implausible before the look-again return. 51. In `witness_trim.c` `hold_meets`, a shortfall under the 3 min deadband counts as meeting (no +10 C Trim + hold for a 1.3 min shortfall). Reading of 51 (coordinator): the deadband tolerance applies only when the shortfall is purely the deadband (`!changed` and `r_need - r_now` under 3 min); a guard-cap cut stays "not meeting" (36). Readings 46-49, decided by the coordinator: (1) a half-open intersection keeps least-correction (d0 / L_z0 when inside, else the finite end); (2) an even-count median is the mean of the two middle values; (3) only observed sets in ok zones count, and a set observed only all-Upright (look-again) is not observed; (4) the scheduled hold is an explicit input; (5) the withdrawal runs before observe_all / trim-first and is cap-driven; (6) P1 keeps LENGTHEN and `dt_new = lo` on the refusal, `learn_target` NaN. WP7 notes: record the interval of every non-look-again observation and call `witness_infer_firing` (when it answers `replaced_prev`, restart the zone's recorded intervals from that look and copy `dt_cap` to `witness_zone_in_t`); own `scheduled_dwell_min`. The earlier note "a recommended Trim keeps the dwell, so added minutes over the cap stay under a Trim plan" is superseded by reading 57.

Owner decisions 2026-12-14 (third round, WP2h):
52. Cautious cap: the midpoint still drives the firing need, trims and learning, but lengthening never goes past what the cautious (lower) edge of the firing's interval intersection allows on the guard: in `witness_hold_solve` the guard cap uses the lower edge (scoped to the hold solve; the diagnosis found applying it everywhere flips W1 and W8@C to Trim plans). Owner accepted: one-look firings under-fire (F 0.75-0.93); looks at 50%/90% fix it.
53. One witness correction adds at most 30 min to the hold (was 60); a later look can add more.
54. Cone sets per zone are OPTIONAL and never forced or prompted; setless zones keep the median rule (47); owner: "0.14 cone over/under seems small": the W4 single-set case (+0.14) is accepted.
55. A contradicting later look replaces the earlier ones (latest look wins) instead of being refused as an empty intersection. (Diagnosis measured W9 0.837 under R.)
56. A learned offset adjusts the planned hold from the start of a firing, before any look, within the guard cap and the 30 min per-correction limit; looks still refine it.
Coordinator technical readings (WP2h): 57. The D4 withdrawal ceiling (49) also applies under Trim and Trim + hold plans (owner wording "whatever r_need is"); the WP7 note that a Trim keeps the dwell is superseded. 58. Hold is recommended when every driving set is ahead and the Hold plan shortens and is valid (fixes W8@L where the trim solver picked a negative trim over shortening).
WP2h coordinator rulings on the open readings (recorded under 52-58, no new numbers): (1) 56 cap `min(L_z, 0)` kept: dT > 0 means the cones are behind the thermocouple and a larger dT loosens the cap, so it is never looser than the bare thermocouple; (2) 56 scope kept (only while no placed, ok set is observed), now keyed on `witness_zone_in_t.has_learned` (set by the caller when the zone has at least one learned firing; zero-initialised = not learned), so `L_z` = 0 learned drives at the bare TC; (3) 55 API sufficient, the caller duties are the WP7 notes above (restart recorded intervals and the learning list after `replaced_prev`); (4) 53 add-limit 30 applies to lengthening only, shortening and the diff check stay 60; (5) 57 `meets` is recomputed at the cut hold and the trims are sized for it (the earlier "not recomputed" reading is withdrawn); (6) 52 with no finite lower edge keeps the midpoint: a more cautious fallback would change nothing because every constrained cone is Down; (7) an unset `has_dt_cap` falls back to the 44-51 midpoint cap, so WP7 must set it; (M1) before any placed, ok set is observed, Trim and Trim + hold are invalid and Hold is recommended.

Owner decisions 2026-12-14 (fourth round, WP2i):
59. (owner 2026-12-14) "45 min per correction": one witness correction adds at most 45 min to the hold (decision 53 said 30; shortening and the diff check stay 60). `WITNESS_ADD_MAX_MIN` = 45, `limited_by` `WITNESS_LIM_ADD_MAX` (JSON `add_max`, the old `add_30` value, same numeric enum value).
60. (owner 2026-12-14) "Coneless zones follow the learned zones' limits before the first look": while no set is observed (the learned-start solve), a zone without its own cone set takes the median (47) of the learned zones' caps, not the bare thermocouple; and an unobserved learned set caps at its learned offset `L_z` (was `min(L_z, 0)`) whenever that set is unobserved, also after other sets are observed (the trim guard paths inherit it), only together with the decay of 61.
Coordinator technical readings (WP2i): 61. Guard-forecast decay (decision 52 scope only, `r_cap`): when the cap offset `dT_cap > 0` the guard cone is forecast at `WITNESS_GUARD_LAG_DECAY` = 1/3 of it over the peak dwell (trim slew and hold); the "now" part and any remaining ramp portion to the peak keep `dT_cap`; negative offsets are unchanged; `r_need`, the trims, the learning and the midpoint (46) are unchanged. Measured in the WP3 sim (Opus diagnosis `wp3diag4`): the per-look intervals contained the truth 287/287 and 499/499 times, so inference is not the cause; the over-fire came from holding the cumulative offset constant over the hold, while the lag between thermocouple and cones keeps falling (tau of the lag decay 85-95 min at 150 C/hr). Measured minimum true future-lag fraction 0.30-0.33. Candidates (`candidates_table.txt`): lambda 1/3 is the largest value with zero over-fire on every gate grid, denser looks included; 0.5 fails W7 FULL with extra looks. Lambda 1.0 is the old behaviour (W7 FULL pass/over/under 93/2/25, max guard excess +0.056, against 76/0/44, -0.043 as landed with 1/3, 45 min and decision 60; with extra looks 98/6/16 against 98/0/22). Under-fire cost of the decay (reported, coordinator accepted 2026-12-14, owner informed): W7 FULL under 25 -> 44, W2 firing F min 0.753 -> 0.658, W11 load node 0.753 -> 0.658, W3 1.5x load node F 0.870 (W3 all-pass fails, restated in WP3). Lambda 0.40 at 45 min gives 79/0/41 with max excess -0.002 (thin margin); 0.5 over-fires. The decay is applied for good from the peak dwell on; a caller passing post-peak segments gets them forecast at dT/3 too (more guard F, so only ever toward under-fire). (Value superseded by decision 63: 0.40.)
62. (coordinator, review HIGH) `witness_solve_in_t.learned_start`: a set drives at its learned offset (decision 56) only when the caller sets it, and WP7 sets it only on its single learned-start solve per firing. Zero-initialised = off (fail safe): without it a learned-only correction would be re-applied at every look-again (sec 4.3 "look again makes no correction"). A request where every set answered look-again has no driver: `WITNESS_NOTE_NO_DRIVER`, recommendation NONE, nothing changes. The gate sits in `witness_hold_solve`, so `witness_trim_solve` is covered.
63. Owner 2026-12-14: guard-forecast decay 0.40 (looser than the coordinator's 1/3) for less under-fire; thin margin accepted. `WITNESS_GUARD_LAG_DECAY` = 0.40; decision 61's mechanism is unchanged, only its value (61 is superseded in value by 63). Measured in the WP3 sim (production source, 45 min per correction, WP2k; `wp3diag4`), ok / over / under cells, max guard excess, median firing F, 1/3 then 0.40: W7 FULL 76/0/44, -0.043, 0.993 then 79/0/41, -0.033, 0.994; W7 FULL + extra looks 98/0/22, -0.011, 1.024 then 97/0/23, -0.002, 1.020; W15 37/0/83, -0.022, 0.888 then 38/0/82, -0.010, 0.895; W15 + looks 40/0/80, -0.043, 0.896 then 38/0/82, -0.034, 0.908; T8 48/0/192, -0.049, 0.487 then 48/0/192, -0.026, 0.497; T8 + looks 50/0/190, -0.034, 0.535 then 52/0/188, -0.051, 0.535; W2 0/0/8 (firing F 0.658-0.919, median 0.816) then 0/0/8 (0.674-0.919, median 0.816); W3 6/0/2 (F min 0.870, median 1.035) then 6/0/2 (F min 0.886, median 1.035); W11 (single firings, no cell counts) load node F 0.658 then 0.674, centre node 0.859 then 0.859; LRISK at C no looks 24/0/12, F median 0.983 then 24/0/12, 0.983; at C with W7 looks 45/0/15, 1.020 then 45/0/15, 1.020; at L no looks 5/0/31, 0.863 then 8/0/28, 0.896; at L with W7 looks 33/0/27, 0.966 then 38/0/22, 0.981. No gated grid over-fires at 0.40; W10 (report only) 12/16/32, +0.089, 0.885 then 10/18/32, +0.102, 0.885. The margin is thin: W7 FULL with extra looks has max guard excess -0.002.
64. (coordinator, Opus re-review of the WP3 harness) The D4 ceiling invariant uses the r_cap of the plan the apply took (`plan->hold.r_cap`), not the Hold plan's. A trim plan carries its own, higher cap for the same zones (cell v7, 3x load, 60 C/h, 30 min hold, load node: plan r_cap 33.0 against Hold 25.2); production was right, the harness read the wrong cap and flagged one violation in T8@L.
65. (coordinator, owner tentative target of +/-0.35 cone, a balance study is running) T8 and T8+ on both nodes get the same accepted residual as W15: at most 3 over-fire cells, max guard excess at most +0.05 (`W15_MAX_OVER` / `W15_MAX_EXC`). Measured: T8+@L 2 cells at +0.000 (cell v4, 3x, 150 C/h, 30 min), every other T8 grid 0 cells.
66. (owner 2026-12-14, "within +/-0.35 cone of the target, either side") The sim_witness gates switch from the firing F >= 0.95 / guard excess <= 0 rules to the equivalent-cone rule: a cell passes when the achieved cone is within +/-0.35 cone of the target (mapping and cell-miss selection in sec 9.3; unit-checked by `CONEMAP`). The old F / guard counts stay printed as info. Residual of 65 / W15 restated in cone terms: at most 3 cells more than +0.35 over, none beyond +0.50 (T8+@L measures 4, max +0.367: gated at 4, recorded). Under side: cone-under count at most measured + 1, under depth (sum of the under-miss in cones) at most measured + 5 %; the single-run floors are cone floors (all cases meet -0.35 today). Measured table in sec 9.3. The over-fire criteria of W1, T1, T3, T4, T9 are unchanged (old guard form); the single-run cases W2, W3, W9, W11, W13, W14 are gated on |cone_miss| <= 0.35 with measured floors and ceilings (review 2026-12-15, sec 9.3; their guard-form value is info). Negtests via `tools/negtest.ps1` with `-ExpectPattern`, all CAUGHT with the baseline passing: mapping sign flipped (`FAIL [CONEMAP]`), band 0.35 -> 0.45 (`FAIL [CONEMAP]`), cone-under bound tightened (`FAIL [W15@L:under]`), depth bound tightened (`FAIL [W15@L:depth]`), over residual 3 -> 1 (`FAIL [W7+]` / `[T8+@L]`), beyond-far limit 0.50 -> 0.30, hottest / coldest selection swapped (`FAIL [CONEMAP]`), a single-run floor tightened (`FAIL [W11@L:floor]`).
67. Owner 2026-12-15: late look. A firing with NO hold at the peak (hold 0) gets one more look `WITNESS_LATE_LOOK_LEAD_MIN` (10) min before the peak (`witness_late_look_lead_min` in `witness_cone.c`; TEXT CORRECTED by WP11, 2026-12-16: the first build had the lead and a clock-time `witness_late_look_due_s` but NO production caller and no page prompt, so only the sim took the late look. The trigger is now `witness_look_reached` on the live shared setpoint (rate > 0) or the lagging zone's measured temperature (step peak), latched by `witness_rec_look_due_tick`, see "WP11 as built"; `witness_late_look_due_s` is deleted; hold-0 is the ORIGIN plateau hold, never the current dwell. The sim now takes the late look as a clean look added where the cell's looks are built (`obs_plan`), calls `witness_look_reached`, and `WP3_NO_LATE_LOOK=1` gives the base). Its only other look (ramp, 30 min before the peak) comes before the cones have bent, so such firings under-fired; firings with a hold are unchanged; T8@L is a hold-0 grid and its under-fire went 165 -> 161 (not worse). Measured (full tier, cone node, 17 looked grids summed, base -> new pass/over/under): 1535/179/866 -> 1594/180/806 (the one extra over-fire is in W10, a report-only grid, max over unchanged +0.534); W7 110/0/10 -> 116/0/4, W7+ 108/2/10 -> 114/2/4, W15@L 94/0/26 -> 103/0/17, T8@L 75/0/165 -> 79/0/161 (worst under -1.780 unchanged), T8+@L 78/4/158 -> 84/4/152; worst over +1.789 (T8H) and worst under -1.780 (T8@L) unchanged; all 280 sim checks pass, no bound loosened. No new prompt or LCD screen: it reuses the ramp look.

68. Owner 2026-12-15 (TC-fault under-fire, option 3 "min2", study in the 2026-12-15 tcfault measurement; rebuilt to match the study harness exactly: TCF_ODD=-1 RELIEF=10 UPLB=1 STEPGATE=1 STEPK=1 STEPMAX=25 W0=1, ODDTRIM, FOLLOW, RAMPTRIM, FLAGONLY, SLEWK off). When one zone's thermocouple reads 10-30 C high the zone under-fires because the solve raises every behind zone (healthy neighbours 5-9 C behind from load lag) and the raised neighbours tighten the guard cap. Rules, all driven by `witness_tc` at the look (sim: `WP3_NO_TCMIN2=1` gives the base; every latch, step and e2 decision needs `!zones_differ`; the learned inputs stay 0 for this evaluation): (1) odd-by-flag: `witness_trim_zone_t.odd` is the only latch, set when a zone is flagged BEHIND or UPRIGHT_LB at any look of the firing (`witness_tc_behind_mask`; AHEAD never latches and never triggers it). While any zone is odd the Trim + hold raise loop does not raise an unflagged behind zone (nothing else is waived: the Trim plan, `behind[]`, other_down, the final F = 1 recheck and the Hold plan are unchanged); with no odd zone the solve is byte for byte today's. (2) relief (Trim + hold only, after the raise loop, before the capping block): when an odd zone is raised, every zone that is not raised, caps (`cap[i]`), is relay driving, is not `lb_only` and not odd goes to `max(lo, -10)` (`WITNESS_TRIM_RELIEF_C`, an absolute floor over the firing) and never above its current trim. (3) e2, per look, never latched: when this look requests the zone, the set is placed and look-again, `dt_lo` is finite and this look's witness_tc gives UPRIGHT_LB, the caller sets `observed = true`, `dt_in_use = dt_cap = dt_lo`, `has_dt_cap`, and `witness_trim_zone_t.lb_only`; `lb_only` skips only the ahead branch in `build_trims` (a lower bound never lowers a trim) and excludes the zone from relief and from the Trim + hold capping block. (4) d: a zone flagged BEHIND, AHEAD or UPRIGHT_LB at THIS look gets `step_c = witness_trim_flag_step_c(max(excess_behind, excess_ahead))` (`witness_tc_step_lag`), floored to 0.5 C and clamped to 10..25 C; unflagged looks 10 C; the 25 C bound, the ceiling and the grid are unchanged. (5) w0: `witness_solve_in_t.has_scheduled_dwell` (zero-initialised off; the old `scheduled_dwell_min > 0` sentinel applies without it) makes the scheduled hold explicit, so decision 49 withdraws also at a 0 min hold; the sim sets it always. The T6@L sim check separates a decision-49 withdrawal (limited by the guard cap, r_need above the remaining hold, `is_withdrawal`) from an ahead-set shortening; no other gate is loosened. The sim also uses the own-setpoint lock and arrival rule of the study harness (identical while no trim is applied). Measured (sim_witness full, cone node, same tree, base -> new pass/over/under; every other grid byte-identical, 280 checks 0 failed): T8@C 102/0/138 -> 153/0/87, T8+@C 106/0/134 -> 176/0/64, T8@L 79/0/161 -> 155/0/85, T8+@L 84/4/152 -> 171/4/65 (the 4 over cells are healthy and unchanged), faulty cells about 419/0/301 (study 421/0/299); mirror T8L@C 121/101/18 -> 126/99/15 and T8L@L 105/45/90 -> 106/46/88, mirror over 146 -> 145, pass/under 114/101 (study 114/145/101); worst over +1.458 and worst under -1.780 unchanged. Max-over margins in the final build (cone node): T8@C +0.256, T8+@C +0.305, T8@L +0.161, T8+@L +0.380, T8L@C +1.458, T8L@L +0.847; other grids unchanged from base. Review fixes (M1) an AHEAD-flagged zone is never raised (its wider step applies to decreases only; `witness_trim_zone_t.ahead`), (M3) `lb_only` now sits on `witness_zone_in_t` and a lower bound never authorises a hold shortening, lb zones are excluded from the decision-47 median, relief skips setless zones, `raise_allowed` counts only driving odd zones, the latch clears on `replaced_prev`. Max own setpoint stays peak + 25 C. Unit tests: `test_witness_trim.c` `test_decision68`, `test_witness_tc.c` (latch, step lag), `test_witness_cone.c` (w0).

69. Owner 2026-12-15 (TC-fault option 1, executor parts on top of decision 68; study tcfault_results G2w; review fixes 2026-12-16). Three parts, all gated by the witness_tc BEHIND / UPRIGHT_LB latch (`odd_mask`, never AHEAD, never learned): (1) an odd zone's trim may also GROW while the peak segment ramps or waits to arrive, only towards a POSITIVE goal (`zone_trim_applied_tick`, `in_trim_seg && (dwelling || ramp_grow)`); an approach-capped zone grows in the ramp only once its cap has caught up (cap < ramp rate: never), and then only by what is left of `cap * dt` after the moving base, so its own setpoint never climbs faster than the cap; (2) an odd zone slews at `witness_tc_odd_slew_c_hr(rate)` = max(rate, min(2 x rate, 240 C/h)) (the finish rate = peak segment ramp rate, 60 C/h when 0), in the ramp and in the hold, the approach cap still limiting it; (3) a look that flags a zone BEHIND or UPRIGHT_LB (never AHEAD) that has not asked before sets `witness_tc_sum_t.followup_min` = `WITNESS_TC_FOLLOWUP_LOOK_MIN` (10) in `tc_last` (0 otherwise and in the run latch); the memory is `fu_mask` (own bits, cleared per zone on `replaced_prev`, untouched by a zones_differ look). **WP9 / WP10 MUST schedule that follow-up look (look time + followup_min) and offer it: without it the sim's gain is about 70 % (without the follow-up the faulty under count is 241 against 214 in the first measurement).** **Forecast (WP9 caller duty):** the caller sets `witness_fc_in_t.odd_traj = witness_trim_zone_t.odd` for every zone; the forecast then follows the executor's real trajectory (`walk()`): the slew is `witness_tc_odd_slew_c_hr`, and while the peak segment still ramps with a goal above the trim in place the trim grows in the ramp (the own setpoint climbs at the ramp rate plus the slew, bounded by the goal), so the guard cap sees the heat the executor will really add. For a TRUE flag this is the executor's trajectory (the old unmodelled forecast was too optimistic about the guard, not conservative); for a false flag it makes the cap bind earlier. The forecast does not know the approach cap (it assumes the uncapped rate). MED-3: while ramping in the trim segment the terminal ease-off aims at the segment target PLUS the applied trim (`zone_taper_segment_target_c`), every other case is byte-identical. Own setpoint bound unchanged (25 C, ceiling), only reached earlier (about 30 min) and faster. Measured (`sim_witness`, default run, base = `WP3_NO_TCMIN2=1`, d68 = `WP3_NO_TCEXEC=1`, d69 = default; pass/over/under of 240): T8@C 102/0/138 | 153/0/87 | 185/0/55; T8+@C 106/0/134 | 176/0/64 | 193/0/47; T8@L 79/0/161 | 155/0/85 | 166/0/74; T8+@L 84/4/152 | 171/4/65 | 178/4/58 (faulty under 585 | 301 | 234, no added over; the 4 over cells are healthy and unchanged); mirror T8L@C 121/101/18 | 126/99/15 | 126/99/15, T8L@L 105/45/90 | 117/46/77 | 117/46/77 (unchanged by d69); T8H 114/15/51 | 114/15/51 | 116/15/49; every other grid line (W7, W15, LRISK, W10, W2..) identical. The first measurement (before the forecast followed the trajectory) gave 214; the honest figure is 234 because the guard cap now sees the extra heat. False-flag grids (`FF`: a healthy kiln, the middle zone's FIRST look misread behind by 1 / 2 states, read all-Upright, or a 5 C slow cone; `FFL`: the same on the LAST look; 120 cells each, report only), base | d68 | d69: FF@C 115/0/5 | 113/2/5 | 115/0/5 (max over +0.251 | +0.379 | +0.316), FFL@C 114/0/6 | 113/2/5 | 113/2/5 (+0.251 | +0.434 | +0.453), FF@L 113/0/7 | 112/0/8 | 109/0/11 (+0.187 | +0.159 | +0.159), FFL@L 111/0/9 | 111/2/7 | 113/0/7 (+0.159 | +0.453 | +0.195): d69 adds no over-fire beyond d68 (the confirmation gate of the review, ramp growth and 2x only after a second flag, was therefore not built); it adds 3 under cells at FF@L. About 35 of 120 FF cells carry a wrong flag at TH 10. Production and sim differ only in: the sim has no approach-rate cap, the sim applies the latch at the look and production at the commit (same instant), and the sim schedules the follow-up itself while production hands the minutes to the caller. Dev switches: `WP3_NO_TCEXEC=1`, `WP3_TCEXEC_OFF=ramp,2x,fu,fc`, `WP3_TRIMDUMP=<file>`. Unit tests: `test_profile_executor_prestart.c` `test_d69_*` (incl. the commit -> latch -> tick end-to-end), `test_witness_record.c` `test_wp7c_followup_*`, `test_witness_cone.c` (odd_traj forecast, odd slew).

Decision 69 caller duty (done in WP9 route): `wit_build_solve` sets `fc->odd_traj = tz->odd` after the tc fill for every zone; a source pin in test_profiles_live_witness_http guards it.

70. Owner 2026-12-16: "We shouldn't be able to start a firing with a faulted thermocouple. The user should have to either disable that thermocouple or repair it first." Refined the same day: only the START is gated (a running firing is never aborted for a single thermocouple fault while another thermocouple still works, the 2026-11-19 rule; resume continues a start that already passed and is not gated), and marking a thermocouple faulty from cones is VERY lenient (cones sit in a different place from the thermocouple, so a big difference can be real). Two parts.
   (1) HARD faults (OPEN, out of range, MAX31856 fault bit, SPI failure, NaN, stale reading; the Pico J7 safety TC used as a zone through its virtual channel): `profile_executor_run()` refuses the start when any zone in the profile's mask has a thermocouple whose `ThermoChannelSnapshot.ok` is false, naming the zone and the zones page (`zone_tc_start_gate.h`, read in `profile_executor_capture_baseline()` before `s_exec.lock`). A zone with no thermocouple (thermo_mask 0, an on/off zone or a disabled TC) is skipped. `profile_executor_run()` is the one choke point of web, LCD and benchproto starts; the Pico's own TC keeps its AT-24 refusal. Autotune runs are not firings and are not gated by this.
   (2) CONE-detected excess latch, `tc_suspect_store.c` (one small versioned cfg file `tc_suspect.bin`, per zone state 0 none / 1 warn / 2 block plus the WP8 meaning stamp). Named constants in `witness_tc.h`: `WITNESS_TC_BLOCK_EXCESS_C = 30` and `WITNESS_TC_BLOCK_LOOKS = 2`. A zone counts a look when that accepted commit flags it BEHIND / UPRIGHT_LB (never AHEAD, never learned-only, never a zones_differ look) and its own excess minus the part the learned offset explains is >= 30 C (`witness_rec_gross_count`). The learned part is taken in the frame of the median-based excess: `max(0, L_z0 - median(L_z0 of the learned zones))` from the RUN-START values (`witness_rec_learned_part`), so a learn_big step at look 1 cannot hide a later gross look. A REFUSED look whose zone is IMPLAUSIBLE on the high side (dT over `WITNESS_DT_HARD_C`, every other zone OK, not zones_differ, not AHEAD) is the grossest fault and counts as a gross look too (`witness_rec_note_implausible`, called by the look route on a refused apply; the apply stays refused and nothing else is committed). Two counted looks of one firing, at least `WITNESS_TC_FOLLOWUP_LOOK_MIN` (10 min of firing time, `tc_now_s`) apart so one piece of evidence committed twice is one look, latch the zone (`gross_mask`); a replaced_prev look restarts the count. 30 C is three times the 10 C flag threshold, beyond a heavy-zone lag; two looks stop a single misread cone from blocking. Anything smaller, or one look, is a WARN (`warn_mask`): shown on the zones page ("may read high; cones and TC sit in different places, so check if this repeats"), never blocks. The within-firing decision 68/69 trims are unchanged.
   Persistence: the executor only calls `tc_suspect_note_run_end(gross, warn)` (RAM) from `firing_stats_maybe_finalize()`; the write is `tc_suspect_flush()` at the end of the firing-stats persist job, i.e. on the flash worker, never the executor task (pref_cfg_fs_commit is atomic: a power loss leaves the old file). A new warn / gross bit is also handed over MID-FIRING: the look handler (httpd side) calls `profile_executor_witness_suspect_persist()`, which notes it and hops `tc_suspect_flush` to the flash worker, so a reboot mid-firing keeps the warning or latch (the per-firing look count itself is RAM and dies with the firing; the latch it produced does not). A pending mark carries the meaning stamp it was noted under and is dropped when the zone's stamp changed or the zone was disabled. A corrupt `tc_suspect.bin` is logged, treated as empty and overwritten by the next write. The latch blocks the NEXT start: `profile_executor_run()` checks it after the profile is loaded, only for zones that are in the profile's mask, below `thermo_count` and have a thermocouple (a disabled zone could never be repaired or cleared), and re-checks the RAM pending block mask under `s_exec.lock` (a firing that ends between the check and the lock). The refusal is a 409 `{"readiness_item":"tc_suspect"}` naming the zone, set by `profile_executor_run()` (`profile_executor_start_refusal_item()`) so web, LCD and benchproto agree; the main page links /settings/zones. Cleared (a) by `POST /api/zones/pid` with `zone=N&tc_checked=1` (admin, mode gate: 409 while a run is active; no new URI), which also clears that zone's WP8 learned offset (the offset was learned against the suspect thermocouple, and a wrong learned offset only moves predictions, so it is reset on "checked OK" as well as "repaired / replaced"); (b) by any change of the zone's thermocouple assignment, TC type, calibration or lag tau (the WP8 meaning stamp, `tc_suspect_zones_changed()` from the zones save hook), including disabling the thermocouple (mask 0) or the zone (`thermo_count` lowered: `tc_suspect_zones_changed(..., gone_mask)`). No carry-over offset of any kind. Backup: top-level `"tc_suspect":[{"s","m"}]`, kept on restore only where m equals the restored zone's stamp (the learned-offset rule); factory reset deletes the file. The latch is not carried by a profile.
   Hard-fault refusal is now a 409 `{"readiness_item":"tc_fault"}` (the main page links /settings/zones, where the thermocouple can be disabled or repaired); with no initialized thermo bus the gate fails closed (the first zone in the mask with a MAX31856 thermocouple is named; `zone_tc_start_first_unreadable_zone`).
   Known limits: kilns with 1 or 2 zones cannot latch from cones, because BEHIND / UPRIGHT_LB need peers to read behind (the rules need peer zones); only the hard-fault gate protects them. A mid-firing one-zone thermocouple fault that aborts the whole firing through the thermal guard (SENSOR_INVALID is global) is a separate finding, not changed here. The web run summary keeps the existing `tc_suspect` sentence for sub-threshold looks (the non-blocking wording above is on the zones page).

   Negtests (all through `tools/negtest.ps1`, baseline passing, C ones with `-ExpectPattern '(?m)^\s+FAIL \S+\.c:\d+:'`, JS ones with `-RequireAssertion`; every mutation CAUGHT with a named FAIL line). First round, 15: excess 30 -> 25; looks 2 -> 1; learned part not subtracted; clear (a) not clearing; clear (b) not clearing; warn blocks; hard-fault gate off; bad-TC start refusal removed; latch start gate removed; run-end note removed; flush on the flash worker removed; JS: warn banner gets a button, POST body loses `tc_checked`, confirm skipped, start-refusal link wrong. Review-fix round (17 C + 1 JS; first run: 14 CAUGHT, 3 MISSED, the misses got tests and were rerun, 3 CAUGHT): latch not filtered by usable zones (`test_profile_executor_prestart.c`); implausible high-side look not counted; implausible low side counted (`test_witness_record.c`); no 10 min spacing; learned part ignores the median (first MISSED, test with L_z0 {10, 10, 15} added); pending stamp not compared (first MISSED, live stamp moved without a report); zones_changed keeps the pending mark of a changed zone; disabled-zone latch not cleared (`test_tc_suspect_store.c`); bad file not overwritten; erase keeps the started flag; no-bus start fails open; TOCTOU re-check removed; tc_fault item not set; handler ignores the refusal item (`test_dashboard_exec_http_handlers.c`); look handler never hops the flush (`test_profiles_live_witness_http.c`); note not marked dirty; persist skips the store note (first MISSED, prestart test of `profile_executor_witness_suspect_persist` added); JS: tc_fault link missing (`test_tc_suspect_ui.js`).

Supersedes in place (the earlier wording above is kept): 53 and 56 (30 -> 45 min), the 56 ruling (1) cap `min(L_z, 0)` (now `L_z`, 60), and the "WP7 ... +30" note in the WP7 row; sec 7.2 "never a correction / no schedule change" (decision 68: witness_tc now drives the min2 trims and step).

Former open question, now decided as decision 15:

**Q1. Saved trims that no longer validate.** An edit that moves the peak leaves `trim_seg` on a
non-peak segment; a later zone change (ceiling lowered, zone made monitor-only) makes stored trims
fail HARD. Either would lock the profile out of saving or starting.
- (a) **Chosen:** an edit that moves the peak clears the trims ("Cone trims cleared because the
  peak changed"); at start, trims that no longer validate are not applied for that firing (0), named
  in the start answer and on the live-edit page; the saved profile is unchanged. Dropping a trim
  returns to the plain schedule, which is valid, so nothing is ever blocked.
- (b) Refuse save or start with "Clear trims first": safe, but blocks a firing over a small detail.
- (c) Move the trims to the new peak: carries load-specific corrections to a different temperature.

---

## 12. Known problems

- **Builtin cone names (owner 2026-12-14):** 9 of the 18 rated builtins do not match their computed cone (e.g. BQ1000 is cone 06 on Orton's chart, not 05). Names are left as they are for now and the witness ignores them (`docs/WITNESS_CONE_BUILTINS.md`).

**WP3 readings (sim_witness.c; the coordinator numbers them at landing):**
- WP3 reading 1 (ruled: decisions 46 intersection and midpoint, 55 latest look wins and restart on replace, 53/59 per-correction add cap, 56 learned start before any look, 62 `learned_start` on the single learned-start solve only; harness `a6e3377b6`, fix round `7aedcf22b`): the harness drives production as WP7 will; the caller duties it exercises are: record the widened interval of every non-look-again observation per zone and call `witness_infer_firing`; copy `dt_cap` to `has_dt_cap/dt_cap` per observed zone (a look-again keeps the earlier cap); pass `scheduled_dwell_min` = the profile's scheduled hold; set `has_learned` from `n_z > 0` and `l_z` from the learned offset; make at most ONE learned-offset-only solve per firing when the peak segment starts, before any look, with `learned_start = true` on that solve only (decision 62: every look's solve, including a look-again-only request, leaves it false and then has no driver and corrects nothing; LRISK counts those requests and gates that none changed the hold); learn toward `witness_learn_target_from_intervals` over the recorded intervals (look-again observations skipped, an all-Upright-only set not counted as observed, `n_z` counts firings that learned); restart a zone's intervals and learning list on `replaced_prev`; commit the cap and the restart only with an accepted apply (a refused look commits nothing).
- WP3 reading 2 (ruled: decision 61 and 63 for W3 under-fire and decay 0.40, decision 49/57/64 for the D4 ceiling that the W5 gate and the `@L` T9 case use, decisions 53/59 and 44 for the T4/T1 caps and guard holds; gate wording later restated by decision 66; harness `c2833805c`, `7aedcf22b`): single-run cases run once per observer node (ids end `@C` / `@L`) and stay gated. W2 gates "no over-fire, F range reported" on all 8 cells; W3 gates no over-fire and F >= 0.85 on all 8 cells (decision 61, the under-fire cost accepted by the coordinator; original criterion an info line); W5 is reclassed D/EA and gates "no witness minutes past the cap, conflict named" (the healthy zones' guard excess is executor ramp-lock pacing with an aged zone: info line; the weak-zone release rule is sec 13, a separate package); T4 and T1 gate "caps bind, conflict named, guards hold"; T9 top 10 C hot, with `@L` "guard no worse than the no-trim run" (the top zone's effective offset is -11.8 C at the load node, the guard sits at its limit before the hold and a trim only slews while dwelling). W5's firing added +0 min (the aged zone's stall leaves nothing for the witness to lengthen), so its D4 gate has no events there.
- WP3 reading 3 (ruled: sec 9.3 rows W4 and W10 "report-only (owner 54)" and decision 54 for W4 and W10, decision 65 for W15 and T8, decision 52 for W11/W11b/W13/W14 over-fire scoring, decision 55 for W9; the W12 "misread must differ from the reference" check is a harness validity rule from the fix round `7aedcf22b`, sec 9.3 row W12, no separate ruling): W10 and W4 are report-only (accepted risks, answers to owner questions 3 and 4); W15 gates the accepted model-error residual (at most 3 cells, guard excess at most +0.05; `W15_MAX_OVER` / `W15_MAX_EXC` in the code, measured 0 cells and -0.010 with the production on dev); W11/W11b/W13/W14 score over-fire instead of per-firing F >= 0.95 (decision 52) with the original criterion as an `info` line; W9 gates the latest-look-wins mechanics (replacement, interval restart, lengthens again, guard) and prints a second-look run (fire F, guard) as info. W12's misread sits on the firing's last look and the misread run must differ from the reference (a -2 misread alone is vacuous: the 3 C learning step saturates both runs).
- WP3 reading 4 (ruled: decisions 52, 49 and 63; reported, not changed): the W11 load-node firing F of 0.658-0.674 over the six firings (cone node 0.859-0.881; 0.658 in all six before decision 63) comes from the cautious cap (decision 52) plus decision 49's withdrawal of witness-added minutes above the guard cap, not from the learned-start cap: the learned start adds +10 to +23 min before the first look on the load node (`r_need` 19-38 min against `r_cap` 23-34 min) and the looks then correct by +15 down to -8 min; reported, not changed.
- WP3 reading 5 (ruled: decision 49 withdrawal, extended by 57; fix round `7aedcf22b`): W14 with the scheduled hold 10 min against a working copy of 40 min (decision 49 may withdraw the extra 30 min) and with scheduled = working copy = 40 min ends at the same dwell and F on both nodes (cone node 60 / 58 min, load node 78 / 73 min for the 900 / 1150 C restarts at decay 0.40, 0 D4 events): the withdrawal changes nothing here, so the 10 min scheduled run is the stricter one and gates.
- WP3 reading 6 (as-built measured limit, the sec 4.8 `cross_zone_max_delta_c` spread limit and the sec 9.3 row T5; fix round `7aedcf22b`; accepted by the coordinator 2026-12-17, no numbered ruling needed): T5's original 30 vs 28 C comparison could not bind (the spread limit applies to readings plus trims, trims move in 10 C steps and a firing makes at most two corrections, so 30 and 28 C both end at 20 C). The sweep 30 / 28 / 24 / 20 / 16 C shows the limit cutting the cone-node trim 20 -> 15.5 C; on the load node every zone is trimmed by the same 20 C, the spread stays 0 and no setting can bind (recorded and gated as such).
- Measured 2026-12-14 on the WP2k production (origin/dev 28a638090, decay 0.40), defaults, default run 214 s alone (the full W7 grid, three denser-look variants and LRISK added about 100 s to the 83-104 s of the WP2h run): see the table in sec 9.3; D4 4 events, 0 violations.
- WP3 negtests redone at the WP3 fix-round HEAD, all through `tools/negtest.ps1` with the unmutated baseline passing and an `-ExpectPattern` naming the failing line, all CAUGHT: `scheduled_dwell_min` dropped (`FAIL [W7+|W10|W15|W15+] D4`), learned start dropped (`FAIL [W11@L]`), learned start always true (`FAIL [LRISK@C|L]`), W9 interval restart dropped (`FAIL [W9@C]`), `has_dt_cap` off (`FAIL [W7]`), dense looks removed, both the 25 % and 70 % looks (`FAIL [W7+:under]`; removing only the 25 % look was MISSED at decay 0.40, the 70 % look alone keeps W7+ inside its bound), W7 shrunk to two loads (`FAIL [W7] grid size`), T8 / LRISK under-fire bounds tightened (`FAIL [T8:under]`, `FAIL [LRISK@L:under]`), W3 F floor 0.95 (`FAIL [W3]`), W12 misread removed (`FAIL [W12@L]`: on the cone node the -2 misread alone still differs), W5 conflict never named (`FAIL [W5@C]`), T5 limit not tightened (`FAIL [T5@C]`), W2 per-correction cap at 10 (`FAIL [W2] caps`), look-again count dropped (`FAIL [LRISK@C] look-again`).
- WP3 re-review negtests (same procedure, all CAUGHT, baseline passing): per-node bounds tightened (`FAIL [T8@L:under]`, `FAIL [W15+@L:under]`, `FAIL [LRISK@L no looks:under]`), depth shortfall tightened (`FAIL [W15@L:depth]`), p10 raised (`FAIL [T8+@L:depth]`), every run unfinished (`FAIL [W7] every run finished`), floors raised (`FAIL [W2:floor]`, `[W9@L:floor]`, `[W14@C:floor]`, `[W11@C:floor]`, `[W13@L:floor]`), T8H twin compared raw and with a negative tolerance (`FAIL [T8H]`), `scheduled_dwell_min` dropped (`FAIL [D4dir]`), `WITNESS_FIRING_ADD_MAX_MIN` 120 -> 90 in the production header (`FAIL [CAPdir]`; the first attempt MISSED because the harness headroom was a literal 120, the production macro is only a caller constant, so the harness now takes its headroom from the macro).
- Reading 66 (owner 2026-12-14) switched the grid and single-run under / over gates to the +/-0.35 equivalent-cone rule; the guard-excess and firing-F wording of the WP3 readings above is the old rule, kept as info columns in the harness (the measured cone table is in sec 9.3).
- The remaining miss and its cause class is in the `K_MISS[]` comment block of `sim_witness.c`: W4c@L (D, F 0.824).

## 13. Weak-zone release (design, owner decided 2026-12-14)

Owner decision 2026-12-14, "equal miss": stop holding the healthy zones back (the ramp lock and the arrival wait, which keep the shared setpoint for a
lagging zone) when their forecast guard over-fire equals the weak zone's forecast shortfall, so neither side misses by more than the other. Today the
healthy zones wait for the weak one (keep-together): after an aged element the healthy zones soak far past the guard (W5: +0.707 on the cone node), and a
zone that never arrives (mid 30 C) holds the firing to the 40 h cap. A separate package (not WP3, not the witness): the harness measured it as a study.

The heavy-middle grid `T8H` of sec 9.3 (middle zone 2-4x the load, no weak element, no TC offset) is the same class: the executor holds the healthy neighbours at the peak while the middle zone catches up (13 of 180 cells over-fire on baseline production, up to +0.84 guard excess); it is report-only in the harness and the rule below would act on it (not measured on it yet).

Measured (host sim, W5-style aged middle element, one set at the weak zone, looks at ramp-30, hold start, 50 % and 90 %; planned firing 9.86 h; cells are
release minutes held, healthy guard excess / weak-zone firing F (firing hours); "no" = never released; max miss = the larger of the two misses; node C cone node, L load node):

| scenario | node | oracle equal-miss (truth sweep) | keep-together (today) | stop-at-guard | RULE | RULE max miss | keep max miss |
|---|---|---|---|---|---|---|---|
| W5 mid 15C (2 cones) | C | 180, +0.332 / 0.668 (12.90 h) | no, +0.707 / 0.933 (13.44 h) | 133, -0.022 / 0.390 (12.15 h) | 180, +0.331 / 0.667 (12.89 h) | 0.333 | 0.707 |
| W5 mid 15C (2 cones) | L | none (keep is closest) | no, +0.284 / 0.644 (13.44 h) | 133, -0.063 / 0.353 (12.50 h) | 180, +0.023 / 0.458 (12.89 h) | 0.542 | 0.356 |
| mid 8C (1 cone) | C | 147, +0.330 / 0.670 (12.31 h) | no, +0.467 / 0.777 (12.51 h) | 108, -0.013 / 0.409 (11.72 h) | 145, +0.315 / 0.658 (12.29 h) | 0.342 | 0.467 |
| mid 8C (1 cone) | L | none (keep is closest) | no, +0.117 / 0.534 (12.51 h) | 108, -0.121 / 0.340 (11.94 h) | 145, +0.011 / 0.451 (12.29 h) | 0.549 | 0.466 |
| mid 23C (3 cones) | C | 228, +0.339 / 0.661 (13.72 h) | no, +1.473 / 1.462 (15.54 h) | 153, -0.086 / 0.312 (12.49 h) | 216, +0.252 / 0.595 (13.52 h) | 0.405 | 1.473 |
| mid 23C (3 cones) | L | 276, +0.326 / 0.674 (14.52 h) | no, +0.854 / 1.047 (15.63 h) | 167, -0.097 / 0.307 (13.01 h) | 229, +0.037 / 0.462 (13.74 h) | 0.538 | 0.854 |
| mid 30C | C | 284, +0.348 / 0.652 (14.65 h) | no, +17.165 / 9.000 (40.00 h) | 204, -0.035 / 0.341 (13.34 h) | 300, +0.455 / 0.732 (14.93 h) | 0.455 | 17.165 |
| mid 30C | L | none (keep is closest) | no, +11.771 / 8.734 (40.00 h) | 204, -0.133 / 0.269 (13.56 h) | 283, +0.034 / 0.450 (14.65 h) | 0.550 | 11.771 |
| top 15C | C | 202, +0.336 / 0.664 (13.29 h) | no, +0.980 / 1.117 (14.28 h) | 149, -0.026 / 0.374 (12.42 h) | 203, +0.346 / 0.672 (13.31 h) | 0.346 | 0.980 |
| top 15C | L | 248, +0.326 / 0.674 (14.00 h) | no, +0.511 / 0.805 (14.36 h) | 149, -0.080 / 0.323 (12.73 h) | 203, +0.033 / 0.463 (13.31 h) | 0.537 | 0.511 |
| bottom 15C | C | 202, +0.336 / 0.664 (13.29 h) | no, +0.979 / 1.117 (14.28 h) | 149, -0.026 / 0.374 (12.42 h) | 204, +0.350 / 0.675 (13.32 h) | 0.350 | 0.979 |
| bottom 15C | L | 248, +0.326 / 0.674 (13.99 h) | no, +0.511 / 0.805 (14.36 h) | 149, -0.080 / 0.323 (12.73 h) | 204, +0.037 / 0.465 (13.32 h) | 0.535 | 0.511 |
| 2-zone 15C | C | 216, +0.429 / 0.571 (13.52 h) | no, +1.060 / 0.919 (14.47 h) | 151, -0.028 / 0.289 (12.45 h) | 206, +0.348 / 0.525 (13.37 h) | 0.475 | 1.060 |
| 2-zone 15C | L | 264, +0.421 / 0.579 (14.27 h) | no, +0.567 / 0.660 (14.55 h) | 151, -0.090 / 0.244 (12.75 h) | 206, +0.035 / 0.361 (13.37 h) | 0.639 | 0.567 |
| no cones 15C | C | 180, +0.332 / 0.668 (12.90 h) | no, +0.707 / 0.933 (13.44 h) | 133, -0.022 / 0.390 (12.15 h) | 180, +0.331 / 0.667 (12.89 h) | 0.333 | 0.707 |
| no cones 15C | L | none (keep is closest) | no, +0.284 / 0.644 (13.44 h) | 133, -0.223 / 0.266 (12.15 h) | 180, +0.023 / 0.458 (12.89 h) | 0.542 | 0.356 |
| cones all zones 15C | C | 180, +0.334 / 0.666 (12.89 h) | no, +0.707 / 0.933 (13.44 h) | 133, -0.019 / 0.387 (12.14 h) | 183, +0.356 / 0.682 (12.92 h) | 0.356 | 0.707 |
| cones all zones 15C | L | none (keep is closest) | no, +0.284 / 0.644 (13.44 h) | 180, +0.018 / 0.455 (12.88 h) | no, +0.284 / 0.644 (13.44 h) | 0.356 | 0.356 |
| no weak zone | C | none (keep is closest) | no, -0.093 / 1.006 (10.05 h) | no, -0.093 / 1.006 (10.05 h) | no, -0.093 / 1.006 (10.05 h) | 0.000 | 0.000 |
| no weak zone | L | none (keep is closest) | no, -0.049 / 1.113 (10.48 h) | no, -0.049 / 1.113 (10.48 h) | no, -0.049 / 1.113 (10.48 h) | 0.000 | 0.000 |
| mid 4C (mild, catches up) | C | 126, +0.330 / 0.686 (12.04 h) | no, +0.791 / 1.137 (12.74 h) | 96, -0.023 / 0.410 (11.49 h) | 127, +0.295 / 0.645 (11.98 h) | 0.355 | 0.791 |
| mid 4C (mild, catches up) | L | 129, +0.276 / 0.720 (12.60 h) | no, +0.342 / 0.784 (12.74 h) | 96, -0.114 / 0.355 (11.74 h) | 165, +0.280 / 0.719 (12.61 h) | 0.281 | 0.342 |

Reading the table: on the cone node the rule has the smaller max miss than keep-together in all 10 scenarios (0.33-0.48 against 0.47-17.2) and lands within
0.002-0.19 of the oracle's equal-miss release (one scenario with all three zones coned within 0.04). On the load node the forecast (built on the cone node) lets
the rule release late: it is better than keep-together in 3 of 10 scenarios (the largest keep misses), equal in 1 and worse in 6 (max miss 0.28-0.64 against 0.34-11.8
for keep); the load node's equal-miss point does not exist in four of them (the truth sweep finds none: "none, keep is closest"). Robustness (columns of the
study, not reproduced here): an assumed lag of 6 C is the best single value when no cone is seen (0 C releases early, 10 C late: on the W5 cone-node row 0.141 / 0.331 / 0.486 healthy
excess at 0 / 6 / 10 C against the oracle 0.332), a weak-rate misestimate of x0.5 or x1.6 moves the release by at most a few minutes, a fitted weak model and no looks change nothing on the cone node.
The bound checks hold: the healthy zones are never worse than keep-together, the weak zone never worse than stop-at-guard with the same offsets, the firing
never longer than keep.

**Recommended rule** (evaluated every 60 s once a zone has lagged for 60 s; hooks `profile_executor_weak_release.c`, the history in the stepper state, the
witness forecast reused read-only):

```
lagging = zones with (ramp: reading < setpoint - 25 C) or (hold arrival wait: not at peak - 3 C and not stalled), excluding released zones
if lagging empty or held < 60 s or released: return
offset(z)  = own set's offset, else median of the observed sets', else learned L_z, else ASSUMED_LAG 6 C      # cone lag to the cone node
E = max over healthy zones of forecast guard excess if the shared setpoint keeps waiting for the lagging zones   (witness forecast, 60 s history)
S = 1 - forecast firing F of the lagging zone, projected flat at its present reading
if E > 0 and E >= S: release the lagging zones (latch finish-short for them, shared setpoint resumes)
```

The trade in both directions (owner: over-firing is about as bad as under-firing): releasing earlier cuts the healthy zones' over-fire (guard excess) and raises the weak zone's under-fire (its shortfall 1 - F); releasing later does the reverse. Keep-together puts the whole miss on the healthy zones (excess up to +17.2 on a zone that never arrives), stop-at-guard puts it on the weak zone (F 0.24-0.41, excess about -0.02 to -0.22); the rule releases where the two forecast misses are equal, so each side is reported in every cell above as excess / F.

Coordinator calls: the assumed lag is 6 C when no cone has been seen; the finish-short latch spans segments (a release stays for the rest of the firing).

Owner decisions 2026-12-14 (the three questions are answered): (1) equal miss: release where the healthy zones' forecast guard over-fire E > 0 and E >= the weak zone's forecast shortfall S; the weak zone is named in the run summary. (2) A weak zone that stalls while held keeps its finish-short guard-1 relief, and the hold-back continues to the equal-miss point. (3) The equal-miss release works only with ramp-assist stretch ON; `ramp_assist_stretch_max_pct` also caps the hold-back (0 % = release as soon as a zone lags). (4) A hard backstop in every mode: the healthy zones are never forecast to over-fire by more than 1 cone. Implementation is a separate package (WP-WZ, its own section at the end of this plan).

---

## Weak-zone release: implementation (WP-WZ)

Owner rule 2026-12-14 (keep-together holds the healthy zones at the ramp lock / arrival gate for a weak zone: W5 guard excess +0.707, 30 C weak zone +17).
Code: `profile_executor_weak_release.c/.h` (pure decision, offset pick, forecast), `weak_release_exec_tick()`, `weak_release_candidates()` and
`exec_guard_wire()` in `profile_executor_ramp_assist.c`; the call sits right after the (mirror-checked, untouched) ramp-lock loop.

**Rule as coded.**
- **Candidates (sustained lag only).** A driving zone with a valid reading is a candidate when it lags at the ramp lock with `lag_held_s >= EXEC_SUSTAINED_LAG_S`
  (30 s), or, dwelling with stretch on, has been not-arrived for the whole `EXEC_ARRIVAL_SETTLE_WINDOW_S` (300 s) while the arrival gate really waited
  (the clock counts only on ticks after a waiting gate). The 3 to 10 C PID end-of-ramp lag therefore never counts.
- **What the dashboard says (WZNOTE).** At each release the executor records, per released zone, its shortfall (`wzr_state_t::short_c`: the commanded setpoint minus the reading
  the dashboard shows, that is `actual_c` less the lag lead `tc_lag_corr_c`, whole C) and how long the firing had been waiting when it released the zone (`held_min_z`, minutes: the
  shared hold-back clock since the last release, not the zone's own lag time). Display only: no control or guard code reads either. Both are cleared by `wzr_reset` at run start.
  `/api/profile_exec` (open without login) serves them in `weak_release` as `short_c[3]` and `held_min_z[3]`. A release by the time cap shows: "Released: Bottom was 38 C below
  target after the firing waited 45 min. The firing continues without waiting for it; that zone may end under-fired." (unit-converted as a difference, `kcDur` for the wait, one
  entry per released zone). A cap release does not end the firing and sets no finish-short flag, so after the run it says: "Released zone: Bottom was 38 C below target after the
  firing waited 45 min. The firing finished its program; that zone was not waited for and may be under-fired." Only the shortfall at release is stated. The equal-miss and backstop
  notice (cones short) is unchanged. The LCD shows nothing for it.
- **Hold-back needs a healthy zone.** Nothing is released unless another driving, participating, not-released zone is not a candidate (a step segment,
  where every zone lags, releases nothing even at pct 0; the full set of driving zones is never released). `held_s` counts ticks with a candidate.
- **Release tests**, evaluated when `held_s >= 60 s`, then every 60 s:
  1. Cap (stretch ON only): `held_s >= stretch_max_pct %` of the planned time (the arrival-gate budget); `0 %` releases on the first held tick.
  2. Backstop (every mode): healthy-zone forecast guard excess `E >= 1.0` (F scale: 0 upright, 0.5 starting, 0.7 half, 1.0 down = `WITNESS_F_DOWN`).
  3. Equal miss (stretch ON only): `E > 0 and E >= S`, `S = 1 - F_firing` of the weak zone projected flat at its reading.
  E is the max over the valid healthy zones (one NaN zone cannot disable the backstop). Offsets: own cone set, else median of observed sets, else
  learned, else 6 C (`wzr_pick_offset`; the executor has no cone-set data until WP7, so it uses 6 C). No cone set, schedule past the peak, non-heating
  segment, E unavailable: no forecast release (only the cap releases). S unavailable: no equal-miss release, the backstop still works. An invalid
  sensor is never a weak zone.
- **Per zone.** `rel_mask` accumulates, `n_rel` counts, `last_mask` is the latest release; a release restarts the hold-back clock, so the cap, backstop and
  equal-miss rule keep running for zones still held. A released zone leaves the lock and the arrival gate for the rest of the run.
- **Finish-short.** No latch at release. A released zone latches through the existing rule (stall + duty >= 0.5 + below band + EA-11 corroboration), which for
  released zones is evaluated on every dwelling tick (once per dwell, `finish_short_used`), because the gate's closed-to-open tick ignores them. While
  its stall window fills, a released zone gets the guard-1 deferral (`g1_defer_wait`, same 300 s per-dwell cap). The latch spans segments, survives
  pause/resume and a NaN glitch, `finish_short_c` ratchets up to the highest reading (a later 10 C fall clears it), and the EA-11 proximity check is
  repeated every tick: with no valid driving peer within `EXEC_FINISH_SHORT_PEER_C` (35 C) the latch is dropped and guard 1 sees the zone again.
- **Guard 4 below-side band (owner 2026-12-15: band 45 C + EA-11 peer 35 C, DECIDED).** `thermal_guard_cfg_t.drift_below_hysteresis_c` (new, 0 = off)
  widens guard 4 below the setpoint only: lock band + `EXEC_WEAK_RELEASE_DRIFT_BELOW_MARGIN_C` (20 C) + sensor offset, from
  `profile_executor_guard_drift_below_band_c` through `exec_guard_wire` (the single swap point). The hot side stays at 25 C. Kept until run end.
  Alternatives (no widening, longer period, trip) are the owner's call. The band is not the stalled-zone tolerance: see the outcome table below (EA-11 peer 25 C governs a stalled zone).
- **Summary.** `profile_executor_get_weak_release()` and `"weak_release":{zone,mask,reason,held_min,e,s}` in `GET /api/profile_exec`: zone, reason, E, S, held
  describe the latest release, `mask` names every released zone. Durable: the run record's former `reserved[3]` bytes carry `weak_mask` / `weak_reason`
  (same size, older blobs read 0, no version bump); `last_run` JSON has `weak_release_mask` / `weak_release_reason`. Held minutes, E and S are live-only.
- Dwelling at a non-peak segment: the forecast treats it as a rate-0 segment with the remaining hold. Guard 4/1 relief for released zones also applies after
  a backstop release with stretch off (guard 1 relief stays stretch-on only). Compile-time asserts: `WZR_MAX_SEGS >= PROFILE_MAX_SEGMENTS + 1`,
  `WZR_MAX_ZONES >= MAX31856_CHANNEL_COUNT`. Executor stack, forced weak path: honest free 1612 B (26.2 %).

**Measured** (sim, observer node C / L; over = healthy guard excess in F, under = weak-zone firing F, 1.0 = on target; planned firing 9.86 h):

| scenario | keep-together today (over / under, h) | coded rule, stretch on (held min, over / under, h) | stretch off, backstop only (held, over / under) |
|---|---|---|---|
| W5 mid 15 C | +0.707 / 0.933, 13.4 h | 180 min, +0.328 / 0.665, 12.9 h (L: +0.021 / 0.457) | none, +0.707 (under the 1-cone backstop) |
| mid 30 C (stalled, guard 1 trips in firmware: peer 30 > 25) | +17.2 / 9.0, 40 h | 300, +0.451 / 0.729, 14.9 h (sim only) | backstop at 394, +1.095 / 1.199, 16.4 h |
| mid 23 C | +1.47 / 1.46, 15.5 h | 216, +0.252 / 0.595, 13.5 h | backstop at 282, +0.797 / 0.994 |
| mid 8 C, top / bottom 15 C, 2-zone 15 C | +0.47 .. +1.06 | 146-207 min, +0.32 .. +0.35 | backstop at 266-271 for top/bottom/2-zone, +0.93 |
| T8H (180 cells) | max guard +0.839, 13 over cells | max +0.233, 13 over cells, under-fire shortfall sum 35.5 -> 36.4 F | not run |
| no weak zone | -0.093 / 1.006 | unchanged | unchanged |

The stretch-off column is sim-only: in firmware guard 1 trips a slow weak zone first, so it rarely reaches the backstop. `stretch_max_pct = 0` releases
at the first sustained lag (weak zone fires F 0.02 to 0.08, healthy -0.24); 5 % releases at 30 min. Gated grids W7 (default and FULL), W10, W15, T8,
LRISK, W11 to W13: byte-identical with the release on (16 releases, all in W5/T8H cells). The sim glue has no sustained-lag rule, so these are the
original release times.

**What ends a firing with a released weak zone (firmware terms).** Guard 4's below-side band (lock band + 20 C margin + offset = 45 C) is NOT the zone's
real tolerance. At a dwell a stalled released zone (rise under 0.15 C/min over 300 s) needs the EA-11 finish-short latch, and that needs a driving peer within
`EXEC_FINISH_SHORT_PEER_C` (35 C); with one weak zone the peer distance equals the shortfall. So a stalled zone's tolerance is min(35 C EA-11, 45 C guard 4) (was 25 C EA-11 before 2026-12-15):
more than 35 C short, guard 1 trips HEATING_FAILED when the 300 s `g1_defer` ends (the firing stops). The guard-4 margin above 25 C only helps a zone that is
still climbing at 0.15 C/min or faster (no guard 1, no latch needed; it holds until it arrives or stalls).

Study harness (stretch cap through the shared cap rules, `lagging` = gap > 25 C, creep at the commanded rate; the weak zone's end-of-run TC is short by
the given amount; band 45 C, time = longest run above 45 C). Uncommitted study: `C:\Users\budar\AppData\Local\Temp\claude\s\296948246972\scratchpad\wz_review\`
(`sim\src\sim_witness.c` with `RV_CREEP`, `rv4.py`); the cap helpers are verbatim copies of `ramp_assist_stretch_gap_cap_c` / `_target_c`, because the real file
needs the executor internals. Uncapped (hold gap 25 C) and capped, same scenario:

| weak zone short by | max gap, uncapped / capped | over 45 C, uncapped / capped | weak-zone cone F (C node), uncapped / capped | slope at dwell entry, capped | firmware outcome |
|---|---|---|---|---|---|
| 20 C | 33.6 / 33.6 | 0 / 0 | 0.672 / 0.620 | 0.176 C/min, climbing | completes; finish-short latch once stalled (peer 20 <= 25) |
| 25 C | 37.7 / 36.9 | 0 / 0 | 0.626 / 0.621 | 0.161, climbing | completes; latch once stalled (peer 25 <= 25) |
| 30 C | 39.4 / 42.3 | 0 / 0 | 0.729 / 0.533 | 0.171, climbing | climbing: holds; once stalled **guard 1 HEATING_FAILED** (peer 30 > 25) |
| 35 C | 44.6 / 43.9 | 0 / 0 | 0.652 / 0.628 | 0.138, stalled | **guard 1 HEATING_FAILED** at dwell entry + 300 s (peer 35 > 25) |
| 40 C | 49.4 / 49.0 | 862 s / 1134 s | 0.596 / 0.569 | 0.149, stalled | **guard 4 DRIFT** (over 45 C for 600 s or more, before the dwell); guard 1 too |

Cone F is the final firing value of a run that completes; a guard-1 trip ends the firing at about the same weak-zone F (the zone is already at its asymptote),
minus the remaining hold. The mid 30 C row of the measured table above is such a case: in firmware it trips guard 1 instead of completing at 40 h / 14.9 h.

Peer distance (`EXEC_FINISH_SHORT_PEER_C`) outcomes for a stalled released zone, sim only (the firmware constant is now 35 C: owner 2026-12-15): L = completes by the latch, T1 = guard-1
trip, T4 = guard-4 trip first.

| short by | peer 25 C | peer 35 C | peer 45 C |
|---|---|---|---|
| 20 C | L | L | L |
| 25 C | L | L | L |
| 30 C | T1 | L | L |
| 35 C | T1 | L | L |
| 40 C | T4 | T4 | T4 (gap over 45 C for 1134 s before the dwell) |

A peer distance of 35 C would carry a zone up to 35 C short; the guard-4 margin then matters only at 40 C and above. Owner question: the margin (20 C) and
`EXEC_FINISH_SHORT_PEER_C` (35 C) together decide the tolerance of a stalled released zone; the margin alone changes nothing between 25 C and 40 C short.

**Negtests** (`tools\negtest.ps1`, per-mutation expect; results in the review reports): sustained lag at the lock, 300 s arrival window, arrival clock only
while the gate waits, healthy-zone requirement, mask OR, held-clock restart, NaN-zone lower bound, resume / NaN glitch keep the released latch, ratchet,
per-tick released-zone latch, released-zone `g1_defer`, spanning-latch EA-11 re-check, hot side unchanged, below band present, guard-4 band present.


## Thermocouple ride-through and PID-required start (decision 71)

Owner decisions 2026-12-16 (study: `sim_tc_ridethrough.c`, results in the dispatch note; TODAY a single zone TC fault aborted 96/96 runs).

**A. Ride-through.** A zone TC hard-faulted (OPEN, range, fault bit, SPI, NaN, stale) after guard 6's 3-read debounce, with at least one other zone TC working (the J7 zone counts when it is a zone):
- `escalate_guard_trip()` hands SENSOR_INVALID to `ridethru_try_enter()` first (`profile_executor_ridethru.c`); true = run continues, no GLOBAL, no `SAFETY_FAULT_SRC_THERMO`. No other working zone TC, or an executor autotune run (`at_run`), keeps today's GLOBAL FAULTED path unchanged (autotune engines untouched).
- Duty (option B): nearest working neighbour by zone index (tie to the lower), `duty = min(1, neighbour duty x ratio)`, `ratio = clamp(u_ff_faulted / u_ff_neighbour, 0.5, 1.5)` with `u_ff = (setpoint - ambient) / K` from `zone_model_at()`. The ratio is cached per (setpoint, neighbour). A missing model (K, tau, L finite and > 0) on the zone or the neighbour: duty 0 (option C), never a 1:1 copy.
- The zone's own PID and guards are skipped (`rt_active`); it is dropped from the ramp lock (`ridethru_filter_lock`, before `weak_release_exec_tick`; the mirrored lock loop itself is unchanged). Working zones keep all guards; SaftyFW untouched (S1/S2 watch every working TC).
- Recovery: 30 s of continuous valid readings, then `seed_bumpless_with_ff()` at the last ride-through duty + `pid_reseed_derivative()` + guard state reset. More than 3 entries in one firing latch ride-through, which, like any other ride-through, has no time limit (owner 2026-12-22).
- **No time limit (owner 2026-12-22; the rtlimit of 2026-12-21 was removed).** Ride-through lasts as long as the thermocouple is lost; there is no per-zone time sum, no `RT_MAX_TOTAL_S`, no status bit 8 / JSON "rtc". The zone follows the nearest working zone (index distance, tie to the lower index) at its duty times the clamped model ratio. Only all thermocouples dead, MAX_TEMP and the guards end the firing. Why not capped: the owner prefers a firing that finishes on the neighbour to one that stops; the cost (blind-zone drift) is in `docs/sim/RTFALL_STUDY.md` and `docs/SAFETY_CASE.md`.
- Status: `profile_exec_zone_status_t.ridethru` (0 off, 1 following, 2 heat off) and `ridethru_follow`; `/api/profile_exec` zone objects add `"rt"` and `"rtf"` only while riding through. Main page zone list shows "thermocouple failed; following <zone>" / "heat off (no model)" (escaped). Log lines name the zone ("zone N thermocouple failed; following zone M", "...; heat off (no model)", "...recovered"). Decision 70's next-start block is unchanged.
- Gate: `sim_tc_ridethrough.c` built with `SIM_TC_RIDETHROUGH_GATE` as `sim_tc_ridethrough_gate` (in the suite): option B, matched-element (x1.0) cells within +-0.35 cone, no abort, no new working-zone guard trip; reports x0.8 / x1.2 over/under counts (not gated). Result: 32 cells, 0 bad; x0.8 0/32 over, 7/32 under; x1.2 8/32 over, 0/32 under.
- Known limit: the executor tick has no host seam, so "the ride-through zone's guards are skipped" is one `&& !z->rt_active` in the tick and is pinned by reading, not by a test; the entry, duty, lock filter, recovery and flap paths are driven directly in `test_profile_executor_prestart.c`.

**B. PID-required start.** `profile_executor_run()` refuses (409, readiness item `pid_missing`, "zone N has no PID constants -- ... (/settings/zones)") when a zone of the profile mask that decision 70's filter keeps (`start_usable_zone_mask`: `< thermo_count`, `thermo_mask != 0`) and that drives the run (not on/off, not monitor-only) has no PID constants. A fresh or erased zone is memset to 0/0/0 (no shipped defaults), so "user-set or autotune-accepted" is `zones_config_pid_is_set()`: any finite gain > 0. The main page links `pid_missing` to `/settings/zones`.

**Guard gate seam:** the tick calls `thermal_guard_tick()` only behind `ridethru_guards_run()`; `test_d71_ridethru_guards_skipped` drives a dead and a frozen flat reading for 2000 ticks (ride-through zone trips nothing, a working zone trips) and pins the call shape in the tick source.

**Review fixes (2026-12-16).** (HIGH-1) The arrival gate (`arrival_gate_tick`, finish-short latch loop) and `ramp_assist_dwell_target_reached` skip a ride-through zone; the NaN reading used to hold the dwell timer (stretch ON, default 100 %) for the whole stretch budget. Pinned by the firmware-level test `test_d71_review_fixes` (the gate sim leaves dead zones out of arrival on its own, so it cannot see this; the firmware test is the guard). (HIGH-2) Only heating zones (control mode not OFF, drives the run, not monitor-only, not ride-through) with a valid TC count as "a working TC" and as neighbours; a dead TC on an OFF zone rides through at duty 0; with `continue_on_zone_trip` ride-through zones count as faulted in `all_heaters_faulted` (LOW-8). (MED-3) The PID-required start applies to PID / PID_FUZZY only; `zones_config_pid_is_set` = finite kp > 0 (ki 0 allowed, kd alone no). (MED-4) A zone whose thermo_mask names the Pico's J7 channel never rides through: GLOBAL FAULTED at once, reason "safety thermocouple (J7) failed; the safety processor cannot watch that zone". This is the ONE exception to "never abort while one TC works" (the Pico's MED-1 rule kills the firing ~60 s after J7 dies; Pico not relaxed). (MED-5) A ride-through zone whose TC reads valid again is checked against its max temperature every tick (`ridethru_maxtemp_trip`), MAX_TEMP escalates GLOBAL. (MED-6) A dead TC on a monitor-only or on/off zone is marked invalid, logged, the firing continues; an on/off zone and an aux following a ride-through zone go to their fail-safe (relay off) because `temp_ok` is false while `rt_active`. (LOW-7) u_ff <= 0 on either zone: duty 0. (LOW-9) resume zeroes `rt_recover_s`.

**Negtests** (`tools\negtest.ps1`, all CAUGHT, baseline passed, real tree unchanged):
- prestart exe (`-Only test_profile_executor_prestart`), 15 mutations: duty cap removed, tie to higher zone, no model copies 1:1, SENSOR_INVALID never rides through, last-TC-lost check removed, debounce 30->3 s, flap latch never, recovery without re-seed, ride-through zone holds the ramp lock, PID check dropped, PID check ignores decision-70 filter, PID check counts on/off zones, ride-through zone still runs its guards, tick no longer gates on the helper: CAUGHT. `RT_RATIO_MAX 1.5 -> 3.0` was MISSED first (the test compared with the macro); fixed with literal 1.5 / 0.5, then CAUGHT.
- JS `test_tc_suspect_ui.js` (`-RequireAssertion`): `pid_missing` not linked: CAUGHT; note not escaped: first MISSED (only the followed zone name was asserted), fixed (failed zone name asserted escaped), then CAUGHT.
- `sim_tc_ridethrough_gate`: faulted-zone duty halved: CAUGHT.
No equivalent mutants.

Review-fix negtests (`tools/negtest.ps1`): prestart exe, 13 mutants, all CAUGHT (arrival gate, dwell-target check, OFF-mode neighbours, J7 exclusion, max-temp check, `all_heaters_faulted` ride-through, on/off `temp_ok`, aux `temp_ok`, resume `rt_recover_s`, u_ff <= 0, PID gate modes, OFF zone heating, monitor-only heater). The monitor-only mutant was first MISSED; a test with every heater dead was added, then CAUGHT. `test_zones_http`, 2 mutants (`pid_is_set` accepts ki alone / kd alone), both CAUGHT. The gate sim stays a mirror and leaves dead zones out of arrival; the firmware-level `test_d71_review_fixes` is the guard for the stretch bug.

Second review (2026-12-16): `ramp_assist_zones_above_band`, the finish-short corroboration / peer-near / weak-released loops and guard 8's `peer_ok` now skip ride-through zones; `all_heaters_faulted` skips OFF-mode zones (a run with only an OFF zone left goes FAULTED); the max-temp check adds the sheath lead like guard 5 and is wired through `ridethru_maxtemp_tick` placed above the TC-less on/off comment; the on/off zone with no working heater keeps firing and goes to its configured fail-safe state (relay OFF by default), not always relay off. Negtests (prestart exe, 10 mutants): all CAUGHT; two were first MISSED (weak-released finish-short loop; max-temp tick wiring pin matched a disabled call) and were fixed with a firmware-level test and a tighter source pin, then CAUGHT.

**WP10 as built, part 1 (2026-12-16; `main_page.html`, `test_main_witness.js`).** Icon in `#chartMeta` (`#witnessConeIcon`, from `st.witness`, set-labelled groups, pinned outline, dot per observed set, "?" for no set / unanchored hot-start), dialog on its own `#witnessPopupOverlay` (`.pid-popup`): setup (no preselection, hold-time choice), observation (tab per set, 4-way cone choice), Preview, plan radios, Apply through `kcConfirm` plus the soft-limit confirm for `learn_big`, learned-start offer (dialog open re-asks `setup`, then `preview/apply learned_start=1`), Undo/Reset learned, stale-preview clear on a polled `seq` change, read-only non-admin panel. All sentences in JS via `kcUnit` ('abs' / 'delta'). Route change: the apply answer carries `followup_min` (decision 69, from `tc_last`; 0 for preview, learned start, healthy look); the page keeps the follow-up time in sessionStorage and shows "Look again around HH:MM" (or "in about N min" when `window.kcClockSynced` is false). No new routes. **Open (part 2):** persist `tc_run` into the finished-run record (the firing history blob is versionless, needs a tail-append migration or a separate small cfg file: decide); predicted cone states on the icon (page shows only the last observation made from this page; needs per-zone `cones` in the `witness` JSON); "Look again" time from the forecast (`half_in_s`/`down_in_s`) for non-admins; zone-card "1228 C (+6)"; read-only trims with Clear trims on the live-edit page and profile view (`test_live_profile_page.js`); end-prompt line; run-level `trims_c`; the headless 360/480 px sweep; hot-start anchoring apply is untested against the real route from the page.

**WP11 as built (2026-12-16; ramp and late look prompt; `witness_cone.c/.h`, `witness_record.c/.h`, `profile_executor_status.c`, `dashboard_json.c`, `main_page.html`, `sim_witness.c`).** Owner 2026-12-15 (decision 67) existed only in the sim. (1) Hold-0 is the run's ORIGIN peak hold summed over every ZONE_RAMP segment of the peak target (`witness_rec_set_origin_plateau_hold`, set at run start next to `witness_rec_set_origin_peak`; a 1222 hold 10 then 1222 -> 1222 hold 0 plateau is 10, not hold-0), never the working copy's dwell: a ramp-look correction that raised it does not cancel the late look. (2) Trigger, re-evaluated each executor tick (`exec_witness_look_due_tick`, no clock, pause-proof): in the peak segment and not dwelling, `witness_look_reached(lead, peak, rate, sp, zone)`: rate > 0 the live shared setpoint `>= peak - rate * lead / 60`; a step peak (rate 0) the coldest valid active zone's measured temperature `>= peak - 60 * lead / 60` (`WITNESS_STEP_PEAK_RATE_C_H`, decision 17). Leads: ramp look `WITNESS_RAMP_LOOK_LEAD_MIN` 30 (the plan's "30 min before the peak", the sim's `EV_RAMP 30.0`), late look `WITNESS_LATE_LOOK_LEAD_MIN` 10 for an origin plateau hold of 0 only. (3) The state latches in the record (`look_due`, `look_due_at` = the record's `look_count` when latched; `witness_rec_commit` and the anchoring commit bump `look_count`): it clears when a look is committed after it was latched (that look is then done and never re-prompts: `ramp_look_done`, `late_look_done`), when the peak is past, or with the run; a late due supersedes a ramp due. A look taken before the look became due does not satisfy it. (4) `GET /api/profile_exec` `witness` gains `look_due` (`"ramp"`, `"late"`, `null`) and `look_eta_min` (minutes to the next pending look, 0 when due, `null` unknown), written from `profile_exec_status_t` on every status (not part of the 20 s `learned_start` / `pred` cache, so never stale); `profile_exec_status_t` grew by 3 bytes. (5) `main_page.html`: a non-modal span in the cone icon "Look at the cones now" (due) or "Look at the cones in about N min" (eta 1 to 30 min); the icon already opens the look dialog; no native dialogs. (5b) The decision 69 follow-up look is the same mechanism (scope added by the coordinator): the tc commit arms `fu_armed` / `fu_due_at_s` = the look's firing clock (`total_elapsed_s`, pauses do not advance it) + `followup_min` (a later look without a follow-up disarms it); the tick latches `look_due` = `"followup"` once the clock passes it (a ramp / late due keeps precedence), a committed look clears it, past the peak it is dropped; the page's sessionStorage path (`witnessFollow`, `witnessScheduleFollowup`, `witnessLoadFollowup`, `witnessFollowupLive`, `witnessLookAgainText`) is removed, so a reload, another device and a viewer all see the prompt; the apply answer's `followup_min` only adds "Look again in about N min" to the dialog message. (6) `witness_late_look_due_s` deleted (it needed a peak clock time nobody has). Sim: the late look is a clean EV_RAMP look at lead 10 appended by `obs_plan` for a hold-0 cell (LOW-1 fixed: it no longer copies the last ramp look's whole event, so FFL hold-0 cells inject their false flag on the late look alone); the sim trigger calls `witness_look_reached`; new step-peak cells (`fcfg_t.step_peak`, report only). Measurements are in the sim log table below. **Round 2 (Opus review fixes, 2026-12-16).** (HIGH-1, corrects the first build's finding) A step peak (`ramp_c_per_hr <= 0`) is `dwelling` from its first tick with `segment_elapsed_s` 0, but the schedule does not advance until the zones are near it: the ramp lock (`EXEC_RAMP_LOCK_BAND_C`, 25 C below the peak, always on) skips the whole stepping branch while a driving zone is further below, and with stretch ON `arrival_gate_tick` then also holds the dwell timer at 0 until every driving zone is within `progress_band_c` (3 C default) of the peak (budget = `stretch_max_pct` of the PLANNED time, which a profile of a single step does not have: it needs a ramp before it). `exec_witness_look_in` therefore keeps `in_peak_ramp` true for the peak segment of a step profile while `dwelling && segment_elapsed_s == 0` (the first build evaluated it on one tick only) and keys on the arrival gate's own zones through ONE shared predicate (`arrival_gate_zone`, used by `arrival_gate_tick` and the look window: driving zones only, weak-released zones skipped, a stalled zone counts as arrived, each zone measured against its own arrival reference `actual - exec_zone_arrival_ref_c` so a negative trim counts: `zone_c = peak + min(gap)`). Windows for a 1000 C hold-0 step: stretch ON, ramp look from 970 and late look from 990 (both before the 997 gate); stretch OFF, the hold-0 step ends the moment the lock releases (975), so the ramp look (970) still comes but the late look (990) never does: the record sets `look_note` = `WITNESS_LOOK_NOTE_STEP_NO_HOLD`, JSON `look_note: "step_no_hold"`, and the page says "No late look prompt: step peak with no hold" in the read-only panel and the setup (never promises a prompt). (The coordinator's call said "no look prompt" for that case; the lock leaves the ramp-look window open, so the text names only the late look.) The sim now follows production (STEP: lock 25 C then gate 3 C; STEPN: lock only). Pinned by `test_wp11_step_peak_real_stepping` (the real `executor_task_entry` tick loop, nothing set by hand). (Round 3) (MED-2) On an equal-target plateau (1222 hold 10, then 1222 hold 0) `profile_peak_segment_index` returns the LAST segment, but the climb runs in the FIRST: the window opens on the first contiguous segment at the peak target and takes its rate; the setup route (`wit_peak_seg`, `witness_seg`) keeps the last segment and the hold-0 plateau sum is over the same equal-target ZONE_RAMP segments, so they agree. (MED-3) `look_note` ("step_no_hold") is now live from whether the gate can still wait (`arrival_gate_can_wait`: heating segment, stretch on, `arrival_wait_s + stretch_total_s < 2 * budget`, budget = `stretch_max_pct` of the planned time): a profile of steps only (budget 0) and an aged kiln with an exhausted budget both give it; the page shows "The late look can't be prompted for this firing: give the peak a ramp rate or a short hold." in the setup and the read-only panel. A hold-0 step peak the gate cannot hold behaves like STEPN (stretch-off grid): 2 of 30 cells over, max +0.428 cone, OUTSIDE the +/-0.35 band; this is an open owner decision (the sim's gated grids do not include it). (LOW) Once the peak dwell timer has started the window is closed for the run (`look_win_closed`), so CL-03 `dwell_too_hot` resetting `segment_elapsed_s` mid-hold cannot reopen it. (Round 2) (MED-2) `exec_enter_terminal_state` calls `witness_rec_look_clear` (stop, abort, fault, done all funnel there): `look_due`, `fu_armed` and the eta clear; `profile_executor_get_status` reports `witness_look_due` / `witness_look_eta_min` / `witness_look_note` only in RUNNING or PAUSED. (MED-3) A ramp look supersedes a latched follow-up and keeps its `look_due_at`, so the one look that answers both marks `ramp_look_done` and the user is not prompted again right after looking. (LOW-6/7) The tick computes the eta (`witness_record_t.look_eta_min`, int16, -1 unknown; 32000 cap) and `look_note`; `get_status` only copies them (no `witness_look_in_t` on its stack); the record tick returns before the due logic when no set is placed. (LOW-5) `look_due`, `look_eta_min`, `look_note` and the cached `run` / `learned_start` text are in the worst-case witness budget test; the witness object is part of `GET /api/profile_exec` (`DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE`), not `/api/status`: earlier "/api/status worst case" figures for it were the wrong buffer. (LOW-8) The FF late-look improvement (FF@L 109/0/11 -> 111/0/9) is by construction: the false flag now sits on the late look alone, so the late look carries it (measured, but not an independent validation). (LOW-9) The record is RAM only: after a reboot, or when sets are re-placed with the setpoint already past the ramp threshold, the ramp look prompts at once.

**WP10 as built, part 2 (2026-12-16).** Review fixes: no cone defaults to Upright and no zone is pre-ticked (Preview refuses until every cone of every ticked zone is set); opening the dialog writes nothing (the learned-start offer is read from the polled `witness.learned_start`, cached 20 s and cleared by every route action); the follow-up in sessionStorage is scoped to the run (`witness.run` = `run_id << 32 | run_started_unix_s`, from `profile_executor_run_key()`), dropped on a run mismatch or a terminal state and shown as "Look again now" once due; a `seq` change clears the learned-start preview too; Undo/Reset name the zone and offer a choice with several sets; deltas show one decimal under 1 and never "+0". Persisted `tc_run`: the firing-history blob is untouched; a separate versioned file `witness_runs.bin` in the cfg LittleFS (`drivers/persist/witness_run_store.c`, ring of the last 8 runs, 48 B entries in tenths of C, keyed by profile id and run start), written once at run end from `firing_stats_persist_impl` on the flash worker, a missing or corrupt file is an empty ring; like the firing history it is not in backups, and it is in the profiles-scope reset list. `GET /api/firing_history` adds a sibling `tc_runs:[{run_started_unix_s, tc_run:[...]}]`. `GET /api/profile_exec` `witness` gains `pred:[{zone,cones:[[state,bend]x3]}]` (the kiln's own predicted cones at dT 0, from the same hook and cache as `learned_start`; absent for a hot start) which the icon draws until the user records a look. Zone card: "target 1228 C (+6 C)" from `own_setpoint_c`/`trim_applied_c`. `live_profile_page.html` and `profiles_page.html` show the trims read only with a Clear trims action (`clear_trims=1` on the live save; on the profile editor the next save); the end prompt reads "Includes cone corrections: peak hold +15 min, zone 1 +6 C" from `witness.net_min` and the working copy's trims, so a run-level `trims_c` field was not needed and `profile_exec_status_t` did not grow. Headless sweep (Edge, an iframe at 360 px and a 480 px window, 1 and 3 sets, stubbed status): the icon stays on one row under the graph, long zone names wrap, no clipping. Not done: the "Look again" time from the forecast for non-admins.

**WP10 part 2 review fixes (2026-12-16).** `GET /api/firing_history` `tc_runs` writes straight into the response buffer (no 640 B stack item buffer), loads the ring once per request into the heap (`witness_run_store_load()` then `witness_run_ring_find()` per record), and `witness_run_ring_validate()` reads through a const pointer; httpd honest free stays 1816 B. A version bump or size mismatch of `witness_runs.bin` reads as empty and is overwritten (no migration). A firing-history slot delete removes that profile's entries (`witness_run_store_erase_profile()`, from `firing_stats_erase_impl()`). The status hook cache (`learned_start`, `pred`) lives in PSRAM (`.dram0.bss` 63344 B), is keyed on seq, segment, masks, flags, run key, `live_profile_generation()` and a new `live_profile_change_epoch()` (bumped by a profile delete), is read only after the route lock is taken, is marked valid only after a successful load, and is dropped by every route action (`wit_cache_invalidate()`); a live-edit save / apply / fork / decide moves the generation by itself. `witness.run` is sent as a string (it can pass 2^53); the page compares strings. The end-prompt line is fetched once per pending decision together with the working copy; Clear trims is shown to admins only. Negtests (`tools/negtest.ps1`, all CAUGHT): kilnfw-host `test_witness_run_store|profiles_live_witness_http|dashboard_exec_http_handlers|prestart|profiles_http` with 8 mutations (epoch in key, cache-on-failed-load, dispatcher invalidation after a rerun, erase-profile write guard, remove-profile compaction, history-erase hook, delete epoch bump, double ring load); JS `test_live_profile_page` 2/2 (admin-only button, once-per-decision) and `test_main_witness` 2/2 (string run shape, run compare).

**WP10b (2026-12-16, Opus re-review fixes of WP10).** HIGH-1: the setup step never shows a literal set. `GET /api/profile_exec` `witness` carries `cone_set_pre` (labels, guide / firing / guard) or `cone_set_pre:null` with `cone_set_pre_reason` (`busy`, `not_running`, `no_peak`, `past_peak`, `cone_range`, `no_memory`), from `wit_select_set()`, the very function setup freezes with (so they cannot differ; test `test_cone_set_pre_equals_setup`). It is named `cone_set_pre` and not `cone_set` because `cone_set` stays `null` until frozen (sec 5.1 said `cone_set` = the forecast set before setup); it is emitted before AND after setup (Change sets shows the current forecast set). It costs a schedule flatten and the forecast of every cone, so it is cached in PSRAM per (run key, record seq, live generation, profile-store epoch) and dropped by every route action. The page shows the set, requires the tick "The cones in each set are X, Y, Z" before Place cones is enabled (the tick is for that exact set; a poll that moves the set withdraws it), and disables setup with the reason when the set is unknown. The setup answer carries `cone_labels`; when the frozen set differs from the one shown (the forecast moved between the GET and the setup) a blocking notice names the new set and observation is impossible until it is acknowledged. MED-1: after a preview the form is redrawn with the previewed ticks and cone states; any change of the form (change event) clears the preview; Apply re-reads the form and refuses unless it equals the previewed reading; the confirm text lists the cone states per set ("Cones seen: Middle: cone 5 Down, ..."); a poll that marks the preview stale re-renders from the form read back off the screen, so a half-entered form survives. LOW-3: the preview answers `trims_cur_c` (the working copy's trims) and a record-only apply sends it as `expect_trims`. LOW-4: the icon prediction stays at dT 0 (the offset in use needs the full per-zone inference, too costly on the GET path); the entry carries `uncorrected:true` for a zone that has been looked at and the page labels it (title, aria "observed, estimate shown is uncorrected"), never "not observed". LOW-5: Undo / Reset with `saved:false` shows "Not undone/reset: the learned offset could not be saved." LOW-6: trims text prints the zone name ("Middle +6 C"; "Zone N" when the name is not loaded) on the live-edit page (names from `/api/zones`, loaded once) and the profile view. LOW-7: Preview refuses and names a set whose cones are chosen but whose tick is clear. LOW-8: a preview is also stale when `cone_gen` moved. LOW-9: the learned-start plan is the recommended plan of its own preview. LOW-1: `check_httpd_task_stack_budget.py` gains the edge `append_witness_json -> wit_witness_extra` (and from `append_exec_witness_zones_json`, which may inline it): the status GET handler now measures 4208 B against the 4608 B ceiling (worst handler unchanged at 4576 B, honest free 1816 B). LOW-2: `DASHBOARD_JSON_WITNESS_HOOK_BUDGET` 640 B is added to `DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE` (hook worst case 48 + 448 + 80, `_Static_assert` in the route file); the buffer is a PSRAM heap block so `.dram0.bss` is unchanged (63536 B of 65700); the worst-case render tests install a stub hook that fills the asserted 576 B (run 48 + cache 448 + pre 80; 1312 B of 1536 with the hook). Rounds 2 and 3: setup REQUIRES `expect_cones=<labels>` (missing gives 400 `bad_request`, so a stale cached page after an update cannot skip the check); when the frozen set differs the server refuses with 409 `cone_set_changed` plus `cone_labels` and the page re-shows setup with the new set and a fresh tick (the client notice stays as a second layer). The `live_gen` cache key is proven by a test that fills the cache before `edit_working` (no explicit invalidate there). A one-poll busy (`cone_set_pre:null`) neither clears the tick nor says changed (named test assertion). Labels in `cone_set_pre` and `cone_labels` are JSON-escaped; non-running states return early before allocating `wit_work_t`. Fallback zone names and aria text are 1-based (`Zone N`, `Zone 2: ...`). `err_extra` is 128 B (format-truncation). Worst handler `profile_exec_start_post_handler` 4576 B of 4608 B; `.dram0.bss` 63536 B of 65700. Negtests, all CAUGHT: `test_main_witness.js` 16 + 4 (setup body lacks expect_cones, busy-poll, zone-name 0-based, aria 0-based, busy-clears-tick), `test_live_profile_page.js` 4, kilnfw-host `witness_http|dashboard_json` 10 + 3 (expect_cones unchecked, live_gen, expect optional).

**Weaktop update 2026-12-20 (replaces the guard-scale equal-miss test above).** `wzr_decide` now works on heat work in cones against the planned heat work: E = lead excess (two hottest healthy zones, forecast coast included), S = laggard shortfall. `E < 0`: nothing; `E >= 0.30`: backstop; `E >= S`: equal miss; both END THE HEATING (dwell, `at_end_hold_req`, lowered shared target) instead of releasing the zone, and are no longer stretch-dependent. The stretch cap still releases the weak zone and the schedule runs on. A zone more than `WZR_LEAD_BACKOFF_C` (10 C) above the lowest eligible reading is controlled to lowest + 10 C while a lagging zone holds the schedule (`weak_release_lead_tick`, `lead_backoff_c` in `zone_commanded_setpoint_c`; returns at 3 C/min). Not for autotune runs. See `docs/sim/WEAKTOP_STUDY.md` section 8.

**Weaktop round 2 (2026-12-20; the shipped coast constants are the round 3 ones).** `wzr_forecast` adds a per-zone coast (`wzr_coast_f`: the heat work a zone adds while it cools after heat-off, exponential cool-down with the zone's stored plant tau x 0.2 (`WZR_COOL_TAU_FRAC`) when the tau is at least 60 s (`WZR_COOL_TAU_MIN_S`), else 7200 s (`WZR_COOL_TAU_DEFAULT_S`)) to each lead zone's F before E is taken; `WZR_COAST_CONE` (0.02) is only the floor. The end rule keeps running after the laggard stops holding the schedule (held earlier in the run), and a heating end also skips the remaining plan-tail segments (`weak_release_skip_tail`). Units: a "cone" is the firing cone the witness engine selects for the plan. **Weaktop round 4 (2026-12-21).** E is the hottest lead (not a mean of two); the rule is judged every tick once E is within 0.10 cone of the cap or of S; the plan tail (segments within `WZR_PLAN_TAIL_C` of the peak) is judged too and an end before or in it skips the rest; the heat work uses the witness engine's per-zone offsets (own observed, median of observed, learned start, else the 6 C assumed lag) for both the zone and its plan; a lead held back by the back-off is judged against its own setpoint at the ramp lock; post-hold judging arms only after 300 s of hold-back or a release. See `docs/sim/WEAKTOP_STUDY.md` 8.3.
