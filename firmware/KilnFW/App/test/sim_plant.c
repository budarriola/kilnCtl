#include "sim_plant.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* See sim_plant.h's SIM_PLANT_ASSERT_ABI_FRESH() comment. sizeof() here is
 * evaluated against THIS TU's own #include of sim_plant.h -- the reference
 * every caller's own sizeof() (passed in via the macro) is checked against. */
void sim_plant_assert_abi_fresh_impl(size_t caller_state_size, size_t caller_cfg_size, const char *caller_file)
{
    size_t here_state_size = sizeof(sim_plant_state_t);
    size_t here_cfg_size = sizeof(sim_plant_cfg_t);
    if (caller_state_size != here_state_size || caller_cfg_size != here_cfg_size) {
        fprintf(stderr,
            "FATAL: sim_plant ABI mismatch between %s and sim_plant.c's own build.\n"
            "  sim_plant_state_t: caller sizeof=%zu, sim_plant.c sizeof=%zu\n"
            "  sim_plant_cfg_t:   caller sizeof=%zu, sim_plant.c sizeof=%zu\n"
            "This means at least one linked .obj was compiled against a DIFFERENT\n"
            "sim_plant.h than the others -- a stale object file, an incremental link\n"
            "against a leftover .obj, or a partial manual revert of sim_plant.c/.h\n"
            "while other sources kept the post-WI-1 header. Delete every build/object\n"
            "directory for this harness and rebuild from a fully clean state before\n"
            "trusting any output. See\n"
            "docs/audits/sim_iter_tune_stale_object_triage_2026-09-14.md.\n",
            caller_file, caller_state_size, here_state_size, caller_cfg_size, here_cfg_size);
        fflush(stderr);
        abort();
    }
}

void sim_plant_reset(sim_plant_state_t *state, const sim_plant_cfg_t *cfg)
{
    memset(state, 0, sizeof(*state));
    state->element_c = cfg->ambient_c;
    state->sensor_c = cfg->ambient_c;
    for (int i = 0; i < SIM_PLANT_DELAY_MAX_STEPS; i++) {
        state->delay_ring[i] = cfg->ambient_c;
    }
    for (int i = 0; i < SIM_PLANT_DIST_MAX; i++) state->dist_c[i] = cfg->ambient_c;
    state->dist_src_prev = cfg->ambient_c;
    state->tube_wall_c = cfg->ambient_c;
    state->tube_bead_c = cfg->ambient_c;
    /* WI-1: harmless under SIM_NODE_LEGACY, which never reads these. */
    state->load_c = cfg->ambient_c;
    state->sensor_node_c = cfg->ambient_c;
}

/* ---- Protection tube (SIM_TUBE_TWO_STAGE, docs/sim/TUBE_LAG_STUDY.md) ----
 * Material laws (engineering values, not measured on the owner's tube):
 *   ceramic cp(T) = 1200 - 425 exp(-T/300) J/kgK (alumina/mullite: ~800 at 25 C, ~1140 at 600 C, ~1190 at 1200 C);
 *   K-alloy wire rho 8700 kg/m3, cp = 450 + 0.15 T J/kgK;
 *   air k(T) = 0.0263 (T_K/300)^0.8 W/mK (0.026 at 300 K, 0.095 at 1500 K). */
#define TUBE_SIGMA 5.670374e-8
typedef struct { double od_m, wall_m, rho, eps, hconv, wd_m, weps; } tube_geom_t;
static double tube_f(float v, double d) { return (v > 0.0f) ? (double)v : d; }
static void tube_geom(const sim_plant_cfg_t *p, tube_geom_t *g)
{
    g->od_m = tube_f(p->tube_od_mm, 13.0) * 1e-3;
    g->wall_m = tube_f(p->tube_wall_mm, 2.0) * 1e-3;
    if (g->wall_m > 0.45 * g->od_m) g->wall_m = 0.45 * g->od_m;
    g->rho = tube_f(p->tube_rho_kg_m3, 2800.0);
    g->eps = tube_f(p->tube_eps, 0.7);
    g->hconv = tube_f(p->tube_h_conv_w_m2k, 6.0);
    g->wd_m = tube_f(p->tube_wire_d_mm, 3.26) * 1e-3;
    g->weps = tube_f(p->tube_wire_eps, 0.6);
}
static double tube_cp_cer(double t_c) { return 1200.0 - 425.0 * exp(-(t_c < -50.0 ? -50.0 : t_c) / 300.0); }
static double tube_cp_wire(double t_c) { return 450.0 + 0.15 * (t_c < 0.0 ? 0.0 : t_c); }
static double tube_k_air(double t_c) { double tk = t_c + 273.15; if (tk < 200.0) tk = 200.0; return 0.0263 * pow(tk / 300.0, 0.8); }
static double tube_cw(const tube_geom_t *g, double t_c)
{
    double ro = 0.5 * g->od_m, ri = ro - g->wall_m;
    return g->rho * tube_cp_cer(t_c) * (ro * ro - ri * ri) / (2.0 * ro);
}
static double tube_cb(const tube_geom_t *g, double t_c) { return 8700.0 * tube_cp_wire(t_c) * g->wd_m / 4.0; }
static double tube_h_out(const tube_geom_t *g, double s_c, double w_c)
{
    double sk = s_c + 273.15, wk = w_c + 273.15;
    return g->hconv + TUBE_SIGMA * g->eps * (sk * sk + wk * wk) * (sk + wk);
}
static double tube_h_in(const tube_geom_t *g, double w_c, double b_c)
{
    double di = g->od_m - 2.0 * g->wall_m, ratio = di / g->wd_m;
    if (ratio < 1.05) ratio = 1.05;
    double wk = w_c + 273.15, bk = b_c + 273.15;
    return 2.0 * tube_k_air(0.5 * (w_c + b_c)) / (g->wd_m * log(ratio)) + TUBE_SIGMA * g->weps * (wk * wk + bk * bk) * (wk + bk);
}
void sim_tube_defaults(sim_plant_cfg_t *p)
{
    p->tube_model = SIM_TUBE_TWO_STAGE;
    p->tube_od_mm = 13.0f, p->tube_wall_mm = 2.0f, p->tube_rho_kg_m3 = 2800.0f, p->tube_eps = 0.7f;
    p->tube_h_conv_w_m2k = 6.0f, p->tube_wire_d_mm = 3.26f, p->tube_wire_eps = 0.6f;
}
float sim_tube_tau_wall_s(const sim_plant_cfg_t *p, float t_c)
{
    if (!p || p->tube_model != SIM_TUBE_TWO_STAGE) return NAN;
    tube_geom_t g;
    tube_geom(p, &g);
    return (float)(tube_cw(&g, t_c) / tube_h_out(&g, t_c, t_c));
}
float sim_tube_tau_wire_s(const sim_plant_cfg_t *p, float t_c)
{
    if (!p || p->tube_model != SIM_TUBE_TWO_STAGE) return NAN;
    tube_geom_t g;
    tube_geom(p, &g);
    return (float)(tube_cb(&g, t_c) / tube_h_in(&g, t_c, t_c));
}
/* One tick of the tube: exact exponential sub-steps (unconditionally stable), at least 4 per fastest stage. */
static float tube_step(sim_plant_state_t *st, const sim_plant_cfg_t *p, float src_c, float dt_s)
{
    tube_geom_t g;
    tube_geom(p, &g);
    double S = src_c, W = st->tube_wall_c, B = st->tube_bead_c;
    double tw = tube_cw(&g, W) / tube_h_out(&g, S, W), tb = tube_cb(&g, B) / tube_h_in(&g, W, B);
    double tmin = tw < tb ? tw : tb;
    int n = (int)ceil((double)dt_s / (0.25 * tmin));
    if (n < 1) n = 1;
    if (n > 400) n = 400;
    double h = (double)dt_s / n;
    for (int k = 0; k < n; k++) {
        tw = tube_cw(&g, W) / tube_h_out(&g, S, W);
        W += (S - W) * (1.0 - exp(-h / tw));
        tb = tube_cb(&g, B) / tube_h_in(&g, W, B);
        B += (W - B) * (1.0 - exp(-h / tb));
    }
    st->tube_wall_c = (float)W;
    st->tube_bead_c = (float)B;
    return (float)B;
}

/* Sensor half of the model: transport delay then first-order lag, driven by
 * whatever temperature the thermocouple is actually seeing. Split out from
 * sim_plant_step() so sim_kiln_step() can reuse it with a *different* source
 * temperature per zone -- a detached thermocouple sees chamber air, not the
 * element it is nominally measuring. */
static void sensor_pipeline_step(sim_plant_state_t *state, const sim_plant_cfg_t *cfg, float source_c, float dt_s)
{
    if (cfg->tube_model == SIM_TUBE_TWO_STAGE && dt_s > 0.0f) source_c = tube_step(state, cfg, source_c, dt_s);
    /* Transport delay: push source_c into a ring buffer, read back
     * sensor_delay_s ago. Capacity is fixed (SIM_PLANT_DELAY_MAX_STEPS), so
     * a delay longer than delay_len*dt_s just clamps to the oldest sample
     * available -- acceptable for this module's purpose (falsifying control
     * logic, not modeling transport delay with precision). */
    if (cfg->sensor_dist_stages > 0 && cfg->sensor_delay_s > 0.0f && dt_s > 0.0f) {
        /* distributed sheath lag: N equal lags, tau = delay / N, exact discretisation (the first stage is fed the source, each next stage the one before) */
        int n = cfg->sensor_dist_stages > SIM_PLANT_DIST_MAX ? SIM_PLANT_DIST_MAX : (int)cfg->sensor_dist_stages;
        /* first-order hold per stage (the input is taken as linear across the step), so the chain keeps its mean delay instead of gaining dt/2 per stage */
        const double tau = (double)cfg->sensor_delay_s / (double)n, e = exp(-(double)dt_s / tau);
        double x0 = (double)state->dist_src_prev, x1 = (double)source_c;
        for (int k = 0; k < n; k++) {
            const double y0 = (double)state->dist_c[k], s = (x1 - x0) / (double)dt_s;
            const double y1 = e * y0 + (1.0 - e) * x0 + s * ((double)dt_s - tau * (1.0 - e));
            state->dist_c[k] = (float)y1;
            x0 = y0, x1 = y1;
        }
        state->dist_src_prev = source_c;
        float chain_c = (float)x1;
        if (cfg->sensor_lag_tau_s > 0.0f) state->sensor_c += (dt_s / (cfg->sensor_lag_tau_s + dt_s)) * (chain_c - state->sensor_c);
        else state->sensor_c = chain_c;
        return;
    }
    int delay_steps = (dt_s > 0.0f) ? (int)(cfg->sensor_delay_s / dt_s + 0.5f) : 0;
    if (delay_steps < 0) delay_steps = 0;
    if (delay_steps >= SIM_PLANT_DELAY_MAX_STEPS) {
        delay_steps = SIM_PLANT_DELAY_MAX_STEPS - 1;
        /* sec 6.1: make the clamp loud. Sticky for the run -- a driver
         * checks this once at run end, not every tick. */
        state->delay_truncated = true;
    }

    state->delay_ring[state->delay_head] = source_c;
    if (state->delay_len < SIM_PLANT_DELAY_MAX_STEPS) {
        state->delay_len++;
    }
    int read_index = state->delay_head - delay_steps;
    while (read_index < 0) {
        read_index += SIM_PLANT_DELAY_MAX_STEPS;
    }
    float delayed_c = (delay_steps < state->delay_len) ? state->delay_ring[read_index] : cfg->ambient_c;
    state->delay_head = (state->delay_head + 1) % SIM_PLANT_DELAY_MAX_STEPS;

    /* First-order lag on top of the delay -- the thermocouple's own thermal
     * mass smooths a step change rather than reporting it instantly. */
    if (cfg->sensor_lag_tau_s > 0.0f) {
        float alpha = dt_s / (cfg->sensor_lag_tau_s + dt_s);
        state->sensor_c += alpha * (delayed_c - state->sensor_c);
    } else {
        state->sensor_c = delayed_c;
    }
}

void sim_plant_step(sim_plant_state_t *state, const sim_plant_cfg_t *cfg, float duty, float dt_s)
{
    if (duty < 0.0f) duty = 0.0f;
    if (duty > 1.0f) duty = 1.0f;

    /* Element thermal balance: energy in from the heater minus energy lost
     * to ambient, divided by thermal mass -> dT/dt. Forward Euler -- fine at
     * the small dt_s (<=10s) this is meant to be driven at; not intended for
     * dt_s large enough to make this model itself go unstable. */
    float power_in_w = duty * cfg->heater_power_w;
    float power_loss_w = cfg->loss_coeff_w_per_c * (state->element_c - cfg->ambient_c);
    float d_temp_c = (power_in_w - power_loss_w) / cfg->thermal_mass_j_per_c * dt_s;
    state->element_c += d_temp_c;

    sensor_pipeline_step(state, cfg, state->element_c, dt_s);
}

/* ------------------------------ WI-1 ------------------------------------
 * Three-node model (SCENARIO_SIMULATION.md sec 2.1). Opt-in via
 * cfg->node_model == SIM_NODE_THREE; sim_plant_step() above is completely
 * untouched and remains the SIM_NODE_LEGACY path. */
