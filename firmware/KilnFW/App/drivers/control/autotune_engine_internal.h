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

#define HEATER_WINDOW_MS HEATER_DEFAULT_WINDOW_MS
#define HEATER_MIN_ON_MS HEATER_DEFAULT_MIN_ON_MS
#define HEATER_MIN_OFF_MS HEATER_DEFAULT_MIN_OFF_MS

/* "Reached steady state" heuristic for ending STEPPING early (TODO.md 6A.4
 * doesn't mandate a specific detector -- the two-point fit itself is what
 * validates the trace is usable).
 *
 * 2026-08-31 FIX -- the original detector declared settled once the last
 * SETTLE_CHECK_SAMPLES samples all fell within a fixed SETTLE_CHECK_BAND_C
 * (1.0 degC) of each other. That band is absolute, but a kiln's rate of
 * climb is not: a slow ramp with a time constant of tens of minutes moves
 * comfortably less than 1.0 degC in the 50s window (SETTLE_CHECK_SAMPLES-1)
 * 10s-samples span *while still rising*, so the old detector fired
 * mid-transient every time, at the earliest possible moment
 * (MIN_STEPPING_SAMPLES_BEFORE_SETTLE_CHECK * 10s = 120s in). autotune_finalize_fit()
 * then fit a FOPDT model against a trace that never got near its asymptote,
 * producing a k_gain_c_per_duty that massively underestimates the plant's
 * real static gain -- confirmed on real traces (21.74 and 31.96 degC/duty,
 * implying a ~42-52 degC ceiling on a kiln that reaches hundreds).
 * Downstream, zone_feedforward() divides by that gain and saturates at full
 * duty just above the implied ceiling, which is the 10 degC overshoot this
 * whole fix exists to close. (pid_autotune_fit_fopdt() ALSO now extrapolates
 * to the asymptote rather than trusting the last sample -- see that
 * function's own comment -- so this detector's job is narrower than it used
 * to be: it only decides when a fit is trustworthy enough to STOP the run
 * early, not whether the resulting K is biased.)
 *
 * Replacement: settled is now relative to THIS RUN's own observed dynamics,
 * not a fixed band. autotune_engine_tick_locked() tracks the peak slope
 * (degC/s) seen so far this STEPPING phase (s_at.step_peak_slope_c_per_s)
 * and declares settled once the recent slope (trailing SETTLE_CHECK_SAMPLES
 * window) has fallen to SETTLE_RELATIVE_SLOPE_FRAC or less of that peak.
 *
 * 2026-09-02 review fix -- BE HONEST ABOUT WHAT THIS ACTUALLY DOES: the
 * paragraph above is true in principle but misleading in practice at
 * realistic kiln slopes. recent_slope is quantized to the trace's 0.1 degC
 * packing over a 50s window, i.e. multiples of 0.002 degC/s. The relative
 * arm (recent_slope <= SETTLE_RELATIVE_SLOPE_FRAC*peak, 4%) can only ever
 * admit ONE quantum step when peak >= 0.002/0.04 = 0.05 degC/s (180 degC/hr)
 * and only beats SETTLE_ABS_SLOPE_FLOOR_C_PER_S (0.003) outright when peak >
 * 0.075 degC/s (270 degC/hr). A realistic kiln's peak slope right after
 * dead time is more often in the ~0.03 degC/s range -- below both of those
 * thresholds -- so in practice the relative arm reduces to `recent_slope ==
 * 0` exactly (the trailing window reads bit-identical across its 6
 * samples), and SETTLE_ABS_SLOPE_FLOOR_C_PER_S is the operative criterion
 * doing the actual work, not the "relative to peak" ratio the name and the
 * paragraph above suggest. This is still a real, large improvement over the
 * old fixed 1.0 degC/60s band (roughly a 10x tighter bar, and the
 * comparison is now against THIS run's own noise floor rather than an
 * arbitrary absolute degree count) and it is conservative in the safe
 * direction (harder to satisfy than the name implies, not easier), so it is
 * being KEPT as-is rather than re-tuned -- but a reader relying on "decays
 * to 4% of peak" as a precise description of on-target behavior would be
 * wrong; "decays to bit-exact flat, or to 4% of an unusually fast peak" is
 * the honest version.
 *
 * 2026-09-01 review fixes (three defects found in the first version of this
 * detector, each independently capable of reproducing the original bug):
 *
 *   (3) A second "criterion 2" (elapsed stepping time >= SETTLE_MIN_TAU_
 *       MULTIPLE * an online tau estimate derived from peak/recent slope)
 *       was removed. It looked like an independent check but wasn't: the
 *       online tau estimate is ALGEBRAICALLY DERIVED from the same
 *       peak/recent ratio criterion 1 already tests (tau_estimate =
 *       time_since_peak / ln(peak/recent)), so "elapsed >= MULTIPLE *
 *       tau_estimate" reduces to a restatement of criterion 1's ratio bound
 *       in different units -- with SETTLE_RELATIVE_SLOPE_FRAC=0.04 (ratio
 *       >= 25, ln >= 3.219) and the old MULTIPLE=3.0, criterion 2 was
 *       provably true whenever criterion 1 was, for any peak that occurred
 *       in the first 93% of the elapsed run -- i.e. essentially always. A
 *       single-criterion detector that says what it does is more honest
 *       than a two-criterion one where the second criterion is vacuous
 *       dead weight; if a genuine SECOND signal is wanted later, it needs
 *       to come from something criterion 1 doesn't already encode (e.g. an
 *       independent trace-shape check), not another function of the same
 *       peak/recent ratio.
 *
 *   (4) step_peak_slope_c_per_s was tracked from raw adjacent-sample
 *       differences (a single 10s interval) with no restriction on WHEN in
 *       the run it could be set. That is the most noise-amplified slope
 *       estimator available, and letting it run for the whole STEPPING
 *       phase means one 1-2 degC noise spike anywhere -- not just near the
 *       true dead-time-adjacent peak -- inflates "peak" and, because
 *       criterion 1 divides by it, makes the detector fire EASIER, i.e.
 *       reproduces the original mid-transient-settle bug through a
 *       different door. Fixed: the peak is now measured the same way
 *       "recent slope" is (a first-to-last-of-window rate over
 *       PEAK_SLOPE_WINDOW_SAMPLES samples, not a raw 2-point difference).
 *
 *   (4b) 2026-09-02 review fix -- the first version of (4)'s fix restricted
 *       the peak search to a FIXED PEAK_SLOPE_SEARCH_SAMPLES (30) from the
 *       start of STEPPING, on the assumption that dead time is always
 *       short relative to that window. It is not: a zone whose dead time
 *       exceeds 300s never sees its peak recorded at all (stays ~0
 *       forever), which permanently fails the peak-floor gate below and
 *       burns the full AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S budget
 *       marked unsettled, however cleanly the plant actually responded.
 *       Worse, a coincidental pair of quantization ticks landing in one
 *       window DURING that same dead time (0.1+0.1 degC / 50s = 0.004,
 *       just over the old-style floor) could latch a spurious tiny "peak"
 *       and let the detector declare settled while still inside dead time,
 *       producing a spurious "response too small to fit" abort from
 *       pid_autotune's own noise floor.
 *
 *       Fixed by anchoring the search window to DETECTED response onset
 *       instead of a fixed sample count from run start: the peak is not
 *       tracked at all until the windowed slope first clears
 *       RESPONSE_ONSET_SLOPE_C_PER_S (a margin comfortably above the noise
 *       floor -- see that constant's own comment for why 2 coincidental
 *       quantization ticks cannot trigger it), at which point AT_ZR().step_
 *       onset_seen latches and AT_ZR().step_onset_trace_count records when.
 *       The peak search window (PEAK_SLOPE_SEARCH_SAMPLES, unchanged at 30)
 *       then runs from THAT sample, not sample 0 -- so a 1000s dead time is
 *       handled exactly the same as a 20s one; only the ELAPSED budget
 *       (AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S) bounds how long onset
 *       itself can be waited for, which is the correct backstop (a plant
 *       that truly never responds should end up marked unsettled and
 *       refused, not spin forever).
 *
 *   (5) SETTLE_ABS_SLOPE_FLOOR_C_PER_S (the absolute noise floor, meant to
 *       stop a plant that starts almost perfectly flat from satisfying
 *       criterion 1 on noise alone) was smaller than the quantization noise
 *       of the very quantity it floors: the trace is packed to 0.1 degC
 *       (record_trace_sample()) and "recent slope" spans (SETTLE_CHECK_
 *       SAMPLES-1)*AUTOTUNE_ENGINE_SAMPLE_PERIOD_S = 50s, so ONE quantum of
 *       trace noise over that window is 0.1/50 = 0.002 degC/s -- 2.5x
 *       LARGER than the old floor of 0.0008. The floor was therefore
 *       unreachable except at exactly recent_slope==0 (already handled by
 *       the peak-clearing gate below), making it decorative. Re-derived
 *       below from that same quantization arithmetic with headroom.
 *
 * A trace whose slope never decays relative to its own peak -- a synthetic
 * constant-rate ramp, or a genuinely still-climbing kiln -- never satisfies
 * criterion 1, so this detector never fires early on one; it falls through
 * to the AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S backstop instead, and
 * autotune_finalize_fit() marks that fit NOT settled (fopdt_model_t::settled) rather
 * than accepting it as steady state -- see autotune_finalize_fit()'s own comment. */
