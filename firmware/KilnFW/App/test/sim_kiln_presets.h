// sim_kiln_presets -- S1 (docs/AUTOTUNE_ALL_ZONES_PLAN.md sec 7.1) plant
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

/* Named presets (zero-initialises *out first). Names: "big_uncoupled" (control, rad 30%), "big_rad30", "big_rad60",
 * "big_coupling_weak", "big_coupling_medium", "big_coupling_strong", "big_coupling_vstrong",
 * "big_underpowered_top", "big_uneven_power70", "big_top_loss_x1p5",
 * "big_dead_time_x3", "big_load_1x", "big_load_1p5x", "big_load_3x",
 * "bench_source" (small-kiln sanity case only, logged data). Returns false for
 * an unknown name. */
bool sim_kiln_preset_by_name(const char *name, sim_kiln_cfg_t *out);

/* The bench's logged FOPDT + cross-gain matrix (sim_measured_zone_constants.h)
 * as a SOURCE-mode plant: the same G1 mapping sim_plant_from_zone_cfg() uses.
 * Not an acceptance target. */
bool sim_kiln_preset_bench_source(sim_kiln_cfg_t *out);

#ifdef __cplusplus
}
#endif

#endif // SIM_KILN_PRESETS_H
