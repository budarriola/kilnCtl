#ifndef AUTOTUNE_ENGINE_INTERNAL_H
#define AUTOTUNE_ENGINE_INTERNAL_H

/* Internal seams for the autotune_engine.c split (2026-09-04, ROADMAP.md M15
 * item A3: "files over 1500 lines should be broken up where it makes sense"
 * -- autotune_engine.c had grown to 4120 lines. Same precedent and rationale
 * as profile_executor.c's own split (profile_executor_internal.h, 2026-09-01)
 * -- see that header's own top comment for the general shape of this move.
 * This header is NOT public API -- autotune_engine.h stays that -- it exists
 * purely so pieces that used to be one translation unit (and could reach
 * each other's `static` state and helpers for free) can still do so now that
 * they are five:
 *
 *   autotune_engine.c                -- task/lifecycle, the tick state
 *                                        machine (autotune_engine_tick_
 *                                        locked(), shared by both methods),
 *                                        autotune_begin_run_locked(), autotune_engine_
 *                                        run()/run_to_target(), get_status(),
 *                                        get_trace(), is_active()/
 *                                        is_active_on_zone()
 *   autotune_engine_guard.c          -- shared low-level plumbing (relay
 *                                        apply/release, escalate/abort,
 *                                        threshold scaling, trace unpack,
 *                                        "is a run in progress") plus the
 *                                        two persistence entry points,
 *                                        autotune_engine_abort()/accept()
 *   autotune_engine_step_identify.c  -- STEP method: settle/onset detection,
 *                                        the FOPDT fit and its guards
 *                                        (autotune_finalize_fit()), target-mode probe
 *                                        handling, pre-start thermal
 *                                        readiness
 *   autotune_engine_relay.c          -- RELAY method: the bang-bang law,
 *                                        the relay fit, autotune_engine_
 *                                        run_relay()
 *   autotune_engine_coupling.c       -- cross-zone coupling-matrix
 *                                        persistence job, the coupling
 *                                        matrix getter, RGA computation
 *
 * Every symbol declared below was `static` in the original single file and
 * is widened to file-scope-internal linkage ONLY because a sibling .c file
 * in this split now calls or reads it directly -- see each new file's own
 * top-of-file comment for which of these it defines vs. only consumes.
 * s_at_t/etc. moved here unchanged so all five files see the identical
 * layout; the original anonymous `static s_at_t s_at;` is now defined
 * (non-static) in autotune_engine.c and `extern`-declared here. Same for
 * AT_TAG -- non-static in autotune_engine.c, `extern` here.
 *
 * test_autotune_engine_prestart.c #includes every one of these five .c
 * files directly into one translation unit (same convention as
 * test_profile_executor_prestart.c's #include of its own split -- see that
 * file's header comment), so AT_TAG is defined once, non-static, in
 * autotune_engine.c and only declared `extern` here -- five independent
 * `static const char *AT_TAG = ...` in one TU would be a redefinition error
 * there even though it's fine in the normal separate-TU firmware build. */

#include "autotune_engine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "adaptive_tune.h" /* adaptive_tune_clear_ki_baseline() -- see this file's accept-path call site */
#include "flash_worker.h" /* uart_bridge_ext_run_on_flash_worker() -- see this
 * file's coupling_persist_job()/autotune_finalize_fit() comments below for why
 * autotune_finalize_fit()'s NVS write is routed through it rather than executed
 * directly on task_entry()'s own PSRAM-stacked task. Same mechanism, same
 * precedent as safety_cfg_store.c's nvs_save_store_job(), and the exact
 * hazard uart_bridge_ext.c:104-127's HAZARD block documents.
 *
 * Narrow header (esp_err.h only), not #include "uart_bridge.h" -- that
 * header pulls in hardware dependencies (ILI9488.h/screen_idle.h/kiln_io.h)
 * this file neither needs nor wants, and which are not part of this file's
 * host-test stub surface. */
#include "autotune_az_persist.h"
#include "heat_enable.h"
#include "kiln_cfg_store.h"
#include "kiln_cfg_swap.h"
#include "heater_output.h"
#include "tc_lag_comp.h" /* A5: tc_lag_comp_state_t in the relay workspace */
#include "tc_noise_detect.h" /* TCNOISE: the relay phase's own detector instances (advice only) */
#include "kiln_io_owner.h"
#include "ota_state.h" /* ota_http_heat_blocked_by_update() -- heat_interlock.h's own doc comment */
#include "profile_executor.h"
#include "readiness_gate.h"
#include "relay_authority.h"
#include "relay_cycles.h"
#include "safety_trip_words.h" /* safety_fault_source_words() -- ROADMAP.md M13, decode the
                                 * fault-source mask for the operator instead of a bare hex value */
#include "sim_backend.h"
#include "stack_margin.h"
#include "system_mode_gate.h"
#include "thermo_channel_read.h"
#include "tc_reading_hold.h"
#include "thermo_combine.h"
#include "zones_config_accessors.h"

extern const char *AT_TAG;

/* Pre-start warnings from the POLLED readers below, throttled to one line
 * each per boot.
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
#define LOG_PRESTART_ONCE(msg)                                                                       do {                                                                                                  static bool s_warned_once = false;                                                                if (!s_warned_once) {                                                                                 s_warned_once = true;                                                                             ESP_LOGW(AT_TAG, msg " (further occurrences this boot are suppressed)");                         }                                                                                              } while (0)

/* Same value and meaning as profile_executor.c's FALLBACK_AMBIENT_C (20.0f): a room-temperature default for when no cold-junction reading was
 * available. Not #include-shared because that constant is file-local there. */
#define AUTOTUNE_FALLBACK_AMBIENT_C 20.0f

/* Guards 1/2's progress window is gated on commanded_duty >= cfg.progress_duty_min (thermal_guard.c default 0.5). The all-zones relay's low branch is below
 * that, so the relay phase overrides progress_duty_min to this (any commanded duty > 0 arms guard 1/2), which keeps the window armed across both branches. */
#define AUTOTUNE_PROGRESS_DUTY_MIN_FOR_STEP_TEST 0.01f

/* E1 (AUTOTUNE_ALL_ZONES.md sec 3, "Per-zone runtime"): the heater and guard state of one tuned zone. s_at.zr[] is indexed by zone. */
typedef struct {
    heater_output_cfg_t heater_cfg;
    heater_output_state_t heater_state;
    thermal_guard_cfg_t guard_cfg;
    thermal_guard_state_t guard_state;
} at_zone_rt_t;

/* E6b: the engine fields az_claim overwrites, kept so a start the executor refuses puts them back. */
typedef struct {
    autotune_engine_state_t state;
    autotune_method_t method;
    autotune_scope_t scope;
    autotune_az_phase_t phase;
    uint8_t mask;
    uint32_t sig[3];
    uint8_t zone_index;
    float tau_climb_s, est_remaining_s;
    char abort_reason[96];
    bool end_op; /* ATWIN L2: az_end_op as the claim found it */
} at_az_prev_t;

