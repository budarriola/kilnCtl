// sim_autotune_szct (phase-1 study, ROADMAP "fully-off low windows") derived from sim_autotune_engine -- E2 of docs/AUTOTUNE_ALL_ZONES.md (sec 7.5): the engine-in-the-loop harness.
//
// The REAL autotune_engine*.c (all five files, #included into this one translation unit like
// test_autotune_engine_prestart.c does) runs against the S1 plant (sim_kiln, sim_kiln_presets.c) at 1 s ticks:
//   - MAX31856_read_all() is replaced by the plant's quantised readings (every plant zone is a channel);
//   - the relay-mask write is replaced by a recorder; the delivered duty of a 1 s tick is the relay state the
//     engine's real heater_output.c left at the end of that tick, fed back into sim_kiln_step();
//   - the clock (g_test_stub_tick) advances 1 s per tick; the executor is faked at its start/zone-active API by
//     the shared stubs (autotune_engine_host_stubs.h, extracted from the prestart test).
// E3 adds the M1 orchestrator cases (plan 7.5 cases 2-20) on top of this harness; E2 pins case 1's core: a
// single-zone STEP run reaches DONE on a small kiln and the fit matches the plant, and every big preset is stopped
// by A0a while the small ones are not. Target and relay runs are left to E3 (see the plan E2 row). GOLDEN (below) is checked with a tolerance far above float
// noise; the harness is deterministic and prints the observed values so a drift is visible.
//
// Own executable (build_host_tests.ps1 "sim_autotune_engine"): defines the real zones_config_* fakes and s_at.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "test_common.h"

#include "esp_err.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "sim_plant.h"
#include "sim_kiln_presets.h"

/* E3o: the relay phase is off unless a case turns it on (the cases that predate it end at the dwell, as before). */
static bool s_az_relay_test_on = true;
#define AZ_RELAY_ENABLED() (s_az_relay_test_on)
#include "../drivers/control/autotune_engine.c"
#include "../drivers/control/autotune_engine_guard.c"
#include "../drivers/control/autotune_engine_step_identify.c"
#include "../drivers/control/autotune_engine_relay.c"
#include "../drivers/control/autotune_engine_coupling.c"
#include "../drivers/control/autotune_engine_allzones.c"
#include "../drivers/control/autotune_engine_allzones_fit.c"
#include "../drivers/control/autotune_engine_allzones_trace.c"
#include "../drivers/control/autotune_engine_allzones_guard.c"
#include "../drivers/control/autotune_engine_allzones_relay.c"

// ---- plant glue ------------------------------------------------------------------------------------------
static sim_kiln_cfg_t s_kcfg;
static sim_kiln_state_t s_kst;
static int s_spike_from = -1, s_spike_to = -1; /* E3b: reading spike window (ticks), +s_spike_c on zone 0 */
static float s_spike_c = 0.0f;
static uint8_t s_relay_state = 0; /* bit z = zone z's relay closed */

#define AT_HOST_STUBS_OWN_THERMO_READ
#define AT_HOST_STUBS_OWN_RELAY_WRITE

static float quantise_c(float c)
{
    return roundf(c / MAX31856_TC_TEMP_C_PER_LSB) * MAX31856_TC_TEMP_C_PER_LSB;
}

esp_err_t MAX31856_read_all(MAX31856BusClass *bus, MAX31856Reading *out, size_t max_readings, size_t *out_count)
{
    (void)bus;
    TEST_CHECK(g_test_stub_lock_depth == 0, "thermo read happens outside any lock");
    size_t n = 0;
    for (int z = 0; z < s_kcfg.zone_count && n < max_readings; z++) {
        memset(&out[n], 0, sizeof(out[n]));
        out[n].channel = (uint8_t)z;
        out[n].tc_temperature_c = quantise_c(sim_kiln_reading_c(&s_kst, &s_kcfg, z) +
                                             ((z == 0 && s_spike_from >= 0 && g_test_stub_tick >= pdMS_TO_TICKS((uint32_t)s_spike_from * 1000u) &&
                                               g_test_stub_tick <= pdMS_TO_TICKS((uint32_t)s_spike_to * 1000u)) ? s_spike_c : 0.0f));
        out[n].cj_temperature_c = 25.0f;
        n++;
    }
    if (out_count) *out_count = n;
    return ESP_OK;
}

