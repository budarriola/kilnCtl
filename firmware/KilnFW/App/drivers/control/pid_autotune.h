// pid_autotune.h -- value types shared by the all-zones autotune engine, the zones config and the dashboard
// (FOPDT model, gains record, refusal codes, relay fit result). The one-zone identification and tuning functions
// that used to live in pid_autotune.c were removed (PIDAT-DEAD): no shipping code called them. The file name is
// historical; it now holds only these types.
#ifndef PID_AUTOTUNE_H
#define PID_AUTOTUNE_H

#include "ident_floor.h" /* AUTOTUNE_L_FLOOR_MIN_S (shared with thermal_guard) */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AUTOTUNE_RULE_SIMC = 0,   /* default -- see TODO.md 6A.4 for why ZN is wrong for a kiln */
    AUTOTUNE_RULE_ZIEGLER_NICHOLS,
    AUTOTUNE_RULE_TYREUS_LUYBEN,
    AUTOTUNE_RULE_COHEN_COON, /* appended, never inserted -- this enum crosses the HTTP boundary
                               * and value 0 is the documented default; see PID_EXPANSION_PLAN.md
                               * Phase 1. FOPDT-derivable like SIMC, but the more aggressive of the
                               * two -- see the SIMC rule (sim_simc_pid())'s header comment below. */
} autotune_rule_t;

/* One (time, temperature) sample of a step-test trace. t_s is elapsed time
 * since the step was applied (t_s == 0 at the step, not at trace start --
 * the caller records a pre-step baseline separately, see
 * the removed one-zone FOPDT fit's baseline_c parameter). */
typedef struct {
    float t_s;
    float measurement_c;
} autotune_sample_t;

/* First-order-plus-dead-time model fitted from a step response. */
typedef struct {
    float k_gain_c_per_duty; /* static gain: steady-state deltaT per unit duty step */
    float tau_s;             /* time constant */
    float dead_time_s;       /* L: transport delay before the response starts moving */
    bool  valid;             /* false if the trace didn't support a fit (see .c for reasons) */
    /* True only when the caller's own settle detector declared genuine
     * steady state before the trace was handed here -- this file has no way
     * to know that on its own, so it always defaults false and the caller
     * (autotune_engine.c) sets it explicitly right after a successful fit.
     * false means the trace was cut off by a time budget or an abort
     * instead: the two-point fit can still succeed on such a trace (nothing
     * here requires the *final* sample to be at steady state), but K/tau/L
     * from it are lower-confidence than one that genuinely settled -- see
     * autotune_engine.c's finalize_fit() for how that distinction is
     * surfaced. */
    bool  settled;
    /* 2026-09-02 round-3 review, item 4: the asymptote-extrapolation loop
     * (the removed one-zone FOPDT fit, see its own comment) corrects
     * k_gain_c_per_duty from the trace's raw last-sample rise toward its
     * true steady-state value, and normally re-fits tau_s/dead_time_s from
     * that same corrected rise so all three stay mutually consistent. Two
     * things can go wrong with that, independently, and both are recorded
     * here rather than silently absorbed:
     *
     *   tau_consistent_with_gain: false means the loop had to stop because
     *   re-fitting tau_s/dead_time_s at the LAST accepted k_gain_c_per_duty
     *   failed (the implied 28.3%/63.2% crossing levels are past what the
     *   trace actually reached) -- tau_s/dead_time_s then reflect an
     *   EARLIER, less-corrected rise estimate than k_gain_c_per_duty does.
     *   A caller that cares about tau/L specifically (Cohen-Coon's L-heavy
     *   formula, the dead-time floor check) should treat them as stale
     *   when this is false; k_gain_c_per_duty itself is unaffected.
     *
     *   extrapolation_converged: false means MAX_EXTRAPOLATION_ITERATIONS
     *   was reached (or the loop stopped for a reason other than eps-
     *   convergence, e.g. the MAX_EXTRAPOLATION_RATIO ceiling) without the
     *   rise estimate settling to within EXTRAPOLATION_CONVERGE_EPS_C --
     *   k_gain_c_per_duty is still the best available estimate (the
     *   iteration ran, it just didn't provably stabilize), not a fit
     *   failure, but a caller surfacing confidence to an operator should
     *   not present it as equivalent to a converged one.
     *
     * Both read true in the common case, for two DIFFERENT reasons that a
     * caller does not need to distinguish (either one means "trust this
     * fit"): (1) no extrapolation loop ran at all -- the trace was too
     * short to compute an end-of-trace slope -- so there was nothing to be
     * inconsistent or unconverged about; or (2) the loop ran but its very
     * first candidate already showed no further correction was warranted
     * (the trace's tail was flat or trending back toward baseline, exactly
     * what a genuinely settled plant's own sensor-quantization noise looks
     * like) -- see the removed one-zone FOPDT fit's sign-check break for why this
     * is counted the same as (1), not as a failure to converge.
     *
     * RESIDUAL ACCURACY GAP (round-3 review judgement call, answered
     * explicitly rather than left silent -- and now WIRED, round-3
     * follow-up): measured at a 50%-of-asymptote truncation (right at the
     * MAX_EXTRAPOLATION_RATIO cap boundary -- see that constant's
     * comment), the iterated fit still recovers K only ~17.6% low. That is
     * the SAME low-K/over-driven-feedforward direction as the original
     * overshoot defect this whole pass exists to fix, at roughly a quarter
     * the magnitude -- NOT considered acceptable as a fully resolved case,
     * only a large improvement on the ~33% (single-pass) or effectively
     * unbounded (pre-fix) bias that preceded it.
     *
     * These two flags are now folded into the former one-zone accept's
     * ack_unsettled gate alongside fopdt_model_t::settled (autotune_
     * engine.c/.h, "2026-09-01 review fix, extended 2026-09-02"): a fit
     * whose STEPPING detector genuinely fired but whose extrapolation
     * capped out (extrapolation_converged==false and/or tau_consistent_
     * with_gain==false) can still reach DONE, but acceptance -- and
     * finalize_fit()'s cross-gain coupling persist, gated the same way --
     * is refused until the operator explicitly acknowledges it, the same
     * as a max-duration-backstop fit. The 17.6% residual itself is
     * unchanged by this -- it is now surfaced and gate-able rather than
     * silent, not eliminated. Longer term, a proper least-squares
     * two-parameter (K, tau) fit would degrade more gracefully on
     * truncated data than this two-point method does at any iteration
     * count. */
    bool  tau_consistent_with_gain;
    bool  extrapolation_converged;
    char  invalid_reason[64];
    /* Diagnostic fit inputs/intermediates, added 2026-08-31 to make a run's
     * fit externally falsifiable (see autotune_engine.c's finalize_fit() and
     * dashboard_http.c's /api/autotune) -- a K that looks wrong could not
     * previously be traced to a specific baseline_c/final_c/rise_inf without
     * re-deriving them from the raw trace by hand. Zero (the invalid_model()
     * default) whenever !valid. */
    float baseline_c;  /* the baseline_c parameter this fit was called with */
    float final_c;     /* samples[sample_count-1].measurement_c */
    float raw_rise_c;  /* final_c - baseline_c, the removed pid_autotune.c's raw_rise */
    float rise_inf_c;  /* extrapolated asymptote rise actually used for k_gain_c_per_duty */
    float l_raw_s;     /* A0b: t63 - tau of the final rise estimate before any floor; < -0.05 tau is refused */
} fopdt_model_t;

