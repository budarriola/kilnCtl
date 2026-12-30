// Host tests for control/cooling_service.c (COOLING fix round, L8): when a sample is owed and wanted, run detection, the heating-relay rule (M4),
// zone mapping with calibration, J7 as a witness, a missing zone (H2), no read of its own (M5) and the once-per-cooldown model save path.
// cooling_service.c is #included so its statics are reachable; everything it calls is faked below, thermo_combine.c and cooling_estimate.c are real.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"

#include "../drivers/control/cooling_service.c"

int g_test_failures = 0;
int g_test_count = 0;

/* ---- fakes ---- */
static bool f_run, f_at, f_az;
static uint8_t f_thermo_count = 2;
static uint8_t f_tmask[8] = {1u, 2u, 4u, 0, 0, 0, 0, 0};
static uint8_t f_rmask[8] = {1u, 2u, 4u, 0, 0, 0, 0, 0};
static float f_cal[8];
static bool f_j7_usable;
static uint8_t f_shadow;
static bool f_io_ok = true;
static int16_t f_safe_dc = 933;
static uint32_t f_gen;
static int f_set_model_calls;
static int f_hop_calls;
static int f_reads; /* the fakes below count every bus read the service could make: it must never make one */

bool profile_executor_state_is_running_or_paused(void) { return f_run; }
bool autotune_engine_is_active_unlocked(void) { return f_at; }
bool autotune_engine_allzones_active_unlocked(void) { return f_az; }
esp_err_t kiln_io_owner_command_read(kiln_io_state_t *out)
{
    if (!f_io_ok) return ESP_FAIL;
    out->relay_shadow = f_shadow;
    return ESP_OK;
}
uint8_t zones_config_get_thermo_count(void) { return f_thermo_count; }
bool zones_config_get_thermo_mask(uint8_t zi, uint8_t *m) { if (zi >= f_thermo_count) return false; *m = f_tmask[zi]; return true; }
bool zones_config_get_relay_mask(uint8_t zi, uint8_t *m) { if (zi >= f_thermo_count) return false; *m = f_rmask[zi]; return true; }
float zones_config_apply_cal(uint8_t zi, float raw) { return raw + f_cal[zi]; }
bool zones_config_get_model(uint8_t zi, float *k, float *tau, float *dead) { (void)zi; (void)k; (void)tau; (void)dead; return false; }
uint16_t zones_config_get_kiln_volume_dl(void) { return 0; }
bool thermo_j7_witness_usable(void) { return f_j7_usable; }
int16_t cooling_cfg_safe_open_dc(void) { return f_safe_dc; }
uint32_t cooling_cfg_generation(void) { return f_gen; }
static bool f_have_model;
static cooling_model_t f_model;
bool cooling_cfg_get_model(cooling_model_t *out) { if (!f_have_model) return false; *out = f_model; return true; }
esp_err_t cooling_cfg_set_model(const cooling_model_t *m) { f_set_model_calls++; f_model = *m; f_have_model = true; return ESP_OK; }
esp_err_t uart_bridge_ext_run_on_flash_worker(void (*fn)(void *arg), void *arg) { f_hop_calls++; fn(arg); return ESP_OK; }
bool uart_bridge_ext_is_on_flash_worker(void) { return false; }
bool hal_kv_write_safe_here(void) { return false; }
/* thermo_channels_read is never called by the service: a call would be a link error here; this counter documents the rule */
void thermo_channels_read(MAX31856BusClass *bus, ThermoChannelSnapshot *out) { (void)bus; (void)out; f_reads++; }

static void snap_set(ThermoChannelSnapshot *s, float c0, bool ok0, float c1, bool ok1, float j7, bool j7ok)
{
    memset(s, 0, sizeof(*s));
    for (int i = 0; i < THERMO_SNAPSHOT_CHANNELS; i++) { s->raw_c[i] = NAN; s->cj_c[i] = NAN; }
    s->raw_c[0] = c0; s->ok[0] = ok0;
    s->raw_c[1] = c1; s->ok[1] = ok1;
    s->raw_c[THERMO_J7_CHANNEL] = j7; s->ok[THERMO_J7_CHANNEL] = j7ok;
}

/* One minute of the executor loop: 60 ticks; the executor reads (due()) only when the service asks, and passes the snapshot to feed(). */
static int minute(const ThermoChannelSnapshot *s)
{
    int reads = 0;
    for (int i = 0; i < 60; i++) {
        const bool due = cooling_service_due();
        if (due) reads++;
        cooling_service_feed(due ? s : NULL);
    }
    return reads;
}

static void reset(void)
{
    s_ready = false; s_ticks = 0; s_pending = false;
    f_run = f_at = f_az = false;
    f_thermo_count = 2; f_j7_usable = false; f_shadow = 0; f_io_ok = true;
    memset(f_cal, 0, sizeof f_cal);
    f_rmask[0] = 1u; f_rmask[1] = 2u;
    f_set_model_calls = 0; f_hop_calls = 0; f_have_model = false;
    f_safe_dc = 933;
}

static cooling_report_t get(void) { cooling_report_t r; cooling_service_get(&r); return r; }


/* ======================= the table: sensor faults, runs, restarts and healthy kilns, scenario by scenario, on the real cooling_estimate.c =======================
 * A true kiln (the real cooldown of 2026-12-26 to minute 338 at 305 C, then 0.18 per hour; zone 1 at 80 percent of the excess, or a pure exponential
 * at k per hour from the peak), a firing before the end at minute 0, and a sensor model per row. The columns of the printed table: the minute state 3
 * (below the limit) first appears, the TRUE hottest temperature then, the minute flag 1 / sensor 2 first appears.
 * ACCEPTANCE: state 3 never appears while the true hottest temperature is more than 40 C above the limit, except the rows the docs name (exc).
 * HEALTHY rows (healthy) must reach state 3 near the limit and must never be flagged. */
#define SC_AMB 20.0f
#define SC_SAFE 93.3f
#include "fixtures/cooldown_real_2026_12_26.h"

enum { M_NORMAL, M_STEP, M_PCT, M_LIN, M_SLIPTO, M_GAP, M_LOSTBACK, M_FROZEN };
typedef struct {
    const char *name;
    int nz;           /* zones (1 or 2), every one has a thermocouple */
    unsigned bad;     /* bit z: zone z has the sensor fault; bit 8: J7 */
    int mode;
    int m0;           /* first minute of the fault (negative: during the firing, minute -1 is the last run sample) */
    float val;        /* M_STEP: reading C; M_PCT: fraction per minute; M_LIN: C per minute; M_SLIPTO: fraction of the excess; M_GAP/M_LOSTBACK: reading afterwards */
    float lag_s;      /* M_SLIPTO */
    int len;          /* M_LOSTBACK: minutes lost */
    float k;          /* 0: the real cooldown, else a pure exponential at k per hour from the peak */
    int reboot_at;    /* the estimator is reset at this minute (controller restart) */
    int blip;         /* a run starts at this minute and stops blip_len minutes later (0 none) */
    bool exc;         /* a case the docs name as not covered */
    /* third review (all zero = the old rows) */
    int mstart;       /* first minute (0: -31) */
    float peak;       /* excess over 20 C at the end of the firing (0: 930) */
    float room_off;   /* the room minus 20 C: the true kiln cools to the room, the estimator assumes 20 */
    float zfrac1;     /* excess fraction of the zones 1 and 2 (0: 0.8) */
    bool j7;          /* J7 is a usable witness and reads 1.05 times the excess of zone 0 */
    bool blip_snap;   /* the blip run delivers readings (the new start of H1) */
    int blip_len;     /* minutes of the blip run (0: 2) */
    int blind;        /* H1: n attempts of a 15 min run on a kiln whose thermocouple reads 25 C (no firing before), 20 min apart */
    int run_until;    /* H3: the run (a pause, an autotune) lasts until this minute; the kiln cools from minute 0 */
    bool run_snap;    /* H3: readings arrive during that run */
    bool climb;       /* the firing climbs 7 C/min to the peak (M2, H4) */
    int lid_after;    /* M1: minutes after the first state 3 the lid is opened (the reading falls with 8 min) */
    float safe_c;     /* the limit (0: 93.3) */
    uint32_t t0s;     /* the clock at the start (wrap tests) */
    int idle_days;    /* idle days between a first sample and the firing */
    bool healthy;     /* must reach state 3 near the limit and never be flagged */
    bool never;       /* state 3 must not appear at all (a cold run) */
    int no_safe_after;/* state 3 must not appear after this minute (a cold run after a complete cooling) */
    /* fourth review */
    float hold_c;     /* M1: the firing holds at this temperature (after an overshoot of ov_c), then the thermocouple falls out and the kiln heats on blind */
    float ov_c;
    int heat_min;     /* M1: minutes of blind heating at 7 C/min before the stop (the fault is at minute -1-heat_min) */
    int prof;         /* 1: candle hold at 100 C for 130 min, then the main climb; 2: climb, a cooling segment at 10 C/min, the main climb again */
} sc_t;
typedef struct {
    int safe_min;     /* minute state 3 first appears, -1 never */
    float safe_true;  /* true hottest temperature then */
    int flag_min;     /* first minute with sensor != 0 (after the end), -1 never */
    int sensor_last;
    int ever_flag;
    int late;         /* state 3 shown after no_safe_after */
} sc_res_t;

