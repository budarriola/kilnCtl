#include "tc_reading_hold.h"

#include <math.h>
#include <string.h>

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h" /* portMUX_TYPE: the bank is shared by three tasks on two cores */
#include "thermal_guard.h"

#define TC_HOLD_FULL_MS (TC_HOLD_S * 1000u)

float tc_hold_threshold_c(float temp_c, float ambient_c, float tau_s, bool have_model)
{
    if (!have_model) return TC_HOLD_THRESH_NO_MODEL_C;
    float rate = thermal_guard_natural_cool_rate(temp_c, ambient_c, tau_s); /* C/min */
    float t = TC_HOLD_THRESH_FACTOR * (rate / 60.0f) * (float)TC_HOLD_WIN_S;
    return (isfinite(t) && t > TC_HOLD_THRESH_FLOOR_C) ? t : TC_HOLD_THRESH_FLOOR_C;
}

void tc_hold_reset_counters(tc_hold_t *h)
{
    h->events = 0;
    h->longest_s = 0;
    h->kind_fall = false;
}

void tc_hold_reset(tc_hold_t *h)
{
    memset(h, 0, sizeof(*h));
}

uint32_t tc_hold_allowance_s(const tc_hold_t *h)
{
    return h->spent_ms >= TC_HOLD_FULL_MS ? 0u : (TC_HOLD_FULL_MS - h->spent_ms) / 1000u;
}

static float ring_ref(const tc_hold_t *h, uint32_t now_s, bool *have)
{
    float best = 0.0f;
    *have = false;
    for (uint8_t i = 0; i < TC_HOLD_RING; i++) {
        if (h->ring_s[i] == 0u) continue;
        uint32_t s = h->ring_s[i] - 1u;
        if (s > now_s || now_s - s > TC_HOLD_WIN_S) continue;
        if (!*have || h->ring_c[i] > best) best = h->ring_c[i];
        *have = true;
    }
    return best;
}

static void ring_push(tc_hold_t *h, float v, uint32_t now_s)
{
    uint8_t i = (uint8_t)(now_s % TC_HOLD_RING);
    uint32_t stamp = now_s + 1u; /* 0 = empty */
    if (h->ring_s[i] == stamp) {
        if (v > h->ring_c[i]) h->ring_c[i] = v;
    } else {
        h->ring_s[i] = stamp;
        h->ring_c[i] = v;
    }
}

float tc_hold_fall_c(const tc_hold_t *h, float raw, uint32_t now_ms)
{
    if (!h->have || !isfinite(raw)) return 0.0f;
    float ref = h->trusted_c;
    if (!h->holding) {
        bool have = false;
        float r = ring_ref(h, now_ms / 1000u, &have);
        if (!have) return 0.0f;
        ref = r;
    }
    float f = ref - raw;
    return f > 0.0f ? f : 0.0f;
}

static void note_longest(tc_hold_t *h, uint32_t now_ms)
{
    uint32_t el = (now_ms - h->start_ms + 999u) / 1000u;
    if (el > h->longest_s) h->longest_s = (uint16_t)(el > 65535u ? 65535u : el);
}

static void refill(tc_hold_t *h, uint32_t dt)
{
    const uint32_t r = dt / TC_HOLD_REFILL_DIV;
    h->spent_ms -= r < h->spent_ms ? r : h->spent_ms;
}

