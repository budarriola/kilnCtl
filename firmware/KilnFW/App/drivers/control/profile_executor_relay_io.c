/* Relay/IO segment machinery and guard escalation -- split out of
 * profile_executor.c (2026-09-01, "files over 1500 lines should be broken
 * up where it makes sense"). See profile_executor_internal.h's own doc
 * comment for the full multi-way split this is one piece of. Covers: the
 * relay-authority-gated zone relay writer, the TODO relay/IO segment
 * runtime (io_seg_.../io_segs_...), guard trip escalation
 * (escalate_guard_trip()/guard9's stale-tick fault), and the unowned-relay
 * sweep -- all of it the
 * "who is allowed to command a contact, and how a trip or a segment forces
 * one off" half of the executor, as opposed to the control-loop math or the
 * task/lifecycle machinery that call into it. */

#include "profile_executor_internal.h"
#include "executor_guard_rates.h" /* RULEHDR: guard 1 sanity rate and guard 4 band rules, shared with the tests */

#include <math.h>

#include "esp_log.h"

#include "autotune_engine.h"
#include "profile_executor_at_boot_pi.h"
#include "heat_enable.h"
#include "kiln_io_owner.h"
#include "profile_rule_target.h"
#include "relay_authority.h"
#include "relay_cycles.h"
#include "relay_off_tracker.h"
#include "sim_backend.h"
#include "zones_config_accessors.h"
#include "zones_thermo_mask.h" /* onezone1a: THERMO_MASK_SAFETY_TC */

/* Relay bits switched by the ACTIVE relay-type IO segments of this run.
 * io_seg_start() claims such a relay as RELAY_OWNER_PROFILE and writes it once;
 * it is in no zone mask and not in aux_claim_mask, so every "relays this run owns"
 * set (the running pending-OFF retry, apply_relay()'s F4 fallback) must add it.
 * Must be called with s_exec.lock held. */
uint8_t exec_io_segment_relay_mask(void)
{
    uint8_t m = 0;
    for (uint8_t i = 0; i < PROFILE_MAX_SEGMENTS; i++) {
        const io_seg_runtime_t *r = &s_exec.io_segs[i];
        /* Only a step that holds its relay ON owns it. An OFF step, a gate-dropped ON or a step overruled by a
         * newer one wants the contact OPEN: if that OFF write failed, the sweep and the pending retry must still
         * open it, not take it for a relay in use. */
        if (r->active && r->is_relay && r->wants_on && r->state_on && r->target >= PROFILE_IO_TARGET_RELAY_BASE &&
            r->target < PROFILE_IO_TARGET_RELAY_BASE + KILN_IO_RELAY_COUNT) {
            m |= (uint8_t)(1u << (r->target - PROFILE_IO_TARGET_RELAY_BASE));
        }
    }
    return m;
}

/* Relays held ON by active relay steps that are NOT heat, published for the link task. Owner ruling
 * (RELAYSTEP M3): a step relay (vent, damper) is not heat, so it is stripped from the relays-on mask reported
 * to the safety processor exactly like a spare output (safety_pico_relay_mask.h): S3 stays armed for the
 * heater contactors. Limit, same as for spare outputs: a vent wired through a zone's current sensor looks like
 * a miswire and may raise S3/S4. One owner: written only by exec_publish_step_relay_mask() with s_exec.lock
 * held; the link task reads this single byte without the lock (a byte read is atomic). A relay that is in a
 * zone's mask is never published (that would hide heat). */
static volatile uint8_t s_step_relay_pub_mask;

uint8_t profile_executor_step_relay_pub_mask(void)
{
    return s_step_relay_pub_mask;
}

/* Must be called with s_exec.lock held, after every change to an io_segs[] slot's active/wants_on/state_on,
 * and BEFORE the write that closes the relay (so the link never reports a step relay as commanded). */
void exec_publish_step_relay_mask(void)
{
    uint8_t m = exec_io_segment_relay_mask();
    for (uint8_t b = 0; b < KILN_IO_RELAY_COUNT; b++) {
        if ((m & (uint8_t)(1u << b)) != 0 && relay_io_target_is_zone_owned((uint8_t)(b + 1u), NULL)) {
            m &= (uint8_t)~(1u << b);
        }
    }
    s_step_relay_pub_mask = m;
}

/* The one answer to "which relays does this run rightly own besides an active zone's mask":
 * the spare outputs it drives and the relays of its active relay steps. The unowned-relay
 * sweep, the running pending-OFF retry and apply_relay()'s unreadable-mask fallback all use
 * it, so a relay step (in no zone mask, not a spare output) is never mistaken for a stray.
 * aux_enabled_only: the sweep drops a spare output that was disabled mid-run (it IS stray
 * then); the other two keep every claimed one. Must be called with s_exec.lock held. */
uint8_t exec_owned_nonzone_relay_mask(bool aux_enabled_only)
{
    uint8_t aux = s_exec.aux_claim_mask;
    if (aux_enabled_only) {
        aux &= aux_outputs_cfg_enabled_mask();
    }
    return (uint8_t)(aux | exec_io_segment_relay_mask());
}

/* Relays this run rightly owns: every active (or autotune-driven) zone's mask plus the
 * non-zone owners above. *zone_mask_unreadable (may be NULL) is set when an owning zone's
 * mask cannot be read: the sweep ignores that (the zone adds nothing), the pending retry
 * writes nothing for the cycle. Must be called with s_exec.lock held. */
uint8_t exec_owned_relay_mask(bool aux_enabled_only, bool *zone_mask_unreadable)
{
    uint8_t owned = 0;
    if (zone_mask_unreadable) {
        *zone_mask_unreadable = false;
    }
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        if (!s_exec.zones[zi].active && !autotune_engine_is_active_on_zone(zi)) {
            continue;
        }
        uint8_t zm = 0;
        if (zones_config_get_relay_mask(zi, &zm)) {
            owned |= zm;
        } else if (zone_mask_unreadable) {
            *zone_mask_unreadable = true;
        }
    }
    return (uint8_t)(owned | exec_owned_nonzone_relay_mask(aux_enabled_only));
}

void apply_relay(uint8_t zi, bool want_on)
{
    uint8_t mask = 0;
    bool mask_ok = zones_config_get_relay_mask(zi, &mask);
    if (!mask_ok) {
        /* Firing review item 4: an unreadable mask must still drive OFF --
         * fall back to every mask this run has claimed, and keep retrying. */
        s_exec.zones[zi].relay_commanded_on = false;
        /* Review F4: drive OFF only the claimed relays that could be THIS zone's:
         * drop other zones' readable masks and every aux relay this run still
         * drives, so a fault here does not chatter relays that should be ON. */
        uint8_t fb = s_exec.claimed_relay_mask;
        for (uint8_t oz = 0; oz < MAX31856_CHANNEL_COUNT; oz++) {
            uint8_t om = 0;
            if (oz != zi && zones_config_get_relay_mask(oz, &om)) {
                fb &= (uint8_t)~om;
            }
        }
        fb &= (uint8_t)~exec_owned_nonzone_relay_mask(false);
        for (uint8_t ai = 0; ai < AUX_OUTPUTS_COUNT; ai++) {
            if (s_exec.aux[ai].commanded_on || s_exec.aux[ai].actuated_on) {
                fb &= (uint8_t)~(1u << ai);
            }
        }
        static bool s_fb_logged;
        if (!s_fb_logged) {
            ESP_LOGE(PE_TAG, "zone %u relay mask unreadable -- fallback OFF mask 0x%02X (claimed 0x%02X)",
                     (unsigned)zi, (unsigned)fb, (unsigned)s_exec.claimed_relay_mask);
            s_fb_logged = true;
        }
        if (fb == 0) {
            /* Nothing this run claimed can be attributed to this zone, so there is
             * nothing to write and nothing to mark pending: refuse (relay stays
             * uncommanded). Logged above; heat is never turned ON on this path. */
            return;
        }
        if (s_exec.io) {
            esp_err_t off_err = kiln_io_owner_command_set_relay_mask_authorized(fb, 0);
            if (off_err == ESP_OK) {
                /* off time: stamped by the recorder in kiln_io.c (RELAYREC) */
            } else {
                /* Fail-safe: nothing is assumed open. The mask stays pending
                 * and zone_off_pending_retry() re-drives OFF every tick. */
                if ((s_exec.zone_off_pending_mask & fb) != fb) {
                    ESP_LOGE(PE_TAG, "fallback relay OFF write (mask 0x%02X) failed: %s -- retrying every tick",
                             (unsigned)fb, esp_err_to_name(off_err));
                }
                s_exec.zone_off_pending_mask |= fb;
            }
        }
        return;
    }
    if (mask == 0) {
        s_exec.zones[zi].relay_commanded_on = false;
        return;
    }

    /* Claimed the moment this run can name the mask at all, in BOTH
     * directions and before the authority gate -- not only when a relay is
     * actually energized. A commanded-off write that silently failed leaves a
     * coil closed just as effectively as a commanded-on one, and by the time
     * the sweep is looking for strays it has no way to reconstruct which
     * masks this run once addressed. Over-claiming costs nothing (the sweep
     * intersects with what kiln_io believes is still closed); under-claiming
     * is the whole failure this exists to catch. */
    s_exec.claimed_relay_mask |= mask;

    /* Evaluated EVERY tick now, unconditionally -- NOT only when want_on is
     * true, which is what this function did until a review caught the
     * regression it caused (2026-09-XX PWM/progress-window fix, defect 1).
     * z->heat_blocked is the single source of truth profile_executor_
     * guard_commanded_duty() reads to decide whether the guards see zero or
     * the intended duty; if it were only refreshed on ticks that wanted
     * heat, a duty commanded partway through a PWM window (want_on=true on
     * the on-pulse, false on the off-pulse) would leave heat_blocked stale
     * on every off-pulse -- true from the last on-pulse's real evaluation,
     * but READ by the guard-duty helper as "this tick is genuinely
     * blocked", so a zone with a real, contiguous block ends up reporting
     * ALTERNATING zero/nonzero to the guards at the PWM period instead of a
     * genuine contiguous zero. That broke guard 3 (welded relay) during an
     * authority block specifically -- guard 3 needs a contiguous duty<=0
     * run, which it had before this whole fix (apply_relay() always forced
     * relay_commanded_on=false while blocked) and lost when heat_blocked's
     * staleness was introduced. Evaluating unconditionally restores that: a
     * genuinely blocked zone now reads heat_blocked=true on EVERY tick,
     * want_on or not, so profile_executor_guard_commanded_duty() sees a
     * true contiguous zero again. */
    const uint32_t off_epoch_since = kiln_io_relay_off_epoch(); /* LOW-E: before the gate decision */
    uint32_t sources = 0;
    bool blocked = relay_authority_zone_blocked(s_exec.safety, zi, &sources);
    bool edge = (blocked != s_exec.zones[zi].heat_blocked) ||
                (blocked && sources != s_exec.zones[zi].heat_blocked_sources);
    if (edge) {
        if (blocked && want_on) {
            /* The common, most-actionable case: this tick actually wanted
             * heat and got refused. */
            ESP_LOGW(PE_TAG, "zone %u WANTS HEAT BUT IS BLOCKED: sources 0x%02X -- no relay will "
                          "close and the run will otherwise look normal",
                     zi, (unsigned)sources);
        } else if (blocked) {
            /* Block state changed on a tick that did not itself want heat
             * (e.g. a PWM off-pulse, or a zone between demands) -- still
             * worth a line, just without claiming this exact tick wanted
             * heat. */
            ESP_LOGW(PE_TAG, "zone %u's heat is blocked: sources 0x%02X", zi, (unsigned)sources);
        } else {
            ESP_LOGI(PE_TAG, "zone %u heat no longer blocked", zi);
        }
    }
    s_exec.zones[zi].heat_blocked = blocked;
    s_exec.zones[zi].heat_blocked_sources = blocked ? sources : 0u;
    if (want_on && blocked) {
        want_on = false;
    }
    if (want_on && weld_holding(&s_exec.weld)) { /* WELD-REPORT: no zone relay closes while the start check looks for a stuck-on one (a few seconds; no sensor, no wait) */
        want_on = false;
    }

    if (s_exec.io) {
        /* AUTHORIZED, not the manual gate -- see kiln_io_owner.h's top
         * comment. relay_authority_zone_blocked() just above already
         * applied this run's own gate; kiln_io_owner just serializes the
         * actual write against uart_bridge.c/dashboard_set_relay() (2026-08-19,
         * TODO.md 10.14 Phase 1). */
        esp_err_t err = kiln_io_owner_command_set_relay_mask_authorized_since(mask, want_on ? mask : 0, off_epoch_since);
        if (err != ESP_OK) {
            ESP_LOGW(PE_TAG, "kiln_io_owner_command_set_relay_mask_authorized failed: %s -- relay "
                          "state for zone %u is unknown",
                     esp_err_to_name(err), zi);
        } else {
            /* off time: stamped by the recorder in kiln_io.c (RELAYREC) */
            s_exec.zone_off_pending_mask &= (uint8_t)~mask;
        }
        if (err != ESP_OK && !want_on) {
            s_exec.zone_off_pending_mask |= mask;
        }
    }
    /* No-op unless CONFIG_KILNCTL_SIM_PLANT. Fed the POST-gate decision, not
     * what control wanted, so the simulated kiln heats only when a real one
     * would have. */
    sim_backend_note_zone_relay(zi, want_on);
    s_exec.zones[zi].relay_commanded_on = want_on;
}

/* What guards 1/2/3/7 (thermal_guard.c) should be told this zone's
 * commanded_duty is, for THIS tick -- factored out of the apply-relays-and-
 * guards loop below purely so it is directly unit-testable (same reasoning
 * as this file's other small pure-decision helpers). See that loop's own
 * comment, right above where this is called, for the full defect this
 * replaces and the load-cap reasoning behind the choice below.
 *
 * REVISED (review defect 1): the first version of this function took an
 * additional want_relay_on_this_tick parameter and only zeroed intended_duty
 * when (want_relay_on_this_tick && heat_blocked). That gate was WRONG, and a
 * regression against the pre-fix code: want_relay_on_this_tick is itself the
 * POST-PWM instantaneous relay decision (heater_output_duty()'s return, see
 * the caller), so under a genuine authority block at a partial intended
 * duty it alternated true/false at the PWM period right along with the
 * relay -- true on an on-pulse (heat_blocked freshly true that tick,
 * correctly zeroing), false on an off-pulse (the gate itself false, so the
 * function returned intended_duty UNZEROED even though the zone was, in
 * fact, still blocked that whole time). Guard 3 (welded relay) needs a
 * CONTIGUOUS duty<=0 run to arm; this alternation broke it during exactly
 * the scenario guard 3 exists for -- a welded/shorted contact discovered
 * while heat is authority-blocked. The pre-fix code never had this bug
 * (apply_relay() always forced relay_commanded_on=false while blocked, a
 * genuine contiguous zero) -- the bug was introduced by this function's own
 * first version, not inherited.
 *
 * Root cause: heat_blocked is now refreshed by apply_relay() on EVERY tick
 * (see that function's own comment on this exact change), so it is no
 * longer only "fresh when want_on was true" -- there is nothing left for a
 * want_relay_on_this_tick gate to usefully condition, and gating on it was
 * actively wrong whenever heat_blocked correctly stayed true across a
 * PWM off-pulse. Dropped entirely: this function now trusts heat_blocked
 * unconditionally, which is correct precisely because the caller keeps it
 * unconditionally fresh. */
float profile_executor_guard_commanded_duty(bool heat_blocked, float intended_duty)
{
    return heat_blocked ? 0.0f : intended_duty;
}

/* G12: the zone's effective upper duty limit THIS tick, for guards 1/2 (thermal_guard_input_t.duty_rail). The only cap that holds a
 * zone's INTENDED duty (z->duty) below 1.0 is the bootstrap cold cap (at_bp_cap_duty -> boot_pi_cap_duty, BOOT_PI_COLD_CAP while no
 * k' exists; 0 when refused; also 0 while the first-heat limit's on-seconds budget is spent. thermal_guard.c reads a rail of 0 as "unset" and
 * falls back to 1.0, so during the limit's pauses guards 1/2 judge against rail 1.0, i.e. they never fire on the zone's low duty). The PID output clamp is [0,1] (pid.c), a ride-through follower's duty clamps at 1 (ridethru_duty), and
 * the load cap and PWM windowing act on the relay AFTER z->duty is read for the guards, so none of those lower the rail. No zone
 * configuration holds the duty lower (there is no per-zone duty cap field). */
float profile_executor_guard_duty_rail(uint8_t zi)
{
    return at_bp_cap_duty(zi, 1.0f);
}

/* THIS ZONE's own commanded setpoint rate, for feeding into profile_executor_
 * guard_sanity_rate() below -- the fix for a real gap opened by the per-zone
 * approach-rate cap (ZONES_CFG_VERSION 17->18, d800a60, PER_ZONE_TARGET_
 * DESIGN_STUDY.md option (b)).
 *
 * That pass made thermal_guard_input_t.setpoint_c per-zone (zone_commanded_
 * setpoint_c(), i.e. z->effective_target_c when this zone has a cap) but left
 * guard 1's paired rate requirement keyed off the SHARED s_exec.target_rate_
 * c_per_s. The two must describe the same setpoint: guard 1's whole reason
 * for capping the expected rise at the commanded ramp rate (see profile_
 * executor_guard_sanity_rate()'s own comment, and test_profile_executor_
 * prestart.c's test_healthy_ramp_lag_does_not_false_trip_guard1) is "never
 * demand that a zone outrun the setpoint it is chasing." A zone capped at
 * 20 C/hr under a segment ramping at 100 C/hr is asked to climb 0.33 C/min
 * while guard 1, reading the shared 1.67 C/min, would fall back to the bare
 * 0.5 C/min default and demand half again more rise than the zone's OWN
 * setpoint moves -- exactly the false trip that helper exists to prevent,
 * and precisely the numbers test_healthy_ramp_lag_still_trips_without_the_
 * rate_cap() already proves do trip.
 *
 * cap_c_per_hr is this zone's zone_cfg_t::approach_rate_cap_c_per_hr, 0 =
 * uncapped: the shared rate is returned VERBATIM in that case, so every zone
 * that has never set a cap (the default, and every zone before the field
 * existed) is bit-identical to before this function existed.
 *
 * still_approaching is (z->effective_target_c != s_exec.target_c) -- a capped
 * zone whose own setpoint has not yet arrived at the shared destination is
 * genuinely still moving at the cap, INCLUDING while the shared schedule has
 * already reached its target and started dwelling (target_rate_c_per_s is
 * 0.0f then). Reporting 0 there would hand profile_executor_guard_sanity_
 * rate() the dwell case and demand the full configured rate from a zone whose
 * setpoint is, in fact, still climbing at the cap. Once the capped zone HAS
 * arrived, the shared rate governs again (min() with the cap, since a cap can
 * only ever tighten) and a stationary shared setpoint correctly yields 0 --
 * the "a lagging dwell must still catch up at the full configured rate"
 * behaviour, unchanged. */
float profile_executor_guard_zone_ramp_rate(float shared_rate_c_per_s, float cap_c_per_hr,
                                            bool still_approaching)
{
    if (!(cap_c_per_hr > 0.0f)) {
        return shared_rate_c_per_s; /* uncapped -- verbatim, bit-identical */
    }
    float cap_c_per_s = cap_c_per_hr / 3600.0f;
    if (still_approaching) {
        return cap_c_per_s;
    }
    float shared_abs = fabsf(shared_rate_c_per_s);
    return (shared_abs < cap_c_per_s) ? shared_abs : cap_c_per_s;
}

/* Guard 1's own effective rate requirement for THIS tick -- factored out of
 * the apply-relays-and-guards loop for the same reason profile_executor_
 * guard_commanded_duty() was (direct unit-testability), see that loop's own
 * comment on review defect 2 for the full "a fixed absolute rate has no
 * knowledge of the commanded ramp" reasoning.
 *
 * configured_rate_c_per_min is the zone's own guard_cfg.sanity_rate_c_per_min
 * (0 meaning "not configured" -- substituted with thermal_guard.c's own
 * 0.5 C/min default here so the min() below always compares two real
 * numbers, mirroring effective_f()'s convention in that file without
 * needing to export it). target_rate_c_per_s is s_exec.target_rate_c_per_s,
 * exactly 0.0f during a dwell/step-segment/ramp-lock tick (see that field's
 * own comment) -- deliberately left AT the configured rate in that case
 * (returned unchanged), not capped to zero, so a lagging DWELL still has to
 * catch up at the zone's full configured rate; the cap only ever narrows
 * the requirement while a ramp is genuinely still moving. */
float profile_executor_guard_sanity_rate_ex(float configured_rate_c_per_min, float target_rate_c_per_s,
                                            bool rate_is_stretch)
{
    return exec_guard_sanity_rate_ex(configured_rate_c_per_min, target_rate_c_per_s, rate_is_stretch); /* the rule itself: executor_guard_rates.h */
}

float profile_executor_guard_sanity_rate(float configured_rate_c_per_min, float target_rate_c_per_s)
{
    return profile_executor_guard_sanity_rate_ex(configured_rate_c_per_min, target_rate_c_per_s, false);
}

/* EA C1 (docs/ELEMENT_AGING_PLAN.md F1): guard 4's band for this tick. The
 * ramp lock holds a zone at lock_band_c below the (frozen, then advancing)
 * target, so guard 4 at the same 25 C band saw more than the band on every
 * tick. Extend it to lock band + 5 C margin + the calibration/lead offset
 * (the lock reads actual_c, guard 4 reads raw_c). Never narrower than the
 * configured band (0 = guard 4's own 25 C default). NaN offset counts 0. Not extended: the plain
 * configured band (EA-12). */
float profile_executor_guard_drift_band_c(float configured_drift_c, float lock_band_c, float actual_c,
                                          float raw_c, bool extend)
{
    return exec_guard_drift_band_c(configured_drift_c, lock_band_c, actual_c, raw_c, extend); /* the rule itself: executor_guard_rates.h */
}

bool profile_executor_on_off_actuation_gate(bool *actuated_on, float *held_s, bool decided_on,
                                            bool bypass_hold, uint16_t min_on_s, uint16_t min_off_s,
                                            float dt_s)
{
    bool desired;
    if (bypass_hold) {
        /* Safety-relevant transition (fail-safe/guard-5-6/run-not-RUNNING):
         * never held, same rule the decision core itself follows. */
        desired = decided_on;
    } else if (decided_on != *actuated_on) {
        uint16_t required_hold = *actuated_on ? min_on_s : min_off_s;
        desired = (*held_s < (float)required_hold) ? *actuated_on : decided_on;
    } else {
        desired = decided_on; /* == *actuated_on already, no hold question */
    }

    if (desired != *actuated_on) {
        *actuated_on = desired;
        *held_s = dt_s;
    } else {
        *held_s += dt_s;
    }
    return *actuated_on;
}

bool profile_executor_on_off_cap_denies(uint8_t relays_on_count, uint8_t cap)
{
    return cap > 0 && relays_on_count >= cap;
}

/* Diagnostic-only mirror of on_off_trigger_decide.c's axis_phase/axis_
 * direction/axis_temp/axis_time -- NOT the decision core itself (that
 * file's top comment forbids logging/FreeRTOS/side effects leaking in, on
 * purpose, so a host test can drive it with plain vectors). This exists
 * solely to put a name to WHY on_off_trigger_decide() returned what it
 * returned, for the UART trace the owner asked for 2026-09-08 ("trust the
 * GPIO flip, but use UART logging to prove it was done for the right
 * reason"). It runs strictly AFTER the real decision already happened (see
 * profile_executor_on_off_log_transition() below), so if this ever drifts
 * from the real axis_* functions the worst case is a wrong LOG line, never
 * a wrong relay.
 *
 * on_ref is the hysteresis memory axis_temp() itself uses: the state's
 * commanded_on from BEFORE this tick's on_off_trigger_decide() call, not
 * after. Returns a short machine-greppable token, not a sentence, so log
 * lines stay compact (see the caller's volume budget). */
static const char *on_off_axis_reason(const on_off_trigger_input_t *in, bool on_ref)
{
    if (in->failsafe_override) {
        return "failsafe_override";
    }
    if (in->guard_5_6_tripped) {
        return "guard5_6_trip";
    }
    if (!in->run_running) {
        return in->run_paused ? "paused_hold_last" : "run_not_active_failsafe";
    }
    if (!in->rule.enable) {
        return "no_rule_for_segment";
    }
    uint8_t current_bit = in->current_phase_is_dwell ? (uint8_t)ON_OFF_PHASE_DWELL : (uint8_t)ON_OFF_PHASE_RAMP;
    bool phase_ok = (in->rule.phase_mask == 0) || ((in->rule.phase_mask & current_bit) != 0);
    bool dir_ok = (in->rule.direction_mask == 0) || ((in->rule.direction_mask & in->current_direction) != 0);
    bool temp_ok = true;
    if (in->rule.temp_cmp != ON_OFF_TEMP_CMP_NONE) {
        float half = in->hyst_c * 0.5f;
        float t = in->temp_measurement_c;
        if (in->rule.temp_cmp == ON_OFF_TEMP_CMP_ABOVE) {
            float edge = on_ref ? (in->rule.temp_threshold_c - half) : (in->rule.temp_threshold_c + half);
            temp_ok = t >= edge;
        } else {
            float edge = on_ref ? (in->rule.temp_threshold_c + half) : (in->rule.temp_threshold_c - half);
            temp_ok = t <= edge;
        }
    }
    bool time_ok = (in->segment_elapsed_s >= (float)in->rule.time_start_s) &&
                   (in->rule.time_stop_s == 0 || in->segment_elapsed_s < (float)in->rule.time_stop_s);
    bool axes_true = phase_ok && dir_ok && temp_ok && time_ok;
    if (in->rule.invert) {
        axes_true = !axes_true;
    }
    if (axes_true) {
        return in->rule.invert ? "rule_true_inverted" : "rule_true";
    }
    if (!phase_ok) return "axis_phase_false";
    if (!dir_ok) return "axis_direction_false";
    if (!temp_ok) return "axis_temp_false";
    if (!time_ok) return "axis_time_false";
    return "rule_false_inverted"; /* every axis true but invert flipped it */
}

