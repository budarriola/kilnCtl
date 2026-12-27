#ifndef KILN_TEMP_LOG_H
#define KILN_TEMP_LOG_H

/* LCDIDLE (owner 2026-12-26: "Change it so that the graph always shows the whole firing").
 *
 * The kiln log belongs to a FIRING (or autotune): it is cleared when one starts and covers it from its first second, however long it
 * runs. A fixed buffer (KTL_SLOTS points of kiln average and of commanded setpoint, int16 in 0.1 C units, PSRAM). The feeder takes a sample
 * every 30 s whatever the interval; entry i holds the LARGEST sample taken in its slot [start + i * interval, start + (i + 1) * interval), with
 * the setpoint of that same moment. When the buffer is full it is halved in place: each pair of entries becomes one holding the larger of the
 * two (with its setpoint), and the interval doubles. So a short peak at the top survives exactly at every interval, and there is no 5 h 20 min
 * or 24 h limit: 720 points at 30 s is 6 h, then 60 s is 12 h, 120 s is 24 h, 240 s is 48 h.
 *
 * Epoch kinds: KTL_LIVE (no firing since the restart: the kiln average since the restart, no stop) and KTL_FIRING (from a firing's or an
 * autotune's start; after the run ends it keeps following the cooling and CLOSES, for good, once the kiln average falls below
 * KTL_STOP_BELOW_C so the firing stays readable until the next start clears it). A sample with no valid reading is a gap (KTL_GAP), drawn as a
 * break. Time is MONOTONIC seconds (ticks since boot), never wall-clock time. RAM only, no flash writes: after a restart the log starts empty.
 *
 * WEBGRAPH-C: an optional per-slot ROW (ktl_row_t) rides the same epoch, grid, interval and halving: the temperature of each zone, the zone mask,
 * the MEAN duty of each zone over the slot (weighted by how many 30 s windows each half held, so a merge of two half-filled slots stays a true
 * mean), the guard code of each zone (a nonzero code survives a merge, the newer one wins) and a phase byte (the later phase wins). The
 * temperature row and zone mask are those of the moment that supplied the slot's kiln MAXIMUM, so the LCD and the web curves agree; a zone
 * that peaked at another moment may read a little lower than its own peak, accepted. The row array is optional (NULL = LCD log only).
 *
 * Header-only pure core: the caller owns the arrays and the locking (profile_executor.c, under s_exec.lock). */

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define KTL_SLOTS 720u
#define KTL_BASE_INTERVAL_S 30u
#define KTL_STOP_BELOW_C 60.0f   /* 140 F: the cooling part of a firing stops being added below this kiln average */
#define KTL_GAP ((int16_t)INT16_MIN)

#define KTL_ZONES 3u             /* zones per row; profile_executor_status.c asserts it equals MAX31856_CHANNEL_COUNT */
#define KTL_DUTY_NONE 0xFFu      /* row duty: zone not driven in this slot */
#define KTL_PH_NONE 0xFFu        /* row phase of a slot with no sample (a missed slot) */
#define KTL_PH_IDLE 0u           /* no firing: the live epoch */
#define KTL_PH_FIRING 1u
#define KTL_PH_AUTOTUNE 2u
#define KTL_PH_RELAY_CHECK 3u    /* the relay check after an all-zones autotune */
#define KTL_PH_COOLING 4u        /* after the run ended */

typedef struct {
    int16_t z_dc[KTL_ZONES];     /* measured temperature per zone, 0.1 C, KTL_GAP = none */
    uint8_t duty[KTL_ZONES];     /* mean duty percent per zone, KTL_DUTY_NONE = none */
    uint8_t w[KTL_ZONES];        /* weight of duty: number of 30 s windows it is the mean of (saturates at 255) */
    uint8_t guard[KTL_ZONES];    /* thermal guard code per zone, 0 = none */
    uint8_t zmask;               /* zones the row covers (bit z) */
    uint8_t phase;               /* KTL_PH_* */
} ktl_row_t;

typedef enum { KTL_LIVE = 0, KTL_FIRING = 1 } ktl_kind_t;

