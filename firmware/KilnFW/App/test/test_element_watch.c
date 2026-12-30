// Host tests for persist/element_watch.c (AGEFW-1): the pure measurement core. Cases from docs/sim/AGEWATCH_STUDY.md, the C core against the reference
// implementation (docs/sim/data/agewatch/proto1c/cur.py and rules.py, table element_watch_cases.inc written by ew_gen_expected.py), and the sample memory
// against the exact median.
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "../drivers/persist/element_watch.h"

typedef struct {
    float C;
    float r[3];
    uint8_t state, zone;
} ew_exp_t;
typedef struct {
    const char *name;
    int firings;
    const int32_t (*ppm)[3];
    const ew_exp_t *exp;
} ew_case_t;
#include "element_watch_cases.inc"

/* ---- the same integer sample generator as ew_gen_expected.py ---- */
static const int32_t ZG[3] = {1000000, 920000, 1070000};
static uint32_t lcg(uint32_t s) { return (uint32_t)(((uint64_t)s * 1103515245u + 12345u) & 0x7fffffffu); }

static void gen_zone(element_watch_t *w, int cs, int k, int z, int32_t ppm)
{
    uint32_t s = (uint32_t)(1000 * cs + 10 * k + z + 1);
    for (int b = 0; b < 6; b++) {
        const int tmid = 250 + 200 * b;
        const int64_t base = 1400 - (1400 * 3 * tmid) / 110000;
        s = lcg(s);
        const int n = 12 + (int)(s % 24);
        for (int i = 0; i < n; i++) {
            s = lcg(s);
            const int t = 150 + 200 * b + (int)((s >> 8) % 200);
            s = lcg(s);
            const int noise = (int)((s >> 8) % 31) - 15;
            int64_t a = base * ZG[z] / 1000000 * ppm / 1000000 + noise;
            a = ((a + 2) / 5) * 5;
            (void)element_watch_sample(w, (uint8_t)z, (float)t, (float)a / 100.0f);
        }
    }
}

static element_watch_t W;

static void run_firing(int cs, int k, const int32_t ppm[3], uint8_t elig, uint8_t have)
{
    element_watch_collect_clear(&W);
    for (int z = 0; z < 3; z++) {
        if (elig & (1u << z)) element_watch_mark_eligible(&W, (uint8_t)z);
        if (have & (1u << z)) gen_zone(&W, cs, k, z, ppm[z]);
    }
    (void)element_watch_firing_end(&W);
}

static void test_reference_cases(void)
{
    TEST_SECTION("C core against cur.py / rules.py: same states, ratios within 0.005");
    for (size_t ci = 0; ci < sizeof(k_cases) / sizeof(k_cases[0]); ci++) {
        const ew_case_t *c = &k_cases[ci];
        element_watch_init(&W);
        int bad_state = 0, bad_ratio = 0;
        for (int k = 0; k < c->firings; k++) {
            run_firing((int)ci, k, c->ppm[k], 0x7u, 0x7u);
            ew_out_t o;
            element_watch_evaluate(&W.rec, &o);
            const ew_exp_t *e = &c->exp[k];
            if (o.state != e->state || (e->state == EW_ST_STEP && o.zone != e->zone) || (e->state == EW_ST_ZONE_WEAKER && o.zone != e->zone)) {
                bad_state++;
                printf("  case %s firing %d: state %u zone %u, reference %u zone %u\n", c->name, k, o.state, o.zone, e->state, e->zone);
            }
            if (W.rec.n_hist > 0 && W.rec.last_ok) {
                const ew_hist_t *h = &W.rec.hist[W.rec.n_hist - 1];
                if (fabsf(h->C - e->C) > 0.005f) bad_ratio++;
                for (int z = 0; z < 3; z++)
                    if (fabsf(h->r[z] - e->r[z]) > 0.005f) bad_ratio++;
            } else if (e->C != 0.0f) {
                bad_ratio++;
            }
        }
        char msg[96];
        snprintf(msg, sizeof(msg), "%s: every firing's state equals the reference", c->name);
        TEST_CHECK(bad_state == 0, msg);
        snprintf(msg, sizeof(msg), "%s: every ratio within 0.005 of the reference", c->name);
        TEST_CHECK(bad_ratio == 0, msg);
    }
}

static ew_out_t after(int cs, int n, const int32_t (*ppm)[3])
{
    element_watch_init(&W);
    for (int k = 0; k < n; k++) run_firing(cs, k, ppm[k], 0x7u, 0x7u);
    ew_out_t o;
    element_watch_evaluate(&W.rec, &o);
    return o;
}

