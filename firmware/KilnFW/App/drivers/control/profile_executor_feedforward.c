/* Cross-zone coupling wrappers, the identified-plant feedforward term, and
 * bumpless-transfer seeding -- split out of profile_executor.c (2026-09-01,
 * "files over 1500 lines should be broken up where it makes sense"). See
 * profile_executor_internal.h's own doc comment for the full three-way split
 * this is one piece of, and zone_coupling_solve.h for the actual Gaussian-
 * elimination/coupled-hold math these wrap -- that module was already
 * factored out for host-testability before this split. */

#include "profile_executor_internal.h"
#include "pid_range_model.h"

#include <math.h>
#include <string.h>

#include "esp_log.h"

#include "zones_config_accessors.h"

/* zones_config_get_ease_off_window_mult() and ZONE_EASE_OFF_WINDOW_MULT_DEFAULT come from zones_config_accessors.h above. */

/* The PID range cap is the highest temperature a zone can be set to (the Pico ceiling, CONFIG_PARAMS_ABS_MAX_TEMP_MAX_C, is 2500 C as well and may never be lower). */
/* (array-size form: this unit also builds in an MSVC host test without /std:c11) */
typedef char pid_range_max_equals_zone_max_check[((int)PID_RANGE_MODEL_MAX_C == (int)ZONE_MAX_TEMP_C_MAX) ? 1 : -1];

/* Terminal ease-off taper window, as a multiple of a zone's own identified
 * dead time -- see zone_taper_climb_rate()'s doc comment. Was a compile-time
 * #define (2.0f, per sim_calibration.md sec 5: the calibrated sim measured
 * 2.0x outperforming 1.0x on every zone's dwell-entry overshoot with linear
 * and cosine shapes statistically equivalent), now a runtime knob
 * (zones_cfg_t::ease_off_window_mult, ZONES_CFG_VERSION 15->16) so the 2.0x
 * sizing -- chosen against a simulator later found to undershoot dwell-entry
 * overshoot -- can be A/B tested on real hardware without a reflash between
 * arms. zone_taper_climb_rate() below reads the live value through
 * zones_config_get_ease_off_window_mult() every call rather than caching it,
 * so a config change taking effect mid-run (the whole point of an A/B swap
 * that must not require a reflash) is not a special case -- it is simply
 * what happens on the very next tick. */

/* ---- feedforward from the identified plant model (TODO.md 6A.2) ------------
 *
 *   u_ff = (T_sp - T_ambient)/K_dc + (dT_sp/dt)*tau/K_dc
 *
 * The first term is the duty the kiln needs just to HOLD the current setpoint
 * against its own losses; the second is the extra needed to CLIMB at the
 * commanded rate (energy going into the thermal mass rather than out through
 * the walls). With a plant whose dead time is tens of seconds, feedback alone
 * always trails a ramp by a roughly fixed offset -- the integrator can only
 * build that offset by first being wrong for long enough. Feedforward supplies
 * it from the model instead, and leaves the PID correcting only the model's
 * error, which is what puts the actual curve ON the desired curve.
 *
 * It is an INPUT to pid_update_terms(), never a bypass of it: the sum is
 * clamped there along with P+I+D, and every relay it can lead to still goes
 * through heater_output, the load cap, the guards and
 * relay_authority_zone_blocked() unchanged. Nothing here can command heat that
 * the rest of the tick would have refused. */

/* Reads zone zi's model out of zone config and decides whether it can be used
 * at all. Returns true if the verdict CHANGED (so callers can log an operator-
 * visible transition). The validation is deliberately total rather than
 * defensive-in-places: K_dc appears in a denominator in both terms, so a zero,
 * negative or non-finite model must turn feedforward OFF for the zone, not
 * produce an infinity that the clamp downstream would render as 100% duty --
 * a plausible-looking number arrived at by dividing by nothing. A negative
 * K_dc is likewise rejected rather than used: it asserts that adding duty
 * cools the kiln, which means the fit is wrong, not that the kiln is strange.
 * Must be called with s_exec.lock held. */
bool zone_load_model(uint8_t zi)
{
    zone_runtime_t *z = &s_exec.zones[zi];
    float k_dc = 0.0f, tau_s = 0.0f, dead_time_s = 0.0f;

    /* zones_http.h's contract: false means "cannot answer", and 0 in any of
     * the three outputs means "no model has been identified for this zone" --
     * the expected state of a zone that has never been autotuned, not an
     * error. Either way there is nothing to compute with. */
    /* zone_model_at() seam (docs/audits/high_temperature_transfer_analysis_
     * 2026-09-08.md item 2) -- passthrough to zones_config_get_model() today,
     * bit-identical; T_c is a placeholder for a future gain schedule and is
     * unused. z->actual_c is the closest thing to "the temperature this read
     * is happening at" available here. */
    bool have = zone_model_at(zi, z->actual_c, &k_dc, &tau_s, &dead_time_s) &&
                isfinite(k_dc) && isfinite(tau_s) && isfinite(dead_time_s) &&
                k_dc > 0.0f && tau_s > 0.0f && dead_time_s > 0.0f &&
                !s_exec.at_run; /* E3g (Q3): FF and coupling are off for an executor autotune run, on every reload too */

    bool was_enabled = z->ff_enabled;
    float stored[10] = {0};

    {
        uint8_t loss_src = ZONE_LOSS_SOURCE_NONE;
        float la = 0.0f, lb = 0.0f, lta = 0.0f, ltl = 0.0f, lth = 0.0f;
        const bool has_loss = have && zones_config_get_loss_model(zi, &loss_src, &la, &lb, &lta, &ltl, &lth) &&
                              loss_src != ZONE_LOSS_SOURCE_NONE;
        z->ff_loss_active = has_loss;
        if (have) {
            /* Change detection compares what is STORED, not the K evaluated at actual_c (see ff_stored). */
            float sk = 0.0f, st = 0.0f, sd = 0.0f, probe_k = 0.0f, probe_t = 0.0f, probe_d = 0.0f;
            (void)zone_model_at(zi, NAN, &sk, &st, &sd); /* NaN: the stored single-K triple */
            stored[0] = sk; stored[1] = st; stored[2] = sd;
            if (has_loss) {
                /* K at a fixed probe temperature moves with the fit temperature and the loss parameters. */
                (void)zone_model_at(zi, lth, &probe_k, &probe_t, &probe_d);
                stored[3] = probe_k; stored[4] = (float)loss_src; stored[5] = la; stored[6] = lb;
                stored[7] = lta; stored[8] = ltl; stored[9] = lth;
            }
        }
    }
    z->ff_enabled = have;
    z->ff_k_dc = have ? k_dc : 0.0f;
    z->ff_tau_s = have ? tau_s : 0.0f;
    z->ff_dead_time_s = have ? dead_time_s : 0.0f;
    const bool params_changed = memcmp(stored, z->ff_stored, sizeof(stored)) != 0;
    memcpy(z->ff_stored, stored, sizeof(stored));

    return (z->ff_enabled != was_enabled) || params_changed;
}