tc_hold_out_t tc_hold_step(tc_hold_t *h, float raw, bool ok, uint32_t now_ms, float thresh_c, bool fall_shared)
{
    tc_hold_out_t o = { raw, ok, false };
    const bool finite_ok = ok && isfinite(raw);
    uint32_t dt = 0;
    /* tcdrop LOW 3: two readers on two cores can reach here out of order (now_ms is taken before the lock): time never goes backwards */
    if (h->have_last && (int32_t)(now_ms - h->last_ms) < 0) now_ms = h->last_ms;
    if (h->have_last) {
        dt = now_ms - h->last_ms;
        if (dt > TC_HOLD_DT_CAP_MS) dt = TC_HOLD_DT_CAP_MS;
    }
    h->last_ms = now_ms;
    h->have_last = true;
    h->held_now = false;
    /* L1: an episode that would open on a trusted value older than the allowance has no trusted value: no hold, no count. A pause, a
     * cooling tail or an autotune gap therefore never opens (or lengthens) an episode. */
    if (h->have && !h->holding && now_ms - h->good_ms > TC_HOLD_FULL_MS) {
        h->have = false;
        memset(h->ring_s, 0, sizeof(h->ring_s));
    }
    if (!h->have) { /* no trusted value yet: today's behaviour */
        if (finite_ok) {
            h->have = true;
            h->trusted_c = raw;
            h->good_ms = now_ms;
            ring_push(h, raw, now_ms / 1000u);
            refill(h, dt);
        }
        return o;
    }
    bool fall_bad = false;
    if (finite_ok && thresh_c > 0.0f && !fall_shared) {
        fall_bad = tc_hold_fall_c(h, raw, now_ms) > thresh_c;
    }
    const bool bad = !finite_ok || fall_bad;
    if (!bad) {
        if (h->holding) {
            note_longest(h, now_ms);
            h->holding = false;
            h->ep_fall = false;
        }
        refill(h, dt);
        h->trusted_c = raw;
        h->good_ms = now_ms;
        ring_push(h, raw, now_ms / 1000u);
        return o;
    }
    if (!h->holding) {
        h->holding = true;
        h->start_ms = h->good_ms;
        h->ep_fall = finite_ok;
        if (finite_ok) h->kind_fall = true;
        if (h->events < 65535u) h->events++;
    }
    h->spent_ms += dt;
    if (h->spent_ms > TC_HOLD_FULL_MS) h->spent_ms = TC_HOLD_FULL_MS;
    note_longest(h, now_ms);
    /* held while allowance is left; the age bound only matters after a read gap (dt is capped, the trusted value is not) */
    const bool expired = h->spent_ms >= TC_HOLD_FULL_MS || now_ms - h->good_ms > TC_HOLD_FULL_MS + TC_HOLD_DT_CAP_MS;
    if (!expired) {
        o.value_c = h->trusted_c;
        o.valid = true;
        o.held = true;
        h->held_now = true;
        return o;
    }
    if (!finite_ok) { /* trigger A with the allowance spent: invalid again, every downstream policy as today */
        o.valid = false;
        return o;
    }
    /* trigger B with the allowance spent: accept the low reading as real, raise the latch, rebase so it is not detected again */
    h->dropped = true;
    h->holding = false;
    h->ep_fall = false;
    h->trusted_c = raw;
    h->good_ms = now_ms;
    memset(h->ring_s, 0, sizeof(h->ring_s));
    ring_push(h, raw, now_ms / 1000u);
    return o;
}

void tc_hold_clear_dropped(tc_hold_t *h)
{
    h->dropped = false;
}

/* ------------------------------ channel bank ------------------------------ */
static EXT_RAM_BSS_ATTR tc_hold_t s_bank[TC_HOLD_CH];
static EXT_RAM_BSS_ATTR float s_thresh[TC_HOLD_CH];
/* M2: the bank is touched by the executor tick, the autotune engine and the sweep task (two cores). One short section, no logging
 * inside it. portMUX_INITIALIZER_UNLOCKED is 8 B of initialised data (the only one this module adds). */
static portMUX_TYPE s_bank_mux = portMUX_INITIALIZER_UNLOCKED;
#define BANK_LOCK()   portENTER_CRITICAL(&s_bank_mux)
#define BANK_UNLOCK() portEXIT_CRITICAL(&s_bank_mux)

void tc_hold_bank_set_threshold(uint8_t ch, float thresh_c)
{
    BANK_LOCK();
    if (ch < TC_HOLD_CH) s_thresh[ch] = (isfinite(thresh_c) && thresh_c > 0.0f) ? thresh_c : 0.0f;
    BANK_UNLOCK();
}

void tc_hold_bank_set_thresholds(const float *thresh_c, uint8_t count)
{
    BANK_LOCK();
    for (uint8_t i = 0; i < TC_HOLD_CH; i++) {
        const float t = (thresh_c && i < count) ? thresh_c[i] : 0.0f;
        s_thresh[i] = (isfinite(t) && t > 0.0f) ? t : 0.0f;
    }
    BANK_UNLOCK();
}

void tc_hold_bank_clear_thresholds(void)
{
    BANK_LOCK();
    memset(s_thresh, 0, sizeof(s_thresh));
    for (uint8_t i = 0; i < TC_HOLD_CH; i++) s_bank[i].dropped = false;
    BANK_UNLOCK();
}

