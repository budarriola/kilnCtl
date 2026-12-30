// sim_tc_ridethrough -- MEASURE-ONLY study (owner decision 70 refinement: "never abort a running firing while at least one
// thermocouple can continue"). NOT in the check suite: the whole file is compiled out unless SIM_TC_RIDETHROUGH_STUDY is defined, and
// build_host_tests.ps1 only adds the executable when KILN_TC_RIDETHROUGH_STUDY=1 is set (then: -Only tc_ridethrough).
// It changes no firmware behaviour.
//
// Question: one zone TC has a hard fault (OPEN / range / MAX31856 fault / SPI / NaN / stale) while the other zones keep a working TC.
// Today thermal_guard guard "sensor invalid" trips after 3 bad reads and escalate_guard_trip() faults the WHOLE run. What should the
// faulted zone's heat do instead, so the firing can finish?
//   TODAY  the current behaviour: whole firing aborted ~3 ticks after the fault (all heat off).
//   C      faulted zone's heat forced OFF for the rest of the firing, the others stay on schedule.
//   B      faulted zone mirrors the nearest working neighbour's duty x clamp(u_ff_f/u_ff_nb at the setpoint, 0.5..1.5), capped at 1.
//   B2     as B with the scale capped at 1.0 (never more duty than the neighbour).
//   B0     as B with ratio 1 (no persisted model).
//   A      faulted zone runs its own PID on the nearest working neighbour's reading.
// Plant: the S1 big-kiln presets (sim_kiln_preset_by_name big_coupling_weak / big_coupling_strong, 3 zones, three-node, EXCHANGE
// coupling), the same plant, FF table, PID gains and cone scoring as sim_witness.c (copied helpers, same equivalent-cone scale).
// Controller loop is the sim_witness.c lean loop (continuous duty, no relay window; dt 2 s), the real pid.c, the real
// thermal_guard.c on every WORKING zone (guards 1-5, 7; guard 8 cross-zone off as in the S4 mirror), real heatwork_estimator.c.
// Scoring is on the TRUE sensor reading of every zone (the faulted zone's TC keeps reading in the plant; the controller just
// does not see it). Env: KILN_TCR_ONLY=<substring of profile name> ; KILN_TCR_CSV=<path> writes every run.
#if defined(SIM_TC_RIDETHROUGH_STUDY) || defined(SIM_TC_RIDETHROUGH_GATE)

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim_plant.h"
#include "sim_kiln_presets.h"
#include "../drivers/control/pid.h"
#include "../drivers/control/cone_table.h"
#include "../drivers/control/heatwork_estimator.h"
#include "../drivers/control/heatwork_kinetics_table.h"
#include "../drivers/control/thermal_guard.h"
#include "../drivers/control/heater_output.h"
#include "../drivers/control/ridethru_window.h"

#define NZ 3
#define DT_S 2.0f
#define CONE_BAND 0.35
#define S2_MARGIN_C 75.0
#define ABS_MAX_C 1300.0

// ---------------------------------------------------------------- cone scale (copied from sim_witness.c) ----
static int cone_idx(const char *label)
{
    for (int i = 0; i < cone_table_count(); i++)
        if (strcmp(cone_table_get(i)->cone_label, label) == 0) return i;
    return -1;
}
static double model_k_h(int cone, double temp_c)
{
    if (temp_c < HEATWORK_MIN_TEMP_C) return 0.0;
    return exp(HEATWORK_KINETICS[cone].ln_a_per_hr - HEATWORK_KINETICS[cone].e_j_mol / (HEATWORK_R_J_MOL_K * (temp_c + HEATWORK_C_TO_K)));
}
static double ramp_f(int cone, double rate, double t_end_c)
{
    double f = 0.0, t = 400.0;
    for (; t + 0.25 <= t_end_c; t += 0.25) f += model_k_h(cone, t + 0.125) * 0.25 / rate;
    if (t < t_end_c) f += model_k_h(cone, 0.5 * (t + t_end_c)) * (t_end_c - t) / rate;
    return f;
}
static double chart_temp(int cone, double rate)
{
    double f = 0.0, t = 400.0;
    while (t < 1700.0) {
        const double df = model_k_h(cone, t + 0.125) * 0.25 / rate;
        if (f + df >= 1.0) return t + 0.25 * (1.0 - f) / df;
        f += df;
        t += 0.25;
    }
    return t;
}
static double temp_for_f(int cone, double rate, double f)
{
    double lo = 400.0, hi = 1700.0;
    for (int i = 0; i < 40; i++) {
        const double m = 0.5 * (lo + hi);
        if (ramp_f(cone, rate, m) < f) lo = m; else hi = m;
    }
    return 0.5 * (lo + hi);
}
extern int witness_neighbour_cone(int idx, int dir);
static double cone_offset(int fire, double rate, double f)
{
    if (!(f > 0.0)) return -9.0;
    if (ramp_f(fire, rate, 1700.0) < f) return 9.0;
    const double te = temp_for_f(fire, rate, f);
    const double t0 = chart_temp(fire, rate);
    double o;
    if (te >= t0) {
        const int n = witness_neighbour_cone(fire, +1);
        o = n < 0 ? 9.0 : (te - t0) / (chart_temp(n, rate) - t0);
    } else {
        const int n = witness_neighbour_cone(fire, -1);
        o = n < 0 ? -9.0 : (te - t0) / (t0 - chart_temp(n, rate));
    }
    return o < -9.0 ? -9.0 : (o > 9.0 ? 9.0 : o);
}

