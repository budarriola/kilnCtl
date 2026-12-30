// E3e (docs/AUTOTUNE_ALL_ZONES.md): the production bootstrap PI for an all-zones autotune run that starts without
// identified gains. Pure per-zone state, no globals, no I/O: the caller (sim_firing_eval.c now, the executor PID tick in
// E3i later) owns the zone's pid_cfg and applies the gains this module reports.
//
// Rules (the SFE_BOOT_ADAPT_DEC variant, exactly as the S3 evaluator measured them):
//   start    Kp_d = 1/(0.04 span), PID functional range (pid_range_c, the error band inside which the PID runs; outside it the output is full on/off) 10 span (boot_pi_start_kp / boot_pi_range_c), Ti 3600 s
//   k'       60 s blocks. From the 5th block on, every block adds one 300 s sliding window (slope of the block means,
//            ubar = the window's mean relay duty) to a cumulative least-squares fit through the origin,
//            k' = sum(ubar*r) / sum(ubar^2) (C/s per unit duty). A window is accepted only when no block in the ring is
//            saturated (mean duty >= 0.98) or flagged locked, ubar > 0.004 and the block mean is under
//            BOOT_PI_K_DONE_C above ambient. k' is recomputed every 5th block once at least 4 windows are in.
//   Kp       min(Kp_d, 1/(450 k')), bounded below by Kp_d/30, a single step up at most 1.5x
//   Ti       3600 min(1, 0.15/k'), floor 600 s
//   cold cap duty <= 0.17 while no k' exists
//   l_meas   (E3z, measurement only) first-response time: from this zone's own first relay-on to the first rise of BOOT_PI_RESP_RISE_C
//            above the reading then (0 until seen). Not a pure dead time. Heat before the zone's own relay was on never counts.
//   unwind   at ramp-to-hold the integral drops by 0.3 r/k' (divided by ki), floored at 0; only when k' > 0 and ki > 0, on a real
//            hold (dwell_min > 0), once per dwell (profile_executor_at_boot_pi.c, autotune_boot_pi_wire.c)
#ifndef AUTOTUNE_BOOT_PI_H
#define AUTOTUNE_BOOT_PI_H

#include <stdbool.h>
#include <stdint.h>

#define BOOT_PI_BLOCK_S      60.0f   /* block length */
#define BOOT_PI_WIN_BLOCKS   5       /* slope window, blocks (a k' estimate every this many blocks) */
#define BOOT_PI_HORIZON_S    450.0f  /* Kp = 1/(k' * horizon) */
#define BOOT_PI_KP_FLOOR_DIV 30.0f   /* Kp never below Kp_d / this */
#define BOOT_PI_UP_STEP      1.5f    /* one Kp step may raise Kp by at most this factor */
#define BOOT_PI_TI_S         3600.0f /* Ti before k' is known; the ceiling after */
#define BOOT_PI_TI_REF_K     0.15f   /* Ti = BOOT_PI_TI_S * min(1, this / k') */
#define BOOT_PI_TI_FLOOR_S   600.0f
#define BOOT_PI_COLD_CAP     0.17f   /* duty ceiling until k' exists */
#define BOOT_PI_UNWIND_FRAC  0.3f    /* of r/k' removed from the integral at ramp-to-hold */
#define BOOT_PI_K_DONE_C     100.0f  /* k' blocks end once the block mean reads this far above ambient */
#define BOOT_PI_SAT_DUTY     0.98    /* a block whose mean delivered duty is at or above this is saturated */
#define BOOT_PI_RESP_RISE_C  1.0f    /* the rise that ends the first-response measurement */
#define BOOT_PI_MIN_UBAR     0.004f  /* a window needs at least this mean relay duty */
/* First-heat limit (docs/sim/WIZSIZE_STUDY.md): a kiln whose size and power imply a rate above the gate gets an on-seconds budget
 * until its first response is measured. Rate estimate = K x kW / liters; budget = RISE / rate seconds of full power per round. */
#define BOOT_PI_FH_K_CPM_L_PER_KW 120.0f /* C/min x liters per kW; calibrated on one kiln (197 L, 10.5 kW, measured 6 to 7 C/min) */
#define BOOT_PI_FH_GATE_CPM       20.0f  /* the limit applies only above this estimated rate (C/min) */
#define BOOT_PI_FH_RISE_C         6.0f   /* the budget is the full-power time that gives this rise */
#define BOOT_PI_FH_COLD_REL_C     40.0f  /* the limit arms only when the first finite reading is within this of ambient (a warm restart is not a first heat) */
#define BOOT_PI_FH_ROUND_S        120.0f /* the allowance grows by one budget per round, from the first relay-on */

/* E3z first-response measurement, shared by the module and the legacy sim_firing_eval path (one implementation). */
typedef struct {
    float t_s, t_on_s, q_on, l_meas_s; /* run time, own first relay-on time (<0 none), reading then, first-response time (0 until seen) */
} boot_pi_resp_t;
void boot_pi_resp_init(boot_pi_resp_t *r);
/* One tick; a non-finite reading is ignored. */
void boot_pi_resp_tick(boot_pi_resp_t *r, float q, bool relay_on, float dt_s);

