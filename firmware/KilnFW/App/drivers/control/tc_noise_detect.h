// tc_noise_detect.h -- advice-only detector for a thermocouple reading that steps at the switching edges of the zone's OWN heater
// (TCNOISE, docs/sim/TCNOISE_STUDY.md; owner-kiln log 2026-12-26). The REAL fault, read from the RAW reading (the actual temperature minus the lag
// compensation the executor added, exec.zones actual_c - tc_lag_corr_cc/100), is a TWO-LEVEL OFFSET: the raw reading steps within one 10 s sample when the heater
// switches and then stays flat (06:57:48Z 945.2 off, 06:57:59Z 955.7 on, then 955.75, 955.79, 955.88). It is not a decaying pulse.
//
// PURE and header-only (static inline): no executor types, no locks, no I/O, no allocation. Called once per executor or engine tick (1 s) per zone with the
// zone's RAW reading, whether the reading is valid, the zone's own relay edge in this tick (+1 closed, -1 opened, 0 none; the reading of the tick was taken
// before the command), the edge of every OTHER zone's relay in this tick, the tick length and the zone's fastest healthy rate. It never changes a reading, a
// duty, a guard or a state: the only output is the sticky `latched` flag (the advice).
//
// THE RULE. Around every own relay edge at time te the detector compares the mean of the reading before the edge (from 6 s before it, but not earlier than 6 s after
// the edge before it) with the mean after it (from te+6 to 14 s after it, or to the next own edge when that comes sooner; the late start lets a step that arrives up to 3 s after the edge and settles with a 3 s time constant finish first), minus the trend measured before the edge.
// Phase does not matter: the comparison follows the edge itself, not a clock. Each side needs two readings: an edge whose after-side lasts under about 8 s (the next own edge comes sooner) or whose before-side lasts under about 7 s is not evaluated: an on or off time under about 7 s loses both of its edges, between 7 and 8 s one of them (a duty under about 12 percent or over 88 percent in a 60 s window is blind), so the detector neither warns nor counts those edges: the detector is blind there and
// neither warns nor counts those edges (it never claims a fault it did not measure). Each side must also be FLAT (its spread at most half the step plus 0.5 C): a
// pulse or a spike inside a window is a bad wire, not this fault. A step counts as an own event when its size is at least the zone's limit tcn_dmin_c() and its sign
// is the edge's (closed: up, opened: down) or consistently the opposite. Three events of one sign inside 30 minutes latch the zone, provided stray jumps away
// from the edges are fewer than half of the events and no veto stands: moves of the same size at the edges of OTHER zones when no own edge is near (the reading follows
// another zone's heater, not this fault), three inside the window. Other zones' edges near an own edge do not disqualify it (the owner kiln's zones switch within
// seconds of each other).
//
// THE LIMIT tcn_dmin_c(): 3 C at least (the real steps are 2 to 27 C: median 1.9 at 06:00Z, 7 at 06:30Z, 4.5 at 07:30Z, 2.8 at 08:00Z; healthy zones at
// own edges are within 0.8 C including a 6 C/min climb) and four times the zone's fastest healthy RISE per 10 s (an edge is also judged against twice 10 s of the slope measured just before it: a kiln that answers its heater with a change of slope is not a step): the larger of the rate its configuration allows
// and the fastest it was MEASURED to rise smoothly. The measurement is BOUNDED three ways (review of the first version: a whole-firing maximum only rose, so one door opening
// or the fault's own tail blinded the detector for the rest of the firing): (a) it expires: maxima are kept in 6 buckets of 5 min and only the last 30 min count; (b) with a
// configured max ramp the measured rise counts at most 2 x that ramp; (c) nothing is learned while the heater is off, within TCN_TAIL_S after an own edge (the fault's own tail:
// a 3 s time constant plus 2 s latency), or for TCN_FALL_HOLD_S after a fall that normal cooling does not explain (a door opening, the fault's own falling step). A small kiln with a
// fast bare thermocouple and no max ramp set is covered by the measured rise (it climbs smoothly with its heater on).
//
// Known limit: a fault that starts while the heater is ON, with a slow transition (a step that takes several seconds to arrive, so that its own first climb is smooth), can be measured as a healthy rise
// before the first own edge after it: the limit is then raised and the zone is found only when that measurement expires, about 30 min later (shorter after an edge, a pause or a reset: see hold_t).
//
// Invalid readings (ok false), held readings and ride-through reset the sampling (history and pending edges, never the latch): a momentary drop or a resume
// after a power loss cannot make an event. The latch lasts for the firing; tcn_clear() at the next start clears it. An all-zero tcn_t is a valid empty state.
#ifndef TC_NOISE_DETECT_H
#define TC_NOISE_DETECT_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define TCN_D_MIN_C 3.0f     /* smallest qualifying step across an edge */
#define TCN_RATE_MULT 4.0f   /* the limit is at least this many times the zone's fastest healthy rise per 10 s */
#define TCN_N_EV 3u          /* events needed ... */
#define TCN_EV_N 8u          /* events kept per list (the stray dominance rule compares counts, so more than TCN_N_EV are kept) */
#define TCN_WIN_S 1800u      /* ... inside this many seconds */
#define TCN_QUIET_S 8.0f     /* a NEIGHBOUR's edge counts for the veto only when no other edge lies this close before or after it */
#define TCN_SETTLE_S 6.0f    /* the after-edge mean starts this long after the edge, the before-edge mean ends this long after the edge before it (the step is done within a sample or two) */
#define TCN_POST_TO_S 14.0f   /* an own edge is evaluated at the first tick this long after it, or at the next own edge if that comes sooner (but not sooner than TCN_MIN_AFTER_S) */
#define TCN_MIN_AFTER_S 8.0f /* an on or off time shorter than this is not evaluated: two readings after the settling time are needed */
#define TCN_RING_N 16u       /* readings kept: 16 s of 1 s ticks (the production tick is 1 s) */
#define TCN_SLOPE_S 7.0f     /* the measured-rise stretch */
#define TCN_BK_N 6u          /* measured-rise buckets ... */
#define TCN_BK_S 300.0f      /* ... of this many seconds: only the last TCN_BK_N x TCN_BK_S = 30 min of measurements count */
#define TCN_SLOPE_MULT 3.0f  /* an edge is judged against at least this many times 10 s of the slope measured just before it (a kiln that answers its heater with a change of slope) */
#define TCN_RISE_CAP_MULT 2.0f /* with a configured max ramp the measured rise counts at most this many times that ramp */
#define TCN_TAIL_S 11.0f     /* nothing is learned within this long after an own edge: a 3 s time constant (3 x 3 s) plus 2 s latency */
#define TCN_FALL_C_PER_S 0.3f /* a fall faster than this over the stretch is not normal cooling (a door opening, a fault step) ... */
#define TCN_FALL_HOLD_S 600.0f /* ... and nothing is learned for this long after it */

