#include "ct_gcal_supervise.h"

#include <math.h>

void ctg_view_from_cce(const cce_t *e, ctg_view_t *v)
{
    v->relays_on = e->relays_on;
    v->relay_mask = 0u;
    v->zone_p1 = 0u;
    if (e->relays_on && e->cur < e->step_count) {
        v->relay_mask = (uint8_t)(1u << e->steps[e->cur].relay);
        v->zone_p1 = (uint8_t)(e->steps[e->cur].zone + 1u);
    }
}

uint8_t ctg_watch_mask(const ctg_view_t *v, const ctg_sup_hooks_t *h)
{
    uint8_t zones = h->thermo_count(h->ctx);
    uint8_t all = 0;
    for (uint8_t zi = 0; zi < zones && zi < CGCG_ZONES; zi++) {
        all |= (uint8_t)(1u << zi);
    }
    if (v->zone_p1 != 0u) {
        /* The chosen zone plus every HEATER zone sharing a relay being energized: a heater must always be watched. */
        uint8_t sel = (uint8_t)(1u << (v->zone_p1 - 1u));
        for (uint8_t zi = 0; zi < zones && zi < CGCG_ZONES; zi++) {
            uint8_t rm = 0;
            if (h->zone_is_onoff(h->ctx, zi)) {
                continue;
            }
            if (!h->zone_relay_mask(h->ctx, zi, &rm) || (rm & v->relay_mask)) {
                sel |= (uint8_t)(1u << zi);
            }
        }
        return sel;
    }
    uint8_t hit = 0;
    for (uint8_t zi = 0; zi < zones && zi < CGCG_ZONES; zi++) {
        uint8_t rm = 0;
        if (h->zone_relay_mask(h->ctx, zi, &rm) && (rm & v->relay_mask)) {
            hit |= (uint8_t)(1u << zi);
        }
    }
    return hit ? hit : all;
}

const char *ctg_supervise_step(ctg_supervise_t *sv, const ctg_view_t *v, const ctg_sup_hooks_t *h,
                               uint32_t last_poll_ms)
{
    uint32_t now = h->now_ms(h->ctx);
    if (!v->relays_on) {
        sv->armed = false;
        /* The page must keep polling in every state: gone for 120 s with the heat off ends the run. */
        return cgcg_poll_stale(now, last_poll_ms, CGC_POLL_OFF_DEADMAN_MS) ? "the page stopped responding; nothing was saved"
                                                                           : NULL;
    }
    if (sv->armed && (uint32_t)(now - sv->last_ms) < CGCG_TEMP_POLL_MS) {
        return NULL;
    }
    if (!sv->armed) {
        for (size_t i = 0; i < CGCG_ZONES; i++) {
            cgcg_temp_watch_reset(&sv->w[i]);
        }
        sv->armed = true;
    }
    sv->last_ms = now;
    if (h->grant_lost(h->ctx)) {
        return "safety processor lost the heat grant; relays dropped";
    }
    if (cgcg_poll_stale(now, last_poll_ms, CGC_POLL_DEADMAN_MS)) {
        return "browser stopped polling; relays dropped";
    }
    float ceiling = h->ceiling_c(h->ctx);
    uint8_t mask = ctg_watch_mask(v, h);
    for (uint8_t zi = 0; zi < CGCG_ZONES; zi++) {
        if (!(mask & (1u << zi))) {
            continue;
        }
        /* A TC-less ON/OFF zone (thermo_mask 0) has no temperature to watch; it would read as
         * CGCG_TEMP_LOST. Calibrating only such a zone's relay runs with an empty watch set: no heater. */
        if (h->zone_tc_less_onoff(h->ctx, zi)) {
            continue;
        }
        float t = NAN;
        bool valid = false;
        h->read_temp(h->ctx, zi, &t, &valid);
        cgcg_temp_verdict_t verdict = cgcg_temp_watch_step(&sv->w[zi], t, valid, ceiling);
        if (verdict == CGCG_TEMP_CEILING) {
            return "zone temperature reached its ceiling; relays dropped";
        }
        if (verdict == CGCG_TEMP_LOST) {
            return "zone thermocouple lost; relays dropped";
        }
    }
    return NULL;
}