typedef struct {
    kiln_io_t *io;
    MAX31856BusClass *thermo_bus;
    SafetyLinkClass *safety;

    SemaphoreHandle_t lock;
    TaskHandle_t task;

    autotune_engine_state_t state;
    autotune_method_t method;
    /* E3f: all-zones state. scope/az_phase/az_tuned_mask are reset by every begin_run; est_remaining_s and tau_climb_s
     * are written by E3k. */
    autotune_scope_t scope;
    autotune_az_phase_t az_phase;
    uint8_t  az_tuned_mask;
    at_az_prev_t az_prev;    /* E6b: what az_claim overwrote (restored by a refused start); here (PSRAM) so it is not internal .bss */
    uint32_t az_sig[3];      /* E6b: per-zone wiring signature at the run's start (autotune_az_zone_sig); Accept refuses when a tuned zone's differs now */
    float    tau_climb_s;
    float    est_remaining_s;
    /* E3k: all-zones run. az_ws is the PSRAM workspace (autotune_engine_allzones.c; only the engine task and the start/finish
     * paths touch it, never under this lock); az_started is set once the executor run is up (the tick does nothing before),
     * az_abort_req is the cross-task abort request abort_locked() leaves for the engine task (the executor is never called
     * with this lock held), the reason goes to abort_reason. az_flags: AUTOTUNE_AZ_FLAG_*. */
    struct az_ws *az_ws;
    bool     az_started;
    bool     az_abort_req;
    bool     az_end_op;       /* ATWIN L2: the last all-zones run ended on the operator's own Stop (kept until the next run starts; az_abort_op is consumed at the end) */
    bool     az_abort_op;     /* the pending abort request is an operator Stop (not a fault, watchdog or guard abort): a valid dwell then still gives the Quick result */
    uint32_t az_flags;
    bool     az_restored;     /* the DONE result was restored from flash after a restart (autotune_az_persist.h) */
    uint32_t az_saved_at_s;   /* wall-clock seconds the result was persisted (0 = unknown); set by the DONE save and the restore */
    int32_t  az_cfg_id;       /* the active kiln_cfg id at DONE: a result never restores or accepts onto another kiln */
    uint32_t az_hash[3];      /* per tuned zone, at DONE: autotune_az_zone_hash (tc type, cal offset, gains, model) */
    bool     az_boot_ready;   /* autotune_engine_boot_config_ready(): kiln_cfg_store_init finished (the zones config is final for this boot) */
    bool     az_swap_cached;  /* L4: the last kiln_cfg_swap_is_pending() answer (asked at most every 5 s while pending) */
    uint32_t az_swap_next_tick;
    bool     az_restore_done; /* the one boot restore attempt has run (or was cancelled by a dismiss / new start) */
    float    az_t_amb_c, az_t_cp_c; /* E5: the run's ambient and checkpoint temperature (the loss model's range), NaN = none */
    bool     az_t_defaulted;  /* atpage: az_t_stated_c is the default (the field was blank); not persisted */
    bool     az_long_warmup;  /* ATCANDLE1: the run was started with the fixed 60 min warm-up hold (not persisted) */
    float    az_t_stated_c;   /* atpage: the T_test the owner stated (or the default that was used) at the start; az_t_test_c is where the test was really taken (NaN = no run) */
    float    az_t_test_c;     /* E3l: the T_test the climb ended on, and the dwell result (NaN = none); copied out by the exit funnel */
    float    az_k_i[3], az_w_i[3], az_kprime_dwell[3], az_l_meas_s[3];
    uint32_t az_dwell_s;
    bool     az_warmup_hold;  /* ATCANDLE-L5: display only, set by az_status_update */
    uint32_t az_dwell_max_left_s, az_relay_need_s; /* ATDWELL-A: display only, set by the status update in the dwell, 0 elsewhere */
    az_result_t az_res[3];   /* E3p: the per-zone result (zone-indexed), written by the exit funnel */
    float    az_u_cp[3];     /* E3k: the checkpoint hold duty per tuned zone (NaN = unmeasured), kept after the workspace is freed */
    uint32_t az_cp_s;         /* E3k: run seconds at the checkpoint decision (0 = none) */
    uint8_t  zone_index;
    float    step_duty;
    autotune_rule_t step_rule; /* AUTOTUNE_METHOD_STEP only -- SIMC or Cohen-Coon, see
                                 * autotune_engine_run()'s header comment for why only
                                 * those two are valid here. */

    /* Target-temperature step mode (AUTOTUNE_METHOD_STEP only). Reset to
     * false/0 at the top of every autotune_begin_run_locked() call so a plain
     * duty-based run never inherits a previous target-mode run's state. */
    bool     target_mode;   /* true: this run is autotune_engine_run_to_target(), not _run() */
    bool     probe_phase;   /* true while PHASE 1 (probe) is in progress; target_mode only */
    float    target_c;      /* requested (or defaulted) target; target_mode only */
    float    probe_k_rough; /* K estimated from the probe fit; target_mode only, 0 until valid */
    /* Post-hoc landing point -- computed by autotune_finalize_fit() once the
     * identification step's OWN fit is in (baseline_c + k_gain_c_per_duty *
     * step_duty, i.e. what the fitted model says this step actually
     * asymptotes to), NOT the requested target_c. target_mode only, 0 until
     * DONE with a valid model. See AUTOTUNE_TARGET_ACHIEVED_WARN_C's own
     * comment for why this can legitimately differ from target_c. */
    float    target_achieved_c;

    /* Relay-feedback method only (AUTOTUNE_METHOD_RELAY). relay_on is the
     * current branch of the bang-bang law, held across the band so the relay
     * has real hysteresis rather than switching on every noise wiggle; it is
     * also what the cycle counter watches for edges. */
    bool     relay_on;
    relay_model_t relay;
    /* C2: what a relay Accept needs to also write a plant model. Per-tick sums close into a ring
     * of the last 4 whole cycles' mean temperature/duty at each on->off edge. */
    bool     relay_t0_captured;     /* first valid approach tick seen */
    float    relay_t0_c;            /* start temperature T0: the first valid approach reading */
    /* Delivered relay state per trace sample: heater-on ticks since the previous sample (normally 10 of
     * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S ticks). One byte a sample (1.4 KB) next to the trace, so the Fourier sums
     * at the measured Tu are EXACT over stored data; Tu is unknown until the run ends, so per-tick accumulation
     * at a running estimate would not be. */
    bool     relay_model_ok;        /* relay_fopdt below is a usable model (saved by default only if !warm) */
    bool     relay_model_warm;      /* T0 >= AUTOTUNE_RELAY_MODEL_MAX_START_C: saved only with the override */
    fopdt_model_t relay_fopdt;
    char     relay_model_note[72];  /* why no model, or empty */

    uint32_t   elapsed_s; /* time in the current phase, updated every tick */
    /* Set ONCE per run by autotune_begin_run_locked(), never touched at a phase
     * transition -- see AUTOTUNE_ENGINE_WHOLE_RUN_MAX_DURATION_S's own
     * comment for why phase_start_tick alone cannot bound a multi-phase
     * (settle/probe/settle/identify) target-mode run. */

    at_zone_rt_t zr[MAX31856_CHANNEL_COUNT]; /* per-zone runtime, see at_zone_rt_t */

    bool  per_zone_blocked;
    uint32_t global_fault_source; /* 0 = none asserted by this run -- mirrors
                                    * profile_executor.c's field of the same
                                    * name; see autotune_escalate_and_abort()'s `global`
                                    * branch and the clearing next to
                                    * clear_block_if_any() below. */
    char  abort_reason[96];

    /* Row-indexed by observed zone, not just the zone under test --
     * TODO.md 6A.5(b): every configured zone is sampled every period while
     * STEPPING, at the same tick, so any zone's trace can be fit against
     * the SAME duty step applied to s_at.zone_index. zone_baseline_c is
     * captured at the same SETTLING->STEPPING transition as the tested
     * zone's own baseline_c used to be. */
    float zone_baseline_c[MAX31856_CHANNEL_COUNT];
    bool  zone_baseline_valid[MAX31856_CHANNEL_COUNT];
    /* Readiness-check state (Phase 7c pre-start thermal readiness): the
     * FIRST valid reading seen for each zone after entering SETTLING,
     * captured once (readiness_start_captured) and never touched again
     * this SETTLING phase. Used only to estimate a slope (degC/s) over the
     * SETTLE_S window at the SETTLING->STEPPING transition below, so a
     * zone that is low but still visibly cooling/heating is told apart
     * from one that is genuinely flat. Reset at every SETTLING entry
     * (autotune_begin_run_locked() and handle_probe_done_locked()'s rewind), same
     * as the other SETTLING->STEPPING-transition state above. */
    float zone_last_valid_c[MAX31856_CHANNEL_COUNT]; /* carry-forward for a zone's momentary bad read, so one dropped
                                                        * sample on a non-tested zone doesn't NaN its whole trace */
    /* Packed, 2 bytes a sample per zone -- see autotune_engine.h. */
    autotune_trace_sample_t zone_trace[MAX31856_CHANNEL_COUNT][AUTOTUNE_ENGINE_MAX_SAMPLES];
    uint16_t trace_count; /* shared sample index -- every zone's row advances together */
    /* E3n: the all-zones trace (autotune_engine_allzones_trace.c). zone_trace above holds the decimated readings; these are the delivered
     * duty byte per zone and the segment marker byte per sample (5.76 kB, PSRAM like the rest of s_at); the period is seconds per sample. */
    uint8_t  az_trace_duty[MAX31856_CHANNEL_COUNT][AUTOTUNE_ENGINE_MAX_SAMPLES];
    uint8_t  az_trace_seg[AUTOTUNE_ENGINE_MAX_SAMPLES];
    uint8_t  az_trace_flag[AUTOTUNE_ENGINE_MAX_SAMPLES]; /* E6b: AUTOTUNE_AZ_TRACE_Q_* per sample */
    uint32_t az_run_gen;                                  /* E6b: bumped by every accepted start; a trace download compares it per batch */
    uint16_t az_trace_period_s;

    float actual_c;
    bool  actual_valid;
    float duty;

    /* Cold-junction reference captured at the SETTLING->STEPPING transition
     * (or AUTOTUNE_FALLBACK_AMBIENT_C if no cj reading was available) --
     * see autotune_finalize_fit()'s physical-plausibility check for why this, not
     * zone_baseline_c, is the right reference for "can this zone reach
     * max_temp_c at all". */
    float    step_ambient_c;
    fopdt_model_t    model;
    autotune_gains_t proposed_gains;
    float            predicted_max_ramp_c_per_hr;
    float            predicted_max_ramp_ambient_c_per_hr; /* see autotune_engine_status_t's own field of this name */

    /* Zone gain write reservation: the only holders are accept() and the all-zones accept (the old restore handler was
     * removed 2026-12-28). Both accessors take/release s_at.lock internally and never hold it across the write -- the
     * actual mutual exclusion is that autotune_begin_run_locked() checks this flag at the same commit point (under
     * the same lock) it checks state_is_running(), so a reservation makes a concurrent autotune start refuse cleanly.
     * A single flag (not a per-zone array) is correct: gain writers and the engine each serialize to one live user. */
    bool     external_write_reserved;
    uint8_t  external_write_reserved_zone;

} s_at_t;

extern s_at_t s_at;


/* ---- "a test is in progress" -- the one definition of it (autotune_engine_
 * guard.c). There are four running states across two methods, and every
 * place that used to spell out "SETTLING || STEPPING" (relay authority,
 * mutual exclusion with profile_executor, the tick's own early-out, the
 * abort paths) has to agree about all four or the engine can end up driving
 * relays in a state the rest of the firmware believes is idle. */
bool state_is_running(autotune_engine_state_t s);
/* Persisted all-zones DONE result (autotune_engine_allzones.c): save once at DONE, restore at boot, erase on accept / dismiss / new start. All run on
 * the caller's task with NO lock held (the flash write hops onto bx_flash_worker). */
void az_persist_save_done(void);
void az_persist_restore_tick(void);
uint32_t autotune_az_zone_hash(uint8_t z);
bool az_cfg_matches(uint8_t tuned_mask, const uint32_t zhash[3]);
void az_persist_erase(void);
uint32_t at_ticks_to_s(TickType_t t);
uint32_t at_ticks_to_ms(TickType_t t);

void abort_locked(const char *reason);

/* E3f: the start refusals begin_run applies before it claims anything, split so the all-zones prestart runs the same
 * ones (autotune_engine.c). Global: system gate, update in flight, sweep, link, own TC, zone config. Per zone: relay
 * mask, monitor-only, on/off, no thermocouple, a profile on the zone. Neither takes a lock. */
bool autotune_prestart_global_checks(uint8_t zone_index, char *err_msg, size_t err_cap);
bool autotune_prestart_zone_checks(uint8_t zone_index, char *err_msg, size_t err_cap);

/* ---- all-zones skeleton (autotune_engine_allzones.c), E3f -------------------------------------------------
 * The bring-up schedule the start estimate and feasibility check are built on (plan section 2.1). */
#define AUTOTUNE_AZ_CANDLE_RATE_C_PER_HR 80.0f
#define AUTOTUNE_AZ_CANDLE_TARGET_C 120.0f
#define AUTOTUNE_AZ_CANDLE_HOLD_S 3600.0f
/* ATCANDLE1 (docs/sim/ATCANDLE_STUDY.md, rule H1a): the warm-up hold ends early (never past AUTOTUNE_AZ_CANDLE_HOLD_S) once EVERY tuned zone has been within the band of
 * AUTOTUNE_AZ_CANDLE_TARGET_C with a 5 min change of at most the slope, on valid unheld readings, for the settle window, and the hold has lasted the floor. */
