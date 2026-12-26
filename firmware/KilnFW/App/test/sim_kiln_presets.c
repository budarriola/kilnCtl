#include "sim_kiln_presets.h"

#include <math.h>
#include <stdlib.h>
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

/* Geometry the big builder is parameterised on. The big presets use the
 * reference (3 zones, 4950 W per-zone loss, bias 5/6, power margin 1); the
 * size generator (sim_kiln_preset_sized) scales q_w and the capacity. */
typedef struct {
    int    zones;      /* 1..3 */
    double q_w;        /* per-zone loss at T_test, W */
    double power_mult; /* installed power = q_w / BIG_HOLD_DUTY * power_mult */
    float  bias;       /* sensor_bias_p */
} big_geom_t;

static const big_geom_t k_big_geom = {3, 4950.0, 1.0, BIG_SENSOR_BIAS};

/* c_tot_in <= 0: initial one-node guess; else use it as the 1x total capacity. */
static bool build_big(const sim_kiln_big_params_t *p, const big_geom_t *g, double c_tot_in, double *c_tot_used,
                      sim_kiln_cfg_t *out)
{
    if (!p || !g || !out || !(p->rad_share >= 0.0f && p->rad_share < 1.0f) || !(p->t_test_c > BIG_AMBIENT_C)) return false;
    if (g->zones < 1 || g->zones > 3 || !(g->bias >= 0.0f && g->bias <= 1.0f)) return false;
    const double amb = BIG_AMBIENT_C, q_w = g->q_w; /* per-zone loss at T_test, W */
    const double pmax = q_w / BIG_HOLD_DUTY * g->power_mult;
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
        if (!(g_el > x)) return false;
        g_la = x * g_el / (g_el - x);
        double f_gap = g_la / (g_el + g_la);
        tt = amb + (p->t_test_c - amb) / (1.0 - (1.0 - (double)g->bias) * f_gap);
    }
    const double c_tot = (c_tot_in > 0.0) ? c_tot_in : BIG_TAU_S * g_inc;
    if (c_tot_used) *c_tot_used = c_tot;

    memset(out, 0, sizeof(*out));
    out->zone_count = g->zones;
    out->coupling_mode = SIM_COUPLING_EXCHANGE;
    out->compensated_accumulation = true; /* float32 Euler sticks ~0.1-0.6 C short at 1100 C otherwise */
    for (int i = 0; i < g->zones; i++) {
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
        z->sensor_bias_p = g->bias;
        z->sensor_delay_s = BIG_SENSOR_DELAY_S * p->dead_time_mult[i];
        z->sensor_lag_tau_s = 0.0f;
        out->zone[i].radiative_coeff_w_per_k4 = (float)k_rad;
    }
    if (p->top_loss_mult > 1.0f && g->zones == 3) {
        out->zone[2].extra_loss_w_per_c = (float)((p->top_loss_mult - 1.0f) * q_w / dT);
    }
    if (p->underpowered_top && g->zones == 3) {
        /* Power needed to hold 150 C/h at 1000 C = loss there + c_tot * rate.
         * Cut the top zone's installed power to 85% of that. */
        double loss_ramp = g_lin * (BIG_RAMP_TEMP_C - amb) + k_rad * rad_k_term(BIG_RAMP_TEMP_C, amb);
        out->zone[2].plant.heater_power_w =
            (float)(BIG_UNDERPOWER_FACTOR * (loss_ramp + c_tot * BIG_RAMP_C_PER_H / 3600.0));
    }
    if (p->coupling_ratio > 0.0f) {
        /* r is relative to THIS zone's incremental loss (g_inc of the per-zone q_w): with fewer zones each zone
         * owns 3/zones of the walls, so its exchange conductance grows with its loss (tested). */
        float ex = (float)(p->coupling_ratio * g_inc);
        for (int i = 0; i + 1 < g->zones; i++) out->exchange_w_per_c[i][i + 1] = out->exchange_w_per_c[i + 1][i] = ex;
    }
    return true;
}

/* Total capacity per zone that makes the slowest pole at the uniform duty hold_duty and
 * load 1x equal tau_target_s for geometry g (one exact pass: tau is linear in
 * capacity for a fixed split, plus one polish for float rounding). */
static bool calibrate_c(const sim_kiln_big_params_t *p, const big_geom_t *g, double tau_target_s, double hold_duty,
                        double *c_out, sim_kiln_cfg_t *scratch)
{
    sim_kiln_big_params_t p1 = *p;
    p1.load_mass_mult = 1.0f;
    double c = 0.0;
    if (!build_big(&p1, g, 0.0, &c, scratch)) return false;
    for (int pass = 0; pass < 2; pass++) {
        float hold[3] = {(float)hold_duty, (float)hold_duty, (float)hold_duty}, tau = 0.0f;
        if (!sim_kiln_slowest_tau(scratch, NULL, hold, &tau) || !(tau > 0.0f)) return false;
        c *= tau_target_s / (double)tau;
        if (!build_big(&p1, g, c, NULL, scratch)) return false;
    }
    *c_out = c;
    return true;
}

