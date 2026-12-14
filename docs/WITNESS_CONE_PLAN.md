# Witness cones on the web dashboard: plan

Status 2026-12-13: **plan only, nothing built.** Owner answers of 2026-12-13 (two rounds) and a
second deep review (checked against origin/dev `69921df08`) are folded in; open questions in sec 11.
Paths below are under `firmware/KilnFW/App/` unless they start with `tools/`, `docs/` or
`firmware/SaftyFW/`.

Owner request, paraphrased:

> Do we have any heat-work offset controls anywhere? Put an icon of a 3-cone set just below the
> graph on the right. The icon shows what the program thinks the cones look like. The user taps it,
> sets which cones are bent (as seen through the spy hole), confirms, and the profile is altered to
> allow more time for the centre of the kiln to reach temperature.

Interpretation: standard Orton witness sets, each a guide cone (one below), the firing cone and a
guard cone (one above). The user places one set, or up to one per zone, and names the zone each set
sits beside. The icon draws the firmware's **predicted** bend of each cone from accumulated heat work
at that zone. The user records the **observed** bend. The peak hold of the running firing is then
lengthened or shortened (owner 2026-12-13), and/or single zones' peak setpoints trimmed by a few
degrees (sec 4.8), so every set's firing cone comes down and no guard cone does (sec 4.4), through
the existing live-edit path, behind a preview and a confirm. The current firing uses each
observation at once; a stored per-zone learned offset takes one step per firing towards the latest
observation and seeds later predictions (sec 7.1). A firing started hot shows "unknown" until the
user's first observation re-anchors it (sec 3.6).

---

## 1. What exists today (answer to "any heat-work offset controls?")

**No.** No user control offsets heat work. These pieces exist:

