#ifndef RUN_ENERGY_H
#define RUN_ENERGY_H

/* cost-e1 (ROADMAP row COST): the energy one run (a profile firing or an autotune session) used, in 15 minute buckets relative to
 * the run start, so a later package can serve it and the browser can price it against a time-of-use rate schedule.
 *
 * Source rule, once per second per run_energy_tick():
 *   MEASURED  only when in.measured_trusted (the caller proved the Pico's current measurement is calibrated, mains voltage is configured and
 *             every zone with a heater relay has a current sensor), the Pico's Frame E energy counter is valid (link up, frame fresh, finite,
 *             >= 0) AND its 120 s average power is finite: add the counter's increase since the previous tick. A decrease (the Pico rebooted:
 *             the counter restarts at 0), or an increase larger than a physical bound (RUN_ENERGY_JUMP_FACTOR x whole-kiln nameplate x dt +
 *             RUN_ENERGY_JUMP_CONST_WH, or RUN_ENERGY_JUMP_UNKNOWN_W when no nameplate is known) is not trusted: the counter is re-baselined to
 *             its new value and the ESTIMATE is added for that tick instead (flag RUN_ENERGY_FLAG_REBASED). The bound's dt is the real time
 *             since the counter value last CHANGED on a tick (the Pico sends Frame E every 2 s against a 1 s tick, so a legitimate step is
 *             about 2 s of energy; one or two dropped frames make it 4 to 6 s), never below RUN_ENERGY_JUMP_MIN_DT_MS = SAFETY_LINK_POWER_FRESH_MS.
 *   PLAUSIBILITY NET (HIGH-1)  The Pico's counter integrates a 120 s MOVING AVERAGE of power (current_sense.c: p_avg_w = V x the mean of the amps that really flowed over about
 *             CS_POWER_WINDOW_S = 120 s (PICOPWR; older Pico images: V x i_conducting x conduction_fraction, which under-reads a cycling heater), then energy_wh += that average x period), so it lags each heater burst by up to
 *             120 s and, at a cold start, ramps up over the first window. The net therefore never compares the counter with an instant estimate:
 *             it keeps a per-second ring of the estimated power (RUN_ENERGY_PICO_AVG_S = 120 entries, the same length and the same rule as the
 *             Pico since PICOPWR: the sum over the ring divided by the FULL 120 s while it fills, so a restarted Pico ramps up from zero and so does the ring,
 *             which is restarted when a counter decrease shows the Pico restarted) and compares the counter increase with the estimate passed through
 *             that same moving average. The ring follows idle seconds too, fed with the same relay-shadow estimate (L1: a manual relay test or a zone
 *             sweep draws real current that the Pico's window keeps averaging; nothing is ACCUMULATED while idle), so a run that starts while
 *             the Pico's window still holds earlier activity stays consistent. What remains: up to about 60 s x power of whatever ran just before a
 *             run start is inside the Pico's average at the start and is credited to the new run (about 180 Wh at 10.8 kW). L2: the last valid
 *             counter value is kept across outages and run starts; a later valid value below it means the Pico restarted (its window is empty), so
 *             the ring is reset and a fresh baseline is taken. After an ESP restart with the Pico window full the ring starts empty (measured
 *             above estimate: at most a MEASURED_HIGH flag, never a switch). Over the comparison window (the last
 *             RUN_ENERGY_NET_WINDOW_S seconds of valid measured ticks; it must span at least RUN_ENERGY_NET_FULL_SPAN_S so it holds data on both
 *             sides, and it is emptied by a link outage, an untrusted or rebased tick, a gap over RUN_ENERGY_EST_MAX_DT_S and a run start) the net
 *             enters low mode when the averaged estimate is >= RUN_ENERGY_NET_MIN_EST_WH (20 Wh) and measured is below RUN_ENERGY_NET_LOW_FRAC
 *             (10 percent) of it, and leaves it when, over a full window with the averaged estimate >= 20 Wh, measured is >=
 *             RUN_ENERGY_NET_RECOVER_FRAC (30 percent) of it. Where the averaged estimate stays under 20 Wh nothing changes. M1: the net is only
 *             for a sensor that has gone dead. Between 10 percent and 100 percent of the estimate (and above) the measurement is ALWAYS kept, so a
 *             nameplate too high by a factor up to 10 (true/nameplate down to 0.10 over a window) never replaces a measurement. The one case that
 *             still switches is a nameplate more than 10 times too high together with a working sensor (indistinguishable from a dead sensor).
 *             Measured above RUN_ENERGY_NET_HIGH_FRAC of the estimate only sets RUN_ENERGY_FLAG_MEASURED_HIGH (information).
 *             Operator text for the flags (for the dashboard packages): MEASURED_LOW = "the current sensors read almost nothing while the heaters
 *             were on: check the current sensors, or the kiln power setting"; MEASURED_HIGH = "measured energy is well above the kiln power
 *             setting: check the kiln power setting". In low mode the energy added per tick is the AVERAGED estimate (the series that continues the measured one), so at a
 *             switch in either direction nothing is counted twice and nothing is skipped. The energy still "inside" the Pico's average when the run
 *             ends (about 60 s x the end power, at most about 0.3 percent of a firing) is never counted; so is the tail after a link outage or an
 *             untrusted period (those ticks use the instant estimate, and a later fresh baseline can pick up to the same amount a second time).
 *   ESTIMATED otherwise (counter invalid, power NaN, not trusted, no baseline yet, net switched): sum over zones of nameplate W x the fraction of
 *             the tick that zone's heater relay(s) were commanded on (the caller samples the relay state it actually wrote, zero while heat
 *             is blocked) x dt. dt is the real time since the previous tick, bounded at RUN_ENERGY_EST_MAX_DT_S, so a stalled task never
 *             invents energy.
 *   A missed tick in measured mode loses nothing: the counter delta covers the gap and is spread over the buckets the gap spans.
 *
 * Run identity (M2): run_active / run_key come from the executor run OR an autotune session, so the all-zones relay phase (executor IDLE after
 * the hand-over, same run key) is part of the run that began with the session. A new key, or a restart after an inactive tick, is a new run.
 *
 * Nothing here is persisted: a firing is not resumed across a reboot (run_state.h). State is in PSRAM. The accounting is frozen at run
 * end and kept readable until the next run starts. A pause keeps integrating. Energy after 48 h (past the last bucket) is added to the
 * total and flagged; it is NOT put into any bucket. A bucket saturates at 65535 Wh (flag), never wraps. In every snapshot
 * sum(buckets) + overflow_wh == total_wh exactly (the buckets are rounded from the running total, so the rounding remainder rides on to the
 * next bucket); overflow_wh therefore also holds any energy a saturated bucket could not take.
 * L3: run_start_epoch is the UTC at the first tick and is not corrected if the wall clock steps afterwards (a later NTP sync); elapsed_s is
 * the monotonic run time and is never affected.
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
#define RUN_ENERGY_JUMP_MIN_DT_MS 6500u    /* floor of the bound's dt: SAFETY_LINK_POWER_FRESH_MS (the feed asserts they match) */
#define RUN_ENERGY_PICO_AVG_S 120u         /* mirrors CS_POWER_WINDOW_S in SaftyFW/src/current_sense.c (file-local there; Frame E carries it as power_window_s) */
#define RUN_ENERGY_NET_WINDOW_S RUN_ENERGY_PICO_AVG_S /* plausibility net: comparison window (one Pico averaging window) */
#define RUN_ENERGY_NET_FULL_SPAN_S 110u    /* the window counts as full when its entries span at least this much (1 s ticks: at most 119 s) */
#define RUN_ENERGY_NET_MIN_EST_WH 20.0     /* the net needs at least this much estimated energy in the window */
#define RUN_ENERGY_NET_LOW_FRAC 0.10       /* measured below this fraction of the estimate (a dead sensor): switch to the estimate */
#define RUN_ENERGY_NET_RECOVER_FRAC 0.30   /* measured at or above this fraction over a full window: back to measured */
#define RUN_ENERGY_BELOW_SET_FRAC 0.70     /* MEASURED_BELOW_NAMEPLATE sets below this fraction of the estimate */
#define RUN_ENERGY_BELOW_CLEAR_FRAC 0.75   /* ... and clears above this one */
#define RUN_ENERGY_BELOW_MIN_EST_WH 20.0   /* ... evaluated only once the estimate for the measured seconds reaches this */
#define RUN_ENERGY_NET_HIGH_FRAC 1.50      /* measured above this fraction of the estimate: information flag only */

