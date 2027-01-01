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
// C10G4: the last two clauses are judged against the peers when this test refuses (plateau_shape_ok_peers): a sag or a stop the other zones share is the kiln, not a thermocouple.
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
#define PLATEAU_PEER_WORSE_C 0.25f        /* C10G4: a sag the peers share is the kiln, not a thermocouple: each of the zone's last two climbs may be at most this much below the peers' mean climb (C10G4_STUDY: the kiln's own sag is within +0.35, a sliding thermocouple is 0.30 to 0.49 worse) */
#define PLATEAU_PEER_FLOOR_C (-3.0f)      /* C10G4: even a shared fall may not be steeper than this per 10 minutes (a thermocouple pulled or detached falls faster; a common cause that big is not a plateau) */
#define PLATEAU_PEER_STOP_SHARE 0.5f      /* C10G4: an abrupt stop is shared when the peers' climb fell by at least this share of the zone's own fall */
#define PLATEAU_GOON_NEED_MAX_S (12.0f * 3600.0f) /* PLATEAU-KNIFE: a zone that still climbs goes on while it needs at most this long to reach the program's peak at its measured rate. Justified (docs/sim/G4SEED_STUDY.md section 8.5, review table of 71 healthy one-zone rows) TOGETHER with the heat-work stop of plateau_goes_on_now: with the stop, 12 h rescues 16 of 33 deferral rows and over-fires none, 8 h loses the knife kiln (it needs 8.7 h), 48 h rescues 5 more rows for up to 9.7 h of extra firing; without the stop the same 12 h over-fires 9 rows (to +1.35 cone). The canonical creeping plateau of the unit fixtures (1 to 2 C per 10 min, 180 C to go) needs 15 to 28 h and still ends */
#define PLATEAU_STALL_OWN_MAX_C 1.25f     /* G4SAG: the zone's own climbs in the three newest windows are at most this (it stopped climbing at least 20 minutes ago); 1.0 was 0.01 short of ok3_3z stored gains cone 6 seed 3 after INTBAND (1.01, -0.94, -1.27) */
#define PLATEAU_STALL_BETTER_C 1.0f       /* G4SAG: and this zone may not be better than the peers by more than this per 10 minutes (a frozen reading beside sagging peers is not the kiln) */
#define PLATEAU_STALL_SAG_MIN_C 0.2f      /* G4SAG-R1 L3: each of the zone's last two climbs of the stalled clause must be this far below zero: a flat noisy reading has climbs of 0 +- noise, both negative by chance (the study's sags were -0.9 and more; noise of 0.3 C moves a 10 minute climb by 0.03 C, 3 C by 0.3) */
#define PLATEAU_WORN_FLOOR_C (-5.0f)      /* G4WORN: the kiln-wide turn-over clause accepts a fall down to this per 10 minutes (the same -5 C floor as the LEADBACK memory: a fall of 6 shared by all zones stays a fault, next to a dead element). Natural cooling at 1100 C is several C per MINUTE, so 0.5 C/min is a kiln at its power limit, not an element that died; a thermocouple sliding at 0.3 C/min falls 3 C more than its peers and is refused by the peer bound */
#define PLATEAU_STEEP_OWN_PREV_MAX_C 3.0f /* G4WORN-STEEP: the zone's window before the last climbed at most this (it turned over recently; a climb above is a kiln that still heated hard) */
#define PLATEAU_STEEP_NAT_FRAC 0.42f      /* G4WORN-STEEP: the zone's fall per minute is at most this share of its natural cooling rate (the same fraction SAG_HEALTHY_FRAC calls a healthy sag: what lost power explains) */
#define PLATEAU_STUCK_FLAT_C 0.3f         /* G4SAG-R1 M3: a zone whose four 10 minute climbs are all within this (flat within its own noise over the history) ... */
#define PLATEAU_STUCK_PEER_MOVE_C 1.0f    /* ... while some peer's climb in one of those windows is at least this (the others move) is a stuck reading: never deferred */
#define PLATEAU_PEER_OWN_MAX_CLIMB_C 2.5f /* C10G4 M1: the peer rule is offered only when none of the zone's own four 10 minute climbs exceeds this (the kiln was already near its ceiling); a weakened element that still showed a climb above this is a fault, not a shared sag */
#define PLATEAU_ONEZONE_DECAY_FLOOR_C 8.0f   /* ONEZONE-G1: on a kiln with no other driving zone the abrupt-stop clause judges only climbs above this (C per 10 min; 1.0 elsewhere). A kiln at its power limit climbs 2 to 7 C per 10 min and then stops;
                                               a thermocouple that sticks, a sliding one (3 C/min) or a quarter-power element stops from a climb of 8 C and more, or falls, and keeps the fault (ONEZONE_G1_STUDY section 3) */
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

