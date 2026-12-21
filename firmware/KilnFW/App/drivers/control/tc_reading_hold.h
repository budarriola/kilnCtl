// tc_reading_hold.h -- short last-trusted-value hold for a dropped thermocouple reading (tcdrop, owner 2026-12-20:
// "a momentary thermocouple drop must not fault the kiln").
//
// PURE core (no executor types, no locks, no I/O) plus a small channel bank applied inside thermo_channels_read(), the one place
// every ESP reading path (executor tick, run start, heat-work cooling tick, single-zone and all-zones autotune, current sweep)
// takes its readings from. So every consumer sees the same held value and none needs its own copy.
//
// Two triggers, one hold allowance:
//   A. dropout: the channel reading is not OK (thermo_reading_ok / thermo_j7_sample_ok, unchanged).
//   B. implausibly fast fall: a valid reading below its trusted value by more than the channel threshold within TC_HOLD_WIN_S,
//      and the fall is NOT shared by the other channels (a lid opening drops every zone together). A kiln with no other working
//      channel has no cross-check: trigger B is off there (trigger A still applies).
// While held the channel reports the trusted value as OK. A good live sample is always used at once (a held value is never kept
// when a valid live one exists, except the fast-fall hold).
//
// The hold allowance is a per-channel leaky bucket: full = TC_HOLD_S seconds; every held second spends 1 s; every good live second
// refills 1/TC_HOLD_REFILL_DIV s, capped at TC_HOLD_S. When it is empty the module stops holding and passes the reading through
// as it is: A reports not-OK again (every downstream policy is exactly today's), B accepts the low reading and raises the
// `dropped` latch for the executor's ride-through decision. So one dropout up to 15 s from a full allowance is fully held, but a
// flapping connector cannot be held forever.
// The held value is the last trusted value, which is >= the live reading in both triggers, so an over-temperature decision
// never sees a lower value than the live one. Nothing here touches the Pico frames (they read the raw readings).
#ifndef TC_READING_HOLD_H
#define TC_READING_HOLD_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TC_HOLD_S                     15u    /* full allowance, seconds */
#define TC_HOLD_REFILL_DIV            4u     /* every good live second refills 1/4 s */
#define TC_HOLD_DT_CAP_MS             2000u  /* longest interval one step may spend or refill (a read gap is not a hold) */
#define TC_HOLD_WIN_S                 5u     /* fall window, seconds */
#define TC_HOLD_THRESH_FLOOR_C        50.0f
#define TC_HOLD_THRESH_FACTOR         200.0f /* x natural cooling rate x TC_HOLD_WIN_S */
#define TC_HOLD_THRESH_NO_MODEL_C     100.0f
#define TC_HOLD_SHARED_FRACTION       0.25f  /* a peer that fell by this share of its own threshold makes the fall shared */
#define TC_HOLD_RECOVER_BAND_C        75.0f  /* ride-through return: within this of the working neighbours' median */
#define TC_HOLD_CH                    5u     /* channels in the bank (MAX31856 channels + the J7 virtual channel) */
#define TC_HOLD_RING                  6u

typedef struct {
    bool     have;           /* a trusted value exists */
    bool     holding;        /* an episode is open */
    bool     held_now;       /* the last step returned the trusted value */
    bool     ep_fall;        /* the open episode is a fast fall (trigger B), not a dropout */
    bool     kind_fall;      /* run latch: some episode this run was a fast fall */
    bool     dropped;        /* latch: hold ran out on a valid-but-low reading (cleared by tc_hold_clear_dropped) */
    bool     have_last;
    float    trusted_c;
    float    ring_c[TC_HOLD_RING];
    uint32_t ring_s[TC_HOLD_RING];
    uint32_t start_ms;       /* episode start = the last good sample, so the hold counts from when the reading was last trusted */
    uint32_t good_ms;        /* time of the last trusted sample */
    uint32_t last_ms;        /* time of the previous step */
    uint32_t spent_ms;       /* allowance spent (0 = full); never above TC_HOLD_S * 1000 */
    uint16_t events;         /* episodes this run */
    uint16_t longest_s;      /* longest episode this run, seconds (rounded up) */
} tc_hold_t;

typedef struct {
    float value_c;
    bool  valid;   /* the reading downstream should treat as OK */
    bool  held;    /* value_c is the trusted value, not the live reading */
} tc_hold_out_t;

/* Fall threshold for one zone/channel: max(50, 200 x natural cooling rate (C/min) / 60 x 5 s); no model: 100 C. */
float tc_hold_threshold_c(float temp_c, float ambient_c, float tau_s, bool have_model);

void tc_hold_reset(tc_hold_t *h);                 /* state, allowance and counters */
void tc_hold_reset_counters(tc_hold_t *h);
/* Fall of `raw` below the reference (trusted value while an episode is open, else the highest trusted value of the last
 * TC_HOLD_WIN_S seconds), C, >= 0. 0 when there is no reference. */
float tc_hold_fall_c(const tc_hold_t *h, float raw, uint32_t now_ms);
/* Seconds of allowance left (0..TC_HOLD_S, rounded down). */
uint32_t tc_hold_allowance_s(const tc_hold_t *h);
/* One step. thresh_c <= 0: trigger B off. fall_shared: every peer fell too. */
tc_hold_out_t tc_hold_step(tc_hold_t *h, float raw, bool ok, uint32_t now_ms, float thresh_c, bool fall_shared);
void tc_hold_clear_dropped(tc_hold_t *h);

/* ---- channel bank (thermo_channels_read) ----
 * Every function below takes the bank's own short critical section (host build: no-op): the bank is shared by the executor tick,
 * the autotune engines and the sweep task, which run on different tasks and cores. */
/* Per channel threshold, set by the executor from the heating zone that reads it (working zones only); 0 = trigger B off, and the
 * channel is not a peer of the shared-fall check. */
void tc_hold_bank_set_threshold(uint8_t ch, float thresh_c);
void tc_hold_bank_clear_dropped(uint8_t ch);
void tc_hold_bank_set_thresholds(const float *thresh_c, uint8_t count); /* all channels at once */
void tc_hold_bank_clear_thresholds(void);         /* the executor left RUNNING: no stale detection, and the fall latches are dropped */
/* Replaces raw[]/ok[] of the count channels with the held view; held[] (may be NULL) marks the replaced channels. */
void tc_hold_bank_apply(float *raw_c, bool *ok, bool *held, uint8_t count, uint32_t now_ms);
/* Test/consumer helper: fall latch of one channel (set when the hold ran out on a fast fall). */
bool tc_hold_bank_dropped(uint8_t ch);
/* Returns the latched channels as a mask and clears them, in one critical section. */
uint8_t tc_hold_bank_take_dropped(void);
void tc_hold_bank_reset_counters(void);           /* run start */
void tc_hold_bank_reset(void);                    /* state, allowance, thresholds, counters */
/* Counters for the channels of a thermo_mask: events summed, longest the max, seconds. */
void tc_hold_bank_counters(uint8_t thermo_mask, uint16_t *events, uint16_t *longest_s);
/* Bit per channel: the last read returned a held value / some episode this run was a fast fall. */
uint8_t tc_hold_bank_held_mask(void);
uint8_t tc_hold_bank_fall_mask(void);
/* Open episodes count their running length in longest_s only when read via this refresh (called once per executor tick). */
void tc_hold_bank_refresh_longest(uint32_t now_ms);

#ifdef __cplusplus
}
#endif
#endif
