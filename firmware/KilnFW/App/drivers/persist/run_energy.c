#include "run_energy.h"

#include <math.h>
#include <string.h>

#include "ct_topology.h"
#include "esp_attr.h" /* EXT_RAM_BSS_ATTR: task-only data, no ISR/DMA/cache-off access */
#include "freertos/FreeRTOS.h" /* must precede portmacro.h */
#include "freertos/portmacro.h"

#define BUCKET_MS ((uint64_t)RUN_ENERGY_BUCKET_S * 1000u)
#define BUCKET_MWH_MAX ((uint32_t)65535999u) /* 65535 Wh and a bit: snapshot rounds down to 65535 */

/* One measured-mode tick of the plausibility window: the counter increase and the estimate for the same tick, both in Wh. */
typedef struct {
    uint32_t t_ms;
    float    meas_wh;
    float    est_wh;
} re_win_t;
#define RE_WIN_N 192u /* > 120 s of one-second ticks; a faster tick just shortens the window */

typedef struct {
    bool     valid;
    bool     active;
    uint16_t flags;
    uint64_t run_key;
    uint32_t run_start_epoch;
    uint32_t last_ms;
    bool     have_last_ms;
    uint64_t elapsed_ms;
    uint64_t total_mwh;
    uint64_t overflow_mwh;
    uint64_t measured_ms;
    uint64_t estimated_ms;
    double   carry_mwh;     /* sub-milliwatt-hour remainder, so rounding never drifts */
    bool     base_valid;    /* survives run starts: it follows the Pico counter while idle, too */
    double   base_wh;
    bool     ctr_valid;     /* L2: survives link outages AND run starts: the last valid counter value, to see a Pico restart (a lower value) */
    double   ctr_wh;
    bool     have_chg;      /* survives run starts, like the baseline: chg_ms is meaningful */
    uint32_t chg_ms;        /* tick clock at the last tick that saw the Pico counter change (H1: the jump bound's dt starts here) */
    uint64_t ended_ago_ms;  /* idle milliseconds since the run end, summed tick by tick (64 bit: never wraps), 0 while active */
    double   meas_wh_acc;   /* M4b: Wh taken from the counter in this run's measured (accepted, not low mode) ticks */
    double   est_avg_wh_acc;/* M4b: the Pico-averaged nameplate estimate over those same ticks */
    bool     low_mode;      /* the plausibility net switched this run to the estimate (measured implausibly low) */
    /* The Pico's 120 s moving average, mirrored on the estimate (HIGH-1). Survives run starts (the Pico's window does too). */
    float    pavg_w[RUN_ENERGY_PICO_AVG_S];
    uint16_t pavg_head;     /* next slot */
    uint16_t pavg_n;        /* samples held, <= RUN_ENERGY_PICO_AVG_S (the Pico divides by the FULL window while it fills: PICOPWR) */
    double   pavg_sum;
    uint16_t win_head;      /* next slot of the rolling window */
    uint16_t win_n;         /* valid slots */
    double   win_meas_sum;  /* running sums of the entries held (LOW-3: the critical section never rescans the window) */
    double   win_est_sum;
    re_win_t win[RE_WIN_N];
    uint32_t bucket_mwh[RUN_ENERGY_BUCKETS];
} run_energy_state_t;

#ifndef portMUX_INITIALIZE
#define portMUX_INITIALIZE(m) ((void)(m)) /* host stub: critical sections are no-ops */
#endif

/* L2: both statics are zero-initialised (.bss), so no .dram0.data. The spinlock is initialised by run_energy_init() (boot, before the telemetry
 * task starts); until then tick and snapshot do nothing (a zeroed portMUX_TYPE is not a free lock). The state is task-only: PSRAM. */
static EXT_RAM_BSS_ATTR run_energy_state_t s_re;
static portMUX_TYPE s_re_mux;
static bool s_re_ready;

void run_energy_init(void)
{
    portMUX_INITIALIZE(&s_re_mux);
    s_re_ready = true;
    portENTER_CRITICAL(&s_re_mux);
    memset(&s_re, 0, sizeof(s_re));
    portEXIT_CRITICAL(&s_re_mux);
}

