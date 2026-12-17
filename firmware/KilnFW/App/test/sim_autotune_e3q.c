// sim_autotune_e3q -- E3q of docs/AUTOTUNE_ALL_ZONES_PLAN.md: end-to-end acceptance of the all-zones autotune.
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
//   guards   per guard (1, 2, 3, 4, 6), seeds that tripped it in the closed-loop firing of the engine gains against ORACLE: fails
//            on a two-sided Fisher exact p < 0.05 with M1 above ORACLE (the S4 rule), per preset and pooled; a preset whose ORACLE
//            trips on > 50 % of the seeds is saturated (reported). Bring-up trips are counted per guard against the E3d rates.
//   closed   overshoot <= ORACLE + max(0.5 C, s); every zone reaches within 2 C wherever ORACLE does; undershoot (persistent offset
//   loop     below the setpoint in the second half of the hold) <= ORACLE + max(0.5 C, s). Both are reported for every run.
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

#include "sim_plant.h"
#include "sim_kiln_presets.h"
#include "sim_autotune_fake_exec.h"
#include "../drivers/control/thermal_guard.h"
#include "../drivers/control/autotune_az_result_ok.h"

/* ---- guard trace (the S4 guard mirror, real thermal_guard.c) ---------------------------------------------------- */
#define E3Q_NZ 3
#define E3Q_REASONS 12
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
    double off_at[7][E3Q_NZ];  /* smoothed error at 5, 10, 20, 30, 45, 60, 90 min after the setpoint reached the peak */
    bool off_set[7];
    double last_t;
} e3q_ctx_t;
static e3q_ctx_t s_bu_ctx;     /* the bring-up session's ctx (chained by the fx_set_template wrapper) */
static const double k_off_min[7] = {5, 10, 20, 30, 45, 60, 90};

static float mirror_sanity_rate(float target_rate_c_per_s, bool stretch)
{
    if (stretch) return 0.5f;
    float r = fabsf(target_rate_c_per_s) * 60.0f;
    return (r > 0.0f && r < 0.5f) ? r : 0.5f;
}
static float mirror_drift_band(float lock_band_c, bool extend)
{
    float ext = ((lock_band_c > 0.0f) ? lock_band_c : 25.0f) + 5.0f;
    return (extend && ext > 25.0f) ? ext : 25.0f;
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
    (void)relay;
    e3q_ctx_t *c = (e3q_ctx_t *)vctx;
    const sfe_tick_info_t *ti = sfe_tick_info();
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
                if (tin >= 0.5 * c->hold_len) c->msum[i] += (double)rd[i] - (double)sp[i];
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
    if (c->guards_on) {
        for (int i = 0; i < c->nz; i++) {
            const float rate_cpm = c->have_prev ? fabsf(sp[i] - c->prev_sp[i]) * 60.0f : 0.0f;
            thermal_guard_cfg_t g = c->gc[i];
            if (ti->valid) {
                g.sanity_rate_c_per_min = mirror_sanity_rate(ti->stretched ? ti->stretch_rate_c_per_s : rate_cpm / 60.0f, ti->stretched);
                g.drift_hysteresis_c = mirror_drift_band(ti->lock_band_c, ti->ramp_lock_held || ti->arrival_waiting);
            } else {
                g.sanity_rate_c_per_min = (rate_cpm > 0.0f && rate_cpm < 0.5f) ? rate_cpm : 0.5f;
                g.drift_hysteresis_c = 25.0f;
            }
            g.frozen_window_s = 1.0e9f; /* guard 7 off: the noise-free hold looks frozen */
            thermal_guard_input_t in;
            memset(&in, 0, sizeof(in));
            in.sensor_ok = true, in.measurement_c = rd[i], in.setpoint_c = sp[i], in.commanded_duty = duty[i], in.dt_s = 1.0f;
            if (ti->valid) {
                in.finish_short = ti->finish_short[i], in.g1_defer = ti->g1_defer[i];
                in.slow_climb_ok = ti->ramp_lock_held || ti->stretched || ti->arrival_waiting;
            }
            if (thermal_guard_tick(&c->gs[i], &g, &in)) {
                const int r = (int)c->gs[i].reason;
                c->trips++;
                if (c->trips == 1) { c->first_reason = r, c->first_t = t_s; }
                if (c->trips == 1 && r == THERMAL_GUARD_TRIP_HEATING_FAILED && getenv("KILN_E3Q_G1LOG") != NULL)
                    printf("  E3Q G1 %s%s zone %d at %.0f s: min commanded duty over the guard window %.3f (relief needs >= %.2f), duty now %.3f, setpoint %.1f reading %.1f\n", s_g1_who, s_g1_tag, i, t_s,
                           (double)c->gs[i].progress_window_min_duty, (double)THERMAL_GUARD_G1_RELIEF_DUTY_MIN, (double)duty[i], (double)sp[i], (double)rd[i]);
                if (r >= 0 && r < E3Q_REASONS) c->by_reason[r]++;
            }
            c->prev_sp[i] = sp[i];
        }
        c->have_prev = true;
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
static float s_e3q_noise = 0.3f;  /* KILN_E3Q_NOISE: sensor noise of a seeded run (peak to peak, C) */
static void (*s_e3q_tick_cb)(void); /* called before every executor tick (the aux hook, set after the m1 include) */
static bool e3q_fx_tick(void)
{
    if (s_e3q_tick_cb) s_e3q_tick_cb();
    return fx_tick();
}

static void e3q_set_template(const sfe_cfg_t *t, float max_temp_c, float max_ramp)
{
    sfe_cfg_t c = *t;
    if (s_e3q_seed) {
        c.plant.supply_walk_amp = s_e3q_walk;
        c.plant.supply_walk_seed = s_e3q_seed * 77u;
        c.plant.sensor_noise_c = s_e3q_noise;
    }
    memset(&s_bu_ctx, 0, sizeof(s_bu_ctx));
    s_bu_ctx.nz = c.plant.zone_count;
    s_bu_ctx.guards_on = true;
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
    return true;
}

typedef struct { bool ok; int nz; double uh[3], kp[3], ti[3], ff_k[3], ff_tau[3], ff_l[3], range[3]; } e3q_orc_t;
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
} e3q_fire_t;

#define E3Q_HOLD_S 7200.0f
static bool e3q_fire(const sim_kiln_cfg_t *plant, const sfe_zone_t z[SFE_MAX_ZONES], double peak, unsigned seed, e3q_fire_t *m)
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
    cfg.seg[1].hold_s = E3Q_HOLD_S;
    e3q_ctx_init(&c, nz, cfg.zone, (double)SIM_KILN_BIG_MAX_TEMP_C, (double)(float)peak);
    c.hold_len = (double)E3Q_HOLD_S;
    c.lock_band_c = cfg.ramp_lock_band_c;
    cfg.trace = e3q_trace, cfg.trace_ctx = &c;
    sfe_result_t r;
    memset(m, 0, sizeof(*m));
    if (!sfe_run(&cfg, &r)) return false;
    m->ran = true;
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
    m->settle_s = c.last_bad_t + 1.0;
    m->never_settled = c.last_bad_t >= c.last_t - 5.0;
    memcpy(m->off_at, c.off_at, sizeof(m->off_at));
    memcpy(m->off_set, c.off_set, sizeof(m->off_set));
    m->trips = c.trips, m->first_reason = c.first_reason;
    memcpy(m->by_reason, c.by_reason, sizeof(m->by_reason));
    return true;
}

