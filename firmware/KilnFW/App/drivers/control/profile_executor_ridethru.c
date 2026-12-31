/* Decision 71 (owner 2026-12-16): thermocouple RIDE-THROUGH. A zone TC that goes hard-faulted (OPEN, out of range, fault bit, SPI failure, NaN
 * or stale -- guard 6's three-read debounce) while at least one other zone TC still works no longer aborts the firing: the zone keeps firing
 * open loop at the relay-on share of its working neighbours times the ratio of the shares both had before the loss (LOSTTC-HOLD, limited 0.5..2, duty capped at 1.0). A loss too early to learn from uses the nearest
 * neighbour's share times the persisted-model feed-forward ratio (0.5..1.5), or times 1 when either zone has no valid model. With no zone TC left the
 * unchanged GLOBAL FAULTED path runs (escalate_guard_trip()).
 *
 * The ride-through zone's own guards (they need its TC) and its own PID are off; it leaves the ramp lock / lagging logic; the working zones
 * keep every guard and the Pico keeps watching every working TC (SaftyFW untouched). Recovery: the TC reads valid for RT_RECOVER_DEBOUNCE_S
 * continuously, then a bumpless re-seed of the zone's PID at its last ride-through duty. A TC that flaps (more than RT_MAX_FAULTS entries in
 * one firing) stays in ride-through for as long as it lasts (owner 2026-12-22: no time cap; only all-thermocouples-dead, MAX_TEMP and the guards end a firing). Study: docs/WITNESS_CONE.md "Thermocouple ride-through and PID-required start".
 * All functions with s_exec.lock held; no heavy math per tick (the ratio is cached per setpoint and neighbour). */
#include "profile_executor_internal.h"
#include "thermo_channel_read.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tc_reading_hold.h"
#include "safety_link.h"
#include "kilnlink/kilnlink_version.h" /* KILNLINK_PROTOCOL_VERSION_CONV_COUNTER */

#include <math.h>
#include <stdio.h>

#if defined(_MSC_VER)
#define RT_NOINLINE
#else
#define RT_NOINLINE __attribute__((noinline))
#endif

int ridethru_pick_neighbor(uint8_t zi, uint8_t working_mask, uint8_t n_zones)
{
    for (uint8_t d = 1; d < n_zones; d++) {
        /* the lower-index zone first, so a tie goes to it */
        if (zi >= d && (working_mask & (1u << (zi - d)))) return (int)(zi - d);
        if (zi + d < n_zones && (working_mask & (1u << (zi + d)))) return (int)(zi + d);
    }
    return -1;
}

float ridethru_ratio_clamp(float u_ff_faulted, float u_ff_neighbour)
{
    if (!(isfinite(u_ff_faulted) && isfinite(u_ff_neighbour)) || u_ff_neighbour <= 0.0f || u_ff_faulted <= 0.0f) return 1.0f;
    float r = u_ff_faulted / u_ff_neighbour;
    if (r < RT_RATIO_MIN) r = RT_RATIO_MIN;
    if (r > RT_RATIO_MAX) r = RT_RATIO_MAX;
    return r;
}

float ridethru_duty(float neighbour_duty, float ratio)
{
    float d = neighbour_duty * ratio;
    if (!isfinite(d) || d < 0.0f) return 0.0f;
    return d > 1.0f ? 1.0f : d;
}

void ridethru_zone_reset(zone_runtime_t *z)
{
    z->rt_active = false;
    ridethru_win_reset(&z->rt_win);
    z->rt_latched = false;
    z->rt_g4 = false;
    z->rt_by_fall = false;
    z->rt_faults = 0;
    z->rt_follow = -1;
    z->rt_no_model = false;
    z->rt_recover_s = 0.0f;
    z->rt_last_duty = 0.0f;
    z->rt_gap_s = 0.0f;
    z->rt_gap_forget = false;
    z->rt_ref_c = NAN;
    z->rt_duty_ema = 0.0f;
    z->rt_solo = z->rt_solo_done = false;
    z->rt_solo_s = z->rt_solo_sp_c = z->rt_solo_duty = 0.0f;
    z->rt_solo_limit_s = RT_SOLO_HOLD_S;
    z->rt_ratio = 1.0f;
    z->rt_lr = NAN;
    z->rt_on_l = z->rt_on = z->rt_on_pk = z->rt_learn_s = z->rt_rate = z->rt_rate_loss = 0.0f;
    z->rt_learn_sp = z->rt_sp_loss = NAN;
    z->rt_acc_on_s = z->rt_acc_s = z->rt_owe_s = 0.0f;
    z->rt_ref_mask = 0;
    z->rt_own_rail = z->rt_limit = false;
    z->rt_ratio_sp_c = NAN;
    z->rt_ratio_nb = -1;
    z->ds_ema_c = NAN; z->ds_ref_c = NAN; z->ds_age_s = 0.0f; z->ds_slope_c_s = z->ds_rise_c_s = 0.0f; z->ds_pending = z->ds_marked = false; z->ds_mk_age_s = z->ds_mk_drop_c = 0.0f; /* G4SAG M4: the mark is per firing */
    z->ts_n = 0; /* tcstep: the notice is per firing */
    z->ts_contig = false;
    z->ts_prev_c = NAN;
    z->ts_slope_c = z->ts_base_c = z->ts_d1_c = z->ts_move_c = z->ts_dmv_c = 0.0f;
    z->ts_step_c = 0;
    z->ts_state = z->ts_k = 0;
    tcn_clear(&z->tcn); /* TCNOISE: the warning is per firing; a zone this run does not use is cleared too (the zones are memset at the start) */
}

/* HEATING zones with a working TC (control mode not OFF, drives the run, not monitor-only, not in ride-through): the possible neighbours,
 * and the "at least one TC still works" test. */
static uint8_t rt_working_mask(void)
{
    uint8_t m = 0;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < 8u; zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi];
        if (z->active && !z->faulted && !z->rt_active && z->actual_valid && !z->monitor_only && z->control_mode != ZONE_CONTROL_MODE_OFF &&
            profile_executor_zone_drives_run(zi)) {
            m = (uint8_t)(m | (1u << zi));
        }
    }
    return m;
}

/* LOSTTC-HOLD: the reference of a lost zone: the nearest working zone on each side (both neighbours for a middle zone, the only measuring zone when two are lost). */
static uint8_t rt_ref_mask(uint8_t zi, uint8_t working)
{
    uint8_t m = 0;
    for (int j = (int)zi - 1; j >= 0; j--) if (working & (1u << j)) { m = (uint8_t)(m | (1u << j)); break; }
    for (int j = (int)zi + 1; j < MAX31856_CHANNEL_COUNT && j < 8; j++) if (working & (1u << j)) { m = (uint8_t)(m | (1u << j)); break; }
    return m;
}
/* mean over the mask of the relay-on share now (rt_on) or of the long mean the ratio is learned from (rt_on_l) */
static float rt_ref_mean(uint8_t mask, bool learned)
{
    float s = 0.0f; uint8_t n = 0;
    for (uint8_t j = 0; j < 8u; j++) {
        if (!(mask & (1u << j))) continue;
        const zone_runtime_t *r = &s_exec.zones[j];
        s += learned ? r->rt_on_l : r->rt_on;
        n++;
    }
    return n ? s / (float)n : 0.0f;
}
static float rt_lr_clamp(float r) { return r < RT_LR_MIN ? RT_LR_MIN : (r > RT_LR_MAX ? RT_LR_MAX : r); }

/* LOSTTC-HOLD: the means the ratio is learned from, once per tick for every zone of a RUNNING firing: the relay's on share, not the PID duty. In the closed loop the two differ (the duty moves inside a relay window: a
 * duty of 0.88 gave 0.50 in the simulation), an open-loop zone gives what it is told, so a copy of the PID duty overheats it. A probing zone counts with its PID duty, not its forced full power.
 * Both on shares take whole heater windows: a mean fed every second swings with the pulse (0.04 at a share of 0.5 over 180 s), and the lost zone reads it at one fixed place of the window, so it copied 8 percent
 * too little when the windows of the zones ran together (after a pause) and up to 6 percent too much otherwise.
 * A true mean until the time constant has passed (a loss early in a firing), an exponential one after that. While the zone is lost its mean follows its own relay, so a zone that comes back for a moment and is
 * lost again keeps the ratio it had. */
static void rt_learn_tick(uint8_t zi, zone_runtime_t *z, bool sensor_ok, float dt_s)
{
    if (s_exec.state != PROFILE_EXEC_RUNNING || s_exec.at_run) { z->rt_learn_sp = NAN; return; }
    if (!isfinite(dt_s) || !(dt_s > 0.0f) || (!z->rt_active && !sensor_ok)) return;
    z->rt_learn_s = fminf(z->rt_learn_s + dt_s, RT_LEARN_TAU_S);
    const float a = dt_s / (z->rt_learn_s + (z->rt_learn_s < RT_LEARN_TAU_S ? 0.0f : dt_s));
    const float sp = zone_commanded_setpoint_c(z, zi), on = (!z->rt_active && z->guard_state.g1_probe && isfinite(z->pid_duty)) ? z->pid_duty : (z->relay_commanded_on ? 1.0f : 0.0f);
    if (isfinite(z->rt_learn_sp) && isfinite(sp) && fabsf(sp - z->rt_learn_sp) < 5.0f) z->rt_rate += ((sp - z->rt_learn_sp) / dt_s - z->rt_rate) * a; /* a jump of the setpoint is not a rate */
    z->rt_learn_sp = sp;
    if (!z->rt_active && z->lead_backoff_c <= -1.0f) { z->rt_acc_on_s = z->rt_acc_s = 0.0f; return; } /* the lead back-off takes heat from a zone because another one is behind, not because it (or the lost zone beside it) needs less: both
     * shares stay what they were. A lost zone that copied the lower share, or had learned its ratio from it, took its heat from the very zone the back-off waits for: that one fell and guard 4 ended a healthy firing */
    z->rt_acc_on_s += on * dt_s;
    z->rt_acc_s += dt_s;
    if (z->rt_acc_s >= (float)z->heater_cfg.window_ms / 1000.0f - 0.5f * dt_s) { /* one whole window (0 = no window: every tick) */
        const float w = z->rt_acc_s, share = z->rt_acc_on_s / w;
        const float al = z->rt_learn_s < RT_LEARN_TAU_S ? fminf(w / z->rt_learn_s, 1.0f) : w / (RT_LEARN_TAU_S + w);
        z->rt_on_l += (share - z->rt_on_l) * al;
        z->rt_on += (share - z->rt_on) * fmaxf(al, w / (RT_ON_TAU_S + w));
        z->rt_acc_on_s = z->rt_acc_s = 0.0f;
    }
    if (z->rt_learn_s >= RT_LEARN_TAU_S && z->rt_on_l > z->rt_on_pk) z->rt_on_pk = z->rt_on_l;
    if (z->rt_active && z->rt_learn_s >= RT_LEARN_TAU_S && z->rt_on_l >= RT_LIMIT_DUTY) z->rt_own_rail = true; /* lost early, it came to full power on its copied share: from then on it is one of the zones that hold the kiln back */
}