/* UART trace for the owner's on/off-zone bench-readiness decision
 * (docs/audits/on_off_zone_bench_readiness_2026-09-08.md's reading guide has
 * the annotated walkthrough of what a healthy sequence and each known
 * failure signature look like). Called once per on/off zone per tick from
 * profile_executor.c's tick loop, AFTER profile_executor_on_off_zone_tick()
 * has already produced this tick's actuated_on -- nothing here can affect
 * the relay, it only narrates what already happened. Split into its own
 * function (like profile_executor_on_off_actuation_gate() before it) so a
 * host test can call it directly against the log-capture stub
 * (test/stubs/esp_log.h's esp_log_test_capture_*) without running the whole
 * FreeRTOS executor task.
 *
 * Every line is edge-triggered: it fires only the tick a value actually
 * CHANGES, never once per steady tick, so a heater-only board (every board
 * flashed today -- no zone is typed ZONE_TYPE_ON_OFF yet) calls this
 * function every tick but it prints nothing, ever, because prev_* always
 * equals the new value for a zone whose relay never moves. Volume budget for
 * an on/off zone that IS configured: at most one DECIDE line and one RELAY
 * line per transition (2 lines), plus at most one HOLD line the tick a hold
 * newly suppresses a transition. Ordinary operation (30 s default min_on_s/
 * min_off_s) bounds relay flips to at most 2/min, so at most ~6 lines/min.
 * Worst case is a pathological config (min_on_s=min_off_s=0, hyst_c=0, a
 * threshold sitting exactly on a noisy reading): the decision core's own
 * level-4 hold cannot floor the transition rate below the 1 Hz executor tick
 * (PROFILE_EXECUTOR_TICK_MS), so up to 3 lines/tick x 60 ticks/min = 180
 * lines/min in that worst case, all at INFO -- WARN/ERROR eviction
 * protection (b12faf41/cb6f3cd5) is untouched either way since this never
 * logs above INFO.
 *
 * held_prior_s vs held_s (2026-09-09, opus review defect C2): the actuation
 * gate MUTATES its hold accumulator on the way past -- it sets *held_s =
 * dt_s on a transition and *held_s += dt_s otherwise -- so the value read
 * back AFTER the tick is never the duration the previous state was actually
 * held. Passing only that post-gate value made every RELAY line print
 * held_prior_s=1.0 (one tick), defeating the "prove the 30 s hold from the
 * timestamps" claim the bench-readiness audit rests on. Both are now passed
 * explicitly: held_prior_s is the accumulator read BEFORE
 * profile_executor_on_off_zone_tick() (the real held duration of the state
 * that just ended, what the RELAY line reports), held_s is the post-gate
 * value (how long the CURRENT state has been held so far, what the HOLD
 * line reports).
 *
 * cap_denied is on_off_zone_tick_result_t::cap_denied -- see the CAP branch
 * below for why the cap has to be distinguished from the hold. */
void profile_executor_on_off_log_transition(uint8_t zi, const on_off_trigger_input_t *in,
                                             bool prev_decided_on, bool decided_on,
                                             bool prev_actuated_on, bool actuated_on,
                                             float held_prior_s, float held_s,
                                             uint16_t min_on_s, uint16_t min_off_s, bool bypass_hold,
                                             bool cap_denied)
{
    if (decided_on != prev_decided_on) {
        ESP_LOGI(PE_TAG, "onoff z%u DECIDE %s->%s reason=%s temp=%.1fC thr=%.1fC hyst=%.1fC "
                      "seg_elapsed=%.0fs dwell=%d dir=0x%02X",
                 zi, prev_decided_on ? "ON" : "OFF", decided_on ? "ON" : "OFF",
                 on_off_axis_reason(in, prev_decided_on), (double)in->temp_measurement_c,
                 (double)in->rule.temp_threshold_c, (double)in->hyst_c, (double)in->segment_elapsed_s,
                 (int)in->current_phase_is_dwell, (unsigned)in->current_direction);
    }
    if (actuated_on != prev_actuated_on) {
        ESP_LOGI(PE_TAG, "onoff z%u RELAY %s->%s decided=%s held_prior_s=%.1f min_on_s=%u "
                      "min_off_s=%u bypass_hold=%d",
                 zi, prev_actuated_on ? "ON" : "OFF", actuated_on ? "ON" : "OFF",
                 decided_on ? "ON" : "OFF", (double)held_prior_s, (unsigned)min_on_s,
                 (unsigned)min_off_s, (int)bypass_hold);
    } else if (cap_denied) {
        /* 2026-09-09 (opus review defect C1). The relay-count cap produces
         * EXACTLY the state the HOLD branch below tests for -- profile_
         * executor_on_off_zone_tick() forces *actuated_on = false and
         * *actuated_held_s = 0.0f on cap_denied, so a zone denied by
         * max_simultaneous_relays used to print "HOLD suppresses OFF->ON:
         * held 0.0s of required 30s", naming a mechanism that had nothing
         * to do with it (and a required-seconds figure that predicts a
         * transition time the cap will not honour). The cap is checked
         * FIRST here because it is the one that actually decided this tick;
         * min_on_s/min_off_s are deliberately not quoted on this line,
         * since the hold is not what is suppressing the relay. */
        ESP_LOGI(PE_TAG, "onoff z%u CAP suppresses %s->%s: max_simultaneous_relays reached "
                      "(not the min_on/min_off hold)",
                 zi, actuated_on ? "ON" : "OFF", decided_on ? "ON" : "OFF");
    } else if (decided_on != actuated_on && !bypass_hold && prev_decided_on == prev_actuated_on) {
        /* The actuation-layer hold (requirement 4's independent second
         * timer, profile_executor_on_off_actuation_gate()) is suppressing a
         * transition the decision core just asked for -- logged exactly
         * once, on the tick decided_on and actuated_on first diverge (prev
         * tick they agreed; this tick they don't, and the RELAY line above
         * did not fire, so this is the only line explaining why the relay
         * hasn't followed). Lets a reader confirm "yes, the min_on/min_off
         * hold is the reason" from timestamps alone: this line's timestamp
         * plus the required-seconds field is exactly the timestamp the
         * RELAY ...->... line should appear at once the hold clears. */
        ESP_LOGI(PE_TAG, "onoff z%u HOLD suppresses %s->%s: held %.1fs of required %us",
                 zi, actuated_on ? "ON" : "OFF", decided_on ? "ON" : "OFF", (double)held_s,
                 (unsigned)(actuated_on ? min_on_s : min_off_s));
    }
}

on_off_zone_tick_result_t profile_executor_on_off_zone_tick(
    on_off_trigger_state_t *decide_state, bool *actuated_on, float *actuated_held_s,
    const on_off_trigger_input_t *in, bool bypass_hold, uint8_t relays_on_count, uint8_t cap)
{
    on_off_zone_tick_result_t result = {0};
    bool prior_actuated_on = *actuated_on;
    float prior_actuated_held_s = *actuated_held_s;
    bool decided_on = on_off_trigger_decide(decide_state, in);
    bool gated_on = profile_executor_on_off_actuation_gate(actuated_on, actuated_held_s, decided_on,
                                                            bypass_hold, in->min_on_s, in->min_off_s, in->dt_s);
    if (gated_on && profile_executor_on_off_cap_denies(relays_on_count, cap)) {
        /* Keep the actuation-layer state truthful: see profile_executor_
         * on_off_actuation_gate()'s own header for why a cap-denied ON must
         * be written back as OFF here, not just returned as OFF, or the
         * NEXT tick's hold-timer math would believe a relay is on that the
         * cap just forced off. */
        *actuated_on = false;
        /* The hold must describe the PHYSICAL relay, like the reset-site seed
         * (profile_executor_on_off_seed_hold). A relay that was OFF before
         * this tick was never closed: it has simply stayed OFF, so its OFF
         * time keeps accumulating (and a settled relay stays settled) rather
         * than restarting a min_off_s the relay never earned. A relay that
         * was ON before this tick is opened by the caller's apply_relay()
         * now, a real ON-to-OFF transition, so the hold restarts at 0. */
        *actuated_held_s = prior_actuated_on ? 0.0f : prior_actuated_held_s + in->dt_s;
        result.cap_denied = true;
        result.actuated_on = false;
        return result;
    }
    result.actuated_on = gated_on;
    return result;
}

/* Must be called with s_exec.lock held. */
void force_zone_relay_off(uint8_t zi)
{
    heater_output_force_off(&s_exec.zones[zi].heater_state);
    apply_relay(zi, false);
    s_exec.zones[zi].duty = 0.0f;
}

/* Retry zone relay OFF writes that failed. Safe in every state: only writes
 * OFF, only to bits recorded as failed. Must be called with s_exec.lock held. */
void zone_off_pending_retry(void)
{
    uint8_t mask = s_exec.zone_off_pending_mask;
    if (mask == 0 || !s_exec.io) {
        return;
    }
    if (s_exec.state != PROFILE_EXEC_PAUSED) {
        /* Review F4: once the run has ended another owner (manual, autotune, rule)
         * may hold a relay; never write to it, just forget the bit. */
        for (uint8_t b = 0; b < 8; b++) {
            if (!(mask & (1u << b))) continue;
            relay_owner_t o = relay_authority_get_owner((uint8_t)(b + 1u));
            if (s_exec.at_stop_off && o == RELAY_OWNER_AUTOTUNE) continue; /* M1: a Stop's failed OFF on the engine's relay is retried until it lands */
            if (o != RELAY_OWNER_NONE && o != RELAY_OWNER_PROFILE) {
                mask &= (uint8_t)~(1u << b);
                s_exec.zone_off_pending_mask &= (uint8_t)~(1u << b);
            }
        }
        if (mask == 0) {
            return;
        }
    }
    esp_err_t off_err = kiln_io_owner_command_set_relay_mask_authorized(mask, 0);
    if (off_err == ESP_OK) {
        /* off time: stamped by the recorder in kiln_io.c (RELAYREC) */
        s_exec.zone_off_pending_mask = 0;
    } else {
        /* Fail-safe: the bits stay pending (mask NOT cleared) so the next
         * tick retries; never assume the contacts opened. */
        ESP_LOGE(PE_TAG, "pending relay OFF retry (mask 0x%02X) failed: %s -- will retry",
                 (unsigned)mask, esp_err_to_name(off_err));
    }
}

/* Review-2 MEDIUM-1: pending OFF bits for relays the RUNNING run does not own must
 * still be retried while the run is in progress (zone_off_pending_retry() only runs
 * outside RUNNING). Bounded cadence (1 s); never writes to a relay owned by an
 * active zone, an active autotune zone or a live aux claim. Must be called with
 * s_exec.lock held. */
#define ZONE_OFF_PENDING_RUNNING_RETRY_MS 1000u
void zone_off_pending_retry_running(TickType_t now)
{
    uint8_t mask = s_exec.zone_off_pending_mask;
    if (mask == 0 || !s_exec.io) {
        return;
    }
    if (s_exec.zone_off_pending_retry_seen &&
        (uint32_t)(now - s_exec.zone_off_pending_retry_tick) < pdMS_TO_TICKS(ZONE_OFF_PENDING_RUNNING_RETRY_MS)) {
        return;
    }
    s_exec.zone_off_pending_retry_seen = true;
    s_exec.zone_off_pending_retry_tick = now;

    bool zone_unreadable = false;
    uint8_t owned = exec_owned_relay_mask(false, &zone_unreadable);
    if (zone_unreadable) {
        return; /* cannot attribute ownership: write nothing this cycle */
    }
    mask &= (uint8_t)~owned;
    for (uint8_t b = 0; b < 8; b++) {
        if (!(mask & (1u << b))) continue;
        relay_owner_t o = relay_authority_get_owner((uint8_t)(b + 1u));
        if (o != RELAY_OWNER_NONE && o != RELAY_OWNER_PROFILE) {
            mask &= (uint8_t)~(1u << b);
            s_exec.zone_off_pending_mask &= (uint8_t)~(1u << b);
        }
    }
    if (mask == 0) {
        return;
    }
    esp_err_t off_err = kiln_io_owner_command_set_relay_mask_authorized(mask, 0);
    if (off_err == ESP_OK) {
        /* off time: stamped by the recorder in kiln_io.c (RELAYREC) */
        s_exec.zone_off_pending_mask &= (uint8_t)~mask;
    } else {
        ESP_LOGE(PE_TAG, "pending relay OFF retry during run (mask 0x%02X) failed: %s -- will retry",
                 (unsigned)mask, esp_err_to_name(off_err));
    }
}

/* Must be called with s_exec.lock held. */
void force_all_relays_off(void)
{
    if (s_exec.state == PROFILE_EXEC_IDLE) {
        return; /* nothing loaded -- nothing to turn off */
    }
    bool terminal = (s_exec.state == PROFILE_EXEC_DONE || s_exec.state == PROFILE_EXEC_FAULTED);
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        if (!s_exec.zones[zi].active) {
            continue;
        }
        uint8_t zmask = 0;
        if (terminal && s_exec.io && zones_config_get_relay_mask(zi, &zmask)) {
            /* Firing-path audit MED-3 (the F4 filter of zone_off_pending_retry()): once the
             * run has ended and released its claim, a relay held by another owner (autotune,
             * manual, rule) is not ours to write OFF every tick. */
            uint8_t m = zmask;
            for (uint8_t b = 0; b < 8; b++) {
                if (!(zmask & (1u << b))) continue;
                relay_owner_t o = relay_authority_get_owner((uint8_t)(b + 1u));
                if (o != RELAY_OWNER_NONE && o != RELAY_OWNER_PROFILE) {
                    m &= (uint8_t)~(1u << b);
                }
            }
            if (m != zmask) {
                heater_output_force_off(&s_exec.zones[zi].heater_state);
                s_exec.zones[zi].relay_commanded_on = false;
                s_exec.zones[zi].duty = 0.0f;
                if (m != 0) {
                    esp_err_t off_err = kiln_io_owner_command_set_relay_mask_authorized(m, 0);
                    if (off_err == ESP_OK) {
                        /* off time: stamped by the recorder in kiln_io.c (RELAYREC) */
                    } else {
                        s_exec.zone_off_pending_mask |= m;
                    }
                }
                continue;
            }
        }
        force_zone_relay_off(zi);
    }
}

/* ---- Spare-relay WP-3: aux outputs (docs/SPARE_RELAY_ONOFF_PLAN.md) ----
 *
 * An aux output is a spare relay (not in any zone's relay_mask) that a
 * profile's on/off rules (target byte 8..11) switch. It deliberately has NO
 * heat claim, no K4 dependency and no CT/S3 involvement: the ESP strips aux
 * bits from the masks it sends the Pico (WP-9). It does share the zone
 * relays' kiln_io_owner write path and the global relay_authority gate.
 *
 * Must be called with s_exec.lock held. */
bool aux_apply_relay(uint8_t aux_idx, bool want_on)
{
    return aux_apply_relay_pico(aux_idx, want_on, false);
}

/* F5HOLDERFX2 LOW-3: as aux_apply_relay(), refusing an ON while the tick's Pico report says TRIPPED. */
/* SAFETYFX7 LOW-1: a DIAG that is stale (or was not received since the Pico's last reboot) cannot show a trip
 * that happened after it, so it must not PERMIT a new switch-ON. Used by the ON gates ONLY: never by an OFF,
 * fault, drop or abort path (a DIAG gap must not drop an output that is already on or abort a run). No
 * safety link bound (host/sim) means nothing to gate on. An unreadable status counts as not fresh. */
/* SAFETYFX8 I-2: the stale-DIAG warnings log once per stale episode; a fresh read (or no link) re-arms them. */
static uint8_t s_stale_logged_aux_mask;
static uint16_t s_stale_logged_seg_mask; /* SAFETYFX10 I-3: one bit per segment (PROFILE_MAX_SEGMENTS <= 16) */

/* SAFETYFX10 I-3: true exactly once per stale episode per aux / per segment (the caller logs on true). */
static bool stale_log_once_aux(uint8_t mask)
{
    if (s_stale_logged_aux_mask & mask) {
        return false;
    }
    s_stale_logged_aux_mask |= mask;
    return true;
}

static bool stale_log_once_seg(uint8_t idx)
{
    uint16_t bit = (uint16_t)(1u << idx);
    if (s_stale_logged_seg_mask & bit) {
        return false;
    }
    s_stale_logged_seg_mask |= bit;
    return true;
}

/* SAFETYFX10 I-3: a new run starts with every stale-DIAG warning re-armed. */
void profile_executor_stale_log_reset(void)
{
    s_stale_logged_aux_mask = 0;
    s_stale_logged_seg_mask = 0;
}

static bool pico_diag_stale_for_on(void)
{
    /* SAFETYFX8 I-1: NULL means "no link bound" -- host/sim, or on a target the safety link failed to start
     * (main_control_bringup.c). The latter is safe ONLY because every ON path calls relay_authority_on_blocked(NULL),
     * which blocks every ON, BEFORE this check: do not move this check ahead of that one. */
    if (!s_exec.safety) {
        s_stale_logged_aux_mask = 0;
        s_stale_logged_seg_mask = 0;
        return false;
    }
    safety_link_status_t st;
    if (safety_link_get_status(s_exec.safety, &st) != ESP_OK) {
        return true;
    }
    bool stale = !relay_authority_pico_diag_fresh(&st);
    if (!stale) {
        s_stale_logged_aux_mask = 0;
        s_stale_logged_seg_mask = 0;
    }
    return stale;
}

bool aux_apply_relay_pico(uint8_t aux_idx, bool want_on, bool pico_tripped)
{
    if (aux_idx >= AUX_OUTPUTS_COUNT) {
        return false;
    }
    uint8_t mask = (uint8_t)(1u << aux_idx);
    /* Claimed in BOTH directions and before the authority gate, same
     * reasoning as apply_relay(): a failed OFF write must stay nameable. */
    s_exec.claimed_relay_mask |= mask;

    const uint32_t off_epoch_since = kiln_io_relay_off_epoch(); /* LOW-E */
    uint32_t sources = 0;
    if (want_on && (pico_tripped || relay_authority_on_blocked(s_exec.safety, &sources))) {
        ESP_LOGW(PE_TAG, "aux relay %u WANTS ON BUT IS BLOCKED: sources 0x%02X", (unsigned)aux_idx + 1u,
                 (unsigned)sources);
        want_on = false;
    }
    /* SAFETYFX7 LOW-1: a stale DIAG refuses a NEW ON only; an aux already on is held (no drop on a DIAG gap). */
    if (want_on && !s_exec.aux[aux_idx].commanded_on && pico_diag_stale_for_on()) {
        if (stale_log_once_aux(mask)) {
            ESP_LOGW(PE_TAG, "aux relay %u WANTS ON BUT PICO DIAG IS STALE -- not switched on", (unsigned)aux_idx + 1u);
        }
        want_on = false;
    }
    static uint8_t s_write_fail_logged_mask; /* review 4 L1: log a failing write once, not every retry tick */
    bool write_ok = true; /* no io bound (host/sim) counts as ok: nothing can fail */
    if (s_exec.io) {
        esp_err_t err = kiln_io_owner_command_set_relay_mask_authorized_since(mask, want_on ? mask : 0, off_epoch_since);
        if (err != ESP_OK) {
            write_ok = false;
            if (!(s_write_fail_logged_mask & mask)) {
                ESP_LOGW(PE_TAG, "aux relay %u write failed: %s -- relay state is unknown", (unsigned)aux_idx + 1u,
                         esp_err_to_name(err));
                s_write_fail_logged_mask |= mask;
            }
        } else {
            s_write_fail_logged_mask &= (uint8_t)~mask;
            /* off time: stamped by the recorder in kiln_io.c (RELAYREC) */
        }
    }
    /* Review 4 L1: a failed write is not a transition and commanded_on keeps its last confirmed value. */
    if (!write_ok) {
        return false;
    }
    if (s_exec.aux[aux_idx].commanded_on != want_on) {
        ESP_LOGI(PE_TAG, "aux relay %u -> %s", (unsigned)aux_idx + 1u, want_on ? "ON" : "OFF");
        /* switch_count is the dashboard's "it switched" figure: a failed write (state unknown) must
         * not report a switch that never happened (review L3). */
        if (want_on && write_ok) s_exec.aux[aux_idx].switch_count++;
    }
    s_exec.aux[aux_idx].commanded_on = want_on;
    return write_ok;
}

void profile_executor_on_off_seed_hold(on_off_trigger_state_t *decide_state, float *actuated_held_s,
                                       uint8_t relay_mask)
{
    float held = relay_off_tracker_held_s(relay_mask);
    decide_state->held_s = held;
    *actuated_held_s = held;
}

void profile_executor_aux_reset_runtime(uint8_t aux_idx)
{
    on_off_trigger_state_reset(&s_exec.aux[aux_idx].trigger);
    s_exec.aux[aux_idx].actuated_on = false;
    profile_executor_on_off_seed_hold(&s_exec.aux[aux_idx].trigger, &s_exec.aux[aux_idx].held_s,
                                      (uint8_t)(1u << aux_idx));
    s_exec.aux[aux_idx].commanded_on = false;
    s_exec.aux[aux_idx].rule_reason = (uint8_t)PROFILE_EXEC_RELAY_DENIED_NONE;
}

/* The run-end OFF. Writes OFF to every aux this run took over and resets
 * their per-run state. aux_claim_mask is only cleared once the write has
 * succeeded (or there is no io to write to); a failed write leaves it set
 * and raises aux_off_pending, which the not-RUNNING branch of the tick loop
 * retries every tick. Idempotent: a second call with nothing claimed does
 * nothing, so a later manual toggle is never fought. */
void force_aux_relays_off(void)
{
    uint8_t mask = s_exec.aux_claim_mask;
    if (mask == 0) {
        s_exec.aux_off_pending = false;
        return;
    }
    bool ok = true;
    if (s_exec.io) {
        esp_err_t err = kiln_io_owner_command_set_relay_mask_authorized(mask, 0);
        if (err != ESP_OK) {
            ok = false;
            ESP_LOGE(PE_TAG, "aux run-end OFF write failed (mask 0x%02X): %s -- will retry", (unsigned)mask,
                     esp_err_to_name(err));
        } else {
            /* off time: stamped by the recorder in kiln_io.c (RELAYREC) */
        }
    }
    for (uint8_t i = 0; i < AUX_OUTPUTS_COUNT; i++) {
        if (mask & (1u << i)) {
            profile_executor_aux_reset_runtime(i);
        }
    }
    if (ok) {
        s_exec.aux_claim_mask = 0;
        s_exec.aux_off_pending = false;
    } else {
        s_exec.aux_off_pending = true;
    }
}

/* Audit AUX_OUTPUTS_SAFETY_REVIEW_2026-10-09 F1/F2. Called every executor
 * tick while NOT RUNNING, with s_exec.lock held. When a safety fault is
 * asserted (relay_authority_on_blocked(), or a cached Pico TRIPPED report (any age) passed
 * in as pico_tripped), every aux output that is on is driven OFF:
 *  - PAUSED (F1): a pause otherwise holds the last commanded aux state; that
 *    hold only lasts while nothing is faulted. Goes through aux_apply_relay()
 *    so switch_count/on_time bookkeeping stays coherent.
 *  - IDLE/DONE/FAULTED (F2): a manually switched-on aux is dropped too. There
 *    is no separate manual-on memory (the relay itself is the state), so it
 *    stays OFF after the fault clears; the operator must switch it on again.
 * Firmware does this for every wiring: aux outputs are NOT assumed to sit
 * behind K4, so K4 / the heat claim release is never what protects them. */
void profile_executor_aux_fault_drop(bool pico_tripped)
{
    static uint8_t s_last_logged_on_mask;
    static uint8_t s_fail_logged_mask;
    uint32_t sources = 0;
    bool blocked = relay_authority_on_blocked(s_exec.safety, &sources) || pico_tripped;
    if (!blocked) {
        s_last_logged_on_mask = 0;
        return;
    }
    /* Review 4 M1: candidates are every non-zone relay, not only enabled/claimed
     * aux ones: a disabled-while-ON aux or a raw dashboard spare-relay write
     * leaves the shadow ON with no config bit. */
    uint8_t zone_union = 0;
    uint8_t zone_count = zones_config_get_thermo_count();
    for (uint8_t zi = 0; zi < zone_count; zi++) {
        uint8_t zm = 0;
        if (zones_config_get_relay_mask(zi, &zm)) zone_union |= zm;
    }
    uint8_t cand = (uint8_t)(((1u << AUX_OUTPUTS_COUNT) - 1u) & ~zone_union);
    cand |= s_exec.aux_claim_mask;
    uint8_t shadow = s_exec.io ? kiln_io_get_relay_shadow(s_exec.io) : 0;
    uint8_t on_mask = 0;
    for (uint8_t i = 0; i < AUX_OUTPUTS_COUNT; i++) {
        uint8_t bit = (uint8_t)(1u << i);
        if (!(cand & bit)) continue;
        if ((shadow & bit) || s_exec.aux[i].commanded_on || s_exec.aux[i].actuated_on) on_mask |= bit;
    }
    if (on_mask == 0) {
        s_last_logged_on_mask = 0;
        return;
    }
    /* Log when the set of aux outputs being dropped changes, not every tick
     * while an OFF write keeps failing (review LOW-2). */
    if (on_mask != s_last_logged_on_mask) {
        ESP_LOGW(PE_TAG, "safety fault while not running (sources 0x%02X, pico_tripped=%d): dropping aux mask 0x%02X",
                 (unsigned)sources, (int)pico_tripped, (unsigned)on_mask);
        s_last_logged_on_mask = on_mask;
    }
    for (uint8_t i = 0; i < AUX_OUTPUTS_COUNT; i++) {
        uint8_t bit = (uint8_t)(1u << i);
        if (!(on_mask & bit)) continue;
        bool off_ok = true;
        if (s_exec.aux_claim_mask & bit) {
            off_ok = aux_apply_relay(i, false);
        } else if (s_exec.io) {
            /* manual (unclaimed) aux: plain authorized OFF write */
            esp_err_t err = kiln_io_owner_command_set_relay_mask_authorized(bit, 0);
            if (err == ESP_OK) {
                /* off time: stamped by the recorder in kiln_io.c (RELAYREC) */
                s_exec.aux[i].commanded_on = false;
            } else {
                off_ok = false;
                if (!(s_fail_logged_mask & bit)) {
                    ESP_LOGE(PE_TAG, "aux relay %u fault-drop OFF write failed: %s -- retrying each tick",
                             (unsigned)i + 1u, esp_err_to_name(err));
                }
            }
        }
        if (off_ok) {
            s_fail_logged_mask &= (uint8_t)~bit;
            s_exec.aux[i].actuated_on = false;
        } else {
            /* relay may still be energised: keep actuated_on so the dashboard
             * does not claim OFF, and retry next tick. */
            if (!(s_fail_logged_mask & bit)) {
                ESP_LOGE(PE_TAG, "aux relay %u fault-drop OFF not confirmed", (unsigned)i + 1u);
            }
            s_fail_logged_mask |= bit;
        }
    }
}