/* The shape test (all clauses in the header comment). `meas_c` is this tick's guard-scale reading. `peer_climb_c` (C10G4, docs/sim/C10G4_STUDY.md) is NULL or the peers' mean climbs in the same four
 * 10 minute windows (index 3 = the last). Today's test is tried first; with peers it ALSO accepts a zone that only the fall clause or the abrupt-stop clause refuses when the kiln shares the fall:
 *   (a) each of the zone's last two climbs is at most PLATEAU_PEER_WORSE_C below the peers' and at least PLATEAU_PEER_FLOOR_C, and
 *   (b) every abrupt stop it shows is shared: the peers' climb fell by at least PLATEAU_PEER_STOP_SHARE of what the zone's fell.
 * The heat-proven, 600 C, still-climbing and history clauses are never relaxed. No peers: exactly the old test. */
static inline bool plateau_stalled_kiln(const float *climb, const float *peer_climb_c)
{
    if (!isfinite(peer_climb_c[2]) || !isfinite(peer_climb_c[3])) return false;
    bool stalled = climb[2] < -PLATEAU_STALL_SAG_MIN_C && climb[3] < -PLATEAU_STALL_SAG_MIN_C; /* a sag that exceeds the noise, not a flat line or a climb */
    for (unsigned k = 1u; k < 4u; k++) if (climb[k] > PLATEAU_STALL_OWN_MAX_C) stalled = false; /* the zone itself has not climbed for 30 minutes: only the oldest window may (a sudden loss on a climbing kiln stays refused) */
    for (unsigned k = 2u; k < 4u; k++) {
        if (climb[k] - peer_climb_c[k] < -PLATEAU_PEER_WORSE_C || climb[k] - peer_climb_c[k] > PLATEAU_STALL_BETTER_C || climb[k] < PLATEAU_PEER_FLOOR_C) stalled = false;
    }
    return stalled;
}

/* G4WORN (docs/sim/G4FOLLOW_STUDY.md, G4WORN section): the whole kiln turns over at its power limit. `peer_best_c` = the best (largest) last 10 minute climb among the peers (NAN = not offered). Accepted when
 *   - every zone sags in the last window: the zone's own climb and the best peer's are both under -PLATEAU_STALL_SAG_MIN_C (a single zone's fault never looks like this: its peers keep heating);
 *   - the zone is not worse than the peers' mean by PLATEAU_PEER_WORSE_C, not better than the best peer by PLATEAU_STALL_BETTER_C, and not under PLATEAU_WORN_FLOOR_C;
 *   - the zone stopped climbing in the window before (at most PLATEAU_STALL_OWN_MAX_C): the oldest two windows are not bounded (the kiln was on its ramp or lead back-off when it turned over).
 * The history is 5 minute means, so the newest window lags the trip by up to 5 minutes: the clause must work with a reversal that began 10 to 15 minutes ago. */
static inline bool plateau_worn_kiln(const float *climb, const float *peer_climb_c, float peer_best_c)
{
    if (!isfinite(peer_best_c) || !isfinite(peer_climb_c[3])) return false;
    if (!(climb[3] < -PLATEAU_STALL_SAG_MIN_C) || !(peer_best_c < -PLATEAU_STALL_SAG_MIN_C)) return false;
    if (climb[3] - peer_climb_c[3] < -PLATEAU_PEER_WORSE_C || climb[3] - peer_best_c > PLATEAU_STALL_BETTER_C || climb[3] < PLATEAU_WORN_FLOOR_C) return false;
    return climb[2] <= PLATEAU_STALL_OWN_MAX_C;
}