typedef struct {
    float t;
    float v;
} tcn_sample_t;

typedef struct {
    float te, pre_mean, pre_t, pre_slope, pre_range; /* the edge's time, the mean before it, the mean's time and the trend before it (C/s) */
    int8_t sign;                         /* +1 closed, -1 opened */
    bool active, ok;                     /* waiting for its after-edge mean; ok false = not quiet, dropped when due */
} tcn_pend_t;

typedef struct {
    tcn_sample_t ring[TCN_RING_N];
    tcn_pend_t pend_own, pend_peer;
    float    now;                    /* seconds since the sampling began (float: exact to 0.004 s at 10 h) */
    float    last_own_t, last_peer_t, last_stray_t; /* times of the last own edge, last peer edge, last stray jump; -1e9 when none */
    float    rise_bk[TCN_BK_N];      /* the fastest healthy RISE per second measured in each 5 min bucket (0 until measured); bucket e % TCN_BK_N holds epoch e */
    float    hold_t;                 /* the time the sampling was last reset (a pause, an invalid reading): nothing is learned from a stretch that began before hold_t + TCN_TAIL_S, the edge before the pause is unknown */
    float    last_fall_t;            /* time of the last fall that normal cooling does not explain (-1e9 none) */
    uint32_t bk_ep;                  /* the epoch (now / TCN_BK_S) the buckets were last rolled to */
    float    max_ratio;              /* the largest |step| / limit of an evaluated own edge so far (a statistic for the false-alarm runs) */
    uint32_t ev_pos[TCN_EV_N];       /* latest own events whose sign is the edge's, oldest first (seconds) */
    uint32_t ev_neg[TCN_EV_N];       /* latest own events whose sign is the opposite */
    uint32_t pev[TCN_N_EV];          /* latest peer-edge steps */
    uint32_t stray[TCN_EV_N];        /* latest stray jumps away from every edge */
    uint8_t  n_pos, n_neg, n_pev, n_stray;
    uint8_t  ring_n, ring_i;
    uint8_t  max_inside;             /* the most own events of one sign ever seen inside one window (a statistic) */
    bool     init;                   /* the times above hold their -1e9 start values */
    bool     seeded;                 /* tcn_seed was applied (once per firing) */
    bool     prev_on, prev_on_valid; /* the relay command of the last tick, for the edge */
    bool     latched;                /* sticky for the rest of the firing */
} tcn_t;

