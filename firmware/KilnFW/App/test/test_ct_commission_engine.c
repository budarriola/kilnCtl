/* Host tests for ct_commission_engine.c -- the CT setup (wizard step 8) state machine. */

#include <math.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/control/ct_commission_engine.h"

typedef struct {
    uint32_t now;
    float zero[3];
    float rise[4][3]; /* mV rise per relay bit per channel while that relay is on */
    uint8_t relay_mask;
    bool relay_on;
    const char *gate;
    bool poll;
    int off_calls, energize_calls, old_calls;
    bool old_saw_relay_on;
    uint32_t t_last_off, t_energize, gap_at_energize;
    int cur_amps_idx;
} fx_t;

static uint32_t f_now(void *c) { return ((fx_t *)c)->now; }
static void f_sample(void *c, float out[3])
{
    fx_t *f = c;
    for (int i = 0; i < 3; i++) {
        out[i] = f->zero[i];
        for (int r = 0; r < 4; r++) {
            if (f->relay_on && ((f->relay_mask >> r) & 1u)) {
                out[i] += f->rise[r][i];
            }
        }
    }
}
static bool f_energize(void *c, uint8_t m)
{
    fx_t *f = c;
    f->energize_calls++;
    f->relay_mask = m;
    f->relay_on = true;
    f->t_energize = f->now;
    f->gap_at_energize = f->now - f->t_last_off;
    return true;
}
static void f_off(void *c)
{
    fx_t *f = c;
    f->relay_on = false;
    f->off_calls++;
    f->t_last_off = f->now;
}
static const char *f_gate(void *c) { return ((fx_t *)c)->gate; }
static bool f_old(void *c, uint8_t ch, float *a, float *z)
{
    fx_t *f = c;
    f->old_calls++;
    f->old_saw_relay_on |= f->relay_on;
    *a = 20.0f + (float)ch;
    *z = 5.0f;
    return true;
}

static void fx_init(fx_t *f, cce_t *e)
{
    memset(f, 0, sizeof(*f));
    f->zero[0] = 10.0f;
    f->zero[1] = 11.0f;
    f->zero[2] = 12.0f;
    f->poll = true;
    cce_hooks_t h = {f_now, f_sample, f_energize, f_off, f_gate, f_old, f};
    cce_init(e, &h);
}

static void run_ms(fx_t *f, cce_t *e, uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 100u) {
        f->now += 100u;
        if (f->poll) {
            cce_poll(e);
        }
        cce_tick(e);
    }
}

#define AMPS 8.0f

/* Auto-drive (heat, amps, next, confirm) until `target`; false when it was not reached. */
static bool drive_to(fx_t *f, cce_t *e, cce_state_t target)
{
    for (uint32_t t = 0; t < 600000u; t += 100u) {
        if (e->state == target) {
            return true;
        }
        switch (e->state) {
        case CCE_AWAIT_PLACE: cce_heat(e); break;
        case CCE_AWAIT_AMPS: cce_submit_amps(e, AMPS); break;
        case CCE_STEP_RESULT: cce_next(e); break;
        case CCE_REVIEW: cce_confirm(e); break;
        case CCE_COMMIT_READY: cce_commit_result(e, true, CCE_FAIL_NONE, ""); break;
        default: break;
        }
        if (e->state == target) {
            return true;
        }
        run_ms(f, e, 100u);
        if (!cce_is_active(e) && e->state != target) {
            return false;
        }
    }
    return e->state == target;
}

static cce_setup_t setup3(void)
{
    cce_setup_t s;
    memset(&s, 0, sizeof(s));
    s.zone_count = 3;
    s.relay_mask[0] = 1;
    s.relay_mask[1] = 2;
    s.relay_mask[2] = 4;
    s.fitted_mask = 7;
    return s;
}

static void identity_rises(fx_t *f)
{
    f->rise[0][0] = 300.0f;
    f->rise[1][1] = 300.0f;
    f->rise[2][2] = 300.0f;
}