#define RUN_ENERGY_FLAG_NAMEPLATE_MISSING 0x0001u /* an estimated tick had a zone with duty > 0 and no nameplate watts: it counted 0 */
#define RUN_ENERGY_FLAG_OVERFLOW_48H      0x0002u /* energy after the last bucket: in total_wh and overflow_wh only */
#define RUN_ENERGY_FLAG_BUCKET_SATURATED  0x0004u /* some bucket reached 65535 Wh and stopped counting in that bucket (total still counts) */
#define RUN_ENERGY_FLAG_REBASED           0x0008u /* the Pico counter went backwards or jumped past the bound at least once this run */
#define RUN_ENERGY_FLAG_MEASURED_LOW      0x0010u /* measured was implausibly low against the estimate: the estimate was used (until measured recovered) */
#define RUN_ENERGY_FLAG_MEASURED_HIGH     0x0020u /* measured exceeded 150 percent of the nameplate estimate at least once (information only) */
#define RUN_ENERGY_FLAG_MEASURED_BELOW_NAMEPLATE 0x0080u /* information only, a state (set and cleared): over the run so far the measured energy is below 70 percent of the nameplate estimate for the same seconds (cleared above 75 percent; needs a known nameplate and 20 Wh of estimate); changes no number and no mode */
#define RUN_ENERGY_FLAG_MEASURED_UNTRUSTED 0x0040u /* the Pico counter was valid but not trusted (current sensing not calibrated on every heating zone): estimate used */

