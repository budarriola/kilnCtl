// sim_firing_eval.c -- see sim_firing_eval.h (S3, docs/AUTOTUNE_ALL_ZONES.md sec 7.3).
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

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "profile_executor_internal.h"
#include "autotune_boot_pi.h"
#include "autotune_boot_pi_wire.h"
#include "tc_lag_comp.h"

// ---- symbols profile_executor*.c / zones_config*.c normally provide ----------------------------------------
s_exec_state_t s_exec;
const char *PE_TAG = "sim_firing_eval";

static float s_sfe_first_heat_rate_cpm = 0.0f; // WIZSIZE: see sfe_set_first_heat_rate_cpm()
void sfe_set_first_heat_rate_cpm(float rate_cpm) { s_sfe_first_heat_rate_cpm = rate_cpm; }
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

int g_sfe_wzr_engagements = 0;
bool g_sfe_probe[SFE_MAX_ZONES]; /* G1QUICK-M4 (harness mirror of the executor): the guard asked this zone for a below-rail probe: sfe_step commands it at its rail (before the other limiters), as profile_executor_pid_tick.c does */
float g_sfe_io_dwell_min = 0.0f; int g_sfe_io_after_seg = -1;
int g_sfe_fin_n = 0; double g_sfe_fin_target_c = 0.0, g_sfe_fin_minrd_c = 0.0, g_sfe_fin_sp_c = 0.0; /* the heating end: the executor's setpoint after it, the lowest reading, the schedule's setpoint */ /* the lead back-off engagements of the last run (harness statistic) */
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
    (void)zi;
    return s_exec.target_c + (z ? z->lead_backoff_c : 0.0f); // no per-zone approach-rate cap in these runs; lead_backoff_c is 0 unless weak_release_lead_tick set it
}

float zone_base_setpoint_c(const zone_runtime_t *z, uint8_t zi)
{
    (void)z; (void)zi;
    return s_exec.target_c; /* no per-zone approach-rate cap in these runs */
}

uint8_t ridethru_mask(void) { return 0; } /* no thermocouple fault in these runs */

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
#define SFE_BP_MAX_TEMP_C 1300.0f /* the sim kilns' max temperature (SIM_KILN_BIG_MAX_TEMP_C); the module only validates it */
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
    boot_pi_t bp;       // E3e: the production bootstrap PI (the DEC variants run through it)
    bool   use_bp;
    boot_pi_resp_t resp; // E3z: the legacy path's first-response measurement (the shared helper; the module carries its own in bp)
} adapt_t;

static void adapt_init(adapt_t *a, const sfe_adapt_t *c, zone_runtime_t *z, float ambient_c)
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
    // The module path only for the DEC flags AND the module's own constants: its rules are compiled in, so any other cfg value
    // (or force_legacy) must take the legacy path, which honours the cfg fields.
    a->use_bp = !c->force_legacy && (c->flags & ~(SFE_AD_UNWIND | SFE_AD_RAMP_FF)) == (SFE_AD_TANGENT | SFE_AD_TI_SCALE | SFE_AD_COLD_CAP) &&
                c->horizon_s == BOOT_PI_HORIZON_S && c->unwind_frac == BOOT_PI_UNWIND_FRAC && c->cold_cap == BOOT_PI_COLD_CAP &&
                c->ti_ref_k == BOOT_PI_TI_REF_K && c->ti_floor_s == BOOT_PI_TI_FLOOR_S && c->ti_s == BOOT_PI_TI_S &&
                c->up_step_max == BOOT_PI_UP_STEP && a->kp_min == a->kp_start / BOOT_PI_KP_FLOOR_DIV && a->kp_max == a->kp_start;
    boot_pi_resp_init(&a->resp);
    if (a->use_bp) {
        if (boot_pi_init(&a->bp, a->kp_start, SFE_BP_MAX_TEMP_C, ambient_c)) {
            a->ti = a->bp.ti;
            (void)boot_pi_set_heater(&a->bp, z->heater_cfg.window_ms, z->heater_cfg.min_on_ms, z->heater_cfg.min_off_ms); // ATWIN H1: as at_bp_run_init
            boot_pi_set_expected_rate(&a->bp, s_sfe_first_heat_rate_cpm);
        } else a->use_bp = false;
    }
    z->pid_cfg.kp = a->kp;
    z->pid_cfg.ki = a->kp / a->ti;
}