/* The ratio for this tick. A ratio learned on a ramp (heat capacity and losses) does not hold in the hold (losses only), and what is left of it there cannot be known without a reading: it moves towards 1 as the
 * setpoint slows down against its rate at the loss. In a kiln whose zones heat each other well the ratio hardly matters (the working zones take up the difference). */
static float rt_lr_now(const zone_runtime_t *z)
{
    if (!(z->rt_rate_loss > RT_RATE_MIN_C_S)) return z->rt_lr;
    float w = z->rt_rate / z->rt_rate_loss;
    w = !(w > 0.0f) ? 0.0f : (w > 1.0f ? 1.0f : w);
    return 1.0f + (z->rt_lr - 1.0f) * (1.0f - RT_LR_PULL * (1.0f - w));
}

static bool rt_zone_at_limit(uint8_t zj)
{
    const zone_runtime_t *r = &s_exec.zones[zj];
    return r->rt_duty_ema >= RT_LIMIT_DUTY && s_exec.target_c - r->actual_c > RT_LIMIT_BEHIND_C; /* against the shared setpoint: the lead back-off lowers a zone's own one to the lagging zone's reading while the whole kiln is behind */
}
/* A kiln at its power limit: the reference's duty cannot rise any more, so a share of it says nothing about what the lost zone needs, and a lost zone that gives less than before holds the whole kiln back.
 * True when every reference zone is at full power and behind its setpoint, or the lost zone itself was at full power at the loss and any working zone still is. */
static bool rt_at_limit(const zone_runtime_t *z, uint8_t ref_mask, uint8_t working)
{
    bool refs = ref_mask != 0u, any = false;
    for (uint8_t j = 0; j < 8u; j++) {
        if (!(working & (1u << j))) continue;
        const bool l = rt_zone_at_limit(j);
        any = any || l;
        if (ref_mask & (1u << j)) refs = refs && l;
    }
    return refs || (z->rt_own_rail && any);
}

uint8_t ridethru_mask(void)
{
    uint8_t m = 0;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < 8u; zi++) {
        if (s_exec.zones[zi].active && s_exec.zones[zi].rt_active) m = (uint8_t)(m | (1u << zi));
    }
    return m;
}

bool ridethru_zone_uses_j7(uint8_t zi)
{
    uint8_t tm = 0;
    return zones_config_get_thermo_mask(zi, &tm) && (tm & (1u << THERMO_J7_CHANNEL)) != 0u;
}

/* j7ride (owner 2026-12-20): a J7 zone may ride through only with a safety processor that speaks protocol >= 20, because only
 * that Pico proves the forwarded thermocouples live (conversion counter + value-change window) and then keeps K4 closed with its
 * own J7 lost. An older or unknown Pico keeps today's behaviour (it trips S5 about 60 s after J7 dies). */
/* noinline: its own small frame, so it is not folded into ridethru_try_enter / escalate_guard_trip on the checked executor stack path.
 * The predicate itself is profile_executor_j7_ride_ready(), a static inline in profile_executor.h (shared with the status handler), so this
 * wrapper carries the old body and the executor path has exactly the one frame it had before. */
#if defined(__GNUC__)
__attribute__((noinline))
#endif
bool ridethru_j7_pico_ready(void)
{
    return profile_executor_j7_ride_ready(s_exec.safety, s_exec.thermo_bus);
}

/* TCGAP rule F (owner 2026-12-27): a heating zone whose thermocouple is lost while no OTHER heating zone has a working one (a one-zone kiln, or the last working zone) used to fault at once (guard 6 / 7).
 * It now keeps heating at the MEAN of its own PID duty over the last few minutes (rt_duty_ema, never above what the zone used in that time) for RT_SOLO_HOLD_S, or RT_SOLO_HOLD_J7_S when the zone
 * reads the safety board's own thermocouple; zero when the zone was above its setpoint or the commanded setpoint falls. When the hold is used up the zone leaves ride-through and the next guard 6
 * trip faults exactly as before. TCDROP-LATE: between the hold and that end (RT_SOLO_OFF_S, not for the safety board's thermocouple) the zone stays in ride-through with its heat off. A reading that returns inside this time goes through the normal recovery (rule B). The Pico's guards are untouched. */
static uint32_t s_rt_solo_ms[MAX31856_CHANNEL_COUNT]; /* tick time when the zone's own-duty hold began */
bool ridethru_solo_enter(uint8_t zi)
{
    if (zi >= MAX31856_CHANNEL_COUNT || zi >= 8u || s_exec.at_run || s_exec.state != PROFILE_EXEC_RUNNING) return false;
    zone_runtime_t *z = &s_exec.zones[zi];
    if (!z->active || z->rt_active || z->rt_solo_done || z->faulted || !profile_executor_zone_drives_run(zi)) return false; /* drives_run is false for a monitor-only zone (z->monitor_only is set from the same rule at the run start) */
    if (z->control_mode != ZONE_CONTROL_MODE_PID && z->control_mode != ZONE_CONTROL_MODE_PID_FUZZY) return false;
    const bool j7_zone = ridethru_zone_uses_j7(zi);
    if (j7_zone && !ridethru_j7_pico_ready()) return false; /* a pre-20 Pico kills a firing ~60 s after its own J7 dies: nothing to hold for */
    const float sp = zone_commanded_setpoint_c(z, zi);
    ridethru_win_reset(&z->rt_win);
    z->rt_active = true;
    z->rt_by_fall = false;
    z->rt_faults++;
    if (z->rt_faults > RT_MAX_FAULTS) z->rt_latched = true; /* a flapping contact ends the hold at its limit and then faults as before */
    z->rt_recover_s = 0.0f;
    z->rt_gap_forget = false;
    z->rt_follow = -1;
    z->rt_no_model = true;
    z->rt_ratio_sp_c = NAN;
    z->rt_ratio_nb = -1;
    z->pid_sensor_outage = true;
    z->rt_solo = true;
    z->rt_solo_s = 0.0f;
    s_rt_solo_ms[zi] = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    z->rt_solo_limit_s = j7_zone ? RT_SOLO_HOLD_J7_S : RT_SOLO_HOLD_S;
    z->rt_solo_sp_c = sp;
    const bool above = isfinite(z->rt_ref_c) && isfinite(sp) && z->rt_ref_c > sp;
    float d = isfinite(z->rt_duty_ema) ? z->rt_duty_ema : 0.0f;
    d = d < 0.0f ? 0.0f : (d > 1.0f ? 1.0f : d);
    z->rt_solo_duty = above ? 0.0f : d;
    z->rt_last_duty = z->rt_solo_duty;
    ESP_LOGW(PE_TAG, "zone %u thermocouple lost and no other thermocouple works; holding its own heat for up to %.0f s", (unsigned)zi + 1u, (double)z->rt_solo_limit_s);
    return true;
}

static void rt_return(uint8_t zi, zone_runtime_t *z);

bool ridethru_try_enter(uint8_t zi)
{
    if (zi >= MAX31856_CHANNEL_COUNT || s_exec.at_run) return false; /* an executor autotune run aborts on a TC fault, as before */
    if (s_exec.state != PROFILE_EXEC_RUNNING && s_exec.state != PROFILE_EXEC_PAUSED) return false;
    const bool j7_zone = ridethru_zone_uses_j7(zi);
    if (j7_zone && !ridethru_j7_pico_ready()) return false; /* a pre-20 Pico kills a firing ~60 s after its own J7 dies (MED-1) */
    zone_runtime_t *z = &s_exec.zones[zi];
    if (!z->active || z->rt_active) return false;
    /* A monitor-only or on/off zone has no heat to ride through: its dead reading is just marked invalid (on/off goes to its fail-safe)
     * and the firing continues. A heater zone needs at least one OTHER heating zone with a working TC (OFF-mode zones do not count). */
    const bool heater = !z->monitor_only && profile_executor_zone_drives_run(zi);
    if (heater && (rt_working_mask() & (uint8_t)~(1u << zi) & 0xFFu) == 0u) {
        /* M1: no other thermocouple works. A flapping zone (latched) whose reading has been plausible and moving for the 30 s debounce is taken back: a firing is never aborted while one thermocouple works. A frozen reading (never moved) or the guard 4 hand-off stays out. */
        bool back = false;
        for (uint8_t zj = 0; zj < MAX31856_CHANNEL_COUNT && zj < 8u && !back; zj++) {
            zone_runtime_t *zl = &s_exec.zones[zj];
            if (zj == zi || !zl->active || !zl->rt_active || !zl->rt_latched || zl->rt_g4 || zl->rt_solo || zl->faulted || zl->monitor_only ||
                zl->control_mode == ZONE_CONTROL_MODE_OFF || !profile_executor_zone_drives_run(zj) || !zl->actual_valid ||
                zl->rt_recover_s < RT_RECOVER_DEBOUNCE_S || !zl->rt_lat_moved) continue;
            zl->rt_latched = false;
            rt_return(zj, zl);
            ESP_LOGW(PE_TAG, "zone %u: the only other thermocouple that reads is taken back from its flapping latch", (unsigned)zj + 1u);
            back = true;
        }
        if (!back) return false;
    }
    ridethru_win_reset(&z->rt_win); /* rtct: a ride-through starts with a closed window and no payback debt */
    z->rt_active = true;
    z->rt_by_fall = false;
    z->rt_faults++;
    if (z->rt_faults > RT_MAX_FAULTS) z->rt_latched = true;
    z->rt_recover_s = 0.0f;
    z->rt_gap_forget = false; /* TCGAP rule B: the PID state is the one the zone has now; nothing runs the PID until the return */
    z->rt_follow = -1;
    z->rt_no_model = !heater || z->control_mode == ZONE_CONTROL_MODE_OFF;
    z->rt_ratio_sp_c = NAN;
    z->rt_ratio_nb = -1;
    { /* LOSTTC-HOLD: the learned ratio, frozen now: own mean relay-on share over the reference's. Not for guard 4's hand-off: that zone ran at full power on a reading that is not trusted */
        const uint8_t rm = rt_ref_mask(zi, rt_working_mask());
        const float ref = rt_ref_mean(rm, true);
        z->rt_ref_mask = rm;
        z->rt_lr = (heater && !z->rt_g4 && z->rt_learn_s >= RT_LEARN_MIN_S && ref > RT_LR_REF_FLOOR && z->rt_on_l > 0.0f) ? rt_lr_clamp(z->rt_on_l / ref) : NAN;
        z->rt_rate_loss = z->rt_rate;
        z->rt_sp_loss = zone_commanded_setpoint_c(z, zi);
        z->rt_own_rail = z->rt_duty_ema >= RT_LIMIT_DUTY;
        z->rt_limit = false;
        z->rt_owe_s = 0.0f;
    }
    z->pid_sensor_outage = true; /* if the PID resumes without a re-seed, re-base its derivative */
    /* Keep the last commanded duty as the starting point of the bumpless return. */
    z->rt_last_duty = isfinite(z->duty) ? z->duty : 0.0f;
    if (z->rt_g4) {
        /* g4follow: the caller logs its own line (the cause is not a lost thermocouple) */
    } else if (j7_zone) {
        ESP_LOGW(PE_TAG, "zone %u: the safety board's thermocouple is lost; the firing continues on the other thermocouples; fix the connector before the next firing", (unsigned)zi + 1u);
    } else if (!heater) {
        ESP_LOGW(PE_TAG, "zone %u thermocouple failed; reading marked invalid, firing continues (no heat effect)", (unsigned)zi + 1u);
    } else {
        ESP_LOGW(PE_TAG, "zone %u thermocouple failed; riding through on the other zones' thermocouples%s", (unsigned)zi + 1u,
                 z->rt_latched ? " (flapping: stays in ride-through for the rest of the firing)" : "");
    }
    return true;
}

