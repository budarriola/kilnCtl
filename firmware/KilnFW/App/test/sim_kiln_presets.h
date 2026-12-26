// sim_kiln_presets -- S1 (docs/AUTOTUNE_ALL_ZONES.md sec 7.1) plant
// presets for the all-zones autotune simulations. TEST FIXTURE constants only:
// never shipped, never written into zones_config or a firmware default.
//
// The big-kiln family is a 3-zone three-node (element / soak load / TC tip)
// kiln, EXCHANGE-coupled, built from physical targets rather than fitted to
// any one machine (the 4 W bench fixture is retired; bench numbers are NOT
// acceptance targets). Targets and the sources of every number are in
// sim_kiln_presets.c. Zone index 0 = bottom, 1 = middle, 2 = top.
//
// dt note: preset sensor delays reach 360 s (unequal-dead-time preset); the
// host plant delay ring holds SIM_PLANT_DELAY_MAX_STEPS = 512 steps (128 in a
// target SIM_PLANT build), so 1 s steps are fine on the host; still check
// state.zone[i].delay_truncated.
#ifndef SIM_KILN_PRESETS_H
#define SIM_KILN_PRESETS_H

#include <stdbool.h>

#include "sim_plant.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SIM_KILN_BIG_MAX_TEMP_C 1300.0f
#define SIM_KILN_BIG_T_TEST_C 1105.0f /* 85% of max */
#define SIM_KILN_TAU_COLD_C 300.0f    /* reading temperature at which A0a-style early-step tau is defined */

typedef struct {
    float t_test_c;           /* temperature the plant is sized at (power, radiation share) */
    float rad_share;          /* radiative share of the zone's loss at t_test_c, [0,1) */
    float coupling_ratio;     /* adjacent-zone exchange conductance / zone incremental loss at t_test_c; 0 = none */
    float load_mass_mult;     /* multiplies the ware+furniture share (25%) of total capacity only; refractory is fixed: 1 = as designed, 1.5 = +12.5% mass, 3 = +50% mass (full) */
    float zone_power_frac[SIM_KILN_MAX_ZONES]; /* per-zone multiplier on installed power */
    float top_loss_mult;      /* extra lid loss on zone 2 so its total loss at t_test_c is x this (1 = none) */
    float dead_time_mult[SIM_KILN_MAX_ZONES];  /* multiplies each zone's sensor delay */
    bool  underpowered_top;   /* zone 2 power cut so full power cannot hold 150 C/h at 1000 C */
} sim_kiln_big_params_t;

/* Every big preset except "big_uncoupled" (the control) uses medium
 * coupling (ratio 0.5); every big preset sets compensated_accumulation. */
/* Defaults: rad_share 0.30, no coupling, load 1x, all multipliers 1. */
void sim_kiln_big_params_default(sim_kiln_big_params_t *p);

/* Builds the big-kiln plant (EXCHANGE mode) from params. */
bool sim_kiln_preset_big(const sim_kiln_big_params_t *p, sim_kiln_cfg_t *out);

/* ---- Size generator (S1b; plan sec 1.3 / 7.1) ----
 * Scaling laws relative to the reference big kiln (size 1 = 3 zones, tau_dom 3 h):
 * capacity ~ size^3, loss ~ size^2, sensor delay and TC tip fixed, so
 * tau_dom ~ size. Independent knobs below. tau is NOT fitted per point.
 * The size labels are tau at T_test (1105 C), where radiation makes the plant fastest: the local
 * tau at 300 C (what A0a's early cold-start step sees) is 1.7-2.3x larger at rad 30% (about 5x at 60%);
 * sim_kiln_size_tau_at_s() gives the local value, and the A0 presets small_tau* are labelled by it.
 * The internal conductance stays g_el = 20 x g_inc (area-proportional) at every size, so the element
 * pole C_e/g_el shrinks with size (54 s at size 1, about 2 s on the 15 min A0 kiln, 9 s on the 60 min one);
 * sim_kiln_step sub-steps when dt
 * exceeds half of it. sensor_bias is the ONLY fast-pole-share knob. coupling_ratio is relative to the zone's own incremental loss, and a zone's
 * share of walls and mass grows as 3/zones, so the exchange conductance grows with it too. */