/* A0b: the fixed 6-sample / 0.003 C/s / 4%-of-peak settle rule is gone. Settle is by remaining rise (see
 * autotune_settle_by_remaining_locked): LS slope over max(20% tau_fit, 10 min) times tau_fit at most 2% of the
 * rise, and elapsed >= 3 tau_fit. */
#define MIN_STEPPING_SAMPLES_BEFORE_SETTLE_CHECK 12u /* don't even look until well past the dead-time region */
/* Peak-slope search window and its onset anchor -- see item (4b) above.
 * PEAK_SLOPE_WINDOW_SAMPLES-sized window (same filtering as "recent slope",
 * not a raw 2-point difference); the search now runs for
 * PEAK_SLOPE_SEARCH_SAMPLES samples starting from DETECTED onset (see
 * RESPONSE_ONSET_SLOPE_C_PER_S), not from the start of STEPPING -- 30
 * samples (300s) is comfortably past the dead-time-adjacent peak of even a
 * slow kiln relative to its own tens-of-minutes tau, while still being
 * short enough that a late noise spike (deep into the exponential's decay)
 * cannot be mistaken for the true peak once onset has already located
 * where "early" actually is for THIS run. */
#define PEAK_SLOPE_WINDOW_SAMPLES 6u
#define PEAK_SLOPE_SEARCH_SAMPLES 30u
#define AUTOTUNE_SETTLE_CONFIRM_EVERY_N 6u /* the heap fit confirming a settle runs on every 6th sample (once a minute) */
/* Identify phase budget = min(run cap, AUTOTUNE_PHASE_BUDGET_TAU_MULT x tau_est). The plan says 5; the settle test itself
 * needs about 7 tau after onset (3 tau elapsed plus the 2% slope bound at the latch cap), so 5 would end every small kiln
 * run unsettled before its own test could pass. 10 keeps the budget proportional to the kiln and clear of the settle. */
#define AUTOTUNE_PHASE_BUDGET_TAU_MULT 10u
/* Response onset (A0b): the windowed slope must clear autotune_onset_slope_c_per_s() before the peak search window
 * starts: 4 sigma of the LS slope over PEAK_SLOPE_WINDOW_SAMPLES (sigma = the TC noise measured on the rest
 * window, floored at the 0.1 C quantum) plus two quanta over the window span, so two coincident quantization
 * ticks in dead time (0.004 C/s) never count. */


/* (B) Minimum-excursion requirement -- a fit is refused (same abort-reason
 * channel as every other autotune_finalize_fit() refusal, see that function) if the
 * total rise implied by the fitted gain (k_gain_c_per_duty * step_duty) is
 * below a threshold computed at the point of use -- see
 * autotune_min_rise_c() below for why this is no longer a bare constant.
 *
 * 2026-09-01 review fix: a bare 3.0 degC floor is exactly
 * |k_gain_c_per_duty * duty_step| = |final_c - baseline_c|, i.e. a
 * restatement of pid_autotune_fit_fopdt()'s own 0.5 degC noise floor with a
 * bigger number -- it says nothing about whether 3 degC of rise is enough
 * to trust a GAIN meant to predict behavior over a span of hundreds of
 * degrees. The two real incidents this whole pass exists to fix had rises
 * of 22 and 32 degC and would have sailed through a flat 3.0 threshold
 * unchallenged. Identifiability is a fraction-of-span question, not an
 * absolute-degrees one: AUTOTUNE_MIN_RISE_FRACTION_OF_SPAN of the zone's
 * configured headroom (max_temp_c - baseline_c) when a ceiling is
 * configured (max_temp_c > 0 -- the zero-means-disabled convention, same as
 * every other max_temp_c check in this file), with AUTOTUNE_MIN_RISE_FLOOR_C
 * as an absolute floor under that fraction so a zone with very little
 * headroom left still gets a meaningful minimum. AUTOTUNE_MIN_RISE_
 * NO_CEILING_C is the fallback when no ceiling is configured at all -- a
 * kiln's typical high-fire span is many hundreds of degrees, so a large
 * fallback (40 degC, the midpoint of the reviewer's suggested 30-50 range)
 * is far more defensible than the old 3.0 for a zone that could be
 * anywhere from a hobby kiln (~350C) to an industrial one (~1300C). */
#define AUTOTUNE_MIN_RISE_FRACTION_OF_SPAN 0.15f
#define AUTOTUNE_MIN_RISE_FLOOR_C 3.0f
#define AUTOTUNE_MIN_RISE_NO_CEILING_C 40.0f

/* Step-test guards 1/2 fallback headroom -- see the thermal_guard_input_t
 * comment at its use site below for the full defect this fixes. Any strictly
 * positive value works for guard 1: its "did it rise enough" math
 * (thermal_guard.c) never reads the *size* of setpoint_c - measurement_c,
 * only its sign, so this doesn't need to resemble a real target temperature.
 * Kept comfortably under thermal_guard.c's DRIFT_HYSTERESIS_C (25.0f) so
 * guard 4 reads this fallback the same way it always has when no ceiling is
 * configured -- "at setpoint" (abs_error <= hysteresis), i.e. still dormant,
 * not a new false trip.
 *
 * 2026-09-01 review fix: this was raised 5.0f -> 20.0f on 2026-08-31 with a
 * justification that does not hold up -- checked directly against
 * thermal_guard.c: guard 1's actual trip condition (progress delta < an
 * expected-rise threshold derived from sanity_rate_c_per_min, NOT from
 * setpoint_c's magnitude) never reads error's size, only whether commanded
 * heat produced enough real temperature delta, and this fallback is
 * recomputed from the CURRENT raw reading every tick (see this run's
 * thermal_guard_input_t construction below), which pins error at exactly
 * the headroom constant on every tick regardless of its value -- 5.0 and
 * 20.0 are behaviorally IDENTICAL to guard 1. The only thing the 20.0 value
 * changed was guard 4's margin against DRIFT_HYSTERESIS_C (25.0f,
 * per-zone-overridable), which it narrowed from 20 degC to 5 degC for no
 * corresponding benefit. Reverted to 5.0f. */
