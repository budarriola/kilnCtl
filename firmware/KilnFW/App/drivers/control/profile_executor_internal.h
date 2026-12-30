#ifndef PROFILE_EXECUTOR_INTERNAL_H
#define PROFILE_EXECUTOR_INTERNAL_H

/* Internal seams for the profile_executor.c split (2026-09-01, "files over
 * 1500 lines should be broken up where it makes sense" -- profile_executor.c
 * had grown to 4962 lines, the last of the day's four biggest firmware
 * files; uart_bridge.c, zones_http.c and safety_link.c were split earlier).
 * This header is NOT public API -- profile_executor.h stays that -- it
 * exists purely so pieces that used to be one translation unit (and could
 * reach each other's `static` state and helpers for free) can still do so
 * now that they are three:
 *
 *   profile_executor.c               -- task/lifecycle, segment stepping,
 *                                        run()/halt()/pause()/resume()/
 *                                        get_status(), config reload, PID
 *                                        family tick, relay/IO segments,
 *                                        guard escalation, watchdog task
 *   profile_executor_feedforward.c   -- zone model load, cross-zone coupling
 *                                        wrappers, zone_feedforward(),
 *                                        bumpless-transfer seeding
 *   profile_executor_firing_stats.c  -- firing_stats_* accounting/NVS
 *                                        persistence, the run-snapshot
 *                                        reboot breadcrumb
 *
 * Every symbol declared below was `static` in the original single file and
 * is widened to file-scope-internal linkage ONLY because a sibling .c file
 * in this split now calls or reads it directly -- see each new file's own
 * top-of-file comment for which of these it defines vs. only consumes.
 * s_exec_state_t/zone_runtime_t/etc. moved here unchanged so all three
 * files see the identical layout; the original anonymous
 * `static s_exec_state_t s_exec;` is now defined (non-static) in
 * profile_executor.c and `extern`-declared here.
 *
 * test_profile_executor_prestart.c #includes all three .c files directly
 * into one translation unit (same reason as test_zones_http.c -- see that
 * file's own header comment), so PE_TAG is defined once, non-static, in
 * profile_executor.c and only declared `extern` here -- three independent
 * `static const char *PE_TAG = ...` in one TU would be a redefinition error
 * there even though it's fine in the normal separate-TU firmware build. */

#include "profile_executor.h"
#include "kiln_temp_log.h" /* LCDIDLE: s_exec_state_t::klog */
#include "thermo_channel_read.h" /* LCDIDLE: kiln_log_feed() */
#include "tc_lag_comp.h" /* zone_runtime_t::tc_lag */
#include "tc_noise_detect.h" /* zone_runtime_t::tcn (TCNOISE, advice only) */

#include <math.h>    /* isfinite() */
#include <stdbool.h>
#include <stddef.h> /* offsetof() -- profile_firing_history_blob_t layout asserts below */
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "autotune_boot_pi.h" /* s_exec.at_bp (E3i) */
#include "witness_record.h"  /* s_exec.witness (WP7a) */
#include "aux_outputs_cfg.h" /* AUX_OUTPUTS_COUNT -- s_exec.aux[] below (spare-relay WP-3) */
#include "heater_output.h"
#include "ridethru_window.h" /* zone_runtime_t::rt_win */
#include "heatwork_estimator.h" /* zone_runtime_t::hw */
#include "profile_executor_weak_release.h" /* s_exec_state_t::wzr */
#include "profile_executor_plateau.h" /* s_exec_state_t::plateau (G4CLIMB) */
#include "profile_executor_stall_end.h" /* s_exec_state_t::stall_end (STALLEND) */
#include "profile_executor_weld.h" /* s_exec_state_t::weld (WELD-REPORT) */
#include "profile_executor_live_pickup.h" /* profile_live_pickup_result_t -- live_edit_last_refusal field below */
#include "run_state.h"
#include "run_kinds.h" /* s_exec_state_t::runk (COOLING M1) */
#include "zone_coupling_solve.h"
#include "autotune_engine.h"
#include "on_off_trigger_decide.h"
#include "pid_fuzzy_confidence.h"

/* ---- shared log tag ------------------------------------------------------ */
extern const char *PE_TAG;

/* ============================================================================
 * ROADMAP.md M15 "Mode-state sprawl" -- the legal-state table
 * ============================================================================
 * >=5 independent enums/booleans describe executor mode:
 *
 *   1. s_exec.state              profile_exec_state_t   (profile_executor.h)
 *                                 IDLE / RUNNING / PAUSED / DONE / FAULTED
 *   2. s_exec.dwelling            bool                   (this file)
 *   3. s_exec.ramp_lock_held      bool                   (this file)
 *   4. autotune per-zone state    autotune_engine_state_t (autotune_engine.h)
 *                                 IDLE / SETTLING / STEPPING / RELAY_APPROACH /
 *                                 RELAY_CYCLING / DONE / ABORTED
 *   5. per-zone flags             zone_runtime_t          (this file)
 *                                 active, faulted, heat_blocked,
 *                                 cooling_limited, lag_sustained
 *
 * A forced single enum was REJECTED (some exclusions below are load-bearing:
 * e.g. dwelling surviving a PAUSE is what makes resume-mid-dwell correct, so
 * collapsing dwelling into s_exec.state would either lose that information or
 * multiply the state count instead of shrinking it). Two bug classes have
 * already come from illegal-but-representable combinations of these fields
 * slipping past review (project_autotune_feeds_fake_setpoint.md,
 * project_dwell_credit_unreachable.md) -- this table is the one place a
 * future feature that adds another mode flag has to read and update before
 * shipping. exec_mode_state_check() below is a runtime assertion of the
 * ILLEGAL rows; nothing checks the LEGAL rows are reachable (a table entry
 * marked "legal" is a claim about the code's own invariants, not a promise
 * that a particular combination in it is ever hit in practice).
 *
 * ---- LEGAL combinations (non-exhaustive; the ones that recur across this
 * ---- module's own comments, called out because a first reading would
 * ---- guess them illegal) --------------------------------------------------
 *
 *  state=RUNNING, dwelling=false, ramp_lock_held=true
 *      "ramp-lock stall without dwelling" -- a lagging zone freezes
 *      target_c/segment_elapsed_s (sec 7.1) *before* the segment can ever
 *      reach seg->target_c and flip dwelling true. The stall is what keeps
 *      the ramp segment from silently completing on a zone that never
 *      climbed. Loses legality only once every zone is back in-band and the
 *      segment-stepping block's own reached-target check fires.
 *
 *  state=RUNNING, dwelling=true, ramp_lock_held=true
 *      A zone can start lagging again mid-dwell (thermal mass sagging back
 *      below EXEC_RAMP_LOCK_BAND_C after the ramp step ended) -- ramp_lock_
 *      held is recomputed every tick off the CURRENT lock_ok, independent of
 *      dwelling; nothing in profile_executor.c clears it on the dwelling
 *      transition. Cosmetically odd (the schedule isn't advancing either
 *      way during a dwell) but not double-counted: sec 7.2 auto-stretch and
 *      sec 7.3 dwell-credit's "ramping_now"/"credit_ramping_now" gates both
 *      key off dwelling/seg_kind, never off ramp_lock_held directly, so this
 *      combination changes nothing about what the tick actually does.
 *
 *  state=PAUSED, dwelling=true (or ramp_lock_held=true)
 *      profile_executor_pause() freezes the shared schedule without
 *      resetting either field (profile_executor_status.c) -- a firing
 *      paused mid-dwell resumes mid-dwell, not at the dwell's start. This is
 *      the specific exclusion the rejected single-enum design would have
 *      had to either lose or re-encode as its own extra state.
 *
 *  zone: active=true, faulted=false, heat_blocked=true
 *      relay_authority_zone_blocked()/a safety-link outage can block a
 *      healthy, still-participating zone; z->duty is still computed and
 *      reported (profile_executor_guard_commanded_duty() zeroes only the
 *      value FED TO THE GUARDS, not z->duty itself) so the dashboard shows
 *      what the zone WANTS while heat_blocked explains why it isn't getting
 *      it. Distinct from faulted, which is this zone's OWN guard latch.
 *
 *  zone: control_mode=PID, cooling_limited=true
 *      Legal, and the only mode this can ever be true in (see the next
 *      table row) -- duty has read 0 for >= the debounce hold while still
 *      PROFILE_EXECUTOR_COOLING_LIMITED_MARGIN_C above target: normal for a
 *      kiln coming down off a big overshoot, nothing to escalate.
 *
 * ---- ILLEGAL combinations (what exec_mode_state_check() asserts against)--
 *
 *  1. zone active in a RUNNING/PAUSED profile run AND that SAME zone's
 *     autotune state is one of {SETTLING, STEPPING, RELAY_APPROACH,
 *     RELAY_CYCLING} (i.e. autotune is actively driving heat on it).
 *     Reason: two independent control loops would be writing duty/relay
 *     commands to the same zone. profile_executor_run() refuses to start
 *     against an actively-autotuning zone and autotune_engine.c refuses to
 *     start against a profile_executor_zone_is_active() zone (profile_
 *     executor.h's own doc comment on profile_executor_run(), "zones must
 *     be autotuned one at a time" -- enforced from both directions). DONE/
 *     ABORTED/IDLE are not "actively driving" (DONE holds the last recorded
 *     duty only until accept/abort; IDLE/ABORTED command nothing) so those
 *     three do NOT trip this rule even against an active zone.
 *
 *  2. control_mode != ZONE_CONTROL_MODE_PID (and != PID_FUZZY, which shares
 *     the PID tick body) AND cooling_limited == true.
 *     Reason: cooling_limited is explicitly documented as "a PID-mode-only
 *     diagnostic" (zone_runtime_t.cooling_limited's own comment) and both
 *     the BANGBANG and OFF branches of the control-mode switch unconditionally
 *     zero cooling_limited_hold_s/cooling_limited every tick they run --
 *     seeing it true outside PID/PID_FUZZY means a mode switch failed to
 *     clear stale state from before the switch.
 *
 *  3. zone faulted == true AND (heater relay actually commanded on this
 *     tick, i.e. z->relay_commanded_on == true after apply_relay()).
 *     Reason: a faulted zone's guard latch exists specifically to stop
 *     commanding heat to it; apply_relay()/force_zone_relay_off() are the
 *     only writers of relay_commanded_on and every faulted-zone path in
 *     profile_executor.c skips the zone (`if (!active || faulted) continue`)
 *     before ever reaching the switch that could set want_relay_on true.
 *
 *  4. s_exec.state == PROFILE_EXEC_IDLE AND any zone active == true.
 *     Reason: `active` means "in the current run's zone_mask"
 *     (zone_runtime_t.active's own comment) -- profile_executor_run()
 *     (profile_executor_run.c, the zone_mask loop that sets z->active = true)
 *     is the only writer that ever sets it true, and it always also sets
 *     state to RUNNING in the same locked section. **Correction, audit
 *     2026-09-24 (docs/audits/profile_executor_panic_2026-09-24.md):** despite
 *     this rule's original claim, no DONE/FAULTED/halt path actually cleared
 *     a zone's `active` back to false -- grep found no writer of `active =
 *     false` on a zone_runtime_t anywhere in this module, so after
 *     profile_executor_halt() set IDLE every zone of the halted run still
 *     read active == true -- the data this rule describes as illegal did
 *     exist, until the next run. It could not reach the assert: the one
 *     asserting call site (the control tick) is reached only on a tick that
 *     found state == RUNNING at the top (every other state `continue`s
 *     first), and no code inside that locked tick body wrote IDLE (the only
 *     IDLE writers are profile_executor_start() and halt(), each under its
 *     own s_exec.lock take). profile_executor_run() then memset()s
 *     s_exec.zones before setting the new run's zone_mask bits, so no stale
 *     `active` survived into the next RUNNING tick -- so this was unenforced
 *     data hygiene, not a live assert hazard, at the time of that correction.
 *     **Follow-up, same audit, halt-clear pass:** exec_enter_terminal_state()
 *     (profile_executor_relay_io.c) -- the same function rule 5's correction
 *     below introduced for dwelling/ramp_lock_held -- now also clears every
 *     zone's `active` back to false on the IDLE transition only, i.e.
 *     profile_executor_halt()'s (halt() now calls this helper instead of
 *     assigning s_exec.state directly). FAULTED/DONE deliberately keep
 *     `active`: force_all_relays_off(), firing_stats_build_record(),
 *     get_status()'s per-zone fault report and clear_this_runs_faults() all
 *     read it after those transitions -- see the helper's comment. Rule 4
 *     is true by construction from this point forward, not merely
 *     unreachable: an IDLE executor never has a stale active zone in its
 *     s_exec, whether or not exec_mode_state_check() is ever called there
 *     to see it.
 *
 *  5. s_exec.dwelling == true AND s_exec.state NOT IN {RUNNING, PAUSED}.
 *     Reason: dwelling is only ever set true inside the RUNNING control
 *     loop's segment-stepping block and only ever read back (never reset)
 *     across a PAUSED interval -- see the LEGAL row above. **Correction,
 *     audit 2026-09-24:** this rule's original text claimed "every path that
 *     leaves RUNNING/PAUSED for IDLE/DONE/FAULTED resets the whole
 *     s_exec_state_t including dwelling" -- that was false. Before the same
 *     audit's fix, `dwelling` was cleared only at profile_executor_run()'s
 *     own start (profile_executor_run.c:412) and at a segment advance
 *     (profile_executor.c, the ZONE_RAMP dwell-done branch); every FAULTED/
 *     DONE transition inside the RUNNING tick (escalate_guard_trip()'s three
 *     branches in profile_executor_relay_io.c, the watchdog's guard-9 FAULT
 *     action, and the RELAY_IO/ZONE_RAMP DONE branches in profile_executor.c)
 *     set state directly and left dwelling untouched, which is exactly the
 *     sequence that reached this rule's assert on 2026-09-24 (a guard tripped
 *     mid-dwell, FAULTED was set, dwelling stayed true, the same tick's
 *     exec_mode_state_check() call caught it). All six sites now go through
 *     exec_enter_terminal_state() (profile_executor_relay_io.c), the one
 *     function that sets state AND clears dwelling/ramp_lock_held (and,
 *     on the IDLE transition only, every zone's `active` -- rule 4 above)
 *     together; any future FAULTED/DONE/IDLE transition must use it too,
 *     not assign s_exec.state directly, or this rule's guarantee breaks
 *     again. Of the six, only escalate_guard_trip()'s three could
 *     actually reach the assert (they run inside the RUNNING tick, before
 *     its check); the two DONE branches `continue` before the check and
 *     the watchdog's FAULT runs in another task, so those were stale
 *     data, not a panic path. **Follow-up, same audit, halt-clear pass:**
 *     profile_executor_halt()'s IDLE transition now also calls
 *     exec_enter_terminal_state() instead of assigning state directly, so
 *     dwelling and ramp_lock_held are cleared there too -- still
 *     unreachable by THIS assert (it only runs inside the RUNNING tick,
 *     and halt() cannot leave state RUNNING), but leaving them stale was
 *     the same bad data hygiene rule 4's gap was, and get_status() does
 *     not report dwelling while IDLE either way.
 *
 * Rules 1/4/5 are the ones a host test drives directly (s_exec is plain,
 * host-writable struct state); rules 2/3 are exercised the same way by
 * writing the same fields the real control loop would have written, since
 * exec_mode_state_check() only ever reads state, never re-derives it from
 * I/O. See exec_mode_state_check()'s own doc comment (near the bottom of
 * this file) for the exact violation-string wording each rule produces. */

/* Pre-start warnings from the POLLED readers (profile_executor_status.c),
 * throttled to one line each per boot.
 *
 * The action entry points (run/halt/pause/resume) log every time, which is
 * right -- each is a discrete operator request that got refused, and there
 * are never many. The readers are different: safety_link.c's poll task calls
 * profile_executor_get_status() every 500 ms, the dashboard polls it every
 * 2 s, and every GET /api/status hits it too. In recovery mode, where this
 * module is deliberately never started, an unthrottled warning there is a
 * continuous stream that floods the UART log bridge (this board already
 * drops lines when that queue fills) and buries the recovery-mode banner --
 * degrading exactly the mode these guards exist to make survivable. Once per
 * boot says everything a reader needs; the hundredth copy says nothing. */
#define LOG_PRESTART_ONCE(msg)                                                                       do {                                                                                                  static bool s_warned_once = false;                                                                if (!s_warned_once) {                                                                                 s_warned_once = true;                                                                             ESP_LOGW(PE_TAG, msg " (further occurrences this boot are suppressed)");                         }                                                                                              } while (0)

/* Time-proportioning window defaults (TODO.md 6A.1), used when a zone
 * hasn't configured its own via zones_config_get_heater_cfg() (6A.9). 60s
 * matches the doc's "mechanical relay" default (the open question about SSR
 * vs. direct element drive is still open per TODO.md 6A.0). */

/* PID defaults (TODO.md 6A.2) -- not yet per-zone/per-band configurable
 * beyond Kp/Ki/Kd themselves. Gain scheduling by temperature band (6A.4) is
 * unbuilt; this is a single band. */
/* Ambient substituted when not one thermocouple channel could report a valid
 * cold junction at firing start (every channel's SPI transfer failed, or every
 * one flagged CJRANGE). Feedforward is NOT disabled in that case, because the
 * cost of being wrong here is bounded and small: the hold term is
 * (T_sp - T_ambient)/K_dc, so an ambient that is off by 15 degC moves the
 * commanded duty by 15/K_dc, and K_dc for a kiln is hundreds of degC per unit
 * duty -- under 2% duty, which the integrator absorbs within a window or two.
 * Losing feedforward for the whole firing over a CJ sensor is the worse trade.
 * A plain indoor room; the substitution is logged at WARN so the operator can
 * see which number the firing actually ran on. */
#define FALLBACK_AMBIENT_C 20.0f

#define PID_D_FILTER_TAU_S 30.0f
#define PID_SETPOINT_WEIGHT_B 1.0f
#define PID_FUNCTIONAL_RANGE_C 25.0f

/* ---- packed history storage (see profile_executor.h's note on
 * profile_history_entry_t) ----------------------------------------------
 *
 * 2026-09-01 multi-zone history fix: desired_dc stays a single shared field
 * (target_c is one ramp across every zone in a run, TODO.md 6A.5) but
 * actual/duty/guard each widen to one slot per zone. Per-slot size:
 *   2 (elapsed_periods) + 2 (desired_dc) + 2*3 (actual_dc) + 1*3 (duty_pct)
 *   + 1*3 (guard) + 1 (zone_mask) = 17 bytes, sizeof 18 (2-byte aligned), at MAX31856_CHANNEL_COUNT==3, vs. 8 before --
 * NOT a naive 3x (24 bytes) because elapsed/desired are shared, not repeated
 * per zone. At HISTORY_MAX_SAMPLES==640 (profile_executor.h's own 2026-09-02
 * "display-only, right-sized to the two real consumers" comment) that's
 * 11520 bytes (11.25KB) -- histlead added lead_cdc[3] (+6 B: 23 B of fields, sizeof 24), so 640 slots are now 15360 bytes (15KB) of
 * PSRAM; down from 46080 bytes (45KB) at the old 2880-sample/
 * 24h sizing, which itself would have been a real problem sitting in .bss
 * next to a board that has been found running with single-digit KB of
 * internal DRAM free (see s_exec_state_t.history's own comment below) -- so
 * this buffer is heap_caps_malloc'd from PSRAM instead of declared inline
 * either way, which nets the board a WIN on internal DRAM (the old 23KB
 * inline array is gone from .bss) even though this struct itself grew. */
#define HISTORY_ZONE_COUNT MAX31856_CHANNEL_COUNT

typedef struct {
    uint16_t elapsed_periods;
    int16_t  desired_dc;                     /* deci-degC; shared setpoint across zones */
    int16_t  actual_dc[HISTORY_ZONE_COUNT];   /* deci-degC per zone: the MEASURED (calibrated, not lag-compensated) temperature */
    int16_t  lead_cdc[HISTORY_ZONE_COUNT];    /* centi-degC per zone: the lag lead, clamped to +-60 C (controller value = measured + lead) */
    uint8_t  duty_pct[HISTORY_ZONE_COUNT];    /* per zone */
    uint8_t  guard[HISTORY_ZONE_COUNT];       /* per zone thermal_guard_trip_t */
    /* 2026-09-02 (opus review of 3f9b1a9/2a8ff7e): which zones THIS sample's
     * run had active, captured at sample time rather than read back from the
     * executor's CURRENT run later. Before this field, callers reached for
     * s_exec.profile.zone_mask (or the dashboard's lastExecStatus.zone_mask)
     * to know which of actual_dc/duty_pct/guard above are real vs. the
     * inactive-zone filler -- correct only for the slot sampled during the
     * run that is still active. A finished/idle executor zeroes zone_mask
     * (profile_executor_status.c), so every historical row read back that
     * way after a run ended, or read back while a DIFFERENT run is active,
     * silently disagreed with its own data (whole-kiln average duty NaN'd
     * out or averaged one run's samples against another run's mask). One
     * byte/slot; see HISTORY_MAX_SAMPLES's own sizing comment for the total
     * cost this adds to the ring. */
    uint8_t  zone_mask;
} history_slot_t; /* 23 B of fields, sizeof 24 (was 18 before lead_cdc: 640 slots 11520 -> 15360 B of PSRAM) */

#define HISTORY_TEMP_INVALID INT16_MIN
#define HISTORY_DUTY_INVALID 0xFFu

/* ---- per-zone/global executor runtime state (unchanged from the
 * original single file -- see s_exec_state_t's own doc comment) ---- */

