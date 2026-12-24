#include "run_energy.h"

#include <math.h>
#include <string.h>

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
    bool     have_chg;      /* survives run starts, like the baseline: chg_ms is meaningful */
    uint32_t chg_ms;        /* tick clock at the last tick that saw the Pico counter change (H1: the jump bound's dt starts here) */
    bool     low_mode;      /* the plausibility net switched this run to the estimate (measured implausibly low) */
    uint32_t recover_ms;    /* real ms the measured/estimate ratio has stayed above RUN_ENERGY_NET_RECOVER_FRAC while low_mode */
    uint16_t win_head;      /* next slot of the rolling window */
    uint16_t win_n;         /* valid slots */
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

static void win_push(uint32_t now_ms, double meas_wh, double est_wh)
{
    re_win_t *e = &s_re.win[s_re.win_head];
    e->t_ms = now_ms;
    e->meas_wh = (float)meas_wh;
    e->est_wh = (float)est_wh;
    s_re.win_head = (uint16_t)((s_re.win_head + 1u) % RE_WIN_N);
    if (s_re.win_n < RE_WIN_N) {
        s_re.win_n++;
    }
}

/* Sums of the entries newer than RUN_ENERGY_NET_WINDOW_S before now_ms. */
static void win_sums(uint32_t now_ms, double *meas_wh, double *est_wh)
{
    double m = 0.0, e = 0.0;
    for (uint16_t k = 0; k < s_re.win_n; k++) {
        const uint16_t idx = (uint16_t)((s_re.win_head + RE_WIN_N - 1u - k) % RE_WIN_N);
        const re_win_t *w = &s_re.win[idx];
        if ((uint32_t)(now_ms - w->t_ms) >= RUN_ENERGY_NET_WINDOW_S * 1000u) {
            break; /* newest first: everything after is older */
        }
        m += (double)w->meas_wh;
        e += (double)w->est_wh;
    }
    *meas_wh = m;
    *est_wh = e;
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

    if (!in->run_active) {
        /* Idle or finished: the accounting stays frozen; only follow the counter so the first tick of the next run has a baseline. */
        s_re.active = false;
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
        const uint32_t chg = s_re.chg_ms;
        memset(&s_re, 0, sizeof(s_re));
        s_re.base_valid = base_valid;
        s_re.base_wh = base_wh;
        s_re.have_last_ms = have_last;
        s_re.last_ms = last;
        s_re.have_chg = have_chg;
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
            const double meas_wh = accepted ? delta : 0.0;
            /* H2b: plausibility net, measured against estimated over the last RUN_ENERGY_NET_WINDOW_S. */
            win_push(in->now_ms, meas_wh, est_mwh / 1000.0);
            double w_meas = 0.0, w_est = 0.0;
            win_sums(in->now_ms, &w_meas, &w_est);
            if (w_est >= RUN_ENERGY_NET_MIN_EST_WH) {
                if (w_meas > RUN_ENERGY_NET_HIGH_FRAC * w_est) {
                    s_re.flags |= RUN_ENERGY_FLAG_MEASURED_HIGH;
                }
                if (!s_re.low_mode) {
                    if (w_meas < RUN_ENERGY_NET_LOW_FRAC * w_est) {
                        s_re.low_mode = true;
                        s_re.recover_ms = 0u;
                        s_re.flags |= RUN_ENERGY_FLAG_MEASURED_LOW;
                    }
                } else if (w_meas > RUN_ENERGY_NET_RECOVER_FRAC * w_est) {
                    s_re.recover_ms += real_dt_ms;
                    if (s_re.recover_ms >= RUN_ENERGY_NET_WINDOW_S * 1000u) {
                        s_re.low_mode = false;
                    }
                } else {
                    s_re.recover_ms = 0u;
                }
            }
            if (accepted && !s_re.low_mode) {
                add_energy(prev_elapsed_ms, s_re.elapsed_ms, take_whole_mwh(delta * 1000.0));
                s_re.measured_ms += real_dt_ms;
                use_estimate = false;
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
    }

    if (use_estimate) {
        if (est_missing) {
            s_re.flags |= RUN_ENERGY_FLAG_NAMEPLATE_MISSING;
        }
        add_energy(s_re.elapsed_ms - est_dt_ms, s_re.elapsed_ms, take_whole_mwh(est_mwh));
        s_re.estimated_ms += est_dt_ms;
    }
    portEXIT_CRITICAL(&s_re_mux);
}

static uint32_t mwh_to_wh_u32(uint64_t mwh)
{
    const uint64_t wh = (mwh + 500u) / 1000u;
    return (wh > 0xFFFFFFFFu) ? 0xFFFFFFFFu : (uint32_t)wh;
}

bool run_energy_get_snapshot(run_energy_snapshot_t *out)
{
    if (out == NULL) {
        return false;
    }
    if (!s_re_ready) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    portENTER_CRITICAL(&s_re_mux);
    out->valid = s_re.valid ? 1u : 0u;
    out->active = s_re.active ? 1u : 0u;
    out->flags = s_re.flags;
    out->run_start_epoch = s_re.run_start_epoch;
    out->elapsed_s = (uint32_t)(s_re.elapsed_ms / 1000u);
    out->total_wh = mwh_to_wh_u32(s_re.total_mwh);
    out->measured_s = (uint32_t)(s_re.measured_ms / 1000u);
    out->estimated_s = (uint32_t)(s_re.estimated_ms / 1000u);
    /* L1: round the CUMULATIVE energy, not each bucket, so the rounding remainder rides on to the next bucket; buckets + overflow_wh == total_wh. */
    uint64_t cum_mwh = 0u;
    uint32_t prev_cum_wh = 0u;
    uint32_t sum_wh = 0u;
    for (uint32_t i = 0; i < RUN_ENERGY_BUCKETS; i++) {
        cum_mwh += s_re.bucket_mwh[i];
        const uint32_t cum_wh = mwh_to_wh_u32(cum_mwh);
        const uint32_t wh = cum_wh - prev_cum_wh;
        prev_cum_wh = cum_wh;
        out->buckets[i] = (uint16_t)(wh > 65535u ? 65535u : wh);
        sum_wh += out->buckets[i];
    }
    out->overflow_wh = (out->total_wh > sum_wh) ? (out->total_wh - sum_wh) : 0u;
    portEXIT_CRITICAL(&s_re_mux);
    return out->valid != 0u;
}
