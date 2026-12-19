#include "pico_auto_update_boot.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "flash_xip_lock.h"

#include "kilnlink/kilnlink_version.h" /* KILNLINK_PROTOCOL_VERSION -- reviewer advisory (a): the
                                        * embedded-image path had no equivalent of
                                        * ota_http_pico.c's protocol-version-mismatch gate. */
#include "ota_http.h" /* ota_http_update_try_begin() -- the single cross-processor update mutex.
                       * ota_state.h beside it declares only the _end() half. */
#include "ota_interlock.h"
#include "relay_authority.h" /* UP-01: relay_authority_heat_run_active() */
#include "ota_pico_relay.h"
#include "ota_state.h"
#include "pico_auto_update.h"
#include "pico_auto_update_state.h"
#include "pico_image_embedded.h"
#include "pico_image_source.h"
#include "pico_img_stage.h"
#include "pico_update_attempts.h"
#include "stack_margin.h"

static const char *TAG = "pico_auto_update";

/* Raised 4096 -> 8192, 2026-09-21 (owner-authorized): this task overflowed
 * on real hardware (coredump: "A stack overflow in task pico_auto_updat").
 * The recorded static ceiling of 3104 B was measured from the call graph
 * alone and excludes flash/NVS internals the embedded-staging path calls
 * into, which is what actually blew the stack. This task allocates from the
 * default (internal DRAM) heap, not PSRAM -- it writes flash/NVS update
 * metadata, and a PSRAM-stacked task must never do that. Must match the
 * stack_margin_register() literal below. */
#define PICO_AUTO_UPDATE_TASK_STACK 8192
/* Below every control/safety task. Nothing waits on this task's answer, and
 * it must never delay safety_poll or the link. */
#define PICO_AUTO_UPDATE_TASK_PRIORITY 3

/* The Pico sends an unsolicited FW_VERSION burst at its own boot, and the
 * ESP's poll loop re-requests one every poll period for as long as it has
 * none -- so this is a bounded wait for something already being asked for
 * repeatedly, not a poll that drives the request. 20 s covers an RP2040 that
 * booted well after the ESP (a dual reflash, say). Timing out is not a fault
 * and not a block: it resolves to LINK_DOWN, which does nothing. */
#define FW_VERSION_WAIT_MS 20000
#define FW_VERSION_POLL_MS 250

static SafetyLinkClass *s_link;
static TaskHandle_t s_task; /* stack_margin_register() target; also the "already running" guard */

/* OTA review M3 (2026-12-18): the Pico decision is retried while the kiln is idle, so a deferral or a link outage no
 * longer leaves the Pico on the old image until the next ESP reboot. While the Pico's commit differs from the
 * embedded pair and an attempt is pending or possible, /api/readiness shows a warning "Safety processor update
 * pending: <reason>" (non-blocking: the protocols are compatible). Only a SHORT post-install hold (an ESP image that
 * is still unconfirmed when this task starts) blocks profile/autotune starts, until the first Pico decision, and
 * never longer than POST_INSTALL_HOLD_MAX_MS: then it falls back to the warning. */
#define POST_INSTALL_HOLD_MAX_MS 180000u
#define RETRY_PERIOD_MS          30000u  /* DEFER / LINK_DOWN / stand-down re-check cadence (owner ruling) */
#define RETRY_PERIOD_NO_SLOT_MS  60000u  /* the Pico reports no slot: nothing to attempt, just re-ask */
#define RETRY_PERIOD_AFTER_FAIL_MS 60000u /* between real attempts; PICO_AUTO_UPDATE_ATTEMPT_BUDGET bounds them */
#define POST_INSTALL_HOLD_TEXT   "Safety processor update check in progress after the firmware install"

static bool s_hold_active;
static uint32_t s_hold_t0_ms;

static uint32_t task_now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

static void hold_begin_if_post_install(bool esp_pending_verify)
{
    if (esp_pending_verify) {
        s_hold_t0_ms = task_now_ms();
        s_hold_active = true;
        pico_auto_update_state_set_post_install_hold(true, POST_INSTALL_HOLD_TEXT);
    }
}

static void pending_warning(const char *reason)
{
    char text[PICO_AUTO_UPDATE_STATE_REASON_MAX];
    snprintf(text, sizeof(text), "Safety processor update pending: %.62s", reason);
    pico_auto_update_state_set_warning(text);
}

/* Called from every wait loop that can run before the first decision. Past the bound the hold is released and the
 * warning shown instead (bounded, never a permanent block). */
static void hold_service(void)
{
    if (s_hold_active && (uint32_t)(task_now_ms() - s_hold_t0_ms) >= POST_INSTALL_HOLD_MAX_MS) {
        s_hold_active = false;
        pico_auto_update_state_set_post_install_hold(false, NULL);
        pending_warning("still checking after the firmware install");
        ESP_LOGW(TAG, "post-install hold released after %u s without a Pico decision; falling back to a warning",
                 (unsigned)(POST_INSTALL_HOLD_MAX_MS / 1000u));
    }
}

/* The first Pico decision was reached: the hold's job is done (each decision's own state calls below supersede it). */
static void hold_end(void)
{
    s_hold_active = false;
    /* LOW-1: also release the blocking flag, so the 180 s bound is literal (a decision's own set_blocking() call
     * supersedes it anyway; this never touches a terminal block, see set_post_install_hold(false)). */
    pico_auto_update_state_set_post_install_hold(false, NULL);
}

/* True while the running ESP partition is an unconfirmed (PENDING_VERIFY) fresh install. Factory counts as confirmed. */
static bool esp_image_pending_verify(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (run == NULL || run->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY) {
        return false;
    }
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    flash_xip_reader_enter();
    esp_err_t err = esp_ota_get_state_partition(run, &state);
    flash_xip_reader_exit();
    return err == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
}

/* The Pico's own reported active slot (Frame A V3 flags2). The Pico only
 * sends a V3 Frame A once it has confirmed this ESP via ANNOUNCE_VERSION, and
 * its FW_VERSION burst (what wait_for_peer_identity() waits for) can land
 * before that, so identity-known does not by itself imply the slot byte is
 * present. Callers invoke this only after identity is known; it then polls
 * briefly for link_up AND pico_active_slot_known, and reports unknown on
 * timeout (an older Pico, or a non-slot-linked target) -- never a guess. */