// The DEC variants: one tick through the production module (autotune_boot_pi.c); the re-seed and statistics stay here.
// (a->acc_q/u/e/du/n/bad are accumulated by the caller exactly as for the other variants; acc_e and acc_n feed only the statistic.)
static void adapt_bp_tick(adapt_t *a, zone_runtime_t *z, uint8_t i, float q, bool relay_on, float duty_out, float dt_s,
                          float ambient_c, float wall_s, sfe_result_t *out)
{
    const float kp_before = a->bp.kp;
    const unsigned r = at_bp_wire_tick(&a->bp, z, i, q, relay_on, duty_out, a->acc_bad, dt_s, ambient_c); // E3i: shared with the executor
    if (!(r & BOOT_PI_R_BLOCK)) return;
    if ((r & BOOT_PI_R_SAT) && (float)(a->acc_e / a->acc_n) < -10.0f) out->adapt_power_limited_ticks += (long)(AD_BLK_S);
    a->acc_q = a->acc_u = a->acc_e = a->acc_du = 0.0; a->acc_n = 0; a->acc_bad = false;
    a->k_est = a->bp.k_est;
    if (!(r & BOOT_PI_R_GAINS)) return;
    if (a->bp.kp > kp_before && !a->first_up_set) { a->first_up_set = true; out->adapt_kp_first_up_s[i] = wall_s; }
    if (kp_before > 0.0f && a->bp.kp / kp_before > out->adapt_max_kp_up_ratio) out->adapt_max_kp_up_ratio = a->bp.kp / kp_before;
    a->kp = a->bp.kp;
    a->ti = a->bp.ti;
    out->adapt_kp_changes++;   // the gains and the bumpless re-seed were applied by at_bp_wire_tick()
    a->jump_prev_duty = z->duty;
    a->jump_pending = true;
    a->reseeded = true;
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
    if (a->kp > 0.0f && target / a->kp > out->adapt_max_kp_up_ratio) out->adapt_max_kp_up_ratio = target / a->kp;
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
    z->range_pinned = !cz->derive_range;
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

// ---- the run: a stepwise session (E3c). sfe_run = open + step until done + close. ---------------------------
static bool s_probe_fin; /* sfe_probe(): the production heating end fired in the latest session */
static float s_probe_fin_t_s = -1.0f;
static float s_probe_coast[SFE_MAX_ZONES]; /* the end rule's forecast coast per zone (local cone) at the heating end */
static bool sfe_jump_to_cool(sfe_session_t *S, int p);
static void sfe_note_fin_coast(int nz)
{
    const wzr_cone_cache_t *cc = &s_exec.wzr_cones;
    for (int i = 0; i < SFE_MAX_ZONES; i++) s_probe_coast[i] = NAN;
    if (!cc->valid || !(cc->ln_per_cone > 0.0)) return;
    for (int i = 0; i < nz && i < SFE_MAX_ZONES; i++) {
        const double f = s_exec.zones[i].hw.f[cc->set.firing];
        double tau = s_exec.zones[i].ff_tau_s;
        { static int nm = -1; if (nm < 0) nm = getenv("KILN_WT_NOMODEL") ? 1 : 0; if (nm) tau = 0.0; }
        double c = wzr_coast_f(cc->set.firing, (double)s_exec.zones[i].actual_c, tau);
        { float cr, cf, hm, hc; if (weak_release_cool_params(&s_exec, &cr, &cf)) c = wzr_cool_forecast_f(cc->set.firing, (double)s_exec.zones[i].actual_c, (double)cr, (double)cf, (double)s_exec.wzr_cones.dt_z[i], tau, (double)s_exec.zones[i].ff_dead_time_s); /* the forecast through the programmed cool, as the rule makes it */
          float hcs[WZR_HOLD_SEGS], hms[WZR_HOLD_SEGS]; int nh = weak_release_tail_holds(&s_exec, hcs, hms, WZR_HOLD_SEGS, NULL); (void)hm; (void)hc;
          for (int k = 0; k < nh; k++) c += wzr_hold_work_f(cc->set.firing, fmin((double)s_exec.zones[i].actual_c, (double)hcs[k]), (double)s_exec.wzr_cones.dt_z[i], (double)hms[k]); }
        if (f > 0.0) s_probe_coast[i] = (float)(log((f + c) / f) / cc->ln_per_cone);
    }
}
struct sfe_session {
    sfe_cfg_t cfg;                 // live copy: the checkpoint hook edits the zones, never the caller's cfg
    sfe_result_t *out;
    int NZ;
    float dt_s;
    uint32_t dt_ms;
    heater_output_cfg_t hcfg;
    float ambient_c;
    phase_t ph[SFE_MAX_PHASES];
    float hold_len_ph[SFE_MAX_PHASES]; // hold length of a hold phase (set_rate keeps it)
    int nph;
    long total_sched, max_ticks, sched_ticks;
    bool ra;
    bool cool_guard_live; /* cool_hold_wait: the per-zone guard 4 state for the bound has been initialised for this run */
    bool cool_dwell_seen; /* cool_hold_wait: the first dwell tick of this dwell has set dwell_arrived_hot */
    double sched_s;
    bool stretched_prev;
    bool wzr_on;
    bool trace_pend;   /* g4below harness order: the trace of the previous tick waits for this tick's PID duty (see sfe_trace_flush) */
    float trace_pend_t;
    float trace_pend_sp[SFE_MAX_ZONES], trace_pend_rd[SFE_MAX_ZONES];
    bool trace_pend_relay[SFE_MAX_ZONES];
    bool wzr_fin;      /* the production heating end fired: sfe_step ends the schedule */
    bool hold_heat_ended; /* peakfix part H: a peak hold ended on heat work (wzr_on sessions) */
    float cool_hold_s; /* endrule2: the blocking IO dwell still to run at the lowered target before the cool */
    int cool_phase;    /* endrule2 (the executor does this): after a heating end the run continues at this phase (the programmed cool) */
    float cool_shift_c;/* ... its setpoint shifted down by this much (the cool starts at the lowered target) */
    bool wzr_fin2;     /* the heating end happened and the run continued */
    float wzr_fin_t_s;
    float stretch_rate_prev;
    bool timed_out;
    bool done;
    bool open_hold;            // the current hold has no end (sfe_hold_now with hold_s <= 0) until sfe_end_hold / close
    int seed_ph;               // phase index whose entry re-seeds the PIDs from seed_u (-1 none)
    float seed_u[SFE_MAX_ZONES];
    sim_kiln_cfg_t pcfg;
    sim_kiln_state_t sim;
    sim_relay_lag_t lag[SFE_MAX_ZONES];
    heater_output_state_t hs[SFE_MAX_ZONES];
    adapt_t ad[SFE_MAX_ZONES];
    float s8_start[SFE_MAX_ZONES], s8_el[SFE_MAX_ZONES];
    int s8_streak[SFE_MAX_ZONES];
    float lag_gain_s[SFE_MAX_ZONES], lag_pow_s[SFE_MAX_ZONES];
    bool adapt_on;
    float last_reading[SFE_MAX_ZONES];
    bool invalid[SFE_MAX_ZONES];      /* tcdrop: the reading hook returned NaN this tick (consulted by the next tick's zone gate) */
    bool gate_lock[SFE_MAX_ZONES];    /* tcdrop: the zone gate holds the ramp lock for this zone */
    float ctl_reading[SFE_MAX_ZONES]; /* what the controller reads: last_reading through tc_lag_comp (== last_reading at tau 0) */
    tc_lag_comp_state_t tcl[SFE_MAX_ZONES];
    bool prev_cmd[SFE_MAX_ZONES];
    bool relay_state[SFE_MAX_ZONES];
    float duty_out[SFE_MAX_ZONES];
    float sp_arr[SFE_MAX_ZONES];
    double ramp_sumsq[SFE_MAX_ZONES];
    long ramp_n;
    int cur_phase;
    float hold_start_s, hold_len_s;
    float hold_entry_max[SFE_MAX_ZONES];
    float last_out_s;
    bool outside_at_end, hold_any_out;
    bool cp_done;
    float ema_read[SFE_MAX_ZONES], ema_err[SFE_MAX_ZONES];
    float ema_a;
    firing_score_cfg_t fcfg;
    firing_score_seg_t fseg[SFE_MAX_ZONES];
    bool captured[SFE_MAX_ZONES];
    bool fseg_open;
    size_t tr_cap;
    float *tr_t, *tr_sp, *tr_rd[SFE_MAX_ZONES], *tr_du[SFE_MAX_ZONES]; // whole-run trace for the checkpoint callback
    bool locked_prev;
    bool was_out[SFE_MAX_ZONES];
    long cp_hold_begin;
    long t;
};

static void session_free_trace(sfe_session_t *S)
{
    free(S->tr_t); free(S->tr_sp);
    for (int i = 0; i < SFE_MAX_ZONES; i++) { free(S->tr_rd[i]); free(S->tr_du[i]); }
    S->tr_t = S->tr_sp = NULL;
    for (int i = 0; i < SFE_MAX_ZONES; i++) S->tr_rd[i] = S->tr_du[i] = NULL;
}

// (Re)allocates the whole-run trace for `cap` ticks, keeping what is recorded. False on out-of-memory (old buffers kept).
static bool session_trace_grow(sfe_session_t *S, size_t cap)
{
    float *nb[2 + 2 * SFE_MAX_ZONES];
    float **old[2 + 2 * SFE_MAX_ZONES];
    old[0] = &S->tr_t; old[1] = &S->tr_sp;
    for (int i = 0; i < SFE_MAX_ZONES; i++) { old[2 + 2 * i] = &S->tr_rd[i]; old[3 + 2 * i] = &S->tr_du[i]; }
    const int n = 2 + 2 * SFE_MAX_ZONES;
    for (int k = 0; k < n; k++) {
        nb[k] = (float *)malloc(cap * sizeof(float));
        if (nb[k] == NULL) { for (int j = 0; j < k; j++) free(nb[j]); return false; }
    }
    for (int k = 0; k < n; k++) {
        if (*old[k] != NULL) { memcpy(nb[k], *old[k], (S->tr_cap < cap ? S->tr_cap : cap) * sizeof(float)); free(*old[k]); }
        *old[k] = nb[k];
    }
    S->tr_cap = cap;
    return true;
}

/* c6slow: the three mirror fixes can be switched off to reproduce the older mirror: KILN_SFE_OLDMIRROR=1 all of them, or letters d (dwell at every hold-0 segment end), t (dwell tick kept), s (staggered zone windows). Unset = all on. */
static bool sfe_mirror_fix(char which)
{
    const char *e = getenv("KILN_SFE_OLDMIRROR");
    return !e || (strcmp(e, "1") != 0 && !strchr(e, which));
}

sfe_session_t *sfe_open(const sfe_cfg_t *cfg_in, sfe_result_t *out)
{
    if (g_cur != NULL) return NULL; // not re-entrant
    memset(out, 0, sizeof(*out));
    memset(g_sfe_probe, 0, sizeof(g_sfe_probe)); /* G1QUICK-M4: no probe survives into a new session */
    out->first_infeasible_tick = -1;
    out->time_to_peak_s = -1.0f;
    out->settle_s = -1.0f;
    if (cfg_in->plant.zone_count < 1 || cfg_in->plant.zone_count > SFE_MAX_ZONES) return NULL;
    if (cfg_in->n_seg < 1 || cfg_in->n_seg > SFE_MAX_SEGS) return NULL;
    if (cfg_in->adapt.flags != 0 && (!(cfg_in->adapt.horizon_s > 0.0f) || !(cfg_in->adapt.ti_s > 0.0f) || !(cfg_in->adapt.up_step_max >= 1.0f)))
        return NULL; // call sfe_adapt_defaults() first
    sfe_session_t *S = (sfe_session_t *)calloc(1, sizeof(*S));
    if (S == NULL) return NULL;
    S->out = out;
    const int NZ = cfg_in->plant.zone_count;
    S->NZ = NZ;
    out->zone_count = NZ;

    S->cfg = *cfg_in;
    sfe_cfg_t *cfgp = &S->cfg;
    {   // A1 diagnosis overrides: the configured sheath tau and the legacy (pre-A1) identification wiring, for the before/after sim tables
        const char *e = getenv("KILN_SFE_TC_TAU");
        if (e && *e) cfgp->tc_cfg_tau_s = (float)atof(e);
        e = getenv("KILN_SFE_TC_LEGACY");
        if (e && *e) cfgp->tc_ident_legacy = (atoi(e) != 0);
    }
    S->dt_s = (cfgp->dt_s > 0.0f) ? cfgp->dt_s : 1.0f;
    const float dt_s = S->dt_s;
    S->dt_ms = (uint32_t)(dt_s * 1000.0f + 0.5f);
    S->hcfg = cfgp->heater;
    if (S->hcfg.window_ms == 0) S->hcfg = (heater_output_cfg_t){ .window_ms = 60000, .min_on_ms = 10000, .min_off_ms = 2000 };
    S->ambient_c = cfgp->plant.zone[0].plant.ambient_c;
    const float ambient_c = S->ambient_c;
    out->ambient_c = ambient_c;

    // ---- phases ----
    int nph = 0;
    const float start_c = (cfgp->start_c > ambient_c) ? cfgp->start_c : ambient_c; /* tube study: a kiln that starts warm */
    float t_cursor = 0.0f, sp0 = start_c;
    for (int s = 0; s < cfgp->n_seg; s++) {
        const sfe_seg_t *sg = &cfgp->seg[s];
        if (!(sg->rate_c_per_hr > 0.0f)) { free(S); return NULL; }
        float rate = sg->rate_c_per_hr / 3600.0f;
        if (sg->target_c < sp0) rate = -rate;
        float dur = (sg->target_c - sp0) / rate;
        if (dur > 0.0f) {
            S->ph[nph++] = (phase_t){ .t_start = t_cursor, .t_end = t_cursor + dur, .ramp = true, .rate_c_per_s = rate,
                                      .sp0 = sp0, .target = sg->target_c, .seg = s };
            t_cursor += dur;
        }
        float hs = sg->hold_s;
        if (!(hs > 0.0f) && cfgp->ramp_assist && cfgp->dwell1s_on && (cfgp->dwell1s_seg == s || sfe_mirror_fix('d'))) hs = 1.0f; // a 0-minute dwell, as a 1 s phase, so the gate runs: EVERY hold-0 segment (c6slow: the real executor enters a dwell at the end of each ZONE_RAMP segment and the arrival gate holds the setpoint there, not only at the peak)
        if (hs > 0.0f) {
            S->hold_len_ph[nph] = hs;
            S->ph[nph++] = (phase_t){ .t_start = t_cursor, .t_end = t_cursor + hs, .ramp = false, .rate_c_per_s = 0.0f,
                                      .sp0 = sg->target_c, .target = sg->target_c, .seg = s };
            t_cursor += hs;
        }
        sp0 = sg->target_c;
        if (sg->target_c > out->peak_target_c) out->peak_target_c = sg->target_c;
    }
    S->nph = nph;
    if (nph == 0 || nph > (int)PROFILE_MAX_SEGMENTS) { free(S); return NULL; }
    S->total_sched = (long)(t_cursor / dt_s); // schedule ticks; wall ticks exceed it only while ramp-locked
    if (cfgp->ramp_assist && cfgp->dwell1s_on && sfe_mirror_fix('t')) S->total_sched += 2; /* c6slow: (long) floors the 1 s dwell away when the ramp ends between ticks, so the gate never ran at a hold-0 peak; +2 ticks lets the dwell tick(s) run */
    S->max_ticks = (cfgp->ramp_lock_band_c > 0.0f) ? 3 * S->total_sched + 1000 : S->total_sched;
    S->ra = cfgp->ramp_assist;
    S->seed_ph = -1;
    memset(&g_tick_info, 0, sizeof(g_tick_info));

    // ---- plant and controllers ----
    S->pcfg = cfgp->plant;
    sim_kiln_reset(&S->sim, &S->pcfg);
    if (start_c > ambient_c) sim_kiln_set_uniform(&S->sim, &S->pcfg, start_c);
    for (int i = 0; i < SFE_MAX_ZONES; i++) heater_output_reset(&S->hs[i]);
    if (cfgp->ramp_assist && cfgp->stagger_windows && NZ > 1 && sfe_mirror_fix('s')) for (int i = 0; i < NZ; i++) heater_output_seed_phase(&S->hs[i], S->hcfg.window_ms, ((uint32_t)i * S->hcfg.window_ms) / (uint32_t)NZ); /* c6slow: profile_executor_run.c:1413 staggers the PID zones' windows by rank / n (the mirror had all zones in phase); ramp_assist runs only, the other studies keep their old pins */

    g_cur = &S->cfg;   // from here the zones_config fakes read this run's cfg
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.state = PROFILE_EXEC_RUNNING;
    S->wzr_on = cfgp->ramp_assist && (cfgp->weak_release_on || (getenv("KILN_SFE_WZR") && getenv("KILN_SFE_WZR")[0] == '1'));
    wzr_reset(&s_exec.wzr);
    S->wzr_fin = false;
    S->cool_phase = -1; S->cool_shift_c = 0.0f; S->wzr_fin2 = false; S->cool_hold_s = 0.0f;
    S->wzr_fin_t_s = -1.0f;
    s_probe_fin = false;
    s_probe_fin_t_s = -1.0f;
    s_exec.ambient_c = ambient_c;
    s_exec.arrival_gate_seg = -1;
    s_exec.witness_seg = cfgp->witness_seg_on ? cfgp->witness_seg : WITNESS_REC_SEG_NONE; /* the memset's 0 would name segment 0 */
    s_exec.run_start_c = start_c;
    s_exec.profile.segment_count = (uint8_t)cfgp->n_seg;
    for (int s = 0, d = 0; s < cfgp->n_seg; s++, d++) { // the real segment table: arrival_gate_tick() reads targets, ramp rates and dwell minutes
        profile_segment_t *sg = &s_exec.profile.segments[d];
        if (s == g_sfe_io_after_seg + 1 && g_sfe_io_dwell_min > 0.0f) { /* endrule2: the blocking IO segment between the tail and the cool */
            sg->seg_kind = PROFILE_SEG_KIND_RELAY_IO, sg->io_blocking = 1, sg->dwell_min = (uint32_t)(g_sfe_io_dwell_min + 0.5f), sg->io_target = PROFILE_IO_TARGET_RELAY_BASE;
            s_exec.profile.segment_count++;
            d++;
            sg = &s_exec.profile.segments[d];
        }
        sg->seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
        sg->target_c = cfgp->seg[s].target_c;
        sg->ramp_c_per_hr = cfgp->seg[s].rate_c_per_hr;
        sg->dwell_min = (uint32_t)(cfgp->seg[s].hold_s / 60.0f + 0.5f);
        if (s == g_sfe_io_after_seg && g_sfe_io_dwell_min > 0.0f) sg->dwell_min = (uint32_t)fmaxf(0.0f, cfgp->seg[s].hold_s / 60.0f + 0.5f - g_sfe_io_dwell_min); /* the schedule holds there for the IO dwell: it is the IO segment's in the executor's profile */
    }
    for (int i = 0; i < NZ; i++) {
        zone_runtime_t *z = &s_exec.zones[i];
        z->active = true;
        z->actual_valid = true;
        z->actual_c = start_c;
        z->control_mode = ZONE_CONTROL_MODE_PID;
        z->faulted = false;
        z->heat_blocked = false;
        apply_zone_to_runtime(z, &cfgp->zone[i]);
        z->heater_cfg = cfgp->heater;
        heatwork_reset(&z->hw);
        z->ff_loss_active = g_fake_cfg[i].loss_source != 0; /* zone_load_model()'s rule */
        pid_reset(&z->pid_state);
    }
    // zones past NZ stay inactive: they never qualify as FF neighbours.
    S->adapt_on = (cfgp->adapt.flags != 0);
    for (int i = 0; i < SFE_MAX_ZONES; i++) out->adapt_kp_first_up_s[i] = -1.0f;
    if (S->adapt_on) for (int i = 0; i < NZ; i++) adapt_init(&S->ad[i], &cfgp->adapt, &s_exec.zones[i], ambient_c);
    for (int i = 0; i < SFE_MAX_ZONES; i++) { S->last_reading[i] = S->ctl_reading[i] = start_c; tc_lag_comp_reset(&S->tcl[i]); S->ema_read[i] = start_c; S->ema_err[i] = 0.0f; }
    S->ema_a = dt_s / (SFE_SMOOTH_TAU_S + dt_s);
    S->fcfg = (firing_score_cfg_t){ .band_c = 10.0f };
    S->cur_phase = -1;
    S->cp_hold_begin = -1;
    if (!session_trace_grow(S, (size_t)S->max_ticks + 2)) { session_free_trace(S); g_cur = NULL; free(S); return NULL; }
    return S;
}

// The schedule-end test, shared by the step loop and the schedule-editing calls (an edit at the end is refused, never a no-op).
static bool session_at_end(const sfe_session_t *S)
{
    if (S->open_hold) return false;
    return S->ra ? (S->sched_s >= (double)S->total_sched * (double)S->dt_s - 1e-6) : (S->sched_ticks >= S->total_sched);
}


/* c6slow debug window (docs/sim/C6SLOW_STUDY.md): KILN_C6_DBG=1|2 prints the gate state near the end of a firing, KILN_C6_T0/T1 bound the window; default off. */
static double c6_t0(void) { return getenv("KILN_C6_T0") ? atof(getenv("KILN_C6_T0")) : 0.0; }
static double c6_t1(void) { return getenv("KILN_C6_T1") ? atof(getenv("KILN_C6_T1")) : 1e9; }
/* endrule2: the first phase after the plan tail when it is a falling ramp with a rate. This HARNESS jumps to the cool after a heating end (the model of the scoring tools below);
 * production no longer skips the tail (MED-2: programmed holds run after the end, see sim_realexec for the real executor). */
static int sfe_cool_phase_after_tail(sfe_session_t *S, int p)
{
    const profile_segment_t *sg = s_exec.profile.segments;
    int pk = -1, last = 0;
    for (int i = 0; i < s_exec.profile.segment_count; i++) if (sg[i].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP && (pk < 0 || sg[i].target_c > sg[pk].target_c)) pk = i;
    int want = S->ph[p].seg + 1;
    if (pk >= 0) {
        last = pk;
        for (int i = pk + 1; i < s_exec.profile.segment_count; i++) if (sg[i].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP && sg[i].target_c >= sg[pk].target_c - WZR_PLAN_TAIL_C) last = i;
        if (want <= last) want = last + 1;
    }
    for (int k = p + 1; k < S->nph; k++) if (S->ph[k].seg >= want) return (S->ph[k].ramp && S->ph[k].rate_c_per_s < 0.0f) ? k : -1;
    return -1;
}
static bool sfe_jump_to_cool(sfe_session_t *S, int p)
{
    const int pc = sfe_cool_phase_after_tail(S, p);
    if (pc < 0) return false;
    S->cool_phase = pc;
    S->cool_shift_c = fmaxf(0.0f, S->ph[pc].sp0 - s_exec.target_c);
    S->sched_s = (double)S->ph[pc].t_start;
    S->cool_hold_s = g_sfe_io_dwell_min * 60.0f;
    s_exec.segment_index = (uint8_t)S->ph[pc].seg;
    s_exec.dwelling = false;
    return true;
}
// One tick. True while the run continues (a tick was executed); false once the schedule is finished or timed out.
/* Harness order (g4below, H1c). profile_executor.c computes the PID duty from THIS tick's reading (about line 2192, z->duty = pid_update(... z->actual_c ...)) and only
 * then builds the guard input from z->duty and the same reading (about 2370 / 2471): a guard sees reading k together with the duty computed FROM reading k. This harness
 * computes the duty of tick k from reading k-1, steps the plant, reads, and used to call the trace (the guard) with reading k and the duty from reading k-1: one tick out of
 * step, so a fault's first out-of-band tick showed the pre-fault duty. The trace of tick k is now held and delivered after the next tick's PID with that tick's duty (the one
 * computed from reading k); the last one is delivered at close. KILN_SFE_OLD_ORDER=1 restores the old order (measurement of the change alone). */
static bool sfe_old_order(void) { static int v = -1; if (v < 0) v = getenv("KILN_SFE_OLD_ORDER") ? 1 : 0; return v != 0; }
static bool sfe_new_order(const sfe_session_t *S) { return S->cfg.trace_after_pid && !sfe_old_order(); }
static void sfe_trace_flush(sfe_session_t *S)
{
    if (!S->trace_pend) return;
    S->trace_pend = false;
    if (S->cfg.trace) S->cfg.trace(S->cfg.trace_ctx, S->trace_pend_t, S->trace_pend_sp, S->trace_pend_rd, S->duty_out, S->trace_pend_relay);
}

bool sfe_step(sfe_session_t *S)
{
    if (S == NULL || S->done) return false;
    if (S->wzr_fin) { S->done = true; return false; } /* the executor ended the heating on the previous tick */
    sfe_result_t *out = S->out;
    const int NZ = S->NZ;
    const float dt_s = S->dt_s;
    const uint32_t dt_ms = S->dt_ms;
    const float ambient_c = S->ambient_c;
    const bool ra = S->ra;
    const bool adapt_on = S->adapt_on;
    const float ema_a = S->ema_a;
    (void)dt_ms; (void)ambient_c;
    g_cur = &S->cfg;
    {
        if (session_at_end(S)) { S->done = true; return false; }
        if (S->open_hold) { // no schedule end: the trace grows with the run (about 1.5x)
            if ((size_t)S->t + 2 > S->tr_cap && !session_trace_grow(S, S->tr_cap + S->tr_cap / 2 + 1024)) { S->timed_out = true; S->done = true; return false; }
        } else if (S->t >= S->max_ticks) { S->timed_out = true; S->done = true; return false; }
        if ((size_t)S->t + 2 > S->tr_cap) { S->timed_out = true; S->done = true; return false; } // the trace must cover this tick (a schedule edit failed to reserve it)
        const float tt = ra ? (float)S->sched_s : (float)S->sched_ticks * dt_s;   // schedule time; == wall time unless ramp-locked
        const float wall_s = (float)(S->t + 1) * dt_s;
        int p = S->nph - 1;
        for (int k = 0; k < S->nph; k++) if (tt < S->ph[k].t_end) { p = k; break; }
        const phase_t *P = &S->ph[p];
        const bool in_ramp = P->ramp && (tt < P->t_end);

        // phase change: close/open the scoring segments and hold bookkeeping
        if (p != S->cur_phase) {
            if (S->fseg_open) {
                for (int i = 0; i < NZ; i++) firing_score_set_finish_segment(&out->score, &S->fseg[i]);
            }
            if (S->cur_phase >= 0 && !S->ph[S->cur_phase].ramp) {
                // finished a hold: record entry overshoot and the settle verdict for it (last hold wins)
                for (int i = 0; i < NZ; i++) {
                    if (S->hold_entry_max[i] > out->entry_overshoot_c[i]) out->entry_overshoot_c[i] = S->hold_entry_max[i];
                    out->final_entry_overshoot_c[i] = S->hold_entry_max[i];
                }
                out->settle_s = S->hold_any_out ? (S->outside_at_end ? -1.0f : (S->last_out_s - S->hold_start_s) + dt_s) : 0.0f;
            }
            if (S->cfg.cp.enabled && !S->cp_done && S->cfg.cp.trigger == SFE_CP_END_OF_HOLD && S->cur_phase >= 0 &&
                !S->ph[S->cur_phase].ramp && S->ph[S->cur_phase].seg == S->cfg.cp.hold_seg) {
                S->cp_done = true;
                sfe_trace_view_t view = { .n = S->t, .t_s = S->tr_t, .setpoint_c = S->tr_sp, .hold_begin = S->cp_hold_begin };
                for (int i = 0; i < SFE_MAX_ZONES; i++) { view.reading_c[i] = S->tr_rd[i]; view.duty[i] = S->tr_du[i]; }
                cp_apply(&S->cfg, out, NZ, (float)S->t * dt_s, s_exec.target_c, S->last_reading, &view);
            }
            if (adapt_on && (S->cfg.adapt.flags & SFE_AD_UNWIND) && S->cur_phase >= 0 && S->ph[S->cur_phase].ramp && !P->ramp) {
                // ramp -> hold: the integral carries the climb duty r/k'; take it out (floor 0, as pid.c's own floor)
                for (int i = 0; i < NZ; i++) {
                    zone_runtime_t *z = &s_exec.zones[i];
                    if (S->ad[i].use_bp) {
                        at_bp_wire_unwind(&S->ad[i].bp, z, S->ph[S->cur_phase].rate_c_per_s); // E3i: shared with the executor
                    } else if (S->ad[i].k_est > 0.0f && z->pid_cfg.ki > 0.0f) {
                        z->pid_state.integral -= S->cfg.adapt.unwind_frac * (fabsf(S->ph[S->cur_phase].rate_c_per_s) / S->ad[i].k_est) / z->pid_cfg.ki;
                        if (z->pid_state.integral < 0.0f) z->pid_state.integral = 0.0f;
                    }
                }
            }
            if (S->seed_ph == p) { // sfe_hold_now(seed_u): every zone's output starts the hold at its seed (after the unwind above)
                S->seed_ph = -1;
                s_exec.target_c = P->target; s_exec.target_rate_c_per_s = 0.0f; s_exec.dwelling = true;
                for (int i = 0; i < NZ; i++) {
                    s_exec.zones[i].actual_c = S->ctl_reading[i]; s_exec.zones[i].actual_cal_c = S->last_reading[i];
                    seed_bumpless_with_ff(&s_exec.zones[i], (uint8_t)i, S->seed_u[i]);
                }
            }
            S->cur_phase = p;
            if (!P->ramp && P->seg == S->cfg.cp.hold_seg) S->cp_hold_begin = S->t;
            if (ra) s_exec.segment_index = (uint8_t)P->seg; // real segment table (set up above); the phase index is not a segment index
            else { s_exec.segment_index = (uint8_t)p; s_exec.profile.segments[p].target_c = P->target; }
            for (int i = 0; i < NZ; i++) {
                float rate_hr = P->ramp ? fabsf(P->rate_c_per_s) * 3600.0f : 0.0f;
                float mean_target = P->ramp ? 0.5f * (P->sp0 + P->target) : P->target;
                firing_score_seg_begin(&S->fseg[i], &S->fcfg, (uint8_t)i, rate_hr, mean_target, S->cfg.score_dead_time_s, S->cfg.score_tau_s);
            }
            S->fseg_open = true;
            if (!P->ramp) {
                S->hold_start_s = P->t_start;
                S->hold_len_s = P->t_end - P->t_start;
                for (int i = 0; i < SFE_MAX_ZONES; i++) S->hold_entry_max[i] = -1.0e9f;
                S->last_out_s = -1.0f; S->outside_at_end = false; S->hold_any_out = false;
            }
        }

        /* as exec_eff_seg(): the lowered-target latch ends as soon as the segment being run (the cool, once its IO dwell is over) has a programmed target at or below the lowered target */
        if (S->cool_phase == p && S->cool_hold_s <= 0.0f && s_exec.wzr_lowered && P->target <= s_exec.wzr_lowered_c) s_exec.wzr_lowered = false;
        float sp = in_ramp ? (P->sp0 + P->rate_c_per_s * (tt - P->t_start)) : P->target;
        if (S->cool_phase == p && S->cool_shift_c > 0.0f && in_ramp && P->rate_c_per_s < 0.0f) sp = fmaxf(sp - S->cool_shift_c, P->target); /* ENDRULE2: the programmed cool starts from the lowered target */
        // The firmware zeroes the FF rate on every tick the ramp lock holds the schedule (profile_executor.c).
        float rate_now = (in_ramp && !S->locked_prev) ? P->rate_c_per_s : 0.0f;
        if (ra && in_ramp && S->locked_prev) rate_now = S->stretched_prev ? (P->rate_c_per_s >= 0.0f ? S->stretch_rate_prev : -S->stretch_rate_prev) : 0.0f; // the stretched rate drives target_rate_c_per_s
        s_exec.target_c = sp;
        s_exec.target_rate_c_per_s = rate_now;
        s_exec.dwelling = !in_ramp;
        for (int i = 0; i < NZ; i++) S->sp_arr[i] = sp;

        // Stage 1: publish every zone's reading (and the neighbour low-pass) before any zone's FF runs.
        for (int i = 0; i < NZ; i++) {
            s_exec.zones[i].actual_c = S->ctl_reading[i]; s_exec.zones[i].actual_cal_c = S->last_reading[i];
            s_exec.zones[i].actual_valid = !S->invalid[i];
            if (S->cfg.use_phase3b) coupling_filter_tick(&s_exec.zones[i], true, dt_s);
        }

        // Stage 2: per-zone FF + PID + relay.
        // E3z-F3: the same held-schedule state production passes (the dwell-arrival wait only, never the ramp lock; computed at the end of the previous tick on the readings this tick controls on).
        s_exec.schedule_held = exec_schedule_held_for(adapt_on, g_tick_info.valid && g_tick_info.arrival_waiting); // not for the autotune bootstrap session (production: !s_exec.at_run)
        bool infeasible_this_tick = false;
        bool relay_cmd[SFE_MAX_ZONES] = { false, false, false };
        for (int i = 0; i < NZ; i++) {
            zone_runtime_t *z = &s_exec.zones[i];
            S->gate_lock[i] = false;
            if (S->cfg.zone_gate) { // tcdrop: invalid reading / ride-through / recovery, decided by the caller's policy
                sfe_gate_t gt;
                memset(&gt, 0, sizeof(gt));
                S->cfg.zone_gate(S->cfg.zone_gate_ctx, i, S->invalid[i], S->duty_out, &gt);
                S->gate_lock[i] = gt.hold_lock;
                z->rt_active = gt.rt;
                if (gt.reseed) { seed_bumpless_with_ff(z, (uint8_t)i, gt.reseed_duty); pid_reseed_derivative(&z->pid_state, z->actual_c); }
                else if (gt.rederive) pid_reseed_derivative(&z->pid_state, z->actual_c);
                if (gt.override) {
                    z->duty = gt.duty;
                    S->duty_out[i] = gt.duty;
                    relay_cmd[i] = heater_output_duty(&S->hs[i], &S->hcfg, gt.duty, dt_ms);
                    if (relay_cmd[i] && !S->prev_cmd[i]) { out->relay_cycles++; out->relay_cycles_zone[i]++; }
                    S->prev_cmd[i] = relay_cmd[i];
                    continue;
                }
            }
            const float spz = sp + z->trim_applied_c + z->lead_backoff_c; /* weaktop lead back-off: the real offset weak_release_lead_tick set (0 unless a lagging zone holds the schedule; zone_commanded_setpoint_c adds the same) */
            float ff_rate = rate_now;
            if (S->cfg.use_taper && !s_exec.dwelling && ff_rate != 0.0f) {
                ff_rate = zone_taper_climb_rate(z, (uint8_t)i, spz, ff_rate, P->target);
                if (ff_rate != rate_now) out->taper_ticks++;
            }
            float ff_hold = 0.0f;
            zone_refresh_ff_model_at((uint8_t)i, spz); /* what profile_executor_pid_tick.c does before zone_feedforward */
            float u_ff = zone_feedforward(z, (uint8_t)i, spz, ff_rate, &ff_hold);
            if (z->ff_hold_infeasible || z->ff_climb_infeasible) {
                infeasible_this_tick = true;
                if (out->first_infeasible_tick < 0) out->first_infeasible_tick = S->t;
            }
            if (z->ff_hold_used_matrix) out->matrix_ticks[i]++;
            out->ff_used_matrix[i] = z->ff_hold_used_matrix;
            out->ff_hold_reason[i] = z->ff_hold_reason;
            out->last_ff_hold[i] = ff_hold;
            out->last_ff_climb[i] = z->duty_breakdown.ff_climb;
            if (fabsf(z->duty_breakdown.coupling_correction) > 0.0f) out->phase3b_ticks++;
            if (S->locked_prev && fabsf(z->duty_breakdown.ff_climb) > 0.0f) out->locked_ff_climb_ticks++;
            {
                bool out_now = fabsf(spz - z->actual_c) > z->pid_cfg.pid_range_c;
                if (S->cfg.reseed_on_range_reentry && S->was_out[i] && !out_now) {
                    seed_bumpless_with_ff(z, (uint8_t)i, z->duty);
                    out->range_reseeds++;
                    u_ff = zone_feedforward(z, (uint8_t)i, spz, ff_rate, &ff_hold);
                }
                S->was_out[i] = out_now;
            }
            if (S->cfg.seed_on_membership && z->ff_membership_changed) {
                out->membership_reseeds++;
                pid_seed_bumpless(&z->pid_state, &z->pid_cfg, spz, z->actual_c, z->duty, u_ff, ff_hold);
            }
            if (adapt_on && (S->cfg.adapt.flags & SFE_AD_RAMP_FF) && S->ad[i].k_est > 0.0f && ff_rate != 0.0f && !s_exec.dwelling) {
                // ramp feedforward on the measured k': u = 0.5 r/k' on top of the plan FF. A re-seed made the integral
                // bumpless against the plan FF only, so on the tick after a Kp change take the extra term out of it.
                float extra = S->cfg.adapt.ff_frac * fabsf(ff_rate) / S->ad[i].k_est;
                u_ff += extra;
                if (S->ad[i].reseeded && z->pid_cfg.ki > 0.0f) {
                    z->pid_state.integral -= extra / z->pid_cfg.ki;
                    if (z->pid_state.integral < 0.0f) z->pid_state.integral = 0.0f;
                }
            }
            if (adapt_on) S->ad[i].reseeded = false;
            float duty = pid_update_terms_ex(&z->pid_state, &z->pid_cfg, spz, z->actual_c, dt_s, u_ff, ff_hold, &z->last_pid_terms, s_exec.schedule_held, exec_hold_freeze_min_rate_c_per_min(z));
            z->pid_duty = duty; /* round 7: the PID's own duty kept beside the forced one, as the executor does */
            if (g_sfe_probe[i]) duty = 1.0f; /* G1QUICK-M4: the probe override, after the PID (which keeps its own state), before the limiters below */

            if (adapt_on && (S->cfg.adapt.flags & SFE_AD_RATE)) duty = fminf(duty, S->ad[i].clamp);
            if (adapt_on && (S->cfg.adapt.flags & SFE_AD_COLD_CAP) && S->ad[i].k_est <= 0.0f) {
                duty = S->ad[i].use_bp ? boot_pi_cap_duty(&S->ad[i].bp, duty) : fminf(duty, S->cfg.adapt.cold_cap);
                if (duty > out->adapt_cold_max_duty) out->adapt_cold_max_duty = duty;
            }
            if (adapt_on && S->ad[i].jump_pending) {
                float j = fabsf(duty - S->ad[i].jump_prev_duty);
                if (j > out->adapt_max_reseed_jump) out->adapt_max_reseed_jump = j;
                S->ad[i].jump_pending = false;
            }
            if (adapt_on && S->ad[i].kick_on) duty = S->cfg.adapt.kick_duty;
            z->duty = duty;
            S->duty_out[i] = duty;
            relay_cmd[i] = heater_output_duty(&S->hs[i], &S->hcfg, duty, dt_ms);
            if (relay_cmd[i] && !S->prev_cmd[i]) { out->relay_cycles++; out->relay_cycles_zone[i]++; }
            S->prev_cmd[i] = relay_cmd[i];
        }
        if (S->cfg.pause_t1_s > S->cfg.pause_t0_s && wall_s >= S->cfg.pause_t0_s && wall_s < S->cfg.pause_t1_s) /* tube study: a pause sweeps every relay off */
            for (int i = 0; i < NZ; i++) relay_cmd[i] = false, S->duty_out[i] = 0.0f;
        if (infeasible_this_tick) out->infeasible_ticks++;

        sfe_trace_flush(S); // the previous tick's guard trace, now with the duty computed from its reading

        // Stage 3: relay lag, plant.
        float sim_duty[SFE_MAX_ZONES] = { 0, 0, 0 };
        for (int i = 0; i < NZ; i++) {
            S->relay_state[i] = sim_relay_lag_step(&S->lag[i], relay_cmd[i], S->cfg.relay_lag_s, dt_s);
            sim_duty[i] = S->relay_state[i] ? 1.0f : 0.0f;
            if (S->relay_state[i]) {
                double w = (double)S->cfg.plant.zone[i].plant.heater_power_w;
                if (S->cfg.plant.ok4.on && S->cfg.plant.ok4.one_zone) { /* ONEZ-PLANT: the one relay drives all three element groups, the energy is the sum of their shares */
                    w = 0.0;
                    for (int q = 0; q < 3; q++) w += (double)S->cfg.plant.zone[i].plant.heater_power_w * S->cfg.plant.ok4.one_zone_share[q];
                }
                out->energy_kwh += w * (double)dt_s / 3.6e6;
            }
        }
        sim_kiln_step(&S->sim, &S->pcfg, sim_duty, dt_s);

        // Stage 4: readings (quantised) and every metric, all on the readings.
        float rmax = -1.0e9f, rmin = 1.0e9f;
        bool all_at_peak = true;
        float qh[SFE_MAX_ZONES] = { 0, 0, 0 };
        for (int i = 0; i < NZ; i++) {
            float q = sim_max31856_quantize_tc(sim_kiln_reading_c(&S->sim, &S->pcfg, i));
            if (S->cfg.reading_hook) q = S->cfg.reading_hook(S->cfg.reading_hook_ctx, i, q, dt_s);
            qh[i] = q;
        }
        if (S->cfg.readings_post) S->cfg.readings_post(S->cfg.readings_post_ctx, qh, NZ, dt_s);
        for (int i = 0; i < NZ; i++) {
            float q = qh[i];
            S->invalid[i] = !isfinite(q);
            if (S->invalid[i]) q = (S->t == 0) ? 0.0f : S->last_reading[i]; // tcdrop: every metric holds the last good value (the controller does not use it)
            float rate_c_per_min = fabsf(q - S->last_reading[i]) / dt_s * 60.0f;
            if (rate_c_per_min > out->max_rate_c_per_min) out->max_rate_c_per_min = rate_c_per_min;
            // S8 as SaftyFW runs it: whole 60 s windows, net rise only, two consecutive over-limit windows trip.
            if (S->t == 0) { S->s8_start[i] = q; S->s8_el[i] = 0.0f; S->s8_streak[i] = 0; }
            else {
                S->s8_el[i] += dt_s;
                if (S->s8_el[i] >= 60.0f) {
                    float w = (q - S->s8_start[i]) / (S->s8_el[i] / 60.0f);
                    if (w > out->s8_window_max_c_per_min) out->s8_window_max_c_per_min = w;
                    if (w > SFE_S8_LIMIT_C_PER_MIN) { if (++S->s8_streak[i] >= 2) { out->s8_trips++; S->s8_streak[i] = 0; } }
                    else S->s8_streak[i] = 0;
                    S->s8_start[i] = q; S->s8_el[i] = 0.0f;
                }
            }
            S->last_reading[i] = q;
            {   // the controller's reading: the configured sheath lag compensation (tau 0 = exact passthrough), as profile_executor.c does per tick
                bool rst = false;
                S->ctl_reading[i] = tc_lag_comp_step(&S->tcl[i], S->cfg.tc_cfg_tau_s, q, !S->invalid[i], dt_s, &rst);
                if (rst) s_exec.zones[i].pid_sensor_outage = true;
            }
            const float qi = S->cfg.tc_ident_legacy ? S->ctl_reading[i] : q; // what identification sees (A1: the measured reading unless legacy)
            float err = q - sp;
            if (err < -10.0f) { if (S->duty_out[i] >= 0.98f) S->lag_pow_s[i] += dt_s; else S->lag_gain_s[i] += dt_s; }
            if (q > out->max_reading_c[i] || S->t == 0) out->max_reading_c[i] = q;
            if (err > out->max_over_setpoint_c) out->max_over_setpoint_c = err;
            if (-err > out->max_under_setpoint_c) out->max_under_setpoint_c = -err;
            if (in_ramp) {
                if (fabsf(err) > out->ramp_max_err_c[i]) out->ramp_max_err_c[i] = fabsf(err);
                S->ramp_sumsq[i] += (double)err * (double)err;
            }
            if (sp < 150.0f && err > out->low_t_overshoot_c[i]) out->low_t_overshoot_c[i] = err;
            if (q > rmax) rmax = q;
            if (q < rmin) rmin = q;
            S->ema_read[i] += ema_a * (q - S->ema_read[i]);
            S->ema_err[i] += ema_a * (err - S->ema_err[i]);
            if (S->ema_err[i] > out->max_over_smoothed_c) out->max_over_smoothed_c = S->ema_err[i];
            if (-S->ema_err[i] > out->max_under_smoothed_c) out->max_under_smoothed_c = -S->ema_err[i];
            if (fabsf(S->ema_read[i] - out->peak_target_c) > SFE_SETTLE_BAND_C) all_at_peak = false;
            if (!P->ramp) {
                float tin = tt - S->hold_start_s;
                if (tin < fminf(S->hold_len_s, 1200.0f) && err > S->hold_entry_max[i]) S->hold_entry_max[i] = err;
                if (fabsf(err) > SFE_SETTLE_BAND_C) { S->last_out_s = tt; S->hold_any_out = true; }
            }
            if (adapt_on) {
                adapt_t *a = &S->ad[i];
                a->acc_q += qi; a->acc_u += S->relay_state[i] ? 1.0 : 0.0; a->acc_e += err; a->acc_du += S->duty_out[i]; a->acc_n++;
                if (S->locked_prev && !(S->cfg.adapt.flags & SFE_AD_EST_IN_LOCK)) a->acc_bad = true;
                if (S->cfg.adapt.flags & SFE_AD_RATE) adapt_rate_tick(a, &S->cfg.adapt, qi, dt_s, out);
                if (a->kick_on) adapt_kick_tick(a, &S->cfg.adapt, &s_exec.zones[i], (uint8_t)i, qi, S->relay_state[i], dt_s, wall_s, in_ramp ? P->rate_c_per_s : 0.0f, out);
                if (a->use_bp) adapt_bp_tick(a, &s_exec.zones[i], (uint8_t)i, qi, S->relay_state[i], S->duty_out[i], dt_s, ambient_c, wall_s, out);
                else {
                    boot_pi_resp_tick(&a->resp, qi, S->relay_state[i], dt_s); // E3z: first-response measurement
                    if ((float)a->acc_n * dt_s >= AD_BLK_S) adapt_block_close(a, &S->cfg.adapt, &s_exec.zones[i], (uint8_t)i, ambient_c, wall_s, out);
                }
            }
            firing_score_seg_tick(&S->fseg[i], &S->captured[i], sp, q, S->duty_out[i] >= 0.98f, dt_s);
            S->sp_arr[i] = sp + s_exec.zones[i].lead_backoff_c; /* the guards judge the zone against its own commanded setpoint, as zone_commanded_setpoint_c in profile_executor.c */
        }
        if (in_ramp) S->ramp_n++;
        float spread = rmax - rmin;
        if (NZ > 1) {
            if (in_ramp && spread > out->ramp_spread_max_c) out->ramp_spread_max_c = spread;
            if (!P->ramp && (tt - S->hold_start_s) >= 0.5f * S->hold_len_s && spread > out->hold_spread_max_c) out->hold_spread_max_c = spread;
        }
        if (!P->ramp) {
            S->outside_at_end = false;
            for (int i = 0; i < NZ; i++) if (fabsf(S->last_reading[i] - sp) > SFE_SETTLE_BAND_C) S->outside_at_end = true;
        }
        if (all_at_peak && !out->reached_peak) { out->reached_peak = true; out->time_to_peak_s = wall_s; }

        // Trace of the run so far (appended before the checkpoint check so the hook sees this tick too).
        S->tr_t[S->t] = wall_s; S->tr_sp[S->t] = sp;
        for (int i = 0; i < SFE_MAX_ZONES; i++) { S->tr_rd[i][S->t] = (i < NZ) ? (S->cfg.tc_ident_legacy ? S->ctl_reading[i] : S->last_reading[i]) : 0.0f; S->tr_du[i][S->t] = (i < NZ) ? S->duty_out[i] : 0.0f; }

        // Checkpoint gain switch, SFE_CP_ON_REACH: the first tick the mean reading reaches T_cp.
        if (S->cfg.cp.enabled && !S->cp_done && S->cfg.cp.trigger == SFE_CP_ON_REACH) {
            float mean = 0.0f;
            for (int i = 0; i < NZ; i++) mean += S->last_reading[i];
            mean /= (float)NZ;
            if (mean >= S->cfg.cp.t_cp_c) {
                S->cp_done = true;
                sfe_trace_view_t view = { .n = S->t + 1, .t_s = S->tr_t, .setpoint_c = S->tr_sp, .hold_begin = -1 };
                for (int i = 0; i < SFE_MAX_ZONES; i++) { view.reading_c[i] = S->tr_rd[i]; view.duty[i] = S->tr_du[i]; }
                cp_apply(&S->cfg, out, NZ, wall_s, sp, S->last_reading, &view);
            }
        }

        // ---- ramp_assist: the executor's per-tick lock / lag / stretch / arrival decisions, through the real functions ----
        bool ra_advance = true;          // schedule advances at the commanded rate this tick
        bool ra_stretched = false;
        float ra_srate = 0.0f;
        if (ra) {
            const float band = (S->cfg.ramp_lock_band_c > 0.0f) ? S->cfg.ramp_lock_band_c : PROFILE_EXECUTOR_RAMP_LOCK_BAND_C;
            uint8_t lagging = 0;
            for (int i = 0; i < NZ; i++) {
                s_exec.zones[i].actual_c = S->ctl_reading[i]; s_exec.zones[i].actual_cal_c = S->last_reading[i]; // this tick's reading (profile_executor.c reads before the lock/lag update)
                s_exec.zones[i].duty = S->duty_out[i];
                s_exec.zones[i].trim_applied_c = S->cfg.zone_trim_c[i];
                if (s_exec.zones[i].rt_active) continue; // tcdrop: ride-through zone (ridethru_filter_lock): its dead reading holds nothing
                if (S->gate_lock[i] || (S->cfg.ramp_lock_band_c > 0.0f && (sp - S->ctl_reading[i]) > band)) lagging |= (uint8_t)(1u << i);
            }
            bool lock_ok = (lagging == 0);
            if (S->wzr_on) { /* WP-WZ weak-zone release: the real weak_release_exec_tick() on this tick's lock result (profile_executor.c calls it right after the lock loop) */
                bool sok[MAX31856_CHANNEL_COUNT];
                for (int i = 0; i < MAX31856_CHANNEL_COUNT; i++) sok[i] = true;
                for (int i = 0; i < NZ; i++) heatwork_accumulate(&s_exec.zones[i].hw, S->last_reading[i], true, dt_s, true);
                { static int nm = -1; float sv[SFE_MAX_ZONES]; if (nm < 0) nm = getenv("KILN_WT_NOMODEL") ? 1 : 0; /* diagnostic: the end rule sees no stored model (default cool-down tau) */
                  if (nm) for (int i = 0; i < NZ; i++) { sv[i] = s_exec.zones[i].ff_tau_s; s_exec.zones[i].ff_tau_s = 0.0f; }
                  weak_release_exec_tick(&s_exec, sok, &lock_ok, &lagging, true, ramp_assist_cfg_stretch_max_pct(), dt_s);
                  if (nm) for (int i = 0; i < NZ; i++) s_exec.zones[i].ff_tau_s = sv[i]; }
                weak_release_lead_tick(&s_exec, sok, dt_s); /* profile_executor.c: right after weak_release_exec_tick */
                { static uint8_t pm = 0; static double lt = 1.0e18; const double tn = (double)S->t * dt_s; if (tn < lt) { g_sfe_fin_n = 0; g_sfe_wzr_engagements = 0; pm = 0; } lt = tn; /* engagement count: zones newly held back by the lead back-off */
                  unsigned nb2 = (unsigned)(s_exec.wzr_backoff_mask & (uint8_t)~pm); while (nb2) { g_sfe_wzr_engagements++; nb2 &= nb2 - 1u; } pm = s_exec.wzr_backoff_mask; }
                { static int nb = -1; if (nb < 0) nb = getenv("KILN_WT_NOBACKOFF") ? 1 : 0; if (nb) for (int i = 0; i < NZ; i++) s_exec.zones[i].lead_backoff_c = 0.0f; } /* diagnostic: the end rule without the back-off */
                { static double t0 = -2.0, t1 = -2.0; if (t0 < -1.0) { t0 = getenv("KILN_WT_TR0") ? atof(getenv("KILN_WT_TR0")) : -1.0; t1 = getenv("KILN_WT_TR1") ? atof(getenv("KILN_WT_TR1")) : -1.0; }
                  const double tn = (double)S->t * dt_s; if (t0 >= 0.0 && tn >= t0 && tn <= t1 && ((S->t % 60) == 0)) printf("TR t %.0f sp %.1f rd %.1f/%.1f/%.1f boff %.1f/%.1f/%.1f lag %x lock %d cand %x held %.0f rel %x\n", tn, (double)sp, (double)S->ctl_reading[0], (double)S->ctl_reading[1], (double)S->ctl_reading[2], (double)s_exec.zones[0].lead_backoff_c, (double)s_exec.zones[1].lead_backoff_c, (double)s_exec.zones[2].lead_backoff_c, (unsigned)lagging, lock_ok ? 1 : 0, (unsigned)s_exec.wzr_cand, (double)s_exec.wzr.held_s, (unsigned)s_exec.wzr.rel_mask); }
                if (s_exec.wzr_finish_req) { /* the heating ends (the executor finishes the dwell and goes on): the schedule ends here; wzr_finish_off lets a harness prototype supply its own end */
                    { double mn = 1.0e9; for (int i = 0; i < NZ; i++) if (S->last_reading[i] < mn) mn = S->last_reading[i]; g_sfe_fin_n++; g_sfe_fin_target_c = (double)s_exec.target_c; g_sfe_fin_minrd_c = mn; g_sfe_fin_sp_c = (double)sp; }
                    s_exec.wzr_finish_req = false;
                    s_exec.at_end_hold_req = false;
                    if (getenv("KILN_WT_DBG")) printf("WZRFIN t %.0f s seg %d sp %.1f dwelling %d reason %d E %.3f S %.3f held %.0f\n", (double)S->t * dt_s, (int)s_exec.segment_index, (double)sp, s_exec.dwelling ? 1 : 0, (int)s_exec.wzr.reason, (double)s_exec.wzr.rel_e, (double)s_exec.wzr.rel_s, (double)s_exec.wzr.rel_held_s);
                    if (S->cfg.wzr_finish_mode == 0 && sfe_jump_to_cool(S, p)) { S->wzr_fin2 = true; S->wzr_fin_t_s = (float)S->t * dt_s; s_probe_fin = true; s_probe_fin_t_s = S->wzr_fin_t_s; sfe_note_fin_coast(NZ); }
                    else if (S->cfg.wzr_finish_mode == 0) { S->wzr_fin = true; S->wzr_fin_t_s = (float)S->t * dt_s; s_probe_fin = true; s_probe_fin_t_s = S->wzr_fin_t_s; sfe_note_fin_coast(NZ); }
                    for (int i = 0; i < NZ; i++) s_exec.zones[i].lead_backoff_c = 0.0f;
                }
                { static int tr = -1; if (tr < 0) tr = getenv("KILN_WT_TRACE") ? atoi(getenv("KILN_WT_TRACE")) : 0; if (tr && (S->t % (tr == 2 ? 60 : 600)) == 0 && (tr != 2 || (double)S->t * dt_s > 33.0 * 3600.0)) { float e_est, s_est, f_g, f_w; sfe_probe_wzr_es(&e_est, &s_est, &f_g, &f_w); printf("    TR [firing %d guard %d lpc %.3f fplan %.4g] rel=%d t=%.2fh cand=%d held=%.0f E(nocoast)=%+.2f S=%+.2f dwelling=%d lockheld=%d rd %.0f %.0f %.0f\n", (int)s_exec.wzr_cones.set.firing, (int)s_exec.wzr_cones.set.guard, s_exec.wzr_cones.ln_per_cone, s_exec.wzr_cones.f_plan, (int)s_exec.wzr.rel_mask, (double)S->t * dt_s / 3600.0, (int)s_exec.wzr_cand, (double)s_exec.wzr.held_s, (double)e_est, (double)s_est, (int)s_exec.dwelling, (int)s_exec.ramp_lock_held, (double)s_exec.zones[0].actual_c, (double)s_exec.zones[1].actual_c, (double)s_exec.zones[2].actual_c); } }
                if (S->cfg.wzr_finish_mode == 2 && !S->wzr_fin && s_exec.wzr_cand != 0 && (S->t % 60) == 59) { /* the phase 1 zero-excess variant */
                    float e_est, s_est, f_g, f_w;
                    sfe_probe_wzr_es(&e_est, &s_est, &f_g, &f_w);
                    if (isfinite(e_est) && e_est - WZR_COAST_CONE >= 0.0f) { S->wzr_fin = true; S->wzr_fin_t_s = (float)S->t * dt_s; s_probe_fin = true; s_probe_fin_t_s = S->wzr_fin_t_s; sfe_note_fin_coast(NZ); }
                }
            }
            for (int i = 0; i < NZ; i++) {
                ramp_assist_zone_lag_tick_ex(&s_exec.zones[i], (lagging & (1u << i)) != 0, dt_s, true);
                arrival_settle_tick(&s_exec.zones[i], s_exec.zones[i].actual_c, s_exec.zones[i].duty, dt_s);
            }
            s_exec.ramp_lock_held = !lock_ok;
            s_exec.ramp_lock_lagging_mask = lagging;
            s_exec.target_c = sp;
            if (S->cfg.cool_hold_wait) {
                if (in_ramp) { s_exec.dwell_arrived_hot = false; S->cool_dwell_seen = false; }
                else if (!S->cool_dwell_seen) { S->cool_dwell_seen = true; s_exec.hot_ref_c = NAN; s_exec.hot_win_s = 0.0f; for (int i = 0; i < NZ; i++) { s_exec.zones[i].actual_valid = true; s_exec.zones[i].tc_lag_corr_c = S->ctl_reading[i] - S->last_reading[i]; } s_exec.dwell_arrived_hot = ramp_assist_zones_above_band(&s_exec); }
            }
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
                        if ((lagging & (1u << i)) && S->ctl_reading[i] < minr) minr = S->ctl_reading[i];
                    }
                    const float cap = ramp_assist_stretch_cap_c(lagging, (uint8_t)((1u << NZ) - 1u), (uint8_t)NZ, S->ctl_reading, cfg0, bnd, off0);
                    const float nt = ramp_assist_stretch_target_c(sp, dirn, r, fabsf(P->rate_c_per_s), dt_s, cap);
                    ra_srate = fabsf(nt - sp) / dt_s; /* effective advance (clamped, capped) */
                    out->stretch_adv_c += fabsf(nt - sp);
                    if (sp - minr > out->stretch_max_gap_c) out->stretch_max_gap_c = sp - minr;
                }
            }
            if (!in_ramp && lock_ok) arrival_wait = arrival_gate_tick(&s_exec, true, ramp_assist_cfg_stretch_max_pct(), dt_s);
            ramp_assist_stretch_tick(&s_exec, s_exec.segment_index, true, in_ramp, !lock_ok, dt_s);
            { static int dbg = -1; if (dbg < 0) dbg = getenv("KILN_C6_DBG") ? atoi(getenv("KILN_C6_DBG")) : 0; /* c6slow: gate state per tick near the end (env-gated, default off) */
              if (dbg && (!in_ramp || (S->t % 300) == 0 || (dbg > 1 && (double)S->t >= c6_t0() && (double)S->t <= c6_t1() && (S->t % 30) == 0)) && sp > 1100.0f) {
                  const float bud = arrival_budget_s(arrival_planned_lower_bound_s(s_exec.profile.segments, s_exec.profile.segment_count, s_exec.run_start_c), ramp_assist_cfg_stretch_max_pct());
                  bool zok[3] = {false, false, false}, zin[3] = {false, false, false}; float gap[3] = {0, 0, 0};
                  for (int i = 0; i < NZ && i < 3; i++) zin[i] = arrival_gate_zone(&s_exec, (uint8_t)i, s_exec.profile.segments[s_exec.segment_index].target_c, &zok[i], &gap[i]);
                  printf("C6DBG t %.0f seg %d in_ramp %d lock_ok %d lag %x sp %.1f rd %.1f/%.1f/%.1f duty %.2f/%.2f/%.2f strch %d srate %.4f gate: wait %d arrival_wait_s %.0f stretch_total_s %.0f budget %.0f in/ok/gap z0 %d/%d/%.1f z1 %d/%d/%.1f z2 %d/%d/%.1f stalled %d/%d/%d\n",
                         (double)S->t * (double)dt_s, (int)s_exec.segment_index, in_ramp ? 1 : 0, lock_ok ? 1 : 0, (unsigned)lagging, (double)sp, (double)S->ctl_reading[0], (double)S->ctl_reading[1], (double)S->ctl_reading[2],
                         (double)S->duty_out[0], (double)S->duty_out[1], (double)S->duty_out[2], ra_stretched ? 1 : 0, (double)ra_srate, arrival_wait ? 1 : 0, (double)s_exec.arrival_wait_s, (double)s_exec.stretch_total_s, (double)bud,
                         zin[0], zok[0], (double)gap[0], zin[1], zok[1], (double)gap[1], zin[2], zok[2], (double)gap[2], s_exec.zones[0].settle_stalled, s_exec.zones[1].settle_stalled, s_exec.zones[2].settle_stalled);
              } }
            if (in_ramp) { s_exec.hold_clock_started = false; s_exec.hh_arrived = false; s_exec.hh_wall_s = 0.0f; } /* dwell entry clears the latches, as the executor */
            const bool timer_wait = (in_ramp || !lock_ok) ? arrival_wait : hold_clock_wait_tick(&s_exec, arrival_wait); /* arrival_wait stays the all-zones answer for the guards below */
            ra_advance = lock_ok && !timer_wait;
            /* peakfix part H (mirrors profile_executor.c): the hold at the profile's highest target ends when the coldest driving zone has 0.98 of the plan's heat work to the end of the
             * hold. The heat work is integrated only on a wzr_on session (the weak-zone release block above); the time end stays the upper bound. The schedule jumps to the end of the hold. */
            if (S->wzr_on && !in_ramp && lock_ok && !S->cfg.peak_heat_end_off && exec_hold_heat_tick(&s_exec, dt_s)) {
                if (S->sched_s < (double)P->t_end) S->sched_s = (double)P->t_end;
                S->hold_heat_ended = true;
            }
            if (S->cfg.cool_hold_wait && !in_ramp) {
                for (int i = 0; i < NZ; i++) s_exec.zones[i].tc_lag_corr_c = S->ctl_reading[i] - S->last_reading[i];
                /* the bound reads guard 4's own per-zone state: run the real guard on the raw reading (guard 3 inert, only guard 4 matters here) */
                {
                    static thermal_guard_state_t gstate[SFE_MAX_ZONES];
                    static thermal_guard_cfg_t gcfg;
                    static bool ginit = false;
                    if (!S->cool_guard_live) {
                        S->cool_guard_live = true;
                        memset(&gcfg, 0, sizeof(gcfg));
                        gcfg.max_temp_c = 1400.0f; gcfg.min_temp_c = -20.0f; gcfg.sanity_rate_c_per_min = 1e9f;
                        gcfg.runaway_margin_c = 1e9f; gcfg.runaway_rate_c_per_min = 1e9f;
                        for (int i = 0; i < SFE_MAX_ZONES; i++) thermal_guard_reset(&gstate[i]);
                        ginit = true;
                    }
                    (void)ginit;
                    for (int i = 0; i < NZ; i++) {
                        thermal_guard_input_t gin;
                        memset(&gin, 0, sizeof(gin));
                        gin.sensor_ok = true; gin.dt_s = dt_s; gin.measurement_c = S->last_reading[i]; gin.setpoint_c = sp;
                        gin.commanded_duty = S->duty_out[i];
                        gin.natural_cool_rate_c_per_min = thermal_guard_natural_cool_rate(S->last_reading[i], s_exec.ambient_c > 0.0f ? s_exec.ambient_c : 20.0f, 0.0f);
                        (void)thermal_guard_tick(&gstate[i], &gcfg, &gin);
                        s_exec.zones[i].guard_state = gstate[i];
                    }
                }
                if (ramp_assist_dwell_too_hot_tick(&s_exec, dt_s)) { ra_advance = false; out->cool_wait_s += dt_s; }
            }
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
                g_tick_info.g1_defer[i] = arrival_g1_defer_tick(&s_exec.zones[i], arrival_wait, dt_s) || weak_release_g1_defer_tick(&s_exec, (uint8_t)i, dt_s); /* as the executor's guard input */
                g_tick_info.finish_short[i] = zr->finish_short && zr->finish_short_seg == s_exec.segment_index;
                g_tick_info.g4_no_relief[i] = exec_g4_no_relief(!in_ramp, s_exec.ramp_lock_lagging_mask, (uint8_t)i, arrival_wait); /* as the executor's guard input */
                g_tick_info.pid_frozen[i] = zr->pid_state.freeze_latched;
                { exec_guard_wire_t gw; exec_guard_wire(&s_exec, (uint8_t)i, true, arrival_wait, ra_stretched, band, S->ctl_reading[i], S->last_reading[i], &gw); g_tick_info.drift_below_c[i] = gw.drift_below_c; }
            }
        }

        g_tick_info.meas_valid = true;
        for (int i = 0; i < SFE_MAX_ZONES; i++) {
            g_tick_info.meas_invalid[i] = (i < NZ) && S->invalid[i];
            g_tick_info.meas_c[i] = (i < NZ) ? (S->invalid[i] ? NAN : S->last_reading[i]) : 0.0f;
            g_tick_info.lead_c[i] = (i < NZ) ? (S->invalid[i] ? 0.0f : S->ctl_reading[i] - S->last_reading[i]) : 0.0f;
        }
        if (S->cfg.trace) {
            if (!sfe_new_order(S)) S->cfg.trace(S->cfg.trace_ctx, wall_s, S->sp_arr, S->cfg.tc_ident_legacy ? S->ctl_reading : S->last_reading, S->duty_out, S->relay_state);
            else {
                S->trace_pend = true;
                S->trace_pend_t = wall_s;
                memcpy(S->trace_pend_sp, S->sp_arr, sizeof(S->trace_pend_sp));
                memcpy(S->trace_pend_rd, S->cfg.tc_ident_legacy ? S->ctl_reading : S->last_reading, sizeof(S->trace_pend_rd));
                memcpy(S->trace_pend_relay, S->relay_state, sizeof(S->trace_pend_relay));
            }
        }

        if (ra) {
            // advance the schedule clock: commanded rate when the lock is clear and no arrival wait, the stretch rate while stretched
            // (ra_srate is the effective advance: clamped to the commanded rate and gap-capped, as profile_executor.c), frozen otherwise.
            S->locked_prev = !ra_advance && in_ramp;
            S->stretched_prev = ra_stretched;
            S->stretch_rate_prev = ra_stretched ? ra_srate : 0.0f;
            if (S->cool_phase == p && S->cool_hold_s > 0.0f) S->cool_hold_s -= dt_s; /* the IO dwell holds the lowered target */
            else if (ra_advance) S->sched_s += (double)dt_s;
            else if (ra_stretched && P->rate_c_per_s != 0.0f) S->sched_s += (double)dt_s * (double)(ra_srate / fabsf(P->rate_c_per_s));
            S->t++;
            return true;
        }

        // Ramp lock (profile_executor.c, ONE-SIDED): while any zone reads more than the band BELOW the setpoint,
        // the schedule does not advance this tick (the setpoint holds). The firmware also freezes a DWELL under the lock (unconditional,
        // independent of ramp_assist); that is modelled only when cfg.dwell_lock is set (S3 pins stay freeze-only on ramps).
        bool locked = false;
        if ((in_ramp || S->cfg.dwell_lock) && S->cfg.ramp_lock_band_c > 0.0f) {
            for (int i = 0; i < NZ; i++) if (!s_exec.zones[i].rt_active && (S->gate_lock[i] || (sp - S->last_reading[i]) > S->cfg.ramp_lock_band_c)) locked = true;
        }
        S->locked_prev = locked && in_ramp;
        if (locked) { if (in_ramp) out->ramp_lock_s += dt_s; else out->dwell_lock_s += dt_s; } else S->sched_ticks++;
        S->t++;
        return true;
    }
}