/* Shared by sim_plant_three_node_step() and sim_kiln_step() (credibility-gate
 * dwell-peak work, docs/audits/credibility_gate_dwell_peak_2026-10-07.md):
 * computes the E/L/S deltas from one common snapshot, WITHOUT applying them,
 * so sim_kiln_step() can compute every zone's deltas before mutating any.
 * extra_in_w is power added to the ELEMENT balance beyond the zone's own
 * duty*heater_power_w -- neighbour-duty coupling minus any radiative loss in
 * sim_kiln_step(); 0 for the single-zone step, which keeps that path
 * bit-identical to before this helper existed (adding +0.0f is exact). */
static void three_node_deltas(const sim_plant_state_t *state, const sim_plant_cfg_t *cfg, float duty,
                              float extra_in_w, float dt_s, float *dE, float *dL, float *dS)
{
    if (duty < 0.0f) duty = 0.0f;
    if (duty > 1.0f) duty = 1.0f;

    float E = state->element_c;
    float L = state->load_c;
    float S = state->sensor_node_c;
    float Tamb = cfg->ambient_c;

    float c_l = cfg->c_l_j_per_c * ((cfg->load_mass_mult > 0.0f) ? cfg->load_mass_mult : 1.0f);
    if (cfg->c_l_fixed_j_per_c > 0.0f) c_l += cfg->c_l_fixed_j_per_c;

    float g_s = (cfg->sensor_tau_s > 0.0f) ? (cfg->c_s_j_per_c / cfg->sensor_tau_s) : 0.0f;
    float g_se = g_s * cfg->sensor_bias_p;
    float g_sl = g_s * (1.0f - cfg->sensor_bias_p);

    float p_in_w = duty * cfg->heater_power_w + extra_in_w;

    *dE = (p_in_w - cfg->g_el_w_per_c * (E - L) - cfg->g_ea_w_per_c * (E - Tamb)) / cfg->c_e_j_per_c * dt_s;
    *dL = (cfg->g_el_w_per_c * (E - L) - cfg->g_la_w_per_c * (L - Tamb)) / c_l * dt_s;
    *dS = (g_se * (E - S) + g_sl * (L - S)) / cfg->c_s_j_per_c * dt_s;
}

void sim_plant_three_node_step(sim_plant_state_t *state, const sim_plant_cfg_t *cfg, float duty, float dt_s)
{
    /* Computed from the common snapshot (E, L, S) -- order of the three
     * balance equations cannot matter because none reads a field already
     * mutated by another. */
    float dE, dL, dS;
    three_node_deltas(state, cfg, duty, 0.0f, dt_s, &dE, &dL, &dS);

    state->element_c += dE;
    state->load_c += dL;
    state->sensor_node_c += dS;

    /* Existing transport-delay ring + first-order sensor lag, reused
     * unchanged, applied to the sensor NODE (S) rather than to the element,
     * per sec 2.1's compatibility contract. */
    sensor_pipeline_step(state, cfg, state->sensor_node_c, dt_s);
}

/* -------------------- WI-1 decomposition helper -------------------------
 * See sim_plant.h's sim_plant_decompose_three_node() comment and
 * docs/audits/three_node_decomposition_helper_2026-09-14.md for the
 * derivation. Summary of the algebra:
 *
 * Steady state of the (E,L) pair at duty=1, Tamb=0 (WLOG, since the model is
 * linear in theta=T-Tamb): with G_a = G_ea+G_la, G_ea=phi*G_a, G_la=(1-phi)*G_a,
 * G_el = G_a/Bi:
 *
 *   K = Pmax / [ G_a * (1 + phi*(1-phi)*Bi) ]
 *
 * Fixing Pmax = k (same free-scale convention as sim_plant_from_zone_cfg())
 * pins G_a = 1 / (1 + phi*(1-phi)*Bi).
 *
 * With C_e = C_l = C, the (E,L) state matrix's characteristic equation in
 * x = C*lambda is:
 *
 *   x^2 + (2*G_el+G_a)*x + (G_el*G_a + G_ea*G_la) = 0
 *
 * whose discriminant reduces algebraically to 4*G_el^2 + (G_ea-G_la)^2 -- a
 * sum of squares, so always >= 0 (real poles, no complex/oscillatory case to
 * refuse) and strictly less than (2*G_el+G_a)^2 whenever G_el>0 (so both
 * roots are strictly negative -- stable). The larger (less negative) root
 * x_slow is the dominant pole; C = -x_slow * tau_s pins the capacity that
 * makes that pole land exactly on the target tau. */
bool sim_plant_decompose_three_node(const sim_plant_decompose_req_t *req, sim_plant_cfg_t *out)
{
    if (!req || !out) return false;
    if (!isfinite(req->k) || !isfinite(req->tau_s) || req->k <= 0.0f || req->tau_s <= 0.0f) return false;
    if (!(req->bi > 0.0f) || !isfinite(req->bi)) return false; /* Bi<=0 -> g_el infinite; refuse, don't clamp */
    if (!isfinite(req->phi) || req->phi < 0.0f || req->phi > 1.0f) return false;

    double bi = (double)req->bi;
    double phi = (double)req->phi;
    double k = (double)req->k;
    double tau = (double)req->tau_s;

    double g_a = 1.0 / (1.0 + phi * (1.0 - phi) * bi);
    double g_el = g_a / bi;
    double g_ea = phi * g_a;
    double g_la = (1.0 - phi) * g_a;

    double b = 2.0 * g_el + g_a;
    double disc = 4.0 * g_el * g_el + (g_ea - g_la) * (g_ea - g_la); /* == b^2 - 4*(g_el*g_a+g_ea*g_la) */
    if (disc < 0.0) return false; /* unreachable given the algebra above; defence in depth */
    double sqrt_disc = sqrt(disc);
    double x_slow = (-b + sqrt_disc) / 2.0;
    if (!(x_slow < 0.0)) return false; /* unreachable given g_el>0; defence in depth */

    double c = -x_slow * tau;
    if (!(c > 0.0) || !isfinite(c)) return false;

    out->heater_power_w = (float)k;
    out->c_e_j_per_c = (float)c;
    out->c_l_j_per_c = (float)c;
    out->g_el_w_per_c = (float)g_el;
    out->g_ea_w_per_c = (float)g_ea;
    out->g_la_w_per_c = (float)g_la;
    return true;
}

/* ---------------------------- sim_kiln ---------------------------------- */

/* What a thermocouple that fell out of the kiln body but is still wired up
 * actually sees: mostly chamber air, weakly warmed by the element it used to
 * be clamped to. Not zero coupling -- a detached TC dangling in a hot
 * chamber does drift up -- but far too little to track a firing, which is
 * exactly the signature guard 1 exists to catch. */
#define DETACHED_TC_COUPLING 0.05f

void sim_kiln_reset(sim_kiln_state_t *state, sim_kiln_cfg_t *cfg)
{
    memset(state, 0, sizeof(*state));
    state->rng = 0x1234567u;

    if (cfg->zone_count < 0) cfg->zone_count = 0;
    if (cfg->zone_count > SIM_KILN_MAX_ZONES) cfg->zone_count = SIM_KILN_MAX_ZONES;

    /* An all-zero sensor_map is the "caller didn't set one" case, not "every
     * zone reads channel 0" -- fill the identity map. A caller that really
     * wants every zone on one sensor sets it explicitly after reset. */
    bool map_all_zero = true;
    for (int i = 0; i < cfg->zone_count; i++) {
        if (cfg->sensor_map[i] != 0) { map_all_zero = false; break; }
    }
    if (map_all_zero) {
        for (int i = 0; i < SIM_KILN_MAX_ZONES; i++) cfg->sensor_map[i] = i;
    }

    for (int i = 0; i < cfg->zone_count; i++) {
        sim_plant_reset(&state->zone[i], &cfg->zone[i].plant);
    }
    if (cfg->ok4.on) for (int i = 0; i < SIM_OK4_N; i++) state->ok4_t[i] = (double)cfg->zone[0].plant.ambient_c;
    state->ok4_one_zone = cfg->ok4.on && cfg->ok4.one_zone;
    state->supply_mult = 1.0f;
    state->supply_rng = cfg->supply_walk_seed ? cfg->supply_walk_seed : 0x5eed1234u;
    for (int i = 0; i < SIM_KILN_MAX_ZONES; i++) state->weak_fraction[i] = 1.0f;
}

void sim_kiln_inject_fault(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, int zone, sim_zone_fault_t fault)
{
    if (zone < 0 || zone >= cfg->zone_count) return;
    state->fault[zone] = fault;
    if (fault == SIM_ZONE_FAULT_TC_FROZEN) {
        state->frozen_c[zone] = state->zone[zone].sensor_c;
    }
}

void sim_kiln_inject_element_weak(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, int zone, float fraction)
{
    if (zone < 0 || zone >= cfg->zone_count) return;
    if (!(fraction >= 0.0f)) fraction = 0.0f;
    if (fraction > 1.0f) fraction = 1.0f;
    state->weak_fraction[zone] = fraction;
}

/* Power fraction a zone's commanded duty is scaled by (S1). 1.0 unless the
 * zone is weak (weak_fraction < 1), so the SOURCE path multiplies nothing. */
static float weak_scale(const sim_kiln_state_t *state, int i)
{
    return state ? state->weak_fraction[i] : 1.0f;
}

/* Supply-walk advance: one call per sim_kiln_step(), own RNG. */
static void supply_walk_step(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, float dt_s)
{
    float amp = cfg->supply_walk_amp;
    if (!(amp > 0.0f)) return;
    float sum = 0.0f;
    for (int k = 0; k < 4; k++) {
        state->supply_rng = state->supply_rng * 1664525u + 1013904223u;
        sum += (float)((state->supply_rng >> 8) & 0xffffu) / 65535.0f;
    }
    float z = (sum - 2.0f) * 1.7320508f; /* var(sum of 4 U) = 1/3 -> unit variance */
    float m = state->supply_mult + amp * sqrtf(dt_s / 3600.0f) * z;
    if (m < 1.0f - 2.0f * amp) m = 1.0f - 2.0f * amp;
    if (m > 1.0f + 2.0f * amp) m = 1.0f + 2.0f * amp;
    state->supply_mult = m;
}

/* Kahan-compensated v += d (carry c). */
static void kahan_add(float *v, float *c, float d)
{
    float y = d - *c;
    float t = *v + y;
    *c = (t - *v) - y;
    *v = t;
}


/* owner_real plant-mismatch study (docs/sim/OWNER_REAL_PRESET.md phase 3), default off: the total loss to ambient is multiplied by a factor
 * rising linearly from 1 at 900 C to g_mm_loss_hi at 1300 C (element temperature), and the element power falls linearly from 1 at 20 C to
 * g_mm_pow_hi at 1300 C. 1.0 / 1.0 = the unmodified plant (bit-identical path). */
static float g_mm_loss_hi = 1.0f, g_mm_pow_hi = 1.0f;
void sim_kiln_set_mismatch(float loss_hi, float power_hi) { g_mm_loss_hi = loss_hi > 0.0f ? loss_hi : 1.0f, g_mm_pow_hi = power_hi > 0.0f ? power_hi : 1.0f; }
static double mm_loss_mult(double t)
{
    double x = (t - 900.0) / 400.0;
    x = x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
    return 1.0 + ((double)g_mm_loss_hi - 1.0) * x;
}
static double mm_pow_mult(double t)
{
    double x = (t - 20.0) / 1280.0;
    x = x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
    return 1.0 + ((double)g_mm_pow_hi - 1.0) * x;
}
/* ---- ownerkiln round 4 plant (docs/sim/OWNERKILN_MODEL.md; port of docs/sim/data/ownerkiln/fit/model.py, which is the specification and the source of the fitted values) ----
 * One coupled implicit system per sim_kiln_step. Everything here runs only when cfg->ok4.on. */
#define OK4_SIG 5.670e-8                 /* Stefan-Boltzmann as props.py: 5.670e-8 (the tube keeps TUBE_SIGMA) */
#define OK4_D_IN 0.584                   /* chamber diameter, m (owner's dimensions) */
#define OK4_H_IN 0.737                   /* chamber height, m */
static const double k_ok4_k_t[8] = {0.0, 200.0, 400.0, 600.0, 800.0, 1000.0, 1200.0, 1400.0};
static const double k_ok4_k_v[8] = {0.110, 0.120, 0.135, 0.150, 0.165, 0.185, 0.205, 0.225};   /* K-23 class brick conductivity, W/mK (published 0.12 to 0.20 over 260 to 1100 C; +-25 % prior) */
static const double k_ok4_cp_t[7] = {0.0, 200.0, 400.0, 600.0, 800.0, 1000.0, 1400.0};
static const double k_ok4_cp_v[7] = {820.0, 930.0, 1000.0, 1050.0, 1090.0, 1120.0, 1160.0};    /* aluminosilicate brick cp, J/kgK */
static const double k_ok4_fcp_v[7] = {750.0, 900.0, 1000.0, 1060.0, 1100.0, 1130.0, 1170.0};   /* cordierite furniture cp, J/kgK */
#define OK4_RHO 500.0                    /* brick density kg/m3 (K-23 class 480 to 530) */