typedef struct {
    bool     active;   /* this zone is in the current run's zone_mask */
    /* docs/SPARE_RELAY_ONOFF_PLAN.md sec 10: refreshed every tick from
     * zone_is_monitor_only() (the one rule). A monitor-only zone is read but
     * never driven, and is skipped by every heater-only decision (ramp lock,
     * dwell reach/credit, lag, heating-failed guards). Never set anywhere
     * else. */
    bool     monitor_only;

    pid_cfg_t pid_cfg;
    pid_state_t pid_state;

    /* ZONE_CONTROL_MODE_PID_FUZZY only (PID_EXPANSION_PLAN.md Phase 3
     * hazard 3): the effective Ki pid_fuzzy_adjust() produced on the last
     * tick that actually ran it, so this tick can detect a change and rescale
     * pid_state.integral before calling pid_update_terms() -- otherwise a
     * fuzzy-driven Ki move steps the I term's contribution (i_term =
     * ki*integral) discontinuously, every tick, since the rule table can
     * legitimately re-fire a different cell tick to tick. 0 means "not yet
     * seeded" (mode just switched to fuzzy, or a fresh pid_reset()) -- the
     * first fuzzy tick then does no rescale, matching what pid_reset()
     * already does for the plain-PID path (cold start, no bump to avoid). */
    float fuzzy_prev_effective_ki;

    /* TODO.md 6A.2 feedforward: this zone's identified FOPDT plant model, as
     * autotune left it in zone config (zones_config_get_model()). Cached at
     * run start and refreshed by reload_zone_config() like every other zone
     * setting, so a model accepted from an autotune that finished DURING this
     * firing starts being used on the next tick rather than the next run.
     *
     * ff_enabled is the single "is this model usable" verdict, computed once
     * per read instead of re-validated every tick: a zone that has never been
     * autotuned has no model at all, and 6A.2 is explicit that feedforward is
     * "default on once autotune has run, off before that". Driving a kiln from
     * a fabricated K_dc is worse than driving it from feedback alone -- the
     * error goes straight into the duty, and unlike the integrator nothing
     * ever corrects it. */
    float ff_k_dc;   /* degC of steady-state rise per unit duty */
    float ff_tau_s;  /* plant time constant, seconds */
    /* Dead time, seconds -- identified alongside k_dc/tau_s but not consumed
     * by the coupled hold/climb solves themselves (those only need k_dc/tau).
     * Kept here for the terminal ease-off taper (PID_EXPANSION_PLAN.md
     * sec 3.1, sim_calibration.md sec 5): the taper's window is sized off
     * THIS zone's own dead time, never a hand constant, so a short-dead-time
     * zone eases later and over a shorter absolute window than a long one.
     * See zone_taper_climb_rate()'s doc comment. */
    float ff_dead_time_s;
    bool  ff_enabled;
    /* C3 (docs/AUTOTUNE_ALL_ZONES.md): the zone has a two-term loss model, so ff_k_dc/ff_tau_s are
     * re-derived at the commanded setpoint every tick (zone_refresh_ff_model_at). false -> the model cached
     * by zone_load_model() is used untouched, exactly as before v29. */
    bool  ff_loss_active;
    /* E3u: the setpoint, model (K, tau, L) and heater window the derived pid_range_c was computed for, and the value written (recompute only on change) */
    float range_sp_c, range_k_dc, range_tau_s, range_l_s, range_win_ms, range_out_c;
    bool  range_pinned;            /* host sims only: pid_range_c is fixed, never derived */
    /* C3: the STORED model parameters (single-K triple, fit temperature, loss model) zone_load_model() last saw,
     * zero-filled when feedforward is off. zone_load_model() reports a change by comparing these, never the K
     * evaluated at actual_c (that moves with the reading, so every config reload would look like a model change). */
    float ff_stored[10]; /* k, tau, dead, K at t_hi, loss source, alpha, beta, t_amb, t_lo, t_hi */

    /* ADAPTIVE_FUZZY_EVALUATION.md sec 3, N3: the in-firing error
     * zero-crossing oscillation backstop's per-zone state. Reset at every
     * firing start (profile_executor_run.c, alongside pid_reset()/
     * fuzzy_prev_effective_ki above) -- NOT persisted across firings, unlike
     * the confidence counter (adaptive_tune_zone_t::fuzzy_confidence_c),
     * because a limit cycle is a property of THIS firing's control loop, not
     * a durable statement about the plant model. See pid_fuzzy_confidence.h
     * for the module this drives. */
    pid_fuzzy_oscillation_state_t fuzzy_osc;

    /* Coupled-hold solve diagnostics (defect: steady-state hold used to
     * divide by this zone's own diagonal gain alone -- see
     * solve_hold_for_zone()'s doc comment). Written by zone_feedforward()
     * every call via s_exec.zones[zi] (not through the const z pointer
     * zone_feedforward() itself is handed -- see that write site's comment),
     * read by profile_executor_get_status() so an infeasible or degraded
     * solve is visible off-board, not just in the log. */
    bool  ff_hold_used_matrix;  /* true = last hold term came from the coupled solve; false = the
                                  * legacy per-zone diagonal fallback (unqualified zone, no coupled
                                  * neighbours, or a singular/ill-conditioned matrix) */
    bool  ff_hold_infeasible;   /* true = the last coupled solve needed to clamp at least one zone's
                                  * duty UP to 1.0 -- more heat than that zone can physically
                                  * deliver was requested. A negative raw component is never what
                                  * sets this (see solve_hold_for_zone()'s "b < 0 case" doc comment
                                  * -- needing less than zero duty is always achievable). Only
                                  * meaningful alongside ff_hold_used_matrix == true. */
    uint8_t ff_hold_reason;     /* coupling_solve_reason_t, widened to a plain uint8_t so this
                                 * header doesn't have to forward-declare that profile_executor.c-
                                 * local enum -- 0 (COUPLING_SOLVE_OK) iff ff_hold_used_matrix. */

    /* Coupled-CLIMB solve diagnostics -- same shape and meaning as the three
     * ff_hold_* fields immediately above, for the coupled climb term added
     * alongside the coupled hold (the climb term used to be the uncoupled
     * per-zone `rate*tau/k_dc` formula unconditionally; see
     * zone_coupling_solve_climb()'s doc comment). There is deliberately no
     * ff_climb_membership_changed/ff_climb_membership_change_count pair: the
     * hold and climb solves share the same qualifying-neighbour criteria, so
     * a membership edge always shows up in ff_membership_changed/
     * ff_membership_change_count already (zone_feedforward() ORs both
     * solves' edges into that one flag) -- a second counter would just double
     * count the same event. */
    bool  ff_climb_used_matrix;
    bool  ff_climb_infeasible;
    uint8_t ff_climb_reason;
    bool  duty_probe_forced; /* G1QUICK-M4: the last PID tick forced duty to the probe rail; a reseed on the tick after the probe ended must still read pid_duty */
    uint16_t ff_membership_diff; /* the membership signature bits that changed on the tick ff_membership_changed was set (hold term | climb term) */
    bool  ff_membership_changed; /* true = the set of zones in zi's coupled system (or whether zi
                                  * qualifies at all) differs from the immediately preceding call --
                                  * pid_family_zone_tick() re-seeds the PID integral on this edge
                                  * (Opus review, blocker 2) so a membership flip cannot step
                                  * commanded duty; see that call site's doc comment. */
    uint32_t ff_membership_change_count; /* running total of ff_membership_changed edges this run
                                          * (Opus review round 3, item 3) -- a fast-growing count means
                                          * a flapping interlock/neighbour is repeatedly forcing the
                                          * bumpless reseed, which leaves integral action effectively
                                          * off for this zone (a safe but silent failure mode: sustained
                                          * FF+P offset instead of a repeated duty step). Never reset
                                          * mid-run -- see the write site's doc comment for the
                                          * rate-limited log this also drives. */
    heater_output_cfg_t heater_cfg;
    heater_output_state_t heater_state;
    thermal_guard_cfg_t guard_cfg;
    thermal_guard_state_t guard_state;
    zone_control_mode_t control_mode;

    /* The relay mask this zone owned as of the last config read. apply_relay()
     * deliberately re-reads the live mask on every call, so nothing else needs
     * a cached copy -- but the mid-run reload (TODO.md 6A.7) does: when the
     * operator re-assigns relays, the ones that must be de-energized are the
     * ones the zone owned a moment ago, and the live config can no longer name
     * them. Without this, an edit could strand energized relays under a mask no
     * zone controls any more, where no guard would ever turn them off. */
    uint8_t relay_mask;

    bool  relay_commanded_on;
    float duty;
    float pid_duty; /* G1QUICK-M4: the PID-family duty before the probe override (== duty without a probe); reseeds of the integral use it, never the overridden duty */
    pid_terms_t last_pid_terms;
    /* ROADMAP.md M15 B4: the rest of the duty pipeline -- see
     * zone_duty_breakdown_t's doc comment (profile_executor.h) for the
     * field list and profile_executor_feedforward.c/
     * profile_executor_pid_tick.c for the write sites. Copied verbatim into
     * profile_exec_zone_status_t by profile_executor_get_status() alongside
     * last_pid_terms's own fields. */
    zone_duty_breakdown_t duty_breakdown;

    /* Cross-zone coupling (PID_EXPANSION_PLAN.md 2c/Phase 3b): low-pass
     * filtered copy of actual_c, updated once per control tick (not once per
     * zone_feedforward() call -- see that update site's comment) at this
     * zone's OWN d_filter_tau_s, the same tau/alpha formula pid.c uses for
     * its D term. Read by every OTHER zone's zone_feedforward() as the
     * neighbour temperature for the disturbance term, so thermocouple noise
     * on this zone does not land straight in a neighbour's duty. */
    float coupling_filtered_c;
    bool  coupling_filter_init;

    /* TODO.md 6A.2's cooling-limited diagnostic: seconds duty has
     * continuously read 0 while still PROFILE_EXECUTOR_COOLING_LIMITED_MARGIN_C
     * above target, in PID mode. Reset to 0 the instant either condition
     * breaks -- this is a debounce against a normal brief overshoot, not an
     * accumulating total. */
    float cooling_limited_hold_s;
    bool  cooling_limited;

    /* TODO.md 6A.5 load-staggering cap: ms of on-time this zone wanted but
     * was denied because zones_config_get_max_simultaneous_relays() was
     * exceeded this tick. Paid back as a duty boost on this zone's next
     * PID-mode window (see apply_load_cap()/duty boost in the control
     * loop) -- "deferred, not dropped." Bang-bang zones accumulate this
     * too but it's never paid back (no window to pay it into); documented
     * limitation, see the control loop's bangbang case. */
    float deferred_on_ms;

    float actual_c;    /* calibration-corrected; NAN if invalid */
    bool  actual_valid;

    /* PID_EXPANSION_PLAN.md sec 3.6d / PER_ZONE_TARGET_DESIGN_STUDY.md
     * option (b): this zone's OWN commanded setpoint, rate-limited toward
     * the shared s_exec.target_c by zone_cfg_t::approach_rate_cap_c_per_hr
     * (0 = uncapped). Computed once per tick, in profile_executor.c, right
     * before the per-zone control-mode pass -- see that update site's own
     * comment for the exact clamp arithmetic. This is the value the
     * feedforward/PID terms (profile_executor_pid_tick.c) and thermal_
     * guard_input_t.setpoint_c are fed FROM, instead of s_exec.target_c
     * directly, so a capped zone's guard sees what it is actually being
     * asked to do this tick rather than the group's eventual destination
     * (PER_ZONE_TARGET_DESIGN_STUDY.md section 2.4's "fake setpoint" bug
     * class, project_autotune_feeds_fake_setpoint.md).
     *
     * UNCAPPED (the default, and every zone before this field existed):
     * effective_target_c is set to s_exec.target_c on every tick with no
     * rate limit at all, so it is always EXACTLY s_exec.target_c -- every
     * consumer of this field behaves bit-for-bit as if it still read
     * s_exec.target_c directly.
     *
     * Deliberately NOT consulted by ramp-lock (profile_executor.c's
     * lock_ok loop compares actual_c against min(shared, own) = s_exec.target_c + min(trim_applied_c, 0), so a
     * positive trim never holds the lock) or segment-advance (still s_exec.target_c == seg->target_c) -- see this
     * field's own zone_cfg_t::approach_rate_cap_c_per_hr comment for the
     * full list of what this option deliberately leaves untouched.
     *
     * NOT actually NAN in practice: profile_executor_run.c:728 seeds this
     * to baseline_target_c (a real segment/warm-start temperature, never
     * NAN) before the zone ever ticks, and this struct's own memset default
     * is a finite 0.0f -- nothing in this codebase ever writes NAN here, so
     * the `!isfinite(effective_target_c)` snap-from-unseeded branch in
     * profile_executor.c (~line 863) is unreachable in current builds. It
     * is kept as a defensive fallback (a future caller that skips the
     * run.c seed step would otherwise climb a freshly started, capped zone
     * from 0 degC before the cap could engage usefully), not because NAN is
     * an actual sentinel value produced anywhere today. */
    float effective_target_c;

    /* WP6a (docs/WITNESS_CONE.md sec 4.8): this zone's applied peak trim, degC added to the zone's commanded
     * setpoint (zone_commanded_setpoint_c()). Moved by zone_trim_applied_tick() only: towards the profile's
     * zone_trim_c[z] while dwelling in trim_seg, back to 0 after leaving it, slewed (never stepped). 0 for every
     * firing without trims (the memset at run start), so the helper then returns exactly today's value. */
    float trim_applied_c;
    /* WP6a: zone_base_setpoint_c() as of the previous trim tick; the difference is how far the shared schedule moved
     * this tick, which bounds how far the trim may unwind in a controlled-rate ramp outside trim_seg. */
    float trim_prev_base_c;


    bool     faulted;         /* this zone's own per-zone guard trip */
    bool     per_zone_blocked; /* true if this run set relay_authority_set_zone_blocked() for it */
    /* Last relay_authority_zone_blocked() answer for this zone, refreshed
     * every tick that wanted heat. Reported over GET /api/profile_exec and
     * logged on the edge, because a run that is blocked from its very first
     * tick used to produce no evidence anywhere: apply_relay()'s "forced off"
     * warning only fires when a relay was ALREADY on, so a firing that never
     * energized anything sat at duty 0.0, faulted=false, state "running",
     * with a target climbing convincingly for as long as anyone watched it.
     * Observed on the bench doing exactly that for two minutes. */
    bool     heat_blocked;
    uint32_t heat_blocked_sources;

    /* HP-02 bench bug (2026-09-25..27): a zone that keeps asking for heat
     * and never gets a relay. relay_starved_s accumulates the seconds this
     * zone's duty has read >= PROFILE_EXECUTOR_RELAY_STARVED_DUTY while
     * relay_commanded_on stayed false, and resets to 0 on any tick the relay
     * is actually commanded on (or the duty drops). A healthy PID zone at
     * full duty can legitimately show a few seconds here (a phase-staggered
     * first window, a min-off hold); one that shows minutes is the exact
     * "duty 1.00, relay off, faulted false, heat_blocked false" signature
     * the bench saw for 76 s with nothing anywhere naming the cause.
     * relay_denied_reason names which mechanism refused the relay on the
     * most recent tick (profile_exec_relay_denied_t, profile_executor.h)
     * -- 0 whenever nothing did. Both are reported over
     * GET /api/profile_exec and /api/control. */
    float    relay_starved_s;
    uint8_t  relay_denied_reason;
    char     fault_reason[96];
    thermal_guard_trip_t fault_guard;

    /* docs/ON_OFF_ZONE.md sec 3/4 -- on_off_trigger_decide.h's
     * feature-local per-zone state (quasi_dwell timers, commanded_on, hold
     * timer). Deliberately NOT read by, or derived from, any other field in
     * this struct (see that header's top comment on why quasi_dwell must
     * stay isolated). Meaningful only for a ZONE_TYPE_ON_OFF zone; a HEATER
     * zone's copy is reset at run start and never ticked. Report-only for
     * now (plan step 7): profile_executor.c computes a verdict here every
     * tick but does not act on it -- no relay is written from this field or
     * from anything derived from it. */
    on_off_trigger_state_t on_off_trigger_state;

    /* Plan step 8 (docs/ON_OFF_ZONE.md sec 3/6): ACTUATION-layer
     * min_on_s/min_off_s enforcement, deliberately separate state from
     * on_off_trigger_state.commanded_on/held_s above. Requirement: "a
     * decision-core bug cannot chatter a physical relay" -- if
     * on_off_trigger_decide() ever mis-evaluates the hold (a bug in that
     * module), this second, independent timer at the point that actually
     * calls apply_relay() still bounds the physical relay's switching rate.
     * Bypassed only for a failsafe/guard-5-6/run-not-RUNNING transition
     * (on_off_apply_gate()'s own doc comment) -- safety is never delayed by
     * a hold timer, same rule the decision core itself follows. Reset at
     * run start / resume alongside on_off_trigger_state (profile_executor_
     * run.c) -- never merely on a segment change. */
    bool  on_off_actuated_on;
    /* AUDIT_CONTROL_EXECUTOR LOW-3: true while the zone had no valid sensor; the first valid tick afterwards
     * re-bases the PID derivative (pid_reseed_derivative) instead of differencing across the outage. */
    bool  pid_sensor_outage;
    /* TC protection-tube (sheath) lag compensation, 2026-10-16. tc_lag is
     * the filter state (cleared as one unit by tc_lag_comp_reset(), and with
     * the rest of zone_runtime_t by the run-start memset). actual_cal_c is
     * the calibrated reading BEFORE compensation (raw + cal_offset_c), kept
     * so the raw-domain value stays visible; actual_c holds the compensated
     * estimate when tc_sheath_tau_s > 0, else exactly actual_cal_c.
     * tc_lag_corr_c = actual_c - actual_cal_c, fed to the thermal guards as
     * thermal_guard_input_t::lead_c. A filter reset that throws away a
     * non-zero correction sets pid_sensor_outage so the PID derivative is
     * re-based against the new (un-led) value -- the reset-one-side pair. */
    tc_lag_comp_state_t tc_lag;
    float actual_cal_c;
    /* cool_slow evidence (profile_executor_state.h): measured-temperature reference refreshed every 120 s of RUNNING ticks;
     * cs_falling is the verdict of the last completed window. Cleared at run start (memset), pause and resume. */
    float cs_ref_c;
    float cs_ref_age_s;
    bool  cs_ref_valid;
    bool  cs_falling;
    uint8_t cs_falling_n; /* consecutive falling judgments (capped at 2); cs_falling = n >= 2, one non-falling judgment resets it */
    float tc_lag_corr_c;
    float on_off_actuated_held_s;

    /* TODO.md 6A.7's max_ramp_c_per_hr re-check (see reload_zone_config()):
     * latches once this zone's current segment has newly become infeasible
     * against a lowered ceiling, so the WARN logs once per occurrence
     * rather than every reload tick while it stays true. */
    bool     max_ramp_warned;

    /* PID_EXPANSION_PLAN.md Phase 7a: live tracking-quality accumulator for
     * this zone across the current run -- see profile_exec_firing_stats_t's
     * doc comment (profile_executor.h) for the field-by-field rules this
     * fills in. Raw running sums here (err_sum, iae included as a running
     * sum too since it's already an integral); mean_error_c/iae_normalized
     * etc. are DERIVED, computed once by firing_stats_snapshot() rather than
     * divided every tick. Zeroed by profile_executor_run()'s
     * memset(s_exec.zones, ...). */
    /* Heat-work (equivalent cone) estimate for this zone this run. Zeroed by
     * profile_executor_run()'s memset(s_exec.zones, ...) = reset at firing
     * start; ticked only while the run is RUNNING, so it freezes at DONE/
     * FAULTED/abort and stays readable until the next start. RAM only. */
    heatwork_state_t hw;
    float    fs_err_sum;             /* sum of (actual - target) over valid samples */
    float    fs_iae_raw_sum;         /* running integral(|error|)dt */
    float    fs_max_overshoot_c;
    uint32_t fs_max_overshoot_elapsed_s;
    uint8_t  fs_max_overshoot_segment;
    float    fs_max_undershoot_c;
    uint32_t fs_max_undershoot_elapsed_s;
    uint8_t  fs_max_undershoot_segment;
    float    fs_ramp_abs_err_sum;
    uint32_t fs_ramp_sample_count;
    float    fs_ramp_err_max_c;
    float    fs_dwell_abs_err_sum;
    uint32_t fs_dwell_sample_count;
    float    fs_dwell_err_max_c;
    uint32_t fs_sample_count;        /* valid samples */
    uint32_t fs_excluded_sample_count; /* actual_valid == false samples */
    uint32_t fs_duration_s;          /* wall-clock seconds accumulated over */

    /* PID_EXPANSION_PLAN.md sec 7.1/7.4: ramp assist's sustained-lag
     * detection, ALWAYS updated regardless of ramp_assist_cfg_enabled()
     * (the owner wants to see raw lag behaviour during PID testing with
     * assist off). See profile_executor_ramp_assist.c's ramp_assist_zone_
     * lag_tick() for the update rule; this is deliberately a SEPARATE
     * accumulator from the existing s_exec.ramp_lock_held/lagging_mask
     * (7.1's already-built instantaneous per-tick signal) -- lag_held_s is
     * how long THIS zone has been continuously on the wrong side of that
     * signal, which the instantaneous bit alone cannot answer. */
    float    lag_held_s;          /* continuous seconds this zone has been lagging; 0 when not */
    bool     lag_sustained;       /* lag_held_s >= EXEC_SUSTAINED_LAG_S -- the reportable condition */
    float    lag_start_actual_c;  /* actual_c snapshot at the tick lag_held_s left 0, for the
                                   * achieved-rate arithmetic reported alongside lag_sustained */
    float    lag_clear_s;         /* EA C4: continuous seconds NOT lagging while lag_held_s > 0 (stretch on) */
    /* EA C3 stall detector (arrival_settle_tick): ring of ten 30 s average temperatures; stalled when
     * the signed slope across the full 300 s is under EXEC_ARRIVAL_STALL_RATE_C_PER_MIN. */
    float    settle_ring[10];
    /* WP7a (docs/WITNESS_CONE.md sec 7): 300 s duty mean, ten 30 s buckets like settle_ring (ticked in arrival_settle_tick(), valid-reading
     * ticks only). NOT cleared by arrival_settle_reset(): the mean must survive dwell entry and segment changes. Cleared at run start with the zone. */
    float    duty_ring[10];
    float    duty_acc;
    float    duty_acc_s;
    uint8_t  duty_nb;
    float    settle_acc;
    float    settle_acc_s;
    uint8_t  settle_nb;
    float    g1_defer_s;          /* EA-14 review: guard 1 deferral seconds spent this dwell (cap EXEC_ARRIVAL_SETTLE_WINDOW_S) */
    bool     settle_stalled;
    /* EA C3 finish-short latch (owner 2026-11-19): set when the arrival gate opened because this
     * zone stalled short of target. Guard 1 stops demanding a rise from this zone for the rest of
     * that dwell (finish_short_seg). Cleared by arrival_settle_tick (reading fell > 10 C below
     * finish_short_c, duty < 0.5, invalid reading), segment change, resume, run start. */
    bool     finish_short;
    uint8_t  finish_short_seg;
    float    finish_short_c;
    float    finish_short_low_duty_s; /* EA-15: seconds duty has been under EXEC_FINISH_SHORT_DUTY_MIN while latched */
    bool     finish_short_used; /* gate already opened this dwell: no (re)latch until dwell entry/resume/run start */
    bool     weak_released;     /* WP-WZ: released from the hold-back for the rest of the run; its finish-short latch survives NaN resets and pause/resume */
    float    wzr_defer_s;       /* weaktop: continuous seconds this zone has been passed g1_defer by the rule (WZR_G1_DEFER_MAX_S cap) */
    bool     wzr_defer_dropped; /* weaktop: the cap was reached: no more rule deferral for this zone in this run */
    float    ds_ema_c;   /* G4SAG M4 (dropmark): trailing level (about 20 s) of this zone's raw reading; NAN = not primed */
    float    ds_ref_c;   /* the level before a sudden fall (valid while ds_pending) */
    float    ds_age_s;   /* seconds since that fall */
    float    ds_slope_c_s; /* the climb of the trailing level (C/s, about 2 minutes mean) */
    float    ds_rise_c_s;  /* that climb when the fall was found: the old level moves on at it */
    float    ds_mid_c;     /* the reading two minutes after the fall (a slip climbs on parallel to the old level at about its climb, a ramp that ended or a plateau does not) */
    bool     ds_pending; /* a fall of DS_DROP_C or more: waiting for the reading to come back */
    float    ds_mk_age_s;  /* seconds since the mark (valid readings only): the mark is withdrawn when the reading comes back within an hour */
    float    ds_mk_drop_c; /* the size of the fall that was marked */
    bool     ds_marked;  /* the fall did not come back within DS_BACK_S: no put-off ending for this zone in this run (never a fault, a stop or a duty change) */
    float    lead_backoff_c;    /* weaktop lead back-off (profile_executor_weak_release.h WZR_LEAD_BACKOFF_C): <= 0, added to this zone's commanded setpoint while a lagging zone holds the schedule and this zone reads far above the lowest; 0 otherwise (zone_commanded_setpoint_c) */

    /* PID_EXPANSION_PLAN.md sec 7.3: dwell credit. Heat-work-weighted
     * accumulator -- banked ONLY while this zone is lagging (the same
     * instantaneous s_exec.ramp_lock_lagging_mask bit lag_held_s above
     * watches) AND actual_c has already entered the half-cone-step band
     * below the CURRENT ramp segment's own target_c (cone_table_band_
     * bottom_c()), mirroring tools/PcTools/src/kilnctrl/ramp_assist.py's
     * z.credit_s accrual (~line 301) exactly: `credit += weight * dt`.
     * ALWAYS updated regardless of ramp_assist_cfg_enabled() -- see this
     * zone's lag_held_s comment just above for why (owner wants visibility
     * with assist off); see profile_executor.c's dwelling-transition code
     * for why SPENDING this is gated even though banking it is not.
     * Reset to 0.0f every time a dwell is entered (spent once, whether or
     * not the spend was actually applied to the dwell timer -- same
     * "z.credit_s = 0.0" unconditional reset ramp_assist.py's DwellStep
     * branch uses regardless of its own apply_dwell_credit flag). */
    float    dwell_credit_s;
    /* REMOVED (2026-09-03, opus review of commit 5312e14, "DEFECT 2"): this
     * field used to be a second "audit" accumulator, computed at the same
     * gate as dwell_credit_s above via its own separate cone_table_heat_
     * work_weight() call and its own separate `+=`. It was deleted rather
     * than kept, deliberately: both `+=` statements shared the same weight
     * function, the same band, the same target and the same accrual gate,
     * so it could only ever catch a copy-paste slip confined to ONE of the
     * two duplicate lines -- it was blind by construction to a wrong Ea, a
     * wrong band width, a wrong weight function, a wrong dt or a wrong
     * in-band predicate, i.e. every real shape DEFECT 1 (the 2x-too-large
     * credit) could take. PID_EXPANSION_PLAN.md sec 7.3.3 had described it
     * as "the audit-catches-a-scaled-regression property" for exactly one
     * mutation (an unweighted accrual line) that happened to touch only the
     * non-audit `+=` -- true of that one mutation, not of the property in
     * general, and indistinguishable from real protection without reading
     * this comment. Real protection against DEFECT 1 now comes from
     * test_profile_executor_prestart.c's independently hand-computed
     * weight pins (Arrhenius formula worked out by hand against the
     * documented Ea/R constants, NOT by calling cone_table_heat_work_
     * weight() and recording what it returns) -- see
     * test_dwell_credit_tick_accrues_while_lagging_in_band()'s comment. */
    /* Decision 71 (owner 2026-12-16): thermocouple RIDE-THROUGH, profile_executor_ridethru.c. A zone whose TC went hard-faulted while at
     * least one other zone TC still works keeps firing open loop at a neighbour-scaled duty instead of faulting the whole run. */
    bool     rt_active;       /* in ride-through: its own PID and guards are off, duty follows rt_follow */
    bool     rt_latched;      /* flapped (> RT_MAX_FAULTS faults this firing): stays in ride-through to the end */
    bool     rt_g4;           /* g4follow: the ride-through was entered by guard 4's hand-off (not a lost thermocouple); latched, cleared with the firing; shown as bit 3 (value 8) of the status ridethru */
    bool     rt_by_fall;      /* tcdrop: entered on a reading that fell implausibly fast (tc_reading_hold.h); returns by the neighbour rule, not by the validity debounce */
    bool     tc_held;         /* tcdrop: this tick's reading of the zone is a held (last trusted) value; set by the control tick, read by guards 7/3 and the autotune snapshot */
    uint8_t  rt_faults;       /* ride-through entries this firing */
    int8_t   rt_follow;       /* zone followed last tick, -1 = none (heat off) */
    bool     rt_no_model;     /* this zone or its neighbour has no valid persisted model: heat off (option C) */
    float    rt_recover_s;    /* continuous valid-reading time toward the 30 s recovery debounce */
    float    rt_lat_ref_c;    /* latched zone: reading when its plausible streak began (a reading that never moves is not taken back) */
    bool     rt_lat_moved;    /* latched zone: the reading changed during the streak */
    float    rt_last_duty;    /* last ride-through duty, the bumpless re-seed target */
    float    rt_ratio;        /* cached u_ff_faulted / u_ff_neighbour, clamped */
    float    rt_ratio_sp_c;   /* the setpoint rt_ratio was computed at (NaN = never) */
    int8_t   rt_ratio_nb;     /* the neighbour it was computed for */
    ridethru_win_t rt_win;    /* rtct: forced CT sampling window + payback (ridethru_window.h); lives in PSRAM with s_exec */
    /* TCGAP rule B (owner 2026-12-27): a zone that returns from a gap of at most RT_GAP_KEEP_MAX_S keeps its PID state (nothing runs the PID during a gap, so the state is the one it had when the gap began; only the derivative is re-based). */
    float    rt_gap_s;        /* age of the frozen PID state: grows while in ride-through, repaid 1 s per s of normal running (floor 0), so repeated gaps add up unless the zone ran normally in between */
    bool     rt_gap_forget;   /* something re-based or reset this zone's PID during the gap (a pause, a gain/model/mode reload): the return re-seeds as before */
    float    rt_ref_c;        /* last live calibrated reading while the zone ran normally: the plausibility reference of a return with no working neighbour */
    /* TCGAP rule F: a zone with no other working thermocouple holds its own mean PID duty for a limited time before the guard 6/7 fault. */
    float    rt_duty_ema;     /* mean of the zone's PID duty over the last few minutes (RT_DUTY_EMA_TAU_S), updated only while it runs normally */
    bool     rt_solo;         /* in the own-duty hold */
    bool     rt_solo_done;    /* the hold of this gap is used up: the next guard 6 trip faults as before; cleared when the zone returns */
    float    rt_solo_s;       /* time in the hold */
    float    rt_solo_limit_s; /* RT_SOLO_HOLD_S, or RT_SOLO_HOLD_J7_S when the zone reads the safety board's thermocouple */
    float    rt_solo_sp_c;    /* commanded setpoint when the hold began: a lower one ends the heat */
    float    rt_solo_duty;    /* the duty held (0 when the zone was above its setpoint) */
    /* tcstep (owner 2026-12-22): persisting reading-step NOTICE, profile_executor_ridethru.c tcstep_tick(). Never a fault, never gates anything. A reading that moves >= 25 C between two
     * 10 s samples and stays there for 60 s (against the pre-jump trend) latches ts_step_c (the signed size, C; 0 = none) for the rest of the firing; kept after the run ends until the next start. */
    float    ts_prev_c, ts_slope_c, ts_base_c, ts_d1_c, ts_move_c, ts_dmv_c; /* ts_dmv_c: the move of THIS tick's sample (0 on a tick that did not sample), read by the other zones' lid-versus-step test; the last sample (NaN none), the last sample-to-sample move (clamped, the trend), the pre-jump level, the offset at the jump sample, the last move unclamped */
    int16_t  ts_step_c;       /* latched notice: signed size in C, 0 = none */
    uint16_t ts_n;            /* serial of the shared sample this zone took last (a held or invalid zone skips samples and falls behind) */
    bool     ts_contig;       /* its last two samples were consecutive shared samples (ts_dmv_c covers exactly one interval) */
    uint8_t  ts_state, ts_k;  /* 0 idle, 4 priming after a gap (the first sample is skipped), 1 candidate, 2 spike returned or lid-style fall (suppress), 3 latched; samples since ts_base_c */
    tcn_t    tcn;             /* TCNOISE (docs/sim/TCNOISE_STUDY.md): the reading-follows-own-heater detector, tc_noise_detect.h. Advice only: never a fault, never a gate, never a change of a reading; the latch is kept after the run until the next start. An all-zero state is valid (the run start memsets the zones). */
} zone_runtime_t;