esp_err_t kiln_io_owner_command_set_relay_mask_authorized(uint8_t mask, uint8_t value)
{
    s_relay_state = (uint8_t)((s_relay_state & ~mask) | (value & mask));
    return ESP_OK;
}

#include "autotune_engine_host_stubs.h"

// ---- run driver ------------------------------------------------------------------------------------------
typedef struct {
    int      ticks;            /* ticks run */
    bool     plant_ok;         /* no delay-ring truncation, no sub-step cap */
} at_run_t;

static void at_setup(const char *preset, float max_temp_c, bool dist)
{
    TEST_CHECK(sim_kiln_preset_by_name(preset, &s_kcfg), "preset exists");
    for (int z = 0; z < s_kcfg.zone_count; z++) {
        if (dist) s_kcfg.zone[z].plant.sensor_dist_stages = 4; /* distributed sensor lag: no 60 s PWM ripple at the TC */
    }
    s_kcfg.sensor_noise_c = 0.1f;
    sim_kiln_reset(&s_kst, &s_kcfg);
    s_relay_state = 0;
    g_test_stub_tick = 0;
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    static int io_dummy;
    s_at.io = (kiln_io_t *)&io_dummy;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = max_temp_c;
    s_stub_min_temp_c = 0.0f;
    s_stub_thermo_count = (uint8_t)s_kcfg.zone_count;
    s_stub_set_pid_result = true;
}

// One engine tick exactly as task_entry() does it (pre-lock thermo read, then the locked body), then one plant
// second with the relay state the engine left. Returns false once the engine is no longer running.
static bool s_stuck_after_probe = false; /* E3b: a welded relay: the plant keeps full heat once the probe is done */
static int s_kill_tick = -1; /* element-death injection: from this tick on the plant gets no heat */

static bool at_tick(int i)
{
    g_test_stub_tick = pdMS_TO_TICKS((uint32_t)(i + 1) * 1000u);
    bool hint = any_other_zone_profile_active(s_at.zone_index);
    bool peek = state_is_running(s_at.state);
    if (!peek) return false;
    ThermoChannelSnapshot snap;
    thermo_channels_read(s_at.thermo_bus, &snap);
    bool not_running = autotune_engine_tick_under_lock(hint, peek, &snap);
    float duty[SIM_KILN_MAX_ZONES] = {0};
    for (int z = 0; z < s_kcfg.zone_count; z++) duty[z] = (s_relay_state & (1u << z)) ? 1.0f : 0.0f;
    if (s_kill_tick >= 0 && i >= s_kill_tick) duty[0] = 0.0f;
    if (s_stuck_after_probe && s_at.target_mode && !s_at.probe_phase && s_at.state == AUTOTUNE_ENGINE_SETTLING) duty[0] = 1.0f;
    sim_kiln_step(&s_kst, &s_kcfg, duty, 1.0f);
    return !not_running;
}

static int at_run_until_stopped(int max_ticks)
{
    int i = 0;
    while (i < max_ticks && at_tick(i)) i++;
    g_test_stub_tick = 0;
    return i;
}

static bool plant_trustworthy(void)
{
    for (int z = 0; z < s_kcfg.zone_count; z++) {
        if (s_kst.zone[z].delay_truncated) return false;
    }
    return !s_kst.substep_capped;
}

