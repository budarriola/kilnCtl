/* Host tests for ct_gcal_supervise.c -- the mode-neutral relay-on supervision of the ct_gcal task. */

#include <math.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/control/ct_gcal_supervise.h"

typedef struct {
    uint32_t now;
    bool grant_lost;
    float ceiling;
    uint8_t zones;
    uint8_t relay_mask[4];
    bool onoff[4];
    bool tc_less[4];
    float temp[4];
    bool valid[4];
    int reads;
} sf_t;

static uint32_t s_now(void *c) { return ((sf_t *)c)->now; }
static bool s_grant_lost(void *c) { return ((sf_t *)c)->grant_lost; }
static float s_ceiling(void *c) { return ((sf_t *)c)->ceiling; }
static uint8_t s_zones(void *c) { return ((sf_t *)c)->zones; }
static bool s_zrm(void *c, uint8_t zi, uint8_t *m) { *m = ((sf_t *)c)->relay_mask[zi]; return true; }
static bool s_onoff(void *c, uint8_t zi) { return ((sf_t *)c)->onoff[zi]; }
static bool s_tcless(void *c, uint8_t zi) { return ((sf_t *)c)->tc_less[zi]; }
static void s_read(void *c, uint8_t zi, float *t, bool *v)
{
    sf_t *f = c;
    f->reads++;
    *t = f->temp[zi];
    *v = f->valid[zi];
}

static void sf_init(sf_t *f, ctg_sup_hooks_t *h)
{
    memset(f, 0, sizeof(*f));
    f->now = 100000u;
    f->ceiling = 1000.0f;
    f->zones = 3;
    for (int i = 0; i < 4; i++) {
        f->relay_mask[i] = (uint8_t)(1u << i);
        f->temp[i] = 25.0f;
        f->valid[i] = true;
    }
    memset(h, 0, sizeof(*h));
    h->now_ms = s_now;
    h->grant_lost = s_grant_lost;
    h->ceiling_c = s_ceiling;
    h->thermo_count = s_zones;
    h->zone_relay_mask = s_zrm;
    h->zone_is_onoff = s_onoff;
    h->zone_tc_less_onoff = s_tcless;
    h->read_temp = s_read;
    h->ctx = f;
}

void run_test_ct_gcal_supervise(void)
{
    TEST_SECTION("ct_gcal_supervise -- relay-on supervision, both modes");
    sf_t f;
    ctg_sup_hooks_t h;
    ctg_supervise_t sv;
    ctg_view_t v;

    sf_init(&f, &h);
    memset(&sv, 0, sizeof(sv));
    memset(&v, 0, sizeof(v));
    TEST_CHECK(ctg_supervise_step(&sv, &v, &h, 0u) == NULL && f.reads == 0, "relays off: nothing supervised, nothing read");

    TEST_CHECK(ctg_supervise_step(&sv, &v, &h, f.now - CGC_POLL_OFF_DEADMAN_MS + 1000u) == NULL, "relays off: a poll within 120 s passes");
    TEST_CHECK(ctg_supervise_step(&sv, &v, &h, f.now - CGC_POLL_OFF_DEADMAN_MS - 1u) != NULL, "relays off: no poll for 120 s aborts (both modes)");
    TEST_CHECK(ctg_supervise_step(&sv, &v, &h, f.now - CGC_POLL_DEADMAN_MS - 1u) == NULL, "relays off: 15 s silence is fine");

    v.relays_on = true; v.relay_mask = 0x02; v.zone_p1 = 2;
    TEST_CHECK(ctg_supervise_step(&sv, &v, &h, f.now) == NULL, "healthy relay-on step passes");
    TEST_CHECK(ctg_supervise_step(&sv, &v, &h, 0u) == NULL, "within the poll period nothing is re-read");

    sf_init(&f, &h); memset(&sv, 0, sizeof(sv));
    f.grant_lost = true;
    TEST_CHECK(ctg_supervise_step(&sv, &v, &h, f.now) != NULL, "heat grant lost aborts");

    sf_init(&f, &h); memset(&sv, 0, sizeof(sv));
    TEST_CHECK(ctg_supervise_step(&sv, &v, &h, f.now - CGC_POLL_DEADMAN_MS - 1u) != NULL, "stale browser poll aborts");
    sf_init(&f, &h); memset(&sv, 0, sizeof(sv));
    TEST_CHECK(ctg_supervise_step(&sv, &v, &h, f.now - 1000u) == NULL, "a recent poll does not");

    sf_init(&f, &h); memset(&sv, 0, sizeof(sv));
    f.temp[1] = 1200.0f;
    TEST_CHECK(ctg_supervise_step(&sv, &v, &h, f.now) != NULL, "watched zone over its ceiling aborts");

    sf_init(&f, &h); memset(&sv, 0, sizeof(sv));
    f.valid[1] = false;
    const char *r = NULL;
    for (int i = 0; i < 20 && !r; i++) {
        r = ctg_supervise_step(&sv, &v, &h, f.now);
        f.now += CGCG_TEMP_POLL_MS;
    }
    TEST_CHECK(r != NULL, "watched zone thermocouple lost aborts");

    sf_init(&f, &h); memset(&sv, 0, sizeof(sv));
    f.temp[0] = 1200.0f; /* zone 1 (relay 0) is not the step's zone and shares no relay */
    TEST_CHECK(ctg_supervise_step(&sv, &v, &h, f.now) == NULL, "an unrelated zone is not watched in CT setup mode");

    sf_init(&f, &h);
    f.relay_mask[0] = 0x02; /* zone 1 shares the energized relay */
    TEST_CHECK((ctg_watch_mask(&v, &h) & 0x03) == 0x03, "a heater zone sharing the energized relay is watched");
    f.onoff[0] = true;
    TEST_CHECK((ctg_watch_mask(&v, &h) & 0x01) == 0, "an ON/OFF zone sharing it is not");

    sf_init(&f, &h);
    v.zone_p1 = 0; v.relay_mask = 0x04;
    TEST_CHECK(ctg_watch_mask(&v, &h) == 0x04, "single-channel mode: zones on the energized relay");
    v.relay_mask = 0x08;
    f.relay_mask[0] = f.relay_mask[1] = f.relay_mask[2] = 0x01;
    TEST_CHECK(ctg_watch_mask(&v, &h) == 0x07, "single-channel mode, no zone on the relay: every zone");

    sf_init(&f, &h); memset(&sv, 0, sizeof(sv));
    v.zone_p1 = 2; v.relay_mask = 0x02;
    f.tc_less[1] = true; f.valid[1] = false;
    r = NULL;
    for (int i = 0; i < 20 && !r; i++) {
        r = ctg_supervise_step(&sv, &v, &h, f.now);
        f.now += CGCG_TEMP_POLL_MS;
    }
    TEST_CHECK(r == NULL, "a TC-less ON/OFF zone has no temperature to lose");

    cce_t e;
    cce_hooks_t eh;
    memset(&eh, 0, sizeof(eh));
    memset(&e, 0, sizeof(e));
    e.relays_on = true; e.step_count = 2; e.cur = 1;
    e.steps[1].relay = 2; e.steps[1].zone = 1;
    ctg_view_from_cce(&e, &v);
    TEST_CHECK(v.relays_on && v.relay_mask == 0x04 && v.zone_p1 == 2, "view_from_cce: current step's relay bit and 1-based zone");
    e.relays_on = false;
    ctg_view_from_cce(&e, &v);
    TEST_CHECK(!v.relays_on && v.relay_mask == 0 && v.zone_p1 == 0, "view_from_cce: relays off");
}
