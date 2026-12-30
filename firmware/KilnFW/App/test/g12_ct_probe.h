// g12_ct_probe.h -- g12study: a SHADOW detector for "heat is commanded, no current flows" (dead element, open zone relay, open main
// contactor), fed by a model of the per-zone current transformer (CT) the production guard 3 already consumes. MEASUREMENT ONLY: nothing here is
// production code; the detector mirrors the accumulation rule profile_executor.c guard3_ct_apply() already runs for the CT plausibility latch
// (g3_on_a / g3_noi_s: relay-on time with a fresh link and the current below the threshold accumulates across pulses; stale and relay-off ticks
// neither count nor reset; current at or above the threshold while on resets), with the expiry replaced by the N under test.
//
// CT model (one value per second): the element draws CT_G12_ON_A x elem_frac while the zone's relay is physically on and the main contactor (K4)
// is closed; the CT envelope rises with a time constant of 0.9 s (the production 2 s settle is 90 %+) and falls with 7 s (the 5-10 s range of the
// task); 0.25 A sigma noise; the link delivers a stale (held) value in bursts of 1-4 s on 4 % of the seconds. Detector, per zone and per variant N:
//   usable second = relay commanded on for >= 3 s in a row (CTN_SETTLE_S 2 s + 1 s margin), link fresh, K4 closed for >= holdoff seconds;
//   current >= threshold on a usable second: latch (on_a) set and the accumulator cleared; current below: the accumulator gains a second;
//   fire when the accumulator reaches N AND the latch was set earlier this run (the same plausibility veto guard 3 uses: a CT that never showed
//   on-current is not trusted to say "no current").
#ifndef G12_CT_PROBE_H
#define G12_CT_PROBE_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define G12_NZ 3
#define G12_NVAR 7
#define CT_G12_ON_A 14.0f
static const float k_g12_win[G12_NVAR] = {5.0f, 10.0f, 15.0f, 20.0f, 30.0f, 45.0f, 60.0f};

static float g12_elem_frac[G12_NZ] = {1.0f, 1.0f, 1.0f}; /* e3q: set to 0 by the element kill of sim_autotune_m1.c (the tube study keeps its own per-run elem_frac) */
typedef struct {
    /* model */
    uint32_t rng;
    float env[G12_NZ];       /* true CT envelope, A */
    float held[G12_NZ];      /* what the link last delivered */
    int stale_left[G12_NZ];
    float rise_tau_s, fall_tau_s, noise_a, stale_p;
    bool k4_closed;
    float k4_closed_s;       /* seconds since K4 closed (0 while open) */
    /* detector */
    float thr_a, holdoff_s;
    bool k4_blind;           /* true: the detector does NOT know K4's state (it assumes closed); the CT model still sees the real contactor */
    float on_run_s[G12_NZ];  /* seconds the relay has been commanded on in a row */
    float on_a[G12_NZ];      /* highest usable current seen with the relay on */
    float noi_s[G12_NZ];     /* cumulative usable on-seconds below the threshold since the last on-current */
    bool fired[G12_NVAR][G12_NZ];
    double fire_t[G12_NVAR][G12_NZ];
    float fire_cur[G12_NVAR][G12_NZ];
    long usable_s[G12_NZ];
} g12_ct_t;

static inline float g12_rnd(g12_ct_t *c) /* uniform 0..1 */
{
    c->rng = c->rng * 1664525u + 1013904223u;
    return (float)((c->rng >> 8) & 0xFFFFFF) / 16777216.0f;
}
static inline float g12_gauss(g12_ct_t *c)
{
    float s = 0.0f;
    for (int i = 0; i < 6; i++) s += g12_rnd(c);
    return (s - 3.0f) * 1.4142f; /* sum of 6 uniforms: var 0.5 -> x sqrt(2) = unit variance */
}
static inline void g12_ct_init(g12_ct_t *c, uint32_t seed, float thr_a, float holdoff_s)
{
    memset(c, 0, sizeof(*c));
    c->rng = seed * 2654435761u + 12345u;
    c->rise_tau_s = 0.9f, c->fall_tau_s = 7.0f, c->noise_a = 0.25f, c->stale_p = 0.04f;
    c->thr_a = thr_a, c->holdoff_s = holdoff_s;
    for (int v = 0; v < G12_NVAR; v++) for (int z = 0; z < G12_NZ; z++) c->fire_t[v][z] = -1.0;
}
/* One second. relay_on = the zone's relay physically on; elem_frac = 1 healthy, 0 dead / open; k4_cmd = K4 commanded closed (energised). */
static inline void g12_ct_step(g12_ct_t *c, double t_s, int nz, const bool relay_on[G12_NZ], const float elem_frac[G12_NZ], bool k4_cmd)
{
    if (k4_cmd) { c->k4_closed = true, c->k4_closed_s += 1.0f; } else { c->k4_closed = false, c->k4_closed_s = 0.0f; }
    for (int z = 0; z < nz; z++) {
        const float target = (relay_on[z] && c->k4_closed) ? CT_G12_ON_A * elem_frac[z] : 0.0f;
        const float tau = target > c->env[z] ? c->rise_tau_s : c->fall_tau_s;
        c->env[z] += (target - c->env[z]) * (1.0f - expf(-1.0f / tau));
        float meas = c->env[z] + c->noise_a * g12_gauss(c);
        if (meas < 0.0f) meas = 0.0f;
        bool stale = false;
        if (c->stale_left[z] > 0) { c->stale_left[z]--, stale = true; }
        else if (g12_rnd(c) < c->stale_p) { c->stale_left[z] = (int)(g12_rnd(c) * 4.0f), stale = true; } /* 1-4 s burst */
        if (!stale) c->held[z] = meas;
        /* detector */
        if (relay_on[z]) c->on_run_s[z] += 1.0f; else c->on_run_s[z] = 0.0f;
        const bool usable = !stale && relay_on[z] && c->on_run_s[z] >= 3.0f && (c->k4_blind || (c->k4_closed && c->k4_closed_s >= c->holdoff_s));
        if (!usable) continue;
        c->usable_s[z]++;
        if (c->held[z] >= c->thr_a) {
            if (c->held[z] > c->on_a[z]) c->on_a[z] = c->held[z];
            c->noi_s[z] = 0.0f;
        } else {
            c->noi_s[z] += 1.0f;
            const bool latched = c->on_a[z] >= c->thr_a;
            for (int v = 0; v < G12_NVAR; v++)
                if (!c->fired[v][z] && latched && c->noi_s[z] >= k_g12_win[v]) { c->fired[v][z] = true, c->fire_t[v][z] = t_s, c->fire_cur[v][z] = c->held[z]; }
        }
    }
}
#endif
