#include "autotune_engine_internal.h"

/* All-zones (M1) trace, E3n (docs/AUTOTUNE_ALL_ZONES_PLAN.md): the engine's 10 s samples decimated by AZ_TRACE_STRIDE into the 1440-sample
 * trace of s_at, so a 16 h run fits (stride 4 = one stored sample per 40 s, 540 per 6 h tau). Per stored sample: every tuned zone's mean
 * reading (zone_trace, 0.1 C, what autotune_engine_get_trace reads), its mean delivered duty as one byte (az_trace_duty), and a segment
 * marker byte (az_trace_seg: phase, executor segment, a CHANGE bit when a phase or segment change fell inside the sample, a HOLD_NOW bit).
 * Events are OR-ed into the sample being built, so a change inside a stride is never lost. When the trace is full the run goes on and the
 * flag AUTOTUNE_AZ_FLAG_TRACE_FULL says the rest was not stored. Runs on the engine task with no lock held; the write takes s_at.lock. */

#ifndef AZ_NOINLINE
#if defined(_MSC_VER)
#define AZ_NOINLINE
#else
#define AZ_NOINLINE __attribute__((noinline))
#endif
#endif

void az_trace_event(az_ws_t *w, uint8_t ev)
{
    w->tr.ev |= ev;
}

/* Own frame (no lock held by the callers; the lock is taken inside). A pending event with no sample behind it (n == 0) is stored too, as a
 * sample with no reading and no duty, so a marker raised after the last full stride is not dropped at the run's end. */
static AZ_NOINLINE void az_trace_store(az_ws_t *w)
{
    az_trace_acc_t *a = &w->tr;
    if (a->n == 0u && a->ev == 0u) return;
    const bool event_only = (a->n == 0u); /* E6b: a marker with no sample behind it: the row's duty is unknown, not heater-off */
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    const uint16_t i = s_at.trace_count;
    if (i >= AUTOTUNE_ENGINE_MAX_SAMPLES) {
        w->flags |= AUTOTUNE_AZ_FLAG_TRACE_FULL;
    } else {
        for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
            s_at.zone_trace[z][i] = (autotune_trace_sample_t)AUTOTUNE_TRACE_TEMP_INVALID;
            s_at.az_trace_duty[z][i] = 0u;
        }
        uint8_t zinv = 0u;
        for (uint8_t k = 0; k < w->nz; k++) {
            const uint8_t z = w->zi[k];
            if (a->inv & (1u << k)) zinv = (uint8_t)(zinv | (1u << z)); /* the flag is per ZONE, the accumulator per slot */
            if (a->t_n[k] > 0u && !(a->inv & (1u << k))) { /* E6b: an invalid tick inside the sample window: the reading stays the INVALID marker */
                float tenths = (a->t_sum[k] / (float)a->t_n[k]) * 10.0f;
                if (tenths > 32767.0f) tenths = 32767.0f; /* INT16_MIN is the invalid marker: clamp inside the int16 range */
                if (tenths < -32767.0f) tenths = -32767.0f;
                s_at.zone_trace[z][i] = (autotune_trace_sample_t)lroundf(tenths);
            }
            float d = a->n ? a->d_sum[k] / (float)a->n : 0.0f;
            if (!(d > 0.0f)) d = 0.0f;
            if (d > 1.0f) d = 1.0f;
            s_at.az_trace_duty[z][i] = (uint8_t)lroundf(d * 255.0f);
        }
        s_at.az_trace_seg[i] = (uint8_t)((a->started ? a->key : 0u) | a->ev);
        s_at.az_trace_flag[i] = (uint8_t)((event_only ? AUTOTUNE_AZ_TRACE_Q_EVENT_ONLY : 0u) | ((zinv & 0x07u) << 1));
        s_at.trace_count = (uint16_t)(i + 1u);
    }
    xSemaphoreGive(s_at.lock);
    memset(a->t_sum, 0, sizeof(a->t_sum));
    memset(a->d_sum, 0, sizeof(a->d_sum));
    memset(a->t_n, 0, sizeof(a->t_n));
    a->n = 0u;
    a->ev = 0u;
    a->inv = 0u;
}

/* HOLD_NOW order in production: az_on_sample pushes the sample, then az_climb_end_check raises the event, which joins the accumulator of the
 * stored sample that the next pushes complete; those pushes carry the SETTLE phase, so HOLD_NOW and the first SETTLE phase share one stored
 * sample (a run that ends in between flushes it under the CLIMB key). */
/* One 10 s sample into the accumulator: t = the zones' readings, on = their raw delivered fraction over those ten seconds. */
static void az_trace_push(az_ws_t *w, uint8_t segment_index, const float *t, const float *on)
{
    az_trace_acc_t *a = &w->tr;
    const uint8_t seg = segment_index < 7u ? segment_index : 7u;
    const uint8_t key = (uint8_t)(((uint8_t)w->ph & 0x07u) | (uint8_t)(seg << 3));
    if (!a->started || key != a->key) a->ev |= AUTOTUNE_AZ_TRACE_SEG_CHANGE;
    a->started = true;
    a->key = key; /* the sample carries the phase and segment it ENDS in; the CHANGE bit marks the move into it */
    for (uint8_t k = 0; k < w->nz; k++) {
        if (isfinite(t[k])) {
            a->t_sum[k] += t[k];
            a->t_n[k]++;
        }
        a->d_sum[k] += on[k];
    }
    a->inv = (uint8_t)(a->inv | w->smp_inv);
    w->smp_inv = 0u;
    a->n++;
    if (a->n >= AZ_TRACE_STRIDE) az_trace_store(w);
}

void az_trace_sample(az_ws_t *w, uint8_t segment_index)
{
    az_trace_push(w, segment_index, w->s_t, w->s_on); /* E6b: the raw on fraction of the sample, not the 60 s boxcar s_d */
}

void az_trace_gap_tick(az_ws_t *w, uint8_t segment_index)
{
    if (w->finishing) return;
    if (++w->tr.gap < (uint8_t)AZ_SAMPLE_TICKS) return;
    w->tr.gap = 0u;
    static const float zero[AAZ_MAX_ZONES] = {0};
    az_trace_push(w, segment_index, w->last_good_c, zero); /* held reading, heaters off (the verification window and the hand-over command them off) */
}

void az_trace_flush(az_ws_t *w)
{
    az_trace_store(w);
}

uint32_t autotune_engine_az_run_gen(void)
{
    if (s_at.lock == NULL) return 0u;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    const uint32_t g = s_at.az_run_gen;
    xSemaphoreGive(s_at.lock);
    return g;
}

size_t autotune_engine_get_az_trace(autotune_az_trace_row_t *out, size_t start_index, size_t max_entries)
{
    if (!out || max_entries == 0 || s_at.lock == NULL) return 0;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    size_t count = 0;
    if (start_index < s_at.trace_count) {
        count = (size_t)s_at.trace_count - start_index;
        if (count > max_entries) count = max_entries;
        for (size_t i = 0; i < count; i++) {
            for (uint8_t z = 0; z < 3u; z++) {
                out[i].duty[z] = s_at.az_trace_duty[z][start_index + i];
                out[i].reading_dc[z] = s_at.zone_trace[z][start_index + i];
            }
            out[i].seg = s_at.az_trace_seg[start_index + i];
            out[i].q = s_at.az_trace_flag[start_index + i];
        }
    }
    xSemaphoreGive(s_at.lock);
    return count;
}
