#include "ct_commission_engine.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Every failure/cancel exit passes through finish(), which calls force_off (idempotent) before the terminal state. */
static void finish(cce_t *e, cce_state_t terminal, const char *why)
{
    e->hooks.force_off(e->hooks.ctx);
    e->relays_on = false;
    e->t_last_off_ms = e->hooks.now_ms(e->hooks.ctx);
    snprintf(e->reason, sizeof(e->reason), "%s", why ? why : "");
    e->state = terminal;
}

void cce_init(cce_t *e, const cce_hooks_t *hooks)
{
    memset(e, 0, sizeof(*e));
    e->hooks = *hooks;
    e->state = CCE_IDLE;
}

const char *cce_state_name(cce_state_t s)
{
    static const char *const n[] = {"idle",      "zero",      "await_place",  "sampling_off", "energized",
                                    "sampling_on", "await_amps", "step_result", "review",       "settling",
                                    "commit_ready", "done",      "failed",       "cancelled"};
    return (unsigned)s < sizeof(n) / sizeof(n[0]) ? n[s] : "?";
}

const char *cce_step_status_name(cce_step_status_t s)
{
    static const char *const n[] = {"pending", "ok", "no_ct", "ambiguous", "bad", "skipped"};
    return (unsigned)s < sizeof(n) / sizeof(n[0]) ? n[s] : "?";
}

bool cce_is_active(const cce_t *e)
{
    return e->state != CCE_IDLE && e->state != CCE_DONE && e->state != CCE_FAILED && e->state != CCE_CANCELLED;
}

static void begin_window(cce_t *e, cce_state_t s)
{
    if (s == CCE_AWAIT_PLACE) {
        e->have_pending = false; /* a provisional reading belongs to one heat of one step */
    }
    e->state = s;
    e->t_state_ms = e->hooks.now_ms(e->hooks.ctx);
    e->n_samples = 0;
    memset(e->acc_mv, 0, sizeof(e->acc_mv));
}

static bool counted(const cce_t *e, unsigned c)
{
    if (e->setup.summed) {
        return c == 2u;
    }
    return (e->setup.fitted_mask >> c) & 1u;
}

const char *cce_start(cce_t *e, const cce_setup_t *setup)
{
    if (cce_is_active(e)) {
        return "CT setup already running";
    }
    if (setup->zone_count == 0u || setup->zone_count > CCE_MAX_ZONES) {
        return "bad zone count";
    }
    if ((setup->fitted_mask & 0x07u) == 0u) {
        return "no CT is fitted";
    }
    if (setup->summed && !((setup->fitted_mask >> 2) & 1u)) {
        return "summed topology needs CT 2 fitted";
    }
    cce_step_t steps[CCE_MAX_STEPS];
    memset(steps, 0, sizeof(steps));
    unsigned n = 0;
    for (unsigned z = 0; z < setup->zone_count; z++) {
        uint8_t m = setup->relay_mask[z];
        if (m & 0xF0u) { /* heater relays 1-4 are bits 0..3 (as in ct_guided_cal_engine); K4 is the Pico's, never a zone bit */
            return "a zone names a relay above relay 4; only heater relays 1-4 can be used for CT setup";
        }
        for (unsigned b = 0; b < 4u; b++) {
            if (!((m >> b) & 1u)) {
                continue;
            }
            unsigned i;
            for (i = 0; i < n; i++) {
                if (steps[i].relay == b) {
                    steps[i].relay_zones |= (uint8_t)(1u << z); /* shared relay: stepped once, note kept */
                    break;
                }
            }
            if (i == n) {
                steps[n].zone = (uint8_t)z;
                steps[n].relay = (uint8_t)b;
                steps[n].relay_zones = (uint8_t)(1u << z);
                steps[n].ch = CCE_NO_CH;
                n++;
            }
        }
    }
    if (n == 0u) {
        return "no zone has a relay to step";
    }
    const char *g = e->hooks.gate_refusal ? e->hooks.gate_refusal(e->hooks.ctx) : NULL;
    if (g) {
        return g;
    }
    cce_hooks_t h = e->hooks;
    cce_init(e, &h);
    e->setup = *setup;
    memcpy(e->steps, steps, sizeof(steps));
    e->step_count = (uint8_t)n;
    uint32_t now = h.now_ms(h.ctx);
    h.force_off(h.ctx);
    e->t_start_ms = now;
    e->t_last_off_ms = now;
    e->t_poll_ms = now;
    begin_window(e, CCE_ZERO);
    return NULL;
}

