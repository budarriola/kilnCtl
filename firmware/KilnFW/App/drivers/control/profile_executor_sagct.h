#pragma once
/* SAGCT (docs/sim/SAGCT_STUDY.md): a mains sag shows in the zones' own current sensors, so guards 1 and 4 do not judge their window while it lasts.
 * Pure, no clock, no allocation. Per zone (own sensor only): the on-current of each 60 s (mean of the settled relay-on seconds) and a reference that follows it slowly
 * (1/15 per minute) and never follows a look under SAGCT_DROP of itself, so ageing and the heat-up of the elements are followed and a sag is not. Sag: every heating zone with a sensor (a fresh
 * 60 s look) is under SAGCT_DROP of its reference by the same share (within SAGCT_SAME) and none under SAGCT_FLOOR (a dead element or a lost mains leg is not a share), none without
 * current while its relay is on (SAGCT_GONE_S). While it lasts, and SAGCT_ALLOW_S more once it is over, the caller clears a guard 1 or guard 4 trip and restarts the guard windows (edge: also when the wait ends);
 * every other guard goes on as before. The whole wait of a firing is bounded by SAGCT_BUDGET_S.
 * No stored normal current is used, only the zone's own current earlier in this firing. */
#include <stdbool.h>
#include <stdint.h>
#include <math.h>

#define SAGCT_BUCKET_S 60.0f
#define SAGCT_SETTLE_S 2.0f     /* the sensor's envelope rises in about 1 s after a relay edge */
#define SAGCT_MIN_ON_S 4.0f     /* settled on-seconds a minute needs to be a look */
#define SAGCT_MIN_A 1.5f        /* the sensor's floor: below it there is no on-current */
#define SAGCT_DROP 0.96f        /* a look under this share of the reference is a drop */
#define SAGCT_DROP_END 0.975f   /* and ends at this one (hysteresis) */
#define SAGCT_FLOOR 0.60f       /* under this share it is not a sag */
#define SAGCT_SAME 0.05f        /* the zones' shares differ by at most this */
#define SAGCT_LOOK_S 150.0f     /* a look older than this: the zone is not heating */
#define SAGCT_REF_AGE_S 3600.0f /* a reference not renewed for this long is not trusted */
#define SAGCT_GONE_S 30.0f      /* relay on this long without current: the current is gone */
#define SAGCT_ALLOW_S 600.0f    /* the kiln climbs again after the return: guards stay out this long */
#define SAGCT_FALL_C 45.0f      /* sagct_fall_max_c(): the element is this much hotter than the reading at full power; at no current that is lost at once */
#define SAGCT_FALL_BACK_S 180.0f /* and is back this fast (time constant) once the current is back */
#define SAGCT_LOST_C_MIN 2.0f   /* what the full power heats a kiln near its limit, C per minute (its losses and its climb) */
#define SAGCT_LATE_C 12.0f      /* a put-off trip stands after all when the wait ends with the reading still this much further down than the sag explains (healthy sim rows at most 9.8, slips of 20 C after the return 13 to 21) */
#define SAGCT_BUDGET_S 1500.0f  /* the whole wait of one firing */

typedef struct { float ref, ref_age_s, look, look_age_s, sum, on_s, t_s, stretch_s, gap_s; } sagct_zone_t;
typedef struct { sagct_zone_t z[3]; float back_s, used_s, low, sag_s; bool in, hold, edge; uint8_t owed; } sagct_t; /* low = the lowest share of the reference in this wait, sag_s = how long the sag lasted, without the time since the return, owed = the zones whose trip was put off in this wait (a new wait and a resume after a pause clear it) */

