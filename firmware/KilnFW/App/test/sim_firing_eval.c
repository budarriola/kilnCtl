// sim_firing_eval.c -- see sim_firing_eval.h (S3, docs/AUTOTUNE_ALL_ZONES_PLAN.md sec 7.3).
//
// Links the production pid.c, heater_output.c, zone_coupling_solve.c, firing_score.c and
// profile_executor_feedforward.c. The zone_runtime_t / s_exec the FF code reads are the REAL ones
// (profile_executor_internal.h), so a layout change in the firmware cannot silently desync this harness the
// way a hand-copied stand-in struct can. This file defines s_exec and the few symbols profile_executor.c
// would supply (zones_config_* accessors, zone_model_at, coupling_at, PE_TAG, zone_commanded_setpoint_c).
//
// Control order per tick mirrors the firmware: readings for every zone are published into s_exec.zones[]
// first (plus the neighbour low-pass), then each zone runs taper -> zone_feedforward -> (bumpless re-seed on a
// neighbour-set change) -> pid_update_terms -> heater_output_duty, then relay lag, plant step, quantised read.

#include "sim_firing_eval.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "profile_executor_internal.h"

// ---- symbols profile_executor*.c / zones_config*.c normally provide ----------------------------------------
s_exec_state_t s_exec;
const char *PE_TAG = "sim_firing_eval";

static const sfe_cfg_t *g_cur = NULL; // run in progress (the fakes below read it)

// ---- symbols profile_executor_ramp_assist.c needs (linked for real: the ramp_assist model) ---------------------
bool ramp_assist_cfg_enabled(void) { return g_cur != NULL && g_cur->ramp_assist; }
uint16_t ramp_assist_cfg_stretch_max_pct(void)
{
    return (g_cur != NULL && g_cur->stretch_max_pct > 0) ? g_cur->stretch_max_pct : 100u; // RAMP_ASSIST_STRETCH_MAX_PCT_DEFAULT
}
bool profile_executor_zone_drives_run(uint8_t zi) { (void)zi; return true; } // every zone is a plain driving zone here
float exec_threshold(uint8_t zone_index, int which)
{
    (void)zone_index; // zones_config_get_executor_thresholds() unset -> the firmware defaults; only the ramp lock band is configurable here
    if (which == 3) return (g_cur != NULL && g_cur->ramp_lock_band_c > 0.0f) ? g_cur->ramp_lock_band_c : PROFILE_EXECUTOR_RAMP_LOCK_BAND_C;
    return 0.0f;
}
static sfe_tick_info_t g_tick_info;
const sfe_tick_info_t *sfe_tick_info(void) { return &g_tick_info; }

bool zones_config_get_coupling(uint8_t zone_index, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (g_cur == NULL || zone_index >= SFE_MAX_ZONES) return false;
    memset(out_row, 0, sizeof(float) * MAX31856_CHANNEL_COUNT);
    for (int j = 0; j < g_cur->plant.zone_count && j < SFE_MAX_ZONES; j++) out_row[j] = g_cur->zone[zone_index].coupling_row[j];
    return true;
}

bool zones_config_get_coupling_diag_k_dc(uint8_t zone_index, float *out_k_dc)
{
    if (g_cur == NULL || zone_index >= SFE_MAX_ZONES) return false;
    // Same shape as sim_wide_temp_sweep.c: getter true, 0 == the field's own "never measured" value.
    *out_k_dc = g_cur->zone[zone_index].diag_measured ? g_cur->zone[zone_index].diag_k_dc : 0.0f;
    return true;
}

// C3: a fake zone record per zone, served through the REAL zone_cfg_model_at() (the firmware's zone_model_at body)
// and the loss-model getter, so the production zone_refresh_ff_model_at() runs unchanged. Default: no model
// (zone_load_model() is never called here: ff fields are set directly from sfe_zone_t).
static zone_cfg_t g_fake_cfg[SFE_MAX_ZONES];

void sfe_fake_zone_cfg_set(int zone_index, const zone_cfg_t *cfg)
{
    if (zone_index >= 0 && zone_index < SFE_MAX_ZONES) g_fake_cfg[zone_index] = *cfg;
}

void sfe_fake_zone_cfg_clear(void)
{
    memset(g_fake_cfg, 0, sizeof(g_fake_cfg));
}

bool zone_model_at(uint8_t zone_index, float T_c, float *out_k_dc, float *out_tau_s, float *out_dead_time_s)
{
    if (zone_index >= SFE_MAX_ZONES || g_fake_cfg[zone_index].model_k_dc <= 0.0f) return false;
    zone_cfg_model_at(&g_fake_cfg[zone_index], T_c, out_k_dc, out_tau_s, out_dead_time_s);
    return true;
}

bool zones_config_get_loss_model(uint8_t zone_index, uint8_t *out_source, float *out_alpha, float *out_beta,
                                 float *out_t_amb_c, float *out_t_lo_c, float *out_t_hi_c)
{
    if (zone_index >= SFE_MAX_ZONES) return false;
    const zone_cfg_t *z = &g_fake_cfg[zone_index];
    *out_source = z->loss_source; *out_alpha = z->loss_alpha; *out_beta = z->loss_beta;
    *out_t_amb_c = z->loss_t_amb_c; *out_t_lo_c = z->loss_t_lo_c; *out_t_hi_c = z->loss_t_hi_c;
    return true;
}

bool coupling_at(uint8_t zone_index, float T_c, float out_row[MAX31856_CHANNEL_COUNT])
{
    (void)T_c;
    // This is the row only the Phase-3b correction reads (the solve reads zones_config_get_coupling()).
    if (g_cur != NULL && !g_cur->use_phase3b) {
        memset(out_row, 0, sizeof(float) * MAX31856_CHANNEL_COUNT);
        return true;
    }
    return zones_config_get_coupling(zone_index, out_row);
}

bool zones_config_get_ease_off_window_mult(uint8_t zone_index, float *out_mult)
{
    (void)zone_index;
    *out_mult = ZONE_EASE_OFF_WINDOW_MULT_DEFAULT; // the firmware's sentinel default
    return false;
}

float zone_commanded_setpoint_c(const zone_runtime_t *z, uint8_t zi)
{
    (void)z; (void)zi;
    return s_exec.target_c; // no per-zone approach-rate cap in these runs
}

// ---- config helpers ----------------------------------------------------------------------------------------
void sfe_cfg_default(sfe_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->heater = (heater_output_cfg_t){ .window_ms = 60000, .min_on_ms = 10000, .min_off_ms = 2000 };
    cfg->relay_lag_s = 0.5f;
    cfg->dt_s = 1.0f;
    cfg->use_taper = true;
    cfg->use_phase3b = true;
    cfg->seed_on_membership = true;
    cfg->ramp_lock_band_c = PROFILE_EXECUTOR_RAMP_LOCK_BAND_C; // firmware default; cfg->ramp_assist (stretch, arrival gate) is opt-in, see the header
    cfg->score_dead_time_s = 120.0f;
    cfg->score_tau_s = 600.0f;
    for (int i = 0; i < SFE_MAX_ZONES; i++) {
        cfg->zone[i].pid = (pid_cfg_t){ .kp = 0.0f, .ki = 0.0f, .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f,
                                        .pid_range_c = PID_FUNCTIONAL_RANGE_C };
    }
}

void sfe_cfg_sweep_compat(sfe_cfg_t *cfg)
{
    cfg->use_taper = false;
    cfg->use_phase3b = false;
    cfg->seed_on_membership = false;
    cfg->ramp_lock_band_c = 0.0f; // the sweep has no ramp lock
}