static inline void tcn_reset_samples(tcn_t *s)
{
    s->ring_n = s->ring_i = 0u;
    s->pend_own.active = s->pend_peer.active = false;
    s->last_own_t = s->last_peer_t = s->last_stray_t = s->now - 1.0e6f;
    s->hold_t = s->now;
    if (!s->init) s->last_fall_t = s->now - 1.0e6f; /* an unexplained fall is remembered across a dropout: the hold protects the learning */
    s->init = true;
}

/* The zone is not counted (inactive, faulted, run not RUNNING): sampling and the edge memory are forgotten; the latch stays (kept after the run until the next start). */
static inline void tcn_off(tcn_t *s)
{
    tcn_reset_samples(s);
    s->prev_on_valid = false;
}

/* The next firing: everything, the latch included. */
static inline void tcn_clear(tcn_t *s)
{
    s->now = 0.0f;
    for (uint8_t i = 0; i < TCN_BK_N; i++) s->rise_bk[i] = 0.0f;
    s->bk_ep = 0u;
    s->last_fall_t = -1.0e6f;
    s->seeded = false;
    s->max_ratio = 0.0f;
    s->n_pos = s->n_neg = s->n_pev = s->n_stray = 0u;
    s->max_inside = 0u;
    s->prev_on = false;
    s->latched = false;
    tcn_off(s);
}

/* The zone's own relay edge of this tick from its relay command: +1 closed, -1 opened, 0 none (the first tick after tcn_off has no previous state: no edge). */
static inline int8_t tcn_edge(tcn_t *s, bool relay_on)
{
    int8_t e = 0;
    if (s->prev_on_valid && relay_on != s->prev_on) e = relay_on ? (int8_t)1 : (int8_t)-1;
    s->prev_on = relay_on;
    s->prev_on_valid = true;
    return e;
}

/* The other zones' edge as one value (0 none, +1 closed, -1 opened, 2 both) from the per-zone edges of this tick; self is skipped. */
static inline int8_t tcn_peer_edge(const int8_t *edge, uint8_t n, uint8_t self)
{
    bool c = false, o = false;
    for (uint8_t i = 0; i < n; i++) {
        if (i == self) continue;
        if (edge[i] > 0) c = true;
        if (edge[i] < 0) o = true;
    }
    return (c && o) ? (int8_t)2 : (c ? (int8_t)1 : (o ? (int8_t)-1 : (int8_t)0));
}

/* Roll the rise buckets to the current epoch (the buckets between are cleared; more than TCN_BK_N epochs clear all). */
static inline void tcn_bk_roll(tcn_t *s)
{
    const uint32_t ep = (uint32_t)(s->now / TCN_BK_S);
    if (ep == s->bk_ep) return;
    uint32_t k = ep - s->bk_ep;
    if (k > TCN_BK_N) k = TCN_BK_N;
    for (uint32_t i = 1; i <= k; i++) s->rise_bk[(ep - k + i) % TCN_BK_N] = 0.0f;
    s->bk_ep = ep;
}

/* The fastest healthy rise measured in the last 30 min (C/s, 0 when none), unbounded. */
static inline float tcn_rise_recent(const tcn_t *s)
{
    float m = 0.0f;
    const uint32_t ep = (uint32_t)(s->now / TCN_BK_S);
    if (ep - s->bk_ep >= TCN_BK_N && ep != s->bk_ep) return 0.0f; /* not rolled yet but every bucket expired */
    for (uint8_t i = 0; i < TCN_BK_N; i++) if (s->rise_bk[i] > m) m = s->rise_bk[i];
    return m;
}

/* The measured rise as the limit may use it: at most TCN_RISE_CAP_MULT x the configured max ramp when there is one (rate_cap_c_per_s, 0 = unknown). */
static inline float tcn_rise_bounded(const tcn_t *s, float rate_cap_c_per_s)
{
    float m = tcn_rise_recent(s);
    if (isfinite(rate_cap_c_per_s) && rate_cap_c_per_s > 0.0f && m > TCN_RISE_CAP_MULT * rate_cap_c_per_s) m = TCN_RISE_CAP_MULT * rate_cap_c_per_s;
    return m;
}

