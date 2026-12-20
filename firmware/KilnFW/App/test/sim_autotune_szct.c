// sim_autotune_szct (single-zone relay: guard 3 CT evidence in the fully-off low half-cycles) derived from sim_autotune_engine -- E2 of docs/AUTOTUNE_ALL_ZONES.md (sec 7.5): the engine-in-the-loop harness.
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

// ---- szct: single-zone RELAY run, weld injected at the start of a low half-cycle, CT model on / off ----------------
// The CT model: 10 A while the relay (as the previous write settled it) is on or the zone is welded, falling with s_ct_tau_s (decay to the 1.5 A
// threshold = tau * ln(10/1.5) = 1.9 tau, so tau 5 = about 10 s, tau 10 = 20 s, tau 15 = 30 s), plus uniform noise of +-s_ct_noise_a. ct_mode 0 = NO per-zone CT
// (no hook: ct_evidence stays false, the executor's zero input).
static float s_relay_h = 2.0f;  /* relay hysteresis half-width (the tubed large kiln needs 1.0: at 2.0 guard 1/2 stops a HEALTHY run on the 4 C swing floor, with or without CT) */
static float s_pscale = 1.0f;   /* element power scale of every zone (the real-kiln row) */
static int s_ct_mode;
static float s_ct_tau_s, s_ct_noise_a, s_ct_a;
static bool s_welded;
static unsigned s_rng = 12345u;
static unsigned s_ct_armed_ticks;   /* ticks the engine's guard input had commanded_duty <= 0 (the heat-off window armed) */
static unsigned s_ct_off_ticks;     /* ticks the engine's guard input had relay_written_off */
static float frnd(void) { s_rng = s_rng * 1664525u + 1013904223u; return ((float)(s_rng >> 8) / 8388608.0f) - 1.0f; }
static void szct_ct_hook(thermal_guard_input_t *gin, uint8_t zi, bool relay_on, float dt_s)
{
    (void)dt_s; (void)zi;
    if (gin->commanded_duty <= 0.0f) s_ct_armed_ticks++;
    if (gin->relay_written_off) s_ct_off_ticks++;
    const float target = (relay_on || s_welded) ? 10.0f : 0.0f;
    s_ct_a += (target - s_ct_a) * (target > s_ct_a ? 1.0f : (1.0f - expf(-1.0f / s_ct_tau_s)));
    gin->ct_evidence = true; gin->ct_stale = false; gin->ct_veto = false;
    gin->ct_current_a = s_ct_a + (s_ct_noise_a > 0.0f ? s_ct_noise_a * frnd() : 0.0f);
    if (gin->ct_current_a < 0.0f) gin->ct_current_a = 0.0f;
    gin->ct_weld_threshold_a = 1.5f;
}

typedef struct {
    int low_n, low_min, low_max, low_sum;   /* low half-cycles seen (ticks while the relay law's branch is low), shortest, longest, sum */
    unsigned armed, off_ticks;
    int weld_tick, detect_s;                /* ticks from weld to engine stop (-1 = not stopped) */
    float rise_c;
    char reason[96];
    int state;
    autotune_gains_t gains;
} szct_out_t;