static void test_study_cases(void)
{
    TEST_SECTION("study cases: the states and the numbers shown");
    /* healthy with supply changes -5 / +3 percent: never a text */
    {
        const int32_t v[9][3] = {{1000000, 1000000, 1000000}, {1000000, 1000000, 1000000}, {1000000, 1000000, 1000000}, {950000, 950000, 950000}, {1030000, 1030000, 1030000},
                                 {950000, 950000, 950000}, {1030000, 1030000, 1030000}, {960000, 960000, 960000}, {970000, 970000, 970000}};
        element_watch_init(&W);
        int texts = 0;
        for (int k = 0; k < 9; k++) {
            run_firing(50, k, v[k], 0x7u, 0x7u);
            ew_out_t o;
            element_watch_evaluate(&W.rec, &o);
            if (o.state != EW_ST_NORMAL && o.state != EW_ST_MEASURING) texts++;
        }
        TEST_CHECK(texts == 0, "supply changes of -5 and +3 percent never give a text");
    }
    /* 15 percent ageing over three firings: weaker, 15 percent */
    {
        int32_t a[10][3];
        const int32_t loss[10] = {0, 0, 0, 50000, 100000, 150000, 150000, 150000, 150000, 150000};
        for (int k = 0; k < 10; k++)
            for (int z = 0; z < 3; z++) a[k][z] = 1000000 - loss[k];
        ew_out_t o = after(51, 10, a);
        TEST_CHECK(o.state == EW_ST_WEAKER, "15 percent ageing shows weaker");
        TEST_CHECK(o.percent == 15, "the number is rounded to 5 (15)");
        o = after(51, 5, a);
        TEST_CHECK(o.state == EW_ST_MEASURING && o.counted == 2, "10 percent after two ratios: still measuring, nothing said");
    }
    /* one zone 30 percent weaker: that zone named (two firings) */
    {
        int32_t a[8][3];
        for (int k = 0; k < 8; k++)
            for (int z = 0; z < 3; z++) a[k][z] = (z == 0 && k >= 3) ? 880000 : 1000000; /* step is 0.88: above the step level 0.85, below the zone level */
        for (int k = 6; k < 8; k++) a[k][0] = 700000;
        ew_out_t o = after(52, 8, a);
        TEST_CHECK(o.state == EW_ST_STEP && o.zone == 0, "a drop to 70 percent in one firing is a step in that zone");
        TEST_CHECK(o.percent == 30, "30 percent");
        int32_t b[8][3];
        for (int k = 0; k < 8; k++)
            for (int z = 0; z < 3; z++) b[k][z] = (z == 2 && k >= 3) ? 880000 : 1000000;
        o = after(53, 8, b);
        TEST_CHECK(o.state == EW_ST_ZONE_WEAKER && o.zone == 2 && o.percent == 10, "one zone 12 percent weak for several firings: named, 10 percent (rounded to 5)");
    }
    /* element failure: zone keeps half */
    {
        int32_t a[6][3];
        for (int k = 0; k < 6; k++)
            for (int z = 0; z < 3; z++) a[k][z] = (z == 1 && k >= 4) ? 500000 : 1000000;
        ew_out_t o = after(54, 6, a);
        TEST_CHECK(o.state == EW_ST_STEP && o.zone == 1 && o.percent == 50, "element failure: step in zone 2, 50 percent");
    }
    /* new elements after weak ones: stronger */
    {
        int32_t a[10][3];
        for (int k = 0; k < 10; k++)
            for (int z = 0; z < 3; z++) a[k][z] = k < 6 ? 800000 : 1000000;
        ew_out_t o = after(55, 10, a);
        TEST_CHECK(o.state == EW_ST_STRONGER, "new elements after weak ones read stronger");
        TEST_CHECK(o.percent >= 20 && o.percent <= 25, "about 22 percent");
    }
    /* swapped sensors */
    {
        int32_t a[8][3];
        for (int k = 0; k < 8; k++) {
            a[k][0] = k >= 5 ? 1250000 : 1000000;
            a[k][1] = k >= 5 ? 800000 : 1000000;
            a[k][2] = 1000000;
        }
        ew_out_t o = after(56, 6, a);
        TEST_CHECK(o.state == EW_ST_WIRING, "two zones moving in opposite directions: wiring changed");
    }
    /* measuring n/3 */
    {
        int32_t a[6][3];
        for (int k = 0; k < 6; k++)
            for (int z = 0; z < 3; z++) a[k][z] = 1000000;
        ew_out_t o = after(57, 2, a);
        TEST_CHECK(o.state == EW_ST_MEASURING && o.counted == 2 && o.needed == 3 && o.stage == 0, "measuring 2 of 3");
        o = after(57, 4, a);
        TEST_CHECK(o.state == EW_ST_MEASURING && o.counted == 1 && o.needed == 3 && o.stage == 1, "first result after three more");
        o = after(57, 6, a);
        TEST_CHECK(o.state == EW_ST_NORMAL, "normal after the third ratio");
    }
}