void sfe_profile_standard(sfe_cfg_t *cfg, float peak_c)
{
    cfg->n_seg = 2;
    cfg->seg[0] = (sfe_seg_t){ .rate_c_per_hr = 150.0f, .target_c = 600.0f, .hold_s = 1800.0f };
    cfg->seg[1] = (sfe_seg_t){ .rate_c_per_hr = 300.0f, .target_c = peak_c, .hold_s = 900.0f };
}

void sfe_bootstrap_zone_ex(float max_temp_c, sfe_boot_variant_t v, sfe_zone_t *out)
{
    memset(out, 0, sizeof(*out));
    float span = max_temp_c - 20.0f;
    if (!(span > 1.0f)) span = 1.0f; // no divide by zero on a degenerate max temperature
    float kp = 1.0f / (0.1f * span);
    float range = PID_FUNCTIONAL_RANGE_C;
    if (v == SFE_BOOT_HIGH_KP) kp = 1.0f / PID_FUNCTIONAL_RANGE_C; // full duty at the range edge
    if (v == SFE_BOOT_WIDE_KP50 || v == SFE_BOOT_RESEED_KP50 || v == SFE_BOOT_ADAPT || v == SFE_BOOT_ADAPT_REC || v == SFE_BOOT_ADAPT_DEC || v == SFE_BOOT_ADAPT_DEC_FF) kp = 1.0f / (0.04f * span);  // 0.0195 per C on 1300 C: full duty at a 51 C error
    if (v == SFE_BOOT_WIDE_KP25) kp = 1.0f / 25.0f;
    if (v == SFE_BOOT_WIDE_RANGE || v == SFE_BOOT_WIDE_KP50 || v == SFE_BOOT_WIDE_KP25 || v == SFE_BOOT_ADAPT || v == SFE_BOOT_ADAPT_REC || v == SFE_BOOT_ADAPT_DEC || v == SFE_BOOT_ADAPT_DEC_FF) range = 10.0f * span;          // integral never cleared by the range gate
    out->pid = (pid_cfg_t){ .kp = kp, .ki = kp / 3600.0f, .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f,
                            .pid_range_c = range };
}

void sfe_bootstrap_apply(sfe_cfg_t *cfg, float max_temp_c, sfe_boot_variant_t v)
{
    for (int i = 0; i < cfg->plant.zone_count && i < SFE_MAX_ZONES; i++) sfe_bootstrap_zone_ex(max_temp_c, v, &cfg->zone[i]);
    cfg->reseed_on_range_reentry = (v == SFE_BOOT_RESEED || v == SFE_BOOT_RESEED_KP50);
    memset(&cfg->adapt, 0, sizeof(cfg->adapt));
    if (v == SFE_BOOT_ADAPT || v == SFE_BOOT_ADAPT_REC || v == SFE_BOOT_ADAPT_DEC || v == SFE_BOOT_ADAPT_DEC_FF) {
        sfe_adapt_defaults(&cfg->adapt);
        cfg->adapt.flags = SFE_AD_TANGENT | SFE_AD_UNWIND;
        cfg->adapt.horizon_s = (v == SFE_BOOT_ADAPT) ? 300.0f : 450.0f;
        cfg->adapt.unwind_frac = (v == SFE_BOOT_ADAPT) ? 1.0f : 0.3f;
        if (v == SFE_BOOT_ADAPT_DEC || v == SFE_BOOT_ADAPT_DEC_FF) cfg->adapt.flags |= SFE_AD_TI_SCALE | SFE_AD_COLD_CAP;
        if (v == SFE_BOOT_ADAPT_DEC_FF) cfg->adapt.flags |= SFE_AD_RAMP_FF;
    }
}

void sfe_bootstrap_zone(float max_temp_c, sfe_zone_t *out)
{
    sfe_bootstrap_zone_ex(max_temp_c, SFE_BOOT_DEFAULT, out);
}

// ---- online gain adaptation (sfe_adapt_t) --------------------------------------------------------------------
void sfe_adapt_defaults(sfe_adapt_t *a)
{
    memset(a, 0, sizeof(*a));
    a->horizon_s = 300.0f;
    a->ti_s = 3600.0f;
    a->up_step_max = 1.5f;
    a->lag_c = 10.0f; a->lag_min_s = 1200.0f; a->lag_step = 1.25f;
    a->osc_pp_c = 6.0f; a->osc_kp_cut = 0.6f; a->osc_ti_grow = 1.3f;
    a->rate_limit_c_per_min = 33.3f; a->rate_margin = 0.8f;
    a->kick_duty = 0.2f; a->kick_rise_c = 6.0f; a->unwind_frac = 1.0f;
    a->ti_ref_k = 0.15f; a->ti_floor_s = 600.0f; a->cold_cap = 0.17f; a->ff_frac = 0.5f;
}

#define AD_BLK_S 60.0f
#define AD_NB 64
#define AD_L 5
#define AD_NS 40
typedef struct {
    double acc_q, acc_u, acc_e, acc_du;
    int    acc_n;
    bool   acc_bad;
    float  m[AD_NB], u[AD_NB], e[AD_NB];
    bool   bad[AD_NB];
    long   nb;
    float  su[AD_NS], sr[AD_NS];
    int    ns, ns_head;
    double o_ruu, o_ru;
    long   o_n;
    float  k_est, k_tan;
    bool   tan_done, first_up_set;
    bool   kick_on, kick_seen_lo, first_assign;
    float  kick_q0, kick_on_s, kick_on_s_lo, kick_t_s, kick_lo_rise;
    float  kp_start, kp_min, kp_max, kp, ti;
    float  osc_scale, ti_scale, boost_scale;
    long   last_cut_nb, lag_blocks;
    float  clamp, clamp_cooldown_s;
    bool   reseeded, jump_pending;
    float  jump_prev_duty;
    float  qh[8];
    int    qn;
} adapt_t;

static void adapt_init(adapt_t *a, const sfe_adapt_t *c, zone_runtime_t *z)
{
    memset(a, 0, sizeof(*a));
    a->kp_start = (c->kp_start > 0.0f) ? c->kp_start : z->pid_cfg.kp;
    a->kp_min = (c->kp_min > 0.0f) ? c->kp_min : a->kp_start / 30.0f;
    a->kp_max = (c->kp_max > 0.0f) ? c->kp_max : a->kp_start;
    a->ti = c->ti_s;
    a->kp = a->kp_start;
    a->osc_scale = a->ti_scale = a->boost_scale = 1.0f;
    a->clamp = 1.0f;
    a->last_cut_nb = -1000;
    a->kick_on = (c->flags & SFE_AD_KICK) != 0;
    a->first_assign = a->kick_on;
    z->pid_cfg.kp = a->kp;
    z->pid_cfg.ki = a->kp / a->ti;
}