#define AUTOTUNE_AZ_CANDLE_SETTLE_BAND_C 3.5f
#define AUTOTUNE_AZ_CANDLE_SETTLE_SLOPE_C_PER_MIN 0.15f
#define AUTOTUNE_AZ_CANDLE_SETTLE_WINDOW_S 300u
#define AUTOTUNE_AZ_CANDLE_SETTLE_MIN_HOLD_S 600u
#define AUTOTUNE_AZ_RAMP_RATE_C_PER_HR 150.0f   /* FALLBACK ramp rate: used when no tuned zone has a plausible wizard max_ramp (the rate is otherwise the smallest tuned zone max_ramp, up to AUTOTUNE_AZ_RAMP_RATE_MAX_C_PER_HR) */
#define AUTOTUNE_AZ_RAMP_RATE_MAX_C_PER_HR 600.0f /* the autotune never ramps faster than this: a wizard max_ramp above it is clamped to it (up to the implausible limit below) */
#define AUTOTUNE_AZ_RAMP_RATE_IMPLAUSIBLE_C_PER_HR 1000.0f /* a wizard max_ramp above this is implausible (a unit slip): the fallback applies; between MAX and this it is clamped to MAX */
#define AUTOTUNE_AZ_CP_FRACTION 0.75f           /* T_cp = T_amb + f (T_test - T_amb) */
#define AUTOTUNE_AZ_CP_SKIP_MARGIN_C 100.0f     /* checkpoint skipped within this of the candle or the start */
#define AUTOTUNE_AZ_CP_HOLD_EXPECTED_S 3300.0f  /* expected checkpoint hold: 0.4-1.0 h measured on the owner_real kilns and the stock presets (20 min minimum, 60 min cap), 55 min kept */
#define AUTOTUNE_AZ_SETTLE_EXPECTED_S 2700.0f   /* expected settle into the band (every zone's 5 min mean within 1.5 C of T_test): 0.15-1.3 h measured, 45 min kept; after the checkpoint the DISPLAY estimate uses the measured tau (the stop decision never does) */
#define AUTOTUNE_AZ_SETTLE_TAU_FRAC 0.10f       /* the settle expectation after the checkpoint: this x the measured tau_climb, within [AUTOTUNE_AZ_SETTLE_MEASURED_MIN_S, MAX] */
#define AUTOTUNE_AZ_SETTLE_MEASURED_MIN_S 1200.0f
#define AUTOTUNE_AZ_SETTLE_MAX_EXPECTED_S 10800.0f
#define AUTOTUNE_AZ_RAMP_ATTAIN_C_PER_HR 240.0f  /* the start estimate: a commanded ramp above this is not followed on average (owner_real at 300 C/h: candle-to-T_cp leg ran at 0.75-0.8 of it; at 150 C/h it ran at 1.0) */
#define AUTOTUNE_AZ_CLIMB_ATTAIN_C_PER_HR 195.0f /* the same for the climb T_cp -> T_test (Q4 duty cap and the detector's two 10 min windows: 0.65 of 300 C/h at 910 C) */
#define AUTOTUNE_AZ_DWELL_EXPECTED_S 5400.0f    /* 90 min minimum dwell */
#define AUTOTUNE_AZ_RELAY_EXPECTED_S 3600.0f
#define AUTOTUNE_AZ_RUN_CAP_S (16.0f * 3600.0f) /* whole-run cap, and the estimate refusal bound (Q9) */
#define AUTOTUNE_AZ_ESTIMATE_SLACK_S 5400.0f    /* the START only: a start is refused when the estimate is over the cap by MORE than this (the start estimate runs up to +0.7 h long on the owner and stock kilns, +2 h on some M1 presets), and warned whenever it is over the cap at all. The checkpoint STOP decision does not use the re-fitted estimate: it is origin/dev's rule (az_ws_est_decision_s), no slack. */
#define AUTOTUNE_AZ_ARRIVAL_BAND_C 100.0f           /* the climb runs at no more than the arrival rate over the last this many C below T_test */
#define AUTOTUNE_AZ_ARRIVAL_RATE_C_PER_HR 150.0f
#define AUTOTUNE_AZ_T_TEST_LOW_KILN_C 800.0f /* the default T_test is never under min(0.85 x max, this): 765 C on a 900 C kiln, 800 C on 1000 C, unchanged 910 C on 1300 C */
#define AUTOTUNE_AZ_T_TEST_DEFAULT_FRACTION 0.70f /* of the lowest tuned zone max_temp_c (owner_real study 2026-12-20: 9.7-11.5 h on every owner variant and mismatch, completes where 0.85 fails) */
#define AUTOTUNE_AZ_T_TEST_KILN_MARGIN_C 20.0f  /* atpage: a STATED T_test above (lowest tuned max_temp_c - this) is refused at the start (the dwell overshoots by up to 7 C; ATHIGH study); the default is never refused */
#define AUTOTUNE_AZ_T_TEST_KILN_MARGIN_TOL_C 0.06f /* the page sends 0.1 C steps: rounding a typed value adds at most 0.05 C, plus 0.01 for float32 and the 0.005 degree floor slop. Must stay under 0.1 C: the next whole F above a limit that is a whole C is at least 0.2 F = 0.11 C away */
#define AUTOTUNE_AZ_T_TEST_MARGIN_C 100.0f      /* every tuned zone must read below T_test - this (Q19) */
#define AUTOTUNE_AZ_S8_MARGIN 0.8f              /* commanded rate must stay under this x an enabled S8 threshold */

/* Expected total run time before heat (Q9): candle, ramp to T_cp, expected checkpoint hold, ramp to T_test, 90 min dwell,
 * 1 h relay. start_c is the coldest tuned reading; max_ramp_c_per_hr the smallest configured max_ramp (0 = none set). */
float autotune_az_estimate_best_case_s(float start_c, float t_test_c, float max_ramp_c_per_hr); /* the BEST CASE: fixed constants, short by 2.65 h on average (SIZEPOW). The start refusal stays on it so no accepted start is ever refused. */
bool autotune_az_start_refused(float est_s); /* over the cap by more than the slack; takes the BEST-CASE estimate */
/* ATEST (SIZEPOW question 3): the honest estimate for the warning and the displayed time. The best case's schedule part (candle, ramp to T_cp, hold)
 * plus a climb at the net rate the kiln's own first-heat rate allows, plus settle + dwell + relay as AUTOTUNE_AZ_FIT_TAU_FRAC x the kiln's heat-loss time
 * constant. first_heat_cpm (C/min, 0 = size or power unknown) falls back to AUTOTUNE_AZ_FIT_DEFAULT_CPM; kiln_max_c (the lowest tuned maximum) must be valid, else the best case
 * is returned. Never below the best case, never above AUTOTUNE_AZ_FIT_MAX_S (unless the best case is). Never a refusal. */
float autotune_az_estimate_s(float start_c, float t_test_c, float max_ramp_c_per_hr, float kiln_max_c, float first_heat_cpm);
float autotune_az_displayed_remaining_s(float in_run_s, float honest_total_s, float elapsed_s); /* ATEST, display only: max(in-run estimate, honest total - elapsed), never negative */
#define AUTOTUNE_AZ_FIT_DEFAULT_CPM 6.4f     /* ATEST: first-heat rate used when size or power is unknown: the rate of every plant the fit was made on */
#define AUTOTUNE_AZ_FIT_MAX_S (10.0f * AUTOTUNE_AZ_RUN_CAP_S) /* ATEST: the largest value the fit may return (the best case may still be larger) */
#define AUTOTUNE_AZ_FIT_DMAX 0.6f            /* ATEST: duty at which the rated power holds the kiln maximum (the loss prior): fitted on the 83 main-grid runs that ran their course */
#define AUTOTUNE_AZ_FIT_TAU_FRAC 0.45f       /* ATEST: settle + dwell + relay = this x tau, tau = 60 (Tmax - 20) / (R x DMAX) seconds (5.56 h on the owner kiln) */
#define AUTOTUNE_AZ_FIT_RAMP_CAP_C_PER_HR 150.0f /* ATEST: the candle-to-T_cp and the climb run at no more than this on average (the sims at a 300 C/h wizard ramp attain this) */
#define AUTOTUNE_AZ_FIT_CLIMB_NET_FRAC 0.6f  /* ATEST: the climb follows this fraction of the net rate the first-heat rate leaves after the heat loss */
#define AUTOTUNE_AZ_FIT_ARRIVAL_C 30.0f      /* ATEST: the last this many C of the climb run at no more than AUTOTUNE_AZ_FIT_ARRIVAL_RATE_C_PER_HR */
#define AUTOTUNE_AZ_FIT_ARRIVAL_RATE_C_PER_HR 30.0f
#define AUTOTUNE_AZ_FIT_NET_MIN_C_PER_HR 5.0f
#define AUTOTUNE_AZ_WARN_FRAC 0.85f /* AT-FIT (a): the start response warns when the predicted run time is at or over this fraction of the 16 h cap */
/* AT-FIT (a): the predicted total run time: the estimate with its flat relay allowance replaced by the predicted relay time. Never a refusal. */
float autotune_az_predicted_total_s(float est_s, uint32_t relay_need_s);
/* AT-FIT (a): writes the start warning (no quotes or backslashes: it goes into JSON as is) and returns true when total_s is at or over AUTOTUNE_AZ_WARN_FRAC x the cap; else out is empty. */
bool autotune_az_start_warning(float total_s, char *out, size_t cap);
/* The ramp rate the schedule commands: min(150, max_ramp) when a max_ramp is set. */
float autotune_az_ramp_rate_c_per_hr(float max_ramp_c_per_hr);


/* ---- E3k: bring-up and checkpoint (autotune_engine_allzones.c orchestration, autotune_engine_allzones_fit.c fits) ------
 * One PSRAM workspace per run (Q10), allocated at start and freed by the run's single exit funnel. Only the engine task
 * (and start / the funnel, never concurrently with it) touches it; it is never read under s_at.lock. */
