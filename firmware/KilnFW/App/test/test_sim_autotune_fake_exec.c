// test_sim_autotune_fake_exec.c -- E3j self-test of the fake executor (sim_autotune_fake_exec.c). Own executable
// (sim_firing_eval.c defines s_exec; same link set as sim_firing_eval plus the fake).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "test_common.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sim_autotune_fake_exec.h"
#include "sim_kiln_presets.h"
#include "../drivers/control/profile_executor_state.h"

/* exec_guard_climb_floor_s() (profile_executor_ramp_assist.c) reads the declared thermocouple tube; this executable has no tube (bare thermocouple, tau 0), so no tube floor. */
bool zones_config_get_tc_sheath_tau(uint8_t zone_index, float *out_tau_s)
{
    (void)zone_index;
    if (out_tau_s) *out_tau_s = 0.0f;
    return false;
}


int g_test_failures = 0;
int g_test_count = 0;

#define T_CP_C 250.0f
#define MAX_TEMP_C 1300.0f
#define MAX_RAMP 600.0f

static sfe_result_t s_res;
static profile_exec_at_snapshot_t s_snap; /* static: the struct is ~100 B and the API forbids stack locals */

static bool make_cfg(const char *preset, sfe_cfg_t *cfg)
{
    sfe_cfg_default(cfg);
    if (!sim_kiln_preset_by_name(preset, &cfg->plant)) return false;
    cfg->plant.sensor_noise_c = 0.0f;
    cfg->ramp_assist = true;
    cfg->dwell_lock = true;
    sfe_bootstrap_apply(cfg, MAX_TEMP_C, SFE_BOOT_DEFAULT);
    /* built-in schedule: 150 C/h to T_cp, then a short hold */
    cfg->n_seg = 1;
    cfg->seg[0] = (sfe_seg_t){150.0f, T_CP_C, 1800.0f};
    return true;
}

static int s_relay_tick[SFE_MAX_ZONES]; /* the relay state per zone on the tick just run, from the chained trace hook */
static void relay_hook(void *ctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES],
                       const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    (void)ctx; (void)t_s; (void)sp; (void)rd; (void)duty;
    for (int z = 0; z < SFE_MAX_ZONES; z++) s_relay_tick[z] = relay[z] ? 1 : 0;
}

static float min_reading(void)
{
    float m = 1e9f;
    for (int z = 0; z < SFE_MAX_ZONES; z++) if (s_snap.zone[z].active && s_snap.zone[z].reading_c < m) m = s_snap.zone[z].reading_c;
    return m;
}

static void case_reaches_tcp(const char *preset)
{
    TEST_SECTION("built-in schedule reaches T_cp");
    printf("  preset %s\n", preset);
    sfe_cfg_t cfg;
    TEST_CHECK(make_cfg(preset, &cfg), "preset");
    TEST_CHECK(fx_open(&cfg, &s_res, MAX_TEMP_C, MAX_RAMP), "run opened");
    bool reached = false;
    long n = 0;
    while (fx_tick()) {
        n++;
        TEST_CHECK(profile_executor_at_snapshot(&s_snap), "snapshot while running");
        if (min_reading() >= T_CP_C - 2.0f) { reached = true; break; }
    }
    printf("  reached=%d after %ld ticks\n", (int)reached, n);
    TEST_CHECK(reached, "every zone reads T_cp - 2 C or more");
    TEST_CHECK(s_snap.state == PROFILE_EXEC_RUNNING && s_snap.valid, "still RUNNING at T_cp");
    TEST_CHECK(fx_lock_violations() == 0, "no at_* call under a lock");
    fx_close();
}