#define ACTIVE_SLOT_WAIT_MS 3000
static bool wait_for_wire_active_slot(bool *out_is_b)
{
    const int attempts = ACTIVE_SLOT_WAIT_MS / FW_VERSION_POLL_MS;
    for (int i = 0; i < attempts; i++) {
        safety_link_status_t st;
        if (safety_link_get_status(s_link, &st) == ESP_OK && st.link_up && st.pico_active_slot_known) {
            *out_is_b = st.pico_active_slot_is_b;
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(FW_VERSION_POLL_MS));
    }
    return false;
}

/* Waits for the Pico's reported build identity. Returns true and fills the
 * caller's buffers only once safety_link_get_peer_build_status() reports
 * known. commit_buf is NOT NUL-terminated by that call -- *out_commit_len is
 * authoritative, exactly as pico_auto_update_inputs_t expects. */
static bool wait_for_peer_identity(uint8_t *commit_buf, uint8_t *out_commit_len, bool *out_dirty)
{
    const int attempts = FW_VERSION_WAIT_MS / FW_VERSION_POLL_MS;
    for (int i = 0; i < attempts; i++) {
        bool known = false;
        bool dirty = false;
        uint8_t commit_len = 0;
        uint8_t datetime[64];
        uint8_t datetime_len = 0;
        uint8_t config_version = 0;
        uint16_t config_crc = 0;
        esp_err_t err = safety_link_get_peer_build_status(s_link, &known, &dirty, commit_buf,
                                                          &commit_len, datetime, &datetime_len,
                                                          &config_version, &config_crc);
        if (err == ESP_OK && known && commit_len > 0) {
            *out_commit_len = commit_len;
            *out_dirty = dirty;
            return true;
        }
        hold_service();
        vTaskDelay(pdMS_TO_TICKS(FW_VERSION_POLL_MS));
    }
    return false;
}

/* Owner 2026-11-29 (update with the E-stop pressed, review 5): a Pico trip the BEGIN would refuse (e.g. the
 * S6a the ESP's own update left behind, cleared a moment later by the ESP's trip-clear window) is usually
 * transient. Wait for it (bounded, 2 s poll, 10 min) instead of standing down for the rest of the boot. The
 * update claim is NOT held while waiting (it is taken later, by the acquire step), no heat path is
 * touched, and the only stack cost is one status struct. Returns true when BEGIN would be accepted (or the
 * status is unreadable / link down, leaving the decision to the acquire step's own stand-down). */
#define TRIP_WAIT_POLL_MS    2000u
#define TRIP_WAIT_TIMEOUT_MS 600000u
#define RELAY_WAIT_POLL_MS   1000u
#define RELAY_WAIT_TIMEOUT_MS 1500000u /* longer than the relay's own worst case; bounds a wedged relay task */

static bool wait_for_trip_allows_begin(void)
{
    uint32_t waited_ms = 0;
    bool logged = false;
    for (;;) {
        safety_link_status_t st;
        memset(&st, 0, sizeof(st));
        if (safety_link_get_status(s_link, &st) != ESP_OK || !st.link_up ||
            st.diag_state != SAFETY_LINK_DIAG_STATE_TRIPPED ||
            ota_pico_relay_trip_mask_allows_begin(st.diag_trip_mask)) {
            return true;
        }
        if (!logged) {
            ESP_LOGW(TAG, "Pico trip latched (reason %u, mask 0x%04X): waiting up to %u s for it to clear before "
                          "updating (no attempt budget spent)",
                     (unsigned)st.diag_trip_reason, (unsigned)st.diag_trip_mask,
                     (unsigned)(TRIP_WAIT_TIMEOUT_MS / 1000u));
            logged = true;
        }
        if (waited_ms >= TRIP_WAIT_TIMEOUT_MS) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(TRIP_WAIT_POLL_MS));
        waited_ms += TRIP_WAIT_POLL_MS;
    }
}

/* Review 6: after a started relay, publish its outcome to GET /api/readiness (pico_update), replacing the
 * "in progress" decision set when the attempt began. */
typedef enum {
    RELAY_OUTCOME_UNKNOWN = 0, /* no verdict (another relay started, or the wait timed out) */
    RELAY_OUTCOME_DONE,        /* installed and the Pico rebooted into the new slot */
    RELAY_OUTCOME_FAILED,      /* a real attempt that failed: its budget unit stays spent */
    RELAY_OUTCOME_DEFERRED,    /* ended without a real attempt (Pico said "not now"): nothing was recorded */
} relay_outcome_t;

/* OTA-B review MED-3 + LOW-D: an attempt is recorded (NVS budget) only once the Pico accepts UPDATE_BEGIN (ERASING or
 * RECEIVING seen), synchronously on the relay task via ota_pico_relay_set_begin_hook(), never up front, so a deferral
 * (relay closed, trip pending, running slot unconfirmed, legacy TOO_HOT) writes nothing to the attempt budget and spends nothing. attempt_update_staged_locked() stashes what the record needs. */
static uint32_t s_attempt_pair_hash;
static int s_attempt_slot_tried;
static bool s_attempt_persist_failed; /* the post-BEGIN record did not verify: the loop must stop, not retry */

/* LOW-D: runs on the relay task, synchronously, when the Pico accepts UPDATE_BEGIN (ERASING/RECEIVING seen). A false
 * return makes the relay stop the run: another retry would be unbounded across reboots (plan sec 7). */
static bool attempt_begin_hook(void)
{
    uint32_t new_count = 0;
    if (pico_update_attempts_record_attempt(s_attempt_pair_hash, s_attempt_slot_tried, &new_count)) {
        ESP_LOGW(TAG, "attempt %lu of %u: the Pico accepted UPDATE_BEGIN (slot %c)", (unsigned long)new_count,
                 (unsigned)PICO_AUTO_UPDATE_ATTEMPT_BUDGET, s_attempt_slot_tried == 0 ? 'A' : 'B');
        return true;
    }
    s_attempt_persist_failed = true;
    ESP_LOGE(TAG, "attempt could not be persisted -- stopping the run rather than risk an unbounded retry loop");
    return false;
}