/* TODO relay/IO segments: per-segment runtime tracking, one slot per
 * profile_segment_t index. See s_exec_state_t.io_segs's own doc comment for
 * why this has to be its own array rather than folded into segment_index. */
typedef struct {
    bool active;      /* this segment has been started (io_seg_start()) and not yet finished
                        * (io_seg_finish()) -- false for every ZONE_RAMP segment always */
    bool is_relay;    /* true = kiln relay 1-4 (relay_authority-gated, sweep_unowned_relays()-
                        * visible); false = general-purpose IO_1..IO_7 (kiln_io_set_io(), no
                        * ownership/sweep concept -- see kiln_io.h) */
    uint8_t target;   /* relay 1-4 or IO_1..7 index, already validated at save time
                        * (profiles_http.c's validate_io_segment()) and re-validated at run
                        * start (relay_io_target_is_zone_owned() below) */
    bool blocking;    /* copy of profile_segment_t.io_blocking, decoded once at start so
                        * io_segs_tick() doesn't need the profile segment back */
    bool state_on;    /* what is physically driven: false while a gated ON was dropped (F5HOLDER LOW-4) */
    bool wants_on;    /* what the profile asked for; io_segs_tick() retries a dropped ON through the gate */
    bool leave_on_at_end; /* copy of profile_segment_t.io_leave_on_at_end -- see
                            * io_seg_finish()'s doc comment for exactly when this is honored */
    float remaining_s;    /* counts down from dwell_min*60 while active && !blocking;
                            * meaningless for a blocking segment, which is finished by the
                            * segment-stepping block itself, not by io_segs_tick() */
    /* AUDIT_CONTROL_EXECUTOR MED-2: a PAUSE forces the output OFF (io_segs_pause_all_off()) but must
     * not cancel a still-running non-blocking segment. resume_pending marks such a segment (active is
     * false while paused); remaining_s keeps the unfinished time and resume_on the requested state.
     * io_segs_resume_pending() restarts it on the first RUNNING tick. Cleared by every other stop path. */
    bool resume_pending;
    bool resume_on;
} io_seg_runtime_t;

/* g4follow rule E: one zone's rolling element-current window. Constants: docs/sim/G4FOLLOW_STUDY.md section 11. */
#define G4F_WIN_BUCKETS 12          /* 12 buckets of 10 s = the last 120 s */
#define G4F_WIN_BUCKET_S 10.0f
#define G4E_SAMPLE_MIN_A 0.5f       /* a relay-on tick counts as an on-current sample from this current (the sim study's value) */
#define G4E_MIN_ON_S 20.0f          /* fewer relay-on seconds than this in the window: not enough samples, the zone is not compared */
#define G4E_CUR_FLOOR_A 1.5f        /* own and every compared peer's window mean must reach this (the existing absolute present-current floor) */
/* Coordinator ruling H1 2026-12-24: the old 0.85 sat inside normal spread (elements after a partial replacement differ 10 to 20 %, the current sensor gain is not corrected per channel,
 * supply legs differ by a few percent), so a healthy zone with a false-low thermocouple could be handed off and over-fired (section 10: up to +6.26 cone). Anything between the old and new
 * thresholds faults as on dev. NORM: every zone involved has a coil_power_w, current / nameplate is compared; anchors: the weak small-element rows (0.6 and 0.4 of nameplate). */
#define G4E_WEAK_RATIO_NORM 0.75f   /* own current / nameplate at most this fraction of the peers' mean current / nameplate */
/* FALLBACK: some zone has no coil_power_w (the wizard never sets it; 0 means equal share), plain currents are compared, and zones may have different element wattages, so the margin is wider.
 * Anchor: the weak-element row measured 8.4 / 14.0 A = 0.60 (and the small-element rows 0.6 / 0.4 of nameplate). A correctly sized element 0.7 of the others is NOT handed off in fallback mode. */
#define G4E_WEAK_RATIO_FALLBACK 0.65f /* own plain current at most this fraction of the peers' mean current */
typedef struct {
    float as[G4F_WIN_BUCKETS];      /* amp-seconds of the relay-on samples in each bucket */
    float on_s[G4F_WIN_BUCKETS];    /* relay-on seconds of the samples in each bucket */
    float t_in_s;                   /* seconds elapsed in the newest bucket */
    uint8_t idx;                    /* newest bucket */
} g4f_win_t;

/* onezone1a: J7 witness state (about 60 B, in s_exec which lives in PSRAM). ring = ten 30 s means of the J7 reading (the arrival_settle_tick pattern), rate = C/min across the full window once nb == 10. */
#define EXEC_J7W_BUCKET_S 30.0f
#define EXEC_J7W_BUCKETS 10
#define EXEC_J7W_RISE_MAX_C_PER_MIN 0.3f /* twice THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN: the study's measured stall bar (a 0.15 floor is a coin flip, ONEZONE_STUDY 9.5) */
#define EXEC_J7W_MIN_ZONE_C 600.0f       /* the zone reading must be at least this (guard 1's own g1ct floor) */
#define EXEC_J7W_MIN_SLOPE_C_PER_MIN (-0.5f) /* the guard 1 window slope must be at least this (not falling fast) */
#define EXEC_J7W_MIN_WINDOW_DELTA_C (-1.0f)  /* the guard 1 window's own end-to-end change must be at least this */
#define EXEC_J7W_MIN_LAST90_C (-0.75f)       /* J7 newest bucket minus the bucket three back */
#define EXEC_G4_ONCUR_NONE 1.0e6f   /* g4_oncur_age_s: no on-current seen yet this run */
#ifndef EXEC_NOCTHOT_LIMIT_H
#define EXEC_NOCTHOT_LIMIT_H 30.0f /* NOCTHOT: hours at the rail (600 C or more) a zone without any current sample may be held off guard 1 by the relief while the whole kiln is at full power. 30 h is the smallest grid value at which a cone 10 firing of a kiln at its ceiling (it gains about 3 cones per day there) is not ended short (20 h ended the as-run cone 10 row 0.8 cone short); with the peers condition (H1) 26 of 36 healthy sensor-less rows end as the sensor kiln, the others end finished short earlier; the price is a dead zone running on to 34 h before the finish-short (docs/sim/NOCTHOT_STUDY.md 8, 8.1, 9). The value is pinned by test_nocthot_executor (20 h must fail) */
#endif
#define EXEC_NOCTHOT_LIMIT_S (EXEC_NOCTHOT_LIMIT_H * 3600.0f)
#define EXEC_NOCTHOT_PEER_DUTY 0.90f /* NOCTHOT H1/M4: the relief needs the zone's HIGHEST peer's commanded duty (running mean over EXEC_NOCTHOT_DUTY_TAU_S) at or above this (the mean of the peers at 0.85 sat on a knife edge on a healthy kiln after a restart near the top): a zone behind a low-reading thermocouple runs at full power while its peers, at their setpoint, throttle */
#define EXEC_NOCTHOT_DUTY_TAU_S 900.0f /* NOCTHOT H1: the time constant of that mean = guard 1's window */
#define EXEC_J7W_ONCUR_MAX_AGE_S 6.0f /* the element must have carried current within this many relay-on seconds of the trip tick. 30 s (first ruling) and 10 s (second) were set on an instant sim reading; the board reads a 1 s peak envelope, so a death shows as a fall only 2 to 4 s later (the age counts relay-on seconds of reading under 1.5 A, so a death within about this limit plus 3 to 4 s of the trip still ends finished short: docs/sim/ONEZONE_STUDY.md 9.13) */
typedef struct {
    float c;       /* the latest J7 reading while usable */
    bool usable;   /* fresh, valid, not borrowed, placement CHAMBER_AGREED, not held: this tick */
    uint8_t nb;    /* buckets in ring */
    float ring[EXEC_J7W_BUCKETS];
    float acc, acc_s;
    float rate;    /* C/min over the full window, valid when nb == EXEC_J7W_BUCKETS */
} j7w_state_t;