#define STEP_TEST_GUARD_HEADROOM_C 5.0f

/* (C) physical-plausibility check's ambient reference -- see autotune_finalize_fit()
 * and the SETTLING->STEPPING transition's own comments. Same value and
 * meaning as profile_executor.c's FALLBACK_AMBIENT_C (20.0f): a reasonable
 * room-temperature default for when no cold-junction reading was available
 * to capture at all. Not #include-shared with profile_executor.c because
 * that constant is `static`/file-local there, same as this one is here. */
#define AUTOTUNE_FALLBACK_AMBIENT_C 20.0f

/* ---------------------------------------------------------------------------
 * Target-temperature step mode (autotune_engine_run_to_target()). Two-phase:
 * a short, low-duty PROBE step to get a rough gain estimate, then a real
 * identification step at the duty that rough gain implies will land the
 * response's asymptote at the operator's requested target. Both phases reuse
 * pid_autotune_fit_fopdt() -- see handle_probe_done_locked() -- rather than a
 * second estimator, and both reuse the existing SETTLING/STEPPING state
 * machine and autotune_finalize_fit()'s guards unmodified.
 *
 * PROBE_DUTY / PROBE_DURATION_S tradeoff, sized against the hardware numbers
 * measured on zone 0 the night this was written (baseline 30.6C, 100% duty:
 * 51.16C at 71s, 61.11C at 242s, 65.70C at 389s and still climbing -- a
 * three-point fit gives K ~= 41 degC/duty, tau ~= 270s): a 600s (10 min,
 * ~2.2*tau on that zone) probe at 15% duty reaches roughly 1 - e^(-580/270)
 * ~= 88% of its own (small) asymptote of K*0.15 ~= 6.2 degC above baseline --
 * enough curvature past dead time for pid_autotune_fit_fopdt()'s two-point
 * method to locate a rise it can extrapolate from (that method only needs to
 * reach 28.3%/63.2% of the trace's OWN raw rise, not of the true asymptote,
 * so it does not require anything close to full settling), while staying a
 * small fraction of ANY reasonable max_temp_c ceiling even on a much
 * stronger zone than this one. Going shorter risks a probe trace too flat to
 * fit (mostly dead time, no real curvature yet); going longer buys little
 * extra fit confidence for tau's of several minutes while eating more of the
 * run's time budget and, on a fast/strong zone, more of its headroom. 15%
 * duty (not lower) keeps the response comfortably above the sensor's
 * quantization/noise floor so the probe fit is not itself noise-dominated. */
#define AUTOTUNE_ENGINE_PROBE_DUTY 0.15f
/* Target-mode probe duty floor (E3a): the probe must render as a real pulse. heater_output renders on_ms =
 * duty * window_ms below the effective min-on (max(min_on_ms, HEATER_MIN_ON_MS_FLOOR)) as OFF, and 0.15 x 60 s = 9 s
 * < 10 s, so the bare probe never heated on any kiln. Floor = effective min_on * AUTOTUNE_PROBE_MIN_ON_MARGIN / window
 * (25 % margin covers the uint truncation and the 1 s tick quantisation), never below AUTOTUNE_ENGINE_PROBE_DUTY.
 * Returns 0.0f when that duty still cannot render as a PARTIAL duty (on_ms < min_on, or window - on_ms < min_off,
 * which heater_output.c renders as full ON): the caller refuses the target run rather than probing at a duty that
 * renders OFF or 100 %. */
#define AUTOTUNE_PROBE_MIN_ON_MARGIN 1.25f
static inline float autotune_probe_duty_for_cfg(const heater_output_cfg_t *cfg)
{
    float d = AUTOTUNE_ENGINE_PROBE_DUTY;
    if (!cfg || cfg->window_ms == 0u) return 0.0f;
    uint32_t mo = cfg->min_on_ms;
    if (mo < HEATER_MIN_ON_MS_FLOOR) mo = HEATER_MIN_ON_MS_FLOOR;
    float need = (float)mo * AUTOTUNE_PROBE_MIN_ON_MARGIN / (float)cfg->window_ms;
    if (need > d) d = need;
    uint32_t on_ms = (uint32_t)(d * (float)cfg->window_ms);
    if (on_ms < mo || on_ms >= cfg->window_ms || cfg->window_ms - on_ms < cfg->min_off_ms) return 0.0f;
    return d;
}
#define AUTOTUNE_ENGINE_PROBE_DURATION_S 600u
/* E3b: the probe ends once the reading has risen this fraction of (target - baseline). */
#define AUTOTUNE_PROBE_MAX_RISE_FRAC 0.25f
/* ... and must hold on this many consecutive samples (a one-sample spike does not end the probe). */
#define AUTOTUNE_PROBE_RISE_BOUND_SAMPLES 2u

/* E3b: identify / step duty floored at the effective min-on like the probe (AUTOTUNE_STEP_MIN_DUTY 0.2 at min_on 20 s
 * on a 60 s window rendered OFF), and checked at the upper end (window - on >= min_off, else it renders full ON).
 * Returns max(duty, probe floor), or 0.0f when no partial duty renders. At the upper end clamp=true (plain runs)
 * lowers the duty to the largest renderable one, clamp=false (target runs: a changed duty moves the asymptote) refuses. */
static inline float autotune_identify_duty_for_cfg(float duty, const heater_output_cfg_t *cfg, bool clamp)
{
    float f = autotune_probe_duty_for_cfg(cfg);
    if (!(f > 0.0f)) return 0.0f;
    float d = duty > f ? duty : f;
    uint32_t mo = cfg->min_on_ms < HEATER_MIN_ON_MS_FLOOR ? HEATER_MIN_ON_MS_FLOOR : cfg->min_on_ms;
    uint32_t on_ms = (uint32_t)(d * (float)cfg->window_ms);
    if (d < 1.0f && (on_ms >= cfg->window_ms || cfg->window_ms - on_ms < cfg->min_off_ms)) { /* d == 1.0 is deliberate full ON */
        if (!clamp || cfg->window_ms <= cfg->min_off_ms) return 0.0f;
        d = (float)(cfg->window_ms - cfg->min_off_ms) / (float)cfg->window_ms * 0.99f;
        on_ms = (uint32_t)(d * (float)cfg->window_ms);
        if (on_ms < mo || cfg->window_ms - on_ms < cfg->min_off_ms) return 0.0f;
    }
    return d;
}

/* E3b: guard 3 (thermal_guard.c, heat commanded off) waits OFF_SETTLE_S = 120 s before its 1 C/min rate check. After a
 * target-mode probe heats, a plant with an effective lag of ~106-129 s keeps rising above that rate past 120 s, a false
 * trip. During the target re-settle only (target_mode, !probe_phase, SETTLING) the settle is floored at the time the
 * coast needs to decay below the guard's runaway rate: L + tau * ln(max(1, A / (tau * r))), A = the probe's rise, r =
 * the runaway rate in C/s (first-order decay: rate = A/tau * exp(-t/tau)), capped at AUTOTUNE_OFF_SETTLE_CAP_S = 300 s.
 * The cap bounds the blind window of a stuck-on heater (~75 C of rise at 0.2x power in sim, not the 190 C a 600 s cap
 * allowed); 300 s passed the normal case on the same tick. What covers that window (it is NOT full coverage):
 *   - guard 5 (max_temp_c) only while max_temp_c > 0;
 *   - Pico S1 absolute max only: autotune sends the Pico no setpoint context (no setpoint call in autotune_engine*.c), so
 *     S2 (setpoint-relative) does not tighten;
 *   - S8 (Pico rate guard) ships disabled; A0a overrun checks run in STEPPING only, not here.
 * Side effect, accepted: guard 3's 20 C margin check shares the settle gate and is delayed the same amount; the margin
 * itself is NOT loosened (coordinator decision). Returns 0 (no floor) when the fit is unusable. */
