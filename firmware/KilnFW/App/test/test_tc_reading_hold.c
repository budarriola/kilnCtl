// Unit tests for the thermocouple reading hold (control/tc_reading_hold.c). Pure core with an explicit clock plus the channel bank.
#include "test_common.h"
#include "../drivers/control/tc_reading_hold.h"

#include <math.h>

/* One second per step. Returns the output of the last step. */
static tc_hold_out_t run_secs(tc_hold_t *h, uint32_t *t_ms, float raw, bool ok, unsigned secs, float thr, bool shared)
{
    tc_hold_out_t o = { raw, ok, false };
    for (unsigned i = 0; i < secs; i++) {
        *t_ms += 1000u;
        o = tc_hold_step(h, raw, ok, *t_ms, thr, shared);
    }
    return o;
}

static void warm(tc_hold_t *h, uint32_t *t_ms, float c)
{
    tc_hold_reset(h);
    *t_ms = 100000u;
    (void)run_secs(h, t_ms, c, true, 20, 100.0f, false);
}

void run_test_tc_reading_hold(void)
{
    TEST_SECTION("tc_reading_hold -- threshold");
    TEST_CHECK_NEAR(tc_hold_threshold_c(300.0f, 20.0f, 13000.0f, true), 50.0f, 1e-3, "model, 300 C: floor 50 C");
    TEST_CHECK_NEAR(tc_hold_threshold_c(1250.0f, 20.0f, 13000.0f, true), 200.0f * (60.0f * 1230.0f / 13000.0f / 60.0f) * 5.0f, 0.05, "model, 1250 C: 200 x rate x 5 s");
    TEST_CHECK_NEAR(tc_hold_threshold_c(1250.0f, 20.0f, 13000.0f, false), 100.0f, 1e-3, "no model: 100 C");
    TEST_CHECK(tc_hold_threshold_c(1250.0f, 20.0f, 13000.0f, true) > 75.4f * 1.2f, "clears the worst legitimate 5 s fall (75.4 C, lid +400 W/C at 1250 C) with margin");

    TEST_SECTION("tc_reading_hold -- dropout (trigger A)");
    static const unsigned durs[] = { 1, 3, 10, 14 };
    for (unsigned k = 0; k < 4; k++) {
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        tc_hold_out_t o = run_secs(&h, &t, NAN, false, durs[k], 100.0f, false);
        TEST_CHECK(o.valid && o.held && o.value_c == 900.0f, "dropout inside the hold: trusted value, valid");
        o = run_secs(&h, &t, 899.0f, true, 1, 100.0f, false);
        TEST_CHECK(o.valid && !o.held && o.value_c == 899.0f && !h.dropped, "returns inside the hold: live value, no latch");
        TEST_CHECK(h.events == 1 && h.longest_s >= durs[k], "one event counted with its length");
    }
    {
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        tc_hold_out_t o = run_secs(&h, &t, NAN, false, 14, 100.0f, false);
        TEST_CHECK(o.valid && o.held, "14 s: still held");
        o = run_secs(&h, &t, NAN, false, 1, 100.0f, false);
        TEST_CHECK(!o.valid && !o.held, "15 s: invalid again (every downstream policy as today)");
        o = run_secs(&h, &t, NAN, false, 15, 100.0f, false);
        TEST_CHECK(!o.valid, "30 s: invalid");
        o = run_secs(&h, &t, 900.0f, true, 1, 100.0f, false);
        TEST_CHECK(o.valid && !h.dropped && h.events == 1, "return after expiry: valid, still one event, no latch");
    }
    {
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        tc_hold_out_t o = run_secs(&h, &t, NAN, false, 600, 100.0f, false);
        TEST_CHECK(!o.valid && h.events == 1, "permanent: invalid after 15 s, one event");
    }
    {
        tc_hold_t h; uint32_t t = 5000;
        tc_hold_reset(&h);
        tc_hold_out_t o = run_secs(&h, &t, NAN, false, 5, 100.0f, false);
        TEST_CHECK(!o.valid && !o.held && h.events == 0, "no trusted value yet: no hold, today's behaviour");
    }

    TEST_SECTION("tc_reading_hold -- fast fall (trigger B)");
    static const float drops[] = { 50.0f, 200.0f, 880.0f };
    static const unsigned fdurs[] = { 1, 3, 10, 14 };
    for (unsigned d = 0; d < 3; d++) {
        for (unsigned k = 0; k < 4; k++) {
            tc_hold_t h; uint32_t t;
            warm(&h, &t, 900.0f);
            const float thr = 50.0f; /* model: floor */
            tc_hold_out_t o = run_secs(&h, &t, 900.0f - drops[d], true, fdurs[k], thr, false);
            const bool susp = drops[d] > thr;
            TEST_CHECK(susp ? (o.held && o.value_c == 900.0f) : (!o.held && o.value_c == 900.0f - drops[d]),
                       "a fall larger than the threshold is held, a smaller one passes");
            o = run_secs(&h, &t, 900.0f, true, 1, thr, false);
            TEST_CHECK(o.valid && !o.held && !h.dropped, "reading returns inside the hold: resume, no latch");
        }
    }
    {
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        tc_hold_out_t o = run_secs(&h, &t, 700.0f, true, 14, 100.0f, false);
        TEST_CHECK(o.held, "14 s low: held");
        o = run_secs(&h, &t, 700.0f, true, 1, 100.0f, false);
        TEST_CHECK(!o.held && o.valid && o.value_c == 700.0f && h.dropped, "15 s low: accepted as real, dropped latch raised");
        tc_hold_clear_dropped(&h);
        o = run_secs(&h, &t, 700.0f, true, 30, 100.0f, false);
        TEST_CHECK(!o.held && !h.dropped && h.events == 1, "rebased: not detected again, one event");
    }
    {   /* boundary: exactly the threshold is not suspect, a hair over is */
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        tc_hold_out_t o = run_secs(&h, &t, 800.0f, true, 1, 100.0f, false);
        TEST_CHECK(!o.held, "fall == threshold: not suspect");
        warm(&h, &t, 900.0f);
        o = run_secs(&h, &t, 799.9f, true, 1, 100.0f, false);
        TEST_CHECK(o.held, "fall just over the threshold: suspect");
    }
    {   /* a legitimate slow fall never trips: 5 C/s for 30 s, and a threshold-sized fall spread over > 5 s */
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        bool held = false;
        float v = 900.0f;
        for (unsigned i = 0; i < 30; i++) { v -= 5.0f; held |= run_secs(&h, &t, v, true, 1, 100.0f, false).held; }
        TEST_CHECK(!held && h.events == 0, "5 C/s fall (25 C per window) is never suspect");
    }
    {   /* shared fall: the caller passes shared -> not suspect */
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        tc_hold_out_t o = run_secs(&h, &t, 600.0f, true, 3, 100.0f, true);
        TEST_CHECK(!o.held && o.value_c == 600.0f && h.events == 0, "shared fall (lid) is passed through");
    }
    {   /* detector off: thr 0 (one-zone kiln) */
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        tc_hold_out_t o = run_secs(&h, &t, 600.0f, true, 3, 0.0f, false);
        TEST_CHECK(!o.held && h.events == 0, "threshold 0: trigger B off");
        o = run_secs(&h, &t, NAN, false, 3, 0.0f, false);
        TEST_CHECK(o.held, "dropout hold still applies with trigger B off");
    }

    TEST_SECTION("tc_reading_hold -- channel bank");
    {
        tc_hold_bank_reset();
        float raw[TC_HOLD_CH]; bool ok[TC_HOLD_CH];
        uint32_t t = 200000u;
        tc_hold_bank_set_threshold(0, 100.0f);
        tc_hold_bank_set_threshold(1, 100.0f);
        tc_hold_bank_set_threshold(2, 100.0f);
        for (unsigned i = 0; i < 20; i++, t += 1000u) {
            for (unsigned c = 0; c < TC_HOLD_CH; c++) { raw[c] = 900.0f; ok[c] = (c < 3); }
            tc_hold_bank_apply(raw, ok, NULL, TC_HOLD_CH, t);
        }
        /* one channel falls alone */
        for (unsigned c = 0; c < TC_HOLD_CH; c++) { raw[c] = 900.0f; ok[c] = (c < 3); }
        raw[1] = 500.0f;
        tc_hold_bank_apply(raw, ok, NULL, TC_HOLD_CH, t);
        TEST_CHECK(ok[1] && raw[1] == 900.0f, "bank: one channel falling alone is held");
        t += 1000u;
        /* all three fall together */
        tc_hold_bank_reset();
        tc_hold_bank_set_threshold(0, 100.0f); tc_hold_bank_set_threshold(1, 100.0f); tc_hold_bank_set_threshold(2, 100.0f);
        for (unsigned i = 0; i < 20; i++, t += 1000u) {
            for (unsigned c = 0; c < TC_HOLD_CH; c++) { raw[c] = 900.0f; ok[c] = (c < 3); }
            tc_hold_bank_apply(raw, ok, NULL, TC_HOLD_CH, t);
        }
        for (unsigned c = 0; c < 3; c++) { raw[c] = 500.0f; ok[c] = true; }
        tc_hold_bank_apply(raw, ok, NULL, TC_HOLD_CH, t);
        TEST_CHECK(raw[0] == 500.0f && raw[1] == 500.0f && raw[2] == 500.0f, "bank: every zone falling together (lid) is passed through");
        /* one-zone kiln: only channel 0 enabled -> no cross-check, trigger B off */
        tc_hold_bank_reset();
        tc_hold_bank_set_threshold(0, 100.0f);
        for (unsigned i = 0; i < 20; i++, t += 1000u) {
            for (unsigned c = 0; c < TC_HOLD_CH; c++) { raw[c] = 900.0f; ok[c] = true; } /* the other channels read fine but no zone uses them */
            tc_hold_bank_apply(raw, ok, NULL, TC_HOLD_CH, t);
        }
        for (unsigned c = 0; c < TC_HOLD_CH; c++) { raw[c] = 900.0f; ok[c] = true; } /* the other channels read fine but no zone uses them */
        raw[0] = 500.0f;
        tc_hold_bank_apply(raw, ok, NULL, TC_HOLD_CH, t);
        TEST_CHECK(raw[0] == 500.0f, "bank: one enabled channel has no cross-check, the fall detector is off");
        /* dropout on the one-zone kiln is still held */
        t += 1000u;
        ok[0] = false; raw[0] = NAN;
        tc_hold_bank_apply(raw, ok, NULL, TC_HOLD_CH, t);
        TEST_CHECK(ok[0], "bank: dropout hold applies to a one-zone kiln");
        uint16_t ev = 0, lg = 0;
        tc_hold_bank_counters(0x01u, &ev, &lg);
        TEST_CHECK(ev == 1, "bank counters: one event");
        tc_hold_bank_reset_counters();
        tc_hold_bank_counters(0x01u, &ev, &lg);
        TEST_CHECK(ev == 0 && lg == 0, "bank counters cleared at run start");
        tc_hold_bank_reset();
    }

    TEST_SECTION("tc_reading_hold -- M1 leaky bucket: a flapping connector is not held forever");
    {   /* 2 s out every 20 s: held indefinitely, never an invalid tick, one event per cycle */
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        bool any_invalid = false;
        for (unsigned c = 0; c < 200; c++) {
            tc_hold_out_t o = run_secs(&h, &t, NAN, false, 2, 100.0f, false);
            any_invalid = any_invalid || !o.valid;
            o = run_secs(&h, &t, 900.0f, true, 18, 100.0f, false);
            any_invalid = any_invalid || !o.valid || o.held;
        }
        TEST_CHECK(!any_invalid && h.events == 200 && h.spent_ms < 5000u, "2 s out every 20 s: held for 200 cycles, allowance never runs low");
    }
    {   /* 14 s out / 1 s in: the second cycle runs dry on its 2nd second */
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        tc_hold_out_t o = run_secs(&h, &t, NAN, false, 14, 100.0f, false);
        TEST_CHECK(o.held && o.valid, "cycle 1: 14 s fully held from a full allowance");
        o = run_secs(&h, &t, 900.0f, true, 1, 100.0f, false);
        TEST_CHECK(o.valid && !o.held, "1 s good: used at once");
        o = run_secs(&h, &t, NAN, false, 1, 100.0f, false);
        TEST_CHECK(o.held, "cycle 2, 1st second: the 0.25 s refill still holds it");
        o = run_secs(&h, &t, NAN, false, 1, 100.0f, false);
        TEST_CHECK(!o.valid && !o.held, "cycle 2, 2nd second: allowance empty, passed through invalid (guard 6 sees it as before)");
    }
    {   /* 10 s out / 10 s in: runs dry in the 2nd cycle, on its 8th second; the 3rd consecutive invalid tick (guard 6) is its 10th second */
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        unsigned inv_cycle = 0, inv_run = 0, max_run = 0, trip_cycle = 0;
        for (unsigned c = 1; c <= 6 && !trip_cycle; c++) {
            for (unsigned s = 0; s < 10; s++) {
                tc_hold_out_t o = run_secs(&h, &t, NAN, false, 1, 100.0f, false);
                if (!o.valid) { if (!inv_cycle) inv_cycle = c; inv_run++; if (inv_run > max_run) max_run = inv_run; if (inv_run >= 3 && !trip_cycle) trip_cycle = c; }
                else inv_run = 0;
            }
            (void)run_secs(&h, &t, 900.0f, true, 10, 100.0f, false);
            inv_run = 0;
        }
        TEST_CHECK(inv_cycle == 2 && trip_cycle == 2 && max_run == 3, "10 s out every 20 s: first invalid tick in cycle 2, 3-tick guard 6 debounce reached in cycle 2 (about 30 s)");
    }
    {   /* a full allowance is back after enough good time: 60 s good refills 15 s */
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        (void)run_secs(&h, &t, NAN, false, 14, 100.0f, false);
        (void)run_secs(&h, &t, 900.0f, true, 56, 100.0f, false);
        TEST_CHECK(tc_hold_allowance_s(&h) >= 14u, "56 good seconds refill 14 s");
        tc_hold_out_t o = run_secs(&h, &t, NAN, false, 14, 100.0f, false);
        TEST_CHECK(o.held, "and a second long dropout is held again");
    }
    {   /* fast fall spends the same allowance */
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        (void)run_secs(&h, &t, NAN, false, 12, 100.0f, false);
        (void)run_secs(&h, &t, 900.0f, true, 1, 100.0f, false);
        tc_hold_out_t o = run_secs(&h, &t, 600.0f, true, 3, 100.0f, false);
        TEST_CHECK(o.held, "fall: 3 s held on the remaining allowance");
        o = run_secs(&h, &t, 600.0f, true, 1, 100.0f, false);
        TEST_CHECK(!o.held && o.valid && o.value_c == 600.0f && h.dropped, "fall: the allowance (spent by the earlier dropout) runs out early: accepted, latch raised");
    }

    TEST_SECTION("tc_reading_hold -- L1: a trusted value older than the allowance is no trusted value");
    {
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        t += 120000u; /* a pause / cooling tail / autotune gap with no reads */
        tc_hold_out_t o = tc_hold_step(&h, NAN, false, t, 100.0f, false);
        TEST_CHECK(!o.valid && !o.held && h.events == 0 && h.longest_s == 0, "dropout after a long read gap: no hold, no episode counted, no length");
        o = tc_hold_step(&h, 500.0f, true, t + 1000u, 100.0f, false);
        TEST_CHECK(o.valid && !o.held && o.value_c == 500.0f && !h.dropped, "a low reading after a gap is simply the new trusted value");
    }
    {   /* read gap inside an open episode: the trusted value is not held past its age */
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        (void)run_secs(&h, &t, NAN, false, 3, 100.0f, false);
        t += 600000u;
        tc_hold_out_t o = tc_hold_step(&h, NAN, false, t, 100.0f, false);
        TEST_CHECK(!o.valid && !o.held, "open episode, then a 10 min gap: the old value is not held");
    }

    TEST_SECTION("tc_reading_hold -- LOW 3: out-of-order times from two readers never run time backwards");
    {
        tc_hold_t h; uint32_t t;
        warm(&h, &t, 900.0f);
        tc_hold_out_t o = tc_hold_step(&h, 900.0f, true, t + 1000u, 100.0f, false); /* the other core read live at t+1 s ... */
        TEST_CHECK(o.valid && !o.held, "setup: a live read");
        o = tc_hold_step(&h, NAN, false, t + 500u, 100.0f, false); /* ... this one was stamped earlier but takes the lock later: without the clamp now - good_ms wraps and the hold expires at once */
        TEST_CHECK(o.valid && o.held && o.value_c == 900.0f, "an out-of-order earlier stamp is still held (no wrapped time, no spurious invalid tick)");
        TEST_CHECK(h.longest_s <= 2u, "and does not blow the longest-episode length up to 65535");
        o = tc_hold_step(&h, 900.0f, true, t + 2000u, 100.0f, false);
        TEST_CHECK(o.valid && !o.held, "the next live read ends the episode");
    }

    TEST_SECTION("tc_reading_hold -- L3: a holding peer counts as fallen on its own live fall");
    {
        tc_hold_bank_reset();
        float raw[TC_HOLD_CH]; bool ok[TC_HOLD_CH]; bool held[TC_HOLD_CH];
        uint32_t t = 200000u;
        for (unsigned c = 0; c < 3; c++) tc_hold_bank_set_threshold((uint8_t)c, 100.0f);
        for (unsigned i = 0; i < 20; i++, t += 1000u) {
            for (unsigned c = 0; c < TC_HOLD_CH; c++) { raw[c] = 900.0f; ok[c] = (c < 3); }
            tc_hold_bank_apply(raw, ok, held, TC_HOLD_CH, t);
        }
        for (unsigned c = 0; c < TC_HOLD_CH; c++) { raw[c] = 900.0f; ok[c] = (c < 3); }
        raw[0] = 500.0f; /* zone 0 falls alone: held */
        tc_hold_bank_apply(raw, ok, held, TC_HOLD_CH, t);
        TEST_CHECK(held[0] && raw[0] == 900.0f && (tc_hold_bank_held_mask() & 1u), "peer 0 falls alone: held, held mask bit set");
        t += 1000u;
        for (unsigned c = 0; c < TC_HOLD_CH; c++) { raw[c] = 900.0f; ok[c] = (c < 3); }
        raw[0] = 500.0f; raw[1] = 700.0f; raw[2] = 900.0f; /* now channel 1 falls too: 0 is holding but its live fall is >= 25 % of its threshold */
        tc_hold_bank_apply(raw, ok, held, TC_HOLD_CH, t);
        TEST_CHECK(held[1] && raw[1] == 900.0f, "channel 1 falls, peer 0 (holding) fell too but peer 2 did not: not shared, held");
        /* all three: the holding peer and the other fall too */
        t += 1000u;
        raw[0] = 500.0f; raw[1] = 700.0f; raw[2] = 700.0f;
        for (unsigned c = 0; c < 3; c++) ok[c] = true;
        tc_hold_bank_apply(raw, ok, held, TC_HOLD_CH, t);
        TEST_CHECK(!held[2] && raw[2] == 700.0f && raw[0] == 500.0f, "channel 2 falls with 0 and 1 (both holding, live falls counted): shared, everything passes through");
        /* monitor-only / on-off channels (no threshold) are not peers */
        tc_hold_bank_reset();
        tc_hold_bank_set_threshold(0, 100.0f);
        tc_hold_bank_set_threshold(1, 100.0f);
        for (unsigned i = 0; i < 20; i++, t += 1000u) {
            for (unsigned c = 0; c < TC_HOLD_CH; c++) { raw[c] = 900.0f; ok[c] = true; }
            tc_hold_bank_apply(raw, ok, held, TC_HOLD_CH, t);
        }
        for (unsigned c = 0; c < TC_HOLD_CH; c++) { raw[c] = 900.0f; ok[c] = true; }
        raw[0] = 500.0f; raw[1] = 500.0f; raw[2] = 900.0f; /* channel 2 reads fine but has no threshold: not a peer */
        tc_hold_bank_apply(raw, ok, held, TC_HOLD_CH, t);
        TEST_CHECK(raw[0] == 500.0f && raw[1] == 500.0f, "the two heating channels falling together are shared; an unthresholded channel is no peer");
        tc_hold_bank_reset();
    }

    TEST_SECTION("tc_reading_hold -- bank helpers: fall latch, take, fall mask, clear");
    {
        tc_hold_bank_reset();
        float raw[TC_HOLD_CH]; bool ok[TC_HOLD_CH]; bool held[TC_HOLD_CH];
        uint32_t t = 300000u;
        float thr[TC_HOLD_CH] = { 100.0f, 100.0f, 0.0f, 0.0f, 0.0f };
        tc_hold_bank_set_thresholds(thr, TC_HOLD_CH);
        for (unsigned i = 0; i < 20; i++, t += 1000u) {
            for (unsigned c = 0; c < TC_HOLD_CH; c++) { raw[c] = 900.0f; ok[c] = (c < 2); }
            tc_hold_bank_apply(raw, ok, held, TC_HOLD_CH, t);
        }
        for (unsigned s = 0; s < 16; s++, t += 1000u) { /* channel 0 stays 400 C low for 16 s while 1 is fine */
            for (unsigned c = 0; c < TC_HOLD_CH; c++) { raw[c] = 900.0f; ok[c] = (c < 2); }
            raw[0] = 500.0f;
            tc_hold_bank_apply(raw, ok, held, TC_HOLD_CH, t);
        }
        TEST_CHECK(tc_hold_bank_dropped(0) && (tc_hold_bank_fall_mask() & 1u) && !(tc_hold_bank_held_mask() & 1u), "fall: latch raised, fall mask set, no longer held");
        TEST_CHECK(tc_hold_bank_take_dropped() == 1u && tc_hold_bank_take_dropped() == 0u, "take returns the latched mask once");
        tc_hold_bank_clear_thresholds();
        TEST_CHECK(!tc_hold_bank_dropped(0), "clear_thresholds also drops the latches");
        tc_hold_bank_reset();
    }
}
