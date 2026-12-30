// sim_autotune_fake_exec.c -- see sim_autotune_fake_exec.h.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "test_common.h"
#include "sim_autotune_fake_exec.h"
#include "../drivers/control/profile_executor_state.h"
#include "../drivers/control/thermal_guard.h"

#include "freertos/FreeRTOS.h"
static bool s_gap_valid; /* E3o: see fx_gap_plant */
#include "freertos/semphr.h" /* g_test_stub_lock_depth: process-wide depth of held stub mutexes */

static struct {
    bool open;            /* session exists */
    bool board_lock;      /* the run, or the hand-over gap */
    sfe_session_t *s;
    sfe_cfg_t cfg;
    sfe_cfg_t caller;
    float max_temp_c, max_ramp;
    uint8_t state;        /* profile_exec_state_t */
    bool relays_off;
    uint16_t ticks;
    float sp[SFE_MAX_ZONES], rd[SFE_MAX_ZONES], duty[SFE_MAX_ZONES];
    uint16_t on_ticks[SFE_MAX_ZONES];
    bool zone_fault[SFE_MAX_ZONES];
    char fault_reason[96];
    int8_t fault_zone;
    int lock_violations;
    sfe_result_t *res;
} fx;

/* The E3h header rule. Counted (not aborted) so the self-test can prove the detector itself works. */
#define FX_NO_LOCK()                                                       \
    do {                                                                   \
        if (g_test_stub_lock_depth > 0) fx.lock_violations++;              \
    } while (0)

static void trace_cb(void *ctx, float t_s, const float setpoint_c[SFE_MAX_ZONES], const float reading_c[SFE_MAX_ZONES],
                     const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    (void)ctx;
    for (int z = 0; z < fx.cfg.plant.zone_count; z++) {
        fx.sp[z] = setpoint_c[z];
        fx.rd[z] = reading_c[z];
        fx.duty[z] = duty[z];
        if (relay[z]) fx.on_ticks[z]++;  /* delivered: after min-on / min-off */
    }
    fx.ticks++;
    if (fx.caller.trace) fx.caller.trace(fx.caller.trace_ctx, t_s, setpoint_c, reading_c, duty, relay);
}

bool fx_open(const sfe_cfg_t *cfg, sfe_result_t *out, float max_temp_c, float max_ramp_c_per_hr)
{
    if (fx.open || !cfg || !out || !(max_temp_c > 0.0f) || !(max_ramp_c_per_hr > 0.0f)) return false;
    { const int v = fx.lock_violations; memset(&fx, 0, sizeof(fx)); fx.lock_violations = v; } /* only fx_reset_lock_violations clears it */
    fx.caller = *cfg;
    fx.cfg = *cfg;
    fx.cfg.trace = trace_cb;
    fx.cfg.trace_ctx = NULL;
    s_gap_valid = false;
    fx.s = sfe_open(&fx.cfg, out);
    if (!fx.s) return false;
    fx.open = true;
    fx.board_lock = true;
    fx.max_temp_c = max_temp_c;
    fx.max_ramp = max_ramp_c_per_hr;
    fx.state = PROFILE_EXEC_RUNNING;
    fx.res = out;
    return true;
}

bool fx_tick(void)
{
    if (!fx.open || fx.state != PROFILE_EXEC_RUNNING) return false;
    if (!sfe_step(fx.s)) {
        fx.state = PROFILE_EXEC_DONE;
        fx.relays_off = true;
        return false;
    }
    return true;
}

void fx_close(void)
{
    if (fx.s) sfe_close(fx.s);
    int v = fx.lock_violations;
    memset(&fx, 0, sizeof(fx));
    fx.lock_violations = v; /* survives close and the next fx_open; only fx_reset_lock_violations clears it */
}

const char *fx_fault_text = NULL; /* test override of the injected fault_reason */

void fx_inject_fault(int zone)
{
    if (!fx.open) return;
    fx.state = PROFILE_EXEC_FAULTED;
    /* A global guard trip marks EVERY zone faulted (profile_executor_relay_io.c); the causing zone is fault_zone only. */
    for (int z = 0; z < SFE_MAX_ZONES; z++) fx.zone_fault[z] = true;
    fx.fault_zone = (zone >= 0 && zone < SFE_MAX_ZONES) ? (int8_t)zone : -1;
    fx.relays_off = true;
    snprintf(fx.fault_reason, sizeof(fx.fault_reason), "%s", fx_fault_text ? fx_fault_text : "guard 3: zone over-temperature");
}