void tc_hold_bank_apply(float *raw_c, bool *ok, bool *held, uint8_t count, uint32_t now_ms)
{
    if (count > TC_HOLD_CH) count = TC_HOLD_CH;
    BANK_LOCK();
    /* pass 1: every enabled channel's fall as a share of its own threshold, from the live readings. L3: a channel that is itself
     * holding counts as fallen when its own live fall (against its trusted value) is >= 25 % of its threshold. */
    bool fell[TC_HOLD_CH];
    for (uint8_t i = 0; i < count; i++) {
        const bool usable = ok[i] && isfinite(raw_c[i]) && s_thresh[i] > 0.0f && s_bank[i].have;
        fell[i] = usable && tc_hold_fall_c(&s_bank[i], raw_c[i], now_ms) >= TC_HOLD_SHARED_FRACTION * s_thresh[i];
    }
    for (uint8_t i = 0; i < count; i++) {
        /* shared = at least one peer is measurable and every measurable peer fell too; no peer = detector off. Peers are the
         * channels with a threshold (heating zones with a working thermocouple, pushed by the executor). */
        uint8_t peers = 0, fell_peers = 0;
        for (uint8_t j = 0; j < count; j++) {
            if (j == i || s_thresh[j] <= 0.0f || !ok[j] || !isfinite(raw_c[j])) continue;
            peers++;
            if (fell[j]) fell_peers++;
        }
        const bool detect = peers > 0u && s_thresh[i] > 0.0f;
        const bool shared = detect && fell_peers == peers;
        tc_hold_out_t o = tc_hold_step(&s_bank[i], raw_c[i], ok[i], now_ms, detect ? s_thresh[i] : 0.0f, shared);
        if (held) held[i] = o.held;
        if (o.held) {
            raw_c[i] = o.value_c;
            ok[i] = true;
        } else {
            ok[i] = o.valid;
        }
    }
    BANK_UNLOCK();
}

bool tc_hold_bank_dropped(uint8_t ch)
{
    BANK_LOCK();
    const bool r = ch < TC_HOLD_CH && s_bank[ch].dropped;
    BANK_UNLOCK();
    return r;
}

void tc_hold_bank_clear_dropped(uint8_t ch)
{
    BANK_LOCK();
    if (ch < TC_HOLD_CH) s_bank[ch].dropped = false;
    BANK_UNLOCK();
}

uint8_t tc_hold_bank_take_dropped(void)
{
    uint8_t m = 0;
    BANK_LOCK();
    for (uint8_t i = 0; i < TC_HOLD_CH; i++) {
        if (s_bank[i].dropped) {
            m = (uint8_t)(m | (1u << i));
            s_bank[i].dropped = false;
        }
    }
    BANK_UNLOCK();
    return m;
}

void tc_hold_bank_reset_counters(void)
{
    BANK_LOCK();
    for (uint8_t i = 0; i < TC_HOLD_CH; i++) tc_hold_reset_counters(&s_bank[i]);
    BANK_UNLOCK();
}

void tc_hold_bank_reset(void)
{
    BANK_LOCK();
    memset(s_bank, 0, sizeof(s_bank));
    memset(s_thresh, 0, sizeof(s_thresh));
    BANK_UNLOCK();
}

void tc_hold_bank_counters(uint8_t thermo_mask, uint16_t *events, uint16_t *longest_s)
{
    uint32_t ev = 0;
    uint16_t lg = 0;
    BANK_LOCK();
    for (uint8_t i = 0; i < TC_HOLD_CH; i++) {
        if (!(thermo_mask & (1u << i))) continue;
        ev += s_bank[i].events;
        if (s_bank[i].longest_s > lg) lg = s_bank[i].longest_s;
    }
    BANK_UNLOCK();
    if (events) *events = (uint16_t)(ev > 65535u ? 65535u : ev);
    if (longest_s) *longest_s = lg;
}

uint8_t tc_hold_bank_held_mask(void)
{
    uint8_t m = 0;
    BANK_LOCK();
    for (uint8_t i = 0; i < TC_HOLD_CH; i++) {
        if (s_bank[i].held_now) m = (uint8_t)(m | (1u << i));
    }
    BANK_UNLOCK();
    return m;
}

uint8_t tc_hold_bank_fall_mask(void)
{
    uint8_t m = 0;
    BANK_LOCK();
    for (uint8_t i = 0; i < TC_HOLD_CH; i++) {
        if (s_bank[i].kind_fall) m = (uint8_t)(m | (1u << i));
    }
    BANK_UNLOCK();
    return m;
}

void tc_hold_bank_refresh_longest(uint32_t now_ms)
{
    BANK_LOCK();
    for (uint8_t i = 0; i < TC_HOLD_CH; i++) {
        if (s_bank[i].holding) note_longest(&s_bank[i], now_ms);
    }
    BANK_UNLOCK();
}
