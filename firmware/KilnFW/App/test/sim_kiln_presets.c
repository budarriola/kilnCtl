#include "sim_kiln_presets.h"

#include <math.h>
#include <string.h>

#include "sim_measured_zone_constants.h"

/* ---- big-kiln design numbers and where they come from ----
 * ambient 20 C: room temperature.
 * max 1300 C, T_test 1105 C = 85%: plan sec 7.1 / owner decision.
 * hold duty at T_test 0.55: chosen so full power is ~1.8x the hold power; a
 *   150 C/h ramp near 1000 C then needs ~0.8 duty (checked by the
 *   underpowered-top preset's own sizing below), i.e. the base kiln can
 *   stretch but is not saturated.
 * tau ~3 h at T_test: plan sec 7.1 "tau 2-4 h" midpoint (verified by
 *   sim_kiln_linearise in test_sim_kiln.c).
 * sensor: delay 120 s ("L 60-300 s", plan sec 7.1) plus a 60 s TC sheath
 *   lag as the tip node's own tau; bias 5/6 = the "5x closer to the elements"
 *   interpretation already documented in sim_plant.h.
 * internal conductance g_el = 20 x the TOTAL incremental loss at T_test
 *   (independent of the radiation share). Linear loss is mostly wall/soak
 *   side: 30% leaves the element node (g_ea), 70% the soak mass (g_la); the
 *   radiative term acts on the element (hot face). The load node L is the
 *   SOAK mass (refractory + ware), not the ware alone; at a hold it sits
 *   roughly 15-30 C below the reading at T_test: stylised, not measured.
 * capacity split at 1x (empty-ish kiln with its own furniture): element 10%,
 *   refractory/structure 65% (NOT scaled by load_mass_mult), ware+furniture
 *   25% (scaled by load_mass_mult). So "furniture 1.5x" adds 12.5% and "full
 *   3x" adds 50% to total mass (target 30-60% for a full load). The 25% share
 *   is my engineering estimate (shelves + ware roughly a quarter to a third
 *   of the heated mass in a fully loaded studio kiln); not a measurement.
 * total capacity is scaled per preset (one exact pass: tau_dom is linear in
 *   total capacity for a fixed split) so the slowest pole at uniform 55% duty
 *   and load multiplier 1x is BIG_TAU_S = 3 h (plan sec 7.1 "tau 2-4 h"); load presets then grow tau
 *   with their added mass.
 * coupling ratio weak / medium / strong / vstrong = 0.1 / 0.5 / 1.5 / 10: my
 *   choice (S4 must show the verdict is not specific to one value). Adjacent
 *   zones only (0-1, 1-2). Estimate behind vstrong: an open chamber radiating
 *   across ~0.5 m2 of interface at 1100 C (eps ~0.5) exchanges ~150-240 W/K
 *   versus ~7.4 W/K incremental loss per zone, i.e. r ~ 20-30 for fully open;
 *   r = 10 is a conservative "nearly one volume" case where G is near singular.
 * Everything here is a modelling choice, not a measurement. */
#define BIG_AMBIENT_C 20.0f
#define BIG_HOLD_DUTY 0.55
#define BIG_TAU_S 10800.0
#define BIG_SENSOR_DELAY_S 120.0f
#define BIG_SENSOR_TAU_S 60.0f
#define BIG_SENSOR_C_J_PER_C 200.0f
#define BIG_SENSOR_BIAS 0.8333333f
#define BIG_GEL_OVER_GINC 20.0
#define BIG_GEA_OVER_GLIN 0.3
#define BIG_CE_SHARE 0.10
#define BIG_LOAD_FIXED_SHARE 0.65
#define BIG_LOAD_FURN_SHARE 0.25
#define BIG_RAMP_C_PER_H 150.0
#define BIG_RAMP_TEMP_C 1000.0
#define BIG_UNDERPOWER_FACTOR 0.85

void sim_kiln_big_params_default(sim_kiln_big_params_t *p)
{
    memset(p, 0, sizeof(*p));
    p->t_test_c = SIM_KILN_BIG_T_TEST_C;
    p->rad_share = 0.30f;
    p->load_mass_mult = 1.0f;
    p->top_loss_mult = 1.0f;
    for (int i = 0; i < SIM_KILN_MAX_ZONES; i++) {
        p->zone_power_frac[i] = 1.0f;
        p->dead_time_mult[i] = 1.0f;
    }
}