/* ---- owner kiln (see the header) ---- */
void sim_kiln_owner_params_default(sim_kiln_owner_params_t *p)
{
    memset(p, 0, sizeof(*p));
    p->ambient_c = 13.0f;
    p->q_w = 1750.0f;
    /* Calibrated 2026-12-19 (docs/sim/TUBE_LAG_STUDY.md) against the owner kiln's first all-zones bring-up:
     * first response 137/141/227 s top/mid/bot (sim 146/140/152) and the guard-3 false trip near 25 min
     * (sim 27 min, heat off 160 s, +4.0 C). The lower bottom bias stands in for the floor slab. */
    p->c_tot_j_per_c = 22000.0f;
    p->power_w[0] = 240.0f * 15.5f, p->power_w[1] = 240.0f * 15.2f, p->power_w[2] = 240.0f * 13.0f;
    p->rad_share = 0.30f;
    p->coupling_ratio = 0.5f;
    p->load_mass_mult = 1.0f;
    for (int i = 0; i < SIM_KILN_MAX_ZONES; i++) p->bias[i] = BIG_SENSOR_BIAS;
    p->bias[0] = 0.6f; /* zone 0 = bottom: slower first response (lower values break the relay phase's symmetry) */
    p->transport_s = 20.0f;
    p->tip_tau_s = 5.0f;
    p->tc = SIM_OWNER_TC_TUBE;
    sim_tube_defaults(&p->tube);
    p->tube.tube_wire_d_mm = 2.0f; /* 12 AWG-ish type K pair: matches the measured first response */
}

/* ---- ownerkiln round 4: the owner's real kiln (docs/sim/OWNERKILN_MODEL.md). The values come from docs/sim/data/ownerkiln/fit/export_inc.py (final_params.json) ---- */
static const sim_ownerkiln_params_t k_ownerkiln_default =
#include "sim_ownerkiln_values.inc"
;
const sim_ownerkiln_params_t *sim_ownerkiln_params_default(void) { return &k_ownerkiln_default; }

/* ---- ownerkiln2: the plant refitted to the complete 2026-12-25/26 run (docs/sim/OWNERKILN2_MODEL.md). Four value sets low / nom / high / asrun, generated by
 * docs/sim/data/ownerkiln/refit2/export2.py. The first generation above stays selectable (variant 3) and byte identical. ---- */
static const sim_ownerkiln_params_t k_ownerkiln2[4] = {
#include "sim_ownerkiln2_values.inc"
};
/* ---- ownerkiln3: the plant refitted with the whole cooldown of the same run (docs/sim/OWNERKILN3_MODEL.md). Three value sets low / nom / high, generated by
 * docs/sim/data/ownerkiln/refit3/export3.py. Variants 3 and 4 above stay selectable and byte identical. ---- */
static const sim_ownerkiln_params_t k_ownerkiln3[3] = {
#include "sim_ownerkiln3_values.inc"
};
const sim_ownerkiln_params_t *sim_ownerkiln3_params(const char *bracket)
{
    if (!bracket || !*bracket || strcmp(bracket, "nom") == 0 || strcmp(bracket, "nominal") == 0) return &k_ownerkiln3[1];
    if (strcmp(bracket, "low") == 0) return &k_ownerkiln3[0];
    if (strcmp(bracket, "high") == 0) return &k_ownerkiln3[2];
    return NULL;
}
const sim_ownerkiln_params_t *sim_ownerkiln2_params(const char *bracket)
{
    if (!bracket || !*bracket || strcmp(bracket, "nom") == 0 || strcmp(bracket, "nominal") == 0) return &k_ownerkiln2[1];
    if (strcmp(bracket, "low") == 0) return &k_ownerkiln2[0];
    if (strcmp(bracket, "high") == 0) return &k_ownerkiln2[2];
    if (strcmp(bracket, "asrun") == 0 || strcmp(bracket, "as_run") == 0) return &k_ownerkiln2[3];
    return NULL;
}

/* The four extrapolation presets above 600 C (DESIGN: the run never exceeded 598 C, so the growth of the two extra-loss terms and of the brick conductivity is a bracket, not a fit). */
bool sim_ownerkiln_bracket(const char *name, double *xgrow, double *hiloss)
{
    static const struct { const char *n; double xg, hi; } k[] = {{"low", 0.10, 0.85}, {"nom", 0.18, 1.0}, {"nominal", 0.18, 1.0}, {"high", 0.30, 1.2}, {"asrun", 1.0, 1.0}, {"as_run", 1.0, 1.0}};
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) if (name && strcmp(name, k[i].n) == 0) { *xgrow = k[i].xg, *hiloss = k[i].hi; return true; }
    return false;
}

