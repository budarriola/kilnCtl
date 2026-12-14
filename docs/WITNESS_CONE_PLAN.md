# Witness cones on the web dashboard: plan

Status 2026-12-13: **plan only, nothing built.** Owner answers of 2026-12-13 are folded in (sec 11);
Q8 and Q9 are still open. Branch point: origin/dev `6a767abe7`. Paths below are under
`firmware/KilnFW/App/` unless they start with `tools/` or `docs/`.

Owner request, paraphrased:

> Do we have any heat-work offset controls anywhere? Put an icon of a 3-cone set just below the
> graph on the right. The icon shows what the program thinks the cones look like. The user taps it,
> sets which cones are bent (as seen through the spy hole), confirms, and the profile is altered to
> allow more time for the centre of the kiln to reach temperature.

Interpretation: a standard Orton witness set, made of a guide cone (one below), the firing cone and
a guard cone (one above). The icon draws the firmware's **predicted** bend of each cone from
accumulated heat work at a zone the user names. The user records the **observed** bend. If the cones
are behind the estimate, the peak hold of the running firing is lengthened; if they are ahead, it is
shortened (owner 2026-12-13). Both go through the existing live-edit path, behind a preview and a
confirm. Each confirmed observation also teaches a stored per-zone offset that later predictions
start from (sec 7.1).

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
   dashboard shows a 3-cone icon. Every viewer sees it, including unauthenticated dashboard viewers.
2. **No zone is chosen at run start** (owner 2026-12-13). The icon shows three neutral cones with a
   "?" and the text "Cones: choose zone". An admin who taps it gets the setup step: "Cones sit beside:"
   (a required zone choice, no preselection), the fixed cone set ("Place cones 5, 6, 7", sec 3.4) and
   the zone's learned offset with a Reset link (sec 7.1). Saving makes the predictions appear for
   every viewer. A non-admin who taps gets "An admin has not chosen the cone zone yet."
3. With a zone chosen, each cone is drawn at its predicted state. A non-admin tap opens a read-only
   panel: predicted states, cone numbers, zone, recorded observations, and "Sign in as admin to record
   cones".
4. An admin tap opens the in-page dialog: per cone a 4-way choice (Upright / Starting / Half / Down,
   each with a small cone drawing, the prediction marked), a "Change zone" link back to the setup
   step, and **Preview**. The server computes the change and the dialog shows it verbatim, e.g.
   "Cones are behind the estimate. Peak hold (segment 4, 1222 C): 10 min -> 25 min. The firing ends
   about 15 min later.", "Cones are ahead of the estimate. Peak hold: 30 min -> 18 min. The firing
   ends about 12 min sooner. Observe again before the hold ends.", or "Cones match the estimate. No
   change."
5. **Apply** opens the shared in-page confirm (`kcConfirm`) repeating the exact sentence. On confirm
   the server recomputes, refuses if the answer moved (sec 5.2), applies through the live-edit core
   (sec 4.5) and logs the observation. The executor picks the change up on its next tick.
6. The icon then shows the last observation (a dot per cone) and the net minutes changed. The user
   may observe again; each observation is computed afresh and bounded (sec 4).
7. At the end, the existing live-edit prompt offers Save as / Overwrite / Discard. The web prompt
   gains one line naming the cone corrections ("Includes cone corrections: peak hold +15 min"), because
   that time is specific to this load. The LCD "Keep?" page is unchanged.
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

One table, in C only.

| State | What the user sees | F interval (calibration constants) |
|---|---|---|
| 0 Upright | no visible movement | F < 0.50 |
| 1 Starting | tip has moved but is still above horizontal | 0.50 <= F < 0.80 |
| 2 Half | tip pointing sideways, about 3 o'clock | 0.80 <= F < 1.00 |
| 3 Down | tip at or near the shelf, about 5 to 6 o'clock | F >= 1.00 |

Down is Orton's "properly fired" position ("tip of the cone almost touching the shelf", "5 or 6
o'clock", Orton cone FAQ), which is what the chart temperatures mean and what the estimator's F = 1
means. The UI must not describe Half as "tip level with the base": that phrase is commonly used for
the endpoint, and a user reading it would report a Down cone as Half and get an over-fire extension.

