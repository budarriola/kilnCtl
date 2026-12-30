#include "ct_guided_cal_glue.h"

#include <math.h>

cgcg_k4_result_t cgcg_energize_with_k4(const cgcg_k4_ops_t *o)
{
    if (!o->relay_energize(o->ctx)) {
        o->relays_off(o->ctx);
        o->k4_release(o->ctx);
        return CGCG_K4_RELAY_REFUSED;
    }
    if (!o->k4_acquire(o->ctx)) {
        o->relays_off(o->ctx); /* relays first, claim second */
        o->k4_release(o->ctx);
        return CGCG_K4_ACQUIRE_REFUSED;
    }
    uint32_t t0 = o->now_ms(o->ctx);
    while (!o->k4_closed(o->ctx)) {
        if ((uint32_t)(o->now_ms(o->ctx) - t0) >= CGCG_K4_WAIT_MS) {
            o->relays_off(o->ctx); /* relays first, claim second */
            o->k4_release(o->ctx);
            return CGCG_K4_NOT_CLOSED;
        }
        o->delay_ms(o->ctx, CGCG_K4_POLL_MS);
    }
    return CGCG_K4_OK;
}

void cgcg_temp_watch_reset(cgcg_temp_watch_t *w)
{
    w->invalid_streak = 0;
}

cgcg_temp_verdict_t cgcg_temp_watch_step(cgcg_temp_watch_t *w, float temp_c, bool valid, float ceiling_c)
{
    if (!valid || isnan(temp_c)) {
        if (w->invalid_streak < 255u) {
            w->invalid_streak++;
        }
        return w->invalid_streak >= CGCG_TEMP_LOST_POLLS ? CGCG_TEMP_LOST : CGCG_TEMP_OK;
    }
    w->invalid_streak = 0;
    return temp_c >= ceiling_c ? CGCG_TEMP_CEILING : CGCG_TEMP_OK;
}

const char *cgcg_start_refusal(const cgcg_start_in_t *in)
{
    if (in->restore_in_flight) {
        return "a backup restore is in progress";
    }
    if (in->reset_in_flight) {
        return "a factory reset is in progress";
    }
    if (in->profile_running) {
        return "a firing profile is running";
    }
    if (in->autotune_running) {
        return "autotune is running";
    }
    if (in->sweep_active || in->cal_active) {
        return "a calibration or current sweep is already running";
    }
    if (in->zone_live_conflict) {
        return "zones share a relay; fix on the zones page";
    }
    if (!in->have_hw) {
        return "relay or thermocouple hardware is not available";
    }
    if (!in->ct_installed) {
        return "no current transformer is installed (ct_installed is off)";
    }
    if (!in->link_up) {
        return "safety processor link is down";
    }
    if (!in->peer_known || !in->power_counts_valid) {
        return "safety processor is not ready (no current readings yet)";
    }
    if (in->trip_latched) {
        return "a safety trip is latched";
    }
    if (in->relays_on) {
        return "a relay is already on; turn all relays off first";
    }
    return NULL;
}

uint8_t cgcg_rescale_i_normal(float *amps, uint8_t plan_mask, uint8_t affected_mask, float k_old, float k_new)
{
    if (!isfinite(k_old) || !isfinite(k_new) || k_old <= 0.0f || k_new <= 0.0f) {
        return 0;
    }
    uint8_t done = 0;
    for (uint8_t zi = 0; zi < CGCG_ZONES; zi++) {
        uint8_t bit = (uint8_t)(1u << zi);
        if ((plan_mask & affected_mask & bit) == 0u) {
            continue;
        }
        amps[zi] = amps[zi] * (k_old / k_new);
        done |= bit;
    }
    return done;
}

bool cgcg_poll_stale(uint32_t now_ms, uint32_t last_poll_ms, uint32_t limit_ms)
{
    return (uint32_t)(now_ms - last_poll_ms) > limit_ms;
}

bool cgcg_token_matches(uint32_t expected, uint32_t supplied)
{
    return expected != 0u && supplied == expected;
}

bool cgcg_cfg_snap_equal(const cgcg_cfg_snap_t *a, const cgcg_cfg_snap_t *b)
{
    if (a->thermo_count != b->thermo_count) {
        return false;
    }
    for (uint8_t i = 0; i < CGCG_ZONES; i++) {
        if (a->relay_mask[i] != b->relay_mask[i] || a->ct_mask[i] != b->ct_mask[i]) {
            return false;
        }
    }
    return true;
}

bool cgcg_unexpected_relays(uint8_t relay_shadow, uint8_t expected_mask)
{
    return (relay_shadow & 0x0Fu & (uint8_t)~expected_mask) != 0u;
}

bool cgcg_relays_dropped(uint8_t relay_shadow, uint8_t expected_mask)
{
    uint8_t want = (uint8_t)(expected_mask & 0x0Fu);
    return (relay_shadow & want) != want;
}
