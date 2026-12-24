#ifndef RUN_ENERGY_H
#define RUN_ENERGY_H

/* cost-e1 (ROADMAP row COST): the energy one run (a profile firing or an executor autotune run) used, in 15 minute buckets relative to
 * the run start, so a later package can serve it and the browser can price it against a time-of-use rate schedule.
 *
 * Source rule, once per second per run_energy_tick():
 *   MEASURED  the Pico's Frame E energy counter is valid (link up, frame fresh, finite, >= 0) AND its 120 s average power is finite:
 *             add the counter's increase since the previous tick. A decrease (the Pico rebooted: the counter restarts at 0), or an
 *             increase larger than a physical bound (RUN_ENERGY_JUMP_FACTOR x whole-kiln nameplate x real dt + RUN_ENERGY_JUMP_CONST_WH,
 *             or RUN_ENERGY_JUMP_UNKNOWN_W when no nameplate is known) is not trusted: the counter is re-baselined to its new value and the
 *             ESTIMATE is added for that tick instead (flag RUN_ENERGY_FLAG_REBASED).
 *   ESTIMATED otherwise (counter invalid, power NaN, no baseline yet): sum over zones of nameplate W x duty x dt. dt is the real time since
 *             the previous tick, bounded at RUN_ENERGY_EST_MAX_DT_S, so a stalled task never invents energy.
 *   A missed tick in measured mode loses nothing: the counter delta covers the gap and is spread over the buckets the gap spans.
 *
 * Nothing here is persisted: a firing is not resumed across a reboot (run_state.h). State is in PSRAM. The accounting is frozen at run
 * end and kept readable until the next run starts. A pause keeps integrating. Energy after 48 h (past the last bucket) is added to the
 * total and to overflow_wh and flagged; it is NOT put into any bucket. A bucket saturates at 65535 Wh (flag), never wraps.
 *
 * Host-testable: no ESP headers beyond the critical-section macros; every input is a plain argument of run_energy_tick(). */

#include <stdbool.h>
#include <stdint.h>

#define RUN_ENERGY_BUCKETS 192u        /* 192 x 15 min = 48 h */
#define RUN_ENERGY_BUCKET_S 900u
#define RUN_ENERGY_MAX_ZONES 8u
#define RUN_ENERGY_EST_MAX_DT_S 10u
#define RUN_ENERGY_JUMP_FACTOR 1.5
#define RUN_ENERGY_JUMP_CONST_WH 1.0
#define RUN_ENERGY_JUMP_UNKNOWN_W 100000.0 /* bound power when the whole-kiln nameplate is unknown */

#define RUN_ENERGY_FLAG_NAMEPLATE_MISSING 0x0001u /* an estimated tick had a zone with duty > 0 and no nameplate watts: it counted 0 */
#define RUN_ENERGY_FLAG_OVERFLOW_48H      0x0002u /* energy after the last bucket: in total_wh and overflow_wh only */
#define RUN_ENERGY_FLAG_BUCKET_SATURATED  0x0004u /* some bucket reached 65535 Wh and stopped counting in that bucket (total still counts) */
#define RUN_ENERGY_FLAG_REBASED           0x0008u /* the Pico counter went backwards or jumped past the bound at least once this run */

typedef struct {
    bool     run_active;               /* the executor is RUNNING or PAUSED (a profile firing or an autotune run) */
    uint64_t run_key;                  /* changes at every run start: profile_executor_run_key() */
    uint32_t now_ms;                   /* monotonic milliseconds (wraps; only differences are used) */
    uint32_t now_utc;                  /* UTC epoch seconds, 0 when unknown */
    bool     pico_valid;               /* safety_link_get_power_energy() *out_valid */
    double   pico_wh;                  /* that counter, Wh since the Pico booted */
    float    pico_power_w;             /* Pico 120 s average total power, NaN when not valid */
    uint8_t  zone_count;               /* entries in the two arrays below, <= RUN_ENERGY_MAX_ZONES */
    const float *zone_duty;            /* per zone duty 0..1; 0 for a zone not in this run */
    const float *zone_nameplate_w;     /* per zone nameplate watts, 0 = unknown (the caller applies the equal-share rule) */
    float    nameplate_total_w;        /* whole-kiln nameplate, 0 = unknown; only the jump bound uses it */
} run_energy_in_t;

typedef struct {
    uint8_t  valid;                    /* a run has started since boot */
    uint8_t  active;                   /* the run is still being accounted (false = frozen, finished) */
    uint16_t flags;                    /* RUN_ENERGY_FLAG_* */
    uint32_t run_start_epoch;          /* UTC of the run start, 0 = unknown */
    uint32_t elapsed_s;                /* accounted wall seconds since the run start (pauses included) */
    uint32_t total_wh;                 /* all energy of the run, rounded to Wh */
    uint32_t overflow_wh;              /* the part of total_wh that fell after 48 h and is in no bucket */
    uint32_t measured_s;               /* seconds integrated from the Pico counter */
    uint32_t estimated_s;              /* seconds integrated from nameplate x duty */
    uint16_t buckets[RUN_ENERGY_BUCKETS]; /* Wh per 15 min, relative to the run start */
} run_energy_snapshot_t;                /* 416 bytes: keep it off small stacks, pass a PSRAM scratch */

/* Forget everything (boot, tests). */
void run_energy_init(void);

/* Once per second from one task (the telemetry task). Short critical section, no allocation, no other lock. */
void run_energy_tick(const run_energy_in_t *in);

/* Copies the state into *out (caller-provided: nothing large lives on the caller's stack). Returns snapshot.valid. */
bool run_energy_get_snapshot(run_energy_snapshot_t *out);

#endif /* RUN_ENERGY_H */
