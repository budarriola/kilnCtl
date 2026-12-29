#include "autotune_engine_internal.h"
#include "zones_config_accessors.h" /* CFGOWN: zones_config_batch_begin()/_end() */
#include "adaptive_tune.h"
#include "persist_scratch.h"

/* E5: the engine side of the all-zones Accept (the atomic write itself is autotune_az_accept.c). Same mode gate as the single-zone Accept (no write
 * while a profile or autotune runs: 409), read after the snapshot of the results; refuses while an external gain write or an adaptive-tune write
 * is in flight. No finalize persist exists, so this is the only writer of an all-zones result. On success the engine goes IDLE, so a second Accept
 * finds nothing and a later single-zone Accept (which needs its own DONE run) writes that zone only. */

static bool az_acc_gate(autotune_az_accept_result_t *out)
{
    sys_mode_snapshot_t snap = {0};
    relay_authority_heat_run_active(&snap.profile_running, &snap.autotune_running);
    snap.restore_in_flight = zones_config_batch_refuses_writer(); /* CFGOWN: batch owner */
    out->mode_reason[0] = '\0';
    if (!system_mode_gate_check(SYS_ACTION_WRITE_ZONES_CONFIG, &snap, out->mode_reason, sizeof(out->mode_reason))) return true;
    out->refused_by_mode_gate = true;
    return false;
}

static bool az_acc_snapshot(az_accept_plan_t *p, uint8_t *held, uint32_t *flags)
{
    if (s_at.lock == NULL) return false;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    const bool ok = s_at.state == AUTOTUNE_ENGINE_DONE && s_at.scope == AUTOTUNE_SCOPE_ALL && s_at.az_tuned_mask != 0u && !s_at.external_write_reserved;
    if (ok) {
        /* The engine's external-write reservation is held for the tuned set while the commit runs (it refuses an all-zones start and every other
         * external writer); the slot is single, so it names the first tuned zone. Released at the end of autotune_engine_accept_allzones on every exit. */
        uint8_t first = 0;
        while (!(s_at.az_tuned_mask & (1u << first))) first++;
        s_at.external_write_reserved = true;
        s_at.external_write_reserved_zone = first;
        *held = first;
        *flags = s_at.az_flags;
        p->tuned_mask = s_at.az_tuned_mask;
        memcpy(p->sig, s_at.az_sig, sizeof(p->sig));
        p->cfg_id = s_at.az_cfg_id;
        memcpy(p->zhash, s_at.az_hash, sizeof(p->zhash));
        p->t_test_c = s_at.az_t_test_c;
        p->t_amb_c = s_at.az_t_amb_c;
        p->t_cp_c = s_at.az_t_cp_c;
        memcpy(p->res, s_at.az_res, sizeof(p->res));
    }
    xSemaphoreGive(s_at.lock);
    return ok;
}

static bool az_acc_zones_changed(const az_accept_plan_t *p)
{
    for (uint8_t z = 0; z < 3u; z++) {
        if ((p->tuned_mask & (1u << z)) && autotune_az_zone_sig(z) != p->sig[z]) return true;
    }
    if (!az_cfg_matches(p->tuned_mask, p->zhash)) return true; /* a tuned zone tc type / offset / gains / model changed since DONE */
    autotune_az_set_t live; /* an excluded zone that became tunable, or a zone added, changes the set the run covered */
    autotune_az_tuned_set(&live);
    return live.tuned_mask != p->tuned_mask;
}

