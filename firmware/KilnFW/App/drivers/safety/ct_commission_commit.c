#include "ct_commission_commit.h"

#include <stdio.h>
#include <string.h>

#include "ct_gain_write.h"
#include "ct_guided_cal_engine.h"
#include "ct_param_unstage.h"
#include "ct_topology.h"
#include "safety_cfg_store.h"
#include "safety_ceiling_policy.h"

#define CTC_MAP_ID(c) ((uint16_t)(0x0106u + (c)))
#define CTC_ZONE_CH_ID(z) ((uint16_t)(0x0320u + (z)))
#define CTC_NO_CH 0xFFu
_Static_assert(CT_GAIN_WRITE_ZONES >= CTC_ZONES, "zone arrays must cover the Pico's zones");

const char *ctc_build_setup(const ctc_cfg_in_t *in, cce_setup_t *out)
{
    if (!in->ct_installed) {
        return "the current sensor was marked not installed";
    }
    if (in->zone_count == 0u) {
        return "no zone is configured";
    }
    /* The safety processor tracks CT channels for zones 0-2 only: a zone beyond that without a relay (monitor-only)
     * is simply not part of the plan; one with a relay cannot be set up. */
    for (unsigned z = CTC_ZONES; z < in->zone_count && z < CTC_CFG_ZONES; z++) {
        if (in->relay_mask[z] != 0u) {
            return "CT setup supports up to 3 zones with a relay (the safety processor tracks 3)";
        }
    }
    bool any = false;
    for (unsigned z = 0; z < in->zone_count && z < CTC_ZONES; z++) {
        if (in->relay_mask[z] & 0xF0u) {
            return "a zone names a relay above relay 4; only heater relays 1-4 can be used for CT setup";
        }
        if (in->relay_mask[z] != 0u) {
            any = true;
        }
    }
    if (!any) {
        return "no zone has a relay to step; assign a relay to a zone first";
    }
    memset(out, 0, sizeof(*out));
    out->summed = in->summed;
    out->zone_count = in->zone_count < CTC_ZONES ? in->zone_count : CTC_ZONES;
    for (unsigned z = 0; z < out->zone_count; z++) {
        out->relay_mask[z] = in->relay_mask[z];
    }
    out->fitted_mask = 0x07u;
    return NULL;
}

bool ctc_build_pairs(const cce_snapshot_t *snap, const uint8_t old_zone_ct[8], const uint8_t new_zone_ct[8],
                     const ctc_commit_hooks_t *h, safety_cfg_post_pair_t *pairs, size_t cap, size_t *n_out, char *why,
                     size_t why_cap)
{
    size_t np = 0;
    if (!snap || !pairs || !n_out || cap < CTC_MAX_PAIRS) {
        snprintf(why, why_cap, "internal error: pair buffer too small");
        return false;
    }
    if (!snap->summed) {
        for (unsigned c = 0; c < CCE_CHANNELS; c++) {
            pairs[np].param_id = CTC_MAP_ID(c);
            snprintf(pairs[np].value_text, sizeof(pairs[np].value_text), "%u", (unsigned)snap->rows[c].map_slot);
            np++;
        }
        for (unsigned z = 0; z < CTC_ZONES; z++) {
            pairs[np].param_id = CTC_ZONE_CH_ID(z);
            snprintf(pairs[np].value_text, sizeof(pairs[np].value_text), "%u", (unsigned)snap->zone_ct_new[z]);
            np++;
        }
    }
    for (unsigned c = 0; c < CCE_CHANNELS; c++) {
        const cce_row_t *r = &snap->rows[c];
        if (!r->write || (snap->summed && c != 2u)) {
            continue;
        }
        float k = 0.0f;
        uint16_t zc = 0;
        if (!safety_ct_cal_convert(r->a_fs_new, r->zero_new, h->channel_gain(h->ctx, (uint8_t)c), &k, &zc)) {
            snprintf(why, why_cap, "calibration of CT %u is outside the safety range check", c);
            return false;
        }
        size_t n = 0;
        if (!ct_gain_write_build_pairs((uint8_t)c, k, zc, h->pico_k_ct(h->ctx, (uint8_t)c), old_zone_ct, new_zone_ct,
                                       pairs + np, cap - np, &n)) {
            snprintf(why, why_cap, "internal error: pair buffer too small");
            return false;
        }
        np += n;
    }
    if (np == 0u) {
        snprintf(why, why_cap, "nothing to write");
        return false;
    }
    *n_out = np;
    return true;
}

