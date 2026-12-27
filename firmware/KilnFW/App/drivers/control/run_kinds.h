/* run_kinds -- a run-length list of what a firing did (COOLING package M1, owner 2026-12-26).
 *
 * PURE: no ESP-IDF, no locks, no clock. The executor adds the time of every RUNNING tick (pauses are not ticks, so they are not counted)
 * under the kind the REAL plan segment has at that moment: heating (the setpoint climbs, also while a ramp-lock wait holds it), hold
 * (a dwell; a relay segment), cooling (the setpoint falls, also the wait for a too-hot kiln to come down). Consecutive equal kinds are
 * merged; at RUNK_MAX entries the two OLDEST are merged (the longer one's kind) so the list never overflows and the recent part stays
 * exact. The web page draws the past part of its progress bar from this list instead of the 5 h 20 min the history ring can hold.
 *
 * Kept by the executor in PSRAM (RUNK_MAX * 8 B + 8 B), cleared at a run start, kept after the run ends (done, stopped or faulted) until the
 * next start, lost at a restart. A run that starts mid-profile after a restart (warm start) begins with one UNKNOWN entry of 0 s: the part
 * of the firing before the restart is not known.
 */
#ifndef RUN_KINDS_H
#define RUN_KINDS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RUNK_MAX 32u

typedef enum {
    RUNK_HEAT = 0,
    RUNK_HOLD = 1,
    RUNK_COOL = 2,
    RUNK_UNKNOWN = 3,
} runk_kind_t;

typedef struct {
    uint32_t s;
    uint8_t kind;
} runk_entry_t;

typedef struct {
    runk_entry_t e[RUNK_MAX];
    uint8_t n;
    uint16_t rem_ms; /* sub-second carry */
} runk_list_t;

/* Longest text runk_json() writes: "[" + 32 * "k,<10 digits>," + "]" + NUL; the executor's real values are under 8 digits. */
#define RUNK_JSON_MAX 424u

/* Header-only (static inline): the executor sources are #included straight into several host tests, so no extra object has to be linked.
   API: runk_clear, runk_mark_unknown, runk_add, runk_json, runk_total_s (documented at their definitions below). */
#include <stdio.h>
#include <string.h>

static inline void runk_clear(runk_list_t *l)
{
    memset(l, 0, sizeof(*l));
}

static inline void runk_mark_unknown(runk_list_t *l)
{
    runk_clear(l);
    l->e[0].kind = (uint8_t)RUNK_UNKNOWN;
    l->e[0].s = 0;
    l->n = 1;
}

/* Merge entries i and i+1 into i (the longer one's kind), and close the gap. */
static inline void merge_at(runk_list_t *l, unsigned i)
{
    runk_entry_t *a = &l->e[i], *b = &l->e[i + 1u];
    if (b->s > a->s) a->kind = b->kind;
    a->s += b->s;
    for (unsigned j = i + 1u; j + 1u < l->n; j++) l->e[j] = l->e[j + 1u];
    l->n--;
}

static inline void runk_add(runk_list_t *l, runk_kind_t kind, uint32_t dt_ms)
{
    uint32_t total_ms = (uint32_t)l->rem_ms + dt_ms;
    const uint32_t secs = total_ms / 1000u;
    l->rem_ms = (uint16_t)(total_ms % 1000u);
    if (secs == 0u) return;
    if (l->n > 0u && l->e[l->n - 1u].kind == (uint8_t)kind) {
        l->e[l->n - 1u].s += secs;
        return;
    }
    if (l->n >= RUNK_MAX) {
        merge_at(l, 0); /* the oldest pair */
        /* the merged oldest entry may now equal its new neighbour */
        while (l->n >= 2u && l->e[0].kind == l->e[1].kind) merge_at(l, 0);
    }
    l->e[l->n].kind = (uint8_t)kind;
    l->e[l->n].s = secs;
    l->n++;
}

static inline uint32_t runk_total_s(const runk_list_t *l)
{
    uint32_t t = 0;
    for (unsigned i = 0; i < l->n; i++) t += l->e[i].s;
    return t;
}

static inline size_t runk_json(const runk_list_t *l, char *buf, size_t cap)
{
    size_t o = 0;
    if (cap < 3u) return 0;
    buf[o++] = '[';
    for (unsigned i = 0; i < l->n; i++) {
        const int w = snprintf(buf + o, cap - o, "%s%u,%lu", i ? "," : "", (unsigned)l->e[i].kind, (unsigned long)l->e[i].s);
        if (w < 0 || (size_t)w >= cap - o) return 0;
        o += (size_t)w;
    }
    if (o + 2u > cap) return 0;
    buf[o++] = ']';
    buf[o] = '\0';
    return o;
}

#ifdef __cplusplus
}
#endif

#endif /* RUN_KINDS_H */