// ---------------------------------------------------------------- plant, FF ----
static bool hold_duties(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *st, double target, float duty[NZ])
{
    for (int i = 0; i < NZ; i++) duty[i] = 0.7f;
    for (int outer = 0; outer < 4; outer++) {
        for (int z = 0; z < NZ; z++) {
            float lo = 0.0f, hi = 1.0f;
            for (int it = 0; it < 14; it++) {
                duty[z] = 0.5f * (lo + hi);
                float rd[NZ];
                if (!sim_kiln_steady_state(cfg, st, duty, NULL, rd)) return false;
                if (rd[z] < (float)target) lo = duty[z]; else hi = duty[z];
            }
            duty[z] = 0.5f * (lo + hi);
        }
    }
    return true;
}
#define FF_N 14
typedef struct {
    sim_kiln_cfg_t cfg;
    float ff[NZ][FF_N]; // steady hold duty per zone at reading 100*k C (the persisted model of THIS plant, incl. the power scale)
} plant_t;
static bool plant_build(plant_t *p, const char *preset, int fz, float power_scale)
{
    memset(p, 0, sizeof *p);
    if (!strcmp(preset, "owner_real")) { /* the owner kiln scaled to the real one: about 6 to 7 C/min at full power from cold (the stock owner preset is about 3x faster): 3x the capacity */
        sim_kiln_owner_params_t op;
        sim_kiln_owner_params_default(&op);
        op.c_tot_j_per_c *= 3.0f;
        if (!sim_kiln_preset_owner(&op, &p->cfg)) return false;
    } else if (!sim_kiln_preset_by_name(preset, &p->cfg)) return false;
    p->cfg.zone[fz].plant.heater_power_w *= power_scale;
    sim_kiln_state_t st;
    sim_kiln_cfg_t tmp = p->cfg;
    sim_kiln_reset(&st, &tmp);
    for (int k = 1; k < FF_N; k++) {
        float d[NZ];
        if (!hold_duties(&tmp, &st, 100.0 * k, d)) for (int i = 0; i < NZ; i++) d[i] = 0.5f;
        for (int i = 0; i < NZ; i++) p->ff[i][k] = d[i];
    }
    return true;
}
static float ff_hold(const plant_t *p, int z, double sp)
{
    if (sp <= 0.0) return 0.0f;
    const int k = (int)(sp / 100.0);
    if (k >= FF_N - 1) return p->ff[z][FF_N - 1];
    const double f = sp / 100.0 - k;
    return (float)(p->ff[z][k] * (1.0 - f) + p->ff[z][k + 1] * f);
}
static float ff_climb(const plant_t *p, int z, double rate_c_hr)
{
    const sim_plant_cfg_t *pc = &p->cfg.zone[z].plant;
    const double cl = (double)pc->c_l_j_per_c * (pc->load_mass_mult > 0.0f ? pc->load_mass_mult : 1.0f) + (double)pc->c_l_fixed_j_per_c;
    return (float)(((double)pc->c_e_j_per_c + cl) * (rate_c_hr / 3600.0) / (double)pc->heater_power_w);
}

// ---------------------------------------------------------------- profiles ----
typedef struct {
    const char *name;
    const char *cone;
    int nseg;
    float rate[6], target[6];
    float hold_min;
    float finish_rate;
} profile_t;
// Stock Bartlett table (profiles_builtin_table.inc) with a 10 min hold added to the last segment (the stock entries have dwell 0).
static const profile_t k_prof[] = {
    {"cone6_BRTF6", "6", 2, {316, 111}, {1083, 1222}, 10, 111},
    {"cone04_BTFB04", "04", 5, {66, 166, 83, 100, 60}, {121, 537, 593, 923, 1062}, 10, 60},
};
typedef enum { T_RAMP1, T_RAMP2, T_NEAR_PEAK, T_HOLD, T_N } timing_t;
static const char *k_timing_name[T_N] = {"ramp1", "ramp2", "nearpeak", "hold"};
static double timing_sp(const profile_t *P, timing_t t)
{
    const double peak = P->target[P->nseg - 1];
    switch (t) {
    case T_RAMP1: return 300.0;
    case T_RAMP2: return 0.75 * peak;
    case T_NEAR_PEAK: return peak - 25.0;
    default: return peak;
    }
}

typedef enum { O_NONE, O_TODAY, O_C, O_B, O_B2, O_B0, O_A, O_BR, O_BW, O_N } opt_t;
// O_BR: option B with the faulted zone rendered through the real 60 s relay window (rtct control); O_BW: the same plus the rtct forced CT window and payback.
static const char *k_opt_name[O_N] = {"none", "today", "C", "B", "B2", "B0", "A", "BR", "BW"};

typedef struct {
    const profile_t *P;
    const char *preset;
    float power_scale;   // on the faulted zone (zone fz)
    int fz;              // first faulted zone
    int nfault;          // 1: just fz; 2: fz and the one below it (last working zone = top)
    timing_t timing;
    opt_t opt;
    float recover_after_s; // <0 permanent
    bool bumpless_recover;
    float stagger_s;       // fault start delay per extra faulted zone (scenario: all lost)
    bool all_lost;         // study of the last-TC-lost rule: every zone faults, staggered
    bool weld;             // rtct: the faulted zone's relay is welded from the fault on (BR/BW only)
} run_t;

typedef struct {
    bool completed, aborted;
    double abort_sp, abort_t_s, abort_delay_ticks;
    double fz_over_c, fz_under_hold_c, fz_under_max_c, fz_max_c, fz_over_smooth_c;
    double cone[NZ];       // equivalent-cone offset per zone at the end of the hold
    int trips_working, first_trip_reason;
    bool s1_work, s1_j7, s2_work, s2_j7, fz_beyond_s2;
    double recover_duty_jump, recover_post_err_c;
    double t_end_s;
    double peak;
    double tmax[NZ];       // rtct: true peak temperature per zone
    double owed_end, win_s; int win_n; // rtct: debt left at the end, hold seconds, windows opened
    double det_t, det_d, fault_t; // rtct: CT-path detection time (-1 none), the copied duty then, the fault time
} res_t;
static float g_tl[100000]; // rtct: true temperature of the faulted zone per tick of the last run

static void thermal_cfg_for(thermal_guard_cfg_t *g)
{
    memset(g, 0, sizeof *g);
    g->max_temp_c = (float)ABS_MAX_C;
}

