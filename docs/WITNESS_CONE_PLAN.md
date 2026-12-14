# Witness cones on the web dashboard: plan

Status 2026-12-13: **plan only, nothing built.** Pending owner answers in section 11.
Branch point: origin/dev `6a767abe7`.

Owner request, paraphrased:

> Do we have any heat-work offset controls anywhere? Put an icon of a 3-cone set just below the
> graph on the right. The icon shows what the program thinks the cones look like. The user taps it,
> sets which cones are bent (as seen through the spy hole), confirms, and the profile is altered to
> allow more time for the centre of the kiln to reach temperature.

Interpretation used here: a standard Orton witness set, made of a guide cone (one below), the
firing cone and a guard cone (one above). The icon draws the firmware's **predicted** bend of each
cone, computed from accumulated heat work. The user records the **observed** bend. If the cones are
behind the estimate, the peak hold of the running firing is lengthened, through the existing
live-edit path, so the cones (the kiln centre) get the heat work the estimate assumed. Shortening a
firing when the cones are ahead is an open question (Q1). The owner asked only for more time.

---

## 1. What exists today (answer to "any heat-work offset controls?")

**No.** There is no user control that offsets heat work. These pieces exist:

| What | Where | What it does | Is it a heat-work offset? |
|---|---|---|---|
| Per-zone heat-work estimate (equivalent cone) | `drivers/control/heatwork_estimator.c/.h`, `heatwork_kinetics_table.h` (generated from `tools/PcTools/src/kilnctrl/data/orton_ss_rates.csv`), commit `b2ec2a569` 2026-12-05 | One Arrhenius integral per Orton self-supporting cone (38 cones, a Kissinger fit to Orton's 27/108/270 F/hr columns). Runs every 1 s tick in the executor for every active zone, then through the natural cool until 150 C below peak. Reported in `/api/profile_exec` as `zones[].heatwork{active,cone,target_cone,pct,eq_c}`. | No. Display only: a thin bar on each zone card (`heatworkBarHtml()` in `main_page.html`). RAM only. It never changes the schedule. |
| Ramp-assist dwell credit | `profile_executor_ramp_assist.c`, `cone_table.c` (108 F/hr column, min-max Arrhenius weight), `PID_EXPANSION_PLAN.md` sec 7.3/7.6 | Banks heat work while a zone lags within half a cone step below a target, then **shortens** the following dwell, capped at `EXEC_DWELL_CREDIT_MAX_FRACTION` (0.5) and never before the target is reached. On by default since 2026-11-19 ("Stretch heating to reach targets"). | No. Automatic, and it only shortens. Section 4.6 covers how it interacts with this feature. |
| Ramp stretch | same flag | Lengthens a ramp the kiln cannot follow, up to `stretch_max_pct`. | No. It stretches to reach a temperature, not a heat-work amount. |
| Stall finish-short latch (owner 2026-11-19) | `profile_executor_internal.h` `finish_short*` | An aged kiln that stalls short of the peak finishes the hold at the stalled temperature, with no guard-1 trip. | No. It shortens the effective heat work and does not compensate for it. |
| TC calibration offset and sheath lag tau | `zones_config_apply_cal()`, `tc_lag_comp.c` | Correct the measured temperature, which feeds control and the estimate. | Indirectly only. Zone-config writes are refused while a firing runs (409). |
| Live profile edit | `profiles_live_http.c`, `persist/live_profile.c`, `/live_profile` page (ADMIN) | Lets an admin edit the running firing. The edit forks a working copy, is validated HARD against max temp, is picked up by the executor, and raises a save/overwrite/discard prompt at the end. | **The only manual route today.** An admin can lengthen the peak segment's `dwell_min` by hand. Nothing tells them how much. |

`cone_table.c` holds only the 108 F/hr column. Its header calls it "a foundation for dwell credit".
The rate-aware model this feature needs is `heatwork_estimator`, not `cone_table`. No witness-cone UI
exists anywhere: not in the web pages, not on the LCD, not in PcTools.

---

## 2. User flow

1. A firing is RUNNING or PAUSED. Under the history graph, at the right of the legend row, the
   dashboard shows a small 3-cone icon. Each cone is drawn bent to its predicted state for the
   witness zone. Every viewer sees it, including dashboard-only (unauthenticated) viewers.
2. The user looks through the spy hole and taps the icon. A viewer who is not admin gets a
   read-only panel: the predicted states, the cone numbers, and "Sign in as admin to record cones".
3. An admin gets an in-page dialog:
   - the cone set (guide / firing / guard), defaulted as in sec 3.4, with the firing cone changeable;
   - "Cones sit beside:", either "Coldest zone (default)" or a named zone (sec 3.3);
   - for each cone, a 4-way choice: Upright / Starting to bend / Half (tip level, 3 o'clock) / Down,
     with the predicted state shown alongside;
   - a **Preview** button. The server computes the change and the dialog shows it verbatim, e.g.
     "Peak hold (segment 4, 1222 C): 10 min -> 25 min. Firing ends about 15 min later. Zone 2
     (hottest) is then estimated at cone 6 + 40 %." or "Cones match the estimate. No change."
4. **Apply** opens the shared in-page confirm (`kcConfirm`) repeating the exact change. When
   confirmed, the server recomputes, refuses if the answer moved (sec 5.2), forks the working copy if
   none exists yet, writes the new `dwell_min` through the live-edit core, and logs the observation.
   The executor picks the change up on its next tick.
5. The icon now also shows the last observation (a small marker per cone) and the total added
   minutes. The user can observe again later. Each observation is computed afresh and bounded (sec 4).
6. At the end of the firing, the existing live-edit prompt (web, and the LCD "Keep?" page) offers
   Save as / Overwrite / Discard for the working copy, which now carries the longer hold. Nothing new
   is added to that prompt.
7. After the firing, the icon stays visible read-only, showing the final estimate and the recorded
   observations, until the next firing starts. This matches the frozen `heatwork` object.

---

## 3. Heat-work model

### 3.1 Prediction: reuse `heatwork_estimator` and add one accumulator

The estimator already integrates `F_c += exp(lnA_c - E_c/(R T)) dt_h` for all 38 cones, per zone,
at 1 Hz, in double, in PSRAM (`s_exec` is `EXT_RAM_BSS_ATTR`). For a constant-rate ramp it
reproduces Orton's chart within a few C at 15/60/150 C/hr (`test_heatwork_estimator.c` against
`heatwork_chart_points.h`, 111 points). **Decision: keep this model, do not build a second one.**

To infer "the centre is colder than the TC by dT" without storing the history, add a sensitivity
accumulator per cone. It reuses the `k` already computed in the same loop, so it costs one multiply
and add per cone per tick:

```
S_c += k_c(T) * E_c / (R T^2) * dt_h        // = -dF_c/d(dT) at dT = 0
F_c(dT) ~= F_c * exp(-dT * S_c / F_c)        // heat work at a uniform offset dT below this TC
```

This is exact for an isothermal hold and first-order in log space for ramps. The added state is
38 doubles per zone in PSRAM, so no internal-RAM cost. WP1 validates the approximation against an
exact re-integration at offsets from -20 to +50 C (sec 9.1).

This model is validated only for constant-rate ramps, because Orton publishes no hold data. Holds
are extrapolated from the same kinetics, so the UI calls every number an *estimate*. The extrapolation
is also why the user's observation is valuable.

### 3.2 Cone states

There is one table, in C only. The browser never holds the thresholds.

| State | Meaning | F interval (calibration constants) |
|---|---|---|
| 0 Upright | no visible movement | F < 0.50 |
| 1 Starting | tip has moved, above 3 o'clock | 0.50 <= F < 0.80 |
| 2 Half | tip level with the base, about 3 o'clock | 0.80 <= F < 1.00 |
| 3 Down | Orton chart endpoint reached | F >= 1.00 |

Consistency check that motivates the numbers: at the moment the firing cone reaches F = 1 on a
60 C/hr ramp, the table's kinetics put the guard cone at about F = 0.5 and the guide cone at about
F = 2. That is the textbook "guide flat, firing down, guard just starting" set. WP1 checks this
against the CSV for cones 010 to 10. It also reads the Orton chart footnote for the exact bend
position the chart temperatures refer to and uses that wording for "Down" in the UI.
The intermediate thresholds (0.5, 0.8) are engineering guesses. They live in one table and the
logged observations can refine them later (sec 7, Q5).

For drawing, the firmware also sends `bend` (0..1000), a continuous value within the state, so the
icon animates smoothly. JS maps `bend` to an angle and nothing else.

### 3.3 Which temperature drives it (multi-zone)

The estimate is per zone. The profile, and so the hold, is shared by all zones.
**Recommendation: the witness zone defaults to "coldest by heat work".** That is the active,
non-faulted heating zone (not monitor-only) with the lowest firing-cone F. The user may instead pick
any active zone, **including monitor-only zones**. A monitor-only TC placed beside the cones is the
best witness the hardware can offer, and the dialog says so.
An average of zones was rejected: heat work is exponential in temperature, so the average of zone
temperatures is not the heat work of anything.
The choice applies to the current firing and is kept in the witness record (sec 7). It is not
persisted per profile in v1, because that would bump the profile format.

### 3.4 Which cones

- **Firing cone, default.** If the running profile, or the live origin of its working copy, is a
  builtin with a rated `cone` (`profiles_builtin.h`), use that cone. Otherwise use the estimator's
  `target_cone`: the hottest table cone at or below the profile's max target at 108 F/hr. That can be
  one cone low for slow-finish schedules, so the dialog lets the user change it.
- **Guide and guard** are the neighbouring whole cones. `05HALF` and `5HALF` are skipped as guide or
  guard, but either may be the firing cone. Valid firing cones are those with both neighbours in the
  table: 021 to 13.
- **Scope: Orton self-supporting cones only.** That is the only chart in the CSV. Large cones and
  bars follow different charts. The dialog states "Orton self-supporting cones". Adding another type
  means a new CSV and generated table, not a scaling of this one.

### 3.5 Where it runs, and what it costs

- **Firmware, per tick:** the added `S_c` accumulate, as above. Nothing else is added to the control
  tick.
- **Firmware, status read** (`profile_executor_status.c`, under the lock, by copy): for the witness
  zone, take `F` and `S` for the 3 cones, the current hold temperature, and the run position. A pure
  function maps these to states and `bend`. That is 3 small lookups.
- **Firmware, preview/apply request** (httpd task, outside `s_exec.lock`, working on a snapshot):
  infer dT, forecast the rest of the schedule, solve for the extension. The forecast integrates the
  planned setpoint path in 60 s float steps, at most about 1500 steps for 1 exp each. Buffers go on
  the heap (PSRAM), never on the 8 KB httpd stack.
- **Browser:** drawing and form handling only. No model code, so no second copy of any threshold.

---

## 4. Adjustment rules and bounds

All of this is one pure module, `drivers/control/witness_cone.c/.h` (no FreeRTOS, no I/O), so it can
be host-tested whole.

### 4.1 Inputs

The observed states (guide, firing, guard), the witness zone snapshot (`F_c`, `S_c` for the 3
cones), the running profile, the segment index, the dwelling flag, the elapsed time in the segment,
the witness zone's recent measured mean (a 5-minute mean, already kept by `settle_ring`), the
finish-short latch, and the witness record so far.

### 4.2 Refusals, checked first and shown verbatim

| Condition | Code | Message (draft) |
|---|---|---|
| Not RUNNING/PAUSED | 409 | "No firing is running." |
| FAULTED / DONE | 409 | "The firing has ended. Nothing to adjust." |
| Past the peak hold (current segment index > peak index) | 409 | "The peak hold has finished. Use Edit firing to add time." |
| No estimate yet (witness zone never reached 400 C) | 409 | "No heat-work estimate yet. Try again nearer the top temperature." |
| States out of order (a hotter cone more bent than a cooler one) | 400 | "A cone cannot be more bent than the cone below it. Check the order." |
| No dT is consistent with all 3 observations | 400 | "These cone positions contradict each other. Check the cone numbers." |
| Inferred dT magnitude > 50 C | 400 | "The cones differ from the estimate by more than 50 C. Check the cone numbers and zone." |
| Stale seq or live generation | 409 | existing `LIVE_GEN_STALE_MSG`, or "The estimate changed. Review again." |

### 4.3 Inference

Each observed state gives an F interval (sec 3.2), which `F_c(dT)` maps to a dT interval. The
intervals of the 3 cones are intersected. If the result is empty, the request is refused.
The chosen dT is the midpoint of the intersection when it is bounded on both sides, and the finite
end when it is half-open. The rule throughout is to take the smallest correction the observation
supports, then observe again. Over-firing cannot be undone; under-firing can be corrected by
observing again.

### 4.4 The extension

- **The peak segment** is the ZONE_RAMP segment at or after the current index with the highest
  `target_c`. On a tie, the later one wins. The only field ever changed is that segment's
  `dwell_min`. In v1 no segment is inserted, no target or ramp is touched, and the segment count and
  on/off rule indices stay stable.
- **The goal** is that the firing cone at the witness zone, shifted by dT, reaches F = 1 by the end
  of the schedule, not counting the natural cool after DONE. This is the Orton convention: the chart
  endpoint is reached while heating, and the cooling tail is the extra any cone firing already gets.
- **Forecast.** F at the end equals `F_c(dT)` now, plus the integral over the remaining planned
  setpoint path shifted by dT. That path includes any later drop-and-hold or controlled-cool segments.
  The hold temperature `T_h` is the lower of the segment `target_c` and the measured 5-minute mean
  when dwelling, so a stalled or finish-short kiln is forecast at the temperature it actually holds.
  - The forecast assumes the hold runs to its nominal end, because credit is suppressed (sec 4.6).
  - Remaining deficit: `x_h = (1 - F_end_forecast) / k_c(T_h - dT)`, in hours, at the hold.
  - New `dwell_min` = `dwell_min_current + ceil(x_h * 60)`. Elapsed time is not involved: the
    forecast already counts what is left of the current hold.
- **Bounds**, in pure code and repeated in the candidate check (sec 4.5):
  - deadband: a computed extension under 3 min means "no change";
  - per apply: at most 60 min added (proposed constant; Q2);
  - per firing: at most 120 min added in total by witness applies (Q2). The preview shows
    "limited to N min; cones may still be under-fired";
  - the new value is at most `PROFILE_DWELL_MIN_MAX` (1440);
  - **never shorter**: in v1 the new `dwell_min` is never below the current value (Q1).
- **Idempotence.** Each computation forecasts against the current working copy, which already holds
  any earlier extension. Re-applying the same observation a few seconds later therefore finds almost
  no deficit. That is under the deadband, so nothing changes. A genuinely later "still not down" observation is new information
  and is allowed, within the bounds.
- **Repeated or contradictory updates.** Each apply is independent and computed against the current
  working copy. If the newer observation implies less time than an earlier apply added, v1 does not
  shorten (Q1); the dialog says "Cones are ahead of the estimate. The hold is not shortened."
- **Phase rules.**
  - Before the peak segment: allowed, because the peak dwell is a future segment and so is editable.
    The dialog adds "Observe again at the top."
  - During the peak ramp: allowed.
  - During the peak dwell: allowed. Elapsed time is preserved, because pickup only resets the dwell
    when `target_c` changed (`profile_live_pickup_dwell_target_changed()`), and v1 never changes it.
  - After the peak (cooling or a lower later hold): refused.

### 4.5 One mutation path: the live-edit core

The witness feature must not have its own profile-writing code. WP3 extracts two functions from the
existing handlers with no change in behaviour, as the decide core was extracted for the LCD
(`profiles_live_decide_apply()`):

- `profiles_live_fork_current(...)`, from `api_profile_live_fork_post_handler()`;
- `profiles_live_commit_candidate(candidate, gen_present, gen, warn, cap, err, cap, &saved_gen)`,
  from `api_profile_live_post_handler()`. It runs `profiles_validate_candidate(HARD)`, then
  `live_edit_check_window()`, then `live_profile_save_working_if_gen()`.

The edit route and the witness route both call these. The executor's pickup re-validation is
unchanged. Before the core is called, the witness apply runs one extra pure check,
`witness_candidate_diff_ok(working, candidate, seg)`. The candidate must equal the working copy
byte for byte except `segments[seg].dwell_min`, the new value must be at least the old one, and the
increase must be within the per-apply cap. A defect in the extension maths therefore cannot change a
temperature.

### 4.6 Interaction with dwell credit and stretch

Dwell credit (on by default) would subtract the approach heat work a second time: the witness maths
already counts it in F, and credit could also cut up to 50 % of the extended hold.
**Decision: once a witness apply targets a segment, ramp-assist dwell credit is not spent on that
segment.**
- The executor gets an `s_exec.witness_seg` (index or 0xFF), set through an executor API under the
  lock when an apply succeeds, and cleared at run start.
- In the dwell-done computation, `total_spend_s` is forced to 0 for that segment.
- If credit was already being spent in that dwell, suppression moves the end from the credited
  threshold back to nominal. The sec 4.4 forecast is computed against that nominal end.
- Suppression can only lengthen a hold, never shorten one.

Stretch is unaffected.

### 4.7 Interaction with stall finish-short (owner 2026-11-19)

The latch lasts "for the remaining dwell", so a longer dwell keeps guard 1 relaxed for longer on a
stalled zone. Its own clear conditions are unchanged: a drop of more than 10 C, duty under 0.5, or a
segment change. Guards 2 and 7 and the Pico guards stay active.
**Recommendation: allow the extension, bounded by the witness caps.** The forecast uses the measured
stalled temperature, so it asks for the time the kiln actually needs. The preview adds "Kiln is
holding at 1205 C, below the 1222 C target; the extra time is at that temperature." This is exactly
the case the feature helps: a cone-10 kiln at full duty that cannot reach the top (Q3).

---

## 5. API and JSON

### 5.1 `GET /api/profile_exec` (OPEN, dashboard): new run-level object

The object is omitted until a firing has run since boot. Example:

```json
"witness": {
  "eligible": true, "reason": null,
  "zone": 1, "zone_mode": "coldest",
  "set": ["5", "6", "7"], "set_source": "builtin|target|user",
  "cones": [ {"f": 1.912, "state": 3, "bend": 1000},
             {"f": 0.846, "state": 2, "bend": 230},
             {"f": 0.401, "state": 0, "bend": 0} ],
  "peak_segment": 4, "added_min": 15, "seq": 2,
  "last_obs": {"uptime_s": 41230, "states": [3, 1, 0], "dt_c": 12.5}
}
```

- `reason` explains `eligible: false` (one of the sec 4.2 refusals) so the icon can tell the user why
  it is read-only.
- Temperatures stay in C on the wire; the page converts.
- Field caps go into `dashboard_json.c`'s buffer budget (WP4 measures it).

### 5.2 `POST /api/profile/live/witness` (ADMIN, one route for the URI handler cap)

Form body:

```
action=preview|apply  zone=<n>|coldest  cone=<label>  s=<g>,<f>,<u>  seq=<n>
gen=<live generation>         (apply only)
expect_dwell_min=<n>          (apply only)
```

- **preview** has no side effects. It returns
  `{ok, change, segment, target_c, dwell_old_min, dwell_new_min, end_shift_min, dt_c, capped,
  hold_c, finish_short, other_zones:[{zone, firing_f_end, guard_down}], seq, gen, note}`.
  `other_zones` warns when the extension pushes the hottest zone's guard cone to Down.
- **apply** recomputes everything server-side and never trusts preview numbers. If the recomputed
  `dwell_new_min` differs from `expect_dwell_min` by more than 1 min, it answers 409 "The estimate
  changed. Review again." Otherwise it forks if needed, runs the diff check and the commit core, and
  sets the credit suppression. It **always** records the observation, even when `change` is false
  ("record only").
- Refusals are `{"ok":false,"error":"..."}` with the sec 4.2 codes, the same shape as the other
  live-edit routes.
- `route_tier_table.h` gets an ADMIN row in the same change; `check_route_tier_coverage.ps1` and
  `check_uri_handler_cap.ps1` must pass.
- An admin who has `/live_profile` open at the same time gets the existing stale-generation 409 on
  their next save, which is the intended behaviour.

---

## 6. Web UI (`main_page.html` only)

- **Placement.** `#chartMeta` becomes a flex row: the axis note and legend on the left, and
  `<button id="witnessConeIcon" type="button" hidden aria-label="...">` holding an inline SVG on the
  right. It is visible while `witness` is present.
- **Icon.** About 56x40 px, three cones on a base line. Each cone is a two-part polyline whose upper
  part rotates by an angle taken from `bend` and `state`: 8 degrees upright (the self-supporting mount
  lean), about 90 degrees at Half, about 150 degrees Down with the tip at the base. Cone numbers sit
  beneath in small text, with `HALF` shown as ½ via the existing `hwConeLabel()`. A last observation
  is drawn as a small dot per cone, filled when it matches the prediction and hollow when it does not.
  The `aria-label` reads e.g. "Estimated cones: 5 down, 6 half, 7 upright". Colours come from theme
  variables only.
- **Dialog.** Use the existing popup overlay pattern (`#feasPopupOverlay`/`.pid-popup` with
  `kcModalStack`).
  - It has 4 segmented buttons per cone, a zone `<select>`, a firing-cone `<select>`, and
    Preview, Apply and Cancel.
  - Apply is disabled until a fresh preview with `change` true or "record only" exists. It opens
    `kcConfirm()` with the preview sentence.
  - Native `alert`/`confirm`/`prompt` are banned (`check_no_native_dialogs_in_ui.ps1`).
  - Every server string goes through `window.kcEscapeHtml` (`check_html_escape_helpers.ps1`).
  - Refusals are shown verbatim.
  - No bench or test wording (`check_no_bench_text_in_ui.ps1`).
- **Units.** Every temperature goes through `kcUnit.fmt(v, d, 'abs')`, and `dt_c` through `'delta'`.
  There is no temperature input in this dialog, only states and choices.
- **Auth.** The tap-to-record controls render only for `window.kcSessionRole === 'admin'`; others
  get the read-only panel. The server's ADMIN tier is the real gate; hiding the buttons is cosmetic,
  as with live edit.
- **The page gate is unaffected.** This is the dashboard page and adds no new page.
- **LCD: no change.** There is no new LCD screen (owner rule). The existing LCD "Keep?" decision
  page handles the working copy as it already does.

---

## 7. Persistence and logging

- **Witness record (RAM, PSRAM, in `s_exec`).** It holds the zone mode, the cone set and its
  source, `witness_seg`, `added_min`, `seq`, and the last 8 observations (uptime, states, dT, old and
  new dwell). It is reset at run start and stays readable after the run until the next start. An ESP
  reboot ends a firing anyway (`run_state.h`: there is no auto-resume across an ESP reboot), so RAM is
  enough.
- **Profile change.** It is persisted by the live-edit working copy (cfg) and its `live_edit_v1`
  record, as every live edit is. The end-of-firing prompt is unchanged, and the diff against the
  origin shows the longer hold.
- **Event log.** Add one new code, `EVENT_CODE_FIRING_WITNESS = 7` (source FIRING, the next free
  firing code), with `zone` set to the witness zone and `arg = (new_min << 16) | old_min`. The 16-char
  note carries the cone and states, e.g. `c6 3/1/0 dT+12`. It is written on every apply, including
  record-only applies. `tools/PcTools/src/kilnctrl/event_log_decoder.py` learns the code in the same
  change.
- **Firing trace (FTR2) and firing-history blob: unchanged in v1.** Both are versioned binary
  formats, and the event log already gives a durable per-firing audit trail.
- **Learning across firings: deferred (Q5).** The event-log records are enough to fit a per-kiln
  offset offline later. An automatic per-kiln offset would change what every future prediction
  shows, so it waits for several real firings with observations.

---

## 8. Safety

- **Never changes a temperature.** v1 writes only `dwell_min` on one segment. Every other field is
  checked equal byte for byte (`witness_candidate_diff_ok`), then checked again by the same HARD
  validator and window check as live edit, then validated again at executor pickup. Max temp
  enforcement stays server-side and unchanged.
- **Pico untouched.** There is no code path from this feature to any Pico parameter. `abs_max`,
  S1/S2 and every thermal guard are unchanged. No guard is disabled or relaxed. The only relaxation
  that lasts longer is the existing, bounded finish-short latch (sec 4.7, Q3).
- **Mode gate.** Relay and zone config writes are still refused (409) while running. This feature
  writes neither; it uses the sanctioned running-firing mutation path.
- **Auth.** ADMIN, the same tier as every live-edit route.
- **Bounded.** Each apply is capped, each firing is capped, and no apply ever shortens a hold.
- **Fuzzy PID strength stays 0.** Nothing here touches the controller.
- **Firmware update gate** (needs no profile running and all relays off): unaffected.
- **Estimate wording.** The UI always says "estimate" and states the cone type. The user's eyes are
  the authority; the model only converts what they see into minutes.

---

## 9. Simulation and test plan

### 9.1 Model: `test_witness_cone.c` (new host executable) plus `test_heatwork_estimator.c` additions

- `S_c` approximation against exact re-integration. Cases: ramps at 15/60/150 C/hr to the chart
  temperature of cones 010, 04, 6 and 10, then holds of 0, 15, 30 and 60 min, with dT from -20 to
  +50 C. The log error of `F_c(dT)` must be at most 0.05 (about 5 %) for |dT| <= 30 C. Record the
  measured error at 50 C.
- The state table against the chart. At each `HEATWORK_CHART_POINTS` moment (firing cone F = 1)
  for cones 010 to 10: the guard cone's state is at most Starting, and the guide cone is Down.
- Inference.
  - The interval maths uses **independently hand-computed pins**, worked out from E/lnA/R by hand
    and not by calling the function under test. This is the lesson of the dwell-credit DEFECT 1.
  - Empty intersections are refused. Out-of-order states are refused. |dT| > 50 C is refused.
  - A half-open interval uses its finite end.
- Extension.
  - At the start of a 10 min cone-6 hold (1222 C), with the estimate at Down, the firing cone is
    observed Starting. Hand-computed from the stated E, lnA and S: dT is about 12.3 C, k(1209.9 C)
    is about 1.53 per hour, the 10 nominal minutes give 0.255, the deficit is about 0.115, so the
    hold grows by about 5 min. The result must match within 1 min. Add a 0 min hold variant (about
    +15 min).
  - The deadband gives no change.
  - The per-apply cap and the per-firing cap each bind, and `capped` is set.
  - The result never goes below the current `dwell_min`.
  - An immediate repeat is a no-op.
  - A pre-peak observation targets the future peak segment.
  - Past the peak: refused. FAULTED: refused.
  - A peak segment with `dwell_min` 0 can be extended.
  - The `PROFILE_DWELL_MIN_MAX` clamp holds.
  - A finish-short or stalled hold temperature gives a longer extension than at target.
- `witness_candidate_diff_ok`: each other field of a segment, the segment count, the zone mask, the
  name and the on/off rules, changed one at a time, is rejected.

### 9.2 Live-edit core and route: `test_profiles_live_http.c` additions

- After the extraction, the existing 104 checks pass unchanged.
- A witness apply goes through `profiles_validate_candidate(HARD)`. The negtest skips that call and
  the test must fail.
- Window refusal; stale generation; a stale `expect_dwell_min` gives 409; the auto-fork creates the
  working copy and the pending record; a record-only apply writes no profile but logs the event.
- Pickup: a raised `dwell_min` while dwelling keeps `segment_elapsed_s` and `dwelling`. Add this to
  the pure `profile_executor_live_pickup` tests.
- Credit suppression: with `witness_seg` set, `total_spend_s` is 0 and the dwell ends at nominal.
  This goes in `test_profile_executor_prestart.c`, next to the existing dwell-credit pins.

### 9.3 Sim firings: `sim_witness.c`, built and run like the other sim executables

Use the three-node plant (`sim_plant` node model element / bulk load / sensor tip). The **load node
is the "true cones"**: integrate a second heat-work state on `load_c`, which no real installation
can see. The TC sees the sensor tip.

| Scenario | Setup | Pass |
|---|---|---|
| W1 matched | load_mass_mult 1, cone-6 schedule, 60 C/hr finish, 10 min hold | true firing cone Down at the end, the observation matches the estimate, no change proposed |
| W2 cold centre | load_mass_mult 2x and 4x | observation taken from the true state at the start of the hold; after the apply, true firing F at schedule end is in [1.0, 1.35] and the true guard cone is not Down |
| W3 repeated | as W2, observed again at 50 % and 90 % of the extended hold | total added time stays within the caps; the final F is in the same band; no apply shortens |
| W4 multi-zone cold centre | sim_kiln 3-zone coupled plant, middle zone 20 C cold | the default "coldest" zone is chosen; the hottest zone's guard F is reported in `other_zones` |
| W5 aged kiln | element power cut so the zone stalls 15 C short (finish-short path) | extension computed at the stalled temperature, caps bind, no guard-1 trip, the latch clears on the segment change |
| W6 contradictory or wrong cones | the user passes a cone set 2 cones off | refused by the 50 C plausibility rule |
| W7 factorial | load mass {1, 2, 3, 4}x, finish rate {30, 60, 150} C/hr, hold {0, 10, 30} min | at least 90 % of cells end with true firing F in [0.95, 1.4]; the distribution is recorded in the sim log; no cell exceeds max temp |

The sim drives `witness_cone.c` with the snapshots the executor would hand it. It applies the result
to its own schedule copy through `witness_candidate_diff_ok` and the same extension rules. The HTTP
layer is covered by 9.2, not here.

### 9.4 JS: `test_main_witness.js` (node, picked up by `check_page_js_tests.ps1`)

- Extract the real functions from `main_page.html` (the `test_main_heatwork.js` pattern).
- Icon: hidden when `witness` is absent; angles are monotonic in `bend`; ½ labels; the aria label
  text; observation dots filled versus hollow.
- Dialog: 4 states per cone; Apply disabled until a fresh preview exists; the preview sentence is
  converted by `kcUnit` (an F fake shows F values and a delta conversion for `dt_c`).
- An injected `<img onerror>` refusal string is shown escaped.
- A non-admin role renders the read-only panel with no Apply button.
- The request body shape matches sec 5.2.

### 9.5 Other checks and the JSON test

- `test_dashboard_json.c`: the `witness` object, including null and ineligible cases, and the
  buffer worst case.
- `test_event_log.c`: the new code round trip. PcTools pytest covers the decoder name.
- Checks that must stay green: route tier coverage, URI cap, no native dialogs, HTML escape helpers,
  no bench text, page JS tests, NVS key length (no new key is expected), and the stack budgets (the
  httpd handler uses the heap).

### 9.6 Negtests (all through `tools/negtest.ps1`, never by hand)

| Target | Mutation | Must fail |
|---|---|---|
| inference | flip the sign of dT | 9.1 hand pins |
| caps | remove the per-apply cap | 9.1 cap case, W3 |
| never-shorter | allow new < old | 9.1, 9.2 |
| diff check | let `target_c` through | 9.1 diff case |
| commit core | skip HARD validation in the witness path | 9.2 |
| staleness | ignore `expect_dwell_min` | 9.2 |
| credit suppression | drop the `witness_seg` test | 9.2 prestart pin, W2 band |
| state table | swap 0.5 and 0.8 | 9.1 chart-consistency case |
| JS escape | bypass `kcEscapeHtml` | 9.4 |
| JSON | omit `witness` when present | 9.5 |

---

## 10. Work packages

Each work package is sized for one Sonnet implementer. They land on dev in order, except where noted.

| WP | Content | Depends | Acceptance |
|---|---|---|---|
| **WP1 Model core** | `S_c` accumulator in `heatwork_estimator`; new pure `witness_cone.c/.h` (state table, bend, inference, forecast, extension solve, bounds, `witness_candidate_diff_ok`); `build_host_tests.ps1` entry | none | 9.1 passes; negtests for inference sign, caps, never-shorter, diff check and state table all fail as expected; the Orton footnote position is recorded in the header |
| **WP2 Sim validation** | `sim_witness.c` scenarios W1 to W7 and their run hook | WP1 | the 9.3 table passes; the W7 distribution is committed under the sim log convention; if W7 misses the 90 % target, stop and report before WP4 (thresholds or approach to revisit) |
| **WP3 Live-edit core extraction** | `profiles_live_fork_current()` and `profiles_live_commit_candidate()` pulled out of the two handlers, no behaviour change | none (parallel with WP1/2) | the existing `test_profiles_live_http.c` 104 checks pass; new direct core tests; the edit route's responses are byte-identical |
| **WP4 Executor, status, JSON, event** | witness record in `s_exec`, `witness_seg` credit suppression, status fill, `/api/profile_exec` `witness`, `EVENT_CODE_FIRING_WITNESS` with the decoder update | WP1, WP2 green | 9.2 credit pin, 9.5; target build size and stack budgets green; internal RAM not touched (PSRAM only) |
| **WP5 HTTP route** | `POST /api/profile/live/witness` preview/apply on the WP3 core; route tier row | WP3, WP4 | 9.2; URI cap and route tier checks; staleness and HARD negtests |
| **WP6 Web UI** | icon and dialog in `main_page.html`; `test_main_witness.js` | WP5 (wire shape) | 9.4; the UI checks in 9.5; a visual pass in the headless web sweep at 360 px and 480 px widths with no wrap under the graph |
| **WP7 (optional) Tooling** | a PcTools MCP tool `profile_live_witness(preview\|apply)`; a bench case row (WEB-WIT-01, read-only icon) | WP5 | pytest; no hardware run without the owner |
| **Deferred** | learned per-kiln offset (Q5); shortening (Q1); other cone types | owner | — |

Bench verification, once owner-approved, needs a real cone firing with a witness set at the spy
hole. A cone-6 or cone-10 firing on the kiln: record the predictions, observations and
applies, and the final cones on unloading.

---

## 11. Open questions for the owner (each with a recommendation)

1. **Cones ahead of the estimate: should the firing end sooner?** Recommendation: not in v1. Show
   "Cones are ahead of the estimate. The hold is not shortened." and add a one-tap "End hold now"
   later. It is the same mechanism (`dwell_min` set to the elapsed time, which completes on the next
   tick, as live edit already allows), behind its own confirm. A user who wants it now can use Edit
   firing.
2. **Caps.** Recommendation: at most 60 min per apply and 120 min per firing, with a 3-min deadband.
3. **Extend while finish-short is latched (stalled aged kiln)?** Recommendation: yes, within the
   caps, forecast at the measured stalled temperature, with the preview stating the stall. This
   lengthens the bounded latch by at most the cap; its clear conditions and all other guards are
   unchanged.
4. **Default witness zone.** Recommendation: coldest by heat work among heating zones, with any
   active zone selectable, including a monitor-only TC placed beside the cones.
5. **Learning a per-kiln offset across firings.** Recommendation: defer. v1 logs every observation
   in the event log. Revisit after 3 or more real firings with observations, and then apply the
   offset to the *prediction display* only, never automatically to the schedule.
6. **Cone types.** Recommendation: self-supporting only in v1, labelled as such. Large cones or bars
   only if you use them.
7. **Remember the chosen cone set and zone per profile?** Recommendation: not in v1, because it
   needs a profile format bump. Builtins already carry their cone. Revisit with Q5.