static relay_outcome_t publish_relay_outcome(void)
{
    uint32_t waited_ms = 0;
    uint32_t my_run_seq = 0;
    bool have_seq = false;
    ota_pico_relay_status_t rs;
    for (;;) {
        memset(&rs, 0, sizeof(rs));
        ota_pico_relay_get_status(&rs);
        if (!have_seq) {
            /* First read right after our start: the relay still holds the update claim for the whole run, so
             * no other relay can have started in between. */
            my_run_seq = rs.run_seq;
            have_seq = true;
        } else if (rs.run_seq != my_run_seq) {
            /* Another relay (e.g. a web Pico OTA) started after ours ended: its status is not ours. */
            return RELAY_OUTCOME_UNKNOWN;
        }
        if (rs.phase == OTA_PICO_RELAY_PHASE_DONE || rs.phase == OTA_PICO_RELAY_PHASE_FAILED) {
            break;
        }
        if (waited_ms >= RELAY_WAIT_TIMEOUT_MS) {
            return RELAY_OUTCOME_UNKNOWN; /* leave the "in progress" text rather than guess */
        }
        vTaskDelay(pdMS_TO_TICKS(RELAY_WAIT_POLL_MS));
        waited_ms += RELAY_WAIT_POLL_MS;
    }
    char text[PICO_AUTO_UPDATE_STATE_REASON_MAX];
    if (rs.phase == OTA_PICO_RELAY_PHASE_DONE) {
        /* is_match stays false: nothing here re-verified the Pico's identity after its reboot (the relay's slot
         * flip is not an identity check), and is_match would replace this text, S7 note included, with the fixed
         * "firmware version matches" sentence. The next boot's decide() MATCH sets it for real. */
        snprintf(text, sizeof(text), "Pico update ok: %.79s", rs.last_error);
        pico_auto_update_state_set_last_decision(text, false);
        return RELAY_OUTCOME_DONE;
    }
    if (rs.deferred) {
        snprintf(text, sizeof(text), "Pico update deferred (will retry when idle): %.50s", rs.last_error);
        pico_auto_update_state_set_last_decision(text, false);
        return RELAY_OUTCOME_DEFERRED;
    }
    snprintf(text, sizeof(text), "Pico update failed: %.70s", rs.last_error);
    pico_auto_update_state_set_last_decision(text, false);
    return RELAY_OUTCOME_FAILED;
}

/* Acquire half of attempt_update_staged() (review finding F1): re-checks the
 * interlock snapshot (seconds old by the time a caller reaches this point,
 * and "no firing, no heat" is exactly the kind of fact that can change
 * underneath a stale read) and claims the SAME cross-processor update mutex
 * the HTTP paths claim. Split out so a caller that must stage bytes into
 * pico_img BEFORE it has anything to hand to the relay -- the embedded path,
 * whose staging write is itself only safe under this same mutex per
 * pico_img_stage.h's "not reentrant and not locked internally" contract --
 * can claim it first and release it on any subsequent failure, rather than
 * staging unlocked and claiming only once staging has already finished.
 * Returns false (nothing claimed) if the interlock or the mutex refuses. */
static bool attempt_update_acquire(void)
{
    char reason[OTA_INTERLOCK_REASON_MAX];
    ota_interlock_result_t gate = ota_http_check_update_interlocks(false, reason, sizeof(reason));
    if (gate != OTA_INTERLOCK_OK) {
        ESP_LOGW(TAG, "update attempt stood down at the last moment: %s", reason);
        return false;
    }

    /* Owner 2026-11-29 (update with the E-stop pressed): the Pico refuses UPDATE_BEGIN (TRIP_PENDING) while any
     * trip other than S7 is latched. That refusal is not the update's fault, so stand down BEFORE
     * attempt_update_staged_locked() records an attempt: it must not spend budget. Retried at next boot. */
    {
        safety_link_status_t trip_st;
        memset(&trip_st, 0, sizeof(trip_st));
        if (safety_link_get_status(s_link, &trip_st) == ESP_OK && trip_st.link_up &&
            trip_st.diag_state == SAFETY_LINK_DIAG_STATE_TRIPPED &&
            !ota_pico_relay_trip_mask_allows_begin(trip_st.diag_trip_mask)) {
            ESP_LOGW(TAG, "update attempt stood down: a Pico trip is latched (reason %u, mask 0x%04X); no attempt "
                          "budget spent",
                     (unsigned)trip_st.diag_trip_reason, (unsigned)trip_st.diag_trip_mask);
            return false;
        }
    }

    if (!ota_http_update_try_begin(OTA_HTTP_CONTEXT_PICO)) {
        ESP_LOGW(TAG, "update attempt stood down: an update is already in progress");
        return false;
    }

    /* UP-01: the interlock read above ran BEFORE the claim, so a firing started in that window passed the profile
     * start's own update-claim check (no claim yet) and this task's interlock read (run not committed yet). Now
     * that the claim blocks every heat path, re-read authoritatively, same as ota_recovery_boot_run: a Pico
     * reboot mid-firing must never come from this task. */
    {
        bool profile_running = false;
        bool autotune_running = false;
        relay_authority_heat_run_active(&profile_running, &autotune_running);
        char reason2[OTA_INTERLOCK_REASON_MAX];
        /* The claim above is ours: the claim-held variant does not count it as "another update in
         * progress" (the plain check did, so this stood down on every attempt from 2026-10-16). */
        ota_interlock_result_t gate2 =
            ota_http_check_update_interlocks_claim_held(OTA_HTTP_CONTEXT_PICO, false, reason2, sizeof(reason2));
        if (profile_running || autotune_running || gate2 != OTA_INTERLOCK_OK) {
            ESP_LOGW(TAG, "update attempt stood down after the claim: %s",
                     gate2 != OTA_INTERLOCK_OK ? reason2 : "a firing or autotune started");
            ota_http_update_end();
            return false;
        }
    }
    return true;
}