/* E3u: a zone with a persisted model runs with the model-derived PID range (pid_range_model.h, the formula the autotune result used), not the fixed
 * 25 C. Recomputed only when the setpoint or K moved; an invalid or missing model, or an autotune run's own override, keeps what is set. */
static void zone_refresh_pid_range(zone_runtime_t *z, float setpoint_c)
{
    if (s_exec.at_run || z->range_pinned) return;
    z->pid_cfg.keep_integral = !z->ff_enabled; /* INTBAND: every call, not only when the range inputs changed (pid_cfg is rebuilt at each start, the range cache is zeroed with the zones) */
    const float k_e = z->ff_enabled ? z->ff_k_dc : -1.0f, t_e = z->ff_enabled ? z->ff_tau_s : -1.0f, l_e = z->ff_enabled ? z->ff_dead_time_s : -1.0f;
    const float win_ms = (float)z->heater_cfg.window_ms;
    if (z->range_sp_c == setpoint_c && z->range_k_dc == k_e && z->range_tau_s == t_e && z->range_l_s == l_e && z->range_win_ms == win_ms && z->pid_cfg.pid_range_c == z->range_out_c) return; /* unchanged, nothing overwrote it */
    z->range_sp_c = setpoint_c;
    z->range_k_dc = k_e, z->range_tau_s = t_e, z->range_l_s = l_e, z->range_win_ms = win_ms;
    if (z->ff_enabled) {
        const float u = pid_range_hold_duty(z->ff_k_dc, setpoint_c, s_exec.ambient_c);
        z->pid_cfg.pid_range_c = pid_range_from_model(z->ff_k_dc, z->ff_tau_s, z->ff_dead_time_s, (float)z->heater_cfg.window_ms / 1000.0f, u);
    } else {
        z->pid_cfg.pid_range_c = PID_FUNCTIONAL_RANGE_C;
    }
    z->range_out_c = z->pid_cfg.pid_range_c;
}

/* C3: gain and time constant at the commanded setpoint for a zone with a loss model. The model cached by
 * zone_load_model() was read at the temperature the run started from (or a config reload); the hold duty the
 * feedforward needs is the one AT the setpoint, which on a two-term loss model is not the same effective K.
 * A result the same validity test as zone_load_model()'s rejects leaves the cached values in place. */
void zone_refresh_ff_model_at(uint8_t zi, float setpoint_c)
{
    zone_runtime_t *z = &s_exec.zones[zi];
    if (!z->ff_loss_active) {
        zone_refresh_pid_range(z, setpoint_c);
        return;
    }
    float k_dc = 0.0f, tau_s = 0.0f, dead_time_s = 0.0f;
    if (zone_model_at(zi, setpoint_c, &k_dc, &tau_s, &dead_time_s) && isfinite(k_dc) && isfinite(tau_s) &&
        k_dc > 0.0f && tau_s > 0.0f) {
        z->ff_k_dc = k_dc;
        z->ff_tau_s = tau_s;
    }
    zone_refresh_pid_range(z, setpoint_c);
}

/* Cross-zone coupling/feedforward math (Gaussian elimination, the coupled
 * steady-state hold solve, the neighbour-side low-pass filter tick, and the
 * neighbour-qualification predicate) now lives in zone_coupling_solve.c/.h --
 * split out for host-testability the same way dashboard_json.c and
 * zones_config_json.c were (see zone_coupling_solve.h's own doc comment for
 * why). The four thin wrappers below exist only because that module's
 * functions take plain scalars/a small zone_coupling_neighbor_t array
 * instead of this file's private zone_runtime_t* -- every call site below
 * this point keeps calling coupling_filter_tick()/
 * zone_qualifies_as_coupling_neighbor()/count_qualifying_coupling_neighbors()/
 * solve_hold_for_zone() by the same names and signatures as before the
 * split; only where these four are DEFINED changed. The cache and
 * membership-signature arrays (s_coupling_hold_cache[]/
 * s_coupling_prev_membership_sig[]) stay right here, unchanged, and are
 * threaded into zone_coupling_solve_hold() by reference to this zi's own
 * slot -- see that function's doc comment. */

void coupling_filter_tick(zone_runtime_t *zn, bool actual_valid_now, float dt_s)
{
    zone_coupling_filter_tick(&zn->coupling_filtered_c, &zn->coupling_filter_init, zn->actual_c,
                              actual_valid_now, zn->pid_cfg.d_filter_tau_s, dt_s);
}

static bool zone_qualifies_as_coupling_neighbor(const zone_runtime_t *zn)
{
    return zone_coupling_qualifies_as_neighbor(zn->active, zn->actual_valid, zn->actual_c, zn->ff_enabled,
                                               zn->ff_k_dc, zn->control_mode, zn->faulted, zn->heat_blocked);
}