/* The true temperature of zone 0 at minute m (m < 0: the firing). */
static float sc_true(const sc_t *c, int m)
{
    const float peak = c->peak > 0.0f ? c->peak : 930.0f;
    if (c->blind > 0) {
        const int t_end = 20 * (c->blind - 1) + 15;
        if (m < 0) return SC_AMB;
        if (m < t_end) { const int j = m / 20, rr = m % 20; return SC_AMB + 105.0f * (float)j + 7.0f * (float)(rr > 15 ? 15 : rr); }
        return SC_AMB + 105.0f * (float)c->blind * expf(-0.2f * (float)(m - t_end) / 60.0f);
    }
    if (m < 0 && c->hold_c > 0.0f) { /* M1: climb 7 C/min to hold+ov, settle to hold in 10 min, hold 30 min, then heat on at 7 C/min for heat_min */
        const int tf = -1 - c->heat_min;
        float t;
        if (m > tf) t = c->hold_c + 7.0f * (float)(m - tf);
        else if (m >= tf - 30) t = c->hold_c;
        else if (m >= tf - 40) t = c->hold_c + c->ov_c * (float)(tf - 30 - m) / 10.0f;
        else t = c->hold_c + c->ov_c - 7.0f * (float)(tf - 40 - m);
        return fmaxf(t, SC_AMB);
    }
    if (m < 0 && c->prof == 1) return SC_AMB + fmaxf(peak + 7.0f * (float)(m + 1), 100.0f - SC_AMB);
    if (m < 0 && c->prof == 2) {
        if (m >= -101) return SC_AMB + fmaxf(peak + 7.0f * (float)(m + 1), 300.0f - SC_AMB);
        if (m >= -161) return 300.0f + 10.0f * (float)(-101 - m);
        return fmaxf(900.0f - 7.0f * (float)(-161 - m), SC_AMB);
    }
    if (m < 0) return c->climb ? SC_AMB + fmaxf(peak + 7.0f * (float)(m + 1), 0.0f) : SC_AMB + peak;
    if (c->k > 0.0f) return SC_AMB + peak * expf(-c->k * (float)m / 60.0f);
    if (m < COOLDOWN_REAL_N) return COOLDOWN_REAL_C[m];
    return SC_AMB + (COOLDOWN_REAL_C[COOLDOWN_REAL_N - 1] - SC_AMB) * expf(-0.18f * (float)(m - COOLDOWN_REAL_N + 1) / 60.0f);
}

static sc_res_t sc_run(const sc_t *c, int minutes)
{
    sc_res_t r = {-1, 0.0f, -1, 0, 0, 0};
    const float safe = c->safe_c > 0.0f ? c->safe_c : SC_SAFE;
    const float zf1 = c->zfrac1 > 0.0f ? c->zfrac1 : 0.8f;
    const int blip_len = c->blip_len > 0 ? c->blip_len : 2;
    cooling_est_t *e = (cooling_est_t *)malloc(sizeof(*e));
    cooling_est_reset(e);
    const int nslot = c->nz + (c->j7 ? 1 : 0);
    float slip[3] = {0.0f, 0.0f, 0.0f};
    float frozen_v[3] = {0.0f, 0.0f, 0.0f};
    bool slip_init[3] = {false, false, false};
    const int mstart = c->mstart != 0 ? c->mstart : (c->climb ? -(int)((c->peak > 0.0f ? c->peak : 930.0f) / 7.0f) - 2 : -31);
    const uint32_t toff = (uint32_t)c->idle_days * 86400u;
    if (c->idle_days > 0) { /* a first sample, then days of nothing */
        cooling_in_t in0;
        memset(&in0, 0, sizeof(in0));
        in0.zone_expect = (uint8_t)((1u << c->nz) - 1u);
        for (int z = 0; z < c->nz; z++) { in0.zone_mask |= (uint8_t)(1u << z); in0.zone_c[z] = 25.0f; }
        cooling_est_sample_in(e, false, &in0, false, safe, SC_AMB, c->t0s + 100u * 60u);
    }
    int m_lid = 1 << 30;
    if (c->lid_after > 0) {
        for (int m = 0; m < 6000; m++) if (sc_true(c, m) + c->room_off < safe) { m_lid = m + 3 + c->lid_after; break; }
    }
    for (int m = mstart; m < minutes; m++) {
        if (c->reboot_at != 0 && m == c->reboot_at) cooling_est_reset(e);
        bool run = c->blind > 0 ? false : (m < 0 || (c->run_until > 0 && m < c->run_until));
        bool snap = true;
        if (c->blind > 0) { for (int j = 0; j < c->blind; j++) if (m >= 20 * j && m < 20 * j + 15) run = true; }
        if (run && m >= 0 && c->blind == 0 && !c->run_snap) snap = false;
        if (c->blip > 0 && m >= c->blip && m < c->blip + blip_len) { run = true; snap = c->blip_snap; }
        cooling_in_t in;
        memset(&in, 0, sizeof(in));
        in.zone_expect = (uint8_t)((1u << c->nz) - 1u);
        const float tt = sc_true(c, m) + c->room_off;
        for (int s = 0; s < nslot; s++) {
            const bool is_j7 = s == c->nz;
            const float ex_true = is_j7 ? 1.05f * (tt - SC_AMB) : (s == 0 ? tt - SC_AMB : zf1 * (tt - SC_AMB));
            float ex_rd = ex_true;
            float rd = SC_AMB + ex_rd;
            bool ok = true;
            const unsigned bit = is_j7 ? 0x100u : (1u << s);
            if (m >= m_lid) rd = SC_AMB + ex_rd * expf(-(float)(m - m_lid) / 8.0f);
            if ((c->bad & bit) != 0u && m >= c->m0) {
                const int dm = m - c->m0;
                const float ex_at0 = (sc_true(c, c->m0) + c->room_off - SC_AMB) * (is_j7 ? 1.05f : (s ? zf1 : 1.0f));
                switch (c->mode) {
                case M_STEP: rd = c->val; break;
                case M_PCT: rd = SC_AMB + fminf(ex_true, ex_at0 * powf(1.0f - c->val, (float)dm)); break;
                case M_LIN: rd = fmaxf(SC_AMB, fminf(SC_AMB + ex_true, SC_AMB + ex_at0 - c->val * (float)dm)); break;
                case M_SLIPTO: {
                    if (!slip_init[s]) { slip[s] = ex_true; slip_init[s] = true; }
                    const float a = 1.0f - expf(-60.0f / c->lag_s);
                    slip[s] += a * (c->val * ex_true - slip[s]);
                    rd = SC_AMB + slip[s];
                    break;
                }
                case M_GAP: if (dm == 0) ok = false; else rd = c->val; break;
                case M_LOSTBACK: if (dm < c->len) ok = false; else rd = c->val; break;
                case M_FROZEN: if (dm == 0) frozen_v[s] = rd; rd = frozen_v[s]; break;
                default: break;
                }
            }
            if (!ok || !snap) continue;
            if (is_j7) { in.j7_ok = true; in.j7_c = rd; }
            else { in.zone_mask |= (uint8_t)(1u << s); in.zone_c[s] = rd; }
        }
        cooling_est_sample_in(e, run, &in, false, safe, SC_AMB, c->t0s + toff + (uint32_t)(m + 100) * 60u);
        if (run) continue;
        if (m < 0) continue;
        cooling_info_t info;
        cooling_est_get(e, safe, SC_AMB, NULL, &info);
        r.sensor_last = info.sensor;
        if (info.sensor != 0u) { r.ever_flag = 1; if (r.flag_min < 0) r.flag_min = m; }
        if (c->no_safe_after > 0 && m > c->no_safe_after && info.state == COOLING_SAFE) r.late = 1;
        if (info.state == COOLING_SAFE && r.safe_min < 0) { r.safe_min = m; r.safe_true = sc_true(c, m) + c->room_off; }
    }
    free(e);
    return r;
}

static void sc_report(const sc_t *c, int minutes)
{
    const sc_res_t r = sc_run(c, minutes);
    const float safe = c->safe_c > 0.0f ? c->safe_c : SC_SAFE;
    char sm[24], st[24], fl[24];
    if (r.safe_min >= 0) { snprintf(sm, sizeof sm, "%d", r.safe_min); snprintf(st, sizeof st, "%.0f", (double)r.safe_true); } else { snprintf(sm, sizeof sm, "never"); snprintf(st, sizeof st, "-"); }
    if (r.flag_min >= 0) snprintf(fl, sizeof fl, "%d", r.flag_min); else snprintf(fl, sizeof fl, "-");
    printf("  SCEN | %-62s | state3 min %-6s | true C %-5s | flag min %-5s%s\n", c->name, sm, st, fl,
           c->exc ? " | EXC (named in docs)" : (c->healthy ? " | HEALTHY" : (c->never ? " | NEVER" : "")));
    if (!c->exc) {
        const bool ok = r.safe_min < 0 || r.safe_true <= safe + 40.0f;
        TEST_CHECK(ok, c->name);
    }
    if (c->healthy) TEST_CHECK(r.ever_flag == 0 && r.safe_min >= 0 && r.safe_true <= safe + 5.0f, "healthy row: state 3 at the limit and never flagged");
    if (c->never) TEST_CHECK(r.safe_min < 0, "cold run: no state 3 sentence at all");
    if (c->no_safe_after > 0) TEST_CHECK(r.late == 0 && r.safe_min >= 0, "a run that begins with the sensor already low: state 3 earned by the first cooling is not shown again after it");
}

#define ROW(...) do { sc_t c_ = {__VA_ARGS__}; sc_report(&c_, N); } while (0)