/* Post-acquire half of the old attempt_update_staged(): the mutex from
 * attempt_update_acquire() is already held on entry. Does NOT count the
 * attempt: publish_relay_outcome() records it as soon as the relay reports
 * the Pico accepted UPDATE_BEGIN (OTA-B review MED-3), which still precedes
 * any wedge mid-transfer, while a deferral spends nothing. Hands the mutex to
 * the relay task on success. Returns true if the relay took ownership.
 * Releases the mutex itself (ota_http_update_end()) on EVERY failure return
 * path -- the caller must not call it again.
 *
 * slot_tried: which embedded slot (0=A, 1=B) this attempt used, persisted
 * alongside the attempt count so the NEXT boot's pico_update_attempts_next_slot()
 * can alternate to the other one if this guess was wrong -- see that
 * function's header comment. The manifest (HTTP-staged) path is a single
 * image, not a two-slot pair, so it has no real slot to report; it passes 0
 * as a fixed placeholder and is never read by next_slot() for that pair since
 * a manifest-sourced pair_hash never round-trips through the embedded path. */
static bool attempt_update_staged_locked(const char *commit_for_log, uint32_t image_length,
                                         uint32_t image_crc32, uint32_t pair_hash, int slot_tried)
{
    s_attempt_pair_hash = pair_hash;
    s_attempt_slot_tried = slot_tried;
    s_attempt_persist_failed = false;
    ota_pico_relay_set_begin_hook(attempt_begin_hook);
    ESP_LOGW(TAG, "pushing staged SaftyFW %s slot %c (%lu bytes) to the safety processor (the attempt is counted once "
                  "the Pico accepts UPDATE_BEGIN)",
             commit_for_log, slot_tried == 0 ? 'A' : 'B', (unsigned long)image_length);

    /* No version16 and no SHA: the staged image's integrity was just
     * re-verified against its CRC-32 (either the manifest's, or the one
     * pico_img_stage_finish() just computed while writing it), and the relay
     * checks that same CRC end to end. Passing NULL for the optional SHA is
     * the documented shape (ota_pico_relay.h), used by every caller that does
     * not have a digest in hand. */
    if (!ota_pico_relay_start(s_link, image_length, image_crc32, NULL, NULL)) {
        /* ota_pico_relay_start() returning false means the relay task never
         * took ownership, so releasing the mutex is still OURS to do -- its
         * header states this contract explicitly.
         *
         * Review finding (Opus, 2026-09-20): this is an ESP-local failure
         * (task creation, typically) -- the relay never touched the Pico at
         * all, so it says nothing about the Pico or the staged image. It
         * used to call pico_update_attempts_record_failure() here, which
         * persists prior_attempt_failed for this pair_hash; decide() then
         * returns ABANDONED_PRIOR_FAILED on every future boot with no
         * escape (the only clear is a MATCH, which an abandoned pair can
         * never reach). A transient local hiccup must not latch a permanent
         * refusal. Do NOT record a terminal failure here -- nothing was
         * counted (the Pico was never reached), and this boot's retry loop backs off. record_failure() is kept for
         * a genuine terminal relay OUTCOME (the relay took ownership, ran,
         * and reported back a non-retryable result) -- no such caller exists
         * yet; see pico_update_attempts.h's header comment on
         * pico_update_attempts_record_failure() for why it is kept anyway. */
        ESP_LOGW(TAG, "the relay task could not be started (local failure, Pico untouched) -- "
                      "standing down this boot, no budget spent");
        ota_pico_relay_set_begin_hook(NULL);
        ota_http_update_end();
        return false;
    }
    /* From here the relay task owns the mutex and the outcome. It reboots the
     * Pico into the new image on success; on failure the Pico stays on its
     * existing, armed image and the next boot re-evaluates with one less
     * attempt left.
     *
     * FUTURE HOOK: SaftyFW's update_task.c (as of 2026-09-20) now DOES emit a
     * "wrong slot" rejection, SAFETY_LINK_UPDATE_STATE_REJECTED_SLOT_LINKAGE
     * (safety_link.h), recognized by ota_pico_relay.c's relay_wait_for_states()
     * as a distinct terminal state instead of falling through to the generic
     * 10 s UPDATE_END timeout. What is still missing is on THIS side: nothing
     * here yet retries against the OTHER slot when that rejection comes back,
     * and it still should not consume another unit of pico_update_attempts'
     * budget when it does -- that rejection is proof the ESP's guess was
     * structurally wrong, not that the image or the link is bad, so it should
     * not cost the same as a real failure. ota_pico_relay.c's own header is
     * the place that retry hook belongs; it is not wired up yet. */
    return true;
}

/* Manifest (HTTP-staged) path: the image is already sitting in pico_img from
 * an earlier upload, described by pico_image_source_describe(). Not a
 * two-slot pair, so slot_tried is the fixed placeholder 0 -- see
 * attempt_update_staged_locked()'s header comment. Nothing is staged here (the
 * bytes were staged earlier, by the HTTP upload handler, itself already under
 * this same mutex per ota_http_pico.c), so acquire-then-stage ordering does
 * not apply -- only the relay hand-off needs the mutex. */
static bool attempt_update(const pico_image_source_info_t *img, uint32_t pair_hash)
{
    if (!attempt_update_acquire()) {
        return false;
    }
    return attempt_update_staged_locked(img->commit, img->image_length, img->image_crc32, pair_hash,
                                        0);
}

/* Embedded path: stages the chosen slot's bytes (already resident in this
 * app's own flash-mapped .rodata, per pico_image_embedded.h) into pico_img
 * via the SAME erase/write/manifest sequence ota_http_pico.c's browser-upload
 * handler uses (pico_img_stage.h), then hands off exactly like the manifest
 * path. Written directly from the rodata pointer in one call -- no chunking
 * loop and no stack buffer, since the whole image is already addressable
 * memory (unlike the HTTP path, which streams off a socket and must chunk).
 *
 * Review finding F1: pico_img_stage.h's own contract says it is "NOT
 * reentrant and not locked internally: exactly one context may be staging
 * into pico_img at a time," relying entirely on the cross-processor update
 * mutex every OTHER writer already claims first. This function used to stage
 * BEFORE claiming that mutex, so a concurrent HTTP upload to the Pico-OTA
 * route could interleave its own erase/write into the same partition. The
 * mutex is now claimed via attempt_update_acquire() before the first byte is
 * staged, and released on every staging-failure return path below -- nothing
 * between the acquire and the eventual attempt_update_staged_locked() call
 * may return without either releasing it or handing it to the relay. */