#define AUTOTUNE_GUARD_DEFAULT_OFF_SETTLE_S 120.0f /* mirrors thermal_guard.c OFF_SETTLE_S (0 in the cfg means this) */
#define AUTOTUNE_OFF_SETTLE_CAP_S 300.0f
static inline float autotune_target_off_settle_floor_s(float dead_time_s, float tau_s, float rise_c, float rate_c_per_min)
{
    if (!(tau_s > 0.0f) || !(dead_time_s >= 0.0f) || !(rate_c_per_min > 0.0f)) return 0.0f;
    float ratio = rise_c / (tau_s * (rate_c_per_min / 60.0f));
    float f = dead_time_s + (ratio > 1.0f ? tau_s * logf(ratio) : 0.0f);
    return f > AUTOTUNE_OFF_SETTLE_CAP_S ? AUTOTUNE_OFF_SETTLE_CAP_S : f;
}

/* PHASE 1 self-termination -- 600s above is a HARD UPPER BOUND, not the
 * normal path. step_settle_check_locked() (the STEPPING settle detector,
 * shared with the real identification step -- see its own header comment)
 * already runs during probing too, but at the probe's low 15% duty its own
 * asymptote is small (the PROBE_DUTY/PROBE_DURATION_S comment above puts it
 * at roughly K*0.15 ~= 6.2 degC on the reference plant) and that detector's
 * relative arm needs the peak slope to clear real margin above quantization
 * noise before it can fire at all (see SETTLE_RELATIVE_SLOPE_FRAC's own
 * "2026-09-02 review fix" paragraph) -- in practice a probe's peak slope
 * rarely gets there before the trace is most of the way to its own
 * asymptote, so that shared detector alone leaves the probe running to
 * (or very near) the 600s budget on every run, which is exactly the "fixed
 * 600s" behavior this generalization pass exists to fix.
 *
 * A probe does not need the same "genuinely flat" bar an identification
 * step does -- it only needs a GAIN ESTIMATE that has stopped moving, since
 * that estimate (not the raw trace) is all handle_probe_done_locked() ever
 * reads. probe_gain_converged_locked() re-fits pid_autotune_fit_fopdt() on
 * the trace-so-far every sample (same fit function, same cadence
 * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S as record_trace_sample(), same MIN_
 * STEPPING_SAMPLES_BEFORE_SETTLE_CHECK floor before it ever looks -- reusing
 * the existing detector's noise-floor discipline rather than inventing a
 * second one) and declares PHASE 1 done once consecutive re-fits agree
 * within AUTOTUNE_PROBE_GAIN_STABLE_FRAC for AUTOTUNE_PROBE_GAIN_STABLE_
 * DWELL samples running -- the same "one sample is noise, several in a row
 * is signal" dwell pattern this file already uses for the death-floor check
 * (AUTOTUNE_ELEMENT_DEATH_FLOOR_CONSECUTIVE_TICKS), not a new noise model.
 * ROBUSTNESS TO NOISE: a two-point FOPDT fit on a still-curving trace keeps
 * revising K sample to sample (the fit is still learning), so noise alone
 * cannot fake DWELL consecutive near-identical fits in a row -- an actually
 * converging trace's successive K estimates settle toward each other well
 * before the raw temperature trace itself goes flat, which is precisely why
 * this criterion can fire earlier than step_settle_check_locked()'s "trace
 * is flat" bar without being any less trustworthy: it is asking a narrower,
 * earlier-answerable question ("has the ESTIMATE stopped moving") instead of
 * "has the PLANT stopped moving". Checked in addition to (OR'd with, never
 * instead of) step_settle_check_locked(), so a fast/strong zone whose probe
 * genuinely goes flat before gain-stability triggers is unaffected. */
#define AUTOTUNE_PROBE_GAIN_STABLE_FRAC 0.03f     /* consecutive re-fits of K must agree within 3% */
#define AUTOTUNE_PROBE_GAIN_STABLE_DWELL 3u       /* that many samples running (30s at the 10s trace period) */

/* Default target = this fraction of the zone's configured max_temp_c, used
 * when the operator supplies no explicit target_c. Deliberately requires an
 * explicit target when max_temp_c == 0 (guard disabled, see
 * autotune_engine_run_to_target()) rather than inventing a fallback ceiling
 * of its own -- there is no "reasonable" absolute default across a kiln
 * range from a ~350C hobby kiln to a ~1300C industrial one. */
#define AUTOTUNE_ENGINE_TARGET_DEFAULT_FRACTION 0.75f

/* Minimum clearance required between a (given or defaulted) target_c and the
 * zone's max_temp_c ceiling, checked BEFORE any heating starts. Exists so a
 * target right at the ceiling doesn't hand the identification step a duty
 * that guard 5 (or guard 4's drift-near-ceiling check) is expected to trip
 * on as a matter of course -- the same "don't build a test to trip its own
 * guard" reasoning as AUTOTUNE_RELAY_SETPOINT_HEADROOM_C above, sized
 * smaller because this mode targets a temperature directly (not an
 * oscillation around one) so it needs less margin than the relay path's 50C. */
#define AUTOTUNE_ENGINE_TARGET_CEILING_MARGIN_C 5.0f

/* ---------------------------------------------------------------------------
 * Guard 1 relaxation for a step test (step_element_proven) -- REVISED after
 * review found the first version reused autotune_finalize_fit()'s FIT-TRUST threshold
 * (autotune_min_rise_c()) for an unrelated question ("is this element
 * alive"). Those thresholds do not agree: on the plant measured the night
 * this was written (K=41.7 degC/duty, tau=285s, baseline 30C, no ceiling ->
 * AUTOTUNE_MIN_RISE_NO_CEILING_C=40.0), guard 1 fires once REMAINING rise
 * drops below rate*tau/60 = 0.5*285/60 = 2.4C, i.e. at cumulative rise ~=
 * 41.7 - 2.4 = 39.3C -- BELOW the 40.0C fit-trust floor, so the old latch
 * never armed before guard 1 tripped: it reproduced the exact bench defect
 * it was written to fix, and only ever helped a run that was never going to
 * trip in the first place. A ceiling-scaled threshold is worse still: at
 * max_temp_c=1300 (a real high-fire kiln), the (B) fraction-of-headroom
 * threshold is 0.15*(1300-30) = 190.5C -- unreachable at any sane duty this
 * side of scorching the ware.
 *
 * "Element alive" is a DIFFERENT, much cheaper question than "is this fit
 * trustworthy", and gets its own threshold: a small ABSOLUTE rise (this is
 * not "enough signal to trust a K/tau/L fit", just "the plant visibly
 * responded to commanded heat, not noise"), combined with the SAME onset
 * detector step_settle_check_locked() already computes
 * (RESPONSE_ONSET_SLOPE_C_PER_S) so a couple of coincidental quantization
 * ticks cannot latch it. On the measured plant, a 3.0C rise at ANY duty > 0
 * arrives within tens of seconds of dead time ending (duty=1.0: solving
 * 41.7*(1-exp(-(t-L)/285))=3.0 gives t-L ~= 20.9s; duty=0.15 -- roughly
 * target mode's typical identify duty -- gives t-L ~= 141s), i.e. it engages
 * within the first STEPPING minutes, nowhere near the ~816s the guard 1 trip
 * actually happened at -- see test_guard1_relaxes_... in
 * test_autotune_engine_prestart.c for this driven through the real engine at
 * a REALISTIC ceiling (1300C) and at max_temp_c==0, not just the one
 * configuration (80C) the first version's test happened to make reachable. */
#define AUTOTUNE_ELEMENT_ALIVE_RISE_C 3.0f

