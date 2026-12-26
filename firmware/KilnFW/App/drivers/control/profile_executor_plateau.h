// profile_executor_plateau -- the "plateau shape" test behind G4CLIMB (docs/sim/G4FOLLOW_STUDY.md section 12).
// Pure and header-only: no FreeRTOS, no I/O, no globals. The executor keeps one plateau_hist_t per zone in s_exec (PSRAM) and calls plateau_hist_tick() once per tick.
//
// What it answers: "did this zone heat normally, and is it now sitting on a plateau it cannot climb off at full power?" It is the one place that decides it. It is asked only after
// guard 4 (drift below the band, at the rail the whole period) or guard 1 (heating failed) has already tripped; the answer only relabels the end (finished short with a warning instead
// of a fault), the heat is off at the same second as without it. No stored normal current is read and no ratio to one is formed.
//
// The history is nine 5 minute means of the guard-scale reading (45 min). A mean smooths a spike of seconds or a noisy sample, NOT a level step: one reading jump of 10 to 20 C that stays (a
// thermocouple stepping to a new level) shifts every later mean, so it can pass for a 10 minute climb (false 'heating proven') or restart a decay, and often brings the old fault back
// (G4FOLLOW_STUDY 12.5: 25 of 36 jump rows). A median of the buckets cannot tell a step from a climb either, so none is used. A "10 minute climb" is the mean two buckets after minus the mean now (one 5 minute bucket apart in each end).
// The shape is a plateau when ALL of these hold:
//   - the reading is at least PLATEAU_MIN_C (below it a kiln is not at a plateau, it is still on the ramp or the element is simply dead);
//   - the history is full (45 min) and a 10 minute climb of at least PLATEAU_PROVEN_CLIMB_C was seen earlier in this run (the zone heated: a reading that never climbed is a dead or unconnected zone);
//   - the last two 10 minute climbs are not below PLATEAU_FALL_LIMIT_C (a falling reading is not a plateau, it is a failing kiln or a thermocouple);
//   - the last 10 minute climb is below PLATEAU_MAX_CLIMB_C (a zone still climbing fast is on a ramp, not on a plateau: it has not shown that it cannot climb further);
//   - no 10 minute climb collapses to under PLATEAU_DECAY_MIN_RATIO of the one before it while that one was above PLATEAU_DECAY_FLOOR_C (a plateau fades smoothly,
//     a frozen or detached thermocouple stops abruptly).
// A pulled thermocouple (a peer 150 C above the zone) and the current evidence are the executor's to check, not this header's.
#ifndef PROFILE_EXECUTOR_PLATEAU_H
#define PROFILE_EXECUTOR_PLATEAU_H

#include <math.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PLATEAU_BUCKET_S 300.0f           /* one history bucket: the mean of the reading over 5 minutes (a mean, so one noisy sample cannot move the shape) */
#define PLATEAU_BUCKETS 9                 /* 9 buckets = 45 min: four non-overlapping 10 minute climbs plus the bucket they start from */
#define PLATEAU_MIN_C 600.0f              /* the reading must be at least this: guard 1's own g1ct floor, EXEC_J7W_MIN_ZONE_C */
#define PLATEAU_PROVEN_CLIMB_C 10.0f      /* heating is proven by one 10 minute climb of this size (1 C/min): a ramp does it, noise does not; a lasting reading step of 10 C or more (a thermocouple jumping to a new level) CAN pass for it, see the history comment above */
#define PLATEAU_MAX_CLIMB_C 10.0f         /* the last 10 minute climb must stay under this (1 C/min, the same bar as proven heating: guard 1's relief rate is 0.2 C/min, the study's weakest plateaus climbed 0.0 to 0.7) */
#define PLATEAU_FALL_LIMIT_C (-1.0f)      /* the last two 10 minute climbs must be at least this: a falling reading is refused, sensor noise and a lid effect stay inside it */
#define PLATEAU_DECAY_FLOOR_C 1.0f        /* a climb only counts as "before the collapse" when above this ... */
#define PLATEAU_DECAY_MIN_RATIO 0.25f     /* ... and the next one must keep at least this share of it: a smooth decay loses a fraction per 10 min, an abrupt stop loses all of it */
#define PLATEAU_ONCUR_MAX_AGE_S 3.0f      /* the current rule, see plateau_current_ok */