static void adapt_gains_apply(adapt_t *a, const sfe_adapt_t *c, zone_runtime_t *z, uint8_t i, float wall_s, sfe_result_t *out)
{
    float target = a->kp_start;
    if (a->k_est > 0.0f && (c->flags & (SFE_AD_TANGENT | SFE_AD_RUNNING))) target = 1.0f / (a->k_est * c->horizon_s);
    {
        // The lag boost is a restoring term only: it can bring Kp back up to what the k' estimate says is safe
        // (never above it, and not at all before k' is known: the fixed start gain is the only value known safe).
        float boost = (a->k_est > 0.0f) ? a->boost_scale : 1.0f;
        float base = target;
        target *= boost * a->osc_scale;
        if (a->k_est > 0.0f && target > 1.5f * base) target = 1.5f * base;   // measured bound, see plan sec 11
    }
    if (target > a->kp_max) target = a->kp_max;
    if (target < a->kp_min) target = a->kp_min;
    if (!a->first_assign && target > a->kp * c->up_step_max) target = a->kp * c->up_step_max;  /* sfe_run rejects up_step_max < 1 */
    a->first_assign = false;
    float ti = c->ti_s * a->ti_scale;
    if ((c->flags & SFE_AD_TI_SCALE) && a->k_est > 0.0f) {
        float s = c->ti_ref_k / a->k_est; if (s > 1.0f) s = 1.0f;
        ti = c->ti_s * s * a->ti_scale; if (ti < c->ti_floor_s) ti = c->ti_floor_s;
    }
    if (fabsf(target / a->kp - 1.0f) < 0.05f && fabsf(ti / a->ti - 1.0f) < 0.05f) return;
    if (target > a->kp && !a->first_up_set) { a->first_up_set = true; out->adapt_kp_first_up_s[i] = wall_s; }
    a->kp = target;
    a->ti = ti;
    z->pid_cfg.kp = a->kp;
    z->pid_cfg.ki = a->kp / a->ti;
    out->adapt_kp_changes++;
    a->jump_prev_duty = z->duty;   // the first tick after the re-seed is compared against this
    a->jump_pending = true;
    a->reseeded = true;
    seed_bumpless_with_ff(z, i, z->duty);
}

static void adapt_block_close(adapt_t *a, const sfe_adapt_t *c, zone_runtime_t *z, uint8_t i, float ambient_c, float wall_s, sfe_result_t *out)
{
    const long j = a->nb % AD_NB;
    const bool sat = (a->acc_du / a->acc_n) >= 0.98;
    a->m[j] = (float)(a->acc_q / a->acc_n);
    a->u[j] = (float)(a->acc_u / a->acc_n);
    a->e[j] = (float)(a->acc_e / a->acc_n);
    a->bad[j] = a->acc_bad || sat;
    if (sat && a->e[j] < -10.0f) out->adapt_power_limited_ticks += (long)(AD_BLK_S);
    a->acc_q = a->acc_u = a->acc_e = a->acc_du = 0.0; a->acc_n = 0; a->acc_bad = false;
    a->nb++;

    if (a->nb > AD_L) {
        const long jo = (a->nb - 1 - AD_L) % AD_NB;
        const float r = (a->m[j] - a->m[jo]) / (AD_L * AD_BLK_S);
        float ubar = 0.0f;
        bool any_bad = false;
        for (int k = 0; k <= AD_L; k++) {
            long jk = (a->nb - 1 - k) % AD_NB;
            if (a->bad[jk]) any_bad = true;
            if (k < AD_L) ubar += a->u[jk];
        }
        ubar /= (float)AD_L;
        if (!any_bad && ubar > 0.004f) {
            if (a->m[j] - ambient_c < 100.0f) { a->o_ruu += (double)ubar * ubar; a->o_ru += (double)ubar * r; a->o_n++; }
            a->su[a->ns_head] = ubar; a->sr[a->ns_head] = r;
            a->ns_head = (a->ns_head + 1) % AD_NS;
            if (a->ns < AD_NS) a->ns++;
        }
    }

    bool changed = false;
    if ((c->flags & (SFE_AD_TANGENT | SFE_AD_RUNNING)) && (a->nb % 5) == 0) {
        float k_before = a->k_est;
        if (a->kick_on) {
            /* the kick owns the first estimate */
        } else if (!a->tan_done) {
            if (a->o_n >= 4 && a->o_ruu > 0.0) { float k = (float)(a->o_ru / a->o_ruu); if (k > 1.0e-4f) a->k_est = k; }
            if (a->m[j] - ambient_c >= 100.0f && a->k_est > 0.0f) a->tan_done = true;
        } else if ((c->flags & SFE_AD_RUNNING) && a->ns >= 20) {
            double mu = 0, mr = 0;
            for (int k = 0; k < a->ns; k++) { mu += a->su[k]; mr += a->sr[k]; }
            mu /= a->ns; mr /= a->ns;
            double cov = 0, var = 0;
            for (int k = 0; k < a->ns; k++) { cov += (a->su[k] - mu) * (a->sr[k] - mr); var += (a->su[k] - mu) * (a->su[k] - mu); }
            if (var / a->ns >= 0.04 * 0.04) {
                float k = (float)(cov / var);
                if (a->k_tan <= 0.0f) a->k_tan = a->k_est;   /* the cold-start tangent anchors the running estimate */
                if (k < 0.6f * a->k_tan) k = 0.6f * a->k_tan;
                if (k > 1.6f * a->k_tan) k = 1.6f * a->k_tan;
                a->k_est += 0.3f * (k - a->k_est);
            }
        }
        if (a->k_est != k_before) changed = true;
    }
    if (c->flags & SFE_AD_LAGBOOST) {
        if (a->e[j] < -c->lag_c && !a->bad[j]) a->lag_blocks++;
        else if (a->e[j] >= -0.5f * c->lag_c) a->lag_blocks = 0;
        if ((float)a->lag_blocks * AD_BLK_S >= c->lag_min_s && a->boost_scale < 8.0f && a->kp < a->kp_max) {
            a->boost_scale *= c->lag_step;
            a->lag_blocks = 0;
            out->adapt_lag_boosts++;
            changed = true;
        }
    }
    if ((c->flags & SFE_AD_OSC) && a->nb >= 30 && (a->nb % 10) == 0 && a->nb - a->last_cut_nb >= 30) {
        bool ok = true;
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (int k = 0; k < 30; k++) {
            long jk = (a->nb - 30 + k) % AD_NB;
            if (a->bad[jk]) ok = false;
            sx += k; sy += a->e[jk]; sxx += (double)k * k; sxy += (double)k * a->e[jk];
        }
        if (ok) {
            double den = 30 * sxx - sx * sx, sl = (30 * sxy - sx * sy) / den, ic = (sy - sl * sx) / 30;
            float mn = 1e9f, mx = -1e9f; int cross = 0, prev = 0;
            for (int k = 0; k < 30; k++) {
                long jk = (a->nb - 30 + k) % AD_NB;
                float res = (float)(a->e[jk] - (ic + sl * k));
                if (res < mn) mn = res;
                if (res > mx) mx = res;
                int sg = (res > 1.0f) ? 1 : ((res < -1.0f) ? -1 : 0);
                if (sg != 0) { if (prev != 0 && sg != prev) cross++; prev = sg; }
            }
            if (mx - mn > c->osc_pp_c && cross >= 3) {
                a->osc_scale *= c->osc_kp_cut;
                a->ti_scale *= c->osc_ti_grow;
                a->last_cut_nb = a->nb;
                out->adapt_osc_cuts++;
                changed = true;
            }
        }
    }
    if (changed) adapt_gains_apply(a, c, z, i, wall_s, out);
}