/* Builds the per-zone {qualifies, ff_k_dc} array zone_coupling_solve.c's
 * neighbour-facing functions take, straight from s_exec.zones[] -- every
 * OTHER zone's own fields are always read from s_exec.zones[], both before
 * and after this split (see solve_hold_for_zone()'s wrapper below for the
 * one exception: zi's OWN entry, which callers pass separately since `z` is
 * not guaranteed to BE s_exec.zones[zi]). Must be called with s_exec.lock
 * held (reads s_exec.zones[]). */
static void build_coupling_neighbor_array(zone_coupling_neighbor_t out[MAX31856_CHANNEL_COUNT])
{
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
        out[j].qualifies = zone_qualifies_as_coupling_neighbor(&s_exec.zones[j]);
        out[j].ff_k_dc = s_exec.zones[j].ff_k_dc;
        out[j].ff_tau_s = s_exec.zones[j].ff_tau_s;
    }
}

uint8_t count_qualifying_coupling_neighbors(uint8_t zi)
{
    zone_coupling_neighbor_t zones[MAX31856_CHANNEL_COUNT];
    build_coupling_neighbor_array(zones);
    return zone_coupling_count_qualifying_neighbors(zi, zones, MAX31856_CHANNEL_COUNT);
}

static zone_coupling_hold_cache_t s_coupling_hold_cache[MAX31856_CHANNEL_COUNT];
static uint16_t s_coupling_prev_membership_sig[MAX31856_CHANNEL_COUNT];

/* PID_EXPANSION_PLAN.md sec 3.2 ("the solver switch itself"), resolved
 * 2026-09-09 by docs/audits/dc_gain_factor_of_ten_2026-09-09.md sec 4:
 * whether the coupled hold/climb solve uses the coupling matrix's own
 * measured diagonal cell (coupling_diag_k_dc) rather than the separately
 * step-identified ff_k_dc.
 *
 * NOW TRUE, and it is no longer the load-bearing decision it was. `false`
 * used to mean "keep the hybrid": every diagonal came from the single-zone
 * FOPDT step test while every off-diagonal came from the coupling
 * identification, so the assembled matrix described no single experiment.
 * On this bench's own adopted data that mixture solves the observed 70 degC
 * three-zone hold as u = [0.076, -0.118, 2.085] (2-norm condition 14.19) --
 * a negative duty and one at twice full scale -- against [0.207, 0.523,
 * 1.027] (condition 4.64) for the column-consistent matrix. It is a strong
 * candidate cause of the ff_hold infeasibility documented above roughly
 * ambient+38 degC.
 *
 * The durable fix is NOT this constant: it is
 * coupling_column_provenance_ok() in zone_coupling_solve.c, which REFUSES to
 * assemble a half-populated matrix at all (returning
 * COUPLING_SOLVE_FALLBACK_MIXED_PROVENANCE and the untouched uncoupled
 * diagonal feedforward) instead of quietly completing one experiment's
 * column with another's number. `false` here is one of the states that
 * guard refuses whenever measured off-diagonals exist, so setting this
 * constant back to false does not restore the old mixed matrix -- it
 * disables the coupled solve outright. Which is the point: there is no
 * configuration in which the two halves can be silently combined again.
 *
 * 2026-09-10: this constant moved to zone_coupling_solve.h/.c as
 * zone_coupling_use_measured_diag_k_dc() (opus review round 2, defect B) so
 * safety_cfg_http.c's S8 rate-guard estimator reads the SAME flag instead of
 * having no way to see it at all -- call sites below now call that function
 * directly rather than reading a local static. */

static uint16_t s_hold_sig_diff; /* L7: the signature bits the last solve_hold_for_zone() changed (shield: which zone caused the edge) */
static uint16_t s_climb_sig_diff;

static float solve_hold_for_zone(const zone_runtime_t *z, uint8_t zi, float setpoint_c, float ambient_c,
                                  bool *out_used_matrix, bool *out_infeasible,
                                  coupling_solve_reason_t *out_reason, bool *out_membership_changed)
{
    zone_coupling_neighbor_t zones[MAX31856_CHANNEL_COUNT];
    build_coupling_neighbor_array(zones);
    bool z_qualifies = zone_qualifies_as_coupling_neighbor(z);
    zone_coupling_hold_cache_t *cache_row = (zi < MAX31856_CHANNEL_COUNT) ? &s_coupling_hold_cache[zi] : &s_coupling_hold_cache[0];
    uint16_t *prev_sig = (zi < MAX31856_CHANNEL_COUNT) ? &s_coupling_prev_membership_sig[zi] : &s_coupling_prev_membership_sig[0];
    /* WP6a: one setpoint per zone -- a neighbour is solved at its own (trimmed) setpoint. setpoint_c is the caller's own
     * (zi's); another zone's is that less zi's applied trim plus its own, i.e. the same base, its own trim. */
    float sp[MAX31856_CHANNEL_COUNT];
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
        /* Deliberately the caller's base plus the neighbour's trim, NOT a capped neighbour's own effective_target_c. */
        sp[j] = (j == zi) ? setpoint_c : setpoint_c - z->trim_applied_c + s_exec.zones[j].trim_applied_c;
    }
    const uint16_t sig_before = *prev_sig;
    const float r = zone_coupling_solve_hold_sp(z_qualifies, z->ff_k_dc, zi, zone_coupling_use_measured_diag_k_dc(), zones,
                                    MAX31856_CHANNEL_COUNT, sp,
                                    ambient_c, out_used_matrix, out_infeasible, out_reason,
                                    out_membership_changed, cache_row, prev_sig);
    s_hold_sig_diff = (uint16_t)(sig_before ^ *prev_sig);
    return r;
}

/* Climb-term counterpart of solve_hold_for_zone() above -- own cache/
 * membership-signature storage (zone_coupling_climb_cache_t's b[] differs in
 * shape from the hold cache's scalar b, so they cannot share a slot), same
 * wrapping pattern otherwise. See zone_feedforward()'s call site for why the
 * climb term's own out_membership_changed is not surfaced as a second
 * zone_runtime_t field -- the qualifying-neighbour criteria are identical to
 * the hold term's, so it is always the same tick's edge. */
