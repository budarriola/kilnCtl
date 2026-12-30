// sim_firing_eval -- S3 of docs/AUTOTUNE_ALL_ZONES.md (sec 7.3).
//
// Closed-loop firing evaluator: an N-zone (1..3) loop around the S1 `sim_kiln`
// plant using the REAL pid.c, heater_output.c, zone_coupling_solve.c and
// profile_executor_feedforward.c (zone_feedforward() / zone_taper_climb_rate(),
// reached through the firmware's own zone_runtime_t / s_exec, not a mirror).
// S4 maps each autotune arm to one sfe_cfg_t and calls sfe_run().
//
// Everything is scored on the READINGS (quantised MAX31856 codes), never on
// the plant's load_c / element node.
//
// NOT re-entrant: the zones_config_* fakes the production FF code calls read a
// file-static pointer to the cfg of the run in progress.
//
// Linking (own executable, see build_host_tests.ps1 "sim_firing_eval"):
//   sim_firing_eval.c sim_plant.c sim_kiln_presets.c pid.c heater_output.c
//   zone_coupling_solve.c profile_executor_feedforward.c firing_score.c
#ifndef SIM_FIRING_EVAL_H
#define SIM_FIRING_EVAL_H

#include <stdbool.h>
#include <stdint.h>

#include "sim_plant.h"
#include "firing_score.h"
#include "../drivers/control/heater_output.h"
#include "../drivers/control/pid.h"
#include "../drivers/persist/zones_config_json.h" /* zone_cfg_t for the C3 fake-zone-record hook */