static void test_sensor_events(void)
{
    TEST_SECTION("sensor added and removed, a zone with no result, one- and two-zone kilns");
    const int32_t one[3] = {1000000, 1000000, 1000000};
    /* sensor added later: zone 2 starts its own record, no flags */
    element_watch_init(&W);
    for (int k = 0; k < 9; k++) {
        const uint8_t m = k < 3 ? 0x3u : 0x7u;
        run_firing(60, k, one, m, m);
    }
    ew_out_t o;
    element_watch_evaluate(&W.rec, &o);
    TEST_CHECK(o.state == EW_ST_NORMAL, "sensor added later: no flag");
    TEST_CHECK(W.rec.zone[2].has_ref && W.rec.zone[2].n_cand == 3, "the new zone's own references started at its first firing");
    /* sensor removed: pauses that zone, no flags, no no-result text */
    element_watch_init(&W);
    for (int k = 0; k < 9; k++) {
        const uint8_t m = k < 4 ? 0x7u : 0x5u;
        run_firing(61, k, one, m, m);
    }
    element_watch_evaluate(&W.rec, &o);
    TEST_CHECK(o.state == EW_ST_NORMAL, "sensor removed: the zone pauses, no flag");
    /* eligible zone with no samples in the last firing: no result for that zone */
    element_watch_init(&W);
    for (int k = 0; k < 8; k++) run_firing(62, k, one, 0x7u, k < 7 ? 0x7u : 0x5u);
    element_watch_evaluate(&W.rec, &o);
    TEST_CHECK(o.state == EW_ST_NO_RESULT && o.zone == 1, "a zone with a sensor and no measurement in the last firing: no result for that zone");
    /* one-zone kiln */
    element_watch_init(&W);
    for (int k = 0; k < 3; k++) run_firing(63, k, one, 0x1u, 0x1u);
    for (int k = 3; k < 6; k++) run_firing(63, k, one, 0x1u, 0x1u);
    element_watch_evaluate(&W.rec, &o);
    TEST_CHECK(o.state == EW_ST_NORMAL, "one-zone kiln: steady, normal");
    const int32_t half[3] = {500000, 1000000, 1000000};
    run_firing(63, 6, half, 0x1u, 0x1u);
    element_watch_evaluate(&W.rec, &o);
    TEST_CHECK(o.state == EW_ST_STEP && o.zone == 0 && o.percent == 50, "one-zone kiln: the element halves, step after that firing");
    /* one-zone kiln, slow ageing: no step, the kiln figure says weaker */
    element_watch_init(&W);
    int32_t ag[10][3];
    const int32_t lossz[10] = {0, 0, 0, 40000, 80000, 120000, 150000, 150000, 150000, 150000};
    for (int k = 0; k < 10; k++) ag[k][0] = 1000000 - lossz[k];
    for (int k = 0; k < 10; k++) run_firing(64, k, ag[k], 0x1u, 0x1u);
    element_watch_evaluate(&W.rec, &o);
    TEST_CHECK(o.state == EW_ST_WEAKER && o.percent == 15, "one-zone kiln: slow 15 percent ageing is weaker, not a step");
    /* two-zone kiln */
    element_watch_init(&W);
    for (int k = 0; k < 6; k++) run_firing(65, k, one, 0x3u, 0x3u);
    element_watch_evaluate(&W.rec, &o);
    TEST_CHECK(o.state == EW_ST_NORMAL, "two-zone kiln: normal");
    const int32_t z2[3] = {1000000, 600000, 1000000};
    run_firing(65, 6, z2, 0x3u, 0x3u);
    element_watch_evaluate(&W.rec, &o);
    TEST_CHECK(o.state == EW_ST_STEP && o.zone == 1 && o.percent == 40, "two-zone kiln: zone 2 drops to 60 percent: step in zone 2");
    /* no sensor in the firing at all: nothing recorded */
    element_watch_init(&W);
    element_watch_collect_clear(&W);
    TEST_CHECK(!element_watch_firing_end(&W), "a firing without any sensor changes nothing");
    element_watch_evaluate(&W.rec, &o);
    TEST_CHECK(o.state == EW_ST_NONE, "no record, no sensor: nothing to say");
}

/* one firing with the same current in every sample of the bands [b0, b1) */
static void flat(int nz, float a0, float a1, float a2, int b0, int b1)
{
    const float a[3] = {a0, a1, a2};
    element_watch_collect_clear(&W);
    for (int z = 0; z < nz; z++) {
        element_watch_mark_eligible(&W, (uint8_t)z);
        for (int b = b0; b < b1; b++)
            for (int i = 0; i < 20; i++) (void)element_watch_sample(&W, (uint8_t)z, 160.0f + 200.0f * (float)b, a[z]);
    }
    (void)element_watch_firing_end(&W);
}

static ew_out_t now_state(void)
{
    ew_out_t o;
    element_watch_evaluate(&W.rec, &o);
    return o;
}

