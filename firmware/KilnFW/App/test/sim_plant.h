// sim_plant -- minimal host-side kiln thermal model. TODO.md section 6A.8.
//
// Not a physically-rigorous kiln model -- just enough first-order-lag-plus-
// dead-time behavior (a heating element's thermal mass, heat loss to
// ambient proportional to delta-T, and a transport delay between the
// element and the thermocouple) to falsify pid.c/thermal_guard.c/
// heater_output.c logic bugs cheaply, off-target, before they ever meet a
// real kiln. Pure C, no dependencies beyond libc -- builds with the host
// compiler, not the ESP-IDF cross toolchain.
#ifndef SIM_PLANT_H
#define SIM_PLANT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "max31856_codec.h" /* MAX31856_CHANNEL_COUNT, MAX31856_TC_TEMP_C_PER_LSB */
#include "zones_config_json.h" /* zone_cfg_t -- G1's real-config seam, see sim_plant_from_zone_cfg() */

#ifdef __cplusplus
extern "C" {
#endif

/* Raised 64 -> 128 (ADAPTIVE_FUZZY_EVALUATION.md sec 6.1): at dt=1s the
 * old 64-step capacity silently truncated any sensor_delay_s > 63s (e.g. the
 * kiln-scaled 76.9s dead time collapsed to 64s), which produced a
 * byte-identical row against an unrelated 64.0s cell and looked like proof
 * of a numerical artifact when it was actually the ring running out of room.
 * See sim_plant_state_t::delay_truncated below -- the fix is not just the
 * larger capacity, it's making any remaining truncation loud rather than
 * silent. */
/* Host builds (anything but ESP-IDF, ESP_PLATFORM undefined) get a 512-step ring so 1 s harness steps cover a 360 s
 * dead time (S1 big-kiln x3 preset); the target firmware build (this file is
 * compiled into CONFIG_KILNCTL_SIM_PLANT) keeps 128 so no RAM is added.
 * Truncation stays loud via sim_plant_state_t::delay_truncated, which tests
 * and drivers must check. */
#ifndef SIM_PLANT_DELAY_MAX_STEPS
#if !defined(ESP_PLATFORM)
#define SIM_PLANT_DELAY_MAX_STEPS 512
#else
#define SIM_PLANT_DELAY_MAX_STEPS 128
#endif
#endif

/* SCENARIO_SIMULATION.md WI-1: opt-in three-node model (element / bulk
 * load / sensor tip), selected per-plant via sim_plant_cfg_t::node_model.
 * SIM_NODE_LEGACY (0, the default) takes the ORIGINAL one-node code path in
 * sim_plant_step() completely unchanged -- not a three-node model run with
 * degenerate parameters, deliberately, because a "mathematically
 * equivalent" reparameterisation would perturb floating-point results in
 * the last bits and break sim_iter_tune's pinned 24/21/615 acceptance
 * count. Every field below this comment is read ONLY by
 * sim_plant_three_node_step() and is inert (need not even be initialized)
 * under SIM_NODE_LEGACY. TEST FIXTURE constants only -- never shipped, never
 * written into zones_config, a preset, or a firmware default. */
typedef enum {
    SIM_NODE_LEGACY = 0,
    SIM_NODE_THREE = 1,
} sim_node_model_t;

typedef struct {
    float ambient_c;
    float thermal_mass_j_per_c;  /* how much energy raises the element 1C */
    float heater_power_w;        /* power delivered at duty == 1.0 -- also used as P_max under SIM_NODE_THREE */
    float loss_coeff_w_per_c;    /* heat loss rate = loss_coeff * (T - ambient) */
    float sensor_delay_s;        /* transport delay between element and thermocouple reading */
    float sensor_lag_tau_s;      /* first-order lag on the thermocouple reading itself (thermal mass of the TC) */

    /* -------- SIM_NODE_THREE only (SCENARIO_SIMULATION.md sec 2.1/2.2) -------- */
    sim_node_model_t node_model;  /* SIM_NODE_LEGACY (0) default */
    float c_e_j_per_c;   /* element/near-element gas capacity C_e */
    float c_l_j_per_c;   /* bulk load (ware + refractory) capacity C_l, before load_mass_mult */
    float c_s_j_per_c;   /* sensor tip capacity C_s */
    float g_el_w_per_c;  /* element<->load conductance G_el */
    float g_ea_w_per_c;  /* element->ambient loss conductance G_ea */
    float g_la_w_per_c;  /* load->ambient loss conductance G_la */
    float sensor_tau_s;  /* sensor tip's OWN time constant (total conductance
                           * G_s = c_s_j_per_c / sensor_tau_s); distinct from
                           * sensor_lag_tau_s above, which is an ADDITIONAL
                           * lag applied downstream of this node, same as legacy */
    float sensor_bias_p; /* fraction of the tip's total conductance G_s that
                           * goes to the element rather than the load, [0,1].
                           * G_se = G_s*p, G_sl = G_s*(1-p). "5x closer to the
                           * elements" is INTERPRETED as a 5:1 conductance
                           * ratio, p = 5/6 ~= 0.8333 -- an interpretation,
                           * not a measurement (sec 2.1). p=0 is the
                           * centre-mounted reference case (sensor sees only
                           * the bulk). */
    float c_l_fixed_j_per_c; /* S1: load-node capacity NOT scaled by load_mass_mult
                              * (refractory/structure), added to c_l_j_per_c*mult.
                              * 0 (default) keeps the pre-S1 arithmetic bit-identical. */
    float load_mass_mult; /* multiplies c_l_j_per_c only (sec 2.2); a value
                            * of <= 0 is treated as 1.0 (unset), so a caller
                            * building a SIM_NODE_THREE cfg that does not
                            * care about this scenario need not set it. */
    /* Distributed sensor lag (a thermocouple in a sheath, not a pure transport delay). 0 (default) = the pure delay of sensor_delay_s above,
     * bit-identical to before. N in 1..SIM_PLANT_DIST_MAX: the delay is replaced by a chain of N equal first-order lags whose total mean delay is
     * sensor_delay_s (each tau = sensor_delay_s / N), so low-frequency behaviour keeps the same delay and the high-frequency roll-off becomes
     * gradual (N = 1 one pole, large N approaches the pure delay). The frequency-response truth (sim_kiln_linearise*) follows the same chain. */
    uint8_t sensor_dist_stages;
    /* Thermocouple protection tube (docs/sim/TUBE_LAG_STUDY.md). SIM_TUBE_NONE (0, the default) leaves the model
     * bit-identical to before. SIM_TUBE_TWO_STAGE: the sensor source (the S node, or the element/detached source) is
     * first passed through a TEMPERATURE-DEPENDENT two-stage tube, then through the delay/lag pipeline above:
     *   wall node W (ceramic tube, areal capacity rho cp(T) (r_o^2 - r_i^2)/(2 r_o) per outer area) heated by
     *     natural convection h_conv + radiation eps_t sigma (S^4 - W^4) from the source temperature S;
     *   wire node B (TC wires + junction inside, areal capacity rho cp(T) d/4) heated by gas conduction across the
     *     concentric gap 2 k_air(T) / (d ln(d_i/d)) + radiation eps_w sigma (W^4 - B^4) from the inner wall.
     * A pure cascade (the wires do not load the wall). Every 0 field takes the sim_tube_defaults() value. */
    uint8_t tube_model;
    float tube_od_mm;          /* outer diameter, mm (default 13) */
    float tube_wall_mm;        /* wall thickness, mm (default 2) */
    float tube_rho_kg_m3;      /* wall density (default 2800, mullite; dense alumina ~3700) */
    float tube_eps;            /* outer surface emissivity seen by the chamber (default 0.7) */
    float tube_h_conv_w_m2k;   /* natural convection on the outside (default 6) */
    float tube_wire_d_mm;      /* TC wire / junction lump diameter, mm (default 3.26, 8 AWG) */
    float tube_wire_eps;       /* wire emissivity (default 0.6, oxidised alloy) */
} sim_plant_cfg_t;
#define SIM_TUBE_NONE 0
#define SIM_TUBE_TWO_STAGE 1
#define SIM_PLANT_DIST_MAX 8

typedef struct {
    float element_c;                 /* "true" temperature of the heated mass (node E) */
    float sensor_c;                  /* lagged, delayed reading the thermocouple actually reports */
    float delay_ring[SIM_PLANT_DELAY_MAX_STEPS];
    int   delay_len;                 /* number of valid entries in delay_ring, growing to its capacity */
    int   delay_head;                /* next write position (ring buffer) */
    /* Set (sticky -- never cleared by sim_plant_reset()'s memset-then-set-up
     * path clears it at the START of a new run, but sensor_pipeline_step()
     * sets it again on any tick that truncates) whenever cfg->sensor_delay_s
     * exceeds the ring's capacity (sec 6.1). Every driver MUST check this
     * after a run and refuse the cell rather than silently proceeding on a
     * shortened dead time -- do not weaken this to a log line. */
    bool  delay_truncated;
    float dist_c[SIM_PLANT_DIST_MAX]; /* sensor_dist_stages: the lag chain's states */
    float dist_src_prev;              /* the source the chain was fed on the previous step (first-order hold) */
    float tube_wall_c;                /* SIM_TUBE_TWO_STAGE: tube wall node */
    float tube_bead_c;                /* SIM_TUBE_TWO_STAGE: TC wire/junction node inside the tube (what the TC measures) */

    /* SIM_NODE_THREE only. Always initialized to ambient_c by
     * sim_plant_reset() regardless of node_model (harmless under
     * SIM_NODE_LEGACY, which never reads them). */
    float load_c;          /* soak-mass node L (refractory + ware) -- ground truth no real installation can see */
    float sensor_node_c;   /* sensor tip node S, BEFORE the transport delay/lag pipeline below is applied */
} sim_plant_state_t;

/* Starts both element_c and sensor_c at ambient_c, clears the delay ring. */
void sim_plant_reset(sim_plant_state_t *state, const sim_plant_cfg_t *cfg);

/* Advances the model by dt_s using heater duty in [0,1]. dt_s must stay
 * small and constant enough for SIM_PLANT_DELAY_MAX_STEPS * dt_s to cover
 * cfg->sensor_delay_s, or the delay is clamped to the ring's capacity AND
 * state->delay_truncated is set (sec 6.1) -- the caller must check that flag
 * and refuse the cell rather than silently proceeding on a shortened dead
 * time. Fine for the tick rates this is meant to exercise (1-10s), not a
 * general-purpose variable-timestep integrator. */
void sim_plant_step(sim_plant_state_t *state, const sim_plant_cfg_t *cfg, float duty, float dt_s);

/* WI-1: the opt-in three-node step (SCENARIO_SIMULATION.md sec 2.1).
 * Only valid when cfg->node_model == SIM_NODE_THREE -- the caller is
 * responsible for choosing which step function to call per plant; this file
 * does not dispatch on node_model itself, so SIM_NODE_LEGACY plants must go
 * through sim_plant_step() unchanged, preserving its bit-identical output.
 * Advances E, L and S from one common snapshot (locals hold the deltas
 * before any of the three state fields are mutated), so the order of the
 * three balance equations cannot matter. Reuses the existing transport-delay
 * ring and sensor_lag_tau_s first-order lag, applied to S instead of to E,
 * so the MAX31856 quantiser/noise/fault paths downstream keep working
 * unchanged. */
void sim_plant_three_node_step(sim_plant_state_t *state, const sim_plant_cfg_t *cfg, float duty, float dt_s);

/* ---- ABI-freshness guard (added 2026-09-14, see
 * docs/audits/sim_iter_tune_stale_object_triage_2026-09-14.md) ----
 *
 * WI-1 grew sim_plant_cfg_t/sim_plant_state_t. Every one of this file's
 * consumers is passed pointers to these structs across a translation-unit
 * boundary, so if any TU that touches them (a harness's .c file, or a
 * leftover .obj from before WI-1) was compiled against a DIFFERENT
 * sim_plant.h than sim_plant.c itself -- a stale object file, or a
 * deliberate partial revert during investigation -- the mismatch is
 * undefined behaviour: silently wrong numbers (a moved acceptance bar) or
 * a crash, with no diagnostic pointing at the real cause. That exact shape
 * cost an investigating agent a false "the baseline is broken" conclusion
 * on 2026-09-14, when the actual fault was stale/mismatched objects from a
 * partial manual rebuild, not any defect in firing_score.c/firing_compare.c.
 *
 * sim_plant_assert_abi_fresh_impl() is defined once, in sim_plant.c, and
 * compares the sizes it computes locally (i.e. as sim_plant.c's own
 * compilation sees these structs) against whatever the CALLING TU passes
 * in via the macro below (i.e. as that TU's own compilation sees them). A
 * mismatch means at least one of the linked .o files was built against a
 * different version of this header -- exactly the class of bug this guard
 * exists to catch -- and it aborts loudly naming both sizes rather than
 * letting the program run on a corrupted struct. Call
 * SIM_PLANT_ASSERT_ABI_FRESH() once near the top of main() in any host
 * harness that links sim_plant.c together with other .c files that also
 * touch these structs (sim_iter_tune.c, sim_wide_temp_sweep.c, the
 * test_sim_plant_three_node.c / test_closed_loop.c host tests). */
void sim_plant_assert_abi_fresh_impl(size_t caller_state_size, size_t caller_cfg_size, const char *caller_file);
#define SIM_PLANT_ASSERT_ABI_FRESH() \
    sim_plant_assert_abi_fresh_impl(sizeof(sim_plant_state_t), sizeof(sim_plant_cfg_t), __FILE__)

/* ------------------------------------------------------------------------
 * WI-1's decomposition helper (docs/audits/scenario_factorial_design_2026-09-14.md
 * sec 9, docs/audits/three_node_decomposition_helper_2026-09-14.md) -- given
 * a measured aggregate FOPDT (k, tau) and a target (Bi, phi), solves for the
 * three-node LOSS/CAPACITY network (heater_power_w, c_e_j_per_c, c_l_j_per_c,
 * g_el_w_per_c, g_ea_w_per_c, g_la_w_per_c) whose aggregate step response
 * reproduces that same (k, tau). Exact closed form, not a numerical solve --
 * see the doc for the derivation. Scope: the (E,L) subsystem only. The
 * sensor node (c_s_j_per_c, sensor_tau_s, sensor_bias_p) and the transport
 * pipeline (sensor_delay_s, sensor_lag_tau_s) are OUT OF SCOPE and untouched
 * by this call -- S has no feedback into dE/dt or dL/dt, so it cannot affect
 * (k, tau) at all; set those fields on *out yourself for axis A3/dead-time,
 * independently of this call. ambient_c, node_model and load_mass_mult are
 * likewise untouched (load_mass_mult multiplies c_l_j_per_c at STEP time,
 * not at decomposition time -- decompose first, then apply the A1 multiplier
 * on top if that scenario axis is in play; the whole point of matching
 * (k, tau) here is at load_mass_mult's implicit unity baseline).
 *
 * Convention pinning the one remaining degree of freedom: c_e_j_per_c ==
 * c_l_j_per_c (equal-capacity split). (Bi, phi) plus the k-DC-gain equation
 * pin (g_el, g_ea, g_la) up to the single overall conductance scale, which
 * the k equation then pins exactly; that leaves the (C_e, C_l) split as the
 * only remaining freedom against the single tau equation -- one equation,
 * one convention, zero remaining slack. See the doc for why C_e=C_l was
 * chosen over the alternatives considered.
 *
 * Refuses (returns false, leaves *out unmodified) rather than silently
 * clamping, per the design doc's degenerate-case requirement, when:
 *   - req->bi <= 0 (Bi -> 0 makes g_el_w_per_c infinite -- the isothermal
 *     limit is a real regime but is not representable as a finite
 *     conductance; callers wanting near-isothermal behaviour should pick a
 *     small but strictly positive Bi, e.g. 0.05, not zero);
 *   - req->phi < 0 or req->phi > 1 (a loss split outside [0,1] would require
 *     a negative g_ea_w_per_c or g_la_w_per_c);
 *   - req->k or req->tau_s is non-finite or <= 0.
 * The resulting g_el/g_ea/g_la/c_e/c_l are always finite and strictly
 * positive when this returns true -- proven in the doc, not just asserted
 * here (the discriminant of the pole equation is a sum of squares, so the
 * two-pole system is guaranteed real and stable for every admissible
 * (Bi, phi), and the dominant-pole magnitude is always < the fast pole's).
 */
typedef struct {
    float k;      /* target aggregate steady-state gain, same units as heater_power_w
                    * (matches sim_plant_from_zone_cfg()'s convention: heater_power_w = k,
                    * i.e. the free loss scale h = 1 -- see that function's own comment) */
    float tau_s;  /* target aggregate DOMINANT (slow) time constant, seconds */
    float bi;     /* Bi = (G_ea+G_la)/G_el, external-loss vs internal-transport resistance; > 0 */
    float phi;    /* phi = G_ea/(G_ea+G_la), element-side share of total ambient loss; in [0,1] */
} sim_plant_decompose_req_t;

bool sim_plant_decompose_three_node(const sim_plant_decompose_req_t *req, sim_plant_cfg_t *out);

/* ------------------------------------------------------------------------
 * sim_kiln -- N coupled zones plus injectable faults (TODO.md 6A.8's
 * "N coupled zones, inter-zone conductance, a radiative loss term,
 * injectable faults" bullet).
 *
 * Same first-order model as the single-zone plant above, extended with:
 *   - a conductance matrix, so zone i's elements really do heat zone j's
 *     thermocouple. This is what makes the cross-gain matrix TODO.md
 *     6A.5(b) captures during autotune testable off-target, and what guard
 *     8's threshold (6A.5's last bullet) eventually needs a real number
 *     from;
 *   - an optional radiative loss term, because a kiln's plant gain falls
 *     with temperature (the reason 6A.4 wants gain-scheduling bands) and a
 *     purely linear model can never show that;
 *   - per-zone fault injection, since the failures the guard suite exists
 *     to catch (welded contact, dead element, a thermocouple that fell out
 *     of the kiln body) cannot be provoked safely on real hardware.
 *
 * Faults are indexed by *physical* zone. cfg->sensor_map is applied on top,
 * at read time only: sim_kiln_reading_c(state, cfg, i) returns the pipeline
 * output of physical zone cfg->sensor_map[i]. So "TC frozen on zone 0" plus
 * "zones 0 and 1 swapped at the connector" means zone 1's reading is the
 * frozen one -- which is exactly how a real miswire behaves.
 * ------------------------------------------------------------------------ */

#define SIM_KILN_MAX_ZONES 3

typedef enum {
    SIM_ZONE_FAULT_NONE = 0,
    SIM_ZONE_FAULT_ELEMENT_DEAD,  /* relay closes, no heat delivered (open element) -- guard 1 */
    SIM_ZONE_FAULT_RELAY_WELDED,  /* full power regardless of commanded duty -- guard 3 */
    SIM_ZONE_FAULT_TC_DETACHED,   /* electrically fine, physically out of the kiln body -- guard 1/8 */
    SIM_ZONE_FAULT_TC_FROZEN,     /* answers SPI, stopped converting -- guard 7 */
    SIM_ZONE_FAULT_TC_OPEN,       /* reads NaN, i.e. THERMO_FAULT_OPEN -- guard 6 */
} sim_zone_fault_t;
/* S1: a weak element is NOT a fault-slot value: sim_kiln_state_t::weak_fraction[]
 * is independent of fault[], so it coexists with (and survives) any fault
 * injection, e.g. a later TC fault. See sim_kiln_inject_element_weak(). */

/* S1 (docs/AUTOTUNE_ALL_ZONES.md sec 7.1). SOURCE (0) is the default and
 * the ORIGINAL model, bit-identical to before S1: coupling_w_per_c[i][j] is W
 * into zone i per unit of zone j's duty. EXCHANGE reads exchange_w_per_c[i][j]
 * as a conductance on (T_j - T_i): power into zone i's element is
 * exchange_w_per_c[i][j] * (T_j - T_i) summed over j (conserves energy when the
 * matrix is symmetric; coupling_w_per_c is ignored in this mode). */
typedef enum {
    SIM_COUPLING_SOURCE = 0,
    SIM_COUPLING_EXCHANGE = 1,
} sim_coupling_mode_t;

typedef struct {
    sim_plant_cfg_t plant;             /* per-zone element mass/power/loss/sensor delay+lag */
    float radiative_coeff_w_per_k4;    /* extra loss = coeff * ((T+273.15)^4 - (Tamb+273.15)^4); 0 disables */
    float extra_loss_w_per_c;          /* S1: additional linear lid/top loss on the element, W per C above ambient; 0 disables */
} sim_kiln_zone_cfg_t;

/* ownerkiln round 4 plant (docs/sim/OWNERKILN_MODEL.md, design: the Python model docs/sim/data/ownerkiln/fit/model.py). ok4.on == false (the default, every other plant) bypasses
 * everything: sim_kiln_step / sim_kiln_reading_c / sim_kiln_set_uniform / sim_kiln_reset behave exactly as before. ok4.on: the three zones are ONE coupled implicit system of
 * SIM_OK4_N nodes (per zone a hot-face node H that gets the heater power and drives the thermocouple, an internal-mass node M, an 8-node cylindrical side wall; a floor slab on
 * the bottom zone and a lid slab on the top), advanced by one backward-Euler step per sim_kiln_step with conductances frozen at the start of the step (the same scheme as the Python
 * replay). Node order: H0 H1 H2, M0 M1 M2, side wall z=0..2, floor, lid. The zone plant configs only carry the tube sensor, the heater power and the ambient. */
#define SIM_OK4_NW 8
#define SIM_OK4_SLOW (6 + 5 * SIM_OK4_NW) /* first of the three optional slow-store nodes (ownerkiln3): isolated and inert while slow_j_per_k is 0, so every older plant is unchanged */
#define SIM_OK4_N (SIM_OK4_SLOW + 3)
typedef struct {
    bool on;
    double mass_j_per_k;       /* internal mass M at 600 C (shelves, posts, ware) */
    double mass_share[3];      /* bottom / mid / top share of M */
    double hx_w_m2k;           /* convective exchange between neighbouring hot faces, W/m2K on the 0.268 m2 cross section */
    double fx;                 /* radiative exchange factor (x 4 sigma Tm^3) */
    double beta0;              /* upward plume share of the heater power at the 8 / (8 + 4 eps sigma T^3) reference */
    double g_inf_w_per_k;      /* bottom infiltration (air in at the bottom, out at the top) */
    double a_rad_m2;           /* top radiating opening */
    double xgrow;              /* growth of both extra losses above 600 C relative to their law (1 = as run) */
    double wall_rho_mult;      /* ownerkiln2 only: multiplier on the brick density of the wall slabs (0 or 1 = none, the plant of every other generation) */
    double xg950;              /* ownerkiln2 only: a further factor on that growth above 950 C (0 or 1 = none, the plant of every other generation) */
    double slow_j_per_k;       /* ownerkiln3 only: a slow heat store per zone (this capacity x the zone's mass share) linked to the internal mass node with the time constant slow_tau_s; 0 = none (every older plant) */
    double slow_tau_s;
    double hiloss;             /* brick conductivity growth above 600 C scaled by this */
    double wall_m;             /* brick thickness (side, floor, lid) */
    double floor_k_mult, lid_k_mult;
    double c_face_j_per_k;     /* hot face node capacity (elements + air) */
    double am_m2_per_kjk;      /* radiating area of the internal mass per kJ/K */
    double eps_skin;           /* jacket emissivity */
    double power_slope_per_c[3]; /* heater power falls linearly with the hot face temperature (I(T)/I0), per C, hot face capped at 1400 C */
    double offset_c[3];        /* reading offset: reading = bead - offset */
    /* ONEZ-PLANT: the TRUE one-zone variant (sim_kiln_ownerkiln_make_one_zone). one_zone: the cfg has zone_count 1; its duty[0] drives ALL THREE element groups (group z gets
     * duty[0] x zone[0].heater_power_w x one_zone_share[z] x the same temperature factor as before), the ONE thermocouple is the section tc_node (0 bottom, 1 mid, 2 top) and is
     * zone 0 of the state (state->zone[0] = that section's face / mass / sensor node), the other two sections fill state->zone[1..2] in section order. The coupled system keeps
     * all three sections: state->ok4_t[0..2] (face) and [3..5] (mass) stay the TRUE temperature of every section. Faults and weak factors of zone 0 apply to the one relay (all groups). */
    bool one_zone;
    int tc_node;
    double one_zone_share[3];  /* element group z power as a multiple of zone[0].plant.heater_power_w (share[0] = 1) */
} sim_ok4_cfg_t;

typedef struct {
    int   zone_count;
    sim_kiln_zone_cfg_t zone[SIM_KILN_MAX_ZONES];
    /* ADDITIVE source-gain coupling: coupling_w_per_c[i][j] is the power
     * (W) delivered into zone i's element balance per unit of zone j's
     * commanded duty (u_j in [0,1]) -- NOT a conductance on (T_j - T_i).
     * Matches the firmware's model class (zone_coupling_solve.c's
     * G = diag(model_k_dc) + coupling_coeff, off-diagonals driven by the
     * neighbour's duty, not the temperature difference between zones) --
     * see sim_kiln_step()'s own comment for why the two must agree.
     * Not necessarily symmetric even in physical reality (nothing requires
     * zone i to warm zone j exactly as much as the reverse), and nothing
     * here enforces symmetry either way. [i][i] is ignored. */
    float coupling_w_per_c[SIM_KILN_MAX_ZONES][SIM_KILN_MAX_ZONES];
    /* Zone i reads physical zone sensor_map[i]'s thermocouple. Identity
     * (sensor_map[i] == i) unless a test is modeling swapped connectors.
     * sim_kiln_reset() fills the identity map if zone_count is set and the
     * map is all zeroes. */
    int   sensor_map[SIM_KILN_MAX_ZONES];
    float sensor_noise_c;              /* peak-to-peak deterministic noise added at read time; 0 disables */
    /* ---- S1 additions; all-zero == pre-S1 behaviour ---- */
    sim_coupling_mode_t coupling_mode; /* SIM_COUPLING_SOURCE (default) or SIM_COUPLING_EXCHANGE */
    float exchange_w_per_c[SIM_KILN_MAX_ZONES][SIM_KILN_MAX_ZONES]; /* EXCHANGE only; [i][i] ignored */
    /* Supply-power random walk: a common multiplier m on every element's
     * delivered power, starting at 1, stepping by a seeded deterministic
     * Gaussian-ish increment with std amp*sqrt(dt/3600) (so std = amp after
     * 1 h), clamped to [1-2*amp, 1+2*amp]. amp = 0 disables (default);
     * 0.02 is the plan's +-2% at 1 h scale. Uses its own RNG, never the
     * sensor-noise one. */
    float supply_walk_amp;
    uint32_t supply_walk_seed;         /* 0 selects a fixed default seed */
    /* Opt-in Kahan-compensated accumulation of the E/L/S node states in
     * sim_kiln_step(). float32 Euler sticks short of steady state at kiln
     * temperatures (the per-step change falls below half an ulp near 1100 C:
     * ~0.1-0.6 C error, ~1 C per unit duty in finite-difference gains), which
     * is a plant artefact, not physics. Default false keeps the pre-S1 path
     * bit-identical; every big-kiln preset sets it. */
    bool compensated_accumulation;
    sim_ok4_cfg_t ok4;                 /* ownerkiln round 4 plant; ok4.on == false (zero) = every other plant */
} sim_kiln_cfg_t;

typedef struct {
    sim_plant_state_t zone[SIM_KILN_MAX_ZONES];
    sim_zone_fault_t  fault[SIM_KILN_MAX_ZONES];
    float             frozen_c[SIM_KILN_MAX_ZONES];   /* value latched when TC_FROZEN was injected */
    /* Deterministic LCG, advanced once per sim_kiln_step() rather than per
     * read, so sim_kiln_reading_c() can stay const and repeated reads within
     * one tick agree with each other (a controller that read the same
     * channel twice and got two different numbers would be modeling a bug
     * this sim does not have). */
    uint32_t          rng;
    bool              substep_capped;   /* sim_kiln_step needed more than 64 sub-steps (stiffness estimate): the result is not trustworthy */
    /* S1 */
    float             weak_fraction[SIM_KILN_MAX_ZONES]; /* delivered power fraction, 1.0 = healthy; independent of fault[] */
    float             tc_coupling[SIM_KILN_MAX_ZONES]; /* E3r: fraction of the element's rise a displaced (TC_DETACHED) thermocouple still follows; 0 = the stock DETACHED_TC_COUPLING */
    float             supply_mult;     /* current supply-walk multiplier (1.0 when disabled) */
    uint32_t          supply_rng;
    float             comp[SIM_KILN_MAX_ZONES][3]; /* Kahan carries for E, L, S (compensated_accumulation) */
    double            ok4_t[SIM_OK4_N]; /* ok4 plant node temperatures (cfg->ok4.on only) */
    /* TCNOISE study (host only, default off, env KILN_TCNOISE): additive reading disturbance that follows the zone's own relay; see sim_plant.c tcn_step */
    float             tcn_x[SIM_KILN_MAX_ZONES]; bool tcn_prev_on[SIM_KILN_MAX_ZONES]; bool tcn_have_prev[SIM_KILN_MAX_ZONES]; uint32_t tcn_rng; uint32_t tcn_edges; bool tcn_edge_now;
    bool              ok4_one_zone;    /* copy of cfg->ok4.one_zone set by sim_kiln_reset: the zone[] views are then [thermocouple section, other, other], the true sections are ok4_t[0..2] bottom / mid / top */
} sim_kiln_state_t;

/* The TRUE face (sensor node) temperature of section q (0 bottom, 1 mid, 2 top) for trip records and peak tracking: state->zone[q].sensor_node_c for every plant but the one-zone ownerkiln. */
static inline float sim_kiln_true_section_c(const sim_kiln_state_t *s, int q) { return s->ok4_one_zone ? (float)s->ok4_t[q] : s->zone[q].sensor_node_c; }

/* ok4 only: the jacket (skin) temperature of each of the five slabs (side bottom / mid / top, floor, lid), C. */
void sim_ok4_skin_c(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, double out[5]);

void sim_kiln_reset(sim_kiln_state_t *state, sim_kiln_cfg_t *cfg);

/* Study knob, default off (1, 1): total loss x (1 -> loss_hi from 900 to 1300 C), element power x (1 -> power_hi from 20 to 1300 C). Three-node zones only. */
void sim_kiln_set_mismatch(float loss_hi, float power_hi);

/* Injects (or with SIM_ZONE_FAULT_NONE, clears) a fault on one physical
 * zone, latching the current reading for TC_FROZEN. */
void sim_kiln_inject_fault(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, int zone, sim_zone_fault_t fault);

/* S1: ELEMENT_WEAK -- the element delivers only `fraction` (clamped to [0,1],
 * 1 = healthy) of its power, both into its own zone and into neighbours via
 * source-gain coupling. Independent of the fault slot. */
void sim_kiln_inject_element_weak(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, int zone, float fraction);

/* Advances every zone one step. duty[] is one commanded duty per zone, in
 * [0,1] -- what the controller *commanded*, before fault injection rewrites
 * what the hardware actually does (a welded relay ignores it entirely).
 * Elements are updated simultaneously from the same starting temperatures,
 * so coupling is not order-dependent. */
void sim_kiln_step(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, const float *duty, float dt_s);

/* The reading zone i's thermocouple reports: sensor-mapped, fault-modified,
 * noise-added. Returns NaN for SIM_ZONE_FAULT_TC_OPEN -- the caller is
 * expected to treat that the way profile_executor.c does (sensor_ok=false
 * into thermal_guard's guard 6), not to special-case it here. */
float sim_kiln_reading_c(const sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, int zone);

/* True element temperature of a physical zone -- the ground truth a real
 * controller never gets to see. For assertions only. */
float sim_kiln_element_c(const sim_kiln_state_t *state, int zone);

/* ------------------------------------------------------------------------
 * S1 ground truth. These read the plant's own equations (not a fit), so a
 * tuner's identification can be scored against them. Zones may be legacy
 * one-node or SIM_NODE_THREE (E,L eliminated analytically at steady state);
 * radiative loss, extra lid loss, both coupling modes, faults and the
 * current supply multiplier (state may be NULL: no faults, multiplier 1) are
 * honoured (TC_DETACHED reads ambient + 5% of the element rise, as the plant
 * does; a three-node zone with sensor_tau_s == 0 has a frozen tip node in the
 * plant, which ground truth does NOT model: use sensor_tau_s > 0).
 * "Reading" = what the zone's thermocouple settles to (E for a legacy zone,
 * S for a three-node zone), before sensor_map / noise.
 * ------------------------------------------------------------------------ */

/* Steady-state element and reading temperatures for constant duty[] (Newton
 * with a finite-difference Jacobian and backtracking). Returns false if it
 * does not converge (e.g. an unreachable runaway) -- outputs are then
 * unspecified. Either output pointer may be NULL. */
bool sim_kiln_steady_state(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty,
                           float *element_c_out, float *reading_c_out);

typedef struct {
    int   n;
    float t_reading_c[SIM_KILN_MAX_ZONES];                          /* steady reading at the hold */
    /* G_inc[i][j] = d reading_i / d duty_j at the hold (central difference
     * of the steady state, step 0.01 clamped into [0,1]). */
    float g_inc[SIM_KILN_MAX_ZONES][SIM_KILN_MAX_ZONES];
    /* G_sec[i][j] = (reading_i(hold) - reading_i(hold with duty_j = 0)) / hold_j: the
     * secant gain from zero drive in column j up to the hold. Falls back to
     * g_inc when hold_j == 0. */
    float g_sec[SIM_KILN_MAX_ZONES][SIM_KILN_MAX_ZONES];
    /* Apparent FOPDT of the zone's own reading for a small step in its own
     * duty with every neighbour's DUTY held (neighbour temperatures respond
     * through the coupling, as they would in a one-zone-at-a-time step).
     * Obtained by simulating that step (dt 5 s, compensated accumulation,
     * supply walk off) from the exact steady state at the hold and applying
     * the same 28.3% / 63.2% two-point fit the removed pid_autotune.c uses:
     * tau = 1.5*(t63-t28), L = t63 - tau. This is what a step/relay
     * identification actually sees, INCLUDING the element-load fast pole,
     * which is NOT a clean FOPDT on a three-node kiln: the fast element-load pole
     * (~24% of the step) makes t28 early, so the two-point L can clamp to 0 while
     * tau_iso_s sits below tau_dom_s. tau_iso_s is that apparent tau.
     * transport_s = sensor_delay + sensor_lag (+ three-node tip tau): the
     * pure dead-time part only, reported separately.
     * tau_dom_s = slowest pole of the whole coupled thermal system
     * (eigen-analysis of the linearised states). */
    float tau_iso_s[SIM_KILN_MAX_ZONES];
    float l_apparent_s[SIM_KILN_MAX_ZONES];   /* clamped at 0 exactly as the removed pid_autotune.c does */
    float l_raw_s[SIM_KILN_MAX_ZONES];        /* t63 - tau before the clamp; negative when the fast element-load pole
                                               * makes the early rise look like gain rather than delay */
    float transport_s[SIM_KILN_MAX_ZONES];
    float tau_dom_s;

    /* ---- Exact, method-independent truth (frequency response) ----
     * The two-point fields above (tau_iso_s, l_apparent_s, l_raw_s) are a
     * DIAGNOSTIC of what a 28.3/63.2% step fit sees on this non-FOPDT plant
     * (l_raw is large and negative); do not gate an identification on them.
     * The fields below come from the linearised thermal model at the hold:
     * G_ij(s) = C (sI - A)^-1 B_j * tip filter * e^(-s*delay) (reading i from
     * duty j), no simulation. "Own loop" = G_ii; "common mode" = the mean
     * over zones of the reading response to ALL duties moved together.
     *   k_*          steady gain (own: G_ii(0); common: mean_i sum_j G_ij(0))
     *   ku_k_*       Ku*K, K times the ultimate gain (phase -180 deg point)
     *   tu_*_s       ultimate period 2*pi/wu
     *   tau_u_*, l_u_*  FOPDT matched at wu: tau = sqrt((K*Ku)^2-1)/wu,
     *                L = (pi - atan(wu*tau))/wu  (NaN if K*Ku < 1)
     *   phase_wc_rad[i]  unwrapped phase of zone i's response to the common
     *                input at the common-mode ultimate frequency wc
     *   k_climb[i]   initial no-loss climb rate of the READING per unit own duty,
     *                P_i/(C_e + C_load total) in C/s (x0.05 for a detached TC);
     *                tau_climb_own = K_own/k'; tau_climb_common = K_common/mean_i k'_common,i
     *                where k'_common,i adds the additive neighbour power. NOTE the additive
     *                coupling b[i][j] is taken as zero when zone j's duty has no effect
     *                (dead, welded, weak 0), which is exactly what the plant does there. */
    float k_own[SIM_KILN_MAX_ZONES];
    float ku_k_own[SIM_KILN_MAX_ZONES];
    float tu_own_s[SIM_KILN_MAX_ZONES];
    float tau_u_own_s[SIM_KILN_MAX_ZONES];
    float l_u_own_s[SIM_KILN_MAX_ZONES];
    float k_common;
    float ku_k_common;
    float tu_common_s;
    float tau_u_common_s;
    float l_u_common_s;
    float wc_common_rad_s;
    float phase_wc_rad[SIM_KILN_MAX_ZONES];
    float k_climb_c_per_s[SIM_KILN_MAX_ZONES];
    float tau_climb_own_s[SIM_KILN_MAX_ZONES];
    float tau_climb_common_s;
    /* pi + the deepest local minimum of the unwrapped common-mode phase BEFORE the -180 deg crossing
     * (a "fold": phase dips close to -pi, recovers, and crosses later, so a few % of delay change
     * moves Tu by tens of %). pi when the phase falls monotonically to -pi. An ill-conditioned
     * truth has margin < 0.2 rad. */
    float phase_margin_common_rad;
    float phase_margin_own_rad[SIM_KILN_MAX_ZONES]; /* same for each zone's own loop */
} sim_kiln_linearisation_t;

/* Slowest pole time constant of the whole coupled thermal system at the hold
 * (cheap: no step simulation). */
bool sim_kiln_slowest_tau(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty, float *tau_out);

/* ---- Protection tube (docs/sim/TUBE_LAG_STUDY.md) ----
 * sim_tube_defaults: tube_model = SIM_TUBE_TWO_STAGE and the default geometry (13 mm OD, 2 mm wall mullite, 8 AWG wires).
 * sim_tube_tau_wall_s / sim_tube_tau_wire_s: the small-signal time constant of each stage at a uniform temperature
 * t_c (capacity / total linearised conductance). tau_eff = wall + wire is the ramp lag per unit rate (the cascade's
 * mean delay); the 63 % step time is about tau_eff for well-separated stages. NaN when the tube is off. */
void sim_tube_defaults(sim_plant_cfg_t *p);
float sim_tube_tau_wall_s(const sim_plant_cfg_t *p, float t_c);
float sim_tube_tau_wire_s(const sim_plant_cfg_t *p, float t_c);

/* Puts the plant exactly on its steady state for constant duty[] (element,
 * load, tip, sensor and delay ring), clearing Kahan carries. False if the
 * steady state does not converge. For starting approach/step tests at a hold
 * without simulating a multi-tau warm-up. */
void sim_kiln_set_uniform(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, float temp_c); /* tube study: every node of every zone at temp_c */
bool sim_kiln_set_steady(sim_kiln_state_t *state, const sim_kiln_cfg_t *cfg, const float *duty);

/* Fills *out at the hold duty[] (cfg->zone_count zones). False if the steady
 * state does not converge. */
bool sim_kiln_linearise(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty,
                        sim_kiln_linearisation_t *out);

/* Frequency-response truth only (tau_dom, t_reading, the exact Ku/Tu/L/climb fields): skips the
 * G_inc/G_sec finite differences, the simulated step fits and phase_wc_rad, so it is much cheaper.
 * The skipped fields g_inc, g_sec, transport_s, l_apparent_s, l_raw_s, tau_iso_s and phase_wc_rad
 * are NaN. Same weights as
 * sim_kiln_linearise_weighted (NULL = all 1). */
bool sim_kiln_linearise_truth(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty,
                              const float *weights, sim_kiln_linearisation_t *out);

/* As sim_kiln_linearise, but the common mode drives zone j with weights[j] * u_c (the M1
 * relay's u_i = w_i u_c, balance weights from the hold duties) instead of all zones equally.
 * Affects k_common, ku_k_common, tu_common_s, tau_u/l_u_common, phase_wc_rad, phase_margin_common_rad
 * and tau_climb_common_s (k'_i = sum_j w_j b_ij cap_e/cap, additive neighbour power included).
 * weights NULL = all 1. Own-loop fields are unaffected. */
bool sim_kiln_linearise_weighted(const sim_kiln_cfg_t *cfg, const sim_kiln_state_t *state, const float *duty,
                                 const float *weights, sim_kiln_linearisation_t *out);

/* ------------------------------------------------------------------------
 * G1 (ITER_TUNE_REDESIGN.md sec 6.1/6.2) -- build a sim_plant_cfg_t from
 * the board's REAL measured FOPDT parameters (zone_cfg_t::model_k_dc/
 * model_tau_s/model_dead_time_s -- the same fields zone_model_at()'s
 * passthrough seam reads, zones_config_accessors.c/.h) instead of hand-set
 * constants, so a harness built on this cannot silently drift from the
 * on-flash config schema. Deliberately takes a `const zone_cfg_t *` rather
 * than calling zone_model_at()/zones_config_get_model() directly: those
 * read a file-scope global inside zones_config_accessors.c, which would
 * force every caller of this function (including host tests that link
 * sim_plant.c but never touch zones_config, e.g. test_sim_kiln.c) to also
 * link the whole zones_config_accessors.c/zones_config_json.c/NVS stack.
 * Passing the struct keeps the schema dependency (the actual point of G1)
 * without the link-time one; a caller that already has zones_config loaded
 * fetches with zone_model_at()/zones_config_get_model() and passes the
 * result in.
 *
 * Mapping (sec 6.2, exact up to one free scale h = loss_coeff_w_per_c = 1.0):
 *   heater_power_w        = model_k_dc         (steady-state gain K)
 *   thermal_mass_j_per_c  = model_tau_s         (time constant tau = C/h)
 *   sensor_delay_s        = model_dead_time_s   (identified dead time L)
 *   sensor_lag_tau_s      = 0                   (L already lumps sensor lag;
 *                                                 splitting it would double-count)
 * Units become nominal, not physical -- fine, because nothing downstream of
 * sim_plant_step()/sim_kiln_step() scores watts, only input/output dynamics,
 * which this mapping reproduces exactly.
 *
 * Returns false (leaving *out unmodified) if any of model_k_dc/model_tau_s/
 * model_dead_time_s is non-finite or non-positive (a zone whose model has
 * never been fitted reads 0 for all three -- see zones_config_migrate.c --
 * and 0 tau/heater_power would divide by zero in sim_plant_step()). */
bool sim_plant_from_zone_cfg(const zone_cfg_t *zcfg, float ambient_c, sim_plant_cfg_t *out);

/* G1's coupling counterpart: sim_kiln_step() now uses the ADDITIVE
 * source-gain coupling model (see that function's own comment), the same
 * model class the firmware's zone_coupling_solve.c solves
 * (G = diag(model_k_dc) + coupling_coeff). In that model class the measured
 * cross-gain coupling_coeff[i][j] (zone i's rise per unit duty in zone j,
 * as zones_config_get_coupling()/coupling_at() report it) *is* the
 * conductance sim_kiln wants -- coupling_w_per_c[i][j] = coupling_coeff[i][j]
 * directly, no fit or k_dc-scaled algebraic cut required. The two functions
 * that used to live here (sim_kiln_coupling_from_cross_gain(), an algebraic
 * first cut for the retired temperature-difference exchange model, and
 * sim_kiln_coupling_fit_iterative(), its numerical refinement) both existed
 * to compensate for that older model's loading behaviour and are
 * unnecessary now that the coefficient is used as-is; removed
 * 2026-09-10, see docs/audits/sim_credibility_gate_real_cause_2026-09-10.md. */

/* ------------------------------------------------------------------------
 * G3 (plan sec 6.1) -- relay actuation lag: a fixed transport delay on the
 * *commanded relay state* itself, distinct from sim_plant_cfg_t's
 * sensor_delay_s (which sits on the reading, not the actuator). This is the
 * exact mechanism that defeated relay-feedback autotune identification on
 * the bench (project_relay_ident_actuation_lag.md): 1 Hz relay-law switching
 * actuated through a 60 s heater_output.c PWM window, with actuation lag on
 * top, jittering every edge past the fit tolerance. Ring-buffer delay line
 * on a bool, same shape as sim_plant_state_t's own delay_ring.
 * ------------------------------------------------------------------------ */
#define SIM_RELAY_LAG_RING_MAX 8

typedef struct {
    bool ring[SIM_RELAY_LAG_RING_MAX];
    int  head;
    int  len;
} sim_relay_lag_t;

/* Feeds `commanded` in, returns the relay state lag_s in the past (clamped to
 * the ring's capacity, same "acceptable approximation, not a general
 * variable-timestep model" posture as sim_plant.c's own sensor delay). Call
 * once per tick per zone with a fresh sim_relay_lag_t (zero-initialize, e.g.
 * via memset, before the first call -- there is no separate reset function
 * because there is no cfg to reset against, unlike sim_plant_reset()). */
bool sim_relay_lag_step(sim_relay_lag_t *state, bool commanded, float lag_s, float dt_s);

/* ------------------------------------------------------------------------
 * G4 (plan sec 6.1) -- MAX31856 quantisation. Real hardware resolution is
 * NOT 1/MAX31856_TC_TEMP_C_PER_LSB (0.000244 C): that constant is the LSB
 * weight of the raw 24-bit LTCB register word, but max31856_decode_tc()
 * (max31856_codec.c) masks the low 5 bits of that word to 0 before decoding
 * (LTCBL[4:0] is documented don't-care) -- the header comment on
 * MAX31856_TC_TEMP_C_PER_LSB itself says so: "equivalently 0.0078125 degC
 * per 19-bit code". The achievable resolution is therefore
 * 32 * MAX31856_TC_TEMP_C_PER_LSB = 0.0078125 C (2^-7 C, the datasheet's
 * documented 19-bit linearized-TC resolution), not the raw-register LSB.
 * Quantizing at the finer, wrong constant would let the harness exercise
 * precision the real converter never delivers -- exactly the "unquantized
 * synthetic data hides real branches" bug class this gap exists to close. */
#define SIM_MAX31856_TC_RESOLUTION_C (32.0f * MAX31856_TC_TEMP_C_PER_LSB)

/* Rounds to the nearest real MAX31856 code; passes NaN through unchanged
 * (an open/fault reading has no code to round to). Apply AFTER sim_kiln's
 * own sensor noise and BEFORE the value reaches any controller code, per
 * plan sec 6.1's G4 row. */
float sim_max31856_quantize_tc(float temperature_c);

#ifdef __cplusplus
}
#endif

#endif // SIM_PLANT_H
