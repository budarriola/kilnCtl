# Witness cones on the web dashboard: plan

Status 2026-12-13: **plan only, nothing built.** Owner answers of 2026-12-13 are folded in (sec 11);
one question is open (Q10). Branch point: origin/dev `6a767abe7`. Paths below are under
`firmware/KilnFW/App/` unless they start with `tools/` or `docs/`.

Owner request, paraphrased:

> Do we have any heat-work offset controls anywhere? Put an icon of a 3-cone set just below the
> graph on the right. The icon shows what the program thinks the cones look like. The user taps it,
> sets which cones are bent (as seen through the spy hole), confirms, and the profile is altered to
> allow more time for the centre of the kiln to reach temperature.

Interpretation: standard Orton witness sets, each a guide cone (one below), the firing cone and a
guard cone (one above). The user places one set, or up to one per zone, and names the zone each set
sits beside. The icon draws the firmware's **predicted** bend of each cone from accumulated heat work
at that zone. The user records the **observed** bend. The peak hold of the running firing is then
lengthened or shortened (owner 2026-12-13) so every set's firing cone comes down and no guard cone
does (sec 4.4), through the existing live-edit path, behind a preview and a confirm. Each confirmed
observation also updates a stored per-zone offset at once, which the current and later predictions
use (sec 7.1).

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
   offset in use and recorded observations, and "Sign in as admin to record cones".
4. An admin tap opens the observation step: one tab per set (ticked once observed this firing), per
   cone a 4-way choice (Upright / Starting / Half / Down, each with a small cone drawing, the
   prediction marked), a "Change sets" link back to setup, and **Preview**. The user records any or
   all sets. The server computes the change and the dialog shows it verbatim, e.g.
   "Zone 2's cones are 12 C behind the estimate. Peak hold (segment 4, 1222 C): 10 min -> 25 min.
   The firing ends about 15 min later. Learned offset for zone 2: +4 C -> +7 C.",
   "All sets are ahead of the estimate. Peak hold: 30 min -> 18 min. Observe again before the hold
   ends.", "Zone 2 needs 25 more min, but zone 1's guard cone would go down after 12 min. Peak hold
   +12 min only.", or "Cones match the estimate. No change."