typedef struct {
    int16_t *temp_dc;              /* KTL_SLOTS entries */
    int16_t *set_dc;               /* KTL_SLOTS entries */
    ktl_row_t *row;                /* KTL_SLOTS entries, or NULL (no per-zone rows) */
    uint32_t seq;                  /* number of epochs started since ktl_init (never reset by ktl_start) */
    uint32_t start_s;              /* monotonic second of entry 0 */
    uint32_t interval_s;           /* seconds between entries: 30, 60, 120, ... */
    uint32_t count;                /* entries held, 0..KTL_SLOTS */
    uint32_t next_s;               /* monotonic second the next 30 s sample is owed (on the grid start + n * 30) */
    ktl_kind_t kind;
    bool closed;                   /* a FIRING epoch that has cooled below KTL_STOP_BELOW_C: nothing more is added */
    bool valid;                    /* an epoch has been started */
} ktl_t;

/* Starts a new epoch at now_s (clears everything). */
static inline void ktl_start(ktl_t *k, uint32_t now_s, ktl_kind_t kind)
{
    k->seq++;
    k->start_s = now_s;
    k->interval_s = KTL_BASE_INTERVAL_S;
    k->count = 0;
    k->next_s = now_s;
    k->kind = kind;
    k->closed = false;
    k->valid = true;
}

static inline void ktl_init(ktl_t *k, int16_t *temp_dc, int16_t *set_dc)
{
    k->temp_dc = temp_dc;
    k->set_dc = set_dc;
    k->row = NULL;
    k->seq = 0;
    k->valid = false;
    k->count = 0;
    k->interval_s = KTL_BASE_INTERVAL_S;
    k->start_s = 0;
    k->next_s = 0;
    k->kind = KTL_LIVE;
    k->closed = false;
}

static inline int16_t ktl_pack(float c)
{
    if (!isfinite(c)) return KTL_GAP;
    float d = c * 10.0f;
    if (d > 32000.0f) d = 32000.0f;
    if (d < -32000.0f) d = -32000.0f;
    return (int16_t)lroundf(d);
}

/* ktl_init plus the per-zone row array (KTL_SLOTS entries). */
static inline void ktl_init_rows(ktl_t *k, int16_t *temp_dc, int16_t *set_dc, ktl_row_t *row)
{
    ktl_init(k, temp_dc, set_dc);
    k->row = row;
}

static inline float ktl_unpack(int16_t v)
{
    return (v == KTL_GAP) ? NAN : (float)v / 10.0f;
}

static inline int16_t ktl_max16(int16_t a, int16_t b)
{
    if (a == KTL_GAP) return b;
    if (b == KTL_GAP) return a;
    return (a > b) ? a : b;
}

/* Folds a sample (t2, s2) into the entry (*t, *s): the larger temperature wins and takes its own setpoint along (they stay paired). A gap
 * loses to any reading; two gaps keep the larger setpoint. */
static inline void ktl_merge(int16_t *t, int16_t *s, int16_t t2, int16_t s2)
{
    if (*t == KTL_GAP) {
        if (t2 != KTL_GAP) { *t = t2; *s = s2; } else { *s = ktl_max16(*s, s2); }
    } else if (t2 != KTL_GAP && t2 > *t) {
        *t = t2;
        *s = s2;
    }
}

static inline void ktl_row_clear(ktl_row_t *r)
{
    for (uint32_t z = 0; z < KTL_ZONES; z++) { r->z_dc[z] = KTL_GAP; r->duty[z] = KTL_DUTY_NONE; r->w[z] = 0; r->guard[z] = 0; }
    r->zmask = 0;
    r->phase = KTL_PH_NONE;
}

/* Folds the newer row r2 into r. take_temps: the newer moment supplied the kiln maximum, so its temperatures and zone mask replace r's.
 * Duty: the mean weighted by each side's window count (a side without duty adds nothing); guard: a nonzero newer code wins, else the older
 * one stays; phase: the newer phase unless it is a missed slot. */