static double rad_k_term(double t_c, double amb_c)
{
    double tk = t_c + 273.15, ak = amb_c + 273.15;
    return tk * tk * tk * tk - ak * ak * ak * ak;
}

/* c_tot_in <= 0: initial one-node guess; else use it as the 1x total capacity. */
static bool build_big(const sim_kiln_big_params_t *p, double c_tot_in, double *c_tot_used, sim_kiln_cfg_t *out)
{
    if (!p || !out || !(p->rad_share >= 0.0f && p->rad_share < 1.0f) || !(p->t_test_c > BIG_AMBIENT_C)) return false;
    const double amb = BIG_AMBIENT_C, q_w = 4950.0; /* per-zone loss at T_test, W */
    const double pmax = q_w / BIG_HOLD_DUTY;
    /* T_test is the READING temperature (tip node S). The element runs hotter
     * than the soak mass; S = bias*E + (1-bias)*L with L = amb + (1-f)(E-amb),
     * f = g_la/(g_el+g_la). g_el is tied to the TOTAL incremental loss (so it
     * does not move with the radiation share) and the linear loss is mostly
     * wall/soak-side (g_la), which makes f depend on E: fixed-point iterate. */
    double tt = p->t_test_c, dT = 0.0, g_lin = 0.0, k_rad = 0.0, g_inc = 0.0, g_el = 0.0, g_ea = 0.0, g_la = 0.0;
    for (int it = 0; it < 12; it++) {
        dT = tt - amb;
        g_lin = (1.0 - p->rad_share) * q_w / dT;                        /* effective linear loss at T_test, W/C */
        k_rad = p->rad_share * q_w / rad_k_term(tt, amb);               /* W/K^4 */
        double tk = tt + 273.15;
        g_inc = g_lin + 4.0 * k_rad * tk * tk * tk;                     /* incremental loss at T_test */
        g_el = BIG_GEL_OVER_GINC * g_inc;
        g_ea = BIG_GEA_OVER_GLIN * g_lin;
        double x = g_lin - g_ea;                                        /* = g_el*g_la/(g_el+g_la) */
        g_la = x * g_el / (g_el - x);
        double f_gap = g_la / (g_el + g_la);
        tt = amb + (p->t_test_c - amb) / (1.0 - (1.0 - (double)BIG_SENSOR_BIAS) * f_gap);
    }
    const double c_tot = (c_tot_in > 0.0) ? c_tot_in : BIG_TAU_S * g_inc;
    if (c_tot_used) *c_tot_used = c_tot;

    memset(out, 0, sizeof(*out));
    out->zone_count = 3;
    out->coupling_mode = SIM_COUPLING_EXCHANGE;
    out->compensated_accumulation = true; /* float32 Euler sticks ~0.1-0.6 C short at 1100 C otherwise */
    for (int i = 0; i < 3; i++) {
        sim_plant_cfg_t *z = &out->zone[i].plant;
        z->ambient_c = (float)amb;
        z->node_model = SIM_NODE_THREE;
        z->heater_power_w = (float)(pmax * p->zone_power_frac[i]);
        z->c_e_j_per_c = (float)(BIG_CE_SHARE * c_tot);
        z->c_l_j_per_c = (float)(BIG_LOAD_FURN_SHARE * c_tot);
        z->c_l_fixed_j_per_c = (float)(BIG_LOAD_FIXED_SHARE * c_tot);
        z->load_mass_mult = p->load_mass_mult;
        z->g_el_w_per_c = (float)g_el;
        z->g_ea_w_per_c = (float)g_ea;
        z->g_la_w_per_c = (float)g_la;
        z->c_s_j_per_c = BIG_SENSOR_C_J_PER_C;
        z->sensor_tau_s = BIG_SENSOR_TAU_S;
        z->sensor_bias_p = BIG_SENSOR_BIAS;
        z->sensor_delay_s = BIG_SENSOR_DELAY_S * p->dead_time_mult[i];
        z->sensor_lag_tau_s = 0.0f;
        out->zone[i].radiative_coeff_w_per_k4 = (float)k_rad;
    }
    if (p->top_loss_mult > 1.0f) {
        out->zone[2].extra_loss_w_per_c = (float)((p->top_loss_mult - 1.0f) * q_w / dT);
    }
    if (p->underpowered_top) {
        /* Power needed to hold 150 C/h at 1000 C = loss there + c_tot * rate.
         * Cut the top zone's installed power to 85% of that. */
        double loss_ramp = g_lin * (BIG_RAMP_TEMP_C - amb) + k_rad * rad_k_term(BIG_RAMP_TEMP_C, amb);
        out->zone[2].plant.heater_power_w =
            (float)(BIG_UNDERPOWER_FACTOR * (loss_ramp + c_tot * BIG_RAMP_C_PER_H / 3600.0));
    }
    if (p->coupling_ratio > 0.0f) {
        float ex = (float)(p->coupling_ratio * g_inc);
        out->exchange_w_per_c[0][1] = out->exchange_w_per_c[1][0] = ex;
        out->exchange_w_per_c[1][2] = out->exchange_w_per_c[2][1] = ex;
    }
    return true;
}

