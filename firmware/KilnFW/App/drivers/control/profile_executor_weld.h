/* WELD-REPORT: the stuck-on heater relay check (docs/sim/WELD_REPORT_STUDY.md). Pure decision logic, header only (no executor, no I/O), so a host
 * test can drive it second by second.
 *
 * The idea. A zone relay that fails shorted ("welded") keeps current flowing in its element with every zone relay commanded off. Guard 3 finds that
 * only after 30 s of heat-off plus 60 s sustained (with a sensor) or minutes of rising temperature (without), and nothing finds it at all after a
 * firing, because the main relay K4 opens at the end. This module looks for the same evidence in the seconds where it is cheap to see:
 *   START: K4 has just closed, every zone relay is still held off: a zone whose OWN current sensor reads at or over the absolute floor for the whole
 *          window has a relay that is stuck on. The start is refused.
 *   END:   the firing is DONE, every zone relay is commanded off, K4 is still closed: the same test; K4 opens when the window ends.
 * Evidence is the absolute guard floor (WELD_FLOOR_A, the 1.5 A guard 3 and 4 use), never a stored normal current and never a ratio of one. A zone
 * without its own sensor (none fitted, shared, uncalibrated) takes no part. A stale or missing reading never counts as current: it restarts the
 * zone's window. A reading that is still FALLING (the sensor's own fall time after a switch-off, about 10 s) is not stuck: the window restarts
 * until it settles, so a start right after a stop is never refused for the tail of the last firing. Nothing here can refuse a start for noise: the
 * reading must stay at or over the floor, steady, for WELD_VERDICT_S seconds in a row. */
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define WELD_FLOOR_A 1.5f          /* the absolute floor of guards 3 and 4 (GUARD3_CT_MIN_ABS_A; profile_executor.c asserts they are equal) */
#define WELD_K4_SETTLE_S 2.0f      /* K4 known closed this long (the watchdog task's 2 s timer: one poll after the first sight) before the window starts */
#define WELD_TOTAL_MAX_S 20.0f     /* the whole check, from its arming: a start never waits longer than this for it (a K4 that closes late, a stale sensor); then it goes on unchecked, never refused */
#define WELD_VERDICT_S 10.0f       /* steady reading at or over the floor for this long = stuck on (about one fall time of the sensor) */
#define WELD_SAMPLES_MIN 8u        /* ... with at least this many usable one-second samples in it */
#define WELD_WINDOW_MAX_S 12.0f    /* the longest the window runs from K4 settled; then the check ends without a verdict */
#define WELD_FALL_FRAC 0.7f        /* a reading under this fraction of the window's peak (less the noise allowance) is falling, not stuck */
#define WELD_FALL_NOISE_A 0.5f
#define WELD_CLEAR_N_START 2u      /* usable samples under the floor that clear a zone at a start */
#define WELD_CLEAR_N_END 1u        /* ... at the end: nothing indicates current at the first look = no delay at all */
#define WELD_ZONES 3

enum { WELD_OFF = 0, WELD_START = 1, WELD_END = 2 };
enum { WELD_PENDING = 0, WELD_CLEAR = 1, WELD_STUCK = 2 };
enum { WELD_SENSOR_NONE = 0, WELD_SENSOR_STALE = 1, WELD_SENSOR_OK = 2 };

typedef struct {
    float steady_s[WELD_ZONES]; /* seconds of steady reading at or over the floor */
    float peak_a[WELD_ZONES];   /* highest reading of the current steady stretch */
    uint8_t n[WELD_ZONES];      /* usable samples in it */
    uint8_t below_n[WELD_ZONES];/* consecutive usable samples under the floor */
    float total_s;              /* time since the check was armed */
    float win_s;                /* time since K4 settled */
    uint8_t phase;              /* WELD_OFF / WELD_START / WELD_END */
    uint8_t clear_mask;         /* zones cleared (a usable sample under the floor, clear_n times in a row) */
    uint8_t stuck_mask;         /* zones with the verdict */
    uint8_t clear_n;
    bool verified;              /* the check ended because every zone that was looked at read under the floor (not a timeout) */
} weld_check_t;