static double ok4_interp(const double *x, const double *y, int n, double v)
{
    if (v <= x[0]) return y[0];
    if (v >= x[n - 1]) return y[n - 1];
    int i = 0;
    while (v > x[i + 1]) i++;
    return y[i] + (y[i + 1] - y[i]) * (v - x[i]) / (x[i + 1] - x[i]);
}
static double ok4_k_brick(double t, double scale, double hi)
{
    double k = ok4_interp(k_ok4_k_t, k_ok4_k_v, 8, t);
    if (hi != 1.0 && t > 600.0) { const double k6 = ok4_interp(k_ok4_k_t, k_ok4_k_v, 8, 600.0); k = k6 + hi * (k - k6); }
    return scale * k;
}
static double ok4_h_out(const sim_ok4_cfg_t *o, double ta, double ts, double hmul)
{
    double dt = ts - ta;
    if (dt < 0.1) dt = 0.1;
    const double hc = 1.42 * pow(dt / 0.74, 0.25) * hmul;
    const double tk = ts + 273.15, ak = ta + 273.15;
    return hc + o->eps_skin * OK4_SIG * (tk * tk * tk * tk - ak * ak * ak * ak) / dt;
}
static double ok4_skin_est(const sim_ok4_cfg_t *o, double ta, double t3, double gl, double a, double hmul)
{
    double ts = ta + 0.3 * (t3 - ta);
    for (int i = 0; i < 3; i++) { const double ha = ok4_h_out(o, ta, ts, hmul) * a; ts = (gl * t3 + ha * ta) / (gl + ha); }
    return ts;
}
/* (T^4 - Ta^4) / (T - Ta) with the extrapolation knob: above 600 C the growth over the 600 C value is scaled by xgrow */
static double ok4_rad_g(const sim_ok4_cfg_t *o, double ta, double t)
{
    const double ak = ta + 273.15;
    double q;
    const double f6 = pow(600.0 + 273.15, 4.0) - ak * ak * ak * ak, f = pow(t + 273.15, 4.0) - ak * ak * ak * ak;
    if (t > 600.0 && (o->xgrow != 1.0 || (o->xg950 > 0.0 && o->xg950 != 1.0))) {
        if (o->xg950 > 0.0 && o->xg950 != 1.0) { /* ownerkiln2: the growth above 950 C scaled once more (xgrow x xg950) */
            const double f95 = pow(950.0 + 273.15, 4.0) - ak * ak * ak * ak;
            q = f6 + o->xgrow * ((t < 950.0 ? f : f95) - f6) + (t > 950.0 ? o->xgrow * o->xg950 * (f - f95) : 0.0);
        } else q = f6 + o->xgrow * (f - f6);
    } else q = f;
    return q / fmax(t - ta, 1e-6);
}

typedef struct { int z, base; double kmul, hmul; bool planar_rad; } ok4_slab_t;
static void ok4_slabs(const sim_ok4_cfg_t *o, ok4_slab_t s[5])
{
    for (int z = 0; z < 3; z++) s[z] = (ok4_slab_t){z, 6 + SIM_OK4_NW * z, 1.0, 1.0, false};
    s[3] = (ok4_slab_t){0, 6 + 3 * SIM_OK4_NW, o->floor_k_mult, 0.6, true};
    s[4] = (ok4_slab_t){2, 6 + 4 * SIM_OK4_NW, o->lid_k_mult, 1.3, true};
}
typedef struct { double w[SIM_OK4_NW], ae[5][SIM_OK4_NW + 1], vol[5][SIM_OK4_NW]; } ok4_geom_t;
static void ok4_geom(const sim_ok4_cfg_t *o, ok4_geom_t *g)
{
    double sum = 0.0;
    for (int k = 0; k < SIM_OK4_NW; k++) { g->w[k] = pow(5.0, (double)k / (SIM_OK4_NW - 1)); sum += g->w[k]; } /* geomspace(1, 5, 8) */
    for (int k = 0; k < SIM_OK4_NW; k++) g->w[k] = g->w[k] / sum * o->wall_m;
    const double r1 = OK4_D_IN / 2.0, hs = OK4_H_IN / 3.0, acap = 3.141592653589793 * OK4_D_IN * OK4_D_IN / 4.0, pi = 3.141592653589793;
    double x[SIM_OK4_NW + 1];
    x[0] = 0.0;
    for (int k = 0; k < SIM_OK4_NW; k++) x[k + 1] = x[k] + g->w[k];
    for (int s = 0; s < 3; s++)
        for (int k = 0; k <= SIM_OK4_NW; k++) {
            const double r = r1 + x[k];
            g->ae[s][k] = 2.0 * pi * r * hs;
            if (k < SIM_OK4_NW) { const double r2 = r1 + x[k + 1]; g->vol[s][k] = pi * (r2 * r2 - r * r) * hs; }
        }
    for (int s = 3; s < 5; s++)
        for (int k = 0; k <= SIM_OK4_NW; k++) { g->ae[s][k] = acap; if (k < SIM_OK4_NW) g->vol[s][k] = acap * g->w[k]; }
}

/* The section behind view (state->zone[]) index v: the identity for every plant but the one-zone ownerkiln, where view 0 is the thermocouple's section and views 1, 2 the other two in order. */
static int ok4_view_node(const sim_ok4_cfg_t *o, int v)
{
    if (!o->one_zone) return v;
    if (v == 0) return o->tc_node;
    int k = 0;
    for (int n = 0; n < 3; n++) {
        if (n == o->tc_node) continue;
        if (++k == v) return n;
    }
    return v;
}

/* One backward-Euler step of the whole ok4 plant, dt seconds, the zones' heater power p_w[3] (W) held over the step. */
static void ok4_step(sim_kiln_state_t *st, const sim_kiln_cfg_t *cfg, const double p_w[3], double dt)
{
    const sim_ok4_cfg_t *o = &cfg->ok4;
    enum { N = SIM_OK4_N };
    static double A[N][N];
    double b[N], g_amb[N], C[N], T[N];
    const double ta = (double)cfg->zone[0].plant.ambient_c;
    ok4_geom_t g;
    ok4_slab_t sl[5];
    ok4_geom(o, &g);
    ok4_slabs(o, sl);
    memcpy(T, st->ok4_t, sizeof(T));
    memset(A, 0, sizeof(A));
    memset(g_amb, 0, sizeof(g_amb));
#define OK4_LINK(i, j, gg) do { const double gv = (gg); A[i][i] += gv; A[j][j] += gv; A[i][j] -= gv; A[j][i] -= gv; } while (0)
    for (int z = 0; z < 3; z++) {
        C[z] = o->c_face_j_per_k;
        const double mz = o->mass_j_per_k * o->mass_share[z];
        C[3 + z] = fmax(mz, 1.0) * ok4_interp(k_ok4_cp_t, k_ok4_fcp_v, 7, T[3 + z]) / ok4_interp(k_ok4_cp_t, k_ok4_fcp_v, 7, 600.0);
    }
    for (int z = 0; z < 3; z++) { /* the optional slow store (ownerkiln3); with slow_j_per_k 0 the node is isolated and keeps its temperature */
        const int iS = SIM_OK4_SLOW + z;
        const double cz = o->slow_j_per_k * o->mass_share[z];
        C[iS] = cz > 0.0 ? cz : 1.0;
        if (cz > 0.0 && o->slow_tau_s > 0.0) OK4_LINK(3 + z, iS, cz / o->slow_tau_s);
    }
    for (int s = 0; s < 5; s++) {
        const int h = sl[s].z, i0 = sl[s].base;
        const double km = sl[s].kmul;
        const double *Ts = &T[i0];
        double gh = ok4_k_brick(0.5 * (T[h] + Ts[0]), km, o->hiloss) * g.ae[s][0] / (0.5 * g.w[0]);
        if (sl[s].planar_rad) {
            const double tm = 0.5 * (T[h] + Ts[0]) + 273.15;
            const double gr = g.ae[s][0] * (5.0 + 4.0 * 0.8 * OK4_SIG * tm * tm * tm);
            gh = 1.0 / (1.0 / gh + 1.0 / gr);
        }
        OK4_LINK(h, i0, gh);
        for (int k = 0; k < SIM_OK4_NW - 1; k++) {
            const double gm = ok4_k_brick(0.5 * (Ts[k + 1] + Ts[k]), km, o->hiloss) * g.ae[s][k + 1] / (0.5 * (g.w[k + 1] + g.w[k]));
            OK4_LINK(i0 + k, i0 + k + 1, gm);
        }
        const double gl = ok4_k_brick(Ts[SIM_OK4_NW - 1], km, o->hiloss) * g.ae[s][SIM_OK4_NW] / (0.5 * g.w[SIM_OK4_NW - 1]);
        const double ts = ok4_skin_est(o, ta, Ts[SIM_OK4_NW - 1], gl, g.ae[s][SIM_OK4_NW], sl[s].hmul);
        const double hs = ok4_h_out(o, ta, ts, sl[s].hmul);
        g_amb[i0 + SIM_OK4_NW - 1] += 1.0 / (1.0 / gl + 1.0 / (hs * g.ae[s][SIM_OK4_NW]));
        for (int k = 0; k < SIM_OK4_NW; k++) C[i0 + k] = OK4_RHO * (o->wall_rho_mult > 0.0 ? o->wall_rho_mult : 1.0) * ok4_interp(k_ok4_cp_t, k_ok4_cp_v, 7, Ts[k]) * g.vol[s][k];
    }
    for (int z = 0; z < 3; z++) {
        const double mz = o->mass_j_per_k * o->mass_share[z];
        const double tm = 0.5 * (T[z] + T[3 + z]) + 273.15, am = o->am_m2_per_kjk * mz / 1e3;
        OK4_LINK(z, 3 + z, fmax(am, 1e-3) * (5.0 + 4.0 * 0.85 * OK4_SIG * tm * tm * tm));
    }
    if (o->a_rad_m2 > 0.0) g_amb[2] += o->a_rad_m2 * OK4_SIG * ok4_rad_g(o, ta, T[2]);
    {
        const double acap = 3.141592653589793 * OK4_D_IN * OK4_D_IN / 4.0;
        for (int z = 0; z < 2; z++) {
            const double tm = 0.5 * (T[z] + T[z + 1]) + 273.15;
            OK4_LINK(z, z + 1, acap * (o->hx_w_m2k + o->fx * 4.0 * OK4_SIG * tm * tm * tm));
        }
    }
    for (int i = 0; i < N; i++) A[i][i] += g_amb[i];
    double G = o->g_inf_w_per_k;
    if (G > 0.0 && T[0] > 600.0 && o->xg950 > 0.0 && o->xg950 != 1.0) /* ownerkiln2: growth above 600 C scaled by xgrow, above 950 C by xgrow x xg950 */
        G = G * (600.0 - ta + o->xgrow * (fmin(T[0], 950.0) - 600.0) + o->xgrow * o->xg950 * fmax(T[0] - 950.0, 0.0)) / (T[0] - ta);
    else if (G > 0.0 && T[0] > 600.0 && o->xgrow != 1.0) G = G * (600.0 - ta + o->xgrow * (T[0] - 600.0)) / (T[0] - ta); /* extrapolation bracket: growth above 600 C scaled by xgrow */
    if (G > 0.0) { /* infiltration: ambient air enters the bottom zone, rises through mid and top, leaves at the top zone temperature */
        A[0][0] += G; g_amb[0] += G;
        A[1][1] += G; A[1][0] -= G;
        A[2][2] += G; A[2][1] -= G;
    }
    for (int i = 0; i < N; i++) { A[i][i] += C[i] / dt; b[i] = C[i] / dt * T[i] + g_amb[i] * ta; }
    for (int z = 0; z < 3; z++) { /* convective plume: a share of the zone's heater power is delivered to the zone above; the top zone keeps its own */
        const double tk = T[z] + 273.15, pl = o->beta0 * 8.0 / (8.0 + 4.0 * 0.8 * OK4_SIG * tk * tk * tk);
        b[z] += p_w[z] * (1.0 - pl);
        if (z < 2) b[z + 1] += pl * p_w[z]; else b[2] += pl * p_w[2];
    }
    /* Gaussian elimination without pivoting: the matrix is a diagonally dominant M-matrix (capacity over dt on the diagonal) */
    for (int c = 0; c < N; c++) {
        const double d = A[c][c];
        for (int r = c + 1; r < N; r++) {
            const double f = A[r][c] / d;
            if (f == 0.0) continue;
            for (int j = c; j < N; j++) A[r][j] -= f * A[c][j];
            b[r] -= f * b[c];
        }
    }
    for (int c = N - 1; c >= 0; c--) {
        double s = b[c];
        for (int j = c + 1; j < N; j++) s -= A[c][j] * b[j];
        b[c] = s / A[c][c];
    }
    memcpy(st->ok4_t, b, sizeof(b));
#undef OK4_LINK
    for (int z = 0; z < 3; z++) { /* the three-node views the harnesses and the sensor pipeline read (one_zone: view 0 = the thermocouple's section) */
        const int n = ok4_view_node(o, z);
        st->zone[z].element_c = (float)st->ok4_t[n];
        st->zone[z].sensor_node_c = (float)st->ok4_t[n];
        st->zone[z].load_c = (float)st->ok4_t[3 + n];
    }
}