bool sim_kiln_preset_big(const sim_kiln_big_params_t *p, sim_kiln_cfg_t *out)
{
    if (!p || !out) return false;
    sim_kiln_big_params_t p1 = *p;
    p1.load_mass_mult = 1.0f;
    double c = 0.0;
    if (!build_big(&p1, 0.0, &c, out)) return false;
    for (int pass = 0; pass < 2; pass++) { /* 1 exact pass + 1 polish for float rounding */
        float hold[3] = {0.55f, 0.55f, 0.55f}, tau = 0.0f;
        if (!sim_kiln_slowest_tau(out, NULL, hold, &tau) || !(tau > 0.0f)) return false;
        c *= BIG_TAU_S / (double)tau;
        if (!build_big(&p1, c, NULL, out)) return false;
    }
    return build_big(p, c, NULL, out);
}

bool sim_kiln_preset_bench_source(sim_kiln_cfg_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->zone_count = SIM_MEASURED_NZ;
    for (int i = 0; i < SIM_MEASURED_NZ; i++) {
        sim_plant_cfg_t *z = &out->zone[i].plant;
        z->ambient_c = 20.0f;
        z->heater_power_w = g_k_dc[i];       /* same G1 mapping as sim_plant_from_zone_cfg() */
        z->thermal_mass_j_per_c = g_tau_s[i];
        z->loss_coeff_w_per_c = 1.0f;
        z->sensor_delay_s = g_dead_time_s[i];
        for (int j = 0; j < SIM_MEASURED_NZ; j++) out->coupling_w_per_c[i][j] = g_coupling_coeff[i][j];
    }
    return true;
}

bool sim_kiln_preset_by_name(const char *name, sim_kiln_cfg_t *out)
{
    if (!name || !out) return false;
    if (strcmp(name, "bench_source") == 0) return sim_kiln_preset_bench_source(out);
    sim_kiln_big_params_t p;
    sim_kiln_big_params_default(&p);
    /* Every variant except the uncoupled control ("big_uncoupled") is built on MEDIUM
     * coupling so zones interact (an independent-kiln variant cannot separate
     * M1 from the ISO baseline). */
    if (strcmp(name, "big_uncoupled") != 0) p.coupling_ratio = 0.5f;
    if (strcmp(name, "big_uncoupled") == 0) { p.rad_share = 0.30f; p.coupling_ratio = 0.0f; }
    else if (strcmp(name, "big_rad30") == 0) { p.rad_share = 0.30f; }
    else if (strcmp(name, "big_rad60") == 0) { p.rad_share = 0.60f; }
    else if (strcmp(name, "big_coupling_weak") == 0) { p.coupling_ratio = 0.1f; }
    else if (strcmp(name, "big_coupling_medium") == 0) { p.coupling_ratio = 0.5f; }
    else if (strcmp(name, "big_coupling_strong") == 0) { p.coupling_ratio = 1.5f; }
    else if (strcmp(name, "big_coupling_vstrong") == 0) { p.coupling_ratio = 10.0f; }
    else if (strcmp(name, "big_underpowered_top") == 0) { p.underpowered_top = true; }
    else if (strcmp(name, "big_uneven_power70") == 0) { p.zone_power_frac[0] = 0.7f; }
    else if (strcmp(name, "big_top_loss_x1p5") == 0) { p.top_loss_mult = 1.5f; }
    else if (strcmp(name, "big_dead_time_x3") == 0) { p.dead_time_mult[1] = 3.0f; }
    else if (strcmp(name, "big_load_1x") == 0) { p.load_mass_mult = 1.0f; }
    else if (strcmp(name, "big_load_1p5x") == 0) { p.load_mass_mult = 1.5f; }
    else if (strcmp(name, "big_load_3x") == 0) { p.load_mass_mult = 3.0f; }
    else return false;
    return sim_kiln_preset_big(&p, out);
}