/* u_ff hold estimate of one zone at setpoint sp: (sp - ambient) / K from the persisted model. false = no valid model (K, tau, L finite > 0). */
static bool rt_u_hold(uint8_t zi, float sp_c, float *out_u)
{
    float k = 0.0f, tau = 0.0f, l = 0.0f;
#ifndef ESP_PLATFORM
    if (g4opt_rt_hook) g4opt_rt_hook(1); /* g4opt study (host only): the ride-through model comes from the harness's own table, the trunk keeps its stub model */
#endif
    const bool have_model = zone_model_at(zi, sp_c, &k, &tau, &l);
#ifndef ESP_PLATFORM
    if (g4opt_rt_hook) g4opt_rt_hook(0);
#endif
    if (!have_model || !isfinite(k) || !isfinite(tau) || !isfinite(l) || !(k > 0.0f) || !(tau > 0.0f) ||
        !(l > 0.0f)) {
        return false;
    }
    const float amb = isfinite(s_exec.ambient_c) ? s_exec.ambient_c : 20.0f;
    float u = (sp_c - amb) / k;
    *out_u = (isfinite(u) && u > 0.0f) ? u : 0.0f;
    return *out_u > 0.0f; /* u_ff <= 0: no basis for a ratio, treated as no model */
}

/* The model pair ride-through needs to turn a neighbour's duty into this zone's duty: u_ff hold of the zone at its setpoint sp and of neighbour nb at its own. */
static bool rt_model_pair(uint8_t zi, int nb, float sp, float *uf, float *un)
{
    return rt_u_hold(zi, sp, uf) && rt_u_hold((uint8_t)nb, zone_commanded_setpoint_c(&s_exec.zones[nb], (uint8_t)nb), un);
}

static void rt_log_follow(uint8_t zi, int nb, bool no_model)
{
    if (nb >= 0 && !no_model) {
        ESP_LOGW(PE_TAG, "zone %u thermocouple failed; following zone %u", (unsigned)zi + 1u, (unsigned)nb + 1u);
    } else {
        ESP_LOGW(PE_TAG, "zone %u thermocouple failed; heat off (no other zone to follow)", (unsigned)zi + 1u);
    }
}

/* A copied share under the heater's shortest pulse (10 s of a 60 s window) would never switch the relay: a zone lost in a drying hold or a slow cool got no heat at all. The time it owes adds up and is given as one
 * shortest pulse when there is enough of it. */
RT_NOINLINE static float rt_render_share(zone_runtime_t *z, float d, float dt_s)
{
    const float win_s = (float)z->heater_cfg.window_ms / 1000.0f;
    const float min_s = (float)(z->heater_cfg.min_on_ms > HEATER_MIN_ON_MS_FLOOR ? z->heater_cfg.min_on_ms : HEATER_MIN_ON_MS_FLOOR) / 1000.0f;
    const float cut_s = min_s + 0.05f; /* 0.05 s: the heater counts whole ms, rounded down */
    const float pulse_s = win_s - cut_s < (float)z->heater_cfg.min_off_ms / 1000.0f ? win_s : cut_s; /* a rest of the window under the shortest off time is given too: the pulse is the whole window, and it waits until that much is owed */
    if (!(d > 0.0f) || !(win_s > min_s) || d >= 1.0f || (d * win_s >= min_s && pulse_s < win_s)) { /* where the heater only knows whole windows, every share under 1 is owed: a share of 0.5 gave full power */
        z->rt_owe_s = 0.0f;
        return d;
    }
    z->rt_owe_s += (d - (z->relay_commanded_on ? 1.0f : 0.0f)) * dt_s;
    z->rt_owe_s = z->rt_owe_s < 0.0f ? 0.0f : (z->rt_owe_s > 2.0f * pulse_s ? 2.0f * pulse_s : z->rt_owe_s);
    return z->rt_owe_s >= pulse_s - 0.05f ? pulse_s / win_s : 0.0f;
}

void ridethru_pass1(bool *want_relay_on, uint32_t dt_ms)
{
    const uint8_t working = rt_working_mask();
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < 8u; zi++) {
        zone_runtime_t *z = &s_exec.zones[zi];
        if (!z->active || z->faulted || !z->rt_active) continue;
        if (z->monitor_only || !profile_executor_zone_drives_run(zi)) { /* no heat to drive; the on/off path holds its fail-safe */
            z->rt_no_model = true;
            continue;
        }
        if (z->control_mode == ZONE_CONTROL_MODE_OFF) { /* an OFF zone never heats: duty 0 */
            z->rt_no_model = true;
            z->duty = 0.0f;
            z->rt_last_duty = 0.0f;
            want_relay_on[zi] = false;
            continue;
        }
#ifndef ESP_PLATFORM
        if (g4follow_off == 2 && g4opt_zoneoff[zi]) { /* g4opt option B (study only): the handed-off zone's heat is off for the rest of the firing */
            z->rt_no_model = true;
            z->duty = 0.0f;
            z->rt_last_duty = 0.0f;
            z->duty_breakdown.final_commanded = 0.0f;
            want_relay_on[zi] = false;
            continue;
        }
#endif
        if (z->rt_solo && !(z->rt_recover_s > 0.0f) && (working & (uint8_t)~(1u << zi)) != 0u) { /* another heating zone reads again: follow it now, instead of keeping the heat off to the end of the solo time. A zone whose own reading is back too (its 30 s check runs) returns by itself: following would start that check again, and from the fourth gap on keep it off its good reading for the rest of the firing */
            const bool forget = z->rt_gap_forget;
            z->rt_active = z->rt_solo = false;
            z->rt_faults--; /* the same gap, not a new one (ridethru_solo_enter counted it) */
            (void)ridethru_try_enter(zi); /* cannot refuse: a working zone exists, and the safety board's thermocouple was checked when the solo time began */
            z->rt_gap_forget = forget;
            if (!z->rt_active) continue; /* no heat this tick; the next guard 6 trip decides as before */
        }
        if (z->rt_solo) { /* TCGAP rule F: the zone's own mean duty, for a limited time */
            z->rt_solo_s += (float)dt_ms / 1000.0f;
            const bool solo_held = z->rt_solo_s <= z->rt_solo_limit_s; /* TCDROP-LATE: after the hold the zone stays in ride-through with its heat off for RT_SOLO_OFF_S more, except while its reading is back (not the safety board's thermocouple: its Pico trips S5 at 60 s) */
            const bool has_off = z->rt_solo_limit_s > RT_SOLO_HOLD_J7_S;
            if (z->rt_solo_s > z->rt_solo_limit_s + (has_off ? RT_SOLO_OFF_S : 0.0f) && !(has_off && z->rt_recover_s > 0.0f)) { /* used up. Not while the reading is back and its 30 s check runs: ended there, the zone went on without the step back of rt_return (a gap of 358 s: +0.80 cone); a reading that breaks off again ends it. No heat, and the next guard 6 trip (three invalid reads) faults as before */
                z->rt_active = false;
                z->rt_solo = false;
                z->rt_solo_done = true;
                z->duty = 0.0f;
                z->rt_last_duty = 0.0f;
                z->duty_breakdown.final_commanded = 0.0f;
                want_relay_on[zi] = false;
                ridethru_win_reset(&z->rt_win);
                thermal_guard_reset_keep_drift(&z->guard_state);
                continue;
            }
            const float sp_now = zone_commanded_setpoint_c(z, zi);
            if (isfinite(sp_now) && sp_now < z->rt_solo_sp_c - 0.5f) z->rt_solo_duty = 0.0f; /* the setpoint fell (a cooling segment): no heat from a stale duty */
            const bool live = z->rt_recover_s > 0.0f && z->actual_valid && !z->tc_held && z->actual_c - sp_now <= z->pid_cfg.pid_range_c; /* the reading is back (its 30 s debounce runs): the held duty is not blind */
            float ds = (solo_held || live) ? z->rt_solo_duty : 0.0f;
            if (!solo_held && z->actual_c > sp_now) ds = fmaxf(ds - z->pid_cfg.kp * (z->actual_c - sp_now), 0.0f); /* above the setpoint: less by the proportional part, as the PID would. A sheathed reading that was 1 C over it took all heat away for the 30 s, the kiln fell 33 C behind it and guard 2 ended a healthy firing (gaps of 110 to 135 s in the peak hold of a small kiln) */
            z->rt_follow = -1;
            z->duty = ds;
            z->rt_last_duty = z->rt_solo_duty; /* a return that does not keep the PID state starts from the held duty, not from the off phase */
            z->duty_breakdown.final_commanded = ds;
            want_relay_on[zi] = heater_output_duty(&z->heater_state, &z->heater_cfg, ds > 0.0f ? ridethru_win_render_duty(&z->rt_win, ds) : 0.0f, dt_ms); /* off is off: no payback of a current check's on-time */
            continue;
        }
        const int nb = ridethru_pick_neighbor(zi, working, MAX31856_CHANNEL_COUNT);
        const float sp = zone_commanded_setpoint_c(z, zi);
        bool changed = (nb != z->rt_follow);
        float d = 0.0f;
        if (nb >= 0 && isfinite(z->rt_lr)) { /* LOSTTC-HOLD: the learned ratio times the reference's relay-on share now */
            const uint8_t rm = rt_ref_mask(zi, working);
            if (rm != z->rt_ref_mask) { /* a reference zone was lost or came back: the same duty in terms of the new reference (long means of both, so a single tick's duty does not set it) */
                const float was = rt_ref_mean(z->rt_ref_mask, true), is = rt_ref_mean(rm, true);
                if (was > RT_LR_REF_FLOOR && is > RT_LR_REF_FLOOR) z->rt_lr = rt_lr_clamp(z->rt_lr * was / is);
                z->rt_ref_mask = rm;
            }
            z->rt_no_model = false;
            d = ridethru_duty(rt_ref_mean(rm, false), rt_lr_now(z));
            z->rt_limit = rt_at_limit(z, rm, working);
        } else {
        if (nb >= 0 && (nb != z->rt_ratio_nb || !(isfinite(z->rt_ratio_sp_c) && z->rt_ratio_sp_c == sp))) {
            /* the setpoint or the neighbour moved: recompute the ratio, once */
            float uf = 0.0f, un = 0.0f;
            z->rt_ratio = rt_model_pair(zi, nb, sp, &uf, &un) ? ridethru_ratio_clamp(uf, un) : 1.0f; /* no model either: the neighbour's own share. No heat at all left the zone more than 100 cones under and ended the firing in guard 4 */
            z->rt_no_model = false;
            z->rt_ratio_sp_c = sp;
            z->rt_ratio_nb = (int8_t)nb;
        }
        if (nb >= 0 && !z->rt_no_model) {
            const zone_runtime_t *r = &s_exec.zones[nb];
            const float now = r->rt_learn_s >= RT_ON_TAU_S ? r->rt_on : (r->guard_state.g1_probe ? r->pid_duty : r->duty); /* the first minutes of a firing have no mean yet. Round 5: a probing neighbour's forced full power is not copied: its PID duty is */
            d = ridethru_duty(now, z->rt_ratio);
        }
        z->rt_limit = nb >= 0 && !z->rt_g4 && rt_at_limit(z, rt_ref_mask(zi, working), working); /* guard 4's hand-off is a weak element: it follows its neighbour and nothing waits for it */
        }
        if (z->rt_limit) { /* never above what the zone itself used in this firing. Lost before anything was learned, or at a much lower temperature, that says nothing about its need now: full power like its references. What it
                              * had used in the first minutes or in a hold at 600 C held a middle zone, and with it the whole kiln, 4.5 cones low or for 60 hours */
            const float most = (isfinite(z->rt_lr) && sp - z->rt_sp_loss <= RT_PK_FAR_C) ? z->rt_on_pk : 1.0f;
            if (most > d) d = most;
        }
        if (changed) rt_log_follow(zi, nb, nb < 0 || z->rt_no_model);
        z->rt_follow = (int8_t)nb;
        z->duty = d;
        z->rt_last_duty = d;
        z->duty_breakdown.final_commanded = d;
        want_relay_on[zi] = heater_output_duty(&z->heater_state, &z->heater_cfg, rt_render_share(z, ridethru_win_render_duty(&z->rt_win, d), (float)dt_ms / 1000.0f), dt_ms); /* rtct: payback on top of the copied duty */
    }
}