/* Every id of the plan back to its committed value (or the never-committed placeholder). */
static size_t unstage_plan(SafetyLinkClass *link, const safety_cfg_post_pair_t *pairs, size_t n, size_t *no_row)
{
    ct_param_unstage_item_t items[CTC_MAX_PAIRS];
    size_t k = 0;
    for (size_t i = 0; i < n && k < CTC_MAX_PAIRS; i++) {
        uint16_t id = pairs[i].param_id;
        ct_param_unstage_item_t *it = &items[k];
        memset(it, 0, sizeof(*it));
        it->param_id = id;
        if (id >= 0x0106u && id <= 0x0108u) {
            it->type = KILNLINK_PARAM_TYPE_U8;
            it->fallback.u8_val = CTC_NO_CH;
            it->u8_limit = 4u;
        } else if (id >= 0x0320u && id <= 0x0322u) {
            it->type = KILNLINK_PARAM_TYPE_U8;
            it->fallback.u8_val = (uint8_t)(id - 0x0320u); /* never committed: the zone's own index */
            it->u8_limit = CTC_ZONES;
        } else if (id >= 0x0302u && id <= 0x0304u) {
            it->type = KILNLINK_PARAM_TYPE_U16;
        } else {
            it->type = KILNLINK_PARAM_TYPE_F32; /* k_ct 0x0308+, i_normal 0x031A+ */
        }
        k++;
    }
    return ct_param_unstage_ex(link, items, k, no_row);
}

static void warn(ctc_commit_out_t *o, const char *fmt, unsigned a)
{
    if (o->n_warn < CTC_MAX_WARN) {
        snprintf(o->warnings[o->n_warn], CTC_WARN_LEN, fmt, a);
        o->n_warn++;
    }
}

static void esp_side(const cce_snapshot_t *snap, const uint8_t old_zone_ct[8], const uint8_t relay_mask[CCE_MAX_ZONES],
                     const ctc_commit_hooks_t *h, uint8_t zone_count, ctc_commit_out_t *out)
{
    for (unsigned c = 0; c < CCE_CHANNELS; c++) {
        const cce_row_t *r = &snap->rows[c];
        if (!r->write || (snap->summed && c != 2u)) {
            continue;
        }
        if (!h->set_ct_cal_input(h->ctx, (uint8_t)c, r->a_fs_new, r->zero_new)) {
            warn(out, "CT %u was written to the safety processor, but this controller could not save its own record.", c);
        }
    }
    bool masks_ok = true;
    char moved[48] = {0};
    size_t mo = 0;
    for (unsigned z = 0; z < zone_count && z < CTC_ZONES; z++) {
        /* A zone without a relay (monitor-only) keeps its ESP ct_mask; only the Pico map names its channel. */
        if (relay_mask[z] != 0u && !h->set_ct_mask(h->ctx, (uint8_t)z, (uint8_t)(1u << snap->zone_ct_new[z]))) {
            masks_ok = false;
        }
        if (old_zone_ct[z] != snap->zone_ct_new[z] && mo + 4 < sizeof(moved)) {
            mo += (size_t)snprintf(moved + mo, sizeof(moved) - mo, "%s%u", mo ? ", " : "", z + 1u);
        }
    }
    if (!masks_ok || !h->save_zones(h->ctx)) {
        warn(out, "The zone CT assignment was written to the safety processor, but this controller could not save it.", 0u);
    }
    if (mo > 0 && out->n_warn < CTC_MAX_WARN) {
        snprintf(out->warnings[out->n_warn++], CTC_WARN_LEN, "Zone %s moved to a different CT: Verify CT mapping again.", moved);
    }
}