bool profile_executor_on_off_temp_unusable(const on_off_trigger_rule_t *rule, bool temp_ok)
{
    return rule->enable && rule->temp_cmp != ON_OFF_TEMP_CMP_NONE && !temp_ok;
}

/* The single producer of on_off_trigger_input_t for both the zone and the aux
 * paths. Everything the two share is derived here from s_exec: direction bit
 * from the target rate, run_running/run_paused, dwell OR quasi_dwell,
 * ramp_lock_held, segment fields, the missing-temperature fail-safe and the
 * hold-bypass flag. What genuinely differs is an input (on_off_input_params_t).
 * Must be called with s_exec.lock held. */
on_off_trigger_input_t profile_executor_build_on_off_input(const on_off_input_params_t *p, bool *bypass_hold_out)
{
    uint8_t direction_bit = (uint8_t)ON_OFF_DIR_FLAT;
    if (s_exec.target_rate_c_per_s > 0.0f) {
        direction_bit = (uint8_t)ON_OFF_DIR_HEATING;
    } else if (s_exec.target_rate_c_per_s < 0.0f) {
        direction_bit = (uint8_t)ON_OFF_DIR_COOLING;
    }
    bool run_running = (s_exec.state == PROFILE_EXEC_RUNNING);
    bool failsafe = p->failsafe_base || profile_executor_on_off_temp_unusable(&p->rule, p->temp_ok);

    on_off_trigger_input_t oin = {
        .failsafe_override = failsafe,
        .failsafe_state_on = p->src_failsafe_state_on,
        .guard_5_6_tripped = p->src_guard_5_6_tripped,
        .run_running = run_running,
        .run_paused = (s_exec.state == PROFILE_EXEC_PAUSED),
        .min_on_s = p->src_min_on_s,
        .min_off_s = p->src_min_off_s,
        .rule = p->rule,
        .current_phase_is_dwell = s_exec.dwelling || p->quasi_dwell,
        .current_direction = direction_bit,
        .temp_measurement_c = p->temp_c,
        .hyst_c = p->src_hyst_c,
        .segment_elapsed_s = (float)s_exec.segment_elapsed_s,
        .ramp_lock_held = s_exec.ramp_lock_held,
        .stretched_this_tick = p->src_stretched_this_tick,
        .segment_index = s_exec.segment_index,
        .dt_s = p->src_dt_s,
    };
    /* Mirrors on_off_trigger_decide()'s precedence levels 1-3, so a
     * safety-relevant transition is never held at the actuation layer. */
    if (bypass_hold_out) {
        *bypass_hold_out = failsafe || p->src_guard_5_6_tripped || !run_running;
    }
    return oin;
}

/* Zone call site. Authority is per zone (resolved by the caller), the
 * fail-safe state is the zone's configured one, and a FAULTED run or faulted
 * zone is a fail-safe term. Must be called with s_exec.lock held. */
on_off_trigger_input_t profile_executor_zone_on_off_input(uint8_t zi, bool failsafe_state_on, uint16_t min_on_s,
                                                           uint16_t min_off_s, float hyst_c, bool authority_blocked,
                                                           bool stretched_this_tick, float dt_s, bool *bypass_hold_out)
{
    const zone_runtime_t *z = &s_exec.zones[zi];
    on_off_input_params_t p = {
        .failsafe_base = (s_exec.state == PROFILE_EXEC_FAULTED) || z->faulted || authority_blocked,
        .src_failsafe_state_on = failsafe_state_on,
        .src_guard_5_6_tripped = z->guard_state.is_tripped &&
                             (z->guard_state.reason == THERMAL_GUARD_TRIP_MAX_TEMP ||
                              z->guard_state.reason == THERMAL_GUARD_TRIP_MIN_TEMP),
        .src_min_on_s = min_on_s,
        .src_min_off_s = min_off_s,
        .src_hyst_c = hyst_c,
        .rule = profile_resolve_on_off_rule(&s_exec.profile, zi, s_exec.segment_index),
        .quasi_dwell = z->on_off_trigger_state.quasi_dwell,
        .temp_c = z->actual_c,
        .temp_ok = z->actual_valid && !isnan(z->actual_c) && !z->rt_active, /* decision 71: no trusted reading in ride-through -> fail-safe */
        .src_stretched_this_tick = stretched_this_tick,
        .src_dt_s = dt_s,
    };
    return profile_executor_build_on_off_input(&p, bypass_hold_out);
}

/* Aux call site. Authority is the global relay-authority block (resolved by
 * the caller), the fail-safe state is fixed OFF (owner decision), the
 * temperature comes from the entry's tc_zone, and there is no FAULTED term:
 * the aux tick runs only while RUNNING, and a fault leaves RUNNING through
 * exec_enter_terminal_state(), whose force_aux_relays_off() is the aux
 * fail-safe for that path. cfg_ok false (entry unreadable) is a fail-safe.
 * Must be called with s_exec.lock held. */
on_off_trigger_input_t profile_executor_aux_on_off_input(uint8_t aux_idx, const aux_output_t *ax, bool cfg_ok,
                                                          bool authority_blocked, bool stretched_this_tick,
                                                          float dt_s, bool *bypass_hold_out)
{
    const zone_runtime_t *tz = (cfg_ok && ax->tc_zone < MAX31856_CHANNEL_COUNT) ? &s_exec.zones[ax->tc_zone] : NULL;
    bool temp_ok = tz && tz->active && !tz->faulted && tz->actual_valid && !tz->rt_active; /* decision 71 */
    on_off_input_params_t p = {
        .failsafe_base = !cfg_ok || authority_blocked,
        .src_failsafe_state_on = false, /* aux fail-safe is fixed OFF (owner decision) */
        .src_guard_5_6_tripped = tz && tz->active && tz->guard_state.is_tripped &&
                             (tz->guard_state.reason == THERMAL_GUARD_TRIP_MAX_TEMP ||
                              tz->guard_state.reason == THERMAL_GUARD_TRIP_MIN_TEMP),
        .src_min_on_s = (ax->min_on_s > 0) ? ax->min_on_s : (uint16_t)AUX_MIN_ON_OFF_S_DEFAULT,
        .src_min_off_s = (ax->min_off_s > 0) ? ax->min_off_s : (uint16_t)AUX_MIN_ON_OFF_S_DEFAULT,
        .src_hyst_c = (ax->hyst_c > 0.0f) ? ax->hyst_c : AUX_HYST_C_DEFAULT,
        .rule = profile_resolve_on_off_rule(&s_exec.profile, (uint8_t)(PROFILE_RULE_TARGET_AUX_BASE + aux_idx),
                                            s_exec.segment_index),
        .quasi_dwell = s_exec.aux[aux_idx].trigger.quasi_dwell,
        .temp_c = temp_ok ? tz->actual_c : 0.0f,
        .temp_ok = temp_ok,
        .src_stretched_this_tick = stretched_this_tick,
        .src_dt_s = dt_s,
    };
    return profile_executor_build_on_off_input(&p, bypass_hold_out);
}

/* Evaluates every claimed aux for the current segment. Same decision core
 * and actuation gate as an on/off zone (profile_executor_on_off_zone_tick()),
 * with an aux's own inputs: its tc_zone's reading for a temperature axis, the
 * entry's hyst/min-on/min-off, fail-safe fixed OFF. Anything that cannot be
 * evaluated safely (config unreadable, temperature rule with no usable
 * thermocouple, global authority block, faulted run) is the fail-safe
 * override: OFF, hold bypassed. Called only while RUNNING; PAUSED does not
 * reach it, which is what makes a pause hold the last aux state. */
void profile_executor_aux_tick(float dt_s, bool stretched_this_tick, uint8_t relays_on_count, uint8_t cap)
{
    profile_executor_aux_tick_pico(dt_s, stretched_this_tick, relays_on_count, cap, false);
}

/* F5HOLDERFX2 LOW-3: pico_tripped (the tick's cached Pico TRIPPED report, any age) is treated like an authority block
 * for every ON; OFF is never gated. */
void profile_executor_aux_tick_pico(float dt_s, bool stretched_this_tick, uint8_t relays_on_count, uint8_t cap,
                                    bool pico_tripped)
{
    if (s_exec.aux_claim_mask == 0) {
        return;
    }
    uint8_t enabled_now = aux_outputs_cfg_enabled_mask();
    uint32_t sources = 0;
    bool authority_blocked = relay_authority_on_blocked(s_exec.safety, &sources) || pico_tripped;

    for (uint8_t i = 0; i < AUX_OUTPUTS_COUNT; i++) {
        uint8_t bit = (uint8_t)(1u << i);
        if (!(s_exec.aux_claim_mask & bit)) {
            continue;
        }
        if (!(enabled_now & bit)) {
            /* Disabled (or conflicted) after the run started: stop driving
             * it, and open it once if we had it closed. */
            if (s_exec.aux[i].commanded_on || s_exec.aux[i].actuated_on) {
                if (!aux_apply_relay(i, false)) {
                    /* Firing-path audit LOW-2: keep the commanded/actuated state so the
                     * next tick retries the OFF instead of forgetting a closed relay. */
                    continue;
                }
            }
            profile_executor_aux_reset_runtime(i);
            continue;
        }
        aux_output_t ax;
        bool cfg_ok = aux_outputs_cfg_get((uint8_t)(i + 1u), &ax);
        if (!cfg_ok) {
            memset(&ax, 0, sizeof(ax));
            ax.tc_zone = AUX_TC_ZONE_NONE;
        }
        bool bypass_hold = false;
        /* SAFETYFX8 LOW-2: a stale DIAG will refuse this aux's NEW ON inside aux_apply_relay_pico(); feed it into the
         * trigger as a block now so actuated_on/held_s/min_on follow the real (OFF) state and rule_reason says why.
         * An aux already on is never blocked by staleness (held). */
        bool stale_hold = !s_exec.aux[i].commanded_on && pico_diag_stale_for_on();
        bool blocked_i = authority_blocked || stale_hold;
        on_off_trigger_input_t oin = profile_executor_aux_on_off_input(i, &ax, cfg_ok, blocked_i,
                                                                       stretched_this_tick, dt_s, &bypass_hold);
        bool failsafe = oin.failsafe_override;
        on_off_zone_tick_result_t r = profile_executor_on_off_zone_tick(
            &s_exec.aux[i].trigger, &s_exec.aux[i].actuated_on, &s_exec.aux[i].held_s, &oin, bypass_hold,
            relays_on_count, cap);
        if (r.cap_denied) {
            ESP_LOGW(PE_TAG, "aux relay %u denied this tick: max_simultaneous_relays (%u) already reached",
                     (unsigned)i + 1u, (unsigned)cap);
        }
        if (r.actuated_on) {
            relays_on_count++;
        }
        /* Same precedence as the zones' relay_denied_reason: authority, then
         * the cap, then (aux only) an unevaluable input, then no rule. */
        if (r.actuated_on) {
            s_exec.aux[i].rule_reason = (uint8_t)PROFILE_EXEC_RELAY_DENIED_NONE;
        } else if (blocked_i) {
            s_exec.aux[i].rule_reason = (uint8_t)PROFILE_EXEC_RELAY_DENIED_AUTHORITY;
        } else if (r.cap_denied) {
            s_exec.aux[i].rule_reason = (uint8_t)PROFILE_EXEC_RELAY_DENIED_LOAD_CAP;
        } else if (failsafe) {
            s_exec.aux[i].rule_reason = (uint8_t)PROFILE_EXEC_RELAY_DENIED_AUX_FAILSAFE;
        } else if (!oin.rule.enable) {
            s_exec.aux[i].rule_reason = (uint8_t)PROFILE_EXEC_RELAY_DENIED_ON_OFF_NO_RULE;
        } else {
            s_exec.aux[i].rule_reason = (uint8_t)PROFILE_EXEC_RELAY_DENIED_NONE;
        }
        aux_apply_relay_pico(i, r.actuated_on, pico_tripped);
        if (s_exec.aux[i].commanded_on && dt_s > 0.0f) s_exec.aux[i].on_time_s += dt_s;
    }
}

/* Hands every relay this run ever claimed (claimed_relay_mask, see
 * apply_relay()'s comment) back to RELAY_OWNER_NONE. profile_executor_halt()
 * already did this on its own exit path; this is the SAME release, called
 * from every OTHER path that leaves RUNNING/PAUSED for a state that is not
 * "still an in-progress run" -- normal completion (DONE), a guard trip
 * (FAULTED, all three escalate_guard_trip() branches that set it), and the
 * watchdog's own forced FAULTED transition. Before this existed, only
 * halt() released the claim, so a run that finished on its own or faulted
 * kept every relay it touched tagged RELAY_OWNER_PROFILE until an operator
 * explicitly dismissed it -- confirmed on the bench: a guard-1 fault ended a
 * firing and relay 1 was still refused to /api/relay, the LCD Temperature
 * page and the UART bridge as "owned by a running profile" with no profile
 * running. relay_authority_release_mask() is a plain overwrite (see
 * relay_authority.c), so calling this and then having halt() call it again
 * later (an operator dismissing the same FAULTED/DONE run) is harmless --
 * releasing an already-released mask changes nothing.
 *
 * Deliberately NOT called from profile_executor_pause(): a paused run is
 * still a run in progress by TODO.md section 0's own reasoning (it hands the
 * claim to RELAY_OWNER_MANUAL instead of releasing it) -- releasing here
 * would let a manual command fight a firing that is one profile_executor_
 * resume() away from driving those same relays again. Must be called with
 * s_exec.lock held. */
void release_profile_relay_claim(void)
{
    relay_authority_release_mask(s_exec.claimed_relay_mask);
    /* The per-zone claim (relay_authority.h) taken atomically in
     * profile_executor_run(), right before the whole-board heat claim just
     * below -- see that call site's own doc comment for why it exists and
     * why it must be released here too. s_exec.profile.zone_mask is still
     * this run's own zone_mask (unchanged since profile_executor_run() set
     * it; a live edit can change segment content but never zone_mask -- see
     * live_edit_check_window()). Safe unconditionally, same no-op-if-never-
     * held reasoning as the call below: clearing a bit already clear changes
     * nothing. */
    relay_authority_zone_claim_end(RELAY_HEAT_ZONE_CLAIM_PROFILE, s_exec.profile.zone_mask);
    /* The shared heat claim (relay_authority.h) taken atomically right
     * before this run's s_exec.state was set to RUNNING -- see
     * profile_executor_run()'s own comment at that call site. Safe to call
     * unconditionally: relay_authority_heat_zone_claim_end() is a no-op if
     * this run never actually held it (refused before reaching that point).
     * Every path that leaves RUNNING/PAUSED for good funnels through this
     * function except profile_executor_halt(), which releases it directly
     * alongside its own relay_authority_release_mask() call for the same
     * reason it doesn't call this whole function (see halt()'s comment). */
    relay_authority_heat_zone_claim_end(RELAY_HEAT_ZONE_CLAIM_PROFILE);
    /* ...and give K4 back too. Every terminal transition out of RUNNING/
     * PAUSED except profile_executor_halt() (which does it inline, alongside
     * its own duplicate of the two calls above, for the reason its comment
     * gives) funnels through here -- normal completion, all three
     * escalate_guard_trip() branches, and the watchdog's forced FAULTED
     * transition -- so this is the single release point for the firing's
     * heat-enable request. Called AFTER force_all_relays_off()/
     * force_zone_relay_off() at every one of those sites: dropping the zone
     * relay is never gated on, or delayed by, giving K4 back
     * (heat_enable.h's ordering rule). Idempotent, so calling it on a path
     * that never acquired costs nothing. */
    if (s_exec.state == PROFILE_EXEC_DONE && s_exec.weld_end_pending) { /* WELD-REPORT: a DONE end of a checked firing keeps K4 for the end check (exec_weld_end_tick() gives it back within the window) */
        s_exec.weld_end_since = s_exec.weld_end_prev = xTaskGetTickCount();
        return;
    }
    heat_enable_release(HEAT_ENABLE_CLAIMANT_PROFILE);
}

/* ---- TODO relay/IO segments (owner's request, profiles_http.h's
 * profile_seg_kind_t doc comment) ---------------------------------------
 *
 * These four functions are the executor-side half of the feature: applying
 * a segment's command, and force-releasing it on every path that leaves
 * RUNNING. All four must be called with s_exec.lock held, same as every
 * other s_exec-touching static in this file. */

/* Second, independent zone-ownership check (the storage-side one is
 * profiles_http.c's profile_relay_is_zone_owned(), run at save time) -- a
 * relay can be reassigned to a zone AFTER a profile was saved, same
 * reload-time hazard zones_http.c's relay_mask comment and rules_task.c's
 * compute_heater_relay_mask() both already document for the rule engine,
 * and the exact reason the ramp-ceiling feasibility check just above this
 * function's call site is ALSO re-run at start rather than trusted from
 * save time. relay_1_4 is 1-based. */
bool relay_io_target_is_zone_owned(uint8_t relay_1_4, uint8_t *out_zone_index)
{
    uint8_t bit = (uint8_t)(1u << (relay_1_4 - 1u));
    uint8_t zone_count = zones_config_get_thermo_count();
    for (uint8_t zi = 0; zi < zone_count; zi++) {
        uint8_t zone_mask = 0;
        if (zones_config_get_relay_mask(zi, &zone_mask) && (zone_mask & bit) != 0) {
            if (out_zone_index) *out_zone_index = zi;
            return true;
        }
    }
    return false;
}

/* F5HOLDERFX MED-1: drop the pending gated-ON request of every other active segment on `target`. */
static void io_segs_clear_wants_on_others(uint8_t except_idx, uint8_t target)
{
    for (uint8_t j = 0; j < PROFILE_MAX_SEGMENTS; j++) {
        io_seg_runtime_t *o = &s_exec.io_segs[j];
        if (j != except_idx && o->active && o->target == target) {
            o->wants_on = false;
        }
    }
}

/* Applies segment `idx`'s command once and starts tracking it. Called the
 * first tick segment_index reaches a RELAY_IO segment (see the
 * segment-stepping block) -- never re-applied on later ticks while the same
 * segment is still current, so a manual override of a NON-BLOCKING segment's
 * relay in between is possible but is also exactly what relay_authority's
 * ownership claim below exists to prevent for the blocking/relay case. */
void io_seg_start(uint8_t idx, const profile_segment_t *seg)
{
    io_seg_start_pico(idx, seg, false);
}

/* F5HOLDERFX2 LOW-3: as io_seg_start(), refusing an ON while the tick's fresh Pico report says TRIPPED. */
void io_seg_start_pico(uint8_t idx, const profile_segment_t *seg, bool pico_tripped)
{
    io_seg_start_since_pico(idx, seg, kiln_io_relay_off_epoch(), pico_tripped); /* LOW-E: before the start decision */
}

/* As io_seg_start(), with the all-off epoch sampled by the caller before its own gate decision. */
void io_seg_start_since(uint8_t idx, const profile_segment_t *seg, uint32_t off_epoch_since)
{
    /* Warm-replay start (profile_executor_run.c) has no tick Pico report; it is gated by
     * relay_authority_start_blocked() just before, which (F5HOLDERFX3 LOW-1) refuses a fresh Pico TRIPPED. */
    io_seg_start_since_pico(idx, seg, off_epoch_since, false);
}

void io_seg_start_since_pico(uint8_t idx, const profile_segment_t *seg, uint32_t off_epoch_since, bool pico_tripped)
{
    io_seg_runtime_t *r = &s_exec.io_segs[idx];
    memset(r, 0, sizeof(*r));
    r->active = true;
    r->is_relay = (seg->io_target >= PROFILE_IO_TARGET_RELAY_BASE) &&
                  (seg->io_target < PROFILE_IO_TARGET_RELAY_BASE + KILN_IO_RELAY_COUNT);
    /* F5HOLDERFX MED-1: newest request wins -- an earlier still-active segment on this output must
     * not retry its gate-dropped ON over this segment's command, nor switch it on again after a pause. */
    if (seg->io_state == 0) {
        io_segs_clear_wants_on_others(idx, seg->io_target);
    }
    r->target = seg->io_target;
    r->blocking = seg->io_blocking != 0;
    r->state_on = seg->io_state != 0;
    r->wants_on = r->state_on;
    exec_publish_step_relay_mask(); /* before the write below closes the contact */
    r->leave_on_at_end = seg->io_leave_on_at_end != 0;
    r->remaining_s = (float)(seg->dwell_min * 60u);

    if (r->is_relay) {
        uint8_t bit = (uint8_t)(1u << (r->target - PROFILE_IO_TARGET_RELAY_BASE));
        /* Same claim-before-write discipline apply_relay() uses: claimed the
         * moment this run can name the bit, in both directions, so the sweep
         * below can always account for it even if the write itself fails. */
        s_exec.claimed_relay_mask |= bit;
        relay_authority_claim_mask(bit, RELAY_OWNER_PROFILE);
        /* Review EXECTEST INFO-1: a relay_authority source (safety link down, PC link, APP latch...)
         * can rise mid-run WITHOUT faulting the executor (the watchdog aborts only after sustained
         * silence), and this write is AUTHORIZED (ungated by the owner). Gate the ON here the way
         * apply_relay()/aux_apply_relay() do: drive OFF instead, and say so. Retried each tick by
         * io_segs_retry_on() through the same gate (plus a fresh Pico TRIPPED refusal), never ungated. */
        bool drive_on = r->state_on;
        uint32_t blocked_sources = 0;
        if (drive_on && (pico_tripped || relay_authority_on_blocked(s_exec.safety, &blocked_sources))) {
            ESP_LOGW(PE_TAG, "relay/IO segment %u: relay %u WANTS ON BUT IS BLOCKED: sources 0x%02X -- commanded OFF",
                     idx + 1, r->target, (unsigned)blocked_sources);
            drive_on = false;
            r->state_on = false; /* F5HOLDER LOW-4: physical truth; wants_on keeps the request for the gated retry */
        } else if (drive_on && pico_diag_stale_for_on()) {
            /* SAFETYFX7 LOW-1: stale DIAG refuses the ON; wants_on keeps it for the retry once DIAG is fresh. */
            if (stale_log_once_seg(idx)) {
                ESP_LOGW(PE_TAG, "relay/IO segment %u: relay %u WANTS ON BUT PICO DIAG IS STALE -- commanded OFF",
                         idx + 1, r->target);
            }
            drive_on = false;
            r->state_on = false;
        }
        exec_publish_step_relay_mask(); /* the gate may have dropped the ON */
        if (s_exec.io) {
            esp_err_t err = kiln_io_owner_command_set_relay_mask_authorized_since(bit, drive_on ? bit : 0, off_epoch_since);
            if (err != ESP_OK) {
                ESP_LOGW(PE_TAG, "relay/IO segment %u: relay %u write failed: %s -- state is unknown",
                         idx + 1, r->target, esp_err_to_name(err));
            } else {
                /* Review LOW-1: a successful write supersedes an earlier failed OFF recorded by io_seg_finish();
                 * left set, zone_off_pending_retry() would later turn a leave_on_at_end relay OFF. */
                s_exec.zone_off_pending_mask &= (uint8_t)~bit;
            }
        }
    } else if (s_exec.io) {
        esp_err_t err = kiln_io_owner_command_set_io(r->target - PROFILE_IO_TARGET_IO_BASE + 1u, r->state_on);
        if (err != ESP_OK) {
            ESP_LOGW(PE_TAG, "relay/IO segment %u: IO_%u write failed: %s -- state is unknown",
                     idx + 1, r->target - PROFILE_IO_TARGET_IO_BASE + 1u, esp_err_to_name(err));
        }
    }
    ESP_LOGI(PE_TAG, "relay/IO segment %u: %s %u %s%s (%s, %lus hold)", idx + 1,
             r->is_relay ? "relay" : "IO_", r->is_relay ? r->target : (uint8_t)(r->target - PROFILE_IO_TARGET_IO_BASE + 1u),
             r->state_on ? "ON" : "OFF", (r->wants_on && !r->state_on) ? " (ON dropped by gate, will retry)" : "", r->blocking ? "blocking" : "non-blocking",
             (unsigned long)seg->dwell_min * 60u);
}