#include "autotune_allzones_ident.h"
#include "profile_executor.h"

#define AZ_SAMPLE_TICKS 10u                /* engine ticks (1 Hz) per fit sample: the gb / exp-fit sample period AAZ_GB_SAMPLE_S */
#define AZ_DELIVERED_WIN_SAMPLES 6u        /* delivered duty = on-ticks over the trailing 60 s (one heater window): a 10 s sample of a relay is 0 or 1 */
#define AZ_RAMP_MIN_SAMPLES 12u            /* ramp-1 store: 2 min means of reading and delivered duty */
#define AZ_RAMP_N 500                      /* 16 h of 2 min means (the whole-run cap) */
#define AZ_CURVE_BIN 5                     /* 10 min bins of the ramp store for aaz_hold_curve_fit_offset (needs >= 4 samples, >= 5 bins) */
#define AZ_HOLD_N 400                      /* checkpoint hold samples at 10 s: the 60 min cap is 360 */
#define AZ_WIN_N AAZ_GB_WIN_N              /* k' window: the last 10 min of ramp 1 */
#define AZ_CP_HOLD_MIN_S 1200u             /* Q6: 20 min before the first convergence check */
#define AZ_CP_HOLD_MAX_S 3600u             /* Q6: 60 min cap, then flagged unconverged (never a stop) */
#define AZ_CP_CHECK_SAMPLES 6u             /* convergence checked once a minute */
#define AZ_CP_LAG_SAMPLES 60               /* u_inf of the first n - lag samples against all n (10 min) */
#define AZ_CP_TOL 0.02                     /* 2 % */
#define AZ_UNCONV_AGREE_FRAC 0.03          /* ATHEADROOM P2: a stationary zone whose u_inf did not converge is acceptable only if its last-window mean and its full-fit u_inf agree within this fraction of the window mean (one place); its hold duty is then their midpoint */
#define AZ_REFIT_SAMPLES 60u               /* gb refit every 10 min (Q12) */
#define AZ_BACKOFF_SAMPLES 30u             /* Q4: duty backoff judged per 5 min */
#define AZ_BACKOFF_FACTOR 0.85f
#define AZ_BACKOFF_FLOOR 0.25f
#define AZ_SENSOR_INVALID_TICKS 3u         /* consecutive invalid readings of a tuned zone before the run aborts */
#define AZ_RATE_CAP_MARGIN 0.8f            /* Q4: ramp 2 rate <= 0.8 k'_ramp (0.9 - u_hold(T)) */
#define AZ_RATE_CAP_DUTY 0.9f
#define AZ_RATE_CAP_FLOOR_FRAC 0.2f        /* of the commanded ramp rate: guard 1's own minimum rise */
#define AZ_SEG_NONE 0xFFu
/* E3l: the climb detector, the settle into band and the dwell (plan section 3 / 2.1 step 3). Samples are 10 s. */
#define AZ_CLIMB_MIN_SAMPLES (2u * AZ_WIN_N) /* the detector runs once two 10 min windows of the climb exist */
#define AZ_HRC_RING 64                       /* ATHEADROOM P4: (T, P) points kept, one per 10 min (10 h 40 min of climb) */
#define AZ_HRC_SUSTAIN_SAMPLES 60u           /* ATHEADROOM P4: P over the limit for 10 min in a row */
#define AZ_BAND_C 1.5f                       /* the dwell starts when every zone's 5 min mean reading is within this of T_test ... */
#define AZ_BAND_SAMPLES 30u                  /* ... for 5 min (the dwell then counts from the start of that stretch); also the mean's length */
#define AZ_SETTLE_MAX_SAMPLES 1440u          /* 4 h to get into band, else no dwell result (flagged) */
#define AZ_PIN_DUTY 0.99f                    /* test_stop: mean commanded duty at or over this ... */
#define AZ_PIN_SAMPLES 60u                   /* ... over 10 min while out of band ... */
#define AZ_LOW_PIN_DUTY 0.01f                /* AT-FIT (c): pinned low: the 10 min mean commanded duty at or under this while the zone reads above the band ... */
#define AZ_LOW_PIN_SAMPLES 180u              /* ... for 30 min in a row (3 x the 10 min window and over any heater window, 600 s at most; a zone that is only coasting down into the band falls at the slope below) */
#define AZ_PIN_SLOPE_C_MIN 0.05f             /* ... and the zone's 10 min least-squares slope is at or under this (a lagging zone still rising can get there) */
#define AZ_HOLD_REFUSE_MAX 30u               /* consecutive hold_now refusals that abort the run */
#define AZ_DWELL_MIN_SAMPLES 540u            /* 90 min minimum dwell (never shortened, plan) */
#define AZ_PLAN_MARGIN_S 1800.0f             /* atplan: the planned level's estimate (anchored to the origin estimate) must fit the 16 h cap with this much to spare. Measured on the sim (ATLOW_STUDY section 11): margin 0 plans 4 main-grid stops and one of them ends at 15.73 h with RELAY_TIME and RELAY_SKIPPED; 0.5 h plans 2, which end 13.77 h and 13.47 h (about 2 h before the aim), both with the relay done. Margin 0 is therefore not used. The alternative to a plan is the stop (no result), and a planned run that still overruns ends at the E3v budget hold */
#define AZ_PLAN_ABOVE_CP_C 50.0f             /* atplan: the planned level is at least this far above the checkpoint temperature (no cooling down to it) */
#define AZ_DWELL_CHECK_SAMPLES 60u           /* stop rule checked every 10 min after the minimum */
#define AZ_DWELL_N 1440u                     /* 4 h maximum: the dwell store */
#define AZ_DWELL_SECOND_MIN_SAMPLES 720u     /* ATDWELL-A: from 120 min of dwell a failing stop rule gets a second chance on the last window only */
#define AZ_DWELL_SECOND_WIN_SAMPLES 360u     /* the second chance's window: the last 60 min */
#define AZ_DWELL_SECOND_TREND_FRAC 0.03      /* refused when the window's least-squares slope, carried over 2 more hours, exceeds this fraction of the window mean */
#define AZ_DWELL_SECOND_TREND_FRAC_MAX 0.12  /* ATDWELL-P2: the floor rises linearly from AZ_DWELL_SECOND_TREND_FRAC at AZ_DWELL_SECOND_MIN_SAMPLES (120 min) to this at AZ_DWELL_N (240 min) */
double az_dwell_second_floor(unsigned n);    /* the floor at n dwell samples (pure, for the host tests) */
#define AZ_LOW_LEVEL_C 800.0f                /* ATLOWLVL: a hold-only result measured below this test temperature is saveable on request (a zone without a two-point loss curve has its gain only at that level) */
#define AZ_DWELL_SECOND_MIN_ZONES 2u         /* the second chance needs at least this many tuned zones */
#define AZ_DWELL_CONV_TAU_FRAC 0.1           /* E3v: the lag grows with the fitted tau: max(AZ_DWELL_CONV_LAG, 0.1 tau), at most half the dwell */
int az_dwell_conv_lag(double tau_s, int n);   /* samples; pure, for the host tests */
#define AZ_DWELL_CONV_LAG 60                 /* u_inf of the first n - 10 min against all n, 2 % (aaz_exp_fit_converged) */

typedef enum { AZ_P_RAMP = 0, AZ_P_HOLD, AZ_P_CLIMB, AZ_P_SETTLE, AZ_P_DWELL, AZ_P_RELAY } az_p_t;

/* E3o: hand-over and relay drive (autotune_engine_allzones_relay.c). Hand-over: the executor is stopped (relays off, board lock kept) and the engine
 * claims every tuned zone within AZ_HANDOVER_MAX_S, else the run ends with the Quick result. The relay (plan 2.1 step 4) is centred on the measured
 * hold, d from 0.1 grown by aaz_relay_next_d, hysteresis h >= 3 sigma of the mean reading; one relay-mask command per 1 Hz tick. */
#ifndef AZ_HANDOVER_MAX_S
#define AZ_HANDOVER_MAX_S 5u               /* the claim of every tuned zone must land within this many seconds of the executor stop */
#endif
#define AZ_TAN_N 90u                       /* E3p: the first 15 min of readings per zone, kept for the cold-start tangent L (relay skipped) */
#define AZ_RELAY_N 720u                    /* relay store: the floor, 720 x 10 s = 2 h */
#define AZ_RELAY_N_MAX 1440u               /* AT-FIT: the store's capacity, 1440 x 10 s = 4 h; the run's limit w->rl_ncap is scaled with the predicted Tu between AZ_RELAY_N and this */
#define AZ_RL_STORE_MARGIN 2.0             /* AT-FIT: the limit is this x the predicted relay time (the prediction runs short on a loop slower than its dead-time guess: 100 s, or a tangent that tracks a longer L only weakly) */
#define AZ_RELAY_COLS 9u                   /* mean reading, common delivered duty, 3 zone readings, 3 zone delivered duties, the commanded high fraction of the sample */
#define AZ_RL_RAW_MAX 60u                  /* the raw on-fraction ring: the longest delivered boxcar, one heater window of up to 600 s in 10 s samples */
#define AZ_RELAY_CYCLES 4u                 /* settled whole cycles (5 rising edges) before the relay is done */
#define AZ_RELAY_H_FLOOR_C 0.1f            /* hysteresis floor when the measured noise is tiny */
/* atswing2: the relay swing bar (thermal guard 1/2 relay branch) is AZ_RL_SWING_BAR_F x h, at least AZ_RL_SWING_BAR_MIN_C, at every test temperature (ATCANDLE_STUDY.md 8) */
#define AZ_RL_SWING_BAR_F 0.3f
#define AZ_RL_SWING_BAR_MIN_C 0.1f
/* atswrev2: the relay response check. A zone that follows the relay shows a component at the relay period in its reading (10-sample mean), however much it lags; a stalled reading that drifts
 * shows a trend and noise only. Per zone one point every AZ_RL_RESP_STEP valid ticks is kept over the current full relay cycle (flip to high to flip to high, at most AZ_RL_RESP_PTS points);
 * at the cycle's close a constant, a straight line and a sine and cosine at the cycle period are fitted jointly (the line is not removed first: that would take up to 61 percent of a fundamental in phase with the cycle) and the amplitude A of the fundamental is the length of the (sine, cosine) pair (phase does not matter). A judged cycle with A under
 * max(AZ_RL_RESP_MIN_F x h, AZ_RL_RESP_MIN_ABS_C) is a no-response cycle; AZ_RL_RESP_N of them in a row end the zone (RELAY_STALLED, as the swing guard ends it); a cycle with a response resets
 * the count. A cycle is judged only when it has no overflow, at least AZ_RL_RESP_MIN_PTS points and valid points covering AZ_RL_RESP_COVER_F of its length; otherwise it neither counts nor
 * resets. The first AZ_RL_RESP_ARM full cycles only arm the check. */
