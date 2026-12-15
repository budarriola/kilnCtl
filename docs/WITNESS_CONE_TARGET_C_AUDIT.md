# target_c audit (WITNESS_CONE_PLAN.md sec 4.8, WP6a)

Every read of the shared `s_exec.target_c` / `ex->target_c` / `snap->target_c` in `firmware/KilnFW/App/drivers/`
(writes listed for completeness), each classified. Line numbers are at the WP6a commit.

Classes:
- **shared on purpose**: the shared schedule value is correct and stays (no trim applies).
- **via resolver (WP6a)**: reads `zone_commanded_setpoint_c(z, zi)` (own setpoint = shared or capped value + `trim_applied_c`); done.
- **WP6b**: moved to min / max / own by WP6b (section below).

## Resolver and control (WP6a, done)

| Site | What | Class |
|---|---|---|
| `profile_executor_pid_tick.c` `zone_base_setpoint_c()` | shared target, or `effective_target_c` when the zone has an approach cap | shared on purpose (base) |
| `profile_executor_pid_tick.c` `zone_commanded_setpoint_c()` | base + `trim_applied_c` | via resolver |
| `profile_executor_pid_tick.c` pid_update_terms, feedforward, taper, cooling-limited diag, fuzzy gain error | all read `zone_commanded_setpoint_c()` | via resolver |
| `profile_executor.c` bang-bang branch (`setpoint_c = zone_commanded_setpoint_c`) | | via resolver |
| `profile_executor.c` C3 `zone_refresh_ff_model_at(zi, zone_commanded_setpoint_c)` | K/tau at the own setpoint | via resolver |
| `profile_executor_feedforward.c` `solve_hold_for_zone()` | coupled hold solve takes a per-zone setpoint array (`zone_coupling_solve_hold_sp`) | via resolver |
| `profile_executor_feedforward.c` neighbour deviation term | each neighbour against its own setpoint | via resolver |
| `profile_executor_feedforward.c` seed (`seed_bumpless_with_ff()`, `setpoint_c = zone_commanded_setpoint_c`) | | via resolver |
| `profile_executor.c:1091` ramp-lock band: `(s_exec.target_c + trim_applied_c) - actual_c > band` | plan 4.8: each zone's band is measured against its own setpoint (the shared schedule still advances; a deep negative trim must not freeze the peak dwell clock). Mirror `lock_lagging_mask()` updated |
| Guard input `.setpoint_c` (`profile_executor.c` ~1950) | feeds guard 1 (rise demand), guard 2 (overshoot exemption) and guard 4 (drift): now `zone_commanded_setpoint_c()` (moved from WP6b by ruling) |
| E3h `at_snapshot` setpoint | reads `zone_commanded_setpoint_c(z, zi)` | via resolver |

## Shared on purpose (unchanged)

| Site | Why |
|---|---|
| `profile_executor.c:1260-1330` segment stepping, `profile_executor_run.c:1375` seed | the shared schedule itself (writes) |
| `profile_executor.c:1425-1426` `fs_target_min_c/max_c` | schedule envelope |
| `profile_executor.c:1481` `behind_schedule_now` (dwell credit) | the shared schedule. Credit does accrue during the dwell (`ramp_assist_credit_should_accrue` is kind-only), so a trimmed zone can earn credit while dwelling; WP7's credit suppression covers it |
| `profile_executor.c:1528-1541` approach-cap `effective_target_c` update | tracks the shared target (the base); the trim is added after |
| `profile_executor.c:1905` `z->effective_target_c != s_exec.target_c` (relay still_approaching) | cap bookkeeping, not a trim consumer |
| `profile_executor.c:2232,2249` history pack | records the shared schedule |
| `profile_executor_ramp_assist.c:543-565, 596-660` arrival-gate plan/lower bound | use `seg->target_c` / the profile, not `s_exec.target_c` (the arrival gate itself is WP6b below) |
| `profile_executor_run.c`, `profile_executor_start.c`, `profile_feasibility.c` `seg->target_c` | profile/segment values, plan time |

## WP6b (done)

Reference helpers (`profile_executor_ramp_assist.c`, declared in `profile_executor_internal.h`): `exec_zone_arrival_ref_c` =
min(shared, own) = shared + min(trim, 0); `exec_zone_hot_ref_c` = max(shared, own) = shared + max(trim, 0);
`exec_zone_own_ref_c` = shared + trim. All equal the shared value exactly for a zero trim.

| Site | Now uses |
|---|---|
| `ramp_assist_dwell_target_reached()` | min(shared, own): a +trim never delays dwell start; a -trim zone at its own setpoint counts as arrived |
| `ramp_assist_zones_above_band()` (too-hot restart) | max(shared, own): a +trim zone held at its own setpoint is not too hot; a -trim never makes a zone look above band (the plan row says "own"; this applies the lock principle to both signs) |
| `arrival_gate_tick()` wait, shortfall, both finish-short latch sites | min(shared, own) of the segment target; `arrival_finish_short_corroborated()` judges each peer against its own min(shared, own) |
| `behind_schedule_now` (dwell credit) | min(shared, own): a -trim zone sitting at its own setpoint is not "behind schedule" |
| `firing_stats_zone_tick()` error | shared + trim (error against what the zone is commanded) |
| adaptive tune | no shared-target consumer exists (`adaptive_tune_zone_tick()` takes no target) |
| status `profile_exec_zone_status_t.own_setpoint_c` (new) | shared + trim; the Pico link reads it |
| `safety_link_frames.c` zone `setpoint_c` | `own_setpoint_c`; same field and meaning: no kilnlink bump, no Pico firmware change |
| `dashboard_exec_http.c`, `telemetry_format.c`, `run_state.c`, firing-stats snapshot target, status lag direction | NOT done: JSON / zone-card display is WP7 (JSON) and WP9 (UI); `own_setpoint_c` is in the status struct for them |

Pico S2 already takes the max of the zone setpoints (`context_reduce_zones()`); `test_snapshots.c` pins unequal setpoints
(a +25 C trim moves the threshold input by exactly 25 C).