static void bucket_add(uint32_t idx, uint64_t mwh)
{
    uint64_t v = (uint64_t)s_re.bucket_mwh[idx] + mwh;
    if (v > BUCKET_MWH_MAX) {
        v = BUCKET_MWH_MAX;
        s_re.flags |= RUN_ENERGY_FLAG_BUCKET_SATURATED;
    }
    s_re.bucket_mwh[idx] = (uint32_t)v;
}

/* Put `mwh` into the buckets spanned by [start_ms, end_ms) of run time, proportionally; the last piece takes the remainder so nothing
 * is lost. Anything at or after 48 h goes to the overflow counter. A zero-length interval lands in the bucket of start_ms. */
static void add_energy(uint64_t start_ms, uint64_t end_ms, uint64_t mwh)
{
    if (mwh == 0u) {
        return;
    }
    s_re.total_mwh += mwh;
    if (end_ms <= start_ms) {
        end_ms = start_ms;
        const uint64_t idx = start_ms / BUCKET_MS;
        if (idx >= RUN_ENERGY_BUCKETS) {
            s_re.overflow_mwh += mwh;
            s_re.flags |= RUN_ENERGY_FLAG_OVERFLOW_48H;
        } else {
            bucket_add((uint32_t)idx, mwh);
        }
        return;
    }
    const uint64_t span = end_ms - start_ms;
    uint64_t left = mwh;
    uint64_t pos = start_ms;
    while (pos < end_ms) {
        const uint64_t idx = pos / BUCKET_MS;
        uint64_t seg_end = (idx + 1u) * BUCKET_MS;
        if (seg_end > end_ms) {
            seg_end = end_ms;
        }
        const uint64_t part = (seg_end == end_ms) ? left : (mwh * (seg_end - pos)) / span;
        left -= part;
        if (idx >= RUN_ENERGY_BUCKETS) {
            s_re.overflow_mwh += part;
            s_re.flags |= RUN_ENERGY_FLAG_OVERFLOW_48H;
        } else {
            bucket_add((uint32_t)idx, part);
        }
        pos = seg_end;
    }
}

/* mWh (fractional) -> whole mWh with the remainder carried to the next call. */
static uint64_t take_whole_mwh(double mwh_fraction)
{
    double v = mwh_fraction + s_re.carry_mwh;
    if (!(v > 0.0)) {
        s_re.carry_mwh = 0.0;
        return 0u;
    }
    const double whole = floor(v);
    s_re.carry_mwh = v - whole;
    return (uint64_t)whole;
}

bool run_energy_run_active(bool executor_running_or_paused, bool autotune_active)
{
    return executor_running_or_paused || autotune_active;
}

bool run_energy_measured_trusted(bool counter_valid, bool pico_calibrated, bool pico_mains_configured, bool config_sensing_ok)
{
    return counter_valid && pico_calibrated && pico_mains_configured && config_sensing_ok;
}

bool run_energy_sensing_covers_heaters(uint8_t zone_count, const uint8_t *relay_mask, const uint8_t *ct_mask, const float k_ct[3],
                                       bool installed, bool summed)
{
    if (!installed || summed || relay_mask == NULL || ct_mask == NULL || k_ct == NULL) {
        return false;
    }
    bool any_heater = false;
    for (uint8_t z = 0; z < zone_count; z++) {
        if (relay_mask[z] == 0u) {
            continue; /* no heater relay: nothing to sense */
        }
        any_heater = true;
        if ((ct_mask[z] & 0x7u) == 0u) {
            return false;
        }
        for (uint8_t c = 0; c < 3u; c++) {
            if ((ct_mask[z] & (1u << c)) && !(k_ct[c] > 0.0f)) {
                return false;
            }
        }
    }
    return any_heater;
}