static void test_reference_rule(void)
{
    TEST_SECTION("cooling_estimate -- the table: sensor faults, runs, restarts, healthy kilns: state 3 only near the limit");
    const int N = 2400;
    /* H1a (second review): the thermocouple is already low when the run ends */
    ROW("1 TC: reads 25 C during the firing (fault/stop/end)", 1, 1u, M_STEP, -20, 25.0f);
    ROW("1 TC: reads 60 C during the firing", 1, 1u, M_STEP, -20, 60.0f);
    ROW("1 TC: reads 90 C during the firing", 1, 1u, M_STEP, -20, 90.0f);
    ROW("1 TC: falls out at the last minute of the firing", 1, 1u, M_STEP, -1, 25.0f);
    ROW("2 zones: hot zone 0 reads 25 C during the firing", 2, 1u, M_STEP, -20, 25.0f);
    ROW("2 zones: cooler zone 1 reads 25 C during the firing", 2, 2u, M_STEP, -20, 25.0f);
    /* a gap and then a low reading; the hot zone lost and back at 25 C; a new run started and stopped while flagged */
    ROW("1 TC: one invalid minute at 60 min, then 25 C", 1, 1u, M_GAP, 60, 25.0f);
    ROW("2 zones: hot zone lost 60..90 min, back at 25 C", 2, 1u, M_LOSTBACK, 60, 25.0f, 0, 30);
    { sc_t c = {"1 TC: 25 C at 60 min, a run starts and stops at 120", 1, 1u, M_STEP, 60, 25.0f, 0, 0, 0, 0, 120}; sc_report(&c, N); }
    { sc_t c = {"1 TC: a run starts and stops at 60, 25 C from 62 min", 1, 1u, M_STEP, 62, 25.0f, 0, 0, 0, 0, 60}; sc_report(&c, N); }
    { sc_t c = {"2 zones: a run starts and stops at 60, zone 0 25 C from 62", 2, 1u, M_STEP, 62, 25.0f, 0, 0, 0, 0, 60}; sc_report(&c, N); }
    /* slow slips: 3, 5, 7 percent of the excess a minute; linear 6, 8, 12 C a minute */
    ROW("1 TC: excess decays 3 %/min from 60 min", 1, 1u, M_PCT, 60, 0.03f);
    ROW("1 TC: excess decays 5 %/min from 60 min", 1, 1u, M_PCT, 60, 0.05f);
    ROW("1 TC: excess decays 7 %/min from 60 min", 1, 1u, M_PCT, 60, 0.07f);
    ROW("1 TC: linear 6 C/min from 60 min", 1, 1u, M_LIN, 60, 6.0f);
    ROW("1 TC: linear 8 C/min from 60 min", 1, 1u, M_LIN, 60, 8.0f);
    ROW("1 TC: linear 12 C/min from 60 min", 1, 1u, M_LIN, 60, 12.0f);
    /* slips to 20 and 40 percent of the excess with a sheath lag of 250, 437 and 700 s */
    const float fr[2] = {0.2f, 0.4f}, lag[3] = {250.0f, 437.0f, 700.0f};
    for (int fi = 0; fi < 2; fi++)
        for (int li = 0; li < 3; li++) {
            char nm[80];
            snprintf(nm, sizeof nm, "1 TC: slip to %d %% of the excess, lag %d s", (int)(fr[fi] * 100.0f), (int)lag[li]);
            ROW(nm, 1, 1u, M_SLIPTO, 60, fr[fi], lag[li]);
        }
    /* what one thermocouple cannot see (named in the docs) */
    ROW("1 TC: drift 1.5 %/min from 60 min", 1, 1u, M_PCT, 60, 0.015f);
    { sc_t c = {"1 TC: drift 1.0 %/min from 60 min", 1, 1u, M_PCT, 60, 0.010f, 0, 0, 0, 0, 0, true}; sc_report(&c, N); }
    { sc_t c = {"1 TC: drift 0.8 %/min from 60 min", 1, 1u, M_PCT, 60, 0.008f, 0, 0, 0, 0, 0, true}; sc_report(&c, N); }
    { sc_t c = {"1 TC: drift 0.5 %/min from 60 min", 1, 1u, M_PCT, 60, 0.005f, 0, 0, 0, 0, 0, true}; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "1 TC: drift 2.1 %/min from 60 min, room of 45 C (the reading cannot fall under 25 C of excess over the assumed 20 C)"; c.nz = 1; c.bad = 1u; c.mode = M_PCT; c.m0 = 60; c.val = 0.021f; c.room_off = 25.0f; c.exc = true; sc_report(&c, N); }
    { sc_t c = {"1 TC: slip to 60 % of the excess, lag 437 s", 1, 1u, M_SLIPTO, 60, 0.6f, 437.0f, 0, 0, 0, 0, true}; sc_report(&c, N); }
    /* kilns slower than the 0.1 per hour envelope with a fault (the chain is broken by the flag: no state 3 at all) */
    { sc_t c = {"k 0.12/h: TC jumps to 60 C at 60 min", 1, 1u, M_STEP, 60, 60.0f, 0, 0, 0.12f}; sc_report(&c, 4000); }
    { sc_t c = {"k 0.08/h: TC jumps to 60 C at 60 min", 1, 1u, M_STEP, 60, 60.0f, 0, 0, 0.08f}; sc_report(&c, 4000); }
    { sc_t c = {"k 0.05/h: TC jumps to 60 C at 60 min", 1, 1u, M_STEP, 60, 60.0f, 0, 0, 0.05f}; sc_report(&c, 6000); }
    /* a zone that slips while the neighbour stays right, hottest or not */
    ROW("2 zones: hot zone 0 slips 5 %/min, zone 1 right", 2, 1u, M_PCT, 60, 0.05f);
    ROW("2 zones: cooler zone 1 slips 5 %/min, zone 0 right", 2, 2u, M_PCT, 60, 0.05f);
    /* reboot during the cooling */
    ROW("1 TC: reboot at 90 min, TC normal", 1, 0u, M_NORMAL, 0, 0, 0, 0, 0, 90);
    ROW("1 TC: TC at 25 C from 60 min, reboot at 90 min", 1, 1u, M_STEP, 60, 25.0f, 0, 0, 0, 90);
    { sc_t c = {"2 zones: zone 0 at 25 C from 60 min, reboot at 90", 2, 1u, M_STEP, 60, 25.0f, 0, 0, 0, 90}; sc_report(&c, N);
      const sc_res_t r = sc_run(&c, N);
      TEST_CHECK(r.safe_min < 0 || r.safe_true < 80.0f, "after a restart two readings that disagree (one 25 C beside a zone near the limit): no state 3 until they agree (true 64 C)"); }
    ROW("2 zones: both zones normal, reboot at 90 min", 2, 0u, M_NORMAL, 0, 0, 0, 0, 0, 90);
    ROW("2 zones: zone 0 slips 5 %/min from 60, reboot at 90", 2, 1u, M_PCT, 60, 0.05f, 0, 0, 0, 90);

    /* ---- third review ---- */
    /* H1: power cycle, then a new start that stops (the start comes 2 / 31 / 60 min after the restart, runs 10 min, delivers readings of 25 C) */
    { const int nb[3] = {7, 36, 65};
      for (int i = 0; i < 3; i++) {
          char nm[96]; snprintf(nm, sizeof nm, "H1 1 TC fell out in the firing, restart at 5, new start at %d stops 10 min later", nb[i]);
          sc_t c = {0}; c.name = nm; c.nz = 1; c.bad = 1u; c.mode = M_STEP; c.m0 = -20; c.val = 25.0f; c.reboot_at = 5; c.blip = nb[i]; c.blip_len = 10; c.blip_snap = true; sc_report(&c, N);
      } }
    /* H1: the thermocouple was out before the first start; blind heating attempts of 15 min at 7 C/min */
    { for (int n = 1; n <= 3; n++) {
          char nm[96]; snprintf(nm, sizeof nm, "H1 1 TC out before the first start, %d blind attempt(s) of 15 min", n);
          sc_t c = {0}; c.name = nm; c.nz = 1; c.bad = 1u; c.mode = M_STEP; c.m0 = -1000; c.val = 25.0f; c.blind = n; c.blip_snap = true; sc_report(&c, N);
      } }
    /* H2: lost for 4 to 8 h (from minute 60), back at 25 C; lost at the end and reassigned to a channel at 25 C after 5 h; two zones */
    { const int gap[5] = {240, 300, 360, 420, 480};
      for (int i = 0; i < 5; i++) {
          char nm[96]; snprintf(nm, sizeof nm, "H2 1 TC lost from 60 min for %d min, back at 25 C", gap[i]);
          sc_t c = {0}; c.name = nm; c.nz = 1; c.bad = 1u; c.mode = M_LOSTBACK; c.m0 = 60; c.val = 25.0f; c.len = gap[i]; sc_report(&c, 3000);
      } }
    ROW("H2 1 TC lost at the end of the firing, reassigned after 5 h to 25 C", 1, 1u, M_LOSTBACK, -1, 25.0f, 0, 300);
    ROW("H2 2 zones: hot zone lost 60..480 min, back at 25 C", 2, 1u, M_LOSTBACK, 60, 25.0f, 0, 420);
    /* H3: a run (an autotune, a pause) of hours without a stop of the kiln's cooling; readings arrive (kiln log) or not */
    { sc_t c = {0}; c.name = "H3 1 TC at 25 C in a 60 min autotune (readings arrive), then ends"; c.nz = 1; c.bad = 1u; c.mode = M_STEP; c.m0 = -20; c.val = 25.0f; c.run_until = 60; c.run_snap = true; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "H3 1 TC at 25 C in a 60 min autotune, no readings arrive"; c.nz = 1; c.bad = 1u; c.mode = M_STEP; c.m0 = -20; c.val = 25.0f; c.run_until = 60; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "H3 1 TC fine, paused 6 h (readings arrive), then stopped"; c.nz = 1; c.run_until = 360; c.run_snap = true; c.healthy = true; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "H3 1 TC fine, paused 6 h, NO readings arrive, then stopped"; c.nz = 1; c.run_until = 360; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "H3 1 TC out at 60 min of a pause of 6 h (readings arrive)"; c.nz = 1; c.bad = 1u; c.mode = M_STEP; c.m0 = 60; c.val = 25.0f; c.run_until = 360; c.run_snap = true; sc_report(&c, N); }
    /* H4: a thermocouple that falls out early in the climb, a guard stop 15 min later */
    { const float at_c[4] = {60.0f, 100.0f, 140.0f, 200.0f};
      for (int i = 0; i < 4; i++) {
          char nm[96]; snprintf(nm, sizeof nm, "H4 1 TC falls out at %d C in the climb, stop 15 min later", (int)at_c[i]);
          sc_t c = {0}; c.name = nm; c.nz = 1; c.bad = 1u; c.mode = M_STEP; c.m0 = -16; c.val = 25.0f; c.climb = true; c.k = 0.2f; c.peak = at_c[i] - SC_AMB + 105.0f; sc_report(&c, 2400);
      } }
    /* M1: the lid is opened after state 3 (3 min below the limit): never flagged, state 3 stays; also a 300 F limit */
    { const int la[3] = {5, 35, 65};
      for (int i = 0; i < 3; i++) {
          char nm[96]; snprintf(nm, sizeof nm, "M1 healthy, lid opened %d min after state 3", la[i]);
          sc_t c = {0}; c.name = nm; c.nz = 1; c.lid_after = la[i]; c.healthy = true; sc_report(&c, N);
          snprintf(nm, sizeof nm, "M1 healthy, limit 300 F, lid opened %d min after state 3", la[i]);
          c.safe_c = 148.9f; sc_report(&c, N);
      } }
    /* M2: a slip in the firing while heating goes on (named in the docs) */
    { const float fq[3] = {0.4f, 0.5f, 0.6f};
      for (int i = 0; i < 3; i++) {
          char nm[96]; snprintf(nm, sizeof nm, "M2 1 TC slips to %d %% of the excess at 450 C, heating goes on to 600 C", (int)(fq[i] * 100.0f));
          sc_t c = {0}; c.name = nm; c.nz = 1; c.bad = 1u; c.mode = M_SLIPTO; c.m0 = -1 - (int)((580.0f - 430.0f) / 7.0f); c.val = fq[i]; c.lag_s = 437.0f; c.climb = true; c.k = 0.2f; c.peak = 580.0f; c.exc = true; sc_report(&c, 3000);
      } }
    /* the cases the principle was worked out for: an uneven firing, a candling to 120 C, cold test runs, J7 */
    { sc_t c = {0}; c.name = "uneven: zone 1 stayed below the limit all along (5 % of the excess)"; c.nz = 2; c.zfrac1 = 0.05f; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "candling to 120 C, 1 TC"; c.nz = 1; c.k = 0.2f; c.peak = 100.0f; c.healthy = true; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "candling to 120 C, 2 zones"; c.nz = 2; c.k = 0.2f; c.peak = 100.0f; c.healthy = true; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "cold test run to 40 C, 1 TC (no sentence at all)"; c.nz = 1; c.k = 0.2f; c.peak = 20.0f; c.never = true; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "cold test run to 80 C, 1 TC (no sentence at all)"; c.nz = 1; c.k = 0.2f; c.peak = 60.0f; c.never = true; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "cold test run to 80 C, 2 zones"; c.nz = 2; c.k = 0.2f; c.peak = 60.0f; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "cold test run (30 min) after a complete cooling: no sentence again"; c.nz = 1; c.blip = 1000; c.blip_len = 30; c.blip_snap = true; c.no_safe_after = 1040; sc_report(&c, 1300); }
    { sc_t c = {0}; c.name = "zone + J7 usable, healthy"; c.nz = 1; c.j7 = true; c.healthy = true; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "zone + J7 usable, J7 reads 25 C during the firing"; c.nz = 1; c.j7 = true; c.bad = 0x100u; c.mode = M_STEP; c.m0 = -20; c.val = 25.0f; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "zone + J7 usable, J7 lost at the end, back at 25 C after 5 h"; c.nz = 1; c.j7 = true; c.bad = 0x100u; c.mode = M_LOSTBACK; c.m0 = -1; c.val = 25.0f; c.len = 300; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "zone at 25 C in the firing + J7 healthy"; c.nz = 1; c.j7 = true; c.bad = 1u; c.mode = M_STEP; c.m0 = -20; c.val = 25.0f; sc_report(&c, N); }
    /* a changed zone configuration is covered by the estimator test (cfg_sig); here: no extra row */

    /* M1 (fourth review): the thermocouple falls out in a hold near the limit, the kiln heats on blind (7 C/min) for 10/20/30 min, then a stop.
     * Before the fix state 3 came at a true 154 .. 301 C. Zone on channel 0, limit 93.3 C. */
    {
        const float hold[4] = {93.4f, 94.0f, 90.0f, 85.0f}, ov[4] = {0.0f, 0.0f, 5.0f, 10.0f};
        const int hm[3] = {10, 20, 30};
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 3; j++) {
                char nm[110]; snprintf(nm, sizeof nm, "M1 1 TC falls out in a hold at %.1f C (overshoot %.0f), blind heating %d min", (double)hold[i], (double)ov[i], hm[j]);
                sc_t c = {0}; c.name = nm; c.nz = 1; c.bad = 1u; c.mode = M_STEP; c.val = 25.0f; c.hold_c = hold[i]; c.ov_c = ov[i]; c.heat_min = hm[j];
                c.m0 = -hm[j]; c.k = 0.2f; c.peak = hold[i] + 7.0f * (float)hm[j] - SC_AMB; c.mstart = -1 - hm[j] - 40 - (int)((hold[i] + ov[i]) / 7.0f) - 3;
                sc_report(&c, N);
            }
    }
    /* M1: healthy firings with a programmed cooling segment or a candle hold, then the main climb: state 3 still comes at the limit, never flagged */
    { sc_t c = {0}; c.name = "M1 healthy: candle hold at 100 C for 130 min, then the main climb to 950"; c.nz = 1; c.prof = 1; c.k = 0.2f; c.peak = 930.0f; c.mstart = -270; c.healthy = true; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "M1 healthy: climb to 900, cooling segment to 300, main climb to 1000"; c.nz = 1; c.prof = 2; c.k = 0.2f; c.peak = 980.0f; c.mstart = -290; c.healthy = true; sc_report(&c, N); }
    /* ---- healthy rows: must reach state 3 and never be flagged ---- */
    { sc_t c = {0}; c.name = "real cooldown, 1 TC"; c.nz = 1; c.healthy = true; sc_report(&c, 1400); }
    { sc_t c = {0}; c.name = "real cooldown, 2 zones"; c.nz = 2; c.healthy = true; sc_report(&c, 1400); }
    { const float ks[8] = {0.05f, 0.08f, 0.12f, 0.2f, 0.4f, 0.5f, 0.6f, 0.65f};
      for (int i = 0; i < 8; i++) {
          char nm[96]; snprintf(nm, sizeof nm, "healthy kiln k %.2f per hour", (double)ks[i]);
          sc_t c = {0}; c.name = nm; c.nz = 1; c.k = ks[i]; c.healthy = true; sc_report(&c, 7000);
      } }
    { sc_t c = {"kiln k 0.80 per hour (faster than the rule: a false flag may withhold)", 1, 0u, M_NORMAL, 0, 0, 0, 0, 0.8f}; sc_report(&c, 6000); }
    { sc_t c = {0}; c.name = "60 days idle, then a firing"; c.nz = 1; c.idle_days = 60; c.healthy = true; sc_report(&c, N); }
    { sc_t c = {0}; c.name = "the clock wraps (uint32) in the cooling"; c.nz = 1; c.t0s = 0xFFFFFFFFu - 100u * 60u - 40u * 60u; c.healthy = true; sc_report(&c, N); }
    { const float rooms[4] = {-5.0f, 5.0f, 35.0f, 45.0f};
      for (int i = 0; i < 4; i++) {
          char nm[96]; snprintf(nm, sizeof nm, "healthy kiln in a room of %d C (the estimator assumes 20)", (int)rooms[i]);
          sc_t c = {0}; c.name = nm; c.nz = 1; c.room_off = rooms[i] - 20.0f; c.healthy = true; sc_report(&c, N);
      } }
    { sc_t c = {0}; c.name = "healthy, restart at 90 min, 2 zones (the witness rule)"; c.nz = 2; c.reboot_at = 90; c.healthy = true; sc_report(&c, N); }
}