5. **Apply** opens the shared in-page confirm (`kcConfirm`) repeating the exact sentence. If the
   learned-offset update goes past a soft limit (sec 7.1), a second confirm names it ("Change the
   learned offset for zone 2 by +9 C, more than the usual 3 C?"); declining applies the change with
   the update held to 3 C. The server recomputes, refuses if the answer moved (sec 5.2), applies
   through the live-edit core (sec 4.5), updates the offset and logs the observation. The executor
   picks the change up on its next tick.
6. The icon then shows the last observation per set (a dot per cone) and the net minutes changed. The
   user may observe again; each observation is computed afresh and bounded (sec 4).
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
- **Firing cone, every profile (owner, builtin rated cone names ignored):** the cone whose chart
  temperature is **closest** to the peak target, read at the peak segment's ramp rate (interpolated in
  log rate between Orton's 27/108/270 F/hr columns, clamped to that range), so a slow finish is not
  mapped one cone low. This replaces the estimator's "hottest at or below on the 108 column" rule for
  the witness only; the zone card bar is unchanged. A live edit that changes the peak target or rate
  recomputes the set; the panel then says "Cones changed to 5, 6, 7 after the schedule edit".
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
- **Preview/apply** (httpd task, outside `s_exec.lock`, on a snapshot): inference, forecast in 60 s
  float steps (at most about 1500 exp per zone forecast), solve. Buffers on the heap (PSRAM), never on
  the 8 KB httpd stack.
- **Browser:** drawing and form handling only.

---

## 4. Correction rules

One pure module, `drivers/control/witness_cone.c/.h` (no FreeRTOS, no I/O), host-tested whole.

### 4.1 Inputs

Observed states per observed set, each set zone's snapshot (`F_c`, `S_c`, 3 cones), every heating
zone's `F` and `S` for the guard cone (sec 4.4 guard cap), the running profile, segment index,
dwelling flag, elapsed time in the segment, each set zone's recent mean (mean of the filled
`settle_ring` buckets, current reading if none), the finish-short latch, the witness record (sets,
controlling set, each set's offset in use), and the learned offsets.

### 4.2 Refusals, checked first, shown verbatim

| Condition | Code | Message (draft) |
|---|---|---|
| Not RUNNING/PAUSED (incl. FAULTED, DONE) | 409 | "No firing is running." |
| No set placed | 409 | "Choose where the cones sit first." |
| An observed set's zone faulted or inactive | 409 | "Zone N has no valid reading. Record the other sets or change sets." |
| Past the peak hold (segment index > peak index) | 409 | "The peak hold has finished. Use Edit firing to change the schedule." |
| An observed set's zone more than 100 C below the peak target (Orton: the last 100 C sets the cone) | 409 (preview still answers) | "Too early to judge. Observe again nearer the top." |
| States out of order (a hotter cone more bent than a cooler one) | 400 | "A cone cannot be more bent than the cone below it. Check the order." |
| No dT fits all 3 observations | 400 | "These cone positions contradict each other. Check the cone numbers." |
| \|dT\| > 50 C (hard limit, also the learned-offset ceiling) | 400 | "The cones differ from the estimate by more than 50 C. Check the cone numbers and zone." |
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
offset from the raw TC estimate, so the learned offset (sec 7.1) is never counted twice. Each set's
**offset in use** is its latest dT this firing, or the zone's learned offset before its first
observation; predictions, forecasts and guard caps use it.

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
  - `r_cap` = min over **all** sets (offset in use) and all heating zones (own TC, unshifted, Q8
    decided) of the `r` at which the guard cone's `F_end` reaches 1. Pinning never relaxes the caps.
  - with `r_now` the remaining hold as scheduled: a lengthening (`r_need > r_now`) goes to
    min(`r_need`, max(`r_cap`, `r_now`)); a shortening (`r_need < r_now`) goes to `r_need`. The cap
    limits added time only (owner Q8: "cap extensions"); it never cuts the scheduled hold by itself.
    New `dwell_min` = elapsed minutes + new remaining, rounded up (a shortening errs long).
  - So the set furthest behind drives a lengthening, the set furthest ahead caps it, and a shortening
    happens only when every driving set is ahead. With more than one set placed and none pinned, a
    shortening also needs every placed set observed this firing ("Observe zone 3's cones before
    shortening").
  - When `r_need > r_cap` the preview names both: "Zone 2 needs 25 more min, but zone 1's guard cone
    would go down after 12 min." Unpinned sets that will end short are named too.
- **Bounds** (pure code, repeated in the diff check, sec 4.5):
  - deadband: a change under 3 min is "no change";
  - per correction: at most 60 min either way (owner);
  - per firing: at most 120 min added in total (owner); a later shortening does not refund it;
  - **shorten at most half of the remaining hold per correction**, so one misread cannot end the hold;
    a second observation can finish it (same idea as dwell credit's 50 % cap);
  - never below the elapsed minutes: the dwell then completes on the next tick and the schedule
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

### 4.8 Per-zone setpoint trim: not in v1 (Q10)

When one set is behind and the others are on track, raising only that zone's setpoint a few degrees
would even out heat work instead of lengthening the hold for every zone. It is the better lever
physically, but not for v1:
- There is nothing to edit. A profile has one shared `target_c` per segment and no per-zone offset, so
  a trim needs a profile format bump and an executor change to per-zone setpoints, and the live-edit
  core cannot carry it today. Zone-config writes are refused while running (owner 2026-09-25).
- Zones are coupled: a trimmed zone heats its neighbours, which can push their guard cones down, and
  it interacts with ramp lock, guard 1 and the cross-zone delta guard. Our coupling identification is
  weak on the bench (4 W fixture), so the sizing would be guesswork until real multi-set firings exist.
- v1 multi-set observations and per-zone learned offsets record exactly the imbalance a trim would
  correct, so they give the data to design it.

Later design sketch: a bounded per-zone trim (at most +10 C, never above the kiln max temp, HARD
validated) on the peak segment only, through the same core, preview and confirm. Sim cases then:
3-zone coupled `sim_kiln` with the middle zone 15 C cold, trim versus hold extension compared on hot
zones' true guard F and total firing time; a trim that drives a neighbour's guard cone down must be
capped; a trim near the kiln max refused; cross-zone delta and guard 1 never trip.

---

## 5. API and JSON

### 5.1 `GET /api/profile_exec` (OPEN): run-level `witness` object

Omitted until a firing has run since boot. Example:

```json
"witness": {
  "eligible": true, "reason": null,
  "zones_ok": [0, 1, 2], "control": null,
  "cone_set": ["5", "6", "7"],
  "peak_segment": 4, "net_min": 15, "added_min": 15, "seq": 2,
  "sets": [
    {"zone": 1, "ok": true, "offset_c": 12.5, "offset_src": "obs",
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
- `reason` (run level or per set) names any sec 4.2 refusal so the icon can say why it is read-only.
- Temperatures in C on the wire. Field caps go into `dashboard_json.c`'s buffer budget (WP5 measures).

### 5.2 `POST /api/profile/live/witness` (ADMIN, one route for the URI cap)

```
action=setup          zones=<n>[,<n>...]  control=all|<n>                        bumps seq
action=preview        obs=<zone>:<g>,<f>,<u>[;...]  seq=<n>
action=apply          obs=...  seq=<n>  gen=<n>  expect_dwell_min=<n>  learn_big=0|1
action=learn_undo     zone=<n>
action=reset_learned  zone=<n>|all
```

- **setup** stores the sets and the controlling choice in the witness record (RAM). Changing them
  later is allowed and bumps `seq`, so open previews go stale. There is no cone parameter (sec 3.4).
- **preview** has no side effects. Returns `{ok, change, direction, segment, target_c, dwell_old_min,
  dwell_new_min, end_shift_min, driving_zone, limited_by, capping_zone, hold_c, finish_short,
  sets:[{zone, dt_c, weight, guard_f_end, firing_f_end, learn_from_c, learn_to_c, learn_big}],
  seq, gen, note}`. `learn_big` per set says the full update passes a soft limit (sec 7.1).
- **apply** recomputes and never trusts preview numbers; a recomputed `dwell_new_min` more than 1 min
  from `expect_dwell_min` is 409 "The estimate changed. Review again." `learn_big=1` (sent only after
  the second confirm) lets the learned offsets pass the soft limits; otherwise they are held to them.
  It records the observations and updates the learned offsets every time, change or not.
- **learn_undo** restores a zone's learned offset to its value before the last update (one level).
  **reset_learned** clears it. Both take effect at once for sets not yet observed this firing.
- Refusals are `{"ok":false,"error":"..."}` like the other live-edit routes.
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
  with `bend`/`state`: 8 degrees upright (mount lean), about 90 at Half, about 160 at Down. Cone
  numbers appear once in the dialog via `hwConeLabel()`, not under each group. No set placed: one
  neutral group and "?". Last observation: a dot per cone, filled when it matched the prediction.
  `aria-label` e.g. "Estimated cones 5, 6, 7. Zone 2: down, half, upright. Zone 3: down, starting,
  upright". Below 400 px width the button moves to its own line under the legend. Theme variables
  only.
- **Dialog.** The existing popup pattern (`#feasPopupOverlay` / `.pid-popup` with `kcModalStack`).
  Setup step (zone tick boxes with none preselected, the fixed cone numbers, per zone the learned
  offset with Undo and Reset links that open `kcConfirm`, the "Hold time follows" choice);
  observation step (one tab per set; per cone a row of 4 buttons, each a cone drawing plus Upright /
  Starting / Half / Down; fits 360 px); Preview, Apply, Cancel. Apply is enabled only by a fresh
  preview; it opens `kcConfirm()` with the preview sentence, then the soft-limit confirm when
  `learn_big` (sec 2 step 5). Ramp-time observations show "counts half for learning (taken while
  heating)". A refusal is shown verbatim and clears the preview.
- Rules that apply: no native dialogs (`check_no_native_dialogs_in_ui.ps1`), every server string
  through `window.kcEscapeHtml` (`check_html_escape_helpers.ps1`), no bench text
  (`check_no_bench_text_in_ui.ps1`).
- **Units.** Temperatures via `kcUnit.fmt(v, d, 'abs')`, `dt_c` via `'delta'`. No temperature inputs.
- **Auth.** Setup and record controls render only for `window.kcSessionRole === 'admin'`; the server's
  ADMIN tier is the real gate.
- **LCD: no change** (owner rule).

---

## 7. Persistence and logging

- **Witness record** (in `s_exec`, PSRAM): cone set, controlling choice, per set (zone, offset in
  use and its source, last 8 observations: uptime, states, dT, phase), `witness_seg`, `net_min`,
  `added_min`, `seq`, last 8 applies (old and new dwell). Reset at run start, readable after the run until the next start. An ESP
  reboot ends a firing (`run_state.h`: no auto-resume across an ESP reboot), so RAM is enough.
- **Profile change:** the live-edit working copy and its `live_edit_v1` record, as every live edit.
- **Event log:** `EVENT_CODE_FIRING_WITNESS = 7` (next free firing code), one per observed set per
  apply, `zone` = set zone, `arg = (new_min << 16) | old_min`, note e.g. `c6 3/1/0 dT+12`,
  record-only included. `EVENT_CODE_FIRING_WITNESS_LEARN = 8` per learned-offset change (update, undo,
  reset): `arg` = new offset in 0.1 C, note e.g. `z2 +3.0 n5`, `z2 +9.0 big` or `z2 undo`.
  `tools/PcTools/src/kilnctrl/event_log_decoder.py` learns both.
- **Firing trace and firing-history blob: unchanged.** The event log is the per-firing audit trail.

### 7.1 Learned offset (owner 2026-12-13: learn in v1)

- **What:** per zone `z` (owner: per zone), an offset `L_z` in C (positive: cones behind the TC
  estimate), a count `n_z` of observations that taught it, and the previous value for one-level undo.
- **Use:** a set never observed this firing predicts `F_c(L_z)`; the panel says "includes learned
  offset +6 C (5 observations)". After an observation the set uses its own dT (sec 4.3). Predictions
  only: **the schedule is never changed without an observation and a confirm.**
- **Update as the firing goes (owner):** every confirmed apply (record-only included) above the 100 C
  gate updates `L_z` of each observed set at once and persists it. Proposed step = `D - L_z` (the full
  gap to this observation's total dT `D`), held to the **soft limits**: at most 3 C per update
  (1.5 C for a ramp-time observation, lag-biased, sec 4.3) and `|L_z| <= 25 C`. Passing a soft limit
  needs the extra confirm naming the size (`learn_big=1`); the **hard limit** `|L_z| <= 50 C` is
  never passed. A half-open interval only moves `L_z` when `L_z` lies outside it, and then to the
  bound. `n_z += 1`.
- **Misread protection inside that frame:** the contradiction and out-of-order refusals and the 50 C
  plausibility refusal (sec 4.2) learn nothing; the 3 C soft step means a misread moves the offset
  little unless the user confirms a big step; the preview shows each set's step, weight and
  "far from 5 earlier observations" when `|D - L_z| > 15 C` and `n_z >= 2`, where the big-step confirm
  defaults to No; one-level Undo recovers a misread noticed later.
- **Invalidation:** a change to a zone's thermocouple mask, TC type or calibration offset clears that
  zone's `L_z` (the offset partly learned the old calibration; keeping it would double-correct).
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

- **Never changes a temperature.** Only one segment's `dwell_min`; every other byte checked equal,
  then the same HARD validator and window check as live edit, then executor pickup re-validation. Max
  temp enforcement unchanged and server-side.
- **Pico untouched.** No path to any Pico parameter; `abs_max`, S1/S2 and every guard unchanged. The
  only relaxation that can last longer is the existing finish-short latch, by at most the caps.
- **Over-fire** is bounded by the 60/120 min caps and the guard cap (no set's and no heating zone's
  guard cone forecast down).
- **Under-fire** from a shortening is bounded by the colder-end inference, the half-of-remaining cap,
  the elapsed floor and the all-sets-ahead rule; later segments, including controlled cooling, always
  run.
- **Learned offset** moves predictions only, 3 C per update and 25 C in total unless the user confirms
  more, never past 50 C, and never changes a schedule by itself.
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
- Cone set: closest-cone pins (exact chart value, midway, slow and fast final ramps, out of range,
  recompute after a peak edit). For the owner's information only, WP1 also writes a table of builtins
  whose rated name differs from the computed cone (not a test).
- Learning rule: hand pins for the full-gap step, the 3 C soft step (1.5 C ramp), the 25 C soft total,
  `learn_big` passing both, the 50 C hard limit never passed even with `learn_big`, half-open bound
  rule, "far from" flag only from `n >= 2`, undo restores the previous value, refusals learn nothing,
  calibration change clears the zone.
- Multi-set rule: `r_need` is the max over driving sets, `r_cap` the min over all sets and heating
  zones; the cap never cuts the scheduled hold; shortening refused while any placed set is unobserved
  or any driving set is behind; pinning changes `r_need` only; an unobserved set never drives; a
  faulted set neither drives nor caps.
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
  event and updates the offset; window refusal; stale generation; stale `expect_dwell_min` 409; setup
  bumps `seq` and stales a preview; no-set 409; `learn_big=0` holds the step to 3 C; undo and reset.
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
| W4 multi-zone, one set | `sim_kiln` 3-zone coupled plant, middle zone 20 C cold, set at the middle | guard cap binds for the hot zones; hot-zone true guard F < 1.0 |
| W4b multi-set | as W4 with a set at each zone, all observed | the middle set drives, a hot set caps; every set's true guard F < 1.0; where feasible every firing F >= 0.95, else the preview named the conflict |
| W4c multi-set shorten | all zones 10 C hot (TC reads low); one set left unobserved, then observed | no shortening until every set is observed and ahead; criterion met at every set |
| W4d pinned | as W4b, top set pinned | hold follows the top set; caps from all sets still hold; the middle set is reported as ending short |
| W5 aged kiln | element power cut so the zone stalls 15 C short (finish-short path) | correction computed at the stalled temperature, caps bind, no guard-1 trip, latch clears on segment change |
| W6 wrong cones | cone set 2 cones off | refused by the 50 C rule |
| W7 factorial | load mass {1, 2, 3, 4}x, finish rate {30, 60, 150} C/hr, hold {0, 10, 30} min, observation in ramp and in hold | at least 90 % of cells meet the criterion; distribution in the sim log |
| W8 cones ahead | TC reads 15 C low (calibration error), 30 min hold | hold shortened in at most two corrections, criterion met, cooling segment still runs |
| W9 misread | observer reports the firing cone Down while true state is Half | one correction cuts at most half the remaining hold; a following true observation restores the criterion |
| W10 threshold error | observer uses Starting/Half thresholds shifted by 0.15 F | at least 80 % of W7 cells still meet the criterion; no true guard F >= 1.0 |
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
appears only for `learn_big` and declining sends `learn_big=0`; Apply disabled until a fresh preview;
preview
sentence through `kcUnit` (F fake converts values and `dt_c` as a delta); an `<img onerror>` refusal
shown escaped; non-admin gets the read-only panel with no setup or Apply; request bodies match 5.2.

### 9.5 Other

- `test_dashboard_json.c`: `witness` present, no set, one and three sets, ineligible set, buffer
  worst case (three sets with 8 observations each).
- `test_event_log.c`: codes 7 and 8 round trip; PcTools pytest for the decoder names.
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
| state table | swap 0.5 and 0.8 | 9.1 chart case |
| learning soft step | ignore `learn_big=0` (full step always) | 9.1 learning pins, 9.2, W12 |
| learning hard limit | allow \|L\| > 50 with `learn_big` | 9.1 learning pins |
| calibration clear | keep `L` across a calibration change | 9.1 learning pins |
| backup | omit `witness_offsets` from export | 9.5 round trip |
| JS escape | bypass `kcEscapeHtml` | 9.4 |

---

## 10. Work packages

One Sonnet implementer each, landed on dev in order unless noted.

| WP | Content | Depends | Acceptance |
|---|---|---|---|
| **WP1 Estimator + states + inference + cone set** | `S_c` in `heatwork_accumulate()`; `witness_cone.c/.h` state table, `bend`, monotone clamp, closest-cone set, inference; `build_host_tests.ps1` entry | none | 9.1 estimator, state, cone-set, hold-rate record and inference items; negtests inference sign, shorten inference, state table |
| **WP2a Correction solve** | per-set forecast, multi-set decision rule, lengthen and shorten, all bounds incl. guard cap, `witness_candidate_diff_ok` | WP1 | 9.1 correction and multi-set items; negtests for caps, floor, guard cap, diff check, multi-set |
| **WP2b Learning rule** | pure learned-offset step: soft and hard limits, `learn_big`, half-open rule, undo | WP1 (parallel with WP2a) | 9.1 learning pins; learning negtests |
| **WP3 Sim** | `sim_witness.c` W1 to W13 incl. W4b-d and W11b | WP2a, WP2b | 9.3 passes; distribution committed in the sim log; a miss stops the work and is reported before WP5 (dT decay, thresholds or learning steps revisited) |
| **WP4 Core move** | `ui_edit_firing_apply.c` -> `drivers/http/live_edit_apply.c` with renames; LCD page and test follow | none (parallel) | moved test passes unchanged; target build green |
| **WP5 Executor, status, JSON, events** | witness record with sets, `witness_seg` suppression, status fill, `witness` JSON, event codes 7 and 8 + decoder | WP2a, WP3 green | 9.2 credit pin and pickup tests, 9.5; size and stack budgets; no internal-RAM growth |
| **WP6 Learned-offset store** | cfg file, write per change via flash worker, undo slot, calibration-change clear, factory-reset list, backup export/import | WP2b, WP5 | 9.5 store and backup items; backup and calibration-clear negtests |
| **WP7 HTTP route** | `POST /api/profile/live/witness` setup/preview/apply/learn_undo/reset_learned on the WP4 core; route tier row | WP4, WP6 | 9.2; URI cap and tier checks; staleness, HARD, record-only, zone-gate, soft-step negtests |
| **WP8 Web UI** | multi-set icon, setup and observation dialog, soft-limit confirm, end-prompt line; `test_main_witness.js` | WP7 | 9.4 and the UI checks; headless web sweep at 360 and 480 px with 1 and 3 sets, no clipping under the graph |
| **WP9 (optional) Tooling** | PcTools MCP `profile_live_witness(setup\|preview\|apply\|learn_undo\|reset_learned)`; bench case WEB-WIT-01 (read-only icon) | WP7 | pytest; no hardware without the owner |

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
   an extra confirm naming the size; 50 C is the hard limit (sec 7.1).
6. Self-supporting cones only.
7. Fixed set: one guide, the firing cone, one guard; the firing cone is always the closest cone to
   the peak target at the peak ramp rate, builtin rated names ignored (sec 3.4).
8. Lengthenings are capped so no set's and no heating zone's guard cone is forecast down.
9. Learned offset per zone. Up to one set per zone; the hold follows all sets by the sec 4.4 rule,
   or one set the user pins.

Open:

10. **Per-zone setpoint trim (sec 4.8): v1 or later?** Options: (a) later, designed from v1's
    multi-set observations and per-zone offsets; (b) v1, adding a per-zone peak offset to the profile
    format and a per-zone setpoint path in the executor. **Recommendation: (a) later.** It needs a
    profile format bump, an executor change and a decision against the running-firing zone-write
    gate, and its coupling effects cannot be sized on the 4 W bench; v1's hold rule with the guard cap
    already keeps hot zones safe.