What the kinetics say at the chart point (firing cone F = 1 on a 15/60/150 C/hr ramp, firing cones
018 to 13): the guide cone is at F 1.17 to 26 (Down) and the guard cone at F 0.02 to 0.87, Upright
or Starting except cones 1 and 2 at 15 C/hr, where the guard is at Half (cones 1, 2 and 3 sit only
5 to 10 C apart on the chart). So "guide down, firing down, guard not down" always holds. The 0.5 and 0.8
thresholds are guesses (Starting is about 18 C before the endpoint on a 60 C/hr ramp, Half about
6 C); the event log keeps every observation so they can be refined offline.

The per-cone fits are independent, so adjacent cones' rates can cross (cone 4 heats faster than
cone 3 above about 1200 C). The predicted states are therefore clamped so a hotter cone is never
shown more bent than a cooler one.

The firmware also sends `bend` (0..1000) within the state so the icon moves smoothly. JS maps
`bend` to an angle and nothing else.

### 3.3 Which temperature drives it

The estimate is per zone; the hold is shared by all zones. **The user picks the zone each firing
(owner 2026-12-13); there is no default and no prediction until then.** Any active, non-faulted zone
is offered, including monitor-only zones (a monitor-only TC beside the cones is the best witness the
hardware can give; the setup step says so). The choice lives in the RAM witness record (sec 7), is
cleared at run start, and is not stored per profile. If the chosen zone faults, the object becomes
ineligible with the reason "Zone N thermocouple fault: choose another zone".

### 3.4 Which cones (fixed set, owner 2026-12-13)

Always one guide (one below), the firing cone, one guard (one above); the user cannot change them in
v1.
- **Firing cone:** the builtin's rated `cone` (`profiles_builtin.h`) when the running profile or its
  live origin is a rated builtin; otherwise the cone whose chart temperature is **closest** to the
  peak target, read at the peak segment's ramp rate (interpolated in log rate between Orton's
  27/108/270 F/hr columns, clamped to that range), so a slow finish is not mapped one cone low. This
  replaces the estimator's "hottest at or below on the 108 column" rule for the witness only; the zone
  card bar is unchanged.
- **Guide and guard** are the neighbouring whole cones (`05HALF`/`5HALF` skipped as neighbours,
  allowed as firing cone).
- **Valid firing cones: 018 to 13**, so all three cones have 3-point fits (022, 021 and 020 have only
  2 chart points). Outside that range the icon is ineligible: "No witness set for this peak
  temperature."
- **Orton self-supporting cones only**, labelled as such (owner).

### 3.5 Cost

- **Control tick:** the `S_c` multiply-add. Nothing else.
- **Status read** (`profile_executor_status.c`, under the lock, by copy): `F`, `S` of the 3 cones for
  the witness zone, mapped by a pure function to states and `bend`.
- **Preview/apply** (httpd task, outside `s_exec.lock`, on a snapshot): inference, forecast in 60 s
  float steps (at most about 1500 exp per zone forecast), solve. Buffers on the heap (PSRAM), never on
  the 8 KB httpd stack.
- **Browser:** drawing and form handling only.

---

## 4. Correction rules

One pure module, `drivers/control/witness_cone.c/.h` (no FreeRTOS, no I/O), host-tested whole.

### 4.1 Inputs

Observed states, witness zone snapshot (`F_c`, `S_c`, 3 cones), every heating zone's `F` and `S` for
its own guard cone (sec 4.4 guard cap), the running profile, segment index, dwelling flag, elapsed
time in the segment, the witness zone's recent mean (mean of the filled `settle_ring` buckets, current
reading if none), the finish-short latch, the witness record, and the zone's learned offset.

### 4.2 Refusals, checked first, shown verbatim