typedef struct {
    kiln_io_t *io;
    MAX31856BusClass *thermo_bus;
    SafetyLinkClass *safety;

    /* Guards every field below -- held only for a read/update, never across
     * a relay/thermo/safety call, same discipline as safety_link.h's
     * state_lock. */
    SemaphoreHandle_t lock;
    TaskHandle_t task;
    TaskHandle_t watchdog_task;
    volatile TickType_t last_tick_tick; /* updated every control-task iteration, regardless of run state -- guard 9 reads this */

    profile_exec_state_t state;
    profile_t profile; /* copy taken at profile_executor_run(); the saved
                        * original in profiles_http.c can change under us
                        * without disturbing an in-progress run */
    uint8_t profile_id;

    zone_runtime_t zones[MAX31856_CHANNEL_COUNT];
    float guard_sp_c[MAX31856_CHANNEL_COUNT]; /* g1ct G-P: each zone's own commanded setpoint as its guard saw it last tick (peers read it; 0 = not yet written) */

    uint8_t segment_index;
    bool dwelling;
    bool dwell_arrived_hot;      /* CL-03: dwell began with a zone above target+band (descending segment) */
    float hot_ref_c;             /* CL-03 bound: the hottest above-band zone's measured reading when the no-progress window last restarted (NaN: no window) */
    float hot_win_s;             /* CL-03 bound: seconds in the window without a fall of EXEC_HOT_WAIT_FALL_C */
    float hot_stop_c;            /* CL-03 bound: the stalled zone's measured reading when the wait ended by the bound (valid when hot_stop_zone >= 0) */
    uint8_t  hot_stop_seg;        /* CL-03 bound: the segment index the wait ended in (the notice shows only during that segment) */
    int8_t hot_stop_zone;        /* CL-03 bound: that zone's index, -1 = the wait never ended by the bound this run */
    float target_c;              /* shared setpoint, stepped incrementally each tick */
    uint32_t segment_elapsed_s;  /* shared; only advances while ramp-lock is satisfied */
    /* Sub-second carry (0..999 ms) behind segment_elapsed_s/total_elapsed_s: the whole-second
     * fields stay the wire/persist unit, but every tick's measured dt is accumulated in ms so
     * per-tick rounding no longer drifts them (firing review 2026-10-09 item 3). Not persisted:
     * a resume loses under 1 s. */
    uint16_t segment_elapsed_rem_ms;
    uint16_t total_elapsed_rem_ms;
    TickType_t prev_control_tick; /* for the *measured* dt_s pid.c/heater_output.c want */
    /* Heat-work estimate (zone_runtime_t::hw): true from the run's commit point until every zone's
     * estimate has frozen (zone fell 150 C below its peak). While set, the not-RUNNING branch of
     * executor_task_entry() keeps integrating the natural cool, using hw_prev_tick (stamped every
     * RUNNING tick and every cooling tick) for dt. RAM only. */
    bool hw_live;
    TickType_t hw_prev_tick;

    /* The rate the profile is COMMANDING the setpoint to move at, degC/s,
     * signed, recomputed by the segment-stepping block each tick and 0
     * whenever the setpoint is not being ramped (dwelling, ramp-lock holding,
     * or a step segment with no rate). Feeds the (dT_sp/dt)*tau/K_dc half of
     * TODO.md 6A.2's feedforward.
     *
     * Taken from the segment's commanded ramp rather than differentiated from
     * target_c tick to tick: the commanded rate is exact and noise-free, while
     * a tick-to-tick difference of target_c divides a ~0.03 degC step (100
     * degC/hr at 1 Hz) by a *measured* dt_s that jitters with I2C timing --
     * that quotient is mostly timing noise, and it would be multiplied by tau
     * (hundreds of seconds) before reaching the duty. */
    float target_rate_c_per_s;

    /* Ambient reference for the hold half of the feedforward term, captured
     * ONCE at firing start from the MAX31856's cold-junction sensor (TODO.md
     * 6A.2's "at firing start, not a constant"). Not re-sampled: the cold
     * junction sits on the board and warms up as the board and the room do, so
     * re-reading it would walk the hold term downward over a firing -- a slow
     * drift in commanded duty with no physical cause, exactly the artefact
     * feedforward exists to remove. What the term wants is the temperature the
     * kiln decays toward, and the best single measurement of that is the room
     * before the elements have put any heat into it. */
    float ambient_c;
    bool  ambient_from_cj; /* false = FALLBACK_AMBIENT_C was substituted, see run() */

    /* profile_exec_status_t.run_start_c/total_elapsed_s -- see that header
     * for what these feed. run_start_c is baseline_target_c from run(),
     * captured once and never touched again by the control loop.
     * total_elapsed_s is incremented alongside dt_s below, every RUNNING
     * tick regardless of ramp-lock, and simply not touched while PAUSED. */
    float run_start_c;
    uint32_t total_elapsed_s;

    /* PID_EXPANSION_PLAN.md Phase 7a: run-wide setpoint span for normalized
     * IAE (target_c is shared across every active zone, so the span is
     * computed once here rather than duplicated per zone). NAN until the
     * first RUNNING tick sets both from that tick's target_c. */
    float fs_target_min_c;
    float fs_target_max_c;
    uint32_t run_started_unix_s; /* time(NULL) at profile_executor_run(); 0 if unsynced */
    uint32_t run_start_tick_ms;  /* L12: FreeRTOS tick (ms) at profile_executor_run(): a run that started before the clock was set is dated from this when the clock arrives */
    /* True once this run's firing stats have been persisted (or a persist
     * was attempted) -- guards against writing NVS twice for the same run
     * (once at the DONE/FAULTED tick transition, again if the operator then
     * calls halt() to dismiss it) and against ever writing for a run that
     * never produced a single tick of data. Reset false at profile_executor_
     * run(). */
    bool fs_persisted;
    /* True from the moment a finished run's record is built (under the lock)
     * until its trace flush, firing-stats persist and adaptive_tune_run_end()
     * (all outside the lock) are done. profile_executor_run() refuses while it
     * is set, and while a DONE run is not yet finalized: a start in that
     * window would reset the per-run fields (stretch_total_s, finish_short_run,
     * zone accumulators) that the run-end path still reads for the finished
     * firing, or skip that firing's record entirely. */
    bool run_end_busy;

    /* E3g (AUTOTUNE_ALL_ZONES.md "E3 split"): executor autotune run. at_run marks the CURRENT run (set at
     * start, rewritten by every start, so a normal start clears it): RAM-only profile (profile_id
     * PROFILE_EXEC_AT_PROFILE_ID, never in the store, no live-profile pickup, no warm start), per-zone gain and
     * range overrides in at_zone[], FF and coupling off (Q3), no firing-stats record, no adaptive_tune harvest
     * (Q16), no gain reload, pause refused, resume refused (Q15). at_board_lock outlives the run (the hand-over
     * gap): every other profile start is refused while it is set; cleared by halt() or the engine
     * (profile_executor_at_board_lock_set). Both stay false in a normal run; s_exec is PSRAM. */
    float    ts_clock_s;   /* tcstep: the ONE shared 10 s sample clock (seconds toward the next sample); every zone samples on the same tick */
    uint16_t ts_n;         /* tcstep: serial of the latest shared sample */
    bool     ts_due;       /* tcstep: this executor tick is a shared sample tick */
    bool at_run;
    bool at_board_lock;
    bool at_aux_enabled;
    uint8_t at_relay_mask;                   /* E3o (M4): the zones the engine drives in the relay phase (executor IDLE): reported to the Pico as ACTIVE at at_relay_c (S2 covers them) */
    bool at_stop_off;                        /* M1: set by an operator Stop in the relay phase (executor IDLE, engine active): zone_off_pending_retry() then keeps and re-writes RELAY_OWNER_AUTOTUNE pending-OFF bits every tick; cleared with the board lock, by the 120 s backstop and at every run start. Private state, not in the status struct */
    float at_relay_c;
    TickType_t at_hb_tick;                   /* E3o (M1): the engine's relay-phase heartbeat (0 = none yet); set at the hand-over stop and by every relay tick; the idle branch forces the autotune relays off 120 s after it goes stale */
    TickType_t at_last_snap_tick;            /* E3k backstop: last profile_executor_at_snapshot() call (or the start); the tick halts a RUNNING autotune run 120 s after it */
    const profile_t *at_req_prof;            /* posted by profile_executor_run_autotune(), read by run() for the poster only */
    const profile_exec_at_cfg_t *at_req_cfg;
    TaskHandle_t at_req_task;                /* the posting task: only it may use the request */
    /* Run-time copy of the per-zone overrides (the engine and E3i re-read the gains). */
    struct { float kp, ki, kd, pid_range_c; } at_zone[MAX31856_CHANNEL_COUNT];
    /* E3i: per-zone bootstrap PI state for an autotune run's bootstrap zones (profile_executor_at_boot_pi.c). enabled is
     * false for every zone of every normal run (rewritten by every start), so nothing adapts outside a bootstrap zone.
     * ramp_rate is the last non-zero |ramp rate| seen before a hold; unwound latches the once-per-dwell ramp-to-hold unwind; primed
     * = a previous tick's relay and duty exist to pair with this tick's reading (see profile_executor_at_boot_pi.c). */
    struct { boot_pi_t bp; float ramp_rate_c_per_s; bool enabled, unwound, primed; } at_bp[MAX31856_CHANNEL_COUNT];
    float g3_noi_s[MAX31856_CHANNEL_COUNT]; /* g3lag MED-1: relay-on seconds (fresh link) with CT current below the weld threshold since current was last seen; cleared at start */
    float g3_on_a[MAX31856_CHANNEL_COUNT]; /* g3lag M1: highest CT current seen with the zone relay on THIS run (cleared at start) */
    /* ctnormdrift: stored-normal-current drift notice (advice only, never gates or trips). Per zone: seconds the relay has been
     * on in the current stretch, qualifying on-seconds and amp-seconds of the current 60 s window; ctn_mask bit zi = notice set.
     * Cleared at every run start (profile_executor_run.c), never by pause/resume. */
    float ctn_stretch_s[MAX31856_CHANNEL_COUNT];
    float ctn_on_s[MAX31856_CHANNEL_COUNT];
    float ctn_as[MAX31856_CHANNEL_COUNT];
    float ctn_mean_a[MAX31856_CHANNEL_COUNT]; /* the window mean that last set or held this zone's ctn_mask bit (0 when clear) */
    uint8_t ctn_mask;
    /* G12 "no current" notice (advice only; see nocur_tick() in profile_executor.c): per zone, seconds the relay has been on in a row, usable on-seconds
     * below the CT threshold, and usable on-seconds at or above it while the notice is set. ncn_mask bit zi = notice set, ncn_seen_mask = on-current
     * was seen this run, ncn_ok_mask = the zone has had a usable CT sample this run. k4_closed_s = how long the safety relay (K4) has been known closed.
     * Cleared at every run start with the g3/ctn state, never by pause/resume; the notice is kept until the next start. */
    float ncn_run_s[MAX31856_CHANNEL_COUNT];
    float ncn_acc_s[MAX31856_CHANNEL_COUNT];
    float ncn_clr_s[MAX31856_CHANNEL_COUNT];
    uint8_t ncn_mask, ncn_seen_mask, ncn_ok_mask;
    uint8_t cts_mask; /* SENSOR-SILENT: bit zi = the zone's configured current sensor gave no usable sample for EXEC_CTS_SET_S relay-on seconds this run (notice only; cleared by any usable sample and at run start) */
    float cts_s[MAX31856_CHANNEL_COUNT]; /* SENSOR-SILENT: relay-on seconds without a usable sample while the safety link is up (reset by a usable sample) */
    uint8_t g4_stretch_mask, g4_prevon_mask, g4_seen_mask, g4_sample_mask; /* g4ct: bit zi = the sensor read on-current in the zone's most recent relay-on stretch (MED-2) / the relay was on the previous tick / the sensor read on-current with the relay on at some time this run (HIGH-1); g4_sample_mask (G4CLIMB): the zone's sensor delivered a usable sample (any relay state, any value) at some time this run, so a fitted sensor that reads 0 A all run is not taken for 'no sensor'; 4 bytes in all, cleared at run start */
    float g4_oncur_age_s[MAX31856_CHANNEL_COUNT]; /* onezone1a: relay-on seconds since the sensor last read on-current (0 = this relay-on sample); EXEC_G4_ONCUR_NONE at run start (no evidence yet). Relay-off time does not age it. */
    float g1nc_od[MAX31856_CHANNEL_COUNT]; /* NOCTHOT H1: per zone, running mean (time constant EXEC_NOCTHOT_DUTY_TAU_S) of the highest peer's commanded duty while the zone had no current sample; cleared with g1nc_s. PSRAM. */
    float g1nc_s[MAX31856_CHANNEL_COUNT]; /* NOCTHOT: per zone, run seconds at the rail at or above 600 C while the zone had never delivered a usable current sample (the relief hold-off time, capped at EXEC_NOCTHOT_LIMIT_S); cleared at run start with g4_sample_mask (a power-cut resume is a new run start: the count begins again, so a limit of 30 h can be used up once more per power cut), kept over pause and resume. PSRAM (s_exec). */
    bool ncn_estop; /* L2: the E-stop flag was set when a notice bit was set */
    /* g4follow rule E (docs/sim/G4FOLLOW_STUDY.md section 11): per zone, the last 120 s of relay-on element current (12 buckets of 10 s: amp-seconds and relay-on seconds). Live data only, never the stored normal. Cleared at run start (profile_executor_ncn_run_start). PSRAM (s_exec). */
    g4f_win_t g4f_win[MAX31856_CHANNEL_COUNT];
    plateau_hist_t plateau[MAX31856_CHANNEL_COUNT]; /* G4CLIMB: per zone, nine 5 min means of the guard-scale reading (52 B a zone, in PSRAM with the rest of s_exec); cleared at run start and with the zone's guard state */
    stallend_t stall_end; /* STALLEND: the 3 h stall window (about 2.5 KB, PSRAM with the rest of s_exec); reset at run start, resume and a live edit of the plan, and by stallend_tick on every restart condition */
    float k4_closed_s;
    bool k4_seen;
    /* WELD-REPORT (profile_executor_weld.h): the stuck-on relay check at a start and at a firing end. weld_notice_mask = the zones found stuck on, kept after the run until the next start check that finds none (PSRAM, no stored key). */
    weld_check_t weld;
    uint8_t weld_notice_mask;
    bool weld_end_pending; /* a checked firing: its DONE end keeps K4 until exec_weld_end_tick() has looked (or the window ran out) */
    TickType_t weld_end_since; /* when the DONE end kept K4 (release_profile_relay_claim()): the hold is bounded on this clock, not on a count of ticks */
    TickType_t weld_end_prev;  /* the last end look (weld_end_since before the first one) */
    TickType_t k4_prev_tick;
    /* E3h: per-zone delivered on-ticks (relay actually commanded on after min-on, load cap and authority) and the
     * RUNNING tick count since the last profile_executor_at_snapshot(); stretch flag of the last tick. */
    uint16_t at_on_ticks[MAX31856_CHANNEL_COUNT];
    uint8_t g1_alone_lost;                   /* TCTWO-ALONE: the zones that were lost while one zone was alone, until the hour is over (the end notice names them)*/
    float g1_alone_left_s;                   /* TCTWO-ALONE: seconds left of the hour after one zone alone still had a working thermocouple (0 = none): the heat the others missed shows after they are back */
    uint8_t at_held_mask;                    /* tcdrop M4: zones that read a held value since the last profile_executor_at_snapshot() */
    uint16_t at_ticks;
    bool at_stretching;
    bool at_end_hold_req;

    bool ramp_lock_held;
    bool schedule_held; /* E3z-F3: dwell-arrival wait this tick, never the ramp lock, never in an autotune run: the PID freezes a below-target zone's integral (pid_update_terms_ex) */
    uint8_t ramp_lock_lagging_mask;

    /* docs/audits/profile_executor_panic_2026-09-24.md production hardening:
     * exec_handle_mode_state_violation() sets this the first time
     * exec_mode_state_check() finds a violation on a given run, so a
     * violation that somehow persists tick to tick is forced to FAULTED
     * once, not re-forced (and re-logged) every tick. Reset false at
     * profile_executor_run(). mode_state_violation_count is NOT reset at
     * run start -- it is a lifetime-of-this-boot diagnostics counter,
     * reported over GET /api/profile_exec, so an operator or a bench script
     * can tell whether this class of violation has ever fired without
     * grepping the device log ring (which drops lines silently under
     * volume -- see CLAUDE.md). */
    bool mode_state_fault_latched;
    uint32_t mode_state_violation_count;

    /* PID_EXPANSION_PLAN.md sec 7.2: auto-stretch. Sec 7.1's ramp-lock
     * (already built) guarantees every ramp endpoint is eventually reached
     * on its own, by holding target_c/segment_elapsed_s still while a zone
     * is outside EXEC_RAMP_LOCK_BAND_C -- that guarantee is unconditional
     * and this feature does not touch it for a short/normal hold. What sec
     * 7.2 actually adds (profile_executor.c's segment-stepping code, gated
     * on ramp_assist_cfg_enabled()): once a lagging zone's lag_sustained
     * becomes true (the lock has held long enough that it would otherwise
     * hold indefinitely), target_c stops sitting fully frozen and instead
     * creeps forward at the slowest sustained-lagging zone's own
     * demonstrated achievable rate (ramp_assist_zone_achievable_rate_c_per_s(),
     * profile_executor_ramp_assist.c) rather than the commanded seg->
     * ramp_c_per_hr it cannot keep up with -- "extend the schedule to the
     * achievable rate" rather than stop-and-wait. It still only ever moves
     * target_c TOWARD seg->target_c, never past it (same "reached" clamp
     * the normal ramp path already used), so the hard-refusal-above-max-
     * temp guarantee (profile_executor_run.c's start-time check) and the
     * next segment's own target/shape (read fresh once this one reaches
     * seg->target_c and hands off to dwelling) are both untouched by this --
     * only the wall-clock time this segment takes changes. These two fields
     * only RECORD how much wall-clock time the lock has cost, in seconds
     * (during a stretch OR a strict hold), so that cost is a deliberate,
     * reported figure rather than an invisible side effect. Accumulated
     * only while ramp_assist_cfg_enabled() is true (see profile_executor_
     * ramp_assist.c's ramp_assist_stretch_tick()) -- with the flag off, the
     * lock still holds the setpoint exactly as it always has (7.1's
     * guarantee is unconditional), this just stops counting it as "assist".
     * Zeroed by profile_executor_run() like the rest of this struct's
     * per-run state. */
    float stretch_by_segment_s[PROFILE_MAX_SEGMENTS];
    float stretch_total_s;
    /* EA C3 (MED-2): seconds the arrival gate has held the dwell timer this run. Its own counter so a
     * ramp-time stretch (stretch_total_s) cannot eat the top-dwell arrival hold. Budget = stretch_max_pct
     * of planned time; stretch_total_s + arrival_wait_s is further capped at twice that. Zeroed per run. */
    float arrival_wait_s;
    /* EA C3: max (target - actual) recorded when the arrival gate's budget ran out. Per run. */
    float target_shortfall_c;
    /* EA C3: segment whose dwell the stall windows were last restarted for; -1 forces a restart
     * (run start, resume). */
    int16_t arrival_gate_seg;
    /* EA C3: a finish-short latch was set at some point this run (status flag, C6 learning exclusion). */
    bool finish_short_run;
    bool finish_short_quiet;     /* the peak ended with every driving zone at its planned heat work (within 0.35 cone): the flag is internal only (learning), nothing is told */
    uint8_t finish_short_zones;  /* zones the peak-end miss names (bit n = zone n), 0 when all or not known */
    /* WP-WZ weak-zone equal-miss release (profile_executor_weak_release.h). Per run; wzr.rel_mask = zones released from the
     * ramp lock / arrival gate for the rest of the run (one release per run). */
    wzr_state_t wzr;
    /* onezone1a: the safety thermocouple (J7) as witness for the one-zone guard 1 finish-short end. Written once per executor tick by j7w_tick(), zero-initialised, cleared at run start. */
    j7w_state_t j7w;
    wzr_cone_cache_t wzr_cones;
    uint8_t wzr_cand;          /* weaktop: this tick's sustained-lag (held back) zone mask from weak_release_candidates, 0 when none or not heating: gates the lead back-off */
    uint8_t wzr_backoff_mask;  /* weaktop: zones deliberately held back by the lead back-off this tick (set by weak_release_lead_tick): judged against their own commanded setpoint at the next ramp lock */
    uint8_t wzr_cand_seen;     /* weaktop: every zone that was a held-back candidate at some tick of this run (the laggards the lead end rule keeps judging after the hold ends) */
    bool wzr_lowered;          /* weaktop: a rule end lowered the shared target in this run: later ZONE_RAMP segments run at min(programmed, wzr_lowered_c) until one is at or below it */
    bool wzr_finish_req;       /* weaktop: the lead heat work ended the heating (wzr reason equal miss / lead cap); the stepping fragment finishes the dwell at once and keeps target_c */
    float wzr_lowered_c;       /* weaktop: the lowered shared target of that end */
    float wzr_low_c;           /* weaktop: the lowest usable reading among the held-back candidates at the last tick that had one (the back-off reference) */
    float wzr_nocand_s;        /* weaktop: seconds since the last tick with a held-back candidate (the back-off grace) */
    uint16_t lb_seg;           /* LEADBACK round 3: segment_index + 1 of the segment in which the (one) deferral of the run happened; used only as the latch (the later segments keep it): non-zero = the lead back-off is latched off for the rest of the RUN (once per run, not per segment); 0 = none (so a zeroed state is unlatched). Cleared at run start and run end, kept over a pause */
    uint8_t lb_verdict_mask;   /* LEADBACK round 3: the zones whose finish-short verdict was valid when it was deferred, kept for the rest of the run (cleared at run start and end and by a live plan edit): the ramp to hold segment change after a deferral must not void it */
    uint8_t lb_zone;           /* LEADBACK review: the zone of the deferred verdict; valid while lb_seg != 0 */
    bool lb_resp_done;         /* the one hour response test was taken */
    bool lb_reheat;            /* resumed after a pause: the clocks below wait until that zone reads lb_t0_c again, or stops climbing 10 C an hour (see LB_REHEAT_WIN_S) */
    float lb_t0_c;             /* its 10 minute mean at the deferral (C) */
    float lb_run_s;            /* RUNNING seconds since the deferral (pauses do not count) */
    float lb_resp_s;           /* RUNNING seconds since the deferral or since the last reading gap (the response test's clock) */
    float lb_need_s;           /* RUNNING seconds since the last hourly heat-work look */
    double lb_f_prev[MAX31856_CHANNEL_COUNT]; /* each zone's heat work at the last look; negative = none */
    bool lb_deferred_run;      /* second review M4: a verdict was deferred in this run; kept after the run has ended (the thermocouple hint of the end notice needs it), cleared at the next run start; lb_seg is the live latch and is cleared at the end */
    float lb_off_prev[MAX31856_CHANNEL_COUNT]; /* second review L2: each zone's cone offset at the last hourly look (a changed offset moves the heat work without any heating: that look is not a rate) */
    bool lb_gap;               /* LEADBACK review: after the deferral, some zone had no usable reading (held, in ride-through or no valid sample) on the last tick: when all read again after a gap of more than LB_GAP_MIN_S the response clock and the hourly heat-work look start again (nothing is judged across a long reading gap) */
    float lb_gap_s;            /* second review: length of the running reading gap */
    float lb_over_s;           /* running seconds since the last over-fire look */
    float lb_reheat_s;         /* running seconds of the present window of the wait after a pause; 0 = the next tick starts one */
    float lb_reheat_c;         /* the zone's mean reading over the first 5 minutes of that window */
    float lb_reheat_sum;       /* running sum of the readings of the 5 minute mean being taken (first or last 5 minutes of the window) */
    uint16_t lb_reheat_n;      /* and their count */
    uint8_t lb_gap_n;          /* clock restarts by a reading gap since the last judgement */
    bool lb_reheat_pause;      /* PAUSELIM: the recovery wait was started by a pause with no deferral: a window needs only LB_REHEAT_PAUSE_MIN_C of climb */
    bool paused_run;           /* PAUSELIM: this run was resumed from a pause (cleared at a start) */
    bool pause_end_waited;     /* PAUSELIM: a finish-short end was put off because of a pause: the 0.30 cone look runs (cleared at a start and at the end of a run) */
    bool lb_defer_tick;        /* LEADBACK round 3: the guard chain of this tick deferred a verdict: the trip is cleared, not escalated */
    bool pk_defer;             /* G4SAG-R1 (M6): PLATEAU-KNIFE deferred a verdict in this run (the zone still creeps toward the peak): the status shows the longer firing and the finish time uses the measured climb. One owner: the executor task writes it under the lock (finish_short_*_end), clears it at a run start, a run end and a live plan edit; get_weak_release only reads it */
    uint8_t pk_zone;           /* the zone of that deferral (valid while pk_defer) */
    float sagw_used_s;         /* G4SAG-WAIT: seconds this run has already waited out a dip (at most SAGW_BUDGET_S in all) */
    float sagw_last_s;         /* run time of the last wait judgement (-1 = none); a gap above SAGW_GAP_MAX_S starts a new wait (the climb was back to normal in between) */
    uint8_t sagw_mask;         /* the zones waiting out a dip now (valid while sagw_last_s is recent) */
    uint8_t lb_why;            /* why lb_deferred_run was first set: 1 = the lead back-off withheld heat (LEADBACK), 2 = the kiln creeps toward its peak (PLATEAU-KNIFE), 3 = the ending waits out a dip (G4SAG-WAIT; a later creep changes it to 2, the event of the run is written once, for the first reason); 0 also stands for 1; picks the dashboard text and the event note */
    float wzr_arr_s[MAX31856_CHANNEL_COUNT]; /* seconds each zone has been not-arrived at the dwell gate (sustained-lag rule for the arrival path) */
    bool hh_arrived;           /* peakfix part H: every driving zone has arrived once in this dwell (latched; cleared at dwell entry, live edit, pause, run start) */
    float hh_wall_s;           /* peakfix part H: seconds of this dwell since that first arrival */
    uint16_t hh_end_s;         /* peakfix part H: this run's peak hold ended on heat work after this many seconds from the first arrival (0 = it did not; 65535 = ended by the median zone's heat work before the median zone had arrived: no length is told); per run */
    bool hh_median_end;        /* ARRGATE: the heat-work tick of THIS tick ended the peak hold through the median zone (read by arrival_gate_peak_end, cleared there and at run start) */
    bool hold_clock_started;   /* witness peak segment: the median zone has arrived, so the hold timer runs although the arrival gate (and the guards) still wait for the laggards */
    bool resume_step;          /* PAUSEFIX: a resume is pending its first tick: the shared setpoint is stepped back to the coldest driven zone once the readings are fresh */
    bool resume_climb;         /* PAUSEFIX: the hold's setpoint is climbing back from the stepped-back value to the hold target; the hold timer waits meanwhile */
    bool arrival_budget_out;   /* M1: the arrival gate opened because the stretch budget was spent while a zone was still outside its band (this run); a PEAK hold ending low is told as finish_short only then */
    bool arrival_gate_waited;  /* last arrival_gate_tick result (the arrival-path release clock counts only while the gate really waits) */

    /* PID_EXPANSION_PLAN.md sec 7.3: dwell credit -- last spend actually
     * applied to a dwell's timer, in seconds. 0.0f for the whole life of a
     * run that never lagged near a target, AND (load-bearing) 0.0f for the
     * whole life of a run started with ramp_assist_cfg_enabled() false --
     * per-zone dwell_credit_s (zone_runtime_t) still banks and is still
     * reset at every dwell entry with the flag off (reporting stays live),
     * this field specifically only reflects what was actually SPENT against
     * segment_elapsed_s/dwell_min, which is the one piece gated on the flag.
     * See profile_executor.c's dwelling-transition code (the "if
     * (s_exec.target_c == seg->target_c)" branch) for where this is set,
     * and ramp_assist_dwell_credit_spend() (profile_executor_ramp_assist.c)
     * for the arithmetic -- min() across every active, non-faulted zone's
     * own dwell_credit_s, because unlike ramp_assist.py's per-zone
     * simulated dwell timers, this executor has exactly ONE shared
     * segment_elapsed_s/dwelling pair across every zone (see this struct's
     * doc comment further up): applying the smallest zone's earned credit
     * is the conservative choice -- no zone is ever credited for heat work
     * it did not itself accrue. Zeroed by profile_executor_run() like the
     * rest of this struct's per-run state.
     *
     * EXTENDED (2026-09-03, sec 7.6, bounded in-dwell credit): this field is
     * now specifically the ENTRY portion of a dwell's total spend -- the
     * one-time snapshot taken exactly as before. It no longer alone decides
     * how long the dwell is shortened by; profile_executor.c's dwelling-
     * transition code combines it with live in-dwell top-up (ramp_assist_
     * dwell_credit_peek_min_s()) via ramp_assist_dwell_credit_total_spend_s(),
     * bounded by dwell_credit_cap_s below. This field itself is still only
     * ever written once per dwell, at entry -- do not start writing it every
     * tick, or the "last spend actually applied" reporting semantics this
     * comment describes break. */
    float dwell_credit_applied_s;
    /* PID_EXPANSION_PLAN.md sec 7.6: fixed cap on THIS dwell's total credit
     * spend (entry + in-dwell top-up combined), computed once at dwell entry
     * as nominal_dwell_s * EXEC_DWELL_CREDIT_MAX_FRACTION and never changed
     * again until the next dwell entry recomputes it. See EXEC_DWELL_CREDIT_
     * MAX_FRACTION's own doc comment for why that fraction is safe. Zeroed
     * by profile_executor_run() like the rest of this struct's per-run
     * state. */
    float dwell_credit_cap_s;

    /* zones_config_generation() as of the last time this run read zone
     * settings (TODO.md 6A.7, "config reload while running"). Comparing one
     * counter per tick is what keeps the reload free on the ~always-taken
     * path: an unchanged generation means not a single getter, and therefore
     * no NVS-backed struct walk, runs in the control loop. Polling rather
     * than a callback from zones_http.c on purpose -- a callback would apply
     * an edit from the HTTP task's context, mid-tick, between this task's
     * decide and apply passes; polling makes every config change land at one
     * known point in the tick, with the executor's own lock already held. */
    uint32_t config_generation;

    /* live_profile_generation() as of the last time this run polled the
     * live-edit working slot (docs/LIVE_PROFILE_EDIT.md pass 1, section
     * 3) -- same one-counter-per-tick poll shape as config_generation just
     * above, so an unedited run pays nothing beyond the comparison. Zeroed by
     * profile_executor_run() like the rest of this struct's per-run state;
     * an edit fork()ed before this run started is picked up on its very
     * first tick because live_profile_generation() already differs from 0. */
    uint32_t live_edit_generation;

    /* MEDIUM-3 (review): the last DEFINITIVE live-edit refusal this run has
     * seen -- window or HARD-validate (never "not applicable"/malloc/not-
     * running, none of which are definitive, see profile_live_pickup_
     * should_advance_generation()'s doc comment). Pass 1 has no HTTP route
     * to surface this (a bare ESP_LOGW was the only trace before this
     * fix); pass 2's planned GET /api/profile/live is expected to read it.
     * Cleared back to !valid at the START of every run (profile_executor_
     * run(), matching every other per-run field in this struct) so a stale
     * refusal from a PREVIOUS firing can never be reported against this
     * one. */
    struct {
        bool     valid;
        uint32_t generation;              /* the live_profile_generation() value refused */
        profile_live_pickup_result_t result;
        char     err_msg[128];
    } live_edit_last_refusal;

    /* Every relay bit this run has ever been in a position to command, ORed
     * together and never cleared until the next run starts (TODO.md 6A.7's
     * unowned-relay sweep). This is what keeps the sweep from being a
     * board-wide "anything not currently owned gets opened" rule: relays 1-4
     * are also reachable from the dashboard's manual /api/relay and the UART
     * bridge's SET_RELAY, neither of which consults the executor, and a relay
     * this run never touched is somebody else's to hold closed. The sweep only
     * ever opens contacts this run itself put in play and can no longer name --
     * see sweep_unowned_relays(). */
    uint8_t claimed_relay_mask;

    /* Spare-relay WP-3 (docs/SPARE_RELAY_ONOFF_PLAN.md): aux outputs this run
     * drives. aux_claim_mask is the set of aux relay bits (bit = relay - 1)
     * the run took over at start -- every aux ENABLED at that moment -- and it
     * is also ORed into claimed_relay_mask, so the existing claim/release/
     * pause-to-MANUAL/sweep machinery covers them with no second code path.
     * It stays set until the run-end OFF write has actually succeeded
     * (force_aux_relays_off()), which is also what makes aux_off_pending the
     * retry latch for a write that failed. aux[] mirrors the per-zone on/off
     * fields (decision state, actuation-gate state) and is reset at every run
     * start; the real relay shadow is the other half of that pair, which is
     * why start forces every claimed aux OFF before the first decision. */
    uint8_t aux_claim_mask;
    bool aux_off_pending;
    /* Firing review item 4: zone relay bits whose OFF write failed (or whose
     * mask could not be read). Retried every non-RUNNING tick until a write
     * lands. */
    uint8_t zone_off_pending_mask;
    /* Review-2 MEDIUM-1: cadence latch for the RUNNING-state retry of pending OFF bits. */
    bool zone_off_pending_retry_seen;
    TickType_t zone_off_pending_retry_tick;
    struct {
        on_off_trigger_state_t trigger;
        bool actuated_on;
        float held_s;
        bool commanded_on; /* last level actually written (post authority gate) */
        uint8_t rule_reason; /* profile_exec_relay_denied_t, latest tick; status JSON only */
        float on_time_s;     /* seconds commanded ON this run; zeroed at run start only, not persisted */
        uint32_t switch_count; /* off->on commanded transitions this run; zeroed at run start only */
    } aux[AUX_OUTPUTS_COUNT];

    /* TODO relay/IO segments (owner's request, see profiles_http.h's
     * profile_seg_kind_t doc comment): independent per-segment tracking
     * alongside the single segment_index/dwelling ramp-machine above.
     * "Alongside" is the operative word -- a non-blocking segment is applied
     * and the shared schedule advances PAST it on the same tick (see the
     * segment-stepping block's PROFILE_SEG_KIND_RELAY_IO branch), so by the
     * time its own hold time is still counting down, segment_index no longer
     * points at it at all. This array is the only place that knows such a
     * segment is still live. Indexed by segment number (0..segment_count-1),
     * reset to all-inactive at the start of every profile_executor_run(). */
    io_seg_runtime_t io_segs[PROFILE_MAX_SEGMENTS];

    /* Which GLOBAL fault this run asserted, if any -- so halt() clears
     * exactly that and nothing another caller may have separately asserted. */
    uint32_t global_fault_source; /* 0 = none asserted by this run */
    char     fault_reason[96];
    int8_t   fault_zone; /* 0-based zone whose guard caused fault_reason, -1 when no single zone (or no fault) */
    /* Safety-link fix batch 2 (MED-1/MED-2): why the executor paused ITSELF
     * (not an operator pause). Empty for an operator pause. Cleared on
     * resume/halt/start. Points at string literals only. */
    char     pause_reason[48];
    thermal_guard_trip_t fault_guard;

    /* Warm-start (PROFILES.md, owner request 2026-08-30) -- mirrors
     * profile_exec_status_t's fields of the same name, see that header for
     * what they mean. Set once in profile_executor_run(), read only by
     * profile_executor_get_status(). */
    bool     warm_started;
    char     warm_start_reason[128];
    uint8_t  warm_start_replayed_segments[PROFILE_MAX_SEGMENTS];
    uint8_t  warm_start_replayed_count;

    /* History ring buffer (TODO.md section 0 / 6A.9), now multi-zone -- see
     * profile_executor.h's doc comment on profile_history_entry_t and
     * history_slot_t's own comment just above for the sizing/PSRAM
     * reasoning.
     *
     * Heap-allocated from PSRAM (MALLOC_CAP_SPIRAM), NOT an inline array:
     * this board has been found running with single-digit-KB internal DRAM
     * free (project_esp_internal_dram_exhaustion.md) and PSRAM sits mostly
     * idle (8MB, ~8MB free in a typical GET /api/status snapshot), so this
     * is exactly the "place the buffer in PSRAM" case. Allocated lazily on
     * the first profile_executor_run() (history_buf_ensure_alloc(), profile_
     * executor_run.c) rather than at profile_executor_start() -- a board
     * that never fires a profile never needs the allocation at all. NULL
     * until that first allocation, and if heap_caps_malloc() ever fails
     * (logged at ERROR, once) -- every reader/writer must check before
     * touching it; a run still proceeds without history rather than fault,
     * since losing the graph is not a safety issue. Never freed: history
     * needs to survive from one run to the next (IDLE/DONE/FAULTED states
     * still serve the last run's buffer) for the life of the board. */
    history_slot_t *history;
    uint16_t history_count;
    uint16_t history_head;
    TickType_t history_run_start_tick;
    /* LCDIDLE: the whole-firing kiln temperature log (kiln_temp_log.h), 2880 B, in PSRAM with the rest of s_exec. Guarded by s_exec.lock. */
    int16_t klog_temp[KTL_SLOTS];
    int16_t klog_set[KTL_SLOTS];
    ktl_row_t klog_row[KTL_SLOTS]; /* WEBGRAPH-C: per-zone rows of the same log, 12960 B in PSRAM (s_exec is EXT_RAM_BSS_ATTR); under s_exec.lock */
    struct { float dsum[KTL_ZONES]; uint16_t dn[KTL_ZONES]; uint8_t g[KTL_ZONES]; } klog_acc; /* duty sum/count and last nonzero guard code per zone since the last sample; executor tick, under the lock */
    ktl_t klog;
    uint8_t klog_mask;  /* KLOG_MASK_SET | zones the log averages (bit z): the run's active, non-faulted zones, kept for the cooling after it; 0 = no run yet, every configured zone */
    uint8_t klog_rows_mask; /* WEBGRAPH-C L3: the zones the log ROWS carry (bit z): the run's active zones, faulted ones included (a heating-fault zone with a good thermocouple keeps its curve); only meaningful with KLOG_MASK_SET */
    float klog_live_c;  /* the newest kiln average (same mask), NAN = none valid; the LCD's "now" point */
    TickType_t history_last_sample_tick;
    /* WP5a review (Q1 a record): the zones whose saved peak trims profile_executor_run() dropped at THIS run's start
     * (bit z = zone z), why (profile_trim_verdict_t) and the first offending zone. Rewritten on every run start
     * under s_exec.lock -- 0/OK when nothing was dropped -- so a later clean run never reports a stale drop. */
    uint8_t trim_drop_mask;
    uint8_t trim_drop_why;
    uint8_t trim_drop_zone;
    /* WP7a (docs/WITNESS_CONE.md sec 4.6, 7): the witness record of this firing (pure module witness_record.c; PSRAM like the rest of
     * s_exec) and the credit-suppression segment. witness_seg is 0xFF (WITNESS_REC_SEG_NONE) until witness_setup names the peak
     * segment, is cleared at run start and kept for the run; on that segment the dwell-credit spend is forced to 0. Both are written
     * under s_exec.lock. Never initialise to a non-zero value in the definition (.data is full): profile_executor_start() sets 0xFF. */
    uint8_t witness_seg;
    witness_record_t witness;
} s_exec_state_t;

