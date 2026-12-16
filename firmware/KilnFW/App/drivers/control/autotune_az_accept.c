#include "autotune_engine.h"
#include "zones_config_accessors.h"
#include "zones_config_json.h"
#include "persist_scratch.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* E5: the atomic Accept of an all-zones result (docs/AUTOTUNE_ALL_ZONES_PLAN.md section 5). One pass writes every tuned zone's model, gains, fit
 * context, adaptive baseline K and loss model, and CLEARS that zone's coupling row and diagonal (stale STEP-coupling data would override the new
 * effective K in the hold solve), all through the _no_save setters, then ONE zones_config_save_now(). Any failure restores the whole zones config
 * from a snapshot taken first and writes nothing, so the set is all zones or nothing; the single save is the config commit/backup machinery's
 * (swap record), atomic across power loss. Nothing here knows the engine's state: the caller (autotune_engine_accept_allzones) decides when. */

/* A zone's result may be written only when it carries a complete model and gains: FULL, or QUICK/SKIPPED with gains (REFUSED and NONE never; BOUNDS
 * and NO_L withhold the gains). */
bool autotune_az_result_acceptable(const az_result_t *r)
{
    if (r == NULL) return false;
    if (r->kind != AUTOTUNE_AZ_RES_FULL && r->kind != AUTOTUNE_AZ_RES_QUICK && r->kind != AUTOTUNE_AZ_RES_SKIPPED) return false;
    if (r->flags & (AUTOTUNE_AZ_RF_BOUNDS | AUTOTUNE_AZ_RF_NO_L | AUTOTUNE_AZ_RF_REF_LOOP_WEAK)) return false;
    return isfinite(r->kp) && r->kp > 0.0f && isfinite(r->ti_s) && r->ti_s > 0.0f && isfinite(r->k) && r->k > 0.0f && isfinite(r->tau_s) &&
           r->tau_s > 0.0f && isfinite(r->l_s) && r->l_s > 0.0f;
}

/* Prototypes of two persistence queries (zones_http_internal.h / kiln_cfg_swap.h are too heavy for this unit). */
bool kiln_cfg_swap_zone_edits_at_risk(void);
bool zones_config_persisted_equals_ram(void);

/* Pass-1 bound check of one tuned zone against every bound the store's setters enforce (a value the store would refuse must refuse the set up front,
 * with a message naming the zone and the value, not as an anonymous store rejection after zone 1 was written). */
/* The dead time stored with the model: the FF dead time the engine's FF and range formulas consume (the measured L plus one heater window, ff_l_s), else
 * the measured L. The gain-design L of a no-relay result (l_use_s) lives only implicitly in the stored kp/ki. The executor derives its PID range from
 * this value with the engine's own formula (pid_range_model.h). */
static float az_accept_stored_l(const az_result_t *r)
{
    return (isfinite(r->ff_l_s) && r->ff_l_s > 0.0f) ? r->ff_l_s : r->l_s;
}

static bool az_accept_bounds(const az_result_t *r, const char **what, float *val)
{
    const float ki = r->kp / r->ti_s;
    const float kmax = ZONE_MODEL_K_MAX < ZONE_AUTOTUNE_K_DC_MAX ? ZONE_MODEL_K_MAX : ZONE_AUTOTUNE_K_DC_MAX;
    if (r->k > kmax) { *what = "K"; *val = r->k; return false; }
    if (r->tau_s > ZONE_MODEL_TIME_MAX_S) { *what = "tau"; *val = r->tau_s; return false; }
    const float l = az_accept_stored_l(r);
    if (l > ZONE_MODEL_TIME_MAX_S) { *what = "L"; *val = l; return false; }
    if (r->kp > ZONE_PID_GAIN_MAX) { *what = "Kp"; *val = r->kp; return false; }
    if (!isfinite(ki) || ki > ZONE_PID_GAIN_MAX) { *what = "Ki"; *val = ki; return false; }
    return true;
}

