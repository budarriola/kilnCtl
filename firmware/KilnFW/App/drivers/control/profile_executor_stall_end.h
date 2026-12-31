// profile_executor_stall_end -- STALLEND (docs/sim/DEADCOLD_STUDY.md section 6, coordinator decision 2026-12-26).
// Pure and header-only: no FreeRTOS, no I/O, no globals. The executor keeps one stallend_t in s_exec (PSRAM) and calls stallend_tick() once per executor tick.
//
// The question it answers: "has the kiln stopped climbing in a ramp or at the start of a hold that the ramp lock has been holding, with every element working flat out?" A dead element, or a kiln too weak for
// the profile, ends up there with working current sensors: no guard trips (current flows, or the dead zone is released as a weak zone) and the lock holds the ramp for ever. Answer: end the firing
// finished short through the plateau end (not a fault). The rule, over a window of 3 h:
//   - the ramp lock held for more than half of every 10 minutes of the window (stallend_held()), in one heating segment (not a cooling segment, not an autotune). A hold counts only while the lock keeps its clock from running (HOLDSTAND);
//   - every driving zone's duty averaged at least STALLEND_DUTY_MIN (full duty);
//   - no driving zone's reading rose by STALLEND_RISE_MIN_C: the mean of the last 10 minutes against the mean of 10 minutes three hours earlier (means, so a disturbed thermocouple
//     that jumps by several degrees cannot fake a climb or a stall with a single reading);
//   - the setpoint is more than STALLEND_GAP_MIN_C above the mean of the driving zones' readings.
//   - and the heat work decides, STALLEND_NEED_MAX_H being a CHOICE (how many further days at full power are acceptable), not a gap found in the data: the firing ends when it would still need more than
//     STALLEND_NEED_MAX_H hours (100 h, about four days) to reach the heat work at which the existing end-by-heat-work rule (exec_hold_heat_end) finishes it (98 % of the plan's heat work to the end
//     of the peak hold, per zone at its own cone offset; the slowest zone decides), at the rate of heat work of the same 3 h window; a zero or falling rate is "never". It also ends when the slowest
//     zone is already AT that goal (need 0 h): a ramp that has collected the heat work of its cone but cannot reach the peak is held by the ramp lock for ever (the hold-end rule needs a dwell), and
//     over-fires without limit. That end is reported apart (*goal_reached_out): the cone was reached, the peak temperature was not.
//     When any driving zone has no heat-work figure (no cone schedule, no goal), the rule ends the firing only after the flat window has lasted twice as long (6 h).
// The window restarts on pause, resume, power recovery, a segment change, any zone's reading becoming invalid or valid again (a momentary drop only restarts it) and any change of the set of
// driving zones. A zone riding through on a neighbour's duty is not a driving zone and never counts as evidence. No fault is ever raised from here.
#ifndef PROFILE_EXECUTOR_STALL_END_H
#define PROFILE_EXECUTOR_STALL_END_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STALLEND_MAX_ZONES 8
#define STALLEND_BUCKET_S 600.0f         /* one bucket: 10 minutes */
#define STALLEND_BUCKETS 19              /* 19 buckets: the first and the last are 3 h apart (centre to centre) */
#define STALLEND_FREE_MAX_S 300.0f       /* HOLDSTAND: the lock may be released for this long in one bucket: at rest on the edge of its band the noise of one reading (0.3 C) releases it now and then */
#define STALLEND_DUTY_MIN 0.90f          /* window mean duty of every driving zone (a zone with gentle gains averages 0.91 to 0.94 at the rail) */
#define STALLEND_RISE_MIN_C 2.0f         /* a driving zone that rose this much in 3 h is climbing */
#define STALLEND_GAP_MIN_C 15.0f         /* the setpoint must be this far above the mean reading */
#define STALLEND_NEED_MAX_H 100.0f       /* a choice: at the window's rate of heat work the goal must be further away than this many hours (about four days at full power) */
#define STALLEND_FLAT_BUCKETS 19         /* no heat-work figure: the base conditions must hold for this many more buckets (6 h in all) */

typedef struct {
    float acc_c_s[STALLEND_MAX_ZONES];                       /* open bucket: integral of the reading (C s) */
    float acc_d_s[STALLEND_MAX_ZONES];                       /* open bucket: integral of the duty (s) */
    float acc_s;                                             /* seconds in the open bucket */
    float free_s;                                            /* of those, seconds in which the ramp lock was not held */
    float mean_c[STALLEND_MAX_ZONES][STALLEND_BUCKETS];      /* closed buckets, oldest first */
    float mean_d[STALLEND_MAX_ZONES][STALLEND_BUCKETS];
    double f_b[STALLEND_MAX_ZONES][STALLEND_BUCKETS];        /* heat work of each zone at the close of each bucket (NaN: not counted) */
    uint8_t n;                                               /* closed buckets */
    uint8_t flat_n;                                          /* consecutive bucket closes at which the base conditions held */
    uint8_t seg;                                             /* the segment the window belongs to */
    uint8_t drive_mask, valid_mask;                          /* the zone sets the window belongs to */
    float off_c[STALLEND_MAX_ZONES];                         /* the cone offset each driving zone's heat work was read with at the last bucket close */
    bool off_known;                                          /* off_c holds a record */
    bool open;                                               /* a window is running */
} stallend_t;