static inline void ktl_row_merge(ktl_row_t *r, const ktl_row_t *r2, bool take_temps)
{
    if (take_temps) {
        for (uint32_t z = 0; z < KTL_ZONES; z++) r->z_dc[z] = r2->z_dc[z];
        r->zmask = r2->zmask;
    }
    for (uint32_t z = 0; z < KTL_ZONES; z++) {
        const bool a = (r->duty[z] != KTL_DUTY_NONE && r->w[z] > 0u), b = (r2->duty[z] != KTL_DUTY_NONE && r2->w[z] > 0u);
        if (a && b) {
            const uint32_t w1 = r->w[z], w2 = r2->w[z], ws = w1 + w2;
            r->duty[z] = (uint8_t)(((uint32_t)r->duty[z] * w1 + (uint32_t)r2->duty[z] * w2 + ws / 2u) / ws);
            r->w[z] = (uint8_t)(ws > 255u ? 255u : ws);
        } else if (b) {
            r->duty[z] = r2->duty[z];
            r->w[z] = r2->w[z];
        }
        if (r2->guard[z] != 0u) r->guard[z] = r2->guard[z];
    }
    if (r2->phase != KTL_PH_NONE) r->phase = r2->phase;
}

/* ktl_merge for a slot with a row: the temperature pair folds exactly as ktl_merge does, and the row follows the same winner. */
static inline void ktl_merge_row(int16_t *t, int16_t *s, ktl_row_t *r, int16_t t2, int16_t s2, const ktl_row_t *r2)
{
    bool take = false;
    if (*t == KTL_GAP) take = (t2 != KTL_GAP);
    else take = (t2 != KTL_GAP && t2 > *t);
    ktl_merge(t, s, t2, s2);
    if (r) ktl_row_merge(r, r2, take);
}

/* Keeps every pair as the larger of the two and doubles the interval (the buffer is then half full). */
static inline void ktl_halve(ktl_t *k)
{
    uint32_t n = k->count / 2u;
    for (uint32_t j = 0; j < n; j++) {
        int16_t t = k->temp_dc[2u * j], s = k->set_dc[2u * j];
        if (k->row != NULL) {
            ktl_row_t r = k->row[2u * j];
            ktl_merge_row(&t, &s, &r, k->temp_dc[2u * j + 1u], k->set_dc[2u * j + 1u], &k->row[2u * j + 1u]);
            k->row[j] = r;
        } else {
            ktl_merge(&t, &s, k->temp_dc[2u * j + 1u], k->set_dc[2u * j + 1u]);
        }
        k->temp_dc[j] = t;
        k->set_dc[j] = s;
    }
    k->count = n;
    k->interval_s *= 2u;
}

/* True when a sample is owed at now_s: a started, open epoch whose next 30 s grid point has come. */
static inline bool ktl_due(const ktl_t *k, uint32_t now_s)
{
    if (!k->valid || k->closed) return false;
    return now_s >= k->next_s;
}

/* Folds the sample taken at now_s into its slot: the slot of now_s is (now_s - start) / interval. Slots a stalled feeder missed are filled with
 * gaps (never skipped), halving as needed; a sample for the newest slot keeps the larger reading. */
static inline void ktl_push_row(ktl_t *k, uint32_t now_s, float temp_c, float set_c, const ktl_row_t *row)
{
    if (!k->valid || k->closed) return;
    const int16_t t = ktl_pack(temp_c), s = ktl_pack(set_c);
    uint32_t guard = 0;
    for (;;) {
        const uint32_t slot = (now_s >= k->start_s) ? (now_s - k->start_s) / k->interval_s : 0u;
        if (guard++ >= 4u * KTL_SLOTS) break;
        if (k->count > 0u && slot < k->count) { /* the newest (or an older) slot: keep the larger reading */
            ktl_merge_row(&k->temp_dc[slot], &k->set_dc[slot], k->row ? &k->row[slot] : NULL, t, s, row);
            break;
        }
        if (k->count >= KTL_SLOTS) { ktl_halve(k); continue; } /* full: the slot index changes with the interval */
        if (slot > k->count) { /* a missed slot first */
            k->temp_dc[k->count] = KTL_GAP;
            k->set_dc[k->count] = KTL_GAP;
            if (k->row) ktl_row_clear(&k->row[k->count]);
            k->count++;
            continue;
        }
        k->temp_dc[k->count] = t; /* slot == count: the new newest slot */
        k->set_dc[k->count] = s;
        if (k->row) k->row[k->count] = *row;
        k->count++;
        break;
    }
    if (now_s >= k->next_s) k->next_s += KTL_BASE_INTERVAL_S * ((now_s - k->next_s) / KTL_BASE_INTERVAL_S + 1u);
}