void run_energy_zone_on_fractions(uint8_t zone_count, const uint8_t *relay_mask, uint8_t relay_shadow, bool heat_ok, const bool *heat_blocked,
                                  float *out)
{
    for (uint8_t z = 0; z < zone_count; z++) {
        out[z] = 0.0f;
        const uint8_t m = (relay_mask != NULL) ? (uint8_t)(relay_mask[z] & 0x0Fu) : 0u;
        if (!heat_ok || m == 0u || (heat_blocked != NULL && heat_blocked[z])) {
            continue;
        }
        unsigned have = 0u, want = 0u;
        for (uint8_t b = 0; b < 4u; b++) {
            if (m & (1u << b)) {
                want++;
                if (relay_shadow & (1u << b)) {
                    have++;
                }
            }
        }
        out[z] = (float)have / (float)want;
    }
}

/* Nameplate watts x the fraction of the tick the zone's heater relay(s) were on. *missing is set when a zone was on and has no nameplate. */
static double estimated_power_w(const run_energy_in_t *in, bool *missing)
{
    double p = 0.0;
    const uint8_t n = (in->zone_count > RUN_ENERGY_MAX_ZONES) ? (uint8_t)RUN_ENERGY_MAX_ZONES : in->zone_count;
    for (uint8_t i = 0; i < n; i++) {
        double on = (in->zone_on != NULL) ? (double)in->zone_on[i] : 0.0;
        if (!(on > 0.0)) { /* also NaN */
            continue;
        }
        if (on > 1.0) {
            on = 1.0;
        }
        const double w = (in->zone_nameplate_w != NULL) ? (double)in->zone_nameplate_w[i] : 0.0;
        if (!(w > 0.0) || !isfinite(w)) {
            *missing = true;
            continue;
        }
        p += w * on;
    }
    return p;
}

static void pavg_reset(void)
{
    s_re.pavg_head = 0u;
    s_re.pavg_n = 0u;
    s_re.pavg_sum = 0.0;
}

/* `secs` one-second samples of `w` watts (a tick is 1 s; a late tick fills the gap with the same power, as the Pico's window would hold it). */
static void pavg_push(double w, uint32_t secs)
{
    if (secs == 0u) {
        secs = 1u;
    }
    if (secs > RUN_ENERGY_PICO_AVG_S) {
        secs = RUN_ENERGY_PICO_AVG_S;
    }
    for (uint32_t i = 0; i < secs; i++) {
        if (s_re.pavg_n == RUN_ENERGY_PICO_AVG_S) {
            s_re.pavg_sum -= (double)s_re.pavg_w[s_re.pavg_head]; /* the slot about to be overwritten is the oldest */
        } else {
            s_re.pavg_n++;
        }
        s_re.pavg_w[s_re.pavg_head] = (float)w;
        s_re.pavg_sum += (double)(float)w;
        s_re.pavg_head = (uint16_t)((s_re.pavg_head + 1u) % RUN_ENERGY_PICO_AVG_S);
    }
}

static double pavg_mean_w(void)
{
    /* PICOPWR: the Pico's counter integrates the window sum divided by the FULL window while the window fills (a boot ramps up from zero over
     * 120 s), so the mirror divides by the full length too; an empty slot counts as 0 W. */
    return s_re.pavg_sum / (double)RUN_ENERGY_PICO_AVG_S;
}

static void win_clear(void)
{
    s_re.win_head = 0u;
    s_re.win_n = 0u;
    s_re.win_meas_sum = 0.0;
    s_re.win_est_sum = 0.0;
}

static void win_drop_oldest(void)
{
    const re_win_t *w = &s_re.win[(s_re.win_head + RE_WIN_N - s_re.win_n) % RE_WIN_N];
    s_re.win_meas_sum -= (double)w->meas_wh;
    s_re.win_est_sum -= (double)w->est_wh;
    s_re.win_n--;
    if (s_re.win_n == 0u) {
        s_re.win_meas_sum = 0.0;
        s_re.win_est_sum = 0.0;
    }
}