/* G4WORN-STEEP (docs/sim/G4STEEP_STUDY.md): a worn kiln whose zones all fall together. The zone and EVERY peer (peer_mean_c / peer_best_c = the peers' mean / the best peer's last 10 minute climb) sag in the last window, the zone climbed
 * at most PLATEAU_STEEP_OWN_PREV_MAX_C in the window before, and it is not worse than the peers' mean by PLATEAU_PEER_WORSE_C, its fall per minute is within PLATEAU_STEEP_NAT_FRAC of `nat_c_per_min` (the zone's natural cooling rate: its stored model's, else the default;
 * no stored current and no ageing figure is read). No spread bound between zones: held-back zones fall faster than the zone at its rail. A NAN or non-positive natural cooling rate refuses by the comparison itself (a NAN compares false, a rate of 0 or less bounds the fall at 0 or less). */
static inline bool plateau_steep_kiln(const float *climb, float peer_mean_c, float peer_best_c, float nat_c_per_min)
{
    if (!isfinite(peer_mean_c) || !isfinite(peer_best_c)) return false;
    if (!(climb[3] < -PLATEAU_STALL_SAG_MIN_C) || !(peer_best_c < -PLATEAU_STALL_SAG_MIN_C) || climb[2] > PLATEAU_STEEP_OWN_PREV_MAX_C) return false;
    if (climb[3] - peer_mean_c < -PLATEAU_PEER_WORSE_C) return false; /* the zone is not worse than the peers' mean (a sliding thermocouple falls alone: the pinned slide rows 0.2 and 0.6 C/min stay faults) */
    return -climb[3] <= PLATEAU_STEEP_NAT_FRAC * nat_c_per_min * 10.0f;
}

static inline bool plateau_shape_ok_floor(const plateau_hist_t *h, float meas_c, const float *peer_climb_c, float decay_floor_c, float peer_best_c)
{
    if (h == NULL || !isfinite(meas_c) || meas_c < PLATEAU_MIN_C) return false;
    if (h->n < PLATEAU_BUCKETS || h->best_climb_c < PLATEAU_PROVEN_CLIMB_C) return false;
    float climb[4]; /* climb[3] = the last 10 minutes, climb[0] = 30 to 40 minutes ago */
    for (unsigned k = 0; k < 4u; k++) climb[k] = h->mean_c[PLATEAU_BUCKETS - 1u - 2u * (3u - k)] - h->mean_c[PLATEAU_BUCKETS - 3u - 2u * (3u - k)];
    if (climb[3] >= PLATEAU_MAX_CLIMB_C) return false;
    const bool own_fall_ok = !(climb[3] < PLATEAU_FALL_LIMIT_C || climb[2] < PLATEAU_FALL_LIMIT_C);
    bool own_stop_ok = true;
    for (unsigned k = 0; k < 3u; k++) {
        if (climb[k] > decay_floor_c && climb[k + 1u] < PLATEAU_DECAY_MIN_RATIO * climb[k]) own_stop_ok = false;
    }
    if (own_fall_ok && own_stop_ok) return true;
    if (peer_climb_c == NULL) return false;
    /* G4SAG (docs/sim/G4SEED_STUDY.md): a kiln that has stalled as a whole. This zone's last two climbs (both negative) are within
     * [peers - PLATEAU_PEER_WORSE_C, peers + PLATEAU_STALL_BETTER_C] and not under PLATEAU_PEER_FLOOR_C: the zone does what the whole kiln does, so what it did 20 minutes ago (a stop from a climb, a fall
     * beyond the zone's own limit, a small climb) is the kiln's. A zone sagging faster than its peers, a frozen reading while the peers sag, and a zone that falls with peers that do not are all refused. */
    if (plateau_stalled_kiln(climb, peer_climb_c)) return true;
    if (plateau_worn_kiln(climb, peer_climb_c, peer_best_c)) return true; /* G4WORN */
    for (unsigned k = 0; k < 4u; k++) {
        if (climb[k] > PLATEAU_PEER_OWN_MAX_CLIMB_C) return false; /* M1: not near the ceiling: the peers' sag is no excuse */
    }
    for (unsigned k = 2u; k < 4u; k++) {
        if (!isfinite(peer_climb_c[k])) return false;
        if (climb[k] - peer_climb_c[k] < -PLATEAU_PEER_WORSE_C || climb[k] < PLATEAU_PEER_FLOOR_C) return false;
    }
    for (unsigned k = 0; k < 3u; k++) {
        if (!isfinite(peer_climb_c[k]) || !isfinite(peer_climb_c[k + 1u])) return false;
        if (climb[k] > decay_floor_c && climb[k + 1u] < PLATEAU_DECAY_MIN_RATIO * climb[k] &&
            !((peer_climb_c[k] - peer_climb_c[k + 1u]) >= PLATEAU_PEER_STOP_SHARE * (climb[k] - climb[k + 1u]))) return false;
    }
    return true;
}

