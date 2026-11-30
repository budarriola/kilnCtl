/* Host tests for ct_guided_cal_glue.c: K4 energize sequence, temperature supervision, start refusals, i_normal rescale. */

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/control/ct_guided_cal_glue.h"

typedef struct {
    uint32_t now;
    bool relay_ok;
    uint32_t k4_closes_at;
    bool relay_on, claim_held;
    int acquire_calls, release_calls, off_calls;
    int off_before_release;
    bool off_seen;
} fx_t;

static uint32_t f_now(void *c) { return ((fx_t *)c)->now; }
static void f_delay(void *c, uint32_t ms) { ((fx_t *)c)->now += ms; }
static bool f_relay(void *c)
{
    fx_t *f = c;
    if (f->relay_ok) {
        f->relay_on = true;
    }
    return f->relay_ok;
}
static bool f_acquire(void *c)
{
    fx_t *f = c;
    f->acquire_calls++;
    f->claim_held = true;
    return true;
}
static bool f_closed(void *c)
{
    fx_t *f = c;
    return f->claim_held && f->now >= f->k4_closes_at;
}
static void f_off(void *c)
{
    fx_t *f = c;
    f->relay_on = false;
    f->off_calls++;
    f->off_seen = true;
}
static void f_release(void *c)
{
    fx_t *f = c;
    f->release_calls++;
    f->off_before_release = f->off_seen ? 1 : 0;
    f->claim_held = false;
}

static cgcg_start_in_t good_in(void)
{
    cgcg_start_in_t in;
    memset(&in, 0, sizeof(in));
    in.have_hw = true;
    in.ct_installed = true;
    in.link_up = true;
    in.power_counts_valid = true;
    in.peer_known = true;
    return in;
}