static inline void sagct_reset(sagct_t *s) { for (unsigned i = 0; i < sizeof(*s); i++) ((uint8_t *)s)[i] = 0u; }
/* One tick of one zone. ok = its own sensor gave a usable sample, relay_on = the relay the sample covers. */
static inline void sagct_note(sagct_zone_t *z, bool relay_on, bool ok, float cur_a, float dt_s)
{
    if (!(dt_s > 0.0f)) return;
    z->ref_age_s += dt_s; z->t_s += dt_s;
    if (!relay_on) z->stretch_s = 0.0f;
    else if ((z->stretch_s += dt_s) > SAGCT_SETTLE_S) {
        if (ok && cur_a >= SAGCT_MIN_A) { z->gap_s = 0.0f; z->sum += cur_a * dt_s; z->on_s += dt_s; }
        else z->gap_s += dt_s;
    }
    if (z->t_s < SAGCT_BUCKET_S) return;
    z->t_s = 0.0f;
    if (z->on_s >= SAGCT_MIN_ON_S) {
        z->look = z->sum / z->on_s; z->look_age_s = 0.0f;
        if (!(z->ref > 0.0f)) z->ref = z->look, z->ref_age_s = 0.0f;
        else if (z->look >= SAGCT_DROP * z->ref) z->ref += (z->look - z->ref) * (1.0f / 15.0f), z->ref_age_s = 0.0f; /* follows what is not a drop; a drop is never followed */
    }
    z->sum = z->on_s = 0.0f;
}
/* The largest fall in C this sag explains. The heat goes with the current squared; the lost share of it takes away (1) that share of the step from the element to the reading, which comes back within minutes after the
 * sag, and (2) that share of what the full power heats, for as long as the sag lasted. A reading that fell further also slipped. (docs/sim/SAGCT_STUDY.md, "Slip during a sag") */
static inline float sagct_fall_max_c(const sagct_t *s) { return (1.0f - s->low * s->low) * (SAGCT_FALL_C * expf(-s->back_s / SAGCT_FALL_BACK_S) + SAGCT_LOST_C_MIN * s->sag_s / 60.0f); }
/* The kiln-wide judgement, once per tick: s->hold = a guard 1 or 4 trip of a zone with a reference is put off. */
static inline void sagct_tick(sagct_t *s, float dt_s)
{
    float lo = 2.0f, hi = 0.0f;
    bool gone = false, unk = false;
    for (int i = 0; i < 3; i++) {
        sagct_zone_t *z = &s->z[i];
        z->look_age_s += dt_s; /* here, not in sagct_note(): a zone that is no longer looked at (faulted, the others go on) must not keep its last look */
        if (!(z->ref > 0.0f)) continue;
        if (z->gap_s >= SAGCT_GONE_S) { gone = true; continue; }
        if (z->look_age_s > SAGCT_LOOK_S) continue; /* not heating */
        if (z->ref_age_s > SAGCT_REF_AGE_S && !s->in) { unk = true; continue; }
        const float r = z->look / z->ref;
        lo = fminf(lo, r); hi = fmaxf(hi, r);
    }
    const bool any = hi > 0.0f;
    const bool abort = gone || unk || (any && (lo < SAGCT_FLOOR || hi - lo > SAGCT_SAME)); /* no longer a sag: the wait ends at once, no fresh window (a real fault must not be given one) */
    if (abort) s->in = false, s->back_s = 0.0f;
    else if (any && hi < (s->in ? SAGCT_DROP_END : SAGCT_DROP)) {
        if (!s->in) s->in = true, s->low = lo, s->sag_s = 0.0f, s->owed = 0u; /* a new wait, also right after one that was broken off (the current gone for some seconds within a sag): nothing of the old one counts */
        s->low = fminf(s->low, lo); s->sag_s += dt_s; s->back_s = 0.0f;
    }
    else if (s->in && (s->back_s += dt_s) >= SAGCT_ALLOW_S) s->in = false; /* back_s stays: at the end of the wait sagct_fall_max_c() is asked once more */
    const bool was = s->hold;
    s->hold = s->in && s->used_s < SAGCT_BUDGET_S;
    s->edge = was && !s->hold && !abort; /* the wait ran out (the allowance after the return, or the budget): the guards start a fresh window */
    if (s->hold) s->used_s += dt_s;
}