/* Ends segment `idx`'s command -- either commanding it off, or (only when
 * honor_leave_on is true AND the segment itself asked for it via
 * leave_on_at_end) leaving it exactly as last commanded and handing
 * ownership back to NONE so it becomes an ordinary, manually-reachable
 * relay/IO from this point on, same as if an operator had always owned it.
 *
 * honor_leave_on is true ONLY on the clean DONE path (see the
 * segment-stepping block and force_all_relays_off()'s caller in the main
 * tick loop). It is deliberately FALSE on every other path that can call
 * this -- profile_executor_halt(), a global or per-zone guard trip
 * escalating to FAULTED, and the guard-9/watchdog stale-tick and safety-trip
 * force-offs -- because those are all abnormal-stop paths where the safe
 * default (relay actually goes off) must win over a per-segment convenience
 * preference, regardless of what the segment asked for. Only a clean,
 * intentional "the schedule finished exactly as planned" end honors the
 * owner's flag; every other ending is treated the same as the flag's own
 * default (off). A natural mid-run timeout (io_segs_tick() below) also
 * always passes false: the segment finished on its own, which is not "the
 * profile ended while it was still running" at all. */
void io_seg_finish(uint8_t idx, bool honor_leave_on)
{
    io_seg_runtime_t *r = &s_exec.io_segs[idx];
    if (!r->active) {
        return;
    }
    bool leave_on = honor_leave_on && r->leave_on_at_end && r->state_on;

    /* RELAYSTEP L4 (IO lines too, STEPCLOCK review): another still-active step on this relay that wants it ON (and holds it ON) keeps it
     * closed: the relay opens when the LAST step that wants it ON ends. An explicit OFF step that starts later
     * has already cleared the older steps' wants_on (io_seg_start), so a later OFF wins.
     * other_wants: such a step whose ON is still held back by the gate. The relay is opened below, but the claim
     * and that step's request stay, so io_segs_retry_on() closes it once the gate allows (also across a pause). */
    bool other_wants = false;
    for (uint8_t j = 0; j < PROFILE_MAX_SEGMENTS; j++) {
        const io_seg_runtime_t *o = &s_exec.io_segs[j];
        if (j != idx && o->active && o->target == r->target && o->wants_on) {
            if (o->state_on) {
                r->active = false;
                exec_publish_step_relay_mask();
                return;
            }
            other_wants = true;
        }
    }
    if (other_wants) {
        leave_on = false;
    }

    if (r->is_relay) {
        uint8_t bit = (uint8_t)(1u << (r->target - PROFILE_IO_TARGET_RELAY_BASE));
        if (leave_on) {
            /* Review LOW-1: the owner's explicit leave-ON wins over any stale pending OFF. */
            s_exec.zone_off_pending_mask &= (uint8_t)~bit;
        }
        if (!leave_on && s_exec.io) {
            esp_err_t err = kiln_io_owner_command_set_relay_mask_authorized(bit, 0);
            if (err != ESP_OK) {
                ESP_LOGE(PE_TAG, "relay/IO segment %u: force-off of relay %u failed: %s -- sweep_unowned_relays() "
                              "will keep retrying",
                         idx + 1, r->target, esp_err_to_name(err));
                /* Firing-path audit MED-1: record the failed OFF so zone_off_pending_retry()
                 * (every non-RUNNING tick) and zone_off_pending_retry_running() keep
                 * retrying it after the claim below is dropped. */
                s_exec.zone_off_pending_mask |= bit;
            }
        }
        /* Either way this run is done naming this bit: on the off path
         * nothing more needs it; on the leave-on path an unowned energized
         * relay is intentional (the owner's explicit opt-in) and must NOT be
         * reported by sweep_unowned_relays() as a stray -- see that
         * function's own doc comment on claimed_relay_mask. Releasing the
         * relay_authority claim in both cases means the relay is reachable
         * from /api/relay and the UART bridge again either way, exactly as
         * if no profile had ever touched it. */
        if (!other_wants) { /* F5HOLDERFX MED-1: released only when no step may still retry it ON, so never unowned */
            s_exec.claimed_relay_mask &= (uint8_t)~bit;
            relay_authority_release_mask(bit);
        }
    } else if (!leave_on && s_exec.io) {
        esp_err_t err = kiln_io_owner_command_set_io(r->target - PROFILE_IO_TARGET_IO_BASE + 1u, false);
        if (err != ESP_OK) {
            ESP_LOGE(PE_TAG, "relay/IO segment %u: force-off of IO_%u failed: %s", idx + 1,
                     r->target - PROFILE_IO_TARGET_IO_BASE + 1u, esp_err_to_name(err));
        }
    }
    if (leave_on) {
        ESP_LOGW(PE_TAG, "relay/IO segment %u left ON at run end (leave_on_at_end) -- now unowned, reachable "
                      "manually",
                 idx + 1);
    }
    r->active = false;
    exec_publish_step_relay_mask();
}

/* Sweeps every segment this run has ever started -- the DONE/FAULTED/HALT/
 * stale-tick backstop, analogous to force_all_relays_off() for zone relays.
 * Safe to call every tick regardless of state: io_seg_finish() is a no-op
 * for a segment that is already inactive, so repeated calls (e.g. every tick
 * of a PAUSED or FAULTED run, or every tick after DONE) cost nothing once
 * the sweep has actually finished. */
void io_segs_force_all_off(bool honor_leave_on)
{
    for (uint8_t i = 0; i < PROFILE_MAX_SEGMENTS; i++) {
        s_exec.io_segs[i].resume_pending = false; /* any non-pause stop cancels a segment kept across a pause */
        io_seg_finish(i, honor_leave_on);
    }
}

/* AUDIT_CONTROL_EXECUTOR MED-2: the PAUSED-tick sweep. Forces every active segment OFF exactly as
 * io_segs_force_all_off(false) does, but a non-blocking segment with time left is remembered
 * (resume_pending, remaining_s kept) so io_segs_resume_pending() can restart it on resume. A blocking
 * segment is restarted by the segment-stepping block itself. Idempotent: an already-finished segment is
 * skipped, so repeated PAUSED ticks keep the remembered state. s_exec.lock held. */
void io_segs_pause_all_off(void)
{
    for (uint8_t i = 0; i < PROFILE_MAX_SEGMENTS; i++) {
        io_seg_runtime_t *r = &s_exec.io_segs[i];
        if (r->active && !r->blocking && r->remaining_s > 0.0f) {
            float remaining = r->remaining_s;
            bool want_on = r->wants_on;
            io_seg_finish(i, false);
            r->remaining_s = remaining;
            r->resume_on = want_on;
            r->resume_pending = true;
        } else {
            io_seg_finish(i, false);
        }
    }
}

/* Restarts every non-blocking segment a pause kept (see io_segs_pause_all_off()), with its remaining
 * time, through the same gated start path a fresh segment uses (authority gate, Pico TRIPPED and stale
 * DIAG refusals all apply). Called once per RUNNING tick before io_segs_tick(); a no-op unless a pause
 * left something pending. s_exec.lock held. */
void io_segs_resume_pending(bool pico_tripped)
{
    for (uint8_t i = 0; i < PROFILE_MAX_SEGMENTS; i++) {
        io_seg_runtime_t saved = s_exec.io_segs[i];
        if (!saved.resume_pending || saved.active) {
            continue;
        }
        profile_segment_t seg;
        memset(&seg, 0, sizeof(seg));
        seg.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
        seg.io_target = saved.target;
        seg.io_state = saved.resume_on ? 1 : 0;
        seg.io_blocking = 0;
        seg.io_leave_on_at_end = saved.leave_on_at_end ? 1 : 0;
        io_seg_start_pico(i, &seg, pico_tripped); /* memsets the slot, clearing resume_pending */
        s_exec.io_segs[i].remaining_s = saved.remaining_s;
        ESP_LOGI(PE_TAG, "relay/IO segment %u resumed after pause with %.0f s remaining", i + 1, (double)saved.remaining_s);
    }
}

/* Ticks every ACTIVE, NON-BLOCKING segment's own hold timer, independent of
 * which ramp/dwell segment segment_index currently points at -- this is what
 * "runs alongside the next segment" actually means at 1Hz: the timer keeps
 * counting down no matter how many other segments the shared schedule moves
 * through while it does. A natural (in-run) expiry always force-offs
 * (honor_leave_on=false) -- see io_seg_finish()'s doc comment for why that is
 * correct and not merely the safe default. Must be called once per RUNNING
 * tick, with s_exec.lock held. */
void io_segs_tick(float dt_s)
{
    for (uint8_t i = 0; i < PROFILE_MAX_SEGMENTS; i++) {
        io_seg_runtime_t *r = &s_exec.io_segs[i];
        if (!r->active || r->blocking) {
            continue; /* a blocking segment is finished by the segment-stepping block itself */
        }
        r->remaining_s -= dt_s;
        if (r->remaining_s <= 0.0f) {
            io_seg_finish(i, false);
        }
    }
}

/* F5HOLDER LOW-4 / F5HOLDERFX2 LOW-1: retry gate-dropped relay ONs. Called once per RUNNING tick as the LAST
 * relay-writing step of the RUNNING body (after segment stepping, zone loop, thermal guards, aux tick and the
 * mode-state check), so a guard trip that tick never leaves an ON write after it. Refuses
 * while the authority gate is blocked OR a cached Pico TRIPPED report (any age) is pending (fail-safe). s_exec.lock held. */
void io_segs_retry_on(bool pico_tripped)
{
    if (!s_exec.io || pico_tripped) {
        return;
    }
    for (uint8_t i = 0; i < PROFILE_MAX_SEGMENTS; i++) {
        io_seg_runtime_t *r = &s_exec.io_segs[i];
        if (!(r->active && r->is_relay && r->wants_on)) {
            continue;
        }
        /* Also when the step believes it is ON but the relay is known to be open (failed start write, expander
         * repair, all-off): zones and spare outputs are rewritten every tick, a step only here. */
        if (r->state_on &&
            (kiln_io_get_relay_shadow(s_exec.io) & (uint8_t)(1u << (r->target - PROFILE_IO_TARGET_RELAY_BASE))) != 0) {
            continue;
        }
        if (relay_io_target_is_zone_owned(r->target, NULL)) {
            continue; /* never re-close a relay a zone has taken since the start check */
        }
        const uint32_t off_epoch_since = kiln_io_relay_off_epoch();
        uint32_t blocked_sources = 0;
        if (relay_authority_on_blocked(s_exec.safety, &blocked_sources) || pico_diag_stale_for_on()) {
            continue;
        }
        uint8_t bit = (uint8_t)(1u << (r->target - PROFILE_IO_TARGET_RELAY_BASE));
        const bool was_on = r->state_on;
        r->state_on = true;
        exec_publish_step_relay_mask(); /* before the write closes the contact, so the link never reports it as heat */
        if (kiln_io_owner_command_set_relay_mask_authorized_since(bit, bit, off_epoch_since) != ESP_OK) {
            r->state_on = was_on;
            exec_publish_step_relay_mask();
        } else {
            s_exec.zone_off_pending_mask &= (uint8_t)~bit;
            ESP_LOGI(PE_TAG, "relay/IO segment %u: relay %u ON applied after the authority block cleared", i + 1, r->target);
        }
    }
}

/* Every transition out of RUNNING/PAUSED -- and, since the 2026-09-24
 * halt-clear follow-up, an operator halt out of any state -- into IDLE,
 * FAULTED or DONE must leave s_exec in a state exec_mode_state_check()
 * accepts -- rule 5 forbids dwelling==true outside RUNNING/PAUSED, and
 * ramp_lock_held has the same "only meaningful mid-run" lifetime (set only
 * inside the RUNNING segment-stepping block, cleared only at profile_
 * executor_run()'s own start -- profile_executor_run.c:414). Both are
 * per-run scratch state with no meaning once the run has left RUNNING/
 * PAUSED, so both are cleared here rather than left for the next profile_
 * executor_run() to paper over.
 * docs/audits/profile_executor_panic_2026-09-24.md: six call sites used to
 * set s_exec.state directly and never cleared dwelling, which let a guard
 * trip mid-dwell reach exec_mode_state_check()'s rule-5 assert on the very
 * same tick and abort() the task.
 *
 * Follow-up (same audit, halt-clear pass): the IDLE transition (reached
 * only via profile_executor_halt()) also clears every zone's `active` flag
 * here, so rule 4 ("no active zone while IDLE") is true by construction
 * rather than merely unreachable-today (see that rule's own "Correction,
 * audit 2026-09-24" comment in profile_executor_internal.h's big table).
 *
 * IDLE ONLY -- FAULTED and DONE must keep `active` (review of the halt-clear
 * pass). A FAULTED/DONE run is still a loaded run, and several readers need
 * to know which zones it used AFTER this call returns:
 *   - force_all_relays_off() iterates active zones -- both DONE call sites
 *     (profile_executor.c) call it right after this, and every later
 *     non-RUNNING tick calls it again; clearing here would make it a no-op
 *     and leave relays commanded on. exec_handle_mode_state_violation()
 *     (also profile_executor.c) depends on the same behavior on its own
 *     FAULTED transition -- it calls io_segs_force_all_off(false) right
 *     after this, the same as every other FAULTED path.
 *   - firing_stats_maybe_finalize() -> firing_stats_build_record() copies
 *     z->active into the persisted record on the NEXT tick; clearing here
 *     would persist an empty record and feed adaptive_tune_run_end() nothing.
 *   - profile_executor_get_status() (-> dashboard_json.c, uart_bridge_ext_
 *     control.c) reports per-zone faulted/fault_reason/fault_guard only for
 *     active zones while FAULTED/DONE -- "which zone faulted" would vanish.
 *   - clear_this_runs_faults() (halt() dismissing a FAULTED run) releases a
 *     per-zone relay_authority block only for active zones; clearing here
 *     would leave that block latched after the dismiss.
 * halt() runs all of those before calling this with IDLE, so clearing at
 * IDLE loses nothing.
 *
 * Must be called with s_exec.lock held, same precondition as
 * escalate_guard_trip() below and every other s_exec-touching static in this
 * file. */
void exec_enter_terminal_state(profile_exec_state_t st)
{
    s_exec.state = st;
    s_exec.dwelling = false;
    s_exec.ramp_lock_held = false;
    s_exec.schedule_held = false;
    s_exec.wzr_cand = 0;
    s_exec.wzr_backoff_mask = 0;
    s_exec.lb_seg = 0; s_exec.lb_verdict_mask = 0; s_exec.lb_defer_tick = false; s_exec.pause_end_waited = false; s_exec.pk_defer = false; s_exec.sagw_used_s = 0.0f; s_exec.sagw_last_s = -1.0f; s_exec.sagw_mask = 0u; /* LEADBACK round 3: no latch outlives the run */
    s_exec.wzr_low_c = 0.0f;
    s_exec.wzr_nocand_s = 1.0e9f;
    s_exec.wzr_finish_req = false; /* weaktop: a pending heating end never outlives the run */
    s_exec.wzr_lowered = false;
    for (uint8_t wzi = 0; wzi < MAX31856_CHANNEL_COUNT; wzi++) { thermal_guard_probe_clear(&s_exec.zones[wzi].guard_state); /* G1QUICK-M4: no below-rail probe outlives the run */ s_exec.zones[wzi].guard_state.g1_proof_s = 0.0f; /* round 4: nor the alive proof */ s_exec.zones[wzi].lead_backoff_c = 0.0f; s_exec.zones[wzi].wzr_defer_s = 0.0f; s_exec.zones[wzi].wzr_defer_dropped = false; s_exec.zones[wzi].ds_ema_c = NAN; s_exec.zones[wzi].ds_pending = s_exec.zones[wzi].ds_marked = false; } /* weaktop: no lead offset or rule deferral outlives the run */
    witness_rec_look_clear(&s_exec.witness); /* WP11: no look prompt outlives the run (stop, abort, fault, done) */
    /* Spare-relay WP-3, owner decision: a run end (complete, stop, abort,
     * fault) turns every aux OFF. This helper is the one funnel every such
     * transition already goes through (DONE x2, the three escalate_guard_trip
     * branches, the watchdog FAULTED, fault_halt, and halt()'s IDLE), so the
     * OFF lives here rather than at each call site. */
    force_aux_relays_off();
    if (st == PROFILE_EXEC_IDLE) {
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            s_exec.zones[zi].active = false;
        }
    }
}

/* L3: "zone N: <guard text>" for the run fault text. The guard text can be 95 characters and a 96 byte field takes only 95, so when the zone
 * lead-in does not fit the text is kept whole and the lead-in dropped: a fault text is never cut in the middle. */
static void exec_fault_text(char *dst, size_t cap, unsigned zone_1based, const char *detail)
{
    const int n = snprintf(dst, cap, "zone %u: %s", zone_1based, detail);
    if (n < 0 || (size_t)n >= cap) {
        snprintf(dst, cap, "%s", detail);
    }
}

/* Escalation policy (TODO.md 6A.6, "decide which -- see 6A.6"): guards whose
 * failure mode is severe/board-wide (a welded relay, an out-of-range
 * reading, an electrically faulted sensor) assert the GLOBAL fault source,
 * which blocks every zone via relay_authority_on_blocked() and faults the
 * WHOLE run, not just the tripping zone. Guards whose failure mode is
 * specific to one zone's physics only block that zone, via
 * relay_authority_zone_blocked()'s per-zone mask -- the run continues for
 * any other still-healthy active zone UNLESS
 * zones_config_get_continue_on_zone_trip() is false (the default,
 * TODO.md 6A.3's "abort the whole firing" policy) -- in that case a
 * per-zone trip also faults every other active zone, just without
 * asserting the board-wide safety-link fault the `global` branch does.
 * Returns true if this trip faulted the whole run (global trip, abort
 * policy, or the last active zone just faulted anyway), false if the run
 * continues. Must be called with s_exec.lock held. */
bool escalate_guard_trip(uint8_t zi, thermal_guard_trip_t reason, const char *detail)
{
    bool global = (reason == THERMAL_GUARD_TRIP_RUNAWAY || reason == THERMAL_GUARD_TRIP_MAX_TEMP ||
                  reason == THERMAL_GUARD_TRIP_MIN_TEMP || reason == THERMAL_GUARD_TRIP_SENSOR_INVALID);
    /* Decision 71: a dead zone TC while another zone TC still works rides through; the safety link fault is not asserted. */
    if (reason == THERMAL_GUARD_TRIP_SENSOR_INVALID) {
        if (ridethru_zone_uses_j7(zi) && !ridethru_j7_pico_ready()) {
            detail = RT_J7_DETAIL; /* with a pre-20 Pico: the Pico's own MED-1 rule kills the firing anyway (protocol >= 20 rides through) */
            ESP_LOGE(PE_TAG, "zone %u: %s", (unsigned)zi + 1u, detail);
        } else if (ridethru_try_enter(zi)) {
            return false;
        } else if (ridethru_solo_enter(zi)) { /* TCGAP rule F: no other thermocouple works: hold the zone's own mean duty for a limited time first */
            return false;
        }
    }
    uint32_t source = (reason == THERMAL_GUARD_TRIP_SENSOR_INVALID) ? SAFETY_FAULT_SRC_THERMO
                                                                    : SAFETY_FAULT_SRC_THERMAL_SANITY;

    if (global) {
        if (s_exec.safety) {
            esp_err_t err = safety_link_set_fault_source(s_exec.safety, source, true);
            if (err != ESP_OK) {
                ESP_LOGE(PE_TAG, "safety_link_set_fault_source(0x%02X) failed: %s", (unsigned)source,
                         esp_err_to_name(err));
            }
        }
        s_exec.global_fault_source = source;
        for (uint8_t zi2 = 0; zi2 < MAX31856_CHANNEL_COUNT; zi2++) {
            if (!s_exec.zones[zi2].active) continue;
            s_exec.zones[zi2].faulted = true;
            strncpy(s_exec.zones[zi2].fault_reason, detail, sizeof(s_exec.zones[zi2].fault_reason) - 1);
            s_exec.zones[zi2].fault_reason[sizeof(s_exec.zones[zi2].fault_reason) - 1] = '\0';
            s_exec.zones[zi2].fault_guard = reason;
            force_zone_relay_off(zi2);
        }
        exec_enter_terminal_state(PROFILE_EXEC_FAULTED);
        exec_fault_text(s_exec.fault_reason, sizeof(s_exec.fault_reason), (unsigned)zi + 1u, detail); /* every zone carries this text: only the lead-in says which one tripped */
        s_exec.fault_zone = (int8_t)zi;
        s_exec.fault_guard = reason;
        /* Abnormal stop: force off regardless of any segment's
         * leave_on_at_end -- see io_seg_finish()'s doc comment for why a
         * guard trip never honors it. */
        io_segs_force_all_off(false);
        release_profile_relay_claim();
        ESP_LOGE(PE_TAG, "GLOBAL thermal guard tripped on zone %u, whole run faulted: %s", zi, detail);
        return true;
    }

    relay_authority_set_zone_blocked(zi, true);
    s_exec.zones[zi].per_zone_blocked = true;
    s_exec.zones[zi].faulted = true;
    strncpy(s_exec.zones[zi].fault_reason, detail, sizeof(s_exec.zones[zi].fault_reason) - 1);
    s_exec.zones[zi].fault_reason[sizeof(s_exec.zones[zi].fault_reason) - 1] = '\0';
    s_exec.zones[zi].fault_guard = reason;
    force_zone_relay_off(zi);
    ESP_LOGE(PE_TAG, "zone %u thermal guard tripped (per-zone): %s", zi, detail);

    /* TODO.md 6A.3's "default policy on a single-zone trip: abort the whole
     * firing" -- the remaining zones would keep dumping heat into a chamber
     * whose temperature is now partly unmeasured, and the ware is already
     * ruined; "continue" is the option that needs justifying, so it is the
     * one that requires an explicit opt-in
     * (zones_config_get_continue_on_zone_trip()). This does NOT assert the
     * board-wide SAFETY_FAULT_SRC_* bit the `global` branch above does --
     * the trip's cause is this zone's physics specifically, not a hardware
     * condition threatening every zone, so only the executor's run is
     * faulted, not the safety link. */
    if (!zones_config_get_continue_on_zone_trip()) {
        for (uint8_t zi2 = 0; zi2 < MAX31856_CHANNEL_COUNT; zi2++) {
            if (!s_exec.zones[zi2].active || s_exec.zones[zi2].faulted) continue;
            s_exec.zones[zi2].faulted = true;
            strncpy(s_exec.zones[zi2].fault_reason, detail, sizeof(s_exec.zones[zi2].fault_reason) - 1);
            s_exec.zones[zi2].fault_reason[sizeof(s_exec.zones[zi2].fault_reason) - 1] = '\0';
            s_exec.zones[zi2].fault_guard = reason;
            force_zone_relay_off(zi2);
        }
        exec_enter_terminal_state(PROFILE_EXEC_FAULTED);
        exec_fault_text(s_exec.fault_reason, sizeof(s_exec.fault_reason), (unsigned)zi + 1u, detail);
        s_exec.fault_zone = (int8_t)zi;
        s_exec.fault_guard = reason;
        io_segs_force_all_off(false); /* abnormal stop -- see the GLOBAL branch above */
        release_profile_relay_claim();
        ESP_LOGE(PE_TAG, "zone %u per-zone trip abandoned the whole firing (continue_on_zone_trip is off)", zi);
        return true;
    }

    /* docs/ON_OFF_ZONE.md sec 1's "Executor watchdog inputs" row:
     * PROFILE_EXEC_FAULTED fires when every active HEATER zone is faulted,
     * regardless of on/off zone state -- an on/off zone (a vent, a fan) is
     * not a heat source, so a run whose only unfaulted zone is one of these
     * is not a running firing, it is a stuck run with nothing left heating
     * it. Skip on/off zones on both sides of this check: an unfaulted one
     * must not be read as "the run is still alive", and a faulted one must
     * not be read as evidence toward "everything faulted" either -- it
     * simply does not participate. */
    bool all_heaters_faulted = true;
    for (uint8_t zi2 = 0; zi2 < MAX31856_CHANNEL_COUNT; zi2++) {
        if (!s_exec.zones[zi2].active || zone_is_on_off(zi2) || s_exec.zones[zi2].monitor_only ||
            s_exec.zones[zi2].control_mode == ZONE_CONTROL_MODE_OFF) {
            continue; /* an OFF-mode zone is not a heat source (decision 71 review) */
        }
        if (!s_exec.zones[zi2].faulted && !s_exec.zones[zi2].rt_active) { /* decision 71: a ride-through zone is not a working heat source */
            all_heaters_faulted = false;
            break;
        }
    }
    if (all_heaters_faulted) {
        exec_enter_terminal_state(PROFILE_EXEC_FAULTED);
        exec_fault_text(s_exec.fault_reason, sizeof(s_exec.fault_reason), (unsigned)zi + 1u, detail); /* L3: no long lead-in that would cut the guard text */
        s_exec.fault_guard = reason;
        io_segs_force_all_off(false); /* abnormal stop -- see the GLOBAL branch above */
        release_profile_relay_claim();
        ESP_LOGE(PE_TAG, "every active zone faulted -- whole run faulted");
        return true;
    }
    return false;
}

/* LEADBACK round 3 (docs/sim/LEADBACK_STUDY.md): a finish-short verdict ("this kiln cannot climb") is not concluded while the lead back-off holds a zone back that is itself under its setpoint: the kiln was not at full power. */
/* A zone whose heat work already has the figure at which the hold-heat end finishes the firing (the stall end's own figures) needs no more heat: holding it back withholds nothing (without this the release only
 * over-fires an already finished kiln, measured on ownerkiln3 cone 04). No figure: not reached. */
static bool leadback_zone_goal_reached(uint8_t zi)
{
    double f_now = 0.0, f_goal = 0.0;
    return exec_stall_heat_work(&s_exec, zi, &f_now, &f_goal) && f_now >= f_goal;
}