/* Start the relay phase's detector from the rise the executor measured (once per firing). It lands in the current bucket, so it expires like any measurement. */
static inline void tcn_seed(tcn_t *s, float rise_c_per_s)
{
    if (s->seeded) return;
    s->seeded = true;
    tcn_bk_roll(s);
    if (isfinite(rise_c_per_s) && rise_c_per_s > s->rise_bk[s->bk_ep % TCN_BK_N]) s->rise_bk[s->bk_ep % TCN_BK_N] = rise_c_per_s;
}

/* The zone's limit (C): TCN_D_MIN_C at least, TCN_RATE_MULT x the faster of the configured rate (rate_cap_c_per_s, 0 = unknown) and the bounded measured healthy rise, per 10 s. */
static inline float tcn_dmin_c(const tcn_t *s, float rate_cap_c_per_s)
{
    float per_s = (isfinite(rate_cap_c_per_s) && rate_cap_c_per_s > 0.0f) ? rate_cap_c_per_s : 0.0f;
    const float m = tcn_rise_bounded(s, rate_cap_c_per_s);
    if (m > per_s) per_s = m;
    const float d = TCN_RATE_MULT * per_s * 10.0f;
    return d > TCN_D_MIN_C ? d : TCN_D_MIN_C;
}

static inline uint8_t tcn_push(uint32_t *ev, uint8_t n, uint8_t cap, uint32_t now_s)
{
    if (n == cap) {
        for (uint8_t i = 1; i < cap; i++) ev[i - 1] = ev[i];
        n--;
    }
    ev[n++] = now_s;
    return n;
}

static inline uint8_t tcn_inside(const uint32_t *ev, uint8_t n, uint32_t now_s)
{
    uint8_t k = 0u;
    for (uint8_t i = 0; i < n; i++) if (now_s - ev[i] <= TCN_WIN_S) k++;
    return k;
}

static inline const tcn_sample_t *tcn_at(const tcn_t *s, uint8_t back) /* back 0 = newest */
{
    return &s->ring[(uint8_t)((s->ring_i + TCN_RING_N - 1u - back) % TCN_RING_N)];
}

/* Mean (time and value) of the samples with t in [lo, hi]; false when there is none. */
static inline bool tcn_mean_r(const tcn_t *s, float lo, float hi, float *t_out, float *v_out, float *range_out)
{
    float st = 0.0f, sv = 0.0f, vmin = 0.0f, vmax = 0.0f;
    uint8_t n = 0u;
    for (uint8_t b = 0; b < s->ring_n; b++) {
        const tcn_sample_t *p = tcn_at(s, b);
        if (p->t >= lo && p->t <= hi) {
            if (n == 0u || p->v < vmin) vmin = p->v;
            if (n == 0u || p->v > vmax) vmax = p->v;
            st += p->t; sv += p->v; n++;
        }
    }
    if (n == 0u) return false;
    *t_out = st / (float)n;
    *v_out = sv / (float)n;
    if (range_out != NULL) *range_out = vmax - vmin;
    return true;
}

static inline bool tcn_mean(const tcn_t *s, float lo, float hi, float *t_out, float *v_out)
{
    return tcn_mean_r(s, lo, hi, t_out, v_out, NULL);
}

/* Whether the samples with t in [lo, hi] are enough for a mean to mean something: two readings (the production tick is 1 s; there is no slow-caller path). */
static inline bool tcn_enough(const tcn_t *s, float lo, float hi)
{
    uint8_t n = 0u;
    for (uint8_t b = 0; b < s->ring_n; b++) {
        const tcn_sample_t *p = tcn_at(s, b);
        if (p->t >= lo && p->t <= hi) n++;
    }
    return n >= 2u;
}

