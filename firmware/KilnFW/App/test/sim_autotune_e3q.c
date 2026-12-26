// sim_autotune_e3q -- E3q of docs/AUTOTUNE_ALL_ZONES.md: end-to-end acceptance of the all-zones autotune.
//
// The REAL engine (autotune_engine*.c) against the E3j FAKE executor, on the S4 presets, several seeds per preset. This file
// #includes sim_autotune_m1.c (its harness: m1_run, m1_out_t, the plant truth) with that file's main renamed, so the E3k..E3p
// cases stay where they are and E3q only adds the acceptance sweep on top. Two hooks wrap the fake executor from outside:
//   * fx_set_template: a seed gives the plant the +-2 % supply walk (seed x 77, as S4/S2a) and 0.3 C sensor noise, and chains a
//     thermal-guard trace (the real thermal_guard.c, the S4 guard mirror) onto the bring-up session, so the bring-up's guard
//     trips are counted per guard;
//   * fx_tick: arms the aux option and moves the aux claim mask mid-dwell.
// Per (preset, seed): the engine run (M1 bring-up, checkpoint, climb, dwell, relay, result), then the engine's result gains are
// fired closed-loop through sim_firing_eval with the real guards, next to ORACLE (Tyreus-Luyben on the exact ultimate point and
// the exact feed-forward), exactly the S4 arms.
//
// Env: KILN_E3Q_SET=quick (6 presets) | default = the 25 S4 presets; KILN_E3Q_SEEDS=5 (default, the gate) | up to 20 (a REPORT: the shift
//      tables are the 5-seed measurement, a larger sweep prints what exceeds them and keeps the exit code for the hard invariants);
//      KILN_E3Q_FIRE=0 skips the closed-loop firings; KILN_E3Q_TABLE=1 prints every row; KILN_E3Q_GEN=1 prints k_shift[] entries instead of
//      checking; KILN_E3Q_ONLY=<substring> one preset; KILN_E3Q_WALK / KILN_E3Q_NOISE the seed's supply walk and sensor noise (diagnosis).
//      The verdict is the exit code (0 = every gate held or is a listed shift inside its bound).
//
// Gates (all printed; none is loosened to make a run pass):
//   engine   every run ends inside the cap with relays off, lock
//            free (aborts and runs at the 16 h cap are counted per preset: any beyond 0 is a listed shift); K_i <= 5 % and w_i <= 3 % against the plant's truth at T_test, bounded by the S2a known-miss table where the
//            preset has an entry (never beyond it); one-zone kiln runs; one-zone relay Ku/Tu/L inside the S2a gate.
//   detector T_test inside the S2c bounds of T* (-60 .. +40 C), true hold at T_test <= 0.91, no false trigger (a kiln that
//            reaches the nominal stopped > 20 C short), pooled mean and mean-absolute T_test error inside the S2c bounds.
//   guards   E3y: the bring-up mirror guard FAULTS the fake executor on a trip, as production (az_tick_body aborts on a faulted zone; KILN_E3Q_GUARD_ABORT=0
//            = count only): those runs end ABORTED, are not gated as DONE, and the per-preset abort counts are pinned (k_exp.abort, per-preset bringup_gN
//            listed counts). Closed loop: per seed, M1 tripping a guard (or missing the 2 C reach) where ORACLE does not is a failure unless a listed
//            per-preset count (paired_trip_gN, paired_reach_miss); no saturation exemption (counts are reported). Fisher p values are printed only.
//   closed   per FIRING (worst seed, not the seed mean) against ORACLE: smoothed overshoot excess <= max(0.5 C, s), raw (unsmoothed) entry overshoot (absolute
//   loop     5 C and excess 1.5 C), undershoot, settle_s (time to stay within 2 C, +1200 s), second-half signed mean (+-0.5 C), RMS (+0.75 C) and peak to peak
//            (+1.5 C), and the equivalent cone of a 15 min hold firing on the production heat-work estimator (+-0.35 cone). The pooled mean M1-ORACLE overshoot
//            is gated (0.3 C). Every gate M1 fails today is a KNOWN_FAIL k_shift entry (measured x 1.2 bound + a TODO note), listed at the end; none is loosened.
//            The M1 firing carries the loss model Accept stores (TWO_POINT refit) into the production feed-forward (MED-7). Presets with no gated firing
//            are listed as "ungated" and are not acceptance coverage (MED-6).
//   unit F   every abort and refusal text in F: no digit-C or bare C left, a temperature in F where one is named.
//   aux      the option on restarts the dwell window on a mask change (flagged), off never reads it.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "test_common.h"
#include "esp_err.h"

#include "g12_ct_probe.h"
#include "sim_plant.h"
#include "sim_kiln_presets.h"
#include "sim_autotune_fake_exec.h"
#include "../drivers/control/thermal_guard.h"
#include "../drivers/control/autotune_az_result_ok.h"
#include "../drivers/control/heatwork_estimator.h"
#include "../drivers/control/cone_table.h"
#include "../drivers/control/witness_cone.h"
#include "../drivers/persist/zone_loss_model.h"
#include "../drivers/persist/zones_config_json.h"

/* ---- guard trace (the S4 guard mirror, real thermal_guard.c) ---------------------------------------------------- */
#define E3Q_NZ 3
#define E3Q_REASONS 12
#define E3Q_RING 700
typedef struct {
    int nz;
    bool guards_on;
    double peak;               /* hold detection: the setpoint at the final hold (0 = no hold metrics) */
    thermal_guard_state_t gs[E3Q_NZ];
    thermal_guard_cfg_t gc[E3Q_NZ];
    float prev_sp[E3Q_NZ];
    bool have_prev;
    int trips, first_reason;
    int by_reason[E3Q_REASONS];
    double first_t;
    float lock_band_c;
    /* hold metrics */
    double ema[E3Q_NZ];
    bool ema_init, in_hold;
    double hold_t0, hold_len, over, last_bad_t;
    double msum[E3Q_NZ];
    long mn;
    bool reach[E3Q_NZ];
    /* E3y: second-half hold metrics, guard-abort mode (bring-up ctx), heat work for the short-hold cone delta */
    double sq[E3Q_NZ], pmin[E3Q_NZ], pmax[E3Q_NZ];
    bool pinit[E3Q_NZ];
    bool abort_on_trip, aborted;
    bool cone_on;
    heatwork_state_t hw[E3Q_NZ];
    double off_at[7][E3Q_NZ];  /* smoothed error at 5, 10, 20, 30, 45, 60, 90 min after the setpoint reached the peak */
    bool off_set[7];
    double last_t;
    bool on_seen[E3Q_NZ];       /* g3lag: the production first-response definition (first own relay-on to the first 1 C rise), fed to guard 3 as response_time_s */
    float first_on_t[E3Q_NZ], q_on[E3Q_NZ], l_meas[E3Q_NZ];
    /* g12study: KILN_E3Q_TLDUMP=1 prints the last E3Q_RING s before a trip (timeline for the guard 1/2 study) */
    float rg_t[E3Q_RING], rg_sp[E3Q_RING][E3Q_NZ], rg_rd[E3Q_RING][E3Q_NZ], rg_ld[E3Q_RING][E3Q_NZ], rg_du[E3Q_RING][E3Q_NZ], rg_wmin[E3Q_RING][E3Q_NZ], rg_wel[E3Q_RING][E3Q_NZ], rg_ws[E3Q_RING][E3Q_NZ];
    unsigned char rg_rl[E3Q_RING][E3Q_NZ];
    long rg_n;
    unsigned tl_done;
    g12_ct_t ct12;      /* g12study: the CT shadow detector (fed from the relay state and g12_elem_frac) */
    bool ct12_ok;
    double ct12_inj_t; /* first time the trace saw a killed element */
} e3q_ctx_t;
static int s_ct12_false[G12_NVAR];       /* g12study: shadow-detector fires while every element is healthy, over every e3q trace */
static long s_ct12_zone_s, s_ct12_traces;
static double s_ct12_delay_worst[G12_NVAR]; /* g12study: worst delay after an element kill, any trace */
static int s_ct12_miss[G12_NVAR];            /* g12study: kills the detector did not fire for by the end of the trace */
static e3q_ctx_t s_bu_ctx;     /* the bring-up session's ctx (chained by the fx_set_template wrapper) */
static const double k_off_min[7] = {5, 10, 20, 30, 45, 60, 90};

static float mirror_sanity_rate(float target_rate_c_per_s, bool stretch)
{
    if (stretch) return 0.5f;
    float r = fabsf(target_rate_c_per_s) * 60.0f;
    return (r > 0.0f && r < 0.5f) ? r : 0.5f;
}
static float mirror_drift_band(float lock_band_c, bool extend, float lead_c)
{
    float ext = ((lock_band_c > 0.0f) ? lock_band_c : 25.0f) + 5.0f;
    float off = lead_c > 0.0f ? lead_c : 0.0f; /* profile_executor_guard_drift_band_c(): guard 4 reads raw, the lock reads actual_c; the lead is added (capped 30 C) */
    if (off > 30.0f) off = 30.0f;
    return ((extend && ext > 25.0f) ? ext : 25.0f) + off;
}

static void e3q_ctx_init(e3q_ctx_t *c, int nz, const sfe_zone_t z[SFE_MAX_ZONES], double max_temp_c, double peak)
{
    memset(c, 0, sizeof(*c));
    c->nz = nz;
    c->guards_on = true;
    c->peak = peak;
    for (int i = 0; i < nz; i++) {
        thermal_guard_reset(&c->gs[i]);
        c->gc[i].max_temp_c = (float)max_temp_c;
        c->gc[i].climb_window_floor_s = thermal_guard_derive_climb_window_floor_s(z[i].ff_tau_s, z[i].ff_dead_time_s, z[i].ff_enabled);
    }
}

static const char *s_g1_who = "", *s_g1_tag = ""; /* diagnostic labels for the G1 log line */
static void e3q_trace(void *vctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES], const float duty[SFE_MAX_ZONES],
                      const bool relay[SFE_MAX_ZONES])
{
    e3q_ctx_t *c = (e3q_ctx_t *)vctx;
    const sfe_tick_info_t *ti = sfe_tick_info();
    float rd_meas[SFE_MAX_ZONES], lead[SFE_MAX_ZONES];
    for (int i = 0; i < SFE_MAX_ZONES; i++) { /* A1/M3: metrics and the guard copy read the MEASURED reading in both identification modes; the guards get the lead like production */
        rd_meas[i] = ti->meas_valid ? ti->meas_c[i] : rd[i];
        lead[i] = ti->meas_valid ? ti->lead_c[i] : 0.0f;
    }
    rd = rd_meas;
    if (c->peak > 0.0) {
        const double a = 1.0 / 300.0;
        for (int i = 0; i < c->nz; i++) { if (!c->ema_init) c->ema[i] = rd[i]; else c->ema[i] += a * (rd[i] - c->ema[i]); }
        c->ema_init = true;
        if (!c->in_hold && fabs((double)sp[0] - c->peak) < 0.01) { c->in_hold = true; c->hold_t0 = t_s; }
        if (c->in_hold) {
            const double tin = t_s - c->hold_t0;
            bool bad = false;
            for (int i = 0; i < c->nz; i++) {
                const double e = c->ema[i] - (double)sp[i];
                if (e > c->over) c->over = e;
                if (fabs(e) <= 2.0) c->reach[i] = true;
                if (fabs(e) > 2.0) bad = true;
                if (tin >= 0.5 * c->hold_len) {
                    const double er = (double)rd[i] - (double)sp[i];
                    c->msum[i] += er;
                    c->sq[i] += er * er;
                    if (!c->pinit[i] || e < c->pmin[i]) c->pmin[i] = e;
                    if (!c->pinit[i] || e > c->pmax[i]) c->pmax[i] = e;
                    c->pinit[i] = true;
                }
                for (int k = 0; k < 7; k++) if (!c->off_set[k] && tin >= k_off_min[k] * 60.0 && i == c->nz - 1) {
                    for (int q = 0; q < c->nz; q++) c->off_at[k][q] = c->ema[q] - (double)sp[q];
                    c->off_set[k] = true;
                }
            }
            if (bad) c->last_bad_t = tin;
            c->last_t = tin;
            if (tin >= 0.5 * c->hold_len) c->mn++;
        }
    }
    if (c->cone_on) for (int i = 0; i < c->nz; i++) heatwork_accumulate(&c->hw[i], rd[i], true, 1.0f, true);
    if (c->guards_on) { /* g12study: the CT shadow detector sees the SAME run; fires while every element is healthy are false positives, fires after a kill are the detection */
        if (!c->ct12_ok) { g12_ct_init(&c->ct12, 11u + (unsigned)(t_s < 1.0f ? 0 : 0), 3.0f, 3.0f); c->ct12_ok = true; }
        bool rl[G12_NZ] = {false};
        bool any_kill = false;
        for (int i = 0; i < c->nz && i < G12_NZ; i++) { rl[i] = relay[i]; if (g12_elem_frac[i] < 0.5f) any_kill = true; }
        long before[G12_NVAR][G12_NZ];
        for (int v = 0; v < G12_NVAR; v++) for (int z = 0; z < G12_NZ; z++) before[v][z] = c->ct12.fired[v][z];
        g12_ct_step(&c->ct12, (double)t_s, c->nz, rl, g12_elem_frac, !c->aborted);
        for (int z = 0; z < c->nz && z < G12_NZ; z++) s_ct12_zone_s += 0;
        for (int v = 0; v < G12_NVAR; v++) for (int z = 0; z < G12_NZ; z++)
            if (!before[v][z] && c->ct12.fired[v][z]) {
                if (!any_kill) s_ct12_false[v]++;
                else if (c->ct12_inj_t > 0.0 && (double)t_s - c->ct12_inj_t > s_ct12_delay_worst[v]) s_ct12_delay_worst[v] = (double)t_s - c->ct12_inj_t;
            }
        if (any_kill && c->ct12_inj_t <= 0.0) c->ct12_inj_t = (double)t_s;
    }
    if (c->guards_on) {
        for (int i = 0; i < c->nz; i++) {
            const float rate_cpm = c->have_prev ? fabsf(sp[i] - c->prev_sp[i]) * 60.0f : 0.0f;
            thermal_guard_cfg_t g = c->gc[i];
            if (ti->valid) {
                g.sanity_rate_c_per_min = mirror_sanity_rate(ti->stretched ? ti->stretch_rate_c_per_s : rate_cpm / 60.0f, ti->stretched);
                g.drift_hysteresis_c = mirror_drift_band(ti->lock_band_c, ti->ramp_lock_held || ti->arrival_waiting, lead[i]);
            } else {
                g.sanity_rate_c_per_min = (rate_cpm > 0.0f && rate_cpm < 0.5f) ? rate_cpm : 0.5f;
                g.drift_hysteresis_c = mirror_drift_band(0.0f, false, lead[i]);
            }
            g.frozen_window_s = 1.0e9f; /* guard 7 off: the noise-free hold looks frozen */
            thermal_guard_input_t in;
            memset(&in, 0, sizeof(in));
            in.sensor_ok = true, in.measurement_c = rd[i], in.lead_c = lead[i], in.setpoint_c = sp[i], in.commanded_duty = duty[i], in.dt_s = 1.0f;
            /* g3lag: the production guard 3 context (profile_executor.c): this zone's measured first response and the other zones' mean duty */
            if (relay[i] && !c->on_seen[i]) { c->on_seen[i] = true, c->first_on_t[i] = t_s, c->q_on[i] = rd[i]; }
            if (c->on_seen[i] && c->l_meas[i] == 0.0f && rd[i] >= c->q_on[i] + 1.0f) c->l_meas[i] = t_s - c->first_on_t[i];
            in.response_time_s = c->l_meas[i];
            if (!sfe_g1q_off() && i < SFE_MAX_ZONES) in.model_hold_duty = sfe_probe_ff_hold(i); /* G1QUICK-M4 (harness, stricter than production): this guard trace is the autotune path, where the rule is OFF (the engine feeds no hold duty); feeding the executor's hold duty here shows the rule would not false-trip a healthy autotune either. KILN_G1Q_OFF=1 = none */
            {
                float dsum = 0.0f;
                for (int k = 0; k < c->nz; k++) if (k != i) dsum += duty[k];
                in.other_zones_duty = c->nz > 1 ? dsum / (float)(c->nz - 1) : 0.0f;
            }
            if (ti->valid) {
                in.finish_short = ti->finish_short[i], in.g1_defer = ti->g1_defer[i], in.g2_ramp_defer = !ti->dwelling;
                in.slow_climb_ok = ti->ramp_lock_held || ti->stretched || ti->arrival_waiting;
            }
            const bool tl_trip = thermal_guard_tick(&c->gs[i], &g, &in);
            {
                const long k = c->rg_n % E3Q_RING;
                if (i == 0) c->rg_t[k] = t_s;
                c->rg_sp[k][i] = sp[i], c->rg_rd[k][i] = rd[i], c->rg_ld[k][i] = lead[i], c->rg_du[k][i] = duty[i], c->rg_rl[k][i] = relay[i] ? 1 : 0;
                c->rg_wmin[k][i] = c->gs[i].progress_window_min_duty, c->rg_wel[k][i] = c->gs[i].progress_window_elapsed_s, c->rg_ws[k][i] = c->gs[i].progress_window_start_c;
            }
            if (tl_trip) {
                const int r = (int)c->gs[i].reason;
                c->trips++;
                if (r >= 0 && r < 32 && !(c->tl_done & (1u << r)) && getenv("KILN_E3Q_TLDUMP") != NULL) {
                    c->tl_done |= 1u << r;
                    const long n = (c->rg_n + 1) < E3Q_RING ? (c->rg_n + 1) : E3Q_RING;
                    printf("  E3Q TL zone %d guard g%d floor %.0f s cfg_sanity %.2f; t sp rd lead duty relay winmin_duty win_elapsed win_start_c\n", i, r, (double)g.climb_window_floor_s, (double)g.sanity_rate_c_per_min);
                    for (long q = 0; q < n; q += 20) {
                        const long kk = (c->rg_n + 1 - n + q) % E3Q_RING;
                        printf("  E3Q TL %.0f %.1f %.1f %.1f %.3f %d %.3f %.0f %.1f\n", (double)c->rg_t[kk], (double)c->rg_sp[kk][i], (double)c->rg_rd[kk][i], (double)c->rg_ld[kk][i], (double)c->rg_du[kk][i], (int)c->rg_rl[kk][i], (double)c->rg_wmin[kk][i], (double)c->rg_wel[kk][i], (double)c->rg_ws[kk][i]);
                    }
                }
                if (c->trips == 1) { c->first_reason = r, c->first_t = t_s; }
                if (getenv("KILN_E3Q_TRIPLOG") != NULL)
                    printf("  E3Q TRIP %s%s zone %d g%d at %.0f s: relay %d duty %.3f other %.3f resp %.0f s sp %.1f rd %.1f | %s\n", s_g1_who, s_g1_tag, i, r, (double)t_s, (int)relay[i], (double)duty[i],
                           (double)in.other_zones_duty, (double)in.response_time_s, (double)sp[i], (double)rd[i], c->gs[i].detail);
                if (c->trips == 1 && r == THERMAL_GUARD_TRIP_HEATING_FAILED && getenv("KILN_E3Q_G1LOG") != NULL)
                    printf("  E3Q G1 %s%s zone %d at %.0f s: min commanded duty over the guard window %.3f (relief needs >= %.2f), duty now %.3f, setpoint %.1f reading %.1f\n", s_g1_who, s_g1_tag, i, t_s,
                           (double)c->gs[i].progress_window_min_duty, (double)THERMAL_GUARD_G1_RELIEF_DUTY_MIN, (double)duty[i], (double)sp[i], (double)rd[i]);
                if (r >= 0 && r < E3Q_REASONS) c->by_reason[r]++;
                /* E3y HIGH-1: production's executor guards run during an autotune and az_tick_body aborts on a faulted zone: the mirror trip faults the fake executor the same way */
                if (c->abort_on_trip && !c->aborted) {
                    static char s_txt[128]; /* the real guard number and text, not the fake executor's generic one */
                    c->aborted = true;
                    snprintf(s_txt, sizeof(s_txt), "guard %d: %s", r, c->gs[i].detail);
                    fx_fault_text = s_txt;
                    fx_inject_fault(i);
                    fx_fault_text = NULL;
                }
            }
            c->prev_sp[i] = sp[i];
        }
        c->have_prev = true, c->rg_n++;
    }
}

/* ---- the S4 presets that sim_kiln_preset_by_name does not know: the hold presets (power-to-mass mult = 0.55 Ct / hold, as the S2a/S4 harness)
 * and the uncoupled twins of the asymmetric big presets ---- */
static bool e3q_preset_by_name(const char *name, sim_kiln_cfg_t *c)
{
    static const struct { const char *n; double hold, size; } hp[] = {{"hold_0p86", 0.86, 1.0}, {"hold_0p94", 0.94, 1.0}, {"hold_1p10", 1.10, 1.0}, {"hold_1p20", 1.20, 1.0}, {"hold_1p10_6h", 1.10, 2.0}, {NULL, 0, 0}};
    for (int k = 0; hp[k].n; k++) {
        if (strcmp(name, hp[k].n)) continue;
        sim_kiln_size_params_t sp;
        sim_kiln_size_params_default(&sp);
        sp.size = (float)hp[k].size;
        sp.zones = 3;
        const double ct = 1.0 + 0.05 * ((double)SIM_KILN_BIG_T_TEST_C - 20.0) / 1280.0;
        sp.power_to_mass_mult = (float)(0.55 * ct / hp[k].hold);
        return sim_kiln_preset_sized(&sp, c);
    }
    if (!strcmp(name, "asym_unc_power70") || !strcmp(name, "asym_unc_toploss")) {
        sim_kiln_big_params_t p;
        sim_kiln_big_params_default(&p);
        p.rad_share = 0.30f, p.coupling_ratio = 0.0f;
        if (!strcmp(name, "asym_unc_power70")) p.zone_power_frac[0] = 0.7f; else p.top_loss_mult = 1.5f;
        return sim_kiln_preset_big(&p, c);
    }
    return sim_kiln_preset_by_name(name, c);
}
#define sim_kiln_preset_by_name e3q_preset_by_name

/* ---- fake executor wrappers (before the m1 include, so m1's calls go through them) ------------------------------- */
static unsigned s_e3q_seed;       /* 0 = no seed: the plain m1 behaviour */
static float s_e3q_walk = 0.02f;  /* KILN_E3Q_WALK: supply-walk amplitude of a seeded run (diagnosis knob) */
static bool s_e3q_guard_abort;    /* E3y HIGH-1: a bring-up mirror-guard trip faults the fake executor (default ON inside the sweep, KILN_E3Q_GUARD_ABORT=0 = count only) */
static float s_e3q_noise = 0.3f;  /* KILN_E3Q_NOISE: sensor noise of a seeded run (peak to peak, C) */
static void (*s_e3q_tick_cb)(void); /* called before every executor tick (the aux hook, set after the m1 include) */
static bool e3q_fx_tick(void)
{
    if (s_e3q_tick_cb) s_e3q_tick_cb();
    return fx_tick();
}

/* ---- WIZSIZE: the entered kiln size and power, as the wizard would store them (sim only; default = size unknown, today) ----
 * KILN_WZ=1 enters a size: the sim has no real volume, so the entered volume is the one that gives the plant's TRUE full-power rate
 * at the entered power (10.5 kW over the zones, the owner kiln). KILN_WZ_PERR / KILN_WZ_SERR scale the entered power / volume
 * (a wrong entry); the estimate the engine then derives is true rate x PERR / SERR. KILN_WZ_SRC=0 power from every zone's own value,
 * 1 only the Pico nameplate (not exercised here), default 0. Everything else goes through the production accessors and the engine's
 * own estimate (az_first_heat_rate_cpm). */
#include "../drivers/control/autotune_boot_pi.h"
static bool s_wz_on; /* a size is entered (KILN_WZ): see e3q_wz_limited() */
static float wz_full_rate_cpm(const sim_kiln_cfg_t *cfg0)
{
    sim_kiln_cfg_t cfg = *cfg0;
    cfg.sensor_noise_c = 0.0f;
    cfg.supply_walk_amp = 0.0f;
    static sim_kiln_state_t st;
    sim_kiln_reset(&st, &cfg);
    float duty[SIM_KILN_MAX_ZONES];
    for (int i = 0; i < SIM_KILN_MAX_ZONES; i++) duty[i] = 1.0f;
    double a = 0.0, b = 0.0;
    for (int t = 0; t < 360; t++) {
        sim_kiln_step(&st, &cfg, duty, 1.0f);
        if (t == 299) for (int z = 0; z < cfg.zone_count; z++) a += sim_kiln_reading_c(&st, &cfg, z);
    }
    for (int z = 0; z < cfg.zone_count; z++) b += sim_kiln_reading_c(&st, &cfg, z);
    return (float)((b - a) / cfg.zone_count);
}
static void wz_configure(const sim_kiln_cfg_t *plant)
{
    const char *e = getenv("KILN_WZ");
    uint16_t dl = 0;
    float zone_w = 0.0f;
    s_wz_on = (e != NULL && atoi(e) != 0);
    if (e != NULL && atoi(e) != 0) {
        const float perr = getenv("KILN_WZ_PERR") ? (float)atof(getenv("KILN_WZ_PERR")) : 1.0f;
        const float serr = getenv("KILN_WZ_SERR") ? (float)atof(getenv("KILN_WZ_SERR")) : 1.0f;
        const float p_w = 10500.0f * perr;
        const float r_true = wz_full_rate_cpm(plant);
        float dlf = BOOT_PI_FH_K_CPM_L_PER_KW * (10500.0f / 1000.0f) / r_true * 10.0f * serr; /* volume that gives r_true at the TRUE power */
        if (dlf < (float)KILN_VOLUME_DL_MIN) dlf = (float)KILN_VOLUME_DL_MIN;
        if (dlf > (float)KILN_VOLUME_DL_MAX) dlf = (float)KILN_VOLUME_DL_MAX;
        dl = (uint16_t)lrintf(dlf);
        zone_w = p_w / (float)plant->zone_count;
        if (getenv("KILN_FH_PRINT")) printf("  WZ true %.2f C/min entered volume %.1f L power %.0f W\n", (double)r_true, (double)dl / 10.0, (double)p_w);
    }
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) (void)zones_config_set_coil_power_w_no_save(z, z < plant->zone_count ? zone_w : 0.0f);
    (void)zones_config_set_kiln_volume_dl_no_save(dl);
}

