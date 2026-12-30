/* rtct (owner 2026-12-20): forced CT sampling window for a ride-through zone.
 *
 * Guard 3's CT path (thermal_guard_ct_tick / guard3_ct_step) only gathers evidence while the zone is held off (commanded duty 0 or
 * relay_held_off). A ride-through zone copies a neighbour's duty, so at duty >= 1/6 it is never "held off" and a welded relay on a zone with no
 * working thermocouple goes unjudged by the ESP. This module decides when to hold such a zone's relay off for one full evidence stretch
 * (WAIT + SUSTAIN + margin) so the UNCHANGED CT rule can run, and repays the removed on-seconds by raising the rendered duty afterwards.
 * Pure state machine: no executor dependency (host-testable, also used by test/sim_rtct_study.c). Applies to every way a zone enters ride-through
 * (hard fault today; the tcdrop fast-fall entry too), because it keys on rt_active only. */
#pragma once
#include <stdbool.h>
#include "heater_output.h"

#define RIDETHRU_WIN_MARGIN_S 5.0f
#define RIDETHRU_WIN_D_MIN (1.0f / 6.0f) /* below this the existing path already arms (duty*60 s < the 10 s min-on floor) */
#define RIDETHRU_WIN_D_MAX 0.95f         /* at or above: no window (a weld adds under 5 % power, no headroom to repay) */
#define RIDETHRU_WIN_N_MIN_S 300.0f
#define RIDETHRU_WIN_N_MAX_S 1800.0f
#define RIDETHRU_WIN_END_SAMPLES 2          /* consecutive fresh below-threshold samples that end a healthy window */

typedef struct {
    float left_s;     /* > 0: a window is open (runs to its verdict whatever the duty does) */
    float open_s;     /* time since this window opened */
    float due_s;      /* time to the next window; <= 0 = due. Counts whatever the duty does */
    float removed_s;  /* on-seconds removed by the current window */
    float removed_total_s; /* on-seconds removed over the run (ceiling for the debt) */
    float owed_s;     /* on-seconds removed by closed windows and not yet repaid: carried across windows and the band, zeroed on a trip, on leaving ride-through and at run end, kept over a pause */
    float pay_duty;   /* extra rendered duty while repaying: as much as the headroom (render <= 1.0) allows, never more than the debt needs in one PWM window */
    int below_n;      /* consecutive fresh CT samples below the weld threshold inside the open window */
    heater_output_state_t shadow; /* the relay as PLAIN rendering of the copied duty would have it (no hold, no payback): the reference for what the debt accounting counts */
    bool shadow_init;
    float interval_s; /* N of the last window start */
    float stale_s;    /* stale CT time inside the open window (guard3_ct_step's tolerance) */
} ridethru_win_t;

typedef struct {
    bool running;   /* executor RUNNING */
    bool paused;    /* executor PAUSED: no window, the debt is kept */
    bool tripped;   /* this zone's guard state holds a trip other than the ride-through SENSOR_INVALID latch */
    bool ct_ok;     /* valid per-zone current evidence this tick (gin.ct_evidence) */
    bool ct_stale;  /* evidence exists but this tick's link data is stale (neither counts nor ends the window, up to GUARD3_CT_STALE_RESET_S) */
    bool ct_below;  /* ct_current_a below the weld threshold */
    bool nat_on;    /* the heater decision wants the relay on this tick (before the window overrides it) */
    float d;        /* the copied duty */
    float dt_s;
    bool skip_account; /* the heater decision does not reach the relay this tick (load cap denied it, or heat is blocked): no on-time is removed or repaid on it */
    const heater_output_state_t *heater; /* the zone's real heater state (after this tick's render): seeds the shadow's PWM phase once; NULL = a fresh shadow */
    float d_min, d_max;  /* the band in which a NEW window may open, from ridethru_win_band() */
    unsigned window_ms, min_on_ms, min_off_ms; /* the zone's heater timing (0 = the default timing): quantizes the copied duty exactly as the heater does */
} ridethru_win_in_t;

float ridethru_win_length_s(void);
/* The duty band in which a window may open, from the zone's heater timing: d_min = effective min-on / window (below it the relay is held off for the whole
 * window and guard 3 arms by itself), d_max = min(0.95, 1 - min_off / window - 0.01) (above it a natural off never comes, or a weld adds under 5 % power).
 * d_max <= d_min means this timing gets no window. */
void ridethru_win_band(unsigned window_ms, unsigned min_on_ms, unsigned min_off_ms, float *d_min, float *d_max);
/* N = clamp(4 d W / (1 - d), 5 min, 30 min) for d inside [d_min, d_max); 0 = no window at this duty. The one-argument form uses the default timing (60 s / 10 s / 2 s). */
float ridethru_win_interval_band_s(float d, float d_min, float d_max);
float ridethru_win_interval_s(float d);
void ridethru_win_reset(ridethru_win_t *w);
/* One tick. Returns true = hold the relay off and present relay_held_off to guard 3. */
bool ridethru_win_step(ridethru_win_t *w, const ridethru_win_in_t *in);
/* The duty to render: d plus the payback, capped at 1. */
float ridethru_win_render_duty(const ridethru_win_t *w, float d);