void fx_inject_pause(void)
{
    if (fx.open) fx.state = PROFILE_EXEC_PAUSED;
}

bool fx_inject_element_weak(int zone, float fraction)
{
    return fx.open && fx.s && sfe_inject_element_weak(fx.s, zone, fraction);
}

bool fx_inject_tc_detached(int zone, float coupling)
{
    return fx.open && fx.s && sfe_inject_tc_detached(fx.s, zone, coupling);
}

float fx_true_element_c(int zone)
{
    return (fx.open && fx.s) ? sfe_zone_element_c(fx.s, zone) : NAN;
}

float fx_zone_duty(int zone) { return (fx.open && fx.s) ? sfe_zone_duty(fx.s, zone) : 0.0f; }
bool fx_zone_held_off(int zone) { return fx.open && fx.s && sfe_zone_held_off(fx.s, zone); }

/* kilnmodel 5b: the plant's sensor node of a zone (the true temperature the guard events are reported against) */
float fx_true_sensor_c(int zone)
{
    const sim_kiln_state_t *st = (fx.open && fx.s) ? sfe_plant_state(fx.s) : NULL;
    return (st && zone >= 0 && zone < SIM_KILN_MAX_ZONES) ? sim_kiln_true_section_c(st, zone) : NAN;
}

bool fx_relays_off(void) { return !fx.open || fx.relays_off; }
int fx_lock_violations(void) { return fx.lock_violations; }
void fx_reset_lock_violations(void) { fx.lock_violations = 0; }
const sfe_result_t *fx_result(void) { return fx.res; }

bool profile_executor_at_board_lock(void) { return fx.board_lock; }
void profile_executor_at_board_lock_set(bool on)
{
    if (!on && fx.open) fx_close();
    fx.board_lock = on && fx.open;
}

static bool run_active(void) { return fx.open && fx.board_lock; }

bool profile_executor_at_hold_now(float t_c)
{
    FX_NO_LOCK();
    if (!run_active() || fx.state != PROFILE_EXEC_RUNNING) return false;
    if (!isfinite(t_c) || t_c > fx.max_temp_c) return false;
    if (!sfe_hold_now(fx.s, t_c, 0.0f, NULL)) return false; /* open-ended, no seed (Q13), entered at once */
    return true;
}

static uint8_t s_fx_aux_mask;
void fx_set_aux_mask(uint8_t mask) { s_fx_aux_mask = mask; } /* E3q: the aux claim mask the engine polls when the aux option is set */
uint8_t profile_executor_aux_claim_mask(void) { return s_fx_aux_mask; } /* E3l: the engine polls it when the aux option is set (0 unless E3q sets it) */

bool profile_executor_at_end_hold(void)
{
    FX_NO_LOCK();
    if (!run_active() || fx.state != PROFILE_EXEC_RUNNING) return false;
    if (!sfe_end_hold(fx.s)) return false;
    return true;
}

bool profile_executor_at_set_rate(float r)
{
    FX_NO_LOCK();
    if (!run_active() || fx.state != PROFILE_EXEC_RUNNING) return false;
    if (!isfinite(r) || !(r > 0.0f) || r > fx.max_ramp) return false;
    return sfe_set_rate(fx.s, r);
}

fx_snap_reading_hook_t g_fx_snap_reading_hook;
fx_snap_post_hook_t g_fx_snap_post_hook;