bool leadback_withholding(void)
{
    for (uint8_t zi = 0; zi < (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0])); zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi];
        if (!z->active || z->faulted || !(z->lead_backoff_c <= -1.0f) || !isfinite(z->actual_c)) continue;
        if (z->actual_c < zone_base_setpoint_c(z, zi) + z->trim_applied_c - 1.0f && !leadback_zone_goal_reached(zi)) return true; /* held back, really under its own setpoint and not yet at its heat work */
    }
    return false;
}

bool leadback_latched(void) { return s_exec.lb_seg != 0u; } /* once per run (not per segment: the back-off came back in the next segment and the same wait, sag and verdict were gone through again) */

bool leadback_verdict_valid(uint8_t zi) { return zi < 8u && (s_exec.lb_verdict_mask & (uint8_t)(1u << zi)) != 0u; } /* the rest of the run: the verdict is evidence about the kiln, the segment change after the deferral (ramp -> hold) must not void it */

/* the zone's mean over its last 10 minutes; before two buckets are full, the reading now */
static float lb_mean10(uint8_t zi)
{
    const plateau_hist_t *h = &s_exec.plateau[zi];
    return h->n >= 2u ? 0.5f * (h->mean_c[h->n - 1u] + h->mean_c[h->n - 2u]) : s_exec.zones[zi].actual_c;
}

static bool lb_climb10(uint8_t zi, float *out)
{
    const plateau_hist_t *h = &s_exec.plateau[zi];
    if (h->n < 3u) return false;
    *out = h->mean_c[h->n - 1u] - h->mean_c[h->n - 3u];
    return isfinite(*out);
}

/* The remembered verdict waives the plateau shape, not the reading: at least 600 C, and the zone does not fall on its own (a detached, stepped or sliding thermocouple, a dead neighbour's zone). */
static bool leadback_reading_ok(uint8_t zi, float meas_c)
{
    float own, pc, sum = 0.0f;
    unsigned n = 0;
    if (!(meas_c >= PLATEAU_MIN_C)) return false;
    if (s_exec.plateau[zi].n > 0u && meas_c < s_exec.plateau[zi].mean_c[s_exec.plateau[zi].n - 1u] - LB_DROP_C) return false; /* a fall so fast that the history does not show it yet */
    if (!lb_climb10(zi, &own) || own >= LB_FALL_LIMIT_C) return true;
    for (uint8_t pi = 0; pi < MAX31856_CHANNEL_COUNT; pi++) {
        const zone_runtime_t *pz = &s_exec.zones[pi];
        if (pi == zi || !pz->active || pz->faulted || pz->rt_active || pz->tc_held || !profile_executor_zone_drives_run(pi) || !lb_climb10(pi, &pc)) continue;
        sum += pc;
        n++;
    }
    return n > 0u && own >= LB_PEER_FLOOR_C && own - sum / (float)n >= -LB_PEER_WORSE_C;
}

static float s_pa_odd_s[MAX31856_CHANNEL_COUNT], s_pa_t_s; /* PAUSELIM: seconds since the resume; seconds each zone has been the odd one out by climb */

static bool j7w_has_peer(uint8_t zi);
bool leadback_pause_recovering(uint8_t zi) { float c; return s_exec.lb_reheat || (s_exec.paused_run && (j7w_has_peer(zi) || s_exec.zones[zi].actual_cal_c < exec_pause_ref_c(zi)) && lb_climb10(zi, &c) && c >= 1.0f); } /* PAUSELIM: the firing is still recovering from a pause: the finish-short ends wait */

void leadback_resumed(void)
{
    s_exec.lb_reheat = s_exec.lb_seg != 0u;
    s_exec.lb_reheat_pause = false;
    s_pa_t_s = 0.0f; for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) s_pa_odd_s[zi] = 0.0f;
    if (s_exec.lb_seg == 0u) { /* PAUSELIM: no deferral yet: the coldest driving zone's reading before the pause is the reference of the same wait */
        float lo = NAN; uint8_t lz = 0xFFu;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            const zone_runtime_t *z = &s_exec.zones[zi]; const float r = exec_pause_ref_c(zi);
            if (!z->active || z->faulted || !isfinite(r) || !profile_executor_zone_drives_run(zi)) continue;
            if (lz == 0xFFu || r < lo) { lo = r; lz = zi; }
        }
        if (lz != 0xFFu) { s_exec.lb_zone = lz; s_exec.lb_t0_c = lo; s_exec.lb_reheat = true; s_exec.lb_reheat_pause = true; }
    }
    s_exec.lb_reheat_s = 0.0f; s_exec.lb_reheat_sum = 0.0f; s_exec.lb_reheat_n = 0u;
    s_exec.lb_need_s = 0.0f;
    s_exec.lb_resp_s = 0.0f;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) s_exec.lb_f_prev[zi] = -1.0;
}

/* L5: the one test of "the firing waits for the kiln": not in a programmed cool, and either the ramp lock holds the ramp or a hold waits at the arrival gate. The tick's judgements and the dashboard line both use it. */
bool leadback_waiting(void)
{
    return !exec_guard_sp_cooling(&s_exec, &s_exec.zones[0]) && (s_exec.ramp_lock_held || (s_exec.dwelling && s_exec.arrival_gate_waited)); /* the lock also stops a hold timer (the gate is not ticked then) */
}

/* The over-fire bound. While the firing waits for a zone, a driving zone that already has the lead cap's heat work ends it: with every zone a laggard the weak-zone rule has no lead and its cap is silent.
 * L1: called before the wait after a pause, so the bound is on there too. */
static bool leadback_over_look(const bool *exempt, float dt_s)
{
    s_exec.lb_over_s += dt_s;
    if (!(leadback_waiting() && s_exec.lb_over_s >= LB_OVER_LOOK_S)) return false;
    s_exec.lb_over_s = 0.0f;
    double low = 1e9;
    uint8_t lz = 0xFFu;
    bool over = false;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi];
        double f_now = 0.0, f_goal = 0.0;
        if (!z->active || z->faulted || z->rt_active || exempt[zi] || !exec_stall_heat_work(&s_exec, zi, &f_now, &f_goal) || !(f_now > 0.0) || !(s_exec.wzr_cones.ln_per_cone > 0.0)) continue;
        const double c = log(f_now * HOLD_HEAT_FRAC / f_goal) / s_exec.wzr_cones.ln_per_cone;
        if (c >= LB_OVER_CONE) over = true;
        if (c < low) { low = c; lz = zi; }
    }
    if (over && lz != 0xFFu) {
        return finish_short_end_with(lz, WZR_OVERFIRE_END, "the kiln waits for this zone while another zone already has 0.30 cone more heat work than the plan");
    }
    return false;
}

/* PAUSELIM: the one "recovering after a pause" test (LEADBACK's reheat wait, now for every pause): true from a resume until the coldest driving zone is back at its reading before the pause, or a 5 minute mean over an hour shows no more climb. */
/* PAUSELIM: guard 4's post-pause allowance is for the kiln's own sag, which every driving zone shares. A zone that falls 10 C more than its peers since the pause (a sliding or sticking thermocouple), or, with no peer, 10 C under its highest reading since the resume (judged from PAUSE_ALLOW_LAG_S on), loses the allowance. */
#define PAUSE_ALLOW_PEER_C 10.0f
#define PAUSE_ALLOW_CLIMB_C 2.5f
#define PAUSE_ALLOW_SETTLE_S 1200.0f /* the zones recover at different rates in the first 20 minutes */
#define PAUSE_ALLOW_ODD_S 600.0f
#define PAUSE_ALLOW_LAG_S 540.0f /* no peer: a thermocouple in a tube still falls after the heat is back (a large kiln: 14 C in the 2 minutes after a pause of 5 minutes, back at its first reading after 4), so the zone is judged against its highest reading only from here, just before the 600 s drift clock of guard 4 can run out: a dead element or a slide of over 1.1 C/min loses the allowance then; until then a reading over 25 C lower gets no relief anyway (THERMAL_GUARD_G4R_BELOW_C) */
static void pause_allowance_peers(float dt_s)
{
    float drop[MAX31856_CHANNEL_COUNT]; bool ok[MAX31856_CHANNEL_COUNT]; float sum = 0.0f; unsigned n = 0u;
    s_pa_t_s += dt_s;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi]; const float r = exec_pause_ref_c(zi);
        ok[zi] = z->active && !z->faulted && z->actual_valid && !z->rt_active && isfinite(r) && isfinite(z->actual_cal_c) && profile_executor_zone_drives_run(zi);
        drop[zi] = ok[zi] ? r - z->actual_cal_c : 0.0f;
    }
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        thermal_guard_state_t *g = &s_exec.zones[zi].guard_state;
        if (!ok[zi] || !(g->g4r_left_s > 0.0f) || !isfinite(g->g4r_floor_c)) continue;
        sum = 0.0f; n = 0u;
        for (uint8_t pi = 0; pi < MAX31856_CHANNEL_COUNT; pi++) if (pi != zi && ok[pi]) { sum += drop[pi]; n++; }
        /* PAUSELIM: g4r_floor_c follows the CALIBRATED reading (thermal_guard g4r_tick adds cal_offset_c = actual_cal_c - raw), so the comparison with actual_cal_c here and the reference exec_pause_ref_c are all calibrated: no raw/calibrated mix, an offset cannot change this outcome. */
        const bool odd = n > 0u ? (drop[zi] - sum / (float)n > PAUSE_ALLOW_PEER_C + 0.5f * fmaxf(sum / (float)n, 0.0f)) : (s_pa_t_s >= PAUSE_ALLOW_LAG_S && (g->g4r_floor_c + THERMAL_GUARD_G4R_BELOW_C) - s_exec.zones[zi].actual_cal_c > PAUSE_ALLOW_PEER_C);
        if (odd) g->g4r_left_s = 0.0f;
        if (!odd && n > 0u) { /* PAUSELIM: the kiln's sag is shared; a zone whose 10 minute climb is 2.5 C worse than its peers' mean is the one that slides */
            float oc, pc, psum = 0.0f; unsigned pn = 0u;
            if (lb_climb10(zi, &oc)) {
                for (uint8_t pi = 0; pi < MAX31856_CHANNEL_COUNT; pi++) if (pi != zi && ok[pi] && lb_climb10(pi, &pc)) { psum += pc; pn++; }
                if (pn > 0u && s_pa_t_s >= PAUSE_ALLOW_SETTLE_S && oc - psum / (float)pn < -PAUSE_ALLOW_CLIMB_C) { s_pa_odd_s[zi] += dt_s; if (s_pa_odd_s[zi] >= PAUSE_ALLOW_ODD_S) g->g4r_left_s = 0.0f; } else s_pa_odd_s[zi] = 0.0f;
            }
        }

    }
}

static bool lb_reheat_tick(const bool *sensor_ok, const bool *exempt, float dt_s)
{
    if (s_exec.lb_reheat) { /* after a pause the clocks wait while the kiln heats back up, however long that takes; not for a kiln that has stopped climbing below its old temperature (its power fell, a calibration offset) */
        float now_c = s_exec.zones[s_exec.lb_zone].actual_c;
        if (!isfinite(now_c)) { /* that zone's thermocouple is lost: the lowest driving zone that reads shows whether the kiln still heats back up */
            for (uint8_t pi = 0; pi < MAX31856_CHANNEL_COUNT; pi++) {
                const zone_runtime_t *pz = &s_exec.zones[pi];
                if (pz->active && !pz->faulted && !exempt[pi] && sensor_ok[pi] && isfinite(pz->actual_c) && !(pz->actual_c >= now_c)) now_c = pz->actual_c;
            }
        }
        const float rmin = s_exec.lb_reheat_pause ? LB_REHEAT_PAUSE_MIN_C : LB_REHEAT_MIN_C;
        const float s_before = s_exec.lb_reheat_s;
        s_exec.lb_reheat_s += dt_s;
        /* the climb of a window is the mean of its last 5 minutes minus the mean of its first 5 minutes, never two single readings: reading noise and the steps of a reading at its own heater's switching (up to 8 C) must not keep the wait alive for a kiln that no longer climbs */
        const bool rd = isfinite(now_c); /* a tick on which no driving zone reads is left out of the means */
        if (s_before < LB_REHEAT_MEAN_S) {
            if (rd) { s_exec.lb_reheat_sum += now_c; s_exec.lb_reheat_n++; }
            if (s_exec.lb_reheat_s >= LB_REHEAT_MEAN_S) { s_exec.lb_reheat_c = s_exec.lb_reheat_n > 0u ? s_exec.lb_reheat_sum / (float)s_exec.lb_reheat_n : NAN; s_exec.lb_reheat_sum = 0.0f; s_exec.lb_reheat_n = 0u; }
        } else if (rd && s_exec.lb_reheat_s > LB_REHEAT_WIN_S - LB_REHEAT_MEAN_S) {
            s_exec.lb_reheat_sum += now_c; s_exec.lb_reheat_n++;
        }
        if (now_c >= s_exec.lb_t0_c && !(s_exec.lb_reheat_pause && s_pa_t_s < PAUSE_ALLOW_SETTLE_S)) { /* PAUSELIM: the sag after a pause of seconds comes 10 minutes later */
            s_exec.lb_reheat = false;
        } else if (s_exec.lb_reheat_s < LB_REHEAT_WIN_S) {
            return true;
        } else {
            const float end_c = s_exec.lb_reheat_n > 0u ? s_exec.lb_reheat_sum / (float)s_exec.lb_reheat_n : now_c;
            s_exec.lb_reheat_sum = 0.0f; s_exec.lb_reheat_n = 0u;
            if (rd ? (!isfinite(s_exec.lb_reheat_c) || end_c - s_exec.lb_reheat_c >= rmin) : (isfinite(end_c) && end_c - s_exec.lb_reheat_c >= rmin)) { /* no reading in the first 5 minutes, but the zone reads now: this window says nothing, take the next one */
                s_exec.lb_reheat_s = 0.0f; /* the next window */
                return true;
            }
            s_exec.lb_reheat = false;
            if (isfinite(end_c)) s_exec.lb_t0_c = end_c; else s_exec.lb_gap_s = LB_GAP_MIN_S; /* no reading at all: the gap rule below takes the reference when the zone reads again; else the response test asks for a climb from here, not from the temperature before the pause */
        }
    }
    return false;
}

bool leadback_exec_tick(const bool *sensor_ok, const bool *exempt, float dt_s)
{
    if (s_exec.at_run || s_exec.state != PROFILE_EXEC_RUNNING || !(dt_s > 0.0f)) return false;
    if (s_exec.paused_run) pause_allowance_peers(dt_s); /* as long as an allowance is live, not only during the reheat wait: the wait can end hours before the allowance */
    if (s_exec.lb_seg == 0u) { /* PAUSELIM: no deferral in this run: only the recovery wait after a pause */
        (void)lb_reheat_tick(sensor_ok, exempt, dt_s);
        if (!s_exec.paused_run) s_exec.pause_end_waited = false;
        return s_exec.pause_end_waited && leadback_over_look(exempt, dt_s);
    }
    if (leadback_over_look(exempt, dt_s)) return true;
    if (lb_reheat_tick(sensor_ok, exempt, dt_s)) return false;
    /* a reading gap (a thermocouple drop of any zone, however short): the one hour response test and the hourly heat-work look are not judged across it; their clocks start again when every driving zone reads. (The guard windows are not touched: see the study, Round 3 review, medium 4) */
    {
        bool gap = false;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            const zone_runtime_t *z = &s_exec.zones[zi];
            if (z->active && !exempt[zi] && !z->faulted && (z->rt_active || z->tc_held || !sensor_ok[zi])) gap = true;
        }
        if (gap) s_exec.lb_gap = true, s_exec.lb_gap_s += dt_s; /* the run clocks go on (the run-on limit must not wait for a thermocouple that stays away); only the judging below is skipped */
        else if (s_exec.lb_gap) {
            s_exec.lb_gap = false;
            /* second review: only a gap long enough to cool the kiln restarts the clocks, and at most LB_GAP_RESTARTS times between two judgements: a flickering thermocouple must not keep the firing going */
            if (s_exec.lb_gap_s > LB_GAP_MIN_S && s_exec.lb_gap_n < LB_GAP_RESTARTS) {
                s_exec.lb_gap_n++;
                s_exec.lb_resp_s = 0.0f;
                s_exec.lb_t0_c = lb_mean10(s_exec.lb_zone);
                s_exec.lb_need_s = 0.0f;
                for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) s_exec.lb_f_prev[zi] = -1.0;
            }
            s_exec.lb_gap_s = 0.0f;
        }
    }
    s_exec.lb_run_s += dt_s;
    s_exec.lb_resp_s += dt_s;
    s_exec.lb_need_s += dt_s;
    /* only while the firing waits for the kiln: not in a programmed cool, not while a hold's own timer runs */
    const bool waiting = leadback_waiting();
    if (!s_exec.lb_resp_done && s_exec.lb_resp_s >= LB_RESP_S && waiting && (!s_exec.dwelling || s_exec.arrival_gate_waited) && sensor_ok[s_exec.lb_zone] && !s_exec.zones[s_exec.lb_zone].rt_active && !s_exec.zones[s_exec.lb_zone].tc_held) { /* taken at the first tick at which it can be judged, never used up unjudged; not while the lock stops a hold (a kiln at its limit gains under 3 C an hour there: rule 4 and the over-fire bound watch it) */
        const uint8_t rz = s_exec.lb_zone;
        s_exec.lb_resp_done = true;
        s_exec.lb_gap_n = 0;
        if (!s_exec.zones[rz].faulted && lb_mean10(rz) - s_exec.lb_t0_c < LB_RESP_MIN_C) {
            return finish_short_stall_end_why(rz, false, "one hour after the lead back-off was released its reading had not risen by 3 C");
        }
    }
    if (s_exec.lb_need_s < 3600.0f) return false;
    s_exec.lb_gap_n = 0;
    double need_s = 0.0;
    uint8_t slow = 0xFFu;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi];
        double f_now = 0.0, f_goal = 0.0;
        if (!z->active || z->faulted || z->rt_active || exempt[zi] || !exec_stall_heat_work(&s_exec, zi, &f_now, &f_goal)) { s_exec.lb_f_prev[zi] = -1.0; continue; }
        const float off = weak_release_zone_offset_c(&s_exec, zi);
        if (s_exec.lb_f_prev[zi] >= 0.0 && off != s_exec.lb_off_prev[zi]) s_exec.lb_f_prev[zi] = -1.0; /* L2: a changed cone offset (a witness look) moves the heat work without heating: no rate from this look */
        s_exec.lb_off_prev[zi] = off;
        if (s_exec.lb_f_prev[zi] >= 0.0 && f_now < f_goal) {
            const double r = (f_now - s_exec.lb_f_prev[zi]) / (double)s_exec.lb_need_s;
            const double n = r > 0.0 ? (f_goal - f_now) / r : 1e12;
            if (n > need_s) { need_s = n; slow = zi; }
        }
        s_exec.lb_f_prev[zi] = f_now;
    }
    s_exec.lb_need_s = 0.0f;
    if (!waiting || s_exec.lb_run_s < LB_CAP_FROM_S || slow == 0xFFu || need_s <= (double)LB_CAP_NEED_S) return false;
    ESP_LOGW(PE_TAG, "zone %u: %.1f h after the lead back-off was released the cone is still more than a day away", (unsigned)slow + 1u, (double)(s_exec.lb_run_s / 3600.0f));
    return finish_short_end_with(slow, WZR_SLOW_END, "12 h after the lead back-off was released the slowest zone still needs more than 24 h to reach the cone");
}

bool leadback_deferred_take(void)
{
    const bool d = s_exec.lb_defer_tick;
    s_exec.lb_defer_tick = false;
    return d;
}

/* At most once per run: latch the back-off off for the rest of the run, remember the zone's verdict, restart the plateau window (histories, stall window) and the zone's guard windows. */
bool leadback_defer_end(uint8_t zi, thermal_guard_state_t *gs)
{
    if (leadback_latched() || zi >= 8u || !leadback_withholding()) return false;
    { double f_now = 0.0, f_goal = 0.0; if (!exec_stall_heat_work(&s_exec, zi, &f_now, &f_goal)) return false; } /* L2: a schedule that maps to no cone set has no over-fire bound and no 12 h rule to end the longer firing: no deferral, the old end stands */
    if (s_exec.wzr.rel_mask != 0u) return false; /* LEADBACK review: after a weak-zone release the schedule no longer waits for the lowest reading, so a low-reading thermocouple is not bounded any more; the old end stands */
    s_exec.lb_seg = (uint16_t)(s_exec.segment_index + 1u);
    s_exec.lb_deferred_run = true; /* kept after the end of the run until the next start (the end notice's thermocouple hint) */
    /* the verdict is the kiln's ("it cannot climb"), reached on zone zi; the sag after the release shows on any zone that read validly then, so the verdict stands for each of them (the evidence of a real fault is asked again of the zone that trips) */
    s_exec.lb_verdict_mask |= (uint8_t)(1u << zi);
    for (uint8_t vz = 0; vz < (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0])) && vz < 8u; vz++) {
        const zone_runtime_t *z = &s_exec.zones[vz];
        if (z->active && !z->faulted && !z->rt_active && !z->tc_held && isfinite(z->actual_c) && profile_executor_zone_drives_run(vz)) s_exec.lb_verdict_mask |= (uint8_t)(1u << vz);
    }
    s_exec.lb_zone = zi;
    s_exec.lb_resp_done = s_exec.lb_reheat = false;
    s_exec.lb_t0_c = lb_mean10(zi);
    s_exec.lb_run_s = s_exec.lb_need_s = s_exec.lb_resp_s = 0.0f;
    s_exec.lb_gap = false; s_exec.lb_gap_s = s_exec.lb_over_s = s_exec.lb_reheat_s = s_exec.lb_reheat_sum = 0.0f; s_exec.lb_gap_n = 0; s_exec.lb_reheat_n = 0u;
    for (uint8_t pz = 0; pz < MAX31856_CHANNEL_COUNT; pz++) { s_exec.lb_f_prev[pz] = -1.0; plateau_hist_reset(&s_exec.plateau[pz]); }
    stallend_reset(&s_exec.stall_end);
    if (gs != NULL) {
        thermal_guard_clear(gs);
        s_exec.lb_defer_tick = true;
    }
    ESP_LOGW(PE_TAG, "zone %u: the firing would end finished short, but the lead back-off is holding a zone back that is under its setpoint: back-off off for the rest of the run, the firing carries on", (unsigned)zi + 1u);
    return true;
}

/* finshort: the four conditions (owner 2026-12-23) are all decided here or in the guard state; anything missing is a fault (the caller escalates).
 *  1. a guard 4 drift trip that was judged below the setpoint (gs->g4f_end_ok, set only then, and only after a full drift period at the rail with proven current);
 *  2. a weak-zone release earlier in this run (wzr.rel_mask, the executor's own record);
 *  3. (in g4f_end_ok) the zone at its duty rail through the drift period with its own current sensor proven live and showing current;
 *  4. an ordinary profile firing (not an autotune run), and the policy that would abort the whole firing (continue_on_zone_trip off).
 * The end is the DONE transition with heat off at this tick; nothing is latched on the ESP, nothing is requested from the Pico. */
bool finish_short_drift_end(uint8_t zi, thermal_guard_state_t *gs)
{
    if (gs == NULL || gs->reason != THERMAL_GUARD_TRIP_DRIFT || !gs->g4f_end_ok) return false;
    if (s_exec.at_run || s_exec.state != PROFILE_EXEC_RUNNING || s_exec.wzr.rel_mask == 0u) return false;
    for (uint8_t pi = 0; pi < (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0])); pi++) {
        if (pi != zi && s_exec.zones[pi].active && s_exec.zones[pi].rt_active) return false; /* a peer in thermocouple ride-through: the pulled zone is not counted as a peer, so the tripping zone may be the healthy one */
    }
    if (zones_config_get_continue_on_zone_trip()) return false; /* that policy does not end the firing on a zone trip: unchanged */
    if (leadback_defer_end(zi, gs)) return false; /* LEADBACK round 3: the verdict is deferred, the guard chain clears the trip */
    if (leadback_pause_recovering(zi)) { s_exec.pause_end_waited = true; thermal_guard_clear(gs); s_exec.lb_defer_tick = true; return false; } /* PAUSELIM: the same wait for every pause */
    { float climb; if (leadback_verdict_valid(zi) && lb_climb10(zi, &climb) && climb >= 1.0f) { thermal_guard_clear(gs); s_exec.lb_defer_tick = true; return false; } } /* after a deferral: behind the schedule but still climbing: the firing goes on, bounded by the climb itself */
    s_exec.wzr.reason = WZR_DRIFT_END;
    s_exec.wzr.released = true;
    s_exec.wzr.last_mask = (uint8_t)(1u << zi);
    s_exec.finish_short_run = true; s_exec.finish_short_quiet = false; /* an early end is always told, also after a good peak */ /* status finish_short, excluded from adaptive tuning */
    exec_enter_terminal_state(PROFILE_EXEC_DONE);
    force_all_relays_off();
    io_segs_force_all_off(false); /* an early end: no leave_on_at_end */
    release_profile_relay_claim();
    ESP_LOGW(PE_TAG, "zone %u fell behind the schedule: guard 4 (drift) ended the firing early, finished short, not a fault, no trip latched: %s", (unsigned)zi, gs->detail);
    thermal_guard_clear(gs); /* the guard's own trip latch is not kept: nothing to clear afterwards */
    return true;
}