bool ctc_commit(cce_t *e, SafetyLinkClass *link, const ctc_commit_hooks_t *h, uint8_t zone_count, ctc_commit_out_t *out)
{
    memset(out, 0, sizeof(*out));
    cce_snapshot_t snap;
    cce_snapshot(e, &snap);
    if (snap.state != CCE_COMMIT_READY) {
        return false;
    }
    uint8_t old_map[3];
    if (ct_topology_committed_summed(old_map, NULL)) {
        memset(old_map, 2, sizeof(old_map)); /* summed: every zone effectively reads channel 2 */
    }
    uint8_t old_zone_ct[8], new_zone_ct[8];
    memset(old_zone_ct, CTC_NO_CH, sizeof(old_zone_ct));
    memset(new_zone_ct, CTC_NO_CH, sizeof(new_zone_ct));
    for (unsigned z = 0; z < zone_count && z < CTC_ZONES; z++) {
        old_zone_ct[z] = old_map[z];
        new_zone_ct[z] = snap.zone_ct_new[z];
    }
    safety_cfg_post_pair_t pairs[CTC_MAX_PAIRS];
    size_t np = 0;
    char why[96] = {0};
    if (!ctc_build_pairs(&snap, old_zone_ct, new_zone_ct, h, pairs, CTC_MAX_PAIRS, &np, why, sizeof(why))) {
        /* Nothing was sent to the safety processor: its own text, not the "rejected by the safety processor" one. */
        char msg[200];
        snprintf(msg, sizeof(msg), "CT setup could not prepare the values (%.60s). Nothing was sent to the safety processor.",
                 why);
        cce_commit_result(e, false, CCE_FAIL_REJECTED, msg);
        return false;
    }
    safety_ceiling_refusal_class_t cls = SAFETY_CEILING_REFUSAL_NONE;
    bool ok = false;
    bool acked = false;
    for (unsigned attempt = 0; attempt < CGC_COMMIT_TRIES; attempt++) {
        why[0] = '\0';
        cls = SAFETY_CEILING_REFUSAL_NONE;
        acked = false;
        ok = safety_cfg_write_apply_pairs_ct_setup(link, pairs, (int)np, why, sizeof(why), &cls, &acked);
        if (ok || acked || cls != SAFETY_CEILING_REFUSAL_OTHER) {
            break; /* only a link timeout / no response is retried: a Pico refusal is final, an ACK is never repeated */
        }
        if (attempt + 1u < CGC_COMMIT_TRIES) {
            h->delay_ms(h->ctx, CGC_COMMIT_RETRY_MS);
        }
    }
    if (!ok) {
        char msg[220];
        if (!why[0]) {
            snprintf(why, sizeof(why), "no reason given");
        }
        if (acked) {
            /* The Pico ACKed the commit: it may hold the new values. Never unstage (that would stage the old values
             * over a record that may already be committed). Re-read what it holds so this controller's record is
             * what the Pico has, and tell the operator to re-read. */
            (void)safety_cfg_store_refetch(link, 0);
            snprintf(msg, sizeof(msg),
                     "The safety processor did not confirm the write (%.60s). Re-read the safety settings before continuing.",
                     why);
            cce_commit_result(e, false, CCE_FAIL_UNCONFIRMED, msg);
            return false;
        }
        size_t no_row = 0;
        size_t bad = unstage_plan(link, pairs, np, &no_row);
        bool rejected = cls != SAFETY_CEILING_REFUSAL_OTHER && cls != SAFETY_CEILING_REFUSAL_NONE;
        bool all_backed_out = bad == 0u && no_row == 0u;
        if (!all_backed_out) {
            /* Staged values that cannot be discarded would be committed by the next writer: refuse every other
             * writer until the Pico restarts (or CT setup runs again and commits). */
            safety_cfg_write_ct_staged_latch_set(link);
            if (out->n_warn < CTC_MAX_WARN) {
                snprintf(out->warnings[out->n_warn++], CTC_WARN_LEN, "%s", safety_cfg_write_ct_staged_latch_text());
            }
        }
        if (rejected) {
            snprintf(msg, sizeof(msg), "The safety processor rejected the values (%.60s).%s", why,
                     all_backed_out ? " Nothing was changed."
                                    : " Some values could not be discarded and are still staged on the safety "
                                      "processor.");
        } else {
            snprintf(msg, sizeof(msg),
                     "The safety processor did not confirm the write (%.60s). Re-read the safety settings before continuing.",
                     why);
        }
        cce_commit_result(e, false, rejected ? CCE_FAIL_REJECTED : CCE_FAIL_UNCONFIRMED, msg);
        return false;
    }
    cce_commit_result(e, true, CCE_FAIL_NONE, "");
    if (e->state != CCE_DONE) {
        return false;
    }
    esp_side(&snap, old_zone_ct, e->setup.relay_mask, h, zone_count, out);
    return true;
}
