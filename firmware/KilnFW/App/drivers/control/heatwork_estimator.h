// heatwork_estimator -- per-zone ceramic heat-work estimate (equivalent cone).
//
// Pure C, no FreeRTOS/ESP-IDF/logging/locks/allocation (same discipline as
// cone_table.h). The caller owns one heatwork_state_t per zone and feeds it
// (temperature, dt) samples.
//
// Model: one Arrhenius integral per Orton cone. Each cone c has its own
// (E_c, ln A_c) from a Kissinger fit of Orton's self-supporting 27/108/270
// F/hr chart columns (heatwork_kinetics_table.h, GENERATED from
// tools/PcTools/src/kilnctrl/data/orton_ss_rates.csv). Per sample
//     F_c += exp(ln A_c - E_c / (R*T)) * dt_hours        (T in KELVIN)
// and cone c is "down" when F_c >= 1. For a constant-rate firing this
// reproduces the chart within its rounding (a few C). It is an estimate, not
// a pyrometric cone reading.
//
// Lifetime: heatwork_reset at firing start; accumulate during the firing
// (run_active = true) and during the natural cool after it (run_active =
// false) until the zone is 150 C below that zone's peak (then frozen); the
// frozen value stays readable until the next reset. RAM only: an ESP reboot
// mid-firing restarts the estimate (the kiln is then hot, so it reads low).
#ifndef HEATWORK_ESTIMATOR_H
#define HEATWORK_ESTIMATOR_H

#include <stdbool.h>

#include "heatwork_kinetics_table.h"

#ifdef __cplusplus
extern "C" {
#endif

// Shared physical constants (also used by witness_cone.c).
#define HEATWORK_R_J_MOL_K 8.314
#define HEATWORK_C_TO_K 273.15

// Samples colder than this contribute nothing measurable and are skipped.
#define HEATWORK_MIN_TEMP_C 400.0f
// Integration stops once the zone has fallen this far below its peak.
#define HEATWORK_COOL_STOP_BELOW_PEAK_C 150.0f
// Safety bound on the cooling tail (seconds), in case the zone never cools.
#define HEATWORK_COOL_MAX_S (24.0 * 3600.0)

typedef struct {
    double f[HEATWORK_KINETICS_COUNT]; // per-cone heat-work integral, >= 1 means down
    // Per-cone offset sensitivity S_c = integral of k_c(T)*E_c/(R*T^2) dt_h = -dF_c/d(dT) at dT = 0
    // (docs/WITNESS_CONE.md sec 3.1). Offset mapping: witness_f_at_offset() (effective isothermal
    // T_e = sqrt(E*F/(R*S)), then F*exp(-(E/R)*(1/(T_e-dT) - 1/T_e)); dT > 0 = cones colder than the TC).
    double s[HEATWORK_KINETICS_COUNT];
    float  peak_c;                     // hottest valid sample this firing
    double cool_s;                     // seconds integrated after the run ended
    bool   seen;                       // true once any sample reached this state
    bool   accum;                      // true once a sample >= HEATWORK_MIN_TEMP_C accumulated
    bool   frozen;                     // integration finished (cooled 150 C below peak)
} heatwork_state_t;

// The four flags are grouped (and the pointers and floats after them) so the two next-cone fields below add no bytes to the struct
// (28 B on the 32-bit target, 48 B on a 64-bit host): profile_exec_status_t embeds one per zone and its size is pinned.
typedef struct {
    bool        valid;        // false: no sample seen since reset (JSON omits the object)
    bool        active;       // firing still running (filled by the caller; false here)
    bool        has_target;
    bool        eq_valid;
    const char *cone;         // hottest cone with F >= 1, NULL if none yet
    const char *target_cone;  // label, NULL when !has_target
    const char *next_cone;    // the cone after `cone` (or the first cone when none reached yet); NULL when `cone` is the last in the table
    float       pct;          // 100*F_target clamped 0..100, 1 decimal (only if has_target)
    float       eq_c;         // peak temp of a 60 C/hr ramp giving the same heat work for the next cone
    float       next_pct;     // 100*F_next clamped 0..100, 1 decimal (only if next_cone != NULL): progress from `cone` towards `next_cone`
} heatwork_report_t;

void heatwork_reset(heatwork_state_t *s);

// Adds dt_s seconds at temp_c. run_active=false is the cooling tail. Ignored
// (state unchanged except `seen`) for !valid / NaN / Inf temperature, dt_s <= 0
// or NaN, temperature below HEATWORK_MIN_TEMP_C, or once frozen.
void heatwork_accumulate(heatwork_state_t *s, float temp_c, bool valid, float dt_s, bool run_active);

// Fills `out` (always) from `s`. max_target_c = the running profile's highest
// segment target in deg C (NaN/<=0 for none). The target cone is the hottest
// cone at or below it; if that is below cone 022 there is no target.
void heatwork_report(const heatwork_state_t *s, float max_target_c, heatwork_report_t *out);

#ifdef __cplusplus
}
#endif

#endif // HEATWORK_ESTIMATOR_H
