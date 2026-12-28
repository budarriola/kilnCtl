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
    bool relay_on, claim_held, acquire_refuses;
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
    return !f->acquire_refuses;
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
        f.relay_ok = true;
        f.acquire_refuses = true; /* link down: no REQUEST_ENABLE could be sent */
        f.k4_closes_at = 0u;
        cgcg_k4_ops_t o = {f_now, f_delay, f_relay, f_acquire, f_closed, f_off, f_release, &f};
        TEST_CHECK(cgcg_energize_with_k4(&o) == CGCG_K4_ACQUIRE_REFUSED, "refused heat request fails fast");
        TEST_CHECK(f.now == 0u, "no K4 wait is spent after a refused request");
        TEST_CHECK(!f.relay_on && !f.claim_held && f.off_before_release == 1, "relay off, then claim released");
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
        in = good_in(); in.zone_live_conflict = true;
        TEST_CHECK(cgcg_start_refusal(&in) != NULL, "live zone relay conflict refuses (same as run/sweep start)");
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
        TEST_CHECK(cgcg_token_matches(77u, 77u), "matching token stamps the dead-man");
        TEST_CHECK(!cgcg_token_matches(77u, 0u), "a poll with no token never stamps");
        TEST_CHECK(!cgcg_token_matches(77u, 78u), "a stale token from another run never stamps");
        TEST_CHECK(!cgcg_token_matches(0u, 0u), "no run (token 0) matches nothing, not even a missing token");
    }
    {
        cgcg_cfg_snap_t a, b;
        memset(&a, 0, sizeof(a));
        a.thermo_count = 2; a.relay_mask[0] = 1; a.relay_mask[1] = 2; a.ct_mask[0] = 1; a.ct_mask[1] = 2;
        b = a;
        TEST_CHECK(cgcg_cfg_snap_equal(&a, &b), "identical config equal");
        b.relay_mask[1] = 4;
        TEST_CHECK(!cgcg_cfg_snap_equal(&a, &b), "a changed relay mask is a change");
        b = a; b.ct_mask[0] = 3;
        TEST_CHECK(!cgcg_cfg_snap_equal(&a, &b), "a changed CT mask is a change");
        b = a; b.thermo_count = 3;
        TEST_CHECK(!cgcg_cfg_snap_equal(&a, &b), "a changed zone count is a change");
    }
    {
        TEST_CHECK(!cgcg_unexpected_relays(0x00u, 0x00u), "nothing on, nothing expected");
        TEST_CHECK(!cgcg_unexpected_relays(0x02u, 0x02u), "only the commanded relay on");
        TEST_CHECK(cgcg_unexpected_relays(0x03u, 0x02u), "an extra relay on is unexpected");
        TEST_CHECK(cgcg_unexpected_relays(0x01u, 0x00u), "any relay on during the off baseline is unexpected");
        TEST_CHECK(!cgcg_unexpected_relays(0xF0u, 0x00u), "bits above the four relays are not relays");
    }
    {
        TEST_CHECK(!cgcg_relays_dropped(0x00u, 0x00u), "nothing expected on: nothing dropped");
        TEST_CHECK(!cgcg_relays_dropped(0x02u, 0x02u), "the commanded relay is still on");
        TEST_CHECK(cgcg_relays_dropped(0x00u, 0x02u), "the commanded relay was switched off");
        TEST_CHECK(cgcg_relays_dropped(0x01u, 0x03u), "one of two commanded relays was switched off");
        TEST_CHECK(!cgcg_relays_dropped(0x0Fu, 0x03u), "extra relays on are the other check's business");
    }
    {
        TEST_CHECK(!cgcg_poll_stale(20000u, 10000u, 15000u), "poll 10 s ago is fresh");
        TEST_CHECK(!cgcg_poll_stale(25000u, 10000u, 15000u), "exactly at the limit is fresh");
        TEST_CHECK(cgcg_poll_stale(25001u, 10000u, 15000u), "past the limit is stale");
        TEST_CHECK(cgcg_poll_stale(5000u, 0xFFFFF000u, 3000u) , "wrap: 8.2 s gap is stale");
        TEST_CHECK(!cgcg_poll_stale(100u, 0xFFFFFF00u, 15000u), "wrap: short gap is fresh");
    }
}