static void test_odd_firings(void)
{
    TEST_SECTION("a dead element, odd first firings, short runs, a new sensor factor, the one-zone step rule");
    /* the safety processor reports exactly 0 A at or below the sensor's zero point */
    element_watch_init(&W);
    for (int k = 0; k < 6; k++) flat(3, 14.0f, 14.0f, 14.0f, 0, 6);
    flat(3, 14.0f, 0.0f, 14.0f, 0, 6);
    ew_out_t o = now_state();
    TEST_CHECK(o.state == EW_ST_STEP && o.zone == 1 && o.percent == 100, "a zone with no current at all: step, 100 percent");
    element_watch_init(&W);
    for (int k = 0; k < 6; k++) flat(1, 14.0f, 0.0f, 0.0f, 0, 6);
    flat(1, 0.0f, 0.0f, 0.0f, 0, 6);
    o = now_state();
    TEST_CHECK(o.state == EW_ST_STEP && o.zone == 0 && o.percent == 100, "one-zone kiln, no current: step, 100 percent");
    /* short test runs are no reference */
    element_watch_init(&W);
    for (int k = 0; k < 3; k++) flat(3, 14.0f, 14.0f, 14.0f, 0, 1);
    TEST_CHECK(W.rec.zone[0].n_cand == 0 && now_state().state == EW_ST_NONE, "runs that met one band only are not reference firings");
    for (int k = 0; k < 6; k++) flat(3, 14.0f, 14.0f, 14.0f, 0, 6);
    TEST_CHECK(now_state().state == EW_ST_NORMAL, "and six full firings later there is a result");
    /* a breaker off in the first firing */
    element_watch_init(&W);
    flat(3, 14.0f, 0.0f, 14.0f, 0, 6);
    TEST_CHECK(W.rec.zone[1].n_cand == 0 && W.rec.zone[0].n_cand == 1, "no current in the first firing: no reference candidate for that zone");
    /* a sensor factor twice too large in the first firing, corrected before the second: the factor comes with it (element_watch_set_cal), all three count.
     * The same currents WITHOUT a new factor are a loss right after the first firing (test_loss_after_first). */
    element_watch_init(&W);
    for (int z = 0; z < 3; z++) (void)element_watch_set_cal(&W, (uint8_t)z, 200.0f);
    flat(3, 28.0f, 28.0f, 28.0f, 0, 6);
    for (int z = 0; z < 3; z++) (void)element_watch_set_cal(&W, (uint8_t)z, 100.0f);
    flat(3, 14.0f, 14.0f, 14.0f, 0, 2);
    flat(3, 14.0f, 14.0f, 14.0f, 0, 2);
    TEST_CHECK(W.rec.zone[0].has_ref && W.rec.zone[0].n_cand == 3, "a corrected sensor factor: the first firing counts too");
    for (int k = 0; k < 4; k++) flat(3, 14.0f, 14.0f, 14.0f, 0, 6);
    TEST_CHECK(now_state().state == EW_ST_NORMAL, "and the kiln is normal");
    /* a low first firing, cool second and third: dropped, one more is measured */
    element_watch_init(&W);
    flat(3, 7.0f, 7.0f, 7.0f, 0, 6);
    flat(3, 14.0f, 14.0f, 14.0f, 0, 2);
    flat(3, 14.0f, 14.0f, 14.0f, 0, 2);
    TEST_CHECK(!W.rec.zone[0].has_ref && W.rec.zone[0].n_cand == 2 && now_state().counted == 2, "the odd reference firing is dropped, one more is measured");
    for (int k = 0; k < 4; k++) flat(3, 14.0f, 14.0f, 14.0f, 0, 6);
    TEST_CHECK(now_state().state == EW_ST_NORMAL, "the reference is the two firings that agree and the next one: normal");
    /* three that all differ (breakers switched on one after the other): the oldest goes, it settles */
    element_watch_init(&W);
    flat(1, 7.0f, 0.0f, 0.0f, 0, 6);
    flat(1, 10.5f, 0.0f, 0.0f, 0, 6);
    for (int k = 0; k < 6; k++) flat(1, 14.0f, 0.0f, 0.0f, 0, 6);
    TEST_CHECK(W.rec.zone[0].has_ref && now_state().state == EW_ST_NORMAL && fabsf(W.rec.hist[0].C - 1.0f) < 0.01f, "two odd firings first: the reference still settles on the steady ones");
    /* a short run after a step does not hide it */
    element_watch_init(&W);
    for (int k = 0; k < 6; k++) flat(3, 14.0f, 14.0f, 14.0f, 0, 6);
    flat(3, 14.0f, 7.0f, 14.0f, 0, 6);
    flat(3, 14.0f, 7.0f, 14.0f, 0, 1);
    o = now_state();
    TEST_CHECK(o.state == EW_ST_STEP && o.zone == 1 && o.percent == 50, "a short run without a ratio leaves the last result");
    /* a new sensor factor: 15 percent aged elements stay 15 percent aged when the heater test rewrites the factor */
    element_watch_init(&W);
    for (int z = 0; z < 3; z++) TEST_CHECK(!element_watch_set_cal(&W, (uint8_t)z, 100.0f), "the first factor is taken over, nothing to move");
    for (int k = 0; k < 3; k++) flat(3, 14.0f, 14.0f, 14.0f, 0, 6);
    for (int k = 0; k < 4; k++) flat(3, 11.9f, 11.9f, 11.9f, 0, 6);
    TEST_CHECK(now_state().state == EW_ST_WEAKER && now_state().percent == 15, "15 percent aged");
    for (int z = 0; z < 3; z++) TEST_CHECK(element_watch_set_cal(&W, (uint8_t)z, 100.0f / 0.85f), "a new factor is taken over");
    TEST_CHECK(!element_watch_set_cal(&W, 0, 100.0f / 0.85f), "the same factor again: nothing");
    TEST_CHECK(!element_watch_set_cal(&W, 0, 0.0f) && !element_watch_set_cal(&W, 0, NAN), "an unknown factor: nothing");
    for (int k = 0; k < 4; k++) flat(3, 14.0f, 14.0f, 14.0f, 0, 6);
    TEST_CHECK(now_state().state == EW_ST_WEAKER && now_state().percent == 15, "still 15 percent aged after the factor changed");
    /* L1 (review 2): the supply alone. Reference at 0.95, later firings at 1.03 (ratio 1.084): no text; a real 15 percent gain still shown */
    element_watch_init(&W);
    for (int k = 0; k < 3; k++) flat(3, 14.0f * 0.95f, 14.0f * 0.95f, 14.0f * 0.95f, 0, 6);
    for (int k = 0; k < 5; k++) flat(3, 14.0f * 1.03f, 14.0f * 1.03f, 14.0f * 1.03f, 0, 6);
    TEST_CHECK(now_state().state == EW_ST_NORMAL, "supply from 0.95 to 1.03 after the reference: no text");
    element_watch_init(&W);
    for (int k = 0; k < 3; k++) flat(3, 14.0f * 0.95f, 14.0f * 0.95f, 14.0f * 0.95f, 0, 6);
    for (int k = 0; k < 5; k++) flat(3, 14.0f * 0.95f * 1.15f, 14.0f * 0.95f * 1.15f, 14.0f * 0.95f * 1.15f, 0, 6);
    TEST_CHECK(now_state().state == EW_ST_STRONGER, "a real 15 percent gain is still shown");
    /* one zone, 8 percent aged, supply from +3 to -5 percent: 0.948 then 0.874 is no step; the quarter lost is */
    element_watch_init(&W);
    for (int k = 0; k < 3; k++) flat(1, 14.0f, 0.0f, 0.0f, 0, 6);
    for (int k = 0; k < 4; k++) flat(1, 14.0f * 0.92f * 1.03f, 0.0f, 0.0f, 0, 6);
    flat(1, 14.0f * 0.92f * 0.95f, 0.0f, 0.0f, 0, 6);
    TEST_CHECK(now_state().state != EW_ST_STEP, "a supply change on a slightly aged element is not a step");
    flat(1, 14.0f * 0.92f * 1.03f * 0.75f, 0.0f, 0.0f, 0, 6);
    TEST_CHECK(now_state().state == EW_ST_STEP, "a quarter of the element lost is, even at the high supply");
}