static bool run_one(const run_t *R, res_t *out)
{
    memset(out, 0, sizeof *out);
    out->det_t = -1.0;
    out->owed_end = 0.0; out->win_s = 0.0; out->win_n = 0;
    const profile_t *P = R->P;
    static plant_t plant;
    // plant cache by (preset, scale, fz)
    static char c_preset[40];
    static float c_scale = -1.0f;
    static int c_fz = -1;
    if (strcmp(c_preset, R->preset) || c_scale != R->power_scale || c_fz != R->fz) {
        if (!plant_build(&plant, R->preset, R->fz, R->power_scale)) return false;
        snprintf(c_preset, sizeof c_preset, "%s", R->preset);
        c_scale = R->power_scale;
        c_fz = R->fz;
    }
    sim_kiln_cfg_t cfg = plant.cfg;
    sim_kiln_state_t ps;
    sim_kiln_reset(&ps, &cfg);

    const int cone = cone_idx(P->cone);
    const double peak = P->target[P->nseg - 1];
    out->peak = peak;
    pid_cfg_t pcfg = {.kp = 0.01f, .ki = 1.0e-5f, .kd = 2.0f, .d_filter_tau_s = 30.0f, .b = 1.0f, .pid_range_c = 100.0f};
    pid_state_t pst[NZ];
    heatwork_state_t hw[NZ];
    thermal_guard_state_t gs[NZ];
    thermal_guard_cfg_t gcfg[NZ];
    for (int z = 0; z < NZ; z++) {
        pid_reset(&pst[z]);
        heatwork_reset(&hw[z]);
        thermal_guard_reset(&gs[z]);
        thermal_cfg_for(&gcfg[z]);
    }
    heater_output_cfg_t hcfg = {.window_ms = 60000u, .min_on_ms = 10000u, .min_off_ms = 2000u};
    heater_output_state_t hst;
    heater_output_reset(&hst);
    ridethru_win_t rwin;
    ridethru_win_reset(&rwin);
    thermal_guard_state_t cgs;
    thermal_guard_reset(&cgs);
    float ct_a = 0.0f;
    double win_hold_s = 0.0;
    bool welded = false;
    float reading[NZ], last_duty[NZ] = {0, 0, 0}, prev_sp_arr[NZ] = {20, 20, 20};
    bool prev_have = false;
    for (int z = 0; z < NZ; z++) reading[z] = 20.0f;

    int seg = 0;
    double sp = 20.0, elapsed_s = 0.0;
    bool dwelling = false;
    const double max_s = 48.0 * 3600.0;
    bool fault_trig = false, recovered = false;
    double fault_t0[NZ];
    bool fault_zone[NZ] = {false, false, false};
    for (int z = 0; z < NZ; z++) fault_t0[z] = -1.0;
    bool is_faulty_zone[NZ] = {false, false, false};
    if (R->opt != O_NONE) {
        if (R->all_lost) for (int z = 0; z < NZ; z++) is_faulty_zone[z] = true;
        else {
            is_faulty_zone[R->fz] = true;
            if (R->nfault == 2) is_faulty_zone[R->fz == 0 ? 1 : R->fz - 1] = true;
        }
    }
    double sm_err = 0.0; // 5 min smoothed (reading - sp) of the faulted zone
    bool sm_init = false;
    double hold_end_err_min = 1e9;
    double err_sum_end = 0.0; int err_n_end = 0;
    double post_rec_max = 0.0;
    double rec_t = -1.0;
    int bad_streak = 0;
    bool done = false;
    bool pico_s2_work_elapsed_ok = false; (void)pico_s2_work_elapsed_ok;
    double s2w_s = 0.0, s2j_s = 0.0;
    int s1w_n = 0, s1j_n = 0;

    double t = 0.0;
    for (; t < max_s && !done; t += DT_S) {
        for (int z = 0; z < NZ; z++) reading[z] = sim_max31856_quantize_tc(sim_kiln_reading_c(&ps, &cfg, z)); // TRUE TC reading of every zone

        // ---- schedule events (fault trigger) ----
        if (R->opt != O_NONE && !fault_trig) {
            bool trig = false;
            if (R->timing == T_HOLD) trig = dwelling && elapsed_s >= 300.0;
            else trig = !dwelling && sp >= timing_sp(P, R->timing);
            if (trig) {
                fault_trig = true;
                int n = 0;
                for (int z = 0; z < NZ; z++)
                    if (is_faulty_zone[z]) { fault_t0[z] = t + (R->all_lost ? (double)(n++) * (double)R->stagger_s : 0.0); }
            }
        }
        for (int z = 0; z < NZ; z++) {
            bool f = fault_t0[z] >= 0.0 && t >= fault_t0[z];
            if (f && R->recover_after_s >= 0.0 && t >= fault_t0[z] + (double)R->recover_after_s) f = false;
            if (fault_zone[z] && !f) { // recovery edge
                if (rec_t < 0.0) rec_t = t;
                recovered = true;
            }
            fault_zone[z] = f;
        }
        int nworking = 0;
        for (int z = 0; z < NZ; z++) nworking += fault_zone[z] ? 0 : 1;
        bool any_faulted = false;
        for (int z = 0; z < NZ; z++) any_faulted |= fault_zone[z];

        // ---- TODAY: guard 6 debounce then whole-firing abort ----
        if (R->opt == O_TODAY && any_faulted) {
            bad_streak++;
            if (bad_streak >= 3) { // thermal_guard.c SENSOR_FAULT_DEBOUNCE_TICKS = 3 -> SENSOR_INVALID, escalate_guard_trip -> GLOBAL
                out->aborted = true;
                out->abort_sp = sp;
                out->abort_t_s = t;
                out->abort_delay_ticks = 3;
                done = true;
                break;
            }
        }
        // ---- last working TC lost: abort (FAULTED) in every option ----
        if (R->opt != O_NONE && R->opt != O_TODAY && nworking == 0) {
            out->aborted = true;
            out->abort_sp = sp;
            out->abort_t_s = t;
            out->abort_delay_ticks = 3;
            done = true;
            break;
        }

        // ---- schedule stepper (lock / arrival use only zones with a working TC) ----
        bool lock_ok = true, arrived = true;
        const double seg_target = P->target[seg];
        for (int z = 0; z < NZ; z++) {
            if (fault_zone[z]) continue;
            if (reading[z] < sp - 25.0) lock_ok = false;
            if (reading[z] < seg_target - 25.0) arrived = false;
        }
        if (!dwelling) {
            if (sp < seg_target) {
                if (lock_ok) { sp += P->rate[seg] * DT_S / 3600.0; if (sp > seg_target) sp = seg_target; }
            } else if (seg < P->nseg - 1) {
                seg++;
            } else if (arrived) {
                dwelling = true;
                elapsed_s = 0.0;
            }
        } else {
            elapsed_s += DT_S;
        }
        if (dwelling && elapsed_s >= (double)P->hold_min * 60.0) { done = true; out->completed = true; break; }

        // ---- control: working zones first ----
        float duty[NZ] = {0, 0, 0};
        float ffu[NZ], ffh[NZ];
        const double rate_now = dwelling ? 0.0 : (double)P->rate[seg];
        for (int z = 0; z < NZ; z++) {
            ffh[z] = ff_hold(&plant, z, sp);
            const float fc = (!dwelling && sp < P->target[seg]) ? ff_climb(&plant, z, rate_now) : 0.0f;
            ffu[z] = ffh[z] + fc;
            if (ffu[z] > 1.0f) ffu[z] = 1.0f;
        }
        for (int z = 0; z < NZ; z++) {
            if (fault_zone[z]) continue;
            if (recovered && fault_t0[z] >= 0.0 && rec_t >= 0.0 && fabs(t - rec_t) < 0.5) { // first tick back on the own TC
                if (R->bumpless_recover) {
                    pid_seed_bumpless(&pst[z], &pcfg, (float)sp, reading[z], last_duty[z], ffu[z], ffh[z]);
                    pid_reseed_derivative(&pst[z], reading[z]);
                }
            }
            duty[z] = pid_update(&pst[z], &pcfg, (float)sp, reading[z], DT_S, ffu[z], ffh[z]);
            if (duty[z] < 0.0f) duty[z] = 0.0f;
            if (duty[z] > 1.0f) duty[z] = 1.0f;
        }
        for (int z = 0; z < NZ; z++) {
            if (!fault_zone[z]) continue;
            int nb = -1, bd = 99;
            for (int k = 0; k < NZ; k++) {
                if (fault_zone[k]) continue;
                const int d = abs(k - z);
                if (d < bd) { bd = d; nb = k; }
            }
            if (nb < 0) { duty[z] = 0.0f; continue; }
            switch (R->opt) {
            case O_C: duty[z] = 0.0f; break;
            case O_B: case O_B2: case O_B0: case O_BR: case O_BW: {
                float ratio = 1.0f;
                if (R->opt != O_B0 && ffu[nb] > 1e-4f) ratio = ffu[z] / ffu[nb];
                if (ratio < 0.5f) ratio = 0.5f;
                if (ratio > 1.5f) ratio = 1.5f;
                if (R->opt == O_B2 && ratio > 1.0f) ratio = 1.0f;
                float d = ratio * duty[nb];
                duty[z] = d > 1.0f ? 1.0f : d;
                break;
            }
            case O_A: {
                float d = pid_update(&pst[z], &pcfg, (float)sp, reading[nb], DT_S, ffu[z], ffh[z]);
                duty[z] = d < 0.0f ? 0.0f : (d > 1.0f ? 1.0f : d);
                break;
            }
            default: duty[z] = 0.0f; break;
            }
            if (R->opt == O_BR || R->opt == O_BW) {
                const float dd = duty[z];
                if (R->weld && z == R->fz) welded = true;
                const float dr = (R->opt == O_BW) ? ridethru_win_render_duty(&rwin, dd) : dd;
                bool relay = heater_output_duty(&hst, &hcfg, dr, (uint32_t)(DT_S * 1000.0f));
                bool hold = false;
                if (R->opt == O_BW) {
                    ridethru_win_in_t wi = {.running = true, .tripped = false, .ct_ok = true, .ct_below = ct_a < 1.5f, /* the production weld threshold floor */ .nat_on = relay, .d = dd, .dt_s = DT_S};
                    wi.window_ms = 60000u; wi.min_on_ms = 10000u; wi.min_off_ms = 2000u;
                    ridethru_win_band(60000u, 10000u, 2000u, &wi.d_min, &wi.d_max);
                    const bool was_open = rwin.left_s > 0.0f;
                    hold = ridethru_win_step(&rwin, &wi);
                    if (hold) out->win_s += DT_S;
                    if (hold && !was_open) out->win_n++;
                    out->owed_end = rwin.owed_s;
                    if (hold) { relay = false; win_hold_s += DT_S; } else win_hold_s = 0.0;
                }
                const bool phys = welded || relay;
                ct_a += ((phys ? 14.0f : 0.0f) - ct_a) * (1.0f - expf(-DT_S / (getenv("KILN_TCR_TAU") ? (float)atof(getenv("KILN_TCR_TAU")) : 10.0f)));
                thermal_guard_input_t ci;
                memset(&ci, 0, sizeof ci);
                ci.measurement_c = NAN; ci.dt_s = DT_S; ci.commanded_duty = dd;
                ci.relay_held_off = (dd > 0.0f && dd * 60.0f < 10.0f) || hold;
                ci.ct_evidence = true; ci.ct_current_a = ct_a; ci.ct_weld_threshold_a = 1.5f;
                if (thermal_guard_ct_tick(&cgs, &ci)) {
                    if (out->det_t < 0.0) { out->det_t = t; out->det_d = dd; }
                    thermal_guard_reset(&cgs);
                }
                duty[z] = phys ? 1.0f : 0.0f;
            }
        }
        // recovery jump metric: duty change on the first tick of a zone back on its own TC
        for (int z = 0; z < NZ; z++) {
            if (fault_t0[z] >= 0.0 && !fault_zone[z] && rec_t >= 0.0 && t >= rec_t && t < rec_t + 0.5) {
                const double j = fabs((double)duty[z] - (double)last_duty[z]);
                if (j > out->recover_duty_jump) out->recover_duty_jump = j;
            }
        }
        // ---- real thermal guards on the WORKING zones (guard 8 cross-zone off, guard 7 off as the S4 mirror) ----
        if (R->opt != O_TODAY) {
            for (int z = 0; z < NZ; z++) {
                if (fault_zone[z]) { thermal_guard_reset(&gs[z]); continue; }
                const float rate_cpm = prev_have ? fabsf((float)sp - prev_sp_arr[z]) * 60.0f / DT_S : 0.0f;
                thermal_guard_cfg_t g = gcfg[z];
                g.sanity_rate_c_per_min = (rate_cpm > 0.0f && rate_cpm < 0.5f) ? rate_cpm : 0.5f;
                g.drift_hysteresis_c = 25.0f;
                g.frozen_window_s = 1.0e9f;
                thermal_guard_input_t in;
                memset(&in, 0, sizeof in);
                in.sensor_ok = true; in.measurement_c = reading[z]; in.setpoint_c = (float)sp;
                in.commanded_duty = duty[z]; in.dt_s = DT_S;
                if (thermal_guard_tick(&gs[z], &g, &in)) {
                    out->trips_working++;
                    if (out->trips_working == 1) out->first_trip_reason = (int)gs[z].reason;
                    thermal_guard_reset(&gs[z]);
                }
                prev_sp_arr[z] = (float)sp;
            }
            prev_have = true;
        } else {
            for (int z = 0; z < NZ; z++) prev_sp_arr[z] = (float)sp;
        }
        for (int z = 0; z < NZ; z++) last_duty[z] = duty[z];

        sim_kiln_step(&ps, &cfg, duty, DT_S);

        // ---- metrics on TRUE readings (next tick's reading = after the step) ----
        float tr[NZ];
        for (int z = 0; z < NZ; z++) tr[z] = sim_kiln_reading_c(&ps, &cfg, z);
        for (int z = 0; z < NZ; z++) { heatwork_accumulate(&hw[z], tr[z], true, DT_S, true); if (tr[z] > out->tmax[z]) out->tmax[z] = tr[z]; }
        { const size_t ti = (size_t)(t / DT_S); if (ti < sizeof g_tl / sizeof g_tl[0]) g_tl[ti] = tr[R->fz]; }
        if (fault_trig && out->fault_t == 0.0) out->fault_t = t;
        const int fz = R->fz;
        if (fault_trig) {
            const double e = (double)tr[fz] - sp;
            if (!sm_init) { sm_err = e; sm_init = true; } else sm_err += (e - sm_err) * (double)DT_S / 300.0;
            if (e > out->fz_over_c) out->fz_over_c = e;
            if (sm_err > out->fz_over_smooth_c) out->fz_over_smooth_c = sm_err;
            if (-e > out->fz_under_max_c) out->fz_under_max_c = -e;
            if (tr[fz] > out->fz_max_c) out->fz_max_c = tr[fz];
            if (dwelling && elapsed_s >= (double)P->hold_min * 60.0 - 300.0) { err_sum_end += e; err_n_end++; }
            if (rec_t >= 0.0 && t >= rec_t && t < rec_t + 1800.0) { if (fabs(e) > post_rec_max) post_rec_max = fabs(e); }
        }
        // ---- Pico view: working-zone TCs only; J7 idealised as the hottest zone's true temperature ----
        {
            double hot_w = -1e9, hot_all = -1e9;
            for (int z = 0; z < NZ; z++) {
                if (tr[z] > hot_all) hot_all = tr[z];
                if (!fault_zone[z] && tr[z] > hot_w) hot_w = tr[z];
            }
            if (hot_w > ABS_MAX_C) { if (++s1w_n >= 3) out->s1_work = true; } else s1w_n = 0;
            if (hot_all > ABS_MAX_C) { if (++s1j_n >= 3) out->s1_j7 = true; } else s1j_n = 0;
            if (hot_w > peak + S2_MARGIN_C) s2w_s += DT_S; else s2w_s = 0.0;
            if (hot_all > peak + S2_MARGIN_C) s2j_s += DT_S; else s2j_s = 0.0;
            if (s2w_s >= 120.0) out->s2_work = true;
            if (s2j_s >= 120.0) out->s2_j7 = true;
        }
    }
    out->t_end_s = t;
    out->recover_post_err_c = post_rec_max;
    out->fz_under_hold_c = err_n_end ? -(err_sum_end / err_n_end) : 0.0; // positive = under at the end of the hold
    out->fz_beyond_s2 = out->fz_max_c > peak + S2_MARGIN_C;
    (void)hold_end_err_min;
    const double fr = (double)P->finish_rate;
    for (int z = 0; z < NZ; z++) out->cone[z] = cone_offset(cone, fr, hw[z].f[cone]);
    return true;
}