#define AZ_RL_RESP_N 3u
/* RLDEAD (docs/sim/G1SLOW_STUDY.md section 13, item 6; az_rl_dead_zone): the fall of a zone's cycle mean over the four fit cycles that ends the run, as a base plus a share of the zone's own swing
 * (healthy rows reach 0.70 of it, the dead rows that change the stored gains by more than 7 % start at 1.30 of it), and the share of that fall the last cycle must still show (a one-time step of
 * the reading: at most 0.12; the same dead rows: 0.21 and more). */
#define AZ_RL_FALL_BASE_C 3.5f
#define AZ_RL_FALL_SWING 0.35f
#define AZ_RL_FALL_LAST 0.15f
#define AZ_RL_CT_NONE_S 60u /* RLDEAD (az_rl_no_current_slot): relay-on seconds without current of the zone's own, proven sensor */
#define AZ_RL_CT_ALIVE_S 10u /* RLDEAD (az_rl_dead_zone): a zone whose own, proven sensor read its current within this many relay-on seconds heats: its falling reading is not judged */
#define AZ_RL_CT_KEEP 0.80f  /* RLDEAD: "its current" = at least this part of the highest reading of the same relay phase (never a stored normal current; a 14 % mains dip stays above it): under it part of the element is gone and the reading is judged */
#define AZ_RL_CT_NEVER 0xFFFFu /* RLDEAD: rl_ct_age_s of a sensor that read no current in this relay phase */
#define AZ_RL_RESP_STEP 5u
#define AZ_RL_RESP_PTS 400u
#define AZ_RL_RESP_MIN_PTS 12u
#define AZ_RL_RESP_COVER_F 0.8f
#define AZ_RL_RESP_ARM 2u
#define AZ_RL_RESP_MIN_F 0.07f
#define AZ_RL_RESP_MIN_ABS_C 0.02f
#define AZ_RELAY_MARGIN_C 50.0f            /* skip the relay when T_test is above the kiln max less this (0.25 of the span on small spans) */
#define AZ_RELAY_MARGIN_SPAN_FRAC 0.25f
#define AZ_CP_CMD_GAP 0.05                 /* E3o load cap: commanded hold duty above the delivered one by more than this is the cap (or min-on) holding it back */
#define AZ_RL_NONE 0u
#define AZ_RL_STOP 1u                      /* the executor stop is being (re)tried */
#define AZ_RL_CLAIM 2u                     /* stopped; claiming the zones, deadline AZ_HANDOVER_MAX_S */
#define AZ_RL_DRIVE 3u
#define AZ_RELAY_MAX_S (AZ_RELAY_N_MAX * 10u) /* E3s / AT-FIT: the longest a relay is predicted to need (the 4 h sample store ends it) */
#define AZ_RELAY_MIN_S 2700u /* E3s: the shortest relay the 20-seed E3q sweep finished (four settled cycles from the hand-over) is 2720 s; with less than this left under the 16 h cap it is not started */
#if defined(ESP_PLATFORM) && defined(AZ_RELAY_ENABLED)
#error "AZ_RELAY_ENABLED is a host-test hook and must never be defined in a target build"
#endif
#ifndef AZ_RELAY_ENABLED                   /* test hook: host cases that predate the relay keep ending at the dwell */
#define AZ_RELAY_ENABLED() true
#endif

/* E3n: decimation of the all-zones trace. 16 h = 5760 ten-second samples; 1440 stored samples need a stride of 4 (one per 40 s: 540 per
 * 6 h tau, well over the 100 the plan asks for). A stride of 1 is the negative test: a run past 4 h overflows the trace. */
#ifndef AZ_TRACE_STRIDE
#define AZ_TRACE_STRIDE 4u
#endif
typedef struct {
    float    t_sum[AAZ_MAX_ZONES], d_sum[AAZ_MAX_ZONES];
    uint16_t t_n[AAZ_MAX_ZONES];
    uint16_t n;        /* 10 s samples accumulated toward the next stored one */
    uint8_t  ev;       /* event bits (AUTOTUNE_AZ_TRACE_SEG_*) seen since the last stored sample */
    uint8_t  key;      /* phase and segment of the last sample */
    bool     started;
    uint8_t  inv;      /* E6b: slot bits that had an invalid-reading tick inside the stored sample being built */
    uint8_t  gap;      /* E6b: engine ticks without a sample (relay hand-over, verification window) toward the next held sample */
} az_trace_acc_t;