bool sim_kiln_preset_ownerkiln_from(const sim_ownerkiln_params_t *q, sim_kiln_cfg_t *out)
{
    if (!q || !out) return false;
    memset(out, 0, sizeof(*out));
    out->zone_count = 3;
    out->coupling_mode = SIM_COUPLING_EXCHANGE; /* unused by the ok4 plant; kept so harnesses that read the mode see exchange */
    out->compensated_accumulation = true;
    sim_plant_cfg_t tube;
    memset(&tube, 0, sizeof(tube));
    sim_tube_defaults(&tube);
    for (int i = 0; i < 3; i++) {
        sim_plant_cfg_t *z = &out->zone[i].plant;
        z->ambient_c = (float)q->ambient_c;
        z->node_model = SIM_NODE_THREE; /* the thermocouple sees sensor_node_c, which the ok4 step sets to the hot face */
        z->heater_power_w = (float)(q->i0_a[i] * q->volts * SIM_OWNERKILN_CT_1105); /* the harnesses divide by the CT rise at 1105 C */
        z->c_e_j_per_c = (float)q->c_face_j_per_k;
        z->c_l_j_per_c = (float)q->mass_j_per_k * (float)(i == 0 ? q->msb : 0.5 * (1.0 - q->msb));
        z->c_s_j_per_c = BIG_SENSOR_C_J_PER_C;
        z->sensor_tau_s = 5.0f;
        z->sensor_bias_p = 1.0f;
        z->tube_model = SIM_TUBE_TWO_STAGE;
        z->tube_od_mm = tube.tube_od_mm, z->tube_wall_mm = tube.tube_wall_mm, z->tube_rho_kg_m3 = (float)q->tube_rho;
        z->tube_eps = tube.tube_eps, z->tube_h_conv_w_m2k = tube.tube_h_conv_w_m2k;
        z->tube_wire_d_mm = (float)q->wire_d_mm, z->tube_wire_eps = tube.tube_wire_eps;
    }
    sim_ok4_cfg_t *o = &out->ok4;
    o->on = true;
    o->mass_j_per_k = q->mass_j_per_k;
    o->mass_share[0] = q->msb, o->mass_share[1] = o->mass_share[2] = 0.5 * (1.0 - q->msb);
    o->hx_w_m2k = q->hx_w_m2k, o->fx = q->fx, o->beta0 = q->beta0, o->g_inf_w_per_k = q->g_inf_w_per_k, o->a_rad_m2 = q->a_rad_m2;
    o->slow_j_per_k = q->slow_j_per_k, o->slow_tau_s = q->slow_tau_s;
    o->xgrow = q->xgrow, o->hiloss = q->hiloss, o->xg950 = q->xg950, o->wall_rho_mult = q->wall_rho_mult;
    o->wall_m = q->wall_m, o->floor_k_mult = q->floor_k, o->lid_k_mult = q->lid_k;
    o->c_face_j_per_k = q->c_face_j_per_k, o->am_m2_per_kjk = q->am_m2_per_kjk, o->eps_skin = q->eps_skin;
    for (int i = 0; i < 3; i++) o->power_slope_per_c[i] = q->i_slope_a_per_c[i] / q->i0_a[i], o->offset_c[i] = q->offset_c[i];
    return true;
}

/* The ownerkiln plant for sim_kiln_owner_params_t: the bracket from KILN_OWNERKILN_BRACKET (low | nom | high | asrun, default nom; KILN_OWNERKILN_XGROW / KILN_OWNERKILN_HILOSS override
 * a single value), capacity scale c_tot / 22000 applied to the internal mass and the hot face capacity (the wall and the losses are unchanged), cold power from power_w[]. */
static bool ownerkiln_build(const sim_kiln_owner_params_t *p, sim_kiln_cfg_t *out)
{
    sim_ownerkiln_params_t q = *sim_ownerkiln_params_default();
    const double cs = (double)p->c_tot_j_per_c / 22000.0;
    q.ambient_c = (double)p->ambient_c;
    const char *br = getenv("KILN_OWNERKILN_BRACKET");
    if (p->ownerkiln3) { /* third generation: refitted with the whole cooldown (low | nom | high, default nom) */
        const sim_ownerkiln_params_t *q3 = sim_ownerkiln3_params(br);
        if (!q3) return false;
        q = *q3;
        q.ambient_c = (double)p->ambient_c;
    } else
    if (p->ownerkiln2) { /* second generation: the bracket selects a whole fitted value set (low | nom | high | asrun, default nom) */
        const sim_ownerkiln_params_t *q2 = sim_ownerkiln2_params(br);
        if (!q2) return false;
        q = *q2;
        q.ambient_c = (double)p->ambient_c;
    } else
    if (br && !sim_ownerkiln_bracket(br, &q.xgrow, &q.hiloss)) return false;
    if (getenv("KILN_OWNERKILN_XGROW")) q.xgrow = atof(getenv("KILN_OWNERKILN_XGROW"));
    if (getenv("KILN_OWNERKILN_HILOSS")) q.hiloss = atof(getenv("KILN_OWNERKILN_HILOSS"));
    q.mass_j_per_k *= cs, q.c_face_j_per_k *= cs;
    if (!sim_kiln_preset_ownerkiln_from(&q, out)) return false;
    for (int i = 0; i < 3; i++) out->zone[i].plant.heater_power_w = p->power_w[i];
    if (p->zones == 1) { /* the TRUE one-zone plant (ONEZ-PLANT): one engine zone, one relay duty on all three element groups, one thermocouple (KILN_OWNERKILN_ONEZ_TC = bottom | mid | top, default mid) */
        int node = 1;
        const char *tc = getenv("KILN_OWNERKILN_ONEZ_TC");
        if (tc && *tc) {
            if (strcmp(tc, "bottom") == 0) node = 0;
            else if (strcmp(tc, "mid") == 0) node = 1;
            else if (strcmp(tc, "top") == 0) node = 2;
            else return false;
        }
        return sim_kiln_ownerkiln_make_one_zone(out, node);
    }
    if (p->zones != 0 && p->zones != 3) return false; /* two zones is not a valid ownerkiln mapping (the old mapping that kept three engine zones under a one-zone label stays removed) */
    return true;
}