static float session_sched_time(const sfe_session_t *S) { return S->ra ? (float)S->sched_s : (float)S->sched_ticks * S->dt_s; }

// Index of the phase holding schedule time tt (the step loop's own search).
static int session_phase_at(const sfe_session_t *S, float tt)
{
    int p = S->nph - 1;
    for (int k = 0; k < S->nph; k++) if (tt < S->ph[k].t_end) { p = k; break; }
    return p;
}

static float session_setpoint(const sfe_session_t *S, float tt)
{
    const phase_t *P = &S->ph[session_phase_at(S, tt)];
    return (P->ramp && tt < P->t_end) ? (P->sp0 + P->rate_c_per_s * (tt - P->t_start)) : P->target;
}

#define SFE_OPEN_HOLD_S 1.0e30f /* t_end of an open-ended hold */

static long session_max_ticks_for(const sfe_session_t *S, long total)
{
    return (S->cfg.ramp_lock_band_c > 0.0f) ? 3 * total + 1000 : total;
}

// Makes the trace hold at least `ticks` + 2 samples (about 1.5x steps), before anything is committed.
static bool session_trace_reserve(sfe_session_t *S, long ticks)
{
    const size_t want = (size_t)ticks + 2;
    if (want <= S->tr_cap) return true;
    const size_t grown = S->tr_cap + S->tr_cap / 2;
    return session_trace_grow(S, want > grown ? want : grown);
}