typedef struct az_ws {
    /* run configuration (az_ws_init) */
    uint8_t  nz;                           /* tuned zones, slot k <-> zone zi[k] */
    uint8_t  zi[AAZ_MAX_ZONES];
    uint8_t  seg_cand, seg_cp, seg_final;  /* segment index of the candle, the T_cp ramp and the T_test ramp (AZ_SEG_NONE: absent) */
    float    t_amb_c, t_cp_c, t_test_c, start_c, start_hot_c; /* start_hot_c: the hottest tuned zone's start reading (Q19 is judged against it) */
    float    rate0_c_per_hr, rate_c_per_hr, rate_scale; /* commanded ramp rate, the rate now set, the Q4 backoff scale (1 = none) */
    float    candle_rate_c_per_hr, max_ramp_c_per_hr;
    TickType_t start_tick;
    float    honest_total_s;               /* ATEST: the honest total shown at launch (display only; 0 = none, the in-run estimate is shown as is) */
    az_p_t   ph;
    /* per-tick accumulation into the 10 s sample */
    uint16_t acc_w;                        /* executor ticks accumulated */
    float    acc_t[AAZ_MAX_ZONES], acc_c[AAZ_MAX_ZONES];
    uint16_t acc_on[AAZ_MAX_ZONES];
    float    last_good_c[AAZ_MAX_ZONES];
    uint8_t  invalid_ticks[AAZ_MAX_ZONES];
    float    bx[AAZ_MAX_ZONES][AZ_DELIVERED_WIN_SAMPLES];
    uint8_t  bx_n, bx_pos;
    /* the last completed sample */
    float    s_t[AAZ_MAX_ZONES], s_c[AAZ_MAX_ZONES], s_d[AAZ_MAX_ZONES];
    float    s_on[AAZ_MAX_ZONES];          /* E6b: the raw delivered (relay on) fraction of the sample's ticks, what the trace's duty column records (s_d is a 60 s boxcar) */
    uint8_t  smp_inv;                      /* E6b: slot bits with an invalid-reading tick since the last trace push */
    uint8_t  rl_disc;                      /* tcdrop M4: relay cycles discarded because a reading was held during them (this run) */
    uint8_t  acc_held;                     /* tcdrop M4: slot bits whose current fit-sample window contains a held tick */
    uint8_t  s_held;                       /* tcdrop M4: slot bits whose latest completed fit sample contained a held tick (excluded from every fit store) */
    bool     rl_cyc_held;                  /* tcdrop M4: a held tick fell in the relay cycle in progress: it is discarded at its closing edge */
    uint32_t n_samples;
    /* ramp 1 store (2 min means) and the last-10-min window ring */
    float    ramp_t[AAZ_MAX_ZONES][AZ_RAMP_N], ramp_u[AAZ_MAX_ZONES][AZ_RAMP_N];
    uint16_t ramp_n, ramp_acc_n;
    float    ramp_acc_t[AAZ_MAX_ZONES], ramp_acc_u[AAZ_MAX_ZONES];
    float    win_t[AAZ_MAX_ZONES][AZ_WIN_N], win_u[AAZ_MAX_ZONES][AZ_WIN_N];
    uint8_t  win_h[AZ_WIN_N], cw_h[AZ_WIN_N], kw_h[AZ_WIN_N]; /* tcdrop H1: per slot, the zones whose sample in that slot is a held value (the slot is kept: the ring spacing stays 10 s) */
    uint8_t  tan_h[AZ_TAN_N];      /* the same for the cold-start tangent store */
    uint8_t  kp_held_zones, tan_held_zones; /* zones whose k' / tangent L was withheld because of held slots (-> result flag TC_DROPOUT) */
    float    tcn_rise[AAZ_MAX_ZONES]; /* TCNOISE: per slot, the executor's measured healthy rise (C/s), seeded into the relay phase's detector */
    uint8_t  tcn_mask;             /* TCNOISE: ZONE-index bits whose thermocouple reading jumped at the zone's own heater edges during the run (the executor's latch seen in the snapshots, or the relay phase's own): the per-zone result flag TC_DISTURBED */
    uint16_t win_n, win_pos;
    bool     win_frozen;
    /* checkpoint hold */
    float    hold_u[AAZ_MAX_ZONES][AZ_HOLD_N];
    uint16_t hold_n;
    /* checkpoint convergence, one zone's fits per tick: pending mask, running verdict, and each zone's all-n fit (reused by the checkpoint) */
    uint8_t  hc_pending, hc_have;
    bool     hc_ok;
    float    hc_u[AAZ_MAX_ZONES], hc_tau[AAZ_MAX_ZONES];
    /* rate rules */
    uint16_t backoff_n;
    float    backoff_acc;
    uint32_t refit_pending;                /* bit k: slot k is due a gb refit (one per tick, Q12) */
    bool     kcold_set[AAZ_MAX_ZONES];
    float    l_meas[AAZ_MAX_ZONES];        /* E3z: the bring-up's first-response time per slot (0 = not seen) */
    /* checkpoint outputs */
    bool     cp_done, cp_converged, cp_stop;
    uint32_t cp_s;           /* run seconds when the checkpoint was decided */
    double   u_cp[AAZ_MAX_ZONES], kp_use[AAZ_MAX_ZONES];
    aaz_loss_t loss[AAZ_MAX_ZONES];
    bool     has_curve[AAZ_MAX_ZONES];
    double   kramp;
    float    tau_climb_s;
    uint32_t flags;                        /* AUTOTUNE_AZ_FLAG_* */
    float    t_plan_c;                     /* atplan: the level the checkpoint aimed the test at (0 = none); w->t_test_c holds it from then on, the stated level is in s_at.az_t_stated_c */
    /* E3m (autotune_engine_allzones_guard.c): consecutive ramp samples, weak-judgment and pinned-judgment runs per zone, the reachable max */
    uint16_t gd_app, gd_inph, gd_proj[AAZ_MAX_ZONES], gd_weak[AAZ_MAX_ZONES], gd_pin[AAZ_MAX_ZONES], gd_fall[AAZ_MAX_ZONES];
    uint8_t  gd_ph, gd_pre, gd_inplace;  /* the phase the in-phase counter belongs to; bit k: zone k was already pinned at dwell entry; gd_inplace: 1 after an in-place lowering of the level in SETTLE (az_enter_settle), cleared on a phase change, makes the falling rule neighbour-relative */
    float    reach_c, gd_anc_c[AAZ_MAX_ZONES];
    uint32_t gd_anc_s[AAZ_MAX_ZONES];
    char msg[128]; /* the one text buffer of the run exit (abort and stop reasons): engine task only, off the task stack */
    uint32_t dwell_ticks;                  /* candle hold ticks seen (est_remaining) */
    bool     long_warmup;                  /* ATCANDLE1: the operator chose the fixed 60 min warm-up hold (no settle end) */
    bool     cd_ended;                     /* ATCANDLE1: the settle rule ended the warm-up hold early (once) */
    uint8_t  cd_inv;                       /* ATCANDLE1: slot bits with an invalid-reading tick in the sample being built (set by az_ws_feed, consumed by the settle rule) */
    uint16_t cd_run[AAZ_MAX_ZONES];        /* ATCANDLE1: per slot, consecutive hold samples valid, unheld and inside the band (an invalid reading restarts it) */
    bool     abort_op;                     /* the run ended on an operator Stop (az_finish false): E3p builds the Quick result from a valid dwell */
    bool     finishing, finish_ok;         /* the exit funnel has started (a refused stop is retried next tick) */
    bool     late_fault;                   /* the stop was refused (a fault source asserted) while the run was ending: the result is REFUSED even if the run was ok */
    uint8_t  finish_tries;
    /* PSRAM-resident bulk */
    aaz_gb_zone_t gb[AAZ_MAX_ZONES];
    double   dscr[2][AZ_RAMP_N];           /* fit scratch (double API, Q11) */
    /* E3l: climb, settle, dwell. cw_* is a rolling 10 min window of reading / delivered / commanded duty (ring, oldest at cw_pos once
     * full); kw_* its frozen copy at hold-now (k' at dwell entry); dwell_u the delivered duty from the start of the in-band stretch. */
    float    cw_t[AAZ_MAX_ZONES][AZ_WIN_N], cw_d[AAZ_MAX_ZONES][AZ_WIN_N], cw_c[AAZ_MAX_ZONES][AZ_WIN_N];
    uint16_t cw_n, cw_pos;
    float    kw_t[AAZ_MAX_ZONES][AZ_WIN_N], kw_d[AAZ_MAX_ZONES][AZ_WIN_N];
    bool     kw_ok;
    uint32_t climb_n;                      /* samples since the climb began (end_hold accepted) */
    uint32_t hrc_win_n;                    /* ATHEADROOM P4: judged samples of rule HR-C (every AZ_WIN_N-th one stores a (T, P) point) */
    uint16_t hrc_n;                        /* ATHEADROOM P4: consecutive judged samples at or over AAZ_HRC_DUTY with the reach test passed (reset by a failed judgement or a sample with no zone at the rail; kept over a held reading) */
    uint8_t  hrc_pn;                       /* ATHEADROOM P4: used entries of hrc_t / hrc_p */
    float    hrc_t[AZ_HRC_RING], hrc_p[AZ_HRC_RING]; /* ATHEADROOM P4: the hungriest zone's reading and hold power every 10 min (oldest dropped) */
    bool     fire_pending;                 /* the detector fired: hold_now(t_fire_c) is retried each tick until the executor takes it */
    float    t_fire_c;
    uint16_t settle_n, band_run;
    uint16_t low_run;                     /* AT-FIT (c): consecutive settle samples with a zone pinned low above the band */
    float    hold_tau_s;                   /* the longest checkpoint hold tau: the dwell stationarity window floor */
    float    dwell_u[AAZ_MAX_ZONES][AZ_DWELL_N];
    uint16_t dwell_n;
    uint8_t  dwell_pending;                /* bit k: slot k is due a dwell fit (one per tick) */
    bool     cap_fin;                      /* the 16 h cap fired in the dwell: the fits run one zone per tick, then the run ends flagged */
    uint8_t  hold_refused;                 /* consecutive hold_now refusals (30 abort the run) */
    bool     dz_ok[AAZ_MAX_ZONES], dz_soaked[AAZ_MAX_ZONES], dz_conv[AAZ_MAX_ZONES];
    double   dz_uinf[AAZ_MAX_ZONES];
    double   dz_wmean[AAZ_MAX_ZONES];      /* ATHEADROOM P2: the mean delivered duty of the zone's LAST stationarity window (0 = none), the hold duty of an unconverged zone */
    uint8_t  sc_pending;                   /* ATDWELL-A: bit k: zone k is due its last-window fit of the second chance (one per tick) */
    bool     sc_active;                    /* ATDWELL-A: a second chance is under way: the per-zone state below is the saved one (exact restore) */
    bool     sc_ok;                        /* ATDWELL-A: no zone has failed the second chance so far */
    uint16_t dw_need_at;                   /* ATDWELL-A: the dwell check bucket (n / check) the cached testing time was computed for; 0xFFFF = none (invalidated by every dwell fit) */
    uint32_t dw_need_s;                    /* ATDWELL-A: the cached testing time of the hold (display only) */
    uint16_t sc_n;                         /* ATDWELL-A: dwell samples at the start of the second chance (its window is fixed, the dwell store grows meanwhile) */
    bool     sc_s_ok[AAZ_MAX_ZONES], sc_s_soaked[AAZ_MAX_ZONES], sc_s_conv[AAZ_MAX_ZONES];
    double   sc_s_uinf[AAZ_MAX_ZONES], sc_s_wmean[AAZ_MAX_ZONES];
    uint8_t  dz_unconv;                    /* ATHEADROOM P2: bit k: zone k is stationary but its fitted hold duty did not converge: dz_uinf holds the midpoint of the window mean and the fit, the result carries UNCONVERGED */
    double   dw_k[AAZ_MAX_ZONES], dw_w[AAZ_MAX_ZONES], dw_kp[AAZ_MAX_ZONES];
    bool     dwell_valid;                  /* K_i, w_i, k' computed (az_ws_dwell_result) */
    uint8_t  aux_mask;                     /* last aux claim mask seen (aux option) */
    double   dwd[AZ_DWELL_N];              /* dwell fit scratch (11.5 kB, one zone at a time); the climb fallback unrolls its windows here too */
    aaz_dwell_t dz;
    az_trace_acc_t tr;                     /* E3n */
    /* E3o: checkpoint plan input (delivered u_cp, or the commanded hold when a load cap holds delivery back) and the hand-over / relay state */
    double   u_plan[AAZ_MAX_ZONES];
    float    kiln_max_c;                   /* lowest tuned max_temp_c (az_launch) */
    bool     t_test_defaulted;             /* T_test was the default (0 at the start): the kp x span bound then keeps its 0.85 x kiln max reference (origin/dev default) */
    uint8_t  rl_st, rl_claimed;            /* AZ_RL_*; bit k: slot k's zone, relay and heat claims are held */
    bool     rl_heat, rl_hi;               /* whole-board heat claim + K4 held; the high branch is driven */
    uint8_t  rl_inv[AAZ_MAX_ZONES];
    uint8_t  rl_held_mask;                 /* tcdrop LOW 5: slot bits whose reading this relay tick is a held value (guard input reading_held) */
    bool     rl_cap_lim;                   /* the load cap reduced d_max (the relay's levels are limited by it) */
    bool     rl_fast;                      /* the relay ended early: two measured cycles under the period multiple (3) of the heater window (QUICK, NO_RELAY_FIT) */
    bool     rl_k4, rl_fin, rl_fin_ok;     /* the AUTOTUNE K4 claim is held (taken before the stop); a helper asked az_relay_tick to end the run (az_finish once) */
    char     rl_scratch[8];
    tc_lag_comp_state_t rl_tcl[AAZ_MAX_ZONES]; /* A5: per-slot sheath-lag state, so the relay passes the lead to the guards the same way the executor does (the workspace is zeroed at launch) */
    tcn_t    rl_tcn[AAZ_MAX_ZONES]; /* TCNOISE: per slot, the reading-follows-own-heater detector fed in the relay phase (the executor's instance covers every earlier phase); advice only */
    float    rl_lead_c[AAZ_MAX_ZONES];     /* A5: that state's applied correction (T_est - T_meas), 0 when the zone has no tube */
    float    rl_raw_c[AAZ_MAX_ZONES];      /* the raw (uncalibrated) combined reading per slot: what the guards see */
    bool     rl_peer_ok[AAZ_MAX_ZONES];
    uint16_t rl_off_s[AAZ_MAX_ZONES]; /* E3r: seconds the zone's relay has been written OFF in a row (the relay's own command) */
    bool     rl_vf;       /* E3r: the verification window is running: every zone is commanded OFF, K4 and the claims kept, the over-band zone's slope is measured */
    uint8_t  rl_vf_k;     /* the slot that crossed its band (named in the message when it is the weld) */
    uint16_t rl_vf_s;     /* seconds into the window (== samples taken) */
    uint16_t rl_vf_len;   /* the window's length (s): the configured guard-3 settle (floor AZ_RL_SETTLE_S) plus AZ_RL_VF_WATCH_S */
    float    rl_vf_y0[AAZ_MAX_ZONES];  /* each zone's reading at the window's start (the sums below are of y - y0) */
    double   rl_vf_sy[AAZ_MAX_ZONES], rl_vf_sty[AAZ_MAX_ZONES]; /* per zone: sum(y - y0), sum(t (y - y0)) with t the second in the window */
    float    rl_off_c[AAZ_MAX_ZONES]; /* the zone's reading (mean of the last 10 before) when its current run of OFF writes began */
    float    rl_hist[AAZ_MAX_ZONES][10]; /* each zone's last 10 readings (the kiln-limit rise compares 10-sample means) */
    uint8_t  rl_hist_n, rl_hist_i;
    float    rl_g3_used; /* E3r: the guard-3 margin of the last relay judgment */
    float    rl_g3_base[AAZ_MAX_ZONES]; /* E3r: each zone's configured guard 3 margin (the relay raises it to its own band) */
    float    rl_zmin[AAZ_MAX_ZONES], rl_zmax[AAZ_MAX_ZONES], rl_obs[AAZ_MAX_ZONES]; /* the zone's swing over its last full heater window (the allowance when no k' is known) */
    uint32_t rl_wtick;
    float    rl_ext[AAZ_MAX_ZONES];         /* the most a zone can rise inside one heater window at its top level (k' x duty x window): the relay limit's allowance */
    float    rl_margin_c, rl_a; /* the T_test margin of the skip rule; half peak-to-peak of the last cycle */
    uint32_t rl_gen;                       /* zones config generation at the hand-over */
    TickType_t rl_stop_tick;
    uint32_t rl_s, rl_cap_sup;             /* relay seconds; load-cap safety-net suppressions (0 when the offsets work) */
    float    rl_d, rl_dmax, rl_h, rl_uhold, rl_hi_u[AAZ_MAX_ZONES], rl_lo_u[AAZ_MAX_ZONES], rl_w[AAZ_MAX_ZONES];
    float    rl_acc_t[AAZ_MAX_ZONES], rl_acc_on[AAZ_MAX_ZONES], rl_raw[AAZ_MAX_ZONES][AZ_RL_RAW_MAX];
    uint8_t  rl_raw_pos, rl_raw_n, rl_acc_n, rl_hi_n;
    uint8_t  rl_bn[AAZ_MAX_ZONES];         /* the delivered-duty boxcar of each zone in 10 s samples: max(6, ceil(heater window / 10 s)); 0 = 6 (not set) */
    uint32_t rl_et[6];                     /* relay seconds of the last rising edges of the COMMANDED level since the last d change (the relay start counts) */
    uint8_t  rl_en, rl_end_wait;           /* edge-time ring depth; samples still to store after the closing edge before the relay ends (the fit needs it in the store) */
    uint16_t rl_n, rl_cyc_ok;              /* stored samples; settled cycles since the last d change */
    uint8_t  rl_edges;                     /* rising edges seen since the last d change (the relay start is the first) */
    float    rl_pmin, rl_pmax;             /* extremes of the mean reading in the cycle now running */
    aaz_relay_levels_t rl_lv;
    /* E3p: the result under construction (az_result_build, exit funnel only), the relay fit and the matched common FOPDT, the cold-start readings for the tangent L */
    az_result_t rs[AAZ_MAX_ZONES];
    az_result_t rs_keep[AAZ_MAX_ZONES];     /* ATBOUND rule FB: the relay result kept while the hold-only set is tried (PSRAM, not the task stack) */
    aaz_relay_fit_t rs_rf;
    aaz_fopdt_t rs_fc;
    double   rs_ku, rs_tu;
    uint8_t  dw_two_pt;                    /* bit k: the two-point loss refit of slot k succeeded (the incremental K exists) */
    uint16_t tan_n;
    float    tan_t[AAZ_MAX_ZONES][AZ_TAN_N];
    ThermoChannelSnapshot rl_snap;
    thermal_guard_input_t rl_gin;
    uint16_t rl_ncap;                      /* AT-FIT: the stored-sample limit of this relay (AZ_RELAY_N .. AZ_RELAY_N_MAX, scaled with the predicted Tu at the start); 0 = AZ_RELAY_N */
    float    rs_r[AAZ_MAX_ZONES][AZ_RL_RESP_PTS];    /* atswrev2: the cycle's decimated 10-sample means per zone */
    uint16_t rs_t[AAZ_MAX_ZONES][AZ_RL_RESP_PTS];    /* atswrev2: their time in relay seconds since the cycle began */
    uint16_t rs_n[AAZ_MAX_ZONES];                    /* atswrev2: points kept */
    uint8_t  rs_tick[AAZ_MAX_ZONES];                 /* atswrev2: valid ticks since the last point */
    uint8_t  rs_miss[AAZ_MAX_ZONES];                 /* atswrev2: consecutive no-response cycles */
    uint16_t rl_ct_none_s[AAZ_MAX_ZONES];            /* RLDEAD: relay-on seconds since the zone's own current sensor last read current (a sensor that showed current this run only) */
    float    rl_ct_hi_a[AAZ_MAX_ZONES];              /* RLDEAD: the highest current the zone's own sensor read in this relay phase with the relay on */
    uint16_t rl_ct_age_s[AAZ_MAX_ZONES];             /* RLDEAD: relay-on seconds since that sensor last read AZ_RL_CT_KEEP of it (AZ_RL_CT_NEVER = never) */
    uint8_t  rs_over, rs_trip;                       /* atswrev2: bit k: the cycle overflowed (not judged); bit k: the zone's no-response count reached AZ_RL_RESP_N (the guard pass ends the run) */
    uint8_t  rs_cyc;                                 /* atswrev2: full cycles closed (saturating) */
    bool     rs_on;                                  /* atswrev2: a first flip to high was seen: the cycles are recorded from there */
    uint32_t rs_s;                                   /* atswrev2: relay second the cycle now recorded began */
    float    rl_lpred;                     /* AT-FIT: the dead time the up-front period prediction used (s) */
    float    rl_store[AZ_RELAY_N_MAX][AZ_RELAY_COLS]; /* 52 kB, PSRAM with the rest of the workspace (never in .dram0) */
    profile_t prof;
    profile_exec_at_cfg_t cfg;
    profile_exec_at_snapshot_t snap;
} az_ws_t;

