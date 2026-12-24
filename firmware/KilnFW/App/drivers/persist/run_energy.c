#include "run_energy.h"

#include <math.h>
#include <string.h>

#include "esp_attr.h" /* EXT_RAM_BSS_ATTR: task-only data, no ISR/DMA/cache-off access */
#include "freertos/FreeRTOS.h" /* must precede portmacro.h */
#include "freertos/portmacro.h"

#define BUCKET_MS ((uint64_t)RUN_ENERGY_BUCKET_S * 1000u)
#define BUCKET_MWH_MAX ((uint32_t)65535999u) /* 65535 Wh and a bit: snapshot rounds down to 65535 */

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
    uint32_t bucket_mwh[RUN_ENERGY_BUCKETS];
} run_energy_state_t;

static EXT_RAM_BSS_ATTR run_energy_state_t s_re;
static portMUX_TYPE s_re_mux = portMUX_INITIALIZER_UNLOCKED;

void run_energy_init(void)
{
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

static double estimated_power_w(const run_energy_in_t *in)
{
    double p = 0.0;
    const uint8_t n = (in->zone_count > RUN_ENERGY_MAX_ZONES) ? (uint8_t)RUN_ENERGY_MAX_ZONES : in->zone_count;
    for (uint8_t i = 0; i < n; i++) {
        double duty = (in->zone_duty != NULL) ? (double)in->zone_duty[i] : 0.0;
        if (!(duty > 0.0)) { /* also NaN */
            continue;
        }
        if (duty > 1.0) {
            duty = 1.0;
        }
        const double w = (in->zone_nameplate_w != NULL) ? (double)in->zone_nameplate_w[i] : 0.0;
        if (!(w > 0.0) || !isfinite(w)) {
            s_re.flags |= RUN_ENERGY_FLAG_NAMEPLATE_MISSING;
            continue;
        }
        p += w * duty;
    }
    return p;
}

void run_energy_tick(const run_energy_in_t *in)
{
    if (in == NULL) {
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
        memset(&s_re, 0, sizeof(s_re));
        s_re.base_valid = base_valid;
        s_re.base_wh = base_wh;
        s_re.have_last_ms = have_last;
        s_re.last_ms = last;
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

    bool use_estimate = true;
    if (measured_ok) {
        if (s_re.base_valid) {
            const double delta = in->pico_wh - s_re.base_wh;
            double dt_s = (double)real_dt_ms_raw / 1000.0;
            if (dt_s < 1.0) {
                dt_s = 1.0;
            }
            const double kiln_w = (in->nameplate_total_w > 0.0f && isfinite(in->nameplate_total_w)) ? (double)in->nameplate_total_w
                                                                                                   : RUN_ENERGY_JUMP_UNKNOWN_W;
            const double bound_wh = RUN_ENERGY_JUMP_FACTOR * kiln_w * dt_s / 3600.0 + RUN_ENERGY_JUMP_CONST_WH;
            if (delta >= 0.0 && delta <= bound_wh) {
                add_energy(prev_elapsed_ms, s_re.elapsed_ms, take_whole_mwh(delta * 1000.0));
                s_re.measured_ms += real_dt_ms;
                use_estimate = false;
            } else {
                s_re.flags |= RUN_ENERGY_FLAG_REBASED;
            }
        }
        s_re.base_wh = in->pico_wh; /* in every measured_ok case: first baseline, normal step, or re-baseline */
        s_re.base_valid = true;
    } else {
        s_re.base_valid = false; /* the counter is not trustworthy now; its next valid value is a fresh baseline */
    }

    if (use_estimate) {
        const double p_w = estimated_power_w(in);
        const double mwh = p_w * ((double)est_dt_ms / 1000.0) / 3.6;
        add_energy(s_re.elapsed_ms - est_dt_ms, s_re.elapsed_ms, take_whole_mwh(mwh));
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
    portENTER_CRITICAL(&s_re_mux);
    out->valid = s_re.valid ? 1u : 0u;
    out->active = s_re.active ? 1u : 0u;
    out->flags = s_re.flags;
    out->run_start_epoch = s_re.run_start_epoch;
    out->elapsed_s = (uint32_t)(s_re.elapsed_ms / 1000u);
    out->total_wh = mwh_to_wh_u32(s_re.total_mwh);
    out->overflow_wh = mwh_to_wh_u32(s_re.overflow_mwh);
    out->measured_s = (uint32_t)(s_re.measured_ms / 1000u);
    out->estimated_s = (uint32_t)(s_re.estimated_ms / 1000u);
    for (uint32_t i = 0; i < RUN_ENERGY_BUCKETS; i++) {
        const uint32_t wh = (s_re.bucket_mwh[i] + 500u) / 1000u;
        out->buckets[i] = (uint16_t)(wh > 65535u ? 65535u : wh);
    }
    portEXIT_CRITICAL(&s_re_mux);
    return out->valid != 0u;
}