| What | Where | What it does | Heat-work offset? |
|---|---|---|---|
| Per-zone heat-work estimate | `drivers/control/heatwork_estimator.c/.h`, `heatwork_kinetics_table.h` (generated from `tools/PcTools/src/kilnctrl/data/orton_ss_rates.csv`) | One Arrhenius integral per Orton self-supporting cone (38 cones, one Kissinger fit per cone to Orton's 27/108/270 F/hr columns), every 1 s tick for every active non-faulted zone including monitor-only, through PAUSED, and through the natural cool until 150 C below peak. Reported as `/api/profile_exec` `zones[].heatwork{active,cone,target_cone,pct,eq_c}`. | No. Display only (`heatworkBarHtml()` in `main_page.html`). RAM only. |
| Ramp-assist dwell credit | `profile_executor_ramp_assist.c`, `cone_table.c` | Banks heat work while a zone lags near a target, then **shortens** the following dwell, capped at `EXEC_DWELL_CREDIT_MAX_FRACTION` (0.5 of the dwell as it was at dwell entry). On by default. | No. Automatic, shorten only. Sec 4.6. |
| Ramp stretch and arrival gate | same flag | Lengthens a ramp the kiln cannot follow; holds the dwell timer until zones arrive. | No. |
| Stall finish-short latch (owner 2026-11-19) | `profile_executor_internal.h` `finish_short*` | A stalled aged kiln finishes the hold at the stalled temperature, guard 1 relaxed for that dwell. | No. Sec 4.7. |
| TC calibration and sheath lag | `zones_config_apply_cal()`, `tc_lag_comp.c` | Correct the measured temperature. | Indirectly. Zone writes are 409 while running. |
| Live profile edit | `drivers/http/profiles_live_http.c`, `drivers/persist/live_profile.c`, `/live_profile` (ADMIN); LCD "Edit firing" via `drivers/ui/ui_edit_firing_apply.c` | Forks a working copy into a user slot, validates HARD, window-checks, saves; the executor picks it up; Save as / Overwrite / Discard at the end. | **The only manual route.** An admin can change the peak `dwell_min` by hand. Nothing says by how much. |

No witness-cone UI exists anywhere.

---

## 2. User flow

1. A firing is RUNNING or PAUSED. Under the history graph, at the right of the legend row, the
   dashboard shows the cone icon. Every viewer sees it, including unauthenticated dashboard viewers.
2. **No set is placed at run start** (owner 2026-12-13: no default zone). The icon shows three
   neutral cones with a "?" and "Cones: choose zone". An admin who taps it gets the setup step:
   "Cone sets sit beside:" (one tick box per zone, none preselected, at least one required), the
   fixed cones ("Place cones 5, 6, 7 in each set", sec 3.4), each ticked zone's learned offset with
   Undo and Reset links (sec 7.1), and "Hold time follows: all sets (recommended) / the set at zone N"
   (sec 4.4). Saving makes the predictions appear for every viewer. A non-admin who taps gets "An
   admin has not chosen where the cones are yet."
3. With sets placed, the icon shows one small 3-cone group per set, labelled by zone, each drawn at
   its predicted state. A non-admin tap opens a read-only panel: per set the predicted states, zone,
   offset in use and recorded observations, "Look again around 14:35" (when the firing cone is
   predicted to reach Half, then Down; "in about 25 min" when the clock is not set), and "Sign in as
   admin to record cones". After a hot start each group shows "?" and "Unknown, look at your cones"
   until the first observation (sec 3.6).
4. An admin tap opens the observation step: one tab per set (ticked once observed this firing), per
   cone a 4-way choice (Upright / Starting / Half / Down, each with a small cone drawing, the
   prediction marked), a "Change sets" link back to setup, and **Preview**. The user records any or
   all sets. The server computes the change and returns structured fields; the dialog builds the
   sentence in the selected unit (owner rule: unit everywhere), e.g.
   "Zone 2's cones are 12 C behind the estimate. Peak hold (segment 4, 1222 C): 10 min -> 25 min.
   The firing ends about 15 min later. Learned offset for zone 2: +4 C -> +7 C.",
   "All sets are ahead of the estimate. Peak hold: 30 min -> 18 min. Observe again before the hold
   ends.", "Zone 2 needs 25 more min, but zone 1's guard cone would go down after 12 min. Peak hold
   +12 min only.", or "Cones match the estimate. No change." When a trim is possible (sec 4.8) the
   preview lists the plans as choices with one marked recommended, e.g. "Recommended: zone 2 peak
   setpoint 1222 C -> 1228 C for the rest of the hold (rises at 60 C/hr); hold unchanged." and
   "Or: peak hold 10 min -> 28 min for all zones."
5. **Apply** opens the shared in-page confirm (`kcConfirm`) repeating the exact sentence. If the
   learned-offset update goes past a soft limit (sec 7.1), a second confirm names it ("Change the
   learned offset for zone 2 by +9 C, more than the usual 3 C?"); declining applies the change with
   the update held to 3 C. The server recomputes, refuses if the answer moved (sec 5.2), applies
   through the live-edit core (sec 4.5), updates the offset and logs the observation. The executor
   picks the change up on its next tick.
6. The icon then shows the last observation per set (a dot per cone) and the net minutes changed. The
   user may observe again; each observation is computed afresh and bounded (sec 4).
7. At the end, the existing live-edit prompt offers Save as / Overwrite / Discard. The web prompt
   gains one line naming the cone corrections ("Includes cone corrections: peak hold +15 min, zone 2
   +6 C"), because they are specific to this load. The LCD "Keep?" page is unchanged; it saves trims
   silently, and the LCD setpoint shows the shared value without the trim (recorded, no new LCD
   screens).
8. After the firing the icon stays read-only (final estimate, observations) until the next start.

---

## 3. Heat-work model

### 3.1 Prediction: reuse `heatwork_estimator`, add one accumulator

The estimator integrates `F_c += exp(lnA_c - E_c/(R T)) dt_h` for all 38 cones per zone in double,
inside `s_exec` (`EXT_RAM_BSS_ATTR`, PSRAM). It reproduces the chart within a few C for constant-rate
ramps (`test_heatwork_estimator.c`, `heatwork_chart_points.h`). **Keep this model.**

To shift the estimate to "the cones are dT colder than this TC" without history, add a sensitivity
accumulator per cone inside `heatwork_accumulate()` (so both call sites, the run tick and the
paused/cooling tick, get it). It reuses `k` from the same loop:

```
S_c += k_c(T) * E_c / (R T^2) * dt_h        // = -dF_c/d(dT) at dT = 0
F_c(dT) ~= F_c * exp(-dT * S_c / F_c)        // heat work at a uniform offset dT below this TC
```

Exact to first order in log space; the second-order term is about 2 % at 30 C and 6 % at 50 C for
cone 6. 38 doubles per zone, PSRAM only. WP1 checks it against exact re-integration (sec 9.1).

**Hold extrapolation is the weak point.** Orton publishes no hold data and the per-cone fits span
only 27 to 270 F/hr. At the cone-6 chart temperature (1221 C) the model brings the guard cone from
its chart-point F to Down in about 21 min; for cone 04 and 5 it takes about 68 min. Orton's own rule
of thumb is "soaking for about 1-2 hours" to deform the next cone. So the model probably credits holds
1.5 to 3 times too fast at some cones. Effect: extensions come out short and shortenings come out
long, both towards under-firing. The per-correction shorten cap (sec 4.4) and the re-observe loop are
the answer. WP1 records the model's hold-to-next-cone time for cones 010 to 10 next to Orton's rule.
The UI calls every number an *estimate*.

### 3.2 Cone states

Orton's definition (owner 2026-12-13): **Down** = tip at or below the top of the base, 4 o'clock or
lower, which is the chart temperature and the estimator's F = 1. **Half** = bent past about 45
degrees with the tip still above the base.

| State | What the user sees (dialog picture) | F interval (calibration constants) |
|---|---|---|
| 0 Upright | no visible movement | F < 0.50 |
| 1 Starting | tip has moved, bent less than about 45 degrees | 0.50 <= F < 0.70 |
| 2 Half | bent past about 45 degrees, tip still above the top of the base | 0.70 <= F < 1.00 |
| 3 Down | tip at or below the top of the base (4 o'clock or lower) | F >= 1.00 |

Thresholds re-derived for the new Half: bend taken as linear in F from first visible movement (F 0.5,
unchanged guess) to 4 o'clock (F 1, 120 degrees from upright) puts 45 degrees at F 0.69, so Half
starts at 0.70 (about 10 C before the endpoint on a 60 C/hr cone-6 ramp; Starting about 18 C). Both
are guesses; the event log keeps every observation so they can be refined offline, and W10 shifts
them by 0.15 F. The icon and the dialog pictures are redrawn to these definitions (sec 6).

What the kinetics say at the chart point (firing cone F = 1 on a 15/60/150 C/hr ramp, firing cones
018 to 13): the guide cone is at F 1.17 to 26 (Down) and the guard cone at F 0.02 to 0.87, mostly
Upright or Starting; with Half from 0.70 a few slow-ramp guards (cones 1 and 2 at 15 C/hr at least;
cones 1, 2 and 3 sit only 5 to 10 C apart on the chart) read Half, and WP1 lists them. So "guide
down, firing down, guard not down" always holds.

The per-cone fits are independent, so adjacent cones' rates can cross (cone 4 heats faster than
cone 3 above about 1200 C). The predicted states are therefore clamped so a hotter cone is never
shown more bent than a cooler one.

The firmware also sends `bend` (0..1000) within the state so the icon moves smoothly. JS maps
`bend` to an angle and nothing else: about 8 degrees upright (mount lean), 45 at the Starting/Half
boundary, 120 (4 o'clock) at Down, at most about 165.

### 3.3 Which temperature drives it

The estimate is per zone; the hold is shared by all zones. **The user places one set, or up to one
set per zone, and picks each set's zone every firing (owner 2026-12-13); there is no default and no
prediction until then.** Any active, non-faulted zone is offered, including monitor-only zones (a
monitor-only TC beside the cones is the best witness the hardware can give; the setup step says so).
With `THERMO_CHANNEL_COUNT` = 3 that is at most 3 sets. The choice lives in the RAM witness record
(sec 7), is cleared at run start, and is not stored per profile. If a set's zone faults, that set
becomes read-only with "Zone N thermocouple fault" and stops driving or capping the hold; the other
sets carry on.

### 3.4 Which cones (fixed set, owner 2026-12-13)

Always one guide (one below), the firing cone, one guard (one above); the user cannot change them in
v1.
- **Firing cone, every profile (owner 2026-12-13, builtin rated cone names ignored):** the cone
  whose forecast F at the end of the planned schedule (every segment through the peak and its hold,
  at the planned rates, from ambient, dT 0, no learned offset, no trims) is closest to 1, measured as
  \|ln F\|. For a 0 min hold this is the old "closest chart cone at the peak ramp rate" answer; a
  long hold picks a hotter cone. This replaces the estimator's "hottest at or below on the 108 column"
  rule for the witness only; the zone card bar is unchanged. Computed on the httpd task (38 cones,
  ramps stepped, holds in closed form, sec 3.5). It follows the schedule until setup, then is
  **frozen** with the sets (the cones are in the kiln); witness changes never move it. A later Edit
  firing that would pick another cone says "The schedule now aims at cone 7; the cones placed are 5,
  6, 7" and Change sets recomputes.
- **Guide and guard** are the neighbouring whole cones (`05HALF`/`5HALF` skipped as neighbours,
  allowed as firing cone).
- **Valid firing cones: 018 to 13**, so all three cones have 3-point fits (022, 021 and 020 have only
  2 chart points). Outside that range the icon is ineligible: "No witness set for this peak
  temperature."
- **Orton self-supporting cones only**, labelled as such (owner).

### 3.5 Cost

- **Control tick:** the `S_c` multiply-add. Nothing else.
- **Status read** (`profile_executor_status.c`, under the lock, by copy): `F`, `S` of the 3 cones for
  each set's zone, mapped by a pure function to states and `bend`.
- **Preview/apply** (httpd task, outside `s_exec.lock`, on a snapshot): inference, forecast, solve.
  The hold is at constant temperature, so its heat work is closed form, `k_c(T_hold - dT) * r`, and
  the hold needed is solved directly (`r = (1 - F_hold_start) / k`), with no time stepping; only a
  remaining ramp is stepped (60 s float steps, a few hundred exp at most). Buffers on the heap
  (PSRAM), never on the 8 KB httpd stack.
- **Browser:** drawing and form handling only.

### 3.6 Hot start: unknown until the user looks (owner 2026-12-13, coordinator design adopted)

Why: the estimator starts at F = 0 at run start, so a firing restarted hot has no record of the heat
work the cones already took. Its predictions would read far behind, and the first correction would
be a large over-fire extension. Only the cones know; so the firmware asks.

- **Hot start** = `s_exec.warm_started` (entry past segment 0, `profile_executor_start.c`), or the
  run's profile is a live-edit working copy, or any set zone's first sample is above 400 C (inside a
  leading ascent `warm_started` stays false). WP1 pins 400 C as the highest start temperature whose
  missed history is under 0.02 F for cone 018 at 15 C/hr, and moves it if not.
- **While unknown:** icon "?" with "Unknown, look at your cones"; preview answers "Record your cones
  first; this observation sets the estimate"; no hold or trim correction and no learning.
- **Re-anchor (the first observation of each set):** the missing history is modelled as `t_x`
  minutes at the zone's current temperature, added to that set's `F_c` and `S_c` (one parameter, so
  the three cones stay mutually consistent by the kinetics). `t_x` is chosen from the observed states
  by the sec 4.3 interval rule (midpoint; an all-Upright reading bounds `t_x` only from above, so the
  set stays unknown with "Look again nearer the top"). The anchoring apply changes no hold or trim
  and teaches nothing; its dT is the set's offset in use (learned offset, else 0). Later observations
  are ordinary. Zones without an anchored set get the largest anchored `t_x` at their own
  temperature, which only tightens their guard caps.
- **Caps cannot be reused by restarting.** Lengthening headroom at run start = 120 min - max(0,
  working peak `dwell_min` - origin peak `dwell_min`), origin from the `live_edit_v1` record; within
  the run lengthenings spend it and shortenings do not refund it. The 25 C trim total is checked on
  the profile's stored trims, never a RAM counter, so it carries across restarts too. A profile saved
  with Overwrite is a new baseline (saving it was the user's deliberate choice).

---

## 4. Correction rules

One pure module, `drivers/control/witness_cone.c/.h` (no FreeRTOS, no I/O), host-tested whole.

### 4.1 Inputs

Observed states per observed set, each set zone's snapshot (`F_c`, `S_c`, 3 cones), every heating
zone's `F` and `S` for the guard cone (sec 4.4 guard cap), the running and origin profiles, segment
index, dwelling flag, **dwell elapsed** (`segment_elapsed_s` while `dwelling`, else 0: the counter
also runs during the ramp, resets at dwell start and is rewound by the arrival gate and the too-hot
restart, `profile_executor.c` about lines 1185-1360), each set zone's recent mean (mean of the
filled `settle_ring` buckets, current reading if none), the finish-short latch, the witness record
(sets, controlling set, each set's offset in use, anchor state, hot-start flag), and the learned
offsets with their run-start values.

### 4.2 Refusals, checked first, shown verbatim

| Condition | Code | Message (draft) |
|---|---|---|
| Not RUNNING/PAUSED (incl. FAULTED, DONE) | 409 | "No firing is running." |
| No set placed | 409 | "Choose where the cones sit first." |
| Hot start, observed set not yet anchored (sec 3.6) | none: the apply anchors, changes nothing | "Record your cones first; this observation sets the estimate." |
| An observed set's zone faulted or inactive | 409 | "Zone N has no valid reading. Record the other sets or change sets." |
| Past the peak hold (segment index > peak index) | 409 | "The peak hold has finished. Use Edit firing to change the schedule." |
| An observed set's zone more than 100 C below the peak target (Orton: the last 100 C sets the cone) | 409 (preview still answers) | "Too early to judge. Observe again nearer the top." |
| States out of order (a hotter cone more bent than a cooler one) | 400 | "A cone cannot be more bent than the cone below it. Check the order." |
| No dT fits all 3 observations | 400 | "These cone positions contradict each other. Check the cone numbers." |
| \|dT\| > 50 C (hard limit, also the learned-offset ceiling) | 400 | "The cones differ from the estimate by more than 50 C. Check the cone numbers and zone." |
| Stale seq, live generation or `expect_dwell_min` | 409 | `LIVE_GEN_STALE_MSG`, or "The estimate changed. Review again." |
| Live-edit core refusal (no free slot to fork, cfg unmounted 503, restore in flight, window) | as the core | the core's text |

### 4.3 Inference

Each observed state is an F interval (sec 3.2), which `F_c(dT)` maps to a dT interval; each is
widened by 1.5 C on both sides (reading tolerance), then the three are intersected (empty, that is
more than 3 C apart: refused as contradictory). **Direction first**, against the set's offset in use:
- offset in use inside the interval: no change (record only);
- interval wholly colder (cones further behind): **lengthen**, dT = midpoint of a two-sided interval,
  the finite end of a half-open one;
- interval wholly hotter: **shorten**, dT = the colder end, the least-ahead reading the cones allow.
  A hold cut too short cannot be put back once it has ended, so shortening asks for the strongest
  evidence.

dT absorbs every source of mismatch (centre lag, TC calibration, model error), so the UI says "cones
are about 12 C behind the estimate", never "the centre is 12 C colder". dT is always the **total**
offset from the raw TC estimate, so the learned offset (sec 7.1) is never counted twice. Each set's
**offset in use** is its latest dT this firing, or the zone's learned offset before its first
observation; predictions, forecasts and guard caps use it.

**Ramp versus hold.** Centre lag is about ramp rate times a time constant, so it is largest late in
the ramp and shrinks during the hold. A dT inferred during the ramp therefore overstates the hold
offset: extensions come out long (towards over-fire), shortenings short (safe). The 100 C gate, the
per-correction caps and re-observation bound it; sim W2 and W7 include ramp-time observations and
measure it. If those cells miss the pass criterion on the over-fire side, a decay of dT over the hold
is added to WP2a before WP5a starts.

### 4.4 The correction

- **Peak segment:** the ZONE_RAMP segment at or after the current index with the highest `target_c`
  (later wins a tie). Only its `dwell_min` and the per-zone trims (sec 4.8) ever change. No segment
  is inserted or removed, no `target_c` or rate is touched, later segments (drop-and-hold, controlled
  cooling) run unchanged.
- **Forecast per set:** `F_end(r)` = `F_c(dT)` now plus the integral over the remaining planned path
  shifted by dT, with `r` minutes of peak hold left. The hold temperature is the lower of `target_c`
  and the set zone's recent mean when dwelling, so a stalled or lagging zone is forecast at what it
  actually holds. The hold is assumed to run to its nominal end (credit is suppressed, sec 4.6).
  Arrival waits and too-hot restarts only add heat work the forecast does not count; the preview says
  "Hold timer is waiting for zones" when one is active. Cooling tail after DONE not counted, as in
  Orton's chart.
- **Decision rule (one set or several; owner 2026-12-13):** the new remaining hold is the shortest
  that brings the driving sets' firing cones down, never longer than the point where any guard cone
  would go down:
  - `r_need` = max over **driving** sets of the smallest `r` with firing `F_end(r) >= 1`. Driving sets
    are the sets observed this firing, or only the pinned set when the user pinned one. A set never
    observed this firing does not drive: the schedule follows the user's eyes, not the prior.
  - `r_cap` = min over every heating zone of the `r` at which its guard cone's `F_end` reaches 1
    (owner 2026-12-13): a zone with a set **observed this firing** uses that set's own shifted
    prediction (its dT, its trim); a zone with an unobserved set uses dT = min(learned offset, 0);
    a zone without a set uses its bare TC. The learned offset never loosens a cap. (A trimmed zone
    capped by its bare TC would stop its own hold early: after a 60 C/hr ramp to 1222 C, guard
    cone 7 at the TC reaches Down in 21 min untrimmed, 13 min at +12 C, 8 min at +25 C.) Pinning
    never relaxes the caps.
  - with `r_now` the remaining hold as scheduled: a lengthening (`r_need > r_now`) goes to
    min(`r_need`, max(`r_cap`, `r_now`)); a shortening (`r_need < r_now`) goes to `r_need`. The cap
    limits added time only (owner Q8: "cap extensions"); it never cuts the scheduled hold by itself.
    New `dwell_min` = dwell elapsed (sec 4.1, 0 while ramping) + new remaining, rounded up (a
    shortening errs long).
  - So the set furthest behind drives a lengthening, the set furthest ahead caps it, and a shortening
    happens only when every driving set is ahead. With more than one set placed and none pinned, a
    shortening also needs every placed set observed this firing ("Observe zone 3's cones before
    shortening").
  - When `r_need > r_cap` the preview names both: "Zone 2 needs 25 more min, but zone 1's guard cone
    would go down after 12 min." Unpinned sets that will end short are named too.
- **Bounds** (pure code, repeated in the diff check, sec 4.5):
  - deadband: a change under 3 min is "no change";
  - per correction: at most 60 min either way (owner);
  - per firing: at most 120 min added in total (owner), measured against the origin profile so a
    restart cannot reuse it (sec 3.6); a later shortening does not refund it;
  - **shorten at most half of the remaining hold per correction**, so one misread cannot end the hold;
    a second observation can finish it (same idea as dwell credit's 50 % cap);
  - never below the dwell elapsed: the dwell then completes on the next tick and the schedule
    continues normally, cooling segments included;
  - at most `PROFILE_DWELL_MIN_MAX` (1440);
  - the guard cap above (owner: yes). Uneven kilns put the cost of a cold spot on the hot zones;
    over-fire cannot be undone, and Edit firing remains for a deliberate override;
  - when a bound binds, the preview says which one and adds "cones may still be under-fired" or
    "observe again before the hold ends".
- **Idempotence:** each computation forecasts against the working copy, which already holds earlier
  corrections, so repeating an observation seconds later lands in the deadband.
- **Phase:**
  - before the peak segment: allowed above the 100 C gate (the future peak dwell is editable);
  - peak ramp and peak dwell: allowed; raising or lowering `dwell_min` keeps the elapsed time, because
    pickup resets a dwell only when `target_c` changed (`profile_live_pickup_dwell_target_changed()`);
  - a 0 min peak hold has no dwell to observe in: the user observes during the final ramp (the
    setup step says so for such profiles);
  - after the peak: refused.

### 4.5 One mutation path: the existing live-edit apply core

`drivers/ui/ui_edit_firing_apply.c` already is the LVGL-free core the LCD "Edit firing" page uses:
`edit_firing_load()` (working copy or origin, generation read first) and `edit_firing_apply()`
(range check, `profiles_validate_candidate(HARD)`, `live_edit_check_window()` against the origin,
**fork only after every check passed** so a refusal never leaves a pending working copy behind,
generation compare-and-save). It is host-tested by `test_ui_edit_firing_apply.c`.

**Decision: the witness route uses that core; no new profile-writing code and no new extraction from
the HTTP handlers.** WP4 moves the file to a neutral place (`drivers/http/live_edit_apply.c/.h`,
functions renamed `live_edit_load()`/`live_edit_apply()`), with the LCD page and its test following
and no behaviour change. The move must update every path reference: `tools/check_lcd_admin_gates.ps1`,
`tools/check_persist_scratch_malloc_caps.ps1`, `tools/PcTools/src/kilnctrl/bench_test/cases_lcd.py`
(LCD-22) and `test/build_host_tests.ps1` (the `ui_edit_firing_apply` exe); a path-keyed check that
loses its file passes silently, so each is negtested after the move.

Witness apply: `live_edit_load()` -> set the peak `dwell_min` and/or `zone_trim_c[]`/`trim_seg` (sec
4.8) -> `witness_candidate_diff_ok(working, candidate, seg, elapsed_min)` (byte-equal except those
fields; dwell change within 60 min and not below elapsed; trim step within 10 C, total within 25 C,
`trim_seg` only the peak segment) -> `live_edit_apply()`. A record-only apply (no change) never calls the core, so it
never forks. The executor's pickup re-validation stays the final gate; a pickup refusal is shown from
the existing live status (`has_refusal` for that generation), as the LCD page does.

### 4.6 Dwell credit

Credit would count approach heat work twice (the witness maths already has it in F) and could cut
the corrected hold by up to half. **Once sets are placed, ramp-assist dwell credit is not spent on
the peak segment.** Suppressing only after a change is not enough: a record-only "no change" says
the scheduled hold is right, and credit would then still cut it.
- `s_exec.witness_seg` (index or 0xFF), set through an executor API under the lock at setup and on
  every confirmed apply (record-only included), cleared at run start.
- `total_spend_s` is forced to 0 for that segment; a credited end already in progress moves back to
  nominal. Suppression can only lengthen a hold, so it is harmless if the pickup is refused.

Stretch is unaffected.

### 4.7 Stall finish-short (owner 2026-12-13: corrections allowed)

The latch lasts for the remaining dwell, so a lengthening keeps guard 1 relaxed on the stalled zone
for at most the caps; a shortening ends it sooner. Its clear conditions (drop over 10 C, duty under
0.5, segment change) and guards 2 and 7 and all Pico guards are unchanged. The forecast uses the
stalled temperature, and the preview says "Kiln is holding at 1205 C, below the 1222 C target; the
time is computed at that temperature."

### 4.8 Per-zone peak trim (owner 2026-12-13: in v1)

When one set is behind and the others are on track, lengthening the hold over-fires the zones that
are already done. Raising only the cold zone's setpoint a few degrees (or lowering a hot one) evens
out heat work instead.

**Where it lives: in the profile, not the zone config.** `profile_t` gains, tail-appended,
`float zone_trim_c[MAX31856_CHANNEL_COUNT]` and `uint8_t trim_seg` (the segment the trims apply to,
0xFF = none); `PROFILE_VERSION` 4 -> 5, migration default all 0 and 0xFF, which reproduces today's
behaviour exactly. The trim is written into the forked working copy through the same live-edit core
(sec 4.5), so the running-firing zone-config refusal (409, owner 2026-09-25) is untouched. It is a
delta on the shared schedule, so it is shown and entered through `kcUnit` `'delta'`.

**Other writers must not drop or invent trims.** `profiles_parse_profile_fields()`
(`drivers/http/profiles_edit_http.c:40`) writes only the fields it knows, and the live-edit POST
candidate comes from an unzeroed `heap_caps_malloc` (`drivers/http/profiles_live_http.c:469`), so
new fields would hold garbage. The parser sets every field explicitly (candidate zeroed first) and
carries the trims from the stored copy unless the request says Clear trims. The v4 -> v5 step follows
`docs/CONFIG_MIGRATION_CHAIN.md` and passes `tools/check_config_migration_steps.ps1`.

**Stale saved trims.** An edit that moves the peak (another segment becomes the highest, or a
segment is inserted before it) leaves `trim_seg` on a non-peak segment, which HARD refuses, so the
profile could no longer be saved or started. A later zone change (ceiling lowered, zone made
monitor-only) can make stored trims fail at start the same way. Proposed handling in sec 11 Q1.

**Executor: per-zone setpoint.** Each zone's setpoint becomes the shared setpoint plus
`trim_applied_c`, a per-zone value in `zone_runtime_t` that moves towards the profile's trim only
while the executor is **dwelling** in `trim_seg`, and back to 0 after it, at the peak segment's ramp
rate (60 C/hr when that rate is 0), so no zone setpoint ever steps. Slewing during the peak ramp
would add the trim's rate to the ramp's and double the commanded climb (guard 1 false-trip risk).
The one entry point is the existing per-zone resolver `zone_commanded_setpoint_c()`
(`profile_executor_pid_tick.c:43`), which returns the trimmed value; the review counted 64 direct
reads of `s_exec.target_c` / `ex->target_c` (23 code lines in `drivers/control/` at `69921df08`,
the rest comments and tests), and WP6a audits each one as "shared on purpose" or "via the
resolver". It feeds, per zone:
- PID setpoint and feedforward. **The coupled solve does not take per-zone setpoints today:**
  `zone_coupling_solve_hold()` takes one scalar `setpoint_c` (`zone_coupling_solve.c:314`), and the
  feedforward neighbour term compares each neighbour with the caller's own setpoint
  (`profile_executor_feedforward.c:451-458`, `:527`). WP6a passes a per-zone setpoint array and
  compares each neighbour with its own setpoint, so the solve lowers the neighbours' duty for the
  heat a trimmed zone sheds into them.
- The too-hot dwell restart (`ramp_assist_zones_above_band()` today compares against the shared
  `target_c`; it must compare each zone with its own setpoint, or a trimmed zone could restart the
  hold forever).
- Firing-stats error and the zone card's setpoint ("1228 C (+6)").
- Setpoint-relative guards (guard 1 rise demand, finish-short reference) follow the zone's own
  setpoint. Absolute limits do not move: zone `max_temp_c`, guard 5 and every Pico ceiling and guard
  are unchanged.
- Unchanged on the shared value: the ramp-lock advance of the shared setpoint (each zone's band is
  measured against its own setpoint).
- The arrival gate and `target_reached` compare each zone with min(shared target, own setpoint): a
  positive trim never delays the hold timer, and a negative trim (up to 25 C, more than the arrival
  band) neither holds the timer forever nor reads as a stall that latches finish-short.
- The Pico link: each zone record already has a `setpoint_c` field, today filled with the shared
  target for every active zone (`drivers/safety/safety_link_frames.c:733`). WP6b fills it with the
  zone's own setpoint. See sec 8 for S2.

**Bounds** (pure code, the diff check, and `profiles_validate_candidate(HARD)` for any profile):
- per correction at most 10 C per zone; total `|zone_trim_c|` at most 25 C (owner);
- `target_c + zone_trim_c[z] <= max_temp_c(z) - 10 C`, so a trim never runs a zone into its own
  ceiling's overshoot trip; HARD refuses it like any target over the ceiling;
- with the cross-zone delta guard on, the commanded spread plus the measured spread stays 5 C inside
  `cross_zone_max_delta_c`;
- only zones in `zone_mask` that drive relays; a set beside a monitor-only TC gets hold changes only;
- no positive trim for a zone whose finish-short latch is set or whose recent mean duty is 0.85 or
  more: "Zone 2 is near full power and cannot go hotter. Longer hold only."; when the zone's model
  is identified, a positive trim is also limited to what keeps its predicted hold duty (trim over
  `ff_k_dc` added to today's duty) at 0.95 or less, because a 25 C trim needs real headroom;
- the ceiling-less-10 C rule binds often near the top of a kiln's range (a cone-10 peak 15 C under
  the ceiling leaves 5 C of positive trim); that is intended, and the preview names it.
- only on the peak segment, while it is running or still to come.

**Which option the preview offers.** The solver builds up to three plans and the preview lists every
plan that meets its bounds, marking one as recommended:
- **Hold** (sec 4.4 rule).
- **Trim**: the smallest per-zone trims that bring every driving set's firing cone down within the
  scheduled hold, plus, when the hold's guard cap binds on a hot zone, a negative trim on that zone
  that frees it.
- **Trim + hold**: trims at their bounds, then the hold for the rest.
Recommended: **Trim** when at least one other set or heating zone is forecast down on the current
schedule (the problem is spread, not time) and Trim meets every driving set; **Hold** when every
driving set is behind by a similar amount (spread under 5 C of dT) or no trim is allowed; **Trim +
hold** otherwise. Every plan obeys the guard cap. With trims up to 25 C the neighbours' rise is
large (gain 0.6 gives 15 C), so the cap's coupling term is the main limit on big trims. For neighbour
forecasts the cap assumes a trim
raises each coupled neighbour by the identified coupling gain times the trim, or by half the trim when
no coupling model is identified.

**Shortening.** When a trimmed zone's set is later ahead, the first correction reduces that trim
towards 0 before any shortening is offered. Shortening rules are otherwise unchanged (sec 4.4).

**Learning.** The learned offset is cones versus this zone's TC; a trim changes the TC temperature,
which the estimate already integrates, so learning is unaffected. Learned offsets never create a trim
by themselves.

**End of firing and storage.** The working copy carries the trims, so Save as / Overwrite keeps them
in the saved profile (owner) and the prompt line names them ("peak hold +15 min, zone 2 +6 C"). Every
profile codec moves to version 5 in the same change: firmware decode/encode and migration, profile
JSON parse/emit, profile export/import, backup (profiles section), and the PcTools profile tools
(`profiles.py`, `profile_edit_http_client.py`, `profile_live_http_client.py`). Old exports and backups
import with zero trims. The LCD shows nothing new; its Edit firing apply must keep the trims byte for
byte (`edit_firing_fields_in_range()` and the window check learn the two fields).

---

## 5. API and JSON

### 5.1 `GET /api/profile_exec` (OPEN): run-level `witness` object

Omitted until a firing has run since boot. Example:

```json
"witness": {
  "eligible": true, "reason": null,
  "zones_ok": [0, 1, 2], "control": null,
  "cone_set": ["5", "6", "7"],
  "peak_segment": 4, "net_min": 15, "added_min": 15, "headroom_min": 105, "seq": 2,
  "hot_start": false, "trims_c": [0.0, 6.0, 0.0],
  "sets": [
    {"zone": 1, "ok": true, "anchored": true, "offset_c": 12.5, "offset_src": "obs",
     "half_in_s": 0, "down_in_s": 840,
     "learned_c": 7.0, "learned_n": 5, "learned_undo": true,
     "cones": [ {"f": 1.912, "state": 3, "bend": 1000},
                {"f": 0.846, "state": 2, "bend": 230},
                {"f": 0.401, "state": 0, "bend": 0} ],
     "last_obs": {"uptime_s": 41230, "states": [3, 1, 0], "dt_c": 12.5}}
  ]
}
```

- Before any set is placed: `"sets": []`, `"eligible": false`, `"reason": "no_set"`. `zones_ok`
  lists the zones setup may offer. `control` is null (all sets) or the pinned zone.
- `offset_src` is `obs` (latest dT this firing) or `learned` (no observation yet).
- `trims_c` is the running profile's per-zone peak trim; each `zones[]` entry's setpoint reports the
  zone's own setpoint (shared plus `trim_applied_c`).
- `reason` (run level or per set) names any sec 4.2 refusal so the icon can say why it is read-only.
- `hot_start` true with a set's `anchored` false: that set's `cones` are omitted and the icon shows
  "?" (sec 3.6). `half_in_s`/`down_in_s`: forecast seconds until the firing cone reaches Half and
  Down on the current schedule (null when not reached); JS turns them into "Look again around HH:MM".
- Temperatures in C on the wire. Field caps go into `dashboard_json.c`'s buffer budget (WP7 measures).

### 5.2 `POST /api/profile/live/witness` (ADMIN, one route for the URI cap)

```
action=setup          zones=<n>[,<n>...]  control=all|<n>                        bumps seq
action=preview        obs=<zone>:<g>,<f>,<u>[;...]  seq=<n>
action=apply          obs=...  plan=hold|trim|trim_hold  seq=<n>  gen=<n>  expect_dwell_min=<n>
                      expect_trims=<t0>,<t1>,<t2>  learn_big=0|1
action=learn_undo     zone=<n>
action=reset_learned  zone=<n>|all
```

- **setup** stores the sets and the controlling choice in the witness record (RAM). Changing them
  later is allowed and bumps `seq`, so open previews go stale. There is no cone parameter (sec 3.4).
- **preview** has no side effects. Returns `{ok, change, direction, segment, target_c, dwell_old_min,
  dwell_new_min, end_shift_min, plans:[{plan, recommended, dwell_new_min, trims_c}],
  driving_zone, limited_by, capping_zone, hold_c, finish_short, anchoring,
  sets:[{zone, dt_c, weight, guard_f_end, firing_f_end, learn_from_c, learn_to_c, learn_big}],
  seq, gen, note_code}`. **No sentences and no unit text from the server:** every number is a field
  in C and every message a code, and JS builds the sentence in the selected unit. `learn_big` per
  set says the full update passes a soft limit (sec 7.1).
- **apply** recomputes and never trusts preview numbers; a recomputed `dwell_new_min` more than 1 min
  from `expect_dwell_min`, or a trim more than 0.5 C from `expect_trims`, is 409 "The estimate
  changed. Review again." Only the chosen `plan` is applied. `learn_big=1` (sent only after
  the second confirm) lets the learned offsets pass the soft limits; otherwise they are held to them.
  It records the observations and re-evaluates each observed zone's one learning step of this firing
  (sec 7.1), change or not; an anchoring apply (sec 3.6) records and anchors only.
- **learn_undo** restores a zone's learned offset to its value before the last update (one level).
  **reset_learned** clears it. Both take effect at once for sets not yet observed this firing.
- Refusals are `{"ok":false,"error":"..."}` like the other live-edit routes, plus `error_code` and
  any numbers as fields; JS words the ones that carry a temperature.
- `route_tier_table.h` ADMIN row in the same change; `check_route_tier_coverage.ps1` and
  `check_uri_handler_cap.ps1` pass.
- Concurrency: a second admin, the `/live_profile` page or the LCD Edit firing page saving in between
  moves the generation; the next save on the other side gets the existing stale refusal.

---

## 6. Web UI (`main_page.html` only)

- **Placement.** `#chartMeta` (today axis note + legend) becomes a flex row with
  `<button id="witnessConeIcon" type="button" hidden aria-label="...">` on the right, visible while
  `witness` is present. One button holds every set, so it is one tap target, at least 44 px high.
- **Icon.** Per set a compact 3-cone group (about 40x44 px) with its zone label ("Z2") beneath; up to
  3 groups side by side. The controlling set, when pinned, is outlined. Each cone's upper part rotates
  with `bend`/`state` (sec 3.2 angles: 8 upright, 45 entering Half, 120 = 4 o'clock entering Down,
  tip level with the top of the base). Hot start and not anchored: neutral group with "?". Cone
  numbers appear once in the dialog via `hwConeLabel()`, not under each group. No set placed: one
  neutral group and "?". Last observation: a dot per cone, filled when it matched the prediction.
  `aria-label` e.g. "Estimated cones 5, 6, 7. Zone 2: down, half, upright. Zone 3: down, starting,
  upright". Below 400 px width the button moves to its own line under the legend. Theme variables
  only.
- **Dialog.** The existing popup pattern (`#feasPopupOverlay` / `.pid-popup` with `kcModalStack`).
  Setup step (zone tick boxes with none preselected, the fixed cone numbers, per zone the learned
  offset with Undo and Reset links that open `kcConfirm`, the "Hold time follows" choice);
  observation step (one tab per set; per cone a row of 4 buttons, each a cone drawing plus Upright /
  Starting / Half / Down, drawn to Orton's definition: Half bent past 45 degrees with the tip above
  the base, Down with the tip at or below the top of the base; fits 360 px); Preview, Apply, Cancel.
  Apply is enabled only by a fresh preview, and a change of `seq` or live generation in the polled
  status clears it ("The estimate changed. Review again."); it opens `kcConfirm()` with the
  JS-built preview sentence, then the soft-limit confirm when
  `learn_big` (sec 2 step 5). When the preview has more than one plan they are radio choices with the
  recommended one preselected and labelled; the confirm repeats only the chosen plan. Ramp-time
  observations show "counts half for learning (taken while heating)". A refusal is shown verbatim and
  clears the preview.
- **Trims elsewhere.** Zone cards show a trimmed setpoint as "1228 C (+6)". The live-edit page and
  the profile view show a profile's trims read-only with a "Clear trims" action (owner); they are
  created only by the witness dialog.
- Rules that apply: no native dialogs (`check_no_native_dialogs_in_ui.ps1`), every server string
  through `window.kcEscapeHtml` (`check_html_escape_helpers.ps1`), no bench text
  (`check_no_bench_text_in_ui.ps1`).
- **Units (owner rule: selected unit everywhere).** Every sentence with a temperature is built in JS
  from structured fields (sec 5.2), including the end-of-firing prompt line and refusals:
  temperatures via `kcUnit.fmt(v, d, 'abs')`, `dt_c` and trims via `'delta'` ("+6" C is "+11" F).
  No temperature inputs.
- **Auth.** Setup and record controls render only for `window.kcSessionRole === 'admin'`; the server's
  ADMIN tier is the real gate.
- **LCD: no change** (owner rule).

---

## 7. Persistence and logging

- **Witness record** (in `s_exec`, PSRAM): frozen cone set, controlling choice, hot-start flag,
  lengthening headroom, per set (zone, anchored flag and `t_x`, offset in use and its source, last 8
  observations: uptime, states, dT, phase), per zone the learned offset at run start, `witness_seg`,
  `net_min`, `added_min`, `seq`, last 8 applies (old and new dwell). Reset at run start, readable
  after the run until the next start. An ESP
  reboot ends a firing (`run_state.h`: no auto-resume across an ESP reboot), so RAM is enough.
- **Profile change:** the live-edit working copy and its `live_edit_v1` record, as every live edit.
- **Event log:** `EVENT_CODE_FIRING_WITNESS = 7` (next free firing code), one per observed set per
  apply, `zone` = set zone, `arg = (new_min << 16) | old_min`, note e.g. `c6 3/1/0 dT+12`,
  record-only included; an anchoring apply notes `c6 3/1/0 anchor tx34`. `EVENT_CODE_FIRING_WITNESS_LEARN = 8` per learned-offset change (update, undo,
  reset): `arg` = new offset in 0.1 C, note e.g. `z2 +3.0 n5`, `z2 +9.0 big` or `z2 undo`.
  `EVENT_CODE_FIRING_WITNESS_TRIM = 9` per zone trim change: `arg` = new trim in 0.1 C, note e.g.
  `seg4 +6.0`. `tools/PcTools/src/kilnctrl/event_log_decoder.py` learns all three.
- **Firing trace and firing-history blob: unchanged.** The event log is the per-firing audit trail.

### 7.1 Learned offset (owner 2026-12-13: learn in v1)

- **What:** per zone `z` (owner: per zone), an offset `L_z` in C (positive: cones behind the TC
  estimate), a count `n_z` of observations that taught it, and the previous value for one-level undo.
- **Use:** a set never observed this firing predicts `F_c(L_z)`; the panel says "includes learned
  offset +6 C (5 observations)". After an observation the set uses its own dT (sec 4.3). Predictions
  only: **the schedule is never changed without an observation and a confirm.**
- **Update as the firing goes (owner), one step per firing (review):** the firing in progress uses
  each observation at once (the set's offset in use, sec 4.3). The stored `L_z` takes **at most one
  step per zone per firing**, always computed from `L_z0` (its value at run start) and the latest
  confirmed observation's total dT `D`: `L_z = L_z0 + clamp(D - L_z0)`. Re-evaluated and persisted
  on every confirmed apply (record-only included) above the 100 C gate, so it is current if the ESP
  stops, but repeated identical applies (two browsers, 3 C each) cannot walk it. Clamp = the **soft
  limits**: at most 3 C (1.5 C when the latest observation was taken while ramping, lag-biased, sec
  4.3) and `|L_z| <= 25 C`. Passing a soft limit needs the extra confirm naming the size
  (`learn_big=1`); the **hard limit** `|L_z| <= 50 C` is never passed. A half-open interval only
  moves `L_z` when `L_z0` lies outside it, and then to the bound. `n_z += 1` once per firing.
  Anchoring observations (sec 3.6) teach nothing.
- **Misread protection inside that frame:** the contradiction and out-of-order refusals and the 50 C
  plausibility refusal (sec 4.2) learn nothing; the 3 C soft step means a misread moves the offset
  little unless the user confirms a big step; the preview shows each set's step, weight and
  "far from 5 earlier observations" when `|D - L_z| > 15 C` and `n_z >= 2`, where the big-step confirm
  defaults to No; one-level Undo recovers a misread noticed later.
- **Invalidation:** a change to a zone's thermocouple mask, TC type, calibration offset or sheath
  lag-compensation tau (`tc_lag_comp.c`) clears that zone's `L_z` (the offset partly learned the old
  correction; keeping it would double-correct).
- **Persistence:** one small versioned file in the `cfg` partition, cfg only like the live-edit record
  (no NVS copy), written on each change (a few per firing) by the httpd handler through the flash
  worker, never under `s_exec.lock`, validated on read (bad file = no offsets, logged). A failed write
  keeps the RAM value for this firing and says "Learned offset not saved" in the apply answer. Added
  to the kiln-scope factory reset list (`kiln_scope_cfg_files.c`).
- **Backup:** top-level `witness_offsets` in `backup_export.c`/`backup_import.c` (per zone `l`, `n`);
  import range-checks against the 50 C hard limit and refuses out-of-range values.
- **Undo and reset:** ADMIN `learn_undo` and `reset_learned` (sec 5.2), from the setup step.

---

## 8. Safety

- **Changes only the peak `dwell_min` and per-zone peak trims.** Every other byte is checked equal,
  then the same HARD validator and window check as live edit (which now also checks
  `target_c + trim` against each zone's ceiling less 10 C), then executor pickup re-validation. No
  `target_c`, rate or ceiling changes; max temp enforcement stays server-side. Trims ramp in and out,
  never step, and are bounded at 10 C per correction and 25 C in total.
- **Pico code and parameters untouched; its S2 input changes.** S2 trips when the hottest working TC
  stays above max(zone setpoints) + 75 C (`firmware/SaftyFW/src/safety_guards.c:21,233`; the Pico
  takes the max over the link's per-zone `setpoint_c`). Today every active zone sends the shared
  target (`safety_link_frames.c:733`), so a +25 C trimmed zone would keep only 50 C of S2 margin.
  WP6b sends each zone's own setpoint: same field, same frame layout, same meaning ("this zone's
  setpoint"), so **no kilnlink protocol bump and no Pico release**; the running Pico works unchanged.
  Tests: ESP frame host test (each zone's own setpoint in its record) and a Pico host test of S2 with
  unequal zone setpoints (max taken, a +25 C trim moves the threshold by 25 C, never by more).
  `abs_max`, S1 and every other guard unchanged. The only relaxation that can last longer is the
  existing finish-short latch, by at most the caps.
- **Over-fire** is bounded by the 60/120 min caps, the trim bounds, and the guard cap (no set's and
  no heating zone's guard cone forecast down, coupled neighbours' rise from a trim included).
- **Under-fire** from a shortening is bounded by the colder-end inference, the half-of-remaining cap,
  the elapsed floor and the all-sets-ahead rule; later segments, including controlled cooling, always
  run.
- **Learned offset** moves predictions only, one step per firing of 3 C and 25 C in total unless the
  user confirms more, never past 50 C, never loosens a guard cap, and never changes a schedule by
  itself.
- **Hot start:** no correction until the cones have been seen (sec 3.6); caps measured from the
  origin profile.
- **Mode gate, update gate, fuzzy strength 0:** unaffected; this uses the sanctioned mutation path.
- **Auth:** ADMIN, like every live-edit route.

---

## 9. Simulation and test plan

### 9.1 Model: `test_witness_cone.c` (new host exe) plus `test_heatwork_estimator.c` additions

- `S_c` against exact re-integration: ramps at 15/60/150 C/hr to the chart point of cones 010, 04, 6,
  10, then holds of 0/15/30/60 min, dT from -20 to +50 C. Log error of `F_c(dT)` at most 0.05 for
  \|dT\| <= 30 C; record the error at 50 C.
- State table against the chart: at every `HEATWORK_CHART_POINTS` moment for firing cones 018 to 13,
  guide is Down and guard is not Down (the guards that read Half listed). Thresholds 0.50/0.70.
  Monotone display clamp on a cone-3/4 long hold.
- Cone set: forecast-closest pins (0 min hold equals the chart-closest cone at the peak rate; a long
  hold picks the hotter cone; \|ln F\| tie; out of range; frozen at setup, unmoved by a witness
  change). For the owner's information only, WP1 also writes a table of builtins whose rated name
  differs from the computed cone (not a test).
- Closed-form hold forecast equals 1 s re-integration within 0.5 % at constant temperature.
- Hot start (sec 3.6): each trigger (`warm_started`, working-copy start, first sample above 400 C)
  sets it; 400 C pin (missed history under 0.02 F for cone 018 at 15 C/hr); unanchored sets give no
  correction and no learning; `t_x` hand pins; all-Upright stays unknown; unanchored zones' caps
  take the largest `t_x`; headroom = 120 - max(0, working - origin dwell).
- Learning rule: hand pins for the full-gap step, the 3 C soft step (1.5 C when the latest
  observation was ramp-time), the 25 C soft total, `learn_big` passing both, the 50 C hard limit
  never passed even with `learn_big`, half-open bound rule against `L_z0`, "far from" flag only from
  `n >= 2`, **ten identical applies move `L_z` exactly one step**, undo restores the previous value,
  refusals and anchoring learn nothing, calibration or lag-tau change clears the zone.
- Multi-set rule: `r_need` is the max over driving sets; `r_cap` the min over heating zones with
  observed sets shifted by their dT, unobserved sets at min(learned, 0), no set at the bare TC (a
  positive learned offset never loosens it; a trimmed observed zone is not capped by its bare TC);
  the cap never cuts the scheduled hold; shortening refused while any placed set is unobserved or any
  driving set is behind; pinning changes `r_need` only; an unobserved set never drives; a faulted set
  neither drives nor caps. Dwell elapsed is 0 while ramping and follows arrival-gate and too-hot
  rewinds.
- Trim solve: plan offering and recommendation rule (spread versus uniform deficit), smallest trims
  meeting the driving sets, the 10/25 C bounds, the model-duty limit, ceiling less 10 C, cross-zone delta margin, duty and
  finish-short exclusions, monitor-only sets get no trim, negative cap-relief trim, coupled-neighbour
  rise in the guard cap (identified gain and the half-trim fallback), trim reduced before shortening.
- Hold rate: model minutes to bring the guard from its chart-point F to 1, cones 010 to 10, written
  into the header next to Orton's 1-2 h rule (record, not a pass/fail).
- Inference: **independently hand-computed pins** from E/lnA/R, not by calling the code under test
  (the dwell-credit DEFECT 1 lesson). Out-of-order and \|dT\| > 50 refused; intervals 3 C apart meet
  (1.5 C widening), 3.5 C apart refused. Direction first: offset in use inside the interval gives no
  change; then midpoint for lengthening, colder end for shortening, finite end for half-open.
- Lengthening pin: start of a 10 min cone-6 hold at 1222 C, estimate Down, firing observed Starting,
  hold +5 min within 1 min under the old 0.8 threshold (dT about 12.3 C, k(1209.9 C) about 1.53 per
  hour); WP1 re-derives the hand value for 0.70 and the widening. 0 min hold variant likewise.
- Shortening pins: firing and guide observed Down, guard Upright, estimate Half, 30 min hold: the cut
  equals the hand value, is at most half of the remaining hold and leaves `dwell_min` >= dwell
  elapsed.
- Bounds: deadband, 60 min per correction both ways, 120 min added per firing, half-of-remaining,
  elapsed floor, `PROFILE_DWELL_MIN_MAX`, guard cap on a two-zone case; `limited_by` names the bound.
  Immediate repeat is a no-op. Pre-peak observation targets the future peak; the 100 C gate; past
  peak and FAULTED refused; finish-short hold temperature gives a longer extension than at target.
- `witness_candidate_diff_ok`: each other segment field, segment count, zone mask, name and on/off
  rules changed one at a time is rejected; a change over 60 min or below elapsed is rejected.

### 9.2 Live-edit core and route

- After the WP4 move, `test_ui_edit_firing_apply.c` (renamed with the file) passes unchanged and
  `test_profiles_live_http.c` is untouched.
- Witness apply goes through `profiles_validate_candidate(HARD)` (negtest skips it: must fail).
- A refused witness apply leaves no pending working copy; a record-only apply never forks but logs the
  event and updates the offset; window refusal; stale generation; stale `expect_dwell_min` 409; setup
  bumps `seq` and stales a preview; no-set 409; `learn_big=0` holds the step to 3 C; undo and reset;
  hot start: the first apply anchors and changes nothing; responses carry no unit text.
- Profile parsers: an edit-page or live-edit POST without trim fields keeps the stored trims (the
  malloc'd candidate is never read uninitialised: poison-fill it in the test), Clear trims zeroes
  them, every v5 field is written explicitly.
- Pickup: raising and lowering `dwell_min` while dwelling keeps `segment_elapsed_s` and `dwelling`;
  lowering it to the elapsed time completes the dwell on the next tick and enters the next segment
  (pure `profile_executor_live_pickup` tests).
- Profile v5: migration from v4 gives zero trims and 0xFF; HARD refuses `target + trim` above the
  ceiling less 10 C, `|trim|` over 25 C, a trim on a monitor-only zone or on a non-peak segment; the
  window check refuses trims on a finished peak; codec round trips (NVS, cfg file, JSON, export,
  backup, PcTools) and v4 import; the LCD Edit firing apply keeps trims byte for byte.
- Executor per-zone setpoint (real executor, not a sim stub): `zone_commanded_setpoint_c()` returns
  the trimmed value; the trim does not move during the peak ramp and ramps in and out at the peak rate
  once dwelling (setpoint change per tick never above the rate); the coupled solve and the
  feedforward neighbour term use each neighbour's own setpoint; the too-hot restart compares each
  zone with its own setpoint; arrival and `target_reached` use min(shared target, own setpoint);
  firing-stats error uses the zone's own setpoint; zero trims are bit-identical to today. The
  executor-level claims formerly in sim W5/T4/T5/T9 live here: a corrected stalled hold computes at
  the stalled temperature with no guard-1 trip and the latch clearing on segment change; a full-power
  zone gets no positive trim; the cross-zone margin binds before the guard; a -20 C trim starts the
  hold timer on time without a finish-short latch or guard-1 trip.
- Link: each zone record carries its own setpoint (`safety_link_frames.c`); Pico host test: S2 with
  unequal zone setpoints and a +25 C trim.
- Credit suppression: after setup alone and after a record-only apply, `total_spend_s` is 0 and the
  dwell ends at nominal (`test_profile_executor_prestart.c`, next to the dwell-credit pins).

### 9.3 Sim firings: `sim_witness.c`, built and run like the other `sim_*.c` executables

**Dependency: the S1 plant** (`sim_kiln` S1: exchange coupling, lid loss, weak element, big-kiln
presets; worktree `C:\wt\wps1_6d7g8h`, not yet on dev) must land first. Truth is a second heat-work
state on two plant nodes that **bracket** the cones: the bulk load node (slow) and an added faster
"cone" node (small mass, near the surface); every pass criterion must hold on both. The TC sees the
sensor tip.

**Model error is tested too:** the truth's kinetics are perturbed against the firmware's (hold rate
/2 and /3, matching sec 3.1's concern; E +-20 %), each perturbation a W7/T8 axis.

**Executor scope:** the sims stub the executor (`sim_factorial_driver.c:227` fakes
`profile_executor_get_status()`), so they cannot prove anything about guard 1, finish-short or the
arrival gate; those claims are host tests on the real executor (sec 9.2). `sim_witness.c` either
links the real executor or limits itself to schedule, heat-work and plant claims. T cases re-run
after WP6b.

Pass criterion everywhere unless stated: **true firing cone F >= 0.95, and true guard cone F at most
its F at the firing cone's chart point (same rate) plus a margin** fixed in WP3 before the first run
(0.10 proposed), not merely F < 1; no cell over max temp. **Every failing W7/T8 cell must fail on the
under-fire side** (firing F short), never by over-firing the guard.

| Scenario | Setup | Pass |
|---|---|---|
| W1 matched | load_mass_mult 1, cone 6, 60 C/hr finish, 10 min hold | observation matches, no change, criterion met |
| W2 cold centre | load_mass_mult 2x and 4x; observations at the start of the hold and in the last 30 min of the ramp | criterion met after the corrections |
| W3 repeated | as W2, observed again at 50 % and 90 % of the corrected hold | caps hold, criterion met |
| W4 multi-zone, one set | `sim_kiln` 3-zone coupled plant, middle zone 20 C cold, set at the middle | guard cap binds for the hot zones; hot zones meet the guard part |
| W4b multi-set | as W4 with a set at each zone, all observed | the middle set drives, a hot set caps; every set meets the guard part; where feasible every firing F >= 0.95, else the preview named the conflict |
| W4c multi-set shorten | all zones 10 C hot (TC reads low); one set left unobserved, then observed | no shortening until every set is observed and ahead; criterion met at every set |
| W4d pinned | as W4b, top set pinned | hold follows the top set; caps from all sets still hold; the middle set is reported as ending short |
| W5 aged kiln | element power cut so the zone stalls 15 C short | correction computed at the stalled temperature, caps bind, criterion met (guard 1 and latch: 9.2) |
| W6 wrong cones | cone set 2 cones off | refused by the 50 C rule |
| W7 factorial | load mass {1, 2, 3, 4}x, finish rate {30, 60, 150} C/hr, hold {0, 10, 30} min, observation in ramp and in hold | at least 90 % of cells meet the criterion; distribution in the sim log |
| W8 cones ahead | TC reads 15 C low (calibration error), 30 min hold | hold shortened in at most two corrections, criterion met, cooling segment still runs |
| W9 misread | observer reports the firing cone Down while true state is Half | one correction cuts at most half the remaining hold; a following true observation restores the criterion |
| W10 threshold error | observer uses Starting/Half thresholds shifted by 0.15 F | at least 80 % of W7 cells still meet the criterion; the guard part holds in every cell |
| W14 hot start | restart at 900 C and at 1150 C in the peak ramp, cones carrying earlier heat work; then observed | no correction before the first observation; after anchoring, criterion met; caps measured from the origin dwell |
| W15 model error | W7 grid with truth hold rate /2 and /3 and E +-20 % | at least 80 % of cells meet the criterion; every failure under-fire |
| T1 trim, spread | 3-zone coupled `sim_kiln`, middle zone 25 C cold, a set at each zone (needs two corrections and the 25 C total) | Trim recommended; criterion at every set; total firing time below the Hold plan's; neighbours' measured rise within the forecast |
| T2 strong coupling | as T1 with coupling gain 0.6 (a 25 C trim lifts neighbours about 15 C), and once with no identified model (half-trim fallback) | guard cap with coupling keeps every neighbour within the guard part; the forecast neighbour rise is within 3 C of the sim's |
| T3 near ceiling | peak target 8 C below the middle zone's ceiling | no positive trim offered; Hold only |
| T4 full power | middle zone element weakened to mean duty 0.95 at the peak | Hold offered, criterion met (no-trim rule: 9.2) |
| T5 cross-zone guard | `cross_zone_max_delta_c` 30 C with the middle 25 C cold | the 5 C margin binds before the 25 C total (guard behaviour: 9.2) |
| T6 trim then ahead | as T1, middle set observed ahead after the trim | trim reduced before any shortening; no setpoint step leaving the peak segment |
| T7 cap relief | top zone 10 C hot caps the Hold for a cold middle | negative top trim lets the hold proceed; top true firing F >= 0.95 |
| T8 factorial | W7 grid with the middle zone {0, 10, 20, 30} C cold and coupling gain {0.2, 0.6}, recommended plan always taken | at least 90 % of cells meet the criterion at every set |
| T9 negative trim | top zone 20 C hot, -20 C trim chosen | top true firing F >= 0.95, guard part holds (timer, latch, guard 1: 9.2) |
| W11 learning | 10 consecutive firings, load_mass_mult 3x, 2 observations each (ramp and hold), big steps declined | `L` moves towards the true offset without overshooting it, corrections per firing fall, criterion met in every firing |
| W11b big step | as W11, first observation's big step accepted | `L` reaches the observed offset at once, stays within 50 C, criterion met |
| W12 learning misread | as W11 with one observation misread by two states, big step declined | `L` moves at most 3 C; undo restores it; without undo it recovers within 3 firings |
| W13 noisy observer | as W11, each reported state off by one band with probability 0.2 | `L` ends within 5 C of the noise-free run; criterion met in at least 90 % of firings |

The sim drives `witness_cone.c` with the snapshots the executor would hand it and applies results to
its own schedule copy through `witness_candidate_diff_ok`. HTTP is covered by 9.2.

### 9.4 JS: `test_main_witness.js` (node, picked up by `check_page_js_tests.ps1`)

Real functions extracted from `main_page.html` (the `test_main_heatwork.js` pattern): icon hidden when
`witness` absent; "?" state when `sets` is empty; one labelled group per set, pinned set outlined;
angles monotone in `bend`; ½ labels; aria text; observation dots; setup has no preselected zone and
no cone choice; learned-offset line with Undo and Reset confirms; the soft-limit second confirm
appears only for `learn_big` and declining sends `learn_big=0`; Apply disabled until a fresh preview,
and a `seq` or generation change in the polled status clears a shown preview; every sentence built
in JS through `kcUnit` (F fake converts values, `dt_c` and a "+6" trim as deltas, to "+11"); the
end-of-firing prompt line in F; "Look again around HH:MM" from `half_in_s`/`down_in_s` (and the
"in about N min" fallback); hot-start "?" for an unanchored set; an `<img onerror>` refusal shown
escaped; non-admin gets the read-only panel with no setup or Apply; request bodies match 5.2.
`test_live_profile_page.js`: trims shown read-only in the selected unit and Clear trims sends the
clear field.

### 9.5 Other

- `test_dashboard_json.c`: `witness` present, no set, one and three sets, ineligible set, buffer
  worst case (three sets with 8 observations each).
- `test_event_log.c`: codes 7, 8 and 9 round trip; PcTools pytest for the decoder names.
- Learned-offset store: file round trip, bad file ignored, write failure keeps RAM and reports it,
  one write per change, never under `s_exec.lock`, factory-reset kiln
  scope deletes it (`test_zone_normals_cfg_fs.c` list check), backup export/import round trip and
  out-of-range import refused.
- Must stay green: route tier coverage, URI cap, no native dialogs, HTML escape, no bench text, page
  JS tests, stack budgets.

### 9.6 Negtests (all through `tools/negtest.ps1`)

| Target | Mutation | Must fail |
|---|---|---|
| inference | flip the sign of dT | 9.1 hand pins |
| shorten inference | use the midpoint instead of the colder end | 9.1 shortening pin |
| per-correction cap | remove the 60 min cap | 9.1, W3 |
| half-of-remaining cap | remove it | 9.1, W9 |
| elapsed floor | allow new < elapsed | 9.1, 9.2 |
| guard cap | skip it | 9.1 two-zone case, W4 |
| diff check | let `target_c` through | 9.1 diff case |
| HARD validation | skip it in the witness path | 9.2 |
| staleness | ignore `expect_dwell_min` | 9.2 |
| record-only | call the core when there is no change | 9.2 no-fork case |
| zone gate | default to zone 0 when none chosen | 9.2, 9.4 |
| multi-set drive | use the first set instead of the max | 9.1 multi-set pins, W4b |
| multi-set shorten | allow shortening with an unobserved set | 9.1 multi-set pins, W4c |
| cap cuts hold | let `r_cap` shorten the scheduled hold | 9.1 multi-set pins |
| credit suppression | drop the `witness_seg` test | 9.2 prestart pin |
| state table | swap 0.5 and 0.7 | 9.1 chart case |
| trim ceiling | drop the ceiling-less-10 C check from HARD | 9.2 profile v5, T3 |
| trim bounds | remove the 25 C total | 9.1 trim pins, T1 |
| trim step | allow 15 C in one correction | 9.1 trim pins |
| trim duty model | skip the model-duty limit | 9.1 trim pins, T4 |
| arrival with negative trim | compare with the shared target | 9.2 executor pins, T9 |
| trim ramp | apply the trim as a step | 9.2 executor pins, T6 |
| own-setpoint too-hot | compare with the shared target | 9.2 executor pins |
| trim coupling | drop the neighbour rise from the guard cap | 9.1 trim pins, T2 |
| trim on full power | allow a positive trim at duty >= 0.85 | 9.1 trim pins, T4 |
| LCD keeps trims | zero trims in the LCD apply | 9.2 profile v5 |
| v5 migration | default a non-zero trim | 9.2 profile v5 |
| learning soft step | ignore `learn_big=0` (full step always) | 9.1 learning pins, 9.2, W12 |
| learning hard limit | allow \|L\| > 50 with `learn_big` | 9.1 learning pins |
| calibration clear | keep `L` across a calibration change | 9.1 learning pins |
| backup | omit `witness_offsets` from export | 9.5 round trip |
| closest cone | pick by chart temperature at the peak rate instead of the end-of-schedule forecast | 9.1 cone-set long-hold pin |
| 100 C gate | drop it | 9.1 bounds, 9.2 |
| past peak | allow a correction after the peak hold | 9.1 bounds |
| hot-start gate | allow a correction before anchoring | 9.1 hot-start pins, W14 |
| learning walk | step from the current `L_z` instead of `L_z0` | 9.1 ten-applies pin |
| ramp-time step | use 3 C for a ramp-time observation | 9.1 learning pins |
| guard cap source | cap an observed trimmed zone with its bare TC, or let a positive learned offset loosen a cap | 9.1 multi-set pins |
| dwell elapsed | use `segment_elapsed_s` while ramping | 9.1 multi-set pins |
| direction first | skip the "offset inside the interval" no-change rule | 9.1 inference pins |
| parser trims | stop carrying stored trims in `profiles_parse_profile_fields()` | 9.2 parser pins |
| credit after record-only | set `witness_seg` only on a change | 9.2 credit pin |
| trim during ramp | slew the trim before dwelling | 9.2 executor pins |
| neighbour setpoint | compare neighbours with the caller's setpoint in the FF term | 9.2 executor pins |
| link setpoint | send the shared target for every zone | 9.2 link test |
| WP4 path refs | point each moved-file check back at the old path | that check (no silent pass) |
| JS escape | bypass `kcEscapeHtml` | 9.4 |

---

## 10. Work packages

One Sonnet implementer each, landed on dev in order unless noted. Order: WP1 -> WP2a, WP2b, WP2d
(parallel) -> WP2c -> WP3 (after the S1 plant lands) -> WP5a (WP4 any time) -> WP5b and WP6a
(parallel) -> WP6b -> WP7 -> WP8 -> WP9 -> WP10 -> WP11.

| WP | Content | Depends | Acceptance |
|---|---|---|---|
| **WP1 Estimator, states, cone set, forecast, inference** | `S_c` in `heatwork_accumulate()`; `witness_cone.c/.h` state table (0.50/0.70), `bend`, monotone clamp, forecast-closest cone set, closed-form hold forecast, direction-first inference with 1.5 C widening; 400 C hot-start pin; `build_host_tests.ps1` entry | none | 9.1 estimator, state, cone-set, closed-form, hold-rate record and inference items; negtests inference sign, shorten inference, direction first, state table, closest cone |
| **WP2a Hold solve** | per-set forecast, multi-set rule, guard cap sources (sec 4.4), dwell elapsed, all bounds incl. headroom from the origin dwell, `witness_candidate_diff_ok` for `dwell_min` | WP1 | 9.1 correction and multi-set items; negtests caps, floor, guard cap and its source, dwell elapsed, 100 C gate, past peak, diff check, multi-set |
| **WP2b Learning rule** | one step per zone per firing from `L_z0`: soft and hard limits, 1.5 C ramp step, `learn_big`, half-open rule, undo | WP1 (parallel) | 9.1 learning pins; learning negtests incl. walk and ramp step |
| **WP2d Hot start** | trigger inputs, unknown state, `t_x` anchoring, unanchored-zone caps | WP1 (parallel) | 9.1 hot-start pins; hot-start negtest |
| **WP2c Trim solve** | plan builder (Hold / Trim / Trim + hold), recommendation rule, trim bounds, coupled guard cap; diff check extended to trims | WP2a | 9.1 trim pins; trim bounds, coupling and full-power negtests |
| **WP3 Sim** | `sim_witness.c` W1 to W15 and T1 to T9 on the S1 plant: cone node plus load node, perturbed truth kinetics, guard criterion with margin; no executor claims (sec 9.3) | S1 plant on dev, WP2a-d | 9.3 passes, every failure under-fire; distribution in the sim log; a miss stops the work and is reported before WP5a (dT decay, thresholds, learning steps or trim rule revisited) |
| **WP4 Core move** | `ui_edit_firing_apply.c` -> `drivers/http/live_edit_apply.c` with renames; LCD page, test and the four path references (sec 4.5) follow | none (parallel) | moved test passes unchanged; path-ref negtests; target build green |
| **WP5a Profile v5 core** | struct, `PROFILE_VERSION` 5, migration per `docs/CONFIG_MIGRATION_CHAIN.md`, NVS and cfg codecs, HARD and window checks, parsers write every field and carry trims, LCD apply keeps trims, stale-trim handling (Q1) | WP3 green | 9.2 profile v5 and parser items; `check_config_migration_steps.ps1`; ceiling, migration, parser and LCD negtests |
| **WP5b Profile v5 outward** | JSON parse/emit, export/import, backup profiles section, PcTools profile tools, Clear trims field | WP5a | codec round trips; v4 exports and backups import |
| **WP6a Per-zone setpoint: control** | `trim_applied_c` (slews only while dwelling), `zone_commanded_setpoint_c()` returns it, PID and feedforward, coupled solve with a per-zone setpoint array and own-setpoint neighbour term; the `target_c` audit list committed in the WP | WP5a (parallel with WP5b) | 9.2 executor control items; zero trims bit-identical; trim-ramp, trim-during-ramp and neighbour-setpoint negtests; size and stack budgets |
| **WP6b Per-zone setpoint: consumers** | arrival and `target_reached`, too-hot restart, finish-short, guard 1, link own setpoint (no protocol bump; Pico S2 host test), firing stats, status and zone card, adaptive tune; executor-level claims of sec 9.2; T cases re-run | WP6a | 9.2 executor and link items; too-hot, arrival and link negtests; T1-T9 green again |
| **WP7 Executor witness record, JSON, events** | witness record (frozen cones, hot start and anchors, headroom, `L_z0`), `witness_seg` at setup and every apply, status fill, `witness` JSON incl. `trims_c`, `half_in_s`/`down_in_s`, event codes 7, 8, 9 + decoder | WP2a-d, WP3, WP6b | 9.2 credit pin and pickup tests, 9.5; credit-after-record-only negtest; no internal-RAM growth |
| **WP8 Learned-offset store** | cfg file, write per change via flash worker, undo slot, calibration and lag-tau clear, factory-reset list, backup export/import | WP2b, WP7 | 9.5 store and backup items; backup and calibration-clear negtests |
| **WP9 HTTP route** | `POST /api/profile/live/witness` setup/preview/apply (plans, anchoring)/learn_undo/reset_learned on the WP4 core, structured fields only; route tier row | WP4, WP5b, WP8 | 9.2; URI cap and tier checks; staleness (dwell and trims), HARD, record-only, zone-gate, soft-step negtests |
| **WP10 Web UI** | multi-set icon and Orton cone drawings, setup and observation dialog, JS-built sentences, plan choice, soft-limit confirm, look-again time, hot-start "?", stale-preview clear, end-prompt line, trimmed setpoints on zone cards, read-only trims with Clear on the live-edit page and profile view; `test_main_witness.js`, `test_live_profile_page.js` | WP9 | 9.4 and the UI checks; headless web sweep at 360 and 480 px with 1 and 3 sets, no clipping under the graph |
| **WP11 (optional) Tooling** | PcTools MCP `profile_live_witness(setup\|preview\|apply\|learn_undo\|reset_learned)`; bench case WEB-WIT-01 (read-only icon) | WP9 | pytest; no hardware without the owner |

Bench verification, owner-approved: a real cone-6 or cone-10 firing with a witness set at the spy
hole, recording predictions, observations, corrections and the cones on unloading.

---

## 11. Owner decisions and open questions

Decided 2026-12-13:
1. Cones ahead shorten the hold, same preview and confirm, bounded as in sec 4.4.
2. 60 min per correction, 120 min added per firing.
3. Corrections allowed while finish-short is latched.
4. No default zone: the user places each set and picks its zone every firing; not remembered.
5. Learn in v1, updated as the firing goes; 3 C per update and 25 C total are soft limits that need
   an extra confirm naming the size; 50 C is the hard limit (sec 7.1). After the review: the firing
   uses each observation at once; the stored offset takes one step per firing (sec 7.1).
6. Self-supporting cones only.
7. Fixed set: one guide, the firing cone, one guard, builtin rated names ignored. Firing cone
   (second round, replaces "closest cone to the peak temperature"): the cone whose forecast F at the
   end of the planned schedule is closest to 1 (sec 3.4).
8. Lengthenings are capped so no set's and no heating zone's guard cone is forecast down. Second
   round: a zone with a set observed this firing is capped by that set's shifted prediction; zones
   without a set use their bare TC; the learned offset never loosens a cap (sec 4.4).
9. Learned offset per zone. Up to one set per zone; the hold follows all sets by the sec 4.4 rule,
   or one set the user pins. Unobserved sets cap but never drive; a pinned set may shorten without
   the others observed; a declined big learning step still applies the hold change, with the step
   held to the soft limit.
10. Per-zone peak trim in v1, carried in the forked profile (sec 4.8).
11. Saved profiles keep their trims, shown read-only with a "Clear trims" action.
12. Trim bounds: 10 C per correction, 25 C total per zone, setpoint at most the zone ceiling less
    10 C, no positive trim at 0.85 mean duty or more (sec 4.8).
13. Cone states follow Orton: Down = tip at or below the top of the base (4 o'clock or lower) =
    F 1; Half = bent past about 45 degrees, tip still above the base (sec 3.2).
14. Hot start: corrections disabled until the user's next cone observation, which re-anchors the
    estimate; caps measured from the origin profile (sec 3.6, coordinator design adopted with the
    one-parameter `t_x` anchor).

Open:

**Q1. Stale saved trims.** An edit that moves the peak leaves `trim_seg` on a non-peak segment;
a later zone change (ceiling lowered, zone made monitor-only) makes stored trims fail HARD. Either
would lock the profile out of saving or starting.
- (a) **Recommended:** an edit that moves the peak clears the trims, saying "Cone trims cleared
  because the peak changed"; at start, a trim that no longer validates is not applied for that
  firing (0), named in the start answer and on the live-edit page; the saved profile is unchanged.
  Dropping a trim always returns to the plain schedule, which is valid, so nothing is ever blocked.
- (b) Refuse save or start with "Clear trims first"; safe but blocks a firing over a small detail.
- (c) Move the trims to the new peak; carries load-specific corrections to a different temperature.