extern s_exec_state_t s_exec;
/* COOLING M1: what this firing did, as a run-length list (run_kinds.h), 264 B, in PSRAM. A separate object, not a s_exec_state_t field: a field adds to the struct and its offsets cost the executor task frame stack (check_executor_task_stack_budget). Guarded by s_exec.lock; cleared at a run start, kept after the run. */
extern runk_list_t s_runk;
/* atrelayct: the drift mask byte is written by the executor task and the autotune engine task (different zones' bits): bit-atomic updates, no lock across the two. */
#if defined(_MSC_VER)
#include <intrin.h>
#define CTN_MASK_SET(b) ((void)_InterlockedOr8((char volatile *)&s_exec.ctn_mask, (char)(b)))
#define CTN_MASK_CLEAR(b) ((void)_InterlockedAnd8((char volatile *)&s_exec.ctn_mask, (char)~(b)))
#define EXEC_MASK_SET(f, b) ((void)_InterlockedOr8((char volatile *)&s_exec.f, (char)(b)))
#define EXEC_MASK_CLEAR(f, b) ((void)_InterlockedAnd8((char volatile *)&s_exec.f, (char)~(b)))
#else
#define CTN_MASK_SET(b) ((void)__atomic_fetch_or(&s_exec.ctn_mask, (uint8_t)(b), __ATOMIC_RELAXED))
#define CTN_MASK_CLEAR(b) ((void)__atomic_fetch_and(&s_exec.ctn_mask, (uint8_t)~(b), __ATOMIC_RELAXED))
#define EXEC_MASK_SET(f, b) ((void)__atomic_fetch_or(&s_exec.f, (uint8_t)(b), __ATOMIC_RELAXED))
#define EXEC_MASK_CLEAR(f, b) ((void)__atomic_fetch_and(&s_exec.f, (uint8_t)~(b), __ATOMIC_RELAXED))
#endif

/* ---- firing-history NVS blob and reboot-breadcrumb snapshot buffer
 * (moved from profile_executor_firing_stats.c's own region since both
 * types are also used directly by profile_executor.c call sites) ---- */

typedef struct {
    uint8_t count; /* 0..PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH */
    profile_firing_run_record_t runs[PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH]; /* runs[0] = newest */
} profile_firing_history_blob_t;

/* VERSIONLESS HAZARD (docs/audits/firing_history_blob_versioning_2026-09-07.md):
 * unlike zones_cfg_t (ZONES_CFG_VERSION + per-version decode in
 * zones_config_json.c/zones_config_store.c), this blob carries no version
 * byte, no CRC, and no migration path. firing_stats_load()'s only defence
 * is a raw hal_kv_get_blob() length check (`len != sizeof(*out)`) -- any
 * field added, removed, reordered, or resized in
 * profile_exec_firing_stats_t / profile_firing_zone_record_t /
 * profile_firing_run_record_t changes sizeof(profile_firing_history_blob_t)
 * and makes every existing on-flash "fs_<id>" key fail that check. That is
 * NOT a loud rejection: firing_stats_load() logs one ESP_LOGW and returns an
 * all-zero blob, and firing_stats_persist() calls it ignoring the bool
 * return ("empty blob on any failure -- still safe to prepend into"), so a
 * layout change silently DISCARDS every profile's persisted firing-history
 * ring on the next firing after a flash, with no operator-visible failure
 * beyond a log line. These asserts pin today's layout byte-for-byte so a
 * future edit here is a deliberate, visible build break instead of a silent
 * on-flash format change -- see the doc above for the extensibility options
 * this does NOT itself decide between. Values captured 2026-09-07 with a
 * standalone MSVC layout replica (same discipline as zone_cfg_v21_t's own
 * frozen-snapshot asserts in zones_config_json.h), not guessed. */
_Static_assert(sizeof(profile_exec_firing_stats_t) == 64,
               "profile_exec_firing_stats_t changed size -- see the VERSIONLESS HAZARD comment above");
_Static_assert(sizeof(profile_firing_zone_record_t) == 80,
               "profile_firing_zone_record_t changed size -- see the VERSIONLESS HAZARD comment above");
_Static_assert(sizeof(profile_firing_run_record_t) == 272,
               "profile_firing_run_record_t changed size -- see the VERSIONLESS HAZARD comment above");
_Static_assert(sizeof(profile_firing_history_blob_t) == 1364,
               "profile_firing_history_blob_t changed size -- see the VERSIONLESS HAZARD comment above");
_Static_assert(offsetof(profile_firing_run_record_t, profile_id) == 0,
               "profile_firing_run_record_t::profile_id moved -- see the VERSIONLESS HAZARD comment above");
_Static_assert(offsetof(profile_firing_run_record_t, profile_name) == 1,
               "profile_firing_run_record_t::profile_name moved -- see the VERSIONLESS HAZARD comment above");
_Static_assert(offsetof(profile_firing_run_record_t, run_started_unix_s) == 20,
               "profile_firing_run_record_t::run_started_unix_s moved -- see the VERSIONLESS HAZARD comment above");
_Static_assert(offsetof(profile_firing_run_record_t, duration_s) == 24,
               "profile_firing_run_record_t::duration_s moved -- see the VERSIONLESS HAZARD comment above");
_Static_assert(offsetof(profile_firing_run_record_t, zone_mask) == 28,
               "profile_firing_run_record_t::zone_mask moved -- see the VERSIONLESS HAZARD comment above");
_Static_assert(offsetof(profile_firing_run_record_t, zones) == 32,
               "profile_firing_run_record_t::zones moved -- see the VERSIONLESS HAZARD comment above");
_Static_assert(offsetof(profile_firing_history_blob_t, count) == 0,
               "profile_firing_history_blob_t::count moved -- see the VERSIONLESS HAZARD comment above");
_Static_assert(offsetof(profile_firing_history_blob_t, runs) == 4,
               "profile_firing_history_blob_t::runs moved -- see the VERSIONLESS HAZARD comment above");

/* Tail-append migration hook (docs/audits/firing_history_blob_versioning_
 * 2026-09-07.md, option (b)): the ONE prior on-disk size firing_stats_load()
 * knows how to migrate forward, by zero-filling the tail rather than
 * discarding. Today this equals sizeof(profile_firing_history_blob_t)
 * exactly -- there is only one layout that has ever shipped, so the
 * migration path is unreachable right now, which is the point: this pass
 * adds the mechanism with zero behavioural change. The NEXT field addition
 * (e.g. start_temp_c, per this doc's section 1) must leave this constant at
 * 1364 while sizeof(profile_firing_history_blob_t) grows -- that is what
 * makes an old-size on-disk blob recognizable as "version 1" instead of
 * being silently discarded by firing_stats_load(). If a SECOND size-changing
 * edit lands before the first is flashed everywhere, this single-prior-
 * version scheme becomes ambiguous (see the audit's (b) risk paragraph) --
 * that is the point at which a real version byte (option (a)) is due, not a
 * second frozen constant here. */
#define PROFILE_FIRING_HISTORY_BLOB_SIZE_V1 1364u

typedef struct {
    run_state_snapshot_t snap;
    char name[PROFILE_NAME_MAX_LEN + 1];
    char reason[sizeof(s_exec.fault_reason)];
} run_snapshot_buf_t;


/* E3h: open-ended hold sentinel: ~136 years in minutes, dwell_min * 60 stays inside uint32_t. */
#define AT_HOLD_OPEN_DWELL_MIN PROFILE_EXEC_AT_OPEN_DWELL_MIN

/* E3h: halt body shared with profile_executor_at_stop_for_handover() (keep_at_lock keeps the board lock set). */
bool exec_halt_impl(bool keep_at_lock);
void exec_witness_look_due_tick(void); /* WP11: the ramp / late look latch, called each executor tick with s_exec.lock held (profile_executor_status.c) */
void exec_at_engine_dead_off(void); /* E3o (M1): the engine is dead in the relay phase: its relays off, its claims and K4 released */
void exec_at_relay_off_now(void); /* HIGH-1: a Stop in the relay phase: the autotune-owned relays OFF now, nothing released */

/* E3g (L5): an autotune run persists nothing, so it leaves no run_state breadcrumb. */
static inline void exec_run_state_note(run_state_phase_t phase, const run_state_snapshot_t *snap)
{
    if (!s_exec.at_run) run_state_note(phase, snap);
}
static inline void exec_run_state_note_progress(const run_state_snapshot_t *snap)
{
    if (!s_exec.at_run) run_state_note_progress(snap);
}

/* ---- feedforward / cross-zone coupling (profile_executor_feedforward.c) --- */
bool zone_load_model(uint8_t zi);
/* C3: for a zone with a loss model, re-reads K/tau at setpoint_c (zone_model_at) into ff_k_dc/ff_tau_s;
 * a no-op otherwise. Called each tick before zone_feedforward(). s_exec.lock held. */
void zone_refresh_ff_model_at(uint8_t zi, float setpoint_c);
void coupling_filter_tick(zone_runtime_t *zn, bool actual_valid_now, float dt_s);
uint8_t count_qualifying_coupling_neighbors(uint8_t zi);
float zone_feedforward(const zone_runtime_t *z, uint8_t zi, float setpoint_c, float rate_c_per_s,
                       float *out_hold);
void seed_bumpless_with_ff(zone_runtime_t *z, uint8_t zi, float u_desired);
/* G1QUICK-M4: the duty a bumpless reseed must reproduce: the PID's own duty while a probe forces the rail AND on the first tick after it ended (z->duty still holds the forced value); z->duty otherwise (bit-identical to before). */
static inline float exec_reseed_duty(const zone_runtime_t *z) { return (z->guard_state.g1_probe || z->duty_probe_forced) ? z->pid_duty : z->duty; }
float zone_taper_climb_rate(const zone_runtime_t *z, uint8_t zi, float target_c, float rate_c_per_s,
                            float segment_target_c);

/* ---- firing-statistics accounting / reboot breadcrumb
 * (profile_executor_firing_stats.c) ---------------------------------------- */
void firing_stats_zone_tick(zone_runtime_t *z, float target_c, bool dwelling, uint32_t elapsed_s,
                            uint8_t segment_index, float dt_s);
void firing_stats_snapshot(const zone_runtime_t *z, float setpoint_span_c,
                           profile_exec_firing_stats_t *out);
bool firing_stats_load(uint8_t profile_id, profile_firing_history_blob_t *out);
void firing_stats_persist(const profile_firing_run_record_t *rec);
bool firing_stats_maybe_finalize(profile_firing_run_record_t *out_rec);
void capture_run_snapshot(run_snapshot_buf_t *b);

/* Last-run-started RAM cache (PROFILE_SLOTS_100.md review LOW, "list
 * perf") -- see profile_executor_firing_stats.c's own section comment for
 * the full design. firing_stats_persist()/firing_stats_erase() (this same
 * file) are the only writers; profile_executor_status.c's
 * profile_executor_last_run_started_unix_s() is the only reader, consulting
 * the cache first and calling firing_stats_cache_store() itself on a miss
 * after doing the real (uncached) firing_stats_load()-based lookup. */
bool firing_stats_cache_lookup(uint8_t profile_id, uint32_t *out_started_unix_s);
/* L12: the clock as the run records see it: the UTC seconds, or 0 while the clock is not set (before 2020-01-01). Production reads time(NULL); a test may
 * replace the source (NULL restores it) to start a run before the clock is set and then let the clock arrive. */
uint32_t exec_utc_now_or_zero(void);
void profile_executor_set_utc_source_for_test(uint32_t (*fn)(void));
/* L12: the start time of the newest run of this profile that has a date (0 = none): an undated newer run does not hide an older date. */
uint32_t firing_stats_newest_dated_start(const profile_firing_history_blob_t *blob);
void firing_stats_cache_store(uint8_t profile_id, uint32_t started_unix_s);

/* ---- relay/IO segment machinery + guard escalation
 * (profile_executor_relay_io.c) --------------------------------------------- */
void apply_relay(uint8_t zi, bool want_on);
float profile_executor_guard_commanded_duty(bool heat_blocked, float intended_duty);
void profile_executor_ncn_run_start(void); /* L3: run start clears the no-current notice for every zone */
void exec_weld_arm_start(void); /* WELD-REPORT: arm the start check (run start and resume); a kiln without an own current sensor on an active zone is not checked */
size_t exec_weld_text(char *out, size_t cap, const char *name); /* WELD-REPORT: "<name>: relay stuck on. Breaker off, replace relay" */
float profile_executor_guard_duty_rail(uint8_t zi); /* G12: this zone's upper duty limit this tick (guards 1/2 judge at 0.85 of it) */
float profile_executor_guard_sanity_rate(float configured_rate_c_per_min, float target_rate_c_per_s);
float profile_executor_guard_sanity_rate_ex(float configured_rate_c_per_min, float target_rate_c_per_s,
                                            bool rate_is_stretch);
float profile_executor_guard_drift_band_c(float configured_drift_c, float lock_band_c, float actual_c,
                                          float raw_c, bool extend);
/* Guard 4's band without the calibration offset (the lock-widened rule above, shared). */
float ramp_assist_drift_band_base_c(float configured_drift_c, float lock_band_c, bool extend);
/* Stretch gap cap (owner 2026-12-14): actual_c + guard 4's lock-widened limit - 2 C. A heating stretch never
 * advances the target past this; the executor floors it at the current target. */
float ramp_assist_stretch_gap_cap_c(float actual_c, float configured_drift_c, float lock_band_c, float offset_c);
/* Min of the per-zone gap caps over the zones in lagging_mask AND valid_mask (INFINITY when none). offset_c[z] = actual - raw. */
float ramp_assist_stretch_cap_c(uint8_t lagging_mask, uint8_t valid_mask, uint8_t nzones, const float *actual_c,
                                const float *configured_drift_c, const float *lock_band_c, const float *offset_c);
/* The target after one stretched tick: advances at min(stretch rate, commanded rate); a heating stretch (direction > 0)
 * is also held at cap_c but never below target_c (INFINITY = no lagging zone with a reading). Cooling is uncapped. */
float ramp_assist_stretch_target_c(float target_c, float direction, float stretch_rate_c_per_s,
                                   float commanded_c_per_s, float dt_s, float cap_c);