// Rebuilds phases k >= from sequentially from t_cursor / sp; a ramp uses rate_c_per_hr (> 0) or, if 0, its own rate.
static void session_rebuild(sfe_session_t *S, int from, float t_cursor, float sp, float rate_c_per_hr)
{
    for (int k = from; k < S->nph; k++) {
        phase_t *Q = &S->ph[k];
        if (Q->ramp) {
            const float r = (rate_c_per_hr > 0.0f) ? rate_c_per_hr / 3600.0f : fabsf(Q->rate_c_per_s);
            const float rate = (Q->target < sp) ? -r : r;
            const float dur = (Q->target - sp) / rate;
            Q->sp0 = sp; Q->rate_c_per_s = rate; Q->t_start = t_cursor; Q->t_end = t_cursor + (dur > 0.0f ? dur : 0.0f);
            if (S->ra && rate_c_per_hr > 0.0f) s_exec.profile.segments[Q->seg].ramp_c_per_hr = rate_c_per_hr;
        } else {
            Q->t_start = t_cursor; Q->t_end = t_cursor + S->hold_len_ph[k];
        }
        t_cursor = Q->t_end;
        sp = Q->target;
    }
    S->total_sched = (long)(t_cursor / S->dt_s);
}

bool sfe_hold_now(sfe_session_t *S, float t_c, float hold_s, const float *seed_u)
{
    if (S == NULL || S->done || session_at_end(S)) return false;
    const float tt = session_sched_time(S);
    const int p = session_phase_at(S, tt);
    if (p + 2 > (int)PROFILE_MAX_SEGMENTS) return false;
    const bool open = !(hold_s > 0.0f);
    long total = LONG_MAX / 4;
    if (!open) {
        total = (long)((tt + hold_s) / S->dt_s);
        if (!session_trace_reserve(S, session_max_ticks_for(S, total))) return false; // grow first, then commit
    }
    const float seg_target = isfinite(t_c) ? t_c : session_setpoint(S, tt);
    const int seg = S->ph[p].seg;
    // The current phase ends here (the next tick moves to the hold); everything after it is dropped.
    S->ph[p].t_end = tt;
    S->ph[p + 1] = (phase_t){ .t_start = tt, .t_end = open ? SFE_OPEN_HOLD_S : tt + hold_s, .ramp = false, .rate_c_per_s = 0.0f,
                              .sp0 = seg_target, .target = seg_target, .seg = seg };
    S->hold_len_ph[p + 1] = open ? SFE_OPEN_HOLD_S : hold_s;
    S->nph = p + 2;
    S->open_hold = open;
    S->total_sched = total;
    { const long mt = open ? total : session_max_ticks_for(S, total); if (mt > S->max_ticks || open) S->max_ticks = mt; }
    S->seed_ph = -1;
    if (seed_u != NULL) { for (int i = 0; i < S->NZ; i++) S->seed_u[i] = seed_u[i]; S->seed_ph = p + 1; }
    if (S->ra) { // the executor's real segment table: the current segment becomes the hold at t_c
        s_exec.profile.segment_count = (uint8_t)(seg + 1);
        s_exec.profile.segments[seg].target_c = seg_target;
        s_exec.profile.segments[seg].dwell_min = open ? 1000000u : (uint32_t)(hold_s / 60.0f + 0.5f);
    }
    return true;
}