/* tcdrop: a fall-entered zone returns only when its reading has stayed within TC_HOLD_RECOVER_BAND_C of the median of the working
 * neighbours' readings (the same 30 s debounce); with no working neighbour it cannot return (it also could not have entered). */
static bool rt_near_neighbours(uint8_t zi)
{
    float v[8];
    uint8_t n = 0;
    const uint8_t m = rt_working_mask();
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT && j < 8u; j++) {
        if (j != zi && (m & (1u << j)) && isfinite(s_exec.zones[j].actual_cal_c)) v[n++] = s_exec.zones[j].actual_cal_c;
    }
    if (n == 0u || !isfinite(s_exec.zones[zi].actual_cal_c)) return false;
    for (uint8_t a = 1; a < n; a++) {
        float t = v[a];
        int8_t b = (int8_t)a - 1;
        while (b >= 0 && v[b] > t) { v[b + 1] = v[b]; b--; }
        v[b + 1] = t;
    }
    const float med = (n & 1u) ? v[n / 2u] : 0.5f * (v[n / 2u - 1u] + v[n / 2u]);
    return fabsf(s_exec.zones[zi].actual_cal_c - med) <= TC_HOLD_RECOVER_BAND_C;
}

RT_NOINLINE void ridethru_tc_hold_tick(void)
{
    const uint32_t now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    /* L2/M5: fast-fall detection and its ride-through entry exist only in a RUNNING firing. Anywhere else (PAUSED, an autotune run,
     * a finished run) the thresholds are cleared and the fall latches dropped; the dropout hold itself is unaffected. */
    if (s_exec.state != PROFILE_EXEC_RUNNING || s_exec.at_run) {
        tc_hold_bank_clear_thresholds();
        tc_hold_bank_refresh_longest(now_ms);
        return;
    }
    /* L3: the peers of the shared-fall check are the heating zones with a working thermocouple (the ride-through working set); a
     * monitor-only, on/off, OFF-mode, ride-through or faulted zone has no threshold and so is neither detected nor a peer. */
    float thr[TC_HOLD_CH] = { 0 };
    const uint8_t working = rt_working_mask();
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < 8u; zi++) {
        zone_runtime_t *z = &s_exec.zones[zi];
        uint8_t tm = 0;
        if (!(working & (1u << zi)) || !zones_config_get_thermo_mask(zi, &tm)) continue;
        const float t = tc_hold_threshold_c(isfinite(z->actual_cal_c) ? z->actual_cal_c : 0.0f, s_exec.ambient_c,
                                            z->ff_tau_s, z->ff_enabled && z->ff_k_dc > 0.0f);
        for (uint8_t c = 0; c < TC_HOLD_CH; c++) {
            if ((tm & (1u << c)) && t > thr[c]) thr[c] = t;
        }
    }
    const uint8_t dropped = tc_hold_bank_take_dropped();
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < 8u; zi++) {
        zone_runtime_t *z = &s_exec.zones[zi];
        uint8_t tm = 0;
        if (!z->active || !(dropped & 0x1Fu) || !zones_config_get_thermo_mask(zi, &tm) || !(tm & dropped)) continue;
        if (!z->rt_active && !ridethru_zone_uses_j7(zi) && ridethru_try_enter(zi)) {
            z->rt_by_fall = true;
            ESP_LOGW(PE_TAG, "zone %u thermocouple reading dropped; riding through on the other zones until it matches them again",
                     (unsigned)zi + 1u);
        }
    }
    tc_hold_bank_set_thresholds(thr, TC_HOLD_CH);
    tc_hold_bank_refresh_longest(now_ms);
}

/* G4SAG M4 (dropmark): a zone whose raw reading falls DS_DROP_C or more below its trailing level (an exponential mean of about DS_TAU_S seconds, so a step of one tick or of a few
 * seconds shows at full size, while noise of 5 to 8 C, a heater-switch step and a slow fall do not) and has not come back to within DS_BACK_C of the old level after DS_BACK_S is marked for the rest of the run:
 * a slipped or detached thermocouple. The mark only withholds the put-off endings (plateau_goes_on_now, defer_sag_verdict): the old ending stands. Never a fault, a stop or a duty change.
 * Only a RUNNING firing; a pause, an invalid or held reading, or a ride-through zone takes the level again (the age counts only valid readings). */
#define DS_DROP_C 10.0f
#define DS_BACK_C 5.0f
#define DS_BACK_S 300.0f
#define DS_TAU_S 20.0f
#define DS_SLOPE_TAU_S 120.0f
#define DS_PAR_S 120.0f
/* G4SAG-WAIT (study 10.8): the mark is withdrawn when the reading comes back: a door that closes, a draught that stops, a heater step that ends. A jump back (the reading 20 s ago, an exponential mean, is DS_JUMP_FRAC of the fall or at least DS_JUMP_MIN_C
 * below the reading now) or a return to within DS_BACK_C of the old level that moved on at its climb, within DS_WITHDRAW_S of the mark. A slipped thermocouple stays parallel under the old level and does not come back. */
#define DS_WITHDRAW_S 3600.0f /* a jump back counts for an hour after the mark */
#define DS_RETURN_S 1200.0f /* the slow return to the old level only for 20 minutes after the mark: the old level moves on at a climb measured over 3 minutes, an error that grows with time (a slip on a ramp that speeds up passed 5 C under it after 33 minutes) */
#define DS_JUMP_MIN_C 5.0f
#define DS_JUMP_FRAC 0.6f /* of the fall when it was found (a heater step of 8 to 12 C comes back by the same size) */
RT_NOINLINE static void dropmark_withdraw_tick(uint8_t zi, float v, bool ok, float dt_s)
{
    zone_runtime_t *z = &s_exec.zones[zi];
    if (s_exec.state != PROFILE_EXEC_RUNNING || s_exec.at_run || !z->active || z->rt_active || !isfinite(dt_s) || dt_s <= 0.0f || z->tc_held || !ok || !isfinite(v)) { z->ds_ema_c = NAN; return; } /* a pause, a dropout: nothing is judged, the age does not count */
    z->ds_mk_age_s += dt_s;
    if (z->ds_mk_age_s > DS_WITHDRAW_S) return;
    if (!isfinite(z->ds_ema_c)) { z->ds_ema_c = v; return; }
    const float jump = fmaxf(DS_JUMP_MIN_C, DS_JUMP_FRAC * z->ds_mk_drop_c);
    const float moved_old = z->ds_ref_c + z->ds_rise_c_s * z->ds_mk_age_s;
    if (v >= z->ds_ema_c + jump || (z->ds_mk_age_s <= DS_RETURN_S && v >= moved_old - DS_BACK_C)) {
        z->ds_marked = false; z->ds_pending = false; z->ds_ema_c = v; z->ds_slope_c_s = 0.0f;
        ESP_LOGW(PE_TAG, "zone %u: the reading came back (%.0f C): the mark of the sudden fall is withdrawn", (unsigned)zi + 1u, (double)v);
        return;
    }
    z->ds_ema_c += (dt_s >= DS_TAU_S ? 1.0f : dt_s / DS_TAU_S) * (v - z->ds_ema_c);
}

