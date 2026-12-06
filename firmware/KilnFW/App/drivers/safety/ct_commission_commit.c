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
    if (in->zone_count > CTC_ZONES) {
        return "CT setup supports up to 3 zones (the safety processor tracks 3)";
    }
    bool any = false;
    for (unsigned z = 0; z < in->zone_count; z++) {
        if (in->relay_mask[z] & 0xF8u) {
            return "relay K4 (or a relay above it) cannot be used for CT setup";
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
    out->zone_count = in->zone_count;
    for (unsigned z = 0; z < in->zone_count; z++) {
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
static size_t unstage_plan(SafetyLinkClass *link, const safety_cfg_post_pair_t *pairs, size_t n)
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
    return ct_param_unstage(link, items, k);
}

static void warn(ctc_commit_out_t *o, const char *fmt, unsigned a)
{
    if (o->n_warn < CTC_MAX_WARN) {
        snprintf(o->warnings[o->n_warn], CTC_WARN_LEN, fmt, a);
        o->n_warn++;
    }
}

static void esp_side(const cce_snapshot_t *snap, const uint8_t old_zone_ct[8], const ctc_commit_hooks_t *h,
                     uint8_t zone_count, ctc_commit_out_t *out)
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
        if (!h->set_ct_mask(h->ctx, (uint8_t)z, (uint8_t)(1u << snap->zone_ct_new[z]))) {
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
        snprintf(out->warnings[out->n_warn++], CTC_WARN_LEN, "Zone %s moved to a different CT: run step 9 again.", moved);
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
        char msg[200];
        snprintf(msg, sizeof(msg), "The safety processor rejected the values (%s). Nothing was changed.", why);
        cce_commit_result(e, false, CCE_FAIL_REJECTED, msg);
        return false;
    }
    safety_ceiling_refusal_class_t cls = SAFETY_CEILING_REFUSAL_NONE;
    bool ok = false;
    for (unsigned attempt = 0; attempt < CGC_COMMIT_TRIES; attempt++) {
        why[0] = '\0';
        cls = SAFETY_CEILING_REFUSAL_NONE;
        ok = safety_cfg_write_apply_pairs(link, pairs, (int)np, true, why, sizeof(why), &cls);
        if (ok || cls != SAFETY_CEILING_REFUSAL_OTHER) {
            break; /* a numeric refusal from the Pico is final; only link/read-back failures are retried */
        }
        if (attempt + 1u < CGC_COMMIT_TRIES) {
            h->delay_ms(h->ctx, CGC_COMMIT_RETRY_MS);
        }
    }
    if (!ok) {
        size_t bad = unstage_plan(link, pairs, np);
        bool rejected = cls != SAFETY_CEILING_REFUSAL_OTHER && cls != SAFETY_CEILING_REFUSAL_NONE;
        char msg[200];
        if (!why[0]) {
            snprintf(why, sizeof(why), "no reason given");
        }
        if (rejected) {
            snprintf(msg, sizeof(msg), "The safety processor rejected the values (%s). Nothing was changed.", why);
        } else {
            snprintf(msg, sizeof(msg),
                     "The safety processor did not confirm the write (%s). Re-read the safety settings before continuing.",
                     why);
        }
        if (bad != 0u) {
            warn(out, "%u staged value(s) could not be backed out; re-read the safety settings.", (unsigned)bad);
        }
        cce_commit_result(e, false, rejected ? CCE_FAIL_REJECTED : CCE_FAIL_UNCONFIRMED, msg);
        return false;
    }
    cce_commit_result(e, true, CCE_FAIL_NONE, "");
    if (e->state != CCE_DONE) {
        return false;
    }
    esp_side(&snap, old_zone_ct, h, zone_count, out);
    return true;
}