bool sfe_end_hold(sfe_session_t *S)
{
    if (S == NULL || S->done || session_at_end(S)) return false;
    const float tt = session_sched_time(S);
    const int p = session_phase_at(S, tt);
    if (S->ph[p].ramp) return false;
    S->ph[p].t_end = tt;
    S->hold_len_ph[p] = tt - S->ph[p].t_start;
    S->open_hold = false;
    session_rebuild(S, p + 1, tt, S->ph[p].target, 0.0f); // later phases follow at once, each ramp at its own rate
    S->max_ticks = session_max_ticks_for(S, S->total_sched);
    if (S->ra) s_exec.profile.segments[S->ph[p].seg].dwell_min = (uint32_t)((tt - S->ph[p].t_start) / 60.0f + 0.5f);
    return true;
}

bool sfe_in_dwell(const sfe_session_t *S)
{
    if (S == NULL || S->done || session_at_end((sfe_session_t *)S)) return false;
    return !S->ph[session_phase_at((sfe_session_t *)S, session_sched_time((sfe_session_t *)S))].ramp;
}

bool sfe_set_rate(sfe_session_t *S, float rate_c_per_hr)
{
    if (S == NULL || S->done || session_at_end(S) || !(rate_c_per_hr > 0.0f)) return false;
    const float tt = session_sched_time(S);
    const int p = session_phase_at(S, tt);
    const float sp = session_setpoint(S, tt);
    const bool in_ramp = S->ph[p].ramp;
    if (!S->open_hold) {
        // Schedule length at the new rate, computed first so the trace can grow before anything is committed.
        float c = in_ramp ? tt : S->ph[p].t_end, spx = in_ramp ? sp : S->ph[p].target;
        for (int k = in_ramp ? p : p + 1; k < S->nph; k++) {
            const phase_t *Q = &S->ph[k];
            if (Q->ramp) c += fabsf(Q->target - spx) / (rate_c_per_hr / 3600.0f);
            else c += S->hold_len_ph[k];
            spx = Q->target;
        }
        if (!session_trace_reserve(S, session_max_ticks_for(S, (long)(c / S->dt_s)))) return false;
    }
    if (in_ramp) session_rebuild(S, p, tt, sp, rate_c_per_hr);                                       // restarts from the present setpoint
    else session_rebuild(S, p + 1, S->ph[p].t_end, S->ph[p].target, rate_c_per_hr);                   // the current hold keeps its end
    if (S->open_hold) S->total_sched = LONG_MAX / 4;
    else { const long mt = session_max_ticks_for(S, S->total_sched); if (mt > S->max_ticks) S->max_ticks = mt; }
    return true;
}