/* One valid measured tick: the counter increase and the AVERAGED estimate for the same interval. Entries older than the window leave first. */
static void win_push(uint32_t now_ms, double meas_wh, double est_avg_wh)
{
    while (s_re.win_n > 0u) {
        const re_win_t *old = &s_re.win[(s_re.win_head + RE_WIN_N - s_re.win_n) % RE_WIN_N];
        if (s_re.win_n < RE_WIN_N && (uint32_t)(now_ms - old->t_ms) < RUN_ENERGY_NET_WINDOW_S * 1000u) {
            break;
        }
        win_drop_oldest();
    }
    re_win_t *e = &s_re.win[s_re.win_head];
    e->t_ms = now_ms;
    e->meas_wh = (float)meas_wh;
    e->est_wh = (float)est_avg_wh;
    s_re.win_meas_sum += (double)e->meas_wh;
    s_re.win_est_sum += (double)e->est_wh;
    s_re.win_head = (uint16_t)((s_re.win_head + 1u) % RE_WIN_N);
    s_re.win_n++;
}

/* The window holds data on both sides when its entries span (nearly) a whole Pico averaging window. */
static bool win_full(uint32_t now_ms)
{
    if (s_re.win_n == 0u) {
        return false;
    }
    const re_win_t *old = &s_re.win[(s_re.win_head + RE_WIN_N - s_re.win_n) % RE_WIN_N];
    return (uint32_t)(now_ms - old->t_ms) >= RUN_ENERGY_NET_FULL_SPAN_S * 1000u;
}