// Cold-start kick (SFE_AD_KICK): the controller output is forced to kick_duty until the reading has risen kick_rise_c; k' is
// the rise per relay-on second between the first quarter of that rise and the full rise (so a sensor delay cancels).
static void adapt_kick_tick(adapt_t *a, const sfe_adapt_t *c, zone_runtime_t *z, uint8_t i, float q, bool relay_on, float dt_s,
                            float wall_s, float ramp_rate_c_per_s, sfe_result_t *out)
{
    if (!a->kick_on) return;
    if (a->kick_t_s == 0.0f) a->kick_q0 = z->actual_c;
    a->kick_t_s += dt_s;
    if (relay_on) a->kick_on_s += dt_s;
    const float rise = q - a->kick_q0;
    if (!a->kick_seen_lo && rise >= 0.25f * c->kick_rise_c) {
        a->kick_seen_lo = true;
        a->kick_on_s_lo = a->kick_on_s;
        a->kick_lo_rise = rise;
    }
    const bool done = a->kick_seen_lo && rise >= c->kick_rise_c;
    if (!done && a->kick_t_s < 1800.0f) return;
    a->kick_on = false;
    float k = 0.0f;
    if (done) {
        float span = a->kick_on_s - a->kick_on_s_lo;
        k = (span > 1.0f) ? (rise - a->kick_lo_rise) / span : rise / fmaxf(a->kick_on_s, 1.0f);
    }
    if (k > 1.0e-4f) {
        a->k_est = k;
        a->tan_done = true;
        z->duty = fminf(fmaxf(ramp_rate_c_per_s / k, 0.0f), 1.0f);   // the duty the ramp needs: the PI takes over from here
    }
    adapt_gains_apply(a, c, z, i, wall_s, out);
    seed_bumpless_with_ff(z, i, z->duty);
}

// rate limiter bookkeeping, every tick
static void adapt_rate_tick(adapt_t *a, const sfe_adapt_t *c, float q, float dt_s, sfe_result_t *out)
{
    for (int k = 7; k > 0; k--) a->qh[k] = a->qh[k - 1];
    a->qh[0] = q;
    if (a->qn < 8) a->qn++;
    if (a->clamp_cooldown_s > 0.0f) a->clamp_cooldown_s -= dt_s;
    if (a->qn > 5) {
        float rate = fabsf(a->qh[0] - a->qh[5]) / (5.0f * dt_s) * 60.0f;
        if (rate > c->rate_margin * c->rate_limit_c_per_min && a->clamp_cooldown_s <= 0.0f) {
            a->clamp = fmaxf(0.02f, a->clamp * 0.8f);
            a->clamp_cooldown_s = 30.0f;
        } else if (a->clamp < 1.0f) {
            a->clamp = fminf(1.0f, a->clamp + 0.0003f * dt_s);
        }
    }
    if (a->clamp < 1.0f) out->adapt_rate_clamp_ticks++;
}

// ---- the run -----------------------------------------------------------------------------------------------
typedef struct {
    float t_start, t_end;   // seconds
    bool  ramp;
    float rate_c_per_s;     // signed; 0 on a hold
    float sp0, target;
    int   seg;
} phase_t;

#define SFE_MAX_PHASES (2 * SFE_MAX_SEGS)

static void apply_zone_to_runtime(zone_runtime_t *z, const sfe_zone_t *cz)
{
    z->pid_cfg = cz->pid;
    z->ff_enabled = cz->ff_enabled;
    z->ff_k_dc = cz->ff_enabled ? cz->ff_k_dc : 0.0f;
    z->ff_tau_s = cz->ff_enabled ? cz->ff_tau_s : 0.0f;
    z->ff_dead_time_s = cz->ff_enabled ? cz->ff_dead_time_s : 0.0f;
}

// Applies the checkpoint switch: second gain set, then the callback, then every zone's runtime state and a
// bumpless re-seed through the firmware's own seed_bumpless_with_ff() at the zone's last duty.
static void cp_apply(sfe_cfg_t *cfg, sfe_result_t *out, int nz, float wall_s, float sp, const float *reading,
                     const sfe_trace_view_t *view)
{
    out->cp_triggered = true;
    out->cp_time_s = wall_s;
    sfe_cp_info_t info = { .t_s = wall_s, .setpoint_c = sp, .zone_count = nz, .trace = *view };
    for (int i = 0; i < nz; i++) { info.reading_c[i] = reading[i]; out->cp_reading_c[i] = reading[i]; }
    if (cfg->cp.have_after) memcpy(cfg->zone, cfg->cp.after, sizeof(cfg->zone));
    if (cfg->cp.cb) cfg->cp.cb(cfg->cp.ctx, &info, cfg->zone);
    for (int i = 0; i < nz; i++) {
        zone_runtime_t *z = &s_exec.zones[i];
        apply_zone_to_runtime(z, &cfg->zone[i]);
        seed_bumpless_with_ff(z, (uint8_t)i, z->duty);
    }
}