static void test_loss_while_measuring(void)
{
    TEST_SECTION("a loss while the reference is measured, odd first firings, slow ageing far down, losses of different size, a repaired zone");
    /* an element that halves at the third firing: never 'measuring 2 of 3' (or 'normal') for ever */
    for (int nz = 1; nz <= 3; nz++) {
        element_watch_init(&W);
        for (int k = 0; k < 2; k++) flat(nz, 14.0f, 14.0f, 14.0f, 0, 6);
        flat(nz, 7.0f, 14.0f, 14.0f, 0, 6);
        TEST_CHECK(now_state().state == EW_ST_MEASURING, "one low firing: measured again");
        for (int k = 0; k < 6; k++) {
            flat(nz, 7.0f, 14.0f, 14.0f, 0, 6);
            const ew_out_t o = now_state();
            TEST_CHECK(o.state == EW_ST_STEP && o.zone == 0 && o.percent == 50, "the second and every later one: a step in that zone, 50 percent");
        }
        /* dead at the third firing */
        element_watch_init(&W);
        for (int k = 0; k < 2; k++) flat(nz, 14.0f, 14.0f, 14.0f, 0, 6);
        flat(nz, 0.0f, 14.0f, 14.0f, 0, 6);
        TEST_CHECK(now_state().state == EW_ST_NO_RESULT && now_state().zone == 0, "no current at all once: no result for that zone");
        flat(nz, 0.0f, 14.0f, 14.0f, 0, 6);
        TEST_CHECK(now_state().state == EW_ST_STEP && now_state().zone == 0 && now_state().percent == 100, "twice: a step, 100 percent");
        /* dead from the start: nothing to compare with, but never 'normal' */
        element_watch_init(&W);
        for (int k = 0; k < 8; k++) flat(nz, 0.0f, 14.0f, 14.0f, 0, 6);
        TEST_CHECK(now_state().state == EW_ST_NO_RESULT && now_state().zone == 0, "dead from the first firing: no result for that zone, not normal");
        /* two odd firings first, then a healthy kiln */
        element_watch_init(&W);
        for (int k = 0; k < 2; k++) flat(nz, 7.0f, 7.0f, 7.0f, 0, 6);
        for (int k = 0; k < 7; k++) flat(nz, 14.0f, 14.0f, 14.0f, 0, 6);
        TEST_CHECK(now_state().state == EW_ST_NORMAL && fabsf(W.rec.hist[0].C - 1.0f) < 0.01f, "the first two firings low, then healthy: the reference settles on the healthy ones");
        /* slow ageing to 65 percent is not a broken element */
        element_watch_init(&W);
        for (int k = 0; k < 3; k++) flat(nz, 14.0f, 14.0f, 14.0f, 0, 6);
        int steps = 0;
        for (int k = 1; k <= 18; k++) {
            const float a = 14.0f * (1.0f - 0.02f * (float)k);
            flat(nz, a, a, a, 0, 6);
            if (now_state().state == EW_ST_STEP) steps++;
        }
        TEST_CHECK(steps == 0 && now_state().state == EW_ST_WEAKER, "all zones ageing slowly by a third: weaker, never a step");
    }
    /* two zones losing by different amounts are no swapped sensors */
    element_watch_init(&W);
    for (int k = 0; k < 6; k++) flat(3, 14.0f, 14.0f, 14.0f, 0, 6);
    for (int k = 0; k < 5; k++) {
        flat(3, 7.0f, 10.5f, 14.0f, 0, 6);
        TEST_CHECK(now_state().state == EW_ST_STEP && now_state().zone == 0, "zones at 50 and 75 percent: a step in the worst zone, not 'sensors swapped'");
    }
    /* one bad firing, then good again */
    element_watch_init(&W);
    for (int k = 0; k < 6; k++) flat(3, 14.0f, 14.0f, 14.0f, 0, 6);
    flat(3, 0.0f, 14.0f, 14.0f, 0, 6);
    flat(3, 14.0f, 14.0f, 14.0f, 0, 6);
    TEST_CHECK(now_state().state == EW_ST_NORMAL, "a breaker off for one firing: normal after the next one");
    flat(3, 14.0f * 0.95f, 14.0f, 14.0f, 0, 6);
    flat(3, 14.0f * 0.89f, 14.0f, 14.0f, 0, 6);
    TEST_CHECK(now_state().state == EW_ST_NORMAL, "0.95 then 0.89 against the others: the mean is above the level, nothing said");
    flat(3, 14.0f * 0.87f, 14.0f, 14.0f, 0, 6);
    TEST_CHECK(now_state().state == EW_ST_ZONE_WEAKER && now_state().zone == 0, "0.89 then 0.87: that zone is weaker");
    element_watch_clear_zone(&W, 0);
    TEST_CHECK((W.rec.dark & 1u) == 0u && (W.rec.stepped & 1u) == 0u, "a zone starting again keeps no flags");
}