/* onezone1a: J7 witness tick (see profile_executor_internal.h). noinline, no large locals: the executor task stack has no headroom. */
#if defined(_MSC_VER)
#define J7W_NOINLINE
#else
#define J7W_NOINLINE __attribute__((noinline))
#endif
J7W_NOINLINE void j7w_tick(float c, bool usable, float dt_s)
{
    j7w_state_t *g = &s_exec.j7w;
    usable = usable && isfinite(c);
    if (!(dt_s > 0.0f) || dt_s > 5.0f) { /* a gap (pause, task stall): the window must be continuous */
        g->nb = 0;
        g->acc = g->acc_s = g->rate = 0.0f;
        usable = false;
    }
    g->usable = usable;
    if (!usable) { /* stale, missing, borrowed, wrongly placed or held: no window (a later sample starts a fresh one) */
        g->nb = 0;
        g->acc = g->acc_s = g->rate = 0.0f;
        return;
    }
    g->c = c;
    g->acc += c * dt_s;
    g->acc_s += dt_s;
    if (g->acc_s < EXEC_J7W_BUCKET_S) return;
    const float avg = g->acc / g->acc_s;
    g->acc = g->acc_s = 0.0f;
    if (g->nb >= EXEC_J7W_BUCKETS) {
        for (uint8_t i = 1; i < EXEC_J7W_BUCKETS; i++) g->ring[i - 1] = g->ring[i];
        g->nb = EXEC_J7W_BUCKETS - 1;
    }
    g->ring[g->nb++] = avg;
    if (g->nb >= EXEC_J7W_BUCKETS) g->rate = (g->ring[EXEC_J7W_BUCKETS - 1] - g->ring[0]) / ((float)(EXEC_J7W_BUCKETS - 1) * EXEC_J7W_BUCKET_S / 60.0f);
}

/* onezone1a: true when no other zone drives the run (the peer-based finish-short paths have nobody to use) and J7 is not any zone's own thermocouple.
 * Any other active driving zone (working, faulted or in ride-through) keeps the existing peer paths in charge: the kiln is a multi-zone kiln, this rule is off. */
J7W_NOINLINE static bool j7w_kiln_is_one_zone(void)
{
    for (uint8_t pi = 0; pi < (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0])); pi++) {
        if (!s_exec.zones[pi].active) continue;
        uint8_t m = 0;
        if (zones_config_get_thermo_mask(pi, &m) && (m & THERMO_MASK_SAFETY_TC) != 0u) return false; /* J7 is a zone's control thermocouple: no second opinion */
    }
    return true;
}
J7W_NOINLINE static bool j7w_has_peer(uint8_t zi)
{
    for (uint8_t pi = 0; pi < (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0])); pi++) {
        if (pi != zi && s_exec.zones[pi].active && profile_executor_zone_drives_run(pi)) return true;
    }
    return false;
}

/* G4CLIMB fix round: does a usable safety thermocouple with a full 300 s window testify against the zone's low reading? Shared by j7w_end_ok and the plateau end; BOTH callers ask only on a one-zone kiln
 * (j7w_kiln_is_one_zone() and no driving peer): on a kiln with more zones a J7 near the target proves nothing about a weak zone (it may be a zone's own thermocouple, THERMO_MASK_SAFETY_TC, or sit elsewhere);
 * the peer test judges the neighbours. It testifies when J7 itself is not really short of the target (not below target minus the band: the kiln is at or over plan and the zone reading is false-low; a NaN J7
 * counts), or, with check_agree, when J7 and the CALIBRATED zone reading are more than 35 C apart (EXEC_FINISH_SHORT_PEER_C). No usable J7 (the Pico borrows a forwarded zone reading, outside the chamber,
 * stale, short window) never testifies. */
J7W_NOINLINE static bool j7w_testifies_against(uint8_t zi, bool check_agree)
{
    const j7w_state_t *j = &s_exec.j7w;
    const zone_runtime_t *z = &s_exec.zones[zi];
    if (!j->usable || j->nb < EXEC_J7W_BUCKETS) return false;
    const float band_c = (z->guard_cfg.progress_band_c > 0.0f) ? z->guard_cfg.progress_band_c : 3.0f;
    if (!(j->c < exec_zone_arrival_ref_c(z, s_exec.target_c) - band_c)) return true;
    if (check_agree && !isnan(z->actual_cal_c) && fabsf(j->c - z->actual_cal_c) > EXEC_FINISH_SHORT_PEER_C) return true;
    return false;
}

/* onezone1a: every condition of rule 1 (ONEZONE_STUDY 9.8 / candidate A+B), one place. false = guard 1 trips as today.
 * Scales (fix round 2): meas_c / lead_c are the guard's own input (RAW zone reading, sheath lead); the window end-to-end delta is the guard's own (smaller of raw and lead-compensated),
 * so both ends of it are on one scale. z->actual_c is calibrated + lag-corrected (the control scale): it is compared only with the target (also control scale) and J7 is compared with the
 * target too (J7 has no calibration offset and no lag correction: it is the raw safety thermocouple). The zone-vs-J7 agreement test uses the CALIBRATED zone reading (no lag term) against
 * raw J7: the offset corrects the zone thermocouple's own error, J7 has none to correct. The 600 C floor uses the guard's raw reading (guard 1's own g1ct floor is on measurement_c). */
J7W_NOINLINE static bool j7w_end_ok(uint8_t zi, const thermal_guard_state_t *gs, bool ct_ev, float meas_c, float lead_c)
{
    const j7w_state_t *j = &s_exec.j7w;
    const zone_runtime_t *z = &s_exec.zones[zi];
    if (!j->usable || j->nb < EXEC_J7W_BUCKETS) return false;      /* a usable J7 with a full 300 s window */
    if (j7w_has_peer(zi) || !j7w_kiln_is_one_zone()) return false;  /* no peer for the existing paths; J7 is not a zone */
    if (isnan(z->actual_cal_c) || isnan(z->actual_c) || !isfinite(meas_c)) return false;
    if (!(meas_c >= EXEC_J7W_MIN_ZONE_C)) return false;             /* at least 600 C, raw guard scale */
    const float band_c = (z->guard_cfg.progress_band_c > 0.0f) ? z->guard_cfg.progress_band_c : 3.0f;
    if (!(z->actual_c < exec_zone_arrival_ref_c(z, s_exec.target_c) - band_c)) return false; /* really short of the target (control scale) */
    if (j7w_testifies_against(zi, true)) return false;              /* M2: J7 itself is also really short of the target (a false-low zone thermocouple is not a stall), and it agrees with the zone within 35 C */
    if (!thermal_guard_g1_window_not_falling(gs)) return false;     /* slope at least -0.5 C/min */
    float wd = meas_c - gs->progress_window_start_c;                /* H1 + MED: the guard's own window delta, as thermal_guard_tick computes it: a net fall of heater-edge steps is given back (at most the largest single step down), the smaller of raw and lead-compensated is taken, a lead pulse of a heater edge earns no credit */
    const float jump_back_c = -gs->progress_window_jump_c;
    if (jump_back_c > 0.0f) wd += jump_back_c < gs->progress_window_jump_down_c ? jump_back_c : gs->progress_window_jump_down_c;
    const float wd_comp = wd + ((isfinite(lead_c) ? lead_c : 0.0f) - gs->progress_window_start_lead_c);
    if (wd_comp < wd && !gs->progress_window_start_edge && !(gs->g1_edge_left_s > 0.0f)) wd = wd_comp;
    if (!(wd >= EXEC_J7W_MIN_WINDOW_DELTA_C)) return false;         /* not falling end to end (a climb then a fall still fits the slope test) */
    if (!(j->rate < EXEC_J7W_RISE_MAX_C_PER_MIN) || !(j->rate >= EXEC_J7W_MIN_SLOPE_C_PER_MIN)) return false; /* H1: J7 neither climbing nor falling over its 300 s window */
    if (!(j->ring[EXEC_J7W_BUCKETS - 1] - j->ring[EXEC_J7W_BUCKETS - 4] >= EXEC_J7W_MIN_LAST90_C)) return false; /* H1: J7 not falling over the last 90 s (a dead element that died late in the window) */
    /* M1/H1: a usable current sensor seen this run must be fresh on this tick, proven live, and have measured on-current within the last 10 relay-on seconds (a stretch bit stays set after the
     * current falls to 0 A at full demand, and is cleared on the first tick of a new stretch before a lagging sample shows current: the age counter has neither flaw). Only a kiln with no usable
     * sensor all run takes the no-sensor branch. */
    const uint8_t zbit = (uint8_t)(1u << zi);
    const bool sensor_seen = (s_exec.g4_seen_mask & zbit) != 0u; /* run-level proof: on-current seen with the relay on this run (the G12 notice state is never a decision input) */
    if (sensor_seen && !ct_ev) return false;
    if (ct_ev && !(s_exec.g4_oncur_age_s[zi] <= EXEC_J7W_ONCUR_MAX_AGE_S)) return false;
    /* where the zone has a usable current sensor the element carried current for at least half of the window's rail seconds (absolute floor, no stored normal) */
    if (ct_ev && !(gs->progress_window_duty_s > 0.0f && gs->progress_window_ct_s >= 0.5f * gs->progress_window_duty_s)) return false;
    return true;
}

typedef enum { PLATEAU_GO_END = 0, PLATEAU_GO, PLATEAU_GO_HEATWORK, PLATEAU_GO_OVERFIRE } plateau_go_t;
static plateau_go_t plateau_goes_on_now(uint8_t zi, float meas_c, thermal_guard_state_t *gs);

bool finish_short_g1_end(uint8_t zi, thermal_guard_state_t *gs, bool ct_ev, float meas_c, float lead_c)
{
    if (gs == NULL || gs->reason != THERMAL_GUARD_TRIP_HEATING_FAILED || zi >= (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0]))) return false;
    if (s_exec.at_run || s_exec.state != PROFILE_EXEC_RUNNING || zones_config_get_continue_on_zone_trip()) return false;
    if (!j7w_end_ok(zi, gs, ct_ev, meas_c, lead_c)) return false;
    if (leadback_defer_end(zi, gs)) return false; /* LEADBACK round 3 */
    const plateau_go_t goes_on = plateau_goes_on_now(zi, meas_c, gs); /* PLATEAU-KNIFE: the same rule where a separate safety thermocouple agrees that the kiln is short */
    if (goes_on == PLATEAU_GO) return false;
    s_exec.wzr.reason = goes_on == PLATEAU_GO_HEATWORK ? WZR_HEATWORK_END : WZR_J7_END;
    s_exec.wzr.end_z1 = (uint8_t)(zi + 1u);
    s_exec.wzr.released = true;
    s_exec.wzr.last_mask = (uint8_t)(1u << zi);
    s_exec.wzr.rel_e = s_exec.zones[zi].actual_c; /* the dashboard notice's two temperatures (C): the zone and the safety thermocouple */
    s_exec.wzr.rel_s = s_exec.j7w.c;
    s_exec.finish_short_run = true; s_exec.finish_short_quiet = false; /* an early end is always told, also after a good peak */ /* status finish_short, excluded from adaptive tuning */
    exec_enter_terminal_state(PROFILE_EXEC_DONE);
    force_all_relays_off();
    io_segs_force_all_off(false); /* an early end: no leave_on_at_end */
    release_profile_relay_claim();
    ESP_LOGW(PE_TAG, "zone %u stopped climbing at its rail: guard 1 ended the firing early, finished short (the safety thermocouple agrees), not a fault: %s", (unsigned)zi, gs->detail);
    thermal_guard_clear(gs);
    return true;
}

/* G4CLIMB: a peer that makes the tripping zone the odd one out. Guard 4's own hand-off (a weak element) or a valid peer reading THERMAL_GUARD_G4F_PEER_FAR_BELOW_C under this zone (this zone's reading is too high or the
 * peer is dead) keeps the fault. LOSTTC-HOLD: a peer whose thermocouple is lost says nothing either way: it is left out when at least one other peer still measures (the caller then compares the climbs with that one,
 * as in a kiln of two zones); with none left it keeps the fault here (TCTWO-ALONE judges that case before this test). */
static bool plateau_peers_ok(uint8_t zi)
{
    bool lost = false, measured = false;
    for (uint8_t pi = 0; pi < (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0])); pi++) {
        if (pi == zi || !s_exec.zones[pi].active) continue;
        if (exec_zone_exempt(zone_is_on_off(pi), s_exec.zones[pi].monitor_only)) continue; /* the guard's own rule (g4f_peer_far_below): a cool vent / on-off or monitor-only zone is not a peer */
        if (s_exec.zones[pi].rt_active) {
            if (s_exec.zones[pi].rt_g4) return false;
            lost = true;
            continue;
        }
        if (isfinite(s_exec.zones[pi].actual_c) && s_exec.zones[zi].actual_c - s_exec.zones[pi].actual_c > THERMAL_GUARD_G4F_PEER_FAR_BELOW_C) return false;
        measured = measured || (s_exec.zones[pi].actual_valid && !s_exec.zones[pi].faulted && !s_exec.zones[pi].tc_held && isfinite(s_exec.zones[pi].actual_c));
    }
    return measured || !lost;
}

/* C10G4: the peers' mean 10 minute climbs (index 3 = the last) for plateau_shape_ok_peers, over the zones that are evidence of the kiln: active, driving (not on/off or monitor-only), a usable reading (not
 * faulted, not held, not in ride-through or a g4follow hand-off: a held or open-loop zone's climb says nothing about the kiln) and a full history. False when there are none (then today's test only) or when the
 * tripping zone's own reading is held or faulted (a suspect thermocouple never gets the peer-relative acceptance). */
static bool plateau_peer_climbs(uint8_t zi, float *out, float *best_last)
{
    if (s_exec.zones[zi].tc_held || s_exec.zones[zi].faulted) return false;
    float sum[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    unsigned n = 0;
    *best_last = -1.0e9f; /* G4WORN: the best peer's last 10 minute climb */
    for (uint8_t pi = 0; pi < (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0])); pi++) {
        const zone_runtime_t *pz = &s_exec.zones[pi];
        float pc[4];
        if (pi == zi || !pz->active || exec_zone_exempt(zone_is_on_off(pi), pz->monitor_only)) continue;
        if (pz->rt_active || pz->faulted || pz->tc_held || !pz->actual_valid || !isfinite(pz->actual_c) || !plateau_climbs(&s_exec.plateau[pi], pc)) continue;
        for (unsigned k = 0; k < 4u; k++) sum[k] += pc[k];
        if (pc[3] > *best_last) *best_last = pc[3];
        n++;
    }
    if (n == 0u) return false;
    for (unsigned k = 0; k < 4u; k++) out[k] = sum[k] / (float)n;
    return true;
}

/* G4CLIMB: the trip-specific half. Guard 4 needs the guard's own rail judgement; where a usable current sample ever arrived this run (or is usable now) the current rule applies, only a zone that never delivered one
 * counts as sensorless and nothing is asked of the current. Guard 1 needs, with a sensor, a live current sensor, the current rule, current on at least half of the window's rail seconds (as the one-zone J7 end asks), and a
 * window that did not fall: a dead element at the plateau cannot be told from the plateau without a current reading; NOCTHOT (owner ruling 2026-12-26) accepts a guard 1 trip of a zone that never delivered a usable sample when the window did not fall and the reading is 600 C or more (a stalled or weak kiln finishes short). */
static bool plateau_trip_ok(uint8_t zi, const thermal_guard_state_t *gs, bool ct_ev)
{
    const bool sensor_seen = (s_exec.g4_seen_mask & (uint8_t)(1u << zi)) != 0u;
    /* A zone counts as sensorless only when no usable current sample EVER arrived this run (g4_sample_mask, also covers a link that went stale on the trip tick) and none is usable now. A fitted sensor that
     * delivered samples but never showed current (an element dead from the start, or dead before a resume) is a fault, not a kiln without sensors. A sensor that is configured but whose samples never arrived in
     * this run is treated as absent (decided against reading the configuration: a link that never delivered cannot show a dead element either way; the G12 notice returns early without a usable sample, so nothing tells the user, see ROADMAP SENSOR-SILENT). */
    const bool sample_known = ct_ev || (s_exec.g4_sample_mask & (uint8_t)(1u << zi)) != 0u;
    const bool current_ok = plateau_current_ok(sensor_seen, ct_ev, s_exec.g4_oncur_age_s[zi]);
    if (gs->reason == THERMAL_GUARD_TRIP_DRIFT) return gs->g4f_rail_ok && (!sample_known || current_ok);
    if (gs->reason == THERMAL_GUARD_TRIP_HEATING_FAILED) {
        /* LEADBACK round 3: a zone whose finish-short verdict was deferred keeps the evidence that verdict had: a guard 4 verdict on a zone with no usable current sensor needs no current from guard 1 either, and a zone with
         * a sensor still needs current on half of the window's rail seconds; neither asks for the "window did not fall" shape clause (the sag after the release is the kiln's) */
        if (leadback_verdict_valid(zi)) return !sample_known || (current_ok && gs->progress_window_duty_s > 0.0f && gs->progress_window_ct_s >= 0.5f * gs->progress_window_duty_s);
        /* NOCTHOT: a zone that never delivered a usable current sample (nothing to say it is a dead element) ends short when the window did not fall and it reads at least 600 C; the plateau shape, peers and one-zone testimony of the caller stay */
        if (!sample_known) return thermal_guard_g1_window_not_falling(gs) && gs->progress_window_duty_s > 0.0f && isfinite(s_exec.zones[zi].actual_c) && s_exec.zones[zi].actual_c >= 600.0f;
        return current_ok && thermal_guard_g1_window_not_falling(gs) && gs->progress_window_duty_s > 0.0f && gs->progress_window_ct_s >= 0.5f * gs->progress_window_duty_s;
    }
    return false;
}

/* STALLEND: one executor tick of the stall window. `sensor_ok[zi]` = the zone's reading is valid this tick, `exempt[zi]` = on/off or monitor-only zone. Returns true when it ended the run finished short. */
bool stallend_exec_tick(const bool *sensor_ok, const bool *exempt, float dt_s)
{
    uint8_t drive = 0, valid = 0, stall_zone = 0;
    bool goal_reached = false;
    float st_c[MAX31856_CHANNEL_COUNT], st_d[MAX31856_CHANNEL_COUNT];
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *sz = &s_exec.zones[zi];
        st_c[zi] = sz->actual_c;
        st_d[zi] = sz->duty;
        if (!sz->active) continue;
        if (sensor_ok[zi] && !sz->tc_held && isfinite(sz->actual_c)) valid |= (uint8_t)(1u << zi);
        if (!exempt[zi] && !sz->rt_active && !sz->faulted) drive |= (uint8_t)(1u << zi);
    }
    /* HOLDSTAND: a hold that the ramp lock keeps from starting counts as a ramp: the kiln can come to rest just under the lock's band at the start of a hold, where the hold's clock stands and guard 4 (5 C wider) has nothing to
     * judge. In a hold that runs the lock is not held. */
    const bool eligible = stallend_eligible(s_exec.state == PROFILE_EXEC_RUNNING, s_exec.at_run, stallend_held(&s_exec.stall_end, s_exec.ramp_lock_held, dt_s), exec_guard_sp_cooling(&s_exec, &s_exec.zones[0]));
    double f_now[MAX31856_CHANNEL_COUNT], f_goal[MAX31856_CHANNEL_COUNT];
    bool have_hw = false;
    if (eligible && stallend_closing(&s_exec.stall_end, dt_s)) { /* the heat-work figures are read once per bucket (10 min), never per tick */
        have_hw = true;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            f_now[zi] = f_goal[zi] = NAN;
            if ((drive & (1u << zi)) && !exec_stall_heat_work(&s_exec, zi, &f_now[zi], &f_goal[zi])) f_now[zi] = f_goal[zi] = NAN; /* not counted: the longer flat window decides */
        }
        {
            float off[MAX31856_CHANNEL_COUNT];
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) off[zi] = (drive & (1u << zi)) ? weak_release_zone_offset_c(&s_exec, zi) : NAN;
            stallend_note_offsets(&s_exec.stall_end, drive, off); /* a changed cone offset restarts the window: its buckets would mix two offsets */
        }
    }
    return stallend_tick(&s_exec.stall_end, eligible, s_exec.segment_index, drive, valid, st_c, st_d, s_exec.target_c, dt_s, have_hw ? f_now : NULL, have_hw ? f_goal : NULL,
                         STALLEND_NEED_MAX_H * 3600.0f, &stall_zone, &goal_reached) && finish_short_stall_end(stall_zone, goal_reached);
}

/* TIMELIMIT: the longest-firing limit in whole hours. Zero (.bss, nothing in .data) reads as the default; the settings page and the boot load set it. One byte, a plain read from any task. */
static volatile uint8_t s_run_limit_h;
uint8_t profile_executor_run_limit_h(void) { const uint8_t h = s_run_limit_h; return h != 0u ? h : (uint8_t)RUN_LIMIT_DEFAULT_H; }
void profile_executor_set_run_limit_h(uint8_t h) { if (run_limit_valid_h(h)) s_run_limit_h = h; }
/* The value a settings change must not take while a firing runs: true when `h` hours would already be over for the running firing (an autotune has its own cap and is never refused). */
bool profile_executor_run_limit_refuses(uint8_t h)
{
    if (s_exec.at_run || (s_exec.state != PROFILE_EXEC_RUNNING && s_exec.state != PROFILE_EXEC_PAUSED)) return false;
    return run_limit_refuses(s_exec.total_elapsed_s, h);
}
/* TIMELIMIT: STALLEND keeps its fixed bound (STALLEND_NEED_MAX_H, 100 h). A bound of "what is left of the limit" was measured on the study's own rows and ends healthy firings that finish inside 36 h (docs/sim/STALLEND_STUDY.md, section "TIMELIMIT"): the limit itself ends a stalled firing at 36 h at the latest. */
/* True when the program's highest peak lies behind the present segment (no segment from here on is as hot); *peak_c = that peak. */
static bool exec_peak_behind(float *peak_c)
{
    const profile_segment_t *segs = s_exec.profile.segments;
    float before_c = -1.0e9f; /* the highest target before this segment; a later or equal peak means the peak is not behind us */
    for (uint8_t i = 0; i < s_exec.profile.segment_count; i++) {
        if (segs[i].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) continue;
        if (i < s_exec.segment_index) before_c = fmaxf(before_c, segs[i].target_c);
        else if (segs[i].target_c >= before_c - 0.5f) return false;
    }
    *peak_c = before_c;
    return before_c > 0.0f;
}
/* TIMELIMIT: the limit fell in the cooling after a peak that was really fired: the plan's peak is behind, every driving zone read within RUN_LIMIT_PEAK_NEAR_C of it in this firing (a peak that was skipped by hand
 * does not count) and no zone missed its target. Then "may be under-fired" would be untrue. */
#define RUN_LIMIT_PEAK_NEAR_C 30.0f
static bool run_limit_in_cooling(void)
{
    float peak_c = 0.0f;
    bool any = false;
    if (!exec_peak_behind(&peak_c) || (s_exec.finish_short_run && !s_exec.finish_short_quiet)) return false;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi];
        if (!z->active || exec_zone_exempt(zone_is_on_off(zi), z->monitor_only)) continue;
        if (!(z->hw.peak_c >= peak_c - RUN_LIMIT_PEAK_NEAR_C)) return false;
        any = true;
    }
    return any;
}
/* TIMELIMIT: one executor tick. The firing's own elapsed time (tick based, frozen while paused, a cooling segment counts) reached the limit: finished short through the normal end path, not a fault. */
bool run_limit_exec_tick(void)
{
    if (s_exec.at_run || s_exec.state != PROFILE_EXEC_RUNNING || !run_limit_reached(s_exec.total_elapsed_s, profile_executor_run_limit_h())) return false;
    const bool cooling = run_limit_in_cooling(); /* before finish_short_run is set below */
    s_exec.wzr.reason = cooling ? WZR_LIMIT_COOL_END : WZR_LIMIT_END;
    s_exec.wzr.released = true;
    s_exec.wzr.last_mask = 0u;
    s_exec.wzr.end_z1 = 0u;
    s_exec.wzr.rel_e = NAN;
    s_exec.finish_short_run = true; s_exec.finish_short_quiet = false;
    exec_enter_terminal_state(PROFILE_EXEC_DONE);
    force_all_relays_off();
    io_segs_force_all_off(false);
    release_profile_relay_claim();
    ESP_LOGW(PE_TAG, "the firing reached its limit of %u h%s: ended, finished short, not a fault", (unsigned)profile_executor_run_limit_h(), cooling ? " in the cooling after the peak" : "");
    return true;
}

/* NOCTHOT M3 (also the stall end, L3): a zone that never delivered a current sample is only the first to reach its limit, so the elements of every driving zone are to be checked: the notice (status mask) names them all. The tripping zone itself is end_z1. */
static void plateau_end_widen_mask(uint8_t zi)
{
    if ((s_exec.g4_sample_mask & (uint8_t)(1u << zi)) != 0u) return;
    uint8_t all = 0u;
    for (uint8_t pi = 0; pi < (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0])); pi++) if (s_exec.zones[pi].active && !exec_zone_exempt(zone_is_on_off(pi), s_exec.zones[pi].monitor_only)) all |= (uint8_t)(1u << pi);
    if ((all & (uint8_t)(all - 1u)) != 0u) s_exec.wzr.last_mask = (uint8_t)(all | (1u << zi)); /* more than one driving zone */
}

bool finish_short_stall_end(uint8_t zi, bool goal_reached) { return finish_short_stall_end_why(zi, goal_reached, NULL); }

bool finish_short_stall_end_why(uint8_t zi, bool goal_reached, const char *why)
{
    return finish_short_end_with(zi, goal_reached ? WZR_HEATWORK_END : WZR_PLATEAU_END, why); /* the plateau end's notice ("could not climb further at full power"), or, when the cone's heat work is already there, its own notice that says so */
}

