/* Host tests for ct_guided_cal_engine.c -- the guided CT calibration state machine. */

#include <math.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/control/ct_guided_cal_engine.h"

typedef struct {
    uint32_t now;
    float mv_off[3], mv_on[3];
    bool relay_on;
    const char *gate;
    bool energize_ok;
    bool commit_ok;
    int commit_calls, off_calls, energize_calls;
    bool commit_saw_relay_on;
    bool have_old;
    float old_a_fs, old_zero;
    float c_a_fs, c_zero;
    unsigned commit_fail_first;
} fx_t;

static uint32_t f_now(void *c) { return ((fx_t *)c)->now; }
static void f_sample(void *c, float out[3])
{
    fx_t *f = c;
    for (int i = 0; i < 3; i++) {
        out[i] = f->relay_on ? f->mv_on[i] : f->mv_off[i];
    }
}
static bool f_energize(void *c, uint8_t m)
{
    fx_t *f = c;
    (void)m;
    f->energize_calls++;
    if (f->energize_ok) {
        f->relay_on = true;
    }
    return f->energize_ok;
}
static void f_off(void *c)
{
    fx_t *f = c;
    f->relay_on = false;
    f->off_calls++;
}
static const char *f_gate(void *c) { return ((fx_t *)c)->gate; }
static bool f_old(void *c, uint8_t ch, float *a, float *z)
{
    fx_t *f = c;
    (void)ch;
    *a = f->old_a_fs;
    *z = f->old_zero;
    return f->have_old;
}
static bool f_commit(void *c, uint8_t ch, float a, float z, char *why, unsigned cap)
{
    fx_t *f = c;
    (void)ch;
    (void)cap;
    f->commit_calls++;
    f->commit_saw_relay_on |= f->relay_on;
    f->c_a_fs = a;
    f->c_zero = z;
    if (f->commit_calls <= (int)f->commit_fail_first) {
        strcpy(why, "pico busy");
        return false;
    }
    return f->commit_ok;
}

static void fx_init(fx_t *f, cgc_t *e)
{
    memset(f, 0, sizeof(*f));
    f->energize_ok = true;
    f->commit_ok = true;
    float off[3] = {1650.0f, 1650.0f, 1650.0f};
    (void)off;
    f->mv_off[0] = 10.0f; f->mv_off[1] = 11.0f; f->mv_off[2] = 12.0f;
    f->mv_on[0] = 10.0f; f->mv_on[1] = 11.0f; f->mv_on[2] = 12.0f;
    cgc_hooks_t h = { f_now, f_sample, f_energize, f_off, f_gate, f_old, f_commit, f };
    cgc_init(e, &h);
}

static void run_ms(fx_t *f, cgc_t *e, uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 100u) {
        f->now += 100u;
        cgc_tick(e);
    }
}

/* Drive to AWAIT_AMPS with channel 1 as the CT under calibration. */
static void to_await(fx_t *f, cgc_t *e)
{
    TEST_CHECK(cgc_start(e, 1, 0x02) == NULL, "start accepted");
    run_ms(f, e, CGC_OFF_SAMPLE_MS + 300u);
}