const char *cce_heat(cce_t *e)
{
    if (e->state != CCE_AWAIT_PLACE) {
        return "not waiting for the clamp placement";
    }
    begin_window(e, CCE_SAMPLING_OFF);
    return NULL;
}

static void build_review(cce_t *e);

/* Move on after the current step: next pending step, else REVIEW. */
static void advance(cce_t *e)
{
    for (unsigned i = 0; i < e->step_count; i++) { /* first PENDING step from 0: a retried earlier step is found */
        if (e->steps[i].status == CCE_ST_PENDING) {
            e->cur = (uint8_t)i;
            begin_window(e, CCE_AWAIT_PLACE);
            return;
        }
    }
    build_review(e);
    begin_window(e, CCE_REVIEW);
}

const char *cce_skip(cce_t *e)
{
    if (e->state != CCE_AWAIT_PLACE && e->state != CCE_STEP_RESULT) {
        return "nothing to skip";
    }
    e->steps[e->cur].status = CCE_ST_SKIPPED;
    advance(e);
    return NULL;
}

const char *cce_next(cce_t *e)
{
    if (e->state != CCE_STEP_RESULT) {
        return "no step result to accept";
    }
    advance(e);
    return NULL;
}

const char *cce_retry(cce_t *e, uint8_t idx)
{
    if (e->state != CCE_AWAIT_AMPS && e->state != CCE_STEP_RESULT && e->state != CCE_REVIEW) {
        return "cannot retry now";
    }
    if (idx >= e->step_count) {
        return "bad step";
    }
    if (e->state == CCE_AWAIT_AMPS && idx != e->cur) {
        return "answer the clamp reading for this step first";
    }
    cce_step_t *s = &e->steps[idx];
    uint8_t zone = s->zone, relay = s->relay, rz = s->relay_zones;
    memset(s, 0, sizeof(*s));
    s->zone = zone;
    s->relay = relay;
    s->relay_zones = rz;
    s->ch = CCE_NO_CH;
    e->cur = idx;
    begin_window(e, CCE_AWAIT_PLACE);
    return NULL;
}

static void compute_step(cce_t *e)
{
    cce_step_t *s = &e->steps[e->cur];
    s->have_a_fs = false;
    s->why[0] = '\0';
    if (s->status != CCE_ST_OK && s->status != CCE_ST_BAD) {
        return;
    }
    if (!s->have_amps || s->ch >= CCE_CHANNELS) {
        return;
    }
    /* gain from the step's own rise; the committed zero is the ZERO-state measurement, not this baseline */
    const char *bad = cgc_compute(s->off_mv[s->ch], s->on_mv[s->ch], s->i_ref_a, &s->a_fs, NULL);
    if (bad) {
        s->status = CCE_ST_BAD;
        snprintf(s->why, sizeof(s->why), "%s", bad);
        return;
    }
    s->status = CCE_ST_OK;
    s->have_a_fs = true;
}

const char *cce_submit_amps(cce_t *e, float i_ref_a)
{
    if (e->state != CCE_SAMPLING_OFF && e->state != CCE_ENERGIZED && e->state != CCE_SAMPLING_ON &&
        e->state != CCE_AWAIT_AMPS && e->state != CCE_STEP_RESULT) {
        return "not waiting for amps";
    }
    if (!isfinite(i_ref_a) || i_ref_a < CGC_I_REF_MIN_A || i_ref_a > CGC_I_REF_MAX_A) {
        return "amps out of range";
    }
    if (e->state != CCE_STEP_RESULT && e->state != CCE_AWAIT_AMPS) {
        e->amps_pending = i_ref_a; /* heat still running: provisional, the operator is asked again once it is off */
        e->have_pending = true;
        return NULL;
    }
    cce_step_t *s = &e->steps[e->cur];
    s->i_ref_a = i_ref_a;
    s->have_amps = true;
    compute_step(e);
    begin_window(e, CCE_STEP_RESULT); /* amps answered / corrected: (re)start the bound */
    return NULL;
}

const char *cce_confirm(cce_t *e)
{
    if (e->state != CCE_REVIEW) {
        return "not waiting for confirmation";
    }
    if (e->blocked) {
        return e->block_reason;
    }
    e->confirm_requested = true;
    return NULL;
}