RT_NOINLINE void dropmark_tick(uint8_t zi, const float *raw_c, const bool *sensor_ok, float dt_s)
{
    zone_runtime_t *z = &s_exec.zones[zi];
    const float v = raw_c[zi];
    if (z->ds_marked) { dropmark_withdraw_tick(zi, v, sensor_ok[zi], dt_s); return; }
    if (s_exec.state != PROFILE_EXEC_RUNNING || s_exec.at_run || !z->active || z->rt_active || !isfinite(dt_s) || dt_s <= 0.0f) { z->ds_ema_c = NAN; z->ds_pending = false; return; } /* a pause (the kiln cools), an autotune or a ride-through: the level is taken again afterwards */
    if (z->tc_held || !sensor_ok[zi] || !isfinite(v)) { z->ds_ema_c = NAN; z->ds_pending = false; return; } /* a dropout or a held reading: the level is taken again (a lost reading is no slip; it has its own rules) */
    if (z->ds_pending) {
        if (v >= z->ds_ref_c + z->ds_rise_c_s * z->ds_age_s - DS_BACK_C) { z->ds_pending = false; z->ds_ema_c = v; z->ds_slope_c_s = 0.0f; return; } /* the old level moves on at the climb it had: a ramp climbs 20 C in 5 minutes and passes the old level on its own */
        const float age0 = z->ds_age_s;
        z->ds_age_s += dt_s;
        if (age0 < DS_PAR_S && z->ds_age_s >= DS_PAR_S) z->ds_mid_c = v; /* the reading two minutes after the fall (a momentary fall is over by then) */
        if (z->ds_age_s >= DS_BACK_S) {
            if (z->ds_rise_c_s > 0.0f && v - z->ds_mid_c < 0.75f * z->ds_rise_c_s * (z->ds_age_s - DS_PAR_S)) { z->ds_pending = false; z->ds_ema_c = NAN; return; } /* the climb of the old level stopped (the ramp ended during the fall): the old level it is compared with is no longer a prediction; not a slip that stays parallel to it */
            { /* the old level at the mark and its climb since the fall (the reading's own climb from 2 minutes after the fall: a slip climbs on parallel to it, a door that is still open too): the level moves on at this climb from now on */
                const float mid_rise = z->ds_age_s > DS_PAR_S ? (v - z->ds_mid_c) / (z->ds_age_s - DS_PAR_S) : 0.0f;
                z->ds_ref_c += z->ds_rise_c_s * z->ds_age_s; z->ds_rise_c_s = mid_rise > 0.0f ? mid_rise : 0.0f;
                z->ds_marked = true; z->ds_mk_age_s = 0.0f; z->ds_ema_c = v; z->ds_slope_c_s = 0.0f; }
            ESP_LOGW(PE_TAG, "zone %u: the reading fell %.0f C within seconds and has not come back in %.0f minutes: no put-off ending for this zone in this run (a slipped thermocouple?)", (unsigned)zi + 1u, (double)(z->ds_ref_c - v), (double)(DS_BACK_S / 60.0f));
        }
        return;
    }
    if (!isfinite(z->ds_ema_c)) { z->ds_ema_c = v; z->ds_slope_c_s = 0.0f; return; }
    const float rise = z->ds_slope_c_s > 0.0f ? z->ds_slope_c_s : 0.0f;
    const float lvl = z->ds_ema_c + rise * DS_TAU_S; /* the mean lags a climbing reading by climb x tau */
    if (v <= lvl - DS_DROP_C) { z->ds_pending = true; z->ds_ref_c = lvl; z->ds_rise_c_s = rise; z->ds_age_s = 0.0f; z->ds_mk_drop_c = lvl - v; return; }
    const float e0 = z->ds_ema_c;
    z->ds_ema_c += (dt_s >= DS_TAU_S ? 1.0f : dt_s / DS_TAU_S) * (v - z->ds_ema_c);
    z->ds_slope_c_s += (dt_s >= DS_SLOPE_TAU_S ? 1.0f : dt_s / DS_SLOPE_TAU_S) * ((z->ds_ema_c - e0) / dt_s - z->ds_slope_c_s);
}

/* tcstep (owner 2026-12-22, docs/sim/STEPFAULT_STUDY.md): a reading that jumps by TS_JUMP_C or more between two samples TS_SAMPLE_S apart and STAYS there raises a
 * notice (never a fault, never a stop, never an input to a guard or a start). A clean step needs a smooth reading before it (the sample before moved
 * TS_PRE_C or less); a fall or rise already under way is a fast excursion, not a step. Persistence: for TS_CONFIRM_N - 1 more samples (60 s) the reading
 * must keep the same side of where the pre-jump trend would be, at least TS_KEEP_C away, and its offset must stay within 0.5 to 1.5 times the offset at the
 * jump (the plant answers a step: a high step makes the PID cut the heat and the true temperature falls on its own, so the offset may shrink by half). A
 * spike that returns, or a fast excursion that recovers, fails that and moves to the suppress state, in which the return itself is not a candidate (up to
 * TS_SUPPRESS_N samples, ended as soon as the reading is back near the old trend). Only readings of a RUNNING firing count; an invalid reading, a
 * ride-through zone or an autotune run restarts the sampling (a pause skips this tick, so profile_executor_resume() restarts it: the kiln cools while paused); a reading held by the 15 s dropout hold only pauses it (its recovery has its own
 * note). The reading only: a setpoint jump does not trigger. A lid or door event moves every zone: a candidate is dropped (suppress state) when another valid running zone moved 10 C or more the same way over the same sample (a single-zone kiln keeps the plain rule). Executor task, lock held. Scalar locals only: this sits on the executor's checked stack path. */
#define TS_JUMP_C 25.0f
#define TS_PRE_C 10.0f
#define TS_KEEP_C 15.0f
#define TS_SAMPLE_S 10.0f
#define TS_CONFIRM_N 7u   /* the jump sample is k = 1; confirmed at k = 7, 60 s later */
#define TS_SUPPRESS_N 60u
#define TS_SLOPE_MAX_C 3.0f
/* One shared 10 s sample clock (s_exec, PSRAM): every zone samples on the same executor tick, so the zones' moves are over the same interval. Called once per tick
 * in the control block, before the zone loop. A held zone skips a sample (it keeps its pre-hold ts_prev_c); an invalid or ride-through zone resets as before. */
void tcstep_clock(float dt_s)
{
    s_exec.ts_due = false;
    if (s_exec.state != PROFILE_EXEC_RUNNING || s_exec.at_run || !isfinite(dt_s)) {
        s_exec.ts_clock_s = 0.0f;
        return;
    }
    s_exec.ts_clock_s += dt_s;
    if (s_exec.ts_clock_s < TS_SAMPLE_S) return;
    s_exec.ts_clock_s = s_exec.ts_clock_s > 3.0f * TS_SAMPLE_S ? 0.0f : s_exec.ts_clock_s - TS_SAMPLE_S;
    s_exec.ts_n++;
    s_exec.ts_due = true;
}

/* M2: a lid or door event moves EVERY zone; a real thermocouple step affects one. True when another counted zone moved TS_PEER_C or more the same way (sign of mv) over this
 * shared sample. A counted peer is active, not faulted (its tick has stopped), not in ride-through, not held, not latched, with a valid reading now and a live sampling.
 * A peer earlier in the zone loop has already taken this sample (its ts_dmv_c, over exactly one interval: ts_contig); a later one has not, so its move is its raw reading
 * minus its sample of the previous shared tick (it must have taken that one). */
#define TS_PEER_C 10.0f
RT_NOINLINE static bool tcstep_peer_moved(uint8_t zi, float mv, const float *raw_c, const bool *ok)
{
    for (uint8_t p = 0; p < MAX31856_CHANNEL_COUNT && p < 8u; p++) {
        const zone_runtime_t *q = &s_exec.zones[p];
        if (p == zi || !q->active || q->faulted || q->rt_active || q->tc_held || q->ts_state == 3u || !ok[p] || !isfinite(raw_c[p]) || !isfinite(q->ts_prev_c)) continue;
        float m;
        if (p < zi) {
            if (q->ts_n != s_exec.ts_n || !q->ts_contig) continue;
            m = q->ts_dmv_c;
        } else {
            if (q->ts_n != (uint16_t)(s_exec.ts_n - 1u)) continue;
            m = raw_c[p] - q->ts_prev_c;
        }
        if (fabsf(m) >= TS_PEER_C && ((m > 0.0f) == (mv > 0.0f))) return true;
    }
    return false;
}

RT_NOINLINE void tcstep_mark_pause_fall(uint8_t zi, float fall_c)
{
    zone_runtime_t *z = &s_exec.zones[zi];
    if (z->ts_state == 3u) return;
    const float r = fall_c > 999.0f ? -999.0f : -fall_c;
    z->ts_step_c = (int16_t)(r >= 0.0f ? r + 0.5f : r - 0.5f);
    z->ts_state = 3u;
    ESP_LOGW(PE_TAG, "zone %u thermocouple reading fell by %d C during the pause and stayed; check the thermocouple, the firing continues", (unsigned)zi + 1u, (int)z->ts_step_c);
}