void sim_ok4_skin_c(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, double out[5])
{
    const sim_ok4_cfg_t *o = &cfg->ok4;
    ok4_geom_t g;
    ok4_slab_t sl[5];
    ok4_geom(o, &g);
    ok4_slabs(o, sl);
    const double ta = (double)cfg->zone[0].plant.ambient_c;
    for (int s = 0; s < 5; s++) {
        const double t3 = state->ok4_t[sl[s].base + SIM_OK4_NW - 1];
        const double gl = ok4_k_brick(t3, sl[s].kmul, o->hiloss) * g.ae[s][SIM_OK4_NW] / (0.5 * g.w[SIM_OK4_NW - 1]);
        out[s] = ok4_skin_est(o, ta, t3, gl, g.ae[s][SIM_OK4_NW], sl[s].hmul);
    }
}

/* Heater power of every zone for this step (W): relay state u x rated power x the temperature factor of the hot-face current, faults and weak elements applied as in the other plants. */
static void ok4_power(const sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, const float *duty, double p_w[3])
{
    const bool one = cfg->ok4.one_zone; /* the one relay (duty[0], fault[0], weak_fraction[0]) drives every element group */
    for (int z = 0; z < 3; z++) {
        const int q = one ? 0 : z;
        float u = duty ? duty[q] : 0.0f;
        if (u < 0.0f) u = 0.0f;
        if (u > 1.0f) u = 1.0f;
        if (state->fault[q] == SIM_ZONE_FAULT_ELEMENT_DEAD) u = 0.0f;
        if (state->fault[q] == SIM_ZONE_FAULT_RELAY_WELDED) u = 1.0f;
        double th = state->ok4_t[z];
        if (th > 1400.0) th = 1400.0;
        double f = 1.0 - cfg->ok4.power_slope_per_c[z] * th;
        if (f < 0.0) f = 0.0;
        double p = (double)u * (double)cfg->zone[q].plant.heater_power_w * (one ? cfg->ok4.one_zone_share[z] : 1.0) * f;
        if (state->weak_fraction[q] != 1.0f) p *= (double)state->weak_fraction[q];
        if (cfg->supply_walk_amp > 0.0f) p *= (double)state->supply_mult;
        p_w[z] = p;
    }
}
/* Steady state at a held duty by relaxation (long implicit steps), used by set_steady / steady_state: the ok4 plant has no closed-form steady state. */
static void ok4_relax(sim_kiln_state_t *st, const sim_kiln_cfg_t *cfg, const float *duty)
{
    double p[3], prev[SIM_OK4_N];
    for (int it = 0; it < 4000; it++) {
        memcpy(prev, st->ok4_t, sizeof(prev));
        ok4_power(st, cfg, duty, p);
        ok4_step(st, cfg, p, 900.0);
        double d = 0.0;
        for (int i = 0; i < SIM_OK4_N; i++) d = fmax(d, fabs(st->ok4_t[i] - prev[i]));
        if (d < 1e-4) break;
    }
}

static void sim_kiln_thermal_step(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, const float *duty, float dt_s);
static void sim_kiln_sensor_step(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, float dt_s);

/* Explicit Euler on the element node is stable for dt < 2 C_e/(g_el + g_ea + 4 k T^3); sub-step when
 * dt exceeds half of the smallest such time constant (a small kiln's element pole can be a few seconds).
 * Only the thermal deltas and their apply are sub-stepped; the sensor pipeline (delay ring), the rng
 * and the supply walk run ONCE per outer tick with the full dt_s, so a change of n during a heat-up
 * cannot re-space the delay ring. A plant whose poles are all >= 2 dt takes exactly one sub-step:
 * bit-identical to before. A stiffness needing more than 64 sub-steps sets state->substep_capped. */

/* TCNOISE study (docs/sim/TCNOISE_STUDY.md), host only, DEFAULT OFF. KILN_TCNOISE="zone,A_off,B_on,tau_s[,T0[,seed]]": the reading of that physical zone carries an additive x that follows the zone's own relay:
 * relay opens -> x = -A (A_off C, +-25 % per edge) at once; relay closes -> x = +B (B_on C median, 20 % of edges 4 x larger), then decays with tau_s; x is scaled by a ramp of the true sensor temperature from T0 to T0+10 C
 * (default T0 = 940 C, the real onset lies between 846 and 946 C). Real numbers (measured on the owner's kiln 2026-12-26): A 11, B 2.5 (median first sample after closing), tau 15 s. */
/* TCNOISE two-level model (2026-12-26 correction, docs/sim/TCNOISE_STUDY.md section 8): KILN_TCNOISE_LEVEL="zone,H0,H1,decay_s[,T0[,seed]]". The RAW reading (the value the executor and the Pico get,
 * before the executor's lag compensation) is H(t) higher while the zone's own relay is closed and exact while it is open: a two-level offset that follows the relay within one sample and stays flat
 * (what the owner kiln's raw reading does). H falls linearly from H0 at the onset (true sensor temperature reaching T0, default 940 C) to H1 after decay_s (8 C falling to 1.5 C in 7200 s; or
 * H0 = H1 for a constant step); each edge draws its own scale 0.75 to 1.25 (the seed selects the draw). */
static struct { int init, zone, level; float a, b, tau, t0, h0, h1, decay_s, age_s, scale; uint32_t seed; } g_tcn;
static void tcn_init(void)
{
    g_tcn.init = 1, g_tcn.zone = -1;
    const char *e = getenv("KILN_TCNOISE");
    const char *lv = getenv("KILN_TCNOISE_LEVEL");
    if ((!e || !*e) && lv && *lv) {
        double h0 = 8, h1 = 1.5, dec = 7200, t0 = 940, seed = 77; int z = 2;
        if (sscanf(lv, "%d,%lf,%lf,%lf,%lf,%lf", &z, &h0, &h1, &dec, &t0, &seed) < 1) return;
        g_tcn.level = 1, g_tcn.zone = z, g_tcn.h0 = (float)h0, g_tcn.h1 = (float)h1, g_tcn.decay_s = (float)(dec > 1 ? dec : 1), g_tcn.t0 = (float)t0, g_tcn.seed = (uint32_t)seed, g_tcn.scale = 1.0f;
        return;
    }
    if (!e || !*e) return;
    double a = 11, b = 2.5, tau = 15, t0 = 940, seed = 77; int z = 2;
    if (sscanf(e, "%d,%lf,%lf,%lf,%lf,%lf", &z, &a, &b, &tau, &t0, &seed) < 1) return;
    g_tcn.zone = z, g_tcn.a = (float)a, g_tcn.b = (float)b, g_tcn.tau = (float)tau, g_tcn.t0 = (float)t0, g_tcn.seed = (uint32_t)seed;
}
static float tcn_unit(sim_kiln_state_t *s) { s->tcn_rng = s->tcn_rng * 1664525u + 1013904223u; return (float)((s->tcn_rng >> 8) & 0xFFFFFF) / 16777216.0f; }
static void tcn_step(sim_kiln_state_t *s, const sim_kiln_cfg_t *cfg, const float *duty, float dt_s)
{
    if (!g_tcn.init) tcn_init();
    const int z = g_tcn.zone;
    if (z < 0 || z >= cfg->zone_count || !duty) return;
    if (s->tcn_rng == 0) s->tcn_rng = g_tcn.seed ? g_tcn.seed : 77u;
    const bool on = (cfg->ok4.on && cfg->ok4.one_zone ? duty[0] : duty[z]) > 0.5f;
    float ramp = (s->zone[z].sensor_c - g_tcn.t0) / 10.0f; ramp = ramp < 0.0f ? 0.0f : (ramp > 1.0f ? 1.0f : ramp);
    if (!s->tcn_have_prev[z]) s->tcn_have_prev[z] = true, s->tcn_prev_on[z] = on;
    if (g_tcn.level) {
        if (ramp > 0.0f) g_tcn.age_s += dt_s;
        const float frac = g_tcn.age_s >= g_tcn.decay_s ? 1.0f : g_tcn.age_s / g_tcn.decay_s;
        const float h = g_tcn.h0 + (g_tcn.h1 - g_tcn.h0) * frac;
        s->tcn_edge_now = (on != s->tcn_prev_on[z]);
        if (on != s->tcn_prev_on[z]) { s->tcn_edges++; g_tcn.scale = 0.75f + 0.5f * tcn_unit(s); s->tcn_prev_on[z] = on; }
        float tgt = on ? h * g_tcn.scale * ramp : 0.0f;
        /* ONEZONE-G1 review: KILN_TCNOISE_UNEVEN=f (0 < f < 1): the step UP reaches only f of its size in the first second (the rest the next second); -f: the step DOWN does (uneven edges as the owner's kiln shows) */
        { static float uneven = 2.0f; if (uneven > 1.5f) { const char *u = getenv("KILN_TCNOISE_UNEVEN"); uneven = u && *u ? (float)atof(u) : 0.0f; }
          static int pend = 0; static float pend_tgt = 0.0f;
          if (pend) { pend = 0; tgt = pend_tgt; }
          else if (uneven != 0.0f && s->tcn_edge_now) { const bool slow = (uneven > 0.0f) == on; if (slow) { pend = 1; pend_tgt = tgt; tgt = s->tcn_x[z] + (tgt - s->tcn_x[z]) * fabsf(uneven); } } }
        s->tcn_x[z] = tgt;
        return;
    }
    if (on != s->tcn_prev_on[z]) {
        s->tcn_edges++;
        const float scale = 0.75f + 0.5f * tcn_unit(s);
        if (!on) s->tcn_x[z] = -g_tcn.a * scale * ramp;
        else { const float big = tcn_unit(s) < 0.2f ? 4.0f : 1.0f; s->tcn_x[z] = g_tcn.b * big * (0.5f + tcn_unit(s)) * ramp; }
        s->tcn_prev_on[z] = on;
    } else if (on) s->tcn_x[z] *= expf(-dt_s / g_tcn.tau);
}

void sim_kiln_step(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, const float *duty, float dt_s)
{
    tcn_step(state, cfg, duty, dt_s);
    if (cfg->ok4.on) { /* ownerkiln round 4: one implicit system, no sub-stepping (unconditionally stable); the sensor pipeline (tube) as for every plant */
        double p[3];
        ok4_power(state, cfg, duty, p);
        ok4_step(state, cfg, p, (double)dt_s);
        sim_kiln_sensor_step(state, cfg, dt_s);
        return;
    }
    double tau_min = 1e30;
    for (int i = 0; i < cfg->zone_count; i++) {
        const sim_plant_cfg_t *p = &cfg->zone[i].plant;
        if (p->node_model != SIM_NODE_THREE || !(p->c_e_j_per_c > 0.0f)) continue;
        double tk = (double)state->zone[i].element_c + 273.15;
        double g = (double)p->g_el_w_per_c + (double)p->g_ea_w_per_c + 4.0 * (double)cfg->zone[i].radiative_coeff_w_per_k4 * tk * tk * tk;
        if (cfg->coupling_mode == SIM_COUPLING_EXCHANGE)
            for (int j = 0; j < cfg->zone_count; j++) if (j != i) g += (double)cfg->exchange_w_per_c[i][j]; /* element-node exchange terms */
        if (g > 0.0 && (double)p->c_e_j_per_c / g < tau_min) tau_min = (double)p->c_e_j_per_c / g;
    }
    int n = (dt_s > 0.5 * tau_min) ? (int)ceil((double)dt_s / (0.5 * tau_min)) : 1;
    if (n > 64) { n = 64; state->substep_capped = true; }
    for (int k = 0; k < n; k++) sim_kiln_thermal_step(state, cfg, duty, n == 1 ? dt_s : dt_s / (float)n);
    sim_kiln_sensor_step(state, cfg, dt_s);
}