typedef struct {
    float size;               /* linear size factor; 1 = reference (tau 3 h); tau_dom ~ size at load 1x */
    int   zones;              /* 1..3 (hardware max 3); each zone's wall/mass share is 3/zones, so tau is zone-count independent */
    float sensor_bias;        /* fast-pole share of the reading (tip weight on the element node): 0.2 / 0.5 / 0.83 */
    float power_to_mass_mult; /* 1: installed power = loss/0.55 (hold duty ~0.55); >1 more power, hold duty ~ 0.55/mult */
    float coupling_ratio;     /* adjacent-zone exchange / zone incremental loss; 0 = none */
    float load_mass_mult;     /* as sim_kiln_big_params_t */
    float rad_share;          /* radiative share of loss at T_test, [0,1) */
    float tau300_target_s;    /* informational, set by sim_kiln_size_point for the A0 presets: size was solved for this local tau at 300 C */
} sim_kiln_size_params_t;

void sim_kiln_size_params_default(sim_kiln_size_params_t *p); /* size 1, 3 zones, bias 5/6, power 1, r 0.5, load 1x, rad 30% */
bool sim_kiln_preset_sized(const sim_kiln_size_params_t *p, sim_kiln_cfg_t *out);
/* Local dominant tau of the whole coupled plant linearised at the (uniform) duty that holds the
 * reading at t_reading_c. False if unreachable. */
bool sim_kiln_size_tau_at_s(const sim_kiln_size_params_t *p, float t_reading_c, float *tau_s);
/* Design tau_dom (load 1x) at T_test for the point: 10800 s * size. */
float sim_kiln_size_tau_target_s(const sim_kiln_size_params_t *p);
/* Named generator points (also reachable through sim_kiln_preset_by_name): a size sweep
 * 20 min 1-zone ... 6 h 3-zone, one-knob variations (bias, power, coupling, load, radiation),
 * and the A0 presets small_tau15 / small_tau30 / small_tau60. */
int sim_kiln_size_point_count(void);
bool sim_kiln_size_point(int idx, const char **name, sim_kiln_size_params_t *p);

/* Named presets (zero-initialises *out first). Names: "big_uncoupled" (control, rad 30%), "big_rad30", "big_rad60",
 * "big_coupling_weak", "big_coupling_medium", "big_coupling_strong", "big_coupling_vstrong",
 * "big_underpowered_top", "big_uneven_power70", "big_top_loss_x1p5",
 * "big_slowL_x2" / "big_slowL_x3" (every zone delay x2 / x3: 240 / 360 s, slow loops for the AT-FIT relay-store sweep), "big_dead_time_x2" (zone delays 120/240/120 s; "big_dead_time_x3" kept as an alias), "big_load_1x", "big_load_1p5x", "big_load_3x",
 * "bench_source" (small-kiln sanity case only, logged data). Returns false for
 * an unknown name. */
bool sim_kiln_preset_by_name(const char *name, sim_kiln_cfg_t *out);

/* ---- Owner kiln (docs/sim/TUBE_LAG_STUDY.md) ----
 * The owner's real kiln as a three-node EXCHANGE-coupled plant: 23 in x 29 in inside (~7 cu ft), 3 zones, ~1300 C,
 * 240 V elements of about 15.5 / 15.2 / 13 A (bottom / middle / top: 3.72 / 3.65 / 3.12 kW cold). Loss and capacity are
 * engineering estimates (3 in IFB walls, ~5.3 kW total loss at 1105 C, ~41 kJ/C per zone), checked against the first
 * all-zones bring-up (about 1.3 C/min at duty 0.17-0.31 from 13 C). The thermocouple model is selectable:
 *   SIM_OWNER_TC_BARE   bare TC: transport_s + the S node's own tip_tau_s only;
 *   SIM_OWNER_TC_TUBE   the same plus the temperature-dependent two-stage tube (sim_plant_cfg_t tube_*, from `tube`);
 *   SIM_OWNER_TC_FIXED  the old big-preset sensor: delay 120 s + a fixed 60 s first-order tip (sim_kiln_presets.c:17).
 * Zone 0 = bottom, 1 = middle, 2 = top. TEST FIXTURE only. */