static void szct_run(const char *preset, bool tube, float setpoint, int ct_mode, float tau, float noise, bool weld, int max_ticks, szct_out_t *o)
{
    memset(o, 0, sizeof(*o));
    o->low_min = 1 << 30; o->detect_s = -1;
    at_setup(preset, 1400.0f, true);
    if (tube) for (int z = 0; z < s_kcfg.zone_count; z++) s_kcfg.zone[z].plant.tube_model = SIM_TUBE_TWO_STAGE;
    if (s_pscale != 1.0f) for (int z = 0; z < s_kcfg.zone_count; z++) s_kcfg.zone[z].plant.heater_power_w *= s_pscale;
    sim_kiln_reset(&s_kst, &s_kcfg);
    s_ct_mode = ct_mode; s_ct_a = 0.0f; s_welded = false; s_ct_armed_ticks = 0; s_ct_off_ticks = 0; s_rng = 12345u;
    s_ct_tau_s = tau; s_ct_noise_a = noise;
    s_stub_g3_hook = ct_mode ? szct_ct_hook : NULL;
    char err[200] = {0};
    if (!autotune_engine_run_relay(0, setpoint, 0.35f, s_relay_h, AUTOTUNE_RULE_TYREUS_LUYBEN, err, sizeof(err))) { snprintf(o->reason, sizeof o->reason, "START REFUSED: %s", err); return; }
    bool prev_low = false; int low_run = 0; float t_weld = 0.0f, peak = 0.0f; int i;
    for (i = 0; i < max_ticks; i++) {
        bool run = at_tick(i);
        const bool low = !s_at.relay_on && s_at.state != AUTOTUNE_ENGINE_RELAY_APPROACH;
        if (low) low_run++;
        if (prev_low && !low && low_run > 0) { o->low_n++; o->low_sum += low_run; if (low_run < o->low_min) o->low_min = low_run; if (low_run > o->low_max) o->low_max = low_run; low_run = 0; }
        prev_low = low;
        if (weld && !s_welded && low && (int)s_at.relay_cycles_closed >= 1) {
            s_welded = true; o->weld_tick = i; sim_kiln_inject_fault(&s_kst, &s_kcfg, 0, SIM_ZONE_FAULT_RELAY_WELDED);
            t_weld = sim_kiln_reading_c(&s_kst, &s_kcfg, 0); peak = t_weld;
        }
        if (s_welded) { float t = sim_kiln_reading_c(&s_kst, &s_kcfg, 0); if (t > peak) peak = t; }
        if (!run) break;
    }
    o->state = (int)s_at.state; o->armed = s_ct_armed_ticks; o->off_ticks = s_ct_off_ticks;
    snprintf(o->reason, sizeof o->reason, "%s", s_at.abort_reason);
    o->gains = s_at.proposed_gains;
    if (s_welded) { o->detect_s = (i < max_ticks) ? (i - o->weld_tick) : -1; o->rise_c = peak - t_weld; }
    g_test_stub_tick = 0;
}

static void szct_print(const char *tag, const szct_out_t *o)
{
    printf("%-30s lows=%d min=%d max=%d armed=%u offticks=%u | weld@%d detect=%ds rise=%.1fC state=%d [%.60s]\n", tag, o->low_n, o->low_n ? o->low_min : 0, o->low_max,
           o->armed, o->off_ticks, o->weld_tick, o->detect_s, (double)o->rise_c, o->state, o->reason);
}


/* cold full-power behaviour of zone 0 (all zones on): first response (0.5 C above the start) and the rate between 600 s and 1200 s */
static void szct_measure(const char *preset, bool tube, float pscale, float *resp_s, float *rate_c_min)
{
    at_setup(preset, 1400.0f, true);
    if (tube) for (int z = 0; z < s_kcfg.zone_count; z++) s_kcfg.zone[z].plant.tube_model = SIM_TUBE_TWO_STAGE;
    for (int z = 0; z < s_kcfg.zone_count; z++) s_kcfg.zone[z].plant.heater_power_w *= pscale;
    s_kcfg.sensor_noise_c = 0.0f;
    sim_kiln_reset(&s_kst, &s_kcfg);
    float t0 = sim_kiln_reading_c(&s_kst, &s_kcfg, 0), t600 = 0.0f; *resp_s = -1.0f;
    float duty[SIM_KILN_MAX_ZONES]; for (int z = 0; z < SIM_KILN_MAX_ZONES; z++) duty[z] = 1.0f;
    for (int i = 1; i <= 1200; i++) {
        sim_kiln_step(&s_kst, &s_kcfg, duty, 1.0f);
        const float r = sim_kiln_reading_c(&s_kst, &s_kcfg, 0);
        if (*resp_s < 0.0f && r - t0 >= 0.5f) *resp_s = (float)i;
        if (i == 600) t600 = r;
        if (i == 1200) *rate_c_min = (r - t600) / 10.0f;
    }
}