// ---- szct study: single-zone RELAY run, weld injected at the start of a low half-cycle, CT on / off ----------------
static int s_ct_mode;            /* 0 = no CT evidence, 1 = ideal CT (tau 5 s fall), 2 = slow CT tau 10 s (20 s decay), 3 = CT tau 5 s + noise 0.4 A */
static float s_ct_tau_s, s_ct_noise_a, s_ct_a;
static bool s_welded;
static unsigned s_rng = 12345u;
static bool s_fixa;                 /* option A: a CT-only guard-3 window keyed on the relay actually written off (thermal_guard_ct_tick) */
static thermal_guard_state_t s_fixa_gs;
static int s_cur_i, s_fixa_trip_i;
static unsigned s_ct_armed_ticks;   /* ticks the engine's guard input had commanded_duty <= 0 (guard 3 window armed) */
static float frnd(void) { s_rng = s_rng * 1664525u + 1013904223u; return ((float)(s_rng >> 8) / 8388608.0f) - 1.0f; }
static void szct_ct_hook(thermal_guard_input_t *gin, uint8_t zi, bool relay_on, float dt_s)
{
    (void)dt_s; (void)zi;
    if (gin->commanded_duty <= 0.0f) s_ct_armed_ticks++;
    const float target = (relay_on || s_welded) ? 10.0f : 0.0f;
    s_ct_a += (target - s_ct_a) * (target > s_ct_a ? 1.0f : (1.0f - expf(-1.0f / s_ct_tau_s)));
    gin->ct_evidence = true; gin->ct_stale = false; gin->ct_veto = false;
    gin->ct_current_a = s_ct_a + (s_ct_noise_a > 0.0f ? s_ct_noise_a * frnd() : 0.0f);
    if (gin->ct_current_a < 0.0f) gin->ct_current_a = 0.0f;
    gin->ct_weld_threshold_a = 1.5f;
    if (s_fixa) {   /* the executor-side shape of option A: same gin, but only the CT path, opened by the written-off relay */
        thermal_guard_input_t g2 = *gin;
        g2.relay_held_off = !relay_on; g2.on_off_zone = false; g2.commanded_duty = relay_on ? 1.0f : 0.0f; g2.dt_s = 1.0f;
        if (thermal_guard_ct_tick(&s_fixa_gs, &g2) && s_fixa_trip_i < 0) s_fixa_trip_i = s_cur_i;
    }
}

typedef struct {
    int low_n, low_min, low_max, low_sum;   /* low half-cycles seen (ticks while relay law's branch is low), shortest, longest, sum */
    int low_on_ticks;                       /* ticks the relay was written ON inside low half-cycles */
    int low_fully_off_max;                  /* longest run of ticks with the relay actually written off inside a low half-cycle */
    unsigned armed;                         /* ticks guard 3 window armed (commanded duty 0) */
    int stopped_tick, weld_tick;
    int detect_s;                           /* ticks from weld to engine stop (-1 = not stopped) */
    int fixa_trip_i; float fixa_rise_c;      /* option A: tick of the first CT-only trip (-1 none), rise at that tick */
    float rise_c;                           /* zone 0 reading rise from weld to stop / run end */
    char reason[160];
    int state;
} szct_out_t;