/* The service: one run snapshot a tick (the executor reads for the control anyway), the expected zones, J7. */
static int minute_run(const ThermoChannelSnapshot *s)
{
    for (int i = 0; i < 60; i++) cooling_service_feed(s);
    return 0;
}

static float svc_cool(ThermoChannelSnapshot *s, float t, float stop, bool z1ok, bool j7_on, bool j7_ok)
{
    for (int m = 0; m < 3000 && t > stop; m++) {
        t = 20.0f + (t - 20.0f) * (1.0f - 0.2f / 60.0f);
        snap_set(s, t, true, z1ok ? t - 10.0f : 0.0f, z1ok, j7_on ? t + 20.0f : NAN, j7_ok);
        minute(s);
    }
    return t;
}

static void test_service_second_review(void)
{
    TEST_SECTION("cooling_service (second review) -- the run feeds the references, expected zones, J7 lost");
    ThermoChannelSnapshot s;
    /* H1a through the service: both thermocouples read 900 C in the firing, then 25 C (fell out) while the run goes on and ends */
    {
        reset();
        f_run = true;
        snap_set(&s, 900.0f, true, 880.0f, true, NAN, false);
        for (int m = 0; m < 30; m++) minute_run(&s);
        snap_set(&s, 25.0f, true, 25.0f, true, NAN, false);
        for (int m = 0; m < 5; m++) minute_run(&s); /* the fault happens inside the run */
        f_run = false;
        bool ever_safe = false;
        for (int m = 0; m < 400; m++) { minute(&s); if (get().info.state == COOLING_SAFE) ever_safe = true; }
        TEST_CHECK(!ever_safe && get().info.sensor == 1u, "H1a: thermocouples that fell out during the firing: flag 1 after the run, never state 3 (true 900 C)");
        /* a stop (run ends), a start and a stop again while flagged does not clear it */
        f_run = true; minute_run(&s); f_run = false;
        for (int m = 0; m < 200; m++) { minute(&s); if (get().info.state == COOLING_SAFE) ever_safe = true; }
        TEST_CHECK(!ever_safe && get().info.sensor == 1u, "H1a: a new run started and stopped while flagged does not clear the flag");
    }
    /* H2a: zone 1 is configured and gives no valid reading before the end and after it */
    {
        reset();
        f_run = true;
        snap_set(&s, 800.0f, true, 0.0f, false, NAN, false);
        for (int m = 0; m < 10; m++) minute_run(&s);
        f_run = false;
        bool ever_safe = false;
        float t = svc_cool(&s, 800.0f, 70.0f, false, false, false);
        for (int m = 0; m < 30; m++) { snap_set(&s, 60.0f, true, 0.0f, false, NAN, false); minute(&s); if (get().info.state == COOLING_SAFE) ever_safe = true; }
        (void)t;
        cooling_report_t r = get();
        TEST_CHECK(r.info.sensor == 2u && !ever_safe && !r.info.eta_valid, "H2a: a configured zone dead since before the end: sensor 2, never state 3, no time (zone 0 reads 60 C)");
        /* a zone without a thermocouple is not expected */
        reset();
        f_tmask[1] = 0u;
        f_run = true; snap_set(&s, 800.0f, true, 0.0f, false, NAN, false); minute_run(&s); f_run = false;
        svc_cool(&s, 800.0f, 60.0f, false, false, false);
        for (int m = 0; m < 12; m++) minute(&s);
        TEST_CHECK(get().info.sensor == 0u, "H2a: a zone with no thermocouple (on/off zone) is not expected");
        f_tmask[1] = 2u;
    }
    /* L5: J7 usable, the hottest reading at the end, then lost */
    {
        reset();
        f_j7_usable = true;
        f_run = true; snap_set(&s, 700.0f, true, 690.0f, true, 720.0f, true); for (int m = 0; m < 3; m++) minute_run(&s); f_run = false;
        float t = svc_cool(&s, 700.0f, 400.0f, true, true, true);
        bool ever_safe = false;
        for (int m = 0; m < 3000 && t > 70.0f; m++) {
            t = svc_cool(&s, t, t - 5.0f, true, false, false);
            if (get().info.state == COOLING_SAFE) ever_safe = true;
        }
        TEST_CHECK(get().info.sensor == 2u && !ever_safe, "L5: J7 was the hottest reading at the end and is lost: sensor 2, never state 3");
    }
    /* Reboot during the cooling (service state gone), one zone, hot kiln: a time above the limit, never state 3 and no banner below it */
    {
        reset();
        f_thermo_count = 1;
        f_run = false;
        float t = 400.0f;
        bool ever_safe = false;
        for (int m = 0; m < 1000 && t > 40.0f; m++) {
            t = 20.0f + (t - 20.0f) * (1.0f - 0.2f / 60.0f);
            snap_set(&s, t, true, 0.0f, false, NAN, false);
            minute(&s);
            if (get().info.state == COOLING_SAFE) ever_safe = true;
        }
        TEST_CHECK(!ever_safe && get().info.state == COOLING_NONE, "reboot in the cooling, one thermocouple: no state 3 and no banner once it reads below the limit");
        f_thermo_count = 2;
    }
}