uint8_t g_stub_tcn_marked; /* TCNOISE: zones the engine's relay-phase detector told the executor about */
void profile_executor_tcnoise_mark(uint8_t zi) { if (zi < 8u) g_stub_tcn_marked = (uint8_t)(g_stub_tcn_marked | (1u << zi)); }
bool profile_executor_at_snapshot(profile_exec_at_snapshot_t *out)
{
    FX_NO_LOCK();
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!run_active()) return false;
    out->valid = true;
    out->state = fx.state;
    out->running = fx.state == PROFILE_EXEC_RUNNING;
    out->dwelling = fx.s && sfe_in_dwell(fx.s);
    out->ticks = fx.ticks;
    out->fault_zone = -1;
    if (fx.state == PROFILE_EXEC_FAULTED) {
        snprintf(out->fault_reason, sizeof(out->fault_reason), "%s", fx.fault_reason);
        out->fault_zone = fx.fault_zone;
    }
    out->segment_index = (uint8_t)(fx.s ? sfe_cur_seg(fx.s) : 0);
    const sfe_tick_info_t *ti = sfe_tick_info();
    if (fx.open && fx.s && ti && ti->valid) {
        out->ramp_lock_held = ti->ramp_lock_held;
        out->stretching = ti->stretched;
    }
    for (int z = 0; z < fx.cfg.plant.zone_count && z < MAX31856_CHANNEL_COUNT; z++) {
        out->zone[z].active = true;
        out->zone[z].faulted = fx.zone_fault[z];
        out->zone[z].reading_valid = true;
        out->zone[z].setpoint_c = fx.sp[z];
        out->zone[z].reading_c = g_fx_snap_reading_hook ? g_fx_snap_reading_hook(z, fx.rd[z]) : fx.rd[z];
        out->zone[z].duty = fx.duty[z];
        out->zone[z].on_ticks = fx.on_ticks[z];
        out->zone[z].kprime_c_per_s = fx.s ? sfe_kprime(fx.s, z) : 0.0f;
        out->zone[z].l_meas_s = fx.s ? sfe_l_meas(fx.s, z) : 0.0f;
    }
    if (g_fx_snap_post_hook) g_fx_snap_post_hook(out);
    fx.ticks = 0;
    memset(fx.on_ticks, 0, sizeof(fx.on_ticks));
    return true;
}

static sim_kiln_state_t s_gap_sim;
static sim_kiln_cfg_t s_gap_cfg;

bool fx_gap_plant(sim_kiln_state_t **st, sim_kiln_cfg_t **cfg)
{
    if (!s_gap_valid) return false;
    *st = &s_gap_sim;
    *cfg = &s_gap_cfg;
    return true;
}

void profile_executor_at_engine_heartbeat(void) {}
void profile_executor_at_g3_phase_begin(uint8_t zone_mask, bool carry) { (void)zone_mask; (void)carry; } /* atrelayct: no CT in the fake executor */
void profile_executor_at_g3_refresh(void) {}
fx_g3_hook_fn fx_g3_hook = NULL; /* a sim installs a CT model here; NULL = no CT evidence (the zero input) */
void profile_executor_at_g3_evidence(thermal_guard_input_t *gin, uint8_t zi, bool relay_on, float dt_s) { if (fx_g3_hook) fx_g3_hook(gin, zi, relay_on, dt_s); }
void profile_executor_at_set_relay_zones(uint8_t zone_mask, float t_test_c) { (void)zone_mask; (void)t_test_c; }

bool profile_executor_at_stop_for_handover(void)
{
    FX_NO_LOCK();
    if (!run_active()) return false;
    if (fx.state == PROFILE_EXEC_IDLE) return true; /* the hand-over gap: no-op */
    if (fx.state != PROFILE_EXEC_RUNNING && fx.state != PROFILE_EXEC_DONE) return false; /* FAULTED, PAUSED: refuse, change nothing */
    if (fx.s) { s_gap_valid = sfe_plant_copy(fx.s, &s_gap_sim, &s_gap_cfg); sfe_close(fx.s); fx.s = NULL; }
    fx.state = PROFILE_EXEC_IDLE;
    fx.relays_off = true;
    return true; /* board lock stays set; no fault or latch is touched */
}

/* ---- E3k: profile_executor_run_autotune() and halt(), so the real all-zones engine can start its own run ---- */
static struct {
    bool have;
    sfe_cfg_t tmpl;
    float max_temp_c, max_ramp;
    profile_exec_at_cfg_t last_cfg;
    profile_t last_prof;
    sfe_result_t res;
    int halt_calls;
} fxr;
static uint32_t s_fx_win_ms, s_fx_on_ms;
void fx_set_heater(uint32_t window_ms, uint32_t min_on_ms) { s_fx_win_ms = window_ms; s_fx_on_ms = min_on_ms ? min_on_ms : 10000u; }