| Condition | Code | Message (draft) |
|---|---|---|
| Not RUNNING/PAUSED (incl. FAULTED, DONE) | 409 | "No firing is running." |
| Zone not chosen | 409 | "Choose the zone the cones sit beside first." |
| Witness zone faulted or inactive | 409 | "Zone N has no valid reading. Choose another zone." |
| Past the peak hold (segment index > peak index) | 409 | "The peak hold has finished. Use Edit firing to change the schedule." |
| Witness zone more than 100 C below the peak target (Orton: the last 100 C sets the cone) | 409 (preview still answers) | "Too early to judge. Observe again nearer the top." |
| States out of order (a hotter cone more bent than a cooler one) | 400 | "A cone cannot be more bent than the cone below it. Check the order." |
| No dT fits all 3 observations | 400 | "These cone positions contradict each other. Check the cone numbers." |
| \|dT\| > 50 C | 400 | "The cones differ from the estimate by more than 50 C. Check the cone numbers and zone." |
| Stale seq, live generation or `expect_dwell_min` | 409 | `LIVE_GEN_STALE_MSG`, or "The estimate changed. Review again." |
| Live-edit core refusal (no free slot to fork, cfg unmounted 503, restore in flight, window) | as the core | the core's text |

### 4.3 Inference

Each observed state is an F interval (sec 3.2), which `F_c(dT)` maps to a dT interval; the three are
intersected (empty: refused). The chosen dT is:

- **for a lengthening:** the midpoint of a two-sided interval, the finite end of a half-open one;
- **for a shortening:** the colder end of the interval, that is the least-ahead reading the cones
  allow. A hold that was cut too short cannot be put back once it has ended, so shortening asks for
  the strongest evidence.

dT absorbs every source of mismatch (centre lag, TC calibration, model error), so the UI says "cones
are about 12 C behind the estimate", never "the centre is 12 C colder". dT is always the **total**
offset from the raw TC estimate; the zone's learned offset (sec 7.1, frozen at run start) only shifts
what the icon predicts, so it is never counted twice.

**Ramp versus hold.** Centre lag is about ramp rate times a time constant, so it is largest late in
the ramp and shrinks during the hold. A dT inferred during the ramp therefore overstates the hold
offset: extensions come out long (towards over-fire), shortenings short (safe). The 100 C gate, the
per-correction caps and re-observation bound it; sim W2 and W7 include ramp-time observations and
measure it. If those cells miss the pass criterion on the over-fire side, a decay of dT over the hold
is added to WP2 before WP5 starts.

### 4.4 The correction

- **Peak segment:** the ZONE_RAMP segment at or after the current index with the highest `target_c`
  (later wins a tie). Only its `dwell_min` ever changes. No segment is inserted or removed, no target
  or rate is touched, later segments (drop-and-hold, controlled cooling) run unchanged.