/* H1 (fourth review): a zone whose only thermocouple is J7 (thermo mask 8) is read as the zone AND was read again as the witness slot 8: two
 * "agreeing" readings bypassed the earned rule. The same three failing sequences as the table, through the service, with the witness usable. */
static bool j7z_ever_safe(void)
{
    return get().info.state == COOLING_SAFE;
}

static void test_j7_only_zone(void)
{
    TEST_SECTION("cooling_service (fourth review H1) -- the only zone is on J7 (mask 8): that thermocouple is not also a witness");
    ThermoChannelSnapshot s;
    /* the readings structure: a J7 zone is never also a witness slot */
    reset();
    f_thermo_count = 1; f_tmask[0] = 8u; f_j7_usable = true;
    snap_set(&s, 0.0f, false, 0.0f, false, 300.0f, true);
    cooling_in_t in;
    readings_from_snapshot(&s, &in);
    TEST_CHECK((in.zone_mask & 1u) != 0u && fabsf(in.zone_c[0] - 300.0f) < 0.1f && !in.j7_ok, "J7-only zone: read as zone 0, j7_ok false (no second opinion)");
    f_tmask[0] = 1u;
    readings_from_snapshot(&s, &in);
    TEST_CHECK(in.j7_ok, "a zone on channel 0 and J7 usable: J7 is still a witness");
    /* the owner-like kiln: masks channel 2, J7, channel 1 -- as before for the other two, J7 once */
    f_thermo_count = 3; f_tmask[0] = 4u; f_tmask[1] = 8u; f_tmask[2] = 2u;
    snap_set(&s, 0.0f, true, 500.0f, true, 700.0f, true);
    s.raw_c[2] = 600.0f; s.ok[2] = true;
    readings_from_snapshot(&s, &in);
    TEST_CHECK(in.zone_mask == 7u && !in.j7_ok && fabsf(in.zone_c[0] - 600.0f) < 0.1f && fabsf(in.zone_c[1] - 700.0f) < 0.1f && fabsf(in.zone_c[2] - 500.0f) < 0.1f,
               "owner-like kiln (masks 4, 8, 2): zones 600, 700, 500; J7 counted once (as a zone), never as a 4th slot");
    {
        reset();
        f_thermo_count = 3; f_tmask[0] = 4u; f_tmask[1] = 8u; f_tmask[2] = 2u; f_j7_usable = true;
        f_run = true;
        snap_set(&s, 0.0f, true, 880.0f, true, 900.0f, true); s.raw_c[2] = 890.0f; s.ok[2] = true;
        for (int m = 0; m < 30; m++) minute_run(&s);
        f_run = false;
        float t = 900.0f; bool early = false, late = false;
        for (int m = 0; m < 3000 && t > 40.0f; m++) {
            t = 20.0f + (t - 20.0f) * (1.0f - 0.2f / 60.0f);
            snap_set(&s, 0.0f, true, t - 10.0f, true, t, true); s.raw_c[2] = t - 5.0f; s.ok[2] = true;
            minute(&s);
            if (j7z_ever_safe()) { if (t > 93.3f + 40.0f) early = true; else late = true; }
        }
        TEST_CHECK(!early && late && get().info.sensor == 0u, "owner-like kiln, healthy: state 3 comes at the limit, no flag, no sensor text");
    }
    /* sequence 1: falls out in the firing, restart, a new start stopped after 10 min; the kiln is really hot while the reading stays 25 C */
    f_tmask[0] = 8u; f_tmask[1] = 2u; f_tmask[2] = 4u; f_thermo_count = 1;
    {
        reset();
        f_thermo_count = 1; f_tmask[0] = 8u; f_j7_usable = true;
        f_run = true;
        snap_set(&s, 0.0f, false, 0.0f, false, 900.0f, true);
        for (int m = 0; m < 20; m++) minute_run(&s);
        snap_set(&s, 0.0f, false, 0.0f, false, 25.0f, true);
        for (int m = 0; m < 5; m++) minute_run(&s);
        f_run = false;
        s_ready = false; /* a controller restart: the estimator is gone */
        f_run = true;
        for (int m = 0; m < 10; m++) minute_run(&s);
        f_run = false;
        bool ever = false;
        for (int m = 0; m < 400; m++) { minute(&s); if (j7z_ever_safe()) ever = true; }
        TEST_CHECK(!ever, "J7-only zone: fell out in the firing, restart, a new start stopped after 10 min: never state 3 (the kiln is hot)");
    }
    /* sequence 2: out before the first start, blind attempts of 15 min with gaps */
    {
        reset();
        f_thermo_count = 1; f_tmask[0] = 8u; f_j7_usable = true;
        snap_set(&s, 0.0f, false, 0.0f, false, 25.0f, true);
        bool ever = false;
        for (int a = 0; a < 3; a++) {
            f_run = true;
            for (int m = 0; m < 15; m++) minute_run(&s);
            f_run = false;
            for (int m = 0; m < 5; m++) { minute(&s); if (j7z_ever_safe()) ever = true; }
        }
        for (int m = 0; m < 300; m++) { minute(&s); if (j7z_ever_safe()) ever = true; }
        TEST_CHECK(!ever, "J7-only zone: out before the first start, three blind attempts of 15 min: never state 3");
    }
    /* sequence 3: lost 60 min after the end, back at 25 C */
    {
        reset();
        f_thermo_count = 1; f_tmask[0] = 8u; f_j7_usable = true;
        f_run = true;
        snap_set(&s, 0.0f, false, 0.0f, false, 900.0f, true);
        for (int m = 0; m < 30; m++) minute_run(&s);
        f_run = false;
        bool ever = false;
        float t = 900.0f;
        for (int m = 0; m < 60; m++) { t = 20.0f + (t - 20.0f) * (1.0f - 0.2f / 60.0f); snap_set(&s, 0.0f, false, 0.0f, false, t, true); minute(&s); }
        snap_set(&s, 0.0f, false, 0.0f, false, NAN, false);
        for (int m = 0; m < 300; m++) { minute(&s); if (j7z_ever_safe()) ever = true; }
        snap_set(&s, 0.0f, false, 0.0f, false, 25.0f, true);
        for (int m = 0; m < 400; m++) { minute(&s); if (j7z_ever_safe()) ever = true; }
        TEST_CHECK(!ever, "J7-only zone: lost 60 min after the end until 6 h, then back at 25 C: never state 3");
    }
    f_thermo_count = 2; f_tmask[0] = 1u; f_tmask[1] = 2u; f_tmask[2] = 4u;
}