static bool starts(fx_t *f, cce_t *e, cce_setup_t s)
{
    return cce_start(e, &s) == NULL && drive_to(f, e, CCE_AWAIT_PLACE);
}

/* run one step from AWAIT_PLACE until it needs the operator (amps -> answered, or a result) */
static bool one_step(fx_t *f, cce_t *e, float amps)
{
    cce_heat(e);
    for (uint32_t t = 0; t < 120000u && e->state != CCE_AWAIT_AMPS && e->state != CCE_STEP_RESULT; t += 100u) {
        run_ms(f, e, 100u);
    }
    if (e->state == CCE_AWAIT_AMPS) {
        cce_submit_amps(e, amps);
    }
    return e->state == CCE_STEP_RESULT;
}

static bool to_review(fx_t *f, cce_t *e, cce_setup_t s, const float *amps)
{
    if (!starts(f, e, s)) {
        return false;
    }
    for (unsigned i = 0; i < e->step_count; i++) {
        if (e->state != CCE_AWAIT_PLACE || !one_step(f, e, amps ? amps[i] : AMPS)) {
            return false;
        }
        cce_next(e);
    }
    return e->state == CCE_REVIEW;
}

void run_test_ct_commission_engine(void)
{
    TEST_SECTION("ct_commission_engine -- CT setup state machine");
    fx_t f;
    cce_t e;
    cce_snapshot_t sn;

    /* Happy path, identity: 3 zones / 3 CTs. */
    fx_init(&f, &e);
    identity_rises(&f);
    TEST_CHECK(to_review(&f, &e, setup3(), NULL), "identity run reaches REVIEW");
    cce_snapshot(&e, &sn);
    TEST_CHECK(!sn.blocked && sn.zone_ct_new[0] == 0 && sn.zone_ct_new[1] == 1 && sn.zone_ct_new[2] == 2, "identity plan, not blocked");
    TEST_CHECK(sn.rows[0].write && sn.rows[1].write && sn.rows[2].write && sn.rows[1].map_slot == 1, "all channels written, map identity");
    TEST_CHECK_NEAR(sn.rows[0].a_fs_new, 1.41421356f * AMPS / 0.3f, 0.05f, "a_fs from the rise");
    TEST_CHECK_NEAR(sn.rows[0].zero_new, 10.0f, 0.01f, "zero from the ZERO state");
    TEST_CHECK(sn.rows[0].have_old && sn.rows[0].a_fs_old == 20.0f, "old values shown");
    TEST_CHECK(cce_confirm(&e) == NULL, "confirm accepted");
    run_ms(&f, &e, 2000u);
    TEST_CHECK(e.state == CCE_SETTLING && !f.relay_on, "settling with relays off");
    run_ms(&f, &e, CGC_SETTLE_MS);
    TEST_CHECK(e.state == CCE_COMMIT_READY && !f.relay_on, "COMMIT_READY after the settle");
    cce_commit_result(&e, true, CCE_FAIL_NONE, "");
    TEST_CHECK(e.state == CCE_DONE, "commit ok -> DONE");

    fx_init(&f, &e);
    identity_rises(&f);
    TEST_CHECK(starts(&f, &e, setup3()), "start");
    cce_heat(&e);
    TEST_CHECK(drive_to(&f, &e, CCE_AWAIT_AMPS), "step 0 reaches AWAIT_AMPS");
    cce_commit_result(&e, true, CCE_FAIL_NONE, "");
    TEST_CHECK(e.state == CCE_AWAIT_AMPS, "commit_result ignored outside COMMIT_READY");

    /* Failed commit keeps the kind and the text. */
    fx_init(&f, &e);
    identity_rises(&f);
    to_review(&f, &e, setup3(), NULL);
    cce_confirm(&e);
    TEST_CHECK(drive_to(&f, &e, CCE_COMMIT_READY) || e.state == CCE_DONE, "reach commit ready");
    fx_init(&f, &e);
    identity_rises(&f);
    to_review(&f, &e, setup3(), NULL);
    cce_confirm(&e);
    run_ms(&f, &e, 8000u);
    cce_commit_result(&e, false, CCE_FAIL_REJECTED, "bad value");
    cce_snapshot(&e, &sn);
    TEST_CHECK(e.state == CCE_FAILED && sn.fail_kind == CCE_FAIL_REJECTED && strstr(sn.reason, "bad value"), "failed commit reported");

    /* Permuted. */
    fx_init(&f, &e);
    f.rise[0][2] = 300.0f;
    f.rise[1][0] = 300.0f;
    f.rise[2][1] = 300.0f;
    TEST_CHECK(to_review(&f, &e, setup3(), NULL), "permuted reaches REVIEW");
    cce_snapshot(&e, &sn);
    TEST_CHECK(!sn.blocked && sn.zone_ct_new[0] == 2 && sn.zone_ct_new[1] == 0 && sn.zone_ct_new[2] == 1, "permuted zone map");
    TEST_CHECK(sn.rows[2].map_slot == 0 && sn.rows[0].map_slot == 1 && sn.rows[1].map_slot == 2, "map slot = lowest winning relay");

    /* Zero out of range. */
    fx_init(&f, &e);
    f.zero[1] = 250.0f;
    cce_setup_t s3 = setup3();
    TEST_CHECK(cce_start(&e, &s3) == NULL, "start");
    run_ms(&f, &e, CCE_ZERO_MS + 500u);
    TEST_CHECK(e.state == CCE_FAILED && f.energize_calls == 0, "zero outside +-200 mV fails");

    /* NO_CT boundary 19 / 20 mV. */
    fx_init(&f, &e);
    f.rise[0][0] = 19.0f;
    starts(&f, &e, setup3());
    one_step(&f, &e, AMPS);
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.steps[0].status == CCE_ST_NO_CT, "19 mV rise is NO_CT");
    fx_init(&f, &e);
    f.rise[0][0] = 20.0f;
    f.zero[0] = 10.0f;
    starts(&f, &e, setup3());
    cce_heat(&e);
    drive_to(&f, &e, CCE_AWAIT_AMPS);
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.steps[0].status == CCE_ST_OK && sn.steps[0].ch == 0, "20 mV rise attributes (a_fs may still be out of range)");

    /* Ambiguity: exactly 0.5 x winner is ambiguous, just under is fine. */
    fx_init(&f, &e);
    f.rise[0][0] = 100.0f;
    f.rise[0][1] = 50.0f;
    starts(&f, &e, setup3());
    cce_heat(&e);
    drive_to(&f, &e, CCE_STEP_RESULT);
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.steps[0].status == CCE_ST_AMBIGUOUS && !f.relay_on, "0.5 ratio is AMBIGUOUS, relays off, no amps asked");
    fx_init(&f, &e);
    f.rise[0][0] = 100.0f;
    f.rise[0][1] = 49.0f;
    starts(&f, &e, setup3());
    cce_heat(&e);
    drive_to(&f, &e, CCE_AWAIT_AMPS);
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.steps[0].status == CCE_ST_OK && sn.steps[0].ch == 0, "just under 0.5 is a clear winner");

    /* Ambiguous step left alone blocks the review; skipping it leaves the zone without a CT. */
    fx_init(&f, &e);
    identity_rises(&f);
    f.rise[1][0] = 200.0f; /* relay 1 lights CT0 and CT1 equally -> ambiguous */
    f.rise[1][1] = 200.0f;
    TEST_CHECK(to_review(&f, &e, setup3(), NULL), "run with an ambiguous step reaches REVIEW");
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.steps[1].status == CCE_ST_AMBIGUOUS && sn.blocked && strstr(sn.block_reason, "more than one CT"),
               "unresolved AMBIGUOUS step blocks");

    /* Two zones on one CT blocked. */
    fx_init(&f, &e);
    f.rise[0][0] = 300.0f;
    f.rise[1][0] = 300.0f;
    cce_setup_t s2 = setup3();
    s2.zone_count = 2;
    s2.relay_mask[2] = 0;
    TEST_CHECK(to_review(&f, &e, s2, NULL), "two zones one CT reaches REVIEW");
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.blocked && cce_confirm(&e) != NULL, "blocked: confirm refused");
    run_ms(&f, &e, 6000u);
    TEST_CHECK(e.state == CCE_REVIEW, "no SETTLING without a confirm");

    /* One zone, two relays, same CT: 9 % ok / 11+ % blocked, mean written. */
    cce_setup_t sm = setup3();
    sm.zone_count = 2;
    sm.relay_mask[0] = 3;
    sm.relay_mask[1] = 4;
    sm.relay_mask[2] = 0;
    float a9[3] = {8.0f, 8.75f, 8.0f};
    fx_init(&f, &e);
    f.rise[0][0] = 300.0f;
    f.rise[1][0] = 300.0f;
    f.rise[2][1] = 300.0f;
    TEST_CHECK(to_review(&f, &e, sm, a9), "multi-relay zone reaches REVIEW");
    cce_snapshot(&e, &sn);
    TEST_CHECK(!sn.blocked && fabsf(sn.rows[0].a_fs_new - 1.41421356f * 8.375f / 0.3f) < 0.1f, "9 % spread averaged");
    float a11[3] = {8.0f, 9.0f, 8.0f};
    fx_init(&f, &e);
    f.rise[0][0] = 300.0f;
    f.rise[1][0] = 300.0f;
    f.rise[2][1] = 300.0f;
    TEST_CHECK(to_review(&f, &e, sm, a11), "multi-relay zone reaches REVIEW (disagree)");
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.blocked && strstr(sn.block_reason, "disagree"), "11+ % spread blocked");

    /* Zone spanning two CTs. */
    fx_init(&f, &e);
    f.rise[0][0] = 300.0f;
    f.rise[1][1] = 300.0f;
    f.rise[2][2] = 300.0f;
    TEST_CHECK(to_review(&f, &e, sm, NULL), "spanning run reaches REVIEW");
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.blocked && strstr(sn.block_reason, "spans two CTs"), "zone spanning two CTs blocked");

    /* Heated zone without a CT. */
    fx_init(&f, &e);
    f.rise[0][0] = 300.0f;
    f.rise[1][1] = 300.0f; /* relay 2 shows nothing */
    TEST_CHECK(to_review(&f, &e, setup3(), NULL), "no-CT run reaches REVIEW");
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.blocked && strstr(sn.block_reason, "Zone 3 has no CT. Fit a CT for it, or choose Summed topology above and Stage & commit, then rerun CT setup."),
               "heated zone with no CT blocked with the owner text");

    /* 2 zones / 2 CTs: the unused channel has no members and no write. */
    fx_init(&f, &e);
    f.rise[0][0] = 300.0f;
    f.rise[1][1] = 300.0f;
    cce_setup_t sz = setup3();
    sz.zone_count = 2;
    sz.relay_mask[2] = 0;
    TEST_CHECK(to_review(&f, &e, sz, NULL), "2 zones reaches REVIEW");
    cce_snapshot(&e, &sn);
    TEST_CHECK(!sn.blocked && !sn.rows[2].write && sn.rows[2].relays_mask == 0 && sn.rows[2].map_slot == 2 && sn.rows[2].zones_mask == 0,
               "unused channel: no members, no write, identity slot");
    TEST_CHECK(sn.zone_ct_new[0] == 0 && sn.zone_ct_new[1] == 1 && sn.zone_ct_new[2] == 0, "absent zones point at a carrying CT");
    TEST_CHECK_NEAR(sn.rows[2].zero_new, 12.0f, 0.01f, "unused channel zero still measured");

    /* Summed: only ch 2 counts. */
    cce_setup_t ss = setup3();
    ss.summed = true;
    fx_init(&f, &e);
    f.rise[0][2] = 300.0f;
    f.rise[1][2] = 300.0f;
    f.rise[2][2] = 300.0f;
    TEST_CHECK(to_review(&f, &e, ss, NULL), "summed reaches REVIEW");
    cce_snapshot(&e, &sn);
    TEST_CHECK(!sn.blocked && sn.rows[2].write && !sn.rows[0].write && !sn.rows[1].write && sn.zone_ct_new[0] == 2 &&
                   sn.zone_ct_new[1] == 2 && sn.zone_ct_new[2] == 2,
               "summed: all zones -> CT 2, only CT 2 written");
    fx_init(&f, &e);
    f.rise[0][0] = 300.0f; /* not ch 2 */
    f.rise[1][2] = 300.0f;
    f.rise[2][2] = 300.0f;
    starts(&f, &e, ss);
    one_step(&f, &e, AMPS);
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.steps[0].status == CCE_ST_NO_CT, "summed: a rise on another channel is NO_CT");
    float asum[3] = {8.0f, 9.5f, 8.0f};
    fx_init(&f, &e);
    f.rise[0][2] = 300.0f;
    f.rise[1][2] = 300.0f;
    f.rise[2][2] = 300.0f;
    TEST_CHECK(to_review(&f, &e, ss, asum), "summed disagree reaches REVIEW");
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.blocked, "summed steps disagreeing > 10 % block the write");

    /* force_off before attribution; amps asked only after. */
    fx_init(&f, &e);
    identity_rises(&f);
    starts(&f, &e, setup3());
    cce_heat(&e);
    drive_to(&f, &e, CCE_AWAIT_AMPS);
    TEST_CHECK(!f.relay_on && f.off_calls >= 2 && !f.old_saw_relay_on, "force_off ran before attribution/old lookup");
    TEST_CHECK(f.old_calls == 0 || !f.old_saw_relay_on, "get_old never saw relays on");

    /* The next step's baseline waits out the settle gap. */
    fx_init(&f, &e);
    identity_rises(&f);
    starts(&f, &e, setup3());
    one_step(&f, &e, AMPS);
    cce_next(&e);
    cce_heat(&e);
    drive_to(&f, &e, CCE_ENERGIZED);
    TEST_CHECK(f.gap_at_energize >= CGC_ENERGIZED_SETTLE_MS + CGC_OFF_SAMPLE_MS - 200u, "baseline starts only a settle after the last off");

    /* Amps typed during the heat are provisional only: the engine still asks in AWAIT_AMPS. */
    fx_init(&f, &e);
    identity_rises(&f);
    starts(&f, &e, setup3());
    cce_heat(&e);
    run_ms(&f, &e, 100u);
    TEST_CHECK(cce_submit_amps(&e, 5.0f) == NULL, "amps accepted during SAMPLING_OFF");
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.have_amps_pending && sn.amps_pending == 5.0f && !e.steps[0].have_amps, "provisional value kept, not applied");
    drive_to(&f, &e, CCE_AWAIT_AMPS);
    cce_snapshot(&e, &sn);
    TEST_CHECK(e.state == CCE_AWAIT_AMPS && !f.relay_on && !sn.steps[0].have_a_fs && sn.have_amps_pending && sn.amps_pending == 5.0f,
               "early amps never skip AWAIT_AMPS; pending offered as pre-fill");
    TEST_CHECK(cce_submit_amps(&e, AMPS) == NULL && e.state == CCE_STEP_RESULT, "AWAIT_AMPS answer computes");
    cce_snapshot(&e, &sn);
    TEST_CHECK_NEAR(sn.steps[0].a_fs, 1.41421356f * AMPS / 0.3f, 0.05f, "computed from the answer, not the provisional value");
    TEST_CHECK(cce_submit_amps(&e, 0.0f) != NULL, "amps out of range refused");
    TEST_CHECK(cce_submit_amps(&e, 4.0f) == NULL, "amps correctable in STEP_RESULT");
    cce_snapshot(&e, &sn);
    TEST_CHECK_NEAR(sn.steps[0].a_fs, 1.41421356f * 4.0f / 0.3f, 0.05f, "recomputed");
    TEST_CHECK(cce_retry(&e, 0) == NULL && e.state == CCE_AWAIT_PLACE, "retry returns to AWAIT_PLACE");
    cce_snapshot(&e, &sn);
    TEST_CHECK(!sn.have_amps_pending, "pending cleared for the next heat");

    /* Old cal of the winning CT is captured when the step is attributed; the heat countdown is the window, not the cap. */
    fx_init(&f, &e);
    identity_rises(&f);
    starts(&f, &e, setup3());
    cce_heat(&e);
    drive_to(&f, &e, CCE_ENERGIZED);
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.on_left_ms > 0u && sn.on_left_ms <= CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS, "on_left is this heat window, not the 60 s cap");
    drive_to(&f, &e, CCE_AWAIT_AMPS);
    cce_snapshot(&e, &sn);
    TEST_CHECK(sn.steps[0].have_a_fs_old && sn.steps[0].a_fs_old == 20.0f && sn.on_left_ms == 0u, "step carries a_fs_old at attribution");

    /* AWAIT_AMPS: retry only the current step. */
    fx_init(&f, &e);
    identity_rises(&f);
    starts(&f, &e, setup3());
    one_step(&f, &e, AMPS);
    cce_next(&e);
    cce_heat(&e);
    drive_to(&f, &e, CCE_AWAIT_AMPS);
    TEST_CHECK(cce_retry(&e, 0) != NULL && e.state == CCE_AWAIT_AMPS, "AWAIT_AMPS: retry of another step refused");
    TEST_CHECK(cce_retry(&e, 1) == NULL && e.state == CCE_AWAIT_PLACE, "AWAIT_AMPS: retry of the current step accepted");

    /* Advance finds the first PENDING step from 0. */
    fx_init(&f, &e);
    identity_rises(&f);
    starts(&f, &e, setup3());
    one_step(&f, &e, AMPS);
    cce_next(&e);
    one_step(&f, &e, AMPS);
    e.cur = 1;
    e.steps[0].status = CCE_ST_PENDING; /* an earlier step is pending again */
    e.steps[2].status = CCE_ST_OK;
    TEST_CHECK(cce_next(&e) == NULL && e.state == CCE_AWAIT_PLACE && e.cur == 0, "advance goes to an earlier PENDING step");

    /* A step OK without a computed a_fs cannot reach a written plan. */
    fx_init(&f, &e);
    identity_rises(&f);
    starts(&f, &e, setup3());
    one_step(&f, &e, AMPS);
    e.steps[0].have_a_fs = false;
    e.steps[1].status = CCE_ST_SKIPPED;
    e.steps[2].status = CCE_ST_SKIPPED;
    cce_next(&e);
    cce_snapshot(&e, &sn);
    TEST_CHECK(e.state == CCE_REVIEW && sn.blocked && !sn.rows[0].write && strstr(sn.block_reason, "no clamp reading"),
               "OK step without a_fs is blocked and not counted");

    /* Three consecutive invalid samples with relays on abort the heat. */
    fx_init(&f, &e);
    identity_rises(&f);
    starts(&f, &e, setup3());
    cce_heat(&e);
    drive_to(&f, &e, CCE_ENERGIZED);
    f.zero[1] = NAN;
    run_ms(&f, &e, 200u);
    TEST_CHECK(e.state == CCE_ENERGIZED && f.relay_on, "two invalid samples tolerated");
    run_ms(&f, &e, 100u);
    TEST_CHECK(e.state == CCE_FAILED && !f.relay_on && strstr(e.reason, "invalid"), "three invalid samples abort the heat");
    fx_init(&f, &e);
    identity_rises(&f);
    starts(&f, &e, setup3());
    cce_heat(&e);
    drive_to(&f, &e, CCE_ENERGIZED);
    f.zero[1] = NAN;
    run_ms(&f, &e, 200u);
    f.zero[1] = 11.0f;
    run_ms(&f, &e, 100u);
    f.zero[1] = NAN;
    run_ms(&f, &e, 200u);
    TEST_CHECK(e.state == CCE_ENERGIZED, "a valid sample resets the invalid run");

    /* Cancel from every state: force_off, never COMMIT_READY. */
    static const cce_state_t cs[] = {CCE_ZERO,        CCE_AWAIT_PLACE, CCE_SAMPLING_OFF, CCE_ENERGIZED, CCE_SAMPLING_ON,
                                     CCE_AWAIT_AMPS, CCE_STEP_RESULT, CCE_REVIEW,       CCE_SETTLING,  CCE_COMMIT_READY};
    for (unsigned i = 0; i < sizeof(cs) / sizeof(cs[0]); i++) {
        fx_init(&f, &e);
        identity_rises(&f);
        s3 = setup3();
        cce_start(&e, &s3);
        bool got = drive_to(&f, &e, cs[i]);
        int before = f.off_calls;
        cce_cancel(&e);
        cce_tick(&e);
        char m[96];
        snprintf(m, sizeof(m), "cancel from %s: reached, force_off, CANCELLED", cce_state_name(cs[i]));
        TEST_CHECK(got && f.off_calls > before && !f.relay_on && e.state == CCE_CANCELLED, m);
    }

    /* Timeouts. */
    fx_init(&f, &e);
    identity_rises(&f);
    starts(&f, &e, setup3());
    run_ms(&f, &e, CCE_PLACE_MAX_MS - 5000u);
    TEST_CHECK(e.state == CCE_AWAIT_PLACE, "still waiting just before the place limit");
    run_ms(&f, &e, 6000u);
    TEST_CHECK(e.state == CCE_CANCELLED && strstr(e.reason, "placed"), "AWAIT_PLACE times out");

    fx_init(&f, &e);
    identity_rises(&f);
    starts(&f, &e, setup3());
    cce_heat(&e);
    drive_to(&f, &e, CCE_ENERGIZED);
    f.now += CGC_ON_MAX_MS + 1000u;
    cce_tick(&e);
    TEST_CHECK(e.state == CCE_FAILED && !f.relay_on && strstr(e.reason, "on-time"), "ON_MAX fails and turns relays off");

    static const cce_state_t ws[] = {CCE_AWAIT_AMPS, CCE_STEP_RESULT, CCE_REVIEW};
    for (unsigned i = 0; i < 3; i++) {
        fx_init(&f, &e);
        identity_rises(&f);
        cce_start(&e, &s3);
        bool got = drive_to(&f, &e, ws[i]);
        run_ms(&f, &e, CGC_CONFIRM_MAX_MS - 4000u);
        bool still = e.state == ws[i];
        run_ms(&f, &e, 6000u);
        char m[96];
        snprintf(m, sizeof(m), "%s times out cancelled", cce_state_name(ws[i]));
        TEST_CHECK(got && still && e.state == CCE_CANCELLED && strstr(e.reason, "nothing was saved"), m);
    }

    fx_init(&f, &e);
    starts(&f, &e, setup3());
    f.now += CCE_RUN_MAX_MS;
    cce_poll(&e);
    cce_tick(&e);
    TEST_CHECK(e.state == CCE_CANCELLED && strstr(e.reason, "took too long"), "whole-run backstop");

    fx_init(&f, &e);
    starts(&f, &e, setup3());
    f.poll = false;
    run_ms(&f, &e, CCE_POLL_DEADMAN_MS - 5000u);
    TEST_CHECK(e.state == CCE_AWAIT_PLACE, "alive before the poll dead-man");
    run_ms(&f, &e, 6000u);
    TEST_CHECK(e.state == CCE_CANCELLED && strstr(e.reason, "stopped responding"), "no poll for 120 s with relays off cancels");
    TEST_CHECK(cce_last_poll_ms(&e) <= f.now, "last poll time exposed");

    /* Gate refusal mid-energize. */
    fx_init(&f, &e);
    identity_rises(&f);
    starts(&f, &e, setup3());
    cce_heat(&e);
    drive_to(&f, &e, CCE_ENERGIZED);
    f.gate = "trip latched";
    run_ms(&f, &e, 200u);
    TEST_CHECK(e.state == CCE_FAILED && !f.relay_on, "gate refusal while energized fails and turns off");

    /* Refusals at start and wrong-state calls. */
    fx_init(&f, &e);
    cce_setup_t sk = setup3();
    sk.relay_mask[0] = 0x10;
    TEST_CHECK(cce_start(&e, &sk) != NULL && e.state == CCE_IDLE, "relay bit 4 (no heater relay 5) refused");
    fx_init(&f, &e);
    sk = setup3();
    sk.relay_mask[2] = 0x08; /* kiln 2026-12-06: Bottom zone on heater relay 4 was refused as "K4" */
    TEST_CHECK(cce_start(&e, &sk) == NULL && e.step_count == 3 && e.steps[2].relay == 3 && e.steps[2].zone == 2,
               "heater relay 4 (bit 3) accepted and stepped");
    fx_init(&f, &e);
    sk = setup3();
    memset(sk.relay_mask, 0, sizeof(sk.relay_mask));
    TEST_CHECK(cce_start(&e, &sk) != NULL, "no step refused");
    sk = setup3();
    sk.relay_mask[1] = 1; /* relay 0 shared by zones 0 and 1: one step */
    sk.relay_mask[2] = 0;
    TEST_CHECK(cce_start(&e, &sk) == NULL && e.step_count == 1 && e.steps[0].relay_zones == 3, "shared relay stepped once, note kept");
    TEST_CHECK(cce_confirm(&e) != NULL && cce_next(&e) != NULL && cce_heat(&e) != NULL, "wrong-state calls refused");

    /* Current k_ct: Pico first, committed row as fallback, unknown blocks the commit. */
    TEST_CHECK(cce_pick_k_ct(true, 5.0f, true, 7.0f) == 5.0f, "k_ct: Pico value preferred");
    TEST_CHECK(cce_pick_k_ct(false, 0.0f, true, 7.0f) == 7.0f, "k_ct: Pico unreadable falls back to the committed row");
    TEST_CHECK(cce_pick_k_ct(true, 0.0f, true, 7.0f) == 7.0f, "k_ct: Pico zero falls back to the committed row");
    TEST_CHECK(cce_pick_k_ct(true, NAN, false, 0.0f) == 0.0f, "k_ct: nothing valid is unknown (0)");
    TEST_CHECK(cce_pick_k_ct(false, 0.0f, true, -1.0f) == 0.0f, "k_ct: negative row is unknown");
    fx_init(&f, &e);
    e.rows[0].write = true;
    e.rows[1].write = false;
    e.rows[2].write = true;
    float kk[CCE_CHANNELS] = {5.0f, 0.0f, 6.0f};
    TEST_CHECK(!cce_k_ct_missing(&e, kk), "k_ct known for every written channel: commit allowed");
    kk[2] = 0.0f;
    TEST_CHECK(cce_k_ct_missing(&e, kk), "k_ct unknown on a written channel blocks the commit");
    kk[2] = NAN;
    TEST_CHECK(cce_k_ct_missing(&e, kk), "k_ct NaN on a written channel blocks the commit");
}