static zone_coupling_climb_cache_t s_coupling_climb_cache[MAX31856_CHANNEL_COUNT];
static uint16_t s_coupling_climb_prev_membership_sig[MAX31856_CHANNEL_COUNT];

static float solve_climb_for_zone(const zone_runtime_t *z, uint8_t zi, float rate_c_per_s,
                                   bool *out_used_matrix, bool *out_infeasible,
                                   coupling_solve_reason_t *out_reason, bool *out_membership_changed)
{
    zone_coupling_neighbor_t zones[MAX31856_CHANNEL_COUNT];
    build_coupling_neighbor_array(zones);
    bool z_qualifies = zone_qualifies_as_coupling_neighbor(z);
    zone_coupling_climb_cache_t *cache_row = (zi < MAX31856_CHANNEL_COUNT) ? &s_coupling_climb_cache[zi] : &s_coupling_climb_cache[0];
    uint16_t *prev_sig = (zi < MAX31856_CHANNEL_COUNT) ? &s_coupling_climb_prev_membership_sig[zi] : &s_coupling_climb_prev_membership_sig[0];
    const uint16_t sig_before = *prev_sig;
    const float r = zone_coupling_solve_climb(z_qualifies, z->ff_k_dc, z->ff_tau_s, zi, zone_coupling_use_measured_diag_k_dc(),
                                     zones, MAX31856_CHANNEL_COUNT,
                                     rate_c_per_s, out_used_matrix, out_infeasible, out_reason,
                                     out_membership_changed, cache_row, prev_sig);
    s_climb_sig_diff = (uint16_t)(sig_before ^ *prev_sig);
    return r;
}


/* Terminal ease-off (PID_EXPANSION_PLAN.md sec 3.1). Tapers the FEEDFORWARD's
 * rate input toward zero as the ramp approaches its segment's own target --
 * `s_exec.target_c`/the setpoint schedule itself is NEVER touched here, only
 * the number this zone's zone_feedforward() call is handed as rate_c_per_s.
 * That is deliberate, not incidental: because the schedule that advances
 * target_c is computed elsewhere (profile_executor.c's segment-stepping
 * block) and this function cannot see or change it, a taper bug here can, at
 * worst, under-supply the climb feedforward near the end of a ramp -- the
 * PID's own P/I terms still chase the untapered target_c and correct the
 * shortfall like any other tracking error. It cannot turn into a stall: the
 * segment still reaches c1 on the untouched wall-clock schedule regardless
 * of what this returns.
 *
 * Validated in sim_calibration.md sec 5 (calibrated_sim.py, correct-rate
 * core): window_mult=2.0 * the zone's own identified dead time, taper keyed
 * to wall-clock time remaining in the ramp (distance / rate, matching the
 * segment's own constant-rate schedule) roughly halves seg0-dwell RMS
 * overshoot on z0/z1 for a 0.02-0.08C ramp-window cost, comparable to the
 * calibrated sim's own ~1C residual-vs-hardware noise floor. The sim found
 * linear and cosine shapes statistically equivalent at this window; linear
 * is kept here (one fewer transcendental per tick, easier to host-test
 * exactly).
 *
 * Per-zone, off the zone's OWN ff_dead_time_s -- never a hand constant tuned
 * to this kiln -- so a short-dead-time zone (z2 here) eases later and over a
 * shorter absolute window than a long-dead-time zone (z0). A zone with no
 * identified dead time (never autotuned) gets rate_c_per_s back unchanged:
 * there is no real per-zone window to size the taper from, and fabricating
 * one would be exactly the kind of hand constant this is required not to be.
 *
 * rate_c_per_s == 0 (dwelling, a step segment, or a ramp-lock stall -- see
 * this function's callers for the dwelling/nonzero-rate gate) returns 0
 * unconditionally: multiplying zero by any taper factor is still zero, but
 * skipping the division avoids a 0/0 on a segment with zero distance left. */
float zone_taper_climb_rate(const zone_runtime_t *z, uint8_t zi, float target_c, float rate_c_per_s,
                            float segment_target_c)
{
    if (rate_c_per_s == 0.0f) return 0.0f;
    if (!(z->ff_dead_time_s > 0.0f)) return rate_c_per_s;

    float dist_c = fabsf(segment_target_c - target_c);
    float dist_s = dist_c / fabsf(rate_c_per_s);
    /* Runtime, PER-ZONE multiplier (ZONES_CFG_VERSION 16->17) -- see this
     * file's top-of-file comment on why this reads through the accessor
     * every call rather than caching it, and zones_config_get_ease_off_
     * window_mult()'s own comment for why it always returns a legal,
     * safe-to-multiply-by value even against a zeroed/unconfigured
     * zones_cfg_t. Zone `zi`'s own value only -- this is what makes a
     * z0-only override possible without touching z1/z2's. */
    float mult = ZONE_EASE_OFF_WINDOW_MULT_DEFAULT;
    zones_config_get_ease_off_window_mult(zi, &mult);
    float window_s = mult * z->ff_dead_time_s;

    if (dist_s >= window_s) return rate_c_per_s;
    if (dist_s <= 0.0f) return 0.0f;

    float f = dist_s / window_s; /* linear taper, x in (0,1) */
    return rate_c_per_s * f;
}

/* MED-3: the end point of the climb the terminal ease-off aims at. While ramping in the trim segment the zone's own setpoint ends at the
 * segment target PLUS its applied trim (an odd zone's trim grows in the ramp), so the taper distance is measured to that; every other case
 * (no trim applied, other segments, dwelling) is exactly seg->target_c. */
float zone_taper_segment_target_c(const zone_runtime_t *z, const profile_segment_t *seg)
{
    if (s_exec.profile.trim_seg == s_exec.segment_index && !s_exec.dwelling) return seg->target_c + z->trim_applied_c;
    return seg->target_c;
}