typedef struct {
    float acc_c_s;                        /* integral of the reading over the open bucket (C s) */
    float acc_s;                          /* seconds in the open bucket */
    float mean_c[PLATEAU_BUCKETS];        /* closed buckets, oldest first */
    float best_climb_c;                   /* the largest 10 minute climb seen this run (never forgotten when the ring shifts) */
    uint8_t n;                            /* closed buckets in mean_c */
} plateau_hist_t;

static inline void plateau_hist_reset(plateau_hist_t *h)
{
    for (unsigned i = 0; i < (unsigned)sizeof(*h); i++) ((unsigned char *)h)[i] = 0u;
}

/* One tick: `meas_c` is the guard-scale reading (what thermal_guard sees), `dt_s` the tick. A non-finite reading or step adds nothing. */
static inline void plateau_hist_tick(plateau_hist_t *h, float meas_c, float dt_s)
{
    if (!isfinite(meas_c) || !(dt_s > 0.0f)) return;
    h->acc_c_s += meas_c * dt_s;
    h->acc_s += dt_s;
    if (h->acc_s < PLATEAU_BUCKET_S) return;
    const float mean = h->acc_c_s / h->acc_s;
    h->acc_c_s = h->acc_s = 0.0f;
    if (h->n >= PLATEAU_BUCKETS) {
        for (unsigned i = 1; i < PLATEAU_BUCKETS; i++) h->mean_c[i - 1u] = h->mean_c[i];
        h->n = PLATEAU_BUCKETS - 1u;
    }
    h->mean_c[h->n++] = mean;
    if (h->n >= 3u) {
        const float climb = h->mean_c[h->n - 1u] - h->mean_c[h->n - 3u];
        if (climb > h->best_climb_c) h->best_climb_c = climb;
    }
}

/* The shape test (all clauses in the header comment). `meas_c` is this tick's guard-scale reading. */
static inline bool plateau_shape_ok(const plateau_hist_t *h, float meas_c)
{
    if (h == NULL || !isfinite(meas_c) || meas_c < PLATEAU_MIN_C) return false;
    if (h->n < PLATEAU_BUCKETS || h->best_climb_c < PLATEAU_PROVEN_CLIMB_C) return false;
    float climb[4]; /* climb[3] = the last 10 minutes, climb[0] = 30 to 40 minutes ago */
    for (unsigned k = 0; k < 4u; k++) climb[k] = h->mean_c[PLATEAU_BUCKETS - 1u - 2u * (3u - k)] - h->mean_c[PLATEAU_BUCKETS - 3u - 2u * (3u - k)];
    if (climb[3] < PLATEAU_FALL_LIMIT_C || climb[2] < PLATEAU_FALL_LIMIT_C) return false;
    if (climb[3] >= PLATEAU_MAX_CLIMB_C) return false;
    for (unsigned k = 0; k < 3u; k++) {
        if (climb[k] > PLATEAU_DECAY_FLOOR_C && climb[k + 1u] < PLATEAU_DECAY_MIN_RATIO * climb[k]) return false;
    }
    return true;
}

/* The current rule for a zone with a current sensor, one place for guard 4 and guard 1. `sensor_seen` = this sensor read on-current with the relay on at some time this run;
 * `ct_now` = the sensor is fresh and usable this tick; `age_s` = relay-ON seconds since it last read on-current (the executor's g4_oncur_age_s: relay-off seconds do not age it).
 * Why PLATEAU_ONCUR_MAX_AGE_S is 3 s: the age is reset by every on-current sample and only counts relay-on ticks with a usable sample, so a normal duty cycle (60 s window, 10 s
 * minimum on-time, the sampled current reading 0 in the off part) never ages it: the off part is not counted. What it can reach in healthy duty cycling is the lag between the relay command
 * and the first sample that shows current, one to two ticks, so 3 s is that plus one tick. Real ticks are slightly longer than 1 s (the Pico samples every 50 ms and sends status every 500 ms), so the real margin is two empty ticks, not three. A dead element or an open relay shows as a fall 2 to 4 s after the death (1 s peak
 * envelope) and ages one second per tick after that, so a death more than about 5 to 7 s before the trip is seen; the previous 6 s let a death 8 s before the trip pass. */
static inline bool plateau_current_ok(bool sensor_seen, bool ct_now, float age_s)
{
    return sensor_seen && ct_now && age_s <= PLATEAU_ONCUR_MAX_AGE_S;
}

#ifdef __cplusplus
}
#endif

#endif /* PROFILE_EXECUTOR_PLATEAU_H */