static inline bool plateau_shape_ok_peers(const plateau_hist_t *h, float meas_c, const float *peer_climb_c)
{
    return plateau_shape_ok_floor(h, meas_c, peer_climb_c, PLATEAU_DECAY_FLOOR_C, NAN);
}

static inline bool plateau_shape_ok(const plateau_hist_t *h, float meas_c)
{
    return plateau_shape_ok_peers(h, meas_c, NULL);
}

/* C10G4: the four 10 minute climbs of one history into out[4] (index 3 = the last); false when the history is not full. */
static inline bool plateau_climbs(const plateau_hist_t *h, float *out)
{
    if (h == NULL || h->n < PLATEAU_BUCKETS) return false;
    for (unsigned k = 0; k < 4u; k++) out[k] = h->mean_c[PLATEAU_BUCKETS - 1u - 2u * (3u - k)] - h->mean_c[PLATEAU_BUCKETS - 3u - 2u * (3u - k)];
    return true;
}

/* PLATEAU-KNIFE (docs/sim/G4SEED_STUDY.md section 8): a kiln that still climbs enough to reach the plan's peak within `need_max_s` goes on; one that has really stopped (or falls) does not.
 * The climb is the smaller of the last two 10 minute climbs (both must be positive: a stop or a sag in either refuses), the time still needed is (peak - reading) at that rate. A reading at or
 * above the peak, an unfull history, a non-finite figure: false (the plateau end decides as before). Pure: the executor passes the peak and the limit (PLATEAU_GOON_NEED_MAX_S). */
static inline bool plateau_goes_on(const plateau_hist_t *h, float meas_c, float peak_c, float need_max_s)
{
    float climb[4];
    if (!plateau_climbs(h, climb) || !isfinite(meas_c) || !isfinite(peak_c) || !(need_max_s > 0.0f)) return false;
    const float c10 = climb[2] < climb[3] ? climb[2] : climb[3];
    const float remaining_c = peak_c - meas_c;
    if (!(c10 > 0.0f) || !(remaining_c > 0.0f)) return false;
    return remaining_c / (c10 / (2.0f * PLATEAU_BUCKET_S)) <= need_max_s;
}

/* G4SAG-R1 M3: the zone's reading is stuck: all four 10 minute climbs within PLATEAU_STUCK_FLAT_C while a peer's climb in one of them is at least PLATEAU_STUCK_PEER_MOVE_C (peer_climb_c = the peers' mean climbs in the
 * same windows, NULL = no peers: never stuck by this test; a kiln at its limit is flat too, only the others' movement tells). A deferral (LEADBACK, PLATEAU-KNIFE) must not carry such a zone on: the trip stays a fault. */
static inline bool plateau_reading_stuck(const plateau_hist_t *h, const float *peer_climb_c)
{
    float climb[4];
    if (peer_climb_c == NULL || !plateau_climbs(h, climb)) return false;
    float peer_max = 0.0f;
    for (unsigned k = 0; k < 4u; k++) {
        if (!isfinite(peer_climb_c[k]) || !isfinite(climb[k]) || fabsf(climb[k]) > PLATEAU_STUCK_FLAT_C) return false;
        if (fabsf(peer_climb_c[k]) > peer_max) peer_max = fabsf(peer_climb_c[k]);
    }
    return peer_max >= PLATEAU_STUCK_PEER_MOVE_C;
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