typedef enum { SIM_OWNER_TC_BARE = 0, SIM_OWNER_TC_TUBE = 1, SIM_OWNER_TC_FIXED = 2 } sim_owner_tc_t;
typedef struct {
    float ambient_c;                     /* room temperature (13 C at the first bring-up) */
    float q_w;                           /* per-zone loss at T_test 1105 C, W */
    float c_tot_j_per_c;                 /* per-zone total capacity at load 1x, J/C */
    float power_w[SIM_KILN_MAX_ZONES];   /* installed power per zone (cold), W */
    float rad_share, coupling_ratio, load_mass_mult;
    float bias[SIM_KILN_MAX_ZONES];      /* per-zone TC weight on the element node (sensor_bias_p) */
    float zone_c_mult[SIM_KILN_MAX_ZONES]; /* per-zone multiplier on c_tot (element, soak and fixed capacity); 0 = 1 (every pre-owner_real preset leaves it 0) */
    float transport_s;                   /* pure transport delay, s */
    float tip_tau_s;                     /* the S node's own time constant (local gas), s */
    sim_owner_tc_t tc;
    sim_plant_cfg_t tube;                /* only the tube_* fields are read (SIM_OWNER_TC_TUBE) */
    float tube_wire_d_mm_z[SIM_KILN_MAX_ZONES]; /* per-zone wire diameter override for the tube, mm (0 = use tube.tube_wire_d_mm): a slower or faster zone */
    float tube_od_mm_z[SIM_KILN_MAX_ZONES];     /* per-zone tube outer diameter override, mm (0 = use tube.tube_od_mm) */
    int zones;                           /* 0 or 3 = the three-zone kiln (every existing caller). 1 = the WHOLE kiln as ONE zone (onezone study): loss, capacity and installed power are the sums over the three zones, one tube thermocouple weighted like the middle zone's (mid height). */
    bool ownerkiln;                      /* false (every existing caller) = the generic owner builder above. true (sim_kiln_owner_params_real(SIM_OWNER_REAL_OWNERKILN)) = the plant fitted to the 2026-12-24 logged autotune run (docs/sim/OWNERKILN_MODEL.md): power_w[] (cold), ambient_c, zones, c_tot_j_per_c / 22000 (a capacity multiplier) are honoured, the rest comes from sim_ownerkiln_params_t */
    bool ownerkiln3;                     /* with ownerkiln: the THIRD generation, refitted with the whole cooldown (docs/sim/OWNERKILN3_MODEL.md); variant 5 (SIM_OWNER_REAL_OWNERKILN3). Takes precedence over ownerkiln2; false = the plants of the older generations, unchanged */
    bool ownerkiln2;                     /* with ownerkiln: the SECOND generation of the plant, refitted to the complete autotune log of 2026-12-25/26 (docs/sim/OWNERKILN2_MODEL.md); variant 4 (SIM_OWNER_REAL_OWNERKILN2). false = the plant of round 6a, unchanged */
} sim_kiln_owner_params_t;
void sim_kiln_owner_params_default(sim_kiln_owner_params_t *p);
bool sim_kiln_preset_owner(const sim_kiln_owner_params_t *p, sim_kiln_cfg_t *out);

/* owner_real (docs/sim/OWNER_REAL_PRESET.md): the owner kiln fitted to the 2026-12-19 cold trace (logs/kiln_autotune_abort_2026-12-19).
 * The cold trace fixes the low-temperature behaviour (capacity per zone, coupling, the tube lag); the high-temperature loss it cannot
 * identify, so three variants bracket it: NOMINAL (the stock owner loss), FAST (low loss: reaches the top temperature sooner),
 * SLOW (high loss). Default-off: nothing but sim_kiln_preset_by_name("owner_real", ...) / ("owner_real_fast") / ("owner_real_slow")
 * and the sim_tube_study KILN_TUBE_OWNER=real knob selects it. Zone 0 = bottom, 1 = middle, 2 = top. */
typedef enum { SIM_OWNER_REAL_NOMINAL = 0, SIM_OWNER_REAL_FAST = 1, SIM_OWNER_REAL_SLOW = 2, SIM_OWNER_REAL_OWNERKILN = 3, SIM_OWNER_REAL_OWNERKILN2 = 4, SIM_OWNER_REAL_OWNERKILN3 = 5 } sim_owner_real_t;

/* ownerkiln round 4 (docs/sim/OWNERKILN_MODEL.md): the owner's real kiln fitted to the 2026-12-24 logged autotune run by docs/sim/data/ownerkiln/fit/. The plant is sim_plant.h's ok4 model (hot-face,
 * internal-mass and wall nodes per zone). Sim zone order 0 = bottom, 1 = middle, 2 = top (the log's z2 / z1 / z0). The eight fitted values and every fixed prior are in sim_ownerkiln_values.inc
 * (generated from fit/final_params.json by fit/export_inc.py) with their units and sources. */