#ifdef __cplusplus
extern "C" {
#endif

#define SFE_MAX_ZONES SIM_KILN_MAX_ZONES
#define SFE_MAX_SEGS 8
/* Settling band for the settle metric: firing_score.h's FIRING_SCORE_SETTLE_BAND_C (2 C). */
#define SFE_SETTLE_BAND_C FIRING_SCORE_SETTLE_BAND_C
#define SFE_S8_LIMIT_C_PER_MIN 33.3f   /* SaftyFW S8 default max_rate_c_per_min */
/* Time constant of the smoothed reading used for the peak test and the smoothed over/under metrics: a 5 min
 * mean removes PWM-window and limit-cycle swing so peak and bound checks judge the controller's mean behaviour.
 * NOTE: large reading swings are a CONTROLLER effect, not plant ripple: a PID whose pid_range_c is narrower
 * than the error needed for the hold duty clears its integral outside the range (pid.c, CL-04) and limit-cycles
 * (bootstrap PI at the 25 C range: 42 C peak-to-peak at an 834 C hold). */
#define SFE_SMOOTH_TAU_S 300.0f

/* What the firmware would hold for one zone. */
typedef struct {
    pid_cfg_t pid;
    /* Feedforward model (zone_load_model() result). ff_enabled false = a zone that was never tuned. */
    bool  ff_enabled;
    float ff_k_dc, ff_tau_s, ff_dead_time_s;
    /* E3u: true = the production executor derives pid_range_c from the model (pid_range_model.h) as it does for a persisted zone; false = pid.pid_range_c is fixed (the default, and every reference). */
    bool  derive_range;
    /* zones_config coupling row: measured degC at this zone per unit duty of zone j (0 = unmeasured). */
    float coupling_row[SFE_MAX_ZONES];
    /* coupling_diag_k_dc: the coupling run's own diagonal; false = never persisted (the provenance gate
     * then refuses a matrix that has measured off-diagonals). */
    bool  diag_measured;
    float diag_k_dc;
} sfe_zone_t;

/* One profile segment: ramp from the previous target (ambient for the first) to target_c at rate_c_per_hr,
 * then hold_s seconds at target_c (hold_s 0 = no hold phase). */
typedef struct {
    float rate_c_per_hr;
    float target_c;
    float hold_s;
} sfe_seg_t;

/* Checkpoint gain switch hook (plan sec 2.1: the gains switch AFTER the checkpoint hold fit). Trigger:
 *   SFE_CP_ON_REACH    the MEAN reading of the zones first reaches t_cp_c (no hold needed);
 *   SFE_CP_END_OF_HOLD the end of the hold phase of profile segment `hold_seg` (the checkpoint hold). The
 *                      run never fires if that hold is the last phase.
 * Then (1) if have_after, zones[] is replaced by `after`; (2) cb (if any) may edit zones[] in place (gains, FF
 * model, coupling), seeing the whole run trace so far (info->trace) with the checkpoint hold marked. Each zone
 * then continues with the new pid cfg / FF model, re-seeded bumpless through the firmware's own
 * seed_bumpless_with_ff() at the zone's last duty. Fires at most once. The evaluator knows nothing about HOW
 * the new set was obtained. */
typedef enum { SFE_CP_ON_REACH = 0, SFE_CP_END_OF_HOLD = 1 } sfe_cp_trigger_t;

/* Read-only view of the run so far (valid only inside the callback). Index k is the tick ending at t_s[k]. */
typedef struct {
    long         n;
    const float *t_s;
    const float *setpoint_c;
    const float *reading_c[SFE_MAX_ZONES];
    const float *duty[SFE_MAX_ZONES];
    long         hold_begin;   /* first index inside the checkpoint hold; -1 for SFE_CP_ON_REACH */
} sfe_trace_view_t;

typedef struct {
    float t_s;
    float setpoint_c;
    int   zone_count;
    float reading_c[SFE_MAX_ZONES];
    sfe_trace_view_t trace;
} sfe_cp_info_t;
typedef void (*sfe_cp_cb)(void *ctx, const sfe_cp_info_t *info, sfe_zone_t zones[SFE_MAX_ZONES]);
typedef struct {
    bool       enabled;
    sfe_cp_trigger_t trigger;
    int        hold_seg;        /* SFE_CP_END_OF_HOLD: index into cfg.seg[] */
    float      t_cp_c;          /* SFE_CP_ON_REACH only */
    bool       have_after;
    sfe_zone_t after[SFE_MAX_ZONES];
    sfe_cp_cb  cb;
    void      *ctx;
} sfe_checkpoint_t;

/* Online gain adaptation for the bootstrap PI (plan sec 11, decision B). ONE algorithm: the same code and constants
 * run on every kiln; nothing branches on kiln size or tau. Flags select which parts are active so the candidates can be
 * scored with and without each part. The evaluator only models the algorithm; the firmware does not have it yet.
 *  TANGENT   k' (C/s per unit relay duty) from the cold-start warm-up: the origin ratio of the 5 min reading rate to
 *            the 5 min mean relay duty is RE-ESTIMATED every 5 min while the reading is within 100 C of ambient
 *            (Kp follows each estimate, bumpless re-seed, some steps upward), then frozen. Kp =
 *            clamp(1/(k' horizon_s), kp_min, kp_max); kp_max defaults to the start value, so no step goes above
 *            the start gain, and one upward step is at most up_step_max (1.5x) per update.
 *  RUNNING   the warm-up value above, then continuously re-estimated (least squares of the 5 min reading rate against
 *            the 5 min mean relay duty, with intercept, over the last 40 samples; accepted only with enough duty
 *            excitation and never from saturated or ramp-locked blocks), driving the same Kp mapping. Gains move
 *            both ways, from early in the bring-up.
 *  LAGBOOST  raises Kp by lag_step when the block-mean error stays below -lag_c for lag_min_s with an unsaturated duty
 *            (a zone at full duty that still lags is power-limited, counted separately, never boosted).
 *  UNWIND    at a ramp to hold transition subtracts the climb duty r/k' from the integral.
 *  OSC       cuts Kp (x osc_kp_cut) and lengthens Ti (x osc_ti_grow) when the detrended 30 min error of the 60 s block
 *            means swings more than osc_pp_c peak to peak with >= 3 zero crossings; floored at kp_min.
 *  RATE      duty clamp that backs off while the 5 s reading rate exceeds rate_margin x rate_limit_c_per_min.
 * Gains are re-seeded bumpless (seed_bumpless_with_ff) at every change. */
#define SFE_AD_TANGENT   0x01u
#define SFE_AD_RUNNING   0x02u
#define SFE_AD_LAGBOOST  0x04u
#define SFE_AD_UNWIND    0x08u
#define SFE_AD_OSC       0x10u
#define SFE_AD_RATE      0x20u
#define SFE_AD_EST_IN_LOCK 0x40u  /* estimate k' (and boost) also from ramp-locked blocks: the plant is physical while the schedule is frozen */
#define SFE_AD_TI_SCALE  0x100u  /* Ti = ti_s x min(1, ti_ref_k / k') with a ti_floor_s floor: Ki stays near its start value when Kp is cut */
#define SFE_AD_COLD_CAP  0x200u  /* duty capped at cold_cap until the first k' estimate exists (relay minimum is 1/6) */
#define SFE_AD_RAMP_FF   0x400u  /* feedforward u_ff += ff_frac x r/k' on ramps once k' is known (no neighbour model needed) */
#define SFE_AD_KICK      0x80u  /* cold start: fixed duty kick_duty until the reading has risen kick_rise_c, then k' = rise per relay-on second; hand over to the PI bumpless at the duty the ramp needs (r/k') */
typedef struct {
    unsigned flags;
    float kp_start;        /* 0 = keep each zone's own pid.kp as the start value */
    float kp_min, kp_max;  /* bounds on every adapted Kp (kp_max 0 = the start value) */
    float horizon_s;       /* Kp = 1/(k' horizon_s) */
    float ti_s;            /* Ki = Kp / Ti */
    float up_step_max;     /* a single Kp change never raises Kp by more than this factor (default 1.5) */
    float lag_c, lag_min_s, lag_step;
    float osc_pp_c, osc_kp_cut, osc_ti_grow;
    float rate_limit_c_per_min, rate_margin;
    float kick_duty, kick_rise_c;  /* SFE_AD_KICK: 0.2 (above the 1/6 relay minimum on 10 s in 60 s) and 6 C */
    float unwind_frac;             /* SFE_AD_UNWIND removes unwind_frac x r/k' from the integral (default 1) */
    float ti_ref_k, ti_floor_s;    /* SFE_AD_TI_SCALE: 0.15 C/s, 600 s */
    float cold_cap;                /* SFE_AD_COLD_CAP: 0.17 */
    float ff_frac;                 /* SFE_AD_RAMP_FF: 0.5 */
    bool  force_legacy;            /* test hook: never take the autotune_boot_pi.c path (parity test) */
} sfe_adapt_t;
/* The constants shared by every candidate (a candidate overrides flags and the bounds only). */
void sfe_adapt_defaults(sfe_adapt_t *a);

/* Optional per-tick trace (after the plant step): setpoint and reading are what the controller saw/was told,
 * duty is the PID output, relay is the relay state applied to the plant. S4/S2a use it to fit a model. */
typedef void (*sfe_trace_cb)(void *ctx, float t_s, const float setpoint_c[SFE_MAX_ZONES],
                             const float reading_c[SFE_MAX_ZONES], const float duty[SFE_MAX_ZONES],
                             const bool relay[SFE_MAX_ZONES]);

/* Optional per-zone reading hook (docs/sim/TUBE_LAG_STUDY.md): called every tick on the quantised plant reading; its
 * return value is what the controller sees (the executor's actual_c: e.g. the sheath-lag compensation tc_lag_comp.c, or
 * a TC fault that rewrites the reading). NULL = the reading unchanged (the default, bit-identical). */
typedef float (*sfe_reading_hook_t)(void *ctx, int zone, float reading_c, float dt_s);

/* tcdrop: the answer of a zone gate (see sfe_cfg_t::zone_gate). */
typedef struct {
    bool  override;      /* use `duty` for this zone this tick instead of feedforward + PID */
    float duty;
    bool  hold_lock;     /* the zone holds the ramp lock this tick (production: !sensor_ok, unless the zone is in ride-through) */
    bool  reseed;        /* bumpless PID re-seed at reseed_duty before this tick's PID (ridethru_recovery_tick) */
    float reseed_duty;
    bool  rt;            /* the zone is in ride-through this tick (s_exec.zones[].rt_active: the real arrival gate and ramp assist skip it, the ramp lock ignores it) */
    bool  rederive;      /* only re-base the PID derivative (pid_reseed_derivative: the zone's reading came back after an outage too short to ride through) */
} sfe_gate_t;

typedef struct {
    sim_kiln_cfg_t plant;        /* zone_count 1..3 */
    sfe_zone_t     zone[SFE_MAX_ZONES];
    heater_output_cfg_t heater;  /* window_ms 0 -> {60000, 10000, 2000} */
    float          relay_lag_s;  /* G3 actuation lag; the sweep uses 0.5 */
    float          dt_s;         /* controller tick; 0 -> 1 s */
    sfe_seg_t      seg[SFE_MAX_SEGS];
    int            n_seg;
    /* Fidelity switches. sfe_cfg_default() sets the FIRMWARE behaviour (all true). */
    bool           use_taper;               /* terminal ease-off on the FF rate (zone_taper_climb_rate) */
    bool           use_phase3b;             /* cross-zone coupling correction + neighbour low-pass in zone_feedforward */
    bool           seed_on_membership;      /* pid_seed_bumpless when the FF neighbour set changes */
    /* Ramp lock band (profile executor: schedule frozen while any zone reads this far below the setpoint on a
     * ramp), with the firmware's feedforward rate zeroed on locked ticks. sfe_cfg_default() sets
     * PROFILE_EXECUTOR_RAMP_LOCK_BAND_C (25 C); sfe_cfg_sweep_compat() sets 0. The run is cut off at 3x the
     * schedule length (timed_out). NOT modelled: auto-stretch (ramp_assist, on by default in the firmware: a
     * sustained lag slows the schedule rate instead of only freezing it) and the arrival-gated hold, so
     * lock-time and total-time numbers are the freeze-only upper bound (ramp locks only unless dwell_lock is set).
     * `ramp_assist` (below) switches that on. */
    float          ramp_lock_band_c;
    float          start_c;      /* tube study: every plant node starts at this temperature (0 = ambient) */
    float          pause_t0_s, pause_t1_s; /* tube study: every relay forced off in [t0, t1) of wall time */
    /* tc_cfg_tau_s: the zone's configured tc_sheath_tau_s (0 = no compensation, the default, bit-identical to before). The controller (PID, FF, ramp
     * lock, guards, s_exec actual_c) runs on tc_lag_comp_step()'s lead-compensated reading, exactly like profile_executor.c; every metric and, unless
     * tc_ident_legacy, every identification input (the trace, the bootstrap's k'/l_meas, the fake executor's reading_c) stays the MEASURED reading
     * (profile_executor's actual_cal_c). tc_ident_legacy = true reproduces the pre-A1 wiring (identification fed the compensated reading) for the
     * before/after sim tables. Env overrides (diagnosis): KILN_SFE_TC_TAU, KILN_SFE_TC_LEGACY=1. */
    float          tc_cfg_tau_s;
    bool           tc_ident_legacy;
    /* ramp_assist: the firmware's DEFAULT behaviour (ramp_assist_cfg_enabled() true), driven through the REAL
     * profile_executor_ramp_assist.c functions on s_exec: sustained-lag detection (ramp_assist_zone_lag_tick_ex), auto-stretch
     * (ramp_assist_stretch_rate_c_per_s: while a zone lags the lock band the schedule advances at the slowest lagging zone's own achieved
     * rate instead of freezing), stretch accounting, and the arrival-gated hold (arrival_gate_tick: the hold timer waits until every zone
     * has arrived or stalled; budget stretch_max_pct of the planned time). The ramp lock also freezes a DWELL while a zone reads more than
     * the band below the target (as profile_executor.c does). The guard inputs the executor derives from this state are published through
     * sfe_tick_info(). false (sfe_cfg_default: the S3 pins are freeze-only) = the old behaviour, bit-identical. Not modelled: dwell credit. */
    bool           ramp_assist;
    /* witness (cone) peak segment, hold-stretch B2: with witness_seg_on the segment witness_seg is the executor's witness segment (s_exec.witness_seg), so the
     * hold timer goes through the production hold_clock_wait_tick() (median zone starts it, latched). Off (default): witness_seg stays NONE, every segment as before. */
    bool           witness_seg_on;
    uint8_t        witness_seg;
    /* dwell1s_on: the segment dwell1s_seg, when its hold_s is 0, still gets a 1 s dwell phase (production enters the dwell of a 0-minute hold, where the arrival gate and the hold clock run;
     * without a phase the sim ends such a segment at the ramp and never exercises the gate). Default off: every existing hold-0 result is bit-identical. Needs ramp_assist. */
    bool           dwell1s_on;
    bool           stagger_windows; /* c6slow: seed each PID zone's relay window by rank / n as profile_executor_run.c:1413 does (a firing study; the autotune sims keep their own phases) */
    uint8_t        dwell1s_seg;
    /* weak_release_on (needs ramp_assist): the executor's WP-WZ weak-zone release (weak_release_exec_tick, real code) runs on every tick's lock result. Default off (all existing results bit-identical); env KILN_SFE_WZR=1 forces it on. */
    bool           weak_release_on;
    float          zone_trim_c[SFE_MAX_ZONES]; /* study: a witness trim applied to a zone from the start (the zone's setpoint is the shared one + this; s_exec trim_applied_c carries it to the rule and the guards). 0 = none */
    /* wzr_finish_mode (needs weak_release_on; study only): 0 = the production rule (weak_release_lead_tick -> wzr_finish_req ends the schedule), 1 = the heating end is ignored, 2 = the phase 1 zero-excess variant: the schedule ends when the lead excess E (the production inputs, sfe_probe_wzr_es) is >= 0 while a zone is held back, checked every 60 s. */
    uint8_t        wzr_finish_mode;
    bool           peak_heat_end_off;  /* peakfix part H off (study / pin comparison: the time end only); default false = the executor's rule */
    /* The firmware's dwell lock is UNCONDITIONAL (profile_executor.c: the dwell timer only runs while lock_ok || stretched, independent of
     * ramp_assist_cfg_enabled()). With ramp_assist off this switches the same dwell freeze on (freeze-only + dwell lock). Ignored (always on) when
     * ramp_assist is on. false in sfe_cfg_default so the S3 pins stay bit-identical; the S4 harness sets it. */
    bool           dwell_lock;
    /* cool_hold_wait (needs ramp_assist): the production CL-03 wait on a descending dwell: the schedule holds while a zone entered the dwell above target + band, ended by the
     * no-progress bound (ramp_assist_dwell_too_hot_tick). Default off: every existing result is bit-identical. */
    bool           cool_hold_wait;
    uint16_t       stretch_max_pct;   /* 0 -> RAMP_ASSIST_STRETCH_MAX_PCT_DEFAULT (100) */
    /* Bootstrap option (b): when a zone's |error| re-enters pid_range_c, re-seed its PID bumpless at its last
     * duty via seed_bumpless_with_ff() (pid.c leaves that to the caller). */
    bool           reseed_on_range_reentry;
    /* firing_score.c sizes its dwell-entry window from L + 2 tau. Fixed here (not taken from the zone's FF model)
     * so every arm of an A/B is scored through the same window. */
    float          score_dead_time_s, score_tau_s;
    sfe_checkpoint_t cp;
    sfe_adapt_t    adapt;       /* flags 0 = no adaptation (fixed gains) */
    sfe_trace_cb   trace;
    bool           trace_after_pid; /* g4below: deliver each tick's trace after the NEXT tick's PID, so the duty paired with reading k is the one computed from reading k (the executor's order); default false = the identification pairing (duty computed from reading k-1). KILN_SFE_OLD_ORDER=1 forces false. */
    void          *trace_ctx;
    sfe_reading_hook_t reading_hook; /* NULL = none (see the typedef) */
    void          *reading_hook_ctx;
    /* tcdrop: called once per tick with every zone's reading after the per-zone reading_hook, before any metric or controller sees them (so a cross-zone rule can see all zones together); may rewrite q[] (NaN = invalid). NULL = none. */
    void         (*readings_post)(void *ctx, float *q, int nz, float dt_s);
    void          *readings_post_ctx;
    /* tcdrop (thermocouple drop study): a reading hook may return NaN = "this zone's reading is INVALID this tick" (an open circuit, a fault bit,
     * an age-expired sample). The metrics and the lag filter hold/reset exactly as profile_executor.c does (tc_lag_comp_step valid=false); the
     * controller consults zone_gate at the top of every zone's stage 2 with the invalid flag of the reading it would control on, and the gate
     * may replace the zone's duty (override: no feedforward, no PID this tick), hold the ramp lock (hold_lock), or request a bumpless re-seed
     * (reseed at reseed_duty, as ridethru_recovery_tick). NULL = none (bit-identical). */
    void (*zone_gate)(void *ctx, int zone, bool invalid, const float duty_out[SFE_MAX_ZONES], sfe_gate_t *gate);
    void          *zone_gate_ctx;
} sfe_cfg_t;

typedef struct {
    int    zone_count;
    long   ticks;
    float  total_s;              /* wall time run */
    float  cool_wait_s;          /* cool_hold_wait: seconds the dwell waited for a too-hot kiln */
    float  ramp_lock_s;          /* wall time the schedule was frozen by the ramp lock */
    bool   timed_out;            /* did not finish the schedule within 3x its length */
    float  ambient_c;
    float  peak_target_c;        /* highest segment target */
    /* Reaching the peak: every zone's SMOOTHED reading (tau SFE_SMOOTH_TAU_S) within SFE_SETTLE_BAND_C of the peak
     * target at some tick. */
    bool   reached_peak;
    float  time_to_peak_s;       /* first tick at which all zones are within the band; -1 if never */
    float  max_reading_c[SFE_MAX_ZONES];
    float  max_over_setpoint_c;  /* worst (reading - setpoint) over the whole run, any zone */
    float  max_under_setpoint_c; /* worst (setpoint - reading), ramps included */
    float  max_over_smoothed_c;  /* same on the smoothed (tau 300 s) reading error */
    float  max_under_smoothed_c;
    float  final_smoothed_err_c[SFE_MAX_ZONES]; /* smoothed (reading - setpoint) at the end of the run */
    /* Ramps (all ramp phases). */
    float  ramp_max_err_c[SFE_MAX_ZONES];   /* max |reading - setpoint| (the sweep's ramp_max_err) */
    float  ramp_rms_c[SFE_MAX_ZONES];       /* RMS of (reading - setpoint) */
    float  ramp_spread_max_c;               /* max over ramp ticks of (max - min reading across zones) */
    /* Holds. */
    float  entry_overshoot_c[SFE_MAX_ZONES];       /* max over holds of the worst (reading - target) in the first min(hold, 1200 s) */
    float  final_entry_overshoot_c[SFE_MAX_ZONES]; /* same, last hold only (dwell-entry overshoot at the peak) */
    float  hold_spread_max_c;               /* max zone spread over the second half of any hold */
    float  settle_s;                        /* last hold: time until every zone stays within +-2 C; -1 never */
    float  dwell_offset_c[SFE_MAX_ZONES];   /* final setpoint - final reading (the sweep's dwell_offset) */
    float  low_t_overshoot_c[SFE_MAX_ZONES];/* max (reading - setpoint) while setpoint < 150 C (the sweep's) */
    /* Actuation. */
    uint32_t relay_cycles;                  /* relay (commanded) off->on edges summed over zones */
    uint32_t relay_cycles_zone[SFE_MAX_ZONES];
    double energy_kwh;                      /* sum of delivered relay-on time x installed element power */
    float  max_rate_c_per_min;              /* max tick-to-tick reading rate */
    /* Feedforward path diagnostics (from the production zone_feedforward()). */
    long   infeasible_ticks;                /* ticks with any zone's hold or climb solve clamped */
    long   first_infeasible_tick;           /* -1 if none */
    bool   ff_used_matrix[SFE_MAX_ZONES];   /* last tick: the coupled matrix solve was used */
    uint8_t ff_hold_reason[SFE_MAX_ZONES];  /* last tick: coupling_solve_reason_t */
    long   matrix_ticks[SFE_MAX_ZONES];     /* ticks on which the hold solve used the matrix */
    float  last_ff_hold[SFE_MAX_ZONES];
    float  last_ff_climb[SFE_MAX_ZONES];
    /* firing_score.c sub-scores per (zone, segment class), scored on readings. */
    firing_score_set_t score;
    /* Checkpoint hook. */
    bool   cp_triggered;
    float  cp_time_s;
    float  cp_reading_c[SFE_MAX_ZONES];
    bool   plant_substep_capped;
    /* Proof the firmware paths ran: ticks on which the taper reduced the FF rate, ticks with a non-zero Phase-3b
     * coupling correction, bumpless re-seeds on a neighbour-set change / on pid-range re-entry. */
    long   taper_ticks, phase3b_ticks, membership_reseeds, range_reseeds;
    /* Adaptation (sfe_adapt_t): final per-zone k' estimate (0 = never estimated), final Kp, time of the first Kp
     * increase (-1 none); counts of Kp changes, oscillation cuts, lag boosts, ticks the rate clamp was below 1, and
     * zone-ticks a zone lagged more than 10 C at saturated duty (power-limited, not gain-limited). */
    float  adapt_l_meas_s[SFE_MAX_ZONES]; /* E3z: bring-up first-response time per zone (0 = not seen) */
    float  adapt_k_est[SFE_MAX_ZONES], adapt_kp_final[SFE_MAX_ZONES], adapt_kp_first_up_s[SFE_MAX_ZONES];
    long   adapt_kp_changes, adapt_osc_cuts, adapt_lag_boosts, adapt_rate_clamp_ticks, adapt_power_limited_ticks;
    float  adapt_ti_final[SFE_MAX_ZONES];
    float  adapt_max_reseed_jump;          /* max over Kp changes of |duty(first tick after) - duty(last tick before)| */
    float  adapt_max_kp_up_ratio;          /* max over Kp changes of new Kp / old Kp (1 = never raised) */
    float  adapt_cold_max_duty;            /* highest duty commanded while no k' estimate existed (COLD_CAP) */
    /* S8-faithful rate (SaftyFW safety_guards.c: 60 s average over a whole window, RISING only, two consecutive windows above
     * the limit trip; windows slide per zone from the start of the run) and the lag-time split. */
    float  s8_window_max_c_per_min;
    int    s8_trips;                       /* zones x events with 2 consecutive 60 s windows above SFE_S8_LIMIT_C_PER_MIN */
    float  gain_lag_min, power_lag_min;    /* worst zone: minutes with reading > 10 C below the setpoint, duty < 0.98 (gain-limited) / >= 0.98 (power-limited) */
    long   locked_ff_climb_ticks;  /* zone-ticks with a ramp-locked schedule AND a non-zero FF climb term (must be 0) */
    /* ramp_assist runs: wall seconds with the lock held during a ramp (ramp_lock_s counts the same), during a dwell, with an auto-stretch
     * advancing the schedule, and with the arrival gate holding the dwell timer; schedule seconds advanced by stretch. */
    float  dwell_lock_s, stretch_s, arrival_wait_s;
    float  stretch_adv_c;      /* total setpoint advance (C) made on stretch ticks (the stretch must move the target, not freeze it) */
    float  stretch_max_gap_c;  /* largest (setpoint - slowest lagging reading) seen on a stretch tick */
} sfe_result_t;

/* ramp_assist runs only: what profile_executor.c would feed the guards this tick. Valid inside the trace callback (the state at the END of
 * the tick that produced the reading the callback receives). */
typedef struct {
    bool  valid;                         /* false when cfg.ramp_assist is off */
    bool  ramp_lock_held;                /* any driving zone more than the lock band below the target */
    bool  stretched;                     /* an auto-stretch is advancing the target */
    bool  arrival_waiting;               /* the arrival gate holds the dwell timer */
    bool  dwelling;
    float stretch_rate_c_per_s;          /* meaningful while stretched */
    float lock_band_c;
    float drift_below_c[SFE_MAX_ZONES];  /* guard 4: the wider band BELOW the setpoint of a RELEASED weak zone (exec_guard_wire, production), 0 otherwise */
    bool  g1_defer[SFE_MAX_ZONES];       /* arrival_g1_defer_tick() */
    bool  finish_short[SFE_MAX_ZONES];   /* z->finish_short && z->finish_short_seg == segment_index */
    bool  g4_no_relief[SFE_MAX_ZONES];   /* profile_executor.c guard input g4_no_relief: dwelling, this zone holds the ramp lock, the arrival gate is not waiting */
    bool  pid_frozen[SFE_MAX_ZONES];     /* E3z-F3: the PID's held-schedule integral freeze is latched (pid_state_t.freeze_latched) */
    /* A1 (always filled, even without ramp_assist): this tick's MEASURED reading per zone (the thermocouple, what the guards read and every metric
     * should score) and the sheath lead (controller reading minus measured, 0 at tau 0). The trace callback's reading_c is the identification series:
     * the measured one, or the compensated one in tc_ident_legacy mode. */
    bool  meas_valid;
    float meas_c[SFE_MAX_ZONES];     /* NaN for a zone whose reading is invalid this tick (tcdrop) */
    float lead_c[SFE_MAX_ZONES];
    bool  meas_invalid[SFE_MAX_ZONES];
} sfe_tick_info_t;
const sfe_tick_info_t *sfe_tick_info(void);

/* Diagnostic snapshot of the executor state the sfe loop drives (weak-top study, docs/sim/WEAKTOP_STUDY.md): read-only, valid after sfe_step(). */
typedef struct {
    uint8_t lag_mask, wzr_mask, seg;
    uint8_t hold_clock_state;
    bool lock_held, gate_waited, hold_clock_started, dwell_arrived_hot, too_hot;
    float arrival_wait_s, stretch_total_s, wzr_held_s, lag_held_s[SFE_MAX_ZONES];
    unsigned wzr_reason, wzr_n_rel;
    bool wzr_cones_valid;
    int wzr_firing_cone, wzr_guard_cone;
    float wzr_glim;
    bool wzr_fin;        /* the production heating end fired (the schedule was ended) */
    float wzr_fin_t_s;   /* tick time of it, -1 none */
    float wzr_coast_fc[SFE_MAX_ZONES]; /* the end rule's forecast coast per zone at that end, local cone (NaN: none) */
    float wzr_f_plan, wzr_ln_per_cone; /* the plan heat work and ln F per cone of the cached cone set (NaN / 0 when unavailable) */
    float pid_duty[SFE_MAX_ZONES]; /* round 7: the PID's own duty beside a probe's forced rail */
    float pid_p[SFE_MAX_ZONES], pid_i[SFE_MAX_ZONES], pid_ff[SFE_MAX_ZONES], pid_integral[SFE_MAX_ZONES], pid_ki[SFE_MAX_ZONES], ff_hold[SFE_MAX_ZONES]; /* g1quick: the zone PID's last terms (contribution to u before the clamp), raw integral and ki */
} sfe_probe_t;
void sfe_probe_wzr(sfe_probe_t *p);
extern int g_sfe_wzr_engagements;
extern bool g_sfe_probe[SFE_MAX_ZONES]; /* G1QUICK-M4: set by a guard mirror when the guard asks for a below-rail probe of the zone */
extern int g_sfe_fin_n;
extern float g_sfe_io_dwell_min; /* endrule2: a blocking RELAY_IO dwell (minutes) after segment g_sfe_io_after_seg in the executor's profile; after a heating end the run holds the lowered target that long before the cool (0: none) */
extern int g_sfe_io_after_seg;
extern double g_sfe_fin_target_c, g_sfe_fin_minrd_c, g_sfe_fin_sp_c;
void sfe_probe_wzr_es(float *e_est, float *s_est, float *f_guard, float *f_firing_weak);
void sfe_probe(sfe_probe_t *p);
float sfe_probe_ff_hold(int zone);  /* one field of sfe_probe(), for per-tick use: the full snapshot recomputes the hold gate and made sim_at_e3q about 45 percent slower */
float sfe_probe_pid_duty(int zone); /* as sfe_probe_ff_hold() */
bool sfe_probe_held_by_peer(int zone); /* another zone holds the shared setpoint (the ramp lock) */
bool sfe_g1q_off(void);             /* KILN_G1Q_OFF set (read once per process) */

/* Firmware defaults: 3x{no model, bootstrap-free zero gains}, firmware fidelity switches on, 60 s window,
 * 0.5 s relay lag, 1 s tick. The caller sets plant, zone[] and the profile. */
void sfe_cfg_default(sfe_cfg_t *cfg);
/* The estimated first-heat rate (C/min) the evaluator hands the bootstrap PI of every later run (0 = unknown: no limit). Sim only. */
void sfe_set_first_heat_rate_cpm(float rate_cpm);

/* Plan sec 7.3 profile: 150 C/h to 600 C, 30 min hold, 300 C/h to peak_c, 15 min hold. */
void sfe_profile_standard(sfe_cfg_t *cfg, float peak_c);

/* Bootstrap PI (plan sec 2.1): Kp = 1/(0.1 (max_temp_c - 20)) per C, Ti = 1 h (Ki = Kp/3600), Kd = 0; the
 * firmware's own d filter (30 s), b = 1; pid_range_c per variant. No feedforward model. */
typedef enum {
    SFE_BOOT_PLAN = 0,      /* plan as first written: pid_range_c 25 C (limit-cycles, see above) */
    SFE_BOOT_WIDE_RANGE,    /* (a) pid_range_c = 10 x span: the integral is never cleared */
    SFE_BOOT_RESEED,        /* (b) range 25 C + cfg.reseed_on_range_reentry (caller sets the cfg flag) */
    SFE_BOOT_HIGH_KP,       /* (c) Kp = 1/25 per C: full duty at the range edge */
    SFE_BOOT_WIDE_KP50,     /* (d) RECOMMENDED (decision pending coordinator): (a) plus Kp = 1/(0.04 span) (about 1/51 per C on 1300 C) */
    SFE_BOOT_WIDE_KP25,     /* (e) (a) plus Kp = 1/25 per C */
    SFE_BOOT_RESEED_KP50,   /* (f) range 25 C + re-seed on re-entry + Kp = 1/(0.04 span) (caller sets the cfg flag) */
    SFE_BOOT_ADAPT,         /* coordinator decision A (plan sec 10): (d) start gains, then Kp = min(Kp_d, 1/(k' 300 s)) from the warm-up tangent, full unwind r/k' at ramp to hold */
    SFE_BOOT_ADAPT_REC,     /* S3 recommendation on top of A (plan sec 11): horizon 450 s, unwind 0.3 x r/k' (k' estimate is biased low) */
    SFE_BOOT_ADAPT_DEC,     /* DECIDED default (plan sec 10): REC + Ti = 3600 s x min(1, 0.15/k') (600 s floor) + duty cap 0.17 until the first k' estimate */
    SFE_BOOT_ADAPT_DEC_FF   /* DEC + ramp feedforward u_ff += 0.5 x r/k' (measured only, coordinator decides) */
} sfe_boot_variant_t;
#define SFE_BOOT_DEFAULT SFE_BOOT_ADAPT_DEC /* what sfe_bootstrap_apply() builds; plan sec 10 */
/* Fills cfg->zone[0..zone_count) with the bootstrap zones of variant v and, for the SFE_BOOT_ADAPT* variants, cfg->adapt (the
 * tangent/unwind adaptation). Call after cfg->plant is set. */
void sfe_bootstrap_apply(sfe_cfg_t *cfg, float max_temp_c, sfe_boot_variant_t v);
void sfe_bootstrap_zone_ex(float max_temp_c, sfe_boot_variant_t v, sfe_zone_t *out);
void sfe_bootstrap_zone(float max_temp_c, sfe_zone_t *out);

/* Makes the sweep-compat configuration: no taper, no 3b correction, no bumpless re-seed (what
 * sim_wide_temp_sweep.c's run_firing2() does). */
void sfe_cfg_sweep_compat(sfe_cfg_t *cfg);

/* C3 (docs/AUTOTUNE_ALL_ZONES.md): the fake zone record behind the harness's zone_model_at() /
 * zones_config_get_loss_model(). Tests set model_k_dc, model_tau_s, model_dead_time_s, model_fit_temp_c and the
 * loss_* fields; the production zone_cfg_model_at() and zone_refresh_ff_model_at() then run unchanged.
 * Default (never set / cleared): no model. */
void sfe_fake_zone_cfg_set(int zone_index, const zone_cfg_t *cfg);
void sfe_fake_zone_cfg_clear(void);

/* Runs the firing. Returns false on a bad cfg (zone_count, segments). Not re-entrant. */
bool sfe_run(const sfe_cfg_t *cfg, sfe_result_t *out);

/* Stepwise form (E3c, docs/AUTOTUNE_ALL_ZONES.md "E3 split"); sfe_run() is open + step-until-false + close, so the
 * two give the same result. One session at a time (shares sfe_run's file-static state); `out` must outlive the session.
 *   sfe_open      NULL on a bad cfg, an out-of-memory, or while another session/run is active.
 *   sfe_step      one tick; true while a tick ran, false once the schedule is finished or timed out (then call sfe_close).
 *   sfe_hold_now  between ticks: the rest of the schedule is replaced by one all-zone hold at t_c C (NaN = the current
 *                 setpoint); the current ramp/hold ends at once. hold_s > 0: the hold lasts hold_s seconds, then the run
 *                 ends. hold_s <= 0: open-ended, no schedule end and no timeout (the caller owns the dwell end and the
 *                 overall timeout); it lasts until sfe_end_hold or sfe_close. seed_u (NULL = none): per-zone duty the PIDs
 *                 are bumplessly re-seeded to (seed_bumpless_with_ff) when the hold is entered, after any ramp-to-hold
 *                 unwind. False when the session is done or at the schedule end, or the phase limit (the effective limit
 *                 is PROFILE_MAX_SEGMENTS, 12, phases) would be exceeded. If called during the cp.hold_seg hold, the
 *                 SFE_CP_END_OF_HOLD checkpoint fires at once (that hold ends here).
 *   sfe_end_hold  between ticks: ends the current hold now (a hold that ends early on convergence) and moves on to the next
 *                 phase, later ramps keep their rates; with no later phase the run ends. False in a ramp or at the end.
 *   sfe_set_rate  between ticks: the current ramp (restarted from the present setpoint, continuous) and every later ramp
 *                 use rate_c_per_hr (> 0); holds keep their length, so the schedule end and the timeout move (the trace grows
 *                 first; nothing changes if that fails). The score segment of an already running ramp keeps the rate it began
 *                 with: firing_score's lag expectation is then stale (neither S4 nor M1 reads it). False at the end.
 *   sfe_close     finishes the result (same post-processing as sfe_run) and frees the session; callable at any time. */
typedef struct sfe_session sfe_session_t;
float sfe_zone_duty(const sfe_session_t *S, int zone);
bool sfe_zone_held_off(const sfe_session_t *S, int zone); /* ATWIN: duty > 0 and the window renders no on-time (the executor's relay_held_off) */
sfe_session_t *sfe_open(const sfe_cfg_t *cfg, sfe_result_t *out);
bool sfe_in_dwell(const sfe_session_t *S); /* the schedule is in a hold/dwell phase now (what the executor reports as dwelling) */
int sfe_cur_seg(const sfe_session_t *S);       /* E3k: schedule segment index now running */
float sfe_l_meas(const sfe_session_t *S, int zone); /* E3z: the bring-up first-response time (0 = not seen yet) */
float sfe_kprime(const sfe_session_t *S, int zone); /* E3k: the bootstrap k' estimate (0 = none yet) */
bool sfe_step(sfe_session_t *s);
bool sfe_hold_now(sfe_session_t *s, float t_c, float hold_s, const float *seed_u);
bool sfe_end_hold(sfe_session_t *s);
bool sfe_set_rate(sfe_session_t *s, float rate_c_per_hr);
bool sfe_inject_tc_detached(sfe_session_t *s, int zone, float coupling); /* coupling 0 = fully out (stock 0.05), 0.3-0.5 = partly displaced */
float sfe_zone_element_c(const sfe_session_t *s, int zone);
bool sfe_inject_element_weak(sfe_session_t *s, int zone, float fraction); /* E3d study hook: element delivers `fraction` of its power from now on (0 = dead) */
bool sfe_set_zone_ti(sfe_session_t *s, int zone, float ti_s); /* E3d study hook: Ti of one zone (I term kept continuous) */
bool sfe_close(sfe_session_t *s);
bool sfe_plant_copy(const sfe_session_t *s, sim_kiln_state_t *st, sim_kiln_cfg_t *cfg); /* E3o: the plant, for the hand-over gap */
/* TUBE_LAG_STUDY: the session's live plant (fault injection between ticks, truth readout). NULL without a session. */
sim_kiln_state_t *sfe_plant_state(sfe_session_t *s);
sim_kiln_cfg_t *sfe_plant_cfg(sfe_session_t *s);

#ifdef __cplusplus
}
#endif

#endif /* SIM_FIRING_EVAL_H */