/* E3o: copies the session's plant out (the hand-over gap: the real engine drives the relays itself). */
bool sfe_plant_copy(const sfe_session_t *S, sim_kiln_state_t *st, sim_kiln_cfg_t *cfg)
{
    if (!S || !st || !cfg) return false;
    *st = S->sim;
    *cfg = S->pcfg;
    return true;
}

sim_kiln_state_t *sfe_plant_state(sfe_session_t *S) { return S ? &S->sim : NULL; }
sim_kiln_cfg_t *sfe_plant_cfg(sfe_session_t *S) { return S ? &S->pcfg : NULL; }

/* E3d study hook: a zone's element delivers `fraction` of its power from now on (0 = dead element). Between ticks. */
bool sfe_inject_element_weak(sfe_session_t *S, int zone, float fraction)
{
    if (!S || zone < 0 || zone >= S->NZ) return false;
    sim_kiln_inject_element_weak(&S->sim, &S->pcfg, zone, fraction);
    return true;
}

/* E3r: the true element temperature of a zone of the open session (ground truth). NaN when there is none. */
float sfe_zone_element_c(const sfe_session_t *S, int zone)
{
    return (S && zone >= 0 && zone < S->NZ) ? sim_kiln_element_c(&S->sim, zone) : NAN;
}