bool sim_kiln_ownerkiln_make_one_zone(sim_kiln_cfg_t *cfg, int tc_node)
{
    if (!cfg || !cfg->ok4.on || cfg->zone_count != 3 || cfg->ok4.one_zone || tc_node < 0 || tc_node > 2) return false;
    const double p0 = (double)cfg->zone[0].plant.heater_power_w;
    if (!(p0 > 0.0)) return false;
    sim_ok4_cfg_t *o = &cfg->ok4;
    for (int z = 0; z < 3; z++) o->one_zone_share[z] = (double)cfg->zone[z].plant.heater_power_w / p0;
    o->offset_c[0] = o->offset_c[tc_node]; /* the reading offset of the zone-0 thermocouple is that of its section (reading = bead - offset) */
    sim_plant_cfg_t keep = cfg->zone[tc_node].plant; /* the thermocouple's tube chain is zone 0's (the three are built alike); zone 0 carries the bottom power as the reference of the shares */
    keep.heater_power_w = (float)p0;
    cfg->zone[0].plant = keep;
    o->one_zone = true, o->tc_node = tc_node;
    cfg->zone_count = 1;
    memset(cfg->sensor_map, 0, sizeof(cfg->sensor_map));
    return true;
}

bool sim_kiln_preset_owner(const sim_kiln_owner_params_t *p, sim_kiln_cfg_t *out)
{
    if (!p || !out || !(p->q_w > 0.0f) || !(p->c_tot_j_per_c > 0.0f)) return false;
    if (p->ownerkiln) return ownerkiln_build(p, out);
    sim_kiln_big_params_t bp;
    sim_kiln_big_params_default(&bp);
    bp.rad_share = p->rad_share;
    bp.coupling_ratio = p->coupling_ratio;
    bp.load_mass_mult = p->load_mass_mult > 0.0f ? p->load_mass_mult : 1.0f;
    if (p->zones == 1) { /* onezone: the whole kiln as one zone (sums over the three zones; one TC at mid height) */
        float csum = 0.0f, psum = 0.0f;
        for (int i = 0; i < 3; i++) csum += p->c_tot_j_per_c * (p->zone_c_mult[i] > 0.0f ? p->zone_c_mult[i] : 1.0f), psum += p->power_w[i];
        big_geom_t g1 = {1, 3.0 * (double)p->q_w, 1.0, p->bias[1]};
        if (!build_big(&bp, &g1, (double)csum, NULL, out)) return false;
        sim_plant_cfg_t *z = &out->zone[0].plant;
        z->ambient_c = p->ambient_c;
        z->heater_power_w = psum;
        z->sensor_bias_p = p->bias[1];
        if (p->tc == SIM_OWNER_TC_FIXED) {
            z->sensor_delay_s = BIG_SENSOR_DELAY_S;
            z->sensor_tau_s = BIG_SENSOR_TAU_S;
        } else {
            z->sensor_delay_s = p->transport_s;
            z->sensor_tau_s = p->tip_tau_s > 0.0f ? p->tip_tau_s : 1.0f;
        }
        if (p->tc == SIM_OWNER_TC_TUBE) {
            z->tube_model = SIM_TUBE_TWO_STAGE;
            z->tube_od_mm = p->tube_od_mm_z[1] > 0.0f ? p->tube_od_mm_z[1] : p->tube.tube_od_mm, z->tube_wall_mm = p->tube.tube_wall_mm, z->tube_rho_kg_m3 = p->tube.tube_rho_kg_m3;
            z->tube_eps = p->tube.tube_eps, z->tube_h_conv_w_m2k = p->tube.tube_h_conv_w_m2k;
            z->tube_wire_d_mm = p->tube_wire_d_mm_z[1] > 0.0f ? p->tube_wire_d_mm_z[1] : p->tube.tube_wire_d_mm, z->tube_wire_eps = p->tube.tube_wire_eps;
        }
        return true;
    }
    big_geom_t g = {3, (double)p->q_w, 1.0, BIG_SENSOR_BIAS};
    if (!build_big(&bp, &g, (double)p->c_tot_j_per_c, NULL, out)) return false;
    for (int i = 0; i < 3; i++) {
        sim_plant_cfg_t *z = &out->zone[i].plant;
        z->ambient_c = p->ambient_c;
        z->heater_power_w = p->power_w[i];
        z->sensor_bias_p = p->bias[i];
        if (p->zone_c_mult[i] > 0.0f) {
            z->c_e_j_per_c *= p->zone_c_mult[i];
            z->c_l_j_per_c *= p->zone_c_mult[i];
            z->c_l_fixed_j_per_c *= p->zone_c_mult[i];
        }
        if (p->tc == SIM_OWNER_TC_FIXED) {
            z->sensor_delay_s = BIG_SENSOR_DELAY_S;
            z->sensor_tau_s = BIG_SENSOR_TAU_S;
        } else {
            z->sensor_delay_s = p->transport_s;
            z->sensor_tau_s = p->tip_tau_s > 0.0f ? p->tip_tau_s : 1.0f;
        }
        if (p->tc == SIM_OWNER_TC_TUBE) {
            z->tube_model = SIM_TUBE_TWO_STAGE;
            z->tube_od_mm = p->tube_od_mm_z[i] > 0.0f ? p->tube_od_mm_z[i] : p->tube.tube_od_mm, z->tube_wall_mm = p->tube.tube_wall_mm, z->tube_rho_kg_m3 = p->tube.tube_rho_kg_m3;
            z->tube_eps = p->tube.tube_eps, z->tube_h_conv_w_m2k = p->tube.tube_h_conv_w_m2k;
            z->tube_wire_d_mm = p->tube_wire_d_mm_z[i] > 0.0f ? p->tube_wire_d_mm_z[i] : p->tube.tube_wire_d_mm, z->tube_wire_eps = p->tube.tube_wire_eps;
        }
    }
    return true;
}