bool sfe_run(const sfe_cfg_t *cfg_in, sfe_result_t *out)
{
    if (g_cur != NULL) return false; // not re-entrant
    memset(out, 0, sizeof(*out));
    out->first_infeasible_tick = -1;
    out->time_to_peak_s = -1.0f;
    out->settle_s = -1.0f;
    if (cfg_in->plant.zone_count < 1 || cfg_in->plant.zone_count > SFE_MAX_ZONES) return false;
    if (cfg_in->n_seg < 1 || cfg_in->n_seg > SFE_MAX_SEGS) return false;
    if (cfg_in->adapt.flags != 0 && (!(cfg_in->adapt.horizon_s > 0.0f) || !(cfg_in->adapt.ti_s > 0.0f) || !(cfg_in->adapt.up_step_max >= 1.0f)))
        return false; // call sfe_adapt_defaults() first
    const int NZ = cfg_in->plant.zone_count;
    out->zone_count = NZ;

    // Live copy: the checkpoint hook edits the zones, never the caller's cfg.
    sfe_cfg_t cfg = *cfg_in;
    g_cur = &cfg;
    const float dt_s = (cfg.dt_s > 0.0f) ? cfg.dt_s : 1.0f;
    const uint32_t dt_ms = (uint32_t)(dt_s * 1000.0f + 0.5f);
    heater_output_cfg_t hcfg = cfg.heater;
    if (hcfg.window_ms == 0) hcfg = (heater_output_cfg_t){ .window_ms = 60000, .min_on_ms = 10000, .min_off_ms = 2000 };

    const float ambient_c = cfg.plant.zone[0].plant.ambient_c;
    out->ambient_c = ambient_c;

    // ---- phases ----
    phase_t ph[SFE_MAX_PHASES];
    int nph = 0;
    float t_cursor = 0.0f, sp0 = ambient_c;
    for (int s = 0; s < cfg.n_seg; s++) {
        const sfe_seg_t *sg = &cfg.seg[s];
        if (!(sg->rate_c_per_hr > 0.0f)) { g_cur = NULL; return false; }
        float rate = sg->rate_c_per_hr / 3600.0f;
        if (sg->target_c < sp0) rate = -rate;
        float dur = (sg->target_c - sp0) / rate;
        if (dur > 0.0f) {
            ph[nph++] = (phase_t){ .t_start = t_cursor, .t_end = t_cursor + dur, .ramp = true, .rate_c_per_s = rate,
                                    .sp0 = sp0, .target = sg->target_c, .seg = s };
            t_cursor += dur;
        }
        if (sg->hold_s > 0.0f) {
            ph[nph++] = (phase_t){ .t_start = t_cursor, .t_end = t_cursor + sg->hold_s, .ramp = false, .rate_c_per_s = 0.0f,
                                    .sp0 = sg->target_c, .target = sg->target_c, .seg = s };
            t_cursor += sg->hold_s;
        }
        sp0 = sg->target_c;
        if (sg->target_c > out->peak_target_c) out->peak_target_c = sg->target_c;
    }
    if (nph == 0 || nph > (int)PROFILE_MAX_SEGMENTS) { g_cur = NULL; return false; }
    const long total_sched = (long)(t_cursor / dt_s); // schedule ticks; wall ticks exceed it only while ramp-locked
    const long max_ticks = (cfg.ramp_lock_band_c > 0.0f) ? 3 * total_sched + 1000 : total_sched;
    long sched_ticks = 0;
    // ramp_assist: the schedule clock is fractional (a stretch advances it by rate/commanded-rate per tick). Real executor state below.
    const bool ra = cfg.ramp_assist;
    double sched_s = 0.0;
    bool stretched_prev = false;
    float stretch_rate_prev = 0.0f;
    memset(&g_tick_info, 0, sizeof(g_tick_info));
    bool timed_out = false;

    // ---- plant and controllers ----
    sim_kiln_cfg_t pcfg = cfg.plant;
    sim_kiln_state_t sim;
    sim_kiln_reset(&sim, &pcfg);
    sim_relay_lag_t lag[SFE_MAX_ZONES];
    heater_output_state_t hs[SFE_MAX_ZONES];
    memset(lag, 0, sizeof(lag));
    for (int i = 0; i < SFE_MAX_ZONES; i++) heater_output_reset(&hs[i]);

    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.ambient_c = ambient_c;
    s_exec.arrival_gate_seg = -1;
    s_exec.run_start_c = ambient_c;
    s_exec.profile.segment_count = (uint8_t)cfg.n_seg;
    for (int s = 0; s < cfg.n_seg; s++) { // the real segment table: arrival_gate_tick() reads targets, ramp rates and dwell minutes
        profile_segment_t *sg = &s_exec.profile.segments[s];
        sg->seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
        sg->target_c = cfg.seg[s].target_c;
        sg->ramp_c_per_hr = cfg.seg[s].rate_c_per_hr;
        sg->dwell_min = (uint32_t)(cfg.seg[s].hold_s / 60.0f + 0.5f);
    }
    for (int i = 0; i < NZ; i++) {
        zone_runtime_t *z = &s_exec.zones[i];
        z->active = true;
        z->actual_valid = true;
        z->actual_c = ambient_c;
        z->control_mode = ZONE_CONTROL_MODE_PID;
        z->faulted = false;
        z->heat_blocked = false;
        apply_zone_to_runtime(z, &cfg.zone[i]);
        z->ff_loss_active = g_fake_cfg[i].loss_source != 0; /* zone_load_model()'s rule */
        pid_reset(&z->pid_state);
    }
    // zones past NZ stay inactive: they never qualify as FF neighbours.
    adapt_t ad[SFE_MAX_ZONES];
    float s8_start[SFE_MAX_ZONES] = { 0 }, s8_el[SFE_MAX_ZONES] = { 0 };
    int s8_streak[SFE_MAX_ZONES] = { 0 };
    float lag_gain_s[SFE_MAX_ZONES] = { 0 }, lag_pow_s[SFE_MAX_ZONES] = { 0 };
    memset(ad, 0, sizeof(ad));
    const bool adapt_on = (cfg.adapt.flags != 0);
    for (int i = 0; i < SFE_MAX_ZONES; i++) out->adapt_kp_first_up_s[i] = -1.0f;
    if (adapt_on) for (int i = 0; i < NZ; i++) adapt_init(&ad[i], &cfg.adapt, &s_exec.zones[i]);

    float last_reading[SFE_MAX_ZONES];
    for (int i = 0; i < SFE_MAX_ZONES; i++) last_reading[i] = ambient_c;
    bool prev_cmd[SFE_MAX_ZONES] = { false, false, false };
    bool relay_state[SFE_MAX_ZONES] = { false, false, false };
    float duty_out[SFE_MAX_ZONES] = { 0, 0, 0 };
    float sp_arr[SFE_MAX_ZONES];

    // ---- metrics state ----
    double ramp_sumsq[SFE_MAX_ZONES] = { 0 };
    long ramp_n = 0;
    int cur_phase = -1;
    float hold_start_s = 0.0f, hold_len_s = 0.0f;
    float hold_entry_max[SFE_MAX_ZONES] = { 0 };
    float last_out_s = -1.0f; bool outside_at_end = false; bool hold_any_out = false;
    bool cp_done = false;
    float ema_read[SFE_MAX_ZONES], ema_err[SFE_MAX_ZONES];
    for (int i = 0; i < SFE_MAX_ZONES; i++) { ema_read[i] = ambient_c; ema_err[i] = 0.0f; }
    const float ema_a = dt_s / (SFE_SMOOTH_TAU_S + dt_s);

    firing_score_cfg_t fcfg = { .band_c = 10.0f };
    firing_score_seg_t fseg[SFE_MAX_ZONES];
    bool captured[SFE_MAX_ZONES] = { false, false, false };
    bool fseg_open = false;

    // whole-run trace for the checkpoint callback (and so a hold-end fit has the data)
    const size_t tr_cap = (size_t)max_ticks + 2;
    float *tr_t = (float *)malloc(tr_cap * sizeof(float));
    float *tr_sp = (float *)malloc(tr_cap * sizeof(float));
    float *tr_rd[SFE_MAX_ZONES], *tr_du[SFE_MAX_ZONES];
    bool tr_ok = (tr_t != NULL && tr_sp != NULL);
    for (int i = 0; i < SFE_MAX_ZONES; i++) {
        tr_rd[i] = (float *)malloc(tr_cap * sizeof(float));
        tr_du[i] = (float *)malloc(tr_cap * sizeof(float));
        if (tr_rd[i] == NULL || tr_du[i] == NULL) tr_ok = false;
    }
    bool locked_prev = false;
    bool was_out[SFE_MAX_ZONES] = { false, false, false };
    long cp_hold_begin = -1;
    if (!tr_ok) {
        free(tr_t); free(tr_sp);
        for (int i = 0; i < SFE_MAX_ZONES; i++) { free(tr_rd[i]); free(tr_du[i]); }
        g_cur = NULL;
        return false;
    }

    long t = 0;
    for (; ; t++) {
        if (ra ? (sched_s >= (double)total_sched * (double)dt_s - 1e-6) : (sched_ticks >= total_sched)) break;
        if (t >= max_ticks) { timed_out = true; break; }
        const float tt = ra ? (float)sched_s : (float)sched_ticks * dt_s;   // schedule time; == wall time unless ramp-locked
        const float wall_s = (float)(t + 1) * dt_s;
        int p = nph - 1;
        for (int k = 0; k < nph; k++) if (tt < ph[k].t_end) { p = k; break; }
        const phase_t *P = &ph[p];
        const bool in_ramp = P->ramp && (tt < P->t_end);

        // phase change: close/open the scoring segments and hold bookkeeping
        if (p != cur_phase) {
            if (fseg_open) {
                for (int i = 0; i < NZ; i++) firing_score_set_finish_segment(&out->score, &fseg[i]);
            }
            if (cur_phase >= 0 && !ph[cur_phase].ramp) {
                // finished a hold: record entry overshoot and the settle verdict for it (last hold wins)
                for (int i = 0; i < NZ; i++) {
                    if (hold_entry_max[i] > out->entry_overshoot_c[i]) out->entry_overshoot_c[i] = hold_entry_max[i];
                    out->final_entry_overshoot_c[i] = hold_entry_max[i];
                }
                out->settle_s = hold_any_out ? (outside_at_end ? -1.0f : (last_out_s - hold_start_s) + dt_s) : 0.0f;
            }
            if (cfg.cp.enabled && !cp_done && cfg.cp.trigger == SFE_CP_END_OF_HOLD && cur_phase >= 0 &&
                !ph[cur_phase].ramp && ph[cur_phase].seg == cfg.cp.hold_seg) {
                cp_done = true;
                sfe_trace_view_t view = { .n = t, .t_s = tr_t, .setpoint_c = tr_sp, .hold_begin = cp_hold_begin };
                for (int i = 0; i < SFE_MAX_ZONES; i++) { view.reading_c[i] = tr_rd[i]; view.duty[i] = tr_du[i]; }
                cp_apply(&cfg, out, NZ, (float)t * dt_s, s_exec.target_c, last_reading, &view);
            }
            if (adapt_on && (cfg.adapt.flags & SFE_AD_UNWIND) && cur_phase >= 0 && ph[cur_phase].ramp && !P->ramp) {
                // ramp -> hold: the integral carries the climb duty r/k'; take it out (floor 0, as pid.c's own floor)
                for (int i = 0; i < NZ; i++) {
                    zone_runtime_t *z = &s_exec.zones[i];
                    if (ad[i].k_est > 0.0f && z->pid_cfg.ki > 0.0f) {
                        z->pid_state.integral -= cfg.adapt.unwind_frac * (fabsf(ph[cur_phase].rate_c_per_s) / ad[i].k_est) / z->pid_cfg.ki;
                        if (z->pid_state.integral < 0.0f) z->pid_state.integral = 0.0f;
                    }
                }
            }
            cur_phase = p;
            if (!P->ramp && P->seg == cfg.cp.hold_seg) cp_hold_begin = t;
            if (ra) s_exec.segment_index = (uint8_t)P->seg; // real segment table (set up above); the phase index is not a segment index
            else { s_exec.segment_index = (uint8_t)p; s_exec.profile.segments[p].target_c = P->target; }
            for (int i = 0; i < NZ; i++) {
                float rate_hr = P->ramp ? fabsf(P->rate_c_per_s) * 3600.0f : 0.0f;
                float mean_target = P->ramp ? 0.5f * (P->sp0 + P->target) : P->target;
                firing_score_seg_begin(&fseg[i], &fcfg, (uint8_t)i, rate_hr, mean_target, cfg.score_dead_time_s, cfg.score_tau_s);
            }
            fseg_open = true;
            if (!P->ramp) {
                hold_start_s = P->t_start;
                hold_len_s = P->t_end - P->t_start;
                for (int i = 0; i < SFE_MAX_ZONES; i++) hold_entry_max[i] = -1.0e9f;
                last_out_s = -1.0f; outside_at_end = false; hold_any_out = false;
            }
        }

        float sp = in_ramp ? (P->sp0 + P->rate_c_per_s * (tt - P->t_start)) : P->target;
        // The firmware zeroes the FF rate on every tick the ramp lock holds the schedule (profile_executor.c).
        float rate_now = (in_ramp && !locked_prev) ? P->rate_c_per_s : 0.0f;
        if (ra && in_ramp && locked_prev) rate_now = stretched_prev ? (P->rate_c_per_s >= 0.0f ? stretch_rate_prev : -stretch_rate_prev) : 0.0f; // the stretched rate drives target_rate_c_per_s
        s_exec.target_c = sp;
        s_exec.target_rate_c_per_s = rate_now;
        s_exec.dwelling = !in_ramp;
        for (int i = 0; i < NZ; i++) sp_arr[i] = sp;

        // Stage 1: publish every zone's reading (and the neighbour low-pass) before any zone's FF runs.
        for (int i = 0; i < NZ; i++) {
            s_exec.zones[i].actual_c = last_reading[i];
            s_exec.zones[i].actual_valid = true;
            if (cfg.use_phase3b) coupling_filter_tick(&s_exec.zones[i], true, dt_s);
        }

        // Stage 2: per-zone FF + PID + relay.
        bool infeasible_this_tick = false;
        bool relay_cmd[SFE_MAX_ZONES] = { false, false, false };
        for (int i = 0; i < NZ; i++) {
            zone_runtime_t *z = &s_exec.zones[i];
            float ff_rate = rate_now;
            if (cfg.use_taper && !s_exec.dwelling && ff_rate != 0.0f) {
                ff_rate = zone_taper_climb_rate(z, (uint8_t)i, sp, ff_rate, P->target);
                if (ff_rate != rate_now) out->taper_ticks++;
            }
            float ff_hold = 0.0f;
            zone_refresh_ff_model_at((uint8_t)i, sp); /* what profile_executor_pid_tick.c does before zone_feedforward */
            float u_ff = zone_feedforward(z, (uint8_t)i, sp, ff_rate, &ff_hold);
            if (z->ff_hold_infeasible || z->ff_climb_infeasible) {
                infeasible_this_tick = true;
                if (out->first_infeasible_tick < 0) out->first_infeasible_tick = t;
            }
            if (z->ff_hold_used_matrix) out->matrix_ticks[i]++;
            out->ff_used_matrix[i] = z->ff_hold_used_matrix;
            out->ff_hold_reason[i] = z->ff_hold_reason;
            out->last_ff_hold[i] = ff_hold;
            out->last_ff_climb[i] = z->duty_breakdown.ff_climb;
            if (fabsf(z->duty_breakdown.coupling_correction) > 0.0f) out->phase3b_ticks++;
            if (locked_prev && fabsf(z->duty_breakdown.ff_climb) > 0.0f) out->locked_ff_climb_ticks++;
            {
                bool out_now = fabsf(sp - z->actual_c) > z->pid_cfg.pid_range_c;
                if (cfg.reseed_on_range_reentry && was_out[i] && !out_now) {
                    seed_bumpless_with_ff(z, (uint8_t)i, z->duty);
                    out->range_reseeds++;
                    u_ff = zone_feedforward(z, (uint8_t)i, sp, ff_rate, &ff_hold);
                }
                was_out[i] = out_now;
            }
            if (cfg.seed_on_membership && z->ff_membership_changed) {
                out->membership_reseeds++;
                pid_seed_bumpless(&z->pid_state, &z->pid_cfg, sp, z->actual_c, z->duty, u_ff, ff_hold);
            }
            if (adapt_on && (cfg.adapt.flags & SFE_AD_RAMP_FF) && ad[i].k_est > 0.0f && ff_rate != 0.0f && !s_exec.dwelling) {
                // ramp feedforward on the measured k': u = 0.5 r/k' on top of the plan FF. A re-seed made the integral
                // bumpless against the plan FF only, so on the tick after a Kp change take the extra term out of it.
                float extra = cfg.adapt.ff_frac * fabsf(ff_rate) / ad[i].k_est;
                u_ff += extra;
                if (ad[i].reseeded && z->pid_cfg.ki > 0.0f) {
                    z->pid_state.integral -= extra / z->pid_cfg.ki;
                    if (z->pid_state.integral < 0.0f) z->pid_state.integral = 0.0f;
                }
            }
            if (adapt_on) ad[i].reseeded = false;
            float duty = pid_update_terms(&z->pid_state, &z->pid_cfg, sp, z->actual_c, dt_s, u_ff, ff_hold, NULL);

            if (adapt_on && (cfg.adapt.flags & SFE_AD_RATE)) duty = fminf(duty, ad[i].clamp);
            if (adapt_on && (cfg.adapt.flags & SFE_AD_COLD_CAP) && ad[i].k_est <= 0.0f) {
                duty = fminf(duty, cfg.adapt.cold_cap);
                if (duty > out->adapt_cold_max_duty) out->adapt_cold_max_duty = duty;
            }
            if (adapt_on && ad[i].jump_pending) {
                float j = fabsf(duty - ad[i].jump_prev_duty);
                if (j > out->adapt_max_reseed_jump) out->adapt_max_reseed_jump = j;
                ad[i].jump_pending = false;
            }
            if (adapt_on && ad[i].kick_on) duty = cfg.adapt.kick_duty;
            z->duty = duty;
            duty_out[i] = duty;
            relay_cmd[i] = heater_output_duty(&hs[i], &hcfg, duty, dt_ms);
            if (relay_cmd[i] && !prev_cmd[i]) { out->relay_cycles++; out->relay_cycles_zone[i]++; }
            prev_cmd[i] = relay_cmd[i];
        }
        if (infeasible_this_tick) out->infeasible_ticks++;

        // Stage 3: relay lag, plant.
        float sim_duty[SFE_MAX_ZONES] = { 0, 0, 0 };
        for (int i = 0; i < NZ; i++) {
            relay_state[i] = sim_relay_lag_step(&lag[i], relay_cmd[i], cfg.relay_lag_s, dt_s);
            sim_duty[i] = relay_state[i] ? 1.0f : 0.0f;
            if (relay_state[i]) out->energy_kwh += (double)cfg.plant.zone[i].plant.heater_power_w * (double)dt_s / 3.6e6;
        }
        sim_kiln_step(&sim, &pcfg, sim_duty, dt_s);

        // Stage 4: readings (quantised) and every metric, all on the readings.
        float rmax = -1.0e9f, rmin = 1.0e9f;
        bool all_at_peak = true;
        for (int i = 0; i < NZ; i++) {
            float q = sim_max31856_quantize_tc(sim_kiln_reading_c(&sim, &pcfg, i));
            float rate_c_per_min = fabsf(q - last_reading[i]) / dt_s * 60.0f;
            if (rate_c_per_min > out->max_rate_c_per_min) out->max_rate_c_per_min = rate_c_per_min;
            // S8 as SaftyFW runs it: whole 60 s windows, net rise only, two consecutive over-limit windows trip.
            if (t == 0) { s8_start[i] = q; s8_el[i] = 0.0f; s8_streak[i] = 0; }
            else {
                s8_el[i] += dt_s;
                if (s8_el[i] >= 60.0f) {
                    float w = (q - s8_start[i]) / (s8_el[i] / 60.0f);
                    if (w > out->s8_window_max_c_per_min) out->s8_window_max_c_per_min = w;
                    if (w > SFE_S8_LIMIT_C_PER_MIN) { if (++s8_streak[i] >= 2) { out->s8_trips++; s8_streak[i] = 0; } }
                    else s8_streak[i] = 0;
                    s8_start[i] = q; s8_el[i] = 0.0f;
                }
            }
            last_reading[i] = q;
            float err = q - sp;
            if (err < -10.0f) { if (duty_out[i] >= 0.98f) lag_pow_s[i] += dt_s; else lag_gain_s[i] += dt_s; }
            if (q > out->max_reading_c[i] || t == 0) out->max_reading_c[i] = q;
            if (err > out->max_over_setpoint_c) out->max_over_setpoint_c = err;
            if (-err > out->max_under_setpoint_c) out->max_under_setpoint_c = -err;
            if (in_ramp) {
                if (fabsf(err) > out->ramp_max_err_c[i]) out->ramp_max_err_c[i] = fabsf(err);
                ramp_sumsq[i] += (double)err * (double)err;
            }
            if (sp < 150.0f && err > out->low_t_overshoot_c[i]) out->low_t_overshoot_c[i] = err;
            if (q > rmax) rmax = q;
            if (q < rmin) rmin = q;
            ema_read[i] += ema_a * (q - ema_read[i]);
            ema_err[i] += ema_a * (err - ema_err[i]);
            if (ema_err[i] > out->max_over_smoothed_c) out->max_over_smoothed_c = ema_err[i];
            if (-ema_err[i] > out->max_under_smoothed_c) out->max_under_smoothed_c = -ema_err[i];
            if (fabsf(ema_read[i] - out->peak_target_c) > SFE_SETTLE_BAND_C) all_at_peak = false;
            if (!P->ramp) {
                float tin = tt - hold_start_s;
                if (tin < fminf(hold_len_s, 1200.0f) && err > hold_entry_max[i]) hold_entry_max[i] = err;
                if (fabsf(err) > SFE_SETTLE_BAND_C) { last_out_s = tt; hold_any_out = true; }
            }
            if (adapt_on) {
                adapt_t *a = &ad[i];
                a->acc_q += q; a->acc_u += relay_state[i] ? 1.0 : 0.0; a->acc_e += err; a->acc_du += duty_out[i]; a->acc_n++;
                if (locked_prev && !(cfg.adapt.flags & SFE_AD_EST_IN_LOCK)) a->acc_bad = true;
                if (cfg.adapt.flags & SFE_AD_RATE) adapt_rate_tick(a, &cfg.adapt, q, dt_s, out);
                if (a->kick_on) adapt_kick_tick(a, &cfg.adapt, &s_exec.zones[i], (uint8_t)i, q, relay_state[i], dt_s, wall_s, in_ramp ? P->rate_c_per_s : 0.0f, out);
                if ((float)a->acc_n * dt_s >= AD_BLK_S) adapt_block_close(a, &cfg.adapt, &s_exec.zones[i], (uint8_t)i, ambient_c, wall_s, out);
            }
            firing_score_seg_tick(&fseg[i], &captured[i], sp, q, duty_out[i] >= 0.98f, dt_s);
            sp_arr[i] = sp;
        }
        if (in_ramp) ramp_n++;
        float spread = rmax - rmin;
        if (NZ > 1) {
            if (in_ramp && spread > out->ramp_spread_max_c) out->ramp_spread_max_c = spread;
            if (!P->ramp && (tt - hold_start_s) >= 0.5f * hold_len_s && spread > out->hold_spread_max_c) out->hold_spread_max_c = spread;
        }
        if (!P->ramp) {
            outside_at_end = false;
            for (int i = 0; i < NZ; i++) if (fabsf(last_reading[i] - sp) > SFE_SETTLE_BAND_C) outside_at_end = true;
        }
        if (all_at_peak && !out->reached_peak) { out->reached_peak = true; out->time_to_peak_s = wall_s; }

        // Trace of the run so far (appended before the checkpoint check so the hook sees this tick too).
        tr_t[t] = wall_s; tr_sp[t] = sp;
        for (int i = 0; i < SFE_MAX_ZONES; i++) { tr_rd[i][t] = (i < NZ) ? last_reading[i] : 0.0f; tr_du[i][t] = (i < NZ) ? duty_out[i] : 0.0f; }

        // Checkpoint gain switch, SFE_CP_ON_REACH: the first tick the mean reading reaches T_cp.
        if (cfg.cp.enabled && !cp_done && cfg.cp.trigger == SFE_CP_ON_REACH) {
            float mean = 0.0f;
            for (int i = 0; i < NZ; i++) mean += last_reading[i];
            mean /= (float)NZ;
            if (mean >= cfg.cp.t_cp_c) {
                cp_done = true;
                sfe_trace_view_t view = { .n = t + 1, .t_s = tr_t, .setpoint_c = tr_sp, .hold_begin = -1 };
                for (int i = 0; i < SFE_MAX_ZONES; i++) { view.reading_c[i] = tr_rd[i]; view.duty[i] = tr_du[i]; }
                cp_apply(&cfg, out, NZ, wall_s, sp, last_reading, &view);
            }
        }

        // ---- ramp_assist: the executor's per-tick lock / lag / stretch / arrival decisions, through the real functions ----
        bool ra_advance = true;          // schedule advances at the commanded rate this tick
        bool ra_stretched = false;
        float ra_srate = 0.0f;
        if (ra) {
            const float band = (cfg.ramp_lock_band_c > 0.0f) ? cfg.ramp_lock_band_c : PROFILE_EXECUTOR_RAMP_LOCK_BAND_C;
            uint8_t lagging = 0;
            for (int i = 0; i < NZ; i++) {
                s_exec.zones[i].actual_c = last_reading[i]; // this tick's reading (profile_executor.c reads before the lock/lag update)
                s_exec.zones[i].duty = duty_out[i];
                if (cfg.ramp_lock_band_c > 0.0f && (sp - last_reading[i]) > band) lagging |= (uint8_t)(1u << i);
            }
            const bool lock_ok = (lagging == 0);
            for (int i = 0; i < NZ; i++) {
                ramp_assist_zone_lag_tick_ex(&s_exec.zones[i], (lagging & (1u << i)) != 0, dt_s, true);
                arrival_settle_tick(&s_exec.zones[i], s_exec.zones[i].actual_c, s_exec.zones[i].duty, dt_s);
            }
            s_exec.ramp_lock_held = !lock_ok;
            s_exec.ramp_lock_lagging_mask = lagging;
            s_exec.target_c = sp;
            s_exec.dwelling = !in_ramp;
            bool arrival_wait = false;
            if (!lock_ok && in_ramp) {
                float r = ramp_assist_stretch_rate_c_per_s(&s_exec, lagging, true);
                if (r >= 0.0f) {
                    ra_stretched = true;
                    /* profile_executor.c stretch cap (owner 2026-12-14): never faster than the commanded ramp; heating only: the setpoint stays
                     * 2 C inside guard 4's lock-widened limit of the slowest lagging zone, never below the current setpoint. */
                    const float dirn = (P->rate_c_per_s >= 0.0f) ? 1.0f : -1.0f;
                    float minr = INFINITY, cfg0[SFE_MAX_ZONES] = {0}, bnd[SFE_MAX_ZONES], off0[SFE_MAX_ZONES] = {0};
                    for (int i = 0; i < NZ; i++) {
                        bnd[i] = band;
                        if ((lagging & (1u << i)) && last_reading[i] < minr) minr = last_reading[i];
                    }
                    const float cap = ramp_assist_stretch_cap_c(lagging, (uint8_t)((1u << NZ) - 1u), (uint8_t)NZ, last_reading, cfg0, bnd, off0);
                    const float nt = ramp_assist_stretch_target_c(sp, dirn, r, fabsf(P->rate_c_per_s), dt_s, cap);
                    ra_srate = fabsf(nt - sp) / dt_s; /* effective advance (clamped, capped) */
                    out->stretch_adv_c += fabsf(nt - sp);
                    if (sp - minr > out->stretch_max_gap_c) out->stretch_max_gap_c = sp - minr;
                }
            }
            if (!in_ramp && lock_ok) arrival_wait = arrival_gate_tick(&s_exec, true, ramp_assist_cfg_stretch_max_pct(), dt_s);
            ramp_assist_stretch_tick(&s_exec, s_exec.segment_index, true, in_ramp, !lock_ok, dt_s);
            ra_advance = lock_ok && !arrival_wait;
            if (in_ramp && !lock_ok) out->ramp_lock_s += dt_s;
            if (!in_ramp && !lock_ok) out->dwell_lock_s += dt_s;
            if (ra_stretched) out->stretch_s += dt_s;
            if (arrival_wait) out->arrival_wait_s += dt_s;
            g_tick_info.valid = true;
            g_tick_info.ramp_lock_held = !lock_ok;
            g_tick_info.stretched = ra_stretched;
            g_tick_info.arrival_waiting = arrival_wait;
            g_tick_info.dwelling = !in_ramp;
            g_tick_info.stretch_rate_c_per_s = ra_srate;
            g_tick_info.lock_band_c = band;
            for (int i = 0; i < NZ; i++) {
                const zone_runtime_t *zr = &s_exec.zones[i];
                g_tick_info.g1_defer[i] = arrival_g1_defer_tick(&s_exec.zones[i], arrival_wait, dt_s);
                g_tick_info.finish_short[i] = zr->finish_short && zr->finish_short_seg == s_exec.segment_index;
            }
        }

        if (cfg.trace) cfg.trace(cfg.trace_ctx, wall_s, sp_arr, last_reading, duty_out, relay_state);

        if (ra) {
            // advance the schedule clock: commanded rate when the lock is clear and no arrival wait, the stretch rate while stretched
            // (ra_srate is the effective advance: clamped to the commanded rate and gap-capped, as profile_executor.c), frozen otherwise.
            locked_prev = !ra_advance && in_ramp;
            stretched_prev = ra_stretched;
            stretch_rate_prev = ra_stretched ? ra_srate : 0.0f;
            if (ra_advance) sched_s += (double)dt_s;
            else if (ra_stretched && P->rate_c_per_s != 0.0f) sched_s += (double)dt_s * (double)(ra_srate / fabsf(P->rate_c_per_s));
            continue;
        }

        // Ramp lock (profile_executor.c, ONE-SIDED): while any zone reads more than the band BELOW the setpoint,
        // the schedule does not advance this tick (the setpoint holds). The firmware also freezes a DWELL under the lock (unconditional,
        // independent of ramp_assist); that is modelled only when cfg.dwell_lock is set (S3 pins stay freeze-only on ramps).
        bool locked = false;
        if ((in_ramp || cfg.dwell_lock) && cfg.ramp_lock_band_c > 0.0f) {
            for (int i = 0; i < NZ; i++) if ((sp - last_reading[i]) > cfg.ramp_lock_band_c) locked = true;
        }
        locked_prev = locked && in_ramp;
        if (locked) { if (in_ramp) out->ramp_lock_s += dt_s; else out->dwell_lock_s += dt_s; } else sched_ticks++;
    }
    free(tr_t); free(tr_sp);
    for (int i = 0; i < SFE_MAX_ZONES; i++) { free(tr_rd[i]); free(tr_du[i]); }
    out->ticks = t;
    out->total_s = (float)t * dt_s;
    out->timed_out = timed_out;

    // close the final segment and hold
    if (fseg_open) for (int i = 0; i < NZ; i++) firing_score_set_finish_segment(&out->score, &fseg[i]);
    if (cur_phase >= 0 && !ph[cur_phase].ramp) {
        for (int i = 0; i < NZ; i++) {
            if (hold_entry_max[i] > out->entry_overshoot_c[i]) out->entry_overshoot_c[i] = hold_entry_max[i];
            out->final_entry_overshoot_c[i] = hold_entry_max[i];
        }
        out->settle_s = hold_any_out ? (outside_at_end ? -1.0f : (last_out_s - hold_start_s) + dt_s) : 0.0f;
    }
    for (int i = 0; i < NZ; i++) {
        out->dwell_offset_c[i] = s_exec.target_c - last_reading[i];
        out->ramp_rms_c[i] = (ramp_n > 0) ? (float)sqrt(ramp_sumsq[i] / (double)ramp_n) : 0.0f;
    }
    for (int i = 0; i < NZ; i++) out->final_smoothed_err_c[i] = ema_err[i];
    if (adapt_on) for (int i = 0; i < NZ; i++) { out->adapt_k_est[i] = ad[i].k_est; out->adapt_kp_final[i] = ad[i].kp; out->adapt_ti_final[i] = ad[i].ti; }
    for (int i = 0; i < NZ; i++) {
        if (lag_gain_s[i] / 60.0f > out->gain_lag_min) out->gain_lag_min = lag_gain_s[i] / 60.0f;
        if (lag_pow_s[i] / 60.0f > out->power_lag_min) out->power_lag_min = lag_pow_s[i] / 60.0f;
    }
    out->plant_substep_capped = sim.substep_capped;
    g_cur = NULL;
    return true;
}