/* The feedforward duty for one zone, already clamped to [0,1]. Returns exactly
 * 0.0f -- i.e. the behaviour of every firing before this existed -- for a zone
 * with no usable model.
 *
 * The SUM is clamped, not each term: on a cooling ramp the second term is
 * legitimately negative and is supposed to reduce the hold duty below what a
 * steady hold would need. Clamping the terms separately would throw that away
 * and hold the kiln up through a controlled cool.
 *
 * out_hold (optional, NULL-able): the steady-state HOLD-only portion of the
 * returned total -- everything EXCEPT the climb/ramp term, i.e. `hold` plus
 * the Phase-3b cross-zone coupling correction below (that correction is a
 * steady-state term, not a rate term -- see its own comment). Deliberately
 * NOT independently clamped to [0,1]: only the joint hold+climb sum is
 * clamped (matching this function's own return value), so a caller reading
 * *out_hold directly can see a value >1.0 or <0.0 when the joint sum needed
 * clamping -- e.g. a cooling ramp where hold alone exceeds 1.0 but
 * hold+climb does not. This is the 2026-08-31 "hold-only integral floor" fix
 * (pid.c's floor is -ff_hold, not -ff_u, so it never cancels the climb
 * term) -- see pid.h's top-of-file doc comment for the full rationale. */