/* Arm the evaluation of an edge at the current tick: the before-edge mean covers [max(now-6, previous edge + settle), now]; it needs enough readings (an on or off time under about TCN_MIN_AFTER_S has none). */
static inline void tcn_arm(tcn_t *s, tcn_pend_t *p, int8_t sign, float prev_edge_t, float quiet_s)
{
    float t0, v0, t1, v1;
    p->active = false;
    float lo = s->now - 6.0f;
    if (prev_edge_t + TCN_SETTLE_S > lo) lo = prev_edge_t + TCN_SETTLE_S;
    if (!tcn_enough(s, lo, s->now)) return;
    if (!tcn_mean_r(s, lo, s->now, &p->pre_t, &p->pre_mean, &p->pre_range)) return;
    p->te = s->now;
    p->sign = sign;
    p->ok = s->now - prev_edge_t > quiet_s;
    p->pre_slope = 0.0f;
    if (tcn_mean(s, s->now - 8.0f, s->now - 5.0f, &t0, &v0) && tcn_mean(s, s->now - 2.0f, s->now, &t1, &v1) && t1 - t0 >= 3.0f && t0 > prev_edge_t + TCN_SETTLE_S) p->pre_slope = (v1 - v0) / (t1 - t0);
    p->active = true;
}

/* The after-edge mean covers [te + settle, now] (now is before this tick's own command, so a following edge at this very tick does not disturb it) and is judged against the before-edge mean. */
static inline void tcn_eval(tcn_t *s, int k, float lim)
{
    tcn_pend_t *p = k == 0 ? &s->pend_own : &s->pend_peer;
    p->active = false;
    float tp, vp, post_range;
    if (!p->ok || !tcn_enough(s, p->te + TCN_SETTLE_S, s->now) || !tcn_mean_r(s, p->te + TCN_SETTLE_S, s->now, &tp, &vp, &post_range)) return;
    const float step = vp - p->pre_mean - p->pre_slope * (tp - p->pre_t);
    const float mag = fabsf(step);
    /* the limit of THIS edge: the zone's limit, and at least TCN_SLOPE_MULT x 10 s of the slope measured just before the edge. A kiln whose reading answers its heater with a change of slope (a fast small kiln,
     * a thermocouple close to the element) shows a "step" of about that change times the settling time at every edge; a bad thermocouple's two-level offset does not depend on the slope. Local to the edge: it
     * learns nothing, so a door opening or the fault's own tail cannot inflate it for later edges. */
    const float lim_edge = fmaxf(lim, TCN_SLOPE_MULT * 10.0f * fabsf(p->pre_slope));
    /* a two-level offset is FLAT on both sides of the edge; a pulse or a spike inside either window (a bad wire) is not this fault */
    if (p->pre_range > 0.5f * mag + 0.5f || post_range > 0.5f * mag + 0.5f) return;
    if (k == 0) {
        const float ratio = mag / lim_edge;
        if (ratio > s->max_ratio) s->max_ratio = ratio;
        if (mag >= lim_edge) {
            if ((step > 0.0f) == (p->sign > 0)) s->n_pos = tcn_push(s->ev_pos, s->n_pos, TCN_EV_N, (uint32_t)p->te);
            else s->n_neg = tcn_push(s->ev_neg, s->n_neg, TCN_EV_N, (uint32_t)p->te);
            const uint32_t t_s = (uint32_t)s->now;
            const uint8_t a = tcn_inside(s->ev_pos, s->n_pos, t_s), b = tcn_inside(s->ev_neg, s->n_neg, t_s);
            const uint8_t own = a > b ? a : b;
            if (own > s->max_inside) s->max_inside = own;
            if (own >= TCN_N_EV && tcn_inside(s->pev, s->n_pev, t_s) < TCN_N_EV && 2u * tcn_inside(s->stray, s->n_stray, t_s) <= own) s->latched = true;
        }
    } else if (mag >= lim_edge) {
        s->n_pev = tcn_push(s->pev, s->n_pev, TCN_N_EV, (uint32_t)p->te); /* the reading moves with another zone's heater alone: the veto count */
    }
}