int main(void)
{
    static const struct { const char *name; const char *preset; bool tube; int dev_detect_s; float pscale; float h; } K[] = {
        /* dev_detect_s: ticks from the weld to the guard 4 stop on origin/dev (measured before this change, identical with and without CT) */
        {"small", "small_tau15_b20", false, 620, 1.0f, 2.0f}, {"small+tube", "small_tau15_b20", true, 617, 1.0f, 2.0f},
        {"medium", "size_45min_2z", false, 758, 1.0f, 2.0f}, {"medium+tube", "size_45min_2z", true, 768, 1.0f, 2.0f},
        {"large", "size_3h_3z", false, 1022, 1.0f, 2.0f},
        /* the owner kiln (read 2026-12-20): cold rate 6 to 7 C/min at full power (A: x0.85 = about 6.5 C/min, first response about 205 s) tubed. A 227 s first response (x0.5, 3.5 C/min) was tried too: the single-zone relay cannot hold a 4 C swing on it (guard 1/2 stops a healthy run at 1.5 C swing, no CT involved), so it has no row. dev_detect_s 0 = not pinned */
        {"real-kiln A (6.5 C/min, tube)", "size_3h_3z", true, 0, 0.85f, 1.0f},
    };
    if (getenv("SZCT_MEASURE")) { static const float ps[] = {1.0f, 0.85f, 0.5f, 0.33f, 0.25f}; for (size_t q = 0; q < 5; q++) { float r, c; szct_measure("size_3h_3z", true, ps[q], &r, &c); printf("measure size_3h_3z tube pscale %.2f: first response %.0f s, rate %.2f C/min\n", (double)ps[q], (double)r, (double)c); } return 0; }
    float sp;
    const int maxt = 60000;
    for (size_t k = 0; k < sizeof(K) / sizeof(K[0]); k++) {
        char tag[96]; szct_out_t base, o;
        TEST_SECTION(K[k].name);
        s_pscale = K[k].pscale; s_relay_h = K[k].h; sp = K[k].pscale == 0.85f ? 500.0f : 800.0f;
        szct_run(K[k].preset, K[k].tube, sp, 0, 5.0f, 0.0f, false, maxt, &base); szct_print("healthy, no CT", &base);
        TEST_CHECK(base.state == (int)AUTOTUNE_ENGINE_DONE, "healthy run with no CT completes (no trip: the temperature paths stayed unarmed)");
        TEST_CHECK(base.armed == 0u, "no heat-off window opens in the single-zone relay (low branch stays commanded)");
        TEST_CHECK(base.low_min >= 120, "every low half-cycle is long enough for the 90 s CT evidence");

        szct_run(K[k].preset, K[k].tube, sp, 0, 5.0f, 0.0f, true, maxt, &o); szct_print("weld, no CT", &o);
        TEST_CHECK(strstr(o.reason, "drifted") != NULL, "no CT: the weld is caught by guard 4 as before");
        TEST_CHECK(K[k].dev_detect_s == 0 || o.detect_s == K[k].dev_detect_s, "no CT: detection time identical to origin/dev");

        szct_run(K[k].preset, K[k].tube, sp, 1, 5.0f, 0.0f, true, maxt, &o); szct_print("weld, CT 10 s decay", &o);
        TEST_CHECK(strstr(o.reason, "relay is off but element current is flowing") != NULL, "CT present: the CT path is the deciding rule");
        TEST_CHECK(o.detect_s > 0 && o.detect_s <= 95, "CT present: weld caught within 95 s");
        snprintf(tag, sizeof tag, "%s: rise %.1f C in the %d s", K[k].name, (double)o.rise_c, o.detect_s); printf("  %s\n", tag);

        struct { const char *n; float tau, noise; } H[] = { {"healthy, CT 10 s decay", 5.0f, 0.0f}, {"healthy, CT 20 s decay", 10.0f, 0.0f},
                                                            {"healthy, CT 10 s + 0.4 A noise", 5.0f, 0.4f}, {"healthy, CT 10 s + 1.0 A noise", 5.0f, 1.0f},
                                                            {"healthy, CT 20 s + 1.0 A noise", 10.0f, 1.0f} };
        for (size_t h = 0; h < sizeof(H) / sizeof(H[0]); h++) {
            szct_run(K[k].preset, K[k].tube, sp, 1, H[h].tau, H[h].noise, false, maxt, &o); szct_print(H[h].n, &o);
            TEST_CHECK(o.state == (int)AUTOTUNE_ENGINE_DONE, "healthy relay with CT: no trip");
            TEST_CHECK(memcmp(&o.gains, &base.gains, sizeof(o.gains)) == 0, "healthy relay with CT: the stored tuning result equals the undisturbed run");
        }
        szct_run(K[k].preset, K[k].tube, sp, 1, 15.0f, 0.0f, false, maxt, &o); szct_print("REPORT healthy, CT 30 s decay", &o);
        szct_run(K[k].preset, K[k].tube, sp, 1, 20.0f, 0.0f, false, maxt, &o); szct_print("REPORT healthy, CT 38 s decay", &o);
    }
    s_pscale = 1.0f;
    printf("\n%d checks, %d failures\n", g_test_count, g_test_failures);
    return g_test_failures ? 1 : 0;
}