static bool attempt_update_embedded(const pico_image_embedded_info_t *emb, int slot,
                                    uint32_t pair_hash)
{
    if (!attempt_update_acquire()) {
        return false;
    }

    pico_img_stage_ctx_t ctx;
    char fail_reason[96];
    fail_reason[0] = '\0';
    if (!pico_img_stage_begin(&ctx, emb->slot_len[slot], fail_reason, sizeof(fail_reason), NULL)) {
        ESP_LOGE(TAG, "embedded slot %c could not be staged: %s", slot == 0 ? 'A' : 'B',
                 fail_reason);
        ota_http_update_end();
        return false;
    }
    if (!pico_img_stage_write_chunk(&ctx, emb->slot_data[slot], emb->slot_len[slot], fail_reason,
                                    sizeof(fail_reason))) {
        ESP_LOGE(TAG, "embedded slot %c could not be staged: %s", slot == 0 ? 'A' : 'B',
                 fail_reason);
        ota_http_update_end();
        return false;
    }
    uint32_t crc = 0;
    if (!pico_img_stage_finish(&ctx, &crc)) {
        /* Non-fatal per pico_img_stage.h's contract: the bytes ARE staged and
         * usable this boot, the manifest just won't survive to describe them
         * to a later boot. Proceed -- the mutex stays held into the relay
         * hand-off below, same as every other non-fatal path here. */
        ESP_LOGW(TAG, "embedded slot %c staged but its manifest could not be persisted -- usable "
                      "this boot only",
                 slot == 0 ? 'A' : 'B');
    }
    return attempt_update_staged_locked(emb->commit, (uint32_t)emb->slot_len[slot], crc, pair_hash,
                                        slot);
}

/* Bug found 2026-09-21 (bench triage): docs/PICO_AUTO_UPDATE.md sec 11's
 * source-only review found this board's SaftyFW has no confirmed two-slot
 * bootloader today (a flat image at 0x10000000, no seeded metadata sector) --
 * the P1-closed claim earlier in that plan does not hold for this board.
 * Neither kilnlink_fw_version_t nor any other wire message the Pico sends
 * today carries "I have an update-capable bootloader installed" as a fact;
 * the only way the ESP finds out is by trying a relay and watching it fail
 * (an erase-phase watchdog reset, per that section), which is exactly the
 * failure mode this gate exists to avoid provoking automatically at every
 * boot. Until a wire-level signal exists (a follow-up, not built here),
 * automatic Pico updates are gated off by this build-time default -- set
 * to 1 only once a board's bootloader install is confirmed and section 11's
 * three NO-GO items are resolved. This does not touch pico_auto_update.h's
 * decide() shape or its host tests: the gate short-circuits before decide()
 * is ever called, the same way the "no image at all" inert path already
 * does below. */
#ifndef PICO_AUTO_UPDATE_ASSUME_BOOTLOADER_PRESENT
#define PICO_AUTO_UPDATE_ASSUME_BOOTLOADER_PRESENT 1
/* 2026-11-29: default flipped 0 -> 1. ROOT CAUSE of "the new ESP image did not update the Pico": this flag
 * defaulted to 0, so every normal build compiled the whole boot path to the "deliberately_off" branch below
 * (and the linker dropped the embedded SaftyFW pair). The wire-level signal that comment asked for now
 * exists: a Pico running behind the two-slot bootloader reports its active slot (V3 Frame A,
 * pico_active_slot_known). The embedded path therefore refuses to push unless that is known (see the
 * PICO_AUTO_UPDATE_NEEDED case), so a flat-image Pico is never provoked; the flag stays as a build-time
 * kill switch (-DPICO_AUTO_UPDATE_ASSUME_BOOTLOADER_PRESENT=0). */
#endif

/* OA-02: never push a new Pico pair on behalf of an ESP image that is still PENDING_VERIFY. A freshly
 * applied image that fails its soak rolls back to recovery, which would leave the Pico on firmware the
 * ESP side that remains did not ship with. Blocks (bounded poll, no timeout: nothing waits on this
 * task) until the running partition's otadata state reads VALID, i.e. mark-valid and the boot_guard
 * soak have completed. A factory boot has no pending-verify slot and counts as confirmed. */
#define ESP_CONFIRM_POLL_MS 5000
static void wait_for_esp_image_confirmed(void)
{
    for (;;) {
        const esp_partition_t *run = esp_ota_get_running_partition();
        if (run != NULL && run->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY) {
            return;
        }
        esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
        flash_xip_reader_enter();
        esp_err_t err = run != NULL ? esp_ota_get_state_partition(run, &state) : ESP_FAIL;
        flash_xip_reader_exit();
        if (err == ESP_OK && state == ESP_OTA_IMG_VALID) {
            return;
        }
        hold_service();
        vTaskDelay(pdMS_TO_TICKS(ESP_CONFIRM_POLL_MS));
    }
}