/* The loss comes right after the first good firing: the first candidate is the good one, it must not be dropped as the odd one. */
static void test_loss_after_first(void)
{
    TEST_SECTION("a loss from the second firing on is shown, a healthy or repaired kiln is not blamed");
    static const int32_t left[4] = {800000, 700000, 500000, 750000};
    for (int nz = 1; nz <= 3; nz++)
        for (int l = 0; l < 4; l++) {
            element_watch_init(&W);
            int first = 0;
            ew_out_t o;
            for (int k = 0; k < 9; k++) {
                const int32_t p[3] = {k == 0 ? 1000000 : left[l], 1000000, 1000000};
                run_firing(90 + l, k, p, (uint8_t)((1u << nz) - 1u), (uint8_t)((1u << nz) - 1u));
                element_watch_evaluate(&W.rec, &o);
                if (!first && o.state >= EW_ST_WEAKER) first = k + 1;
            }
            char msg[112];
            snprintf(msg, sizeof(msg), "%d zones, %d percent left from firing 2: shown at firing %d, still shown at firing 9", nz, (int)(left[l] / 10000), first);
            TEST_CHECK(first == 3 && o.state >= EW_ST_WEAKER && o.state != EW_ST_STRONGER, msg);
        }
    /* supply 1.03 in the first firing, 0.95 in all later ones: the largest healthy fall; and one bad second firing */
    static const int32_t healthy[2][3] = {{1030000, 950000, 950000}, {1030000, 500000, 950000}};
    for (int c = 0; c < 2; c++) {
        element_watch_init(&W);
        int texts = 0;
        for (int k = 0; k < 9; k++) {
            const int32_t v = k < 3 ? healthy[c][k] : 950000;
            const int32_t p[3] = {v, v, v};
            run_firing(95, k, p, 0x1u, 0x1u);
            ew_out_t o;
            element_watch_evaluate(&W.rec, &o);
            if (o.state != EW_ST_NORMAL && o.state != EW_ST_MEASURING) texts++;
        }
        TEST_CHECK(W.rec.zone[0].n_cand == 3, "the reference is made of three firings, not of the first alone");
        TEST_CHECK(texts == 0 && W.rec.zone[0].has_ref, c ? "one bad second firing: no text" : "supply 1.03 then 0.95: no text");
    }
}

/* Two zones, one of them loses 25 percent slowly, reference at a low supply, later firings at a high one: the mean of the two hides it. */
static void test_two_zone_weaker(void)
{
    TEST_SECTION("two zones: the weaker one is named whatever the supply does");
    static const int32_t part[8] = {0, 0, 0, 62500, 125000, 187500, 250000, 250000};
    for (int c = 0; c < 2; c++) {
        element_watch_init(&W);
        ew_out_t o;
        int texts = 0;
        for (int k = 0; k < 8; k++) {
            const int32_t s = k < 3 ? 950 : 1030;
            const int32_t p[3] = {(1000000 - (c == 0 ? part[k] : 0)) / 1000 * s, 1000 * s, 1000 * s};
            run_firing(98, k, p, 0x3u, 0x3u);
            element_watch_evaluate(&W.rec, &o);
            if (o.state != EW_ST_NORMAL && o.state != EW_ST_MEASURING) texts++;
        }
        if (c == 0) TEST_CHECK(o.state == EW_ST_ZONE_WEAKER && o.zone == 0 && o.percent == 25, "zone 1 weaker, 25 percent");
        else TEST_CHECK(texts == 0, "both healthy: no text");
    }
    /* zone 1 was measured with half its element dead and is repaired: zone 2 did not change and must not be called weak */
    element_watch_init(&W);
    int blamed = 0;
    for (int k = 0; k < 9; k++) {
        const int32_t p[3] = {k < 3 ? 500000 : 1000000, 1000000, 1000000};
        run_firing(99, k, p, 0x3u, 0x3u);
        ew_out_t o;
        element_watch_evaluate(&W.rec, &o);
        if (o.state == EW_ST_ZONE_WEAKER || o.state == EW_ST_STEP) blamed++;
    }
    TEST_CHECK(blamed == 0, "the other zone was repaired: the unchanged zone is not named");
}

/* The card and the LCD count one row of six firings ("5 of 6"): both rounds need three, and the seventh state is a result. */
static void test_measuring_row(void)
{
    TEST_SECTION("measuring: 1 to 5 of 6, then a result");
    for (int nz = 1; nz <= 3; nz++) {
        element_watch_init(&W);
        int ok = 1;
        for (int k = 0; k < 6; k++) {
            const int32_t p[3] = {1000000, 1000000, 1000000};
            run_firing(96, k, p, (uint8_t)((1u << nz) - 1u), (uint8_t)((1u << nz) - 1u));
            ew_out_t o;
            element_watch_evaluate(&W.rec, &o);
            if (k < 5 && (o.state != EW_ST_MEASURING || o.needed != 3u || o.counted + (o.stage ? 3 : 0) != k + 1)) ok = 0;
            if (k == 5 && o.state != EW_ST_NORMAL) ok = 0;
        }
        TEST_CHECK(ok, "the count rises by one per firing and the first result is there after the sixth");
    }
}