/* One call per tick. Returns the latch. ok false (invalid, held, ride-through) resets the sampling. */
static inline bool tcn_tick(tcn_t *s, float reading_c, bool ok, int8_t own_edge, int8_t peer_edge, float dt_s, float rate_cap_c_per_s)
{
    if (!ok || !isfinite(reading_c) || !isfinite(dt_s) || dt_s <= 0.0f) {
        tcn_reset_samples(s);
        return s->latched;
    }
    if (!s->init) tcn_reset_samples(s);
    s->now += dt_s;
    tcn_bk_roll(s);
    const float lim = tcn_dmin_c(s, rate_cap_c_per_s);
    /* a stray jump: the reading left the mean of the previous 6 s by the limit with no edge of any zone in the 12 s before */
    {
        float tm, vm;
        if (s->ring_n > 0u && tcn_mean(s, s->now - 12.0f, s->now - 0.5f, &tm, &vm) && own_edge == 0 && peer_edge == 0 && s->now - s->last_own_t > 12.0f && s->now - s->last_peer_t > 12.0f
            && fabsf(reading_c - vm) >= lim && s->now - s->last_stray_t > 6.0f) {
            s->last_stray_t = s->now;
            s->n_stray = tcn_push(s->stray, s->n_stray, TCN_EV_N, (uint32_t)s->now);
        }
    }
    s->ring[s->ring_i] = (tcn_sample_t){s->now, reading_c};
    s->ring_i = (uint8_t)((s->ring_i + 1u) % TCN_RING_N);
    if (s->ring_n < TCN_RING_N) s->ring_n++;
    /* the measured healthy rise: a smooth climb over at least TCN_SLOPE_S and three samples. Smooth = no single step larger than 0.6 of the whole climb (a spike or a two-level step is one big
     * step). A rise counts only with the heater on (and not at the tick of an own edge: its command is the new one, the readings of the stretch were taken under the old one), no own edge in the stretch or the TCN_TAIL_S before it (the fault's own tail), and no unexplained fall in the last TCN_FALL_HOLD_S. A fall faster
     * than normal cooling (a door opening, the fault's own falling step) starts that hold; falls never raise the limit. */
    if (s->ring_n >= 3u) {
        const tcn_sample_t *old = NULL;
        float max_step = 0.0f;
        for (uint8_t b = 1; b < s->ring_n; b++) {
            const tcn_sample_t *p = tcn_at(s, b);
            const tcn_sample_t *q = tcn_at(s, (uint8_t)(b - 1u));
            if (s->now - p->t > 30.0f) break;
            const float st = fabsf(q->v - p->v);
            if (st > max_step) max_step = st;
            if (b >= 2u && s->now - p->t >= TCN_SLOPE_S - 0.5f) { old = p; break; }
        }
        if (old != NULL) {
            const float net = reading_c - old->v;
            const float span = s->now - old->t;
            if (net < -TCN_FALL_C_PER_S * span) s->last_fall_t = s->now;
            if (net > 0.0f && max_step <= 0.6f * net && own_edge == 0 && s->prev_on_valid && s->prev_on && s->last_own_t < old->t - TCN_TAIL_S && s->hold_t < old->t - TCN_TAIL_S && s->now - s->last_fall_t > TCN_FALL_HOLD_S) {
                const float r = net / span;
                float *bk = &s->rise_bk[s->bk_ep % TCN_BK_N];
                if (r > *bk) *bk = r;
            }
        }
    }
    /* evaluate the edges that are due */
    if (s->pend_own.active && s->now - s->pend_own.te >= TCN_POST_TO_S) tcn_eval(s, 0, lim);
    if (s->pend_peer.active && s->now - s->pend_peer.te >= TCN_POST_TO_S) tcn_eval(s, 1, lim);
    /* edges. An own edge arriving before the previous one was due ends that one's after-window right here, provided it had TCN_MIN_AFTER_S. Other zones' edges close to an own edge do NOT disqualify
     * it: the owner kiln's three zones switch within seconds of each other, so nearly every own edge has a neighbour edge; the veto (a neighbour's edge standing alone) is what separates "follows the
     * neighbour's heater" from "follows its own". */
    if (own_edge != 0) {
        if (s->pend_own.active) {
            if (s->now - s->pend_own.te >= TCN_MIN_AFTER_S) tcn_eval(s, 0, lim); else s->pend_own.active = false; /* an on or off time under TCN_MIN_AFTER_S is not evaluated */
        }
        if (s->pend_peer.active) s->pend_peer.active = false;
        const float prev = s->last_own_t;
        s->last_own_t = s->now;
        tcn_arm(s, &s->pend_own, own_edge > 0 ? (int8_t)1 : (int8_t)-1, prev, 0.0f);
    }
    if (peer_edge != 0) {
        /* a neighbour's edge counts for the veto only when it stands alone: no own edge and no other neighbour edge within 8 s either side */
        if (s->pend_peer.active) s->pend_peer.active = false;
        const float prev = s->last_own_t > s->last_peer_t ? s->last_own_t : s->last_peer_t;
        s->last_peer_t = s->now;
        if (own_edge == 0) tcn_arm(s, &s->pend_peer, peer_edge > 0 ? (int8_t)1 : (int8_t)-1, prev, TCN_QUIET_S);
    }
    return s->latched;
}

#endif