typedef struct {
    bool     run_active;               /* the executor is RUNNING or PAUSED, or an autotune session is active (including its relay phase) */
    uint64_t run_key;                  /* changes at every run start: profile_executor_run_key() */
    uint32_t now_ms;                   /* monotonic milliseconds (wraps; only differences are used) */
    uint32_t now_utc;                  /* UTC epoch seconds, 0 when unknown */
    bool     pico_valid;               /* the counter is valid (link up, frame fresh) */
    double   pico_wh;                  /* that counter, Wh since the Pico booted */
    float    pico_power_w;             /* Pico 120 s average total power, NaN when not valid */
    bool     measured_trusted;         /* calibrated + mains voltage configured + every heater-relay zone has a current sensor (run_energy_feed.c) */
    uint8_t  zone_count;               /* entries in the two arrays below, <= RUN_ENERGY_MAX_ZONES */
    const float *zone_on;              /* per zone fraction 0..1 of the heater relay(s) sampled ON this tick, 0 while heat is blocked; idle ticks too (L1: feeds the ring only) */
    const float *zone_nameplate_w;     /* per zone nameplate watts, 0 = unknown (the caller applies the equal-share rule) */
    float    nameplate_total_w;        /* whole-kiln nameplate, 0 = unknown; only the jump bound uses it */
} run_energy_in_t;

typedef struct {
    uint8_t  valid;                    /* a run has started since boot */
    uint8_t  active;                   /* the run is still being accounted (false = frozen, finished) */
    uint16_t flags;                    /* RUN_ENERGY_FLAG_* */
    uint32_t run_start_epoch;          /* UTC of the run start, 0 = unknown */
    uint32_t elapsed_s;                /* accounted wall seconds since the run start (pauses included) */
    uint32_t ended_ago_s;              /* cost-e2: seconds from the run end to the last idle tick (at most about 1 s old), 0 while active */
    uint32_t total_wh;                 /* all energy of the run, rounded to Wh */
    uint32_t overflow_wh;              /* total_wh minus the buckets: energy after 48 h or beyond a saturated bucket */
    uint32_t measured_s;               /* seconds integrated from the Pico counter */
    uint32_t estimated_s;              /* seconds integrated from nameplate x relay state */
    uint16_t buckets[RUN_ENERGY_BUCKETS]; /* Wh per 15 min, relative to the run start */
} run_energy_snapshot_t;                /* 420 bytes: keep it off small stacks (PSRAM); run_energy_get_snapshot() also needs a 768 byte scratch */

/* ---- pure rules the feed uses (host-tested here; the feed only gathers their inputs) ---- */

/* One run = an executor run (RUNNING/PAUSED) OR an autotune session. The all-zones relay phase runs with the executor IDLE after the hand-over and the
 * engine active, so it must stay part of the run. */
bool run_energy_run_active(bool executor_running_or_paused, bool autotune_active);

/* H2a, configuration half: true only when current sensing is installed, the CT topology is not summed (a summed single supply sensor is not trusted:
 * the Pico's per-channel power is not defined for it, and where the configuration cannot tell, measured mode is not used), at least one zone has a
 * heater relay, and EVERY zone with a heater relay (relay_mask != 0) maps at least one CT channel (ct_mask & 7) whose k_ct (k_ct[3], V per A) is
 * commissioned (> 0) on every mapped channel. */
bool run_energy_sensing_covers_heaters(uint8_t zone_count, const uint8_t *relay_mask, const uint8_t *ct_mask, const float k_ct[3],
                                       bool installed, bool summed);

/* H2a: measured mode is trusted only when the Pico counter is valid AND the Pico reports its current measurement calibrated AND mains voltage
 * configured AND the configuration half (run_energy_sensing_covers_heaters) holds. */
bool run_energy_measured_trusted(bool counter_valid, bool pico_calibrated, bool pico_mains_configured, bool config_sensing_ok);

/* M1: per zone, the fraction (0..1) of its heater relay(s) (relay_mask bit N-1 = relay N, bits 0..3) that the relay shadow shows ON. All zero when
 * heat_ok is false (the safety side blocks relays: E-stop, trip, link loss; or K4 / heat enable not granted); zero for a zone with heat_blocked[z]. */