/* Guard 2 (falling while heating) is structurally UNREACHABLE during a step
 * test: this file's own thermal_guard_input_t.setpoint_c construction pins
 * setpoint_c to the zone's ceiling (or raw_c + STEP_TEST_GUARD_HEADROOM_C
 * with none configured) for the whole run, so error = setpoint_c -
 * measurement_c stays large and `climbing` (thermal_guard.c, the 3C arrival
 * band) is true on every tick outside a sliver just under the ceiling --
 * where guard 5 has already fired. Relaxing guard 1's rise check therefore
 * silences the WHOLE progress-window family for the rest of the step, not
 * "guard 1 only" as the first version's comment claimed. Nothing else in
 * the guard suite covers "element dies partway through a proven-alive step":
 * guard 3 needs commanded_duty <= 0 (this is a heating step), guard 4 needs
 * abs_error <= 25C (never true against a ceiling setpoint), guard 7 needs
 * +/-0.05C for 600s (a genuinely falling reading moves faster than that),
 * and guard 8 is not wired for autotune at all (no peer_c/peer_ok passed).
 *
 * So this file does guard 2's job itself, directly on the trace it is
 * already recording: once step_element_proven has latched, s_at.
 * step_rise_running_max_c tracks the highest rise seen since STEPPING
 * started, and a drop of this many degrees below that running peak aborts
 * the run (autotune_escalate_and_abort(WRONG_DIRECTION, ...), the same trip reason
 * and per-zone-block/severity guard 2 itself would have used). Sized well
 * above sensor noise/quantization (0.1C trace quantum, a few tenths of real
 * MAX31856 noise) so a healthy plateau's dither never chatters this, while
 * staying small enough to catch a genuinely dying element well before it has
 * fallen back anywhere near baseline. */
#define AUTOTUNE_ELEMENT_DEATH_DROP_C 5.0f

/* Review round-3 finding 2: the absolute-floor death condition (added to
 * close blocker 3's 3.0-5.0C dead zone) used the SAME 3.0C as the latch,
 * with no hysteresis and no dwell. A zone whose probe asymptote sits just
 * above the floor -- K*0.15 in roughly 21-28 degC/duty is a K range this
 * file's own Blocker 4 rationale already calls "well within a real kiln's
 * plausible range" -- plateaus a few tenths above 3.0C, and ordinary
 * MAX31856 noise plus the 0.1C trace quantum dips a single reading under
 * it. That called autotune_escalate_and_abort(WRONG_DIRECTION, ...), which LATCHES
 * a per-zone block (relay_authority_set_zone_blocked()) -- not just an
 * aborted tune, a block that outlives the run.
 *
 * Fixed with a deadband (trip below 2.5C, i.e. AUTOTUNE_ELEMENT_ALIVE_
 * RISE_C minus this margin -- NOT the same 3.0C the latch itself used, so a
 * plateau sitting anywhere between 2.5 and 3.0C cannot trip merely by
 * dithering across the LATCH threshold) AND a dwell (the floor must read
 * true for this many CONSECUTIVE ticks, 1Hz, before it fires -- a single
 * noisy sample can no longer trip it, only a genuine sustained fall). Both
 * together: a healthy plateau at, say, 3.2C +/-0.15C noise dips to ~3.05C
 * at worst -- comfortably above 2.5C, so neither condition engages; a
 * genuinely dying element's reading keeps falling past 2.5C and stays
 * there, so both conditions engage within a few seconds of the real drop. */
#define AUTOTUNE_ELEMENT_DEATH_FLOOR_MARGIN_C 0.5f
#define AUTOTUNE_ELEMENT_DEATH_FLOOR_CONSECUTIVE_TICKS 5u

/* Guards 1/2's progress window is gated on commanded_duty >=
 * cfg.progress_duty_min, which defaults (thermal_guard.c's
 * PROGRESS_DUTY_MIN) to 0.5 -- a step test's own probe duty
 * (AUTOTUNE_ENGINE_PROBE_DUTY, 0.15) and target mode's typical identify duty
 * (often well under 0.5 too -- a 60C target on a K~41 zone computes duty
 * ~0.36) never reach that bar, so with the default left in place guard 1/2
 * are COMPLETELY INERT for the run's own actual duty, the whole time --
 * discovered in review, not by a bench trip, because nothing in this file's
 * own step_element_proven mechanism is duty-gated (it reads the trace
 * directly), so it silently covered up that the underlying thermal_guard
 * window is not seeing this duty at all.
 *
 * autotune_begin_run_locked() explicitly overrides progress_duty_min to this (any
 * commanded step duty > 0 arms guard 1/2) for every step-method run, probe
 * or identify, so the ordinary "rate_cfg C/min" rise requirement -- not just
 * this file's own alive/death checks -- covers a dead element from the very
 * first STEPPING tick, at whatever duty this run happens to be driving.
 *
 * autotune_engine_run_relay() applies the SAME override (name kept as-is --
 * "step test" here means "this file's own progress-window arming", not
 * literally AUTOTUNE_METHOD_STEP): a relay run's low branch (center - d,
 * 0.15 at the default d=0.35) is likewise below thermal_guard.c's stock 0.5
 * default, and once the guard input feeds want_duty (relay_law_tick()'s
 * pre-PWM branch value, see that construction's own comment) instead of the
 * post-PWM state, this override is what keeps guard 1/2's window armed
 * continuously across BOTH branches of the oscillation rather than degating
 * every time the law dips to its low branch. */
#define AUTOTUNE_PROGRESS_DUTY_MIN_FOR_STEP_TEST 0.01f

/* Absolute margin between target mode's requested target_c and what the
 * identification step's OWN fitted model says it actually landed on
 * (target_achieved_c, computed in autotune_finalize_fit()) before this file logs a
 * WARNING (not a refusal -- the fit itself is still valid and DONE, this is
 * purely an operator-visible flag). Exists because duty is computed from the
 * PROBE's baseline (handle_probe_done_locked()) while the identification
 * step re-baselines after only a 180s re-settle (AUTOTUNE_ENGINE_SETTLE_S)
 * from a zone that is still hot and cooling, not back at the probe's
 * baseline -- a one-directional bias toward a HIGHER re-settle baseline than
 * the probe's, which (duty held fixed) computes toward overshooting
 * target_c. Not corrected in this pass -- RECORDED instead, via this log
 * line and the target_achieved_c status field, so an operator can see the
 * actual landing point rather than trusting the requested one blindly. */
#define AUTOTUNE_TARGET_ACHIEVED_WARN_C 5.0f

/* Hard ceiling on total run duration, measured from autotune_begin_run_locked()'s
 * s_at.run_start_tick (set ONCE per run, never reset at a phase transition)
 * -- STEP method only. Exists because AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S
 * (4h) is a PER-PHASE backstop measured from s_at.phase_start_tick, which
 * DOES reset at every phase transition: target mode's worst case is
 * therefore 180s (settle) + 600s (probe) + 180s (re-settle) + 4h (identify)
 * ~= 4.27h, not 4h, with nothing capping the SUM. Computed from the same
 * per-phase constants so it tracks them automatically rather than needing a
 * second hand-picked number to stay in sync; plain duty-based runs (worst
 * case 180s + 4h ~= 4.05h) never approach it in practice -- it exists purely
 * as target mode's outer safety net, not a tighter budget for the plain
 * path. Relay method keeps its own two independent 4h phase budgets
 * (AUTOTUNE_RELAY_APPROACH_MAX_S / AUTOTUNE_RELAY_CYCLE_MAX_S, worst case
 * ~8h) untouched -- this check is gated to AUTOTUNE_METHOD_STEP only. */