#define OWNER_REAL_Q_NOM 1750.0f
#define OWNER_REAL_Q_FAST 1400.0f
#define OWNER_REAL_Q_SLOW 2400.0f
/* owner_real (docs/sim/OWNER_REAL_PRESET.md). Low-temperature values: Nelder-Mead fit to the 2026-12-19 cold trace
 * (sim_tube_study KILN_TUBE_PART=ownerfit; RMS 0.18 / 0.09 / 0.11 C, max 0.49 / 0.25 / 0.26 C bottom / mid / top over 1480 s). Power = the measured currents x 240 V.
 * The trace identifies the per-zone effective capacity at low temperature, the coupling-plus-bias-plus-tube lag as a combination and the
 * first responses; it does NOT identify the loss at temperature, so the three variants differ only in q_w (loss at 1105 C, W per zone). */
void sim_kiln_owner_params_real(sim_kiln_owner_params_t *p, sim_owner_real_t variant)
{
    sim_kiln_owner_params_default(p);
    if (variant == SIM_OWNER_REAL_OWNERKILN || variant == SIM_OWNER_REAL_OWNERKILN2 || variant == SIM_OWNER_REAL_OWNERKILN3) { /* the fitted plant: only the fields ownerkiln_build reads matter */
        const sim_ownerkiln_params_t *q = variant == SIM_OWNER_REAL_OWNERKILN3 ? sim_ownerkiln3_params(NULL) : (variant == SIM_OWNER_REAL_OWNERKILN2 ? sim_ownerkiln2_params(NULL) : sim_ownerkiln_params_default());
        p->ownerkiln = true, p->ownerkiln2 = (variant == SIM_OWNER_REAL_OWNERKILN2), p->ownerkiln3 = (variant == SIM_OWNER_REAL_OWNERKILN3), p->ambient_c = (float)q->ambient_c, p->c_tot_j_per_c = 22000.0f;
        for (int i = 0; i < 3; i++) p->power_w[i] = (float)(q->i0_a[i] * q->volts * SIM_OWNERKILN_CT_1105);
        return;
    }
    p->ambient_c = 19.0f;
    p->zone_c_mult[0] = 2.1111f, p->zone_c_mult[1] = 1.0558f, p->zone_c_mult[2] = 1.2381f;
    p->coupling_ratio = 1.0f; /* pinned: the trace does not identify it (0.3 .. 2.0 fit equally, RMS within 0.01 C) */
    p->bias[0] = 0.3997f, p->bias[1] = 0.7161f, p->bias[2] = 0.9502f;
    p->transport_s = 12.29f;
    p->tube.tube_wire_d_mm = 2.549f;
    p->q_w = (variant == SIM_OWNER_REAL_FAST) ? OWNER_REAL_Q_FAST : (variant == SIM_OWNER_REAL_SLOW ? OWNER_REAL_Q_SLOW : OWNER_REAL_Q_NOM);
}

bool sim_kiln_preset_big(const sim_kiln_big_params_t *p, sim_kiln_cfg_t *out)
{
    if (!p || !out) return false;
    double c = 0.0;
    if (!calibrate_c(p, &k_big_geom, BIG_TAU_S, 0.55, &c, out)) return false;
    return build_big(p, &k_big_geom, c, NULL, out);
}