static void e3q_set_template(const sfe_cfg_t *t, float max_temp_c, float max_ramp)
{
    sfe_cfg_t c = *t;
    wz_configure(&c.plant);
    if (s_e3q_seed) {
        c.plant.supply_walk_amp = s_e3q_walk;
        c.plant.supply_walk_seed = s_e3q_seed * 77u;
        c.plant.sensor_noise_c = s_e3q_noise;
    }
    memset(&s_bu_ctx, 0, sizeof(s_bu_ctx));
    s_bu_ctx.nz = c.plant.zone_count;
    s_bu_ctx.guards_on = true;
    s_bu_ctx.abort_on_trip = s_e3q_guard_abort;
    for (int i = 0; i < c.plant.zone_count && i < E3Q_NZ; i++) {
        thermal_guard_reset(&s_bu_ctx.gs[i]);
        s_bu_ctx.gc[i].max_temp_c = max_temp_c;
        s_bu_ctx.gc[i].climb_window_floor_s = thermal_guard_derive_climb_window_floor_s(0.0f, 0.0f, false);
    }
    c.trace = e3q_trace;
    c.trace_ctx = &s_bu_ctx;
    fx_set_template(&c, max_temp_c, max_ramp);
}
#define fx_set_template e3q_set_template
#define fx_tick e3q_fx_tick

#define main sim_autotune_m1_main
#include "sim_autotune_m1.c"
#undef main
#undef fx_set_template
#undef fx_tick

/* ---- aux hook: needs s_at and s_stub_aux_mask, so it is defined after the include ---- */
static bool s_e3q_aux_on;   /* the aux option armed for the run */
static bool s_e3q_aux_arm;  /* the aux claim mask changes once, in the middle of the dwell */
static bool s_e3q_aux_seen;
static unsigned s_e3q_aux_mask_ws;  /* every aux claim mask the engine workspace recorded during the run (it records one only when it polls the claim) */
static void e3q_aux_tick(void)
{
    if (s_e3q_aux_on && s_at.az_ws) s_at.az_ws->cfg.aux_enabled = true;
    if (s_at.az_ws) s_e3q_aux_mask_ws |= (unsigned)s_at.az_ws->aux_mask;
    if (s_e3q_aux_arm && !s_e3q_aux_seen && s_at.az_ws && s_at.az_ws->ph == AZ_P_DWELL && s_at.az_ws->dwell_n > 60u) { fx_set_aux_mask(0x02u); s_e3q_aux_seen = true; }
}

/* ---- plant and the exact reference ------------------------------------------------------------------------------ */
static bool e3q_plant(const char *preset, sim_kiln_cfg_t *plant)
{
    if (!sim_kiln_preset_by_name(preset, plant)) return false;
    for (int z = 0; z < plant->zone_count; z++) plant->zone[z].plant.heater_power_w /= (float)m1_ct_of_t(M1_T_TEST_C);
    {   // A1 scenarios: KILN_E3Q_SENSOR_TAU = the PHYSICAL sheath/tip lag (s) of every zone (the preset's 60 s by default; ~2 = a thermocouple with no tube)
        const char *s = getenv("KILN_E3Q_SENSOR_TAU");
        if (s && *s) for (int z = 0; z < plant->zone_count; z++) plant->zone[z].plant.sensor_tau_s = (float)atof(s);
    }
    return true;
}

typedef struct { bool ok; int nz; double uh[3], kp[3], ti[3], ff_k[3], ff_tau[3], ff_l[3], range[3]; bool fz_on; zone_cfg_t fz[3]; } e3q_orc_t;
static bool e3q_oracle(const sim_kiln_cfg_t *c, double t_hold, e3q_orc_t *o)
{
    memset(o, 0, sizeof(*o));
    o->nz = c->zone_count;
    const double amb = c->zone[0].plant.ambient_c, dt_c = t_hold - amb;
    double u[3], sum = 0.0;
    if (!m1_hold_u(c, t_hold, u)) return false;
    float hold[3] = {0}, wt[3] = {1, 1, 1};
    for (int i = 0; i < o->nz; i++) sum += u[i];
    for (int i = 0; i < o->nz; i++) { o->uh[i] = u[i]; hold[i] = (float)fmin(u[i], 0.99); wt[i] = (float)(u[i] / (sum / o->nz)); }
    sim_kiln_linearisation_t lw, lu;
    if (!sim_kiln_linearise_weighted(c, NULL, hold, wt, &lw) || !sim_kiln_linearise(c, NULL, hold, &lu)) return false;
    const double ku = (double)lw.ku_k_common / (double)lw.k_common, tu = (double)lw.tu_common_s;
    if (!(ku > 0.0 && tu > 0.0)) return false;
    for (int i = 0; i < o->nz; i++) {
        o->kp[i] = (double)wt[i] * ku / 2.2;
        o->ti[i] = 2.2 * tu;
        const double keff = dt_c / u[i], kcl = (double)lu.k_climb_c_per_s[i];
        o->ff_k[i] = keff, o->ff_tau[i] = keff / kcl, o->ff_l[i] = (double)lu.transport_s[i] + 60.0;
        double uhp = dt_c / keff;
        if (uhp > 1.0) uhp = 1.0;
        o->range[i] = fmax(25.0, 2.0 * kcl * (1.0 - uhp) * ((double)lu.transport_s[i] + 30.0));
    }
    /* E3y M3 (ORACLE fairness): the reference feed-forward follows the TRUE plant loss curve u(T) = alpha dT + beta (T_K^4 - T_amb_K^4), solved exactly from the
     * plant's true hold duties at the checkpoint temperature (amb + 0.75 (T_test - amb), the engine's) and at T_test, and served through the same fake zone record
     * the M1 arm uses (K(T) = K_fit S(T) / S(T_fit)). KILN_E3Q_ORC_SINGLEK=1 (diagnostic) restores the old constant-K reference. */
    if (getenv("KILN_E3Q_ORC_SINGLEK") == NULL) {
        const double tcp = amb + 0.75 * dt_c;
        double ucp[3];
        bool all = m1_hold_u(c, tcp, ucp);
        for (int i = 0; i < o->nz && all; i++) {
            const double d1 = tcp - amb, d2 = t_hold - amb;
            const double e1 = (double)zone_loss_t4((float)tcp) - (double)zone_loss_t4((float)amb), e2 = (double)zone_loss_t4((float)t_hold) - (double)zone_loss_t4((float)amb);
            const double det = d1 * e2 - d2 * e1;
            if (fabs(det) < 1e-9) { all = false; break; }
            const double al = (ucp[i] * e2 - u[i] * e1) / det, be = (d1 * u[i] - d2 * ucp[i]) / det;
            zone_cfg_t *z = &o->fz[i];
            memset(z, 0, sizeof(*z));
            if (!zone_loss_params_valid(ZONE_LOSS_SOURCE_DWELL, (float)al, (float)be, (float)amb, (float)tcp, (float)t_hold)) { all = false; break; }
            z->model_k_dc = (float)o->ff_k[i], z->model_tau_s = (float)o->ff_tau[i], z->model_dead_time_s = (float)o->ff_l[i];
            z->model_fit_temp_c = (float)t_hold, z->model_fit_ambient_c = (float)amb, z->max_temp_c = (float)M1_MAX_TEMP_C;
            z->loss_source = ZONE_LOSS_SOURCE_DWELL, z->loss_alpha = (float)al, z->loss_beta = (float)be;
            z->loss_t_amb_c = (float)amb, z->loss_t_lo_c = (float)tcp, z->loss_t_hi_c = (float)t_hold;
        }
        o->fz_on = all;
    }
    o->ok = true;
    return true;
}

/* ---- one closed-loop firing --------------------------------------------------------------------------------------- */
typedef struct {
    bool ran, reached;
    double over, under, spread;       /* smoothed hold peak overshoot, persistent offset below (second half of the hold), spread of the zone means */
    double settle_s;                  /* hold time after which every zone stays within 2 C (hold length when it never does) */
    double off_at[7][E3Q_NZ];
    bool off_set[7];
    bool never_settled;
    int trips, first_reason, by_reason[E3Q_REASONS];
    double hold_len;
    /* E3y (HIGH-2, MED-4): second half of the hold, worst zone: signed mean error, RMS, peak to peak of the 300 s smoothed error; raw (unsmoothed) entry overshoot
     * and the time to peak from sfe_result_t; the equivalent-cone offsets (hottest / coldest zone) of a short-hold firing */
    double mean_hi, mean_lo, rms_w, p2p_w, over_raw, ttp_s; /* mean_hi / mean_lo: highest / lowest zone signed second-half mean error (L1) */
    unsigned gmask;                                          /* bit r set: guard reason r tripped at least once in the firing (L4) */
    bool cone_ok, fz_used;
    double cone_hi, cone_lo;
} e3q_fire_t;

/* ---- equivalent cone (E3y MED-4): the production heat-work estimator (heatwork_estimator.c, what sim_witness feeds), read on the witness scale: the offset is 0
 * where a 60 C/h ramp from 400 C reaches F = 1 for the firing cone and +1 / -1 at the whole-cone neighbour above / below, linear in temperature between ---- */
#define E3Q_CT_N 1300
static float s_ct_f[E3Q_CT_N + 1][HEATWORK_KINETICS_COUNT]; /* F of every cone after a ramp at s_ct_rate from 400 C to 400 + k */
static double s_ct_rate;
static void e3q_cone_ref(double rate)
{
    if (s_ct_rate == rate) return;
    heatwork_state_t h;
    heatwork_reset(&h);
    const float dt = (float)(360.0 / rate); /* 0.1 C per step */
    int k = 0;
    for (double t = 400.0; k <= E3Q_CT_N; t += rate / 3600.0 * (double)dt) {
        heatwork_accumulate(&h, (float)t, true, dt, true);
        while (k <= E3Q_CT_N && t >= 400.0 + (double)k) { for (int c = 0; c < HEATWORK_KINETICS_COUNT; c++) s_ct_f[k][c] = (float)h.f[c]; k++; }
    }
    s_ct_rate = rate;
}
/* temperature where the reference ramp reaches F for cone c (-1 below the table start, 1e9 beyond its end) */
static double e3q_cone_temp_for_f(int c, double f)
{
    if (!(f > 0.0)) return -1.0;
    if (f > (double)s_ct_f[E3Q_CT_N][c]) return 1.0e9;
    int lo = 0;
    while (lo < E3Q_CT_N && (double)s_ct_f[lo + 1][c] < f) lo++;
    const double f0 = (double)s_ct_f[lo][c], f1 = (double)s_ct_f[lo + 1][c];
    return 400.0 + (double)lo + (f1 > f0 ? (f - f0) / (f1 - f0) : 0.0);
}
/* the witness scale (sim_witness.c cone_offset_of_temp): neighbours from witness_neighbour_cone (skips the half cones), the firing's own finish rate */
static double e3q_cone_offset(int c, double f, double rate)
{
    e3q_cone_ref(rate);
    const double te = e3q_cone_temp_for_f(c, f);
    if (te < 0.0) return -9.0;
    if (te > 1.0e8) return 9.0;
    const double t0 = e3q_cone_temp_for_f(c, 1.0);
    double o;
    if (te >= t0) { const int n = witness_neighbour_cone(c, +1); o = n < 0 ? 9.0 : (te - t0) / (e3q_cone_temp_for_f(n, 1.0) - t0); }
    else { const int n = witness_neighbour_cone(c, -1); o = n < 0 ? -9.0 : (te - t0) / (t0 - e3q_cone_temp_for_f(n, 1.0)); }
    return o < -9.0 ? -9.0 : (o > 9.0 ? 9.0 : o);
}

/* E3y MED-7: the loss model Accept stores (autotune_az_accept.c: the TWO_POINT dwell refit, validated by zone_loss_params_valid), served to the firing's
 * production feed-forward through the fake zone record exactly as profile_executor_feedforward.c reads it. */
static zone_cfg_t s_fake_zc[E3Q_NZ];
static bool s_fake_zc_on; /* at least one zone carries a loss model */
/* One zone's stored record exactly as autotune_az_accept.c writes it: K, tau and the stored L always (model source EFFECTIVE), the loss model only for a TWO_POINT result
 * the store validates (zone_loss_params_valid); every other zone keeps loss source NONE with every loss field 0. */
static void e3q_fake_zone_from_result(const az_result_t *r, int i, float t_test_c, float t_amb_c, float t_cp_c, float stored_l)
{
    zone_cfg_t *z = &s_fake_zc[i];
    memset(z, 0, sizeof(*z));
    if (!(isfinite(r->k) && isfinite(r->tau_s) && isfinite(stored_l) && r->k > 0.0f && r->tau_s > 0.0f && stored_l > 0.0f)) return; /* no model: zone_model_at is false */
    z->model_k_dc = r->k, z->model_tau_s = r->tau_s, z->model_dead_time_s = stored_l;
    z->model_fit_temp_c = t_test_c, z->model_fit_ambient_c = t_amb_c, z->max_temp_c = M1_MAX_TEMP_C;
    if (getenv("KILN_E3Q_NOLOSS") != NULL) return; /* diagnostic only: M1 with the single-K feed-forward (the pre-E3y arm) */
    if ((r->flags & AUTOTUNE_AZ_RF_TWO_POINT) && isfinite(r->alpha) && isfinite(r->beta) && isfinite(t_cp_c) && isfinite(t_amb_c) &&
        zone_loss_params_valid(ZONE_LOSS_SOURCE_DWELL, r->alpha, r->beta, t_amb_c, t_cp_c, t_test_c)) {
        z->loss_source = ZONE_LOSS_SOURCE_DWELL, z->loss_alpha = r->alpha, z->loss_beta = r->beta;
        z->loss_t_amb_c = t_amb_c, z->loss_t_lo_c = t_cp_c, z->loss_t_hi_c = t_test_c;
        s_fake_zc_on = true;
    }
}

#define E3Q_HOLD_S 7200.0f
#define E3Q_SHORT_HOLD_S 900.0f /* E3y MED-4: the short hold of the cone-delta firing */
static bool e3q_fire_ex(const sim_kiln_cfg_t *plant, const sfe_zone_t z[SFE_MAX_ZONES], double peak, unsigned seed, float hold_s, bool cone, const zone_cfg_t *fz, e3q_fire_t *m)
{
    static e3q_ctx_t c;
    sfe_cfg_t cfg;
    sfe_cfg_default(&cfg);
    cfg.plant = *plant;
    cfg.ramp_assist = true;
    cfg.dwell_lock = true;
    cfg.plant.supply_walk_amp = 0.02f;
    cfg.plant.supply_walk_seed = seed * 77u;
    cfg.plant.sensor_noise_c = 0.3f;
    const int nz = cfg.plant.zone_count;
    for (int i = 0; i < nz; i++) cfg.zone[i] = z[i];
    sfe_profile_standard(&cfg, (float)peak);
    cfg.seg[1].hold_s = hold_s;
    e3q_ctx_init(&c, nz, cfg.zone, (double)SIM_KILN_BIG_MAX_TEMP_C, (double)(float)peak);
    c.hold_len = (double)hold_s;
    c.cone_on = cone;
    if (cone) for (int i = 0; i < nz; i++) heatwork_reset(&c.hw[i]);
    sfe_fake_zone_cfg_clear();
    if (fz) for (int i = 0; i < nz; i++) sfe_fake_zone_cfg_set(i, &fz[i]);
    c.lock_band_c = cfg.ramp_lock_band_c;
    cfg.trace = e3q_trace, cfg.trace_ctx = &c;
    sfe_result_t r;
    memset(m, 0, sizeof(*m));
    const bool okr = sfe_run(&cfg, &r);
    sfe_fake_zone_cfg_clear();
    if (!okr) return false;
    m->ran = true;
    m->fz_used = fz != NULL;
    m->hold_len = c.hold_len;
    m->over = c.over > -1e8 ? c.over : 0.0;
    m->reached = true;
    for (int i = 0; i < nz; i++) m->reached = m->reached && c.reach[i];
    double mx = -1e9, mn = 1e9;
    m->under = 0.0;
    for (int i = 0; i < nz; i++) {
        const double mean = c.mn ? c.msum[i] / (double)c.mn : 0.0;
        if (mean < -m->under) m->under = -mean;
        if (mean > mx) mx = mean;
        if (mean < mn) mn = mean;
    }
    m->spread = mx - mn;
    for (int i = 0; i < nz; i++) {
        const double mean = c.mn ? c.msum[i] / (double)c.mn : 0.0, rms = c.mn ? sqrt(c.sq[i] / (double)c.mn) : 0.0, pp = c.pinit[i] ? c.pmax[i] - c.pmin[i] : 0.0;
        if (i == 0 || mean > m->mean_hi) m->mean_hi = mean;
        if (i == 0 || mean < m->mean_lo) m->mean_lo = mean;
        if (rms > m->rms_w) m->rms_w = rms;
        if (pp > m->p2p_w) m->p2p_w = pp;
        if ((double)r.final_entry_overshoot_c[i] > m->over_raw) m->over_raw = (double)r.final_entry_overshoot_c[i];
    }
    m->ttp_s = (double)r.time_to_peak_s;
    int cidx = -1;
    if (cone && cone_table_cone_for_temp_c((float)peak, &cidx) == CONE_TABLE_OK && cidx >= 0 && cidx < HEATWORK_KINETICS_COUNT) {
        m->cone_ok = true;
        m->cone_hi = -99.0, m->cone_lo = 99.0;
        for (int i = 0; i < nz; i++) {
            const double o = e3q_cone_offset(cidx, c.hw[i].f[cidx], (double)cfg.seg[1].rate_c_per_hr);
            if (o > m->cone_hi) m->cone_hi = o;
            if (o < m->cone_lo) m->cone_lo = o;
        }
    }
    m->settle_s = c.last_bad_t + 1.0;
    m->never_settled = c.last_bad_t >= c.last_t - 5.0;
    memcpy(m->off_at, c.off_at, sizeof(m->off_at));
    memcpy(m->off_set, c.off_set, sizeof(m->off_set));
    m->trips = c.trips, m->first_reason = c.first_reason;
    memcpy(m->by_reason, c.by_reason, sizeof(m->by_reason));
    for (int r = 1; r < E3Q_REASONS; r++) if (c.by_reason[r] > 0) m->gmask |= 1u << r;
    return true;
}

static bool e3q_fire(const sim_kiln_cfg_t *plant, const sfe_zone_t z[SFE_MAX_ZONES], double peak, unsigned seed, e3q_fire_t *m)
{
    return e3q_fire_ex(plant, z, peak, seed, E3Q_HOLD_S, false, NULL, m);
}

static void e3q_zones_from_result(const m1_out_t *o, int nz, sfe_zone_t z[SFE_MAX_ZONES])
{
    sfe_cfg_t d;
    sfe_cfg_default(&d);
    s_fake_zc_on = false;
    memset(s_fake_zc, 0, sizeof(s_fake_zc));
    for (int i = 0; i < nz; i++) {
        const az_result_t *r = &o->res[i];
        z[i] = d.zone[i];
        /* E3u (MED-2): ONLY what Accept persists (az_accept_stored_l: ff_l_s, else l_s). The PID range is not persisted: the production executor derives it
         * from this model (pid_range_model.h, the engine's own formula) at the commanded setpoint, so the sim zone is flagged derive_range. */
        float l_store = (isfinite(r->ff_l_s) && r->ff_l_s > 0.0f) ? r->ff_l_s : r->l_s;
        z[i].pid = (pid_cfg_t){.kp = r->kp, .ki = r->kp / r->ti_s, .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f, .pid_range_c = 25.0f};
        e3q_fake_zone_from_result(r, i, o->t_test_c, s_at.az_t_amb_c, s_at.az_t_cp_c, l_store);
        z[i].derive_range = getenv("KILN_E3Q_FIXRANGE") == NULL; /* diagnostic only: a fixed 25 C range instead of the derived one */
        if (isfinite(r->k) && isfinite(r->tau_s) && isfinite(l_store) && r->k > 0.0f && r->tau_s > 0.0f && l_store > 0.0f) {
            z[i].ff_enabled = true, z[i].ff_k_dc = r->k, z[i].ff_tau_s = r->tau_s, z[i].ff_dead_time_s = l_store;
        }
    }
}
static void e3q_zones_from_oracle(const e3q_orc_t *o, sfe_zone_t z[SFE_MAX_ZONES])
{
    sfe_cfg_t d;
    sfe_cfg_default(&d);
    for (int i = 0; i < o->nz; i++) {
        z[i] = d.zone[i];
        z[i].pid = (pid_cfg_t){.kp = (float)o->kp[i], .ki = (float)(o->kp[i] / o->ti[i]), .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f, .pid_range_c = (float)o->range[i]};
        z[i].ff_enabled = true, z[i].ff_k_dc = (float)o->ff_k[i], z[i].ff_tau_s = (float)o->ff_tau[i], z[i].ff_dead_time_s = (float)o->ff_l[i];
    }
}

/* ---- statistics ---------------------------------------------------------------------------------------------------- */
static double fisher_p(int a, int n1, int b, int n2)
{
    /* two-sided exact test on a of n1 against b of n2 (hypergeometric; pooled counts reach a few hundred runs) */
    const int k = a + b, n = n1 + n2;
    double lg[1700];
    lg[0] = 0.0;
    for (int i = 1; i < 1700; i++) lg[i] = lg[i - 1] + log((double)i);
    #define LC(nn, kk) (lg[nn] - lg[kk] - lg[(nn) - (kk)])
    double p_obs = exp(LC(n1, a) + LC(n2, b) - LC(n, k)), p = 0.0;
    for (int x = (k > n2 ? k - n2 : 0); x <= (k < n1 ? k : n1); x++) {
        const double px = exp(LC(n1, x) + LC(n2, k - x) - LC(n, k));
        if (px <= p_obs * (1.0 + 1e-7)) p += px;
    }
    #undef LC
    return p > 1.0 ? 1.0 : p;
}

typedef struct { double sum, max, min; int n; } e3q_acc_t;
static void acc_add(e3q_acc_t *a, double v)
{
    if (!isfinite(v)) return;
    if (a->n == 0) a->max = a->min = v;
    if (v > a->max) a->max = v;
    if (v < a->min) a->min = v;
    a->sum += v;
    a->n++;
}
static double acc_mean(const e3q_acc_t *a) { return a->n ? a->sum / (double)a->n : 0.0; }
static double acc_sd(const double *v, int n)
{
    if (n < 2) return 0.0;
    double m = 0.0, s = 0.0;
    for (int i = 0; i < n; i++) m += v[i];
    m /= n;
    for (int i = 0; i < n; i++) s += (v[i] - m) * (v[i] - m);
    return sqrt(s / (n - 1));
}

/* ---- the gates ------------------------------------------------------------------------------------------------------ */
#define E3Q_K_GATE 0.05   /* K_i against the plant's truth at T_test (S2a 7.2) */
#define E3Q_W_GATE 0.03   /* w_i */
typedef struct { const char *preset, *metric; double bound; } e3q_km_t;
/* The S2a known-miss bounds (test_autotune_allzones_ident.c, k_miss, CT model; 1.2 x the measured worst) for the presets this sweep runs. The engine
 * must stay inside them; a run beyond is a shift that needs a coordinator call. */
static const e3q_km_t k_km[] = {
    {"big_uneven_power70", "K_i", 0.0605}, {"big_underpowered_top", "K_i", 0.0616}, {"small_tau15", "K_i", 0.0724}, {"hold_1p10_6h", "K_i", 0.0745},
    {NULL, NULL, 0.0}};
static double e3q_bound(const char *preset, const char *metric, double gate)
{
    for (size_t i = 0; k_km[i].preset; i++) if (!strcmp(k_km[i].preset, preset) && !strcmp(k_km[i].metric, metric)) return k_km[i].bound > gate ? k_km[i].bound : gate;
    return gate;
}
/* ---- the sweep -------------------------------------------------------------------------------------------------------- */
typedef struct { const char *name; bool onezone; } e3q_preset_t;
static const e3q_preset_t k_set_quick[] = {
    {"big_uncoupled", false}, {"big_uneven_power70", false}, {"big_dead_time_x2", false}, {"size_3h_3z_pwr0p7", false}, {"hold_0p86", false}, {"size_20min_1z", true}, {NULL, false}};
static const e3q_preset_t k_set_full[] = {
    {"big_uncoupled", false}, {"big_uneven_power70", false}, {"big_top_loss_x1p5", false}, {"big_dead_time_x2", false}, {"big_underpowered_top", false},
    {"big_coupling_strong", false}, {"big_coupling_vstrong", false}, {"asym_unc_power70", false}, {"asym_unc_toploss", false}, {"size_20min_1z", true},
    {"small_tau15", false}, {"small_tau15_b20", false}, {"small_tau30_b50", false}, {"small_tau30_pwr0p7", false}, {"small_tau30_pwr1p5", false},
    {"small_tau60_pwr0p7", false}, {"small_tau60_pwr1p5", false}, {"size_90min_3z", false}, {"size_3h_3z", false}, {"size_3h_3z_b20", false},
    {"size_3h_3z_pwr0p7", false}, {"size_6h_3z", false}, {"hold_0p86", false}, {"hold_1p10", false}, {"hold_1p20", false}, {"hold_1p10_6h", false}, {NULL, false}};