/* This zone's OWN commanded setpoint rate, to be passed to profile_executor_
 * guard_sanity_rate() in place of the shared s_exec.target_rate_c_per_s --
 * see that function's definition (profile_executor_relay_io.c) for why the
 * per-zone approach-rate cap made the shared rate the wrong input, and why
 * an uncapped zone (cap_c_per_hr == 0) is bit-identical to before. */
float profile_executor_guard_zone_ramp_rate(float shared_rate_c_per_s, float cap_c_per_hr,
                                            bool still_approaching);
/* Plan step 8 -- ACTUATION-layer min_on_s/min_off_s enforcement for an
 * on/off zone, independent of on_off_trigger_decide()'s own hold timer (see
 * on_off_actuated_on/on_off_actuated_held_s's doc comment, zone_runtime_t).
 * Pure scalar function, same shape as this file's other small decision
 * helpers, so a host test can drive it directly with no zone_runtime_t/
 * s_exec in scope.
 *
 * *actuated_on / *held_s are the caller's persistent actuation-layer state,
 * mutated in place. decided_on is on_off_trigger_decide()'s verdict for this
 * tick. bypass_hold must be true exactly when the decision was driven by a
 * safety-relevant precedence level (fail-safe override, guard 5/6 trip, or
 * run not RUNNING) -- plan sec 3: the hold "sits... below the safety levels
 * so safety is never delayed by it," and this second, independent gate must
 * honor the same rule or it would reintroduce the very chatter/delay this
 * layer exists to bound out of the level it is supposed to be defending.
 * min_on_s/min_off_s of 0 hold nothing (matches on_off_trigger_decide()'s
 * own 0-means-not-configured convention -- the caller substitutes the plan's
 * 30s default before calling, same as it does for that module).
 *
 * Returns the actuated value (== *actuated_on after the call). */
bool profile_executor_on_off_actuation_gate(bool *actuated_on, float *held_s, bool decided_on,
                                            bool bypass_hold, uint16_t min_on_s, uint16_t min_off_s,
                                            float dt_s);

/* docs/ON_OFF_ZONE.md sec 6: whether an on/off zone's already-gated ON
 * verdict must be suppressed by max_simultaneous_relays THIS tick.
 * relays_on_count is how many relays the tick has already committed to ON
 * before this zone is considered -- the caller seeds it from the (already
 * cap-adjusted) heater decisions and grows it as on/off zones are granted,
 * which is what makes on/off zones the cap's last, unclaimed slots: a
 * heater's own claim was already final by the time any on/off zone is
 * looked at. cap == 0 is unlimited (never denies). Pure predicate, no
 * side effect, no deferral bookkeeping -- plan sec 6: "their denial is
 * logged rather than deferred." */
bool profile_executor_on_off_cap_denies(uint8_t relays_on_count, uint8_t cap);

/* docs/ON_OFF_ZONE.md sec 3/4/6/8 -- the ENTIRE per-zone, per-tick
 * on/off decision chain as one production function: on_off_trigger_decide()
 * (precedence, hysteresis, quasi-dwell) -> profile_executor_on_off_
 * actuation_gate() (independent actuation-layer min_on_s/min_off_s hold,
 * requirement 4) -> profile_executor_on_off_cap_denies() (max_simultaneous_
 * relays, on/off zones suppressed last). Factored out of profile_executor.c's
 * tick loop for the same reason profile_executor_guard_commanded_duty() and
 * this file's other small decision helpers were: direct host-test call-
 * ability against the REAL production chain, not a hand-written mirror of
 * it -- the tick loop's own "no seam to call just one tick" limitation
 * (test_ramp_lock_onesided.c's header comment) applies to the FreeRTOS task
 * loop's shape, not to what runs inside one zone's iteration of it, and
 * everything genuinely decision-shaped for an on/off zone now lives here
 * instead of inline in that loop.
 *
 * bypass_hold must be true exactly when *in describes a safety-relevant
 * transition (fail-safe override / guard 5-6 trip / run not RUNNING) --
 * same value on_off_trigger_decide() itself uses internally to decide
 * whether ITS OWN hold applies; the caller computes it once and passes it
 * to both, which is why it is a parameter here rather than re-derived.
 * relays_on_count/cap are this tick's already-tallied "how many relays are
 * ON before this zone is considered" and the configured cap (0=unlimited).
 *
 * Mutates *decide_state (on_off_trigger_decide()'s own state) and
 * *actuated_on / *actuated_held_s (the actuation-layer hold state) in place,
 * exactly as the two functions it calls would if invoked separately. */
typedef struct {
    bool actuated_on;  /* final verdict this tick -- what apply_relay() should be called with */
    bool cap_denied;   /* true if the cap suppressed an otherwise-ON verdict (for the caller's log line) */
} on_off_zone_tick_result_t;

on_off_zone_tick_result_t profile_executor_on_off_zone_tick(
    on_off_trigger_state_t *decide_state, bool *actuated_on, float *actuated_held_s,
    const on_off_trigger_input_t *in, bool bypass_hold, uint8_t relays_on_count, uint8_t cap);
/* UART trace for the on/off-zone bench-readiness decision -- see the
 * definition in profile_executor_relay_io.c for the full volume budget and
 * edge-trigger reasoning, and docs/audits/on_off_zone_bench_readiness_
 * 2026-09-08.md for the reading guide. */
void profile_executor_on_off_log_transition(uint8_t zi, const on_off_trigger_input_t *in,
                                             bool prev_decided_on, bool decided_on,
                                             bool prev_actuated_on, bool actuated_on,
                                             float held_prior_s, float held_s,
                                             uint16_t min_on_s, uint16_t min_off_s, bool bypass_hold,
                                             bool cap_denied);
/* True when *rule needs a temperature reading (enabled, temp_cmp != NONE) and
 * temp_ok is false. Callers fold this into failsafe_override: NaN compares
 * false in on_off_trigger_decide()'s axis_temp(), so with rule.invert it would
 * otherwise read as "satisfied" and command the relay ON on a dead sensor.
 * Shared by the zone and aux on/off input producers. */
bool profile_executor_on_off_temp_unusable(const on_off_trigger_rule_t *rule, bool temp_ok);
bool profile_executor_zone_drives_run(uint8_t zi);
/* Inputs to the shared on/off input builder that genuinely differ between the
 * zone and aux producers. failsafe_base is the producer's own run-ending terms
 * (zone: FAULTED || zone fault || per-zone authority; aux: config unreadable
 * || global authority); the builder adds the missing-temperature term. */
/* Field names are deliberately NOT the same as on_off_trigger_input_t's (the
 * src_ prefix): check_on_off_trigger_input_producers.ps1 greps for `.field =`
 * across production code, and a params field of the same name would satisfy it
 * from this wrapper's initialisers even if the builder never assigned the real
 * input field. */
typedef struct {
    bool failsafe_base;
    bool src_failsafe_state_on;
    bool src_guard_5_6_tripped;
    uint16_t src_min_on_s;
    uint16_t src_min_off_s;
    float src_hyst_c;
    on_off_trigger_rule_t rule;
    bool quasi_dwell;
    float temp_c;
    bool temp_ok;
    bool src_stretched_this_tick;
    float src_dt_s;
} on_off_input_params_t;
/* Seeds the two hold accumulators of one on/off output (decide-state held_s
 * and the actuation gate's held_s) from relay_off_tracker for the physical
 * relay(s) in relay_mask: time since the last ON-to-OFF transition, or
 * ON_OFF_HOLD_SETTLED_S if that relay has not been ON since boot. Every reset
 * site uses this instead of a bare ON_OFF_HOLD_SETTLED_S, so min_off_s still
 * holds after a stop/restart or an aux disable/re-enable. */
/* Aux per-run reset (trigger, actuated_on, commanded_on, rule_reason, holds
 * seeded as above). Must be called with s_exec.lock held. */
void profile_executor_aux_reset_runtime(uint8_t aux_idx);
void profile_executor_on_off_seed_hold(on_off_trigger_state_t *decide_state, float *actuated_held_s,
                                       uint8_t relay_mask);
on_off_trigger_input_t profile_executor_build_on_off_input(const on_off_input_params_t *p, bool *bypass_hold_out);
on_off_trigger_input_t profile_executor_zone_on_off_input(uint8_t zi, bool failsafe_state_on, uint16_t min_on_s,
                                                           uint16_t min_off_s, float hyst_c, bool authority_blocked,
                                                           bool stretched_this_tick, float dt_s, bool *bypass_hold_out);
on_off_trigger_input_t profile_executor_aux_on_off_input(uint8_t aux_idx, const aux_output_t *ax, bool cfg_ok,
                                                          bool authority_blocked, bool stretched_this_tick,
                                                          float dt_s, bool *bypass_hold_out);
void force_zone_relay_off(uint8_t zi);
void force_all_relays_off(void);
void zone_off_pending_retry(void);
void zone_off_pending_retry_running(TickType_t now);
uint8_t exec_io_segment_relay_mask(void);
void exec_publish_step_relay_mask(void); /* lock held; refreshes the byte the link task reads */
uint8_t exec_owned_nonzone_relay_mask(bool aux_enabled_only);
uint8_t exec_owned_relay_mask(bool aux_enabled_only, bool *zone_mask_unreadable);
/* Spare-relay WP-3. aux_apply_relay() is the aux twin of apply_relay(): same
 * claim-before-gate, same authorized kiln_io_owner write, but gated by the
 * global relay_authority_on_blocked() (an aux has no zone). force_aux_relays_off()
 * writes OFF to s_exec.aux_claim_mask and resets aux[] -- the run-end OFF,
 * called from exec_enter_terminal_state() so every exit path gets it.
 * profile_executor_aux_tick() evaluates every claimed aux's rule for the
 * current segment; relays_on_count/cap are the load-cap bookkeeping the zone
 * loop already did (aux is suppressed last). All must be called with
 * s_exec.lock held. */
bool aux_apply_relay(uint8_t aux_idx, bool want_on);
void force_aux_relays_off(void);
void profile_executor_aux_fault_drop(bool pico_tripped); /* F1/F2: not-RUNNING fault drop, lock held */
void profile_executor_aux_tick(float dt_s, bool stretched_this_tick, uint8_t relays_on_count, uint8_t cap);
void release_profile_relay_claim(void);
bool relay_io_target_is_zone_owned(uint8_t relay_1_4, uint8_t *out_zone_index);
void io_seg_start(uint8_t idx, const profile_segment_t *seg);
void profile_executor_stale_log_reset(void); /* SAFETYFX10 I-3: re-arm the log-once stale-DIAG warnings per run */
void io_seg_start_pico(uint8_t idx, const profile_segment_t *seg, bool pico_tripped); /* F5HOLDERFX2 LOW-3 */
void io_seg_start_since_pico(uint8_t idx, const profile_segment_t *seg, uint32_t off_epoch_since, bool pico_tripped);
bool aux_apply_relay_pico(uint8_t aux_idx, bool want_on, bool pico_tripped);
void profile_executor_aux_tick_pico(float dt_s, bool stretched_this_tick, uint8_t relays_on_count, uint8_t cap,
                                    bool pico_tripped);
void io_seg_start_since(uint8_t idx, const profile_segment_t *seg, uint32_t off_epoch_since);
void io_seg_finish(uint8_t idx, bool honor_leave_on);
void io_segs_force_all_off(bool honor_leave_on);
void io_segs_tick(float dt_s);
void io_segs_pause_all_off(void);                    /* PAUSED tick: force off, keep unfinished non-blocking segments */
void io_segs_resume_pending(bool pico_tripped);      /* RUNNING tick: restart segments kept by a pause */
void io_segs_retry_on(bool pico_tripped);
/* Sets s_exec.state and clears the per-run scratch flags (dwelling,
 * ramp_lock_held) that only mean anything inside RUNNING/PAUSED -- see the
 * definition in profile_executor_relay_io.c for the full rationale. Use this
 * at every transition to FAULTED or DONE instead of assigning s_exec.state
 * directly; the caller still owns fault_reason/fault_guard/relay-off/claim-
 * release, which vary per site. Must be called with s_exec.lock held. */
void exec_enter_terminal_state(profile_exec_state_t st);
bool escalate_guard_trip(uint8_t zi, thermal_guard_trip_t reason, const char *detail);
/* finshort: a guard 4 drift trip that is the slow-kiln case (docs/sim/CAPG4_STUDY.md) ends the firing as DONE (reason WZR_DRIFT_END, no trip, no fault) instead of FAULTED, at the same tick.
 * Returns true when it ended the run; false = not that case, the caller escalates as before. Must be called with s_exec.lock held. */
bool finish_short_drift_end(uint8_t zi, thermal_guard_state_t *gs);
/* A zone the cross-zone guards leave out on both sides of a comparison: an on/off zone or a monitor-only zone (no heat commanded, or no setpoint). One rule for the guard input (peer_is_on_off) and for the plateau end's peer test. */
static inline bool exec_zone_exempt(bool on_off, bool monitor_only) { return on_off || monitor_only; }
/* onezone1a (docs/sim/ONEZONE_STUDY.md section 9, rule 1): a guard 1 HEATING_FAILED trip on a kiln with no other driving zone ends the firing as DONE (reason WZR_J7_END, finish_short, heat off, no fault)
 * when the safety thermocouple corroborates a stall (see j7w_end_ok for every condition). `ct_ev` = this tick's gin.ct_evidence (the zone has a usable current sensor). Must be called with s_exec.lock held. */
bool finish_short_g1_end(uint8_t zi, thermal_guard_state_t *gs, bool ct_ev, float meas_c, float lead_c);
/* G4CLIMB (docs/sim/G4FOLLOW_STUDY.md section 12): a guard 4 drift trip below the band at the rail, or a guard 1 HEATING_FAILED trip on a zone whose own current sensor shows current in the latest relay-on seconds, ends the firing
 * as DONE (reason WZR_PLATEAU_END, finish_short, heat off, no fault) when the zone has the plateau shape (profile_executor_plateau.h). Same tick as the trip. `ct_ev` = this tick's gin.ct_evidence, `meas_c` = gin.measurement_c.
 * Must be called with s_exec.lock held. Nothing else about the trip changes: a trip that is not accepted is escalated as before. */
bool finish_short_plateau_end(uint8_t zi, thermal_guard_state_t *gs, bool ct_ev, float meas_c);
/* TCTWO-ALONE: zone zi is the last working one (at least one other driving zone, and every one of them invalid or in ride-through, none faulted, none handed off by guard 4) and its own history is a kiln near its limit (the one-zone plateau shape). See thermal_guard_input_t.g1_alone_ok. */
bool exec_g1_alone_ok(uint8_t zi, float meas_c);
/* GLAZEHOLD-G1 (simple rule): past the program's highest peak, in a programmed fall or hold below it, a guard 1 or guard 2 trip of a zone at 600 C or more whose own element provably carries current ends the firing finished short
 * (WZR_GLAZE_END), heat off on the same tick, unless a stuck relay (current while commanded off) or a frozen thermocouple (reading unchanged) is already seen on a driving zone. Must be called with s_exec.lock held. */
bool finish_short_glaze_end(uint8_t zi, thermal_guard_state_t *gs, bool ct_ev, float meas_c);
/* LEADBACK round 3 (docs/sim/LEADBACK_STUDY.md Round 3): "the kiln cannot climb" is never concluded while the lead back-off withholds heat from a zone still under its setpoint. leadback_defer_end() is called by a finish-short verdict that
 * would end the firing: when the back-off is withholding (a zone with an offset of at least 1 C that reads under its setpoint) and no deferral happened in this segment yet, it latches the back-off off for the rest of the segment,
 * restarts the plateau histories and the stall window, clears `gs` (when given) and returns true: the caller does not end the firing. leadback_verdict_valid(): the zone's deferred verdict stays valid for the rest of the run (the plateau end then
 * does not ask for the plateau shape; the current, rail, peer and one-zone safety-thermocouple evidence stay). leadback_deferred_take(): the guard chain's flag. Must be called with s_exec.lock held. */
bool leadback_defer_end(uint8_t zi, thermal_guard_state_t *gs);
bool leadback_verdict_valid(uint8_t zi);
bool leadback_latched(void);
bool leadback_deferred_take(void);
bool leadback_withholding(void);
float exec_plateau_peak_c(void); /* G4SAG-R1 L2: the highest ZONE_RAMP target from the current segment onward (NAN: none) */
bool exec_defer_estimate(float *rate_c_per_hr, float *peak_c, float *reading_c); /* G4SAG-R1 M6: while the knife rule or LEADBACK defers: the measured climb of the deferred zone (C/h), the peak and the zone's calibrated reading; false = no estimate (use the plan). Lock held. */
#define LB_RESP_S 3600.0f       /* response test: one hour of running after the deferral ... */
#define LB_RESP_MIN_C 3.0f      /* ... the zone of the verdict reads at least this much more (healthy releases: 5 to 22 C; a sliding thermocouple: -6 to +1 C) */
#define LB_CAP_FROM_S 43200.0f  /* run-on limit: from 12 h of running after the deferral ... */
#define LB_CAP_NEED_S 86400.0f  /* ... the firing goes on only while the slowest driving zone, at its last hour's heat-work rate, needs at most this long */
#define LB_GAP_MIN_S 60.0f      /* a shorter reading gap restarts nothing */
#define LB_GAP_RESTARTS 3u      /* restarts of the clocks by reading gaps between two judgements */
#define LB_REHEAT_WIN_S 3600.0f /* after a pause the clocks wait for the old temperature as long as the zone climbs, in each window this long, ... */
#define LB_REHEAT_MEAN_S 300.0f /* the climb of a window is the mean of its last 5 minutes minus the mean of its first 5 minutes (single readings carry noise and the steps at the zone's own heater switching) */
#define LB_REHEAT_PAUSE_MIN_C 2.0f /* PAUSELIM: a kiln at its limit recovers 2 to 8 C an hour; any rise of the 5 minute means keeps the wait */
#define LB_REHEAT_MIN_C 10.0f   /* ... at least this much (a kiln that heats back up: 60 to 80 C an hour; near its limit it is back at the old temperature by then) */
#define LB_OVER_LOOK_S 600.0f   /* the over-fire look: every 10 minutes while the firing waits */
#define LB_OVER_CONE 0.30       /* the lead cap: a driving zone with this much more heat work than the plan (in cones) ends the wait */
#define LB_FALL_LIMIT_C (-1.5f) /* a remembered verdict: the zone's own last 10 minute climb is at least this ... */
#define LB_DROP_C 5.0f          /* ... the reading now is not this much under its last 5 minute mean ... */
#define LB_PEER_WORSE_C 0.5f    /* ... or at most this much below its peers' and at least LB_PEER_FLOOR_C (sags shared after a 60 s or 600 s thermocouple drop: down to -4.7; next to a dead element: -5.7 and lower) */
#define LB_PEER_FLOOR_C (-5.0f)
bool leadback_pause_recovering(uint8_t zi); /* PAUSELIM */
void leadback_resumed(void); /* resume: the kiln cooled while paused, the clocks wait until it is back */
bool leadback_exec_tick(const bool *sensor_ok, const bool *exempt, float dt_s); /* one executor tick after a deferral: response test and run-on limit; true = it ended the run finished short */
/* STALLEND: end the firing finished short (same state and texts as the plateau end, not a fault) because no driving zone climbed in 3 h of full duty under the ramp lock. */
bool finish_short_stall_end(uint8_t zi, bool goal_reached);
bool finish_short_end_with(uint8_t zi, wzr_reason_t reason, const char *why); /* M2: the same end with the given release reason (WZR_OVERFIRE_END, WZR_SLOW_END, ...) */
bool exec_sagw_active(void); /* G4SAG-WAIT: the firing waits for the kiln to recover from a dip (a judgement of the last 1100 s put the ending off). Lock held. */
bool leadback_waiting(void); /* L5: the firing waits for the kiln (ramp lock, or a hold at the arrival gate; not a programmed cool) */
bool finish_short_stall_end_why(uint8_t zi, bool goal_reached, const char *why); /* the same end, the log line names `why` (NULL: the 3 h of full duty under the ramp lock) */ /* goal_reached: every driving zone already has the heat work of its goal (reason WZR_HEATWORK_END: the cone was reached, the peak was not) */
bool stallend_exec_tick(const bool *sensor_ok, const bool *exempt, float dt_s); /* one executor tick of the stall window; true = it ended the run */
bool exec_stall_heat_work(s_exec_state_t *ex, uint8_t zi, double *f_now, double *f_goal); /* STALLEND: a zone's heat work now and the goal of the heat-work end; false: not counted */
/* G12: advance the K4-closed timer (the watchdog task calls it each period; a host sim calls it each simulated second). */
void exec_k4_timer_tick(bool k4_closed, TickType_t now);
/* onezone1a: once per executor tick, before the zones are processed: `usable` = the fresh J7 sample passed thermo_j7_witness_usable() and was not a held value. A usable=false tick clears the rise window (stale = absent). */
void j7w_tick(float c, bool usable, float dt_s);
/* g4follow (owner 2026-12-23, docs/sim/G4FOLLOW_STUDY.md): a guard 4 drift trip that is not a finished-short end only because the reading does not climb puts the zone into a latched
 * ride-through on a peer (the existing rule) and clears its guard latch; the firing carries on. false = unchanged path. Must be called with s_exec.lock held. */
bool g4follow_try(uint8_t zi, thermal_guard_state_t *gs);
/* g4follow rule E: feed one tick of zone zi into its 120 s current window (called from guard3_ct_apply every tick, relay on or off, dt_s > 0); on_sample = usable CT sample with the relay on. */
void g4f_win_tick(uint8_t zi, bool on_sample, float cur_a, float dt_s);
void g4f_win_reset(void); /* run start: every zone's window */
/* g4follow rule E: the zone's window mean current over its relay-on samples; false when fewer than G4E_MIN_ON_S relay-on seconds. */
bool g4f_win_mean(uint8_t zi, float *mean_a);
/* g4follow rule E decision (pure, host-testable): own and peers' window means, nameplate powers (<= 0 = unknown). true = the zone's element is weak. */
bool g4follow_rule_e(float own_a, float own_w, uint8_t n_peers, const float *peer_a, const float *peer_w);
#ifndef ESP_PLATFORM
extern int g4follow_hits, g4follow_zone, g4follow_calls; /* host harness only: count of hand-offs, the last zone, and of calls to g4follow_try (pins the call site in the guard-trip branch) */
extern bool g4opt_zoneoff[8]; extern void (*g4opt_rt_hook)(int enter); /* g4opt study, host only: option B per-zone latch; hook that swaps in the ride-through model table */
extern int g4follow_off; /* host harness only (RX_G4FOLLOW_OFF): 1 disables the hand-off so dev-equivalent rows can be produced */
#endif
void guard9_assert_stale_tick_fault(void);
/* K7 review F5: per-owner tracking for the shared SAFETY_FAULT_SRC_APP link bit (profile_executor.c). */
extern volatile bool pe_app_owner_foreign;
bool pe_app_owner_relay_unknown(void);
/* F5HOLDER LOW-3: true while guard 9's lock-free half has asserted APP and the locked half has not run. */
bool pe_app_guard9_pending(void);
/* F5HOLDER LOW-2: call right AFTER a deassert of APP: if a boot latch registered in the window between
 * the caller's foreign check and its deassert, re-assert (idempotent, cancels a deferred deassert). */