bool autotune_engine_accept_allzones(autotune_az_accept_result_t *out)
{
    if (out == NULL) return false; /* the only caller always passes one; no local copy on the httpd frame */
    memset(out, 0, sizeof(*out));
    out->status = AZ_ACC_NOT_READY;
    az_accept_plan_t *plan = (az_accept_plan_t *)persist_scratch_alloc(sizeof(*plan));
    if (plan == NULL) {
        out->status = AZ_ACC_NOMEM;
        return false;
    }
    const uint32_t zones_gen = zones_config_generation();
    bool done = false;
    uint8_t held = 0xFFu;
    uint32_t run_flags = 0u;
    if (az_acc_snapshot(plan, &held, &run_flags)) {
        /* the gate is read after the snapshot, so a profile that starts in between is seen before the first write */
        if (!az_acc_gate(out)) {
        } else if (!autotune_az_flags_accept_ok(run_flags)) { /* E3v: the server enforces what the page shows: a flagged run is not written (atrelay: except a relay-skipped-only run the owner chose to save) */
            out->status = AZ_ACC_NOT_ACCEPTABLE;
            out->info.zone = 0xFFu;
            out->blocked_flags = run_flags & AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS;
        } else if (az_acc_zones_changed(plan)) { /* E6b: a tuned zone was rewired since the run: its result describes another plant */
            out->status = AZ_ACC_ZONES_CHANGED;
        } else if (zones_config_changed_since(zones_gen)) { /* the zones moved between the signature check and the write */
            out->status = AZ_ACC_ZONES_CHANGED;
        } else if (adaptive_tune_any_write_in_flight()) {
            out->refused_by_mode_gate = true;
            snprintf(out->mode_reason, sizeof(out->mode_reason), "%s", "an adaptive-tune gain write is in progress -- retry in a moment");
        } else {
            bool had_model[3] = {false, false, false}; /* before the write: the first model turns adaptive tune on (C6) */
            for (uint8_t z = 0; z < 3u; z++) {
                float pk = 0.0f, pt = 0.0f, pd = 0.0f;
                had_model[z] = zones_config_get_model(z, &pk, &pt, &pd) && pk > 0.0f;
            }
            /* CFGOWN: the all-zones write is one unit; no other writer may change a zone between its steps or have its
             * edit undone by the rollback. Ended right after the commit on every outcome. */
            if (!zones_config_batch_begin()) {
                out->refused_by_mode_gate = true;
                snprintf(out->mode_reason, sizeof(out->mode_reason), "%s", "a restore or kiln change is in progress -- try again when it finishes");
                if (held != 0xFFu) autotune_engine_release_zone_for_external_write(held);
                free(plan);
                return false;
            }
            out->status = autotune_az_accept_commit(plan, &out->zones_written, &out->info);
            zones_config_batch_end();
            if (out->status == AZ_ACC_JOURNAL) {
                out->refused_by_mode_gate = true;
                snprintf(out->mode_reason, sizeof(out->mode_reason), "%s", "a kiln-config rollback journal is pending -- zone edits are refused until it clears");
            } else if (out->status == AZ_ACC_BUSY) {
                out->refused_by_mode_gate = true;
                snprintf(out->mode_reason, sizeof(out->mode_reason), "%s", "a profile or autotune run is active -- zone writes refused");
            } else if (out->status == AZ_ACC_OK || out->status == AZ_ACC_OK_READBACK) {
                done = true;
                out->readback_warning = (out->status == AZ_ACC_OK_READBACK);
                for (uint8_t z = 0; z < 3u; z++) {
                    if ((plan->tuned_mask & (1u << z)) == 0u) continue;
                    adaptive_tune_clear_ki_baseline(z);
                    if (!had_model[z] && !adaptive_tune_get_enabled(z) && adaptive_tune_set_enabled(z, true)) {
                        ESP_LOGW(AT_TAG, "autotune zone %u: first accepted model -- adaptive tune enabled (C6)", z);
                    }
                }
                xSemaphoreTake(s_at.lock, portMAX_DELAY);
                if (s_at.state == AUTOTUNE_ENGINE_DONE && s_at.scope == AUTOTUNE_SCOPE_ALL) {
                    clear_block_if_any();
                    s_at.state = AUTOTUNE_ENGINE_IDLE;
                    s_at.az_restored = false;
                }
                xSemaphoreGive(s_at.lock);
                az_persist_erase(); /* the save succeeded: the stored copy must not offer the same result again after a restart */
            }
        }
    }
    if (held != 0xFFu) autotune_engine_release_zone_for_external_write(held);
    free(plan);
    return done;
}