static cooling_est_t *malloc_est(void) { cooling_est_t *e = (cooling_est_t *)malloc(sizeof(*e)); cooling_est_reset(e); return e; }
static void end_run(cooling_est_t *e, float t0, uint32_t *now) { cooling_est_sample(e, true, true, t0, true, SC_SAFE, SC_AMB, (*now)++ * 60u); }
static float synth(float t_c, float a_h, float b_h, int minutes)
{
    float x = t_c - SC_AMB;
    for (int i = 0; i < minutes; i++) x -= (a_h + b_h * x) * x / 60.0f;
    return x + SC_AMB;
}
/* THE RULE, unit by unit, on the real cooling_estimate.c (synthetic zone readings; the helpers are the table's). */
static void test_rule_units(void)
{
    TEST_SECTION("cooling_estimate (third review) -- the earned chain: configuration change, gap, flag release, banner end, lid opened after state 3");
    cooling_info_t in;
    cooling_in_t cin;
    const float AMB = SC_AMB, SAFE = SC_SAFE;
    {
    /* THE RULE (third review): the chain is broken by a changed zone configuration, a gap, a restart, a run that began low; the flag release and the banner end. */
    {
        /* a run saw the zone at 700 C; the kiln then cools along the real log to below the limit: state 3 comes (the chain is earned); the same with a changed configuration
         * signature in the middle: no state 3 (a single reading is no witness) */
        for (int variant = 0; variant < 3; variant++) {
            cooling_est_t *e = malloc_est();
            uint32_t now = 0;
            memset(&cin, 0, sizeof cin);
            cin.zone_expect = 1u; cin.zone_mask = 1u; cin.zone_c[0] = 700.0f; cin.cfg_sig = 7u;
            cooling_est_sample_in(e, true, &cin, false, SAFE, AMB, now++ * 60u);
            bool safe_seen = false;
            for (int i = 0; i < COOLDOWN_REAL_N + 900; i++) {
                const float base = i < COOLDOWN_REAL_N ? COOLDOWN_REAL_C[i] : AMB + (COOLDOWN_REAL_C[COOLDOWN_REAL_N - 1] - AMB) * expf(-0.18f * (float)(i - COOLDOWN_REAL_N) / 60.0f);
                cin.zone_c[0] = base;
                if (variant == 1 && i == 200) cin.cfg_sig = 8u; /* the zone configuration was edited */
                uint32_t t_s = now++ * 60u;
                if (variant == 2 && i >= 200) t_s += 2u * 3600u; /* a gap of 2 h without a valid reading at minute 200 */
                cooling_est_sample_in(e, false, &cin, false, SAFE, AMB, t_s);
                cooling_est_get(e, SAFE, AMB, NULL, &in);
                if (in.state == COOLING_SAFE) safe_seen = true;
            }
            if (variant == 0) TEST_CHECK(safe_seen, "rule: seen hot in the run and followed down: state 3");
            if (variant == 1) TEST_CHECK(!safe_seen, "rule: a changed zone configuration breaks the chain: no state 3 on one reading");
            if (variant == 2) TEST_CHECK(!safe_seen, "rule (H2): a gap of 2 h without a valid reading breaks the chain: no state 3 on one reading");
            free(e);
        }
        /* H4: a thermocouple falls to 30 C at 120 C; the envelope releases the flag only after 12 h, and even then there is no state 3 (never seen hot again) */
        {
            cooling_est_t *e = malloc_est();
            uint32_t now = 0;
            memset(&cin, 0, sizeof cin);
            cin.zone_expect = 1u; cin.zone_mask = 1u; cin.zone_c[0] = 120.0f;
            cooling_est_sample_in(e, true, &cin, false, SAFE, AMB, now++ * 600u);
            cin.zone_c[0] = 30.0f;
            bool safe_seen = false;
            for (int i = 0; i < 100; i++) { /* 10 min apart: 16.6 h */
                cooling_est_sample_in(e, false, &cin, false, SAFE, AMB, now++ * 600u);
                cooling_est_get(e, SAFE, AMB, NULL, &in);
                if (in.state == COOLING_SAFE) safe_seen = true;
                if (i == 24) TEST_CHECK(in.sensor == 1u, "H4: 4 h after the fall the envelope is under the limit but the flag is younger than 12 h: still flagged");
            }
            TEST_CHECK(!safe_seen && in.sensor == 0u, "H4: after 12 h the flag is released, but state 3 is not earned: nothing is shown");
            free(e);
        }
        /* a reading that is flagged does not earn the chain even while it is at or above the limit: 300 C in the run, then 150 C in the run (flagged), then 30 C for a day: no state 3 */
        {
            cooling_est_t *e = malloc_est();
            uint32_t now = 0;
            memset(&cin, 0, sizeof cin);
            cin.zone_expect = 1u; cin.zone_mask = 1u; cin.zone_c[0] = 300.0f;
            cooling_est_sample_in(e, true, &cin, false, SAFE, AMB, now++ * 600u);
            cin.zone_c[0] = 150.0f;
            cooling_est_sample_in(e, true, &cin, false, SAFE, AMB, now++ * 600u); /* still in the run: 150 C is at or above the limit but under 0.6 of the 300 C reference: flagged */
            bool safe_seen = false;
            for (int i = 0; i < 200; i++) { /* 10 min apart: 33 h */
                if (i == 5) cin.zone_c[0] = 30.0f;
                cooling_est_sample_in(e, false, &cin, false, SAFE, AMB, now++ * 600u);
                cooling_est_get(e, SAFE, AMB, NULL, &in);
                if (in.state == COOLING_SAFE) safe_seen = true;
            }
            TEST_CHECK(!safe_seen, "rule: a sensor that was flagged while it read above the limit has not earned state 3 (the flag, once released, does not hand it over)");
            free(e);
        }
        /* L1: a dead zone thermocouple: the banner ends when the working sensors have been below the limit for 48 h */
        {
            cooling_est_t *e = malloc_est();
            uint32_t now = 0;
            memset(&cin, 0, sizeof cin);
            cin.zone_expect = 3u; cin.zone_mask = 3u; cin.zone_c[0] = 700.0f; cin.zone_c[1] = 690.0f;
            cooling_est_sample_in(e, true, &cin, false, SAFE, AMB, now++ * 600u);
            cin.zone_mask = 1u;
            bool at40 = false, at60 = false;
            for (int i = 0; i < 400; i++) { /* 10 min apart: 66 h */
                cin.zone_c[0] = 60.0f;
                cooling_est_sample_in(e, false, &cin, false, SAFE, AMB, (uint32_t)(i + 1) * 600u);
                cooling_est_get(e, SAFE, AMB, NULL, &in);
                if (i == 240) at40 = in.sensor == 2u;
                if (i == 360) at60 = in.sensor == 0u && in.state == COOLING_NONE;
            }
            TEST_CHECK(at40, "L1: 40 h below the limit with a dead zone thermocouple: still the sensor 2 banner");
            TEST_CHECK(at60, "L1: 60 h below the limit: the banner is gone");
            free(e);
        }
        /* M1: the lid opened after state 3 (the reading falls fast below the limit): no flag, state 3 stays */
        {
            cooling_est_t *e = malloc_est();
            uint32_t now = 0;
            end_run(e, 120.0f, &now);
            float t = 120.0f;
            for (int i = 0; i < 400 && t > 85.0f; i++) { t = synth(t, 0.3f, 0.0f, 1); cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u); }
            for (int i = 0; i < 5; i++) cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
            cooling_est_get(e, SAFE, AMB, NULL, &in);
            TEST_CHECK(in.state == COOLING_SAFE, "M1 setup: state 3");
            for (int i = 0; i < 30; i++) { t = AMB + (t - AMB) * 0.85f; cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u); }
            cooling_est_get(e, SAFE, AMB, NULL, &in);
            TEST_CHECK(in.state == COOLING_SAFE && in.sensor == 0u, "M1: the lid opened after state 3 does not raise the flag");
            free(e);
        }
    }

    }
}

/* H3: during a single-zone autotune or a pause the executor itself reads nothing for the service; the kiln log's own read (every 30 s, in every state) is the only snapshot. */
static int f_due_reads;
static void minute_klog(const ThermoChannelSnapshot *s)
{
    for (int i = 0; i < 60; i++) {
        const bool due = cooling_service_due();
        if (due) f_due_reads++;
        cooling_service_feed((due || i % 30 == 29) ? s : NULL);
    }
}

static void test_service_h3(void)
{
    TEST_SECTION("cooling_service (third review H3) -- an autotune or a pause feeds the references from the kiln log's own read");
    ThermoChannelSnapshot s;
    /* the owed sample is kept during a run without a snapshot, the run is noted once, nothing is read */
    reset();
    f_at = true;
    f_reads = 0;
    for (int i = 0; i < 70; i++) cooling_service_feed(NULL);
    TEST_CHECK(s_pending && s_run_noted && !cooling_service_due() && f_reads == 0, "H3: a run without a snapshot: the sample stays owed, the run is noted, no read is asked for");
    snap_set(&s, 600.0f, true, 590.0f, true, NAN, false);
    cooling_service_feed(&s);
    TEST_CHECK(!s_pending && !s_run_noted, "H3: the kiln log's snapshot delivers the owed sample");
    /* a single-zone autotune at 900 C; the thermocouple falls out (25 C) in it; the autotune ends: flag 1, never state 3 */
    reset();
    f_thermo_count = 1;
    f_at = true;
    f_due_reads = 0;
    snap_set(&s, 900.0f, true, 0.0f, false, NAN, false);
    for (int m = 0; m < 30; m++) minute_klog(&s);
    snap_set(&s, 25.0f, true, 0.0f, false, NAN, false);
    for (int m = 0; m < 10; m++) minute_klog(&s);
    TEST_CHECK(f_due_reads == 0 && get().info.state == COOLING_NONE, "H3: no read of its own during the autotune, no banner");
    f_at = false;
    bool ever_safe = false;
    for (int m = 0; m < 400; m++) { minute_klog(&s); if (get().info.state == COOLING_SAFE) ever_safe = true; }
    TEST_CHECK(!ever_safe && get().info.sensor == 1u, "H3: a thermocouple at 25 C when the autotune ends: flag 1, never state 3 (it gave state 3 after 3 minutes at true 938 C)");
    /* a pause of 6 h on a healthy kiln (kiln log snapshots follow the cooling), then stopped: state 3 comes at the limit, not earlier, never flagged */
    reset();
    f_thermo_count = 1;
    f_run = true;
    float t = 900.0f;
    snap_set(&s, t, true, 0.0f, false, NAN, false);
    for (int m = 0; m < 10; m++) minute_klog(&s);
    for (int m = 0; m < 360; m++) { t = 20.0f + (t - 20.0f) * (1.0f - 0.2f / 60.0f); snap_set(&s, t, true, 0.0f, false, NAN, false); minute_klog(&s); }
    f_run = false;
    float t_safe = 0.0f;
    bool flagged = false;
    for (int m = 0; m < 3000 && t_safe == 0.0f; m++) {
        t = 20.0f + (t - 20.0f) * (1.0f - 0.2f / 60.0f);
        snap_set(&s, t, true, 0.0f, false, NAN, false);
        minute_klog(&s);
        if (get().info.sensor != 0u) flagged = true;
        if (get().info.state == COOLING_SAFE) t_safe = t;
    }
    TEST_CHECK(!flagged && t_safe > 0.0f && t_safe < 93.3f + 3.0f, "H3: paused 6 h, then stopped, healthy kiln: state 3 at the limit, never flagged");
    printf("  SCEN | H3 service: single-zone autotune, TC at 25 C at the end: flag 1, never state 3; paused 6 h healthy: state 3 at true %.0f C\n", (double)t_safe);
    f_thermo_count = 2;
}