void run_energy_zone_on_fractions(uint8_t zone_count, const uint8_t *relay_mask, uint8_t relay_shadow, bool heat_ok, const bool *heat_blocked,
                                  float *out);

/* ---- feed gathering, host-tested (MEDIUM-1: the order of the nameplate refresh and the link read decides the first tick's trust) ---- */

#define RUN_ENERGY_NAMEPLATE_REFRESH_S 30u

typedef struct {
    bool   valid;             /* the counter is valid (link up, fresh frame, finite, non-negative) */
    double energy_wh;
    float  power_total_w;
    bool   calibrated;        /* Frame E flag CALIBRATED */
    bool   mains_configured;  /* Frame E flag MAINS_VOLTAGE_CONFIGURED */
} run_energy_counter_t;

typedef bool (*run_energy_refresh_fn)(void *ctx);                           /* re-reads the nameplates and the sensing configuration; returns the configuration half of the trust rule */
typedef bool (*run_energy_counter_fn)(void *ctx, run_energy_counter_t *out); /* true when the link read worked */

typedef struct {
    bool     plate_known;     /* the refresh has run since the last idle period */
    uint32_t plate_age_s;
    bool     cfg_trusted;     /* result of the last refresh */
} run_energy_gather_t;

/* Fills in->pico_*, in->measured_trusted, and on an active run refreshes first (at run start and every RUN_ENERGY_NAMEPLATE_REFRESH_S),
 * THEN reads the counter, so the very first tick of a run is judged against the configuration read for this run. An idle tick forgets the
 * refresh so the next run re-reads it. The caller fills the remaining fields of *in (run_active, key, clocks, zone arrays). */
void run_energy_gather(run_energy_gather_t *g, bool run_active, run_energy_refresh_fn refresh, run_energy_counter_fn counter, void *ctx,
                       run_energy_in_t *in);

/* Equal-share nameplate rule: the zone's own coil power when > 0 and finite (also for an on/off zone); else 0 for an on/off zone (a vent or
 * fan without a power of its own adds nothing); else an equal share of the whole-kiln nameplate across the heater_count heating zones, else
 * 0 (unknown: never divide by it). */
float run_energy_zone_nameplate_w(float own_w, bool own_known, float kiln_w, uint8_t heater_count, bool onoff);
/* The relays of a zone that count for energy: none for an on/off zone with no power (0 there means "counts nothing", like a spare relay, and
 * must not read as "a heater of unknown power", which would end the whole estimate), else the zone's heater relays. */
uint8_t run_energy_zone_relays(uint8_t relay_mask, float nameplate_w, bool onoff);

/* The whole-kiln nameplate the jump bound uses: the sum over zones, or 0 (unknown: the bound falls back to RUN_ENERGY_JUMP_UNKNOWN_W) when ANY
 * zone with a heater relay has no nameplate (a partial sum would shrink the bound and rebase real energy away). */
float run_energy_jump_total_w(uint8_t zone_count, const uint8_t *relay_mask, const float *zone_nameplate_w);

/* heat_ok composition: the relay shadow source exists, the safety side does not block relays and heat is granted. */
bool run_energy_heat_ok(bool io_present, bool relay_blocked, bool heat_granted);

/* Sensing configuration parse: feed the committed Pico parameters one by one, then read the result. */
#define RUN_ENERGY_PARAM_CT_INSTALLED 0x0109u
#define RUN_ENERGY_PARAM_K_CT_BASE 0x0308u
typedef struct {
    bool    installed;
    float   k_ct[3];
    bool    topo_set;
    uint8_t topo_val;
    uint8_t topo_map[3];
    uint8_t topo_mask;
} run_energy_sensing_t;
void run_energy_sensing_init(run_energy_sensing_t *s);
void run_energy_sensing_add(run_energy_sensing_t *s, uint16_t param_id, uint8_t u8_val, float f32_val); /* only committed (set) rows */
bool run_energy_sensing_summed(const run_energy_sensing_t *s);

/* Forget everything (boot, tests). */
void run_energy_init(void);

/* Once per second from one task (the telemetry task). Short critical section, no allocation, no other lock. */
void run_energy_tick(const run_energy_in_t *in);

/* Copies the state into *out. L3: `scratch` is a caller-provided array of RUN_ENERGY_BUCKETS uint32_t (768 bytes; the caller passes PSRAM
 * scratch, e.g. a static EXT_RAM_BSS_ATTR buffer); this function keeps no array on the stack. NULL out or scratch returns false. Returns snapshot.valid. */
bool run_energy_get_snapshot(run_energy_snapshot_t *out, uint32_t *scratch);

#endif /* RUN_ENERGY_H */