typedef struct {
    double ambient_c;                       /* room temperature of the run (every node starts here) */
    double volts;                           /* line voltage (nameplate prior 240 V, +-4 %) */
    double i0_a[3], i_slope_a_per_c[3];     /* on-current I(T) = i0 - slope x T, A, T = the zone's hot face (fit of the corrected CT channels); power = relay state x I(T) x volts */
    double mass_j_per_k, msb, hx_w_m2k, fx, beta0, g_inf_w_per_k, a_rad_m2, tube_rho; /* the 8 fitted values: internal mass at 600 C, bottom share, convective and radiative exchange, plume share, infiltration, top opening, tube capacity */
    double wall_m, floor_k, lid_k, c_face_j_per_k, am_m2_per_kjk, eps_skin, wire_d_mm;  /* fixed priors */
    double offset_c[3];                     /* thermocouple reading offset (reading = bead - offset): the top reads 2.45 C low */
    double xgrow, hiloss;                   /* the extrapolation bracket above 600 C (nominal here) */
    double wall_rho_mult;                   /* ownerkiln2 only: multiplier on the brick density of the wall slabs (0 = none: the first generation) */
    double slow_j_per_k, slow_tau_s;        /* ownerkiln3 only: slow heat store (J/K total, split by the zones' mass shares) and its time constant to the internal mass (0 = none: older generations) */
    double xg950;                           /* ownerkiln2 only: a further factor on the growth of the two extra losses above 950 C (0 = none: the first generation) */
} sim_ownerkiln_params_t;
#define SIM_OWNERKILN_CT_1105 1.04238f /* the harnesses divide heater power by 1 + 0.05 (1105 - 20) / 1280; the preset reports the power x this */
const sim_ownerkiln_params_t *sim_ownerkiln_params_default(void);
/* name = low | nom | nominal | high | asrun: sets *xgrow, *hiloss (DESIGN brackets 0.10 / 0.85, 0.18 / 1.0, 0.30 / 1.2, 1.0 / 1.0). */
bool sim_ownerkiln_bracket(const char *name, double *xgrow, double *hiloss);
/* ownerkiln2 (docs/sim/OWNERKILN2_MODEL.md): the plant refitted to the complete 2026-12-25/26 run (climb to 948 C, 6 h dwell). bracket = low | nom | nominal | high | asrun (NULL = nominal): every bracket is its own
 * fitted value set (sim_ownerkiln2_values.inc), not a loss multiplier on one set. Returns NULL for an unknown name. The sim_ownerkiln_params_t layout is the same as the first generation. */
const sim_ownerkiln_params_t *sim_ownerkiln2_params(const char *bracket);
/* ownerkiln3 (docs/sim/OWNERKILN3_MODEL.md): the plant refitted to the same run INCLUDING its whole cooldown to 290 C. bracket = low | nom | nominal | high (NULL = nominal), the same growth-above-950 C brackets as ownerkiln2
 * (xg950 x0.55 / x1 / x1.33); same sim_ownerkiln_params_t layout. Returns NULL for an unknown name. */
const sim_ownerkiln_params_t *sim_ownerkiln3_params(const char *bracket);
bool sim_kiln_preset_ownerkiln_from(const sim_ownerkiln_params_t *q, sim_kiln_cfg_t *out);
/* ONEZ-PLANT (docs/sim/OWNERKILN_MODEL.md "One-zone variant"): turn a three-zone ownerkiln cfg (sim_kiln_preset_ownerkiln_from, zone[].plant.heater_power_w set) into the TRUE one-zone plant: the same
 * coupled physics with all three element groups and the three sections, ONE engine zone (zone_count 1), ONE relay duty driving every group, ONE thermocouple at section tc_node (0 bottom, 1 mid, 2 top).
 * Refuses (false, cfg untouched) a cfg that is not a three-zone ok4 cfg, a tc_node outside 0..2 or a non-positive bottom power. */
bool sim_kiln_ownerkiln_make_one_zone(sim_kiln_cfg_t *cfg, int tc_node);
void sim_kiln_owner_params_real(sim_kiln_owner_params_t *p, sim_owner_real_t variant);

/* The bench's logged FOPDT + cross-gain matrix (sim_measured_zone_constants.h)
 * as a SOURCE-mode plant: the same G1 mapping sim_plant_from_zone_cfg() uses.
 * Not an acceptance target. */
bool sim_kiln_preset_bench_source(sim_kiln_cfg_t *out);

#ifdef __cplusplus
}
#endif

#endif // SIM_KILN_PRESETS_H