float zone_feedforward(const zone_runtime_t *z, uint8_t zi, float setpoint_c, float rate_c_per_s,
                              float *out_hold)
{
    if (!z->ff_enabled) {
        if (out_hold) *out_hold = 0.0f;
        return 0.0f;
    }
    bool hold_used_matrix = false, hold_infeasible = false, hold_membership_changed = false;
    coupling_solve_reason_t hold_reason = COUPLING_SOLVE_OK;
    float hold = solve_hold_for_zone(z, zi, setpoint_c, s_exec.ambient_c, &hold_used_matrix, &hold_infeasible,
                                     &hold_reason, &hold_membership_changed);

    /* Climb term: was `(rate_c_per_s * z->ff_tau_s) / z->ff_k_dc`, the same
     * per-zone-as-though-it-heated-alone formula the hold term used before
     * TODO.md/PID_EXPANSION_PLAN.md's coupled-hold fix -- see
     * zone_coupling_solve_climb()'s doc comment (zone_coupling_solve.h) for
     * the coupled derivation. Own diagnostics/degrade path, mirroring the
     * hold term's, deliberately not sharing hold's out_membership_changed:
     * the two solves share the same qualifying-neighbour criteria, so a
     * membership edge on this tick is always caught by hold_membership_changed
     * already and does not need a second reseed trigger here. */
    bool climb_used_matrix = false, climb_infeasible = false, climb_membership_changed = false;
    coupling_solve_reason_t climb_reason = COUPLING_SOLVE_OK;
    float climb = solve_climb_for_zone(z, zi, rate_c_per_s, &climb_used_matrix, &climb_infeasible,
                                       &climb_reason, &climb_membership_changed);
    /* hold_total accumulates `hold` plus the Phase-3b cross-zone coupling
     * correction below -- everything that belongs on the floor's hold side,
     * never climb. `u_ff` (climb included) is still what gets clamped and
     * returned; hold_total is what *out_hold reports, unclamped. */
    float hold_total = hold;

    /* Diagnostics written to s_exec.zones[zi], not through `z` -- z is const
     * here, and (see solve_hold_for_zone()'s doc comment) is not guaranteed
     * to BE s_exec.zones[zi] in the first place, only its production-code
     * value. s_exec.zones[zi] is always the real per-zone runtime record
     * that profile_executor_get_status() reports off-board (Opus review,
     * blocker 3: wired through get_status()/dashboard_http.c's JSON, the
     * same path heat_blocked already uses -- this comment's claim is now
     * actually true, not aspirational). Logged once per TRANSITION only
     * (apply_relay()'s own heat_blocked logging uses the same discipline) --
     * this runs every tick. ff_membership_changed is read (and cleared by
     * being re-derived) every tick by pid_family_zone_tick() immediately
     * after this call, to decide whether to re-seed -- see that call site. */
    if (zi < MAX31856_CHANNEL_COUNT) {
        s_exec.zones[zi].ff_hold_used_matrix = hold_used_matrix;
        s_exec.zones[zi].ff_hold_infeasible = hold_infeasible;
        s_exec.zones[zi].ff_hold_reason = (uint8_t)hold_reason;
        s_exec.zones[zi].ff_climb_used_matrix = climb_used_matrix;
        s_exec.zones[zi].ff_climb_infeasible = climb_infeasible;
        s_exec.zones[zi].ff_climb_reason = (uint8_t)climb_reason;
        s_exec.zones[zi].ff_membership_changed = hold_membership_changed || climb_membership_changed;
        s_exec.zones[zi].ff_membership_diff = (uint16_t)((hold_membership_changed ? s_hold_sig_diff : 0u) | (climb_membership_changed ? s_climb_sig_diff : 0u));
        static bool s_fallback_active[MAX31856_CHANNEL_COUNT];
        static bool s_infeasible_active[MAX31856_CHANNEL_COUNT];
        bool fell_back = !hold_used_matrix;
        if (fell_back != s_fallback_active[zi]) {
            s_fallback_active[zi] = fell_back;
            if (fell_back) {
                ESP_LOGW(PE_TAG, "zone %u coupled feedforward hold fell back to the legacy per-zone "
                              "diagonal (unqualified zone, no qualifying coupled neighbours, or a "
                              "singular/ill-conditioned coupling matrix)",
                         zi);
            } else {
                ESP_LOGI(PE_TAG, "zone %u coupled feedforward hold resumed using the solved coupling matrix", zi);
            }
        }
        if (hold_infeasible != s_infeasible_active[zi]) {
            s_infeasible_active[zi] = hold_infeasible;
            if (hold_infeasible) {
                ESP_LOGW(PE_TAG, "zone %u coupled feedforward solve required clamping a zone's duty to "
                              "[0,1] -- the commanded setpoint combination is not achievable as specified",
                         zi);
            } else {
                ESP_LOGI(PE_TAG, "zone %u coupled feedforward solve back within [0,1] without clamping", zi);
            }
        }

        /* Opus review round 3, item 3: the membership-transition reseed
         * (pid_family_zone_tick(), on hold_membership_changed) makes a
         * chattering membership a SAFE failure mode (a sustained FF+P
         * offset while the integrator effectively stops correcting,
         * instead of a repeated 6-10 point duty step) but it is a silent
         * one -- heat_blocked alone is refreshed every tick by
         * apply_relay(), so a flapping interlock can drive
         * seed_bumpless_with_ff() every single tick with nothing to notice
         * it happening. Counted here (once per genuine membership change,
         * the same edge the reseed itself reacts to) and surfaced in status
         * (get_status()/dashboard_http.c's JSON, same path as the flags
         * just above) so a chattering membership is visible off-board
         * rather than only inferable from a sustained control-error offset
         * nobody thought to attribute to this. Logged at a RATE-LIMITED
         * cadence, not once per occurrence -- the first change (every
         * commissioned kiln sees a few of these across a run, e.g. autotune
         * finishing on a neighbour) and then every 10th after that, so a
         * genuinely chattering interlock produces a growing but bounded
         * trickle of log lines instead of flooding the UART bridge the way
         * this file's own LOG_PRESTART_ONCE doc comment describes that
         * queue dropping lines under. */
        if (hold_membership_changed) {
            s_exec.zones[zi].ff_membership_change_count++;
            uint32_t count = s_exec.zones[zi].ff_membership_change_count;
            if (count == 1 || count % 10 == 0) {
                ESP_LOGW(PE_TAG, "zone %u coupled feedforward membership changed (count=%lu this run) -- "
                              "PID integral re-seeded to hold commanded duty steady; a fast-growing "
                              "count means a flapping interlock/coupled-neighbour state is leaving "
                              "integral action effectively off for this zone",
                         zi, (unsigned long)count);
            }
        }
    }

    /* PID_EXPANSION_PLAN.md section 2c / Phase 3b: additive cross-zone
     * coupling contribution, added here so it stays inside the isfinite/
     * clamp below rather than escaping it.
     *
     * coupling_coeff[j] (zones_http.h) is zone zi's measured steady-state
     * response in raw degC PER UNIT DUTY AT ZONE j'S HEATER -- the exact
     * same convention as ff_k_dc/model_k_dc, deliberately not a
     * dimensionless ratio. That means a plain `-c_ij*(T_j-sp_j)` is not a
     * duty: it mixes (degC_i/duty_j) with degC_j into degC_i*degC_j/duty_j,
     * which silently rescales the whole term by whatever K_dc happens to be.
     * The dimensionally correct form is the standard measured-disturbance
     * feedforward [W6]/[10]:
     *
     *     u_ff_d = -(Gd / Gu) * d
     *
     * with the manipulated-variable gain Gu = this zone's own
     * d(T_i)/d(duty_i) = z->ff_k_dc, and the disturbance gain Gd =
     * d(T_i)/d(T_j) -- a dimensionless degC_i-per-degC_j ratio, NOT
     * coupling_coeff[j] itself. Gd is recovered by dividing coupling_coeff[j]
     * (degC_i per duty_j) by neighbour j's OWN steady-state gain k_dc_j
     * (degC_j per duty_j); the duty_j unit cancels, leaving degC_i/degC_j:
     *
     *     Gd_ij = coupling_coeff[j] / k_dc_j
     *     term  = -(Gd_ij / z->ff_k_dc) * (T_j - setpoint_j)
     *           = -(coupling_coeff[j] / (k_dc_j * z->ff_k_dc)) * (T_j - setpoint_j)
     *
     * A neighbour running hot (T_j > setpoint_j) subtracts duty from this
     * zone; a neighbour running cold adds it; a neighbour on target changes
     * nothing. The zone-wide setpoint is shared (s_exec.target_c, see its
     * own doc comment), so neighbour j's setpoint is the very same
     * setpoint_c already passed in for zone zi -- no separate lookup needed.
     *
     * Skipped, contributing exactly 0 and never NaN: the diagonal (j==zi),
     * any coupling_coeff[j] that is 0/non-finite (0 is coupling_coeff's own
     * "unmeasured" default -- with every row 0 this loop changes nothing,
     * which is finding 1/the required zero-coefficient parity), any
     * neighbour with no identified k_dc_j of its own (Gd_ij is not
     * computable without it, so "no model for that neighbour" degrades to
     * the same "contribute 0" default as "no coupling measured"), and any
     * neighbour zone_qualifies_as_coupling_neighbor() rejects -- inactive,
     * no valid reading, not currently under PID-family closed-loop control
     * on this shared setpoint, faulted, or blocked by
     * relay_authority_zone_blocked(). That last group is a post-review
     * fix (was just active/reading-valid before): a neighbour sitting at
     * ZONE_CONTROL_MODE_OFF or authority-blocked can be arbitrarily far
     * from setpoint for reasons that have nothing to do with its own
     * heater, so attributing that gap to "this zone's duty is doing
     * something" was simply wrong -- see zone_qualifies_as_coupling_neighbor()'s
     * doc comment for the concrete failure this was producing. The
     * deviation itself is also low-pass filtered and bounded before it's
     * scaled -- see the two comments inside the loop below. */
    /* ROADMAP.md M15 B4: the coupling correction folded into hold_total
     * below, broken out into its own accumulator purely for reporting --
     * mirrors hold_total's own accumulation term-for-term, never read by
     * anything that affects control. */
    float coupling_correction = 0.0f;
    float coupling_row[MAX31856_CHANNEL_COUNT];
    /* coupling_at() seam -- see zone_model_at()'s own comment just above in
     * this file; passthrough to zones_config_get_coupling() today, T_c
     * unused. */
    if (coupling_at(zi, s_exec.zones[zi].actual_c, coupling_row)) {
        for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
            if (j == zi) continue;
            float c_ij = coupling_row[j];
            if (!isfinite(c_ij) || c_ij == 0.0f) continue;
            const zone_runtime_t *zn = &s_exec.zones[j];
            if (!zone_qualifies_as_coupling_neighbor(zn)) continue;
            float gd_ij = c_ij / zn->ff_k_dc;

            /* Neighbour deviation: the LOW-PASS FILTERED reading (see the
             * coupling_filtered_c update site), not the raw one -- finding
             * 3, keeps thermocouple noise out of this zone's duty. Bounded
             * to +/- zn->pid_cfg.pid_range_c (finding 2) before it is
             * scaled: that is the exact threshold pid.c itself already uses
             * to decide a zone's error is too large for the linear PID/FF
             * model to mean anything (pid_range_c gate in
             * pid_update_terms(), full on/off outside it) -- reusing it
             * here means a deviation this term is allowed to react to
             * linearly is never larger than one pid.c itself would still
             * be doing linear control on. Without this a neighbour idle at
             * OFF used to pass everything else and reach a 600C deviation
             * (the reviewer's scenario) uncapped; with a genuinely
             * qualifying neighbour (PID family, not faulted, not blocked)
             * a multi-hundred-degree gap should not occur in the first
             * place, so this bound is a backstop against a bad reading or
             * a slow-to-settle transient, not the primary defense -- that
             * is finding 1's control_mode/faulted/heat_blocked gate above.
             *
             * coupling_filter_init is only set once the main control loop
             * has actually run at least one tick for the neighbour (the
             * filter update site above). A caller that reaches
             * zone_feedforward() before that (the host tests below, which
             * poke actual_c directly and call this function with no tick
             * loop around it) falls back to the raw actual_c -- the same
             * "snap to the first sample" the filter itself does on its own
             * first update, so this is not a second, divergent behaviour,
             * just the filter's own cold-start case reached a different
             * way. */
            float neighbour_temp = zn->coupling_filter_init ? zn->coupling_filtered_c : zn->actual_c;
            /* WP6a: the neighbour against ITS OWN setpoint (the caller's base plus the neighbour's own applied trim;
             * zone zi's trim is part of setpoint_c, so it is taken out first). All trims 0: exactly setpoint_c. */
            float dev = neighbour_temp - (setpoint_c - z->trim_applied_c + zn->trim_applied_c);
            /* E3u: the bad-reading backstop stays at most the 25 C of before, whatever range the neighbour's model derived */
            float bound = zn->pid_cfg.pid_range_c;
            if (bound > PID_FUNCTIONAL_RANGE_C) bound = PID_FUNCTIONAL_RANGE_C;
            if (bound > 0.0f) {
                if (dev > bound) dev = bound;
                else if (dev < -bound) dev = -bound;
            }
            float term = (gd_ij / z->ff_k_dc) * dev;
            hold_total -= term;
            coupling_correction -= term;
        }
    }

    /* ROADMAP.md M15 B4: Stage A of the duty breakdown -- read-only, see
     * zone_duty_breakdown_t's doc comment. hold_total/climb here are the
     * exact unclamped values *out_hold/u_ff below are built from. */
    if (zi < MAX31856_CHANNEL_COUNT) {
        s_exec.zones[zi].duty_breakdown.ff_hold = hold_total;
        s_exec.zones[zi].duty_breakdown.ff_climb = climb;
        s_exec.zones[zi].duty_breakdown.coupling_correction = coupling_correction;
    }

    float u_ff = hold_total + climb;
    if (!isfinite(u_ff)) {
        if (out_hold) *out_hold = 0.0f;
        return 0.0f; /* belt-and-braces: a non-finite setpoint can only come
                      * from a corrupted profile, but it must not become duty */
    }
    /* out_hold is reported here, from the unclamped hold_total, BEFORE the
     * joint clamp below touches u_ff -- see this function's own doc comment
     * for why it must stay unclamped. */
    if (out_hold) *out_hold = hold_total;
    if (u_ff < 0.0f) u_ff = 0.0f;
    if (u_ff > 1.0f) u_ff = 1.0f;
    return u_ff;
}