static bool az_accept_write_zone(uint8_t z, const az_accept_plan_t *p, zones_set_result_t *busy)
{
    const az_result_t *r = &p->res[z];
    const float ki = r->kp / r->ti_s; /* kp is duty per C, Ti seconds: ki = kp / Ti */
    zones_set_result_t m = zones_config_set_model_no_save_checked(z, r->k, r->tau_s, az_accept_stored_l(r));
    if (m != ZONES_SET_OK) {
        *busy = m;
        return false;
    }
    if (!zones_config_set_model_source_no_save(z, ZONE_MODEL_SOURCE_EFFECTIVE)) return false; /* coupling is already inside the all-zones K */
    m = zones_config_set_pid_no_save_checked(z, r->kp, ki, 0.0f);
    if (m != ZONES_SET_OK) {
        *busy = m;
        return false;
    }
    /* The stale loss model goes before the fit context moves (the store refuses a fit temperature outside a stored model's range). */
    if (!zones_config_set_loss_model_no_save(z, ZONE_LOSS_SOURCE_NONE, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f)) return false;
    if (!zones_config_set_model_fit_context_no_save(z, p->t_test_c, p->t_amb_c)) return false;
    if (!zones_config_set_autotune_baseline_k_dc_no_save(z, r->k)) return false;
    /* The loss model only when the dwell refit it exactly (two points: the K above is the incremental K that model belongs to); a checkpoint-only
     * curve is not stored (its range cannot hold the T_test fit temperature), and the store would refuse a model it does not accept anyway. */
    if ((r->flags & AUTOTUNE_AZ_RF_TWO_POINT) && isfinite(r->alpha) && isfinite(r->beta) && isfinite(p->t_cp_c) &&
        zone_loss_params_valid(ZONE_LOSS_SOURCE_DWELL, r->alpha, r->beta, p->t_amb_c, p->t_cp_c, p->t_test_c)) {
        if (!zones_config_set_loss_model_no_save(z, ZONE_LOSS_SOURCE_DWELL, r->alpha, r->beta, p->t_amb_c, p->t_cp_c, p->t_test_c)) return false;
    }
    /* The coupling clear: this zone's diagonal, its whole row AND its column (every pair that includes a tuned zone, both directions), so no
     * untuned zone keeps a cell that was measured against this zone's old plant. */
    if (!zones_config_set_coupling_diag_k_dc_no_save(z, 0.0f)) return false;
    const uint8_t nz = zones_config_get_thermo_count();
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
        if (j == z) continue;
        if (!zones_config_set_coupling_cell_no_save(z, j, 0.0f, 0.0f, 0.0f)) return false;
        if (j < nz && !zones_config_set_coupling_cell_no_save(j, z, 0.0f, 0.0f, 0.0f)) return false;
    }
    return true;
}

az_accept_status_t autotune_az_accept_commit(const az_accept_plan_t *p, uint8_t *zones_written, az_accept_info_t *info)
{
    if (zones_written) *zones_written = 0;
    if (info) memset(info, 0, sizeof(*info));
    if (p == NULL || p->tuned_mask == 0u) return AZ_ACC_NOTHING;
    /* Pass 1, no write: every tuned zone must be acceptable (a REFUSED or withheld zone refuses the whole set). */
    /* A kept kiln-config rollback journal makes every zones save fail (409): refuse before anything is written. */
    if (kiln_cfg_swap_zone_edits_at_risk()) return AZ_ACC_JOURNAL;
    for (uint8_t z = 0; z < 3u; z++) {
        if (!(p->tuned_mask & (1u << z))) continue;
        if (!autotune_az_result_acceptable(&p->res[z])) {
            if (info) info->zone = z;
            return AZ_ACC_NOT_ACCEPTABLE;
        }
        const char *what = "";
        float val = 0.0f;
        if (!az_accept_bounds(&p->res[z], &what, &val)) {
            if (info) { info->zone = z; info->value = val; snprintf(info->what, sizeof(info->what), "%s", what); }
            return AZ_ACC_OUT_OF_BOUNDS;
        }
    }
    zones_cfg_t *snap = (zones_cfg_t *)persist_scratch_alloc(sizeof(*snap));
    if (snap == NULL) return AZ_ACC_NOMEM;
    zones_config_get_full_copy(snap); /* takes the zones lock */
    zones_set_result_t busy = ZONES_SET_OK;
    uint8_t n = 0;
    az_accept_status_t st = AZ_ACC_OK;
    for (uint8_t z = 0; z < 3u && st == AZ_ACC_OK; z++) {
        if (!(p->tuned_mask & (1u << z))) continue;
        if (!az_accept_write_zone(z, p, &busy)) {
            st = (busy == ZONES_SET_BUSY_RUNNING) ? AZ_ACC_BUSY : AZ_ACC_REJECTED;
        } else {
            n++;
        }
    }
    if (st == AZ_ACC_OK && info) {
        /* Measured cells that remain (between untuned zones only): the coupled hold solve refuses to assemble a matrix whose members lack a measured
         * diagonal, and a tuned zone's diagonal is now 0, so while it qualifies beside those zones they are solved uncoupled. Reported, not hidden. */
        const uint8_t nz = zones_config_get_thermo_count();
        for (uint8_t i = 0; i < nz && i < MAX31856_CHANNEL_COUNT; i++) {
            float row[MAX31856_CHANNEL_COUNT];
            if (!zones_config_get_coupling(i, row)) continue;
            for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
                if (j != i && isfinite(row[j]) && row[j] != 0.0f) info->residual_coupling = true;
            }
        }
    }
    if (st == AZ_ACC_OK && !zones_config_save_now()) {
        /* The save reported a failure: when the file nevertheless holds exactly the new set (a read-back problem, not a lost write), keep RAM as the
         * new set rather than flip it back to the old one under a flash that has the new one. */
        st = zones_config_persisted_equals_ram() ? AZ_ACC_OK_READBACK : AZ_ACC_SAVE_FAILED;
    }
    if (st != AZ_ACC_OK && st != AZ_ACC_OK_READBACK) {
        zones_config_restore_snapshot_no_save(snap); /* RAM never runs ahead of flash: nothing of the set stays */
    } else if (zones_written) {
        *zones_written = n;
    }
    free(snap);
    return st;
}