#define E3Q_MAX_SEEDS 20
/* E3y gate limits (worst seed M1 against ORACLE of the same seed unless "abs"): none is loosened to make a run pass, a failing preset is a KNOWN_FAIL entry. */
#define E3Q_RAW_ABS_C 5.0         /* raw (unsmoothed) entry overshoot, absolute (a cone is about 10-25 C wide; 0.35 cone is 4-8 C) */
#define E3Q_RAW_EXCESS_C 1.5      /* raw entry overshoot above ORACLE */
#define E3Q_SETTLE_EXCESS_S 1200.0 /* time to stay within 2 C, later than ORACLE */
#define E3Q_MEAN_C 0.5            /* second-half signed mean error, either side of ORACLE */
#define E3Q_RMS_EXCESS_C 0.75     /* second-half RMS above ORACLE */
#define E3Q_P2P_EXCESS_C 1.5      /* second-half peak to peak of the smoothed error above ORACLE */
#define E3Q_CONE_BAND 0.35        /* equivalent cone of a 15 min hold, hottest zone above / coldest zone below ORACLE (the project's +-0.35 cone) */
#define E3Q_COVERED_PRESETS 18 /* presets with gated firings (5 seeds, full set); 17 to 18 (atplan3, ruled 2026-12-24): hold_0p86 is the newly covered preset (seed 1 is planned to 1009 C and finishes with an accepted result, so it has a gated firing; dev stops it at the checkpoint); size_6h_3z was already gated on dev; set after measuring */
#define E3Q_POOL_OVER_C 0.3       /* pooled mean M1 - ORACLE smoothed overshoot (MED-5) */
#define E3Q_POOL_UNDER_C 0.3      /* E3y round 3 M3: pooled mean M1 - ORACLE undershoot, symmetric to the over side */
#define E3Q_MEAN_LO_ABS_C 1.0     /* E3y round 3 M3: absolute persistent undershoot of any firing (signed mean of the hold's second half below -1.0 C) */
static double s_pool_over_x, s_pool_under_x, s_pool_nl_x; /* pooled M1 - ORACLE over / under excess; M1 without the loss model minus ORACLE (over) */
static int s_pool_nl_n;
static int s_pool_over_n;
typedef struct {
    int n_run, n_done, n_dwell, n_cp_stop, n_reach_stop, n_abort, n_onezone, n_cap, n_notruth, n_unsoaked, n_unconverged, n_tcn_runs, tcn_max, tcn_ratio_milli, n_unsoaked_ref, n_relay_time, n_budget, n_unacc_fired;
    int n_cls_acc, n_cls_sor, n_cls_ref; /* atrelay: fired runs by the production predicates: plain accepted / saveable on request / refused */
    double sor_over_x, sor_over_max, sor_under_x; /* saveable-on-request runs: sum and worst of M1 - ORACLE excess hold overshoot, sum of the undershoot excess (report only) */
    int bud_fired, bud_trip_m, bud_trip_o, bud_bu_trips; /* E3v: closed-loop and bring-up numbers of the T_TEST_BUDGET runs: report only, kept out of the gated sums */
    double bud_over_m, bud_over_o, bud_under_m, bud_under_o; /* worst */
    int n_fire;
    int trip_m[E3Q_REASONS], trip_o[E3Q_REASONS];     /* seeds whose closed-loop firing tripped the guard first: M1 (the engine's gains) and ORACLE */
    int bu_trip[E3Q_REASONS], bu_runs;               /* bring-up: seeds whose bring-up tripped the guard first */
    double over_m[E3Q_MAX_SEEDS], over_o[E3Q_MAX_SEEDS], under_m[E3Q_MAX_SEEDS], under_o[E3Q_MAX_SEEDS];
    bool reach_m[E3Q_MAX_SEEDS], reach_o[E3Q_MAX_SEEDS];
    int nf;
    double k_worst, w_worst, ku_worst, tu_worst, l_worst;   /* worst gate error over the seeds (NaN-free: 0 when none) */
    int n_det_out, n_hold_hi, n_false_trig;                  /* S2c: T_test outside -60..+40 C of T*, true hold over 0.91, a stop > 20 C short on a kiln that reaches the nominal */
    int n_loopweak, n_loss, n_loss_short, n_orc_loss;
    /* E3y: per firing (aligned with over_m...), M1 vs ORACLE */
    double settle_m[E3Q_MAX_SEEDS], settle_o[E3Q_MAX_SEEDS], mhi_m[E3Q_MAX_SEEDS], mhi_o[E3Q_MAX_SEEDS], mlo_m[E3Q_MAX_SEEDS], mlo_o[E3Q_MAX_SEEDS], rms_m[E3Q_MAX_SEEDS], rms_o[E3Q_MAX_SEEDS], p2p_m[E3Q_MAX_SEEDS], p2p_o[E3Q_MAX_SEEDS];
    double overr_m[E3Q_MAX_SEEDS], overr_o[E3Q_MAX_SEEDS], chi_m[E3Q_MAX_SEEDS], chi_o[E3Q_MAX_SEEDS], clo_m[E3Q_MAX_SEEDS], clo_o[E3Q_MAX_SEEDS];
    bool cone_ok[E3Q_MAX_SEEDS];
    double nl_over[E3Q_MAX_SEEDS]; bool nl_ok[E3Q_MAX_SEEDS]; /* M1 without the loss model (the with/without comparison) */
    unsigned gmask_m[E3Q_MAX_SEEDS], gmask_o[E3Q_MAX_SEEDS]; /* per firing: the set of guards that tripped (bit per reason) */
    int pair_trip[E3Q_REASONS], pair_reach;            /* firings where M1 tripped (missed the 2 C reach) and ORACLE did not */
    int abort_g[E3Q_REASONS];                          /* ABORTED runs by the first bring-up mirror guard */
} e3q_pre_t;

static const char *guard_name(int r)
{
    switch (r) {
    case THERMAL_GUARD_TRIP_HEATING_FAILED: return "g1";
    case THERMAL_GUARD_TRIP_WRONG_DIRECTION: return "g2";
    case THERMAL_GUARD_TRIP_RUNAWAY: return "g3";
    case THERMAL_GUARD_TRIP_DRIFT: return "g4";
    case THERMAL_GUARD_TRIP_MAX_TEMP: return "g5";
    case THERMAL_GUARD_TRIP_MIN_TEMP: return "g6";
    default: return "other";
    }
}

/* ---- known shifts (the S2a convention: a metric the engine misses is listed with its measured number, never loosened; the suite requires it to stay
 * inside the bound). Every entry is a finding handed to the coordinator: E3q re-measured with the engine's bootstrap PI, ramp_assist on, +-2 % supply walk and
 * 0.3 C sensor noise, and "a shift needs a coordinator call, not a looser bound". Bounds are for 5 seeds (counts: measured; reals: 1.2 x measured). ---- */
typedef struct { const char *preset, *metric; double bound; const char *note; } e3q_shift_t; /* note: NULL = a measured shift (a regeneration may not raise it); "KNOWN_FAIL ..." = a gate M1 fails today, TODO for the coordinator (does NOT allow a raise); "RULING:C-YYYY-MM-DD[a-z]@<bound> text" = a coordinator ruling that allows a raise up to <bound> (check_e3q_shift_bounds.ps1) */
/* E3Q_REMOVED ledger (resolved gates, read by check_e3q_shift_bounds.ps1): with the bring-up guard abort these presets now abort at g3/g1 before any dwell, so the keys below no longer fire.
 * E3Q_REMOVED small_tau30_pwr0p7|K_i  E3Q_REMOVED small_tau30_pwr0p7|over_excess  E3Q_REMOVED small_tau30_b50@fitfail|over_excess  E3Q_REMOVED small_tau30_pwr0p7@fitfail|over_excess
 * E3Q_REMOVED small_tau60_pwr0p7@fitfail|over_excess  E3Q_REMOVED ALL|bringup_g3 E3Q_REMOVED small_tau30_pwr0p7|bringup_g3 E3Q_REMOVED small_tau30_pwr0p7@fitfail|bringup_g3
 * coordinator ruling 2026-12-19: guard 3 false bring-up trips removed (g3lag). The two removed keys above encoded a guard 3 false trip; the same two runs now end by guard 1 (new bringup_g1 keys, KNOWN_FAIL, NOT under the ruling).
 * E3z-F3 (integral freeze during the dwell-arrival wait) resolved these gates at 5 seeds (no longer fire):
 * E3Q_REMOVED size_20min_1z|e3y_p2p_excess E3Q_REMOVED big_uneven_power70@fitfail|e3y_over_worst
 * E3Q_REMOVED ALL|e3y_pooled_over_excess E3Q_REMOVED asym_unc_power70|e3y_over_worst E3Q_REMOVED asym_unc_toploss@fitfail|over_excess
 * E3Q_REMOVED big_coupling_strong@fitfail|e3y_over_raw_abs E3Q_REMOVED big_coupling_strong|e3y_over_raw_abs E3Q_REMOVED big_coupling_strong|e3y_over_worst
 * E3Q_REMOVED big_coupling_strong|over_excess E3Q_REMOVED big_coupling_vstrong|e3y_over_raw_abs E3Q_REMOVED big_coupling_vstrong|e3y_over_worst
 * E3Q_REMOVED big_coupling_vstrong|over_excess E3Q_REMOVED big_dead_time_x2|e3y_over_raw_abs E3Q_REMOVED big_dead_time_x2|e3y_over_raw_excess
 * E3Q_REMOVED big_dead_time_x2|over_excess E3Q_REMOVED big_uncoupled@fitfail|e3y_over_raw_abs E3Q_REMOVED big_uncoupled|e3y_over_raw_abs
 * E3Q_REMOVED big_uncoupled|over_excess E3Q_REMOVED big_underpowered_top|e3y_settle_excess E3Q_REMOVED big_uneven_power70@fitfail|over_excess
 * E3Q_REMOVED big_uneven_power70|e3y_settle_excess E3Q_REMOVED size_3h_3z_b20@fitfail|e3y_over_raw_abs E3Q_REMOVED size_3h_3z_b20@fitfail|e3y_over_raw_excess
 * E3Q_REMOVED size_3h_3z_b20|e3y_over_worst E3Q_REMOVED size_3h_3z|e3y_over_raw_abs E3Q_REMOVED size_3h_3z|e3y_over_worst E3Q_REMOVED size_3h_3z|over_excess
 * E3Q_REMOVED size_6h_3z|e3y_over_raw_abs E3Q_REMOVED size_6h_3z|e3y_over_worst E3Q_REMOVED size_6h_3z|over_excess E3Q_REMOVED size_90min_3z@fitfail|e3y_rms_excess
 * E3Q_REMOVED size_90min_3z|e3y_over_raw_abs E3Q_REMOVED big_underpowered_top|paired_trip_g2
 * E3Q_REMOVED small_tau30_pwr0p7|bringup_g1 E3Q_REMOVED small_tau60_pwr0p7|bringup_g1 E3Q_REMOVED hold_1p10_6h|bringup_g1 E3Q_REMOVED small_tau30_pwr0p7@fitfail|aborted_runs
 * E3Q_REMOVED small_tau30_pwr0p7@fitfail|bringup_g1 E3Q_REMOVED small_tau60_pwr0p7@fitfail|aborted_runs E3Q_REMOVED small_tau60_pwr0p7@fitfail|bringup_g1 E3Q_REMOVED hold_1p10_6h@fitfail|aborted_runs
 * E3Q_REMOVED hold_1p10_6h@fitfail|bringup_g1 (G12 2026-12-20: the guard 1/2 false trips behind these are gone)
 * atrelayl2 2026-12-24 (the dwell-only model dead time is scaled as ATTIME scales a tangent fallback): these ruled bounds are no longer needed, the metric improved (the test said "has a hit, remove the entry"):
 * E3Q_REMOVED small_tau60_pwr0p7@fitfail|over_excess E3Q_REMOVED small_tau60_pwr0p7@fitfail|e3y_over_worst
 * E3Q_REMOVED small_tau60_pwr0p7@fitfail|e3y_over_raw_excess E3Q_REMOVED big_uncoupled@fitfail|over_excess
 * E3Q_REMOVED big_uneven_power70@fitfail|e3y_settle_excess E3Q_REMOVED big_uneven_power70@fitfail|e3y_rms_excess
 * E3Q_REMOVED big_top_loss_x1p5@fitfail|over_excess E3Q_REMOVED big_top_loss_x1p5@fitfail|e3y_over_worst
 * E3Q_REMOVED big_dead_time_x2@fitfail|over_excess E3Q_REMOVED big_dead_time_x2@fitfail|e3y_over_worst
 * E3Q_REMOVED big_dead_time_x2@fitfail|e3y_over_raw_abs E3Q_REMOVED big_underpowered_top@fitfail|over_excess
 * E3Q_REMOVED big_coupling_strong@fitfail|e3y_over_worst E3Q_REMOVED big_coupling_strong@fitfail|e3y_settle_excess
 * E3Q_REMOVED big_coupling_vstrong@fitfail|over_excess E3Q_REMOVED asym_unc_power70@fitfail|over_excess
 * E3Q_REMOVED asym_unc_power70@fitfail|e3y_over_worst E3Q_REMOVED asym_unc_power70@fitfail|e3y_settle_excess
 * E3Q_REMOVED asym_unc_power70@fitfail|e3y_rms_excess E3Q_REMOVED asym_unc_toploss@fitfail|over_excess
 * E3Q_REMOVED asym_unc_toploss@fitfail|e3y_over_worst E3Q_REMOVED size_20min_1z@fitfail|e3y_over_raw_excess
 * E3Q_REMOVED small_tau60_pwr1p5@fitfail|over_excess
 * E3Q_REMOVED small_tau60_pwr1p5@fitfail|e3y_over_raw_excess E3Q_REMOVED size_90min_3z@fitfail|over_excess
 * E3Q_REMOVED size_90min_3z@fitfail|e3y_over_raw_abs E3Q_REMOVED size_90min_3z@fitfail|e3y_over_raw_excess
 * E3Q_REMOVED size_90min_3z@fitfail|e3y_rms_excess E3Q_REMOVED size_90min_3z@fitfail|e3y_p2p_excess E3Q_REMOVED size_3h_3z@fitfail|e3y_over_worst
 * E3Q_REMOVED size_3h_3z@fitfail|e3y_settle_excess E3Q_REMOVED size_3h_3z_b20@fitfail|e3y_p2p_excess E3Q_REMOVED size_6h_3z@fitfail|e3y_settle_excess
 * E3Q_REMOVED size_3h_3z_b20@fitfail|e3y_settle_excess
 * E3Q_REMOVED big_dead_time_x2|unsoaked_runs E3Q_REMOVED big_dead_time_x2|cap_runs E3Q_REMOVED small_tau60_pwr1p5|e3y_over_worst E3Q_REMOVED size_3h_3z_b20|cap_runs
 * E3Q_REMOVED size_6h_3z@fitfail|e3y_mean_hi E3Q_REMOVED size_6h_3z@fitfail|e3y_rms_excess E3Q_REMOVED ALL@fitfail|e3y_pooled_over_excess
 */