#define AUTOTUNE_ENGINE_WHOLE_RUN_MAX_DURATION_S \
    (2u * AUTOTUNE_ENGINE_SETTLE_S + AUTOTUNE_ENGINE_PROBE_DURATION_S + AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S)

/* ---------------------------------------------------------------------------
 * Guard-threshold generalization off the measured plant (owner's explicit
 * ask: "use this device to help you create generalized algorithms", not
 * hand-tune every constant below to this one bench kiln).
 *
 * Seven of the degC constants above/below (AUTOTUNE_MIN_RISE_FLOOR_C,
 * AUTOTUNE_MIN_RISE_NO_CEILING_C, STEP_TEST_GUARD_HEADROOM_C, AUTOTUNE_
 * ELEMENT_ALIVE_RISE_C, AUTOTUNE_ELEMENT_DEATH_DROP_C, AUTOTUNE_ELEMENT_
 * DEATH_FLOOR_MARGIN_C, AUTOTUNE_TARGET_ACHIEVED_WARN_C) were each picked by
 * eyeballing a rise/drop/margin against ONE measured plant: the AUTOTUNE_
 * ENGINE_PROBE_DUTY/PROBE_DURATION_S comment above records K ~= 41.7
 * degC/duty, tau ~= 270s, measured on zone 0 the night this file's guard
 * suite was built. A zone with a much weaker element (low K -- a big kiln,
 * or a small one on a low-voltage element) never rises enough to satisfy an
 * "alive" threshold sized for a 41.7 K/duty plant; a much stronger one
 * (high K) reaches "death" thresholds sized for that plant on ordinary
 * noise. Every one of these seven is a temperature-RISE bar, so the natural
 * generalization is to scale each linearly with the CURRENT run's own rough
 * gain estimate (probe_k_rough, degC per unit duty, from PHASE 1's fit)
 * relative to the reference plant these constants were tuned against.
 *
 * autotune_scale_threshold_c() is the one place that arithmetic happens.
 * FALLBACK, EXPLICIT: probe_k_rough <= 0.0f (the probe was skipped -- a
 * plain autotune_engine_run(), not target mode -- or a target-mode run that
 * has not finished PHASE 1 yet, or a fresh board where the probe fit itself
 * failed) returns base_c UNCHANGED, exactly the old hand-tuned constant.
 * This is a multiplication, never a division BY probe_k_rough, so there is
 * no div-by-zero path regardless of what the probe measured -- a
 * pathological probe_k_rough (e.g. a fit that came back with a tiny
 * positive gain) only ever shrinks the threshold toward zero, it can never
 * blow it up or crash. */
#define AUTOTUNE_REFERENCE_K_C_PER_DUTY 41.7f
#define AUTOTUNE_SCALE_RATIO_MIN 0.25f /* A0a clamp of autotune_scale_threshold_c()'s ratio */
#define AUTOTUNE_SCALE_RATIO_MAX 4.0f


/* ---- threshold scaling (autotune_engine_guard.c) -- shared by the tick
 * loop (autotune_engine.c) and every fit-trust/alive/death threshold in
 * autotune_engine_step_identify.c. */
float autotune_scale_threshold_c(float base_c, float probe_k_rough);


/* One run's coupling-cell persist, gathered under s_at.lock by
 * autotune_finalize_fit() and written by bx_flash_worker after the lock is
 * given (see autotune_dispatch_coupling_persist()). */
typedef struct {
    uint8_t affected_zone[MAX31856_CHANNEL_COUNT];
    float   coeff[MAX31856_CHANNEL_COUNT];
    float   tau_s[MAX31856_CHANNEL_COUNT];
    float   dead_time_s[MAX31856_CHANNEL_COUNT];
    uint8_t count;
    uint8_t stepped_zone;
    uint8_t fail_count;
} coupling_persist_job_t;

/* E1 (AUTOTUNE_ALL_ZONES.md sec 3, "Per-zone runtime"): the heater, guard, element-proof, death-check, onset,
 * blocked-during-measure and relay-cycle fields of one tuned zone. s_at.zr[] is indexed by zone; today a run touches
 * only zr[s_at.zone_index] (AT_ZR()). Each member's comment below carries its semantics. */