void cce_commit_result(cce_t *e, bool ok, cce_fail_kind_t kind, const char *why)
{
    if (e->state != CCE_COMMIT_READY) {
        return;
    }
    if (ok) {
        finish(e, CCE_DONE, "");
    } else {
        e->fail_kind = kind;
        finish(e, CCE_FAILED, why && why[0] ? why : "write failed");
    }
}

void cce_poll(cce_t *e)
{
    e->t_poll_ms = e->hooks.now_ms(e->hooks.ctx);
}

uint32_t cce_last_poll_ms(const cce_t *e)
{
    return e->t_poll_ms;
}

float cce_pick_k_ct(bool pico_ok, float pico_k, bool row_ok, float row_k)
{
    if (pico_ok && isfinite(pico_k) && pico_k > 0.0f) {
        return pico_k;
    }
    if (row_ok && isfinite(row_k) && row_k > 0.0f) {
        return row_k;
    }
    return 0.0f;
}

bool cce_k_ct_missing(const cce_t *e, const float k[CCE_CHANNELS])
{
    for (unsigned c = 0; c < CCE_CHANNELS; c++) {
        if (e->rows[c].write && !(isfinite(k[c]) && k[c] > 0.0f)) {
            return true;
        }
    }
    return false;
}

void cce_cancel(cce_t *e)
{
    e->cancel_requested = true;
}

static void accumulate(cce_t *e)
{
    float mv[CCE_CHANNELS];
    e->hooks.sample_mv(e->hooks.ctx, mv);
    bool all_ok = true;
    for (unsigned c = 0; c < CCE_CHANNELS; c++) {
        if (isfinite(mv[c])) {
            e->live_mv[c] = mv[c];
        } else if ((e->setup.fitted_mask >> c) & 1u) {
            all_ok = false;
        }
    }
    if (!all_ok) {
        e->n_invalid++; /* a sample with an invalid fitted channel is dropped whole */
        return;
    }
    e->n_invalid = 0;
    for (unsigned c = 0; c < CCE_CHANNELS; c++) {
        e->acc_mv[c] += isfinite(mv[c]) ? (double)mv[c] : 0.0;
    }
    e->n_samples++;
}

static bool window_done(const cce_t *e, uint32_t now, uint32_t span_ms)
{
    return (uint32_t)(now - e->t_state_ms) >= span_ms && e->n_samples >= CGC_MIN_SAMPLES;
}

static void window_avg(const cce_t *e, float out[CCE_CHANNELS])
{
    for (unsigned c = 0; c < CCE_CHANNELS; c++) {
        out[c] = e->n_samples ? (float)(e->acc_mv[c] / (double)e->n_samples) : NAN;
    }
}

/* Winner = highest rise over counted channels; needs >= CGC_MIN_DELTA_MV and every other < ratio x winner. */
static void attribute_step(cce_t *e)
{
    cce_step_t *s = &e->steps[e->cur];
    int best = -1;
    float bestr = 0.0f;
    for (unsigned c = 0; c < CCE_CHANNELS; c++) {
        s->rise_mv[c] = s->on_mv[c] - s->off_mv[c];
        if (counted(e, c) && (best < 0 || s->rise_mv[c] > bestr)) {
            best = (int)c;
            bestr = s->rise_mv[c];
        }
    }
    s->ch = CCE_NO_CH;
    if (best < 0 || bestr < CGC_MIN_DELTA_MV) {
        s->status = CCE_ST_NO_CT;
        return;
    }
    for (unsigned c = 0; c < CCE_CHANNELS; c++) {
        if ((int)c != best && counted(e, c) && !(s->rise_mv[c] < CGC_WRONG_CH_RATIO * bestr)) {
            s->status = CCE_ST_AMBIGUOUS;
            return;
        }
    }
    s->status = CCE_ST_OK;
    s->ch = (uint8_t)best;
}

/* End of the on window: de-energize FIRST, only then attribute / ask / compute. */
static void end_on_window(cce_t *e)
{
    cce_step_t *s = &e->steps[e->cur];
    window_avg(e, s->on_mv);
    e->hooks.force_off(e->hooks.ctx);
    e->relays_on = false;
    e->t_last_off_ms = e->hooks.now_ms(e->hooks.ctx);
    attribute_step(e);
    s->have_a_fs_old = false;
    if (s->status == CCE_ST_OK && e->hooks.get_old) { /* relays are off: safe to read the Pico */
        float z = 0.0f;
        s->have_a_fs_old = e->hooks.get_old(e->hooks.ctx, s->ch, &s->a_fs_old, &z) && s->a_fs_old > 0.0f;
    }
    if (s->status != CCE_ST_OK) {
        begin_window(e, CCE_STEP_RESULT);
        return;
    }
    begin_window(e, CCE_AWAIT_AMPS); /* heat off: ALWAYS ask the clamp reading (a typed one was only provisional) */
}