#define BOOT_PI_RING 6 /* BOOT_PI_WIN_BLOCKS + 1 block means */

/* Return bits of boot_pi_tick(). */
#define BOOT_PI_R_BLOCK 1u /* a block closed this tick */
#define BOOT_PI_R_SAT   2u /* ... and it was saturated */
#define BOOT_PI_R_GAINS 4u /* kp / ti changed: re-seed the PID (bumpless) with the new values */

typedef struct {
    double   acc_q, acc_u, acc_du;   /* open block: reading, relay state, commanded duty sums */
    double   o_ruu, o_ru;            /* least-squares sums for k' over the cold blocks */
    float    m[BOOT_PI_RING];        /* block mean readings, ring */
    float    u[BOOT_PI_RING];        /* block mean relay duty, ring */
    float    k_est;                  /* 0 until estimated */
    float    kp, ti, kp_start;
    float    render_floor;           /* 0 = none; else the smallest duty this zone's heater window renders as a pulse: the cold cap is max(BOOT_PI_COLD_CAP, this) (zero-initialised state = today's cap) */
    float    fh_min_q;               /* running minimum reading since the limit armed */
    float    fh_budget_s, fh_on_s;   /* first-heat limit: budget per round (0 = no limit) and relay-on seconds delivered before k' */
    boot_pi_resp_t resp;             /* E3z: the first-response measurement */
    uint32_t nb;                     /* closed blocks */
    uint16_t acc_n, o_n;
    uint8_t  bad_mask;               /* ring slot bits: saturated or locked */
    bool     fh_decided, fh_armed, fh_ended;     /* first-heat limit: armed on a cold start only; ended by a 1 C rise from the running minimum */
    bool     acc_bad, done, refused;          /* done: k' final, blocks no longer tracked */
} boot_pi_t;

/* Start gains for a kiln whose hottest allowed temperature is max_temp_c (span = max - 20). */
float boot_pi_start_kp(float max_temp_c);
float boot_pi_range_c(float max_temp_c);

/* The pure argument check boot_pi_init() applies (a start refusal can test it without a state). */
bool boot_pi_args_ok(float kp_start, float max_temp_c, float ambient_c);

/* p->kp = kp_start, p->ti = BOOT_PI_TI_S. Returns false (and leaves a refused state: tick does nothing, boot_pi_cap_duty
 * returns 0) for a non-finite max_temp_c or ambient_c, max_temp_c <= ambient_c + 1, or a non-finite / non-positive kp_start. */
bool boot_pi_init(boot_pi_t *p, float kp_start, float max_temp_c, float ambient_c);

/* The expected full-power rate (C/min) of a kiln of power_w watts and volume_dl tenths of a liter; 0 when either is not a finite positive
 * number (unknown: no limit). */
float boot_pi_expected_rate_cpm(float power_w, float volume_dl);
/* Arms the first-heat limit for an estimated rate; at or below the gate, or not a finite positive number, there is no limit (today's behaviour). */
void boot_pi_set_expected_rate(boot_pi_t *p, float rate_cpm);

/* One control tick. q reading, relay_on the applied relay state, duty the commanded duty, bad = a locked tick (taints the
 * block), dt_s the tick, ambient_c the kiln ambient. Returns BOOT_PI_R_* bits. */
unsigned boot_pi_tick(boot_pi_t *p, float q, bool relay_on, float duty, bool bad, float dt_s, float ambient_c);

/* ATWIN H1: the zone's heater timing. The cold cap is raised from BOOT_PI_COLD_CAP to the smallest duty that renders as a pulse in this window
 * ((max(min_on, 10 s) + 1 ms) / window; 0.1667 at 60 s / 10 s, so that kiln keeps 0.17 bit for bit). Returns false when no partial duty renders
 * (window 0, or window - on-time below the minimum off-time): the bootstrap run cannot heat there and is refused at the start. */
bool boot_pi_set_heater(boot_pi_t *p, uint32_t window_ms, uint32_t min_on_ms, uint32_t min_off_ms);

/* The cold cap: the duty to command (duty itself once k' is known; 0 for a refused state; a NaN duty is capped). */
float boot_pi_cap_duty(const boot_pi_t *p, float duty);
/* The first-heat limit inside a heater window: duty capped to (allowed - delivered) / window_s, floored at min_on_s / window_s; 0 when the budget is spent;
 * duty unchanged when no limit is active. */
float boot_pi_window_cap(const boot_pi_t *p, float duty, float window_s, float min_on_s);
/* Integral to subtract at ramp-to-hold for a ramp of rate_c_per_s (0 when k' is unknown or ki <= 0). */
float boot_pi_unwind(const boot_pi_t *p, float rate_c_per_s, float ki);

#endif