/* Test hook: the fits and executor calls must run with s_at.lock NOT held (Q12). Production leaves it empty; a host test
 * defines it before including the engine files to assert the lock depth. */
#ifndef AZ_OUTSIDE_LOCK
#define AZ_OUTSIDE_LOCK(what) ((void)0)
#endif

/* autotune_engine_allzones_fit.c: pure functions on the workspace (no s_at, no locks, no executor). */
void  az_ws_init(az_ws_t *w, uint8_t nz, const uint8_t *zi, float t_amb_c, float start_c, float t_cp_c, float t_test_c,
                 float rate_c_per_hr, float candle_rate_c_per_hr, float max_ramp_c_per_hr);
/* Accumulates one engine tick of the snapshot. True when a 10 s sample completed (w->s_t / s_c / s_d, n_samples). */
bool  az_ws_feed(az_ws_t *w, const profile_exec_at_snapshot_t *sn);
/* Stores the completed sample: gb tick for every tuned zone, the k' window ring, the ramp-1 store (`record_ramp`: the
 * T_cp ramp, past 30 % of the way) and, in the hold, the delivered-duty series. */
void  az_ws_sample(az_ws_t *w, bool record_ramp);
void  az_ws_hold_add(az_ws_t *w);
/* Warm-up k' latch for the a3 bound (Q17): sets gb[k].kprime_cold once the zone is 100 C above ambient. */
void  az_ws_note_kprime(az_ws_t *w, const profile_exec_at_snapshot_t *sn);
bool  az_ws_refit_one(az_ws_t *w, uint8_t slot);
/* Q6 convergence, one zone's two fits per call (never more than one zone per tick): _begin arms every zone, _step fits the lowest pending one;
 * true from _step when the last zone is done, *conv_out then says every zone converged (u_inf 2 % over the last 10 min AND two tau_u held). */
void  az_ws_hold_conv_begin(az_ws_t *w);
bool  az_ws_hold_conv_step(az_ws_t *w, bool *conv_out);
/* Fits the checkpoint hold: u_cp, k', hold-duty curve, tau_climb, then aaz_checkpoint_plan (run_est_s against the cap). */
void  az_ws_checkpoint(az_ws_t *w, bool converged, double run_est_s);
/* The Q4 duty backoff, called once per sample while a ramp runs: true when the commanded rate changed (w->rate_c_per_hr). */
bool  az_ws_rate_update(az_ws_t *w, bool ramp2);
/* Remaining expected run time (Q9 phase table at the rates now set), for est_remaining_s. */
float az_ws_est_remaining_s(az_ws_t *w, float mean_reading_c, bool in_candle_hold, bool in_candle_ramp);
double az_arrival_cap(double t_test_c, double tm, double rate); /* the climb rate at mean temperature tm */
double az_ws_arrival_rate(const az_ws_t *w, double rate); /* the climb rate over the last 100 C below T_test */
float autotune_az_default_t_test_c(float kiln_max); /* the default T_test of a kiln maximum */
float az_ws_est_decision_s(const az_ws_t *w, float mean_c); /* the checkpoint stop decision (origin/dev rule) */
/* atplan: the highest level up to the stated w->t_test_c whose first-leg-scaled run estimate (w->cp_s elapsed at the checkpoint, the model's remaining legs scaled by the measured first leg)
 * fits the 16 h cap with AZ_PLAN_MARGIN_S to spare once the estimate is anchored to origin_total_s (the estimate that stopped the run), not below the kiln default test temperature and not within AZ_PLAN_ABOVE_CP_C of the checkpoint; always at least 1 C under the stated level;
 * 0 when no usable level fits (the run stops at the checkpoint as before). */
float az_ws_plan_level_c(const az_ws_t *w, double origin_total_s);
/* Builds the bring-up profile and the executor config into the workspace. False (and a reason) when a zone has no max. */
bool  az_ws_candle_settle(az_ws_t *w); /* ATCANDLE1: one hold sample; true when the settle rule says the warm-up hold may end */
bool  az_ws_build(az_ws_t *w, uint8_t tuned_mask, char *err, size_t err_cap);