void run_test_ct_guided_cal(void)
{
    TEST_SECTION("ct_guided_cal -- guided CT calibration state machine");
    fx_t f;
    cgc_t e;

    /* Happy path: gain/zero computed, commit only after de-energize. */
    fx_init(&f, &e);
    f.mv_on[1] = 11.0f + 400.0f; /* +400 mV on the watched CT */
    f.have_old = true; f.old_a_fs = 28.2843f; f.old_zero = 11.0f;
    to_await(&f, &e);
    TEST_CHECK(e.state == CGC_ENERGIZED && f.relay_on, "energized after off sampling");
    TEST_CHECK(fabsf(e.off_mv[1] - 11.0f) < 0.01f, "off voltage averaged");
    f.now += 100u; cgc_tick(&e);
    f.mv_on[1] = 411.0f;
    run_ms(&f, &e, 300u);
    TEST_CHECK(fabsf(e.live_mv[1] - 411.0f) < 0.01f, "live mV tracks while energized");
    TEST_CHECK(cgc_submit_amps(&e, 8.0f) == NULL, "amps accepted");
    run_ms(&f, &e, 2000u);
    TEST_CHECK(f.relay_on && e.state == CGC_ENERGIZED, "amps submitted early: held energized, no ON window yet");
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 300u);
    TEST_CHECK(!f.relay_on && e.state == CGC_CONFIRM, "de-energized after on sample, waiting for the operator to confirm");
    TEST_CHECK(f.commit_calls == 0, "no commit before confirmation");
    TEST_CHECK(e.have_old && fabsf(e.change_pct) < 0.1f, "change vs old shown for confirmation (0%% here)");
    run_ms(&f, &e, 5000u);
    TEST_CHECK(e.state == CGC_CONFIRM && f.commit_calls == 0, "an unconfirmed result is never written");
    TEST_CHECK(cgc_confirm(&e) == NULL, "confirm accepted");
    run_ms(&f, &e, 300u);
    TEST_CHECK(e.state == CGC_SETTLING && f.commit_calls == 0, "no commit during settle");
    run_ms(&f, &e, CGC_SETTLE_MS + 300u);
    TEST_CHECK(e.state == CGC_DONE, "done");
    TEST_CHECK(f.commit_calls == 1 && !f.commit_saw_relay_on, "commit happened with relays off");
    TEST_CHECK(fabsf(f.c_a_fs - 28.2843f) < 0.01f, "a_fs = sqrt2*I/dV_peak = 1.4142*8/0.4 = 28.284");
    {   /* round trip through the Pico formula amps = v/(gain*sqrt2*k_ct), k_ct = 1/A_fs */
        float gain = 0.715f, k_ct = 1.0f / f.c_a_fs;
        float v_adc = 0.4f * gain; /* 400 mV peak at the probe, after the gain stage */
        float pico_amps = v_adc / (gain * 1.41421356f * k_ct);
        TEST_CHECK(fabsf(pico_amps - 8.0f) < 0.02f, "Pico would read back the entered 8.0 A");
    }
    TEST_CHECK(fabsf(f.c_zero - 11.0f) < 0.01f, "zero = off voltage");
    TEST_CHECK(e.have_old && fabsf(e.old_err_pct) < 0.1f, "old cal error reported (0%% here)");

    /* Old cal 25% high. */
    fx_init(&f, &e);
    f.mv_on[1] = 411.0f; f.have_old = true; f.old_a_fs = 35.3553f; f.old_zero = 11.0f;
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(fabsf(e.old_err_pct - 25.0f) < 0.1f, "old cal read 25 percent high");

    /* No amps ever entered: the relay is off right after the on window; the run waits (relays off) then times out. */
    fx_init(&f, &e);
    f.mv_on[1] = 411.0f;
    to_await(&f, &e);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS / 2u);
    TEST_CHECK(e.state == CGC_ENERGIZED && f.relay_on, "relay on during the automatic settle");
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS);
    TEST_CHECK(e.state == CGC_AWAIT_AMPS && !f.relay_on && f.off_calls >= 1, "no amps: relay off after the on window, awaiting amps");
    {
        uint32_t on_ms = e.t_state_ms - e.t_energized_ms; /* t_state_ms = moment the on window ended */
        TEST_CHECK(on_ms >= CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS && on_ms < CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 500u,
                   "relay on-time about 12 s, not open-ended");
    }
    TEST_CHECK(cgc_confirm(&e) != NULL, "confirm refused while awaiting amps");
    run_ms(&f, &e, CGC_CONFIRM_MAX_MS + 500u);
    TEST_CHECK(e.state == CGC_CANCELLED && strstr(e.reason, "no clamp meter") && !f.relay_on && f.commit_calls == 0,
               "awaiting-amps timeout cancels, nothing written");

    /* Amps arrive while relays are off in AWAIT_AMPS: straight to CONFIRM. */
    fx_init(&f, &e);
    f.mv_on[1] = 411.0f;
    to_await(&f, &e);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS);
    TEST_CHECK(e.state == CGC_AWAIT_AMPS && !f.relay_on, "awaiting amps with relays off");
    TEST_CHECK(cgc_submit_amps(&e, 8.0f) == NULL, "amps accepted while awaiting");
    run_ms(&f, &e, 300u);
    TEST_CHECK(e.state == CGC_CONFIRM && e.have_result && !f.relay_on && fabsf(e.a_fs_new - 28.2843f) < 0.01f, "late amps compute and go to CONFIRM");

    /* Amps entered during the energized phase and during the ON window: straight to CONFIRM at window end. */
    fx_init(&f, &e);
    f.mv_on[1] = 411.0f;
    to_await(&f, &e);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + 500u);
    TEST_CHECK(e.state == CGC_SAMPLING_ON && f.relay_on, "in the ON window");
    TEST_CHECK(cgc_submit_amps(&e, 8.0f) == NULL, "amps accepted during the ON window");
    run_ms(&f, &e, CGC_ON_SAMPLE_MS);
    TEST_CHECK(e.state == CGC_CONFIRM && !f.relay_on, "amps during ON window: CONFIRM, relays off");

    /* Amps resubmitted in CONFIRM recompute and need a fresh confirm; a bad value is refused and keeps the result. */
    TEST_CHECK(cgc_confirm(&e) == NULL, "confirm requested");
    TEST_CHECK(cgc_submit_amps(&e, 16.0f) == NULL, "amps accepted in CONFIRM");
    TEST_CHECK(fabsf(e.a_fs_new - 56.5685f) < 0.02f, "result recomputed with the new amps");
    run_ms(&f, &e, 300u);
    TEST_CHECK(e.state == CGC_CONFIRM && f.commit_calls == 0, "earlier confirm cleared by the new reading");
    TEST_CHECK(cgc_submit_amps(&e, -1.0f) != NULL && fabsf(e.a_fs_new - 56.5685f) < 0.02f, "bad amps in CONFIRM refused, result kept");
    TEST_CHECK(cgc_confirm(&e) == NULL, "re-confirm");
    run_ms(&f, &e, CGC_SETTLE_MS + 600u);
    TEST_CHECK(e.state == CGC_DONE && fabsf(f.c_a_fs - 56.5685f) < 0.02f, "committed the recomputed value");

    /* On-time backstop still fails closed. */
    fx_init(&f, &e);
    f.mv_on[1] = 411.0f;
    to_await(&f, &e);
    e.t_energized_ms = f.now - (CGC_ON_MAX_MS - 150u);
    run_ms(&f, &e, 300u);
    TEST_CHECK(e.state == CGC_FAILED && !f.relay_on && f.commit_calls == 0, "on-time cap de-energizes and fails");

    /* Cancel while energized. */
    fx_init(&f, &e);
    to_await(&f, &e);
    cgc_cancel(&e);
    run_ms(&f, &e, 200u);
    TEST_CHECK(e.state == CGC_CANCELLED && !f.relay_on && f.commit_calls == 0, "cancel de-energizes");

    /* Gates: refused at start, and a trip mid-run stops it. */
    fx_init(&f, &e);
    f.gate = "safety processor not ready";
    TEST_CHECK(cgc_start(&e, 1, 0x02) != NULL && e.state == CGC_IDLE, "start refused when gate closed");
    f.gate = NULL;
    to_await(&f, &e);
    f.gate = "trip latched";
    run_ms(&f, &e, 200u);
    TEST_CHECK(e.state == CGC_FAILED && !f.relay_on && strstr(e.reason, "trip"), "mid-run trip de-energizes");
    fx_init(&f, &e);
    f.mv_on[1] = 411.0f;
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(cgc_confirm(&e) == NULL, "confirm accepted");
    run_ms(&f, &e, 200u);
    f.gate = "trip latched";
    run_ms(&f, &e, CGC_SETTLE_MS + 300u);
    TEST_CHECK(e.state == CGC_FAILED && f.commit_calls == 0, "trip while settling blocks the commit");

    /* Bad inputs. */
    fx_init(&f, &e);
    TEST_CHECK(cgc_start(&e, 3, 0x02) != NULL, "bad channel refused");
    TEST_CHECK(cgc_start(&e, 1, 0x00) != NULL, "no relay refused");
    to_await(&f, &e);
    TEST_CHECK(cgc_submit_amps(&e, 0.0f) != NULL, "zero amps refused");
    TEST_CHECK(cgc_submit_amps(&e, -3.0f) != NULL, "negative amps refused");
    TEST_CHECK(cgc_submit_amps(&e, NAN) != NULL, "NaN amps refused");
    TEST_CHECK(cgc_submit_amps(&e, 99999.0f) != NULL, "huge amps refused");
    cgc_cancel(&e);
    run_ms(&f, &e, 200u);
    TEST_CHECK(cgc_submit_amps(&e, 5.0f) != NULL, "amps refused outside await state");

    /* No current seen (delta too small) -> reject, no commit. */
    fx_init(&f, &e);
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(e.state == CGC_FAILED && f.commit_calls == 0 && !f.relay_on, "tiny delta rejected");

    /* Gain outside plausible range (huge amps over small delta). */
    TEST_CHECK(cgc_compute(10.0f, 20.0f, 1500.0f, NULL, NULL) != NULL, "gain > 2000 rejected");
    TEST_CHECK(cgc_compute(500.0f, 900.0f, 8.0f, NULL, NULL) != NULL, "zero outside +-200 mV rejected");
    TEST_CHECK(cgc_compute(10.0f, 410.0f, 8.0f, NULL, NULL) == NULL, "sane input accepted");

    /* Wrong channel: current shows on CT 2 while calibrating CT 1. */
    fx_init(&f, &e);
    f.mv_on[2] = 12.0f + 2000.0f;
    f.mv_on[1] = 11.0f + 10.0f;
    f.have_old = true; f.old_a_fs = 20.0f; f.old_zero = 0.0f; /* committed cals: CT2 reads 2.0 V*20/1.414 = 28 A */
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(e.state == CGC_FAILED && e.dominant_ch == 2 && strstr(e.reason, "wrong") && f.commit_calls == 0,
               "wrong CT assignment detected, nothing written");

    /* Energize refused. */
    fx_init(&f, &e);
    f.energize_ok = false;
    TEST_CHECK(cgc_start(&e, 1, 0x02) == NULL, "start ok");
    run_ms(&f, &e, CGC_OFF_SAMPLE_MS + 300u);
    TEST_CHECK(e.state == CGC_FAILED && !f.relay_on, "energize refusal fails closed");

    /* Commit retry then success, then persistent failure. */
    fx_init(&f, &e);
    f.mv_on[1] = 411.0f; f.commit_fail_first = 1;
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(cgc_confirm(&e) == NULL, "confirm accepted");
    run_ms(&f, &e, CGC_SETTLE_MS + 6000u);
    TEST_CHECK(e.state == CGC_DONE && f.commit_calls == 2, "commit retried after a refusal");
    fx_init(&f, &e);
    f.mv_on[1] = 411.0f; f.commit_ok = false;
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(cgc_confirm(&e) == NULL, "confirm accepted");
    run_ms(&f, &e, CGC_SETTLE_MS + 10000u);
    TEST_CHECK(e.state == CGC_FAILED && f.commit_calls == (int)CGC_COMMIT_TRIES, "commit gives up after bounded tries");

    /* Wrong channel is judged in amps: a big raw-mV rise on a low-gain channel is not a wrong channel. */
    fx_init(&f, &e);
    f.mv_on[1] = 411.0f; f.mv_on[2] = 12.0f + 1000.0f; /* 1 V on CT2 ... */
    f.have_old = true; f.old_a_fs = 2.0f; f.old_zero = 0.0f; /* ... but CT2 is a 2 A/V part: 1.4 A, under 2x8 A */
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(e.state != CGC_FAILED && e.dominant_ch == 1, "raw mV ratio alone does not flag the wrong channel");

    /* Minimum energized settle: amps submitted at once still waits out the settle. */
    fx_init(&f, &e);
    f.mv_on[1] = 411.0f;
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS - 2000u);
    TEST_CHECK(e.state == CGC_ENERGIZED && f.relay_on, "no ON window before the energized settle has elapsed");

    /* Realistic mis-map: the CT the operator watches (CT1) sees 10 mV (crosstalk) while another CT (CT2, which really
     * carries the relay) sees ~1x I_ref. Both channels have committed calibrations. Must be refused, nothing written. */
    fx_init(&f, &e);
    f.have_old = true; f.old_a_fs = 28.2843f; f.old_zero = 0.0f;
    f.mv_on[1] = 11.0f + 30.0f; /* own delta 30 mV: above the noise minimum, far below what 8 A should give */
    f.mv_on[2] = 12.0f + 400.0f; /* 0.4 V peak at 28.28 A/V peak-hold = 8 A: 1x I_ref */
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(e.state == CGC_FAILED && e.dominant_ch == 2 && strstr(e.reason, "wrong") && f.commit_calls == 0 && !f.relay_on,
               "other CT at ~1x I_ref with own CT at 30 mV: wrong CT assignment, nothing written");

    /* Same with only a 10 mV own rise: below the minimum delta, never a calibration. */
    fx_init(&f, &e);
    f.have_old = true; f.old_a_fs = 28.2843f; f.old_zero = 0.0f;
    f.mv_on[1] = 11.0f + 10.0f;
    f.mv_on[2] = 12.0f + 400.0f;
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(e.state == CGC_FAILED && f.commit_calls == 0, "10 mV own rise refused");

    /* Own rise of 10 mV and nothing anywhere else: too small to be a calibration (noise floor). */
    fx_init(&f, &e);
    f.mv_on[1] = 11.0f + 10.0f;
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(e.state == CGC_FAILED && f.commit_calls == 0, "10 mV own rise with quiet neighbours refused (minimum delta)");

    /* Uncalibrated neighbour: judged by its mV rise against the watched CT's own rise. */
    fx_init(&f, &e);
    f.have_old = false;
    f.mv_on[1] = 11.0f + 40.0f;
    f.mv_on[0] = 10.0f + 300.0f; /* CT0 rises 7.5x more than the CT being calibrated */
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(e.state == CGC_FAILED && e.dominant_ch == 0 && f.commit_calls == 0,
               "uncalibrated neighbour with a far bigger rise flags the wrong channel");

    /* Small crosstalk on a neighbour (well under half of I_ref) is not a wrong channel. */
    fx_init(&f, &e);
    f.have_old = true; f.old_a_fs = 28.2843f; f.old_zero = 0.0f;
    f.mv_on[1] = 411.0f;
    f.mv_on[2] = 12.0f + 40.0f; /* 0.8 A on CT2 */
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(e.state == CGC_CONFIRM, "10 percent crosstalk on a neighbour does not trip the wrong-channel check");

    /* Confirm only valid in CONFIRM; an unconfirmed result expires without a write. */
    fx_init(&f, &e);
    f.mv_on[1] = 411.0f;
    to_await(&f, &e);
    TEST_CHECK(cgc_confirm(&e) != NULL, "confirm refused before a result exists");
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    TEST_CHECK(e.state == CGC_CONFIRM, "waiting in CONFIRM");
    run_ms(&f, &e, CGC_CONFIRM_MAX_MS + 500u);
    TEST_CHECK(e.state == CGC_CANCELLED && f.commit_calls == 0 && !f.relay_on, "unconfirmed result times out cancelled, nothing written");
    TEST_CHECK(cgc_confirm(&e) != NULL, "confirm refused after the result expired");

    /* A trip while waiting for confirmation also ends the run without a write. */
    fx_init(&f, &e);
    f.mv_on[1] = 411.0f;
    to_await(&f, &e);
    cgc_submit_amps(&e, 8.0f);
    run_ms(&f, &e, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS + 400u);
    f.gate = "trip latched";
    run_ms(&f, &e, 300u);
    TEST_CHECK(e.state == CGC_FAILED && f.commit_calls == 0, "trip during confirm blocks the write");
}