/* ---- size generator (plan sec 1.3 / 7.1) ----
 * Scaling laws, relative to the reference big kiln (size 1, 3 zones, tau 3 h):
 *   capacity ~ size^SIZE_VOLUME_EXP   (volume)
 *   loss     ~ size^SIZE_AREA_EXP     (wall area) -> per-zone q_w, g_*, radiative k
 *   sensor delay and TC tip stay fixed (BIG_SENSOR_DELAY_S, BIG_SENSOR_TAU_S)
 * so tau_dom ~ size^(VOLUME-AREA) = size. A kiln with fewer zones gives each zone
 * a larger share of the walls and the mass (factor 3/zones on both), so tau does
 * not depend on the zone count. The reference capacity is calibrated ONCE, at
 * size 1 with this point's own bias/radiation/power/coupling at its own hold duty (0.55/power mult), and then scaled by
 * the volume law only: the size sweep tests the scaling laws, not a per-point fit.
 * Installed power = loss/0.55 * power_to_mass_mult (loss follows area, mass follows
 * volume, so power-to-mass falls ~1/size at a fixed multiplier). */
#define SIZE_VOLUME_EXP 3.0
#define SIZE_AREA_EXP 2.0

void sim_kiln_size_params_default(sim_kiln_size_params_t *p)
{
    memset(p, 0, sizeof(*p));
    p->size = 1.0f;
    p->zones = 3;
    p->sensor_bias = BIG_SENSOR_BIAS;
    p->power_to_mass_mult = 1.0f;
    p->coupling_ratio = 0.5f;
    p->load_mass_mult = 1.0f;
    p->rad_share = 0.30f;
    p->tau300_target_s = 0.0f;
}

float sim_kiln_size_tau_target_s(const sim_kiln_size_params_t *p)
{
    return (float)(BIG_TAU_S * (double)p->size);
}

bool sim_kiln_preset_sized(const sim_kiln_size_params_t *sp, sim_kiln_cfg_t *out)
{
    if (!sp || !out || !(sp->size > 0.0f) || sp->zones < 1 || sp->zones > 3 || !(sp->power_to_mass_mult > 0.0f))
        return false;
    sim_kiln_big_params_t bp;
    sim_kiln_big_params_default(&bp);
    bp.rad_share = sp->rad_share;
    bp.coupling_ratio = sp->coupling_ratio;
    bp.load_mass_mult = sp->load_mass_mult;
    big_geom_t ref = k_big_geom;
    ref.bias = sp->sensor_bias;
    ref.power_mult = sp->power_to_mass_mult;
    double c_ref = 0.0;
    if (!calibrate_c(&bp, &ref, BIG_TAU_S, BIG_HOLD_DUTY / (double)sp->power_to_mass_mult, &c_ref, out)) return false;
    const double share = 3.0 / (double)sp->zones; /* per-zone share of the walls and the mass */
    big_geom_t g = ref;
    g.zones = sp->zones;
    g.q_w = k_big_geom.q_w * pow((double)sp->size, SIZE_AREA_EXP) * share;
    return build_big(&bp, &g, c_ref * pow((double)sp->size, SIZE_VOLUME_EXP) * share, NULL, out);
}

bool sim_kiln_size_tau_at_s(const sim_kiln_size_params_t *sp, float t_reading_c, float *tau_s)
{
    sim_kiln_cfg_t c;
    if (!tau_s || !sim_kiln_preset_sized(sp, &c) || !(t_reading_c > BIG_AMBIENT_C)) return false;
    float lo = 0.0f, hi = 1.0f, d[3], r[3];
    for (int it = 0; it < 28; it++) {
        float m = 0.5f * (lo + hi);
        for (int i = 0; i < 3; i++) d[i] = m;
        if (!sim_kiln_steady_state(&c, NULL, d, NULL, r)) return false;
        if (r[0] < t_reading_c) lo = m; else hi = m;
    }
    for (int i = 0; i < 3; i++) d[i] = 0.5f * (lo + hi);
    if (hi >= 1.0f) return false; /* T_reading not reachable */
    return sim_kiln_slowest_tau(&c, NULL, d, tau_s);
}

/* Size whose local tau at 300 C equals target_s (tau is ~linear in size). */
static bool solve_size_for_tau300(sim_kiln_size_params_t *sp, float target_s)
{
    sp->size = target_s / 2.0f / (float)BIG_TAU_S; /* tau at 300 C is about 2x the one at T_test */
    for (int it = 0; it < 6; it++) {
        float tau;
        if (!sim_kiln_size_tau_at_s(sp, SIM_KILN_TAU_COLD_C, &tau)) return false;
        sp->size *= target_s / tau;
    }
    sp->tau300_target_s = target_s;
    return true;
}

/* Named generator points: sweep (size) plus one-knob-at-a-time variations. */
typedef struct {
    const char *name;
    float size;
    int zones;
    float bias, power_mult, coupling, load, rad;
    float tau300_min; /* >0: size is solved so the local tau at 300 C is this many minutes (A0 presets) */
} size_point_t;

