// tc_noise_detect.h -- advice-only detector for a thermocouple reading that follows the zone's own relay (TCNOISE, docs/sim/TCNOISE_STUDY.md).
//
// PURE core: no executor types, no locks, no I/O. Called once per shared 10 s sample (the tcstep clock) with the zone's reading, whether its relay
// is commanded on at that sample, and the time in seconds. A QUALIFYING EVENT is a sample whose reading moved by TCN_D_MIN_C or more from the
// previous sample AND the zone's own relay changed state in this sample or the one before AND the sign fits the edge (opens: down, closes: up,
// the sample after an edge: up). TCN_N_EV events inside TCN_WIN_S latch the zone (advice only: never a fault, never a gate, never a change of any reading).
// A healthy zone cannot do this: a kiln moves at most about 1.2 C per 10 s (full power from cold, 6.5 C/min), and in 9.5 h of the owner's log the
// healthy zones' largest 10 s change was 1.43 C; the disturbed zone moved 8 to 28 C at every edge.
#ifndef TC_NOISE_DETECT_H
#define TC_NOISE_DETECT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TCN_D_MIN_C 5.0f     /* smallest move per 10 s sample that counts (>= 4 x the zone's fastest rate per sample, see tc_noise_dmin_c) */
#define TCN_N_EV 3u          /* events needed ... */
#define TCN_WIN_S 1800u      /* ... inside this many seconds */

typedef struct {
    float    prev_c;                 /* the previous sample (NaN: none) */
    bool     prev_on, prev2_on;      /* relay state at the previous and the one before sample */
    uint8_t  have;                   /* how many earlier samples are valid, saturating at 2 */
    uint32_t ev_s[TCN_N_EV];         /* times of the latest events, oldest first */
    uint8_t  n_ev;
    bool     latched;                /* sticky for the rest of the firing */
    float    last_step_c;            /* signed size of the latest qualifying move, for the notice */
} tc_noise_t;

void tc_noise_reset(tc_noise_t *s);
/* Smallest qualifying move for a zone whose fastest rise or fall is rate_c_per_s (use max(max_ramp_c_per_hr / 3600, 0.108), 0.108 = the 6.5 C/min full power cold rate). */
float tc_noise_dmin_c(float rate_c_per_s);
/* The latch lasts for the firing; the next start clears it. */
void tc_noise_clear_latch(tc_noise_t *s);
/* One shared sample. A reading that is not valid (ok false, NaN) resets the history (like tcstep). Returns s->latched. */
bool tc_noise_sample(tc_noise_t *s, float reading_c, bool ok, bool relay_on, uint32_t now_s, float d_min_c);

/* The control-side slew limiter (candidate b), used only on a zone whose detector has latched and only on the PID's reading (the guards keep the raw reading):
 * the output follows the input with at most slew_c_per_s * dt_s per step. `out` must be seeded with the first input (NaN: take the input). */
float tc_noise_slew(float out, float in, float slew_c_per_s, float dt_s);

#ifdef __cplusplus
}
#endif

#endif