void run_energy_tick(const run_energy_in_t *in)
{
    if (in == NULL || !s_re_ready) {
        return;
    }
    portENTER_CRITICAL(&s_re_mux);
    const uint32_t real_dt_ms_raw = s_re.have_last_ms ? (uint32_t)(in->now_ms - s_re.last_ms) : 0u;
    s_re.last_ms = in->now_ms;
    s_re.have_last_ms = true;

    const bool measured_ok = in->pico_valid && isfinite(in->pico_wh) && in->pico_wh >= 0.0 && isfinite(in->pico_power_w);
    /* L2: a valid counter value below the last valid one (kept across outages: a Pico reboot drops the link first) means the Pico restarted and its
     * average is empty: reset the ring before this tick's sample goes in. Missed when the new counter already passed the old value (a long run). */
    if (in->pico_valid && isfinite(in->pico_wh) && in->pico_wh >= 0.0) {
        if (s_re.ctr_valid && in->pico_wh < s_re.ctr_wh) {
            pavg_reset();
        }
        s_re.ctr_valid = true;
        s_re.ctr_wh = in->pico_wh;
    }

    if (!in->run_active) {
        /* Idle or finished: the accounting stays frozen; only follow the counter so the first tick of the next run has a baseline. */
        if (s_re.active) {
            s_re.ended_ago_ms = 0u; /* the run ended on this tick */
        } else if (s_re.valid) {
            s_re.ended_ago_ms += real_dt_ms_raw; /* per-tick differences wrap safely; the sum is 64 bit */
        }
        s_re.active = false;
        /* L1: the Pico's window keeps averaging while idle (a relay test or a zone sweep draws real current), so the ring gets the same relay-shadow
         * estimate as a run does; no energy is accumulated while idle. (A caller that passes no zone arrays feeds 0 W.) */
        bool idle_missing = false;
        pavg_push(estimated_power_w(in, &idle_missing), (real_dt_ms_raw + 500u) / 1000u);
        if (in->pico_valid && isfinite(in->pico_wh) && in->pico_wh >= 0.0) {
            if (!s_re.base_valid || in->pico_wh != s_re.base_wh) {
                s_re.chg_ms = in->now_ms;
                s_re.have_chg = true;
            }
            s_re.base_wh = in->pico_wh;
            s_re.base_valid = true;
        } else {
            s_re.base_valid = false;
        }
        portEXIT_CRITICAL(&s_re_mux);
        return;
    }

    bool first_tick = false;
    if (!s_re.active || s_re.run_key != in->run_key) {
        /* A run started (or a new one replaced the old without an idle tick in between): reset the accounting, keep the baseline. */
        const bool base_valid = s_re.base_valid;
        const double base_wh = s_re.base_wh;
        const bool have_last = s_re.have_last_ms;
        const uint32_t last = s_re.last_ms;
        const bool have_chg = s_re.have_chg;
        const bool ctr_valid = s_re.ctr_valid;
        const double ctr_wh = s_re.ctr_wh;
        const uint32_t chg = s_re.chg_ms;
        static EXT_RAM_BSS_ATTR struct { float w[RUN_ENERGY_PICO_AVG_S]; uint16_t head, n; double sum; } keep; /* task-only scratch, PSRAM */
        memcpy(keep.w, s_re.pavg_w, sizeof(keep.w));
        keep.head = s_re.pavg_head;
        keep.n = s_re.pavg_n;
        keep.sum = s_re.pavg_sum;
        memset(&s_re, 0, sizeof(s_re));
        memcpy(s_re.pavg_w, keep.w, sizeof(keep.w));
        s_re.pavg_head = keep.head;
        s_re.pavg_n = keep.n;
        s_re.pavg_sum = keep.sum;
        s_re.base_valid = base_valid;
        s_re.base_wh = base_wh;
        s_re.have_last_ms = have_last;
        s_re.last_ms = last;
        s_re.have_chg = have_chg;
        s_re.ctr_valid = ctr_valid;
        s_re.ctr_wh = ctr_wh;
        s_re.chg_ms = chg;
        s_re.valid = true;
        s_re.active = true;
        s_re.run_key = in->run_key;
        s_re.run_start_epoch = in->now_utc;
        first_tick = true;
    }

    /* The run clock starts at the first tick: that tick advances nothing, and an estimate for it is 0. */
    const uint32_t real_dt_ms = first_tick ? 0u : real_dt_ms_raw;
    uint32_t est_dt_ms = real_dt_ms;
    if (est_dt_ms > RUN_ENERGY_EST_MAX_DT_S * 1000u) {
        est_dt_ms = RUN_ENERGY_EST_MAX_DT_S * 1000u;
    }
    const uint64_t prev_elapsed_ms = s_re.elapsed_ms;
    s_re.elapsed_ms += real_dt_ms;

    if (s_re.run_start_epoch == 0u && in->now_utc != 0u) {
        const uint32_t el_s = (uint32_t)(s_re.elapsed_ms / 1000u);
        s_re.run_start_epoch = (in->now_utc > el_s) ? (in->now_utc - el_s) : 1u;
    }

    bool est_missing = false;
    const double est_p_w = estimated_power_w(in, &est_missing);
    const double est_mwh = est_p_w * ((double)est_dt_ms / 1000.0) / 3.6;
    pavg_push(est_p_w, (real_dt_ms_raw + 500u) / 1000u);
    const double est_avg_w = pavg_mean_w(); /* the estimate as the Pico's counter sees it: the same 120 s moving average */
    bool avg_estimate = false;              /* low mode: add the averaged estimate, the series that continues the measured one */

    bool use_estimate = true;
    if (measured_ok) {
        const bool had_base = s_re.base_valid;
        const bool changed = !had_base || in->pico_wh != s_re.base_wh;
        /* H1: the jump bound's dt is the real time since the counter value last CHANGED (the Pico sends it every 2 s, the tick is 1 s, so a
         * legitimate step spans about 2 s of energy), never less than RUN_ENERGY_JUMP_MIN_DT_MS (frame jitter and one or two dropped frames). */
        uint32_t since_change_ms = s_re.have_chg ? (uint32_t)(in->now_ms - s_re.chg_ms) : real_dt_ms_raw;
        if (since_change_ms < RUN_ENERGY_JUMP_MIN_DT_MS) {
            since_change_ms = RUN_ENERGY_JUMP_MIN_DT_MS;
        }
        if (!in->measured_trusted) {
            /* H2a: the Pico's current measurement is not proven to see every heating element: its power and counter may read 0. */
            s_re.flags |= RUN_ENERGY_FLAG_MEASURED_UNTRUSTED;
            win_clear();
        } else if (had_base) {
            const double delta = in->pico_wh - s_re.base_wh;
            const double dt_s = (double)since_change_ms / 1000.0;
            const double kiln_w = (in->nameplate_total_w > 0.0f && isfinite(in->nameplate_total_w)) ? (double)in->nameplate_total_w
                                                                                                   : RUN_ENERGY_JUMP_UNKNOWN_W;
            const double bound_wh = RUN_ENERGY_JUMP_FACTOR * kiln_w * dt_s / 3600.0 + RUN_ENERGY_JUMP_CONST_WH;
            const bool accepted = (delta >= 0.0 && delta <= bound_wh);
            if (!accepted) {
                s_re.flags |= RUN_ENERGY_FLAG_REBASED;
            }
            if (!accepted || real_dt_ms_raw > RUN_ENERGY_EST_MAX_DT_S * 1000u) {
                win_clear(); /* no valid comparison data across a rebase or a gap */
            } else {
                /* H2b: plausibility net. The counter is a 120 s moving average, so it is compared with the averaged estimate (HIGH-1). */
                const double est_avg_wh = est_avg_w * ((double)real_dt_ms_raw / 1000.0) / 3600.0;
                win_push(in->now_ms, delta, est_avg_wh);
                if (win_full(in->now_ms) && s_re.win_est_sum >= RUN_ENERGY_NET_MIN_EST_WH) {
                    /* M1: the net is only for a sensor that has gone dead: below 10 percent of the estimate it switches, at or above 30 percent
                     * it returns; between 10 percent and 100 percent (and above) the measurement is always kept. */
                    const double w_meas = s_re.win_meas_sum, w_est = s_re.win_est_sum;
                    if (w_meas > RUN_ENERGY_NET_HIGH_FRAC * w_est) {
                        s_re.flags |= RUN_ENERGY_FLAG_MEASURED_HIGH;
                    }
                    if (!s_re.low_mode) {
                        if (w_meas < RUN_ENERGY_NET_LOW_FRAC * w_est) {
                            s_re.low_mode = true;
                            s_re.flags |= RUN_ENERGY_FLAG_MEASURED_LOW;
                        }
                    } else if (w_meas >= RUN_ENERGY_NET_RECOVER_FRAC * w_est) {
                        s_re.low_mode = false;
                    }
                }
            }
            if (accepted && !s_re.low_mode) {
                add_energy(prev_elapsed_ms, s_re.elapsed_ms, take_whole_mwh(delta * 1000.0));
                s_re.measured_ms += real_dt_ms;
                /* M4b: information only (changes no number, no mode): measured against the nameplate estimate over the run so far. */
                if (!est_missing) {
                    s_re.meas_wh_acc += delta;
                    s_re.est_avg_wh_acc += est_avg_w * ((double)real_dt_ms_raw / 1000.0) / 3600.0;
                }
                if ((s_re.flags & RUN_ENERGY_FLAG_NAMEPLATE_MISSING) == 0u && s_re.est_avg_wh_acc >= RUN_ENERGY_BELOW_MIN_EST_WH) {
                    if (s_re.meas_wh_acc < RUN_ENERGY_BELOW_SET_FRAC * s_re.est_avg_wh_acc) {
                        s_re.flags |= RUN_ENERGY_FLAG_MEASURED_BELOW_NAMEPLATE;
                    } else if (s_re.meas_wh_acc > RUN_ENERGY_BELOW_CLEAR_FRAC * s_re.est_avg_wh_acc) {
                        s_re.flags &= (uint16_t)~RUN_ENERGY_FLAG_MEASURED_BELOW_NAMEPLATE;
                    }
                }
                use_estimate = false;
            } else if (accepted) {
                avg_estimate = true;
            }
        }
        if (changed) {
            s_re.chg_ms = in->now_ms;
            s_re.have_chg = true;
        }
        s_re.base_wh = in->pico_wh; /* in every measured_ok case: first baseline, normal step, or re-baseline */
        s_re.base_valid = true;
    } else {
        s_re.base_valid = false; /* the counter is not trustworthy now; its next valid value is a fresh baseline */
        win_clear();             /* a link outage: the comparison window refills before the net may act again */
    }

    if (use_estimate) {
        if (est_missing) {
            s_re.flags |= RUN_ENERGY_FLAG_NAMEPLATE_MISSING;
        }
        const double add_mwh = avg_estimate ? (est_avg_w * ((double)est_dt_ms / 1000.0) / 3.6) : est_mwh;
        add_energy(s_re.elapsed_ms - est_dt_ms, s_re.elapsed_ms, take_whole_mwh(add_mwh));
        s_re.estimated_ms += est_dt_ms;
    }
    portEXIT_CRITICAL(&s_re_mux);
}

