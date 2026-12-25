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
    bool ownerkiln_3p_one;               /* ownerkiln with zones == 1: keep the three-zone plant, one duty drives all three elements, the control zone reads the middle thermocouple (cfg.duty_follow_zone0); false = the lumped one-zone copy */
    bool ownerkiln;                      /* false (every existing caller) = the generic owner builder above. true (sim_kiln_owner_params_real(SIM_OWNER_REAL_OWNERKILN)) = the plant fitted to the 2026-12-24 logged autotune run (docs/sim/OWNERKILN_MODEL.md): power_w[] (cold), ambient_c, zones, c_tot_j_per_c / 22000 (a capacity multiplier) are honoured, the rest comes from sim_ownerkiln_params_t */
} sim_kiln_owner_params_t;
void sim_kiln_owner_params_default(sim_kiln_owner_params_t *p);
bool sim_kiln_preset_owner(const sim_kiln_owner_params_t *p, sim_kiln_cfg_t *out);

/* owner_real (docs/sim/OWNER_REAL_PRESET.md): the owner kiln fitted to the 2026-12-19 cold trace (logs/kiln_autotune_abort_2026-12-19).
 * The cold trace fixes the low-temperature behaviour (capacity per zone, coupling, the tube lag); the high-temperature loss it cannot
 * identify, so three variants bracket it: NOMINAL (the stock owner loss), FAST (low loss: reaches the top temperature sooner),
 * SLOW (high loss). Default-off: nothing but sim_kiln_preset_by_name("owner_real", ...) / ("owner_real_fast") / ("owner_real_slow")
 * and the sim_tube_study KILN_TUBE_OWNER=real knob selects it. Zone 0 = bottom, 1 = middle, 2 = top. */
typedef enum { SIM_OWNER_REAL_NOMINAL = 0, SIM_OWNER_REAL_FAST = 1, SIM_OWNER_REAL_SLOW = 2, SIM_OWNER_REAL_OWNERKILN = 3 } sim_owner_real_t;

/* ownerkiln (docs/sim/OWNERKILN_MODEL.md): the owner's real kiln fitted to the 2026-12-24 logged autotune run (sim_ownerkiln.c, docs/sim/data/ownerkiln/fit_ownerkiln.py).
 * Sim zone order 0 = bottom, 1 = middle, 2 = top (the log's z2 / z1 / z0). The same three-node, exchange-coupled, tube-thermocouple plant structure as
 * the owner presets, with every conductance and capacity given explicitly instead of derived from one loss number. */
typedef struct {
    float ambient_c;                        /* room temperature of the run (every node starts here) */
    float p_hot_w[SIM_KILN_MAX_ZONES];      /* element power at its hot (>= 250 C) on-current x 240 V, W */
    float c_tot_j_per_c[SIM_KILN_MAX_ZONES];/* per-zone element + hot-face (load) capacity; the brick behind the hot face is the wall slab */
    float elem_share;                       /* element node's share of c_tot */
    float g_el_w_per_c[SIM_KILN_MAX_ZONES]; /* element <-> hot face */
    float exch_w_per_c[2];                  /* bottom-mid, mid-top conductance between the element nodes */
    float bias[SIM_KILN_MAX_ZONES];         /* TC weight on the element node */
    float wire_d_mm[SIM_KILN_MAX_ZONES];    /* tube thermocouple junction diameter (sets the tube lag) */
    float transport_s;                      /* pure sensor transport delay */
    float heater_delay_s;                   /* REPLAY ONLY: delay of the logged duty before it heats (relay window phase); the real executor models its own window */
    /* wall slab (all zones share the brick; geometry is a prior from the chamber, see sim_kiln_presets.c) */
    float thick_m;                          /* brick thickness, m (fitted, 0.0635 to 0.0762) */
    float rho_kg_m3, cp_j_per_kgk;          /* brick density and specific heat (fitted, bounded) */
    float skin_h_w_m2k;                     /* outer skin to ambient, convection + radiation as one coefficient (fitted, 8 to 20) */
    float floor_mult, lid_mult;             /* loss multipliers of the floor (bottom zone) and the lid (top zone), 0.5 to 2 */
    float water_frac;                       /* water mass fraction of the brick (0 to 0.025) */
    float area_mult;                        /* side wall area multiplier: the slab is a cylinder shell, its mean and outer areas exceed the chamber wall area (1 + t/R to 1 + 2t/R, up to 1.25) */
} sim_ownerkiln_params_t;
#define SIM_OWNERKILN_CT_1105 1.04238f /* the harnesses divide heater power by 1 + 0.05 (1105 - 20) / 1280; p_hot_w x this is the cold power the preset reports */
const sim_ownerkiln_params_t *sim_ownerkiln_params_default(void);
bool sim_kiln_preset_ownerkiln_from(const sim_ownerkiln_params_t *q, sim_kiln_cfg_t *out);
void sim_kiln_owner_params_real(sim_kiln_owner_params_t *p, sim_owner_real_t variant);

/* The bench's logged FOPDT + cross-gain matrix (sim_measured_zone_constants.h)
 * as a SOURCE-mode plant: the same G1 mapping sim_plant_from_zone_cfg() uses.
 * Not an acceptance target. */
bool sim_kiln_preset_bench_source(sim_kiln_cfg_t *out);

#ifdef __cplusplus
}
#endif

#endif // SIM_KILN_PRESETS_H