#define SZ_TAU(min) ((float)((min) * 60.0 / BIG_TAU_S))
static const size_point_t k_size_points[] = {
    /* name              size            zones bias   pwr   coup  load rad   tau300 (min) */
    {"size_20min_1z",    SZ_TAU(20),     1, 0.83f, 1.0f, 0.5f, 1.0f, 0.30f, 0},
    {"size_45min_2z",    SZ_TAU(45),     2, 0.83f, 1.0f, 0.5f, 1.0f, 0.30f, 0},
    {"size_90min_3z",    SZ_TAU(90),     3, 0.83f, 1.0f, 0.5f, 1.0f, 0.30f, 0},
    {"size_3h_3z",       1.0f,           3, 0.83f, 1.0f, 0.5f, 1.0f, 0.30f, 0},
    {"size_6h_3z",       2.0f,           3, 0.83f, 1.0f, 0.5f, 1.0f, 0.30f, 0},
    {"size_6h_2z",       2.0f,           2, 0.83f, 1.0f, 0.5f, 1.0f, 0.30f, 0},
    {"size_1h_1z_b20",   SZ_TAU(60),     1, 0.20f, 1.0f, 0.5f, 1.0f, 0.30f, 0},
    {"size_1h_3z_b50",   SZ_TAU(60),     3, 0.50f, 1.0f, 0.5f, 1.0f, 0.30f, 0},
    {"size_3h_3z_b20",   1.0f,           3, 0.20f, 1.0f, 0.5f, 1.0f, 0.30f, 0},
    {"size_3h_3z_b50",   1.0f,           3, 0.50f, 1.0f, 0.5f, 1.0f, 0.30f, 0},
    {"size_3h_3z_pwr0p7", 1.0f,          3, 0.83f, 0.7f, 0.5f, 1.0f, 0.30f, 0},
    {"size_3h_3z_pwr1p5", 1.0f,          3, 0.83f, 1.5f, 0.5f, 1.0f, 0.30f, 0},
    {"size_3h_3z_c0p1",  1.0f,           3, 0.83f, 1.0f, 0.1f, 1.0f, 0.30f, 0},
    {"size_3h_3z_c1p5",  1.0f,           3, 0.83f, 1.0f, 1.5f, 1.0f, 0.30f, 0},
    {"size_3h_3z_rad60", 1.0f,           3, 0.83f, 1.0f, 0.5f, 1.0f, 0.60f, 0},
    {"size_6h_3z_load3x", 2.0f,          3, 0.83f, 1.0f, 0.5f, 3.0f, 0.30f, 0},
    /* A0 presets, labelled by the LOCAL tau at 300 C (what A0a's early cold-start step sees), not by tau at T_test:
     * the kilns the "too slow for one zone" detection must NOT stop */
    {"small_tau15",      0,              1, 0.83f, 1.0f, 0.5f, 1.0f, 0.30f, 15},
    {"small_tau30",      0,              2, 0.83f, 1.0f, 0.5f, 1.0f, 0.30f, 30},
    {"small_tau60",      0,              3, 0.83f, 1.0f, 0.5f, 1.0f, 0.30f, 60},
    {"small_tau30_pwr0p7", 0,            2, 0.83f, 0.7f, 0.5f, 1.0f, 0.30f, 30},
    {"small_tau30_pwr1p5", 0,            2, 0.83f, 1.5f, 0.5f, 1.0f, 0.30f, 30},
    {"small_tau60_pwr0p7", 0,            3, 0.83f, 0.7f, 0.5f, 1.0f, 0.30f, 60},
    {"small_tau60_pwr1p5", 0,            3, 0.83f, 1.5f, 0.5f, 1.0f, 0.30f, 60},
    {"small_tau15_b20",  0,              1, 0.20f, 1.0f, 0.5f, 1.0f, 0.30f, 15},
    {"small_tau30_b50",  0,              2, 0.50f, 1.0f, 0.5f, 1.0f, 0.30f, 30},
};
#define N_SIZE_POINTS ((int)(sizeof(k_size_points) / sizeof(k_size_points[0])))

int sim_kiln_size_point_count(void) { return N_SIZE_POINTS; }