static void block(cce_t *e, const char *fmt, ...)
{
    if (e->blocked) {
        return;
    }
    e->blocked = true;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->block_reason, sizeof(e->block_reason), fmt, ap);
    va_end(ap);
}

static unsigned popcount8(unsigned v)
{
    unsigned n = 0;
    for (; v; v >>= 1) {
        n += v & 1u;
    }
    return n;
}

static unsigned lowest_bit(unsigned v)
{
    unsigned i = 0;
    while (i < 8u && !((v >> i) & 1u)) {
        i++;
    }
    return i;
}

static void build_review(cce_t *e)
{
    uint8_t ch_zones[CCE_CHANNELS] = {0}, ch_relays[CCE_CHANNELS] = {0};
    float vmin[CCE_CHANNELS], vmax[CCE_CHANNELS], vsum[CCE_CHANNELS] = {0};
    unsigned n[CCE_CHANNELS] = {0};
    uint8_t zone_chmask[CCE_MAX_ZONES] = {0};
    memset(e->rows, 0, sizeof(e->rows));
    e->blocked = false;
    e->block_reason[0] = '\0';
    for (unsigned i = 0; i < e->step_count; i++) {
        const cce_step_t *s = &e->steps[i];
        if (s->status == CCE_ST_AMBIGUOUS) {
            block(e, "Zone %u, relay %u: more than one CT saw current. Retry it with the meter on the right wire, or skip it.",
                  s->zone + 1u, s->relay + 1u);
        }
        if (s->status == CCE_ST_BAD) {
            block(e, "Zone %u, relay %u: the gain could not be computed. Retry it.", s->zone + 1u, s->relay + 1u);
        }
        if (s->status == CCE_ST_NO_CT && e->setup.summed) {
            block(e, "Zone %u, relay %u showed no current on the summed CT. Retry it or skip it.", s->zone + 1u,
                  s->relay + 1u);
        }
        if (s->status == CCE_ST_OK && !s->have_a_fs) {
            block(e, "Zone %u, relay %u: no clamp reading was confirmed. Retry it.", s->zone + 1u, s->relay + 1u);
        }
        if (s->status != CCE_ST_OK || !s->have_a_fs) {
            continue;
        }
        unsigned c = s->ch;
        ch_zones[c] |= s->relay_zones;
        ch_relays[c] |= (uint8_t)(1u << s->relay);
        for (unsigned z = 0; z < e->setup.zone_count; z++) {
            if ((s->relay_zones >> z) & 1u) {
                zone_chmask[z] |= (uint8_t)(1u << c);
            }
        }
        if (n[c] == 0u || s->a_fs < vmin[c]) {
            vmin[c] = s->a_fs;
        }
        if (n[c] == 0u || s->a_fs > vmax[c]) {
            vmax[c] = s->a_fs;
        }
        vsum[c] += s->a_fs;
        n[c]++;
    }
    unsigned total = 0;
    for (unsigned c = 0; c < CCE_CHANNELS; c++) {
        cce_row_t *r = &e->rows[c];
        r->ch = (uint8_t)c;
        r->zero_new = e->zero_mv[c];
        r->have_old = e->hooks.get_old && e->hooks.get_old(e->hooks.ctx, (uint8_t)c, &r->a_fs_old, &r->zero_old) &&
                      r->a_fs_old > 0.0f;
        r->map_slot = (uint8_t)c;
        total += n[c];
        if (n[c] == 0u) {
            continue;
        }
        r->write = true;
        r->zones_mask = ch_zones[c];
        r->relays_mask = ch_relays[c];
        r->map_slot = (uint8_t)lowest_bit(ch_relays[c]);
        float mean = vsum[c] / (float)n[c];
        r->a_fs_new = mean;
        float spread = (vmax[c] - vmin[c]) / mean * 100.0f;
        if (n[c] > 1u && spread > CCE_AGREE_PCT) {
            block(e, "CT %u readings disagree by %.0f %%; redo the steps for it.", c, (double)spread);
        }
        if (!e->setup.summed && popcount8(ch_zones[c]) > 1u) {
            unsigned za = lowest_bit(ch_zones[c]);
            unsigned zb = lowest_bit((unsigned)ch_zones[c] & ~(1u << za));
            block(e, "One CT picked up the heat of zone %u and zone %u. Give each zone its own CT, or choose Summed topology.",
                  za + 1u, zb + 1u);
        }
    }
    if (e->setup.summed) {
        if (total == 0u) {
            block(e, "No usable CT reading. Retry a step.");
        }
    } else {
        for (unsigned z = 0; z < e->setup.zone_count; z++) {
            if (popcount8(zone_chmask[z]) > 1u) {
                block(e, "Zone %u spans two CTs. Redo its steps with the meter on one wire.", z + 1u);
            }
            if (e->setup.relay_mask[z] != 0u && zone_chmask[z] == 0u) {
                block(e, "Zone %u has no CT. Fit a CT for it, or choose Summed topology above and Stage & commit, then rerun CT setup.",
                      z + 1u);
            }
        }
    }
    unsigned carry = 2u;
    if (!e->setup.summed) {
        for (unsigned c = CCE_CHANNELS; c-- > 0;) {
            if (n[c] > 0u) {
                carry = c;
            }
        }
    }
    for (unsigned z = 0; z < CCE_MAX_ZONES; z++) {
        if (e->setup.summed) {
            e->zone_ct_new[z] = 2u;
        } else if (z < e->setup.zone_count && zone_chmask[z] != 0u) {
            e->zone_ct_new[z] = (uint8_t)lowest_bit(zone_chmask[z]);
        } else {
            e->zone_ct_new[z] = (uint8_t)carry; /* absent/unheated: point at a channel that carries a CT */
        }
    }
}