static uint32_t mwh_to_wh_u32(uint64_t mwh)
{
    const uint64_t wh = (mwh + 500u) / 1000u;
    return (wh > 0xFFFFFFFFu) ? 0xFFFFFFFFu : (uint32_t)wh;
}

bool run_energy_get_snapshot(run_energy_snapshot_t *out, uint32_t *scratch)
{
    if (out == NULL || scratch == NULL) {
        return false;
    }
    if (!s_re_ready) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    /* LOW-3: copy under the lock (a few assignments and a 768 byte copy), compute outside it. L3: the copy goes to the caller's scratch, no array here. */
    uint32_t *const bucket_copy = scratch;
    uint64_t total_mwh;
    uint64_t measured_ms, estimated_ms, elapsed_ms;
    uint64_t ended_ago_ms;
    portENTER_CRITICAL(&s_re_mux);
    out->valid = s_re.valid ? 1u : 0u;
    out->active = s_re.active ? 1u : 0u;
    out->flags = s_re.flags;
    out->run_start_epoch = s_re.run_start_epoch;
    elapsed_ms = s_re.elapsed_ms;
    ended_ago_ms = s_re.ended_ago_ms;
    total_mwh = s_re.total_mwh;
    measured_ms = s_re.measured_ms;
    estimated_ms = s_re.estimated_ms;
    memcpy(bucket_copy, s_re.bucket_mwh, sizeof(s_re.bucket_mwh));
    portEXIT_CRITICAL(&s_re_mux);
    out->elapsed_s = (uint32_t)(elapsed_ms / 1000u);
    {
        const uint64_t ago_s = ended_ago_ms / 1000u;
        out->ended_ago_s = out->active ? 0u : (ago_s > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)ago_s);
    }
    out->total_wh = mwh_to_wh_u32(total_mwh);
    out->measured_s = (uint32_t)(measured_ms / 1000u);
    out->estimated_s = (uint32_t)(estimated_ms / 1000u);
    /* L1: round the CUMULATIVE energy, not each bucket, so the rounding remainder rides on to the next bucket; buckets + overflow_wh == total_wh. */
    uint64_t cum_mwh = 0u;
    uint32_t prev_cum_wh = 0u;
    uint32_t sum_wh = 0u;
    for (uint32_t i = 0; i < RUN_ENERGY_BUCKETS; i++) {
        cum_mwh += bucket_copy[i];
        const uint32_t cum_wh = mwh_to_wh_u32(cum_mwh);
        const uint32_t wh = cum_wh - prev_cum_wh;
        prev_cum_wh = cum_wh;
        out->buckets[i] = (uint16_t)(wh > 65535u ? 65535u : wh);
        sum_wh += out->buckets[i];
    }
    out->overflow_wh = (out->total_wh > sum_wh) ? (out->total_wh - sum_wh) : 0u;
    return out->valid != 0u;
}