static void test_swap_rise(void)
{
    TEST_SECTION("swapped sensors with a low supply: the zone that reads more rose by 9 percent only");
    element_watch_init(&W);
    ew_out_t o;
    for (int k = 0; k < 5; k++) {
        const int32_t a[3] = {1000000, 1000000, 1000000}, b[3] = {1092000, 772800, 920000}; /* x1.187 and x0.84 at a supply of 0.92 */
        run_firing(97, k, k < 4 ? a : b, 0x7u, 0x7u);
    }
    element_watch_evaluate(&W.rec, &o);
    TEST_CHECK(o.state == EW_ST_WIRING, "named as wiring, not as a failed element");
}

static void test_rules_boundaries(void)
{
    TEST_SECTION("thresholds sit where rules.py puts them");
    int32_t a[8][3];
    /* weaker at exactly 0.92 of the median of three; 0.93 is not */
    for (int k = 0; k < 8; k++)
        for (int z = 0; z < 3; z++) a[k][z] = k < 3 ? 1000000 : 912000;
    ew_out_t o = after(70, 8, a);
    TEST_CHECK(o.state == EW_ST_WEAKER, "0.912 is weaker");
    for (int k = 0; k < 8; k++)
        for (int z = 0; z < 3; z++) a[k][z] = k < 3 ? 1000000 : 935000;
    o = after(70, 8, a);
    TEST_CHECK(o.state == EW_ST_NORMAL, "0.935 is normal");
    for (int k = 0; k < 8; k++)
        for (int z = 0; z < 3; z++) a[k][z] = k < 3 ? 1000000 : 1110000;
    o = after(70, 8, a);
    TEST_CHECK(o.state == EW_ST_STRONGER, "1.11 is stronger");
    for (int k = 0; k < 8; k++)
        for (int z = 0; z < 3; z++) a[k][z] = k < 3 ? 1000000 : 1090000;
    o = after(70, 8, a);
    TEST_CHECK(o.state == EW_ST_NORMAL, "1.09 is normal (the supply alone can make 1.08)");
    /* a faulted firing is not passed in: history does not move without firing_end; clear drops everything */
    element_watch_clear_record(&W);
    element_watch_evaluate(&W.rec, &o);
    TEST_CHECK(o.state == EW_ST_NONE, "Measure again: nothing left");
}

static void test_zones_together(void)
{
    TEST_SECTION("two zones failing together, and one zone starting again");
    int32_t a[8][3];
    for (int k = 0; k < 8; k++)
        for (int z = 0; z < 3; z++) a[k][z] = (k >= 5 && z < 2) ? 600000 : 1000000;
    ew_out_t o = after(80, 6, a); /* firing 6: zones 0 and 1 at 0.60 whatever the supply */
    TEST_CHECK(o.state == EW_ST_STEP && o.zones == 0x3u && o.percent == 40, "two zones at 0.60 together: both are named in the mask, 40 percent");
    for (int k = 0; k < 8; k++)
        for (int z = 0; z < 3; z++) a[k][z] = (k >= 5) ? 600000 : 1000000;
    o = after(81, 6, a);
    TEST_CHECK(o.state == EW_ST_STEP && o.zones == 0x7u, "all three zones at 0.60: a step in every zone (the supply cannot do that)");
    for (int k = 0; k < 8; k++)
        for (int z = 0; z < 3; z++) a[k][z] = (k >= 5) ? 800000 : 1000000;
    o = after(82, 6, a);
    TEST_CHECK(o.state != EW_ST_STEP, "all three zones at 0.80 together is not a step (a supply or kiln-wide effect)");
    /* one zone starting again: its record is gone, the others keep theirs */
    int32_t g[6][3];
    for (int k = 0; k < 6; k++)
        for (int z = 0; z < 3; z++) g[k][z] = 1000000;
    (void)after(83, 6, g);
    element_watch_clear_zone(&W, 1);
    TEST_CHECK(!W.rec.zone[1].has_ref && W.rec.zone[0].has_ref && W.rec.zone[2].has_ref && W.rec.hist[0].r[1] == 0.0f, "clear_zone: only that zone's reference and ratios go");
}

static void test_sample_rules(void)
{
    TEST_SECTION("sample rules: bands, minimum count, bounds");
    element_watch_init(&W);
    TEST_CHECK(!element_watch_sample(&W, 0, 100.0f, 10.0f), "below the first band: not counted");
    TEST_CHECK(!element_watch_sample(&W, 0, 1350.0f, 10.0f), "at the top edge: not counted");
    TEST_CHECK(!element_watch_sample(&W, 3, 500.0f, 10.0f), "a fourth zone: not counted");
    TEST_CHECK(!element_watch_sample(&W, 0, NAN, 10.0f) && !element_watch_sample(&W, 0, 500.0f, NAN), "NaN not counted");
    TEST_CHECK(!element_watch_sample(&W, 0, 500.0f, -1.0f), "negative current not counted");
    TEST_CHECK(element_watch_sample(&W, 0, 150.0f, 10.0f) && element_watch_sample(&W, 0, 1349.0f, 10.0f), "both ends of the range count");
    for (int i = 0; i < 6; i++) (void)element_watch_sample(&W, 0, 160.0f, 12.0f);
    TEST_CHECK(isnan(element_watch_band_median(&W.col[0][0])), "7 samples: not a band");
    (void)element_watch_sample(&W, 0, 160.0f, 12.0f);
    TEST_CHECK(fabsf(element_watch_band_median(&W.col[0][0]) - 12.0f) < 0.001f, "8 samples: a band");
    /* one band shared with the reference is not enough */
    element_watch_init(&W);
    for (int k = 0; k < 4; k++) {
        element_watch_collect_clear(&W);
        element_watch_mark_eligible(&W, 0);
        for (int i = 0; i < 20; i++) (void)element_watch_sample(&W, 0, 160.0f, 12.0f);
        if (k < 3) for (int i = 0; i < 20; i++) (void)element_watch_sample(&W, 0, 1000.0f, 11.0f);
        else for (int i = 0; i < 20; i++) (void)element_watch_sample(&W, 0, 1300.0f, 11.0f);
        (void)element_watch_firing_end(&W);
    }
    TEST_CHECK(W.rec.n_hist == 0, "one shared band: no ratio");
}