static inline void weld_arm(weld_check_t *w, uint8_t phase)
{
    memset(w, 0, sizeof(*w));
    w->phase = phase;
    w->clear_n = (phase == WELD_END) ? (uint8_t)WELD_CLEAR_N_END : (uint8_t)WELD_CLEAR_N_START;
}

/* True while the zone relays must be held off for the start check. */
static inline bool weld_holding(const weld_check_t *w)
{
    return w->phase == WELD_START;
}

/* One second of the check. kind[zi] = WELD_SENSOR_*, cur_a[zi] = the zone's own current (only read when kind is OK), look_mask = the zones that
 * take part (the run's active zones), k4_closed_s = how long K4 has been known closed. Returns WELD_PENDING while it still waits; WELD_CLEAR when the
 * check is over without a verdict (everything cleared, nothing to look at, or the time ran out); WELD_STUCK with stuck_mask set. */
static inline int weld_step(weld_check_t *w, const uint8_t kind[WELD_ZONES], const float cur_a[WELD_ZONES], uint8_t look_mask, float k4_closed_s, float dt_s)
{
    if (w->phase == WELD_OFF) return WELD_CLEAR;
    uint8_t sensored = 0;
    for (uint8_t zi = 0; zi < WELD_ZONES; zi++) {
        if ((look_mask & (1u << zi)) && kind[zi] != WELD_SENSOR_NONE) sensored |= (uint8_t)(1u << zi);
    }
    if (sensored == 0) { /* a kiln without a usable current sensor waits not at all */
        w->phase = WELD_OFF;
        return WELD_CLEAR;
    }
    if (!(dt_s > 0.0f) || !isfinite(dt_s)) return WELD_PENDING;
    w->total_s += dt_s;
    if (!(k4_closed_s >= WELD_K4_SETTLE_S)) {
        if (w->total_s >= WELD_TOTAL_MAX_S) { w->phase = WELD_OFF; return WELD_CLEAR; }
        return WELD_PENDING;
    }
    w->win_s += dt_s;
    for (uint8_t zi = 0; zi < WELD_ZONES; zi++) {
        const uint8_t bit = (uint8_t)(1u << zi);
        if (!(sensored & bit) || (w->clear_mask & bit)) continue;
        if (kind[zi] != WELD_SENSOR_OK || !isfinite(cur_a[zi])) { /* missing or stale: no evidence either way, the stretch starts again */
            w->steady_s[zi] = 0.0f; w->peak_a[zi] = 0.0f; w->n[zi] = 0; w->below_n[zi] = 0;
            continue;
        }
        const float a = cur_a[zi];
        if (a < WELD_FLOOR_A) {
            w->steady_s[zi] = 0.0f; w->peak_a[zi] = 0.0f; w->n[zi] = 0;
            if (++w->below_n[zi] >= w->clear_n) w->clear_mask |= bit;
            continue;
        }
        w->below_n[zi] = 0;
        if (w->n[zi] > 0 && a < WELD_FALL_FRAC * w->peak_a[zi] - WELD_FALL_NOISE_A) { /* still falling from an earlier current: start the stretch again from here */
            w->steady_s[zi] = 0.0f; w->n[zi] = 0; w->peak_a[zi] = 0.0f;
        }
        if (a > w->peak_a[zi]) w->peak_a[zi] = a;
        w->steady_s[zi] += dt_s;
        if (w->n[zi] < 255u) w->n[zi]++;
        if (w->steady_s[zi] >= WELD_VERDICT_S && w->n[zi] >= WELD_SAMPLES_MIN) w->stuck_mask |= bit;
    }
    if (w->stuck_mask != 0) { w->phase = WELD_OFF; return WELD_STUCK; }
    if ((w->clear_mask & sensored) == sensored) { w->phase = WELD_OFF; w->verified = true; return WELD_CLEAR; }
    if (w->win_s >= WELD_WINDOW_MAX_S || w->total_s >= WELD_TOTAL_MAX_S) { w->phase = WELD_OFF; return WELD_CLEAR; }
    return WELD_PENDING;
}