/* Seeds the PID integral so the very next tick (which computes
 * P + I + D + ff) reproduces u_desired -- pid_seed_bumpless() itself now
 * subtracts ff_u before solving for the integral (TODO.md 6A.2's "move the
 * feedforward subtraction into pid_seed_bumpless()"), so this wrapper only
 * has to compute the feedforward term the next tick will use and hand it
 * over alongside u_desired.
 *
 * When u_ff alone already exceeds u_desired the shortfall cannot be expressed
 * -- the integral floor is 0, since a negative one violates the anti-windup
 * clamp on the next tick -- so the zone comes back at its feedforward duty.
 * That is the honest outcome rather than a defect: the model's estimate of
 * what the current setpoint costs to hold is exactly what the operator asked
 * to resume onto. Must be called with s_exec.lock held.
 *
 * zi must be z's own index in s_exec.zones[] -- zone_feedforward() needs it
 * both to look up z's own coupling row (PID_EXPANSION_PLAN.md section 2c)
 * and to skip that row's own diagonal. This is the same zone_feedforward()
 * called from the per-tick control loop (pid_family_zone_tick()), on the
 * same zone_commanded_setpoint_c(z, zi)/target_rate_c_per_s -- deliberately
 * identical inputs, so a zone reseeded here is bumpless against exactly the
 * feedforward the very next tick will compute, coupling term included. If
 * the two callers ever diverge on what they pass, bump transfer breaks (see
 * this function's body, fixed 2026-09-11 to call the same helper rather than
 * the raw shared s_exec.target_c it used to read).
 *
 * Residual bump-transfer gap the reviewer flagged: "identical inputs" only
 * covers target_c/target_rate_c_per_s and zi -- it does NOT mean a
 * neighbour's contribution is frozen between this seed and the next real
 * tick. coupling_filtered_c (this zone's neighbour-side low-pass, see its
 * update site) is bumpless against itself -- both calls read whatever the
 * filter's current value is -- but that value keeps moving between ticks
 * exactly like any filtered signal does. If a neighbour's thermocouple
 * reading is recovering (e.g. it just came back in range) between this seed
 * and the next tick, the filtered deviation used here and the one used a
 * tick later can differ, and this zone's duty steps by
 * (gd_ij/z->ff_k_dc) * delta_dev -- the reviewer's example (gd/k =
 * 0.0159/degC, a 30C recovery = a 48% step) is against the raw,
 * pre-filter deviation. The d_filter_tau_s low-pass added here
 * (finding 3) softens this materially by construction: a low-pass turns a
 * step into an exponential approach over ~tau, so the SAME 30C recovery
 * spreads across many ticks instead of landing on whichever single tick
 * happened to seed. It does not eliminate the residual: a real
 * discontinuity in the neighbour's temperature (sensor recovering, not
 * just filtered noise) still passes through, delayed and attenuated rather
 * than blocked. No further machinery is added for this -- the same
 * anti-windup clamp that already bounds every other seed's error is the
 * backstop, and the filter is doing exactly what pid.c's own D filter does
 * for the analogous problem on the local sensor. */