static void szct_run(const char *preset, bool tube, float setpoint, float d, int ct_mode, bool fixa, bool weld, int weld_after_cycles, int max_ticks, szct_out_t *o)
{
    memset(o, 0, sizeof(*o));
    o->low_min = 1 << 30; o->detect_s = -1;
    at_setup(preset, 1400.0f, true);
    if (tube) for (int z = 0; z < s_kcfg.zone_count; z++) s_kcfg.zone[z].plant.tube_model = SIM_TUBE_TWO_STAGE;
    sim_kiln_reset(&s_kst, &s_kcfg);
    s_fixa = fixa; memset(&s_fixa_gs, 0, sizeof s_fixa_gs); s_fixa_trip_i = -1; s_cur_i = 0;
    s_ct_mode = ct_mode; s_ct_a = 0.0f; s_welded = false; s_ct_armed_ticks = 0; s_rng = 12345u;
    s_ct_tau_s = ct_mode == 2 ? 10.0f : 5.0f; s_ct_noise_a = ct_mode == 3 ? 0.4f : 0.0f;
    s_stub_g3_hook = (ct_mode || fixa) ? szct_ct_hook : NULL;
    char err[200] = {0};
    if (!autotune_engine_run_relay(0, setpoint, d, 2.0f, AUTOTUNE_RULE_TYREUS_LUYBEN, err, sizeof(err))) { snprintf(o->reason, sizeof o->reason, "START REFUSED: %s", err); return; }
    bool prev_low = false; int low_run = 0, off_run = 0; float t_weld = 0.0f, peak = 0.0f;
    int i;
    for (i = 0; i < max_ticks; i++) {
        s_cur_i = i;
        bool run = at_tick(i);
        const bool low = !s_at.relay_on && s_at.state != AUTOTUNE_ENGINE_RELAY_APPROACH;
        const bool written_off = !(s_relay_state & 1u);
        if (low) { low_run++; if (!written_off) o->low_on_ticks++; if (written_off) off_run++; else { if (off_run > o->low_fully_off_max) o->low_fully_off_max = off_run; off_run = 0; } }
        if (prev_low && !low) { if (low_run > 0) { o->low_n++; o->low_sum += low_run; if (low_run < o->low_min) o->low_min = low_run; if (low_run > o->low_max) o->low_max = low_run; } if (off_run > o->low_fully_off_max) o->low_fully_off_max = off_run; low_run = 0; off_run = 0; }
        prev_low = low;
        if (weld && !s_welded && low && (int)s_at.relay_cycles_closed >= weld_after_cycles) {
            s_welded = true; o->weld_tick = i; sim_kiln_inject_fault(&s_kst, &s_kcfg, 0, SIM_ZONE_FAULT_RELAY_WELDED);
            t_weld = sim_kiln_reading_c(&s_kst, &s_kcfg, 0); peak = t_weld;
        }
        if (s_welded) { float t = sim_kiln_reading_c(&s_kst, &s_kcfg, 0); if (t > peak) peak = t; if (s_fixa_trip_i == i) o->fixa_rise_c = peak - t_weld; }
        if (!run) { o->stopped_tick = i; break; }
        if (!weld && (int)s_at.relay_cycles_closed >= 4 && o->low_n >= 3) { o->stopped_tick = -1; break; }
    }
    o->fixa_trip_i = s_fixa_trip_i;
    o->state = (int)s_at.state; o->armed = s_ct_armed_ticks;
    snprintf(o->reason, sizeof o->reason, "%.150s", s_at.abort_reason);
    if (s_welded) { o->detect_s = (i < max_ticks) ? (i - o->weld_tick) : -1; o->rise_c = peak - t_weld; }
    g_test_stub_tick = 0;
}

static void szct_print(const char *tag, const szct_out_t *o)
{
    if (o->fixa_trip_i >= 0 || strstr(tag, "A:")) { printf("%-34s lowon=%d lows=%d fixA_trip=%d detect=%ds rise=%.1fC (engine own: state=%d [%.50s])\n", tag, o->low_on_ticks, o->low_n, o->fixa_trip_i, o->fixa_trip_i >= 0 && o->weld_tick > 0 ? o->fixa_trip_i - o->weld_tick : -1, (double)o->fixa_rise_c, o->state, o->reason); return; }
    printf("%-34s lowon=%d lows=%d min=%d max=%d avg=%d offrun_max=%d armed=%u | weld@%d detect=%ds rise=%.1fC state=%d [%.80s]\n", tag, o->low_on_ticks, o->low_n,
           o->low_n ? o->low_min : 0, o->low_max, o->low_n ? o->low_sum / o->low_n : 0, o->low_fully_off_max, o->armed, o->weld_tick, o->detect_s, (double)o->rise_c, o->state, o->reason);
}