/* ---- feed gathering and pure feed rules ---- */

void run_energy_gather(run_energy_gather_t *g, bool run_active, run_energy_refresh_fn refresh, run_energy_counter_fn counter, void *ctx,
                       run_energy_in_t *in)
{
    if (g == NULL || in == NULL) {
        return;
    }
    /* Refresh BEFORE the counter read: the trust of the very first tick of a run is built from the configuration read for this run. */
    if (run_active) {
        if (!g->plate_known || g->plate_age_s >= RUN_ENERGY_NAMEPLATE_REFRESH_S) {
            g->cfg_trusted = (refresh != NULL) ? refresh(ctx) : false;
            g->plate_known = true;
            g->plate_age_s = 0u;
        }
        g->plate_age_s++;
    } else {
        g->plate_known = false; /* re-read at the next run start */
    }
    in->pico_valid = false;
    in->pico_wh = 0.0;
    in->pico_power_w = NAN;
    in->measured_trusted = false;
    run_energy_counter_t c;
    memset(&c, 0, sizeof(c));
    c.power_total_w = NAN;
    if (counter != NULL && counter(ctx, &c)) {
        in->pico_valid = c.valid;
        in->pico_wh = c.energy_wh;
        in->pico_power_w = c.power_total_w;
        in->measured_trusted = run_energy_measured_trusted(c.valid, c.calibrated, c.mains_configured, g->cfg_trusted);
    }
}

