#include "ct_gain_write.h"

#include <stdio.h>
#include <string.h>

#include "ct_guided_cal_glue.h"
#include "safety_cfg_store.h"
#include "safety_cfg_write.h"
#include "zones_config_accessors.h"
#include "zones_config_query.h"

#define CGW_K_CT_ID(ch) ((uint16_t)(0x0308u + (ch)))
#define CGW_ZERO_ID(ch) ((uint16_t)(0x0302u + (ch)))
#define CGW_INORMAL_ID(zi) ((uint16_t)(0x031Au + (zi)))
#define CGW_TOPOLOGY_ID 0x031Fu

static bool committed_row(uint16_t id, safety_cfg_param_t *out)
{
    size_t n = safety_cfg_store_param_count();
    for (size_t i = 0; i < n; i++) {
        memset(out, 0, sizeof(*out));
        if (safety_cfg_store_get_by_index(i, out) && out->param_id == id) {
            return out->set;
        }
    }
    return false;
}

static bool committed_f32(uint16_t id, float *v)
{
    safety_cfg_param_t row;
    if (!committed_row(id, &row)) {
        return false;
    }
    *v = row.value.f32_val;
    return true;
}

bool ct_gain_write_apply(SafetyLinkClass *link, uint8_t ch, float k_new, uint16_t zero_counts, bool commit,
                         float k_old_pico, char *reason_out, size_t reason_cap)
{
    safety_cfg_post_pair_t pairs[2 + CGCG_ZONES];
    size_t np = 0;
    pairs[np].param_id = CGW_K_CT_ID(ch);
    snprintf(pairs[np].value_text, sizeof(pairs[np].value_text), "%.9g", (double)k_new);
    np++;
    pairs[np].param_id = CGW_ZERO_ID(ch);
    snprintf(pairs[np].value_text, sizeof(pairs[np].value_text), "%u", (unsigned)zero_counts);
    np++;

    float k_old = 0.0f;
    if (k_old_pico > 0.0f && k_old_pico < 1e30f) {
        k_old = k_old_pico; /* Pico-read value: consistent with the "old" the operator saw */
    } else if (!committed_f32(CGW_K_CT_ID(ch), &k_old)) {
        k_old = 0.0f;
    }
    if (k_old > 0.0f) {
        safety_cfg_param_t topo;
        bool summed = committed_row(CGW_TOPOLOGY_ID, &topo) && topo.value.u8_val != 0u;
        float amps[CGCG_ZONES] = {0};
        uint8_t plan = 0, affected = 0;
        uint8_t zones = zones_config_get_thermo_count();
        for (uint8_t zi = 0; zi < zones && zi < CGCG_ZONES; zi++) {
            float a = 0.0f;
            if (committed_f32(CGW_INORMAL_ID(zi), &a) && a > 0.0f) {
                amps[zi] = a;
                plan |= (uint8_t)(1u << zi);
            }
            uint8_t cm = 0;
            if (summed || (zones_config_get_ct_mask(zi, &cm) && (cm & (1u << ch)))) {
                affected |= (uint8_t)(1u << zi);
            }
        }
        uint8_t done = cgcg_rescale_i_normal(amps, plan, affected, k_old, k_new);
        for (uint8_t zi = 0; zi < CGCG_ZONES; zi++) {
            if (done & (1u << zi)) {
                pairs[np].param_id = CGW_INORMAL_ID(zi);
                snprintf(pairs[np].value_text, sizeof(pairs[np].value_text), "%.9g", (double)amps[zi]);
                np++;
            }
        }
    }
    return safety_cfg_write_apply_pairs(link, pairs, (int)np, commit, reason_out, reason_cap, NULL);
}