static void sim_kiln_thermal_step(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, const float *duty, float dt_s)
{
    float d_temp_c[SIM_KILN_MAX_ZONES] = {0};
    float d_load_c[SIM_KILN_MAX_ZONES] = {0};
    float d_sens_c[SIM_KILN_MAX_ZONES] = {0};

    /* Pass 1: every zone's dT computed from the *same* starting temperatures,
     * so the coupling term is symmetric in effect and not order-dependent. */
    for (int i = 0; i < cfg->zone_count; i++) {
        const sim_plant_cfg_t *p = &cfg->zone[i].plant;

        float u = duty ? duty[i] : 0.0f;
        if (u < 0.0f) u = 0.0f;
        if (u > 1.0f) u = 1.0f;
        if (state->fault[i] == SIM_ZONE_FAULT_ELEMENT_DEAD) u = 0.0f;
        if (state->fault[i] == SIM_ZONE_FAULT_RELAY_WELDED) u = 1.0f;

        float t_i = state->zone[i].element_c;
        float power_in_w = u * p->heater_power_w;
        float power_loss_w = p->loss_coeff_w_per_c * (t_i - p->ambient_c);
        /* S1 (all guarded so the default path is untouched bit-for-bit). */
        if (state->weak_fraction[i] != 1.0f) power_in_w *= state->weak_fraction[i];
        if (cfg->supply_walk_amp > 0.0f) power_in_w *= state->supply_mult;
        float extra_loss_w = 0.0f;
        if (cfg->zone[i].extra_loss_w_per_c != 0.0f) {
            extra_loss_w = cfg->zone[i].extra_loss_w_per_c * (t_i - p->ambient_c);
            power_loss_w += extra_loss_w;
        }

        /* Radiative loss: the reason a kiln's plant gain collapses at cone
         * temperature and a tuning fitted at 200C is wrong at 1200C
         * (TODO.md 6A.4's gain-scheduling rationale). Stefan-Boltzmann in
         * absolute temperature, folded into one coefficient. */
        if (cfg->zone[i].radiative_coeff_w_per_k4 > 0.0f) {
            double t_k = (double)t_i + 273.15;
            double amb_k = (double)p->ambient_c + 273.15;
            power_loss_w += (float)((double)cfg->zone[i].radiative_coeff_w_per_k4 *
                                    (t_k * t_k * t_k * t_k - amb_k * amb_k * amb_k * amb_k));
        }

        /* Coupling: ADDITIVE SOURCE-GAIN, matching the firmware's model
         * class (zone_coupling_solve.c's G = diag(model_k_dc) + coupling_coeff,
         * off-diagonals ADD and are driven by the NEIGHBOUR'S DUTY -- not a
         * temperature-difference exchange term). This was previously
         * cfg->coupling_w_per_c[i][j] * (T_j - T_i), which is identically
         * zero whenever the zones are at a common temperature -- exactly
         * the operating point a dwell scores at -- and is a different model
         * class from the firmware's, not merely a different fit of the same
         * one. See docs/audits/sim_credibility_gate_real_cause_2026-09-10.md.
         *
         * coupling_w_per_c[i][j] is now W delivered to zone i's element per
         * unit of zone j's commanded duty (u_j in [0,1]) -- i.e. it is
         * numerically the same quantity as coupling_coeff[i][j] (the
         * measured "zone i's rise per unit duty in zone j" cross-gain): a
         * neighbour driven at full duty forever raises this zone by
         * coupling_w_per_c[i][j] / loss_coeff_w_per_c[i], the same shape as
         * a driven zone's own ambient + heater_power_w / loss_coeff. Always
         * non-negative in a physical matrix (a duty can only ever add power,
         * never remove it) and independent of both zones' current
         * temperatures. */
        float power_couple_w = 0.0f;
        for (int j = 0; j < cfg->zone_count; j++) {
            if (j == i) continue;
            float u_j = duty ? duty[j] : 0.0f;
            if (u_j < 0.0f) u_j = 0.0f;
            if (u_j > 1.0f) u_j = 1.0f;
            if (state->fault[j] == SIM_ZONE_FAULT_ELEMENT_DEAD) u_j = 0.0f;
            if (state->fault[j] == SIM_ZONE_FAULT_RELAY_WELDED) u_j = 1.0f;
            if (cfg->coupling_mode == SIM_COUPLING_EXCHANGE) {
                power_couple_w += cfg->exchange_w_per_c[i][j] * (state->zone[j].element_c - t_i);
            } else {
                float w = 1.0f;
                if (state->weak_fraction[j] != 1.0f) w *= state->weak_fraction[j];
                float term = cfg->coupling_w_per_c[i][j] * u_j;
                if (w != 1.0f) term *= w;
                if (cfg->supply_walk_amp > 0.0f) term *= state->supply_mult;
                power_couple_w += term;
            }
        }

        if (p->node_model == SIM_NODE_THREE) {
            /* Credibility-gate dwell-peak work (2026-10-07): a SIM_NODE_THREE
             * zone runs the E/L/S balance with the same neighbour-duty
             * coupling (and radiative loss) landing on the ELEMENT node, as
             * the legacy branch does. g_ea/g_la replace loss_coeff, so the
             * legacy power_loss_w linear term is NOT applied; only the
             * radiative part is passed through as a negative extra input. */
            float rad_w = 0.0f;
            if (cfg->zone[i].radiative_coeff_w_per_k4 > 0.0f) {
                double t_k3 = (double)t_i + 273.15;
                double amb_k3 = (double)p->ambient_c + 273.15;
                rad_w = (float)((double)cfg->zone[i].radiative_coeff_w_per_k4 *
                                (t_k3 * t_k3 * t_k3 * t_k3 - amb_k3 * amb_k3 * amb_k3 * amb_k3));
            }
            /* S1: extra lid loss and weak/supply scaling of the own-duty term
             * are folded into the extra input; zero-valued on the default path. */
            float own_adj_w = 0.0f;
            if (state->weak_fraction[i] != 1.0f) own_adj_w += (state->weak_fraction[i] - 1.0f) * u * p->heater_power_w;
            if (cfg->supply_walk_amp > 0.0f) own_adj_w += (state->supply_mult - 1.0f) * (u * p->heater_power_w + own_adj_w);
            if (g_mm_loss_hi != 1.0f || g_mm_pow_hi != 1.0f) {
                const double lossest = (double)rad_w + (double)p->g_ea_w_per_c * (double)(t_i - p->ambient_c) + (double)p->g_la_w_per_c * (double)(state->zone[i].load_c - p->ambient_c);
                extra_loss_w += (float)((mm_loss_mult((double)t_i) - 1.0) * lossest);
                own_adj_w += (float)((mm_pow_mult((double)t_i) - 1.0) * (double)u * (double)p->heater_power_w);
            }
            three_node_deltas(&state->zone[i], p, u, power_couple_w - rad_w - extra_loss_w + own_adj_w, dt_s,
                              &d_temp_c[i], &d_load_c[i], &d_sens_c[i]);
        } else {
            d_temp_c[i] = (power_in_w - power_loss_w + power_couple_w) / p->thermal_mass_j_per_c * dt_s;
        }
    }

    /* Pass 2: apply. */
    for (int i = 0; i < cfg->zone_count; i++) {
        bool three = (cfg->zone[i].plant.node_model == SIM_NODE_THREE);
        if (cfg->compensated_accumulation) {
            kahan_add(&state->zone[i].element_c, &state->comp[i][0], d_temp_c[i]);
            if (three) {
                kahan_add(&state->zone[i].load_c, &state->comp[i][1], d_load_c[i]);
                kahan_add(&state->zone[i].sensor_node_c, &state->comp[i][2], d_sens_c[i]);
            }
        } else {
            state->zone[i].element_c += d_temp_c[i];
            if (three) {
                state->zone[i].load_c += d_load_c[i];
                state->zone[i].sensor_node_c += d_sens_c[i];
            }
        }
    }
}

/* Each zone's sensor pipeline against whatever that zone's thermocouple is actually in contact
 * with, then the once-per-tick rng and supply walk. */
static void sim_kiln_sensor_step(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, float dt_s)
{
    for (int i = 0; i < cfg->zone_count; i++) {
        bool three = (cfg->zone[i].plant.node_model == SIM_NODE_THREE);
        /* A SIM_NODE_THREE zone's thermocouple sits on the sensor node S, not
         * the element (same contract as sim_plant_three_node_step()). */
        float source_c = three ? state->zone[i].sensor_node_c : state->zone[i].element_c;
        if (state->fault[i] == SIM_ZONE_FAULT_TC_DETACHED) {
            float ambient_c = cfg->zone[i].plant.ambient_c;
            const float cpl = state->tc_coupling[i] > 0.0f ? state->tc_coupling[i] : DETACHED_TC_COUPLING;
            source_c = ambient_c + cpl * (state->zone[i].element_c - ambient_c);
        }
        sensor_pipeline_step(&state->zone[i], &cfg->zone[i].plant, source_c, dt_s);
    }

    /* One LCG advance per tick -- see sim_kiln_state_t.rng's comment. */
    state->rng = state->rng * 1664525u + 1013904223u;
    supply_walk_step(state, cfg, dt_s);
}

float sim_kiln_reading_c(const sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, int zone)
{
    if (zone < 0 || zone >= cfg->zone_count) return NAN;

    int physical = cfg->sensor_map[zone];
    if (physical < 0 || physical >= cfg->zone_count) return NAN;

    if (state->fault[physical] == SIM_ZONE_FAULT_TC_OPEN) return NAN;

    float value_c = (state->fault[physical] == SIM_ZONE_FAULT_TC_FROZEN)
                        ? state->frozen_c[physical]
                        : state->zone[physical].sensor_c;

    value_c += state->tcn_x[physical]; /* TCNOISE study, 0 unless KILN_TCNOISE is set */
    if (cfg->ok4.on) value_c -= (float)cfg->ok4.offset_c[physical]; /* ownerkiln round 4: the top thermocouple reads low (reading = bead - offset) */

    /* A frozen sensor must read bit-identical for guard 7 to see it, so
     * noise is deliberately not applied to that case. */
    if (cfg->sensor_noise_c > 0.0f && state->fault[physical] != SIM_ZONE_FAULT_TC_FROZEN) {
        uint32_t h = state->rng ^ (0x9e3779b9u * (uint32_t)(physical + 1));
        h ^= h >> 15;
        h *= 0x2c1b3c6du;
        h ^= h >> 12;
        float unit = (float)(h & 0xffffu) / 65535.0f; /* [0,1] */
        value_c += (unit - 0.5f) * cfg->sensor_noise_c;
    }
    return value_c;
}

float sim_kiln_element_c(const sim_kiln_state_t *state, int zone)
{
    if (zone < 0 || zone >= SIM_KILN_MAX_ZONES) return NAN;
    return state->zone[zone].element_c;
}

/* ------------------------- S1 ground truth ------------------------------ */

static float clamp01(float u) { return u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u); }

/* Effective duty of zone j for steady-state purposes: faults and the weak fraction
 * applied (supply multiplier is applied by the caller). */
static float gt_eff_duty(const sim_kiln_state_t *state, const float *duty, int j)
{
    float u = clamp01(duty ? duty[j] : 0.0f);
    if (state) {
        if (state->fault[j] == SIM_ZONE_FAULT_ELEMENT_DEAD) u = 0.0f;
        if (state->fault[j] == SIM_ZONE_FAULT_RELAY_WELDED) u = 1.0f;
    }
    return u * weak_scale(state, j);
}

static double gt_rad(const sim_kiln_cfg_t *cfg, int i, double t)
{
    double k = cfg->zone[i].radiative_coeff_w_per_k4;
    if (!(k > 0.0)) return 0.0;
    double tk = t + 273.15, ak = (double)cfg->zone[i].plant.ambient_c + 273.15;
    return k * (tk * tk * tk * tk - ak * ak * ak * ak);
}

/* Linear loss conductance on the element with the load node eliminated at
 * steady state (three-node), else loss_coeff; plus extra lid loss. */
static double gt_lin_loss(const sim_kiln_cfg_t *cfg, int i)
{
    const sim_plant_cfg_t *p = &cfg->zone[i].plant;
    double g;
    if (p->node_model == SIM_NODE_THREE) {
        double gel = p->g_el_w_per_c, gla = p->g_la_w_per_c;
        g = (double)p->g_ea_w_per_c + ((gel + gla) > 0.0 ? gel * gla / (gel + gla) : 0.0);
    } else {
        g = p->loss_coeff_w_per_c;
    }
    return g + (double)cfg->zone[i].extra_loss_w_per_c;
}

/* Net power into zone i's element at element temperatures t[] (double). */
static double gt_net_w(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty,
                       const double *t, int i)
{
    const sim_plant_cfg_t *p = &cfg->zone[i].plant;
    double m = (state && cfg->supply_walk_amp > 0.0f) ? (double)state->supply_mult : 1.0;
    double net = (double)gt_eff_duty(state, duty, i) * (double)p->heater_power_w * m;
    for (int j = 0; j < cfg->zone_count; j++) {
        if (j == i) continue;
        if (cfg->coupling_mode == SIM_COUPLING_EXCHANGE) {
            net += (double)cfg->exchange_w_per_c[i][j] * (t[j] - t[i]);
        } else {
            net += (double)cfg->coupling_w_per_c[i][j] * (double)gt_eff_duty(state, duty, j) * m;
        }
    }
    if (g_mm_pow_hi != 1.0f) net += (mm_pow_mult(t[i]) - 1.0) * (double)gt_eff_duty(state, duty, i) * (double)p->heater_power_w * m;
    double loss = gt_lin_loss(cfg, i) * (t[i] - (double)p->ambient_c) + gt_rad(cfg, i, t[i]);
    if (g_mm_loss_hi != 1.0f) loss *= mm_loss_mult(t[i]);
    net -= loss;
    return net;
}

static bool gt_solve(int n, double a[SIM_KILN_MAX_ZONES][SIM_KILN_MAX_ZONES], double *b)
{
    for (int c = 0; c < n; c++) {
        int piv = c;
        for (int r = c + 1; r < n; r++) if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
        if (fabs(a[piv][c]) < 1e-300) return false;
        if (piv != c) {
            for (int k = 0; k < n; k++) { double t = a[c][k]; a[c][k] = a[piv][k]; a[piv][k] = t; }
            double t = b[c]; b[c] = b[piv]; b[piv] = t;
        }
        for (int r = c + 1; r < n; r++) {
            double f = a[r][c] / a[c][c];
            for (int k = c; k < n; k++) a[r][k] -= f * a[c][k];
            b[r] -= f * b[c];
        }
    }
    for (int r = n - 1; r >= 0; r--) {
        double s = b[r];
        for (int k = r + 1; k < n; k++) s -= a[r][k] * b[k];
        b[r] = s / a[r][r];
    }
    return true;
}

static double gt_resid_norm(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty, const double *t)
{
    double s = 0.0;
    for (int i = 0; i < cfg->zone_count; i++) { double f = gt_net_w(cfg, state, duty, t, i); s += f * f; }
    return sqrt(s);
}