float run_energy_zone_nameplate_w(float own_w, bool own_known, float kiln_w, uint8_t heater_count, bool onoff)
{
    if (own_known && isfinite(own_w) && own_w > 0.0f) {
        return own_w;
    }
    if (onoff) {
        return 0.0f; /* a vent or fan without a power of its own is not part of the heater power */
    }
    if (heater_count > 0u && isfinite(kiln_w) && kiln_w > 0.0f) {
        return kiln_w / (float)heater_count;
    }
    return 0.0f;
}

uint8_t run_energy_zone_relays(uint8_t relay_mask, float nameplate_w, bool onoff)
{
    if (onoff && !(nameplate_w > 0.0f)) {
        return 0u;
    }
    return (uint8_t)(relay_mask & 0x0Fu);
}

float run_energy_jump_total_w(uint8_t zone_count, const uint8_t *relay_mask, const float *zone_nameplate_w)
{
    float total = 0.0f;
    for (uint8_t z = 0; z < zone_count; z++) {
        const float w = (zone_nameplate_w != NULL) ? zone_nameplate_w[z] : 0.0f;
        const bool heater = (relay_mask != NULL) && (relay_mask[z] & 0x0Fu) != 0u;
        if (!(w > 0.0f) || !isfinite(w)) {
            if (heater) {
                return 0.0f; /* a heater zone of unknown power: the whole bound is unknown */
            }
            continue;
        }
        total += w;
    }
    return total;
}

bool run_energy_heat_ok(bool io_present, bool relay_blocked, bool heat_granted)
{
    return io_present && !relay_blocked && heat_granted;
}

void run_energy_sensing_init(run_energy_sensing_t *s)
{
    memset(s, 0, sizeof(*s));
    s->topo_map[0] = 0u;
    s->topo_map[1] = 1u;
    s->topo_map[2] = 2u;
}

void run_energy_sensing_add(run_energy_sensing_t *s, uint16_t id, uint8_t u8_val, float f32_val)
{
    if (id == RUN_ENERGY_PARAM_CT_INSTALLED) {
        s->installed = u8_val != 0u;
    } else if (id >= RUN_ENERGY_PARAM_K_CT_BASE && id < RUN_ENERGY_PARAM_K_CT_BASE + 3u) {
        s->k_ct[id - RUN_ENERGY_PARAM_K_CT_BASE] = f32_val;
    } else if (id == CT_TOPOLOGY_PARAM_ID) {
        s->topo_set = true;
        s->topo_val = u8_val;
    } else if (id >= CT_TOPOLOGY_ZONE_CH_BASE && id < CT_TOPOLOGY_ZONE_CH_BASE + 3u) {
        s->topo_map[id - CT_TOPOLOGY_ZONE_CH_BASE] = u8_val;
        s->topo_mask |= (uint8_t)(1u << (id - CT_TOPOLOGY_ZONE_CH_BASE));
    }
}

bool run_energy_sensing_summed(const run_energy_sensing_t *s)
{
    return ct_topology_derive_summed(s->topo_map, s->topo_mask, s->topo_set, s->topo_val);
}