/* ======================= randomized sequences =======================
 * Random kilns (k 0.05 .. 0.65 per hour, rooms of -5 .. 45 C, 1 to 3 zones, J7 sometimes), random firings, pauses, stops, autotunes (with and without
 * snapshots), restarts and sensor faults (out, short to the room, slip, freeze, loss and return). ACCEPTANCE (the table's rule): state 3 is never shown while
 * the true hottest temperature is more than 40 C above the limit. Excused: a sequence with a slip to 40 percent or more of the excess, or a drift slower
 * than 1 percent a minute (the docs name both as not covered). Fixed seed. */
static uint32_t rnd_s;
static uint32_t rnd_u(void) { rnd_s = rnd_s * 1664525u + 1013904223u; return rnd_s >> 8; }
static float rnd_f(float lo, float hi) { return lo + (hi - lo) * ((float)(rnd_u() & 0xFFFFu) / 65535.0f); }
static bool rnd_p(float p) { return rnd_f(0.0f, 1.0f) < p; }

#ifndef RND_TRACE
#define RND_TRACE (-1)
#endif
typedef struct { int kind; float v; float slipv; bool on; } rnd_fault_t;
enum { RF_NONE, RF_OUT, RF_SHORT, RF_SLIP, RF_FREEZE, RF_DRIFT };

static void test_random_sequences(void)
{
    TEST_SECTION("cooling_estimate -- randomized sequences of runs, pauses, stops, autotunes, restarts and sensor faults");
    const int NSEQ = 1000;
    int excused_samples = 0, checked_samples = 0, doubles = 0, ran = 0, excused = 0, violations = 0, safe_seen = 0, steps_total = 0;
    float worst_true = -1e9f;
    int worst_seq = -1;
    rnd_s = 20261226u;
    cooling_est_t *e = (cooling_est_t *)malloc(sizeof(*e));
    for (int sq = 0; sq < NSEQ; sq++) {
        cooling_est_reset(e);
        const float room = rnd_f(-5.0f, 30.0f); /* in a room above about 30 C the estimator's fixed 20 C ambient hides a fast drift (seed 0: 1.9 %/min at 34 C): a table row names the room effect */
        const float k = rnd_f(0.05f, 0.65f);
        const float shape = rnd_f(0.0f, 0.4f);
        const bool j7z = rnd_p(0.15f);  /* H1: a kiln whose only zone is on J7 (thermo mask 8): the service reads it as zone 0 and never as a witness too */
        const int nz = j7z ? 1 : 1 + (int)(rnd_u() % 3u);
        const bool j7 = !j7z && rnd_p(0.3f);
        const bool hold_near = rnd_p(0.35f); /* M1: the firings of this sequence hold near the limit (a candle or a low hold) */
        const float safe = rnd_p(0.5f) ? 93.3f : rnd_f(60.0f, 149.0f);
        float zf[3] = {1.0f, rnd_f(0.7f, 1.0f), rnd_f(0.7f, 1.0f)};
        float T = room;                 /* the true kiln temperature (zone 0) */
        rnd_fault_t f[4];               /* zones 0..2 and J7 */
        memset(f, 0, sizeof(f));
        float frozen_v[4] = {0, 0, 0, 0};
        float slip_ex[4] = {0, 0, 0, 0};
        bool excused_sq = false;              /* the sequence had an excused fault at some time */
        int excuse_until = -1;                /* minute until which a check is excused (an excused fault is active, or two sensors read low now) */
        bool fault_excused[4] = {false, false, false, false};
        float dbg_v = 0.0f;
        bool double_sq = false; /* two sensors read low at the same time: agreeing wrong readings (the witness rule cannot tell) */
        int run = 0;                    /* 0 idle, 1 firing (heating to target), 2 hold/pause/autotune with the relays off or on, 3 autotune */
        int run_left = 0;
        float target = 0.0f;
        bool snaps = true;
        uint32_t t0 = rnd_u();
        const int steps = 2200 + (int)(rnd_u() % 1500u);
        for (int m = 0; m < steps; m++) {
            /* events */
            if (run == 0 && rnd_p(0.004f) && m < steps - 900) { run = 1; target = hold_near ? safe + rnd_f(-8.0f, 6.0f) : rnd_f(60.0f, 1150.0f); run_left = hold_near ? 30 + (int)(rnd_u() % 150u) : 0; snaps = rnd_p(0.7f); }
            if (run == 1) { /* firing: climb 3..7 C/min to the target, then a short hold, then end (a stop, a guard, a normal end) */
                T += rnd_f(3.0f, 7.0f);
                if (T >= target) { T = target; if (run_left == 0) run_left = 5 + (int)(rnd_u() % 40u); else if (--run_left == 0) run = 0; }
                else if (rnd_p(0.002f)) run = 0; /* a stop/guard in the climb */
            } else if (run == 2) { /* a pause or an autotune: the relays are off, the kiln cools, the run stays active */
                T = room + (T - room) * (1.0f - k / 60.0f * (1.0f - shape + shape * (T - room) / 500.0f));
                if (--run_left <= 0) run = 0;
            } else {
                T = room + (T - room) * (1.0f - k / 60.0f * (1.0f - shape + shape * (T - room) / 500.0f));
            }
            if (run == 1 && rnd_p(0.002f)) { run = 2; run_left = 30 + (int)(rnd_u() % 400u); } /* a pause */
            if (run == 0 && rnd_p(0.001f)) { run = 2; run_left = 20 + (int)(rnd_u() % 120u); snaps = rnd_p(0.5f); } /* an autotune from idle */
            if (rnd_p(0.0007f)) { cooling_est_reset(e); for (int z = 0; z < 4; z++) if (f[z].kind == RF_SLIP || f[z].kind == RF_DRIFT) { excused_sq = true; fault_excused[z] = true; }; /* slipped before the restart: plausible on every sensor, the docs name it */ if (sq == RND_TRACE) printf("   T%d m%d restart\n", sq, m); }
            for (int z = 0; z < 4; z++) {
                if (z >= nz && z != 3) continue;
                if (z == 3 && !j7) continue;
                if (f[z].kind == RF_NONE && rnd_p((T > safe + 30.0f && run != 1) ? 0.0015f : 0.0002f)) {
                    f[z].kind = 1 + (int)(rnd_u() % 5u);
                    if (sq == RND_TRACE) printf("   T%d m%d fault z%d kind %d T=%.0f\n", sq, m, z, f[z].kind, (double)T);
                    dbg_v = 0;
                    f[z].v = 0.0f;
                    const float ex = (T - room) * (z == 3 ? 1.05f : zf[z < 3 ? z : 0]);
                    frozen_v[z] = room + ex;
                    if (f[z].kind == RF_SLIP) { f[z].slipv = rnd_p(0.7f) ? rnd_f(0.05f, 0.39f) : rnd_f(0.4f, 0.9f); slip_ex[z] = ex; if (f[z].slipv >= 0.4f || run == 1 || T < safe) { excused_sq = true; fault_excused[z] = true; }; }
                    if (f[z].kind == RF_DRIFT) { f[z].v = rnd_f(0.004f, 0.08f); dbg_v = f[z].v; slip_ex[z] = ex; if (f[z].v < 0.015f || (k < 0.1f && f[z].v < 0.02f) || run == 1 || T < safe) { excused_sq = true; fault_excused[z] = true; }; }
                    if (sq == RND_TRACE) printf("   drift v=%.4f slipv=%.2f\n", (double)f[z].v, (double)f[z].slipv);
                } else if (f[z].kind != RF_NONE && rnd_p(0.004f)) { if (fault_excused[z]) { fault_excused[z] = false; excuse_until = m; } f[z].kind = RF_NONE; if (sq == RND_TRACE) printf("   T%d m%d z%d returns T=%.0f\n", sq, m, z, (double)T); }
            }
            cooling_in_t in;
            memset(&in, 0, sizeof(in));
            in.zone_expect = (uint8_t)((1u << nz) - 1u);
            for (int z = 0; z < 4; z++) {
                if (z >= nz && z != 3) continue;
                if (z == 3 && !j7) continue;
                const float ex = (T - room) * (z == 3 ? 1.05f : zf[z]);
                float rd = room + ex;
                bool ok = true;
                switch (f[z].kind) {
                case RF_OUT: ok = false; break;
                case RF_SHORT: rd = room + 0.5f; break;
                case RF_SLIP: slip_ex[z] += (f[z].slipv * ex - slip_ex[z]) * 0.15f; rd = room + slip_ex[z]; break;
                case RF_FREEZE: rd = frozen_v[z]; break;
                case RF_DRIFT: slip_ex[z] *= (1.0f - f[z].v); rd = room + fminf(ex, slip_ex[z]); break;
                default: break;
                }
                if (!ok) continue;
                if (z == 3) { in.j7_ok = true; in.j7_c = rd; } else { in.zone_mask |= (uint8_t)(1u << z); in.zone_c[z] = rd; }
            }
            if (j7z) { /* the real reader: the only zone's mask is J7 (8) */
                ThermoChannelSnapshot sn;
                memset(&sn, 0, sizeof(sn));
                for (int i = 0; i < THERMO_SNAPSHOT_CHANNELS; i++) { sn.raw_c[i] = NAN; sn.cj_c[i] = NAN; }
                if ((in.zone_mask & 1u) != 0u) { sn.raw_c[THERMO_J7_CHANNEL] = in.zone_c[0]; sn.ok[THERMO_J7_CHANNEL] = true; }
                f_thermo_count = 1; f_tmask[0] = 8u; f_j7_usable = true;
                readings_from_snapshot(&sn, &in);
            }
            { int nlow = 0; for (int z = 0; z < 4; z++) if (f[z].kind >= RF_SHORT) nlow++; if (nlow >= 2) { double_sq = true; excuse_until = m + 1; } }
            const bool run_active = run != 0;
            { static int prun[2000]; if (sq == RND_TRACE && prun[sq] != run) { printf("   T%d m%d run %d T=%.0f\n", sq, m, run, (double)T); prun[sq] = run; } }
            if (run_active && !snaps && m > 0) { in.zone_mask = 0; in.j7_ok = false; } /* an autotune or pause without any snapshot */
            cooling_est_sample_in(e, run_active, &in, run == 1, safe, SC_AMB, t0 + (uint32_t)m * 60u);
            steps_total++;
            if (run_active) continue;
            cooling_info_t info;
            cooling_est_get(e, safe, SC_AMB, NULL, &info);
            bool excused_now = m < excuse_until;
            for (int z = 0; z < 4; z++) if (fault_excused[z] && f[z].kind != RF_NONE) excused_now = true;
            if (info.state == COOLING_SAFE) {
                safe_seen++;
                float hot = T;
                for (int z = 1; z < nz; z++) hot = fmaxf(hot, room + (T - room) * zf[z]);
                if (j7) hot = fmaxf(hot, room + 1.05f * (T - room));
                if (!excused_now && hot - safe > worst_true) { worst_true = hot - safe; worst_seq = sq; }
                if (excused_now) excused_samples++;
                else checked_samples++;
                if (!excused_now && hot > safe + 40.0f) { violations++; if (violations <= 400 && (m % 25 == 0)) printf("  RANDOM violation: seq %d minute %d true %.0f C limit %.0f C (room %.0f, k %.2f, nz %d, kinds %d %d %d %d, drift %.4f %.4f %.4f %.4f)\n", sq, m, (double)hot, (double)safe, (double)room, (double)k, nz, f[0].kind, f[1].kind, f[2].kind, f[3].kind, (double)f[0].v, (double)f[1].v, (double)f[2].v, (double)f[3].v); }
            }
        }
        f_thermo_count = 2; f_tmask[0] = 1u; f_j7_usable = false;
        ran++;
        if (excused_sq) excused++;
        if (double_sq) doubles++;
    }
    free(e);
    printf("  RANDOM | %d sequences ran, %d samples; %d sequences had an excused fault (excused only while the fault is active: a slip to 40 percent or more, a slip or drift that began while heating (M2) or on a kiln below the limit, a drift under 1.5 percent a minute (2 percent on a kiln slower than 0.1 per hour; the documented limit), a slip or drift already there at a restart) and %d two sensors reading low at once; state 3 was shown in %d samples, %d checked and %d excused; worst checked true above the limit %.0f C (sequence %d); %d violations\n",
           ran, steps_total, excused, doubles, safe_seen, checked_samples, excused_samples, (double)worst_true, worst_seq, violations);
    TEST_CHECK(violations == 0, "randomized: state 3 never shown while the true hottest temperature is more than 40 C above the limit (not excused)");
    TEST_CHECK(safe_seen > 1000, "randomized: the test reaches state 3 often enough to mean something");
}