/* hold_now takes effect at once, even under the ramp lock; end_hold ends the hold on the next step. */
static void case_hold_and_end(void)
{
    TEST_SECTION("hold_now at once (also under the ramp lock), end_hold, refusals");
    sfe_cfg_t cfg;
    TEST_CHECK(make_cfg("small_tau30_b50", &cfg), "preset");
    cfg.ramp_lock_band_c = 5.0f; /* tight band so the lock actually holds on the ramp */
    TEST_CHECK(fx_open(&cfg, &s_res, MAX_TEMP_C, MAX_RAMP), "run opened");
    bool locked_seen = false;
    for (int i = 0; i < 4000 && fx_tick(); i++) {
        profile_executor_at_snapshot(&s_snap);
        if (s_snap.ramp_lock_held) { locked_seen = true; break; }
    }
    printf("  ramp lock seen=%d\n", (int)locked_seen);
    TEST_CHECK(locked_seen, "the ramp lock is holding the setpoint");
    TEST_CHECK(!profile_executor_at_end_hold(), "end_hold refused while not dwelling");
    TEST_CHECK(!profile_executor_at_hold_now(MAX_TEMP_C + 1.0f), "hold_now above max_temp refused");
    TEST_CHECK(!profile_executor_at_hold_now(NAN), "hold_now NaN refused");
    TEST_CHECK(!profile_executor_at_set_rate(MAX_RAMP + 1.0f), "set_rate above max_ramp refused");
    TEST_CHECK(!profile_executor_at_set_rate(0.0f), "set_rate 0 refused");
    TEST_CHECK(profile_executor_at_set_rate(100.0f), "set_rate within max_ramp");
    TEST_CHECK(profile_executor_at_hold_now(120.0f), "hold_now accepted under the lock");
    TEST_CHECK(fx_tick(), "next tick");
    TEST_CHECK(profile_executor_at_snapshot(&s_snap), "snapshot");
    TEST_CHECK(s_snap.dwelling && !s_snap.zone[0].faulted, "dwelling");
    TEST_CHECK(s_snap.zone[0].setpoint_c == 120.0f, "setpoint is the hold temperature on the very next tick");
    for (int i = 0; i < 3000; i++) TEST_CHECK(fx_tick(), "an open-ended hold keeps running");
    TEST_CHECK(profile_executor_at_end_hold(), "end_hold accepted");
    TEST_CHECK(!fx_tick(), "the next step ends the run (no later phase)");
    TEST_CHECK(profile_executor_at_snapshot(&s_snap) && s_snap.state == PROFILE_EXEC_DONE, "state DONE");
    TEST_CHECK(!profile_executor_at_hold_now(100.0f) && !profile_executor_at_set_rate(100.0f) && !profile_executor_at_end_hold(),
               "every call refused once the run is DONE");
    TEST_CHECK(profile_executor_at_stop_for_handover(), "stop_for_handover accepts DONE");
    TEST_CHECK(fx_relays_off(), "relays off");
    TEST_CHECK(profile_executor_at_stop_for_handover(), "stop_for_handover on IDLE is a no-op true");
    TEST_CHECK(profile_executor_at_snapshot(&s_snap) && s_snap.state == PROFILE_EXEC_IDLE, "IDLE in the hand-over gap, lock kept");
    TEST_CHECK(profile_executor_at_board_lock(), "board lock stays set after the stop");
    profile_executor_at_board_lock_set(false);
    TEST_CHECK(!profile_executor_at_snapshot(&s_snap) && !s_snap.valid, "no run active: snapshot refused, zeroed");
    TEST_CHECK(!profile_executor_at_hold_now(100.0f) && !profile_executor_at_stop_for_handover(), "no run active: refused");
    TEST_CHECK(fx_lock_violations() == 0, "no at_* call under a lock");
    fx_close();
}

static void case_stop_refusals(void)
{
    TEST_SECTION("stop_for_handover refuses FAULTED and PAUSED and never clears a fault");
    sfe_cfg_t cfg;
    TEST_CHECK(make_cfg("small_tau30_b50", &cfg), "preset");
    TEST_CHECK(fx_open(&cfg, &s_res, MAX_TEMP_C, MAX_RAMP), "run opened");
    for (int i = 0; i < 100; i++) fx_tick();
    TEST_CHECK(profile_executor_at_stop_for_handover(), "RUNNING accepted");
    fx_close();
    TEST_CHECK(fx_open(&cfg, &s_res, MAX_TEMP_C, MAX_RAMP), "run reopened");
    for (int i = 0; i < 100; i++) fx_tick();
    fx_inject_fault(1);
    TEST_CHECK(!profile_executor_at_stop_for_handover(), "FAULTED refused");
    TEST_CHECK(profile_executor_at_snapshot(&s_snap) && s_snap.state == PROFILE_EXEC_FAULTED && s_snap.zone[1].faulted,
               "the fault survives the refused stop");
    TEST_CHECK(profile_executor_at_board_lock(), "lock kept");
    fx_close();
    TEST_CHECK(fx_open(&cfg, &s_res, MAX_TEMP_C, MAX_RAMP), "run reopened");
    for (int i = 0; i < 100; i++) fx_tick();
    fx_inject_pause();
    TEST_CHECK(!profile_executor_at_stop_for_handover(), "PAUSED refused");
    fx_close();
}

