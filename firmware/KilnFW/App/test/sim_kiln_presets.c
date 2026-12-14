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
 * internal conductance g_el = 4 x the effective linear loss, element-side
 *   loss share 0.3, element/load capacity split 15/85: stylised, picked so the
 *   fast (element-load) pole is well separated from the soak pole.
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
#define BIG_GEL_OVER_GEFF 8.0
#define BIG_GEA_OVER_GEFF 0.3
#define BIG_CE_SHARE 0.15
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

bool sim_kiln_preset_big(const sim_kiln_big_params_t *p, sim_kiln_cfg_t *out)
{
    if (!p || !out || !(p->rad_share >= 0.0f && p->rad_share < 1.0f) || !(p->t_test_c > BIG_AMBIENT_C)) return false;
    const double amb = BIG_AMBIENT_C;
    /* T_test is the READING temperature (tip node S). The element runs hotter
     * than the load; solve the element temperature that makes S = T_test:
     * S = bias*E + (1-bias)*L, L = amb + (1-f)(E-amb), f = g_la/(g_el+g_la). */
    const double gx = (1.0 - BIG_GEA_OVER_GEFF);
    const double gla_r = gx * BIG_GEL_OVER_GEFF / (BIG_GEL_OVER_GEFF - gx);   /* g_la / g_eff */
    const double f_gap = gla_r / (BIG_GEL_OVER_GEFF + gla_r);                 /* (E-L)/(E-amb) */
    const double tt = amb + (p->t_test_c - amb) / (1.0 - (1.0 - (double)BIG_SENSOR_BIAS) * f_gap);
    const double dT = tt - amb;

    /* Reference zone loss at T_test: hold duty x P_max = Q. Choose Q first
     * (arbitrary scale 5400 W/zone -> a ~27 kW 3-zone kiln, typical large
     * electric kiln), then P_max = Q / hold duty. */
    const double q_w = 4950.0; /* per-zone loss at T_test, W */
    const double pmax = q_w / BIG_HOLD_DUTY;
    const double g_lin = (1.0 - p->rad_share) * q_w / dT;               /* linear loss at T_test, W/C */
    const double k_rad = p->rad_share * q_w / rad_k_term(tt, amb);      /* W/K^4 */
    const double tk = tt + 273.15;
    const double g_inc = g_lin + 4.0 * k_rad * tk * tk * tk;            /* incremental loss at T_test */
    const double c_tot = BIG_TAU_S * g_inc;

    const double g_eff = g_lin;
    const double g_el = BIG_GEL_OVER_GEFF * g_eff;
    const double g_ea = BIG_GEA_OVER_GEFF * g_eff;
    const double x = g_eff - g_ea;                  /* = g_el*g_la/(g_el+g_la) */
    const double g_la = x * g_el / (g_el - x);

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
        z->c_l_j_per_c = (float)((1.0 - BIG_CE_SHARE) * c_tot);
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
    /* Every variant except the uncoupled base ("big_rad30") is built on MEDIUM
     * coupling so zones interact (an independent-kiln variant cannot separate
     * M1 from the ISO baseline). */
    if (strcmp(name, "big_rad30") != 0) p.coupling_ratio = 0.5f;
    if (strcmp(name, "big_rad30") == 0) { p.rad_share = 0.30f; }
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
