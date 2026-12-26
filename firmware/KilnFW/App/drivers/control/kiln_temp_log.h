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
 * Header-only pure core: the caller owns the arrays and the locking (profile_executor.c, under s_exec.lock). */

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KTL_SLOTS 720u
#define KTL_BASE_INTERVAL_S 30u
#define KTL_STOP_BELOW_C 60.0f   /* 140 F: the cooling part of a firing stops being added below this kiln average */
#define KTL_GAP ((int16_t)INT16_MIN)

typedef enum { KTL_LIVE = 0, KTL_FIRING = 1 } ktl_kind_t;

typedef struct {
    int16_t *temp_dc;              /* KTL_SLOTS entries */
    int16_t *set_dc;               /* KTL_SLOTS entries */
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

/* Keeps every pair as the larger of the two and doubles the interval (the buffer is then half full). */
static inline void ktl_halve(ktl_t *k)
{
    uint32_t n = k->count / 2u;
    for (uint32_t j = 0; j < n; j++) {
        int16_t t = k->temp_dc[2u * j], s = k->set_dc[2u * j];
        ktl_merge(&t, &s, k->temp_dc[2u * j + 1u], k->set_dc[2u * j + 1u]);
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
static inline void ktl_push(ktl_t *k, uint32_t now_s, float temp_c, float set_c)
{
    if (!k->valid || k->closed) return;
    const int16_t t = ktl_pack(temp_c), s = ktl_pack(set_c);
    uint32_t guard = 0;
    for (;;) {
        const uint32_t slot = (now_s >= k->start_s) ? (now_s - k->start_s) / k->interval_s : 0u;
        if (guard++ >= 4u * KTL_SLOTS) break;
        if (k->count > 0u && slot < k->count) { /* the newest (or an older) slot: keep the larger reading */
            ktl_merge(&k->temp_dc[slot], &k->set_dc[slot], t, s);
            break;
        }
        if (k->count >= KTL_SLOTS) { ktl_halve(k); continue; } /* full: the slot index changes with the interval */
        if (slot > k->count) { /* a missed slot first */
            k->temp_dc[k->count] = KTL_GAP;
            k->set_dc[k->count] = KTL_GAP;
            k->count++;
            continue;
        }
        k->temp_dc[k->count] = t; /* slot == count: the new newest slot */
        k->set_dc[k->count] = s;
        k->count++;
        break;
    }
    if (now_s >= k->next_s) k->next_s += KTL_BASE_INTERVAL_S * ((now_s - k->next_s) / KTL_BASE_INTERVAL_S + 1u);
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

/* The cooling rule: a FIRING epoch whose run has ended closes for good once the kiln average is below KTL_STOP_BELOW_C. */
static inline void ktl_note_cooling(ktl_t *k, bool run_active, float kiln_avg_c)
{
    if (k->valid && k->kind == KTL_FIRING && !run_active && isfinite(kiln_avg_c) && kiln_avg_c < KTL_STOP_BELOW_C) k->closed = true;
}

#endif /* KILN_TEMP_LOG_H */