RT_NOINLINE void tcstep_tick(uint8_t zi, const float *raw_c, const bool *sensor_ok, float dt_s)
{
    zone_runtime_t *z = &s_exec.zones[zi];
    const float v = raw_c[zi];
    const bool ok = sensor_ok[zi];
    if (z->ts_state == 3u) return;
    if (z->active && z->tc_held && s_exec.state == PROFILE_EXEC_RUNNING && !z->rt_active) return; /* a held reading (the 15 s dropout hold) is not a reading: the sample is skipped, and the first fresh reading is compared with the last one before the hold */
    if (s_exec.state != PROFILE_EXEC_RUNNING || s_exec.at_run || !z->active || z->rt_active || !ok || !isfinite(v) || !isfinite(dt_s)) {
        z->ts_prev_c = NAN;
        z->ts_state = 4u; /* priming: the first shared sample after a gap is skipped (the reading may still be settling, e.g. a ride-through exit on the tick the spike ends), the second records the level */
        z->ts_contig = false;
        z->ts_move_c = z->ts_slope_c = z->ts_dmv_c = 0.0f; /* L2: no stale trend survives an invalid / ride-through / recovery gap */
        return;
    }
    if (!s_exec.ts_due) return;
    if (z->ts_state == 4u) {
        z->ts_state = 0u;
        return;
    }
    const float prev = z->ts_prev_c;
    z->ts_contig = isfinite(prev) && z->ts_n == (uint16_t)(s_exec.ts_n - 1u);
    z->ts_n = s_exec.ts_n;
    z->ts_prev_c = v;
    z->ts_dmv_c = isfinite(prev) ? v - prev : 0.0f;
    if (z->ts_state == 0u) {
        if (!isfinite(prev)) return;
        const float mv = v - prev;
        if (fabsf(mv) >= TS_JUMP_C) {
            const float pre = z->ts_move_c; /* prev - the sample before it */
            z->ts_k = 1u;
            if (fabsf(pre) > TS_PRE_C || tcstep_peer_moved(zi, mv, raw_c, sensor_ok)) { /* already moving fast, or the other zones moved with it (lid, door): not a step; wait for the reading to come back to where it was */
                z->ts_base_c = prev - (fabsf(pre) > TS_PRE_C ? pre : 0.0f);
                z->ts_slope_c = 0.0f;
                z->ts_state = 2u;
            } else {
                z->ts_base_c = prev;
                z->ts_d1_c = v - (prev + z->ts_slope_c);
                z->ts_state = 1u;
            }
        } else {
            z->ts_move_c = mv;
            z->ts_slope_c = mv > TS_SLOPE_MAX_C ? TS_SLOPE_MAX_C : (mv < -TS_SLOPE_MAX_C ? -TS_SLOPE_MAX_C : mv);
        }
        return;
    }
    z->ts_k++;
    const float d = v - (z->ts_base_c + z->ts_slope_c * (float)z->ts_k);
    if (z->ts_state == 1u) {
        const float m = fabsf(d), m1 = fabsf(z->ts_d1_c);
        if (((d > 0.0f) == (z->ts_d1_c > 0.0f)) && m >= TS_KEEP_C && m >= 0.5f * m1 && m <= 1.5f * m1 && !tcstep_peer_moved(zi, z->ts_d1_c, raw_c, sensor_ok)) { /* the confirm window re-checks the peers: a lid fall that straddles two samples */
            if (z->ts_k >= TS_CONFIRM_N) {
                const float r = d > 999.0f ? 999.0f : (d < -999.0f ? -999.0f : d);
                z->ts_step_c = (int16_t)(r >= 0.0f ? r + 0.5f : r - 0.5f);
                z->ts_state = 3u;
                ESP_LOGW(PE_TAG, "zone %u thermocouple reading jumped by %d C and stayed; check the thermocouple, the firing continues", (unsigned)zi + 1u, (int)z->ts_step_c);
            }
            return;
        }
        z->ts_state = 2u;
    }
    if (fabsf(d) <= TS_KEEP_C || z->ts_k >= TS_SUPPRESS_N) {
        z->ts_state = 0u;
        z->ts_slope_c = 0.0f; /* the sample pair across the return says nothing about the trend */
        z->ts_move_c = fabsf(d) <= TS_KEEP_C ? 0.0f : z->ts_dmv_c; /* L1: a timeout with the reading still offset keeps the real last move, so the smooth-before check is not bypassed */
    }
}

/* TCNOISE (docs/sim/TCNOISE_STUDY.md, rule in tc_noise_detect.h): advice only. Called once per executor tick after this tick's relays were applied, so
 * z->relay_commanded_on is the command of THIS tick; the detector finds the zone's own edge from it (and the other zones' edges for the peer veto). It runs in every
 * RUNNING state of the executor, an autotune run included (its relay phase, driven by the engine, has its own instance in autotune_engine_allzones_relay.c); it counts a
 * zone only while the zone is active, not faulted and not in ride-through, with a valid, not held reading. Nothing here reads or writes anything the control, the guards or
 * the run state use: the only output is z->tcn.latched. Executor task, lock held. Scalar locals only (the executor's checked stack path). */
RT_NOINLINE void tcnoise_tick_all(const float *raw_c, const bool *ok, float dt_s)
{
    int8_t edge[MAX31856_CHANNEL_COUNT];
    bool counted[MAX31856_CHANNEL_COUNT];
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        zone_runtime_t *z = &s_exec.zones[zi];
        counted[zi] = s_exec.state == PROFILE_EXEC_RUNNING && z->active && !z->faulted;
        if (!counted[zi]) {
            tcn_off(&z->tcn);
            edge[zi] = 0;
            continue;
        }
        edge[zi] = tcn_edge(&z->tcn, z->relay_commanded_on);
    }
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        if (!counted[zi]) continue;
        zone_runtime_t *z = &s_exec.zones[zi];
        const bool was = z->tcn.latched;
        float rate_cap_c_per_s = 0.0f;
        {
            float ceiling_c_per_hr = 0.0f;
            if (zones_config_get_max_ramp(zi, &ceiling_c_per_hr) && isfinite(ceiling_c_per_hr) && ceiling_c_per_hr > 0.0f) rate_cap_c_per_s = ceiling_c_per_hr / 3600.0f;
        }
        const bool reading_ok = ok[zi] && isfinite(raw_c[zi]) && !z->rt_active && !z->tc_held;
        (void)tcn_tick(&z->tcn, raw_c[zi], reading_ok, edge[zi], tcn_peer_edge(edge, MAX31856_CHANNEL_COUNT, zi), dt_s, rate_cap_c_per_s);
        if (z->tcn.latched && !was) {
            ESP_LOGW(PE_TAG, "zone %u thermocouple reading jumps when the zone's own heater switches; check the thermocouple, its tube and wires when the kiln is cold and unplugged, the firing continues", (unsigned)zi + 1u);
        }
    }
}

/* The autotune engine's relay phase has its own detector instance (the engine drives the relays then); when it latches it tells the executor so the run card and the LCD show it live too.
 * Takes the executor lock; the engine calls it outside its own lock. */
void profile_executor_tcnoise_mark(uint8_t zi)
{
    if (zi >= MAX31856_CHANNEL_COUNT || s_exec.lock == NULL) return;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    if (!s_exec.zones[zi].tcn.latched) {
        s_exec.zones[zi].tcn.latched = true;
        ESP_LOGW(PE_TAG, "zone %u thermocouple reading jumps when the zone's own heater switches (autotune relay test); check the thermocouple, its tube and wires when the kiln is cold and unplugged", (unsigned)zi + 1u);
    }
    xSemaphoreGive(s_exec.lock);
}

uint8_t tcnoise_latched_mask(void)
{
    uint8_t m = 0u;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) if (s_exec.zones[zi].tcn.latched) m = (uint8_t)(m | (1u << zi));
    return m;
}

/* TCGAP rule B: may the zone resume with the PID state it had when its gap began? Yes when the gap (repeated gaps add up, see rt_gap_s) lasted at most RT_GAP_KEEP_MAX_S, nothing re-based the PID during it (a
 * pause, a gain/model/mode reload: rt_gap_forget), the zone is a PID zone, and the reading that came back is plausible: within TC_HOLD_RECOVER_BAND_C of the working neighbours' median, or with none of them
 * of the zone's own reading before the gap. A reading outside that (a wrong value) re-seeds as before, bumpless at the duty the zone ran. Setpoint, segment and plan edits during the gap do not matter: the PID
 * resumes against the real error of the live reading, which is what it would see without a gap (the integral is anti-windup limited as always, the derivative is re-based). */
static bool rt_keep_pid_state(uint8_t zi, const zone_runtime_t *z)
{
    if (z->rt_gap_forget || !(z->rt_gap_s <= RT_GAP_KEEP_MAX_S)) return false;
    if (z->monitor_only || !profile_executor_zone_drives_run(zi)) return false;
    if (z->control_mode != ZONE_CONTROL_MODE_PID && z->control_mode != ZONE_CONTROL_MODE_PID_FUZZY) return false;
    if (!isfinite(z->actual_cal_c)) return false;
    if ((rt_working_mask() & (uint8_t)~(1u << zi) & 0xFFu) != 0u) return rt_near_neighbours(zi);
    return isfinite(z->rt_ref_c) && fabsf(z->actual_cal_c - z->rt_ref_c) <= TC_HOLD_RECOVER_BAND_C;
}

static uint8_t s_rt_leave_shield; /* ticks left after a kept return (TCGAP: the neighbours' membership change at the return) */

/* The zones whose gap the shield covers (bit = zone): the invalid reading before the entry, a gap rule B covers, and (for 3 ticks) a zone that just returned. */
static uint8_t s_rt_leave_mask;

static uint8_t rt_shield_mask(void)
{
    uint8_t m = (s_rt_leave_shield > 0u) ? s_rt_leave_mask : 0u;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < 8u; zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi];
        if (z->active && !z->faulted && !z->rt_active && !z->actual_valid && !z->monitor_only && z->control_mode != ZONE_CONTROL_MODE_OFF && profile_executor_zone_drives_run(zi) && s_exec.state == PROFILE_EXEC_RUNNING && !s_exec.at_run) m |= (uint8_t)(1u << zi); /* the invalid reading before the ride-through entry (guard 6 counts three reads) */
        if (z->active && z->rt_active && !z->rt_g4 && !z->rt_solo && !z->rt_latched && !z->rt_gap_forget && z->rt_gap_s <= RT_GAP_KEEP_MAX_S) m |= (uint8_t)(1u << zi);
    }
    return m;
}

bool ridethru_membership_shielded(void)
{
    return s_rt_leave_shield > 0u || rt_shield_mask() != 0u;
}

bool ridethru_membership_shielded_for(uint8_t zi, uint16_t diff)
{
    const uint8_t m = rt_shield_mask();
    if (m == 0u) return false;
    if (diff == 0u) return true; /* cause unknown: covered, as before */
    uint16_t allowed = m; /* a covered zone's own bit among the neighbours' signature */
    if (zi < 8u && (m & (1u << zi)) != 0u) allowed |= 0x0100u; /* and its own qualification (COUPLING_MEMBERSHIP_QUALIFIES_BIT) */
    return (diff & (uint16_t)~allowed) == 0u; /* any other bit (e.g. another zone's interlock) is a real change: re-seed */
}

/* A zone that is not in ride-through: repays the gap age, remembers its last live reading (rule B's reference), keeps the mean of its PID duty (rule F) and clears a used-up hold after a 30 s valid reading. */
static void rt_normal_tick(zone_runtime_t *z, bool sensor_ok, float dt_s)
{
    if (z->rt_gap_s > 0.0f) {
        z->rt_gap_s -= dt_s;
        if (z->rt_gap_s < 0.0f) z->rt_gap_s = 0.0f;
    }
    if (z->rt_solo_done) {
        z->rt_recover_s = sensor_ok ? z->rt_recover_s + dt_s : 0.0f;
        if (z->rt_recover_s >= RT_RECOVER_DEBOUNCE_S) { z->rt_solo_done = false; z->rt_recover_s = 0.0f; }
    }
    if (sensor_ok && s_exec.state == PROFILE_EXEC_RUNNING && !s_exec.at_run && isfinite(z->actual_cal_c)) {
        z->rt_ref_c = z->actual_cal_c;
        if (isfinite(z->pid_duty) && dt_s > 0.0f) z->rt_duty_ema += (z->pid_duty - z->rt_duty_ema) * (dt_s / (RT_DUTY_EMA_TAU_S + dt_s));
    }
}