static bool gt_newton(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty, double *t)
{
    int n = cfg->zone_count;
    if (n < 1 || n > SIM_KILN_MAX_ZONES) return false;
    for (int i = 0; i < n; i++) t[i] = (double)cfg->zone[i].plant.ambient_c;
    double r = gt_resid_norm(cfg, state, duty, t);
    for (int it = 0; it < 200 && r > 1e-7; it++) {
        double jac[SIM_KILN_MAX_ZONES][SIM_KILN_MAX_ZONES], f[SIM_KILN_MAX_ZONES], dx[SIM_KILN_MAX_ZONES];
        for (int i = 0; i < n; i++) f[i] = gt_net_w(cfg, state, duty, t, i);
        for (int j = 0; j < n; j++) {
            double h = 1e-3 * (1.0 + fabs(t[j])), save = t[j];
            t[j] = save + h;
            for (int i = 0; i < n; i++) jac[i][j] = (gt_net_w(cfg, state, duty, t, i) - f[i]) / h;
            t[j] = save;
        }
        for (int i = 0; i < n; i++) dx[i] = -f[i];
        if (!gt_solve(n, jac, dx)) return false;
        double step = 1.0, trial[SIM_KILN_MAX_ZONES], rt = r;
        bool ok = false;
        for (int bt = 0; bt < 40; bt++) {
            for (int i = 0; i < n; i++) trial[i] = t[i] + step * dx[i];
            rt = gt_resid_norm(cfg, state, duty, trial);
            if (isfinite(rt) && rt < r) { ok = true; break; }
            step *= 0.5;
        }
        if (!ok) break;
        for (int i = 0; i < n; i++) t[i] = trial[i];
        r = rt;
    }
    return r < 1e-3;
}

static double gt_reading(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, int i, double e)
{
    const sim_plant_cfg_t *p = &cfg->zone[i].plant;
    if (state && state->fault[i] == SIM_ZONE_FAULT_TC_DETACHED)
        return (double)p->ambient_c + (double)DETACHED_TC_COUPLING * (e - (double)p->ambient_c);
    if (p->node_model != SIM_NODE_THREE) return e;
    double gel = p->g_el_w_per_c, gla = p->g_la_w_per_c;
    double l = (gel + gla) > 0.0 ? (gel * e + gla * (double)p->ambient_c) / (gel + gla) : e;
    double pb = p->sensor_bias_p;
    return pb * e + (1.0 - pb) * l;
}

bool sim_kiln_steady_state(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty,
                           float *element_c_out, float *reading_c_out)
{
    if (cfg->ok4.on) {
        sim_kiln_state_t t;
        memset(&t, 0, sizeof(t));
        for (int i = 0; i < cfg->zone_count; i++) t.weak_fraction[i] = state ? state->weak_fraction[i] : 1.0f;
        t.supply_mult = 1.0f;
        for (int n = 0; n < SIM_OK4_N; n++) t.ok4_t[n] = (double)cfg->zone[0].plant.ambient_c;
        ok4_relax(&t, cfg, duty);
        for (int i = 0; i < cfg->zone_count; i++) {
            const int vn = ok4_view_node(&cfg->ok4, i);
            if (element_c_out) element_c_out[i] = (float)t.ok4_t[vn];
            if (reading_c_out) reading_c_out[i] = (float)(t.ok4_t[vn] - cfg->ok4.offset_c[i]);
        }
        return true;
    }
    double t[SIM_KILN_MAX_ZONES];
    if (!gt_newton(cfg, state, duty, t)) return false;
    for (int i = 0; i < cfg->zone_count; i++) {
        if (element_c_out) element_c_out[i] = (float)t[i];
        if (reading_c_out) reading_c_out[i] = (float)gt_reading(cfg, state, i, t[i]);
    }
    return true;
}

/* Reading vector for a duty vector, double precision. */
static bool gt_readings(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty, double *rd)
{
    double t[SIM_KILN_MAX_ZONES];
    if (!gt_newton(cfg, state, duty, t)) return false;
    for (int i = 0; i < cfg->zone_count; i++) rd[i] = gt_reading(cfg, state, i, t[i]);
    return true;
}

/* Thermal-state Jacobian A (dx/dt = A x) over states: E_i for every zone,
 * then L_i for each three-node zone. Built analytically at temperatures t[]. */
static int gt_jacobian(const sim_kiln_cfg_t *cfg, const double *t, double a[2 * SIM_KILN_MAX_ZONES][2 * SIM_KILN_MAX_ZONES],
                       int *l_index)
{
    int n = cfg->zone_count, dim = n;
    for (int i = 0; i < n; i++) l_index[i] = -1;
    for (int i = 0; i < n; i++) if (cfg->zone[i].plant.node_model == SIM_NODE_THREE) l_index[i] = dim++;
    for (int r = 0; r < dim; r++) for (int c = 0; c < dim; c++) a[r][c] = 0.0;
    for (int i = 0; i < n; i++) {
        const sim_plant_cfg_t *p = &cfg->zone[i].plant;
        double rad_d = 0.0;
        if (cfg->zone[i].radiative_coeff_w_per_k4 > 0.0f) {
            double tk = t[i] + 273.15;
            rad_d = 4.0 * (double)cfg->zone[i].radiative_coeff_w_per_k4 * tk * tk * tk;
        }
        double ex_self = 0.0;
        for (int j = 0; j < n; j++) {
            if (j == i || cfg->coupling_mode != SIM_COUPLING_EXCHANGE) continue;
            ex_self += cfg->exchange_w_per_c[i][j];
        }
        if (p->node_model == SIM_NODE_THREE) {
            double ce = p->c_e_j_per_c;
            double cl = (double)p->c_l_j_per_c * ((p->load_mass_mult > 0.0f) ? p->load_mass_mult : 1.0) +
                        (double)p->c_l_fixed_j_per_c;
            int li = l_index[i];
            a[i][i] = -(p->g_el_w_per_c + p->g_ea_w_per_c + (double)cfg->zone[i].extra_loss_w_per_c + rad_d + ex_self) / ce;
            a[i][li] = p->g_el_w_per_c / ce;
            a[li][i] = p->g_el_w_per_c / cl;
            a[li][li] = -(p->g_el_w_per_c + p->g_la_w_per_c) / cl;
        } else {
            a[i][i] = -(p->loss_coeff_w_per_c + (double)cfg->zone[i].extra_loss_w_per_c + rad_d + ex_self) / p->thermal_mass_j_per_c;
        }
        for (int j = 0; j < n; j++) {
            if (j == i || cfg->coupling_mode != SIM_COUPLING_EXCHANGE) continue;
            double cap = (p->node_model == SIM_NODE_THREE) ? p->c_e_j_per_c : p->thermal_mass_j_per_c;
            a[i][j] += cfg->exchange_w_per_c[i][j] / cap;
        }
    }
    return dim;
}

/* Slowest decay time constant of A (real negative eigenvalues expected):
 * inverse power iteration, tau = 1/|lambda_min|, over the states with
 * keep[k] != 0. */
static float gt_slowest_tau(int dim, double a[2 * SIM_KILN_MAX_ZONES][2 * SIM_KILN_MAX_ZONES],
                            const int *keep /* keep[k] != 0 */)
{
    int idx[2 * SIM_KILN_MAX_ZONES], m = 0;
    for (int k = 0; k < dim; k++) if (keep[k]) idx[m++] = k;
    if (m == 0) return NAN;
    double v[2 * SIM_KILN_MAX_ZONES], lam = 0.0;
    for (int k = 0; k < m; k++) v[k] = 1.0 + 0.1 * k;
    for (int it = 0; it < 400; it++) {
        /* m <= 2*MAX_ZONES but gt_solve is sized MAX_ZONES: local Gauss instead */
        double big[2 * SIM_KILN_MAX_ZONES][2 * SIM_KILN_MAX_ZONES], rhs[2 * SIM_KILN_MAX_ZONES];
        for (int r = 0; r < m; r++) { rhs[r] = v[r]; for (int c = 0; c < m; c++) big[r][c] = a[idx[r]][idx[c]]; }
        for (int c = 0; c < m; c++) {
            int piv = c;
            for (int r = c + 1; r < m; r++) if (fabs(big[r][c]) > fabs(big[piv][c])) piv = r;
            if (fabs(big[piv][c]) < 1e-300) return NAN;
            if (piv != c) {
                for (int k = 0; k < m; k++) { double t = big[c][k]; big[c][k] = big[piv][k]; big[piv][k] = t; }
                double t = rhs[c]; rhs[c] = rhs[piv]; rhs[piv] = t;
            }
            for (int r = c + 1; r < m; r++) {
                double f = big[r][c] / big[c][c];
                for (int k = c; k < m; k++) big[r][k] -= f * big[c][k];
                rhs[r] -= f * rhs[c];
            }
        }
        for (int r = m - 1; r >= 0; r--) {
            double s = rhs[r];
            for (int k = r + 1; k < m; k++) s -= big[r][k] * rhs[k];
            rhs[r] = s / big[r][r];
        }
        /* rhs = A^-1 v; Rayleigh-style estimate of 1/lambda */
        double nrm = 0.0, dot = 0.0, vv = 0.0;
        for (int k = 0; k < m; k++) { nrm += rhs[k] * rhs[k]; dot += rhs[k] * v[k]; vv += v[k] * v[k]; }
        nrm = sqrt(nrm);
        if (!(nrm > 0.0)) return NAN;
        lam = dot / vv; /* ~ 1/lambda_slowest (negative) */
        for (int k = 0; k < m; k++) v[k] = rhs[k] / nrm;
    }
    return (float)fabs(lam);
}

bool sim_kiln_slowest_tau(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty, float *tau_out)
{
    if (cfg->ok4.on) return false; /* the linearisation helpers are not valid for the ok4 plant */
    double t[SIM_KILN_MAX_ZONES];
    if (!gt_newton(cfg, state, duty, t)) return false;
    double a[2 * SIM_KILN_MAX_ZONES][2 * SIM_KILN_MAX_ZONES];
    int l_index[SIM_KILN_MAX_ZONES], keep[2 * SIM_KILN_MAX_ZONES];
    int dim = gt_jacobian(cfg, t, a, l_index);
    for (int k = 0; k < dim; k++) keep[k] = 1;
    *tau_out = gt_slowest_tau(dim, a, keep);
    return isfinite(*tau_out);
}

void sim_kiln_set_uniform(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, float temp_c)
{
    if (cfg->ok4.on) for (int n = 0; n < SIM_OK4_N; n++) state->ok4_t[n] = (double)temp_c;
    for (int i = 0; i < cfg->zone_count; i++) {
        sim_plant_state_t *z = &state->zone[i];
        z->element_c = z->load_c = z->sensor_node_c = z->sensor_c = temp_c;
        z->tube_wall_c = z->tube_bead_c = z->dist_src_prev = temp_c;
        for (int k = 0; k < SIM_PLANT_DELAY_MAX_STEPS; k++) z->delay_ring[k] = temp_c;
        for (int k = 0; k < SIM_PLANT_DIST_MAX; k++) z->dist_c[k] = temp_c;
        z->delay_len = SIM_PLANT_DELAY_MAX_STEPS;
        z->delay_head = 0;
    }
}

bool sim_kiln_set_steady(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, const float *duty)
{
    if (cfg->ok4.on) { /* relaxation at the held duty; every node and the sensor pipeline start from the result */
        sim_kiln_state_t t = *state;
        sim_kiln_set_uniform(&t, cfg, cfg->zone[0].plant.ambient_c);
        ok4_relax(&t, cfg, duty);
        for (int n = 0; n < SIM_OK4_N; n++) state->ok4_t[n] = t.ok4_t[n];
        for (int i = 0; i < cfg->zone_count; i++) {
            sim_plant_state_t *z = &state->zone[i];
            const int vn = ok4_view_node(&cfg->ok4, i);
            z->element_c = z->sensor_node_c = (float)state->ok4_t[vn], z->load_c = (float)state->ok4_t[3 + vn];
            const float src = (float)state->ok4_t[vn];
            for (int k = 0; k < SIM_PLANT_DELAY_MAX_STEPS; k++) z->delay_ring[k] = src;
            for (int k = 0; k < SIM_PLANT_DIST_MAX; k++) z->dist_c[k] = src;
            z->dist_src_prev = z->tube_wall_c = z->tube_bead_c = z->sensor_c = src;
            z->delay_len = SIM_PLANT_DELAY_MAX_STEPS, z->delay_head = 0;
        }
        return true;
    }
    double t[SIM_KILN_MAX_ZONES];
    if (!gt_newton(cfg, state, duty, t)) return false;
    memset(state->comp, 0, sizeof(state->comp));
    for (int i = 0; i < cfg->zone_count; i++) {
        const sim_plant_cfg_t *p = &cfg->zone[i].plant;
        sim_plant_state_t *z = &state->zone[i];
        double gel = p->g_el_w_per_c, gla = p->g_la_w_per_c;
        double l = (gel + gla) > 0.0 ? (gel * t[i] + gla * (double)p->ambient_c) / (gel + gla) : t[i];
        z->element_c = (float)t[i];
        if (p->node_model == SIM_NODE_THREE) {
            z->load_c = (float)l;
            /* tip node from the undetached formula; a detached TC only changes
             * what the sensor pipeline is fed (below), never the tip node */
            z->sensor_node_c = (float)((double)p->sensor_bias_p * t[i] + (1.0 - (double)p->sensor_bias_p) * l);
        }
        double src = gt_reading(cfg, state, i, t[i]); /* pipeline source: detached-aware on every zone */
        for (int k = 0; k < SIM_PLANT_DELAY_MAX_STEPS; k++) z->delay_ring[k] = (float)src;
        for (int k = 0; k < SIM_PLANT_DIST_MAX; k++) z->dist_c[k] = (float)src;
        z->dist_src_prev = (float)src;
        z->tube_wall_c = z->tube_bead_c = (float)src;
        z->delay_len = SIM_PLANT_DELAY_MAX_STEPS;
        z->delay_head = 0;
        z->sensor_c = (float)src;
    }
    return true;
}