static inline void ktl_push(ktl_t *k, uint32_t now_s, float temp_c, float set_c)
{
    ktl_row_t none;
    ktl_row_clear(&none);
    ktl_push_row(k, now_s, temp_c, set_c, &none);
}

/* Seconds from the epoch start to the newest entry's covered end (0 when empty): the span the log can draw. */
static inline uint32_t ktl_covered_s(const ktl_t *k)
{
    return (k->valid && k->count > 0u) ? (k->count - 1u) * k->interval_s : 0u;
}

/* One series value at off_s seconds after the epoch start, by linear interpolation between the two entries around it. A gap that is the
 * nearer entry gives NAN (the curve breaks, never bridges). Beyond the newest entry by less than one interval the newest value holds; past
 * that, NAN. */
static inline float ktl_series_at(const ktl_t *k, const int16_t *series, float off_s)
{
    if (!k->valid || k->count == 0u || !isfinite(off_s) || off_s < 0.0f) return NAN;
    double p = (double)off_s / (double)k->interval_s;
    uint32_t i0 = (uint32_t)p;
    double frac = p - (double)i0;
    if (i0 >= k->count) return NAN;
    float v0 = ktl_unpack(series[i0]);
    if (i0 == k->count - 1u) return v0;
    float v1 = ktl_unpack(series[i0 + 1u]);
    if (isfinite(v0) && isfinite(v1)) return v0 + (float)frac * (v1 - v0);
    return (frac < 0.5) ? v0 : v1;
}

static inline float ktl_temp_at(const ktl_t *k, float off_s) { return ktl_series_at(k, k->temp_dc, off_s); }
static inline float ktl_set_at(const ktl_t *k, float off_s) { return ktl_series_at(k, k->set_dc, off_s); }

/* A copy of the log for the web export (taken under the caller's lock, formatted from the copy so a halving during a download cannot mix
 * intervals). Needs the row array. epoch changes whenever a new epoch starts WITHIN a boot (start second and a counter). It is NOT unique across a
 * restart: after a boot the live epoch has counter 1 and nearly the same start second, so two boots can print the same number. A reader that
 * tells logs apart must also treat a smaller age_s than before as a new log. */
typedef struct {
    uint64_t epoch;
    uint32_t start_s, interval_s, count, age_s;
    bool valid, closed, firing;
    int16_t temp_dc[KTL_SLOTS];
    int16_t set_dc[KTL_SLOTS];
    ktl_row_t row[KTL_SLOTS];
} ktl_snapshot_t;

static inline void ktl_snapshot(const ktl_t *k, uint32_t now_s, ktl_snapshot_t *o)
{
    o->valid = k->valid && k->row != NULL;
    o->count = o->valid ? k->count : 0u;
    o->closed = k->closed;
    o->firing = (k->kind == KTL_FIRING);
    o->start_s = k->start_s;
    o->interval_s = k->interval_s;
    o->age_s = (o->valid && now_s > k->start_s) ? now_s - k->start_s : 0u;
    o->epoch = o->valid ? (((uint64_t)k->start_s << 16) | (uint64_t)(k->seq & 0xFFFFu)) : 0u;
    if (o->count > 0u) {
        memcpy(o->temp_dc, k->temp_dc, o->count * sizeof(int16_t));
        memcpy(o->set_dc, k->set_dc, o->count * sizeof(int16_t));
        memcpy(o->row, k->row, o->count * sizeof(ktl_row_t));
    }
}

/* The cooling rule: a FIRING epoch whose run has ended closes for good once the kiln average is below KTL_STOP_BELOW_C. */
static inline void ktl_note_cooling(ktl_t *k, bool run_active, float kiln_avg_c)
{
    if (k->valid && k->kind == KTL_FIRING && !run_active && isfinite(kiln_avg_c) && kiln_avg_c < KTL_STOP_BELOW_C) k->closed = true;
}

#endif /* KILN_TEMP_LOG_H */
