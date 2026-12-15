# target_c audit (WITNESS_CONE_PLAN.md sec 4.8, WP6a)

Every read of the shared `s_exec.target_c` / `ex->target_c` / `snap->target_c` in `firmware/KilnFW/App/drivers/`
(writes listed for completeness), each classified. Line numbers are at the WP6a commit.

Classes:
- **shared on purpose**: the shared schedule value is correct and stays (no trim applies).
- **via resolver (WP6a)**: reads `zone_commanded_setpoint_c(z, zi)` (own setpoint = shared or capped value + `trim_applied_c`); done.
- **WP6b**: must move to the own setpoint (or to `min(shared target, own setpoint)`); NOT done in WP6a. Until WP6b, trims
  are only creatable by later work packages, and every zero-trim firing is bit-identical.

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

## WP6b (not done here)

| Site | Plan item (4.8) |
|---|---|
| `profile_executor_ramp_assist.c:394` `ramp_assist_dwell_target_reached()` | arrival / `target_reached`: min(shared target, own setpoint) per zone |
| `profile_executor_ramp_assist.c:415` `ramp_assist_zones_above_band()` (too-hot dwell restart) | each zone against its own setpoint |
| `profile_executor_ramp_assist.c:596-660` `arrival_gate_tick()` (`target_c = segment target`, finish-short latch `z->actual_c < target_c - band_c`) | arrival gate and finish-short reference: min(shared target, own setpoint) |
| `profile_executor.c:433` `firing_stats_zone_tick(..., s_exec.target_c, ...)` | firing-stats error |
| adaptive-tune error (`adaptive_tune.c` consumers fed the shared target) | adaptive-tune error |
| `profile_executor_firing_stats.c:1037` `b->snap.target_c` and `run_state.c:389/473` | status/snapshot target (zone card "1228 C (+6)") |
| `profile_executor_status.c:534` `out->target_c`, `:664` lag direction | status setpoint; per-zone own setpoint is a new field |
| `dashboard_exec_http.c:281,481`, `telemetry_format.c:53,67` (`st->target_c`, telemetry error `actual - target`) | status JSON and telemetry error: own setpoint beside the shared |
| `bridge/uart_bridge_ext_control.c:405` | PC link target (shared stays) |
| `safety/safety_link_frames.c:733` `z->setpoint_c = pstat->target_c` | Pico link: each zone record carries its own setpoint (sec 8); Pico S2 host test |

Until WP6b lands the Pico still receives the shared target for every zone, so a positive trim above the Pico's S2
margin is not yet visible to it; no trim can be created before WP6b's sibling packages, so there is no live exposure.