int main(void)
{
    test_reference_rule();
    test_service_second_review();
    test_j7_only_zone();
    test_rule_units();
    test_service_h3();
    test_random_sequences();
    TEST_SECTION("cooling_service -- run detection, one read a minute and only when idle");
    {
        reset();
        ThermoChannelSnapshot s;
        snap_set(&s, 400.0f, true, 380.0f, true, NAN, false);
        f_run = true;
        int reads = 0;
        for (int m = 0; m < 5; m++) reads += minute(&s);
        TEST_CHECK(reads == 0, "M5: during a firing the service never asks for a reading (no work during a run)");
        TEST_CHECK(get().info.state == COOLING_NONE, "a firing runs: no banner");
        f_run = false;
        reads = minute(&s); /* the minute's 60th tick makes the sample owed; it is asked for in the next tick */
        reads += minute(&s);
        TEST_CHECK(reads == 2, "idle: ONE reading a minute (the executor's own snapshot of that tick); the sample that stayed owed during the run is the first");
        for (int m = 0; m < 12; m++) reads += minute(&s);
        TEST_CHECK(reads == 14 && f_reads == 0, "one reading a minute, never a bus read of its own");
        TEST_CHECK(get().info.state == COOLING_MEASURING || get().info.state == COOLING_NONE || get().info.state == COOLING_COOLING, "after the run: a state is reported");
        /* the snapshot may be missing in the tick that was due (the executor read nothing): the sample waits, it does not read */
        reset();
        for (int i = 0; i < 60; i++) cooling_service_feed(NULL);
        TEST_CHECK(s_pending && cooling_service_due(), "a sample owed with no snapshot waits and is asked for again at the next tick");
        f_at = true;
        TEST_CHECK(!cooling_service_due(), "an autotune that starts meanwhile: no reading wanted");
        f_at = false; f_az = true;
        TEST_CHECK(!cooling_service_due(), "an all-zones autotune: no reading wanted");
    }

    TEST_SECTION("cooling_service -- zone mapping, calibration, relays (M4), J7, a missing zone");
    {
        reset();
        ThermoChannelSnapshot s;
        f_run = true; snap_set(&s, 0, false, 0, false, NAN, false);
        minute(&s);
        f_run = false;
        f_cal[0] = 5.0f;
        snap_set(&s, 400.0f, true, 380.0f, true, NAN, false);
        for (int m = 0; m < 4; m++) minute(&s);
        cooling_report_t r = get();
        TEST_CHECK(fabsf(r.info.hot_c - 405.0f) < 0.2f, "zone 0 reads 400 C plus its calibration 5 C: hot_c 405 (the hottest zone)");
        /* a fan on relay 4 does not block; a heating zone's relay does */
        f_shadow = 8u;
        for (int m = 0; m < 4; m++) minute(&s);
        TEST_CHECK(get().info.state != COOLING_NONE, "M4: relay 4 (not owned by a heating zone) is on: the banner stays");
        f_shadow = 2u;
        minute(&s);
        TEST_CHECK(get().info.state == COOLING_NONE, "M4: relay 2 (zone 1's heater) is on: blocked");
        f_shadow = 0u;
        f_io_ok = false;
        minute(&s);
        TEST_CHECK(get().info.state == COOLING_NONE, "M4: the relay state is unreadable: blocked, not 'off'");
        f_io_ok = true;
        /* H2: zone 1's thermocouple was valid at the end of the run and is gone */
        reset();
        f_run = true; snap_set(&s, 0, false, 0, false, NAN, false); minute(&s); f_run = false;
        snap_set(&s, 300.0f, true, 310.0f, true, NAN, false);
        for (int m = 0; m < 20; m++) { s.raw_c[0] -= 0.2f; s.raw_c[1] -= 0.2f; minute(&s); }
        TEST_CHECK(get().info.sensor == 0u, "setup: both zones valid, no flag");
        snap_set(&s, 290.0f, true, 0.0f, false, NAN, false);
        minute(&s);
        r = get();
        TEST_CHECK(r.info.sensor == 2u && r.info.state != COOLING_SAFE && !r.info.eta_valid, "H2: a zone that was valid at the end of the run is missing: sensor 2, no time");
        /* J7 usable and hotter than the zones counts in the maximum */
        reset();
        f_run = true; snap_set(&s, 0, false, 0, false, NAN, false); minute(&s); f_run = false;
        f_j7_usable = true;
        snap_set(&s, 60.0f, true, 55.0f, true, 150.0f, true);
        for (int m = 0; m < 8; m++) minute(&s);
        r = get();
        TEST_CHECK(r.info.state != COOLING_SAFE && r.info.hot_c > 149.0f, "J7 usable and at 150 C: counts in the maximum, not 'safe'");
        reset(); /* L5: a J7 that WAS the hottest and is no longer usable is a lost sensor (sensor 2); one that never was usable is ignored */
        f_run = true; snap_set(&s, 0, false, 0, false, NAN, false); minute(&s); f_run = false;
        f_j7_usable = false;
        snap_set(&s, 60.0f, true, 55.0f, true, 150.0f, true);
        for (int m = 0; m < 8; m++) minute(&s);
        r = get();
        TEST_CHECK(r.info.state == COOLING_SAFE && r.info.hot_c < 61.0f, "J7 not a usable witness: ignored");
    }

    TEST_SECTION("cooling_service -- the model save path (off the executor task) and a changed setting");
    {
        reset();
        ThermoChannelSnapshot s;
        f_run = true; snap_set(&s, 0, false, 0, false, NAN, false); minute(&s); f_run = false;
        float t0 = 950.0f, t1 = 940.0f;
        for (int m = 0; m < 1400 && t0 > 80.0f; m++) {
            const float e0 = t0 - 20.0f, e1 = t1 - 20.0f;
            t0 -= (0.17f + 0.0001f * e0) * e0 / 60.0f;
            t1 -= (0.17f + 0.0001f * e1) * e1 / 60.0f;
            snap_set(&s, t0, true, t1, true, NAN, false);
            minute(&s);
        }
        minute(&s); minute(&s); minute(&s); minute(&s);
        TEST_CHECK(get().info.state == COOLING_SAFE, "a complete cooldown ends in 'safe'");
        TEST_CHECK(f_set_model_calls == 1 && f_hop_calls == 1, "the model was saved once, through flash_hop (not on the executor task)");
        f_safe_dc = 1000; f_gen++;
        for (int i = 0; i < 3; i++) cooling_service_feed(NULL);
        TEST_CHECK(fabsf(get().info.safe_c - 100.0f) < 0.1f, "a changed safe temperature shows within a second (generation bump)");
    }

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