/* The zone leaves ride-through for its own reading: kept PID state (rule B) or a bumpless re-seed, fresh guard windows. */
static void rt_return(uint8_t zi, zone_runtime_t *z)
{
    const bool keep = rt_keep_pid_state(zi, z);
    if (keep) {
        /* TCGAP rule B: the PID state is the one it had when the gap began (nothing ran it); only its derivative is re-based, on the first live reading. */
        z->pid_sensor_outage = true;
        s_rt_leave_mask = (uint8_t)((s_rt_leave_shield > 0u ? s_rt_leave_mask : 0u) | (1u << zi)); /* zones that return together (one cable) are all covered */
        s_rt_leave_shield = 3u;
    } else {
        /* Bumpless return to the zone's own PID at the duty it was running, derivative re-based on the live reading. */
        if (!z->monitor_only && profile_executor_zone_drives_run(zi) && z->control_mode != ZONE_CONTROL_MODE_OFF) {
            seed_bumpless_with_ff(z, zi, z->rt_last_duty);
            pid_reseed_derivative(&z->pid_state, z->actual_c);
        }
        z->pid_sensor_outage = false;
        z->fuzzy_prev_effective_ki = z->pid_cfg.ki;
        z->rt_gap_s = 0.0f; /* the PID state is new */
    }
    z->rt_gap_forget = false;
    const bool solo = z->rt_solo;
    z->rt_solo = false;
    z->rt_solo_done = false;
    if (solo) {
        thermal_guard_reset_keep_drift(&z->guard_state); /* rule F may repeat without a limit: guard 4's clock goes on */
        bool settle = true; /* guard 1 as after a pause, also inside the hold: the forced off window of the current check costs a kiln at its power limit 20 C, and a gap of 30 s ended it in guard 1 */
        if (z->rt_solo_s > z->rt_solo_limit_s) { /* the heat was off: for the setpoint too this is the end of a pause */
            const float wall_s = (float)(uint32_t)((uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS) - s_rt_solo_ms[zi]) / 1000.0f; /* the solo clock stands still in a pause, the kiln goes on cooling */
            settle = !exec_solo_resume(zi, fmaxf(wall_s, z->rt_solo_s));
        }
        if (settle) thermal_guard_g1_settle(&z->guard_state);
    }
    else thermal_guard_reset(&z->guard_state); /* fresh windows: the dead period must not count against guards 1-4, 7 */
    ridethru_win_reset(&z->rt_win); /* rtct: ride-through ends: drop the window state */
    z->rt_active = false;
    z->rt_by_fall = false;
    z->rt_recover_s = 0.0f;
    z->rt_follow = -1;
    if (keep) ESP_LOGW(PE_TAG, "zone %u thermocouple recovered; own PID resumed with the state it had before the gap", (unsigned)zi + 1u);
    else ESP_LOGW(PE_TAG, "zone %u thermocouple recovered; own PID resumed at duty %.2f", (unsigned)zi + 1u, (double)z->rt_last_duty);
}

void ridethru_recovery_tick(const bool *sensor_ok, float dt_s)
{
    if (s_rt_leave_shield > 0u) s_rt_leave_shield--;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < 8u; zi++) {
        zone_runtime_t *z = &s_exec.zones[zi];
        if (z->active) rt_learn_tick(zi, z, sensor_ok[zi], dt_s);
        if (z->active && !z->rt_active) rt_normal_tick(z, sensor_ok[zi], dt_s);
        if (!z->active || !z->rt_active) continue;
        z->rt_gap_s += dt_s;
        if (z->rt_latched && !z->rt_solo) {
            /* M1 (test audit): a latched zone that is not the guard 4 hand-off keeps a record of how long its reading has been plausible and moving; ridethru_try_enter takes it back when no other thermocouple works. */
            if (!z->rt_g4 && sensor_ok[zi] && isfinite(z->actual_c)) {
                if (z->rt_recover_s <= 0.0f) { z->rt_lat_ref_c = z->actual_c; z->rt_lat_moved = false; }
                else if (z->actual_c != z->rt_lat_ref_c) z->rt_lat_moved = true;
                z->rt_recover_s += dt_s;
            } else {
                z->rt_recover_s = 0.0f;
            }
            continue;
        }
        /* a latched zone with no other thermocouple (rt_solo) has nothing to follow: a flapping contact still returns to its own reading after the 30 s debounce (else each gap holds an open-loop duty for the full 100 s beside a valid reading) */
        if (!sensor_ok[zi] || (z->rt_by_fall && !rt_near_neighbours(zi))) {
            z->rt_recover_s = 0.0f;
            continue;
        }
        z->rt_recover_s += dt_s;
        if (z->rt_recover_s < RT_RECOVER_DEBOUNCE_S) continue;
        rt_return(zi, z);
    }
}

/* LOSTTC-HOLD: a lost zone leaves the ramp lock (its reading is dead). When it was at full power at the loss, or is now, and the kiln is at its limit, it would be behind like the others: the setpoint waits while the
 * working zones' mean is more than the lock's band under it, also when the only lagging one has been released as weak. Without this the setpoint walks away from the released zone and guard 4 ends the firing.
 * Only while every working zone is at full power: one with power left gets it from a setpoint that moves on. Waiting then held a healthy kiln (one element at 0.8) 25 C under a setpoint that never moved again. */
RT_NOINLINE void ridethru_lock_hold(bool *lock_ok)
{
    if (!*lock_ok || s_exec.state != PROFILE_EXEC_RUNNING || s_exec.at_run) return;
    const uint8_t working = rt_working_mask();
    float gap = 0.0f, band = 0.0f;
    uint8_t n = 0;
    bool lost = false;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && zi < 8u; zi++) {
        const zone_runtime_t *z = &s_exec.zones[zi];
        if (z->active && !z->faulted && z->rt_active && z->rt_limit && (z->rt_own_rail || z->rt_last_duty >= RT_LIMIT_DUTY)) { lost = true; band = EXEC_RAMP_LOCK_BAND_C(zi); }
        if (working & (1u << zi)) {
            if (z->rt_duty_ema < RT_LIMIT_DUTY) return;
            gap += s_exec.target_c - z->actual_c;
            n++;
        }
    }
    if (lost && n != 0u && gap > band * (float)n) *lock_ok = false;
}

void ridethru_filter_lock(bool *lock_ok, uint8_t *lagging)
{
    const uint8_t m = ridethru_mask();
    if (m == 0 || (*lagging & m) == 0) return;
    *lagging &= (uint8_t)~m;
    *lock_ok = (*lagging == 0);
}

bool ridethru_guards_run(const zone_runtime_t *z, bool tc_less_onoff)
{
    return !tc_less_onoff && !z->rt_active;
}

/* g3gate: a ride-through zone has no trusted reading, but its relay still switches, so guard 3's CT path still runs (and only that path).
 * true = this call newly tripped the zone's guard state. noinline: its own small frame (it calls thermal_guard_ct_tick, so not a leaf), which the checked executor stack path measured at no increase. */
RT_NOINLINE bool ridethru_ct_guard_tick(zone_runtime_t *z, bool tc_less_onoff, const thermal_guard_input_t *gin)
{
    if (tc_less_onoff || !z->rt_active) return false;
    return thermal_guard_ct_tick(&z->guard_state, gin);
}

/* rtct: the forced CT sampling window (ridethru_window.h). Applies to every entry into ride-through (a hard fault today; the tcdrop package adds a
 * fast-fall entry while the guard state is not latched): it keys on rt_active only. No per-zone CT evidence (gin->ct_evidence false) = no window. */
RT_NOINLINE bool ridethru_window_tick(zone_runtime_t *z, bool tc_less_onoff, bool running, bool paused, bool heat_blocked, const thermal_guard_input_t *gin, bool nat_on, float d)
{
    if (tc_less_onoff || !z->rt_active) {
        ridethru_win_reset(&z->rt_win);
        return false;
    }
    ridethru_win_in_t in = {
        .running = running,
        .paused = paused,
        .tripped = z->guard_state.is_tripped && z->guard_state.reason != THERMAL_GUARD_TRIP_SENSOR_INVALID,
        /* heat blocked (K4 open, authority): the relay is open whatever the heater decided, so a CT sample reads 0 A for a reason that proves nothing: treat the tick like a stale one */
        .ct_ok = gin->ct_evidence && !gin->ct_stale && !heat_blocked,
        .ct_stale = gin->ct_stale || (gin->ct_evidence && heat_blocked),
        .ct_below = isfinite(gin->ct_current_a) && gin->ct_current_a < gin->ct_weld_threshold_a,
        .nat_on = nat_on,
        .d = d,
        .dt_s = gin->dt_s,
        /* the cap denied this zone's relay this tick (relay_denied_reason is re-derived every tick), or heat is blocked: deferred_on_ms / the block own that time, not the debt */
        .skip_account = heat_blocked || z->relay_denied_reason == PROFILE_EXEC_RELAY_DENIED_LOAD_CAP,
        .heater = &z->heater_state,
    };
    in.window_ms = z->heater_cfg.window_ms; in.min_on_ms = z->heater_cfg.min_on_ms; in.min_off_ms = z->heater_cfg.min_off_ms;
    ridethru_win_band(z->heater_cfg.window_ms, z->heater_cfg.min_on_ms, z->heater_cfg.min_off_ms, &in.d_min, &in.d_max); /* per-zone heater timing */
    return ridethru_win_step(&z->rt_win, &in);
}

/* rtct: the executor's one call. A hold forces the relay off, presents relay_held_off to guard 3, rewinds the heater state to the "decided OFF"
 * outcome (the load-cap path's heater_output_note_denied(): no phantom on-pulse for the min-on hold, no phantom cycle) and names the reason for the
 * status (PROFILE_EXEC_RELAY_DENIED_CT_CHECK). before-tick values are the caller's snapshot from the top of the tick. true = this zone is held. */
RT_NOINLINE bool ridethru_window_apply(zone_runtime_t *z, bool tc_less_onoff, bool running, bool paused, bool heat_blocked, thermal_guard_input_t *gin, bool *want_relay_on,
                                       bool relay_on_before_tick, uint32_t cycles_before_tick)
{
    if (!ridethru_window_tick(z, tc_less_onoff, running, paused, heat_blocked, gin, *want_relay_on, z->duty)) return false;
    gin->relay_held_off = true;
    *want_relay_on = false;
    heater_output_note_denied(&z->heater_state, relay_on_before_tick, cycles_before_tick);
    z->relay_denied_reason = PROFILE_EXEC_RELAY_DENIED_CT_CHECK;
    return true;
}

/* rtct: an open window holds the relay off, so guard 3's CT plausibility latch must not count that zone's heater decision as relay-on time (it reads about 0 A). */
bool ridethru_window_open(const zone_runtime_t *z)
{
    return z->rt_active && z->rt_win.left_s > 0.0f;
}