// ---------------------------------------------------------------- guard-6 claim check ----
static void check_today_claim(void)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t g;
    thermal_guard_reset(&s);
    thermal_cfg_for(&g);
    g.sanity_rate_c_per_min = 0.5f;
    int n = 0;
    bool trip = false;
    for (int i = 0; i < 20 && !trip; i++) {
        thermal_guard_input_t in;
        memset(&in, 0, sizeof in);
        in.sensor_ok = i < 5;
        in.measurement_c = 500.0f; in.setpoint_c = 500.0f; in.dt_s = 1.0f;
        if (i >= 5) n++;
        trip = thermal_guard_tick(&s, &g, &in);
    }
    printf("CLAIM guard-6: %d consecutive bad reads -> trip=%d reason=%d (SENSOR_INVALID=%d)\n", n, trip, (int)s.reason, (int)THERMAL_GUARD_TRIP_SENSOR_INVALID);
}

// ---------------------------------------------------------------- aggregation ----
typedef struct {
    int n, aborted;
    int fz_over, fz_under, w_over, w_under;         // absolute cone offset beyond +/-0.35
    int dfz_over, dfz_under, dw_over, dw_under;     // delta vs the same case without a fault
    double fz_over_max, fz_over_sum, fz_under_hold_max, fz_cone_min, fz_cone_max, dfz_min, dfz_max;
    int trips, base_trips, s1w, s1j, s2w, s2j, beyond_s2;
    int reasons[12];
} agg_t;
static void agg_add(agg_t *a, const run_t *R, const res_t *r, const res_t *base)
{
    if (a->n == 0) { a->fz_cone_min = 1e9; a->fz_cone_max = -1e9; a->dfz_min = 1e9; a->dfz_max = -1e9; }
    a->n++;
    if (r->aborted) { a->aborted++; return; }
    const int fz = R->fz;
    const double c = r->cone[fz], dc = c - base->cone[fz];
    if (c > CONE_BAND) a->fz_over++;
    if (c < -CONE_BAND) a->fz_under++;
    if (dc > CONE_BAND) a->dfz_over++;
    if (dc < -CONE_BAND) a->dfz_under++;
    for (int z = 0; z < NZ; z++) {
        if (z == fz) continue;
        const double cw = r->cone[z], dcw = cw - base->cone[z];
        if (cw > CONE_BAND) a->w_over++;
        if (cw < -CONE_BAND) a->w_under++;
        if (dcw > CONE_BAND) a->dw_over++;
        if (dcw < -CONE_BAND) a->dw_under++;
    }
    if (r->fz_over_c > a->fz_over_max) a->fz_over_max = r->fz_over_c;
    a->fz_over_sum += r->fz_over_c;
    if (r->fz_under_hold_c > a->fz_under_hold_max) a->fz_under_hold_max = r->fz_under_hold_c;
    if (c < a->fz_cone_min) a->fz_cone_min = c;
    if (c > a->fz_cone_max) a->fz_cone_max = c;
    if (dc < a->dfz_min) a->dfz_min = dc;
    if (dc > a->dfz_max) a->dfz_max = dc;
    a->trips += (r->trips_working > 0 && base->trips_working == 0); a->base_trips += base->trips_working > 0;
    if (r->trips_working > 0 && r->first_trip_reason >= 0 && r->first_trip_reason < 12) a->reasons[r->first_trip_reason]++;
    a->s1w += r->s1_work;
    a->s1j += r->s1_j7;
    a->s2w += r->s2_work;
    a->s2j += r->s2_j7;
    a->beyond_s2 += r->fz_beyond_s2;
}
static void agg_print(const char *label, const agg_t *a)
{
    const int ok = a->n - a->aborted;
    printf("| %-6s | %3d | %3d | %3d/%-3d | %3d/%-3d | %3d/%-3d | %3d/%-3d | %+5.1f | %+5.1f | %+5.2f..%+5.2f | %+5.2f..%+5.2f | %3d | %3d/%-3d | %3d/%-3d | %3d |\n", label, a->n, a->aborted,
           a->fz_over, a->fz_under, a->dfz_over, a->dfz_under, a->w_over, a->w_under, a->dw_over, a->dw_under,
           ok ? a->fz_over_max : 0.0, ok ? a->fz_under_hold_max : 0.0, ok ? a->fz_cone_min : 0.0, ok ? a->fz_cone_max : 0.0, ok ? a->dfz_min : 0.0,
           ok ? a->dfz_max : 0.0, a->trips, a->s1w, a->s1j, a->s2w, a->s2j, a->beyond_s2);
}