typedef struct {
    heater_output_cfg_t heater_cfg;
    heater_output_state_t heater_state;
    thermal_guard_cfg_t guard_cfg;
    thermal_guard_state_t guard_state;
    /* AUDIT_CONTROL_EXECUTOR LOW-2: set when relay_authority blocked a heat request while STEPPING,
     * RELAY_APPROACH or RELAY_CYCLING -- the trace then has an unheated gap. Cleared in begin_run; a run that
     * finishes with it set is aborted, never offered for accept. */
    bool     blocked_during_measure;
    /* High-water mark of heater_state.cycle_count already handed to relay_cycles_add() -- mirrors
     * profile_executor.c's zone field of the same name, see the tick's own comment. */
    uint32_t cycles_reported;
    /* Latched true once this STEPPING phase's cumulative rise from baseline
     * has crossed AUTOTUNE_ELEMENT_ALIVE_RISE_C (a small ABSOLUTE alive
     * threshold -- NOT autotune_finalize_fit()'s much larger fit-trust threshold, see
     * that constant's own comment for why conflating the two was the first
     * version's defect) with a genuine onset already detected. STEP method
     * only; reset false at every SETTLING->STEPPING transition (both a
     * plain run's and target mode's probe->identify one), and also in
     * autotune_begin_run_locked() so it cannot survive into a new run's SETTLING
     * phase either. See thermal_guard_input_t::progress_rise_check_relaxed's
     * comment for what this relaxes and why. */
    bool     step_element_proven;
    /* Highest (actual_c - baseline_c) seen so far this STEPPING phase --
     * tracked regardless of step_element_proven so the running peak is
     * already correct the instant the element IS proven. Used only once
     * proven: AUTOTUNE_ELEMENT_DEATH_DROP_C below this peak aborts the run
     * (this file's own stand-in for guard 2, which cannot reach this case --
     * see that constant's comment). Reset with step_element_proven at every
     * SETTLING->STEPPING transition and in autotune_begin_run_locked(). */
    float    step_rise_running_max_c;
    /* Consecutive-tick counter for the death check's absolute floor (review
     * round-3 finding 2) -- counts 1Hz ticks with rise_c below AUTOTUNE_
     * ELEMENT_ALIVE_RISE_C - AUTOTUNE_ELEMENT_DEATH_FLOOR_MARGIN_C in a row;
     * reset to 0 the instant rise_c is back at/above that floor. Reset with
     * step_element_proven at every SETTLING->STEPPING transition and in
     * autotune_begin_run_locked(). */
    uint16_t step_below_death_floor_ticks;
    /* E3a: consecutive 1 Hz ticks the relative drop (running peak - rise) has been >= DEATH_DROP_C. The check fires
     * only after one full heater window of it, so PWM ripple (troughs shorter than a window) never trips it. */
    uint16_t step_death_drop_ticks;
    /* Response-onset anchor (item 5, 2026-09-02 review fix) -- see
     * PEAK_SLOPE_SEARCH_SAMPLES's own comment for why the peak-slope search
     * window is anchored to DETECTED onset rather than a fixed sample count
     * from the start of STEPPING. */
    bool     step_onset_seen;            /* true once a real (not noise) response has been detected */
    uint16_t step_onset_trace_count;     /* trace_count at the sample onset was first detected */
    /* E3b/E3f: the probe fit's tau / dead time and the reading rise over baseline when the probe ended; they feed the guard-3
     * post-probe settle floor (AUTOTUNE_OFF_SETTLE_CAP_S). Per zone, so a target run on zone 1 reads zone 1's. */
    float    probe_tau_s;
    float    probe_dead_time_s;
    float    probe_rise_c;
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
    uint32_t sz_sig;         /* HOTSAVE: single-zone run: the run zone's wiring + sensor signature at its start (autotune_sz_zone_sig); Accept refuses when it differs now */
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
    bool     az_erase_pending; /* a single-zone start replaced the stored result under s_at.lock; the engine tick erases the file outside the lock */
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
    uint8_t  probe_rise_over_count;  /* consecutive samples over the rise bound */
    bool     probe_ended_on_rise_bound;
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
    float    relay_setpoint_c;
    float    relay_d;
    float    relay_h;
    autotune_rule_t relay_rule;
    bool     relay_on;
    bool     relay_written_on; /* atrelayct: the relay state autotune_apply_relay() last wrote (0 when blocked, refused or failed); the single-zone CT evidence's previous-tick state */
    uint16_t relay_cycles_seen;
    relay_model_t relay;
    /* C2: what a relay Accept needs to also write a plant model. Per-tick sums close into a ring
     * of the last 4 whole cycles' mean temperature/duty at each on->off edge. */
    bool     relay_t0_captured;     /* first valid approach tick seen */
    float    relay_t0_c;            /* start temperature T0: the first valid approach reading */
    float    relay_amb_c;           /* cold-junction ambient at that tick (zero-duty reference if T0 is warm) */
    float    relay_sum_t, relay_sum_u;   /* per-tick sums over the open cycle: temperature, DELIVERED duty */
    uint32_t relay_sum_n;
    uint16_t relay_cycles_closed;   /* whole cycles closed so far (ring holds the last 4) */
    relay_cycle_means_t relay_ring; /* last 4 closed cycles, slot = closed % 4 (not oldest-first) */
    float    relay_cyc_start_s[4], relay_cyc_end_s[4]; /* each ring cycle's edge times (elapsed_s in the cycling phase) */
    float    relay_last_edge_s;     /* elapsed_s of the previous edge (0 = start of cycling) */
    bool     relay_cycle_held;      /* tcdrop M4: a held tick fell in the cycle in progress: at its closing edge the cycle is discarded (trace rewound, not counted) */
    uint8_t  tick_held_ch;          /* tcdrop H1: bit per thermocouple channel whose reading this tick is a held (last trusted) value */
    uint8_t  relay_cycles_discarded; /* tcdrop M4: relay cycles dropped because a reading was held during them (this run) */
    uint16_t relay_cyc_trace_start; /* trace_count at the cycle's opening edge */
    /* Delivered relay state per trace sample: heater-on ticks since the previous sample (normally 10 of
     * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S ticks). One byte a sample (1.4 KB) next to the trace, so the Fourier sums
     * at the measured Tu are EXACT over stored data; Tu is unknown until the run ends, so per-tick accumulation
     * at a running estimate would not be. */
    uint8_t  relay_u_on[AUTOTUNE_ENGINE_MAX_SAMPLES];
    uint16_t relay_u_acc, relay_u_n; /* on-ticks / valid ticks since the previous sample */
    bool     relay_model_ok;        /* relay_fopdt below is a usable model (saved by default only if !warm) */
    bool     relay_model_warm;      /* T0 >= AUTOTUNE_RELAY_MODEL_MAX_START_C: saved only with the override */
    fopdt_model_t relay_fopdt;
    char     relay_model_note[72];  /* why no model, or empty */

    TickType_t phase_start_tick;
    TickType_t last_sample_tick;
    TickType_t prev_tick;
    uint32_t   elapsed_s; /* time in the current phase, updated every tick */
    /* Set ONCE per run by autotune_begin_run_locked(), never touched at a phase
     * transition -- see AUTOTUNE_ENGINE_WHOLE_RUN_MAX_DURATION_S's own
     * comment for why phase_start_tick alone cannot bound a multi-phase
     * (settle/probe/settle/identify) target-mode run. */
    TickType_t run_start_tick;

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
    float readiness_start_c[MAX31856_CHANNEL_COUNT];
    bool  readiness_start_valid[MAX31856_CHANNEL_COUNT];
    bool  readiness_start_captured;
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

    /* STEPPING-only settle-detector state (A) -- reset at the SETTLING->
     * STEPPING transition, read/written only from autotune_engine_tick_
     * locked() while STEPPING. See SETTLE_RELATIVE_SLOPE_FRAC's comment for
     * what these drive. */
    float    step_peak_slope_c_per_s;    /* max |slope| seen so far this STEPPING phase (diagnostic only since A0b: settle uses the remaining rise) */
    float    step_noise_sigma_c;         /* A0b: TC noise sigma measured on the rest window before heat (0 = not measured); sizes the onset test and the spread limit */
    bool     step_settled;               /* true only if the detector genuinely fired -- see autotune_finalize_fit() */
    /* Review blocker 1 fix (lock-order deadlock): whether ANY other zone
     * has an active profile, as of the START of this tick -- computed by
     * task_entry() by calling any_other_zone_profile_active() BEFORE it
     * takes s_at.lock (see that function's own comment, and task_entry()'s,
     * for the documented lock-order invariant this preserves:
     * profile_executor.c's sweep_unowned_relays() takes s_exec.lock then
     * autotune_engine_is_active_on_zone() (s_at.lock) -- the reverse of
     * s_at.lock then s_exec.lock, which is exactly what calling
     * profile_executor_zone_is_active() from INSIDE autotune_engine_tick_
     * locked() -- i.e. while s_at.lock is already held -- would have done).
     * A single plain field, not a function parameter, because the tick
     * function has ~30 call sites in the host test suite and every one but
     * run_ticks()/task_entry() itself is unaffected by this value -- see
     * run_ticks()'s own comment for how tests keep it correct. Reset false
     * in autotune_begin_run_locked() so a new run never starts on a stale hint from
     * a previous one before task_entry() gets a chance to compute a fresh
     * one. */
    bool     other_zone_profile_active_hint;
    /* PHASE 1 (probe) self-termination -- see probe_gain_converged_locked()'s
     * own comment. probe_last_k_c_per_duty is the previous sample's re-fit
     * of the probe trace-so-far (0 = no prior estimate yet); probe_stable_
     * checks counts CONSECUTIVE samples whose fit moved by no more than
     * AUTOTUNE_PROBE_GAIN_STABLE_FRAC from the one before. Reset at every
     * SETTLING->STEPPING transition (both autotune_begin_run_locked()'s and
     * handle_probe_done_locked()'s rewind), same as step_onset_seen above --
     * a re-settle before the IDENTIFY phase must not inherit the PROBE
     * phase's convergence state. */
    float    probe_last_k_c_per_duty;
    uint16_t probe_stable_checks;
    /* Cold-junction reference captured at the SETTLING->STEPPING transition
     * (or AUTOTUNE_FALLBACK_AMBIENT_C if no cj reading was available) --
     * see autotune_finalize_fit()'s physical-plausibility check for why this, not
     * zone_baseline_c, is the right reference for "can this zone reach
     * max_temp_c at all". */
    float    step_ambient_c;
    /* A0a (AUTOTUNE_ALL_ZONES.md sec 1.2): slow-kiln tau estimator state and the target-mode 75%
     * checkpoint latch. Reset at every SETTLING->STEPPING transition (s_at lives in PSRAM). */
    slow_kiln_state_t slow_kiln;
    bool     step_checkpoint_done;

    fopdt_model_t    model;
    autotune_gains_t proposed_gains;
    float            predicted_max_ramp_c_per_hr;
    float            predicted_max_ramp_ambient_c_per_hr; /* see autotune_engine_status_t's own field of this name */

    autotune_coupling_matrix_t coupling;

    /* iter_tune_http.c's restore_commissioned race close (step-7 review,
     * 2026-09-23): the ONLY caller of autotune_engine_reserve_zone_for_
     * external_write()/autotune_engine_release_zone_for_external_write() is
     * that handler's check-then-set_pid-then-persist sequence, which used to
     * call autotune_engine_is_active_on_zone() once, release nothing, and
     * apply gains later with no interlock against an autotune run starting
     * on the same zone in between. Both accessors take/release s_at.lock
     * internally and never hold it across the caller's own zones_config_
     * set_pid()/NVS write -- the actual mutual exclusion is that autotune_
     * begin_run_locked() checks this flag at the same commit point (under
     * the same lock) it checks state_is_running(), so a reservation held by
     * the HTTP handler makes a concurrent autotune start refuse cleanly
     * instead of racing the restore's write. A single flag (not a per-zone
     * array) is correct today because both the reservation holder (iter_
     * tune_http.c, httpd single-worker, CLAUDE.md "httpd single worker,
     * static buffers by design") and the engine itself (one global instance,
     * one zone_index at a time) are each serialized to at most one live
     * user. */
    bool     external_write_reserved;
    uint8_t  external_write_reserved_zone;

    /* Flash-worker lock-inversion audit 2026-10-09 F2: autotune_finalize_fit()
     * runs under s_at.lock, and the UART autotune handlers (status, abort,
     * accept, start) take s_at.lock ON bx_flash_worker. So the coupling
     * persist it decides on is parked here, not dispatched, and task_entry()
     * dispatches it after giving the lock. Written and taken only under
     * s_at.lock. */
    bool                   pending_coupling_valid;
    coupling_persist_job_t pending_coupling;
} s_at_t;