/* MED-5: a ride-through zone whose TC reads valid again (debounce running, or flap-latched) has no guard 5 of its own; its raw reading is
 * checked against the zone's max temperature here. true = escalate MAX_TEMP (global). */
bool ridethru_maxtemp_trip(uint8_t zi, float raw_c, bool sensor_ok)
{
    const zone_runtime_t *z = &s_exec.zones[zi];
    if (!z->active || !z->rt_active || !sensor_ok || !isfinite(raw_c)) return false;
    float max_c = 0.0f, min_c = 0.0f;
    (void)zones_config_get_temp_limits(zi, &max_c, &min_c); /* same use as the executor start: 0 = none */
    return max_c > 0.0f && (raw_c + fmaxf(z->tc_lag_corr_c, 0.0f)) >= max_c; /* same sheath lead as guard 5 */
}

/* The per-tick wiring of the MED-5 check: trip, then escalate MAX_TEMP on the global path. True = the whole run faulted. */
bool ridethru_maxtemp_tick(uint8_t zi, float raw_c, bool sensor_ok)
{
    /* MED-5: a reading at or above max on the same tick is recorded as MAX_TEMP (no time cap on ride-through, owner 2026-12-22). */
    return ridethru_maxtemp_trip(zi, raw_c, sensor_ok) && escalate_guard_trip(zi, THERMAL_GUARD_TRIP_MAX_TEMP, RT_MAXTEMP_DETAIL);
}

/* g4follow (owner 2026-12-23, variant 1 of docs/sim/G4FOLLOW_STUDY.md). A guard 4 drift trip that is not a finished-short end ONLY because the reading does not climb (every other
 * finished-short condition holds: the zone at its rail the whole drift period, its own current proven live and recent, no valid peer far below, a weak-zone release earlier in the run,
 * an ordinary firing with the abort-the-whole-firing policy) puts the zone into ride-through on a peer, found by the existing rule (ridethru_try_enter / ridethru_pick_neighbor), latched
 * for the rest of the firing, and clears its guard latch; the firing carries on. No peer with a working reading: false, the fault stays. noinline and a small frame: the executor task
 * stack has no headroom. */
/* g4follow: true when ride-through can drive zone zi from a peer: a working neighbour exists (the one ridethru_pass1 would pick once zi is in ride-through) and the stored model gives
 * the ratio for both zones (rt_model_pair, the lookup ridethru_pass1 uses). Without it ride-through could only copy the peer 1:1, and a weak element is a real fault: the zone faults as before instead. */
void g4f_win_reset(void)
{
    memset(s_exec.g4f_win, 0, sizeof(s_exec.g4f_win));
}

/* Samples at a relay edge are not settled (unlike ctn_drift_tick with CTN_SETTLE_S): a partial sample lowers a pulsing zone's mean. The caller keys on the heater decision, not relay_cmd.
 * Effect on rule E: the own zone is at full power (continuously on, no edges) so its mean is not lowered; pulsing peers have their means lowered, which makes a hand-off LESS likely. Safe direction. */
RT_NOINLINE void g4f_win_tick(uint8_t zi, bool on_sample, float cur_a, float dt_s)
{
    if (zi >= MAX31856_CHANNEL_COUNT || !isfinite(dt_s) || dt_s <= 0.0f) return;
    g4f_win_t *w = &s_exec.g4f_win[zi];
    w->t_in_s += dt_s;
    if (w->t_in_s >= G4F_WIN_BUCKET_S * (float)G4F_WIN_BUCKETS) { /* a gap as long as the window: start over */
        memset(w, 0, sizeof(*w));
    }
    while (w->t_in_s >= G4F_WIN_BUCKET_S) {
        w->t_in_s -= G4F_WIN_BUCKET_S;
        w->idx = (uint8_t)((w->idx + 1u) % G4F_WIN_BUCKETS);
        w->as[w->idx] = 0.0f;
        w->on_s[w->idx] = 0.0f;
    }
    if (on_sample && isfinite(cur_a) && cur_a >= G4E_SAMPLE_MIN_A) {
        w->as[w->idx] += cur_a * dt_s;
        w->on_s[w->idx] += dt_s;
    }
}

bool g4f_win_mean(uint8_t zi, float *mean_a)
{
    if (zi >= MAX31856_CHANNEL_COUNT || mean_a == NULL) return false;
    const g4f_win_t *w = &s_exec.g4f_win[zi];
    float as = 0.0f, on = 0.0f;
    for (uint8_t i = 0; i < G4F_WIN_BUCKETS; i++) { as += w->as[i]; on += w->on_s[i]; }
    if (!(on >= G4E_MIN_ON_S)) return false;
    *mean_a = as / on;
    return true;
}

/* Rule E (coordinator ruling 2026-12-24, docs/sim/G4FOLLOW_STUDY.md section 11): the zone's element is weak when its own window mean current reaches the floor, every peer that has
 * enough samples also reaches it (a peer with samples but a mean under the floor makes the comparison untrustworthy: not eligible), at least one peer has samples, and own / own nameplate
 * is at most G4E_WEAK_RATIO_NORM times the mean of peer / peer nameplate. The mains voltage cancels in that ratio, so only coil_power_w is used. If the nameplate of any zone involved is unknown,
 * the plain currents are compared (own at most G4E_WEAK_RATIO_FALLBACK times the peers' mean). Never uses the stored normal current. peer_a[i] <= 0 (no samples) is skipped by the caller. */
bool g4follow_rule_e(float own_a, float own_w, uint8_t n_peers, const float *peer_a, const float *peer_w)
{
    if (!(isfinite(own_a) && own_a >= G4E_CUR_FLOOR_A) || n_peers == 0u || peer_a == NULL) return false;
    float sum_a = 0.0f, sum_n = 0.0f;
    bool norm = isfinite(own_w) && own_w > 0.0f;
    for (uint8_t i = 0; i < n_peers; i++) {
        if (!(isfinite(peer_a[i]) && peer_a[i] >= G4E_CUR_FLOOR_A)) return false;
        sum_a += peer_a[i];
        if (peer_w != NULL && isfinite(peer_w[i]) && peer_w[i] > 0.0f) sum_n += peer_a[i] / peer_w[i]; else norm = false;
    }
    if (norm) return (own_a / own_w) <= G4E_WEAK_RATIO_NORM * (sum_n / (float)n_peers);
    return own_a <= G4E_WEAK_RATIO_FALLBACK * (sum_a / (float)n_peers);
}

/* Gathers the window means of zone zi and of its working peers and applies rule E. Small frame (executor stack has no headroom): fixed arrays of MAX31856_CHANNEL_COUNT floats. */
RT_NOINLINE static bool g4follow_weak_element(uint8_t zi)
{
    float own = 0.0f, own_w = 0.0f;
    if (!g4f_win_mean(zi, &own)) return false; /* no CT samples / not enough relay-on seconds: not eligible */
    if (!zones_config_get_coil_power_w(zi, &own_w)) own_w = 0.0f;
    const uint8_t peers = (uint8_t)(rt_working_mask() & ~(1u << zi));
    float pa[MAX31856_CHANNEL_COUNT], pw[MAX31856_CHANNEL_COUNT];
    uint8_t n = 0;
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT && j < 8u; j++) {
        if (!(peers & (1u << j))) continue;
        float m = 0.0f, w = 0.0f;
        if (!g4f_win_mean(j, &m)) continue; /* a peer without enough relay-on samples (off, no sensor) is not compared */
        if (!zones_config_get_coil_power_w(j, &w)) w = 0.0f;
        pa[n] = m;
        pw[n] = w;
        n++;
    }
    return g4follow_rule_e(own, own_w, n, pa, pw);
}

RT_NOINLINE static bool g4follow_can_follow(uint8_t zi)
{
    const int nb = ridethru_pick_neighbor(zi, (uint8_t)(rt_working_mask() & ~(1u << zi)), MAX31856_CHANNEL_COUNT);
    float uf = 0.0f, un = 0.0f;
    return nb >= 0 && rt_model_pair(zi, nb, zone_commanded_setpoint_c(&s_exec.zones[zi], zi), &uf, &un);
}

#if defined(__GNUC__)
__attribute__((noinline))
#endif
bool g4follow_try(uint8_t zi, thermal_guard_state_t *gs)
{
#ifndef ESP_PLATFORM
    g4follow_calls++;
    if (g4follow_off == 1) return false; /* 1 = off (option A); 2 = g4opt option B (zone off, study only) */
#endif
    if (gs == NULL || gs->reason != THERMAL_GUARD_TRIP_DRIFT || gs->g4f_end_ok || !gs->g4f_follow_ok) return false; /* g4f_end_ok: a climbing zone still finishes short */
    if (s_exec.wzr.rel_mask == 0u || s_exec.at_run || s_exec.state != PROFILE_EXEC_RUNNING || zi >= MAX31856_CHANNEL_COUNT) return false;
    if (zones_config_get_continue_on_zone_trip()) return false; /* that policy does not end the firing on a zone trip: unchanged */
    for (uint8_t oz = 0; oz < MAX31856_CHANNEL_COUNT && oz < 8u; oz++) if (s_exec.zones[oz].active && s_exec.zones[oz].rt_g4) return false; /* one hand-off per firing at most (rt_g4 is latched until the firing ends) */
#ifndef ESP_PLATFORM
    if (g4follow_off != 2)
#endif
    if (!g4follow_weak_element(zi)) return false; /* rule E: only a zone whose own element draws clearly less live current than its peers (the cause is then known); every other drift trip faults as today */
    if (!g4follow_can_follow(zi)) return false; /* no stored model for the zone or its peer: the fault stays */
    zone_runtime_t *z = &s_exec.zones[zi];
    z->rt_g4 = true; /* before the entry, so it logs no thermocouple line */
    if (!ridethru_try_enter(zi)) { /* needs another heating zone with a working reading; a J7 zone needs the protocol 20 Pico */
        z->rt_g4 = false;
        return false;
    }
#ifndef ESP_PLATFORM
    if (g4follow_off == 2 && zi < 8u) g4opt_zoneoff[zi] = true;
#endif
    z->rt_latched = true; /* stays on the peer for the rest of the firing, never returns to its own reading */
    ESP_LOGW(PE_TAG, "zone %u stopped climbing at its rail and its element draws clearly less current than the other zones (weak or worn element): guard 4 handed it to a peer, the firing continues", (unsigned)zi + 1u);
#ifndef ESP_PLATFORM
    g4follow_hits++;
    g4follow_zone = (int)zi;
#endif
    thermal_guard_clear(gs);
    return true;
}
#ifndef ESP_PLATFORM
int g4follow_off = 0, g4follow_hits = 0, g4follow_zone = -1, g4follow_calls = 0;
bool g4opt_zoneoff[8];
void (*g4opt_rt_hook)(int enter);
#endif