static const char *k_pre[] = {"big_coupling_weak", "big_coupling_strong"};
static const float k_pwr[] = {0.8f, 1.0f, 1.2f};

#ifdef SIM_TC_RIDETHROUGH_GATE
// Decision 71 gate (owner 2026-12-16), in the check suite: option B (what profile_executor_ridethru.c implements: nearest working neighbour's duty
// x the persisted-model feed-forward ratio clamped 0.5..1.5, duty capped at 1.0) with a permanent single-zone TC fault at every timing, both S1 big-kiln
// couplings, both profiles, both candidate faulted zones. Cells whose faulted element matches its persisted model (power x1.0) must keep the faulted
// zone's cone within +-CONE_BAND of the same case without a fault, never abort, and add no guard trip on a working zone. The x0.8 / x1.2 cells (a
// weaker / stronger element than the model says) are reported, not gated: open loop cannot know.
int main(void)
{
    int gated = 0, bad = 0;
    int over[3] = {0}, under[3] = {0}, cells[3] = {0};
    for (size_t pi = 0; pi < sizeof k_prof / sizeof k_prof[0]; pi++)
        for (size_t ci = 0; ci < 2; ci++)
            for (size_t wi = 0; wi < 3; wi++)
                for (int fz = 1; fz <= 2; fz++)
                    for (int tm = 0; tm < T_N; tm++) {
                        run_t R = {.P = &k_prof[pi], .preset = k_pre[ci], .power_scale = k_pwr[wi], .fz = fz, .nfault = 1, .timing = (timing_t)tm,
                                   .opt = O_NONE, .recover_after_s = -1.0f, .bumpless_recover = true};
                        res_t base, r;
                        if (!run_one(&R, &base)) { printf("sim_tc_ridethrough GATE: plant build failed\n"); return 1; }
                        R.opt = O_B;
                        run_one(&R, &r);
                        cells[wi]++;
                        const double d = r.cone[fz] - base.cone[fz];
                        if (d > CONE_BAND) over[wi]++;
                        if (d < -CONE_BAND) under[wi]++;
                        if (wi != 1) continue; /* x1.0 only */
                        gated++;
                        const bool fail = r.aborted || fabs(d) > CONE_BAND || r.trips_working > base.trips_working;
                        if (fail) {
                            bad++;
                            printf("GATE FAIL: %s %s fz %d %s aborted=%d dcone %+.2f trips %d (twin %d)\n", k_prof[pi].name, k_pre[ci], fz, k_timing_name[tm], r.aborted, d, r.trips_working,
                                   base.trips_working);
                        }
                    }
    printf("sim_tc_ridethrough GATE: matched-element (x1.0) cells %d, outside +-%.2f cone or aborted or new guard trip: %d\n", gated, CONE_BAND, bad);
    printf("sim_tc_ridethrough GATE (report, not gated): faulted element x0.8: %d/%d cells over, %d/%d under (+-%.2f cone vs no fault); x1.2: %d/%d over, %d/%d under\n", over[0], cells[0], under[0],
           cells[0], CONE_BAND, over[2], cells[2], under[2], cells[2]);
    return bad == 0 ? 0 : 1;
}
#else
// rtct: cone effect of the forced CT window (BW) against the same relay rendering without it (BR), and weld detection with closed-loop neighbours.
static const profile_t k_prof_rtct[] = {
    {"cone6_BRTF6", "6", 2, {316, 111}, {1083, 1222}, 10, 111},
    {"cone10", "10", 2, {300, 100}, {1083, 1285}, 10, 100},
};
// Gate on the ride-zone cone change at 10 s CT decay (production). 0.058 (owner_real cone 10) was accepted by the coordinator on 2026-12-20; owner tolerance is 0.35 cone.
#define RTCT_GATE_MAX_CONE 0.07
#define RTCT_GATE_MIN_CONE (-0.20)
static int rtct_window_study(void)
{
    int gate_bad = 0, gate_n = 0;
    const bool gate_on = !getenv("KILN_TCR_TAU") || atof(getenv("KILN_TCR_TAU")) == 10.0;
    const char *pre[3] = {"size_3h_3z", "size_6h_3z", "owner_real"};
    const char *pn[3] = {"medium", "large", "owner_real"};
    static float tl_w[100000];
    printf("# rtct cone effect: BW (forced CT window + payback) minus BR (same relay rendering, no window); fault at 300 C (ride-through for the whole firing), closed-loop neighbours\n");
    printf("| profile | preset | ride zone | dcone z0/z1/z2 | dpeak C z0/z1/z2 | cone ride BR | cone ride BW | completed BR/BW | owed at end s | windows | mean window s |\n|---|---|---|---|---|---|---|---|---|---|---|\n");
    for (size_t pi = 0; pi < 2; pi++)
        for (int ci = 0; ci < 3; ci++)
            for (int fz = 1; fz <= 2; fz++) {
                run_t R = {.P = &k_prof_rtct[pi], .preset = pre[ci], .power_scale = 1.0f, .fz = fz, .nfault = 1, .timing = T_RAMP1, .opt = O_BR, .recover_after_s = -1.0f, .bumpless_recover = true};
                res_t a, b;
                if (!run_one(&R, &a)) { printf("plant build failed %s\n", pre[ci]); continue; }
                R.opt = O_BW;
                run_one(&R, &b);
                printf("| %s | %s | %d | %+.3f/%+.3f/%+.3f | %+.1f/%+.1f/%+.1f | %+.3f | %+.3f | %d/%d | %.1f | %d | %.1f |\n", k_prof_rtct[pi].name, pn[ci], fz, b.cone[0] - a.cone[0], b.cone[1] - a.cone[1], b.cone[2] - a.cone[2],
                       b.tmax[0] - a.tmax[0], b.tmax[1] - a.tmax[1], b.tmax[2] - a.tmax[2], a.cone[fz], b.cone[fz], a.completed, b.completed, b.owed_end, b.win_n, b.win_n ? b.win_s / b.win_n : 0.0);
                if (gate_on) {
                    const double dz = b.cone[fz] - a.cone[fz];
                    gate_n++;
                    if (dz > RTCT_GATE_MAX_CONE || dz < RTCT_GATE_MIN_CONE) {
                        gate_bad++;
                        printf("rtct GATE FAIL: %s %s ride zone %d dcone %+.3f outside [%+.2f, %+.2f]\n", k_prof_rtct[pi].name, pn[ci], fz, dz, RTCT_GATE_MIN_CONE, RTCT_GATE_MAX_CONE);
                    }
                }
                fflush(stdout);
            }
    printf("\n# rtct weld, closed-loop neighbours (PID), ride-through zone welded from the fault; cone6 profile, fault at 0.75 x peak (ramp 2)\n");
    printf("| preset | ride zone | detected after s | copied duty then | zone rise since fault at detection C | healthy twin rise C | extra C |\n|---|---|---|---|---|---|---|\n");
    for (int ci = 0; ci < 3; ci++)
        for (int fz = 1; fz <= 2; fz++) {
            run_t R = {.P = &k_prof_rtct[0], .preset = pre[ci], .power_scale = 1.0f, .fz = fz, .nfault = 1, .timing = T_RAMP2, .opt = O_BW, .recover_after_s = -1.0f, .bumpless_recover = true, .weld = true};
            res_t w, h;
            if (!run_one(&R, &w)) continue;
            memcpy(tl_w, g_tl, sizeof tl_w);
            R.weld = false;
            run_one(&R, &h);
            const size_t i0 = (size_t)(w.fault_t / DT_S), i1 = (size_t)(w.det_t / DT_S);
            if (w.det_t < 0.0) { printf("| %s | %d | not detected | - | - | - | - |\n", pn[ci], fz); continue; }
            printf("| %s | %d | %.0f | %.2f | %+.1f | %+.1f | %+.1f |\n", pn[ci], fz, w.det_t - w.fault_t, w.det_d, tl_w[i1] - tl_w[i0], g_tl[i1] - g_tl[i0], tl_w[i1] - g_tl[i1]);
        }
    if (gate_on) printf("rtct GATE: ride-zone cells %d at 10 s decay, outside [%+.2f, %+.2f] cone: %d\n", gate_n, RTCT_GATE_MIN_CONE, RTCT_GATE_MAX_CONE, gate_bad);
    return gate_bad == 0 ? 0 : 1;
}