void seed_bumpless_with_ff(zone_runtime_t *z, uint8_t zi, float u_desired)
{
    /* Same taper this zone's very next pid_family_zone_tick() call will
     * apply (gate on s_exec.dwelling, not merely target_rate_c_per_s != 0 --
     * a ramp-lock stall already zeros target_rate_c_per_s WITHOUT setting
     * dwelling, and zone_taper_climb_rate() returns 0 for a 0 rate either
     * way, but gating explicitly here keeps this call and pid_family_zone_
     * tick()'s identical by construction rather than by coincidence of the
     * zero-rate case) -- this function's own doc comment requires identical
     * inputs to the very next real tick for the seed to actually be
     * bumpless; an untapered seed racing against a tapered next tick would
     * reintroduce exactly the duty step this function exists to avoid. */
    /* Sibling of the docs/FUZZY_CONTROLLER_PLAN.md finding (D) fix in
     * profile_executor_pid_tick.c (2026-09-11): this function's own doc
     * comment above requires "identical inputs" to pid_family_zone_tick()'s
     * own zone_taper_climb_rate()/zone_feedforward() calls for the seed to
     * actually be bumpless -- but pid_family_zone_tick() was switched to
     * zone_commanded_setpoint_c(z, zi) for those calls (PID_EXPANSION_PLAN.md
     * sec 3.6d) while this seed kept reading the shared s_exec.target_c
     * directly, silently breaking that stated invariant for any capped zone.
     * Same "paired input left shared" class, same fix: call the one owning
     * helper instead of the raw shared field. Inert today (every zone's
     * approach_rate_cap_c_per_hr reads 0.0 live), live once a cap is set. */
    ridethru_gap_forget(z); /* TCGAP rule B: a reseed during a gap (pause, gain or model reload) stands; the return does not overwrite it */
    float setpoint_c = zone_commanded_setpoint_c(z, zi);
    float rate_c_per_s = s_exec.target_rate_c_per_s;
    if (!s_exec.dwelling && rate_c_per_s != 0.0f) {
        const profile_segment_t *seg = &s_exec.profile.segments[s_exec.segment_index];
        rate_c_per_s = zone_taper_climb_rate(z, zi, setpoint_c, rate_c_per_s, zone_taper_segment_target_c(z, seg));
    }
    float ff_hold = 0.0f;
    float u_ff = zone_feedforward(z, zi, setpoint_c, rate_c_per_s, &ff_hold);
    pid_seed_bumpless(&z->pid_state, &z->pid_cfg, setpoint_c, z->actual_c, u_desired, u_ff, ff_hold);
}

/* HOTSTART: a PID that starts (or is reset) on a hot kiln has no integral, and without a stored model no feedforward: the heat stayed off for about 3 minutes, the kiln sagged 15 to 30 C and guard 1 then
 * faulted a healthy kiln (docs/sim/HOTSTART_STUDY.md). The first PID tick of a zone that reads above 400 C therefore starts its integral at the duty the kiln needs to hold that temperature:
 * 0.4 x (T / 1000 C)^1.5 (0.10 at 400 C, 0.29 at 800 C, 0.40 at 1000 C, 0.46 at 1100 C). Set directly, NOT through the bumpless seed: that solves P + I = duty, so a zone that starts 15 C above its setpoint
 * (a hotter neighbour of the coolest zone, a restart above the peak) got a full-scale integral and stayed hot, and a zone 15 C below got none. A zone with a stored model has its hold term, an autotune run its own start. */
float exec_hold_duty_curve(float temp_c) /* PAUSEKEEP: the hot-start curve, shared with the integral a resume gives back */
{
    const float x = fmaxf(temp_c, 0.0f) / 1000.0f;
    return 0.4f * x * sqrtf(x);
}

void exec_hot_start_seed(zone_runtime_t *z)
{
    if (z->ff_enabled || s_exec.at_run || !(z->pid_cfg.ki > 0.0f) || !(z->actual_c > 400.0f)) return;
    const float duty = exec_hold_duty_curve(z->actual_c);
    z->pid_state.integral = duty / z->pid_cfg.ki;
    z->pid_state.prev_measurement = z->actual_c;
    z->pid_state.initialized = true;
    if (!(z->rt_duty_ema > 0.0f)) z->rt_duty_ema = duty; /* the mean duty that a lost thermocouple is held at has no history yet: a gap in the first minutes held almost no heat (guard 1) */
}