/* E3r study hook: the zone's thermocouple comes out of the kiln body (reads far under the zone, element and plant untouched). Between ticks. */
bool sfe_inject_tc_detached(sfe_session_t *S, int zone, float coupling)
{
    if (!S || zone < 0 || zone >= S->NZ) return false;
    if (zone < SIM_KILN_MAX_ZONES) S->sim.tc_coupling[zone] = coupling;
    sim_kiln_inject_fault(&S->sim, &S->pcfg, zone, SIM_ZONE_FAULT_TC_DETACHED);
    return true;
}

/* E3d study hook: zone's integral time becomes ti_s from now on (ki = kp / ti_s); the integral is rescaled so the I term does not step. Between ticks. */
bool sfe_set_zone_ti(sfe_session_t *S, int zone, float ti_s)
{
    if (!S || zone < 0 || zone >= S->NZ || !(ti_s > 0.0f)) return false;
    zone_runtime_t *z = &s_exec.zones[zone];
    if (!(z->pid_cfg.kp > 0.0f) || !(z->pid_cfg.ki > 0.0f)) return false;
    float ki_new = z->pid_cfg.kp / ti_s;
    z->pid_state.integral *= z->pid_cfg.ki / ki_new;
    z->pid_cfg.ki = ki_new;
    return true;
}