/* M2: the end with its own reason: WZR_OVERFIRE_END (the 0.30 cone bound), WZR_SLOW_END (the 12 h rule) name no element to check: they say what really happened. */
bool finish_short_end_with(uint8_t zi, wzr_reason_t reason, const char *why)
{
    if (zi >= (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0]))) return false;
    if (s_exec.at_run || s_exec.state != PROFILE_EXEC_RUNNING || zones_config_get_continue_on_zone_trip()) return false;
    if (reason != WZR_GLAZE_END && leadback_defer_end(zi, NULL)) return false; /* the glaze end never waits (the peak is over, the caller holds a tripped guard) */ /* LEADBACK round 3: the stall window restarts, the back-off is off for the rest of the run */
    const bool goal_reached = reason != WZR_PLATEAU_END; /* the other reasons name no element */
    s_exec.wzr.reason = reason;
    s_exec.wzr.released = true;
    s_exec.wzr.last_mask = (uint8_t)(1u << zi);
    s_exec.wzr.end_z1 = (uint8_t)(zi + 1u);
    if (!goal_reached) plateau_end_widen_mask(zi); /* a sensor-less kiln: check every zone (L3); the other ends say the cone was reached or the kiln is only slow and name no element */
    s_exec.wzr.rel_e = s_exec.zones[zi].actual_c;
    s_exec.finish_short_run = true; s_exec.finish_short_quiet = false; /* an early end is always told, also after a good peak */
    exec_enter_terminal_state(PROFILE_EXEC_DONE);
    force_all_relays_off();
    io_segs_force_all_off(false);
    release_profile_relay_claim();
    if (why != NULL) ESP_LOGW(PE_TAG, "zone %u: %s: firing ended early, finished short, not a fault", (unsigned)zi + 1u, why); /* the true reason of the LEADBACK rules */
    else ESP_LOGW(PE_TAG, "zone %u: no zone climbed in 3 h at full power under the ramp lock%s: firing ended early, finished short, not a fault", (unsigned)zi + 1u, goal_reached ? " (the heat work of the cone is reached, the peak is not)" : "");
    return true;
}

/* TCTWO-ALONE: the zones whose thermocouple is lost (invalid or in ride-through) while zone zi has a live reading and every other driving zone (at least one) is lost: a bit mask, 0 when zi is not alone. A faulted zone
 * or guard 4's own hand-off is not a lost thermocouple: then 0. */
J7W_NOINLINE static uint8_t exec_zone_lost_peers(uint8_t zi)
{
    uint8_t lost = 0u;
    const zone_runtime_t *z = &s_exec.zones[zi];
    if (s_exec.at_run || s_exec.state != PROFILE_EXEC_RUNNING || z->tc_held || z->rt_active || !z->actual_valid) return 0u;
    for (uint8_t pi = 0; pi < (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0])); pi++) {
        const zone_runtime_t *pz = &s_exec.zones[pi];
        if (pi == zi || !pz->active || exec_zone_exempt(zone_is_on_off(pi), pz->monitor_only)) continue;
        if (pz->faulted || pz->rt_g4 || (pz->actual_valid && !pz->rt_active)) return 0u;
        lost |= (uint8_t)(1u << pi);
    }
    return lost;
}

#define ALONE_SAG_WIN_C (-7.5f)  /* no-sensor end only: guard window's fall per 10 minutes */
#define ALONE_SAG_CLIMB_C (-8.0f) /* no-sensor end only: the last 10 minutes of the history */
#define ALONE_SAG_MEAN_C (-6.0f) /* no-sensor end only: against the last 5 minute mean */
/* A zone without a current sensor that is alone: the lost zones run on a copied duty lower than their own, so a kiln at its limit starts to sag right after the loss (3 to 7 C per 10 minutes). A dead element falls faster
 * against the window, the history or the last mean. The guard has tripped, the heat goes off either way: this only chooses finished short instead of a fault. */
J7W_NOINLINE static bool alone_sag_ok(const plateau_hist_t *h, const thermal_guard_state_t *gs, float meas_c)
{
    float c[4];
    if (!plateau_climbs(h, c) || h->best_climb_c < PLATEAU_PROVEN_CLIMB_C || c[3] >= PLATEAU_MAX_CLIMB_C || c[3] < ALONE_SAG_CLIMB_C || c[2] < PLATEAU_PEER_FLOOR_C) return false;
    if (meas_c < h->mean_c[h->n - 1u] + ALONE_SAG_MEAN_C || !(gs->progress_window_duty_s > 0.0f) || !(gs->progress_window_elapsed_s > 0.0f)) return false;
    return meas_c - gs->progress_window_start_c >= ALONE_SAG_WIN_C * (gs->progress_window_elapsed_s / 600.0f);
}
#define ALONE_MEMORY_S 3600.0f
/* The one-zone plateau shape, with one difference: the lost zones run on a copied duty that can be lower than their own, so the whole kiln may sag slowly at full power. The fall limit is the one a shared sag has
 * (PLATEAU_PEER_FLOOR_C). No relief once the zone has the heat work of the plan: the firing then ends finished short instead of holding on. */
J7W_NOINLINE static bool alone_shape_ok(uint8_t zi, float meas_c)
{
    const plateau_hist_t *h = &s_exec.plateau[zi];
    float c[4];
    if (leadback_verdict_valid(zi)) return leadback_reading_ok(zi, meas_c); /* the lead back-off's deferral already found the kiln at its limit in this run and emptied the histories */
    if (!plateau_climbs(h, c) || h->best_climb_c < PLATEAU_PROVEN_CLIMB_C || c[3] >= PLATEAU_MAX_CLIMB_C || c[3] < PLATEAU_PEER_FLOOR_C || c[2] < PLATEAU_PEER_FLOOR_C) return false;
    for (unsigned k = 0; k < 3u; k++) if (c[k] > PLATEAU_ONEZONE_DECAY_FLOOR_C && c[k + 1u] < PLATEAU_DECAY_MIN_RATIO * c[k]) return false;
    return true;
}
J7W_NOINLINE bool exec_g1_alone_ok(uint8_t zi, float meas_c)
{
    const uint8_t lost = exec_zone_lost_peers(zi);
    if (lost == 0u) return false;
    s_exec.g1_alone_left_s = ALONE_MEMORY_S;
    s_exec.g1_alone_lost |= lost; /* the end notice names them even after they are back */
    if (!isfinite(meas_c) || meas_c < PLATEAU_MIN_C || !alone_shape_ok(zi, meas_c)) return false;
    double f_now = 0.0, f_goal = 0.0;
    if (exec_stall_heat_work(&s_exec, zi, &f_now, &f_goal) && f_goal > 0.0 && f_now >= f_goal) return false;
    return true;
}

/* The end of a zone that is alone and trips guard 1 or 4 all the same: with its own element proven live by a current sensor and no fall a pulled or detached thermocouple makes, the cause is the heat the lost zones no longer get:
 * finished short, not a fault. Without a current sensor (or with one that shows no current) this is false and the fault stays. */
#define ALONE_FROZEN_S 300.0f
#define ALONE_FALL_MAX_C 15.0f /* against the last 5 minute mean, and per 10 minutes over guard 1's window */
J7W_NOINLINE static uint8_t alone_end_ok(uint8_t zi, const thermal_guard_state_t *gs, bool ct_ev, float meas_c)
{
    const plateau_hist_t *h = &s_exec.plateau[zi];
    uint8_t still = 0u; /* TCTWO review 2 F7: the hour's memory names only thermocouples that are still lost */
    for (uint8_t pi = 0; pi < (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0])); pi++) if (s_exec.zones[pi].active && (s_exec.zones[pi].rt_active || !s_exec.zones[pi].actual_valid)) still |= (uint8_t)(1u << pi);
    const uint8_t lost_all = (uint8_t)((exec_zone_lost_peers(zi) | s_exec.g1_alone_lost) & (uint8_t)~(1u << zi)); /* 0: not alone now and not within the hour after */
    const uint8_t lost = (uint8_t)((lost_all & still) != 0u ? (lost_all & still) : lost_all); /* what the notice names: those still lost, else those that were */
    if (lost_all == 0u || s_exec.at_run || s_exec.zones[zi].tc_held || !isfinite(meas_c) || meas_c < PLATEAU_MIN_C || h->n == 0u || (h->best_climb_c < PLATEAU_PROVEN_CLIMB_C && !leadback_verdict_valid(zi))) return 0u;
    if (meas_c < h->mean_c[h->n - 1u] - ALONE_FALL_MAX_C) return 0u;
    if (gs->frozen_elapsed_s >= ALONE_FROZEN_S) return 0u; /* a reading that has not moved for this long is a stuck thermocouple, not a kiln at its limit */
    if (!ct_ev && (s_exec.g4_sample_mask & (uint8_t)(1u << zi)) == 0u) { /* a zone that never delivered a current sample: nothing says an element is dead, the ordinary no-sensor tests decide (the window did not fall, 600 C, the plateau shape of a zone with no peer) */
        if (((gs->reason == THERMAL_GUARD_TRIP_DRIFT && gs->g4f_rail_ok) || gs->reason == THERMAL_GUARD_TRIP_HEATING_FAILED) && alone_sag_ok(h, gs, meas_c)) return lost;
        return plateau_trip_ok(zi, gs, ct_ev) && alone_shape_ok(zi, meas_c) ? lost : 0u;
    }
    if (!plateau_current_ok((s_exec.g4_seen_mask & (uint8_t)(1u << zi)) != 0u, ct_ev, s_exec.g4_oncur_age_s[zi])) return 0u;
    if (gs->reason == THERMAL_GUARD_TRIP_DRIFT) return gs->g4f_rail_ok ? lost : 0u;
    if (gs->reason != THERMAL_GUARD_TRIP_HEATING_FAILED) return 0u;
    if (!(gs->progress_window_duty_s > 0.0f && gs->progress_window_ct_s >= 0.5f * gs->progress_window_duty_s)) return 0u;
    return meas_c - gs->progress_window_start_c >= -ALONE_FALL_MAX_C * (gs->progress_window_elapsed_s / 600.0f) ? lost : 0u;
}

/* G4SAG-R1 L2: the peak is the highest ramp target from the CURRENT segment onward (a higher one already passed is not ahead); NAN when none. noinline: off the executor's deep path. */
J7W_NOINLINE float exec_plateau_peak_c(void)
{
    float peak_c = NAN;
    for (uint8_t i = s_exec.segment_index; i < s_exec.profile.segment_count; i++) {
        if (s_exec.profile.segments[i].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) continue;
        if (!isfinite(peak_c) || s_exec.profile.segments[i].target_c > peak_c) peak_c = s_exec.profile.segments[i].target_c;
    }
    return peak_c;
}

/* PLATEAU-KNIFE: noinline, off the executor's deep path (its stack is at the ceiling). The peak is the highest ramp target from the current segment onward.
 * PLATEAU_GO: the trip is cleared and the firing goes on; the zone's finish-short verdict is remembered (a later sag from the mains, a door or an ageing element ends it finished short; the evidence of a real fault
 * is asked again). PLATEAU_GO_HEATWORK: the zone has the heat work of the cone; PLATEAU_GO_OVERFIRE: it has not, but another driving zone is LB_OVER_CONE over it (reason WZR_OVERFIRE_END: the kiln waited for zone zi): the firing ends with that reason. A kiln that creeps up under its peak collects heat
 * work all the time, and the hold's own heat-work end is not reached in a ramp. A program that maps to no cone set has no figure: it ends as before. */
J7W_NOINLINE static plateau_go_t plateau_goes_on_now(uint8_t zi, float meas_c, thermal_guard_state_t *gs)
{
    if (s_exec.zones[zi].ds_marked) return PLATEAU_GO_END; /* G4SAG M4: this zone's reading made a sudden fall that did not come back: no put-off, the old ending */
    const float peak_c = exec_plateau_peak_c();
    const float cal_c = zones_config_apply_cal(zi, meas_c); /* L1: meas_c is the raw guard reading, the peak is on the calibrated scale (the schedule's) */
    if (!plateau_goes_on(&s_exec.plateau[zi], isfinite(cal_c) ? cal_c : meas_c, peak_c, PLATEAU_GOON_NEED_MAX_S)) return PLATEAU_GO_END;
    { double f_now = 0.0, f_goal = 0.0;
      if (!exec_stall_heat_work(&s_exec, zi, &f_now, &f_goal)) return PLATEAU_GO_END; /* no heat-work figure (a program that maps to no cone set): nothing would stop an over-fire while the kiln creeps for up to 12 h: the old end stands, as in leadback_defer_end (L2) */
      if (f_now >= f_goal) return PLATEAU_GO_HEATWORK; }
    for (uint8_t pi = 0; pi < MAX31856_CHANNEL_COUNT; pi++) {
        double f_now = 0.0, f_goal = 0.0;
        const zone_runtime_t *pz = &s_exec.zones[pi];
        if (pi == zi || !pz->active || pz->faulted || pz->rt_active || !profile_executor_zone_drives_run(pi) || !exec_stall_heat_work(&s_exec, pi, &f_now, &f_goal) || !(f_now > 0.0)) continue;
        if (s_exec.wzr_cones.ln_per_cone > 0.0 && log(f_now * HOLD_HEAT_FRAC / f_goal) >= LB_OVER_CONE * s_exec.wzr_cones.ln_per_cone) return PLATEAU_GO_OVERFIRE;
    }
    s_exec.lb_verdict_mask |= (uint8_t)(1u << zi);
    thermal_guard_clear(gs);
    s_exec.lb_defer_tick = true;
    if (!s_exec.pk_defer) ESP_LOGW(PE_TAG, "zone %u: the firing would end finished short, but the zone still climbs enough to reach its peak (%.0f C, reading %.0f C): it goes on", (unsigned)zi + 1u, (double)peak_c, (double)cal_c);
    s_exec.pk_defer = true; s_exec.pk_zone = zi;
    if (!s_exec.lb_deferred_run || s_exec.lb_why == 3u) { s_exec.lb_deferred_run = true; s_exec.lb_zone = zi; s_exec.lb_why = 2u; } /* the status and the one event of the deferral (the telemetry task writes it) */
    return PLATEAU_GO;
}

/* G4SAG-R1 M6: the measured climb of the zone that was deferred (the knife rule: the smaller of its last two 10 minute climbs; LEADBACK: its newest 10 minute climb, from 25 minutes after the deferral), the peak ahead and the
 * zone's calibrated reading. False when nothing is deferred, the climb is not positive (or under 0.5 C/h), or the reading is at the peak: the plan alone then gives the finish time. Lock held. */
bool exec_defer_estimate(float *rate_c_per_hr, float *peak_c, float *reading_c)
{
    if (rate_c_per_hr == NULL || peak_c == NULL || reading_c == NULL || s_exec.state != PROFILE_EXEC_RUNNING || (s_exec.lb_seg == 0u && !s_exec.pk_defer)) return false;
    const uint8_t dz = s_exec.lb_seg != 0u ? s_exec.lb_zone : s_exec.pk_zone;
    float climb[4];
    if (dz >= MAX31856_CHANNEL_COUNT || !plateau_climbs(&s_exec.plateau[dz], climb)) return false;
    const float c10 = climb[2] < climb[3] ? climb[2] : climb[3]; /* the same smaller of the last two climbs as plateau_goes_on */
    const float rd = s_exec.zones[dz].actual_cal_c, pk = exec_plateau_peak_c();
    if (!(c10 * 6.0f >= 0.5f) || !isfinite(rd) || !isfinite(pk) || !(rd < pk)) return false;
    *rate_c_per_hr = c10 * 6.0f; *peak_c = pk; *reading_c = rd;
    return true;
}

/* G4SAG-R2 (H2): a zone that had qualified for "finish short" (its verdict is remembered, the firing was put off) and then sags: a mains drop, an open door, an element that lost power. A healthy kiln shows these, so the
 * sag ends the firing finished short; the evidence of a real fault still faults: a reading that fell at once (a slipped thermocouple), a frozen one, no element current where a sensor was seen (a dead element), or a fall
 * as steep as with the heat off (the natural cooling rate at this temperature). Between the two (about half the cooling rate: a half-dead element and a strong mains drop look alike) the first 10 minutes are
 * put off with the heat on; if the previous 10 minutes were falling too, it is a fault. Only a zone with no driving peer: with peers the peer-relative test judges. */
#define SAG_HEALTHY_FRAC 0.42f
#define SAG_STEEP_FRAC 0.50f
#define SAG_PREQ_MIN_FALL_C 1.5f /* G4SAG-PREQUAL: an unqualified zone is judged by the sag rules only once its newest 10 minute climb is at least this far below zero (a mains drop at the ceiling pulls 2 to 5 C); a slower fall keeps the old ending: the one-zone pins of ONEZONE-G1 (a fall of 1.2 C per 10 minutes is a fault) */
typedef enum { DEFER_SAG_FAULT = 0, DEFER_SAG_END, DEFER_SAG_WAIT } defer_sag_t;
/* G4SAG-WAIT (study 10.8): a zone that has not qualified yet and that the sag test calls healthy (a mains drop, a door) is not ended at once: at most SAGW_BUDGET_S in all per run the ending is put off with the heat on, judged again at every guard
 * trip (about every SAGW_WINDOW_S). The wait is over (the minutes used stay used) when the test no longer says "healthy" (the same defer_sag_verdict, so every sign of a real fault ends it as before), when the zone or another one has its
 * heat work (the over-fire bound of the lead back-off), when the zone is marked (a slipped thermocouple) or when the budget is spent: then the ending is the finished short of the sag rules, heat off. A gap longer than SAGW_GAP_MAX_S since the last
 * judgement (the climb was back to normal) starts a new wait: its first judgement counts one window for the wait before it, so every put-off is paid for and there are at most four per run. Never a fault; the heat stays on only. */
#define SAGW_BUDGET_S 3600.0f
#define SAGW_WINDOW_S 900.0f
#define SAGW_GAP_MAX_S 1790.0f /* just under two windows: a longer gap holds a whole window that passed, so the climb was back; a pause or a dropout restarts the window, the next judgement is then up to two windows after the last (a 30 s pause during a wait ended a healthy kiln in guard 1) */
#define SAGW_SHOW_S 1100.0f /* the page says "waiting" this long after a judgement */
#define SAGW_START_FRAC 0.20f /* a wait starts only when the newest minutes fall under this share of the natural cooling rate: mains drops of 10 to 15 % show 0.04 to 0.16, a thermocouple sliding at 1 C/min 0.23 (it waited 15 minutes and over-fired 0.5 cone) */
static float defer_sag_fast_fall(const plateau_hist_t *h);
static bool sagw_on(uint8_t zi)
{
    return zi < 8u && (s_exec.sagw_mask & (uint8_t)(1u << zi)) != 0u && s_exec.sagw_last_s >= 0.0f && (float)s_exec.total_elapsed_s >= s_exec.sagw_last_s && (float)s_exec.total_elapsed_s - s_exec.sagw_last_s <= SAGW_GAP_MAX_S;
}
bool exec_sagw_active(void)
{
    if (s_exec.state != PROFILE_EXEC_RUNNING || s_exec.sagw_mask == 0u || !(s_exec.sagw_last_s >= 0.0f)) return false;
    return (float)s_exec.total_elapsed_s >= s_exec.sagw_last_s && (float)s_exec.total_elapsed_s - s_exec.sagw_last_s <= SAGW_SHOW_S;
}
J7W_NOINLINE static bool sagw_over_heat_work(uint8_t zi)
{
    for (uint8_t pi = 0; pi < MAX31856_CHANNEL_COUNT; pi++) {
        double f_now = 0.0, f_goal = 0.0;
        const zone_runtime_t *pz = &s_exec.zones[pi];
        if (!pz->active || (pi != zi && (pz->faulted || pz->rt_active || !profile_executor_zone_drives_run(pi)))) continue;
        if (!exec_stall_heat_work(&s_exec, pi, &f_now, &f_goal) || !(f_goal > 0.0)) { if (pi == zi) return true; continue; } /* no heat-work figure for the zone: nothing bounds an over-fire, no wait */
        if (pi == zi && f_now >= f_goal) return true;
        if (f_now > 0.0 && s_exec.wzr_cones.ln_per_cone > 0.0 && log(f_now * HOLD_HEAT_FRAC / f_goal) >= LB_OVER_CONE * s_exec.wzr_cones.ln_per_cone) return true;
    }
    return false;
}
/* true = put the ending off (the trip is cleared, the heat stays on); false = end now. */
J7W_NOINLINE static bool sagw_hold(uint8_t zi, thermal_guard_state_t *gs, float meas_c)
{
    if (zi >= 8u || s_exec.zones[zi].ds_marked || sagw_over_heat_work(zi)) return false;
    if (!sagw_on(zi)) { /* the start of a wait: the newest minutes must fall like a mains drop (the later judgements are asked by defer_sag_verdict alone) */
        const float nat = fminf(exec_zone_natural_cool_rate(&s_exec.zones[zi], meas_c, s_exec.ambient_c), 1.5f * thermal_guard_natural_cool_rate(meas_c, s_exec.ambient_c, 0.0f)); /* the stored model's rate, but not more than 1.5 times the no-model default's: a stored time constant that is too short for the kiln waited for a sliding thermocouple */
        const float ff = defer_sag_fast_fall(&s_exec.plateau[zi]);
        if (!isfinite(ff) || !(nat > 0.0f) || ff >= SAGW_START_FRAC * nat) return false;
    }
    const float now = (float)s_exec.total_elapsed_s;
    float used = s_exec.sagw_used_s;
    if (s_exec.sagw_last_s >= 0.0f && now > s_exec.sagw_last_s) used += sagw_on(zi) ? now - s_exec.sagw_last_s : SAGW_WINDOW_S; /* the first judgement of the run counts no time; one that starts a new wait counts the window the wait before it was given last (it ended without a judgement), so many short waits stay within the budget too */
    if (used + SAGW_WINDOW_S > SAGW_BUDGET_S) return false; /* the next judgement would be later than the budget: end now */
    s_exec.sagw_used_s = used; s_exec.sagw_last_s = now; s_exec.sagw_mask |= (uint8_t)(1u << zi);
    thermal_guard_clear(gs); s_exec.lb_defer_tick = true;
    if (!s_exec.lb_deferred_run) { s_exec.lb_deferred_run = true; s_exec.lb_zone = zi; s_exec.lb_why = 3u; } /* the status and the one event of the deferral */
    ESP_LOGW(PE_TAG, "zone %u: the kiln lost climb like a mains drop or an open door: the ending is put off (%.0f of %.0f min used)", (unsigned)zi + 1u, (double)(used / 60.0f), (double)(SAGW_BUDGET_S / 60.0f));
    return true;
}
/* G4SAG-PREQUAL: a zone that has not qualified yet (no remembered verdict) is judged by the same sag rules when it is the only driving zone of a one-zone kiln that was at its power ceiling before the sag: its two
 * oldest 10 minute climbs (30 to 40 and 20 to 30 minutes ago) were positive and under PLATEAU_MAX_CLIMB_C (1 C/min: a kiln that still climbs hard has power to spare, a fall from there is no mains dip) and
 * heating was proven once (best_climb_c). Every other evidence of a real fault in defer_sag_verdict is asked as before. */
J7W_NOINLINE static bool defer_sag_unqualified_ok(uint8_t zi, const plateau_hist_t *h)
{
    float c[4];
    if (j7w_has_peer(zi) || !j7w_kiln_is_one_zone() || !plateau_climbs(h, c) || h->best_climb_c < PLATEAU_PROVEN_CLIMB_C) return false;
    for (unsigned k = 0; k < 2u; k++) if (!(c[k] > 0.0f) || c[k] >= PLATEAU_MAX_CLIMB_C) return false;
    return true;
}

/* G4SAG-PREQUAL: the fall of the last minutes, fresh (the 10 minute climb of lb_climb10 is up to 10 minutes old at the trip, so a half-dead element still shows a mains-dip-sized fall there). The open 5 minute
 * bucket (from 2 minutes) against the last closed one, else the last two closed ones. C per minute, positive = falling; NAN when the history is too short. */
static float defer_sag_fast_fall(const plateau_hist_t *h)
{
    if (h->n >= 2u && h->acc_s >= 120.0f) return (h->mean_c[h->n - 1u] - h->acc_c_s / h->acc_s) / ((150.0f + 0.5f * h->acc_s) / 60.0f);
    if (h->n >= 3u) return (h->mean_c[h->n - 2u] - h->mean_c[h->n - 1u]) / (300.0f / 60.0f);
    return NAN;
}