void pe_app_release_recheck(SafetyLinkClass *safety);
void clear_this_runs_faults(void);
/* Run-START counterpart to clear_this_runs_faults() (run-HALT): releases
 * relay_authority's per-zone latch for every zone this NEW run activates,
 * closing the leak clear_this_runs_faults() leaves for a zone that was
 * never active in whatever run last halted (see profile_executor_run.c's
 * call-site comment and relay_authority.h's corrected doc comment).
 * Must be called with s_exec.lock held. */
void clear_stale_zone_latches_for_new_run(uint8_t zone_mask);
void force_relay_mask_off(uint8_t zi, uint8_t mask);
void sweep_unowned_relays(void);

/* ---- mid-run per-zone config reload (profile_executor_config_reload.c) --- */
bool reload_zone_config(uint8_t zi);

/* ---- PID-family tick + fuzzy-gain/bumpless-transfer plumbing
 * (profile_executor_pid_tick.c) --------------------------------------------- */
float exec_threshold(uint8_t zone_index, int which);
#define EXEC_BANGBANG_HYSTERESIS_C(zi) exec_threshold((zi), 0)
#define EXEC_COOLING_MARGIN_C(zi)      exec_threshold((zi), 1)
#define EXEC_COOLING_HOLD_S(zi)        exec_threshold((zi), 2)
#define EXEC_RAMP_LOCK_BAND_C(zi)      exec_threshold((zi), 3)
void exec_g1_probe_inputs(const zone_runtime_t *z, uint8_t zi, bool heat_blocked, thermal_guard_input_t *in); /* profile_executor_pid_tick.c */
float pid_family_zone_tick(zone_runtime_t *z, uint8_t zi, const pid_cfg_t *cfg,
                           bool sensor_ok_zi, float dt_s, uint32_t dt_ms,
                           bool *out_want_relay_on);

/* PID_EXPANSION_PLAN.md sec 3.6d / PER_ZONE_TARGET_DESIGN_STUDY.md option
 * (b), defined in profile_executor_pid_tick.c: resolves this zone's own
 * commanded setpoint for this tick -- s_exec.target_c when uncapped
 * (approach_rate_cap_c_per_hr reads 0, the default), z->effective_target_c
 * when capped. See that definition's own doc comment for why this
 * re-checks the cap itself rather than trusting z->effective_target_c
 * unconditionally (every existing host test that builds a zone_runtime_t by
 * hand and calls pid_family_zone_tick()/zone_feedforward() directly, never
 * running profile_executor.c's own per-tick cap-update loop, still gets
 * exactly today's behaviour with no test changes needed). Used by
 * profile_executor.c's BANGBANG branch and thermal_guard_input_t.setpoint_c
 * feed, and internally by pid_family_zone_tick()/pid_fuzzy_prepare_gains(). */
float zone_taper_segment_target_c(const zone_runtime_t *z, const profile_segment_t *seg);
float zone_commanded_setpoint_c(const zone_runtime_t *z, uint8_t zi);
/* WP6a: today's commanded setpoint WITHOUT the trim (shared target, or the capped effective_target_c). The thermal
 * guard input is zone_commanded_setpoint_c() (with the trim), not this. */
float zone_base_setpoint_c(const zone_runtime_t *z, uint8_t zi);
/* WP6a: advance every active zone's trim_applied_c by one tick (slew). Called once per executor tick, after the
 * segment-stepping and approach-cap updates. */
void zone_trim_applied_tick(float dt_s);
/* harvest_freeze (docs/audits/simc_sole_gain_writer_2026-09-14.md, Option B):
 * true while THIS zone is inside a dwell whose duty/rise observation
 * adaptive_tune.c may harvest for its K_dc fit -- forces strength_pct to 0
 * for the tick (the same bit-for-bit-base-gains path strength_pct==0/no-
 * model already take), so fuzzy cannot bias WHICH dwells settle cleanly
 * enough to be harvested (frame-independence is pointwise, not sample-wise
 * -- see that audit doc's section 1.3). Caller-computed (s_exec.dwelling &&
 * adaptive_tune_get_enabled(zi), profile_executor.c) rather than looked up
 * in here, same "no globals reached into" discipline pid_fuzzy.c's own
 * header comment states for this function's sibling. Fuzzy stays fully
 * active on ramps/approaches and on any zone that is not opted into
 * adaptive tuning -- this is a freeze of the harvest window only, not of
 * the firing. */
void pid_fuzzy_prepare_gains(zone_runtime_t *z, uint8_t zi, bool harvest_freeze, float dt_s, pid_cfg_t *out_cfg);

/* ---- ramp assist: sustained-lag detection + auto-stretch instrumentation
 * (profile_executor_ramp_assist.c) -- PID_EXPANSION_PLAN.md sec 7.1/7.2/7.4.
 * See that file's own doc comment for the honest new-behaviour-vs-
 * instrumentation split. */
/* How long a zone must sit continuously outside EXEC_RAMP_LOCK_BAND_C
 * before its lag is "sustained" rather than a brief, unremarkable hold --
 * ramp-lock (7.1) can legitimately flick on for a tick or two during normal
 * PID settling (thermocouple noise crossing the 3C band, a load-cap-
 * deferred window landing on an unlucky tick), and that is not news. 30s
 * is 30 control ticks at the 1Hz rate (PROFILE_EXECUTOR_TICK_MS) -- long
 * enough that noise/settling on the scale this repo's own zone models
 * report (tau_s in the hundreds of seconds, see zone_runtime_t.ff_tau_s'
 * doc comment) cannot cross it by accident, short enough that an operator
 * watching a live firing sees the warning well before a ramp segment (which
 * can run for hours) is meaningfully behind. Not yet per-zone/per-profile
 * configurable, same status as PROFILE_EXECUTOR_RAMP_LOCK_BAND_C. */
#define EXEC_SUSTAINED_LAG_S 30.0f
void ramp_assist_zone_lag_tick(zone_runtime_t *z, bool lagging_now, float dt_s);
void ramp_assist_zone_lag_tick_ex(zone_runtime_t *z, bool lagging_now, float dt_s, bool stretch_on);

/* EA C3 arrival-gated hold (docs/ELEMENT_AGING_PLAN.md). Pure helpers, stretch on only. */
#define EXEC_ARRIVAL_SETTLE_WINDOW_S 300.0f
#define EXEC_ARRIVAL_SETTLE_BUCKET_S 30.0f
#define EXEC_ARRIVAL_SETTLE_BUCKETS  10
/* Shared with EA C7's slow-climb floor (thermal_guard.h). */
#define EXEC_ARRIVAL_STALL_RATE_C_PER_MIN THERMAL_GUARD_SLOW_CLIMB_RATE_C_PER_MIN
void arrival_settle_reset(zone_runtime_t *z);
void arrival_finish_short_clear_all(s_exec_state_t *ex);
/* E3z-F3: the one definition of 'the schedule is held this tick' (the dwell-arrival wait only, NOT the ramp lock), consumed by
 * pid_update_terms_ex(). Production (profile_executor.c) and the firing-eval sim (sim_firing_eval.c) both call this;
 * test_exec_schedule_held and check_schedule_held_parity.ps1 pin it. An autotune run (bootstrap PI) is never held. */
/* g4below: guard 4's below-band relief is refused for a zone while the hold timer is frozen waiting on it with no bounded wait: a dwell, this zone's bit in the ramp-lock lagging mask, the
 * arrival gate not waiting. One definition for the executor's guard input, the sim guard trace and the test (third review: a source-scan of the expression could not catch && swapped for ||). */
static inline bool exec_g4_no_relief(bool dwelling, uint8_t lagging_mask, uint8_t zi, bool arrival_waiting)
{
    return dwelling && ((lagging_mask >> zi) & 1u) != 0u && !arrival_waiting;
}

static inline bool exec_schedule_held_for(bool autotune_run, bool arrival_waiting)
{
    return !autotune_run && arrival_waiting;
}
/* E3z-F3: minimum closing rate (C/min) for the held-schedule integral freeze = the zone's thermal guard slow-climb requirement, read from its guard config.
 * One definition for pid_tick.c (production) and sim_firing_eval.c; check_schedule_held_parity.ps1 pins both call sites. */
static inline float exec_hold_freeze_min_rate_c_per_min(const zone_runtime_t *z)
{
    return thermal_guard_climb_floor_rate_c_per_min(&z->guard_cfg);
}
bool arrival_g1_defer(bool arrival_waiting, uint8_t settle_nb);
bool arrival_g1_defer_tick(zone_runtime_t *z, bool arrival_waiting, float dt_s);
bool arrival_finish_short_corroborated(const s_exec_state_t *ex, uint8_t zi, float target_c);
#define EXEC_FINISH_SHORT_DROP_C   10.0f
#define EXEC_FINISH_SHORT_DUTY_MIN 0.5f
#define EXEC_FINISH_SHORT_LOW_DUTY_CLEAR_S 60.0f /* duty must stay low this long to clear the latch (EA-15) */
#define EXEC_FINISH_SHORT_PEER_C   35.0f /* another valid zone reading must be within this of the stalled zone (EA-11 cross-check) */
void arrival_settle_tick(zone_runtime_t *z, float actual_c, float duty, float dt_s);
/* WP7a: mean duty over the last (up to) 300 s of completed 30 s buckets; false (and *out 0) while no bucket has completed. */
bool zone_duty_mean_300s(const zone_runtime_t *z, float *out);
void zone_duty_mean_reset(zone_runtime_t *z); /* pause/resume */
bool arrival_zone_ok(float actual_c, float target_c, float band_c, bool settled);
bool arrival_gate_zone(const s_exec_state_t *ex, uint8_t zi, float seg_target_c, bool *ok, float *gap_c); /* the gate's per-zone predicate, shared with the witness look window */
bool arrival_gate_can_wait(const s_exec_state_t *ex, uint8_t seg, bool stretch_on, uint16_t stretch_max_pct);
bool arrival_segment_is_heating(const profile_segment_t *segs, uint8_t count, uint8_t index, float run_start_c);
bool arrival_segment_is_cooling(const profile_segment_t *segs, uint8_t count, uint8_t index, float run_start_c); /* WT-COOL-G12 */
/* WT-COOL-G12: the guard input's sp_cooling. A programmed cool only: never an autotune run through the executor, and never while this zone carries a weak-zone
 * lead back-off (lead_backoff_c != 0, engaged OR still releasing: that offset follows the laggard's noisy reading, it is not the schedule's own fall; fail closed). */
static inline bool exec_guard_sp_cooling(const s_exec_state_t *ex, const zone_runtime_t *z)
{
    return !ex->at_run && z->lead_backoff_c == 0.0f &&
           arrival_segment_is_cooling(ex->profile.segments, ex->profile.segment_count, ex->segment_index, ex->run_start_c);
}
float arrival_planned_lower_bound_s(const profile_segment_t *segs, uint8_t count, float start_c);
float arrival_budget_s(float planned_total_s, uint16_t stretch_max_pct);
bool arrival_gate_tick(s_exec_state_t *ex, bool stretch_on, uint16_t stretch_max_pct, float dt_s);
bool arrival_gate_median_arrived(const s_exec_state_t *ex);
bool exec_witness_segment(const s_exec_state_t *ex, uint8_t seg_idx); /* the witness (cone) peak segment: also the dwell-credit suppression predicate (WP7a sec 4.6) */
uint8_t exec_hold_clock_state(const s_exec_state_t *ex);               /* status: 0 none / not RUNNING, 1 witness hold timer stopped (stretched), 2 timer running while the gate waits for a zone */
void arrival_gate_peak_end(s_exec_state_t *ex, bool timed_end);                        /* M1: the PEAK step's dwell ends with a driving zone outside its band: flag the run finish_short (target_shortfall_c) */
void arrival_gate_record_short_end(s_exec_state_t *ex);                /* B2: the hold ended while the all-zones gate still waited: record the miss as the gate-open path does */
bool exec_hold_heat_end(s_exec_state_t *ex);                          /* peakfix part H: the heat-work test alone (see profile_executor_ramp_assist.c) */
bool exec_hold_over_under_lock(s_exec_state_t *ex, bool stretch_on, uint16_t stretch_max_pct); /* ARRGATE: the median zone is HOLD_HEAT_OVER_CONE over the plan while the ramp lock keeps the dwell branch from running */
bool exec_hold_heat_tick(s_exec_state_t *ex, float dt_s);             /* peakfix part H, once per dwelling tick: arrival latch, wall-time floor, then exec_hold_heat_end; true = this hold ends now */
#define HOLD_HEAT_FRAC 0.98     /* peakfix part H: fraction of the plan's heat work to the end of the peak hold that ends it */
#ifndef HOLD_HEAT_FLOOR_PCT
#define HOLD_HEAT_FLOOR_PCT 75  /* peakfix part H: the heat-work end may fire only this percent of the programmed hold after every driving zone first arrived in this dwell */
#endif
bool hold_clock_wait_tick(s_exec_state_t *ex, bool arrival_wait);     /* hold-timer decision of one dwelling tick (B2 on the witness segment) */
/* WP-WZ: weak-zone release tick, once per executor tick right after the ramp-lock loop. Removes released zones from
 * *lagging / *lock_ok and may release more (profile_executor_weak_release.h). */
void weak_release_exec_tick(s_exec_state_t *ex, const bool *sensor_ok, bool *lock_ok, uint8_t *lagging, bool stretch_on,
                            uint16_t stretch_max_pct, float dt_s);
bool weak_release_zone_released(const s_exec_state_t *ex, uint8_t zi);
float exec_resume_climb_rate_c_per_hr(float seg_rate_c_per_hr); /* PAUSEFIX: the climb-back rate of a hold (own ramp, else the lowest stored maximum ramp of the driving zones, else 100 C/h). Lock held. */
float exec_pause_ref_c(uint8_t zi); /* PAUSELIM: the zone's reading when the pause began */
void exec_pausefix_reset(bool at_pause); /* PAUSEFIX: the fell-in-the-pause marks and the climb-back goal; at a pause (with the last valid readings) and at every start. Lock held. */
float weak_release_fc_hold_target_c(void); /* test seam */
int weak_release_tail_holds(const s_exec_state_t *ex, float *c, float *m, int max, float *cool_from_c); /* MED-2: the programmed holds after the current segment (tail segments, blocking IO dwells): target, minutes; *cool_from_c: the last tail segment's target after the current one (the programmed cool starts there), 1e9 when none */
bool weak_release_cool_params(const s_exec_state_t *ex, float *rate_c_hr, float *end_c); /* endrule2: the programmed cool after the plan tail (rate, where its heat work stops counting) */
float weak_release_zone_offset_c(const s_exec_state_t *ex, uint8_t zi); /* weaktop: the cone offset (C) the heat-work rule uses for a zone: witness own, median of observed, learned start, assumed lag */
bool weak_release_take_end(s_exec_state_t *ex); /* weaktop: the E3h end-of-hold request is taken: clears it and the finish request, returns whether the lead rule asked for it */
void weak_release_advance_segment(s_exec_state_t *ex, bool wzr_end, bool median_short_end); /* weaktop: the dwell is done: records the short end (lead rule or median rule), segment_index++,. A lead-rule end ends only the current segment (MED-2) */
void weak_release_record_end(s_exec_state_t *ex); /* weaktop: records the shortfall the lead-rule heating end leaves (the reason is ex->wzr.reason, not the median rule's) */ /* weaktop: after a heating end, go on past the plan tail */
bool weak_release_g1_defer_tick(s_exec_state_t *ex, uint8_t zi, float dt_s); /* weaktop: guard 1 is not judged on a laggard the rule is managing (back-off engaged or an end pending), capped at WZR_G1_DEFER_MAX_S */
void weak_release_lead_tick(s_exec_state_t *ex, const bool *sensor_ok, float dt_s); /* weaktop: lead back-off and the heating end, right after weak_release_exec_tick */
bool arrival_finish_short_peer_near(const s_exec_state_t *ex, uint8_t zi);
/* H1: released-zone guard-4 extension (below-setpoint side only, bounded, until run end). Owner question; swap by editing this. */
#define EXEC_WEAK_RELEASE_DRIFT_BELOW_MARGIN_C 20.0f
float profile_executor_guard_drift_below_band_c(float lock_band_c, float actual_c, float raw_c);
typedef struct {
    bool drift_extend;     /* guard 4 band extension (both sides), the existing lock-held / arrival-waiting rule */
    float drift_below_c;   /* released zone: wider guard-4 band below the setpoint only; 0 = none */
    bool finish_short;
    bool slow_climb_ok;
    bool g1_defer_wait;    /* arrival-wait for the guard-1 deferral: the gate waits, or a released zone dwells (its stall window is still filling) */
} exec_guard_wire_t;
float exec_guard_climb_floor_s(const s_exec_state_t *ex, uint8_t zi);
void exec_guard_wire(const s_exec_state_t *ex, uint8_t zi, bool ramp_assist_on, bool arrival_waiting, bool stretched,
                     float lock_band_c, float actual_c, float raw_c, exec_guard_wire_t *out);
uint8_t weak_release_candidates(s_exec_state_t *ex, const bool *sensor_ok, uint8_t lagging, bool stretch_on, float dt_s);
bool exec_dwell_done(bool too_hot, bool arrival_wait, uint32_t elapsed_s, uint32_t nominal_s,
                     uint32_t credited_threshold_s, bool target_reached);
bool arrival_gate_waits(bool stretch_on, bool heating_seg, bool all_zones_ok, float arrival_wait_s,
                        float stretch_total_s, float budget_s);
/* EA C3 budget accessor: the real one is in ramp_assist_cfg.c; host tests that link the executor
 * without it provide their own stub (there is deliberately no weak fallback). */
uint16_t ramp_assist_cfg_stretch_max_pct(void);
void ramp_assist_stretch_tick(s_exec_state_t *ex, uint8_t segment_index, bool assist_enabled,
                              bool ramping_now, bool lock_held_now, float dt_s);

/* PID_EXPANSION_PLAN.md sec 7.2: auto-stretch's rate computation -- the
 * caller (profile_executor.c's segment-stepping code) uses this in place of
 * seg->ramp_c_per_hr for the tick's target_c advance when it returns >= 0.
 * Returns the sentinel -1.0f (meaning: no stretch this tick, fall back to
 * sec 7.1's existing strict freeze-and-wait) when assist_enabled is false or
 * no currently-lagging zone (lagging_mask) has lag_sustained yet -- a short
 * hold below EXEC_SUSTAINED_LAG_S is normal PID settling, not the "would
 * otherwise hold indefinitely" case this function exists for. Otherwise
 * returns the MINIMUM, across every active/non-faulted/lagging/sustained
 * zone, of (actual_c - lag_start_actual_c) / lag_held_s -- that zone's own
 * average climb since its lag began, clamped to >= 0 so a momentarily
 * falling zone can never run target_c backward. See
 * profile_executor_ramp_assist.c's own doc comment above this function for
 * the full rationale, including why the hard-refusal-above-max-temp
 * guarantee needs no check here. */
float ramp_assist_stretch_rate_c_per_s(s_exec_state_t *ex, uint8_t lagging_mask, bool assist_enabled);

/* PID_EXPANSION_PLAN.md sec 7.3: dwell credit. ALWAYS accrues (not gated on
 * assist_enabled -- see zone_runtime_t.dwell_credit_s's own doc comment);
 * `segment_target_c` is the CURRENT ramp segment's own final target (i.e.
 * profile_segment_t.target_c, NOT the moving s_exec.target_c a ramp is
 * still interpolating toward -- mirrors ramp_assist.py's zone_active_
 * target_c() using step.target_c, not z.commanded_c). No-ops (banks
 * nothing) when `ramping_now` or `behind_schedule_now` is false, or when
 * cone_table reports segment_target_c out of its covered range.
 *
 * `behind_schedule_now` is DELIBERATELY NOT the ramp-lock's `lagging_now`
 * (sec 7.1's `(target_c - actual_c) > EXEC_RAMP_LOCK_BAND_C`, i.e.
 * s_exec.ramp_lock_lagging_mask) -- pass a separate "actual_c < the moving
 * s_exec.target_c" boolean instead, computed at the call site. The two must
 * stay distinguishable: the lock's wide band decides when the schedule
 * freezes (and still must, unconditionally -- auto-stretch, the warning
 * surfaces and the event log all correctly key off the 25C lock and are
 * untouched by this parameter). This credit gate answers a narrower
 * question -- "is the zone behind at all" -- and is already scoped tight by
 * `in_band` (half a cone step below segment_target_c) plus heat-work
 * weighting, so it does not need the lock's wide band on top. Reusing
 * lagging_now here made credit and in_band mutually exclusive (a
 * lock-lagging zone during a ramp is always >25C below segment_target_c,
 * while in_band requires within half a cone step, under 25C almost
 * everywhere in the Orton table) -- credit was measured at exactly zero at
 * bisque/cone 6/cone 10 at every mass loading before this was split out.
 * See profile_executor_ramp_assist.c's own doc comment above this
 * function's definition for the full rationale. */
void ramp_assist_dwell_credit_tick(zone_runtime_t *z, bool ramping_now, bool behind_schedule_now,
                                   float segment_target_c, float dt_s);

/* PID_EXPANSION_PLAN.md sec 7.3 extension (2026-09-03, "extend dwell-credit
 * accrual past the nominal ramp end"): the boolean the caller passes to
 * ramp_assist_dwell_credit_tick() as `ramping_now` above. Deliberately takes
 * ONLY `seg_kind` -- no dwelling flag -- because the owner's decision was to
 * keep banking credit for as long as the CURRENT segment is a ZONE_RAMP,
 * whether or not the shared schedule has already flipped s_exec.dwelling to
 * true for it. The gap this closes: the ramp step ends (dwelling begins) the
 * moment a lagging zone is back within the WIDE 25C ramp-lock band
 * (EXEC_RAMP_LOCK_BAND_C), but credit itself only accrues within the much
 * NARROWER half-cone-step in_band test inside ramp_assist_dwell_credit_tick()
 * -- so under heavy thermal mass a zone routinely un-locks (ending the ramp)
 * while still outside the credit band, and only crosses into it after
 * dwelling has already started. Gating credit on `!dwelling` made that
 * catch-up window uncreditable; measured result was exactly 0.0s of credit
 * at 2x/4x mass for bisque/cone 6 and at 4x for cone 10. Once actual_c
 * reaches segment_target_c, ramp_assist_dwell_credit_tick()'s own in_band
 * test (`actual_c < segment_target_c`) stops accrual on its own -- no
 * dwelling check is needed here to bound it.
 *
 * THE HAZARD (do not remove this gate without re-reading it): credit banked
 * while s_exec.dwelling is already true for THIS segment must never be
 * allowed to shorten THIS SAME dwell -- that would let time spent dwelling
 * (while still in-band) shrink the very timer it is being measured against,
 * a circular, self-shortening loop. This function does not create that risk
 * by itself (it only decides whether to accrue, never what a dwell's
 * threshold is), but the caller's invariant it depends on is: dwell_credit_
 * applied_s is captured EXACTLY ONCE, at the tick a dwell is entered (via
 * ramp_assist_dwell_credit_spend()'s return value), and every later tick's
 * threshold check reuses that same frozen float -- never a live re-read of
 * any zone's dwell_credit_s. See profile_executor.c's dwelling-transition
 * comment (the `s_exec.dwell_credit_applied_s = ramp_assist_dwell_credit_
 * spend(...)` call) and test_dwell_credit_spend_snapshot_is_frozen_against_
 * later_accrual (test_profile_executor_prestart.c) for the pinned proof:
 * credit accrued after spend() runs is visible in dwell_credit_s but the
 * ALREADY-RETURNED spend value never changes. */