static bool wait_state(cce_state_t s)
{
    return s == CCE_AWAIT_AMPS || s == CCE_STEP_RESULT || s == CCE_REVIEW;
}

bool cce_tick(cce_t *e)
{
    if (!cce_is_active(e)) {
        return false;
    }
    uint32_t now = e->hooks.now_ms(e->hooks.ctx);
    if (e->cancel_requested) {
        finish(e, CCE_CANCELLED, "cancelled; nothing was saved");
        return false;
    }
    const char *g = e->hooks.gate_refusal ? e->hooks.gate_refusal(e->hooks.ctx) : NULL;
    if (g) {
        finish(e, CCE_FAILED, g);
        return false;
    }
    if (e->relays_on && (uint32_t)(now - e->t_energized_ms) >= CGC_ON_MAX_MS) {
        finish(e, CCE_FAILED, "on-time limit reached, relays turned off");
        return false;
    }
    if (e->state != CCE_COMMIT_READY) {
        if ((uint32_t)(now - e->t_start_ms) >= CCE_RUN_MAX_MS) {
            finish(e, CCE_CANCELLED, "CT setup took too long; nothing was saved");
            return false;
        }
        if (!e->relays_on && (uint32_t)(now - e->t_poll_ms) >= CCE_POLL_DEADMAN_MS) {
            finish(e, CCE_CANCELLED, "the page stopped responding; nothing was saved");
            return false;
        }
    }
    if (wait_state(e->state) && (uint32_t)(now - e->t_state_ms) >= CGC_CONFIRM_MAX_MS) {
        finish(e, CCE_CANCELLED, "no answer in time; nothing was saved");
        return false;
    }
    switch (e->state) {
    case CCE_ZERO:
        accumulate(e);
        if (window_done(e, now, CCE_ZERO_MS)) {
            window_avg(e, e->zero_mv);
            for (unsigned c = 0; c < CCE_CHANNELS; c++) {
                if (((e->setup.fitted_mask >> c) & 1u) &&
                    (e->zero_mv[c] < CGC_ZERO_MV_MIN || e->zero_mv[c] > CGC_ZERO_MV_MAX)) {
                    char m[96];
                    snprintf(m, sizeof(m), "CT %u zero is outside +-200 mV (clamp closed, or fault)", c);
                    finish(e, CCE_FAILED, m);
                    return false;
                }
            }
            e->cur = 0;
            begin_window(e, CCE_AWAIT_PLACE);
        } else if ((uint32_t)(now - e->t_state_ms) >= CCE_SAMPLE_MAX_MS) {
            finish(e, CCE_FAILED, "no valid CT readings");
            return false;
        }
        break;
    case CCE_AWAIT_PLACE:
        if ((uint32_t)(now - e->t_state_ms) >= CCE_PLACE_MAX_MS) {
            finish(e, CCE_CANCELLED, "no one placed the meter in time; nothing was saved");
            return false;
        }
        break;
    case CCE_SAMPLING_OFF: {
        accumulate(e);
        /* the baseline is only valid once the peak-hold settled after the previous force_off */
        if ((uint32_t)(now - e->t_last_off_ms) < CGC_ENERGIZED_SETTLE_MS) {
            begin_window(e, CCE_SAMPLING_OFF);
            break;
        }
        if (window_done(e, now, CGC_OFF_SAMPLE_MS)) {
            cce_step_t *s = &e->steps[e->cur];
            window_avg(e, s->off_mv);
            if (!e->hooks.energize(e->hooks.ctx, (uint8_t)(1u << s->relay))) {
                finish(e, CCE_FAILED, "relay refused to energize");
                return false;
            }
            e->relays_on = true;
            e->n_invalid = 0;
            e->t_energized_ms = now;
            begin_window(e, CCE_ENERGIZED);
        } else if ((uint32_t)(now - e->t_state_ms) >= CCE_SAMPLE_MAX_MS) {
            finish(e, CCE_FAILED, "no valid CT readings");
            return false;
        }
        break;
    }
    case CCE_ENERGIZED:
        accumulate(e);
        if (e->n_invalid >= CCE_INVALID_MAX) {
            finish(e, CCE_FAILED, "the CT readings were invalid; heat turned off");
            return false;
        }
        if ((uint32_t)(now - e->t_energized_ms) >= CGC_ENERGIZED_SETTLE_MS) {
            begin_window(e, CCE_SAMPLING_ON);
        }
        break;
    case CCE_SAMPLING_ON:
        accumulate(e);
        if (e->n_invalid >= CCE_INVALID_MAX) {
            finish(e, CCE_FAILED, "the CT readings were invalid; heat turned off");
            return false;
        }
        if (window_done(e, now, CGC_ON_SAMPLE_MS)) {
            end_on_window(e);
        }
        break;
    case CCE_REVIEW:
        if (e->confirm_requested) {
            e->confirm_requested = false;
            e->hooks.force_off(e->hooks.ctx);
            begin_window(e, CCE_SETTLING);
        }
        break;
    case CCE_SETTLING:
        if ((uint32_t)(now - e->t_state_ms) >= CGC_SETTLE_MS && !e->relays_on) {
            begin_window(e, CCE_COMMIT_READY);
        }
        break;
    case CCE_COMMIT_READY:
        if ((uint32_t)(now - e->t_state_ms) >= CCE_COMMIT_MAX_MS) {
            e->fail_kind = CCE_FAIL_UNCONFIRMED;
            finish(e, CCE_FAILED, "the write did not complete in time");
            return false;
        }
        break;
    default:
        break;
    }
    return cce_is_active(e);
}