static void e3q_zones_from_result(const m1_out_t *o, int nz, sfe_zone_t z[SFE_MAX_ZONES])
{
    sfe_cfg_t d;
    sfe_cfg_default(&d);
    for (int i = 0; i < nz; i++) {
        const az_result_t *r = &o->res[i];
        z[i] = d.zone[i];
        /* E3u (MED-2): ONLY what Accept persists (az_accept_stored_l: ff_l_s, else l_s). The PID range is not persisted: the production executor derives it
         * from this model (pid_range_model.h, the engine's own formula) at the commanded setpoint, so the sim zone is flagged derive_range. */
        float l_store = (isfinite(r->ff_l_s) && r->ff_l_s > 0.0f) ? r->ff_l_s : r->l_s;
        /* diagnostic only (E3w item 2, KILN_E3Q_SCALEDL): a tangent-L result's feed-forward dead time from the scaled gain-design L' (0.25 x tangent, floor 90 s) + the window instead of the raw tangent + window */
        if (getenv("KILN_E3Q_SCALEDL") != NULL && (r->flags & AUTOTUNE_AZ_RF_TANGENT_L) && isfinite(r->tan_l_s) && r->tan_l_s > 0.0f && isfinite(l_store)) {
            const float scaled = fmaxf(0.25f * r->tan_l_s, 90.0f);
            l_store = l_store - r->tan_l_s + scaled;
        }
        z[i].pid = (pid_cfg_t){.kp = r->kp, .ki = r->kp / r->ti_s, .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f, .pid_range_c = 25.0f};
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
typedef struct {
    int n_run, n_done, n_dwell, n_cp_stop, n_reach_stop, n_abort, n_onezone, n_cap, n_notruth, n_unsoaked, n_unsoaked_ref, n_relay_time, n_budget, n_unacc_fired;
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
 int n_loopweak;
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
typedef struct { const char *preset, *metric; double bound; } e3q_shift_t;
static const e3q_shift_t k_shift[] = {
    {"big_uncoupled", "over_excess", 0.9623},
    {"big_uneven_power70", "cap_runs", 1.0000},
    {"big_dead_time_x2", "unsoaked_runs", 1.0000},
    {"big_dead_time_x2", "cap_runs", 1.0000},
    {"big_dead_time_x2", "over_excess", 1.9049},
    {"big_coupling_strong", "over_excess", 0.7775},
    {"big_coupling_vstrong", "over_excess", 0.8527},
    {"asym_unc_power70", "cap_runs", 1.0000},
    {"asym_unc_toploss", "K_i", 0.0625},
    {"small_tau30_pwr0p7", "K_i", 0.0641},
    {"small_tau30_pwr0p7", "over_excess", 0.9782},
    {"small_tau60_pwr1p5", "unsoaked_runs", 1.0000},
    {"size_3h_3z", "over_excess", 0.6679},
    {"size_3h_3z_b20", "cap_runs", 1.0000},
    {"size_6h_3z", "K_i", 0.0987},
    {"size_6h_3z", "over_excess", 1.5198},
    {"size_20min_1z@fitfail", "over_excess", 1.3441},
    {"small_tau30_b50@fitfail", "over_excess", 0.9598},
    {"small_tau30_pwr0p7@fitfail", "over_excess", 1.2061},
    {"small_tau60_pwr0p7@fitfail", "over_excess", 1.2204},
    {"small_tau60_pwr1p5@fitfail", "over_excess", 1.1172},
    {"size_90min_3z@fitfail", "over_excess", 1.4177},
    {"size_3h_3z_b20@fitfail", "over_excess", 2.0180},
    {"ALL", "bringup_g3", 25.0000},
    {NULL, NULL, 0.0}};
/* Count floors (5 seeds): how many runs per preset end in a measured dwell, and how many of those are gated (soaked, with sim truth). A regression to
 * all-NOT_SOAKED, all-no-truth or all-no-dwell must fail, not pass vacuously. The hold_* presets and the two reach-stop kilns have few or no dwell
 * runs BY DESIGN (checkpoint stop / reach stop / refusal, see the plan's E3q note): their expected counts are listed as measured. */
typedef struct { const char *preset; int dwell, gated, fired, unacc; } e3q_exp_t; /* E3w LOW-4: fired = gated closed-loop firings (floor), unacc = fired runs Accept would refuse (exact pin) */
/* E3u MED-1: pinned relay-off outcomes of the loop-weak refusal (AZ_RES_LOOP_MIN, 5-seed runs): the refused seeds fire nothing; small_tau15 seed 4 (loop gain 2.73) is kept. */
typedef struct { const char *preset; int seed; bool refused; } e3q_nr_pin_t;
static const e3q_nr_pin_t k_nr_pin[] = {
    {"small_tau15", 1, true}, {"small_tau15", 2, true}, {"small_tau15", 3, true}, {"small_tau15", 4, false}, {"small_tau15", 5, true},
    {NULL, 0, false}};
static const e3q_exp_t k_exp[] = {
    {"big_uncoupled", 5, 5, 5, 0},
    {"big_uneven_power70", 5, 5, 4, 1},
    {"big_top_loss_x1p5", 5, 5, 4, 1},
    {"big_dead_time_x2", 5, 4, 3, 1},
    {"big_underpowered_top", 5, 5, 5, 0},
    {"big_coupling_strong", 5, 5, 5, 0},
    {"big_coupling_vstrong", 5, 5, 5, 0},
    {"asym_unc_power70", 5, 5, 3, 2},
    {"asym_unc_toploss", 5, 5, 3, 2},
    {"size_20min_1z", 5, 5, 5, 0},
    {"small_tau15", 5, 5, 5, 0},
    {"small_tau15_b20", 5, 5, 5, 0},
    {"small_tau30_b50", 5, 5, 5, 0},
    {"small_tau30_pwr0p7", 5, 5, 5, 0},
    {"small_tau30_pwr1p5", 5, 5, 5, 0},
    {"small_tau60_pwr0p7", 5, 5, 5, 0},
    {"small_tau60_pwr1p5", 5, 4, 5, 0},
    {"size_90min_3z", 5, 5, 5, 0},
    {"size_3h_3z", 5, 5, 5, 0},
    {"size_3h_3z_b20", 5, 5, 4, 1},
    {"size_3h_3z_pwr0p7", 5, 5, 0, 2},
    {"size_6h_3z", 2, 2, 1, 0},
    {"hold_0p86", 4, 4, 0, 0},
    {"hold_1p10", 0, 0, 0, 0},
    {"hold_1p20", 0, 0, 0, 0},
    {"hold_1p10_6h", 0, 0, 0, 0},
    {NULL, 0, 0, 0, 0}};
/* E3x MED-1: the fit-failed pass (5 seeds): floor on gated firings and exact pin of the fired runs Accept would refuse, per preset (a regression that flags every run
 * of a preset, or empties it, must fail; the pass-level check only sees the pool). Regenerate with KILN_E3Q_GEN=1 (GEN_EXP_FF lines). */
typedef struct { const char *preset; int fired, unacc; } e3q_exp_ff_t;
static const e3q_exp_ff_t k_exp_ff[] = {
    {"big_uncoupled", 5, 0},
    {"big_uneven_power70", 4, 1},
    {"big_top_loss_x1p5", 4, 1},
    {"big_dead_time_x2", 3, 1},
    {"big_underpowered_top", 5, 0},
    {"big_coupling_strong", 5, 0},
    {"big_coupling_vstrong", 5, 0},
    {"asym_unc_power70", 3, 2},
    {"asym_unc_toploss", 3, 2},
    {"size_20min_1z", 5, 0},
    {"small_tau15", 1, 0},
    {"small_tau15_b20", 0, 0},
    {"small_tau30_b50", 5, 0},
    {"small_tau30_pwr0p7", 5, 0},
    {"small_tau30_pwr1p5", 4, 0},
    {"small_tau60_pwr0p7", 5, 0},
    {"small_tau60_pwr1p5", 4, 0},
    {"size_90min_3z", 5, 0},
    {"size_3h_3z", 5, 0},
    {"size_3h_3z_b20", 4, 1},
    {"size_3h_3z_pwr0p7", 0, 2},
    {"size_6h_3z", 1, 0},
    {"hold_0p86", 0, 0},
    {"hold_1p10", 0, 0},
    {"hold_1p20", 0, 0},
    {"hold_1p10_6h", 0, 0},
    {NULL, 0, 0}};
static int s_shift_hits, s_gen;
static bool s_fire_on = true; /* the closed-loop firings are on (KILN_E3Q_FIRE != 0) */
static bool s_nr;     /* a no-relay-gain pass (tangent SIMC gains): the report-only stress pass or the gated fit-failed pass */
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
static e3q_judged_t e3q_judge(const char *preset, const char *metric, double value, double limit, bool is_count, int nseeds, double *bound_out)
{
    if (isnan(value)) return E3Q_J_NAN;
    if (!(value > limit)) return E3Q_J_OK;
    const double scale = (double)nseeds / 5.0;
    for (size_t i = 0; k_shift[i].preset; i++) {
        if (strcmp(k_shift[i].preset, preset) || strcmp(k_shift[i].metric, metric)) continue;
        const double bound = is_count ? ceil(k_shift[i].bound * scale) : k_shift[i].bound * (nseeds > 5 ? 1.5 : 1.0);
        if (bound_out) *bound_out = bound;
        return value <= bound ? E3Q_J_SHIFT_OK : E3Q_J_SHIFT_BAD;
    }
    return E3Q_J_UNLISTED;
}
static void e3q_metric(const char *preset_in, const char *metric, double value, double limit, bool is_count)
{
    char m[300], tagbuf[80];
    const char *preset = e3q_tag(preset_in, tagbuf, sizeof tagbuf);
    if (s_gen) {
        if (value > limit) printf("GEN    {\"%s\", \"%s\", %.4f},\n", preset, metric, is_count ? value : ceil(value * 1.2 * 10000.0) / 10000.0);
        return;
    }
    if (s_stress) { /* report only: Accept never stores these results */
        if (value > limit || isnan(value)) printf("  E3Q STRESS REPORT %s %s: %.4f beyond %.4f (relay-off stress pass, not gated)\n", preset, metric, value, limit);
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
        printf("  E3Q SHIFT %s %s: %.4f beyond its limit %.4f (known shift, bound %.4f)\n", preset, metric, value, limit, bound);
        snprintf(m, sizeof(m), "known shift %s %s %.4f stays inside its bound %.4f", preset, metric, value, bound);
        TEST_CHECK(j == E3Q_J_SHIFT_OK, m);
        return;
    }
    snprintf(m, sizeof(m), "%s %s: %.4f within its gate %.4f (not a listed shift)", preset, metric, value, limit);
    TEST_CHECK(false, m);
}

/* The doctored-result self-check runs the LIVE path (e3q_bound for the limit, e3q_judge for the verdict, the same k_shift table the sweep reads). */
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
    TEST_CHECK(e3q_judge("big_dead_time_x2", "cap_runs", 1.0, 0.0, true, 5, &b) == E3Q_J_SHIFT_OK && e3q_judge("big_dead_time_x2", "cap_runs", 4.0, 0.0, true, 5, &b) == E3Q_J_SHIFT_BAD,
               "a count shift passes at its measured count and fails above it");
    TEST_CHECK(e3q_judge("big_uncoupled", "unsoaked_runs", 1.0, 0.0, true, 5, &b) == E3Q_J_UNLISTED, "one run regressing to NOT_SOAKED on an unlisted preset fails");
    TEST_CHECK(fabs(fisher_p(0, 5, 4, 5) - 0.0476) < 0.001 && fisher_p(2, 20, 2, 20) > 0.99 && fabs(fisher_p(0, 20, 5, 20) - 0.0471) < 0.002, "Fisher exact p-values match the S4 hand values");
}
static e3q_acc_t s_terr_acc, s_abs_acc;      /* pooled T_test error, detector gate */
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
    if (budget) { /* E3v: the climb was cut at cap - 2 h: a flagged dwell at the lagging zone's reading, never above the nominal T_test, relay skipped for time */
        P->n_budget++;
        snprintf(m, sizeof(m), "%s seed %u: a budget dwell is at or under the nominal T_test (T_test %.1f T* %.1f), ends before the cap with its relay skipped (ticks %d flags 0x%05X)", preset, seed, (double)o->t_test_c, o->t_star, o->ticks, (unsigned)o->flags);
        TEST_CHECK(o->t_test_c <= M1_T_TEST_C + 0.5f && (o->flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) == 0u, m);
    }
    if (o->flags & AUTOTUNE_AZ_FLAG_NOT_SOAKED) { P->n_unsoaked++; return; } /* flagged: the S2a gates count soaked dwells only */
    if (!isfinite(o->k_err) || !isfinite(o->w_err) || !(o->u_true_max > 0.0)) { P->n_notruth++; return; } /* the sim's own hold solver did not converge: no truth to gate against */
    if (o->k_err > P->k_worst) P->k_worst = o->k_err;
    if (o->w_err > P->w_worst) P->w_worst = o->w_err;
    snprintf(m, sizeof(m), "%s seed %u: the dwell lasted the 90 min minimum", preset, seed);
    TEST_CHECK(o->dwell_s >= 5400u, m);
    /* S2c detector bounds */
    const double terr = (double)o->t_test_c - o->t_star;
    if (!budget && (!isfinite(o->t_test_c) || terr < -60.0 || terr > 40.0)) P->n_det_out++; /* a budget T_test is the lagging zone's reading, not the detector's */
    if (o->u_true_max > 0.91) P->n_hold_hi++;
    if (!budget && fabs(o->t_star - (double)M1_T_TEST_C) < 0.5 && terr < -20.0) P->n_false_trig++;
    if (isfinite(terr) && !budget && !s_nr) { acc_add(&s_terr_acc, terr); acc_add(&s_abs_acc, fabs(terr)); }
    if (s_nz == 1 && (o->flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) && isfinite(o->ku_err)) {
        if (o->ku_err > P->ku_worst) P->ku_worst = o->ku_err;
        if (o->tu_err > P->tu_worst) P->tu_worst = o->tu_err;
        if (o->l_err > P->l_worst) P->l_worst = o->l_err;
    }
    for (int z = 0; z < s_nz; z++) {
        snprintf(m, sizeof(m), "%s seed %u zone %d: finite gains inside the over-fire bounds, never a refusal after a measured dwell (kind %u)", preset, seed, z, (unsigned)o->res[z].kind);
        const bool lw = s_nr && o->res[z].kind == AUTOTUNE_AZ_RES_REFUSED && (o->res[z].flags & AUTOTUNE_AZ_RF_REF_LOOP_WEAK) != 0u && !isfinite(o->res[z].kp) && !isfinite(o->res[z].ti_s);
        if (lw) P->n_loopweak++;
        TEST_CHECK(lw || (isfinite(o->res[z].kp) && o->res[z].kp > 0.0f && isfinite(o->res[z].ti_s) && (o->res[z].flags & AUTOTUNE_AZ_RF_BOUNDS) == 0u &&
                       o->res[z].kind != AUTOTUNE_AZ_RES_REFUSED), m);
        for (size_t pi = 0; s_stress && k_nr_pin[pi].preset; pi++) {
            if (strcmp(k_nr_pin[pi].preset, preset) || k_nr_pin[pi].seed != (int)seed) continue;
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
        /* bring-up guard trips (counted, not an abort: the fake executor does not run the guards) */
        const bool bud = (o.flags & AUTOTUNE_AZ_FLAG_T_TEST_BUDGET) != 0u;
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
        s_g1_tag = s_ff ? "@fitfail" : s_stress ? "@norelay" : "";
        s_g1_who = "M1 ";
        const bool okm = e3q_fire(&plant, zm, (double)o.t_test_c, (unsigned)sd, &fm);
        s_g1_who = "ORACLE ";
        const bool oko = e3q_fire(&plant, zo, (double)o.t_test_c, (unsigned)sd, &fo);
        s_g1_who = "";
        if (getenv("KILN_E3Q_G1LOG") != NULL) printf("  E3Q G1 seed line: %s%s seed %d done\n", ps->name, s_g1_tag, sd);
        if (!okm || !oko) continue;
        /* Gains that Accept can never store must not move the gates either way: a run the server would refuse (AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS) or whose result is not acceptable
         * (autotune_az_result_acceptable) goes to the report-only line with the E3v budget runs. */
        /* E3w MED-1: the sim carries exactly the run flags production would: with the relay off, az_relay_begin has set RELAY_SKIPPED before any skip return. */
        const uint32_t run_flags = o.flags | (s_stress ? AUTOTUNE_AZ_FLAG_RELAY_SKIPPED : 0u);
        bool acc_ok = (run_flags & AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS) == 0u;
        for (int z = 0; z < s_nz; z++) acc_ok = acc_ok && autotune_az_result_storable_inl(&o.res[z]);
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
            if (table) printf("  E3Q fire BUDGET %s seed %d T_test %.0f: M1 over %.2f under %.2f trips %d | ORACLE over %.2f under %.2f trips %d\n", ps->name, sd, (double)o.t_test_c, fm.over, fm.under, fm.trips, fo.over, fo.under, fo.trips);
            continue;
        }
        const int i = P->nf++;
        P->n_fire++;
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
        if (s_gen) printf("GEN_EXP_FF {\"%s\", %d, %d},\n", ps->name, P->nf, P->n_unacc_fired);
        else if (s_nseeds_run == 5 && s_fire_on) {
            const e3q_exp_ff_t *e = NULL;
            for (size_t i = 0; k_exp_ff[i].preset; i++) if (!strcmp(k_exp_ff[i].preset, ps->name)) e = &k_exp_ff[i];
            snprintf(m, sizeof(m), "%s@fitfail: an expected fired / unacceptable count is listed", ps->name);
            TEST_CHECK(e != NULL, m);
            if (e) {
                snprintf(m, sizeof(m), "%s@fitfail: at least %d gated closed-loop firings (got %d)", ps->name, e->fired, P->nf);
                TEST_CHECK(P->nf >= e->fired, m);
                snprintf(m, sizeof(m), "%s@fitfail: exactly %d fired runs Accept would refuse (got %d)", ps->name, e->unacc, P->n_unacc_fired);
                TEST_CHECK(P->n_unacc_fired == e->unacc, m);
            }
        }
    }
    if (!s_nr) {
    {
        const int gated = P->n_dwell - P->n_notruth - P->n_unsoaked;
        if (s_gen) printf("GEN_EXP    {\"%s\", %d, %d, %d, %d},\n", ps->name, P->n_dwell, gated, P->nf, P->n_unacc_fired);
        else if (s_nseeds_run == 5) {
            const e3q_exp_t *e = NULL;
            for (size_t i = 0; k_exp[i].preset; i++) if (!strcmp(k_exp[i].preset, ps->name)) e = &k_exp[i];
            snprintf(m, sizeof(m), "%s: an expected dwell / gated count is listed", ps->name);
            TEST_CHECK(e != NULL, m);
            if (e) {
                e3q_metric(ps->name, "dwell_short", (double)(e->dwell > P->n_dwell ? e->dwell - P->n_dwell : 0), 0.0, true);
                e3q_metric(ps->name, "gated_short", (double)(e->gated > gated ? e->gated - gated : 0), 0.0, true);
                /* E3w LOW-4: a regression that flags every run (nf == 0 returns below) must fail, not empty the gates silently: a floor on the gated firings and an exact pin of the unacceptable count */
                if (s_fire_on) {
                    snprintf(m, sizeof(m), "%s: at least %d gated closed-loop firings (got %d)", ps->name, e->fired, P->nf);
                    TEST_CHECK(P->nf >= e->fired, m);
                    snprintf(m, sizeof(m), "%s: exactly %d fired runs Accept would refuse (got %d)", ps->name, e->unacc, P->n_unacc_fired);
                    TEST_CHECK(P->n_unacc_fired == e->unacc, m);
                }
            }
        }
    }
    e3q_metric(ps->name, "unsoaked_runs", (double)P->n_unsoaked, 0.0, true);
    e3q_metric(ps->name, "notruth_runs", (double)P->n_notruth, 0.0, true);
    e3q_metric(ps->name, "aborted_runs", (double)P->n_abort, 0.0, true);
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
    if (!s_nr) s_pool_bu_runs += P->bu_runs;
    if (!s_nr) for (int r = 1; r < E3Q_REASONS; r++) s_pool_bu[r] += P->bu_trip[r];
    if (P->nf == 0) return;
    s_pool_n_fire += P->nf;
    for (int r = 1; r < E3Q_REASONS; r++) {
        s_pool_trip_m[r] += P->trip_m[r], s_pool_trip_o[r] += P->trip_o[r];
        if (P->trip_m[r] || P->trip_o[r] || P->bu_trip[r])
            printf("  E3Q guards %-22s%s %s: closed loop M1 %d / ORACLE %d of %d seeds, bring-up %d of %d\n", ps->name, s_ff ? "@fitfail" : s_stress ? "@norelay" : "", guard_name(r), P->trip_m[r], P->trip_o[r], P->nf, P->bu_trip[r], P->bu_runs);
        if (P->trip_m[r] > 0 || P->trip_o[r] > 0) {
            const double p = fisher_p(P->trip_o[r], P->nf, P->trip_m[r], P->nf);
            const bool sat = P->trip_o[r] * 2 > P->nf;
            char met[24];
            snprintf(met, sizeof(met), "guard_%s", guard_name(r));
            e3q_metric(ps->name, met, (!sat && P->trip_m[r] > P->trip_o[r] && p < 0.05) ? (double)(P->trip_m[r] - P->trip_o[r]) : 0.0, 0.0, true);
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
    const double pr = fisher_p(reach_o, P->nf, reach_m, P->nf);
    e3q_metric(ps->name, "reach_misses", (reach_m > reach_o && pr < 0.05) ? (double)(reach_m - reach_o) : 0.0, 0.0, true);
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
    TEST_SECTION("E3q sweep: M1 through the real engine and the executor fake on the S4 presets, gates, detector, guards, closed loop");
    printf("  E3Q set %s, %d seeds, supply walk %.2f, sensor noise %.1f C, closed-loop firings %s\n", full ? "S4 presets (25)" : "quick subset (6)", nseeds, (double)s_e3q_walk, (double)s_e3q_noise, fire ? "on" : "off");
    int onezone_runs = 0, runs = 0;
    for (size_t i = 0; list[i].name; i++) {
        if (only && !strstr(list[i].name, only)) continue;
        e3q_pre_t P;
        e3q_run_preset(&list[i], nseeds, fire, table, &P);
        e3q_preset_gates(&list[i], &P);
        onezone_runs += P.n_onezone;
        runs += P.n_run;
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
        char met[24];
        snprintf(met, sizeof(met), "pooled_guard_%s", guard_name(r));
        e3q_metric("ALL", met, (s_pool_trip_m[r] > s_pool_trip_o[r] && p < 0.05) ? (double)(s_pool_trip_m[r] - s_pool_trip_o[r]) : 0.0, 0.0, true);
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
        int pass_unacc = 0;
        for (size_t i = 0; list[i].name; i++) {
            if (only && !strstr(list[i].name, only)) continue;
            e3q_pre_t P;
            e3q_run_preset(&list[i], nseeds, fire, table, &P);
            e3q_preset_gates(&list[i], &P);
            pass_unacc += P.n_unacc_fired;
        }
        s_m1_relay = true;
        s_m1_fit_fail = false;
        for (int r = 1; r < E3Q_REASONS; r++) {
            if (!s_pool_trip_m[r] && !s_pool_trip_o[r]) continue;
            const double p = fisher_p(s_pool_trip_o[r], s_pool_n_fire, s_pool_trip_m[r], s_pool_n_fire);
            printf("  E3Q %s pooled guard %s: closed loop M1 %d / ORACLE %d of %d firings (Fisher p %.3g)\n", s_ff ? "fit-failed" : "relay-off STRESS (report only)", guard_name(r), s_pool_trip_m[r], s_pool_trip_o[r], s_pool_n_fire, p);
            char met[24];
            snprintf(met, sizeof(met), "pooled_guard_%s", guard_name(r));
            e3q_metric("ALL", met, (s_pool_trip_m[r] > s_pool_trip_o[r] && p < 0.05) ? (double)(s_pool_trip_m[r] - s_pool_trip_o[r]) : 0.0, 0.0, true);
        }
        if (s_stress) {
            printf("  E3Q relay-off STRESS pass: %d firings, %d of them Accept would refuse (RELAY_SKIPPED), report only\n", s_pool_n_fire, pass_unacc);
            /* the sim must carry production's flags: every relay-off result is refused by Accept (az_relay_begin sets RELAY_SKIPPED before any skip return) */
            if (!only && fire) TEST_CHECK(s_pool_n_fire > 0 && pass_unacc == s_pool_n_fire, "relay-off stress pass: every fired run is refused by the block-flag membership of RELAY_SKIPPED (pins AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS; the flag is set on every skip return by az_relay_begin, pinned in the prestart test)");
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
        char met[24];
        snprintf(met, sizeof(met), "bringup_%s", guard_name(r));
        e3q_metric("ALL", met, (double)s_pool_bu[r], lim, true);
    }
    if (s_abs_acc.n) {
        printf("  E3Q detector: %d runs with truth, mean T_test error %+.1f C (min %+.1f, max %+.1f), mean absolute %.1f C\n", s_abs_acc.n, acc_mean(&s_terr_acc), s_terr_acc.min, s_terr_acc.max, acc_mean(&s_abs_acc));
        e3q_metric("ALL", "pooled_mae", acc_mean(&s_abs_acc), 15.6, false);
        e3q_metric("ALL", "pooled_mean_hi", acc_mean(&s_terr_acc), 5.4, false);
        e3q_metric("ALL", "pooled_mean_lo", -acc_mean(&s_terr_acc), 6.9, false);
    }
    printf("  E3Q known shifts hit: %d\n", s_shift_hits);
}

/* ---- closed-loop gate on big_uneven_power70 (LOW_CONFIDENCE), coordinator ruling item 1 ---------------------------------- */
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
                const bool ab = o.ended && o.state == AUTOTUNE_ENGINE_ABORTED && strstr(o.reason, "zone 1") != NULL && strstr(o.reason, "element weak or dead") != NULL;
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
    for (size_t si = 0; si < 2; si++) {
        int n_ok = 0, n_quick = 0, n_win = 0;
        float wmin = 1.0e9f;
        double worst_rise = 0.0, worst_min = 0.0;
        for (int sd = 1; sd <= nseeds; sd++) {
            m1_out_t o;
            s_m1_weld_relay = 2;
            s_m1_weld_scale = k_scale[si];
            s_e3q_seed = (unsigned)sd;
            az_rl_vf_last_slope_c_min = -1000.0f;
            m1_run("big_uncoupled", NULL, 16 * 3600 + 600, &o);
            s_e3q_seed = 0;
            s_m1_weld_relay = 0;
            s_m1_weld_scale = 1.0f;
            const bool latched = s_at.global_fault_source == SAFETY_FAULT_SRC_THERMAL_SANITY;
            const bool named = strstr(o.reason, "zone 1") != NULL && strstr(o.reason, "Quick result") == NULL;
            const bool guard_stop = strstr(o.reason, "zone 1: relay guard tripped") != NULL; /* another zone guard got there first: also an ABORTED, zone-blocked stop */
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
        printf("  E3R weld relay power x%.2f: %d of %d ended ABORTED + latched naming zone 1 (%d more ended unlatched at the kiln limit with K4 and the relays released); worst extra true element rise %.1f C in %.1f min (%.2f C/min)\n", (double)k_scale[si], n_ok, nseeds, n_quick, worst_rise,
               worst_min, worst_min > 0.0 ? worst_rise / worst_min : 0.0);
        {
            char m[220];
            snprintf(m, sizeof(m), "welded relay (power x%.2f): every seed latched (%d of %d)", (double)k_scale[si], n_ok, nseeds);
            TEST_CHECK(n_ok == nseeds, m);
            snprintf(m, sizeof(m), "welded relay (power x%.2f): the smallest in-window slope %.2f C/min over %d windows is at least 1.5 x the threshold (%.2f)", (double)k_scale[si], (double)wmin, n_win, (double)(1.5f * AZ_RL_WELD_SLOPE_C_MIN));
            TEST_CHECK(n_win == 0 || wmin >= 1.5f * AZ_RL_WELD_SLOPE_C_MIN, m);
            printf("  E3R weld relay power x%.2f: %d windows, smallest in-window slope %.2f C/min (threshold %.2f)\n", (double)k_scale[si], n_win, (double)wmin, (double)AZ_RL_WELD_SLOPE_C_MIN);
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

#ifndef E3T_STUDY
int main(void)
{
    {
        const char *ne = getenv("KILN_E3Q_NOISE");
        if (ne) s_e3q_noise = (float)atof(ne); /* the fault, weld and forced-window cases honour it too */
    }
    case_doctored_gate();
    case_unit_text_check();
    case_guard_canary();
    case_faults_noisy();
    case_weld_relay();
    case_forced_window();
    case_sweep();
    case_uneven_closed_loop();
    case_no_relay_hold();
    case_unit_f_aborts();
    case_aux();
    printf("\nE3Q verdict: %s (%d/%d checks passed)\n", g_test_failures == 0 ? "PASS" : "FAIL", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
#endif