/* E3l (autotune_engine_allzones_fit.c) */
/* The rolling 10 min window of the last completed sample (every sample, every phase). */
void  az_ws_win_push(az_ws_t *w);
/* One zone's climb judgement: the grey-box metric, or the (i) fallback on the unrolled window with k'_ramp from ramp 1. True = headroom gone
 * (a NaN metric fires, fail closed). *m_out is the metric. */
bool  az_ws_climb_gone(az_ws_t *w, uint8_t k, double *m_out);
/* ATHEADROOM P4 (rule HR-C with the reach test): one judgement per climb sample, two or more zones with a checkpoint only. True = fire: the
 * hungriest zone's hold power has been at or over AAZ_HRC_DUTY for 10 min and its extrapolation to the stated level is over AAZ_HRC_REACH_LIMIT;
 * *zone_out is that zone. Every other case returns false and changes nothing but the 10 min (T, P) points. */
bool  az_ws_climb_common(az_ws_t *w, uint8_t *zone_out);
/* Freezes the last 10 min (reading, delivered duty) for the k' at dwell entry. */
void  az_ws_freeze_kw(az_ws_t *w);
/* In-band stretch bookkeeping: true once every zone has been within AZ_BAND_C of t_c for AZ_BAND_SAMPLES; the dwell store is then seeded
 * with that stretch and dwell_n = AZ_BAND_SAMPLES. */
bool  az_ws_band_step(az_ws_t *w, float t_c);
/* test_stop: some zone's mean commanded duty over the last 10 min is at or over AZ_PIN_DUTY while it reads out of band. */
bool  az_ws_pinned_out_of_band(const az_ws_t *w, float t_c, uint8_t *zone_out);
/* AT-FIT (c): some zone's 10 min mean commanded duty is at or under AZ_LOW_PIN_DUTY while it reads above the band of t_c and is not falling by more than AZ_PIN_SLOPE_C_MIN. */
bool  az_ws_pinned_low_above_band(const az_ws_t *w, float t_c, uint8_t *zone_out); /* zone_out (may be NULL): the zone that is pinned */
void  az_ws_dwell_add(az_ws_t *w);
/* One zone's dwell fit (aaz_dwell_balance on that zone alone, stationarity with the checkpoint tau floor, u_inf convergence). */
void  az_ws_dwell_fit_one(az_ws_t *w, uint8_t slot);
void  az_ws_dwell_fit_range(az_ws_t *w, uint8_t slot, uint16_t from, uint16_t n);
/* ATDWELL-A second chance, one zone per tick: begin saves the per-zone state and queues the failing zones (false: not eligible); step fits one zone on the last window and returns 0 = more to do, 1 = accepted (every zone passes), -1 = refused (state restored exactly); abort restores. second_chance runs all of it in one call (host tests). */
bool  az_ws_sc_begin(az_ws_t *w);
int   az_ws_sc_step(az_ws_t *w);
void  az_ws_sc_abort(az_ws_t *w);
bool  az_ws_dwell_second_chance(az_ws_t *w);
/* True when the stop rule is met: every zone fitted, stationary and converged. */
bool  az_ws_dwell_soaked(const az_ws_t *w);
bool  az_ws_dwell_acceptable(const az_ws_t *w);
void  az_ws_dwell_take_unconverged(az_ws_t *w);
/* K_i, w_i, the T_test mismatch flag with the exact two-point loss refit, and k' at dwell entry. False (flag DWELL_NONE) when a fit is missing. */
bool  az_ws_dwell_result(az_ws_t *w);
/* The dwell window restarts when the aux claim mask changes (aux option): the stores are cleared and the dwell counts again from now. */
bool  az_ws_note_aux(az_ws_t *w, uint8_t mask);
/* E3n (autotune_engine_allzones_trace.c): one completed 10 s sample (w->s_t, w->s_d, w->ph, the executor segment) into the decimated trace.
 * Engine task, no lock held; takes s_at.lock for the write. _event ORs a marker bit into the sample being built; _flush stores a partial last sample. */
void az_trace_sample(az_ws_t *w, uint8_t segment_index);
void az_trace_event(az_ws_t *w, uint8_t ev);
void az_trace_flush(az_ws_t *w);
void az_trace_gap_tick(az_ws_t *w, uint8_t segment_index); /* E6b: one engine tick without a sample: every AZ_SAMPLE_TICKS a held sample keeps the time axis continuous */
/* E3m (autotune_engine_allzones_guard.c). az_guard_sample: once per completed sample, after az_ws_win_push. AZG_ABORT names *zone_out; AZG_REACH
 * ends the run flagged at w->reach_c (the zone cannot hold the checkpoint setpoint at full command). az_guard_budget_out: the 90 min dwell
 * minimum no longer fits before the 16 h cap while the climb or the settle still runs. */
typedef enum { AZG_NONE = 0, AZG_ABORT, AZG_REACH, AZG_REACH_PROJ, AZG_TEST_STOP } az_guard_t; /* REACH_PROJ: the ramp-1 projection stop (early, on projected time); TEST_STOP: the dwell pinned verdict after a lowering (AT-HEADROOM P4 B6), a flagged test stop */
az_guard_t az_guard_sample(az_ws_t *w, const profile_exec_at_snapshot_t *sn, uint32_t elapsed_s, uint8_t *zone_out);
bool az_guard_budget_out(const az_ws_t *w, uint32_t elapsed_s);
/* E3v: the budget hold. During the climb (or the single no-checkpoint ramp, or a settle that has not got into band, once), at cap - (30 min settle + 90 min dwell) a lowered T_test at lo_c (the lagging zone's
 * reading) is taken when it passes the T_test rules: finite, not above the nominal T_test or the kiln maximum, at least AUTOTUNE_AZ_T_TEST_MARGIN_C above the
 * coldest start reading, above the checkpoint temperature. False keeps today's REACH_STOP at cap - 90 min. */
bool az_guard_budget_hold(const az_ws_t *w, uint32_t elapsed_s, float lo_c);
#define AZ_BUDGET_LATE_S 600u /* E3v: no budget hold when under this plus the 90 min dwell is left */
#define AZ_BUDGET_SETTLE_S 1800u /* E3v: the settle allowance of the budget hold trigger */
/* autotune_engine_allzones_relay.c (E3o). az_relay_begin: after the dwell result, decide go / skip; true = the relay phase begins (ph RELAY, the
 * executor stop is retried by az_relay_tick), false = no relay (flag RELAY_SKIPPED when the hook is on): the caller finishes the run. az_relay_tick:
 * one 1 Hz tick of the hand-over and the drive, engine task, no lock held. az_relay_release: relays off, every claim released (idempotent; the exit funnel). */
bool az_relay_begin(az_ws_t *w);
/* E3s: true when a relay started at elapsed_s could not finish under the whole-run cap (pure, for the host tests; need_s from az_relay_need_s). */
bool az_relay_time_short(uint32_t elapsed_s, uint32_t need_s);
uint32_t az_relay_need_s(const az_ws_t *w);
/* ATDWELL-A: the same prediction during the dwell (provisional K per zone from the stop rule's latest fit); the flat AUTOTUNE_AZ_RELAY_EXPECTED_S when none is possible. Display only. */
uint32_t az_relay_need_dwell_s(az_ws_t *w);
uint16_t az_relay_ncap_for(uint32_t need_s); /* AT-FIT: the relay store limit for a predicted relay time */
/* AT-FIT (a): the start-time prediction of the relay time from the zones' STORED models (no dwell yet): mean tau of the tuned zones with a model, L = AZ_RL_PRED_L_S + half the longest heater window; AZ_RELAY_MIN_S .. AZ_RELAY_MAX_S, AUTOTUNE_AZ_RELAY_EXPECTED_S when no zone has a model. */
uint32_t az_relay_need_start_s(uint8_t tuned_mask);
void az_relay_tick(az_ws_t *w);
void az_relay_release(az_ws_t *w);
#ifndef ESP_PLATFORM /* E3r host-test seam only: not in the target build */
/* Open the welded-relay verification window now (every zone forced OFF; the sim forces it on healthy kilns to measure the slopes). The slope of the last
 * finished window (the largest over the zones, and the zone's slot) is left in these two for the tests. */
void az_relay_verify_begin(az_ws_t *w, uint8_t k);
extern float az_rl_vf_last_slope_c_min;
extern int az_rl_vf_last_slot;
extern float az_rl_tcn_max_ratio; /* TCNOISE host seam: the largest |edge step| / limit of any evaluated own edge in the relay phase since the harness cleared it (healthy margin: under 1) */
extern uint8_t az_rl_tcn_max_inside; /* TCNOISE: the largest count of qualifying own-edge reading jumps inside one window the relay phase's detector reached on any zone since the host harness cleared it (the false-alarm runs print it) */
#endif
/* E3p (same file): the per-zone result from the dwell and the relay store, into w->rs. Called once by the exit funnel before the workspace is freed.
 * az_res_refusal: the refusal mask for an exit (0 = none); az_res_gains_ok: the over-fire bounds on one zone's gains (bounds on kp x span, Ti and L). */
void az_result_build(az_ws_t *w, bool ok_result);
uint32_t az_res_refusal(uint32_t az_flags, bool ok_result, bool op_stop);
bool az_res_gains_ok(double kp, double ti_s, double l_s, double span_c);
/* The L the Ti >= L bound is held against: NaN (no bound) for a FULL result whose L is the cold-start tangent (flag TANGENT_L: the tube lag at ambient, not the dead time at the test temperature), else the result's L. */
double az_res_bound_l_s(const az_result_t *r);
double az_res_bound_span_c(const az_ws_t *w); /* the span of the kp x span bound (see the definition) */
/* The exit funnel and the abort helpers, shared with the relay file (autotune_engine_allzones.c). */
void az_finish(az_ws_t *w, bool ok_result, const char *reason);
void az_abort_zone(az_ws_t *w, const char *what, uint8_t zone);
void az_abort_blocked(az_ws_t *w, uint32_t src);
/* autotune_engine_allzones.c */
bool autotune_az_task_tick(void);
/* The one locked ownership helper behind is_active_on_zone (handed_over_only: the relay phase, E3o) and
 * reserve_zone_for_external_write (the whole run): caller holds s_at.lock. */
bool autotune_az_zone_claimed_locked(uint8_t zone_index, bool handed_over_only);

#endif /* AUTOTUNE_ENGINE_INTERNAL_H */