/* Why a (removed) tuning rule
 * produced all-zero gains -- see PID_EXPANSION_PLAN.md Phase 1, "Surface the
 * refusal in the UI." Every refusal path used to collapse to the same
 * kp=ki=kd=0, indistinguishable from every other refusal path; this enum
 * plus the reason string below (same convention as fopdt_model_t's
 * valid/invalid_reason pair above) let the caller tell an operator *why*,
 * with the actual offending numbers where they help. AUTOTUNE_REFUSAL_OK is
 * the zero value so a zero-initialized autotune_gains_t reads as "ok" only
 * by convention of also having non-zero gains; callers should check the
 * enum, not infer success from gains alone. */
typedef enum {
    AUTOTUNE_REFUSAL_OK = 0,
    AUTOTUNE_REFUSAL_INVALID_MODEL,       /* input model/fit was not valid (fopdt or relay) */
    AUTOTUNE_REFUSAL_RULE_NOT_ON_THIS_PATH, /* e.g. ZN/Tyreus-Luyben on the FOPDT path, or SIMC on the relay path */
    AUTOTUNE_REFUSAL_DEAD_TIME_TOO_SMALL, /* Cohen-Coon only: dead_time_s below AUTOTUNE_COHEN_COON_MIN_DEAD_TIME_S */
    AUTOTUNE_REFUSAL_NONPOSITIVE_TAU,     /* tau_s <= 0 */
    AUTOTUNE_REFUSAL_NONPOSITIVE_GAIN,    /* k_gain_c_per_duty <= 0, or Ku/Tu <= 0 on the relay path */
} autotune_refusal_t;

typedef struct {
    float kp;
    float ki;
    float kd;
    autotune_rule_t rule;
    autotune_refusal_t refusal;    /* AUTOTUNE_REFUSAL_OK on success */
    char  refusal_reason[96];      /* human-readable, with the specific numbers where they help; empty on success */
} autotune_gains_t;

/* Result of a relay-feedback identification.
 *
 * amplitude_c is the oscillation *amplitude* -- half of peak-to-peak, not
 * peak-to-peak. This distinction is the single easiest way to get Ku wrong
 * by a factor of two, so it is worth being explicit: the describing-function
 * derivation of Ku = 4d / (pi * sqrt(a^2 - h^2)) models the plant output as
 * a sinusoid a*sin(wt), whose *amplitude* is a. TODO.md 6A.4 writes "the
 * sustained oscillation's peak-to-peak amplitude a", which reads the other
 * way; the formula it then quotes is the standard one and only balances with
 * a = peak-to-peak/2, so that is what is used and reported here. The same
 * "half" convention applies to hysteresis_c below, and it must, because the
 * two are subtracted under the same square root. */
typedef struct {
    float ku;            /* ultimate gain, duty per degC (pairs with pid.c's error-in-degC input) */
    float tu_s;          /* ultimate (oscillation) period */
    float amplitude_c;   /* a: HALF of peak-to-peak, averaged over the cycles actually used */
    int   cycles_used;   /* how many trailing complete cycles the averages came from */
    bool  valid;         /* false if the trace never settled into a usable limit cycle */
    char  invalid_reason[64];
} relay_model_t;


/* Minimum number of complete cycles the trace must contain before a fit is
 * even attempted, and the maximum number of trailing cycles averaged. The
 * first cycles after the relay starts are a transient converging *towards*
 * the limit cycle, not the limit cycle itself, so they are discarded: their
 * amplitude and period are both biased by wherever the plant happened to
 * start. Averaging the last few instead of just the very last one buys noise
 * rejection without reintroducing that bias. */
#define AUTOTUNE_RELAY_MIN_CYCLES 3
#define AUTOTUNE_RELAY_FIT_CYCLES 3

#ifdef __cplusplus
}
#endif

#endif // PID_AUTOTUNE_H