/* Apparent FOPDT of zone j's reading for a small own-duty step: simulate the
 * step from the exact hold steady state, then the removed pid_autotune.c's 28.3/63.2%
 * two-point fit. */
static bool gt_step_fit(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *hold, int j,
                        double t_end_s, float *l_out, float *l_raw_out, float *tau_out)
{
    const float dt = 5.0f;
    sim_kiln_cfg_t c = *cfg;
    c.compensated_accumulation = true;
    c.supply_walk_amp = 0.0f;
    c.sensor_noise_c = 0.0f;
    sim_kiln_state_t st;
    sim_kiln_reset(&st, &c);
    if (state) {
        memcpy(st.fault, state->fault, sizeof(st.fault));
        memcpy(st.weak_fraction, state->weak_fraction, sizeof(st.weak_fraction));
    }
    if (!sim_kiln_set_steady(&st, &c, hold)) return false;
    float d[SIM_KILN_MAX_ZONES];
    for (int k = 0; k < c.zone_count; k++) d[k] = hold[k];
    d[j] += (hold[j] <= 0.9f) ? 0.02f : -0.02f;
    int n = (int)(t_end_s / dt);
    if (n < 10) n = 10;
    if (n > 400000) n = 400000;
    double r0 = st.zone[j].sensor_c;
    /* two passes: first to the end value, second to the crossings */
    sim_kiln_state_t st2 = st;
    for (int k = 0; k < n; k++) sim_kiln_step(&st, &c, d, dt);
    if (st.zone[j].delay_truncated) return false;
    double rise = (double)st.zone[j].sensor_c - r0;
    if (!(fabs(rise) > 1e-3)) return false;
    double t28 = -1.0, t63 = -1.0, prev = 0.0;
    for (int k = 0; k < n; k++) {
        sim_kiln_step(&st2, &c, d, dt);
        double y = ((double)st2.zone[j].sensor_c - r0) / rise, tk = (double)(k + 1) * dt;
        if (t28 < 0.0 && y >= 0.283) t28 = tk - dt + dt * (0.283 - prev) / (y - prev);
        if (t63 < 0.0 && y >= 0.632) { t63 = tk - dt + dt * (0.632 - prev) / (y - prev); break; }
        prev = y;
    }
    if (t28 < 0.0 || t63 < 0.0) return false;
    double tau = 1.5 * (t63 - t28), l = t63 - tau;
    *l_raw_out = (float)l;
    if (l < 0.0) l = 0.0;
    *l_out = (float)l;
    *tau_out = (float)tau;
    return true;
}

/* ------------- exact frequency-response truth (see header) --------------- */

typedef struct { double r, i; } cx_t;
static cx_t cx_mul(cx_t a, cx_t b) { cx_t o = {a.r * b.r - a.i * b.i, a.r * b.i + a.i * b.r}; return o; }
static cx_t cx_div(cx_t a, cx_t b)
{
    double d = b.r * b.r + b.i * b.i;
    cx_t o = {(a.r * b.r + a.i * b.i) / d, (a.i * b.r - a.r * b.i) / d};
    return o;
}

typedef struct {
    int n, dim;
    double a[2 * SIM_KILN_MAX_ZONES][2 * SIM_KILN_MAX_ZONES];
    double b[2 * SIM_KILN_MAX_ZONES][SIM_KILN_MAX_ZONES];
    double c[SIM_KILN_MAX_ZONES][2 * SIM_KILN_MAX_ZONES];
    double tip[SIM_KILN_MAX_ZONES], lag[SIM_KILN_MAX_ZONES], delay[SIM_KILN_MAX_ZONES];
    int dist[SIM_KILN_MAX_ZONES]; /* sensor_dist_stages */
    double det[SIM_KILN_MAX_ZONES]; /* reading gain of a detached TC (1 when attached) */
    double w[SIM_KILN_MAX_ZONES];   /* per-zone input weights of the common mode (u_j = w_j u_c) */
    double tube_w[SIM_KILN_MAX_ZONES], tube_b[SIM_KILN_MAX_ZONES]; /* SIM_TUBE_TWO_STAGE: the two tube poles at the hold reading (0 = none) */
} fr_model_t;

static void fr_build(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, int dim,
                     double a[2 * SIM_KILN_MAX_ZONES][2 * SIM_KILN_MAX_ZONES], const int *l_index, fr_model_t *m)
{
    int n = cfg->zone_count;
    memset(m, 0, sizeof(*m));
    m->n = n;
    m->dim = dim;
    for (int i = 0; i < n; i++) m->w[i] = 1.0;
    for (int r = 0; r < dim; r++) for (int k = 0; k < dim; k++) m->a[r][k] = a[r][k];
    double sup = (state && cfg->supply_walk_amp > 0.0f) ? (double)state->supply_mult : 1.0;
    for (int i = 0; i < n; i++) {
        const sim_plant_cfg_t *p = &cfg->zone[i].plant;
        double cap_e = (p->node_model == SIM_NODE_THREE) ? (double)p->c_e_j_per_c : (double)p->thermal_mass_j_per_c;
        for (int j = 0; j < n; j++) {
            const sim_plant_cfg_t *pj = &cfg->zone[j].plant;
            double gain = (double)pj->heater_power_w * sup * (double)weak_scale(state, j);
            if (state && (state->fault[j] == SIM_ZONE_FAULT_ELEMENT_DEAD || state->fault[j] == SIM_ZONE_FAULT_RELAY_WELDED))
                gain = 0.0; /* duty has no effect on a dead or welded element */
            if (j == i) m->b[i][j] = gain / cap_e;
            else if (cfg->coupling_mode != SIM_COUPLING_EXCHANGE)
                m->b[i][j] = (double)cfg->coupling_w_per_c[i][j] * sup * (double)weak_scale(state, j) *
                             (gain == 0.0 ? 0.0 : 1.0) / cap_e;
        }
        bool detached = state && state->fault[i] == SIM_ZONE_FAULT_TC_DETACHED;
        double det = detached ? (double)DETACHED_TC_COUPLING : 1.0;
        m->det[i] = det;
        if (p->node_model == SIM_NODE_THREE && !detached) {
            m->c[i][i] = (double)p->sensor_bias_p;
            m->c[i][l_index[i]] = 1.0 - (double)p->sensor_bias_p;
            m->tip[i] = p->sensor_tau_s;
        } else {
            /* A detached TC feeds the sensor pipeline amb + det*(E - amb) directly (gt_reading,
             * sim_kiln_step): no tip node, no load-node term, whatever the node model. */
            m->c[i][i] = det;
        }
        m->lag[i] = p->sensor_lag_tau_s;
        m->delay[i] = p->sensor_delay_s;
        m->dist[i] = (p->sensor_dist_stages > SIM_PLANT_DIST_MAX) ? SIM_PLANT_DIST_MAX : (int)p->sensor_dist_stages;
    }
}

/* Y[i][j] = reading i from duty j at angular frequency w. */
static void fr_eval(const fr_model_t *m, double w, cx_t y[SIM_KILN_MAX_ZONES][SIM_KILN_MAX_ZONES])
{
    int d = m->dim, n = m->n;
    cx_t mat[2 * SIM_KILN_MAX_ZONES][2 * SIM_KILN_MAX_ZONES + SIM_KILN_MAX_ZONES];
    for (int r = 0; r < d; r++) {
        for (int k = 0; k < d; k++) { mat[r][k].r = -m->a[r][k]; mat[r][k].i = 0.0; }
        mat[r][r].i += w;
        for (int j = 0; j < n; j++) { mat[r][d + j].r = m->b[r][j]; mat[r][d + j].i = 0.0; }
    }
    for (int col = 0; col < d; col++) {
        int piv = col;
        for (int r = col + 1; r < d; r++)
            if (mat[r][col].r * mat[r][col].r + mat[r][col].i * mat[r][col].i >
                mat[piv][col].r * mat[piv][col].r + mat[piv][col].i * mat[piv][col].i) piv = r;
        if (piv != col) for (int k = 0; k < d + n; k++) { cx_t t = mat[col][k]; mat[col][k] = mat[piv][k]; mat[piv][k] = t; }
        for (int r = col + 1; r < d; r++) {
            cx_t f = cx_div(mat[r][col], mat[col][col]);
            for (int k = col; k < d + n; k++) {
                cx_t pr = cx_mul(f, mat[col][k]);
                mat[r][k].r -= pr.r; mat[r][k].i -= pr.i;
            }
        }
    }
    cx_t x[2 * SIM_KILN_MAX_ZONES][SIM_KILN_MAX_ZONES];
    for (int j = 0; j < n; j++) {
        for (int r = d - 1; r >= 0; r--) {
            cx_t s = mat[r][d + j];
            for (int k = r + 1; k < d; k++) { cx_t pr = cx_mul(mat[r][k], x[k][j]); s.r -= pr.r; s.i -= pr.i; }
            x[r][j] = cx_div(s, mat[r][r]);
        }
    }
    for (int i = 0; i < n; i++) {
        cx_t filt = {1.0, 0.0};
        cx_t tipf = {1.0, w * m->tip[i]}, lagf = {1.0, w * m->lag[i]};
        double th = -w * m->delay[i];
        cx_t del = {cos(th), sin(th)};
        if (m->dist[i] > 0 && m->delay[i] > 0.0) { /* the lag chain: (1 + j w d/N)^-N in place of the pure delay */
            cx_t one = {1.0, 0.0}, q = {1.0, w * m->delay[i] / (double)m->dist[i]}, den = {1.0, 0.0};
            for (int k = 0; k < m->dist[i]; k++) den = cx_mul(den, q);
            del = cx_div(one, den);
        }
        filt = cx_div(del, cx_mul(tipf, lagf));
        if (m->tube_w[i] > 0.0 || m->tube_b[i] > 0.0) {
            cx_t tw = {1.0, w * m->tube_w[i]}, tb = {1.0, w * m->tube_b[i]};
            filt = cx_div(filt, cx_mul(tw, tb));
        }
        for (int j = 0; j < n; j++) {
            cx_t s = {0.0, 0.0};
            for (int k = 0; k < d; k++) { s.r += m->c[i][k] * x[k][j].r; s.i += m->c[i][k] * x[k][j].i; }
            y[i][j] = cx_mul(s, filt);
        }
    }
}

typedef enum { FR_OWN, FR_COMMON_MEAN, FR_ZONE_COMMON } fr_mode_t;

static cx_t fr_scalar(const fr_model_t *m, double w, fr_mode_t mode, int idx)
{
    cx_t y[SIM_KILN_MAX_ZONES][SIM_KILN_MAX_ZONES], s = {0.0, 0.0};
    fr_eval(m, w, y);
    int n = m->n;
    if (mode == FR_OWN) return y[idx][idx];
    for (int i = 0; i < n; i++) {
        if (mode == FR_ZONE_COMMON && i != idx) continue;
        for (int j = 0; j < n; j++) { s.r += m->w[j] * y[i][j].r; s.i += m->w[j] * y[i][j].i; }
    }
    if (mode == FR_COMMON_MEAN) { s.r /= n; s.i /= n; }
    return s;
}

static double wrap_pi(double x)
{
    while (x > 3.14159265358979323846) x -= 2.0 * 3.14159265358979323846;
    while (x < -3.14159265358979323846) x += 2.0 * 3.14159265358979323846;
    return x;
}

#define FR_W0 2.0e-5 /* below every pole of the kilns here (slowest tau <~ 10 h, size_6h_3z_load3x ~ 9 h): fr_phase refuses a start below -pi/2 */
#define FR_RATIO 1.003
/* Unwrapped phase at w_target (walks a log grid from FR_W0); if stop_at_pi,
 * instead stops at the first -180 deg crossing and returns that wu. */
static bool fr_phase(const fr_model_t *m, fr_mode_t mode, int idx, double w_target, bool stop_at_pi,
                     double *w_out, double *phase_out, double *mag_out, double *dip_out)
{
    double w = FR_W0;
    cx_t f = fr_scalar(m, w, mode, idx);
    double arg = atan2(f.i, f.r), ph = arg;
    if (ph < -1.5707963267948966) return false; /* FR_W0 is not below the plant's poles: the unwrapped start would be ambiguous */
    bool falling = false;
    if (dip_out) *dip_out = 0.0;
    for (int k = 0; k < 20000; k++) {
        double wn = w * FR_RATIO;
        if (!stop_at_pi && wn > w_target) wn = w_target;
        if (wn > 5.0) return false;
        cx_t fn = fr_scalar(m, wn, mode, idx);
        double argn = atan2(fn.i, fn.r);
        double phn = ph + wrap_pi(argn - arg);
        /* a local minimum of the unwrapped phase before the crossing = an earlier near-miss of -pi */
        if (dip_out) {
            if (phn < ph) falling = true;
            else if (falling && phn > ph) { if (ph < *dip_out) *dip_out = ph; falling = false; }
        }
        if (stop_at_pi && phn <= -3.14159265358979323846) {
            double lo = w, hi = wn;
            for (int it = 0; it < 60; it++) {
                double mid = 0.5 * (lo + hi);
                cx_t fm = fr_scalar(m, mid, mode, idx);
                double pm = ph + wrap_pi(atan2(fm.i, fm.r) - arg);
                if (pm > -3.14159265358979323846) lo = mid; else hi = mid;
            }
            cx_t fu = fr_scalar(m, 0.5 * (lo + hi), mode, idx);
            *w_out = 0.5 * (lo + hi);
            *phase_out = -3.14159265358979323846;
            *mag_out = sqrt(fu.r * fu.r + fu.i * fu.i);
            return true;
        }
        w = wn; arg = argn; ph = phn;
        if (!stop_at_pi && w >= w_target) { *w_out = w; *phase_out = ph; *mag_out = sqrt(fn.r * fn.r + fn.i * fn.i); return true; }
    }
    return false;
}