static inline bool ramp_assist_credit_should_accrue(profile_seg_kind_t seg_kind)
{
    return seg_kind == PROFILE_SEG_KIND_ZONE_RAMP;
}

/* Computes the seconds to actually shorten a fresh dwell's timer by, given
 * every active/non-faulted zone's currently-banked dwell_credit_s, and
 * resets EVERY active zone's dwell_credit_s to
 * 0.0f as a side effect -- "spent once", whether or not the spend this call
 * returns is ever applied (ramp_assist.py's DwellStep branch does the same
 * unconditional `z.credit_s = 0.0` regardless of apply_dwell_credit). When
 * `assist_enabled` is false the return value is always 0.0f (nothing is
 * ever subtracted from segment_elapsed_s/dwell_min with the flag off --
 * this is the one gated half of dwell credit, see ramp_assist_cfg.h), but
 * the reset-to-0 side effect still happens either way, matching the
 * reference implementation exactly. The return value is the MINIMUM of
 * every active, non-faulted zone's own banked credit (never a zone's own
 * value alone) because this executor has exactly one shared segment_
 * elapsed_s/dwelling pair across all zones, unlike ramp_assist.py's
 * independent per-zone dwell timers -- see s_exec_state_t.dwell_credit_
 * applied_s's doc comment for why min() is the conservative choice. Always
 * clamped to [0, nominal_dwell_s] -- never a negative dwell. A run with no
 * active zones returns 0.0f. */
float ramp_assist_dwell_credit_spend(s_exec_state_t *ex, float nominal_dwell_s,
                                     bool assist_enabled);

/* PID_EXPANSION_PLAN.md sec 7.6: BOUNDED in-dwell dwell credit. The owner's
 * decision (2026-09-03) is to let credit accrued DURING a dwell shorten that
 * SAME dwell -- previously impossible, because profile_executor.c froze the
 * spend snapshot at dwell entry (commit 0402ecb) specifically so a dwell
 * could not shorten itself; that freeze is what made the terminal dwell's
 * banked credit (424s at bisque 4x mass) unspendable, since a terminal dwell
 * has no "next" dwell to apply it to. Relaxing the freeze reintroduces
 * exactly the hazard 0402ecb existed to prevent (unbounded self-shortening),
 * so two bounds are mandatory and are the deliverable, not the feature:
 *
 *   1. EXEC_DWELL_CREDIT_MAX_FRACTION (below) caps the TOTAL reduction (entry
 *      snapshot + in-dwell top-up combined) at a fixed fraction of the
 *      nominal dwell -- no amount of banked heat-work credit, however large,
 *      can cut a dwell by more than that fraction. This is what keeps "N
 *      minutes of timer, not a soak" true even with the freeze relaxed: at
 *      least (1 - EXEC_DWELL_CREDIT_MAX_FRACTION) of the nominal dwell is
 *      always honored on the wall clock, so a dwell can never degrade into
 *      "leave the instant actual_c arrives".
 *   2. ramp_assist_dwell_target_reached() (below) must be true before ANY
 *      credit-shortened exit -- a dwell can end early only once the zone has
 *      actually reached target_c, never before, regardless of how much
 *      credit is banked. Combined with the cap, self-shortening cannot run
 *      away: the earliest a credited exit can happen is bounded below by
 *      nominal_dwell_s * (1 - EXEC_DWELL_CREDIT_MAX_FRACTION), and it can
 *      NEVER happen before the physical target is reached no matter how that
 *      floor is computed.
 *
 * profile_executor.c's dwelling-transition code combines these as:
 *   ready = (elapsed >= nominal_dwell_s) ||
 *           (elapsed >= credited_threshold_s && target_reached)
 * so the pre-existing unconditional-nominal-elapsed fallback is untouched --
 * a dwell with no credit (assist off, or a run that never lagged) is exactly
 * as bit-identical as before; credit only ever gives an EARLY exit option,
 * never removes the guaranteed one.
 *
 * HOLD60-COLD (2026-12-30): no firing spends credit any more (exec_credit_suppressed(), profile_executor.c), only an executor autotune run still passes this path. */

/* Fraction of nominal_dwell_s the TOTAL bounded-credit reduction may never
 * exceed, for any dwell, at any mass loading, however much credit is banked.
 * 0.5f (50%): chosen so a dwell always keeps at least half its planned
 * wall-clock length -- generous enough to matter at the load levels measured
 * (424s banked against a 600s bisque terminal dwell, i.e. ~70% of nominal,
 * is a case this cap is deliberately expected to bind on, per the "cap
 * actually binds" test), while small enough that "N minutes of timer" still
 * reads as a timed hold and not a bare "wait for temperature" soak -- the
 * owner's explicit "must not turn it into a soak" requirement. A named
 * constant, not a magic number, so a future change to the fraction is a
 * one-line, reviewable decision. */
#define EXEC_DWELL_CREDIT_MAX_FRACTION 0.5f

/* Read-only peek at the minimum currently-banked dwell_credit_s across every
 * active, non-faulted zone -- same conservative min() direction ramp_assist_
 * dwell_credit_spend() uses, but WITHOUT resetting anything (unlike spend(),
 * this may be called every tick of a dwell to see how much MORE credit has
 * accrued since entry). Returns 0.0f if no zone is active. */
float ramp_assist_dwell_credit_peek_min_s(const s_exec_state_t *ex);

/* Total seconds this dwell's timer should be considered shortened by, right
 * now: entry_applied_s (the frozen snapshot ramp_assist_dwell_credit_spend()
 * returned at dwell entry) plus however much MORE credit has accrued live
 * since then (ramp_assist_dwell_credit_peek_min_s()), clamped to cap_s
 * (EXEC_DWELL_CREDIT_MAX_FRACTION * nominal_dwell_s, computed once by the
 * caller at dwell entry) -- bound 1 above. Never negative, never exceeds
 * cap_s regardless of how large entry_applied_s or the live peek are. */
float ramp_assist_dwell_credit_total_spend_s(const s_exec_state_t *ex, float entry_applied_s,
                                             float cap_s);

/* Bound 2 above: true only when every active, non-faulted zone's actual_c
 * has reached (>=) the shared s_exec.target_c (which already equals seg->
 * target_c throughout a dwell -- profile_executor.c sets it once at dwell
 * entry and never moves it again until the segment advances). A zone whose
 * actual_valid is false counts as NOT reached (an invalid reading is never
 * grounds to end a dwell early) -- same conservative direction as the credit
 * accrual and lag-detection gates elsewhere in this file. A run with no
 * active zones returns true (nothing to wait on). */
bool ramp_assist_dwell_target_reached(const s_exec_state_t *ex);
/* WP6b (plan 4.8): per-zone references. Arrival-type checks use min(shared, own); too-hot checks max(shared, own); error and status use shared + trim.
 * Both equal `shared_c` exactly for a zero trim. */
float exec_zone_arrival_ref_c(const zone_runtime_t *z, float shared_c);
float exec_zone_hot_ref_c(const zone_runtime_t *z, float shared_c);
float exec_zone_own_ref_c(const zone_runtime_t *z, float shared_c);

/* CL-03 (KNOWN_ISSUES): true while a DESCENDING segment's dwell has started
 * (the shared setpoint jumps to the segment target at once when
 * ramp_c_per_hr == 0) but some driving zone is still hotter than target_c by
 * more than the ramp-lock band. The dwell timer (not the setpoint) is held
 * for as long as this is true, so the hold cannot elapse before the kiln has
 * physically come down to target. False when dwell_arrived_hot is false, so
 * rising and flat segments are unchanged. */
bool ramp_assist_dwell_too_hot(const s_exec_state_t *ex);
/* CL-03 bound: the executor's per-tick form. Same answer, plus the no-progress bound: a 30 min window in which the hottest above-band zone's measured reading fell
 * less than 0.5 C ends the wait (clears dwell_arrived_hot, records hot_stop_zone / hot_stop_c) -- only when every holding zone has heat off and sits below guard 4's switch point. */
#define EXEC_HOT_WAIT_WINDOW_S 1800.0f
#define EXEC_HOT_WAIT_FALL_C 0.5f
#define EXEC_HOT_WAIT_RISE_C 1.0f /* a rise this big restarts the window (the wait goes on: rising is guard 4's and guard 3's business) */
float exec_zone_natural_cool_rate(const zone_runtime_t *z, float temp_c, float ambient_c);
float exec_zone_natural_cool_rate_tail(const zone_runtime_t *z, float temp_c, float ambient_c);
bool ramp_assist_dwell_too_hot_tick(s_exec_state_t *ex, float dt_s);

/* Pure predicate behind it: any active, unfaulted, non-monitor zone with a valid reading above target_c by
 * more than the ramp-lock band. Evaluated once at dwell entry to set dwell_arrived_hot. */
bool ramp_assist_zones_above_band(const s_exec_state_t *ex);

/* ---- history ring buffer unpack (profile_executor.c; history_pack()/the
 * pack-temp/unpack-temp helpers stay static there, only used by the same
 * file's history-sampling site) ---------------------------------------- */
void history_unpack(const history_slot_t *slot, profile_history_entry_t *out);

/* ---- run() feasibility/warm-start helpers (profile_executor_start.c) ----- */
bool profile_zones_have_ceiling(const profile_t *p, uint8_t *out_missing_zone);

/* docs/ON_OFF_ZONE.md plan step 5, sec 3 -- looks up the stored
 * profile_on_off_rule_t (if any) for (zone_index, segment_index) in `p` and
 * translates it into on_off_trigger_decide.h's on_off_trigger_rule_t, the
 * exact shape that module's `.rule` input field expects. Pure function
 * (profile_t in, verdict-shaped struct out; no s_exec, no I/O) so it is
 * host-test-callable directly against a hand-built profile_t, same as
 * profile_zones_have_ceiling()/profile_executor_plan_warm_start() above --
 * profile_executor.c's per-tick wiring (control/profile_executor.c) is the
 * only production caller.
 *
 * No match, or a match with enable == 0 (an author disabled a rule without
 * deleting it), both return a rule with .enable == false -- indistinguishable
 * from "no rule for this segment" (plan sec 3 precedence level 6), which is
 * intentional: a disabled rule and an absent one command the identical
 * verdict. At most one stored rule is expected to match a given
 * (segment_index, zone_index) pair -- profiles_http.c's
 * validate_on_off_rules() enforces this is the only way a profile can be
 * saved -- so the first match found is returned without scanning for a
 * (structurally impossible, if validation held) second one.
 *
 * temp_source == 2 ("named zone's TC") and == 3 ("executor setpoint") are
 * reserved encoding (profiles_types.h) not yet resolved by any caller as of
 * this step -- a rule using either is returned with temp_cmp forced to
 * ON_OFF_TEMP_CMP_NONE (the axis drops out of on_off_trigger_decide()'s AND
 * as a tautology) rather than evaluated against the wrong reading. Only
 * temp_source == 1 (this zone's own thermocouple, the only reading a
 * profile_t-only function can resolve without a live zone read) passes its
 * temp_cmp through. */
on_off_trigger_rule_t profile_resolve_on_off_rule(const profile_t *p, uint8_t zone_index, uint8_t segment_index);

typedef struct {
    bool     warm_started;
    uint8_t  entry_segment_index;
    bool     entry_dwelling;
    float    entry_target_c;
    uint32_t entry_segment_elapsed_s;
} profile_warm_start_plan_t;

profile_warm_start_plan_t profile_executor_plan_warm_start(const profile_t *p, float current_c);

/* ---- control task entry points (profile_executor.c), needed by
 * profile_executor_start.c's xTaskCreatePinnedToCore() calls ------------- */
void executor_task_entry(void *arg);
void watchdog_task_entry(void *arg);

/* ---- mode-state consistency check (ROADMAP.md M15 "Mode-state sprawl";
 * profile_executor.c) -- see this header's big table comment above for what
 * each rule means and why. Must be called with s_exec.lock already held
 * (same discipline as everything else that reads s_exec directly); it takes
 * no lock of its own and does no I/O.
 *
 * Checks every state combination the table marks ILLEGAL and returns the
 * count of violations found this call (0 = consistent) -- never aborts or
 * asserts itself, so a host test can call it directly against a hand-built
 * s_exec (including a deliberately illegal one, to prove the check has
 * teeth) without taking the whole test binary down. When
 * out_first_violation is non-NULL and at least one violation was found, it
 * is filled with a short, stable, human-readable description of the FIRST
 * one (rule order matches the table's numbering); every violation is also
 * ESP_LOGE'd unconditionally (host build and target alike), whether or not
 * the caller asserts on the return value.
 *
 * The ONE real control-loop call site (profile_executor.c's tick, end of
 * the locked section) additionally does, on a host-test or debug (non-
 * ESP_PLATFORM) build:
 *     assert(exec_mode_state_check(buf, sizeof(buf)) == 0 && buf);
 * making that call site the actual "debug-buildable consistency assertion"
 * the ROADMAP item asks for. This repo has no existing runtime-assert
 * convention to plug into on target -- no `assert()`/`configASSERT()` call
 * site exists anywhere else in App/drivers, only compile-time
 * `_Static_assert` (verified by grep across App/drivers before writing
 * this) -- so plain libc `assert()` is used directly rather than inventing
 * a new macro. On the host-test build this is live (build_host_tests.ps1
 * defines no NDEBUG, so `assert()` aborts the test binary on a violation --
 * exactly what "assert it fires" means for host tests: they call
 * exec_mode_state_check() directly instead of going through the real tick,
 * so they observe the nonzero return/message with TEST_CHECK rather than
 * triggering that abort).
 *
 * **Correction, 2026-09-24 (docs/audits/profile_executor_panic_2026-09-24.md,
 * owner decision):** on a real ESP-IDF target build (`ESP_PLATFORM` defined
 * -- the same discriminator security_backend_placeholder.c already uses to
 * tell a target build from a host/MSVC one; this repo has no dedicated
 * host-test macro) this call site no longer calls `assert()` at all. A
 * global thermal guard tripping mid-dwell hit this exact assert live on the
 * bench and rebooted the board mid-firing -- relays were already off by
 * then, but the reboot still lost the run record, the firing history entry,
 * and the serial link. `assert()` on target used to depend on the Release
 * optimization-assertion Kconfig setting the same as any other libc
 * `assert()`; this board keeps assertions live
 * (`CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_ENABLE=y`), so that assert really
 * did reboot the board in production, not merely in theory. On
 * `ESP_PLATFORM`, exec_handle_mode_state_violation() (below) runs instead: it
 * forces the run to FAULTED with heaters off through the same relay-off path
 * every other FAULTED transition in this file uses, latches so a violation
 * that persists tick to tick is not re-forced or re-logged every tick, and
 * lets the task loop continue -- never a reboot. The hard `assert()` stays
 * for host tests and any non-`ESP_PLATFORM` (debug) build, so a violation is
 * still caught loudly there. */
uint32_t exec_mode_state_check(char *out_first_violation, size_t out_cap);

/* Production-safe response to a nonzero exec_mode_state_check() result --
 * see the correction above and profile_executor.c's definition for the full
 * rationale. Left compiled and callable on every build (host included) so a
 * host test can drive it directly, even though the real control-loop call
 * site only reaches it on ESP_PLATFORM (host/debug builds hard-assert
 * instead). A no-op returning false if mode_violations == 0 or the latch
 * is already set; returns true only on the call that newly forced FAULTED
 * (the caller then sets run_faulted_this_tick). Must be called with
 * s_exec.lock held -- same precondition as exec_mode_state_check() itself,
 * which only reads state, plus the force_all_relays_off()/
 * io_segs_force_all_off()/release_profile_relay_claim() teardown this makes. */
bool exec_handle_mode_state_violation(uint32_t mode_violations, const char *first_violation);

/* ---- thermocouple ride-through (profile_executor_ridethru.c, decision 71). All s_exec.lock held. ---- */
#define RT_RECOVER_DEBOUNCE_S 30.0f /* continuous valid reading before the zone returns to its own PID */
#define RT_MAX_FAULTS 3u            /* more than this many entries in one firing latches ride-through */
#define RT_RATIO_MIN 0.5f
#define RT_RATIO_MAX 1.5f
#define RT_GAP_KEEP_MAX_S 3600.0f  /* TCGAP rule B: a return after a gap this long or shorter keeps the PID state; a longer gap re-seeds at the copied duty */
#define RT_SOLO_HOLD_S 100.0f       /* TCGAP rule F: own-duty hold of a zone with no other working thermocouple */
#define RT_SOLO_HOLD_J7_S 30.0f     /* the same when the zone reads the safety board's own thermocouple (its processor trips S5 after 60 s blind) */
#define RT_DUTY_EMA_TAU_S 180.0f    /* the held duty is the mean of the last few minutes */
/* TCGAP: true while a ride-through gap that rule B covers is on, or for 3 ticks after its kept return: a coupled-model membership change caused by it must not re-seed the neighbours' PIDs. */
bool ridethru_membership_shielded(void);
/* L7: shielded for ONE zone's edge: true only if every bit of the membership-signature change `diff` (bit j = zone j qualifies as its neighbour, bit 8 = its own qualification, zone_coupling_solve.c) is caused by a zone the shield covers; an unrelated change (another zone's interlock) is not swallowed. diff 0 (unknown) counts as covered. */
bool ridethru_membership_shielded_for(uint8_t zi, uint16_t diff);
bool ridethru_solo_enter(uint8_t zi); /* TCGAP rule F: true = the zone holds its own duty (run continues); false = the guard 6/7 fault runs as before */
/* TCGAP rule B: something other than the ride-through return (a pause, a gain/model/mode reload) re-based this zone's PID: its return must not overwrite that. */
static inline void ridethru_gap_forget(zone_runtime_t *z) { if (z->rt_active) z->rt_gap_forget = true; }
void ridethru_zone_reset(zone_runtime_t *z);
/* tcdrop: once per tick after the readings. Pushes the fall thresholds to the reading hold and turns a latched "dropped" reading of a non-J7 zone with a working neighbour into a ride-through entry (reason: thermocouple reading dropped). */
void ridethru_tc_hold_tick(void);
/* A SENSOR_INVALID trip on zone zi: true = handled as ride-through (run continues, no safety-link fault); false = no other zone TC works (or a
 * state that cannot ride through), take the unchanged GLOBAL path. */
bool ridethru_try_enter(uint8_t zi);
/* Pass 1, after the per-zone control loop: duty (neighbour x model ratio, or 0) for every ride-through zone. */
void ridethru_pass1(bool *want_relay_on, uint32_t dt_ms);
/* Per tick after the readings: the 30 s recovery debounce and the bumpless return to the zone's own PID. */
void ridethru_recovery_tick(const bool *sensor_ok, float dt_s);
/* Drops ride-through zones from the ramp-lock result (their dead reading must not hold the schedule). */
void ridethru_filter_lock(bool *lock_ok, uint8_t *lagging);
uint8_t ridethru_mask(void);
/* The tick's per-zone guard gate: false (no guard runs) for a TC-less on/off zone or a ride-through zone (its guards 1-4, 6-8 need the dead TC).
 * The tick calls thermal_guard_tick() only when this is true. Seam for the host test. */
bool ridethru_guards_run(const zone_runtime_t *z, bool tc_less_onoff);
bool ridethru_ct_guard_tick(zone_runtime_t *z, bool tc_less_onoff, const thermal_guard_input_t *gin);
/* rtct: per-tick forced CT window for a ride-through zone; true = hold this zone's relay off and present relay_held_off (see ridethru_window.h). */
bool ridethru_window_open(const zone_runtime_t *z);
bool ridethru_window_tick(zone_runtime_t *z, bool tc_less_onoff, bool running, bool paused, bool heat_blocked, const thermal_guard_input_t *gin, bool nat_on, float d);
bool ridethru_window_apply(zone_runtime_t *z, bool tc_less_onoff, bool running, bool paused, bool heat_blocked, thermal_guard_input_t *gin, bool *want_relay_on, bool relay_on_before_tick,
                           uint32_t cycles_before_tick);
/* The zone's thermo_mask names the Pico's J7 channel: never rides through (the Pico kills the firing ~60 s after J7 dies). */
bool ridethru_zone_uses_j7(uint8_t zi);
/* j7ride: the safety processor speaks protocol >= 20 (proves forwarded thermocouples live), so a J7 zone may ride through. */
bool ridethru_j7_pico_ready(void);
/* MED-5: a valid reading of a ride-through zone at or above its max temperature (escalate MAX_TEMP). */
bool ridethru_maxtemp_trip(uint8_t zi, float raw_c, bool sensor_ok);
bool ridethru_maxtemp_tick(uint8_t zi, float raw_c, bool sensor_ok);
void dropmark_tick(uint8_t zi, const float *raw_c, const bool *ok, float dt_s); /* G4SAG M4: marks a zone whose reading made a sudden fall that did not come back (no put-off ending afterwards); advice to the end rules only */
void tcstep_clock(float dt_s); /* tcstep: advance the shared sample clock, once per executor tick */
void tcstep_mark_pause_fall(uint8_t zi, float fall_c); /* PAUSEFIX H1: the zone's reading fell in a pause: the reading-step notice (a latch kept for the firing) */
void tcstep_tick(uint8_t zi, const float *raw_c, const bool *ok, float dt_s); /* tcstep: persisting reading-step notice (advice only) */
void tcnoise_tick_all(const float *raw_c, const bool *ok, float dt_s); /* TCNOISE: once per executor tick after the relays are applied; advice only */
uint8_t tcnoise_latched_mask(void); /* TCNOISE: zones whose detector latched this firing (kept after the run until the next start) */
#define RT_J7_DETAIL "safety thermocouple (J7) failed; the safety processor cannot watch that zone"
#define RT_MAXTEMP_DETAIL "ride-through zone reads at or above its max temperature"
/* Pure pieces (host-testable): nearest working zone by index (ties to the lower), and the clamped feed-forward ratio. */
int ridethru_pick_neighbor(uint8_t zi, uint8_t working_mask, uint8_t n_zones);
float ridethru_ratio_clamp(float u_ff_faulted, float u_ff_neighbour);
float ridethru_duty(float neighbour_duty, float ratio);

#define KLOG_MASK_SET 0x80u /* s_exec.klog_mask: a run set it (its zones are bits 0..2, possibly none); clear = no run yet, every configured zone */
/* LCDIDLE: called every executor tick, outside s_exec.lock, with the snapshot that tick already read (NULL: it read nothing). Takes the sample
 * when one is due. kiln_log_feed_due() tells the caller whether a reading is wanted this tick even if the control tick needs none. */
bool kiln_log_feed_due(void);
void kiln_log_feed(const ThermoChannelSnapshot *snap_or_null);

#endif /* PROFILE_EXECUTOR_INTERNAL_H */