J7W_NOINLINE static defer_sag_t defer_sag_verdict(uint8_t zi, const thermal_guard_state_t *gs, bool ct_ev, float meas_c)
{
    const plateau_hist_t *h = &s_exec.plateau[zi];
    float own;
    if (s_exec.zones[zi].ds_marked) return DEFER_SAG_FAULT; /* G4SAG M4: a slipped reading is no evidence of a healthy sag: the old ending */
    if ((!leadback_verdict_valid(zi) && !sagw_on(zi) && !defer_sag_unqualified_ok(zi, h)) || !(meas_c >= PLATEAU_MIN_C) || h->n == 0u || !lb_climb10(zi, &own)) return DEFER_SAG_FAULT; /* a LEADBACK put-off empties the history once, so it may be short: three 5 minute means (10 to 15 minutes) are enough */
    if (gs->frozen_elapsed_s >= 300.0f) return DEFER_SAG_FAULT;
    if ((s_exec.g4_seen_mask & (uint8_t)(1u << zi)) != 0u && !plateau_current_ok(true, ct_ev, s_exec.g4_oncur_age_s[zi])) return DEFER_SAG_FAULT;
    const float nat = exec_zone_natural_cool_rate(&s_exec.zones[zi], meas_c, s_exec.ambient_c); /* C per minute */
    if (!isfinite(nat) || !(nat > 0.0f)) return DEFER_SAG_FAULT;
    if (!leadback_verdict_valid(zi)) { const float ff = defer_sag_fast_fall(h); if (!isfinite(ff) || ff >= SAG_HEALTHY_FRAC * fminf(nat, thermal_guard_natural_cool_rate(meas_c, s_exec.ambient_c, 0.0f)) || (!sagw_on(zi) && !(own <= -SAG_PREQ_MIN_FALL_C))) return DEFER_SAG_FAULT; } /* G4SAG-PREQUAL: an unqualified zone must not fall faster than a mains dip can pull it, measured on the newest minutes. The natural rate is the slower of the stored model's and the no-model default's: a stored time constant that is too short for the kiln (a heavy load, a poor fit) named half-dead and dead elements finished short */
    /* a fall faster than the history shows (the newest 5 minute mean is up to 7.5 minutes old): LB_DROP_C plus the measured fall rate times 7.5 minutes, but never less than the fall SAG_HEALTHY_FRAC itself calls healthy: a mains drop that began a few minutes before the trip is not in the means yet */
    if (meas_c < h->mean_c[h->n - 1u] - fmaxf(LB_DROP_C + (own < 0.0f ? -0.75f * own : 0.0f), 7.5f * SAG_HEALTHY_FRAC * nat)) return DEFER_SAG_FAULT;
    const float fall = -own / 10.0f; /* C per minute over the last 10 minutes */
    ESP_LOGW(PE_TAG, "zone %u sagged during the put-off end: falls %.2f C/min over 10 min, natural cooling %.2f C/min", (unsigned)zi + 1u, (double)fall, (double)nat);
    if (fall >= SAG_STEEP_FRAC * nat) return DEFER_SAG_FAULT;
    if (fall <= SAG_HEALTHY_FRAC * nat) return DEFER_SAG_END; /* also a zone that no longer falls: the kiln is at its limit */
    float before;
    return (h->n >= 4u && (before = h->mean_c[h->n - 2u] - h->mean_c[h->n - 4u], -before / 10.0f > SAG_HEALTHY_FRAC * nat)) ? DEFER_SAG_FAULT : DEFER_SAG_WAIT;
}

J7W_NOINLINE float exec_zone_fell_c(uint8_t zi, float meas_c)
{
    const plateau_hist_t *h = &s_exec.plateau[zi];
    float fell = 0.0f;
    for (uint8_t k = 0; k < h->n; k++) fell = fmaxf(fell, h->mean_c[k] - meas_c);
    return fell;
}
/* SAGCT: is the zone's reading called false by other evidence (a slipped reading was marked, the reading has not changed for 5 minutes, it fell further than this sag explains (it slipped or was pulled), or the usable safety thermocouple of a one-zone kiln says it reads false-low)? Then no sag is waited out. */
J7W_NOINLINE bool exec_zone_reading_doubted(uint8_t zi, float meas_c)
{
    if (exec_zone_fell_c(zi, meas_c) > sagct_fall_max_c(&s_exec.sagct)) return true; /* a slip of 15 to 40 C during a sag ended a one-zone kiln 0.4 to 2.6 cones over */
    return s_exec.zones[zi].ds_marked || s_exec.zones[zi].guard_state.frozen_elapsed_s >= 300.0f || (j7w_kiln_is_one_zone() && !j7w_has_peer(zi) && j7w_testifies_against(zi, true));
}

/* G4WORN-STEEP (docs/sim/G4STEEP_STUDY.md): a kiln with peers whose zones all fall together within what lost power explains: a worn kiln, finished short.
 * While SAGCT waits out a mains sag all zones fall together too: the rule leaves the trip to sagct_put_off (asked after this end), which carries a healthy firing through. The first test below is that function's own
 * condition, so the rule speaks only for a trip that is not put off (the kiln fell further than the sag explains, or the zone has no reference).
 * Guard 4 only: a guard 1 trip of a thermocouple that slides 1 C per minute on a strong kiln with held-back peers looks the same, and the end put off by the lead back-off heated on (true +3.8 became +4.8 cones).
 * peer_mean_c / peer_best_c = the peers' mean and best last 10 minute climb. noinline: off the executor's deep path. */
J7W_NOINLINE static bool steep_kiln_end(uint8_t zi, const thermal_guard_state_t *gs, float peer_mean_c, float peer_best_c, float meas_c)
{
    float climb[4];
    if (gs->reason != THERMAL_GUARD_TRIP_DRIFT || (s_exec.sagct.hold && s_exec.sagct.z[zi].ref > 0.0f && !exec_zone_reading_doubted(zi, meas_c)) || !plateau_climbs(&s_exec.plateau[zi], climb)) return false;
    return plateau_steep_kiln(climb, peer_mean_c, peer_best_c, exec_zone_natural_cool_rate(&s_exec.zones[zi], meas_c, s_exec.ambient_c));
}

bool finish_short_plateau_end(uint8_t zi, thermal_guard_state_t *gs, bool ct_ev, float meas_c)
{
    if (gs == NULL || zi >= (uint8_t)(sizeof(s_exec.zones) / sizeof(s_exec.zones[0]))) return false;
    if (s_exec.at_run || s_exec.state != PROFILE_EXEC_RUNNING || zones_config_get_continue_on_zone_trip()) return false;
    float peer_climb[4], peer_best;
    const bool have_peers = plateau_peer_climbs(zi, peer_climb, &peer_best);
    /* ONEZONE-G1 (A): on a kiln with no other driving zone the plateau may stop abruptly after a small climb (a ceiling kiln: climbs of 2 to 3 C per 10 minutes, then none): the abrupt-stop clause only judges
     * climbs above PLATEAU_ONEZONE_DECAY_FLOOR_C, a stop from a ramp stays a fault. Every other clause is unchanged. */
    const uint8_t alone_lost = alone_end_ok(zi, gs, ct_ev, meas_c); /* TCTWO-ALONE: the lost zones, 0 = not this case */
    const bool alone = alone_lost != 0u;
    bool unq_sag = false; /* G4SAG-PREQUAL review: this end comes from the sag rules without a remembered verdict: the trip was a fault before, so the heat goes off on this tick (no wait for a pause) */
    float decay_floor_c = PLATEAU_DECAY_FLOOR_C;
    if (!have_peers && !j7w_has_peer(zi) && j7w_kiln_is_one_zone()) decay_floor_c = PLATEAU_ONEZONE_DECAY_FLOOR_C;
    /* LEADBACK round 3: a zone whose verdict was already justified in this run (deferred while the back-off withheld heat) needs no plateau shape: the sag after the release is the kiln's own, the evidence of a real fault is unchanged */
    if (!alone) {
        if (!plateau_trip_ok(zi, gs, ct_ev) || !plateau_peers_ok(zi)) return false;
        if (!((leadback_verdict_valid(zi) && leadback_reading_ok(zi, meas_c))
              || plateau_shape_ok_floor(&s_exec.plateau[zi], meas_c, have_peers ? peer_climb : NULL, decay_floor_c, have_peers ? peer_best : NAN))) {
            const defer_sag_t sag = !have_peers ? defer_sag_verdict(zi, gs, ct_ev, meas_c) : steep_kiln_end(zi, gs, peer_climb[3], peer_best, meas_c) ? DEFER_SAG_END : DEFER_SAG_FAULT; /* G4SAG-R2 H2: with peers the peer-relative tests are the evidence (a zone that falls alone while they climb is a sliding thermocouple) */
            if (sag != DEFER_SAG_FAULT && !leadback_verdict_valid(zi) && j7w_kiln_is_one_zone() && !j7w_has_peer(zi) && j7w_testifies_against(zi, true)) return false; /* the test below, asked before the heat is left on for a wait of an unqualified zone: a usable safety thermocouple that says the zone reads false-low keeps the fault at once. A qualified zone keeps its one put-off (DEFER_SAG_WAIT) without it, as before: a door that cools the safety thermocouple 35 C more than the zone for some minutes is no fault */
            if (sag == DEFER_SAG_WAIT) { thermal_guard_clear(gs); s_exec.lb_defer_tick = true; return false; }
            if (sag != DEFER_SAG_END) return false;
            if (!have_peers && !leadback_verdict_valid(zi) && sagw_hold(zi, gs, meas_c)) return false; /* G4SAG-WAIT: the dip may be over soon: the ending is put off, heat on */
            unq_sag = !leadback_verdict_valid(zi);
        }
    }
    if (j7w_kiln_is_one_zone() && !j7w_has_peer(zi) && j7w_testifies_against(zi, true)) return false; /* one-zone kiln only: a usable safety thermocouple at or over plan, or far from the zone, says the zone reading is false-low: a fault. Cost: a sliding zone thermocouple on a multi-zone kiln ends finished short */
    if (!alone && have_peers && plateau_reading_stuck(&s_exec.plateau[zi], peer_climb)) return false; /* G4SAG-R1 M3: a reading flat over the whole history while the other zones move is a stuck thermocouple, never put off: a fault, as before */
    if (leadback_defer_end(zi, gs)) return false; /* LEADBACK round 3: the verdict is deferred, the guard chain clears the trip */
    if (!unq_sag && leadback_pause_recovering(zi)) { s_exec.pause_end_waited = true; thermal_guard_clear(gs); s_exec.lb_defer_tick = true; return false; } /* PAUSELIM: the firing is still recovering from a pause (below its reading before it, and the 5 minute means still climb): no early end */
    const plateau_go_t goes_on = alone ? PLATEAU_GO_END : plateau_goes_on_now(zi, meas_c, gs); /* PLATEAU-KNIFE: a zone that still climbs enough to reach the peak within PLATEAU_GOON_NEED_MAX_S and lacks heat work goes on (the guard trips again when that no longer holds) */
    if (goes_on == PLATEAU_GO) return false;
    const int guard = gs->reason == THERMAL_GUARD_TRIP_DRIFT ? 4 : 1;
    s_exec.wzr.reason = alone ? WZR_TCLOST_END : goes_on == PLATEAU_GO_HEATWORK ? WZR_HEATWORK_END : goes_on == PLATEAU_GO_OVERFIRE ? WZR_OVERFIRE_END : WZR_PLATEAU_END; /* TCTWO-ALONE: the notice names the lost thermocouples (last_mask), not the elements */
    s_exec.wzr.released = true;
    s_exec.wzr.last_mask = alone ? alone_lost : (uint8_t)(1u << zi);
    s_exec.wzr.end_z1 = (uint8_t)(zi + 1u); /* NOCTHOT M1: the zone that really tripped, whatever the mask below says */
    if (!alone && goes_on == PLATEAU_GO_END) plateau_end_widen_mask(zi);
    s_exec.wzr.rel_e = s_exec.zones[zi].actual_c; /* the dashboard notice's temperature (C) */
    s_exec.finish_short_run = true; s_exec.finish_short_quiet = false; /* an early end is always told, also after a good peak */ /* status finish_short, excluded from adaptive tuning */
    exec_enter_terminal_state(PROFILE_EXEC_DONE);
    force_all_relays_off();
    io_segs_force_all_off(false); /* an early end: no leave_on_at_end */
    release_profile_relay_claim();
    ESP_LOGW(PE_TAG, "zone %u could not climb further at full power: guard %d ended the firing early, finished short, not a fault: %s", (unsigned)zi, guard, gs->detail);
    thermal_guard_clear(gs);
    return true;
}

/* GLAZEHOLD-G1: what keeps a guard 1 / 2 trip after the peak a fault. A driving zone whose current sensor showed current while its relay was commanded off (guard 3's weld seconds, ct_weld_s: a stuck relay) or whose reading has not changed for
 * GLAZE_FROZEN_EVIDENCE_S (guard 7's window: a frozen thermocouple; a real one dithers and restarts the window within seconds) is a fault in the making, not a weak kiln. */
#define GLAZE_FROZEN_EVIDENCE_S 300.0f
#define GLAZE_FALL_MAX_C 25.0f /* per 10 minutes over the guard's window: a tired kiln at full power sags 6 to 11 C, one element at 0.3 of its power 22 C, a thermocouple sliding out at 5 C/min or more 50 C and up */
static bool glaze_fault_evidence(uint8_t zi, const thermal_guard_state_t *gs)
{
    for (uint8_t pi = 0; pi < MAX31856_CHANNEL_COUNT; pi++) {
        if (!s_exec.zones[pi].active || exec_zone_exempt(zone_is_on_off(pi), s_exec.zones[pi].monitor_only)) continue;
        const thermal_guard_state_t *g = (pi == zi) ? gs : &s_exec.zones[pi].guard_state;
        if (g->ct_weld_s > 0.0f) return true;
        if (g->frozen_window_active && g->frozen_elapsed_s >= GLAZE_FROZEN_EVIDENCE_S) return true;
    }
    return false;
}

/* GLAZEHOLD-G1, the simple rule: past the program's highest peak, in a programmed fall or a hold below it, a guard 1 or guard 2 trip of a zone at 600 C or more whose own element provably carries current (plateau_current_ok: seen this
 * run, usable now, within the last 10 relay-on seconds) ends the firing finished short instead of a fault: the peak is fired, the kiln cannot hold the glaze temperature. The heat goes off on the same tick as the trip. A driving peer
 * whose sensor works but whose relay-on time shows no current (dead element, open breaker), a peer in ride-through or a faulted one keeps the fault, and so does any sign of a stuck relay or a frozen thermocouple (glaze_fault_evidence). */
bool finish_short_glaze_end(uint8_t zi, thermal_guard_state_t *gs, bool ct_ev, float meas_c)
{
    if (gs == NULL || (gs->reason != THERMAL_GUARD_TRIP_HEATING_FAILED && gs->reason != THERMAL_GUARD_TRIP_WRONG_DIRECTION) || zi >= MAX31856_CHANNEL_COUNT) return false;
    if (s_exec.at_run || s_exec.state != PROFILE_EXEC_RUNNING || zones_config_get_continue_on_zone_trip()) return false;
    const profile_segment_t *segs = s_exec.profile.segments;
    const uint8_t n = s_exec.profile.segment_count, cur = s_exec.segment_index;
    if (cur >= n || segs[cur].seg_kind != PROFILE_SEG_KIND_ZONE_RAMP || !s_exec.dwelling) return false; /* the hold only: a trip while the program still falls (or climbs) to it stays a fault */
    float before_c;
    if (!exec_peak_behind(&before_c)) return false;
    if (!(meas_c >= 600.0f) || !plateau_current_ok((s_exec.g4_seen_mask & (uint8_t)(1u << zi)) != 0u, ct_ev, s_exec.g4_oncur_age_s[zi]) || !plateau_peers_ok(zi)) return false;
    for (uint8_t pi = 0; pi < MAX31856_CHANNEL_COUNT; pi++) {
        if (pi == zi || !s_exec.zones[pi].active || exec_zone_exempt(zone_is_on_off(pi), s_exec.zones[pi].monitor_only)) continue;
        if (s_exec.zones[pi].faulted || s_exec.zones[pi].rt_active || !s_exec.zones[pi].actual_valid || ((s_exec.g4_sample_mask & (uint8_t)(1u << pi)) != 0u && !(s_exec.g4_oncur_age_s[pi] <= EXEC_J7W_ONCUR_MAX_AGE_S))) return false;
    }
    if (glaze_fault_evidence(zi, gs)) return false;
    if (gs->progress_window_elapsed_s > 0.0f && !(meas_c - gs->progress_window_start_c >= -GLAZE_FALL_MAX_C * (gs->progress_window_elapsed_s / 600.0f))) return false; /* falls faster than a tired kiln can: the thermocouple moved out or the kiln is open */
    if (!finish_short_end_with(zi, WZR_GLAZE_END, "the hold after the peak could not be kept: a guard 1 or 2 stop on a zone that carried current")) return false;
    thermal_guard_clear(gs);
    return true;
}

/* Guard 9's own fault-assertion step, factored out of watchdog_task_entry()'s
 * for(;;) loop body so a host test can call it directly -- the loop itself
 * cannot be, same "no seam without restructuring the module" limit as
 * executor_task_entry() (see test_profile_executor_prestart.c's relay-claim
 * test block comment), but this one function has no such limit: it is a
 * plain static function taking s_exec.lock as a precondition, exactly like
 * escalate_guard_trip() above.
 *
 * Audit 2026-08-27 item 2: this used to only call safety_link_set_fault_
 * source(..., true) and stop there -- nothing ever deasserted it, so a
 * single stale control-task tick left SAFETY_FAULT_SRC_APP latched
 * board-wide until reboot, blocking every relay-ON everywhere (including any
 * later, different fault, since relay_authority_on_blocked() only reports
 * "blocked", not which bit) -- the same class of bug escalate_guard_trip()'s
 * global branch already avoids via global_fault_source/clear_this_runs_
 * faults(). OR'd in, not assigned: an earlier global guard trip may already
 * be sitting in global_fault_source, and clear_this_runs_faults() clears the
 * whole mask in one safety_link_set_fault_source() call -- overwriting here
 * would silently drop that other source from ever being cleared.
 *
 * Must be called with s_exec.lock held. */
void guard9_assert_stale_tick_fault(void)
{
    if (s_exec.safety) {
        safety_link_set_fault_source(s_exec.safety, SAFETY_FAULT_SRC_APP, true);
    }
    s_exec.global_fault_source |= SAFETY_FAULT_SRC_APP;
}

/* Must be called with s_exec.lock held. */
void clear_this_runs_faults(void)
{
    /* K7 review F5: APP is shared. A live relay-unknown hold or a foreign (boot safe-state) holder
     * keeps the link bit; only this run's own claim on it is forgotten (global_fault_source below). */
    uint32_t release_mask = s_exec.global_fault_source;
    if (pe_app_owner_relay_unknown() || pe_app_owner_foreign || pe_app_guard9_pending()) {
        release_mask &= ~(uint32_t)SAFETY_FAULT_SRC_APP;
    }
    if (release_mask != 0 && s_exec.safety) {
        esp_err_t err = safety_link_set_fault_source(s_exec.safety, release_mask, false);
        if (err != ESP_OK) {
            ESP_LOGE(PE_TAG, "clearing fault source 0x%02X failed: %s", (unsigned)release_mask,
                     esp_err_to_name(err));
        }
        if ((release_mask & SAFETY_FAULT_SRC_APP) != 0u) pe_app_release_recheck(s_exec.safety); /* F5HOLDER LOW-2 */
    }
    s_exec.global_fault_source = 0;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        if (!s_exec.zones[zi].active) continue;
        if (s_exec.zones[zi].per_zone_blocked) {
            relay_authority_set_zone_blocked(zi, false);
            s_exec.zones[zi].per_zone_blocked = false;
        }
        thermal_guard_clear(&s_exec.zones[zi].guard_state);
        s_exec.zones[zi].faulted = false;
    }
}


/* ---- config reload while running (TODO.md 6A.7) ------------------------------ */

/* De-energizes a specific mask instead of "whatever mask this zone owns now",
 * which is all apply_relay() can express -- it re-reads the live config every
 * call. The one case that needs the distinction is an operator re-assigning
 * relays mid-firing: the contacts that must open are the ones the zone owned
 * a moment ago, and by the time the reload notices, the config can no longer
 * name them. Skipping this would leave those relays latched closed under a
 * mask no zone controls any more -- nothing would ever command them off
 * again, not even a guard trip or halt(), since every one of those paths also
 * goes through the live mask. Must be called with s_exec.lock held. */
void force_relay_mask_off(uint8_t zi, uint8_t mask)
{
    heater_output_force_off(&s_exec.zones[zi].heater_state);
    s_exec.claimed_relay_mask |= mask; /* see apply_relay() -- this is the one caller that can be handed a mask the live config no longer knows */
    if (s_exec.io && mask != 0) {
        /* AUTHORIZED -- same reasoning as apply_relay() above. */
        esp_err_t err = kiln_io_owner_command_set_relay_mask_authorized(mask, 0);
        if (err != ESP_OK) {
            ESP_LOGE(PE_TAG, "zone %u: dropping superseded relay mask 0x%02X failed: %s -- "
                          "those contacts may still be closed and nothing owns them now",
                     zi, mask, esp_err_to_name(err));
            /* Firing-path audit LOW-4: the sweep only runs while RUNNING; the pending
             * mask is retried in every state. */
            s_exec.zone_off_pending_mask |= mask;
        }
    }
    sim_backend_note_zone_relay(zi, false);
    s_exec.zones[zi].relay_commanded_on = false;
    s_exec.zones[zi].duty = 0.0f;
}

/* The backstop for every path above (TODO.md 6A.7's "unowned-relay sweep").
 *
 * Everything else in this file that can OPEN a relay -- apply_relay(),
 * force_zone_relay_off(), halt/pause, a guard trip, force_relay_mask_off() --
 * can only address contacts it can still *name*, and all but the last name
 * them through the live zone config. So there is a family of failures with no
 * recovery path at all: one kiln_io_set_relay_mask() that returns an error and
 * leaves a coil energized, or a mask edit whose force-off didn't land, and
 * those contacts are then closed under a mask no zone owns any more. Nothing
 * downstream ever looks at them again -- a later guard trip re-opens the NEW
 * mask, halt() re-opens the NEW mask, and the kiln keeps heating from a relay
 * the firmware has forgotten it commanded. Guard 9 does call
 * kiln_io_all_relays_off(), but only once the control task has stopped
 * ticking, which is a different fault entirely: here the task is alive and
 * confidently driving the wrong set of contacts.
 *
 * The three masks this intersects, and why each one is needed:
 *
 *   kiln_io_get_relay_shadow()   what the board believes is still CLOSED.
 *       kiln_io.c refuses to update this from a failed write and re-syncs it
 *       from the part instead (see kiln_io_set_relay_mask()), so it is honest
 *       about exactly the failure this function exists for -- and it is what
 *       keeps the common case free: once a stray is actually cleared the
 *       shadow drops the bit, so the steady state is a compare and no I2C
 *       traffic at all, which is what makes this affordable at 1 Hz.
 *
 *   claimed_relay_mask           what THIS run has ever commanded.
 *       Without it this would be "open every relay no zone currently owns",
 *       and relays 1-4 are not the executor's exclusive property: the
 *       dashboard's manual /api/relay and the UART bridge's SET_RELAY can
 *       both energize any relay during a firing, gated only by
 *       relay_authority_on_blocked(), with no notion of who else is driving.
 *       An operator holding a damper or a blower on through a manual relay
 *       would have it chattered off once a second by a "safety" feature. A
 *       relay this run never touched is not this run's to open.
 *
 *   ~owned                       who may legitimately hold one right now.
 *       Active zones of this run whatever their fault state -- a faulted
 *       zone's relays are still that zone's to command off, and its mask is
 *       still resolvable, so it is not stranded. Plus any zone autotune is
 *       running on: autotune_engine.c drives relays through its own
 *       apply_relay() and the two engines are only mutually exclusive
 *       PER ZONE (autotune_engine_run() refuses a zone this run is driving,
 *       profile_executor_run() refuses a zone autotune holds), so a step test
 *       on zone 2 alongside a firing on zones 0-1 is a supported combination
 *       and its contacts must survive this.
 *
 * A zone whose live mask can no longer be READ contributes nothing to owned,
 * which is deliberate and is the second half of reload_zone_config()'s
 * dropped-zone branch: that branch force-opens the cached mask, and if that
 * write failed, this is what keeps retrying it.
 *
 * Reaching a non-zero stray mask at all means an earlier force-off failed or
 * an edit stranded contacts, so it is an ERROR every time it happens rather
 * than once -- the log repeating at 1 Hz is proportionate to a coil that is
 * still closed and still refusing to open. Must be called with s_exec.lock
 * held; the autotune query below takes s_at.lock while we hold s_exec.lock,
 * which is safe only because autotune never does the reverse (its one call
 * into this module, profile_executor_zone_is_active(), is made before it
 * takes s_at.lock). */
void sweep_unowned_relays(void)
{
    if (!s_exec.io) {
        return;
    }

    /* An unreadable zone mask adds nothing here (deliberate, see the doc comment above). */
    uint8_t owned = exec_owned_relay_mask(true, NULL);

    uint8_t stray = (uint8_t)(kiln_io_get_relay_shadow(s_exec.io) & s_exec.claimed_relay_mask & (uint8_t)~owned);
    if (stray == 0) {
        return;
    }

    ESP_LOGE(PE_TAG, "UNOWNED RELAY(S) 0x%02X still closed (TODO.md 6A.7 sweep): claimed 0x%02X by this run, "
                  "owned 0x%02X by an active zone or an autotune run -- an earlier force-off failed or a "
                  "mask edit stranded them; forcing off",
             stray, s_exec.claimed_relay_mask, owned);
    /* AUTHORIZED -- same reasoning as apply_relay() above. */
    esp_err_t err = kiln_io_owner_command_set_relay_mask_authorized(stray, 0);
    if (err != ESP_OK) {
        ESP_LOGE(PE_TAG, "unowned-relay sweep could not open 0x%02X: %s -- those contacts are still closed and "
                      "the expander is not answering",
                 stray, esp_err_to_name(err));
    }
}

/* Re-reads zone zi's settings and folds them into the live run. Returns true
 * if anything actually moved (the caller only uses this for the summary
 * line). Called only from reload_config_if_changed(), with s_exec.lock held
 * and after this tick's readings have been stored, so the bumpless seed below
 * uses a measurement from this tick rather than the previous one.
 *
 * What is deliberately NOT touched here:
 *   - thermal_guard_state_t. A latched trip must survive a config edit, or
 *     "edit a threshold" becomes an undocumented way to clear a fault and
 *     re-energize a kiln that just tripped. TODO.md 6A.3 makes halt() the one
 *     explicit acknowledgement path, and a reload is not an acknowledgement.
 *   - heater_output_state_t (except where a mask/mode change forces the zone
 *     off outright). Resetting it would discard the min-on/min-off timers and
 *     the current window's accumulated on-time, i.e. an operator nudging
 *     window_ms could machine-gun a mechanical contactor -- the exact wear
 *     TODO.md 6A.1's min-on/min-off exists to prevent. The in-flight window
 *     finishes on the old timing; the next one uses the new. */