extern s_at_t s_at;

/* The tested zone's runtime. Every single-zone code path goes through this one accessor. */
#define AT_ZR() (s_at.zr[s_at.zone_index])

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
uint32_t autotune_sz_zone_sig(uint8_t z);
bool az_cfg_matches(uint8_t tuned_mask, const uint32_t zhash[3]);
void az_erase_flush(void);
void az_persist_erase(void);
uint32_t at_ticks_to_s(TickType_t t);
uint32_t at_ticks_to_ms(TickType_t t);

/* ---- cross-zone-active hint + relay/abort plumbing (autotune_engine_
 * guard.c) -- see each definition's own doc comment for the lock-order and
 * single-funnel reasoning these exist to preserve. */
bool any_other_zone_profile_active(uint8_t zone_index);
void autotune_apply_relay(bool want_on);
/* Called just before a run would enter DONE: if heat was blocked during the measurement, sets ABORTED with a
 * reason and returns true (caller must return without setting DONE). Must be called with s_at.lock held. */
bool autotune_reject_if_blocked_during_measure(void);
bool autotune_reject_if_gains_refused(void); /* CL-02; s_at.lock held */
void force_relays_off(void);
void autotune_escalate_and_abort(thermal_guard_trip_t reason, const char *detail);
void clear_block_if_any(void);
void abort_locked(const char *reason);
autotune_sample_t *autotune_unpack_zone_trace(uint8_t zone, size_t count);
size_t autotune_compact_trace(autotune_sample_t *s, size_t n); /* tcdrop MED-2: drop sentinel rows, keep each row's time */

/* ---- coupling-matrix cross-gain persistence (autotune_engine_coupling.c) --
 * coupling_persist_job_t itself is declared above s_at_t (s_at carries the
 * pending one). autotune_finalize_fit() (autotune_engine_step_identify.c)
 * gathers every cell to write into s_at.pending_coupling under s_at.lock;
 * task_entry() takes it with autotune_take_pending_coupling_locked() and
 * hands it to bx_flash_worker with autotune_dispatch_coupling_persist()
 * AFTER giving s_at.lock -- see autotune_dispatch_coupling_persist()'s own
 * comment for the deadlock that ordering prevents, and
 * coupling_persist_job()'s for why a direct zones_config_set_coupling_cell()
 * call from task_entry()'s task is a hard panic, not just a bug. */
void coupling_persist_job(void *arg);
bool autotune_take_pending_coupling_locked(coupling_persist_job_t *out);
void autotune_dispatch_coupling_persist(coupling_persist_job_t *job);

/* ---- STEP method: settle/onset detection, the FOPDT fit and its guards,
 * target-mode probe handling (autotune_engine_step_identify.c) -- called
 * from the tick loop (autotune_engine.c). */
float autotune_step_guard_sanity_rate(float configured_rate_c_per_min, float step_duty);
/* A0a: target-mode overrun margin, max(10 C, 5% of the rise), and the STEP guard setpoint it implies. */
float autotune_target_margin_c(float rise_c);
float autotune_target_limit_c(float baseline_c, float target_c, float max_temp_c);
float autotune_guard_setpoint_c(float raw_c, float headroom_c);
/* A0a: slow-kiln phase budget / 3 (the stop threshold), the message abort, and the per-sample / per-tick checks. */
float autotune_slow_kiln_threshold_s(void);
void autotune_abort_slow_kiln_locked(float tau_s, bool fast_pole);
bool autotune_slow_kiln_check_locked(void);   /* per recorded STEPPING sample; true = aborted */
/* Lowest identify duty a STEP / target-mode tune accepts: below it a big kiln's slow mode is too weak against sensor
 * noise for the slow-kiln estimator to rule it out (docs/AUTOTUNE_ALL_ZONES.md, A0a settle gate). */
#define AUTOTUNE_STEP_MIN_DUTY 0.2f
bool autotune_engine_run_unfloored(uint8_t zone_index, float step_duty, autotune_rule_t rule, char *err_msg, size_t err_cap);
bool autotune_slow_kiln_hold_locked(void);          /* identify step must not settle/finalize yet */
bool autotune_slow_kiln_budget_refuse_locked(void); /* budget ended on a slow kiln; true = aborted */
bool autotune_target_overrun_check_locked(void); /* every tick; true = aborted */
void autotune_finalize_fit(void);
void handle_probe_done_locked(void);
void record_trace_sample(const float *raw_by_zone, const bool *ok_by_zone);
bool step_settle_check_locked(void);
float autotune_onset_slope_c_per_s(void);     /* A0b: onset threshold (4 sigma of the LS slope at the window used) */
uint32_t autotune_onset_window_samples(void); /* A0b: onset LS window, grows with the measured noise */
bool autotune_onset_detect_locked(void);      /* A0b: this sample is the response onset */
uint32_t autotune_phase_budget_s(void);        /* min(run cap, 5 tau_est) once the not-slow latch has fired */
bool autotune_settle_by_remaining_locked(void); /* A0b: settle by remaining rise (needs onset) */
bool autotune_rest_ready_locked(void);         /* A0b: SETTLING may end (window resolves the drift limit) */
void autotune_rest_measure_noise_locked(void); /* A0b: sets step_noise_sigma_c from the rest trace */
bool autotune_slow_kiln_lraw_check_locked(void); /* A0b: provisional L_raw stop; true = aborted */
bool probe_gain_converged_locked(void);
bool check_thermal_readiness_locked(const float *raw_by_zone, const bool *ok_by_zone, char *reason,
                                    size_t reason_cap);

/* ---- RELAY method (autotune_engine_relay.c) -- called from the tick loop
 * (autotune_engine.c). */
float relay_law_tick(bool sensor_ok, float meas_c, bool *edge_on_to_off);
void finalize_relay_fit(void);

/* ---- run setup, shared by every autotune_engine_run*() entry point
 * (autotune_engine.c; autotune_engine_run_relay() lives in
 * autotune_engine_relay.c and calls this too). */
bool autotune_begin_run_locked(uint8_t zone_index, char *err_msg, size_t err_cap);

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
    float    rl_climb_floor_s, rl_margin_c, rl_a; /* guard 1 climb-window floor; the T_test margin of the skip rule; half peak-to-peak of the last cycle */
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