static void fr_matched(const fr_model_t *m, fr_mode_t mode, int idx, float *k_out, float *kuk, float *tu, float *tau,
                       float *l, double *wu_out, float *dip_margin_out)
{
    if (dip_margin_out) *dip_margin_out = NAN;
    *k_out = *kuk = *tu = *tau = *l = NAN;
    if (wu_out) *wu_out = NAN;
    double wu, ph, mag;
    cx_t k0 = fr_scalar(m, 1e-9, mode, idx);
    *k_out = (float)k0.r;
    double dip = 0.0;
    if (!fr_phase(m, mode, idx, 0.0, true, &wu, &ph, &mag, &dip)) return;
    if (dip_margin_out) *dip_margin_out = (float)(3.14159265358979323846 + dip);
    double kk = k0.r / mag;
    *kuk = (float)kk;
    *tu = (float)(2.0 * 3.14159265358979323846 / wu);
    if (wu_out) *wu_out = wu;
    if (kk > 1.0) {
        double ta = sqrt(kk * kk - 1.0) / wu;
        *tau = (float)ta;
        *l = (float)((3.14159265358979323846 - atan(wu * ta)) / wu);
    }
}

static void fr_truth(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *weights, bool full, int dim,
                     double a[2 * SIM_KILN_MAX_ZONES][2 * SIM_KILN_MAX_ZONES], const int *l_index,
                     sim_kiln_linearisation_t *out)
{
    fr_model_t m;
    fr_build(cfg, state, dim, a, l_index, &m);
    int n = cfg->zone_count;
    for (int i = 0; i < n; i++) {
        const sim_plant_cfg_t *pt = &cfg->zone[i].plant;
        if (pt->tube_model == SIM_TUBE_TWO_STAGE) {
            m.tube_w[i] = (double)sim_tube_tau_wall_s(pt, out->t_reading_c[i]);
            m.tube_b[i] = (double)sim_tube_tau_wire_s(pt, out->t_reading_c[i]);
        }
    }
    if (weights) for (int i = 0; i < n; i++) m.w[i] = (double)weights[i];
    double wc = NAN;
    for (int i = 0; i < n; i++)
        fr_matched(&m, FR_OWN, i, &out->k_own[i], &out->ku_k_own[i], &out->tu_own_s[i], &out->tau_u_own_s[i],
                   &out->l_u_own_s[i], NULL, &out->phase_margin_own_rad[i]);
    fr_matched(&m, FR_COMMON_MEAN, 0, &out->k_common, &out->ku_k_common, &out->tu_common_s, &out->tau_u_common_s,
               &out->l_u_common_s, &wc, &out->phase_margin_common_rad);
    out->wc_common_rad_s = (float)wc;
    double kc_sum = 0.0;
    for (int i = 0; i < n; i++) {
        out->phase_wc_rad[i] = NAN;
        if (isfinite(wc) && full) {
            double w2, ph, mag;
            if (fr_phase(&m, FR_ZONE_COMMON, i, wc, false, &w2, &ph, &mag, NULL)) out->phase_wc_rad[i] = (float)ph;
        }
        const sim_plant_cfg_t *p = &cfg->zone[i].plant;
        double cap = (p->node_model == SIM_NODE_THREE)
                         ? (double)p->c_e_j_per_c +
                               (double)p->c_l_j_per_c * ((p->load_mass_mult > 0.0f) ? (double)p->load_mass_mult : 1.0) +
                               (double)p->c_l_fixed_j_per_c
                         : (double)p->thermal_mass_j_per_c;
        double cap_e = (double)((p->node_model == SIM_NODE_THREE) ? p->c_e_j_per_c : p->thermal_mass_j_per_c);
        /* the reading climbs at det * (element climb): a detached TC scales K and k' alike */
        double kp = m.det[i] * m.b[i][i] * cap_e / cap;
        out->k_climb_c_per_s[i] = (float)kp;
        out->tau_climb_own_s[i] = (kp > 0.0) ? out->k_own[i] / (float)kp : NAN;
        /* common-mode climb of zone i's reading: every input moves (u_j = w_j u_c), so the additive
         * neighbour power b[i][j] counts too (EXCHANGE mode has none: b[i][j] = 0 there) */
        double kcz = 0.0;
        for (int j = 0; j < n; j++) kcz += m.w[j] * m.b[i][j];
        kc_sum += m.det[i] * kcz * cap_e / cap;
    }
    double kc = kc_sum / n;
    out->tau_climb_common_s = (kc > 0.0) ? (float)(out->k_common / kc) : NAN;
}

bool sim_kiln_linearise(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty,
                        sim_kiln_linearisation_t *out)
{
    return sim_kiln_linearise_weighted(cfg, state, duty, NULL, out);
}

static bool linearise_impl(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty,
                           const float *weights, sim_kiln_linearisation_t *out, bool full);

bool sim_kiln_linearise_weighted(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty,
                                 const float *weights, sim_kiln_linearisation_t *out)
{
    return linearise_impl(cfg, state, duty, weights, out, true);
}

bool sim_kiln_linearise_truth(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty,
                              const float *weights, sim_kiln_linearisation_t *out)
{
    return linearise_impl(cfg, state, duty, weights, out, false);
}

static bool linearise_impl(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty,
                           const float *weights, sim_kiln_linearisation_t *out, bool full)
{
    if (cfg->ok4.on) return false; /* not valid for the ok4 plant */
    int n = cfg->zone_count;
    if (n < 1 || n > SIM_KILN_MAX_ZONES || !out) return false;
    if (weights) for (int i = 0; i < n; i++) if (!isfinite(weights[i])) return false;
    memset(out, 0, sizeof(*out));
    out->n = n;
    if (!full) { /* truth-only: the skipped fields are NaN, never a plausible 0 */
        for (int i = 0; i < SIM_KILN_MAX_ZONES; i++) {
            for (int j = 0; j < SIM_KILN_MAX_ZONES; j++) out->g_inc[i][j] = out->g_sec[i][j] = NAN;
            out->transport_s[i] = out->l_apparent_s[i] = out->l_raw_s[i] = out->tau_iso_s[i] = NAN;
        }
    }
    float hold[SIM_KILN_MAX_ZONES];
    for (int i = 0; i < n; i++) hold[i] = clamp01(duty ? duty[i] : 0.0f);

    double base[SIM_KILN_MAX_ZONES], t[SIM_KILN_MAX_ZONES];
    if (!gt_newton(cfg, state, hold, t)) return false;
    for (int i = 0; i < n; i++) base[i] = gt_reading(cfg, state, i, t[i]);
    for (int i = 0; i < n; i++) out->t_reading_c[i] = (float)base[i];

    for (int j = 0; j < n && full; j++) {
        float lo = hold[j] - 0.01f, hi = hold[j] + 0.01f;
        if (lo < 0.0f) lo = 0.0f;
        if (hi > 1.0f) hi = 1.0f;
        float du[SIM_KILN_MAX_ZONES], dl[SIM_KILN_MAX_ZONES];
        for (int k = 0; k < n; k++) { du[k] = hold[k]; dl[k] = hold[k]; }
        du[j] = hi; dl[j] = lo;
        double rh[SIM_KILN_MAX_ZONES], rl[SIM_KILN_MAX_ZONES];
        if (!gt_readings(cfg, state, du, rh) || !gt_readings(cfg, state, dl, rl)) return false;
        for (int i = 0; i < n; i++) {
            out->g_inc[i][j] = (hi > lo) ? (float)((rh[i] - rl[i]) / (double)(hi - lo)) : 0.0f;
        }
        if (hold[j] > 0.0f) {
            float dz[SIM_KILN_MAX_ZONES];
            for (int k = 0; k < n; k++) dz[k] = hold[k];
            dz[j] = 0.0f;
            double rz[SIM_KILN_MAX_ZONES];
            if (!gt_readings(cfg, state, dz, rz)) return false;
            for (int i = 0; i < n; i++) out->g_sec[i][j] = (float)((base[i] - rz[i]) / (double)hold[j]);
        } else {
            for (int i = 0; i < n; i++) out->g_sec[i][j] = out->g_inc[i][j];
        }
    }

    double a[2 * SIM_KILN_MAX_ZONES][2 * SIM_KILN_MAX_ZONES];
    int l_index[SIM_KILN_MAX_ZONES];
    int dim = gt_jacobian(cfg, t, a, l_index);
    int keep[2 * SIM_KILN_MAX_ZONES];
    for (int k = 0; k < dim; k++) keep[k] = 1;
    out->tau_dom_s = gt_slowest_tau(dim, a, keep);
    if (!isfinite(out->tau_dom_s)) return false;
    fr_truth(cfg, state, weights, full, dim, a, l_index, out);
    for (int i = 0; i < n; i++) {
        const sim_plant_cfg_t *p = &cfg->zone[i].plant;
        if (!full) break; /* truth-only: frequency response + tau_dom, no simulated step fits or G cells */
        out->transport_s[i] = p->sensor_delay_s + p->sensor_lag_tau_s +
                              ((p->node_model == SIM_NODE_THREE) ? p->sensor_tau_s : 0.0f);
        if (p->tube_model == SIM_TUBE_TWO_STAGE)
            out->transport_s[i] += sim_tube_tau_wall_s(p, out->t_reading_c[i]) + sim_tube_tau_wire_s(p, out->t_reading_c[i]);
        if (!gt_step_fit(cfg, state, hold, i, 10.0 * (double)out->tau_dom_s, &out->l_apparent_s[i], &out->l_raw_s[i], &out->tau_iso_s[i])) {
            /* NaN only for a zone whose own duty has no effect (dead, welded, weak 0): it has no step to
             * fit. A truncated delay ring or a step that never reaches 63% on a live zone is a real
             * failure of the plant or the window, so the call fails rather than hide it. */
            double own_gain = (double)cfg->zone[i].plant.heater_power_w * (double)weak_scale(state, i);
            if (state && (state->fault[i] == SIM_ZONE_FAULT_ELEMENT_DEAD || state->fault[i] == SIM_ZONE_FAULT_RELAY_WELDED))
                own_gain = 0.0;
            if (own_gain != 0.0) return false;
            out->l_apparent_s[i] = out->l_raw_s[i] = out->tau_iso_s[i] = NAN;
        }
    }
    return true;
}

/* --------------------------------- G1 ------------------------------------ */

bool sim_plant_from_zone_cfg(const zone_cfg_t *zcfg, float ambient_c, sim_plant_cfg_t *out)
{
    if (!zcfg || !out) return false;
    float k_dc = zcfg->model_k_dc;
    float tau_s = zcfg->model_tau_s;
    float dead_time_s = zcfg->model_dead_time_s;

    if (!isfinite(k_dc) || !isfinite(tau_s) || !isfinite(dead_time_s) ||
        k_dc <= 0.0f || tau_s <= 0.0f || dead_time_s < 0.0f) {
        return false;
    }

    out->ambient_c = ambient_c;
    out->heater_power_w = k_dc;
    out->thermal_mass_j_per_c = tau_s;
    out->loss_coeff_w_per_c = 1.0f; /* the free scale h -- see header comment */
    out->sensor_delay_s = dead_time_s;
    out->sensor_lag_tau_s = 0.0f; /* dead_time_s already lumps sensor lag */
    return true;
}

/* --------------------------------- G3 ------------------------------------ */

bool sim_relay_lag_step(sim_relay_lag_t *state, bool commanded, float lag_s, float dt_s)
{
    int lag_steps = (dt_s > 0.0f) ? (int)(lag_s / dt_s + 0.5f) : 0;
    if (lag_steps < 0) lag_steps = 0;
    if (lag_steps >= SIM_RELAY_LAG_RING_MAX) lag_steps = SIM_RELAY_LAG_RING_MAX - 1;

    state->ring[state->head] = commanded;
    if (state->len < SIM_RELAY_LAG_RING_MAX) state->len++;
    int read_idx = state->head - lag_steps;
    while (read_idx < 0) read_idx += SIM_RELAY_LAG_RING_MAX;
    bool out = (lag_steps < state->len) ? state->ring[read_idx] : false;
    state->head = (state->head + 1) % SIM_RELAY_LAG_RING_MAX;
    return out;
}

/* --------------------------------- G4 ------------------------------------ */

float sim_max31856_quantize_tc(float temperature_c)
{
    if (!isfinite(temperature_c)) return temperature_c;
    return roundf(temperature_c / SIM_MAX31856_TC_RESOLUTION_C) * SIM_MAX31856_TC_RESOLUTION_C;
}