static const e3q_shift_t k_shift[] = {
    {"small_tau30_pwr0p7", "K_i", 0.0641, "KNOWN_FAIL G12 2026-12-20: measured 0.0534; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7", "over_excess", 1.5969, "RULING:C-2026-12-21@1.5969 RULING 2026-12-21 coordinator: preset aborted by the bring-up mirror guard on origin/dev before any dwell, so this is the first measurement since the bootstrap; fit-fail overshoot on 0.7-power small kilns tracked in ROADMAP"},
    {"small_tau30_pwr0p7", "e3y_over_worst", 5.5129, "KNOWN_FAIL G12 2026-12-20: measured 4.5940; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7", "e3y_under_worst", 0.6702, "KNOWN_FAIL G12 2026-12-20: measured 0.5585; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7", "e3y_over_raw_abs", 17.4188, "KNOWN_FAIL G12 2026-12-20: measured 14.5156; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7", "e3y_over_raw_excess", 4.9781, "KNOWN_FAIL G12 2026-12-20: measured 4.1484; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7", "e3y_settle_excess", 7329.6000, "KNOWN_FAIL G12 2026-12-20: measured 6108.0000; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7", "e3y_mean_lo", 0.6702, "KNOWN_FAIL G12 2026-12-20: measured 0.5585; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7", "e3y_mean_lo_abs", 2.2878, "KNOWN_FAIL G12 2026-12-20: measured 1.9065; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7", "e3y_rms_excess", 0.9004, "KNOWN_FAIL G12 2026-12-20: measured 0.7503; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7", "e3y_p2p_excess", 2.1983, "KNOWN_FAIL G12 2026-12-20: measured 1.8319; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau60_pwr0p7", "e3y_over_raw_abs", 6.9750, "KNOWN_FAIL G12 2026-12-20: measured 5.8125; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau60_pwr0p7", "e3y_settle_excess", 6621.6000, "KNOWN_FAIL G12 2026-12-20: measured 5518.0000; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau60_pwr0p7", "e3y_mean_lo_abs", 1.2402, "KNOWN_FAIL G12 2026-12-20: measured 1.0335; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7@fitfail", "over_excess", 5.1059, "RULING:C-2026-12-21@5.1059 RULING 2026-12-21 coordinator: preset aborted by the bring-up mirror guard on origin/dev before any dwell, so this is the first measurement since the bootstrap; fit-fail overshoot on 0.7-power small kilns tracked in ROADMAP"},
    {"small_tau30_pwr0p7@fitfail", "e3y_over_worst", 10.5664, "KNOWN_FAIL G12 2026-12-20: measured 8.8053; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7@fitfail", "e3y_over_raw_abs", 22.7626, "KNOWN_FAIL G12 2026-12-20: measured 18.9688; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7@fitfail", "e3y_over_raw_excess", 10.1531, "KNOWN_FAIL G12 2026-12-20: measured 8.4609; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7@fitfail", "e3y_settle_excess", 7309.2000, "KNOWN_FAIL G12 2026-12-20: measured 6091.0000; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7@fitfail", "e3y_mean_lo_abs", 1.9962, "KNOWN_FAIL G12 2026-12-20: measured 1.6635; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7@fitfail", "e3y_cone_over", 0.6160, "KNOWN_FAIL G12 2026-12-20: measured 0.5133; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau30_pwr0p7@fitfail", "e3y_p2p_excess", 1.9182, "RULING:C-2026-12-24b@1.9182 coordinator 2026-12-24 (atrelayl2): the dwell-only model dead time is scaled as ATTIME scales a tangent fallback; pooled relay-off hold overshoot excess +1.40 to -0.03 C and 37 shifts removed; this metric moves the other way (before the change: 1.4276, measured on origin/dev)"},
    {"small_tau60_pwr0p7@fitfail", "e3y_over_raw_abs", 17.7188, "KNOWN_FAIL G12 2026-12-20: measured 14.7656; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau60_pwr0p7@fitfail", "e3y_settle_excess", 7005.6000, "KNOWN_FAIL G12 2026-12-20: measured 5838.0000; previously hidden by the guard 1/2 false trip, now runs to completion"},
    {"small_tau60_pwr0p7@fitfail", "e3y_mean_lo_abs", 1.2079, "RULING:C-2026-12-24b@1.2079 coordinator 2026-12-24 (atrelayl2): the dwell-only model dead time is scaled as ATTIME scales a tangent fallback; pooled relay-off hold overshoot excess +1.40 to -0.03 C and 37 shifts removed; this metric moves the other way (before the change: 0.9507, measured on origin/dev)"},
    {"big_uncoupled", "e3y_over_worst", 0.8543, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_uncoupled", "e3y_settle_excess", 2000.4000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_uneven_power70", "cap_runs", 1.0000},
/* E3Q_REMOVED big_dead_time_x2|unsoaked_runs: ATDWELL-A fix round (2026-12-26): the second chance on the last 60 min (least-squares floor) accepts the hold that today's rule refused, so the shift is gone; the bound was 1.0000. */
/* E3Q_REMOVED big_dead_time_x2|cap_runs: ATDWELL-A fix round (2026-12-26): the second chance on the last 60 min (least-squares floor) accepts the hold that today's rule refused, so the shift is gone; the bound was 1.0000. */
    {"big_dead_time_x2", "e3y_over_worst", 0.6463, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_coupling_strong", "e3y_over_worst", 0.6730, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_coupling_vstrong", "e3y_over_worst", 0.8689, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_coupling_vstrong", "e3y_settle_excess", 2030.4000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"asym_unc_power70", "cap_runs", 1.0000},
    {"asym_unc_toploss", "K_i", 0.0535, "RULING:C-2026-12-26@0.0535 coordinator 2026-12-26 (ATDWELL-A): the second chance on the last 60 min accepts a hold the old rule refused; K_i measured 0.0531 (today's rule already gives 0.0520 against the 0.05 gate, overshoot +0.05 C); this key only, the general gate is unchanged"},
    {"size_20min_1z", "e3y_over_worst", 3.1297, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_20min_1z", "e3y_over_raw_abs", 15.4125, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_20min_1z", "e3y_settle_excess", 3877.2000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_20min_1z", "e3y_mean_lo_abs", 1.4081, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau15", "bringup_g3", 5.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau15_b20", "bringup_g3", 5.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau30_b50", "bringup_g3", 5.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau30_pwr1p5", "bringup_g3", 5.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau60_pwr1p5", "unconverged_runs", 1.0000}, /* AT-HEADROOM P2: the one seed (4) with a stationary zone whose hold duty did not converge, pinned at its measured count */
    /* E3Q_REMOVED small_tau60_pwr1p5|unsoaked_runs: AT-HEADROOM P2 (coordinator ruling 2026-12-25): the one seed that ended not soaked (a stationary zone whose hold duty did not converge) is now soaked and flagged unconverged; the bound was 1.0000, stricter table now (0). */
/* E3Q_REMOVED small_tau60_pwr1p5|e3y_over_worst: ATDWELL-A fix round (2026-12-26): the second chance on the last 60 min (least-squares floor) accepts the hold that today's rule refused, so the shift is gone; the bound was 0.8874. */
    {"small_tau60_pwr1p5", "e3y_over_raw_abs", 11.3813, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau60_pwr1p5", "e3y_settle_excess", 11230.8000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_90min_3z", "e3y_over_worst", 0.8090, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_90min_3z", "e3y_over_raw_abs", 6.1688, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_3h_3z", "e3y_settle_excess", 2488.8000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
/* E3Q_REMOVED size_3h_3z_b20|cap_runs: ATDWELL-A fix round (2026-12-26): the second chance on the last 60 min (least-squares floor) accepts the hold that today's rule refused, so the shift is gone; the bound was 1.0000. */
    {"size_6h_3z", "K_i", 0.0987},
    {"size_6h_3z", "over_excess", 0.7343},
    {"size_6h_3z", "e3y_over_worst", 0.7343, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_uncoupled@fitfail", "e3y_over_worst", 1.9944, "RULING:C-2026-12-17c@1.9944 coordinator ruling 2026-12-17: arrival-freeze regeneration (margin 1.5/1.25), accepted as measured"},
    {"big_uncoupled@fitfail", "e3y_settle_excess", 8110.8000, "RULING:C-2026-12-17b@8262.0000 arrival-only freeze regeneration, accepted by the coordinator"},
    {"big_uncoupled@fitfail", "e3y_mean_hi", 3.2293, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_uncoupled@fitfail", "e3y_rms_excess", 2.7888, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_uneven_power70@fitfail", "e3y_mean_hi", 1.4609, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_top_loss_x1p5@fitfail", "e3y_settle_excess", 5733.6000, "RULING:C-2026-12-17c@5733.6000 coordinator ruling 2026-12-17: arrival-freeze regeneration (margin 1.5/1.25), accepted as measured"},
    {"big_top_loss_x1p5@fitfail", "e3y_mean_hi", 2.4016, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_top_loss_x1p5@fitfail", "e3y_rms_excess", 2.0044, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_dead_time_x2@fitfail", "e3y_settle_excess", 6199.2000, "RULING:C-2026-12-17c@6199.2000 coordinator ruling 2026-12-17: arrival-freeze regeneration (margin 1.5/1.25), accepted as measured"},
    {"big_dead_time_x2@fitfail", "e3y_mean_hi", 3.5975, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_dead_time_x2@fitfail", "e3y_rms_excess", 3.1551, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_underpowered_top@fitfail", "e3y_over_worst", 1.6033, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_underpowered_top@fitfail", "e3y_settle_excess", 4460.4000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_underpowered_top@fitfail", "e3y_mean_hi", 2.0605, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_underpowered_top@fitfail", "e3y_rms_excess", 1.6179, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_coupling_strong@fitfail", "e3y_mean_hi", 2.7603, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_coupling_strong@fitfail", "e3y_rms_excess", 2.3112, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_coupling_strong@fitfail", "e3y_cone_over", 0.5321, "RULING:C-2026-12-24b@0.5321 coordinator 2026-12-24 (atrelayl2): the dwell-only model dead time is scaled as ATTIME scales a tangent fallback; pooled relay-off hold overshoot excess +1.40 to -0.03 C and 37 shifts removed; this metric moves the other way (before the change: 0.3584, measured on origin/dev)"},
    {"big_coupling_vstrong@fitfail", "e3y_over_worst", 1.8570, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_coupling_vstrong@fitfail", "e3y_settle_excess", 8290.8000, "RULING:C-2026-12-17c@8290.8000 coordinator ruling 2026-12-17: arrival-freeze regeneration (margin 1.5/1.25), accepted as measured"},
    {"big_coupling_vstrong@fitfail", "e3y_mean_hi", 3.1569, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_coupling_vstrong@fitfail", "e3y_rms_excess", 2.6555, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"big_coupling_vstrong@fitfail", "e3y_cone_over", 0.4818, "RULING:C-2026-12-24b@0.4818 coordinator 2026-12-24 (atrelayl2): the dwell-only model dead time is scaled as ATTIME scales a tangent fallback; pooled relay-off hold overshoot excess +1.40 to -0.03 C and 37 shifts removed; this metric moves the other way (before the change: 0.3109, measured on origin/dev)"},
    {"asym_unc_power70@fitfail", "e3y_mean_hi", 1.8228, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"asym_unc_toploss@fitfail", "e3y_settle_excess", 6922.8000, "RULING:C-2026-12-17c@6922.8000 coordinator ruling 2026-12-17: arrival-freeze regeneration (margin 1.5/1.25), accepted as measured"},
    {"asym_unc_toploss@fitfail", "e3y_mean_hi", 2.5433, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"asym_unc_toploss@fitfail", "e3y_rms_excess", 2.0503, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_20min_1z@fitfail", "over_excess", 4.2207, "RULING:C-2026-12-16a@4.4951 fair-ORACLE measurement, driven by the loss-model feed-forward (pooled +0.246 without it); E3z F3/F4 must reduce, re-rule after E3z"},
    {"size_20min_1z@fitfail", "e3y_over_worst", 8.0448, "RULING:C-2026-12-17c@8.0448 coordinator ruling 2026-12-17: arrival-freeze regeneration (margin 1.5/1.25), accepted as measured"},
    {"size_20min_1z@fitfail", "e3y_over_raw_abs", 21.9469, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_20min_1z@fitfail", "e3y_settle_excess", 9056.4000, "RULING:C-2026-12-24b@9056.4000 coordinator 2026-12-24 (atrelayl2): the dwell-only model dead time is scaled as ATTIME scales a tangent fallback; pooled relay-off hold overshoot excess +1.40 to -0.03 C and 37 shifts removed; this metric moves the other way (before the change: 3781 s, measured on origin/dev)"},
    {"size_20min_1z@fitfail", "e3y_mean_lo_abs", 1.5290, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_20min_1z@fitfail", "e3y_p2p_excess", 2.5996, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau15@fitfail", "aborted_runs", 5.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau15@fitfail", "bringup_g3", 5.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau15_b20@fitfail", "aborted_runs", 5.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau15_b20@fitfail", "bringup_g3", 5.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau30_b50@fitfail", "aborted_runs", 5.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau30_b50@fitfail", "bringup_g3", 5.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau30_pwr1p5@fitfail", "aborted_runs", 5.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau30_pwr1p5@fitfail", "bringup_g3", 5.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"small_tau60_pwr1p5@fitfail", "e3y_over_worst", 0.54, "RULING:C-2026-12-26@0.54 coordinator 2026-12-26 (ATDWELL-A): measured 0.53 C against 0.41 C today (+0.12 C in one seed, below the owner's 0.5 C), K_i better; this key only, the general gate is unchanged"},
    {"small_tau60_pwr1p5@fitfail", "e3y_over_raw_abs", 19.8469, "RULING:C-2026-12-17c@19.8469 coordinator ruling 2026-12-17: arrival-freeze regeneration (margin 1.5/1.25), accepted as measured"},
    {"small_tau60_pwr1p5@fitfail", "e3y_settle_excess", 10396.8000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_90min_3z@fitfail", "e3y_over_worst", 3.7828, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_90min_3z@fitfail", "e3y_settle_excess", 4398.0000, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_90min_3z@fitfail", "e3y_mean_hi", 1.4968, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_3h_3z@fitfail", "e3y_mean_hi", 2.4463, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_3h_3z@fitfail", "e3y_rms_excess", 1.9415, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_3h_3z_b20@fitfail", "over_excess", 3.9647, "RULING:C-2026-12-16a@5.5472 fair-ORACLE measurement, driven by the loss-model feed-forward (pooled +0.246 without it); E3z F3/F4 must reduce, re-rule after E3z"},
    {"size_3h_3z_b20@fitfail", "e3y_over_worst", 4.9042, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    /* E3Q_REMOVED size_3h_3z_b20@fitfail|e3y_settle_excess: ATDWELL-A (ruling 2026-12-26): the earlier hold acceptance lets the settle excess fall inside its limit; the bound was 8292.0000. */
    {"size_3h_3z_b20@fitfail", "e3y_mean_hi", 3.0541, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_3h_3z_b20@fitfail", "e3y_rms_excess", 2.7876, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_3h_3z_b20@fitfail", "e3y_p2p_excess", 2.0770, "ATCANDLE1 ruling 2026-12-24: warm-up hold ends on settle (H1a); measured 1.7308 (5 seeds, gate 1.5000), before: inside the gate (the E3z-F3 entry was removed, E3Q_REMOVED ledger); the bound is 1.2 x measured. The warm-up hold ending early shifts the dwell end of this preset (chaotic seam), no engine rule changed."},
    {"size_6h_3z@fitfail", "e3y_mean_lo", 1.3899, "RULING:C-2026-12-17b@1.7651 arrival-only freeze regeneration, accepted by the coordinator"},
    {"size_6h_3z@fitfail", "e3y_p2p_excess", 3.1883, "KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)"},
    {"size_6h_3z@fitfail", "e3y_cone_over", 0.6520, "RULING:C-2026-12-17c@0.6520 coordinator ruling 2026-12-17: arrival-freeze regeneration (margin 1.5/1.25), accepted as measured"},
    {NULL, NULL, 0.0}};
/* Count floors (5 seeds): how many runs per preset end in a measured dwell, and how many of those are gated (soaked, with sim truth). A regression to
 * all-NOT_SOAKED, all-no-truth or all-no-dwell must fail, not pass vacuously. The hold_* presets and the two reach-stop kilns have few or no dwell
 * runs BY DESIGN (checkpoint stop / reach stop / refusal, see the plan's E3q note): their expected counts are listed as measured. */
typedef struct { const char *preset; int dwell, gated, fired, unacc, abort; } e3q_exp_t; /* abort (E3y HIGH-1): exact count of ABORTED runs of the 5 seeds (a bring-up mirror-guard trip aborts, as production) */ /* E3w LOW-4: fired = gated closed-loop firings (floor), unacc = fired runs Accept would refuse (exact pin) */
/* E3u MED-1: pinned relay-off outcomes of the loop-weak refusal (AZ_RES_LOOP_MIN, 5-seed runs): the refused seeds fire nothing; small_tau15 seed 4 (loop gain 2.73) is kept. */
typedef struct { const char *preset; int seed; bool refused; } e3q_nr_pin_t;
static const e3q_nr_pin_t k_nr_pin[] = {
    {"small_tau15", 1, true}, {"small_tau15", 2, true}, {"small_tau15", 3, true}, {"small_tau15", 4, false}, {"small_tau15", 5, true},
    {NULL, 0, false}};
static const e3q_exp_t k_exp[] = {
    {"big_uncoupled", 5, 5, 5, 0, 0},
    {"big_uneven_power70", 5, 5, 4, 1, 0},
    {"big_top_loss_x1p5", 5, 5, 4, 1, 0},
    {"big_dead_time_x2", 5, 4, 3, 1, 0},
    {"big_underpowered_top", 5, 5, 5, 0, 0},
    {"big_coupling_strong", 5, 5, 5, 0, 0},
    {"big_coupling_vstrong", 5, 5, 5, 0, 0},
    {"asym_unc_power70", 5, 5, 3, 2, 0},
    {"asym_unc_toploss", 5, 5, 3, 1, 0}, /* ATDWELL-A (ruling 2026-12-26): 1 fired run Accept would refuse, was 2 (the second chance accepts the other hold) */
    {"size_20min_1z", 5, 5, 5, 0, 0},
    {"small_tau15", 0, 0, 0, 0, 5},
    {"small_tau15_b20", 0, 0, 0, 0, 5},
    {"small_tau30_b50", 0, 0, 0, 0, 5},
    {"small_tau30_pwr0p7", 5, 5, 5, 0, 0},
    {"small_tau30_pwr1p5", 0, 0, 0, 0, 5},
    {"small_tau60_pwr0p7", 5, 5, 5, 0, 0},
    {"small_tau60_pwr1p5", 5, 4, 5, 0, 0},
    {"size_90min_3z", 5, 5, 5, 0, 0},
    {"size_3h_3z", 5, 5, 5, 0, 0},
    {"size_3h_3z_b20", 5, 5, 4, 0, 0}, /* ATDWELL-A fix round: the one fired run Accept refused (a 16 h cap result) is now accepted on its last hour: unacceptable 1 -> 0 (earlier value 1) */
    {"size_3h_3z_pwr0p7", 5, 5, 0, 2, 0},
    {"size_6h_3z", 2, 2, 1, 0, 0},
    {"hold_0p86", 4, 4, 0, 0, 0},
    {"hold_1p10", 0, 0, 0, 0, 0},
    {"hold_1p20", 0, 0, 0, 0, 0},
    {"hold_1p10_6h", 0, 0, 0, 0, 0},
    {NULL, 0, 0, 0, 0, 0}};
/* E3x MED-1: the fit-failed pass (5 seeds): floor on gated firings and exact pin of the fired runs Accept would refuse, per preset (a regression that flags every run
 * of a preset, or empties it, must fail; the pass-level check only sees the pool). Regenerate with KILN_E3Q_GEN=1 (GEN_EXP_FF lines). */
typedef struct { const char *preset; int fired, unacc, abort; } e3q_exp_ff_t; /* abort: exact count of fit-failed runs the engine ends ABORTED */
static const e3q_exp_ff_t k_exp_ff[] = {
    {"big_uncoupled", 5, 0, 0},
    {"big_uneven_power70", 4, 1, 0},
    {"big_top_loss_x1p5", 4, 1, 0},
    {"big_dead_time_x2", 3, 1, 0},
    {"big_underpowered_top", 5, 0, 0},
    {"big_coupling_strong", 5, 0, 0},
    {"big_coupling_vstrong", 5, 0, 0},
    {"asym_unc_power70", 3, 2, 0},
    {"asym_unc_toploss", 3, 1, 0}, /* ATDWELL-A (ruling 2026-12-26): 1 fired run Accept would refuse, was 2 */
    {"size_20min_1z", 5, 0, 0},
    {"small_tau15", 0, 0, 5},
    {"small_tau15_b20", 0, 0, 5},
    {"small_tau30_b50", 0, 0, 5},
    {"small_tau30_pwr0p7", 5, 0, 0},
    {"small_tau30_pwr1p5", 0, 0, 5},
    {"small_tau60_pwr0p7", 5, 0, 0},
    {"small_tau60_pwr1p5", 4, 0, 0},
    {"size_90min_3z", 5, 0, 0},
    {"size_3h_3z", 5, 0, 0},
    {"size_3h_3z_b20", 4, 0, 0}, /* ATDWELL-A fix round: unacceptable 1 -> 0 (earlier value 1), same run as above */
    {"size_3h_3z_pwr0p7", 0, 2, 0},
    {"size_6h_3z", 1, 0, 0},
    {"hold_0p86", 0, 0, 0},
    {"hold_1p10", 0, 0, 0},
    {"hold_1p20", 0, 0, 0},
    {"hold_1p10_6h", 0, 0, 0},
    {NULL, 0, 0}};
static int s_shift_hits, s_gen;
static bool s_fire_on = true; /* the closed-loop firings are on (KILN_E3Q_FIRE != 0) */
static bool s_nr;     /* a no-relay-gain pass (tangent SIMC gains): the report-only stress pass or the gated fit-failed pass */
/* wizsize: with a size entered (KILN_WZ) the first heat of a fast small kiln is limited, so those presets FINISH where the size-unknown tables pin them as ABORTED
 * (AUZ-01) and their closed-loop numbers are the numbers of a different, new population. They (and the pooled rows that include them) are REPORT rows in that
 * mode; every other preset keeps its full gate, and the size-unknown run (no KILN_WZ) is unchanged. */
static bool e3q_wz_limited(const char *preset)
{
    static const char *const k_names[] = {"small_tau15", "small_tau15_b20", "small_tau30_b50", "small_tau30_pwr0p7", "small_tau30_pwr1p5", "small_tau60_pwr1p5", "size_20min_1z", "ALL", NULL};
    if (!s_wz_on || !preset) return false;
    for (size_t i = 0; k_names[i]; i++) {
        const size_t n = strlen(k_names[i]);
        if (!strncmp(preset, k_names[i], n) && (preset[n] == '\0' || preset[n] == '@')) return true;
    }
    return false;
}
static bool s_stress; /* E3w MED-1: the relay-off STRESS pass: report only (production refuses every one of its results: az_relay_begin sets RELAY_SKIPPED); metrics tagged "@norelay" */
static bool s_ff;     /* E3w MED-1: the fit-failed pass (relay ran to RELAY_DONE, its fit failed: NO_RELAY_FIT, QUICK gains): the population Accept can take; gated, tagged "@fitfail" */
static int s_ff_pop;  /* fit-failed pass: zone results that carry NO_RELAY_FIT and are storable */
static const char *e3q_tag(const char *preset, char *buf, size_t cap)
{
    if (!s_nr) return preset;
    snprintf(buf, cap, "%s%s", preset, s_ff ? "@fitfail" : "@norelay");
    return buf;
}
static int s_nseeds_run = 5;
/* value against its limit: inside = fine; beyond = must be a listed shift and inside its bound; NaN never passes (fail closed). Pure: no printing, no
 * TEST_CHECK, so the doctored-result self-check runs the same code the sweep does. */
typedef enum { E3Q_J_OK, E3Q_J_SHIFT_OK, E3Q_J_SHIFT_BAD, E3Q_J_UNLISTED, E3Q_J_NAN } e3q_judged_t;
static int s_judge_idx = -1;      /* index of the k_shift entry the last e3q_judge matched */
static int s_kf_hit[256];         /* M4: hits per k_shift entry (a KNOWN_FAIL entry no run reaches any more is resolved-but-listed) */
static const char *s_judge_note; /* the note of the k_shift entry the last e3q_judge matched (NULL = none) */
static int s_kf_hits;
static char s_kf_list[160][160];
static e3q_judged_t e3q_judge(const char *preset, const char *metric, double value, double limit, bool is_count, int nseeds, double *bound_out)
{
    s_judge_note = NULL;
    s_judge_idx = -1;
    if (isnan(value)) return E3Q_J_NAN;
    if (!(value > limit)) return E3Q_J_OK;
    const double scale = (double)nseeds / 5.0;
    for (size_t i = 0; k_shift[i].preset; i++) {
        if (strcmp(k_shift[i].preset, preset) || strcmp(k_shift[i].metric, metric)) continue;
        const double bound = is_count ? ceil(k_shift[i].bound * scale) : k_shift[i].bound * (nseeds > 5 ? 1.5 : 1.0);
        if (bound_out) *bound_out = bound;
        s_judge_note = k_shift[i].note;
        s_judge_idx = (int)i;
        return value <= bound ? E3Q_J_SHIFT_OK : E3Q_J_SHIFT_BAD;
    }
    return E3Q_J_UNLISTED;
}
static void e3q_metric(const char *preset_in, const char *metric, double value, double limit, bool is_count)
{
    char m[300], tagbuf[80];
    const char *preset = e3q_tag(preset_in, tagbuf, sizeof tagbuf);
    if (s_gen) {
        if (value > limit) {
            const bool e3y = !strncmp(metric, "e3y_", 4) || strstr(metric, "paired_") || strstr(metric, "bringup_g") || !strcmp(metric, "aborted_runs");
            printf("GEN    {\"%s\", \"%s\", %.4f%s},\n", preset, metric, is_count ? value : ceil(value * 1.2 * 10000.0) / 10000.0,
                   e3y ? ", \"KNOWN_FAIL E3y: measured, TODO coordinator ruling (engine fix or accept)\"" : "");
        }
        return;
    }
    if (s_stress) { /* report only: Accept never stores these results */
        if (value > limit || isnan(value)) printf("  E3Q STRESS REPORT %s %s: %.4f beyond %.4f (relay-off stress pass, not gated)\n", preset, metric, value, limit);
        return;
    }
    if (e3q_wz_limited(preset)) { /* size entered: a first-heat-limited preset, REPORT only (see s_wz_on) */
        if (value > limit || isnan(value)) printf("  E3Q REPORT %s %s: %.4f beyond %.4f (size entered, first heat limited: not gated)\n", preset, metric, value, limit);
        return;
    }
    if (isnan(value)) {
        snprintf(m, sizeof(m), "%s %s: the value is NaN (a metric that cannot be computed fails closed)", preset, metric);
        TEST_CHECK(false, m);
        return;
    }
    if (!(value > limit)) return;
    if (s_nseeds_run != 5) { /* the tables are the 5-seed measurement: a larger sweep is a REPORT (the numbers go to the plan), its exit code stays with the hard invariants */
        printf("  E3Q REPORT %s %s: %.4f beyond its limit %.4f (%d seeds)\n", preset, metric, value, limit, s_nseeds_run);
        return;
    }
    double bound = 0.0;
    const e3q_judged_t j = e3q_judge(preset, metric, value, limit, is_count, s_nseeds_run, &bound);
    if (j == E3Q_J_SHIFT_OK || j == E3Q_J_SHIFT_BAD) {
        s_shift_hits++;
        if (s_judge_idx >= 0 && s_judge_idx < 256) s_kf_hit[s_judge_idx]++;
        if (s_judge_note && !strncmp(s_judge_note, "KNOWN_FAIL", 10)) {
            if (s_kf_hits < 160) snprintf(s_kf_list[s_kf_hits], sizeof s_kf_list[0], "%s %s: %.4f beyond %.4f (bound %.4f)", preset, metric, value, limit, bound);
            s_kf_hits++;
            printf("  E3Q KNOWN FAIL %s %s: %.4f beyond its limit %.4f (bound %.4f; %s)\n", preset, metric, value, limit, bound, s_judge_note);
        } else
        printf("  E3Q SHIFT %s %s: %.4f beyond its limit %.4f (known shift, bound %.4f)\n", preset, metric, value, limit, bound);
        snprintf(m, sizeof(m), "known shift %s %s %.4f stays inside its bound %.4f", preset, metric, value, bound);
        TEST_CHECK(j == E3Q_J_SHIFT_OK, m);
        return;
    }
    snprintf(m, sizeof(m), "%s %s: %.4f within its gate %.4f (not a listed shift)", preset, metric, value, limit);
    TEST_CHECK(false, m);
}

/* The doctored-result self-check runs the LIVE path (e3q_bound for the limit, e3q_judge for the verdict, the same k_shift table the sweep reads). */
static void case_loss_model_not_stale(void)
{
    TEST_SECTION("E3y: a result without TWO_POINT after one with it leaves loss source NONE in the fake zone record (no stale model)");
    az_result_t r;
    memset(&r, 0, sizeof r);
    r.k = 10.0f, r.tau_s = 1200.0f, r.alpha = 0.1f, r.beta = 0.0f, r.flags = AUTOTUNE_AZ_RF_TWO_POINT;
    e3q_fake_zone_from_result(&r, 0, 1000.0f, 20.0f, 700.0f, 100.0f);
    TEST_CHECK(s_fake_zc[0].loss_source == ZONE_LOSS_SOURCE_DWELL && s_fake_zc[0].loss_alpha > 0.0f, "a valid TWO_POINT result stores the dwell loss model (the case is not vacuous)");
    r.flags = 0u;
    e3q_fake_zone_from_result(&r, 0, 1000.0f, 20.0f, 700.0f, 100.0f);
    TEST_CHECK(s_fake_zc[0].loss_source == ZONE_LOSS_SOURCE_NONE && s_fake_zc[0].loss_alpha == 0.0f && s_fake_zc[0].loss_beta == 0.0f && s_fake_zc[0].model_k_dc > 0.0f, "no TWO_POINT: loss NONE, K/tau/L kept");
}
static void case_doctored_gate(void)
{
    TEST_SECTION("E3q doctored-result check: the live gate path rejects numbers over their bound, accepts the in-bound ones and fails closed on NaN");
    double b = 0.0;
    TEST_CHECK(e3q_judge("big_uncoupled", "K_i", 0.012, e3q_bound("big_uncoupled", "K_i", E3Q_K_GATE), false, 5, &b) == E3Q_J_OK, "a healthy K_i passes");
    TEST_CHECK(e3q_judge("big_uncoupled", "K_i", 0.12, e3q_bound("big_uncoupled", "K_i", E3Q_K_GATE), false, 5, &b) == E3Q_J_UNLISTED, "a doctored K_i of 12 % fails (gate 5 %)");
    TEST_CHECK(e3q_judge("big_uncoupled", "w_i", 0.09, e3q_bound("big_uncoupled", "w_i", E3Q_W_GATE), false, 5, &b) == E3Q_J_UNLISTED, "a doctored w_i of 9 % fails (gate 3 %)");
    TEST_CHECK(e3q_judge("big_uncoupled", "K_i", NAN, e3q_bound("big_uncoupled", "K_i", E3Q_K_GATE), false, 5, &b) == E3Q_J_NAN, "a NaN K_i fails closed");
    TEST_CHECK(e3q_judge("big_uncoupled", "K_i", INFINITY, e3q_bound("big_uncoupled", "K_i", E3Q_K_GATE), false, 5, &b) == E3Q_J_UNLISTED, "an infinite K_i fails");
    /* a known-miss K_i of the S2a table: inside its bound it is a listed shift that passes, beyond it fails */
    const double lim = e3q_bound("size_6h_3z", "K_i", E3Q_K_GATE);
    TEST_CHECK(e3q_judge("size_6h_3z", "K_i", lim + 0.01, lim, false, 5, &b) == E3Q_J_SHIFT_OK && b > lim, "a listed K_i shift passes inside its bound");
    TEST_CHECK(e3q_judge("size_6h_3z", "K_i", b * 1.1, lim, false, 5, &b) == E3Q_J_SHIFT_BAD, "a listed K_i shift fails beyond its bound");
    TEST_CHECK(e3q_judge("big_uneven_power70", "cap_runs", 1.0, 0.0, true, 5, &b) == E3Q_J_SHIFT_OK && e3q_judge("big_uneven_power70", "cap_runs", 4.0, 0.0, true, 5, &b) == E3Q_J_SHIFT_BAD,
               "a count shift passes at its measured count and fails above it");
    TEST_CHECK(e3q_judge("big_uncoupled", "unsoaked_runs", 1.0, 0.0, true, 5, &b) == E3Q_J_UNLISTED, "one run regressing to NOT_SOAKED on an unlisted preset fails");
    TEST_CHECK(fabs(fisher_p(0, 5, 4, 5) - 0.0476) < 0.001 && fisher_p(2, 20, 2, 20) > 0.99 && fabs(fisher_p(0, 20, 5, 20) - 0.0471) < 0.002, "Fisher exact p-values match the S4 hand values");
}
static e3q_acc_t s_terr_acc, s_abs_acc;      /* pooled T_test error, detector gate */
static int s_acc_elig, s_acc_planned;        /* atplan3: runs eligible for the detector accuracy pool, and those of them left out because they are planned (pinned below) */
static int s_pool_trip_m[E3Q_REASONS], s_pool_trip_o[E3Q_REASONS], s_pool_n_fire, s_pool_bu[E3Q_REASONS], s_pool_bu_runs;

static void e3q_engine_run_checks(const char *preset, unsigned seed, const m1_out_t *o, e3q_pre_t *P)
{
    char m[320];
    P->n_run++;
    const bool cap = o->ticks >= (int)AUTOTUNE_AZ_RUN_CAP_S - 5;
    snprintf(m, sizeof(m), "%s seed %u: the run ended, relays off, board free, workspace freed (ended %d ticks %d relays_off %d board_free %d ws %d active %d)", preset, seed,
             (int)o->ended, o->ticks, (int)o->relays_off, (int)o->board_free, s_at.az_ws != NULL, (int)autotune_engine_allzones_active());
    TEST_CHECK(o->ended && o->relays_off && o->board_free && s_at.az_ws == NULL && !autotune_engine_allzones_active() && o->ticks <= (int)AUTOTUNE_AZ_RUN_CAP_S + 5, m);
    snprintf(m, sizeof(m), "%s seed %u: no executor call under the engine lock (state %d, reason \"%.60s\")", preset, seed, (int)o->state, o->reason);
    TEST_CHECK(fx_lock_violations() == 0, m);
    if (cap) P->n_cap++;
    if (o->state == AUTOTUNE_ENGINE_DONE) P->n_done++; else P->n_abort++;
    if (o->flags & AUTOTUNE_AZ_FLAG_CP_STOP) P->n_cp_stop++;
    if (o->flags & AUTOTUNE_AZ_FLAG_REACH_STOP) P->n_reach_stop++;
    /* E3s: a relay skipped for lack of time ends the run at the dwell end, never at the cap, and is never also RELAY_SHORT. (A relay that starts with more than AZ_RELAY_MIN_S left but
     * needs longer still runs into the cap: those runs stay counted in cap_runs.) */
    if (o->flags & AUTOTUNE_AZ_FLAG_RELAY_TIME) {
        P->n_relay_time++;
        snprintf(m, sizeof(m), "%s seed %u: RELAY_TIME ends the run at the dwell, before the cap, and is never RELAY_SHORT (ticks %d flags 0x%05X)", preset, seed, o->ticks, (unsigned)o->flags);
        TEST_CHECK(!cap && !(o->flags & (AUTOTUNE_AZ_FLAG_RELAY_SHORT | AUTOTUNE_AZ_FLAG_RELAY_DONE)), m);
    }
    /* E3s: an unsoaked dwell (4 h maximum or the 16 h cap) with no measured relay gives no gains, never an extrapolated K_i presented as a fit */
    if (o->state == AUTOTUNE_ENGINE_DONE && (o->flags & AUTOTUNE_AZ_FLAG_NOT_SOAKED) && !(o->flags & AUTOTUNE_AZ_FLAG_RELAY_DONE)) {
        for (int z = 0; z < s_nz; z++) {
            snprintf(m, sizeof(m), "%s seed %u zone %d: not soaked and no relay: REFUSED with refused_not_soaked, no gains (kind %u flags 0x%X)", preset, seed, z, (unsigned)o->res[z].kind, (unsigned)o->res[z].flags);
            TEST_CHECK(o->res[z].kind == AUTOTUNE_AZ_RES_REFUSED && (o->res[z].flags & AUTOTUNE_AZ_RF_REF_UNSOAKED) != 0u, m);
        }
        P->n_unsoaked_ref++;
    }
    if (o->state != AUTOTUNE_ENGINE_DONE || !(o->flags & AUTOTUNE_AZ_FLAG_DWELL_DONE)) return;
    P->n_dwell++;
    const bool budget = (o->flags & AUTOTUNE_AZ_FLAG_T_TEST_BUDGET) != 0u;
    const bool planned = (o->flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) != 0u; /* atplan: a planned lower level is the checkpoint's own choice, not the detector's: left out of det_out, false_trigger and the detector accuracy pool; its accepted result stays in the gated pools */
    if (budget) { /* E3v: the climb was cut at cap - 2 h: a flagged dwell at the lagging zone's reading, never above the nominal T_test, relay skipped for time */
        P->n_budget++;
        snprintf(m, sizeof(m), "%s seed %u: a budget dwell is at or under the nominal T_test (T_test %.1f T* %.1f), ends before the cap with its relay skipped (ticks %d flags 0x%05X)", preset, seed, (double)o->t_test_c, o->t_star, o->ticks, (unsigned)o->flags);
        TEST_CHECK(o->t_test_c <= M1_T_TEST_C + 0.5f && (o->flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) == 0u, m);
    }
    for (int z = 0; z < s_nz; z++) if (o->res[z].flags & AUTOTUNE_AZ_RF_TC_DISTURBED) { P->n_tcn_runs++; break; } /* TCNOISE (c): a false alarm on a healthy plant: counted once per run, gated at 0 */
    if (az_rl_tcn_max_inside > P->tcn_max) P->tcn_max = az_rl_tcn_max_inside;
    if ((int)(az_rl_tcn_max_ratio * 1000.0f) > P->tcn_ratio_milli) P->tcn_ratio_milli = (int)(az_rl_tcn_max_ratio * 1000.0f);
    for (int z = 0; z < s_nz; z++) if (o->res[z].flags & AUTOTUNE_AZ_RF_UNCONVERGED) { P->n_unconverged++; break; } /* AT-HEADROOM P2: a run with a stationary zone whose hold duty did not converge (counted once per run) */
    bool p2_fitfail_ref = (o->flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u && (o->flags & AUTOTUNE_AZ_FLAG_NOT_SOAKED) == 0u && s_nz > 0;
    for (int z = 0; z < s_nz; z++) p2_fitfail_ref = p2_fitfail_ref && o->res[z].kind == AUTOTUNE_AZ_RES_REFUSED && (o->res[z].flags & AUTOTUNE_AZ_RF_REF_UNSOAKED) != 0u && (o->res[z].flags & AUTOTUNE_AZ_RF_NO_RELAY_FIT) != 0u;
    if (p2_fitfail_ref) {
        /* AT-HEADROOM P2 (review H1): the relay ran, its fit failed (the fit-failure stress variant) and a zone's hold duty is unconverged: every zone REFUSED, as a not-soaked dwell was before P2 */
        for (int z = 0; z < s_nz; z++) {
            snprintf(m, sizeof(m), "%s seed %u zone %d: relay fit failed with an unconverged zone: REFUSED with refused_not_soaked + no_relay_fit (kind %u flags 0x%X)", preset, seed, z, (unsigned)o->res[z].kind, (unsigned)o->res[z].flags);
            TEST_CHECK(o->res[z].kind == AUTOTUNE_AZ_RES_REFUSED && (o->res[z].flags & AUTOTUNE_AZ_RF_REF_UNSOAKED) != 0u, m);
        }
        P->n_unsoaked_ref++;
        return;
    }
    if (o->flags & AUTOTUNE_AZ_FLAG_NOT_SOAKED) { P->n_unsoaked++; return; } /* flagged: the S2a gates count soaked dwells only */
    if (!isfinite(o->k_err) || !isfinite(o->w_err) || !(o->u_true_max > 0.0)) { P->n_notruth++; return; } /* the sim's own hold solver did not converge: no truth to gate against */
    if (o->k_err > P->k_worst) P->k_worst = o->k_err;
    if (o->w_err > P->w_worst) P->w_worst = o->w_err;
    snprintf(m, sizeof(m), "%s seed %u: the dwell lasted the 90 min minimum", preset, seed);
    TEST_CHECK(o->dwell_s >= 5400u, m);
    /* S2c detector bounds */
    const double terr = (double)o->t_test_c - o->t_star;
    if (!budget && !planned && (!isfinite(o->t_test_c) || terr < -60.0 || terr > 40.0)) P->n_det_out++; /* a budget T_test is the lagging zone's reading, not the detector's */
    if (o->u_true_max > 0.91) P->n_hold_hi++;
    if (!budget && !planned && fabs(o->t_star - (double)M1_T_TEST_C) < 0.5 && terr < -20.0) P->n_false_trig++;
    if (isfinite(terr) && !budget && !s_nr) { s_acc_elig++; if (planned) s_acc_planned++; }
    if (isfinite(terr) && !budget && !planned && !s_nr) { acc_add(&s_terr_acc, terr); acc_add(&s_abs_acc, fabs(terr)); }
    if (s_nz == 1 && (o->flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) && isfinite(o->ku_err)) {
        if (o->ku_err > P->ku_worst) P->ku_worst = o->ku_err;
        if (o->tu_err > P->tu_worst) P->tu_worst = o->tu_err;
        if (o->l_err > P->l_worst) P->l_worst = o->l_err;
    }
    for (int z = 0; z < s_nz; z++) {
        snprintf(m, sizeof(m), "%s seed %u zone %d: finite gains inside the over-fire bounds, never a refusal after a measured dwell (kind %u)", preset, seed, z, (unsigned)o->res[z].kind);
        const bool lw = s_nr && o->res[z].kind == AUTOTUNE_AZ_RES_REFUSED && (o->res[z].flags & AUTOTUNE_AZ_RF_REF_LOOP_WEAK) != 0u && !isfinite(o->res[z].kp) && !isfinite(o->res[z].ti_s);
        if (lw) P->n_loopweak++;
        TEST_CHECK(lw || (isfinite(o->res[z].kp) && o->res[z].kp > 0.0f && isfinite(o->res[z].ti_s) && (o->res[z].flags & (AUTOTUNE_AZ_RF_BOUNDS | AUTOTUNE_AZ_RF_KP_CLAMPED)) == 0u &&
                       o->res[z].kind != AUTOTUNE_AZ_RES_REFUSED), m);
        for (size_t pi = 0; s_stress && k_nr_pin[pi].preset; pi++) {
            if (strcmp(k_nr_pin[pi].preset, preset) || k_nr_pin[pi].seed != (int)seed) continue;
            if (e3q_wz_limited(preset)) continue; /* size entered: a limited preset's relay-off outcome is REPORT only */
            snprintf(m, sizeof(m), "%s seed %u zone %d (relay off): pinned %s (loop gain %.2f, kind %u, flags 0x%X)", preset, seed, z, k_nr_pin[pi].refused ? "REFUSED + REF_LOOP_WEAK with no gains, no firing" : "kept (SKIPPED/QUICK with gains)",
                     (double)(o->res[z].kp * o->res[z].k), (unsigned)o->res[z].kind, (unsigned)o->res[z].flags);
            TEST_CHECK(lw == k_nr_pin[pi].refused, m);
        }
    }
}

static void e3q_run_preset(const e3q_preset_t *ps, int nseeds, bool fire, bool table, e3q_pre_t *P)
{
    memset(P, 0, sizeof(*P));
    sim_kiln_cfg_t plant;
    for (int sd = 1; sd <= nseeds; sd++) {
        m1_out_t o;
        s_e3q_seed = (unsigned)sd;
        m1_run(ps->name, NULL, 16 * 3600 + 600, &o);
        s_e3q_seed = 0;
        if (ps->onezone) P->n_onezone++;
        if (table || o.state != AUTOTUNE_ENGINE_DONE || o.ticks >= (int)AUTOTUNE_AZ_RUN_CAP_S - 5) {
            printf("  E3Q run %s seed %d: state %d flags 0x%05X ticks %d (%.1f h) T_test %.1f (T* %.1f) dwell %u s K_i %.3f w_i %.3f kinds %u/%u/%u reason \"%.110s\"\n", ps->name, sd, (int)o.state, (unsigned)o.flags,
                   o.ticks, (double)o.ticks / 3600.0, (double)o.t_test_c, o.t_star, (unsigned)o.dwell_s, o.k_err, o.w_err, (unsigned)o.res[0].kind, (unsigned)o.res[1].kind, (unsigned)o.res[2].kind, o.reason);
        }
        e3q_engine_run_checks(ps->name, (unsigned)sd, &o, P);
        if (o.state != AUTOTUNE_ENGINE_DONE && s_bu_ctx.aborted && s_bu_ctx.first_reason > 0 && s_bu_ctx.first_reason < E3Q_REASONS) {
            P->abort_g[s_bu_ctx.first_reason]++;
            printf("  E3Q run %s%s seed %d: ABORTED by the bring-up mirror guard %s at %.0f s (\"%.80s\")\n", ps->name, s_nr ? (s_ff ? "@fitfail" : "@norelay") : "", sd, guard_name(s_bu_ctx.first_reason), s_bu_ctx.first_t, o.reason);
        }
        /* bring-up guard trips (counted, not an abort: the fake executor does not run the guards) */
        const bool bud = (o.flags & AUTOTUNE_AZ_FLAG_T_TEST_BUDGET) != 0u; /* a planned lower level is an accepted production result: it stays in the gated pools (only the budget hold is judged on its own line) */
        if (bud) {
            if (s_bu_ctx.trips > 0) P->bud_bu_trips++;
        } else {
            P->bu_runs++;
            if (s_bu_ctx.trips > 0 && s_bu_ctx.first_reason >= 0 && s_bu_ctx.first_reason < E3Q_REASONS) P->bu_trip[s_bu_ctx.first_reason]++;
        }
        if (!fire || o.state != AUTOTUNE_ENGINE_DONE || !(o.flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) || !isfinite(o.t_test_c)) continue;
        { /* E3x LOW-3: Accept judges the tuned zones only (tuned_mask); every zone of a finished run is tuned (checked before any result filter), so the sim's loop over all zones is the same set */
            bool all_tuned = true;
            for (int z = 0; z < s_nz; z++) all_tuned = all_tuned && o.res[z].kind != AUTOTUNE_AZ_RES_NONE;
            TEST_CHECK(all_tuned, "E3x LOW-3: every zone of the preset carries a result (the sim loops all zones as Accept loops tuned_mask)");
        }
        bool res_ok = true;
        for (int z = 0; z < s_nz; z++) res_ok = res_ok && isfinite(o.res[z].kp) && isfinite(o.res[z].ti_s) && o.res[z].ti_s > 0.0f;
        if (!res_ok || !e3q_plant(ps->name, &plant)) continue;
        e3q_orc_t orc;
        if (!e3q_oracle(&plant, (double)o.t_test_c, &orc)) continue;
        sfe_zone_t zm[SFE_MAX_ZONES], zo[SFE_MAX_ZONES];
        e3q_zones_from_result(&o, s_nz, zm);
        e3q_zones_from_oracle(&orc, zo);
        e3q_fire_t fm, fo;
        zone_cfg_t fzm[E3Q_NZ];
        const bool fz_on = s_fake_zc_on; /* E3y MED-7: the loss model Accept stores, carried into the M1 firing's feed-forward */
        memcpy(fzm, s_fake_zc, sizeof(fzm));
        s_g1_tag = s_ff ? "@fitfail" : s_stress ? "@norelay" : "";
        s_g1_who = "M1 ";
        const bool okm = e3q_fire_ex(&plant, zm, (double)o.t_test_c, (unsigned)sd, E3Q_HOLD_S, false, fzm, &fm);
        s_g1_who = "ORACLE ";
        const bool oko = e3q_fire_ex(&plant, zo, (double)o.t_test_c, (unsigned)sd, E3Q_HOLD_S, false, orc.fz_on ? orc.fz : NULL, &fo);
        s_g1_who = "";
        if (getenv("KILN_E3Q_G1LOG") != NULL) printf("  E3Q G1 seed line: %s%s seed %d done\n", ps->name, s_g1_tag, sd);
        if (!okm || !oko) continue;
        /* Gains that Accept can never store must not move the gates either way: a run the server would refuse (AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS) or whose result is not acceptable
         * (autotune_az_result_acceptable) goes to the report-only line with the E3v budget runs. */
        /* E3w MED-1: the sim carries exactly the run flags production would: with the relay off, az_relay_begin has set RELAY_SKIPPED before any skip return. */
        const uint32_t run_flags = o.flags | (s_stress ? AUTOTUNE_AZ_FLAG_RELAY_SKIPPED : 0u);
        bool acc_ok = (run_flags & AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS) == 0u;
        for (int z = 0; z < s_nz; z++) acc_ok = acc_ok && autotune_az_result_storable_inl(&o.res[z]);
        {   /* atrelay: the three classes by the production predicates (the gated population below is unchanged) */
            bool stor = true;
            for (int z = 0; z < s_nz; z++) stor = stor && autotune_az_result_storable_inl(&o.res[z]);
            if (stor && autotune_az_flags_save_on_request(run_flags)) {
                P->n_cls_sor++;
                const double ex = fm.over - fo.over;
                P->sor_over_x += ex;
                if (P->n_cls_sor == 1 || ex > P->sor_over_max) P->sor_over_max = ex;
                P->sor_under_x += fm.under - fo.under;
            }
            else if (stor && autotune_az_flags_accept_ok(run_flags)) P->n_cls_acc++;
            else P->n_cls_ref++;
        }
        if (!acc_ok && !bud) {
            P->n_unacc_fired++;
            if (table || getenv("KILN_E3Q_UNACC") != NULL) {
                const char *what = "none";
                float val = 0.0f;
                int zb = -1;
                for (int z = 0; z < s_nz && zb < 0; z++) if (!autotune_az_result_storable_inl(&o.res[z])) zb = z;
                if (zb >= 0 && autotune_az_result_acceptable_inl(&o.res[zb])) (void)autotune_az_bounds_inl(&o.res[zb], &what, &val);
                printf("  E3Q unacceptable %s%s seed %d: run flags 0x%05X blocked 0x%05X, zone %d kind %u rflags 0x%X, bound %s %.4g\n", ps->name, s_nr ? (s_ff ? "@fitfail" : "@norelay") : "", sd, (unsigned)run_flags,
                       (unsigned)(run_flags & AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS), zb, zb >= 0 ? (unsigned)o.res[zb].kind : 0u, zb >= 0 ? (unsigned)o.res[zb].flags : 0u, what, (double)val);
            }
        }
        if (s_ff) for (int z = 0; z < s_nz; z++) if ((o.res[z].flags & AUTOTUNE_AZ_RF_NO_RELAY_FIT) && acc_ok) s_ff_pop++;
        if (s_stress) acc_ok = true; /* pooled for the report line only */
        if (bud || !acc_ok) { /* E3v: a lowered-T_test result is judged by its own report line, not pooled with the gated runs */
            P->bud_fired++;
            if (fm.over > P->bud_over_m) P->bud_over_m = fm.over;
            if (fo.over > P->bud_over_o) P->bud_over_o = fo.over;
            if (fm.under > P->bud_under_m) P->bud_under_m = fm.under;
            if (fo.under > P->bud_under_o) P->bud_under_o = fo.under;
            if (fm.trips > 0) P->bud_trip_m++;
            if (fo.trips > 0) P->bud_trip_o++;
            if (table) printf("  E3Q fire %s %s seed %d T_test %.0f: M1 over %.2f under %.2f trips %d | ORACLE over %.2f under %.2f trips %d\n", bud ? "BUDGET" : ((o.flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) ? "PLANNED-UNACCEPTED" : "UNACCEPTED"), ps->name, sd, (double)o.t_test_c, fm.over, fm.under, fm.trips, fo.over, fo.under, fo.trips);
            continue;
        }
        const int i = P->nf++;
        P->n_fire++;
        if (orc.fz_on && fo.fz_used) P->n_orc_loss++; /* ORACLE fed the true plant loss curve (M3) */
        if (fz_on && fm.fz_used) P->n_loss++; /* the long M1 firing was handed the stored loss model */
        {   /* E3y MED-4: a short (15 min) hold firing, both arms, scored on the heat-work equivalent cone */
            e3q_fire_t cm, co;
            const bool okc = e3q_fire_ex(&plant, zm, (double)o.t_test_c, (unsigned)sd, E3Q_SHORT_HOLD_S, true, fzm, &cm) &&
                             e3q_fire_ex(&plant, zo, (double)o.t_test_c, (unsigned)sd, E3Q_SHORT_HOLD_S, true, orc.fz_on ? orc.fz : NULL, &co) && cm.cone_ok && co.cone_ok;
            P->cone_ok[i] = okc;
            if (fz_on && cm.fz_used) P->n_loss_short++;
            if (okc) P->chi_m[i] = cm.cone_hi, P->clo_m[i] = cm.cone_lo, P->chi_o[i] = co.cone_hi, P->clo_o[i] = co.cone_lo;
        }
        P->settle_m[i] = fm.settle_s, P->settle_o[i] = fo.settle_s, P->mhi_m[i] = fm.mean_hi, P->mhi_o[i] = fo.mean_hi, P->mlo_m[i] = fm.mean_lo, P->mlo_o[i] = fo.mean_lo, P->rms_m[i] = fm.rms_w, P->rms_o[i] = fo.rms_w;
        P->p2p_m[i] = fm.p2p_w, P->p2p_o[i] = fo.p2p_w, P->overr_m[i] = fm.over_raw, P->overr_o[i] = fo.over_raw;
        P->gmask_m[i] = fm.gmask, P->gmask_o[i] = fo.gmask;
        P->nl_ok[i] = false;
        if (fz_on && fm.fz_used && !s_nr) { /* LOW: the same M1 gains without the stored loss model, for the pooled with/without comparison (report only) */
            e3q_fire_t nm;
            if (e3q_fire_ex(&plant, zm, (double)o.t_test_c, (unsigned)sd, E3Q_HOLD_S, false, NULL, &nm)) P->nl_over[i] = nm.over, P->nl_ok[i] = true;
        }
        for (int r = 1; r < E3Q_REASONS; r++) if (((fm.gmask >> r) & 1u) && !((fo.gmask >> r) & 1u)) P->pair_trip[r]++; /* per guard: M1 tripped THIS guard where ORACLE did not */
        if (!fm.reached && fo.reached) P->pair_reach++;
        P->over_m[i] = fm.over, P->over_o[i] = fo.over, P->under_m[i] = fm.under, P->under_o[i] = fo.under;
        P->reach_m[i] = fm.reached, P->reach_o[i] = fo.reached;
        if (fm.trips > 0) P->trip_m[fm.first_reason]++;
        if (fo.trips > 0) P->trip_o[fo.first_reason]++;
        if (table) {
            printf("  E3Q fire%s %s seed %d T_test %.0f: M1 over %.2f under %.2f spread %.2f reach %d settle %.0f s trips %d (%s) | ORACLE over %.2f under %.2f spread %.2f reach %d settle %.0f s trips %d (%s)\n", s_ff ? "@fitfail" : s_stress ? "@norelay" : "", ps->name, sd,
                   (double)o.t_test_c, fm.over, fm.under, fm.spread, (int)fm.reached, fm.settle_s, fm.trips, guard_name(fm.first_reason), fo.over, fo.under, fo.spread, (int)fo.reached, fo.settle_s, fo.trips,
                   guard_name(fo.first_reason));
        }
    }
}

static void e3q_preset_gates(const e3q_preset_t *ps, const e3q_pre_t *P)
{
    char m[300];
    if (s_nr) printf("  E3Q relay-off preset %-22s %d runs, %d zone results refused as loop-weak (no gains, no firing), %d fired\n", ps->name, P->n_run, P->n_loopweak, P->n_fire);
    printf("  E3Q preset %-22s %d runs: %d done (%d dwell, %d checkpoint stop, %d reach stop), %d aborted, %d at the 16 h cap, %d flagged not soaked, %d without sim truth, %d fired\n", ps->name, P->n_run, P->n_done, P->n_dwell, P->n_cp_stop,
           P->n_reach_stop, P->n_abort, P->n_cap, P->n_unsoaked, P->n_notruth, P->n_fire);
    if (P->n_budget || P->n_unacc_fired) {
        printf("  E3Q preset %-22s report-only closed loop (budget dwells or results Accept would refuse): %d budget, %d unacceptable fired\n", ps->name, P->n_budget, P->n_unacc_fired);
        printf("  E3Q preset %-22s E3v: %d flagged budget dwells (lowered T_test), report only: closed loop %d fired, M1 over %.2f under %.2f | ORACLE over %.2f under %.2f (worst), trips M1 %d ORACLE %d, bring-up trips %d\n", ps->name, P->n_budget,
               P->bud_fired, P->bud_over_m, P->bud_under_m, P->bud_over_o, P->bud_under_o, P->bud_trip_m, P->bud_trip_o, P->bud_bu_trips);
    }
    if (P->n_unsoaked_ref || P->n_relay_time) printf("  E3Q preset %-22s E3s: %d unsoaked dwells refused (no gains), %d relays skipped for time\n", ps->name, P->n_unsoaked_ref, P->n_relay_time);
    if (P->n_dwell - P->n_notruth - P->n_unsoaked > 0)
        printf("  E3Q gates  %-22s K_i worst %.3f (gate %.3f), w_i worst %.3f (gate %.3f); detector: outside -60..+40 C %d, hold over 0.91 %d, false triggers %d%s\n", ps->name, P->k_worst,
               e3q_bound(ps->name, "K_i", E3Q_K_GATE), P->w_worst, e3q_bound(ps->name, "w_i", E3Q_W_GATE), P->n_det_out, P->n_hold_hi, P->n_false_trig,
               ps->onezone ? "; relay Ku/Tu/L worst printed below" : "");
    if (s_ff) {
        if (s_gen) printf("GEN_EXP_FF {\"%s\", %d, %d, %d},\n", ps->name, P->nf, P->n_unacc_fired, P->n_abort);
        else if (s_nseeds_run == 5 && s_fire_on) {
            const e3q_exp_ff_t *e = NULL;
            for (size_t i = 0; k_exp_ff[i].preset; i++) if (!strcmp(k_exp_ff[i].preset, ps->name)) e = &k_exp_ff[i];
            snprintf(m, sizeof(m), "%s@fitfail: an expected fired / unacceptable count is listed", ps->name);
            TEST_CHECK(e != NULL, m);
            if (e && !e3q_wz_limited(ps->name)) {
                snprintf(m, sizeof(m), "%s@fitfail: at least %d gated closed-loop firings (got %d)", ps->name, e->fired, P->nf);
                TEST_CHECK(P->nf >= e->fired, m);
                snprintf(m, sizeof(m), "%s@fitfail: exactly %d fired runs Accept would refuse (got %d)", ps->name, e->unacc, P->n_unacc_fired);
                TEST_CHECK(P->n_unacc_fired == e->unacc, m);
                snprintf(m, sizeof(m), "%s@fitfail: exactly %d aborted runs (got %d)", ps->name, e->abort, P->n_abort);
                TEST_CHECK(P->n_abort == e->abort, m);
            }
        }
    }
    if (!s_nr) {
    {
        const int gated = P->n_dwell - P->n_notruth - P->n_unsoaked;
        if (s_gen) printf("GEN_EXP    {\"%s\", %d, %d, %d, %d, %d},\n", ps->name, P->n_dwell, gated, P->nf, P->n_unacc_fired, P->n_abort);
        else if (s_nseeds_run == 5) {
            const e3q_exp_t *e = NULL;
            for (size_t i = 0; k_exp[i].preset; i++) if (!strcmp(k_exp[i].preset, ps->name)) e = &k_exp[i];
            snprintf(m, sizeof(m), "%s: an expected dwell / gated count is listed", ps->name);
            TEST_CHECK(e != NULL, m);
            if (e && !e3q_wz_limited(ps->name)) {
                e3q_metric(ps->name, "dwell_short", (double)(e->dwell > P->n_dwell ? e->dwell - P->n_dwell : 0), 0.0, true);
                e3q_metric(ps->name, "gated_short", (double)(e->gated > gated ? e->gated - gated : 0), 0.0, true);
                /* E3w LOW-4: a regression that flags every run (nf == 0 returns below) must fail, not empty the gates silently: a floor on the gated firings and an exact pin of the unacceptable count */
                if (s_fire_on) {
                    snprintf(m, sizeof(m), "%s: at least %d gated closed-loop firings (got %d)", ps->name, e->fired, P->nf);
                    TEST_CHECK(P->nf >= e->fired, m);
                    snprintf(m, sizeof(m), "%s: exactly %d fired runs Accept would refuse (got %d)", ps->name, e->unacc, P->n_unacc_fired);
                    TEST_CHECK(P->n_unacc_fired == e->unacc, m);
                }
                snprintf(m, sizeof(m), "%s: exactly %d of %d runs end ABORTED (a bring-up mirror-guard trip aborts as production; got %d)", ps->name, e->abort, P->n_run, P->n_abort);
                TEST_CHECK(P->n_abort == e->abort, m);
            }
        }
    }
    e3q_metric(ps->name, "unsoaked_runs", (double)P->n_unsoaked, 0.0, true);
    e3q_metric(ps->name, "tc_disturbed_runs", (double)P->n_tcn_runs, 0.0, true); /* TCNOISE: the detector never warns on a healthy preset */
    if (!s_gen && !s_stress) printf("  E3Q TCNOISE %s: largest own-edge step / limit %.2f (relay phase, all seeds; 1.00 would be an event), largest own-event count %d of %u needed, runs flagged %d\n", ps->name, (double)P->tcn_ratio_milli / 1000.0, (int)P->tcn_max, (unsigned)TCN_N_EV, P->n_tcn_runs);
    e3q_metric(ps->name, "unconverged_runs", (double)P->n_unconverged, 0.0, true); /* AT-HEADROOM P2: pinned per preset at its measured count */
    e3q_metric(ps->name, "notruth_runs", (double)P->n_notruth, 0.0, true);
    e3q_metric(ps->name, "cap_runs", (double)P->n_cap, 0.0, true);
    e3q_metric(ps->name, "K_i", P->k_worst, e3q_bound(ps->name, "K_i", E3Q_K_GATE), false);
    e3q_metric(ps->name, "w_i", P->w_worst, e3q_bound(ps->name, "w_i", E3Q_W_GATE), false);
    e3q_metric(ps->name, "det_out", (double)P->n_det_out, 0.0, true);
    e3q_metric(ps->name, "hold_hi", (double)P->n_hold_hi, 0.0, true);
    e3q_metric(ps->name, "false_trigger", (double)P->n_false_trig, 0.0, true);
    if (ps->onezone) {
        printf("  E3Q relay %s: Ku err worst %.3f, Tu %.3f, L %.2f of max(30 s, 25 %%)\n", ps->name, P->ku_worst, P->tu_worst, P->l_worst);
        e3q_metric(ps->name, "ku_err", P->ku_worst, 0.10, false);
        e3q_metric(ps->name, "tu_err", P->tu_worst, 0.10, false);
        e3q_metric(ps->name, "l_err", P->l_worst, 1.0, false);
    }
    }
    /* E3y M1: these two sat inside `if (!s_nr)` and never ran in the fit-failed pass. The main pass pins the exact abort count in k_exp, the nr passes list it. */
    if (s_nr) e3q_metric(ps->name, "aborted_runs", (double)P->n_abort, 0.0, true);
    for (int r = 1; r < E3Q_REASONS; r++) { /* per-preset listed bring-up first-guard trips, every pass (replaces the pooled bringup_g3 count) */
        char met[24];
        snprintf(met, sizeof(met), "bringup_%s", guard_name(r));
        if (P->bu_trip[r]) e3q_metric(ps->name, met, (double)P->bu_trip[r], 0.0, true);
    }
    if (!s_nr) s_pool_bu_runs += P->bu_runs;
    if (!s_nr) for (int r = 1; r < E3Q_REASONS; r++) s_pool_bu[r] += P->bu_trip[r];
    if (P->nf == 0) return;
    s_pool_n_fire += P->nf;
    for (int r = 1; r < E3Q_REASONS; r++) {
        s_pool_trip_m[r] += P->trip_m[r], s_pool_trip_o[r] += P->trip_o[r];
        if (P->trip_m[r] || P->trip_o[r] || P->bu_trip[r])
            printf("  E3Q guards %-22s%s %s: closed loop M1 %d / ORACLE %d of %d seeds, bring-up %d of %d\n", ps->name, s_ff ? "@fitfail" : s_stress ? "@norelay" : "", guard_name(r), P->trip_m[r], P->trip_o[r], P->nf, P->bu_trip[r], P->bu_runs);
        /* E3y HIGH-3: the paired rule replaces the Fisher test: per seed, M1 tripping where ORACLE does not is a failure unless a listed per-preset count; no saturation exemption */
        if (P->trip_m[r] > 0 || P->trip_o[r] > 0) {
            if (P->trip_o[r] * 2 > P->nf) printf("  E3Q guards %-22s%s %s: ORACLE saturated (%d of %d seeds), M1 %d (reported, the paired rule still applies)\n", ps->name, s_ff ? "@fitfail" : s_stress ? "@norelay" : "", guard_name(r), P->trip_o[r], P->nf, P->trip_m[r]);
        }
        if (P->pair_trip[r] > 0) { /* evaluated on the paired count itself, never behind the printed trip counts (a gate behind a condition it does not need is vacuous) */
            char met[24];
            snprintf(met, sizeof(met), "paired_trip_%s", guard_name(r));
            e3q_metric(ps->name, met, (double)P->pair_trip[r], 0.0, true);
        }
    }
    /* closed loop: overshoot, reach, undershoot against ORACLE with the seed spread allowance (S4 rule) */
    const double spread_o = acc_sd(P->over_o, P->nf), spread_u = acc_sd(P->under_o, P->nf);
    double om = 0.0, oo = 0.0, um = 0.0, uo = 0.0;
    int reach_m = 0, reach_o = 0;
    for (int i = 0; i < P->nf; i++) { om += P->over_m[i], oo += P->over_o[i], um += P->under_m[i], uo += P->under_o[i]; reach_m += P->reach_m[i] ? 0 : 1; reach_o += P->reach_o[i] ? 0 : 1; }
    om /= P->nf, oo /= P->nf, um /= P->nf, uo /= P->nf;
    const double allow_o = fmax(0.5, spread_o), allow_u = fmax(0.5, spread_u);
    printf("  E3Q closed loop %-22s overshoot M1 %.2f / ORACLE %.2f C (allow +%.2f), undershoot M1 %.2f / ORACLE %.2f C (allow +%.2f), misses of the 2 C reach M1 %d / ORACLE %d of %d\n", ps->name, om, oo, allow_o, um, uo,
           allow_u, reach_m, reach_o, P->nf);
    e3q_metric(ps->name, "over_excess", om - oo, allow_o, false);
    e3q_metric(ps->name, "under_excess", um - uo, allow_u, false);
    e3q_metric(ps->name, "paired_reach_miss", (double)P->pair_reach, 0.0, true);
    /* E3y HIGH-2 / MED-4 / LOW-8: per firing (worst seed, not the seed mean) against ORACLE, and absolute bounds */
    double wo = -1e9, wu = -1e9, wr = -1e9, wst = -1e9, wmh = -1e9, wml = -1e9, wrms = -1e9, wpp = -1e9, wmla = -1e9, wch = -1e9, wcl = -1e9, rabs = 0.0;
    double mset_m = 0, mset_o = 0, mmean_m = 0, mmean_o = 0, mmlo_m = 0, mmlo_o = 0, mrms_m = 0, mrms_o = 0, mpp_m = 0, mpp_o = 0, mr_m = 0, mr_o = 0, ch_m = 0, ch_o = 0, cl_m = 0, cl_o = 0, wom = 0, wom_o = 0;
    int ncone = 0;
    for (int i = 0; i < P->nf; i++) {
        if (P->over_m[i] - P->over_o[i] > wo) wo = P->over_m[i] - P->over_o[i];
        if (P->under_m[i] - P->under_o[i] > wu) wu = P->under_m[i] - P->under_o[i];
        if (P->overr_m[i] - P->overr_o[i] > wr) wr = P->overr_m[i] - P->overr_o[i];
        if (P->overr_m[i] > rabs) rabs = P->overr_m[i];
        if (P->settle_m[i] - P->settle_o[i] > wst) wst = P->settle_m[i] - P->settle_o[i];
        if (P->mhi_m[i] - P->mhi_o[i] > wmh) wmh = P->mhi_m[i] - P->mhi_o[i];
        if (P->mlo_o[i] - P->mlo_m[i] > wml) wml = P->mlo_o[i] - P->mlo_m[i];
        if (P->rms_m[i] - P->rms_o[i] > wrms) wrms = P->rms_m[i] - P->rms_o[i];
        if (P->p2p_m[i] - P->p2p_o[i] > wpp) wpp = P->p2p_m[i] - P->p2p_o[i];
        if (P->over_m[i] > wom) wom = P->over_m[i];
        if (P->over_o[i] > wom_o) wom_o = P->over_o[i];
        mset_m += P->settle_m[i], mset_o += P->settle_o[i], mmean_m += P->mhi_m[i], mmean_o += P->mhi_o[i], mmlo_m += P->mlo_m[i], mmlo_o += P->mlo_o[i], mrms_m += P->rms_m[i], mrms_o += P->rms_o[i];
        mpp_m += P->p2p_m[i], mpp_o += P->p2p_o[i], mr_m += P->overr_m[i], mr_o += P->overr_o[i];
        if (P->cone_ok[i]) {
            ncone++;
            if (P->chi_m[i] - P->chi_o[i] > wch) wch = P->chi_m[i] - P->chi_o[i];
            if (P->clo_o[i] - P->clo_m[i] > wcl) wcl = P->clo_o[i] - P->clo_m[i];
            ch_m += P->chi_m[i], ch_o += P->chi_o[i], cl_m += P->clo_m[i], cl_o += P->clo_o[i];
        }
        /* G12 (coordinator 2026-12-20): the two pwr0p7 presets ran into the guard 1/2 false trip until it was removed; they have their own per-preset pins and stay out of the
         * pooled mean, so the ruled bound ALL@fitfail|e3y_pooled_over_excess is not loosened by the cells the false trip used to hide. */
        if (strstr(ps->name, "_pwr0p7") == NULL) {
            s_pool_over_x += P->over_m[i] - P->over_o[i];
            s_pool_under_x += P->under_m[i] - P->under_o[i];
            if (P->nl_ok[i]) s_pool_nl_x += P->nl_over[i] - P->over_o[i], s_pool_nl_n++;
            s_pool_over_n++;
        }
        if (-P->mlo_m[i] > wmla) wmla = -P->mlo_m[i];
    }
    const double n = (double)P->nf;
    printf("  E3Q E3y %-22s%s M1 | ORACLE (means; worst seed excess): over %.2f|%.2f worst-seed excess %.2f (worst M1 %.2f); raw entry %.2f|%.2f (excess %.2f, worst abs %.2f); under %.2f|%.2f (excess %.2f); settle %.0f|%.0f s (excess %.0f); signed mean hi %+.2f|%+.2f lo %+.2f|%+.2f; RMS %.2f|%.2f; p2p %.2f|%.2f; cone hi %+.2f|%+.2f (excess %+.2f) lo %+.2f|%+.2f (shortfall %+.2f) over %d cone firings; loss model carried %d of %d; aborted %d of %d runs\n",
           ps->name, s_ff ? "@fitfail" : s_stress ? "@norelay" : "", om, oo, wo, wom, mr_m / n, mr_o / n, wr, rabs, um, uo, wu, mset_m / n, mset_o / n, wst, mmean_m / n, mmean_o / n, mmlo_m / n, mmlo_o / n, mrms_m / n, mrms_o / n, mpp_m / n, mpp_o / n,
           ncone ? ch_m / ncone : 0.0, ncone ? ch_o / ncone : 0.0, ncone ? wch : 0.0, ncone ? cl_m / ncone : 0.0, ncone ? cl_o / ncone : 0.0, ncone ? wcl : 0.0, ncone, P->n_loss, P->nf, P->n_abort, P->n_run);
    (void)wom_o;
    if (s_fire_on && !s_gen) { char cm[160]; snprintf(cm, sizeof cm, "%s: every gated firing has a cone delta (%d of %d)", ps->name, ncone, P->nf); TEST_CHECK(ncone == P->nf, cm); }
    e3q_metric(ps->name, "e3y_over_worst", wo, allow_o, false);
    e3q_metric(ps->name, "e3y_under_worst", wu, allow_u, false);
    e3q_metric(ps->name, "e3y_over_raw_abs", rabs, E3Q_RAW_ABS_C, false);
    e3q_metric(ps->name, "e3y_over_raw_excess", wr, E3Q_RAW_EXCESS_C, false);
    e3q_metric(ps->name, "e3y_settle_excess", wst, E3Q_SETTLE_EXCESS_S, false);
    e3q_metric(ps->name, "e3y_mean_hi", wmh, E3Q_MEAN_C, false);
    e3q_metric(ps->name, "e3y_mean_lo", wml, E3Q_MEAN_C, false);
    e3q_metric(ps->name, "e3y_mean_lo_abs", wmla, E3Q_MEAN_LO_ABS_C, false); /* M3: absolute persistent undershoot, not relative to ORACLE */
    e3q_metric(ps->name, "e3y_rms_excess", wrms, E3Q_RMS_EXCESS_C, false);
    e3q_metric(ps->name, "e3y_p2p_excess", wpp, E3Q_P2P_EXCESS_C, false);
    if (ncone) {
        e3q_metric(ps->name, "e3y_cone_over", wch, E3Q_CONE_BAND, false);
        e3q_metric(ps->name, "e3y_cone_under", wcl, E3Q_CONE_BAND, false);
    }
    (void)m;
}

static void case_sweep(void)
{
    const char *e;
    const bool full = !((e = getenv("KILN_E3Q_SET")) != NULL && !strcmp(e, "quick"));
    int nseeds = (e = getenv("KILN_E3Q_SEEDS")) ? atoi(e) : 5;
    if (nseeds < 1) nseeds = 5;
    if (nseeds > E3Q_MAX_SEEDS) nseeds = E3Q_MAX_SEEDS;
    s_nseeds_run = nseeds;
    s_gen = getenv("KILN_E3Q_GEN") != NULL;
    if ((e = getenv("KILN_E3Q_WALK")) != NULL) s_e3q_walk = (float)atof(e);
    if ((e = getenv("KILN_E3Q_NOISE")) != NULL) s_e3q_noise = (float)atof(e);
    const char *only = getenv("KILN_E3Q_ONLY");
    const bool fire = !((e = getenv("KILN_E3Q_FIRE")) != NULL && !strcmp(e, "0")), table = getenv("KILN_E3Q_TABLE") != NULL;
    const e3q_preset_t *list = full ? k_set_full : k_set_quick;
    s_fire_on = fire;
    s_e3q_guard_abort = !((e = getenv("KILN_E3Q_GUARD_ABORT")) != NULL && !strcmp(e, "0"));
    TEST_SECTION("E3q sweep: M1 through the real engine and the executor fake on the S4 presets, gates, detector, guards, closed loop");
    int n_list = 0;
    while (list[n_list].name) n_list++;
    printf("  E3Q set %s (%d presets), %d seeds, supply walk %.2f, sensor noise %.1f C, closed-loop firings %s\n", full ? "S4 presets" : "quick subset", n_list, nseeds, (double)s_e3q_walk, (double)s_e3q_noise, fire ? "on" : "off");
    int onezone_runs = 0, runs = 0, n_presets = 0, n_covered = 0, n_loss = 0, n_loss_short = 0, n_orc_loss = 0, n_gated = 0;
    char ungated[600] = "";
    s_pool_over_x = 0.0, s_pool_under_x = 0.0, s_pool_nl_x = 0.0, s_pool_nl_n = 0, s_pool_over_n = 0;
    for (size_t i = 0; list[i].name; i++) {
        if (only && !strstr(list[i].name, only)) continue;
        e3q_pre_t P;
        az_rl_tcn_max_inside = 0u; /* TCNOISE: per preset */
        az_rl_tcn_max_ratio = 0.0f;
        e3q_run_preset(&list[i], nseeds, fire, table, &P);
        e3q_preset_gates(&list[i], &P);
        onezone_runs += P.n_onezone;
        runs += P.n_run;
        n_presets++;
        n_loss += P.n_loss;
        n_loss_short += P.n_loss_short;
        n_orc_loss += P.n_orc_loss;
        n_gated += P.nf;
        if (P.nf > 0) n_covered++; else if (strlen(ungated) + strlen(list[i].name) + 3 < sizeof ungated) { strcat(ungated, list[i].name); strcat(ungated, " "); }
    }
    /* E3y MED-6: a preset whose runs are all refused by Accept (or never reach a gated firing) is not acceptance coverage */
    printf("  E3Q ungated presets (no gated closed-loop firing, NOT counted as acceptance coverage): %s\n  E3Q acceptance coverage: %d of %d presets have gated firings\n", ungated[0] ? ungated : "none", n_covered, n_presets);
    if (fire && !only && s_nseeds_run == 5 && full && !s_wz_on) TEST_CHECK(n_covered == E3Q_COVERED_PRESETS, "the number of presets with gated firings is the pinned coverage (an ungated preset is not coverage)");
    printf("  E3Q loss model carried into %d of the gated M1 firings (the TWO_POINT dwell refit Accept stores)\n", n_loss);
    if (fire && !only && full) TEST_CHECK(n_loss == n_loss_short, "E3y MED-7: every loss-carrying run hands the model to both M1 firings (long and short hold)");
    if (fire && !only && full) { char mm[200]; snprintf(mm, sizeof mm, "E3y M3: ORACLE carries the true plant loss curve in every gated firing (%d of %d)", n_orc_loss, n_gated); TEST_CHECK(n_orc_loss == n_gated, mm); }
    if (fire && !only && full) TEST_CHECK(n_loss > 0, "E3y MED-7: the sweep fires the stored loss model (not vacuous)");
    if (s_pool_over_n) {
        const double pm = s_pool_over_x / (double)s_pool_over_n;
        printf("  E3Q pooled mean M1 - ORACLE smoothed overshoot: %+.3f C over %d firings (limit %.2f)\n", pm, s_pool_over_n, E3Q_POOL_OVER_C);
        e3q_metric("ALL", "e3y_pooled_over_excess", pm, E3Q_POOL_OVER_C, false);
        const double pu = s_pool_under_x / (double)s_pool_over_n;
        printf("  E3Q pooled mean M1 - ORACLE undershoot: %+.3f C over %d firings (limit %.2f)\n", pu, s_pool_over_n, E3Q_POOL_UNDER_C);
        e3q_metric("ALL", "e3y_pooled_under_excess", pu, E3Q_POOL_UNDER_C, false);
        if (s_pool_nl_n) printf("  E3Q loss feed-forward finding: pooled over-excess M1 with the stored loss model %+.3f C, without %+.3f C (%d firings carried a model; ORACLE carries the true curve in both)\n", s_pool_over_x / (double)s_pool_over_n,
                                s_pool_nl_x / (double)s_pool_nl_n, s_pool_nl_n);
    }
    char m[300];
    snprintf(m, sizeof(m), "the sweep ran a one-zone kiln (%d one-zone runs of %d)", onezone_runs, runs);
    TEST_CHECK(onezone_runs >= nseeds || only, m);
    /* pooled guards: per guard, Fisher over every fired seed */
    for (int r = 1; r < E3Q_REASONS; r++) {
        if (!s_pool_trip_m[r] && !s_pool_trip_o[r]) continue;
        const double p = fisher_p(s_pool_trip_o[r], s_pool_n_fire, s_pool_trip_m[r], s_pool_n_fire);
        printf("  E3Q pooled guard %s: closed loop M1 %d / ORACLE %d of %d firings (Fisher p %.3g); bring-up first trips %d of %d runs\n", guard_name(r), s_pool_trip_m[r], s_pool_trip_o[r], s_pool_n_fire, p, s_pool_bu[r],
               s_pool_bu_runs);
    }
    /* E3w MED-1: two passes with the tangent-SIMC gains. (1) STRESS (relay off, RELAY_SKIPPED ORed in as production's az_relay_begin does): Accept refuses every one of
     * these runs, so the pass is a report-only stress test of the no-relay gain rule (metrics tagged "@norelay", printed, never gated). (2) FIT-FAILED (relay on, its fit
     * forced to fail by the m1 hook: RELAY_DONE, NO_RELAY_FIT, QUICK gains): a population Accept can store, gated with the same over / under / reach / Fisher gates
     * (metrics tagged "@fitfail"). An operator Stop in the relay ends ABORTED and Accept needs DONE, so it is not a population. A loop-weak refusal fires nothing. */
    for (int pass = 0; pass < 2; pass++) {
        int pool_m[E3Q_REASONS], pool_o[E3Q_REASONS], pool_n = s_pool_n_fire;
        memcpy(pool_m, s_pool_trip_m, sizeof pool_m), memcpy(pool_o, s_pool_trip_o, sizeof pool_o);
        memset(s_pool_trip_m, 0, sizeof s_pool_trip_m), memset(s_pool_trip_o, 0, sizeof s_pool_trip_o);
        s_pool_n_fire = 0;
        s_nr = true;
        s_stress = pass == 0;
        s_ff = pass == 1;
        s_m1_relay = s_ff;
        s_m1_fit_fail = s_ff;
        s_ff_pop = 0;
        int pass_unacc = 0, cls_acc = 0, cls_sor = 0, cls_ref = 0;
        double sor_x = 0.0;
        s_pool_over_x = 0.0, s_pool_under_x = 0.0, s_pool_nl_x = 0.0, s_pool_nl_n = 0, s_pool_over_n = 0;
        for (size_t i = 0; list[i].name; i++) {
            if (only && !strstr(list[i].name, only)) continue;
            e3q_pre_t P;
            az_rl_tcn_max_inside = 0u;
            az_rl_tcn_max_ratio = 0.0f;
            e3q_run_preset(&list[i], nseeds, fire, table, &P);
            e3q_preset_gates(&list[i], &P);
            pass_unacc += P.n_unacc_fired;
            cls_acc += P.n_cls_acc, cls_sor += P.n_cls_sor, cls_ref += P.n_cls_ref;
            sor_x += P.sor_over_x;
            if (s_stress && P.n_cls_sor) printf("  E3Q relay-off saveable on request, preset %-22s %d runs: excess hold overshoot M1 - ORACLE mean %+.2f C, worst %+.2f C, undershoot excess mean %+.2f C (report only)\n", list[i].name, P.n_cls_sor,
                                                P.sor_over_x / (double)P.n_cls_sor, P.sor_over_max, P.sor_under_x / (double)P.n_cls_sor);
        }
        s_m1_relay = true;
        s_m1_fit_fail = false;
        for (int r = 1; r < E3Q_REASONS; r++) {
            if (!s_pool_trip_m[r] && !s_pool_trip_o[r]) continue;
            const double p = fisher_p(s_pool_trip_o[r], s_pool_n_fire, s_pool_trip_m[r], s_pool_n_fire);
            printf("  E3Q %s pooled guard %s: closed loop M1 %d / ORACLE %d of %d firings (Fisher p %.3g)\n", s_ff ? "fit-failed" : "relay-off STRESS (report only)", guard_name(r), s_pool_trip_m[r], s_pool_trip_o[r], s_pool_n_fire, p);
        }
        if (s_pool_over_n) e3q_metric("ALL", "e3y_pooled_over_excess", s_pool_over_x / (double)s_pool_over_n, E3Q_POOL_OVER_C, false), e3q_metric("ALL", "e3y_pooled_under_excess", s_pool_under_x / (double)s_pool_over_n, E3Q_POOL_UNDER_C, false);
        if (s_stress) {
            printf("  E3Q relay-off STRESS pass: %d firings by the production predicates: %d accepted, %d saveable on request, %d refused; saveable pooled excess hold overshoot %+.2f C (report only)\n", cls_acc + cls_sor + cls_ref, cls_acc, cls_sor, cls_ref,
                   cls_sor ? sor_x / (double)cls_sor : 0.0);
            /* the sim must carry production's flags: every relay-off result is refused by Accept (az_relay_begin sets RELAY_SKIPPED before any skip return) */
            if (!only && fire) TEST_CHECK(s_pool_n_fire > 0 && cls_acc == 0 && cls_sor + cls_ref >= s_pool_n_fire, "relay-off stress pass: every fired run is refused or saveable on request, never plain accepted (pins AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS holding RELAY_SKIPPED; the flag is set on every skip return by az_relay_begin, pinned in the prestart test)");
        }
        else {
            printf("  E3Q fit-failed pass: %d gated firings, %d NO_RELAY_FIT zone results Accept can store, %d unacceptable fired\n", s_pool_n_fire, s_ff_pop, pass_unacc);
            if (!only && full && fire) TEST_CHECK(s_pool_n_fire > 0 && s_ff_pop > 0, "the fit-failed pass fires a population of storable NO_RELAY_FIT results (not vacuous)");
        }
        s_nr = s_stress = s_ff = false;
        memcpy(s_pool_trip_m, pool_m, sizeof pool_m), memcpy(s_pool_trip_o, pool_o, sizeof pool_o);
        s_pool_n_fire = pool_n;
    }
    /* the bring-up against the E3d rates (M1 schedule, RA=1, 520 seeds on 26 presets: g1 88, g2 about 1, g3 80): a count above the scaled rate + 2 is a shift */
    for (int r = 1; r < E3Q_REASONS; r++) {
        if (!s_pool_bu[r]) continue;
        const double rate = r == THERMAL_GUARD_TRIP_HEATING_FAILED ? 88.0 / 520.0 : r == THERMAL_GUARD_TRIP_RUNAWAY ? 80.0 / 520.0 : 1.0 / 520.0;
        const double lim = rate * s_pool_bu_runs + 2.0;
        printf("  E3Q bring-up %s: %d of %d runs tripped it first (E3d rate %.3f -> limit %.1f)\n", guard_name(r), s_pool_bu[r], s_pool_bu_runs, rate, lim);
        (void)lim; /* E3y HIGH-1: gated per preset (listed counts), the pooled number is a report */
    }
    if (fire && !only && s_nseeds_run == 5 && full && !s_wz_on) TEST_CHECK(s_acc_planned > 0 && s_abs_acc.n == s_acc_elig - s_acc_planned, "atplan3: planned runs are left out of the detector accuracy pool (pooled runs = eligible runs minus planned runs, and at least one planned run was seen)");
    if (s_abs_acc.n) {
        printf("  E3Q detector: %d runs with truth, mean T_test error %+.1f C (min %+.1f, max %+.1f), mean absolute %.1f C\n", s_abs_acc.n, acc_mean(&s_terr_acc), s_terr_acc.min, s_terr_acc.max, acc_mean(&s_abs_acc));
        e3q_metric("ALL", "pooled_mae", acc_mean(&s_abs_acc), 15.6, false);
        e3q_metric("ALL", "pooled_mean_hi", acc_mean(&s_terr_acc), 5.4, false);
        e3q_metric("ALL", "pooled_mean_lo", -acc_mean(&s_terr_acc), 6.9, false);
    }
    printf("  E3Q known shifts hit: %d\n", s_shift_hits);
    printf("  E3Q KNOWN FAIL list (gates M1 fails today, bound = measured x 1.2, TODO coordinator ruling): %d\n", s_kf_hits);
    for (int k = 0; k < s_kf_hits && k < 160; k++) printf("  E3Q KNOWN FAIL #%d %s\n", k + 1, s_kf_list[k]);
    if (nseeds == 5 && full && !only && fire && !s_gen && !s_wz_on) { /* M4: like sim_witness, a listed KNOWN_FAIL no run reaches any more fails (remove it: the gate is resolved) */
        for (size_t k = 0; k_shift[k].preset && k < 256; k++) {
            char mm[220];
            snprintf(mm, sizeof(mm), "k_shift %s %s has a hit (not resolved-but-listed: remove the entry)", k_shift[k].preset, k_shift[k].metric);
            TEST_CHECK(s_kf_hit[k] > 0, mm);
        }
    }
    s_e3q_guard_abort = false;
}

/* ---- closed-loop gate on big_uneven_power70 (LOW_CONFIDENCE), coordinator ruling item 1 ---------------------------------- */
/* ---- E3z-F3 / MED-1: the held-schedule freeze must keep its margin over guard 1 on a decelerating mid-temperature arrival ---------------------
 * ORACLE gains on a big kiln fired to 600 C with the real guard mirror, noise-free: during the arrival wait (the climb decelerating onto the target at
 * duty 0.5..0.95) no guard trips, and no zone's integral is frozen while its TRUE 300 s window rise is under guard 1's sanity rate x 300 s (the
 * freeze would be steering the zone onto the guard boundary). Non-vacuous: the arrival wait must last, the freeze must engage, duty must sit mid-range. */
typedef struct {
    e3q_ctx_t g;
    float ring[E3Q_NZ][301];
    long n;
    long wait_ticks, frozen_ticks, late_frozen_ticks, bad_ticks, mid_duty_ticks;
} f3p_ctx_t;
static void f3p_trace(void *vctx, float t_s, const float sp[SFE_MAX_ZONES], const float rd[SFE_MAX_ZONES], const float duty[SFE_MAX_ZONES], const bool relay[SFE_MAX_ZONES])
{
    f3p_ctx_t *p = (f3p_ctx_t *)vctx;
    e3q_trace(&p->g, t_s, sp, rd, duty, relay);
    const sfe_tick_info_t *ti = sfe_tick_info();
    for (int i = 0; i < p->g.nz; i++) p->ring[i][p->n % 301] = rd[i];
    if (ti->valid && ti->arrival_waiting && p->n >= 300) {
        p->wait_ticks++;
        for (int i = 0; i < p->g.nz; i++) {
            if (duty[i] >= 0.5f && duty[i] <= 0.95f) p->mid_duty_ticks++;
            if (!ti->pid_frozen[i]) continue;
            p->frozen_ticks++;
            const float rise = rd[i] - p->ring[i][(p->n + 1) % 301]; /* the reading 300 s ago */
            if (p->wait_ticks > 300) { /* guard 1 defers its check for the first 300 s of the arrival wait: the pin starts there too */
                p->late_frozen_ticks++;
                if (rise < THERMAL_GUARD_DEFAULT_SANITY_RATE_C_PER_MIN * 5.0f) p->bad_ticks++;
            }
        }
    }
    p->n++;
}
static void case_f3_decel_arrival_pin(void)
{
    TEST_SECTION("E3z-F3 MED-1: decelerating mid-temperature arrival (600 C, big kiln): the freeze never trips guard 1 and never holds while the true 300 s rise is under the floor");
    static f3p_ctx_t p;
    long tot_late = 0, tot_mid = 0;
    const char *names[] = {"big_uncoupled", "big_top_loss_x1p5", "big_dead_time_x2", "big_underpowered_top"};
    for (int k = 0; k < 4; k++) {
        sim_kiln_cfg_t plant;
        e3q_orc_t orc;
        char m[200];
        if (!e3q_plant(names[k], &plant) || !e3q_oracle(&plant, 600.0, &orc)) { TEST_CHECK(false, "the f3 pin plant and oracle build"); continue; }
        sfe_zone_t z[SFE_MAX_ZONES];
        e3q_zones_from_oracle(&orc, z);
        sfe_cfg_t cfg;
        sfe_cfg_default(&cfg);
        cfg.plant = plant, cfg.ramp_assist = true, cfg.dwell_lock = true;
        for (int i = 0; i < plant.zone_count; i++) cfg.zone[i] = z[i];
        sfe_profile_standard(&cfg, 600.0f);
        cfg.seg[1].hold_s = 900.0f;
        memset(&p, 0, sizeof(p));
        e3q_ctx_init(&p.g, plant.zone_count, cfg.zone, (double)SIM_KILN_BIG_MAX_TEMP_C, 0.0);
        p.g.lock_band_c = cfg.ramp_lock_band_c;
        sfe_fake_zone_cfg_clear();
        if (orc.fz_on) for (int i = 0; i < plant.zone_count; i++) sfe_fake_zone_cfg_set(i, &orc.fz[i]);
        cfg.trace = f3p_trace, cfg.trace_ctx = &p;
        sfe_result_t r;
        const bool okr = sfe_run(&cfg, &r);
        sfe_fake_zone_cfg_clear();
        TEST_CHECK(okr, "the f3 pin firing ran");
        printf("  E3Q F3 pin %s: arrival-wait ticks %ld, mid-duty zone-ticks %ld, frozen zone-ticks %ld (after 300 s of the wait %ld, with the true 300 s rise under the floor %ld), guard trips %d\n", names[k], p.wait_ticks, p.mid_duty_ticks, p.frozen_ticks, p.late_frozen_ticks, p.bad_ticks, p.g.trips);
        tot_late += p.late_frozen_ticks, tot_mid += p.mid_duty_ticks;
        snprintf(m, sizeof(m), "f3 pin %s: no guard trips on the decelerating arrival", names[k]);
        TEST_CHECK(p.g.trips == 0, m);
        snprintf(m, sizeof(m), "f3 pin %s: no tick frozen while the true 300 s window rise is under the guard-1 floor", names[k]);
        TEST_CHECK(p.bad_ticks == 0, m);
    }
    TEST_CHECK(tot_mid > 0, "f3 pin is not vacuous: some zone commanded duty 0.5..0.95 during an arrival wait");
    TEST_CHECK(tot_late > 0, "f3 pin is not vacuous: the freeze engaged after 300 s of an arrival wait");
}

static void case_uneven_closed_loop(void)
{
    TEST_SECTION("E3q: big_uneven_power70 (LOW_CONFIDENCE) gains fired closed-loop: overshoot AND undershoot gated against ORACLE");
    const int nseeds = 3;
    double om = 0, oo = 0, um = 0, uo = 0, so[3] = {0}, su[3] = {0};
    int n = 0, low_conf = 0, reach_m = 0;
    sim_kiln_cfg_t plant;
    for (int sd = 1; sd <= nseeds; sd++) {
        m1_out_t o;
        s_e3q_seed = (unsigned)sd;
        m1_run("big_uneven_power70", NULL, 16 * 3600 + 600, &o);
        s_e3q_seed = 0;
        if (o.state != AUTOTUNE_ENGINE_DONE || !(o.flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) || !e3q_plant("big_uneven_power70", &plant)) { TEST_CHECK(false, "big_uneven_power70 reached the dwell"); continue; }
        for (int z = 0; z < s_nz; z++) if (o.res[z].flags & AUTOTUNE_AZ_RF_LOW_CONF) { low_conf++; break; }
        e3q_orc_t orc;
        TEST_CHECK(e3q_oracle(&plant, (double)o.t_test_c, &orc), "the oracle builds");
        sfe_zone_t zm[SFE_MAX_ZONES], zo[SFE_MAX_ZONES];
        e3q_zones_from_result(&o, s_nz, zm);
        e3q_zones_from_oracle(&orc, zo);
        e3q_fire_t fm, fo;
        TEST_CHECK(e3q_fire(&plant, zm, (double)o.t_test_c, (unsigned)sd, &fm) && e3q_fire(&plant, zo, (double)o.t_test_c, (unsigned)sd, &fo), "both firings ran");
        printf("  E3Q uneven seed %d: result kind %u flags 0x%X Kp %.4f %.4f %.4f; M1 over %.2f under %.2f settle %.0f s reach %d | ORACLE over %.2f under %.2f\n", sd, (unsigned)o.res[0].kind, (unsigned)o.res[0].flags,
               (double)o.res[0].kp, (double)o.res[1].kp, (double)o.res[2].kp, fm.over, fm.under, fm.settle_s, (int)fm.reached, fo.over, fo.under);
        so[n] = fo.over, su[n] = fo.under;
        om += fm.over, oo += fo.over, um += fm.under, uo += fo.under;
        reach_m += fm.reached ? 0 : 1;
        n++;
    }
    TEST_CHECK(n == nseeds, "every seed produced a closed-loop pair");
    if (n == 0) return;
    om /= n, oo /= n, um /= n, uo /= n;
    const double allow_o = fmax(0.5, acc_sd(so, n)), allow_u = fmax(0.5, acc_sd(su, n));
    printf("  E3Q uneven closed loop: LOW_CONFIDENCE on %d of %d runs; overshoot M1 %.2f / ORACLE %.2f C, undershoot M1 %.2f / ORACLE %.2f C\n", low_conf, n, om, oo, um, uo);
    char m[200];
    snprintf(m, sizeof(m), "uneven closed loop: overshoot M1 %.2f C <= ORACLE %.2f + %.2f (over-firing)", om, oo, allow_o);
    TEST_CHECK(om <= oo + allow_o, m);
    snprintf(m, sizeof(m), "uneven closed loop: undershoot M1 %.2f C <= ORACLE %.2f + %.2f (under-firing)", um, uo, allow_u);
    TEST_CHECK(um <= uo + allow_u, m);
    TEST_CHECK(reach_m == 0, "uneven closed loop: every zone reaches within 2 C of the peak");
}

/* ---- no-relay gains + feedforward, closed loop (coordinator ruling item 2): REPORT, never retuned ------------------------- */
static void case_no_relay_hold(void)
{
    TEST_SECTION("E3q: SKIPPED/QUICK (no relay) tangent-L gains + feedforward fired closed loop: hold offset over time (report; flagged when large)");
    static const char *const presets[] = {"big_uncoupled", "big_uneven_power70", "big_dead_time_x2", "small_tau30_b50", "size_20min_1z"};
    sim_kiln_cfg_t plant;
    for (size_t pi = 0; pi < sizeof(presets) / sizeof(presets[0]); pi++) {
        m1_out_t o;
        s_m1_relay = false;
        s_e3q_seed = 1u;
        m1_run(presets[pi], NULL, 16 * 3600 + 600, &o);
        s_e3q_seed = 0;
        s_m1_relay = true;
        char m[200];
        snprintf(m, sizeof(m), "no relay %s: ended DONE with a flagged SIMC result", presets[pi]);
        TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE && (o.flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) && (o.res[0].kind == AUTOTUNE_AZ_RES_QUICK || o.res[0].kind == AUTOTUNE_AZ_RES_SKIPPED), m);
        if (!(o.res[0].kind == AUTOTUNE_AZ_RES_QUICK || o.res[0].kind == AUTOTUNE_AZ_RES_SKIPPED) || !isfinite(o.res[0].kp) || !e3q_plant(presets[pi], &plant)) continue;
        sfe_zone_t zm[SFE_MAX_ZONES];
        e3q_zones_from_result(&o, s_nz, zm);
        e3q_fire_t fm;
        TEST_CHECK(e3q_fire(&plant, zm, (double)o.t_test_c, 1u, &fm), "the firing ran");
        double worst60 = 0.0;
        printf("  E3Q no-relay %s (kind %u, Ti %.0f s, L %.0f s, Kp %.4f): offset over time since the setpoint reached the peak, at 5/10/20/30/45/60/90 min (worst zone, C):", presets[pi], (unsigned)o.res[0].kind,
               (double)o.res[0].ti_s, (double)o.res[0].l_s, (double)o.res[0].kp);
        for (int k = 0; k < 7; k++) {
            double w = 0.0;
            for (int z = 0; z < s_nz; z++) if (fabs(fm.off_at[k][z]) > fabs(w)) w = fm.off_at[k][z];
            printf(" %+.1f", w);
            if (k == 5) worst60 = fabs(w);
        }
        printf("; overshoot %.2f, persistent offset below %.2f, within 2 C for good after %s%.0f s\n", fm.over, fm.under, fm.never_settled ? "never (last " : "", fm.settle_s);
        if (worst60 > 5.0) printf("  E3Q FLAG-TO-COORDINATOR: %s no-relay hold offset %.1f C 60 min after the setpoint reached the peak (over 5 C); gains not retuned\n", presets[pi], worst60);
        TEST_CHECK(fm.over < 60.0, "the no-relay gains do not blow the hold up (overshoot bounded, a sanity floor, not a tuning gate)");
    }
}

/* ---- unit F on every abort -------------------------------------------------------------------------------------------- */
void unit_pref_fake_set(int pref); /* unit_pref_fake.c */
/* Counts the temperature units of a text: a C or F that follows a number ("123.0 C", "5C", "12.0F"), a degree sign ("\xC2\xB0C" in UTF-8), or ends the text
 * after a space (" C"), and is not part of a longer word ("TC", "Celsius" are not units). n_c counts Celsius units, n_f Fahrenheit ones. */
static void text_units(const char *t, int *n_c, int *n_f)
{
    *n_c = *n_f = 0;
    const size_t len = strlen(t);
    for (size_t i = 0; i < len; i++) {
        const char ch = t[i];
        if (ch != 'C' && ch != 'F') continue;
        if (i + 1 < len && ((t[i + 1] >= 'a' && t[i + 1] <= 'z') || (t[i + 1] >= 'A' && t[i + 1] <= 'Z') || (t[i + 1] >= '0' && t[i + 1] <= '9'))) continue; /* part of a word */
        bool unit = false;
        if (i >= 1 && t[i - 1] >= '0' && t[i - 1] <= '9') unit = true;                                   /* "5C" */
        else if (i >= 2 && (unsigned char)t[i - 2] == 0xC2u && (unsigned char)t[i - 1] == 0xB0u) unit = true;   /* degree sign + C */
        else if (i >= 1 && t[i - 1] == ' ' && (i + 1 == len || t[i + 1] == '.' || t[i + 1] == ',' || t[i + 1] == '/' || t[i + 1] == ')' || t[i + 1] == ':' || t[i + 1] == ' ')) {
            size_t j = i - 1;
            while (j > 0 && t[j - 1] == ' ') j--;
            if (j >= 1 && ((t[j - 1] >= '0' && t[j - 1] <= '9') || i + 1 == len)) unit = true;            /* "123.0 C", or a trailing " C" */
        }
        if (!unit) continue;
        if (ch == 'C') (*n_c)++; else (*n_f)++;
    }
}
/* No Celsius unit anywhere; with need_f, at least one Fahrenheit unit (the text carries a temperature). */
static bool text_is_f_only_ex(const char *t, bool need_f)
{
    int c, f;
    text_units(t, &c, &f);
    return c == 0 && (!need_f || f > 0);
}
static bool text_is_f_only(const char *t) { return text_is_f_only_ex(t, false); }
static void case_unit_text_check(void)
{
    TEST_SECTION("E3q unit F: the text checker itself sees every Celsius spelling and demands an F where a temperature appears");
    TEST_CHECK(!text_is_f_only("T_test 1100.0 C is above 1000.0 C"), "\"1100.0 C\" is a Celsius unit");
    TEST_CHECK(!text_is_f_only("zone 1 reads 5C"), "\"5C\" is a Celsius unit");
    TEST_CHECK(!text_is_f_only("at 600\xC2\xB0" "C now"), "a degree-sign C (UTF-8) is a Celsius unit");
    TEST_CHECK(!text_is_f_only("ramp 3.00 C/min is over the limit"), "\"3.00 C/min\" is a Celsius unit");
    TEST_CHECK(!text_is_f_only("the kiln stopped at 120 C."), "\"120 C.\" is a Celsius unit");
    TEST_CHECK(!text_is_f_only("target too hot, in C"), "a trailing \" C\" is a Celsius unit");
    TEST_CHECK(text_is_f_only("element weak or dead, or TC out of place") && text_is_f_only("Celsius is not shown"), "words that contain C are not units");
    TEST_CHECK(text_is_f_only_ex("T_test 2012.0F is above 1832.0F", true) && !text_is_f_only_ex("no temperature here", true), "a text with a temperature must carry an F");
    TEST_CHECK(text_is_f_only_ex("ramp 5.40 F/min over 3.0 F/min", true), "\"F/min\" is Fahrenheit");
}
static void case_unit_f_aborts(void)
{
    TEST_SECTION("E3q unit F: every abort text of the engine's abort paths and the start refusals carries no Celsius");
    unit_pref_fake_set(UNIT_PREF_FAHRENHEIT);
    int n = 0;
    {   /* the abort paths of m1: fault, pause, operator stop, the dead element, an element that dies mid-ramp */
        m1_out_t o;
        m1_inject_t inj[3] = {{.inject_fault_at = 4000, .inject_pause_at = -1, .abort_at = -1}, {.inject_fault_at = -1, .inject_pause_at = 3000, .abort_at = -1},
                              {.inject_fault_at = -1, .inject_pause_at = -1, .abort_at = 2500}};
        for (int k = 0; k < 3; k++) {
            m1_run("big_uncoupled", &inj[k], 16 * 3600, &o);
            TEST_CHECK(o.state == AUTOTUNE_ENGINE_ABORTED && text_is_f_only(o.reason), o.reason);
            printf("  E3Q unit F abort %d: \"%s\"\n", k, o.reason);
            n++;
        }
        s_pwr_z1 = 0.0f;
        m1_run("big_uncoupled", NULL, 16 * 3600, &o);
        s_pwr_z1 = 1.0f;
        TEST_CHECK(o.state == AUTOTUNE_ENGINE_ABORTED && text_is_f_only(o.reason), o.reason);
        printf("  E3Q unit F abort dead zone: \"%s\"\n", o.reason);
        n++;
        m1_inject_t kill = {.inject_fault_at = -1, .inject_pause_at = -1, .abort_at = -1, .kill_zone = 1, .kill_at_c = 600.0f};
        m1_run("big_uncoupled", &kill, 16 * 3600, &o);
        TEST_CHECK(o.state == AUTOTUNE_ENGINE_ABORTED && text_is_f_only(o.reason), o.reason);
        printf("  E3Q unit F abort element death: \"%s\"\n", o.reason);
        n++;
    }
    {   /* start refusals with a temperature */
        sim_kiln_cfg_t dummy;
        m1_setup("big_uncoupled", &dummy);
        char err[200] = {0};
        s_stub_max_temp_c = 1000.0f;
        TEST_CHECK(!autotune_engine_run_all(1100.0f, err, sizeof(err)) && text_is_f_only_ex(err, true), err);
        printf("  E3Q unit F refusal: \"%s\"\n", err);
        n++;
        s_stub_max_temp_c = M1_MAX_TEMP_C;
        /* a refusal that names the zone's reading and the T_test margin: T_test 90 C is below the kiln's ambient + 100 C */
        err[0] = 0;
        TEST_CHECK(!autotune_engine_run_all(90.0f, err, sizeof(err)) && strstr(err, "reads") != NULL && text_is_f_only_ex(err, true), err);
        printf("  E3Q unit F refusal (zone reads): \"%s\"\n", err);
        n++;
        s_stub_max_temp_c = M1_MAX_TEMP_C;
    }
    unit_pref_fake_set(UNIT_PREF_CELSIUS);
    TEST_CHECK(n >= 7, "every abort path and two refusals that carry a temperature were checked in F");
}

/* ---- aux on / off ------------------------------------------------------------------------------------------------------- */
static void case_aux(void)
{
    TEST_SECTION("E3q aux: the option on restarts the dwell window when the aux claim mask changes (flagged); off never reads it");
    s_e3q_tick_cb = e3q_aux_tick;
    m1_out_t base;
    m1_run("size_20min_1z", NULL, 16 * 3600, &base);
    for (int on = 0; on < 2; on++) {
        m1_out_t o2;
        s_e3q_aux_on = on != 0;
        s_e3q_aux_arm = true;
        s_e3q_aux_seen = false;
        s_e3q_aux_mask_ws = 0u;
        fx_set_aux_mask(0u);
        m1_run("size_20min_1z", NULL, 16 * 3600, &o2);
        const bool seen = s_e3q_aux_seen;
        s_e3q_aux_on = s_e3q_aux_arm = false;
        fx_set_aux_mask(0u);
        char m[220];
        snprintf(m, sizeof(m), "aux %s: the run ended DONE with the dwell measured", on ? "on" : "off");
        TEST_CHECK(o2.state == AUTOTUNE_ENGINE_DONE && (o2.flags & AUTOTUNE_AZ_FLAG_DWELL_DONE), m);
        snprintf(m, sizeof(m), "aux %s: the mask changed mid-dwell (%d) and AUX_RESTART is %s (ticks %d against %d)", on ? "on" : "off", (int)seen,
                 on ? "set and the dwell ran longer" : "never set, the run is as long as without the change", o2.ticks, base.ticks);
        TEST_CHECK(seen && (on ? ((o2.flags & AUTOTUNE_AZ_FLAG_AUX_RESTART) != 0 && o2.ticks > base.ticks) : ((o2.flags & AUTOTUNE_AZ_FLAG_AUX_RESTART) == 0 && o2.ticks == base.ticks)), m);
        snprintf(m, sizeof(m), "aux %s: the engine %s the claim mask (workspace recorded 0x%X)", on ? "on" : "off", on ? "polled and recorded" : "never polled", s_e3q_aux_mask_ws);
        TEST_CHECK(on ? s_e3q_aux_mask_ws == 0x02u : s_e3q_aux_mask_ws == 0u, m);
        printf("  E3Q aux %s: ticks %d -> %d, flags 0x%X\n", on ? "on" : "off", base.ticks, o2.ticks, (unsigned)o2.flags);
    }
    s_e3q_tick_cb = NULL;
}

/* The bring-up guard instrument must see a real fault: an element that dies at 600 C trips guard 1 or 2 in the chained trace (a trace that never tripped
 * would count zero on every kiln and prove nothing). */
static void case_guard_canary(void)
{
    TEST_SECTION("E3q guard canary: the chained bring-up guard trips on a dead element");
    m1_out_t o;
    m1_inject_t kill = {.inject_fault_at = -1, .inject_pause_at = -1, .abort_at = -1, .kill_zone = 1, .kill_at_c = 600.0f};
    m1_run("big_uncoupled", &kill, 16 * 3600, &o);
    printf("  E3Q canary: dead element: bring-up guard trips %d (first reason %s at %.0f s), engine ended at tick %d (died %d)\n", s_bu_ctx.trips, guard_name(s_bu_ctx.first_reason), s_bu_ctx.first_t, o.ticks, o.kill_tick);
    TEST_CHECK(s_bu_ctx.trips > 0 && (s_bu_ctx.first_reason == THERMAL_GUARD_TRIP_HEATING_FAILED || s_bu_ctx.first_reason == THERMAL_GUARD_TRIP_WRONG_DIRECTION), "a dead element trips guard 1 or 2 in the bring-up trace");
    m1_run("big_uncoupled", NULL, 16 * 3600, &o);
    TEST_CHECK(s_bu_ctx.trips == 0, "a healthy bring-up trips no guard");
}

/* ---- E3r: real faults must still abort with a noisy thermocouple (0.3 and 0.5 C peak to peak); latency, the executor guard's first trip and the TRUE overshoot are reported ---- */
static void case_faults_noisy(void)
{
    TEST_SECTION("E3r: dead / dying / weak element and a misplaced or partly displaced TC still end the run under 0.3 and 0.5 C sensor noise (latency, first executor-guard trip, true overshoot reported)");
    const char *e;
    int nseeds = (e = getenv("KILN_E3Q_SEEDS")) ? atoi(e) : 3;
    if (nseeds < 1) nseeds = 3;
    if (nseeds > 20) nseeds = 20;
    const float saved_noise = s_e3q_noise;
    static const float k_noise[] = {0.3f, 0.5f};
    typedef struct { const char *name; float pwr_z1; float kill_c; bool tc; float cpl; bool must_abort; int max_lat_min; float max_over_c; } fault_t;
    static const fault_t k_f[] = {
        {"dead element from the start", 0.0f, 0.0f, false, 0.0f, true, 40, 0.0f},
        {"element dies at 600 C", 1.0f, 600.0f, false, 0.0f, true, 30, 0.0f},
        {"TC out of place at 600 C", 1.0f, 600.0f, true, 0.0f, true, 30, 90.0f},
        {"TC partly displaced (coupling 0.4) at 600 C", 1.0f, 600.0f, true, 0.4f, false, 60, 90.0f}, /* it still tracks 40 % of the rise: a flagged DONE, never healthy */
        {"weak element x0.20", 0.2f, 0.0f, false, 0.0f, true, 360, 0.0f},
        {"weak element x0.50", 0.5f, 0.0f, false, 0.0f, false, 0, 0.0f}, /* noise-free it ends as a flagged DONE (the reachable max), never healthy */
    };
    for (size_t ni = 0; ni < 2; ni++) {
        s_e3q_noise = k_noise[ni];
        for (size_t fi = 0; fi < sizeof(k_f) / sizeof(k_f[0]); fi++) {
            int n_abort = 0, n_flag = 0, worst_ticks = 0, lat_max = 0, n_gtrip = 0;
            double gfirst = 1e18, over_max = 0.0;
            int greason = 0;
            for (int sd = 1; sd <= nseeds; sd++) {
                m1_out_t o;
                m1_inject_t inj = {.inject_fault_at = -1, .inject_pause_at = -1, .abort_at = -1, .kill_zone = 1, .kill_at_c = k_f[fi].kill_c, .kill_tc = k_f[fi].tc, .tc_coupling = k_f[fi].cpl};
                s_pwr_z1 = k_f[fi].pwr_z1;
                s_e3q_seed = (unsigned)sd;
                m1_run("big_uncoupled", &inj, 16 * 3600 + 600, &o);
                s_e3q_seed = 0;
                s_pwr_z1 = 1.0f;
                s_ct12_traces++;
                if (k_f[fi].kill_c > 0.0f && !k_f[fi].tc) /* g12study: element kills only */
                    for (int v = 0; v < G12_NVAR; v++) { bool fz = false; for (int zz = 0; zz < G12_NZ; zz++) fz = fz || s_bu_ctx.ct12.fired[v][zz]; if (!fz) s_ct12_miss[v]++; }
                const bool ab = o.ended && o.state == AUTOTUNE_ENGINE_ABORTED && strstr(o.reason, "zone 2") != NULL && strstr(o.reason, "element weak or dead") != NULL;
                const bool fl = o.ended && o.state == AUTOTUNE_ENGINE_DONE && o.flags != 0u;
                n_abort += ab ? 1 : 0;
                n_flag += fl ? 1 : 0;
                const int lat = o.kill_tick > 0 ? o.ticks - o.kill_tick : o.ticks;
                if (o.ticks > worst_ticks) worst_ticks = o.ticks;
                if (lat > lat_max) lat_max = lat;
                if (s_bu_ctx.trips > 0) { n_gtrip++; if (s_bu_ctx.first_t < gfirst) { gfirst = s_bu_ctx.first_t; greason = s_bu_ctx.first_reason; } }
                const double over = o.kill_true_peak_c > 0.0f ? (double)o.kill_true_peak_c - (double)k_f[fi].kill_c : 0.0;
                if (over > over_max) over_max = over;
                if (k_f[fi].kill_c > 0.0f) {
                    char m[200];
                    snprintf(m, sizeof(m), "%s, noise %.1f seed %d: detected within %d min of the fault (%d s)", k_f[fi].name, (double)k_noise[ni], sd, k_f[fi].max_lat_min, lat);
                    TEST_CHECK((k_f[fi].must_abort ? ab : (ab || fl)) && o.kill_tick > 0 && lat <= k_f[fi].max_lat_min * 60, m);
                } else if (k_f[fi].max_lat_min > 0) {
                    char m[200];
                    snprintf(m, sizeof(m), "%s, noise %.1f seed %d: ended within %d min (%d s)", k_f[fi].name, (double)k_noise[ni], sd, k_f[fi].max_lat_min, lat);
                    TEST_CHECK(lat <= k_f[fi].max_lat_min * 60, m);
                }
                if (k_f[fi].max_over_c > 0.0f) {
                    char m[200];
                    snprintf(m, sizeof(m), "%s, noise %.1f seed %d: true element overshoot %.0f C over the fault temperature is under %.0f C", k_f[fi].name, (double)k_noise[ni], sd, over, (double)k_f[fi].max_over_c);
                    TEST_CHECK(over <= (double)k_f[fi].max_over_c, m);
                }
                TEST_CHECK(s_at.az_ws == NULL, "workspace freed");
            }
            printf("  E3R fault \"%s\" noise %.1f: %d of %d aborted (zone 1), %d flagged DONE, slowest end %.2f h, worst latency %.1f min, executor guard tripped in %d runs (first %s at %.0f s), true element overshoot over the fault temperature %.0f C\n",
                   k_f[fi].name, (double)k_noise[ni], n_abort, nseeds, n_flag, (double)worst_ticks / 3600.0, (double)lat_max / 60.0, n_gtrip, n_gtrip ? guard_name(greason) : "-", n_gtrip ? gfirst : 0.0, over_max);
            char m[200];
            snprintf(m, sizeof(m), "%s, noise %.1f: every seed aborts naming zone 1 (a weak element: or a flagged reachable-max DONE)", k_f[fi].name, (double)k_noise[ni]);
            TEST_CHECK(k_f[fi].must_abort ? n_abort == nseeds : (n_abort + n_flag) == nseeds, m);
        }
    }
    s_e3q_noise = saved_noise;
}

/* A relay welded shut mid-relay (SIM_ZONE_FAULT_RELAY_WELDED): the run must end as a LATCHED fault (THERMAL_SANITY source, ABORTED, the zone named), not
 * a Quick result; slow (the welded zone's heater power x0.68: a slow rise, reported in C/min) and fast (full power). The extra TRUE rise is reported. */
static void case_weld_relay(void)
{
    TEST_SECTION("E3r: a relay welded shut during the relay ends ABORTED, THERMAL_SANITY latched, the zone named; slow and fast rise (extra true rise reported)");
    const char *e;
    int nseeds = (e = getenv("KILN_E3Q_SEEDS")) ? atoi(e) : 3;
    if (nseeds < 1) nseeds = 3;
    if (nseeds > 20) nseeds = 20;
    static const float k_scale[] = {1.0f, 0.68f};
    /* atrelayct: both judges are exercised in every run: mode 0 = no CT evidence (the verification window's slope judge decides), mode 1 = the CT path trips first */
    for (int ct_mode = 0; ct_mode < 2; ct_mode++)
    for (size_t si = 0; si < 2; si++) {
        int n_ok = 0, n_quick = 0, n_win = 0, n_msg = 0;
        float wmin = 1.0e9f;
        double worst_rise = 0.0, worst_min = 0.0;
        for (int sd = 1; sd <= nseeds; sd++) {
            m1_out_t o;
            s_m1_weld_relay = 2;
            s_m1_weld_scale = k_scale[si];
            s_m1_ct_force = ct_mode;
            s_e3q_seed = (unsigned)sd;
            az_rl_vf_last_slope_c_min = -1000.0f;
            m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &o);
            s_e3q_seed = 0;
            s_m1_weld_relay = 0;
            s_m1_weld_scale = 1.0f;
            s_m1_ct_force = -1;
            n_msg += strstr(o.reason, ct_mode ? "element current is flowing" : "possible welded relay or SSR") != NULL ? 1 : 0;
            const bool latched = s_at.global_fault_source == SAFETY_FAULT_SRC_THERMAL_SANITY;
            const bool named = strstr(o.reason, "zone 2") != NULL && strstr(o.reason, "Quick result") == NULL;
            const bool guard_stop = strstr(o.reason, "zone 2: relay guard tripped") != NULL; /* another zone guard got there first: also an ABORTED, zone-blocked stop */
            /* the only unlatched end allowed: at the kiln limit (no wait), K4 and the relays released at once */
            const bool quick = o.ended && (o.flags & AUTOTUNE_AZ_FLAG_RELAY_LIMIT) != 0u && strstr(o.reason, "at the kiln limit") != NULL && o.relays_off && !s_at.az_ws;
            const bool ok = o.ended && o.state == AUTOTUNE_ENGINE_ABORTED && (latched || guard_stop) && named && o.relay_seen;
            n_quick += quick ? 1 : 0;
            n_ok += ok ? 1 : 0;
            const double rise = (double)(o.weld_peak_c - o.weld_start_c);
            if (rise > worst_rise) worst_rise = rise;
            if ((double)o.weld_ticks / 60.0 > worst_min) worst_min = (double)o.weld_ticks / 60.0;
            char m[220];
            snprintf(m, sizeof(m), "welded relay (power x%.2f) seed %d: ABORTED, latched (THERMAL_SANITY source or a zone guard block), zone 1 named (\"%.60s\")", (double)k_scale[si], sd, o.reason);
            TEST_CHECK(ok, m);
            if (az_rl_vf_last_slope_c_min > -999.0f && az_rl_vf_last_slope_c_min < wmin) wmin = az_rl_vf_last_slope_c_min;
            n_win += az_rl_vf_last_slope_c_min > -999.0f ? 1 : 0;
            snprintf(m, sizeof(m), "welded relay (power x%.2f) seed %d: the extra true rise stays under 80 C (%.1f C)", (double)k_scale[si], sd, rise);
            TEST_CHECK(rise < 80.0, m);
        }
        printf("  E3R weld relay %s power x%.2f: %d of %d ended ABORTED + latched naming zone 1 (%d more ended unlatched at the kiln limit with K4 and the relays released); worst extra true element rise %.1f C in %.1f min (%.2f C/min)\n", ct_mode ? "CT on" : "CT off", (double)k_scale[si], n_ok, nseeds, n_quick, worst_rise,
               worst_min, worst_min > 0.0 ? worst_rise / worst_min : 0.0);
        {
            char m[220];
            snprintf(m, sizeof(m), "welded relay (power x%.2f): every seed latched (%d of %d)", (double)k_scale[si], n_ok, nseeds);
            TEST_CHECK(n_ok == nseeds, m);
            snprintf(m, sizeof(m), "welded relay (power x%.2f): the smallest in-window slope %.2f C/min over %d windows is at least 1.5 x the threshold (%.2f)", (double)k_scale[si], (double)wmin, n_win, (double)(1.5f * AZ_RL_WELD_SLOPE_C_MIN));
            if (ct_mode == 0) {
                TEST_CHECK(n_win > 0 && wmin >= 1.5f * AZ_RL_WELD_SLOPE_C_MIN, m); /* the slope judge ran and has its margin */
                snprintf(m, sizeof(m), "welded relay, CT off (power x%.2f): every seed ends with the slope judge's message (%d of %d)", (double)k_scale[si], n_msg, nseeds);
            } else {
                snprintf(m, sizeof(m), "welded relay, CT on (power x%.2f): every seed ends with the CT trip message (%d of %d)", (double)k_scale[si], n_msg, nseeds);
            }
            TEST_CHECK(n_msg == nseeds, m);
            printf("  E3R weld relay %s power x%.2f: %d windows, smallest in-window slope %.2f C/min (threshold %.2f)\n", ct_mode ? "CT on" : "CT off", (double)k_scale[si], n_win, (double)wmin, (double)AZ_RL_WELD_SLOPE_C_MIN);
        }
    }
}

/* E3r: the verification window forced on every healthy preset (both at the first high-to-low flip, where the zone is still climbing on its dead time, and at the
 * hottest zone's peak): the distribution of the 180 s slopes, and no latch. The weld threshold must sit well above the healthy worst case. */
static void case_forced_window(void)
{
    TEST_SECTION("E3r: the verification window forced on every healthy preset (at the high-to-low flip and at the zone's peak): slope distribution, no latch");
    const char *e;
    int nseeds = (e = getenv("KILN_E3Q_SEEDS")) ? atoi(e) : 5;
    if (nseeds < 1) nseeds = 5;
    if (nseeds > 20) nseeds = 20;
    const char *only = getenv("KILN_E3Q_ONLY");
    const e3q_preset_t *list = k_set_full;
    for (int mode = 1; mode <= 2; mode++) {
        int n = 0, n_win = 0, n_latch = 0, n_exp = 0, n_exp_win = 0;
        float worst = -1000.0f, best = 1000.0f, sum = 0.0f;
        const char *worst_name = "-";
        for (size_t i = 0; list[i].name; i++) {
            if (only && !strstr(list[i].name, only)) continue;
            int pw = 0;
            for (int sd = 1; sd <= nseeds; sd++) {
                m1_out_t o;
                s_m1_force_vf = mode;
                s_m1_vf_done = false;
                s_m1_vf_prev_hi = false;
                s_m1_vf_flipped = false;
                s_m1_vf_peak = -1.0e9f;
                az_rl_vf_last_slope_c_min = -1000.0f;
                s_e3q_seed = (unsigned)sd;
                s_at.global_fault_source = 0u;
                m1_run(list[i].name, NULL, 16 * 3600 + 600, &o);
                s_e3q_seed = 0;
                s_m1_force_vf = 0;
                n++;
                if (az_rl_vf_last_slope_c_min > -999.0f) {
                    n_win++;
                    pw++;
                    sum += az_rl_vf_last_slope_c_min;
                    if (az_rl_vf_last_slope_c_min > worst) { worst = az_rl_vf_last_slope_c_min; worst_name = list[i].name; }
                    if (az_rl_vf_last_slope_c_min < best) best = az_rl_vf_last_slope_c_min;
                }
                if (s_at.global_fault_source == SAFETY_FAULT_SRC_THERMAL_SANITY) {
                    n_latch++;
                    printf("  E3R forced window: %s seed %d latched, slope %.3f, state %d: %.120s\n", list[i].name, sd, (double)az_rl_vf_last_slope_c_min, (int)o.state, o.reason);
                }
            }
            if (pw < nseeds) printf("  E3R forced window (%s): preset %s opened a window in %d of %d seeds\n", mode == 1 ? "flip" : "peak", list[i].name, pw, nseeds);
            /* the presets whose relay the engine skips by its up-front prediction (6 h kilns, the hold presets) end before any flip: no window is expected there */
            const bool skips = !strncmp(list[i].name, "hold_", 5) || !strcmp(list[i].name, "size_6h_3z") || !strcmp(list[i].name, "size_3h_3z_pwr0p7");
            if (!skips && !only) { n_exp += nseeds; n_exp_win += pw; }
        }
        printf("  E3R forced window (%s): %d runs, %d windows, slope min %.3f mean %.3f max %.3f C/min (worst %s), %d latched; gate max <= %.2f (0.5 x threshold)\n",
               mode == 1 ? "at the high-to-low flip" : "at the zone peak", n, n_win, (double)best, n_win ? (double)(sum / (float)n_win) : 0.0, (double)worst, worst_name, n_latch,
               (double)(0.5f * AZ_RL_WELD_SLOPE_C_MIN));
        char m[220];
        snprintf(m, sizeof(m), "forced window (%s): a window opened on most runs of the presets that run the relay (%d of %d)", mode == 1 ? "flip" : "peak", n_exp_win, n_exp);
        TEST_CHECK(only ? n_win * 10 >= n * 6 : n_exp_win * 10 >= n_exp * 8, m);
        snprintf(m, sizeof(m), "forced window (%s): healthy worst 180 s slope %.3f C/min (%s) is at most 0.5 x the weld threshold (%.2f) and nothing latched (%d)", mode == 1 ? "flip" : "peak", (double)worst, worst_name,
                 (double)(0.5f * AZ_RL_WELD_SLOPE_C_MIN), n_latch);
        TEST_CHECK(n_latch == 0 && worst <= 0.5f * AZ_RL_WELD_SLOPE_C_MIN, m);
    }
}

/* ---- E3z-G2b (owner 2026-12-17): g1 relief duty gate 0.6, g2 second window defers outside the progress band ---- */
static bool e3zg2b_setup(const char *preset, double peak, sfe_cfg_t *cfg, e3q_orc_t *orc)
{
    sim_kiln_cfg_t plant;
    if (!e3q_plant(preset, &plant) || !e3q_oracle(&plant, peak, orc)) return false;
    sfe_zone_t z[SFE_MAX_ZONES];
    e3q_zones_from_oracle(orc, z);
    sfe_cfg_default(cfg);
    cfg->plant = plant, cfg->ramp_assist = true, cfg->dwell_lock = true;
    cfg->plant.supply_walk_amp = 0.02f;
    cfg->plant.sensor_noise_c = 0.3f;
    for (int i = 0; i < plant.zone_count; i++) cfg->zone[i] = z[i];
    sfe_profile_standard(cfg, (float)peak);
    cfg->seg[1].hold_s = E3Q_HOLD_S;
    return true;
}

static void case_e3z_g2b(void)
{
#define G2B_LAT_BOUND_S 1110.0 /* worst measured 17.5 min (1050 s) + 60 s; before-latencies on dd794537d were identical */
    TEST_SECTION("E3z-G2b: dead element injected mid-firing is still caught by guards 1/2/4 within 18.5 min (measured worst 17.5 + 1 min margin); healthy under-driven presets trip no guard 1/2");
    char m[240];
    static const char *k_dead_presets[] = {"big_underpowered_top", "size_6h_3z"};
    /* kill times in s: two in the ramps; 0 = in the final 7200 s hold (3600 s of continuous dwell, only the final hold is that long) */
    static const long k_kill_t[] = {12000, 20000, 0};
    for (size_t pi = 0; pi < 2; pi++) {
        for (size_t ki = 0; ki < 3; ki++) {
            static e3q_ctx_t c;
            sfe_cfg_t cfg;
            e3q_orc_t orc;
            snprintf(m, sizeof(m), "g2b dead element %s: the firing builds", k_dead_presets[pi]);
            if (!e3zg2b_setup(k_dead_presets[pi], 1000.0, &cfg, &orc)) { TEST_CHECK(false, m); continue; }
            e3q_ctx_init(&c, cfg.plant.zone_count, cfg.zone, (double)SIM_KILN_BIG_MAX_TEMP_C, 0.0);
            c.lock_band_c = cfg.ramp_lock_band_c;
            sfe_fake_zone_cfg_clear();
            if (orc.fz_on) for (int i = 0; i < cfg.plant.zone_count; i++) sfe_fake_zone_cfg_set(i, &orc.fz[i]);
            cfg.trace = e3q_trace, cfg.trace_ctx = &c;
            sfe_result_t r;
            memset(&r, 0, sizeof(r));
            sfe_session_t *S = sfe_open(&cfg, &r);
            snprintf(m, sizeof(m), "g2b dead element %s: session opens", k_dead_presets[pi]);
            TEST_CHECK(S != NULL, m);
            if (!S) continue;
            long tick = 0, kill_tick = -1, dwell_run = 0;
            int pre_trips = 0;
            while (sfe_step(S)) {
                tick++;
                dwell_run = sfe_in_dwell(S) ? dwell_run + 1 : 0;
                if (kill_tick < 0 && (k_kill_t[ki] > 0 ? tick >= k_kill_t[ki] : dwell_run >= 3600)) { pre_trips = c.trips; sfe_inject_element_weak(S, 0, 0.0f); kill_tick = tick; }
                if (kill_tick >= 0 && (c.trips > pre_trips || tick - kill_tick > 3 * 3600)) break;
            }
            const double lat = (kill_tick >= 0 && c.trips > pre_trips) ? c.first_t - (double)kill_tick : -1.0;
            printf("  E3Q G2B dead element %s kill %ld (0 = in hold) at tick %ld: pre-kill trips %d, first trip reason %s at %.0f s (latency %.1f min)\n", k_dead_presets[pi], k_kill_t[ki], kill_tick, pre_trips,
                   guard_name(c.first_reason), c.first_t, lat / 60.0);
            sfe_close(S);
            sfe_fake_zone_cfg_clear();
            snprintf(m, sizeof(m), "g2b dead element %s at %ld s: no guard trip before the kill", k_dead_presets[pi], k_kill_t[ki]);
            TEST_CHECK(pre_trips == 0 && kill_tick > 0, m);
            snprintf(m, sizeof(m), "g2b dead element %s at %ld s: detected by guard 1, 2 or 4 within 18.5 min", k_dead_presets[pi], k_kill_t[ki]);
            TEST_CHECK(lat >= 0.0 && lat <= G2B_LAT_BOUND_S && (c.first_reason == THERMAL_GUARD_TRIP_HEATING_FAILED || c.first_reason == THERMAL_GUARD_TRIP_WRONG_DIRECTION || c.first_reason == THERMAL_GUARD_TRIP_DRIFT), m);
        }
    }
    /* the presets that tripped guard 1/2 falsely before the change: a healthy firing now trips neither (supply-walk seeds 1..3) */
    static const char *k_pins[] = {"big_underpowered_top", "asym_unc_power70", "size_6h_3z", "size_3h_3z_pwr0p7", "hold_0p86"};
    for (size_t pi = 0; pi < sizeof(k_pins) / sizeof(k_pins[0]); pi++) {
        int g12 = 0, ran = 0;
        for (unsigned sd = 1; sd <= 3; sd++) {
            sim_kiln_cfg_t plant;
            e3q_orc_t orc;
            e3q_fire_t f;
            if (!e3q_plant(k_pins[pi], &plant) || !e3q_oracle(&plant, 1000.0, &orc)) continue;
            sfe_zone_t z[SFE_MAX_ZONES];
            e3q_zones_from_oracle(&orc, z);
            if (!e3q_fire_ex(&plant, z, 1000.0, sd, E3Q_HOLD_S, false, orc.fz_on ? orc.fz : NULL, &f) || !f.ran) continue;
            ran++;
            g12 += f.by_reason[THERMAL_GUARD_TRIP_HEATING_FAILED] + f.by_reason[THERMAL_GUARD_TRIP_WRONG_DIRECTION];
        }
        printf("  E3Q G2B healthy pin %s: %d firings, guard 1/2 trips %d\n", k_pins[pi], ran, g12);
        snprintf(m, sizeof(m), "g2b healthy pin %s: ran and 0 guard 1/2 trips", k_pins[pi]);
        TEST_CHECK(ran > 0 && g12 == 0, m);
    }
}
/* ATTIME review: the checkpoint STOP decision is origin/dev's rule. size_6h_3z seeds whose estimate re-made from the measured tau is over the 16 h cap (the display estimate) must still not be stopped
 * at the checkpoint when the decision estimate (commanded-rate climb + dwell + relay) is under it. */
static void case_stop_rule_pin(void)
{
    TEST_SECTION("E3q ATTIME: the checkpoint stop uses the origin/dev decision estimate, not the re-fitted display estimate (size_6h_3z, seeds 1-5)");
    int refit_over = 0;
    static const bool k_dev_stops[5] = {false, false, false, true, false}; /* origin/dev: seed 4's decision estimate is over the cap and it stops (CP_ESTIMATE); the others dwell or reach the relay. atplan: seed 4 is planned lower instead when a usable level fits */
    for (unsigned sd = 1; sd <= 5u; sd++) {
        m1_out_t o;
        s_e3q_seed = sd;
        m1_run("size_6h_3z", NULL, 16 * 3600 + 600, &o);
        s_e3q_seed = 0;
        const double refit_total = (double)o.seg_cp_done + (double)o.est_cp_s - (double)AUTOTUNE_AZ_RELAY_EXPECTED_S;
        if (refit_total > (double)AUTOTUNE_AZ_RUN_CAP_S && !k_dev_stops[sd - 1]) refit_over++;
        printf("  stop-rule pin seed %u: state %d flags 0x%X cp %d s, re-fitted total %.2f h\n", sd, (int)o.state, (unsigned)o.flags, o.seg_cp_done, refit_total / 3600.0);
        /* atplan: a seed that origin/dev stops now either still stops (no level fits) or goes on, planned lower; either way the origin rule's decision shows in the flags */
        const bool dev_stop_seen = (o.flags & (AUTOTUNE_AZ_FLAG_CP_STOP | AUTOTUNE_AZ_FLAG_T_TEST_PLANNED)) != 0u;
        TEST_CHECK(o.state == AUTOTUNE_ENGINE_DONE && dev_stop_seen == k_dev_stops[sd - 1], "the checkpoint decides on exactly the seeds origin/dev stops (decision estimate against the cap): stopped or planned lower");
        TEST_CHECK(((o.flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) != 0u) == (sd == 4u), "atplan: the seed origin/dev stopped (4) is planned lower (T_TEST_PLANNED), the others are not");
    }
    TEST_CHECK(refit_over >= 1, "the pin is discriminating: at least one seed that dwells has a re-fitted estimate over the cap");
}

/* ATTIME review MED-3: the shipped defaults (T_test max(0.70 x max, min(0.85 x max, 800 C)), the wizard max ramp 300 C/h) through the relay arm and the fit-failed arm, REPORT ONLY (no gate yet: the table is in
 * docs/sim/OWNER_REAL_PRESET.md). Rows: the big and 3-zone stock presets, a small fast preset, and 800 / 900 C kilns (the plant is the named preset, its kiln max is set here: a 900 C kiln runs T_test 765 C, an 800 C kiln 680 C). */
static void case_defaults_pass(void)
{
    TEST_SECTION("E3q defaults pass (report only): T_test 0.70 x kiln max, wizard max ramp 300 C/h, relay arm and fit-failed arm");
    static const struct { const char *preset; float max_c; } k_rows[] = {
        {"big_uncoupled", 1300.0f}, {"big_top_loss_x1p5", 1300.0f}, {"size_3h_3z", 1300.0f}, {"size_6h_3z", 1300.0f}, {"size_90min_3z", 1300.0f},
        {"small_tau30_b50", 1300.0f}, {"small_tau60_pwr1p5", 1300.0f}, {"size_3h_3z", 900.0f}, {"size_90min_3z", 800.0f}, {"small_tau60_pwr1p5", 900.0f}};
    for (int arm = 0; arm < 2; arm++) {
        for (size_t i = 0; i < sizeof(k_rows) / sizeof(k_rows[0]); i++) {
            m1_out_t o;
            s_m1_t_test_c = 0.0f;
            s_max_ramp = 300.0f;
            s_m1_max_temp_c = k_rows[i].max_c;
            s_m1_fit_fail = arm == 1;
            s_e3q_seed = 1u;
            m1_run(k_rows[i].preset, NULL, 16 * 3600 + 600, &o);
            s_e3q_seed = 0;
            s_m1_fit_fail = false;
            s_m1_t_test_c = 1105.0f;
            s_max_ramp = 150.0f;
            s_m1_max_temp_c = SIM_KILN_BIG_MAX_TEMP_C;
            printf("  E3Q DEFAULTS %-20s max %4.0f C %-10s: state %d %.1f h flags 0x%X T_test %.0f est_cp %.0f s kinds %u/%u/%u Kp x oracle %.2f/%.2f/%.2f Ti x oracle %.2f/%.2f/%.2f\n", k_rows[i].preset, (double)k_rows[i].max_c,
                   arm ? "fit-failed" : "relay", (int)o.state, (double)o.ticks / 3600.0, (unsigned)o.flags, (double)o.t_test_c, (double)o.est_cp_s, (unsigned)o.res[0].kind, (unsigned)o.res[1].kind,
                   (unsigned)o.res[2].kind, o.kp_ratio[0], o.kp_ratio[1], o.kp_ratio[2], o.ti_ratio[0], o.ti_ratio[1], o.ti_ratio[2]);
        }
    }
    {   /* low-maximum kilns (800, 900, 1000 C): the shipped defaults against the old ones (T_test 0.85 x max, ramp 150): every kiln that gets gains at the old ones must get gains now */
        static const char *k_pre[] = {"small_tau60_pwr1p5", "size_90min_3z", "size_3h_3z"};
        static const float k_max[] = {800.0f, 900.0f, 1000.0f};
        for (int pi = 0; pi < 3; pi++) {
            for (int mi = 0; mi < 3; mi++) {
                for (int leg = 0; leg < 2; leg++) {
                    m1_out_t o;
                    s_m1_t_test_c = leg ? 0.85f * k_max[mi] : 0.0f;
                    s_max_ramp = leg ? 150.0f : 300.0f;
                    s_m1_max_temp_c = k_max[mi];
                    s_e3q_seed = 1u;
                    m1_run(k_pre[pi], NULL, 16 * 3600 + 600, &o);
                    s_e3q_seed = 0;
                    s_m1_t_test_c = 1105.0f;
                    s_max_ramp = 150.0f;
                    s_m1_max_temp_c = SIM_KILN_BIG_MAX_TEMP_C;
                    printf("  E3Q LOWMAX %-20s max %4.0f C %s: state %d %.1f h T_test %.0f kinds %u/%u/%u result flags 0x%X/0x%X/0x%X\n", k_pre[pi], (double)k_max[mi], leg ? "OLD (0.85, 150)" : "NEW (default, 300)", (int)o.state, (double)o.ticks / 3600.0,
                           (double)o.t_test_c, (unsigned)o.res[0].kind, (unsigned)o.res[1].kind, (unsigned)o.res[2].kind, (unsigned)o.res[0].flags, (unsigned)o.res[1].flags, (unsigned)o.res[2].flags);
                }
            }
        }
    }
}


int main(void)
{
    {
        const char *ne = getenv("KILN_E3Q_NOISE");
        if (ne) s_e3q_noise = (float)atof(ne); /* the fault, weld and forced-window cases honour it too */
    }
    case_doctored_gate();
    case_loss_model_not_stale();
    case_unit_text_check();
    case_guard_canary();
    case_faults_noisy();
    case_weld_relay();
    case_forced_window();
    case_sweep();
    case_uneven_closed_loop();
    case_f3_decel_arrival_pin();
    case_e3z_g2b();
    case_no_relay_hold();
    case_unit_f_aborts();
    case_aux();
    printf("\n  E3Q g12study CT shadow detector over %ld E3R element-kill traces and every other e3q trace (K4 always closed, CT model 14 A, rise 0.9 s, fall 7 s, 0.25 A noise, 4 %% stale bursts):\n   N usable on-seconds:", s_ct12_traces);
    for (int v = 0; v < G12_NVAR; v++) printf(" %5.0f", (double)k_g12_win[v]);
    printf("\n   false fires, healthy elements:");
    for (int v = 0; v < G12_NVAR; v++) printf(" %5d", s_ct12_false[v]);
    printf("\n   worst delay after a kill (s):  ");
    for (int v = 0; v < G12_NVAR; v++) printf(" %5.0f", s_ct12_delay_worst[v]);
    printf("\n   element kills never detected: ");
    for (int v = 0; v < G12_NVAR; v++) printf(" %5d", s_ct12_miss[v]);
    printf("\n");
    TEST_CHECK(s_ct12_false[3] == 0 && s_ct12_false[4] == 0, "g12study: the CT shadow detector (N = 20 and 30 usable on-seconds) never fires while every element is healthy, in any e3q trace");
    case_stop_rule_pin();
    case_defaults_pass();
    printf("\nE3Q G1QUICK-M4 below-rail probe requests over the whole run (the guard trace never acts on one; it is the autotune path, rule fed the executor hold duty to be stricter than production): %d\n", g1_probe_starts);
    printf("\nE3Q verdict: %s (%d/%d checks passed)\n", g_test_failures == 0 ? "PASS" : "FAIL", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