static inline void stallend_reset(stallend_t *s)
{
    for (unsigned i = 0; i < (unsigned)sizeof(*s); i++) ((unsigned char *)s)[i] = 0u;
}

/* STALLEND: the bucket heat work figures are read at the zone's cone offset of that moment. A look, an undo or a reset of a learned offset changes it, and the oldest and the newest bucket would then
 * be measured with different offsets (a false falling rate, which counts as "never"). Call at every bucket close with the offsets in use: the window restarts when any driving zone's offset differs
 * from the one used at the previous close (NaN against a number counts as different), then records them. */
static inline void stallend_note_offsets(stallend_t *s, uint8_t drive_mask, const float *off_c)
{
    bool changed = false;
    for (unsigned z = 0; z < STALLEND_MAX_ZONES && s->off_known; z++) {
        if (!(drive_mask & (1u << z))) continue;
        const bool a = isfinite(s->off_c[z]), b = isfinite(off_c[z]);
        if (a != b || (a && s->off_c[z] != off_c[z])) changed = true;
    }
    if (changed) stallend_reset(s);
    for (unsigned z = 0; z < STALLEND_MAX_ZONES; z++) s->off_c[z] = (drive_mask & (1u << z)) ? off_c[z] : NAN;
    s->off_known = true;
}

/* HOLDSTAND: is the segment held by the ramp lock? A kiln that comes to rest exactly on the edge of the lock's band has it released for single ticks: the hold's clock then moves a few minutes an hour (a 2 h hold took 80 h),
 * and a window that restarts on every such tick never fills. Call once per tick, before stallend_tick(). A segment that really runs closes the window after STALLEND_FREE_MAX_S. */
static inline bool stallend_held(stallend_t *s, bool lock_held, float dt_s)
{
    if (!(s->acc_s > 0.0f)) s->free_s = 0.0f; /* a new bucket */
    if (lock_held) return true;
    s->free_s += dt_s;
    return s->open && s->free_s <= STALLEND_FREE_MAX_S;
}

/* The window only runs in a RUNNING heating segment (not a cooling one, not an autotune run) that the ramp lock holds on this tick: a ramp, or a hold whose clock stands because the kiln is too far under it. */
static inline bool stallend_eligible(bool running, bool autotune_run, bool lock_held, bool cooling)
{
    return running && !autotune_run && lock_held && !cooling;
}

/* True when this tick closes the open bucket: the caller then supplies the heat-work figures (they are only needed here). */
static inline bool stallend_closing(const stallend_t *s, float dt_s) { return s->open && s->acc_s + dt_s >= STALLEND_BUCKET_S; }

/* Seconds the firing still needs to reach `goal` at the rate f_last - f_first per 3 h window: 0 when already there, +INFINITY when the rate is zero or falling (never), NaN when a figure is missing. */
static inline double stallend_need_s(double f_first, double f_last, double goal)
{
    if (!isfinite(f_first) || !isfinite(f_last) || !isfinite(goal) || !(goal > 0.0)) return NAN;
    const double remaining = goal - f_last;
    if (remaining <= 0.0) return 0.0;
    const double rate = (f_last - f_first) / ((double)(STALLEND_BUCKETS - 1u) * (double)STALLEND_BUCKET_S);
    if (!(rate > 0.0)) return INFINITY;
    return remaining / rate; /* finite over finite: a huge quotient overflows to +INFINITY, which is "never" and compares as longer than any limit */
}

/* One tick. `eligible`: stallend_eligible(). `drive_mask`: zones whose heater is driven by their own
 * reading (active, heater, not on/off, not monitor-only, not riding through). `valid_mask`: zones whose reading is valid this tick (a held last value counts as invalid).
 * `reading_c`/`duty` per zone, `setpoint_c` the shared setpoint. `f_now`/`f_goal`: per zone, the heat work now and the heat work at which the heat-work end finishes the firing
 * (read only when stallend_closing() is true; NULL or NaN = not counted). `need_max_s`: the longest the firing may still need. Returns true when the firing should end finished short; `*zone_out` is the lowest driving zone;
 * `*goal_reached_out` (may be NULL) is true when the end is because every driving zone already has the heat work of its goal (the cone was reached, the peak temperature was not). */