- **Goal:** the firing cone at the witness zone, shifted by dT, reaches F = 1 by the end of the
  schedule (cooling tail after DONE not counted, as in Orton's chart).
- **Forecast:** `F_end = F_c(dT)` now plus the integral over the remaining planned path shifted by dT.
  The hold temperature is the lower of `target_c` and the witness zone's recent mean when dwelling, so
  a stalled or lagging zone is forecast at what it actually holds. The hold is assumed to run to its
  nominal end (credit is suppressed, sec 4.6). Arrival waits and too-hot restarts only add heat work
  the forecast does not count; the preview says "Hold timer is waiting for zones" when one is active.
- **Lengthen** when `F_end < 1`: `x_h = (1 - F_end) / k_c(T_h - dT)` hours; new `dwell_min` =
  current + `ceil(x_h * 60)`.
- **Shorten** when `F_end > 1`: the smallest remaining hold `r` with forecast F = 1 at the end; new
  `dwell_min` = elapsed minutes + `r`, rounded up.
- **Bounds** (pure code, repeated in the diff check, sec 4.5):
  - deadband: a change under 3 min is "no change";
  - per correction: at most 60 min either way (owner);
  - per firing: at most 120 min added in total (owner); a later shortening does not refund it;
  - **shorten at most half of the remaining hold per correction**, so one misread cannot end the hold;
    a second observation can finish it (same idea as dwell credit's 50 % cap);
  - never below the elapsed minutes: the dwell then completes on the next tick and the schedule
    continues normally, cooling segments included;
  - at most `PROFILE_DWELL_MIN_MAX` (1440);
  - **guard cap (Q8):** a lengthening is cut so that no heating zone's own forecast guard cone (its own
    TC, unshifted) reaches F = 1. Uneven kilns put the cost of a cold spot on the hot zones; over-fire
    cannot be undone, so the preview says "Limited: zone 2's guard cone would go down" and the user can
    still Edit firing by hand.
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
and no behaviour change.

Witness apply: `live_edit_load()` -> set the peak `dwell_min` -> `witness_candidate_diff_ok(working,
candidate, seg, elapsed_min)` (byte-equal except that one field; change within 60 min; new value not
below elapsed) -> `live_edit_apply()`. A record-only apply (no change) never calls the core, so it
never forks. The executor's pickup re-validation stays the final gate; a pickup refusal is shown from
the existing live status (`has_refusal` for that generation), as the LCD page does.

### 4.6 Dwell credit

Credit would count approach heat work twice (the witness maths already has it in F) and could cut
the corrected hold by up to half. **Once a correction (either direction) targets a segment,
ramp-assist dwell credit is not spent on it.**
- `s_exec.witness_seg` (index or 0xFF), set through an executor API under the lock when an apply
  saves a change, cleared at run start.
- `total_spend_s` is forced to 0 for that segment; a credited end already in progress moves back to
  nominal. Suppression can only lengthen a hold, so it is harmless if the pickup is refused.

Stretch is unaffected.

### 4.7 Stall finish-short (owner 2026-12-13: corrections allowed)

The latch lasts for the remaining dwell, so a lengthening keeps guard 1 relaxed on the stalled zone
for at most the caps; a shortening ends it sooner. Its clear conditions (drop over 10 C, duty under
0.5, segment change) and guards 2 and 7 and all Pico guards are unchanged. The forecast uses the
stalled temperature, and the preview says "Kiln is holding at 1205 C, below the 1222 C target; the
time is computed at that temperature."

---

## 5. API and JSON

### 5.1 `GET /api/profile_exec` (OPEN): run-level `witness` object

Omitted until a firing has run since boot. Example:

```json
"witness": {
  "eligible": true, "reason": null,
  "zone": 1, "zones_ok": [0, 1, 3],
  "set": ["5", "6", "7"], "set_source": "builtin|closest",
  "learned_c": 6.0, "learned_n": 4,
  "cones": [ {"f": 1.912, "state": 3, "bend": 1000},
             {"f": 0.846, "state": 2, "bend": 230},
             {"f": 0.401, "state": 0, "bend": 0} ],
  "peak_segment": 4, "net_min": 15, "added_min": 15, "seq": 2,
  "last_obs": {"uptime_s": 41230, "states": [3, 1, 0], "dt_c": 12.5}
}
```

- Before a zone is chosen: `"zone": null`, `"cones": null`, `"eligible": false`,
  `"reason": "zone_not_chosen"`. `zones_ok` lists the zones the setup step may offer.
- `reason` names any sec 4.2 refusal so the icon can say why it is read-only.
- Temperatures in C on the wire. Field caps go into `dashboard_json.c`'s buffer budget (WP5 measures).

### 5.2 `POST /api/profile/live/witness` (ADMIN, one route for the URI cap)

```
action=setup          zone=<n>                                    bumps seq
action=preview        s=<g>,<f>,<u>  seq=<n>
action=apply          s=<g>,<f>,<u>  seq=<n>  gen=<n>  expect_dwell_min=<n>
action=reset_learned  zone=<n>|all
```

- **setup** stores the zone in the witness record (RAM). Changing it later is allowed and bumps
  `seq`, so open previews go stale. There is no cone parameter (sec 3.4).
- **reset_learned** clears learned offsets (sec 7.1); allowed any time, takes effect from the next
  run start.
- **preview** has no side effects. Returns `{ok, change, direction, segment, target_c, dwell_old_min,
  dwell_new_min, end_shift_min, dt_c, limited_by, hold_c, finish_short, other_zones:[{zone,
  guard_f_end}], seq, gen, note}`.
- **apply** recomputes and never trusts preview numbers; a recomputed `dwell_new_min` more than 1 min
  from `expect_dwell_min` is 409 "The estimate changed. Review again." It records the observation
  every time, change or not.
- Refusals are `{"ok":false,"error":"..."}` like the other live-edit routes.
- `route_tier_table.h` ADMIN row in the same change; `check_route_tier_coverage.ps1` and
  `check_uri_handler_cap.ps1` pass.
- Concurrency: a second admin, the `/live_profile` page or the LCD Edit firing page saving in between
  moves the generation; the next save on the other side gets the existing stale refusal.

---

## 6. Web UI (`main_page.html` only)

- **Placement.** `#chartMeta` (today axis note + legend) becomes a flex row with
  `<button id="witnessConeIcon" type="button" hidden aria-label="...">` on the right, visible while
  `witness` is present. Touch target at least 44 px high (icon about 56x44).
- **Icon.** Three cones on a base line; each upper part rotates with `bend`/`state`: 8 degrees upright
  (mount lean), about 90 at Half, about 160 at Down. Cone numbers beneath via `hwConeLabel()`. Zone not
  chosen: neutral cones and "?". Last observation: a dot per cone, filled when it matched the
  prediction. `aria-label` e.g. "Estimated cones at zone 2: 5 down, 6 half, 7 upright". Theme
  variables only.
- **Dialog.** The existing popup pattern (`#feasPopupOverlay` / `.pid-popup` with `kcModalStack`).
  Setup step (zone `<select>` with no preselection, the fixed cone numbers, the learned offset with a
  Reset link that opens `kcConfirm`); observation step (one
  row of 4 buttons per cone, each a cone drawing plus Upright / Starting / Half / Down; fits 360 px);
  Preview, Apply, Cancel. Apply is enabled only by a fresh preview; it opens `kcConfirm()` with the
  preview sentence. A refusal is shown verbatim and clears the preview.
- Rules that apply: no native dialogs (`check_no_native_dialogs_in_ui.ps1`), every server string
  through `window.kcEscapeHtml` (`check_html_escape_helpers.ps1`), no bench text
  (`check_no_bench_text_in_ui.ps1`).
- **Units.** Temperatures via `kcUnit.fmt(v, d, 'abs')`, `dt_c` via `'delta'`. No temperature inputs.
- **Auth.** Setup and record controls render only for `window.kcSessionRole === 'admin'`; the server's
  ADMIN tier is the real gate.
- **LCD: no change** (owner rule).

---

## 7. Persistence and logging

- **Witness record** (in `s_exec`, PSRAM): zone, cone set and source, the learned offset frozen at
  run start, `witness_seg`, `net_min`, `added_min`, `seq`, last 8 observations (uptime, states, dT,
  phase, old and new dwell). Reset at run start, readable after the run until the next start. An ESP
  reboot ends a firing (`run_state.h`: no auto-resume across an ESP reboot), so RAM is enough.
- **Profile change:** the live-edit working copy and its `live_edit_v1` record, as every live edit.
- **Event log:** `EVENT_CODE_FIRING_WITNESS = 7` (next free firing code), `zone` = witness zone,
  `arg = (new_min << 16) | old_min`, note e.g. `c6 3/1/0 dT+12`, on every apply, record-only
  included. `EVENT_CODE_FIRING_WITNESS_LEARN = 8` at run end: `arg` = new offset in 0.1 C, note e.g.
  `z2 +0.8 n5` or `z2 rejected`. `tools/PcTools/src/kilnctrl/event_log_decoder.py` learns both.
- **Firing trace and firing-history blob: unchanged.** The event log is the per-firing audit trail.

### 7.1 Learned offset (owner 2026-12-13: learn in v1)

- **What:** per zone `z`, an offset `L_z` in C (positive: cones behind the TC estimate) and a count
  `n_z` of firings that taught it. Per zone, not one per kiln, because the user picks a different zone
  in different firings and a centre zone and a top zone differ (Q9).
- **Use:** at run start the chosen zone's `L_z` is frozen into the witness record and the icon
  predicts `F_c(L_z)`; the setup step and panel say "includes learned offset +6 C (4 firings)". It
  changes predictions only: **the schedule is never changed without an observation and a confirm.**
- **Staging:** every confirmed apply (record-only included) above the 100 C gate stages its total dT.
  Nothing is written during the firing. Within one firing observations are correlated and a misread
  is often followed by a correcting observation, so the firing contributes one update.
- **Update at run end** (any end state, if anything was staged): `D` = the last staged in-hold dT,
  else the last ramp dT at half weight. Half-open intervals count only when `L_z` lies outside them,
  and then pull towards the bound. `L_z += clamp(w * (D - L_z), -3 C, +3 C)` with `w = 0.3`;
  `|L_z| <= 25 C`; `n_z += 1`.
- **Misread limits:** the 3 C per-firing clamp; the 25 C total clamp; half weight for ramp
  observations (lag-biased, sec 4.3); outlier rejection once `n_z >= 2`: `|D - L_z| > 15 C` is not
  learned and logged as rejected.
- **Invalidation:** a change to a zone's thermocouple mask, TC type or calibration offset clears that
  zone's `L_z` (the offset partly learned the old calibration; keeping it would double-correct).
- **Persistence:** one small versioned file in the `cfg` partition, cfg only like the live-edit record
  (no NVS copy), written once per firing at run end through the flash worker from the same place
  firing stats persist, validated on read (bad file = no offsets, logged). Added to the kiln-scope
  factory reset list (`kiln_scope_cfg_files.c`).
- **Backup:** top-level `witness_offsets` in `backup_export.c`/`backup_import.c` (per zone `l`, `n`);
  import range-checks and refuses out-of-range values.
- **Reset:** ADMIN `action=reset_learned` (sec 5.2) per zone or all, from the setup step.

---

## 8. Safety

- **Never changes a temperature.** Only one segment's `dwell_min`; every other byte checked equal,
  then the same HARD validator and window check as live edit, then executor pickup re-validation. Max
  temp enforcement unchanged and server-side.
- **Pico untouched.** No path to any Pico parameter; `abs_max`, S1/S2 and every guard unchanged. The
  only relaxation that can last longer is the existing finish-short latch, by at most the caps.
- **Over-fire** is bounded by the 60/120 min caps and the guard cap (no heating zone's guard cone
  forecast down).
- **Under-fire** from a shortening is bounded by the colder-end inference, the half-of-remaining cap
  and the elapsed floor; later segments, including controlled cooling, always run.
- **Learned offset** moves predictions only, by at most 3 C per firing and 25 C in total, and never
  changes a schedule by itself.
- **Mode gate, update gate, fuzzy strength 0:** unaffected; this uses the sanctioned mutation path.
- **Auth:** ADMIN, like every live-edit route.

---

## 9. Simulation and test plan

### 9.1 Model: `test_witness_cone.c` (new host exe) plus `test_heatwork_estimator.c` additions

- `S_c` against exact re-integration: ramps at 15/60/150 C/hr to the chart point of cones 010, 04, 6,
  10, then holds of 0/15/30/60 min, dT from -20 to +50 C. Log error of `F_c(dT)` at most 0.05 for
  \|dT\| <= 30 C; record the error at 50 C.
- State table against the chart: at every `HEATWORK_CHART_POINTS` moment for firing cones 018 to 13,
  guide is Down and guard is not Down (at most Starting except cones 1 and 2 at the slow rate).
  Monotone display clamp on a cone-3/4 long hold.
- Cone set: closest-cone pins (exact chart value, midway, slow and fast final ramps, out of range);
  a table over every builtin listing rated cone versus closest cone, recorded for review.
- Learning rule: hand pins for the update, the 3 C and 25 C clamps, half weight, outlier rejection
  only from `n >= 2`, last in-hold observation wins, nothing staged means no update, frozen value used
  all firing, calibration change clears the zone.
- Hold rate: model minutes to bring the guard from its chart-point F to 1, cones 010 to 10, written
  into the header next to Orton's 1-2 h rule (record, not a pass/fail).
- Inference: **independently hand-computed pins** from E/lnA/R, not by calling the code under test
  (the dwell-credit DEFECT 1 lesson). Empty intersection, out-of-order, \|dT\| > 50 refused. Midpoint
  for lengthening, colder end for shortening, finite end for half-open.
- Lengthening pin: start of a 10 min cone-6 hold at 1222 C, estimate Down, firing observed Starting:
  dT about 12.3 C, k(1209.9 C) about 1.53 per hour, the 10 min give 0.255, deficit about 0.115, hold
  +5 min (within 1 min). 0 min hold variant about +15 min.
- Shortening pins: firing and guide observed Down, guard Upright, estimate Half, 30 min hold: the cut
  equals the hand value, is at most half of the remaining hold and leaves `dwell_min` >= elapsed.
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
  event; window refusal; stale generation; stale `expect_dwell_min` 409; setup bumps `seq` and stales
  a preview; zone-not-chosen 409.
- Pickup: raising and lowering `dwell_min` while dwelling keeps `segment_elapsed_s` and `dwelling`;
  lowering it to the elapsed time completes the dwell on the next tick and enters the next segment
  (pure `profile_executor_live_pickup` tests).
- Credit suppression: with `witness_seg` set, `total_spend_s` is 0 and the dwell ends at nominal
  (`test_profile_executor_prestart.c`, next to the dwell-credit pins).

### 9.3 Sim firings: `sim_witness.c`, built and run like the other `sim_*.c` executables

Three-node plant (`sim_plant`: element / bulk load / sensor tip). The **load node is the true cones**:
a second heat-work state integrated on `load_c`. The TC sees the sensor tip. This validates the
offset and lag handling only: the truth uses the same kinetics, so cone-model error is not tested
here (only a real firing can).

Pass criterion everywhere unless stated: **true firing cone F >= 0.95 and true guard cone F < 1.0 at
the end** (firing cone down, guard not down), no cell over max temp.

| Scenario | Setup | Pass |
|---|---|---|
| W1 matched | load_mass_mult 1, cone 6, 60 C/hr finish, 10 min hold | observation matches, no change, criterion met |
| W2 cold centre | load_mass_mult 2x and 4x; observations at the start of the hold and in the last 30 min of the ramp | criterion met after the corrections |
| W3 repeated | as W2, observed again at 50 % and 90 % of the corrected hold | caps hold, criterion met |
| W4 multi-zone | `sim_kiln` 3-zone coupled plant, middle zone 20 C cold, witness = middle | guard cap binds for the hot zones; hot-zone true guard F < 1.0 |
| W5 aged kiln | element power cut so the zone stalls 15 C short (finish-short path) | correction computed at the stalled temperature, caps bind, no guard-1 trip, latch clears on segment change |
| W6 wrong cones | cone set 2 cones off | refused by the 50 C rule |
| W7 factorial | load mass {1, 2, 3, 4}x, finish rate {30, 60, 150} C/hr, hold {0, 10, 30} min, observation in ramp and in hold | at least 90 % of cells meet the criterion; distribution in the sim log |
| W8 cones ahead | TC reads 15 C low (calibration error), 30 min hold | hold shortened in at most two corrections, criterion met, cooling segment still runs |
| W9 misread | observer reports the firing cone Down while true state is Half | one correction cuts at most half the remaining hold; a following true observation restores the criterion |
| W10 threshold error | observer uses Starting/Half thresholds shifted by 0.15 F | at least 80 % of W7 cells still meet the criterion; no true guard F >= 1.0 |
| W11 learning | 10 consecutive firings, load_mass_mult 3x, one in-hold observation each | `L` moves monotonically towards the true offset, never overshoots it, and the number of corrections per firing falls; criterion met in every firing |
| W12 learning misread | as W11 with one firing's observation misread by two states | `L` moves at most 3 C that firing (or is rejected), recovers within 3 firings |
| W13 noisy observer | as W11, each reported state off by one band with probability 0.2 | `L` ends within 5 C of the noise-free run; criterion met in at least 90 % of firings |

The sim drives `witness_cone.c` with the snapshots the executor would hand it and applies results to
its own schedule copy through `witness_candidate_diff_ok`. HTTP is covered by 9.2.

### 9.4 JS: `test_main_witness.js` (node, picked up by `check_page_js_tests.ps1`)

Real functions extracted from `main_page.html` (the `test_main_heatwork.js` pattern): icon hidden when
`witness` absent; "?" state when `zone` is null; angles monotone in `bend`; ½ labels; aria text;
observation dots; setup step has no preselected zone and no cone choice; learned-offset line and
Reset confirm; Apply disabled until a fresh preview; preview
sentence through `kcUnit` (F fake converts values and `dt_c` as a delta); an `<img onerror>` refusal
shown escaped; non-admin gets the read-only panel with no setup or Apply; request bodies match 5.2.

### 9.5 Other

- `test_dashboard_json.c`: `witness` present, zone-not-chosen, ineligible, buffer worst case.
- `test_event_log.c`: codes 7 and 8 round trip; PcTools pytest for the decoder names.
- Learned-offset store: file round trip, bad file ignored, one write per firing, factory-reset kiln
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
| credit suppression | drop the `witness_seg` test | 9.2 prestart pin |
| state table | swap 0.5 and 0.8 | 9.1 chart case |
| learning clamp | remove the 3 C per-firing clamp | 9.1 learning pins, W12 |
| outlier rejection | remove it | 9.1 learning pins, W12 |
| calibration clear | keep `L` across a calibration change | 9.1 learning pins |
| backup | omit `witness_offsets` from export | 9.5 round trip |
| JS escape | bypass `kcEscapeHtml` | 9.4 |

---

## 10. Work packages

One Sonnet implementer each, landed on dev in order unless noted.

| WP | Content | Depends | Acceptance |
|---|---|---|---|
| **WP1 Estimator + states + inference + cone set** | `S_c` in `heatwork_accumulate()`; `witness_cone.c/.h` state table, `bend`, monotone clamp, closest-cone set, inference; `build_host_tests.ps1` entry | none | 9.1 estimator, state, cone-set, hold-rate record and inference items; negtests inference sign, shorten inference, state table |
| **WP2 Correction solve + learning rule** | forecast, lengthen and shorten, all bounds incl. guard cap, `witness_candidate_diff_ok`; pure learned-offset update | WP1 | rest of 9.1; negtests for caps, floor, guard cap, diff check, learning clamp, outlier |
| **WP3 Sim** | `sim_witness.c` W1 to W13 | WP2 | 9.3 passes; distribution committed in the sim log; a miss stops the work and is reported before WP5 (dT decay, thresholds or learning weights revisited) |
| **WP4 Core move** | `ui_edit_firing_apply.c` -> `drivers/http/live_edit_apply.c` with renames; LCD page and test follow | none (parallel) | moved test passes unchanged; target build green |
| **WP5 Executor, status, JSON, events** | witness record, `witness_seg` suppression, status fill, `witness` JSON, event codes 7 and 8 + decoder | WP2, WP3 green | 9.2 credit pin and pickup tests, 9.5; size and stack budgets; no internal-RAM growth |
| **WP6 Learned-offset store** | cfg file, run-end write, calibration-change clear, factory-reset list, backup export/import | WP5 | 9.5 store and backup items; backup and calibration-clear negtests |
| **WP7 HTTP route** | `POST /api/profile/live/witness` setup/preview/apply/reset_learned on the WP4 core; route tier row | WP4, WP6 | 9.2; URI cap and tier checks; staleness, HARD, record-only, zone-gate negtests |
| **WP8 Web UI** | icon, setup and observation dialog, end-prompt line; `test_main_witness.js` | WP7 | 9.4 and the UI checks; headless web sweep at 360 and 480 px, no wrap under the graph |
| **WP9 (optional) Tooling** | PcTools MCP `profile_live_witness(setup\|preview\|apply\|reset_learned)`; bench case WEB-WIT-01 (read-only icon) | WP7 | pytest; no hardware without the owner |

Bench verification, owner-approved: a real cone-6 or cone-10 firing with a witness set at the spy
hole, recording predictions, observations, corrections and the cones on unloading.

---

## 11. Owner decisions and open questions

Decided 2026-12-13: (1) cones ahead shorten the hold, same preview and confirm, bounded as in sec 4.4;
(2) 60 min per correction, 120 min added per firing; (3) corrections allowed while finish-short is
latched; (4) no default zone: the user picks it each firing before any prediction is shown, not
remembered; (5) learn an offset in v1 that later predictions use (sec 7.1); (6) self-supporting cones
only; (7) fixed set of one guide, the firing cone and one guard, closest cone when the target is not
exact, no user choice (sec 3.4).

Open, each with a recommendation:

8. **Cap a lengthening where another zone's guard cone would go down?** Yes (sec 4.4 guard cap): a
   cold spot then stays under-fired rather than the hot zones over-firing, which cannot be undone; the
   preview names the limit and Edit firing remains for a deliberate override. The alternative is a
   warning only.
9. **Learned offset per zone or one per kiln?** Per zone (sec 7.1): the cones sit beside a different
   zone in different firings, and a centre zone and a top zone need different offsets. One kiln-wide
   value would average them into a number that is right for neither.