void run_test_ct_guided_cal_glue(void)
{
    TEST_SECTION("ct_guided_cal_glue: K4 claimant, supervision, refusals, rescale");

    {
        fx_t f;
        memset(&f, 0, sizeof(f));
        f.relay_ok = true;
        f.k4_closes_at = 1500u;
        cgcg_k4_ops_t o = {f_now, f_delay, f_relay, f_acquire, f_closed, f_off, f_release, &f};
        TEST_CHECK(cgcg_energize_with_k4(&o) == CGCG_K4_OK, "K4 closed inside the wait: OK");
        TEST_CHECK(f.acquire_calls == 1 && f.claim_held && f.relay_on, "claimant held, relay on");
        TEST_CHECK(f.release_calls == 0 && f.off_calls == 0, "nothing unwound on success");
    }
    {
        fx_t f;
        memset(&f, 0, sizeof(f));
        f.relay_ok = true;
        f.k4_closes_at = UINT32_MAX;
        cgcg_k4_ops_t o = {f_now, f_delay, f_relay, f_acquire, f_closed, f_off, f_release, &f};
        TEST_CHECK(cgcg_energize_with_k4(&o) == CGCG_K4_NOT_CLOSED, "K4 never closes: NOT_CLOSED");
        TEST_CHECK(f.now >= CGCG_K4_WAIT_MS && f.now < CGCG_K4_WAIT_MS + 2u * CGCG_K4_POLL_MS, "wait is bounded");
        TEST_CHECK(!f.relay_on && !f.claim_held, "relay off and claim released");
        TEST_CHECK(f.off_before_release == 1, "relays off before the claim is released");
    }
    {
        fx_t f;
        memset(&f, 0, sizeof(f));
        f.relay_ok = false;
        cgcg_k4_ops_t o = {f_now, f_delay, f_relay, f_acquire, f_closed, f_off, f_release, &f};
        TEST_CHECK(cgcg_energize_with_k4(&o) == CGCG_K4_RELAY_REFUSED, "relay refused");
        TEST_CHECK(f.acquire_calls == 0 && !f.claim_held, "no REQUEST_ENABLE when relay refused");
    }

    {
        cgcg_temp_watch_t w;
        cgcg_temp_watch_reset(&w);
        TEST_CHECK(cgcg_temp_watch_step(&w, 25.0f, true, 60.0f) == CGCG_TEMP_OK, "cold reading ok");
        TEST_CHECK(cgcg_temp_watch_step(&w, 60.0f, true, 60.0f) == CGCG_TEMP_CEILING, "at ceiling aborts");
        cgcg_temp_watch_reset(&w);
        TEST_CHECK(cgcg_temp_watch_step(&w, NAN, false, 60.0f) == CGCG_TEMP_OK, "one invalid poll tolerated");
        TEST_CHECK(cgcg_temp_watch_step(&w, NAN, false, 60.0f) == CGCG_TEMP_LOST, "second invalid poll is TC lost");
        cgcg_temp_watch_reset(&w);
        (void)cgcg_temp_watch_step(&w, NAN, false, 60.0f);
        TEST_CHECK(cgcg_temp_watch_step(&w, 30.0f, true, 60.0f) == CGCG_TEMP_OK, "valid reading clears streak");
        TEST_CHECK(cgcg_temp_watch_step(&w, NAN, false, 60.0f) == CGCG_TEMP_OK, "streak restarted");
    }

    {
        cgcg_start_in_t in = good_in();
        TEST_CHECK(cgcg_start_refusal(&in) == NULL, "all gates good: allowed");
        in = good_in(); in.relays_on = true;
        TEST_CHECK(cgcg_start_refusal(&in) != NULL, "relay already on refuses");
        in = good_in(); in.ct_installed = false;
        TEST_CHECK(cgcg_start_refusal(&in) != NULL, "ct_installed off refuses");
        in = good_in(); in.have_hw = false;
        TEST_CHECK(cgcg_start_refusal(&in) != NULL, "no hw refuses");
        in = good_in(); in.link_up = false;
        TEST_CHECK(cgcg_start_refusal(&in) != NULL, "link down refuses");
        in = good_in(); in.power_counts_valid = false;
        TEST_CHECK(cgcg_start_refusal(&in) != NULL, "no power counts refuses");
        in = good_in(); in.peer_known = false;
        TEST_CHECK(cgcg_start_refusal(&in) != NULL, "unidentified peer refuses");
        in = good_in(); in.trip_latched = true;
        TEST_CHECK(cgcg_start_refusal(&in) != NULL, "latched trip refuses");
        in = good_in(); in.sweep_active = true;
        TEST_CHECK(cgcg_start_refusal(&in) != NULL, "sweep active refuses");
        in = good_in(); in.reset_in_flight = true;
        TEST_CHECK(cgcg_start_refusal(&in) != NULL, "reset in flight refuses");
        in = good_in(); in.restore_in_flight = true;
        TEST_CHECK(cgcg_start_refusal(&in) != NULL, "restore in flight refuses");
    }

    {
        float a[CGCG_ZONES] = {10.0f, 20.0f, 30.0f};
        uint8_t done = cgcg_rescale_i_normal(a, 0x07u, 0x03u, 0.02f, 0.04f);
        TEST_CHECK(done == 0x03u, "only planned AND affected zones rescaled");
        TEST_CHECK(fabsf(a[0] - 5.0f) < 1e-4f && fabsf(a[1] - 10.0f) < 1e-4f, "amps scaled by k_old/k_new");
        TEST_CHECK(a[2] == 30.0f, "unaffected zone untouched");
        float b[CGCG_ZONES] = {10.0f};
        TEST_CHECK(cgcg_rescale_i_normal(b, 0x01u, 0x01u, 0.0f, 0.04f) == 0 && b[0] == 10.0f, "k_old 0: no rescale");
    }

    {
        TEST_CHECK(!cgcg_poll_stale(20000u, 10000u, 15000u), "poll 10 s ago is fresh");
        TEST_CHECK(!cgcg_poll_stale(25000u, 10000u, 15000u), "exactly at the limit is fresh");
        TEST_CHECK(cgcg_poll_stale(25001u, 10000u, 15000u), "past the limit is stale");
        TEST_CHECK(cgcg_poll_stale(5000u, 0xFFFFF000u, 3000u) , "wrap: 8.2 s gap is stale");
        TEST_CHECK(!cgcg_poll_stale(100u, 0xFFFFFF00u, 15000u), "wrap: short gap is fresh");
    }
}