static inline bool stallend_tick(stallend_t *s, bool eligible, uint8_t segment, uint8_t drive_mask, uint8_t valid_mask, const float *reading_c, const float *duty, float setpoint_c, float dt_s,
                                 const double *f_now, const double *f_goal, float need_max_s, uint8_t *zone_out, bool *goal_reached_out)
{
    if (goal_reached_out) *goal_reached_out = false;
    if (!eligible || drive_mask == 0u || (valid_mask & drive_mask) != drive_mask || !(dt_s > 0.0f) || !isfinite(setpoint_c)) {
        stallend_reset(s);
        return false;
    }
    if (!s->open || s->seg != segment || s->drive_mask != drive_mask || s->valid_mask != valid_mask) {
        float keep_off[STALLEND_MAX_ZONES];
        const bool keep_known = s->off_known;
        for (unsigned z = 0; z < STALLEND_MAX_ZONES; z++) keep_off[z] = s->off_c[z];
        stallend_reset(s);
        for (unsigned z = 0; z < STALLEND_MAX_ZONES; z++) s->off_c[z] = keep_off[z];
        s->off_known = keep_known; /* the offsets recorded at this close belong to the window that opens now */
        s->open = true;
        s->seg = segment;
        s->drive_mask = drive_mask;
        s->valid_mask = valid_mask;
    }
    for (unsigned z = 0; z < STALLEND_MAX_ZONES; z++) {
        if (!(drive_mask & (1u << z))) continue;
        if (!isfinite(reading_c[z])) { stallend_reset(s); return false; }
        s->acc_c_s[z] += reading_c[z] * dt_s;
        s->acc_d_s[z] += (isfinite(duty[z]) ? duty[z] : 0.0f) * dt_s;
    }
    s->acc_s += dt_s;
    if (s->acc_s < STALLEND_BUCKET_S) return false;
    if (s->n >= STALLEND_BUCKETS) {
        for (unsigned z = 0; z < STALLEND_MAX_ZONES; z++) {
            for (unsigned i = 1; i < STALLEND_BUCKETS; i++) { s->mean_c[z][i - 1u] = s->mean_c[z][i]; s->mean_d[z][i - 1u] = s->mean_d[z][i]; s->f_b[z][i - 1u] = s->f_b[z][i]; }
        }
        s->n = STALLEND_BUCKETS - 1u;
    }
    for (unsigned z = 0; z < STALLEND_MAX_ZONES; z++) {
        s->mean_c[z][s->n] = s->acc_c_s[z] / s->acc_s;
        s->mean_d[z][s->n] = s->acc_d_s[z] / s->acc_s;
        s->f_b[z][s->n] = (f_now && (drive_mask & (1u << z))) ? f_now[z] : NAN;
        s->acc_c_s[z] = s->acc_d_s[z] = 0.0f;
    }
    s->n++;
    s->acc_s = 0.0f;
    if (s->n < STALLEND_BUCKETS) return false;
    float sum_c = 0.0f, low_c = 0.0f;
    unsigned cnt = 0, low_z = 0;
    bool base = true;
    for (unsigned z = 0; z < STALLEND_MAX_ZONES && base; z++) {
        if (!(drive_mask & (1u << z))) continue;
        float dsum = 0.0f;
        for (unsigned i = 0; i < STALLEND_BUCKETS; i++) dsum += s->mean_d[z][i];
        if (!(dsum / (float)STALLEND_BUCKETS >= STALLEND_DUTY_MIN)) { base = false; break; }
        if (s->mean_c[z][STALLEND_BUCKETS - 1u] - s->mean_c[z][0] >= STALLEND_RISE_MIN_C) { base = false; break; }
        const float now_c = s->mean_c[z][STALLEND_BUCKETS - 1u];
        sum_c += now_c;
        if (cnt == 0u || now_c < low_c) { low_c = now_c; low_z = z; }
        cnt++;
    }
    if (!base || cnt == 0u || !(setpoint_c - sum_c / (float)cnt > STALLEND_GAP_MIN_C)) { s->flat_n = 0; return false; }
    if (s->flat_n < 255u) s->flat_n++;
    /* the heat-work condition: the slowest driving zone decides; any missing figure falls back to the longer flat window */
    bool known = f_goal != NULL;
    double need_s = 0.0;
    for (unsigned z = 0; z < STALLEND_MAX_ZONES && known; z++) {
        if (!(drive_mask & (1u << z))) continue;
        const double t = stallend_need_s(s->f_b[z][0], s->f_b[z][STALLEND_BUCKETS - 1u], f_goal[z]);
        if (isnan(t)) { known = false; break; }
        if (t > need_s) need_s = t;
    }
    if (known) {
        if (need_s == 0.0) { if (goal_reached_out) *goal_reached_out = true; } /* every driving zone is at its goal: the cone is reached, the peak is not, and the lock holds the ramp for ever */
        else if (!(need_s > (double)need_max_s)) return false;
    } else if (s->flat_n < STALLEND_FLAT_BUCKETS) return false;
    if (zone_out) *zone_out = (uint8_t)low_z;
    return true;
}

#ifdef __cplusplus
}
#endif
#endif