/* The real executor accepts end_hold in any schedule dwell, e.g. the built-in hold after the ramp to T_cp. */
static void case_end_hold_builtin(void)
{
    TEST_SECTION("end_hold accepted during the built-in hold, snapshot reports dwelling");
    sfe_cfg_t cfg;
    TEST_CHECK(make_cfg("small_tau30_b50", &cfg), "preset");
    TEST_CHECK(fx_open(&cfg, &s_res, MAX_TEMP_C, MAX_RAMP), "run opened");
    bool dwell = false;
    for (long i = 0; i < 200000 && fx_tick(); i++) {
        profile_executor_at_snapshot(&s_snap);
        if (s_snap.dwelling) { dwell = true; break; }
    }
    TEST_CHECK(dwell, "the built-in hold is reported as dwelling");
    TEST_CHECK(profile_executor_at_end_hold(), "end_hold accepted during the built-in hold");
    (void)fx_tick();
    TEST_CHECK(profile_executor_at_snapshot(&s_snap) && !s_snap.dwelling, "the hold ended");
    fx_close();
}

/* Delivered on_ticks come from the relay after min-on / min-off, not from the duty: over a run the per-tick delivered
 * count differs from the per-tick commanded duty (window means are close, individual ticks and short windows are not). */
static void case_delivered_vs_commanded(void)
{
    TEST_SECTION("snapshot on_ticks are the delivered relay ticks, not the commanded duty");
    sfe_cfg_t cfg;
    TEST_CHECK(make_cfg("small_tau30_b50", &cfg), "preset");
    cfg.trace = relay_hook;
    TEST_CHECK(fx_open(&cfg, &s_res, MAX_TEMP_C, MAX_RAMP), "run opened");
    int windows = 0, differing = 0;
    float duty_sum = 0.0f;
    int on_sum = 0, wt = 0;
    for (int i = 0; i < 6000 && fx_tick(); i++) {
        profile_executor_at_snapshot(&s_snap); /* every tick: duty is the last tick's, on_ticks 0 or 1 */
        TEST_CHECK(s_snap.ticks == 1, "one running tick per snapshot");
        for (int z = 0; z < cfg.plant.zone_count; z++) {
            TEST_CHECK(s_snap.zone[z].on_ticks <= 1, "on_ticks never exceeds the ticks elapsed");
            TEST_CHECK(s_snap.zone[z].on_ticks == s_relay_tick[z], "on_ticks is exactly the relay state the plant got");
            duty_sum += s_snap.zone[z].duty;
            on_sum += s_snap.zone[z].on_ticks;
        }
        if (++wt == 10) { /* 10 s windows are shorter than the 60 s heater window: min-on makes delivery lumpy */
            windows++;
            if (fabsf(duty_sum - (float)on_sum) >= 1.0f) differing++;
            duty_sum = 0.0f; on_sum = 0; wt = 0;
        }
    }
    printf("  10 s windows %d, delivered != commanded by >= 1 tick in %d\n", windows, differing);
    TEST_CHECK(windows > 100 && differing > 0, "delivered on-ticks differ from the commanded duty where min-on bites");
    /* a window where the commanded duty is below the min-on share: delivered is whole min-on blocks or nothing */
    fx_close();
}

/* The lock-depth detector itself: a call made under a held lock is counted. */
static void case_lock_assert(void)
{
    TEST_SECTION("lock-depth assert fires when an at_* call is made under a lock");
    fx_reset_lock_violations();
    sfe_cfg_t cfg;
    TEST_CHECK(make_cfg("small_tau30_b50", &cfg), "preset");
    TEST_CHECK(fx_open(&cfg, &s_res, MAX_TEMP_C, MAX_RAMP), "run opened");
    fx_tick();
    SemaphoreHandle_t m = xSemaphoreCreateMutex();
    (void)xSemaphoreTake(m, portMAX_DELAY);
    profile_executor_at_snapshot(&s_snap);
    xSemaphoreGive(m);
    TEST_CHECK(fx_lock_violations() == 1, "one violation counted for the call under the lock");
    profile_executor_at_snapshot(&s_snap);
    TEST_CHECK(fx_lock_violations() == 1, "a call outside the lock adds none");
    fx_reset_lock_violations();
    TEST_CHECK(fx_lock_violations() == 0, "explicit reset clears the count");
    fx_close();
}

int main(void)
{
    printf("== sim_autotune_fake_exec (E3j) ==\n");
    case_reaches_tcp("big_uncoupled");
    case_reaches_tcp("small_tau30_b50");
    case_hold_and_end();
    case_stop_refusals();
    case_delivered_vs_commanded();
    case_end_hold_builtin();
    case_lock_assert();
    printf("sim_autotune_fake_exec: %d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures ? 1 : 0;
}