bool sim_kiln_size_point(int idx, const char **name, sim_kiln_size_params_t *p)
{
    if (idx < 0 || idx >= N_SIZE_POINTS) return false;
    const size_point_t *q = &k_size_points[idx];
    if (name) *name = q->name;
    if (p) {
        sim_kiln_size_params_default(p);
        p->size = q->size;
        p->zones = q->zones;
        p->sensor_bias = q->bias;
        p->power_to_mass_mult = q->power_mult;
        p->coupling_ratio = q->coupling;
        p->load_mass_mult = q->load;
        p->rad_share = q->rad;
        if (q->tau300_min > 0.0f && !solve_size_for_tau300(p, q->tau300_min * 60.0f)) return false;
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
    if (strncmp(name, "ownerkiln3", 10) == 0) { /* ownerkiln3 (= nominal), ownerkiln3_low, ownerkiln3_nom, ownerkiln3_high */
        if (name[10] != '_' && name[10] != '\0') return false;
        const sim_ownerkiln_params_t *q3 = sim_ownerkiln3_params(name[10] == '_' ? name + 11 : NULL);
        return q3 && sim_kiln_preset_ownerkiln_from(q3, out);
    }
    if (strncmp(name, "ownerkiln2", 10) == 0) { /* ownerkiln2 (= nominal), ownerkiln2_low, ownerkiln2_nom, ownerkiln2_high, ownerkiln2_asrun */
        if (name[10] != '_' && name[10] != '\0') return false;
        const sim_ownerkiln_params_t *q2 = sim_ownerkiln2_params(name[10] == '_' ? name + 11 : NULL);
        return q2 && sim_kiln_preset_ownerkiln_from(q2, out);
    }
    if (strncmp(name, "ownerkiln", 9) == 0) { /* ownerkiln (= nominal), ownerkiln_low, ownerkiln_nom, ownerkiln_high, ownerkiln_asrun */
        sim_ownerkiln_params_t q = *sim_ownerkiln_params_default();
        if (name[9] == '_' && !sim_ownerkiln_bracket(name + 10, &q.xgrow, &q.hiloss)) return false;
        else if (name[9] != '_' && name[9] != '\0') return false;
        return sim_kiln_preset_ownerkiln_from(&q, out);
    }
    if (strncmp(name, "owner_real", 10) == 0) {
        sim_owner_real_t v = SIM_OWNER_REAL_NOMINAL;
        if (strcmp(name, "owner_real") == 0) v = SIM_OWNER_REAL_NOMINAL;
        else if (strcmp(name, "owner_real_fast") == 0) v = SIM_OWNER_REAL_FAST;
        else if (strcmp(name, "owner_real_slow") == 0) v = SIM_OWNER_REAL_SLOW;
        else return false;
        sim_kiln_owner_params_t op;
        sim_kiln_owner_params_real(&op, v);
        return sim_kiln_preset_owner(&op, out);
    }
    for (int k = 0; k < N_SIZE_POINTS; k++) {
        if (strcmp(name, k_size_points[k].name) == 0) {
            sim_kiln_size_params_t sp;
            sim_kiln_size_point(k, NULL, &sp);
            return sim_kiln_preset_sized(&sp, out);
        }
    }
    sim_kiln_big_params_t p;
    sim_kiln_big_params_default(&p);
    /* Every variant except the uncoupled control ("big_uncoupled") is built on MEDIUM
     * coupling so zones interact (an independent-kiln variant cannot separate
     * M1 from the ISO baseline). */
    if (strcmp(name, "big_uncoupled") != 0) p.coupling_ratio = 0.5f;
    if (strcmp(name, "big_uncoupled") == 0) { p.rad_share = 0.30f; p.coupling_ratio = 0.0f; }
    else if (strcmp(name, "big_rad30") == 0) { p.rad_share = 0.30f; } /* == big_coupling_medium (both rad 30%, r 0.5): kept as the rad-share baseline */
    else if (strcmp(name, "big_rad60") == 0) { p.rad_share = 0.60f; }
    else if (strcmp(name, "big_coupling_weak") == 0) { p.coupling_ratio = 0.1f; }
    else if (strcmp(name, "big_coupling_medium") == 0) { p.coupling_ratio = 0.5f; }
    else if (strcmp(name, "big_coupling_strong") == 0) { p.coupling_ratio = 1.5f; }
    else if (strcmp(name, "big_coupling_vstrong") == 0) { p.coupling_ratio = 10.0f; }
    else if (strcmp(name, "big_underpowered_top") == 0) { p.underpowered_top = true; }
    else if (strcmp(name, "big_uneven_power70") == 0) { p.zone_power_frac[0] = 0.7f; }
    else if (strcmp(name, "big_top_loss_x1p5") == 0) { p.top_loss_mult = 1.5f; }
    else if (strcmp(name, "big_dead_time_x2") == 0 || strcmp(name, "big_dead_time_x3") == 0 /* old name */) { p.dead_time_mult[1] = 2.0f; }
    else if (strcmp(name, "big_slowL_x2") == 0) { for (int z = 0; z < SIM_KILN_MAX_ZONES; z++) p.dead_time_mult[z] = 2.0f; } /* AT-FIT: every zone's sensor delay x2 (240 s): a slow loop, Tu about 1000 s */
    else if (strcmp(name, "big_slowL_x3") == 0) { for (int z = 0; z < SIM_KILN_MAX_ZONES; z++) p.dead_time_mult[z] = 3.0f; } /* AT-FIT: every zone's sensor delay x3 (360 s, the plant ring's limit): Tu about 1500 s */
    else if (strcmp(name, "big_load_1x") == 0) { p.load_mass_mult = 1.0f; }
    else if (strcmp(name, "big_load_1p5x") == 0) { p.load_mass_mult = 1.5f; }
    else if (strcmp(name, "big_load_3x") == 0) { p.load_mass_mult = 3.0f; }
    else return false;
    return sim_kiln_preset_big(&p, out);
}
