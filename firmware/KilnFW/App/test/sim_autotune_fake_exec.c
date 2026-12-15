// sim_autotune_fake_exec.c -- see sim_autotune_fake_exec.h.
#include <math.h>
#include <string.h>

#include "test_common.h"
#include "sim_autotune_fake_exec.h"
#include "../drivers/control/profile_executor_state.h"

#include "freertos/FreeRTOS.h"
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

void fx_inject_fault(int zone)
{
    if (!fx.open) return;
    fx.state = PROFILE_EXEC_FAULTED;
    if (zone >= 0 && zone < SFE_MAX_ZONES) fx.zone_fault[zone] = true;
    fx.relays_off = true;
}

void fx_inject_pause(void)
{
    if (fx.open) fx.state = PROFILE_EXEC_PAUSED;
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
        out->zone[z].reading_c = fx.rd[z];
        out->zone[z].duty = fx.duty[z];
        out->zone[z].on_ticks = fx.on_ticks[z];
    }
    fx.ticks = 0;
    memset(fx.on_ticks, 0, sizeof(fx.on_ticks));
    return true;
}

bool profile_executor_at_stop_for_handover(void)
{
    FX_NO_LOCK();
    if (!run_active()) return false;
    if (fx.state == PROFILE_EXEC_IDLE) return true; /* the hand-over gap: no-op */
    if (fx.state != PROFILE_EXEC_RUNNING && fx.state != PROFILE_EXEC_DONE) return false; /* FAULTED, PAUSED: refuse, change nothing */
    if (fx.s) { sfe_close(fx.s); fx.s = NULL; }
    fx.state = PROFILE_EXEC_IDLE;
    fx.relays_off = true;
    return true; /* board lock stays set; no fault or latch is touched */
}