bool sfe_close(sfe_session_t *S)
{
    if (S == NULL) return false;
    sfe_result_t *out = S->out;
    const int NZ = S->NZ;
    const float dt_s = S->dt_s;
    const float ambient_c = S->ambient_c; (void)ambient_c;
    const bool adapt_on = S->adapt_on;
    const int cur_phase = S->cur_phase;
    sfe_trace_flush(S); // the last tick's trace (its duty is the one the last PID computed)
    session_free_trace(S);
    out->ticks = S->t;
    out->total_s = (float)S->t * dt_s;
    out->timed_out = S->timed_out;

    // close the final segment and hold
    if (S->fseg_open) for (int i = 0; i < NZ; i++) firing_score_set_finish_segment(&out->score, &S->fseg[i]);
    if (cur_phase >= 0 && !S->ph[cur_phase].ramp) {
        for (int i = 0; i < NZ; i++) {
            if (S->hold_entry_max[i] > out->entry_overshoot_c[i]) out->entry_overshoot_c[i] = S->hold_entry_max[i];
            out->final_entry_overshoot_c[i] = S->hold_entry_max[i];
        }
        out->settle_s = S->hold_any_out ? (S->outside_at_end ? -1.0f : (S->last_out_s - S->hold_start_s) + dt_s) : 0.0f;
    }
    for (int i = 0; i < NZ; i++) {
        out->dwell_offset_c[i] = s_exec.target_c - S->last_reading[i];
        out->ramp_rms_c[i] = (S->ramp_n > 0) ? (float)sqrt(S->ramp_sumsq[i] / (double)S->ramp_n) : 0.0f;
    }
    for (int i = 0; i < NZ; i++) out->final_smoothed_err_c[i] = S->ema_err[i];
    if (adapt_on) for (int i = 0; i < NZ; i++) { out->adapt_k_est[i] = S->ad[i].k_est; out->adapt_l_meas_s[i] = sfe_l_meas(S, i); out->adapt_kp_final[i] = S->ad[i].kp; out->adapt_ti_final[i] = S->ad[i].ti; }
    for (int i = 0; i < NZ; i++) {
        if (S->lag_gain_s[i] / 60.0f > out->gain_lag_min) out->gain_lag_min = S->lag_gain_s[i] / 60.0f;
        if (S->lag_pow_s[i] / 60.0f > out->power_lag_min) out->power_lag_min = S->lag_pow_s[i] / 60.0f;
    }
    out->plant_substep_capped = S->sim.substep_capped;
    g_cur = NULL;
    free(S);
    return true;
}

bool sfe_run(const sfe_cfg_t *cfg_in, sfe_result_t *out)
{
    sfe_session_t *S = sfe_open(cfg_in, out);
    if (S == NULL) return false;
    while (sfe_step(S)) {}
    return sfe_close(S);
}

/* E3k: the schedule segment index now running (the executor's segment_index) and the bootstrap's k' estimate of a zone
 * (0 = none yet; the executor reports it as kprime_c_per_s, Q17). */
int sfe_cur_seg(const sfe_session_t *S)
{
    if (S == NULL || S->done || S->nph <= 0) return 0;
    return S->ph[session_phase_at((sfe_session_t *)S, session_sched_time((sfe_session_t *)S))].seg;
}
float sfe_l_meas(const sfe_session_t *S, int zone)
{
    if (S == NULL || !S->adapt_on || zone < 0 || zone >= S->NZ) return 0.0f;
    return S->ad[zone].use_bp ? S->ad[zone].bp.resp.l_meas_s : S->ad[zone].resp.l_meas_s;
}
float sfe_kprime(const sfe_session_t *S, int zone)
{
    if (S == NULL || !S->adapt_on || zone < 0 || zone >= S->NZ) return 0.0f;
    return S->ad[zone].k_est;
}

/* ATWIN: the executor's relay_held_off for a zone: a positive duty whose window renders no on-time (guard 3 and guard 7 read it). Valid after sfe_step(). */
bool sfe_zone_held_off(const sfe_session_t *S, int zone) { return S != NULL && zone >= 0 && zone < S->NZ && S->duty_out[zone] > 0.0f && S->hs[zone].on_ms_this_window == 0u; }
float sfe_zone_duty(const sfe_session_t *S, int zone) { return (S != NULL && zone >= 0 && zone < S->NZ) ? S->duty_out[zone] : 0.0f; } /* ATWIN: the duty the zone was commanded this tick (what the executor hands the guards) */
float sfe_probe_ff_hold(int zone) { return s_exec.zones[zone].duty_breakdown.ff_hold; }
float sfe_probe_pid_duty(int zone) { return s_exec.zones[zone].pid_duty; }
bool sfe_probe_held_by_peer(int zone) { return s_exec.ramp_lock_held && !(s_exec.ramp_lock_lagging_mask & (1u << zone)); }
bool sfe_g1q_off(void) { static int v = -1; if (v < 0) v = getenv("KILN_G1Q_OFF") ? 1 : 0; return v != 0; }

void sfe_probe(sfe_probe_t *p)
{
    memset(p, 0, sizeof(*p));
    p->lag_mask = s_exec.ramp_lock_lagging_mask;
    p->wzr_mask = s_exec.wzr.rel_mask;
    p->seg = s_exec.segment_index;
    p->lock_held = s_exec.ramp_lock_held;
    p->gate_waited = s_exec.arrival_gate_waited;
    p->hold_clock_started = s_exec.hold_clock_started;
    p->hold_clock_state = exec_hold_clock_state(&s_exec);
    p->dwell_arrived_hot = s_exec.dwell_arrived_hot;
    p->too_hot = ramp_assist_dwell_too_hot(&s_exec);
    p->arrival_wait_s = s_exec.arrival_wait_s;
    p->stretch_total_s = s_exec.stretch_total_s;
    p->wzr_held_s = s_exec.wzr.held_s;
    p->wzr_reason = (unsigned)s_exec.wzr.reason;
    p->wzr_n_rel = s_exec.wzr.n_rel;
    for (int i = 0; i < SFE_MAX_ZONES && i < MAX31856_CHANNEL_COUNT; i++) p->lag_held_s[i] = s_exec.zones[i].lag_held_s;
    for (int i = 0; i < SFE_MAX_ZONES && i < MAX31856_CHANNEL_COUNT; i++) {
        p->pid_p[i] = s_exec.zones[i].last_pid_terms.p, p->pid_i[i] = s_exec.zones[i].last_pid_terms.i, p->pid_ff[i] = s_exec.zones[i].last_pid_terms.ff;
        p->pid_duty[i] = s_exec.zones[i].pid_duty, p->ff_hold[i] = s_exec.zones[i].duty_breakdown.ff_hold, p->pid_integral[i] = s_exec.zones[i].pid_state.integral, p->pid_ki[i] = s_exec.zones[i].pid_cfg.ki;
    }
    sfe_probe_wzr(p);
}

void sfe_probe_wzr(sfe_probe_t *p)
{
    p->wzr_cones_valid = s_exec.wzr_cones.valid;
    p->wzr_firing_cone = s_exec.wzr_cones.set.firing;
    p->wzr_guard_cone = s_exec.wzr_cones.set.guard;
    p->wzr_glim = s_exec.wzr_cones.glim;
    p->wzr_fin = s_probe_fin;
    p->wzr_fin_t_s = s_probe_fin_t_s;
    memcpy(p->wzr_coast_fc, s_probe_coast, sizeof p->wzr_coast_fc);
    p->wzr_f_plan = (float)s_exec.wzr_cones.f_plan;
    p->wzr_ln_per_cone = (float)s_exec.wzr_cones.ln_per_cone;
}

/* diagnostic re-computation of the executor's E / S (cones, the heating-end rule's inputs) from the zones' current heat work: E = mean of the two hottest
 * zones over the plan, S = the lowest zone's shortfall (assumed lag 6 C, as the executor). f_guard / f_firing_weak report the guard-cone F of the hottest zone and the lowest zone's firing F. */
void sfe_probe_wzr_es(float *e_est, float *s_est, float *f_guard, float *f_firing_weak)
{
    *e_est = *s_est = *f_guard = *f_firing_weak = NAN;
    if (!s_exec.wzr_cones.valid || !(s_exec.wzr_cones.ln_per_cone > 0.0)) return;
    const int firing = s_exec.wzr_cones.set.firing, guard = s_exec.wzr_cones.set.guard;
    double fz[SFE_MAX_ZONES];
    for (int i = 0; i < SFE_MAX_ZONES; i++) {
        double f = s_exec.zones[i].hw.f[firing];
        if (f > 0.0) f = witness_f_at_offset(f, s_exec.zones[i].hw.s[firing], HEATWORK_KINETICS[firing].e_j_mol, WZR_ASSUMED_LAG_C);
        fz[i] = f;
    }
    int hi = 0, lo = 0;
    for (int i = 1; i < SFE_MAX_ZONES; i++) { if (fz[i] > fz[hi]) hi = i; if (fz[i] < fz[lo]) lo = i; }
    const double lead = fz[hi]; /* the hottest zone (the rule's lead) */
    *e_est = (float)(lead > 0.0 ? log(lead / s_exec.wzr_cones.f_plan) / s_exec.wzr_cones.ln_per_cone + WZR_COAST_CONE : -WZR_CONE_CLAMP); /* as wzr_forecast: with the coast allowance */
    *s_est = (float)(fz[lo] > 0.0 ? log(s_exec.wzr_cones.f_plan / fz[lo]) / s_exec.wzr_cones.ln_per_cone : WZR_CONE_CLAMP);
    *f_guard = (float)s_exec.zones[hi].hw.f[guard];
    *f_firing_weak = (float)fz[lo];
}