static uint32_t left(uint32_t now, uint32_t t0, uint32_t span)
{
    uint32_t el = (uint32_t)(now - t0);
    return el >= span ? 0u : span - el;
}

void cce_snapshot(const cce_t *e, cce_snapshot_t *o)
{
    memset(o, 0, sizeof(*o));
    uint32_t now = e->hooks.now_ms(e->hooks.ctx);
    o->state = e->state;
    o->step_idx = e->cur;
    o->step_count = e->step_count;
    memcpy(o->steps, e->steps, sizeof(o->steps));
    memcpy(o->zero_mv, e->zero_mv, sizeof(o->zero_mv));
    memcpy(o->live_mv, e->live_mv, sizeof(o->live_mv));
    o->relays_on = e->relays_on;
    memcpy(o->rows, e->rows, sizeof(o->rows));
    memcpy(o->zone_ct_new, e->zone_ct_new, sizeof(o->zone_ct_new));
    o->summed = e->setup.summed;
    o->blocked = e->blocked;
    memcpy(o->block_reason, e->block_reason, sizeof(o->block_reason));
    memcpy(o->reason, e->reason, sizeof(o->reason));
    o->fail_kind = e->fail_kind;
    if (e->state == CCE_AWAIT_PLACE) {
        o->place_left_ms = left(now, e->t_state_ms, CCE_PLACE_MAX_MS);
    }
    o->have_amps_pending = e->have_pending;
    o->amps_pending = e->amps_pending;
    if (wait_state(e->state)) {
        o->wait_left_ms = left(now, e->t_state_ms, CGC_CONFIRM_MAX_MS);
    }
    if (e->relays_on) {
        o->on_left_ms = left(now, e->t_energized_ms, CGC_ENERGIZED_SETTLE_MS + CGC_ON_SAMPLE_MS);
    }
}