int main(void)
{
    if (getenv("KILN_TCR_WIN")) return rtct_window_study();
    const char *only = getenv("KILN_TCR_ONLY");
    const char *csv_path = getenv("KILN_TCR_CSV");
    FILE *csv = csv_path ? fopen(csv_path, "w") : NULL;
    if (csv) fprintf(csv, "profile,preset,pwr,fz,timing,opt,aborted,abort_sp,fz_over,fz_under_hold,fz_under_max,fz_max,cone_fz,cone_w1,cone_w2,base_cone_fz,trips_w,s1w,s2w,s2j7\n");
    check_today_claim();
    static agg_t agg[O_N], agg_t_[O_N][T_N], agg_p[O_N][3];
    memset(agg, 0, sizeof agg);
    memset(agg_t_, 0, sizeof agg_t_);
    memset(agg_p, 0, sizeof agg_p);
    int nruns = 0;
    printf("\n# No-fault baselines (cone offset per zone [0,1,2], guard trips on the healthy run)\n| profile | cpl | pwr(zone fz) | fz | cone z0/z1/z2 | trips |\n|---|---|---|---|---|---|\n");
    for (size_t pi = 0; pi < sizeof k_prof / sizeof k_prof[0]; pi++)
        for (size_t ci = 0; ci < 2; ci++)
            for (size_t wi = 0; wi < 3; wi++)
                for (int fz = 1; fz <= 2; fz++) {
                    run_t R = {.P = &k_prof[pi], .preset = k_pre[ci], .power_scale = k_pwr[wi], .fz = fz, .nfault = 1, .timing = T_HOLD, .opt = O_NONE, .recover_after_s = -1.0f, .bumpless_recover = true};
                    res_t b;
                    run_one(&R, &b);
                    printf("| %s | %s | %.1f | %d | %+.2f/%+.2f/%+.2f | %d (r%d) |\n", k_prof[pi].name, k_pre[ci] + 4, (double)k_pwr[wi], fz, b.cone[0], b.cone[1], b.cone[2], b.trips_working, b.first_trip_reason);
                }
    printf("\n# Per-case table (permanent fault, one faulted zone)\n");
    printf("| profile | cpl | pwr | fz | timing | opt | abort@sp | fzOver C | fzUnder@holdEnd C | fzMax C | cone fz | cone w | dcone fz vs none | trips | S2work | S2+J7 |\n|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    for (size_t pi = 0; pi < sizeof k_prof / sizeof k_prof[0]; pi++) {
        if (only && !strstr(k_prof[pi].name, only)) continue;
        for (size_t ci = 0; ci < 2; ci++)
            for (size_t wi = 0; wi < 3; wi++)
                for (int fz = 1; fz <= 2; fz++) {
                    for (int tm = 0; tm < T_N; tm++) {
                        run_t R = {.P = &k_prof[pi], .preset = k_pre[ci], .power_scale = k_pwr[wi], .fz = fz, .nfault = 1, .timing = (timing_t)tm,
                                   .opt = O_NONE, .recover_after_s = -1.0f, .bumpless_recover = true};
                        res_t base;
                        if (!run_one(&R, &base)) { printf("plant build failed\n"); return 1; }
                        for (int o = O_TODAY; o < O_N; o++) {
                            R.opt = (opt_t)o;
                            res_t r;
                            run_one(&R, &r);
                            nruns++;
                            agg_add(&agg[o], &R, &r, &base);
                            agg_add(&agg_t_[o][tm], &R, &r, &base);
                            agg_add(&agg_p[o][wi], &R, &r, &base);
                            const double wc[2] = {r.cone[(fz + 1) % NZ], r.cone[(fz + 2) % NZ]};
                            if (r.aborted)
                                printf("| %s | %s | %.1f | %d | %s | %s | %.0f | ABORT | | | | | | | | |\n", k_prof[pi].name, k_pre[ci] + 4, (double)k_pwr[wi], fz, k_timing_name[tm], k_opt_name[o], r.abort_sp);
                            else
                                printf("| %s | %s | %.1f | %d | %s | %s | | %+.1f | %+.1f | %.0f | %+.2f | %+.2f/%+.2f | %+.2f | %d | %d | %d |\n", k_prof[pi].name, k_pre[ci] + 4, (double)k_pwr[wi], fz,
                                       k_timing_name[tm], k_opt_name[o], r.fz_over_c, r.fz_under_hold_c, r.fz_max_c, r.cone[fz], wc[0], wc[1], r.cone[fz] - base.cone[fz], r.trips_working, r.s2_work, r.s2_j7);
                            if (csv)
                                fprintf(csv, "%s,%s,%.1f,%d,%s,%s,%d,%.0f,%.2f,%.2f,%.2f,%.1f,%.3f,%.3f,%.3f,%.3f,%d,%d,%d,%d\n", k_prof[pi].name, k_pre[ci], (double)k_pwr[wi], fz, k_timing_name[tm],
                                        k_opt_name[o], r.aborted, r.abort_sp, r.fz_over_c, r.fz_under_hold_c, r.fz_under_max_c, r.fz_max_c, r.cone[fz], r.cone[(fz + 1) % NZ], r.cone[(fz + 2) % NZ], base.cone[fz],
                                        r.trips_working, r.s1_work, r.s2_work, r.s2_j7);
                        }
                    }
                }
    }
    printf("\n# Aggregate per option (all %d fault runs; cone counts are faulted-zone over/under beyond +-%.2f, then delta vs the same case with no fault; w = the two working zones)\n", nruns, CONE_BAND);
    printf("| opt | runs | aborted | fz over/under abs | fz over/under delta | w over/under abs | w over/under delta | fz peak over C | fz worst under@hold C | fz cone range | fz dcone range | runs w/ NEW working-guard trip (twin clean) | S1 work-TCs/+J7 | S2 work-TCs/+J7 | fz max beyond peak+75 |\n|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    for (int o = O_TODAY; o < O_N; o++) agg_print(k_opt_name[o], &agg[o]);
    printf("\nworking-zone guard first-trip reason histogram per option (reason index = thermal_guard_trip_t; runs, incl. those whose no-fault twin also trips):\n");
    for (int o = O_C; o < O_N; o++) {
        printf("  %-3s: base-twin-trips=%d |", k_opt_name[o], agg[o].base_trips);
        for (int k = 1; k < 12; k++) if (agg[o].reasons[k]) printf(" r%d:%d", k, agg[o].reasons[k]);
        printf("\n");
    }
    printf("\n# Aggregate per option and fault timing (same columns)\n");
    for (int tm = 0; tm < T_N; tm++) {
        printf("## timing %s\n", k_timing_name[tm]);
        for (int o = O_TODAY; o < O_N; o++) agg_print(k_opt_name[o], &agg_t_[o][tm]);
    }

    printf("\n# Aggregate per option and faulted-zone element power scale (same columns)\n");
    for (int w = 0; w < 3; w++) {
        printf("## faulted zone power x%.1f\n", (double)k_pwr[w]);
        for (int o = O_TODAY; o < O_N; o++) agg_print(k_opt_name[o], &agg_p[o][w]);
    }
    printf("\n# Aggregate per option and faulted-zone element power scale (same columns)\n");
    for (int w = 0; w < 3; w++) {
        printf("## faulted zone power x%.1f\n", (double)k_pwr[w]);
        for (int o = O_TODAY; o < O_N; o++) agg_print(k_opt_name[o], &agg_p[o][w]);
    }
    // ---- last working TC lost, and two of three lost ----
    printf("\n# Last working TC lost (cone6, strong coupling, power 1.0, faults at the ramp2 point, 10 min apart) and two-of-three lost\n");
    {
        static plant_t dummy; (void)dummy;
        for (int o = O_C; o < O_N; o++) {
            run_t R = {.P = &k_prof[0], .preset = "big_coupling_strong", .power_scale = 1.0f, .fz = 0, .nfault = 1, .timing = T_RAMP2, .opt = (opt_t)o, .recover_after_s = -1.0f,
                       .bumpless_recover = true, .stagger_s = 600.0f, .all_lost = true};
            res_t r;
            run_one(&R, &r);
            printf("all three TCs lost, opt %-3s: aborted=%d (FAULTED at sp %.0f C, t=%.0f s)\n", k_opt_name[o], r.aborted, r.abort_sp, r.abort_t_s);
        }
        for (int o = O_C; o < O_N; o++) {
            run_t R = {.P = &k_prof[0], .preset = "big_coupling_strong", .power_scale = 1.0f, .fz = 1, .nfault = 2, .timing = T_RAMP2, .opt = (opt_t)o, .recover_after_s = -1.0f,
                       .bumpless_recover = true};
            res_t r, base;
            R.opt = O_NONE; run_one(&R, &base); R.opt = (opt_t)o; run_one(&R, &r);
            printf("two of three lost (zones 1,0 faulted, zone 2 working), opt %-3s: aborted=%d cones fz1 %+.2f fz0 %+.2f w2 %+.2f (no-fault %+.2f %+.2f %+.2f) trips=%d S2work=%d S2+J7=%d\n", k_opt_name[o],
                   r.aborted, r.cone[1], r.cone[0], r.cone[2], base.cone[1], base.cone[0], base.cone[2], r.trips_working, r.s2_work, r.s2_j7);
        }
    }

    // ---- transient fault, recovery ----
    printf("\n# Transient fault at the ramp2 point (zone 1), TC valid again after N minutes. Duty jump = |duty on the first tick back - duty the tick before|; post err = max |true - setpoint| in the next 30 min; dcone = faulted zone cone vs no fault\n");
    printf("| profile | cpl | pwr | opt | N min | recover | duty jump | post-30min max err C | dcone fz | trips w |\n|---|---|---|---|---|---|---|---|---|---|\n");
    static const float nmin[] = {5.0f, 60.0f};
    for (size_t pi = 0; pi < sizeof k_prof / sizeof k_prof[0]; pi++)
        for (size_t ci = 0; ci < 2; ci++)
            for (size_t wi = 0; wi < 3; wi += 2)
                for (int o = O_C; o < O_N; o++)
                    for (size_t ni = 0; ni < 2; ni++)
                        for (int bl = 1; bl >= 0; bl--) {
                            run_t R = {.P = &k_prof[pi], .preset = k_pre[ci], .power_scale = k_pwr[wi], .fz = 1, .nfault = 1, .timing = T_RAMP2, .opt = O_NONE,
                                       .recover_after_s = nmin[ni] * 60.0f, .bumpless_recover = bl != 0};
                            res_t base, r;
                            run_one(&R, &base);
                            R.opt = (opt_t)o;
                            run_one(&R, &r);
                            printf("| %s | %s | %.1f | %s | %.0f | %s | %.3f | %.1f | %+.2f | %d |\n", k_prof[pi].name, k_pre[ci] + 4, (double)k_pwr[wi], k_opt_name[o], (double)nmin[ni], bl ? "bumpless" : "naive",
                                   r.recover_duty_jump, r.recover_post_err_c, r.cone[1] - base.cone[1], r.trips_working);
                        }
    if (csv) fclose(csv);
    return 0;
}
#endif /* SIM_TC_RIDETHROUGH_GATE */

#else
#include <stdio.h>
int main(void)
{
    printf("sim_tc_ridethrough: study not enabled (define SIM_TC_RIDETHROUGH_STUDY, KILN_TC_RIDETHROUGH_STUDY=1 in build_host_tests.ps1)\n");
    return 0;
}
#endif