static void pico_auto_update_task(void *arg)
{
    (void)arg;

#if !PICO_AUTO_UPDATE_ASSUME_BOOTLOADER_PRESENT
    ESP_LOGW(TAG, "automatic Pico update is compiled OFF: no wire-level signal exists yet to "
                  "confirm this board's SaftyFW has an update-capable two-slot bootloader "
                  "installed (docs/PICO_AUTO_UPDATE.md sec 11, NO-GO as of 2026-09-21) -- "
                  "set -DPICO_AUTO_UPDATE_ASSUME_BOOTLOADER_PRESENT=1 once that is confirmed");
    pico_auto_update_state_set_blocking(false, NULL);
    pico_auto_update_state_set_warning(NULL);
    pico_auto_update_state_set_last_decision(
        "deliberately_off: safety processor has no confirmed update-capable bootloader", false);
    goto done;
#endif

    hold_begin_if_post_install(esp_image_pending_verify()); /* M3: short post-install hold until the first decision */
    wait_for_esp_image_confirmed(); /* OA-02: after the compiled-off gate, before any image/decision work */

    /* Owner decision 2026-09-20: the embedded pair (baked into THIS build, see
     * pico_image_embedded.h) is the primary image source -- unlike the
     * manifest path below it is unconditionally present, so it is tried
     * first. The manifest/HTTP-staged path (pico_image_source.c) remains a
     * fallback for the bench upload tool and for any board whose embedded
     * pair turned out unusable (a build-system mismatch between the two
     * slots -- see pico_image_embedded.h's "fleet-wide-refusal trap" note). */
    pico_image_embedded_info_t emb;
    (void)pico_image_embedded_describe(&emb);
    int use_slot = 0;
    pico_image_source_info_t img;
    bool have_manifest = false;

    /* Reviewer advisory (a), 2026-09-22: ota_http_pico.c's manual-upload path
     * (see its own comment around OTA_FORCE_VERSION_HEADER) refuses to relay
     * an image whose declared link_protocol_version disagrees with what this
     * ESP binary speaks -- but that comment also asserts the embedded path
     * "never reaches this function ... there is also no version skew to warn
     * about there, since the embedded slot images are built from the same
     * commit as this ESP binary." That assumption does not hold for a
     * flash_firmware() invocation using a `kiln_fw_root` override (a separate
     * clean worktree), nor for a stale SaftyFW build directory embedded into
     * an otherwise-fresh KilnFW build -- both leave the embedded pair's
     * declared protocol version free to disagree with this ESP binary's own
     * KILNLINK_PROTOCOL_VERSION despite matching each other. Same
     * "0 means unknown, never a mismatch" rule as the staged path: an image
     * built before this field existed must not be refused on it.
     * pico_image_embedded_protocol_ok() (pico_image_embedded.h) is the shared,
     * host-tested comparison; pico_image_embedded_should_use() below already
     * folds it in, so this local flag exists only to drive the ESP_LOGE below
     * and to name the two numbers -- it is not a second, independent gate. */
    bool emb_protocol_mismatch = emb.usable && !pico_image_embedded_protocol_ok(&emb);
    if (emb_protocol_mismatch) {
        /* emb.reason is normally only set by pico_image_embedded_describe_from()
         * when !usable; overwrite it here too so the "no usable SaftyFW image"
         * WARN log a few lines below (which prints emb.reason verbatim) does
         * not misreport this as "none embedded" when an image IS embedded but
         * refused on protocol grounds. */
        (void)snprintf(emb.reason, sizeof(emb.reason),
                       "embedded image declares link protocol %u, this ESP binary speaks %u",
                       (unsigned)emb.link_protocol_version, (unsigned)KILNLINK_PROTOCOL_VERSION);
        ESP_LOGE(TAG, "%s -- refusing to use it as an automatic Pico update source (a relay would "
                      "only be rejected by the Pico's own UPDATE_STATUS_ERR_VERSION_INCOMPATIBLE "
                      "check, or worse, accepted by a Pico that cannot actually speak it)",
                 emb.reason);
    }

    bool use_embedded = pico_image_embedded_should_use(&emb);

    if (emb.usable && emb.dirty) {
        /* Review finding D4: pico_auto_update_identity_matches()
         * (pico_image_embedded.h) requires the Pico's OWN dirty flag to read
         * 0 before it will call an already-running image a match for the
         * embedded pair. A dirty embedded image can therefore never be
         * confirmed as matching even after a fully successful push, which
         * burns the 3-attempt budget every boot and latches
         * pico_auto_update_state_set_blocking(true) -- silently blocking
         * every future firing via readiness_gate. Mirror the "no image
         * staged either" branch below: log it and go inert, same as
         * ABANDONED_NO_IMAGE, rather than attempting an update that can
         * never be confirmed. */
        ESP_LOGW(TAG, "embedded SaftyFW image is marked dirty -- automatic Pico update is inert "
                      "this boot (a dirty image can never be confirmed as matching, so attempting "
                      "it would only burn the attempt budget and block readiness)");
    }

    if (!use_embedded) {
        have_manifest = pico_image_source_describe(&img);
        if (!have_manifest) {
            /* No embedded image usable AND no image has ever been staged on
             * this board via the manifest path either. Nothing is expected,
             * so nothing is decided and nothing is blocked -- see
             * pico_image_source.h's "feature-inert" note for why this is NOT
             * ABANDONED_NO_IMAGE. This should not happen once embedding is
             * routinely built (emb.usable should be true on every normal
             * build), so it is logged at WARN rather than INFO to make a
             * silently-broken embed step visible. */
            ESP_LOGW(TAG, "no usable SaftyFW image (embedded: %s; no manifest staged either) -- "
                          "automatic Pico update is inert this boot",
                     emb.reason[0] != '\0' ? emb.reason : "none embedded");
            pico_auto_update_state_set_last_decision(
                "no usable SaftyFW image is available to compare against -- nothing decided", false);
            goto done;
        }
    }

    /* OTA review M3: re-evaluate until the Pico matches or a terminal cause is reached, instead of one decision per
     * ESP boot. retry_ms == 0 ends the task; anything else sleeps that long (never a busy loop) and decides again.
     * Deferrals and stand-downs spend no attempt budget and write nothing (an attempt is recorded only once the
     * Pico accepts UPDATE_BEGIN); consecutive deferrals back off 30 s doubling to 10 min (MED-3). */
    uint32_t defer_streak = 0;
    for (;;) {
        uint32_t retry_ms = 0;
        pico_auto_update_inputs_t in;
        memset(&in, 0, sizeof(in));
        if (use_embedded) {
            in.expected_commit = emb.commit;
            in.image_available = true;
        } else {
            in.expected_commit = img.usable ? img.commit : "";
            in.image_available = img.usable;
        }

        uint8_t commit_buf[PICO_AUTO_UPDATE_MAX_COMMIT_LEN];
        memset(commit_buf, 0, sizeof(commit_buf));
        uint8_t commit_len = 0;
        bool dirty = false;
        if (wait_for_peer_identity(commit_buf, &commit_len, &dirty)) {
            in.fw_version_known = true;
            if (commit_len > (uint8_t)sizeof(in.observed_commit)) {
                commit_len = (uint8_t)sizeof(in.observed_commit);
            }
            memcpy(in.observed_commit, commit_buf, commit_len);
            in.observed_commit_len = commit_len;
            in.observed_dirty = dirty;
        }

        /* FIRING/HEAT: taken from ota_http_check_interlocks(), the existing
         * seven-check update interlock, rather than from a second rule of this
         * module's own -- the standing instruction for this path. Every refusal
         * it can return (a firing running/paused/resumable, heat granted, a hot
         * kiln, an update already in progress, ...) is a reason to DEFER, never
         * to abandon: decide() checks firing_active before any unrecoverable
         * cause precisely so a busy board cannot burn its budget. */
        char gate_reason[OTA_INTERLOCK_REASON_MAX];
        gate_reason[0] = '\0';
        ota_interlock_result_t gate = ota_http_check_update_interlocks(false, gate_reason, sizeof(gate_reason));
        in.firing_active = (gate != OTA_INTERLOCK_OK);

        /* CONFIG CHAIN GAP (plan sec 6/8): false today, and that is a statement
         * of fact rather than a stub. The gap the plan describes would exist if a
         * staged image's CONFIG_STORE_FORMAT_VERSION were more than one step
         * ahead of what the Pico is holding, so a migration step is missing. The
         * only format versions that exist are 1 and 2 (config_store.h), the Pico
         * reports a config RECORD version over the link and not a FORMAT version,
         * and so no gap is currently expressible or detectable. The image's own
         * declared config_format_version is carried through
         * saftyfw_image_identity_t for exactly this check, so when a v3 lands
         * this is the one line that needs the comparison -- and the plan's sec 6
         * work (the ct-normals carry) is what makes that comparison meaningful. */
        in.config_chain_gap = false;

        uint32_t pair_hash = pico_update_attempts_pair_hash(in.expected_commit, in.observed_commit,
                                                             in.observed_commit_len);
        (void)pico_update_attempts_load(pair_hash, &in.attempt_count, &in.prior_attempt_failed);
        bool wire_known = false;
        if (use_embedded) {
            /* The Pico's reported active slot wins; the persisted alternation
             * guess is used only while it is unknown (a fresh pair defaults to
             * slot 0/A) -- see pico_update_attempts_next_slot(). Only read once
             * the peer identity is known (link handshake + ANNOUNCE_VERSION done),
             * else treated as unknown. A Pico without slot metadata (plain dev
             * target) never reports it, so it costs the full ACTIVE_SLOT_WAIT_MS
             * (3 s) every boot while use_embedded. */
            bool wire_is_b = false;
            wire_known = in.fw_version_known && wait_for_wire_active_slot(&wire_is_b);
            (void)pico_update_attempts_next_slot(pair_hash, wire_known, wire_is_b, &use_slot);
        }

        const char *why = NULL;
        pico_auto_update_decision_t d = pico_auto_update_decide(&in, &why);

        if (d != PICO_AUTO_UPDATE_LINK_DOWN) {
            hold_end(); /* the first real Pico decision is reached: the hold ends (each case sets its own state) */
        }
        switch (d) {
        case PICO_AUTO_UPDATE_MATCH:
            ESP_LOGI(TAG, "%s", why);
            /* Plan sec 7: "the counter clears only on a verified success." This
             * IS that verified success -- the Pico is reporting the expected
             * identity, from its own running image. */
            if (!pico_update_attempts_clear()) {
                ESP_LOGW(TAG, "identity matches but the attempt counter could not be cleared -- a "
                              "future mismatch may start with a partly-spent budget");
            }
            pico_auto_update_state_set_blocking(false, NULL);
            pico_auto_update_state_set_warning(NULL);
            pico_auto_update_state_set_last_decision(why, true);
            break; /* retry_ms stays 0: done */

        case PICO_AUTO_UPDATE_LINK_DOWN:
            ESP_LOGW(TAG, "%s", why);
            if (!s_hold_active) { /* a post-install hold stays until the first real decision (or its bound) */
                pico_auto_update_state_set_blocking(false, NULL);
            }
            /* Identity unknown, so nothing is claimed to differ: no warning. Re-check while the link comes up. */
            pico_auto_update_state_set_warning(NULL);
            pico_auto_update_state_set_last_decision(why, false);
            retry_ms = RETRY_PERIOD_MS;
            break;

        case PICO_AUTO_UPDATE_DEFER_FIRING:
            ESP_LOGW(TAG, "%s (%s)", why, gate_reason[0] != '\0' ? gate_reason : "interlock");
            pico_auto_update_state_set_blocking(false, NULL);
            pending_warning(gate_reason[0] != '\0' ? gate_reason : "the kiln is not idle");
            pico_auto_update_state_set_last_decision(why, false);
            retry_ms = pico_auto_update_defer_backoff_ms(defer_streak++); /* kiln busy; no budget spent */
            break;

        case PICO_AUTO_UPDATE_NEEDED: {
            ESP_LOGW(TAG, "%s", why);
            if (pico_auto_update_push_action(d, use_embedded, wire_known) != PICO_AUTO_UPDATE_ACTION_PUSH) {
                ESP_LOGW(TAG, "the Pico does not report an active slot (no two-slot bootloader, or its "
                              "ANNOUNCE handshake never completed) -- not pushing a slot image to it");
                pico_auto_update_state_set_blocking(false, NULL);
                pico_auto_update_state_set_warning(NULL); /* no attempt is possible: nothing to claim pending */
                pico_auto_update_state_set_last_decision(
                    "update needed but the Pico reports no active slot (no two-slot bootloader?) -- not attempted",
                    false);
                retry_ms = RETRY_PERIOD_NO_SLOT_MS; /* its ANNOUNCE handshake may simply not have completed yet */
                break;
            }
            (void)wait_for_trip_allows_begin();
            bool started = use_embedded ? attempt_update_embedded(&emb, use_slot, pair_hash)
                                        : attempt_update(&img, pair_hash);
            if (!started) {
                /* Standing down is not abandonment: the budget is intact unless
                 * the attempt actually began, and the next boot re-evaluates. */
                pico_auto_update_state_set_blocking(false, NULL);
                pending_warning("an attempt stood down (kiln not idle or an update is busy); retrying");
                pico_auto_update_state_set_last_decision(
                    "an update attempt stood down before it could start (see log) -- not a match", false);
                retry_ms = pico_auto_update_defer_backoff_ms(defer_streak++);
            } else {
                pico_auto_update_state_set_blocking(false, NULL);
                pending_warning("update in progress");
                pico_auto_update_state_set_last_decision(
                    "a Pico update is in progress this boot -- not yet confirmed matching", false);
                relay_outcome_t outcome = publish_relay_outcome();
                if (s_attempt_persist_failed) {
                    pending_warning("update attempt could not be recorded; not retrying this boot");
                    retry_ms = 0; /* unbounded retries across reboots are exactly what the budget prevents */
                } else if (outcome == RELAY_OUTCOME_DEFERRED) {
                    /* Not a real attempt (or only the reboot waits): nothing to refund, retry with backoff. */
                    pending_warning("deferred by the Pico or the kiln state; retrying when idle");
                    retry_ms = pico_auto_update_defer_backoff_ms(defer_streak++);
                } else if (outcome == RELAY_OUTCOME_DONE) {
                    defer_streak = 0; /* a transfer completed */
                    retry_ms = RETRY_PERIOD_MS; /* re-read the Pico's identity: MATCH confirms and clears the counter */
                } else {
                    pending_warning("last attempt failed; retrying");
                    retry_ms = RETRY_PERIOD_AFTER_FAIL_MS; /* the 3-attempt budget bounds real attempts */
                }
            }
            break;
        }

        case PICO_AUTO_UPDATE_ABANDONED_BUDGET_SPENT: {
            /* Review finding F2, owner decision (option c), 2026-09-20: budget-
             * spent must NOT block firing. Unlike ABANDONED_NO_IMAGE/CHAIN_GAP/
             * PRIOR_FAILED, this cause can be produced entirely by uncooperative
             * hardware around an otherwise-good image (a bad cable, a wedged
             * Pico bootloader) -- latching a permanent, un-escapable firing
             * refusal for that is worse than the status quo before this feature
             * existed. Logged at WARN, not ERROR, and surfaced as a non-blocking
             * /readiness warning (pico_auto_update_state_set_warning()) naming
             * the attempt count and the embedded/expected commit, rather than
             * pico_auto_update_state_set_blocking(true). The board keeps firing
             * on whatever SaftyFW it already has. */
            char warn_reason[PICO_AUTO_UPDATE_STATE_REASON_MAX];
            snprintf(warn_reason, sizeof(warn_reason),
                    "Pico update budget spent (%lu/%u attempts) against %.24s",
                    (unsigned long)in.attempt_count, (unsigned)PICO_AUTO_UPDATE_ATTEMPT_BUDGET,
                    in.expected_commit != NULL ? in.expected_commit : "");
            ESP_LOGW(TAG, "%s -- %s", why, warn_reason);
            pico_auto_update_state_set_blocking(false, NULL);
            pico_auto_update_state_set_warning(warn_reason);
            pico_auto_update_state_set_last_decision(why, false);
            break;
        }

        case PICO_AUTO_UPDATE_ABANDONED_PRIOR_FAILED: {
            /* Review finding (Opus, 2026-09-20), fix part (a): this used to fall
             * into the default: branch and set_blocking(true) -- a PERMANENT
             * firing refusal with no operator escape, since the only clear is a
             * verified MATCH (pico_update_attempts_clear() above), and an
             * abandoned pair never attempts again to reach one. That was made
             * worse by fix part (b) above still leaving a stale
             * prior_attempt_failed=true possibly already persisted on a board
             * flashed with 67ae5a08-era firmware (the record_failure() call this
             * commit removes from attempt_update_staged_locked()) -- even a
             * clean rebuild of THIS fix cannot un-persist that old NVS record by
             * itself. Treat it the same as BUDGET_SPENT: non-blocking, surfaced
             * as a /readiness warning naming the pair, so a stale flag can never
             * latch a permanent refusal either. The attempt budget above still
             * bounds any real retry storm independently of this flag. */
            char warn_reason[PICO_AUTO_UPDATE_STATE_REASON_MAX];
            snprintf(warn_reason, sizeof(warn_reason),
                    "Pico update: prior attempt for this pair reported a terminal failure "
                    "(against %.24s)",
                    in.expected_commit != NULL ? in.expected_commit : "");
            ESP_LOGW(TAG, "%s -- %s", why, warn_reason);
            pico_auto_update_state_set_blocking(false, NULL);
            pico_auto_update_state_set_warning(warn_reason);
            pico_auto_update_state_set_last_decision(why, false);
            break;
        }

        default: /* the remaining ABANDONED_* causes: NO_IMAGE, CHAIN_GAP */
            ESP_LOGE(TAG, "automatic Pico update abandoned: %s%s%s", why,
                     (use_embedded ? emb.reason[0] : img.reason[0]) != '\0' ? " -- " : "",
                     use_embedded ? emb.reason : img.reason);
            pico_auto_update_state_set_blocking(true, why);
            pico_auto_update_state_set_last_decision(why, false);
            break;
        }

        if (retry_ms == 0u) {
            break;
        }
        /* Sleep in 1 s steps so the post-install hold's bound is still enforced while waiting (LINK_DOWN keeps it). */
        for (uint32_t waited = 0; waited < retry_ms; waited += 1000u) {
            vTaskDelay(pdMS_TO_TICKS(1000u));
            hold_service();
        }
    }

done:
    /* M3: whichever way the task ends, a post-install hold still in force is released here (a terminal ABANDONED_*
     * verdict set its own blocking state, which this does not touch: set_blocking() cleared the hold flag). */
    hold_end();
    pico_auto_update_state_set_post_install_hold(false, NULL);
    stack_margin_task_exit(&s_task); /* UB-01 */
    vTaskDelete(NULL);
}

esp_err_t pico_auto_update_boot_start(SafetyLinkClass *link)
{
    if (link == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_task != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    s_link = link;
    if (xTaskCreate(pico_auto_update_task, "pico_auto_update", PICO_AUTO_UPDATE_TASK_STACK, NULL,
                    PICO_AUTO_UPDATE_TASK_PRIORITY, &s_task) != pdPASS) {
        s_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    /* 8192 must match the PICO_AUTO_UPDATE_TASK_STACK literal above. Only
     * reached with a real handle -- the failure branch already returned. */
    stack_margin_register("pico_auto_update", &s_task, PICO_AUTO_UPDATE_TASK_STACK);
    return ESP_OK;
}