int main(void)
{
    static const struct { const char *name; const char *preset; bool tube; float sp; } K[] = {
        {"small", "small_tau15_b20", false, 500.0f}, {"small+tube", "small_tau15_b20", true, 500.0f},
        {"medium", "size_45min_2z", false, 500.0f}, {"medium+tube", "size_45min_2z", true, 500.0f},
        {"large", "size_3h_3z", false, 500.0f}, {"large+tube", "size_3h_3z", true, 500.0f},
    };
    if (!getenv("SZCT_RUN")) { printf("sim_autotune_szct: study harness, set SZCT_RUN=1 to run (skipped)\n"); return 0; }
    const char *only = getenv("SZCT_ONLY");
    const float sp_env = getenv("SZCT_SP") ? (float)atof(getenv("SZCT_SP")) : 0.0f;
    const int maxt = getenv("SZCT_MAXT") ? atoi(getenv("SZCT_MAXT")) : 60000;
    for (size_t k = 0; k < sizeof(K) / sizeof(K[0]); k++) {
        if (only && !strstr(K[k].name, only)) continue;
        for (int dd = 0; dd < 2; dd++) {
            const float d = dd ? 0.5f : 0.35f;
            const float sp = sp_env > 0.0f ? sp_env : K[k].sp;
            char tag[96]; szct_out_t o;
            snprintf(tag, sizeof tag, "%s d=%.2f healthy noCT", K[k].name, (double)d);   szct_run(K[k].preset, K[k].tube, sp, d, 0, false, false, 1, maxt, &o); szct_print(tag, &o);
            snprintf(tag, sizeof tag, "%s d=%.2f weld noCT", K[k].name, (double)d);      szct_run(K[k].preset, K[k].tube, sp, d, 0, false, true, 1, maxt, &o); szct_print(tag, &o);
            snprintf(tag, sizeof tag, "%s d=%.2f weld CT", K[k].name, (double)d);        szct_run(K[k].preset, K[k].tube, sp, d, 1, false, true, 1, maxt, &o); szct_print(tag, &o);
            snprintf(tag, sizeof tag, "%s d=%.2f healthy CT10s", K[k].name, (double)d);  szct_run(K[k].preset, K[k].tube, sp, d, 1, false, false, 1, maxt, &o); szct_print(tag, &o);
            snprintf(tag, sizeof tag, "%s d=%.2f healthy CT20s", K[k].name, (double)d);  szct_run(K[k].preset, K[k].tube, sp, d, 2, false, false, 1, maxt, &o); szct_print(tag, &o);
            snprintf(tag, sizeof tag, "%s d=%.2f healthy CTnoise", K[k].name, (double)d);szct_run(K[k].preset, K[k].tube, sp, d, 3, false, false, 1, maxt, &o); szct_print(tag, &o);
            snprintf(tag, sizeof tag, "A:%s d=%.2f weld CT10s", K[k].name, (double)d);   szct_run(K[k].preset, K[k].tube, sp, d, 1, true, true, 1, maxt, &o); szct_print(tag, &o);
            snprintf(tag, sizeof tag, "A:%s d=%.2f weld CT20s", K[k].name, (double)d);   szct_run(K[k].preset, K[k].tube, sp, d, 2, true, true, 1, maxt, &o); szct_print(tag, &o);
            snprintf(tag, sizeof tag, "A:%s d=%.2f weld noCT", K[k].name, (double)d);    szct_run(K[k].preset, K[k].tube, sp, d, 0, true, true, 1, maxt, &o); szct_print(tag, &o);
            snprintf(tag, sizeof tag, "A:%s d=%.2f healthy CT10s", K[k].name, (double)d);szct_run(K[k].preset, K[k].tube, sp, d, 1, true, false, 1, maxt, &o); szct_print(tag, &o);
            snprintf(tag, sizeof tag, "A:%s d=%.2f healthy CT20s", K[k].name, (double)d);szct_run(K[k].preset, K[k].tube, sp, d, 2, true, false, 1, maxt, &o); szct_print(tag, &o);
            snprintf(tag, sizeof tag, "A:%s d=%.2f healthy noise", K[k].name, (double)d);szct_run(K[k].preset, K[k].tube, sp, d, 3, true, false, 1, maxt, &o); szct_print(tag, &o);
        }
    }
    return 0;
}