void fx_set_template(const sfe_cfg_t *tmpl, float max_temp_c, float max_ramp_c_per_hr)
{
    s_gap_valid = false; /* a new run: the old hand-over plant is gone */
    fxr.tmpl = *tmpl;
    fxr.max_temp_c = max_temp_c;
    fxr.max_ramp = max_ramp_c_per_hr;
    fxr.have = true;
}
const profile_exec_at_cfg_t *fx_last_cfg(void) { return &fxr.last_cfg; }
const profile_t *fx_last_prof(void) { return &fxr.last_prof; }
int fx_halt_calls(void) { return fxr.halt_calls; }
int fx_cur_seg(void) { return (fx.open && fx.s) ? sfe_cur_seg(fx.s) : 0; }

bool profile_executor_run_autotune(const profile_t *prof, const profile_exec_at_cfg_t *cfg, char *err_msg, size_t err_cap)
{
    FX_NO_LOCK();
    if (err_msg && err_cap) err_msg[0] = '\0';
    if (!fxr.have || !prof || !cfg || fx.open || prof->segment_count < 1 || prof->segment_count > SFE_MAX_SEGS) {
        if (err_msg && err_cap) snprintf(err_msg, err_cap, "fake executor: no template or a bad profile");
        return false;
    }
    fxr.last_prof = *prof;
    fxr.last_cfg = *cfg;
    sfe_set_first_heat_rate_cpm(cfg->first_heat_rate_cpm); /* the engine's estimate from the entered kiln size and power (0 = unknown) */
    sfe_cfg_t c = fxr.tmpl;
    memset(c.seg, 0, sizeof(c.seg));
    c.n_seg = prof->segment_count;
    for (int i = 0; i < prof->segment_count; i++) {
        c.seg[i].rate_c_per_hr = prof->segments[i].ramp_c_per_hr;
        c.seg[i].target_c = prof->segments[i].target_c;
        const uint32_t dm = prof->segments[i].dwell_min;
        c.seg[i].hold_s = dm >= PROFILE_EXEC_AT_OPEN_DWELL_MIN ? 7200.0f : 60.0f * (float)dm; /* the open dwell lasts until end_hold */
    }
    /* bootstrap per the cfg the engine passed: every bootstrap zone gets the bootstrap PID (kp/ki/range as handed over) */
    for (int z = 0; z < c.plant.zone_count && z < MAX31856_CHANNEL_COUNT; z++) {
        if (cfg->zone[z].bootstrap) {
            sfe_zone_t bz;
            sfe_bootstrap_zone(fxr.max_temp_c, &bz);
            c.zone[z] = bz;
            c.zone[z].pid.kp = cfg->zone[z].kp;
            c.zone[z].pid.ki = cfg->zone[z].ki;
            c.zone[z].pid.pid_range_c = cfg->zone[z].pid_range_c;
        }
    }
    if (s_fx_win_ms > 0u) c.heater = (heater_output_cfg_t){ .window_ms = s_fx_win_ms, .min_on_ms = s_fx_on_ms, .min_off_ms = 2000u };
    sfe_bootstrap_apply(&c, fxr.max_temp_c, SFE_BOOT_DEFAULT); /* sets cfg.adapt (the executor's at_bp wiring) */
    for (int z = 0; z < c.plant.zone_count && z < MAX31856_CHANNEL_COUNT; z++) {
        if (cfg->zone[z].bootstrap) {
            c.zone[z].pid.kp = cfg->zone[z].kp;
            c.zone[z].pid.ki = cfg->zone[z].ki;
        }
    }
    memset(&fxr.res, 0, sizeof(fxr.res));
    if (!fx_open(&c, &fxr.res, fxr.max_temp_c, fxr.max_ramp)) {
        if (err_msg && err_cap) snprintf(err_msg, err_cap, "fake executor: session did not open");
        return false;
    }
    return true;
}

void profile_executor_halt(void)
{
    FX_NO_LOCK();
    fxr.halt_calls++;
    if (fx.open) {
        fx.state = PROFILE_EXEC_IDLE;
        fx.relays_off = true;
        fx_close();
    }

}