static void test_decimation(void)
{
    TEST_SECTION("sample memory: 64 values per band, difference to the exact median below 0.5 percent");
    static float all[8000];
    for (int shape = 0; shape < 4; shape++) {
        element_watch_init(&W);
        uint32_t s = 7u + (uint32_t)shape;
        const int N = shape == 3 ? 7000 : 4800; /* 40 h at one sample per 30 s: 4800 */
        for (int i = 0; i < N; i++) {
            const float x = (float)i / (float)N;
            float base = 14.0f;
            if (shape == 0) base = 14.0f * (1.0f - 0.07f * x);                      /* slow loss over the hold */
            else if (shape == 1) base = 14.0f * (1.0f + 0.05f * sinf(12.0f * x));  /* supply swing */
            else if (shape == 2) base = 14.0f * (0.93f + 0.14f * x);               /* slow rise */
            else base = 14.0f * (1.0f - 0.10f * x * x);
            /* noise from a hash of the index (an LCG or xorshift stream sampled at a power-of-two stride is not independent noise) */
            uint32_t hsh = (uint32_t)i * 2654435761u + s;
            hsh ^= hsh >> 16; hsh *= 0x85ebca6bu; hsh ^= hsh >> 13; hsh *= 0xc2b2ae35u; hsh ^= hsh >> 16;
            const float noise = ((float)(hsh % 31u) - 15.0f) * 0.01f;
            const float a = floorf((base + noise) * 100.0f + 0.5f) * 0.01f;
            all[i] = a;
            (void)element_watch_sample(&W, 0, 800.0f, a);
        }
        /* exact median */
        for (int i = 1; i < N; i++) {
            const float v = all[i];
            int j = i - 1;
            while (j >= 0 && all[j] > v) { all[j + 1] = all[j]; j--; }
            all[j + 1] = v;
        }
        const float exact = (N & 1) ? all[N / 2] : 0.5f * (all[N / 2 - 1] + all[N / 2]);
        const float got = element_watch_band_median(&W.col[0][3]);
        char msg[96];
        snprintf(msg, sizeof(msg), "shape %d: %d samples kept at most 64, median %.3f vs exact %.3f", shape, N, got, exact);
        TEST_CHECK(W.col[0][3].n <= EW_BAND_SAMPLES && fabsf(got - exact) / exact < 0.005f, msg);
        printf("  shape %d: difference %.3f percent\n", shape, 100.0f * fabsf(got - exact) / exact);
        TEST_CHECK(W.col[0][3].total == (uint16_t)N, "every arrival is counted");
    }
}

static void test_record_file(void)
{
    TEST_SECTION("record header: seal and validate");
    element_watch_init(&W);
    const int32_t one[3] = {1000000, 1000000, 1000000};
    for (int k = 0; k < 5; k++) run_firing(80, k, one, 0x7u, 0x7u);
    W.rec.zone_hash[0] = 0x1234u;
    ew_rec_t r = W.rec;
    element_watch_seal(&r);
    TEST_CHECK(element_watch_rec_valid(&r, sizeof(r)), "an intact record is valid");
    TEST_CHECK(!element_watch_rec_valid(&r, sizeof(r) - 1), "a short length is invalid");
    ew_rec_t b = r;
    b.zone[0].ref[2] ^= 1u;
    TEST_CHECK(!element_watch_rec_valid(&b, sizeof(b)), "a body change under the stored CRC is invalid");
    b = r;
    b.crc ^= 1u;
    TEST_CHECK(!element_watch_rec_valid(&b, sizeof(b)), "a CRC change is invalid");
    b = r;
    b.version = EW_VERSION + 1u;
    TEST_CHECK(!element_watch_rec_valid(&b, sizeof(b)), "a newer version is invalid");
    b = r;
    b.n_hist = EW_HIST + 1u;
    element_watch_seal(&b);
    TEST_CHECK(!element_watch_rec_valid(&b, sizeof(b)), "a counter out of range is invalid even under a good CRC");
    b = r;
    b.hist[0].C = NAN;
    element_watch_seal(&b);
    TEST_CHECK(!element_watch_rec_valid(&b, sizeof(b)), "a NaN ratio is invalid");
    b = r;
    b.magic ^= 1u;
    TEST_CHECK(!element_watch_rec_valid(&b, sizeof(b)), "a wrong magic is invalid");
    /* history keeps only the last EW_HIST firings */
    for (int k = 5; k < 14; k++) run_firing(80, k, one, 0x7u, 0x7u);
    TEST_CHECK(W.rec.n_hist == EW_HIST && W.rec.n_post == 11, "history is a ring of 5, the counter keeps counting");
}

int main(void)
{
    test_reference_cases();
    test_study_cases();
    test_sensor_events();
    test_odd_firings();
    test_loss_while_measuring();
    test_loss_after_first();
    test_two_zone_weaker();
    test_measuring_row();
    test_swap_rise();
    test_rules_boundaries();
    test_zones_together();
    test_sample_rules();
    test_decimation();
    test_record_file();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures ? 1 : 0;
}
